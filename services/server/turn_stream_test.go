package server

import (
	"crypto/ed25519"
	"crypto/tls"
	"crypto/x509"
	"encoding/binary"
	"errors"
	"io"
	"net"
	"strconv"
	"testing"
	"time"
)

func startTunnelServer(t *testing.T) *Running {
	r, err := Start(Config{HTTPAddr: "127.0.0.1:0", UDPAddr: "127.0.0.1:0", TCPAddr: "127.0.0.1:0", STUNAddr: "127.0.0.1:0", TURNAddr: "127.0.0.1:0", TURNTLSAddr: "127.0.0.1:0", Region: "t"})
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(r.Close)
	return r
}

// dialTunnel connects like the real client: TLS whose certificate must be signed by the pinned CA key.
func dialTunnel(t *testing.T, r *Running, caPub ed25519.PublicKey) (*tls.Conn, error) {
	cfg := &tls.Config{InsecureSkipVerify: true, MinVersion: tls.VersionTLS12, VerifyPeerCertificate: func(raw [][]byte, _ [][]*x509.Certificate) error {
		if len(raw) == 0 {
			return errors.New("no certificate")
		}
		leaf, err := x509.ParseCertificate(raw[0])
		if err != nil {
			return err
		}
		if !ed25519.Verify(caPub, leaf.RawTBSCertificate, leaf.Signature) {
			return errors.New("certificate is not signed by the pinned CA")
		}
		now := time.Now()
		if now.Before(leaf.NotBefore) || now.After(leaf.NotAfter) {
			return errors.New("certificate not valid now")
		}
		return nil
	}}
	return tls.DialWithDialer(&net.Dialer{Timeout: 3 * time.Second}, "tcp", r.TURNTLSAddr, cfg)
}
func frame(b []byte) []byte { return append([]byte{byte(len(b) >> 8), byte(len(b))}, b...) }

func bindingRequest(txid [12]byte) []byte {
	b := make([]byte, 20)
	binary.BigEndian.PutUint16(b, 0x0001)
	binary.BigEndian.PutUint32(b[4:], 0x2112A442)
	copy(b[8:], txid[:])
	return b
}

func TestTURNOverTLSTunnel(t *testing.T) {
	r := startTunnelServer(t)
	t.Run("only the pinned CA is accepted", func(t *testing.T) {
		if c, err := dialTunnel(t, r, r.S.ca.pub); err != nil {
			t.Fatalf("pinned CA must verify: %v", err)
		} else {
			c.Close()
		}
		other, _, _ := ed25519.GenerateKey(nil)
		if c, err := dialTunnel(t, r, other); err == nil {
			c.Close()
			t.Fatal("a different CA key must be rejected")
		}
	})
	t.Run("STUN binding works over the stream and reports the client's TCP address", func(t *testing.T) {
		c, err := dialTunnel(t, r, r.S.ca.pub)
		if err != nil {
			t.Fatal(err)
		}
		defer c.Close()
		c.Write(frame(nil)) // keep-alive frames are ignored
		tx := [12]byte{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}
		c.Write(frame(bindingRequest(tx)))
		c.SetReadDeadline(time.Now().Add(3 * time.Second))
		hdr := make([]byte, 2)
		if _, err := io.ReadFull(c, hdr); err != nil {
			t.Fatalf("no answer: %v", err)
		}
		resp := make([]byte, binary.BigEndian.Uint16(hdr))
		io.ReadFull(c, resp)
		if binary.BigEndian.Uint16(resp) != 0x0101 || string(resp[8:20]) != string(tx[:]) {
			t.Fatalf("binding response: % x", resp)
		}
		if _, tcp := r.TURNPackets(); tcp != 1 {
			t.Fatalf("tcp packets counted: %d", tcp)
		}
	})
	t.Run("protocol violations hang up", func(t *testing.T) {
		c, err := dialTunnel(t, r, r.S.ca.pub)
		if err != nil {
			t.Fatal(err)
		}
		defer c.Close()
		c.Write([]byte{0xff, 0xff}) // 65535 > maxFrame
		c.SetReadDeadline(time.Now().Add(3 * time.Second))
		if _, err := c.Read(make([]byte, 1)); err == nil {
			t.Fatal("oversized frame must close the connection")
		}
	})
	t.Run("connections per address are limited", func(t *testing.T) {
		var open []*tls.Conn
		defer func() {
			for _, c := range open {
				c.Close()
			}
		}()
		refused := 0
		for i := 0; i < maxConnsPerIP+4; i++ {
			c, err := dialTunnel(t, r, r.S.ca.pub)
			if err != nil {
				refused++
				continue
			}
			open = append(open, c)
			c.SetReadDeadline(time.Now().Add(300 * time.Millisecond))
			c.Write(frame(bindingRequest([12]byte{byte(i)})))
			if _, err := io.ReadFull(c, make([]byte, 2)); err != nil {
				refused++
			}
		}
		if refused < 4 {
			t.Fatalf("expected the extra connections to be refused, refused=%d", refused)
		}
	})
}

func readTunnelFrame(t *testing.T, c *tls.Conn) []byte {
	t.Helper()
	hdr := make([]byte, 2)
	if _, err := io.ReadFull(c, hdr); err != nil {
		t.Fatalf("read tunnel frame header: %v", err)
	}
	n := int(binary.BigEndian.Uint16(hdr))
	if n == 0 || n > maxFrame {
		t.Fatalf("invalid tunnel frame size: %d", n)
	}
	b := make([]byte, n)
	if _, err := io.ReadFull(c, b); err != nil {
		t.Fatalf("read tunnel frame body: %v", err)
	}
	return b
}

func TestTURNAllocateOverTLSTunnel(t *testing.T) {
	r := startTunnelServer(t)
	c, err := dialTunnel(t, r, r.S.ca.pub)
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	c.SetDeadline(time.Now().Add(4 * time.Second))

	user := strconv.FormatInt(time.Now().Add(time.Hour).Unix(), 10) + ":tls-integration"
	pass := r.S.turn.password(user)
	var tx [12]byte
	copy(tx[:], []byte("tls-alloc-01"))
	c.Write(frame(newStun(mAllocate, tx).add(aReqTransport, []byte{17, 0, 0, 0}).finish(nil)))
	challenge, err := parseStun(readTunnelFrame(t, c))
	if err != nil || challenge.typ != 0x0113 {
		t.Fatalf("expected TURN 401 challenge over TLS, got %+v err=%v", challenge, err)
	}
	var tx2 [12]byte
	copy(tx2[:], []byte("tls-alloc-02"))
	req := newStun(mAllocate, tx2).
		add(aReqTransport, []byte{17, 0, 0, 0}).
		add(aUsername, []byte(user)).
		add(aRealm, []byte(turnRealm)).
		add(aNonce, challenge.attrs[aNonce])
	c.Write(frame(req.finish(turnKey(user, turnRealm, pass))))
	allocated, err := parseStun(readTunnelFrame(t, c))
	if err != nil || allocated.typ != 0x0103 {
		t.Fatalf("expected successful TURN Allocate over TLS, got %+v err=%v", allocated, err)
	}
	if allocated.attrs[aXorRelayed] == nil || allocated.attrs[aLifetime] == nil {
		t.Fatalf("Allocate response missing relay address or lifetime: %+v", allocated.attrs)
	}
	if _, tcp := r.TURNPackets(); tcp != 2 {
		t.Fatalf("TLS packets counted: got %d want 2", tcp)
	}
}

package server

import (
	"bytes"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"net"
	"net/http"
	"strconv"
	"testing"
	"time"
)

type turnClient struct {
	t       *testing.T
	c       *net.UDPConn
	srv     *net.UDPAddr
	user    string
	pass    string
	nonce   string
	key     []byte
	relayed *net.UDPAddr
}

func newTurnClient(t *testing.T, srv string, user, pass string) *turnClient {
	sa, _ := net.ResolveUDPAddr("udp", srv)
	c, err := net.DialUDP("udp", nil, sa)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { c.Close() })
	return &turnClient{t: t, c: c, srv: sa, user: user, pass: pass}
}

func (tc *turnClient) recv(timeout time.Duration) *stunMsg {
	tc.c.SetReadDeadline(time.Now().Add(timeout))
	b := make([]byte, 65535)
	n, err := tc.c.Read(b)
	if err != nil {
		return nil
	}
	m, err := parseStun(append([]byte(nil), b[:n]...))
	if err != nil {
		return nil
	}
	return m
}

func (tc *turnClient) authed(typ uint16, build func(*stunBuilder)) *stunMsg {
	var tx [12]byte
	copy(tx[:], []byte(strconv.FormatInt(time.Now().UnixNano(), 10)))
	sb := newStun(typ, tx)
	if build != nil {
		build(sb)
	}
	sb.add(aUsername, []byte(tc.user)).add(aRealm, []byte(turnRealm)).add(aNonce, []byte(tc.nonce))
	tc.c.Write(sb.finish(turnKey(tc.user, turnRealm, tc.pass)))
	return tc.recv(time.Second)
}

func (tc *turnClient) allocate() *stunMsg {
	var tx [12]byte
	tc.c.Write(newStun(mAllocate, tx).add(aReqTransport, []byte{17, 0, 0, 0}).finish(nil))
	r := tc.recv(time.Second)
	if r == nil || r.typ != 0x0113 {
		tc.t.Fatalf("expected 401, got %+v", r)
	}
	tc.nonce = string(r.attrs[aNonce])
	r = tc.authed(mAllocate, func(sb *stunBuilder) { sb.add(aReqTransport, []byte{17, 0, 0, 0}) })
	if r != nil && r.typ == 0x0103 {
		tc.relayed, _ = unXorAddr(r.attrs[aXorRelayed], r.txid)
	}
	return r
}

func turnPair(t *testing.T) (*Running, string, string) {
	r, err := Start(Config{HTTPAddr: "127.0.0.1:0", UDPAddr: "127.0.0.1:0", TCPAddr: "127.0.0.1:0", STUNAddr: "127.0.0.1:0", TURNAddr: "127.0.0.1:0", Region: "t"})
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(r.Close)
	return r, "", ""
}

func creds(r *Running, pub string, ttl time.Duration) (string, string) {
	u := strconv.FormatInt(time.Now().Add(ttl).Unix(), 10) + ":" + pub
	return u, r.S.turn.password(u)
}

func TestTURNRelayEndToEnd(t *testing.T) {
	r, _, _ := turnPair(t)
	ua, pa := creds(r, "alice", time.Hour)
	ub, pb := creds(r, "bob", time.Hour)
	a, b := newTurnClient(t, r.TURNAddr, ua, pa), newTurnClient(t, r.TURNAddr, ub, pb)
	if m := a.allocate(); m == nil || m.typ != 0x0103 {
		t.Fatalf("alice allocate: %+v", m)
	}
	if m := b.allocate(); m == nil || m.typ != 0x0103 {
		t.Fatalf("bob allocate: %+v", m)
	}
	// before any permission: A's Send indication must be dropped (nothing reaches B's client)
	var tx [12]byte
	a.c.Write(newStun(mSend|0x0010, tx).add(aXorPeer, xorAddr(b.relayed, tx)).add(aData, []byte("early")).finish(nil))
	if m := b.recv(250 * time.Millisecond); m != nil {
		t.Fatalf("data delivered without permission: %+v", m)
	}
	// permissions both ways (both are 127.0.0.1)
	if m := a.authed(mCreatePerm, func(sb *stunBuilder) { sb.add(aXorPeer, xorAddr(b.relayed, [12]byte{})) }); m == nil || m.typ != 0x0108 {
		// txid is set inside authed; xorAddr must use the same txid, so rebuild with the right one below
		_ = m
	}
	permit := func(tc *turnClient, peer *net.UDPAddr) {
		var tx [12]byte
		copy(tx[:], []byte("permission12"))
		sb := newStun(mCreatePerm, tx).add(aXorPeer, xorAddr(peer, tx)).add(aUsername, []byte(tc.user)).add(aRealm, []byte(turnRealm)).add(aNonce, []byte(tc.nonce))
		tc.c.Write(sb.finish(turnKey(tc.user, turnRealm, tc.pass)))
		if m := tc.recv(time.Second); m == nil || m.typ != 0x0108 {
			t.Fatalf("createpermission failed: %+v", m)
		}
	}
	permit(a, b.relayed)
	permit(b, a.relayed)
	// A -> B via Send indication, B receives Data indication naming A's relayed address
	copy(tx[:], []byte("sendindic001"))
	a.c.Write(newStun(mSend|0x0010, tx).add(aXorPeer, xorAddr(b.relayed, tx)).add(aData, []byte("hello bob")).finish(nil))
	m := b.recv(time.Second)
	if m == nil || m.typ != 0x0017 || string(m.attrs[aData]) != "hello bob" {
		t.Fatalf("bob did not get data: %+v", m)
	}
	if from, _ := unXorAddr(m.attrs[aXorPeer], m.txid); from.Port != a.relayed.Port {
		t.Fatalf("wrong peer address %v want %v", from, a.relayed)
	}
	// channel bind on A for B, then ChannelData A->B and B's reply arrives as ChannelData at A
	copy(tx[:], []byte("channelbind1"))
	sb := newStun(mChannelBind, tx).add(aChannel, []byte{0x40, 0x01, 0, 0}).add(aXorPeer, xorAddr(b.relayed, tx)).
		add(aUsername, []byte(a.user)).add(aRealm, []byte(turnRealm)).add(aNonce, []byte(a.nonce))
	a.c.Write(sb.finish(turnKey(a.user, turnRealm, a.pass)))
	if m := a.recv(time.Second); m == nil || m.typ != 0x0109 {
		t.Fatalf("channelbind failed: %+v", m)
	}
	cd := append(binary.BigEndian.AppendUint16(nil, 0x4001), 0, 5)
	cd = append(cd, []byte("chan!")...)
	cd = append(cd, 0, 0, 0)
	a.c.Write(cd)
	if m := b.recv(time.Second); m == nil || string(m.attrs[aData]) != "chan!" {
		t.Fatalf("channel data not relayed: %+v", m)
	}
	copy(tx[:], []byte("sendindic002"))
	b.c.Write(newStun(mSend|0x0010, tx).add(aXorPeer, xorAddr(a.relayed, tx)).add(aData, []byte("pong")).finish(nil))
	a.c.SetReadDeadline(time.Now().Add(time.Second))
	buf := make([]byte, 2000)
	n, err := a.c.Read(buf)
	if err != nil || n < 8 || binary.BigEndian.Uint16(buf) != 0x4001 || !bytes.Equal(buf[4:4+int(binary.BigEndian.Uint16(buf[2:]))], []byte("pong")) {
		t.Fatalf("expected ChannelData reply, n=%d err=%v % x", n, err, buf[:n])
	}
}

func TestTURNAuthRejections(t *testing.T) {
	r, _, _ := turnPair(t)
	u, p := creds(r, "mallory", time.Hour)
	// wrong password
	bad := newTurnClient(t, r.TURNAddr, u, "wrong-password")
	if m := bad.allocate(); m == nil || m.typ != 0x0113 {
		t.Fatalf("wrong password accepted: %+v", m)
	}
	// forged username without server-derived password
	forged := newTurnClient(t, r.TURNAddr, strconv.FormatInt(time.Now().Add(time.Hour).Unix(), 10)+":evil", "guess")
	if m := forged.allocate(); m == nil || m.typ != 0x0113 {
		t.Fatalf("forged creds accepted: %+v", m)
	}
	// expired credentials
	ue, pe := creds(r, "old", -time.Minute)
	exp := newTurnClient(t, r.TURNAddr, ue, pe)
	if m := exp.allocate(); m == nil || m.typ == 0x0103 {
		t.Fatalf("expired creds accepted: %+v", m)
	}
	// good creds work
	good := newTurnClient(t, r.TURNAddr, u, p)
	if m := good.allocate(); m == nil || m.typ != 0x0103 {
		t.Fatalf("valid creds rejected: %+v", m)
	}
	// non-UDP transport request refused
	g2 := newTurnClient(t, r.TURNAddr, u, p)
	var tx [12]byte
	g2.c.Write(newStun(mAllocate, tx).add(aReqTransport, []byte{6, 0, 0, 0}).finish(nil))
	m := g2.recv(time.Second)
	g2.nonce = string(m.attrs[aNonce])
	if m := g2.authed(mAllocate, func(sb *stunBuilder) { sb.add(aReqTransport, []byte{6, 0, 0, 0}) }); m == nil || m.typ == 0x0103 {
		t.Fatalf("tcp transport accepted: %+v", m)
	}
}

func TestTURNCredsEndpointNeedsIdentity(t *testing.T) {
	r, _, _ := turnPair(t)
	id := newIdent()
	uri := "/v1/turn/creds"
	req := id.req("POST", "http://"+r.HTTPAddr+uri, uri, nil, time.Now().UnixMilli())
	c, body := doNoFatal(req)
	if c != 200 {
		t.Fatalf("creds status %d %s", c, body)
	}
	var out struct{ Username, Password string }
	json.Unmarshal(body, &out)
	if out.Username == "" || out.Password != r.S.turn.password(out.Username) || !bytes.HasSuffix([]byte(out.Username), []byte(hex.EncodeToString(id.pub))) {
		t.Fatalf("bad creds %+v", out)
	}
	rq, _ := newReq("POST", "http://"+r.HTTPAddr+uri)
	if c, _ := doNoFatal(rq); c != 401 {
		t.Fatalf("unauthenticated creds request got %d", c)
	}
}

func newReq(method, url string) (*http.Request, error) { return http.NewRequest(method, url, nil) }

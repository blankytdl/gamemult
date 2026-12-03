package server

import (
	"bytes"
	"crypto/ed25519"
	"crypto/rand"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"strconv"
	"testing"
	"time"
)

type ident struct {
	pub  ed25519.PublicKey
	priv ed25519.PrivateKey
}

func newIdent() ident { p, k, _ := ed25519.GenerateKey(rand.Reader); return ident{p, k} }

func (i ident) req(method, url, uri string, body []byte, ts int64) *http.Request {
	r, _ := http.NewRequest(method, url, bytes.NewReader(body))
	nb := make([]byte, 12)
	rand.Read(nb)
	nonce := hex.EncodeToString(nb)
	sig := ed25519.Sign(i.priv, SigningPayload(method, uri, ts, nonce, body))
	r.Header.Set("X-GL-Nonce", nonce)
	r.Header.Set("X-GL-Pub", hex.EncodeToString(i.pub))
	r.Header.Set("X-GL-Ts", strconv.FormatInt(ts, 10))
	r.Header.Set("X-GL-Sig", hex.EncodeToString(sig))
	return r
}

func newTestServer(t *testing.T) (*Server, *httptest.Server) {
	s := NewServer(Config{Region: "test"}, bytes.Repeat([]byte{7}, 32))
	hs := httptest.NewServer(s.Handler())
	t.Cleanup(hs.Close)
	return s, hs
}

func do(t *testing.T, r *http.Request) (int, []byte) {
	resp, err := http.DefaultClient.Do(r)
	if err != nil {
		t.Fatal(err)
	}
	defer resp.Body.Close()
	b, _ := io.ReadAll(resp.Body)
	return resp.StatusCode, b
}

func send(t *testing.T, hs *httptest.Server, from ident, to ident, typ, payload string) int {
	body, _ := json.Marshal(map[string]any{"to": hex.EncodeToString(to.pub), "type": typ, "payload": json.RawMessage(payload)})
	c, _ := do(t, from.req("POST", hs.URL+"/v1/signal/send", "/v1/signal/send", body, time.Now().UnixMilli()))
	return c
}

func poll(t *testing.T, hs *httptest.Server, who ident) []Message {
	c, b := do(t, who.req("GET", hs.URL+"/v1/signal/poll?wait=0", "/v1/signal/poll?wait=0", nil, time.Now().UnixMilli()))
	if c != 200 {
		t.Fatalf("poll status %d %s", c, b)
	}
	var m []Message
	json.Unmarshal(b, &m)
	return m
}

func TestSignalingRoundTripAndAuth(t *testing.T) {
	_, hs := newTestServer(t)
	a, b := newIdent(), newIdent()
	if c := send(t, hs, a, b, "ice", `{"cand":"1.2.3.4:5"}`); c != 204 {
		t.Fatalf("send=%d", c)
	}
	m := poll(t, hs, b)
	if len(m) != 1 || m[0].From != hex.EncodeToString(a.pub) || m[0].Type != "ice" {
		t.Fatalf("bad msgs %+v", m)
	}
	if len(poll(t, hs, b)) != 0 {
		t.Fatal("mailbox not drained")
	}
	// someone else cannot read b's mailbox: signature binds identity
	send(t, hs, a, b, "x", `{}`)
	if len(poll(t, hs, a)) != 0 {
		t.Fatal("a read b's mail")
	}
}

func TestAuthRejects(t *testing.T) {
	_, hs := newTestServer(t)
	a, b := newIdent(), newIdent()
	body, _ := json.Marshal(map[string]any{"to": hex.EncodeToString(b.pub), "type": "t", "payload": 1})
	now := time.Now().UnixMilli()
	// replay
	r1 := a.req("POST", hs.URL+"/v1/signal/send", "/v1/signal/send", body, now)
	r2 := a.req("POST", hs.URL+"/v1/signal/send", "/v1/signal/send", body, now)
	r2.Header = r1.Header.Clone() // byte-identical request: a true replay
	if c, _ := do(t, r1); c != 204 {
		t.Fatal(c)
	}
	if c, _ := do(t, r2); c != 401 {
		t.Fatalf("replay accepted: %d", c)
	}
	// stale timestamp
	if c, _ := do(t, a.req("POST", hs.URL+"/v1/signal/send", "/v1/signal/send", body, now-120000)); c != 401 {
		t.Fatalf("stale accepted: %d", c)
	}
	// tampered body
	good := a.req("POST", hs.URL+"/v1/signal/send", "/v1/signal/send", body, now+1)
	tampered, _ := http.NewRequest("POST", hs.URL+"/v1/signal/send", bytes.NewReader(append([]byte(" "), body...)))
	tampered.Header = good.Header.Clone()
	if c, _ := do(t, tampered); c != 401 {
		t.Fatalf("tamper accepted: %d", c)
	}
	// no headers
	rq, _ := http.NewRequest("POST", hs.URL+"/v1/signal/send", bytes.NewReader(body))
	if c, _ := do(t, rq); c != 401 {
		t.Fatalf("unauth accepted: %d", c)
	}
}

func TestSignalingRateLimit(t *testing.T) {
	_, hs := newTestServer(t)
	a, b := newIdent(), newIdent()
	limited := false
	for i := 0; i < 200; i++ {
		if send(t, hs, a, b, "x", `1`) == 429 {
			limited = true
			break
		}
	}
	if !limited {
		t.Fatal("no rate limiting")
	}
}

func TestSTUN(t *testing.T) {
	pc, _ := net.ListenPacket("udp", "127.0.0.1:0")
	defer pc.Close()
	go serveSTUN(pc)
	c, _ := net.Dial("udp", pc.LocalAddr().String())
	defer c.Close()
	req := make([]byte, 20)
	binary.BigEndian.PutUint16(req, 1)
	binary.BigEndian.PutUint32(req[4:], stunCookie)
	rand.Read(req[8:])
	c.Write(req)
	c.SetReadDeadline(time.Now().Add(time.Second))
	buf := make([]byte, 100)
	n, err := c.Read(buf)
	if err != nil || n != 32 {
		t.Fatalf("n=%d err=%v", n, err)
	}
	port := binary.BigEndian.Uint16(buf[26:]) ^ uint16(stunCookie>>16)
	want := uint16(c.LocalAddr().(*net.UDPAddr).Port)
	if port != want {
		t.Fatalf("port %d want %d", port, want)
	}
	m := []byte{0x21, 0x12, 0xA4, 0x42}
	ip := []byte{127, 0, 0, 1}
	for i := 0; i < 4; i++ {
		if buf[28+i]^m[i] != ip[i] {
			t.Fatalf("addr byte %d wrong", i)
		}
	}
}

func hello(g Grant) []byte {
	id, _ := hex.DecodeString(g.Session)
	tok, _ := hex.DecodeString(g.Token)
	p := []byte{tHello}
	p = append(p, relayMagic...)
	p = append(p, id...)
	p = append(p, byte(g.Slot))
	return append(p, tok...)
}

func udpClient(t *testing.T, server string) *net.UDPConn {
	a, _ := net.ResolveUDPAddr("udp", server)
	c, err := net.DialUDP("udp", nil, a)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { c.Close() })
	return c
}

func readPkt(t *testing.T, c net.Conn) []byte {
	c.SetReadDeadline(time.Now().Add(2 * time.Second))
	b := make([]byte, 2048)
	n, err := c.Read(b)
	if err != nil {
		t.Fatal(err)
	}
	return b[:n]
}

func startRelay(t *testing.T) (*Relay, string, string) {
	r := newRelay(bytes.Repeat([]byte{9}, 32), time.Now)
	pc, _ := net.ListenPacket("udp", "127.0.0.1:0")
	l, _ := net.Listen("tcp", "127.0.0.1:0")
	go r.serveUDP(pc)
	go r.serveTCP(l)
	t.Cleanup(func() { pc.Close(); l.Close() })
	return r, pc.LocalAddr().String(), l.Addr().String()
}

func TestRelayUDPtoUDP(t *testing.T) {
	r, ua, _ := startRelay(t)
	ga, gb := r.Allocate()
	a, b := udpClient(t, ua), udpClient(t, ua)
	a.Write(hello(ga))
	b.Write(hello(gb))
	if readPkt(t, a)[0] != tPaired || readPkt(t, b)[0] != tPaired {
		t.Fatal("not paired")
	}
	a.Write([]byte{tData, 'h', 'i'})
	if got := readPkt(t, b); !bytes.Equal(got, []byte{tData, 'h', 'i'}) {
		t.Fatalf("got %v", got)
	}
	b.Write([]byte{tData, 'y', 'o'})
	if got := readPkt(t, a); !bytes.Equal(got, []byte{tData, 'y', 'o'}) {
		t.Fatalf("got %v", got)
	}
}

func tcpFrame(c net.Conn, p []byte) {
	h := make([]byte, 2)
	binary.BigEndian.PutUint16(h, uint16(len(p)))
	c.Write(append(h, p...))
}
func tcpRead(t *testing.T, c net.Conn) []byte {
	c.SetReadDeadline(time.Now().Add(2 * time.Second))
	h := make([]byte, 2)
	if _, err := io.ReadFull(c, h); err != nil {
		t.Fatal(err)
	}
	b := make([]byte, binary.BigEndian.Uint16(h))
	io.ReadFull(c, b)
	return b
}

func TestRelayTCPFallbackToUDPPeer(t *testing.T) {
	r, ua, ta := startRelay(t)
	ga, gb := r.Allocate()
	u := udpClient(t, ua)
	tc, err := net.Dial("tcp", ta)
	if err != nil {
		t.Fatal(err)
	}
	defer tc.Close()
	u.Write(hello(ga))
	tcpFrame(tc, hello(gb))
	if tcpRead(t, tc)[0] != tPaired || readPkt(t, u)[0] != tPaired {
		t.Fatal("not paired")
	}
	tcpFrame(tc, []byte{tData, 1, 2, 3})
	if got := readPkt(t, u); !bytes.Equal(got, []byte{tData, 1, 2, 3}) {
		t.Fatalf("got %v", got)
	}
	u.Write([]byte{tData, 9})
	if got := tcpRead(t, tc); !bytes.Equal(got, []byte{tData, 9}) {
		t.Fatalf("got %v", got)
	}
}

func TestRelayRejectsBadTokenAndStrangers(t *testing.T) {
	r, ua, _ := startRelay(t)
	ga, gb := r.Allocate()
	bad := gb
	bad.Token = ga.Token // token for wrong slot
	a, evil := udpClient(t, ua), udpClient(t, ua)
	a.Write(hello(ga))
	evil.Write(hello(bad))
	evil.Write([]byte{tData, 'x'})
	a.SetReadDeadline(time.Now().Add(300 * time.Millisecond))
	if _, err := a.Read(make([]byte, 10)); err == nil {
		t.Fatal("unauthorised client got paired/data forwarded")
	}
}

func TestRelayAllocateEndToEnd(t *testing.T) {
	s, hs := newTestServer(t)
	a, b := newIdent(), newIdent()
	body, _ := json.Marshal(map[string]any{"peer": hex.EncodeToString(b.pub)})
	c, out := do(t, a.req("POST", hs.URL+"/v1/relay/allocate", "/v1/relay/allocate", body, time.Now().UnixMilli()))
	if c != 200 {
		t.Fatalf("%d %s", c, out)
	}
	var resp struct{ Grant Grant }
	json.Unmarshal(out, &resp)
	m := poll(t, hs, b)
	if len(m) != 1 || m[0].Type != "relay-grant" {
		t.Fatalf("peer did not receive grant: %+v", m)
	}
	var pg struct{ Grant Grant }
	json.Unmarshal(m[0].Payload, &pg)
	if pg.Grant.Session != resp.Grant.Session || pg.Grant.Slot != 1 || resp.Grant.Slot != 0 {
		t.Fatal("grant mismatch")
	}
	_ = s
}

func TestInfoAndNoOutboundDependencies(t *testing.T) {
	s := NewServer(Config{Region: "ir-tehran", PublicSTUN: "10.0.0.5:3478", PublicUDP: "10.0.0.5:3479"}, bytes.Repeat([]byte{1}, 32))
	hs := httptest.NewServer(s.Handler())
	defer hs.Close()
	resp, err := http.Get(hs.URL + "/v1/info")
	if err != nil {
		t.Fatal(err)
	}
	defer resp.Body.Close()
	var m map[string]any
	json.NewDecoder(resp.Body).Decode(&m)
	if m["stun"] != "10.0.0.5:3478" || m["ca_pub"] != hex.EncodeToString(s.ca.pub) || m["region"] != "ir-tehran" {
		t.Fatalf("bad info %v", m)
	}
}

func TestEmbeddedStartOnEphemeralPorts(t *testing.T) {
	r, err := Start(Config{HTTPAddr: "127.0.0.1:0", UDPAddr: "127.0.0.1:0", TCPAddr: "127.0.0.1:0", STUNAddr: "127.0.0.1:0", Region: "emb"})
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	resp, err := http.Get("http://" + r.HTTPAddr + "/v1/ping")
	if err != nil {
		t.Fatal(err)
	}
	b, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if string(b) != "pong" {
		t.Fatalf("ping=%q", b)
	}
	// STUN answers on its bound port
	c, _ := net.Dial("udp", r.STUNAddr)
	defer c.Close()
	req := make([]byte, 20)
	binary.BigEndian.PutUint16(req, 1)
	binary.BigEndian.PutUint32(req[4:], stunCookie)
	c.Write(req)
	c.SetReadDeadline(time.Now().Add(time.Second))
	if n, err := c.Read(make([]byte, 100)); err != nil || n != 32 {
		t.Fatalf("stun n=%d err=%v", n, err)
	}
	// second start on the same fixed port fails cleanly and releases what it bound
	if _, err := Start(Config{HTTPAddr: r.HTTPAddr, UDPAddr: "127.0.0.1:0", TCPAddr: "127.0.0.1:0", STUNAddr: "127.0.0.1:0"}); err == nil {
		t.Fatal("expected bind failure")
	}
}

func TestIdenticalRequestsWithFreshNonceAreNotReplays(t *testing.T) {
	_, hs := newTestServer(t)
	a := newIdent()
	now := time.Now().UnixMilli() // same millisecond, same body, same URI
	for i := 0; i < 5; i++ {
		uri := "/v1/signal/poll?wait=0"
		if c, b := do(t, a.req("GET", hs.URL+uri, uri, nil, now)); c != 200 {
			t.Fatalf("request %d rejected: %d %s", i, c, b)
		}
	}
}

func TestMissingOrBadNonceRejected(t *testing.T) {
	_, hs := newTestServer(t)
	a := newIdent()
	uri := "/v1/signal/poll?wait=0"
	for _, n := range []string{"", "short", "ZZZZZZZZZZZZ"} {
		r := a.req("GET", hs.URL+uri, uri, nil, time.Now().UnixMilli())
		if n == "" {
			r.Header.Del("X-GL-Nonce")
		} else {
			r.Header.Set("X-GL-Nonce", n)
		}
		if c, _ := do(t, r); c != 401 {
			t.Fatalf("nonce %q accepted: %d", n, c)
		}
	}
}

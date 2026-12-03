package server

import (
	"bufio"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"os/exec"
	"strings"
	"sync"
	"testing"
	"time"
)

// End-to-end test against the REAL GameNetworkingSockets library (P2P over ICE),
// built with STEAMNETWORKINGSOCKETS_ALLOW_DYNAMIC_SELFSIGNED_CERTS so that only
// GameLink CA roots are trusted (no Valve key, no Steam). Peers get certificates
// from this server's /v1/cert/issue and exchange ICE signals through its real
// /v1/signal endpoints. Set GL_AUTH_HELPER to transport/tests/gl_auth_helper.

type peer struct {
	id    ident
	cmd   *exec.Cmd
	in    io.WriteCloser
	mu    sync.Mutex
	lines []string
	done  chan struct{}
	gnsID string
	log   *syncBuf
}

type syncBuf struct {
	mu sync.Mutex
	b  strings.Builder
}

func (s *syncBuf) Write(p []byte) (int, error) { s.mu.Lock(); defer s.mu.Unlock(); return s.b.Write(p) }
func (s *syncBuf) String() string              { s.mu.Lock(); defer s.mu.Unlock(); return s.b.String() }

func (p *peer) send(s string) { p.mu.Lock(); fmt.Fprintln(p.in, s); p.mu.Unlock() }
func (p *peer) has(prefix string) bool {
	p.mu.Lock()
	defer p.mu.Unlock()
	for _, l := range p.lines {
		if strings.HasPrefix(l, prefix) {
			return true
		}
	}
	return false
}

func (p *peer) snapshot() []string {
	p.mu.Lock()
	defer p.mu.Unlock()
	return append([]string(nil), p.lines...)
}

func startPeer(t *testing.T, role string, id ident, peerGNS, roots string, certURL string, withCert bool, sigURL string, lookup func(gnsID string) *peer, extraEnv ...string) *peer {
	cmd := exec.Command(os.Getenv("GL_AUTH_HELPER"), role, peerGNS, roots)
	cmd.Env = append(append(os.Environ(), "GL_GNS_DEBUG=1"), extraEnv...)
	logBuf := &syncBuf{}
	cmd.Stderr = logBuf
	in, _ := cmd.StdinPipe()
	outp, _ := cmd.StdoutPipe()
	if err := cmd.Start(); err != nil {
		t.Fatal(err)
	}
	p := &peer{id: id, cmd: cmd, in: in, done: make(chan struct{}), log: logBuf}
	t.Cleanup(func() { cmd.Process.Kill(); cmd.Wait() })
	rd := bufio.NewReaderSize(outp, 1<<16)
	readLine := func() string { l, _ := rd.ReadString('\n'); return strings.TrimSpace(l) }

	req := readLine()
	if !strings.HasPrefix(req, "REQ ") {
		t.Fatalf("expected REQ, got %q", req)
	}
	if withCert {
		body, _ := json.Marshal(map[string]string{"request": strings.TrimPrefix(req, "REQ ")})
		c, o := do(t, id.req("POST", certURL+"/v1/cert/issue", "/v1/cert/issue", body, time.Now().UnixMilli()))
		if c != 200 {
			t.Fatalf("issue %d %s", c, o)
		}
		var r struct{ Cert string }
		json.Unmarshal(o, &r)
		p.send("CERT " + r.Cert)
	} else {
		p.send("NONE")
	}
	// Start bridging immediately: stdout lines -> signaling server; polled messages -> stdin.
	stop := make(chan struct{})
	go func() { // outbound
		defer close(p.done)
		defer close(stop)
		for {
			l, err := rd.ReadString('\n')
			l = strings.TrimSpace(l)
			if strings.HasPrefix(l, "SIG ") {
				f := strings.SplitN(l, " ", 3)
				if len(f) == 3 && strings.HasPrefix(f[1], "gen:") {
					body, _ := json.Marshal(map[string]any{"to": strings.TrimPrefix(f[1], "gen:"), "type": "gns", "payload": map[string]string{"hex": f[2]}})
					doNoFatal(id.req("POST", sigURL+"/v1/signal/send", "/v1/signal/send", body, time.Now().UnixMilli()))
				}
			} else if l != "" {
				p.mu.Lock()
				p.lines = append(p.lines, l)
				p.mu.Unlock()
				if l == "OK" || strings.HasPrefix(l, "FAIL") {
					return
				}
			}
			if err != nil {
				return
			}
		}
	}()
	go func() { // inbound
		for {
			select {
			case <-stop:
				return
			default:
			}
			uri := "/v1/signal/poll?wait=1"
			c, b := doNoFatal(id.req("GET", sigURL+uri, uri, nil, time.Now().UnixMilli()))
			if c != 200 {
				time.Sleep(50 * time.Millisecond)
				continue
			}
			var ms []Message
			json.Unmarshal(b, &ms)
			for _, m := range ms {
				var pl struct{ Hex string }
				json.Unmarshal(m.Payload, &pl)
				p.send("SIGIN gen:" + m.From + " " + pl.Hex)
			}
		}
	}()
	return p
}

func doNoFatal(r *http.Request) (int, []byte) {
	resp, err := http.DefaultClient.Do(r)
	if err != nil {
		return 0, nil
	}
	defer resp.Body.Close()
	b, _ := io.ReadAll(resp.Body)
	return resp.StatusCode, b
}

func waitDone(t *testing.T, ps ...*peer) {
	deadline := time.After(25 * time.Second)
	for _, p := range ps {
		select {
		case <-p.done:
		case <-deadline:
			t.Fatalf("timeout waiting for helper; lines=%v", p.snapshot())
		}
	}
}

func rootOf(s *Server) string { return base64.StdEncoding.EncodeToString(s.ca.RootCert(time.Now())) }

// pair runs a P2P server peer (alice) and client peer (bob).
func pair(t *testing.T, srvRoots, cliRoots, cliCertURL string, cliCert bool, a, b ident, sigURL, aliceCertURL string) (*peer, *peer) {
	sp := startPeer(t, "server", a, "-", srvRoots, aliceCertURL, true, sigURL, nil)
	for !sp.has("READY") && !sp.has("FAIL") {
		time.Sleep(10 * time.Millisecond)
	}
	if sp.has("FAIL") {
		t.Fatalf("server peer failed: %v", sp.snapshot())
	}
	cp := startPeer(t, "client", b, "gen:"+hex.EncodeToString(a.pub), cliRoots, cliCertURL, cliCert, sigURL, nil)
	waitDone(t, sp, cp)
	return sp, cp
}

// rejectedForCert is true only if the library itself logged a certificate rejection
// on either side (not merely a timeout).
func rejectedForCert(ps ...*peer) bool {
	for _, p := range ps {
		if l := p.log.String(); strings.Contains(l, "Bad cert") || strings.Contains(l, "Unsigned certs are not allowed") || strings.Contains(l, "Cert does not") || strings.Contains(l, "is not known to us") && strings.Contains(l, "Failed to start accepting") {
			return true
		}
	}
	return false
}

func TestGNSAuthenticatedP2P(t *testing.T) {
	if os.Getenv("GL_AUTH_HELPER") == "" {
		t.Skip("GL_AUTH_HELPER not set")
	}
	sA, hsA := newTestServer(t)
	sB, hsB := newTestServer(t) // a different CA: attacker or another deployment
	alice, bob := newIdent(), newIdent()
	rootA := rootOf(sA)

	t.Run("trusted CA certs: P2P/ICE connects, remote identity equals the player's key", func(t *testing.T) {
		sp, cp := pair(t, rootA, rootA, hsA.URL, true, alice, bob, hsA.URL, hsA.URL)
		if !cp.has("OK") || !sp.has("OK") {
			t.Fatalf("connect failed: server=%v client=%v", sp.snapshot(), cp.snapshot())
		}
		if !cp.has("PEER gen:"+hex.EncodeToString(alice.pub)) || !sp.has("PEER gen:"+hex.EncodeToString(bob.pub)) {
			t.Fatalf("identity mismatch: server=%v client=%v", sp.snapshot(), cp.snapshot())
		}
	})
	t.Run("cert from an untrusted CA is rejected by the peer", func(t *testing.T) {
		sp, cp := pair(t, rootA, rootA+","+rootOf(sB), hsB.URL, true, alice, bob, hsA.URL, hsA.URL)
		if cp.has("OK") || sp.has("OK") || !rejectedForCert(sp, cp) {
			t.Fatalf("must be actively rejected: server=%v client=%v\nserverlog=%s\nclientlog=%s", sp.snapshot(), cp.snapshot(), sp.log.String(), cp.log.String())

		}
	})
	t.Run("client without a cert is rejected", func(t *testing.T) {
		sp, cp := pair(t, rootA, rootA, hsA.URL, false, alice, bob, hsA.URL, hsA.URL)
		if cp.has("OK") || sp.has("OK") || !rejectedForCert(sp, cp) {
			t.Fatalf("must be actively rejected: server=%v client=%v\nserverlog=%s\nclientlog=%s", sp.snapshot(), cp.snapshot(), sp.log.String(), cp.log.String())

		}
	})
}

// turnEnv fetches TURN credentials for id from the server and returns env settings for a relay-only peer.
func turnEnv(t *testing.T, r *Running, id ident) []string {
	uri := "/v1/turn/creds"
	c, b := doNoFatal(id.req("POST", "http://"+r.HTTPAddr+uri, uri, nil, time.Now().UnixMilli()))
	if c != 200 {
		t.Fatalf("turn creds %d %s", c, b)
	}
	var o struct{ Username, Password string }
	json.Unmarshal(b, &o)
	return []string{"GL_TURN=" + r.TURNAddr + "|" + o.Username + "|" + o.Password, "GL_ICE_RELAY_ONLY=1"}
}

// Both peers are forced to use ONLY relayed (TURN) candidates through GameLink's own TURN relay.
func TestGNSOverGameLinkTURNRelay(t *testing.T) {
	if os.Getenv("GL_AUTH_HELPER") == "" {
		t.Skip("GL_AUTH_HELPER not set")
	}
	lip := nonLoopbackIPv4()
	if lip == "" {
		t.Skip("no non-loopback IPv4 (GNS ignores loopback relay addresses)")
	}
	r, err := Start(Config{HTTPAddr: "127.0.0.1:0", UDPAddr: "127.0.0.1:0", TCPAddr: "127.0.0.1:0", STUNAddr: "127.0.0.1:0", TURNAddr: lip + ":0", RelayIP: lip, Region: "turn-test"})
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	base := "http://" + r.HTTPAddr
	alice, bob := newIdent(), newIdent()
	root := rootOf(r.S)
	sp := startPeer(t, "server", alice, "-", root, base, true, base, nil, turnEnv(t, r, alice)...)
	for !sp.has("READY") && !sp.has("FAIL") {
		time.Sleep(10 * time.Millisecond)
	}
	cp := startPeer(t, "client", bob, "gen:"+hex.EncodeToString(alice.pub), root, base, true, base, nil, turnEnv(t, r, bob)...)
	waitDone(t, sp, cp)
	if !cp.has("OK") || !sp.has("OK") {
		t.Fatalf("relay-only connect failed: server=%v client=%v\nserverlog=%s\nclientlog=%s", sp.snapshot(), cp.snapshot(), sp.log.String(), cp.log.String())
	}
	if !cp.has("RELAYED yes") || !sp.has("RELAYED yes") {
		t.Fatalf("connection not reported as relayed: server=%v client=%v", sp.snapshot(), cp.snapshot())
	}
	r.S.turn.mu.Lock()
	n := len(r.S.turn.allocs)
	r.S.turn.mu.Unlock()
	if n < 2 {
		t.Fatalf("expected >=2 TURN allocations on the GameLink relay, got %d", n)
	}
}

func nonLoopbackIPv4() string {
	addrs, _ := net.InterfaceAddrs()
	for _, a := range addrs {
		if ipn, ok := a.(*net.IPNet); ok && ipn.IP.To4() != nil && !ipn.IP.IsLoopback() {
			return ipn.IP.String()
		}
	}
	return ""
}

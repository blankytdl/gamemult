package server

import (
	"bufio"
	"encoding/hex"
	"net"
	"os"
	"os/exec"
	"strconv"
	"strings"
	"sync"
	"testing"
	"time"
)

// End-to-end tests of the C++ client transport (transport/src/transport.cpp) via the gl_peer CLI against this
// server. Set GL_PEER to the compiled gl_peer binary.

type cliPeer struct {
	cmd   *exec.Cmd
	mu    sync.Mutex
	lines []string
	done  chan struct{}
}

func (p *cliPeer) has(prefix string) bool { return p.find(prefix) != "" }
func (p *cliPeer) find(prefix string) string {
	p.mu.Lock()
	defer p.mu.Unlock()
	for _, l := range p.lines {
		if strings.HasPrefix(l, prefix) {
			return l
		}
	}
	return ""
}
func (p *cliPeer) all() []string {
	p.mu.Lock()
	defer p.mu.Unlock()
	return append([]string(nil), p.lines...)
}
func (p *cliPeer) wait(t *testing.T, d time.Duration) {
	select {
	case <-p.done:
	case <-time.After(d):
		p.cmd.Process.Kill()
		t.Fatalf("peer timed out; output=%v", p.all())
	}
}

func startCLI(t *testing.T, args ...string) *cliPeer {
	cmd := exec.Command(os.Getenv("GL_PEER"), args...)
	out, _ := cmd.StdoutPipe()
	if err := cmd.Start(); err != nil {
		t.Fatal(err)
	}
	p := &cliPeer{cmd: cmd, done: make(chan struct{})}
	t.Cleanup(func() { cmd.Process.Kill(); <-p.done }) // only the reader goroutine calls Wait
	go func() {
		defer close(p.done)
		sc := bufio.NewScanner(out)
		for sc.Scan() {
			p.mu.Lock()
			p.lines = append(p.lines, strings.TrimSpace(sc.Text()))
			p.mu.Unlock()
		}
		cmd.Wait()
	}()
	return p
}

func hostPort(addr string) (string, string) { h, p, _ := net.SplitHostPort(addr); return h, p }

func waitLine(t *testing.T, p *cliPeer, prefix string, d time.Duration) string {
	end := time.Now().Add(d)
	for time.Now().Before(end) {
		if l := p.find(prefix); l != "" {
			return l
		}
		time.Sleep(20 * time.Millisecond)
	}
	t.Fatalf("no %q line; output=%v", prefix, p.all())
	return ""
}

func needPeer(t *testing.T) {
	if os.Getenv("GL_PEER") == "" {
		t.Skip("GL_PEER not set")
	}
}

func caPub(r *Running) string { return hex.EncodeToString(r.S.ca.pub) }

func TestClientTransportDirectWithPinnedCA(t *testing.T) {
	needPeer(t)
	r, err := Start(Config{HTTPAddr: "127.0.0.1:0", UDPAddr: "127.0.0.1:0", TCPAddr: "127.0.0.1:0", STUNAddr: "127.0.0.1:0", PublicSTUN: "", Region: "c"})
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	h, port := hostPort(r.HTTPAddr)
	srv := startCLI(t, "--host", h, "--port", port, "--pin", caPub(r), "--listen")
	id := strings.TrimPrefix(waitLine(t, srv, "ID ", 5*time.Second), "ID ")
	waitLine(t, srv, "READY", 5*time.Second)
	cli := startCLI(t, "--host", h, "--port", port, "--pin", caPub(r), "--connect", id)
	cli.wait(t, 25*time.Second)
	if !cli.has("OK") || !cli.has("CONNECTED "+id) {
		t.Fatalf("client failed: %v", cli.all())
	}
	if !cli.has("CONNECTED " + id + " relayed=0") {
		t.Fatalf("expected a direct connection: %v", cli.all())
	}
	if !strings.Contains(cli.find("STATS "), "relayed=0") {
		t.Fatalf("stats missing/relayed: %v", cli.all())
	}
	cid := strings.TrimPrefix(cli.find("ID "), "ID ")
	waitLine(t, srv, "CONNECTED "+cid, 3*time.Second) // server saw the client's authenticated key
}

func TestClientTransportRejectsWrongCAAndDeadServer(t *testing.T) {
	needPeer(t)
	r, err := Start(Config{HTTPAddr: "127.0.0.1:0", UDPAddr: "127.0.0.1:0", TCPAddr: "127.0.0.1:0", STUNAddr: "127.0.0.1:0"})
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	h, port := hostPort(r.HTTPAddr)
	imp := startCLI(t, "--host", h, "--port", port, "--pin", strings.Repeat("ab", 32), "--listen")
	imp.wait(t, 10*time.Second)
	if l := imp.find("ERROR "); !strings.Contains(l, "does not match the invite") || imp.has("READY") {
		t.Fatalf("impostor server must be refused: %v", imp.all())
	}
	t0 := time.Now()
	dead := startCLI(t, "--host", "127.0.0.1", "--port", "1", "--listen")
	dead.wait(t, 15*time.Second)
	if !strings.Contains(dead.find("ERROR "), "cannot reach") || time.Since(t0) > 8*time.Second {
		t.Fatalf("dead server: %v after %v", dead.all(), time.Since(t0))
	}
}

func TestClientTransportRelayOnlyThroughTURN(t *testing.T) {
	needPeer(t)
	lip := nonLoopbackIPv4()
	if lip == "" {
		t.Skip("no non-loopback IPv4")
	}
	r, err := Start(Config{HTTPAddr: "127.0.0.1:0", UDPAddr: "127.0.0.1:0", TCPAddr: "127.0.0.1:0", STUNAddr: "127.0.0.1:0", TURNAddr: lip + ":0", PublicTURN: "", RelayIP: lip})
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	h, port := hostPort(r.HTTPAddr)
	srv := startCLI(t, "--host", h, "--port", port, "--pin", caPub(r), "--listen", "--relay-only")
	id := strings.TrimPrefix(waitLine(t, srv, "ID ", 5*time.Second), "ID ")
	waitLine(t, srv, "READY", 5*time.Second)
	cli := startCLI(t, "--host", h, "--port", port, "--pin", caPub(r), "--connect", id, "--relay-only")
	cli.wait(t, 25*time.Second)
	if !cli.has("OK") || !cli.has("CONNECTED "+id+" relayed=1") {
		t.Fatalf("relay-only connection failed: %v", cli.all())
	}
	r.S.turn.mu.Lock()
	n := len(r.S.turn.allocs)
	r.S.turn.mu.Unlock()
	if n < 2 {
		t.Fatalf("expected TURN allocations on our relay, got %d", n)
	}
}

func TestClientTransportCertificateRefreshAcrossExpiry(t *testing.T) {
	needPeer(t)
	if testing.Short() {
		t.Skip("slow")
	}
	r, err := Start(Config{HTTPAddr: "127.0.0.1:0", UDPAddr: "127.0.0.1:0", TCPAddr: "127.0.0.1:0", STUNAddr: "127.0.0.1:0", CertLifetime: 15 * time.Second})
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	h, port := hostPort(r.HTTPAddr)
	srv := startCLI(t, "--host", h, "--port", port, "--pin", caPub(r), "--listen", "--hold", "28")
	id := strings.TrimPrefix(waitLine(t, srv, "ID ", 5*time.Second), "ID ")
	waitLine(t, srv, "READY", 5*time.Second)
	// the client starts now but connects at t=19s, i.e. AFTER both original 15 s certificates expired
	cli := startCLI(t, "--host", h, "--port", port, "--pin", caPub(r), "--connect", id, "--connect-after", "19")
	cli.wait(t, 40*time.Second)
	if !cli.has("OK") {
		t.Fatalf("connection after the original certs expired failed (refresh broken): %v", cli.all())
	}
	srv.wait(t, 40*time.Second)
	n, _ := strconv.Atoi(strings.TrimPrefix(srv.find("REFRESHES "), "REFRESHES "))
	if n < 1 || r.S.CertsIssued() < 4 {
		t.Fatalf("expected refreshes: server refreshes=%d, certs issued=%d", n, r.S.CertsIssued())
	}
}

// Control: the same scenario with refresh disabled must FAIL, proving the refresh test above is meaningful.
func TestClientTransportWithoutRefreshFailsAfterExpiry(t *testing.T) {
	needPeer(t)
	if testing.Short() {
		t.Skip("slow")
	}
	r, err := Start(Config{HTTPAddr: "127.0.0.1:0", UDPAddr: "127.0.0.1:0", TCPAddr: "127.0.0.1:0", STUNAddr: "127.0.0.1:0", CertLifetime: 8 * time.Second})
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	h, port := hostPort(r.HTTPAddr)
	srv := startCLI(t, "--host", h, "--port", port, "--pin", caPub(r), "--listen", "--hold", "20", "--refresh-percent", "100000")
	id := strings.TrimPrefix(waitLine(t, srv, "ID ", 5*time.Second), "ID ")
	waitLine(t, srv, "READY", 5*time.Second)
	cli := startCLI(t, "--host", h, "--port", port, "--pin", caPub(r), "--connect", id, "--connect-after", "11", "--refresh-percent", "100000")
	cli.wait(t, 40*time.Second)
	if cli.has("OK") {
		t.Fatalf("connected with expired certificates and no refresh: the expiry check is not effective: %v", cli.all())
	}
}

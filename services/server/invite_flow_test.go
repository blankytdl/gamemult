package server

import (
	"bufio"
	"encoding/hex"
	"io"
	"net"
	"os"
	"os/exec"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/gamelink/gamelink/pkg/invite"
)

// End-to-end test of gl::Engine (C++): Host() produces an invite (checked by the GO decoder), Join() needs only that
// code. Servers that are blackholed or refuse connections are skipped, the CA pinned in the invite is enforced, and
// expired / garbage / unreachable invites fail with clear errors.

func startEngine(t *testing.T, idFile string, args ...string) *vnode {
	cmd := exec.Command(os.Getenv("GL_VLAN_PEER"), append([]string{"--id", idFile}, args...)...)
	in, _ := cmd.StdinPipe()
	out, _ := cmd.StdoutPipe()
	if err := cmd.Start(); err != nil {
		t.Fatal(err)
	}
	n := &vnode{name: "engine", cmd: cmd, in: in, done: make(chan struct{})}
	t.Cleanup(func() { cmd.Process.Kill(); <-n.done })
	go func() {
		defer close(n.done)
		sc := bufio.NewScanner(out)
		sc.Buffer(make([]byte, 1<<20), 1<<20)
		for sc.Scan() {
			n.mu.Lock()
			n.lines = append(n.lines, strings.TrimSpace(sc.Text()))
			n.mu.Unlock()
		}
		cmd.Wait()
	}()
	return n
}

func waitEither(t *testing.T, n *vnode, d time.Duration, prefixes ...string) string {
	end := time.Now().Add(d)
	for time.Now().Before(end) {
		for _, p := range prefixes {
			if l := n.first(p); l != "" {
				return l
			}
		}
		time.Sleep(20 * time.Millisecond)
	}
	t.Fatalf("timed out waiting for %v; output=%v", prefixes, n.snapshot())
	return ""
}

func blackhole(t *testing.T) string {
	l, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	var mu sync.Mutex
	var conns []net.Conn
	go func() {
		for {
			c, err := l.Accept()
			if err != nil {
				return
			}
			mu.Lock()
			conns = append(conns, c)
			mu.Unlock()
			go io.Copy(io.Discard, c) // accepts and never answers, like a filtered international route
		}
	}()
	t.Cleanup(func() {
		l.Close()
		mu.Lock()
		for _, c := range conns {
			c.Close()
		}
		mu.Unlock()
	})
	return l.Addr().String()
}

func TestInviteFlowEndToEnd(t *testing.T) {
	if os.Getenv("GL_VLAN_PEER") == "" {
		t.Skip("GL_VLAN_PEER not set")
	}
	r, err := Start(Config{HTTPAddr: "127.0.0.1:0", UDPAddr: "127.0.0.1:0", TCPAddr: "127.0.0.1:0", STUNAddr: "127.0.0.1:0", Region: "inv"})
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	real, hole, dead := r.HTTPAddr, blackhole(t), "127.0.0.1:1"
	dir := t.TempDir()

	t0 := time.Now()
	H := startEngine(t, dir+"/h.id", "--engine-host", hole+","+dead+","+real)
	line := waitEither(t, H, 15*time.Second, "INVITE ", "ERROR")
	if !strings.HasPrefix(line, "INVITE ") {
		t.Fatalf("host failed: %v", H.snapshot())
	}
	code := strings.TrimPrefix(line, "INVITE ")
	hostStart := time.Since(t0)
	waitEither(t, H, 5*time.Second, "ID ")
	until(t, "host address", 5*time.Second, func() bool { return vip(H) == "10.77.0.1" })
	if !strings.Contains(H.first("EV SERVER "+real), "ms") || !strings.Contains(strings.Join(H.snapshot(), "\n"), "EV SERVER "+dead+" unreachable") {
		t.Fatalf("server probing not reported as expected: %v", H.snapshot())
	}

	// the GO decoder must understand the C++-made invite
	iv, err := invite.Decode(code, time.Now())
	if err != nil {
		t.Fatalf("Go cannot decode the C++ invite: %v", err)
	}
	if len(iv.Servers) != 3 || iv.Servers[2] != real || hex.EncodeToString(iv.CAPub[:]) != caPub(r) || hex.EncodeToString(iv.Host[:]) != strings.TrimPrefix(H.first("ID "), "ID ") {
		t.Fatalf("invite content wrong: %+v", iv)
	}
	if iv.Expires.IsZero() || time.Until(iv.Expires) > 70*time.Minute || time.Until(iv.Expires) < 50*time.Minute {
		t.Fatalf("expiry not set as configured: %v", iv.Expires)
	}

	t.Run("a joiner with only the invite code connects and exchanges packets", func(t *testing.T) {
		t1 := time.Now()
		J := startEngine(t, dir+"/j.id", "--engine-join", code)
		waitEither(t, J, 20*time.Second, "EV VIP ", "ERROR")
		if J.first("ERROR") != "" {
			t.Fatalf("join failed: %v", J.snapshot())
		}
		t.Logf("host ready in %.1f s, joiner connected in %.1f s", hostStart.Seconds(), time.Since(t1).Seconds())
		until(t, "peer events", 10*time.Second, func() bool { return H.count("EV PEER ") == 1 && J.count("EV PEER ") == 1 })
		p := udp("10.77.0.1", vip(J), 5000, []byte("host-to-joiner"))
		inject(H, p)
		until(t, "joiner receives", 5*time.Second, func() bool { return received(J, p) })
		q := udp(vip(J), "10.77.0.1", 5001, []byte("joiner-to-host"))
		inject(J, q)
		until(t, "host receives", 5*time.Second, func() bool { return received(H, q) })
	})
	t.Run("an invite naming a different CA is refused (impostor server)", func(t *testing.T) {
		bad := iv
		for i := range bad.CAPub {
			bad.CAPub[i] ^= 0xFF
		}
		c, _ := bad.Encode()
		J := startEngine(t, dir+"/j2.id", "--engine-join", c)
		l := waitEither(t, J, 20*time.Second, "ERROR", "EV VIP ")
		if !strings.Contains(l, "does not match the invite") {
			t.Fatalf("impostor must be refused: %v", J.snapshot())
		}
	})
	t.Run("expired, garbage and unreachable invites fail clearly", func(t *testing.T) {
		old := iv
		old.Expires = time.Now().Add(-time.Hour)
		cOld, _ := old.Encode()
		for name, tc := range map[string]struct{ code, want string }{"expired": {cOld, "expired"}, "garbage": {"hello-world", "not a GameLink invite"}} {
			J := startEngine(t, dir+"/j3.id", "--engine-join", tc.code)
			if l := waitEither(t, J, 10*time.Second, "ERROR"); !strings.Contains(l, tc.want) {
				t.Fatalf("%s: %v", name, J.snapshot())
			}
		}
		none := iv
		none.Servers = []string{dead, "127.0.0.1:2"}
		cNone, _ := none.Encode()
		J := startEngine(t, dir+"/j4.id", "--engine-join", cNone)
		if l := waitEither(t, J, 15*time.Second, "ERROR"); !strings.Contains(l, "none of the invite's servers is reachable") {
			t.Fatalf("unreachable: %v", J.snapshot())
		}
	})
}

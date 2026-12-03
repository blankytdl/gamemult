package server

import (
	"bufio"
	"encoding/binary"
	"encoding/hex"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"sort"
	"strings"
	"sync"
	"testing"
	"time"
)

// End-to-end tests of the virtual LAN: three real GameLink nodes (Transport + Session + Router on real
// GameNetworkingSockets, via this server) with fake adapters. Set GL_VLAN_PEER to the gl_vlan_peer binary.

type vnode struct {
	name  string
	cmd   *exec.Cmd
	in    io.WriteCloser
	mu    sync.Mutex
	lines []string
	done  chan struct{}
	id    string
}

func (n *vnode) snapshot() []string {
	n.mu.Lock()
	defer n.mu.Unlock()
	return append([]string(nil), n.lines...)
}
func (n *vnode) count(prefix string) int {
	c := 0
	for _, l := range n.snapshot() {
		if strings.HasPrefix(l, prefix) {
			c++
		}
	}
	return c
}
func (n *vnode) first(prefix string) string {
	for _, l := range n.snapshot() {
		if strings.HasPrefix(l, prefix) {
			return l
		}
	}
	return ""
}
func (n *vnode) send(line string) { n.mu.Lock(); fmt.Fprintln(n.in, line); n.mu.Unlock() }
func (n *vnode) quit()            { n.send("QUIT") }

func startVNode(t *testing.T, name string, r *Running, idFile string, extra ...string) *vnode {
	h, port := hostPort(r.HTTPAddr)
	args := append([]string{"--host", h, "--port", port, "--pin", caPub(r), "--id", idFile}, extra...)
	cmd := exec.Command(os.Getenv("GL_VLAN_PEER"), args...)
	in, _ := cmd.StdinPipe()
	out, _ := cmd.StdoutPipe()
	if os.Getenv("GL_TRANSPORT_DEBUG") != "" {
		cmd.Stderr = os.Stderr
	}
	if err := cmd.Start(); err != nil {
		t.Fatal(err)
	}
	n := &vnode{name: name, cmd: cmd, in: in, done: make(chan struct{})}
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
	deadline := time.Now().Add(8 * time.Second)
	for time.Now().Before(deadline) && n.first("ID ") == "" && n.first("ERROR") == "" {
		time.Sleep(20 * time.Millisecond)
	}
	if l := n.first("ID "); l != "" {
		n.id = strings.TrimPrefix(l, "ID ")
	} else {
		t.Fatalf("%s failed to start: %v", name, n.snapshot())
	}
	return n
}

func until(t *testing.T, what string, d time.Duration, f func() bool) {
	end := time.Now().Add(d)
	for time.Now().Before(end) {
		if f() {
			return
		}
		time.Sleep(25 * time.Millisecond)
	}
	t.Fatalf("timed out waiting for %s", what)
}

func vip(n *vnode) string { return strings.TrimPrefix(n.first("EV VIP "), "EV VIP ") }

func ip4(s string) [4]byte {
	var a, b, c, d byte
	fmt.Sscanf(s, "%d.%d.%d.%d", &a, &b, &c, &d)
	return [4]byte{a, b, c, d}
}

// udp builds an IPv4+UDP packet.
func udp(src, dst string, dport uint16, payload []byte) []byte {
	total := 20 + 8 + len(payload)
	p := make([]byte, total)
	p[0], p[8], p[9] = 0x45, 64, 17
	binary.BigEndian.PutUint16(p[2:], uint16(total))
	s, d := ip4(src), ip4(dst)
	copy(p[12:], s[:])
	copy(p[16:], d[:])
	binary.BigEndian.PutUint16(p[20:], 12345)
	binary.BigEndian.PutUint16(p[22:], dport)
	binary.BigEndian.PutUint16(p[24:], uint16(8+len(payload)))
	copy(p[28:], payload)
	return p
}

func inject(n *vnode, pkt []byte) { n.send("PKT " + hex.EncodeToString(pkt)) }

func received(n *vnode, pkt []byte) bool { return n.count("RX "+hex.EncodeToString(pkt)+" ") > 0 }

func TestVirtualLANThreePlayers(t *testing.T) {
	if os.Getenv("GL_VLAN_PEER") == "" {
		t.Skip("GL_VLAN_PEER not set")
	}
	r, err := Start(Config{HTTPAddr: "127.0.0.1:0", UDPAddr: "127.0.0.1:0", TCPAddr: "127.0.0.1:0", STUNAddr: "127.0.0.1:0", Region: "vlan"})
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	dir := t.TempDir()
	H := startVNode(t, "host", r, filepath.Join(dir, "h.id"), "--vhost")
	until(t, "host address", 5*time.Second, func() bool { return vip(H) == "10.77.0.1" })
	A := startVNode(t, "alice", r, filepath.Join(dir, "a.id"), "--vjoin", H.id)
	until(t, "alice address", 15*time.Second, func() bool { return vip(A) != "" })
	B := startVNode(t, "bob", r, filepath.Join(dir, "b.id"), "--vjoin", H.id)
	until(t, "bob address", 15*time.Second, func() bool { return vip(B) != "" })
	ipA, ipB := vip(A), vip(B)
	if ipA == ipB || ipA == "10.77.0.1" || ipB == "10.77.0.1" {
		t.Fatalf("addresses must be unique and never the host's: A=%s B=%s", ipA, ipB)
	}
	// full mesh: each node knows both others
	until(t, "full mesh", 20*time.Second, func() bool { return H.count("EV PEER ") == 2 && A.count("EV PEER ") == 2 && B.count("EV PEER ") == 2 })

	t.Run("unicast goes straight to the addressed peer only", func(t *testing.T) {
		p := udp(ipA, ipB, 5000, []byte("alice-to-bob"))
		inject(A, p)
		ok := false
		for i := 0; i < 50 && !ok; i++ {
			time.Sleep(100 * time.Millisecond)
			ok = received(B, p)
		}
		if !ok {
			A.send("DROPS")
			B.send("DROPS")
			time.Sleep(300 * time.Millisecond)
			t.Fatalf("bob never received alice's first packet; alice %s | bob %s", A.first("DROPS"), B.first("DROPS"))
		}
		time.Sleep(400 * time.Millisecond)
		if received(H, p) {
			t.Fatal("the host must not see traffic between two other players")
		}
	})
	t.Run("broadcast reaches everybody else", func(t *testing.T) {
		p := udp(ipA, "10.77.0.255", 27015, []byte("anyone-there"))
		inject(A, p)
		until(t, "host and bob receive", 5*time.Second, func() bool { return received(H, p) && received(B, p) })
		if received(A, p) {
			t.Fatal("sender must not receive its own broadcast")
		}
	})
	t.Run("SSDP multicast is forwarded, unknown groups are not", func(t *testing.T) {
		ok := udp(ipB, "239.255.255.250", 1900, []byte("M-SEARCH"))
		bad := udp(ipB, "239.1.2.3", 1900, []byte("nope"))
		inject(B, ok)
		inject(B, bad)
		until(t, "ssdp", 5*time.Second, func() bool { return received(H, ok) && received(A, ok) })
		time.Sleep(400 * time.Millisecond)
		if received(H, bad) || received(A, bad) {
			t.Fatal("unapproved multicast group was flooded")
		}
	})
	t.Run("spoofed source and internet destinations never leave the node", func(t *testing.T) {
		spoof := udp(ipB, ipB, 5000, []byte("alice-pretends-to-be-bob"))
		inject(A, spoof)
		net := udp(ipA, "8.8.8.8", 53, []byte("dns"))
		inject(A, net)
		time.Sleep(800 * time.Millisecond)
		for _, n := range []*vnode{H, B, A} {
			if received(n, spoof) || received(n, net) {
				t.Fatalf("%s received a packet that must have been dropped", n.name)
			}
		}
	})
	t.Run("delivery rate and latency over 300 unreliable packets (loopback only)", func(t *testing.T) {
		const N = 300
		sent := map[string]time.Time{}
		for i := 0; i < N; i++ {
			pl := make([]byte, 16)
			binary.BigEndian.PutUint64(pl, uint64(i))
			p := udp(ipA, ipB, 6000, pl)
			sent[hex.EncodeToString(p)] = time.Now()
			inject(A, p)
			time.Sleep(2 * time.Millisecond)
		}
		time.Sleep(1500 * time.Millisecond)
		var lat []float64
		for _, l := range B.snapshot() {
			if !strings.HasPrefix(l, "RX ") {
				continue
			}
			f := strings.Fields(l)
			if st, ok := sent[f[1]]; ok {
				var us int64
				fmt.Sscanf(f[2], "t=%d", &us)
				lat = append(lat, float64(time.UnixMicro(us).Sub(st).Microseconds())/1000)
			}
		}
		sort.Float64s(lat)
		if len(lat) < N*95/100 {
			t.Fatalf("only %d/%d packets delivered on loopback", len(lat), N)
		}
		t.Logf("delivered %d/%d; latency incl. test-harness stdin/stdout: p50=%.2f ms p99=%.2f ms (loopback, NOT a network measurement)", len(lat), N, lat[len(lat)/2], lat[len(lat)*99/100])
	})
	t.Run("leaving is noticed and rejoining keeps the same address", func(t *testing.T) {
		B.quit()
		select {
		case <-B.done:
		case <-time.After(6 * time.Second):
			t.Fatalf("bob's process did not exit within 6 s of QUIT (shutdown hang): %v", B.snapshot())
		}
		quitAt := time.Now()
		deadline := time.Now().Add(15 * time.Second)
		for time.Now().Before(deadline) && !(H.count("EV LEFT "+B.id) > 0 && A.count("EV LEFT "+B.id) > 0) {
			time.Sleep(50 * time.Millisecond)
		}
		if !(H.count("EV LEFT "+B.id) > 0 && A.count("EV LEFT "+B.id) > 0) {
			t.Fatalf("leave not noticed.\nhost=%v\nalice=%v\nbob=%v", H.snapshot(), A.snapshot(), B.snapshot())
		}
		t.Logf("leave noticed by host and alice %.1f s after bob quit", time.Since(quitAt).Seconds())
		gone := udp(ipA, ipB, 7000, []byte("to-nobody"))
		inject(A, gone) // must not crash or leak
		ok := udp(ipA, "10.77.0.1", 7001, []byte("still-alive"))
		inject(A, ok)
		until(t, "alice still reaches the host", 5*time.Second, func() bool { return received(H, ok) })
		B2 := startVNode(t, "bob-again", r, filepath.Join(dir, "b.id"), "--vjoin", H.id)
		until(t, "bob address again", 15*time.Second, func() bool { return vip(B2) != "" })
		if vip(B2) != ipB {
			t.Fatalf("rejoin must keep the address: %s != %s", vip(B2), ipB)
		}
		until(t, "mesh rebuilt", 20*time.Second, func() bool { return A.count("EV PEER "+B.id) >= 2 && H.count("EV PEER "+B.id) >= 2 })

		// a crash (no goodbye) must still be noticed quickly by the heartbeat
		killedAt := time.Now()
		B2.cmd.Process.Kill()
		until(t, "crashed peer noticed", 10*time.Second, func() bool { return H.count("EV LEFT "+B.id) >= 2 && A.count("EV LEFT "+B.id) >= 2 })
		t.Logf("crash noticed %.1f s after kill -9 (heartbeat timeout 3 s)", time.Since(killedAt).Seconds())
		if time.Since(killedAt) > 6*time.Second {
			t.Fatalf("crash detection too slow: %v", time.Since(killedAt))
		}
	})
}

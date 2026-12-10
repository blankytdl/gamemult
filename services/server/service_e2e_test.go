package server

import (
	"bufio"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
)

// End-to-end tests of the service core (what the Windows service runs behind its control pipe): two real
// service cores on real GameNetworkingSockets via this server, fake adapters, driven with control-pipe JSON.
// Set GL_SVC_PEER to the gl_svc_peer binary.

type snode struct {
	cmd   *exec.Cmd
	in    io.WriteCloser
	mu    sync.Mutex
	lines []string
	done  chan struct{}
	resps int
}

func (n *snode) snapshot() []string {
	n.mu.Lock()
	defer n.mu.Unlock()
	return append([]string(nil), n.lines...)
}
func (n *snode) count(prefix string) int {
	c := 0
	for _, l := range n.snapshot() {
		if strings.HasPrefix(l, prefix) {
			c++
		}
	}
	return c
}
func (n *snode) send(l string) { n.mu.Lock(); fmt.Fprintln(n.in, l); n.mu.Unlock() }

func startSNode(t *testing.T, id string, extra ...string) *snode {
	args := append([]string{"--id", id, "--profiles", "../../profiles/games.json"}, extra...)
	cmd := exec.Command(os.Getenv("GL_SVC_PEER"), args...)
	if os.Getenv("GL_SVC_DEBUG") != "" {
		cmd.Stderr = os.Stderr
	}
	in, _ := cmd.StdinPipe()
	out, _ := cmd.StdoutPipe()
	if err := cmd.Start(); err != nil {
		t.Fatal(err)
	}
	n := &snode{cmd: cmd, in: in, done: make(chan struct{})}
	t.Cleanup(func() { cmd.Process.Kill(); <-n.done })
	t.Cleanup(func() { // on failure, show what the service saw (its event log and status)
		if t.Failed() {
			n.send(`CTL {"cmd":"events","since":0}`)
			n.send(`CTL {"cmd":"status"}`)
			time.Sleep(1500 * time.Millisecond)
			for _, l := range n.snapshot() {
				if strings.HasPrefix(l, "RESP") && (strings.Contains(l, `"events"`) || strings.Contains(l, `"state"`)) {
					t.Logf("%s: %.700s", filepath.Base(id), l)
				}
			}
		}
	})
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
	until(t, "service ready", 5*time.Second, func() bool { return n.count("READY") == 1 })
	return n
}

// ctl sends one control request and returns the decoded response (requests are run one at a time per node).
func ctl(t *testing.T, n *snode, req string) map[string]any {
	t.Helper()
	n.mu.Lock()
	want := n.resps + 1
	n.resps = want
	n.mu.Unlock()
	n.send("CTL " + req)
	var line string
	until(t, "response to "+req, 30*time.Second, func() bool {
		c := 0
		for _, l := range n.snapshot() {
			if strings.HasPrefix(l, "RESP ") {
				c++
				if c == want {
					line = strings.TrimPrefix(l, "RESP ")
					return true
				}
			}
		}
		return false
	})
	var m map[string]any
	if err := json.Unmarshal([]byte(line), &m); err != nil {
		t.Fatalf("response is not JSON: %q", line)
	}
	return m
}

func status(t *testing.T, n *snode) map[string]any { return ctl(t, n, `{"cmd":"status"}`) }
func waitStatus(t *testing.T, n *snode, what string, d time.Duration, f func(m map[string]any) bool) {
	until(t, what, d, func() bool { return f(status(t, n)) })
}
func isErr(m map[string]any, sub string) bool {
	e, _ := m["error"].(string)
	return m["ok"] == false && strings.Contains(e, sub)
}

func TestServiceControl(t *testing.T) {
	if os.Getenv("GL_SVC_PEER") == "" {
		t.Skip("GL_SVC_PEER not set")
	}
	r, err := Start(Config{HTTPAddr: "127.0.0.1:0", UDPAddr: "127.0.0.1:0", TCPAddr: "127.0.0.1:0", STUNAddr: "127.0.0.1:0", Region: "svc"})
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	dir := t.TempDir()
	H := startSNode(t, filepath.Join(dir, "h.id"))
	J := startSNode(t, filepath.Join(dir, "j.id"))

	t.Run("protocol basics and input validation", func(t *testing.T) {
		if m := ctl(t, H, `{"cmd":"ping"}`); m["ok"] != true || m["version"] != float64(2) {
			t.Fatalf("ping: %v", m)
		}
		if m := status(t, H); m["state"] != "idle" || m["adapter"] != "none" || m["peers"] != float64(0) {
			t.Fatalf("idle status: %v", m)
		}
		for _, bad := range []string{`not json`, `[1,2]`, `{"cmd":"nope"}`, `{}`} {
			if m := ctl(t, H, bad); m["ok"] != false {
				t.Fatalf("%q must be refused: %v", bad, m)
			}
		}
		if m := ctl(t, H, `{"cmd":"host","servers":[]}`); !isErr(m, "built-in server") {
			t.Fatalf("an empty server list selects the built-in host; the test helper has no installed server binary: %v", m)
		}
		if m := ctl(t, H, `{"cmd":"host","servers":["`+r.HTTPAddr+`"],"profile":"no-such-game"}`); !isErr(m, "unknown game profile") {
			t.Fatalf("unknown profile: %v", m)
		}
		if m := ctl(t, H, `{"cmd":"join","invite":"GL1-garbage"}`); m["ok"] != false {
			t.Fatalf("garbage invite must fail: %v", m)
		}
		if m := ctl(t, H, `{"cmd":"join"}`); !isErr(m, "invite") {
			t.Fatalf("join without invite: %v", m)
		}
		if m := ctl(t, H, `{"cmd":"profiles"}`); m["ok"] != true || len(m["profiles"].([]any)) < 30 || strings.Contains(js(m), "100.77") {
			t.Fatalf("profiles: %v", m)
		}
		if m := status(t, H); m["state"] != "idle" || H.count("ADAPTER-OPEN") != 0 {
			t.Fatalf("failed commands must leave the service idle with no adapter: %v", m)
		}
		if m := ctl(t, H, `{"cmd":"leave"}`); m["ok"] != true {
			t.Fatalf("leave while idle must be a no-op: %v", m)
		}
	})

	var invite string
	t.Run("host opens the adapter at .1 and returns an invite", func(t *testing.T) {
		m := ctl(t, H, `{"cmd":"host","servers":["`+r.HTTPAddr+`"],"profile":"generals-zh"}`)
		if m["ok"] != true {
			t.Fatalf("host: %v", m)
		}
		invite, _ = m["invite"].(string)
		if !strings.HasPrefix(invite, "GL1-") {
			t.Fatalf("invite: %q", invite)
		}
		until(t, "host adapter", 5*time.Second, func() bool { return H.count("ADAPTER-OPEN 10.77.0.1 24 1380") == 1 })
		waitStatus(t, H, "host up", 5*time.Second, func(m map[string]any) bool {
			return m["state"] == "hosting" && m["adapter"] == "up" && m["vip"] == "10.77.0.1"
		})
		if m := ctl(t, H, `{"cmd":"host","servers":["`+r.HTTPAddr+`"]}`); !isErr(m, "already in a session") {
			t.Fatalf("second host: %v", m)
		}
		if m := ctl(t, H, `{"cmd":"join","invite":"`+invite+`"}`); !isErr(m, "already in a session") {
			t.Fatalf("join while hosting: %v", m)
		}
	})

	var jip string
	t.Run("joiner gets its address from the host; the adapter opens only then", func(t *testing.T) {
		if J.count("ADAPTER-OPEN") != 0 {
			t.Fatal("no adapter before joining")
		}
		if m := ctl(t, J, `{"cmd":"join","invite":"`+invite+`"}`); m["ok"] != true {
			t.Fatalf("join: %v", m)
		}
		var vip string
		waitStatus(t, J, "joiner up", 20*time.Second, func(m map[string]any) bool {
			vip, _ = m["vip"].(string)
			return m["state"] == "joined" && m["adapter"] == "up" && vip != ""
		})
		jip = vip
		if jip == "10.77.0.1" || J.count("ADAPTER-OPEN "+jip+" 24 1380") != 1 {
			t.Fatalf("joiner address/adapter wrong: %s %v", jip, J.snapshot())
		}
		waitStatus(t, H, "host sees 1 peer", 20*time.Second, func(m map[string]any) bool { return m["peers"] == float64(1) })
		waitStatus(t, J, "joiner sees 1 peer", 20*time.Second, func(m map[string]any) bool { return m["peers"] == float64(1) })
	})

	t.Run("packets flow through the adapters both ways", func(t *testing.T) {
		p := udp(jip, "10.77.0.1", 5000, []byte("joiner-to-host"))
		q := udp("10.77.0.1", jip, 5000, []byte("host-to-joiner"))
		got := func(n *snode, pkt []byte) bool { return n.count("RX "+hex.EncodeToString(pkt)) > 0 }
		for i := 0; i < 60 && !(got(H, p) && got(J, q)); i++ {
			J.send("PKT " + hex.EncodeToString(p))
			H.send("PKT " + hex.EncodeToString(q))
			time.Sleep(100 * time.Millisecond)
		}
		if !got(H, p) || !got(J, q) {
			t.Fatalf("packets did not arrive: host %v joiner %v", H.snapshot(), J.snapshot())
		}
	})

	t.Run("events are retrievable incrementally", func(t *testing.T) {
		m := ctl(t, H, `{"cmd":"events","since":0}`)
		evs := m["events"].([]any)
		joined := false
		for _, e := range evs {
			if strings.HasPrefix(e.(string), "VIP 10.77.0.1") {
				joined = true
			}
		}
		if !joined || m["next"].(float64) < float64(len(evs)) {
			t.Fatalf("events: %v", m)
		}
		if m2 := ctl(t, H, fmt.Sprintf(`{"cmd":"events","since":%d}`, int(m["next"].(float64)))); len(m2["events"].([]any)) != 0 {
			t.Fatalf("no new events expected: %v", m2)
		}
	})

	t.Run("leave closes the adapter, peers notice, and the service can host again", func(t *testing.T) {
		if m := ctl(t, H, `{"cmd":"leave"}`); m["ok"] != true {
			t.Fatalf("leave: %v", m)
		}
		if m := status(t, H); m["state"] != "idle" || m["adapter"] != "none" || m["vip"] != "" {
			t.Fatalf("after leave: %v", m)
		}
		until(t, "adapter closed", 3*time.Second, func() bool { return H.count("ADAPTER-CLOSED") == 1 })
		waitStatus(t, J, "joiner sees the host leave", 20*time.Second, func(m map[string]any) bool { return m["peers"] == float64(0) })
		if m := ctl(t, J, `{"cmd":"leave"}`); m["ok"] != true {
			t.Fatalf("joiner leave: %v", m)
		}
		m := ctl(t, H, `{"cmd":"host","servers":["`+r.HTTPAddr+`"]}`)
		if m["ok"] != true || m["invite"] == invite {
			t.Fatalf("second session must work and use a new invite: %v", m)
		}
		until(t, "second adapter", 5*time.Second, func() bool { return H.count("ADAPTER-OPEN 10.77.0.1") == 2 })
		ctl(t, H, `{"cmd":"leave"}`)
	})
}

func TestServiceAdapterFailureIsReportedNotFatal(t *testing.T) {
	if os.Getenv("GL_SVC_PEER") == "" {
		t.Skip("GL_SVC_PEER not set")
	}
	r, err := Start(Config{HTTPAddr: "127.0.0.1:0", UDPAddr: "127.0.0.1:0", TCPAddr: "127.0.0.1:0", STUNAddr: "127.0.0.1:0", Region: "svc2"})
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	H := startSNode(t, filepath.Join(t.TempDir(), "h.id"), "--fail-adapter")
	if m := ctl(t, H, `{"cmd":"host","servers":["`+r.HTTPAddr+`"]}`); m["ok"] != true {
		t.Fatalf("host: %v", m)
	}
	waitStatus(t, H, "adapter error", 5*time.Second, func(m map[string]any) bool {
		e, _ := m["adapterError"].(string)
		return m["adapter"] == "error" && strings.Contains(e, "fake adapter failure") && m["state"] == "hosting"
	})
	if m := ctl(t, H, `{"cmd":"leave"}`); m["ok"] != true {
		t.Fatal(m)
	}
	if m := status(t, H); m["state"] != "idle" || m["adapter"] != "none" || m["adapterError"] != "" {
		t.Fatalf("after leave: %v", m)
	}
}

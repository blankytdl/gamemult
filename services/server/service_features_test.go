package server

import (
	"bytes"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func svcServer(t *testing.T, cfg Config) *Running {
	t.Helper()
	cfg.HTTPAddr, cfg.UDPAddr, cfg.TCPAddr, cfg.STUNAddr = "127.0.0.1:0", "127.0.0.1:0", "127.0.0.1:0", "127.0.0.1:0"
	if cfg.Region == "" {
		cfg.Region = "svc"
	}
	r, err := Start(cfg)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { r.Close() })
	return r
}
func skipNoSvc(t *testing.T) {
	if os.Getenv("GL_SVC_PEER") == "" {
		t.Skip("GL_SVC_PEER not set")
	}
}
func myKey(t *testing.T, n *snode) string { return ctl(t, n, `{"cmd":"identity"}`)["key"].(string) }
func js(v any) string                     { b, _ := json.Marshal(v); return string(b) }
func joinState(t *testing.T, n *snode) string {
	s, _ := status(t, n)["joinState"].(string)
	return s
}
func waitJoinState(t *testing.T, n *snode, want string) {
	t.Helper()
	until(t, "joinState "+want, 20*time.Second, func() bool { return joinState(t, n) == want })
}
func peerCount(t *testing.T, n *snode) float64 { return status(t, n)["peers"].(float64) }

func TestServicePasswordApprovalKick(t *testing.T) {
	skipNoSvc(t)
	r := svcServer(t, Config{})
	dir := t.TempDir()
	H := startSNode(t, filepath.Join(dir, "h.id"))
	J := startSNode(t, filepath.Join(dir, "j.id"))
	K := startSNode(t, filepath.Join(dir, "k.id"))
	jk, kk := myKey(t, J), myKey(t, K)
	m := ctl(t, H, js(map[string]any{"cmd": "host", "servers": []string{r.HTTPAddr}, "password": "hunter2", "approval": true}))
	if m["ok"] != true {
		t.Fatal(m)
	}
	invite := m["invite"].(string)

	t.Run("wrong or missing password is refused with a clear reason", func(t *testing.T) {
		ctl(t, J, js(map[string]any{"cmd": "join", "invite": invite}))
		waitJoinState(t, J, "denied:wrong-password")
		if J.count("ADAPTER-OPEN") != 0 || peerCount(t, H) != 0 || len(status(t, H)["pending"].([]any)) != 0 {
			t.Fatal("a refused joiner must get no address and must not wait for approval")
		}
		ctl(t, J, `{"cmd":"leave"}`)
		ctl(t, J, js(map[string]any{"cmd": "join", "invite": invite, "password": "nope"}))
		waitJoinState(t, J, "denied:wrong-password")
		ctl(t, J, `{"cmd":"leave"}`)
	})
	t.Run("right password waits for approval; approve admits", func(t *testing.T) {
		ctl(t, J, js(map[string]any{"cmd": "join", "invite": invite, "password": "hunter2"}))
		waitJoinState(t, J, "waiting")
		until(t, "pending request visible to the host", 10*time.Second, func() bool {
			p := status(t, H)["pending"].([]any)
			return len(p) == 1 && p[0] == jk
		})
		if J.count("ADAPTER-OPEN") != 0 {
			t.Fatal("no address before approval")
		}
		if m := ctl(t, H, js(map[string]any{"cmd": "approve", "key": jk})); m["ok"] != true {
			t.Fatalf("approve: %v", m)
		}
		waitJoinState(t, J, "admitted")
		waitStatus(t, J, "joiner up", 20*time.Second, func(m map[string]any) bool { return m["adapter"] == "up" && m["peers"] == float64(1) })
		waitStatus(t, H, "host sees it", 20*time.Second, func(m map[string]any) bool { return m["peers"] == float64(1) && len(m["pending"].([]any)) == 0 })
		pl := status(t, H)["peerList"].([]any)
		if len(pl) != 1 || pl[0].(map[string]any)["key"] != jk || pl[0].(map[string]any)["ip"] == "" || pl[0].(map[string]any)["pingMs"].(float64) < 0 {
			t.Fatalf("peer list: %v", pl)
		}
		if m := ctl(t, H, js(map[string]any{"cmd": "approve", "key": jk})); m["ok"] != false {
			t.Fatal("approving a member twice must fail")
		}
	})
	t.Run("deny turns a waiting joiner away", func(t *testing.T) {
		ctl(t, K, js(map[string]any{"cmd": "join", "invite": invite, "password": "hunter2"}))
		waitJoinState(t, K, "waiting")
		until(t, "pending", 10*time.Second, func() bool { return len(status(t, H)["pending"].([]any)) == 1 })
		if m := ctl(t, H, js(map[string]any{"cmd": "deny", "key": kk})); m["ok"] != true {
			t.Fatal(m)
		}
		waitJoinState(t, K, "denied:declined")
		if K.count("ADAPTER-OPEN") != 0 {
			t.Fatal("denied joiner got an address")
		}
		ctl(t, K, `{"cmd":"leave"}`)
	})
	t.Run("kick with ban removes a member and keeps its key out", func(t *testing.T) {
		if m := ctl(t, H, js(map[string]any{"cmd": "kick", "key": jk, "ban": true})); m["ok"] != true {
			t.Fatal(m)
		}
		waitStatus(t, H, "member removed", 20*time.Second, func(m map[string]any) bool { return m["peers"] == float64(0) })
		ctl(t, J, `{"cmd":"leave"}`)
		ctl(t, J, js(map[string]any{"cmd": "join", "invite": invite, "password": "hunter2"}))
		waitJoinState(t, J, "denied:banned")
		if m := ctl(t, H, js(map[string]any{"cmd": "kick", "key": strings.Repeat("0", 64)})); m["ok"] != false {
			t.Fatal("kicking a stranger must fail")
		}
	})
	t.Run("only the host decides", func(t *testing.T) {
		if m := ctl(t, J, js(map[string]any{"cmd": "approve", "key": kk})); m["ok"] != false {
			t.Fatalf("a joiner must not approve: %v", m)
		}
	})
}

func TestServiceRevocation(t *testing.T) {
	skipNoSvc(t)
	r := svcServer(t, Config{AdminToken: "tok"})
	dir := t.TempDir()
	H := startSNode(t, filepath.Join(dir, "h.id"), "--rev-poll", "300")
	J := startSNode(t, filepath.Join(dir, "j.id"), "--rev-poll", "300")
	jk := myKey(t, J)
	m := ctl(t, H, js(map[string]any{"cmd": "host", "servers": []string{r.HTTPAddr}}))
	if m["ok"] != true {
		t.Fatal(m)
	}
	invite := m["invite"].(string)
	if m := ctl(t, J, js(map[string]any{"cmd": "join", "invite": invite})); m["ok"] != true {
		t.Fatal(m)
	}
	waitStatus(t, H, "member connected", 20*time.Second, func(m map[string]any) bool { return m["peers"] == float64(1) })

	body, _ := json.Marshal(map[string]string{"key": jk, "reason": "test"})
	req, _ := http.NewRequest("POST", "http://"+r.HTTPAddr+"/v1/admin/revoke", bytes.NewReader(body))
	req.Header.Set("Authorization", "Bearer tok")
	if c, _ := do(t, req); c != 204 {
		t.Fatalf("revoke: %d", c)
	}
	waitStatus(t, H, "revoked member dropped without waiting for its certificate to expire", 15*time.Second, func(m map[string]any) bool { return m["peers"] == float64(0) })
	until(t, "REVOKED event", 5*time.Second, func() bool {
		for _, e := range ctl(t, H, `{"cmd":"events","since":0}`)["events"].([]any) {
			if strings.HasPrefix(e.(string), "REVOKED "+jk) {
				return true
			}
		}
		return false
	})
	ctl(t, J, `{"cmd":"leave"}`)
	m = ctl(t, J, js(map[string]any{"cmd": "join", "invite": invite}))
	if m["ok"] != false || !strings.Contains(m["error"].(string), "revoked") {
		t.Fatalf("a revoked key must be told why: %v", m)
	}
}

func fakePE(x64 bool, tail string) []byte {
	b := make([]byte, 0x40)
	b[0], b[1], b[0x3c] = 'M', 'Z', 0x40
	b = append(b, []byte("PE\x00\x00")...)
	if x64 {
		b = append(b, 0x64, 0x86)
	} else {
		b = append(b, 0x4c, 0x01)
	}
	b = append(b, make([]byte, 600)...)
	return append(b, []byte(tail)...)
}
func put(t *testing.T, p string, data []byte) {
	t.Helper()
	if err := os.MkdirAll(filepath.Dir(p), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(p, data, 0o644); err != nil {
		t.Fatal(err)
	}
}
func get(t *testing.T, p string) string { b, _ := os.ReadFile(p); return string(b) }

func TestServiceGames(t *testing.T) {
	skipNoSvc(t)
	r := svcServer(t, Config{})
	root := t.TempDir()
	lib := filepath.Join(root, "lib")
	apps := filepath.Join(lib, "steamapps")
	put(t, filepath.Join(apps, "appmanifest_480.acf"), []byte("\"AppState\"\n{\n\t\"appid\"\t\t\"480\"\n\t\"name\"\t\t\"Spacewar\"\n\t\"installdir\"\t\t\"Spacewar\"\n}\n"))
	steamGame := filepath.Join(apps, "common", "Spacewar")
	orig := fakePE(true, "ORIGINAL-STEAM-API")
	put(t, filepath.Join(steamGame, "steam_api64.dll"), orig)
	put(t, filepath.Join(steamGame, "Spacewar.exe"), []byte("exe"))
	acGame := filepath.Join(apps, "common", "Shooter")
	put(t, filepath.Join(acGame, "steam_api64.dll"), orig)
	put(t, filepath.Join(acGame, "Shooter.exe"), []byte("exe"))
	put(t, filepath.Join(acGame, "EasyAntiCheat", "x.dll"), []byte("x"))
	lanGame := filepath.Join(root, "Generals Zero Hour")
	put(t, filepath.Join(lanGame, "generals.exe"), []byte("exe"))
	gbe := filepath.Join(root, "gbe")
	put(t, filepath.Join(gbe, "x64", "steam_api64.dll"), fakePE(true, "GBE-FAKE"))
	put(t, filepath.Join(gbe, "x86", "steam_api.dll"), fakePE(false, "GBE-FAKE"))
	state := filepath.Join(root, "state.json")
	args := []string{"--gbe", gbe, "--state", state, "--games-file", filepath.Join(root, "games.json"), "--steam-root", lib}
	H := startSNode(t, filepath.Join(root, "h.id"), args...)
	srv := []string{r.HTTPAddr}

	t.Run("detection classifies games and matches profiles", func(t *testing.T) {
		if m := ctl(t, H, js(map[string]any{"cmd": "addgame", "dir": lanGame})); m["ok"] != true {
			t.Fatal(m)
		}
		if m := ctl(t, H, js(map[string]any{"cmd": "addgame", "dir": "relative/path"})); m["ok"] != false {
			t.Fatal("relative folders must be refused")
		}
		cat := map[string]string{}
		prof := map[string]string{}
		for _, g := range ctl(t, H, `{"cmd":"games"}`)["games"].([]any) {
			gm := g.(map[string]any)
			cat[gm["title"].(string)], prof[gm["title"].(string)] = gm["category"].(string), gm["profile"].(string)
		}
		if cat["Spacewar"] != "steamworks" || cat["Shooter"] != "blocked" || cat["Generals Zero Hour"] != "lan" || prof["Generals Zero Hour"] == "" {
			t.Fatalf("detection: %v %v", cat, prof)
		}
	})
	t.Run("Steamworks game: Goldberg swapped in automatically, firewall rule added, both undone on leave", func(t *testing.T) {
		m := ctl(t, H, js(map[string]any{"cmd": "host", "servers": srv, "game": steamGame, "exe": filepath.Join(steamGame, "Spacewar.exe"), "name": "Tester"}))
		if m["ok"] != true {
			t.Fatalf("host: %v", m)
		}
		if got := get(t, filepath.Join(steamGame, "steam_api64.dll")); got != string(fakePE(true, "GBE-FAKE")) {
			t.Fatal("steam_api64.dll was not swapped for Goldberg")
		}
		if H.count("CALLER-BEGIN") == 0 || H.count("CALLER-END") != H.count("CALLER-BEGIN") {
			t.Fatal("file changes must run as the calling user and always switch back")
		}
		st := status(t, H)
		g, _ := st["game"].(map[string]any)
		if g == nil || g["swapped"] != true || g["firewall"] != true {
			t.Fatalf("status.game: %v", st["game"])
		}
		var add string
		for _, l := range H.snapshot() {
			if strings.HasPrefix(l, "NETSH") && strings.Contains(l, "add") {
				add = l
			}
		}
		if add == "" || !strings.Contains(add, "10.77.0.0/24") || !strings.Contains(add, "Spacewar.exe") {
			t.Fatalf("firewall rule must be limited to the virtual network and the game: %q", add)
		}
		if _, err := os.Stat(state); err != nil {
			t.Fatal("recovery state not written")
		}
		ctl(t, H, `{"cmd":"leave"}`)
		if get(t, filepath.Join(steamGame, "steam_api64.dll")) != string(orig) {
			t.Fatal("original steam_api64.dll not restored")
		}
		if _, err := os.Stat(filepath.Join(steamGame, "steam_settings")); err == nil {
			t.Fatal("steam_settings left behind")
		}
		var del bool
		for _, l := range H.snapshot() {
			if strings.HasPrefix(l, "NETSH") && strings.Contains(l, "delete") {
				del = true
			}
		}
		if !del || status(t, H)["game"] != nil {
			t.Fatal("firewall rule not removed / game still marked active")
		}
		if _, err := os.Stat(state); err == nil {
			t.Fatal("recovery state must be cleared after a clean leave")
		}
	})
	t.Run("anti-cheat game is refused and untouched", func(t *testing.T) {
		m := ctl(t, H, js(map[string]any{"cmd": "host", "servers": srv, "game": acGame}))
		if m["ok"] != false || !strings.Contains(m["error"].(string), "anti-cheat") || get(t, filepath.Join(acGame, "steam_api64.dll")) != string(orig) {
			t.Fatalf("anti-cheat game: %v", m)
		}
		if status(t, H)["state"] != "idle" {
			t.Fatal("must stay idle after a refusal")
		}
	})
	t.Run("classic LAN game: no swap, still gets its firewall rule", func(t *testing.T) {
		before := H.count("NETSH")
		m := ctl(t, H, js(map[string]any{"cmd": "host", "servers": srv, "game": lanGame, "exe": filepath.Join(lanGame, "generals.exe")}))
		if m["ok"] != true {
			t.Fatal(m)
		}
		g := status(t, H)["game"].(map[string]any)
		if g["swapped"] != false || g["firewall"] != true || H.count("NETSH") <= before {
			t.Fatalf("lan game: %v", g)
		}
		ctl(t, H, `{"cmd":"leave"}`)
	})
	t.Run("an executable outside the game folder gets no firewall rule", func(t *testing.T) {
		before := H.count("NETSH")
		m := ctl(t, H, js(map[string]any{"cmd": "host", "servers": srv, "game": lanGame, "exe": filepath.Join(root, "evil.exe")}))
		if m["ok"] != true || H.count("NETSH") != before || status(t, H)["game"].(map[string]any)["firewall"] != false {
			t.Fatalf("exe outside the folder: %v", m)
		}
		ctl(t, H, `{"cmd":"leave"}`)
	})
	t.Run("a missing folder or a refused caller stops the session from starting", func(t *testing.T) {
		if m := ctl(t, H, js(map[string]any{"cmd": "host", "servers": srv, "game": filepath.Join(root, "nope")})); m["ok"] != false {
			t.Fatalf("missing folder: %v", m)
		}
		D := startSNode(t, filepath.Join(root, "d.id"), append(args, "--deny-caller")...)
		if m := ctl(t, D, js(map[string]any{"cmd": "host", "servers": srv, "game": steamGame})); m["ok"] != false || !strings.Contains(m["error"].(string), "calling user") || get(t, filepath.Join(steamGame, "steam_api64.dll")) != string(orig) {
			t.Fatalf("denied caller: %v", m)
		}
	})
	t.Run("a crash is undone at the next start", func(t *testing.T) {
		C := startSNode(t, filepath.Join(root, "c.id"), args...)
		if m := ctl(t, C, js(map[string]any{"cmd": "host", "servers": srv, "game": steamGame, "exe": filepath.Join(steamGame, "Spacewar.exe")})); m["ok"] != true {
			t.Fatal(m)
		}
		if get(t, filepath.Join(steamGame, "steam_api64.dll")) == string(orig) {
			t.Fatal("expected the swap to be active")
		}
		C.cmd.Process.Kill() // no leave, no cleanup: the service "crashed"
		<-C.done
		N := startSNode(t, filepath.Join(root, "c.id"), args...)
		until(t, "restored at startup", 5*time.Second, func() bool { return get(t, filepath.Join(steamGame, "steam_api64.dll")) == string(orig) })
		if _, err := os.Stat(state); err == nil {
			t.Fatal("state must be cleared after recovery")
		}
		_ = N
	})
}

func TestServiceFriendsAndDiag(t *testing.T) {
	skipNoSvc(t)
	r := svcServer(t, Config{})
	dir := t.TempDir()
	A := startSNode(t, filepath.Join(dir, "a.id"))
	B := startSNode(t, filepath.Join(dir, "b.id"))
	ak, bk := myKey(t, A), myKey(t, B)
	srv := r.HTTPAddr
	type friend struct {
		Key, Name, Status, Game, Invite string
		Online                          bool
	}
	list := func(n *snode) (fr []friend, incoming int) {
		time.Sleep(300 * time.Millisecond) // the server rate-limits friend calls (5/s); a UI polls every few seconds
		m := ctl(t, n, js(map[string]any{"cmd": "friends", "server": srv}))
		if m["ok"] != true {
			t.Fatalf("friends: %v", m)
		}
		b, _ := json.Marshal(m["data"])
		var d struct {
			Friends  []friend
			Incoming []any
		}
		json.Unmarshal(b, &d)
		return d.Friends, len(d.Incoming)
	}
	t.Run("mutual friendship, presence and joining a friend's game", func(t *testing.T) {
		if m := ctl(t, A, js(map[string]any{"cmd": "friend_add", "server": srv, "key": bk})); m["ok"] != true {
			t.Fatal(m)
		}
		if f, inc := list(B); len(f) != 0 || inc != 1 {
			t.Fatalf("before accepting: %v %d", f, inc)
		}
		if m := ctl(t, B, js(map[string]any{"cmd": "friend_add", "key": ak})); m["ok"] != true { // server remembered from the first call
			t.Fatal(m)
		}
		ctl(t, B, js(map[string]any{"cmd": "presence", "server": srv, "name": "Bob", "status": "online"}))
		until(t, "A sees Bob online", 10*time.Second, func() bool {
			f, _ := list(A)
			return len(f) == 1 && f[0].Online && f[0].Name == "Bob" && f[0].Key == bk
		})
		// Bob hosts and announces: Alice can see the invite and join with it.
		m := ctl(t, B, js(map[string]any{"cmd": "host", "servers": []string{srv}, "announce": true, "gameName": "Spacewar"}))
		if m["ok"] != true {
			t.Fatal(m)
		}
		var invite string
		until(t, "A sees Bob's invite", 10*time.Second, func() bool {
			f, _ := list(A)
			if len(f) == 1 && f[0].Invite != "" && f[0].Status == "ingame" && f[0].Game == "Spacewar" {
				invite = f[0].Invite
				return true
			}
			return false
		})
		if invite != m["invite"] {
			t.Fatal("announced invite differs from the real one")
		}
		if j := ctl(t, A, js(map[string]any{"cmd": "join", "invite": invite})); j["ok"] != true {
			t.Fatal(j)
		}
		waitStatus(t, B, "friend joined", 20*time.Second, func(m map[string]any) bool { return m["peers"] == float64(1) })
		ctl(t, B, `{"cmd":"leave"}`)
		ctl(t, A, `{"cmd":"leave"}`)
		until(t, "invite withdrawn after leaving", 10*time.Second, func() bool { f, _ := list(A); return len(f) == 1 && f[0].Invite == "" })
		if m := ctl(t, A, js(map[string]any{"cmd": "friend_remove", "key": bk})); m["ok"] != true {
			t.Fatal(m)
		}
		if f, _ := list(B); len(f) != 0 {
			t.Fatal("removal must drop both sides")
		}
	})
	t.Run("input validation and unreachable server", func(t *testing.T) {
		if m := ctl(t, A, js(map[string]any{"cmd": "friend_add", "key": "short"})); m["ok"] != false {
			t.Fatal("bad key accepted")
		}
		if m := ctl(t, A, js(map[string]any{"cmd": "presence", "server": srv, "status": "hacking"})); m["ok"] != false {
			t.Fatal("bad status accepted")
		}
		if m := ctl(t, A, js(map[string]any{"cmd": "friends", "server": "127.0.0.1:1"})); m["ok"] != false || !strings.Contains(m["error"].(string), "unreachable") {
			t.Fatalf("unreachable: %v", m)
		}
	})
	t.Run("connection quality test", func(t *testing.T) {
		m := ctl(t, A, js(map[string]any{"cmd": "diag", "servers": []string{srv, "127.0.0.1:1"}, "samples": 4}))
		if m["ok"] != true {
			t.Fatal(m)
		}
		ss := m["servers"].([]any)
		up, down := ss[0].(map[string]any), ss[1].(map[string]any)
		if up["reachable"] != true || up["lossPercent"] != float64(0) || down["reachable"] != false || down["lossPercent"] != float64(100) {
			t.Fatalf("diag: %v", ss)
		}
	})
}

func freeUDPPort(t *testing.T) int {
	c, err := net.ListenPacket("udp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	return c.LocalAddr().(*net.UDPAddr).Port
}

// Serverless discovery: the host announces on the LAN, a client lists it and joins with the announced invite;
// no signaling server is involved in finding the session (the invite itself still names the server that relays/signals).
func TestServiceLanDiscovery(t *testing.T) {
	skipNoSvc(t)
	r := svcServer(t, Config{})
	port := freeUDPPort(t)
	dir := t.TempDir()
	lan := []string{"--lan-port", fmt.Sprint(port), "--lan-target", fmt.Sprintf("127.0.0.1:%d", port)}
	H := startSNode(t, filepath.Join(dir, "h.id"), lan...)
	J := startSNode(t, filepath.Join(dir, "j.id"), lan...)
	if m := ctl(t, J, `{"cmd":"lan_list"}`); m["ok"] != true || len(m["sessions"].([]any)) != 0 {
		t.Fatalf("nothing announced yet: %v", m)
	}
	m := ctl(t, H, js(map[string]any{"cmd": "host", "servers": []string{r.HTTPAddr}, "lan": true, "name": "Alice", "gameName": "Generals", "password": "pw", "approval": true}))
	if m["ok"] != true {
		t.Fatal(m)
	}
	var s map[string]any
	until(t, "the client lists the announced session", 10*time.Second, func() bool {
		l := ctl(t, J, `{"cmd":"lan_list"}`)["sessions"].([]any)
		if len(l) == 1 {
			s = l[0].(map[string]any)
			return true
		}
		return false
	})
	if s["invite"] != m["invite"] || s["game"] != "Generals" || s["name"] != "Alice" || s["password"] != true || s["approval"] != true || s["from"] != "127.0.0.1" {
		t.Fatalf("session: %v", s)
	}
	if l := ctl(t, H, `{"cmd":"lan_list"}`)["sessions"].([]any); len(l) != 0 {
		t.Fatalf("a host must not list its own session: %v", l)
	}
	if j := ctl(t, J, js(map[string]any{"cmd": "join", "invite": s["invite"], "password": "pw"})); j["ok"] != true {
		t.Fatal(j)
	}
	waitJoinState(t, J, "waiting")
	until(t, "pending", 10*time.Second, func() bool { return len(status(t, H)["pending"].([]any)) == 1 })
	ctl(t, H, js(map[string]any{"cmd": "approve", "key": myKey(t, J)}))
	waitStatus(t, J, "joined via LAN listing", 20*time.Second, func(m map[string]any) bool { return m["adapter"] == "up" && m["peers"] == float64(1) })
	ctl(t, J, `{"cmd":"leave"}`)
	ctl(t, H, `{"cmd":"leave"}`)
	until(t, "a stopped host disappears from the list", 15*time.Second, func() bool {
		return len(ctl(t, J, `{"cmd":"lan_list"}`)["sessions"].([]any)) == 0
	})
}

// UDP-blocked networks: the relay leg of the session travels over a TLS tunnel (client: transport/src/tunnel.cpp,
// server: turn_stream.go). Both players below talk to the TURN server ONLY through the tunnel; the other player's
// packets still arrive through the normal session/adapter path.
func tunnelServer(t *testing.T, publicTURN string) (*Running, string) {
	lip := nonLoopbackIPv4()
	if lip == "" {
		t.Skip("no non-loopback IPv4 (GNS ignores loopback relay addresses)")
	}
	cfg := Config{TURNAddr: lip + ":0", TURNTLSAddr: lip + ":0", RelayIP: lip, PublicTURN: publicTURN}
	return svcServer(t, cfg), lip
}

func connectPair(t *testing.T, r *Running, extra map[string]any) (*snode, *snode) {
	dir := t.TempDir()
	H := startSNode(t, filepath.Join(dir, "h.id"))
	J := startSNode(t, filepath.Join(dir, "j.id"))
	hreq := map[string]any{"cmd": "host", "servers": []string{r.HTTPAddr}}
	for k, v := range extra {
		hreq[k] = v
	}
	m := ctl(t, H, js(hreq))
	if m["ok"] != true {
		t.Fatalf("host: %v", m)
	}
	jreq := map[string]any{"cmd": "join", "invite": m["invite"]}
	for k, v := range extra {
		jreq[k] = v
	}
	if j := ctl(t, J, js(jreq)); j["ok"] != true {
		t.Fatalf("join: %v", j)
	}
	waitStatus(t, J, "joined", 40*time.Second, func(m map[string]any) bool { return m["adapter"] == "up" && m["peers"] == float64(1) })
	waitStatus(t, H, "host sees it", 40*time.Second, func(m map[string]any) bool { return m["peers"] == float64(1) })
	return H, J
}

func TestServiceTCPRelayTunnel(t *testing.T) {
	skipNoSvc(t)
	t.Run("always: relay-only session through the TLS tunnel, packets flow, UDP TURN never touched", func(t *testing.T) {
		t.Setenv("GL_GNS_DEBUG", "msg")
		t.Setenv("GL_SVC_DEBUG", "1")
		r, _ := tunnelServer(t, "")
		t.Cleanup(func() { if t.Failed() { u, c := r.TURNPackets(); t.Logf("TURN packet counters: UDP=%d TLS=%d", u, c) } })
		H, J := connectPair(t, r, map[string]any{"tcpRelay": "always"})
		for _, n := range []*snode{H, J} {
			if st := status(t, n); st["relayMode"] != "tls-tunnel" {
				t.Fatalf("relayMode: %v", st["relayMode"])
			}
		}
		pl := status(t, H)["peerList"].([]any)
		if len(pl) != 1 || pl[0].(map[string]any)["relayed"] != true {
			t.Fatalf("the connection must be relayed: %v", pl)
		}
		jip := status(t, J)["vip"].(string)
		p, q := udp(jip, "10.77.0.1", 5000, []byte("tunnel-to-host")), udp("10.77.0.1", jip, 5000, []byte("tunnel-to-joiner"))
		got := func(n *snode, pkt []byte) bool { return n.count("RX "+hex.EncodeToString(pkt)) > 0 }
		for i := 0; i < 80 && !(got(H, p) && got(J, q)); i++ {
			J.send("PKT " + hex.EncodeToString(p))
			H.send("PKT " + hex.EncodeToString(q))
			time.Sleep(100 * time.Millisecond)
		}
		if !got(H, p) || !got(J, q) {
			t.Fatal("packets did not flow through the relay tunnel")
		}
		if u, c := r.TURNPackets(); u != 0 || c == 0 {
			t.Fatalf("TURN packets: udp=%d tcp=%d (clients must use only the tunnel)", u, c)
		}
	})
	t.Run("never: the tunnel is not used even though the server offers it", func(t *testing.T) {
		r, _ := tunnelServer(t, "")
		H, _ := connectPair(t, r, map[string]any{"tcpRelay": "never"})
		if st := status(t, H); st["relayMode"] != "udp" {
			t.Fatalf("relayMode: %v", st["relayMode"])
		}
		if _, c := r.TURNPackets(); c != 0 {
			t.Fatalf("no TCP expected, got %d", c)
		}
	})
	t.Run("auto: plain UDP when UDP works", func(t *testing.T) {
		r, _ := tunnelServer(t, "")
		H, _ := connectPair(t, r, map[string]any{"tcpRelay": "auto"})
		if st := status(t, H); st["relayMode"] != "udp" {
			t.Fatalf("relayMode: %v", st["relayMode"])
		}
	})
	t.Run("auto: falls back to the tunnel when the UDP TURN port does not answer", func(t *testing.T) {
		t.Setenv("GL_GNS_DEBUG", "msg")
		t.Setenv("GL_SVC_DEBUG", "1")
		lip := nonLoopbackIPv4()
		if lip == "" {
			t.Skip("no non-loopback IPv4")
		}
		dead := freeUDPPort(t) // nothing listens there: stands in for a firewall dropping UDP
		r := svcServer(t, Config{TURNAddr: lip + ":0", TURNTLSAddr: lip + ":0", RelayIP: lip, PublicTURN: fmt.Sprintf("%s:%d", lip, dead)})
		t.Cleanup(func() { if t.Failed() { u, c := r.TURNPackets(); t.Logf("TURN packet counters: UDP=%d TLS=%d", u, c) } })
		H, J := connectPair(t, r, map[string]any{"tcpRelay": "auto"})
		if status(t, H)["relayMode"] != "tls-tunnel" || status(t, J)["relayMode"] != "tls-tunnel" {
			t.Fatal("auto mode must switch to the tunnel when UDP is blocked")
		}
	})
	t.Run("a relay whose certificate is not from this server's CA is refused", func(t *testing.T) {
		lip := nonLoopbackIPv4()
		if lip == "" {
			t.Skip("no non-loopback IPv4")
		}
		// a plain TLS listener with a certificate from a DIFFERENT CA stands in for a man in the middle
		impostor := svcServer(t, Config{TURNAddr: lip + ":0", TURNTLSAddr: lip + ":0", RelayIP: lip, Region: "impostor"})
		r := svcServer(t, Config{TURNAddr: lip + ":0", RelayIP: lip, PublicTURNTLS: impostor.TURNTLSAddr, Region: "real"})
		H := startSNode(t, filepath.Join(t.TempDir(), "h.id"))
		m := ctl(t, H, js(map[string]any{"cmd": "host", "servers": []string{r.HTTPAddr}, "tcpRelay": "always"}))
		if m["ok"] != false || !strings.Contains(m["error"].(string), "certificate is not signed") {
			t.Fatalf("impostor tunnel must be refused: %v", m)
		}
	})
	t.Run("a server without a tunnel says so when 'always' is requested", func(t *testing.T) {
		lip := nonLoopbackIPv4()
		if lip == "" {
			t.Skip("no non-loopback IPv4")
		}
		r := svcServer(t, Config{TURNAddr: lip + ":0", RelayIP: lip})
		H := startSNode(t, filepath.Join(t.TempDir(), "h.id"))
		// no server_tls advertised: 'always' cannot be honoured, and the session must not silently fall back to UDP
		m := ctl(t, H, js(map[string]any{"cmd": "host", "servers": []string{r.HTTPAddr}, "tcpRelay": "always"}))
		if m["ok"] != false || !strings.Contains(m["error"].(string), "TCP relay") {
			t.Fatalf("expected a clear refusal: %v", m)
		}
	})
	if m := ctl(t, startSNode(t, filepath.Join(t.TempDir(), "x.id")), `{"cmd":"host","servers":["127.0.0.1:1"],"tcpRelay":"sometimes"}`); m["ok"] != false || !strings.Contains(m["error"].(string), "tcpRelay") {
		t.Fatalf("bad tcpRelay value: %v", m)
	}
}

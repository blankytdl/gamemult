package server

import (
	"bytes"
	"crypto/ed25519"
	"encoding/hex"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func adminPost(t *testing.T, hs *httptest.Server, path, token string, body any) int {
	b, _ := json.Marshal(body)
	r, _ := http.NewRequest("POST", hs.URL+path, bytes.NewReader(b))
	if token != "" {
		r.Header.Set("Authorization", "Bearer "+token)
	}
	c, _ := do(t, r)
	return c
}

func signedPost(t *testing.T, hs *httptest.Server, who ident, path string, body any) (int, []byte) {
	b, _ := json.Marshal(body)
	return do(t, who.req("POST", hs.URL+path, path, b, time.Now().UnixMilli()))
}
func signedGet(t *testing.T, hs *httptest.Server, who ident, path string) (int, []byte) {
	return do(t, who.req("GET", hs.URL+path, path, nil, time.Now().UnixMilli()))
}

func TestRevocation(t *testing.T) {
	dir := t.TempDir()
	cfg := Config{Region: "t", AdminToken: "s3cret-token", RevokedFile: filepath.Join(dir, "rev.json")}
	s := NewServer(cfg, bytes.Repeat([]byte{7}, 32))
	hs := httptest.NewServer(s.Handler())
	defer hs.Close()
	bad, good, peer := newIdent(), newIdent(), newIdent()
	badHex := hex.EncodeToString(bad.pub)

	if c := send(t, hs, bad, peer, "x", `{}`); c != 204 {
		t.Fatalf("before revocation: %d", c)
	}
	t.Run("admin API needs the token", func(t *testing.T) {
		if c := adminPost(t, hs, "/v1/admin/revoke", "", map[string]string{"key": badHex}); c != 403 {
			t.Fatalf("no token: %d", c)
		}
		if c := adminPost(t, hs, "/v1/admin/revoke", "wrong", map[string]string{"key": badHex}); c != 403 {
			t.Fatalf("wrong token: %d", c)
		}
		if c := adminPost(t, hs, "/v1/admin/revoke", "s3cret-token", map[string]string{"key": "zz"}); c != 400 {
			t.Fatalf("bad key: %d", c)
		}
	})
	t.Run("disabled without a configured token", func(t *testing.T) {
		_, hs2 := newTestServer(t)
		if c := adminPost(t, hs2, "/v1/admin/revoke", "anything", map[string]string{"key": badHex}); c != 404 {
			t.Fatalf("expected 404, got %d", c)
		}
	})
	if c := adminPost(t, hs, "/v1/admin/revoke", "s3cret-token", map[string]string{"key": badHex, "reason": "cheating"}); c != 204 {
		t.Fatalf("revoke: %d", c)
	}
	t.Run("a revoked key is refused everywhere, others are not", func(t *testing.T) {
		if c := send(t, hs, bad, peer, "x", `{}`); c != 403 {
			t.Fatalf("revoked send: %d", c)
		}
		if c, _ := signedGet(t, hs, bad, "/v1/signal/poll?wait=0"); c != 403 {
			t.Fatalf("revoked poll: %d", c)
		}
		if c, _ := signedPost(t, hs, bad, "/v1/presence", map[string]string{"status": "online"}); c != 403 {
			t.Fatalf("revoked presence: %d", c)
		}
		if c := send(t, hs, good, peer, "x", `{}`); c != 204 {
			t.Fatalf("good key must still work: %d", c)
		}
	})
	t.Run("the list is CA-signed and verifiable", func(t *testing.T) {
		r, _ := http.NewRequest("GET", hs.URL+"/v1/revoked", nil)
		c, b := do(t, r)
		var l struct {
			Keys    []string
			Updated int64
			Sig     string
		}
		if c != 200 || json.Unmarshal(b, &l) != nil || len(l.Keys) != 1 || l.Keys[0] != badHex {
			t.Fatalf("list: %d %s", c, b)
		}
		sig, _ := hex.DecodeString(l.Sig)
		if !ed25519.Verify(s.ca.pub, RevocationPayload(l.Updated, l.Keys), sig) {
			t.Fatal("CA signature does not verify")
		}
		if ed25519.Verify(s.ca.pub, RevocationPayload(l.Updated, nil), sig) {
			t.Fatal("signature must cover the keys")
		}
	})
	t.Run("persists across restarts and can be undone", func(t *testing.T) {
		s2 := NewServer(cfg, bytes.Repeat([]byte{7}, 32))
		if !s2.rev.has(badHex) {
			t.Fatal("revocation lost on restart")
		}
		if c := adminPost(t, hs, "/v1/admin/unrevoke", "s3cret-token", map[string]string{"key": badHex}); c != 204 {
			t.Fatalf("unrevoke: %d", c)
		}
		if c := send(t, hs, bad, peer, "x", `{}`); c != 204 {
			t.Fatalf("after unrevoke: %d", c)
		}
	})
}

func TestFriendsAndPresence(t *testing.T) {
	dir := t.TempDir()
	cfg := Config{Region: "t", FriendsFile: filepath.Join(dir, "friends.json")}
	s := NewServer(cfg, bytes.Repeat([]byte{7}, 32))
	hs := httptest.NewServer(s.Handler())
	defer hs.Close()
	a, b, c := newIdent(), newIdent(), newIdent()
	ah, bh, ch := hex.EncodeToString(a.pub), hex.EncodeToString(b.pub), hex.EncodeToString(c.pub)
	type list struct {
		Friends []struct {
			Key, Name, Status, Game, Invite string
			Online                          bool
		}
		Incoming []map[string]string
		Outgoing []string
	}
	get := func(who ident) list {
		code, body := signedGet(t, hs, who, "/v1/friends")
		var l list
		if code != 200 || json.Unmarshal(body, &l) != nil {
			t.Fatalf("list: %d %s", code, body)
		}
		return l
	}
	pres := func(who ident, m map[string]string) int { c, _ := signedPost(t, hs, who, "/v1/presence", m); return c }

	if pres(a, map[string]string{"name": "Alice", "status": "online"}) != 204 || pres(b, map[string]string{"name": "Bob\x00\n", "status": "ingame", "game": "Generals", "invite": "GL1-abc"}) != 204 {
		t.Fatal("presence")
	}
	t.Run("a request is not a friendship", func(t *testing.T) {
		if code, _ := signedPost(t, hs, a, "/v1/friends/add", map[string]string{"key": bh}); code != 204 {
			t.Fatalf("add: %d", code)
		}
		la, lb := get(a), get(b)
		if len(la.Friends) != 0 || len(la.Outgoing) != 1 || la.Outgoing[0] != bh {
			t.Fatalf("alice: %+v", la)
		}
		if len(lb.Friends) != 0 || len(lb.Incoming) != 1 || lb.Incoming[0]["key"] != ah || lb.Incoming[0]["name"] != "Alice" {
			t.Fatalf("bob: %+v", lb)
		}
	})
	t.Run("presence and invite are hidden from non-friends", func(t *testing.T) {
		if lc := get(c); len(lc.Friends) != 0 || len(lc.Incoming) != 0 {
			t.Fatalf("carol sees: %+v", lc)
		}
		if lb := get(b); strings.Contains(mustJSON(lb), "GL1-") || strings.Contains(mustJSON(get(a)), "GL1-") {
			t.Fatal("invite leaked before the friendship was mutual")
		}
	})
	t.Run("mutual friends see name, status, game and invite", func(t *testing.T) {
		if code, _ := signedPost(t, hs, b, "/v1/friends/add", map[string]string{"key": ah}); code != 204 {
			t.Fatal(code)
		}
		la := get(a)
		if len(la.Friends) != 1 || la.Friends[0].Key != bh || la.Friends[0].Name != "Bob" || !la.Friends[0].Online || la.Friends[0].Status != "ingame" || la.Friends[0].Game != "Generals" || la.Friends[0].Invite != "GL1-abc" {
			t.Fatalf("alice sees: %+v", la)
		}
	})
	t.Run("presence expires", func(t *testing.T) {
		base := time.Now()
		s.now = func() time.Time { return base.Add(2 * presenceTTL) }
		// the test client signs with wall-clock time, so widen the skew by moving the server clock only for the lookup
		s.fr.mu.Lock()
		p := s.fr.pres[bh]
		p.Seen = base.Add(-time.Hour)
		s.fr.pres[bh] = p
		s.fr.mu.Unlock()
		s.now = time.Now
		l := get(a)
		if len(l.Friends) != 1 || l.Friends[0].Online || l.Friends[0].Status != "offline" || l.Friends[0].Invite != "" {
			t.Fatalf("expired presence still shown: %+v", l)
		}
	})
	t.Run("validation", func(t *testing.T) {
		if pres(a, map[string]string{"status": "hacking"}) != 400 {
			t.Fatal("bad status accepted")
		}
		if pres(a, map[string]string{"status": "online", "invite": "https://evil"}) != 400 {
			t.Fatal("non-invite accepted")
		}
		if code, _ := signedPost(t, hs, a, "/v1/friends/add", map[string]string{"key": ah}); code != 400 {
			t.Fatal("adding yourself must fail")
		}
		if code, _ := signedPost(t, hs, a, "/v1/friends/add", map[string]string{"key": "nope"}); code != 400 {
			t.Fatal("bad key accepted")
		}
	})
	t.Run("persisted, and removal drops both directions", func(t *testing.T) {
		s2 := NewServer(cfg, bytes.Repeat([]byte{7}, 32))
		if !s2.fr.mutual(ah, bh) {
			t.Fatal("friendship lost on restart")
		}
		if code, _ := signedPost(t, hs, a, "/v1/friends/remove", map[string]string{"key": bh}); code != 204 {
			t.Fatal(code)
		}
		if la, lb := get(a), get(b); len(la.Friends)+len(la.Outgoing)+len(la.Incoming)+len(lb.Friends)+len(lb.Outgoing)+len(lb.Incoming) != 0 {
			t.Fatalf("leftovers: %+v %+v", la, lb)
		}
	})
	t.Run("a revoked key cannot be added", func(t *testing.T) {
		s.rev.set(ch, "x", true, time.Now())
		if code, _ := signedPost(t, hs, a, "/v1/friends/add", map[string]string{"key": ch}); code != 404 {
			t.Fatalf("got %d", code)
		}
	})
}

func mustJSON(v any) string { b, _ := json.Marshal(v); return string(b) }

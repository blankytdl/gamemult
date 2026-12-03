package update

import (
	"crypto/ed25519"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"testing"
)

func keys(t *testing.T) (ed25519.PublicKey, ed25519.PrivateKey) {
	pub, priv, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	return pub, priv
}

func manifest(t *testing.T, version string, files ...File) []byte {
	b, err := json.Marshal(Manifest{Version: version, Released: 1, Files: files})
	if err != nil {
		t.Fatal(err)
	}
	return b
}
func good(name string) File {
	return File{Name: name, URL: "https://example.org/" + name, SHA256: strings.Repeat("ab", 32), Size: 10}
}

func TestVerify(t *testing.T) {
	pub, priv := keys(t)
	pub2, priv2 := keys(t)
	otherPub, _ := keys(t)
	m := manifest(t, "1.2.3", good("Setup.exe"))
	sig := ed25519.Sign(priv, m)

	if got, err := Verify(m, sig, []ed25519.PublicKey{pub}); err != nil || got.Version != "1.2.3" {
		t.Fatalf("valid: %v", err)
	}
	if _, err := Verify(m, []byte(hex.EncodeToString(sig)), []ed25519.PublicKey{pub}); err != nil {
		t.Fatalf("hex signature: %v", err)
	}
	if _, err := Verify(m, ed25519.Sign(priv2, m), []ed25519.PublicKey{pub, pub2}); err != nil {
		t.Fatalf("key rotation (two pinned keys): %v", err)
	}
	for name, tc := range map[string]struct {
		m, s []byte
		k    []ed25519.PublicKey
	}{
		"no pinned key (updates disabled)": {m, sig, nil},
		"unpinned signer":                  {m, sig, []ed25519.PublicKey{otherPub}},
		"tampered manifest":                {append(append([]byte(nil), m...), ' '), sig, []ed25519.PublicKey{pub}},
		"short signature":                  {m, sig[:10], []ed25519.PublicKey{pub}},
		"empty":                            {nil, sig, []ed25519.PublicKey{pub}},
		"oversized":                        {make([]byte, MaxManifest+1), sig, []ed25519.PublicKey{pub}},
	} {
		if _, err := Verify(tc.m, tc.s, tc.k); err == nil {
			t.Errorf("%s: must be rejected", name)
		}
	}
	// signed but malicious content is still rejected
	for name, bad := range map[string][]byte{
		"path traversal in file name": manifest(t, "1.0.0", File{Name: "../evil.exe", URL: "https://x/y", SHA256: strings.Repeat("ab", 32), Size: 1}),
		"windows path in file name":   manifest(t, "1.0.0", File{Name: `C:\evil.exe`, URL: "https://x/y", SHA256: strings.Repeat("ab", 32), Size: 1}),
		"http download":               manifest(t, "1.0.0", File{Name: "a.exe", URL: "http://example.org/a.exe", SHA256: strings.Repeat("ab", 32), Size: 1}),
		"bad hash":                    manifest(t, "1.0.0", File{Name: "a.exe", URL: "https://x/y", SHA256: "zz", Size: 1}),
		"zero size":                   manifest(t, "1.0.0", File{Name: "a.exe", URL: "https://x/y", SHA256: strings.Repeat("ab", 32)}),
		"bad version":                 manifest(t, "1.0", good("a.exe")),
		"no files":                    manifest(t, "1.0.0"),
		"unknown field":               []byte(`{"version":"1.0.0","files":[],"run":"calc.exe"}`),
	} {
		if _, err := Verify(bad, ed25519.Sign(priv, bad), []ed25519.PublicKey{pub}); err == nil {
			t.Errorf("%s: must be rejected even when signed", name)
		}
	}
}

func TestNewer(t *testing.T) {
	for _, c := range []struct {
		cur, cand string
		want      bool
	}{{"1.0.0", "1.0.1", true}, {"1.0.9", "1.1.0", true}, {"1.9.9", "2.0.0", true}, {"1.0.0", "1.0.0", false}, {"2.0.0", "1.9.9", false}, {"1.0.0-beta", "1.0.0", true}, {"1.0.0", "1.0.0-beta", false}, {"1.0.0-alpha", "1.0.0-beta", true}, {"v1.0.0", "1.0.1", true}, {"1.2.0", "1.10.0", true}} {
		got, err := Newer(c.cur, c.cand)
		if err != nil || got != c.want {
			t.Errorf("Newer(%s,%s)=%v,%v want %v", c.cur, c.cand, got, err, c.want)
		}
	}
	for _, bad := range []string{"", "1", "1.0", "1.0.0.0", "a.b.c", "01.0.0", "-1.0.0", "1.0.x"} {
		if _, err := Newer("1.0.0", bad); err == nil {
			t.Errorf("%q must be rejected", bad)
		}
	}
	m := &Manifest{MinVersion: "1.5.0"}
	if ok, _ := m.CanUpdateFrom("1.4.9"); ok {
		t.Error("below min_version")
	}
	if ok, _ := m.CanUpdateFrom("1.5.0"); !ok {
		t.Error("at min_version")
	}
}

func TestCheckAndDownload(t *testing.T) {
	pub, priv := keys(t)
	payload := []byte("installer-bytes")
	sum := sha256.Sum256(payload)
	var srv *httptest.Server
	mux := http.NewServeMux()
	srv = httptest.NewServer(mux)
	defer srv.Close()
	f := File{Name: "GameLink-Setup.exe", URL: srv.URL + "/dl/GameLink-Setup.exe", SHA256: hex.EncodeToString(sum[:]), Size: int64(len(payload))}
	m := manifest(t, "2.0.0", f)
	serve := func(manifestBytes, sig []byte, file []byte) {
		mux.HandleFunc("/latest.json", func(w http.ResponseWriter, r *http.Request) { w.Write(manifestBytes) })
		mux.HandleFunc("/latest.json.sig", func(w http.ResponseWriter, r *http.Request) { w.Write([]byte(hex.EncodeToString(sig))) })
		mux.HandleFunc("/dl/GameLink-Setup.exe", func(w http.ResponseWriter, r *http.Request) { w.Write(file) })
	}
	serve(m, ed25519.Sign(priv, m), payload)
	c := &Client{Pinned: []ed25519.PublicKey{pub}}

	got, err := c.Check(srv.URL+"/latest.json", "1.0.0")
	if err != nil || got == nil || got.Version != "2.0.0" {
		t.Fatalf("check: %v %v", got, err)
	}
	if got, err := c.Check(srv.URL+"/latest.json", "2.0.0"); err != nil || got != nil {
		t.Fatalf("same version must report no update: %v %v", got, err)
	}
	if got, err := c.Check(srv.URL+"/latest.json", "3.0.0"); err != nil || got != nil {
		t.Fatalf("a server offering an OLDER version (rollback) must be ignored: %v %v", got, err)
	}
	dir := t.TempDir()
	p, err := c.Download(got.Files[0], dir)
	if err != nil {
		t.Fatal(err)
	}
	if b, _ := os.ReadFile(p); string(b) != string(payload) {
		t.Fatal("content")
	}
	// a hijacked mirror serving different bytes
	evil := f
	evil.URL = srv.URL + "/dl/GameLink-Setup.exe"
	evil.SHA256 = strings.Repeat("00", 32)
	if _, err := c.Download(evil, dir); err == nil || !strings.Contains(err.Error(), "SHA-256") {
		t.Fatalf("hash mismatch must fail: %v", err)
	}
	if entries, _ := os.ReadDir(dir); len(entries) != 1 {
		t.Fatalf("failed downloads must leave nothing behind: %v", entries)
	}
	short := f
	short.Size = int64(len(payload)) + 5
	if _, err := c.Download(short, dir); err == nil {
		t.Fatal("size mismatch must fail")
	}
	if _, err := (&Client{Pinned: []ed25519.PublicKey{pub}}).Download(File{Name: "a", URL: "http://evil.example/a", SHA256: f.SHA256, Size: 1}, dir); err == nil {
		t.Fatal("plain http must be refused")
	}
}

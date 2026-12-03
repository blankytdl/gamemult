package update

import (
	"crypto/ed25519"
	"encoding/hex"
	"encoding/json"
	"os"
	"strings"
	"testing"
)

// Cross-language vectors shared with the C++ client (transport/src/update.cpp): both must agree on every case.
// Regenerate with GL_UPDATE_VECTORS=1 (Ed25519 is deterministic, so the file is stable).
type vcase struct {
	Name     string `json:"name"`
	Manifest string `json:"manifest"`
	Sig      string `json:"sig"`
	Pinned   string `json:"pinned"` // newline-separated hex keys
	OK       bool   `json:"ok"`
}

func seedKey(b byte) ed25519.PrivateKey {
	s := make([]byte, 32)
	for i := range s {
		s[i] = b + byte(i)
	}
	return ed25519.NewKeyFromSeed(s)
}
func pubHex(k ed25519.PrivateKey) string { return hex.EncodeToString(k.Public().(ed25519.PublicKey)) }
func sign(k ed25519.PrivateKey, m string) string { return hex.EncodeToString(ed25519.Sign(k, []byte(m))) }

func makeCases() []vcase {
	k1, k2, other := seedKey(1), seedKey(50), seedKey(100)
	sha := strings.Repeat("ab", 32)
	good := `{"version":"1.2.3","released":1,"notes":"n","files":[{"name":"Setup.exe","url":"https://example.org/Setup.exe","sha256":"` + sha + `","size":10}]}`
	mk := func(file string) string {
		return `{"version":"1.0.0","files":[` + file + `]}`
	}
	f := func(name, url, h string, size string) string {
		return `{"name":"` + name + `","url":"` + url + `","sha256":"` + h + `","size":` + size + `}`
	}
	var c []vcase
	add := func(name, m string, signer ed25519.PrivateKey, pinned string, ok bool) {
		c = append(c, vcase{name, m, sign(signer, m), pinned, ok})
	}
	add("valid", good, k1, pubHex(k1), true)
	add("valid, key rotation (second pinned key signs)", good, k2, pubHex(k1)+"\n"+pubHex(k2), true)
	add("unpinned signer", good, other, pubHex(k1), false)
	add("no pinned key", good, k1, "", false)
	c = append(c, vcase{"tampered manifest", good + " ", sign(k1, good), pubHex(k1), false})
	c = append(c, vcase{"short signature", good, sign(k1, good)[:20], pubHex(k1), false})
	add("path traversal name", mk(f("../evil.exe", "https://x/y", sha, "1")), k1, pubHex(k1), false)
	add("windows path name", mk(f(`C:\\evil.exe`, "https://x/y", sha, "1")), k1, pubHex(k1), false)
	add("dot file name", mk(f(".hidden", "https://x/y", sha, "1")), k1, pubHex(k1), false)
	add("http download", mk(f("a.exe", "http://example.org/a.exe", sha, "1")), k1, pubHex(k1), false)
	add("loopback http allowed (tests)", mk(f("a.exe", "http://127.0.0.1:8080/a.exe", sha, "1")), k1, pubHex(k1), true)
	add("bad hash", mk(f("a.exe", "https://x/y", "zz", "1")), k1, pubHex(k1), false)
	add("zero size", mk(f("a.exe", "https://x/y", sha, "0")), k1, pubHex(k1), false)
	add("huge size", mk(f("a.exe", "https://x/y", sha, "999999999999")), k1, pubHex(k1), false)
	add("bad version", `{"version":"1.0","files":[`+f("a.exe", "https://x/y", sha, "1")+`]}`, k1, pubHex(k1), false)
	add("leading zero version", `{"version":"01.0.0","files":[`+f("a.exe", "https://x/y", sha, "1")+`]}`, k1, pubHex(k1), false)
	add("no files", `{"version":"1.0.0","files":[]}`, k1, pubHex(k1), false)
	add("unknown top-level field", `{"version":"1.0.0","run":"calc.exe","files":[`+f("a.exe", "https://x/y", sha, "1")+`]}`, k1, pubHex(k1), false)
	add("unknown file field", `{"version":"1.0.0","files":[{"name":"a.exe","url":"https://x/y","sha256":"`+sha+`","size":1,"exec":true}]}`, k1, pubHex(k1), false)
	return c
}

func TestVectors(t *testing.T) {
	want := makeCases()
	const path = "testdata/vectors.json"
	if os.Getenv("GL_UPDATE_VECTORS") == "1" {
		b, _ := json.MarshalIndent(want, "", "  ")
		if err := os.WriteFile(path, append(b, '\n'), 0o644); err != nil {
			t.Fatal(err)
		}
	}
	b, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	var got []vcase
	if json.Unmarshal(b, &got) != nil || len(got) != len(want) {
		t.Fatal("vector file unreadable or stale; run with GL_UPDATE_VECTORS=1")
	}
	for i, c := range got {
		keys, err := ParseKeys(c.Pinned)
		if err != nil {
			t.Fatal(err)
		}
		_, verr := Verify([]byte(c.Manifest), []byte(c.Sig), keys)
		if (verr == nil) != c.OK {
			t.Errorf("%s: Go says ok=%v (%v), vector says %v", c.Name, verr == nil, verr, c.OK)
		}
		if got[i] != want[i] {
			t.Errorf("%s: vector changed", c.Name)
		}
	}
}

package invite

import (
	"encoding/hex"
	"encoding/json"
	"os"
	"strings"
	"testing"
	"time"
)

func sample() Invite {
	iv := Invite{Servers: []string{"relay1.example.ir:8443", "185.10.20.30:8443"}}
	for i := range iv.CAPub {
		iv.CAPub[i] = byte(i + 1)
		iv.Host[i] = byte(200 - i)
	}
	for i := range iv.Network {
		iv.Network[i] = byte(i * 7)
	}
	return iv
}

func TestRoundTripAndLink(t *testing.T) {
	iv := sample()
	iv.Expires = time.Now().Add(time.Hour)
	code, err := iv.Encode()
	if err != nil || !strings.HasPrefix(code, "GL1-") {
		t.Fatal(code, err)
	}
	for _, in := range []string{code, "gamelink://join/" + code, strings.ToLower(code), strings.ReplaceAll(code, "-", "")[0:0] + code} {
		got, err := Decode(in, time.Now())
		if err != nil {
			t.Fatalf("%q: %v", in, err)
		}
		if got.CAPub != iv.CAPub || got.Host != iv.Host || got.Network != iv.Network ||
			len(got.Servers) != 2 || got.Servers[0] != iv.Servers[0] || got.Servers[1] != iv.Servers[1] {
			t.Fatal("mismatch")
		}
	}
}

func TestRejectsTypoExpiredAndGarbage(t *testing.T) {
	iv := sample()
	code, _ := iv.Encode()
	bad := []byte(code)
	i := len(bad) - 3
	if bad[i] == 'A' {
		bad[i] = 'B'
	} else {
		bad[i] = 'A'
	}
	if _, err := Decode(string(bad), time.Now()); err == nil {
		t.Fatal("typo accepted")
	}
	iv.Expires = time.Now().Add(-time.Hour)
	c2, _ := iv.Encode()
	if _, err := Decode(c2, time.Now()); err == nil {
		t.Fatal("expired accepted")
	}
	for _, g := range []string{"", "GL1-", "GL1-AAAA", "hello", "GL1-!!!!"} {
		if _, err := Decode(g, time.Now()); err == nil {
			t.Fatalf("garbage %q accepted", g)
		}
	}
	if _, err := (Invite{}).Encode(); err == nil {
		t.Fatal("empty servers accepted")
	}
	if _, err := (Invite{Servers: []string{"bad host/x"}}).Encode(); err == nil {
		t.Fatal("bad address accepted")
	}
}

type vector struct {
	Code    string   `json:"code"`
	Servers []string `json:"servers"`
	CAPub   string   `json:"ca_pub"`
	Host    string   `json:"host"`
	Network string   `json:"network"`
	Expires int64    `json:"expires"` // unix seconds, 0 = none
}

// testdata/vectors.json is shared with the C++ implementation (transport/tests/invite_test.cpp).
// UPDATE_VECTORS=1 regenerates it; otherwise it is verified so it cannot rot.
func TestSharedVectors(t *testing.T) {
	mk := func(servers []string, seed byte, exp int64) vector {
		iv := Invite{Servers: servers}
		for i := range iv.CAPub {
			iv.CAPub[i] = seed + byte(i)
			iv.Host[i] = 255 - seed - byte(i)
		}
		for i := range iv.Network {
			iv.Network[i] = seed ^ byte(i*13)
		}
		if exp != 0 {
			iv.Expires = time.Unix(exp, 0)
		}
		code, err := iv.Encode()
		if err != nil {
			t.Fatal(err)
		}
		return vector{code, servers, hex.EncodeToString(iv.CAPub[:]), hex.EncodeToString(iv.Host[:]), hex.EncodeToString(iv.Network[:]), exp}
	}
	vs := []vector{
		mk([]string{"relay1.example.ir:8443"}, 1, 0),
		mk([]string{"185.10.20.30:8443", "relay2.example.ir:8443"}, 7, 4102444800), // year 2100
		mk([]string{"a:1", "b:2", "c:3", "d:4", "e:5", "f:6"}, 200, 0),
		mk([]string{"10.77.0.1:8443"}, 99, 4102444800),
	}
	if os.Getenv("UPDATE_VECTORS") == "1" {
		b, _ := json.MarshalIndent(vs, "", "  ")
		os.MkdirAll("testdata", 0o755)
		if err := os.WriteFile("testdata/vectors.json", b, 0o644); err != nil {
			t.Fatal(err)
		}
		return
	}
	b, err := os.ReadFile("testdata/vectors.json")
	if err != nil {
		t.Fatal(err)
	}
	var got []vector
	json.Unmarshal(b, &got)
	if len(got) != len(vs) {
		t.Fatalf("vectors out of date: run UPDATE_VECTORS=1 go test")
	}
	for i := range vs {
		if got[i].Code != vs[i].Code {
			t.Fatalf("vector %d out of date: run UPDATE_VECTORS=1 go test ./invite", i)
		}
		if _, err := Decode(got[i].Code, time.Unix(1700000000, 0)); err != nil {
			t.Fatalf("vector %d: %v", i, err)
		}
	}
}

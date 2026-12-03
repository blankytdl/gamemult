package lan

import (
	"crypto/ed25519"
	"encoding/hex"
	"encoding/json"
	"os"
	"testing"
	"time"
)

// Cross-language vectors: the C++ client (transport/src/lan.cpp) must decode what Go signs and, with the same
// key and clock, produce byte-identical packets (Ed25519 is deterministic). Regenerate with GL_UPDATE_VECTORS=1.
type vector struct {
	SeedHex    string `json:"seed_hex"`
	NowMs      int64  `json:"now_ms"`
	Payload    string `json:"payload"`
	PacketHex  string `json:"packet_hex"`
	HostPubHex string `json:"host_pub_hex"`
}

func makeVectors(t *testing.T) []vector {
	var out []vector
	for i, p := range []string{`{"game":"Generals","name":"Alice","invite":"GL1-ABC"}`, `x`, string(make([]byte, 700))} {
		seed := make([]byte, 32)
		for j := range seed {
			seed[j] = byte(i*32 + j + 1)
		}
		priv := ed25519.NewKeyFromSeed(seed)
		now := time.UnixMilli(1_700_000_000_123 + int64(i))
		pkt, err := encode(priv, []byte(p), now)
		if err != nil {
			t.Fatal(err)
		}
		out = append(out, vector{hex.EncodeToString(seed), now.UnixMilli(), p, hex.EncodeToString(pkt), hex.EncodeToString(priv.Public().(ed25519.PublicKey))})
	}
	return out
}

func TestVectors(t *testing.T) {
	want := makeVectors(t)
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
	var got []vector
	if json.Unmarshal(b, &got) != nil || len(got) != len(want) {
		t.Fatal("vector file unreadable; run with GL_UPDATE_VECTORS=1")
	}
	for i := range want {
		if got[i] != want[i] {
			t.Fatalf("vector %d changed: the wire format must not change silently", i)
		}
		pkt, _ := hex.DecodeString(got[i].PacketHex)
		if _, pl, _, err := decode(pkt, time.UnixMilli(got[i].NowMs)); err != nil || string(pl) != got[i].Payload {
			t.Fatalf("vector %d does not decode: %v", i, err)
		}
	}
}

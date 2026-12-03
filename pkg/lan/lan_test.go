package lan

import (
	"crypto/ed25519"
	"crypto/rand"
	"net"
	"testing"
	"time"
)

func key() ed25519.PrivateKey { _, k, _ := ed25519.GenerateKey(rand.Reader); return k }

func waitFor(t *testing.T, f func() bool) bool {
	for i := 0; i < 100; i++ {
		if f() {
			return true
		}
		time.Sleep(20 * time.Millisecond)
	}
	return false
}

func TestAnnounceDiscoverOverUDP(t *testing.T) {
	l, err := Listen("127.0.0.1:0", time.Minute)
	if err != nil {
		t.Fatal(err)
	}
	defer l.Close()
	k := key()
	stop := make(chan struct{})
	defer close(stop)
	if err := Announce(k, func() []byte { return []byte(`{"game":"X","invite":"GL1-AAAA"}`) }, []string{l.Addr().String()}, 50*time.Millisecond, stop); err != nil {
		t.Fatal(err)
	}
	if !waitFor(t, func() bool { return len(l.Sessions()) == 1 }) {
		t.Fatal("session not discovered")
	}
	s := l.Sessions()[0]
	if string(s.Host) != string(k.Public().(ed25519.PublicKey)) || string(s.Payload) != `{"game":"X","invite":"GL1-AAAA"}` {
		t.Fatalf("wrong session %+v", s)
	}
}

func TestRejectsForgeryTamperStaleReplayOversize(t *testing.T) {
	now := time.Now()
	k := key()
	good, _ := encode(k, []byte("hello"), now)
	if _, _, _, err := decode(good, now); err != nil {
		t.Fatal(err)
	}
	tam := append([]byte(nil), good...)
	tam[50] ^= 1 // flip a payload bit
	if _, _, _, err := decode(tam, now); err == nil {
		t.Fatal("tampered accepted")
	}
	other := key()
	forged := append([]byte(nil), good...)
	copy(forged[5:37], other.Public().(ed25519.PublicKey)) // claim another identity
	if _, _, _, err := decode(forged, now); err == nil {
		t.Fatal("identity forgery accepted")
	}
	old, _ := encode(k, []byte("hello"), now.Add(-time.Minute))
	if _, _, _, err := decode(old, now); err == nil {
		t.Fatal("stale accepted")
	}
	if _, err := encode(k, make([]byte, maxPayload+1), now); err == nil {
		t.Fatal("oversize encoded")
	}
	if _, _, _, err := decode([]byte("GLANjunk"), now); err == nil {
		t.Fatal("junk accepted")
	}

	// replay: same packet twice, then an older-timestamp packet must not overwrite the newer one
	l, _ := Listen("127.0.0.1:0", time.Minute)
	defer l.Close()
	c, _ := net.Dial("udp4", l.Addr().String())
	defer c.Close()
	p2, _ := encode(k, []byte("new"), time.Now())
	p1, _ := encode(k, []byte("older"), time.Now().Add(-5*time.Second))
	c.Write(p2)
	waitFor(t, func() bool { return len(l.Sessions()) == 1 })
	c.Write(p1)
	time.Sleep(150 * time.Millisecond)
	if s := l.Sessions(); len(s) != 1 || string(s[0].Payload) != "new" {
		t.Fatalf("replayed older packet overwrote newer: %+v", s)
	}
}

func TestSessionsExpire(t *testing.T) {
	l, _ := Listen("127.0.0.1:0", 100*time.Millisecond)
	defer l.Close()
	c, _ := net.Dial("udp4", l.Addr().String())
	defer c.Close()
	p, _ := encode(key(), []byte("x"), time.Now())
	c.Write(p)
	if !waitFor(t, func() bool { return len(l.Sessions()) == 1 }) {
		t.Fatal("not seen")
	}
	time.Sleep(250 * time.Millisecond)
	if len(l.Sessions()) != 0 {
		t.Fatal("did not expire")
	}
}

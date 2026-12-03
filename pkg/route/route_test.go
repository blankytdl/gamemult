package route

import (
	"context"
	"net/http"
	"net/http/httptest"
	"testing"
	"time"
)

func srv(delay time.Duration) *httptest.Server {
	return httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		time.Sleep(delay)
		w.Write([]byte("pong"))
	}))
}

func TestPicksFastestAndSkipsUnreachable(t *testing.T) {
	slow, fast := srv(80*time.Millisecond), srv(5*time.Millisecond)
	defer slow.Close()
	defer fast.Close()
	// "foreign" server: blackholed, never answers (simulates blocked international route)
	hole := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		select {
		case <-time.After(5 * time.Second):
		case <-r.Context().Done():
		}
	}))
	defer hole.Close()
	dead := "http://127.0.0.1:1" // connection refused

	t0 := time.Now()
	rs := Probe(context.Background(), http.DefaultClient, []string{hole.URL, slow.URL, dead, fast.URL}, 3, 300*time.Millisecond)
	if el := time.Since(t0); el > 1500*time.Millisecond {
		t.Fatalf("probing blocked servers must not stall: %v", el)
	}
	best, err := Best(rs)
	if err != nil || best.URL != fast.URL {
		t.Fatalf("best=%v err=%v all=%v", best, err, rs)
	}
	if rs[1].URL != slow.URL || rs[2].Err == nil || rs[3].Err == nil {
		t.Fatalf("ordering wrong: %+v", rs)
	}
}

func TestNoReachableServer(t *testing.T) {
	rs := Probe(context.Background(), http.DefaultClient, []string{"http://127.0.0.1:1"}, 1, 200*time.Millisecond)
	if _, err := Best(rs); err == nil {
		t.Fatal("expected error")
	}
}

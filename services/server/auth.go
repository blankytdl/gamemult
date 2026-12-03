package server

import (
	"crypto/ed25519"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"io"
	"net/http"
	"strconv"
	"sync"
	"time"
)

// Request authentication: every signaling request is signed by the player's
// persistent Ed25519 identity. Signature covers method, path+query, timestamp
// and the body hash. Timestamps must be within skew, and each signature is
// accepted once (replay protection).
const (
	maxSkew     = 60 * time.Second
	maxBodySize = 32 << 10
)

type replayCache struct {
	mu   sync.Mutex
	seen map[string]time.Time
}

func newReplayCache() *replayCache { return &replayCache{seen: map[string]time.Time{}} }

// check returns false if sig was already seen.
func (c *replayCache) check(sig string, now time.Time) bool {
	c.mu.Lock()
	defer c.mu.Unlock()
	if len(c.seen) > 4096 {
		for k, t := range c.seen {
			if now.Sub(t) > 2*maxSkew {
				delete(c.seen, k)
			}
		}
	}
	if _, ok := c.seen[sig]; ok {
		return false
	}
	c.seen[sig] = now
	return true
}

// SigningPayload is what clients sign: method, request URI, timestamp (ms), a random
// per-request nonce (8-64 hex chars) and the SHA-256 of the body. The nonce makes every
// request's signature unique even when two identical requests share a millisecond
// (Ed25519 is deterministic), so legitimate retries are never mistaken for replays.
func SigningPayload(method, uri string, tsMs int64, nonce string, body []byte) []byte {
	h := sha256.Sum256(body)
	return []byte(method + "\n" + uri + "\n" + strconv.FormatInt(tsMs, 10) + "\n" + nonce + "\n" + hex.EncodeToString(h[:]))
}

func validNonce(n string) bool {
	if len(n) < 8 || len(n) > 64 {
		return false
	}
	for _, c := range n {
		if !(c >= '0' && c <= '9' || c >= 'a' && c <= 'f') {
			return false
		}
	}
	return true
}

// Authenticate verifies the request and returns the caller's public key (hex) and body.
func (s *Server) Authenticate(r *http.Request) (string, []byte, error) {
	pubHex := r.Header.Get("X-GL-Pub")
	sigHex := r.Header.Get("X-GL-Sig")
	ts, err := strconv.ParseInt(r.Header.Get("X-GL-Ts"), 10, 64)
	if err != nil {
		return "", nil, errors.New("bad timestamp")
	}
	nonce := r.Header.Get("X-GL-Nonce")
	if !validNonce(nonce) {
		return "", nil, errors.New("bad nonce")
	}
	pub, err := hex.DecodeString(pubHex)
	if err != nil || len(pub) != ed25519.PublicKeySize {
		return "", nil, errors.New("bad public key")
	}
	sig, err := hex.DecodeString(sigHex)
	if err != nil || len(sig) != ed25519.SignatureSize {
		return "", nil, errors.New("bad signature")
	}
	now := s.now()
	d := now.Sub(time.UnixMilli(ts))
	if d > maxSkew || d < -maxSkew {
		return "", nil, errors.New("timestamp out of range")
	}
	body, err := io.ReadAll(io.LimitReader(r.Body, maxBodySize+1))
	if err != nil || len(body) > maxBodySize {
		return "", nil, errors.New("body too large")
	}
	if !ed25519.Verify(pub, SigningPayload(r.Method, r.URL.RequestURI(), ts, nonce, body), sig) {
		return "", nil, errors.New("signature mismatch")
	}
	if !s.replay.check(sigHex, now) {
		return "", nil, errors.New("replayed request")
	}
	if s.rev.has(pubHex) {
		return "", nil, errRevoked
	}
	return pubHex, body, nil
}

// limiter is a simple per-key token bucket.
type limiter struct {
	mu      sync.Mutex
	rate    float64
	burst   float64
	buckets map[string]*bucket
}
type bucket struct {
	tokens float64
	last   time.Time
}

func newLimiter(rate, burst float64) *limiter {
	return &limiter{rate: rate, burst: burst, buckets: map[string]*bucket{}}
}

func (l *limiter) allow(key string, now time.Time) bool {
	l.mu.Lock()
	defer l.mu.Unlock()
	b := l.buckets[key]
	if b == nil {
		if len(l.buckets) > 20000 {
			l.buckets = map[string]*bucket{}
		}
		b = &bucket{tokens: l.burst, last: now}
		l.buckets[key] = b
	}
	b.tokens += now.Sub(b.last).Seconds() * l.rate
	if b.tokens > l.burst {
		b.tokens = l.burst
	}
	b.last = now
	if b.tokens < 1 {
		return false
	}
	b.tokens--
	return true
}

package server

import (
	"crypto/ed25519"
	"crypto/subtle"
	"encoding/hex"
	"encoding/json"
	"errors"
	"net/http"
	"os"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

// Revocation. GameNetworkingSockets has no certificate revocation list, so GameLink revokes at three levels:
//  1. the server refuses every authenticated request from a revoked key (no new certificates, no signaling,
//     no relay/TURN credentials, no presence),
//  2. certificates are short-lived (Config.CertLifetime, 24 h by default), so an issued certificate expires on its own,
//  3. clients fetch the CA-SIGNED revocation list (GET /v1/revoked) and drop connections from listed keys
//     immediately, without waiting for the certificate to expire.
// Admin endpoints are disabled unless Config.AdminToken is set.

var errRevoked = errors.New("revoked")

type revocations struct {
	mu      sync.Mutex
	keys    map[string]string // pubhex -> reason
	updated int64
	path    string
}

func newRevocations(path string, now time.Time) *revocations {
	r := &revocations{keys: map[string]string{}, path: path, updated: now.Unix()}
	if path != "" {
		if b, err := os.ReadFile(path); err == nil {
			var f struct {
				Keys    map[string]string `json:"keys"`
				Updated int64             `json:"updated"`
			}
			if json.Unmarshal(b, &f) == nil && f.Keys != nil {
				r.keys, r.updated = f.Keys, f.Updated
			}
		}
	}
	return r
}

func (r *revocations) has(pub string) bool {
	r.mu.Lock()
	defer r.mu.Unlock()
	_, ok := r.keys[pub]
	return ok
}

func (r *revocations) set(pub, reason string, revoke bool, now time.Time) error {
	r.mu.Lock()
	defer r.mu.Unlock()
	if revoke {
		r.keys[pub] = reason
	} else {
		delete(r.keys, pub)
	}
	r.updated = now.Unix()
	if r.path == "" {
		return nil
	}
	b, _ := json.Marshal(map[string]any{"keys": r.keys, "updated": r.updated})
	tmp := r.path + ".tmp"
	if err := os.WriteFile(tmp, b, 0o600); err != nil {
		return err
	}
	return os.Rename(tmp, r.path)
}

func (r *revocations) snapshot() ([]string, int64) {
	r.mu.Lock()
	defer r.mu.Unlock()
	ks := make([]string, 0, len(r.keys))
	for k := range r.keys {
		ks = append(ks, k)
	}
	sort.Strings(ks)
	return ks, r.updated
}

// RevocationPayload is what the CA signs: a version tag, the update time and the sorted key list.
// Clients rebuild exactly this string to verify (see transport.cpp).
func RevocationPayload(updated int64, keys []string) []byte {
	return []byte("GLREV1\n" + strconv.FormatInt(updated, 10) + "\n" + strings.Join(keys, "\n"))
}

func validPubHex(s string) bool {
	if len(s) != 64 {
		return false
	}
	_, err := hex.DecodeString(s)
	return err == nil
}

func (s *Server) handleRevoked(w http.ResponseWriter, r *http.Request) {
	keys, updated := s.rev.snapshot()
	sig := ed25519.Sign(s.ca.priv, RevocationPayload(updated, keys))
	w.Header().Set("Content-Type", "application/json")
	w.Header().Set("Cache-Control", "no-store")
	json.NewEncoder(w).Encode(map[string]any{"keys": keys, "updated": updated, "sig": hex.EncodeToString(sig)})
}

func (s *Server) handleAdminRevoke(unrevoke bool) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		tok := s.cfg.AdminToken
		if tok == "" {
			http.NotFound(w, r)
			return
		}
		got := strings.TrimPrefix(r.Header.Get("Authorization"), "Bearer ")
		if r.Method != http.MethodPost || subtle.ConstantTimeCompare([]byte(got), []byte(tok)) != 1 {
			http.Error(w, "forbidden", 403)
			return
		}
		var req struct{ Key, Reason string }
		if json.NewDecoder(http.MaxBytesReader(w, r.Body, 4096)).Decode(&req) != nil || !validPubHex(req.Key) {
			http.Error(w, "bad request", 400)
			return
		}
		if len(req.Reason) > 200 {
			req.Reason = req.Reason[:200]
		}
		if err := s.rev.set(req.Key, req.Reason, !unrevoke, s.now()); err != nil {
			http.Error(w, "cannot persist", 500)
			return
		}
		w.WriteHeader(204)
	}
}

// authFail answers a failed Authenticate: revoked keys get 403 (so clients can tell), the rest 401.
func authFail(w http.ResponseWriter, err error) {
	if errors.Is(err, errRevoked) {
		http.Error(w, "this key has been revoked", 403)
		return
	}
	http.Error(w, err.Error(), 401)
}

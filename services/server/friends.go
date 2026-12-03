package server

import (
	"encoding/json"
	"net/http"
	"os"
	"sort"
	"strings"
	"sync"
	"time"
	"unicode/utf8"
)

// Friends and presence. Friendship is mutual and consensual: "add" records a request; the friendship exists only
// once both sides have added each other. Presence (name, status, game, join invite) is visible only to mutual
// friends, expires after presenceTTL without a refresh, and is kept in memory only. Only the relationship graph
// is persisted (Config.FriendsFile). No third party is involved.
const (
	presenceTTL = 90 * time.Second
	maxLinks    = 200
)

type presence struct {
	Name, Status, Game, Invite string
	Seen                       time.Time
}

type friends struct {
	mu    sync.Mutex
	links map[string]map[string]bool // a -> keys a has added
	pres  map[string]presence
	path  string
}

func newFriends(path string) *friends {
	f := &friends{links: map[string]map[string]bool{}, pres: map[string]presence{}, path: path}
	if path != "" {
		if b, err := os.ReadFile(path); err == nil {
			var m map[string][]string
			if json.Unmarshal(b, &m) == nil {
				for a, l := range m {
					f.links[a] = map[string]bool{}
					for _, k := range l {
						f.links[a][k] = true
					}
				}
			}
		}
	}
	return f
}

func (f *friends) saveLocked() {
	if f.path == "" {
		return
	}
	m := map[string][]string{}
	for a, l := range f.links {
		for k := range l {
			m[a] = append(m[a], k)
		}
		sort.Strings(m[a])
	}
	b, _ := json.Marshal(m)
	tmp := f.path + ".tmp"
	if os.WriteFile(tmp, b, 0o600) == nil {
		os.Rename(tmp, f.path)
	}
}

func (f *friends) mutual(a, b string) bool { return f.links[a][b] && f.links[b][a] }

func cleanText(s string, max int) string {
	var b strings.Builder
	n := 0
	for _, r := range s {
		if r < 0x20 || r == 0x7f || r == utf8.RuneError {
			continue
		}
		if n++; n > max {
			break
		}
		b.WriteRune(r)
	}
	return strings.TrimSpace(b.String())
}

func (s *Server) friendAuth(w http.ResponseWriter, r *http.Request, method string) (string, []byte, bool) {
	if r.Method != method {
		http.Error(w, "method", 405)
		return "", nil, false
	}
	pub, body, err := s.Authenticate(r)
	if err != nil {
		authFail(w, err)
		return "", nil, false
	}
	if !s.friendRL.allow(pub, s.now()) {
		http.Error(w, "rate limited", 429)
		return "", nil, false
	}
	return pub, body, true
}

func (s *Server) handlePresence(w http.ResponseWriter, r *http.Request) {
	pub, body, ok := s.friendAuth(w, r, http.MethodPost)
	if !ok {
		return
	}
	var req struct{ Name, Status, Game, Invite string }
	if json.Unmarshal(body, &req) != nil {
		http.Error(w, "bad request", 400)
		return
	}
	p := presence{Name: cleanText(req.Name, 32), Game: cleanText(req.Game, 64), Seen: s.now()}
	switch req.Status {
	case "online", "ingame", "away":
		p.Status = req.Status
	default:
		http.Error(w, "bad status", 400)
		return
	}
	if req.Invite != "" {
		if !strings.HasPrefix(req.Invite, "GL1-") || len(req.Invite) > 1024 || strings.ContainsAny(req.Invite, " \r\n\t\"\\") {
			http.Error(w, "bad invite", 400)
			return
		}
		p.Invite = req.Invite
	}
	s.fr.mu.Lock()
	s.fr.pres[pub] = p
	s.fr.mu.Unlock()
	w.WriteHeader(204)
}

func (s *Server) handleFriendsList(w http.ResponseWriter, r *http.Request) {
	pub, _, ok := s.friendAuth(w, r, http.MethodGet)
	if !ok {
		return
	}
	now := s.now()
	type fr struct {
		Key, Name, Status, Game, Invite string
		Online                          bool
	}
	out := struct {
		Friends  []fr                `json:"friends"`
		Incoming []map[string]string `json:"incoming"`
		Outgoing []string            `json:"outgoing"`
	}{[]fr{}, []map[string]string{}, []string{}}
	s.fr.mu.Lock()
	for k := range s.fr.links[pub] {
		if s.fr.mutual(pub, k) {
			p, has := s.fr.pres[k]
			e := fr{Key: k, Name: p.Name, Status: "offline"}
			if has && now.Sub(p.Seen) < presenceTTL {
				e.Online, e.Status, e.Game, e.Invite = true, p.Status, p.Game, p.Invite
			}
			out.Friends = append(out.Friends, e)
		} else {
			out.Outgoing = append(out.Outgoing, k)
		}
	}
	for a, l := range s.fr.links {
		if l[pub] && !s.fr.links[pub][a] {
			out.Incoming = append(out.Incoming, map[string]string{"key": a, "name": s.fr.pres[a].Name})
		}
	}
	s.fr.mu.Unlock()
	sort.Slice(out.Friends, func(i, j int) bool { return out.Friends[i].Key < out.Friends[j].Key })
	sort.Strings(out.Outgoing)
	sort.Slice(out.Incoming, func(i, j int) bool { return out.Incoming[i]["key"] < out.Incoming[j]["key"] })
	w.Header().Set("Content-Type", "application/json")
	json.NewEncoder(w).Encode(out)
}

func (s *Server) handleFriendAdd(w http.ResponseWriter, r *http.Request) {
	pub, body, ok := s.friendAuth(w, r, http.MethodPost)
	if !ok {
		return
	}
	var req struct{ Key string }
	if json.Unmarshal(body, &req) != nil || !validPubHex(req.Key) || req.Key == pub {
		http.Error(w, "bad key", 400)
		return
	}
	if s.rev.has(req.Key) {
		http.Error(w, "unknown player", 404)
		return
	}
	s.fr.mu.Lock()
	defer s.fr.mu.Unlock()
	if len(s.fr.links[pub]) >= maxLinks {
		http.Error(w, "friend list full", 409)
		return
	}
	if s.fr.links[pub] == nil {
		s.fr.links[pub] = map[string]bool{}
	}
	s.fr.links[pub][req.Key] = true
	s.fr.saveLocked()
	w.WriteHeader(204)
}

func (s *Server) handleFriendRemove(w http.ResponseWriter, r *http.Request) {
	pub, body, ok := s.friendAuth(w, r, http.MethodPost)
	if !ok {
		return
	}
	var req struct{ Key string }
	if json.Unmarshal(body, &req) != nil || !validPubHex(req.Key) {
		http.Error(w, "bad key", 400)
		return
	}
	s.fr.mu.Lock()
	defer s.fr.mu.Unlock()
	// removing (or declining a request) drops both directions, so nobody keeps a one-sided link to you
	delete(s.fr.links[pub], req.Key)
	delete(s.fr.links[req.Key], pub)
	s.fr.saveLocked()
	w.WriteHeader(204)
}

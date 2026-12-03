package server

import (
	"encoding/hex"
	"encoding/json"
	"net/http"
	"strconv"
	"sync"
	"time"
)

// Signaling: an authenticated mailbox per public key. Used to exchange ICE
// candidates, invitations and relay grants. The server never sees game traffic.
type Message struct {
	From    string          `json:"from"`
	Type    string          `json:"type"`
	Payload json.RawMessage `json:"payload,omitempty"`
	At      int64           `json:"at"`
}

const maxQueue = 256

type mailbox struct {
	msgs   []Message
	notify chan struct{}
}

type Signaling struct {
	mu    sync.Mutex
	boxes map[string]*mailbox
	rl    *limiter
}

func newSignaling() *Signaling {
	return &Signaling{boxes: map[string]*mailbox{}, rl: newLimiter(20, 60)}
}

func (s *Signaling) box(pub string) *mailbox {
	b := s.boxes[pub]
	if b == nil {
		b = &mailbox{notify: make(chan struct{}, 1)}
		s.boxes[pub] = b
	}
	return b
}

func (s *Signaling) deliver(to string, m Message) bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	b := s.box(to)
	if len(b.msgs) >= maxQueue {
		return false
	}
	b.msgs = append(b.msgs, m)
	select {
	case b.notify <- struct{}{}:
	default:
	}
	return true
}

func validPub(p string) bool {
	b, err := hex.DecodeString(p)
	return err == nil && len(b) == 32
}

func (srv *Server) handleSend(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "method", 405)
		return
	}
	from, body, err := srv.Authenticate(r)
	if err != nil {
		authFail(w, err)
		return
	}
	if !srv.sig.rl.allow(from, srv.now()) {
		http.Error(w, "rate limited", 429)
		return
	}
	var req struct {
		To      string          `json:"to"`
		Type    string          `json:"type"`
		Payload json.RawMessage `json:"payload"`
	}
	if json.Unmarshal(body, &req) != nil || !validPub(req.To) || req.Type == "" || len(req.Type) > 32 {
		http.Error(w, "bad request", 400)
		return
	}
	if !srv.sig.deliver(req.To, Message{From: from, Type: req.Type, Payload: req.Payload, At: srv.now().UnixMilli()}) {
		http.Error(w, "recipient queue full", 503)
		return
	}
	w.WriteHeader(204)
}

func (srv *Server) handlePoll(w http.ResponseWriter, r *http.Request) {
	pub, _, err := srv.Authenticate(r)
	if err != nil {
		authFail(w, err)
		return
	}
	wait, _ := strconv.Atoi(r.URL.Query().Get("wait"))
	if wait > 25 {
		wait = 25
	}
	deadline := time.After(time.Duration(wait) * time.Second)
	for {
		srv.sig.mu.Lock()
		b := srv.sig.box(pub)
		out := b.msgs
		b.msgs = nil
		notify := b.notify
		srv.sig.mu.Unlock()
		if len(out) > 0 || wait == 0 {
			if out == nil {
				out = []Message{}
			}
			w.Header().Set("Content-Type", "application/json")
			json.NewEncoder(w).Encode(out)
			return
		}
		select {
		case <-notify:
		case <-deadline:
			w.Header().Set("Content-Type", "application/json")
			w.Write([]byte("[]"))
			return
		case <-r.Context().Done():
			return
		}
	}
}

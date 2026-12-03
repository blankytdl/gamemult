package server

import (
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"io"
	"net"
	"net/http"
	"sync"
	"time"
)

// Relay: pairs two endpoints (UDP or TCP, in any combination) that both present
// a valid grant for the same session, then forwards opaque datagrams. Payloads
// are GameNetworkingSockets ciphertext; the relay cannot read them.
//
// Wire format (first byte = type):
//
//	0x01 HELLO : "GLR1" session[16] slot[1] token[16]
//	0x02 DATA  : payload
//	0x03 KEEPALIVE
//	0x04 PAIRED (server -> client, sent when both sides are present)
//
// TCP framing: uint16 big-endian length, then the bytes above.
const (
	relayMagic       = "GLR1"
	tHello           = 0x01
	tData            = 0x02
	tKeepalive       = 0x03
	tPaired          = 0x04
	maxRelayPacket   = 1500
	sessionIdle      = 5 * time.Minute
	relayBytesPerSec = 4 << 20
)

type endpoint interface {
	send(b []byte)
	key() string
	close()
}

type session struct {
	id      [16]byte
	eps     [2]endpoint
	last    time.Time
	rl      *limiter
	created time.Time
}

type Relay struct {
	secret   []byte
	mu       sync.Mutex
	sessions map[[16]byte]*session
	byAddr   map[string]*session // endpoint key -> session
	slotOf   map[string]int
	now      func() time.Time
	hello    *limiter
}

func newRelay(secret []byte, now func() time.Time) *Relay {
	return &Relay{secret: secret, sessions: map[[16]byte]*session{}, byAddr: map[string]*session{},
		slotOf: map[string]int{}, now: now, hello: newLimiter(5, 20)}
}

func (r *Relay) token(id [16]byte, slot byte) []byte {
	m := hmac.New(sha256.New, r.secret)
	m.Write(id[:])
	m.Write([]byte{slot})
	return m.Sum(nil)[:16]
}

type Grant struct {
	Session string `json:"session"`
	Slot    int    `json:"slot"`
	Token   string `json:"token"`
}

func (r *Relay) Allocate() (a, b Grant) {
	var id [16]byte
	rand.Read(id[:])
	r.mu.Lock()
	r.sessions[id] = &session{id: id, last: r.now(), created: r.now(), rl: newLimiter(relayBytesPerSec, relayBytesPerSec)}
	r.mu.Unlock()
	mk := func(s byte) Grant {
		return Grant{Session: hex.EncodeToString(id[:]), Slot: int(s), Token: hex.EncodeToString(r.token(id, s))}
	}
	return mk(0), mk(1)
}

// handle processes one packet from an endpoint.
func (r *Relay) handle(ep endpoint, pkt []byte) {
	if len(pkt) == 0 || len(pkt) > maxRelayPacket {
		return
	}
	switch pkt[0] {
	case tHello:
		if len(pkt) != 1+4+16+1+16 || string(pkt[1:5]) != relayMagic {
			return
		}
		if !r.hello.allow(ep.key(), r.now()) {
			return
		}
		var id [16]byte
		copy(id[:], pkt[5:21])
		slot := pkt[21]
		if slot > 1 || !hmac.Equal(pkt[22:38], r.token(id, slot)) {
			return
		}
		r.mu.Lock()
		s := r.sessions[id]
		if s == nil {
			r.mu.Unlock()
			return
		}
		if old := s.eps[slot]; old != nil && old.key() != ep.key() {
			delete(r.byAddr, old.key()) // peer rebound (NAT rebinding / new route)
		}
		s.eps[slot] = ep
		s.last = r.now()
		r.byAddr[ep.key()] = s
		r.slotOf[ep.key()] = int(slot)
		both := s.eps[0] != nil && s.eps[1] != nil
		e0, e1 := s.eps[0], s.eps[1]
		r.mu.Unlock()
		if both {
			e0.send([]byte{tPaired})
			e1.send([]byte{tPaired})
		}
	case tData, tKeepalive:
		r.mu.Lock()
		s := r.byAddr[ep.key()]
		var peer endpoint
		if s != nil {
			s.last = r.now()
			peer = s.eps[1-r.slotOf[ep.key()]]
		}
		r.mu.Unlock()
		if s == nil || peer == nil || pkt[0] == tKeepalive {
			return
		}
		if !s.rl.allowN(float64(len(pkt)), r.now()) {
			return
		}
		peer.send(pkt)
	}
}

func (r *Relay) release(ep endpoint) {
	r.mu.Lock()
	delete(r.byAddr, ep.key())
	delete(r.slotOf, ep.key())
	r.mu.Unlock()
}

func (r *Relay) gc() {
	r.mu.Lock()
	defer r.mu.Unlock()
	now := r.now()
	for id, s := range r.sessions {
		if now.Sub(s.last) > sessionIdle {
			for _, e := range s.eps {
				if e != nil {
					delete(r.byAddr, e.key())
					delete(r.slotOf, e.key())
				}
			}
			delete(r.sessions, id)
		}
	}
}

func (l *limiter) allowN(n float64, now time.Time) bool {
	l.mu.Lock()
	defer l.mu.Unlock()
	b := l.buckets["_"]
	if b == nil {
		b = &bucket{tokens: l.burst, last: now}
		l.buckets["_"] = b
	}
	b.tokens += now.Sub(b.last).Seconds() * l.rate
	if b.tokens > l.burst {
		b.tokens = l.burst
	}
	b.last = now
	if b.tokens < n {
		return false
	}
	b.tokens -= n
	return true
}

// ---- UDP transport ----
type udpEP struct {
	pc   net.PacketConn
	addr net.Addr
}

func (e *udpEP) send(b []byte) { e.pc.WriteTo(b, e.addr) }
func (e *udpEP) key() string   { return "u:" + e.addr.String() }
func (e *udpEP) close()        {}

func (r *Relay) serveUDP(pc net.PacketConn) {
	buf := make([]byte, 2048)
	for {
		n, addr, err := pc.ReadFrom(buf)
		if err != nil {
			return
		}
		pkt := make([]byte, n)
		copy(pkt, buf[:n])
		r.handle(&udpEP{pc, addr}, pkt)
	}
}

// ---- TCP transport (fallback when UDP is blocked) ----
type tcpEP struct {
	c  net.Conn
	mu sync.Mutex
}

func (e *tcpEP) send(b []byte) {
	e.mu.Lock()
	defer e.mu.Unlock()
	hdr := make([]byte, 2, 2+len(b))
	binary.BigEndian.PutUint16(hdr, uint16(len(b)))
	e.c.SetWriteDeadline(time.Now().Add(5 * time.Second))
	e.c.Write(append(hdr, b...))
}
func (e *tcpEP) key() string { return "t:" + e.c.RemoteAddr().String() }
func (e *tcpEP) close()      { e.c.Close() }

func (r *Relay) serveTCP(l net.Listener) {
	for {
		c, err := l.Accept()
		if err != nil {
			return
		}
		if tc, ok := c.(*net.TCPConn); ok {
			tc.SetNoDelay(true)
		}
		go r.tcpConn(c)
	}
}

func (r *Relay) tcpConn(c net.Conn) {
	ep := &tcpEP{c: c}
	defer func() { r.release(ep); c.Close() }()
	hdr := make([]byte, 2)
	for {
		c.SetReadDeadline(time.Now().Add(sessionIdle))
		if _, err := io.ReadFull(c, hdr); err != nil {
			return
		}
		n := int(binary.BigEndian.Uint16(hdr))
		if n == 0 || n > maxRelayPacket {
			return
		}
		pkt := make([]byte, n)
		if _, err := io.ReadFull(c, pkt); err != nil {
			return
		}
		r.handle(ep, pkt)
	}
}

// ---- HTTP allocation (authenticated) ----
func (srv *Server) handleAllocate(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "method", 405)
		return
	}
	from, body, err := srv.Authenticate(r)
	if err != nil {
		authFail(w, err)
		return
	}
	if !srv.allocRL.allow(from, srv.now()) {
		http.Error(w, "rate limited", 429)
		return
	}
	var req struct {
		Peer string `json:"peer"`
	}
	if json.Unmarshal(body, &req) != nil || !validPub(req.Peer) || req.Peer == from {
		http.Error(w, "bad request", 400)
		return
	}
	a, b := srv.relay.Allocate()
	pl, _ := json.Marshal(map[string]any{"grant": b, "udp": srv.cfg.PublicUDP, "tcp": srv.cfg.PublicTCP, "region": srv.cfg.Region})
	if !srv.sig.deliver(req.Peer, Message{From: from, Type: "relay-grant", Payload: pl, At: srv.now().UnixMilli()}) {
		http.Error(w, "recipient queue full", 503)
		return
	}
	w.Header().Set("Content-Type", "application/json")
	json.NewEncoder(w).Encode(map[string]any{"grant": a, "udp": srv.cfg.PublicUDP, "tcp": srv.cfg.PublicTCP, "region": srv.cfg.Region})
}

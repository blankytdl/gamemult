// Package server is GameLink's signaling + STUN + UDP/TCP relay + certificate authority.
// It can run standalone (cmd/gamelink-server) or embedded in the desktop app for LAN/hosting.
package server

import (
	"crypto/rand"
	"crypto/tls"
	"encoding/hex"
	"encoding/json"
	"log"
	"net"
	"net/http"
	"os"
	"sync/atomic"
	"time"
)

type Config struct {
	HTTPAddr, UDPAddr, TCPAddr, STUNAddr     string
	PublicUDP, PublicTCP, PublicSTUN, Region string
	TURNTLSAddr, PublicTURNTLS               string // TURN-over-TLS tunnel for UDP-blocked networks (needs TURNAddr); "" = disabled
	TURNAddr, PublicTURN, RelayIP            string // TURN listen addr ("" = disabled), advertised host:port, IP for relayed addresses
	Secret, CAKeyFile                        string
	AdminToken, RevokedFile, FriendsFile     string        // admin API (revocation) is disabled when AdminToken is empty; files are optional persistence
	CertLifetime                             time.Duration // 0 = 24h
}

type Server struct {
	cfg      Config
	sig      *Signaling
	relay    *Relay
	replay   *replayCache
	allocRL  *limiter
	certRL   *limiter
	friendRL *limiter
	rev      *revocations
	fr       *friends
	ca       *CA
	turn     *TURN
	// CertsIssued counts GameNetworkingSockets certificates issued (for tests/metrics).
	certsIssued atomic.Int64
	now         func() time.Time
}

func NewServer(cfg Config, secret []byte) *Server {
	ca, err := LoadOrCreateCA(cfg.CAKeyFile)
	if err != nil {
		log.Fatalf("ca: %v", err)
	}
	s := &Server{cfg: cfg, sig: newSignaling(), replay: newReplayCache(), allocRL: newLimiter(0.5, 10), certRL: newLimiter(0.2, 5), friendRL: newLimiter(5, 20), ca: ca, now: time.Now}
	s.rev = newRevocations(cfg.RevokedFile, s.now())
	s.fr = newFriends(cfg.FriendsFile)
	s.relay = newRelay(secret, s.now)
	return s
}

func (s *Server) Handler() http.Handler {
	m := http.NewServeMux()
	m.HandleFunc("/v1/signal/send", s.handleSend)
	m.HandleFunc("/v1/signal/poll", s.handlePoll)
	m.HandleFunc("/v1/relay/allocate", s.handleAllocate)
	m.HandleFunc("/v1/info", s.handleInfo)
	m.HandleFunc("/v1/turn/creds", s.handleTurnCreds)
	m.HandleFunc("/v1/cert/ca", s.handleCertCA)
	m.HandleFunc("/v1/cert/issue", s.handleCertIssue)
	m.HandleFunc("/v1/revoked", s.handleRevoked)
	m.HandleFunc("/v1/admin/revoke", s.handleAdminRevoke(false))
	m.HandleFunc("/v1/admin/unrevoke", s.handleAdminRevoke(true))
	m.HandleFunc("/v1/presence", s.handlePresence)
	m.HandleFunc("/v1/friends", s.handleFriendsList)
	m.HandleFunc("/v1/friends/add", s.handleFriendAdd)
	m.HandleFunc("/v1/friends/remove", s.handleFriendRemove)
	m.HandleFunc("/v1/ping", func(w http.ResponseWriter, r *http.Request) { w.Write([]byte("pong")) })
	return m
}

// Running is a started server. Addresses are the actually bound ones (useful with ":0").
type Running struct {
	S                                                 *Server
	HTTPAddr, STUNAddr                                string
	RelayUDPAddr, RelayTCPAddr, TURNAddr, TURNTLSAddr string
	closers                                           []func()
}

func (r *Running) Close() {
	for _, c := range r.closers {
		c()
	}
}

// Start binds all listeners and serves in the background.
func Start(c Config) (*Running, error) {
	secret := LoadSecret(c.Secret)
	s := NewServer(c, secret)
	r := &Running{S: s}
	fail := func(err error) (*Running, error) { r.Close(); return nil, err }

	sp, err := net.ListenPacket("udp", c.STUNAddr)
	if err != nil {
		return fail(err)
	}
	r.closers = append(r.closers, func() { sp.Close() })
	r.STUNAddr = sp.LocalAddr().String()
	go serveSTUN(sp)

	up, err := net.ListenPacket("udp", c.UDPAddr)
	if err != nil {
		return fail(err)
	}
	r.closers = append(r.closers, func() { up.Close() })
	r.RelayUDPAddr = up.LocalAddr().String()
	go s.relay.serveUDP(up)

	tl, err := net.Listen("tcp", c.TCPAddr)
	if err != nil {
		return fail(err)
	}
	r.closers = append(r.closers, func() { tl.Close() })
	r.RelayTCPAddr = tl.Addr().String()
	go s.relay.serveTCP(tl)

	if c.TURNAddr != "" {
		tc, err := net.ListenPacket("udp", c.TURNAddr)
		if err != nil {
			return fail(err)
		}
		rip := net.ParseIP(c.RelayIP)
		if rip == nil {
			rip = net.ParseIP("127.0.0.1")
			if ua, ok := tc.LocalAddr().(*net.UDPAddr); ok && !ua.IP.IsUnspecified() {
				rip = ua.IP
			}
		}
		s.turn = startTURN(tc, secret, rip, s.now)
		r.closers = append(r.closers, s.turn.Close)
		r.TURNAddr = tc.LocalAddr().String()
		if c.TURNTLSAddr != "" {
			tcrt, err := newTurnCert(s.ca, s.now)
			if err != nil {
				return fail(err)
			}
			raw, err := net.Listen("tcp", c.TURNTLSAddr)
			if err != nil {
				return fail(err)
			}
			tl := tls.NewListener(raw, tcrt.config())
			r.closers = append(r.closers, func() { tl.Close() })
			r.TURNTLSAddr = raw.Addr().String()
			if s.cfg.PublicTURNTLS == "" {
				s.cfg.PublicTURNTLS = r.TURNTLSAddr
			}
			go s.turn.ServeStream(tl)
		}
		if s.cfg.PublicTURN == "" {
			s.cfg.PublicTURN = r.TURNAddr // advertise the bound address by default (set before any request is served)
		}
	}

	hl, err := net.Listen("tcp", c.HTTPAddr)
	if err != nil {
		return fail(err)
	}
	hs := &http.Server{Handler: s.Handler()}
	r.closers = append(r.closers, func() { hs.Close() })
	r.HTTPAddr = hl.Addr().String()
	go hs.Serve(hl)

	stop := make(chan struct{})
	r.closers = append(r.closers, func() { close(stop) })
	go func() {
		t := time.NewTicker(time.Minute)
		defer t.Stop()
		for {
			select {
			case <-stop:
				return
			case <-t.C:
				s.relay.gc()
			}
		}
	}()
	return r, nil
}

// LoadSecret reads (or creates, if path is set) the relay HMAC secret.
func LoadSecret(path string) []byte {
	if path != "" {
		if b, err := os.ReadFile(path); err == nil {
			if d, err := hex.DecodeString(string(b)); err == nil && len(d) >= 32 {
				return d
			}
		}
	}
	d := make([]byte, 32)
	rand.Read(d)
	if path != "" {
		os.WriteFile(path, []byte(hex.EncodeToString(d)), 0o600)
	}
	return d
}

// TURNPackets reports how many client packets the TURN server received over UDP and over the TCP/TLS tunnel.
func (r *Running) TURNPackets() (udp, tcp int64) {
	if r.S == nil || r.S.turn == nil {
		return 0, 0
	}
	return r.S.turn.udpIn.Load(), r.S.turn.tcpIn.Load()
}

// handleInfo lets a client learn this server's own STUN/relay endpoints and the
// CA it should trust, using only this one server (no third-party lookups).
func (s *Server) handleInfo(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Content-Type", "application/json")
	json.NewEncoder(w).Encode(map[string]any{
		"region": s.cfg.Region, "stun": s.cfg.PublicSTUN, "relay_udp": s.cfg.PublicUDP,
		"relay_tcp": s.cfg.PublicTCP, "turn": s.cfg.PublicTURN, "turn_tls": s.cfg.PublicTURNTLS, "ca_pub": hex.EncodeToString(s.ca.pub), "proto": 1,
	})
}

// CertsIssued returns how many certificates this server has issued.
func (s *Server) CertsIssued() int64 { return s.certsIssued.Load() }

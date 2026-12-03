// Package lan provides serverless discovery on the local network: a host
// periodically announces a signed session (carrying its invite code); other
// GameLink clients on the same Wi-Fi/Ethernet see it without any server, DNS or
// internet. The invite inside tells joiners to use the host's own embedded
// server address, so joining also needs no outside infrastructure.
//
// Packets are Ed25519-signed by the announcer's player key and carry a
// timestamp: forged, tampered, stale, replayed and oversized packets are dropped.
package lan

import (
	"crypto/ed25519"
	"encoding/binary"
	"errors"
	"net"
	"sort"
	"sync"
	"time"
)

const (
	DefaultPort   = 47731
	MulticastAddr = "239.255.77.77"
	magic         = "GLAN"
	maxPayload    = 700
	maxSkew       = 30 * time.Second
	headerLen     = 4 + 1 + 32 + 8 + 2
)

type Session struct {
	Host     ed25519.PublicKey
	Payload  []byte // e.g. JSON {game,name,invite}; opaque to this package
	LastSeen time.Time
	From     net.Addr
	ts       int64
}

func encode(priv ed25519.PrivateKey, payload []byte, now time.Time) ([]byte, error) {
	if len(payload) == 0 || len(payload) > maxPayload {
		return nil, errors.New("payload size")
	}
	b := make([]byte, 0, headerLen+len(payload)+ed25519.SignatureSize)
	b = append(b, magic...)
	b = append(b, 1)
	b = append(b, priv.Public().(ed25519.PublicKey)...)
	b = binary.BigEndian.AppendUint64(b, uint64(now.UnixMilli()))
	b = binary.BigEndian.AppendUint16(b, uint16(len(payload)))
	b = append(b, payload...)
	return append(b, ed25519.Sign(priv, b)...), nil
}

func decode(pkt []byte, now time.Time) (pub ed25519.PublicKey, payload []byte, ts int64, err error) {
	if len(pkt) < headerLen+1+ed25519.SignatureSize || len(pkt) > headerLen+maxPayload+ed25519.SignatureSize || string(pkt[:4]) != magic || pkt[4] != 1 {
		return nil, nil, 0, errors.New("not a GameLink LAN packet")
	}
	n := int(binary.BigEndian.Uint16(pkt[45:47]))
	if n == 0 || n > maxPayload || len(pkt) != headerLen+n+ed25519.SignatureSize {
		return nil, nil, 0, errors.New("bad length")
	}
	body, sig := pkt[:headerLen+n], pkt[headerLen+n:]
	pub = ed25519.PublicKey(pkt[5:37])
	if !ed25519.Verify(pub, body, sig) {
		return nil, nil, 0, errors.New("bad signature")
	}
	ts = int64(binary.BigEndian.Uint64(pkt[37:45]))
	if d := now.Sub(time.UnixMilli(ts)); d > maxSkew || d < -maxSkew {
		return nil, nil, 0, errors.New("stale or future packet")
	}
	return pub, append([]byte(nil), pkt[47:47+n]...), ts, nil
}

// Announce sends the signed payload to every target every interval until stop is closed.
// Default targets for a real LAN: "255.255.255.255:47731" and "239.255.77.77:47731".
func Announce(priv ed25519.PrivateKey, payload func() []byte, targets []string, interval time.Duration, stop <-chan struct{}) error {
	c, err := net.ListenPacket("udp4", ":0")
	if err != nil {
		return err
	}
	go func() {
		defer c.Close()
		t := time.NewTicker(interval)
		defer t.Stop()
		for {
			if pkt, err := encode(priv, payload(), time.Now()); err == nil {
				for _, tg := range targets {
					if a, err := net.ResolveUDPAddr("udp4", tg); err == nil {
						c.WriteTo(pkt, a)
					}
				}
			}
			select {
			case <-stop:
				return
			case <-t.C:
			}
		}
	}()
	return nil
}

type Listener struct {
	conn     net.PacketConn
	mu       sync.Mutex
	sessions map[string]*Session
	ttl      time.Duration
	now      func() time.Time
}

// Listen starts receiving announcements on addr (e.g. ":47731"); multicast group is joined by
// the caller via the OS if desired (broadcast needs no join).
func Listen(addr string, ttl time.Duration) (*Listener, error) {
	c, err := net.ListenPacket("udp4", addr)
	if err != nil {
		return nil, err
	}
	l := &Listener{conn: c, sessions: map[string]*Session{}, ttl: ttl, now: time.Now}
	go l.loop()
	return l, nil
}

func (l *Listener) Addr() net.Addr { return l.conn.LocalAddr() }
func (l *Listener) Close() error   { return l.conn.Close() }

func (l *Listener) loop() {
	buf := make([]byte, 2048)
	for {
		n, from, err := l.conn.ReadFrom(buf)
		if err != nil {
			return
		}
		now := l.now()
		pub, payload, ts, err := decode(buf[:n], now)
		if err != nil {
			continue
		}
		l.mu.Lock()
		k := string(pub)
		if old := l.sessions[k]; old == nil || ts > old.ts { // ts must advance: drops replays
			if len(l.sessions) < 256 || old != nil {
				l.sessions[k] = &Session{Host: pub, Payload: payload, LastSeen: now, From: from, ts: ts}
			}
		}
		l.mu.Unlock()
	}
}

// Sessions returns live sessions, newest first.
func (l *Listener) Sessions() []Session {
	l.mu.Lock()
	defer l.mu.Unlock()
	now := l.now()
	var out []Session
	for k, s := range l.sessions {
		if now.Sub(s.LastSeen) > l.ttl {
			delete(l.sessions, k)
			continue
		}
		out = append(out, *s)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].LastSeen.After(out[j].LastSeen) })
	return out
}

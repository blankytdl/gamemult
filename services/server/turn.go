package server

import (
	"crypto/hmac"
	"crypto/md5"
	"crypto/rand"
	"crypto/sha1"
	"crypto/sha256"
	"encoding/base64"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"hash/crc32"
	"log"
	"net"
	"net/http"
	"os"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"
)

// Minimal TURN (RFC 5766/8656 subset, UDP allocations) so GameNetworkingSockets'
// ICE client can relay when a direct path fails. Auth is the TURN long-term
// credential mechanism with short-lived, server-issued credentials:
//
//	username = "<expiryUnix>:<playerPubHex>", password = HMAC-SHA256(secret, username).
//
// Relayed payloads are GNS ciphertext; the relay cannot read them.
const (
	stunMagic    = 0x2112A442
	turnRealm    = "gamelink"
	turnLifetime = 600
	turnMaxAlloc = 4000
	turnCredTTL  = 6 * time.Hour

	mAllocate, mRefresh, mSend, mData, mCreatePerm, mChannelBind, mBinding = 0x003, 0x004, 0x006, 0x007, 0x008, 0x009, 0x001

	aUsername, aIntegrity, aError, aRealm, aNonce = 0x0006, 0x0008, 0x0009, 0x0014, 0x0015
	aXorPeer, aData, aXorRelayed, aReqTransport   = 0x0012, 0x0013, 0x0016, 0x0019
	aLifetime, aChannel, aXorMapped, aSoftware    = 0x000D, 0x000C, 0x0020, 0x8022
	aFingerprint                                  = 0x8028
)

type stunMsg struct {
	typ   uint16
	txid  [12]byte
	attrs map[uint16][]byte
	raw   []byte
	miOff int // offset of MESSAGE-INTEGRITY attribute (-1 if absent)
}

func parseStun(b []byte) (*stunMsg, error) {
	if len(b) < 20 || b[0]&0xC0 != 0 || binary.BigEndian.Uint32(b[4:8]) != stunMagic {
		return nil, errors.New("not stun")
	}
	n := int(binary.BigEndian.Uint16(b[2:4]))
	if n%4 != 0 || len(b) != 20+n {
		return nil, errors.New("bad length")
	}
	m := &stunMsg{typ: binary.BigEndian.Uint16(b[0:2]), attrs: map[uint16][]byte{}, raw: b, miOff: -1}
	copy(m.txid[:], b[8:20])
	for p := 20; p < len(b); {
		if p+4 > len(b) {
			return nil, errors.New("short attr")
		}
		t, l := binary.BigEndian.Uint16(b[p:]), int(binary.BigEndian.Uint16(b[p+2:]))
		if p+4+l > len(b) {
			return nil, errors.New("attr overflow")
		}
		if t == aIntegrity {
			m.miOff = p
		}
		if _, dup := m.attrs[t]; !dup {
			m.attrs[t] = b[p+4 : p+4+l]
		}
		p += 4 + (l+3)&^3
	}
	return m, nil
}

type stunBuilder struct{ b []byte }

func newStun(typ uint16, txid [12]byte) *stunBuilder {
	b := make([]byte, 20)
	binary.BigEndian.PutUint16(b, typ)
	binary.BigEndian.PutUint32(b[4:], stunMagic)
	copy(b[8:], txid[:])
	return &stunBuilder{b}
}
func (s *stunBuilder) add(t uint16, v []byte) *stunBuilder {
	s.b = binary.BigEndian.AppendUint16(s.b, t)
	s.b = binary.BigEndian.AppendUint16(s.b, uint16(len(v)))
	s.b = append(s.b, v...)
	for len(s.b)%4 != 0 {
		s.b = append(s.b, 0)
	}
	return s
}
func (s *stunBuilder) setLen() { binary.BigEndian.PutUint16(s.b[2:], uint16(len(s.b)-20)) }
func (s *stunBuilder) finish(key []byte) []byte {
	if key != nil {
		binary.BigEndian.PutUint16(s.b[2:], uint16(len(s.b)-20+24))
		mac := hmac.New(sha1.New, key)
		mac.Write(s.b)
		s.add(aIntegrity, mac.Sum(nil))
	}
	binary.BigEndian.PutUint16(s.b[2:], uint16(len(s.b)-20+8))
	crc := crc32.ChecksumIEEE(s.b) ^ 0x5354554e
	s.add(aFingerprint, binary.BigEndian.AppendUint32(nil, crc))
	s.setLen()
	return s.b
}

func xorAddr(a *net.UDPAddr, txid [12]byte) []byte {
	ip := a.IP.To4()
	fam := byte(1)
	if ip == nil {
		ip, fam = a.IP.To16(), 2
	}
	out := []byte{0, fam, 0, 0}
	binary.BigEndian.PutUint16(out[2:], uint16(a.Port)^uint16(stunMagic>>16))
	mask := binary.BigEndian.AppendUint32(nil, stunMagic)
	mask = append(mask, txid[:]...)
	for i := range ip {
		out = append(out, ip[i]^mask[i])
	}
	return out
}

func unXorAddr(v []byte, txid [12]byte) (*net.UDPAddr, error) {
	if len(v) < 8 {
		return nil, errors.New("short addr")
	}
	port := binary.BigEndian.Uint16(v[2:]) ^ uint16(stunMagic>>16)
	mask := binary.BigEndian.AppendUint32(nil, stunMagic)
	mask = append(mask, txid[:]...)
	n := 4
	if v[1] == 2 {
		n = 16
	}
	if len(v) < 4+n {
		return nil, errors.New("short addr")
	}
	ip := make(net.IP, n)
	for i := 0; i < n; i++ {
		ip[i] = v[4+i] ^ mask[i]
	}
	return &net.UDPAddr{IP: ip, Port: int(port)}, nil
}

func errResp(typ uint16, txid [12]byte, code int, reason string) *stunBuilder {
	sb := newStun(typ|0x0110, txid)
	v := []byte{0, 0, byte(code / 100), byte(code % 100)}
	return sb.add(aError, append(v, reason...))
}

// ---- credentials ----
func (t *TURN) password(username string) string {
	m := hmac.New(sha256.New, t.secret)
	m.Write([]byte(username))
	return base64.RawStdEncoding.EncodeToString(m.Sum(nil))[:32]
}

func turnKey(username, realm, pass string) []byte {
	h := md5.Sum([]byte(username + ":" + realm + ":" + pass))
	return h[:]
}

func (t *TURN) nonce(now time.Time) string {
	ts := strconv.FormatInt(now.Unix(), 10)
	m := hmac.New(sha256.New, t.secret)
	m.Write([]byte("nonce" + ts))
	return ts + "." + hex.EncodeToString(m.Sum(nil)[:8])
}

func (t *TURN) nonceOK(n string, now time.Time) bool {
	i := strings.IndexByte(n, '.')
	if i < 0 {
		return false
	}
	ts, err := strconv.ParseInt(n[:i], 10, 64)
	if err != nil || now.Sub(time.Unix(ts, 0)) > 10*time.Minute || time.Unix(ts, 0).Sub(now) > time.Minute {
		return false
	}
	return hmac.Equal([]byte(n), []byte(t.nonce(time.Unix(ts, 0))))
}

type alloc struct {
	client   *net.UDPAddr
	relay    *net.UDPConn
	key      []byte
	expires  time.Time
	perms    map[string]time.Time // peer IP -> expiry
	chByNum  map[uint16]*net.UDPAddr
	chByAddr map[string]uint16
	rl       *limiter
	user     string
}

type TURN struct {
	conn         net.PacketConn
	secret       []byte
	relayIP      net.IP // IP placed in XOR-RELAYED-ADDRESS and used to bind relay sockets
	now          func() time.Time
	mu           sync.Mutex
	allocs       map[string]*alloc
	done         chan struct{}
	userByIP     *limiter
	tcpMu        sync.Mutex
	tcp          map[string]*tcpClient // clients tunnelled over TCP/TLS, keyed like their allocations
	udpIn, tcpIn atomic.Int64          // client packets received per transport (diagnostics and tests)
}

func startTURN(conn net.PacketConn, secret []byte, relayIP net.IP, now func() time.Time) *TURN {
	t := &TURN{conn: conn, secret: secret, relayIP: relayIP, now: now, allocs: map[string]*alloc{}, done: make(chan struct{}), userByIP: newLimiter(20, 40), tcp: map[string]*tcpClient{}}
	go t.serve()
	go func() {
		tk := time.NewTicker(30 * time.Second)
		defer tk.Stop()
		for {
			select {
			case <-t.done:
				return
			case <-tk.C:
				t.gc()
			}
		}
	}()
	return t
}

func (t *TURN) Close() {
	close(t.done)
	t.conn.Close()
	t.mu.Lock()
	for _, a := range t.allocs {
		a.relay.Close()
	}
	t.allocs = map[string]*alloc{}
	t.mu.Unlock()
}

func (t *TURN) gc() {
	t.mu.Lock()
	defer t.mu.Unlock()
	now := t.now()
	for k, a := range t.allocs {
		if now.After(a.expires) {
			a.relay.Close()
			delete(t.allocs, k)
		}
	}
}

func (t *TURN) serve() {
	buf := make([]byte, 65535)
	for {
		n, from, err := t.conn.ReadFrom(buf)
		if err != nil {
			return
		}
		pkt := append([]byte(nil), buf[:n]...)
		ua, ok := from.(*net.UDPAddr)
		if !ok || n < 4 {
			continue
		}
		t.udpIn.Add(1)
		t.dispatch(ua, pkt)
	}
}

// dispatch handles one client datagram, whichever transport it arrived on.
func (t *TURN) dispatch(ua *net.UDPAddr, pkt []byte) {
	if len(pkt) < 4 {
		return
	}
	if pkt[0]&0xC0 == 0x40 { // ChannelData
		t.channelData(ua, pkt)
		return
	}
	if m, err := parseStun(pkt); err == nil {
		t.handle(ua, m)
	}
}

func (t *TURN) send(to *net.UDPAddr, b []byte) {
	if to.Zone == "tcp" { // a client tunnelled over TCP/TLS: the zone marks the transport so its address never collides with a UDP client
		if os.Getenv("GL_SVC_DEBUG") != "" { log.Printf("[turn-tls] send to=%s bytes=%d type=%04x", to, len(b), func() uint16 { if len(b)>=2 { return binary.BigEndian.Uint16(b[:2]) }; return 0 }()) }
		t.tcpMu.Lock()
		c := t.tcp[to.String()]
		t.tcpMu.Unlock()
		if c != nil {
			c.write(b)
		} else if os.Getenv("GL_SVC_DEBUG") != "" {
			log.Printf("[turn-tls] no stream client for to=%s", to)
		}
		return
	}
	t.conn.WriteTo(b, to)
}

func (t *TURN) handle(from *net.UDPAddr, m *stunMsg) {
	switch m.typ {
	case mBinding:
		sb := newStun(0x0101, m.txid).add(aXorMapped, xorAddr(from, m.txid))
		t.send(from, sb.finish(nil))
		return
	case mSend | 0x0010: // Send indication: no auth, must have a permission
		t.sendIndication(from, m)
		return
	case mAllocate, mRefresh, mCreatePerm, mChannelBind:
	default:
		return
	}
	if !t.userByIP.allow(from.IP.String(), t.now()) {
		return
	}
	now := t.now()
	// authenticate
	user, realm, nonce, mi := m.attrs[aUsername], m.attrs[aRealm], m.attrs[aNonce], m.attrs[aIntegrity]
	if mi == nil || user == nil || nonce == nil || m.miOff < 0 {
		sb := errResp(m.typ, m.txid, 401, "Unauthorized").add(aRealm, []byte(turnRealm)).add(aNonce, []byte(t.nonce(now)))
		t.send(from, sb.finish(nil))
		return
	}
	if !t.nonceOK(string(nonce), now) {
		sb := errResp(m.typ, m.txid, 438, "Stale Nonce").add(aRealm, []byte(turnRealm)).add(aNonce, []byte(t.nonce(now)))
		t.send(from, sb.finish(nil))
		return
	}
	u := string(user)
	if i := strings.IndexByte(u, ':'); i < 0 {
		t.send(from, errResp(m.typ, m.txid, 401, "Unauthorized").add(aRealm, []byte(turnRealm)).add(aNonce, []byte(t.nonce(now))).finish(nil))
		return
	} else if exp, err := strconv.ParseInt(u[:i], 10, 64); err != nil || now.After(time.Unix(exp, 0)) {
		t.send(from, errResp(m.typ, m.txid, 401, "Credentials expired").add(aRealm, []byte(turnRealm)).add(aNonce, []byte(t.nonce(now))).finish(nil))
		return
	}
	key := turnKey(u, string(realm), t.password(u))
	// verify MESSAGE-INTEGRITY over the message up to (not including) the MI attr, with length adjusted to include it
	chk := append([]byte(nil), m.raw[:m.miOff]...)
	binary.BigEndian.PutUint16(chk[2:], uint16(m.miOff-20+24))
	mac := hmac.New(sha1.New, key)
	mac.Write(chk)
	if !hmac.Equal(mac.Sum(nil), mi) {
		t.send(from, errResp(m.typ, m.txid, 401, "Unauthorized").add(aRealm, []byte(turnRealm)).add(aNonce, []byte(t.nonce(now))).finish(nil))
		return
	}
	k := from.String()
	switch m.typ {
	case mAllocate:
		t.allocate(from, m, k, key, u, now)
	default:
		t.mu.Lock()
		a := t.allocs[k]
		t.mu.Unlock()
		if a == nil || string(a.key) != string(key) {
			t.send(from, errResp(m.typ, m.txid, 437, "Allocation Mismatch").finish(key))
			return
		}
		t.manage(from, m, a, key, now)
	}
}

func (t *TURN) allocate(from *net.UDPAddr, m *stunMsg, k string, key []byte, user string, now time.Time) {
	t.mu.Lock()
	if _, exists := t.allocs[k]; exists {
		t.mu.Unlock()
		t.send(from, errResp(m.typ, m.txid, 437, "Allocation Mismatch").finish(key))
		return
	}
	if len(t.allocs) >= turnMaxAlloc {
		t.mu.Unlock()
		t.send(from, errResp(m.typ, m.txid, 486, "Allocation Quota Reached").finish(key))
		return
	}
	t.mu.Unlock()
	if rt := m.attrs[aReqTransport]; len(rt) < 1 || rt[0] != 17 {
		t.send(from, errResp(m.typ, m.txid, 442, "Unsupported Transport Protocol").finish(key))
		return
	}
	rc, err := net.ListenUDP("udp", &net.UDPAddr{IP: t.relayIP, Port: 0})
	if err != nil {
		t.send(from, errResp(m.typ, m.txid, 508, "Insufficient Capacity").finish(key))
		return
	}
	a := &alloc{client: from, relay: rc, key: key, expires: now.Add(turnLifetime * time.Second), perms: map[string]time.Time{},
		chByNum: map[uint16]*net.UDPAddr{}, chByAddr: map[string]uint16{}, rl: newLimiter(relayBytesPerSec, relayBytesPerSec), user: user}
	t.mu.Lock()
	t.allocs[k] = a
	t.mu.Unlock()
	go t.relayLoop(a)
	ra := rc.LocalAddr().(*net.UDPAddr)
	sb := newStun(0x0103, m.txid).
		add(aXorRelayed, xorAddr(&net.UDPAddr{IP: t.relayIP, Port: ra.Port}, m.txid)).
		add(aLifetime, binary.BigEndian.AppendUint32(nil, turnLifetime)).
		add(aXorMapped, xorAddr(from, m.txid))
	t.send(from, sb.finish(key))
}

func (t *TURN) manage(from *net.UDPAddr, m *stunMsg, a *alloc, key []byte, now time.Time) {
	ok := func(sb *stunBuilder) { t.send(from, sb.finish(key)) }
	switch m.typ {
	case mRefresh:
		life := uint32(turnLifetime)
		if l := m.attrs[aLifetime]; len(l) == 4 {
			life = binary.BigEndian.Uint32(l)
		}
		if life == 0 {
			t.mu.Lock()
			delete(t.allocs, from.String())
			t.mu.Unlock()
			a.relay.Close()
		} else {
			if life > turnLifetime {
				life = turnLifetime
			}
			a.expires = now.Add(time.Duration(life) * time.Second)
		}
		ok(newStun(0x0104|0x0100, m.txid).add(aLifetime, binary.BigEndian.AppendUint32(nil, life)))
	case mCreatePerm:
		added := false
		t.mu.Lock()
		for _, v := range peersOf(m) {
			if pa, err := unXorAddr(v, m.txid); err == nil {
				a.perms[pa.IP.String()] = now.Add(5 * time.Minute)
				added = true
			}
		}
		t.mu.Unlock()
		if !added {
			t.send(from, errResp(m.typ, m.txid, 400, "Bad Request").finish(key))
			return
		}
		ok(newStun(0x0108|0x0100, m.txid))
	case mChannelBind:
		ch := m.attrs[aChannel]
		pv := m.attrs[aXorPeer]
		if len(ch) < 4 || pv == nil {
			t.send(from, errResp(m.typ, m.txid, 400, "Bad Request").finish(key))
			return
		}
		num := binary.BigEndian.Uint16(ch)
		pa, err := unXorAddr(pv, m.txid)
		if err != nil || num < 0x4000 || num > 0x7FFE {
			t.send(from, errResp(m.typ, m.txid, 400, "Bad Request").finish(key))
			return
		}
		t.mu.Lock()
		a.chByNum[num], a.chByAddr[pa.String()] = pa, num
		a.perms[pa.IP.String()] = now.Add(5 * time.Minute)
		t.mu.Unlock()
		ok(newStun(0x0109|0x0100, m.txid))
	}
}

// peersOf returns every XOR-PEER-ADDRESS attribute (a request may carry several).
func peersOf(m *stunMsg) [][]byte {
	var out [][]byte
	b := m.raw
	for p := 20; p+4 <= len(b); {
		tp, l := binary.BigEndian.Uint16(b[p:]), int(binary.BigEndian.Uint16(b[p+2:]))
		if p+4+l > len(b) {
			break
		}
		if tp == aXorPeer {
			out = append(out, b[p+4:p+4+l])
		}
		p += 4 + (l+3)&^3
	}
	return out
}

func (t *TURN) allocFor(client *net.UDPAddr) *alloc {
	t.mu.Lock()
	defer t.mu.Unlock()
	a := t.allocs[client.String()]
	if a != nil && t.now().After(a.expires) {
		return nil
	}
	return a
}

func (t *TURN) sendIndication(from *net.UDPAddr, m *stunMsg) {
	a := t.allocFor(from)
	pv, data := m.attrs[aXorPeer], m.attrs[aData]
	if a == nil || pv == nil || data == nil {
		return
	}
	pa, err := unXorAddr(pv, m.txid)
	if err != nil {
		return
	}
	t.mu.Lock()
	exp, ok := a.perms[pa.IP.String()]
	t.mu.Unlock()
	if !ok || t.now().After(exp) || !a.rl.allowN(float64(len(data)), t.now()) {
		return
	}
	a.relay.WriteToUDP(data, pa)
}

func (t *TURN) channelData(from *net.UDPAddr, pkt []byte) {
	a := t.allocFor(from)
	if a == nil || len(pkt) < 4 {
		return
	}
	num, l := binary.BigEndian.Uint16(pkt), int(binary.BigEndian.Uint16(pkt[2:]))
	if 4+l > len(pkt) {
		return
	}
	t.mu.Lock()
	pa := a.chByNum[num]
	t.mu.Unlock()
	if pa == nil || !a.rl.allowN(float64(l), t.now()) {
		return
	}
	a.relay.WriteToUDP(pkt[4:4+l], pa)
}

// relayLoop forwards packets arriving at the relayed address to the client.
func (t *TURN) relayLoop(a *alloc) {
	buf := make([]byte, 65535)
	for {
		n, peer, err := a.relay.ReadFromUDP(buf)
		if err != nil {
			return
		}
		t.mu.Lock()
		exp, ok := a.perms[peer.IP.String()]
		ch, bound := a.chByAddr[peer.String()]
		t.mu.Unlock()
		if !ok || t.now().After(exp) || !a.rl.allowN(float64(n), t.now()) {
			continue // no permission: drop (this is what keeps the relay from being an open reflector)
		}
		if bound {
			out := binary.BigEndian.AppendUint16(nil, ch)
			out = binary.BigEndian.AppendUint16(out, uint16(n))
			out = append(out, buf[:n]...)
			for len(out)%4 != 0 {
				out = append(out, 0)
			}
			t.send(a.client, out)
			continue
		}
		var txid [12]byte
		rand.Read(txid[:])
		sb := newStun(0x0017, txid).add(aXorPeer, xorAddr(peer, txid)).add(aData, buf[:n])
		t.send(a.client, sb.finish(nil))
	}
}

// ---- credential issuing (authenticated with the player's identity) ----
func (srv *Server) handleTurnCreds(w http.ResponseWriter, r *http.Request) {
	pub, _, err := srv.Authenticate(r)
	if err != nil {
		authFail(w, err)
		return
	}
	if !srv.certRL.allow("turn:"+pub, srv.now()) {
		http.Error(w, "rate limited", 429)
		return
	}
	if srv.turn == nil {
		http.Error(w, "turn disabled", 503)
		return
	}
	exp := srv.now().Add(turnCredTTL).Unix()
	user := strconv.FormatInt(exp, 10) + ":" + pub
	w.Header().Set("Content-Type", "application/json")
	json.NewEncoder(w).Encode(map[string]any{"server": srv.cfg.PublicTURN, "server_tls": srv.cfg.PublicTURNTLS, "username": user, "password": srv.turn.password(user), "expires": exp})
}

// Package invite encodes everything a friend needs to join: the (possibly
// domestic, self-hosted) server list, the GameLink CA root public key to trust,
// the host's identity and the network ID. Because the invite itself carries the
// server addresses and trust anchor, joining never needs a built-in or foreign
// server, DNS, or any service outside the user's own country.
package invite

import (
	"crypto/sha256"
	"encoding/base32"
	"errors"
	"strings"
	"time"
)

const (
	Prefix     = "GL1-"
	MaxServers = 6
	maxHostLen = 120
	version    = 1
)

type Invite struct {
	Servers []string  // host:port of signaling servers, best-first preference is decided at join time by latency
	CAPub   [32]byte  // Ed25519 public key of the GameLink CA to trust
	Host    [32]byte  // inviter's player public key
	Network [16]byte  // network / session id
	Expires time.Time // zero = no expiry (stored as 0)
}

var enc = base32.StdEncoding.WithPadding(base32.NoPadding)

func (iv Invite) Encode() (string, error) {
	if len(iv.Servers) == 0 || len(iv.Servers) > MaxServers {
		return "", errors.New("invite needs 1-6 servers")
	}
	b := []byte{version, byte(len(iv.Servers))}
	var exp uint32
	if !iv.Expires.IsZero() {
		exp = uint32(iv.Expires.Unix())
	}
	b = append(b, byte(exp>>24), byte(exp>>16), byte(exp>>8), byte(exp))
	b = append(b, iv.CAPub[:]...)
	b = append(b, iv.Host[:]...)
	b = append(b, iv.Network[:]...)
	for _, s := range iv.Servers {
		if s == "" || len(s) > maxHostLen || strings.ContainsAny(s, " \t\r\n/\\") {
			return "", errors.New("invalid server address")
		}
		b = append(b, byte(len(s)))
		b = append(b, s...)
	}
	sum := sha256.Sum256(b)
	b = append(b, sum[:4]...)
	s := enc.EncodeToString(b)
	var parts []string
	for len(s) > 0 {
		n := 6
		if len(s) < n {
			n = len(s)
		}
		parts = append(parts, s[:n])
		s = s[n:]
	}
	return Prefix + strings.Join(parts, "-"), nil
}

// Decode accepts the code, a gamelink://join/<code> link, any case, with or without dashes.
func Decode(code string, now time.Time) (Invite, error) {
	code = strings.TrimSpace(code)
	code = strings.TrimPrefix(code, "gamelink://join/")
	code = strings.ToUpper(code)
	if !strings.HasPrefix(code, strings.ToUpper(Prefix)) {
		return Invite{}, errors.New("not a GameLink invite")
	}
	raw := strings.ReplaceAll(code[len(Prefix):], "-", "")
	b, err := enc.DecodeString(raw)
	if err != nil || len(b) < 2+4+32+32+16+4 {
		return Invite{}, errors.New("invite is damaged")
	}
	body, sum := b[:len(b)-4], b[len(b)-4:]
	h := sha256.Sum256(body)
	if string(h[:4]) != string(sum) {
		return Invite{}, errors.New("invite checksum mismatch (typo?)")
	}
	if body[0] != version {
		return Invite{}, errors.New("unsupported invite version")
	}
	n := int(body[1])
	if n == 0 || n > MaxServers {
		return Invite{}, errors.New("invalid server count")
	}
	var iv Invite
	exp := uint32(body[2])<<24 | uint32(body[3])<<16 | uint32(body[4])<<8 | uint32(body[5])
	if exp != 0 {
		iv.Expires = time.Unix(int64(exp), 0)
		if now.After(iv.Expires) {
			return Invite{}, errors.New("invite expired")
		}
	}
	copy(iv.CAPub[:], body[6:38])
	copy(iv.Host[:], body[38:70])
	copy(iv.Network[:], body[70:86])
	p := body[86:]
	for i := 0; i < n; i++ {
		if len(p) < 1 || int(p[0]) == 0 || len(p) < 1+int(p[0]) {
			return Invite{}, errors.New("invite is damaged")
		}
		iv.Servers = append(iv.Servers, string(p[1:1+int(p[0])]))
		p = p[1+int(p[0]):]
	}
	if len(p) != 0 {
		return Invite{}, errors.New("invite is damaged")
	}
	return iv, nil
}

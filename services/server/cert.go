package server

import (
	"crypto/ed25519"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"net/http"
	"os"
	"time"
)

// GameLink certificate authority for GameNetworkingSockets.
//
// GNS (open-source build, STEAMNETWORKINGSOCKETS_ALLOW_DYNAMIC_SELFSIGNED_CERTS)
// authenticates peers by Ed25519 certificates signed by a trusted CA. This CA is
// GameLink's own: Valve's built-in root key is NOT compiled in, so no Steam
// infrastructure is involved. The server binds each cert's identity to the
// player's authenticated GameLink Ed25519 key ("gen:<pubhex>"); the client
// cannot choose its identity.
//
// Wire formats are protobuf (steamnetworkingsockets_messages_certs.proto):
//   Certificate { key_type=1 varint(1=ED25519), key_data=2 bytes, identity_string=12,
//                 time_created=8 fixed32, time_expiry=9 fixed32 }
//   CertificateSigned { cert=4 bytes, ca_key_id=5 fixed64, ca_signature=6 bytes }
//   CertificateRequest { cert=1 Certificate }

const certLifetime = 24 * time.Hour

// GNS requires certs to list the local AppID. The standalone (non-Steam) library
// always runs as AppID 0, so GameLink certs are bound to 0. Not a Steam AppID.
const GameLinkAppID = 0

type CA struct {
	priv ed25519.PrivateKey
	pub  ed25519.PublicKey
}

func LoadOrCreateCA(path string) (*CA, error) {
	if path != "" {
		if b, err := os.ReadFile(path); err == nil {
			d, err := hex.DecodeString(string(b))
			if err == nil && len(d) == ed25519.SeedSize {
				k := ed25519.NewKeyFromSeed(d)
				return &CA{k, k.Public().(ed25519.PublicKey)}, nil
			}
			return nil, errors.New("invalid CA key file")
		}
	}
	seed := make([]byte, ed25519.SeedSize)
	rand.Read(seed)
	if path != "" {
		if err := os.WriteFile(path, []byte(hex.EncodeToString(seed)), 0o600); err != nil {
			return nil, err
		}
	}
	k := ed25519.NewKeyFromSeed(seed)
	return &CA{k, k.Public().(ed25519.PublicKey)}, nil
}

func keyID(pub []byte) uint64 {
	h := sha256.Sum256(pub)
	return binary.LittleEndian.Uint64(h[:8])
}

func pbVarint(field int, v uint64) []byte {
	b := binary.AppendUvarint(nil, uint64(field<<3))
	return binary.AppendUvarint(b, v)
}
func pbBytes(field int, v []byte) []byte {
	b := binary.AppendUvarint(nil, uint64(field<<3|2))
	b = binary.AppendUvarint(b, uint64(len(v)))
	return append(b, v...)
}
func pbFixed32(field int, v uint32) []byte {
	return binary.LittleEndian.AppendUint32(binary.AppendUvarint(nil, uint64(field<<3|5)), v)
}
func pbFixed64(field int, v uint64) []byte {
	return binary.LittleEndian.AppendUint64(binary.AppendUvarint(nil, uint64(field<<3|1)), v)
}

// pbFields parses a flat protobuf message into field -> first length-delimited/varint value.
func pbFields(b []byte) (map[int][]byte, map[int]uint64, error) {
	bytesF, varF := map[int][]byte{}, map[int]uint64{}
	for len(b) > 0 {
		tag, n := binary.Uvarint(b)
		if n <= 0 {
			return nil, nil, errors.New("bad tag")
		}
		b = b[n:]
		f, wt := int(tag>>3), tag&7
		switch wt {
		case 0:
			v, n := binary.Uvarint(b)
			if n <= 0 {
				return nil, nil, errors.New("bad varint")
			}
			varF[f] = v
			b = b[n:]
		case 2:
			l, n := binary.Uvarint(b)
			if n <= 0 || uint64(len(b)-n) < l {
				return nil, nil, errors.New("bad length")
			}
			if _, ok := bytesF[f]; !ok {
				bytesF[f] = b[n : n+int(l)]
			}
			b = b[n+int(l):]
		case 1:
			if len(b) < 8 {
				return nil, nil, errors.New("short")
			}
			b = b[8:]
		case 5:
			if len(b) < 4 {
				return nil, nil, errors.New("short")
			}
			b = b[4:]
		default:
			return nil, nil, errors.New("unsupported wire type")
		}
	}
	return bytesF, varF, nil
}

func (ca *CA) sign(certBody []byte) []byte {
	sig := ed25519.Sign(ca.priv, certBody)
	out := pbBytes(4, certBody)
	out = append(out, pbFixed64(5, keyID(ca.pub))...)
	return append(out, pbBytes(6, sig)...)
}

// RootCert returns the self-signed root certificate clients add as their only trust anchor.
func (ca *CA) RootCert(now time.Time) []byte {
	body := pbVarint(1, 1)
	body = append(body, pbBytes(2, ca.pub)...)
	body = append(body, pbFixed32(8, uint32(now.Unix()))...)
	body = append(body, pbFixed32(9, uint32(now.Add(10*365*24*time.Hour).Unix()))...)
	return ca.sign(body)
}

// Issue signs a client's certificate request for the authenticated player.
func (ca *CA) Issue(request []byte, playerPubHex string, now time.Time, lifetime time.Duration) ([]byte, error) {
	top, _, err := pbFields(request)
	if err != nil || top[1] == nil {
		return nil, errors.New("bad certificate request")
	}
	fields, vars, err := pbFields(top[1])
	if err != nil || vars[1] != 1 || len(fields[2]) != ed25519.PublicKeySize {
		return nil, errors.New("request must carry an Ed25519 key")
	}
	body := pbVarint(1, 1)
	body = append(body, pbBytes(2, fields[2])...)
	body = append(body, pbBytes(12, []byte("gen:"+playerPubHex))...)
	body = append(body, pbFixed32(8, uint32(now.Add(-time.Minute).Unix()))...)
	body = append(body, pbFixed32(9, uint32(now.Add(lifetime).Unix()))...)
	body = append(body, pbVarint(10, GameLinkAppID)...)
	return ca.sign(body), nil
}

func (srv *Server) handleCertCA(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Content-Type", "application/json")
	json.NewEncoder(w).Encode(map[string]string{"root": base64.StdEncoding.EncodeToString(srv.ca.RootCert(srv.now()))})
}

func (srv *Server) handleCertIssue(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "method", 405)
		return
	}
	pub, body, err := srv.Authenticate(r)
	if err != nil {
		authFail(w, err)
		return
	}
	if !srv.certRL.allow(pub, srv.now()) {
		http.Error(w, "rate limited", 429)
		return
	}
	var req struct {
		Request string `json:"request"`
	}
	raw, derr := base64.StdEncoding.DecodeString("")
	if json.Unmarshal(body, &req) == nil {
		raw, derr = base64.StdEncoding.DecodeString(req.Request)
	}
	if derr != nil || len(raw) == 0 || len(raw) > 1024 {
		http.Error(w, "bad request", 400)
		return
	}
	life := srv.cfg.CertLifetime
	if life <= 0 {
		life = certLifetime
	}
	cert, err := srv.ca.Issue(raw, pub, srv.now(), life)
	if err != nil {
		http.Error(w, err.Error(), 400)
		return
	}
	w.Header().Set("Content-Type", "application/json")
	json.NewEncoder(w).Encode(map[string]any{"cert": base64.StdEncoding.EncodeToString(cert), "expires": srv.now().Add(life).Unix()})
	srv.certsIssued.Add(1)
}

// Package update verifies signed GameLink releases. A release is a manifest (JSON) plus a detached Ed25519
// signature made offline with the release key; clients pin the release public key(s) and accept an update only if
//   - the manifest signature verifies against a pinned key (two keys can be pinned to allow rotation),
//   - the version is strictly newer than the running one (no rollback to an older, vulnerable build),
//   - every downloaded file matches its signed SHA-256 and size.
//
// Nothing here trusts the download server: even a hijacked mirror cannot ship code without the release key.
package update

import (
	"crypto/ed25519"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

const (
	MaxManifest = 64 << 10
	MaxFile     = 300 << 20
)

type File struct {
	Name   string `json:"name"`
	URL    string `json:"url"`
	SHA256 string `json:"sha256"`
	Size   int64  `json:"size"`
}
type Manifest struct {
	Version    string `json:"version"`
	Released   int64  `json:"released"`
	MinVersion string `json:"min_version,omitempty"` // oldest version allowed to update directly
	Notes      string `json:"notes,omitempty"`
	Files      []File `json:"files"`
}

func ParseKeys(lines string) ([]ed25519.PublicKey, error) {
	var out []ed25519.PublicKey
	for _, l := range strings.Split(lines, "\n") {
		l = strings.TrimSpace(l)
		if l == "" || strings.HasPrefix(l, "#") {
			continue
		}
		b, err := hex.DecodeString(l)
		if err != nil || len(b) != ed25519.PublicKeySize {
			return nil, fmt.Errorf("bad release key %q", l)
		}
		out = append(out, ed25519.PublicKey(b))
	}
	return out, nil
}

// Verify checks the signature (hex or raw) over the exact manifest bytes and parses it.
func Verify(manifest, sig []byte, pinned []ed25519.PublicKey) (*Manifest, error) {
	if len(pinned) == 0 {
		return nil, errors.New("updates are disabled: no release key is configured")
	}
	if len(manifest) == 0 || len(manifest) > MaxManifest {
		return nil, errors.New("manifest size")
	}
	raw := sig
	if h, err := hex.DecodeString(strings.TrimSpace(string(sig))); err == nil {
		raw = h
	}
	if len(raw) != ed25519.SignatureSize {
		return nil, errors.New("bad signature encoding")
	}
	ok := false
	for _, k := range pinned {
		if ed25519.Verify(k, manifest, raw) {
			ok = true
		}
	}
	if !ok {
		return nil, errors.New("signature does not match any pinned release key")
	}
	var m Manifest
	dec := json.NewDecoder(strings.NewReader(string(manifest)))
	dec.DisallowUnknownFields()
	if err := dec.Decode(&m); err != nil {
		return nil, fmt.Errorf("manifest: %w", err)
	}
	if _, err := parseVersion(m.Version); err != nil {
		return nil, err
	}
	if len(m.Files) == 0 || len(m.Files) > 16 {
		return nil, errors.New("manifest must list 1-16 files")
	}
	for _, f := range m.Files {
		if f.Name == "" || f.Name != filepath.Base(f.Name) || strings.ContainsAny(f.Name, `/\:`) || strings.HasPrefix(f.Name, ".") {
			return nil, fmt.Errorf("unsafe file name %q", f.Name)
		}
		if b, err := hex.DecodeString(f.SHA256); err != nil || len(b) != sha256.Size {
			return nil, fmt.Errorf("%s: bad sha256", f.Name)
		}
		if f.Size <= 0 || f.Size > MaxFile {
			return nil, fmt.Errorf("%s: bad size", f.Name)
		}
		if !httpsOrLoopback(f.URL) {
			return nil, fmt.Errorf("%s: downloads must use https", f.Name)
		}
	}
	return &m, nil
}

func httpsOrLoopback(raw string) bool {
	u, err := url.Parse(raw)
	if err != nil || u.Host == "" {
		return false
	}
	if u.Scheme == "https" {
		return true
	}
	h, _, _ := net.SplitHostPort(u.Host)
	return u.Scheme == "http" && (h == "127.0.0.1" || h == "::1") // tests only
}

type version struct {
	n   [3]int
	pre string
}

func parseVersion(s string) (version, error) {
	var v version
	core := strings.TrimPrefix(s, "v")
	if i := strings.IndexByte(core, '-'); i >= 0 {
		core, v.pre = core[:i], core[i+1:]
	}
	parts := strings.Split(core, ".")
	if len(parts) != 3 {
		return v, fmt.Errorf("bad version %q", s)
	}
	for i, p := range parts {
		n, err := strconv.Atoi(p)
		if err != nil || n < 0 || n > 1<<20 || p != strconv.Itoa(n) {
			return v, fmt.Errorf("bad version %q", s)
		}
		v.n[i] = n
	}
	return v, nil
}

// Newer reports whether candidate is strictly newer than current (a pre-release is older than its release).
func Newer(current, candidate string) (bool, error) {
	c, err := parseVersion(current)
	if err != nil {
		return false, err
	}
	n, err := parseVersion(candidate)
	if err != nil {
		return false, err
	}
	for i := 0; i < 3; i++ {
		if n.n[i] != c.n[i] {
			return n.n[i] > c.n[i], nil
		}
	}
	switch {
	case c.pre == n.pre:
		return false, nil
	case n.pre == "":
		return true, nil
	case c.pre == "":
		return false, nil
	}
	return n.pre > c.pre, nil
}

// CanUpdateFrom enforces min_version: very old builds must reinstall manually.
func (m *Manifest) CanUpdateFrom(current string) (bool, error) {
	if m.MinVersion == "" {
		return true, nil
	}
	newer, err := Newer(current, m.MinVersion)
	return !newer, err
}

type Client struct {
	HTTP   *http.Client
	Pinned []ed25519.PublicKey
}

func (c *Client) get(rawURL string, limit int64) ([]byte, error) {
	if !httpsOrLoopback(rawURL) {
		return nil, errors.New("https required")
	}
	hc := c.HTTP
	if hc == nil {
		hc = &http.Client{Timeout: 30 * time.Second}
	}
	resp, err := hc.Get(rawURL)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return nil, fmt.Errorf("HTTP %d", resp.StatusCode)
	}
	b, err := io.ReadAll(io.LimitReader(resp.Body, limit+1))
	if err != nil {
		return nil, err
	}
	if int64(len(b)) > limit {
		return nil, errors.New("response too large")
	}
	return b, nil
}

// Check downloads manifestURL and manifestURL+".sig", verifies them, and returns the manifest only if it is newer than current.
func (c *Client) Check(manifestURL, current string) (*Manifest, error) {
	mb, err := c.get(manifestURL, MaxManifest)
	if err != nil {
		return nil, fmt.Errorf("manifest: %w", err)
	}
	sb, err := c.get(manifestURL+".sig", 1024)
	if err != nil {
		return nil, fmt.Errorf("signature: %w", err)
	}
	m, err := Verify(mb, sb, c.Pinned)
	if err != nil {
		return nil, err
	}
	newer, err := Newer(current, m.Version)
	if err != nil {
		return nil, err
	}
	if !newer {
		return nil, nil
	}
	if ok, err := m.CanUpdateFrom(current); err != nil || !ok {
		return nil, fmt.Errorf("this version is too old to update directly; reinstall %s manually", m.Version)
	}
	return m, nil
}

// Download fetches one listed file into dir, verifying size and SHA-256 before it appears under its final name.
func (c *Client) Download(f File, dir string) (string, error) {
	if !httpsOrLoopback(f.URL) {
		return "", errors.New("https required")
	}
	hc := c.HTTP
	if hc == nil {
		hc = &http.Client{Timeout: 30 * time.Minute}
	}
	resp, err := hc.Get(f.URL)
	if err != nil {
		return "", err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return "", fmt.Errorf("HTTP %d", resp.StatusCode)
	}
	tmp, err := os.CreateTemp(dir, ".dl-*")
	if err != nil {
		return "", err
	}
	defer os.Remove(tmp.Name())
	h := sha256.New()
	n, err := io.Copy(io.MultiWriter(tmp, h), io.LimitReader(resp.Body, f.Size+1))
	tmp.Close()
	if err != nil {
		return "", err
	}
	if n != f.Size {
		return "", fmt.Errorf("%s: size %d, expected %d", f.Name, n, f.Size)
	}
	if !strings.EqualFold(hex.EncodeToString(h.Sum(nil)), f.SHA256) {
		return "", fmt.Errorf("%s: SHA-256 does not match the signed manifest", f.Name)
	}
	final := filepath.Join(dir, f.Name)
	if err := os.Rename(tmp.Name(), final); err != nil {
		return "", err
	}
	return final, nil
}

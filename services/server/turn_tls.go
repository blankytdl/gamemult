package server

import (
	"crypto/ed25519"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"math/big"
	"sync"
	"time"
)

// The tunnel's TLS certificate is signed by the GameLink CA key, and clients accept it only if it verifies against
// the CA public key they already pin (from the invite). So the tunnel is protected by the same trust root as
// everything else: no certificate authorities, no host names, no extra setup. Leaf keys are fresh and rotate weekly.
type turnCert struct {
	mu    sync.Mutex
	ca    *CA
	caDER *x509.Certificate
	leaf  *tls.Certificate
	until time.Time
	now   func() time.Time
}

func newTurnCert(ca *CA, now func() time.Time) (*turnCert, error) {
	tmpl := &x509.Certificate{SerialNumber: big.NewInt(1), Subject: pkix.Name{CommonName: "GameLink CA"}, NotBefore: now().Add(-time.Hour), NotAfter: now().AddDate(10, 0, 0), IsCA: true, BasicConstraintsValid: true, KeyUsage: x509.KeyUsageCertSign}
	der, err := x509.CreateCertificate(rand.Reader, tmpl, tmpl, ca.priv.Public(), ca.priv)
	if err != nil {
		return nil, err
	}
	c, err := x509.ParseCertificate(der)
	if err != nil {
		return nil, err
	}
	return &turnCert{ca: ca, caDER: c, now: now}, nil
}

func (c *turnCert) get(*tls.ClientHelloInfo) (*tls.Certificate, error) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.leaf != nil && c.now().Before(c.until.Add(-7*24*time.Hour)) {
		return c.leaf, nil
	}
	pub, priv, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		return nil, err
	}
	nb, na := c.now().Add(-time.Hour), c.now().AddDate(0, 0, 30)
	tmpl := &x509.Certificate{SerialNumber: big.NewInt(c.now().UnixNano()), Subject: pkix.Name{CommonName: "gamelink-relay"}, DNSNames: []string{"gamelink-relay"}, NotBefore: nb, NotAfter: na, KeyUsage: x509.KeyUsageDigitalSignature, ExtKeyUsage: []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth}}
	der, err := x509.CreateCertificate(rand.Reader, tmpl, c.caDER, pub, c.ca.priv)
	if err != nil {
		return nil, err
	}
	c.leaf, c.until = &tls.Certificate{Certificate: [][]byte{der}, PrivateKey: priv}, na
	return c.leaf, nil
}

func (c *turnCert) config() *tls.Config {
	return &tls.Config{MinVersion: tls.VersionTLS12, GetCertificate: c.get}
}

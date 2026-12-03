// gamelink-server: signaling + STUN + UDP/TCP relay + CA in one static binary.
// Self-hostable; carries no game traffic unless a direct path fails.
package main

import (
	"flag"
	"log"
	"os"
	"os/signal"

	server "github.com/gamelink/gamelink/services/server"
)

func main() {
	var c server.Config
	flag.StringVar(&c.HTTPAddr, "http", ":8443", "signaling HTTP listen address (put behind TLS in production)")
	flag.StringVar(&c.UDPAddr, "relay-udp", ":3479", "UDP relay listen address")
	flag.StringVar(&c.TCPAddr, "relay-tcp", ":3479", "TCP relay listen address")
	flag.StringVar(&c.STUNAddr, "stun", ":3478", "STUN UDP listen address")
	flag.StringVar(&c.PublicUDP, "public-udp", "", "host:port clients use for UDP relay")
	flag.StringVar(&c.PublicTCP, "public-tcp", "", "host:port clients use for TCP relay")
	flag.StringVar(&c.PublicSTUN, "public-stun", "", "host:port clients use for STUN (this server's own; no third-party STUN is ever suggested)")
	flag.StringVar(&c.TURNAddr, "turn", "", "TURN/UDP listen address, e.g. :3480 (empty disables TURN relay)")
	flag.StringVar(&c.PublicTURN, "public-turn", "", "host:port clients use for TURN")
	flag.StringVar(&c.RelayIP, "relay-ip", "", "this server's public IP, placed in relayed addresses")
	flag.StringVar(&c.Region, "region", "local", "region label")
	flag.StringVar(&c.Secret, "secret-file", "", "file holding relay HMAC secret (hex); generated if missing")
	flag.StringVar(&c.CAKeyFile, "ca-key-file", "", "file holding the GameLink CA Ed25519 seed (hex); generated if missing. Keep private.")
	flag.StringVar(&c.AdminToken, "admin-token", os.Getenv("GAMELINK_ADMIN_TOKEN"), "enables the revocation admin API (POST /v1/admin/revoke|unrevoke with Authorization: Bearer <token>); empty = disabled")
	flag.StringVar(&c.RevokedFile, "revoked-file", "", "file persisting revoked player keys")
	flag.StringVar(&c.FriendsFile, "friends-file", "", "file persisting the friend graph (presence is memory-only)")
	flag.StringVar(&c.TURNTLSAddr, "turn-tls", "", "TURN-over-TLS tunnel listen address for UDP-blocked networks (needs -turn), e.g. :443")
	flag.StringVar(&c.PublicTURNTLS, "public-turn-tls", "", "advertised host:port of the TLS tunnel (default: the bound address)")
	flag.Parse()
	r, err := server.Start(c)
	if err != nil {
		log.Fatal(err)
	}
	log.Printf("gamelink-server http=%s stun=%s relay=%s/%s", r.HTTPAddr, r.STUNAddr, r.RelayUDPAddr, r.RelayTCPAddr)
	sig := make(chan os.Signal, 1)
	signal.Notify(sig, os.Interrupt)
	<-sig
	r.Close()
}

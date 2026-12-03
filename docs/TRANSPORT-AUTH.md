# Transport & authentication (verified on Linux x64)

No Steam is involved in GameLink's own networking. GameNetworkingSockets (GNS, BSD-3) is built **standalone**
with `-DSTEAMNETWORKINGSOCKETS_ALLOW_DYNAMIC_SELFSIGNED_CERTS`, which removes Valve's hardcoded root CA key.
The only trust anchor is the GameLink CA (the server's `/v1/cert/ca`; self-hosters run their own).

## What was verified (automated, real GNS library, loopback ICE, `go test` with `GL_AUTH_HELPER`)
- Two GNS P2P peers connect over ICE using GameLink signaling (`/v1/signal/*`) and certificates from `/v1/cert/issue`; ~0.7 s on loopback; reliable message round-trips.
- Each peer's authenticated identity is `gen:<player Ed25519 public key hex>`, chosen by the server from the signed request, not by the client. Tests assert both sides see the other's key.
- A cert from a different (untrusted) CA is rejected by the peer (library log: "Bad cert: CA key ... is not known to us").
- A peer without a cert is rejected ("Unsigned certs are not allowed").

## Findings you must know
1. **Upstream open-source GNS does not enforce certificate trust on P2P connections.** `AllowRemoteUnsignedCert()` returns Allow unconditionally, so untrusted or unsigned peers connect and can claim any identity. Verified: the untrusted-CA test connected before patching. `third_party/patches/0001-require-trusted-certs.patch` makes both Allow functions Disallow. This patch is mandatory for every GameLink build; it is a modification of BSD-3 code and must be noted in the license directory.
2. Certs must list the app ID; standalone GNS runs as AppID 0, so GameLink certs are bound to 0 (not a Steam AppID).
3. Identity: GNS generic strings max 31 chars, so identity uses 32-byte generic bytes (`gen:`).
4. IP-address listen sockets require `IP_AllowWithoutAuth` in standalone builds; GameLink uses P2P (custom signaling) only. Set `IP_AllowWithoutAuth` and `IPLocalHost_AllowWithoutAuth` to 0 explicitly (loopback is exempt by default).
5. Certs are issued for 24 h; clients must refresh. There is no revocation yet.

## Relay (TURN) — verified
`services/server/turn.go` is a minimal TURN relay (UDP allocations, long-term-credential auth with short-lived credentials from `/v1/turn/creds`, permissions, channel bind, send/data indications, ChannelData). Unit tests cover allocate, permission gating (data without a permission is dropped), channels, wrong/forged/expired credentials and TCP-transport refusal. **The real GameNetworkingSockets client connected through it in relay-only mode** (both sides report the connection as relayed, >=2 allocations on our relay, reliable round trip). Run with `-turn :3480 -public-turn host:3480 -relay-ip <public ip>`. Note: GNS ignores loopback relay addresses, so tests use the machine's LAN address.
Limits: TURN over UDP only (no TCP/TLS TURN yet, so networks that block UDP entirely still fail for GNS), no per-user quota beyond a global allocation cap and per-allocation byte rate, relay IP must be set explicitly behind NAT.

## Client transport wrapper (`transport/`, C++) — verified on Linux
`gl::Transport` does identity (Ed25519, file or ephemeral), **pinned-CA verification** (the CA key from the invite must match the server's, and its root certificate must contain that key, otherwise `Start()` refuses), certificate + TURN-credential provisioning, automatic refresh at a configurable fraction of their lifetime, HTTP signaling (non-blocking for GNS), connections, reliable/unreliable messages (`NoNagle`, unreliable never retransmitted), and live stats (ping, quality, route relayed/direct, pending bytes). End-to-end tests (`services/server/client_test.go`, real server + real GNS + `gl_peer` CLI): direct connect with pinned CA, relay-only through our TURN, impostor-CA refusal, dead-server error in <8 s, and connecting **after the original certificates expired** only works with refresh (a control run with refresh disabled fails). Bug found and fixed by these tests: GNS can deliver a peer's first message before the Connected callback is processed; the wrapper now holds such messages and delivers them in order.
Limits: `quality` is -1 until GNS has measured it; ping on loopback is ~0 ms so no real latency numbers exist yet; one Transport per process; the client sends no keepalive-based route re-evaluation yet (switching relay→direct relies on GNS ICE).

## Not done / not verified
- Windows build of this stack; real NAT traversal (STUN/TURN lists are empty in the test, host candidates only); the old GLR1 relay is not usable by GNS (kept for non-GNS clients); latency-based route selection; persistence of the CA key in deployment and revocation; 

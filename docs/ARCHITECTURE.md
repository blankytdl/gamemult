# GameLink — Phase 1: Research, License Audit & Architecture

Status: Phase 1 only. Nothing below has been built or tested on Windows yet.
Source studied: GameNetworkingSockets (GNS), OrbitLan, MiniLAN, **awl (Anywherelan, an extra upload not in the spec)**, and gbe_fork (fetched from GitHub; not in the uploads).

## 1. What each upload actually is

| Project | Language | License | What it really gives us |
|---|---|---|---|
| GameNetworkingSockets | C++ | BSD-3-Clause | Reliable/unreliable messaging, encryption, congestion control, stats, **built-in ICE client** (`ENABLE_ICE`, or WebRTC ICE). P2P needs *our own signaling* (`README_P2P.md`). Steam Datagram Relay is not usable, so relay = our own. |
| OrbitLan | Go engine + C++/Win32 UI/service + TS Cloudflare Worker | MIT (bundles GPL-2.0 TAP-Windows6 driver, MS-PL devcon) | Pion ICE per peer, **Layer-2 TAP** adapter, MAC-learning switch, broadcast/multicast replication, LocalSystem service + named pipe + per-run control token, kill-on-close job, installer/uninstaller logic, coordinator + TURN credentials. |
| MiniLAN | Node.js (+ Kotlin Android) | MIT (bundles Wintun) | **Layer-3 Wintun** adapter (100.77/16), STUN, UDP punch, UDP relay + **TCP relay**, X25519 + ChaCha20-Poly1305 handshake (`PROTOCOL.md`), `shared/games.json` game profiles. |
| awl | Go | **MPL-2.0** | libp2p-based mesh (hole punching, relay, DHT), Wintun TUN, tray app, firewall/netstate handling. Not requested in the spec. |
| gbe_fork | C++ | LGPL-3.0 | Steam API emulation (`steam_api(64).dll`), lobbies/friends/invites on LAN, own networking_sockets_lib, experimental overlay. **Discovery is LAN broadcast based**, which is why it pairs naturally with a virtual LAN. |

## 2. Conflicts and decisions

1. **Three overlapping stacks, one data plane.** OrbitLan (Pion ICE, L2), MiniLAN (custom punch, L3) and GNS (own ICE) each solve the same problem. Decision: GNS is the only gameplay transport and the only ICE implementation in GameLink. OrbitLan and MiniLAN contribute design and code only for the pieces GNS lacks (adapter, switch, service, relay protocol, profiles).
2. **L2 vs L3 adapter.** Broadcast/multicast for old games is simplest with a TAP/L2 switch (OrbitLan); Wintun (MiniLAN, awl) is faster, signed and maintained but L3-only. Decision: **Wintun, L3, with a controlled broadcast/multicast forwarder** (subnet-directed broadcast + 224.0.0.0/4 + SSDP/mDNS handling per game profile). Reasons: no GPL-2.0 driver in the installer, lower overhead, and the spec explicitly says not to fake Ethernet. Revisit TAP only if a game proves to need raw L2.
3. **Language mix.** Spec wants no Node/Go/.NET runtime for users. Decision: Core, Transport, Virtual LAN, Service, Overlay in **C++17** (GNS native); signaling/relay server in **Go** (single static binary, adapts OrbitLan coordinator + MiniLAN relay logic); desktop UI in C++ (Win32/Direct2D or Qt, to be decided in Phase 5 against RAM budget). MiniLAN's Node code and OrbitLan's Go engine are ported/reimplemented, not shipped.
4. **Key derivation.** OrbitLan derives traffic keys from the 6-char room code and notes it is not zero-knowledge. GameLink uses persistent Ed25519 identities with GNS's authenticated, encrypted connections; invite codes only authorize joining.
5. **No double encryption.** GNS already encrypts; the Virtual LAN tunnels IP packets inside GNS connections and adds no second layer.
6. **awl** is MPL-2.0 (file-level copyleft). Use as a design reference only; do not copy files unless we accept publishing those modified files under MPL-2.0.

## 3. License audit (summary, not legal advice)

| Component | Obligation |
|---|---|
| GNS (BSD-3) | Keep copyright + license text in source and binary docs. Check its bundled externals (abseil, curve25519-donna, ed25519-donna, webrtc, protobuf, OpenSSL/libsodium) individually. |
| OrbitLan, MiniLAN (MIT) | Keep notices. |
| Wintun | Redistribution under WireGuard LLC prebuilt-binaries terms; review before bundling. |
| TAP-Windows6 (GPL-2.0) | **Not bundled** under decision 2. |
| gbe_fork (LGPL-3.0) | Ship as a separate, replaceable DLL; GameLink code never links it statically; publish source for any modified GBE; ship LGPL/GPL texts and a replace-the-DLL guide. Its third-party libs have their own licenses (`CREDITS.md`). |
| awl (MPL-2.0) | Reference only. |
| Steam SDK headers | Do not redistribute Valve SDK material without rights; GBE's `sdk/` contents need per-file review. |

Open legal questions for jurisdiction-specific review: reverse engineering/DLL replacement per game, EULA terms of individual games, driver signing/redistribution.

## 4. Module boundaries

```
GameLink Desktop (UI) ──named pipe/JSON──► GameLink Service (LocalSystem)
                                              ├─ Core: identity, sessions, route manager
                                              ├─ Transport: GNS (ICE, reliable/unreliable, stats)
                                              ├─ Virtual LAN: Wintun, router, bcast/mcast forwarder, firewall
                                              └─ Compat manager: profiles, GBE install/backup/restore
GameLink Overlay (per game, D3D11 first, separate-window fallback) ──pipe──► Service
GameLink Services (Go): signaling + STUN + relay (UDP, TCP fallback), self-hostable
```

Interfaces to be documented as versioned protobuf/JSON: Desktop↔Service (adapted from OrbitLan's pipe + token pattern), Core↔Transport (connection, send(reliable|unreliable, priority), stats callbacks), Core↔Signaling (rendezvous, ICE candidate exchange, relay credentials), Compat profile schema (extends MiniLAN `games.json` with Steamworks interfaces, discovery protocol, bitness, limits).

## 5. Build-environment reality check

- This sandbox is Linux with a restricted network. It **cannot produce or test Windows binaries, installers, drivers, overlays or NAT behavior**, and has no second machine. The spec's mandatory tests (two PCs, NAT, anti-cheat, overlay in real games) cannot be run here.
- What can be done here: write and unit-test portable code (protocol, routing, forwarder logic, signaling/relay server, profile schema), cross-compile checks where toolchains install, and set up GitHub Actions (`windows-latest`) so real Windows builds happen on your repo, plus a test checklist you run on real PCs.
- AVX: build GNS/libsodium/OpenSSL with generic x86-64 (`/arch:AVX` max, never AVX2) and assert in CI.

## 6. Proposed order of work

1. Repo skeleton, CMake + vcpkg, GitHub Actions, license directory generator.
2. Go signaling/STUN/relay server (testable here, including UDP/TCP relay and a two-process loopback NAT-less test).
3. Transport wrapper over GNS with ICE + our signaling; loopback and relay tests.
4. Virtual LAN (Wintun + forwarder); forwarder logic unit-tested here, adapter tested on Windows via CI artifact.
5. Compat manager + GBE integration; then UI; then overlay (D3D11).
6. Installer (NSIS/WiX), portable ZIP, checksums.

## 7. Verified vs unverified

Verified: file inventory, licenses, protocol docs, architecture notes above (from reading source/docs).
Not verified: any runtime behavior, any build, any compatibility claim.

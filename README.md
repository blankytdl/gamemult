# GameLink

Independent open-source multiplayer networking and interoperability project (see docs/ARCHITECTURE.md).

> GameLink is an independent open-source multiplayer networking and interoperability project. It is not affiliated with, endorsed by, or sponsored by Valve, Steam, Epic Games, or the developers of the referenced projects. All third-party software remains subject to its respective license. GameLink is intended for authorized interoperability, private networking, and multiplayer use with games users are entitled to use.

## Status
| Component | State |
|---|---|
| services/server (library + cmd/gamelink-server): signaling, STUN, certificate authority, GLR1 relay, TURN relay | Implemented; automated tests pass on Linux, including real GameNetworkingSockets over TURN. Not tested across real NATs or on Windows. |
| GameNetworkingSockets auth/P2P (patched, GameLink CA, no Steam) | Verified on Linux loopback with real library; see docs/TRANSPORT-AUTH.md. Not tested on Windows or across NATs. |
| transport/ (C++ client: identity, pinned CA, cert+TURN refresh, signaling, messages, stats) | Implemented; end-to-end tests pass on Linux (direct, relay-only, impostor CA, refresh across expiry). Not built for Windows yet. |
| core/ (Engine: Host/Join via invite codes, server probing, CA pinning) + C++ invite codec | Implemented; end-to-end tested on Linux (see docs/ENGINE.md). Not built for Windows. |
| pkg/invite, pkg/route (invite codes with server list + CA key; fastest-reachable-server selection) | Implemented; unit-tested on loopback. See docs/RESTRICTED-NETWORKS.md. |
| pkg/lan (signed serverless LAN discovery) | Implemented; tested on loopback unicast only (not real broadcast/multicast). |
| compat/ (automatic Goldberg install: backup, swap, steam_settings, exact restore, crash recovery, anti-cheat refusal) | Implemented; 97 checks pass on fake game folders and the real GBE DLLs (Linux). Not tested on real games/Windows; AVX1 compatibility of stock GBE unverified. See docs/STEAMWORKS-COMPAT.md. |
| Icon (assets/icon.svg, icon-1024.png, icon.ico 16-256 px) | Done; regenerate with assets/make_icon.py. |
| vlan/ (routing core, session mesh, profiles, firewall rules, Wintun adapter) | Core, firewall args and 3-node session mesh (fake adapter, real transport) tested on Linux; Windows adapter compiles (mingw) but never run. See docs/VIRTUAL-LAN.md. |
| Windows CI build (MSVC, CMakeLists.txt, `windows` job) | Written; Linux CMake build and tests verified, mingw syntax check passes; the job itself has not run on GitHub yet. |
| service/ (Windows service, control pipe, Wintun wiring; docs/SERVICE.md) | Logic tested end-to-end on Linux with fake adapters and real GNS (games, Goldberg swap, firewall, password/approval/kick, revocation, friends, LAN discovery, TLS tunnel). The Windows shell (SCM, pipe, DPAPI, impersonation, Wintun) is written and mingw-syntax-checked but never run on Windows. |
| Revocation, friends/presence, invite passwords + approval | Implemented; Go and real-GNS end-to-end tests pass. See docs/FEATURES.md. |
| TCP/TLS relay for UDP-blocked networks | Implemented (server `-turn-tls`, client auto-detect); tested on Linux with real GNS relay-only through the tunnel. Not tested on a real blocking network. |
| Serverless LAN discovery (C++, interoperable with pkg/lan) | Implemented; cross-language vectors + loopback UDP tests. Not tested on real broadcast/multicast. |
| gui/ - native Windows window (`gamelink.exe`), signed-update client, overlay | The window, its WinHTTP updater and 61 UI scenario checks run on Windows builds under Wine (real exe against a fake service and against the real service in console mode). Overlay written, never run. Updates stay disabled until a release key is pinned (docs/RELEASE.md). |
| Windows executables (MinGW cross-build), installer (NSIS), portable zip, AVX1 check | Built for real: `gamelink.exe`, `gamelink-svc.exe`, `gl_ctl.exe`, `gamelink-overlay.exe`, `GameLink-<ver>-Setup.exe` and a portable zip (scripts/build-windows-mingw.sh, package-windows.sh). Our binaries pass the strict AVX1 check. Needs `wintun.dll` added (scripts/fetch-wintun.sh; the download host is not reachable from the build sandbox). Never run on a real Windows machine. |
| Remaining | Real-hardware and real-network tests (docs/TESTING.md). |

## Server
    cd services/server && go test ./... && go build -o gamelink-server ./cmd/gamelink-server
    ./gamelink-server -turn :3480 -public-turn relay.example.com:3480 -relay-ip 203.0.113.5 -public-udp relay.example.com:3479 -public-tcp relay.example.com:3479
Put the HTTP signaling port behind TLS (e.g. a reverse proxy). The relay forwards only encrypted peer datagrams and is used only when direct ICE fails.

Licenses of reused projects: licenses/third-party/.


## WIP12 status (partial — see docs/WIP12-HANDOFF.md)
Implemented and tested on Linux/Wine only: real multi-party voice in the chat room tree, screen sharing (VP8, streamer-owned size with a hard maximum, pause, full-screen view), group-room pictures, cache limit + Clear cache, a Chat tab in the native window, and two independent overlays (Gaming / Voice) with their own shortcuts. **Not yet done:** Goldberg compatibility tools, transfer queue and bandwidth caps, endpoint manager / network troubleshooting, the full Settings centre, optional audio processing, and any real-Windows verification. Extra build requirements: Qt 6.5+ with Multimedia, libopus and libvpx.

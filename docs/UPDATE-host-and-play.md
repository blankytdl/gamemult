# GameLink update: Host (built-in server) + Play  (work in progress)

## Verdict on the uploaded sources (from reading code, not benchmarks)
1. MiniLAN: best design for same-country gaming (Wintun L3, plain encrypted UDP, direct punch, host-run server). Weak: Node.js per-packet overhead.
2. OrbitLan: UDP via ICE but old TAP driver, per-frame alloc, Cloudflare coordinator (foreign dependency).
3. awl: libp2p reliable ordered streams -> head-of-line blocking; worst for games.
GameLink (your app) already follows the MiniLAN design in C++ -> keep building on it.

## DONE (verified natively on Linux)
- [x] service/src/games.cpp: recursive scored exe finder `FindExes` / `GuessExe` (tests: games_test 22/22)
- [x] vlan/src/firewall.cpp: `BuildAddServerRule` (internet-open rule, only for gamelink-server.exe) (firewall_test 38/38)

- [x] service/include/gl/netaddr.h      IPv4 parse/classify (private, CGNAT, public)
- [x] service/src/upnp.cpp + upnp.h     SSDP discovery, external IP, AddPortMapping/Delete, lease renewal, 725/718 handling
- [x] service/src/embedded_server.cpp + .h   BuildAdvert (public+LAN addresses, warnings), BuildServerArgv, EmbeddedServer::Start/Stop
- [x] service/tests/hosting_test.cpp (263 checks, also clean under ASAN+UBSAN, 3 runs): netaddr, Upnp vs fake router on loopback (ok, permanent-lease 725, stale 718, one/all ports refused, hostile LOCATION, foreign controlURL/URLBase, bad external IP, silent/no router), BuildAdvert (UPnP, CGNAT, double NAT, none, DDNS, bad host, LAN filtering), BuildServerArgv, EmbeddedServer (ready, restart, dies at start, old server answering, never ready, spawn failures)
- [x] hosting_test added to CMakeLists.txt (cmake itself is not installed in the sandbox, so the CMake lines are unchecked; the g++ line below is what was run)
- NOT covered: lease renewal timing (renew period is >= 30 s), real routers

- [x] B. service wiring (Linux-tested): `BuiltinHost` (service/src/builtin_host.cpp: UPnP -> BuildAdvert -> firewall rule -> EmbeddedServer, full cleanup), `EngineOptions::advertiseServers` + `Engine::SetAdvertiseServers`, ServiceCore `host` without servers (warnings/builtin in host+status, teardown, `serverRule` in the state file + recovery), ServiceOptions::builtinHost
- [x] builtin_host_test (46 checks) and service_host_test (33 checks, ASAN+UBSAN clean; real ServiceCore+Engine+Session with a stub Transport, so no GameNetworkingSockets needed; stub header in service/tests/stub) added to CMakeLists.txt
- [x] svc_windows.cpp: SpawnServer (CreateProcessAsUser with the pipe client's token, hidden, job KILL_ON_JOB_CLOSE), LocalIPv4s (GetAdaptersAddresses, gateway adapters first, skips GameLink's own adapter), builtinHost wired in RunService. Only SYNTAX-checked with MinGW (never run on Windows)
- NOT verified: real GameNetworkingSockets Transport path (gl_svc_peer / Go e2e not run here), the Windows spawner, UPnP renewal

## TO DO
### C. GUI (DONE; the native-window scenarios were built with MinGW and RUN under Wine+Xvfb: 91 checks, 0 failed; a deliberate break of the quick-close guard was caught by 2 of them)
- [x] DoHost no longer needs a server; Settings "Public address (optional)"; `warnings` in the banner and the session box
- [x] Decision: no extra buttons. One "Start the game for me, and end the session when it closes" box (default on); the two buttons read Host / Host and play and Join / Join and play
- [x] "Will start: <exe>" + Change… (GetOpenFileName), per-game override in gui.json (`exes`)
- [x] The game is started by the window (as the player), working dir = program folder, tracked in a job object; `leave` when it closes (kept if it closed within 15 s)
- [x] gui/tests: fake_service (built-in host answer with a CGNAT warning), ui_scenarios.inc (host on this PC, public address validation, launch row, missing program, quick-close guard, leave on close), test-windows-wine.sh config (autoPlay off for the old scenarios)

### D. Packaging
- [x] scripts/build-server-windows.sh (`GOOS=windows CGO_ENABLED=0 go build ./cmd/gamelink-server` -> build/gamelink-server.exe) - NOT run: there is no Go in the sandbox. The C++ side was checked against the server's real flag names (-http -stun -turn -relay-udp -relay-tcp -region -public-stun -public-turn -relay-ip -public-udp -public-tcp all exist in main.go)
- [x] package-windows.sh (requires build/gamelink-server.exe, copied after the strip) and installer/gamelink.nsi (installs/removes it, deletes the "GameLink Server" firewall rule on uninstall) - NOT run (no makensis)
- [x] docs: SERVICE.md, UI.md
- [ ] docs: FEATURES.md, TESTING.md (add builtin_host_test, service_host_test with its stub Transport, and how the GUI scenarios were run under Wine)

### E. Real-hardware tests (nothing here has run on Windows)
- [ ] 2 PCs, same country, different ISPs: Host -> invite -> join -> ping
- [ ] UPnP on a real router; CGNAT behaviour/warning; Windows Firewall prompt/rule
- [ ] Goldberg swap + launch + restore on exit with a real Steamworks game; AVX1 check on i5-3470
- [ ] wintun.dll bundled (scripts/fetch-wintun.sh)

## Known limits / decisions
- Fixed ports: TCP 47620, UDP 47621, UDP 47622, UDP+TCP 47623.
- CGNAT / double NAT hosts cannot be reached from the internet (warned, LAN/VPN only).
- TURN advertises one address (public if known, else first LAN); STUN advertises a list.
- No third-party STUN/echo services are contacted.

## How to run the native tests here
g++ -std=c++17 -Iservice/include -Itransport/include service/tests/hosting_test.cpp service/src/upnp.cpp service/src/embedded_server.cpp transport/src/http.cpp transport/src/identity.cpp -lcrypto -lpthread && ./a.out   # needs libssl-dev
INC="-Icore/include -Iservice/include -Itransport/include -Ivlan/include -Icompat/include -Ivlan/third_party -I/usr/include/node"
g++ -std=c++17 $INC service/tests/games_test.cpp service/src/games.cpp compat/src/compat.cpp compat/src/gbe_interfaces.cpp vlan/src/vlan.cpp transport/src/json.cpp transport/src/identity.cpp -lcrypto && ./a.out
g++ -std=c++17 -Ivlan/include vlan/tests/firewall_test.cpp vlan/src/firewall.cpp && ./a.out

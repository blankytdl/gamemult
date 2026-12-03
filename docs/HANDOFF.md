> **WIP12 (partial) status and the full remaining to-do list: see `docs/WIP12-HANDOFF.md`.** The text below describes WIP11 and is partly out of date.

# GameLink — handoff summary (state after phase 15: native window + real executables)

Read this first in a new chat, together with README.md and docs/*.md. Everything below is verified on **Linux only**
(loopback, one machine). Nothing has been built or run on Windows, across real NATs, or with a real game.

## What the user wants (from the spec + later messages)
Windows app that lets friends play LAN / compatible Steamworks games together: direct P2P first, relay fallback, virtual LAN
(broadcast/multicast for old games), Goldberg (GBE) Steamworks compatibility, overlay, friends, installer, GitHub Actions builds.
Later requirements: **no Steam involvement in GameLink's own networking; keep Goldberg; lowest ping + most stability; must
work where only domestic internet is reachable (no foreign servers/STUN/CDNs); an icon; the Goldberg DLL swap must be
automatic with no extra user input.** Must run on AVX1-only CPUs (i5-3470, no AVX2). Open question to the user: what
"steam_api64.rne" is (only steam_api(64).dll, steam_settings and backups are handled).

## Phase 12 (this session): GitHub Windows build prepared
- New top-level `CMakeLists.txt` builds all C++ tests/peers (`invite_test`, `vlan_test`, `firewall_test`, `compat_test`, `gl_peer`, `gl_vlan_peer`, `gl_auth_helper`; Windows also `gl_wintun`). MSVC: `/arch:AVX` (never AVX2), static CRT. `-DGL_WITH_GNS=OFF` skips GNS-dependent targets.
- Verified on Linux: CMake build, ctest 4/4, and the full Go server suite using the CMake-built peers. Verified with mingw (syntax only, `-mavx`): every client .cpp compiles for Windows (only -Wmisleading-indentation warnings).
- `.github/workflows/build.yml`: new `windows` job (MSVC + vcpkg x64-windows-static openssl/protobuf; GNS pinned to d534c19a…5463 and vjson 2533ddd0…, patch checked then applied; installs GNS, builds GameLink, runs ctest, uploads exes). Linux `transport-test` now uses the same GNS pin (patch verified to apply on it).
- **The Windows job has never run.** Expect first-run fixes (MSVC-specific compile errors, vcpkg/protobuf static linking, `fetch-gbe.sh` under Git Bash). Not checked on MSVC: any GCC-isms in sources. vcpkg versions are the runner's, not pinned.
- Next: push, run the workflow, fix what breaks, then the Windows service + control pipe (WintunAdapter into Engine/Session), then two-PC test of an old LAN game.

## Phase 13: Windows service (see docs/SERVICE.md)
- `service/`: portable `ServiceCore` (Host/Join/Leave/status/events over JSON commands, deferred Wintun open on the VIP event, `LazyAdapter`), Windows shell `svc_windows.cpp` (SCM, control pipe `\\.\pipe\GameLinkControl`, `--install/--uninstall/--console`, ProgramData identity + log), `gl_ctl` pipe client.
- Verified on Linux: `service_e2e_test.go` (2 real service cores via the real server, fake adapters: validation, host .1, joiner address + adapter-after-VIP, packets both ways, events, leave → host again, adapter failure reported not fatal); whole Go suite passes with `-race`. Windows shell: mingw syntax check only (`-municode`); never linked or run.
- CI: `windows` job now builds `gamelink-svc.exe` and `gl_ctl.exe` and runs a console-mode smoke test (ping/status/bad command over the pipe, no adapter). Linux script/CI also build `gl_svc_peer` and run the service e2e.
- Next: get the Windows job green; Wintun download + SHA-256 pin; real adapter test on a Windows PC (`gamelink-svc --console` as admin, then `gl_ctl`); firewall rules from the service; installer; UI.

## Layout (all in the zip)
- `services/server` (Go, package `server` + `cmd/gamelink-server`): signed-request auth (Ed25519 + nonce, replay cache), signaling mailboxes,
  STUN, GLR1 UDP/TCP relay, **TURN relay (UDP)**, **certificate authority for GameNetworkingSockets**, `/v1/info`, embeddable `Start(Config)`.
- `pkg` (Go module): `invite` (GL1-… codes), `route` (fastest reachable server), `lan` (signed serverless LAN discovery; C++ port in transport/src/lan.cpp), `update` (signed releases).
- `service` (C++): ServiceCore (+ games.cpp detection), Windows shell `svc_windows.cpp`, `gl_ctl`; `overlay/` (Windows overlay); `gui/` (native window, see Phase 15); `installer/` (NSIS); `scripts/` (fetch-gbe, fetch-wintun, package-windows, check-cpu-features).
- `transport` (C++): `gl::Transport` (identity, pinned CA, cert+TURN provisioning/refresh, signaling, messages, stats), identity, http, json, `invite` codec.
- `vlan` (C++): `Router` (L3 packet policy), `Allocator`, profiles, `Session` (host-assigned addresses, full mesh, heartbeat/goodbye), `firewall` (argument builders), `wintun_adapter` (Windows only).
- `compat` (C++): Goldberg installer/restorer (`Install/Restore/Recover/GetState`), LGPL interface scanner. `scripts/fetch-gbe.sh` pins GBE `release-2026_09_27` (SHA-256 300186c3…1c85).
- `core` (C++): `gl::Engine` — `Host(servers)` → invite, `Join(invite)`.
- `third_party/patches/0001-require-trusted-certs.patch` (**mandatory** GNS patch), `profiles/games.json` (MiniLAN), `assets/` (icon), `licenses/third-party/`, `.github/workflows/build.yml` (never run).

## How to rebuild and test (Linux)
`scripts/build-transport-linux.sh <path to GameNetworkingSockets checkout>` builds patched GNS (ICE on, OpenSSL,
`-DSTEAMNETWORKINGSOCKETS_ALLOW_DYNAMIC_SELFSIGNED_CERTS`; clones vjson if missing), builds `gl_auth_helper`, `gl_peer`, `gl_vlan_peer`, runs the C++ invite test
and the whole Go server suite (needs env `GL_AUTH_HELPER`, `GL_PEER`, `GL_VLAN_PEER`; ~90 s with `-race`). Other suites: `pkg`: `go test ./...`;
`vlan_test`, `firewall_test`, `compat_test` (+`GBE_DIR=compat/gbe` after `fetch-gbe.sh`), `invite_test` are plain g++ programs (see workflow for commands).
Last results: server Go suite OK (-race), pkg OK, invite 58, vlan 51 (ASan/UBSan, fuzz), firewall 28, compat 93 (97 with real GBE DLLs).
Tools in the sandbox (may need reinstalling): go, cmake, ninja, libssl-dev, libprotobuf-dev, protobuf-compiler, p7zip-full, g++-mingw-w64-x86-64.

## Hard-won findings (do not rediscover)
1. Upstream open-source GNS accepts ANY cert on P2P connections (even unsigned/untrusted CA) → identities spoofable. Patched to Disallow; verified before/after.
2. Standalone GNS: certs must list app_ids [0]; identity is `gen:<32-byte Ed25519 pubkey>` (string identities max 31 chars); IP listen sockets need IP_AllowWithoutAuth so only P2P is used; set IP_AllowWithoutAuth and IPLocalHost_AllowWithoutAuth to 0 explicitly.
3. GNS's ICE ignores loopback relay addresses → TURN tests use the machine's non-loopback IPv4.
4. Ed25519 is deterministic → identical requests in one millisecond collided as "replays"; fixed with a signed per-request nonce.
5. GNS can deliver a peer's first message before the Connected callback → transport holds and delivers in order.
6. GNS gives no timely notice when a peer process dies (~12 s own timeout, nothing via signaling) → Session heartbeat 1 s / dead after 3 s + graceful goodbye ('Q').
7. Stock GBE `steam_api64.dll` contains AVX2-class (177), FMA (114), BMI (49) instructions; may be runtime-dispatched. **Unverified on AVX1-only CPUs**; test on such a machine or build from source with AVX as the maximum.
8. Goldberg is replaced only by DLL swap (`steam_api(64).dll`); anti-cheat games are refused; existing emulator/steam_settings are never overwritten; all changes journaled and reversible; crash-recovery tested at 7 points.

## Phase 14: everything that can be built without real hardware (see docs/FEATURES.md, docs/UI.md, docs/RELEASE.md, docs/TESTING.md)
Built and verified on Linux (real GameNetworkingSockets where networking is involved):
- **Server**: signed revocation list + admin API, friends/presence (mutual, in-memory presence, persisted graph), TURN-over-TLS tunnel listener (`-turn-tls`), CA-signed tunnel certificate.
- **Client C++**: revocation fetched/verified/enforced (peers dropped immediately), host password + approval + kick/ban, live peer stats, UDP-over-TLS tunnel (auto-detects blocked UDP, relay-only), serverless LAN discovery (wire-identical to Go, shared vectors), identity key protector hook (DPAPI on Windows).
- **Service core**: game detection (Steam libraries + added folders, categories, profile matching), automatic Goldberg swap + firewall rule per session (undone on leave, crash recovery via state file, file changes run as the calling user), friends/presence commands, connection-quality probe, approve/deny/kick, lan_list.
- **UI**: first built as a localhost web UI (Go bridge + HTML, 14 jsdom tests), then REPLACED by the native window in phase 15 at the user's request. Signed-update library `pkg/update` and release CLI `gl-release` (Go) remain.
- **Windows (written, mingw-syntax-checked only, never run)**: DPAPI, pipe restricted to the installing user, impersonation, Steam registry discovery, injection-free overlay, NSIS installer (compiles with makensis), portable zip/checksums scripts, pinned Wintun fetch, AVX1 strict check, CI jobs (`ui`, `cmake-linux`, `windows`, optional `windows-x86`).
Test commands: Linux full: build GNS (see `cmake-linux` job), `cmake -S . -B build -DCMAKE_PREFIX_PATH=<gns-install>`, `ctest`, then `cd services/server && GL_PEER=.. GL_VLAN_PEER=.. GL_AUTH_HELPER=.. GL_SVC_PEER=.. go test -race ./...` (~4 min). Native window: `scripts/build-windows-mingw.sh` then `scripts/test-windows-wine.sh` (needs wine64 + xvfb).

## Phase 15: native window, real executables (see docs/UI.md)
The web UI (Go bridge + HTML) was REMOVED at the user's request ("non web ui"); `gui/` is a native Win32 window (`gamelink.exe`) with its own WinHTTP signed-update client. `pkg/update` (Go) remains for the release tool `gl-release`; the C++ verifier (`transport/src/update.cpp`) and Go agree on shared vectors.
- **Real Windows executables are built here with MinGW-w64** (`scripts/build-mingw-deps.sh` = static OpenSSL 3.0.15 + protobuf 3.21.12 + pinned patched GNS under /opt/mingw-deps; `scripts/build-windows-mingw.sh`; toolchain `cmake/mingw-w64-x86_64.cmake`, static, `-mavx`, winpthread whole-archive). Outputs: `gamelink.exe`, `gamelink-svc.exe`, `gl_ctl.exe`, `gamelink-overlay.exe`, test exes; `scripts/package-windows.sh <ver> <build-dir>` makes `GameLink-<ver>-portable.zip`, `GameLink-<ver>-Setup.exe` (NSIS), `SHA256SUMS.txt`. Wintun and Goldberg are optional at package time (NSIS `File /nonfatal`); `wintun.dll` could not be downloaded in the build sandbox (host unreachable), so the delivered package lacks it — the service then reports "wintun.dll not found next to GameLink".
- **Testing under Wine** (`scripts/test-windows-wine.sh`, needs a CLEAN environment: the sandbox's variables make Wine abort with "free(): invalid pointer"; always start Wine via `env -i ...`; `wineserver -k` must use the same WINEPREFIX or stale fake services survive and cause flaky results; never `pkill -f` a pattern contained in your own command line). Passing under Wine: all Windows builds of the C++ unit tests (invite 58, identity 14, vlan 51, firewall 28, update 46, games 16, compat 93, lan 27), the 61 native-window scenarios, the real `gamelink-svc.exe --console` (ping/status/identity incl. DPAPI path/games) with the real window. **Not possible under Wine:** two GNS peers connecting through the service/session layer (Wine's `GetAdaptersAddresses` does not support the variant GNS calls: "GetAdaptersAddresses failed - Request not supported", visible with `GL_GNS_DEBUG=msg`); plain GNS P2P (`TestGNSAuthenticatedP2P`) does pass with the Windows `gl_peer.exe`.
- Bugs found only by running the Windows builds: identity migration failed because the file was still open (Windows cannot replace an open file); pipe clients must retry briefly between service pipe instances; a stale "idle" status could erase the host's invite in the window; session controls were visible before the first status; std::thread needs `-Wl,--whole-archive -lwinpthread` when linking statically with MinGW.
- Stock Goldberg (release-2026_09_27, SHA-256 pinned in fetch-gbe.sh): `steam_api64.dll` has 177 AVX2 / 114 FMA / 38 BMI instructions (x86 DLL: 177/19/33) in stripped code, so it cannot be told statically whether they are runtime-dispatched CRT paths. **Must be tested on the i5-3470**; fallback: build Goldberg from source with AVX as the ceiling. Our own binaries pass `check-cpu-features.sh --strict` (OpenSSL's AVX2/512 asm is cpuid-dispatched and listed separately; tzcnt/lzcnt are not counted because they run as bsf/bsr on old CPUs).

## Not done (the user asked for the real-hardware tests to come LAST)
1. Run everything on a real Windows machine (docs/TESTING.md): service + Wintun adapter, installer, window, overlay, DPAPI, impersonation, firewall, two-PC games.
2. Add `wintun.dll` (scripts/fetch-wintun.sh; verify the hash in third_party/wintun.sha256) and rebuild the package.
3. The MSVC `windows` CI job and the optional x86 job have never run (the MinGW build is the verified path).
4. Release key (`gl-release keygen`) pinned in `gui/pinned_keys.txt`; Authenticode signing is not set up.
5. Known limits: overlay cannot draw over exclusive fullscreen (no injection by design); the TLS tunnel needs a server started with `-turn-tls`; `status` reports only the current route per peer.

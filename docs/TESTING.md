# Tests still to do (real hardware / real networks) — deliberately left for last

Automated coverage on Linux is listed in docs/HANDOFF.md. These need real Windows machines and networks:

**Windows build and service**
0. Already verified without Windows (so only re-check on real hardware): the Windows C++ tests, the native window scenarios and the real service in console mode run under Wine; the MinGW-built exes pass the strict AVX1 scan.
1. Optional second build path: `windows` CI job green (MSVC, vcpkg static OpenSSL/protobuf, GNS pinned+patched).
2. `gamelink-svc --console` as admin + `gl_ctl`: Wintun adapter appears at 10.77.0.x, address/MTU correct, `Get-NetAdapter`; Windows Firewall rule created/removed per game; service start/stop/restart, auto-start at boot, stop restores a swapped game; `sc stop` during a session.
3. DPAPI identity: `%ProgramData%\GameLink\identity.key` is `GLP1:`; survives reboot; legacy plaintext migrates.
4. Pipe access: installing user works; another standard user is refused; `--allow-all-users`.
5. Installer: install, upgrade over a running service, uninstall (service removed, game restored, rules removed, data kept/deleted by choice); portable zip + `install-service.cmd`.
6. `gamelink.exe` on real Windows 10/11: looks right at 100%/150% DPI and dark/light, folder picker, clipboard, tab keyboard navigation; overlay over a borderless-windowed game (and confirm it does not show over exclusive fullscreen).

**Games**
7. Two PCs on the internet: an old LAN/IP game (e.g. a Generals-class title): host IP shown in-game, joining works, broadcast discovery inside the virtual LAN (profile ports).
8. A Steamworks game with Goldberg: automatic swap, lobby/invite flow, restore on leave and after killing the service; verify anti-cheat games are refused.
9. **Stock Goldberg DLL on an AVX1-only CPU (Intel i5-3470)**: the DLL contains AVX2/FMA/BMI code; if it crashes there, build Goldberg from source with AVX as maximum and re-pin.
10. 32-bit games (swap `steam_api.dll` with the bundled x86 Goldberg DLL).

**Networks**
11. Direct connection through typical home NATs (both full-cone and symmetric), direct↔relay behaviour, and quality numbers vs. the Connection test page.
12. UDP-blocked network (firewall dropping UDP): `tcpRelay: auto` switches to the TLS tunnel, game traffic flows, ping is acceptable; confirm the tunnel traffic is accepted by the target network's filtering (real TLS to the server's tunnel port; port 443 recommended).
13. Serverless LAN discovery on a real LAN (broadcast and multicast, Windows firewall rule for UDP 47731), including Wi-Fi isolation behaviour.
14. A GameLink server reachable from the restricted network (domestic host), behind TLS for the signaling port; multiple servers in the invite; failover.
15. Friends across two accounts on different networks; presence timing; join-a-friend flow.
16. Revocation: revoke a live player, confirm removal within the poll interval; revoked key cannot rejoin.
17. Signed updates end to end (needs the release key): update, tampered manifest refused, rollback refused.


## WIP12 (partial) — what to run and what each result means

**Linux (development snapshot, sanitizers on):** `scripts/run-linux-tests-wip12.sh`. Output of the run that matches this archive: `docs/WIP12-TEST-SNAPSHOT.txt`.

**Wine + MinGW (supplemental only, never a substitute for Windows):** `scripts/wip12-wine-checks.sh`
- native-window scenarios: 143 checks, 0 failed (includes the Chat tab with a stand-in chat process, a control-ID uniqueness guard, crash/retry/missing-exe/standalone fallback, resize/minimize);
- GDI capture: 22 passed, 0 failed; **the window-pixel check is skipped under Wine and must be run on Windows**.

**Real Windows / two real PCs — NOT RUN (checklist for whoever has the hardware)**
1. Build: `scripts\build-chat-windows.cmd <Qt 6.5+ kit> <OpenSSL> <Opus> <libvpx>` (the libvpx argument is required since WIP12b; the script stages a vpx DLL if there is one, a static libvpx needs none), then `scripts/package-windows.sh`; install, launch, upgrade, uninstall (identity/chat data must survive).
2. Chat tab: embedded sizing, keyboard focus, DPI 100/125/150 %, minimize/restore, kill the chat process (tab must show Retry), standalone fallback, one chat instance only.
3. Voice, two PCs on the virtual LAN: join/leave, mic switching and unplug during a call, deafen/mute, three-party, reconnect (pull the cable 5 s), firewall rule scope and that UDP/TCP listeners disappear at call/session end.
4. Screen share: monitor and window capture, cursor on/off, pause/resume (viewers must see the neutral placeholder, never the last frame), 4K source with a 1080p cap, full-screen view, source disappears, viewer joins mid-stream.
5. Overlays on a windowed/borderless game: both toggle independently with their own shortcuts, click-through everywhere except controls, focus never stolen, multi-monitor and DPI restore, exclusive-fullscreen limitation observed, conflict with another program's hotkey reported.
6. AVX1: `scripts/check-cpu-features.sh --strict` on every produced exe/DLL (including opus and libvpx) on an i5-3470-class machine.

### WIP12b: settings schema
`settings_test` (60 checks, Linux, ASan+UBSan clean, Qt-free): version migration, clamping/validation, per-section reset and reset all, preferences export/import (strict, all-or-nothing, no paths/device ids), atomic save and `.bak` recovery of a torn file. The Windows `std::filesystem::rename` replace-existing behaviour used by `SaveSettingsFile` is **not** verified on Windows (MinGW/MSVC).

### WIP12c: transfer queue
`transfer_queue_test` (60 checks, Linux, ASan+UBSan clean, injected clock, Qt-free): token bucket, queue states (pause/resume/cancel/retry/priority/FIFO/maxActive), retry backoff 1/2/4 s then Failed, per-transfer and global caps, realtime (voice/share) bytes charged ahead of bulk, persistence round trip and rejection of corrupt saved queues, size bound. `TransferQueue` is NOT thread-safe (the caller must serialise access); no concurrency test exists. It is not connected to `node_files`/`transfer.cpp` or any UI, so no real file moved through it.

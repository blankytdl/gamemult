# GameLink Windows service

`gamelink-svc.exe` runs as LocalSystem (creating the Wintun adapter and setting its address needs it) and is the only
privileged part of GameLink. The UI (later) is an ordinary user process that talks to it over a local named pipe.

## Layout
- `service/include/gl/service_core.h`, `service/src/service_core.cpp` — **portable** `ServiceCore`: Host/Join/Leave, status, event ring,
  game profiles, deferred adapter opening. No OS calls; tested on Linux with a fake adapter.
- `service/src/svc_windows.cpp` — Windows only: Service Control Manager glue, control pipe server, Wintun adapter factory, `--install/--uninstall/--console`, log file.
- `service/src/gl_ctl.cpp` — pipe client for diagnostics/CI: `gl_ctl "{\"cmd\":\"status\"}"`.
- `service/tests/gl_svc_peer.cpp` + `services/server/service_e2e_test.go` — the Linux end-to-end tests (real GNS through a real server).

## Control protocol (pipe `\\.\pipe\GameLinkControl`, newline-delimited JSON, one response per request, 64 KB max)
| request | response |
|---|---|
| `{"cmd":"ping"}` | `{"ok":true,"version":1}` |
| `{"cmd":"host","servers":["h:p",..],"profile":"id"?,"relayOnly":bool?}` | `{"ok":true,"invite":"GL1-…"}` (blocks while probing servers, a few seconds at most) |
| `{"cmd":"join","invite":"GL1-…","profile":"id"?}` | `{"ok":true}` |
| `{"cmd":"leave"}` | `{"ok":true}` (no-op when idle) |
| `{"cmd":"status"}` | `state` idle/starting/hosting/joined/leaving, `vip`, `adapter` none/opening/up/error, `adapterError`, `peers`, `drops` |
| `{"cmd":"events","since":N}` | `{"ok":true,"next":M,"events":[…]}` (ring of 256: `VIP`, `PEER`, `LEFT`, `REFUSED`, `SERVER`, …) |
| `{"cmd":"profiles"}` | `{"ok":true,"profiles":[{"id","title"}]}` |
Errors: `{"ok":false,"error":"…"}`. Commands that change the session are serialised; `status`/`events` never wait for them.

## Design decisions
- **The adapter opens only when our address is known** (host: immediately; joiner: when the host assigns it), on a worker thread, never on a network thread. Until then the session's reader idles (`LazyAdapter` returns 0, not <0, which would end the reader). If the adapter fails to open, the session stays up and `status` reports `adapter:"error"` with the reason.
- A fresh `Engine`/transport is created per session (tested: host → leave → host again in one process).
- Pipe access: SYSTEM and Administrators full, plus the installing user's SID (or interactive users with `--allow-all-users`); remote clients rejected.
- Data (`%ProgramData%\GameLink`: `identity.key`, `service.log`) is created readable by SYSTEM/Administrators only. The identity is service-wide, not per Windows user. The identity key is DPAPI-wrapped (machine scope).
- The service binary path is quoted when registered; `wintun.dll` is loaded from the application directory only.

## Commands added in phase 14 (authoritative list: the header comment of `service/include/gl/service_core.h`)
### Host without a server of your own (built-in server)
`host` with **no `servers`** (or an empty list) runs the server on this PC: `gamelink-server.exe` (next to `gamelink-svc.exe`) is started **as the user who pressed Host** (never as SYSTEM) inside a kill-on-close job object; UPnP opens TCP 47620 and UDP 47621/47622/47623 + TCP 47623 on the router (only when the router's address is really public); a Windows Firewall rule "GameLink Server" is added for that one program; the invite carries this PC's public address first, then up to 3 LAN addresses. The host's own client connects to `127.0.0.1:47620`.
Extra `host` fields: `publicHost` (typed public IPv4 or DDNS name, overrides UPnP's address unless the router reports CGNAT/double NAT), `upnp:false` (do not touch the router).
The answer is `{"ok":true,"invite":"GL1-…","builtin":true,"warnings":[…]}`; `status` repeats `builtin` and `warnings` while the session runs. Warnings are plain-language, never fatal: CGNAT, double NAT, no public address (LAN/VPN only), router refused the ports, name not resolvable, firewall rule not added.
Hard errors: the server exe is not installed, no network address to give friends, the server stopped / never answered.
`leave` (or a service stop) kills the server, closes the router ports and removes the rule; the rule name is also written to the state file and removed at the next start after a crash.

`host`/`join` accept `game`, `exe`, `profile`, `gameName`, `name`, `password`, `approval`, `announce`, `lan`, `relayOnly`, `tcpRelay`; `status` adds `joinState`, `pending`, `peerList` (key, ip, pingMs, relayed, quality), `game`, `relayMode`.
New: `approve`, `deny`, `kick`, `games`, `addgame`, `removegame`, `diag`, `identity`, `lan_list`, `presence`, `friends`, `friend_add`, `friend_remove`. Details of each feature: docs/FEATURES.md.
The service refuses to change a game folder it cannot change as the calling user; the Windows shell impersonates the pipe client around those file operations.

## Not done
Real Windows runs of the shell (SCM, pipe ACL, DPAPI, impersonation, Wintun), see docs/TESTING.md. The pipe is restricted to the installing user (`--install`, registry `HKLM\SOFTWARE\GameLink\PipeUserSid`) or all interactive users (`--allow-all-users`).

## WIP19 additions
- `host` / `join` accept `"gbe":{"mode":"bundled"|"custom"|"existing","dir":"C:\\..."}` (absent = bundled). `dir` is required for `custom`; the folder is validated again by the service at that moment (never trusted from the GUI), copied into a private staging folder, installed through the normal transaction and removed again. Errors name the file and the reason.
- `compat_gbe_check {dir}`: read-only look at a folder: `{"check":{"ok","error","summary","cpu":"unknown","x64":{present,sha256,size,build},"x86":{...},"issues":[...]}}`. Nothing is copied or changed.
- `compat_backup` / `compat_restore_backup` are refused while a session has that game's folder swapped ("Leave the session first"); they also wait for a Host/Join/Leave in progress. `compat_report` / `compat_verify` are read-only.
- Compat `Install` now needs only the DLL architectures the game really uses (so an x64-only custom build works for an x64 game); every file that is present must still be the architecture its place promises.

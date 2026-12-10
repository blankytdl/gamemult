# Watch together (Syncplay in the chat tab)

Everyone in a chat plays the same video at the same time: play, pause and seeking are shared, and a player that drifts is nudged back. Each person
keeps their own copy of the file and their own player (**mpv, mpv.net, AnimePlayer, VLC**, any build). It uses the real **Syncplay** protocol (a port
of Syncplay 1.7.x, Apache-2.0), so a stock Syncplay client can also join a GameLink room, and GameLink can join a stock Syncplay server.

## Using it
1. Open a chat, click the **screen icon** in the chat header, choose your player, **Start watching together**. A panel opens above the messages.
2. The other members of the chat get an invitation card in that chat (and a notice in the status bar). **Join**.
3. Everyone uses **Open file…** (it starts your player on that file) or **Player ▾ → Attach to an mpv that is already open**.
4. Press play in the player or in the panel. Nobody starts until everybody is **ready** (the default Syncplay rule; switch it off under Player ▾).
5. The panel shows who is ready, what each person is playing (**same file** / **different name, size, duration**), the shared playlist (double-click
   to jump), and the room chat (shown on the player as well). Double-click a person to set them ready / not ready.

Nothing leaves the virtual LAN: the host runs the room on the virtual-LAN address (a random per-session password is sent only inside the signed chat
invitation). Players need no internet.

## How it fits the existing chat
| Piece | Where |
|---|---|
| Invitation | New signed envelope `watch` (`social/core/node_watch.cpp`): members only, fresh (60 s), counter must increase, never stored. The host re-sends every 15 s and when a member's link comes up. |
| Room server | `watch_server.cpp`: Syncplay-compatible (rooms, shared state, ready, playlist, chat, file list). Also reachable by stock Syncplay clients. |
| Client logic | `watch_client.cpp`: pause / unpause / seek / slow down 0.95x / rewind rules, readiness, playlist, chat. No I/O, fully unit-tested with fake players. |
| mpv family | `player_mpv.cpp`: mpv's own JSON IPC (`--input-ipc-server`), no script. A portable config that already names a pipe (AnimePlayer: `\\.\pipe\animeplayer-mpv`) keeps it, so its library app still works; GameLink attaches to the same pipe. |
| VLC | `player_vlc.cpp`: Syncplay's `syncplay.lua`, embedded and written to VLC's user `lua/intf` folder (portable VLC: its own folder). |
| Qt | `watchcontroller.*` (session, invitations, preferences in `<data>/watch.json`), `watchpanel.*` (the strip in the chat tab), header button in `mainwindow.cpp`. |

## Tests
- `watch_test` (core, ASan/UBSan, 119 checks): util, protocol, server, client; two to three clients, fake clock/network, **laggy players** (a real player answers late: stale replies are dropped, the client's view follows its own commands).
- `node_watch_test` (27): the signed envelope, hostile clients (replay, stale, future, non-member, stranger, bad host/port/op).
- `watchui_test` (37, Qt offscreen): two real backends: invitation card, join, ready, room chat, playlist, leave, host ends.
- `watch_player_test mpv|vlc <file>` (29 each): two sessions drive **two real players** (headless) and stay in step through play, seek and pause. Run by `scripts/run-linux-tests-wip12.sh` when mpv / VLC are installed (VLC refuses to run as root).
- Interop (run by hand, not in CI): the C++ client against the real Python Syncplay server, and the real Python Syncplay client with real mpv against the C++ server: join, ready, unpause, seek, pause, chat all agree.
- CI also syntax-checks every Windows code path with MinGW (`scripts/mingw-stubs` replaces OpenSSL's header for that check) and fails if the embedded Lua is stale (`scripts/gen-syncplay-lua.py --check`).

## Known limits (honest)
- **Not run on Windows here.** Named-pipe, `CreateProcess` and Winsock paths compile with MinGW (warnings on) but were never executed; the MSVC job builds them, and `watchui_test` / `watch_test` run in the Windows job (informational). Please try mpv.net / AnimePlayer / VLC on a Windows PC first.
- VLC: position is as precise as VLC reports it; Syncplay documents the same limit. MPC-HC / MPC-BE are not supported (they need Windows window messages).
- TLS and managed (operator) rooms of Syncplay servers are not implemented; no hashed-privacy modes are sent (received ones are compared correctly).
- The playlist holds file **names**; each person's PC finds them in their media folders (Player ▾ → Media folders…, also the folder of any file you open). Sending the file itself uses the chat's normal file transfer.
- Preferences live in `<data>/watch.json`, not in the Settings centre (no new settings keys were added).
- Windows Firewall: the room server is inside the chat process, so the existing "GameLink Chat" inbound rule (virtual-LAN range only) already covers it.

## With External VLAN (ZeroTier, Packet Raft, Hamachi, Radmin, ...)
External VLAN only changes how GameLink's own tunnel reaches the other PCs; the chat, and so the watch room, still run on **GameLink's virtual-LAN address (10.77.x.x)**, never on the VPN's address. So
nothing about Syncplay is VPN-specific, and the existing "GameLink Chat" firewall rule (program-based, virtual-LAN range only) covers the room server on any port. What the VPN changes is that the address can move:
the VPN drops and comes back, the GameLink session re-joins (automatic rejoin of a saved network), and the PC gets another virtual-LAN address. That is handled:
- **Starting a room** waits for the chat listener (it only reports an address once the adapter is up and really owns it), so a room is never bound to an address Windows has not assigned yet.
- **Host's address changes**: the room server moves to the new address (`WatchSession::Rebind`), the same port if free; the room's playlist is kept (position/pause restart); the host rejoins its own room and re-announces at once.
  While the address is gone the panel says so; if the new address cannot be bound the room is closed with the reason, the player stays open.
- **Guests follow**: a guest keeps retrying for ~3 minutes (was 20 s). When the host it joined from re-announces a different address, or the guest had given up, it reconnects by itself (`WatchSession::Retarget`). Only an invitation from *that* host
  does this; an invitation from anyone else, or a new session (different room/password), still shows the normal Join card.
- Players are never restarted by any of this.
Not covered: a PC that is only reachable by its **VPN address** (outside GameLink's tunnel) cannot join a room; stock Syncplay clients must use the host's GameLink address as before.
Verified: `watch_session_net_test` (45 checks, ASan/UBSan, real loopback sockets, 127.0.0.2-5 standing in for virtual-LAN addresses): room on one address, unassigned address refused with a clear message, host moves twice, guests
retarget, no ghost or duplicate users, playlist kept, a guest that gave up comes back, retargeting to an unreachable host keeps retrying, misuse refused. **Not run:** the Qt controller (`onAddressChanged`, the invitation follow logic: no Qt here; CI compiles it),
anything on Windows, anything over a real VPN. Real test: steps 11-12 of the three-PC procedure in `docs/EXTERNAL-VLAN.md`.

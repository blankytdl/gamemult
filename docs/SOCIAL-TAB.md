# Chat, files and calls (native Qt app) — design and status

## Decision
A native PC app with a native toolkit: **Qt 6 (C++17, Widgets)**, in `social/ui/` (target `gamelink-chat`). Qt is used dynamically (LGPL: ship the Qt DLLs), so the rest of GameLink (Win32 + C++ service + Go server) is unchanged.
Squiggle (the second zip) is a C#/.NET/Avalonia LAN messenger that finds people by LAN multicast; it is used as a **feature reference only** (MIT licence, nothing is copied). Peers here reach each other over the GameLink virtual LAN, so no multicast is needed.

## What exists now (UI first, mock data)
- `ChatBackend` (backend.h): the only thing the window knows about networking. `MockBackend` fills it with demo people, moving transfers and a call. The real backend will implement the same interface.
- **Telegram-style chat** — chat list (avatars, unread badges, online dots, "call in progress"), bubbles with name colours, reply quotes (double-click or right-click -> Reply), images, ticks (sending / sent / read), date separators, group avatars, growing composer (Enter sends, Shift+Enter new line), drag files onto the chat.
- **File cards** — Idle ("tap to download"), Active (progress ring + bar, speed, number of peers = torrent-style), Paused (tap to resume), Waiting for the other person (resumes by itself when they are online), Done (in cache; a button copies it to the download folder).
- **Discord-style call** — dark stage, participant tiles with a green ring while speaking, muted/deafened marks, a big LIVE screen-share tile with the participants in a strip below it, round control bar (mute, deafen, camera [later], share + quality menu, disconnect), chat can be shown beside the call.
- **Screen-share quality** — resolution 480p / 720p / 1080p / 1440p / Source and 15 / 30 / 60 fps, set in Settings or from the arrow next to the share button (applies live while sharing).
- **Settings** — name, picture, download folder, cache limit, share quality, audio devices.
- Screenshots (rendered offscreen by `gamelink-chat --screenshots DIR`): `docs/social-shots/`.

## Transfer rules (decided with the user)
- **A download starts only when the user taps Download.** An offer alone writes nothing to disk and sends no request (tested). Small photos can be cached automatically (Settings, default on); files and videos never.
- **Either side can pause.** The downloader pauses/resumes their own transfer (state *Paused*). The sender can pause uploading a file for everyone, or for one person (`Seeder::Pause` / `PausePeer`); the downloader is told and shows "<name> paused sending" (state *PeerPaused*, no failure, no strike); when the sender resumes it continues by itself. If the sender pauses, the downloader still gets the file from other peers who already have it.
- Wire messages: `have` (piece map), `req`, `rej` (why = paused | missing), `state` (paused true/false) — `EncodeFileCtl` / `DecodeFileCtl` in `proto.h`.

## Core (Qt-free, `social/core/`, 245 checks, ASAN/UBSAN clean, `g++ ... social/core/tests/core_test.cpp ... -lcrypto`)
- **manifest**: a file offered in chat = name, size, SHA-256 of every piece; the id is the hash of those, so a renamed or edited manifest is refused. File names are made safe (no paths, no Windows device names). Big files get bigger pieces so the manifest stays under ~16k pieces.
- **blobstore**: the cache. Every piece is verified before it is written; a persisted piece map means a download survives restarts and can be paused for days; a map without its data is not trusted; the sender's own file is served from where it is (never copied) and is re-verified on every read, so an edited file is never served; "save to folder" never overwrites.
- **transfer** (torrent-style): rarest piece first, a few requests per peer (least busy peer), peers may come and go, a downloader also serves what it already has, a silent peer is dropped after 3 timeouts, a peer that sends bad pieces is banned after 3. States Idle / Active / Paused / Waiting (nobody who has the missing pieces is online; resumes by itself) / Done. The sender can pause uploading too. Tested with a simulated network of peers (seeder offline mid-way, two downloaders finishing from each other, restart of the whole program, corrupt peer).
- **proto**: length-prefixed frames (JSON or piece), hard size limits, signed envelopes (Ed25519 with the GameLink identity; any change to type, room, id, time or body breaks the signature; live messages must be within a time window).
- **chatstore**: history as one append-only file per room on the user's PC; delivery marks; a crash that leaves half a line is survived (found and fixed by the tests); room ids are hashed into file names.

## Network layer (`social/core/node*.cpp`, `tcp_transport.cpp`) — built and tested
- **Node**: everything between two PCs, independent of sockets and Qt. It talks through a `Transport`: `TcpTransport` (non-blocking TCP, one I/O thread, POSIX and Winsock) in the app, an in-memory hub in the tests.
- **Handshake**: each side sends a random nonce, then a *signed* answer to the other side's nonce (Ed25519 identity). A replayed or stale auth, a wrong key at a known address, a link that sends anything before authenticating, garbage or oversized frames: the link is closed.
- **Messages**: signed, must come from the key that authenticated the link (nobody relays for anybody else), must be from a member of the room; duplicates are ignored; acked (one tick) and read receipts (two ticks). Offline members: an outbox on disk (survives restarts, oldest first, no duplicates) and a new group is announced to members when they come online.
- **Rooms**: 1:1 (id derived from the two keys, created on the first message) and groups (creator invites; a room whose creator is not in it, or that does not include you, is refused; leaving).
- **Files**: offers ride on chat messages; nothing is requested or stored until the user clicks Download; served only to members of a room where the file was shared (profile pictures: to any authenticated peer); torrent-style from every member who has pieces; pause by the downloader, by the sender (everyone or one person), restart-safe.
- **Profiles**: name (cleaned, 64 chars) and a picture under 256 KB that is fetched automatically from the contact who announced it; oversized pictures are ignored.
- Tests: `net_test` (107 checks: in-memory network incl. a hostile raw client; ASAN/UBSAN clean) and `tcp_test` (23 checks over real loopback sockets; ASAN and ThreadSanitizer clean). Mutation checks: removing the sender-key check, the nonce check, the membership check, the file authorisation or the pre-auth check each makes tests fail.

## The window on the real network (`social/ui/nodebackend.*`) — built and tested
- `NodeBackend` implements the same `ChatBackend` interface as the demo backend, over `Node` + `TcpTransport`: own identity (`identity.key` in the data folder), rooms/history/transfers from the core, settings in `settings.json`, "saved to downloads" marks, previews and profile pictures, small photos cached automatically (setting), files only on click, sender pause/resume from the file card, coalesced progress updates (5 per second), notices in the status bar.
- **Add a friend** ("+" next to the search box): shows your ID and address, takes your friend's. This stands in for the GameLink service's people list (next step).
- Try it: `gamelink-chat --data /tmp/a --name Alice --listen 127.0.0.1:47641` and `gamelink-chat --data /tmp/b --name Bob --listen 127.0.0.1:47642`, then "+" in each. `--mock` starts the demo data instead; `--peer KEY@IP:PORT` adds a friend from the command line.
- Test: `nodebackend_test` (32 checks, ASAN/UBSAN clean) runs two real backends over loopback through the Qt layer: friends, text, ticks, unread, replies, auto-cached photo, click-only file, sender pause, resume, save to downloads, name and picture changes, restart. Screenshots of the real window: `docs/social-shots/real-*.png`.
- **People from the GameLink service (no typing):** the app asks the service for `status` (Windows named pipe `\\.\pipe\GameLinkControl`, read on a worker thread), listens **only** on this PC's virtual-LAN address and **only** while a session exists (TCP 47630), and dials every member's virtual address. Whoever answers is authenticated by their key; they appear in the chat list with their name and online dot, and a message from them creates the chat on the other side. Dialling yourself is noticed and not repeated; a malformed address list is ignored. Tests: `ParseStatus` (7 checks in core_test), `Node::ConnectAddress` on the in-memory network, and `nodebackend_test` with two backends on 127.0.0.2 / 127.0.0.3 driven by a fake status (listen/stop/listen again).
- **Firewall:** while a session exists the service adds one inbound rule "GameLink Chat" for `chat\gamelink-chat.exe`, restricted to the virtual network's address range (never the internet or the local network), removes it when the session ends, and removes a leftover after a crash (recorded in the state file; tested in service_host_test).
- **Install layout:** `build\chat\` (gamelink-chat.exe + Qt DLLs from windeployqt, `scripts\build-chat-windows.cmd`) is packaged to `$INSTDIR\chat\`, with a Start-menu shortcut; the service looks for `chat\gamelink-chat.exe`.
- Voice and screen share are NOT networked yet: the call screen works on this PC only (the app says so).

## Still to build (in this order)
1. **Voice**: capture/playback with Qt Multimedia, Opus, jitter buffer, speaking detection, UDP over the virtual LAN.
2. **Screen share**: capture (Qt 6.5+ `QScreenCapture` or DXGI), encode at the chosen resolution/fps, send to everyone in the call.
3. **Embedding in the main window**: new "Chat" tab in the Win32 window that hosts `gamelink-chat.exe` (child window via `--embed <hwnd>`), falling back to its own window.
4. Cache limit / "Clear cache" in Settings; Windows build of the Qt app and the core; real-hardware tests (everything so far ran on Linux; the Windows service/pipe/firewall code is only syntax-checked with MinGW).

## Watch together
The chat header has a screen button: start a Syncplay-compatible room for this chat, members get an invitation card, join, and their mpv / mpv.net / AnimePlayer / VLC players stay in step. See [WATCH-TOGETHER.md](WATCH-TOGETHER.md).

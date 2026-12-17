# WIP14: chat listener fix (done) and External VLAN / decentralized hosting (not started)

## Done: "Chat could not listen on 10.77.0.1" (spec section 8)

Cause: the service reports `vip` as soon as the invite is accepted (state `IP`, adapter `opening`), but Wintun creates and configures the
adapter afterwards. `NodeBackend::onSession` bound once per vip change, with a single generic error, so the bind lost the race. On Windows,
`SO_REUSEADDR` also let a second program share the port, so an occupied port could not be detected.

What changed:
- `social/core/tcp_transport.*`: `ListenEx()` returns `ListenResult` {status, osError, message}. Distinguishes address-not-assigned
  (WSAEADDRNOTAVAIL) / port-in-use (WSAEADDRINUSE) / access-denied (WSAEACCES) / bad address / other. Windows uses `SO_EXCLUSIVEADDRUSE`.
  `Listen()` keeps its signature.
- `social/core/local_addrs.*`: lists local IPv4 addresses. On Windows an address still in duplicate-address detection ("tentative") counts as not ready.
- `social/core/chat_listener.*`: `ListenerSupervisor`. No bind until the service reports `adapter == up` (an older service that reports none is
  treated as up) AND the address is assigned and ready. Retries with back-off (250 ms doubling to 2 s for a missing address, 10 s for other errors),
  never gives up. Closes the old listener before moving to a new address or port. No duplicate listeners. Notices only on state change.
  Detects an address vanishing under a live listener and recovers.
- `service_link.*`: `SessionInfo` now carries `adapter` and `adapterError`.
- `nodebackend.*`: uses the supervisor; it is ticked from the existing 200 ms timer, so recovery does not wait for the 2 s status poll.

Tests: `social_listener_test` (new, 38 checks: fake-clock state machine + real sockets on Linux) and 3 new `ParseStatus` checks in `social_core_test`.
Run in the authoring sandbox: `listener_test` passes 38/38 and the ParseStatus checks pass. NOT run: the Qt UI (no Qt in the sandbox; the
`nodebackend` edits were only read, not compiled), the Windows code paths (`GetAdaptersAddresses`, `SO_EXCLUSIVEADDRUSE`, WSA error mapping), CI.

### Real-Windows check (needed before trusting this fix)
1. Fresh boot, GameLink service running, no session. Host a session. Within ~5 s the chat should say "Chat is listening on 10.77.x.x" (a transient
   "waiting for ... to become available" notice is fine). `netstat -ano | findstr 47630` shows LISTENING on the virtual IP.
2. Rename or disable the Wintun adapter during `opening` (or delay it): no "cannot listen" notice; chat starts when the adapter comes up.
3. Occupy the port first (`python -m http.server 47630 --bind 10.77.0.1` is not possible before the IP exists, so start a listener on 0.0.0.0:47630):
   the notice must name the port, not the address. Stop it: chat recovers without restarting GameLink.
4. Leave and re-join a session (new vip): old listener closes, new one binds. Disable/enable the adapter while joined: chat recovers.

## Done (data layer only): the replicated network log (`social/core/netlog.*`, spec sections 3, 4, 5, 10 at the data level)

A signed, append-only event log that every PC keeps in full. Events: genesis, member.add/remove/name, role.set, room.create/update, msg.
- **Identity = Ed25519 public key.** No event holds an IP, so a PC returning on a new virtual IP is the same member with the same role and history.
- **No PC is special.** Authorization is decided by replaying the log in a deterministic order (lamport clock, then id). Same events => same state, in any
  arrival order (tested: 300 random shuffled/duplicated deliveries all converge). The creator is just the genesis author/owner role; ownership can be transferred.
- **Roles:** owner > admin > member > guest. Admins are never granted automatically; only the owner can add or demote an admin; the owner cannot be removed or leave without transferring;
  guests can post only in rooms that allow it. `Publish()` refuses to emit an event the other PCs would reject.
- **Attacks covered:** altered body or author (BadId), foreign/random signature (BadSignature), replay (Duplicate), other network or second genesis (WrongNetwork),
  malformed/oversized events, non-member with a valid signature (invalid at replay), forks (same author+seq: earlier in the order wins, author flagged as equivocator).
- **Sync:** `Frontier()/Missing()` (per-author sequence, cheap) and `Ids()/MissingIds()` (exact, also exposes forks). Children arriving before parents wait as Pending.
- **Persistence:** `Serialize/Load/SaveFile/LoadFile`. Every line is re-verified on load, so a tampered database cannot create state; a torn last line is ignored; writes are temp+rename.

Tests: `social_netlog_test` (84 checks, fake crypto; passes in the authoring sandbox; 2 of 3 deliberate rule-breaking mutations were caught, the third was an equivalent mutant)
and `social_netlog_real_test` (real Ed25519/SHA-256; **written and syntax-checked, never run**: it needs OpenSSL, so CI is its first run).
The fake crypto proves binding/detection, not unforgeability.

### Known limits of this layer (not hidden)
- One identity must be active on ONE PC at a time. If a backup is restored on a second PC and both post, they fork; the log resolves it deterministically but the author is flagged and one side's event is dropped.
- Replay is a full pass per change (fine for chat-sized logs). Needs snapshots/compaction before very long histories.
- Not modeled yet: private rooms / per-room member lists, read states, room pictures, message edits/deletes, per-room permissions beyond creator/admin/guest flag.
- A removed member keeps the copy they already have (no retroactive secrecy). The log is not encrypted at rest (transport encryption is the existing GameLink one).
- `ts` is the author's claim, display only; it never affects ordering.

## Done (first slice, unverified on Windows): External VLAN (spec sections 1, 6, 7 partially, 9 partially)
See `docs/EXTERNAL-VLAN.md` for behaviour, limits, the verification table and the real three-PC procedure. In short: new "External VLAN" tab (adapters, manual IPv4:port, Test, Connect, Host, saved networks, recent peers,
diagnostics, automatic rejoin), `gl::vlan` core in `transport/src/extvlan.cpp`, service commands `vlan_*`, `host` with `vlanAdapter`, `join` with `extraServer`, and an invite-builder fix for Hamachi/Radmin-range addresses.
Not on the page yet: members / rooms / coordinator panels (the replicated log is not connected to the app), UDP verification.

## Not started: everything that moves the log between PCs (spec sections 1, 2, 6, 7, 9, 11-13)
- **Transport/sync protocol:** frames carrying frontier/events over the existing authenticated peer connections, plus anti-entropy on reconnect. The log's `Missing()` APIs are the payload; the wire layer is not written.
- **Coordination/failover:** with this log, chat state needs no coordinator at all. A coordinator is only needed for the relay/CA role: lease-based election among online "server" PCs, announced as signed events. Not designed in detail or built.
- **CA trust:** the CA private key must not be copied between PCs. Proposal: each server PC gets its own key certified by the network root via an admin-signed event. Needs a review of `services/server/cert.go` and the invite format first (not inspected).
- **External VLAN, remaining:** connect the replicated log to the app (members/rooms/coordinator panels), UDP path verification, and proving voice/screen/files/games over real VPN paths.
- **Real-network proof:** the 3-PC scenario can only be proven on real machines with ZeroTier/Packet Raft.

## Watch together over External VLAN (added when WIP14 was applied on the watch-together tree)
The patch conflicted with the watch-together tree in `social/ui/CMakeLists.txt`, `nodebackend.h` and `nodebackend.cpp` (3 hunks): merged by hand (chat_listener/local_addrs added to CORE_SRC, listener supervisor, adapter fields in `evSession`/`onSession`). Details and limits: `docs/WATCH-TOGETHER.md`, section "With External VLAN".

## Shared network, wired into the app (members, rooms, chat, sync, coordinator)
See `docs/SHARED-NETWORK.md`: `netsync.*` (sync + deterministic coordinator election), `node_net.cpp` (Node API and link hooks), `networkdialog.*` ("Network" button in the chat window's status bar), tests `netsync_test`, `node_net_test`, `networkui_test`.

## WIP19: in-session launch, Goldberg choice, main-menu fix, chat focus, friends overlay, shortcuts
See `docs/UI.md` (WIP19), `docs/STEAMWORKS-COMPAT.md` (choosing the build) and `docs/SERVICE.md`. Tests: `service_host_test` (254 checks), `compat_test` 151, `compat_manage_test` 49, native-window scenarios under Wine (220+), `overlay_test` 118.

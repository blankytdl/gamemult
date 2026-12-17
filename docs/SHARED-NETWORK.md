# Shared network: members, rooms, chat and coordination without a permanent host

What it is: a **network** is a signed, replicated log (`social/core/netlog.*`) that every participating PC keeps its own copy of. Members, roles, rooms, room settings and messages all live in it. Nothing about it
depends on the creator's PC. `social/core/netsync.*` keeps the copies in step and picks a *coordinator*; `Node` (`node_net.cpp`) carries it over the existing authenticated links (a signed `net` envelope), so it works over
the GameLink virtual LAN and over External VLAN alike. The chat app has a **Network** button in the status bar (`networkdialog.*`).

## Roles that do not depend on one PC
| Concept | Who | What if that PC is off |
|---|---|---|
| Identity | each PC's own Ed25519 key (existing `identity.key`, DPAPI-protected) | n/a: it is the PC's own; an IP change does not matter, members are recognised by key |
| Room administration | owner / administrators, in the signed log | any remaining admin continues; ownership can be transferred (`role.set owner`) |
| Network state & history | every member's copy | all other copies; a returning PC catches up from any member |
| Coordinator | elected, deterministic (below) | the next candidate takes over, nobody is asked |
| Game session host | whoever starts the session (unchanged) | independent of all of the above |

## How it works
- **Join**: the joiner needs only the network id (64 hex, shown in the Network window of any member, "Copy network ID"). It sends a join request to every member it can reach. An admin sees it and approves
  (`member.add`, signed); nobody is added because of an address, a subnet or a connection. A non-member receives **no data**; after approval the whole log is sent at once. The joiner accepts exactly one genesis event: the one whose id *is* the network id.
- **Sync**: on connect and every 10 s a PC states what it holds (per-author frontier + a digest). The other side sends what is missing (parents first, bounded batches); new events are pushed to all connected members immediately and relayed, so a
  partial mesh converges. Equal frontier but different digest (a fork) triggers an exact id-set exchange. Replays and duplicates are ignored (event ids are content hashes); forged or unauthorised events are refused by the log's own rules on every PC.
- **Concurrent changes** (two admins at once, a removal racing a message): the log orders events deterministically, so every PC reaches the same state. A removed member is no longer served (it keeps what it had).
- **Coordinator** (a *preferred service PC*, never an owner of state): candidates = present members we are connected to, plus us. The current one is kept while it is a candidate (no flapping); claims from other PCs are merged by lowest rank
  `sha256(netId|key)`, so PCs that disagreed during a partition converge and two coordinators that meet resolve to one. A coordinator that stops answering (35 s) or disconnects is replaced by the next candidate. Because all state is replicated,
  two coordinators at once cannot corrupt anything.
- **Persistence**: `<data>/net/net.json` + `net-<id>.log` (atomic writes, debounced). A restarted PC reloads, then catches up. If the log file is lost the PC re-fetches it from the others (it is still a member in their copies).
- **Reconnecting**: members of the network are dialled whenever their address is known (`EnsureLink`); a joiner dials every contact. After a VPN/IP change the member is the same key at a new address.

## Verified (automatic)
`netsync_test` (62 checks, ASan/UBSan): create/join by approval, 3-4 PCs converge, strangers get nothing, members cannot approve or escalate, creator offline then back at another address (no duplicate member, history intact), coordinator failover and
re-convergence, partition and heal, concurrent conflicting admin changes, ownership transfer, restart from disk, lost database re-fetched, silent coordinator replaced, hostile input (wrong-network genesis, junk, replays, tampered events).
`node_net_test` (22 checks): the same through real Nodes (signed envelopes, authenticated links). `networkui_test`: three real NodeBackends over loopback TCP and the real Network window, offscreen.

## Added after the first version
- **Use a server by its address, no invite** (`transport/include/gl/serverid.h`, service commands `vlan_server_probe|trust|replace|forget`, `vlan_servers`, and the "Use a server by its address" section of the Network window when you are not in a network).
  The server already publishes its CA key (`GET /v1/info` -> `ca_pub`), so no server change is needed (an earlier note here said otherwise; that was wrong). GameLink shows a 128-bit fingerprint of that key (`A1B2-C3D4-...`); the key is pinned only after you
  press Trust, and only if the server still presents exactly the key you were shown. A different key at a pinned address is shown as a warning and refused; it can only be replaced by an explicit "Replace" with the new fingerprint.
  **Hosting on a remote server now pins the key of a server you trusted.** A server you never confirmed is still used (as before) but a warning is added to the session; set the service option `requireTrustedServers` to refuse such servers.
  Limit: this protects against a changed or impostor server *after* the first contact; the first contact is only as safe as your comparison of the fingerprint with the owner's. Joining a *session* still needs that session's invite (host and network id); this only removes the need for an invite to trust the server.
- **Calls, screen sharing and files for network rooms**: "Calls, screen & files..." in the Network window opens (creating it once, with the network's other members) the chat group of that room, where the existing voice/screen/file features work. Members who join the network later are not added to an existing group automatically.
- **Room pictures** (`room.picture`): a PNG or JPEG of at most 48 KiB travels inside the log, so every member holds it (offline, after restarts, without the person who set it being online) and it is covered by the same signed, ordered, authorised events as everything else. Only the room's creator and administrators can set or remove it. The Network window's "Room picture..." scales any picture the user picks to at most 192x192 and re-encodes it under the limit (PNG, else JPEG at falling quality, else smaller); it shows as an icon in the room list. The log refuses other types, data that is not valid base64, content that does not match its declared type, and anything over the limit. Pictures are not shown on the Windows GUI page.
- **Read markers**: `read.set` events (replicated), unread counts per room in the window, the open room counts as read.
- A bug in the WIP14 patch is fixed: in `service_core.cpp` a `//` comment swallowed `in.adapterName = ...; in.timeoutMs = ...` in `vlan_test`, so the adapter and timeout were never read (two checks in `service_host_test` failed because of it).

## Not done / limits (honest)
- **Not tested on real Windows PCs or over ZeroTier / Packet Raft / Hamachi / Radmin.** Run the three-PC procedure in `EXTERNAL-VLAN.md`, steps 13-16 below.
- **Joining a GameLink session** still needs that session's invite; see "Use a server by its address" above for what changed.
- **Network rooms carry text**; calls, screen sharing and files go through the linked chat group (above), not through the log.
- **Windows GUI External VLAN page**: its "Shared network" view is read-only (snapshot from the chat, see `EXTERNAL-VLAN.md`); managing the network is in the chat's Network window.
- Room name, description and guest-posting exist in the log, but only name and creation have UI.
- **No Layer-2.** Wintun is a layer-3 adapter; games that need raw Ethernet/ARP still do not work. Unchanged.
- The coordinator currently only decides who is preferred and the endpoint list shown/tried first; it does not yet run a relay.

## Real three-PC test
13. PC1 chat app: Network > Create network. Copy the network ID.
14. PC2 and PC3 (same virtual network, GameLink running): Network > paste ID > Ask to join. PC1 approves both. All three show three members online, one coordinator.
15. PC1 creates a room; all three send messages. Turn PC1 off. PC2/PC3: PC1 shows offline, coordinator changes, messages and new rooms still work.
16. Bring PC1 back on another virtual IP. It shows the same member (no duplicate), the new room and the messages it missed, and is online again.

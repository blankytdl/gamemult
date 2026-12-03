# Network and session features (phase 14)

## Revocation
GameNetworkingSockets has no certificate revocation list, so GameLink revokes at three levels:
1. **Server** refuses every authenticated request from a revoked key (certificates, signaling, relay credentials, presence, friend requests). `403` tells the client why.
2. **Short certificates** (`CertLifetime`, 24 h default) expire on their own.
3. **Clients** fetch the **CA-signed** list `GET /v1/revoked` (signature over `"GLREV1\n<updated>\n<sorted keys joined by \n>"`, verified against the CA key pinned from the invite, never rolled back to an older `updated`) and drop connections from listed keys within one poll interval (30 s, `revocationPollMs`) — a revoked player is removed from running sessions, not just refused new ones. A revoked player who tries to start gets "this player key has been revoked by the server".
Admin API (disabled unless `-admin-token`/`GAMELINK_ADMIN_TOKEN` is set): `POST /v1/admin/revoke|unrevoke` with `Authorization: Bearer <token>` and `{"key":"<64 hex>","reason":".."}`; `-revoked-file` persists the list.

## Friends and presence
Friendship is mutual: `friend_add` records a request, it becomes a friendship only when the other side adds back; removing/declining drops both directions. Presence (`name`, `status` online/ingame/away, `game`, optional join `invite`) is visible **only to mutual friends**, expires after 90 s without refresh, and is memory-only; only the relationship graph is persisted (`-friends-file`). A host started with `"announce":true` shows its invite to friends and withdraws it on leave. Friends are identified by player key (shown in the UI). Rate limit 5 req/s per player (UI polls every 5 s).

## Invite password, approval, kick/ban
Host options `password` (≤64 chars; constant-time compare; sent only over the encrypted session channel) and `approval` (each joiner waits; `JOINREQ <key>` event + `status.pending`; `approve`/`deny`; 60 s timeout). `kick` removes a member, `ban:true` refuses its key for the rest of the session. Joiners see `waiting` / `denied:<wrong-password|declined|banned|timeout|full>` in `status.joinState`. A wrong password never reaches the approval queue and gets no address.

## UDP-blocked networks: TLS tunnel
GNS's TURN client is UDP-only, so the client runs a loopback UDP port (`transport/src/tunnel.cpp`) and carries each TURN datagram as a frame (`[2-byte length][datagram]`) over TLS to the server's `-turn-tls` listener (`services/server/turn_stream.go`), which feeds the normal TURN handler. The server certificate is signed by the **GameLink CA key** and the client accepts it only if it verifies against the CA key pinned from the invite (no certificate authorities, no names). `tcpRelay`: `auto` (probe the UDP TURN port with STUN; use the tunnel only if it does not answer), `always`, `never`. When the tunnel is used the session is relay-only (direct candidates cannot work) and `status.relayMode` is `tls-tunnel`. Limits: 512 tunnels per server, 8 per address, 4 KB frames, 3-minute idle timeout (client keep-alive every 25 s). Run the server with e.g. `-turn :3480 -turn-tls :443 -public-turn-tls relay.example.com:443`.

## Serverless LAN discovery
Hosts started with `"lan":true` announce a signed packet (Ed25519 by the player key, timestamped ±30 s, ≤700-byte payload `{game,name,invite,pw,approval}`) to the LAN broadcast and multicast `239.255.77.77` on UDP 47731 every 2 s; `lan_list` shows live sessions (7 s TTL, replays dropped, forged/tampered/stale dropped, own session hidden). Wire format is identical to `pkg/lan` (shared vectors in `pkg/lan/testdata/vectors.json`, byte-for-byte equality checked in both languages). The installer opens UDP 47731 inbound for `gamelink-svc.exe` on private/domain networks and the local subnet only.

## Games and the automatic Goldberg swap
`games` finds Steam games (registry + `libraryfolders.vdf` → `appmanifest_*.acf`; manifests are treated as untrusted text) and folders added with `addgame`; each is `steamworks` (needs the swap), `lan` (classic LAN/IP) or `blocked` (anti-cheat: never touched), with a networking profile matched by whole words of the title. `host`/`join` with `"game":"<folder>"` swaps `steam_api(64).dll` for the bundled Goldberg (player name, key-derived SteamID, virtual-LAN broadcast + host address), adds a firewall rule limited to the game's executable and the virtual network, and undoes both on `leave`. The service is SYSTEM, so **file changes in the game folder run while impersonating the calling pipe client** (the user's own permissions apply); recovery after a crash/power loss restores from `active-game.json` at the next service start.

## Identity protection
The identity key file can be wrapped by a host-supplied protector; the Windows service installs DPAPI (machine scope) so the key is not stored in clear and is unreadable on another machine. A plaintext file from an older version is migrated on first load; a failed unwrap never creates a replacement identity or overwrites the file.

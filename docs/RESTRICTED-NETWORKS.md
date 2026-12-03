# Working when only domestic internet is reachable

Goal: GameLink must run for players whose connection reaches only servers inside their own country.

## Design rules (enforced in code where marked)
1. **No built-in foreign dependency.** No default STUN (e.g. Google), no CDN, no hosted fonts/assets, no telemetry, no mandatory update check, no Steam. The server makes no outbound connections (checked: no outbound calls in non-test server code). Updates must be installable from a file.
2. **Invite codes carry everything** (`pkg/invite`, tested): server list, GameLink CA public key to trust, host identity, network ID. A friend pastes the code or opens `gamelink://join/<code>`; no directory service is contacted. A single player with a reachable in-country machine (VPS or a home PC with a public/forwarded port) runs `gamelink-server` and invites the others.
3. **Own STUN + relay.** The server answers STUN itself and advertises it via `/v1/info` (`-public-stun`); clients use only the servers named in the invite. Relays are the same server, so a domestic relay gives low ping when a direct path fails.
4. **Fastest reachable server wins** (`pkg/route`, tested): all servers in the invite are probed in parallel; unreachable or blackholed (foreign) servers time out in the per-try limit and are skipped, so the player lands on a domestic one automatically. Tested with a fast, a slow, a refused and a blackholed server; probing stays under 1.5 s.
5. **Auth does not need an online CA.** The CA is the user's own server; its root key travels in the invite (trust is as strong as the channel the invite was shared on).
6. HTTP signaling is acceptable without public TLS certificates because every request is Ed25519-signed with replay protection; metadata (who talks to whom, ICE candidates) is visible on the path, so use a TLS reverse proxy with your own certificate if that matters.

## Serverless LAN mode (`pkg/lan`, tested on loopback unicast)
A host announces a signed packet (its invite code plus game info) to the LAN broadcast address and multicast group `239.255.77.77` on UDP 47731; clients on the same network list it with no server. Packets carry the host's Ed25519 identity and a timestamp; forged identity, tampering, stale/future timestamps, replays (timestamp must advance), oversize and junk are dropped (tested). Sessions expire if not refreshed. The invite in the announcement points joiners at the host's own embedded server, so nothing outside the LAN is needed. **Not yet done:** the embedded-server entry point (the server is currently a standalone program, not a library), real broadcast/multicast on real NICs and Windows Firewall rules (only loopback unicast was tested), and the direct IP:port join UI.

## Not built / not verified
- Actual behaviour on a filtered national network (DPI, UDP throttling, hole punching between in-country ISPs/CGNAT) was **not** tested; only the logic above was, on loopback. Expect some pairs to need the relay.
- Client-side use of invites (parse, probe, join) is library code only; no UI yet.
- TURN-compatible relay for GameNetworkingSockets is still open (see TRANSPORT-AUTH.md).

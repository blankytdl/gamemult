# External VLAN

Use a virtual network the player already has (ZeroTier, Packet Raft, Hotshare, Radmin VPN, Hamachi, Tailscale, WireGuard, or any IPv4 adapter) as the path between GameLink
peers. No provider is hardcoded: providers are only *recognised* to help the player choose, and a manually typed IPv4 always works.

## What it does
- **Main window, new tab "External VLAN"** (tab 7, after Chat). Adapter list (name, provider, IPv4/prefix, status), manual VLAN IP + port (default 47620), Test connection, Connect, Host server,
  saved networks, recent peers, step-by-step diagnostics, "reconnect to saved networks automatically".
- **Adapter detection** (`transport/src/extvlan.cpp`): recognises ZeroTier, Packet Raft, Hotshare, Radmin VPN, Hamachi, Tailscale, NetBird, WireGuard, OpenVPN/TAP, SoftEther by adapter name/description;
  Hamachi (25.x) and Radmin (26.x) also by address range; generic tunnels (TAP/TUN/VPN/Wintun) as "virtual". Hidden by default: loopback, 169.254 (no address yet), Hyper-V/WSL/VirtualBox/VMware/Docker,
  **GameLink's own virtual LAN** (never confused with the VPN's address), and ordinary network cards (shown with "Show other adapters").
- **Host server**: the GUI names the *adapter*; the service looks the address up at that moment, refuses to host on a disconnected/starting adapter, and the invite lists the VPN address **first**.
  Fixed a gap found on the way: the invite builder dropped "public-class" addresses (Hamachi 25.x, Radmin 26.x) and capped addresses at three, so a VPN address could be missing from invites.
  The built-in server already listens on all interfaces (`:47620`) and its firewall rule is profile=any, so it never binds an address the PC does not have.
- **Connect**: needs the invite (it carries the pinned CA key that proves the server is genuine). The typed address is put first in the invite's server list; a wrong or hostile address gains nothing, because
  whatever answers must still present a certificate from that CA. The existing client then probes the list and takes the fastest reachable server.
- **Test connection** (`vlan_test`): adapter ready? target is not this PC / not GameLink's own LAN? inside the adapter's subnet or routed? raw TCP connect **from the adapter's address**. Failures are
  classified: refused (path works, server not running / wrong port), timeout (offline peer, VPN not joined, Windows Firewall "Public" profile), no route, source address gone.
  **UDP is reported as "not verified"**: voice, screen sharing and most game traffic use UDP and can fail while TCP passes.
- **Saved networks / recent peers** (`vlan-networks.json`, atomic writes, damaged file kept as `.bad`): peers are remembered by player key, so a peer that returns with a new VPN IP is one entry, not two.
- **Automatic rejoin**: when a saved network's adapter comes up (matched by adapter *name*/provider, never by IP) and no session is active, the window joins with the stored invite. One try per 30 s;
  after a failure it waits 10 minutes. Per-network on/off.
- **Server list with failover** (`ServerSet`): fastest reachable first, back-off 1 s doubling to 60 s, failover never returns the server that just failed.

## What it does NOT do yet (do not assume it)
- No UDP path verification (voice / screen sharing / game traffic over the VPN are untested by the app; use the 3-PC procedure below).
- No Layer-2 support: games needing raw Ethernet/ARP still do not work; existing game profiles and their limits are unchanged.
- The page has two views, switched by the buttons at its top: **Connection** (adapters, test, connect, host, saved networks, peers) and **Shared network** (members and whether they are online, rooms with unread counts, the current coordinator, join requests waiting, endpoints, last change, plain diagnostics). The shared network lives in the chat process, so the chat writes a read-only snapshot (`%LOCALAPPDATA%\GameLink\net-view.json`, refreshed every 2 s, removed when the chat closes) and this view renders it; if the chat is not running it says so instead of showing old data as live. Managing the network (approve a join request, remove a member, make an admin, transfer ownership, create rooms, chat) happens in the chat's **Network** window; the button "Open the Network window" asks the running chat to show it (a named event that carries no data and changes nothing). See `docs/SHARED-NETWORK.md`.
- Saved invites expire when the invite does; automatic rejoin then reports the error.
- Invite-based join only; there is no "join by IP alone" (that would need a trust-on-first-use decision for the CA key, which was deliberately not made).

## Verification status
| Part | Status |
|---|---|
| `extvlan` core (detection, parsing, failover, TCP probe, diagnostics, store) | 173 checks pass in the authoring sandbox (real loopback sockets) |
| `BuildAdvert` with VLAN addresses | 16 checks pass in the sandbox (HTTP stubbed); the existing `hosting_test` was NOT run there |
| Windows adapter enumeration (`GetAdaptersAddresses`), Winsock probe | written, **never run** |
| Service commands (`vlan_*`, `host`+`vlanAdapter`, `join`+`extraServer`), `service_host_test` block | type-checked only (GameNetworkingSockets stubbed); CI first run |
| `AddServerToInvite` + `extvlan_invite_test` | type-checked only (needs OpenSSL); CI first run |
| GUI tab, UI scenarios, fake service | new function block type-checked against a stub; layout/controls and scenarios **never compiled or run** |

## Real three-PC test procedure (Windows x64; needed before claiming VPN compatibility)
Use three PCs on **different home networks**, no port forwarding, UPnP off on the routers if you can. Repeat the whole procedure once per VPN (ZeroTier, Packet Raft, and any other you care about).
1. Install the VPN on PC1/PC2/PC3, join the same virtual network, confirm each VPN app shows *online* and note each PC's VPN IPv4. `ping` between all pairs.
2. Install the build under test on all three. Open **External VLAN**. Check each PC lists its VPN adapter with the right provider and status *connected*, GameLink's own adapter is not listed, and a PC with the VPN off shows no recommended adapter.
3. PC1: select the adapter, press **Host server**. Expect the Play tab with an invite and no "No public address" warning. (The invite's server list is not shown in the UI; step 4 is the real proof that the VPN address was advertised.)
4. PC2: paste the invite, leave IP empty, **Connect**. PC3: paste the invite, type PC1's VPN IP, **Connect**. Expect both joined; check chat, a file transfer, voice, and a screen share between all three. Record direct vs relayed per pair.
5. **Test connection** from PC2 to PC1 (expect OK, then UDP "not verified"). Then: stop hosting on PC1 and test again (expect "answered but nothing is listening" = path OK). Turn PC1's VPN off (expect timeout/no route and a clear message). Turn on Windows Firewall "Public" profile with the GameLink rule removed and confirm the message mentions the firewall.
6. Wrong values: type a hostname, `127.0.0.1`, `169.254.1.1`, your own VPN IP, a `10.77.x.x` address. Each must be explained and not crash.
7. IP change: on PC1 leave and re-join the VPN so its VPN IP changes. Press Refresh: the adapter keeps its name with the new address. Host again; the new invite uses the new address.
8. Saved network + auto rejoin: on PC2 press **Save this network** (auto on), leave the session, turn the VPN off then on. Within ~30 s of the adapter coming up PC2 should rejoin by itself (if PC1 is hosting and the invite is still valid).
9. Reboot PC2 with the VPN set to start with Windows; confirm the saved network and recent peers are still there and rejoin works without opening the tab.
10. Existing behaviour: repeat a normal (non-VLAN) host/join between two PCs to confirm nothing regressed; run a supported LAN game profile and read the limitation notes.
Record per step: PASS/FAIL, app version, VPN + version, Windows build, the diagnostic text shown. Do not mark a VPN "compatible" from a simulated run.
11. Watch together over the VPN: on PC1 host the session, open a chat, start **Watch together** with mpv.net / AnimePlayer / VLC; PC2 and PC3 press Join, open the same file, press ready, play, seek, pause. All three must stay in step; check the panel shows all three users.
12. VPN blip: on PC1 turn the VPN off and on during the watch session (its GameLink address may change). Expect: a notice that the connection dropped, then (when the session is back) the room moves and PC2/PC3 reconnect without clicking, the playlist is still there, no player restarted, nobody is listed twice. Record how long it took. If PC1 stays away more than ~3 minutes the guests give up; they rejoin from the next invitation.

# Virtual LAN

IP-layer (L3) virtual network on a Wintun adapter. It is **not** Ethernet VLAN tagging or an L2 bridge: ARP and raw
Ethernet protocols are not carried. Games that rely on IPv4 unicast, UDP/TCP, subnet/limited broadcast, or the
common discovery multicast groups work; games needing true L2 do not.

## Pieces
| Piece | Where | State |
|---|---|---|
| Routing core: validation, anti-spoofing, broadcast/multicast control, rate limits, address allocator | `vlan/src/vlan.cpp` | Done; 51 checks pass under ASan/UBSan incl. 300k fuzzed packets (none left the virtual network) |
| Game profiles (per-game UDP/TCP ports) | `profiles/games.json` (from MiniLAN, MIT) | 32 profiles parse; community data, unverified per game |
| Firewall rules (inbound only from the virtual subnet, per game program, `GameLink ...` names only) | `vlan/src/firewall.cpp` | Argument building tested (28 checks); `RunNetsh` Windows-only, untested |
| Wintun adapter (load DLL from app dir, create adapter, set IP/MTU, read/write ring) | `vlan/src/wintun_adapter.cpp` | **Compiles for Windows (mingw x64) only; never run** |
| Session glue (`vlan/src/session.cpp`): host-assigned addresses, full peer mesh, heartbeats, graceful leave | Done; 3-node end-to-end test passes on Linux with a FAKE adapter over real GNS (see below) |
| Windows service, wiring `WintunAdapter` into `Session`, installer step for wintun.dll | Not built |

## Rules enforced by the core
- Packets to any address outside the virtual network are dropped (no internet leakage through the tunnel).
- A local packet must carry our assigned source; a peer's packet must carry **that peer's** assigned source, and may only be addressed to us, the broadcast address, or an allowed discovery group (we never relay for other peers).
- Broadcast/multicast: UDP only; with a game profile, only to that game's UDP ports; multicast only for SSDP/mDNS/LLMNR plus the profile's groups (never 224.0.0.x control traffic, IGMP is dropped); outbound flood limit; each peer is sent copies directly and nobody re-forwards, so there are no loops.
- Per-peer inbound packet/byte rate limits; oversize (> MTU 1380), truncated, TTL 0 and IPv6 packets are dropped.
- Addresses: host `.1`, others `.2-.254`, stable per player key. The host must be the single authority that hands out addresses (two machines allocating independently could collide).

## Session protocol and what the end-to-end test proves (`services/server/vlan_e2e_test.go`)
Host = `.1` and the single address authority. Joiners connect to the host, send HELLO, get their address and the member list, then connect directly to every member (full mesh; game packets never go through the host). Addresses are only accepted from the host's authenticated connection; connections from keys the host never announced are closed after a grace period. Data frames are unreliable, control frames reliable; every node sends a 1 s heartbeat and drops a peer silent for 3 s; a graceful exit sends a goodbye first.
Verified on Linux with three real nodes (Transport + Session + Router on real GameNetworkingSockets via the server; only the adapter is fake): unique addresses, unicast delivered only to the addressee (the host does not see A→B traffic), broadcast reaches everyone but the sender, SSDP forwarded while an unapproved multicast group is not, a spoofed source and an internet destination never delivered, 300/300 unreliable packets delivered (~1 ms median on loopback including the test harness: **not a network measurement**), a graceful leave noticed instantly, a rejoin keeps its address, `kill -9` noticed in ~3.3 s.
Bugs these tests found and fixed: an off-by-one that made the first joiner never receive its address; duplicate peer events that signalled "mesh ready" too early; GNS gives no timely notice when a peer's process dies (its own timeout took ~12 s and no close notice is sent through signaling), hence the session-level heartbeat and goodbye.

## Not done / not verified
- Nothing here has run on Windows. Wintun creation needs Administrator/LocalSystem (service). `wintun.dll` must ship next to the executable; its license (WireGuard prebuilt-binaries terms) allows redistribution only alongside software that uses it through the public API (`vlan/third_party/wintun.h`, GPL-2.0 OR MIT header). The pinned download/hash is not set up yet.
- Windows may classify the adapter as a Public network; the per-program firewall rule (profile=any) is what lets games accept connections. Needs real-game testing.
- IPv6 is not supported. IP fragments are forwarded unchanged but fragmented broadcasts are dropped when a profile is active. 32-bit builds were not compile-checked (no i686 toolchain here).
- Real broadcast/multicast delivery into games (Windows may need the packet's destination to match the adapter's own broadcast address) is the main thing to verify on real machines with an old LAN game.

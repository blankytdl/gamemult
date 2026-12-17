// Who is in my GameLink session? The Windows service already knows (its `status` command lists the virtual-LAN address of every connected
// member). This reads that answer; the chat dials those addresses and learns who answers. No peer list of our own, nothing typed by hand.
#pragma once
#include <functional>
#include <string>
#include <vector>
namespace gl::social::core {
struct SessionInfo { bool ok = false; std::string state, vip, adapter, adapterError; std::vector<std::string> peers; };   // adapter: none | opening | up | error, "" from an older service. The vip is known BEFORE the adapter is up: do not bind to it until adapter == up   // state: idle | hosting | joined ...; vip: this PC's virtual address; peers: the others' addresses
bool ParseStatus( const std::string &json, SessionInfo &out );     // tolerant of extra fields; only well-formed IPv4 addresses are kept; our own address is dropped
// ---- what the overlays show. Presence and join invites come ONLY from the service's `friends` answer (mutual friends, expires server-side); measured
// ping and direct/relay come ONLY from the session's own peer list. Neither is guessed from the other.
struct FriendInfo { std::string key, name, status, game, invite; bool online = false; };           // status: online | ingame | away | "" (unknown)
struct SessionPeer { std::string key, ip; int pingMs = -1; int relayed = -1; };                       // pingMs -1 = not measured; relayed -1 = unknown, 0 direct, 1 relay
struct SessionDetail { bool ok = false; std::string state, vip, game, invite;   /* invite: only while hosting; what a friend needs to join (never the password) */ int members = 0; std::vector<SessionPeer> peers; };
bool ParseFriends( const std::string &json, std::vector<FriendInfo> &out );                         // {"ok":true,"data":{"friends":[...]}}; at most 512, fields length-limited
bool ParseSessionDetail( const std::string &json, SessionDetail &out );                              // the `status` answer, including peerList
using ServiceCall = std::function<std::string( const std::string &requestJson )>;                    // one request line in, one answer line out ("" = service not reachable)
using StatusCall = std::function<std::string()>;                     // returns the service's one-line JSON answer to {"cmd":"status"}, "" if the service is not reachable
constexpr int kChatPort = 47630;                                     // TCP, on the virtual-LAN address only
#ifdef _WIN32
std::string WinPipeCall( const std::string &requestJson );                                  // the general form (friends, join, ...)
std::string WinPipeStatusCall();                                     // talks to \\.\pipe\GameLinkControl (override: env GAMELINK_PIPE)
#endif
}

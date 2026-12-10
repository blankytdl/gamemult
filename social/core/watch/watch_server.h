// A Syncplay-compatible room server (port of syncplay/server.py): rooms, one shared play state per room (position, paused, who set it),
// readiness, a shared playlist, chat and the per-user file list. Stock Syncplay clients (1.5 and newer) can join it, and the GameLink chat tab uses
// it for "Watch together": the member who starts a watch session hosts it on the virtual LAN. No I/O in here: the host feeds it lines and
// sends what it produces (so it is tested without sockets and without a clock: the clock is injected).
#pragma once
#include "watch_proto.h"
#include <functional>
#include <map>
#include <memory>
#include <vector>
namespace gl::social::core::watch {
struct ServerConfig {
	std::string password;                       // plain text; "" = open (clients send its MD5, as Syncplay does)
	bool disableReady = false, disableChat = false; size_t maxChat = K::kMaxChat, maxUsername = K::kMaxUsername; std::string motd;
	std::function<double()> clock;              // seconds; default WallSeconds
};
struct ServerUser { std::string name, room; bool hasFile = false; FileInfo file; int ready = -1; double position = 0; bool hasPosition = false; int conn = 0; };
class SyncServer {
public:
	using SendFn = std::function<void( int conn, const std::string &line )>;     // one JSON line, no newline
	using DropFn = std::function<void( int conn )>;                                // close this connection (after anything already sent)
	SyncServer( ServerConfig cfg, SendFn send, DropFn drop );
	~SyncServer();
	void Connect( int conn ); void Line( int conn, const std::string &line ); void Disconnect( int conn );   // Disconnect: the socket is already gone (no drop callback)
	void Tick();                                                                  // ~every 100 ms: every watcher gets the room state once per second; silent ones (12.5 s) are dropped
	std::vector<ServerUser> Users() const;
	struct RoomView { std::string name; bool paused = true; double position = 0; std::string setBy; std::vector<std::string> playlist; int playlistIndex = -1, users = 0; };
	std::vector<RoomView> Rooms();                                                // position is extrapolated to now
private:
	struct Impl; std::unique_ptr<Impl> d_;
};
}

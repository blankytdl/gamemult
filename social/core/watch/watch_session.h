// One "Watch together" session on this PC: optionally hosts the room server (on the virtual LAN), joins a room (ours or any Syncplay server),
// owns the player (started by us, or attached to one that is already open) and runs the 100 ms tick. Thread-safe: the window calls it from the
// GUI thread; sockets and players call back on their own threads; everything meets in one mutex. Qt-free: the chat tab adapts it.
#pragma once
#include "player_launch.h"
#include "watch_server.h"
namespace gl::social::core::watch {
struct SessionConfig {
	std::string username = "Player", room = "GameLink", password;   // password: what the host asked for ("" = none)
	ClientConfig sync;                                              // thresholds and unpause rules (username/room/password are taken from the fields above)
	std::vector<std::string> mediaDirs;                             // where playlist files are looked for (recursively)
	int reconnectTries = 10; double reconnectDelay = 2.0;
};
struct SessionInfo {
	enum Phase { Idle, Hosting, Connecting, Connected, Reconnecting, Failed } phase = Idle; std::string error, address, playerText; bool hosting = false, playerRunning = false, weStartedPlayer = false; int port = 0, connections = 0; double playerPos = 0; bool playerPaused = true;
	ClientSnapshot snap; std::vector<ServerUser> serverUsers;
};
class WatchSession {
public:
	struct Events { std::function<void()> changed; std::function<void( const ClientEvent & )> event; };   // may be called from any thread; keep them short (post to the GUI thread)
	explicit WatchSession( Events ev, std::function<double()> clock = nullptr ); ~WatchSession();
	WatchSession( const WatchSession & ) = delete;
	bool Host( const std::string &bindIp, int port, const std::string &serverPassword, const SessionConfig &cfg, std::string &err );   // starts the room server AND joins it ourselves
	bool Join( const std::string &host, int port, const SessionConfig &cfg, std::string &err );                                       // joins a room on a server (ours or a stock Syncplay one)
	bool Rebind( const std::string &newIp, std::string &err );   // HOST: our address changed (the VPN-backed session came back on another virtual-LAN address): move the room server there, keep the room's state and rejoin ourselves
	bool Retarget( const std::string &host, int port, std::string &err );   // GUEST: the host moved (or we gave up while it was away): reconnect to host:port, keep the player and the room settings
	void Leave();                                                                                                                      // leaves the room; a player we started stays open (it is the person's window)
	bool StartPlayer( const PlayerChoice &c, const std::string &file, std::string &err );   // starts mpv / VLC and attaches
	bool AttachPlayer( const std::string &ipc, std::string &err );                         // an mpv that is already open ("" = look for one)
	void ClosePlayer( bool closeIt );                                                       // closeIt: also ask a player we started to quit
	void OpenFile( const std::string &path );
	void ControlPause( bool paused ); void ControlSeek( double seconds );                     // the panel's play/pause and seek: exactly as if the key were pressed in the player (the room follows)                                               // in the running player, or start the default one
	void SetReady( bool ready ); void SendChat( const std::string &text ); void SetPlaylist( const std::vector<std::string> &files ); void SetPlaylistIndex( int i ); void SetOthersReady( const std::string &u, bool r );
	void AddMediaDir( const std::string &d ); void SetPreferredPlayer( const PlayerChoice &c ) { std::lock_guard<std::mutex> g( mu_ ); preferred_ = c; hasPreferred_ = true; }
	SessionInfo Info(); bool Active() const { return active_.load(); }
	std::string ResolveFile( const std::string &name );                                     // playlist name -> path in the media folders ("" = not found)
	// for tests: run the logic without the worker threads
	void TickOnce();
private:
	TcpLineServer::AcceptFn MakeAccept(); bool JoinInner( const std::string &host, int port, const SessionConfig &cfg, std::string &err ); bool StartClientTo( const std::string &host, int port, std::string &err ); void Loop(); void Changed(); void ConnectionLost(); PlayerEvents MakeEvents(); void AdoptPlayer( LaunchResult &&r );
	Events ev_; std::function<double()> clock_; mutable std::mutex mu_; std::atomic<bool> active_{ false }, stop_{ false }; std::thread loop_; SessionConfig cfg_;
	// server side
	std::unique_ptr<SyncServer> server_; TcpLineServer listener_; struct Peer { std::shared_ptr<LineSocket> sock; std::shared_ptr<AsyncWriter> out; }; std::map<int, Peer> peers_; int nextConn_ = 1; int hostPort_ = 0; std::string hostIp_;
	// client side
	std::unique_ptr<SyncClient> client_; std::shared_ptr<LineSocket> sock_; std::shared_ptr<AsyncWriter> sockOut_; std::string host_; int port_ = 0; bool wantConnected_ = false, hosting_ = false; int retries_ = 0; double nextRetry_ = 0; std::string error_; SessionInfo::Phase phase_ = SessionInfo::Idle;
	// player
	std::unique_ptr<LivePlayer> player_; std::shared_ptr<Process> proc_; bool weStarted_ = false, playerGone_ = false; PlayerChoice preferred_; bool hasPreferred_ = false; std::string playerText_;
	std::mutex findMu_; std::map<std::string, std::string> found_; std::vector<std::string> dirs_; std::thread scanTh_; std::atomic<bool> scanning_{ false }; std::string ScanFor( const std::string &name, int budgetMs ); void Prescan( std::vector<std::string> names );
	std::vector<std::unique_ptr<LivePlayer>> graveyard_; std::vector<std::shared_ptr<LineSocket>> deadSocks_;   // destroyed on the tick thread, never inside their own callbacks
};
}

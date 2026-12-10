// The Syncplay client brain (port of syncplay/client.py + protocols.py, client side): talks the protocol to a server through callbacks and
// steers ONE player through PlayerPort. It decides, from the room's shared state and the player's own position, when to pause, unpause, seek,
// slow down (0.95x) or fast-forward, and keeps the user list, readiness, playlist and chat. No sockets, no threads, no player specifics: the
// caller serialises calls (WatchSession holds one lock) and supplies the clock, so the whole thing is tested with a fake player and a fake network.
#pragma once
#include "watch_proto.h"
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>
namespace gl::social::core::watch {
struct PlayerPort {                                           // implemented by MpvPlayer, VlcPlayer and (in tests) a fake
	virtual ~PlayerPort() = default;
	virtual void SetPaused( bool paused ) = 0; virtual void SetPosition( double seconds ) = 0; virtual void SetSpeed( double rate ) = 0;
	virtual bool SpeedSupported() const { return true; }
	virtual void OpenFile( const std::string &pathOrUrl ) = 0; virtual void ShowOsd( const std::string &text, int ms ) = 0;
	virtual void AskStatus() = 0;                             // the answer comes back as SyncClient::PlayerStatus (maybe a moment later, from another thread: the caller locks)
	virtual std::string Name() const = 0;
};
enum class UnpauseAction { IfAlreadyReady, IfOthersReady, IfMinUsersReady, Always };
struct ClientConfig {
	std::string username = "Player", room, password;           // password: plain text (sent as MD5, like Syncplay)
	double rewindThreshold = K::kRewindThreshold, fastforwardThreshold = K::kFastforwardThreshold, slowdownThreshold = K::kSlowdownThreshold;
	bool rewindOnDesync = true, fastforwardOnDesync = true, slowOnDesync = true, dontSlowDownWithMe = false, pauseOnLeave = false, readyAtStart = false, osdNotifications = true;
	UnpauseAction unpauseAction = UnpauseAction::IfOthersReady; int minUsersToAutoplay = 2;
	double userOffset = 0;
};
struct ClientEvent { enum Kind { Connected, Disconnected, Users, Message, Warning, Error, Chat, Playlist, Ready, State } kind; std::string text, user; };
struct UserRow { std::string name, room; bool me = false, inMyRoom = false, hasFile = false; FileInfo file; int ready = -1; bool sameFile = true; std::string differences; };
struct ClientSnapshot {
	bool connected = false, playerAttached = false, paused = true; std::string username, room, setBy, serverVersion; double position = 0; std::vector<UserRow> users; std::vector<std::string> playlist; int playlistIndex = -1;
	bool hasFile = false; FileInfo file; std::string filePath; int ready = -1; bool readiness = false, chat = false; double rttMs = -1;
};
class SyncClient {
public:
	struct IO {
		std::function<bool( const std::string & )> send;       // one JSON line to the server
		std::function<void()> drop;                            // close the connection (timeout, protocol error)
		std::function<void( const ClientEvent & )> event;      // for the window; never called with the client's data half-updated
		std::function<std::string( const std::string & )> resolveFile;   // playlist item (a name) -> a path on this PC, "" = not found
		std::function<double()> clock;                         // seconds; default WallSeconds
	};
	SyncClient( ClientConfig cfg, IO io );
	void SetPlayer( PlayerPort *p );                           // nullptr: the player closed
	void Start();                                              // the connection is up: say Hello
	void OnLine( const std::string &line ); void OnTransportClosed();
	void Tick();                                               // ~every 100 ms
	// from the player
	void PlayerStatus( bool paused, double position ); void PlayerFile( const std::string &name, double duration, const std::string &path, long long size ); void PlayerEof(); void PlayerClosed();
	// from the window
	void SetReady( bool ready ); void SendChat( const std::string &text ); void SetPlaylist( const std::vector<std::string> &files ); void SetPlaylistIndex( int index );
	void SetOthersReady( const std::string &user, bool ready ); void SwitchRoom( const std::string &room ); void SetConfig( const ClientConfig &c ) { cfg_ = c; }
	void RequestUserList(); ClientSnapshot Snapshot() const; bool Logged() const { return logged_; }
	double GlobalPosition() const; bool GlobalPaused() const; double PlayerPosition() const; bool PlayerPaused() const;
private:
	struct User { std::string name, room; bool hasFile = false; FileInfo file; int ready = -1; };
	double Now() const { return io_.clock ? io_.clock() : WallSeconds(); }
	void Emit( ClientEvent::Kind k, const std::string &text = "", const std::string &user = "" ) { if ( io_.event ) io_.event( { k, text, user } ); }
	void Info( const std::string &t ) { Emit( ClientEvent::Message, t ); if ( cfg_.osdNotifications && player_ ) player_->ShowOsd( t, 3000 ); }
	void Send( const std::string &l ) { if ( io_.send && !io_.send( l ) ) { /* the transport reports its own close */ } }
	void DropWithError( const std::string &e );
	void HandleHello( const Json &j ); void HandleSet( const Json &j ); void HandleList( const Json &j ); void HandleState( const Json &j ); void HandleChat( const Json &j );
	void SetUser( const Json &users );
	void UpdateGlobalState( double position, bool paused, bool doSeek, const std::string &setBy, double messageAge ); bool ChangePlayerStateAccordingToGlobalState( double position, bool paused, bool doSeek, const std::string &setBy );
	void SendState( double position, bool paused, bool doSeek, double latencyCalc, bool stateChange, bool hasLocal );
	bool LocalState( double &position, bool &paused, bool &doSeek, bool &stateChange );
	void DeterminePlayerStateChange( bool paused, double position, bool &pauseChange, bool &seeked );
	bool ToggleReady( bool pauseChange, bool paused ); bool InstaplayConditionsMet() const; void ChangeReadyState( bool ready, bool manual ); void ToggleReadyNow( bool manual );
	void CmdPaused( bool paused ); void CmdPosition( double position ); void SetPositionLocal( double position ); void SetPausedLocal( bool paused ); void SendFile(); void AdvancePlaylistCheck(); bool RecentlyRewound( double within = 5.0 ) const; bool RecentlyAdvanced() const;
	bool IsPlayingMusic() const; bool AllOtherUsersInRoomReady() const; int UsersInRoomCount() const; User *FindUser( const std::string &name ); const User *FindUser( const std::string &name ) const;
	void ChangeToPlaylistIndex( int index, const std::string &by, bool resetPosition ); void RewindFile();
	ClientConfig cfg_; IO io_; PlayerPort *player_ = nullptr;
	bool logged_ = false, hadFirstState_ = false, hadFirstPlaylistIndex_ = false; std::string serverVersion_; Json serverFeatures_; double rtt_ = 0, fd_ = 0, avrRtt_ = 0; int clientIgnore_ = 0, serverIgnore_ = 0;
	std::string username_, room_; User me_; std::string meFilePath_; std::vector<User> users_; std::vector<std::string> playlist_; int playlistIndex_ = -1;
	double playerPosition_ = 0, globalPosition_ = 0, lastPlayerUpdate_ = 0, lastGlobalUpdate_ = 0, lastRewind_ = 0, lastAdvance_ = 0, lastConnect_ = 0, lastPausedOnLeave_ = 0, lastLeft_ = 0, lastUpdatedFile_ = 0, behindFirst_ = 0, lastSetRoom_ = 0;
	bool playerPaused_ = true, globalPaused_ = true, speedChanged_ = false, getListOnLogon_ = true, pendingRewind_ = false; std::string lastLeftUser_, lastSetBy_; double playerPositionBeforeSeek_ = 0;
};
}

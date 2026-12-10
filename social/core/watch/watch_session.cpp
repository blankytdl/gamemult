#include "watch_session.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <cstdio>
#include <cstdlib>
namespace gl::social::core::watch {
namespace fs = std::filesystem;
WatchSession::WatchSession( Events ev, std::function<double()> clock ) : ev_( std::move( ev ) ), clock_( std::move( clock ) ) {}
WatchSession::~WatchSession() { Leave(); ClosePlayer( false ); }
void WatchSession::Changed() { if ( ev_.changed ) ev_.changed(); }
PlayerEvents WatchSession::MakeEvents() {
	PlayerEvents e;
	e.status = [this]( bool paused, double pos ) { std::lock_guard<std::mutex> g( mu_ ); if ( client_ && player_ ) client_->PlayerStatus( paused, pos ); };
	e.file = [this]( const std::string &name, double dur, const std::string &path, long long size ) { if ( !IsUrl( path ) ) { size_t sl = path.find_last_of( "/\\" ); if ( sl != std::string::npos ) { std::lock_guard<std::mutex> f( findMu_ ); std::string d = path.substr( 0, sl ); if ( std::find( dirs_.begin(), dirs_.end(), d ) == dirs_.end() ) dirs_.insert( dirs_.begin(), d ); } } { std::lock_guard<std::mutex> g( mu_ ); if ( client_ ) client_->PlayerFile( name, dur, path, size ); } Changed(); };
	e.eof = [this] { std::lock_guard<std::mutex> g( mu_ ); if ( client_ ) client_->PlayerEof(); };
	e.closed = [this] { { std::lock_guard<std::mutex> g( mu_ ); playerGone_ = true; } };   // cleaned up on the tick thread
	return e;
}
// ---------------------------------------------------------------- joining
bool WatchSession::StartClientTo( const std::string &host, int port, std::string &err ) {
	auto s = LineSocket::ConnectTcp( host, port, 4000, err ); if ( !s ) return false;
	std::lock_guard<std::mutex> g( mu_ ); if ( sock_ ) deadSocks_.push_back( sock_ ); sock_ = s; sockOut_ = std::make_shared<AsyncWriter>( s ); auto out = sockOut_; auto sockRaw = s.get();
	ClientConfig cc = cfg_.sync; cc.username = cfg_.username; cc.room = cfg_.room; cc.password = cfg_.password; SyncClient::IO io;
	io.send = [this, out]( const std::string &l ) { if ( getenv( "GL_WATCH_TRACE" ) ) fprintf( stderr, "%.3f %s >> %s\n", WallSeconds(), cfg_.username.c_str(), l.c_str() ); out->Push( l + "\r" ); return true; }; io.drop = [sockRaw] { sockRaw->Close(); };
	io.event = [this]( const ClientEvent &e ) { if ( e.kind == ClientEvent::Playlist && client_ ) Prescan( client_->Snapshot().playlist ); if ( ev_.event ) ev_.event( e ); Changed(); }; io.resolveFile = [this]( const std::string &n ) { return ResolveFile( n ); }; io.clock = clock_;
	PlayerPort *keep = player_.get(); client_ = std::make_unique<SyncClient>( cc, io ); if ( keep ) client_->SetPlayer( keep );
	std::weak_ptr<LineSocket> weak = s;
	s->Start( [this, weak]( const std::string &l ) { auto current = weak.lock(); if ( !current ) return; std::lock_guard<std::mutex> g( mu_ ); if ( getenv( "GL_WATCH_TRACE" ) ) fprintf( stderr, "%.3f %s << %s\\n", WallSeconds(), cfg_.username.c_str(), l.c_str() ); if ( sock_ == current && client_ ) client_->OnLine( l ); }, [this, weak] { auto current = weak.lock(); if ( !current ) return; { std::lock_guard<std::mutex> g( mu_ ); if ( sock_ != current ) return; if ( client_ ) client_->OnTransportClosed(); } ConnectionLost(); } );
	client_->Start(); return true;
}
void WatchSession::ConnectionLost() { std::lock_guard<std::mutex> g( mu_ ); if ( !wantConnected_ ) return; if ( hosting_ ) { phase_ = SessionInfo::Failed; error_ = "The local room server stopped."; wantConnected_ = false; } else if ( retries_ < cfg_.reconnectTries ) { phase_ = SessionInfo::Reconnecting; nextRetry_ = ( clock_ ? clock_() : WallSeconds() ) + cfg_.reconnectDelay; } else { phase_ = SessionInfo::Failed; error_ = "Lost the connection to the watch session."; wantConnected_ = false; } Changed(); }
bool WatchSession::Join( const std::string &host, int port, const SessionConfig &cfg, std::string &err ) { Leave(); return JoinInner( host, port, cfg, err ); }
bool WatchSession::JoinInner( const std::string &host, int port, const SessionConfig &cfg, std::string &err ) {
	{ std::lock_guard<std::mutex> f( findMu_ ); for ( auto &d : cfg.mediaDirs ) if ( std::find( dirs_.begin(), dirs_.end(), d ) == dirs_.end() ) dirs_.push_back( d ); } { std::lock_guard<std::mutex> g( mu_ ); cfg_ = cfg; host_ = host; port_ = port; hosting_ = false; wantConnected_ = true; retries_ = 0; error_.clear(); phase_ = SessionInfo::Connecting; stop_ = false; }
	if ( !StartClientTo( host, port, err ) ) { std::lock_guard<std::mutex> g( mu_ ); phase_ = SessionInfo::Failed; error_ = err; wantConnected_ = false; return false; }
	if ( !active_.exchange( true ) ) loop_ = std::thread( [this] { Loop(); } ); Changed(); return true;
}
TcpLineServer::AcceptFn WatchSession::MakeAccept() {   // what happens to every connection the room server accepts (also used again when the server moves to a new address)
	return [this]( std::shared_ptr<LineSocket> s ) {
		int id; { std::lock_guard<std::mutex> g( mu_ ); if ( !server_ || peers_.size() >= 64 ) { s->Close(); return; } id = nextConn_++; Peer p; p.sock = s; p.out = std::make_shared<AsyncWriter>( s ); peers_[id] = p; server_->Connect( id ); }
		s->Start( [this, id]( const std::string &l ) { { std::lock_guard<std::mutex> g( mu_ ); if ( server_ && l.size() < 200000 ) server_->Line( id, l ); } Changed(); },
			[this, id] { { std::lock_guard<std::mutex> g( mu_ ); if ( server_ ) server_->Disconnect( id ); auto it = peers_.find( id ); if ( it != peers_.end() ) { deadSocks_.push_back( it->second.sock ); peers_.erase( it ); } } Changed(); } ); };
}
bool WatchSession::Host( const std::string &bindIp, int port, const std::string &serverPassword, const SessionConfig &cfg, std::string &err ) {
	Leave(); ServerConfig sc; sc.password = serverPassword; sc.clock = clock_; SessionConfig hostCfg = cfg; hostCfg.password = serverPassword;   // the host joins its own room with the room's password too
	{ std::lock_guard<std::mutex> g( mu_ ); cfg_ = hostCfg; hosting_ = true; stop_ = false;
		server_ = std::make_unique<SyncServer>( sc, [this]( int id, const std::string &l ) { auto it = peers_.find( id ); if ( it != peers_.end() ) it->second.out->Push( l + "\r" ); },
			[this]( int id ) { auto it = peers_.find( id ); if ( it != peers_.end() ) { auto out = it->second.out; auto sock = it->second.sock; deadSocks_.push_back( sock ); std::thread( [out, sock] { std::this_thread::sleep_for( std::chrono::milliseconds( 150 ) ); sock->Close(); } ).detach(); } } ); }
	bool ok = listener_.Listen( bindIp, port, MakeAccept(), err );
	if ( !ok ) { std::lock_guard<std::mutex> g( mu_ ); server_.reset(); hosting_ = false; error_ = err; phase_ = SessionInfo::Failed; return false; }
	{ std::lock_guard<std::mutex> g( mu_ ); hostPort_ = listener_.Port(); hostIp_ = bindIp; }
	if ( !JoinInner( bindIp, listener_.Port(), hostCfg, err ) ) { listener_.Stop(); std::lock_guard<std::mutex> g( mu_ ); server_.reset(); hosting_ = false; return false; }
	{ std::lock_guard<std::mutex> g( mu_ ); hosting_ = true; } return true;
}
bool WatchSession::Rebind( const std::string &newIp, std::string &err ) {
	int oldPort, keepIdx = -1; std::vector<std::string> keepList; std::map<int, Peer> peers; { std::lock_guard<std::mutex> g( mu_ ); if ( !hosting_ || !server_ ) { err = "This PC is not hosting a watch room."; return false; } if ( hostIp_ == newIp && listener_.Port() == hostPort_ ) return true; oldPort = hostPort_; peers = peers_; if ( client_ ) { auto sn = client_->Snapshot(); keepList = sn.playlist; keepIdx = sn.playlistIndex; } }
	{ std::shared_ptr<LineSocket> mine; { std::lock_guard<std::mutex> g( mu_ ); mine = sock_; if ( mine ) deadSocks_.push_back( mine ); sock_.reset(); sockOut_.reset(); } if ( mine ) mine->Close(); }   // our own connection: detached first, so its closing is not taken for "the room server stopped"
	listener_.Stop(); for ( auto &p : peers ) p.second.sock->Close();   // every connection came in over the old address: they are dead or about to be; the others rejoin from the next invitation
	{ std::lock_guard<std::mutex> g( mu_ ); for ( auto &p : peers ) { if ( server_ ) server_->Disconnect( p.first ); peers_.erase( p.first ); } }   // Close() does not report back, so the room forgets these connections here: no ghost of us or of a guest when they come back
	std::string e1; bool ok = listener_.Listen( newIp, oldPort, MakeAccept(), e1 ); if ( !ok ) ok = listener_.Listen( newIp, 0, MakeAccept(), err );   // the same port if it is free (invitations stay valid), else any
	auto dead = [this]( const std::string &why ) { std::unique_ptr<SyncClient> cl; { std::lock_guard<std::mutex> g( mu_ ); error_ = why; phase_ = SessionInfo::Failed; wantConnected_ = false; hosting_ = false; server_.reset(); cl = std::move( client_ ); if ( cl ) cl->SetPlayer( nullptr ); } cl.reset(); Changed(); };   // the room cannot be served any more: say so, keep the player open
	if ( !ok ) { dead( err ); return false; }
	{ std::lock_guard<std::mutex> g( mu_ ); hostPort_ = listener_.Port(); hostIp_ = newIp; host_ = newIp; port_ = hostPort_; wantConnected_ = true; retries_ = 0; error_.clear(); phase_ = SessionInfo::Connecting; }
	if ( !StartClientTo( newIp, listener_.Port(), err ) ) { dead( err ); return false; }
	if ( !keepList.empty() ) {   // a room with nobody in it is deleted by the server: put the playlist back as soon as we are in again (position and pause state restart, as in any new room)
		for ( int i = 0; i < 100; i++ ) { { std::lock_guard<std::mutex> g( mu_ ); if ( client_ && client_->Snapshot().connected ) { client_->SetPlaylist( keepList ); if ( keepIdx >= 0 ) client_->SetPlaylistIndex( keepIdx ); break; } } std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) ); } }
	Changed(); return true;
}
bool WatchSession::Retarget( const std::string &host, int port, std::string &err ) {
	{ std::lock_guard<std::mutex> g( mu_ ); if ( hosting_ || !active_.load() ) { err = "This PC is not a guest in a watch room."; return false; } host_ = host; port_ = port; wantConnected_ = true; retries_ = 0; error_.clear(); phase_ = SessionInfo::Connecting; }
	if ( !StartClientTo( host, port, err ) ) { ConnectionLost(); return false; }   // not reachable yet: the normal retry loop keeps trying
	Changed(); return true;
}
void WatchSession::Leave() {
	std::shared_ptr<LineSocket> s; std::unique_ptr<SyncClient> c; { std::lock_guard<std::mutex> g( mu_ ); wantConnected_ = false; s = sock_; }
	if ( s ) s->Close();
	if ( active_.load() ) { stop_ = true; if ( loop_.joinable() && loop_.get_id() != std::this_thread::get_id() ) loop_.join(); active_ = false; }
	listener_.Stop(); if ( scanTh_.joinable() ) scanTh_.join(); scanning_ = false; std::map<int, Peer> peers; std::unique_ptr<SyncServer> srv;
	{ std::lock_guard<std::mutex> g( mu_ ); peers.swap( peers_ ); srv = std::move( server_ ); c = std::move( client_ ); if ( c ) c->SetPlayer( nullptr ); sock_.reset(); sockOut_.reset(); deadSocks_.clear(); hosting_ = false; hostPort_ = 0; phase_ = SessionInfo::Idle; }
	for ( auto &p : peers ) p.second.sock->Close(); peers.clear(); srv.reset(); c.reset(); Changed();
}
// ---------------------------------------------------------------- player
void WatchSession::AdoptPlayer( LaunchResult &&r ) {
	{ std::lock_guard<std::mutex> g( mu_ ); if ( player_ ) graveyard_.push_back( std::move( player_ ) ); player_ = std::move( r.player ); proc_ = r.process; weStarted_ = r.process != nullptr; playerText_ = r.describe; playerGone_ = false; if ( client_ ) client_->SetPlayer( player_.get() ); }
	Changed();
}
bool WatchSession::StartPlayer( const PlayerChoice &c, const std::string &file, std::string &err ) { ClosePlayer( false ); LaunchResult r = LaunchPlayer( c, file, MakeEvents() ); if ( !r.player ) { err = r.error; return false; } { std::lock_guard<std::mutex> g( mu_ ); preferred_ = c; hasPreferred_ = true; } AdoptPlayer( std::move( r ) ); return true; }
bool WatchSession::AttachPlayer( const std::string &ipc, std::string &err ) { ClosePlayer( false ); LaunchResult r = AttachMpv( ipc, MakeEvents() ); if ( !r.player ) { err = r.error; return false; } AdoptPlayer( std::move( r ) ); return true; }
void WatchSession::ClosePlayer( bool closeIt ) {
	std::unique_ptr<LivePlayer> p; std::shared_ptr<Process> proc; bool ours; { std::lock_guard<std::mutex> g( mu_ ); if ( client_ ) client_->SetPlayer( nullptr ); p = std::move( player_ ); proc = proc_; ours = weStarted_; proc_.reset(); weStarted_ = false; playerText_.clear(); playerGone_ = false;
		for ( auto &x : graveyard_ ) x.reset(); graveyard_.clear(); }
	if ( p && closeIt && ours ) { p->Quit(); std::this_thread::sleep_for( std::chrono::milliseconds( 200 ) ); }
	if ( p ) p->Detach(); p.reset(); if ( closeIt && ours && proc ) { for ( int i = 0; i < 20 && proc->Running(); i++ ) std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) ); if ( proc->Running() ) proc->Kill(); } Changed();
}
void WatchSession::OpenFile( const std::string &path ) {
	{ std::lock_guard<std::mutex> g( mu_ ); if ( player_ ) { player_->OpenFile( path ); return; } }
	PlayerChoice c; { std::lock_guard<std::mutex> g( mu_ ); if ( hasPreferred_ ) c = preferred_; else { auto all = DetectPlayers(); if ( all.empty() ) { error_ = "No video player found. Install mpv or VLC, or pick your player."; Changed(); return; } c = all[0]; } }
	std::string err; if ( !StartPlayer( c, path, err ) ) { std::lock_guard<std::mutex> g( mu_ ); error_ = err; Changed(); }
}
void WatchSession::ControlPause( bool p ) { std::lock_guard<std::mutex> g( mu_ ); if ( player_ ) player_->SetPaused( p ); }
void WatchSession::ControlSeek( double s ) { std::lock_guard<std::mutex> g( mu_ ); if ( player_ ) player_->SetPosition( s < 0 ? 0 : s ); }
// ---------------------------------------------------------------- the window's commands
void WatchSession::SetReady( bool r ) { std::lock_guard<std::mutex> g( mu_ ); if ( client_ ) client_->SetReady( r ); }
void WatchSession::SendChat( const std::string &t ) { std::lock_guard<std::mutex> g( mu_ ); if ( client_ ) client_->SendChat( t ); }
void WatchSession::SetPlaylist( const std::vector<std::string> &f ) { std::lock_guard<std::mutex> g( mu_ ); if ( client_ ) client_->SetPlaylist( f ); }
void WatchSession::SetPlaylistIndex( int i ) { std::lock_guard<std::mutex> g( mu_ ); if ( client_ ) client_->SetPlaylistIndex( i ); }
void WatchSession::SetOthersReady( const std::string &u, bool r ) { std::lock_guard<std::mutex> g( mu_ ); if ( client_ ) client_->SetOthersReady( u, r ); }
std::string WatchSession::ScanFor( const std::string &name, int budgetMs ) {
	std::vector<std::string> dirs; { std::lock_guard<std::mutex> g( findMu_ ); dirs = dirs_; } auto t0 = std::chrono::steady_clock::now();
	for ( auto &d : dirs ) { std::error_code ec; if ( !fs::is_directory( fs::u8path( d ), ec ) ) continue; size_t seen = 0;
		for ( fs::recursive_directory_iterator it( fs::u8path( d ), fs::directory_options::skip_permission_denied, ec ), end; !ec && it != end; it.increment( ec ) ) {
			if ( ++seen > 30000 || std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds( budgetMs ) ) break; if ( it.depth() > 5 ) it.disable_recursion_pending();
			std::error_code e2; if ( !it->is_regular_file( e2 ) ) continue; std::string fn = it->path().filename().u8string();
			if ( fn == name || SameFilename( fn, name ) ) { std::string p = it->path().u8string(); std::lock_guard<std::mutex> g( findMu_ ); found_[name] = p; return p; } } }
	return "";
}
std::string WatchSession::ResolveFile( const std::string &name ) {   // called by the client while it holds the session lock: only the quick lock here, a short bounded scan at most
	{ std::lock_guard<std::mutex> g( findMu_ ); auto it = found_.find( name ); if ( it != found_.end() && FileExists( it->second ) ) return it->second; }
	return ScanFor( name, 400 );
}
void WatchSession::Prescan( std::vector<std::string> names ) {   // when a playlist arrives, look for all its files in the background so switching is instant
	if ( scanning_.exchange( true ) ) return; if ( scanTh_.joinable() ) scanTh_.join();
	scanTh_ = std::thread( [this, names] { for ( auto &n : names ) { if ( stop_ ) break; bool have; { std::lock_guard<std::mutex> g( findMu_ ); have = found_.count( n ) != 0; } if ( !have ) ScanFor( n, 4000 ); } scanning_ = false; } );
}
void WatchSession::AddMediaDir( const std::string &d ) { std::lock_guard<std::mutex> g( findMu_ ); if ( std::find( dirs_.begin(), dirs_.end(), d ) == dirs_.end() ) dirs_.push_back( d ); found_.clear(); }
// ---------------------------------------------------------------- the clock
void WatchSession::TickOnce() {
	std::vector<std::unique_ptr<LivePlayer>> junk; std::vector<std::shared_ptr<LineSocket>> socks; bool retry = false; { std::lock_guard<std::mutex> g( mu_ );
		if ( server_ ) server_->Tick(); if ( client_ ) client_->Tick();
		if ( playerGone_ && player_ ) { if ( client_ ) client_->PlayerClosed(); junk.push_back( std::move( player_ ) ); proc_.reset(); weStarted_ = false; playerText_.clear(); playerGone_ = false; }
		junk.swap( graveyard_ ); if ( player_ == nullptr ) {} socks.swap( deadSocks_ );
		double now = clock_ ? clock_() : WallSeconds(); if ( wantConnected_ && phase_ == SessionInfo::Reconnecting && now >= nextRetry_ ) { retry = true; retries_++; nextRetry_ = now + cfg_.reconnectDelay; } }
	for ( auto &j : junk ) { if ( j ) j->Detach(); } junk.clear(); socks.clear();
	if ( retry ) { std::string err, host; int port; { std::lock_guard<std::mutex> g( mu_ ); host = host_; port = port_; } if ( StartClientTo( host, port, err ) ) { std::lock_guard<std::mutex> g( mu_ ); phase_ = SessionInfo::Connecting; } else { ConnectionLost(); } }
}
void WatchSession::Loop() { while ( !stop_ ) { TickOnce(); std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) ); } }
SessionInfo WatchSession::Info() {
	std::lock_guard<std::mutex> g( mu_ ); SessionInfo i; i.phase = phase_; i.error = error_; i.hosting = hosting_ && server_ != nullptr; i.port = hostPort_; i.address = hostIp_; i.playerRunning = player_ != nullptr && player_->Alive(); i.weStartedPlayer = weStarted_; i.playerText = playerText_; i.connections = (int)peers_.size();
	if ( client_ ) { i.snap = client_->Snapshot(); i.playerPos = client_->PlayerPosition(); i.playerPaused = client_->PlayerPaused(); if ( i.snap.connected && i.phase != SessionInfo::Hosting ) i.phase = SessionInfo::Connected; } if ( server_ ) i.serverUsers = server_->Users(); if ( i.hosting && i.snap.connected ) i.phase = SessionInfo::Connected;
	i.snap.playerAttached = player_ != nullptr; return i;
}
}

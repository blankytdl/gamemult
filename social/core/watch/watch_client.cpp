#include "watch_client.h"
#include "watch_io.h"
#include <algorithm>
#include <cmath>
namespace gl::social::core::watch {
SyncClient::SyncClient( ClientConfig cfg, IO io ) : cfg_( std::move( cfg ) ), io_( std::move( io ) ) { username_ = cfg_.username; room_ = cfg_.room; me_.name = username_; me_.room = room_; }
void SyncClient::SetPlayer( PlayerPort *p ) { player_ = p; if ( !p ) { speedChanged_ = false; } }
void SyncClient::DropWithError( const std::string &e ) { Emit( ClientEvent::Error, e ); logged_ = false; if ( io_.drop ) io_.drop(); }
// ---------------------------------------------------------------- positions as the room sees them
double SyncClient::GlobalPosition() const { if ( !lastGlobalUpdate_ ) return 0; return globalPosition_ + ( globalPaused_ ? 0 : Now() - lastGlobalUpdate_ ); }
bool SyncClient::GlobalPaused() const { return lastGlobalUpdate_ ? globalPaused_ : true; }
double SyncClient::PlayerPosition() const { if ( !lastPlayerUpdate_ ) return lastGlobalUpdate_ ? GlobalPosition() : 0; return playerPosition_ + ( playerPaused_ ? 0 : Now() - lastPlayerUpdate_ ); }
bool SyncClient::PlayerPaused() const { if ( !lastPlayerUpdate_ ) return lastGlobalUpdate_ ? GlobalPaused() : true; return playerPaused_; }
bool SyncClient::RecentlyRewound( double within ) const { double t = lastRewind_; if ( t && lastUpdatedFile_ && lastUpdatedFile_ > t ) t -= 4.5; return t != 0 && std::fabs( Now() - t ) < within; }
bool SyncClient::RecentlyAdvanced() const { return lastAdvance_ != 0 && Now() - lastAdvance_ < K::kAutoplayDelay + 5; }
bool SyncClient::IsPlayingMusic() const { return me_.hasFile && IsMusicFile( me_.file.name ); }
SyncClient::User *SyncClient::FindUser( const std::string &n ) { for ( auto &u : users_ ) if ( u.name == n ) return &u; return nullptr; }
const SyncClient::User *SyncClient::FindUser( const std::string &n ) const { for ( auto &u : users_ ) if ( u.name == n ) return &u; return nullptr; }
bool SyncClient::AllOtherUsersInRoomReady() const { for ( auto &u : users_ ) if ( u.room == me_.room && u.hasFile && u.ready == 0 ) return false; return true; }
int SyncClient::UsersInRoomCount() const { int n = 1; for ( auto &u : users_ ) if ( u.room == me_.room && u.hasFile && u.ready >= 0 ) n++; return n; }
// ---------------------------------------------------------------- connection
void SyncClient::Start() {
	logged_ = false; hadFirstState_ = false; hadFirstPlaylistIndex_ = false; clientIgnore_ = serverIgnore_ = 0; rtt_ = fd_ = avrRtt_ = 0; lastGlobalUpdate_ = 0; users_.clear(); getListOnLogon_ = true;
	HelloOut h; h.username = username_; h.passwordMd5 = cfg_.password.empty() ? "" : Md5Hex( cfg_.password ); h.room = room_;
	h.featuresJson = "{\"sharedPlaylists\":true,\"chat\":true,\"uiMode\":\"GUI\",\"featureList\":true,\"readiness\":true,\"managedRooms\":false,\"persistentRooms\":false,\"setOthersReadiness\":true}"; Send( MsgHello( h ) );
}
void SyncClient::OnTransportClosed() {
	bool was = logged_; logged_ = false; lastGlobalUpdate_ = 0; users_.clear(); if ( speedChanged_ && player_ ) { player_->SetSpeed( 1.0 ); speedChanged_ = false; } if ( was ) Emit( ClientEvent::Disconnected, "Disconnected from the watch session." );
}
void SyncClient::OnLine( const std::string &line ) {
	std::vector<Parsed> msgs; std::string err; if ( !ParseLine( line, msgs, err ) ) { DropWithError( "The server sent something that is not Syncplay." ); return; }
	for ( auto &m : msgs ) {
		if ( m.cmd == "Hello" ) HandleHello( m.body ); else if ( m.cmd == "Set" ) HandleSet( m.body ); else if ( m.cmd == "List" ) HandleList( m.body ); else if ( m.cmd == "State" ) HandleState( m.body );
		else if ( m.cmd == "Chat" ) HandleChat( m.body ); else if ( m.cmd == "Error" ) { std::string t = m.body.str( "message", "The server refused the connection." ); if ( t.find( "startTLS" ) != std::string::npos && !logged_ ) continue; DropWithError( t ); return; }
		else if ( m.cmd == "TLS" ) { /* we never ask for TLS; a server that offers it anyway is answered by simply carrying on in clear */ }
	}
}
void SyncClient::HandleHello( const Json &j ) {
	HelloIn h; if ( !HelloFromJson( j, h ) ) { DropWithError( "The server's Hello is malformed." ); return; }
	username_ = h.username; me_.name = h.username; room_ = h.room; me_.room = h.room; serverVersion_ = h.version; serverFeatures_ = h.features; logged_ = true; lastConnect_ = Now();
	if ( !h.motd.empty() ) Emit( ClientEvent::Message, h.motd ); Emit( ClientEvent::Connected, "Connected to room " + room_ ); SendFile();
	if ( cfg_.readyAtStart ) Send( MsgSetReady( true, false ) ); Send( MsgList() );
}
void SyncClient::SetUser( const Json &users ) {
	if ( users.type != Json::Obj ) return;
	for ( auto &kv : users.o ) { const std::string &name = kv.first; const Json &s = kv.second; std::string room; if ( auto *r = s.get( "room" ) ) room = r->str( "name" ); FileInfo f; bool hasFile = false; if ( auto *fj = s.get( "file" ) ) hasFile = FileFromJson( *fj, f );
		const Json *ev = s.get( "event" );
		if ( ev && ev->get( "left" ) ) { if ( name == username_ ) continue; User *u = FindUser( name ); bool inRoom = u && u->room == me_.room; if ( inRoom ) { lastLeft_ = Now(); lastLeftUser_ = name; if ( cfg_.pauseOnLeave && me_.hasFile ) { SetPausedLocal( true ); lastPausedOnLeave_ = Now(); } Info( name + " has left" ); }
			users_.erase( std::remove_if( users_.begin(), users_.end(), [&]( const User &x ) { return x.name == name; } ), users_.end() ); Emit( ClientEvent::Users ); continue; }
		if ( name == username_ ) { if ( !room.empty() ) { me_.room = room; room_ = room; } continue; }
		User *u = FindUser( name ); bool joined = ev && ev->get( "joined" );
		if ( !u ) { users_.push_back( User() ); u = &users_.back(); u->name = name; if ( joined && room == me_.room ) Info( name + " has joined the room" ); }
		else if ( !room.empty() && room != u->room && room == me_.room ) Info( name + " has moved to this room" ); if ( !room.empty() ) u->room = room;
		if ( hasFile ) { bool changed = !u->hasFile || !SameFile( u->file, f ); u->hasFile = true; u->file = f; if ( changed && u->room == me_.room ) Info( name + " is playing '" + f.name + "' (" + FormatTime( f.duration ) + ")" ); }
		Emit( ClientEvent::Users ); }
}
void SyncClient::HandleSet( const Json &set ) {
	if ( set.type != Json::Obj ) return;
	for ( auto &kv : set.o ) { const std::string &cmd = kv.first; const Json &v = kv.second;
		if ( cmd == "room" ) { room_ = v.str( "name", room_ ); me_.room = room_; Emit( ClientEvent::Users ); }
		else if ( cmd == "user" ) SetUser( v );
		else if ( cmd == "ready" ) { std::string u = v.str( "username" ); const Json *r = v.get( "isReady" ); int ready = r && r->type == Json::Bool ? ( r->b ? 1 : 0 ) : -1; std::string by = v.str( "setBy" );
			if ( u == username_ ) me_.ready = ready; else if ( User *x = FindUser( u ) ) x->ready = ready; else { users_.push_back( User() ); users_.back().name = u; users_.back().room = me_.room; users_.back().ready = ready; }
			if ( !by.empty() && by != u ) Info( u + ( ready == 1 ? " was set as ready by " : " was set as not ready by " ) + by ); Emit( ClientEvent::Ready, u ); Emit( ClientEvent::Users ); }
		else if ( cmd == "playlistIndex" ) { const Json *i = v.get( "index" ); if ( !i || i->type != Json::Num ) continue; bool reset = hadFirstPlaylistIndex_; hadFirstPlaylistIndex_ = true; ChangeToPlaylistIndex( (int)i->n, v.str( "user" ), reset ); }
		else if ( cmd == "playlistChange" ) { const Json *f = v.get( "files" ); if ( !f || f->type != Json::Arr ) continue; playlist_.clear(); for ( auto &e : f->a ) if ( e.type == Json::Str ) playlist_.push_back( e.s ); Emit( ClientEvent::Playlist, "", v.str( "user" ) ); } }
}
void SyncClient::HandleList( const Json &list ) {
	if ( list.type != Json::Obj ) return; users_.clear();
	for ( auto &room : list.o ) for ( auto &u : room.second.o ) { const std::string &name = u.first; const Json &d = u.second; User x; x.name = name; x.room = room.first; if ( auto *f = d.get( "file" ) ) x.hasFile = FileFromJson( *f, x.file ); if ( auto *r = d.get( "isReady" ) ) x.ready = r->type == Json::Bool ? ( r->b ? 1 : 0 ) : -1;
		if ( name == username_ ) { me_.ready = x.ready; me_.room = room.first; continue; } users_.push_back( x ); }
	Emit( ClientEvent::Users );
}
void SyncClient::HandleChat( const Json &j ) { std::string u = j.str( "username" ), m = j.str( "message" ); if ( m.empty() ) return; Emit( ClientEvent::Chat, m, u ); if ( cfg_.osdNotifications && player_ ) player_->ShowOsd( "<" + u + "> " + m, 4000 ); }
// ---------------------------------------------------------------- State (the heart)
void SyncClient::HandleState( const Json &st ) {
	hadFirstState_ = true; double position = 0, messageAge = 0, latency = 0; bool paused = false, hasPlay = false, doSeek = false; std::string setBy;
	if ( auto *ig = st.get( "ignoringOnTheFly" ) ) { if ( auto *s = ig->get( "server" ) ) { serverIgnore_ = (int)s->n; clientIgnore_ = 0; } else if ( auto *c = ig->get( "client" ) ) { if ( (int)c->n == clientIgnore_ ) clientIgnore_ = 0; } }
	if ( auto *ps = st.get( "playstate" ) ) { if ( ps->type == Json::Obj ) { const Json *p = ps->get( "paused" ); if ( p && p->type == Json::Bool ) { hasPlay = true; paused = p->b; } position = ps->num( "position", 0 ); const Json *d = ps->get( "doSeek" ); doSeek = d && d->type == Json::Bool && d->b; setBy = ps->str( "setBy" ); } }
	if ( auto *pg = st.get( "ping" ) ) { if ( pg->type == Json::Obj ) { latency = pg->num( "latencyCalculation", 0 ); double stamp = pg->num( "clientLatencyCalculation", 0 ), senderRtt = pg->num( "serverRtt", 0 );
		if ( stamp != 0 ) { rtt_ = Now() - stamp; if ( rtt_ >= 0 && senderRtt >= 0 ) { if ( avrRtt_ == 0 ) avrRtt_ = rtt_; avrRtt_ = avrRtt_ * K::kPingWeight + rtt_ * ( 1 - K::kPingWeight ); fd_ = senderRtt < rtt_ ? avrRtt_ / 2 + ( rtt_ - senderRtt ) : avrRtt_ / 2; } } messageAge = fd_; } }
	if ( hasPlay && !clientIgnore_ ) UpdateGlobalState( position, paused, doSeek, setBy, messageAge );
	double lp; bool lpaused, lseek, change; bool has = LocalState( lp, lpaused, lseek, change ); SendState( lp, lpaused, lseek, latency, change, has );
}
bool SyncClient::LocalState( double &position, bool &paused, bool &doSeek, bool &stateChange ) {
	paused = PlayerPaused(); position = cfg_.dontSlowDownWithMe ? GlobalPosition() : PlayerPosition(); bool seeked; DeterminePlayerStateChange( paused, position, stateChange, seeked ); doSeek = seeked; return lastGlobalUpdate_ != 0;
}
void SyncClient::SendState( double position, bool paused, bool doSeek, double latencyCalc, bool stateChange, bool hasLocal ) {
	StateOut s; bool clientIgnoreNotSet = clientIgnore_ == 0 || serverIgnore_ != 0; if ( clientIgnoreNotSet && hasLocal ) { s.hasPlay = true; s.position = position; s.paused = paused; s.doSeek = doSeek; }
	s.latencyCalc = latencyCalc; s.clientLatencyCalc = Now(); s.clientRtt = rtt_; if ( stateChange ) clientIgnore_++; s.ignoreServer = serverIgnore_; s.ignoreClient = clientIgnore_; if ( serverIgnore_ ) serverIgnore_ = 0; Send( MsgStateClient( s ) );
}
void SyncClient::DeterminePlayerStateChange( bool paused, double position, bool &pauseChange, bool &seeked ) {
	pauseChange = PlayerPaused() != paused && GlobalPaused() != paused; double pd = std::fabs( PlayerPosition() - position ), gd = std::fabs( GlobalPosition() - position ); seeked = pd > K::kSeekThreshold && gd > K::kSeekThreshold;
}
void SyncClient::UpdateGlobalState( double position, bool paused, bool doSeek, const std::string &setBy, double messageAge ) {
	if ( getListOnLogon_ ) { getListOnLogon_ = false; Send( MsgList() ); }
	if ( !paused ) position += messageAge;
	if ( player_ ) { bool changed = ChangePlayerStateAccordingToGlobalState( position, paused, doSeek, setBy ); if ( changed ) player_->AskStatus(); }
	lastSetBy_ = setBy; Emit( ClientEvent::State );
}
bool SyncClient::ChangePlayerStateAccordingToGlobalState( double position, bool paused, bool doSeek, const std::string &setBy ) {
	bool made = false; bool pauseChanged = paused != GlobalPaused() || paused != PlayerPaused(); double diff = PlayerPosition() - position;
	if ( lastGlobalUpdate_ == 0 && me_.hasFile ) { SetPositionLocal( position ); CmdPaused( paused ); made = true; }
	globalPaused_ = paused; globalPosition_ = position; lastGlobalUpdate_ = Now();
	if ( doSeek ) { if ( username_ != setBy ) { playerPositionBeforeSeek_ = PlayerPosition(); SetPositionLocal( position ); made = true; } Info( setBy + " jumped from " + FormatTime( playerPositionBeforeSeek_ ) + " to " + FormatTime( position ) ); }
	if ( diff > cfg_.rewindThreshold && !doSeek && cfg_.rewindOnDesync ) { if ( username_ != setBy ) { SetPositionLocal( position ); Info( "Rewinded due to time difference with " + setBy ); made = true; } }
	if ( cfg_.fastforwardOnDesync && cfg_.dontSlowDownWithMe ) {
		if ( diff < -K::kFastforwardBehind && !doSeek ) { if ( behindFirst_ == 0 ) behindFirst_ = Now(); else { double behind = Now() - behindFirst_; if ( behind > cfg_.fastforwardThreshold - K::kFastforwardBehind && diff < -cfg_.fastforwardThreshold ) { if ( username_ != setBy ) { SetPositionLocal( position + K::kFastforwardExtra ); Info( "Fast-forwarded due to time difference with " + setBy ); made = true; } behindFirst_ = Now() + K::kFastforwardReset; } } }
		else behindFirst_ = 0;
	}
	if ( player_->SpeedSupported() && !doSeek && !paused && cfg_.slowOnDesync ) {
		if ( cfg_.slowdownThreshold < diff && !speedChanged_ ) { if ( username_ != setBy ) { player_->SetSpeed( K::kSlowdownRate ); speedChanged_ = true; Info( "Slowing down to rewind due to time difference with " + setBy ); made = true; } }
		else if ( speedChanged_ && diff < K::kSlowdownReset ) { player_->SetSpeed( 1.0 ); speedChanged_ = false; Info( "Reverting speed back to normal" ); made = true; }
	}
	if ( !paused && pauseChanged ) { CmdPaused( false ); Info( setBy + " unpaused" ); made = true; }
	else if ( paused && pauseChanged ) {
		if ( username_ != setBy ) SetPositionLocal( GlobalPosition() ); CmdPaused( true ); made = true;
		if ( lastLeft_ && Now() - lastLeft_ < 3.0 ) Info( lastLeftUser_ + " left, so " + setBy + " paused" ); else Info( setBy + " paused at " + FormatTime( GlobalPosition() ) );
	}
	return made;
}
// ---------------------------------------------------------------- the player's side
void SyncClient::CmdPaused( bool paused ) { if ( !player_ ) return; player_->SetPaused( paused ); if ( lastGlobalUpdate_ ) { playerPaused_ = paused; lastPlayerUpdate_ = Now(); } }   // what we just told the player is what it is doing as far as the room is concerned (a status reply already on its way is older and is dropped by the adapter)
void SyncClient::CmdPosition( double position ) { if ( !player_ ) return; player_->SetPosition( position ); if ( lastGlobalUpdate_ ) { playerPosition_ = position; lastPlayerUpdate_ = Now(); } }
void SyncClient::SetPositionLocal( double position ) {
	if ( lastPlayerUpdate_ ) lastPlayerUpdate_ = Now(); if ( lastRewind_ != 0 && std::fabs( Now() - lastRewind_ ) < 1.0 && position > 5 ) return;
	position += cfg_.userOffset; if ( player_ && me_.hasFile ) { if ( position < 0 ) { position = 0; SendState( PlayerPosition(), PlayerPaused(), true, 0, true, true ); } CmdPosition( position ); }
}
void SyncClient::SetPausedLocal( bool paused ) { if ( player_ && me_.hasFile ) { CmdPaused( paused ); } }
void SyncClient::RewindFile() { SetPositionLocal( 0 ); }
void SyncClient::PlayerStatus( bool paused, double position ) {
	position -= cfg_.userOffset; bool pauseChange, seeked; DeterminePlayerStateChange( paused, position, pauseChange, seeked ); playerPosition_ = position; playerPaused_ = paused;
	double len = me_.hasFile ? me_.file.duration : 0; bool readiness = serverFeatures_.get( "readiness" ) && serverFeatures_.get( "readiness" )->type == Json::Bool && serverFeatures_.get( "readiness" )->b;
	if ( pauseChange && paused && len > K::kPlaylistNextMinLength && std::fabs( position - len ) < K::kPlaylistNextFromEnd ) AdvancePlaylistCheck();
	else if ( pauseChange && readiness ) { if ( len == 0 || len == -1 || !( std::fabs( position - len ) < K::kPlaylistNextFromEnd ) ) pauseChange = ToggleReady( pauseChange, paused ); }
	if ( lastGlobalUpdate_ ) { lastPlayerUpdate_ = Now();
		if ( ( pauseChange || seeked ) && logged_ ) {
			if ( RecentlyRewound() || RecentlyAdvanced() ) { SendState( globalPosition_, PlayerPaused(), false, 0, true, true ); return; }
			SendState( PlayerPosition(), PlayerPaused(), seeked, 0, true, true ); } }
}
bool SyncClient::InstaplayConditionsMet() const {
	if ( IsPlayingMusic() ) return true; if ( me_.ready == 1 || cfg_.unpauseAction == UnpauseAction::Always ) return true;
	if ( cfg_.unpauseAction == UnpauseAction::IfOthersReady && AllOtherUsersInRoomReady() ) return true;
	if ( cfg_.unpauseAction == UnpauseAction::IfMinUsersReady && AllOtherUsersInRoomReady() && cfg_.minUsersToAutoplay > 0 && UsersInRoomCount() >= cfg_.minUsersToAutoplay ) return true; return false;
}
void SyncClient::ToggleReadyNow( bool manual ) { Send( MsgSetReady( me_.ready != 1, manual ) ); }
void SyncClient::ChangeReadyState( bool ready, bool manual ) { bool cur = me_.ready == 1; if ( ready != cur ) ToggleReadyNow( manual ); }
bool SyncClient::ToggleReady( bool pauseChange, bool paused ) {
	if ( IsPlayingMusic() && RecentlyAdvanced() ) { CmdPaused( paused ); playerPaused_ = paused; }
	else if ( RecentlyRewound() && globalPaused_ && !RecentlyAdvanced() ) { CmdPaused( globalPaused_ ); playerPaused_ = globalPaused_; pauseChange = false; }
	else if ( !paused && !InstaplayConditionsMet() ) { paused = true; CmdPaused( true ); playerPaused_ = true; ChangeReadyState( true, true ); pauseChange = false; Info( "You are ready: the video starts when everyone is ready" ); }
	else { if ( lastPausedOnLeave_ != 0 && Now() - lastPausedOnLeave_ < K::kLastPausedDiff ) lastPausedOnLeave_ = 0; else ChangeReadyState( !PlayerPaused(), false ); }
	return pauseChange;
}
void SyncClient::SendFile() { if ( logged_ && me_.hasFile ) { Send( MsgSetFile( me_.file ) ); Send( MsgList() ); } }
void SyncClient::PlayerFile( const std::string &name, double duration, const std::string &path, long long size ) {
	if ( path.empty() ) return; lastUpdatedFile_ = Now(); std::string n = IsUrl( path ) ? path : name; me_.hasFile = true; me_.file.name = n; me_.file.duration = duration; me_.file.size = FileSize(); me_.file.size.n = IsUrl( path ) ? 0 : size; meFilePath_ = path; SendFile(); Emit( ClientEvent::Users );
	for ( size_t i = 0; i < playlist_.size(); i++ ) if ( SameFilename( playlist_[i], n ) ) { if ( (int)i != playlistIndex_ && logged_ ) { playlistIndex_ = (int)i; Send( MsgSetPlaylistIndex( (int)i ) ); } break; }
	if ( pendingRewind_ ) { pendingRewind_ = false; lastRewind_ = Now(); CmdPosition( 0 ); CmdPaused( true ); SendState( 0, true, true, 0, true, lastGlobalUpdate_ != 0 ); }
}
void SyncClient::PlayerEof() { if ( me_.hasFile && playerPosition_ > 0 ) me_.file.duration = playerPosition_; }
void SyncClient::PlayerClosed() { player_ = nullptr; me_.hasFile = false; lastPlayerUpdate_ = 0; speedChanged_ = false; Emit( ClientEvent::Users ); }
void SyncClient::AdvancePlaylistCheck() { if ( playlistIndex_ >= 0 && playlistIndex_ + 1 < (int)playlist_.size() ) { lastAdvance_ = Now(); SetPlaylistIndex( playlistIndex_ + 1 ); } }
void SyncClient::ChangeToPlaylistIndex( int index, const std::string &by, bool resetPosition ) {
	if ( index < 0 || index >= (int)playlist_.size() ) { playlistIndex_ = index; Emit( ClientEvent::Playlist, "", by ); return; }
	bool changed = index != playlistIndex_; playlistIndex_ = index; Emit( ClientEvent::Playlist, "", by ); if ( !changed && !resetPosition ) return; if ( !player_ ) return;
	if ( me_.hasFile && SameFilename( me_.file.name, playlist_[index] ) ) { if ( resetPosition && by != username_ ) { lastRewind_ = Now(); RewindFile(); } return; }
	std::string path = IsUrl( playlist_[index] ) ? playlist_[index] : ( io_.resolveFile ? io_.resolveFile( playlist_[index] ) : std::string() );
	if ( path.empty() ) { Emit( ClientEvent::Warning, "Cannot find '" + playlist_[index] + "' in your media folders." ); return; }
	pendingRewind_ = resetPosition; player_->OpenFile( path );
}
// ---------------------------------------------------------------- from the window
void SyncClient::SetReady( bool ready ) { if ( logged_ ) Send( MsgSetReady( ready, true ) ); }
void SyncClient::SetOthersReady( const std::string &user, bool ready ) { if ( logged_ ) Send( MsgSetReady( ready, true, user ) ); }
void SyncClient::SendChat( const std::string &text ) { std::string t = TruncateChars( text, K::kMaxChat ); if ( logged_ && !t.empty() ) Send( MsgChat( t ) ); }
void SyncClient::SetPlaylist( const std::vector<std::string> &files ) { if ( logged_ ) Send( MsgSetPlaylist( files ) ); }
void SyncClient::SetPlaylistIndex( int index ) { if ( logged_ ) Send( MsgSetPlaylistIndex( index ) ); }
void SyncClient::SwitchRoom( const std::string &room ) { if ( logged_ ) { Send( MsgSetRoom( room ) ); getListOnLogon_ = true; hadFirstPlaylistIndex_ = false; Send( MsgList() ); } }
void SyncClient::RequestUserList() { if ( logged_ ) Send( MsgList() ); }
void SyncClient::Tick() {
	if ( player_ ) player_->AskStatus();
	if ( lastGlobalUpdate_ && logged_ && Now() - lastGlobalUpdate_ > K::kProtocolTimeout ) { lastGlobalUpdate_ = 0; DropWithError( "The watch session stopped answering." ); }
}
ClientSnapshot SyncClient::Snapshot() const {
	ClientSnapshot s; s.connected = logged_; s.playerAttached = player_ != nullptr; s.paused = GlobalPaused(); s.position = GlobalPosition(); s.username = username_; s.room = room_; s.setBy = lastSetBy_; s.serverVersion = serverVersion_; s.playlist = playlist_; s.playlistIndex = playlistIndex_;
	s.hasFile = me_.hasFile; s.file = me_.file; s.filePath = meFilePath_; s.ready = me_.ready; s.rttMs = rtt_ > 0 ? rtt_ * 1000 : -1; auto *rd = serverFeatures_.get( "readiness" ); s.readiness = rd && rd->type == Json::Bool && rd->b; auto *ch = serverFeatures_.get( "chat" ); s.chat = !ch || ( ch->type == Json::Bool && ch->b );
	UserRow me; me.name = username_; me.room = room_; me.me = true; me.inMyRoom = true; me.hasFile = me_.hasFile; me.file = me_.file; me.ready = me_.ready; s.users.push_back( me );
	for ( auto &u : users_ ) { UserRow r; r.name = u.name; r.room = u.room; r.inMyRoom = u.room == me_.room; r.hasFile = u.hasFile; r.file = u.file; r.ready = u.ready;
		if ( u.hasFile && me_.hasFile && r.inMyRoom ) { r.sameFile = SameFile( me_.file, u.file ); if ( !r.sameFile ) { if ( !SameFilename( me_.file.name, u.file.name ) ) r.differences += "name"; if ( !SameFilesize( me_.file.size, u.file.size ) ) r.differences += std::string( r.differences.empty() ? "" : ", " ) + "size"; if ( !SameDuration( me_.file.duration, u.file.duration ) ) r.differences += std::string( r.differences.empty() ? "" : ", " ) + "duration"; } }
		s.users.push_back( r ); }
	return s;
}
}

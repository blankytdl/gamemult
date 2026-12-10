#include "watch_server.h"
#include <algorithm>
#include <cmath>
namespace gl::social::core::watch {
namespace {
struct Ping {   // PingService: smoothed round trip and the one-way delay used to age a message
	double rtt = 0, fd = 0, avr = 0;
	void Receive( double stamp, double senderRtt, double now ) {
		if ( stamp == 0 ) return; rtt = now - stamp; if ( rtt < 0 || senderRtt < 0 ) return; if ( avr == 0 ) avr = rtt; avr = avr * K::kPingWeight + rtt * ( 1 - K::kPingWeight );
		fd = senderRtt < rtt ? avr / 2 + ( rtt - senderRtt ) : avr / 2;
	}
};
struct Room; struct Conn;
struct Watcher { Conn *c = nullptr; std::string name; Room *room = nullptr; bool hasFile = false; FileInfo file; int ready = -1; bool hasPos = false; double pos = 0, lastUpdatedOn = 0, nextState = 0; };
struct Room { std::string name; bool playing = false; std::string setBy; std::vector<std::string> playlist; int playlistIndex = -1; double lastUpdate = 0, position = 0; bool hasPosition = true; std::vector<Watcher *> watchers; };
struct Conn { int id = 0; bool logged = false; std::string version = "1.2.0"; Json features; Ping ping; double clatency = 0, clatencyArrival = 0; int serverIgnore = 0, clientIgnore = 0; Watcher *w = nullptr; bool dropped = false; };
bool VersionAtLeast( const std::string &v, const char *min ) {
	auto parse = []( const std::string &s ) { std::vector<int> o; size_t i = 0; while ( i <= s.size() ) { size_t j = s.find( '.', i ); if ( j == std::string::npos ) j = s.size(); o.push_back( atoi( s.substr( i, j - i ).c_str() ) ); i = j + 1; } return o; };
	return parse( v ) >= parse( min );
}
}
struct SyncServer::Impl {
	ServerConfig cfg; SendFn send; DropFn drop; std::string passwordMd5;
	std::map<int, std::unique_ptr<Conn>> conns; std::vector<std::unique_ptr<Watcher>> watchers; std::vector<std::unique_ptr<Room>> rooms;
	double Now() const { return cfg.clock ? cfg.clock() : WallSeconds(); }
	void Send( Conn &c, const std::string &line ) { if ( !c.dropped ) send( c.id, line ); }
	void DropWithError( Conn &c, const std::string &err ) { if ( c.dropped ) return; Send( c, MsgError( err ) ); c.dropped = true; drop( c.id ); Remove( c ); }
	std::string Features() const {
		return std::string( "{\"isolateRooms\":false,\"readiness\":" ) + JB( !cfg.disableReady ) + ",\"managedRooms\":false,\"persistentRooms\":false,\"chat\":" + JB( !cfg.disableChat ) + ",\"maxChatMessageLength\":" + std::to_string( cfg.maxChat )
			+ ",\"maxUsernameLength\":" + std::to_string( cfg.maxUsername ) + ",\"maxRoomNameLength\":" + std::to_string( K::kMaxRoomName ) + ",\"maxFilenameLength\":" + std::to_string( K::kMaxFilename ) + ",\"setOthersReadiness\":true}";
	}
	// ----- rooms and watchers
	Room *GetRoom( const std::string &name ) { for ( auto &r : rooms ) if ( r->name == name ) return r.get(); rooms.push_back( std::make_unique<Room>() ); rooms.back()->name = name; rooms.back()->lastUpdate = Now(); return rooms.back().get(); }
	static bool Lt( const Watcher *a, const Watcher *b ) { if ( !a->hasPos || !a->hasFile ) return false; if ( !b->hasPos || !b->hasFile ) return true; return a->pos < b->pos; }
	double WatcherPos( const Watcher &w, bool &has ) const { has = w.hasPos; if ( !w.hasPos ) return 0; return w.pos + ( w.room && w.room->playing ? Now() - w.lastUpdatedOn : 0 ); }
	double RoomPos( Room &r ) {
		double age = Now() - r.lastUpdate;
		if ( !r.watchers.empty() && age > 1 ) { Watcher *best = r.watchers[0]; for ( size_t i = 1; i < r.watchers.size(); i++ ) if ( Lt( r.watchers[i], best ) ) best = r.watchers[i]; r.setBy = best->name; bool has; double p = WatcherPos( *best, has ); r.hasPosition = has; r.position = p; r.lastUpdate = Now(); return has ? p : 0; }
		if ( r.hasPosition ) return r.position + ( r.playing ? age : 0 ); return 0;
	}
	void RoomSetPosition( Room &r, double p, const std::string &by ) { r.position = p; r.hasPosition = true; for ( auto *w : r.watchers ) { w->pos = p; w->hasPos = true; r.setBy = by; } }
	void RoomAdd( Room &r, Watcher &w ) { if ( !r.watchers.empty() ) { w.pos = RoomPos( r ); w.hasPos = true; } r.watchers.push_back( &w ); WatcherSetRoom( w, &r ); }
	void RoomRemove( Room &r, Watcher &w ) {
		auto it = std::find( r.watchers.begin(), r.watchers.end(), &w ); if ( it == r.watchers.end() ) return; r.watchers.erase( it ); w.room = nullptr;
		if ( r.watchers.empty() ) { r.position = 0; r.hasPosition = true; r.playlist.clear(); r.playlistIndex = -1; r.playing = false; r.setBy.clear(); }   // a room nobody is in is forgotten (Syncplay deletes it)
	}
	void DeleteRoomIfEmpty( Room *r ) { if ( !r || !r->watchers.empty() ) return; rooms.erase( std::remove_if( rooms.begin(), rooms.end(), [r]( const std::unique_ptr<Room> &p ) { return p.get() == r; } ), rooms.end() ); }
	void WatcherSetRoom( Watcher &w, Room *r ) { w.room = r; if ( r ) { w.nextState = Now() + K::kServerStateInterval; SendState( w, true, true ); } }
	template <class F> void Broadcast( F f ) { std::vector<Watcher *> all; for ( auto &r : rooms ) for ( auto *w : r->watchers ) all.push_back( w ); for ( auto *w : all ) f( *w ); }
	template <class F> void BroadcastRoom( Watcher &sender, F f ) { if ( !sender.room ) return; auto copy = sender.room->watchers; for ( auto *w : copy ) f( *w ); }
	// ----- what each watcher is sent
	void SendUserSetting( Watcher &to, const std::string &user, Room *room, const FileInfo *file, const char *event, const std::string &extra = "" ) { if ( room ) Send( *to.c, MsgSetUser( user, room->name, file, event, extra ) ); }
	void SendReady( Watcher &to, Watcher &about, bool manual, const std::string &setBy = "" ) { Send( *to.c, MsgSetReadyServer( about.name, cfg.disableReady ? -1 : about.ready, manual, setBy ) ); }
	void SendPlaylist( Watcher &to, const std::string &user, Room &r ) { Send( *to.c, MsgSetPlaylistServer( user, r.playlist ) ); }
	void SendPlaylistIndex( Watcher &to, const std::string &user, Room &r ) { Send( *to.c, MsgSetPlaylistIndexServer( user, r.playlistIndex ) ); }
	void SendChat( Watcher &to, const std::string &user, const std::string &text, const char *skipIfFeature = nullptr ) {
		if ( !VersionAtLeast( to.c->version, "1.5.0" ) ) return; if ( skipIfFeature ) { const Json *f = to.c->features.get( skipIfFeature ); if ( f && f->type == Json::Bool && f->b ) return; } Send( *to.c, MsgChatServer( user, text ) );
	}
	void SendList( Conn &c ) {
		std::vector<ListEntry> list; for ( auto &r : rooms ) for ( auto *w : r->watchers ) { ListEntry e; e.name = w->name; e.room = r->name; e.hasFile = w->hasFile; e.file = w->file; e.ready = cfg.disableReady ? -1 : w->ready; e.featuresJson = "{}"; list.push_back( e ); }
		Send( c, MsgListServer( list ) );
	}
	void SendState( Watcher &w, bool doSeek, bool forced ) {
		Room *r = w.room; if ( !r ) return; Conn &c = *w.c; double position = RoomPos( *r ); bool paused = !r->playing;
		if ( c.logged && !c.dropped ) {
			double now = Now(); double processing = c.clatencyArrival ? now - c.clatencyArrival : 0; StateOut s; s.hasPlay = true; s.position = position; s.paused = paused; s.doSeek = doSeek; s.setBy = r->setBy; s.hasSetBy = !r->setBy.empty();
			s.latencyCalc = now; s.serverRtt = c.ping.rtt; if ( c.clatency ) { s.hasClientPing = true; s.clientLatencyCalc = c.clatency + processing; c.clatency = 0; }
			if ( forced ) c.serverIgnore++; s.ignoreServer = c.serverIgnore; if ( c.clientIgnore ) { s.ignoreClient = c.clientIgnore; c.clientIgnore = 0; }
			if ( c.serverIgnore == 0 || forced ) Send( c, MsgStateServer( s ) );
		}
		if ( Now() - w.lastUpdatedOn > K::kProtocolTimeout ) { Conn *cc = w.c; RemoveWatcher( w ); if ( cc && !cc->dropped ) { cc->dropped = true; drop( cc->id ); } }
	}
	// ----- joining, leaving
	std::string FreeUsername( std::string name ) {
		name = TruncateChars( name, cfg.maxUsername ); std::vector<std::string> all; for ( auto &r : rooms ) for ( auto *w : r->watchers ) all.push_back( LowerAscii( w->name ) ); auto has = [&]( const std::string &n ) { return std::find( all.begin(), all.end(), LowerAscii( n ) ) != all.end(); };
		if ( has( name ) && !name.empty() && name.back() == '_' ) { while ( !name.empty() && name.back() == '_' ) name.pop_back(); if ( name.empty() ) name = "_"; } while ( has( name ) ) name += '_'; return name;
	}
	void AddWatcher( Conn &c, const std::string &username, const std::string &roomName ) {
		std::string room = TruncateChars( roomName, K::kMaxRoomName ); watchers.push_back( std::make_unique<Watcher>() ); Watcher &w = *watchers.back(); w.c = &c; c.w = &w; w.name = FreeUsername( username ); w.lastUpdatedOn = Now();
		SetWatcherRoom( w, room, true );
	}
	void SetWatcherRoom( Watcher &w, const std::string &roomName, bool asJoin ) {
		std::string name = TruncateChars( roomName, K::kMaxRoomName ); Room *old = w.room; if ( old ) { RoomRemove( *old, w ); DeleteRoomIfEmpty( old ); }
		Room *r = GetRoom( name ); RoomAdd( *r, w );
		if ( asJoin ) {   // everybody (in every room) hears about the newcomer; the newcomer is told about their own readiness first, like the reference server does
			Broadcast( [&]( Watcher &o ) { if ( &o != &w ) { std::string extra = ",\"version\":" + JQ( w.c->version ) + ",\"features\":" + ( w.c->features.type == Json::Obj ? FeaturesJson( w.c->features ) : std::string( "{}" ) ); SendUserSetting( o, w.name, w.room, nullptr, "joined", extra ); } } );
			BroadcastRoom( w, [&]( Watcher &o ) { SendReady( o, w, false ); } );
		} else {
			Broadcast( [&]( Watcher &o ) { SendUserSetting( o, w.name, w.room, nullptr, nullptr ); } ); BroadcastRoom( w, [&]( Watcher &o ) { SendReady( o, w, false ); } );
		}
		Room &rm = *w.room; SendPlaylist( w, rm.setBy, rm ); SendPlaylistIndex( w, rm.setBy, rm );
	}
	static std::string FeaturesJson( const Json &f ) { std::string o = "{"; bool first = true; for ( auto &kv : f.o ) { std::string v; if ( kv.second.type == Json::Bool ) v = JB( kv.second.b ); else if ( kv.second.type == Json::Num ) v = JN( kv.second.n ); else if ( kv.second.type == Json::Str ) v = JQ( kv.second.s ); else continue; o += ( first ? "" : "," ) + JQ( kv.first ) + ":" + v; first = false; } return o + "}"; }
	void RemoveWatcher( Watcher &w ) {
		Room *r = w.room; if ( r ) { Broadcast( [&]( Watcher &o ) { if ( &o != &w ) SendUserSetting( o, w.name, r, nullptr, "left" ); } ); RoomRemove( *r, w ); DeleteRoomIfEmpty( r ); }
		if ( w.c ) w.c->w = nullptr; watchers.erase( std::remove_if( watchers.begin(), watchers.end(), [&]( const std::unique_ptr<Watcher> &p ) { return p.get() == &w; } ), watchers.end() );   // w is gone after this line
	}
	void Remove( Conn &c ) { if ( c.w ) RemoveWatcher( *c.w ); }
	// ----- commands
	void OnHello( Conn &c, const Json &j ) {
		std::string user = j.str( "username" ), pass = j.str( "password" ), version = j.str( "version" ), room; if ( !j.str( "realversion" ).empty() ) version = j.str( "realversion" ); if ( auto *r = j.get( "room" ) ) room = r->str( "name" );
		auto trim = []( std::string s ) { size_t a = s.find_first_not_of( " \t\r\n" ), b = s.find_last_not_of( " \t\r\n" ); return a == std::string::npos ? std::string() : s.substr( a, b - a + 1 ); }; user = trim( user ); room = trim( room );
		if ( user.empty() || room.empty() || version.empty() ) { DropWithError( c, "Hello message has invalid format" ); return; }
		if ( !passwordMd5.empty() ) { if ( pass.empty() ) { DropWithError( c, "Password required" ); return; } if ( pass != passwordMd5 ) { DropWithError( c, "Wrong password supplied" ); return; } }
		c.version = version; if ( auto *f = j.get( "features" ) ) c.features = *f; AddWatcher( c, user, room ); c.logged = true;
		Send( c, MsgHelloServer( c.w->name, c.w->room->name, version, Features(), cfg.motd ) );
	}
	void OnSet( Conn &c, const Json &set ) {
		if ( set.type != Json::Obj ) return; Watcher *w = c.w; if ( !w ) return;
		for ( auto &kv : set.o ) { const std::string &cmd = kv.first; const Json &v = kv.second; if ( !c.w ) return;
			if ( cmd == "room" ) { SetWatcherRoom( *w, v.str( "name" ), false ); }
			else if ( cmd == "file" ) { FileInfo f; if ( FileFromJson( v, f ) ) { f.name = TruncateChars( f.name, K::kMaxFilename ); w->hasFile = true; w->file = f; Broadcast( [&]( Watcher &o ) { SendUserSetting( o, w->name, w->room, &w->file, nullptr ); } ); } }
			else if ( cmd == "ready" ) { const Json *r = v.get( "isReady" ); bool ready = r && r->type == Json::Bool && r->b; const Json *m = v.get( "manuallyInitiated" ); bool manual = m && m->type == Json::Bool && m->b; SetReady( *w, ready, manual, v.str( "username" ) ); }
			else if ( cmd == "playlistChange" ) { SetPlaylist( *w, v ); }
			else if ( cmd == "playlistIndex" ) { SetPlaylistIndex( *w, v ); }
			else if ( cmd == "features" ) { if ( v.type == Json::Obj ) c.features = v; } }
	}
	void SetReady( Watcher &w, bool ready, bool manual, const std::string &username ) {
		if ( !username.empty() && username != w.name ) {
			for ( auto *o : std::vector<Watcher *>( w.room->watchers ) ) if ( o->name == username ) { o->ready = ready ? 1 : 0; BroadcastRoom( w, [&]( Watcher &x ) { SendReady( x, *o, manual, w.name ); } );
				std::string msg = std::string( "I have set " ) + username + ( ready ? " as ready." : " as not ready." ); BroadcastRoom( w, [&]( Watcher &x ) { SendChat( x, w.name, msg, "setOthersReadiness" ); } ); }
		} else { w.ready = ready ? 1 : 0; BroadcastRoom( w, [&]( Watcher &x ) { SendReady( x, w, manual ); } ); }
	}
	void SetPlaylist( Watcher &w, const Json &v ) {
		std::vector<std::string> files; size_t chars = 0; bool ok = true; const Json *f = v.get( "files" ); if ( f && f->type == Json::Arr ) { for ( auto &e : f->a ) { if ( e.type != Json::Str ) { ok = false; break; } files.push_back( e.s ); chars += e.s.size(); } } else ok = false;
		if ( ok && files.size() <= K::kPlaylistMaxItems && chars <= K::kPlaylistMaxChars ) { w.room->playlist = files; BroadcastRoom( w, [&]( Watcher &x ) { SendPlaylist( x, w.name, *w.room ); } ); }
		else { SendPlaylist( w, w.room->name, *w.room ); SendPlaylistIndex( w, w.room->name, *w.room ); }
	}
	void SetPlaylistIndex( Watcher &w, const Json &v ) { const Json *i = v.get( "index" ); if ( !i || i->type != Json::Num ) return; w.room->playlistIndex = (int)i->n; BroadcastRoom( w, [&]( Watcher &x ) { SendPlaylistIndex( x, w.name, *w.room ); } ); }
	void OnChat( Watcher &w, const std::string &text ) { if ( cfg.disableChat ) return; std::string t = TruncateChars( text, cfg.maxChat ); BroadcastRoom( w, [&]( Watcher &x ) { SendChat( x, w.name, t ); } ); }
	void ForcePositionUpdate( Watcher &w, bool doSeek, bool watcherPaused ) {   // the room follows the one who paused / unpaused / seeked
		Room &r = *w.room; bool hp; double p = WatcherPos( w, hp ); RoomSetPosition( r, hp ? p : 0, w.name );
		BroadcastRoom( w, [&]( Watcher &x ) { SendStateTo( x, p, !r.playing, doSeek, w.name, true ); } ); ( void )watcherPaused;
	}
	void SendStateTo( Watcher &x, double position, bool paused, bool doSeek, const std::string &setBy, bool forced ) {
		Conn &c = *x.c; if ( !c.logged || c.dropped ) return; double now = Now(); double processing = c.clatencyArrival ? now - c.clatencyArrival : 0; StateOut s; s.hasPlay = true; s.position = position; s.paused = paused; s.doSeek = doSeek; s.setBy = setBy; s.hasSetBy = !setBy.empty();
		s.latencyCalc = now; s.serverRtt = c.ping.rtt; if ( c.clatency ) { s.hasClientPing = true; s.clientLatencyCalc = c.clatency + processing; c.clatency = 0; } if ( forced ) c.serverIgnore++; s.ignoreServer = c.serverIgnore; if ( c.clientIgnore ) { s.ignoreClient = c.clientIgnore; c.clientIgnore = 0; }
		if ( c.serverIgnore == 0 || forced ) Send( c, MsgStateServer( s ) );
	}
	void OnState( Conn &c, const Json &st ) {
		Watcher &w = *c.w; bool hasPos = false, hasPaused = false, paused = false, doSeek = false; double position = 0; double latency = 0;
		if ( auto *ig = st.get( "ignoringOnTheFly" ) ) { if ( auto *s = ig->get( "server" ) ) { if ( s->type == Json::Num && c.serverIgnore == (int)s->n ) c.serverIgnore = 0; } if ( auto *cl = ig->get( "client" ) ) { if ( cl->type == Json::Num ) c.clientIgnore = (int)cl->n; } }
		if ( auto *ps = st.get( "playstate" ) ) { if ( ps->type == Json::Obj ) { hasPos = true; position = ps->num( "position", 0 ); if ( auto *p = ps->get( "paused" ) ) { if ( p->type == Json::Bool ) { hasPaused = true; paused = p->b; } } if ( auto *d = ps->get( "doSeek" ) ) doSeek = d->type == Json::Bool && d->b; } }
		if ( auto *pg = st.get( "ping" ) ) { if ( pg->type == Json::Obj ) { latency = pg->num( "latencyCalculation", 0 ); double rtt = pg->num( "clientRtt", 0 ); c.clatency = pg->num( "clientLatencyCalculation", 0 ); c.clatencyArrival = Now(); c.ping.Receive( latency, rtt, Now() ); } }
		if ( c.serverIgnore == 0 ) UpdateState( w, hasPos, position, hasPaused, paused, doSeek, c.ping.fd );
	}
	void UpdateState( Watcher &w, bool hasPos, double position, bool hasPaused, bool paused, bool doSeek, double messageAge ) {
		Room &r = *w.room; bool pauseChanged = hasPaused && ( ( !r.playing && !paused ) || ( r.playing && paused ) ); w.lastUpdatedOn = Now();
		if ( pauseChanged ) { r.playing = !paused; r.setBy = w.name; }
		if ( hasPos ) { if ( hasPaused && !paused ) position += messageAge; w.pos = position; w.hasPos = true; }
		if ( doSeek || pauseChanged ) ForcePositionUpdate( w, doSeek, paused );
	}
	void OnLine( Conn &c, const std::string &line ) {
		if ( c.dropped ) return; std::vector<Parsed> msgs; std::string err; if ( !ParseLine( line, msgs, err ) ) { DropWithError( c, "Not a JSON message: " + TruncateChars( line, 60 ) ); return; }
		for ( auto &m : msgs ) { if ( c.dropped ) return;
			if ( m.cmd == "Hello" ) OnHello( c, m.body );
			else if ( m.cmd == "TLS" ) { const Json *q = m.body.get( "startTLS" ); if ( q && q->type == Json::Str && q->s.find( "send" ) != std::string::npos ) Send( c, MsgTlsAnswer( false ) ); }
			else if ( m.cmd == "Error" ) { DropWithError( c, m.body.str( "message", "error" ) ); }
			else if ( m.cmd == "Set" || m.cmd == "State" || m.cmd == "Chat" || m.cmd == "List" ) {
				if ( !c.logged || !c.w ) { DropWithError( c, "You must be logged in to do that" ); return; }
				if ( m.cmd == "Set" ) OnSet( c, m.body ); else if ( m.cmd == "State" ) OnState( c, m.body ); else if ( m.cmd == "Chat" ) { std::string t = m.body.type == Json::Str ? m.body.s : m.body.str( "message" ); if ( !t.empty() ) OnChat( *c.w, t ); } else SendList( c );
			} else DropWithError( c, "Unknown command: " + TruncateChars( m.cmd, 40 ) ); }
	}
};
SyncServer::SyncServer( ServerConfig cfg, SendFn send, DropFn drop ) : d_( new Impl ) { d_->cfg = std::move( cfg ); d_->send = std::move( send ); d_->drop = std::move( drop ); if ( !d_->cfg.password.empty() ) d_->passwordMd5 = Md5Hex( d_->cfg.password ); }
SyncServer::~SyncServer() = default;
void SyncServer::Connect( int conn ) { auto c = std::make_unique<Conn>(); c->id = conn; d_->conns[conn] = std::move( c ); }
void SyncServer::Line( int conn, const std::string &line ) { auto it = d_->conns.find( conn ); if ( it == d_->conns.end() ) return; if ( line.empty() ) return; d_->OnLine( *it->second, line ); }
void SyncServer::Disconnect( int conn ) { auto it = d_->conns.find( conn ); if ( it == d_->conns.end() ) return; it->second->dropped = true; d_->Remove( *it->second ); d_->conns.erase( it ); }
void SyncServer::Tick() {
	double now = d_->Now(); std::vector<Watcher *> due; for ( auto &w : d_->watchers ) if ( w->room && now >= w->nextState ) due.push_back( w.get() );
	for ( auto *w : due ) { bool alive = false; for ( auto &x : d_->watchers ) if ( x.get() == w ) alive = true; if ( !alive || !w->room ) continue; w->nextState = now + K::kServerStateInterval; d_->SendState( *w, false, false ); }
	for ( auto it = d_->conns.begin(); it != d_->conns.end(); ) { if ( it->second->dropped && !it->second->w ) it = d_->conns.erase( it ); else ++it; }
}
std::vector<ServerUser> SyncServer::Users() const {
	std::vector<ServerUser> o; for ( auto &r : d_->rooms ) for ( auto *w : r->watchers ) { ServerUser u; u.name = w->name; u.room = r->name; u.hasFile = w->hasFile; u.file = w->file; u.ready = w->ready; u.hasPosition = w->hasPos; u.position = w->pos; u.conn = w->c ? w->c->id : 0; o.push_back( u ); } return o;
}
std::vector<SyncServer::RoomView> SyncServer::Rooms() {
	std::vector<RoomView> o; for ( auto &r : d_->rooms ) { RoomView v; v.name = r->name; v.paused = !r->playing; v.position = d_->RoomPos( *r ); v.setBy = r->setBy; v.playlist = r->playlist; v.playlistIndex = r->playlistIndex; v.users = (int)r->watchers.size(); o.push_back( v ); } return o;
}
}

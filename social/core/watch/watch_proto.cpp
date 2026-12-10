#include "watch_proto.h"
namespace gl::social::core::watch {
bool ParseLine( const std::string &line, std::vector<Parsed> &out, std::string &err ) {
	out.clear(); Json j; if ( !ParseJson( line, j ) || j.type != Json::Obj ) { err = "not a JSON object"; return false; }
	for ( auto &kv : j.o ) out.push_back( { kv.first, kv.second } ); return true;
}
std::string FileJson( const FileInfo &f ) { return "{\"name\":" + JQ( f.name ) + ",\"duration\":" + JN( f.duration ) + ",\"size\":" + ( f.size.hashed.empty() ? JN( (double)f.size.n ) : JQ( f.size.hashed ) ) + "}"; }
bool FileFromJson( const Json &j, FileInfo &f ) {
	if ( j.type != Json::Obj ) return false; f = FileInfo(); f.name = j.str( "name" ); f.duration = j.num( "duration" );
	if ( auto *s = j.get( "size" ) ) { if ( s->type == Json::Num ) f.size.n = (int64_t)s->n; else if ( s->type == Json::Str ) f.size.hashed = s->s; } return !f.name.empty();
}
std::string MsgHello( const HelloOut &h ) {
	std::string s = "{\"Hello\":{\"username\":" + JQ( h.username ); if ( !h.passwordMd5.empty() ) s += ",\"password\":" + JQ( h.passwordMd5 );
	if ( !h.room.empty() ) s += ",\"room\":{\"name\":" + JQ( h.room ) + "}"; s += ",\"version\":\"1.2.255\",\"realversion\":" + JQ( kSyncplayVersion ) + ",\"features\":" + h.featuresJson + "}}"; return s;   // "1.2.255": so 1.2.x servers still accept us (as Syncplay itself does)
}
std::string MsgSetRoom( const std::string &room ) { return "{\"Set\":{\"room\":{\"name\":" + JQ( room ) + "}}}"; }
std::string MsgSetFile( const FileInfo &f ) { return "{\"Set\":{\"file\":" + FileJson( f ) + "}}"; }
std::string MsgSetReady( bool ready, bool manual, const std::string &forUser ) { return "{\"Set\":{\"ready\":{\"isReady\":" + JB( ready ) + ",\"manuallyInitiated\":" + JB( manual ) + ( forUser.empty() ? "" : ",\"username\":" + JQ( forUser ) ) + "}}}"; }
static std::string Files( const std::vector<std::string> &f ) { std::string s = "["; for ( size_t i = 0; i < f.size(); i++ ) s += ( i ? "," : "" ) + JQ( f[i] ); return s + "]"; }
std::string MsgSetPlaylist( const std::vector<std::string> &files ) { return "{\"Set\":{\"playlistChange\":{\"files\":" + Files( files ) + "}}}"; }
std::string MsgSetPlaylistIndex( int index ) { return "{\"Set\":{\"playlistIndex\":{\"index\":" + std::to_string( index ) + "}}}"; }
std::string MsgSetFeatures( const std::string &f ) { return "{\"Set\":{\"features\":" + f + "}}"; }
std::string MsgChat( const std::string &t ) { return "{\"Chat\":" + JQ( t ) + "}"; }
std::string MsgList() { return "{\"List\":null}"; }
std::string MsgError( const std::string &m ) { return "{\"Error\":{\"message\":" + JQ( m ) + "}}"; }
std::string MsgTlsStartRequest() { return "{\"TLS\":{\"startTLS\":\"send\"}}"; }
std::string MsgTlsAnswer( bool tls ) { return std::string( "{\"TLS\":{\"startTLS\":\"" ) + ( tls ? "true" : "false" ) + "\"}}"; }
static std::string Ignoring( const StateOut &s ) { if ( !s.ignoreServer && !s.ignoreClient ) return ""; std::string o = ",\"ignoringOnTheFly\":{"; bool first = true; if ( s.ignoreServer ) { o += "\"server\":" + std::to_string( s.ignoreServer ); first = false; } if ( s.ignoreClient ) o += std::string( first ? "" : "," ) + "\"client\":" + std::to_string( s.ignoreClient ); return o + "}"; }
std::string MsgStateClient( const StateOut &s ) {
	std::string o = "{\"State\":{"; if ( s.hasPlay ) o += "\"playstate\":{\"position\":" + JN( s.position ) + ",\"paused\":" + JB( s.paused ) + ( s.doSeek ? ",\"doSeek\":true" : "" ) + "},";
	o += "\"ping\":{"; if ( s.latencyCalc ) o += "\"latencyCalculation\":" + JN( s.latencyCalc ) + ","; o += "\"clientLatencyCalculation\":" + JN( s.clientLatencyCalc ) + ",\"clientRtt\":" + JN( s.clientRtt ) + "}"; return o + Ignoring( s ) + "}}";
}
std::string MsgStateServer( const StateOut &s ) {
	std::string o = "{\"State\":{\"ping\":{\"latencyCalculation\":" + JN( s.latencyCalc ) + ",\"serverRtt\":" + JN( s.serverRtt ); if ( s.hasClientPing ) o += ",\"clientLatencyCalculation\":" + JN( s.clientLatencyCalc ); o += "}";
	o += ",\"playstate\":{\"position\":" + JN( s.position ) + ",\"paused\":" + JB( s.paused ) + ",\"doSeek\":" + JB( s.doSeek ) + ",\"setBy\":" + ( s.hasSetBy ? JQ( s.setBy ) : std::string( "null" ) ) + "}"; return o + Ignoring( s ) + "}}";
}
bool HelloFromJson( const Json &j, HelloIn &h ) {
	if ( j.type != Json::Obj ) return false; h = HelloIn(); h.username = j.str( "username" ); h.version = j.str( "version" ); if ( !j.str( "realversion" ).empty() ) h.version = j.str( "realversion" ); h.motd = j.str( "motd" );
	if ( auto *r = j.get( "room" ) ) h.room = r->str( "name" ); if ( auto *f = j.get( "features" ) ) h.features = *f; return !h.username.empty() && !h.room.empty() && !h.version.empty();
}
std::string MsgHelloServer( const std::string &u, const std::string &room, const std::string &clientVersion, const std::string &features, const std::string &motd ) {
	return "{\"Hello\":{\"username\":" + JQ( u ) + ",\"room\":{\"name\":" + JQ( room ) + "},\"version\":" + JQ( clientVersion ) + ",\"realversion\":" + JQ( kSyncplayVersion ) + ",\"features\":" + features + ",\"motd\":" + JQ( motd ) + "}}";
}
std::string MsgSetUser( const std::string &user, const std::string &room, const FileInfo *file, const char *event, const std::string &extra ) {
	std::string o = "{\"Set\":{\"user\":{" + JQ( user ) + ":{\"room\":{\"name\":" + JQ( room ) + "}"; if ( file ) o += ",\"file\":" + FileJson( *file );
	if ( event ) o += std::string( ",\"event\":{" ) + "\"" + event + "\":true" + extra + "}"; return o + "}}}}";
}
std::string MsgSetReadyServer( const std::string &user, int ready, bool manual, const std::string &setBy ) {
	return "{\"Set\":{\"ready\":{\"username\":" + JQ( user ) + ",\"isReady\":" + ( ready < 0 ? std::string( "null" ) : JB( ready != 0 ) ) + ",\"manuallyInitiated\":" + JB( manual ) + ( setBy.empty() ? "" : ",\"setBy\":" + JQ( setBy ) ) + "}}}";
}
std::string MsgSetPlaylistServer( const std::string &user, const std::vector<std::string> &files ) { return "{\"Set\":{\"playlistChange\":{\"user\":" + ( user.empty() ? std::string( "null" ) : JQ( user ) ) + ",\"files\":" + Files( files ) + "}}}"; }
std::string MsgSetPlaylistIndexServer( const std::string &user, int index ) { return "{\"Set\":{\"playlistIndex\":{\"user\":" + ( user.empty() ? std::string( "null" ) : JQ( user ) ) + ",\"index\":" + ( index < 0 ? std::string( "null" ) : std::to_string( index ) ) + "}}}"; }
std::string MsgChatServer( const std::string &user, const std::string &text ) { return "{\"Chat\":{\"message\":" + JQ( text ) + ",\"username\":" + JQ( user ) + "}}"; }
std::string MsgListServer( const std::vector<ListEntry> &entries ) {
	std::vector<std::string> rooms; for ( auto &e : entries ) { bool have = false; for ( auto &r : rooms ) if ( r == e.room ) have = true; if ( !have ) rooms.push_back( e.room ); }
	std::string o = "{\"List\":{"; for ( size_t r = 0; r < rooms.size(); r++ ) { o += ( r ? "," : "" ) + JQ( rooms[r] ) + ":{"; bool first = true;
		for ( auto &e : entries ) if ( e.room == rooms[r] ) { o += ( first ? "" : "," ) + JQ( e.name ) + ":{\"position\":0,\"file\":" + ( e.hasFile ? FileJson( e.file ) : std::string( "{}" ) ) + ",\"controller\":" + JB( e.controller ) + ",\"isReady\":" + ( e.ready < 0 ? std::string( "null" ) : JB( e.ready != 0 ) ) + ",\"features\":" + e.featuresJson + "}"; first = false; } o += "}"; }
	return o + "}}";
}
}

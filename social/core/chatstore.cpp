#include "chatstore.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gl/identity.h>
#include <gl/json.h>
namespace fs = std::filesystem;
namespace gl::social::core {
static std::string RoomFile( const std::string &room ) { return Sha256Hex( room ).substr( 0, 32 ); }   // never use a network-supplied id as a file name
ChatStore::ChatStore( std::string dir ) : dir_( std::move( dir ) ) { std::error_code ec; fs::create_directories( dir_ + "/rooms", ec ); }
std::string ChatStore::Path( const std::string &room ) const { return dir_ + "/rooms/" + RoomFile( room ) + ".jsonl"; }
static std::string Line( const StoredMsg &m ) {
	return "{\"t\":\"msg\",\"id\":\"" + JsonEscape( m.id ) + "\",\"from\":\"" + JsonEscape( m.from ) + "\",\"name\":\"" + JsonEscape( m.fromName ) + "\",\"ts\":" + std::to_string( m.ts ) + ",\"out\":" + ( m.outgoing ? "true" : "false" ) + ",\"d\":" + std::to_string( int( m.deliv ) )
		+ ",\"text\":\"" + JsonEscape( m.text ) + "\",\"reply\":\"" + JsonEscape( m.replyTo ) + "\",\"file\":\"" + JsonEscape( m.manifestJson ) + "\"}\n";
}
static bool AppendLine( const std::string &path, const std::string &line ) {
	bool needNl = false; { std::ifstream r( path, std::ios::binary | std::ios::ate ); if ( r && r.tellg() > 0 ) { r.seekg( -1, std::ios::end ); char c = 0; r.get( c ); needNl = c != '\n'; } }   // a crash can leave half a line: start the new one on its own line
	std::ofstream f( path, std::ios::binary | std::ios::app ); if ( !f ) return false; if ( needNl ) f << '\n'; f << line; f.flush(); return bool( f );
}
void ChatStore::Index( const std::string &room ) { if ( ids_.count( room ) ) return; auto &s = ids_[room]; std::ifstream f( Path( room ), std::ios::binary ); std::string l; while ( std::getline( f, l ) ) { Json j; if ( ParseJson( l, j ) && j.str( "t" ) == "msg" ) s.insert( j.str( "id" ) ); } }
bool ChatStore::Append( const StoredMsg &m ) {
	std::lock_guard<std::mutex> g( mu_ ); if ( m.id.empty() || m.room.empty() ) return false; Index( m.room ); if ( ids_[m.room].count( m.id ) ) return false;
	if ( !AppendLine( Path( m.room ), Line( m ) ) ) return false; ids_[m.room].insert( m.id ); return true;
}
bool ChatStore::Has( const std::string &room, const std::string &id ) { std::lock_guard<std::mutex> g( mu_ ); Index( room ); return ids_[room].count( id ) != 0; }
bool ChatStore::Mark( const std::string &room, const std::string &id, Deliv d ) { std::lock_guard<std::mutex> g( mu_ ); return AppendLine( Path( room ), "{\"t\":\"mark\",\"id\":\"" + JsonEscape( id ) + "\",\"d\":" + std::to_string( int( d ) ) + "}\n" ); }
std::vector<StoredMsg> ChatStore::Load( const std::string &room ) {
	std::lock_guard<std::mutex> g( mu_ ); std::vector<StoredMsg> out; std::map<std::string, size_t> pos; std::ifstream f( Path( room ), std::ios::binary ); std::string l;
	while ( std::getline( f, l ) ) {
		Json j; if ( !ParseJson( l, j ) || j.type != Json::Obj ) continue;   // a torn or damaged line is skipped, the rest is kept
		std::string t = j.str( "t" ), id = j.str( "id" );
		if ( t == "msg" && !pos.count( id ) ) { StoredMsg m; m.id = id; m.room = room; m.from = j.str( "from" ); m.fromName = j.str( "name" ); m.text = j.str( "text" ); m.replyTo = j.str( "reply" ); m.manifestJson = j.str( "file" ); m.ts = int64_t( j.num( "ts" ) ); auto *o = j.get( "out" ); m.outgoing = o && o->type == Json::Bool && o->b; m.deliv = Deliv( std::clamp( int( j.num( "d", 1 ) ), 0, 2 ) ); pos[id] = out.size(); out.push_back( m ); }
		else if ( t == "mark" && pos.count( id ) ) { Deliv d = Deliv( std::clamp( int( j.num( "d" ) ), 0, 2 ) ); if ( d > out[pos[id]].deliv ) out[pos[id]].deliv = d; }
	}
	std::stable_sort( out.begin(), out.end(), []( const StoredMsg &a, const StoredMsg &b ) { return a.ts < b.ts; } ); return out;
}
bool ChatStore::SaveRooms( const std::vector<StoredRoom> &rooms ) {
	std::lock_guard<std::mutex> g( mu_ ); std::string s = "[";
	for ( size_t i = 0; i < rooms.size(); i++ ) { auto &r = rooms[i]; s += ( i ? "," : "" ); s += "{\"id\":\"" + JsonEscape( r.id ) + "\",\"title\":\"" + JsonEscape( r.title ) + "\",\"group\":" + ( r.group ? "true" : "false" ) + ",\"members\":["; for ( size_t k = 0; k < r.members.size(); k++ ) s += ( k ? ",\"" : "\"" ) + JsonEscape( r.members[k] ) + "\""; s += "]"; if ( !r.pic.empty() ) s += ",\"pic\":\"" + JsonEscape( r.pic ) + "\",\"picVer\":" + std::to_string( r.picVer ); s += "}"; }
	s += "]"; std::string tmp = dir_ + "/rooms.json.tmp"; { std::ofstream f( tmp, std::ios::binary | std::ios::trunc ); if ( !f ) return false; f << s; if ( !f ) return false; } std::error_code ec; fs::rename( tmp, dir_ + "/rooms.json", ec ); return !ec;
}
std::vector<StoredRoom> ChatStore::LoadRooms() {
	std::lock_guard<std::mutex> g( mu_ ); std::vector<StoredRoom> out; std::ifstream f( dir_ + "/rooms.json", std::ios::binary ); std::string txt( ( std::istreambuf_iterator<char>( f ) ), {} ); Json j; if ( !ParseJson( txt, j ) || j.type != Json::Arr ) return out;
	for ( auto &r : j.a ) { if ( r.type != Json::Obj ) continue; StoredRoom s; s.id = r.str( "id" ); s.title = r.str( "title" ); s.pic = r.str( "pic" ); s.picVer = (int64_t)r.num( "picVer" ); if ( s.picVer < 0 ) s.picVer = 0; auto *gp = r.get( "group" ); s.group = gp && gp->type == Json::Bool && gp->b; if ( auto *m = r.get( "members" ) ) if ( m->type == Json::Arr ) for ( auto &x : m->a ) if ( x.type == Json::Str ) s.members.push_back( x.s ); if ( !s.id.empty() ) out.push_back( s ); }
	return out;
}
}

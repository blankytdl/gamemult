// Node, part 5: group pictures. The room record carries the picture's manifest (the same small public file mechanism profile pictures use) and a
// version. A change is a SIGNED envelope from an authenticated member; the receiver accepts it only if the sender is a member of that group and the
// version is newer, then fetches the (<= 256 KB, hash-verified) file from the announcer. Chat list, chat header and call header all read this one value.
#include "node.h"
#include <filesystem>
#include <gl/json.h>
namespace fs = std::filesystem;
namespace gl::social::core {
struct Node::Scope { Node &n; std::unique_lock<std::mutex> lk; explicit Scope( Node &x ) : n( x ), lk( x.mu_ ) {} ~Scope() { auto ev = std::move( n.pending_ ); n.pending_.clear(); lk.unlock(); for ( auto &f : ev ) f(); } };
static std::string Q( const std::string &s ) { return "\"" + JsonEscape( s ) + "\""; }
bool ManifestFromJson2( const std::string &json, Manifest &m, std::string &err ) { Json j; if ( !ParseJson( json, j ) ) { err = "bad json"; return false; } return ManifestFromJson( j, m, err ); }
bool Node::SetRoomPicture( const std::string &room, const std::string &path, std::string &err ) {
	Scope s( *this ); auto r = rooms_.find( room ); if ( r == rooms_.end() ) { err = "no such chat"; return false; } if ( !r->second.group ) { err = "direct chats use the other person's profile picture"; return false; } if ( !Member( room, me_ ) ) { err = "you are not a member of this group"; return false; }
	std::error_code ec; auto sz = fs::file_size( path, ec ); if ( ec || sz > cfg_.maxPfpBytes ) { err = "the picture must be under 256 KB"; return false; }
	Manifest m; if ( !BuildManifest( path, "picture", m, err ) ) return false; if ( !blobs_.AddSource( m, path, err ) ) return false;
	Offer &o = offers_[m.id]; o.m = m; o.mine = true; o.isPublic = true; o.from = me_;
	int64_t ver = std::max<int64_t>( Now(), r->second.picVer + 1 ); r->second.pic = ManifestToJson( m ); r->second.picVer = ver; SaveRoomsFile();
	for ( auto &k : r->second.members ) if ( k != me_ ) { if ( LinkOf( k ) ) SendRoomPic( room, k ); else EnsureLink( k ); }   // no link yet: connect; the picture is sent as soon as the peer authenticates
	Emit( [this] { if ( ev_.rooms ) ev_.rooms(); } ); return true;
}
void Node::SendRoomPic( const std::string &room, const std::string &key ) {
	auto r = rooms_.find( room ); if ( r == rooms_.end() || !r->second.group || r->second.pic.empty() ) return; Link *l = LinkOf( key ); if ( !l ) return;
	Envelope e; e.type = "roompic"; e.room = room; e.id = RandHex( 8 ); e.body = "{\"pic\":" + r->second.pic + ",\"ver\":" + std::to_string( (long long)r->second.picVer ) + "}"; SendEnv( l->id, e );
}
void Node::SendRoomPicsTo( const std::string &key ) { for ( auto &kv : rooms_ ) if ( kv.second.group && !kv.second.pic.empty() && Member( kv.first, key ) ) SendRoomPic( kv.first, key ); }
void Node::RegisterRoomPic( const std::string &room, const std::string &from, const Manifest &m, int64_t ver ) {
	auto r = rooms_.find( room ); if ( r == rooms_.end() || !r->second.group || ver <= r->second.picVer ) return; if ( m.size > cfg_.maxPfpBytes ) return;
	r->second.pic = ManifestToJson( m ); r->second.picVer = ver; SaveRoomsFile();
	Offer &o = offers_[m.id]; if ( o.m.id.empty() ) { o.m = m; o.from = from; } o.isPublic = true;
	if ( Transfer *t = GetTransfer( m.id, true ) ) { if ( t->State() == TState::Idle ) { std::string e2; t->Start( e2 ); } AskFile( m.id ); }
	std::string id = m.id; Emit( [this, id] { if ( ev_.rooms ) ev_.rooms(); if ( ev_.transfer ) ev_.transfer( id ); } );
}
void Node::OnRoomPic( Link &l, const Envelope &e, const Json &b ) {
	if ( !Member( e.room, me_ ) || !Member( e.room, l.key ) ) return;                  // only members of the group may set its picture
	auto *p = b.get( "pic" ); if ( !p || p->type != Json::Obj ) return; double ver = b.num( "ver" ); if ( !( ver >= 1 && ver < 9e18 ) ) return;
	Manifest m; std::string err; if ( !ManifestFromJson( *p, m, err ) ) return; RegisterRoomPic( e.room, l.key, m, (int64_t)ver );
}
std::string Node::RoomPictureId( const std::string &room ) { Scope s( *this ); auto r = rooms_.find( room ); if ( r == rooms_.end() || r->second.pic.empty() ) return ""; Manifest m; std::string e; return ManifestFromJson2( r->second.pic, m, e ) ? m.id : ""; }
std::string Node::RoomPictureFile( const std::string &room ) { Scope s( *this ); auto r = rooms_.find( room ); if ( r == rooms_.end() || r->second.pic.empty() ) return ""; Manifest m; std::string e; if ( !ManifestFromJson2( r->second.pic, m, e ) ) return ""; std::string p; return blobs_.FilePath( m.id, p ) ? p : ""; }
}

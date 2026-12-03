// Node, part 2: rooms, messages, acks, read receipts, profiles.
#include "node.h"
#include <algorithm>
#include <gl/identity.h>
#include <gl/json.h>
namespace gl::social::core {
struct Node::Scope { Node &n; std::unique_lock<std::mutex> lk; explicit Scope( Node &x ) : n( x ), lk( x.mu_ ) {} ~Scope() { auto ev = std::move( n.pending_ ); n.pending_.clear(); lk.unlock(); for ( auto &f : ev ) f(); } };
static std::string Q( const std::string &s ) { return "\"" + JsonEscape( s ) + "\""; }
static bool Hex( const std::string &s, size_t n ) { if ( s.size() != n ) return false; for ( char c : s ) if ( !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) ) ) return false; return true; }
static std::string CleanName( std::string s ) { std::string o; for ( unsigned char c : s ) if ( c >= 32 && c != 127 ) o += char( c ); if ( o.size() > 64 ) o.resize( 64 ); return o; }
static std::string DmRoomId( const std::string &a, const std::string &b ) { return "dm-" + Sha256Hex( a < b ? a + b : b + a ).substr( 0, 32 ); }
static bool GroupId( const std::string &r ) { return r.size() == 18 && r.compare( 0, 2, "g-" ) == 0 && Hex( r.substr( 2 ), 16 ); }

bool Node::Member( const std::string &room, const std::string &key ) const { auto r = rooms_.find( room ); return r != rooms_.end() && std::find( r->second.members.begin(), r->second.members.end(), key ) != r->second.members.end(); }
std::vector<StoredRoom> Node::Rooms() { Scope s( *this ); std::vector<StoredRoom> v; for ( auto &kv : rooms_ ) v.push_back( kv.second ); return v; }
std::string Node::RoomTitle( const std::string &room ) {
	Scope s( *this ); auto r = rooms_.find( room ); if ( r == rooms_.end() ) return ""; if ( r->second.group ) return r->second.title;
	for ( auto &m : r->second.members ) if ( m != me_ ) { auto c = contacts_.find( m ); return c != contacts_.end() && !c->second.name.empty() ? c->second.name : m.substr( 0, 8 ); } return r->second.title;
}
std::vector<StoredMsg> Node::Messages( const std::string &room ) { Scope s( *this ); return store_.Load( room ); }
int Node::Unread( const std::string &room ) { Scope s( *this ); int n = 0; for ( auto &m : store_.Load( room ) ) if ( !m.outgoing && m.deliv < Deliv::Read ) n++; return n; }
std::string Node::OpenDm( const std::string &other ) {
	Scope s( *this ); if ( !Hex( other, 64 ) || other == me_ ) return ""; std::string id = DmRoomId( me_, other ); if ( !rooms_.count( id ) ) { StoredRoom r; r.id = id; r.group = false; r.members = { me_, other }; rooms_[id] = r; contacts_[other].key = other; SaveRoomsFile(); SaveContacts(); Emit( [this] { if ( ev_.rooms ) ev_.rooms(); } ); } return id;
}
std::string Node::CreateGroup( const std::string &title, const std::vector<std::string> &keys ) {
	Scope s( *this ); std::vector<std::string> members = { me_ }; for ( auto &k : keys ) if ( Hex( k, 64 ) && std::find( members.begin(), members.end(), k ) == members.end() ) members.push_back( k ); if ( members.size() < 2 || members.size() > 64 ) return "";
	StoredRoom r; r.id = "g-" + RandHex( 8 ); r.title = CleanName( title ).empty() ? "Group" : CleanName( title ); r.group = true; r.members = members; rooms_[r.id] = r; SaveRoomsFile();
	for ( auto &m : members ) if ( m != me_ ) { roomAnnounce_[m].insert( r.id ); EnsureLink( m ); FlushOutbox( m ); }   // online members hear of it now, the others when they come online
	Emit( [this] { if ( ev_.rooms ) ev_.rooms(); } ); return r.id;
}
void Node::LeaveGroup( const std::string &room ) {
	Scope s( *this ); auto r = rooms_.find( room ); if ( r == rooms_.end() || !r->second.group ) return;
	for ( auto &m : r->second.members ) if ( m != me_ ) if ( Link *l = LinkOf( m ) ) { Envelope e; e.type = "leave"; e.room = room; e.id = RandHex( 8 ); e.body = "{}"; SendEnv( l->id, e ); }
	for ( auto &kv : outbox_ ) for ( auto it = kv.second.begin(); it != kv.second.end(); ) it = it->second == room ? kv.second.erase( it ) : std::next( it );
	if ( callRoom_ == room ) LeaveCallLocked(); calls_.erase( room );
	rooms_.erase( r ); SaveRoomsFile(); Emit( [this] { if ( ev_.rooms ) ev_.rooms(); } );
}
void Node::SendMsgEnv( int link, const StoredMsg &m ) {
	Envelope e; e.type = "msg"; e.room = m.room; e.id = m.id; e.body = "{\"text\":" + Q( m.text ) + ",\"reply\":" + Q( m.replyTo ) + ",\"ts\":" + std::to_string( m.ts ) + ( m.manifestJson.empty() ? "" : ",\"file\":" + m.manifestJson ) + "}";   // re-signed each time: the id makes it idempotent
	SendEnv( link, e );
}
std::string Node::RoomBody( const std::string &room ) const {
	auto r = rooms_.find( room ); if ( r == rooms_.end() ) return ""; std::string body = "{\"title\":" + Q( r->second.title ) + ",\"members\":["; for ( size_t i = 0; i < r->second.members.size(); i++ ) body += ( i ? "," : "" ) + Q( r->second.members[i] ); return body + "]}";
}
void Node::FlushOutbox( const std::string &key ) {
	Link *l = LinkOf( key ); if ( !l ) return;
	std::set<std::string> announce = roomAnnounce_[key]; roomAnnounce_.erase( key ); auto ob0 = outbox_.find( key ); if ( ob0 != outbox_.end() ) for ( auto &p : ob0->second ) announce.insert( p.second );
	for ( auto &room : announce ) if ( rooms_.count( room ) && rooms_[room].group ) { Envelope re; re.type = "room"; re.room = room; re.id = RandHex( 8 ); re.body = RoomBody( room ); SendEnv( l->id, re ); SendRoomPic( room, key ); }   // idempotent at the receiver
	auto ob = outbox_.find( key ); if ( ob == outbox_.end() ) return; std::map<std::string, std::string> pending = ob->second; std::set<std::string> rooms; for ( auto &p : pending ) rooms.insert( p.second );
	for ( auto &room : rooms ) {   // oldest first, so they arrive in the order they were written
		std::set<std::string> sent; for ( auto &m : store_.Load( room ) ) { auto p = pending.find( m.id ); if ( p != pending.end() && p->second == room ) { SendMsgEnv( l->id, m ); sent.insert( m.id ); } }
		for ( auto &p : pending ) if ( p.second == room && !sent.count( p.first ) ) DelOutbox( key, p.first );   // the message is gone from the history: do not keep trying
	}
}
std::string Node::SendText( const std::string &room, const std::string &text, const std::string &reply ) {
	Scope s( *this ); auto r = rooms_.find( room ); if ( r == rooms_.end() || text.empty() || text.size() > 65536 ) return "";
	StoredMsg m; m.id = RandHex( 12 ); m.room = room; m.from = me_; m.fromName = cfg_.name; m.text = text; m.replyTo = reply.substr( 0, 80 ); m.ts = Now(); m.outgoing = true; m.deliv = Deliv::Sending; store_.Append( m );
	for ( auto &k : r->second.members ) if ( k != me_ ) { AddOutbox( k, room, m.id ); EnsureLink( k ); FlushOutbox( k ); }
	Emit( [this, m] { if ( ev_.message ) ev_.message( m ); } ); return m.id;
}
void Node::OnMsg( Link &l, const Envelope &e, const Json &b ) {
	std::string room = e.room; if ( room.size() > 80 ) return;
	if ( !rooms_.count( room ) && room == DmRoomId( me_, l.key ) ) { StoredRoom r; r.id = room; r.members = { me_, l.key }; rooms_[room] = r; SaveRoomsFile(); Emit( [this] { if ( ev_.rooms ) ev_.rooms(); } ); }
	if ( !Member( room, l.key ) || !Member( room, me_ ) ) return;   // not a member: silently dropped, never acked
	StoredMsg m; m.id = e.id; m.room = room; m.from = l.key; m.outgoing = false; m.deliv = Deliv::Sent; m.text = b.str( "text" ); m.replyTo = b.str( "reply" ).substr( 0, 80 ); if ( m.text.size() > 65536 ) return;
	int64_t ts = int64_t( b.num( "ts", 0 ) ), now = Now(); m.ts = ( ts > 0 && ts <= now + cfg_.maxSkewMs ) ? ts : now; auto c = contacts_.find( l.key ); m.fromName = c != contacts_.end() && !c->second.name.empty() ? c->second.name : l.key.substr( 0, 8 );
	Manifest mf; bool hasFile = false; if ( auto *f = b.get( "file" ) ) { std::string err; if ( !ManifestFromJson( *f, mf, err ) ) return; hasFile = true; m.manifestJson = ManifestToJson( mf ); }
	if ( m.text.empty() && !hasFile ) return;
	bool fresh = store_.Append( m ); SendCtl( l.id, "{\"k\":\"ack\",\"room\":" + Q( room ) + ",\"id\":" + Q( m.id ) + "}" );   // acked even when it was a duplicate: the sender stops resending
	if ( !fresh ) return; if ( hasFile ) RegisterOffer( mf, room, l.key, false );
	Emit( [this, m] { if ( ev_.message ) ev_.message( m ); } );
}
void Node::OnRoomCreate( Link &l, const Envelope &e, const Json &b ) {
	if ( !GroupId( e.room ) || rooms_.count( e.room ) ) return; auto *a = b.get( "members" ); if ( !a || a->type != Json::Arr || a->a.size() < 2 || a->a.size() > 64 ) return;
	std::vector<std::string> members; for ( auto &x : a->a ) { if ( x.type != Json::Str || !Hex( x.s, 64 ) || std::find( members.begin(), members.end(), x.s ) != members.end() ) return; members.push_back( x.s ); }
	if ( std::find( members.begin(), members.end(), me_ ) == members.end() || std::find( members.begin(), members.end(), l.key ) == members.end() ) return;   // we must be in it, and so must its creator
	StoredRoom r; r.id = e.room; r.group = true; r.title = CleanName( b.str( "title" ) ).empty() ? "Group" : CleanName( b.str( "title" ) ); r.members = members; rooms_[r.id] = r; SaveRoomsFile(); Emit( [this] { if ( ev_.rooms ) ev_.rooms(); } );
}
void Node::OnLeave( Link &l, const Envelope &e ) {
	auto r = rooms_.find( e.room ); if ( r == rooms_.end() || !r->second.group ) return; auto &m = r->second.members; auto it = std::find( m.begin(), m.end(), l.key ); if ( it == m.end() ) return; m.erase( it ); SaveRoomsFile(); DropCallPeer( e.room, l.key, "left the room" );
	if ( outbox_.count( l.key ) ) { auto &ob = outbox_[l.key]; for ( auto o = ob.begin(); o != ob.end(); ) o = o->second == e.room ? ob.erase( o ) : std::next( o ); }
	Emit( [this] { if ( ev_.rooms ) ev_.rooms(); } );
}
void Node::OnProfile( Link &l, const Envelope &, const Json &b ) {
	Contact &c = contacts_[l.key]; c.key = l.key; std::string nm = CleanName( b.str( "name" ) ); if ( !nm.empty() ) c.name = nm; if ( auto *p = b.get( "pfp" ) ) RegisterPfp( l.key, *p ); SaveContacts(); std::string k = l.key; Emit( [this, k] { if ( ev_.profile ) ev_.profile( k ); if ( ev_.rooms ) ev_.rooms(); } );
}
void Node::AnnounceProfile( const std::string &only ) {
	std::string body = "{\"name\":" + Q( cfg_.name ) + ( myPfpJson_.empty() ? "" : ",\"pfp\":" + myPfpJson_ ) + "}";
	for ( auto &kv : keyLink_ ) { if ( !only.empty() && kv.first != only ) continue; Envelope e; e.type = "profile"; e.id = RandHex( 8 ); e.body = body; SendEnv( kv.second, e ); }
}
void Node::SetName( const std::string &name ) { Scope s( *this ); std::string n = CleanName( name ); if ( n.empty() ) return; cfg_.name = n; AnnounceProfile( "" ); }
void Node::HandleCtl( Link &l, const Json &j, const std::string &json ) {
	std::string k = j.str( "k" );
	if ( k == "ack" ) {
		std::string room = j.str( "room" ), id = j.str( "id" ); auto ob = outbox_.find( l.key ); if ( ob == outbox_.end() || !ob->second.count( id ) || ob->second[id] != room ) return; DelOutbox( l.key, id );
		for ( auto &m : store_.Load( room ) ) if ( m.id == id ) { if ( m.outgoing && m.deliv == Deliv::Sending ) { store_.Mark( room, id, Deliv::Sent ); Emit( [this, room, id] { if ( ev_.delivery ) ev_.delivery( room, id, Deliv::Sent ); } ); } break; }
		return;
	}
	if ( k == "read" ) {
		std::string room = j.str( "room" ); if ( !Member( room, l.key ) ) return; auto *ids = j.get( "ids" ); if ( !ids || ids->type != Json::Arr || ids->a.size() > 500 ) return; std::set<std::string> want; for ( auto &x : ids->a ) if ( x.type == Json::Str ) want.insert( x.s );
		for ( auto &m : store_.Load( room ) ) if ( m.outgoing && want.count( m.id ) && m.deliv < Deliv::Read ) { store_.Mark( room, m.id, Deliv::Read ); std::string id = m.id; Emit( [this, room, id] { if ( ev_.delivery ) ev_.delivery( room, id, Deliv::Read ); } ); }
		return;
	}
	HandleFileCtl( l, json );
}
void Node::MarkRead( const std::string &room ) {
	Scope s( *this ); std::map<std::string, std::vector<std::string>> bySender; for ( auto &m : store_.Load( room ) ) if ( !m.outgoing && m.deliv < Deliv::Read ) { store_.Mark( room, m.id, Deliv::Read ); bySender[m.from].push_back( m.id ); }
	for ( auto &kv : bySender ) for ( size_t i = 0; i < kv.second.size(); i += 200 ) { std::string ids; for ( size_t k = i; k < std::min( kv.second.size(), i + 200 ); k++ ) ids += ( k > i ? "," : "" ) + Q( kv.second[k] ); SendTo( kv.first, "{\"k\":\"read\",\"room\":" + Q( room ) + ",\"ids\":[" + ids + "]}" ); }
	if ( !bySender.empty() ) Emit( [this] { if ( ev_.rooms ) ev_.rooms(); } );
}
}

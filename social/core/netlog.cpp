#include "netlog.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <gl/json.h>
#include <sstream>
namespace gl::social::core {
static constexpr size_t kMaxBody = 16384, kMaxParents = 32, kMaxPending = 4096, kMaxName = 64, kMaxDesc = 512, kMaxText = 8192, kMaxPictureBody = 72000;   // a picture event may be large; everything else stays small
static bool IsHex( const std::string &s, size_t n ) { if ( s.size() != n ) return false; for ( char c : s ) if ( !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) ) ) return false; return true; }
static bool KnownType( const std::string &t ) { static const char *k[] = { "genesis", "member.add", "member.remove", "member.name", "role.set", "room.create", "room.update", "msg", "read.set", "room.picture" }; for ( auto *x : k ) if ( t == x ) return true; return false; }
const char *RoleName( Role r ) { switch ( r ) { case Role::Guest: return "guest"; case Role::Member: return "member"; case Role::Admin: return "admin"; case Role::Owner: return "owner"; default: return "none"; } }
bool ParseRole( const std::string &s, Role &o ) { if ( s == "guest" ) o = Role::Guest; else if ( s == "member" ) o = Role::Member; else if ( s == "admin" ) o = Role::Admin; else if ( s == "owner" ) o = Role::Owner; else return false; return true; }
static std::string Q( const std::string &s ) { return "\"" + JsonEscape( s ) + "\""; }
std::string BodyGenesis( const std::string &n, const std::string &o ) { return "{\"name\":" + Q( n ) + ",\"owner_name\":" + Q( o ) + "}"; }
std::string BodyMemberAdd( const std::string &k, const std::string &n, Role r ) { return "{\"key\":" + Q( k ) + ",\"name\":" + Q( n ) + ",\"role\":" + Q( RoleName( r ) ) + "}"; }
std::string BodyMemberRemove( const std::string &k ) { return "{\"key\":" + Q( k ) + "}"; }
std::string BodyMemberName( const std::string &n ) { return "{\"name\":" + Q( n ) + "}"; }
std::string BodyRoleSet( const std::string &k, Role r ) { return "{\"key\":" + Q( k ) + ",\"role\":" + Q( RoleName( r ) ) + "}"; }
std::string BodyRoomCreate( const std::string &n, const std::string &d, bool g ) { return "{\"name\":" + Q( n ) + ",\"desc\":" + Q( d ) + ",\"guests\":" + ( g ? "true" : "false" ) + "}"; }
std::string BodyRoomUpdate( const std::string &r, const std::string *n, const std::string *d, const bool *g ) { std::string s = "{\"room\":" + Q( r ); if ( n ) s += ",\"name\":" + Q( *n ); if ( d ) s += ",\"desc\":" + Q( *d ); if ( g ) s += std::string( ",\"guests\":" ) + ( *g ? "true" : "false" ); return s + "}"; }
std::string BodyReadSet( const std::string &r, const std::string &m ) { return "{\"room\":" + Q( r ) + ",\"msg\":" + Q( m ) + "}"; }
std::string BodyRoomPicture( const std::string &r, const std::string &m, const std::string &d ) { return "{\"room\":" + Q( r ) + ",\"mime\":" + Q( m ) + ",\"data\":" + Q( d ) + "}"; }
std::string Base64Encode( const std::string &in ) { static const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; std::string o; o.reserve( ( in.size() + 2 ) / 3 * 4 ); size_t i = 0; for ( ; i + 2 < in.size(); i += 3 ) { unsigned v = ( (unsigned char)in[i] << 16 ) | ( (unsigned char)in[i + 1] << 8 ) | (unsigned char)in[i + 2]; o += t[v >> 18]; o += t[( v >> 12 ) & 63]; o += t[( v >> 6 ) & 63]; o += t[v & 63]; }
	if ( i + 1 == in.size() ) { unsigned v = (unsigned char)in[i] << 16; o += t[v >> 18]; o += t[( v >> 12 ) & 63]; o += "=="; } else if ( i + 2 == in.size() ) { unsigned v = ( (unsigned char)in[i] << 16 ) | ( (unsigned char)in[i + 1] << 8 ); o += t[v >> 18]; o += t[( v >> 12 ) & 63]; o += t[( v >> 6 ) & 63]; o += '='; } return o; }
bool Base64Decode( const std::string &s, std::string &out ) {
	out.clear(); if ( s.size() % 4 != 0 ) return false; auto val = []( char c ) -> int { if ( c >= 'A' && c <= 'Z' ) return c - 'A'; if ( c >= 'a' && c <= 'z' ) return c - 'a' + 26; if ( c >= '0' && c <= '9' ) return c - '0' + 52; if ( c == '+' ) return 62; if ( c == '/' ) return 63; return -1; };
	for ( size_t i = 0; i < s.size(); i += 4 ) { int a = val( s[i] ), b = val( s[i + 1] ), c = s[i + 2] == '=' ? -2 : val( s[i + 2] ), d = s[i + 3] == '=' ? -2 : val( s[i + 3] ); bool last = i + 4 == s.size(); if ( a < 0 || b < 0 || c == -1 || d == -1 ) return false; if ( ( c == -2 || d == -2 ) && !last ) return false; if ( c == -2 && d != -2 ) return false;
		unsigned v = ( a << 18 ) | ( b << 12 ) | ( ( c < 0 ? 0 : c ) << 6 ) | ( d < 0 ? 0 : d ); out += (char)( v >> 16 ); if ( c != -2 ) out += (char)( ( v >> 8 ) & 255 ); if ( d != -2 ) out += (char)( v & 255 ); }
	return true;
}
std::string BodyMsg( const std::string &r, const std::string &t ) { return "{\"room\":" + Q( r ) + ",\"text\":" + Q( t ) + "}"; }

std::string NetLog::SigningString( const NetEvent &e ) const {
	std::string p; for ( size_t i = 0; i < e.parents.size(); i++ ) p += ( i ? "," : "" ) + e.parents[i];
	return "GLNET1\n" + e.net + "\n" + e.author + "\n" + std::to_string( e.seq ) + "\n" + std::to_string( e.lc ) + "\n" + p + "\n" + e.type + "\n" + std::to_string( e.ts ) + "\n" + e.body;   // every field is fixed-format or last, so no two events share a signing string
}
bool NetLog::Shape( const NetEvent &e, bool gen ) const {
	if ( !IsHex( e.id, 64 ) || !IsHex( e.author, 64 ) || !IsHex( e.sig, 128 ) || !KnownType( e.type ) || e.body.size() > ( e.type == "room.picture" ? kMaxPictureBody : kMaxBody ) || e.ts < 0 || e.seq < 1 || e.lc < 1 || e.parents.size() > kMaxParents ) return false;
	if ( gen ) return e.net.empty() && e.parents.empty() && e.seq == 1 && e.lc == 1;
	if ( !IsHex( e.net, 64 ) || e.parents.empty() || e.lc < 2 ) return false;
	for ( size_t i = 0; i < e.parents.size(); i++ ) { if ( !IsHex( e.parents[i], 64 ) ) return false; if ( i && !( e.parents[i - 1] < e.parents[i] ) ) return false; }   // sorted and unique: one canonical form
	return true;
}
bool NetLog::Finish( NetEvent &e, const NetSigner &sign ) const { std::string s = SigningString( e ); if ( !sign || !sign( s, e.sig ) ) return false; e.id = c_.sha256Hex( s ); return true; }
bool NetLog::MakeGenesis( const NetCrypto &c, const std::string &pub, const NetSigner &sign, const std::string &name, const std::string &ownerName, int64_t ts, NetEvent &out ) {
	NetLog tmp( c ); NetEvent e; e.author = pub; e.type = "genesis"; e.seq = 1; e.lc = 1; e.ts = ts; e.body = BodyGenesis( name, ownerName ); if ( !tmp.Finish( e, sign ) ) return false; out = e; return true;
}
bool NetLog::Insert( const NetEvent &e, AddResult &why ) {
	uint64_t mx = 0; bool prev = e.seq == 1;
	for ( auto &p : e.parents ) { const NetEvent &pe = events_.at( p ); mx = std::max( mx, pe.lc ); if ( pe.author == e.author && pe.seq + 1 == e.seq ) prev = true; }
	if ( e.lc != mx + 1 || !prev ) { why = AddResult::BadShape; return false; }   // wrong lamport clock, or an author's chain that skips its own previous event
	events_[e.id] = e; dirty_ = true; return true;
}
void NetLog::ReleasePending() {
	for ( bool progress = true; progress; ) { progress = false;
		for ( auto it = pending_.begin(); it != pending_.end(); ) {
			const NetEvent &e = it->second; bool drop = !netId_.empty() && e.net != netId_;
			if ( !drop && !netId_.empty() ) { bool all = true; for ( auto &p : e.parents ) if ( !events_.count( p ) ) { all = false; break; } if ( all ) { AddResult w; Insert( e, w ); drop = true; progress = true; } }
			if ( drop ) it = pending_.erase( it ); else ++it; } }
}
AddResult NetLog::Add( const NetEvent &e ) {
	if ( events_.count( e.id ) || pending_.count( e.id ) ) return AddResult::Duplicate;
	bool gen = e.type == "genesis"; if ( !Shape( e, gen ) ) return AddResult::BadShape;
	std::string s = SigningString( e ); if ( c_.sha256Hex( s ) != e.id ) return AddResult::BadId; if ( !c_.verify( e.author, s, e.sig ) ) return AddResult::BadSignature;
	if ( gen ) { if ( !netId_.empty() ) return AddResult::WrongNetwork; Json j; if ( !ParseJson( e.body, j ) || j.type != Json::Obj ) return AddResult::BadShape; netId_ = e.id; events_[e.id] = e; dirty_ = true; ReleasePending(); return AddResult::Added; }
	if ( !netId_.empty() && e.net != netId_ ) return AddResult::WrongNetwork;
	bool all = !netId_.empty(); for ( auto &p : e.parents ) if ( !events_.count( p ) ) { all = false; break; }
	if ( !all ) { if ( pending_.size() >= kMaxPending ) return AddResult::BadShape; pending_[e.id] = e; return AddResult::Pending; }
	AddResult why = AddResult::Added; if ( !Insert( e, why ) ) return why; ReleasePending(); return AddResult::Added;
}
std::vector<std::string> NetLog::Heads() const {
	std::set<std::string> ref; for ( auto &kv : events_ ) for ( auto &p : kv.second.parents ) ref.insert( p );
	std::vector<const NetEvent *> h; for ( auto &kv : events_ ) if ( !ref.count( kv.first ) ) h.push_back( &kv.second );
	std::sort( h.begin(), h.end(), []( const NetEvent *a, const NetEvent *b ) { return a->lc != b->lc ? a->lc > b->lc : a->id < b->id; } ); if ( h.size() > kMaxParents - 2 ) h.resize( kMaxParents - 2 );
	std::vector<std::string> out; for ( auto *e : h ) out.push_back( e->id ); return out;
}
bool NetLog::Publish( const std::string &pub, const NetSigner &sign, const std::string &type, const std::string &body, int64_t ts, NetEvent &out, std::string &err ) {
	if ( netId_.empty() ) { err = "no network"; return false; } if ( type == "genesis" ) { err = "a network has exactly one genesis event"; return false; }
	NetEvent e; e.net = netId_; e.author = pub; e.type = type; e.body = body; e.ts = ts; uint64_t mx = 0; std::string prevId;
	for ( auto &kv : events_ ) if ( kv.second.author == pub && kv.second.seq >= mx ) { if ( kv.second.seq > mx || prevId.empty() || kv.first < prevId ) prevId = kv.first; mx = kv.second.seq; }
	e.seq = mx + 1; e.parents = Heads(); if ( !prevId.empty() && std::find( e.parents.begin(), e.parents.end(), prevId ) == e.parents.end() ) e.parents.push_back( prevId );
	std::sort( e.parents.begin(), e.parents.end() ); uint64_t lc = 0; for ( auto &p : e.parents ) lc = std::max( lc, events_.at( p ).lc ); e.lc = lc + 1;
	if ( !Finish( e, sign ) ) { err = "could not sign"; return false; }
	NetLog trial = *this; AddResult r = trial.Add( e ); if ( r != AddResult::Added ) { err = "malformed event"; return false; }
	if ( !trial.IsValid( e.id ) ) { err = trial.InvalidReason( e.id ); return false; }   // never publish what every other PC would reject
	*this = std::move( trial ); out = e; return true;
}
std::string NetLog::Apply( const NetEvent &e, NetState &st, std::map<std::string, uint64_t> &last ) const {
	uint64_t &ls = last[e.author];
	if ( e.seq <= ls ) { st.equivocators.insert( e.author ); return "fork: this author already used that sequence number"; }
	if ( e.seq > ls + 1 ) return "gap in the author's sequence"; ls = e.seq;
	Json j; if ( !ParseJson( e.body, j ) || j.type != Json::Obj ) return "malformed body";
	if ( e.type == "genesis" ) { if ( !st.netId.empty() ) return "second genesis"; st.netId = e.id; st.name = j.str( "name" ).substr( 0, kMaxName ); st.owner = e.author; MemberState m; m.key = e.author; m.name = j.str( "owner_name" ).substr( 0, kMaxName ); m.role = Role::Owner; m.present = true; st.members[e.author] = m; return ""; }
	if ( st.netId.empty() ) return "no genesis";
	auto me = st.members.find( e.author ); if ( me == st.members.end() || !me->second.present ) return "the author is not a member"; const Role ar = me->second.role;
	auto target = [&]( const std::string &k ) -> MemberState * { auto it = st.members.find( k ); return it != st.members.end() && it->second.present ? &it->second : nullptr; };
	if ( e.type == "member.add" ) {
		std::string key = j.str( "key" ); Role tr; if ( !IsHex( key, 64 ) || !ParseRole( j.str( "role" ), tr ) || tr == Role::Owner ) return "bad member.add";
		if ( ar < Role::Admin ) return "only administrators can add members"; if ( tr == Role::Admin && ar != Role::Owner ) return "only the owner can add an administrator"; if ( target( key ) ) return "already a member";
		MemberState m; m.key = key; m.name = j.str( "name" ).substr( 0, kMaxName ); m.role = tr; m.present = true; st.members[key] = m; return "";
	}
	if ( e.type == "member.remove" ) {
		std::string key = j.str( "key" ); MemberState *t = target( key ); if ( !t ) return "not a member";
		if ( key == e.author ) { if ( ar == Role::Owner ) return "the owner must transfer ownership before leaving"; t->present = false; return ""; }
		if ( t->role == Role::Owner ) return "the owner cannot be removed"; if ( ar < Role::Admin ) return "only administrators can remove members"; if ( t->role >= Role::Admin && ar != Role::Owner ) return "only the owner can remove an administrator";
		t->present = false; return "";
	}
	if ( e.type == "member.name" ) { std::string n = j.str( "name" ); if ( n.empty() || n.size() > kMaxName ) return "bad name"; me->second.name = n; return ""; }
	if ( e.type == "role.set" ) {
		std::string key = j.str( "key" ); Role nr; MemberState *t = target( key ); if ( !t || !ParseRole( j.str( "role" ), nr ) ) return "bad role.set";
		if ( nr == Role::Owner ) { if ( ar != Role::Owner || key == e.author ) return "only the owner can transfer ownership"; t->role = Role::Owner; me->second.role = Role::Admin; st.owner = key; return ""; }
		if ( t->role == Role::Owner ) return "the owner's role changes only by transferring ownership";
		if ( nr == Role::Admin ) { if ( ar < Role::Admin ) return "only administrators can promote"; }
		else if ( t->role == Role::Admin ) { if ( ar != Role::Owner ) return "only the owner can demote an administrator"; }
		else if ( ar < Role::Admin ) return "only administrators can change roles";
		t->role = nr; return "";
	}
	if ( e.type == "room.create" ) {
		if ( ar < Role::Member ) return "guests cannot create rooms"; std::string n = j.str( "name" ), d = j.str( "desc" ); if ( n.empty() || n.size() > kMaxName || d.size() > kMaxDesc ) return "bad room";
		RoomState r; r.id = e.id; r.name = n; r.desc = d; r.creator = e.author; auto *g = j.get( "guests" ); r.guestsMayPost = g && g->type == Json::Bool && g->b; st.rooms[r.id] = r; return "";
	}
	if ( e.type == "room.update" ) {
		auto it = st.rooms.find( j.str( "room" ) ); if ( it == st.rooms.end() ) return "no such room"; if ( it->second.creator != e.author && ar < Role::Admin ) return "only the room's creator or an administrator can change it";
		RoomState r = it->second; if ( auto *n = j.get( "name" ) ) { if ( n->type != Json::Str || n->s.empty() || n->s.size() > kMaxName ) return "bad name"; r.name = n->s; }
		if ( auto *d = j.get( "desc" ) ) { if ( d->type != Json::Str || d->s.size() > kMaxDesc ) return "bad description"; r.desc = d->s; } if ( auto *g = j.get( "guests" ) ) { if ( g->type != Json::Bool ) return "bad flag"; r.guestsMayPost = g->b; }
		it->second = r; return "";   // concurrent updates: the later one in the total order wins, identically on every PC
	}
	if ( e.type == "msg" ) {
		auto it = st.rooms.find( j.str( "room" ) ); if ( it == st.rooms.end() ) return "no such room"; std::string t = j.str( "text" ); if ( t.empty() || t.size() > kMaxText ) return "bad message";
		if ( ar < Role::Member && !( ar == Role::Guest && it->second.guestsMayPost ) ) return "not allowed to post here";
		ChatMsg m; m.id = e.id; m.room = it->first; m.author = e.author; m.text = t; m.ts = e.ts; st.messages[m.room].push_back( m ); return "";
	}
	if ( e.type == "room.picture" ) {   // a small PNG or JPEG for the room, carried in the log so every PC holds it (offline, after a restart, without its setter online). Same permission as room.update.
		auto it = st.rooms.find( j.str( "room" ) ); if ( it == st.rooms.end() ) return "no such room"; if ( it->second.creator != e.author && ar < Role::Admin ) return "only the room's creator or an administrator can change its picture";
		std::string data = j.str( "data" ), mime = j.str( "mime" ); if ( data.empty() ) { it->second.pictureMime.clear(); it->second.pictureData.clear(); return ""; }   // removal
		if ( mime != "image/png" && mime != "image/jpeg" ) return "unsupported picture type"; std::string raw; if ( !Base64Decode( data, raw ) || raw.empty() || raw.size() > kMaxPictureBytes ) return "bad picture data";
		bool png = raw.size() > 8 && raw.compare( 0, 8, "\x89PNG\r\n\x1a\n" ) == 0, jpg = raw.size() > 3 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xD8 && (unsigned char)raw[2] == 0xFF; if ( ( mime == "image/png" && !png ) || ( mime == "image/jpeg" && !jpg ) ) return "the picture is not what its type says";
		it->second.pictureMime = mime; it->second.pictureData = data; return "";
	}
	if ( e.type == "read.set" ) {   // "I have read this room up to this message": one marker per member and room, the later one in the total order wins
		auto it = st.rooms.find( j.str( "room" ) ); if ( it == st.rooms.end() ) return "no such room"; std::string m = j.str( "msg" ); if ( !IsHex( m, 64 ) ) return "bad message id"; st.reads[it->first][e.author] = m; return "";
	}
	return "unknown event type";
}
void NetLog::Replay() const {
	std::vector<const NetEvent *> order; for ( auto &kv : events_ ) order.push_back( &kv.second );
	std::sort( order.begin(), order.end(), []( const NetEvent *a, const NetEvent *b ) { return a->lc != b->lc ? a->lc < b->lc : a->id < b->id; } );
	NetState st; invalid_.clear(); std::map<std::string, uint64_t> last; for ( auto *e : order ) { std::string why = Apply( *e, st, last ); if ( !why.empty() ) invalid_[e->id] = why; }
	st_ = std::move( st ); dirty_ = false;
}
const NetState &NetLog::State() const { if ( dirty_ ) Replay(); return st_; }
bool NetLog::IsValid( const std::string &id ) const { if ( dirty_ ) Replay(); return events_.count( id ) && !invalid_.count( id ); }
std::string NetLog::InvalidReason( const std::string &id ) const { if ( dirty_ ) Replay(); auto it = invalid_.find( id ); return it == invalid_.end() ? std::string() : it->second; }
Role NetLog::RoleOf( const std::string &k ) const { auto &m = State().members; auto it = m.find( k ); return it != m.end() && it->second.present ? it->second.role : Role::None; }
static bool Before( const NetEvent *a, const NetEvent *b ) { return a->lc != b->lc ? a->lc < b->lc : a->id < b->id; }
std::map<std::string, uint64_t> NetLog::Frontier() const {
	std::map<std::string, std::set<uint64_t>> seqs; for ( auto &kv : events_ ) seqs[kv.second.author].insert( kv.second.seq );
	std::map<std::string, uint64_t> f; for ( auto &kv : seqs ) { uint64_t n = 0; while ( kv.second.count( n + 1 ) ) n++; f[kv.first] = n; } return f;
}
std::vector<NetEvent> NetLog::Missing( const std::map<std::string, uint64_t> &theirs ) const {
	std::vector<const NetEvent *> v; for ( auto &kv : events_ ) { auto it = theirs.find( kv.second.author ); if ( kv.second.seq > ( it == theirs.end() ? 0 : it->second ) ) v.push_back( &kv.second ); }
	std::sort( v.begin(), v.end(), Before ); std::vector<NetEvent> out; for ( auto *e : v ) out.push_back( *e ); return out;
}
std::set<std::string> NetLog::Ids() const { std::set<std::string> s; for ( auto &kv : events_ ) s.insert( kv.first ); return s; }
std::vector<NetEvent> NetLog::MissingIds( const std::set<std::string> &theirs ) const {
	std::vector<const NetEvent *> v; for ( auto &kv : events_ ) if ( !theirs.count( kv.first ) ) v.push_back( &kv.second ); std::sort( v.begin(), v.end(), Before ); std::vector<NetEvent> out; for ( auto *e : v ) out.push_back( *e ); return out;
}
static void Fld( std::string &o, const std::string &s ) { o += std::to_string( s.size() ) + ":" + s; }
std::string NetLog::Digest() const {
	const NetState &st = State(); std::string o; Fld( o, st.netId ); Fld( o, st.name ); Fld( o, st.owner );
	for ( auto &kv : st.members ) { o += "m"; Fld( o, kv.first ); Fld( o, RoleName( kv.second.role ) ); Fld( o, kv.second.present ? "1" : "0" ); Fld( o, kv.second.name ); }
	for ( auto &kv : st.rooms ) { o += "r"; Fld( o, kv.first ); Fld( o, kv.second.name ); Fld( o, kv.second.desc ); Fld( o, kv.second.creator ); Fld( o, kv.second.guestsMayPost ? "1" : "0" ); }
	for ( auto &kv : st.messages ) for ( auto &m : kv.second ) { o += "g"; Fld( o, m.room ); Fld( o, m.id ); Fld( o, m.author ); Fld( o, std::to_string( m.ts ) ); Fld( o, m.text ); }
	for ( auto &k : st.equivocators ) { o += "e"; Fld( o, k ); }
	return c_.sha256Hex( o );
}
std::string NetLog::EncodeEvent( const NetEvent &e ) {
	std::string p; for ( size_t i = 0; i < e.parents.size(); i++ ) p += ( i ? ",\"" : "\"" ) + e.parents[i] + "\"";
	return "{\"id\":\"" + e.id + "\",\"net\":\"" + e.net + "\",\"a\":\"" + e.author + "\",\"seq\":" + std::to_string( e.seq ) + ",\"lc\":" + std::to_string( e.lc ) + ",\"p\":[" + p + "],\"t\":\"" + e.type + "\",\"ts\":" + std::to_string( e.ts ) + ",\"b\":\"" + JsonEscape( e.body ) + "\",\"sig\":\"" + e.sig + "\"}";
}
bool NetLog::DecodeEvent( const std::string &line, NetEvent &e ) {
	Json j; if ( line.size() > kMaxBody * 8 || !ParseJson( line, j ) || j.type != Json::Obj ) return false; NetEvent x; x.id = j.str( "id" ); x.net = j.str( "net" ); x.author = j.str( "a" ); x.type = j.str( "t" ); x.body = j.str( "b" ); x.sig = j.str( "sig" );
	double seq = j.num( "seq", -1 ), lc = j.num( "lc", -1 ), ts = j.num( "ts", -1 ); if ( seq < 1 || lc < 1 || ts < 0 || seq > 9e15 || lc > 9e15 || ts > 9e15 ) return false; x.seq = uint64_t( seq ); x.lc = uint64_t( lc ); x.ts = int64_t( ts );
	auto *p = j.get( "p" ); if ( !p || p->type != Json::Arr ) return false; for ( auto &v : p->a ) { if ( v.type != Json::Str ) return false; x.parents.push_back( v.s ); } e = std::move( x ); return true;
}
std::string NetLog::Serialize() const { std::vector<const NetEvent *> v; for ( auto &kv : events_ ) v.push_back( &kv.second ); std::sort( v.begin(), v.end(), Before ); std::string o; for ( auto *e : v ) o += EncodeEvent( *e ) + "\n"; return o; }
NetLog::LoadReport NetLog::Load( const std::string &text ) {
	LoadReport r; size_t pos = 0;
	while ( pos < text.size() ) {
		size_t nl = text.find( '\n', pos ); bool torn = nl == std::string::npos; std::string line = text.substr( pos, torn ? std::string::npos : nl - pos ); pos = torn ? text.size() : nl + 1; if ( line.empty() ) continue; r.lines++;
		NetEvent e; if ( !DecodeEvent( line, e ) ) { if ( torn ) r.ignoredTail++; else r.rejected++; continue; }
		AddResult a = Add( e ); if ( a == AddResult::Added || a == AddResult::Pending || a == AddResult::Duplicate ) r.accepted++; else r.rejected++;
	}
	return r;
}
bool NetLog::SaveFile( const std::string &path, std::string &err ) const {
	namespace fs = std::filesystem; std::string tmp = path + ".tmp"; { std::ofstream f( tmp, std::ios::binary | std::ios::trunc ); if ( !f ) { err = "cannot write " + tmp; return false; } f << Serialize(); f.flush(); if ( !f ) { err = "write failed"; return false; } }
	std::error_code ec; fs::rename( tmp, path, ec ); if ( ec ) { err = ec.message(); return false; } return true;
}
NetLog::LoadReport NetLog::LoadFile( const std::string &path, std::string &err ) { std::ifstream f( path, std::ios::binary ); if ( !f ) { err = "cannot read " + path; return {}; } std::stringstream ss; ss << f.rdbuf(); return Load( ss.str() ); }
}

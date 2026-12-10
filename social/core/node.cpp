#include "node.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gl/identity.h>
#include <gl/json.h>
#include <openssl/rand.h>
namespace fs = std::filesystem;
namespace gl::social::core {
struct Node::Scope { Node &n; std::unique_lock<std::mutex> lk; explicit Scope( Node &x ) : n( x ), lk( x.mu_ ) {} ~Scope() { auto ev = std::move( n.pending_ ); n.pending_.clear(); lk.unlock(); for ( auto &f : ev ) f(); } };
static std::string Q( const std::string &s ) { return "\"" + JsonEscape( s ) + "\""; }
static bool Hex( const std::string &s, size_t n ) { if ( s.size() != n ) return false; for ( char c : s ) if ( !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) ) ) return false; return true; }
static std::string CleanName( std::string s ) { std::string o; for ( unsigned char c : s ) if ( c >= 32 && c != 127 ) o += char( c ); if ( o.size() > 64 ) o.resize( 64 ); return o; }
static std::string DmRoomId( const std::string &a, const std::string &b ) { return "dm-" + Sha256Hex( a < b ? a + b : b + a ).substr( 0, 32 ); }
static bool GroupId( const std::string &r ) { return r.size() == 18 && r.compare( 0, 2, "g-" ) == 0 && Hex( r.substr( 2 ), 16 ); }
static std::string ReadAll( const std::string &p ) { std::ifstream f( p, std::ios::binary ); return std::string( ( std::istreambuf_iterator<char>( f ) ), {} ); }
static void WriteAtomic( const std::string &p, const std::string &s ) { std::string t = p + ".tmp"; { std::ofstream f( t, std::ios::binary | std::ios::trunc ); f << s; } std::error_code ec; fs::rename( t, p, ec ); }

Node::Node( Identity &id, NodeConfig cfg, Transport &tr, NodeEvents ev )
	: id_( id ), cfg_( std::move( cfg ) ), tr_( tr ), ev_( std::move( ev ) ), me_( id.PublicHex() ), store_( cfg_.dataDir + "/chat" ), blobs_( cfg_.dataDir + "/blobs" ), seeder_( blobs_ ) { blobs_.SetClock( [this] { return Now(); } ); LoadState(); InitNet(); }
Node::~Node() {}
int64_t Node::Now() const { return cfg_.now ? cfg_.now() : int64_t( std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::system_clock::now().time_since_epoch() ).count() ); }
std::string Node::RandHex( int n ) const { std::string b( n, '\0' ); RAND_bytes( (unsigned char *)&b[0], n ); return ToHex( (const unsigned char *)b.data(), b.size() ); }

// ------------------------------------------------------------------ persistence
void Node::SaveContacts() {
	std::string s = "["; bool f = true; for ( auto &kv : contacts_ ) { auto &c = kv.second; s += ( f ? "" : "," ) + std::string( "{\"key\":" ) + Q( c.key ) + ",\"name\":" + Q( c.name ) + ",\"addr\":" + Q( c.addr ) + ",\"pfp\":" + Q( c.pfpId ) + "}"; f = false; } WriteAtomic( cfg_.dataDir + "/contacts.json", s + "]" );
}
void Node::SaveRoomsFile() { std::vector<StoredRoom> v; for ( auto &kv : rooms_ ) v.push_back( kv.second ); store_.SaveRooms( v ); }
void Node::SaveSets() {
	std::string s = "{\"userPaused\":["; bool f = true; for ( auto &x : userPaused_ ) { s += ( f ? "" : "," ) + Q( x ); f = false; } s += "],\"uploadPaused\":["; f = true; for ( auto &x : uploadPaused_ ) { s += ( f ? "" : "," ) + Q( x ); f = false; } WriteAtomic( cfg_.dataDir + "/sets.json", s + "]}" );
}
void Node::SaveOutboxLine( const std::string &line ) { std::ofstream f( cfg_.dataDir + "/outbox.jsonl", std::ios::binary | std::ios::app ); f << line << "\n"; }
void Node::AddOutbox( const std::string &key, const std::string &room, const std::string &id ) { if ( outbox_[key].emplace( id, room ).second ) SaveOutboxLine( "{\"op\":\"add\",\"to\":" + Q( key ) + ",\"room\":" + Q( room ) + ",\"id\":" + Q( id ) + "}" ); }
void Node::DelOutbox( const std::string &key, const std::string &id ) { auto it = outbox_.find( key ); if ( it == outbox_.end() || !it->second.erase( id ) ) return; if ( it->second.empty() ) outbox_.erase( it ); SaveOutboxLine( "{\"op\":\"del\",\"to\":" + Q( key ) + ",\"id\":" + Q( id ) + "}" ); }
void Node::LoadState() {
	std::error_code ec; fs::create_directories( cfg_.dataDir, ec );
	{ Json j; if ( ParseJson( ReadAll( cfg_.dataDir + "/contacts.json" ), j ) && j.type == Json::Arr ) for ( auto &c : j.a ) { Contact k; k.key = c.str( "key" ); if ( !Hex( k.key, 64 ) ) continue; k.name = CleanName( c.str( "name" ) ); k.addr = c.str( "addr" ); k.pfpId = c.str( "pfp" ); contacts_[k.key] = k; } }
	for ( auto &r : store_.LoadRooms() ) rooms_[r.id] = r;
	for ( auto &r : rooms_ ) if ( r.second.group && !r.second.pic.empty() ) { Manifest m; std::string e; if ( ManifestFromJson2( r.second.pic, m, e ) && m.size <= cfg_.maxPfpBytes && blobs_.Open( m, e ) ) { Offer &o = offers_[m.id]; if ( o.m.id.empty() ) o.m = m; o.isPublic = true; } }   // a group picture is available again right after a restart
	{ std::ifstream f( cfg_.dataDir + "/outbox.jsonl", std::ios::binary ); std::string l; while ( std::getline( f, l ) ) { Json j; if ( !ParseJson( l, j ) ) continue; std::string op = j.str( "op" ), to = j.str( "to" ), id = j.str( "id" ); if ( op == "add" ) outbox_[to][id] = j.str( "room" ); else if ( op == "del" && outbox_.count( to ) ) { outbox_[to].erase( id ); if ( outbox_[to].empty() ) outbox_.erase( to ); } } }
	{ Json j; if ( ParseJson( ReadAll( cfg_.dataDir + "/sets.json" ), j ) && j.type == Json::Obj ) { if ( auto *a = j.get( "userPaused" ) ) for ( auto &x : a->a ) userPaused_.insert( x.s ); if ( auto *a = j.get( "uploadPaused" ) ) for ( auto &x : a->a ) uploadPaused_.insert( x.s ); } }
	for ( auto &x : uploadPaused_ ) { size_t p = x.find( '|' ); if ( p == std::string::npos ) continue; std::string id = x.substr( 0, p ), who = x.substr( p + 1 ); if ( who == "*" ) seeder_.Pause( id ); else seeder_.PausePeer( id, who ); }
	// offers from the history; anything the user clicked before (its cache entry exists) is resumed, paused if they had paused it
	for ( auto &kv : rooms_ ) for ( auto &m : store_.Load( kv.first ) ) {
		if ( m.manifestJson.empty() ) continue; Json j; Manifest mf; std::string err; if ( !ParseJson( m.manifestJson, j ) || !ManifestFromJson( j, mf, err ) ) continue;
		RegisterOffer( mf, kv.first, m.from, m.from == me_ );
	}
	for ( auto &kv : offers_ ) { if ( !fs::exists( cfg_.dataDir + "/blobs/" + kv.first + ".json", ec ) ) continue; std::string err;
		if ( kv.second.mine ) blobs_.Open( kv.second.m, err ); else if ( Transfer *t = GetTransfer( kv.first, true ) ) { t->Start( err ); if ( userPaused_.count( kv.first ) ) t->Pause(); } }
}

// ------------------------------------------------------------------ links and the handshake
Node::Link *Node::LinkOf( const std::string &key ) { auto k = keyLink_.find( key ); if ( k == keyLink_.end() ) return nullptr; auto l = links_.find( k->second ); return l == links_.end() || !l->second.authed ? nullptr : &l->second; }
bool Node::IsOnline( const std::string &key ) { Scope s( *this ); return LinkOf( key ) != nullptr; }
void Node::SendCtl( int link, const std::string &json ) { tr_.Send( link, EncodeFrame( FrameKind::Json, json ) ); }
void Node::SendEnv( int link, Envelope e ) { e.ts = Now(); SignEnvelope( id_, e ); tr_.Send( link, EncodeFrame( FrameKind::Json, EncodeEnvelope( e ) ) ); }
void Node::SendTo( const std::string &key, const std::string &json ) { if ( Link *l = LinkOf( key ) ) SendCtl( l->id, json ); }
void Node::CloseLink( int link, const char * ) { auto it = links_.find( link ); if ( it == links_.end() ) return; Link l = std::move( it->second ); links_.erase( it ); tr_.Close( link );
	if ( l.authed && keyLink_.count( l.key ) && keyLink_[l.key] == link ) { keyLink_.erase( l.key ); std::string k = l.key; CallLinkLost( k ); if ( net_ ) net_->PeerDown( k ); for ( auto &t : transfers_ ) t.second->PeerOffline( k ); Emit( [this, k] { if ( ev_.presence ) ev_.presence( k, false ); } ); } }
void Node::OnLinkOpen( int link, bool outgoing ) {
	Scope s( *this ); Link &l = links_[link]; l.id = link; l.outgoing = outgoing; l.open = true; l.nonceMine = RandHex( 16 ); SendCtl( link, "{\"k\":\"hi\",\"v\":1,\"nonce\":" + Q( l.nonceMine ) + "}" );
}
void Node::OnLinkClosed( int link ) { Scope s( *this ); auto it = links_.find( link ); if ( it == links_.end() ) return; Link l = std::move( it->second ); links_.erase( it );
	if ( l.authed && keyLink_.count( l.key ) && keyLink_[l.key] == link ) { keyLink_.erase( l.key ); std::string k = l.key; CallLinkLost( k ); if ( net_ ) net_->PeerDown( k ); for ( auto &t : transfers_ ) t.second->PeerOffline( k ); Emit( [this, k] { if ( ev_.presence ) ev_.presence( k, false ); } ); } }
void Node::OnBytes( int link, const char *d, size_t n ) {
	Scope s( *this ); auto it = links_.find( link ); if ( it == links_.end() ) return; std::vector<FrameReader::Frame> frames;
	if ( !it->second.rd.Feed( d, n, frames ) ) { CloseLink( link, "bad frame" ); return; }
	for ( auto &f : frames ) { auto l = links_.find( link ); if ( l == links_.end() ) return; Handle( l->second, f ); }
}
void Node::Handle( Link &l, const FrameReader::Frame &f ) {
	if ( f.kind == FrameKind::Piece ) { if ( !l.authed ) { CloseLink( l.id, "piece before auth" ); return; } HandlePiece( l, f.payload ); return; }
	Json j; if ( !ParseJson( f.payload, j ) || j.type != Json::Obj ) { CloseLink( l.id, "bad json" ); return; }
	std::string k = j.str( "k" );
	if ( k == "hi" ) { HandleHi( l, f.payload ); return; }
	if ( j.get( "v" ) && k.empty() ) { HandleEnvelope( l, f.payload ); return; }
	if ( !l.authed ) { CloseLink( l.id, "not authenticated" ); return; }
	HandleCtl( l, j, f.payload );
}
std::string Node::AuthBody( const std::string &nonce ) const { return "{\"nonce\":" + Q( nonce ) + ",\"name\":" + Q( cfg_.name ) + ( myPfpJson_.empty() ? "" : ",\"pfp\":" + myPfpJson_ ) + "}"; }
void Node::HandleHi( Link &l, const std::string &json ) {
	Json j; ParseJson( json, j ); std::string n = j.str( "nonce" ); if ( l.gotHi || j.num( "v" ) != 1 || !Hex( n, 32 ) ) { CloseLink( l.id, "bad hi" ); return; }
	l.gotHi = true; l.nonceTheirs = n; Envelope e; e.type = "auth"; e.id = RandHex( 8 ); e.body = AuthBody( n ); SendEnv( l.id, e ); l.sentAuth = true;   // signed answer to THEIR nonce: proves we hold our key right now
}
void Node::HandleEnvelope( Link &l, const std::string &json ) {
	Envelope e; std::string err; if ( !DecodeEnvelope( json, e, err ) ) { CloseLink( l.id, "bad envelope" ); return; }
	if ( !VerifyEnvelope( e, Now(), cfg_.maxSkewMs ) ) { CloseLink( l.id, "bad signature or clock" ); return; }
	Json body; if ( !ParseJson( e.body, body ) || body.type != Json::Obj ) { CloseLink( l.id, "bad body" ); return; }
	if ( e.type == "auth" ) { if ( l.authed ) return; OnAuth( l, e, body ); return; }
	if ( !l.authed ) { CloseLink( l.id, "not authenticated" ); return; }
	if ( e.from != l.key ) { CloseLink( l.id, "message not from the authenticated key" ); return; }   // nobody relays for anybody else
	if ( e.type == "msg" ) OnMsg( l, e, body ); else if ( e.type == "room" ) OnRoomCreate( l, e, body ); else if ( e.type == "leave" ) OnLeave( l, e ); else if ( e.type == "profile" ) OnProfile( l, e, body ); else if ( e.type == "call" ) OnCall( l, e, body ); else if ( e.type == "net" ) OnNet( l, e, body ); else if ( e.type == "watch" ) OnWatch( l, e, body ); else if ( e.type == "roompic" ) OnRoomPic( l, e, body );
}
void Node::OnAuth( Link &l, const Envelope &e, const Json &body ) {
	if ( !l.sentAuth || body.str( "nonce" ) != l.nonceMine ) { CloseLink( l.id, "auth does not answer our nonce" ); return; }   // a replayed auth from another session fails here
	if ( e.from == me_ ) { if ( !l.addr.empty() ) selfAddrs_.insert( l.addr ); CloseLink( l.id, "that is us" ); return; } if ( !l.expectKey.empty() && l.expectKey != e.from ) { CloseLink( l.id, "wrong key at that address" ); return; }
	l.key = e.from; l.authed = true;
	Contact &c = contacts_[l.key]; c.key = l.key; std::string nm = CleanName( body.str( "name" ) ); if ( !nm.empty() ) c.name = nm; if ( auto *p = body.get( "pfp" ) ) RegisterPfp( l.key, *p );
	// Only a connection explicitly dialled from the GameLink session peer list creates
	// an automatic direct room. Arbitrary authenticated incoming peers (or test/raw clients)
	// must not create rooms just by completing the identity handshake.
	if ( !l.addr.empty() && l.expectKey.empty() ) {
		c.addr = l.addr;   // remember the service-discovered address
		std::string dm = DmRoomId( me_, l.key );
		if ( !rooms_.count( dm ) ) { StoredRoom r; r.id = dm; r.members = { me_, l.key }; rooms_[dm] = r; SaveRoomsFile(); }
	}
	SaveContacts();
	// Both peers may discover each other and dial at the same time. Pick the same physical
	// TCP connection at both ends: the lexicographically smaller identity keeps its outgoing
	// connection, while the larger identity keeps the corresponding incoming connection.
	auto old = keyLink_.find( l.key ); int oldId = old != keyLink_.end() ? old->second : 0;
	if ( oldId && oldId != l.id ) {
		auto o = links_.find( oldId );
		if ( o != links_.end() ) {
			const bool preferOutgoing = me_ < l.key;
			const bool oldPreferred = o->second.outgoing == preferOutgoing;
			const bool newPreferred = l.outgoing == preferOutgoing;
			if ( oldPreferred && !newPreferred ) { CloseLink( l.id, "duplicate simultaneous connection" ); return; }
			o->second.authed = false; tr_.Close( oldId ); links_.erase( o );
		}
	}
	keyLink_[l.key] = l.id;
	std::string k = l.key; Emit( [this, k] { if ( ev_.presence ) ev_.presence( k, true ); if ( ev_.profile ) ev_.profile( k ); if ( ev_.rooms ) ev_.rooms(); } );
	FlushOutbox( k ); SendRoomPicsTo( k ); CallLinkBack( k ); ResendWatchTo( k );
	if ( net_ ) { std::string a = l.addr; if ( a.empty() ) { auto contact = contacts_.find( k ); if ( contact != contacts_.end() ) a = contact->second.addr; } net_->PeerUp( k, a ); }
}
void Node::EnsureLink( const std::string &key ) {
	if ( LinkOf( key ) ) return; auto c = contacts_.find( key ); if ( c == contacts_.end() || c->second.addr.empty() ) return;
	for ( auto &kv : links_ ) if ( kv.second.expectKey == key && !kv.second.authed ) return;   // already connecting
	int64_t now = Now(); auto lc = lastConnect_.find( key ); if ( lc != lastConnect_.end() && now - lc->second < cfg_.connectRetryMs ) return; lastConnect_[key] = now;
	int id = tr_.Connect( c->second.addr ); if ( id <= 0 ) return; Link &l = links_[id]; l.id = id; l.outgoing = true; l.expectKey = key;
}
void Node::SetPeerAddress( const std::string &key, const std::string &addr ) { Scope s( *this ); if ( !Hex( key, 64 ) || key == me_ || addr.size() > 100 ) return; Contact &c = contacts_[key]; c.key = key; if ( c.addr != addr ) { c.addr = addr; SaveContacts(); } }
void Node::ConnectAddress( const std::string &addr ) {
	Scope s( *this ); if ( addr.empty() || addr.size() > 100 || selfAddrs_.count( addr ) ) return;
	for ( auto &kv : links_ ) { if ( kv.second.addr == addr ) return; if ( kv.second.authed ) { auto c = contacts_.find( kv.second.key ); if ( c != contacts_.end() && c->second.addr == addr ) return; } }   // already connecting or connected there
	int64_t now = Now(); auto lc = lastConnect_.find( "@" + addr ); if ( lc != lastConnect_.end() && now - lc->second < cfg_.discoverRetryMs ) return; lastConnect_["@" + addr] = now;
	int id = tr_.Connect( addr ); if ( id <= 0 ) return; Link &l = links_[id]; l.id = id; l.outgoing = true; l.addr = addr;
}
std::vector<Contact> Node::Contacts() { Scope s( *this ); std::vector<Contact> v; for ( auto &kv : contacts_ ) v.push_back( kv.second ); return v; }
Contact Node::GetContact( const std::string &key ) { Scope s( *this ); auto c = contacts_.find( key ); return c == contacts_.end() ? Contact() : c->second; }
}

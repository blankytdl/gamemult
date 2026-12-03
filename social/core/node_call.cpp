// Node, part 3: voice-call signalling. A call belongs to a chat room (its id is derived from the room id, so two people starting at the same time
// land in the same call). Every control message is a SIGNED envelope of type "call" from an authenticated link, accepted only if both ends are
// members of the room. Joining sends our ephemeral X25519 key and UDP endpoint; each pair derives its own media keys (media/mediacrypto). A new
// ephemeral key is made every time a link comes back, so a restarted media sequence never reuses a key. Nothing here touches a microphone.
#include "node.h"
#include <algorithm>
#include <gl/identity.h>
#include <gl/json.h>
namespace gl::social::core {
struct Node::Scope { Node &n; std::unique_lock<std::mutex> lk; explicit Scope( Node &x ) : n( x ), lk( x.mu_ ) {} ~Scope() { auto ev = std::move( n.pending_ ); n.pending_.clear(); lk.unlock(); for ( auto &f : ev ) f(); } };
static std::string Q( const std::string &s ) { return "\"" + JsonEscape( s ) + "\""; }
static constexpr size_t kMaxCallPeers = 16;
static std::string ShareJson( const ShareState &s ) { return std::string( "{\"on\":" ) + ( s.on ? "true" : "false" ) + ",\"paused\":" + ( s.paused ? "true" : "false" ) + ",\"w\":" + std::to_string( s.w ) + ",\"h\":" + std::to_string( s.h ) + ",\"fps\":" + std::to_string( s.fps ) + "}"; }
static ShareState ParseShare( const Json &b ) {   // anything out of range or malformed is "not sharing"
	ShareState s; auto *o = b.get( "share" ); if ( !o || o->type != Json::Obj ) return s; auto *on = o->get( "on" ); auto *pa = o->get( "paused" ); if ( !on || on->type != Json::Bool || !on->b ) return s;
	double w = o->num( "w" ), h = o->num( "h" ), f = o->num( "fps" ); if ( !( w >= 0 && w <= 16384 && h >= 0 && h <= 16384 && f >= 0 && f <= 240 ) ) return s; s.on = true; s.paused = pa && pa->type == Json::Bool && pa->b; s.w = int( w ); s.h = int( h ); s.fps = int( f ); return s;
}
static bool IsV4( const std::string &h ) { int parts = 0, v = -1; for ( char c : h + "." ) { if ( c >= '0' && c <= '9' ) { v = ( v < 0 ? 0 : v ) * 10 + ( c - '0' ); if ( v > 255 ) return false; } else if ( c == '.' ) { if ( v < 0 ) return false; ++parts; v = -1; } else return false; } return parts == 4; }
std::string Node::CallId( const std::string &room ) { return Sha256Hex( "gamelink-call|" + room ).substr( 0, 16 ); }
void Node::EmitCall( CallEvent ev ) { Emit( [this, ev] { if ( ev_.call ) ev_.call( ev ); } ); }
void Node::SetMediaEndpoint( const std::string &host, int port ) { Scope s( *this ); if ( port < 0 || port > 65535 || ( port && !IsV4( host ) ) ) { mediaHost_.clear(); mediaPort_ = 0; return; } mediaHost_ = host; mediaPort_ = port; }
std::string Node::CallRoom() { Scope s( *this ); return callRoom_; }
CallInfo Node::Call( const std::string &room ) {
	Scope s( *this ); CallInfo ci; ci.room = room; auto it = calls_.find( room ); if ( it == calls_.end() ) return ci; const CallRec &r = it->second;
	if ( r.me ) { ci.joined = true; ci.participants.push_back( { me_, true, true } ); }
	for ( auto &kv : r.peers ) if ( kv.second.joined ) ci.participants.push_back( { kv.first, false, kv.second.connected && kv.second.keyed, kv.second.muted, kv.second.deaf, kv.second.share } );
	ci.known = !ci.participants.empty(); return ci;
}
bool Node::KeyCallPeer( CallRec &r, CPeer &p ) {   // (re)derive this pair's media keys from our ephemeral and their announced one
	p.keyed = false; p.sendKey.clear(); p.recvKey.clear(); if ( !p.hasEph || p.theirPub.size() != 32 || p.port <= 0 ) return false;
	if ( !media::DeriveKeys( p.eph.priv, p.theirPub, CallId( r.room ), me_ < p.key, p.sendKey, p.recvKey ) ) return false; p.keyed = true; return true;
}
void Node::SendCallJoin( CallRec &r, CPeer &p, bool re ) {
	Link *l = LinkOf( p.key ); if ( !l || !p.hasEph || !mediaPort_ ) return; Envelope e; e.type = "call"; e.room = r.room; e.id = RandHex( 8 );
	e.body = "{\"op\":\"join\",\"call\":" + Q( CallId( r.room ) ) + ",\"ctr\":" + std::to_string( NextCtr( r ) ) + ",\"pub\":" + Q( media::ToHex( p.eph.pub ) ) + ",\"host\":" + Q( mediaHost_ ) + ",\"port\":" + std::to_string( mediaPort_ ) + ",\"idx\":" + std::to_string( r.myIdx ) + ",\"re\":" + ( re ? "true" : "false" ) + ",\"muted\":" + ( myMuted_ ? "true" : "false" ) + ",\"deaf\":" + ( myDeaf_ ? "true" : "false" ) + ",\"share\":" + ShareJson( myShare_ ) + "}";
	SendEnv( l->id, e );
}
bool Node::JoinCall( const std::string &room, std::string &err ) {
	Scope s( *this ); if ( !mediaPort_ ) { err = "voice is not available (no media address)"; return false; } auto rm = rooms_.find( room ); if ( rm == rooms_.end() || !Member( room, me_ ) ) { err = "not a member of that chat"; return false; }
	if ( !callRoom_.empty() && callRoom_ != room ) { err = "already in a call in another chat"; return false; } if ( callRoom_ == room ) return true;
	CallRec &r = calls_[room]; r.room = room; r.me = true; callRoom_ = room; /* the counter is NOT reset: it only ever grows, so a rejoin is never mistaken for a replay */ std::string rnd = RandHex( 2 ); r.myIdx = uint16_t( std::stoi( rnd, nullptr, 16 ) ); if ( !r.myIdx ) r.myIdx = 1; size_t n = 0;
	for ( auto &m : rm->second.members ) { if ( m == me_ || ++n > kMaxCallPeers ) continue; CPeer &p = r.peers[m]; p.key = m; media::NewEphemeral( p.eph ); p.hasEph = true; p.connected = LinkOf( m ) != nullptr; p.keyed = false; p.tries = 0; p.lostAt = p.connected ? 0 : Now(); p.nextTry = Now();
		if ( p.connected ) SendCallJoin( r, p, false ); else EnsureLink( m ); }
	CallEvent ev; ev.kind = CallEvent::Changed; ev.room = room; EmitCall( ev ); return true;
}
void Node::LeaveCallLocked() {
	if ( callRoom_.empty() ) return; myShare_ = ShareState(); /* never keep announcing a share after leaving */ std::string room = callRoom_; callRoom_.clear(); auto it = calls_.find( room ); if ( it == calls_.end() ) return; CallRec &r = it->second;
	for ( auto &kv : r.peers ) if ( Link *l = LinkOf( kv.first ) ) { Envelope e; e.type = "call"; e.room = room; e.id = RandHex( 8 ); e.body = "{\"op\":\"leave\",\"call\":" + Q( CallId( room ) ) + ",\"ctr\":" + std::to_string( NextCtr( r ) ) + "}"; SendEnv( l->id, e ); }
	r.me = false; for ( auto &kv : r.peers ) { CPeer &p = kv.second; p.sendKey.assign( p.sendKey.size(), '\0' ); p.recvKey.assign( p.recvKey.size(), '\0' ); p.sendKey.clear(); p.recvKey.clear(); p.keyed = false; p.hasEph = false; p.eph = media::Ephemeral(); }
	bool any = false; for ( auto &kv : r.peers ) any = any || kv.second.joined; if ( !any ) calls_.erase( it );
	CallEvent ev; ev.kind = CallEvent::Left; ev.room = room; EmitCall( ev );
}
void Node::SetCallReconnect( int64_t ms ) { Scope s( *this ); cfg_.callReconnectMs = ms < 0 ? 0 : ms; }
void Node::SetCallState( bool muted, bool deaf ) {
	Scope s( *this ); myMuted_ = muted; myDeaf_ = deaf; if ( callRoom_.empty() ) return; auto it = calls_.find( callRoom_ ); if ( it == calls_.end() ) return; CallRec &r = it->second;
	for ( auto &kv : r.peers ) if ( kv.second.joined ) if ( Link *l = LinkOf( kv.first ) ) { Envelope e; e.type = "call"; e.room = r.room; e.id = RandHex( 8 ); e.body = "{\"op\":\"state\",\"call\":" + Q( CallId( r.room ) ) + ",\"ctr\":" + std::to_string( NextCtr( r ) ) + ",\"muted\":" + ( muted ? "true" : "false" ) + ",\"deaf\":" + ( deaf ? "true" : "false" ) + ",\"share\":" + ShareJson( myShare_ ) + "}"; SendEnv( l->id, e ); }
}
void Node::SetShareState( const ShareState &st ) {
	Scope s( *this ); ShareState n = st; if ( !n.on ) n = ShareState(); n.w = std::clamp( n.w, 0, 16384 ); n.h = std::clamp( n.h, 0, 16384 ); n.fps = std::clamp( n.fps, 0, 240 ); myShare_ = n; if ( callRoom_.empty() ) return; auto it = calls_.find( callRoom_ ); if ( it == calls_.end() ) return; CallRec &r = it->second;
	for ( auto &kv : r.peers ) if ( kv.second.joined ) if ( Link *l = LinkOf( kv.first ) ) { Envelope e; e.type = "call"; e.room = r.room; e.id = RandHex( 8 ); e.body = "{\"op\":\"state\",\"call\":" + Q( CallId( r.room ) ) + ",\"ctr\":" + std::to_string( NextCtr( r ) ) + ",\"muted\":" + ( myMuted_ ? "true" : "false" ) + ",\"deaf\":" + ( myDeaf_ ? "true" : "false" ) + ",\"share\":" + ShareJson( myShare_ ) + "}"; SendEnv( l->id, e ); }
}
void Node::RequestKeyframe( const std::string &key ) {
	Scope s( *this ); if ( callRoom_.empty() ) return; auto it = calls_.find( callRoom_ ); if ( it == calls_.end() ) return; CallRec &r = it->second; auto p = r.peers.find( key ); if ( p == r.peers.end() || !p->second.joined || !p->second.share.on ) return;
	int64_t now = Now(); if ( now - p->second.lastKfReq < 300 ) return; p->second.lastKfReq = now; Link *l = LinkOf( key ); if ( !l ) return; Envelope e; e.type = "call"; e.room = r.room; e.id = RandHex( 8 ); e.body = "{\"op\":\"kfreq\",\"call\":" + Q( CallId( r.room ) ) + ",\"ctr\":" + std::to_string( NextCtr( r ) ) + "}"; SendEnv( l->id, e );
}
void Node::LeaveCall() { Scope s( *this ); LeaveCallLocked(); }
void Node::DropCallPeer( const std::string &room, const std::string &key, const char *reason ) {
	auto it = calls_.find( room ); if ( it == calls_.end() ) return; auto p = it->second.peers.find( key ); if ( p == it->second.peers.end() ) return; bool was = p->second.joined; it->second.peers.erase( p );
	CallEvent ev; ev.kind = CallEvent::PeerLeft; ev.room = room; ev.peer = key; ev.reason = reason; if ( was || it->second.me ) EmitCall( ev );
	bool any = false; for ( auto &kv : it->second.peers ) any = any || kv.second.joined; if ( !any && !it->second.me ) { calls_.erase( it ); CallEvent end; end.kind = CallEvent::Changed; end.room = room; EmitCall( end ); }
}
void Node::OnCall( Link &l, const Envelope &e, const Json &b ) {
	const std::string &room = e.room; if ( !Member( room, me_ ) || !Member( room, l.key ) ) return;   // only members of the chat may take part in its call
	std::string op = b.str( "op" ); if ( b.str( "call" ) != CallId( room ) ) return; double ctr = b.num( "ctr" ); if ( !( ctr >= 1 && ctr < 9e15 ) ) return;
	if ( op != "join" && op != "leave" && op != "state" && op != "kfreq" ) return; int64_t skew = Now() - e.ts; if ( skew > 60000 || skew < -60000 ) return;   // call messages must be fresh
	auto cr = calls_.find( room ); if ( cr == calls_.end() ) { if ( op == "leave" ) return; CallRec nr; nr.room = room; cr = calls_.emplace( room, nr ).first; }
	CallRec &r = cr->second; if ( !r.peers.count( l.key ) && r.peers.size() >= kMaxCallPeers ) return; CPeer &p = r.peers[l.key]; p.key = l.key;
	if ( uint64_t( ctr ) <= p.lastCtr ) return;                          // replayed or reordered control message
	p.lastCtr = uint64_t( ctr );
	auto flag = [&]( const char *k ) { auto *v = b.get( k ); return v && v->type == Json::Bool && v->b; };
	if ( op == "kfreq" ) { if ( !p.joined || !r.me || !myShare_.on ) return; int64_t now = Now(); if ( now - p.lastKfReq < 250 ) return; p.lastKfReq = now; CallEvent ev; ev.kind = CallEvent::KeyframeRequested; ev.room = room; ev.peer = l.key; EmitCall( ev ); return; }   // only a call participant, only while we are sharing
	if ( op == "state" ) { if ( !p.joined ) return; bool m = flag( "muted" ), d = flag( "deaf" ); ShareState sh = ParseShare( b ); bool shareChanged = sh.on != p.share.on || sh.paused != p.share.paused || sh.w != p.share.w || sh.h != p.share.h || sh.fps != p.share.fps; if ( m != p.muted || d != p.deaf || shareChanged ) { p.muted = m; p.deaf = d; p.share = sh; CallEvent ev; ev.kind = shareChanged ? CallEvent::ShareChanged : CallEvent::Changed; ev.room = room; ev.peer = l.key; EmitCall( ev ); } return; }
	if ( op == "leave" ) {
		bool was = p.joined; p.joined = false; p.share = ShareState(); p.keyed = false; p.sendKey.clear(); p.recvKey.clear(); p.theirPub.clear(); p.hasEph = false; p.eph = media::Ephemeral();
		CallEvent ev; ev.kind = CallEvent::PeerLeft; ev.room = room; ev.peer = l.key; ev.reason = "left"; if ( was ) EmitCall( ev );
		bool any = false; for ( auto &kv : r.peers ) any = any || kv.second.joined; if ( !any && !r.me ) { calls_.erase( room ); CallEvent end; end.kind = CallEvent::Changed; end.room = room; EmitCall( end ); } return;
	}
	std::string pubHex = b.str( "pub" ), host = b.str( "host" ), raw; double port = b.num( "port" ), idx = b.num( "idx" ); auto *rb = b.get( "re" ); bool re = rb && rb->type == Json::Bool && rb->b;
	bool hostOk = cfg_.mediaHostOk ? cfg_.mediaHostOk( host ) : IsV4( host );
	if ( !media::FromHex( pubHex, raw ) || raw.size() != 32 || !hostOk || !IsV4( host ) || !( port >= 1024 && port <= 65535 ) || !( idx >= 1 && idx <= 65535 ) ) { if ( !p.joined && !r.me ) calls_.erase( room ); return; }   // malformed: ignore
	bool wasJoined = p.joined; p.muted = flag( "muted" ); p.deaf = flag( "deaf" ); p.share = ParseShare( b ); p.joined = true; p.connected = true; p.theirPub = raw; p.host = host; p.port = int( port ); p.theirIdx = uint16_t( idx ); p.lostAt = 0; p.tries = 0;
	if ( r.me ) {
		if ( !p.hasEph ) { media::NewEphemeral( p.eph ); p.hasEph = true; }
		if ( KeyCallPeer( r, p ) ) { CallEvent ev; ev.kind = CallEvent::PeerKeyed; ev.room = room; ev.peer = l.key; ev.media = { l.key, p.host, p.port, r.myIdx, p.theirIdx, p.sendKey, p.recvKey }; EmitCall( ev ); }
		if ( !re ) SendCallJoin( r, p, true );                         // they need our key too; replies are marked so nobody answers a reply
	}
	if ( !wasJoined ) { CallEvent ev; ev.kind = CallEvent::Changed; ev.room = room; ev.peer = l.key; EmitCall( ev ); }
}
void Node::CallLinkLost( const std::string &key ) {
	for ( auto it = calls_.begin(); it != calls_.end(); ) {
		CallRec &r = it->second; auto p = r.peers.find( key ); if ( p == r.peers.end() ) { ++it; continue; } CPeer &c = p->second;
		if ( !r.me ) { bool was = c.joined; std::string room = r.room; r.peers.erase( p ); CallEvent ev; ev.kind = CallEvent::PeerLeft; ev.room = room; ev.peer = key; ev.reason = "disconnected"; if ( was ) EmitCall( ev ); bool any = false; for ( auto &kv : r.peers ) any = any || kv.second.joined; if ( !any ) { it = calls_.erase( it ); CallEvent end; end.kind = CallEvent::Changed; end.room = room; EmitCall( end ); continue; } ++it; continue; }
		if ( c.joined || c.keyed ) { c.connected = false; c.keyed = false; c.sendKey.clear(); c.recvKey.clear(); c.hasEph = false; c.eph = media::Ephemeral(); c.lastCtr = 0; c.share = ShareState(); c.lostAt = Now(); c.tries = 0; c.nextTry = Now() + 1000;   // stale keys die with the link
			CallEvent ev; ev.kind = CallEvent::PeerLost; ev.room = r.room; ev.peer = key; EmitCall( ev ); }
		++it;
	}
}
void Node::CallLinkBack( const std::string &key ) {
	if ( callRoom_.empty() ) return; auto it = calls_.find( callRoom_ ); if ( it == calls_.end() ) return; CallRec &r = it->second; auto p = r.peers.find( key ); if ( p == r.peers.end() || !Member( r.room, key ) ) return;
	CPeer &c = p->second; media::NewEphemeral( c.eph ); c.hasEph = true; c.connected = true; c.keyed = false; c.lostAt = 0; c.tries = 0; SendCallJoin( r, c, false );   // fresh key pair: never reuse the old one
}
void Node::TickCalls() {
	if ( callRoom_.empty() ) return; auto it = calls_.find( callRoom_ ); if ( it == calls_.end() ) return; CallRec &r = it->second; int64_t now = Now(); std::vector<std::string> drop;
	for ( auto &kv : r.peers ) { CPeer &p = kv.second; if ( p.connected || !p.lostAt ) continue;
		if ( now - p.lostAt > cfg_.callReconnectMs ) { drop.push_back( kv.first ); continue; }
		if ( now >= p.nextTry ) { EnsureLink( kv.first ); int64_t back = std::min<int64_t>( 1000LL << std::min( p.tries, 5 ), 16000 ); int64_t jitter = int64_t( std::stoi( RandHex( 2 ), nullptr, 16 ) ) * back / 1020; p.nextTry = now + back + jitter; ++p.tries; } }   // 1,2,4,8,16 s (+ up to 25 % jitter), bounded by the overall timeout
	for ( auto &k : drop ) DropCallPeer( r.room, k, "reconnect timed out" );
}
}

#include "netsync.h"
#include <gl/json.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
namespace gl::social::core {
using gl::Json; using gl::ParseJson; using gl::JsonEscape;
namespace fs = std::filesystem;
static std::string Q( const std::string &s ) { return "\"" + JsonEscape( s ) + "\""; }
static bool IsHex64( const std::string &s ) { if ( s.size() != 64 ) return false; for ( char c : s ) if ( !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) ) ) return false; return true; }
static std::string Clean( const std::string &s, size_t max ) { std::string o; for ( unsigned char c : s ) { if ( c < 32 || c == 127 ) continue; o += (char)c; if ( o.size() >= max ) break; } return o; }
static bool ReadAll( const std::string &p, std::string &out ) { std::ifstream f( p, std::ios::binary ); if ( !f ) return false; std::ostringstream ss; ss << f.rdbuf(); out = ss.str(); return true; }
static bool WriteAtomic( const std::string &p, const std::string &data ) { std::string t = p + ".tmp"; { std::ofstream f( t, std::ios::binary | std::ios::trunc ); if ( !f ) return false; f << data; f.flush(); if ( !f ) return false; } std::error_code ec; fs::rename( t, p, ec ); return !ec; }

NetSync::NetSync( NetCrypto crypto, NetSyncHooks hooks, std::string selfKey, NetSigner signer, std::string dir ) : c_( std::move( crypto ) ), h_( std::move( hooks ) ), self_( std::move( selfKey ) ), dir_( std::move( dir ) ), sign_( std::move( signer ) ) {
	if ( dir_.empty() ) return; std::string meta; if ( !ReadAll( dir_ + "/net.json", meta ) ) return; Json j; if ( !ParseJson( meta, j ) || j.type != Json::Obj ) return; myName_ = j.str( "name" );
	std::string id = j.str( "net" ); if ( id.empty() ) { std::string ex = j.str( "expect" ); if ( IsHex64( ex ) ) { expect_ = ex; log_ = std::make_unique<NetLog>( c_ ); } return; }
	if ( !IsHex64( id ) ) return; log_ = std::make_unique<NetLog>( c_ ); std::string err; log_->LoadFile( dir_ + "/net-" + id + ".log", err );
	if ( log_->State().netId != id ) { log_ = std::make_unique<NetLog>( c_ ); expect_ = id; }   // the database is gone or unusable: ask the other members for it again (we are still a member in THEIR copy)
	else Elect();
}
bool NetSync::Create( const std::string &netName, const std::string &myName, std::string &err ) {
	if ( Active() || Waiting() ) { err = "This PC is already in a network. Leave it first."; return false; }
	NetEvent g; if ( !NetLog::MakeGenesis( c_, self_, sign_, Clean( netName, 64 ), Clean( myName, 64 ), Now(), g ) ) { err = "Could not sign the network's first event."; return false; }
	auto l = std::make_unique<NetLog>( c_ ); if ( l->Add( g ) != AddResult::Added ) { err = "The network's first event was refused."; return false; }
	log_ = std::move( l ); myName_ = Clean( myName, 64 ); dirty_ = true;
	if ( persist && !dir_.empty() ) { std::error_code ec; fs::create_directories( dir_, ec ); WriteAtomic( dir_ + "/net.json", "{\"net\":" + Q( g.id ) + ",\"name\":" + Q( myName_ ) + "}" ); }
	Save( true ); Elect(); Touch(); return true;
}
bool NetSync::Expect( const std::string &netId, const std::string &myName, std::string &err ) {
	if ( Active() || Waiting() ) { err = "This PC is already in a network. Leave it first."; return false; } if ( !IsHex64( netId ) ) { err = "That is not a network id."; return false; }
	expect_ = netId; myName_ = Clean( myName, 64 ); log_ = std::make_unique<NetLog>( c_ ); lastJoinReq_ = 0;
	if ( persist && !dir_.empty() ) { std::error_code ec; fs::create_directories( dir_, ec ); WriteAtomic( dir_ + "/net.json", "{\"expect\":" + Q( netId ) + ",\"name\":" + Q( myName_ ) + "}" ); }
	for ( auto &kv : peers_ ) if ( kv.second.up ) { Hello( kv.first ); Send( kv.first, "{\"op\":\"joinreq\",\"net\":" + Q( expect_ ) + ",\"name\":" + Q( myName_ ) + "}" ); }
	Touch(); return true;
}
void NetSync::Forget() {
	std::string id = Active() ? log_->State().netId : expect_; if ( persist && !dir_.empty() ) { std::error_code ec; fs::remove( dir_ + "/net.json", ec ); if ( !id.empty() ) fs::remove( dir_ + "/net-" + id + ".log", ec ); }
	log_.reset(); expect_.clear(); coord_.clear(); joinReqs_.clear(); dirty_ = false; for ( auto &kv : peers_ ) { kv.second.fr.clear(); kv.second.dg.clear(); kv.second.claim.clear(); } Touch();
}
void NetSync::Touch() { if ( h_.changed && !inChanged_ ) { inChanged_ = true; h_.changed(); inChanged_ = false; } }
void NetSync::Save( bool force ) {
	if ( !persist || dir_.empty() || !Active() || ( !dirty_ && !force ) ) return; std::error_code ec; fs::create_directories( dir_, ec ); std::string err;
	if ( log_->SaveFile( dir_ + "/net-" + log_->State().netId + ".log", err ) ) { dirty_ = false; lastSave_ = Now(); }
}
std::string NetSync::Name( const std::string &key ) const { if ( !Active() ) return ""; auto &m = log_->State().members; auto it = m.find( key ); return it == m.end() ? "" : it->second.name; }
bool NetSync::Candidate( const std::string &key ) const {
	if ( !Active() || key.empty() ) return false; if ( (int)log_->RoleOf( key ) < (int)Role::Member ) return false; if ( key == self_ ) return true;
	auto it = peers_.find( key ); return it != peers_.end() && it->second.up && Now() - it->second.heard <= silentMs;
}
void NetSync::Elect() {
	if ( !Active() ) { if ( !coord_.empty() ) { coord_.clear(); } return; } const std::string &id = log_->State().netId; std::set<std::string> cand, pool;
	if ( Candidate( self_ ) ) cand.insert( self_ ); for ( auto &kv : peers_ ) if ( Candidate( kv.first ) ) cand.insert( kv.first );
	if ( Candidate( coord_ ) ) pool.insert( coord_ ); for ( auto &kv : peers_ ) if ( Candidate( kv.first ) && !kv.second.claim.empty() && Candidate( kv.second.claim ) ) pool.insert( kv.second.claim );
	if ( pool.empty() ) pool = cand; std::string best, bestRank; for ( auto &k : pool ) { std::string r = Rank( id, k, c_ ); if ( best.empty() || r < bestRank ) { best = k; bestRank = r; } }
	if ( best != coord_ ) { coord_ = best; Touch(); }
}
void NetSync::Hello( const std::string &key ) {
	auto it = peers_.find( key ); if ( it == peers_.end() || !it->second.up ) return; std::string id = Active() ? log_->State().netId : expect_; if ( id.empty() ) return; it->second.lastHello = Now();
	std::string fr = "{"; if ( Active() ) { bool first = true; for ( auto &kv : log_->Frontier() ) { if ( !first ) fr += ","; first = false; fr += Q( kv.first ) + ":" + std::to_string( kv.second ); } } fr += "}";
	Send( key, "{\"op\":\"hello\",\"net\":" + Q( id ) + ",\"fr\":" + fr + ",\"dg\":" + Q( Active() ? log_->Digest() : "" ) + ",\"coord\":" + Q( coord_ ) + ",\"n\":" + std::to_string( Active() ? log_->Size() : 0 ) + "}" );
}
void NetSync::SendEvents( const std::string &key, const std::vector<NetEvent> &evs ) {
	if ( !Active() || evs.empty() ) return; const std::string &id = log_->State().netId; size_t i = 0;
	while ( i < evs.size() ) { std::string b = "{\"op\":\"ev\",\"net\":" + Q( id ) + ",\"events\":["; size_t n = 0, bytes = 0; while ( i < evs.size() && n < batchEvents && bytes < ( 256u << 10 ) ) { std::string line = NetLog::EncodeEvent( evs[i] ); if ( n ) b += ","; b += Q( line ); bytes += line.size(); n++; i++; } b += "]}"; Send( key, b ); }
}
void NetSync::Push( const NetEvent &e, const std::string &except ) {
	if ( !Active() ) return; for ( auto &kv : peers_ ) { if ( !kv.second.up || kv.first == except ) continue; if ( log_->RoleOf( kv.first ) == Role::None ) continue; if ( kv.second.fr.empty() ) SendEvents( kv.first, log_->Missing( {} ) ); else SendEvents( kv.first, { e } ); }   // a peer that told us it holds nothing (a joiner who was just approved) gets the whole log now, not at its next retry
}
void NetSync::PeerUp( const std::string &key, const std::string &addr ) {
	if ( key == self_ || key.empty() ) return; Peer &p = peers_[key]; p.key = key; p.addr = addr; p.up = true; p.heard = Now(); p.fr.clear(); p.dg.clear();
	Hello( key ); if ( Waiting() ) { Send( key, "{\"op\":\"joinreq\",\"net\":" + Q( expect_ ) + ",\"name\":" + Q( myName_ ) + "}" ); } Elect(); Touch();
}
void NetSync::PeerDown( const std::string &key ) { auto it = peers_.find( key ); if ( it == peers_.end() ) return; it->second.up = false; it->second.claim.clear(); Elect(); Touch(); }
void NetSync::OnMessage( const std::string &key, const std::string &body ) {
	if ( key == self_ || body.size() > ( 4u << 20 ) ) return; Json j; if ( !ParseJson( body, j ) || j.type != Json::Obj ) return; std::string net = j.str( "net" ), id = Active() ? log_->State().netId : expect_; if ( id.empty() || net != id ) return;   // another network: not ours
	Peer &p = peers_[key]; p.key = key; if ( !p.up ) p.up = true; p.heard = Now(); std::string op = j.str( "op" );
	if ( op == "hello" ) OnHello( p, j ); else if ( op == "ev" ) OnEvents( p, j ); else if ( op == "ids" ) OnIds( p, j ); else if ( op == "joinreq" ) OnJoinReq( p, j );
}
void NetSync::OnHello( Peer &p, const Json &j ) {
	p.fr.clear(); if ( auto *f = j.get( "fr" ) ) if ( f->type == Json::Obj ) for ( auto &kv : f->o ) if ( kv.second.type == Json::Num && kv.second.n >= 0 && kv.second.n < 9e15 ) p.fr[kv.first] = (uint64_t)kv.second.n;
	p.dg = j.str( "dg" ); p.claim = j.str( "coord" ); if ( !Active() ) { return; }   // a joiner has nothing to give
	p.isMember = log_->RoleOf( p.key ) != Role::None; Elect();
	if ( !p.isMember ) { Touch(); return; }                                                                    // strangers get nothing from the log
	auto miss = log_->Missing( p.fr ); if ( !miss.empty() ) SendEvents( p.key, miss );
	if ( p.fr == log_->Frontier() && !p.dg.empty() && p.dg != log_->Digest() && Now() - lastRepair_ > 5000 ) {   // same events by seq, different state: a fork. Exchange exact id sets.
		lastRepair_ = Now(); std::string b = "{\"op\":\"ids\",\"net\":" + Q( log_->State().netId ) + ",\"ids\":["; bool first = true; size_t n = 0; for ( auto &id : log_->Ids() ) { if ( n++ > 20000 ) break; if ( !first ) b += ","; first = false; b += Q( id ); } b += "]}"; Send( p.key, b ); }
	if ( Now() - p.lastHello > 1000 ) Hello( p.key );                                                          // answer once, so both sides know each other's frontier
	Touch();
}
void NetSync::OnIds( Peer &p, const Json &j ) {
	if ( !Active() || log_->RoleOf( p.key ) == Role::None ) return; auto *a = j.get( "ids" ); if ( !a || a->type != Json::Arr ) return; std::set<std::string> theirs; for ( auto &v : a->a ) if ( v.type == Json::Str && v.s.size() == 64 ) theirs.insert( v.s );
	auto miss = log_->MissingIds( theirs ); if ( !miss.empty() ) SendEvents( p.key, miss );
}
void NetSync::OnEvents( Peer &p, const Json &j ) {
	auto *a = j.get( "events" ); if ( !a || a->type != Json::Arr || a->a.size() > 500 || !log_ ) return; std::vector<NetEvent> added; bool pending = false; bool wasActive = Active();
	for ( auto &v : a->a ) {
		if ( v.type != Json::Str ) continue; NetEvent e; if ( !NetLog::DecodeEvent( v.s, e ) ) continue;
		if ( !Active() ) { if ( !( e.type == "genesis" && e.id == expect_ ) ) continue; }   // the ONE genesis a joiner accepts: the network id from its invite
		else if ( log_->PendingCount() > 2000 && !log_->Has( e.id ) ) continue;
		AddResult r = log_->Add( e ); if ( r == AddResult::Added ) added.push_back( e ); else if ( r == AddResult::Pending ) pending = true;
	}
	if ( !wasActive && Active() ) { coord_.clear(); joinReqs_.erase( self_ ); if ( persist && !dir_.empty() ) WriteAtomic( dir_ + "/net.json", "{\"net\":" + Q( log_->State().netId ) + ",\"name\":" + Q( myName_ ) + "}" ); expect_.clear(); }
	if ( !added.empty() ) { dirty_ = true; lastSync_ = Now(); for ( auto &e : added ) { Push( e, p.key ); if ( e.type == "member.add" ) { try { Json b; if ( ParseJson( e.body, b ) ) joinReqs_.erase( b.str( "key" ) ); } catch ( ... ) {} } } Elect(); Touch(); }
	if ( pending && Now() - p.lastHello > 1000 ) Hello( p.key );                                                // a parent is missing: tell them what we hold, they will send the gap
}
void NetSync::OnJoinReq( Peer &p, const Json &j ) {
	if ( !Active() || (int)log_->RoleOf( self_ ) < (int)Role::Admin ) return; if ( log_->RoleOf( p.key ) != Role::None ) return;   // already a member / only admins keep the list
	if ( joinReqs_.size() >= 64 && !joinReqs_.count( p.key ) ) return; NetJoinRequest r; r.key = p.key; r.name = Clean( j.str( "name" ), 64 ); r.addr = p.addr; r.at = Now(); if ( r.name.empty() ) r.name = "New member";
	bool isNew = !joinReqs_.count( p.key ); joinReqs_[p.key] = r; if ( isNew ) Touch();
}
void NetSync::Tick() {
	int64_t now = Now(); if ( Waiting() && now - lastJoinReq_ >= joinRetryMs ) { lastJoinReq_ = now; for ( auto &kv : peers_ ) if ( kv.second.up ) { Hello( kv.first ); Send( kv.first, "{\"op\":\"joinreq\",\"net\":" + Q( expect_ ) + ",\"name\":" + Q( myName_ ) + "}" ); } }
	if ( Active() && now - lastBeat_ >= heartbeatMs ) { lastBeat_ = now; for ( auto &kv : peers_ ) if ( kv.second.up ) Hello( kv.first ); }
	if ( Active() ) { std::string before = coord_; Elect(); }
	for ( auto it = joinReqs_.begin(); it != joinReqs_.end(); ) { if ( now - it->second.at > 24 * 3600 * 1000LL ) { it = joinReqs_.erase( it ); } else ++it; }
	if ( dirty_ && now - lastSave_ >= saveDebounceMs ) Save( false );
}
bool NetSync::Publish( const std::string &type, const std::string &body, std::string &err ) {
	if ( !Active() ) { err = "This PC is not in a network yet."; return false; } NetEvent e; if ( !log_->Publish( self_, sign_, type, body, Now(), e, err ) ) return false;
	dirty_ = true; lastSync_ = Now(); Push( e, "" ); Elect(); Touch(); if ( persist ) Save( false ); return true;
}
bool NetSync::ApproveJoin( const std::string &key, Role role, std::string &err ) {
	auto it = joinReqs_.find( key ); if ( it == joinReqs_.end() ) { err = "There is no such join request."; return false; } if ( role == Role::Owner || role == Role::None ) { err = "Choose Guest, Member or Administrator."; return false; }
	std::string name = it->second.name; if ( !Publish( "member.add", BodyMemberAdd( key, name, role ), err ) ) return false; joinReqs_.erase( key ); Touch(); return true;
}
bool NetSync::RejectJoin( const std::string &key ) { bool had = joinReqs_.erase( key ) != 0; if ( had ) Touch(); return had; }
bool NetSync::RemoveMember( const std::string &key, std::string &err ) { return Publish( "member.remove", BodyMemberRemove( key ), err ); }
bool NetSync::SetRole( const std::string &key, Role r, std::string &err ) { return Publish( "role.set", BodyRoleSet( key, r ), err ); }
bool NetSync::CreateRoom( const std::string &name, const std::string &desc, bool g, std::string &roomId, std::string &err ) {
	if ( !Active() ) { err = "This PC is not in a network yet."; return false; } NetEvent e; if ( !log_->Publish( self_, sign_, "room.create", BodyRoomCreate( Clean( name, 64 ), Clean( desc, 256 ), g ), Now(), e, err ) ) return false;
	roomId = e.id; dirty_ = true; lastSync_ = Now(); Push( e, "" ); Touch(); return true;
}
bool NetSync::SendMessage( const std::string &room, const std::string &text, std::string &msgId, std::string &err ) {
	if ( !Active() ) { err = "This PC is not in a network yet."; return false; } if ( text.empty() || text.size() > 16000 ) { err = "The message is empty or too long."; return false; } NetEvent e;
	if ( !log_->Publish( self_, sign_, "msg", BodyMsg( room, text ), Now(), e, err ) ) return false; msgId = e.id; dirty_ = true; lastSync_ = Now(); Push( e, "" ); Touch(); return true;
}
bool NetSync::Rename( const std::string &name, std::string &err ) { std::string n = Clean( name, 64 ); if ( n.empty() ) { err = "A name is needed."; return false; } myName_ = n; return Publish( "member.name", BodyMemberName( n ), err ); }
bool NetSync::SetRoomPicture( const std::string &room, const std::string &b, std::string &err ) {
	if ( !Active() ) { err = "This PC is not in a network yet."; return false; } if ( b.empty() ) return Publish( "room.picture", BodyRoomPicture( room, "", "" ), err );
	if ( b.size() > kMaxPictureBytes ) { err = "The picture is too large (at most 48 KB after scaling)."; return false; }
	std::string mime; if ( b.size() > 8 && b.compare( 0, 8, "\x89PNG\r\n\x1a\n" ) == 0 ) mime = "image/png"; else if ( b.size() > 3 && (unsigned char)b[0] == 0xFF && (unsigned char)b[1] == 0xD8 && (unsigned char)b[2] == 0xFF ) mime = "image/jpeg"; else { err = "Only PNG and JPEG pictures are supported."; return false; }
	return Publish( "room.picture", BodyRoomPicture( room, mime, Base64Encode( b ) ), err );
}
bool NetSync::MarkRead( const std::string &room, std::string &err ) {
	if ( !Active() ) { err = "This PC is not in a network yet."; return false; } const NetState &st = log_->State(); auto m = st.messages.find( room ); if ( m == st.messages.end() || m->second.empty() ) return true; const std::string &newest = m->second.back().id;
	auto r = st.reads.find( room ); if ( r != st.reads.end() ) { auto me = r->second.find( self_ ); if ( me != r->second.end() && me->second == newest ) return true; }
	return Publish( "read.set", BodyReadSet( room, newest ), err );
}
std::vector<std::string> NetSync::ConnectedMembers() const { std::vector<std::string> v; if ( !Active() ) return v; for ( auto &kv : peers_ ) if ( kv.second.up && log_->RoleOf( kv.first ) != Role::None && Now() - kv.second.heard <= silentMs ) v.push_back( kv.first ); return v; }
NetView NetSync::View() const {
	NetView v; v.myKey = self_; v.active = Active(); v.waitingForGenesis = Waiting(); v.lastSyncMs = lastSync_; if ( !v.active ) { v.netId = expect_; return v; }
	const NetState &st = log_->State(); v.netId = st.netId; v.name = st.name; v.owner = st.owner; v.coordinator = coord_; v.myRole = log_->RoleOf( self_ ); v.events = log_->Size(); v.pending = log_->PendingCount();
	for ( auto &kv : st.members ) { if ( !kv.second.present ) continue; NetMemberView m; m.key = kv.first; m.name = kv.second.name; m.role = kv.second.role; m.me = kv.first == self_; m.coordinator = kv.first == coord_;
		auto it = peers_.find( kv.first ); m.online = m.me || ( it != peers_.end() && it->second.up && Now() - it->second.heard <= silentMs ); if ( it != peers_.end() && it->second.up ) m.addr = it->second.addr; v.members.push_back( m ); }
	std::sort( v.members.begin(), v.members.end(), []( const NetMemberView &a, const NetMemberView &b ) { return a.role != b.role ? (int)a.role > (int)b.role : a.name < b.name; } );
	for ( auto &kv : st.rooms ) { v.rooms.push_back( kv.second ); auto m = st.messages.find( kv.first ); if ( m == st.messages.end() ) continue; std::string mine; auto r = st.reads.find( kv.first ); if ( r != st.reads.end() ) { auto me = r->second.find( self_ ); if ( me != r->second.end() ) mine = me->second; }
		size_t from = 0; if ( !mine.empty() ) for ( size_t i = 0; i < m->second.size(); i++ ) if ( m->second[i].id == mine ) from = i + 1;   // messages after my marker (all of them if I have none, or it is not here yet)
		int n = 0; for ( size_t i = from; i < m->second.size(); i++ ) if ( m->second[i].author != self_ ) n++; v.unread[kv.first] = n; } if ( (int)v.myRole >= (int)Role::Admin ) for ( auto &kv : joinReqs_ ) v.joinRequests.push_back( kv.second ); for ( auto &k : st.equivocators ) v.equivocators.push_back( k );
	auto addEp = [&]( const std::string &k ) { auto it = peers_.find( k ); if ( it != peers_.end() && it->second.up && !it->second.addr.empty() && std::find( v.endpoints.begin(), v.endpoints.end(), it->second.addr ) == v.endpoints.end() ) v.endpoints.push_back( it->second.addr ); };
	addEp( coord_ ); for ( auto &m : v.members ) addEp( m.key ); return v;
}
}

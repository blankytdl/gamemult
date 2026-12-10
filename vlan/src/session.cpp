#include <gl/session.h>
#include <algorithm>
#include <chrono>
#include <cstring>

namespace gl::vlan {
namespace {
bool CtEq( const std::string &a, const std::string &b ) { unsigned char d = 0; for ( size_t i = 0; i < a.size() && i < b.size(); i++ ) d |= (unsigned char)( a[i] ^ b[i] ); return d == 0 && a.size() == b.size(); }   // constant time for equal lengths
double Now() { return std::chrono::duration<double>( std::chrono::steady_clock::now().time_since_epoch() ).count(); }
std::string Hex( const uint8_t *d, int n ) { return ToHex( d, n ); }
bool Unhex32( const std::string &s, uint8_t *out ) { if ( s.size() != 64 ) return false; for ( int i = 0; i < 32; i++ ) { unsigned v; if ( sscanf( s.substr( i * 2, 2 ).c_str(), "%2x", &v ) != 1 ) return false; out[i] = (uint8_t)v; } return true; }
void Put32( std::vector<uint8_t> &v, uint32_t x ) { for ( int i = 3; i >= 0; i-- ) v.push_back( uint8_t( x >> ( 8 * i ) ) ); }
uint32_t Get32( const uint8_t *p ) { return uint32_t( p[0] ) << 24 | uint32_t( p[1] ) << 16 | uint32_t( p[2] ) << 8 | p[3]; }
enum : uint8_t { kData = 1, kCtrl = 2 };
}

Session::Session( Transport &t, PacketIO &io, SessionConfig c ) : t_( t ), io_( io ), cfg_( c ), isHost_( c.isHost ), alloc_( c.router.network, c.router.prefix ) {
	t_.SetCallbacks( [this]( HSteamNetConnection c, const std::string &p, bool r ) { OnConnected( c, p, r ); },
		[this]( HSteamNetConnection c, const std::string &p, const uint8_t *d, size_t n ) { OnMessage( c, p, d, n ); },
		[this]( HSteamNetConnection c, const std::string &p, const std::string &w ) { OnClosed( c, p, w ); } );
}
Session::~Session() { Stop(); }

bool Session::Start( std::string &err ) {
	if ( !t_.Listen() ) { err = "cannot listen for peers"; return false; }
	if ( isHost_ ) {
		auto ip = alloc_.Assign( t_.MyId(), true ); if ( !ip ) { err = "cannot allocate the host address"; return false; }
		Config rc = cfg_.router; rc.selfIp = *ip; { std::lock_guard<std::mutex> g( mu_ ); selfIp_ = *ip; router_ = std::make_unique<Router>( rc ); }
		Event( "VIP " + IpToString( *ip ) );
	} else if ( t_.Connect( cfg_.hostHex ) == k_HSteamNetConnection_Invalid ) { err = "invalid host key"; return false; }
	running_ = true; reader_ = std::thread( &Session::ReaderLoop, this ); return true;
}
void Session::Stop() {
	if ( !running_.exchange( false ) ) return;
	{ std::vector<HSteamNetConnection> cs; { std::lock_guard<std::mutex> g( mu_ ); for ( auto &kv : conns_ ) cs.push_back( kv.first ); }
	  for ( auto c : cs ) SendCtrl( c, { kCtrl, 'Q' } );   // graceful goodbye: peers drop us immediately instead of waiting for the heartbeat timeout
	  std::this_thread::sleep_for( std::chrono::milliseconds( 150 ) ); }
	if ( reader_.joinable() ) reader_.join();
}
uint32_t Session::SelfIp() const { std::lock_guard<std::mutex> g( mu_ ); return selfIp_; }
size_t Session::PeerCount() const { std::lock_guard<std::mutex> g( mu_ ); size_t n = 0; for ( auto &kv : keyToConn_ ) if ( table_.count( kv.first ) ) n++; return n; }
std::map<std::string, uint64_t> Session::DropCounts() const { std::lock_guard<std::mutex> g( mu_ ); return router_ ? router_->DropCounts() : std::map<std::string, uint64_t>(); }

void Session::MaybeAdd( const std::string &key ) {   // mu_ held
	auto ti = table_.find( key ); auto ci = keyToConn_.find( key ); if ( !router_ || ti == table_.end() || ci == keyToConn_.end() ) return;
	if ( added_.count( ci->second ) ) return;   // idempotent: register and announce once
	if ( router_->AddPeer( ci->second, ti->second ) ) { added_.insert( ci->second ); pending_.erase( ci->second ); Event( "PEER " + key + " " + IpToString( ti->second ) ); }
}

std::vector<Session::PeerInfo> Session::Peers() const {
	std::vector<std::pair<std::string, std::pair<HSteamNetConnection, uint32_t>>> v;
	{ std::lock_guard<std::mutex> g( mu_ ); for ( auto &kv : keyToConn_ ) { auto ti = table_.find( kv.first ); if ( ti != table_.end() && added_.count( kv.second ) ) v.push_back( { kv.first, { kv.second, ti->second } } ); } }
	std::vector<PeerInfo> out;
	for ( auto &e : v ) { PeerInfo p; p.key = e.first; p.ip = IpToString( e.second.second ); PeerStats st; if ( t_.GetStats( e.second.first, st ) ) { p.pingMs = st.pingMs; p.relayed = st.relayed; p.quality = st.quality; } out.push_back( p ); }
	return out;
}
std::vector<std::string> Session::PendingRequests() const { std::lock_guard<std::mutex> g( mu_ ); std::vector<std::string> v; for ( auto &kv : awaiting_ ) { auto it = conns_.find( kv.first ); if ( it != conns_.end() ) v.push_back( it->second ); } return v; }
void Session::SendDenied( HSteamNetConnection c, uint8_t reason ) { SendCtrl( c, { kCtrl, 'X', reason } ); }
bool Session::Approve( const std::string &key ) {
	if ( !isHost_ ) return false; bool refused = false; HSteamNetConnection c = 0;
	{ std::lock_guard<std::mutex> g( mu_ ); auto ci = keyToConn_.find( key ); if ( ci == keyToConn_.end() || !awaiting_.count( ci->second ) ) return false; c = ci->second; awaiting_.erase( c ); refused = !Admit( c, key ); }
	if ( refused ) { SendDenied( c, 5 ); Event( "REFUSED " + key ); Kick( c ); }
	return true;
}
bool Session::Deny( const std::string &key ) {
	if ( !isHost_ ) return false; HSteamNetConnection c = 0;
	{ std::lock_guard<std::mutex> g( mu_ ); auto ci = keyToConn_.find( key ); if ( ci == keyToConn_.end() || !awaiting_.count( ci->second ) ) return false; c = ci->second; awaiting_.erase( c ); }
	SendDenied( c, 2 ); std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) ); Kick( c ); return true;   // short pause so the reliable notice leaves before the close
}
bool Session::KickPeer( const std::string &key, bool ban ) {
	if ( !isHost_ ) return false; HSteamNetConnection c = 0;
	{ std::lock_guard<std::mutex> g( mu_ ); if ( ban ) banned_.insert( key ); auto ci = keyToConn_.find( key ); if ( ci == keyToConn_.end() ) return ban; c = ci->second; }
	SendDenied( c, ban ? 3 : 2 ); std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) ); Kick( c ); return true;
}

void Session::OnConnected( HSteamNetConnection c, const std::string &peer, bool ) {
	if ( t_.IsRevoked( peer ) ) { Event( "REVOKED " + peer ); t_.Close( c ); return; }
	{ bool banned; { std::lock_guard<std::mutex> g( mu_ ); banned = banned_.count( peer ) > 0; } if ( banned ) { SendDenied( c, 3 ); std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) ); t_.Close( c ); return; } }
	bool dup = false;
	{ std::lock_guard<std::mutex> g( mu_ ); dup = keyToConn_.count( peer ) > 0; }
	if ( dup ) { t_.Close( c ); return; }   // one connection per player key (never registered, so nothing to forget)
	std::lock_guard<std::mutex> g( mu_ );
	conns_[c] = peer; keyToConn_[peer] = c; lastRx_[c] = Now();
	if ( !isHost_ && peer == cfg_.hostHex ) { hostConn_ = c; std::vector<uint8_t> hello{ kCtrl, 'H' }; hello.insert( hello.end(), cfg_.password.begin(), cfg_.password.begin() + std::min<size_t>( cfg_.password.size(), 64 ) ); SendCtrl( c, hello ); return; }
	if ( table_.count( peer ) ) MaybeAdd( peer ); else pending_[c] = Now();   // not announced (yet): wait for the host's word
}

void Session::OnClosed( HSteamNetConnection c, const std::string &peer, const std::string & ) { DropConn( c, peer ); }
void Session::Kick( HSteamNetConnection c ) { std::string peer; { std::lock_guard<std::mutex> g( mu_ ); auto it = conns_.find( c ); if ( it != conns_.end() ) peer = it->second; } DropConn( c, peer ); t_.Close( c ); }
void Session::DropConn( HSteamNetConnection c, const std::string &peerIn ) {
	std::string peer = peerIn; bool announce = false;
	{
		std::lock_guard<std::mutex> g( mu_ );
		bool known = conns_.count( c ) > 0; if ( peer.empty() ) { auto it = conns_.find( c ); if ( it != conns_.end() ) peer = it->second; }
		conns_.erase( c ); pending_.erase( c ); awaiting_.erase( c ); lastRx_.erase( c ); helloSeen_.erase( c ); added_.erase( c );
		if ( !peer.empty() ) { auto it = keyToConn_.find( peer ); if ( it != keyToConn_.end() && it->second == c ) keyToConn_.erase( it ); }
		if ( router_ ) router_->RemovePeer( c );
		if ( c == hostConn_ ) hostConn_ = 0;
		if ( isHost_ && !peer.empty() && table_.erase( peer ) ) {   // tell the remaining members this one is gone
			std::vector<uint8_t> m{ kCtrl, 'L' }; uint8_t k[32];
			if ( Unhex32( peer, k ) ) { m.insert( m.end(), k, k + 32 ); for ( auto &kv : conns_ ) if ( table_.count( kv.second ) ) SendCtrl( kv.first, m ); }
		}
		announce = known && !peer.empty();
	}
	if ( announce ) Event( "LEFT " + peer );
}

void Session::OnMessage( HSteamNetConnection c, const std::string &peer, const uint8_t *d, size_t n ) {
	if ( n < 1 ) return;
	{ std::lock_guard<std::mutex> g( mu_ ); lastRx_[c] = Now(); }
	if ( d[0] == kData ) {
		Injected inj;
		{ std::lock_guard<std::mutex> g( mu_ ); if ( !router_ ) return; inj = router_->FromPeer( c, d + 1, n - 1, Now() ); }
		if ( !inj.drop ) io_.Write( inj.pkt.data(), inj.pkt.size() );
	} else if ( d[0] == kCtrl ) Control( c, peer, d + 1, n - 1 );
}

// Host: give a (password-checked, approved) joiner its address and tell the others. Requires mu_.
bool Session::Admit( HSteamNetConnection c, const std::string &peer ) {
	auto ip = alloc_.Assign( peer ); if ( !ip ) return false;
	std::vector<uint8_t> a{ kCtrl, 'A' }; Put32( a, *ip ); Put32( a, selfIp_ ); std::vector<uint8_t> body; int cnt = 0;
	for ( auto &kv : table_ ) { if ( kv.first == peer ) continue; uint8_t k[32]; if ( !Unhex32( kv.first, k ) ) continue; body.insert( body.end(), k, k + 32 ); Put32( body, kv.second ); cnt++; }
	a.push_back( (uint8_t)cnt ); a.insert( a.end(), body.begin(), body.end() ); SendCtrl( c, a );
	std::vector<uint8_t> j{ kCtrl, 'J' }; uint8_t k[32]; Unhex32( peer, k ); j.insert( j.end(), k, k + 32 ); Put32( j, *ip );
	for ( auto &kv : table_ ) { auto ci = keyToConn_.find( kv.first ); if ( ci != keyToConn_.end() ) SendCtrl( ci->second, j ); }
	table_[peer] = *ip; MaybeAdd( peer ); return true;
}
void Session::Control( HSteamNetConnection c, const std::string &peer, const uint8_t *d, size_t n ) {
	if ( n < 1 ) return;
	if ( d[0] == 'K' ) return;                               // heartbeat: liveness already recorded
	if ( d[0] == 'Q' ) { Kick( c ); return; }                // the peer is leaving gracefully
	std::vector<std::string> toConnect; std::string refused, joinReq, denied; int deny = 0; HSteamNetConnection kickConn = 0; bool waiting = false; uint8_t denyReason = 0;
	{
		std::lock_guard<std::mutex> g( mu_ );
		if ( isHost_ && d[0] == 'H' ) {
			if ( !helloSeen_.insert( c ).second ) return;   // one HELLO per connection
			std::string pw( (const char *)d + 1, n - 1 ); bool ok = cfg_.password.empty() || ( pw.size() == cfg_.password.size() && CtEq( pw, cfg_.password ) );
			if ( !ok ) { deny = 1; }   // wrong or missing password
			else if ( cfg_.requireApproval ) { awaiting_[c] = Now(); SendCtrl( c, { kCtrl, 'W' } ); joinReq = peer; }
			else if ( !Admit( c, peer ) ) refused = peer;
		} else if ( !isHost_ && c == hostConn_ ) {   // address information is accepted ONLY from the host's authenticated connection
			if ( d[0] == 'W' ) { waiting = true; }
			else if ( d[0] == 'X' && n >= 2 ) { denyReason = d[1]; }
			else if ( d[0] == 'A' && n >= 10 && !router_ ) {
				uint32_t self = Get32( d + 1 ), hostIp = Get32( d + 5 ); int cnt = d[9]; if ( n != size_t( 10 + cnt * 36 ) ) return;
				Config rc = cfg_.router; rc.selfIp = self; router_ = std::make_unique<Router>( rc ); selfIp_ = self; table_[cfg_.hostHex] = hostIp;
				for ( int i = 0; i < cnt; i++ ) { const uint8_t *e = d + 10 + i * 36; std::string key = Hex( e, 32 ); table_[key] = Get32( e + 32 ); if ( !keyToConn_.count( key ) ) toConnect.push_back( key ); }
				Event( "VIP " + IpToString( self ) ); MaybeAdd( cfg_.hostHex ); for ( auto &kv : table_ ) MaybeAdd( kv.first );
			} else if ( d[0] == 'J' && n == 37 ) { std::string key = Hex( d + 1, 32 ); table_[key] = Get32( d + 33 ); MaybeAdd( key ); }   // the new member connects to us
			else if ( d[0] == 'L' && n == 33 ) { std::string key = Hex( d + 1, 32 ); table_.erase( key ); auto ci = keyToConn_.find( key ); if ( ci != keyToConn_.end() ) kickConn = ci->second; }
		}
	}
	if ( waiting ) Event( "WAITING" );
	if ( denyReason ) { static const char *why[] = { "unknown", "wrong-password", "declined", "banned", "timeout", "full" }; Event( std::string( "DENIED " ) + why[denyReason < 6 ? denyReason : 0] ); }
	if ( kickConn ) Kick( kickConn );
	if ( deny ) { Event( "REFUSED " + peer ); SendDenied( c, 1 ); std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) ); Kick( c ); }
	if ( !joinReq.empty() ) Event( "JOINREQ " + joinReq );
	if ( !refused.empty() ) { Event( "REFUSED " + refused ); SendDenied( c, 5 ); Kick( c ); }
	for ( auto &k : toConnect ) t_.Connect( k );
}

void Session::ReaderLoop() {
	uint8_t buf[2048]; double lastPrune = Now(), lastKeep = Now();
	while ( running_ ) {
		int n = io_.Read( buf, sizeof( buf ), 20 );
		if ( n < 0 ) break;
		if ( n > 0 ) {
			Decision d; { std::lock_guard<std::mutex> g( mu_ ); if ( router_ ) d = router_->FromLocal( buf, (size_t)n, Now() ); else d.drop = "no-router"; }
			if ( !d.drop ) { std::vector<uint8_t> f( 1 + d.pkt.size() ); f[0] = kData; memcpy( f.data() + 1, d.pkt.data(), d.pkt.size() ); for ( PeerId p : d.peers ) t_.Send( p, f.data(), f.size(), false ); }   // unreliable: never retransmit game packets
		}
		double now = Now();
		if ( now - lastKeep >= cfg_.keepaliveMs / 1000.0 ) {   // heartbeat (reliable would add latency spikes on loss; unreliable is enough, the timeout is multi-second)
			lastKeep = now; std::vector<HSteamNetConnection> cs; { std::lock_guard<std::mutex> g( mu_ ); for ( auto &kv : conns_ ) cs.push_back( kv.first ); }
			std::vector<uint8_t> k{ kCtrl, 'K' }; for ( auto c : cs ) t_.Send( c, k.data(), k.size(), false );
		}
		if ( now - lastPrune > 0.5 ) {
			lastPrune = now; std::vector<HSteamNetConnection> kill, timedOut; std::vector<std::string> why;
			{ std::lock_guard<std::mutex> g( mu_ );
			  for ( auto &kv : awaiting_ ) if ( now - kv.second > cfg_.approvalTimeoutMs / 1000.0 ) timedOut.push_back( kv.first );
			  for ( auto &kv : pending_ ) if ( now - kv.second > cfg_.unknownPeerGraceMs / 1000.0 ) kill.push_back( kv.first );   // keys the host never announced
			  for ( auto &kv : lastRx_ ) if ( now - kv.second > cfg_.deadPeerMs / 1000.0 && std::find( kill.begin(), kill.end(), kv.first ) == kill.end() ) kill.push_back( kv.first ); }   // silent peers
			for ( auto c : timedOut ) { { std::lock_guard<std::mutex> g( mu_ ); awaiting_.erase( c ); } SendDenied( c, 4 ); std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) ); Kick( c ); }
			{ std::vector<std::pair<HSteamNetConnection, std::string>> cs; { std::lock_guard<std::mutex> g( mu_ ); for ( auto &kv : conns_ ) cs.push_back( { kv.first, kv.second } ); }
			  for ( auto &e : cs ) if ( t_.IsRevoked( e.second ) ) { Event( "REVOKED " + e.second ); Kick( e.first ); } }   // the CA revoked this key: drop it now, not when its certificate expires
			for ( auto c : kill ) { std::string key; bool wasPending; { std::lock_guard<std::mutex> g( mu_ ); auto it = conns_.find( c ); if ( it != conns_.end() ) key = it->second; wasPending = pending_.count( c ) > 0; } if ( wasPending ) Event( "REFUSED " + key ); Kick( c ); }
		}
	}
}
}

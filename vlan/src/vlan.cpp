#include <gl/vlan.h>
#include <gl/json.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>

namespace gl::vlan {
std::string IpToString( uint32_t ip ) { char b[16]; snprintf( b, sizeof(b), "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255 ); return b; }
std::optional<uint32_t> ParseIp( const std::string &s ) {
	unsigned a, b, c, d; char x; if ( sscanf( s.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &x ) != 4 || a > 255 || b > 255 || c > 255 || d > 255 ) return std::nullopt; return Ip4( a, b, c, d );
}
static bool ParseRanges( const gl::Json *j, std::vector<PortRange> &out ) {
	if ( !j ) return true; if ( j->type != gl::Json::Arr ) return false;
	for ( auto &e : j->a ) {
		if ( e.type == gl::Json::Num ) { if ( e.n < 1 || e.n > 65535 ) return false; out.push_back( { (uint16_t)e.n, (uint16_t)e.n } ); continue; }
		if ( e.type != gl::Json::Str ) return false;
		unsigned lo, hi; char x;
		int n = sscanf( e.s.c_str(), "%u-%u%c", &lo, &hi, &x );
		if ( n == 2 ) { if ( lo < 1 || hi > 65535 || lo > hi ) return false; out.push_back( { (uint16_t)lo, (uint16_t)hi } ); }
		else if ( sscanf( e.s.c_str(), "%u%c", &lo, &x ) == 1 && lo >= 1 && lo <= 65535 ) out.push_back( { (uint16_t)lo, (uint16_t)lo } );
		else return false;
	}
	return true;
}
bool ParseProfiles( const std::string &json, std::map<std::string, Profile> &out ) {
	gl::Json j; if ( !gl::ParseJson( json, j ) || j.type != gl::Json::Obj ) return false;
	for ( auto &kv : j.o ) {
		if ( kv.first.empty() || kv.first[0] == '_' || kv.second.type != gl::Json::Obj ) continue;
		Profile p; p.id = kv.first; p.title = kv.second.str( "title" ); p.tip = kv.second.str( "tip" );
		if ( !ParseRanges( kv.second.get( "udp" ), p.udp ) || !ParseRanges( kv.second.get( "tcp" ), p.tcp ) ) return false;
		if ( auto *m = kv.second.get( "multicast" ) ) { for ( auto &e : m->a ) { auto ip = ParseIp( e.s ); if ( !ip || ( *ip >> 28 ) != 14 ) return false; p.extraMulticast.push_back( *ip ); } }
		out[p.id] = std::move( p );
	}
	return true;
}

bool Router::Bucket::take( double rate, double burst, double cost, double now ) {
	if ( last < 0 ) { tokens = burst; last = now; }
	tokens = std::min( burst, tokens + std::max( 0.0, now - last ) * rate ); last = now;
	if ( tokens < cost ) return false; tokens -= cost; return true;
}

Router::Router( Config c ) : cfg_( c ) {
	mask_ = c.prefix <= 0 ? 0 : c.prefix >= 32 ? 0xFFFFFFFFu : ~( 0xFFFFFFFFu >> c.prefix );
	cfg_.network &= mask_; bcast_ = cfg_.network | ~mask_;
}
bool Router::AddPeer( PeerId id, uint32_t ip ) {
	if ( ( ip & mask_ ) != cfg_.network || ip == cfg_.network || ip == bcast_ || ip == cfg_.selfIp ) return false;
	for ( auto &kv : peers_ ) if ( kv.second.ip == ip && kv.first != id ) return false;
	peers_[id] = Peer{ ip, {}, {} }; return true;
}
void Router::RemovePeer( PeerId id ) { peers_.erase( id ); }

namespace {
struct IpHdr { size_t ihl; uint8_t proto, ttl; uint16_t total, fragOff; uint32_t src, dst; };
bool Parse( const uint8_t *p, size_t n, IpHdr &h ) {
	if ( n < 20 || ( p[0] >> 4 ) != 4 ) return false;
	h.ihl = size_t( p[0] & 15 ) * 4; if ( h.ihl < 20 || h.ihl > n ) return false;
	h.total = uint16_t( p[2] << 8 | p[3] ); if ( h.total < h.ihl || h.total > n ) return false;
	h.fragOff = uint16_t( ( p[6] << 8 | p[7] ) & 0x1FFF ); h.proto = p[9]; h.ttl = p[8];
	h.src = uint32_t( p[12] ) << 24 | uint32_t( p[13] ) << 16 | uint32_t( p[14] ) << 8 | p[15];
	h.dst = uint32_t( p[16] ) << 24 | uint32_t( p[17] ) << 16 | uint32_t( p[18] ) << 8 | p[19];
	return h.ttl > 0;
}
bool InRanges( const std::vector<PortRange> &r, uint16_t port ) { for ( auto &x : r ) if ( port >= x.lo && port <= x.hi ) return true; return false; }
}

bool Router::isDiscoveryGroup( uint32_t g ) const {
	static const uint32_t kDefault[] = { Ip4( 239, 255, 255, 250 ) /*SSDP/UPnP*/, Ip4( 224, 0, 0, 251 ) /*mDNS*/, Ip4( 224, 0, 0, 252 ) /*LLMNR*/ };
	for ( auto d : kDefault ) if ( g == d ) return true;
	if ( cfg_.profile ) for ( auto d : cfg_.profile->extraMulticast ) if ( g == d ) return true;
	return cfg_.forwardAllMulticast && ( g >> 24 ) >= 225; // never the 224.0.0.x link-local control range
}

// returns nullptr if allowed, otherwise a drop reason
const char *Router::udpPortAllowed( const uint8_t *p, size_t ihl, bool tcp, bool bcastOrMcast ) const {
	const Profile *pr = cfg_.profile;
	if ( bcastOrMcast ) {
		if ( tcp ) return "broadcast-tcp";                        // TCP cannot be broadcast
		if ( !pr ) return nullptr;
		uint16_t dport = uint16_t( p[ihl + 2] << 8 | p[ihl + 3] );
		return InRanges( pr->udp, dport ) ? nullptr : "profile-port";
	}
	if ( !cfg_.restrictUnicastToProfile || !pr ) return nullptr;
	uint16_t dport = uint16_t( p[ihl + 2] << 8 | p[ihl + 3] );
	return InRanges( tcp ? pr->tcp : pr->udp, dport ) ? nullptr : "profile-port";
}

Decision Router::FromLocal( const uint8_t *p, size_t n, double now ) {
	Decision d; IpHdr h;
	auto drop = [&]( const char *w ) { note( w ); d.drop = w; return d; };
	if ( !Parse( p, n, h ) ) return drop( "malformed" );
	if ( h.total > size_t( cfg_.mtu ) ) return drop( "too-big" );
	if ( h.src != cfg_.selfIp ) return drop( "bad-source" );
	if ( h.proto == 2 ) return drop( "igmp" );
	bool isUdp = h.proto == 17, isTcp = h.proto == 6, hasPorts = ( isUdp || isTcp ) && h.fragOff == 0 && h.total >= h.ihl + 4;
	bool bcast = h.dst == 0xFFFFFFFFu || h.dst == bcast_, mcast = ( h.dst >> 28 ) == 14;
	if ( bcast || mcast ) {
		if ( mcast && !isDiscoveryGroup( h.dst ) ) return drop( "multicast-group" );
		if ( !( isUdp || isTcp ) && cfg_.profile ) return drop( "profile-proto" );
		if ( cfg_.profile ) { if ( !hasPorts ) return drop( "profile-port" ); }
		else if ( isTcp ) return drop( "broadcast-tcp" );
		if ( hasPorts ) if ( const char *w = udpPortAllowed( p, h.ihl, isTcp, true ) ) return drop( w );
		if ( !bcastLimit_.take( cfg_.bcastPktsPerSec, cfg_.bcastPktsPerSec, 1, now ) ) return drop( "broadcast-rate" );
		for ( auto &kv : peers_ ) d.peers.push_back( kv.first );
		if ( d.peers.empty() ) return drop( "no-peers" );
		d.pkt.assign( p, p + h.total ); return d;
	}
	if ( ( h.dst & mask_ ) != cfg_.network ) return drop( "outside-network" );     // never leak to the internet
	for ( auto &kv : peers_ ) if ( kv.second.ip == h.dst ) {
		d.peers.push_back( kv.first ); d.pkt.assign( p, p + h.total ); return d;
	}
	return drop( h.dst == cfg_.selfIp ? "to-self" : "no-route" );
}

Injected Router::FromPeer( PeerId id, const uint8_t *p, size_t n, double now ) {
	Injected o; IpHdr h; auto drop = [&]( const char *w ) { note( w ); o.drop = w; return o; };
	auto it = peers_.find( id ); if ( it == peers_.end() ) return drop( "unknown-peer" );
	if ( !it->second.pk.take( cfg_.peerPktsPerSec, cfg_.peerPktsPerSec, 1, now ) || !it->second.by.take( cfg_.peerBytesPerSec, cfg_.peerBytesPerSec, double( n ), now ) ) return drop( "peer-rate" );
	if ( !Parse( p, n, h ) ) return drop( "malformed" );
	if ( h.total > size_t( cfg_.mtu ) ) return drop( "too-big" );
	if ( h.src != it->second.ip ) return drop( "spoofed-source" );   // the peer may only speak as itself
	if ( h.proto == 2 ) return drop( "igmp" );
	bool isUdp = h.proto == 17, isTcp = h.proto == 6, hasPorts = ( isUdp || isTcp ) && h.fragOff == 0 && h.total >= h.ihl + 4;
	bool bcast = h.dst == 0xFFFFFFFFu || h.dst == bcast_, mcast = ( h.dst >> 28 ) == 14;
	if ( bcast || mcast ) {
		if ( mcast && !isDiscoveryGroup( h.dst ) ) return drop( "multicast-group" );
		if ( cfg_.profile ) { if ( !hasPorts ) return drop( "profile-port" ); }
		else if ( isTcp ) return drop( "broadcast-tcp" );
		if ( hasPorts ) if ( const char *w = udpPortAllowed( p, h.ihl, isTcp, true ) ) return drop( w );
	} else if ( h.dst == cfg_.selfIp ) {
		if ( hasPorts ) if ( const char *w = udpPortAllowed( p, h.ihl, isTcp, false ) ) return drop( w );
	} else return drop( "not-for-us" );                                // we are not a relay for other peers
	o.pkt.assign( p, p + h.total ); return o;
}

std::optional<uint32_t> Allocator::Assign( const std::string &key, bool isHost ) {
	auto it = byKey_.find( key ); if ( it != byKey_.end() ) return it->second;
	uint32_t size = prefix_ >= 31 ? 0 : ( 1u << ( 32 - prefix_ ) ), mask = prefix_ <= 0 ? 0 : ~( 0xFFFFFFFFu >> prefix_ ), base = net_ & mask;
	if ( size < 4 ) return std::nullopt;
	auto used = [&]( uint32_t ip ) { for ( auto &kv : byKey_ ) if ( kv.second == ip ) return true; return false; };
	if ( isHost ) { if ( used( base + 1 ) ) return std::nullopt; byKey_[key] = base + 1; return base + 1; }   // .1 is reserved for the host
	uint32_t slots = size - 3;                                    // .2 .. (broadcast-1)
	uint32_t start = uint32_t( std::hash<std::string>{}( key ) % slots );
	for ( uint32_t i = 0; i < slots; i++ ) { uint32_t ip = base + 2 + ( start + i ) % slots; if ( !used( ip ) ) { byKey_[key] = ip; return ip; } }
	return std::nullopt;
}
std::optional<uint32_t> Allocator::Get( const std::string &key ) const { auto it = byKey_.find( key ); if ( it == byKey_.end() ) return std::nullopt; return it->second; }
}

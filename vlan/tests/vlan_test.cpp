#include <gl/vlan.h>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <random>
using namespace gl::vlan;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL line %d: %s  ", __LINE__, #c ); printf( __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )

static std::vector<uint8_t> Pkt( uint32_t src, uint32_t dst, uint8_t proto, uint16_t dport = 0, size_t payload = 20, uint8_t ttl = 64 ) {
	size_t l4 = proto == 17 ? 8 : proto == 6 ? 20 : 0; size_t total = 20 + l4 + payload; std::vector<uint8_t> p( total, 0 );
	p[0] = 0x45; p[2] = uint8_t( total >> 8 ); p[3] = uint8_t( total ); p[8] = ttl; p[9] = proto;
	for ( int i = 0; i < 4; i++ ) { p[12 + i] = uint8_t( src >> ( 24 - 8 * i ) ); p[16 + i] = uint8_t( dst >> ( 24 - 8 * i ) ); }
	if ( l4 ) { p[20] = 0x30; p[21] = 0x39; p[22] = uint8_t( dport >> 8 ); p[23] = uint8_t( dport ); }
	return p;
}
static const uint32_t ME = Ip4( 10, 77, 0, 2 ), A = Ip4( 10, 77, 0, 3 ), B = Ip4( 10, 77, 0, 4 ), BC = Ip4( 10, 77, 0, 255 );

int main() {
	Config c; Router r( c ); CHECK( r.AddPeer( 1, A ), "add" ); CHECK( r.AddPeer( 2, B ), "add" );
	CHECK( !r.AddPeer( 3, A ), "duplicate ip refused" ); CHECK( !r.AddPeer( 3, Ip4( 192, 168, 1, 5 ) ), "outside network refused" ); CHECK( !r.AddPeer( 3, BC ), "broadcast addr refused" ); CHECK( !r.AddPeer( 3, ME ), "own addr refused" );
	double t = 1;
	printf( "local -> peers\n" );
	{ auto p = Pkt( ME, A, 17, 5000 ); auto d = r.FromLocal( p.data(), p.size(), t ); CHECK( !d.drop && d.peers == std::vector<PeerId>{ 1 }, "unicast to peer A" ); CHECK( d.pkt == p, "unchanged" ); }
	{ auto p = Pkt( ME, Ip4( 8, 8, 8, 8 ), 17, 53 ); auto d = r.FromLocal( p.data(), p.size(), t ); CHECK( d.drop && std::string( d.drop ) == "outside-network", "internet traffic is NOT routed: %s", d.drop ? d.drop : "forwarded!" ); }
	{ auto p = Pkt( ME, Ip4( 10, 77, 0, 99 ), 17, 1 ); auto d = r.FromLocal( p.data(), p.size(), t ); CHECK( d.drop && std::string( d.drop ) == "no-route", "unknown host in network dropped" ); }
	{ auto p = Pkt( A, B, 17, 1 ); auto d = r.FromLocal( p.data(), p.size(), t ); CHECK( d.drop && std::string( d.drop ) == "bad-source", "local packet with someone else's source dropped" ); }
	{ auto p = Pkt( ME, 0xFFFFFFFFu, 17, 27015 ); auto d = r.FromLocal( p.data(), p.size(), t ); CHECK( !d.drop && d.peers.size() == 2, "limited broadcast -> all peers" ); }
	{ auto p = Pkt( ME, BC, 17, 27015 ); auto d = r.FromLocal( p.data(), p.size(), t ); CHECK( !d.drop && d.peers.size() == 2, "subnet broadcast -> all peers" ); }
	{ auto p = Pkt( ME, Ip4( 239, 255, 255, 250 ), 17, 1900 ); auto d = r.FromLocal( p.data(), p.size(), t ); CHECK( !d.drop && d.peers.size() == 2, "SSDP multicast forwarded" ); }
	{ auto p = Pkt( ME, Ip4( 239, 1, 2, 3 ), 17, 1900 ); auto d = r.FromLocal( p.data(), p.size(), t ); CHECK( d.drop && std::string( d.drop ) == "multicast-group", "unknown multicast group not flooded" ); }
	{ auto p = Pkt( ME, Ip4( 224, 0, 0, 22 ), 2 ); auto d = r.FromLocal( p.data(), p.size(), t ); CHECK( d.drop, "IGMP dropped" ); }
	{ auto p = Pkt( ME, BC, 6, 80 ); auto d = r.FromLocal( p.data(), p.size(), t ); CHECK( d.drop && std::string( d.drop ) == "broadcast-tcp", "tcp broadcast dropped" ); }
	{ auto p = Pkt( ME, A, 17, 5, 2000 ); auto d = r.FromLocal( p.data(), p.size(), t ); CHECK( d.drop && std::string( d.drop ) == "too-big", "oversize dropped" ); }
	{ auto p = Pkt( ME, A, 17, 5, 20, 0 ); auto d = r.FromLocal( p.data(), p.size(), t ); CHECK( d.drop, "ttl 0 dropped" ); }
	{ auto p = Pkt( ME, A, 17, 5 ); p.resize( 30 ); auto d = r.FromLocal( p.data(), p.size(), t ); CHECK( d.drop, "truncated dropped" ); }
	{ std::vector<uint8_t> v6( 60, 0 ); v6[0] = 0x60; auto d = r.FromLocal( v6.data(), v6.size(), t ); CHECK( d.drop, "ipv6 not handled here: dropped" ); }
	{ auto p = Pkt( ME, A, 17, 5 ); p.push_back( 0 ); p.push_back( 0 ); auto d = r.FromLocal( p.data(), p.size(), t ); CHECK( !d.drop && d.pkt.size() == p.size() - 2, "trailing padding trimmed" ); }

	printf( "peer -> local\n" );
	{ auto p = Pkt( A, ME, 17, 5000 ); auto o = r.FromPeer( 1, p.data(), p.size(), t ); CHECK( !o.drop && o.pkt == p, "valid unicast accepted" ); }
	{ auto p = Pkt( B, ME, 17, 5000 ); auto o = r.FromPeer( 1, p.data(), p.size(), t ); CHECK( o.drop && std::string( o.drop ) == "spoofed-source", "peer A pretending to be B refused" ); }
	{ auto p = Pkt( A, B, 17, 5000 ); auto o = r.FromPeer( 1, p.data(), p.size(), t ); CHECK( o.drop && std::string( o.drop ) == "not-for-us", "we are not a relay for other peers" ); }
	{ auto p = Pkt( A, Ip4( 8, 8, 8, 8 ), 17, 53 ); auto o = r.FromPeer( 1, p.data(), p.size(), t ); CHECK( o.drop, "peer cannot make us emit arbitrary destinations" ); }
	{ auto p = Pkt( A, BC, 17, 27015 ); auto o = r.FromPeer( 1, p.data(), p.size(), t ); CHECK( !o.drop, "peer broadcast accepted" ); }
	{ auto p = Pkt( A, Ip4( 239, 9, 9, 9 ), 17, 1 ); auto o = r.FromPeer( 1, p.data(), p.size(), t ); CHECK( o.drop, "peer multicast to unapproved group refused" ); }
	{ auto p = Pkt( A, ME, 1 ); auto o = r.FromPeer( 1, p.data(), p.size(), t ); CHECK( !o.drop, "ICMP (ping) accepted" ); }
	{ auto p = Pkt( A, ME, 17, 1 ); auto o = r.FromPeer( 99, p.data(), p.size(), t ); CHECK( o.drop && std::string( o.drop ) == "unknown-peer", "unknown peer refused" ); }
	{ Config c2; c2.peerPktsPerSec = 10; Router r2( c2 ); r2.AddPeer( 1, A ); int ok = 0; auto p = Pkt( A, ME, 17, 1 ); for ( int i = 0; i < 100; i++ ) ok += !r2.FromPeer( 1, p.data(), p.size(), 5.0 ).drop; CHECK( ok == 10, "inbound rate limit: %d accepted", ok ); }
	{ Config c2; c2.bcastPktsPerSec = 5; Router r2( c2 ); r2.AddPeer( 1, A ); int ok = 0; auto p = Pkt( ME, BC, 17, 1 ); for ( int i = 0; i < 100; i++ ) ok += !r2.FromLocal( p.data(), p.size(), 5.0 ).drop; CHECK( ok == 5, "broadcast flood control: %d forwarded", ok ); }

	printf( "game profiles\n" );
	{
		std::ifstream f( "profiles/games.json" ); std::string txt( ( std::istreambuf_iterator<char>( f ) ), {} ); std::map<std::string, Profile> prof;
		CHECK( ParseProfiles( txt, prof ), "MiniLAN profiles parse" ); CHECK( prof.size() == 32, "32 game profiles: %zu", prof.size() );
		CHECK( prof.count( "generals-zh" ) && prof["generals-zh"].udp.size() == 1 && prof["generals-zh"].udp[0].lo == 8086 && prof["generals-zh"].udp[0].hi == 8094, "ranges parsed" );
		Config c3; c3.profile = &prof["generals-zh"]; Router r3( c3 ); r3.AddPeer( 1, A );
		auto in = Pkt( ME, BC, 17, 8090 ), out = Pkt( ME, BC, 17, 9999 ); CHECK( !r3.FromLocal( in.data(), in.size(), 1 ).drop, "broadcast to profile port forwarded" ); auto d = r3.FromLocal( out.data(), out.size(), 1 ); CHECK( d.drop && std::string( d.drop ) == "profile-port", "broadcast to other ports not flooded" );
		auto rin = Pkt( A, BC, 17, 9999 ); CHECK( r3.FromPeer( 1, rin.data(), rin.size(), 1 ).drop, "inbound broadcast outside profile refused" );
		Config c4 = c3; c4.restrictUnicastToProfile = true; Router r4( c4 ); r4.AddPeer( 1, A ); auto u = Pkt( A, ME, 17, 22 ); CHECK( r4.FromPeer( 1, u.data(), u.size(), 1 ).drop, "public-room mode: unicast limited to profile ports" );
		CHECK( !ParseProfiles( "{\"x\":{\"udp\":[\"70000\"]}}", prof ), "bad port range rejected" ); CHECK( !ParseProfiles( "[1]", prof ), "non-object rejected" );
	}

	printf( "address allocator\n" );
	{
		Allocator al( Ip4( 10, 77, 0, 0 ), 24 ); auto host = al.Assign( "host", true ); CHECK( host && *host == Ip4( 10, 77, 0, 1 ), "host gets .1" );
		std::map<uint32_t, int> seen; bool allOk = true; for ( int i = 0; i < 253; i++ ) { auto ip = al.Assign( "peer" + std::to_string( i ) ); if ( !ip || ( *ip & 255 ) < 2 || ( *ip & 255 ) > 254 || ++seen[*ip] > 1 ) allOk = false; }
		CHECK( allOk && seen.size() == 253, "253 peers unique within .2-.254 (%zu)", seen.size() ); CHECK( !al.Assign( "one-too-many" ), "capacity exhausted" );
		CHECK( al.Assign( "peer7" ) == al.Get( "peer7" ), "stable" ); al.Release( "peer7" ); CHECK( al.Assign( "newcomer" ).has_value(), "released slot reusable" );
		Allocator a2( Ip4( 10, 77, 0, 0 ), 24 ); auto first = a2.Assign( "client" ); CHECK( first && *first != Ip4( 10, 77, 0, 1 ), "client never takes the host's .1" ); CHECK( a2.Assign( "host", true ) == Ip4( 10, 77, 0, 1 ), "host still gets .1 afterwards" );
		CHECK( IpToString( Ip4( 10, 77, 0, 9 ) ) == "10.77.0.9" && ParseIp( "10.77.0.9" ) == Ip4( 10, 77, 0, 9 ) && !ParseIp( "10.77.0" ) && !ParseIp( "300.1.1.1" ), "ip text helpers" );
	}

	printf( "fuzz (random + mutated packets must never crash or leak)\n" );
	{
		std::mt19937 rng( 7 ); Router rf( c ); rf.AddPeer( 1, A ); rf.AddPeer( 2, B ); long leaked = 0;
		for ( int i = 0; i < 300000; i++ ) {
			std::vector<uint8_t> p; if ( i % 2 ) { p = Pkt( ME, A, 17, 5 ); for ( int m = 0; m < 1 + int( rng() % 4 ); m++ ) p[rng() % p.size()] = uint8_t( rng() ); if ( rng() % 3 == 0 ) p.resize( rng() % p.size() ); }
			else { p.resize( rng() % 200 ); for ( auto &b : p ) b = uint8_t( rng() ); }
			auto d = rf.FromLocal( p.data(), p.size(), 1.0 + i * 0.001 ); if ( !d.drop ) { uint32_t dst = uint32_t( d.pkt[16] ) << 24 | uint32_t( d.pkt[17] ) << 16 | uint32_t( d.pkt[18] ) << 8 | d.pkt[19]; if ( ( dst & 0xFFFFFF00u ) != Ip4( 10, 77, 0, 0 ) && ( dst >> 28 ) != 14 && dst != 0xFFFFFFFFu ) leaked++; }
			rf.FromPeer( 1 + i % 3, p.data(), p.size(), 1.0 + i * 0.001 );
		}
		CHECK( leaked == 0, "%ld packets would have left the virtual network", leaked );
	}

	printf( "throughput\n" );
	{
		Router rp( c ); rp.AddPeer( 1, A ); auto p = Pkt( ME, A, 17, 5000, 1000 ); auto t0 = std::chrono::steady_clock::now(); const int N = 1000000; long okc = 0;
		for ( int i = 0; i < N; i++ ) okc += !rp.FromLocal( p.data(), p.size(), 1.0 ).drop;
		double s = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count(); printf( "  FromLocal: %.2f M packets/s (%.0f ns each, 1 core, includes a 1 KB copy)\n", N / s / 1e6, s / N * 1e9 ); CHECK( okc == N, "all forwarded" );
	}
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

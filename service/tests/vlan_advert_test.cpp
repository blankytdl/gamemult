// External VLAN advertising: BuildAdvert with the adapter addresses the host chose (ZeroTier / Packet Raft / Hotshare / Radmin / Hamachi / any IPv4 adapter).
#include <algorithm>
#include <cstdio>
#include <gl/embedded_server.h>
using namespace gl::svc;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
using V = std::vector<std::string>;
static bool AnyHas( const V &v, const char *sub ) { for ( auto &s : v ) if ( s.find( sub ) != std::string::npos ) return true; return false; }
int main() {
	ServerPorts sp;
	printf( "no VLAN addresses: unchanged behaviour\n" );
	{ auto a = BuildAdvert( "", "", { "192.168.1.10" }, sp ); auto b = BuildAdvert( "", "", { "192.168.1.10" }, sp, {} ); CHECK( a.inviteServers == b.inviteServers && a.warnings == b.warnings && a.relayIp == b.relayIp && AnyHas( a.warnings, "No public address" ) ); }
	printf( "ZeroTier-style private address: first, relay follows it, no internet warnings\n" );
	{ auto a = BuildAdvert( "", "", { "192.168.1.10", "10.147.17.5" }, sp, { "10.147.17.5" } );
	  CHECK( a.inviteServers == V( { "10.147.17.5:47620", "192.168.1.10:47620" } ), "%s", a.inviteServers.empty() ? "-" : a.inviteServers[0].c_str() ); CHECK( a.relayIp == "10.147.17.5" && a.turn == "10.147.17.5:47622" && a.stun.rfind( "10.147.17.5:47621", 0 ) == 0 );
	  CHECK( a.warnings.empty(), "a VPN host is not told it has no public address" ); CHECK( !a.reachableFromInternet ); }
	printf( "Hamachi 25.x and Radmin 26.x look public but must be advertised\n" );
	{ auto a = BuildAdvert( "", "", { "192.168.1.10" }, sp, { "25.4.9.1", "26.1.2.3" } ); CHECK( a.inviteServers == V( { "25.4.9.1:47620", "26.1.2.3:47620", "192.168.1.10:47620" } ) ); CHECK( a.relayIp == "25.4.9.1" );
	  auto old = BuildAdvert( "", "", { "25.4.9.1" }, sp ); CHECK( old.inviteServers.empty(), "(the LAN path still ignores public-class addresses: that is exactly why vlanIps exists)" ); }
	printf( "VLAN address is not crowded out by LAN addresses\n" );
	{ auto a = BuildAdvert( "", "", { "192.168.1.10", "192.168.56.1", "172.20.0.1", "10.0.0.9" }, sp, { "10.147.17.5" } ); CHECK( a.inviteServers.size() == 4 && a.inviteServers[0] == "10.147.17.5:47620", "n=%zu", a.inviteServers.size() ); }
	printf( "VLAN address also present in the LAN list: listed once\n" );
	{ auto a = BuildAdvert( "", "", { "10.147.17.5" }, sp, { "10.147.17.5" } ); CHECK( a.inviteServers == V( { "10.147.17.5:47620" } ) && a.stun == "10.147.17.5:47621" ); }
	printf( "invalid VLAN entries are ignored\n" );
	{ auto a = BuildAdvert( "", "", { "192.168.1.10" }, sp, { "", "127.0.0.1", "169.254.1.1", "0.0.0.0", "224.0.0.1", "255.255.255.255", "10.1.2", "10.1.2.3:5", "host.example", "010.1.1.1", "10.147.17.5" } );
	  CHECK( a.inviteServers == V( { "10.147.17.5:47620", "192.168.1.10:47620" } ), "n=%zu", a.inviteServers.size() ); }
	printf( "at most 3 VLAN addresses; at most 6 servers in an invite\n" );
	{ auto a = BuildAdvert( "", "", { "192.168.1.1", "192.168.1.2", "192.168.1.3" }, sp, { "10.1.1.1", "10.1.1.2", "10.1.1.3", "10.1.1.4" } ); CHECK( a.inviteServers.size() == 6 && a.inviteServers[2] == "10.1.1.3:47620" ); CHECK( std::find( a.inviteServers.begin(), a.inviteServers.end(), "10.1.1.4:47620" ) == a.inviteServers.end() ); }
	printf( "a reachable public address keeps the public relay (internet joiners must keep working)\n" );
	{ auto a = BuildAdvert( "", "203.0.113.5", { "192.168.1.10" }, sp, { "10.147.17.5" } ); CHECK( a.turn == "203.0.113.5:47622", "TURN follows the relay address (got %s)", a.turn.c_str() ); CHECK( a.reachableFromInternet && a.relayIp == "203.0.113.5" && a.inviteServers == V( { "10.147.17.5:47620", "203.0.113.5:47620", "192.168.1.10:47620" } ) ); }
	printf( "a bad manual public host is still reported in VLAN mode\n" );
	{ auto a = BuildAdvert( "bad host!", "", {}, sp, { "10.147.17.5" } ); CHECK( AnyHas( a.warnings, "not valid" ) ); }
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

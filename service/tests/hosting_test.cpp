// Tests for the built-in host server pieces: netaddr, the UPnP client (against a fake router on loopback),
// BuildAdvert / BuildServerArgv, and EmbeddedServer (with a fake Spawner and a fake /v1/ping server).
// Everything stays on 127.0.0.1; nothing here touches the real network or a real router.
#include <gl/embedded_server.h>
#include <gl/netaddr.h>
#include <gl/upnp.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include "hosting_fakes.h"
namespace net = gl::net;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static bool Has( const std::string &s, const char *sub ) { return s.find( sub ) != std::string::npos; }
static bool AnyHas( const std::vector<std::string> &v, const char *sub ) { for ( auto &s : v ) if ( Has( s, sub ) ) return true; return false; }
static bool Same( const std::vector<std::string> &a, const std::vector<std::string> &b ) { return a == b; }

int main() {
	printf( "netaddr: parsing\n" );
	{
		uint32_t v = 0;
		const char *good[] = { "1.2.3.4", "0.0.0.0", "255.255.255.255", "192.168.1.10", "10.0.0.1" };
		for ( auto g : good ) CHECK( net::ParseIPv4( g, v ), "%s", g );
		CHECK( net::ParseIPv4( "1.2.3.4", v ) && v == 0x01020304u );
		const char *bad[] = { "", "256.1.1.1", "1.2.3", "1.2.3.4.5", "01.2.3.4", "1.2.3.", ".1.2.3", "1..2.3", "1.2.3.4 ", " 1.2.3.4", "a.b.c.d", "1.2.3.4:80", "-1.2.3.4", "1.2.3.04", "1.2.3.4\n", "0x7f.0.0.1", "1234.1.1.1", "999.999.999.999", "1.2.3.-4" };
		for ( auto b : bad ) CHECK( !net::ParseIPv4( b, v ), "should reject '%s'", b );
		CHECK( net::IPv4ToString( 0xC0A8010Au ) == "192.168.1.10" && net::IPv4ToString( 0 ) == "0.0.0.0" && net::IPv4ToString( 0xFFFFFFFFu ) == "255.255.255.255" );
		for ( auto g : good ) { net::ParseIPv4( g, v ); CHECK( net::IPv4ToString( v ) == g, "roundtrip %s", g ); }
	}
	printf( "netaddr: classification\n" );
	{
		struct C { const char *ip; bool priv, cgnat, pub; } cases[] = {
			{ "10.0.0.1", true, false, false }, { "10.255.255.255", true, false, false }, { "172.15.255.255", false, false, true }, { "172.16.0.0", true, false, false },
			{ "172.31.255.255", true, false, false }, { "172.32.0.0", false, false, true }, { "192.168.0.1", true, false, false }, { "192.167.255.255", false, false, true },
			{ "192.169.0.1", false, false, true }, { "100.63.255.255", false, false, true }, { "100.64.0.0", false, true, false }, { "100.127.255.255", false, true, false },
			{ "100.128.0.0", false, false, true }, { "169.254.1.1", false, false, false }, { "127.0.0.1", true, false, false }, { "127.255.255.254", true, false, false },
			{ "224.0.0.1", false, false, false }, { "239.255.255.250", false, false, false }, { "240.0.0.1", false, false, false }, { "255.255.255.255", false, false, false },
			{ "0.0.0.0", false, false, false }, { "8.8.8.8", false, false, true }, { "203.0.113.5", false, false, true }, { "223.255.255.255", false, false, true }, { "1.1.1.1", false, false, true } };
		for ( auto &c : cases ) {
			CHECK( net::IsPrivateStr( c.ip ) == c.priv, "private %s", c.ip ); CHECK( net::IsCgnatStr( c.ip ) == c.cgnat, "cgnat %s", c.ip ); CHECK( net::IsPublicStr( c.ip ) == c.pub, "public %s", c.ip );
		}
		CHECK( !net::IsPublicStr( "garbage" ) && !net::IsPrivateStr( "" ) && !net::IsCgnatStr( "100.64.0" ) );
		CHECK( net::InRange( 0x01020304u, 0, 0 ) && net::InRange( 0xC0A80101u, 0xC0A80000u, 16 ) && !net::InRange( 0xC0A90101u, 0xC0A80000u, 16 ) );
	}

	printf( "upnp: pure helpers\n" );
	{
		std::string h, p; int port = 0;
		CHECK( Upnp::ParseUrl( "http://192.168.1.1:5000/desc.xml", h, port, p ) && h == "192.168.1.1" && port == 5000 && p == "/desc.xml" );
		CHECK( Upnp::ParseUrl( "http://192.168.1.1/", h, port, p ) && port == 80 && p == "/" );
		CHECK( Upnp::ParseUrl( "http://192.168.1.1", h, port, p ) && port == 80 && p == "/" );
		const char *bad[] = { "https://192.168.1.1/x", "http://router.local/x", "http://192.168.1.1:99999/x", "http://192.168.1.1:/x", "http://192.168.1.1:0/x", "http://192.168.1.1/a b", "http://192.168.1.1/a\"b", "http://192.168.1.1:80a/x", "ftp://192.168.1.1/", "", "http://", "http://999.1.1.1/x", "http://192.168.1.1/<x>" };
		for ( auto b : bad ) CHECK( !Upnp::ParseUrl( b, h, port, p ), "should reject '%s'", b );
		CHECK( !Upnp::ParseUrl( "http://192.168.1.1/" + std::string( 700, 'a' ), h, port, p ), "overlong url" );

		auto svc = []( const char *type, const char *ctl ) { return std::string( "<service><serviceType>" ) + type + "</serviceType><controlURL>" + ctl + "</controlURL></service>"; };
		std::string st, ch, cp; int cport = 0;
		std::string x = "<root><device>" + svc( "urn:schemas-upnp-org:service:WANPPPConnection:1", "/ppp" ) + svc( "urn:schemas-upnp-org:service:WANIPConnection:1", "/ip" ) + "</device></root>";
		CHECK( Upnp::ParseDescription( x, "192.168.1.1", 5000, "/desc.xml", st, ch, cport, cp ) && Has( st, "WANIPConnection" ) && cp == "/ip" && ch == "192.168.1.1" && cport == 5000, "WANIP preferred over WANPPP" );
		x = "<root>" + svc( "urn:schemas-upnp-org:service:WANPPPConnection:1", "/ppp" ) + "</root>";
		CHECK( Upnp::ParseDescription( x, "192.168.1.1", 80, "/d.xml", st, ch, cport, cp ) && cp == "/ppp", "PPP alone is accepted" );
		x = "<root>" + svc( "urn:schemas-upnp-org:service:WANCommonInterfaceConfig:1", "/c" ) + "</root>";
		CHECK( !Upnp::ParseDescription( x, "192.168.1.1", 80, "/d.xml", st, ch, cport, cp ), "no WAN connection service" );
		CHECK( !Upnp::ParseDescription( "", "192.168.1.1", 80, "/d.xml", st, ch, cport, cp ) && !Upnp::ParseDescription( "<service>", "192.168.1.1", 80, "/d.xml", st, ch, cport, cp ) );
		x = "<root>" + svc( "urn:schemas-upnp-org:service:WANIPConnection:1", "ctl" ) + "</root>";
		CHECK( Upnp::ParseDescription( x, "192.168.1.1", 80, "/a/b/desc.xml", st, ch, cport, cp ) && cp == "/a/b/ctl", "relative control URL resolves against the description path: %s", cp.c_str() );
		x = "<root>" + svc( "urn:schemas-upnp-org:service:WANIPConnection:1", "http://192.168.1.1:5555/ctl" ) + "</root>";
		CHECK( Upnp::ParseDescription( x, "192.168.1.1", 80, "/d.xml", st, ch, cport, cp ) && cport == 5555 && cp == "/ctl", "absolute control URL on the same host" );
		x = "<root>" + svc( "urn:schemas-upnp-org:service:WANIPConnection:1", "http://192.168.1.99/ctl" ) + "</root>";
		CHECK( !Upnp::ParseDescription( x, "192.168.1.1", 80, "/d.xml", st, ch, cport, cp ), "control URL on another host" );
		x = "<root>" + svc( "urn:schemas-upnp-org:service:WANIPConnection:1", "http://8.8.8.8/ctl" ) + "</root>";
		CHECK( !Upnp::ParseDescription( x, "192.168.1.1", 80, "/d.xml", st, ch, cport, cp ), "control URL on an internet host" );
		x = "<root><URLBase>http://10.9.9.9:80/</URLBase>" + svc( "urn:schemas-upnp-org:service:WANIPConnection:1", "/ctl" ) + "</root>";
		CHECK( Upnp::ParseDescription( x, "192.168.1.1", 5000, "/d.xml", st, ch, cport, cp ) && ch == "192.168.1.1" && cport == 5000, "foreign URLBase is ignored" );
		x = "<root><URLBase>http://192.168.1.1:49152/</URLBase>" + svc( "urn:schemas-upnp-org:service:WANIPConnection:1", "/ctl" ) + "</root>";
		CHECK( Upnp::ParseDescription( x, "192.168.1.1", 5000, "/d.xml", st, ch, cport, cp ) && cport == 49152, "same-host URLBase is honoured" );
		x = "<root>" + svc( "urn:schemas-upnp-org:service:WANIPConnection:1", "/a b" ) + svc( "urn:schemas-upnp-org:service:WANIPConnection:1", "/a\"b" ) + "</root>";
		CHECK( !Upnp::ParseDescription( x, "192.168.1.1", 80, "/d.xml", st, ch, cport, cp ), "unsafe control paths" );
		x = "<root>" + svc( "urn:schemas-upnp-org:service:WANIPConnection:1\"><evil/>", "/ctl" ) + "</root>";
		CHECK( !Upnp::ParseDescription( x, "192.168.1.1", 80, "/d.xml", st, ch, cport, cp ), "service type with markup is not echoed into SOAP" );

		CHECK( Upnp::SoapErrorCode( "<s:Fault><errorCode>725</errorCode></s:Fault>" ) == 725 && Upnp::SoapErrorCode( "<errorCode> 718 </errorCode>" ) == 718 );
		CHECK( Upnp::SoapErrorCode( "" ) == 0 && Upnp::SoapErrorCode( "<ok/>" ) == 0 && Upnp::SoapErrorCode( "<errorCode>x</errorCode>" ) == 0 );
	}

	ServerPorts sp;   // 47620-47623
	std::set<std::string> allKeys = { "TCP/47620", "UDP/47621", "UDP/47622", "UDP/47623", "TCP/47623" };
	printf( "upnp: ok path, mappings, release\n" );
	{
		FakeRouter r( RouterCfg{} ); Upnp u( Opt( r ) ); std::string err;
		CHECK( u.Discover( err ), "%s", err.c_str() );
		CHECK( u.ExternalIp() == "203.0.113.5" && u.LocalIp() == "127.0.0.1", "%s %s", u.ExternalIp().c_str(), u.LocalIp().c_str() );
		CHECK( u.Map( ServerPortMaps( sp ), err ) && err.empty(), "%s", err.c_str() );
		auto m = r.Maps(); std::set<std::string> keys; for ( auto &kv : m ) keys.insert( kv.first );
		CHECK( keys == allKeys, "mapped %zu entries", m.size() );
		for ( auto &kv : m ) CHECK( kv.second == 3600, "%s lease %d", kv.first.c_str(), kv.second );
		for ( auto &kv : r.Clients() ) CHECK( kv.second == "127.0.0.1", "target of %s is %s", kv.first.c_str(), kv.second.c_str() );
		u.Release(); CHECK( r.Maps().empty(), "release removes every mapping we made" );
		int soapAfter = r.Soap(); u.Release(); CHECK( r.Soap() == soapAfter, "second Release does nothing" );
	}
	printf( "upnp: destructor releases\n" );
	{
		FakeRouter r( RouterCfg{} );
		{ Upnp u( Opt( r ) ); std::string err; CHECK( u.Discover( err ) && u.Map( { PortMap{ 47620, false, true } }, err ) ); CHECK( r.Maps().size() == 1 ); }
		CHECK( r.Maps().empty(), "~Upnp removes the mapping" );
	}
	printf( "upnp: Map before Discover, invalid ports\n" );
	{
		FakeRouter r( RouterCfg{} ); Upnp u( Opt( r ) ); std::string err;
		CHECK( !u.Map( ServerPortMaps( sp ), err ) && Has( err, "no router" ), "%s", err.c_str() );
		CHECK( u.Discover( err ) );
		PortMap bad; bad.port = 0; bad.udp = true; PortMap big; big.port = 70000; big.tcp = true; PortMap none; none.port = 47620;   // no protocol selected
		CHECK( !u.Map( { bad, big, none }, err ) && Has( err, "invalid" ), "%s", err.c_str() );
		CHECK( r.Maps().empty() );
	}
	printf( "upnp: router that only allows permanent leases (725)\n" );
	{
		RouterCfg c; c.only725 = true; FakeRouter r( c ); Upnp u( Opt( r ) ); std::string err;
		CHECK( u.Discover( err ) && u.Map( ServerPortMaps( sp ), err ) && err.empty(), "%s", err.c_str() );
		auto m = r.Maps(); CHECK( m.size() == 5, "%zu", m.size() ); for ( auto &kv : m ) CHECK( kv.second == 0, "%s kept lease %d", kv.first.c_str(), kv.second );
		u.Release(); CHECK( r.Maps().empty(), "permanent mappings are still removed by us" );
	}
	printf( "upnp: stale mapping (718) is replaced\n" );
	{
		RouterCfg c; c.stale.insert( "TCP/47620" ); c.stale.insert( "UDP/47621" ); FakeRouter r( c ); Upnp u( Opt( r ) ); std::string err;
		CHECK( u.Discover( err ) && u.Map( ServerPortMaps( sp ), err ) && err.empty(), "%s", err.c_str() );
		CHECK( r.Maps().size() == 5 && r.Maps().count( "TCP/47620" ) == 1, "all five ports end up mapped" );
		auto log = r.Log(); CHECK( std::find( log.begin(), log.end(), "del TCP/47620" ) != log.end(), "stale entry was deleted first" );
		u.Release(); CHECK( r.Maps().empty() );
	}
	printf( "upnp: one port refused, the others still open\n" );
	{
		RouterCfg c; c.refuse = "UDP/47622"; FakeRouter r( c ); Upnp u( Opt( r ) ); std::string err;
		CHECK( u.Discover( err ) && u.Map( ServerPortMaps( sp ), err ), "at least one mapping created" );
		CHECK( Has( err, "UDP/47622" ) && !Has( err, "TCP/47620" ), "%s", err.c_str() );
		CHECK( r.Maps().size() == 4 && !r.Maps().count( "UDP/47622" ) );
		u.Release(); CHECK( r.Maps().empty() );
	}
	printf( "upnp: every port refused -> Map is false\n" );
	{
		RouterCfg c; c.refuseAll = true; FakeRouter r( c ); Upnp u( Opt( r ) ); std::string err;
		CHECK( u.Discover( err ) && !u.Map( ServerPortMaps( sp ), err ), "no mapping created" );
		CHECK( Has( err, "TCP/47620" ) && Has( err, "UDP/47621" ) && Has( err, "UDP/47622" ) && Has( err, "UDP/47623" ) && Has( err, "TCP/47623" ), "%s", err.c_str() );
		CHECK( r.Maps().empty() ); int before = r.Soap(); u.Release(); CHECK( r.Soap() == before, "nothing to release, no SOAP sent" );
	}
	printf( "upnp: hostile LOCATION (internet host) is ignored\n" );
	{
		RouterCfg c; c.location = "http://8.8.8.8:80/desc.xml"; FakeRouter r( c ); Upnp u( Opt( r, 700 ) ); std::string err;
		CHECK( !u.Discover( err ) && Has( err, "outside the local network" ), "%s", err.c_str() ); CHECK( r.Soap() == 0 );
		RouterCfg c2; c2.location = "http://router.example.com/desc.xml"; FakeRouter r2( c2 ); Upnp u2( Opt( r2, 700 ) );
		CHECK( !u2.Discover( err ) && r2.Soap() == 0, "hostname locations are not followed (%s)", err.c_str() );
		RouterCfg c3; c3.location = "http://100.64.0.1/desc.xml"; FakeRouter r3( c3 ); Upnp u3( Opt( r3, 700 ) );
		CHECK( !u3.Discover( err ) && Has( err, "outside" ), "CGNAT range is not a LAN router (%s)", err.c_str() );
	}
	printf( "upnp: foreign controlURL is refused\n" );
	{
		RouterCfg c; c.ctlUrl = "http://127.0.0.2:1/ctl"; FakeRouter r( c ); Upnp u( Opt( r, 700 ) ); std::string err;
		CHECK( !u.Discover( err ), "control URL on a different host" ); CHECK( r.Soap() == 0, "no SOAP was sent anywhere" );
		RouterCfg c2; c2.urlBase = "http://127.0.0.2:" + std::to_string( 1 ) + "/"; c2.ctlUrl = "/ctl"; FakeRouter r2( c2 ); Upnp u2( Opt( r2 ) );
		CHECK( u2.Discover( err ) && u2.ExternalIp() == "203.0.113.5", "foreign URLBase ignored, router on the described host still works (%s)", err.c_str() );
	}
	printf( "upnp: router without a working external address\n" );
	{
		RouterCfg c; c.extIp = "0.0.0.0"; FakeRouter r( c ); Upnp u( Opt( r, 700 ) ); std::string err;
		CHECK( !u.Discover( err ) && Has( err, "no external address" ), "%s", err.c_str() );
		RouterCfg c2; c2.extIp = "not-an-ip"; FakeRouter r2( c2 ); Upnp u2( Opt( r2, 700 ) );
		CHECK( !u2.Discover( err ) && Has( err, "no external address" ), "%s", err.c_str() );
		RouterCfg c3; c3.extIp = "100.64.7.7"; FakeRouter r3( c3 ); Upnp u3( Opt( r3 ) );   // CGNAT: discovery works, the address is just not public
		CHECK( u3.Discover( err ) && u3.ExternalIp() == "100.64.7.7" && net::IsCgnatStr( u3.ExternalIp() ), "CGNAT address is reported as is (caller warns)" );
	}
	printf( "upnp: no router\n" );
	{
		int deadPort = FreePort( SOCK_DGRAM ); UpnpOptions o; o.ssdp = "127.0.0.1:" + std::to_string( deadPort ); o.discoverMs = 400; Upnp u( o ); std::string err;
		auto t0 = std::chrono::steady_clock::now(); CHECK( !u.Discover( err ) && Has( err, "no UPnP router" ), "%s", err.c_str() );
		auto ms = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count(); CHECK( ms < 2000, "gave up in %lld ms", (long long)ms );
		RouterCfg c; c.silent = true; FakeRouter r( c ); Upnp u2( Opt( r, 400 ) ); CHECK( !u2.Discover( err ) && Has( err, "no UPnP router" ), "%s", err.c_str() );
		UpnpOptions bad; bad.ssdp = "not-an-address"; Upnp u3( bad ); CHECK( !u3.Discover( err ) && Has( err, "bad SSDP" ) );
		bad.ssdp = "example.com:1900"; Upnp u4( bad ); CHECK( !u4.Discover( err ) && Has( err, "bad SSDP" ), "SSDP target must be an IPv4 literal" );
	}

	printf( "BuildAdvert: public address found (UPnP)\n" );
	{
		auto a = BuildAdvert( "", "203.0.113.5", { "192.168.1.10" }, sp );
		CHECK( a.reachableFromInternet && a.publicHost == "203.0.113.5" && a.warnings.empty() );
		CHECK( a.localServer == "127.0.0.1:47620" );
		CHECK( Same( a.inviteServers, { "203.0.113.5:47620", "192.168.1.10:47620" } ), "public first, then LAN" );
		CHECK( a.stun == "203.0.113.5:47621,192.168.1.10:47621" && a.turn == "203.0.113.5:47622" && a.relayIp == "203.0.113.5", "stun=%s turn=%s relay=%s", a.stun.c_str(), a.turn.c_str(), a.relayIp.c_str() );
	}
	printf( "BuildAdvert: CGNAT\n" );
	{
		auto a = BuildAdvert( "", "100.64.1.2", { "192.168.1.10" }, sp );
		CHECK( !a.reachableFromInternet && a.publicHost.empty() && AnyHas( a.warnings, "CGNAT" ) && a.warnings.size() == 1 );
		CHECK( Same( a.inviteServers, { "192.168.1.10:47620" } ) && a.turn == "192.168.1.10:47622" && a.relayIp == "192.168.1.10" && a.stun == "192.168.1.10:47621" );
	}
	printf( "BuildAdvert: double NAT\n" );
	{
		auto a = BuildAdvert( "", "192.168.0.5", { "192.168.1.10" }, sp );
		CHECK( !a.reachableFromInternet && AnyHas( a.warnings, "double NAT" ) && a.warnings.size() == 1 && Same( a.inviteServers, { "192.168.1.10:47620" } ) );
		auto b = BuildAdvert( "", "127.0.0.1", { "192.168.1.10" }, sp ); CHECK( !b.reachableFromInternet && AnyHas( b.warnings, "double NAT" ) );
	}
	printf( "BuildAdvert: no public address at all\n" );
	{
		auto a = BuildAdvert( "", "", { "192.168.1.10", "10.8.0.2" }, sp );
		CHECK( !a.reachableFromInternet && AnyHas( a.warnings, "No public address" ) && a.warnings.size() == 1 );
		CHECK( Same( a.inviteServers, { "192.168.1.10:47620", "10.8.0.2:47620" } ) && a.relayIp == "192.168.1.10" );
		auto n = BuildAdvert( "", "", {}, sp ); CHECK( n.inviteServers.empty() && n.stun.empty() && n.turn.empty() && n.relayIp.empty() && !n.warnings.empty(), "nothing to advertise, still a warning" );
	}
	printf( "BuildAdvert: manual address / DDNS\n" );
	{
		auto a = BuildAdvert( "home.example.dyndns.org", "198.51.100.7", { "192.168.1.10" }, sp );
		CHECK( a.reachableFromInternet && a.publicHost == "home.example.dyndns.org" && a.warnings.empty() && a.relayIp == "198.51.100.7" );
		CHECK( a.inviteServers[0] == "home.example.dyndns.org:47620" && a.turn == "home.example.dyndns.org:47622", "%s", a.inviteServers[0].c_str() );
		auto b = BuildAdvert( "home.example.dyndns.org", "", { "192.168.1.10" }, sp );
		CHECK( !b.reachableFromInternet && AnyHas( b.warnings, "could not be resolved" ) && Same( b.inviteServers, { "192.168.1.10:47620" } ) );
		auto c = BuildAdvert( "203.0.113.9", "", { "192.168.1.10" }, sp );
		CHECK( c.reachableFromInternet && c.publicHost == "203.0.113.9" && c.relayIp == "203.0.113.9" && c.warnings.empty(), "IPv4 literal typed by the user" );
		auto d = BuildAdvert( "bad host:80", "", { "192.168.1.10" }, sp );
		CHECK( !d.reachableFromInternet && AnyHas( d.warnings, "not valid" ) && d.warnings.size() == 1 && Same( d.inviteServers, { "192.168.1.10:47620" } ) );
		auto e = BuildAdvert( "home.example.dyndns.org", "100.64.0.9", { "192.168.1.10" }, sp );
		CHECK( !e.reachableFromInternet && AnyHas( e.warnings, "CGNAT" ), "a name that resolves to a CGNAT address is not reachable either" );
		auto f = BuildAdvert( "10.1.2.3", "", { "192.168.1.10" }, sp ); CHECK( !f.reachableFromInternet && !f.warnings.empty(), "a private literal is not a public address" );
	}
	printf( "BuildAdvert: LAN address filtering\n" );
	{
		auto a = BuildAdvert( "", "203.0.113.5", { "127.0.0.1", "169.254.7.7", "8.8.8.8", "garbage", "", "192.168.1.10", "192.168.1.10", "10.8.0.2", "100.64.5.5", "172.16.0.9", "224.0.0.1" }, sp );
		CHECK( Same( a.inviteServers, { "203.0.113.5:47620", "192.168.1.10:47620", "10.8.0.2:47620", "100.64.5.5:47620" } ), "%zu entries, first LAN %s", a.inviteServers.size(), a.inviteServers.size() > 1 ? a.inviteServers[1].c_str() : "" );
		CHECK( a.inviteServers.size() <= 6 );
		auto b = BuildAdvert( "", "", { "127.0.0.1", "169.254.1.1", "8.8.8.8" }, sp ); CHECK( b.inviteServers.empty() );
	}
	printf( "BuildServerArgv / ServerPortMaps / ValidPublicHost\n" );
	{
		auto a = BuildAdvert( "", "203.0.113.5", { "192.168.1.10" }, sp ); auto v = BuildServerArgv( "C:\\gl\\gamelink-server.exe", sp, a );
		auto val = [&]( const char *k ) -> std::string { for ( size_t i = 0; i + 1 < v.size(); i++ ) if ( v[i] == k ) return v[i + 1]; return "<missing>"; };
		CHECK( v[0] == "C:\\gl\\gamelink-server.exe" && val( "-http" ) == ":47620" && val( "-stun" ) == ":47621" && val( "-turn" ) == ":47622" && val( "-relay-udp" ) == ":47623" && val( "-relay-tcp" ) == ":47623" && val( "-region" ) == "host" );
		CHECK( val( "-public-stun" ) == a.stun && val( "-public-turn" ) == "203.0.113.5:47622" && val( "-relay-ip" ) == "203.0.113.5" && val( "-public-udp" ) == "203.0.113.5:47623" && val( "-public-tcp" ) == "203.0.113.5:47623" );
		CHECK( !AnyHas( v, "key" ) && !AnyHas( v, "secret" ) && !AnyHas( v, ".pem" ), "no key or secret files on the command line" );
		auto n = BuildServerArgv( "x.exe", sp, BuildAdvert( "", "", {}, sp ) ); CHECK( val( "-http" ) == ":47620" && std::find( n.begin(), n.end(), "-public-stun" ) == n.end() && std::find( n.begin(), n.end(), "-public-udp" ) == n.end(), "optional flags are left out when empty" );
		ServerPorts q; q.http = 1000; q.stun = 1001; q.turn = 1002; q.relay = 1003; auto w = BuildServerArgv( "x.exe", q, BuildAdvert( "", "", { "192.168.1.2" }, q ) );
		bool ok = false; for ( size_t i = 0; i + 1 < w.size(); i++ ) if ( w[i] == "-public-udp" && w[i + 1] == "192.168.1.2:1003" ) ok = true; CHECK( ok, "custom ports flow through" );
		auto m = ServerPortMaps( sp ); CHECK( m.size() == 4 && m[0].port == 47620 && m[0].tcp && !m[0].udp && m[1].port == 47621 && m[1].udp && !m[1].tcp && m[2].port == 47622 && m[2].udp && m[3].port == 47623 && m[3].udp && m[3].tcp );
		const char *good[] = { "1.2.3.4", "example.com", "my-home.dyndns.org", "a.b", "HOME.Example.ORG" }; for ( auto g : good ) CHECK( ValidPublicHost( g ), "%s", g );
		const char *bad[] = { "", "localhost", "router", "host:80", "a b.com", "http://x.com", "x.com/path", ".x.com", "x.com.", "-x.com", "a..b.com", "x_y.com", "ex\nample.com", "exa mple.com" }; for ( auto b : bad ) CHECK( !ValidPublicHost( b ), "should reject '%s'", b );
		CHECK( !ValidPublicHost( std::string( 101, 'a' ) + ".com" ), "too long" );
		CHECK( ResolveIPv4( "127.0.0.1" ) == "127.0.0.1" && ResolveIPv4( "localhost" ) == "127.0.0.1" );
	}

	printf( "EmbeddedServer: ready\n" );
	{
		PingServer ping; ServerPorts p; p.http = ping.Port(); std::atomic<bool> killed{ false }; std::vector<std::string> argv; int spawns = 0;
		EmbeddedServer es( [&]( const std::vector<std::string> &a, std::string & ) { argv = a; spawns++; return std::unique_ptr<ChildProcess>( new FakeProc( -1, &killed ) ); } );
		std::string err; auto adv = BuildAdvert( "", "203.0.113.5", { "192.168.1.10" }, p );
		CHECK( es.Start( "gamelink-server.exe", p, adv, err, 3000 ), "%s", err.c_str() ); CHECK( es.Running() && spawns == 1 );
		CHECK( !argv.empty() && argv[0] == "gamelink-server.exe" && argv[2] == ":" + std::to_string( p.http ), "argv[2]=%s", argv.size() > 2 ? argv[2].c_str() : "" );
		es.Stop(); CHECK( killed && !es.Running(), "Stop kills the child" ); es.Stop();
	}
	printf( "EmbeddedServer: Start twice replaces the old child\n" );
	{
		PingServer ping; ServerPorts p; p.http = ping.Port(); std::atomic<bool> k1{ false }, k2{ false }; int n = 0;
		EmbeddedServer es( [&]( const std::vector<std::string> &, std::string & ) { return std::unique_ptr<ChildProcess>( new FakeProc( -1, n++ == 0 ? &k1 : &k2 ) ); } );
		std::string err; Advert a; CHECK( es.Start( "s.exe", p, a, err, 3000 ) && es.Start( "s.exe", p, a, err, 3000 ), "%s", err.c_str() );
		CHECK( k1 && !k2 && es.Running(), "first child killed, second running" ); es.Stop(); CHECK( k2 );
	}
	printf( "EmbeddedServer: dies at start\n" );
	{
		ServerPorts p; p.http = FreePort( SOCK_STREAM ); std::atomic<bool> killed{ false };
		EmbeddedServer es( [&]( const std::vector<std::string> &, std::string & ) { return std::unique_ptr<ChildProcess>( new FakeProc( 0, &killed ) ); } );
		std::string err; Advert a; auto t0 = std::chrono::steady_clock::now();
		CHECK( !es.Start( "s.exe", p, a, err, 5000 ) && Has( err, "stopped right after starting" ) && Has( err, std::to_string( p.http ).c_str() ), "%s", err.c_str() ); CHECK( !es.Running() );
		CHECK( std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count() < 1500, "does not wait for the timeout" );
	}
	printf( "EmbeddedServer: an old server answers while ours dies\n" );
	{
		PingServer ping; ServerPorts p; p.http = ping.Port(); std::atomic<bool> killed{ false };
		EmbeddedServer es( [&]( const std::vector<std::string> &, std::string & ) { return std::unique_ptr<ChildProcess>( new FakeProc( 1, &killed ) ); } );   // alive once, then dead
		std::string err; Advert a; CHECK( !es.Start( "s.exe", p, a, err, 3000 ) && Has( err, "stopped right after starting" ), "must not report success for a foreign server: %s", err.c_str() ); CHECK( !es.Running() );
	}
	printf( "EmbeddedServer: never becomes ready\n" );
	{
		ServerPorts p; p.http = FreePort( SOCK_STREAM ); std::atomic<bool> killed{ false };
		EmbeddedServer es( [&]( const std::vector<std::string> &, std::string & ) { return std::unique_ptr<ChildProcess>( new FakeProc( -1, &killed ) ); } );
		std::string err; Advert a; CHECK( !es.Start( "s.exe", p, a, err, 500 ) && Has( err, "did not become ready" ), "%s", err.c_str() ); CHECK( killed && !es.Running(), "child is killed" );
	}
	printf( "EmbeddedServer: the server's own words reach the error\n" );
	{
		ServerPorts p; p.http = FreePort( SOCK_STREAM ); std::atomic<bool> killed{ false }; std::string err; Advert a;
		EmbeddedServer e1( [&]( const std::vector<std::string> &, std::string & ) { auto *c = new FakeProc( 0, &killed ); c->tail = "listen tcp :47620: bind: address already in use"; return std::unique_ptr<ChildProcess>( c ); } );
		CHECK( !e1.Start( "s.exe", p, a, err, 2000 ) && Has( err, "stopped right after starting" ) && Has( err, "The server said: listen tcp :47620: bind: address already in use" ), "%s", err.c_str() );
		EmbeddedServer e2( [&]( const std::vector<std::string> &, std::string & ) { auto *c = new FakeProc( -1, &killed ); c->tail = "flag provided but not defined: -x"; return std::unique_ptr<ChildProcess>( c ); } );
		CHECK( !e2.Start( "s.exe", p, a, err, 400 ) && Has( err, "did not become ready" ) && Has( err, "flag provided but not defined" ), "%s", err.c_str() );
	}
	printf( "EmbeddedServer: spawn failures\n" );
	{
		ServerPorts p; Advert a; std::string err;
		EmbeddedServer e1( [&]( const std::vector<std::string> &, std::string &why ) { why = "boom"; return std::unique_ptr<ChildProcess>(); } );
		CHECK( !e1.Start( "s.exe", p, a, err ) && err == "boom", "%s", err.c_str() );
		EmbeddedServer e2( [&]( const std::vector<std::string> &, std::string & ) { return std::unique_ptr<ChildProcess>(); } );
		CHECK( !e2.Start( "s.exe", p, a, err ) && Has( err, "could not be started" ), "%s", err.c_str() );
		EmbeddedServer e3( [&]( const std::vector<std::string> &, std::string & ) { return std::unique_ptr<ChildProcess>(); } );
		CHECK( !e3.Start( "", p, a, err ) && Has( err, "not installed" ), "%s", err.c_str() );
		EmbeddedServer e4( Spawner{} ); CHECK( !e4.Start( "s.exe", p, a, err ) && Has( err, "cannot be started" ), "%s", err.c_str() );
	}

	printf( "\n%d checks, %d failed\n", g_checks, g_fail );
	return g_fail ? 1 : 0;
}

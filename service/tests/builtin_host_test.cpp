// BuiltinHost: the whole "Host without a server" lifecycle with a fake router, fake spawner, fake netsh and fake DNS.
#include <gl/builtin_host.h>
#include "hosting_fakes.h"
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static bool Has( const std::string &s, const char *sub ) { return s.find( sub ) != std::string::npos; }
static bool AnyHas( const std::vector<std::string> &v, const char *sub ) { for ( auto &s : v ) if ( Has( s, sub ) ) return true; return false; }

#ifdef _WIN32
static const std::string kTestServerExe = "C:\\GameLink\\gamelink-server.exe";
static const std::string kOtherServerExe = "C:\\GameLink\\evil.exe";
#else
static const std::string kTestServerExe = "/opt/gl/gamelink-server.exe";
static const std::string kOtherServerExe = "/opt/gl/evil.exe";
#endif

struct Rig {
	PingServer ping; FakeRouter router; std::atomic<bool> killed{ false }; int spawns = 0; bool childDies = false;
	std::vector<std::vector<std::string>> netsh; bool netshOk = true; std::vector<std::string> lan{ "192.168.1.10" }; std::map<std::string, std::string> dns;
	std::unique_ptr<BuiltinHost> hp; BuiltinHost &H() { return *hp; }
	static BuiltinHostOptions Make( Rig &r ) {
		BuiltinHostOptions o; o.serverExe = kTestServerExe; o.ports.http = r.ping.Port(); o.ports.stun = r.ping.Port() + 1; o.ports.turn = r.ping.Port() + 2; o.ports.relay = r.ping.Port() + 3;
		o.upnp.ssdp = r.router.Ssdp(); o.upnp.discoverMs = 700; o.readyMs = 3000;
		o.spawn = [&r]( const std::vector<std::string> &, std::string & ) { r.spawns++; r.killed = false; return std::unique_ptr<ChildProcess>( new FakeProc( r.childDies ? 0 : -1, &r.killed ) ); };
		o.localIPv4s = [&r] { return r.lan; };
		o.runNetsh = [&r]( const std::vector<std::string> &argv, std::string & ) { r.netsh.push_back( argv ); return r.netshOk; };
		o.resolve = [&r]( const std::string &h ) { auto it = r.dns.find( h ); return it == r.dns.end() ? std::string() : it->second; };
		return o;
	}
	explicit Rig( RouterCfg c = RouterCfg{} ) : router( c ), hp( new BuiltinHost( BuiltinHostOptions() ) ) {}
	void Init() { hp.reset( new BuiltinHost( Make( *this ) ) ); }
	int AddRules() const { int n = 0; for ( auto &a : netsh ) if ( a.size() > 4 && a[3] == "add" ) n++; return n; }
	int DelRules() const { int n = 0; for ( auto &a : netsh ) if ( a.size() > 4 && a[3] == "delete" ) n++; return n; }
};
static std::string P( const Rig &r, int off = 0 ) { return std::to_string( r.ping.Port() + off ); }

int main() {
	printf( "public address via UPnP: full start and full cleanup\n" );
	{
		RouterCfg c; Rig r( c ); r.Init(); BuiltinHostResult res; std::string err;
		CHECK( r.H().Start( "", true, res, err ), "%s", err.c_str() ); CHECK( r.H().Running() && r.spawns == 1 );
		CHECK( res.servers == std::vector<std::string>{ "127.0.0.1:" + P( r ) }, "%s", res.servers.empty() ? "" : res.servers[0].c_str() );
		CHECK( res.inviteServers.size() == 2 && res.inviteServers[0] == "203.0.113.5:" + P( r ) && res.inviteServers[1] == "192.168.1.10:" + P( r ), "%s", res.inviteServers.empty() ? "" : res.inviteServers[0].c_str() );
		CHECK( res.reachableFromInternet && res.publicHost == "203.0.113.5" && res.upnpMapped && res.warnings.empty() );
		CHECK( r.router.Maps().size() == 5, "%zu mappings", r.router.Maps().size() );
		CHECK( r.AddRules() == 1 && res.firewallRule == "GameLink Server" && r.H().FirewallRule() == "GameLink Server", "rule" );
		bool prog = false; for ( auto &a : r.netsh ) if ( a.size() > 4 && a[3] == "add" ) for ( auto &x : a ) if ( x == "program=" + kTestServerExe ) prog = true; CHECK( prog, "rule is for gamelink-server.exe" );
		CHECK( r.netsh[0][3] == "delete", "a stale rule is removed before adding" );
		r.H().Stop(); CHECK( r.killed && !r.H().Running(), "child killed" ); CHECK( r.router.Maps().empty(), "ports closed" ); CHECK( r.DelRules() == 2 && r.H().FirewallRule().empty(), "rule removed" ); r.H().Stop(); CHECK( r.DelRules() == 2, "second Stop does nothing" );
	}
	printf( "CGNAT: no ports opened, warning, LAN only\n" );
	{
		RouterCfg c; c.extIp = "100.64.7.7"; Rig r( c ); r.Init(); BuiltinHostResult res; std::string err;
		CHECK( r.H().Start( "", true, res, err ), "%s", err.c_str() ); CHECK( !res.reachableFromInternet && AnyHas( res.warnings, "CGNAT" ) && res.inviteServers.size() == 1 && res.inviteServers[0] == "192.168.1.10:" + P( r ) );
		CHECK( r.router.Maps().empty() && !res.upnpMapped, "no point opening ports on a shared address" );
	}
	printf( "double NAT\n" );
	{
		RouterCfg c; c.extIp = "192.168.0.5"; Rig r( c ); r.Init(); BuiltinHostResult res; std::string err;
		CHECK( r.H().Start( "", true, res, err ) && !res.reachableFromInternet && AnyHas( res.warnings, "double NAT" ) && r.router.Maps().empty(), "%s", err.c_str() );
	}
	printf( "no router / UPnP switched off\n" );
	{
		RouterCfg c; c.silent = true; Rig r( c ); r.Init(); BuiltinHostResult res; std::string err;
		CHECK( r.H().Start( "", true, res, err ) && !res.reachableFromInternet && AnyHas( res.warnings, "No public address" ) && res.inviteServers.size() == 1, "%s", err.c_str() ); r.H().Stop();
		Rig r2; r2.Init(); BuiltinHostResult res2; CHECK( r2.H().Start( "", false, res2, err ) && AnyHas( res2.warnings, "No public address" ), "%s", err.c_str() ); CHECK( r2.router.Soap() == 0, "UPnP off: the router is never contacted" );
	}
	printf( "manual public address / DDNS\n" );
	{
		Rig r; r.dns[ "home.example.dyndns.org" ] = "198.51.100.7"; r.Init(); BuiltinHostResult res; std::string err;
		CHECK( r.H().Start( "  home.example.dyndns.org \n", false, res, err ), "%s", err.c_str() ); CHECK( res.reachableFromInternet && res.inviteServers[0] == "home.example.dyndns.org:" + P( r ) && res.warnings.empty(), "typed address is trimmed and used" ); r.H().Stop();
		BuiltinHostResult res2; CHECK( r.H().Start( "nowhere.example.org", false, res2, err ) && !res2.reachableFromInternet && AnyHas( res2.warnings, "could not be resolved" ) );
		BuiltinHostResult res3; CHECK( r.H().Start( "bad host:80", false, res3, err ) && AnyHas( res3.warnings, "not valid" ) );
	}
	printf( "a name does not override a router that reports CGNAT\n" );
	{
		RouterCfg c; c.extIp = "100.64.1.1"; Rig r( c ); r.dns[ "home.example.dyndns.org" ] = "198.51.100.7"; r.Init(); BuiltinHostResult res; std::string err;
		CHECK( r.H().Start( "home.example.dyndns.org", true, res, err ) && !res.reachableFromInternet && AnyHas( res.warnings, "CGNAT" ), "%s", err.c_str() );
	}
	printf( "router refuses every port\n" );
	{
		RouterCfg c; c.refuseAll = true; Rig r( c ); r.Init(); BuiltinHostResult res; std::string err;
		CHECK( r.H().Start( "", true, res, err ), "%s", err.c_str() ); CHECK( !res.upnpMapped && AnyHas( res.warnings, "refused to open the ports" ) && AnyHas( res.warnings, P( r ).c_str() ), "the warning names the ports to forward" );
		CHECK( res.reachableFromInternet, "the address is public, only forwarding is missing: still advertised" );
	}
	printf( "no network address at all\n" );
	{
		RouterCfg c; c.silent = true; Rig r( c ); r.lan.clear(); r.Init(); BuiltinHostResult res; std::string err;
		CHECK( !r.H().Start( "", true, res, err ) && Has( err, "network address" ), "%s", err.c_str() ); CHECK( r.spawns == 0 && r.AddRules() == 0, "nothing was started or opened" );
	}
	printf( "server dies at start: everything is undone\n" );
	{
		Rig r; r.childDies = true; r.Init(); BuiltinHostResult res; std::string err;
		CHECK( !r.H().Start( "", true, res, err ) && Has( err, "stopped right after starting" ), "%s", err.c_str() );
		CHECK( r.router.Maps().empty() && r.AddRules() == 1 && r.DelRules() == 2 && r.H().FirewallRule().empty() && !r.H().Running(), "ports closed, rule removed" );
	}
	printf( "firewall rule cannot be added: warning, host still starts\n" );
	{
		Rig r; r.netshOk = false; r.Init(); BuiltinHostResult res; std::string err;
		CHECK( r.H().Start( "", true, res, err ), "%s", err.c_str() ); CHECK( AnyHas( res.warnings, "Firewall" ) && res.firewallRule.empty() && r.H().FirewallRule().empty() );
	}
	printf( "no firewall handler (not Windows): fine\n" );
	{
		Rig r; BuiltinHostOptions o = Rig::Make( r ); o.runNetsh = nullptr; r.hp.reset( new BuiltinHost( o ) ); BuiltinHostResult res; std::string err;
		CHECK( r.H().Start( "", true, res, err ) && res.warnings.empty(), "%s", err.c_str() ); CHECK( r.H().FirewallRule().empty() );
	}
	printf( "not installed / cannot spawn\n" );
	{
		Rig r; BuiltinHostOptions o = Rig::Make( r ); o.serverExe = ""; r.hp.reset( new BuiltinHost( o ) ); BuiltinHostResult res; std::string err;
		CHECK( !r.H().Start( "", true, res, err ) && Has( err, "not installed" ), "%s", err.c_str() ); CHECK( r.router.Soap() == 0, "nothing touched" );
		o.serverExe = kTestServerExe; o.spawn = nullptr; r.hp.reset( new BuiltinHost( o ) ); CHECK( !r.H().Start( "", true, res, err ) && Has( err, "cannot be started" ) && r.router.Soap() == 0 );
		o.spawn = Rig::Make( r ).spawn; o.serverExe = kOtherServerExe; r.hp.reset( new BuiltinHost( o ) ); CHECK( r.H().Start( "", false, res, err ) && AnyHas( res.warnings, "Firewall" ), "a program that is not gamelink-server.exe never gets a firewall rule" ); CHECK( r.AddRules() == 0 );
	}
	printf( "restart: the first run is cleaned up\n" );
	{
		RouterCfg c; Rig r( c ); r.Init(); BuiltinHostResult res; std::string err;
		CHECK( r.H().Start( "", true, res, err ) && r.H().Start( "", true, res, err ), "%s", err.c_str() ); CHECK( r.router.Maps().size() == 5 && r.spawns == 2 && r.H().Running() ); r.H().Stop(); CHECK( r.router.Maps().empty() );
	}
	printf( "destructor cleans up\n" );
	{
		RouterCfg c; Rig r( c ); r.Init(); BuiltinHostResult res; std::string err; CHECK( r.H().Start( "", true, res, err ) ); r.hp.reset( new BuiltinHost( BuiltinHostOptions() ) ); CHECK( r.router.Maps().empty() && r.killed && r.DelRules() == 2, "assigning over the host runs ~BuiltinHost" );
	}
	printf( "\n%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

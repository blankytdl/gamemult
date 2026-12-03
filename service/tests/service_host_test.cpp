// ServiceCore "host" without servers (the built-in server), end to end on Linux: real ServiceCore + Engine + Session + BuiltinHost,
// with a fake router, a fake gamelink-server (ping only), fake netsh and a stub Transport (no GameNetworkingSockets).
#include <gl/compat.h>
#include <gl/invite.h>
#include <gl/service_core.h>
#include "hosting_fakes.h"
#include <chrono>
#include <fstream>
#include <filesystem>
#include <random>
#include <sstream>
using namespace gl;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static bool Has( const std::string &s, const char *sub ) { return s.find( sub ) != std::string::npos; }
namespace fs = std::filesystem;

struct FakeIO : vlan::PacketIO {
	int Read( uint8_t *, size_t, int ms ) override { std::this_thread::sleep_for( std::chrono::milliseconds( ms > 0 ? ms : 1 ) ); return 0; }
	bool Write( const uint8_t *, size_t ) override { return true; }
};
static bool Eq( const std::vector<std::string> &a, std::initializer_list<std::string> b ) { return a == std::vector<std::string>( b ); }
static Json Parse( const std::string &s ) { Json j; if ( !ParseJson( s, j ) ) printf( "  bad JSON: %s\n", s.c_str() ); return j; }
static std::vector<std::string> Strs( const Json &j, const char *k ) { std::vector<std::string> v; if ( auto *a = j.get( k ) ) if ( a->type == Json::Arr ) for ( auto &e : a->a ) v.push_back( e.s ); return v; }
static bool Flag( const Json &j, const char *k ) { auto *v = j.get( k ); return v && v->type == Json::Bool && v->b; }
static bool WaitFor( const std::function<bool()> &f, int ms = 3000 ) { auto t0 = std::chrono::steady_clock::now(); while ( !f() ) { if ( std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count() > ms ) return false; std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) ); } return true; }

struct Rig {
	PingServer ping; FakeRouter router; std::atomic<bool> killed{ false }; int spawns = 0; bool childDies = false; std::string exe = "/opt/gl/gamelink-server.exe";
	std::mutex nm; std::vector<std::vector<std::string>> netsh; std::vector<std::string> lan{ "192.168.1.10" }; fs::path dir, state;
	explicit Rig( RouterCfg c = RouterCfg{} ) : router( c ) {
		std::mt19937_64 g( std::random_device{}() ); dir = fs::temp_directory_path() / ( "gl_svc_host_" + std::to_string( g() ) ); fs::create_directories( dir ); state = dir / "state.json";
	}
	~Rig() { std::error_code ec; fs::remove_all( dir, ec ); }
	svc::ServiceOptions Opts() {
		svc::ServiceOptions o; o.stateFile = state.string(); o.openAdapter = []( uint32_t, int, int, std::string & ) { return std::unique_ptr<vlan::PacketIO>( new FakeIO ); };
		o.revocationPollMs = 100000; o.chatExe = "/opt/gl/gamelink-chat.exe";
		auto &b = o.builtinHost; b.serverExe = exe; b.ports.http = ping.Port(); b.ports.stun = ping.Port() + 1; b.ports.turn = ping.Port() + 2; b.ports.relay = ping.Port() + 3;
		b.upnp.ssdp = router.Ssdp(); b.upnp.discoverMs = 700; b.readyMs = 3000;
		b.spawn = [this]( const std::vector<std::string> &, std::string & ) { spawns++; killed = false; return std::unique_ptr<ChildProcess>( new FakeProc( childDies ? 0 : -1, &killed ) ); };
		b.localIPv4s = [this] { return lan; };
		b.runNetsh = [this]( const std::vector<std::string> &a, std::string & ) { std::lock_guard<std::mutex> g( nm ); netsh.push_back( a ); return true; };
		o.runNetsh = b.runNetsh; return o;
	}
	bool HasNetsh( const char *verb, const std::string &needle ) { std::lock_guard<std::mutex> g( nm ); for ( auto &a : netsh ) if ( a.size() > 3 && a[3] == verb ) for ( auto &x : a ) if ( x.find( needle ) != std::string::npos ) return true; return false; }
	// Replays the netsh log like Windows would: an add puts the named rule in the set (a duplicate name stays one rule), a delete takes it out. Returns the argv of the rule if it is live now, else empty.
	std::vector<std::string> LiveRule( const std::string &name ) { std::lock_guard<std::mutex> g( nm ); std::vector<std::string> live; for ( auto &a : netsh ) { if ( a.size() < 6 ) continue; bool me = false; for ( auto &x : a ) if ( x == "name=" + name ) me = true; if ( !me ) continue; if ( a[3] == "add" ) live = a; else if ( a[3] == "delete" ) live.clear(); } return live; }
	int Count( const char *verb ) { std::lock_guard<std::mutex> g( nm ); int n = 0; for ( auto &a : netsh ) if ( a.size() > 3 && a[3] == verb ) n++; return n; }
	std::string P( int off = 0 ) const { return std::to_string( ping.Port() + off ); }
	std::string StateText() { std::ifstream f( state, std::ios::binary ); std::stringstream ss; ss << f.rdbuf(); return ss.str(); }
};

int main() {
	printf( "host with no servers: public address, invite carries public + LAN\n" );
	{
		Rig r; { svc::ServiceCore core( r.Opts() );
			Json h = Parse( core.Handle( R"({"cmd":"host"})" ) ); CHECK( Flag( h, "ok" ), "%s", h.str( "error" ).c_str() ); CHECK( Flag( h, "builtin" ) && Strs( h, "warnings" ).empty() );
			Invite iv; std::string err; int64_t now = (int64_t)std::chrono::duration_cast<std::chrono::seconds>( std::chrono::system_clock::now().time_since_epoch() ).count();
			CHECK( DecodeInvite( h.str( "invite" ), now, iv, err ), "%s", err.c_str() );
			CHECK( Eq( iv.servers, { "203.0.113.5:" + r.P(), "192.168.1.10:" + r.P() } ), "invite servers: %s", iv.servers.empty() ? "" : iv.servers[0].c_str() );
			Json st = Parse( core.Handle( R"({"cmd":"status"})" ) ); CHECK( st.str( "state" ) == "hosting" && Flag( st, "builtin" ) && Strs( st, "warnings" ).empty() );
			CHECK( r.router.Maps().size() == 5 && r.HasNetsh( "add", "name=GameLink Server" ) && r.Count( "add" ) == 2 && r.spawns == 1, "ports opened, the server rule (and the chat rule) added, server started" );
			CHECK( Has( r.StateText(), "\"serverRule\":\"GameLink Server\"" ), "state file remembers the rule: %s", r.StateText().c_str() );
			CHECK( !Flag( Parse( core.Handle( R"({"cmd":"host"})" ) ), "ok" ), "second host is refused" );
			Json lv = Parse( core.Handle( R"({"cmd":"leave"})" ) ); CHECK( Flag( lv, "ok" ) );
			CHECK( r.killed && r.router.Maps().empty() && r.Count( "delete" ) >= 2, "leave stops the server, closes the ports, removes the rule" );
			CHECK( !fs::exists( r.state ), "state file removed" );
			Json st2 = Parse( core.Handle( R"({"cmd":"status"})" ) ); CHECK( st2.str( "state" ) == "idle" && !Flag( st2, "builtin" ) && Strs( st2, "warnings" ).empty() );
		} }
	printf( "the chat app's firewall rule: virtual network only, only during a session\n" );
	{
		Rig r; { svc::ServiceCore core( r.Opts() );
			CHECK( !r.HasNetsh( "add", "name=GameLink Chat" ), "no session, no rule" ); Json h = Parse( core.Handle( R"({"cmd":"host"})" ) ); CHECK( Flag( h, "ok" ), "%s", h.str( "error" ).c_str() );
			CHECK( r.HasNetsh( "add", "name=GameLink Chat" ) && r.HasNetsh( "add", "program=/opt/gl/gamelink-chat.exe" ) && r.HasNetsh( "add", "remoteip=10.77.0.0/24" ), "rule for the chat program, from the virtual network only" );
			CHECK( !r.HasNetsh( "add", "remoteip=any" ) && !r.HasNetsh( "add", "remoteip=0.0.0.0" ), "never open to anyone else" ); CHECK( Has( r.StateText(), "\"chatRule\":\"GameLink Chat\"" ), "remembered for crash recovery: %s", r.StateText().c_str() );
			// WIP13: voice and screen share are UDP on the virtual LAN. The rule must therefore not narrow the protocol or the ports (netsh default = any protocol, any port),
			// must be an inbound allow, enabled, and must stay limited to the virtual network by remoteip.
			{ auto live = r.LiveRule( "GameLink Chat" ); CHECK( !live.empty(), "the chat rule is live during the session" ); bool narrowed = false, dirIn = false, allow = false, enabled = false, scoped = false; for ( auto &x : live ) { if ( x.rfind( "protocol=", 0 ) == 0 || x.rfind( "localport=", 0 ) == 0 || x.rfind( "remoteport=", 0 ) == 0 ) narrowed = true; if ( x == "dir=in" ) dirIn = true; if ( x == "action=allow" ) allow = true; if ( x == "enable=yes" ) enabled = true; if ( x == "remoteip=10.77.0.0/24" ) scoped = true; }
			  CHECK( !narrowed, "no protocol/port restriction: UDP (voice, video) and TCP (chat) are both covered" ); CHECK( dirIn && allow && enabled && scoped, "inbound allow, enabled, virtual network only" ); }
			int dels = r.Count( "delete" ); core.Handle( R"({"cmd":"leave"})" ); CHECK( r.Count( "delete" ) > dels && r.HasNetsh( "delete", "name=GameLink Chat" ), "removed when the session ends" ); CHECK( r.LiveRule( "GameLink Chat" ).empty() && r.LiveRule( "GameLink Server" ).empty(), "after leave no GameLink rule is left live (replayed netsh log)" ); CHECK( !fs::exists( r.state ), "state file cleared" ); }
		Rig r2; { auto o = r2.Opts(); o.chatExe = ""; svc::ServiceCore core( o ); core.Handle( R"({"cmd":"host"})" ); CHECK( !r2.HasNetsh( "add", "GameLink Chat" ), "no chat program installed: no rule" ); core.Handle( R"({"cmd":"leave"})" ); }
		Rig r3; { auto o = r3.Opts(); o.chatExe = "relative/chat.exe"; svc::ServiceCore core( o ); Json h = Parse( core.Handle( R"({"cmd":"host"})" ) ); CHECK( Flag( h, "ok" ) && !r3.HasNetsh( "add", "GameLink Chat" ), "an invalid program path is refused by the rule builder and hosting still works" ); core.Handle( R"({"cmd":"leave"})" ); }
		Rig r4; { std::ofstream( r4.state ) << R"({"dir":"","rule":"","swapped":false,"serverRule":"","chatRule":"GameLink Chat"})"; } { svc::ServiceCore core( r4.Opts() ); CHECK( r4.HasNetsh( "delete", "name=GameLink Chat" ) && !fs::exists( r4.state ), "a crash leaves no chat rule behind" ); }
	}
	printf( "CGNAT: warnings reach the host response and status\n" );
	{
		RouterCfg c; c.extIp = "100.64.9.9"; Rig r( c ); svc::ServiceCore core( r.Opts() );
		Json h = Parse( core.Handle( R"({"cmd":"host"})" ) ); CHECK( Flag( h, "ok" ), "%s", h.str( "error" ).c_str() );
		auto w = Strs( h, "warnings" ); CHECK( w.size() == 1 && Has( w[0], "CGNAT" ), "%zu warnings", w.size() );
		Invite iv; std::string err; CHECK( DecodeInvite( h.str( "invite" ), 0, iv, err ) && Eq( iv.servers, { "192.168.1.10:" + r.P() } ), "LAN only: %s", err.c_str() );
		auto sw = Strs( Parse( core.Handle( R"({"cmd":"status"})" ) ), "warnings" ); CHECK( sw.size() == 1 && Has( sw[0], "CGNAT" ) );
		core.Handle( R"({"cmd":"leave"})" );
	}
	printf( "manual public address and upnp:false\n" );
	{
		Rig r; svc::ServiceCore core( r.Opts() );
		Json h = Parse( core.Handle( R"({"cmd":"host","publicHost":"198.51.100.7","upnp":false})" ) ); CHECK( Flag( h, "ok" ), "%s", h.str( "error" ).c_str() );
		Invite iv; std::string err; CHECK( DecodeInvite( h.str( "invite" ), 0, iv, err ) && iv.servers.size() == 2 && iv.servers[0] == "198.51.100.7:" + r.P(), "%s", iv.servers.empty() ? "" : iv.servers[0].c_str() );
		CHECK( r.router.Soap() == 0, "router never contacted" ); core.Handle( R"({"cmd":"leave"})" );
	}
	printf( "server will not start: clean failure\n" );
	{
		Rig r; r.childDies = true; svc::ServiceCore core( r.Opts() );
		Json h = Parse( core.Handle( R"({"cmd":"host"})" ) ); CHECK( !Flag( h, "ok" ) && Has( h.str( "error" ), "stopped right after starting" ), "%s", h.str( "error" ).c_str() );
		CHECK( Parse( core.Handle( R"({"cmd":"status"})" ) ).str( "state" ) == "idle" && r.router.Maps().empty() && !fs::exists( r.state ), "nothing left behind" );
		r.childDies = false; CHECK( Flag( Parse( core.Handle( R"({"cmd":"host"})" ) ), "ok" ), "hosting works afterwards" ); core.Handle( R"({"cmd":"leave"})" );
	}
	printf( "built-in server not installed\n" );
	{
		Rig r; r.exe = ""; svc::ServiceCore core( r.Opts() ); Json h = Parse( core.Handle( R"({"cmd":"host"})" ) );
		CHECK( !Flag( h, "ok" ) && Has( h.str( "error" ), "not installed" ), "%s", h.str( "error" ).c_str() ); CHECK( Parse( core.Handle( R"({"cmd":"status"})" ) ).str( "state" ) == "idle" );
	}
	printf( "host with explicit servers: the built-in server is not involved\n" );
	{
		Rig r; svc::ServiceCore core( r.Opts() );
		Json h = Parse( core.Handle( "{\"cmd\":\"host\",\"servers\":[\"127.0.0.1:" + r.P() + "\"]}" ) ); CHECK( Flag( h, "ok" ), "%s", h.str( "error" ).c_str() ); CHECK( !Flag( h, "builtin" ) );
		Invite iv; std::string err; CHECK( DecodeInvite( h.str( "invite" ), 0, iv, err ) && Eq( iv.servers, { "127.0.0.1:" + r.P() } ), "%s", err.c_str() );
		CHECK( r.spawns == 0 && r.router.Soap() == 0 && !r.HasNetsh( "add", "name=GameLink Server" ), "no server, no UPnP, no server firewall rule" ); core.Handle( R"({"cmd":"leave"})" );
	}
	printf( "crash recovery: a leftover server firewall rule is removed at the next start\n" );
	{
		Rig r; { std::ofstream( r.state ) << R"({"dir":"","rule":"","swapped":false,"serverRule":"GameLink Server"})"; }
		{ svc::ServiceCore core( r.Opts() ); CHECK( r.Count( "delete" ) == 1, "rule deleted" ); CHECK( !fs::exists( r.state ), "state file cleared" ); }
		Rig r2; { std::ofstream( r2.state ) << R"({"dir":"","rule":"","swapped":false,"serverRule":"Evil rule"})"; } { svc::ServiceCore core( r2.Opts() ); CHECK( r2.Count( "delete" ) == 0, "only rules named GameLink ... are ever touched" ); }
	}
	printf( "shutdown while hosting cleans up\n" );
	{
		Rig r; { svc::ServiceCore core( r.Opts() ); CHECK( Flag( Parse( core.Handle( R"({"cmd":"host"})" ) ), "ok" ) ); core.Shutdown(); CHECK( r.killed && r.router.Maps().empty() && r.Count( "delete" ) >= 2 && !fs::exists( r.state ) ); }
	}
	printf( "hosting a game that already runs Goldberg (adopt), WIP12g\n" );
	{
		auto pe = []( const std::string &tail ) { std::string x( 0x40, '\0' ); x[0] = 'M'; x[1] = 'Z'; x[0x3c] = 0x40; x += std::string( "PE\0\0", 4 ) + std::string( "\x64\x86", 2 ) + std::string( 600, '\0' ); return x + tail; };
		auto put = []( const fs::path &f, const std::string &d ) { fs::create_directories( f.parent_path() ); std::ofstream( f, std::ios::binary ) << d; };
		auto get = []( const fs::path &f ) { std::ifstream i( f, std::ios::binary ); return std::string( std::istreambuf_iterator<char>( i ), {} ); };
		Rig r; fs::path game = r.dir / "UnityGame", plug = game / "Game_Data/Plugins/x86_64"; const std::string ini0 = "[user::general]\r\naccount_name=packaged\r\naccount_steamid=76561197960265735";
		put( game / "Game.exe", "exe" ); put( plug / "steam_api64.dll", pe( "gbe_fork GSE Saves" ) ); put( plug / "steam_appid.txt", "3029750" ); put( plug / "Steam_Settings/configs.user.ini", ini0 );
		std::string dll0 = get( plug / "steam_api64.dll" ); auto o = r.Opts(); CHECK( o.gbeDir.empty(), "no bundled Goldberg files in this test: adopt must not need them" );
		{ svc::ServiceCore core( o ); Json h = Parse( core.Handle( std::string( R"({"cmd":"host","name":"Alice","game":")" ) + game.string() + R"("})" ) ); CHECK( Flag( h, "ok" ), "host with an adoptable game: %s", h.str( "error" ).c_str() );
		  std::string ini = get( plug / "Steam_Settings/configs.user.ini" ), bc = get( plug / "Steam_Settings/custom_broadcasts.txt" );
		  CHECK( compat::IniGet( ini, "user::general", "account_name" ) == std::optional<std::string>( "Alice" ), "the player's name is in the game's settings: [%s]", ini.c_str() );
		  auto id = compat::IniGet( ini, "user::general", "account_steamid" ); CHECK( id && *id != "76561197960265735" && id->size() >= 17, "and a new Steam ID" );
		  CHECK( Has( bc, ".255\n" ) && Has( bc, ".1\n" ), "virtual broadcast + host written: [%s]", bc.c_str() ); CHECK( get( plug / "steam_api64.dll" ) == dll0, "the game's DLL untouched" );
		  CHECK( r.HasNetsh( "add", "GameLink " ), "the game's own firewall rule is added as usual" );
		  Json lv = Parse( core.Handle( R"({"cmd":"leave"})" ) ); CHECK( Flag( lv, "ok" ) ); CHECK( get( plug / "Steam_Settings/configs.user.ini" ) == ini0 && !fs::exists( plug / "Steam_Settings/custom_broadcasts.txt" ) && !fs::exists( game / ".gamelink" ), "leaving puts the game's own settings back exactly" ); }
	}
	{
		auto pe = []( const std::string &tail ) { std::string x( 0x40, '\0' ); x[0] = 'M'; x[1] = 'Z'; x[0x3c] = 0x40; x += std::string( "PE\0\0", 4 ) + std::string( "\x64\x86", 2 ) + std::string( 600, '\0' ); return x + tail; };
		Rig r; fs::path game = r.dir / "Other"; fs::create_directories( game ); { std::ofstream( game / "steam_api64.dll", std::ios::binary ) << pe( "SmartSteamEmu steam_emu.ini" ); std::ofstream( game / "g.exe" ) << "x"; }
		svc::ServiceCore core( r.Opts() ); Json h = Parse( core.Handle( std::string( R"({"cmd":"host","game":")" ) + game.string() + R"("})" ) ); CHECK( !Flag( h, "ok" ) && Has( h.str( "error" ), "different Steam emulator" ), "another emulator family is refused with a clear message: %s", h.str( "error" ).c_str() );
		CHECK( Parse( core.Handle( R"({"cmd":"status"})" ) ).str( "state" ) == "idle", "and no session is left running" );
	}
	printf( "\n%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

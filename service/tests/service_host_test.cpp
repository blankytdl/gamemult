// ServiceCore "host" without servers (the built-in server), end to end on Linux: real ServiceCore + Engine + Session + BuiltinHost,
// with a fake router, a fake gamelink-server (ping only), fake netsh and a stub Transport (no GameNetworkingSockets).
#include <gl/compat.h>
#include <gl/invite.h>
#include <gl/service_core.h>
#include <map>
#include <thread>
#include <gl/serverid.h>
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
	printf( "WIP13 management commands (compat_*, endpoint_*, net_*)\n" );
	{
		Rig r; fs::path game = r.dir / "Game", gbe = r.dir / "gbe"; auto Put = []( const fs::path &f, const std::string &d ) { fs::create_directories( f.parent_path() ); std::ofstream( f, std::ios::binary ) << d; };
		auto Pe = []( const std::string &tail ) { std::string x( 0x40, '\0' ); x[0] = 'M'; x[1] = 'Z'; x[0x3c] = 0x40; x += std::string( "PE\0\0", 4 ); x += std::string( "\x64\x86", 2 ); x += std::string( 600, '\0' ); return x + tail; };
		Put( game / "steam_api64.dll", Pe( "ORIG" ) ); Put( game / "steam_appid.txt", "480\n" ); Put( gbe / "x64/steam_api64.dll", Pe( "GBE" ) );
		auto o = r.Opts(); o.gbeDir = gbe.string(); o.compatDbFile = ( r.dir / "compat.json" ).string(); o.opLogFile = ( r.dir / "ops.jsonl" ).string(); o.endpointsFile = ( r.dir / "endpoints.json" ).string(); o.secretsFile = ( r.dir / "secrets.json" ).string(); o.repairJournalFile = ( r.dir / "repairs.json" ).string();
		o.secretProtector.wrap = []( const std::string &a, std::string &b ) { b = std::string( a.rbegin(), a.rend() ); return true; }; o.secretProtector.unwrap = []( const std::string &a, std::string &b ) { b = std::string( a.rbegin(), a.rend() ); return true; };
		o.endpointProbes.tcp = []( const std::string &host, int, int, int &rtt, std::string &err ) { if ( host == "up.org" ) { rtt = 7; return true; } err = "refused"; return false; };
		o.localAddresses = [] { return std::vector<std::string>{ "192.168.1.9" }; }; o.canBindUdp = []( const std::string & ) { return true; };
		svc::ServiceCore core( o ); auto Cmd = [&]( const std::string &json ) { return Parse( core.Handle( json ) ); };
		const std::string gp = game.string();
		// ---- compatibility
		Json rep = Cmd( "{\"cmd\":\"compat_report\",\"dir\":\"" + gp + "\",\"title\":\"Test Game\"}" ); CHECK( Flag( rep, "ok" ), "%s", rep.str( "error" ).c_str() ); CHECK( rep.get( "report" ) && rep.get( "report" )->str( "verdict" ) == "ready" && rep.get( "report" )->num( "appId" ) == 480, "preflight says ready, AppID 480" );
		CHECK( !Flag( Cmd( R"({"cmd":"compat_report","dir":"relative/path"})" ), "ok" ), "relative folder refused" ); CHECK( !Flag( Cmd( "{\"cmd\":\"compat_report\",\"dir\":\"" + ( r.dir / "nope" ).string() + "\"}" ), "ok" ), "missing folder refused" );
		Json db = Cmd( R"({"cmd":"compat_db"})" ); CHECK( Flag( db, "ok" ) && db.get( "games" ) && db.get( "games" )->a.size() == 1, "report stored in the local database" );
		Json lg = Cmd( R"({"cmd":"compat_log","n":10})" ); CHECK( Flag( lg, "ok" ) && lg.get( "entries" ) && !lg.get( "entries" )->a.empty() && lg.get( "entries" )->a.back().str( "op" ) == "compat-report", "the operation log has the report" );
		Json vf = Cmd( "{\"cmd\":\"compat_verify\",\"dir\":\"" + gp + "\"}" ); CHECK( Flag( vf, "ok" ) && !Flag( vf, "installed" ), "verify: not installed" ); CHECK( !Flag( Cmd( "{\"cmd\":\"compat_backup\",\"dir\":\"" + gp + "\"}" ), "ok" ), "backup refused when nothing is installed" );
		CHECK( !Flag( Cmd( "{\"cmd\":\"compat_restore_backup\",\"dir\":\"" + gp + "\",\"id\":\"../x\"}" ), "ok" ), "path-like backup id refused" );
		// ---- endpoints
		Json a1 = Cmd( R"({"cmd":"endpoint_add","name":"Home","kind":"server","address":"up.org:8080"})" ); CHECK( Flag( a1, "ok" ) && a1.str( "id" ) == "ep-1", "add: %s", a1.str( "error" ).c_str() );
		CHECK( !Flag( Cmd( R"({"cmd":"endpoint_add","name":"Again","kind":"server","address":"UP.org:8080"})" ), "ok" ), "duplicate address refused" ); CHECK( !Flag( Cmd( R"({"cmd":"endpoint_add","name":"Cred","kind":"update","address":"https://user:pw@x.org/"})" ), "ok" ), "credentials in an address refused" );
		CHECK( !Flag( Cmd( R"({"cmd":"endpoint_add","name":"K","kind":"bogus","address":"x.org:1"})" ), "ok" ), "unknown kind refused" ); Json a2 = Cmd( R"({"cmd":"endpoint_add","name":"Down","kind":"relay","address":"down.org:9"})" ); CHECK( Flag( a2, "ok" ), "second endpoint" );
		CHECK( Flag( Cmd( R"({"cmd":"endpoint_secret","id":"ep-1","secret":"S3CRET-TOKEN"})" ), "ok" ), "secret stored" ); std::string listTxt = core.Handle( R"({"cmd":"endpoint_list"})" ); CHECK( listTxt.find( "S3CRET" ) == std::string::npos && listTxt.find( "\"hasSecret\":true" ) != std::string::npos, "list shows that a secret exists, never its value" );
		auto Slurp = []( const fs::path &f ) { std::ifstream i( f, std::ios::binary ); return std::string( std::istreambuf_iterator<char>( i ), {} ); };
		CHECK( Slurp( r.dir / "endpoints.json" ).find( "S3CRET" ) == std::string::npos && Slurp( r.dir / "secrets.json" ).find( "S3CRET" ) == std::string::npos && Slurp( r.dir / "secrets.json" ).find( "GLP1:" ) != std::string::npos, "neither file holds the secret in the clear" );
		CHECK( Slurp( r.dir / "ops.jsonl" ).find( "S3CRET" ) == std::string::npos, "the operation log never holds a secret" ); CHECK( core.Handle( R"({"cmd":"endpoint_export"})" ).find( "S3CRET" ) == std::string::npos, "export has no secret" );
		Json ck = Cmd( R"({"cmd":"endpoint_check"})" ); CHECK( Flag( ck, "ok" ) && ck.get( "results" ) && ck.get( "results" )->a.size() == 2, "check both" ); if ( ck.get( "results" ) && ck.get( "results" )->a.size() == 2 ) { CHECK( ck.get( "results" )->a[0].str( "state" ) == "ok" && ck.get( "results" )->a[0].num( "rttMs" ) == 7, "up server is ok with its round trip" ); CHECK( ck.get( "results" )->a[1].str( "state" ) == "unreachable", "down server is unreachable" ); }
		CHECK( !Flag( Cmd( R"({"cmd":"endpoint_pin","id":"ep-1","pin":")" + std::string( 64, 'a' ) + "\"}" ), "ok" ), "pin without confirm refused" ); CHECK( !Flag( Cmd( R"({"cmd":"endpoint_pin","id":"ep-1","confirm":true,"pin":")" + std::string( 64, 'a' ) + "\"}" ), "ok" ), "pins do not apply to a plain server endpoint" );
		Json up = Cmd( R"({"cmd":"endpoint_update","id":"ep-2","note":"spare relay"})" ); CHECK( Flag( up, "ok" ), "update" ); CHECK( Flag( Cmd( R"({"cmd":"endpoint_remove","id":"ep-2"})" ), "ok" ) && !Flag( Cmd( R"({"cmd":"endpoint_remove","id":"ep-2"})" ), "ok" ), "remove once" );
		{ svc::ServiceCore again( o ); Json l2 = Parse( again.Handle( R"({"cmd":"endpoint_list"})" ) ); CHECK( l2.get( "list" ) && l2.get( "list" )->get( "endpoints" ) && l2.get( "list" )->get( "endpoints" )->a.size() == 1, "the list survives a restart" ); }
		// ---- network check
		Json nc = Cmd( R"({"cmd":"net_check"})" ); CHECK( Flag( nc, "ok" ) && nc.get( "findings" ) && !nc.get( "findings" )->a.empty() && nc.get( "repairs" ) && nc.get( "repairs" )->a.size() == 1, "findings and one repair in the catalogue" );
		bool adapterOk = false, srvOk = false, skippedSession = false; if ( nc.get( "findings" ) ) for ( auto &f : nc.get( "findings" )->a ) { if ( f.str( "id" ) == "adapter" && f.str( "status" ) == "ok" ) adapterOk = true; if ( f.str( "id" ) == "endpoint:ep-1" && f.str( "status" ) == "ok" ) srvOk = true; if ( f.str( "id" ) == "session" && f.str( "status" ) == "skipped" ) skippedSession = true; }
		CHECK( adapterOk && srvOk && skippedSession, "adapter ok, server ok, session checks skipped when idle" );
		CHECK( !Flag( Cmd( R"({"cmd":"net_repair","id":"firewall-chat"})" ), "ok" ), "a repair without consent does nothing" ); CHECK( !Flag( Cmd( R"({"cmd":"net_repair","id":"firewall-chat","consent":false})" ), "ok" ) && r.Count( "add" ) == 0, "explicit no: no firewall change" );
		CHECK( !Flag( Cmd( R"({"cmd":"net_undo","id":"firewall-chat"})" ), "ok" ), "nothing to undo: GameLink did not make a change" );
		Json rp = Cmd( R"({"cmd":"net_report","redact":true})" ); CHECK( Flag( rp, "ok" ) && rp.str( "text" ).find( "GameLink network check" ) == 0, "report text" );
		CHECK( !Flag( Cmd( R"({"cmd":"net_bogus"})" ), "ok" ) && !Flag( Cmd( R"({"cmd":"endpoint_bogus"})" ), "ok" ) && !Flag( Cmd( R"({"cmd":"compat_bogus","dir":")" + gp + "\"}" ), "ok" ), "unknown subcommands are refused" );
	}
	printf( "management commands are off when their files are not configured\n" );
	{ Rig r; svc::ServiceCore core( r.Opts() ); CHECK( !Flag( Parse( core.Handle( R"({"cmd":"endpoint_list"})" ) ), "ok" ), "no endpoint file: refused" ); CHECK( !Flag( Parse( core.Handle( R"({"cmd":"compat_log"})" ) ), "ok" ), "no log file: refused" ); CHECK( Flag( Parse( core.Handle( R"({"cmd":"net_check"})" ) ), "ok" ), "the read-only network check works without any file" ); CHECK( !Flag( Parse( core.Handle( R"({"cmd":"net_repair","id":"firewall-chat","consent":true})" ) ), "ok" ), "repairs refused without a journal file" ); }
	printf( "External VLAN: adapters, hosting on a named adapter, diagnostics, saved networks\n" );
	{
		Rig r; const std::string zt = "ZeroTier One [8056c2e21c000001]";
		std::vector<vlan::AdapterAddr> pc = { { "Ethernet", "Intel Ethernet", "192.168.1.10", 24, true, true }, { zt, "ZeroTier Virtual Port", "10.147.17.5", 24, true, true }, { "Hotshare", "Hotshare Network Adapter", "10.5.0.1", 24, false, false } };
		r.lan = { "192.168.1.10", "10.147.17.5" };   // what the PC really has: the built-in host only advertises addresses that are assigned
		std::string lastSrc; auto o = r.Opts(); o.vlanFile = ( r.dir / "vlan.json" ).string(); o.vlanAdapters = [&] { return pc; };
		o.vlanConnect = [&]( const std::string &, int, int, const std::string &src ) { lastSrc = src; vlan::ConnectResult c; c.outcome = vlan::ConnectOutcome::Connected; c.rttMs = 12; return c; };
		{
			svc::ServiceCore core( o ); auto Cmd = [&]( const std::string &json ) { return Parse( core.Handle( json ) ); };
			Json ad = Cmd( R"({"cmd":"vlan_adapters"})" ); CHECK( Flag( ad, "ok" ) && ad.str( "default" ) == zt && ad.get( "adapters" ) && ad.get( "adapters" )->a.size() == 2, "VPN adapters listed, the physical NIC is not (n=%zu)", ad.get( "adapters" ) ? ad.get( "adapters" )->a.size() : 0 );
			Json ps = Cmd( R"({"cmd":"vlan_parse","text":"10.147.17.9:5000"})" ); CHECK( Flag( ps, "ok" ) && ps.str( "ip" ) == "10.147.17.9" && ps.num( "port", 0 ) == 5000 ); CHECK( !Flag( Cmd( R"({"cmd":"vlan_parse","text":"my.host"})" ), "ok" ) && !Cmd( R"({"cmd":"vlan_parse","text":"127.0.0.1"})" ).str( "error" ).empty() );
			Json vt = Cmd( "{\"cmd\":\"vlan_test\",\"ip\":\"10.147.17.9\",\"adapter\":\"" + zt + "\"}" ); CHECK( Flag( vt, "ok" ) && vt.str( "verdict" ).find( "UDP" ) != std::string::npos && vt.get( "steps" ) && lastSrc == "10.147.17.5", "test runs from the VPN adapter's address (%s)", lastSrc.c_str() );
			vt = Cmd( R"({"cmd":"vlan_test","ip":"10.5.0.9","adapter":"Hotshare"})" ); CHECK( Flag( vt, "ok" ) && vt.str( "verdict" ).find( "disconnected" ) != std::string::npos, "a disconnected adapter is explained, not probed" );
			printf( "  hosting\n" );
			Json h = Cmd( R"({"cmd":"host","vlanAdapter":"Hotshare"})" ); CHECK( !Flag( h, "ok" ) && h.str( "error" ).find( "not connected" ) != std::string::npos && r.spawns == 0, "never host on a dead adapter: %s", h.str( "error" ).c_str() );
			h = Cmd( R"({"cmd":"host","vlanAdapter":"No Such VPN"})" ); CHECK( !Flag( h, "ok" ) && r.spawns == 0 );
			h = Cmd( "{\"cmd\":\"host\",\"vlanAdapter\":\"" + zt + "\"}" ); CHECK( Flag( h, "ok" ), "%s", h.str( "error" ).c_str() );
			Invite iv; std::string err; int64_t now = (int64_t)std::chrono::duration_cast<std::chrono::seconds>( std::chrono::system_clock::now().time_since_epoch() ).count();
			CHECK( DecodeInvite( h.str( "invite" ), now, iv, err ), "%s", err.c_str() ); CHECK( Eq( iv.servers, { "10.147.17.5:" + r.P(), "203.0.113.5:" + r.P(), "192.168.1.10:" + r.P() } ), "the VPN address leads the invite: %s", iv.servers.empty() ? "" : iv.servers[0].c_str() );
			CHECK( Flag( Cmd( R"({"cmd":"leave"})" ), "ok" ) );
			printf( "  saved networks\n" );
			Json sv = Cmd( "{\"cmd\":\"vlan_network_save\",\"id\":\"net-1\",\"name\":\"Friday LAN\",\"adapter\":\"" + zt + "\",\"provider\":\"ZeroTier\",\"invite\":\"GL1:abc\",\"servers\":[\"10.147.17.5\",\"10.147.17.6:47620\"]}" ); CHECK( Flag( sv, "ok" ), "%s", sv.str( "error" ).c_str() );
			CHECK( !Flag( Cmd( "{\"cmd\":\"vlan_network_save\",\"id\":\"net-2\",\"servers\":[\"not-an-ip\"]}" ), "ok" ), "a bad server address is refused" );
			Json rd = Cmd( R"({"cmd":"vlan_ready"})" ); CHECK( Flag( rd, "ok" ) && rd.get( "networks" ) && rd.get( "networks" )->a.size() == 1 && rd.get( "networks" )->a[0].str( "ip" ) == "10.147.17.5" && rd.get( "networks" )->a[0].str( "invite" ) == "GL1:abc", "its adapter is connected: can be rejoined" );
			pc[1].ip = "10.147.17.99"; rd = Cmd( R"({"cmd":"vlan_ready"})" ); CHECK( rd.get( "networks" ) && rd.get( "networks" )->a.size() == 1 && rd.get( "networks" )->a[0].str( "ip" ) == "10.147.17.99", "the VPN address changed: same network, found by adapter name" );
			pc[1].up = pc[1].ready = false; rd = Cmd( R"({"cmd":"vlan_ready"})" ); CHECK( rd.get( "networks" ) && rd.get( "networks" )->a.empty(), "VPN disconnected: nothing to rejoin yet" ); pc[1].up = pc[1].ready = true;
			CHECK( Flag( Cmd( R"({"cmd":"vlan_peer_note","key":"KEY-bob","ip":"10.147.17.9","name":"Bob"})" ), "ok" ) ); CHECK( Flag( Cmd( R"({"cmd":"vlan_peer_note","key":"KEY-bob","ip":"10.147.17.50"})" ), "ok" ) );
			Json st = Cmd( R"({"cmd":"vlan_networks"})" ); CHECK( Flag( st, "ok" ) && st.get( "store" ) && st.get( "store" )->get( "peers" ) && st.get( "store" )->get( "peers" )->a.size() == 1 && st.get( "store" )->get( "peers" )->a[0].str( "ip" ) == "10.147.17.50", "peer remembered by key: one entry with the new IP" );
		}
		{ svc::ServiceCore core2( o ); Json st = Parse( core2.Handle( R"({"cmd":"vlan_networks"})" ) ); CHECK( Flag( st, "ok" ) && st.get( "store" ) && st.get( "store" )->get( "networks" ) && st.get( "store" )->get( "networks" )->a.size() == 1, "saved networks survive a service restart" );
			CHECK( Flag( Parse( core2.Handle( R"({"cmd":"vlan_network_remove","id":"net-1"})" ) ), "ok" ) && !Flag( Parse( core2.Handle( R"({"cmd":"vlan_network_remove","id":"net-1"})" ) ), "ok" ) ); }
		{ Rig r2; auto o2 = r2.Opts(); o2.vlanAdapters = o.vlanAdapters; svc::ServiceCore core3( o2 ); CHECK( Flag( Parse( core3.Handle( R"({"cmd":"vlan_adapters"})" ) ), "ok" ) && !Flag( Parse( core3.Handle( R"({"cmd":"vlan_networks"})" ) ), "ok" ), "detection works without a store; the store is off when its file is not configured" ); }
	}
	{ printf( "join a server by address: probe, confirm the fingerprint, trust, refuse a changed key\n" );
		Rig r; std::string capA( 64, 'a' ), capB( 64, 'b' ), cur = capA; std::atomic<int> gets{ 0 }; std::string fpA = CaFingerprint( capA ), fpB = CaFingerprint( capB );
		auto opts = [&] { auto o = r.Opts(); o.vlanFile = ( r.dir / "vlan.json" ).string(); o.serverGet = [&]( const std::string &, int, const std::string &path, int, int &status, std::string &body, std::string & ) { gets++; status = path == "/v1/info" ? 200 : 404; body = "{\"region\":\"eu\",\"ca_pub\":\"" + cur + "\",\"proto\":1}"; return true; }; return o; };
		{ svc::ServiceCore core( opts() );
			Json p = Parse( core.Handle( R"({"cmd":"vlan_server_probe","text":"10.20.30.40"})" ) ); CHECK( Flag( p, "ok" ) && p.str( "state" ) == "new" && p.str( "fingerprint" ) == fpA && p.str( "endpoint" ) == "10.20.30.40:47620", "%s", p.str( "error" ).c_str() ); CHECK( Has( p.str( "note" ), "First contact" ) );
			CHECK( Strs( Parse( core.Handle( R"({"cmd":"vlan_servers"})" ) ), "x" ).empty() ); CHECK( Has( core.Handle( R"({"cmd":"vlan_servers"})" ), "\"servers\":[]" ), "probing pins nothing" );
			Json bad = Parse( core.Handle( R"({"cmd":"vlan_server_trust","text":"10.20.30.40","caPub":")" + capA + R"(","confirm":"AAAA-AAAA-AAAA-AAAA-AAAA-AAAA-AAAA-AAAA"})" ) ); CHECK( !Flag( bad, "ok" ), "a wrong confirmation is refused" ); CHECK( Has( core.Handle( R"({"cmd":"vlan_servers"})" ), "\"servers\":[]" ) );
			cur = capB; Json moved = Parse( core.Handle( R"({"cmd":"vlan_server_trust","text":"10.20.30.40","caPub":")" + capA + R"(","confirm":")" + fpA + R"("})" ) ); CHECK( !Flag( moved, "ok" ) && Has( moved.str( "error" ), "no longer presents" ), "the server changed key between probe and trust: nothing pinned" ); cur = capA;
			Json t = Parse( core.Handle( R"({"cmd":"vlan_server_trust","text":"10.20.30.40","caPub":")" + capA + R"(","confirm":")" + fpA + R"(","label":"club","verified":true})" ) ); CHECK( Flag( t, "ok" ) && t.str( "fingerprint" ) == fpA, "%s", t.str( "error" ).c_str() );
			CHECK( Parse( core.Handle( R"({"cmd":"vlan_server_probe","text":"10.20.30.40:47620"})" ) ).str( "state" ) == "trusted" );
			cur = capB; Json mm = Parse( core.Handle( R"({"cmd":"vlan_server_probe","text":"10.20.30.40"})" ) ); CHECK( mm.str( "state" ) == "mismatch" && mm.str( "pinnedFingerprint" ) == fpA && Has( mm.str( "note" ), "DIFFERENT" ), "an impostor at a pinned address is flagged" );
			CHECK( !Flag( Parse( core.Handle( R"({"cmd":"vlan_server_trust","text":"10.20.30.40","caPub":")" + capB + R"(","confirm":")" + fpB + R"("})" ) ), "ok" ), "trust never overwrites a pin" ); }
		{ svc::ServiceCore core( opts() ); cur = capB; CHECK( Parse( core.Handle( R"({"cmd":"vlan_server_probe","text":"10.20.30.40"})" ) ).str( "state" ) == "mismatch", "the pin survives a service restart" );
			CHECK( !Flag( Parse( core.Handle( R"({"cmd":"vlan_server_replace","text":"10.20.30.40","caPub":")" + capB + R"(","confirm":")" + fpA + R"("})" ) ), "ok" ), "replacing needs the new fingerprint" );
			CHECK( Flag( Parse( core.Handle( R"({"cmd":"vlan_server_replace","text":"10.20.30.40","caPub":")" + capB + R"(","confirm":")" + fpB + R"("})" ) ), "ok" ) && Parse( core.Handle( R"({"cmd":"vlan_server_probe","text":"10.20.30.40"})" ) ).str( "state" ) == "trusted" );
			CHECK( Flag( Parse( core.Handle( R"({"cmd":"vlan_server_forget","text":"10.20.30.40"})" ) ), "ok" ) && Parse( core.Handle( R"({"cmd":"vlan_server_probe","text":"10.20.30.40"})" ) ).str( "state" ) == "new" );
			CHECK( !Flag( Parse( core.Handle( R"({"cmd":"vlan_server_probe","text":"http://10.20.30.40/x"})" ) ), "ok" ), "a link is not an address" ); } }
	{ printf( "choosing the Goldberg build for a game (WIP19): bundled, custom x64/x86, existing; refusals; restoring; recovery; failed host/join; races\n" );
		auto pe = []( bool x64, const std::string &tail ) { std::string x( 0x40, '\0' ); x[0] = 'M'; x[1] = 'Z'; x[0x3c] = 0x40; x += std::string( "PE\0\0", 4 ) + ( x64 ? std::string( "\x64\x86", 2 ) : std::string( "\x4c\x01", 2 ) ) + std::string( 600, '\0' ); return x + tail; };
		auto put = []( const fs::path &f, const std::string &d ) { fs::create_directories( f.parent_path() ); std::ofstream( f, std::ios::binary ) << d; };
		auto get = []( const fs::path &f ) { std::ifstream i( f, std::ios::binary ); return std::string( std::istreambuf_iterator<char>( i ), {} ); };
		auto tree = [&]( const fs::path &d ) { std::map<std::string, std::string> m; std::error_code ec; for ( fs::recursive_directory_iterator it( d, ec ), end; !ec && it != end; it.increment( ec ) ) if ( it->is_regular_file( ec ) ) m[fs::relative( it->path(), d ).generic_string()] = get( it->path() ); return m; };   // every file and its bytes
		auto hostReq = [&]( const fs::path &game, const std::string &gbe ) { return std::string( R"({"cmd":"host","name":"Alice","game":")" ) + game.generic_string() + "\"" + ( gbe.empty() ? "" : ",\"gbe\":" + gbe ) + "}"; };
		auto custom = []( const fs::path &d ) { return std::string( R"({"mode":"custom","dir":")" ) + d.generic_string() + "\"}"; };
		const std::string GB64 = pe( true, "gbe_fork custom-2024 64" ), GB32 = pe( false, "gbe_fork custom-2024 32" ), BUN64 = pe( true, "gbe_fork bundled 64" ), BUN32 = pe( false, "gbe_fork bundled 32" );
		auto mkGame = [&]( Rig &r, const std::string &name, bool x64 ) { fs::path g = r.dir / name; put( g / "Game.exe", "exe" ); put( g / ( x64 ? "steam_api64.dll" : "steam_api.dll" ), pe( x64, "VALVE ORIGINAL" ) ); put( g / "steam_appid.txt", "480" ); return g; };
		auto mkBundled = [&]( Rig &r ) { fs::path b = r.dir / "bundled"; put( b / "x64/steam_api64.dll", BUN64 ); put( b / "x86/steam_api.dll", BUN32 ); return b; };
		auto mkCustom = [&]( Rig &r, const char *name, bool w64, bool w32 ) { fs::path c = r.dir / name; if ( w64 ) put( c / "x64/steam_api64.dll", GB64 ); if ( w32 ) put( c / "x86/steam_api.dll", GB32 ); return c; };
		auto idle = []( svc::ServiceCore &c ) { return Parse( c.Handle( R"({"cmd":"status"})" ) ).str( "state" ) == "idle"; };
		{ printf( "  bundled (the default: no choice sent) and an explicit bundled choice\n" ); Rig r; auto o = r.Opts(); o.gbeDir = mkBundled( r ).string(); fs::path g = mkGame( r, "G1", true ); auto before = tree( g );
			for ( int pass = 0; pass < 2; pass++ ) { svc::ServiceCore core( o ); Json h = Parse( core.Handle( hostReq( g, pass ? R"({"mode":"bundled"})" : "" ) ) ); CHECK( Flag( h, "ok" ), "%s", h.str( "error" ).c_str() ); CHECK( get( g / "steam_api64.dll" ) == BUN64, "the bundled build is installed" ); CHECK( !get( g / "steam_api64.dll.gamelink-orig" ).empty() || fs::exists( g / ".gamelink" ), "and the original is kept" ); CHECK( Flag( Parse( core.Handle( R"({"cmd":"leave"})" ) ), "ok" ) ); CHECK( tree( g ) == before, "leaving restores every original file exactly (pass %d)", pass ); } }
		{ printf( "  custom x64, custom x86, both architectures\n" ); Rig r; auto o = r.Opts(); o.gbeDir = mkBundled( r ).string(); fs::path both = mkCustom( r, "mine", true, true );
			{ fs::path g = mkGame( r, "G64", true ); auto before = tree( g ); svc::ServiceCore core( o ); Json h = Parse( core.Handle( hostReq( g, custom( both ) ) ) ); CHECK( Flag( h, "ok" ), "%s", h.str( "error" ).c_str() ); CHECK( get( g / "steam_api64.dll" ) == GB64 && !fs::exists( g / "steam_api.dll" ), "a 64-bit game gets the custom 64-bit DLL, nothing 32-bit appears" ); CHECK( Flag( Parse( core.Handle( R"({"cmd":"leave"})" ) ), "ok" ) && tree( g ) == before, "restored exactly" ); }
			{ fs::path g = mkGame( r, "G32", false ); auto before = tree( g ); svc::ServiceCore core( o ); Json h = Parse( core.Handle( hostReq( g, custom( both ) ) ) ); CHECK( Flag( h, "ok" ), "%s", h.str( "error" ).c_str() ); CHECK( get( g / "steam_api.dll" ) == GB32 && !fs::exists( g / "steam_api64.dll" ), "a 32-bit game gets the custom 32-bit DLL" ); CHECK( Flag( Parse( core.Handle( R"({"cmd":"leave"})" ) ), "ok" ) && tree( g ) == before ); }
			{ fs::path only64 = mkCustom( r, "only64", true, false ), flat = r.dir / "flat"; put( flat / "steam_api64.dll", GB64 ); put( flat / "steam_api.dll", GB32 ); fs::path g = mkGame( r, "GF", true ); auto before = tree( g ); svc::ServiceCore core( o );
			  { Json o64 = Parse( core.Handle( hostReq( g, custom( only64 ) ) ) ); CHECK( Flag( o64, "ok" ) && get( g / "steam_api64.dll" ) == GB64, "a build that only has x64 is fine for an x64 game: %s", o64.str( "error" ).c_str() ); } core.Handle( R"({"cmd":"leave"})" ); CHECK( tree( g ) == before );
			  CHECK( Flag( Parse( core.Handle( hostReq( g, custom( flat ) ) ) ), "ok" ) && get( g / "steam_api64.dll" ) == GB64, "a flat folder (DLLs side by side) works too" ); core.Handle( R"({"cmd":"leave"})" ); CHECK( tree( g ) == before );
			  for ( int i = 0; i < 3; i++ ) { CHECK( Flag( Parse( core.Handle( hostReq( g, custom( both ) ) ) ), "ok" ), "repeat %d", i ); core.Handle( R"({"cmd":"leave"})" ); CHECK( tree( g ) == before, "repeated install / leave leaves no trace (%d)", i ); } } }
		{ printf( "  refusals: the game is never touched and nothing keeps running\n" ); Rig r; auto o = r.Opts(); o.gbeDir = mkBundled( r ).string(); fs::path g = mkGame( r, "GR", true ); auto before = tree( g ); svc::ServiceCore core( o );
			auto refuse = [&]( const std::string &gbe, const char *needle, const char *what ) { Json h = Parse( core.Handle( hostReq( g, gbe ) ) ); CHECK( !Flag( h, "ok" ) && Has( h.str( "error" ), needle ), "%s: %s", what, h.str( "error" ).c_str() ); CHECK( tree( g ) == before && idle( core ), "%s: game untouched, idle", what ); };
			fs::path only86 = mkCustom( r, "only86", false, true ); refuse( custom( only86 ), "no 64-bit DLL", "x86-only build for an x64 game" );
			fs::path wrong = r.dir / "wrong"; put( wrong / "steam_api64.dll", pe( false, "gbe_fork 32-bit file with a 64-bit name" ) ); refuse( custom( wrong ), "never puts a DLL of the wrong architecture", "a 32-bit DLL named steam_api64.dll" );
			fs::path wrong2 = r.dir / "wrong2"; put( wrong2 / "steam_api.dll", pe( true, "gbe_fork 64-bit file with a 32-bit name" ) ); refuse( custom( wrong2 ), "wrong architecture", "a 64-bit DLL named steam_api.dll" );
			fs::path junk = r.dir / "junk"; put( junk / "steam_api64.dll", "this is not a DLL at all" ); refuse( custom( junk ), "not a valid Windows DLL", "not a PE" );
			fs::path valve = r.dir / "valve"; put( valve / "steam_api64.dll", pe( true, "Valve original steam_api" ) ); refuse( custom( valve ), "does not look like a Goldberg", "Valve's original DLL" );
			fs::path other = r.dir / "otheremu"; put( other / "steam_api64.dll", pe( true, "SmartSteamEmu steam_emu.ini" ) ); refuse( custom( other ), "another Steam emulator family", "another emulator family" );
			fs::path amb = r.dir / "amb"; put( amb / "a/steam_api64.dll", GB64 ); put( amb / "b/steam_api64.dll", GB64 ); refuse( custom( amb ), "More than one", "two candidates" );
			fs::path empty = r.dir / "empty"; fs::create_directories( empty ); refuse( custom( empty ), "No steam_api64.dll or steam_api.dll", "no DLLs" ); refuse( custom( r.dir / "nope" ), "does not exist", "missing folder" ); refuse( R"({"mode":"custom","dir":"relative/path"})", "full path", "relative path" ); refuse( R"({"mode":"custom"})", "full path", "no folder at all" );
			refuse( R"({"mode":"evil"})", "unknown Goldberg choice", "unknown mode" ); refuse( "5", "malformed", "wrong type" ); refuse( R"({"mode":"existing"})", "no Goldberg of its own", "'existing' on a game without Goldberg" );
			Json c = Parse( core.Handle( R"({"cmd":"host","name":"A","game":"relative"})" ) ); CHECK( !Flag( c, "ok" ) ); CHECK( !Has( core.Handle( R"({"cmd":"status"})" ), "gbe-stage" ), "no staging folder is reported as left over" ); std::error_code ec; bool leftover = false; for ( auto &e : fs::directory_iterator( r.dir, ec ) ) if ( e.path().filename().string().rfind( "gbe-stage", 0 ) == 0 ) leftover = true; CHECK( !leftover, "the staging copy of a build is always removed" ); }
		{ printf( "  an existing Goldberg, and another emulator, are never replaced\n" ); Rig r; auto o = r.Opts(); o.gbeDir = mkBundled( r ).string(); fs::path mine = mkCustom( r, "mine", true, true );
			fs::path gg = r.dir / "HasGbe"; put( gg / "Game.exe", "exe" ); put( gg / "steam_api64.dll", pe( true, "gbe_fork GSE Saves theirs" ) ); put( gg / "steam_appid.txt", "480" ); put( gg / "steam_settings/configs.user.ini", "[user::general]\r\naccount_name=old\r\n" ); auto before = tree( gg ); svc::ServiceCore core( o );
			Json h = Parse( core.Handle( hostReq( gg, R"({"mode":"existing"})" ) ) ); CHECK( Flag( h, "ok" ), "'existing' adopts: %s", h.str( "error" ).c_str() ); CHECK( get( gg / "steam_api64.dll" ) == pe( true, "gbe_fork GSE Saves theirs" ), "its DLL is not replaced" ); core.Handle( R"({"cmd":"leave"})" ); CHECK( tree( gg ) == before, "and its settings come back exactly" );
			Json c = Parse( core.Handle( hostReq( gg, custom( mine ) ) ) ); CHECK( !Flag( c, "ok" ) && Has( c.str( "error" ), "already has a Goldberg" ), "a custom build is not forced over a game that has its own Goldberg: %s", c.str( "error" ).c_str() ); CHECK( tree( gg ) == before && idle( core ) );
			Json b = Parse( core.Handle( hostReq( gg, "" ) ) ); CHECK( Flag( b, "ok" ), "bundled (the default) still adopts as before: %s", b.str( "error" ).c_str() ); core.Handle( R"({"cmd":"leave"})" ); CHECK( tree( gg ) == before );
			fs::path ge = r.dir / "OtherEmu"; put( ge / "Game.exe", "exe" ); put( ge / "steam_api64.dll", pe( true, "SmartSteamEmu steam_emu.ini" ) ); auto beforeE = tree( ge );
			for ( std::string gbe : { std::string(), custom( mine ), std::string( R"({"mode":"existing"})" ) } ) { Json e = Parse( core.Handle( hostReq( ge, gbe ) ) ); CHECK( !Flag( e, "ok" ) && Has( e.str( "error" ), "different Steam emulator" ), "an unrelated emulator is refused whatever was chosen: %s", e.str( "error" ).c_str() ); CHECK( tree( ge ) == beforeE && idle( core ), "and its files are untouched" ); } }
		{ printf( "  a failed host or join leaves the game exactly as it was\n" ); Rig r; auto o = r.Opts(); o.gbeDir = mkBundled( r ).string(); fs::path mine = mkCustom( r, "mine", true, true ); fs::path g = mkGame( r, "GFail", true ); auto before = tree( g );
			{ auto o2 = o; o2.builtinHost.serverExe = ""; svc::ServiceCore core( o2 ); Json h = Parse( core.Handle( hostReq( g, custom( mine ) ) ) ); CHECK( !Flag( h, "ok" ), "the built-in server cannot start: %s", h.str( "error" ).c_str() ); CHECK( tree( g ) == before, "the swapped DLL was put back" ); CHECK( idle( core ) ); }
			{ svc::ServiceCore core( o ); Json j = Parse( core.Handle( std::string( R"({"cmd":"join","invite":"not-an-invite","game":")" ) + g.generic_string() + R"(","gbe":)" + custom( mine ) + "}" ) ); CHECK( !Flag( j, "ok" ), "a bad invite fails" ); CHECK( tree( g ) == before && idle( core ), "and the game is untouched after a failed join" ); }
			CHECK( !fs::exists( g / ".gamelink" ), "no journal is left behind" ); }
		{ printf( "  crash and power-loss recovery with a custom build\n" ); Rig r; auto o = r.Opts(); o.gbeDir = mkBundled( r ).string(); fs::path mine = mkCustom( r, "mine", true, true ); fs::path g = mkGame( r, "GCrash", true ); auto before = tree( g ); std::map<std::string, std::string> swapped; std::string stateTxt;
			{ svc::ServiceCore core( o ); CHECK( Flag( Parse( core.Handle( hostReq( g, custom( mine ) ) ) ), "ok" ) ); swapped = tree( g ); stateTxt = r.StateText(); CHECK( swapped != before && get( g / "steam_api64.dll" ) == GB64 && !stateTxt.empty(), "swapped and recorded" ); core.Handle( R"({"cmd":"leave"})" ); }
			std::error_code ec; fs::remove_all( g, ec ); for ( auto &kv : swapped ) put( g / kv.first, kv.second ); { std::ofstream( r.state, std::ios::binary | std::ios::trunc ) << stateTxt; }   // the PC died: the swapped files and the state record are all that is left
			CHECK( tree( g ) == swapped ); { svc::ServiceCore core( o ); CHECK( tree( g ) == before, "starting the service again puts every original file back" ); CHECK( idle( core ) ); }
			CHECK( !fs::exists( r.state ) || r.StateText().find( g.generic_string() ) == std::string::npos, "and the record is cleared" ); }
		{ printf( "  compatibility commands cannot race with a session\n" ); Rig r; auto o = r.Opts(); o.gbeDir = mkBundled( r ).string(); o.compatDbFile = ( r.dir / "compat.json" ).string(); o.opLogFile = ( r.dir / "ops.jsonl" ).string(); fs::path mine = mkCustom( r, "mine", true, true ); fs::path g = mkGame( r, "GRace", true ); auto before = tree( g ); svc::ServiceCore core( o );
			CHECK( Flag( Parse( core.Handle( hostReq( g, custom( mine ) ) ) ), "ok" ) ); std::string q = std::string( R"({"cmd":"compat_backup","dir":")" ) + g.generic_string() + "\"}", rq = std::string( R"({"cmd":"compat_restore_backup","id":"x","dir":")" ) + g.generic_string() + "\"}";
			Json b = Parse( core.Handle( q ) ); CHECK( !Flag( b, "ok" ) && Has( b.str( "error" ), "A session is using this game" ), "no snapshot while a session has the game swapped: %s", b.str( "error" ).c_str() ); Json rs = Parse( core.Handle( rq ) ); CHECK( !Flag( rs, "ok" ) && Has( rs.str( "error" ), "A session is using this game" ), "no restore of an old snapshot over the session's files" ); CHECK( get( g / "steam_api64.dll" ) == GB64, "the session's DLL is still in place" );
			core.Handle( R"({"cmd":"leave"})" ); CHECK( tree( g ) == before ); Json b2 = Parse( core.Handle( q ) ); CHECK( Flag( b2, "ok" ) || !Has( b2.str( "error" ), "A session is using" ), "after leaving the same command is allowed again: ok=%d [%s]", (int)Flag( b2, "ok" ), b2.str( "error" ).c_str() );
			std::atomic<bool> stop{ false }; std::atomic<int> okCalls{ 0 }; std::thread hammer( [&] { while ( !stop ) { Json x = Parse( core.Handle( q ) ); (void)x; Json y = Parse( core.Handle( std::string( R"({"cmd":"compat_verify","dir":")" ) + g.generic_string() + "\"}" ) ); if ( Flag( y, "ok" ) ) okCalls++; } } );   // backup is refused unless something is installed (and during a session); verify is read-only and always answers
			for ( int i = 0; i < 12; i++ ) { Json h = Parse( core.Handle( hostReq( g, custom( mine ) ) ) ); CHECK( Flag( h, "ok" ), "host %d while management commands run: %s", i, h.str( "error" ).c_str() ); CHECK( get( g / "steam_api64.dll" ) == GB64, "never half-swapped (%d)", i ); core.Handle( R"({"cmd":"leave"})" ); if ( tree( g ).count( "steam_api64.dll" ) != 1 || get( g / "steam_api64.dll" ) != pe( true, "VALVE ORIGINAL" ) ) { CHECK( false, "the original is back after leave %d", i ); break; } }
			stop = true; hammer.join(); CHECK( okCalls > 0, "the management commands really ran in between" ); for ( auto &kv : tree( g ) ) if ( kv.first.rfind( ".gamelink/backups", 0 ) != 0 && kv.first.rfind( ".gamelink", 0 ) != 0 ) CHECK( before.count( kv.first ) && before[kv.first] == kv.second, "%s is as it was", kv.first.c_str() ); }
		{ printf( "  the check command for the user's own folder\n" ); Rig r; auto o = r.Opts(); o.opLogFile = ( r.dir / "ops.jsonl" ).string(); fs::path mine = mkCustom( r, "mine", true, true ); svc::ServiceCore core( o );
			Json c = Parse( core.Handle( std::string( R"({"cmd":"compat_gbe_check","dir":")" ) + mine.generic_string() + "\"}" ) ); auto *ck = c.get( "check" ); CHECK( Flag( c, "ok" ) && ck && Flag( *ck, "ok" ) && ck->str( "summary" ).find( "x64 + x86" ) != std::string::npos && ck->str( "summary" ).find( "custom-2024" ) != std::string::npos, "%s", core.Handle( std::string( R"({"cmd":"compat_gbe_check","dir":")" ) + mine.generic_string() + "\"}" ).c_str() );
			CHECK( ck && ck->str( "cpu" ) == "unknown", "CPU compatibility is never claimed without evidence" ); auto *x = ck ? ck->get( "x64" ) : nullptr; CHECK( x && Flag( *x, "present" ) && x->str( "sha256" ).size() == 16, "a short fingerprint of the file is shown" );
			Json bad = Parse( core.Handle( std::string( R"({"cmd":"compat_gbe_check","dir":")" ) + ( r.dir / "none" ).generic_string() + "\"}" ) ); auto *bk = bad.get( "check" ); CHECK( Flag( bad, "ok" ) && bk && !Flag( *bk, "ok" ) && !bk->str( "error" ).empty(), "a bad folder is described, not just refused" ); }
	}
	printf( "\n%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

// Test double for the GameLink service: serves the control pipe with canned answers so the native window can be exercised
// (under Wine in CI/dev) without GameNetworkingSockets. Test hooks:  {"cmd":"_state","json":"<status json fields>"}  replaces the
// status answer; {"cmd":"_calls"} returns every request received since start (one per line, escaped).
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <gl/json.h>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
using namespace gl;
static std::mutex g_mu; static std::vector<std::string> g_calls;
static std::string g_status = "{\"ok\":true,\"state\":\"idle\",\"vip\":\"\",\"adapter\":\"none\",\"adapterError\":\"\",\"joinState\":\"\",\"peers\":0,\"drops\":{},\"relayMode\":\"udp\",\"peerList\":[],\"pending\":[],\"game\":null}";
static std::string g_vready = "[]", g_hostMode = "ok";   // g_hostMode: ok | fail (error at once) | slowfail (state "starting" for 4 s, then an error)
static std::string g_friends = "{\"friends\":[],\"incoming\":[],\"outgoing\":[]}", g_lan = "[]";
static const std::string K( char c ) { return std::string( 64, c ); }
static std::string Handle( const std::string &line ) {
	Json r; if ( !ParseJson( line, r ) ) return "{\"ok\":false,\"error\":\"bad json\"}"; std::string c = r.str( "cmd" );
	if ( c == "_state" ) { std::lock_guard<std::mutex> g( g_mu ); g_status = r.str( "json" ); return "{\"ok\":true}"; }
	if ( c == "_friends" ) { std::lock_guard<std::mutex> g( g_mu ); g_friends = r.str( "json" ); return "{\"ok\":true}"; }
	if ( c == "_lan" ) { std::lock_guard<std::mutex> g( g_mu ); g_lan = r.str( "json" ); return "{\"ok\":true}"; }
	if ( c == "compat_gbe_check" ) { std::string d = r.str( "dir" ); if ( d.find( "bad" ) != std::string::npos ) return "{\"ok\":true,\"check\":{\"ok\":false,\"error\":\"steam_api64.dll is a 32-bit DLL but its name says 64-bit.\",\"summary\":\"\",\"cpu\":\"unknown\"}}"; return "{\"ok\":true,\"check\":{\"ok\":true,\"summary\":\"x64 + x86, gbe_fork test-build\",\"cpu\":\"unknown\"}}"; }
	if ( c == "_hostmode" ) { std::lock_guard<std::mutex> g( g_mu ); g_hostMode = r.str( "mode" ); return "{\"ok\":true}"; }
	if ( c == "_reset" ) { std::lock_guard<std::mutex> g( g_mu ); g_hostMode = "ok"; g_calls.clear(); g_vready = "[]"; g_status = "{\"ok\":true,\"state\":\"idle\",\"vip\":\"\",\"adapter\":\"none\",\"adapterError\":\"\",\"joinState\":\"\",\"peers\":0,\"drops\":{},\"relayMode\":\"udp\",\"peerList\":[],\"pending\":[],\"game\":null}"; g_friends = "{\"friends\":[],\"incoming\":[],\"outgoing\":[]}"; g_lan = "[]"; return "{\"ok\":true}"; }
	if ( c == "_vready" ) { std::lock_guard<std::mutex> g( g_mu ); g_vready = r.str( "json" ); return "{\"ok\":true}"; }
	if ( c == "_calls" ) { std::lock_guard<std::mutex> g( g_mu ); std::string o = "{\"ok\":true,\"calls\":["; for ( size_t i = 0; i < g_calls.size(); i++ ) o += ( i ? "," : "" ) + std::string( "\"" ) + JsonEscape( g_calls[i] ) + "\""; return o + "]}"; }
	{ std::lock_guard<std::mutex> g( g_mu ); g_calls.push_back( line ); }
	if ( c == "status" ) { std::lock_guard<std::mutex> g( g_mu ); return g_status; }
	if ( c == "identity" ) return "{\"ok\":true,\"key\":\"" + K( 'a' ) + "\"}";
	if ( c == "events" ) return "{\"ok\":true,\"next\":0,\"events\":[]}";
	if ( c == "profiles" ) return "{\"ok\":true,\"profiles\":[{\"id\":\"generals-zh\",\"title\":\"C&C Generals Zero Hour\",\"tip\":\"Use LAN mode and the host IP.\"}]}";
	if ( c == "games" ) return "{\"ok\":true,\"games\":[{\"id\":\"steam:480\",\"title\":\"Spacewar\",\"dir\":\"C:\\\\Games\\\\Spacewar\",\"exe\":\"C:\\\\Games\\\\Spacewar\\\\sw.exe\",\"category\":\"steamworks\",\"profile\":\"\",\"appId\":480,\"emulated\":false,\"blockers\":[]},"
		"{\"id\":\"dir:aa\",\"title\":\"Generals Zero Hour\",\"dir\":\"C:\\\\Games\\\\Generals\",\"exe\":\"C:\\\\Games\\\\Generals\\\\generals.exe\",\"category\":\"lan\",\"profile\":\"generals-zh\",\"appId\":0,\"emulated\":false,\"blockers\":[]},"
		"{\"id\":\"steam:9\",\"title\":\"Shooter\",\"dir\":\"C:\\\\Games\\\\Shooter\",\"exe\":\"\",\"category\":\"blocked\",\"profile\":\"\",\"appId\":9,\"emulated\":false,\"blockers\":[\"EasyAntiCheat\"]}]}";
	if ( c == "host" ) { std::string mode; { std::lock_guard<std::mutex> g( g_mu ); mode = g_hostMode; }
		if ( mode == "fail" ) return "{\"ok\":false,\"error\":\"Could not start the built-in server: the port is already in use.\"}";
		if ( mode == "slowfail" ) { std::string idle; { std::lock_guard<std::mutex> g( g_mu ); idle = g_status; std::string st = idle; size_t p = st.find( "\"idle\"" ); if ( p != std::string::npos ) st.replace( p, 6, "\"starting\"" ); g_status = st; } Sleep( 4000 ); { std::lock_guard<std::mutex> g( g_mu ); g_status = idle; } return "{\"ok\":false,\"error\":\"Your router did not answer, and no friends server is set.\"}"; } }
	if ( c == "host" ) {   // without "servers" the real service hosts on this PC (built-in server) and may add warnings
		std::lock_guard<std::mutex> g( g_mu ); bool own = r.get( "servers" ) == nullptr; const char *warn = "\"Your internet provider shares one public address between customers (CGNAT), so only friends on your local network or VPN can join.\"";
		g_status = "{\"ok\":true,\"state\":\"hosting\",\"vip\":\"10.77.0.1\",\"adapter\":\"up\",\"adapterError\":\"\",\"joinState\":\"\",\"peers\":0,\"drops\":{},\"relayMode\":\"udp\",\"peerList\":[],\"pending\":[],\"game\":null" + ( own ? std::string( ",\"builtin\":true,\"warnings\":[" ) + warn + "]" : std::string() ) + "}";
		return own ? std::string( "{\"ok\":true,\"invite\":\"GL1-ABCDEF-GHIJKL\",\"builtin\":true,\"warnings\":[" ) + warn + "]}" : "{\"ok\":true,\"invite\":\"GL1-ABCDEF-GHIJKL\"}"; }
	if ( c == "join" ) { std::lock_guard<std::mutex> g( g_mu ); g_status = "{\"ok\":true,\"state\":\"joined\",\"vip\":\"\",\"adapter\":\"none\",\"adapterError\":\"\",\"joinState\":\"waiting\",\"peers\":0,\"drops\":{},\"relayMode\":\"udp\",\"peerList\":[],\"pending\":[],\"game\":null}"; return "{\"ok\":true}"; }
	if ( c == "leave" ) { std::lock_guard<std::mutex> g( g_mu ); g_status = "{\"ok\":true,\"state\":\"idle\",\"vip\":\"\",\"adapter\":\"none\",\"adapterError\":\"\",\"joinState\":\"\",\"peers\":0,\"drops\":{},\"relayMode\":\"udp\",\"peerList\":[],\"pending\":[],\"game\":null}"; return "{\"ok\":true}"; }
	if ( c == "friends" ) { std::lock_guard<std::mutex> g( g_mu ); return "{\"ok\":true,\"data\":" + g_friends + "}"; }
	if ( c == "lan_list" ) { std::lock_guard<std::mutex> g( g_mu ); return "{\"ok\":true,\"sessions\":" + g_lan + "}"; }
	// External VLAN
	if ( c == "vlan_adapters" ) return "{\"ok\":true,\"default\":\"ZeroTier One [fake]\",\"adapters\":[{\"name\":\"ZeroTier One [fake]\",\"description\":\"ZeroTier Virtual Port\",\"ip\":\"10.147.17.5\",\"prefix\":24,\"provider\":\"ZeroTier\",\"status\":\"connected\",\"class\":\"known\",\"recommended\":true,\"note\":\"\"},{\"name\":\"Hotshare\",\"description\":\"Hotshare Adapter\",\"ip\":\"10.5.0.1\",\"prefix\":24,\"provider\":\"Hotshare\",\"status\":\"disconnected\",\"class\":\"known\",\"recommended\":false,\"note\":\"\"}]}";
	if ( c == "vlan_networks" ) return "{\"ok\":true,\"store\":{\"v\":1,\"networks\":[{\"id\":\"net-1\",\"name\":\"Friday LAN\",\"adapter\":\"ZeroTier One [fake]\",\"provider\":\"ZeroTier\",\"invite\":\"GL1-SAVED\",\"servers\":[\"10.147.17.5:47620\"],\"lastUsed\":1,\"auto\":true}],\"peers\":[{\"key\":\"" + K( 'b' ) + "\",\"ip\":\"10.147.17.50\",\"port\":47620,\"name\":\"Bob\",\"seen\":1}]}}";
	if ( c == "vlan_test" ) return "{\"ok\":true,\"steps\":[{\"id\":\"adapter\",\"title\":\"Adapter\",\"level\":\"ok\",\"detail\":\"connected\"},{\"id\":\"tcp\",\"title\":\"Connection to the server\",\"level\":\"ok\",\"detail\":\"Connected in 12 ms\"},{\"id\":\"udp\",\"title\":\"UDP path\",\"level\":\"info\",\"detail\":\"Not verified by this test.\"}],\"verdict\":\"The TCP connection works. Voice, screen sharing and game traffic use UDP, which this test cannot check.\"}";
	if ( c == "vlan_ready" ) { std::lock_guard<std::mutex> g( g_mu ); return "{\"ok\":true,\"networks\":" + g_vready + "}"; }
	if ( c == "diag" ) return "{\"ok\":true,\"servers\":[{\"server\":\"relay.example.ir:8443\",\"reachable\":true,\"minMs\":40,\"avgMs\":55,\"maxMs\":80,\"jitterMs\":9,\"lossPercent\":0},{\"server\":\"bad:1\",\"reachable\":false,\"minMs\":0,\"avgMs\":0,\"maxMs\":0,\"jitterMs\":0,\"lossPercent\":100}]}";
	return "{\"ok\":true}";
}
static void Client( HANDLE p ) {
	std::string buf; char tmp[4096]; DWORD n;
	while ( ReadFile( p, tmp, sizeof( tmp ), &n, nullptr ) && n ) { buf.append( tmp, n ); size_t nl; while ( ( nl = buf.find( '\n' ) ) != std::string::npos ) { std::string resp = Handle( buf.substr( 0, nl ) ) + "\n"; buf.erase( 0, nl + 1 ); DWORD w; WriteFile( p, resp.data(), (DWORD)resp.size(), &w, nullptr ); } }
	FlushFileBuffers( p ); DisconnectNamedPipe( p ); CloseHandle( p );
}
int wmain() {
	wchar_t name[256]; if ( !GetEnvironmentVariableW( L"GAMELINK_PIPE", name, 256 ) ) wcscpy( name, L"\\\\.\\pipe\\GameLinkControl" );
	for ( ;; ) { HANDLE p = CreateNamedPipeW( name, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, nullptr ); if ( p == INVALID_HANDLE_VALUE ) return 1;
		if ( ConnectNamedPipe( p, nullptr ) || GetLastError() == ERROR_PIPE_CONNECTED ) std::thread( Client, p ).detach(); else CloseHandle( p ); }
}

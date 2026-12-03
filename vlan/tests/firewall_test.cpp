#include <gl/firewall.h>
#include <cstdio>
using namespace gl::firewall;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL line %d: %s\n", __LINE__, #c ); } } while ( 0 )
int main() {
	std::vector<std::string> a; std::string e;
	CHECK( BuildAddRule( "GameLink Zero Hour", "C:\\Games\\Zero Hour\\game.dat.exe", "10.77.0.0/24", a, e ), "valid: %s", e.c_str() );
	CHECK( a.size() > 8 && a[0] == "netsh" && a[5] == "name=GameLink Zero Hour" && a[8] == "program=C:\\Games\\Zero Hour\\game.dat.exe" && a[9] == "remoteip=10.77.0.0/24", "argv shape" );
	for ( const char *bad : { "C:\\g\\a\"&calc.exe", "C:\\g\\a.exe\" dir=out", "\\\\server\\share\\a.exe", "relative\\a.exe", "C:\\g\\..\\Windows\\x.exe", "C:\\g\\a.bat", "C:\\g\\a|b.exe", "C:\\g\\%PATH%.exe", "C:\\g\\a\n.exe", "" } )
		CHECK( !BuildAddRule( "GameLink X Game", bad, "10.77.0.0/24", a, e ), "rejected program: %s", bad );
	for ( const char *bad : { "Evil rule", "GameLink \"x\"", "GameLink x&y", "GameLink ", "GameLink \n", "all" } ) CHECK( !BuildAddRule( bad, "C:\\g\\a.exe", "10.77.0.0/24", a, e ), "rejected name" );
	for ( const char *bad : { "0.0.0.0/0", "8.8.8.8/24", "10.77.0.0/7", "10.77.0.0", "10.77.0.0/24 any", "any", "1.2.3.4/32" } ) CHECK( !BuildAddRule( "GameLink X Game", "C:\\g\\a.exe", bad, a, e ), "rejected remote range %s (must stay private)", bad );
	CHECK( BuildAddRule( "GameLink X Game", "C:\\g\\a.exe", "100.77.0.0/16", a, e ) && BuildAddRule( "GameLink X Game", "C:\\g\\a.exe", "192.168.5.0/24", a, e ), "private/CGNAT ranges ok" );
	// WIP13: the chat rule must cover UDP (voice, screen share) as well as TCP: no protocol or port element may narrow it, and it must stay an inbound allow from the private range only
	CHECK( BuildAddRule( "GameLink Chat", "C:\\Program Files\\GameLink\\gamelink-chat.exe", "10.77.0.0/24", a, e ), "chat rule builds" );
	{ bool narrowed = false, dirIn = false, allow = false, remote = false, any = false; for ( auto &x : a ) { if ( x.rfind( "protocol=", 0 ) == 0 || x.rfind( "localport=", 0 ) == 0 || x.rfind( "remoteport=", 0 ) == 0 ) narrowed = true; if ( x == "dir=in" ) dirIn = true; if ( x == "action=allow" ) allow = true; if ( x.rfind( "remoteip=", 0 ) == 0 ) remote = true; if ( x == "remoteip=any" || x == "remoteip=0.0.0.0/0" ) any = true; }
	  CHECK( !narrowed, "no protocol/port element: netsh then applies the rule to every protocol, UDP included" ); CHECK( dirIn && allow && remote && !any, "inbound allow, scoped to the virtual network" ); }
	CHECK( BuildDeleteRule( "GameLink Zero Hour", a, e ) && a.back() == "name=GameLink Zero Hour", "delete" );
	CHECK( !BuildDeleteRule( "Windows Defender Firewall rule", a, e ) && !BuildDeleteRule( "GameLink x\" & del", a, e ), "can only delete rules we named" );
	// built-in host server: open to the internet, but only for gamelink-server.exe
	CHECK( BuildAddServerRule( "GameLink Server", "C:\\Program Files\\GameLink\\gamelink-server.exe", a, e ), "server rule: %s", e.c_str() );
	CHECK( a[5] == "name=GameLink Server" && a[8] == "program=C:\\Program Files\\GameLink\\gamelink-server.exe" && a[9] == "profile=any", "server rule shape" );
	bool anyRemote = true; for ( auto &x : a ) if ( x.rfind( "remoteip=", 0 ) == 0 ) anyRemote = false;
	CHECK( anyRemote, "server rule has no remoteip restriction (= any)" );
	for ( const char *bad : { "C:\\Games\\game.exe", "C:\\x\\gamelink-server.exe.bat", "C:\\x\\notgamelink-server.exe", "C:\\x\\..\\gamelink-server.exe", "C:\\x\\a\"&b\\gamelink-server.exe", "relative\\gamelink-server.exe" } ) CHECK( !BuildAddServerRule( "GameLink Server", bad, a, e ), "server rule rejects %s", bad );
	CHECK( !BuildAddServerRule( "Evil", "C:\\x\\gamelink-server.exe", a, e ), "server rule name must be ours" );
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

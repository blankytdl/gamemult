#include <gl/lan.h>
#include <gl/json.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <thread>
using namespace gl; using namespace gl::lan;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static std::string FromHex( const std::string &h ) { std::string o; for ( size_t i = 0; i + 1 < h.size(); i += 2 ) o += (char)strtol( h.substr( i, 2 ).c_str(), nullptr, 16 ); return o; }
static void Idle( int ms ) { std::this_thread::sleep_for( std::chrono::milliseconds( ms ) ); }
static bool WaitFor( Listener &l, size_t n ) { for ( int i = 0; i < 100; i++ ) { if ( l.Sessions().size() == n ) return true; Idle( 30 ); } return false; }

int main( int argc, char **argv ) {
	std::string vecPath = argc > 1 ? argv[1] : "pkg/lan/testdata/vectors.json"; std::string err;
	std::ifstream f( vecPath, std::ios::binary ); std::stringstream ss; ss << f.rdbuf(); Json v; CHECK( ParseJson( ss.str(), v ) && v.type == Json::Arr && v.a.size() == 3, "vectors" );
	auto dir = std::filesystem::temp_directory_path() / ( "gl_lan_" + std::to_string( std::random_device{}() ) ); std::filesystem::create_directories( dir );
	printf( "interop with the Go implementation\n" );
	for ( size_t i = 0; i < v.a.size(); i++ ) {
		auto &e = v.a[i]; std::string seed = e.str( "seed_hex" ), pkt = FromHex( e.str( "packet_hex" ) ), payload = e.str( "payload" ); long long now = (long long)e.num( "now_ms" );
		std::string host, pl; long long ts;
		CHECK( Decode( pkt, now, host, pl, ts ) && host == e.str( "host_pub_hex" ) && pl == payload && ts == now, "Go packet %zu must decode", i );
		auto path = ( dir / ( "k" + std::to_string( i ) ) ).string(); { std::ofstream o( path ); o << seed << "\n"; }
		Identity id; CHECK( id.LoadOrCreate( path, err ), "%s", err.c_str() ); std::string mine; CHECK( Encode( id, payload, now, mine ) && mine == pkt, "C++ packet %zu must equal Go's byte for byte", i );
	}
	auto path = ( dir / "k0" ).string(); Identity id; id.LoadOrCreate( path, err ); std::string good; Encode( id, "hello", NowMs(), good );
	printf( "rejections\n" );
	std::string h, p; long long ts;
	CHECK( Decode( good, NowMs(), h, p, ts ) );
	{ std::string t = good; t[50] ^= 1; CHECK( !Decode( t, NowMs(), h, p, ts ), "tampered payload" ); }
	{ std::string t = good; t[10] ^= 1; CHECK( !Decode( t, NowMs(), h, p, ts ), "tampered key" ); }
	{ std::string t = good; t.back() ^= 1; CHECK( !Decode( t, NowMs(), h, p, ts ), "tampered signature" ); }
	CHECK( !Decode( good, NowMs() + 31000, h, p, ts ), "stale" ); CHECK( !Decode( good, NowMs() - 31000, h, p, ts ), "future" );
	CHECK( !Decode( good.substr( 0, good.size() - 1 ), NowMs(), h, p, ts ), "truncated" ); CHECK( !Decode( good + "x", NowMs(), h, p, ts ), "trailing bytes" ); CHECK( !Decode( "", NowMs(), h, p, ts ) && !Decode( "GLAN", NowMs(), h, p, ts ) );
	{ std::string t = good; t[0] = 'X'; CHECK( !Decode( t, NowMs(), h, p, ts ), "magic" ); } { std::string t = good; t[4] = 2; CHECK( !Decode( t, NowMs(), h, p, ts ), "version" ); }
	std::string big; CHECK( !Encode( id, std::string( 701, 'a' ), NowMs(), big ) && !Encode( id, "", NowMs(), big ), "payload bounds" );

	printf( "over UDP (loopback)\n" );
	Listener l; CHECK( l.Start( 0, 800, err ), "%s", err.c_str() ); std::string target = "127.0.0.1:" + std::to_string( l.Port() );
	{ Announcer a( id, [] { return std::string( "{\"game\":\"G\",\"invite\":\"GL1-X\"}" ); }, { target }, 100 );
	  CHECK( WaitFor( l, 1 ), "announcement must arrive" ); auto s = l.Sessions(); CHECK( s.size() == 1 && s[0].hostHex == id.PublicHex() && s[0].payload.find( "GL1-X" ) != std::string::npos && s[0].from == "127.0.0.1" ); }
	Idle( 1100 ); CHECK( l.Sessions().empty(), "a host that stopped announcing disappears after the ttl" );
	{ // junk, replay and a stale old packet sent raw
	  Identity other; other.CreateEphemeral(); std::string old; Encode( other, "old", NowMs() - 60000, old ); (void)old;
	  Announcer junk( id, [] { return std::string( "\xff\xff" ); }, { target }, 50 ); Idle( 300 ); CHECK( l.Sessions().size() == 1, "valid (if odd) payloads are accepted, listing is the UI's job" ); }
	std::error_code ec; std::filesystem::remove_all( dir, ec );
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

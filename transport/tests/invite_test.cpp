// Cross-language check: the C++ invite codec must agree byte for byte with the Go one (pkg/invite/testdata/vectors.json).
#include <gl/invite.h>
#include <gl/json.h>
#include <cstdio>
#include <fstream>
using namespace gl;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL line %d: %s  ", __LINE__, #c ); printf( __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
int main( int argc, char **argv ) {
	std::ifstream f( argc > 1 ? argv[1] : "pkg/invite/testdata/vectors.json" ); std::string txt( ( std::istreambuf_iterator<char>( f ) ), {} ); Json j;
	CHECK( ParseJson( txt, j ) && j.type == Json::Arr && j.a.size() == 4, "vectors load" );
	for ( auto &v : j.a ) {
		Invite iv; std::string err; int64_t exp = (int64_t)v.num( "expires" );
		CHECK( DecodeInvite( v.str( "code" ), 1700000000, iv, err ), "decode %s: %s", v.str( "code" ).substr( 0, 20 ).c_str(), err.c_str() );
		CHECK( iv.CaPubHex() == v.str( "ca_pub" ) && iv.HostHex() == v.str( "host" ) && iv.expires == exp, "fields" );
		std::string net; for ( auto b : iv.network ) { char h[3]; snprintf( h, 3, "%02x", b ); net += h; } CHECK( net == v.str( "network" ), "network id" );
		auto *sv = v.get( "servers" ); CHECK( sv && sv->a.size() == iv.servers.size(), "server count" ); for ( size_t i = 0; sv && i < iv.servers.size(); i++ ) CHECK( iv.servers[i] == sv->a[i].s, "server %zu", i );
		std::string re; CHECK( EncodeInvite( iv, re, err ) && re == v.str( "code" ), "re-encoding is byte-identical to Go's output" );
		Invite l; CHECK( DecodeInvite( "gamelink://join/" + v.str( "code" ), 1700000000, l, err ) && l.HostHex() == iv.HostHex(), "link form" );
		std::string low = v.str( "code" ); for ( auto &c : low ) c = char( tolower( (unsigned char)c ) ); CHECK( DecodeInvite( low, 1700000000, l, err ), "lowercase" );
		std::string nod; for ( char c : v.str( "code" ).substr( 4 ) ) if ( c != '-' ) nod += c; CHECK( DecodeInvite( "GL1-" + nod, 1700000000, l, err ), "no dashes" );
		std::string bad = v.str( "code" ); bad[bad.size() - 3] = bad[bad.size() - 3] == 'A' ? 'B' : 'A'; CHECK( !DecodeInvite( bad, 1700000000, l, err ), "typo rejected" );
	}
	Invite e; std::string err; auto &exp2 = j.a[1]; CHECK( !DecodeInvite( exp2.str( "code" ), 4200000000LL, e, err ) && err.find( "expired" ) != std::string::npos, "expired rejected: %s", err.c_str() );
	for ( const char *g : { "", "GL1-", "GL1-AAAA", "hello", "GL1-!!!!", "GL1-11111111" } ) CHECK( !DecodeInvite( g, 1, e, err ), "garbage %s", g );
	Invite none; CHECK( !EncodeInvite( none, err, err ), "empty servers rejected" ); none.servers = { "bad host/x" }; std::string o; CHECK( !EncodeInvite( none, o, err ), "bad address rejected" );
	std::string h; int p; CHECK( SplitHostPort( "relay.example.ir:8443", h, p ) && h == "relay.example.ir" && p == 8443, "host:port" ); CHECK( !SplitHostPort( "nohost", h, p ) && !SplitHostPort( "a:0", h, p ) && !SplitHostPort( "a:70000", h, p ) && !SplitHostPort( ":80", h, p ) && !SplitHostPort( "a:8x", h, p ), "bad host:port" );
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

#include <gl/update.h>
#include <gl/json.h>
#include <cstdio>
#include <fstream>
#include <sstream>
using namespace gl; using namespace gl::upd;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
int main( int argc, char **argv ) {
	std::ifstream f( argc > 1 ? argv[1] : "pkg/update/testdata/vectors.json", std::ios::binary ); std::stringstream ss; ss << f.rdbuf(); Json v; CHECK( ParseJson( ss.str(), v ) && v.type == Json::Arr && v.a.size() > 10, "vectors" );
	printf( "agreement with the Go verifier on %zu cases\n", v.a.size() );
	for ( auto &c : v.a ) {
		std::vector<std::string> keys; bool kok = ParseKeys( c.str( "pinned" ), keys ); Manifest m; std::string err; bool ok = kok && VerifyManifest( c.str( "manifest" ), c.str( "sig" ), keys, m, err ); auto *want = c.get( "ok" );
		CHECK( want && ok == want->b, "%s: C++ says %d (%s), Go says %d", c.str( "name" ).c_str(), ok, err.c_str(), want ? want->b : -1 );
		if ( ok ) CHECK( !m.files.empty() && !m.version.empty() );
	}
	printf( "versions\n" );
	struct { const char *cur, *cand; bool want; } vt[] = { { "1.0.0", "1.0.1", true }, { "1.0.9", "1.1.0", true }, { "1.9.9", "2.0.0", true }, { "1.0.0", "1.0.0", false }, { "2.0.0", "1.9.9", false }, { "1.0.0-beta", "1.0.0", true }, { "1.0.0", "1.0.0-beta", false }, { "1.0.0-alpha", "1.0.0-beta", true }, { "v1.0.0", "1.0.1", true }, { "1.2.0", "1.10.0", true }, { "0.0.0-dev", "0.0.1", true } };
	for ( auto &t : vt ) { bool n = !t.want; CHECK( Newer( t.cur, t.cand, n ) && n == t.want, "%s -> %s", t.cur, t.cand ); }
	for ( const char *bad : { "", "1", "1.0", "1.0.0.0", "a.b.c", "01.0.0", "-1.0.0", "1.0.x" } ) { bool n; CHECK( !Newer( "1.0.0", bad, n ), "'%s' must be rejected", bad ); }
	Manifest m; m.minVersion = "1.5.0"; CHECK( !CanUpdateFrom( m, "1.4.9" ) && CanUpdateFrom( m, "1.5.0" ) && CanUpdateFrom( m, "2.0.0" ) );
	printf( "keys and urls\n" );
	std::vector<std::string> k; CHECK( ParseKeys( "# c\n\n" + std::string( 64, 'a' ) + "\n" + std::string( 64, 'B' ) + "\n", k ) && k.size() == 2 ); CHECK( !ParseKeys( "zz\n", k ) && !ParseKeys( std::string( 63, 'a' ), k ) );
	CHECK( HttpsOrLoopback( "https://example.org/a" ) && HttpsOrLoopback( "http://127.0.0.1:8080/a" ) && !HttpsOrLoopback( "http://example.org/a" ) && !HttpsOrLoopback( "ftp://x/y" ) && !HttpsOrLoopback( "https:///x" ) && !HttpsOrLoopback( "http://127.0.0.1.evil.com/a" ) );
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

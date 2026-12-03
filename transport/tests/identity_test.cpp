#include <gl/identity.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
using namespace gl;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static std::string Slurp( const std::string &p ) { std::ifstream f( p, std::ios::binary ); std::stringstream s; s << f.rdbuf(); return s.str(); }
// Stand-in for DPAPI: XOR with a machine secret + a 4-byte check, so a different "machine" cannot unwrap.
static IdentityProtector Fake( char key ) {
	IdentityProtector p;
	p.wrap = [key]( const std::string &in, std::string &out ) { out = std::string( "CHK" ) + key; for ( char c : in ) out += (char)( c ^ key ); return true; };
	p.unwrap = [key]( const std::string &in, std::string &out ) { if ( in.size() < 4 || in.rfind( std::string( "CHK" ) + key, 0 ) != 0 ) return false; out.clear(); for ( size_t i = 4; i < in.size(); i++ ) out += (char)( in[i] ^ key ); return true; };
	return p;
}
int main() {
	std::mt19937_64 r( std::random_device{}() ); auto dir = std::filesystem::temp_directory_path() / ( "gl_id_" + std::to_string( r() ) ); std::filesystem::create_directories( dir );
	std::string path = ( dir / "id.key" ).string(), err;
	printf( "plain file (no protector)\n" );
	Identity a; CHECK( a.LoadOrCreate( path, err ), "%s", err.c_str() ); std::string pub = a.PublicHex(); std::string plain = Slurp( path );
	CHECK( pub.size() == 64 && ( plain.size() == 65 || plain.size() == 66 ) && plain.rfind( "GLP1:", 0 ) != 0 );
	printf( "protector installed: legacy plaintext is migrated, public key unchanged\n" );
	Identity::SetProtector( Fake( 0x5a ) );
	Identity b; CHECK( b.LoadOrCreate( path, err ), "%s", err.c_str() ); CHECK( b.PublicHex() == pub, "migration must keep the identity" );
	std::string prot = Slurp( path ); CHECK( prot.rfind( "GLP1:", 0 ) == 0 && prot.find( plain.substr( 0, 64 ) ) == std::string::npos, "seed must no longer be readable in the file" );
	Identity c; CHECK( c.LoadOrCreate( path, err ), "%s", err.c_str() ); CHECK( c.PublicHex() == pub, "protected file reloads" );
	printf( "fresh identity is born protected\n" );
	std::string p2 = ( dir / "new.key" ).string(); Identity d; CHECK( d.LoadOrCreate( p2, err ) ); CHECK( Slurp( p2 ).rfind( "GLP1:", 0 ) == 0 );
	printf( "wrong machine, no unprotector, tampering\n" );
	Identity::SetProtector( Fake( 0x11 ) ); Identity e; CHECK( !e.LoadOrCreate( path, err ) && err.find( "cannot unprotect" ) != std::string::npos, "%s", err.c_str() );
	Identity::SetProtector( {} ); Identity f; CHECK( !f.LoadOrCreate( path, err ) && err.find( "no unprotect" ) != std::string::npos, "%s", err.c_str() );
	{ std::ofstream o( path, std::ios::trunc ); o << "GLP1:zz\n"; } Identity::SetProtector( Fake( 0x5a ) ); Identity g; CHECK( !g.LoadOrCreate( path, err ) && err.find( "corrupt" ) != std::string::npos, "%s", err.c_str() );
	{ std::ofstream o( path, std::ios::trunc ); o << "GLP1:00112233\n"; } Identity h; CHECK( !h.LoadOrCreate( path, err ), "garbage ciphertext must fail, never create a new identity silently" );
	CHECK( Slurp( path ).rfind( "GLP1:00112233", 0 ) == 0, "a failed load must not overwrite the file" );
	std::error_code ec; std::filesystem::remove_all( dir, ec );
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

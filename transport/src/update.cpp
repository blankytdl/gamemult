#include <gl/update.h>
#include <gl/identity.h>
#include <gl/json.h>
#include <algorithm>
#include <cstdlib>
#include <set>

namespace gl::upd {
static bool Hex( const std::string &h, std::string &out ) { if ( h.size() % 2 ) return false; out.clear(); for ( size_t i = 0; i < h.size(); i += 2 ) { auto v = []( char c ) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }; int a = v( h[i] ), b = v( h[i + 1] ); if ( a < 0 || b < 0 ) return false; out += (char)( a * 16 + b ); } return true; }
static std::string Strip( const std::string &s ) { size_t a = s.find_first_not_of( " \t\r\n" ), b = s.find_last_not_of( " \t\r\n" ); return a == std::string::npos ? "" : s.substr( a, b - a + 1 ); }

bool ParseKeys( const std::string &text, std::vector<std::string> &keys ) {
	keys.clear(); size_t p = 0;
	while ( p <= text.size() ) { size_t e = text.find( '\n', p ); std::string l = Strip( text.substr( p, e == std::string::npos ? std::string::npos : e - p ) ); std::string raw;
		if ( !l.empty() && l[0] != '#' ) { if ( l.size() != 64 || !Hex( l, raw ) ) return false; keys.push_back( l ); } if ( e == std::string::npos ) break; p = e + 1; }
	return true;
}
bool HttpsOrLoopback( const std::string &u ) {
	if ( u.rfind( "https://", 0 ) == 0 ) return u.size() > 8 && u[8] != '/';
	for ( const char *pre : { "http://127.0.0.1:", "http://127.0.0.1/", "http://[::1]:" } ) if ( u.rfind( pre, 0 ) == 0 ) return true;
	return false;
}
struct Ver { long n[3] = { 0, 0, 0 }; std::string pre; };
static bool ParseVer( const std::string &s, Ver &v ) {
	std::string core = !s.empty() && s[0] == 'v' ? s.substr( 1 ) : s; size_t d = core.find( '-' ); if ( d != std::string::npos ) { v.pre = core.substr( d + 1 ); core = core.substr( 0, d ); }
	size_t p = 0; for ( int i = 0; i < 3; i++ ) { size_t e = core.find( '.', p ); std::string part = core.substr( p, e == std::string::npos ? std::string::npos : e - p );
		if ( part.empty() || part.size() > 7 || ( part.size() > 1 && part[0] == '0' ) || !std::all_of( part.begin(), part.end(), []( char c ) { return isdigit( (unsigned char)c ); } ) ) return false; v.n[i] = atol( part.c_str() );
		if ( i < 2 ) { if ( e == std::string::npos ) return false; p = e + 1; } else if ( e != std::string::npos ) return false; }
	return true;
}
bool Newer( const std::string &cur, const std::string &cand, bool &newer ) {
	Ver c, n; if ( !ParseVer( cur, c ) || !ParseVer( cand, n ) ) return false;
	for ( int i = 0; i < 3; i++ ) if ( n.n[i] != c.n[i] ) { newer = n.n[i] > c.n[i]; return true; }
	if ( c.pre == n.pre ) newer = false; else if ( n.pre.empty() ) newer = true; else if ( c.pre.empty() ) newer = false; else newer = n.pre > c.pre; return true;
}
bool CanUpdateFrom( const Manifest &m, const std::string &cur ) { if ( m.minVersion.empty() ) return true; bool newer = false; return Newer( cur, m.minVersion, newer ) && !newer; }

bool VerifyManifest( const std::string &mf, const std::string &sigText, const std::vector<std::string> &pinned, Manifest &out, std::string &err ) {
	if ( pinned.empty() ) { err = "updates are disabled: no release key is configured"; return false; }
	if ( mf.empty() || mf.size() > kMaxManifest ) { err = "manifest size"; return false; }
	std::string sigHex = Strip( sigText ), raw; if ( sigHex.size() != 128 || !Hex( sigHex, raw ) ) { err = "bad signature encoding"; return false; }
	bool ok = false; for ( auto &k : pinned ) if ( VerifyEd25519( k, mf, sigHex ) ) ok = true;
	if ( !ok ) { err = "signature does not match any pinned release key"; return false; }
	Json j; if ( !ParseJson( mf, j ) || j.type != Json::Obj ) { err = "manifest is not valid JSON"; return false; }
	static const std::set<std::string> top = { "version", "released", "min_version", "notes", "files" }, fk = { "name", "url", "sha256", "size" };
	for ( auto &kv : j.o ) if ( !top.count( kv.first ) ) { err = "unknown manifest field " + kv.first; return false; }
	Manifest m; m.version = j.str( "version" ); m.notes = j.str( "notes" ); m.minVersion = j.str( "min_version" ); m.released = (long long)j.num( "released" );
	bool nw; if ( !Newer( "0.0.0", m.version, nw ) ) { err = "bad version"; return false; }
	auto *fa = j.get( "files" ); if ( !fa || fa->type != Json::Arr || fa->a.empty() || fa->a.size() > 16 ) { err = "manifest must list 1-16 files"; return false; }
	for ( auto &e : fa->a ) {
		if ( e.type != Json::Obj ) { err = "bad file entry"; return false; } for ( auto &kv : e.o ) if ( !fk.count( kv.first ) ) { err = "unknown file field " + kv.first; return false; }
		File f; f.name = e.str( "name" ); f.url = e.str( "url" ); f.sha256 = e.str( "sha256" ); f.size = (long long)e.num( "size" );
		if ( f.name.empty() || f.name[0] == '.' || f.name.find_first_of( "/\\:" ) != std::string::npos || f.name.size() > 128 ) { err = "unsafe file name " + f.name; return false; }
		std::string h; if ( f.sha256.size() != 64 || !Hex( f.sha256, h ) ) { err = f.name + ": bad sha256"; return false; }
		if ( f.size <= 0 || f.size > kMaxFile ) { err = f.name + ": bad size"; return false; }
		if ( !HttpsOrLoopback( f.url ) ) { err = f.name + ": downloads must use https"; return false; }
		m.files.push_back( f );
	}
	out = m; return true;
}
}

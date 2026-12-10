#include "watch_util.h"
#include <openssl/evp.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace gl::social::core::watch {
double WallSeconds() { return std::chrono::duration<double>( std::chrono::system_clock::now().time_since_epoch() ).count(); }
static std::string Hex( const unsigned char *d, unsigned n ) { static const char *h = "0123456789abcdef"; std::string o; for ( unsigned i = 0; i < n; i++ ) { o += h[d[i] >> 4]; o += h[d[i] & 15]; } return o; }
static std::string Digest( const EVP_MD *md, const std::string &s ) {
	unsigned char out[EVP_MAX_MD_SIZE]; unsigned n = 0; EVP_MD_CTX *c = EVP_MD_CTX_new(); if ( !c ) return {};
	bool ok = EVP_DigestInit_ex( c, md, nullptr ) == 1 && EVP_DigestUpdate( c, s.data(), s.size() ) == 1 && EVP_DigestFinal_ex( c, out, &n ) == 1; EVP_MD_CTX_free( c ); return ok ? Hex( out, n ) : std::string();
}
std::string Md5Hex( const std::string &s ) { return Digest( EVP_md5(), s ); }
std::string Sha256Hex12( const std::string &s ) { return Digest( EVP_sha256(), s ).substr( 0, 12 ); }
std::string TruncateChars( const std::string &s, size_t maxChars ) {
	size_t chars = 0, i = 0; while ( i < s.size() ) { unsigned char c = (unsigned char)s[i]; size_t len = c < 0x80 ? 1 : ( c >> 5 ) == 6 ? 2 : ( c >> 4 ) == 14 ? 3 : ( c >> 3 ) == 30 ? 4 : 1; if ( i + len > s.size() ) break; if ( chars == maxChars ) break; i += len; chars++; }
	return s.substr( 0, i );
}
bool IsUrl( const std::string &s ) { return s.find( "://" ) != std::string::npos; }
std::string UrlDecode( const std::string &s ) {
	std::string o; for ( size_t i = 0; i < s.size(); i++ ) { if ( s[i] == '%' && i + 2 < s.size() + 0 && isxdigit( (unsigned char)s[i + 1] ) && isxdigit( (unsigned char)s[i + 2] ) ) { o += (char)strtol( s.substr( i + 1, 2 ).c_str(), nullptr, 16 ); i += 2; } else o += s[i]; } return o;
}
std::string StripFilename( const std::string &name, bool stripUrl ) {
	std::string f = UrlDecode( name ); if ( stripUrl ) { size_t p = f.rfind( '/' ); if ( p != std::string::npos ) f = UrlDecode( f.substr( p + 1 ) ); }
	std::string o; for ( char c : f ) { if ( c == '-' || c == '~' || c == '_' || c == '.' || c == '[' || c == ']' || c == '(' || c == ')' || c == ':' || c == ' ' ) continue; o += c; } return o;   // FILENAME_STRIP_REGEX
}
std::string HashFilename( const std::string &name ) { return Sha256Hex12( StripFilename( name, IsUrl( name ) ) ); }
std::string HashFilesize( int64_t size ) { return Sha256Hex12( std::to_string( size ) ); }
std::string LowerAscii( std::string s ) { for ( auto &c : s ) if ( c >= 'A' && c <= 'Z' ) c = char( c + 32 ); return s; }
static bool SameHashed( const std::string &r1, const std::string &h1, const std::string &r2, const std::string &h2 ) { return LowerAscii( r1 ) == LowerAscii( r2 ) || r1 == h2 || h1 == r2 || h1 == h2; }
bool SameFilename( const std::string &a, const std::string &b ) {
	const std::string kHidden = "**Hidden filename**"; if ( a == kHidden || b == kHidden ) return true;
	bool stripUrl = IsUrl( a ) != IsUrl( b ); return SameHashed( StripFilename( a, stripUrl ), HashFilename( a ), StripFilename( b, stripUrl ), HashFilename( b ) );
}
bool SameFilesize( const FileSize &a, const FileSize &b ) {
	if ( a.hashed.empty() && b.hashed.empty() ) return a.n == 0 || b.n == 0 || a.n == b.n;   // 0 = unknown (a stream)
	std::string ra = a.hashed.empty() ? std::to_string( a.n ) : a.hashed, rb = b.hashed.empty() ? std::to_string( b.n ) : b.hashed;
	std::string ha = a.hashed.empty() ? HashFilesize( a.n ) : a.hashed, hb = b.hashed.empty() ? HashFilesize( b.n ) : b.hashed; return ra == rb || ra == hb || ha == rb || ha == hb;
}
bool SameDuration( double a, double b ) { return std::fabs( std::round( a ) - std::round( b ) ) < K::kDifferentDuration; }
bool SameFile( const FileInfo &a, const FileInfo &b ) { return SameFilename( a.name, b.name ) && SameFilesize( a.size, b.size ) && SameDuration( a.duration, b.duration ); }
bool IsMusicFile( const std::string &name ) { std::string l = LowerAscii( name ); for ( const char *e : { ".mp3", ".m4a", ".m4p", ".wav", ".aiff", ".r", ".ogg", ".flac" } ) { size_t n = strlen( e ); if ( l.size() >= n && l.compare( l.size() - n, n, e ) == 0 ) return true; } return false; }
std::string FormatTime( double t ) {
	char b[64]; const char *sign = ""; if ( t < 0 ) { t = -t; sign = "-"; } long long s = (long long)std::llround( t ); long long d = ( s % 604800 ) / 86400, h = ( s % 86400 ) / 3600, m = ( s % 3600 ) / 60, sec = s % 60;
	if ( s / 604800 > 0 ) snprintf( b, sizeof b, "%s%lldw, %lldd, %02lld:%02lld:%02lld", sign, s / 604800, d, h, m, sec ); else if ( d > 0 ) snprintf( b, sizeof b, "%s%lldd, %02lld:%02lld:%02lld", sign, d, h, m, sec ); else if ( h > 0 ) snprintf( b, sizeof b, "%s%02lld:%02lld:%02lld", sign, h, m, sec ); else snprintf( b, sizeof b, "%s%02lld:%02lld", sign, m, sec ); return b;
}
std::string JQ( const std::string &s ) {
	std::string o = "\""; for ( unsigned char c : s ) { switch ( c ) { case '"': o += "\\\""; break; case '\\': o += "\\\\"; break; case '\n': o += "\\n"; break; case '\r': o += "\\r"; break; case '\t': o += "\\t"; break;
		default: if ( c < 0x20 ) { char b[8]; snprintf( b, sizeof b, "\\u%04x", c ); o += b; } else o += (char)c; } } return o + "\"";
}
std::string JN( double v ) {
	if ( !std::isfinite( v ) ) return "0"; char b[64]; snprintf( b, sizeof b, "%.6f", v ); std::string s = b; if ( s.find( '.' ) != std::string::npos ) { while ( s.back() == '0' ) s.pop_back(); if ( s.back() == '.' ) s.pop_back(); } if ( s == "-0" ) s = "0"; return s;
}
std::string JB( bool v ) { return v ? "true" : "false"; }
}

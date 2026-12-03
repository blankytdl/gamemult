#include "manifest.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <gl/identity.h>
#include <gl/json.h>
namespace gl::social::core {
std::string ComputeManifestId( const Manifest &m ) {
	std::string s = m.name + "\n" + std::to_string( m.size ) + "\n" + std::to_string( m.pieceSize ) + "\n"; for ( size_t i = 0; i < m.pieces.size(); i++ ) { if ( i ) s += ","; s += m.pieces[i]; } return Sha256Hex( s );
}
bool BuildManifest( const std::string &path, const std::string &displayName, Manifest &out, std::string &err, uint32_t force ) {
	std::ifstream f( path, std::ios::binary | std::ios::ate ); if ( !f ) { err = "cannot open the file"; return false; }
	uint64_t size = (uint64_t)f.tellg(); if ( size > kMaxFileSize ) { err = "file too large"; return false; }
	uint32_t ps = force ? force : 262144; if ( !force ) while ( ( size + ps - 1 ) / ps > kMaxPieces ) ps *= 2;
	Manifest m; m.name = SafeFileName( displayName ); m.size = size; m.pieceSize = ps; f.seekg( 0 ); std::string buf( ps, '\0' );
	for ( uint64_t off = 0; off < size; off += ps ) { size_t n = size_t( std::min<uint64_t>( ps, size - off ) ); f.read( &buf[0], n ); if ( size_t( f.gcount() ) != n ) { err = "read error"; return false; } m.pieces.push_back( Sha256Hex( buf.substr( 0, n ) ) ); }
	m.id = ComputeManifestId( m ); out = m; return true;
}
std::string ManifestToJson( const Manifest &m ) {
	std::string s = "{\"id\":\"" + m.id + "\",\"name\":\"" + JsonEscape( m.name ) + "\",\"size\":" + std::to_string( m.size ) + ",\"pieceSize\":" + std::to_string( m.pieceSize ) + ",\"pieces\":[";
	for ( size_t i = 0; i < m.pieces.size(); i++ ) s += ( i ? ",\"" : "\"" ) + m.pieces[i] + "\""; return s + "]}";
}
static bool Hex64( const std::string &s ) { if ( s.size() != 64 ) return false; for ( char c : s ) if ( !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) ) ) return false; return true; }
bool ManifestFromJson( const Json &j, Manifest &out, std::string &err ) {
	if ( j.type != Json::Obj ) { err = "not an object"; return false; } Manifest m; m.name = j.str( "name" ); double sz = j.num( "size", -1 ), ps = j.num( "pieceSize", 0 );
	if ( m.name.empty() || m.name.size() > 255 || SafeFileName( m.name ) != m.name ) { err = "bad file name"; return false; }
	if ( sz < 0 || sz > double( kMaxFileSize ) || sz != double( uint64_t( sz ) ) ) { err = "bad size"; return false; } m.size = uint64_t( sz );
	if ( ps < 16384 || ps > ( 16 << 20 ) || ps != double( uint32_t( ps ) ) ) { err = "bad piece size"; return false; } m.pieceSize = uint32_t( ps );
	auto *a = j.get( "pieces" ); if ( !a || a->type != Json::Arr ) { err = "no pieces"; return false; } if ( a->a.size() > kMaxPieces ) { err = "too many pieces"; return false; }
	if ( a->a.size() != ( m.size + m.pieceSize - 1 ) / m.pieceSize ) { err = "piece count does not match the size"; return false; }
	for ( auto &p : a->a ) { if ( p.type != Json::Str || !Hex64( p.s ) ) { err = "bad piece hash"; return false; } m.pieces.push_back( p.s ); }
	m.id = ComputeManifestId( m ); std::string said = j.str( "id" ); if ( !said.empty() && said != m.id ) { err = "id does not match the contents"; return false; } out = m; return true;
}
std::string SafeFileName( const std::string &in ) {
	std::string s; for ( unsigned char c : in ) { if ( c < 32 || c == 127 || strchr( "\\/:*?\"<>|", c ) ) s += '_'; else s += char( c ); }
	size_t a = s.find_first_not_of( " ." ); if ( a == std::string::npos ) return "file"; s = s.substr( a ); while ( !s.empty() && ( s.back() == ' ' || s.back() == '.' ) ) s.pop_back(); if ( s.empty() ) return "file";
	std::string base = s.substr( 0, s.find( '.' ) ), up = base; for ( auto &c : up ) c = char( toupper( (unsigned char)c ) );
	static const char *dev[] = { "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9" };
	for ( auto d : dev ) if ( up == d ) { s = "_" + s; break; }
	if ( s.size() > 120 ) { size_t dot = s.rfind( '.' ); std::string ext = dot != std::string::npos && s.size() - dot <= 16 ? s.substr( dot ) : ""; s = s.substr( 0, 120 - ext.size() ) + ext; }
	return s;
}
}

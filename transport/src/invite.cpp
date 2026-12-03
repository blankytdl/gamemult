#include <gl/invite.h>
#include <gl/identity.h>
#include <openssl/evp.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace gl {
namespace {
const char *kAlpha = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
std::string B32( const std::vector<uint8_t> &b ) {
	std::string o; uint32_t buf = 0; int bits = 0;
	for ( uint8_t c : b ) { buf = buf << 8 | c; bits += 8; while ( bits >= 5 ) { o += kAlpha[( buf >> ( bits - 5 ) ) & 31]; bits -= 5; } }
	if ( bits ) o += kAlpha[( buf << ( 5 - bits ) ) & 31];
	return o;
}
bool UnB32( const std::string &s, std::vector<uint8_t> &out ) {
	uint32_t buf = 0; int bits = 0; out.clear();
	for ( char c : s ) { const char *p = strchr( kAlpha, c ); if ( !c || !p ) return false; buf = buf << 5 | uint32_t( p - kAlpha ); bits += 5; if ( bits >= 8 ) { out.push_back( uint8_t( buf >> ( bits - 8 ) ) ); bits -= 8; } }
	return bits < 5 || ( buf & ( ( 1u << bits ) - 1 ) ) == 0;   // leftover bits must be zero padding
}
std::array<uint8_t, 4> Check( const std::vector<uint8_t> &b ) { unsigned char md[32]; unsigned len = 32; EVP_Digest( b.data(), b.size(), md, &len, EVP_sha256(), nullptr ); return { md[0], md[1], md[2], md[3] }; }
}

std::string Invite::CaPubHex() const { return ToHex( caPub.data(), 32 ); }
std::string Invite::HostHex() const { return ToHex( host.data(), 32 ); }

bool EncodeInvite( const Invite &iv, std::string &code, std::string &err ) {
	if ( iv.servers.empty() || iv.servers.size() > 6 ) { err = "invite needs 1-6 servers"; return false; }
	std::vector<uint8_t> b{ 1, uint8_t( iv.servers.size() ) }; uint32_t exp = uint32_t( iv.expires );
	for ( int i = 3; i >= 0; i-- ) b.push_back( uint8_t( exp >> ( 8 * i ) ) );
	b.insert( b.end(), iv.caPub.begin(), iv.caPub.end() ); b.insert( b.end(), iv.host.begin(), iv.host.end() ); b.insert( b.end(), iv.network.begin(), iv.network.end() );
	for ( auto &s : iv.servers ) {
		if ( s.empty() || s.size() > 120 || s.find_first_of( " \t\r\n/\\" ) != std::string::npos ) { err = "invalid server address"; return false; }
		b.push_back( uint8_t( s.size() ) ); b.insert( b.end(), s.begin(), s.end() );
	}
	auto c = Check( b ); b.insert( b.end(), c.begin(), c.end() );
	std::string s = B32( b ), o = "GL1-";
	for ( size_t i = 0; i < s.size(); i += 6 ) { if ( i ) o += '-'; o += s.substr( i, 6 ); }
	code = o; return true;
}

bool DecodeInvite( const std::string &in, int64_t now, Invite &out, std::string &err ) {
	std::string c; for ( char ch : in ) if ( ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n' ) c += ch;
	const std::string link = "gamelink://join/"; if ( c.compare( 0, link.size(), link ) == 0 ) c = c.substr( link.size() );
	for ( auto &ch : c ) ch = char( toupper( (unsigned char)ch ) );
	if ( c.compare( 0, 4, "GL1-" ) != 0 ) { err = "not a GameLink invite"; return false; }
	std::string raw; for ( char ch : c.substr( 4 ) ) if ( ch != '-' ) raw += ch;
	std::vector<uint8_t> b; if ( !UnB32( raw, b ) || b.size() < 2 + 4 + 32 + 32 + 16 + 4 ) { err = "invite is damaged"; return false; }
	std::vector<uint8_t> body( b.begin(), b.end() - 4 ); auto chk = Check( body );
	if ( !std::equal( chk.begin(), chk.end(), b.end() - 4 ) ) { err = "invite checksum mismatch (typo?)"; return false; }
	if ( body[0] != 1 ) { err = "unsupported invite version"; return false; }
	int n = body[1]; if ( n < 1 || n > 6 ) { err = "invalid server count"; return false; }
	uint32_t exp = uint32_t( body[2] ) << 24 | uint32_t( body[3] ) << 16 | uint32_t( body[4] ) << 8 | body[5];
	Invite iv; iv.expires = exp; if ( exp && now > int64_t( exp ) ) { err = "invite expired"; return false; }
	std::copy( body.begin() + 6, body.begin() + 38, iv.caPub.begin() ); std::copy( body.begin() + 38, body.begin() + 70, iv.host.begin() ); std::copy( body.begin() + 70, body.begin() + 86, iv.network.begin() );
	size_t p = 86;
	for ( int i = 0; i < n; i++ ) { if ( p >= body.size() || body[p] == 0 || p + 1 + body[p] > body.size() ) { err = "invite is damaged"; return false; } iv.servers.emplace_back( body.begin() + p + 1, body.begin() + p + 1 + body[p] ); p += 1 + body[p]; }
	if ( p != body.size() ) { err = "invite is damaged"; return false; }
	out = iv; return true;
}

bool SplitHostPort( const std::string &s, std::string &host, int &port ) {
	size_t c = s.rfind( ':' ); if ( c == std::string::npos || c == 0 || c + 1 >= s.size() ) return false;
	for ( size_t i = c + 1; i < s.size(); i++ ) if ( !isdigit( (unsigned char)s[i] ) ) return false;
	int p = atoi( s.c_str() + c + 1 ); if ( p < 1 || p > 65535 ) return false; host = s.substr( 0, c ); port = p; return true;
}
}

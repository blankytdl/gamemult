#include "proto.h"
#include <gl/identity.h>
#include <gl/json.h>
namespace gl::social::core {
std::string EncodeFrame( FrameKind k, const std::string &p ) { uint32_t n = uint32_t( p.size() + 1 ); std::string s; s += char( n >> 24 ); s += char( n >> 16 ); s += char( n >> 8 ); s += char( n ); s += char( k ); return s + p; }
bool FrameReader::Feed( const char *d, size_t n, std::vector<Frame> &out ) {
	buf_.append( d, n );
	for ( ;; ) {
		if ( buf_.size() < 5 ) return true; const unsigned char *b = (const unsigned char *)buf_.data(); uint32_t len = uint32_t( b[0] ) << 24 | uint32_t( b[1] ) << 16 | uint32_t( b[2] ) << 8 | b[3];
		if ( len < 1 || len > kMaxFrame + 1 ) return false; if ( b[4] != 1 && b[4] != 2 ) return false; if ( buf_.size() < size_t( 4 ) + len ) return true;
		out.push_back( { FrameKind( b[4] ), buf_.substr( 5, len - 1 ) } ); buf_.erase( 0, size_t( 4 ) + len );
	}
}
std::string EncodePiece( const std::string &id, uint32_t idx, const std::string &data ) { std::string s; s += char( id.size() ); s += id; s += char( idx >> 24 ); s += char( idx >> 16 ); s += char( idx >> 8 ); s += char( idx ); return s + data; }
bool DecodePiece( const std::string &p, std::string &id, uint32_t &idx, std::string &data ) {
	if ( p.size() < 1 ) return false; size_t il = (unsigned char)p[0]; if ( il != 64 || p.size() < 1 + il + 4 ) return false; id = p.substr( 1, il );
	for ( char c : id ) if ( !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) ) ) return false;
	const unsigned char *b = (const unsigned char *)p.data() + 1 + il; idx = uint32_t( b[0] ) << 24 | uint32_t( b[1] ) << 16 | uint32_t( b[2] ) << 8 | b[3]; data = p.substr( 1 + il + 4 ); return true;
}
std::string EncodeFileCtl( const FileCtl &c ) {
	std::string s = "{\"k\":\"" + JsonEscape( c.kind ) + "\",\"id\":\"" + JsonEscape( c.id ) + "\"";
	if ( c.kind == "have" ) s += ",\"map\":\"" + c.mapHex + "\""; else if ( c.kind == "req" ) s += ",\"i\":" + std::to_string( c.piece ); else if ( c.kind == "rej" ) s += ",\"i\":" + std::to_string( c.piece ) + ",\"why\":\"" + JsonEscape( c.why ) + "\""; else if ( c.kind == "state" ) s += std::string( ",\"paused\":" ) + ( c.paused ? "true" : "false" );
	return s + "}";
}
bool DecodeFileCtl( const std::string &json, FileCtl &c, std::string &err ) {
	Json j; if ( json.size() > kMaxFrame || !ParseJson( json, j ) || j.type != Json::Obj ) { err = "not JSON"; return false; } c = FileCtl(); c.kind = j.str( "k" ); c.id = j.str( "id" );
	if ( c.id.size() != 64 ) { err = "bad id"; return false; } for ( char ch : c.id ) if ( !( ( ch >= '0' && ch <= '9' ) || ( ch >= 'a' && ch <= 'f' ) ) ) { err = "bad id"; return false; }
	double pc = j.num( "i", -1 );
	if ( c.kind == "have" ) { c.mapHex = j.str( "map" ); if ( c.mapHex.size() > 2 * ( ( kMaxFrame ) / 8 ) ) { err = "map too big"; return false; } return true; }
	if ( c.kind == "ask" ) return true;
	if ( c.kind == "req" || c.kind == "rej" ) { if ( pc < 0 || pc > 1e9 || pc != double( int64_t( pc ) ) ) { err = "bad piece"; return false; } c.piece = int64_t( pc ); if ( c.kind == "rej" ) { c.why = j.str( "why" ); if ( c.why != "paused" && c.why != "missing" ) { err = "bad reason"; return false; } } return true; }
	if ( c.kind == "state" ) { auto *p = j.get( "paused" ); if ( !p || p->type != Json::Bool ) { err = "bad state"; return false; } c.paused = p->b; return true; }
	err = "unknown message"; return false;
}
std::string SigningString( const Envelope &e ) { return "GLCHAT1\n" + e.type + "\n" + e.room + "\n" + e.id + "\n" + e.from + "\n" + std::to_string( e.ts ) + "\n" + Sha256Hex( e.body ); }
bool SignEnvelope( const Identity &me, Envelope &e ) { e.from = me.PublicHex(); return me.Sign( SigningString( e ), e.sig ); }
bool VerifyEnvelope( const Envelope &e, int64_t now, int64_t skew ) {
	if ( e.from.size() != 64 || e.sig.size() != 128 || e.id.empty() ) return false; if ( skew >= 0 && ( e.ts > now + skew || e.ts < now - skew ) ) return false;
	return VerifyEd25519( e.from, SigningString( e ), e.sig );
}
std::string EncodeEnvelope( const Envelope &e ) { return "{\"v\":1,\"type\":\"" + JsonEscape( e.type ) + "\",\"room\":\"" + JsonEscape( e.room ) + "\",\"id\":\"" + JsonEscape( e.id ) + "\",\"from\":\"" + e.from + "\",\"ts\":" + std::to_string( e.ts ) + ",\"body\":\"" + JsonEscape( e.body ) + "\",\"sig\":\"" + e.sig + "\"}"; }
bool DecodeEnvelope( const std::string &json, Envelope &e, std::string &err ) {
	Json j; if ( json.size() > kMaxFrame || !ParseJson( json, j ) || j.type != Json::Obj ) { err = "not JSON"; return false; } if ( j.num( "v" ) != 1 ) { err = "unknown version"; return false; }
	e.type = j.str( "type" ); e.room = j.str( "room" ); e.id = j.str( "id" ); e.from = j.str( "from" ); e.body = j.str( "body" ); e.sig = j.str( "sig" ); e.ts = int64_t( j.num( "ts" ) );
	if ( e.type.empty() || e.type.size() > 32 || e.room.size() > 80 || e.id.empty() || e.id.size() > 80 ) { err = "bad fields"; return false; } return true;
}
}

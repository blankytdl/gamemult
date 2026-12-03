#include <gl/json.h>
#include <cstdlib>
#include <cstring>

namespace gl {
namespace {
struct P {
	const char *p, *e; int depth = 0;
	void ws() { while ( p < e && ( *p == ' ' || *p == '\n' || *p == '\r' || *p == '\t' ) ) p++; }
	bool lit( const char *w ) { size_t n = strlen( w ); if ( (size_t)( e - p ) >= n && !memcmp( p, w, n ) ) { p += n; return true; } return false; }
	bool str( std::string &out ) {
		if ( p >= e || *p != '"' ) return false; p++;
		while ( p < e && *p != '"' ) {
			if ( *p == '\\' ) {
				p++; if ( p >= e ) return false;
				switch ( *p ) {
				case 'n': out += '\n'; break; case 't': out += '\t'; break; case 'r': out += '\r'; break;
				case 'b': out += '\b'; break; case 'f': out += '\f'; break;
				case 'u': { if ( e - p < 5 ) return false; unsigned v = (unsigned)strtoul( std::string( p + 1, 4 ).c_str(), nullptr, 16 ); p += 4;
					if ( v < 0x80 ) out += (char)v; else if ( v < 0x800 ) { out += (char)( 0xC0 | v >> 6 ); out += (char)( 0x80 | ( v & 63 ) ); } else { out += (char)( 0xE0 | v >> 12 ); out += (char)( 0x80 | ( v >> 6 & 63 ) ); out += (char)( 0x80 | ( v & 63 ) ); } break; }
				default: out += *p; }
				p++;
			} else out += *p++;
		}
		if ( p >= e ) return false; p++; return true;
	}
	bool val( Json &j ) {
		if ( ++depth > 32 ) return false;
		ws(); if ( p >= e ) return false; bool ok = false;
		if ( *p == '{' ) { j.type = Json::Obj; p++; ws(); if ( p < e && *p == '}' ) { p++; ok = true; } else for ( ;; ) { ws(); std::string k; if ( !str( k ) ) break; ws(); if ( p >= e || *p++ != ':' ) break; Json v; if ( !val( v ) ) break; j.o[k] = std::move( v ); ws(); if ( p < e && *p == ',' ) { p++; continue; } if ( p < e && *p == '}' ) { p++; ok = true; } break; } }
		else if ( *p == '[' ) { j.type = Json::Arr; p++; ws(); if ( p < e && *p == ']' ) { p++; ok = true; } else for ( ;; ) { Json v; if ( !val( v ) ) break; j.a.push_back( std::move( v ) ); ws(); if ( p < e && *p == ',' ) { p++; continue; } if ( p < e && *p == ']' ) { p++; ok = true; } break; } }
		else if ( *p == '"' ) { j.type = Json::Str; ok = str( j.s ); }
		else if ( lit( "true" ) ) { j.type = Json::Bool; j.b = true; ok = true; }
		else if ( lit( "false" ) ) { j.type = Json::Bool; ok = true; }
		else if ( lit( "null" ) ) { ok = true; }
		else { char *end; j.n = strtod( p, &end ); if ( end != p ) { j.type = Json::Num; p = end; ok = true; } }
		depth--; return ok;
	}
};
}
bool ParseJson( const std::string &t, Json &out ) {
	if ( t.size() > ( 1 << 20 ) ) return false;
	P p{ t.data(), t.data() + t.size() }; out = Json(); if ( !p.val( out ) ) return false; p.ws(); return p.p == p.e;
}
std::string JsonEscape( const std::string &s ) {
	std::string o; for ( unsigned char c : s ) { if ( c == '"' || c == '\\' ) { o += '\\'; o += (char)c; } else if ( c < 0x20 ) { char b[8]; snprintf( b, sizeof(b), "\\u%04x", c ); o += b; } else o += (char)c; } return o;
}
}

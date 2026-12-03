// IPv4 address classification used by the built-in host server and the UPnP client (header-only, pure, unit-tested).
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>

namespace gl::net {
// Strict dotted-quad: exactly four decimal fields 0-255, no leading zeros beyond a single "0", nothing else in the string.
inline bool ParseIPv4( const std::string &s, uint32_t &out ) {
	if ( s.empty() || s.size() > 15 ) return false;
	uint32_t v = 0; int fields = 0; size_t i = 0;
	while ( i <= s.size() ) {
		size_t st = i; unsigned n = 0;
		while ( i < s.size() && s[i] >= '0' && s[i] <= '9' ) { n = n * 10 + (unsigned)( s[i] - '0' ); if ( n > 255 ) return false; i++; }
		size_t len = i - st; if ( len == 0 || ( len > 1 && s[st] == '0' ) ) return false;
		v = ( v << 8 ) | n; fields++;
		if ( i == s.size() ) break;
		if ( s[i] != '.' ) return false;
		i++;
		if ( i == s.size() ) return false;   // trailing dot
	}
	if ( fields != 4 ) return false;
	out = v; return true;
}
inline std::string IPv4ToString( uint32_t v ) { char b[16]; snprintf( b, sizeof( b ), "%u.%u.%u.%u", v >> 24, ( v >> 16 ) & 255, ( v >> 8 ) & 255, v & 255 ); return b; }
inline bool InRange( uint32_t ip, uint32_t base, int prefix ) { uint32_t m = prefix == 0 ? 0 : ~0u << ( 32 - prefix ); return ( ip & m ) == ( base & m ); }
inline bool IsLoopback( uint32_t ip ) { return InRange( ip, 0x7F000000u, 8 ); }
inline bool IsLinkLocal( uint32_t ip ) { return InRange( ip, 0xA9FE0000u, 16 ); }
inline bool IsCgnat( uint32_t ip ) { return InRange( ip, 0x64400000u, 10 ); }   // 100.64.0.0/10 (shared address space, used by ISPs for CGNAT)
// RFC 1918 private ranges, plus loopback (a router can never be "remote" there).
inline bool IsPrivate( uint32_t ip ) { return InRange( ip, 0x0A000000u, 8 ) || InRange( ip, 0xAC100000u, 12 ) || InRange( ip, 0xC0A80000u, 16 ) || IsLoopback( ip ); }
// Can a stranger on the internet reach this address? (false for private, CGNAT, loopback, link-local, multicast, reserved, 0.0.0.0)
inline bool IsPublic( uint32_t ip ) { return ip != 0 && !IsPrivate( ip ) && !IsCgnat( ip ) && !IsLinkLocal( ip ) && ( ip >> 28 ) < 0xE; }
inline bool IsPrivateStr( const std::string &s ) { uint32_t v; return ParseIPv4( s, v ) && IsPrivate( v ); }
inline bool IsCgnatStr( const std::string &s ) { uint32_t v; return ParseIPv4( s, v ) && IsCgnat( v ); }
inline bool IsPublicStr( const std::string &s ) { uint32_t v; return ParseIPv4( s, v ) && IsPublic( v ); }
}

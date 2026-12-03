// Which pieces of a file we (or a peer) have. Persisted as hex; validated when it comes from the network.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
namespace gl::social::core {
class PieceMap {
public:
	PieceMap( size_t n = 0 ) : n_( n ), b_( ( n + 7 ) / 8, 0 ) {}
	size_t size() const { return n_; }
	bool Has( size_t i ) const { return i < n_ && ( b_[i >> 3] >> ( i & 7 ) ) & 1; }
	void Set( size_t i ) { if ( i < n_ && !Has( i ) ) { b_[i >> 3] |= uint8_t( 1u << ( i & 7 ) ); count_++; } }
	size_t Count() const { return count_; }
	bool Complete() const { return count_ == n_; }
	void SetAll() { for ( size_t i = 0; i < n_; i++ ) Set( i ); }
	std::string ToHex() const { static const char *h = "0123456789abcdef"; std::string s; for ( uint8_t c : b_ ) { s += h[c >> 4]; s += h[c & 15]; } return s; }
	// false if the text has the wrong length, is not hex, or sets bits beyond the last piece
	static bool FromHex( const std::string &s, size_t n, PieceMap &out ) {
		if ( s.size() != ( ( n + 7 ) / 8 ) * 2 ) return false; PieceMap m( n );
		auto nib = []( char c ) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
		for ( size_t i = 0; i < m.b_.size(); i++ ) { int a = nib( s[2 * i] ), b = nib( s[2 * i + 1] ); if ( a < 0 || b < 0 ) return false; m.b_[i] = uint8_t( a << 4 | b ); }
		if ( n % 8 && ( m.b_.back() >> ( n % 8 ) ) != 0 ) return false;
		for ( size_t i = 0; i < n; i++ ) if ( m.Has( i ) ) m.count_++;
		out = m; return true;
	}
private:
	size_t n_ = 0, count_ = 0; std::vector<uint8_t> b_;
};
}

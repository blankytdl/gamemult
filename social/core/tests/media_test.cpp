#include "../media/jitter.h"
#include "../media/mediacrypto.h"
#include <cstdio>
#include <cstring>
using namespace gl::social::media;
static int g_pass = 0, g_fail = 0;
#define CHECK(x) do { if( x ) ++g_pass; else { ++g_fail; std::printf( "FAIL %s:%d  %s\n", __FILE__, __LINE__, #x ); } } while( 0 )
struct Pair { Sealer sa; Opener ob; Sealer sb; Opener oa; };
static bool MakePair( Pair &p ) {
	Ephemeral a, b; if( !NewEphemeral( a ) || !NewEphemeral( b ) ) return false; std::string as, ar, bs, br;
	if( !DeriveKeys( a.priv, b.pub, "call1", true, as, ar ) || !DeriveKeys( b.priv, a.pub, "call1", false, bs, br ) ) return false;
	return as == br && ar == bs && as != ar && p.sa.Init( as, 1 ) && p.ob.Init( br, 1 ) && p.sb.Init( bs, 2 ) && p.oa.Init( ar, 2 );
}
static std::string Seal( Sealer &s, uint32_t ts, const char *msg ) { std::string d; if( !s.Seal( MediaKind::Audio, ts, (const uint8_t *)msg, std::strlen( msg ), d ) ) d.clear(); return d; }
static OpenResult Open( Opener &o, const std::string &d, std::vector<uint8_t> &pl ) { Header h; return o.Open( (const uint8_t *)d.data(), d.size(), h, pl ); }
static void CryptoTests() {
	Pair p; CHECK( MakePair( p ) ); std::vector<uint8_t> pl;
	std::string d1 = Seal( p.sa, 10, "hello" ); CHECK( Open( p.ob, d1, pl ) == OpenResult::Ok && std::string( pl.begin(), pl.end() ) == "hello" );
	CHECK( Open( p.ob, d1, pl ) == OpenResult::Replay );                                 // exact replay
	std::string d2 = Seal( p.sa, 20, "second" ), d3 = Seal( p.sa, 30, "third" );
	CHECK( Open( p.ob, d3, pl ) == OpenResult::Ok ); CHECK( Open( p.ob, d2, pl ) == OpenResult::Ok );   // reordering inside the window is accepted
	CHECK( Open( p.ob, d2, pl ) == OpenResult::Replay && Open( p.ob, d3, pl ) == OpenResult::Replay );
	std::string bad = d1; bad[20] ^= 1; Pair q; MakePair( q ); CHECK( Open( q.ob, bad, pl ) == OpenResult::BadTag );   // tampered payload
	std::string h = Seal( q.sa, 1, "x" ); h[12] ^= 1; CHECK( Open( q.ob, h, pl ) == OpenResult::BadTag );                 // tampered header (AAD)
	std::string w = Seal( q.sa, 1, "x" ); CHECK( Open( q.oa, w, pl ) == OpenResult::WrongSender || Open( q.oa, w, pl ) == OpenResult::BadTag );   // wrong direction
	CHECK( Open( q.ob, std::string( 5, 'a' ), pl ) == OpenResult::Malformed ); CHECK( Open( q.ob, std::string( 2000, 'a' ), pl ) == OpenResult::Malformed );
	std::string v = Seal( q.sa, 1, "x" ); v[0] = 9; CHECK( Open( q.ob, v, pl ) == OpenResult::Malformed );
	Pair other; MakePair( other ); std::string foreign = Seal( other.sa, 1, "x" ); CHECK( Open( q.ob, foreign, pl ) == OpenResult::BadTag );   // a different call's key
	// too old: advance far, then replay an ancient packet
	Pair r; MakePair( r ); std::string first = Seal( r.sa, 0, "a" ); for( int i = 0; i < 300; ++i ) { std::string d = Seal( r.sa, i, "b" ); CHECK( Open( r.ob, d, pl ) == OpenResult::Ok ); }
	CHECK( Open( r.ob, first, pl ) == OpenResult::TooOld );
	// a huge jump forward, then something just behind it still works
	std::string skipped; for( int i = 0; i < 1000; ++i ) skipped = Seal( r.sa, i, "c" ); std::string nxt = Seal( r.sa, 1, "d" ); CHECK( Open( r.ob, nxt, pl ) == OpenResult::Ok && Open( r.ob, skipped, pl ) == OpenResult::Ok );
	// max size
	std::string big( kMaxDatagram, 'z' ), out; CHECK( !p.sa.Seal( MediaKind::Audio, 0, (const uint8_t *)big.data(), big.size(), out ) );
	// key agreement rejects bad inputs
	std::string a, b; CHECK( !DeriveKeys( std::string( 31, 'x' ), std::string( 32, 'y' ), "c", true, a, b ) ); CHECK( !DeriveKeys( std::string( 32, 'x' ), std::string( 32, '\0' ), "c", true, a, b ) );   // all-zero public key = low-order point
	CHECK( !DeriveKeys( std::string( 32, 'x' ), std::string( 32, 'y' ), "", true, a, b ) );
	// different call id -> different keys
	Ephemeral e1, e2; NewEphemeral( e1 ); NewEphemeral( e2 ); std::string k1, k2, k3, k4; DeriveKeys( e1.priv, e2.pub, "A", true, k1, k2 ); DeriveKeys( e1.priv, e2.pub, "B", true, k3, k4 ); CHECK( k1 != k3 );
	std::string raw; CHECK( FromHex( ToHex( e1.pub ), raw ) && raw == e1.pub ); CHECK( !FromHex( "zz", raw ) && !FromHex( "abc", raw ) );
}
static std::vector<uint8_t> F( int v ) { return { uint8_t( v ) }; }
static void JitterTests() {
	{ JitterBuffer j; std::vector<uint8_t> f;   // in order
		CHECK( j.Pop( f ) == JitterBuffer::Out::Wait ); for( int i = 0; i < 3; ++i ) j.Push( 100 + i, i * 20, i * 20, F( i ) );
		for( int i = 0; i < 3; ++i ) { CHECK( j.Pop( f ) == JitterBuffer::Out::Frame && f[0] == i ); } }
	{ JitterBuffer j; std::vector<uint8_t> f; j.Push( 1, 0, 0, F( 1 ) ); j.Push( 3, 40, 40, F( 3 ) ); j.Push( 2, 41, 20, F( 2 ) );   // reordered
		for( int i = 1; i <= 3; ++i ) { CHECK( j.Pop( f ) == JitterBuffer::Out::Frame && f[0] == i ); } }
	{ JitterBuffer j; std::vector<uint8_t> f; j.Push( 1, 0, 0, F( 1 ) ); j.Push( 1, 1, 0, F( 1 ) ); CHECK( j.Stats().duplicates == 1 );   // duplicate
		CHECK( j.Pop( f ) == JitterBuffer::Out::Wait ); j.Push( 2, 20, 20, F( 2 ) ); CHECK( j.Pop( f ) == JitterBuffer::Out::Frame ); j.Push( 1, 30, 0, F( 1 ) ); CHECK( j.Stats().late == 1 ); }
	{ JitterBuffer j; std::vector<uint8_t> f; j.Push( 1, 0, 0, F( 1 ) ); j.Push( 2, 20, 20, F( 2 ) ); j.Push( 4, 60, 60, F( 4 ) ); j.Push( 5, 80, 80, F( 5 ) );   // 3 is lost
		CHECK( j.Pop( f ) == JitterBuffer::Out::Frame ); CHECK( j.Pop( f ) == JitterBuffer::Out::Frame ); CHECK( j.Pop( f ) == JitterBuffer::Out::Lost && j.Stats().lost == 1 );
		CHECK( j.Pop( f ) == JitterBuffer::Out::Frame && f[0] == 4 ); }
	{ JitterBuffer::Config c; c.capacity = 8; JitterBuffer j( c ); for( int i = 0; i < 100; ++i ) j.Push( i, i * 20, i * 20, F( i ) ); CHECK( j.Stats().depthFrames <= 8 );   // bounded memory
		JitterBuffer k( c ); k.Push( 1, 0, 0, F( 1 ) ); k.Push( 1000000, 1, 20, F( 1 ) ); CHECK( k.Stats().overflowDropped == 1 ); }
	{ JitterBuffer j; std::vector<uint8_t> f; for( int i = 0; i < 4; ++i ) j.Push( i, i * 20, i * 20, F( i ) ); j.Reset(); CHECK( j.Pop( f ) == JitterBuffer::Out::Wait && j.Stats().resets == 1 );   // reset: no stale audio
		j.Push( 9000, 0, 0, F( 7 ) ); j.Push( 9001, 20, 20, F( 8 ) ); CHECK( j.Pop( f ) == JitterBuffer::Out::Frame && f[0] == 7 ); }
	{ JitterBuffer j; std::vector<uint8_t> f; for( int i = 0; i < 40; ++i ) { int64_t at = i * 20 + ( i % 2 ? 60 : 0 ); j.Push( i, at, i * 20, F( i ) ); } CHECK( j.Stats().targetFrames > 2 && j.Stats().targetFrames <= 12 ); }   // adapts, bounded
	{ JitterBuffer j; std::vector<uint8_t> f; j.Push( 1, 0, 0, F( 1 ) ); j.Push( 2, 20, 20, F( 2 ) ); j.Pop( f ); j.Pop( f ); int lost = 0; for( int i = 0; i < 40; ++i ) if( j.Pop( f ) == JitterBuffer::Out::Lost ) ++lost; CHECK( lost > 0 && lost <= 20 ); }   // starvation: conceal then wait
}
int main() { CryptoTests(); JitterTests(); std::printf( "media_test: %d passed, %d failed\n", g_pass, g_fail ); return g_fail ? 1 : 0; }

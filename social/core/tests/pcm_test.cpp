#include "../media/pcmconvert.h"
#include <cmath>
#include <cstdio>
#include <cstring>
using namespace gl::social::media;
static int g_pass = 0, g_fail = 0;
#define CHECK(x) do { if( x ) ++g_pass; else { ++g_fail; std::printf( "FAIL %s:%d  %s\n", __FILE__, __LINE__, #x ); } } while( 0 )
static double Rms( const std::vector<int16_t> &v, size_t from = 0 ) { double s = 0; size_t n = 0; for( size_t i = from; i < v.size(); ++i, ++n ) s += double( v[i] ) * v[i]; return n ? std::sqrt( s / n ) : 0; }
static std::vector<uint8_t> MakeTone( const PcmFormat &f, int frames, double hz, double amp = 0.5 ) {
	std::vector<uint8_t> b; for( int i = 0; i < frames; ++i ) { double v = amp * std::sin( 2 * M_PI * hz * i / f.rate ); for( int c = 0; c < f.channels; ++c ) { size_t at = b.size();
		if( f.fmt == SampleFmt::S16 ) { int16_t s = int16_t( v * 32767 ); b.resize( at + 2 ); std::memcpy( &b[at], &s, 2 ); } else if( f.fmt == SampleFmt::F32 ) { float s = (float)v; b.resize( at + 4 ); std::memcpy( &b[at], &s, 4 ); } else if( f.fmt == SampleFmt::S32 ) { int32_t s = int32_t( v * 2147483647.0 ); b.resize( at + 4 ); std::memcpy( &b[at], &s, 4 ); } else b.push_back( uint8_t( v * 127 + 128 ) ); } }
	return b;
}
int main() {
	for( SampleFmt fm : { SampleFmt::S16, SampleFmt::F32, SampleFmt::S32, SampleFmt::U8 } ) for( int rate : { 44100, 48000, 16000, 96000 } ) for( int ch : { 1, 2, 6 } ) {
		PcmFormat f{ rate, ch, fm }; ToVoice c; CHECK( c.Init( f ) ); std::vector<int16_t> out; auto in = MakeTone( f, rate, 440 );   // one second
		for( size_t off = 0; off < in.size(); off += 977 ) c.Feed( in.data() + off, std::min<size_t>( 977, in.size() - off ), out );   // odd chunk sizes: partial frames must be carried
		CHECK( out.size() > 47000 && out.size() < 48100 ); CHECK( Rms( out, 200 ) > 0.5 * 0.7071 * 32767 * 0.9 && Rms( out, 200 ) < 0.5 * 0.7071 * 32767 * 1.1 );
	}
	// round trip through the device format and back keeps the level
	PcmFormat dev{ 44100, 2, SampleFmt::F32 }; FromVoice fv; ToVoice tv; CHECK( fv.Init( dev ) && tv.Init( dev ) ); std::vector<int16_t> tone( 48000 ), back; for( size_t i = 0; i < tone.size(); ++i ) tone[i] = int16_t( 0.5 * 32767 * std::sin( 2 * M_PI * 300 * i / 48000.0 ) );
	std::vector<uint8_t> bytes; for( size_t o = 0; o < tone.size(); o += 960 ) fv.Feed( tone.data() + o, 960, bytes ); CHECK( bytes.size() / dev.bytesPerFrame() > 44000 && bytes.size() / dev.bytesPerFrame() < 44200 );
	tv.Feed( bytes.data(), bytes.size(), back ); CHECK( std::fabs( Rms( back, 300 ) - Rms( tone, 300 ) ) < 0.05 * Rms( tone, 300 ) );
	// bad formats refused, garbage floats do not poison the output
	ToVoice bad; CHECK( !bad.Init( { 0, 1, SampleFmt::S16 } ) && !bad.Init( { 48000, 0, SampleFmt::S16 } ) && !bad.Init( { 48000, 99, SampleFmt::S16 } ) ); std::vector<int16_t> o2; bad.Feed( (const uint8_t *)"abcd", 4, o2 ); CHECK( o2.empty() );
	PcmFormat ff{ 48000, 1, SampleFmt::F32 }; ToVoice cf; cf.Init( ff ); float nanv[4] = { NAN, INFINITY, -INFINITY, 5.0f }; std::vector<int16_t> o3; cf.Feed( (const uint8_t *)nanv, sizeof nanv, o3 ); for( auto s : o3 ) CHECK( s >= -32768 && s <= 32767 );
	std::printf( "pcm_test: %d passed, %d failed\n", g_pass, g_fail ); return g_fail ? 1 : 0;
}

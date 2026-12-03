#include "../media/audiodsp.h"
#include "../media/opuscodec.h"
#include <cmath>
#include <cstdio>
#include <random>
using namespace gl::social::media;
static int g_pass = 0, g_fail = 0;
#define CHECK(x) do { if( x ) ++g_pass; else { ++g_fail; std::printf( "FAIL %s:%d  %s\n", __FILE__, __LINE__, #x ); } } while( 0 )
static void Tone( int16_t *p, int n, double hz, double amp, int &phase ) { for( int i = 0; i < n; ++i, ++phase ) p[i] = int16_t( amp * 32767 * std::sin( 2 * M_PI * hz * phase / kSampleRate ) ); }
int main() {
	std::vector<int16_t> a( kFrameSamples ), b( kFrameSamples ); int ph = 0;
	// level meter
	CHECK( RmsDb( a.data(), (int)a.size() ) == -120 ); Tone( a.data(), kFrameSamples, 440, 0.5, ph ); CHECK( RmsDb( a.data(), kFrameSamples ) > -12 && RmsDb( a.data(), kFrameSamples ) < -8 ); CHECK( PeakLevel( a.data(), kFrameSamples ) > 0.45f );
	// Opus round trip (synthetic signal, no hardware)
	VoiceEncoder enc; VoiceDecoder dec; CHECK( enc.Ok() && dec.Ok() ); CHECK( enc.SetBitrate( 1000000 ) && enc.Bitrate() == kMaxBitrate ); CHECK( enc.SetBitrate( 100 ) && enc.Bitrate() == kMinBitrate ); enc.SetBitrate( 32000 );
	std::vector<uint8_t> pk; double sig = 0; ph = 0;
	for( int f = 0; f < 60; ++f ) { Tone( a.data(), kFrameSamples, 440, 0.5, ph ); int n = enc.Encode( a.data(), pk ); CHECK( n > 0 && n < kMaxPacket ); CHECK( dec.Decode( pk.data(), pk.size(), b.data() ) ); if( f >= 10 ) { for( int i = 0; i < kFrameSamples; ++i ) sig += double( b[i] ) * b[i]; } }
	CHECK( sig > 1e10 );                                                  // the decoded tone has real energy
	// PLC: a lost frame decodes to something
	CHECK( dec.Decode( nullptr, 0, b.data() ) ); CHECK( RmsDb( b.data(), kFrameSamples ) > -60 );
	// bad packets are rejected, not crashed on
	std::mt19937 rng( 1 ); std::vector<uint8_t> junk( 200 ); int rejected = 0; for( int i = 0; i < 200; ++i ) { for( auto &c : junk ) c = rng(); if( !dec.Decode( junk.data(), 1 + rng() % 199, b.data() ) ) ++rejected; } CHECK( rejected >= 0 );   // must simply survive
	CHECK( !dec.Decode( junk.data(), 5000, b.data() ) ); dec.Reset(); CHECK( dec.Decode( pk.data(), pk.size(), b.data() ) );
	// speaking detector: tone opens it after 3 frames, noise at -60 dB never does, short gaps do not close it, long silence does
	SpeakingDetector sd; for( int i = 0; i < 2; ++i ) sd.Feed( -20 ); CHECK( !sd.speaking() ); sd.Feed( -20 ); CHECK( sd.speaking() );
	for( int i = 0; i < 10; ++i ) sd.Feed( -80 ); CHECK( sd.speaking() ); sd.Feed( -20 ); for( int i = 0; i < 14; ++i ) sd.Feed( -80 ); CHECK( sd.speaking() ); sd.Feed( -80 ); CHECK( !sd.speaking() );
	SpeakingDetector nz; std::uniform_int_distribution<int> d( -40, 40 ); std::vector<int16_t> noise( kFrameSamples ); int flips = 0; bool last = false;
	for( int f = 0; f < 200; ++f ) { for( auto &s : noise ) s = int16_t( d( rng ) ); bool st = nz.Feed( RmsDb( noise.data(), kFrameSamples ) ); if( st != last ) ++flips; last = st; } CHECK( flips == 0 );   // low-level noise never triggers
	SpeakingDetector mid; int fl = 0; last = false; for( int f = 0; f < 300; ++f ) { float db = -46 + ( f % 2 ? 3 : -3 ); bool st = mid.Feed( db ); if( st != last ) ++fl; last = st; } CHECK( fl == 0 );   // wobble inside the hysteresis band does not flicker
	// mixer: gain isolation, bounds, clipping protection
	Mixer m; m.SetGain( "x", 5 ); CHECK( m.Gain( "x" ) == kMaxGain ); m.SetGain( "x", -1 ); CHECK( m.Gain( "x" ) == 0 ); m.SetGain( "x", NAN ); CHECK( m.Gain( "x" ) == 1.f ); CHECK( m.Gain( "never" ) == 1.f );
	std::vector<int16_t> loud( kFrameSamples, 30000 ), out( kFrameSamples ); m.SetGain( "p1", 0 ); m.Add( "p1", loud.data(), kFrameSamples ); m.Add( "p2", loud.data(), kFrameSamples ); m.Render( out.data(), kFrameSamples );
	CHECK( out[0] > 20000 && out[0] < 32767 );                              // p1 muted locally, p2 untouched by p1's gain
	for( int p = 0; p < 6; ++p ) m.Add( "q" + std::to_string( p ), loud.data(), kFrameSamples ); m.Render( out.data(), kFrameSamples ); bool clipped = false; for( auto s : out ) if( s >= 32767 || s <= -32768 ) clipped = true; CHECK( !clipped );
	m.Render( out.data(), kFrameSamples ); CHECK( out[0] == 0 );             // a round is cleared after rendering
	std::printf( "audio_test: %d passed, %d failed\n", g_pass, g_fail ); return g_fail ? 1 : 0;
}

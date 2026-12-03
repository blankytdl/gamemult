// AudioEnhancer: synthetic signals only (no audio device, nothing to listen to). WRITTEN IN WIP13, NOT YET RUN.
// The numeric limits below are the first guess of what "working" means (documented in audioenhance.h); if one fails, look at the stage before editing the limit,
// and then listen to real recordings: a passing synthetic test says nothing about how it sounds.
#include "../media/audioenhance.h"
#include <cmath>
#include <cstdio>
#include <vector>
using namespace gl::social::media;
static int g_pass = 0, g_fail = 0;
#define CHECK(x, ...) do { if ( x ) ++g_pass; else { ++g_fail; std::printf( "FAIL %s:%d  %s   ", __FILE__, __LINE__, #x ); std::printf( "" __VA_ARGS__ ); std::printf( "\n" ); } } while ( 0 )
static const int F = AudioEnhancer::kFrame;
struct Rng { uint32_t s = 12345; double next() { s = s * 1664525u + 1013904223u; return ( ( s >> 8 ) & 0xFFFF ) / 32768.0 - 1.0; } };   // uniform -1..1, deterministic
static double Rms( const std::vector<int16_t> &v, size_t from = 0, size_t to = (size_t)-1 ) { if ( to > v.size() ) to = v.size(); double s = 0; for ( size_t i = from; i < to; ++i ) s += (double)v[i] * v[i]; return to > from ? std::sqrt( s / ( to - from ) ) : 0; }
static int16_t Clip( double x ) { return (int16_t)std::lround( std::fmax( -32768.0, std::fmin( 32767.0, x ) ) ); }
static std::vector<int16_t> Sine( int n, double hz, double amp, double phase0 = 0 ) { std::vector<int16_t> v( n ); for ( int i = 0; i < n; ++i ) v[i] = Clip( amp * std::sin( phase0 + 2 * 3.14159265358979 * hz * i / 48000.0 ) ); return v; }
// speech-like far end: white noise through three one-pole low-passes (about 1 kHz), scaled to rms 2500. White noise would be the WRONG test signal: the echo canceller only models the voice band.
static std::vector<int16_t> VoiceBand( int n, uint32_t seed ) { Rng r; r.s = seed; double y1 = 0, y2 = 0, y3 = 0; std::vector<double> d( n ); double s2 = 0; for ( int i = 0; i < n; ++i ) { y1 += 0.2 * ( r.next() - y1 ); y2 += 0.2 * ( y1 - y2 ); y3 += 0.2 * ( y2 - y3 ); d[i] = y3; s2 += y3 * y3; } double g = 2500.0 / std::sqrt( s2 / n ); std::vector<int16_t> v( n ); for ( int i = 0; i < n; ++i ) v[i] = Clip( d[i] * g ); return v; }
static std::vector<int16_t> Noise( int n, double amp, uint32_t seed ) { Rng r; r.s = seed; std::vector<int16_t> v( n ); for ( int i = 0; i < n; ++i ) v[i] = Clip( amp * r.next() ); return v; }
// runs the enhancer over `in` frame by frame (a trailing partial frame is dropped); `ref` (if given) is fed before each mic frame like the audio worker does
static std::vector<int16_t> Run( AudioEnhancer &e, std::vector<int16_t> in, const std::vector<int16_t> *ref = nullptr ) {
	std::vector<int16_t> out; for ( size_t o = 0; o + F <= in.size(); o += F ) { if ( ref ) e.FeedReference( ref->data() + o ); std::vector<int16_t> fr( in.begin() + (long)o, in.begin() + (long)o + F ); e.Process( fr.data() ); out.insert( out.end(), fr.begin(), fr.end() ); } return out;
}
int main() {
	// ---- configuration
	{ EnhanceConfig c; CHECK( !c.active() && !c.echoActive(), "all off by default" ); c.echoCancel = true; CHECK( c.active() && c.echoActive(), "echo on" ); c.lowCpu = true; CHECK( !c.echoActive() && !c.active(), "low CPU switches echo cancellation off" ); c.noiseSuppression = true; CHECK( c.active(), "noise suppression still runs in low CPU mode" ); EnhanceConfig d = c; CHECK( c == d && !( c != d ), "equality" ); }
	// ---- nothing active: samples are not touched
	{ AudioEnhancer e; auto in = Noise( F * 10, 5000, 1 ); auto out = Run( e, in ); CHECK( out == in, "no stage active: bit-identical" ); EnhanceConfig c; c.echoCancel = true; c.lowCpu = true; e.Configure( c ); auto out2 = Run( e, in ); CHECK( out2 == in, "echo cancellation + low CPU = nothing runs" ); CHECK( e.AgcGainDb() == 0.f && e.NoiseFloorDb() <= -119.f, "no stage: no gain, no floor" ); }
	// ---- noise suppression: steady low noise is reduced, speech-level sound passes
	{ AudioEnhancer e; EnhanceConfig c; c.noiseSuppression = true; e.Configure( c ); auto noise = Noise( 48000 * 2, 100, 7 ); auto out = Run( e, noise ); size_t a = 48000, b = out.size();
	  double rin = Rms( noise, a, b ), rout = Rms( out, a, b ); CHECK( rout < 0.6 * rin, "steady noise reduced: in %.1f out %.1f", rin, rout ); CHECK( e.NoiseFloorDb() < -40.f && e.NoiseFloorDb() > -80.f, "floor estimate %.1f dBFS is plausible for rms ~58", e.NoiseFloorDb() );
	  auto burst = Sine( 24000, 220, 8000 ); auto ob = Run( e, burst ); double ri = Rms( burst, 4800 ), ro = Rms( ob, 4800 ); CHECK( ro > 0.9 * ri, "speech-level tone passes: in %.0f out %.0f", ri, ro );
	  auto hum = Sine( 48000, 20, 6000 ); AudioEnhancer h; h.Configure( c ); auto oh = Run( h, hum ); CHECK( Rms( oh, 24000 ) < 0.5 * Rms( hum, 24000 ), "20 Hz rumble is high-passed (in %.0f out %.0f)", Rms( hum, 24000 ), Rms( oh, 24000 ) ); }
	// ---- AGC: quiet speech comes up (slowly, to the limit), loud speech comes down fast, nothing clips
	{ AudioEnhancer e; EnhanceConfig c; c.agc = true; e.Configure( c ); auto quiet = Sine( 48000 * 8, 440, 1500 ); auto out = Run( e, quiet ); double ri = Rms( quiet, 48000 * 6 ), ro = Rms( out, 48000 * 6 );
	  CHECK( ro > 2.0 * ri, "quiet input raised by more than 6 dB: in %.0f out %.0f", ri, ro ); CHECK( e.AgcGainDb() > 6.f && e.AgcGainDb() <= 12.1f, "gain %.1f dB stays within the +12 dB limit", e.AgcGainDb() );
	  AudioEnhancer l; l.Configure( c ); auto loud = Sine( 48000 * 2, 440, 30000 ); auto ol = Run( l, loud ); int16_t peak = 0; for ( size_t i = 48000; i < ol.size(); ++i ) peak = (int16_t)std::max<int>( peak, std::abs( (int)ol[i] ) ); CHECK( l.AgcGainDb() < -4.f, "loud input pulls the gain down (%.1f dB)", l.AgcGainDb() ); CHECK( peak < 31000, "soft limiter keeps the peak below full scale (%d)", (int)peak );
	  AudioEnhancer s; s.Configure( c ); auto silence = std::vector<int16_t>( 48000 * 3, 0 ); auto os = Run( s, silence ); CHECK( Rms( os ) == 0.0 && std::fabs( s.AgcGainDb() ) < 0.1f, "silence is not amplified" );
	  AudioEnhancer n; n.Configure( c ); auto hiss = Noise( 48000 * 4, 60, 3 ); auto on = Run( n, hiss ); CHECK( Rms( on, 48000 * 2 ) < 3.0 * Rms( hiss, 48000 * 2 ), "very quiet hiss is not pumped up by more than 9 dB (in %.1f out %.1f)", Rms( hiss, 48000 * 2 ), Rms( on, 48000 * 2 ) ); }
	// ---- echo cancellation: the microphone hears the far end 80 ms later at 0.4 gain
	{ const int frames = 500, delay = 3840; std::vector<int16_t> far = VoiceBand( frames * F, 99 ), mic( (size_t)frames * F, 0 ); for ( size_t i = (size_t)delay; i < mic.size(); ++i ) mic[i] = Clip( 0.4 * far[i - delay] );
	  AudioEnhancer e; EnhanceConfig c; c.echoCancel = true; e.Configure( c ); CHECK( e.echoConverging(), "starts in the converging state" ); auto out = Run( e, mic, &far );
	  size_t a = out.size() - 100 * F; double erle = 10.0 * std::log10( ( Rms( mic, a ) * Rms( mic, a ) + 1e-9 ) / ( Rms( out, a ) * Rms( out, a ) + 1e-9 ) ); CHECK( erle > 12.0, "echo return loss enhancement %.1f dB after 10 s", erle ); CHECK( !e.echoConverging(), "no longer converging" );
	  // the first frames, before any reference history exists, must be passed through unchanged
	  { bool same = true; for ( int j = 0; j < F - 5; ++j ) if ( out[(size_t)j + 5] != mic[(size_t)j] ) same = false; CHECK( same && out[0] == 0 && out[4] == 0, "first frame: only the fixed 5 sample delay (no reference history yet)" ); }
	  // near-end speech on top of the echo: it must survive (double-talk freeze), not be cancelled with the echo
	  const int more = 60; std::vector<int16_t> far2, mic2( (size_t)more * F ); far2 = VoiceBand( more * F, 5 ); auto near = Sine( more * F, 300, 9000 );
	  std::vector<int16_t> farAll = far; farAll.insert( farAll.end(), far2.begin(), far2.end() ); for ( size_t i = 0; i < mic2.size(); ++i ) { size_t g = far.size() + i; mic2[i] = Clip( 0.4 * farAll[g - delay] + near[i] ); }
	  std::vector<int16_t> o2; for ( int f = 0; f < more; ++f ) { e.FeedReference( far2.data() + (size_t)f * F ); std::vector<int16_t> fr( mic2.begin() + (long)f * F, mic2.begin() + (long)( f + 1 ) * F ); e.Process( fr.data() ); o2.insert( o2.end(), fr.begin(), fr.end() ); }
	  CHECK( Rms( o2, 10 * F ) > 0.6 * Rms( near, 10 * F ), "near-end speech survives double talk: near %.0f out %.0f", Rms( near, 10 * F ), Rms( o2, 10 * F ) ); }
	// ---- the echo canceller does not invent a signal from silence, and recovers from garbage
	{ AudioEnhancer e; EnhanceConfig c; c.echoCancel = true; c.noiseSuppression = true; c.agc = true; e.Configure( c ); std::vector<int16_t> z( F * 50, 0 ); auto out = Run( e, z, &z ); CHECK( Rms( out ) == 0.0, "silence in, silence out" );
	  std::vector<int16_t> fs( F * 100, 32767 ), ms( F * 100, -32768 ); for ( size_t i = 0; i < fs.size(); i += 7 ) fs[i] = -32768; auto o2 = Run( e, ms, &fs ); bool ok = o2.size() == ms.size(); CHECK( ok, "full-scale extremes: runs to the end without a crash or a size change" ); }
	// ---- Reset forgets what was learned, Configure keeps stages that stay on
	{ AudioEnhancer e; EnhanceConfig c; c.agc = true; e.Configure( c ); Run( e, Sine( 48000 * 6, 440, 1500 ) ); float g = e.AgcGainDb(); CHECK( g > 3.f, "gain rose (%.1f)", g ); EnhanceConfig c2 = c; c2.noiseSuppression = true; e.Configure( c2 ); CHECK( std::fabs( e.AgcGainDb() - g ) < 0.01f, "turning another stage on does not reset AGC" ); e.Reset(); CHECK( std::fabs( e.AgcGainDb() ) < 0.01f, "Reset returns the gain to 0 dB" ); CHECK( e.config().agc && e.config().noiseSuppression, "Reset keeps the configuration" ); }
	std::printf( "audioenhance_test: %d checks, %d failed\n", g_pass + g_fail, g_fail ); return g_fail ? 1 : 0;
}

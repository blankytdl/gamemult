#include "audiodsp.h"
#include <algorithm>
#include <cmath>
namespace gl::social::media {
float RmsDb( const int16_t *p, int n ) { if( !p || n <= 0 ) return -120; double s = 0; for( int i = 0; i < n; ++i ) s += double( p[i] ) * p[i]; double rms = std::sqrt( s / n ) / 32768.0; return rms < 1e-6 ? -120.f : float( 20.0 * std::log10( rms ) ); }
float PeakLevel( const int16_t *p, int n ) { int m = 0; for( int i = 0; i < n; ++i ) m = std::max( m, std::abs( (int)p[i] ) ); return std::min( 1.0f, m / 32767.0f ); }
bool SpeakingDetector::Feed( float db ) {
	if( !on_ ) { if( db > c_.openDb ) { if( ++above_ >= c_.openFrames ) { on_ = true; below_ = 0; above_ = 0; } } else above_ = 0; }
	else { if( db < c_.closeDb ) { if( ++below_ >= c_.holdFrames ) { on_ = false; below_ = 0; above_ = 0; } } else below_ = 0; }
	return on_;
}
void Mixer::SetGain( const std::string &peer, float g ) { gain_[peer] = std::isfinite( g ) ? std::clamp( g, 0.f, kMaxGain ) : 1.f; }
float Mixer::Gain( const std::string &peer ) const { auto it = gain_.find( peer ); return it == gain_.end() ? 1.f : it->second; }
void Mixer::Add( const std::string &peer, const int16_t *pcm, int n ) { if( !pcm || n <= 0 ) return; n = std::min( n, kMixMax ); float g = Gain( peer ); for( int i = 0; i < n; ++i ) acc_[i] += pcm[i] * g; ++peers_; }
void Mixer::Render( int16_t *out, int n ) {
	n = std::min( n, kMixMax ); float head = peers_ > 1 ? 1.0f / std::sqrt( (float)peers_ ) : 1.0f;
	for( int i = 0; i < n; ++i ) { float v = acc_[i] * head / 32768.0f; float a = std::fabs( v ); if( a > 0.8f ) v = ( v < 0 ? -1.f : 1.f ) * ( 0.8f + 0.15f * std::tanh( ( a - 0.8f ) / 0.15f ) ); out[i] = int16_t( std::lrintf( v * 32767.0f ) ); acc_[i] = 0; }
	for( int i = n; i < kMixMax; ++i ) acc_[i] = 0; peers_ = 0;
}
}

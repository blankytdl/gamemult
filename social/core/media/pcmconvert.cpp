#include "pcmconvert.h"
#include <algorithm>
#include <cmath>
#include <cstring>
namespace gl::social::media {
static double Sample( const uint8_t *p, SampleFmt f ) {
	switch( f ) { case SampleFmt::U8: return ( double( *p ) - 128.0 ) / 128.0; case SampleFmt::S16: { int16_t v; std::memcpy( &v, p, 2 ); return v / 32768.0; } case SampleFmt::S32: { int32_t v; std::memcpy( &v, p, 4 ); return v / 2147483648.0; } default: { float v; std::memcpy( &v, p, 4 ); return std::isfinite( v ) ? std::clamp( (double)v, -1.0, 1.0 ) : 0.0; } }
}
static void Put( std::vector<uint8_t> &o, double v, SampleFmt f ) {
	v = std::clamp( v, -1.0, 1.0 ); size_t at = o.size();
	switch( f ) { case SampleFmt::U8: o.push_back( uint8_t( std::lround( v * 127.0 ) + 128 ) ); break; case SampleFmt::S16: { int16_t s = int16_t( std::lround( v * 32767.0 ) ); o.resize( at + 2 ); std::memcpy( &o[at], &s, 2 ); break; }
		case SampleFmt::S32: { int32_t s = int32_t( std::llround( v * 2147483647.0 ) ); o.resize( at + 4 ); std::memcpy( &o[at], &s, 4 ); break; } default: { float s = float( v ); o.resize( at + 4 ); std::memcpy( &o[at], &s, 4 ); } }
}
bool ToVoice::Init( const PcmFormat &in ) { ok_ = in.valid(); in_ = in; Reset(); return ok_; }
void ToVoice::Reset() { carry_.clear(); pos_ = 0; last_ = 0; }
void ToVoice::Feed( const uint8_t *d, size_t n, std::vector<int16_t> &out ) {
	if( !ok_ || !d ) return; carry_.insert( carry_.end(), d, d + n ); size_t bpf = in_.bytesPerFrame(), frames = carry_.size() / bpf; size_t bps = bpf / in_.channels; double step = double( in_.rate ) / 48000.0;
	std::vector<double> mono( frames ); for( size_t i = 0; i < frames; ++i ) { double s = 0; for( int c = 0; c < in_.channels; ++c ) s += Sample( &carry_[i * bpf + c * bps], in_.fmt ); mono[i] = s / in_.channels; }
	// pos_ is the fractional input position (relative to the first frame of this buffer; -1 means "between the previous buffer's last frame and this one's first")
	while( true ) { double ip = pos_; long i0 = (long)std::floor( ip ); if( i0 + 1 >= (long)frames ) break; double a = i0 < 0 ? last_ : mono[i0], b = mono[i0 + 1], fr = ip - i0; out.push_back( int16_t( std::lround( std::clamp( a + ( b - a ) * fr, -1.0, 1.0 ) * 32767.0 ) ) ); pos_ += step; }
	if( frames ) { last_ = mono[frames - 1]; pos_ -= double( frames ); }
	carry_.erase( carry_.begin(), carry_.begin() + frames * bpf );
}
bool FromVoice::Init( const PcmFormat &o ) { ok_ = o.valid(); out_ = o; Reset(); return ok_; }
void FromVoice::Reset() { pos_ = 0; last_ = 0; }
void FromVoice::Feed( const int16_t *pcm, size_t n, std::vector<uint8_t> &out ) {
	if( !ok_ || !pcm || !n ) return; double step = 48000.0 / double( out_.rate );
	while( true ) { long i0 = (long)std::floor( pos_ ); if( i0 + 1 >= (long)n ) break; double a = i0 < 0 ? last_ : pcm[i0] / 32768.0, b = pcm[i0 + 1] / 32768.0, v = a + ( b - a ) * ( pos_ - i0 ); for( int c = 0; c < out_.channels; ++c ) Put( out, v, out_.fmt ); pos_ += step; }
	last_ = pcm[n - 1] / 32768.0; pos_ -= double( n );
}
}

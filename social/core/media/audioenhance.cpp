#include "audioenhance.h"
#include <algorithm>
#include <cmath>
#include <cstring>
namespace gl::social::media {
namespace {
// Steady-noise tracker: drops quickly to a quieter level, creeps up slowly, and does not creep while the block is clearly louder
// than the floor (speech must not raise the floor).
void TrackFloor( float &nf, float rms, const EnhanceTuning &t ) {
	if ( rms < nf ) nf = ( 1.f - t.floorFall ) * nf + t.floorFall * rms;
	else if ( rms < nf * t.floorSpeech ) nf *= t.floorCreep;
	nf = std::min( 0.05f, std::max( 3e-5f, nf ) );
}
float ToDb( float lin ) { return lin < 1e-6f ? -120.f : 20.f * std::log10( lin ); }
float Dot( const float *a, const float *b, int n ) { float s = 0.f; for ( int i = 0; i < n; ++i ) s += a[i] * b[i]; return s; }
}
AudioEnhancer::AudioEnhancer() { w_.assign( kTaps, 0.f ); ref_.reserve( 16384 + kDecFrame ); }
void AudioEnhancer::Configure( const EnhanceConfig &c ) {
	const bool freshEcho = c.echoActive() && !cfg_.echoActive(), freshNs = c.noiseSuppression && !cfg_.noiseSuppression, freshAgc = c.agc && !cfg_.agc;
	cfg_ = c;
	if ( freshEcho ) { w_.assign( kTaps, 0.f ); for ( float &t : tail_ ) t = 0.f; ref_.clear(); refBase_ = refPos_ = micPos_ = offset_ = 0; synced_ = false; aecBlocks_ = 0; yPrev_ = 0.f; resGain_ = 1.f; refDec_.Clear(); micDec_.Clear(); }
	if ( freshNs ) { hpX_ = hpY_ = 0.f; nf_ = 0.003f; nsGain_ = 1.f; hold_ = 0; }
	if ( freshAgc ) { agcNf_ = 0.003f; agcEnv_ = 0.f; agcGain_ = 1.f; }
}
void AudioEnhancer::Reset() { EnhanceConfig c = cfg_; cfg_ = EnhanceConfig(); Configure( c ); }
float AudioEnhancer::AgcGainDb() const { return cfg_.agc ? ToDb( agcGain_ ) : 0.f; }
float AudioEnhancer::NoiseFloorDb() const { return cfg_.noiseSuppression ? ToDb( nf_ ) : ( cfg_.agc ? ToDb( agcNf_ ) : -120.f ); }

// 48 kHz -> 16 kHz with a 5 tap triangular low-pass [1 2 3 2 1] / 9 (the same filter for microphone and reference, so they stay aligned)
void AudioEnhancer::Decim::Run( const float *in, float *out ) {
	float tmp[4 + kFrame];
	std::memcpy( tmp, hist, sizeof hist ); std::memcpy( tmp + 4, in, sizeof( float ) * kFrame );
	for ( int k = 0; k < kDecFrame; ++k ) { const float *t = tmp + 3 * k; out[k] = ( t[0] + 2.f * t[1] + 3.f * t[2] + 2.f * t[3] + t[4] ) * ( 1.f / 9.f ); }
	std::memcpy( hist, tmp + kFrame, sizeof hist );
}

void AudioEnhancer::FeedReference( const int16_t *pcm ) {
	if ( !cfg_.echoActive() || !pcm ) return;
	float f[kFrame], d[kDecFrame];
	for ( int i = 0; i < kFrame; ++i ) f[i] = pcm[i] * ( 1.f / 32768.f );
	refDec_.Run( f, d );
	ref_.insert( ref_.end(), d, d + kDecFrame ); refPos_ += kDecFrame;
	// bounded memory: keep the newest 8192 samples (the filter needs at most about 5000 of them)
	if ( ref_.size() > 16384 ) { const size_t drop = ref_.size() - 8192; ref_.erase( ref_.begin(), ref_.begin() + (std::ptrdiff_t)drop ); refBase_ += (int64_t)drop; }
}

void AudioEnhancer::Process( int16_t *pcm ) {
	if ( !pcm || !cfg_.active() ) return;
	float x[kFrame];
	for ( int i = 0; i < kFrame; ++i ) x[i] = pcm[i] * ( 1.f / 32768.f );
	if ( cfg_.echoActive() ) EchoStage( x );
	if ( cfg_.noiseSuppression ) NoiseStage( x );
	if ( cfg_.agc ) AgcStage( x );
	for ( int i = 0; i < kFrame; ++i ) { float v = std::min( 1.f, std::max( -1.f, x[i] ) ); pcm[i] = (int16_t)std::lrintf( v * 32767.f ); }
}

void AudioEnhancer::NoiseStage( float *x ) {
	constexpr int B = 96;                    // 2 ms blocks: kFrame / B == 10
	const float a = tune_.nsHighpass;        // one-pole high-pass, about 80 Hz at 48 kHz by default
	for ( int i = 0; i < kFrame; ++i ) { const float y = a * ( hpY_ + x[i] - hpX_ ); hpX_ = x[i]; hpY_ = y; x[i] = y; }
	for ( int b = 0; b < kFrame; b += B ) {
		float *p = x + b; double s = 0; for ( int i = 0; i < B; ++i ) s += (double)p[i] * p[i];
		const float rms = std::sqrt( (float)( s / B ) );
		TrackFloor( nf_, rms, tune_ );
		const float thr = nf_ * tune_.nsThreshold;   // about +8 dB above the steady noise by default
		float target = 1.f;
		if ( rms >= thr ) hold_ = tune_.nsHoldBlocks;   // hang time so word endings are not chopped
		else if ( hold_ > 0 ) --hold_;
		else target = std::max( tune_.nsMinGain, rms / thr );   // 2:1 downward expander
		const float g0 = nsGain_; nsGain_ += ( target > nsGain_ ? tune_.nsAttack : tune_.nsRelease ) * ( target - nsGain_ );
		for ( int i = 0; i < B; ++i ) p[i] *= g0 + ( nsGain_ - g0 ) * (float)( i + 1 ) / (float)B;
	}
}

void AudioEnhancer::AgcStage( float *x ) {
	constexpr int B = 480;                   // 10 ms blocks
	for ( int b = 0; b < kFrame; b += B ) {
		float *p = x + b; double s = 0; for ( int i = 0; i < B; ++i ) s += (double)p[i] * p[i];
		const float rms = std::sqrt( (float)( s / B ) );
		if ( !cfg_.noiseSuppression ) TrackFloor( agcNf_, rms, tune_ );
		const float floorUsed = cfg_.noiseSuppression ? nf_ : agcNf_;
		const bool speech = rms > std::max( floorUsed * 3.f, tune_.agcSpeechMin );
		const float g0 = agcGain_;
		if ( speech ) {
			agcEnv_ += 0.3f * ( rms - agcEnv_ );
			const float want = std::min( tune_.agcMaxGain, std::max( tune_.agcMinGain, tune_.agcTarget / std::max( agcEnv_, 1e-4f ) ) );
			agcGain_ += ( want < agcGain_ ? tune_.agcDown : tune_.agcUp ) * ( want - agcGain_ );                       // down fast, up slowly
		}
		for ( int i = 0; i < B; ++i ) {
			float v = p[i] * ( g0 + ( agcGain_ - g0 ) * (float)( i + 1 ) / (float)B ); const float m = std::fabs( v );
			if ( m > tune_.limiterKnee ) v = std::copysign( tune_.limiterKnee + 0.1f * std::tanh( ( m - tune_.limiterKnee ) / 0.1f ), v );
			p[i] = v;
		}
	}
}

// Subtracts the 16 kHz echo estimate from the 48 kHz microphone, TIME-ALIGNED. Decimated sample k is the filtered input around input time 3k-2 (the 5 tap filter is centred
// two samples back), so y16[k] describes time 3k-2, not 3k. To put every estimate at its true time the microphone output is delayed by kEchoLag samples: output sample j is
// input time t = j-5, and its estimate is interpolated between the two y16 values that surround t. The last 5 input samples are kept for the next frame.
void AudioEnhancer::EchoOut( float *x, const float *y16 ) {
	float o[kFrame];
	for ( int j = 0; j < kFrame; ++j ) {
		const int t = j - kEchoLag; const float s = t < 0 ? tail_[kEchoLag + t] : x[t]; float est = 0.f;
		if ( y16 ) { const int k = ( t + 5 ) / 3 - 1, r = ( t + 5 ) % 3; const float a = k < 0 ? yPrev_ : y16[k], b = y16[k + 1]; est = a + ( b - a ) * (float)r / 3.f; }
		o[j] = s - est;
	}
	for ( int i = 0; i < kEchoLag; ++i ) tail_[i] = x[kFrame - kEchoLag + i];
	std::memcpy( x, o, sizeof o ); if ( y16 ) yPrev_ = y16[kDecFrame - 1];
}
// Block NLMS at 16 kHz. Mic sample m (decimated) is paired with reference sample (m + offset_) as "lag 0"; the filter covers lags 0..kTaps-1.
// The pairing is fixed by sample counters, not by wall-clock arrival times, so burst timing of the audio callbacks does not blur it.
void AudioEnhancer::EchoStage( float *x ) {
	if ( (int)w_.size() != kTaps ) w_.assign( kTaps, 0.f );
	float m16[kDecFrame]; micDec_.Run( x, m16 );
	int64_t eEnd = micPos_ + kDecFrame - 1 + offset_;
	if ( !synced_ || eEnd > refPos_ - 1 || refPos_ - 1 - eEnd > kTaps + kTaps / 4 ) { offset_ = ( refPos_ - 1 ) - ( micPos_ + kDecFrame - 1 ); synced_ = true; eEnd = refPos_ - 1; }
	const int64_t eStart = eEnd - ( kDecFrame - 1 ), first = eStart - ( kTaps - 1 );
	micPos_ += kDecFrame;
	if ( first < refBase_ ) { EchoOut( x, nullptr ); return; }   // not enough reference history yet: the microphone passes through (only the fixed 0.1 ms delay)
	auto at = [&]( int64_t i ) -> const float * { return ref_.data() + ( i - refBase_ ); };

	float refMax = 0.f; { const float *r = at( first ); const int n = (int)( eEnd - first + 1 ); for ( int i = 0; i < n; ++i ) refMax = std::max( refMax, std::fabs( r[i] ) ); }
	float micMax = 0.f; for ( int k = 0; k < kDecFrame; ++k ) micMax = std::max( micMax, std::fabs( m16[k] ) );
	const bool farActive = refMax > tune_.aecFarActive;                 // about -50 dBFS peak: the other side is really talking
	const bool doubleTalk = micMax > tune_.aecGeigel * refMax;         // Geigel: the microphone is louder than an echo could be, so somebody here is talking
	const bool adapt = farActive && !doubleTalk;

	float y16[kDecFrame], e16[kDecFrame]; double se = 0, sm = 0;
	for ( int k = 0; k < kDecFrame; ++k ) {
		const float y = std::min( 1.f, std::max( -1.f, Dot( w_.data(), at( eStart + k - ( kTaps - 1 ) ), kTaps ) ) );
		y16[k] = y; e16[k] = m16[k] - y; se += (double)e16[k] * e16[k]; sm += (double)m16[k] * m16[k];
	}
	// safety: a diverged or non-finite filter is thrown away rather than allowed to make the call worse
	if ( !std::isfinite( se ) || ( farActive && se > 4.0 * sm + 1e-6 ) ) { std::fill( w_.begin(), w_.end(), 0.f ); aecBlocks_ = 0; yPrev_ = 0.f; EchoOut( x, nullptr ); return; }
	if ( adapt ) {
		const float mu = tune_.aecStep, eps = 1.0f;
		float E = Dot( at( eStart - ( kTaps - 1 ) ), at( eStart - ( kTaps - 1 ) ), kTaps );
		for ( int k = 0; k < kDecFrame; ++k ) {
			const int64_t n = eStart + k; const float *p = at( n - ( kTaps - 1 ) );
			const float g = mu * e16[k] / ( E + eps ); float *w = w_.data(); for ( int i = 0; i < kTaps; ++i ) w[i] += g * p[i];
			if ( k + 1 < kDecFrame ) { const float xn = *at( n + 1 ), xo = *at( n - ( kTaps - 1 ) ); E = std::max( 0.f, E + xn * xn - xo * xo ); }
		}
		if ( aecBlocks_ < 1000 ) ++aecBlocks_;
	}
	EchoOut( x, y16 );
	// mild residual suppression, only while the far end talks, nobody here does, and the filter is still removing less than 10 dB
	const bool weak = sm > 1e-9 && sm / ( se + 1e-12 ) < std::pow( 10.0, tune_.aecWeakErleDb / 10.0 );
	const float target = ( farActive && !doubleTalk && weak ) ? tune_.aecResidualGain : 1.f;
	const float g0 = resGain_; resGain_ += 0.4f * ( target - resGain_ );
	for ( int i = 0; i < kFrame; ++i ) x[i] *= g0 + ( resGain_ - g0 ) * (float)( i + 1 ) / (float)kFrame;
}
}

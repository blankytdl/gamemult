// Optional microphone enhancement (WIP13): light noise suppression, acoustic echo cancellation against the REAL speaker signal, and
// automatic gain control. Qt-free, no hardware, one thread only (the audio worker thread that owns both the microphone and the speaker).
//
// Honest scope - read before relying on it:
//   * Noise suppression is a time-domain filter (80 Hz high-pass + adaptive-floor downward expander). It lowers STEADY noise between words
//     (fans, hiss, rumble). It does not remove noise while you speak and it is not a neural denoiser.
//   * Echo cancellation is a 128 ms NLMS adaptive filter running at 16 kHz with a double-talk freeze and a mild residual suppressor. It needs
//     the signal that is really sent to the speaker (FeedReference). It cancels the VOICE BAND only (the filter runs at 16 kHz and the estimate is rebuilt
//     by interpolation, so echo above roughly 4 to 5 kHz is not removed). It cannot remove echo from a path longer than 128 ms, and it needs a few
//     seconds of far-end speech to converge. While it runs the microphone is delayed by 0.1 ms. Headphones are still the best fix for echo.
//   * AGC is a slow level follower (target about -20 dBFS, +12 dB / -6 dB limits) with a soft limiter. It adapts only while you speak.
//   * Low-CPU mode switches echo cancellation off (the only costly stage); the other two stay (they are a few multiplications per sample).
// Everything is off by default. With no stage active Process() does not touch the samples.
// Written without a compiler run beyond a syntax check: it has NOT been unit tested or listened to (see docs/WIP13-HANDOFF.md).
#pragma once
#include <cstdint>
#include <vector>
namespace gl::social::media {
struct EnhanceConfig {
	bool noiseSuppression = false, echoCancel = false, agc = false, lowCpu = false;
	bool operator==( const EnhanceConfig &o ) const { return noiseSuppression == o.noiseSuppression && echoCancel == o.echoCancel && agc == o.agc && lowCpu == o.lowCpu; }
	bool operator!=( const EnhanceConfig &o ) const { return !( *this == o ); }
	bool echoActive() const { return echoCancel && !lowCpu; }
	bool active() const { return noiseSuppression || agc || echoActive(); }
};
class AudioEnhancer {
public:
	static constexpr int kFrame = 960;            // 20 ms at 48 kHz mono (same as the voice engine)
	static constexpr int kDecFrame = kFrame / 3;  // the echo canceller works at 16 kHz
	static constexpr int kTaps = 2048;            // 128 ms at 16 kHz
	static constexpr int kEchoLag = 5;            // the echo path delays the microphone by 5 samples (0.1 ms) so the 5 tap decimator can be time-aligned with the 48 kHz signal
	AudioEnhancer();
	void Configure( const EnhanceConfig &c );     // a stage that was just turned on starts from a clean state
	EnhanceConfig config() const { return cfg_; }
	void Reset();                                 // forget everything learned (device change, call start)
	void FeedReference( const int16_t *pcm );     // kFrame samples that are about to be played on the speaker (call for every frame, also silence)
	void Process( int16_t *pcm );                 // kFrame microphone samples, in place
	float AgcGainDb() const;                      // current AGC gain, 0 when off
	float NoiseFloorDb() const;                   // estimated steady noise level in dBFS, -120 when unknown
	bool echoConverging() const { return aecBlocks_ < 150; }   // true for roughly the first 3 s of far-end speech
private:
	struct Decim { float hist[4] = { 0, 0, 0, 0 }; void Run( const float *in48, float *out16 ); void Clear() { for ( float &h : hist ) h = 0; } };
	void NoiseStage( float *x );
	void AgcStage( float *x );
	void EchoStage( float *x ); void EchoOut( float *x, const float *y16 );   // y16 == nullptr: no estimate yet, only the fixed delay
	EnhanceConfig cfg_;
	// noise suppression
	float hpX_ = 0, hpY_ = 0, nf_ = 0.003f, nsGain_ = 1.f; int hold_ = 0;
	// agc
	float agcNf_ = 0.003f, agcEnv_ = 0.f, agcGain_ = 1.f;
	// echo cancellation
	Decim refDec_, micDec_;
	std::vector<float> ref_, w_; int64_t refBase_ = 0, refPos_ = 0, micPos_ = 0, offset_ = 0; bool synced_ = false; int aecBlocks_ = 0;
	float yPrev_ = 0, resGain_ = 1.f, tail_[kEchoLag] = { 0, 0, 0, 0, 0 };
};
}

// Hardware-free audio helpers: input level meter, speaking detector with hysteresis, and a bounded multi-peer mixer with per-peer gain.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>
namespace gl::social::media {
float RmsDb( const int16_t *pcm, int n );                 // dBFS of a frame; silence returns -120
float PeakLevel( const int16_t *pcm, int n );             // 0..1
// Speaking detector: opens above openDb for openFrames in a row, closes only after holdFrames below closeDb (hysteresis, so low-level noise and short gaps do not flicker).
struct SpeakingConfig { float openDb = -42, closeDb = -50; int openFrames = 3, holdFrames = 15; };   // 15 frames = 300 ms hold
class SpeakingDetector {
public:
	using Config = SpeakingConfig;
	explicit SpeakingDetector( Config c = Config() ) : c_( c ) {}
	bool Feed( float frameDb );                           // returns the current speaking state
	bool speaking() const { return on_; } void Reset() { on_ = false; above_ = below_ = 0; }
private:
	Config c_; bool on_ = false; int above_ = 0, below_ = 0;
};
// Gain 0..2 (0..200 %). Mixing is done in 32 bit with a soft limiter, so several loud peers cannot clip.
constexpr float kMaxGain = 2.0f;
class Mixer {
public:
	void SetGain( const std::string &peer, float g );     // clamped to [0, kMaxGain]
	float Gain( const std::string &peer ) const;
	void Add( const std::string &peer, const int16_t *pcm, int n );    // n <= kMixMax; frames from one peer are summed into this mix round
	void Render( int16_t *out, int n );                   // writes the mix and clears the round; the sum is scaled by 1/sqrt(active peers) headroom then limited
	static constexpr int kMixMax = 960;
private:
	std::map<std::string, float> gain_; std::vector<float> acc_ = std::vector<float>( kMixMax, 0.f ); int peers_ = 0;
};
}

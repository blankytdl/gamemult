// Thin RAII wrapper over libopus for 48 kHz mono 20 ms voice frames. Bounded bitrate, in-band FEC and packet-loss concealment.
#pragma once
#include <cstdint>
#include <vector>
struct OpusEncoder; struct OpusDecoder;
namespace gl::social::media {
constexpr int kSampleRate = 48000, kFrameSamples = 960, kMaxPacket = 400;     // 20 ms; a voice packet never needs more than a few hundred bytes
constexpr int kMinBitrate = 8000, kMaxBitrate = 64000, kDefaultBitrate = 32000;
class VoiceEncoder {
public:
	VoiceEncoder(); ~VoiceEncoder(); VoiceEncoder( const VoiceEncoder & ) = delete; VoiceEncoder &operator=( const VoiceEncoder & ) = delete;
	bool Ok() const { return e_ != nullptr; }
	bool SetBitrate( int bps );                       // clamped to [kMinBitrate, kMaxBitrate]
	void SetExpectedLossPercent( int pct );           // helps FEC
	void SetComplexity( int c );                      // 0..10 (default 5); the low-CPU option uses 2
	int Encode( const int16_t *pcm, std::vector<uint8_t> &out );   // exactly kFrameSamples samples; returns bytes, <= 0 on error
	int Bitrate() const { return bitrate_; }
private:
	OpusEncoder *e_ = nullptr; int bitrate_ = kDefaultBitrate;
};
class VoiceDecoder {
public:
	VoiceDecoder(); ~VoiceDecoder(); VoiceDecoder( const VoiceDecoder & ) = delete; VoiceDecoder &operator=( const VoiceDecoder & ) = delete;
	bool Ok() const { return d_ != nullptr; }
	bool Decode( const uint8_t *data, size_t n, int16_t *pcm );    // n == 0: concealment of a lost frame. Writes kFrameSamples samples. Rejects bad packets (false)
	void Reset();                                                 // forget decoder history (after reconnect)
	uint64_t decodeErrors() const { return errors_; }
private:
	OpusDecoder *d_ = nullptr; uint64_t errors_ = 0;
};
}

// Sample-format / rate / channel conversion between an audio DEVICE format and the voice format (48 kHz mono Int16). Qt-free and
// hardware-free so it can be tested with synthetic buffers. Linear resampling with carried state, so frame boundaries do not click.
#pragma once
#include <cstdint>
#include <vector>
namespace gl::social::media {
enum class SampleFmt { U8, S16, S32, F32 };
struct PcmFormat { int rate = 48000, channels = 1; SampleFmt fmt = SampleFmt::S16; int bytesPerFrame() const { return channels * ( fmt == SampleFmt::U8 ? 1 : fmt == SampleFmt::S16 ? 2 : 4 ); } bool valid() const { return rate >= 8000 && rate <= 192000 && channels >= 1 && channels <= 8; } };
class ToVoice {      // device -> 48 kHz mono S16
public:
	bool Init( const PcmFormat &in ); void Reset();
	void Feed( const uint8_t *data, size_t bytes, std::vector<int16_t> &out );   // appends; a partial trailing sample frame is kept for the next call
private:
	PcmFormat in_; std::vector<uint8_t> carry_; double pos_ = 0, last_ = 0; bool ok_ = false;
};
class FromVoice {    // 48 kHz mono S16 -> device
public:
	bool Init( const PcmFormat &out ); void Reset();
	void Feed( const int16_t *pcm, size_t n, std::vector<uint8_t> &out );       // appends device-format bytes
private:
	PcmFormat out_; double pos_ = 0; double last_ = 0; bool ok_ = false;
};
}

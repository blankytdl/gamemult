// VP8 (libvpx) real-time screen-video encoder / decoder, plus BGRA <-> I420 conversion with downscaling. Qt-free.
// Why VP8: BSD licence, real-time low-latency mode, built for Windows with MinGW, picks SSE2/AVX/AVX2 paths at RUN TIME (so a generic build is safe on
// an AVX1-only CPU). The encoder is created once per share and encodes ONE stream that every viewer receives.
#pragma once
#include <cstdint>
#include <string>
#include <memory>
#include <vector>
struct vpx_codec_ctx;
namespace gl::social::media {
struct I420 { int w = 0, h = 0; std::vector<uint8_t> y, u, v; };                   // even w,h
// Scale (bilinear, never up unless asked) and convert a BGRA surface to I420 of size dw x dh.
bool BgraToI420( const uint8_t *bgra, int sw, int sh, int stride, int dw, int dh, I420 &out );
void I420ToBgra( const I420 &in, std::vector<uint8_t> &bgra );                      // w*h*4 bytes, opaque alpha
class VideoEncoder {
public:
	VideoEncoder(); ~VideoEncoder(); VideoEncoder( const VideoEncoder & ) = delete; VideoEncoder &operator=( const VideoEncoder & ) = delete;
	bool Configure( int w, int h, int fps, int kbps, std::string &err );          // (re)creates the encoder; the next frame is a keyframe, so a change is applied at a clean boundary
	bool Encode( const I420 &f, int64_t ptsMs, bool forceKey, std::vector<uint8_t> &out, bool &isKey );   // false = nothing produced (dropped) or error
	void RequestKeyframe() { wantKey_ = true; }
	int width() const { return w_; } int height() const { return h_; } int fps() const { return fps_; } int kbps() const { return kbps_; } bool ready() const { return ctx_ != nullptr; }
	uint64_t framesEncoded() const { return frames_; } uint64_t bytesEncoded() const { return bytes_; }
private:
	void Close(); vpx_codec_ctx *ctx_ = nullptr; int w_ = 0, h_ = 0, fps_ = 30, kbps_ = 0; bool wantKey_ = true; uint64_t frames_ = 0, bytes_ = 0;
};
class VideoDecoder {
public:
	VideoDecoder(); ~VideoDecoder(); VideoDecoder( const VideoDecoder & ) = delete; VideoDecoder &operator=( const VideoDecoder & ) = delete;
	bool Decode( const uint8_t *data, size_t n, I420 &out );                      // false: not a frame / corrupt / needs a keyframe first (the caller asks for one)
	void Reset();                                                                // after a reconnect: a delta frame must not be shown on top of old state
	uint64_t errors() const { return errors_; }
private:
	void Open(); vpx_codec_ctx *ctx_ = nullptr; uint64_t errors_ = 0; bool haveKey_ = false;
};
}

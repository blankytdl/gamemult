// Splitting one encoded video frame into datagram-sized fragments and putting them back together. Qt-free, clock supplied by the caller.
// Every fragment is later sealed (media/mediacrypto) and sent on the SAME authenticated UDP path as voice, with its own queues, so a big frame can
// never delay audio. The reassembler is strictly bounded: a few partial frames, a hard frame-size limit, fragment-count limit, timeouts; stale or
// duplicate fragments are dropped; a gap in a delta-frame sequence makes it ask for a keyframe instead of showing a broken picture.
#pragma once
#include <cstdint>
#include <map>
#include <vector>
namespace gl::social::media {
constexpr size_t kVideoHeaderLen = 16, kVideoChunk = 1400 - 16 /*media header*/ - 16 /*tag*/ - kVideoHeaderLen;   // 1352 bytes of frame data per datagram
constexpr size_t kMaxFrameBytes = 600 * 1024; constexpr int kMaxFragments = int( ( kMaxFrameBytes + kVideoChunk - 1 ) / kVideoChunk );
struct VideoHeader { uint32_t frameId = 0; uint16_t index = 0, count = 0; bool key = false; uint16_t w = 0, h = 0; uint8_t fps = 0; };
struct EncodedFrame { uint32_t id = 0; bool key = false; int w = 0, h = 0, fps = 0; std::vector<uint8_t> data; int64_t arrivedMs = 0; };
// sender side: payloads ready to be sealed (header + chunk)
void Fragment( uint32_t frameId, bool key, int w, int h, int fps, const uint8_t *data, size_t n, std::vector<std::vector<uint8_t>> &out );   // refuses (empty out) frames over kMaxFrameBytes
bool ParseVideoPayload( const uint8_t *p, size_t n, VideoHeader &h, const uint8_t *&chunk, size_t &chunkLen );                              // validates every field
struct ReassemblyStats { uint64_t framesComplete = 0, framesDropped = 0, fragmentsRejected = 0, duplicates = 0, staleDropped = 0, bytes = 0; };
struct ReassemblyConfig { int maxPartial = 3; int64_t timeoutMs = 600; };
class VideoReassembler {
public:
	using Config = ReassemblyConfig;
	explicit VideoReassembler( Config c = Config() ) : c_( c ) {}
	// returns true when a complete, deliverable frame is in `out`
	bool Push( const VideoHeader &h, const uint8_t *chunk, size_t n, int64_t nowMs, EncodedFrame &out );
	bool NeedKeyframe() const { return needKey_; } void KeyframeRequested() { needKey_ = false; }   // the caller asks the sharer for one, then clears the flag
	void Reset();                                                                                   // reconnect / share stopped: forget everything, wait for a keyframe
	const ReassemblyStats &Stats() const { return s_; }
private:
	struct Part { VideoHeader h; std::vector<uint8_t> data; std::vector<bool> got; int have = 0; int64_t first = 0; size_t size = 0; };
	void Expire( int64_t now ); Config c_; std::map<uint32_t, Part> parts_; bool haveLast_ = false, needKey_ = true; uint32_t last_ = 0; ReassemblyStats s_;
};
}

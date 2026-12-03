// Receive-side jitter buffer for one remote voice stream. Qt-free and clock-free: the caller supplies time so tests are deterministic.
// Packets are stored by sequence number, handed out in order at a steady pace; a missing packet is reported as a loss (the decoder then
// conceals it, with Opus PLC), late/duplicate packets are dropped, and the depth adapts between a minimum and a hard maximum so a slow or
// bursty peer can neither add unbounded delay nor unbounded memory. Everything here is per peer: one slow peer never blocks another.
#pragma once
#include <cstdint>
#include <map>
#include <vector>
namespace gl::social::media {
struct JitterStats { uint64_t received = 0, duplicates = 0, late = 0, lost = 0, concealed = 0, overflowDropped = 0, resets = 0; int depthFrames = 0, targetFrames = 0; double jitterMs = 0; };
struct JitterConfig { int minFrames = 2, maxFrames = 12, capacity = 32; };
class JitterBuffer {
public:
	using Config = JitterConfig;
	explicit JitterBuffer( Config c = Config() ) : c_( c ), target_( c.minFrames ) {}
	// seq: packet sequence; arrivalMs: local arrival time; tsMs: sender timestamp in ms (used only to estimate jitter)
	void Push( uint64_t seq, int64_t arrivalMs, uint32_t tsMs, std::vector<uint8_t> frame );
	enum class Out { Frame, Lost, Wait };       // Frame: *frame filled; Lost: decode with PLC; Wait: not enough buffered yet (play silence)
	Out Pop( std::vector<uint8_t> &frame );     // call once per frame interval
	void Reset();                               // after a reconnect: forget everything (no stale audio, new sequence space)
	const JitterStats &Stats() const { return s_; }
private:
	Config c_; std::map<uint64_t, std::vector<uint8_t>> q_; uint64_t next_ = 0; bool started_ = false, primed_ = false; int target_; int consecLoss_ = 0;
	int64_t lastArr_ = 0; uint32_t lastTs_ = 0; bool haveLast_ = false; JitterStats s_;
};
}

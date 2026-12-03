// The real-time voice engine of one call. Qt-free. Audio comes in and goes out through two plain calls (PushCaptured / PullPlayback) so the
// Qt Multimedia layer, or a test with synthetic audio, just feeds it. It owns one UDP socket bound to the virtual-LAN address ONLY (never a
// wildcard), a receive thread, and per-peer state: authenticated decryption + replay window, jitter buffer, Opus decoder, speaking detector.
// Rules: unauthenticated or replayed datagrams are dropped; every queue is bounded; a slow peer only affects its own jitter buffer; muting
// stops microphone packets (not just a flag); deafening discards remote audio before it reaches the speaker.
#pragma once
#include "audiodsp.h"
#include "jitter.h"
#include "mediacrypto.h"
#include "opuscodec.h"
#include "videocodec.h"
#include "videopacket.h"
#include <condition_variable>
#include <deque>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
namespace gl::social::media {
struct PeerKeys { std::string key, host; int port = 0; uint16_t myIdx = 0, theirIdx = 0; std::string sendKey, recvKey; };   // same fields as core::MediaPeer (kept separate so media/ does not depend on the Node)
struct PeerVoiceStats {                                       // -1 = not available (never shown as zero)
	bool known = false; uint64_t packetsSent = 0, packetsReceived = 0, bytesSent = 0, bytesReceived = 0, rejected = 0, lost = 0, concealed = 0;
	double jitterMs = -1, lossPercent = -1, sendKbps = -1, recvKbps = -1, rttMs = -1; int jitterDepthFrames = -1; bool speaking = false; float levelDb = -120;
};
struct DecodedFrame { int w = 0, h = 0; std::shared_ptr<std::vector<uint8_t>> bgra; int64_t atMs = 0; };   // a shared screen, ready to draw (BGRA, opaque)
struct PeerVideoStats { bool known = false; double fps = -1, kbps = -1; int w = 0, h = 0; uint64_t framesComplete = 0, framesDropped = 0, decodeErrors = 0, bytes = 0, rejectedNotSharing = 0; double decodeMs = -1; };   // -1 = not measured
struct VoiceEngineConfig { std::string bindHost; int port = 0; std::function<int64_t()> now; int bitrate = kDefaultBitrate; };
class VoiceEngine {
public:
	VoiceEngine(); ~VoiceEngine();
	// Assign every callback (onSpeaking, onVideoFrame, onKeyframeNeeded) BEFORE Start(): the engine's threads read them without a lock.
	bool Start( const VoiceEngineConfig &c, std::string &err );   // binds bindHost:port (port 0 = pick one); refuses wildcard / non-IPv4 addresses
	void Stop();                                                // closes the socket, joins the thread, wipes keys: nothing remains active
	int Port() const { return port_; } bool running() const { return running_; }
	void AddPeer( const PeerKeys &k ); void RemovePeer( const std::string &key ); void ResetPeer( const std::string &key );   // Reset: new sequence space, empty jitter buffer, decoder history cleared
	void SetMuted( bool m ) { muted_ = m; } void SetDeafened( bool d ) { deafened_ = d; } void SetBitrate( int bps );
	void SetLowCpu( bool on );                                  // Opus complexity 2 instead of 5 (the capture-side enhancement lives in the audio layer, see AudioEnhancer)
	void SetPeerGain( const std::string &key, float g ); float PeerGain( const std::string &key ) const;     // local playback preference only; never transmitted
	void PushCaptured( const int16_t *pcm960 );                 // from the capture thread, every 20 ms
	bool PullPlayback( int16_t *out960 );                       // from the playback thread, every 20 ms; false = deafened/nothing (silence written)
	float InputLevelDb() const { return inLevel_; } bool LocalSpeaking() const { return localSpeaking_; }    // measured even while muted (the mic test meter), but "speaking" is false when muted
	PeerVoiceStats Stats( const std::string &key ); size_t PeerCount() const;
	// ---- screen share. Video shares the authenticated UDP path with voice but has its OWN queues and threads: a big frame can never delay audio.
	bool SendVideoFragment( const std::vector<uint8_t> &payload );          // sealed per peer with its key and sent (non-blocking); false if nobody could be reached
	void SetPeerSharing( const std::string &key, bool on );                  // frames from a peer that has not announced a share are dropped; turning it off clears its picture state
	PeerVideoStats VideoStats( const std::string &key );
	std::function<void( const std::string &key, const DecodedFrame & )> onVideoFrame;     // from the decode thread (never the GUI thread)
	std::function<void( const std::string &key )> onKeyframeNeeded;                        // rate-limited; the owner asks that peer (signed) to send a keyframe
	std::function<void( size_t bytes )> onSent;   // every datagram (voice or video) that left the socket: lets the file-transfer bandwidth caps charge realtime traffic first. Any thread, must not block. Assign before Start().
	std::function<void( const std::string &key, bool speaking )> onSpeaking;   // key "" = ourselves; called WITHOUT locks held, from the audio/receive threads
private:
	struct Peer { PeerKeys k; Opener op; Sealer sl; JitterBuffer jb; VoiceDecoder dec; SpeakingDetector sd; uint64_t sent = 0, recv = 0, bsent = 0, brecv = 0, rejected = 0; int64_t t0 = 0; VideoReassembler reass; bool sharing = false; uint64_t vNotSharing = 0, vBytesWin = 0, vFramesWin = 0, vBytes = 0; int64_t vWinStart = 0, lastKfAsk = 0; double vFps = -1, vKbps = -1, vDecMs = -1; int vw = 0, vh = 0, vDecErr = 0; bool speaking = false; float level = -120; uint64_t sentWin = 0, recvWin = 0; int64_t winStart = 0; double sendKbps = -1, recvKbps = -1; };
	void RecvLoop(); void DecodeLoop(); int64_t Now() const;
	std::mutex mu_; std::map<std::string, std::unique_ptr<Peer>> peers_; std::map<std::string, float> gain_; Mixer mixer_; VoiceEncoder enc_; SpeakingDetector localSd_;
	struct VJob { std::string key; EncodedFrame f; bool reset = false; }; std::deque<VJob> vq_; std::mutex vmu_; std::condition_variable vcv_; std::thread vth_; bool vstop_ = false;   // bounded decode queue (3)
	std::thread th_; std::atomic<bool> running_{ false }, muted_{ false }, deafened_{ false }, localSpeaking_{ false }; std::atomic<float> inLevel_{ -120 }; int sock_ = -1, port_ = 0; std::function<int64_t()> now_; uint32_t tsMs_ = 0;
};
}

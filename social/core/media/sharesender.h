// The sending half of a screen share. Qt-free: frames arrive through PushFrame (from any capture source, real or synthetic), leave through a send
// function (VoiceEngine::SendVideoFragment). ONE encoder serves every viewer. Capture is never blocked: PushFrame only copies the newest frame into a
// one-slot mailbox. The worker thread scales to the streamer's chosen size (never above the cap, never up), encodes, fragments and PACES the sending;
// if the network cannot keep up it drops frames BEFORE encoding (no broken pictures) so latency stays bounded and voice keeps its priority.
#pragma once
#include "shareprofile.h"
#include "videocodec.h"
#include "videopacket.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
namespace gl::social::media {
struct ShareConfig { ResChoice res = ResChoice::P720, maxRes = ResChoice::P1080; int fps = 30; int maxKbps = 0; };   // maxKbps 0 = automatic from size and fps
struct ShareStats { bool active = false, paused = false; int w = 0, h = 0, targetFps = 0; double fps = -1, kbps = -1, encodeMs = -1; uint64_t framesSent = 0, framesDropped = 0, keyframes = 0; int backlogFragments = 0; bool limitedByCap = false; };   // -1 = not measured yet
class ScreenShareSender {
public:
	using SendFn = std::function<bool( const std::vector<uint8_t> & )>;
	explicit ScreenShareSender( SendFn send, std::function<int64_t()> now = nullptr );
	~ScreenShareSender();
	bool Start( const ShareConfig &c, std::string &err );   // starts the worker; nothing is captured here (the owner starts capture only after this)
	void Stop();                                           // joins the worker, drops everything queued: nothing is sent after this returns
	void SetConfig( const ShareConfig &c );                // applied from the next frame, at a keyframe; the cap is enforced in the pipeline, not in a menu
	void Pause( bool on );                                 // paused: frames are discarded and nothing is sent; resuming sends a keyframe first
	void RequestKeyframe();                                // a viewer joined or lost sync (rate limited)
	void PushFrame( const uint8_t *bgra, int w, int h, int stride, int sourceFps = 0 );
	ShareStats Stats() const; bool running() const { return running_; }
	std::function<void( int w, int h, int fps )> onFormat;  // the format that is REALLY being transmitted changed (worker thread)
private:
	void Loop(); int64_t Now() const;
	SendFn send_; std::function<int64_t()> now_; mutable std::mutex mu_; std::condition_variable cv_; std::thread th_; std::atomic<bool> running_{ false }, paused_{ false }; bool stop_ = false, haveFrame_ = false, wantKey_ = false; int64_t lastKeyReq_ = 0;
	ShareConfig cfg_; std::vector<uint8_t> frame_; int fw_ = 0, fh_ = 0, fstride_ = 0, srcFps_ = 0;
	VideoEncoder enc_; uint32_t frameId_ = 0; std::deque<std::vector<uint8_t>> out_; double tokens_ = 0; int64_t tokT_ = 0, lastEnc_ = 0, winStart_ = 0; uint64_t winBytes_ = 0, winFrames_ = 0, backlogBytes_ = 0;
	mutable ShareStats st_; int fmtW_ = 0, fmtH_ = 0, fmtFps_ = 0;
};
}

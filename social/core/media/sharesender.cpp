#include "sharesender.h"
#include <algorithm>
#include <chrono>
#include <cstring>
namespace gl::social::media {
ScreenShareSender::ScreenShareSender( SendFn s, std::function<int64_t()> n ) : send_( std::move( s ) ), now_( std::move( n ) ) {}
ScreenShareSender::~ScreenShareSender() { Stop(); }
int64_t ScreenShareSender::Now() const { return now_ ? now_() : std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now().time_since_epoch() ).count(); }
bool ScreenShareSender::Start( const ShareConfig &c, std::string &err ) {
	if( running_ ) { err = "already sharing"; return false; } if( !send_ ) { err = "no transport"; return false; }
	{ std::lock_guard<std::mutex> g( mu_ ); cfg_ = c; cfg_.fps = ClampFps( c.fps, 0 ); stop_ = false; haveFrame_ = false; wantKey_ = true; out_.clear(); backlogBytes_ = 0; st_ = ShareStats(); st_.active = true; st_.targetFps = cfg_.fps; fmtW_ = fmtH_ = fmtFps_ = 0; winStart_ = Now(); winBytes_ = winFrames_ = 0; tokT_ = Now(); tokens_ = 0; }
	paused_ = false; running_ = true; th_ = std::thread( [this] { Loop(); } ); return true;
}
void ScreenShareSender::Stop() {
	if( !running_.exchange( false ) ) return; { std::lock_guard<std::mutex> g( mu_ ); stop_ = true; } cv_.notify_all(); if( th_.joinable() ) th_.join();
	std::lock_guard<std::mutex> g( mu_ ); out_.clear(); frame_.clear(); frame_.shrink_to_fit(); haveFrame_ = false; st_.active = false;   // no frame of the screen is kept
}
void ScreenShareSender::SetConfig( const ShareConfig &c ) { { std::lock_guard<std::mutex> g( mu_ ); cfg_ = c; cfg_.fps = ClampFps( c.fps, 0 ); st_.targetFps = cfg_.fps; } cv_.notify_all(); }
void ScreenShareSender::Pause( bool on ) { bool was = paused_.exchange( on ); if( on ) { std::lock_guard<std::mutex> g( mu_ ); haveFrame_ = false; frame_.clear(); out_.clear(); backlogBytes_ = 0; st_.paused = true; } else if( was ) { std::lock_guard<std::mutex> g( mu_ ); wantKey_ = true; st_.paused = false; } cv_.notify_all(); }
void ScreenShareSender::RequestKeyframe() { int64_t n = Now(); { std::lock_guard<std::mutex> g( mu_ ); if( n - lastKeyReq_ < 400 ) return; lastKeyReq_ = n; wantKey_ = true; } cv_.notify_all(); }
void ScreenShareSender::PushFrame( const uint8_t *p, int w, int h, int stride, int srcFps ) {
	if( !running_ || paused_ || !p || w < 16 || h < 16 || stride < w * 4 ) return; size_t need = size_t( stride ) * h; if( need > size_t( 16384 ) * 16384 * 4 ) return;
	{ std::lock_guard<std::mutex> g( mu_ ); if( stop_ ) return; if( frame_.size() != need ) frame_.resize( need ); std::memcpy( frame_.data(), p, need ); fw_ = w; fh_ = h; fstride_ = stride; srcFps_ = srcFps; haveFrame_ = true; }   // one slot: an unconsumed older frame is simply replaced
	cv_.notify_one();
}
ShareStats ScreenShareSender::Stats() const { std::lock_guard<std::mutex> g( mu_ ); ShareStats s = st_; s.backlogFragments = int( out_.size() ); s.paused = paused_; return s; }
void ScreenShareSender::Loop() {
	I420 yuv; std::vector<uint8_t> work, enc; std::string err;
	while( true ) {
		std::vector<uint8_t> local; int w = 0, h = 0, stride = 0, sfps = 0; ShareConfig cfg; bool key = false;
		{ std::unique_lock<std::mutex> l( mu_ ); cv_.wait_for( l, std::chrono::milliseconds( out_.empty() ? 100 : 2 ), [this] { return stop_ || ( haveFrame_ && !paused_ ) ; } ); if( stop_ ) return; cfg = cfg_;
		  int64_t now = Now(); int64_t interval = 1000 / std::max( 5, cfg.fps ); bool due = haveFrame_ && !paused_ && now - lastEnc_ >= interval;
		  // backlog: more than ~0.3 s of the stream still waiting to leave -> skip this frame before encoding (never a mid-GOP drop)
		  double rateBps = enc_.ready() ? enc_.kbps() * 125.0 : 0; bool congested = rateBps > 0 && backlogBytes_ > rateBps * 0.3 + 6000;
		  if( due && congested ) { haveFrame_ = false; ++st_.framesDropped; due = false; }
		  if( due ) { local.swap( frame_ ); w = fw_; h = fh_; stride = fstride_; sfps = srcFps_; haveFrame_ = false; key = wantKey_; wantKey_ = false; lastEnc_ = now; } }
		if( !local.empty() ) {
			OutSize o = ComputeOutputSize( w, h, cfg.res, cfg.maxRes ); int fps = ClampFps( cfg.fps, sfps ); int kbps = BitrateKbps( o.w, o.h, fps ); if( cfg.maxKbps > 0 ) kbps = std::clamp( std::min( kbps, cfg.maxKbps ), 100, 20000 );
			if( o.w == 0 ) continue;                                                                       // not a usable surface (e.g. the window is minimised): nothing is sent
			bool fmtChange = !enc_.ready() || enc_.width() != o.w || enc_.height() != o.h || enc_.fps() != fps || std::abs( enc_.kbps() - kbps ) > enc_.kbps() / 4;
			if( fmtChange ) { if( !enc_.Configure( o.w, o.h, fps, kbps, err ) ) continue; key = true; }     // a new encoder starts with a keyframe: the change lands on a clean boundary
			if( !BgraToI420( local.data(), w, h, stride, o.w, o.h, yuv ) ) continue;
			auto t0 = std::chrono::steady_clock::now(); bool isKey = false; bool ok = enc_.Encode( yuv, Now(), key, enc, isKey ); double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
			if( ok ) { std::vector<std::vector<uint8_t>> frags; Fragment( ++frameId_, isKey, o.w, o.h, fps, enc.data(), enc.size(), frags );
				{ std::lock_guard<std::mutex> g( mu_ ); if( paused_ || stop_ ) { continue; }
				  size_t add = 0; for( auto &f : frags ) add += f.size(); double hard = std::max( 40000.0, enc_.kbps() * 125.0 );   /* about one second of the stream, at least 40 KB */
				  if( backlogBytes_ > 0 && double( backlogBytes_ + add ) > hard ) { out_.clear(); backlogBytes_ = 0; wantKey_ = true; ++st_.framesDropped; continue; }   /* latency stays bounded: drop the queue and resynchronise on a fresh keyframe */
				  for( auto &f : frags ) { backlogBytes_ += f.size(); out_.push_back( std::move( f ) ); } ++st_.framesSent; if( isKey ) ++st_.keyframes; st_.w = o.w; st_.h = o.h; st_.limitedByCap = o.limitedByCap; st_.encodeMs = st_.encodeMs < 0 ? ms : st_.encodeMs * 0.9 + ms * 0.1; ++winFrames_; winBytes_ += enc.size(); }
				if( fmtW_ != o.w || fmtH_ != o.h || fmtFps_ != fps ) { fmtW_ = o.w; fmtH_ = o.h; fmtFps_ = fps; if( onFormat ) onFormat( o.w, o.h, fps ); } }
		}
		// paced sending: ~1.5x the stream rate, small bursts
		int64_t now = Now(); double rate = ( enc_.ready() ? enc_.kbps() : 1000 ) * 125.0 * 1.5; { std::lock_guard<std::mutex> g( mu_ ); tokens_ = std::min( tokens_ + rate * ( now - tokT_ ) / 1000.0, rate * 0.02 + 8000.0 ); tokT_ = now; }
		for( int sent = 0; sent < 64; ++sent ) {
			std::vector<uint8_t> frag; { std::lock_guard<std::mutex> g( mu_ ); if( out_.empty() || paused_ || stop_ || tokens_ < double( out_.front().size() ) ) break; frag = std::move( out_.front() ); out_.pop_front(); tokens_ -= double( frag.size() ); backlogBytes_ = backlogBytes_ > frag.size() ? backlogBytes_ - frag.size() : 0; }
			send_( frag );
		}
		{ std::lock_guard<std::mutex> g( mu_ ); int64_t n2 = Now(); if( n2 - winStart_ >= 1000 ) { double s = ( n2 - winStart_ ) / 1000.0; st_.fps = winFrames_ / s; st_.kbps = winBytes_ * 8 / 1000.0 / s; winStart_ = n2; winFrames_ = 0; winBytes_ = 0; } }
	}
}
}

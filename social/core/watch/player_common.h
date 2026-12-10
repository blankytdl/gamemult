// What every real player adapter shares: the events it reports to the session, a non-blocking writer (a stuck player must never freeze the
// window), and the LivePlayer interface the session uses to start/stop it.
#pragma once
#include "watch_client.h"
#include "watch_io.h"
#include <condition_variable>
#include <deque>
namespace gl::social::core::watch {
struct PlayerEvents {   // called on the adapter's reader thread; the session takes its lock inside
	std::function<void( bool paused, double position )> status;
	std::function<void( const std::string &name, double duration, const std::string &path, long long size )> file;
	std::function<void()> eof, closed; std::function<void( const std::string & )> log;
};
class LivePlayer : public PlayerPort {
public:
	virtual bool Alive() const = 0; virtual void Quit() = 0;               // Quit asks the player to close (only used for players WE started)
	virtual std::string Describe() const = 0;                              // "mpv (\\.\pipe\...)", "VLC 3.0.20 (port 4123)": shown in the panel and logs
	virtual void Detach() = 0;                                             // stop talking to it without closing it
};
class AsyncWriter {
public:
	explicit AsyncWriter( std::shared_ptr<LineSocket> s ) : s_( std::move( s ) ), th_( [this] { Loop(); } ) {}
	~AsyncWriter() { { std::lock_guard<std::mutex> g( mu_ ); stop_ = true; } cv_.notify_all(); if ( th_.joinable() ) th_.join(); }
	void Push( std::string line, char term = '\n' ) { { std::lock_guard<std::mutex> g( mu_ ); if ( q_.size() < 512 ) q_.push_back( { std::move( line ), term } ); } cv_.notify_one(); }
private:
	void Loop() { for ( ;; ) { std::pair<std::string, char> m; { std::unique_lock<std::mutex> g( mu_ ); cv_.wait( g, [this] { return stop_ || !q_.empty(); } ); if ( stop_ ) return; m = std::move( q_.front() ); q_.pop_front(); } if ( !s_->Send( m.first, m.second ) ) { std::lock_guard<std::mutex> g( mu_ ); q_.clear(); } } }
	std::shared_ptr<LineSocket> s_; std::mutex mu_; std::condition_variable cv_; std::deque<std::pair<std::string, char>> q_; bool stop_ = false; std::thread th_;
};
}

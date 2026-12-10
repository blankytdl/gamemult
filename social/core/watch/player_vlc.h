// VLC through Syncplay's own Lua interface script (syncplay.lua, Apache-2.0, embedded here): VLC listens on 127.0.0.1:<port> and we talk the
// script's line protocol ("get-duration", "set-position: 12.5", "." = tell me play state and position). Works with any VLC 2.2.1+ build,
// installed or portable.
#pragma once
#include "player_common.h"
namespace gl::social::core::watch {
class VlcPlayer : public LivePlayer {
public:
	static std::unique_ptr<VlcPlayer> Open( std::shared_ptr<LineSocket> sock, PlayerEvents ev, int port );
	~VlcPlayer() override; void Detach() override;
	void SetPaused( bool paused ) override; void SetPosition( double seconds ) override; void SetSpeed( double rate ) override; void OpenFile( const std::string &pathOrUrl ) override;
	void ShowOsd( const std::string &text, int ms ) override; void AskStatus() override; std::string Name() const override { return "VLC"; }
	bool Alive() const override { return sock_ && sock_->Open() && !detached_; } void Quit() override; std::string Describe() const override;
	// installing the interface script: where VLC looks for it, and the argument list that makes VLC load it
	static bool InstallScript( const std::string &vlcExe, std::string &intfDir, std::string &err );
	static std::vector<std::string> LaunchArgs( const std::string &vlcExe, const std::string &intfDir, int port, const std::string &file );
	static int PickPort();
private:
	VlcPlayer() = default; void OnLine( const std::string &line ); void Send( const std::string &l ) { if ( out_ ) out_->Push( l ); } void RequestFileInfo(); void RequestFileInfoLocked();
	std::shared_ptr<LineSocket> sock_; std::unique_ptr<AsyncWriter> out_; PlayerEvents ev_; int port_ = 0; std::string version_; mutable std::mutex mu_;
	bool paused_ = true, noInput_ = true, detached_ = false, fileChanged_ = false, haveDuration_ = false, havePath_ = false, haveName_ = false; std::atomic<int> epoch_{ 0 }; std::deque<int> asks_; double position_ = 0, prevPosition_ = -1, duration_ = 0; std::string path_, name_;
};
}

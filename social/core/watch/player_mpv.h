// mpv and everything built on it (mpv.net, AnimePlayer, SMPlayer's mpv...): the player's own JSON IPC (--input-ipc-server), no script needed.
#pragma once
#include "player_common.h"
namespace gl::social::core::watch {
class MpvPlayer : public LivePlayer {
public:
	static std::unique_ptr<MpvPlayer> Open( std::shared_ptr<LineSocket> sock, PlayerEvents ev, const std::string &label );   // takes over an already connected IPC socket
	~MpvPlayer() override; void Detach() override;
	void SetPaused( bool paused ) override; void SetPosition( double seconds ) override; void SetSpeed( double rate ) override; void OpenFile( const std::string &pathOrUrl ) override;
	void ShowOsd( const std::string &text, int ms ) override; void AskStatus() override; std::string Name() const override { return "mpv"; }
	bool Alive() const override { return sock_ && sock_->Open() && !detached_; } void Quit() override; std::string Describe() const override { return label_; }
	std::string Version() const { std::lock_guard<std::mutex> g( mu_ ); return version_; }
private:
	MpvPlayer() = default; void OnLine( const std::string &line ); void Command( const std::string &arrayJson, std::function<void( bool ok, const Json &data )> cb = nullptr );
	void FetchFileInfo(); void Handle( const Json &j );
	std::shared_ptr<LineSocket> sock_; std::unique_ptr<AsyncWriter> out_; PlayerEvents ev_; std::string label_, version_; mutable std::mutex mu_; int nextId_ = 100; std::map<int, std::function<void( bool, const Json & )>> pending_;
	bool paused_ = true, fileLoaded_ = false, detached_ = false, askInFlight_ = false; double lastDuration_ = 0, askedAt_ = 0; int fileFetch_ = 0; std::atomic<int> epoch_{ 0 };
};
}

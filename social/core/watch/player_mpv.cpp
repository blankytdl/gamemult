#include "player_mpv.h"
#include <cmath>
namespace gl::social::core::watch {
std::unique_ptr<MpvPlayer> MpvPlayer::Open( std::shared_ptr<LineSocket> sock, PlayerEvents ev, const std::string &label ) {
	std::unique_ptr<MpvPlayer> p( new MpvPlayer ); p->sock_ = sock; p->ev_ = std::move( ev ); p->label_ = label; p->out_ = std::make_unique<AsyncWriter>( sock ); MpvPlayer *raw = p.get();
	sock->Start( [raw]( const std::string &l ) { raw->OnLine( l ); }, [raw] { if ( !raw->detached_ && raw->ev_.closed ) raw->ev_.closed(); } );
	// what we want to hear about; time-pos is polled (AskStatus) because the room needs it at a steady 10 Hz, not at the video's frame rate
	raw->Command( "[\"observe_property\",1,\"pause\"]" ); raw->Command( "[\"observe_property\",2,\"duration\"]" ); raw->Command( "[\"observe_property\",3,\"eof-reached\"]" );
	raw->Command( "[\"get_property\",\"mpv-version\"]", [raw]( bool ok, const Json &d ) { if ( ok && d.type == Json::Str ) { std::lock_guard<std::mutex> g( raw->mu_ ); raw->version_ = d.s; } } );
	raw->Command( "[\"get_property\",\"keep-open\"]", [raw]( bool ok, const Json &d ) { if ( ok && ( ( d.type == Json::Str && d.s == "no" ) || ( d.type == Json::Bool && !d.b ) ) ) raw->Command( "[\"set_property\",\"keep-open\",\"always\"]" ); } );   // at the end of a file the player pauses instead of closing (the room needs it to stay)
	raw->FetchFileInfo(); return p;
}
MpvPlayer::~MpvPlayer() { Detach(); }
void MpvPlayer::Detach() { detached_ = true; if ( sock_ ) sock_->Close(); out_.reset(); }
void MpvPlayer::Command( const std::string &arr, std::function<void( bool, const Json & )> cb ) {
	int id = 0; { std::lock_guard<std::mutex> g( mu_ ); id = nextId_++; if ( cb ) pending_[id] = std::move( cb ); } if ( out_ ) out_->Push( "{\"command\":" + arr + ",\"request_id\":" + std::to_string( id ) + "}" );
}
void MpvPlayer::SetPaused( bool p ) { ++epoch_; Command( std::string( "[\"set_property\",\"pause\"," ) + ( p ? "true" : "false" ) + "]" ); }
void MpvPlayer::SetPosition( double s ) { if ( s < 0 ) s = 0; ++epoch_; Command( "[\"seek\"," + JN( s ) + ",\"absolute+exact\"]" ); }   // exact whatever the user's hr-seek setting is
void MpvPlayer::SetSpeed( double r ) { Command( "[\"set_property\",\"speed\"," + JN( r ) + "]" ); }
void MpvPlayer::OpenFile( const std::string &p ) { ++epoch_; Command( "[\"loadfile\"," + JQ( p ) + ",\"replace\"]" ); }
void MpvPlayer::ShowOsd( const std::string &t, int ms ) { std::string s; for ( char c : t ) if ( c != '\n' && c != '\r' ) s += c; Command( "[\"show-text\"," + JQ( s ) + "," + std::to_string( ms ) + "]" ); }
void MpvPlayer::Quit() { Command( "[\"quit\"]" ); }
void MpvPlayer::AskStatus() {
	{ std::lock_guard<std::mutex> g( mu_ ); if ( !fileLoaded_ ) return; double now = WallSeconds(); if ( askInFlight_ && now - askedAt_ < 1.0 ) return; askInFlight_ = true; askedAt_ = now; }
	// pause and time-pos are asked together, in this order: mpv answers one connection's commands in order, so the pause we get back already includes
	// anything we sent before (a cached "paused" would lag behind our own set_property and make the room flip back and forth)
	auto paused = std::make_shared<std::atomic<int>>( -1 ); int epoch = epoch_.load();
	Command( "[\"get_property\",\"pause\"]", [paused]( bool ok, const Json &d ) { *paused = ok && d.type == Json::Bool ? ( d.b ? 1 : 0 ) : -1; } );
	Command( "[\"get_property\",\"time-pos\"]", [this, paused, epoch]( bool ok, const Json &d ) { { std::lock_guard<std::mutex> g( mu_ ); askInFlight_ = false; } if ( epoch == epoch_.load() && ok && d.type == Json::Num && *paused >= 0 && ev_.status ) ev_.status( *paused == 1, d.n < 0 ? 0 : d.n ); } );
}
void MpvPlayer::FetchFileInfo() {
	struct Acc { std::string path, name; double dur = 0; int got = 0; bool ok = true; }; auto acc = std::make_shared<Acc>(); int gen; { std::lock_guard<std::mutex> g( mu_ ); gen = ++fileFetch_; }
	auto done = [this, acc, gen]() { if ( ++acc->got < 3 ) return; { std::lock_guard<std::mutex> g( mu_ ); if ( gen != fileFetch_ || acc->path.empty() ) return; fileLoaded_ = true; lastDuration_ = acc->dur; } long long size = IsUrl( acc->path ) ? 0 : FileSizeOf( acc->path ); if ( ev_.file ) ev_.file( acc->name.empty() ? FileNameOf( acc->path ) : acc->name, acc->dur, acc->path, size ); };
	Command( "[\"get_property\",\"path\"]", [acc, done]( bool ok, const Json &d ) { if ( ok && d.type == Json::Str ) acc->path = d.s; done(); } );
	Command( "[\"get_property\",\"filename\"]", [acc, done]( bool ok, const Json &d ) { if ( ok && d.type == Json::Str ) acc->name = d.s; done(); } );
	Command( "[\"get_property\",\"duration\"]", [acc, done]( bool ok, const Json &d ) { if ( ok && d.type == Json::Num ) acc->dur = d.n; done(); } );
}
void MpvPlayer::OnLine( const std::string &line ) { Json j; if ( !ParseJson( line, j ) || j.type != Json::Obj ) return; Handle( j ); }
void MpvPlayer::Handle( const Json &j ) {
	if ( const Json *rid = j.get( "request_id" ) ) { std::function<void( bool, const Json & )> cb; { std::lock_guard<std::mutex> g( mu_ ); auto it = pending_.find( (int)rid->n ); if ( it != pending_.end() ) { cb = std::move( it->second ); pending_.erase( it ); } }
		if ( cb ) { const Json *d = j.get( "data" ); Json none; cb( j.str( "error" ) == "success" && d && d->type != Json::Null, d ? *d : none ); } return; }
	std::string ev = j.str( "event" ); if ( ev.empty() ) return;
	if ( ev == "property-change" ) { std::string n = j.str( "name" ); const Json *d = j.get( "data" ); if ( !d ) return;
		if ( n == "pause" ) { /* polled in AskStatus: an event can arrive after a newer command and must not overwrite it */ }
		else if ( n == "eof-reached" && d->type == Json::Bool && d->b ) { if ( ev_.eof ) ev_.eof(); }
		else if ( n == "duration" && d->type == Json::Num ) { bool refetch; { std::lock_guard<std::mutex> g( mu_ ); refetch = fileLoaded_ && d->n > 0 && std::fabs( d->n - lastDuration_ ) > 0.5; } if ( refetch ) FetchFileInfo(); } }   // a stream's real length shows up late
	else if ( ev == "file-loaded" ) FetchFileInfo();
	else if ( ev == "end-file" ) { std::lock_guard<std::mutex> g( mu_ ); fileLoaded_ = false; ++fileFetch_; }
	else if ( ev == "shutdown" ) { if ( ev_.closed && !detached_ ) ev_.closed(); }
}
}

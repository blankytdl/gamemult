#include "player_vlc.h"
#include <cstdlib>
#include <cstring>
#include <random>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <direct.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace gl::social::core::watch {
#include "syncplay_lua.inc"
namespace {
bool MakeDirs( const std::string &dir ) {
	std::string cur; for ( size_t i = 0; i <= dir.size(); i++ ) { if ( i == dir.size() || dir[i] == '/' || dir[i] == '\\' ) { if ( !cur.empty() && cur.back() != ':' ) {
#ifdef _WIN32
		_mkdir( cur.c_str() );
#else
		mkdir( cur.c_str(), 0755 );
#endif
		} } if ( i < dir.size() ) cur += dir[i]; } return true;
}
[[maybe_unused]] std::string Dirname( const std::string &p ) { size_t s = p.find_last_of( "/\\" ); return s == std::string::npos ? std::string() : p.substr( 0, s ); }
std::string UrlDecodeFile( std::string v ) {
	if ( v.compare( 0, 7, "file://" ) == 0 ) { v = UrlDecode( v.substr( 7 ) );
#ifdef _WIN32
		if ( v.size() > 2 && v[0] == '/' && v[2] == ':' ) v.erase( 0, 1 );
#endif
	} else if ( IsUrl( v ) ) v = UrlDecode( v ); return v;
}
}
int VlcPlayer::PickPort() { std::random_device rd; return 30000 + (int)( rd() % 20000 ); }
bool VlcPlayer::InstallScript( const std::string &exe, std::string &dir, std::string &err ) {
	std::string l = LowerAscii( exe ), home; const char *h = getenv(
#ifdef _WIN32
		"APPDATA"
#else
		"HOME"
#endif
	); home = h ? h : ".";
#ifdef _WIN32
	if ( l.find( "vlcportable.exe" ) != std::string::npos ) dir = Dirname( exe ) + "\\App\\vlc\\lua\\intf\\"; else dir = home + "\\VLC\\lua\\intf\\";
#else
	if ( l.find( "snap" ) != std::string::npos ) dir = home + "/snap/vlc/current/.local/share/vlc/lua/intf/"; else dir = home + "/.local/share/vlc/lua/intf/";
#endif
	MakeDirs( dir ); std::string target = dir + "syncplay.lua";
	FILE *f = fopen( target.c_str(), "rb" ); if ( f ) { std::string cur( kSyncplayLuaSize, '\0' ); size_t n = fread( &cur[0], 1, kSyncplayLuaSize, f ); fclose( f ); if ( n == kSyncplayLuaSize && memcmp( cur.data(), kSyncplayLua, kSyncplayLuaSize ) == 0 ) return true; }   // already there
	f = fopen( target.c_str(), "wb" ); if ( !f ) { err = "Cannot write VLC's interface script to " + target; return false; } size_t w = fwrite( kSyncplayLua, 1, kSyncplayLuaSize, f ); fclose( f ); if ( w != kSyncplayLuaSize ) { err = "Cannot write " + target; return false; } return true;
}
std::vector<std::string> VlcPlayer::LaunchArgs( const std::string &exe, const std::string &intfDir, int port, const std::string &file ) {
	std::vector<std::string> a; if ( !file.empty() ) a.push_back( file ); std::string vlcLuaRoot; std::string l = LowerAscii( exe );
	std::string modules;
#ifdef _WIN32
	std::string base = l.find( "vlcportable.exe" ) != std::string::npos ? Dirname( exe ) + "/App/vlc/lua/intf/" : Dirname( exe ) + "/lua/intf/"; for ( auto &c : base ) if ( c == '\\' ) c = '/'; modules = base + "modules/?.luac";
#else
	modules = ( l.find( "snap" ) != std::string::npos ? "/snap/vlc/current/usr/lib/vlc/lua/intf/" : "/usr/lib/vlc/lua/intf/" ) + std::string( "modules/?.luac" );
#endif
	( void )intfDir; a.push_back( "--extraintf=luaintf" ); a.push_back( "--lua-intf=syncplay" ); a.push_back( "--no-quiet" ); a.push_back( "--no-input-fast-seek" ); a.push_back( "--play-and-pause" ); a.push_back( "--start-time=0" ); a.push_back( "--no-one-instance" ); a.push_back( "--no-one-instance-when-started-from-file" );
	a.push_back( "--lua-config=syncplay={modulepath=\"" + modules + "\",port=\"" + std::to_string( port ) + "\"}" ); return a;
}
std::unique_ptr<VlcPlayer> VlcPlayer::Open( std::shared_ptr<LineSocket> sock, PlayerEvents ev, int port ) {
	std::unique_ptr<VlcPlayer> p( new VlcPlayer ); p->sock_ = sock; p->ev_ = std::move( ev ); p->port_ = port; p->out_ = std::make_unique<AsyncWriter>( sock ); VlcPlayer *raw = p.get();
	sock->Start( [raw]( const std::string &l ) { raw->OnLine( l ); }, [raw] { if ( !raw->detached_ && raw->ev_.closed ) raw->ev_.closed(); } );
	raw->Send( "get-vlc-version" ); raw->Send( "get-interface-version" ); { std::lock_guard<std::mutex> g( raw->mu_ ); raw->fileChanged_ = true; } raw->RequestFileInfo(); return p;
}
VlcPlayer::~VlcPlayer() { Detach(); }
void VlcPlayer::Detach() { detached_ = true; if ( sock_ ) sock_->Close(); out_.reset(); }
std::string VlcPlayer::Describe() const { std::lock_guard<std::mutex> g( mu_ ); return "VLC " + version_ + " (port " + std::to_string( port_ ) + ")"; }
void VlcPlayer::RequestFileInfoLocked() { Send( "get-duration" ); Send( "get-filepath" ); Send( "get-filename" ); }
void VlcPlayer::RequestFileInfo() { { std::lock_guard<std::mutex> g( mu_ ); haveDuration_ = havePath_ = haveName_ = false; } Send( "get-duration" ); Send( "get-filepath" ); Send( "get-filename" ); }
void VlcPlayer::SetPaused( bool p ) { ++epoch_; { std::lock_guard<std::mutex> g( mu_ ); paused_ = p; } Send( std::string( "set-playstate: " ) + ( p ? "paused" : "playing" ) ); }
void VlcPlayer::SetPosition( double s ) { ++epoch_; Send( "set-position: " + JN( s < 0 ? 0 : s ) ); }
void VlcPlayer::SetSpeed( double r ) { Send( "set-rate: " + JN( r ) ); }
void VlcPlayer::OpenFile( const std::string &p ) { ++epoch_;
	std::string path = p; if ( !IsUrl( p ) ) { for ( auto &c : path ) if ( c == '\\' ) c = '/'; bool ascii = true; for ( unsigned char c : path ) if ( c > 127 ) ascii = false; if ( !ascii ) { std::string enc; static const char *hx = "0123456789ABCDEF"; for ( unsigned char c : path ) { if ( isalnum( c ) || c == '/' || c == ':' || c == '.' || c == '-' || c == '_' || c == '~' ) enc += (char)c; else { enc += '%'; enc += hx[c >> 4]; enc += hx[c & 15]; } }
#ifdef _WIN32
		path = "file:///" + enc;
#else
		path = "file://" + enc;
#endif
	} else path = p; } Send( "load-file: " + path );
}
void VlcPlayer::ShowOsd( const std::string &t, int ms ) { std::string s; for ( char c : t ) if ( c != '\n' && c != '\r' ) s += c; Send( "display-osd: top-right, " + JN( ms / 1000.0 ) + ", " + s ); }
void VlcPlayer::Quit() { Send( "close-vlc" ); }
void VlcPlayer::AskStatus() { { std::lock_guard<std::mutex> g( mu_ ); if ( asks_.size() > 20 ) asks_.clear(); asks_.push_back( epoch_.load() ); } Send( "." ); }
void VlcPlayer::OnLine( const std::string &line ) {
	if ( line == "filepath-change-notification" ) { { std::lock_guard<std::mutex> g( mu_ ); fileChanged_ = true; } RequestFileInfo(); return; }
	size_t c = line.find( ": " ); std::string key = c == std::string::npos ? line : line.substr( 0, c ), val = c == std::string::npos ? std::string() : line.substr( c + 2 );
	auto num = [&]( const std::string &s ) { std::string t = s; for ( auto &ch : t ) if ( ch == ',' ) ch = '.'; return atof( t.c_str() ); };
	bool fire = false, report = false, paused = true, return_early = false; std::string name, path; double dur = 0, pos = 0;
	{ std::lock_guard<std::mutex> g( mu_ );
		if ( key == "vlc-version" ) version_ = val.substr( 0, val.find( ' ' ) );
		else if ( key == "duration" || key == "duration-change" ) { duration_ = val == "no-input" || val == "invalid-32-bit-value" ? 0 : num( val ); haveDuration_ = true; if ( key == "duration-change" ) { fileChanged_ = true; havePath_ = haveName_ = haveDuration_ = false; RequestFileInfoLocked(); } }
		else if ( key == "filepath" ) { path_ = val == "no-input" ? std::string() : UrlDecodeFile( val ); havePath_ = true; noInput_ = val == "no-input"; }
		else if ( key == "filename" ) { name_ = val; haveName_ = true; }
		else if ( key == "playstate" ) { if ( val != "no-input" ) paused_ = val != "playing"; noInput_ = val == "no-input"; }
		else if ( key == "position" && val != "no-input" && !noInput_ && !fileChanged_ ) {
			int ep = asks_.empty() ? epoch_.load() : asks_.front(); if ( !asks_.empty() ) asks_.pop_front(); if ( ep != epoch_.load() ) { prevPosition_ = num( val ); return_early = true; } double p = num( val ); bool dup = p == prevPosition_ && !paused_ && p != duration_; prevPosition_ = p;   // VLC repeats a position for a moment: the client extrapolates meanwhile
			if ( !dup && !return_early ) { position_ = p; report = true; paused = paused_; pos = p; } }
		if ( fileChanged_ && haveDuration_ && havePath_ && haveName_ ) { fileChanged_ = false; fire = !path_.empty(); name = name_; path = path_; dur = duration_; } }
	if ( fire && ev_.file ) ev_.file( name, dur, path, IsUrl( path ) ? 0 : FileSizeOf( path ) );
	if ( report && ev_.status ) ev_.status( paused, pos );
}
}

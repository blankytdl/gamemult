#include "player_launch.h"
#include "player_mpv.h"
#include "player_vlc.h"
#include <chrono>
#include <cstdlib>
#include <fstream>
namespace gl::social::core::watch {
PlayerKind KindOfExe( const std::string &exe ) { return LowerAscii( FileNameOf( exe ) ).find( "vlc" ) != std::string::npos ? PlayerKind::Vlc : PlayerKind::Mpv; }
static std::string Env( const char *n ) { const char *v = getenv( n ); return v ? v : ""; }
static void Add( std::vector<PlayerChoice> &out, PlayerKind k, const std::string &exe, const std::string &label ) { if ( !IsExecutable( exe ) ) return; for ( auto &o : out ) if ( o.exe == exe ) return; PlayerChoice c; c.kind = k; c.exe = exe; c.label = label; out.push_back( c ); }
static void InPath( std::vector<PlayerChoice> &out, PlayerKind k, const char *name, const std::string &label ) {
	std::string path = Env( "PATH" );
#ifdef _WIN32
	const char sep = ';'; std::string fn = std::string( name ) + ".exe", d = "\\";
#else
	const char sep = ':'; std::string fn = name, d = "/";
#endif
	size_t i = 0; while ( i <= path.size() ) { size_t j = path.find( sep, i ); if ( j == std::string::npos ) j = path.size(); if ( j > i ) Add( out, k, path.substr( i, j - i ) + d + fn, label ); i = j + 1; }
}
std::vector<PlayerChoice> DetectPlayers() {
	std::vector<PlayerChoice> o; std::string pf = Env( "ProgramFiles" ), pf86 = Env( "ProgramFiles(x86)" ), la = Env( "LOCALAPPDATA" ), up = Env( "USERPROFILE" ), home = Env( "HOME" );
#ifdef _WIN32
	for ( auto &base : std::vector<std::string>{ up + "\\AnimePlayer", up + "\\Desktop\\AnimePlayer", up + "\\Downloads\\AnimePlayer", "C:\\AnimePlayer", pf + "\\AnimePlayer", la + "\\AnimePlayer", la + "\\Programs\\AnimePlayer" } ) Add( o, PlayerKind::Mpv, base + "\\mpvnet.exe", "AnimePlayer" );
	Add( o, PlayerKind::Mpv, la + "\\Programs\\mpv.net\\mpvnet.exe", "mpv.net" ); Add( o, PlayerKind::Mpv, pf + "\\mpv.net\\mpvnet.exe", "mpv.net" ); Add( o, PlayerKind::Mpv, pf + "\\mpv\\mpv.exe", "mpv" ); Add( o, PlayerKind::Mpv, up + "\\scoop\\apps\\mpv\\current\\mpv.exe", "mpv (scoop)" ); Add( o, PlayerKind::Mpv, "C:\\mpv\\mpv.exe", "mpv" );
	InPath( o, PlayerKind::Mpv, "mpv", "mpv" ); InPath( o, PlayerKind::Mpv, "mpvnet", "mpv.net" );
	Add( o, PlayerKind::Vlc, pf + "\\VideoLAN\\VLC\\vlc.exe", "VLC" ); Add( o, PlayerKind::Vlc, pf86 + "\\VideoLAN\\VLC\\vlc.exe", "VLC" ); Add( o, PlayerKind::Vlc, "C:\\Program Files\\VideoLAN\\VLC\\vlc.exe", "VLC" ); InPath( o, PlayerKind::Vlc, "vlc", "VLC" );
#else
	InPath( o, PlayerKind::Mpv, "mpv", "mpv" ); Add( o, PlayerKind::Mpv, "/usr/bin/mpv", "mpv" ); Add( o, PlayerKind::Vlc, "/usr/bin/vlc", "VLC" ); InPath( o, PlayerKind::Vlc, "vlc", "VLC" ); ( void )pf; ( void )pf86; ( void )la; ( void )up; ( void )home;
#endif
	return o;
}
static std::string Trim( std::string s ) { size_t a = s.find_first_not_of( " \t\r\n\"'" ), b = s.find_last_not_of( " \t\r\n\"'" ); return a == std::string::npos ? std::string() : s.substr( a, b - a + 1 ); }
static std::string ConfValue( const std::string &file, const std::string &key ) {
	std::ifstream f( file ); std::string line, v; while ( std::getline( f, line ) ) { size_t h = line.find( '#' ); if ( h != std::string::npos ) line.erase( h ); size_t eq = line.find( '=' ); if ( eq == std::string::npos ) continue; if ( Trim( line.substr( 0, eq ) ) == key ) v = Trim( line.substr( eq + 1 ) ); } return v;
}
std::string MpvConfiguredIpc( const std::string &exe ) {
	size_t s = exe.find_last_of( "/\\" ); std::string dir = s == std::string::npos ? "." : exe.substr( 0, s ); for ( const char *rel : { "/portable_config/mpv.conf", "/mpv.conf", "/config/mpv.conf" } ) { std::string v = ConfValue( dir + rel, "input-ipc-server" ); if ( !v.empty() ) return v; }
	std::string ad = Env( "APPDATA" ), home = Env( "HOME" ); for ( auto &c : std::vector<std::string>{ ad + "\\mpv\\mpv.conf", ad + "\\mpv.net\\mpv.conf", home + "/.config/mpv/mpv.conf" } ) { std::string v = ConfValue( c, "input-ipc-server" ); if ( !v.empty() ) return v; } return "";
}
std::vector<std::string> MpvAttachCandidates() {
#ifdef _WIN32
	return { "\\\\.\\pipe\\animeplayer-mpv", "\\\\.\\pipe\\mpvsocket", "\\\\.\\pipe\\mpv", "\\\\.\\pipe\\mpvnet" };
#else
	return { "/tmp/mpvsocket", "/tmp/mpv-socket", Env( "XDG_RUNTIME_DIR" ) + "/mpv.sock" };
#endif
}
static LaunchResult Fail( const std::string &e ) { LaunchResult r; r.error = e; return r; }
LaunchResult AttachMpv( const std::string &ipc, const PlayerEvents &ev ) {
	std::vector<std::string> cands = ipc.empty() ? MpvAttachCandidates() : std::vector<std::string>{ ipc }; std::string err;
	for ( auto &c : cands ) { auto s = LineSocket::ConnectLocal( c, ipc.empty() ? 300 : 3000, err ); if ( !s ) continue; LaunchResult r; r.player = MpvPlayer::Open( s, ev, "mpv (" + c + ")" ); r.describe = r.player->Describe(); return r; }
	return Fail( ipc.empty() ? "No open mpv player found. Open your player first, or let GameLink start it." : "Could not reach the player at " + ipc + ( err.empty() ? "" : " (" + err + ")" ) );
}
LaunchResult LaunchPlayer( const PlayerChoice &c, const std::string &file, const PlayerEvents &ev, int timeoutMs ) {
	if ( !IsExecutable( c.exe ) ) return Fail( "The player is not there: " + c.exe );
	LaunchResult r; r.process = std::make_shared<Process>(); std::string err;
	if ( c.kind == PlayerKind::Mpv ) {
		std::string ipc = c.ipcPath.empty() ? MpvConfiguredIpc( c.exe ) : c.ipcPath; std::vector<std::string> args; bool ours = false;
		if ( ipc.empty() ) { ipc = LocalIpcPath( "mpv" ); ours = true; }
		if ( ours || !c.ipcPath.empty() ) args.push_back( "--input-ipc-server=" + ipc );   // a player whose own config already names a pipe keeps it: other tools of the user (a library app) may be using it
		for ( auto &a : c.extraArgs ) args.push_back( a ); if ( !file.empty() ) args.push_back( file );
		if ( !r.process->Start( c.exe, args, err ) ) return Fail( err );
		auto s = LineSocket::ConnectLocal( ipc, timeoutMs, err ); if ( !s ) { r.process->Kill(); return Fail( err ); }
		r.player = MpvPlayer::Open( s, ev, ( c.label.empty() ? std::string( "mpv" ) : c.label ) + " (" + ipc + ")" ); r.describe = r.player->Describe(); return r;
	}
	std::string intf; if ( !VlcPlayer::InstallScript( c.exe, intf, err ) ) return Fail( err );
	int port = VlcPlayer::PickPort(); std::vector<std::string> args = VlcPlayer::LaunchArgs( c.exe, intf, port, file ); for ( auto &a : c.extraArgs ) args.push_back( a );
	if ( !r.process->Start( c.exe, args, err ) ) return Fail( err );
	std::shared_ptr<LineSocket> s; auto t0 = std::chrono::steady_clock::now();
	while ( !s ) { s = LineSocket::ConnectTcp( "127.0.0.1", port, 300, err ); if ( s ) break; if ( !r.process->Running() ) return Fail( "VLC closed before it was ready." ); if ( std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds( timeoutMs ) ) { r.process->Kill(); return Fail( "VLC did not start its Syncplay interface (is this VLC 2.2.1 or newer?)." ); } std::this_thread::sleep_for( std::chrono::milliseconds( 200 ) ); }
	r.player = VlcPlayer::Open( s, ev, port ); r.describe = "VLC (port " + std::to_string( port ) + ")"; return r;
}
}

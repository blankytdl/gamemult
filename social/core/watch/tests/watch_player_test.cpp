// Real players, real sockets: two WatchSessions (one hosts, one joins) each drive a REAL mpv (headless) or a REAL VLC on the same file.
//   watch_player_test mpv <media> | vlc <media>   - exit 0 and "N checks, 0 failed" when the players really stay in step
#include "../watch_session.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
using namespace gl::social::core::watch;
static int g_checks = 0, g_fail = 0;
#define CHECK( c ) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "FAIL line %d  %s\n", __LINE__, #c ); } } while ( 0 )
static void Sleep( double s ) { std::this_thread::sleep_for( std::chrono::milliseconds( (int)( s * 1000 ) ) ); }
template <class F> static bool WaitFor( F f, double sec ) { auto t0 = std::chrono::steady_clock::now(); while ( std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count() < sec ) { if ( f() ) return true; Sleep( 0.1 ); } return f(); }
int main( int argc, char **argv ) {
	if ( argc < 3 ) return 2; std::string kind = argv[1], media = argv[2]; bool vlc = kind == "vlc";
	PlayerChoice pc; pc.kind = vlc ? PlayerKind::Vlc : PlayerKind::Mpv; pc.exe = vlc ? "/usr/bin/vlc" : "/usr/bin/mpv";
	if ( vlc ) pc.extraArgs = { "-I", "dummy", "--no-video", "--aout=dummy" }; else pc.extraArgs = { "--vo=null", "--ao=null", "--idle=yes", "--force-window=no", "--no-terminal" };
	std::vector<std::string> events; WatchSession::Events ev; ev.event = []( const ClientEvent &e ) { if ( e.kind == ClientEvent::Message || e.kind == ClientEvent::Error || e.kind == ClientEvent::Warning ) printf( "   [ev] %s\n", e.text.c_str() ); };
	WatchSession host( ev ), guest( ev ); SessionConfig hc, gc; hc.username = "host"; hc.room = "movie night"; gc.username = "guest"; gc.room = "movie night"; std::string err;
	CHECK( host.Host( "127.0.0.1", 0, "s3cret", hc, err ) ); if ( g_fail ) { printf( "host failed: %s\n", err.c_str() ); return 1; } int port = host.Info().port; CHECK( port > 0 );
	gc.password = "s3cret"; CHECK( guest.Join( "127.0.0.1", port, gc, err ) );
	CHECK( WaitFor( [&] { return host.Info().snap.connected && guest.Info().snap.connected; }, 5 ) ); CHECK( host.Info().serverUsers.size() == 2 );
	// a wrong password is refused
	{ WatchSession bad( ev ); SessionConfig bc; bc.username = "mallory"; bc.room = "movie night"; bc.password = "nope"; bc.reconnectTries = 0; bad.Join( "127.0.0.1", port, bc, err ); Sleep( 1 ); CHECK( !bad.Info().snap.connected ); CHECK( host.Info().serverUsers.size() == 2 ); }
	// both start a real player on the same file
	CHECK( host.StartPlayer( pc, media, err ) ); if ( !err.empty() ) printf( "host player: %s\n", err.c_str() ); err.clear(); CHECK( guest.StartPlayer( pc, media, err ) ); if ( !err.empty() ) printf( "guest player: %s\n", err.c_str() );
	CHECK( WaitFor( [&] { return host.Info().snap.hasFile && guest.Info().snap.hasFile; }, 15 ) ); auto hi = host.Info(), gi = guest.Info();
	printf( "host player: %s | file %s %.1fs size %lld\n", hi.playerText.c_str(), hi.snap.file.name.c_str(), hi.snap.file.duration, (long long)hi.snap.file.size.n );
	CHECK( hi.snap.file.duration > 100 ); CHECK( hi.snap.file.size.n > 0 ); CHECK( WaitFor( [&] { auto s = host.Info().snap; for ( auto &u : s.users ) if ( u.name == "guest" && u.hasFile && u.sameFile ) return true; return false; }, 6 ) );
	CHECK( WaitFor( [&] { auto s = guest.Info().snap; return !s.users.empty(); }, 2 ) );
	// Syncplay's rule (default): nobody starts the video until everybody is READY
	host.SetReady( true ); guest.SetReady( true ); Sleep( 1 );
	// the host presses play: the guest's REAL player must start and stay in step
	host.ControlPause( false ); CHECK( WaitFor( [&] { return !guest.Info().playerPaused && !host.Info().playerPaused; }, 8 ) ); Sleep( 4 );
	{ auto h = host.Info(), g = guest.Info(); printf( "playing: host %.2f guest %.2f (room %.2f)\n", h.playerPos, g.playerPos, h.snap.position ); CHECK( h.playerPos > 2 ); CHECK( std::fabs( h.playerPos - g.playerPos ) < 1.5 ); }
	// the guest jumps ahead: the host follows
	guest.ControlSeek( 200 ); CHECK( WaitFor( [&] { return std::fabs( host.Info().playerPos - 201 ) < 3; }, 8 ) ); { auto h = host.Info(), g = guest.Info(); printf( "after seek: host %.2f guest %.2f\n", h.playerPos, g.playerPos ); CHECK( std::fabs( h.playerPos - g.playerPos ) < 2.0 ); }
	// the guest pauses: the host pauses at the same place
	guest.ControlPause( true ); CHECK( WaitFor( [&] { return host.Info().playerPaused && guest.Info().playerPaused; }, 8 ) ); Sleep( 1 ); { auto h = host.Info(), g = guest.Info(); printf( "paused: host %.2f guest %.2f\n", h.playerPos, g.playerPos ); CHECK( std::fabs( h.playerPos - g.playerPos ) < 1.5 ); }
	// chat goes through
	std::vector<std::string> chats; { WatchSession::Events e2; e2.event = [&]( const ClientEvent &e ) { if ( e.kind == ClientEvent::Chat ) chats.push_back( e.user + ":" + e.text ); }; WatchSession third( e2 ); SessionConfig tc; tc.username = "third"; tc.room = "movie night"; tc.password = "s3cret"; CHECK( third.Join( "127.0.0.1", port, tc, err ) ); Sleep( 1 ); guest.SendChat( "hello room" ); Sleep( 1 ); CHECK( !chats.empty() && chats.back() == "guest:hello room" ); CHECK( host.Info().serverUsers.size() == 3 ); }
	Sleep( 1 ); CHECK( host.Info().serverUsers.size() == 2 );   // the third left: gone from the room
	// a player that is closed by the person: the session notices and the room goes on
	guest.ClosePlayer( true ); Sleep( 1.5 ); CHECK( !guest.Info().playerRunning ); CHECK( guest.Info().snap.connected ); CHECK( host.Info().serverUsers.size() == 2 );
	// leave: the host's room is gone, the player we started is left open (here: we close it ourselves)
	guest.Leave(); Sleep( 0.5 ); CHECK( host.Info().serverUsers.size() == 1 ); host.ClosePlayer( true ); host.Leave();
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

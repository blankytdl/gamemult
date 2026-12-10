// Watch together over a VPN-backed session: the room server and its guests when the GameLink address changes (adapter restarts, the External VLAN
// connection drops and comes back on another virtual-LAN address). Real loopback sockets, no player, no Qt. Uses 127.0.0.2-5 as stand-ins for
// virtual-LAN addresses (the whole 127.0.0.0/8 range answers on Linux and Windows; macOS would need aliases).
//   watch_session_net_test   - exit 0 and "N checks, 0 failed"
#include "../watch_session.h"
#include <chrono>
#include <cstdio>
#include <thread>
using namespace gl::social::core::watch;
static int g_checks = 0, g_fail = 0;
#define CHECK( c ) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "FAIL line %d  %s\n", __LINE__, #c ); } } while ( 0 )
template <class F> static bool WaitFor( F f, double sec ) { auto t0 = std::chrono::steady_clock::now(); while ( std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count() < sec ) { if ( f() ) return true; std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) ); } return f(); }
static bool Connected( WatchSession &s ) { return s.Info().snap.connected; }
static SessionConfig Cfg( const char *name, const char *pw, int tries, double delay ) { SessionConfig c; c.username = name; c.room = "movie night"; c.password = pw; c.reconnectTries = tries; c.reconnectDelay = delay; return c; }
int main() {
	WatchSession host( {} ), a( {} ), b( {} ); std::string err;
	// 1. a room on the first address, two guests
	CHECK( host.Host( "127.0.0.2", 0, "pw", Cfg( "host", "pw", 10, 0.2 ), err ) ); int p1 = host.Info().port; CHECK( p1 > 0 ); CHECK( host.Info().address == "127.0.0.2" );
	CHECK( a.Join( "127.0.0.2", p1, Cfg( "anna", "pw", 3, 0.2 ), err ) ); CHECK( b.Join( "127.0.0.2", p1, Cfg( "ben", "pw", 3, 0.2 ), err ) );
	CHECK( WaitFor( [&] { return Connected( host ) && Connected( a ) && Connected( b ) && host.Info().serverUsers.size() == 3; }, 5 ) );
	host.SetPlaylist( { "ep1.mkv", "ep2.mkv" } ); CHECK( WaitFor( [&] { return a.Info().snap.playlist.size() == 2 && b.Info().snap.playlist.size() == 2; }, 3 ) );
	a.SetReady( true ); CHECK( WaitFor( [&] { for ( auto &u : host.Info().serverUsers ) if ( u.name == "anna" ) return u.ready == 1; return false; }, 3 ) ) ;
	// 2. an address this PC does not have: a clear refusal naming it, nothing left running
	{ WatchSession x( {} ); std::string e2; CHECK( !x.Host( "10.250.250.1", 0, "pw", Cfg( "x", "pw", 1, 0.1 ), e2 ) ); CHECK( e2.find( "10.250.250.1" ) != std::string::npos ); CHECK( !x.Active() ); }
	// 3. the host's GameLink address changes: the room server moves, the room (playlist) survives, the host is back in its own room
	CHECK( host.Rebind( "127.0.0.2", err ) );                                                      // same address: nothing to do
	CHECK( host.Rebind( "127.0.0.3", err ) ); auto hi = host.Info(); CHECK( hi.address == "127.0.0.3" ); CHECK( hi.port > 0 ); CHECK( hi.hosting );
	CHECK( WaitFor( [&] { return Connected( host ) && host.Info().snap.playlist.size() == 2; }, 5 ) );
	CHECK( host.Info().phase == SessionInfo::Connected );
	// the guests lost the old address; they do NOT magically find the new one, they are told by the next invitation (Retarget)
	CHECK( WaitFor( [&] { auto p = a.Info().phase; return p == SessionInfo::Reconnecting || p == SessionInfo::Failed; }, 3 ) );
	CHECK( a.Retarget( "127.0.0.3", hi.port, err ) ); CHECK( b.Retarget( "127.0.0.3", hi.port, err ) );
	CHECK( WaitFor( [&] { return Connected( a ) && Connected( b ) && host.Info().serverUsers.size() == 3; }, 5 ) );
	CHECK( a.Info().snap.playlist.size() == 2 ); CHECK( host.Info().serverUsers.size() == 3 );                       // exactly three people: no ghost of the host's old connection, no duplicate guest
	int names = 0; for ( auto &u : host.Info().serverUsers ) if ( u.name == "host" || u.name == "anna" || u.name == "ben" ) names++; CHECK( names == 3 );
	// 4. a guest that gave up while the host was away comes back from Failed with the next invitation
	{ WatchSession c( {} ); CHECK( c.Join( "127.0.0.3", hi.port, Cfg( "cara", "pw", 1, 0.1 ), err ) ); CHECK( WaitFor( [&] { return Connected( c ); }, 5 ) );
		CHECK( host.Rebind( "127.0.0.4", err ) ); int p3 = host.Info().port; CHECK( WaitFor( [&] { return c.Info().phase == SessionInfo::Failed; }, 5 ) );   // 1 try, then it stops
		CHECK( c.Retarget( "127.0.0.4", p3, err ) ); CHECK( WaitFor( [&] { return Connected( c ); }, 5 ) ); CHECK( c.Info().phase == SessionInfo::Connected ); a.Retarget( "127.0.0.4", p3, err ); b.Retarget( "127.0.0.4", p3, err ); WaitFor( [&] { return Connected( a ) && Connected( b ); }, 5 ); c.Leave(); }
	// 5. Retarget towards a host that is not there yet: it keeps retrying and connects once the host appears
	{ WatchSession d( {} ); CHECK( d.Join( "127.0.0.4", host.Info().port, Cfg( "dora", "pw", 40, 0.1 ), err ) ); CHECK( WaitFor( [&] { return Connected( d ); }, 5 ) );
		CHECK( host.Rebind( "127.0.0.5", err ) ); int p4 = host.Info().port; CHECK( WaitFor( [&] { return d.Info().phase != SessionInfo::Connected; }, 3 ) );
		CHECK( d.Retarget( "127.0.0.5", p4, err ) ); CHECK( WaitFor( [&] { return Connected( d ); }, 5 ) ); d.Leave(); a.Retarget( "127.0.0.5", p4, err ); b.Retarget( "127.0.0.5", p4, err ); WaitFor( [&] { return Connected( a ) && Connected( b ); }, 5 ); }
	// 6. misuse is refused, not crashed
	CHECK( !host.Retarget( "127.0.0.9", 1, err ) ); CHECK( !a.Rebind( "127.0.0.9", err ) );
	// 7. the new address cannot be bound (the adapter vanished again): a clear failure, the session says so
	CHECK( !host.Rebind( "10.250.250.2", err ) ); CHECK( err.find( "10.250.250.2" ) != std::string::npos ); CHECK( host.Info().phase == SessionInfo::Failed ); CHECK( !host.Info().error.empty() );
	host.Leave(); a.Leave(); b.Leave(); CHECK( !host.Active() );
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

// Command-line peer built on gl::Transport, used by the end-to-end tests (services/server/client_test.go).
//   gl_peer --host H --port P [--pin CAHEX] [--id FILE] [--relay-only] [--no-turn]
//           (--listen [--hold SEC] | --connect PEERHEX [--connect-after SEC])
// Output lines: ID <hex> | READY | CONNECTED <peer> relayed=0|1 | OK | STATS ping=.. quality=.. relayed=.. | REFRESHES n | ERROR <why>
#include <gl/transport.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
using namespace gl;

int main( int argc, char **argv ) {
	TransportOptions o; bool listen = false; std::string connect; int hold = 0, connectAfter = 0;
	for ( int i = 1; i < argc; i++ ) {
		std::string a = argv[i]; auto next = [&] { return i + 1 < argc ? std::string( argv[++i] ) : std::string(); };
		if ( a == "--host" ) o.host = next(); else if ( a == "--port" ) o.port = atoi( next().c_str() ); else if ( a == "--pin" ) o.pinnedCaPubHex = next();
		else if ( a == "--id" ) o.identityPath = next(); else if ( a == "--relay-only" ) o.relayOnly = true; else if ( a == "--no-turn" ) o.useTurn = false;
		else if ( a == "--refresh-percent" ) o.refreshPercent = atoi( next().c_str() ); else if ( a == "--listen" ) listen = true; else if ( a == "--hold" ) hold = atoi( next().c_str() );
		else if ( a == "--connect" ) connect = next(); else if ( a == "--connect-after" ) connectAfter = atoi( next().c_str() );
	}
	Transport t; std::atomic<int> state{ 0 }; std::atomic<unsigned> conn{ 0 }; std::atomic<bool> gotEcho{ false };
	t.SetCallbacks(
		[&]( HSteamNetConnection c, const std::string &peer, bool relayed ) { printf( "CONNECTED %s relayed=%d\n", peer.c_str(), relayed ? 1 : 0 ); fflush( stdout ); conn = c; state = 1; },
		[&]( HSteamNetConnection c, const std::string &, const uint8_t *d, size_t n ) {
			if ( getenv( "GL_PEER_DEBUG" ) ) { fprintf( stderr, "[peer] msg %zu bytes listen=%d\n", n, listen ? 1 : 0 ); }
			if ( listen ) t.Send( c, d, n, true );                       // echo server
			else if ( n == 5 && !memcmp( d, "hello", 5 ) ) gotEcho = true; },
		[&]( HSteamNetConnection, const std::string &, const std::string &why ) { printf( "CLOSED %s\n", why.c_str() ); fflush( stdout ); if ( state != 3 ) state = 2; } );
	std::string err; if ( !t.Start( o, err ) ) { printf( "ERROR %s\n", err.c_str() ); fflush( stdout ); return 1; }
	printf( "ID %s\n", t.MyId().c_str() ); fflush( stdout );
	auto t0 = std::chrono::steady_clock::now(); auto el = [&] { return (int)std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count(); };
	if ( listen ) {
		if ( !t.Listen() ) { printf( "ERROR listen failed\n" ); return 1; }
		printf( "READY\n" ); fflush( stdout );
		int limit = hold > 0 ? hold * 1000 : 15000;
		while ( el() < limit ) { std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) ); if ( hold == 0 && gotEcho ) break; if ( hold == 0 && state == 1 && el() > 200 ) { /* echo server stays until client leaves */ } if ( hold == 0 && state == 2 ) break; }
		printf( "REFRESHES %d\n", t.Refreshes() ); t.Stop(); return 0;
	}
	while ( el() < connectAfter * 1000 ) std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) );
	auto c = t.Connect( connect ); if ( c == k_HSteamNetConnection_Invalid ) { printf( "ERROR bad peer id\n" ); return 1; }
	int started = el(); bool sent = false, stats = false;
	while ( el() - started < 15000 ) {
		if ( state == 1 && !sent ) { bool ok = t.Send( conn, "hello", 5, true ); if ( getenv( "GL_PEER_DEBUG" ) ) fprintf( stderr, "[peer] send ok=%d conn=%u\n", ok ? 1 : 0, (unsigned)conn ); sent = true; }
		if ( state == 1 && gotEcho && !stats ) { std::this_thread::sleep_for( std::chrono::milliseconds( 700 ) ); PeerStats ps; if ( t.GetStats( conn, ps ) ) printf( "STATS ping=%d quality=%.2f relayed=%d\n", ps.pingMs, ps.quality, ps.relayed ? 1 : 0 ); printf( "OK\n" ); printf( "REFRESHES %d\n", t.Refreshes() ); fflush( stdout ); state = 3; t.Stop(); return 0; }
		if ( state == 2 ) { printf( "ERROR connection failed\n" ); fflush( stdout ); t.Stop(); return 2; }
		std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
	}
	printf( "ERROR timeout\n" ); fflush( stdout ); t.Stop(); return 3;
}

// Test tool: lets the C++ client and server talk to a REAL Syncplay (Python) over TCP.
//   watch_interop server <ip> <port> [password]           a SyncServer on a TcpLineServer (stock Syncplay clients join it)
//   watch_interop client <host> <port> <room> <name> [password] [file]   a SyncClient with a pretend player; stdin: play | pause | seek N | ready | chat TEXT | quit
// Every event is printed as "EV <kind> <text>" and every 2 s "POS <paused> <pos>" so a script can check it.
#include "../watch_client.h"
#include "../watch_io.h"
#include "../watch_server.h"
#include <chrono>
#include <cstdio>
#include <iostream>
#include <map>
#include <mutex>
using namespace gl::social::core::watch;
struct Pretend : PlayerPort {
	std::mutex mu; double pos = 0, speed = 1, at = WallSeconds(); bool paused = true; SyncClient *c = nullptr;
	void Adv() { double n = WallSeconds(); if ( !paused ) pos += ( n - at ) * speed; at = n; }
	void SetPaused( bool p ) override { Adv(); paused = p; } void SetPosition( double s ) override { Adv(); pos = s; } void SetSpeed( double r ) override { Adv(); speed = r; }
	void OpenFile( const std::string & ) override {} void ShowOsd( const std::string &, int ) override {} std::string Name() const override { return "pretend"; }
	void AskStatus() override { Adv(); c->PlayerStatus( paused, pos ); }
};
int main( int argc, char **argv ) {
	setvbuf( stdout, nullptr, _IOLBF, 0 ); if ( argc < 4 ) return 2; std::string mode = argv[1];
	if ( mode == "server" ) {
		ServerConfig sc; if ( argc > 4 ) sc.password = argv[4]; std::mutex mu; std::map<int, std::shared_ptr<LineSocket>> socks; int next = 1;
		SyncServer srv( sc, [&]( int id, const std::string &l ) { auto it = socks.find( id ); if ( it != socks.end() ) it->second->Send( l + "\r" ); }, [&]( int id ) { auto it = socks.find( id ); if ( it != socks.end() ) it->second->Close(); } );
		TcpLineServer ls; std::string err; if ( !ls.Listen( argv[2], atoi( argv[3] ), [&]( std::shared_ptr<LineSocket> s ) { int id; { std::lock_guard<std::mutex> g( mu ); id = next++; socks[id] = s; srv.Connect( id ); }
			s->Start( [&, id]( const std::string &l ) { std::lock_guard<std::mutex> g( mu ); srv.Line( id, l ); }, [&, id] { std::lock_guard<std::mutex> g( mu ); srv.Disconnect( id ); socks.erase( id ); } ); }, err ) ) { printf( "LISTEN-FAILED %s\n", err.c_str() ); return 1; }
		printf( "LISTENING %d\n", ls.Port() ); for ( ;; ) { std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) ); std::lock_guard<std::mutex> g( mu ); srv.Tick(); static int n = 0; if ( ++n % 20 == 0 ) { for ( auto &u : srv.Users() ) printf( "USER %s %s %s %d\n", u.room.c_str(), u.name.c_str(), u.hasFile ? u.file.name.c_str() : "-", u.ready ); for ( auto &r : srv.Rooms() ) printf( "ROOM %s %s %.1f\n", r.name.c_str(), r.paused ? "paused" : "playing", r.position ); } }
	}
	if ( argc < 6 ) return 2; std::string err; auto sock = LineSocket::ConnectTcp( argv[2], atoi( argv[3] ), 3000, err ); if ( !sock ) { printf( "CONNECT-FAILED %s\n", err.c_str() ); return 1; }
	std::mutex mu; Pretend pl; ClientConfig cc; cc.room = argv[4]; cc.username = argv[5]; if ( argc > 6 ) cc.password = argv[6];
	SyncClient::IO io; io.send = [&]( const std::string &l ) { return sock->Send( l + "\r" ); }; io.drop = [&] { sock->Close(); }; io.event = []( const ClientEvent &e ) { static const char *k[] = { "Connected", "Disconnected", "Users", "Message", "Warning", "Error", "Chat", "Playlist", "Ready", "State" }; if ( e.kind != ClientEvent::State ) printf( "EV %s %s%s%s\n", k[e.kind], e.user.c_str(), e.user.empty() ? "" : ": ", e.text.c_str() ); };
	io.resolveFile = []( const std::string &f ) { return "/tmp/" + f; }; SyncClient cl( cc, io ); pl.c = &cl; cl.SetPlayer( &pl );
	sock->Start( [&]( const std::string &l ) { std::lock_guard<std::mutex> g( mu ); cl.OnLine( l ); }, [&] { std::lock_guard<std::mutex> g( mu ); cl.OnTransportClosed(); printf( "CLOSED\n" ); exit( 0 ); } );
	{ std::lock_guard<std::mutex> g( mu ); cl.Start(); if ( argc > 7 ) { pl.paused = true; cl.PlayerFile( argv[7], 600, std::string( "/tmp/" ) + argv[7], 5000000 ); } }
	std::thread tick( [&] { int n = 0; for ( ;; ) { std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) ); std::lock_guard<std::mutex> g( mu ); cl.Tick(); if ( ++n % 20 == 0 ) { pl.Adv(); printf( "POS %s %.2f speed=%.2f\n", pl.paused ? "paused" : "playing", pl.pos, pl.speed ); } } } ); tick.detach();
	std::string line; while ( std::getline( std::cin, line ) ) { std::lock_guard<std::mutex> g( mu ); pl.Adv();
		if ( line == "play" ) { pl.paused = false; } else if ( line == "pause" ) { pl.paused = true; } else if ( line.rfind( "seek ", 0 ) == 0 ) { pl.pos = atof( line.c_str() + 5 ); } else if ( line == "ready" ) cl.SetReady( true ); else if ( line.rfind( "chat ", 0 ) == 0 ) cl.SendChat( line.substr( 5 ) ); else if ( line == "quit" ) break; }
	return 0;
}

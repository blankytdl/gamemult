// Test program: a full GameLink virtual-LAN node (Transport + Session + Router) with a FAKE adapter driven over
// stdin/stdout, used by services/server/vlan_e2e_test.go.
//   gl_vlan_peer --host H --port P [--pin CAHEX] [--id FILE] (--vhost | --vjoin HOSTKEY)
// stdin : PKT <hex>   (inject an IPv4 packet as if a local game sent it)   |  QUIT
// stdout: ID <hex> | EV <event> | RX <hex> t=<wall-clock microseconds> | ERROR <why>
#include <gl/engine.h>
#include <gl/session.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <thread>
using namespace gl;

struct FakeIO : vlan::PacketIO {
	std::mutex mu; std::condition_variable cv; std::deque<std::vector<uint8_t>> q; bool closed = false;
	int Read( uint8_t *buf, size_t cap, int timeoutMs ) override {
		std::unique_lock<std::mutex> l( mu ); cv.wait_for( l, std::chrono::milliseconds( timeoutMs ), [&] { return !q.empty() || closed; } );
		if ( !q.empty() ) { auto p = std::move( q.front() ); q.pop_front(); if ( p.size() > cap ) return 0; memcpy( buf, p.data(), p.size() ); return (int)p.size(); }
		return closed ? -1 : 0;
	}
	bool Write( const uint8_t *p, size_t n ) override {
		long long us = std::chrono::duration_cast<std::chrono::microseconds>( std::chrono::system_clock::now().time_since_epoch() ).count();
		std::string h = ToHex( p, n ); static std::mutex om; std::lock_guard<std::mutex> g( om ); printf( "RX %s t=%lld\n", h.c_str(), us ); fflush( stdout ); return true;
	}
};
static std::vector<uint8_t> FromHex( const std::string &s ) { std::vector<uint8_t> v; for ( size_t i = 0; i + 1 < s.size(); i += 2 ) v.push_back( (uint8_t)strtol( s.substr( i, 2 ).c_str(), nullptr, 16 ) ); return v; }

int main( int argc, char **argv ) {
	TransportOptions o; bool vhost = false; std::string vjoin, engineHost, engineJoin;
	for ( int i = 1; i < argc; i++ ) { std::string a = argv[i]; auto next = [&] { return i + 1 < argc ? std::string( argv[++i] ) : std::string(); };
		if ( a == "--host" ) o.host = next(); else if ( a == "--port" ) o.port = atoi( next().c_str() ); else if ( a == "--pin" ) o.pinnedCaPubHex = next();
		else if ( a == "--id" ) o.identityPath = next(); else if ( a == "--vhost" ) vhost = true; else if ( a == "--vjoin" ) vjoin = next();
		else if ( a == "--engine-host" ) engineHost = next(); else if ( a == "--engine-join" ) engineJoin = next(); }
	if ( !engineHost.empty() || !engineJoin.empty() ) {   // full flow through gl::Engine: invite in/out, server probing, pinned CA
		FakeIO eio; EngineOptions eo; eo.identityPath = o.identityPath; eo.inviteValiditySec = 3600;
		eo.onEvent = []( const std::string &e ) { static std::mutex m; std::lock_guard<std::mutex> g( m ); printf( "EV %s\n", e.c_str() ); fflush( stdout ); };
		Engine eng( eio, eo ); std::string err, code;
		if ( !engineHost.empty() ) {
			std::vector<std::string> servers; size_t p = 0; while ( p <= engineHost.size() ) { size_t c = engineHost.find( ',', p ); servers.push_back( engineHost.substr( p, c == std::string::npos ? c : c - p ) ); if ( c == std::string::npos ) break; p = c + 1; }
			if ( !eng.Host( servers, code, err ) ) { printf( "ERROR %s\n", err.c_str() ); fflush( stdout ); return 1; }
			printf( "INVITE %s\n", code.c_str() );
		} else if ( !eng.Join( engineJoin, err ) ) { printf( "ERROR %s\n", err.c_str() ); fflush( stdout ); return 1; }
		printf( "ID %s\n", eng.MyId().c_str() ); fflush( stdout );
		std::string line; while ( std::getline( std::cin, line ) ) {
			if ( line.rfind( "PKT ", 0 ) == 0 ) { std::lock_guard<std::mutex> g( eio.mu ); eio.q.push_back( FromHex( line.substr( 4 ) ) ); eio.cv.notify_all(); }
			else if ( line == "QUIT" ) break; }
		{ std::lock_guard<std::mutex> g( eio.mu ); eio.closed = true; eio.cv.notify_all(); } eng.Leave(); return 0;
	}
	Transport t; FakeIO io; vlan::SessionConfig sc; sc.isHost = vhost; sc.hostHex = vjoin; sc.unknownPeerGraceMs = 3000;
	sc.onEvent = []( const std::string &e ) { static std::mutex m; std::lock_guard<std::mutex> g( m ); printf( "EV %s\n", e.c_str() ); fflush( stdout ); };
	vlan::Session s( t, io, sc );   // installs the transport callbacks, so it must exist before Start()
	std::string err;
	if ( !t.Start( o, err ) ) { printf( "ERROR %s\n", err.c_str() ); fflush( stdout ); return 1; }
	printf( "ID %s\n", t.MyId().c_str() ); fflush( stdout );
	if ( !s.Start( err ) ) { printf( "ERROR %s\n", err.c_str() ); fflush( stdout ); return 1; }
	std::string line;
	while ( std::getline( std::cin, line ) ) {
		if ( line.rfind( "PKT ", 0 ) == 0 ) { std::lock_guard<std::mutex> g( io.mu ); io.q.push_back( FromHex( line.substr( 4 ) ) ); io.cv.notify_all(); }
		else if ( line == "DROPS" ) { std::string d; for ( auto &kv : s.DropCounts() ) d += " " + kv.first + "=" + std::to_string( kv.second ); printf( "DROPS%s\n", d.c_str() ); fflush( stdout ); }
		else if ( line == "QUIT" ) break;
	}
	{ std::lock_guard<std::mutex> g( io.mu ); io.closed = true; io.cv.notify_all(); }
	s.Stop(); t.Stop(); return 0;
}

// Test program: gl::svc::ServiceCore (the Windows service's whole logic) with a FAKE adapter, driven over stdin/stdout,
// used by services/server/service_e2e_test.go.
//   gl_svc_peer [--id FILE] [--profiles FILE] [--fail-adapter] [--rev-poll MS] [--gbe DIR] [--state FILE] [--games-file FILE] [--steam-root DIR]... [--deny-caller] [--lan-port P] [--lan-target ip:port]...
// stdin : CTL <json request>  (one control-pipe request)  |  PKT <hex> (a local game sends a packet)  |  QUIT
// stdout: RESP <json> | ADAPTER-OPEN <ip> prefix mtu | ADAPTER-CLOSED | RX <hex> | NETSH <args> | CALLER-BEGIN | CALLER-END
#include <gl/service_core.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iostream>
#include <mutex>
using namespace gl;

static std::mutex gOut;
static void Out( const std::string &s ) { std::lock_guard<std::mutex> g( gOut ); printf( "%s\n", s.c_str() ); fflush( stdout ); }
struct FakeIO;
static std::atomic<FakeIO *> gCur{ nullptr };
struct FakeIO : vlan::PacketIO {
	std::mutex mu; std::condition_variable cv; std::deque<std::vector<uint8_t>> q; bool closed = false;
	FakeIO() { gCur = this; } ~FakeIO() { FakeIO *me = this; gCur.compare_exchange_strong( me, nullptr ); Out( "ADAPTER-CLOSED" ); }
	int Read( uint8_t *buf, size_t cap, int timeoutMs ) override {
		std::unique_lock<std::mutex> l( mu ); cv.wait_for( l, std::chrono::milliseconds( timeoutMs ), [&] { return !q.empty() || closed; } );
		if ( !q.empty() ) { auto p = std::move( q.front() ); q.pop_front(); if ( p.size() > cap ) return 0; memcpy( buf, p.data(), p.size() ); return (int)p.size(); }
		return closed ? -1 : 0;
	}
	bool Write( const uint8_t *p, size_t n ) override { Out( "RX " + ToHex( p, n ) ); return true; }
};
static std::vector<uint8_t> FromHex( const std::string &s ) { std::vector<uint8_t> v; for ( size_t i = 0; i + 1 < s.size(); i += 2 ) v.push_back( (uint8_t)strtol( s.substr( i, 2 ).c_str(), nullptr, 16 ) ); return v; }

int main( int argc, char **argv ) {
	svc::ServiceOptions o; bool fail = false, denyCaller = false; std::vector<std::string> roots;
	for ( int i = 1; i < argc; i++ ) { std::string a = argv[i]; auto next = [&] { return i + 1 < argc ? std::string( argv[++i] ) : std::string(); };
		if ( a == "--id" ) o.identityPath = next(); else if ( a == "--profiles" ) o.profilesPath = next(); else if ( a == "--fail-adapter" ) fail = true;
		else if ( a == "--rev-poll" ) o.revocationPollMs = atoi( next().c_str() ); else if ( a == "--gbe" ) o.gbeDir = next(); else if ( a == "--state" ) o.stateFile = next();
		else if ( a == "--games-file" ) o.userGamesFile = next(); else if ( a == "--steam-root" ) roots.push_back( next() ); else if ( a == "--deny-caller" ) denyCaller = true;
		else if ( a == "--lan-port" ) o.lanPort = atoi( next().c_str() ); else if ( a == "--lan-target" ) o.lanTargets.push_back( next() ); }
	o.steamRoots = [roots] { return roots; };
	o.runNetsh = []( const std::vector<std::string> &argv, std::string & ) { std::string l = "NETSH"; for ( auto &a : argv ) l += " " + a; Out( l ); return true; };
	o.beginCaller = [denyCaller] { if ( denyCaller ) return false; Out( "CALLER-BEGIN" ); return true; }; o.endCaller = [] { Out( "CALLER-END" ); };
	o.openAdapter = [fail]( uint32_t ip, int prefix, int mtu, std::string &err ) -> std::unique_ptr<vlan::PacketIO> {
		if ( fail ) { err = "fake adapter failure"; return nullptr; }
		Out( "ADAPTER-OPEN " + vlan::IpToString( ip ) + " " + std::to_string( prefix ) + " " + std::to_string( mtu ) ); return std::make_unique<FakeIO>(); };
	svc::ServiceCore core( o ); Out( "READY" );
	std::string line;
	while ( std::getline( std::cin, line ) ) {
		if ( line == "QUIT" ) break;
		if ( line.rfind( "CTL ", 0 ) == 0 ) { std::string req = line.substr( 4 ); std::thread( [&core, req] { Out( "RESP " + core.Handle( req ) ); } ).detach(); }   // detached: host/join block for seconds
		else if ( line.rfind( "PKT ", 0 ) == 0 ) { auto p = FromHex( line.substr( 4 ) ); if ( auto *f = gCur.load() ) { std::lock_guard<std::mutex> g( f->mu ); f->q.push_back( p ); f->cv.notify_all(); } }
	}
	core.Shutdown(); return 0;
}

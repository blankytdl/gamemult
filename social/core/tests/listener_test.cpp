// The chat listener supervisor: adapter-startup races, retry/back-off, address changes, occupied port vs missing address, recovery.
// Part 1 uses a fake clock and fake sockets (deterministic). Part 2 uses real sockets for the error classification (Linux; Windows needs the manual procedure).
#include "../chat_listener.h"
#include "../local_addrs.h"
#include <cstdio>
using namespace gl::social::core;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
struct Fake {
	int64_t now = 0; std::string readyIp; bool bindSaysNotLocal = false, portBusy = false, denied = false, other = false; int listens = 0, stops = 0; std::vector<std::string> log;
	ListenerOps Ops() {
		ListenerOps o; o.nowMs = [this] { return now; };
		o.addressReady = [this]( const std::string &ip ) { return ip == readyIp; };
		o.stop = [this] { stops++; log.push_back( "stop" ); };
		o.listen = [this]( const std::string &ip, int port ) { listens++; log.push_back( "listen " + ip + ":" + std::to_string( port ) ); ListenResult r;
			if ( bindSaysNotLocal ) { r.status = ListenStatus::AddressNotAvailable; r.osError = 10049; r.message = "not local"; }
			else if ( portBusy ) { r.status = ListenStatus::PortInUse; r.osError = 10048; r.message = "busy"; }
			else if ( denied ) { r.status = ListenStatus::AccessDenied; r.osError = 10013; r.message = "denied"; }
			else if ( other ) { r.status = ListenStatus::Other; r.osError = 1; r.message = "boom"; }
			else r.status = ListenStatus::Ok; return r; };
		return o; }
	void Run( ListenerSupervisor &s, int ms ) { for ( int i = 0; i < ms; i += 50 ) { now += 50; s.Tick(); } }
};
static ListenTarget T( const char *ip, bool up, bool wanted = true, int port = 47630 ) { ListenTarget t; t.ip = ip; t.port = port; t.adapterUp = up; t.wanted = wanted; return t; }

static void TestAdapterRace() {
	printf( "adapter startup race\n" ); Fake f; ListenerSupervisor s( f.Ops() );
	s.SetTarget( T( "10.77.0.1", false ) ); f.Run( s, 1000 );
	CHECK( f.listens == 0, "no bind while the adapter is not up" ); CHECK( s.Status().state == ListenState::WaitingForAdapter );
	s.SetTarget( T( "10.77.0.1", true ) ); f.Run( s, 3000 );
	CHECK( f.listens == 0, "adapter up but address not assigned: still no bind (%d)", f.listens ); CHECK( s.Status().state == ListenState::WaitingForAddress );
	f.readyIp = "10.77.0.1"; f.Run( s, 3000 );
	CHECK( f.listens == 1, "exactly one bind once the address is ready (%d)", f.listens ); CHECK( s.Listening() && s.BoundIp() == "10.77.0.1" );
	f.Run( s, 10000 ); CHECK( f.listens == 1 && f.stops == 0, "no duplicate listener while stable" );
}
static void TestBindDisagrees() {
	printf( "bind disagrees with enumeration, then recovers\n" ); Fake f; f.readyIp = "10.77.0.1"; f.bindSaysNotLocal = true; ListenerSupervisor s( f.Ops() );
	s.SetTarget( T( "10.77.0.1", true ) ); f.Run( s, 20000 );
	CHECK( f.listens >= 3 && f.listens < 40, "retries with back-off, not a tight loop (%d)", f.listens ); CHECK( s.Status().state == ListenState::WaitingForAddress && s.Status().osError == 10049 );
	f.bindSaysNotLocal = false; f.Run( s, 3000 ); CHECK( s.Listening(), "recovers without a restart" );
}
static void TestPortBusyVsAddress() {
	printf( "occupied port is reported differently and recovers\n" ); Fake f; f.readyIp = "10.77.0.1"; f.portBusy = true; ListenerSupervisor s( f.Ops() );
	s.SetTarget( T( "10.77.0.1", true ) ); f.Run( s, 5000 ); CHECK( s.Status().state == ListenState::PortBusy && s.Status().osError == 10048 );
	CHECK( ListenerSupervisor::Describe( s.Status() ).find( "port" ) != std::string::npos );
	f.portBusy = false; f.Run( s, 12000 ); CHECK( s.Listening(), "listens after the port is freed" );
	Fake g; g.readyIp = "10.77.0.1"; g.denied = true; ListenerSupervisor s2( g.Ops() ); s2.SetTarget( T( "10.77.0.1", true ) ); g.Run( s2, 1000 ); CHECK( s2.Status().state == ListenState::Blocked );
	Fake h; h.readyIp = "10.77.0.1"; h.other = true; ListenerSupervisor s3( h.Ops() ); s3.SetTarget( T( "10.77.0.1", true ) ); h.Run( s3, 1000 ); CHECK( s3.Status().state == ListenState::Failed && s3.Status().osError == 1 );
}
static void TestIpChange() {
	printf( "IP change and reconnection\n" ); Fake f; f.readyIp = "10.77.0.1"; ListenerSupervisor s( f.Ops() );
	s.SetTarget( T( "10.77.0.1", true ) ); f.Run( s, 500 ); CHECK( s.Listening() );
	f.readyIp = "10.77.0.2"; s.SetTarget( T( "10.77.0.2", true ) ); f.Run( s, 500 );
	CHECK( s.Listening() && s.BoundIp() == "10.77.0.2" ); bool ok = f.log.size() >= 3 && f.log[f.log.size() - 3] == "listen 10.77.0.1:47630" && f.log[f.log.size() - 2] == "stop" && f.log.back() == "listen 10.77.0.2:47630"; CHECK( ok, "previous listener closed before the next bind" );
	s.SetTarget( T( "10.77.0.2", true, true, 47640 ) ); f.Run( s, 500 ); CHECK( s.Listening() && f.log.back() == "listen 10.77.0.2:47640", "a port change rebinds" );
	s.SetTarget( T( "10.77.0.2", true, false ) ); f.Run( s, 100 ); CHECK( s.Status().state == ListenState::Idle && s.BoundIp().empty(), "session ended: listener closed" );
	f.readyIp = "10.77.0.2"; s.SetTarget( T( "10.77.0.2", true ) ); f.Run( s, 500 ); CHECK( s.Listening(), "listens again when a session returns" );
}
static void TestAddressVanishes() {
	printf( "address vanishes while listening / adapter resets\n" ); Fake f; f.readyIp = "10.77.0.1"; ListenerSupervisor s( f.Ops() );
	s.SetTarget( T( "10.77.0.1", true ) ); f.Run( s, 500 ); CHECK( s.Listening() ); int base = f.listens;
	f.readyIp = ""; f.Run( s, 5000 ); CHECK( !s.Listening() && s.Status().state == ListenState::WaitingForAddress, "detects the vanished address" ); CHECK( f.stops >= 1 );
	f.readyIp = "10.77.0.1"; f.Run( s, 5000 ); CHECK( s.Listening() && f.listens == base + 1, "rebinds once, automatically" );
	s.SetTarget( T( "10.77.0.1", false ) ); f.Run( s, 200 ); CHECK( !s.Listening() && s.Status().state == ListenState::WaitingForAdapter, "adapter down closes the listener" );
	s.SetTarget( T( "10.77.0.1", true ) ); f.Run( s, 500 ); CHECK( s.Listening(), "adapter back up: listening again" );
}
static void TestNoNoticeSpam() {
	printf( "one notification per state change, not per poll\n" ); Fake f; f.readyIp = "10.77.0.1"; f.portBusy = true; ListenerSupervisor s( f.Ops() ); s.SetTarget( T( "10.77.0.1", true ) ); int changes = 0;
	for ( int i = 0; i < 400; i++ ) { f.now += 50; s.SetTarget( T( "10.77.0.1", true ) ); if ( s.Tick() ) changes++; }
	CHECK( changes == 1, "changes=%d", changes ); f.portBusy = false; for ( int i = 0; i < 400; i++ ) { f.now += 50; if ( s.Tick() ) changes++; } CHECK( changes == 2 && s.Listening(), "changes=%d (busy, then listening)", changes );
}
#ifndef _WIN32
static void TestRealSockets() {
	printf( "real sockets: error classification and recovery\n" ); TcpTransport a, b;
	ListenResult r = a.ListenEx( "10.254.254.1", 47630 ); CHECK( r.status == ListenStatus::AddressNotAvailable && r.osError != 0, "status=%d err=%d %s", int( r.status ), r.osError, r.message.c_str() ); CHECK( !a.Listening() );
	r = a.ListenEx( "not-an-ip", 1 ); CHECK( r.status == ListenStatus::BadAddress );
	r = a.ListenEx( "127.0.0.1", 0 ); CHECK( r.ok() && a.Listening() ); int port = a.Port();
	r = b.ListenEx( "127.0.0.1", port ); CHECK( r.status == ListenStatus::PortInUse, "status=%d %s", int( r.status ), r.message.c_str() ); CHECK( r.message.find( "port" ) != std::string::npos );
	// supervisor on real sockets: the port is busy, then released; chat starts by itself
	int64_t clock = 0; ListenerOps o; o.nowMs = [&] { return clock; }; o.addressReady = []( const std::string &ip ) { return HasUsableLocalIpv4( ip ); }; o.stop = [&] { b.StopListening(); }; o.listen = [&]( const std::string &ip, int p ) { return b.ListenEx( ip, p ); };
	ListenerSupervisor s( o ); ListenTarget t; t.ip = "127.0.0.1"; t.port = port; t.wanted = true; s.SetTarget( t ); for ( int i = 0; i < 40; i++ ) { clock += 50; s.Tick(); }
	CHECK( s.Status().state == ListenState::PortBusy ); a.StopListening(); for ( int i = 0; i < 400 && !s.Listening(); i++ ) { clock += 50; s.Tick(); } CHECK( s.Listening() && b.Listening(), "listener started after the port was freed" );
	CHECK( HasUsableLocalIpv4( "127.0.0.1" ) && !HasUsableLocalIpv4( "10.254.254.1" ) );
}
#endif
int main() { TestAdapterRace(); TestBindDisagrees(); TestPortBusyVsAddress(); TestIpChange(); TestAddressVanishes(); TestNoNoticeSpam();
#ifndef _WIN32
	TestRealSockets();
#endif
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0; }

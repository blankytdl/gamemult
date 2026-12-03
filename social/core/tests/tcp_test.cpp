// The Node over real TCP sockets on 127.0.0.1: authenticated chat, read receipts, groups, a file transfer with click-to-download,
// a sender pause and a swarm, and a raw hostile connection. Two or three Nodes in one process, each with its own I/O thread.
#include "../node.h"
#include "../tcp_transport.h"
#include <arpa/inet.h>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <gl/identity.h>
#include <gl/json.h>
#include <netinet/in.h>
#include <random>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
using namespace gl; using namespace gl::social::core; namespace fs = std::filesystem;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static std::string RandomData( size_t n, unsigned seed ) { std::mt19937 g( seed ); std::string s( n, '\0' ); for ( auto &c : s ) c = char( g() ); return s; }
static void WriteFile( const std::string &p, const std::string &d ) { std::ofstream f( p, std::ios::binary ); f << d; }
static std::string ReadFile( const std::string &p ) { std::ifstream f( p, std::ios::binary ); return std::string( ( std::istreambuf_iterator<char>( f ) ), {} ); }
struct Tmp { fs::path d; Tmp() { std::mt19937_64 g( std::random_device{}() ); d = fs::temp_directory_path() / ( "gl_tcp_" + std::to_string( g() ) ); fs::create_directories( d ); } ~Tmp() { std::error_code ec; fs::remove_all( d, ec ); } std::string s( const std::string &sub = "" ) const { return ( d / sub ).string(); } };
struct P {
	std::string name; Identity id; TcpTransport tr; std::unique_ptr<Node> node; std::mutex mu; std::vector<StoredMsg> got; std::vector<Deliv> deliv; std::string Key() const { return id.PublicHex(); } std::string Addr() { return "127.0.0.1:" + std::to_string( tr.Port() ); }
	P( const std::string &n, const std::string &dir ) : name( n ) {
		id.CreateEphemeral(); std::string err; if ( !tr.Listen( "127.0.0.1", 0, err ) ) { printf( "listen failed: %s\n", err.c_str() ); exit( 2 ); } NodeConfig c; c.dataDir = dir; c.name = n; NodeEvents ev;
		ev.message = [this]( const StoredMsg &m ) { std::lock_guard<std::mutex> g( mu ); if ( !m.outgoing ) got.push_back( m ); }; ev.delivery = [this]( const std::string &, const std::string &, Deliv d ) { std::lock_guard<std::mutex> g( mu ); deliv.push_back( d ); };
		node = std::make_unique<Node>( id, c, tr, ev ); tr.Start( node.get() );
	}
	size_t Got() { std::lock_guard<std::mutex> g( mu ); return got.size(); } size_t DeliveryCount() { std::lock_guard<std::mutex> g( mu ); return deliv.size(); } Deliv LastDeliv() { std::lock_guard<std::mutex> g( mu ); return deliv.empty() ? Deliv::Sending : deliv.back(); }
	~P() { tr.Stop(); }
};
static std::vector<P *> g_all;
static bool WaitFor( const std::function<bool()> &f, int ms = 8000 ) { auto t0 = std::chrono::steady_clock::now(); while ( !f() ) { for ( P *p : g_all ) p->node->Tick(); if ( std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count() > ms ) return false; std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) ); } return true; }
static void Pause( int ms ) { auto t0 = std::chrono::steady_clock::now(); while ( std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count() < ms ) { for ( P *p : g_all ) p->node->Tick(); std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) ); } }

int main() {
	Tmp t; P A( "Alice", t.s( "A" ) ), B( "Bob", t.s( "B" ) ), C( "Cleo", t.s( "C" ) ); g_all = { &A, &B, &C };
	for ( P *x : g_all ) for ( P *y : g_all ) if ( x != y ) x->node->SetPeerAddress( y->Key(), y->Addr() );
	printf( "chat over TCP\n" );
	std::string dm = A.node->OpenDm( B.Key() ); std::string mid = A.node->SendText( dm, "hello over a real socket" ); CHECK( WaitFor( [&] { return B.Got() == 1; } ), "delivered" ); CHECK( WaitFor( [&] { return A.DeliveryCount() >= 1; } ) && A.deliv[0] == Deliv::Sent, "acked" );
	CHECK( B.got[0].text == "hello over a real socket" && B.got[0].fromName == "Alice" && B.node->IsOnline( A.Key() ) && A.node->IsOnline( B.Key() ) ); B.node->MarkRead( dm ); CHECK( WaitFor( [&] { return A.LastDeliv() == Deliv::Read; } ), "read receipt" );
	std::string big( 60'000, 'x' ); A.node->SendText( dm, big ); CHECK( WaitFor( [&] { return B.Got() == 2 && B.got[1].text.size() == 60'000; } ), "a 60 KB message crosses several TCP reads" ); CHECK( A.node->SendText( dm, std::string( 70'000, 'y' ) ).empty(), "over-long messages are refused at the source" );
	printf( "group over TCP\n" );
	std::string g = A.node->CreateGroup( "Squad", { B.Key(), C.Key() } ); A.node->SendText( g, "all of you" ); CHECK( WaitFor( [&] { return B.Got() == 3 && C.Got() == 1; } ), "fan-out" ); C.node->SendText( g, "Cleo here" ); CHECK( WaitFor( [&] { return A.Got() == 1 && B.Got() == 4; } ), "from the third member to the others" );
	printf( "file over TCP\n" );
	std::string data = RandomData( 6'000'000, 77 ), err, e2; WriteFile( t.s( "f.bin" ), data ); std::string id = A.node->SendFile( g, t.s( "f.bin" ), "f.bin", err ); CHECK( !id.empty(), "%s", err.c_str() ); CHECK( WaitFor( [&] { return B.Got() == 5 && C.Got() == 2; } ) );
	Pause( 600 ); CHECK( B.node->Info( id ).state == TState::Idle && B.node->Info( id ).done == 0, "no click, no transfer" ); A.node->PauseUpload( id ); Pause( 200 );
	CHECK( B.node->Download( id, e2 ) ); CHECK( WaitFor( [&] { return B.node->Info( id ).state == TState::PeerPaused; } ), "the sender paused: B is told" ); Pause( 500 ); CHECK( B.node->Info( id ).done == 0 && B.node->Info( id ).pausedBy == "Alice", "nothing moved; paused by '%s'", B.node->Info( id ).pausedBy.c_str() );
	A.node->ResumeUpload( id ); CHECK( WaitFor( [&] { return B.node->Info( id ).state == TState::Done; }, 20000 ), "resumed: done (%d, %llu)", int( B.node->Info( id ).state ), (unsigned long long)B.node->Info( id ).done );
	std::string out; CHECK( B.node->SaveToDownloads( id, t.s( "B_dl" ), out, e2 ) && ReadFile( out ) == data, "identical bytes" );
	CHECK( C.node->Download( id, e2 ) ); CHECK( WaitFor( [&] { return C.node->Info( id ).state == TState::Done; }, 20000 ), "C is done too" ); CHECK( C.node->SaveToDownloads( id, t.s( "C_dl" ), out, e2 ) && ReadFile( out ) == data );
	printf( "a hostile raw connection\n" );
	{
		int s = socket( AF_INET, SOCK_STREAM, 0 ); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons( B.tr.Port() ); inet_pton( AF_INET, "127.0.0.1", &a.sin_addr ); CHECK( connect( s, (sockaddr *)&a, sizeof( a ) ) == 0 );
		std::string f = EncodeFrame( FrameKind::Json, "{\"k\":\"ask\",\"id\":\"" + id + "\"}" ); send( s, f.data(), f.size(), 0 ); timeval tv{ 3, 0 }; setsockopt( s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof( tv ) ); char buf[4096]; std::string all; int closedAfter = -1;
		for ( int i = 0; i < 20; i++ ) { int r = int( recv( s, buf, sizeof( buf ), 0 ) ); if ( r <= 0 ) { closedAfter = r; break; } all.append( buf, size_t( r ) ); } CHECK( closedAfter == 0, "the node closes an unauthenticated link (it only sent its own hello: %zu bytes)", all.size() ); close( s );
		int s2 = socket( AF_INET, SOCK_STREAM, 0 ); connect( s2, (sockaddr *)&a, sizeof( a ) ); std::string junk( 100000, '\xff' ); send( s2, junk.data(), junk.size(), 0 ); setsockopt( s2, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof( tv ) ); int r = 1; for ( int i = 0; i < 20 && r > 0; i++ ) r = int( recv( s2, buf, sizeof( buf ), 0 ) ); CHECK( r <= 0, "garbage bytes close the link (recv=%d)", r ); close( s2 );
		CHECK( B.node->IsOnline( A.Key() ), "and the real peers are unaffected" );
	}
	printf( "\n%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

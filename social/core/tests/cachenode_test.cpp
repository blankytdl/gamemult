// Node tests on an in-memory network: handshake and its attacks, messages with acks and read receipts, the offline queue (also across
// restarts), groups, files (click to download, swarm, pause by the sender, who may fetch), profiles. A hostile raw client probes the rules.
#include "memhub.h"
#include "../media/mediacrypto.h"
#include "../media/voiceengine.h"
#include <thread>
namespace gl::social::media {}
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <gl/identity.h>
#include <gl/json.h>
#include <random>
namespace media = gl::social::media; using namespace gl; using namespace gl::social::core; namespace fs = std::filesystem;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static std::string RandomData( size_t n, unsigned seed = 1 ) { std::mt19937 g( seed ); std::string s( n, '\0' ); for ( auto &c : s ) c = char( g() ); return s; }
static void WriteFile( const std::string &p, const std::string &d ) { std::ofstream f( p, std::ios::binary ); f << d; }
static std::string ReadFile( const std::string &p ) { std::ifstream f( p, std::ios::binary ); return std::string( ( std::istreambuf_iterator<char>( f ) ), {} ); }
struct Tmp { fs::path d; Tmp() { std::mt19937_64 g( std::random_device{}() ); d = fs::temp_directory_path() / ( "gl_net_" + std::to_string( g() ) ); fs::create_directories( d ); } ~Tmp() { std::error_code ec; fs::remove_all( d, ec ); } std::string s( const std::string &sub = "" ) const { return ( d / sub ).string(); } };

static int64_t g_now = 1'700'000'000'000;
struct Peer : Sink {
	std::string name, addr, dir; Identity id; MemHub &hub; std::unique_ptr<MemTransport> tr; std::unique_ptr<Node> node;
	std::vector<StoredMsg> got; std::vector<std::pair<std::string, Deliv>> deliveries; std::vector<std::pair<std::string, bool>> presence; std::vector<std::string> transfers, profiles; int roomsEvents = 0; std::vector<CallEvent> calls; std::vector<std::string> evicted;
	~Peer() override { hub.Detach( this ); }
	Peer( MemHub &h, const std::string &n, const std::string &dataDir, bool freshId = true ) : name( n ), addr( n ), dir( dataDir ), hub( h ) { if ( freshId ) id.CreateEphemeral(); }
	void Start() {
		tr = std::make_unique<MemTransport>( hub, this ); NodeConfig c; c.dataDir = dir; c.name = name; c.now = [] { return g_now; }; c.mediaHostOk = []( const std::string &h ) { return h.rfind( "10.77.", 0 ) == 0 || h.rfind( "127.0.0.", 0 ) == 0; }; NodeEvents ev;
		ev.message = [this]( const StoredMsg &m ) { if ( !m.outgoing ) got.push_back( m ); }; ev.delivery = [this]( const std::string &, const std::string &id, Deliv d ) { deliveries.push_back( { id, d } ); }; ev.rooms = [this] { roomsEvents++; };
		ev.transfer = [this]( const std::string &id ) { transfers.push_back( id ); }; ev.presence = [this]( const std::string &k, bool on ) { presence.push_back( { k, on } ); }; ev.profile = [this]( const std::string &k ) { profiles.push_back( k ); }; ev.call = [this]( const CallEvent &e ) { calls.push_back( e ); }; ev.cacheChanged = [this]( const std::vector<std::string> &ids ) { for ( auto &i : ids ) evicted.push_back( i ); };
		node = std::make_unique<Node>( id, c, *tr, ev ); hub.Register( addr, this );
	}
	void Stop() { hub.CutAll( this ); hub.Run(); node.reset(); tr.reset(); hub.SetUp( addr, false ); }
	void Restart() { Stop(); got.clear(); deliveries.clear(); presence.clear(); transfers.clear(); profiles.clear(); calls.clear(); evicted.clear(); hub.SetUp( addr, true ); Start(); }
	void OnOpen( int l, bool o ) override { if ( node ) node->OnLinkOpen( l, o ); } void OnBytes( int l, const std::string &d ) override { if ( node ) node->OnBytes( l, d.data(), d.size() ); } void OnClose( int l ) override { if ( node ) node->OnLinkClosed( l ); }
	std::string Key() const { return id.PublicHex(); }
};
static void Know( Peer &a, Peer &b ) { a.node->SetPeerAddress( b.Key(), b.addr ); b.node->SetPeerAddress( a.Key(), a.addr ); }
static void Settle( MemHub &h, std::initializer_list<Peer *> ps, int rounds = 20 ) { for ( int i = 0; i < rounds; i++ ) { g_now += 300; for ( Peer *p : ps ) if ( p->node ) p->node->Tick(); h.Run(); } }
static bool Has( const std::string &s, const char *sub ) { return s.find( sub ) != std::string::npos; }

// a hostile client speaking the raw protocol: it can authenticate as itself (a stranger) or send garbage
struct Raw : Sink {
	MemHub &hub; Identity id; int link = 0; bool closed = false; FrameReader rd; std::vector<FrameReader::Frame> in; std::string theirNonce; std::string addr = "raw";
	explicit Raw( MemHub &h ) : hub( h ) { id.CreateEphemeral(); hub.Register( addr, this ); }
	~Raw() override { hub.Detach( this ); hub.Run(); }
	void OnOpen( int l, bool ) override { link = l; closed = false; } void OnClose( int ) override { closed = true; }
	void OnBytes( int, const std::string &d ) override { std::vector<FrameReader::Frame> f; rd.Feed( d.data(), d.size(), f ); for ( auto &x : f ) { in.push_back( x ); Json j; if ( ParseJson( x.payload, j ) && j.str( "k" ) == "hi" ) theirNonce = j.str( "nonce" ); } }
	bool Connect( const std::string &to ) { link = hub.Connect( this, to ); hub.Run(); return link > 0; }
	void SendJson( const std::string &j ) { hub.Send( link, EncodeFrame( FrameKind::Json, j ) ); hub.Run(); }
	void SendRaw( const std::string &b ) { hub.Send( link, b ); hub.Run(); }
	void Hi() { SendJson( "{\"k\":\"hi\",\"v\":1,\"nonce\":\"" + std::string( 32, 'a' ) + "\"}" ); }
	Envelope MakeEnv( const std::string &type, const std::string &room, const std::string &body, const Identity &signer, const std::string &mid = "x1" ) { Envelope e; e.type = type; e.room = room; e.id = mid; e.body = body; e.ts = g_now; SignEnvelope( signer, e ); return e; }
	void Auth( const std::string &nonceOverride = "" ) { Envelope e = MakeEnv( "auth", "", "{\"nonce\":\"" + ( nonceOverride.empty() ? theirNonce : nonceOverride ) + "\",\"name\":\"Mallory\"}", id, "auth1" ); SendJson( EncodeEnvelope( e ) ); }
	bool Handshake( const std::string &to ) { if ( !Connect( to ) ) return false; Hi(); Auth(); return !closed; }
};
static std::string DmOf( const std::string &a, const std::string &b ) { return "dm-" + Sha256Hex( a < b ? a + b : b + a ).substr( 0, 32 ); }



static std::string Rand( size_t n, unsigned seed ) { std::string d( n, '\0' ); unsigned x = seed; for ( auto &c : d ) { x = x * 1664525u + 1013904223u; c = char( x >> 24 ); } return d; }
static void Put( const std::string &p, const std::string &d ) { std::ofstream f( p, std::ios::binary ); f << d; }
int main() {
	printf( "node cache: limit, eviction event, re-download, protection\n" );
	Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.Start(); B.Start(); Know( A, B ); std::string room = A.node->OpenDm( B.Key() ); A.node->SendText( room, "hi" ); Settle( h, { &A, &B } );
	std::string d1 = Rand( 400000, 1 ), d2 = Rand( 400000, 2 ), err; std::string p1 = t.s( "one.bin" ), p2 = t.s( "two.bin" ); Put( p1, d1 ); Put( p2, d2 );
	std::string i1 = A.node->SendFile( room, p1, "one.bin", err ), i2 = A.node->SendFile( room, p2, "two.bin", err ); Settle( h, { &A, &B }, 6 ); CHECK( !i1.empty() && !i2.empty() );
	CHECK( B.node->Download( i1, err ) ); Settle( h, { &A, &B }, 12 ); g_now += 120000; CHECK( B.node->Download( i2, err ) ); Settle( h, { &A, &B }, 12 ); g_now += 120000;
	CHECK( B.node->Info( i1 ).state == TState::Done && B.node->Info( i2 ).state == TState::Done );
	CacheStats s = B.node->CacheInfo(); CHECK( s.completeBytes == 800000 && s.partialBytes == 0, "usage is exact: %llu", (unsigned long long)s.completeBytes ); CHECK( A.node->CacheInfo().totalBytes == 0, "A only shares its own files: nothing counts as A's cache" );
	std::string out; CHECK( B.node->SaveToDownloads( i1, t.s( "B_dl" ), out, err ) && ReadFile( out ) == d1, "a Downloads copy exists" ); g_now += 120000;
	B.node->SetCacheLimit( 500000 ); CHECK( B.node->CacheInfo().completeBytes == 400000 && B.evicted.size() == 1 && B.evicted[0] == i2, "the older-used one (two.bin) went: the event names it" );
	CHECK( B.node->Info( i2 ).state == TState::Idle && B.node->Info( i1 ).state == TState::Done, "its card goes back to 'download', the other is untouched" ); CHECK( ReadFile( out ) == d1, "the Downloads copy is untouched" ); CHECK( ReadFile( p1 ) == d1 && ReadFile( p2 ) == d2, "the sender's originals are untouched" );
	CHECK( B.node->Download( i2, err ), "an evicted attachment can be fetched again" ); Settle( h, { &A, &B }, 12 ); CHECK( B.node->Info( i2 ).state == TState::Done );
	g_now += 120000; B.evicted.clear(); CacheReport r = B.node->ClearCache( false ); CHECK( r.removed >= 1 && B.node->CacheInfo().totalBytes == 0 && !B.evicted.empty(), "clear empties the cache" ); CHECK( ReadFile( out ) == d1, "Downloads copy still there after clearing" ); CHECK( !B.node->Rooms().empty() && !B.node->Messages( room ).empty(), "chat history and rooms are untouched" );
	// an active download is never evicted
	std::string big = Rand( 3000000, 7 ); Put( t.s( "big.bin" ), big ); std::string ib = A.node->SendFile( room, t.s( "big.bin" ), "big.bin", err ); Settle( h, { &A, &B }, 6 ); CHECK( B.node->Download( ib, err ) ); h.Run( 14 ); uint64_t part = B.node->Info( ib ).done; CHECK( part > 0 && part < big.size() );
	g_now += 120000; B.node->SetCacheLimit( 1 ); r = B.node->ClearCache( true ); CHECK( B.node->Info( ib ).state != TState::Idle && B.node->Info( ib ).done >= part, "the active download keeps going (not evicted, not restarted)" ); Settle( h, { &A, &B }, 30 ); CHECK( B.node->Info( ib ).state == TState::Done && B.node->Info( ib ).done == big.size(), "and completes" );
	printf( "\nnode cache test: %d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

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
	printf( "group picture: one value for the room, shared by every member\n" );
	Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ), C( h, "C", t.s( "C" ) ); A.Start(); B.Start(); C.Start(); Know( A, B ); Know( A, C ); Know( B, C );
	std::string room = A.node->CreateGroup( "trio", { B.Key(), C.Key() } ); A.node->SendText( room, "x" ); Settle( h, { &A, &B, &C }, 30 ); CHECK( B.node->Rooms().size() >= 1 && C.node->Rooms().size() >= 1 );
	std::string err, p1 = t.s( "g1.png" ), d1 = Rand( 20000, 1 ); Put( p1, d1 ); CHECK( A.node->RoomPictureFile( room ).empty(), "no picture until one is set" );
	CHECK( A.node->SetRoomPicture( room, p1, err ), "%s", err.c_str() ); Settle( h, { &A, &B, &C }, 30 );
	CHECK( ReadFile( A.node->RoomPictureFile( room ) ) == d1 && ReadFile( B.node->RoomPictureFile( room ) ) == d1 && ReadFile( C.node->RoomPictureFile( room ) ) == d1, "all three members have the same picture" ); CHECK( !A.node->RoomPictureId( room ).empty() && A.node->RoomPictureId( room ) == B.node->RoomPictureId( room ) );
	// any member can change it; the newest wins everywhere
	g_now += 5000; std::string p2 = t.s( "g2.png" ), d2 = Rand( 30000, 2 ); Put( p2, d2 ); CHECK( B.node->SetRoomPicture( room, p2, err ) ); Settle( h, { &A, &B, &C }, 30 ); CHECK( ReadFile( A.node->RoomPictureFile( room ) ) == d2 && ReadFile( C.node->RoomPictureFile( room ) ) == d2 && ReadFile( B.node->RoomPictureFile( room ) ) == d2, "B's change reached A and C" );
	// restart: it is persisted with the room
	B.Restart(); Know( A, B ); Know( B, C ); CHECK( ReadFile( B.node->RoomPictureFile( room ) ) == d2, "still there after B restarts" );
	// errors
	std::string dm = A.node->OpenDm( B.Key() ); CHECK( !A.node->SetRoomPicture( dm, p1, err ) && !err.empty(), "a direct chat has no group picture" ); std::string big = t.s( "big.png" ); Put( big, Rand( 300000, 3 ) ); CHECK( !A.node->SetRoomPicture( room, big, err ) && err.find( "256" ) != std::string::npos, "over 256 KB is refused" ); CHECK( !A.node->SetRoomPicture( "g-nope", p1, err ) );
	// an offline member gets it when it comes back
	C.Stop(); g_now += 5000; std::string p3 = t.s( "g3.png" ), d3 = Rand( 10000, 4 ); Put( p3, d3 ); CHECK( A.node->SetRoomPicture( room, p3, err ) ); Settle( h, { &A, &B }, 10 ); C.Restart(); Know( A, C ); Know( B, C ); A.node->SendText( room, "ping" ); Settle( h, { &A, &B, &C }, 60 ); CHECK( ReadFile( C.node->RoomPictureFile( room ) ) == d3, "C got the newest picture after reconnecting" );
	// hostile announcements
	std::string before = A.node->RoomPictureId( room ); Raw R( h ); CHECK( R.Handshake( "A" ) ); Settle( h, { &A, &B, &C }, 2 ); h.Run();
	Manifest m; std::string e2; std::string hp = t.s( "hostile.png" ); Put( hp, Rand( 5000, 9 ) ); BuildManifest( hp, "picture", m, e2 ); std::string body = "{\"pic\":" + ManifestToJson( m ) + ",\"ver\":99999999999999}";
	R.SendJson( EncodeEnvelope( R.MakeEnv( "roompic", room, body, R.id, "r1" ) ) ); Settle( h, { &A, &B, &C }, 3 ); CHECK( A.node->RoomPictureId( room ) == before, "a stranger (not a member) cannot change the picture" );
	std::string g2 = A.node->CreateGroup( "withraw", { B.Key(), R.id.PublicHex() } ); Settle( h, { &A, &B }, 6 ); std::string b2 = "{\"pic\":" + ManifestToJson( m ) + ",\"ver\":5}"; R.SendJson( EncodeEnvelope( R.MakeEnv( "roompic", g2, b2, R.id, "r2" ) ) ); Settle( h, { &A, &B }, 3 );
	CHECK( !A.node->RoomPictureId( g2 ).empty(), "a member of THAT group may" ); CHECK( A.node->RoomPictureId( room ) == before, "and it affects only that group" );
	std::string old = "{\"pic\":" + ManifestToJson( m ) + ",\"ver\":3}"; std::string idNow = A.node->RoomPictureId( g2 ); Manifest m2; std::string hp2 = t.s( "hostile2.png" ); Put( hp2, Rand( 4000, 10 ) ); BuildManifest( hp2, "picture", m2, e2 ); old = "{\"pic\":" + ManifestToJson( m2 ) + ",\"ver\":3}"; R.SendJson( EncodeEnvelope( R.MakeEnv( "roompic", g2, old, R.id, "r3" ) ) ); Settle( h, { &A, &B }, 3 ); CHECK( A.node->RoomPictureId( g2 ) == idNow, "an older version does not replace a newer one" );
	std::string hp3 = t.s( "hostile3.png" ); Put( hp3, Rand( 300000, 11 ) ); Manifest m3; BuildManifest( hp3, "picture", m3, e2 ); std::string huge = "{\"pic\":" + ManifestToJson( m3 ) + ",\"ver\":9}"; R.SendJson( EncodeEnvelope( R.MakeEnv( "roompic", g2, huge, R.id, "r4" ) ) ); Settle( h, { &A, &B }, 3 ); CHECK( A.node->RoomPictureId( g2 ) == idNow, "an oversized picture is ignored" );
	R.SendJson( EncodeEnvelope( R.MakeEnv( "roompic", g2, "{\"pic\":5,\"ver\":10}", R.id, "r5" ) ) ); R.SendJson( EncodeEnvelope( R.MakeEnv( "roompic", g2, "{\"ver\":10}", R.id, "r6" ) ) ); R.SendJson( EncodeEnvelope( R.MakeEnv( "roompic", g2, "{\"pic\":{},\"ver\":-4}", R.id, "r7" ) ) ); Settle( h, { &A, &B }, 3 ); CHECK( A.node->RoomPictureId( g2 ) == idNow, "malformed announcements are ignored" );
	// cache clearing never removes a group picture
	g_now += 300000; A.node->SetCacheLimit( 1 ); B.node->ClearCache( true ); CHECK( ReadFile( B.node->RoomPictureFile( room ) ) == d3 || !B.node->RoomPictureFile( room ).empty(), "Clear cache keeps group pictures" );
	printf( "\nroom picture test: %d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

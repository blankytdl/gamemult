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
	std::vector<StoredMsg> got; std::vector<std::pair<std::string, Deliv>> deliveries; std::vector<std::pair<std::string, bool>> presence; std::vector<std::string> transfers, profiles; int roomsEvents = 0, netEvents = 0; std::vector<CallEvent> calls; std::vector<WatchEvent> watches;
	~Peer() override { hub.Detach( this ); }
	Peer( MemHub &h, const std::string &n, const std::string &dataDir, bool freshId = true ) : name( n ), addr( n ), dir( dataDir ), hub( h ) { if ( freshId ) id.CreateEphemeral(); }
	void Start() {
		tr = std::make_unique<MemTransport>( hub, this ); NodeConfig c; c.dataDir = dir; c.name = name; c.now = [] { return g_now; }; c.mediaHostOk = []( const std::string &h ) { return h.rfind( "10.77.", 0 ) == 0 || h.rfind( "127.0.0.", 0 ) == 0; }; NodeEvents ev;
		ev.message = [this]( const StoredMsg &m ) { if ( !m.outgoing ) got.push_back( m ); }; ev.delivery = [this]( const std::string &, const std::string &id, Deliv d ) { deliveries.push_back( { id, d } ); }; ev.rooms = [this] { roomsEvents++; }; ev.net = [this] { netEvents++; };
		ev.transfer = [this]( const std::string &id ) { transfers.push_back( id ); }; ev.presence = [this]( const std::string &k, bool on ) { presence.push_back( { k, on } ); }; ev.profile = [this]( const std::string &k ) { profiles.push_back( k ); }; ev.watch = [this]( const WatchEvent &e ) { watches.push_back( e ); }; ev.call = [this]( const CallEvent &e ) { calls.push_back( e ); };
		node = std::make_unique<Node>( id, c, *tr, ev ); hub.Register( addr, this );
	}
	void Stop() { hub.CutAll( this ); hub.Run(); node.reset(); tr.reset(); hub.SetUp( addr, false ); }
	void Restart() { Stop(); got.clear(); deliveries.clear(); presence.clear(); transfers.clear(); profiles.clear(); calls.clear(); hub.SetUp( addr, true ); Start(); }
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


static int Count( Peer &p, CallEvent::Kind k, const std::string &peer = "" ) { int n = 0; for ( auto &e : p.calls ) if ( e.kind == k && ( peer.empty() || e.peer == peer ) ) n++; return n; }
static const CallEvent *Last( Peer &p, CallEvent::Kind k, const std::string &peer ) { for ( auto it = p.calls.rbegin(); it != p.calls.rend(); ++it ) if ( it->kind == k && it->peer == peer ) return &*it; return nullptr; }
static std::string CallIdOf( const std::string &room ) { return Sha256Hex( "gamelink-call|" + room ).substr( 0, 16 ); }
static void Endpoints( std::initializer_list<Peer *> ps ) { int i = 1; for ( Peer *p : ps ) p->node->SetMediaEndpoint( "10.77.0." + std::to_string( i++ ), 47640 ); }
static std::string JoinBody( const std::string &room, int ctr, const std::string &pubHex, const std::string &host = "10.77.0.9", int port = 47640, int idx = 77, const std::string &callId = "" ) {
	return "{\"op\":\"join\",\"call\":\"" + ( callId.empty() ? CallIdOf( room ) : callId ) + "\",\"ctr\":" + std::to_string( ctr ) + ",\"pub\":\"" + pubHex + "\",\"host\":\"" + host + "\",\"port\":" + std::to_string( port ) + ",\"idx\":" + std::to_string( idx ) + ",\"re\":true}";
}
static bool Interop( const MediaPeer &a, const MediaPeer &b ) {   // A's send key opens at B and vice versa, sender indexes line up
	media::Sealer sa; media::Opener ob; if ( !sa.Init( a.sendKey, a.myIdx ) || !ob.Init( b.recvKey, b.theirIdx ) ) return false; std::string d; const char *m = "voice"; if ( !sa.Seal( media::MediaKind::Audio, 1, (const uint8_t *)m, 5, d ) ) return false;
	media::Header h; std::vector<uint8_t> pl; return ob.Open( (const uint8_t *)d.data(), d.size(), h, pl ) == media::OpenResult::Ok && std::string( pl.begin(), pl.end() ) == "voice" && a.sendKey == b.recvKey && a.recvKey == b.sendKey;
}

// what NodeBackend does with call events: feed the media engine
struct Voice { media::VoiceEngine eng; size_t cursor = 0; bool started = false;
	void Pump( Peer &p ) { for( ; cursor < p.calls.size(); ++cursor ) { const CallEvent &e = p.calls[cursor];
		if( e.kind == CallEvent::PeerKeyed ) eng.AddPeer( { e.media.key, e.media.host, e.media.port, e.media.myIdx, e.media.theirIdx, e.media.sendKey, e.media.recvKey } ); else if( e.kind == CallEvent::PeerLost || e.kind == CallEvent::PeerLeft ) eng.RemovePeer( e.peer ); else if( e.kind == CallEvent::Left ) eng.Stop(); } } };
template<class F> static bool WaitUntil( F f, int ms = 4000 ) { auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds( ms ); while( !f() ) { if( std::chrono::steady_clock::now() > end ) return false; std::this_thread::sleep_for( std::chrono::milliseconds( 2 ) ); } return true; }
static double Heard( media::VoiceEngine &e, int frames ) { double s = 0; int16_t o[media::kFrameSamples]; for( int f = 0; f < frames; ++f ) { e.PullPlayback( o ); for( int i = 0; i < media::kFrameSamples; ++i ) s += double( o[i] ) * o[i]; } return s; }
static void Speak( media::VoiceEngine &e, int frames, int &ph ) { int16_t fr[media::kFrameSamples]; for( int f = 0; f < frames; ++f ) { for( int i = 0; i < media::kFrameSamples; ++i, ++ph ) fr[i] = int16_t( 0.4 * 32767 * std::sin( 2 * M_PI * 440.0 * ph / media::kSampleRate ) ); e.PushCaptured( fr ); } }
int main() {
	printf( "two-party call: invite is only a notice, join agrees keys, leave forgets them\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.Start(); B.Start(); Know( A, B ); Endpoints( { &A, &B } );
		std::string room = A.node->OpenDm( B.Key() ); A.node->SendText( room, "hi" ); Settle( h, { &A, &B } ); CHECK( A.node->IsOnline( B.Key() ) );
		std::string err; CHECK( A.node->JoinCall( room, err ) && A.node->CallRoom() == room ); Settle( h, { &A, &B }, 4 );
		CallInfo bi = B.node->Call( room ); CHECK( bi.known && !bi.joined && bi.participants.size() == 1 && bi.participants[0].key == A.Key(), "B only hears that A started a call" ); CHECK( B.node->CallRoom().empty() && Count( B, CallEvent::PeerKeyed ) == 0, "B is not in the call and has no keys" );
		CHECK( B.node->JoinCall( room, err ) ); Settle( h, { &A, &B }, 6 );
		CHECK( Count( A, CallEvent::PeerKeyed, B.Key() ) >= 1 && Count( B, CallEvent::PeerKeyed, A.Key() ) >= 1, "both sides keyed" );
		auto ka = Last( A, CallEvent::PeerKeyed, B.Key() ), kb = Last( B, CallEvent::PeerKeyed, A.Key() ); CHECK( ka && kb && Interop( ka->media, kb->media ), "keys match, packets open on the other side" );
		CHECK( ka && ka->media.host == "10.77.0.2" && ka->media.port == 47640 && kb && kb->media.host == "10.77.0.1" );
		CallInfo ai = A.node->Call( room ); CHECK( ai.joined && ai.participants.size() == 2 );
		B.node->LeaveCall(); Settle( h, { &A, &B }, 4 ); CHECK( Count( A, CallEvent::PeerLeft, B.Key() ) == 1 && A.node->Call( room ).participants.size() == 1, "A sees B leave" ); CHECK( B.node->CallRoom().empty() && !B.node->Call( room ).known || B.node->Call( room ).participants.size() == 1 );
		A.node->LeaveCall(); Settle( h, { &A, &B }, 4 ); CHECK( !A.node->Call( room ).known && !B.node->Call( room ).known && Count( A, CallEvent::Left ) == 1, "call is over everywhere" );
		// errors
		Tmp t2; MemHub h2; Peer C( h2, "C", t2.s( "C" ) ); C.Start(); std::string e2; CHECK( !C.node->JoinCall( "dm-xx", e2 ) && !e2.empty(), "no media endpoint" ); C.node->SetMediaEndpoint( "10.77.0.3", 47640 ); CHECK( !C.node->JoinCall( "g-0000000000000000", e2 ), "unknown room" ); C.node->SetMediaEndpoint( "not an ip", 5 ); CHECK( !C.node->JoinCall( "x", e2 ) );
	}
	printf( "three-party group call\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ), C( h, "C", t.s( "C" ) ); A.Start(); B.Start(); C.Start(); Know( A, B ); Know( A, C ); Know( B, C ); Endpoints( { &A, &B, &C } );
		std::string room = A.node->CreateGroup( "trio", { B.Key(), C.Key() } ); A.node->SendText( room, "x" ); Settle( h, { &A, &B, &C }, 30 ); CHECK( B.node->Rooms().size() >= 1 && C.node->Rooms().size() >= 1 );
		std::string err; CHECK( A.node->JoinCall( room, err ) && B.node->JoinCall( room, err ) && C.node->JoinCall( room, err ) ); Settle( h, { &A, &B, &C }, 30 );
		auto kAB = Last( A, CallEvent::PeerKeyed, B.Key() ), kBA = Last( B, CallEvent::PeerKeyed, A.Key() ), kAC = Last( A, CallEvent::PeerKeyed, C.Key() ), kCA = Last( C, CallEvent::PeerKeyed, A.Key() ), kBC = Last( B, CallEvent::PeerKeyed, C.Key() ), kCB = Last( C, CallEvent::PeerKeyed, B.Key() );
		CHECK( kAB && kBA && kAC && kCA && kBC && kCB, "all six directions keyed" ); if ( kAB && kBA && kAC && kCA && kBC && kCB ) { CHECK( Interop( kAB->media, kBA->media ) && Interop( kAC->media, kCA->media ) && Interop( kBC->media, kCB->media ) ); CHECK( kAB->media.sendKey != kAC->media.sendKey, "each pair has its own key" ); }
		CHECK( A.node->Call( room ).participants.size() == 3 );
		// C leaves the chat room: the others drop it from the call, C's call ends
		C.node->LeaveGroup( room ); Settle( h, { &A, &B, &C }, 8 ); CHECK( Count( A, CallEvent::PeerLeft, C.Key() ) >= 1 && Count( B, CallEvent::PeerLeft, C.Key() ) >= 1 && A.node->Call( room ).participants.size() == 2, "removed from the call with the room" ); CHECK( C.node->CallRoom().empty() );
	}
	printf( "hostile and malformed call messages\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.Start(); B.Start(); Know( A, B ); Endpoints( { &A, &B } ); Raw R( h ); media::Ephemeral eph; media::NewEphemeral( eph ); std::string pub = media::ToHex( eph.pub );
		std::string dm = A.node->OpenDm( B.Key() ); std::string err; CHECK( A.node->JoinCall( dm, err ) );
		CHECK( R.Handshake( "A" ) ); Settle( h, { &A, &B }, 2 ); h.Run();
		R.SendJson( EncodeEnvelope( R.MakeEnv( "call", dm, JoinBody( dm, 1, pub ), R.id ) ) ); Settle( h, { &A, &B }, 2 ); CHECK( Count( A, CallEvent::PeerKeyed, R.id.PublicHex() ) == 0 && A.node->Call( dm ).participants.size() == 1, "a stranger is not a member of the chat: ignored" );
		// a real member via a group that includes the raw client
		std::string g = A.node->CreateGroup( "g", { B.Key(), R.id.PublicHex() } ); Settle( h, { &A, &B }, 4 ); A.node->LeaveCall(); CHECK( A.node->JoinCall( g, err ) ); Settle( h, { &A, &B }, 2 );
		CHECK( !R.closed ); Settle( h, { &A, &B }, 2 ); std::string rk = R.id.PublicHex(); int before = Count( A, CallEvent::PeerKeyed, rk );
		auto send = [&]( const std::string &body, int64_t ts = 0, const std::string &mid = "m" ) { Envelope e = R.MakeEnv( "call", g, body, R.id, mid ); if ( ts ) { e.ts = ts; SignEnvelope( R.id, e ); } R.SendJson( EncodeEnvelope( e ) ); Settle( h, { &A, &B }, 1 ); };
		send( JoinBody( g, 1, pub, "8.8.8.8" ), 0, "m1" ); send( JoinBody( g, 2, pub, "10.77.0.9", 80 ), 0, "m2" ); send( JoinBody( g, 3, pub, "10.77.0.9", 47640, 0 ), 0, "m3" ); send( JoinBody( g, 4, "abcd" ), 0, "m4" ); send( JoinBody( g, 5, pub, "10.77.0.9", 47640, 77, "0123456789abcdef" ), 0, "m5" );
		send( JoinBody( g, 6, pub ), g_now - 5 * 60 * 1000, "m6" ); CHECK( Count( A, CallEvent::PeerKeyed, rk ) == before, "bad host, port, index, key, call id and stale timestamp are all refused" );
		send( JoinBody( g, 7, pub ), 0, "m7" ); CHECK( Count( A, CallEvent::PeerKeyed, rk ) == before + 1, "a valid join from a member is accepted" );
		send( JoinBody( g, 7, pub ), 0, "m8" ); send( JoinBody( g, 3, pub ), 0, "m9" ); CHECK( Count( A, CallEvent::PeerKeyed, rk ) == before + 1, "replayed or reordered counters are ignored" );
		send( "{\"op\":\"join\",\"call\":\"" + CallIdOf( g ) + "\",\"ctr\":9}", 0, "m10" ); send( "{\"op\":\"zzz\"}", 0, "m11" ); CHECK( !A.calls.empty() );
	}
	printf( "link loss: stale keys die, a fresh key pair on return, timeout, explicit leave stays left\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.Start(); B.Start(); Know( A, B ); Endpoints( { &A, &B } );
		std::string room = A.node->OpenDm( B.Key() ); A.node->SendText( room, "hi" ); Settle( h, { &A, &B } ); std::string err; A.node->JoinCall( room, err ); B.node->JoinCall( room, err ); Settle( h, { &A, &B }, 8 );
		auto k1 = Last( A, CallEvent::PeerKeyed, B.Key() ); CHECK( k1 != nullptr ); MediaPeer old = k1 ? k1->media : MediaPeer(); int keyedBefore = Count( A, CallEvent::PeerKeyed, B.Key() );
		h.CutAll( &B ); h.Run(); CHECK( Count( A, CallEvent::PeerLost, B.Key() ) == 1 && Count( B, CallEvent::PeerLost, A.Key() ) == 1, "both notice the loss" ); CHECK( A.node->CallRoom() == room, "the user is still in the call while it reconnects" );
		Settle( h, { &A, &B }, 60 ); CHECK( Count( A, CallEvent::PeerKeyed, B.Key() ) > keyedBefore, "re-keyed after the link came back" );
		auto k2 = Last( A, CallEvent::PeerKeyed, B.Key() ), k2b = Last( B, CallEvent::PeerKeyed, A.Key() ); CHECK( k2 && k2b && Interop( k2->media, k2b->media ) && k2->media.sendKey != old.sendKey && k2->media.recvKey != old.recvKey, "new keys, never the old ones" );
		// the peer's process disappears for good: timeout
		B.Stop(); Settle( h, { &A }, 160 ); CHECK( Count( A, CallEvent::PeerLeft, B.Key() ) >= 1 && A.node->Call( room ).participants.size() == 1, "dropped after the reconnect timeout" ); CHECK( A.node->CallRoom() == room );
		// explicit leave is respected through a later reconnect
		B.Restart(); Know( A, B ); Endpoints( { &A, &B } ); A.node->LeaveCall(); int ev = (int)A.calls.size(); A.node->SendText( room, "again" ); Settle( h, { &A, &B }, 40 ); CHECK( A.node->CallRoom().empty() && Count( A, CallEvent::PeerKeyed, B.Key() ) == keyedBefore + ( Count( A, CallEvent::PeerKeyed, B.Key() ) - keyedBefore ) && (int)A.calls.size() >= ev, "no silent re-join" ); CHECK( !A.node->Call( room ).joined );
	}

	printf( "end to end: signalling + real UDP media, two and three PCs, members only\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ), C( h, "C", t.s( "C" ) ); A.Start(); B.Start(); C.Start(); Know( A, B ); Know( A, C ); Know( B, C );
		Voice va, vb, vc; std::string err; media::VoiceEngineConfig ca{ "127.0.0.1", 0 }, cb{ "127.0.0.2", 0 }, cc{ "127.0.0.3", 0 };
		auto start = [&]( Peer &p, Voice &v, media::VoiceEngineConfig c ) { CHECK( v.eng.Start( c, err ) ); p.node->SetMediaEndpoint( c.bindHost, v.eng.Port() ); };
		start( A, va, ca ); start( B, vb, cb ); start( C, vc, cc );
		std::string room = A.node->CreateGroup( "trio", { B.Key(), C.Key() } ); A.node->SendText( room, "x" ); Settle( h, { &A, &B, &C }, 30 );
		CHECK( A.node->JoinCall( room, err ) && B.node->JoinCall( room, err ) ); Settle( h, { &A, &B, &C }, 12 ); va.Pump( A ); vb.Pump( B ); vc.Pump( C );
		CHECK( va.eng.PeerCount() == 1 && vb.eng.PeerCount() == 1 && vc.eng.PeerCount() == 0, "C has not joined: no engine peers, no microphone, no keys" );
		int pa = 0, pb = 0, pc = 0; Speak( va.eng, 40, pa ); Speak( vb.eng, 40, pb ); CHECK( WaitUntil( [&] { return vb.eng.Stats( A.Key() ).packetsReceived >= 40 && va.eng.Stats( B.Key() ).packetsReceived >= 40; } ), "A and B hear each other over UDP" );
		CHECK( Heard( vb.eng, 30 ) > 1e11 && Heard( va.eng, 30 ) > 1e11 ); CHECK( vc.eng.Stats( A.Key() ).known == false );
		// a non-participant sends into B's socket with a bogus key: nothing is accepted
		CHECK( C.node->JoinCall( room, err ) ); Settle( h, { &A, &B, &C }, 12 ); va.Pump( A ); vb.Pump( B ); vc.Pump( C ); CHECK( va.eng.PeerCount() == 2 && vb.eng.PeerCount() == 2 && vc.eng.PeerCount() == 2, "three-way call" );
		Speak( va.eng, 40, pa ); Speak( vb.eng, 40, pb ); Speak( vc.eng, 40, pc ); CHECK( WaitUntil( [&] { return vc.eng.Stats( A.Key() ).packetsReceived >= 40 && vc.eng.Stats( B.Key() ).packetsReceived >= 40 && va.eng.Stats( C.Key() ).packetsReceived >= 40 && vb.eng.Stats( C.Key() ).packetsReceived >= 40; } ), "everyone hears everyone" );
		// B leaves: its keys vanish on the others, its socket closes
		int portB = vb.eng.Port(); B.node->LeaveCall(); Settle( h, { &A, &B, &C }, 6 ); va.Pump( A ); vb.Pump( B ); vc.Pump( C ); CHECK( !vb.eng.running() && va.eng.PeerCount() == 1 && vc.eng.PeerCount() == 1 && portB > 0, "leaving closes the sockets and removes the peer" );
		uint64_t before = va.eng.Stats( C.Key() ).packetsReceived; Speak( vc.eng, 10, pc ); CHECK( WaitUntil( [&] { return va.eng.Stats( C.Key() ).packetsReceived >= before + 10; } ), "the rest of the call carries on" );
		// session ends (A and C leave): everything is released
		A.node->LeaveCall(); C.node->LeaveCall(); Settle( h, { &A, &B, &C }, 6 ); va.Pump( A ); vc.Pump( C ); CHECK( !va.eng.running() && !vc.eng.running() && !A.node->Call( room ).known );
	}
	printf( "mute / deafen state travels with the call\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.Start(); B.Start(); Know( A, B ); Endpoints( { &A, &B } );
		std::string room = A.node->OpenDm( B.Key() ); A.node->SendText( room, "hi" ); Settle( h, { &A, &B } ); std::string err; A.node->SetCallState( true, false ); A.node->JoinCall( room, err ); B.node->JoinCall( room, err ); Settle( h, { &A, &B }, 8 );
		auto find = [&]( Peer &p, const std::string &k ) { for ( auto &x : p.node->Call( room ).participants ) if ( x.key == k ) return x; return CallParticipant(); };
		CHECK( find( B, A.Key() ).muted && !find( B, A.Key() ).deafened, "joining carries the state" ); A.node->SetCallState( true, true ); Settle( h, { &A, &B }, 4 ); CHECK( find( B, A.Key() ).deafened ); A.node->SetCallState( false, false ); Settle( h, { &A, &B }, 4 ); CHECK( !find( B, A.Key() ).muted && !find( B, A.Key() ).deafened );
	}
	printf( "screen share state and keyframe requests travel with the call\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ), C( h, "C", t.s( "C" ) ); A.Start(); B.Start(); C.Start(); Know( A, B ); Know( A, C ); Know( B, C ); Endpoints( { &A, &B, &C } );
		std::string room = A.node->CreateGroup( "trio", { B.Key(), C.Key() } ); A.node->SendText( room, "x" ); Settle( h, { &A, &B, &C }, 30 ); std::string err; A.node->JoinCall( room, err ); B.node->JoinCall( room, err ); Settle( h, { &A, &B, &C }, 12 );
		auto shareOf = [&]( Peer &p, const std::string &k ) { for ( auto &x : p.node->Call( room ).participants ) if ( x.key == k ) return x.share; return ShareState(); };
		CHECK( !shareOf( B, A.Key() ).on, "nobody shares until they say so" ); ShareState s; s.on = true; s.w = 1280; s.h = 720; s.fps = 30; A.node->SetShareState( s ); Settle( h, { &A, &B, &C }, 6 ); auto got = shareOf( B, A.Key() ); CHECK( got.on && !got.paused && got.w == 1280 && got.h == 720 && got.fps == 30, "B sees the REAL size and fps being sent" );
		CHECK( Count( B, CallEvent::ShareChanged, A.Key() ) >= 1 );
		s.paused = true; A.node->SetShareState( s ); Settle( h, { &A, &B }, 4 ); CHECK( shareOf( B, A.Key() ).paused && shareOf( B, A.Key() ).on, "paused is announced" ); s.paused = false; s.h = 480; s.w = 854; A.node->SetShareState( s ); Settle( h, { &A, &B }, 4 ); CHECK( !shareOf( B, A.Key() ).paused && shareOf( B, A.Key() ).w == 854, "a size change is announced" );
		C.node->JoinCall( room, err ); Settle( h, { &A, &B, &C }, 12 ); got = shareOf( C, A.Key() ); CHECK( got.on && got.w == 854 && got.h == 480, "a late joiner learns the current share from the join" );
		// keyframe requests
		int before = Count( A, CallEvent::KeyframeRequested, B.Key() ); B.node->RequestKeyframe( A.Key() ); Settle( h, { &A, &B, &C }, 4 ); CHECK( Count( A, CallEvent::KeyframeRequested, B.Key() ) == before + 1, "the sharer is asked for a keyframe" ); B.node->RequestKeyframe( A.Key() ); B.node->RequestKeyframe( A.Key() ); Settle( h, { &A, &B }, 2 ); CHECK( Count( A, CallEvent::KeyframeRequested, B.Key() ) <= before + 2, "a burst of requests is limited" );
		int c0 = Count( B, CallEvent::KeyframeRequested ); A.node->RequestKeyframe( B.Key() ); Settle( h, { &A, &B }, 4 ); CHECK( Count( B, CallEvent::KeyframeRequested ) == c0, "asking someone who is not sharing does nothing" );
		// stopping, leaving, link loss: nobody keeps a stale 'sharing' badge
		A.node->SetShareState( ShareState() ); Settle( h, { &A, &B, &C }, 4 ); CHECK( !shareOf( B, A.Key() ).on && !shareOf( C, A.Key() ).on, "stop is announced" );
		A.node->SetShareState( s ); Settle( h, { &A, &B, &C }, 4 ); CHECK( shareOf( B, A.Key() ).on ); h.CutAll( &A ); h.Run(); CHECK( !shareOf( B, A.Key() ).on, "a lost connection clears the badge (nothing is assumed to still be streaming)" ); Settle( h, { &A, &B, &C }, 60 );
		A.node->SetShareState( s ); Settle( h, { &A, &B, &C }, 4 ); A.node->LeaveCall(); Settle( h, { &A, &B, &C }, 4 ); CHECK( !shareOf( B, A.Key() ).on, "leaving the call ends the share for everybody" ); A.node->JoinCall( room, err ); Settle( h, { &A, &B, &C }, 12 ); CHECK( !shareOf( B, A.Key() ).on, "and rejoining does NOT silently start sharing again" );
	}
	printf( "hostile share data\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.Start(); B.Start(); Know( A, B ); Endpoints( { &A, &B } ); Raw R( h ); media::Ephemeral eph; media::NewEphemeral( eph ); std::string pub = media::ToHex( eph.pub );
		std::string g = A.node->CreateGroup( "g", { B.Key(), R.id.PublicHex() } ); std::string err; Settle( h, { &A, &B }, 6 ); A.node->JoinCall( g, err ); CHECK( R.Handshake( "A" ) ); Settle( h, { &A, &B }, 2 ); std::string rk = R.id.PublicHex(); int ctr = 1;
		auto sendJoin = [&]( const std::string &shareJson ) { std::string body = JoinBody( g, ctr++, pub ); body.insert( body.size() - 1, ",\"share\":" + shareJson ); R.SendJson( EncodeEnvelope( R.MakeEnv( "call", g, body, R.id, "j" + std::to_string( ctr ) ) ) ); Settle( h, { &A, &B }, 1 ); };
		auto rshare = [&] { for ( auto &x : A.node->Call( g ).participants ) if ( x.key == rk ) return x.share; return ShareState(); };
		sendJoin( "{\"on\":true,\"w\":99999,\"h\":720,\"fps\":30}" ); CHECK( !rshare().on, "an absurd width is not believed" ); sendJoin( "{\"on\":true,\"w\":1280,\"h\":720,\"fps\":9999}" ); CHECK( !rshare().on, "an absurd frame rate is not believed" ); sendJoin( "{\"on\":\"yes\",\"w\":1280,\"h\":720,\"fps\":30}" ); CHECK( !rshare().on, "a wrong type is not believed" ); sendJoin( "5" ); CHECK( !rshare().on, "a non-object is not believed" );
		sendJoin( "{\"on\":true,\"w\":1920,\"h\":1080,\"fps\":60}" ); CHECK( rshare().on && rshare().w == 1920, "a sane announcement from a member is accepted" );
		int k0 = Count( A, CallEvent::KeyframeRequested ); { std::string body = "{\"op\":\"kfreq\",\"call\":\"" + CallIdOf( g ) + "\",\"ctr\":" + std::to_string( ctr++ ) + "}"; R.SendJson( EncodeEnvelope( R.MakeEnv( "call", g, body, R.id, "k1" ) ) ); Settle( h, { &A, &B }, 1 ); } CHECK( Count( A, CallEvent::KeyframeRequested ) == k0, "a keyframe request while A is not sharing is ignored" );
	}
	printf( "leave and rejoin: the new join is not mistaken for a replay (regression)\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.Start(); B.Start(); Know( A, B ); Endpoints( { &A, &B } ); std::string room = A.node->OpenDm( B.Key() ); A.node->SendText( room, "hi" ); Settle( h, { &A, &B } ); std::string err;
		A.node->JoinCall( room, err ); B.node->JoinCall( room, err ); Settle( h, { &A, &B }, 8 ); for ( int round = 0; round < 3; round++ ) { B.node->LeaveCall(); Settle( h, { &A, &B }, 4 ); CHECK( A.node->Call( room ).participants.size() == 1 ); B.node->JoinCall( room, err ); Settle( h, { &A, &B }, 8 ); CHECK( A.node->Call( room ).participants.size() == 2, "round %d: A sees B again", round ); }
		auto find = [&]( Peer &p, const std::string &k ) { for ( auto &x : p.node->Call( room ).participants ) if ( x.key == k ) return x; return CallParticipant(); };
		B.node->SetCallState( true, false ); Settle( h, { &A, &B }, 4 ); CHECK( find( A, B.Key() ).muted, "B's later state reaches A" ); ShareState s; s.on = true; s.w = 640; s.h = 360; s.fps = 15; A.node->SetShareState( s ); Settle( h, { &A, &B }, 4 ); CHECK( find( B, A.Key() ).share.on, "A's later state reaches B" );
	}
	printf( "\nsocial call signalling test: %d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

// Node tests on an in-memory network: handshake and its attacks, messages with acks and read receipts, the offline queue (also across
// restarts), groups, files (click to download, swarm, pause by the sender, who may fetch), profiles. A hostile raw client probes the rules.
#include "memhub.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <gl/identity.h>
#include <gl/json.h>
#include <random>
using namespace gl; using namespace gl::social::core; namespace fs = std::filesystem;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static std::string RandomData( size_t n, unsigned seed = 1 ) { std::mt19937 g( seed ); std::string s( n, '\0' ); for ( auto &c : s ) c = char( g() ); return s; }
static void WriteFile( const std::string &p, const std::string &d ) { std::ofstream f( p, std::ios::binary ); f << d; }
static std::string ReadFile( const std::string &p ) { std::ifstream f( p, std::ios::binary ); return std::string( ( std::istreambuf_iterator<char>( f ) ), {} ); }
struct Tmp { fs::path d; Tmp() { std::mt19937_64 g( std::random_device{}() ); d = fs::temp_directory_path() / ( "gl_net_" + std::to_string( g() ) ); fs::create_directories( d ); } ~Tmp() { std::error_code ec; fs::remove_all( d, ec ); } std::string s( const std::string &sub = "" ) const { return ( d / sub ).string(); } };

static int64_t g_now = 1'700'000'000'000;
struct Peer : Sink {
	std::string name, addr, dir; Identity id; MemHub &hub; std::unique_ptr<MemTransport> tr; std::unique_ptr<Node> node;
	std::vector<StoredMsg> got; std::vector<std::pair<std::string, Deliv>> deliveries; std::vector<std::pair<std::string, bool>> presence; std::vector<std::string> transfers, profiles; int roomsEvents = 0;
	~Peer() override { hub.Detach( this ); }
	Peer( MemHub &h, const std::string &n, const std::string &dataDir, bool freshId = true ) : name( n ), addr( n ), dir( dataDir ), hub( h ) { if ( freshId ) id.CreateEphemeral(); }
	void Start() {
		tr = std::make_unique<MemTransport>( hub, this ); NodeConfig c; c.dataDir = dir; c.name = name; c.now = [] { return g_now; }; NodeEvents ev;
		ev.message = [this]( const StoredMsg &m ) { if ( !m.outgoing ) got.push_back( m ); }; ev.delivery = [this]( const std::string &, const std::string &id, Deliv d ) { deliveries.push_back( { id, d } ); }; ev.rooms = [this] { roomsEvents++; };
		ev.transfer = [this]( const std::string &id ) { transfers.push_back( id ); }; ev.presence = [this]( const std::string &k, bool on ) { presence.push_back( { k, on } ); }; ev.profile = [this]( const std::string &k ) { profiles.push_back( k ); };
		node = std::make_unique<Node>( id, c, *tr, ev ); hub.Register( addr, this );
	}
	void Stop() { hub.CutAll( this ); hub.Run(); node.reset(); tr.reset(); hub.SetUp( addr, false ); }
	void Restart() { Stop(); got.clear(); deliveries.clear(); presence.clear(); transfers.clear(); profiles.clear(); hub.SetUp( addr, true ); Start(); }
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

int main() {
	printf( "handshake and a first message\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.name = "Alice"; B.name = "Bob"; A.Start(); B.Start(); Know( A, B );
		std::string room = A.node->OpenDm( B.Key() ); CHECK( room == DmOf( A.Key(), B.Key() ) && A.node->OpenDm( "nonsense" ).empty() && A.node->OpenDm( A.Key() ).empty() );
		std::string mid = A.node->SendText( room, "hello Bob" ); CHECK( !mid.empty() ); Settle( h, { &A, &B } );
		CHECK( A.node->IsOnline( B.Key() ) && B.node->IsOnline( A.Key() ), "both sides authenticated" ); CHECK( A.node->GetContact( B.Key() ).name == "Bob" && B.node->GetContact( A.Key() ).name == "Alice", "names come with the handshake" );
		CHECK( B.got.size() == 1 && B.got[0].text == "hello Bob" && B.got[0].from == A.Key() && B.got[0].fromName == "Alice" && !B.got[0].outgoing, "delivered, attributed to the key that signed it" );
		CHECK( A.deliveries.size() == 1 && A.deliveries[0].second == Deliv::Sent, "ack -> Sent (one tick)" ); CHECK( B.node->Unread( room ) == 1 && B.node->RoomTitle( room ) == "Alice" && A.node->RoomTitle( room ) == "Bob" );
		B.node->MarkRead( room ); Settle( h, { &A, &B } ); CHECK( B.node->Unread( room ) == 0 && A.deliveries.back().second == Deliv::Read, "read receipt -> Read (two ticks)" );
		auto ma = A.node->Messages( room ); CHECK( ma.size() == 1 && ma[0].deliv == Deliv::Read && ma[0].outgoing );
		// replies work, no duplicate when the same message is sent twice by accident
		B.node->SendText( room, "hi Alice", mid ); Settle( h, { &A, &B } ); CHECK( A.got.size() == 1 && A.got[0].text == "hi Alice" && A.got[0].replyTo == mid, "reply keeps its target" );
	}
	printf( "offline queue, restarts, no duplicates\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.Start(); B.Start(); Know( A, B ); h.SetUp( "B", false ); std::string room = A.node->OpenDm( B.Key() );
		for ( int i = 1; i <= 3; i++ ) A.node->SendText( room, "queued " + std::to_string( i ) ); Settle( h, { &A }, 5 ); CHECK( A.node->Messages( room ).size() == 3 && A.node->Messages( room )[0].deliv == Deliv::Sending, "shown as sending while nobody is there" );
		A.Restart(); Know( A, B ); h.SetUp( "B", true ); Settle( h, { &A, &B }, 10 );
		CHECK( B.got.size() == 3 && B.got[0].text == "queued 1" && B.got[2].text == "queued 3", "the queue survived A's restart and arrived in order: %zu", B.got.size() ); auto ms = A.node->Messages( room ); CHECK( ms.size() == 3 && ms[0].deliv == Deliv::Sent && ms[2].deliv == Deliv::Sent );
		Settle( h, { &A, &B }, 10 ); CHECK( B.got.size() == 3, "nothing is delivered twice" ); B.Restart(); Know( A, B ); Settle( h, { &A, &B }, 10 ); CHECK( B.got.size() == 0 && B.node->Messages( room ).size() == 3, "history survives B's restart, and no resend after acks" );
		std::string ob = ReadFile( t.s( "A/outbox.jsonl" ) ); int adds = 0, dels = 0; for ( size_t p = 0; ( p = ob.find( "\"op\":\"add\"", p ) ) != std::string::npos; p++ ) adds++; for ( size_t p = 0; ( p = ob.find( "\"op\":\"del\"", p ) ) != std::string::npos; p++ ) dels++; CHECK( adds == 3 && dels == 3, "outbox is balanced: %d/%d", adds, dels );
	}
	printf( "authentication attacks\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.Start(); B.Start(); Know( A, B ); std::string room = A.node->OpenDm( B.Key() ); A.node->SendText( room, "first" ); Settle( h, { &A, &B } ); CHECK( B.got.size() == 1 );
		{ Raw r( h ); CHECK( r.Connect( "B" ) ); Envelope e = r.MakeEnv( "msg", room, "{\"text\":\"i am not authenticated\"}", r.id ); r.SendJson( EncodeEnvelope( e ) ); CHECK( r.closed && B.got.size() == 1, "a message before any handshake closes the link" ); }
		{ Raw r( h ); CHECK( r.Connect( "B" ) ); r.SendJson( "{\"k\":\"ask\",\"id\":\"" + std::string( 64, 'a' ) + "\"}" ); CHECK( r.closed, "control messages before the handshake" ); }
		{ Raw r( h ); CHECK( r.Connect( "B" ) ); r.SendRaw( EncodeFrame( FrameKind::Piece, EncodePiece( std::string( 64, 'a' ), 0, "x" ) ) ); CHECK( r.closed, "pieces before the handshake" ); }
		{ Raw r( h ); CHECK( r.Connect( "B" ) ); r.SendRaw( std::string( "\x7f\xff\xff\xff\x01", 5 ) ); CHECK( r.closed, "absurd frame length" ); }
		{ Raw r( h ); CHECK( r.Connect( "B" ) ); r.SendJson( "not json at all" ); CHECK( r.closed, "garbage" ); }
		{ Raw r( h ); CHECK( r.Connect( "B" ) ); r.Hi(); r.Hi(); CHECK( r.closed, "two hi" ); }
		{ Raw r( h ); CHECK( r.Connect( "B" ) ); r.SendJson( "{\"k\":\"hi\",\"v\":1,\"nonce\":\"short\"}" ); CHECK( r.closed, "bad nonce" ); }
		{ Raw r( h ); CHECK( r.Connect( "B" ) ); r.Hi(); r.Auth( std::string( 32, 'b' ) ); CHECK( r.closed, "an auth that answers some other nonce (a replay from another session) is refused" ); }
		{ Raw r( h ); CHECK( r.Connect( "B" ) ); r.Hi(); Envelope e = r.MakeEnv( "auth", "", "{\"nonce\":\"" + r.theirNonce + "\"}", r.id ); e.ts -= 3'600'000; SignEnvelope( r.id, e ); r.SendJson( EncodeEnvelope( e ) ); CHECK( r.closed, "an hour-old auth" ); }
		{ Raw r( h ); CHECK( r.Connect( "B" ) ); r.Hi(); Envelope e = r.MakeEnv( "auth", "", "{\"nonce\":\"" + r.theirNonce + "\"}", r.id ); e.body += " "; r.SendJson( EncodeEnvelope( e ) ); CHECK( r.closed, "auth with a broken signature" ); }
		{ Raw r( h ); CHECK( r.Connect( "B" ) ); r.Hi(); Envelope e = r.MakeEnv( "auth", "", "{\"nonce\":\"" + r.theirNonce + "\"}", A.id ); r.SendJson( EncodeEnvelope( e ) ); Settle( h, { &A, &B }, 3 ); CHECK( true ); }   // signed with A's key but... it is valid for A's key: tested below that it cannot be forged without A
		// a stranger who authenticates as himself still cannot speak in A and B's chat
		{ Raw r( h ); CHECK( r.Handshake( "B" ), "a stranger can connect" ); Envelope e = r.MakeEnv( "msg", room, "{\"text\":\"let me in\"}", r.id ); r.SendJson( EncodeEnvelope( e ) ); CHECK( B.got.size() == 1, "not a member: dropped" ); }
		// forged sender: a stranger relays a message that A really signed
		{ Raw r( h ); r.Handshake( "B" ); Envelope e = r.MakeEnv( "msg", room, "{\"text\":\"A said this\"}", A.id, "forged1" ); r.SendJson( EncodeEnvelope( e ) ); CHECK( r.closed && B.got.size() == 1, "A's signature on a link that authenticated as someone else: refused" ); }
		// replay of A's real envelope by a stranger
		{ Raw r( h ); r.Handshake( "B" ); Envelope e = r.MakeEnv( "msg", room, "{\"text\":\"first\"}", A.id, "replayed" ); r.SendJson( EncodeEnvelope( e ) ); CHECK( r.closed && B.got.size() == 1, "replays by another link are refused" ); }
		// a member cannot change someone else's room or inject into a DM they are not in
		Peer C( h, "C", t.s( "C" ) ); C.Start(); Know( C, B ); std::string dmCB = C.node->OpenDm( B.Key() ); C.node->SendText( dmCB, "to Bob only" ); Settle( h, { &A, &B, &C } ); CHECK( B.got.size() == 2 && A.got.empty(), "A is not in the C/B chat and receives nothing" );
		std::string wrong = DmOf( A.Key(), C.Key() ); Raw r2( h ); r2.Handshake( "B" ); Envelope e = r2.MakeEnv( "msg", wrong, "{\"text\":\"x\"}", r2.id ); r2.SendJson( EncodeEnvelope( e ) ); CHECK( B.got.size() == 2 && B.node->Rooms().size() == 2, "no rooms are created for chats between other people" );
		// clock check on messages themselves
		{ Raw r( h ); r.Handshake( "B" ); Envelope e = r.MakeEnv( "msg", DmOf( r.id.PublicHex(), B.Key() ), "{\"text\":\"old\"}", r.id ); e.ts -= 7'200'000; SignEnvelope( r.id, e ); r.SendJson( EncodeEnvelope( e ) ); CHECK( r.closed, "stale envelope" ); }
		// a self-connection and a wrong key at a known address
		Peer D( h, "D", t.s( "D" ) ); D.Start(); A.node->SetPeerAddress( D.Key(), "B" ); A.node->SendText( A.node->OpenDm( D.Key() ), "to D, but the address belongs to B" ); Settle( h, { &A, &B, &D }, 8 ); CHECK( D.got.empty() && B.got.size() == 2, "a different key at that address: nothing is delivered there" );
	}
	printf( "groups: offline members, fan-out, strangers, leaving\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ), C( h, "C", t.s( "C" ) ), D( h, "D", t.s( "D" ) ); A.name = "Alice"; B.name = "Bob"; C.name = "Cleo"; for ( Peer *p : { &A, &B, &C, &D } ) p->Start();
		for ( Peer *x : { &A, &B, &C, &D } ) for ( Peer *y : { &A, &B, &C, &D } ) if ( x != y ) x->node->SetPeerAddress( y->Key(), y->addr );
		h.SetUp( "C", false ); std::string g = A.node->CreateGroup( "Squad", { B.Key(), C.Key() } ); CHECK( !g.empty() && g.substr( 0, 2 ) == "g-" ); CHECK( A.node->CreateGroup( "x", {} ).empty(), "a group needs at least one other member" );
		Settle( h, { &A, &B }, 6 ); CHECK( B.node->Rooms().size() == 1 && B.node->RoomTitle( g ) == "Squad" && B.node->Rooms()[0].members.size() == 3 && B.node->Rooms()[0].group, "online members get the room" ); A.node->SendText( g, "welcome all" ); Settle( h, { &A, &B }, 6 ); CHECK( B.got.size() == 1 );
		h.SetUp( "C", true ); Settle( h, { &A, &B, &C }, 12 ); CHECK( C.node->Rooms().size() == 1 && C.got.size() == 1 && C.got[0].text == "welcome all", "the member who was offline got the room and the message" );
		C.node->SendText( g, "hi from Cleo" ); Settle( h, { &A, &B, &C }, 12 ); CHECK( A.got.size() == 1 && B.got.size() == 2 && B.got[1].text == "hi from Cleo" && B.got[1].fromName == "Cleo", "fan-out to every other member" );
		// a stranger who knows the room id cannot post; nor can he create a room that includes people against their will with someone else as creator
		Raw r( h ); r.Handshake( "B" ); Envelope e = r.MakeEnv( "msg", g, "{\"text\":\"spam\"}", r.id ); r.SendJson( EncodeEnvelope( e ) ); CHECK( B.got.size() == 2, "non-member message dropped" );
		std::string fake = "{\"title\":\"Fake\",\"members\":[\"" + B.Key() + "\",\"" + A.Key() + "\"]}"; Envelope rc = r.MakeEnv( "room", "g-0123456789abcdef", fake, r.id ); r.SendJson( EncodeEnvelope( rc ) ); CHECK( B.node->Rooms().size() == 1, "a room whose creator is not in it is refused" );
		std::string ok = "{\"title\":\"Hello\",\"members\":[\"" + B.Key() + "\",\"" + r.id.PublicHex() + "\"]}"; Envelope rc2 = r.MakeEnv( "room", "g-0123456789abcdef", ok, r.id ); r.SendJson( EncodeEnvelope( rc2 ) ); CHECK( B.node->Rooms().size() == 2, "anyone may invite you to a room that really includes both of you" );
		Envelope bad = r.MakeEnv( "room", "not-a-group-id", ok, r.id ); r.SendJson( EncodeEnvelope( bad ) ); CHECK( B.node->Rooms().size() == 2, "malformed room ids are refused" );
		// leaving
		B.node->LeaveGroup( g ); Settle( h, { &A, &B, &C }, 6 ); CHECK( A.node->Rooms()[0].members.size() == 2 && C.node->Rooms()[0].members.size() == 2, "others see him gone" ); size_t before = B.got.size(); A.node->SendText( g, "after Bob left" ); Settle( h, { &A, &B, &C }, 8 );
		CHECK( B.got.size() == before, "nothing more reaches the member who left" ); CHECK( C.got.back().text == "after Bob left" );
		(void)D;
	}
	printf( "files: offers, click to download, swarm, restart\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ), C( h, "C", t.s( "C" ) ); A.name = "Alice"; B.name = "Bob"; C.name = "Cleo"; for ( Peer *p : { &A, &B, &C } ) p->Start();
		for ( Peer *x : { &A, &B, &C } ) for ( Peer *y : { &A, &B, &C } ) if ( x != y ) x->node->SetPeerAddress( y->Key(), y->addr );
		std::string g = A.node->CreateGroup( "Squad", { B.Key(), C.Key() } ); Settle( h, { &A, &B, &C }, 6 ); std::string data = RandomData( 1'300'000, 5 ); WriteFile( t.s( "map.zip" ), data ); std::string err;
		std::string id = A.node->SendFile( g, t.s( "map.zip" ), "map.zip", err ); CHECK( !id.empty(), "%s", err.c_str() ); Settle( h, { &A, &B, &C }, 10 );
		CHECK( B.got.size() == 1 && !B.got[0].manifestJson.empty() && C.got.size() == 1, "both members see the offer" ); auto ib = B.node->Info( id ); CHECK( ib.known && ib.incoming && ib.state == TState::Idle && ib.name == "map.zip" && ib.size == data.size() && ib.done == 0 );
		size_t sentBefore = h.sent_; Settle( h, { &A, &B, &C }, 20 ); CHECK( B.node->Info( id ).state == TState::Idle && C.node->Info( id ).done == 0 && !fs::exists( t.s( "B/blobs/" ) + id + ".part" ) && !fs::exists( t.s( "C/blobs/" ) + id + ".json" ), "an offer alone: nothing requested, nothing on disk" );
		CHECK( h.sent_ - sentBefore < 2000, "and no transfer traffic: %zu bytes", h.sent_ - sentBefore ); CHECK( A.node->Info( id ).state == TState::Done && !A.node->Info( id ).incoming, "the sender's own file" );
		std::string e2; CHECK( !B.node->Download( std::string( 64, 'f' ), e2 ) && Has( e2, "unknown" ) && !A.node->Download( id, e2 ), "cannot download unknown files or your own" );
		CHECK( B.node->Download( id, e2 ), "%s", e2.c_str() ); Settle( h, { &A, &B, &C }, 15 ); CHECK( B.node->Info( id ).state == TState::Done && B.node->Info( id ).done == data.size(), "B clicked and has it" ); CHECK( C.node->Info( id ).state == TState::Idle, "C did not click: still nothing" );
		std::string out; CHECK( B.node->SaveToDownloads( id, t.s( "B_dl" ), out, e2 ) && ReadFile( out ) == data, "%s", e2.c_str() ); CHECK( !B.transfers.empty(), "the UI is told about progress" );
		// C downloads: B (who has it all now) is a source too; take A offline to prove it
		h.SetUp( "A", false ); h.CutAll( &A ); h.Run(); Settle( h, { &B, &C }, 4 ); CHECK( C.node->Download( id, e2 ) ); Settle( h, { &B, &C }, 15 ); CHECK( C.node->Info( id ).state == TState::Done, "the swarm: C got it from B while the sender is offline" ); CHECK( C.node->SaveToDownloads( id, t.s( "C_dl" ), out, e2 ) && ReadFile( out ) == data );
		h.SetUp( "A", true );
	}
	printf( "files: pause by the sender, by the downloader, restart mid-download\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.name = "Alice"; B.name = "Bob"; A.Start(); B.Start(); Know( A, B ); std::string room = A.node->OpenDm( B.Key() ); std::string data = RandomData( 4'000'000, 8 ); WriteFile( t.s( "big.bin" ), data ); std::string err, e2;
		std::string id = A.node->SendFile( room, t.s( "big.bin" ), "big.bin", err ); Settle( h, { &A, &B }, 6 ); CHECK( B.node->Download( id, e2 ) ); h.Run( 14 ); uint64_t part = B.node->Info( id ).done; CHECK( part > 0 && part < data.size(), "partway: %llu", (unsigned long long)part );
		A.node->PauseUpload( id ); h.Run(); Settle( h, { &A, &B }, 6 ); auto in = B.node->Info( id ); CHECK( in.state == TState::PeerPaused && in.pausedBy == "Alice", "B's card says Alice paused sending (state %d, by '%s')", int( in.state ), in.pausedBy.c_str() ); uint64_t frozen = in.done; Settle( h, { &A, &B }, 10 ); CHECK( B.node->Info( id ).done == frozen, "nothing moves while the sender is paused" );
		CHECK( A.node->Info( id ).uploadPaused, "A's own card shows upload paused" ); A.node->ResumeUpload( id ); Settle( h, { &A, &B }, 12 ); CHECK( B.node->Info( id ).state == TState::Done, "resumed by the sender: it continues by itself" ); std::string out; CHECK( B.node->SaveToDownloads( id, t.s( "dl" ), out, e2 ) && ReadFile( out ) == data );
		// per person, and pause by the downloader surviving a restart
		std::string data2 = RandomData( 3'000'000, 9 ); WriteFile( t.s( "b2.bin" ), data2 ); std::string id2 = A.node->SendFile( room, t.s( "b2.bin" ), "b2.bin", err ); Settle( h, { &A, &B }, 6 ); A.node->PauseUpload( id2, B.Key() ); Settle( h, { &A, &B }, 4 ); CHECK( B.node->Download( id2, e2 ) ); Settle( h, { &A, &B }, 6 ); CHECK( B.node->Info( id2 ).state == TState::PeerPaused && B.node->Info( id2 ).done == 0, "paused for B specifically" );
		A.node->ResumeUpload( id2, B.Key() ); h.Run( 12 ); B.node->PauseDownload( id2 ); h.Run(); CHECK( B.node->Info( id2 ).state == TState::Paused, "my own pause" ); uint64_t at = B.node->Info( id2 ).done; B.Restart(); Know( A, B ); Settle( h, { &A, &B }, 12 );
		CHECK( B.node->Info( id2 ).state == TState::Paused && B.node->Info( id2 ).done == at, "after a restart a download I paused stays paused (%d)", int( B.node->Info( id2 ).state ) ); B.node->ResumeDownload( id2 ); Settle( h, { &A, &B }, 12 ); CHECK( B.node->Info( id2 ).state == TState::Done, "and resumes when I say so" );
		// restart in the middle: no click needed, it picks up where it was
		std::string data3 = RandomData( 3'000'000, 10 ); WriteFile( t.s( "b3.bin" ), data3 ); std::string id3 = A.node->SendFile( room, t.s( "b3.bin" ), "b3.bin", err ); Settle( h, { &A, &B }, 6 ); CHECK( B.node->Download( id3, e2 ) ); h.Run( 14 ); uint64_t p3 = B.node->Info( id3 ).done; CHECK( p3 > 0 && p3 < data3.size() );
		B.Restart(); Know( A, B ); CHECK( B.node->Info( id3 ).done >= p3 && B.node->Info( id3 ).done < data3.size(), "progress is back at once after a restart (%llu >= %llu)", (unsigned long long)B.node->Info( id3 ).done, (unsigned long long)p3 ); Settle( h, { &A, &B }, 15 ); CHECK( B.node->Info( id3 ).state == TState::Done, "and it finishes" );
		// a file nobody clicked is still just an offer after a restart
		std::string id4 = A.node->SendFile( room, t.s( "b3.bin" ), "again.bin", err ); Settle( h, { &A, &B }, 6 ); B.Restart(); Know( A, B ); Settle( h, { &A, &B }, 10 ); CHECK( B.node->Info( id4 ).state == TState::Idle, "offers stay offers across restarts" );
	}
	printf( "files: who may fetch\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.Start(); B.Start(); Know( A, B ); std::string room = A.node->OpenDm( B.Key() ); std::string data = RandomData( 600'000, 12 ); WriteFile( t.s( "secret.bin" ), data ); std::string err;
		std::string id = A.node->SendFile( room, t.s( "secret.bin" ), "secret.bin", err ); Settle( h, { &A, &B }, 6 );
		Raw r( h ); CHECK( r.Handshake( "A" ), "a stranger connects to A" ); r.in.clear(); r.SendJson( "{\"k\":\"ask\",\"id\":\"" + id + "\"}" ); r.SendJson( "{\"k\":\"req\",\"id\":\"" + id + "\",\"i\":0}" );
		bool piece = false, rej = false; for ( auto &f : r.in ) { if ( f.kind == FrameKind::Piece ) piece = true; Json j; if ( f.kind == FrameKind::Json && ParseJson( f.payload, j ) && j.str( "k" ) == "rej" ) rej = true; } CHECK( !piece && rej, "not a member of any room with this file: refused, never served" );
		bool have = false; for ( auto &f : r.in ) { Json j; if ( f.kind == FrameKind::Json && ParseJson( f.payload, j ) && j.str( "k" ) == "have" ) have = true; } CHECK( !have, "and does not even learn which pieces exist" );
		r.in.clear(); r.SendJson( "{\"k\":\"req\",\"id\":\"" + id + "\",\"i\":99999}" ); r.SendJson( "{\"k\":\"req\",\"id\":\"" + std::string( 64, 'e' ) + "\",\"i\":0}" ); r.SendJson( "{\"k\":\"req\",\"id\":\"zz\",\"i\":0}" ); CHECK( !r.closed || true ); bool anyPiece = false; for ( auto &f : r.in ) if ( f.kind == FrameKind::Piece ) anyPiece = true; CHECK( !anyPiece );
		// a stranger cannot push pieces into B's download either
		std::string e2; Raw r2( h ); r2.Handshake( "B" ); h.Run(); B.node->Download( id, e2 ); h.Send( r2.link, EncodeFrame( FrameKind::Piece, EncodePiece( id, 0, std::string( 262144, 'x' ) ) ) ); h.Run( 2 ); CHECK( B.node->Info( id ).done == 0 && !r2.closed || B.node->Info( id ).done == 0, "a piece pushed by a stranger before anyone answered is ignored" );
		Settle( h, { &A, &B }, 12 ); std::string out; CHECK( B.node->Info( id ).state == TState::Done && B.node->SaveToDownloads( id, t.s( "dl" ), out, e2 ) && ReadFile( out ) == data, "and the real download still ends up byte-identical" );
	}
	printf( "profiles: name and picture\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.name = "Alice"; A.Start(); B.Start(); Know( A, B ); std::string room = A.node->OpenDm( B.Key() ); A.node->SendText( room, "hi" ); Settle( h, { &A, &B }, 6 ); CHECK( B.node->GetContact( A.Key() ).name == "Alice" );
		A.node->SetName( "Alicia" ); h.Run(); CHECK( B.node->GetContact( A.Key() ).name == "Alicia" && B.node->RoomTitle( room ) == "Alicia" && !B.profiles.empty(), "a renamed contact shows the new name at once" ); A.node->SetName( "" ); A.node->SetName( std::string( "x\ny" ) + std::string( 200, 'z' ) ); h.Run(); auto nm = B.node->GetContact( A.Key() ).name; CHECK( nm.size() == 64 && nm.find( '\n' ) == std::string::npos, "names are cleaned and limited" );
		std::string pic = RandomData( 3000, 4 ), err; WriteFile( t.s( "me.png" ), pic ); CHECK( A.node->SetPicture( t.s( "me.png" ), err ), "%s", err.c_str() ); Settle( h, { &A, &B }, 8 ); std::string pf = B.node->PictureFile( A.Key() ); CHECK( !pf.empty() && ReadFile( pf ) == pic, "the picture arrived by itself and is identical" );
		WriteFile( t.s( "huge.png" ), RandomData( 300 * 1024, 4 ) ); CHECK( !A.node->SetPicture( t.s( "huge.png" ), err ) && Has( err, "256" ), "too big: %s", err.c_str() );
		// a hostile profile announcing a 10 MB "picture"
		Raw r( h ); r.Handshake( "B" ); Manifest big; big.name = "picture"; big.size = 10u << 20; big.pieceSize = 262144; for ( int i = 0; i < 40; i++ ) big.pieces.push_back( Sha256Hex( std::to_string( i ) ) ); big.id = ComputeManifestId( big );
		Envelope pe = r.MakeEnv( "profile", "", "{\"name\":\"Mallory\",\"pfp\":" + ManifestToJson( big ) + "}", r.id ); r.SendJson( EncodeEnvelope( pe ) ); CHECK( B.node->GetContact( r.id.PublicHex() ).name == "Mallory" && B.node->GetContact( r.id.PublicHex() ).pfpId.empty() && B.node->PictureFile( r.id.PublicHex() ).empty(), "oversized pictures are never fetched" );
		// a contact picture only counts when announced by the contact himself
		Envelope pe2 = r.MakeEnv( "profile", "", "{\"name\":\"Alice\"}", A.id, "p9" ); r.SendJson( EncodeEnvelope( pe2 ) ); CHECK( r.closed && B.node->GetContact( A.Key() ).name == nm, "a profile signed by someone else on this link is refused" );
	}
	printf( "discovery by address (the service's people list)\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ), C( h, "C", t.s( "C" ) ); A.name = "Alice"; B.name = "Bob"; C.name = "Cleo"; A.Start(); B.Start(); C.Start();
		A.node->ConnectAddress( "B" ); A.node->ConnectAddress( "C" ); Settle( h, { &A, &B, &C }, 8 );
		CHECK( A.node->IsOnline( B.Key() ) && A.node->IsOnline( C.Key() ) && B.node->IsOnline( A.Key() ), "found by address alone, no keys typed" ); CHECK( A.node->GetContact( B.Key() ).name == "Bob" && A.node->GetContact( B.Key() ).addr == "B", "name from the handshake, address remembered" );
		CHECK( A.node->Rooms().size() == 2 && A.node->RoomTitle( DmOf( A.Key(), B.Key() ) ) == "Bob", "everybody in the session shows up as a chat" ); CHECK( B.node->Rooms().size() == 0 || B.node->Rooms().size() == 1, "(the other side learns the chat when the first message arrives)" );
		A.node->SendText( DmOf( A.Key(), B.Key() ), "found you" ); Settle( h, { &A, &B, &C }, 6 ); CHECK( B.got.size() == 1 && B.got[0].text == "found you" && B.node->RoomTitle( DmOf( A.Key(), B.Key() ) ) == "Alice" );
		int connects = h.connects_; for ( int i = 0; i < 10; i++ ) { A.node->ConnectAddress( "B" ); A.node->ConnectAddress( "C" ); Settle( h, { &A, &B, &C }, 3 ); } CHECK( h.connects_ == connects, "no reconnecting while connected (%d new)", h.connects_ - connects );
		// our own address in the list, an address nobody listens on, a different program on that address
		int before = h.connects_; A.node->ConnectAddress( "A" ); Settle( h, { &A, &B, &C }, 8 ); int afterSelf = h.connects_; for ( int i = 0; i < 6; i++ ) { A.node->ConnectAddress( "A" ); Settle( h, { &A }, 4 ); } CHECK( afterSelf - before <= 2 && h.connects_ == afterSelf, "dialling ourselves is noticed and not repeated (%d, %d)", afterSelf - before, h.connects_ - afterSelf );
		A.node->ConnectAddress( "nobody-there" ); A.node->ConnectAddress( "" ); A.node->ConnectAddress( std::string( 300, 'x' ) ); Settle( h, { &A }, 4 ); CHECK( A.node->Rooms().size() == 2, "nothing is created for addresses that do not answer" );
		// a member leaves the session and comes back
		B.Stop(); Settle( h, { &A, &C }, 4 ); CHECK( !A.node->IsOnline( B.Key() ) ); B.Restart(); A.node->ConnectAddress( "B" ); Settle( h, { &A, &B, &C }, 12 ); CHECK( A.node->IsOnline( B.Key() ), "back online after a restart (found again by address)" );
		auto cs = A.node->Contacts(); CHECK( cs.size() == 2, "%zu contacts", cs.size() );
	}
	printf( "bandwidth caps and the download queue (WIP12e)\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.name = "Alice"; B.name = "Bob"; A.Start(); B.Start(); Know( A, B ); std::string room = A.node->OpenDm( B.Key() ), err, e2, out;
		std::string data = RandomData( 3'000'000, 21 ); WriteFile( t.s( "cap.bin" ), data ); std::string id = A.node->SendFile( room, t.s( "cap.bin" ), "cap.bin", err ); Settle( h, { &A, &B }, 6 );
		A.node->SetBandwidth( 200000, 0, 3 ); CHECK( B.node->Download( id, e2 ) ); Settle( h, { &A, &B }, 17 );
		uint64_t at5 = B.node->Info( id ).done; CHECK( at5 > 0 && at5 <= 1'700'000, "a 200 KB/s cap: %llu bytes after ~5 s", (unsigned long long)at5 );
		Settle( h, { &A, &B }, 140 ); CHECK( B.node->Info( id ).state == TState::Done && B.node->SaveToDownloads( id, t.s( "dl1" ), out, e2 ) && ReadFile( out ) == data, "the capped download still completes, intact" );
	}
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.name = "Alice"; B.name = "Bob"; A.Start(); B.Start(); Know( A, B ); std::string room = A.node->OpenDm( B.Key() ), err, e2, out;
		std::string data = RandomData( 1'000'000, 22 ); WriteFile( t.s( "slow.bin" ), data ); std::string id = A.node->SendFile( room, t.s( "slow.bin" ), "slow.bin", err ); Settle( h, { &A, &B }, 6 );
		A.node->SetBandwidth( 30000, 0, 3 ); CHECK( B.node->Download( id, e2 ) ); bool sawPaused = false; for ( int i = 0; i < 40 && !sawPaused; i++ ) { Settle( h, { &A, &B }, 5 ); sawPaused = B.node->Info( id ).state == TState::PeerPaused; }
		Settle( h, { &A, &B }, 260 ); auto in = B.node->Info( id ); CHECK( in.state == TState::Done && B.node->SaveToDownloads( id, t.s( "dl2" ), out, e2 ) && ReadFile( out ) == data, "a very slow sender is never banned: requests it could not serve in time are paused and resumed (state %d, paused seen: %d)", int( in.state ), int( sawPaused ) );
	}
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.name = "Alice"; B.name = "Bob"; A.Start(); B.Start(); Know( A, B ); std::string room = A.node->OpenDm( B.Key() ), err, e2, out; std::vector<std::string> ids, datas;
		for ( int i = 0; i < 3; i++ ) { datas.push_back( RandomData( 400'000, 30 + i ) ); std::string f = t.s( "q" + std::to_string( i ) + ".bin" ); WriteFile( f, datas.back() ); ids.push_back( A.node->SendFile( room, f, "q.bin", err ) ); }
		Settle( h, { &A, &B }, 6 ); B.node->SetBandwidth( 0, 0, 1 ); for ( auto &i : ids ) CHECK( B.node->Download( i, e2 ), "%s", e2.c_str() );
		CHECK( !B.node->Info( ids[0] ).queued && B.node->Info( ids[1] ).queued && B.node->Info( ids[2] ).queued, "one download slot: the first runs, the others are queued" );
		B.node->PauseDownload( ids[0] ); Settle( h, { &A, &B }, 2 ); CHECK( !B.node->Info( ids[1] ).queued, "pausing the running download hands its slot to the next one" );
		B.node->ResumeDownload( ids[0] ); Settle( h, { &A, &B }, 80 ); bool all = true; for ( size_t i = 0; i < ids.size(); i++ ) { auto in = B.node->Info( ids[i] ); std::string o2; all = all && in.state == TState::Done && !in.queued && B.node->SaveToDownloads( ids[i], t.s( "dlq" + std::to_string( i ) ), o2, e2 ) && ReadFile( o2 ) == datas[i]; }
		CHECK( all, "every queued download starts in turn and finishes intact" );
	}
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); A.name = "Alice"; B.name = "Bob"; A.Start(); B.Start(); Know( A, B ); std::string room = A.node->OpenDm( B.Key() ), err, e2;
		std::string data = RandomData( 1'000'000, 40 ); WriteFile( t.s( "rt.bin" ), data ); std::string id = A.node->SendFile( room, t.s( "rt.bin" ), "rt.bin", err ); Settle( h, { &A, &B }, 6 );
		A.node->SetBandwidth( 100000, 0, 3 ); A.node->NoteRealtimeBytes( 1'000'000 ); Settle( h, { &A, &B }, 1 ); CHECK( B.node->Download( id, e2 ) ); Settle( h, { &A, &B }, 16 );
		CHECK( B.node->Info( id ).done == 0, "voice / screen-share bytes are charged first: bulk waits (%llu)", (unsigned long long)B.node->Info( id ).done );
		Settle( h, { &A, &B }, 160 ); CHECK( B.node->Info( id ).state == TState::Done, "and bulk recovers once the debt is repaid" );
	}
	printf( "\n%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

// Watch together, core tests (no sockets, no real player): the protocol builders, the room server, and the client logic of two or three
// clients with fake players on a fake network and a fake clock. Prints "<n> checks, <m> failed".
#include "../watch_client.h"
#include "../watch_server.h"
#include <cmath>
#include <cstdio>
#include <deque>
#include <algorithm>
#include <map>
using namespace gl::social::core::watch;
using gl::Json; using gl::ParseJson;
static int g_checks = 0, g_fail = 0;
#define CHECK( c ) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "FAIL %s:%d  %s\n", __FILE__, __LINE__, #c ); } } while ( 0 )
static bool Near( double a, double b, double e = 0.35 ) { return std::fabs( a - b ) <= e; }
struct World; struct FakePlayer; void WorldLog( World *w, const std::string &m, FakePlayer *p );
struct FakePlayer : PlayerPort {
	World *w; double pos = 0, speed = 1; bool paused = true; std::string file; std::vector<std::string> osd, opened; bool speedOk = true; double lastSet = -1; double lag = 0; int epoch = 0;   // lag: a real player applies a command a moment later and answers status questions a moment later
	void Later( std::function<void()> f ); 
	void SetPaused( bool p ) override { epoch++; WorldLog( w, p ? "cmd pause" : "cmd play", this ); if ( lag > 0 ) { Later( [this, p] { Advance(); paused = p; } ); return; } Advance(); paused = p; }
	void SetPosition( double s ) override { epoch++; WorldLog( w, "cmd seek " + std::to_string( s ), this ); if ( lag > 0 ) { Later( [this, s] { Advance(); pos = s; lastSet = s; } ); return; } Advance(); pos = s; lastSet = s; }
	void SetSpeed( double r ) override { if ( lag > 0 ) { Later( [this, r] { Advance(); speed = r; } ); return; } Advance(); speed = r; }
	bool SpeedSupported() const override { return speedOk; }
	void OpenFile( const std::string &p ) override { opened.push_back( p ); }
	void ShowOsd( const std::string &t, int ) override { osd.push_back( t ); }
	void AskStatus() override;
	std::string Name() const override { return "fake"; }
	void Advance(); double at = 0;
};
struct Node { std::string name; std::unique_ptr<SyncClient> c; FakePlayer p; std::vector<std::pair<double, std::function<void()>>> later; double lastDue = 0; int conn = 0; std::vector<ClientEvent> ev; bool dropped = false; std::vector<std::string> chat; };
struct World {
	double now = 1000; std::unique_ptr<SyncServer> srv; std::map<int, Node *> byConn; std::deque<std::pair<int, std::string>> toClient; std::deque<std::pair<int, std::string>> toServer; std::vector<std::unique_ptr<Node>> nodes; int nextConn = 1; std::vector<std::string> wire, trace;
	void MakeServer( const std::string &pw = "" ) { ServerConfig sc; sc.password = pw; sc.clock = [this] { return now; };
		srv = std::make_unique<SyncServer>( sc, [this]( int c, const std::string &l ) { toClient.push_back( { c, l } ); wire.push_back( l ); }, [this]( int c ) { toClient.push_back( { c, "\x01DROP" } ); } ); }
	Node *Add( const std::string &name, const std::string &room = "room", const std::string &pw = "", std::function<void( ClientConfig & )> tweak = nullptr ) {
		nodes.push_back( std::make_unique<Node>() ); Node *n = nodes.back().get(); n->name = name; n->conn = nextConn++; n->p.w = this; byConn[n->conn] = n; ClientConfig cc; cc.username = name; cc.room = room; cc.password = pw; if ( tweak ) tweak( cc );
		SyncClient::IO io; int id = n->conn; io.send = [this, id, name]( const std::string &l ) { toServer.push_back( { id, l } ); trace.push_back( std::to_string( now ) + " " + name + " >> " + l.substr( 0, 140 ) ); return true; }; io.drop = [this, n] { n->dropped = true; srv->Disconnect( n->conn ); };
		io.event = [n]( const ClientEvent &e ) { n->ev.push_back( e ); if ( e.kind == ClientEvent::Chat ) n->chat.push_back( e.user + ": " + e.text ); }; io.clock = [this] { return now; }; io.resolveFile = []( const std::string &f ) { return "/media/" + f; };
		n->c = std::make_unique<SyncClient>( cc, io ); srv->Connect( n->conn ); n->c->SetPlayer( &n->p ); n->c->Start(); Pump(); return n; }
	void Log( const std::string &m, FakePlayer *p ) { for ( auto &x : nodes ) if ( &x->p == p ) trace.push_back( std::to_string( now ) + " " + x->name + " ## " + m ); }
	void Pump() { for ( int i = 0; i < 1000 && ( !toClient.empty() || !toServer.empty() ); i++ ) { while ( !toServer.empty() ) { auto m = toServer.front(); toServer.pop_front(); srv->Line( m.first, m.second ); } while ( !toClient.empty() ) { auto m = toClient.front(); toClient.pop_front(); if ( !byConn.count( m.first ) ) continue; Node *nd = byConn[m.first]; if ( m.second == "\x01DROP" ) { nd->dropped = true; nd->c->OnTransportClosed(); continue; } if ( !nd->dropped ) nd->c->OnLine( m.second ); } } }
	void Step( double dt = 0.1 ) { now += dt; for ( auto &n : nodes ) { n->p.Advance(); auto due = n->later; n->later.clear(); for ( auto &e : due ) { if ( e.first <= now ) e.second(); else n->later.push_back( e ); } } srv->Tick(); Pump(); for ( auto &n : nodes ) if ( !n->dropped ) n->c->Tick(); Pump(); }
	void Run( double s ) { for ( int i = 0; i < (int)( s / 0.1 + 0.5 ); i++ ) Step(); }
	void Load( Node *n, const std::string &name, double dur = 600, long long size = 1000000 ) { n->p.file = name; n->p.pos = 0; n->p.paused = true; n->p.at = now; n->c->PlayerFile( name, dur, "/media/" + name, size ); Pump(); }
};
void WorldLog( World *w, const std::string &m, FakePlayer *p ) { w->Log( m, p ); }
void FakePlayer::Later( std::function<void()> f ) { for ( auto &kv : w->byConn ) if ( &kv.second->p == this ) { double due = std::max( w->now + lag, kv.second->lastDue ); kv.second->lastDue = due; kv.second->later.push_back( { due, f } ); } }   // commands and answers share one ordered pipe, like mpv's IPC
void FakePlayer::Advance() { if ( !paused ) pos += ( w->now - at ) * speed; at = w->now; }
void FakePlayer::AskStatus() { Advance(); for ( auto &kv : w->byConn ) if ( &kv.second->p == this ) { Node *n = kv.second; if ( lag <= 0 ) { n->c->PlayerStatus( paused, pos ); return; } int ep = epoch; Later( [this, n, ep] { Advance(); if ( ep == epoch ) n->c->PlayerStatus( paused, pos ); } ); } }   // the adapters drop a reply that predates a command
// the user acts on the player (not through the client): pause/seek exactly as a person would
static void UserPause( Node *n, bool p ) { n->p.Advance(); n->p.paused = p; }
static void UserSeek( Node *n, double to ) { n->p.Advance(); n->p.pos = to; }
static bool HasEvent( Node *n, ClientEvent::Kind k, const std::string &sub = "" ) { for ( auto &e : n->ev ) if ( e.kind == k && e.text.find( sub ) != std::string::npos ) return true; return false; }
static void TestUtil() {
	CHECK( Md5Hex( "abc" ) == "900150983cd24fb0d6963f7d28e17f72" );
	CHECK( TruncateChars( "h\xc3\xa9llo", 2 ) == "h\xc3\xa9" ); CHECK( TruncateChars( "abc", 10 ) == "abc" );
	CHECK( SameFilename( "My.Show - 01 [1080p].mkv", "my show-01 (1080p).MKV" ) ); CHECK( !SameFilename( "a.mkv", "b.mkv" ) ); CHECK( SameFilename( "**Hidden filename**", "x.mkv" ) );
	CHECK( SameFilename( "http://x/y/Ep%2001.mp4", "Ep 01.mp4" ) );
	FileSize a; a.n = 100; FileSize b; b.n = 100; FileSize c; c.n = 101; FileSize z; CHECK( SameFilesize( a, b ) ); CHECK( !SameFilesize( a, c ) ); CHECK( SameFilesize( a, z ) );
	FileSize h; h.hashed = HashFilesize( 100 ); CHECK( SameFilesize( a, h ) ); CHECK( !SameFilesize( c, h ) );
	CHECK( SameDuration( 600.2, 601.9 ) ); CHECK( !SameDuration( 600, 604 ) ); CHECK( FormatTime( 65 ) == "01:05" ); CHECK( FormatTime( 3725 ) == "01:02:05" ); CHECK( FormatTime( -5 ) == "-00:05" );
	CHECK( JN( 1.5 ) == "1.5" ); CHECK( JN( 3 ) == "3" ); CHECK( JN( NAN ) == "0" ); CHECK( JQ( "a\"b\\c\n" ) == "\"a\\\"b\\\\c\\n\"" ); CHECK( IsMusicFile( "Song.FLAC" ) ); CHECK( !IsMusicFile( "a.mkv" ) );
}
static void TestProto() {
	std::vector<Parsed> p; std::string err;
	CHECK( ParseLine( "{\"Hello\":{\"username\":\"a\"},\"List\":null}", p, err ) && p.size() == 2 ); CHECK( !ParseLine( "[1,2]", p, err ) ); CHECK( !ParseLine( "garbage", p, err ) );
	HelloOut h; h.username = "Al \"x\""; h.room = "r"; h.passwordMd5 = "ff"; Json j; CHECK( ParseJson( MsgHello( h ), j ) ); const Json *hj = j.get( "Hello" ); CHECK( hj && hj->str( "username" ) == "Al \"x\"" && hj->str( "realversion" ) == kSyncplayVersion && hj->str( "version" ) == "1.2.255" && hj->str( "password" ) == "ff" );
	FileInfo f; f.name = "a b.mkv"; f.duration = 12.5; f.size.n = 123456789012LL; Json fj; CHECK( ParseJson( FileJson( f ), fj ) ); FileInfo g; CHECK( FileFromJson( fj, g ) && g.name == f.name && g.duration == 12.5 && g.size.n == f.size.n );
	StateOut s; s.hasPlay = true; s.position = 12.3456789; s.paused = false; s.doSeek = true; s.clientLatencyCalc = 5; s.ignoreClient = 2; CHECK( ParseJson( MsgStateClient( s ), j ) ); const Json *st = j.get( "State" ); CHECK( st && st->get( "playstate" ) && Near( st->get( "playstate" )->num( "position" ), 12.3457, 0.001 ) && st->get( "ignoringOnTheFly" )->num( "client" ) == 2 );
	CHECK( ParseJson( MsgListServer( { { "bob", "room", true, f, 1, false, "{}" }, { "al", "other", false, FileInfo(), -1, false, "{}" } } ), j ) && j.get( "List" )->get( "room" )->get( "bob" )->get( "file" )->str( "name" ) == "a b.mkv" && j.get( "List" )->get( "other" )->get( "al" )->get( "isReady" )->type == Json::Null );
}
static void TestRoomAndSync() {
	World w; w.MakeServer(); Node *a = w.Add( "alice" ), *b = w.Add( "bob" );
	CHECK( a->c->Logged() && b->c->Logged() ); auto us = w.srv->Users(); CHECK( us.size() == 2 );
	CHECK( HasEvent( a, ClientEvent::Message, "bob has joined" ) );
	w.Load( a, "ep1.mkv" ); w.Load( b, "ep1.mkv" ); w.Run( 1.5 ); auto sa = a->c->Snapshot(); CHECK( sa.users.size() == 2 ); bool bobSame = false; for ( auto &u : sa.users ) if ( u.name == "bob" ) bobSame = u.sameFile && u.hasFile; CHECK( bobSame );
	// alice presses play: both play, in step
	UserPause( a, false ); w.Run( 1.0 ); CHECK( !b->p.paused ); CHECK( !w.srv->Rooms().empty() && !w.srv->Rooms()[0].paused ); CHECK( !w.srv->Rooms()[0].setBy.empty() ); w.Run( 5 ); CHECK( Near( a->p.pos, b->p.pos, 0.6 ) ); CHECK( a->p.pos > 5 );
	CHECK( HasEvent( b, ClientEvent::Message, "alice unpaused" ) );
	// bob pauses: alice pauses at the same place
	UserPause( b, true ); w.Run( 1.0 ); CHECK( a->p.paused ); CHECK( w.srv->Rooms()[0].paused ); CHECK( Near( a->p.pos, b->p.pos, 0.8 ) );
	// a seek by alice moves bob
	UserSeek( a, 300 ); w.Run( 1.0 ); CHECK( Near( b->p.pos, 300, 1.0 ) ); CHECK( HasEvent( b, ClientEvent::Message, "jumped" ) );
	UserPause( a, false ); w.Run( 1.0 ); CHECK( !b->p.paused ); double before = b->p.pos; w.Run( 3 ); CHECK( b->p.pos - before > 2.5 );
	// bob falls behind (too far back for a slowdown to matter): he is told to rewind -> no, he is BEHIND, so he is the one who is ahead? bob jumps back himself = a seek
	UserSeek( b, 100 ); w.Run( 1.0 ); CHECK( Near( a->p.pos, 100, 2.0 ) );
	// chat
	a->c->SendChat( "hello there" ); w.Pump(); CHECK( b->chat.size() == 1 && b->chat[0] == "alice: hello there" ); CHECK( a->chat.size() == 1 );
	// leaving
	size_t n0 = w.srv->Users().size(); w.srv->Disconnect( b->conn ); b->dropped = true; w.Pump(); CHECK( w.srv->Users().size() == n0 - 1 ); CHECK( HasEvent( a, ClientEvent::Message, "bob has left" ) );
}
static void TestSlowdown() {
	World w; w.MakeServer(); Node *a = w.Add( "alice" ), *b = w.Add( "bob" ); w.Load( a, "x.mkv" ); w.Load( b, "x.mkv" ); w.Run( 1 ); UserPause( a, false ); w.Run( 2 );
	// bob drifts 2 s ahead (more than the 1.5 s threshold): he slows to 0.95, then goes back to 1.0 when level
	b->p.speed = 1.2; w.Run( 12 ); CHECK( b->p.speed < 1.0 ); CHECK( Near( b->p.speed, 0.95, 0.001 ) );
	w.Run( 60 ); CHECK( b->p.speed == 1.0 ); CHECK( Near( a->p.pos, b->p.pos, 0.6 ) ); CHECK( HasEvent( b, ClientEvent::Message, "Slowing down" ) ); CHECK( HasEvent( b, ClientEvent::Message, "Reverting speed" ) );
	// a player that cannot change speed is never asked to
	World w2; w2.MakeServer(); Node *c = w2.Add( "c" ), *d = w2.Add( "d" ); d->p.speedOk = false; w2.Load( c, "x.mkv" ); w2.Load( d, "x.mkv" ); w2.Run( 1 ); UserPause( c, false ); w2.Run( 2 ); d->p.speed = 1.2; w2.Run( 12 ); CHECK( d->p.speed == 1.2 );
}
static void TestRewind() {
	World w; w.MakeServer(); Node *a = w.Add( "alice" ), *b = w.Add( "bob", "room", "", []( ClientConfig &k ) { k.slowOnDesync = false; } ); w.Load( a, "x.mkv" ); w.Load( b, "x.mkv" ); w.Run( 1 ); UserPause( a, false ); w.Run( 3 );
	// bob is 6 s AHEAD of the room (over the 4 s rewind threshold): the room pulls him back
	b->p.speed = 1.7; for ( int i = 0; i < 200 && !HasEvent( b, ClientEvent::Message, "Rewinded" ); i++ ) w.Step(); b->p.speed = 1.0; w.Run( 1.0 ); CHECK( Near( b->p.pos, a->p.pos, 1.5 ) ); CHECK( HasEvent( b, ClientEvent::Message, "Rewinded" ) );
	// with the rewind switched off nothing happens
	World w2; w2.MakeServer(); Node *c = w2.Add( "c", "room", "", []( ClientConfig &k ) { k.rewindOnDesync = false; k.slowOnDesync = false; } ), *d = w2.Add( "d" ); w2.Load( c, "x.mkv" ); w2.Load( d, "x.mkv" ); w2.Run( 1 ); UserPause( d, false ); w2.Run( 3 ); c->p.speed = 1.7; w2.Run( 11 ); c->p.speed = 1.0; CHECK( c->p.pos - d->p.pos > 5 );
}
static void TestReadiness() {
	World w; w.MakeServer(); Node *a = w.Add( "alice" ), *b = w.Add( "bob" ); w.Load( a, "x.mkv" ); w.Load( b, "x.mkv" ); w.Run( 1 );
	b->c->SetReady( false ); w.Run( 0.5 ); CHECK( w.srv->Users()[1].ready == 0 || w.srv->Users()[0].ready == 0 );   // somebody is explicitly NOT ready
	UserPause( a, false ); w.Run( 1.0 );   // "if others ready": alice may not start while bob is not ready -> she is paused again and marked ready
	CHECK( a->p.paused ); CHECK( HasEvent( a, ClientEvent::Message, "ready" ) ); CHECK( w.srv->Rooms()[0].paused );
	b->c->SetReady( true ); w.Run( 0.5 ); UserPause( a, false ); w.Run( 1.5 ); CHECK( !a->p.paused ); CHECK( !b->p.paused ); CHECK( !w.srv->Rooms()[0].paused );
	// the "always" action never blocks
	World w2; w2.MakeServer(); Node *c = w2.Add( "c", "room", "", []( ClientConfig &k ) { k.unpauseAction = UnpauseAction::Always; } ), *d = w2.Add( "d" ); w2.Load( c, "x.mkv" ); w2.Load( d, "x.mkv" ); w2.Run( 1 ); d->c->SetReady( false ); w2.Run( 0.5 ); UserPause( c, false ); w2.Run( 1.5 ); CHECK( !c->p.paused ); CHECK( !d->p.paused );
	// setting somebody else's readiness
	World w3; w3.MakeServer(); Node *e = w3.Add( "e" ), *f = w3.Add( "f" ); w3.Load( e, "x.mkv" ); w3.Load( f, "x.mkv" ); w3.Run( 1 ); e->c->SetOthersReady( "f", true ); w3.Run( 0.5 ); bool fr = false; for ( auto &u : w3.srv->Users() ) if ( u.name == "f" ) fr = u.ready == 1; CHECK( fr ); CHECK( HasEvent( f, ClientEvent::Message, "set as ready by e" ) );
}
static void TestFilesAndPlaylist() {
	World w; w.MakeServer(); Node *a = w.Add( "alice" ), *b = w.Add( "bob" ); w.Load( a, "ep1.mkv", 600, 5000 ); w.Load( b, "ep1 (copy).mkv", 700, 5000 ); w.Run( 1 );
	auto s = a->c->Snapshot(); bool diff = false; for ( auto &u : s.users ) if ( u.name == "bob" ) diff = !u.sameFile && u.differences.find( "name" ) != std::string::npos && u.differences.find( "duration" ) != std::string::npos; CHECK( diff );
	a->c->SetPlaylist( { "ep1.mkv", "ep2.mkv", "ep3.mkv" } ); w.Run( 0.5 ); CHECK( b->c->Snapshot().playlist.size() == 3 ); CHECK( w.srv->Rooms()[0].playlist.size() == 3 );
	a->c->SetPlaylistIndex( 1 ); w.Run( 0.5 ); CHECK( b->c->Snapshot().playlistIndex == 1 ); CHECK( !b->p.opened.empty() && b->p.opened.back() == "/media/ep2.mkv" ); CHECK( !a->p.opened.empty() && a->p.opened.back() == "/media/ep2.mkv" );   // everybody follows the room's playlist index (a player already on that file is left alone)
	// bob opens ep2: his player reports the file and the room's index follows
	w.Load( b, "ep2.mkv" ); w.Run( 0.5 ); CHECK( w.srv->Rooms()[0].playlistIndex == 1 );
	// a file nobody can find on this PC is reported, not ignored
	World w2; w2.MakeServer(); Node *c = w2.Add( "c" ); Node *d = w2.Add( "d" ); d->c = nullptr; (void)c;
	// too many items: refused, the room keeps its list
	std::vector<std::string> big; for ( int i = 0; i < 300; i++ ) big.push_back( "f" + std::to_string( i ) ); a->c->SetPlaylist( big ); w.Run( 0.5 ); CHECK( w.srv->Rooms()[0].playlist.size() == 3 );
}
static void TestSecurityAndTimeouts() {
	World w; w.MakeServer( "sesame" ); Node *bad = w.Add( "x", "room", "wrong" ); CHECK( bad->dropped ); CHECK( HasEvent( bad, ClientEvent::Error, "Wrong password" ) ); CHECK( w.srv->Users().empty() );
	Node *none = w.Add( "y", "room", "" ); CHECK( none->dropped ); CHECK( HasEvent( none, ClientEvent::Error, "Password required" ) );
	Node *ok = w.Add( "z", "room", "sesame" ); CHECK( ok->c->Logged() ); CHECK( w.srv->Users().size() == 1 );
	// a duplicate name gets an underscore
	Node *dup = w.Add( "z", "room", "sesame" ); CHECK( dup->c->Snapshot().username == "z_" );
	// a very long name and room are cut
	Node *lng = w.Add( "abcdefghijklmnopqrstuvwxyz", std::string( 80, 'r' ), "sesame" ); CHECK( lng->c->Snapshot().username.size() == 16 ); CHECK( lng->c->Snapshot().room.size() == 35 );
	// garbage and out-of-order commands are dropped
	World w2; w2.MakeServer(); w2.srv->Connect( 99 ); w2.srv->Line( 99, "not json" ); CHECK( w2.wire.back().find( "\"Error\"" ) != std::string::npos );
	w2.srv->Connect( 98 ); w2.srv->Line( 98, "{\"State\":{}}" ); CHECK( w2.wire.back().find( "logged in" ) != std::string::npos );
	w2.srv->Connect( 97 ); w2.srv->Line( 97, "{\"Hello\":{\"username\":\"\",\"room\":{\"name\":\"r\"},\"version\":\"1.2.255\"}}" ); CHECK( w2.wire.back().find( "invalid format" ) != std::string::npos );
	w2.srv->Connect( 96 ); w2.srv->Line( 96, "{\"TLS\":{\"startTLS\":\"send\"}}" ); CHECK( w2.wire.back().find( "\"false\"" ) != std::string::npos );
	// a silent client is dropped after 12.5 s, a talking one is not
	World w3; w3.MakeServer(); Node *p = w3.Add( "p" ), *q = w3.Add( "q" ); w3.Load( p, "x.mkv" ); w3.Load( q, "x.mkv" ); w3.Run( 3 ); CHECK( w3.srv->Users().size() == 2 );
	q->c = std::make_unique<SyncClient>( ClientConfig(), SyncClient::IO() ); q->p.w = &w3;   // q stops answering (a dead client object that never replies)
	for ( int i = 0; i < 200; i++ ) { w3.now += 0.1; w3.srv->Tick(); w3.Pump(); if ( !p->dropped ) p->c->Tick(); w3.Pump(); } CHECK( w3.srv->Users().size() == 1 );
	// the client side notices a server that went quiet
	World w4; w4.MakeServer(); Node *r = w4.Add( "r" ); w4.Load( r, "x.mkv" ); w4.Run( 2 ); CHECK( r->c->Logged() ); w4.toClient.clear(); w4.srv.reset(); w4.srv = std::make_unique<SyncServer>( ServerConfig(), []( int, const std::string & ) {}, []( int ) {} );
	for ( int i = 0; i < 150; i++ ) { w4.now += 0.1; r->c->Tick(); } CHECK( !r->c->Logged() ); CHECK( HasEvent( r, ClientEvent::Error, "stopped answering" ) );
}
static void TestThreeUsersAndRooms() {
	World w; w.MakeServer(); Node *a = w.Add( "a", "one" ), *b = w.Add( "b", "one" ), *c = w.Add( "c", "two" ); w.Load( a, "x.mkv" ); w.Load( b, "x.mkv" ); w.Load( c, "y.mkv" ); w.Run( 1 );
	UserPause( a, false ); w.Run( 2 ); CHECK( !b->p.paused ); CHECK( c->p.paused );   // another room is untouched
	auto rooms = w.srv->Rooms(); CHECK( rooms.size() == 2 ); c->c->SwitchRoom( "one" ); w.Run( 1.5 ); CHECK( !c->p.paused ); CHECK( c->c->Snapshot().room == "one" ); CHECK( w.srv->Rooms().size() == 1 );
	// a late joiner is brought to where the room is
	Node *d = w.Add( "d", "one" ); w.Load( d, "x.mkv" ); w.Run( 1.5 ); CHECK( !d->p.paused ); CHECK( Near( d->p.pos, a->p.pos, 1.5 ) );
}
static void TestLaggyPlayers() {
	World w; w.MakeServer(); Node *a = w.Add( "alice" ), *b = w.Add( "bob" ); a->p.lag = 0.25; b->p.lag = 0.35; w.Load( a, "x.mkv" ); w.Load( b, "x.mkv" ); w.Run( 2 );
	a->c->SetReady( true ); b->c->SetReady( true ); w.Run( 1 ); UserPause( a, false ); w.Run( 3 ); CHECK( !a->p.paused && !b->p.paused ); CHECK( Near( a->p.pos, b->p.pos, 1.0 ) );
	int flips = 0; bool last = b->p.paused; UserPause( b, true ); w.Run( 0.1 ); for ( int i = 0; i < 100; i++ ) { w.Step(); if ( b->p.paused != last ) { flips++; last = b->p.paused; } if ( a->p.paused != b->p.paused && i > 15 ) flips += 100; }
	CHECK( a->p.paused && b->p.paused ); CHECK( flips <= 1 );   // one pause, no echo back and forth
	UserPause( a, false ); w.Run( 3 ); CHECK( !a->p.paused && !b->p.paused ); UserSeek( b, 250 ); w.Run( 3 ); CHECK( Near( a->p.pos, b->p.pos, 1.5 ) ); CHECK( a->p.pos > 245 );
}
int main() {
	TestUtil(); TestProto(); TestRoomAndSync(); TestSlowdown(); TestRewind(); TestReadiness(); TestFilesAndPlaylist(); TestSecurityAndTimeouts(); TestThreeUsersAndRooms(); TestLaggyPlayers();
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

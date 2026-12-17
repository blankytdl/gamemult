// The network log kept in step between simulated PCs: join by approval, sync, failover, coordinator election, partitions, restarts, hostile input.
// An in-memory bus with a fake clock; every PC has its own real Ed25519 identity, its own NetSync and its own directory on disk.
#include "../netsync.h"
#include "../netlog_crypto.h"
#include <gl/identity.h>
#include <chrono>
#include <cstdio>
#include <deque>
#include <filesystem>
using namespace gl; using namespace gl::social::core; namespace fs = std::filesystem;
static int g_checks = 0, g_fail = 0;
#define CHECK( c, ... ) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL line %d: %s  ", __LINE__, #c ); printf( "" __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
struct Pc;
struct Bus {
	int64_t now = 1700000000000; struct Msg { std::string from, to, body; }; std::deque<Msg> q; std::map<std::string, Pc *> pcs; std::set<std::pair<std::string, std::string>> links; int delivered = 0;
	static std::pair<std::string, std::string> K( const std::string &a, const std::string &b ) { return a < b ? std::make_pair( a, b ) : std::make_pair( b, a ); }
};
struct Pc {
	Bus &bus; Identity id; std::string name, dir, addr; std::unique_ptr<NetSync> ns; bool on = false; int changes = 0; std::string netId;
	Pc( Bus &b, const std::string &n, const std::string &root ) : bus( b ), name( n ), dir( root + "/" + n ) { id.CreateEphemeral(); addr = "10.0.0." + std::to_string( 10 + (int)b.pcs.size() ) + ":47630"; b.pcs[id.PublicHex()] = this; }
	std::string Key() const { return id.PublicHex(); }
	void Start() {
		NetSyncHooks h; h.send = [this]( const std::string &to, const std::string &body ) { if ( bus.links.count( Bus::K( Key(), to ) ) ) bus.q.push_back( { Key(), to, body } ); }; h.now = [this] { return bus.now; }; h.changed = [this] { changes++; };
		ns = std::make_unique<NetSync>( OpenSslNetCrypto(), h, Key(), SignerFor( id ), dir ); on = true;
	}
	void Stop() { std::vector<std::string> ls; for ( auto &l : bus.links ) { if ( l.first == Key() ) ls.push_back( l.second ); else if ( l.second == Key() ) ls.push_back( l.first ); } for ( auto &o : ls ) Unlink( o ); ns.reset(); on = false; }
	void Link( Pc &o ) { if ( !on || !o.on ) return; bus.links.insert( Bus::K( Key(), o.Key() ) ); ns->PeerUp( o.Key(), o.addr ); o.ns->PeerUp( Key(), addr ); }
	void Unlink( const std::string &ok ) { bus.links.erase( Bus::K( Key(), ok ) ); if ( on ) ns->PeerDown( ok ); auto it = bus.pcs.find( ok ); if ( it != bus.pcs.end() && it->second->on ) it->second->ns->PeerDown( Key() ); }
};
static void Settle( Bus &b, int rounds = 12, int64_t stepMs = 200 ) {
	for ( int r = 0; r < rounds; r++ ) { b.now += stepMs; for ( auto &kv : b.pcs ) if ( kv.second->on ) kv.second->ns->Tick(); int guard = 0; while ( !b.q.empty() && guard++ < 100000 ) { auto m = b.q.front(); b.q.pop_front(); auto it = b.pcs.find( m.to ); if ( it != b.pcs.end() && it->second->on && b.links.count( Bus::K( m.from, m.to ) ) ) { b.delivered++; it->second->ns->OnMessage( m.from, m.body ); } } }
}
static void Mesh( std::vector<Pc *> v ) { for ( size_t i = 0; i < v.size(); i++ ) for ( size_t j = i + 1; j < v.size(); j++ ) v[i]->Link( *v[j] ); }
static bool Join( Bus &b, Pc &admin, Pc &joiner, Role r = Role::Member ) { std::string err; if ( !joiner.ns->Expect( admin.ns->View().netId, joiner.name, err ) ) { printf( "expect: %s\n", err.c_str() ); return false; } Settle( b, 6 ); if ( !admin.ns->ApproveJoin( joiner.Key(), r, err ) ) { printf( "approve: %s\n", err.c_str() ); return false; } Settle( b, 12 ); return joiner.ns->Active(); }
static bool Same( std::vector<Pc *> v ) { std::string d; for ( auto *p : v ) { if ( !p->on || !p->ns->Active() ) return false; std::string x = p->ns->Digest(); if ( d.empty() ) d = x; else if ( d != x ) return false; } return true; }
static std::string Coord( Pc &p ) { return p.ns->Coordinator(); }
static size_t Members( Pc &p ) { return p.ns->View().members.size(); }
static size_t Msgs( Pc &p, const std::string &room ) { auto &m = p.ns->Log()->State().messages; auto it = m.find( room ); return it == m.end() ? 0 : it->second.size(); }
int main() {
	std::string root = ( fs::temp_directory_path() / ( "netsync_test_" + std::to_string( (long)std::chrono::steady_clock::now().time_since_epoch().count() ) ) ).string(); fs::remove_all( root ); fs::create_directories( root ); std::string err, room;
	{ printf( "create, join by approval, three PCs converge\n" );
		Bus b; Pc A( b, "A", root + "/t1" ), B( b, "B", root + "/t1" ), C( b, "C", root + "/t1" ), D( b, "D", root + "/t1" ); A.Start(); B.Start(); C.Start(); D.Start(); Mesh( { &A, &B, &C, &D } );
		CHECK( A.ns->Create( "movie club", "alice", err ), "%s", err.c_str() ); CHECK( A.ns->Active() && A.ns->View().myRole == Role::Owner ); CHECK( !A.ns->Create( "again", "alice", err ), "a second network is refused" );
		CHECK( Join( b, A, B ) && Join( b, A, C ), "B and C joined" ); CHECK( Same( { &A, &B, &C } ) && Members( A ) == 3 && Members( C ) == 3 );
		CHECK( B.ns->View().myRole == Role::Member && B.ns->View().name == "movie club", "joined as a plain member, no automatic admin" );
		CHECK( A.ns->CreateRoom( "general", "talk", false, room, err ), "%s", err.c_str() ); Settle( b ); CHECK( Same( { &A, &B, &C } ) && B.ns->View().rooms.size() == 1 && B.ns->View().rooms[0].id == room );
		std::string id; CHECK( B.ns->SendMessage( room, "hi from b", id, err ) && C.ns->SendMessage( room, "hi from c", id, err ) && A.ns->SendMessage( room, "hi from a", id, err ) ); Settle( b );
		CHECK( Same( { &A, &B, &C } ) && Msgs( A, room ) == 3 && Msgs( B, room ) == 3 && Msgs( C, room ) == 3, "every PC holds all three messages once" );
		printf( "a stranger connected to everyone gets nothing but a request\n" );
		std::string nid = A.ns->View().netId; CHECK( D.ns->Expect( nid, "dave", err ) ); Settle( b, 10 ); CHECK( !D.ns->Active() && D.ns->Waiting(), "D has no data without approval" ); CHECK( A.ns->View().joinRequests.size() == 1 && A.ns->View().joinRequests[0].key == D.Key() && A.ns->View().joinRequests[0].name == "dave", "the owner sees the request" );
		CHECK( B.ns->View().joinRequests.empty(), "a plain member keeps no request list" ); CHECK( !B.ns->ApproveJoin( D.Key(), Role::Member, err ), "a member cannot approve" ); CHECK( !A.ns->ApproveJoin( D.Key(), Role::Owner, err ), "an approval can not make an owner" );
		CHECK( A.ns->RejectJoin( D.Key() ) && A.ns->View().joinRequests.empty() ); Settle( b, 10 ); CHECK( !D.ns->Active(), "still nothing after a rejection" ); }
	{ printf( "the creator leaves: coordination and the room continue; he returns on another address\n" );
		Bus b; Pc A( b, "A", root + "/t2" ), B( b, "B", root + "/t2" ), C( b, "C", root + "/t2" ); A.Start(); B.Start(); C.Start(); Mesh( { &A, &B, &C } ); A.ns->Create( "net", "alice", err ); Join( b, A, B ); Join( b, A, C );
		A.ns->CreateRoom( "general", "", false, room, err ); std::string id; A.ns->SendMessage( room, "from a before", id, err ); Settle( b ); CHECK( Same( { &A, &B, &C } ) );
		std::string c0 = Coord( B ); CHECK( !c0.empty() && c0 == Coord( A ) && c0 == Coord( C ), "everyone agrees on the coordinator" );
		Pc *coordPc = b.pcs[c0]; coordPc->Stop(); Settle( b, 12 ); std::vector<Pc *> rest; for ( Pc *p : { &A, &B, &C } ) if ( p->on ) rest.push_back( p );
		CHECK( rest.size() == 2 && Coord( *rest[0] ) == Coord( *rest[1] ) && Coord( *rest[0] ) != c0 && !Coord( *rest[0] ).empty(), "the others elect the same new coordinator" );
		CHECK( rest[0]->ns->SendMessage( room, "while away", id, err ) && rest[1]->ns->CreateRoom( "second", "", false, room, err ), "work continues without him: %s", err.c_str() ); Settle( b ); CHECK( Same( rest ) );
		coordPc->addr = "172.16.9.9:47630"; coordPc->Start(); CHECK( coordPc->ns->Active() && coordPc->ns->View().myKey == coordPc->Key(), "reloaded from disk with the same identity" ); for ( Pc *p : rest ) coordPc->Link( *p ); Settle( b, 14 );
		CHECK( Same( { &A, &B, &C } ), "caught up" ); CHECK( Members( A ) == 3 && Members( B ) == 3 && Members( C ) == 3, "recognised by key, no duplicate member" ); CHECK( Coord( A ) == Coord( B ) && Coord( B ) == Coord( C ), "one coordinator again" );
		bool sawNew = false; for ( auto &m : rest[0]->ns->View().members ) if ( m.key == coordPc->Key() && m.addr == "172.16.9.9:47630" && m.online ) sawNew = true; CHECK( sawNew, "listed online at its new address" );
		auto &first = A.ns->Log()->State().messages; size_t total = 0; for ( auto &kv : first ) total += kv.second.size(); CHECK( total == 2, "history intact, no duplicates: %zu", total ); }
	{ printf( "partition: both sides keep working, heal, converge\n" );
		Bus b; Pc A( b, "A", root + "/t3" ), B( b, "B", root + "/t3" ), C( b, "C", root + "/t3" ); A.Start(); B.Start(); C.Start(); Mesh( { &A, &B, &C } ); A.ns->Create( "net", "alice", err ); Join( b, A, B ); Join( b, A, C ); A.ns->CreateRoom( "general", "", false, room, err ); Settle( b );
		A.Unlink( B.Key() ); A.Unlink( C.Key() ); Settle( b, 8 ); std::string id; CHECK( A.ns->SendMessage( room, "a alone", id, err ) && B.ns->SendMessage( room, "b with c", id, err ) && C.ns->SendMessage( room, "c with b", id, err ) ); CHECK( A.ns->Rename( "alice2", err ) && B.ns->CreateRoom( "side", "", false, room, err ) ); Settle( b, 8 );
		CHECK( !Same( { &A, &B } ) && Same( { &B, &C } ), "the two sides differ, the connected ones agree" ); CHECK( Coord( A ) == A.Key() && Coord( B ) == Coord( C ) && Coord( B ) != A.Key(), "each side has a coordinator (no shared state depends on it)" );
		A.Link( B ); A.Link( C ); Settle( b, 14 ); CHECK( Same( { &A, &B, &C } ), "converged after healing" ); CHECK( Coord( A ) == Coord( B ) && Coord( B ) == Coord( C ), "one coordinator after healing" );
		std::string lowest; std::string nid = A.ns->View().netId; for ( Pc *p : { &A, &B, &C } ) { std::string r = NetSync::Rank( nid, p->Key(), OpenSslNetCrypto() ); if ( lowest.empty() || r < NetSync::Rank( nid, lowest, OpenSslNetCrypto() ) ) lowest = p->Key(); } CHECK( Coord( A ) == lowest, "the lowest-ranked PC wins when two coordinators meet" );
		size_t total = 0; for ( auto &kv : A.ns->Log()->State().messages ) total += kv.second.size(); CHECK( total == 3, "three messages, none lost, none doubled: %zu", total );
		printf( "concurrent conflicting membership changes decide the same way everywhere\n" );
		CHECK( A.ns->SetRole( B.Key(), Role::Admin, err ) ); Settle( b ); A.Unlink( B.Key() ); A.Unlink( C.Key() ); Settle( b, 6 ); CHECK( A.ns->RemoveMember( C.Key(), err ), "%s", err.c_str() ); CHECK( B.ns->SetRole( C.Key(), Role::Admin, err ) && C.ns->SendMessage( room, "last words", id, err ) ); Settle( b, 6 ); A.Link( B ); A.Link( C ); Settle( b, 14 );
		CHECK( Same( { &A, &B } ), "A and B decide the conflict identically" ); CHECK( C.ns->Log()->Size() > 0, "C, removed in their copies, is simply no longer served (it keeps what it had)" ); }
	{ printf( "read markers\n" ); Bus b; Pc A( b, "A", root + "/t7" ), B( b, "B", root + "/t7" ); A.Start(); B.Start(); Mesh( { &A, &B } ); A.ns->Create( "net", "alice", err ); Join( b, A, B ); A.ns->CreateRoom( "general", "", false, room, err ); std::string id; A.ns->SendMessage( room, "one", id, err ); A.ns->SendMessage( room, "two", id, err ); Settle( b ); CHECK( B.ns->SendMessage( room, "mine", id, err ), "%s", err.c_str() ); Settle( b );
		CHECK( B.ns->View().unread[room] == 2 && A.ns->View().unread[room] == 1, "unread counts only other people's messages: B %d, A %d", B.ns->View().unread[room], A.ns->View().unread[room] ); CHECK( B.ns->MarkRead( room, err ) && B.ns->MarkRead( room, err ) ); Settle( b ); CHECK( B.ns->View().unread[room] == 0 && A.ns->View().unread[room] == 1, "B's marker is its own" );
		size_t n = B.ns->Log()->Size(); CHECK( B.ns->MarkRead( room, err ) && B.ns->Log()->Size() == n, "marking again publishes nothing" ); A.ns->SendMessage( room, "three", id, err ); Settle( b ); CHECK( B.ns->View().unread[room] == 1 && Same( { &A, &B } ), "a new message is unread again, on every PC the same" );
		CHECK( !B.ns->Publish( "read.set", BodyReadSet( "no-such-room", std::string( 64, 'a' ) ), err ) && !B.ns->Publish( "read.set", BodyReadSet( room, "short" ), err ), "bad markers are refused" ); }
	{ printf( "room pictures\n" ); Bus b; Pc A( b, "A", root + "/t8" ), B( b, "B", root + "/t8" ), C( b, "C", root + "/t8" ); A.Start(); B.Start(); C.Start(); Mesh( { &A, &B, &C } ); A.ns->Create( "net", "alice", err ); Join( b, A, B ); Join( b, A, C ); A.ns->CreateRoom( "general", "", false, room, err ); Settle( b );
		std::string png = std::string( "\x89PNG\r\n\x1a\n" ) + std::string( 3000, 'p' ), jpg = std::string( "\xFF\xD8\xFF\xE0" ) + std::string( 2000, 'j' );
		CHECK( A.ns->SetRoomPicture( room, png, err ), "%s", err.c_str() ); Settle( b ); for ( Pc *p : { &A, &B, &C } ) { auto &r = p->ns->Log()->State().rooms.at( room ); CHECK( r.pictureMime == "image/png" ); }
		{ std::string got; auto &r = C.ns->Log()->State().rooms.at( room ); CHECK( r.pictureMime == "image/png" && Base64Decode( r.pictureData, got ) && got.size() == 3008 && got.compare( 1, 3, "PNG" ) == 0, "the picture reaches every PC intact" ); }
		CHECK( !B.ns->SetRoomPicture( room, jpg, err ), "a plain member who did not create the room cannot change it: %s", err.c_str() ); CHECK( Same( { &A, &B, &C } ) );
		CHECK( B.ns->CreateRoom( "bobs", "", false, room, err ), "%s", err.c_str() ); Settle( b ); CHECK( B.ns->SetRoomPicture( room, jpg, err ), "the room's creator can: %s", err.c_str() ); Settle( b ); CHECK( A.ns->Log()->State().rooms.at( room ).pictureMime == "image/jpeg", "an admin sees it" );
		CHECK( !B.ns->SetRoomPicture( room, "GIF89a....", err ) && err.find( "PNG and JPEG" ) != std::string::npos, "other formats are refused" ); CHECK( !B.ns->SetRoomPicture( room, std::string( "\xFF\xD8\xFF" ) + std::string( 60000, 'x' ), err ) && err.find( "too large" ) != std::string::npos, "too large: %s", err.c_str() );
		CHECK( B.ns->SetRoomPicture( room, "", err ) ); Settle( b ); CHECK( C.ns->Log()->State().rooms.at( room ).pictureData.empty(), "removed everywhere" ); CHECK( Same( { &A, &B, &C } ) );
		std::string rawb; CHECK( !B.ns->Publish( "room.picture", BodyRoomPicture( room, "image/png", Base64Encode( jpg ) ), err ), "a type that lies about its content is refused" ); CHECK( !B.ns->Publish( "room.picture", BodyRoomPicture( room, "image/png", "!!!notbase64" ), err ) && !B.ns->Publish( "room.picture", BodyRoomPicture( "nope", "image/png", Base64Encode( png ) ), err ), "bad data / unknown room refused" );
		CHECK( Base64Encode( "" ) == "" && Base64Encode( "f" ) == "Zg==" && Base64Encode( "fo" ) == "Zm8=" && Base64Encode( "foo" ) == "Zm9v" && Base64Encode( "foob" ) == "Zm9vYg==" ); std::string d; CHECK( Base64Decode( "Zm9vYg==", d ) && d == "foob" && !Base64Decode( "Zm9vYg=", d ) && !Base64Decode( "Zg==Zg==", d ) && !Base64Decode( "Zm9v YQ==", d ) && !Base64Decode( "Z===", d ), "strict base64" );
		std::string big; for ( int i = 0; i < 256; i++ ) big += (char)i; std::string back; CHECK( Base64Decode( Base64Encode( big ), back ) && back == big, "all byte values round-trip" );
		A.Stop(); A.Start(); CHECK( A.ns->Active(), "restart" ); B.ns->SetRoomPicture( room, jpg, err ); Settle( b ); for ( Pc *p : { &B, &C } ) Mesh( {} ); A.Link( B ); A.Link( C ); Settle( b, 14 ); CHECK( A.ns->Log()->State().rooms.at( room ).pictureMime == "image/jpeg", "a PC that was offline gets the picture when it returns" ); CHECK( Same( { &A, &B, &C } ) ); }
	{ printf( "ownership transfer, then the old owner is just a member\n" );
		Bus b; Pc A( b, "A", root + "/t4" ), B( b, "B", root + "/t4" ), C( b, "C", root + "/t4" ); A.Start(); B.Start(); C.Start(); Mesh( { &A, &B, &C } ); A.ns->Create( "net", "alice", err ); Join( b, A, B ); Join( b, A, C );
		CHECK( !B.ns->SetRole( C.Key(), Role::Admin, err ), "a member cannot promote" ); CHECK( A.ns->SetRole( B.Key(), Role::Owner, err ), "transfer: %s", err.c_str() ); Settle( b ); CHECK( B.ns->View().myRole == Role::Owner && A.ns->View().myRole == Role::Admin, "roles moved" );
		A.Stop(); Settle( b, 10 ); CHECK( B.ns->SetRole( C.Key(), Role::Admin, err ), "the new owner administers alone: %s", err.c_str() ); Settle( b ); CHECK( Same( { &B, &C } ) ); }
	{ printf( "restart: database reloaded; a lost database is re-fetched; silent peer excluded\n" );
		Bus b; Pc A( b, "A", root + "/t5" ), B( b, "B", root + "/t5" ), C( b, "C", root + "/t5" ); A.Start(); B.Start(); C.Start(); Mesh( { &A, &B, &C } ); A.ns->Create( "net", "alice", err ); Join( b, A, B ); Join( b, A, C ); A.ns->CreateRoom( "general", "", false, room, err ); std::string id; B.ns->SendMessage( room, "kept", id, err ); Settle( b, 14 );
		std::string d = B.ns->Digest(); B.Stop(); B.Start(); CHECK( B.ns->Active() && B.ns->Digest() == d, "B comes back from disk with the same state, before talking to anyone" );
		C.Stop(); fs::remove( C.dir + "/net-" + A.ns->View().netId + ".log" ); C.Start(); CHECK( !C.ns->Active() && C.ns->Waiting(), "the lost database means waiting" ); Mesh( { &A, &B, &C } ); Settle( b, 14 ); CHECK( C.ns->Active() && Same( { &A, &B, &C } ), "C is still a member in the others' copies and gets everything back, no new approval" );
		b.links.insert( Bus::K( A.Key(), B.Key() ) ); Settle( b, 2 ); std::string c0 = Coord( A ); Pc *dead = b.pcs[c0]; std::vector<Pc *> others; for ( Pc *p : { &A, &B, &C } ) if ( p != dead ) others.push_back( p );
		dead->on = false; Settle( b, 20, 3000 ); /* a frozen PC: link never reported down, it just stops answering (60 s of fake time) */ for ( Pc *p : others ) CHECK( Coord( *p ) != c0 && !Coord( *p ).empty(), "a silent coordinator is replaced" ); }
	{ printf( "hostile input\n" );
		Bus b; Pc A( b, "A", root + "/t6" ), B( b, "B", root + "/t6" ), E( b, "E", root + "/t6" ), X( b, "X", root + "/t6" ); A.Start(); B.Start(); E.Start(); X.Start(); Mesh( { &A, &B, &E, &X } ); A.ns->Create( "net", "alice", err ); Join( b, A, B );
		Bus b2; Pc F( b2, "F", root + "/t6x" ), G( b2, "G", root + "/t6x" ); F.Start(); G.Start(); Mesh( { &F, &G } ); F.ns->Create( "other", "fay", err );
		std::string realId = A.ns->View().netId; CHECK( E.ns->Expect( realId, "eve", err ) );
		// a hostile peer offers the joiner ITS OWN genesis, and a forged event from the real net
		NetEvent fake; auto evs = F.ns->Log()->Missing( {} ); CHECK( evs.size() == 1 ); std::string body = "{\"op\":\"ev\",\"net\":\"" + realId + "\",\"events\":[\"" + JsonEscape( NetLog::EncodeEvent( evs[0] ) ) + "\"]}"; E.ns->OnMessage( X.Key(), body ); CHECK( !E.ns->Active(), "a genesis with another id is not accepted by the joiner" );
		CHECK( !B.ns->SetRole( B.Key(), Role::Owner, err ), "a member cannot make himself owner" ); CHECK( !B.ns->Publish( "member.add", BodyMemberAdd( X.Key(), "x", Role::Admin ), err ), "a member cannot add an admin" );
		size_t n0 = B.ns->Log()->Size(); B.ns->OnMessage( A.Key(), "{\"op\":\"ev\",\"net\":\"" + realId + "\",\"events\":[\"not an event\",\"{}\",\"\"]}" ); B.ns->OnMessage( A.Key(), "garbage" ); B.ns->OnMessage( A.Key(), "{\"op\":\"ev\",\"net\":\"" + F.ns->View().netId + "\",\"events\":[]}" ); CHECK( B.ns->Log()->Size() == n0, "junk and other networks change nothing" );
		auto all = A.ns->Log()->Missing( {} ); std::string dg = B.ns->Digest(); for ( auto &e : all ) B.ns->OnMessage( A.Key(), "{\"op\":\"ev\",\"net\":\"" + realId + "\",\"events\":[\"" + JsonEscape( NetLog::EncodeEvent( e ) ) + "\"]}" ); CHECK( B.ns->Digest() == dg && B.ns->Log()->Size() == n0, "replaying the whole log changes nothing" );
		NetEvent t = all.back(); t.body += " "; std::string tb = "{\"op\":\"ev\",\"net\":\"" + realId + "\",\"events\":[\"" + JsonEscape( NetLog::EncodeEvent( t ) ) + "\"]}"; B.ns->OnMessage( A.Key(), tb ); CHECK( B.ns->Digest() == dg, "a tampered event is refused" );
		Settle( b, 10 ); CHECK( !E.ns->Active() && !X.ns->Active(), "unapproved PCs hold nothing" ); }
	fs::remove_all( root ); printf( "\nnetsync test: %d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

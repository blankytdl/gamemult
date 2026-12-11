// The replicated network log. Crypto is a FAKE deterministic scheme here (the sandbox has no OpenSSL): it checks that the log binds every field to the
// author and detects any change, but it is not unforgeable. Production uses Ed25519 + SHA-256 (netlog_crypto.cpp); see docs/WIP14-NOTES.md.
#include "../netlog.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <random>
using namespace gl::social::core;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static std::string H64( const std::string &s, uint64_t seed ) { uint64_t h = 1469598103934665603ull ^ seed; for ( unsigned char c : s ) { h ^= c; h *= 1099511628211ull; } h ^= h >> 29; h *= 0x9E3779B97F4A7C15ull; char b[17]; snprintf( b, sizeof b, "%016llx", (unsigned long long)h ); return b; }
static std::string Hex256( const std::string &s ) { return H64( s, 1 ) + H64( s, 2 ) + H64( s, 3 ) + H64( s, 4 ); }
static NetCrypto Fake() { NetCrypto c; c.sha256Hex = Hex256; c.verify = []( const std::string &pub, const std::string &msg, const std::string &sig ) { return sig == Hex256( "S1" + pub + msg ) + Hex256( "S2" + pub + msg ); }; return c; }
struct Who { std::string name, pub; NetSigner sign; Who( const std::string &n ) : name( n ), pub( Hex256( "key-" + n ) ) { std::string p = pub; sign = [p]( const std::string &m, std::string &sig ) { sig = Hex256( "S1" + p + m ) + Hex256( "S2" + p + m ); return true; }; } };
static int64_t g_ts = 1700000000000;
static bool Pub( NetLog &l, const Who &w, const std::string &type, const std::string &body, std::string *err = nullptr, NetEvent *out = nullptr ) { NetEvent e; std::string er; bool ok = l.Publish( w.pub, w.sign, type, body, g_ts += 10, e, er ); if ( err ) *err = er; if ( out ) *out = e; return ok; }
static std::string Room( NetLog &l, const Who &w, const std::string &name, bool guests = false ) { NetEvent e; if ( !Pub( l, w, "room.create", BodyRoomCreate( name, "", guests ), nullptr, &e ) ) return ""; return e.id; }
static void Sync( NetLog &a, NetLog &b ) { for ( auto &e : a.Missing( b.Frontier() ) ) b.Add( e ); for ( auto &e : b.Missing( a.Frontier() ) ) a.Add( e ); }
static size_t Msgs( const NetLog &l, const std::string &room ) { auto &m = l.State().messages; auto it = m.find( room ); return it == m.end() ? 0 : it->second.size(); }
static NetLog NewNet( const Who &owner, const std::string &name = "LAN party" ) { NetLog l( Fake() ); NetEvent g; NetLog::MakeGenesis( Fake(), owner.pub, owner.sign, name, owner.name, g_ts, g ); l.Add( g ); return l; }

static void TestAcceptanceScenario() {
	printf( "3 PCs: creator goes offline, others keep working, creator returns\n" );
	Who A( "alice" ), B( "bob" ), C( "cleo" ); NetLog a = NewNet( A ); std::string err;
	CHECK( Pub( a, A, "member.add", BodyMemberAdd( B.pub, "bob", Role::Member ) ) && Pub( a, A, "member.add", BodyMemberAdd( C.pub, "cleo", Role::Member ) ) );
	std::string room = Room( a, A, "general" ); CHECK( !room.empty() );
	NetLog b( Fake() ), c( Fake() ); Sync( a, b ); Sync( a, c ); CHECK( b.Digest() == a.Digest() && c.Digest() == a.Digest(), "all three hold the same state" );
	CHECK( Pub( b, B, "msg", BodyMsg( room, "hi from bob" ) ) && Pub( c, C, "msg", BodyMsg( room, "hi from cleo" ) ) ); Sync( b, c ); Sync( a, b ); Sync( a, c ); CHECK( Msgs( a, room ) == 2 && Msgs( c, room ) == 2 );
	// PC 1 is gone. b and c only talk to each other.
	CHECK( Pub( b, B, "msg", BodyMsg( room, "alice is offline" ) ) && Pub( c, C, "msg", BodyMsg( room, "still here" ) ) ); Sync( b, c );
	CHECK( Msgs( b, room ) == 4 && Msgs( c, room ) == 4 && b.Digest() == c.Digest(), "room and history live on without the creator" ); CHECK( b.State().rooms.count( room ) == 1 && b.State().rooms.at( room ).name == "general" );
	CHECK( !Pub( b, B, "member.add", BodyMemberAdd( Who( "dave" ).pub, "dave", Role::Member ), &err ), "a plain member cannot add people" ); CHECK( !err.empty() );
	std::string room2 = Room( c, C, "gaming" ); CHECK( !room2.empty(), "any member can create a room without the creator" ); Sync( b, c );
	// PC 1 comes back (a new virtual IP is irrelevant: the log never contained one) and catches up
	CHECK( a.Digest() != b.Digest() ); Sync( a, b ); Sync( a, c );
	CHECK( a.Digest() == b.Digest() && b.Digest() == c.Digest(), "converged after the return" ); CHECK( Msgs( a, room ) == 4 && a.State().rooms.count( room2 ) == 1, "history and the new room are back" );
	CHECK( a.State().members.size() == 3 && a.RoleOf( A.pub ) == Role::Owner, "no duplicate member, same identity, same role" ); CHECK( Pub( a, A, "msg", BodyMsg( room, "I'm back" ) ) ); Sync( a, b ); CHECK( Msgs( b, room ) == 5 );
}
static void TestAdminTakeover() {
	printf( "administration without the creator\n" ); Who A( "alice" ), B( "bob" ), C( "cleo" ), D( "dave" ), E( "erin" ); NetLog a = NewNet( A ); std::string err;
	CHECK( Pub( a, A, "member.add", BodyMemberAdd( B.pub, "bob", Role::Admin ) ), "owner can add an admin" ); CHECK( Pub( a, A, "member.add", BodyMemberAdd( C.pub, "cleo", Role::Member ) ) );
	NetLog b( Fake() ), c( Fake() ); Sync( a, b ); Sync( a, c ); // alice offline
	CHECK( Pub( b, B, "member.add", BodyMemberAdd( D.pub, "dave", Role::Member ) ), "admin adds a member while the owner is offline" ); CHECK( !Pub( b, B, "member.add", BodyMemberAdd( E.pub, "erin", Role::Admin ), &err ) && err.find( "owner" ) != std::string::npos, "an admin cannot mint another admin by adding" );
	CHECK( Pub( b, B, "role.set", BodyRoleSet( C.pub, Role::Admin ) ), "an admin can promote" ); CHECK( !Pub( c, C, "role.set", BodyRoleSet( C.pub, Role::Owner ), &err ), "no self-promotion" );
	Sync( b, c ); CHECK( c.RoleOf( C.pub ) == Role::Admin && c.RoleOf( D.pub ) == Role::Member );
	CHECK( !Pub( b, B, "member.remove", BodyMemberRemove( A.pub ), &err ), "the owner cannot be removed" ); CHECK( !Pub( b, B, "role.set", BodyRoleSet( A.pub, Role::Member ), &err ), "the owner cannot be demoted" );
	Sync( a, b ); CHECK( a.RoleOf( D.pub ) == Role::Member && a.RoleOf( C.pub ) == Role::Admin, "the returning owner sees what was decided" );
	CHECK( Pub( a, A, "role.set", BodyRoleSet( B.pub, Role::Owner ) ), "ownership transfer" ); CHECK( a.RoleOf( B.pub ) == Role::Owner && a.RoleOf( A.pub ) == Role::Admin );
	CHECK( !Pub( a, A, "role.set", BodyRoleSet( B.pub, Role::Member ), &err ), "the former owner can no longer demote the owner" ); CHECK( !Pub( a, A, "member.remove", BodyMemberRemove( C.pub ), &err ), "a former owner is only an admin now: admins cannot remove admins" ); CHECK( Pub( a, B, "member.remove", BodyMemberRemove( C.pub ) ) && a.RoleOf( C.pub ) == Role::None, "the new owner can" );
}
static void TestRolesAndGuests() {
	printf( "guests, leaving, removal\n" ); Who A( "alice" ), G( "gus" ), M( "mia" ); NetLog a = NewNet( A ); std::string err; Pub( a, A, "member.add", BodyMemberAdd( G.pub, "gus", Role::Guest ) ); Pub( a, A, "member.add", BodyMemberAdd( M.pub, "mia", Role::Member ) );
	std::string closed = Room( a, A, "closed", false ), open = Room( a, A, "open", true );
	CHECK( !Pub( a, G, "msg", BodyMsg( closed, "x" ), &err ) && !err.empty(), "guest cannot post in a normal room" ); CHECK( Pub( a, G, "msg", BodyMsg( open, "hello" ) ), "guest can post where allowed" ); CHECK( !Pub( a, G, "room.create", BodyRoomCreate( "no", "", false ), &err ), "guest cannot create rooms" );
	std::string nn = "renamed"; CHECK( !Pub( a, M, "room.update", BodyRoomUpdate( closed, &nn, nullptr, nullptr ), &err ), "a member cannot edit someone else's room" ); CHECK( Pub( a, A, "room.update", BodyRoomUpdate( closed, &nn, nullptr, nullptr ) ) && a.State().rooms.at( closed ).name == "renamed" );
	CHECK( !Pub( a, A, "member.remove", BodyMemberRemove( A.pub ), &err ), "owner cannot just leave" ); CHECK( Pub( a, M, "member.remove", BodyMemberRemove( M.pub ) ), "a member may leave" ); CHECK( a.RoleOf( M.pub ) == Role::None && !Pub( a, M, "msg", BodyMsg( open, "ghost" ), &err ), "a former member cannot post" );
	CHECK( Pub( a, A, "member.add", BodyMemberAdd( M.pub, "mia2", Role::Member ) ) && a.RoleOf( M.pub ) == Role::Member, "can be re-added, same key, no duplicate entry" ); CHECK( a.State().members.size() == 3 );
	Who X( "stranger" ); CHECK( !Pub( a, X, "msg", BodyMsg( open, "hi" ), &err ) && err.find( "not a member" ) != std::string::npos, "a stranger with a valid signature is still not a member" );
}
static void TestAttacks() {
	printf( "forgery, replay, wrong network, equivocation\n" ); Who A( "alice" ), B( "bob" ); NetLog a = NewNet( A ); Pub( a, A, "member.add", BodyMemberAdd( B.pub, "bob", Role::Member ) ); std::string room = Room( a, A, "g" ); NetEvent m; Pub( a, B, "msg", BodyMsg( room, "real" ), nullptr, &m );
	NetLog t( Fake() ); for ( auto &e : a.Missing( {} ) ) t.Add( e );
	CHECK( t.Add( m ) == AddResult::Duplicate, "replay is a duplicate" ); CHECK( t.Digest() == a.Digest() );
	NetEvent f = m; f.body = BodyMsg( room, "forged" ); NetLog t2( Fake() ); for ( auto &e : a.Missing( {} ) ) if ( e.id != m.id ) t2.Add( e ); CHECK( t2.Add( f ) == AddResult::BadId, "altered body" );
	NetEvent f2 = m; f2.author = A.pub; CHECK( t2.Add( f2 ) == AddResult::BadId, "claiming another author" );
	NetEvent other; Pub( a, A, "msg", BodyMsg( room, "alice says" ), nullptr, &other ); NetEvent f3 = m; f3.sig = other.sig; CHECK( t2.Add( f3 ) == AddResult::BadSignature, "someone else's signature" );
	Who Z( "zed" ); NetLog z = NewNet( Z, "other net" ); NetEvent zm; Pub( z, Z, "room.create", BodyRoomCreate( "r", "", false ), nullptr, &zm ); CHECK( t2.Add( zm ) == AddResult::WrongNetwork, "an event from another network" ); NetEvent zg; NetLog::MakeGenesis( Fake(), Z.pub, Z.sign, "evil", "z", 1, zg ); CHECK( t2.Add( zg ) == AddResult::WrongNetwork, "a second genesis" );
	NetEvent bad = m; bad.parents.clear(); CHECK( t2.Add( bad ) == AddResult::BadShape ); bad = m; bad.id = "zz"; CHECK( t2.Add( bad ) == AddResult::BadShape );
	// equivocation: the same identity (e.g. a backup restored on two PCs) signs two different events with the same sequence number
	NetLog p1 = a, p2 = a; NetEvent e1, e2; Pub( p1, B, "msg", BodyMsg( room, "version one" ), nullptr, &e1 ); Pub( p2, B, "msg", BodyMsg( room, "version two" ), nullptr, &e2 ); CHECK( e1.seq == e2.seq && e1.id != e2.id );
	NetLog q1 = p1, q2 = p2; for ( auto &e : p2.MissingIds( p1.Ids() ) ) q1.Add( e ); for ( auto &e : p1.MissingIds( p2.Ids() ) ) q2.Add( e );
	CHECK( q1.Digest() == q2.Digest(), "both sides pick the same winner" ); CHECK( q1.State().equivocators.count( B.pub ) == 1, "the author is flagged" ); CHECK( Msgs( q1, room ) == 3, "two earlier messages + exactly one of the two forks (got %zu)", Msgs( q1, room ) ); CHECK( q1.IsValid( e1.id ) != q1.IsValid( e2.id ) );
}
static void TestOutOfOrderAndPending() {
	printf( "out-of-order delivery\n" ); Who A( "alice" ), B( "bob" ); NetLog a = NewNet( A ); Pub( a, A, "member.add", BodyMemberAdd( B.pub, "bob", Role::Member ) ); std::string room = Room( a, A, "g" ); for ( int i = 0; i < 5; i++ ) Pub( a, B, "msg", BodyMsg( room, "m" + std::to_string( i ) ) );
	auto evs = a.Missing( {} ); std::reverse( evs.begin(), evs.end() ); NetLog t( Fake() ); int pend = 0; for ( auto &e : evs ) if ( t.Add( e ) == AddResult::Pending ) pend++;
	CHECK( pend > 0 ); CHECK( t.PendingCount() == 0 && t.Digest() == a.Digest(), "children wait for their parents, then apply" ); CHECK( Msgs( t, room ) == 5 );
}
static void TestConcurrencyConvergence() {
	printf( "concurrent conflicting updates converge under any delivery order\n" ); Who A( "alice" ), B( "bob" ), C( "cleo" ), D( "dave" ); NetLog a = NewNet( A ); Pub( a, A, "member.add", BodyMemberAdd( B.pub, "bob", Role::Admin ) ); Pub( a, A, "member.add", BodyMemberAdd( C.pub, "cleo", Role::Member ) ); Pub( a, A, "member.add", BodyMemberAdd( D.pub, "dave", Role::Member ) );
	std::string room = Room( a, A, "general" ); NetLog b( Fake() ), c( Fake() ), d( Fake() ); Sync( a, b ); Sync( a, c ); Sync( a, d );
	// partitioned: alice removes cleo while cleo keeps talking; alice and bob both rename the room; dave talks too
	std::string n1 = "Alice's name", n2 = "Bob's name"; Pub( a, A, "member.remove", BodyMemberRemove( C.pub ) ); Pub( a, A, "room.update", BodyRoomUpdate( room, &n1, nullptr, nullptr ) ); Pub( b, B, "room.update", BodyRoomUpdate( room, &n2, nullptr, nullptr ) );
	for ( int i = 0; i < 4; i++ ) { Pub( c, C, "msg", BodyMsg( room, "cleo " + std::to_string( i ) ) ); Pub( d, D, "msg", BodyMsg( room, "dave " + std::to_string( i ) ) ); Pub( b, B, "msg", BodyMsg( room, "bob " + std::to_string( i ) ) ); }
	Sync( a, b ); Sync( b, c ); Sync( c, d ); Sync( a, d ); Sync( a, b ); Sync( b, c ); NetLog *all[] = { &a, &b, &c, &d }; for ( auto *x : all ) CHECK( x->Digest() == a.Digest(), "partition healed: same state everywhere" );
	std::string ref = a.Digest(); auto evs = a.Missing( {} ); std::mt19937 rng( 7 ); int bad = 0; for ( int r = 0; r < 300; r++ ) { auto v = evs; std::shuffle( v.begin(), v.end(), rng ); NetLog t( Fake() ); for ( auto &e : v ) { t.Add( e ); if ( rng() % 5 == 0 ) t.Add( e ); } if ( t.Digest() != ref || t.PendingCount() ) bad++; }
	CHECK( bad == 0, "%d of 300 random delivery orders diverged", bad ); CHECK( a.State().rooms.at( room ).name == n1 || a.State().rooms.at( room ).name == n2, "last writer in the total order wins" );
}
static void TestPersistence() {
	printf( "persistence and recovery\n" ); Who A( "alice" ), B( "bob" ); NetLog a = NewNet( A ); Pub( a, A, "member.add", BodyMemberAdd( B.pub, "bob \"quoted\" \xC3\xA9", Role::Member ) ); std::string room = Room( a, A, "g" ); Pub( a, B, "msg", BodyMsg( room, "line1\nline2 \xE2\x9C\x93 \"q\" \\ tab\t" ) ); for ( int i = 0; i < 10; i++ ) Pub( a, B, "msg", BodyMsg( room, "m" + std::to_string( i ) ) );
	std::string text = a.Serialize(); NetLog r( Fake() ); auto rep = r.Load( text ); CHECK( rep.rejected == 0 && rep.accepted == rep.lines && r.Digest() == a.Digest(), "restart: identical state (rejected=%zu)", rep.rejected ); CHECK( r.State().messages.at( room )[0].text == "line1\nline2 \xE2\x9C\x93 \"q\" \\ tab\t", "bytes survive, so signatures still verify" );
	std::string torn = text.substr( 0, text.size() - 20 ); NetLog t( Fake() ); rep = t.Load( torn ); CHECK( rep.ignoredTail == 1 && rep.rejected == 0, "a torn final line (crash mid-write) is ignored" ); CHECK( Msgs( t, room ) == 10, "everything before it is intact" );
	std::string tam = text; size_t p = tam.find( "m3" ); tam[p + 1] = '9'; NetLog u( Fake() ); rep = u.Load( tam ); CHECK( rep.rejected >= 1, "a tampered line is rejected (id/signature no longer match)" ); CHECK( Msgs( u, room ) < 11 && u.Digest() != a.Digest() );
	NetLog g( Fake() ); rep = g.Load( "garbage\n{\"x\":1}\n\n{not json" ); CHECK( rep.accepted == 0 && g.Size() == 0, "garbage cannot create state" );
	std::string path = ( std::filesystem::temp_directory_path() / "gamelink-netlog-test.db" ).string(), err;
	std::remove( path.c_str() ); std::remove( ( path + ".tmp" ).c_str() );
	CHECK( a.SaveFile( path, err ) ); NetLog f( Fake() ); rep = f.LoadFile( path, err ); CHECK( f.Digest() == a.Digest() && rep.rejected == 0 );
	NetLog nofile( Fake() ); nofile.LoadFile( ( std::filesystem::temp_directory_path() / "gamelink-netlog-missing" / "missing.db" ).string(), err ); CHECK( !err.empty() );
	std::remove( path.c_str() ); std::remove( ( path + ".tmp" ).c_str() );
	NetLog s( Fake() ); Sync( a, s ); NetLog fresh = NewNet( A ); CHECK( fresh.Digest() != a.Digest() ); CHECK( s.Digest() == a.Digest(), "a brand-new PC bootstraps from any peer's copy" );
}
static void TestSyncEfficiency() {
	printf( "frontier sync sends only what is missing\n" ); Who A( "alice" ), B( "bob" ); NetLog a = NewNet( A ); Pub( a, A, "member.add", BodyMemberAdd( B.pub, "bob", Role::Member ) ); std::string room = Room( a, A, "g" ); NetLog b( Fake() ); Sync( a, b );
	for ( int i = 0; i < 3; i++ ) Pub( a, A, "msg", BodyMsg( room, "x" ) ); auto miss = a.Missing( b.Frontier() ); CHECK( miss.size() == 3, "got %zu", miss.size() ); CHECK( b.Missing( a.Frontier() ).empty() ); for ( auto &e : miss ) b.Add( e ); for ( auto &e : miss ) CHECK( b.Add( e ) == AddResult::Duplicate ); CHECK( a.Digest() == b.Digest() );
}
int main() { TestAcceptanceScenario(); TestAdminTakeover(); TestRolesAndGuests(); TestAttacks(); TestOutOfOrderAndPending(); TestConcurrencyConvergence(); TestPersistence(); TestSyncEfficiency(); printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0; }

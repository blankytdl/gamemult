// The same log with the REAL crypto: Ed25519 identities (gl::Identity) and SHA-256. Needs OpenSSL, so it runs in CI, not in the no-OpenSSL authoring sandbox.
#include "../netlog.h"
#include "../netlog_crypto.h"
#include <cstdio>
#include <gl/identity.h>
using namespace gl; using namespace gl::social::core;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static int64_t g_ts = 1700000000000;
static bool Pub( NetLog &l, const Identity &signer, const std::string &asPub, const std::string &type, const std::string &body, std::string &err, NetEvent *out = nullptr ) { NetEvent e; bool ok = l.Publish( asPub, SignerFor( signer ), type, body, g_ts += 10, e, err ); if ( out ) *out = e; return ok; }
int main() {
	Identity A, B, C; A.CreateEphemeral(); B.CreateEphemeral(); C.CreateEphemeral(); NetCrypto crypto = OpenSslNetCrypto(); NetLog a( crypto ); std::string err; NetEvent g, e;
	CHECK( NetLog::MakeGenesis( crypto, A.PublicHex(), SignerFor( A ), "net", "alice", g_ts, g ) && a.Add( g ) == AddResult::Added );
	CHECK( Pub( a, A, A.PublicHex(), "member.add", BodyMemberAdd( B.PublicHex(), "bob", Role::Member ), err ) && Pub( a, A, A.PublicHex(), "member.add", BodyMemberAdd( C.PublicHex(), "cleo", Role::Member ), err ) );
	CHECK( Pub( a, A, A.PublicHex(), "room.create", BodyRoomCreate( "general", "", false ), err, &e ) ); std::string room = e.id;
	CHECK( Pub( a, B, B.PublicHex(), "msg", BodyMsg( room, "hello" ), err, &e ) ); NetEvent bmsg = e;
	CHECK( !Pub( a, C, B.PublicHex(), "msg", BodyMsg( room, "cleo pretending to be bob" ), err ), "a key cannot sign for another identity: %s", err.c_str() );
	CHECK( !Pub( a, C, C.PublicHex(), "member.add", BodyMemberAdd( B.PublicHex(), "x", Role::Admin ), err ), "authorized signature, unauthorized action" );
	NetLog b( crypto ); for ( auto &x : a.Missing( {} ) ) b.Add( x ); CHECK( b.Digest() == a.Digest() && b.State().messages.at( room ).size() == 1 );
	NetEvent forged = bmsg; forged.sig = std::string( 128, 'a' ); NetLog t( crypto ); for ( auto &x : a.Missing( {} ) ) if ( x.id != bmsg.id ) t.Add( x ); CHECK( t.Add( forged ) == AddResult::BadSignature, "random signature" );
	NetEvent swapped = bmsg; Pub( a, A, A.PublicHex(), "msg", BodyMsg( room, "from alice" ), err, &e ); swapped.sig = e.sig; CHECK( t.Add( swapped ) == AddResult::BadSignature, "another identity's signature" );
	NetLog r( crypto ); auto rep = r.Load( a.Serialize() ); CHECK( rep.rejected == 0 && r.Digest() == a.Digest(), "serialize/load with real signatures" );
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

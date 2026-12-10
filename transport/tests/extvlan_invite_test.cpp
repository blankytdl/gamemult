// AddServerToInvite: needs the real invite codec (OpenSSL), so it runs in CI.
#include <cstdio>
#include <gl/extvlan.h>
#include <gl/invite.h>
using namespace gl;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
int main() {
	Invite iv; iv.servers = { "203.0.113.5:47620", "192.168.1.10:47620" }; for ( int i = 0; i < 32; i++ ) { iv.caPub[i] = uint8_t( i + 1 ); iv.host[i] = uint8_t( 200 - i ); } for ( int i = 0; i < 16; i++ ) iv.network[i] = uint8_t( 50 + i ); iv.expires = 2000000000;
	std::string code, err, out; CHECK( EncodeInvite( iv, code, err ), "%s", err.c_str() ); const int64_t now = 1700000000;
	CHECK( vlan::AddServerToInvite( code, "10.147.17.5:47620", now, out, err ), "%s", err.c_str() ); Invite r; CHECK( DecodeInvite( out, now, r, err ), "%s", err.c_str() );
	CHECK( r.servers.size() == 3 && r.servers[0] == "10.147.17.5:47620" && r.servers[1] == "203.0.113.5:47620", "VLAN server first" ); CHECK( r.caPub == iv.caPub && r.host == iv.host && r.network == iv.network && r.expires == iv.expires, "trust data untouched" );
	CHECK( vlan::AddServerToInvite( code, "192.168.1.10", now, out, err ) && DecodeInvite( out, now, r, err ) && r.servers.size() == 2 && r.servers[0] == "192.168.1.10:47620", "an address already in the list moves to the front, no duplicate" );
	iv.servers = { "1.1.1.1:1", "1.1.1.2:1", "1.1.1.3:1", "1.1.1.4:1", "1.1.1.5:1", "1.1.1.6:1" }; EncodeInvite( iv, code, err ); CHECK( vlan::AddServerToInvite( code, "10.9.9.9:5", now, out, err ) && DecodeInvite( out, now, r, err ) && r.servers.size() == 6 && r.servers[0] == "10.9.9.9:5", "never more than 6" );
	CHECK( !vlan::AddServerToInvite( code, "my.host", now, out, err ) && !err.empty() ); CHECK( !vlan::AddServerToInvite( code, "127.0.0.1", now, out, err ) ); CHECK( !vlan::AddServerToInvite( "garbage", "10.1.1.1", now, out, err ) ); CHECK( !vlan::AddServerToInvite( code, "10.1.1.1", 2100000000, out, err ), "an expired invite stays expired" );
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

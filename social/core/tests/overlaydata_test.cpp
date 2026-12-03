#include "../service_link.h"
#include <cstdio>
using namespace gl::social::core;
static int g_pass = 0, g_fail = 0;
#define CHECK(x, ...) do { if( x ) ++g_pass; else { ++g_fail; std::printf( "FAIL %s:%d  %s\n", __FILE__, __LINE__, #x ); } } while( 0 )
static std::string K( char c ) { return std::string( 64, c ); }
int main() {
	std::vector<FriendInfo> f;
	std::string j = "{\"ok\":true,\"data\":{\"friends\":[{\"Key\":\"" + K( 'a' ) + "\",\"Name\":\"Ann\",\"Online\":true,\"Status\":\"ingame\",\"Game\":\"Quake\",\"Invite\":\"INV1\"},{\"Key\":\"" + K( 'b' ) + "\",\"Name\":\"Bob\",\"Online\":false,\"Status\":\"online\",\"Invite\":\"STALE\"},{\"Key\":\"" + K( 'c' ) + "\",\"Online\":true,\"Status\":\"weird\"},{\"Key\":\"short\",\"Online\":true},{\"Key\":\"" + K( 'd' ) + "\",\"Name\":\"Dee\",\"Online\":true,\"Status\":\"away\"}],\"incoming\":[]}}";
	CHECK( ParseFriends( j, f ) && f.size() == 4, "a bad key is dropped" ); CHECK( f[0].online && f[0].status == "ingame" && f[0].game == "Quake" && f[0].invite == "INV1" ); CHECK( !f[1].online && f[1].status.empty() && f[1].invite.empty(), "an offline friend has no status and NO invite" ); CHECK( f[2].status == "online" && f[2].name.empty(), "unknown status values become plain 'online'" ); CHECK( f[3].status == "away" );
	CHECK( ParseFriends( "{\"ok\":true,\"data\":{}}", f ) && f.empty() ); CHECK( !ParseFriends( "", f ) && !ParseFriends( "{\"ok\":false}", f ) && !ParseFriends( "not json", f ) && !ParseFriends( "{\"ok\":true}", f ) && !ParseFriends( "[1,2]", f ) && f.empty() );
	{ std::string many = "{\"ok\":true,\"data\":{\"friends\":["; for( int i = 0; i < 700; ++i ) { char c = "0123456789abcdef"[i % 16]; many += std::string( i ? "," : "" ) + "{\"Key\":\"" + K( c ) + "\",\"Online\":true}"; } many += "]}}"; CHECK( ParseFriends( many, f ) && f.size() == 512, "bounded" ); std::string longName = "{\"ok\":true,\"data\":{\"friends\":[{\"Key\":\"" + K( 'e' ) + "\",\"Name\":\"" + std::string( 500, 'x' ) + "\",\"Online\":true}]}}"; ParseFriends( longName, f ); CHECK( f.size() == 1 && f[0].name.size() == 40, "names are length-limited" ); }
	SessionDetail s; std::string st = "{\"ok\":true,\"state\":\"joined\",\"vip\":\"10.77.0.2\",\"game\":\"Quake\",\"peerList\":[{\"key\":\"" + K( 'a' ) + "\",\"ip\":\"10.77.0.1\",\"pingMs\":34,\"relayed\":false},{\"key\":\"" + K( 'b' ) + "\",\"ip\":\"10.77.0.3\",\"pingMs\":-1,\"relayed\":true},{\"ip\":\"10.77.0.4\"},{\"ip\":\"999.1.1.1\",\"pingMs\":5}]}";
	CHECK( ParseSessionDetail( st, s ) && s.state == "joined" && s.vip == "10.77.0.2" && s.game == "Quake" && s.peers.size() == 3 && s.members == 4 ); CHECK( s.peers[0].pingMs == 34 && s.peers[0].relayed == 0, "measured ping, direct" ); CHECK( s.peers[1].pingMs == -1 && s.peers[1].relayed == 1, "not measured stays -1, relay" ); CHECK( s.peers[2].pingMs == -1 && s.peers[2].relayed == -1 && s.peers[2].key.empty(), "unknown stays unknown, never 0" );
	CHECK( ParseSessionDetail( "{\"ok\":true,\"state\":\"idle\",\"vip\":\"10.77.0.2\"}", s ) && s.vip.empty() && s.members == 0, "an idle service has no session address" ); CHECK( !ParseSessionDetail( "{\"ok\":false}", s ) && !ParseSessionDetail( "x", s ) );
	std::printf( "overlaydata_test: %d passed, %d failed\n", g_pass, g_fail ); return g_fail ? 1 : 0;
}

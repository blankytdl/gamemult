// Runs GameLink's compat::Install on a game folder exactly like the service does and prints what it did.
// usage: adopt_probe <gameDir> <playerName> <pubkeyHexChar> <peer>...      (the public key is 64 x <char>)
#include <gl/compat.h>
#include <cstdio>
int main( int argc, char **argv ) {
	if ( argc < 4 ) return 2; gl::compat::InstallRequest q; q.gameDir = argv[1]; q.gbeVersion = "probe"; q.playerName = argv[2]; q.playerPublicHex = std::string( 64, argv[3][0] );
	for ( int i = 4; i < argc; i++ ) q.broadcastPeers.push_back( argv[i] );
	auto sc = gl::compat::Scan( q.gameDir ); printf( "layout=%s adoptable=%d alreadyEmulated=%d appId=%u\n", sc.layout.c_str(), int( sc.adoptable ), int( sc.alreadyEmulated ), sc.appId.value_or( 0 ) );
	auto r = gl::compat::Install( q ); printf( "install ok=%d mode=%s error='%s'\n", int( r.ok ), r.mode.c_str(), r.error.c_str() ); for ( auto &a : r.actions ) printf( "  %s\n", a.c_str() );
	printf( "steamid=%s\n", gl::compat::SteamId64FromPublicKey( q.playerPublicHex ).c_str() ); return r.ok ? 0 : 1;
}

#include <algorithm>
#include <gl/extvlan.h>
#include <gl/invite.h>
namespace gl::vlan {
// Puts a manually entered VLAN server in front of an invite's server list. The invite's pinned CA key, network id, host and expiry are untouched, so a wrong or hostile
// address gains nothing: a server there still has to present a certificate signed by that CA.
bool AddServerToInvite( const std::string &code, const std::string &endpoint, int64_t nowUnix, std::string &out, std::string &err ) {
	VlanEndpoint e; if ( !ParseVlanEndpoint( endpoint, kDefaultServerPort, e, err ) ) return false;
	Invite iv; if ( !DecodeInvite( code, nowUnix, iv, err ) ) return false;
	std::string a = e.ip + ":" + std::to_string( e.port ); iv.servers.erase( std::remove( iv.servers.begin(), iv.servers.end(), a ), iv.servers.end() ); iv.servers.insert( iv.servers.begin(), a ); if ( iv.servers.size() > 6 ) iv.servers.resize( 6 );
	return EncodeInvite( iv, out, err );
}
}

// Linux stand-in for gl::Transport (the real one needs GameNetworkingSockets). Start() "connects" instantly after checking that the
// signaling server really answers /v1/ping, so ServiceCore/Engine/Session can be exercised end to end without any peer-to-peer traffic.
// Used only by service_host_test; compile with -I<dir containing steam/steamnetworkingsockets.h stub>.
#include <gl/http.h>
#include <gl/transport.h>
namespace gl {
Transport::Transport() {}
Transport::~Transport() {}
void Transport::SetCallbacks( ConnectedFn c, MessageFn m, ClosedFn x ) { onConn_ = std::move( c ); onMsg_ = std::move( m ); onClosed_ = std::move( x ); }
bool Transport::Start( const TransportOptions &o, std::string &err ) {
	auto r = HttpRequest( "GET", o.host, o.port, "/v1/ping", "", {}, 1500 );
	if ( !r.error.empty() || r.status != 200 ) { err = "stub transport: server not answering"; return false; }
	id_.CreateEphemeral(); caPubHex_ = std::string( 64, 'a' ); running_ = true; return true;
}
void Transport::Stop() { running_ = false; }
bool Transport::Listen() { return true; }
HSteamNetConnection Transport::Connect( const std::string & ) { return k_HSteamNetConnection_Invalid; }
bool Transport::Send( HSteamNetConnection, const void *, size_t, bool ) { return false; }
bool Transport::GetStats( HSteamNetConnection, PeerStats & ) { return false; }
void Transport::Close( HSteamNetConnection ) {}
bool Transport::IsRevoked( const std::string & ) const { return false; }
bool Transport::FetchRevocations() { return true; }
}

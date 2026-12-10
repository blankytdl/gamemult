#include <gl/embedded_server.h>
#include <gl/http.h>
#include <gl/netaddr.h>
#include <algorithm>
#include <chrono>
#include <thread>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

namespace gl::svc {
bool ValidPublicHost( const std::string &h ) {
	if ( h.empty() || h.size() > 100 ) return false;
	uint32_t v; if ( net::ParseIPv4( h, v ) ) return true;
	if ( h.front() == '.' || h.back() == '.' || h.front() == '-' || h.find( ".." ) != std::string::npos ) return false;
	bool dot = false; for ( unsigned char c : h ) { if ( c == '.' ) dot = true; else if ( !( isalnum( c ) || c == '-' ) ) return false; }   // letters, digits, '-' and dots only
	return dot;   // a bare word ("localhost", "router") is not a public name
}

std::string ResolveIPv4( const std::string &host ) {
#ifdef _WIN32
	static bool wsa = [] { WSADATA d; return WSAStartup( MAKEWORD( 2, 2 ), &d ) == 0; }(); (void)wsa;
#endif
	addrinfo hints{}, *res = nullptr; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM; std::string out;
	if ( getaddrinfo( host.c_str(), nullptr, &hints, &res ) == 0 && res ) { auto *a = (sockaddr_in *)res->ai_addr; out = net::IPv4ToString( ntohl( a->sin_addr.s_addr ) ); }
	if ( res ) freeaddrinfo( res );
	return out;
}

Advert BuildAdvert( const std::string &publicHost, const std::string &publicIp, const std::vector<std::string> &lanIps, const ServerPorts &p, const std::vector<std::string> &vlanIps ) {
	Advert a; a.localServer = "127.0.0.1:" + std::to_string( p.http );
	std::vector<std::string> vlan;   // External VLAN addresses: any valid unicast IPv4 (not loopback / link-local / 0.0.0.0 / multicast / broadcast), regardless of range
	for ( auto &ip : vlanIps ) { uint32_t v; if ( !net::ParseIPv4( ip, v ) || v == 0 || net::IsLoopback( v ) || net::IsLinkLocal( v ) || ( v >> 28 ) >= 0xE ) continue; if ( std::find( vlan.begin(), vlan.end(), ip ) == vlan.end() && vlan.size() < 3 ) vlan.push_back( ip ); }
	const bool vlanMode = !vlan.empty();
	std::vector<std::string> lan;   // usable local addresses: private or CGNAT-range (e.g. other VPNs), never loopback / link-local / public
	for ( auto &ip : lanIps ) { uint32_t v; if ( !net::ParseIPv4( ip, v ) || net::IsLoopback( v ) || net::IsLinkLocal( v ) ) continue; if ( !( net::IsPrivate( v ) || net::IsCgnat( v ) ) ) continue; if ( std::find( lan.begin(), lan.end(), ip ) == lan.end() && lan.size() < 3 ) lan.push_back( ip ); }
	bool haveHost = ValidPublicHost( publicHost );
	if ( !publicHost.empty() && !haveHost ) a.warnings.push_back( "The public address in Settings is not valid (use an IPv4 address or a name like example.dyndns.org, without a port)." );
	std::string ip = publicIp; uint32_t pv; if ( ip.empty() && haveHost && net::ParseIPv4( publicHost, pv ) ) ip = publicHost;
	if ( haveHost || !ip.empty() ) {
		if ( !ip.empty() && !net::IsPublicStr( ip ) ) {
			if ( !vlanMode )
			a.warnings.push_back( net::IsCgnatStr( ip ) ? "Your internet provider shares one public address between many customers (CGNAT), so friends outside your own network cannot reach a session hosted on this PC. Only players on the same network or VPN can join. Ask your provider for a public address, or host from another PC." : "Your router is behind another router (double NAT), so friends outside your own network cannot reach a session hosted on this PC. Only players on the same network can join." );
		} else if ( haveHost && ip.empty() ) {
			if ( !vlanMode ) a.warnings.push_back( "The public address \"" + publicHost + "\" could not be resolved; only players on the same network can join." );
		} else { a.publicHost = haveHost ? publicHost : ip; a.reachableFromInternet = true; }
	} else if ( publicHost.empty() && !vlanMode ) a.warnings.push_back( "No public address was found, so only players on the same network (or VPN) can join. Turn on UPnP in your router, or enter your public address in Settings." );
	std::vector<std::string> hosts; for ( auto &v : vlan ) hosts.push_back( v ); if ( a.reachableFromInternet ) hosts.push_back( a.publicHost ); for ( auto &l : lan ) if ( std::find( hosts.begin(), hosts.end(), l ) == hosts.end() ) hosts.push_back( l );
	for ( auto &h : hosts ) { if ( a.inviteServers.size() < 6 ) a.inviteServers.push_back( h + ":" + std::to_string( p.http ) ); a.stun += ( a.stun.empty() ? "" : "," ) + h + ":" + std::to_string( p.stun ); }
	if ( !hosts.empty() ) a.turn = ( a.reachableFromInternet ? a.publicHost : hosts[0] ) + ":" + std::to_string( p.turn );   // same rule as the relay address: public when there is one
	a.relayIp = a.reachableFromInternet ? ( ip.empty() ? "" : ip ) : vlanMode ? vlan[0] : ( lan.empty() ? "" : lan[0] );   // a public relay address keeps internet joiners working; a VLAN-only host relays on its VLAN address
	return a;
}

std::vector<std::string> BuildServerArgv( const std::string &exe, const ServerPorts &p, const Advert &a ) {
	std::vector<std::string> v = { exe, "-http", ":" + std::to_string( p.http ), "-stun", ":" + std::to_string( p.stun ), "-turn", ":" + std::to_string( p.turn ), "-relay-udp", ":" + std::to_string( p.relay ), "-relay-tcp", ":" + std::to_string( p.relay ), "-region", "host" };
	auto add = [&]( const char *k, const std::string &val ) { if ( !val.empty() ) { v.push_back( k ); v.push_back( val ); } };
	add( "-public-stun", a.stun ); add( "-public-turn", a.turn ); add( "-relay-ip", a.relayIp );
	if ( !a.inviteServers.empty() ) { std::string h = a.inviteServers[0].substr( 0, a.inviteServers[0].rfind( ':' ) ); add( "-public-udp", h + ":" + std::to_string( p.relay ) ); add( "-public-tcp", h + ":" + std::to_string( p.relay ) ); }
	return v;   // no key or secret files: the CA and relay secret live in the server's memory and vanish with it
}

std::vector<PortMap> ServerPortMaps( const ServerPorts &p ) {
	PortMap http; http.port = p.http; http.tcp = true; PortMap stun; stun.port = p.stun; stun.udp = true; PortMap turn; turn.port = p.turn; turn.udp = true; PortMap rel; rel.port = p.relay; rel.udp = true; rel.tcp = true;
	return { http, stun, turn, rel };
}

bool EmbeddedServer::Start( const std::string &exe, const ServerPorts &p, const Advert &a, std::string &err, int readyMs ) {
	Stop();
	if ( exe.empty() ) { err = "the built-in server (gamelink-server.exe) is not installed"; return false; }
	if ( !spawn_ ) { err = "the built-in server cannot be started on this system"; return false; }
	std::string why; proc_ = spawn_( BuildServerArgv( exe, p, a ), why );
	if ( !proc_ ) { err = why.empty() ? "the built-in server could not be started" : why; return false; }
	auto t0 = std::chrono::steady_clock::now(); auto dead = [&] {
		std::string m = "The built-in server stopped right after starting. Is another GameLink host (or another program) already using port " + std::to_string( p.http ) + "?", tail = proc_ ? proc_->LogTail() : "";
		return tail.empty() ? m : m + " The server said: " + tail; };
	for ( ;; ) {
		if ( !proc_->Alive() ) { err = dead(); proc_.reset(); return false; }
		auto r = HttpRequest( "GET", "127.0.0.1", p.http, "/v1/ping", "", {}, 400 );
		if ( r.error.empty() && r.status == 200 && r.body == "pong" ) {
			std::this_thread::sleep_for( std::chrono::milliseconds( 150 ) );   // an older server could be answering on that port while ours is already dying
			if ( proc_->Alive() ) return true;
			err = dead(); proc_.reset(); return false;
		}
		if ( std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count() > readyMs ) break;
		std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );
	}
	{ std::string tail = proc_->LogTail(); Stop(); err = "The built-in server did not become ready in time." + ( tail.empty() ? std::string() : " The server said: " + tail ); } return false;
}

void EmbeddedServer::Stop() { if ( proc_ ) { proc_->Kill(); proc_.reset(); } }
}

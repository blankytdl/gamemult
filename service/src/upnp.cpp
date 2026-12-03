#include <gl/upnp.h>
#include <gl/http.h>
#include <gl/netaddr.h>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <set>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t; static void closesock( sock_t s ) { closesocket( s ); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t; static void closesock( sock_t s ) { close( s ); }
#define INVALID_SOCKET (-1)
#endif

namespace gl::svc {
namespace {
void InitNet() {
#ifdef _WIN32
	static bool wsa = [] { WSADATA d; return WSAStartup( MAKEWORD( 2, 2 ), &d ) == 0; }(); (void)wsa;
#endif
}
std::string Lower( std::string s ) { for ( auto &c : s ) c = (char)tolower( (unsigned char)c ); return s; }
std::string Trim( const std::string &s ) { size_t a = s.find_first_not_of( " \t\r\n" ), b = s.find_last_not_of( " \t\r\n" ); return a == std::string::npos ? "" : s.substr( a, b - a + 1 ); }
// Text of the first <tag>...</tag> at or after `from`.
bool TagText( const std::string &x, const std::string &tag, size_t from, std::string &out, size_t *after = nullptr ) {
	std::string open = "<" + tag + ">", close = "</" + tag + ">"; size_t a = x.find( open, from ); if ( a == std::string::npos ) return false;
	a += open.size(); size_t b = x.find( close, a ); if ( b == std::string::npos ) return false;
	out = Trim( x.substr( a, b - a ) ); if ( after ) *after = b + close.size(); return true;
}
bool SafePath( const std::string &p ) {
	if ( p.empty() || p[0] != '/' || p.size() > 512 ) return false;
	for ( unsigned char c : p ) if ( c <= 0x20 || c == 0x7f || c == '"' || c == '<' || c == '>' || c == '\\' ) return false;
	return true;
}
bool SplitHostPort( const std::string &s, std::string &h, int &port ) {
	size_t c = s.rfind( ':' ); if ( c == std::string::npos || c == 0 ) return false; h = s.substr( 0, c ); port = atoi( s.c_str() + c + 1 ); return port > 0 && port < 65536;
}
// The local address the OS would use to reach `host` (no packet is sent: connect() on UDP only selects a route).
std::string LocalIpTowards( const std::string &host ) {
	InitNet(); sock_t s = socket( AF_INET, SOCK_DGRAM, 0 ); if ( s == INVALID_SOCKET ) return "";
	sockaddr_in to{}; to.sin_family = AF_INET; to.sin_port = htons( 9 ); uint32_t v; std::string out;
	if ( net::ParseIPv4( host, v ) ) { to.sin_addr.s_addr = htonl( v ); if ( connect( s, (sockaddr *)&to, sizeof( to ) ) == 0 ) { sockaddr_in me{}; socklen_t l = sizeof( me ); if ( getsockname( s, (sockaddr *)&me, &l ) == 0 ) out = net::IPv4ToString( ntohl( me.sin_addr.s_addr ) ); } }
	closesock( s ); return out;
}
}  // namespace

bool Upnp::ParseUrl( const std::string &url, std::string &host, int &port, std::string &path ) {
	if ( url.size() > 600 || url.compare( 0, 7, "http://" ) != 0 ) return false;
	size_t a = 7, slash = url.find( '/', a ); std::string hp = url.substr( a, slash == std::string::npos ? std::string::npos : slash - a ); std::string p = slash == std::string::npos ? "/" : url.substr( slash );
	port = 80; size_t c = hp.find( ':' ); std::string h = c == std::string::npos ? hp : hp.substr( 0, c );
	if ( c != std::string::npos ) { std::string ps = hp.substr( c + 1 ); if ( ps.empty() || ps.size() > 5 || ps.find_first_not_of( "0123456789" ) != std::string::npos ) return false; port = atoi( ps.c_str() ); if ( port < 1 || port > 65535 ) return false; }
	uint32_t v; if ( !net::ParseIPv4( h, v ) || !SafePath( p ) ) return false;   // routers are addressed by IPv4 literal only
	host = h; path = p; return true;
}

bool Upnp::ParseDescription( const std::string &xml, const std::string &locHost, int locPort, const std::string &locPath, std::string &serviceType, std::string &ctlHost, int &ctlPort, std::string &ctlPath ) {
	std::string baseHost = locHost, basePath = locPath; int basePort = locPort;
	std::string ub; if ( TagText( xml, "URLBase", 0, ub ) ) { std::string h, p; int pt; if ( ParseUrl( ub, h, pt, p ) && h == locHost ) { baseHost = h; basePort = pt; basePath = p; } }   // a different host in URLBase is ignored
	size_t pos = 0; int bestRank = 0;   // WANIPConnection preferred over WANPPPConnection
	for ( ;; ) {
		size_t s = xml.find( "<service>", pos ); if ( s == std::string::npos ) break; size_t e = xml.find( "</service>", s ); if ( e == std::string::npos ) break;
		std::string blk = xml.substr( s, e - s ); pos = e + 10; std::string type, ctl;
		if ( !TagText( blk, "serviceType", 0, type ) || !TagText( blk, "controlURL", 0, ctl ) || ctl.empty() || ctl.size() > 600 ) continue;
		int rank = type.rfind( "urn:schemas-upnp-org:service:WANIPConnection:", 0 ) == 0 ? 2 : type.rfind( "urn:schemas-upnp-org:service:WANPPPConnection:", 0 ) == 0 ? 1 : 0;
		if ( rank <= bestRank || type.size() > 100 || type.find_first_of( "\"<>& \r\n" ) != std::string::npos ) continue;
		std::string h, p; int pt = basePort;
		if ( ctl.compare( 0, 7, "http://" ) == 0 ) { if ( !ParseUrl( ctl, h, pt, p ) || h != locHost ) continue; }   // the control URL must stay on the router that described it
		else if ( ctl[0] == '/' ) { h = baseHost; p = ctl; }
		else { h = baseHost; size_t d = basePath.rfind( '/' ); p = ( d == std::string::npos ? "/" : basePath.substr( 0, d + 1 ) ) + ctl; }
		if ( !SafePath( p ) ) continue;
		bestRank = rank; serviceType = type; ctlHost = h; ctlPort = pt; ctlPath = p;
	}
	return bestRank > 0;
}

int Upnp::SoapErrorCode( const std::string &body ) { std::string c; if ( TagText( body, "errorCode", 0, c ) ) return atoi( c.c_str() ); return 0; }

Upnp::Upnp( UpnpOptions o ) : o_( std::move( o ) ) { InitNet(); }
Upnp::~Upnp() { Release(); }

bool Upnp::Discover( std::string &err ) {
	std::string sh; int sp; if ( !SplitHostPort( o_.ssdp, sh, sp ) ) { err = "bad SSDP address"; return false; }
	uint32_t shv; if ( !net::ParseIPv4( sh, shv ) ) { err = "bad SSDP address"; return false; }
	sock_t s = socket( AF_INET, SOCK_DGRAM, 0 ); if ( s == INVALID_SOCKET ) { err = "cannot open a socket"; return false; }
	unsigned char ttl = 2; setsockopt( s, IPPROTO_IP, IP_MULTICAST_TTL, (const char *)&ttl, sizeof( ttl ) );
	sockaddr_in to{}; to.sin_family = AF_INET; to.sin_port = htons( (uint16_t)sp ); to.sin_addr.s_addr = htonl( shv );
	static const char *kSt[] = { "urn:schemas-upnp-org:device:InternetGatewayDevice:1", "urn:schemas-upnp-org:device:InternetGatewayDevice:2", "urn:schemas-upnp-org:service:WANIPConnection:1" };
	for ( int round = 0; round < 2; round++ ) for ( auto st : kSt ) {   // sent twice: UDP is lossy
		std::string m = std::string( "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: " ) + st + "\r\n\r\n";
		sendto( s, m.data(), (int)m.size(), 0, (sockaddr *)&to, sizeof( to ) );
	}
	auto t0 = std::chrono::steady_clock::now(); std::set<std::string> tried; bool found = false; err = "no UPnP router answered";
	while ( !found ) {
		int left = o_.discoverMs - (int)std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count(); if ( left <= 0 ) break;
		fd_set f; FD_ZERO( &f ); FD_SET( s, &f ); int w = std::min( left, 200 ); timeval tv{ w / 1000, ( w % 1000 ) * 1000 };
		if ( select( (int)s + 1, &f, nullptr, nullptr, &tv ) <= 0 ) continue;
		char buf[2048]; int n = recv( s, buf, sizeof( buf ) - 1, 0 ); if ( n <= 0 ) continue; std::string msg( buf, n ), lo = Lower( msg );
		size_t li = lo.find( "\nlocation:" ); if ( li == std::string::npos || lo.compare( 0, 12, "http/1.1 200" ) != 0 ) continue;
		size_t ve = msg.find( '\n', li + 1 ); std::string loc = Trim( msg.substr( li + 10, ve == std::string::npos ? std::string::npos : ve - li - 10 ) );
		if ( !tried.insert( loc ).second ) continue;
		std::string lh, lp; int lport; if ( !ParseUrl( loc, lh, lport, lp ) ) continue;
		if ( !net::IsPrivateStr( lh ) ) { err = "ignored a UPnP reply that points outside the local network"; continue; }
		auto d = HttpRequest( "GET", lh, lport, lp, "", {}, 1500 ); if ( !d.error.empty() || d.status != 200 ) continue;
		std::string type, ch, cp; int cport = 0; if ( !ParseDescription( d.body, lh, lport, lp, type, ch, cport, cp ) ) continue;
		svcType_ = type; ctlHost_ = ch; ctlPort_ = cport; ctlPath_ = cp;
		std::string body; int st = 0;
		if ( !Soap( "GetExternalIPAddress", "", body, st ) || st != 200 ) { err = "the router would not tell us its external address"; continue; }
		std::string ip; uint32_t v; if ( !TagText( body, "NewExternalIPAddress", 0, ip ) || !net::ParseIPv4( ip, v ) || v == 0 ) { err = "the router reported no external address (not connected?)"; continue; }
		extIp_ = ip; localIp_ = LocalIpTowards( ctlHost_ ); found = !localIp_.empty(); if ( !found ) err = "cannot determine this PC's address toward the router";
	}
	closesock( s ); if ( found ) err.clear(); return found;
}

bool Upnp::Soap( const std::string &action, const std::string &args, std::string &body, int &status ) {
	std::string env = "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:" + action + " xmlns:u=\"" + svcType_ + "\">" + args + "</u:" + action + "></s:Body></s:Envelope>";
	auto r = HttpRequest( "POST", ctlHost_, ctlPort_, ctlPath_, env, { { "Content-Type", "text/xml; charset=\"utf-8\"" }, { "SOAPAction", "\"" + svcType_ + "#" + action + "\"" } }, 3000 );
	status = r.status; body = r.body; return r.error.empty();
}

bool Upnp::AddOne( const Entry &e, int lease, std::string &why ) {
	for ( int attempt = 0; attempt < 3; attempt++ ) {
		std::string args = "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string( e.port ) + "</NewExternalPort><NewProtocol>" + e.proto + "</NewProtocol><NewInternalPort>" + std::to_string( e.port ) + "</NewInternalPort><NewInternalClient>" + localIp_ + "</NewInternalClient><NewEnabled>1</NewEnabled><NewPortMappingDescription>" + o_.description + "</NewPortMappingDescription><NewLeaseDuration>" + std::to_string( lease ) + "</NewLeaseDuration>";
		std::string body; int st = 0; if ( !Soap( "AddPortMapping", args, body, st ) ) { why = "router did not answer"; return false; }
		if ( st == 200 ) { lease_ = lease; return true; }
		int code = SoapErrorCode( body );
		if ( code == 725 && lease != 0 ) { lease = 0; continue; }   // router only supports permanent leases (we remove it ourselves in Release)
		if ( code == 718 ) { std::string b2; int s2; Soap( "DeletePortMapping", "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string( e.port ) + "</NewExternalPort><NewProtocol>" + e.proto + "</NewProtocol>", b2, s2 ); continue; }   // stale entry (maybe ours from a crash): replace it
		why = "router refused (error " + std::to_string( code ) + ", HTTP " + std::to_string( st ) + ")"; return false;
	}
	why = "router kept refusing"; return false;
}

bool Upnp::Map( const std::vector<PortMap> &ports, std::string &err ) {
	if ( ctlHost_.empty() || localIp_.empty() ) { err = "no router discovered"; return false; }
	err.clear(); std::string failed;
	for ( auto &p : ports ) for ( int k = 0; k < 2; k++ ) {
		if ( !( k == 0 ? p.udp : p.tcp ) ) continue;
		if ( p.port < 1 || p.port > 65535 ) { failed += " " + std::to_string( p.port ) + "(invalid)"; continue; }
		Entry e{ p.port, k == 0 ? "UDP" : "TCP" }; std::string why;
		if ( AddOne( e, lease_ ? lease_ : o_.leaseSec, why ) ) { std::lock_guard<std::mutex> g( mu_ ); mapped_.push_back( e ); }
		else failed += " " + e.proto + "/" + std::to_string( e.port ) + "(" + why + ")";
	}
	if ( !failed.empty() ) err = "could not open:" + failed;
	bool any; { std::lock_guard<std::mutex> g( mu_ ); any = !mapped_.empty(); }
	if ( any && lease_ > 0 && !renew_.joinable() ) { stop_ = false; renew_ = std::thread( &Upnp::RenewLoop, this ); }
	return any;
}

void Upnp::RenewLoop() {
	std::unique_lock<std::mutex> l( mu_ );
	while ( !stop_ ) {
		if ( cv_.wait_for( l, std::chrono::seconds( std::max( 30, lease_ / 2 ) ), [this] { return stop_; } ) ) break;
		auto copy = mapped_; l.unlock(); for ( auto &e : copy ) { std::string why; AddOne( e, lease_, why ); } l.lock();
	}
}

void Upnp::Release() {
	{ std::lock_guard<std::mutex> g( mu_ ); stop_ = true; } cv_.notify_all(); if ( renew_.joinable() ) renew_.join();
	std::vector<Entry> m; { std::lock_guard<std::mutex> g( mu_ ); m.swap( mapped_ ); }
	for ( auto &e : m ) { std::string b; int st; Soap( "DeletePortMapping", "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string( e.port ) + "</NewExternalPort><NewProtocol>" + e.proto + "</NewProtocol>", b, st ); }
}
}

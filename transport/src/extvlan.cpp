#include <gl/extvlan.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <gl/json.h>
#include <sstream>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
namespace gl::vlan {
static std::string Lower( std::string s ) { for ( auto &c : s ) if ( c >= 'A' && c <= 'Z' ) c = char( c + 32 ); return s; }
static bool Has( const std::string &h, const char *n ) { return h.find( n ) != std::string::npos; }
static std::string Q( const std::string &s ) { return "\"" + JsonEscape( s ) + "\""; }
static std::string Clip( const std::string &s, size_t n ) { return s.size() > n ? s.substr( 0, n ) : s; }
bool ParseIPv4Strict( const std::string &s, uint32_t &out ) {
	uint32_t v = 0; int parts = 0; size_t i = 0;
	while ( i <= s.size() ) { size_t j = i; while ( j < s.size() && s[j] != '.' ) j++; std::string p = s.substr( i, j - i );
		if ( p.empty() || p.size() > 3 || ( p.size() > 1 && p[0] == '0' ) ) return false; int n = 0; for ( char c : p ) { if ( c < '0' || c > '9' ) return false; n = n * 10 + ( c - '0' ); } if ( n > 255 ) return false;
		v = ( v << 8 ) | uint32_t( n ); parts++; if ( j == s.size() ) break; i = j + 1; }
	if ( parts != 4 ) return false; out = v; return true;
}
bool ParsePort( const std::string &s, int &out ) { if ( s.empty() || s.size() > 5 ) return false; int n = 0; for ( char c : s ) { if ( c < '0' || c > '9' ) return false; n = n * 10 + ( c - '0' ); } if ( n < 1 || n > 65535 ) return false; out = n; return true; }
static std::string Trim( const std::string &s ) { size_t a = 0, b = s.size(); while ( a < b && isspace( (unsigned char)s[a] ) ) a++; while ( b > a && isspace( (unsigned char)s[b - 1] ) ) b--; return s.substr( a, b - a ); }
bool ParseVlanEndpoint( const std::string &textIn, int defaultPort, VlanEndpoint &out, std::string &err ) {
	std::string t = Trim( textIn ); if ( t.empty() ) { err = "Enter the IPv4 address your virtual network gave your friend, for example 10.147.17.5."; return false; }
	if ( t.find( '[' ) != std::string::npos || std::count( t.begin(), t.end(), ':' ) > 1 ) { err = "IPv6 addresses are not supported here. Use the IPv4 address shown in your VPN app."; return false; }
	std::string host = t; int port = defaultPort; size_t c = t.find( ':' );
	if ( c != std::string::npos ) { host = t.substr( 0, c ); if ( !ParsePort( t.substr( c + 1 ), port ) ) { err = "The port must be a number from 1 to 65535 (the default is " + std::to_string( kDefaultServerPort ) + ")."; return false; } }
	uint32_t v; if ( !ParseIPv4Strict( host, v ) ) { bool letters = false; for ( char ch : host ) if ( isalpha( (unsigned char)ch ) ) letters = true; err = letters ? "That looks like a name, not an address. Use the IPv4 address shown in your VPN app, for example 10.147.17.5." : "That is not a valid IPv4 address (four numbers from 0 to 255 separated by dots)."; return false; }
	if ( v == 0 ) { err = "0.0.0.0 is not a real address."; return false; } if ( ( v >> 24 ) == 127 ) { err = "127.x.x.x is this PC itself. Enter your friend's VPN address."; return false; }
	if ( ( v >> 16 ) == 0xA9FE ) { err = "169.254.x.x means the adapter has no address yet. Wait until the VPN shows connected, then try again."; return false; }
	if ( ( v >> 28 ) >= 0xE ) { err = "That is a multicast or broadcast address, not a computer."; return false; }
	out.ip = std::to_string( v >> 24 ) + "." + std::to_string( ( v >> 16 ) & 255 ) + "." + std::to_string( ( v >> 8 ) & 255 ) + "." + std::to_string( v & 255 ); out.port = port; return true;
}
bool InCidr( const std::string &ip, const std::string &cidr ) {
	size_t s = cidr.find( '/' ); if ( s == std::string::npos ) return false; uint32_t a, b; int n = 0; if ( !ParseIPv4Strict( ip, a ) || !ParseIPv4Strict( cidr.substr( 0, s ), b ) ) return false;
	try { n = std::stoi( cidr.substr( s + 1 ) ); } catch ( ... ) { return false; } if ( n < 0 || n > 32 ) return false; uint32_t m = n == 0 ? 0 : 0xFFFFFFFFu << ( 32 - n ); return ( a & m ) == ( b & m );
}

// ---------------------------------------------------------------------------------------------------------------------------------------------- adapters
std::vector<AdapterAddr> ListAdapters() {
	std::vector<AdapterAddr> out;
#ifdef _WIN32
	ULONG len = 16 * 1024; std::vector<unsigned char> buf; ULONG rc = ERROR_BUFFER_OVERFLOW;
	for ( int i = 0; i < 4 && rc == ERROR_BUFFER_OVERFLOW; i++ ) { buf.assign( len, 0 ); rc = GetAdaptersAddresses( AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, (IP_ADAPTER_ADDRESSES *)buf.data(), &len ); }
	if ( rc != NO_ERROR ) return out;
	auto narrow = []( const wchar_t *w ) { std::string s; for ( ; w && *w; ++w ) s += *w < 128 ? char( *w ) : '?'; return s; };   // display/matching only
	for ( IP_ADAPTER_ADDRESSES *a = (IP_ADAPTER_ADDRESSES *)buf.data(); a; a = a->Next )
		for ( IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next ) {
			if ( !u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET ) continue;
			char ip[INET_ADDRSTRLEN] = {}; inet_ntop( AF_INET, &( (sockaddr_in *)u->Address.lpSockaddr )->sin_addr, ip, sizeof( ip ) );
			AdapterAddr x; x.name = narrow( a->FriendlyName ); x.description = narrow( a->Description ); x.ip = ip; x.prefix = int( u->OnLinkPrefixLength ); x.up = a->OperStatus == IfOperStatusUp; x.ready = x.up && u->DadState == IpDadStatePreferred; out.push_back( x );
		}
#else
	ifaddrs *list = nullptr; if ( getifaddrs( &list ) != 0 ) return out;
	for ( ifaddrs *a = list; a; a = a->ifa_next ) {
		if ( !a->ifa_addr || a->ifa_addr->sa_family != AF_INET ) continue; char ip[INET_ADDRSTRLEN] = {}; inet_ntop( AF_INET, &( (sockaddr_in *)a->ifa_addr )->sin_addr, ip, sizeof( ip ) );
		AdapterAddr x; x.name = a->ifa_name ? a->ifa_name : ""; x.ip = ip; x.up = ( a->ifa_flags & IFF_UP ) != 0; x.ready = x.up;
		if ( a->ifa_netmask ) { uint32_t m = ntohl( ( (sockaddr_in *)a->ifa_netmask )->sin_addr.s_addr ); int n = 0; while ( m & 0x80000000u ) { n++; m <<= 1; } x.prefix = n; } out.push_back( x );
	}
	freeifaddrs( list );
#endif
	return out;
}
static const struct { const char *key, *provider; } kProviders[] = { { "zerotier", "ZeroTier" }, { "packet raft", "Packet Raft" }, { "packetraft", "Packet Raft" }, { "hotshare", "Hotshare" }, { "radmin", "Radmin VPN" }, { "hamachi", "Hamachi" },
	{ "tailscale", "Tailscale" }, { "netbird", "NetBird" }, { "wireguard", "WireGuard" }, { "openvpn", "OpenVPN" }, { "tap-windows", "OpenVPN (TAP)" }, { "softether", "SoftEther" } };
static bool HasToken( const std::string &h, const char *tok ) { std::string cur; for ( size_t i = 0; i <= h.size(); i++ ) { char c = i < h.size() ? h[i] : ' '; if ( isalnum( (unsigned char)c ) ) cur += c; else { if ( cur == tok ) return true; cur.clear(); } } return false; }
std::vector<VlanAdapter> DetectAdapters( const std::vector<AdapterAddr> &raw, const DetectOptions &opt ) {
	std::vector<VlanAdapter> out;
	for ( auto &a : raw ) {
		uint32_t ip; if ( !ParseIPv4Strict( a.ip, ip ) || ip == 0 ) continue;
		VlanAdapter v; v.name = a.name; v.description = a.description; v.ip = a.ip; v.prefix = a.prefix; v.up = a.up; v.ready = a.ready; v.status = a.up ? ( a.ready ? "connected" : "starting" ) : "disconnected";
		std::string h = Lower( a.name + " " + a.description ); bool own = std::find( opt.ownIps.begin(), opt.ownIps.end(), a.ip ) != opt.ownIps.end(); for ( auto &n : opt.ownNames ) if ( !n.empty() && Has( h, Lower( n ).c_str() ) ) own = true;
		if ( ( ip >> 24 ) == 127 ) { v.cls = AdapterClass::Excluded; v.note = "Loopback: this PC talking to itself."; }
		else if ( ( ip >> 16 ) == 0xA9FE ) { v.cls = AdapterClass::Excluded; v.note = "No address assigned yet (169.254.x.x)."; }
		else if ( own ) { v.cls = AdapterClass::Excluded; v.note = "GameLink's own virtual LAN. External VLAN uses your VPN's address instead."; }
		else if ( Has( h, "vethernet" ) || Has( h, "hyper-v" ) || Has( h, "vmware" ) || Has( h, "virtualbox" ) || Has( h, "host-only" ) || Has( h, "docker" ) || HasToken( h, "wsl" ) ) { v.cls = AdapterClass::Excluded; v.note = "Virtual machine or container network, not a VPN."; }
		else {
			for ( auto &p : kProviders ) if ( Has( h, p.key ) ) { v.cls = AdapterClass::Known; v.provider = p.provider; break; }
			if ( v.cls != AdapterClass::Known && ( ip >> 24 ) == 25 ) { v.cls = AdapterClass::Known; v.provider = "Hamachi"; v.note = "Recognised by its 25.x.x.x address range."; }
			else if ( v.cls != AdapterClass::Known && ( ip >> 24 ) == 26 ) { v.cls = AdapterClass::Known; v.provider = "Radmin VPN"; v.note = "Recognised by its 26.x.x.x address range."; }
			else if ( v.cls != AdapterClass::Known ) { if ( Has( h, "virtual" ) || Has( h, "tunnel" ) || HasToken( h, "tap" ) || HasToken( h, "tun" ) || HasToken( h, "vpn" ) || HasToken( h, "wintun" ) || HasToken( h, "ppp" ) ) { v.cls = AdapterClass::VirtualLike; v.note = "Looks like a virtual/VPN adapter."; } else { v.cls = AdapterClass::Other; v.note = "Looks like a regular network card. Only choose it if it really is your VPN."; } }
		}
		v.recommended = ( v.cls == AdapterClass::Known || v.cls == AdapterClass::VirtualLike ) && v.up && v.ready;
		if ( v.cls == AdapterClass::Excluded && !opt.includeExcluded ) continue; if ( v.cls == AdapterClass::Other && !opt.includeOther ) continue; out.push_back( v );
	}
	std::stable_sort( out.begin(), out.end(), []( const VlanAdapter &a, const VlanAdapter &b ) { if ( a.cls != b.cls ) return int( a.cls ) < int( b.cls ); if ( a.recommended != b.recommended ) return a.recommended; return a.name != b.name ? a.name < b.name : a.ip < b.ip; } );
	return out;
}
bool OnLink( const VlanAdapter &a, const std::string &ip ) { if ( a.prefix <= 0 || a.prefix > 32 ) return false; return InCidr( ip, a.ip + "/" + std::to_string( a.prefix ) ); }
const VlanAdapter *FindAdapterFor( const std::vector<VlanAdapter> &l, const std::string &nameHint, const std::string &providerHint ) {
	const VlanAdapter *best = nullptr; int bestScore = 0;
	for ( auto &a : l ) { if ( a.cls == AdapterClass::Excluded ) continue; int s = 0; if ( !nameHint.empty() && Lower( a.name ) == Lower( nameHint ) ) s = 2; else if ( !providerHint.empty() && a.provider == providerHint ) s = 1; if ( !s ) continue; if ( a.up && a.ready ) s += 10; if ( s > bestScore ) { best = &a; bestScore = s; } }
	return best;
}
std::string AdaptersToJson( const std::vector<VlanAdapter> &l ) {
	std::string o = "["; for ( size_t i = 0; i < l.size(); i++ ) { auto &a = l[i]; const char *c = a.cls == AdapterClass::Known ? "known" : a.cls == AdapterClass::VirtualLike ? "virtual" : a.cls == AdapterClass::Other ? "other" : "excluded";
		o += ( i ? "," : "" ) + std::string( "{\"name\":" ) + Q( a.name ) + ",\"description\":" + Q( a.description ) + ",\"ip\":" + Q( a.ip ) + ",\"prefix\":" + std::to_string( a.prefix ) + ",\"provider\":" + Q( a.provider ) + ",\"status\":" + Q( a.status ) + ",\"class\":" + Q( c ) + ",\"recommended\":" + ( a.recommended ? "true" : "false" ) + ",\"note\":" + Q( a.note ) + "}"; }
	return o + "]";
}
std::vector<std::string> HostAddressesFor( const VlanAdapter *s, std::string &reason ) {
	if ( !s ) { reason = "No virtual network adapter is selected."; return {}; }
	if ( s->cls == AdapterClass::Excluded ) { reason = "\"" + s->name + "\" cannot be used: " + s->note; return {}; }
	if ( !s->up ) { reason = "The adapter \"" + s->name + "\" is not connected. Start your VPN app and wait until it shows connected."; return {}; }
	if ( !s->ready ) { reason = "The adapter \"" + s->name + "\" is still starting: Windows has not finished assigning its address. Try again in a few seconds."; return {}; }
	return { s->ip };
}

// ------------------------------------------------------------------------------------------------------------------------------------------ servers
int64_t ServerSet::BackoffMs( int fails ) { if ( fails <= 0 ) return 0; int e = std::min( fails - 1, 6 ); return std::min<int64_t>( 1000LL << e, 60000 ); }
bool ServerSet::Add( const std::string &ip, int port, std::string &err ) {
	VlanEndpoint e; if ( !ParseVlanEndpoint( ip + ":" + std::to_string( port ), kDefaultServerPort, e, err ) ) return false;
	for ( auto &x : list_ ) if ( x.ip == e.ip && x.port == e.port ) return true; if ( list_.size() >= 16 ) { err = "At most 16 servers per network."; return false; }
	ServerEntry s; s.ip = e.ip; s.port = e.port; list_.push_back( s ); return true;
}
bool ServerSet::Remove( const std::string &a ) { for ( size_t i = 0; i < list_.size(); i++ ) if ( list_[i].Address() == a ) { list_.erase( list_.begin() + i ); return true; } return false; }
void ServerSet::RecordProbe( const std::string &a, bool ok, int rtt, int64_t now ) {
	for ( auto &s : list_ ) if ( s.Address() == a ) { if ( ok ) { s.reachable = true; s.rttMs = rtt; s.fails = 0; s.lastOkMs = now; } else { s.reachable = false; s.rttMs = -1; s.fails++; s.lastFailMs = now; } return; }
}
void ServerSet::ProbeAll( const std::function<bool( const ServerEntry &, int & )> &probe, int64_t now ) { for ( auto s : list_ ) { int rtt = -1; bool ok = probe( s, rtt ); RecordProbe( s.Address(), ok, rtt, now ); } }
static bool Eligible( const ServerEntry &s, int64_t now ) { if ( s.reachable ) return true; if ( s.fails == 0 ) return true; return now >= s.lastFailMs + ServerSet::BackoffMs( s.fails ); }   // never tried, or its back-off has expired
std::vector<ServerEntry> ServerSet::Ranked( int64_t now ) const {
	std::vector<ServerEntry> v = list_;
	auto tier = [&]( const ServerEntry &s ) { return s.reachable ? 0 : s.fails == 0 ? 1 : Eligible( s, now ) ? 2 : 3; };
	std::stable_sort( v.begin(), v.end(), [&]( const ServerEntry &a, const ServerEntry &b ) { int ta = tier( a ), tb = tier( b ); if ( ta != tb ) return ta < tb; if ( ta == 0 && a.rttMs != b.rttMs ) return a.rttMs < b.rttMs; if ( ta >= 2 && a.lastFailMs != b.lastFailMs ) return a.lastFailMs < b.lastFailMs; return a.Address() < b.Address(); } );
	return v;
}
bool ServerSet::Best( int64_t now, ServerEntry &out ) const { for ( auto &s : Ranked( now ) ) if ( Eligible( s, now ) ) { out = s; return true; } return false; }
bool ServerSet::Failover( const std::string &failed, int64_t now, ServerEntry &next ) { RecordProbe( failed, false, -1, now ); for ( auto &s : Ranked( now ) ) if ( s.Address() != failed && Eligible( s, now ) ) { next = s; return true; } return false; }

// ---------------------------------------------------------------------------------------------------------------------------------------- the path
#ifdef _WIN32
typedef SOCKET sock_t; static const sock_t kBad = INVALID_SOCKET; static int SockErr() { return WSAGetLastError(); } static void CloseS( sock_t s ) { closesocket( s ); }
static void Net() { static bool done = false; if ( !done ) { WSADATA w; WSAStartup( MAKEWORD( 2, 2 ), &w ); done = true; } }
static bool InProgress( int e ) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
static const int kErrRefused = WSAECONNREFUSED, kErrTimedOut = WSAETIMEDOUT, kErrNetUnreach = WSAENETUNREACH, kErrHostUnreach = WSAEHOSTUNREACH, kErrNetDown = WSAENETDOWN, kErrAddrNA = WSAEADDRNOTAVAIL;
#else
typedef int sock_t; static const sock_t kBad = -1; static int SockErr() { return errno; } static void CloseS( sock_t s ) { close( s ); } static void Net() {}
static bool InProgress( int e ) { return e == EINPROGRESS || e == EWOULDBLOCK || e == EAGAIN; }
static const int kErrRefused = ECONNREFUSED, kErrTimedOut = ETIMEDOUT, kErrNetUnreach = ENETUNREACH, kErrHostUnreach = EHOSTUNREACH, kErrNetDown = ENETDOWN, kErrAddrNA = EADDRNOTAVAIL;
#endif
static ConnectOutcome Classify( int e ) { if ( e == kErrRefused ) return ConnectOutcome::Refused; if ( e == kErrTimedOut ) return ConnectOutcome::Timeout; if ( e == kErrNetUnreach || e == kErrHostUnreach || e == kErrNetDown ) return ConnectOutcome::Unreachable; if ( e == kErrAddrNA ) return ConnectOutcome::SourceBindFailed; return ConnectOutcome::Other; }
ConnectResult TcpConnect( const std::string &ip, int port, int timeoutMs, const std::string &src ) {
	Net(); ConnectResult r; uint32_t v; if ( !ParseIPv4Strict( ip, v ) || port < 1 || port > 65535 ) { r.outcome = ConnectOutcome::BadAddress; r.detail = "not a valid IPv4 address and port"; return r; }
	sock_t s = socket( AF_INET, SOCK_STREAM, 0 ); if ( s == kBad ) { r.osError = SockErr(); r.detail = "could not create a socket"; return r; }
#ifdef _WIN32
	u_long nb = 1; ioctlsocket( s, FIONBIO, &nb );
#else
	fcntl( s, F_SETFL, fcntl( s, F_GETFL, 0 ) | O_NONBLOCK );
#endif
	if ( !src.empty() ) { sockaddr_in b{}; b.sin_family = AF_INET; if ( inet_pton( AF_INET, src.c_str(), &b.sin_addr ) != 1 || bind( s, (sockaddr *)&b, sizeof( b ) ) != 0 ) { r.outcome = ConnectOutcome::SourceBindFailed; r.osError = SockErr(); r.detail = "this PC no longer has the address " + src + " on that adapter (error " + std::to_string( r.osError ) + ")"; CloseS( s ); return r; } }
	sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons( uint16_t( port ) ); inet_pton( AF_INET, ip.c_str(), &a.sin_addr );
	auto t0 = std::chrono::steady_clock::now(); auto ms = [&] { return int( std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count() ); };
	int rc = connect( s, (sockaddr *)&a, sizeof( a ) ); int e = rc == 0 ? 0 : SockErr();
	if ( rc != 0 && InProgress( e ) ) {
		fd_set w, x; FD_ZERO( &w ); FD_ZERO( &x ); FD_SET( s, &w ); FD_SET( s, &x ); timeval tv; tv.tv_sec = timeoutMs / 1000; tv.tv_usec = ( timeoutMs % 1000 ) * 1000;
		int n = select( int( s ) + 1, nullptr, &w, &x, &tv ); if ( n <= 0 ) { r.outcome = ConnectOutcome::Timeout; r.rttMs = ms(); r.detail = "no answer within " + std::to_string( timeoutMs ) + " ms"; CloseS( s ); return r; }
		int soerr = 0; socklen_t l = sizeof( soerr ); getsockopt( s, SOL_SOCKET, SO_ERROR, (char *)&soerr, &l ); e = soerr;
	}
	r.rttMs = ms(); r.osError = e; CloseS( s );
	if ( e == 0 ) { r.outcome = ConnectOutcome::Connected; r.detail = "connected in " + std::to_string( r.rttMs ) + " ms"; return r; }
	r.outcome = Classify( e ); r.detail = "error " + std::to_string( e ); return r;
}
static DiagStep Step( const char *id, const std::string &title, DiagLevel lv, const std::string &detail ) { DiagStep s; s.id = id; s.title = title; s.level = lv; s.detail = detail; return s; }
std::vector<DiagStep> DiagnoseConnection( const DiagInput &in, const ConnectFn &connect ) {
	std::vector<DiagStep> st; const VlanAdapter *ad = nullptr; std::string src; bool stop = false;
	if ( in.adapterName.empty() ) st.push_back( Step( "adapter", "Adapter", DiagLevel::Info, "Manual entry: Windows chooses the route. Select your VPN adapter to test through it." ) );
	else {
		for ( auto &a : in.adapters ) if ( a.name == in.adapterName && ( !ad || ( a.up && a.ready && !( ad->up && ad->ready ) ) ) ) ad = &a;
		if ( !ad ) { st.push_back( Step( "adapter", "Adapter", DiagLevel::Fail, "The adapter \"" + in.adapterName + "\" is not on this PC right now. Is your VPN app running and connected?" ) ); stop = true; }
		else if ( !ad->up ) { st.push_back( Step( "adapter", "Adapter", DiagLevel::Fail, "\"" + ad->name + "\" is disconnected. Connect your VPN and wait until it shows online." ) ); stop = true; }
		else if ( !ad->ready ) { st.push_back( Step( "adapter", "Adapter", DiagLevel::Warn, "\"" + ad->name + "\" is still starting (Windows has not finished assigning " + ad->ip + "). Try again in a few seconds." ) ); stop = true; }
		else { st.push_back( Step( "adapter", "Adapter", DiagLevel::Ok, "\"" + ad->name + "\" is connected with " + ad->ip + "/" + std::to_string( ad->prefix ) + ( ad->provider.empty() ? "" : " (" + ad->provider + ")" ) + "." ) ); src = ad->ip; }
	}
	VlanEndpoint ep; std::string err; if ( !ParseVlanEndpoint( in.targetIp + ":" + std::to_string( in.targetPort ), kDefaultServerPort, ep, err ) ) { st.push_back( Step( "target", "Address", DiagLevel::Fail, err ) ); stop = true; }
	if ( !stop && std::find( in.localIps.begin(), in.localIps.end(), in.targetIp ) != in.localIps.end() ) { st.push_back( Step( "target", "Address", DiagLevel::Warn, "That is an address of THIS PC. Enter your friend's address, not your own." ) ); stop = true; }
	if ( !stop ) for ( auto &c : in.ownCidrs ) if ( InCidr( in.targetIp, c ) ) { st.push_back( Step( "target", "Address", DiagLevel::Warn, "That looks like GameLink's own virtual LAN (" + c + "), which only exists inside a running session. For External VLAN use the address from your VPN app." ) ); break; }
	if ( !stop && ad ) {
		if ( OnLink( *ad, in.targetIp ) ) st.push_back( Step( "route", "Route", DiagLevel::Ok, "The address is inside the adapter's network." ) );
		else { const VlanAdapter *other = nullptr; for ( auto &a : in.adapters ) if ( &a != ad && a.up && OnLink( a, in.targetIp ) ) { other = &a; break; }
			if ( other ) st.push_back( Step( "route", "Route", DiagLevel::Warn, "That address belongs to a different adapter (\"" + other->name + "\"), so the traffic would not use your VPN." ) );
			else st.push_back( Step( "route", "Route", DiagLevel::Warn, "That address is outside the adapter's network (" + ad->ip + "/" + std::to_string( ad->prefix ) + "). It works only if your VPN routes it (for example a ZeroTier managed route)." ) ); }
	}
	if ( stop ) { st.push_back( Step( "tcp", "Connection to the server", DiagLevel::Info, "Not tested: fix the problem above first." ) ); }
	else {
		ConnectResult r = connect( in.targetIp, in.targetPort, in.timeoutMs, src ); std::string where = in.targetIp + ":" + std::to_string( in.targetPort );
		switch ( r.outcome ) {
		case ConnectOutcome::Connected: st.push_back( Step( "tcp", "Connection to the server", DiagLevel::Ok, "Connected to " + where + " in " + std::to_string( r.rttMs ) + " ms. The VPN path and the server port are open." ) ); break;
		case ConnectOutcome::Refused: st.push_back( Step( "tcp", "Connection to the server", DiagLevel::Warn, "The PC answered but nothing is listening on port " + std::to_string( in.targetPort ) + ". The network path works. On that PC GameLink hosting must be started, and the port must match." ) ); break;
		case ConnectOutcome::Timeout: st.push_back( Step( "tcp", "Connection to the server", DiagLevel::Fail, "No answer from " + where + ". Likely causes: that PC is offline or its VPN is not connected, its Windows Firewall is dropping the connection (GameLink adds a rule when it hosts; VPN adapters are often set to the \"Public\" profile), or the VPN has not set up a path to it yet." ) ); break;
		case ConnectOutcome::Unreachable: st.push_back( Step( "tcp", "Connection to the server", DiagLevel::Fail, "Windows has no route to " + ep.ip + " (error " + std::to_string( r.osError ) + "). The address is not on any connected network: check that the VPN is joined to the same network and the address is right." ) ); break;
		case ConnectOutcome::SourceBindFailed: st.push_back( Step( "tcp", "Connection to the server", DiagLevel::Fail, r.detail + ". Reconnect the VPN and refresh the adapter list." ) ); break;
		case ConnectOutcome::BadAddress: st.push_back( Step( "tcp", "Connection to the server", DiagLevel::Fail, r.detail ) ); break;
		default: st.push_back( Step( "tcp", "Connection to the server", DiagLevel::Fail, "The connection failed (" + r.detail + ")." ) ); }
	}
	st.push_back( Step( "udp", "UDP path", DiagLevel::Info, "Not verified by this test. Voice, screen sharing and most game traffic use UDP, which can fail even when this TCP test passes. Start a session with this peer to check it." ) );
	return st;
}
std::string Verdict( const std::vector<DiagStep> &s ) {
	for ( auto &x : s ) if ( x.level == DiagLevel::Fail ) return "Not working: " + x.detail;
	for ( auto &x : s ) if ( x.level == DiagLevel::Warn && x.id != "route" ) return "Almost: " + x.detail;
	bool tcp = false; for ( auto &x : s ) if ( x.id == "tcp" && x.level == DiagLevel::Ok ) tcp = true;
	return tcp ? "The TCP connection works. Voice, screen sharing and game traffic use UDP, which this test cannot check: start a session to confirm." : "Not tested yet.";
}
std::string StepsToJson( const std::vector<DiagStep> &s ) {
	std::string o = "["; for ( size_t i = 0; i < s.size(); i++ ) { const char *l = s[i].level == DiagLevel::Ok ? "ok" : s[i].level == DiagLevel::Info ? "info" : s[i].level == DiagLevel::Warn ? "warn" : "fail"; o += ( i ? "," : "" ) + std::string( "{\"id\":" ) + Q( s[i].id ) + ",\"title\":" + Q( s[i].title ) + ",\"level\":\"" + l + "\",\"detail\":" + Q( s[i].detail ) + "}"; } return o + "]";
}

// ----------------------------------------------------------------------------------------------------------------------------------------- store
static bool GoodId( const std::string &s ) { if ( s.empty() || s.size() > 64 ) return false; for ( char c : s ) if ( !( isalnum( (unsigned char)c ) || c == '-' || c == '_' || c == ':' ) ) return false; return true; }
static bool CleanServers( const std::vector<std::string> &in, std::vector<std::string> &out, std::string &err ) {
	out.clear(); for ( auto &s : in ) { VlanEndpoint e; if ( !ParseVlanEndpoint( s, kDefaultServerPort, e, err ) ) { err = "Server \"" + s + "\": " + err; return false; } std::string a = e.ip + ":" + std::to_string( e.port ); if ( std::find( out.begin(), out.end(), a ) == out.end() ) out.push_back( a ); if ( out.size() > 16 ) { err = "At most 16 servers per network."; return false; } } return true;
}
bool VlanStore::PutNetwork( const SavedNetwork &n, std::string &err ) {
	if ( !GoodId( n.id ) ) { err = "Bad network id."; return false; } SavedNetwork c = n; c.name = Clip( n.name, 64 ); c.adapterName = Clip( n.adapterName, 128 ); c.provider = Clip( n.provider, 32 ); c.invite = Clip( n.invite, 4096 ); if ( !CleanServers( n.servers, c.servers, err ) ) return false;
	for ( auto &x : nets_ ) if ( x.id == c.id ) { x = c; return true; } if ( nets_.size() >= 32 ) { err = "Too many saved networks (32). Remove one first."; return false; } nets_.push_back( c ); return true;
}
bool VlanStore::RemoveNetwork( const std::string &id ) { for ( size_t i = 0; i < nets_.size(); i++ ) if ( nets_[i].id == id ) { nets_.erase( nets_.begin() + i ); return true; } return false; }
void VlanStore::TouchNetwork( const std::string &id, int64_t now ) { for ( auto &n : nets_ ) if ( n.id == id ) n.lastUsedMs = now; }
const SavedNetwork *VlanStore::Network( const std::string &id ) const { for ( auto &n : nets_ ) if ( n.id == id ) return &n; return nullptr; }
void VlanStore::NotePeer( const std::string &key, const std::string &ip, int port, const std::string &name, int64_t now ) {
	uint32_t v; if ( !ParseIPv4Strict( ip, v ) ) return; if ( port < 1 || port > 65535 ) port = kDefaultServerPort; RecentPeer *p = nullptr;
	if ( !key.empty() ) { for ( auto &x : peers_ ) if ( x.key == key ) { p = &x; break; }
		if ( !p ) { for ( auto &x : peers_ ) if ( x.key.empty() && x.ip == ip && x.port == port ) { p = &x; break; } } else { for ( size_t i = 0; i < peers_.size(); i++ ) if ( &peers_[i] != p && peers_[i].key.empty() && peers_[i].ip == ip && peers_[i].port == port ) { bool before = &peers_[i] < p; peers_.erase( peers_.begin() + i ); if ( before ) p--; break; } } }
	else for ( auto &x : peers_ ) if ( x.key.empty() && x.ip == ip && x.port == port ) { p = &x; break; }
	if ( !p ) { peers_.push_back( RecentPeer() ); p = &peers_.back(); }
	if ( !key.empty() ) p->key = key; p->ip = ip; p->port = port; if ( !name.empty() ) p->name = Clip( name, 64 ); p->lastSeenMs = now;
	std::stable_sort( peers_.begin(), peers_.end(), []( const RecentPeer &a, const RecentPeer &b ) { return a.lastSeenMs > b.lastSeenMs; } ); if ( peers_.size() > 64 ) peers_.resize( 64 );
}
std::string VlanStore::ToJson() const {
	std::string o = "{\"v\":1,\"networks\":["; for ( size_t i = 0; i < nets_.size(); i++ ) { auto &n = nets_[i]; std::string sv; for ( size_t k = 0; k < n.servers.size(); k++ ) sv += ( k ? "," : "" ) + Q( n.servers[k] );
		o += ( i ? "," : "" ) + std::string( "{\"id\":" ) + Q( n.id ) + ",\"name\":" + Q( n.name ) + ",\"adapter\":" + Q( n.adapterName ) + ",\"provider\":" + Q( n.provider ) + ",\"invite\":" + Q( n.invite ) + ",\"servers\":[" + sv + "],\"lastUsed\":" + std::to_string( n.lastUsedMs ) + ",\"auto\":" + ( n.autoReconnect ? "true" : "false" ) + "}"; }
	o += "],\"peers\":["; for ( size_t i = 0; i < peers_.size(); i++ ) { auto &p = peers_[i]; o += ( i ? "," : "" ) + std::string( "{\"key\":" ) + Q( p.key ) + ",\"ip\":" + Q( p.ip ) + ",\"port\":" + std::to_string( p.port ) + ",\"name\":" + Q( p.name ) + ",\"seen\":" + std::to_string( p.lastSeenMs ) + "}"; } return o + "]}";
}
bool VlanStore::FromJson( const std::string &text ) {
	Json j; if ( !ParseJson( text, j ) || j.type != Json::Obj ) return false; nets_.clear(); peers_.clear();
	if ( auto *a = j.get( "networks" ) ) if ( a->type == Json::Arr ) for ( auto &x : a->a ) { if ( x.type != Json::Obj || nets_.size() >= 32 ) continue; SavedNetwork n; n.id = x.str( "id" ); n.name = x.str( "name" ); n.adapterName = x.str( "adapter" ); n.provider = x.str( "provider" ); n.invite = x.str( "invite" );
		n.lastUsedMs = int64_t( x.num( "lastUsed", 0 ) ); if ( auto *g = x.get( "auto" ) ) n.autoReconnect = !( g->type == Json::Bool && !g->b ); std::vector<std::string> sv; if ( auto *s = x.get( "servers" ) ) if ( s->type == Json::Arr ) for ( auto &e : s->a ) if ( e.type == Json::Str ) sv.push_back( e.s );
		std::vector<std::string> good; for ( auto &s : sv ) { std::string er; std::vector<std::string> one; if ( CleanServers( { s }, one, er ) ) good.push_back( one[0] ); } n.servers = good; std::string er; if ( GoodId( n.id ) ) PutNetwork( n, er ); }   // bad entries are skipped, good ones kept
	if ( auto *a = j.get( "peers" ) ) if ( a->type == Json::Arr ) for ( auto &x : a->a ) { if ( x.type != Json::Obj ) continue; RecentPeer p; p.key = Clip( x.str( "key" ), 128 ); p.ip = x.str( "ip" ); p.name = Clip( x.str( "name" ), 64 ); p.port = int( x.num( "port", kDefaultServerPort ) ); p.lastSeenMs = int64_t( x.num( "seen", 0 ) ); uint32_t v; if ( !ParseIPv4Strict( p.ip, v ) ) continue; if ( p.port < 1 || p.port > 65535 ) p.port = kDefaultServerPort; peers_.push_back( p ); if ( peers_.size() >= 64 ) break; }
	std::stable_sort( peers_.begin(), peers_.end(), []( const RecentPeer &a, const RecentPeer &b ) { return a.lastSeenMs > b.lastSeenMs; } ); return true;
}
bool VlanStore::Load() {
	if ( path_.empty() ) return true; std::ifstream f( path_, std::ios::binary ); if ( !f ) return true;   // no file yet is normal
	std::stringstream ss; ss << f.rdbuf(); f.close(); if ( FromJson( ss.str() ) ) return true;
	nets_.clear(); peers_.clear(); std::error_code ec; std::filesystem::rename( path_, path_ + ".bad", ec ); return false;   // keep the unreadable file for inspection, start clean
}
bool VlanStore::Save( std::string &err ) const {
	if ( path_.empty() ) return true; namespace fs = std::filesystem; std::error_code ec; fs::create_directories( fs::path( path_ ).parent_path(), ec ); std::string tmp = path_ + ".tmp";
	{ std::ofstream f( tmp, std::ios::binary | std::ios::trunc ); if ( !f ) { err = "cannot write " + tmp; return false; } f << ToJson(); f.flush(); if ( !f ) { err = "write failed"; return false; } }
	fs::rename( tmp, path_, ec ); if ( ec ) { err = ec.message(); return false; } return true;
}
}

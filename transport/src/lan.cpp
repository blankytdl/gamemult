#include <gl/lan.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef int socklen_t_;
static void CloseSock( int s ) { closesocket( (SOCKET)s ); }
static void EnsureNet() { static WSADATA d; static bool once = ( WSAStartup( MAKEWORD( 2, 2 ), &d ), true ); (void)once; }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef socklen_t socklen_t_;
static void CloseSock( int s ) { close( s ); }
static void EnsureNet() {}
#endif

namespace gl::lan {
static const char kMagic[] = "GLAN"; static const size_t kHeader = 4 + 1 + 32 + 8 + 2, kSig = 64;
long long NowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::system_clock::now().time_since_epoch() ).count(); }
static bool Unhex( const std::string &h, unsigned char *out, size_t n ) { if ( h.size() != 2 * n ) return false; for ( size_t i = 0; i < n; i++ ) { auto v = []( char c ) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }; int a = v( h[2 * i] ), b = v( h[2 * i + 1] ); if ( a < 0 || b < 0 ) return false; out[i] = (unsigned char)( a * 16 + b ); } return true; }

bool Encode( const Identity &id, const std::string &payload, long long nowMs, std::string &packet ) {
	if ( payload.empty() || payload.size() > kMaxPayload ) return false;
	unsigned char pub[32]; if ( !Unhex( id.PublicHex(), pub, 32 ) ) return false;
	std::string b( kMagic, 4 ); b += (char)1; b.append( (const char *)pub, 32 );
	for ( int i = 7; i >= 0; i-- ) b += (char)( ( (unsigned long long)nowMs >> ( 8 * i ) ) & 0xff );
	b += (char)( payload.size() >> 8 ); b += (char)( payload.size() & 0xff ); b += payload;
	std::string sigHex; if ( !id.Sign( b, sigHex ) ) return false; unsigned char sig[64]; if ( !Unhex( sigHex, sig, 64 ) ) return false;
	packet = b; packet.append( (const char *)sig, 64 ); return true;
}
bool Decode( const std::string &p, long long nowMs, std::string &hostHex, std::string &payload, long long &tsMs ) {
	if ( p.size() < kHeader + 1 + kSig || p.size() > kHeader + kMaxPayload + kSig || memcmp( p.data(), kMagic, 4 ) != 0 || p[4] != 1 ) return false;
	size_t n = ( (unsigned char)p[45] << 8 ) | (unsigned char)p[46]; if ( n == 0 || n > kMaxPayload || p.size() != kHeader + n + kSig ) return false;
	std::string pubHex = ToHex( (const unsigned char *)p.data() + 5, 32 ), sigHex = ToHex( (const unsigned char *)p.data() + kHeader + n, kSig );
	if ( !VerifyEd25519( pubHex, p.substr( 0, kHeader + n ), sigHex ) ) return false;
	unsigned long long ts = 0; for ( int i = 0; i < 8; i++ ) ts = ( ts << 8 ) | (unsigned char)p[37 + i];
	long long d = nowMs - (long long)ts; if ( d > kMaxSkewMs || d < -kMaxSkewMs ) return false;
	hostHex = pubHex; payload = p.substr( 47, n ); tsMs = (long long)ts; return true;
}

Announcer::Announcer( const Identity &id, std::function<std::string()> payload, std::vector<std::string> targets, int intervalMs ) : id_( id ), payload_( std::move( payload ) ), targets_( std::move( targets ) ), intervalMs_( intervalMs ) { th_ = std::thread( &Announcer::Loop, this ); }
Announcer::~Announcer() { stop_ = true; if ( th_.joinable() ) th_.join(); }
void Announcer::Loop() {
	EnsureNet(); int s = (int)socket( AF_INET, SOCK_DGRAM, 0 ); if ( s < 0 ) return;
	int on = 1; setsockopt( s, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof( on ) );
	std::vector<sockaddr_in> addrs;
	for ( auto &t : targets_ ) { size_t c = t.rfind( ':' ); if ( c == std::string::npos ) continue; sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons( (unsigned short)atoi( t.substr( c + 1 ).c_str() ) ); if ( inet_pton( AF_INET, t.substr( 0, c ).c_str(), &a.sin_addr ) == 1 ) addrs.push_back( a ); }
	while ( !stop_ ) {
		std::string pkt; if ( Encode( id_, payload_(), NowMs(), pkt ) ) for ( auto &a : addrs ) sendto( s, pkt.data(), (int)pkt.size(), 0, (const sockaddr *)&a, sizeof( a ) );
		for ( int waited = 0; waited < intervalMs_ && !stop_; waited += 50 ) std::this_thread::sleep_for( std::chrono::milliseconds( 50 ) );
	}
	CloseSock( s );
}

Listener::~Listener() { stop_ = true; if ( th_.joinable() ) th_.join(); if ( sock_ >= 0 ) CloseSock( sock_ ); }
bool Listener::Start( int port, int ttlMs, std::string &err ) {
	EnsureNet(); ttlMs_ = ttlMs; sock_ = (int)socket( AF_INET, SOCK_DGRAM, 0 ); if ( sock_ < 0 ) { err = "cannot create socket"; return false; }
	int on = 1; setsockopt( sock_, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof( on ) );
	sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons( (unsigned short)port ); a.sin_addr.s_addr = htonl( INADDR_ANY );
	if ( bind( sock_, (sockaddr *)&a, sizeof( a ) ) != 0 ) { err = "cannot listen on the LAN discovery port"; CloseSock( sock_ ); sock_ = -1; return false; }
	socklen_t_ l = sizeof( a ); getsockname( sock_, (sockaddr *)&a, &l ); port_ = ntohs( a.sin_port );
	ip_mreq m{}; inet_pton( AF_INET, "239.255.77.77", &m.imr_multiaddr ); m.imr_interface.s_addr = htonl( INADDR_ANY ); setsockopt( sock_, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char *)&m, sizeof( m ) );   // best effort
	th_ = std::thread( &Listener::Loop, this ); return true;
}
void Listener::Loop() {
	char buf[2048];
	while ( !stop_ ) {
		fd_set fds; FD_ZERO( &fds ); FD_SET( (unsigned)sock_, &fds ); timeval tv{ 0, 200000 };
		if ( select( sock_ + 1, &fds, nullptr, nullptr, &tv ) <= 0 ) continue;
		sockaddr_in from{}; socklen_t_ fl = sizeof( from ); int n = (int)recvfrom( sock_, buf, sizeof( buf ), 0, (sockaddr *)&from, &fl ); if ( n <= 0 ) continue;
		long long now = NowMs(); std::string host, payload; long long ts;
		if ( !Decode( std::string( buf, n ), now, host, payload, ts ) ) continue;
		char ip[64] = ""; inet_ntop( AF_INET, &from.sin_addr, ip, sizeof( ip ) );
		std::lock_guard<std::mutex> g( mu_ ); auto it = sessions_.find( host );
		if ( it != sessions_.end() && ts <= it->second.tsMs ) continue;      // the timestamp must advance: drops replays
		if ( it == sessions_.end() && sessions_.size() >= 256 ) continue;
		Session s; s.hostHex = host; s.payload = payload; s.from = ip; s.lastSeenMs = now; s.tsMs = ts; sessions_[host] = s;
	}
}
std::vector<Session> Listener::Sessions() {
	std::lock_guard<std::mutex> g( mu_ ); long long now = NowMs(); std::vector<Session> out;
	for ( auto it = sessions_.begin(); it != sessions_.end(); ) { if ( now - it->second.lastSeenMs > ttlMs_ ) it = sessions_.erase( it ); else { out.push_back( it->second ); ++it; } }
	std::sort( out.begin(), out.end(), []( const Session &a, const Session &b ) { return a.lastSeenMs > b.lastSeenMs; } ); return out;
}
}

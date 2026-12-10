#include <gl/http.h>
#include <openssl/rand.h>
#include <chrono>
#include <cstring>
#include <cstdlib>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t; static void closesock( sock_t s ) { closesocket( s ); }
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t; static void closesock( sock_t s ) { close( s ); }
#define INVALID_SOCKET (-1)
#endif

namespace gl {
static bool Wait( sock_t s, bool write, int ms ) { fd_set f; FD_ZERO( &f ); FD_SET( s, &f ); timeval tv{ ms / 1000, ( ms % 1000 ) * 1000 }; return select( (int)s + 1, write ? nullptr : &f, write ? &f : nullptr, nullptr, &tv ) > 0; }

HttpResponse HttpRequest( const std::string &method, const std::string &host, int port, const std::string &path, const std::string &body,
	const std::map<std::string, std::string> &headers, int timeoutMs ) {
	HttpResponse r;
#ifdef _WIN32
	static bool wsa = [] { WSADATA d; return WSAStartup( MAKEWORD( 2, 2 ), &d ) == 0; }(); (void)wsa;
#endif
	addrinfo hints{}, *res = nullptr; hints.ai_socktype = SOCK_STREAM; hints.ai_family = AF_UNSPEC;
	if ( getaddrinfo( host.c_str(), std::to_string( port ).c_str(), &hints, &res ) != 0 || !res ) { r.error = "resolve failed"; return r; }
	sock_t s = INVALID_SOCKET;
	for ( addrinfo *a = res; a; a = a->ai_next ) {
		s = socket( a->ai_family, a->ai_socktype, a->ai_protocol ); if ( s == INVALID_SOCKET ) continue;
#ifndef _WIN32
		fcntl( s, F_SETFL, fcntl( s, F_GETFL, 0 ) | O_NONBLOCK );
#else
		u_long nb = 1; ioctlsocket( s, FIONBIO, &nb );
#endif
		int c = connect( s, a->ai_addr, (int)a->ai_addrlen );
		if ( c == 0 || Wait( s, true, timeoutMs ) ) {
			int err = 0; socklen_t el = sizeof(err); getsockopt( s, SOL_SOCKET, SO_ERROR, (char *)&err, &el );
			if ( err == 0 ) break;
		}
		closesock( s ); s = INVALID_SOCKET;
	}
	freeaddrinfo( res );
	if ( s == INVALID_SOCKET ) { r.error = "connect failed/timeout"; return r; }
	int one = 1; setsockopt( s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one) );
	std::string req = method + " " + path + " HTTP/1.1\r\nHost: " + host + ":" + std::to_string( port ) + "\r\nConnection: close\r\nContent-Length: " + std::to_string( body.size() ) + "\r\n";
	for ( auto &h : headers ) req += h.first + ": " + h.second + "\r\n";
	req += "\r\n" + body;
	size_t sent = 0; auto t0 = std::chrono::steady_clock::now();
	auto left = [&] { return timeoutMs - (int)std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count(); };
	while ( sent < req.size() ) { if ( left() <= 0 || !Wait( s, true, left() ) ) { r.error = "send timeout"; closesock( s ); return r; } int n = send( s, req.data() + sent, (int)( req.size() - sent ), 0 ); if ( n <= 0 ) { r.error = "send failed"; closesock( s ); return r; } sent += n; }
	std::string raw; char buf[8192];
	for ( ;; ) {
		if ( raw.size() > ( 2 << 20 ) ) { r.error = "response too large"; break; }
		if ( left() <= 0 ) { r.error = "read timeout"; break; }
		if ( !Wait( s, false, left() ) ) { r.error = "read timeout"; break; }
		int n = recv( s, buf, sizeof(buf), 0 ); if ( n <= 0 ) break; raw.append( buf, n );
	}
	closesock( s );
	size_t he = raw.find( "\r\n\r\n" ); if ( he == std::string::npos ) { if ( r.error.empty() ) r.error = "bad response"; return r; }
	r.error.clear();
	std::string head = raw.substr( 0, he ), b = raw.substr( he + 4 );
	if ( head.size() < 12 || head.compare( 0, 5, "HTTP/" ) ) { r.error = "bad status line"; return r; }
	r.status = atoi( head.c_str() + head.find( ' ' ) + 1 );
	std::string lh = head; for ( auto &c : lh ) c = (char)tolower( (unsigned char)c );
	{ size_t d = lh.find( "\r\ndate:" ); if ( d != std::string::npos ) { size_t st = d + 7, en = head.find( "\r\n", st ); std::string v = head.substr( st, en == std::string::npos ? std::string::npos : en - st ); size_t a = v.find_first_not_of( " \t" ); r.date = a == std::string::npos ? "" : v.substr( a ); } }
	if ( lh.find( "transfer-encoding: chunked" ) != std::string::npos ) {
		std::string out; size_t p = 0;
		while ( p < b.size() ) { size_t e = b.find( "\r\n", p ); if ( e == std::string::npos ) break; size_t n = strtoul( b.substr( p, e - p ).c_str(), nullptr, 16 ); p = e + 2; if ( n == 0 || p + n > b.size() ) break; out.append( b, p, n ); p += n + 2; }
		r.body = out;
	} else r.body = b;
	return r;
}

bool ParseHttpDate( const std::string &s, long long &epochMs ) {
	char wd[8] = { 0 }, mon[8] = { 0 }, tz[8] = { 0 }; int d = 0, y = 0, hh = 0, mm = 0, ss = 0;
	if ( s.size() > 40 || sscanf( s.c_str(), "%3s, %d %3s %d %d:%d:%d %3s", wd, &d, mon, &y, &hh, &mm, &ss, tz ) != 8 || strcmp( tz, "GMT" ) != 0 ) return false;
	static const char *M[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" }; int m = 0; for ( int i = 0; i < 12; ++i ) if ( strcmp( mon, M[i] ) == 0 ) m = i + 1;
	if ( !m || d < 1 || d > 31 || y < 1970 || y > 2200 || hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss > 60 ) return false;
	// days from civil (Howard Hinnant): proleptic Gregorian, no timegm() so it behaves the same on every platform
	int yy = y - ( m <= 2 ); long long era = ( yy >= 0 ? yy : yy - 399 ) / 400; long long yoe = yy - era * 400; long long doy = ( 153 * ( m + ( m > 2 ? -3 : 9 ) ) + 2 ) / 5 + d - 1; long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy; long long days = era * 146097 + doe - 719468;
	epochMs = ( ( days * 24 + hh ) * 60 + mm ) * 60000LL + (long long)ss * 1000LL; return true;
}
bool CanBindUdp( const std::string &ip, int port ) {
#ifdef _WIN32
	WSADATA w; WSAStartup( MAKEWORD( 2, 2 ), &w );   // reference counted: safe next to the service's own use
#endif
	in_addr a{}; if ( port < 0 || port > 65535 || inet_pton( AF_INET, ip.c_str(), &a ) != 1 ) return false;
	sock_t s = socket( AF_INET, SOCK_DGRAM, 0 ); if ( s == (sock_t)INVALID_SOCKET ) return false;
	sockaddr_in sa{}; sa.sin_family = AF_INET; sa.sin_addr = a; sa.sin_port = htons( (unsigned short)port ); bool ok = bind( s, (sockaddr *)&sa, sizeof sa ) == 0; closesock( s ); return ok;
}

HttpResponse SignedRequest( const Identity &id, const std::string &method, const std::string &host, int port, const std::string &path, const std::string &body, int timeoutMs ) {
	long long ts = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::system_clock::now().time_since_epoch() ).count();
	unsigned char nb[12]; RAND_bytes( nb, sizeof(nb) ); std::string nonce = ToHex( nb, sizeof(nb) );
	std::string payload = method + "\n" + path + "\n" + std::to_string( ts ) + "\n" + nonce + "\n" + Sha256Hex( body ), sig;
	HttpResponse r; if ( !id.Sign( payload, sig ) ) { r.error = "sign failed"; return r; }
	return HttpRequest( method, host, port, path, body, { { "X-GL-Pub", id.PublicHex() }, { "X-GL-Nonce", nonce }, { "X-GL-Ts", std::to_string( ts ) }, { "X-GL-Sig", sig }, { "Content-Type", "application/json" } }, timeoutMs );
}
}

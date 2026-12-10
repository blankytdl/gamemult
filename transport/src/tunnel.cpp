#include <gl/tunnel.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <chrono>
#include <cstring>
#include <vector>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef int socklen_t_;
#define CLOSESOCK closesocket
static void EnsureNet() { static WSADATA d; static bool once = ( WSAStartup( MAKEWORD( 2, 2 ), &d ), true ); (void)once; }
static void SetNonBlocking( int s, bool nb ) { u_long m = nb ? 1 : 0; ioctlsocket( (SOCKET)s, FIONBIO, &m ); }
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef socklen_t socklen_t_;
#define CLOSESOCK close
static void EnsureNet() {}
static void SetNonBlocking( int s, bool nb ) { int f = fcntl( s, F_GETFL, 0 ); fcntl( s, F_SETFL, nb ? ( f | O_NONBLOCK ) : ( f & ~O_NONBLOCK ) ); }
#endif

namespace gl {
static bool Resolve( const std::string &host, int port, sockaddr_in &out ) {
	addrinfo hints{}, *res = nullptr; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM; if ( getaddrinfo( host.c_str(), std::to_string( port ).c_str(), &hints, &res ) != 0 || !res ) return false;
	memcpy( &out, res->ai_addr, sizeof( out ) ); freeaddrinfo( res ); return true;
}
static bool WaitFd( int fd, bool write, int ms ) { fd_set s; FD_ZERO( &s ); FD_SET( (unsigned)fd, &s ); timeval tv{ ms / 1000, ( ms % 1000 ) * 1000 }; return select( fd + 1, write ? nullptr : &s, write ? &s : nullptr, nullptr, &tv ) > 0; }

bool UdpReachable( const std::string &host, int port, int totalMs ) {
	EnsureNet(); sockaddr_in a; if ( !Resolve( host, port, a ) ) return false;
	int s = (int)socket( AF_INET, SOCK_DGRAM, 0 ); if ( s < 0 ) return false;
	unsigned char req[20] = { 0, 1, 0, 0, 0x21, 0x12, 0xA4, 0x42 }; RAND_bytes( req + 8, 12 ); bool ok = false;
	auto t0 = std::chrono::steady_clock::now(); auto elapsed = [&] { return (int)std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count(); };
	for ( int attempt = 0; attempt < 3 && !ok && elapsed() < totalMs; attempt++ ) {
		sendto( s, (const char *)req, 20, 0, (sockaddr *)&a, sizeof( a ) );
		int until = std::min( totalMs, ( attempt + 1 ) * totalMs / 3 );
		while ( !ok && elapsed() < until ) {
			if ( !WaitFd( s, false, std::max( 1, until - elapsed() ) ) ) break;
			unsigned char r[512]; int n = (int)recv( s, (char *)r, sizeof( r ), 0 );
			if ( n >= 20 && r[0] == 0x01 && r[1] == 0x01 && memcmp( r + 8, req + 8, 12 ) == 0 ) ok = true;   // Binding success with our transaction id
		}
	}
	CLOSESOCK( s ); return ok;
}

struct UdpTlsTunnel::Impl {
	int udp = -1, tcp = -1; SSL_CTX *ctx = nullptr; SSL *ssl = nullptr; EVP_PKEY *ca = nullptr; sockaddr_in gns{}; in_addr localAddr{}; bool haveGns = false; std::vector<unsigned char> rx;
	void CloseConn() { if ( ssl ) { SSL_free( ssl ); ssl = nullptr; } if ( tcp >= 0 ) { CLOSESOCK( tcp ); tcp = -1; } rx.clear(); }
};

// Accept the server certificate only if the pinned CA key signed it and it is currently valid (names and the OS store are irrelevant).
static int CertVerify( X509_STORE_CTX *sc, void *arg ) {
	EVP_PKEY *ca = (EVP_PKEY *)arg; X509 *leaf = X509_STORE_CTX_get0_cert( sc ); if ( !leaf || !ca ) return 0;
	if ( X509_verify( leaf, ca ) != 1 ) { X509_STORE_CTX_set_error( sc, X509_V_ERR_CERT_SIGNATURE_FAILURE ); return 0; }
	if ( X509_cmp_current_time( X509_get0_notBefore( leaf ) ) > 0 || X509_cmp_current_time( X509_get0_notAfter( leaf ) ) < 0 ) { X509_STORE_CTX_set_error( sc, X509_V_ERR_CERT_HAS_EXPIRED ); return 0; }
	return 1;
}
static bool UnhexN( const std::string &h, unsigned char *out, size_t n ) { if ( h.size() != 2 * n ) return false; for ( size_t i = 0; i < n; i++ ) { auto v = []( char c ) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }; int a = v( h[2 * i] ), b = v( h[2 * i + 1] ); if ( a < 0 || b < 0 ) return false; out[i] = (unsigned char)( a * 16 + b ); } return true; }

UdpTlsTunnel::UdpTlsTunnel() = default;
UdpTlsTunnel::~UdpTlsTunnel() {
	stop_ = true; if ( th_.joinable() ) th_.join();
	if ( p_ ) { p_->CloseConn(); if ( p_->udp >= 0 ) CLOSESOCK( p_->udp ); if ( p_->ctx ) SSL_CTX_free( p_->ctx ); if ( p_->ca ) EVP_PKEY_free( p_->ca ); }
}

bool UdpTlsTunnel::Connect( std::string &err ) {
	Impl &p = *p_; p.CloseConn(); sockaddr_in a; if ( !Resolve( host_, port_, a ) ) { err = "cannot resolve " + host_; return false; }
	p.tcp = (int)socket( AF_INET, SOCK_STREAM, 0 ); if ( p.tcp < 0 ) { err = "cannot create socket"; return false; }
	int one = 1; setsockopt( p.tcp, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof( one ) );
	SetNonBlocking( p.tcp, true ); int r = connect( p.tcp, (sockaddr *)&a, sizeof( a ) );
	if ( r != 0 ) { if ( !WaitFd( p.tcp, true, 5000 ) ) { err = "timed out connecting to the relay"; p.CloseConn(); return false; } int e = 0; socklen_t_ l = sizeof( e ); getsockopt( p.tcp, SOL_SOCKET, SO_ERROR, (char *)&e, &l ); if ( e ) { err = "relay refused the connection"; p.CloseConn(); return false; } }
	p.ssl = SSL_new( p.ctx ); SSL_set_fd( p.ssl, p.tcp ); SSL_set_tlsext_host_name( p.ssl, "gamelink-relay" );
	auto t0 = std::chrono::steady_clock::now();
	for ( ;; ) {
		int rc = SSL_connect( p.ssl ); if ( rc == 1 ) break; int e = SSL_get_error( p.ssl, rc );
		if ( ( e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE ) || std::chrono::steady_clock::now() - t0 > std::chrono::seconds( 8 ) ) {
			bool certFail = false; for ( unsigned long ee; ( ee = ERR_get_error() ) != 0; ) if ( ERR_GET_REASON( ee ) == SSL_R_CERTIFICATE_VERIFY_FAILED ) certFail = true;
			err = certFail ? "the relay's certificate is not signed by this server's CA" : "TLS handshake with the relay failed"; p.CloseConn(); return false; }
		WaitFd( p.tcp, e == SSL_ERROR_WANT_WRITE, 200 );
	}
	return true;
}

bool UdpTlsTunnel::Start( const std::string &host, int port, const std::string &caPubHex, std::string &err ) {
	EnsureNet(); host_ = host; port_ = port; caPub_ = caPubHex; p_ = std::make_unique<Impl>();
	unsigned char pub[32]; if ( !UnhexN( caPubHex, pub, 32 ) ) { err = "bad CA key"; return false; }
	p_->ca = EVP_PKEY_new_raw_public_key( EVP_PKEY_ED25519, nullptr, pub, 32 ); if ( !p_->ca ) { err = "bad CA key"; return false; }
	p_->ctx = SSL_CTX_new( TLS_client_method() ); SSL_CTX_set_min_proto_version( p_->ctx, TLS1_2_VERSION ); SSL_CTX_set_verify( p_->ctx, SSL_VERIFY_PEER, nullptr ); SSL_CTX_set_cert_verify_callback( p_->ctx, CertVerify, p_->ca );
	// GameNetworkingSockets ignores loopback TURN candidates. Reuse the local interface selected by
	// the successful TLS route, so GNS can reach this local UDP-to-TLS bridge as a normal relay.
	if ( !Connect( err ) ) return false;
	sockaddr_in route{}; socklen_t_ routeLen = sizeof( route );
	if ( getsockname( p_->tcp, (sockaddr *)&route, &routeLen ) != 0 ) { err = "cannot determine the local address for the TCP relay"; return false; }
	const unsigned localHost = ntohl( route.sin_addr.s_addr );
	if ( route.sin_addr.s_addr == htonl( INADDR_ANY ) || ( localHost >> 24 ) == 127 ) { err = "the TCP relay route selected a loopback address; GameNetworkingSockets cannot use it as a TURN candidate"; return false; }
	char ip[INET_ADDRSTRLEN] = {};
	if ( !inet_ntop( AF_INET, &route.sin_addr, ip, sizeof( ip ) ) ) { err = "cannot format the local TCP relay address"; return false; }
	localIP_ = ip; p_->localAddr = route.sin_addr;
	p_->udp = (int)socket( AF_INET, SOCK_DGRAM, 0 ); if ( p_->udp < 0 ) { err = "cannot create socket"; return false; }
	sockaddr_in la{}; la.sin_family = AF_INET; la.sin_port = 0; la.sin_addr = route.sin_addr;
	if ( bind( p_->udp, (sockaddr *)&la, sizeof( la ) ) != 0 ) { err = "cannot bind the local tunnel port to " + localIP_; return false; }
	socklen_t_ l = sizeof( la ); if ( getsockname( p_->udp, (sockaddr *)&la, &l ) != 0 ) { err = "cannot query the local tunnel port"; return false; }
	localPort_ = ntohs( la.sin_port );
	connected_ = true; th_ = std::thread( &UdpTlsTunnel::Loop, this ); return true;
}

void UdpTlsTunnel::Loop() {
	Impl &p = *p_; unsigned char buf[4096 + 2]; auto lastSend = std::chrono::steady_clock::now(); auto retryAt = std::chrono::steady_clock::now(); int backoffMs = 500;
	auto sendFrame = [&]( const unsigned char *d, int n ) {
		if ( !p.ssl ) return false; std::vector<unsigned char> f( 2 + n ); f[0] = (unsigned char)( n >> 8 ); f[1] = (unsigned char)n; if ( n ) memcpy( f.data() + 2, d, n );
		size_t off = 0; auto t0 = std::chrono::steady_clock::now();
		while ( off < f.size() ) { int rc = SSL_write( p.ssl, f.data() + off, (int)( f.size() - off ) ); if ( rc > 0 ) { off += rc; continue; } int e = SSL_get_error( p.ssl, rc );
			if ( ( e != SSL_ERROR_WANT_WRITE && e != SSL_ERROR_WANT_READ ) || std::chrono::steady_clock::now() - t0 > std::chrono::seconds( 3 ) ) return false; WaitFd( p.tcp, e == SSL_ERROR_WANT_WRITE, 100 ); }
		lastSend = std::chrono::steady_clock::now(); return true;
	};
	while ( !stop_ ) {
		auto now = std::chrono::steady_clock::now();
		if ( !p.ssl ) {   // dropped: reconnect with backoff; datagrams meanwhile are discarded (GNS retransmits)
			connected_ = false; unsigned char junk[2048]; while ( WaitFd( p.udp, false, 0 ) ) recv( p.udp, (char *)junk, sizeof( junk ), 0 );
			if ( now >= retryAt ) { std::string e; if ( Connect( e ) ) { connected_ = true; backoffMs = 500; } else { retryAt = now + std::chrono::milliseconds( backoffMs ); backoffMs = std::min( backoffMs * 2, 10000 ); } }
			else std::this_thread::sleep_for( std::chrono::milliseconds( 50 ) );
			continue;
		}
		fd_set rs; FD_ZERO( &rs ); FD_SET( (unsigned)p.udp, &rs ); FD_SET( (unsigned)p.tcp, &rs ); timeval tv{ 0, SSL_pending( p.ssl ) ? 0 : 100000 };
		if ( select( std::max( p.udp, p.tcp ) + 1, &rs, nullptr, nullptr, &tv ) < 0 ) continue;
		if ( FD_ISSET( p.udp, &rs ) ) {   // GameNetworkingSockets -> relay
			sockaddr_in from{}; socklen_t_ fl = sizeof( from ); int n = (int)recvfrom( p.udp, (char *)buf, 4096, 0, (sockaddr *)&from, &fl );
			if ( n > 0 && from.sin_addr.s_addr == p.localAddr.s_addr ) { p.gns = from; p.haveGns = true; if ( sendFrame( buf, n ) ) out_++; else { p.CloseConn(); continue; } }   // only this machine may use the local relay bridge
		}
		if ( p.ssl && ( FD_ISSET( p.tcp, &rs ) || SSL_pending( p.ssl ) ) ) {   // relay -> GameNetworkingSockets
			for ( ;; ) {
				unsigned char tmp[4096]; int rc = SSL_read( p.ssl, tmp, sizeof( tmp ) );
				if ( rc > 0 ) { p.rx.insert( p.rx.end(), tmp, tmp + rc ); if ( p.rx.size() > 4 * 4098 ) { p.CloseConn(); break; } }
				else { int e = SSL_get_error( p.ssl, rc ); if ( e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE ) p.CloseConn(); break; }
				if ( !SSL_pending( p.ssl ) ) break;
			}
			while ( p.ssl && p.rx.size() >= 2 ) {
				size_t n = ( (size_t)p.rx[0] << 8 ) | p.rx[1]; if ( n > 4096 ) { p.CloseConn(); break; } if ( p.rx.size() < 2 + n ) break;
				if ( n && p.haveGns ) { sendto( p.udp, (const char *)p.rx.data() + 2, (int)n, 0, (sockaddr *)&p.gns, sizeof( p.gns ) ); in_++; }
				p.rx.erase( p.rx.begin(), p.rx.begin() + 2 + n );
			}
		}
		if ( p.ssl && std::chrono::steady_clock::now() - lastSend > std::chrono::seconds( 25 ) && !sendFrame( nullptr, 0 ) ) p.CloseConn();   // keep-alive so NATs and the server's idle timer stay quiet
	}
}
}

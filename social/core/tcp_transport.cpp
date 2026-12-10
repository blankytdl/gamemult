#include "tcp_transport.h"
#include <chrono>
#include <cerrno>
#include <cstring>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t; static const sock_t kBad = INVALID_SOCKET; static void CloseSock( sock_t s ) { closesocket( s ); } static void NonBlock( sock_t s ) { u_long one = 1; ioctlsocket( s, FIONBIO, &one ); }
static bool WouldBlock() { int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; } typedef int slen_t;
struct WsaInit { WsaInit() { WSADATA d; WSAStartup( MAKEWORD( 2, 2 ), &d ); } } g_wsaInit;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t; static const sock_t kBad = -1; static void CloseSock( sock_t s ) { close( s ); } static void NonBlock( sock_t s ) { fcntl( s, F_SETFL, fcntl( s, F_GETFL, 0 ) | O_NONBLOCK ); }
static bool WouldBlock() { return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS || errno == EINTR; } typedef size_t slen_t;
#endif
namespace gl::social::core {
struct TcpTransport::Conn { sock_t fd = kBad; bool outgoing = false, connecting = false; std::string out; int64_t started = 0; };
static int64_t NowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now().time_since_epoch() ).count(); }
static constexpr size_t kMaxOut = 64u << 20;
TcpTransport::TcpTransport() {
#ifndef _WIN32
	int p[2]; if ( pipe( p ) == 0 ) { wakeR_ = p[0]; wakeW_ = p[1]; NonBlock( p[0] ); NonBlock( p[1] ); }
#endif
}
TcpTransport::~TcpTransport() { Stop(); StopListening();
#ifndef _WIN32
	if ( wakeR_ >= 0 ) close( wakeR_ ); if ( wakeW_ >= 0 ) close( wakeW_ );
#endif
}
static int LastSockErr() {
#ifdef _WIN32
	return WSAGetLastError();
#else
	return errno;
#endif
}
static ListenStatus ClassifyListenErr( int e ) {
#ifdef _WIN32
	if ( e == WSAEADDRNOTAVAIL ) return ListenStatus::AddressNotAvailable; if ( e == WSAEADDRINUSE ) return ListenStatus::PortInUse; if ( e == WSAEACCES ) return ListenStatus::AccessDenied;
#else
	if ( e == EADDRNOTAVAIL ) return ListenStatus::AddressNotAvailable; if ( e == EADDRINUSE ) return ListenStatus::PortInUse; if ( e == EACCES ) return ListenStatus::AccessDenied;
#endif
	return ListenStatus::Other;
}
ListenResult TcpTransport::ListenEx( const std::string &ip, int port ) {
	ListenResult r; sock_t s = socket( AF_INET, SOCK_STREAM, 0 ); if ( s == kBad ) { r.osError = LastSockErr(); r.message = "could not create a socket (error " + std::to_string( r.osError ) + ")"; return r; }
	int one = 1;
#ifdef _WIN32
	setsockopt( s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&one, sizeof( one ) );   // Windows SO_REUSEADDR would let a second process share the port: an occupied port could never be detected
#else
	setsockopt( s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof( one ) );
#endif
	sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons( uint16_t( port ) ); if ( inet_pton( AF_INET, ip.c_str(), &a.sin_addr ) != 1 ) { CloseSock( s ); r.status = ListenStatus::BadAddress; r.message = "\"" + ip + "\" is not a valid IPv4 address"; return r; }
	bool bound = bind( s, (sockaddr *)&a, sizeof( a ) ) == 0; int e = bound ? 0 : LastSockErr(); if ( bound && listen( s, 32 ) != 0 ) { bound = false; e = LastSockErr(); }
	if ( !bound ) {
		CloseSock( s ); r.osError = e; r.status = ClassifyListenErr( e ); std::string code = " (error " + std::to_string( e ) + ")";
		switch ( r.status ) {
		case ListenStatus::AddressNotAvailable: r.message = "the address " + ip + " is not assigned to a network adapter on this PC" + code; break;
		case ListenStatus::PortInUse: r.message = "port " + std::to_string( port ) + " on " + ip + " is already used by another program" + code; break;
		case ListenStatus::AccessDenied: r.message = "Windows or a security program refused access to port " + std::to_string( port ) + " on " + ip + code; break;
		default: r.message = "could not listen on " + ip + ":" + std::to_string( port ) + code; }
		return r;
	}
	socklen_t l = sizeof( a ); getsockname( s, (sockaddr *)&a, &l ); NonBlock( s );
	std::lock_guard<std::mutex> g( mu_ ); if ( listen_ != -1 ) CloseSock( (sock_t)listen_ ); listen_ = (intptr_t)s; port_ = ntohs( a.sin_port ); Wake(); r.status = ListenStatus::Ok; return r;
}
bool TcpTransport::Listen( const std::string &ip, int port, std::string &err ) { ListenResult r = ListenEx( ip, port ); if ( !r.ok() ) err = r.message; return r.ok(); }
void TcpTransport::StopListening() { std::lock_guard<std::mutex> g( mu_ ); if ( listen_ != -1 ) { CloseSock( (sock_t)listen_ ); listen_ = -1; } Wake(); }
void TcpTransport::Start( Node *n ) { node_ = n; if ( run_.exchange( true ) ) return; th_ = std::thread( [this] { Loop(); } ); }
void TcpTransport::Stop() { if ( !run_.exchange( false ) ) return; Wake(); if ( th_.joinable() ) th_.join(); std::lock_guard<std::mutex> g( mu_ ); for ( auto &kv : conns_ ) CloseSock( kv.second->fd ); conns_.clear(); }
void TcpTransport::Wake() {
#ifndef _WIN32
	if ( wakeW_ >= 0 ) { char c = 1; (void)!write( wakeW_, &c, 1 ); }
#endif
}
int TcpTransport::Connect( const std::string &addr ) {
	size_t c = addr.rfind( ':' ); if ( c == std::string::npos ) return 0; int port = atoi( addr.c_str() + c + 1 ); if ( port < 1 || port > 65535 ) return 0;
	sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons( uint16_t( port ) ); if ( inet_pton( AF_INET, addr.substr( 0, c ).c_str(), &a.sin_addr ) != 1 ) return 0;
	sock_t s = socket( AF_INET, SOCK_STREAM, 0 ); if ( s == kBad ) return 0; NonBlock( s ); int one = 1; setsockopt( s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof( one ) );
	int r = connect( s, (sockaddr *)&a, sizeof( a ) ); if ( r != 0 && !WouldBlock() ) { CloseSock( s ); return 0; }
	auto cn = std::make_unique<Conn>(); cn->fd = s; cn->outgoing = true; cn->connecting = true; cn->started = NowMs(); std::lock_guard<std::mutex> g( mu_ ); int id = next_++; conns_[id] = std::move( cn ); Wake(); return id;
}
void TcpTransport::Send( int link, const std::string &b ) { { std::lock_guard<std::mutex> g( mu_ ); auto it = conns_.find( link ); if ( it == conns_.end() ) return; if ( it->second->out.size() + b.size() > kMaxOut ) return; it->second->out += b; } Wake(); }
void TcpTransport::Close( int link ) { std::lock_guard<std::mutex> g( mu_ ); auto it = conns_.find( link ); if ( it == conns_.end() ) return; CloseSock( it->second->fd ); conns_.erase( it ); }
void TcpTransport::Loop() {
	std::string rbuf( 64 * 1024, '\0' );
	while ( run_ ) {
		intptr_t lsock = -1; std::vector<Ev> evs; fd_set rf, wf; FD_ZERO( &rf ); FD_ZERO( &wf ); sock_t maxfd = 0; std::vector<std::pair<int, sock_t>> snapshot;
		{ std::lock_guard<std::mutex> g( mu_ );
			lsock = listen_; if ( lsock != -1 ) { FD_SET( (sock_t)lsock, &rf ); maxfd = std::max<sock_t>( maxfd, (sock_t)lsock ); }
#ifndef _WIN32
			if ( wakeR_ >= 0 ) { FD_SET( wakeR_, &rf ); maxfd = std::max<sock_t>( maxfd, wakeR_ ); }
#endif
			int64_t now = NowMs();
			for ( auto it = conns_.begin(); it != conns_.end(); ) { Conn &c = *it->second; if ( c.connecting && now - c.started > 5000 ) { CloseSock( c.fd ); evs.push_back( { 2, it->first, false, "" } ); it = conns_.erase( it ); continue; }
				FD_SET( c.fd, &rf ); if ( c.connecting || !c.out.empty() ) FD_SET( c.fd, &wf ); maxfd = std::max<sock_t>( maxfd, c.fd ); snapshot.push_back( { it->first, c.fd } ); ++it; } }
		for ( auto &e : evs ) if ( node_ ) node_->OnLinkClosed( e.link );
		timeval tv{ 0, 50000 }; int n = select( int( maxfd ) + 1, &rf, &wf, nullptr, &tv ); if ( n <= 0 || !run_ ) continue; evs.clear();
#ifndef _WIN32
		if ( wakeR_ >= 0 && FD_ISSET( wakeR_, &rf ) ) { char tmp[64]; while ( read( wakeR_, tmp, sizeof( tmp ) ) > 0 ) {} }
#endif
		if ( lsock != -1 && FD_ISSET( (sock_t)lsock, &rf ) ) {
			for ( ;; ) { { std::lock_guard<std::mutex> g( mu_ ); if ( listen_ != lsock ) break; } sock_t s = accept( (sock_t)lsock, nullptr, nullptr ); if ( s == kBad ) break; NonBlock( s ); int one = 1; setsockopt( s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof( one ) );
				auto cn = std::make_unique<Conn>(); cn->fd = s; std::lock_guard<std::mutex> g( mu_ ); int id = next_++; conns_[id] = std::move( cn ); evs.push_back( { 0, id, false, "" } ); }
		}
		for ( auto &sn : snapshot ) {
			int id = sn.first; sock_t fd = sn.second; bool closed = false;
			{ std::lock_guard<std::mutex> g( mu_ ); auto it = conns_.find( id ); if ( it == conns_.end() || it->second->fd != fd ) continue; Conn &c = *it->second;
				if ( c.connecting && FD_ISSET( fd, &wf ) ) { int err = 0; socklen_t l = sizeof( err ); getsockopt( fd, SOL_SOCKET, SO_ERROR, (char *)&err, &l ); if ( err ) closed = true; else { c.connecting = false; evs.push_back( { 0, id, true, "" } ); } }
				if ( !closed && !c.connecting && FD_ISSET( fd, &wf ) && !c.out.empty() ) { int w = int( send( fd, c.out.data(), (slen_t)c.out.size(), 0 ) ); if ( w > 0 ) c.out.erase( 0, size_t( w ) ); else if ( w < 0 && !WouldBlock() ) closed = true; }
				if ( !closed && !c.connecting && FD_ISSET( fd, &rf ) ) { int r = int( recv( fd, &rbuf[0], (slen_t)rbuf.size(), 0 ) ); if ( r > 0 ) evs.push_back( { 1, id, false, rbuf.substr( 0, size_t( r ) ) } ); else if ( r == 0 || !WouldBlock() ) closed = true; }
				if ( closed ) { CloseSock( fd ); conns_.erase( it ); evs.push_back( { 2, id, false, "" } ); } }
		}
		for ( auto &e : evs ) { if ( !node_ ) break; if ( e.kind == 0 ) node_->OnLinkOpen( e.link, e.outgoing ); else if ( e.kind == 1 ) node_->OnBytes( e.link, e.data.data(), e.data.size() ); else node_->OnLinkClosed( e.link ); }
	}
}
}

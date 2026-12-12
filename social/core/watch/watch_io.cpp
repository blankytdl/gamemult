#include "watch_io.h"
#include <chrono>
#include <cstring>
#include <random>
#include <sys/stat.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif
namespace gl::social::core::watch {
namespace {
#ifdef _WIN32
struct WsaInit { WsaInit() { WSADATA d; WSAStartup( MAKEWORD( 2, 2 ), &d ); } };
void EnsureWsa() { static WsaInit w; }
std::wstring Wide( const std::string &s ) { if ( s.empty() ) return {}; int n = MultiByteToWideChar( CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0 ); std::wstring w( n, L'\0' ); MultiByteToWideChar( CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n ); return w; }
#else
void EnsureWsa() {}
#endif
std::string RandHex( int bytes ) { std::random_device rd; std::string o; char b[3]; for ( int i = 0; i < bytes; i++ ) { snprintf( b, sizeof b, "%02x", (unsigned)( rd() & 0xff ) ); o += b; } return o; }
#ifdef _WIN32
using sock_t = SOCKET;
#else
using sock_t = int;
#endif
void SetNoDelay( intptr_t s ) { int one = 1; setsockopt( (sock_t)s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one ); }
void SetTimeouts( intptr_t s, int sendMs ) {
#ifdef _WIN32
	DWORD t = sendMs; setsockopt( (SOCKET)s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&t, sizeof t );
#else
	timeval tv{ sendMs / 1000, ( sendMs % 1000 ) * 1000 }; setsockopt( (sock_t)s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv );
#endif
}
}
std::shared_ptr<LineSocket> LineSocket::FromHandle( intptr_t handle, bool pipe, const std::string &peer ) { std::shared_ptr<LineSocket> s( new LineSocket ); s->h_ = handle; s->pipe_ = pipe; s->peer_ = peer; s->open_ = true; return s; }
LineSocket::~LineSocket() { asked_ = true; Close(); if ( th_.joinable() ) { if ( th_.get_id() == std::this_thread::get_id() ) th_.detach(); else th_.join(); } }
std::shared_ptr<LineSocket> LineSocket::ConnectTcp( const std::string &host, int port, int timeoutMs, std::string &err ) {
	EnsureWsa(); addrinfo hints{}, *res = nullptr; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM; if ( getaddrinfo( host.c_str(), std::to_string( port ).c_str(), &hints, &res ) != 0 || !res ) { err = "cannot resolve " + host; return nullptr; }
#ifdef _WIN32
	SOCKET s = socket( res->ai_family, res->ai_socktype, res->ai_protocol ); if ( s == INVALID_SOCKET ) { freeaddrinfo( res ); err = "socket failed"; return nullptr; }
	u_long nb = 1; ioctlsocket( s, FIONBIO, &nb ); int rc = connect( s, res->ai_addr, (int)res->ai_addrlen ); freeaddrinfo( res );
	if ( rc != 0 && WSAGetLastError() != WSAEWOULDBLOCK ) { closesocket( s ); err = "connection failed"; return nullptr; }
	fd_set w, e; FD_ZERO( &w ); FD_ZERO( &e ); FD_SET( s, &w ); FD_SET( s, &e ); timeval tv{ timeoutMs / 1000, ( timeoutMs % 1000 ) * 1000 };
	if ( select( 0, nullptr, &w, &e, &tv ) <= 0 || FD_ISSET( s, &e ) ) { closesocket( s ); err = "connection timed out"; return nullptr; } nb = 0; ioctlsocket( s, FIONBIO, &nb ); SetNoDelay( (intptr_t)s ); SetTimeouts( (intptr_t)s, 3000 );
	return FromHandle( (intptr_t)s, false, host + ":" + std::to_string( port ) );
#else
	int s = socket( res->ai_family, res->ai_socktype, res->ai_protocol ); if ( s < 0 ) { freeaddrinfo( res ); err = "socket failed"; return nullptr; }
	fcntl( s, F_SETFL, fcntl( s, F_GETFL, 0 ) | O_NONBLOCK ); int rc = connect( s, res->ai_addr, res->ai_addrlen ); freeaddrinfo( res );
	if ( rc != 0 && errno != EINPROGRESS ) { close( s ); err = "connection failed"; return nullptr; }
	pollfd p{ s, POLLOUT, 0 }; if ( poll( &p, 1, timeoutMs ) <= 0 ) { close( s ); err = "connection timed out"; return nullptr; } int soerr = 0; socklen_t sl = sizeof soerr; getsockopt( s, SOL_SOCKET, SO_ERROR, &soerr, &sl ); if ( soerr ) { close( s ); err = "connection refused"; return nullptr; }
	fcntl( s, F_SETFL, fcntl( s, F_GETFL, 0 ) & ~O_NONBLOCK ); SetNoDelay( s ); SetTimeouts( s, 3000 ); signal( SIGPIPE, SIG_IGN ); return FromHandle( s, false, host + ":" + std::to_string( port ) );
#endif
}
std::shared_ptr<LineSocket> LineSocket::ConnectLocal( const std::string &path, int timeoutMs, std::string &err ) {
#ifdef _WIN32
	auto t0 = std::chrono::steady_clock::now(); std::wstring wp = Wide( path );
	for ( ;; ) { HANDLE h = CreateFileW( wp.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr ); if ( h != INVALID_HANDLE_VALUE ) return FromHandle( (intptr_t)h, true, path );
		DWORD e = GetLastError(); if ( e == ERROR_PIPE_BUSY ) WaitNamedPipeW( wp.c_str(), 200 ); else Sleep( 50 ); if ( std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds( timeoutMs ) ) { err = "the player's pipe did not appear (error " + std::to_string( e ) + ")"; return nullptr; } }
#else
	auto t0 = std::chrono::steady_clock::now();
	for ( ;; ) { int s = socket( AF_UNIX, SOCK_STREAM, 0 ); if ( s < 0 ) { err = "socket failed"; return nullptr; } sockaddr_un a{}; a.sun_family = AF_UNIX; if ( path.size() >= sizeof a.sun_path ) { close( s ); err = "path too long"; return nullptr; } strcpy( a.sun_path, path.c_str() );
		if ( connect( s, (sockaddr *)&a, sizeof a ) == 0 ) { SetTimeouts( s, 3000 ); signal( SIGPIPE, SIG_IGN ); return FromHandle( s, false, path ); } close( s );
		if ( std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds( timeoutMs ) ) { err = "the player's socket did not appear"; return nullptr; } usleep( 50000 ); }
#endif
}
void LineSocket::Start( LineFn onLine, ClosedFn onClosed ) { onLine_ = std::move( onLine ); onClosed_ = std::move( onClosed ); th_ = std::thread( [this] { ReadLoop(); } ); }
void LineSocket::ReadLoop() {
	char buf[8192];
	for ( ;; ) {
		long n;
#ifdef _WIN32
		if ( pipe_ ) { DWORD got = 0; if ( !ReadFile( (HANDLE)h_, buf, sizeof buf, &got, nullptr ) || got == 0 ) n = -1; else n = (long)got; } else n = recv( (SOCKET)h_, buf, sizeof buf, 0 );
#else
		n = recv( (int)h_, buf, sizeof buf, 0 );
#endif
		if ( n <= 0 ) break; pending_.append( buf, n ); if ( pending_.size() > ( 8u << 20 ) ) break;   // a line this long is not a player or a Syncplay peer
		size_t nl; while ( ( nl = pending_.find( '\n' ) ) != std::string::npos ) { std::string line = pending_.substr( 0, nl ); pending_.erase( 0, nl + 1 ); if ( !line.empty() && line.back() == '\r' ) line.pop_back(); if ( onLine_ && !asked_ ) onLine_( line ); if ( asked_ ) return; }
	}
	bool wasOpen = open_.exchange( false ); if ( wasOpen && !asked_ && onClosed_ ) onClosed_();
}
bool LineSocket::Send( const std::string &line, char terminator ) {
	if ( !open_ ) return false; std::lock_guard<std::mutex> g( wmu_ ); std::string d = line; if ( terminator ) d += terminator; size_t off = 0;
	while ( off < d.size() ) {
#ifdef _WIN32
		if ( pipe_ ) { DWORD w = 0; if ( !WriteFile( (HANDLE)h_, d.data() + off, (DWORD)( d.size() - off ), &w, nullptr ) ) { open_ = false; return false; } off += w; }
		else { int w = send( (SOCKET)h_, d.data() + off, (int)( d.size() - off ), 0 ); if ( w <= 0 ) { open_ = false; return false; } off += w; }
#else
		ssize_t w = send( (int)h_, d.data() + off, d.size() - off, MSG_NOSIGNAL ); if ( w <= 0 ) { open_ = false; return false; } off += (size_t)w;
#endif
	}
	return true;
}
void LineSocket::Close() {
	asked_ = true; bool was = open_.exchange( false ); if ( h_ == -1 ) return; ( void )was;
#ifdef _WIN32
	if ( pipe_ ) { CancelIoEx( (HANDLE)h_, nullptr ); CloseHandle( (HANDLE)h_ ); } else { shutdown( (SOCKET)h_, SD_BOTH ); closesocket( (SOCKET)h_ ); }
#else
	shutdown( (int)h_, SHUT_RDWR ); if ( !th_.joinable() || th_.get_id() == std::this_thread::get_id() ) close( (int)h_ ); else { /* the reader is blocked in recv: shutdown woke it; the fd is closed after it ends */ }
#endif
	if ( th_.joinable() && th_.get_id() != std::this_thread::get_id() ) {
		th_.join();
#ifndef _WIN32
		close( (int)h_ );
#endif
	}
	h_ = -1;
}
// ---------------------------------------------------------------- server
TcpLineServer::~TcpLineServer() { Stop(); }
bool TcpLineServer::Listen( const std::string &ip, int port, AcceptFn onAccept, std::string &err ) {
	EnsureWsa(); Stop(); onAccept_ = std::move( onAccept );
	sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons( (uint16_t)port ); if ( inet_pton( AF_INET, ip.c_str(), &a.sin_addr ) != 1 ) { err = "not an IPv4 address: " + ip; return false; }
#ifdef _WIN32
	SOCKET s = socket( AF_INET, SOCK_STREAM, 0 ); if ( s == INVALID_SOCKET ) { err = "socket failed"; return false; } BOOL ex = TRUE; setsockopt( s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&ex, sizeof ex );
	if ( bind( s, (sockaddr *)&a, sizeof a ) != 0 || listen( s, 16 ) != 0 ) { closesocket( s ); err = "cannot listen on " + ip + ":" + std::to_string( port ); return false; } int len = sizeof a; getsockname( s, (sockaddr *)&a, &len ); l_ = (intptr_t)s;
#else
	int s = socket( AF_INET, SOCK_STREAM, 0 ); if ( s < 0 ) { err = "socket failed"; return false; } int one = 1; setsockopt( s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one );
	if ( bind( s, (sockaddr *)&a, sizeof a ) != 0 || listen( s, 16 ) != 0 ) { close( s ); err = "cannot listen on " + ip + ":" + std::to_string( port ); return false; } socklen_t len = sizeof a; getsockname( s, (sockaddr *)&a, &len ); l_ = s; signal( SIGPIPE, SIG_IGN );
#endif
	port_ = ntohs( a.sin_port ); run_ = true; th_ = std::thread( [this] { Loop(); } ); return true;
}
void TcpLineServer::Loop() {
	while ( run_ ) {
#ifdef _WIN32
		fd_set r; FD_ZERO( &r ); FD_SET( (SOCKET)l_, &r ); timeval tv{ 0, 200000 }; if ( select( 0, &r, nullptr, nullptr, &tv ) <= 0 ) continue; sockaddr_in pa{}; int pl = sizeof pa; SOCKET c = accept( (SOCKET)l_, (sockaddr *)&pa, &pl ); if ( c == INVALID_SOCKET ) continue;
#else
		pollfd p{ (int)l_, POLLIN, 0 }; if ( poll( &p, 1, 200 ) <= 0 ) continue; sockaddr_in pa{}; socklen_t pl = sizeof pa; int c = accept( (int)l_, (sockaddr *)&pa, &pl ); if ( c < 0 ) continue;
#endif
		SetNoDelay( (intptr_t)c ); SetTimeouts( (intptr_t)c, 3000 ); char ip[64] = ""; inet_ntop( AF_INET, &pa.sin_addr, ip, sizeof ip ); auto s = LineSocket::FromHandle( (intptr_t)c, false, std::string( ip ) + ":" + std::to_string( ntohs( pa.sin_port ) ) ); if ( onAccept_ ) onAccept_( s );
	}
}
void TcpLineServer::Stop() { if ( !run_ && l_ == -1 ) return; run_ = false; if ( th_.joinable() ) th_.join();
#ifdef _WIN32
	if ( l_ != -1 ) closesocket( (SOCKET)l_ );
#else
	if ( l_ != -1 ) close( (int)l_ );
#endif
	l_ = -1; }
// ---------------------------------------------------------------- process
Process::~Process() = default;   // a player we started is the user's window: it is never killed just because the object goes away
#ifdef _WIN32
// Hand-written scan instead of std::wstring::find_first_of: that goes through std::char_traits<wchar_t>::find, which MSVC
// implements with the wmemchr intrinsic, and its vectorised expansion put AVX2 instructions into this object. The chat has
// to run on an AVX1-only CPU (i5-3470 class), and the CI AVX1 audit rejects AVX2 code that is not runtime-dispatched.
static bool NeedsQuoting( const std::wstring &a ) { for ( wchar_t c : a ) { if ( c == L' ' || c == L'\t' || c == L'"' ) return true; } return false; }
static std::wstring QuoteArg( const std::wstring &a ) { if ( !a.empty() && !NeedsQuoting( a ) ) return a; std::wstring o = L"\""; size_t bs = 0; for ( wchar_t c : a ) { if ( c == L'\\' ) { bs++; continue; } if ( c == L'"' ) { o.append( bs * 2 + 1, L'\\' ); o += L'"'; } else { o.append( bs, L'\\' ); o += c; } bs = 0; } o.append( bs * 2, L'\\' ); return o + L"\""; }
bool Process::Start( const std::string &exe, const std::vector<std::string> &args, std::string &err ) {
	std::wstring cmd = QuoteArg( Wide( exe ) ); for ( auto &a : args ) cmd += L" " + QuoteArg( Wide( a ) ); STARTUPINFOW si{}; si.cb = sizeof si; PROCESS_INFORMATION pi{};
	std::wstring dir; size_t sl = exe.find_last_of( "\\/" ); if ( sl != std::string::npos ) dir = Wide( exe.substr( 0, sl ) );
	if ( !CreateProcessW( nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, dir.empty() ? nullptr : dir.c_str(), &si, &pi ) ) { err = "could not start " + exe + " (error " + std::to_string( GetLastError() ) + ")"; return false; }
	CloseHandle( pi.hThread ); h_ = pi.hProcess; pid_ = (long)pi.dwProcessId; return true;
}
bool Process::Running() { if ( !h_ ) return false; if ( WaitForSingleObject( (HANDLE)h_, 0 ) == WAIT_TIMEOUT ) return true; CloseHandle( (HANDLE)h_ ); h_ = nullptr; return false; }
void Process::Kill() { if ( h_ ) { TerminateProcess( (HANDLE)h_, 1 ); CloseHandle( (HANDLE)h_ ); h_ = nullptr; } }
#else
bool Process::Start( const std::string &exe, const std::vector<std::string> &args, std::string &err ) {
	std::vector<char *> argv; argv.push_back( const_cast<char *>( exe.c_str() ) ); for ( auto &a : args ) argv.push_back( const_cast<char *>( a.c_str() ) ); argv.push_back( nullptr );
	pid_t pid; int rc = posix_spawnp( &pid, exe.c_str(), nullptr, nullptr, argv.data(), environ ); if ( rc != 0 ) { err = "could not start " + exe + ": " + strerror( rc ); return false; } pid_ = pid; return true;
}
bool Process::Running() { if ( pid_ <= 0 ) return false; int st; pid_t r = waitpid( (pid_t)pid_, &st, WNOHANG ); if ( r == 0 ) return true; pid_ = 0; return false; }
void Process::Kill() { if ( pid_ > 0 ) { kill( (pid_t)pid_, SIGTERM ); for ( int i = 0; i < 20; i++ ) { int st; if ( waitpid( (pid_t)pid_, &st, WNOHANG ) != 0 ) { pid_ = 0; return; } usleep( 50000 ); } kill( (pid_t)pid_, SIGKILL ); int st; waitpid( (pid_t)pid_, &st, 0 ); pid_ = 0; } }
#endif
std::string LocalIpcPath( const std::string &tag ) {
#ifdef _WIN32
	return "\\\\.\\pipe\\gamelink-" + tag + "-" + RandHex( 8 );
#else
	const char *d = getenv( "XDG_RUNTIME_DIR" ); std::string dir = d && *d ? d : "/tmp"; return dir + "/gamelink-" + tag + "-" + RandHex( 6 ) + ".sock";
#endif
}
bool FileExists( const std::string &p ) {
#ifdef _WIN32
	DWORD a = GetFileAttributesW( Wide( p ).c_str() ); return a != INVALID_FILE_ATTRIBUTES && !( a & FILE_ATTRIBUTE_DIRECTORY );
#else
	struct stat st; return stat( p.c_str(), &st ) == 0 && S_ISREG( st.st_mode );
#endif
}
bool IsExecutable( const std::string &p ) {
#ifdef _WIN32
	return FileExists( p );
#else
	return FileExists( p ) && access( p.c_str(), X_OK ) == 0;
#endif
}
std::string FileNameOf( const std::string &p ) { size_t s = p.find_last_of( "/\\" ); return s == std::string::npos ? p : p.substr( s + 1 ); }
long long FileSizeOf( const std::string &p ) {
#ifdef _WIN32
	WIN32_FILE_ATTRIBUTE_DATA d; if ( !GetFileAttributesExW( Wide( p ).c_str(), GetFileExInfoStandard, &d ) ) return 0; return ( (long long)d.nFileSizeHigh << 32 ) | d.nFileSizeLow;
#else
	struct stat st; return stat( p.c_str(), &st ) == 0 ? (long long)st.st_size : 0;
#endif
}
}

// Shared fakes for the hosting tests: loopback sockets, a fake UPnP router (SSDP + description + SOAP), a fake /v1/ping server
// (stands in for gamelink-server) and a fake child process. Everything stays on 127.0.0.1.
#pragma once
#include <gl/embedded_server.h>
#include <gl/upnp.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t; static void closesock( sock_t s ) { if ( s != INVALID_SOCKET ) closesocket( s ); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t; static void closesock( sock_t s ) { close( s ); }
#define INVALID_SOCKET (-1)
#endif
using namespace gl::svc;
#ifdef _WIN32
// The hosting fakes create sockets before the production UPnP/HTTP clients run.
// Initialize Winsock here as well, or socket() returns INVALID_SOCKET and FD_SET
// on that value corrupts the test process on Windows.
static bool EnsureTestWinsock() {
	static const bool ready = [] { WSADATA d{}; return WSAStartup( MAKEWORD( 2, 2 ), &d ) == 0; }();
	return ready;
}
#endif
// ---------- tiny socket helpers ----------
static sock_t BindLoopback( int type, int &port ) {
#ifdef _WIN32
	if ( !EnsureTestWinsock() ) { port = 0; return INVALID_SOCKET; }
#endif
	sock_t s = socket( AF_INET, type, 0 ); if ( s == INVALID_SOCKET ) return s;
	int one = 1; setsockopt( s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof( one ) );
	sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl( 0x7F000001 ); a.sin_port = 0;
	if ( bind( s, (sockaddr *)&a, sizeof( a ) ) != 0 ) { closesock( s ); return INVALID_SOCKET; }
	socklen_t l = sizeof( a ); getsockname( s, (sockaddr *)&a, &l ); port = ntohs( a.sin_port );
	if ( type == SOCK_STREAM ) listen( s, 8 );
	return s;
}
static int FreePort( int type ) { int p = 0; sock_t s = BindLoopback( type, p ); if ( s != INVALID_SOCKET ) closesock( s ); return p; }
static bool Readable( sock_t s, int ms ) { if ( s == INVALID_SOCKET ) return false; fd_set f; FD_ZERO( &f ); FD_SET( s, &f ); timeval tv{ ms / 1000, ( ms % 1000 ) * 1000 }; return select( (int)s + 1, &f, nullptr, nullptr, &tv ) > 0; }
static void Send( sock_t c, const std::string &s ) { size_t o = 0; while ( o < s.size() ) { int n = send( c, s.data() + o, (int)( s.size() - o ), 0 ); if ( n <= 0 ) break; o += n; } }
// Reads one HTTP request (headers + Content-Length body).
static std::string ReadRequest( sock_t c ) {
	std::string raw; char b[4096];
	for ( ;; ) {
		size_t he = raw.find( "\r\n\r\n" );
		if ( he != std::string::npos ) {
			std::string lo = raw.substr( 0, he ); for ( auto &ch : lo ) ch = (char)tolower( (unsigned char)ch );
			size_t cl = lo.find( "content-length:" ); size_t want = cl == std::string::npos ? 0 : (size_t)atoi( lo.c_str() + cl + 15 );
			if ( raw.size() >= he + 4 + want ) break;
		}
		if ( !Readable( c, 800 ) ) break; int n = recv( c, b, sizeof( b ), 0 ); if ( n <= 0 ) break; raw.append( b, n );
	}
	return raw;
}
static std::string Tag( const std::string &x, const std::string &t ) { size_t a = x.find( "<" + t + ">" ); if ( a == std::string::npos ) return ""; a += t.size() + 2; size_t b = x.find( "</" + t + ">", a ); return b == std::string::npos ? "" : x.substr( a, b - a ); }
static std::string Http( int code, const std::string &body ) { return "HTTP/1.1 " + std::to_string( code ) + ( code == 200 ? " OK" : " Error" ) + "\r\nContent-Type: text/xml\r\nContent-Length: " + std::to_string( body.size() ) + "\r\nConnection: close\r\n\r\n" + body; }

// ---------- fake router: SSDP responder + description + SOAP on 127.0.0.1 ----------
struct RouterCfg {
	std::string extIp = "203.0.113.5";
	bool only725 = false;            // rejects non-zero leases with error 725 (permanent mappings only)
	std::set<std::string> stale;     // "TCP/47620": held by someone else; AddPortMapping answers 718 until it is deleted
	std::string refuse;              // "UDP/47622": always answered with error 501
	std::string location;            // override the LOCATION header of the SSDP reply
	std::string ctlUrl = "/ctl";     // what the description says
	std::string urlBase;
	bool silent = false;             // never answers SSDP
	bool refuseAll = false;          // every AddPortMapping fails with 501
};
class FakeRouter {
public:
	explicit FakeRouter( RouterCfg c ) : cfg_( c ) {
		udp_ = BindLoopback( SOCK_DGRAM, udpPort_ ); tcp_ = BindLoopback( SOCK_STREAM, tcpPort_ );
		if ( udp_ != INVALID_SOCKET || tcp_ != INVALID_SOCKET ) th_ = std::thread( [this] { Loop(); } );
	}
	~FakeRouter() { stop_ = true; if ( th_.joinable() ) th_.join(); closesock( udp_ ); closesock( tcp_ ); }
	std::string Ssdp() const { return "127.0.0.1:" + std::to_string( udpPort_ ); }
	int TcpPort() const { return tcpPort_; }
	std::map<std::string, int> Maps() { std::lock_guard<std::mutex> g( mu_ ); return maps_; }
	std::map<std::string, std::string> Clients() { std::lock_guard<std::mutex> g( mu_ ); return client_; }
	int Soap() const { return soap_; }
	std::vector<std::string> Log() { std::lock_guard<std::mutex> g( mu_ ); return log_; }
private:
	void Loop() {
		while ( !stop_ ) {
			fd_set f; FD_ZERO( &f );
			if ( udp_ != INVALID_SOCKET ) FD_SET( udp_, &f );
			if ( tcp_ != INVALID_SOCKET ) FD_SET( tcp_, &f );
			timeval tv{ 0, 50000 };
#ifdef _WIN32
			int ready = select( 0, &f, nullptr, nullptr, &tv );
#else
			sock_t maxSocket = std::max( udp_, tcp_ );
			int ready = select( maxSocket + 1, &f, nullptr, nullptr, &tv );
#endif
			if ( ready <= 0 ) continue;
			if ( udp_ != INVALID_SOCKET && FD_ISSET( udp_, &f ) ) {
				char b[2048]; sockaddr_in from{}; socklen_t fl = sizeof( from ); int n = recvfrom( udp_, b, sizeof( b ), 0, (sockaddr *)&from, &fl );
				if ( n > 0 && !cfg_.silent && std::string( b, n ).find( "M-SEARCH" ) != std::string::npos ) {
					std::string loc = cfg_.location.empty() ? "http://127.0.0.1:" + std::to_string( tcpPort_ ) + "/desc.xml" : cfg_.location;
					std::string r = "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\nLOCATION: " + loc + "\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\nUSN: uuid:fake\r\n\r\n";
					sendto( udp_, r.data(), (int)r.size(), 0, (sockaddr *)&from, fl );
				}
			}
			if ( tcp_ != INVALID_SOCKET && FD_ISSET( tcp_, &f ) ) { sock_t c = accept( tcp_, nullptr, nullptr ); if ( c != INVALID_SOCKET ) { Serve( c ); closesock( c ); } }
		}
	}
	void Serve( sock_t c ) {
		std::string req = ReadRequest( c ); if ( req.empty() ) return;
		std::string line = req.substr( 0, req.find( "\r\n" ) );
		if ( line.rfind( "GET /desc.xml", 0 ) == 0 ) {
			std::string x = "<?xml version=\"1.0\"?><root>" + ( cfg_.urlBase.empty() ? "" : "<URLBase>" + cfg_.urlBase + "</URLBase>" ) +
				"<device><serviceList><service><serviceType>urn:schemas-upnp-org:service:WANCommonInterfaceConfig:1</serviceType><controlURL>/common</controlURL></service>"
				"<service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>" + cfg_.ctlUrl + "</controlURL></service></serviceList></device></root>";
			Send( c, Http( 200, x ) ); return;
		}
		if ( line.rfind( "POST /ctl", 0 ) != 0 ) { Send( c, Http( 404, "" ) ); return; }
		soap_++; size_t he = req.find( "\r\n\r\n" ); std::string body = he == std::string::npos ? "" : req.substr( he + 4 );
		auto fault = [&]( int code ) { return Http( 500, "<s:Envelope><s:Body><s:Fault><detail><UPnPError><errorCode>" + std::to_string( code ) + "</errorCode></UPnPError></detail></s:Fault></s:Body></s:Envelope>" ); };
		std::string key = Tag( body, "NewProtocol" ) + "/" + Tag( body, "NewExternalPort" );
		std::lock_guard<std::mutex> g( mu_ );
		if ( req.find( "#GetExternalIPAddress" ) != std::string::npos ) { log_.push_back( "ip" ); Send( c, Http( 200, "<s:Envelope><s:Body><u:GetExternalIPAddressResponse><NewExternalIPAddress>" + cfg_.extIp + "</NewExternalIPAddress></u:GetExternalIPAddressResponse></s:Body></s:Envelope>" ) ); return; }
		if ( req.find( "#AddPortMapping" ) != std::string::npos ) {
			int lease = atoi( Tag( body, "NewLeaseDuration" ).c_str() ); log_.push_back( "add " + key + " lease=" + std::to_string( lease ) );
			if ( cfg_.refuseAll || key == cfg_.refuse ) { Send( c, fault( 501 ) ); return; }
			if ( cfg_.stale.count( key ) ) { Send( c, fault( 718 ) ); return; }
			if ( cfg_.only725 && lease != 0 ) { Send( c, fault( 725 ) ); return; }
			maps_[key] = lease; client_[key] = Tag( body, "NewInternalClient" );
			Send( c, Http( 200, "<s:Envelope><s:Body><u:AddPortMappingResponse/></s:Body></s:Envelope>" ) ); return;
		}
		if ( req.find( "#DeletePortMapping" ) != std::string::npos ) {
			log_.push_back( "del " + key ); cfg_.stale.erase( key );
			if ( !maps_.erase( key ) ) { Send( c, fault( 714 ) ); return; }
			client_.erase( key ); Send( c, Http( 200, "<s:Envelope><s:Body><u:DeletePortMappingResponse/></s:Body></s:Envelope>" ) ); return;
		}
		Send( c, fault( 401 ) );
	}
	RouterCfg cfg_; sock_t udp_ = INVALID_SOCKET, tcp_ = INVALID_SOCKET; int udpPort_ = 0, tcpPort_ = 0;
	std::thread th_; std::atomic<bool> stop_{ false }; std::atomic<int> soap_{ 0 };
	std::mutex mu_; std::map<std::string, int> maps_; std::map<std::string, std::string> client_; std::vector<std::string> log_;
};
static UpnpOptions Opt( const FakeRouter &r, int ms = 1500 ) { UpnpOptions o; o.ssdp = r.Ssdp(); o.discoverMs = ms; return o; }

// ---------- fake /v1/ping server (stands in for gamelink-server) ----------
class PingServer {
public:
	explicit PingServer( int port = 0 ) { s_ = BindLoopback( SOCK_STREAM, port_ ); (void)port; if ( s_ != INVALID_SOCKET ) th_ = std::thread( [this] { while ( !stop_ ) { if ( !Readable( s_, 50 ) ) continue; sock_t c = accept( s_, nullptr, nullptr ); if ( c == INVALID_SOCKET ) continue; ReadRequest( c ); Send( c, "HTTP/1.1 200 OK\r\nContent-Length: 4\r\nConnection: close\r\n\r\npong" ); closesock( c ); } } ); }
	~PingServer() { stop_ = true; if ( th_.joinable() ) th_.join(); closesock( s_ ); }
	int Port() const { return port_; }
private:
	sock_t s_; int port_ = 0; std::thread th_; std::atomic<bool> stop_{ false };
};
struct FakeProc : ChildProcess {
	std::atomic<int> aliveLeft;          // number of Alive() calls that return true (-1 = forever)
	std::atomic<bool> *killed; std::string tail;   // what the "server" printed
	std::string LogTail() override { return tail; }
	FakeProc( int n, std::atomic<bool> *k ) : aliveLeft( n ), killed( k ) {}
	bool Alive() override { if ( killed->load() ) return false; if ( aliveLeft.load() < 0 ) return true; if ( aliveLeft.load() == 0 ) return false; aliveLeft--; return true; }
	void Kill() override { killed->store( true ); }
};


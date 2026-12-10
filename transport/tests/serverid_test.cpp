// Join a server by address alone: fetch its CA key, fingerprint, trust on first use, refuse a changed key. A real (tiny) HTTP server on loopback.
#include <gl/serverid.h>
#include <arpa/inet.h>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <netinet/in.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
using namespace gl; namespace fs = std::filesystem;
static int g_fail = 0, g_checks = 0;
#define CHECK( c, ... ) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL line %d: %s  ", __LINE__, #c ); printf( "" __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
struct FakeServer {
	int fd = -1, port = 0; std::atomic<bool> stop{ false }; std::thread th; std::string status = "200 OK", body; std::atomic<int> hits{ 0 };
	bool Start() { fd = socket( AF_INET, SOCK_STREAM, 0 ); int one = 1; setsockopt( fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one ); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl( INADDR_LOOPBACK ); a.sin_port = 0; if ( bind( fd, (sockaddr *)&a, sizeof a ) != 0 || listen( fd, 8 ) != 0 ) return false; socklen_t l = sizeof a; getsockname( fd, (sockaddr *)&a, &l ); port = ntohs( a.sin_port );
		th = std::thread( [this] { while ( !stop ) { timeval tv{ 0, 100000 }; fd_set s; FD_ZERO( &s ); FD_SET( fd, &s ); if ( select( fd + 1, &s, nullptr, nullptr, &tv ) <= 0 ) continue; int c = accept( fd, nullptr, nullptr ); if ( c < 0 ) continue; char buf[2048]; ssize_t n = recv( c, buf, sizeof buf, 0 ); (void)n; hits++; std::string r = "HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string( body.size() ) + "\r\nConnection: close\r\n\r\n" + body; send( c, r.data(), r.size(), 0 ); close( c ); } } ); return true; }
	~FakeServer() { stop = true; if ( th.joinable() ) th.join(); if ( fd >= 0 ) close( fd ); }
};
static std::string Ca( char c ) { return std::string( 64, c ); }
static std::string Info( const std::string &ca, int proto = 1 ) { return "{\"region\":\"ir-tehran\",\"stun\":\"10.0.0.5:3478\",\"ca_pub\":\"" + ca + "\",\"proto\":" + std::to_string( proto ) + "}"; }
int main() {
	std::string dir = ( fs::temp_directory_path() / ( "serverid_" + std::to_string( (long)std::chrono::steady_clock::now().time_since_epoch().count() ) ) ).string(); fs::create_directories( dir ); std::string err;
	printf( "fingerprint\n" ); std::string f1 = CaFingerprint( Ca( 'a' ) ), f2 = CaFingerprint( Ca( 'b' ) ); CHECK( f1.size() == 39 && f1[4] == '-' && f1 != f2 && f1 == CaFingerprint( Ca( 'a' ) ), "%s", f1.c_str() ); CHECK( CaFingerprint( "xyz" ).empty() && CaFingerprint( std::string( 64, 'g' ) ).empty() && CaFingerprint( std::string( 64, 'A' ) ).empty(), "only lower-case 64-digit hex" );
	printf( "fetching a server's identity\n" ); FakeServer s; CHECK( s.Start() ); s.body = Info( Ca( '1' ) ); ServerIdentity id;
	CHECK( FetchServerIdentity( "127.0.0.1", s.port, 2000, id, err ), "%s", err.c_str() ); CHECK( id.caPubHex == Ca( '1' ) && id.fingerprint == CaFingerprint( Ca( '1' ) ) && id.region == "ir-tehran" && id.proto == 1 && id.rttMs >= 0 );
	s.body = Info( Ca( '1' ), 2 ); CHECK( !FetchServerIdentity( "127.0.0.1", s.port, 2000, id, err ) && err.find( "protocol" ) != std::string::npos, "wrong protocol version: %s", err.c_str() );
	s.body = Info( "nothex" ); CHECK( !FetchServerIdentity( "127.0.0.1", s.port, 2000, id, err ) && err.find( "CA key" ) != std::string::npos, "bad key: %s", err.c_str() );
	s.body = "<html>router login</html>"; CHECK( !FetchServerIdentity( "127.0.0.1", s.port, 2000, id, err ) && err.find( "not like a GameLink" ) != std::string::npos, "%s", err.c_str() );
	s.body = std::string( 20000, 'x' ); CHECK( !FetchServerIdentity( "127.0.0.1", s.port, 2000, id, err ), "huge answer refused: %s", err.c_str() ); s.status = "404 Not Found"; s.body = Info( Ca( '1' ) ); CHECK( !FetchServerIdentity( "127.0.0.1", s.port, 2000, id, err ) && err.find( "404" ) != std::string::npos, "%s", err.c_str() );
	{ int dead = s.port; FakeServer t; t.Start(); dead = t.port; t.stop = true; t.th.join(); close( t.fd ); t.fd = -1; CHECK( !FetchServerIdentity( "127.0.0.1", dead, 1500, id, err ) && !err.empty(), "nothing listening: %s", err.c_str() ); }
	CHECK( !FetchServerIdentity( "", 80, 100, id, err ) && !FetchServerIdentity( "127.0.0.1", 0, 100, id, err ), "bad address" );
	printf( "address parsing\n" ); std::string host, ep; int port;
	CHECK( TrustedServers::NormalizeEndpoint( " 10.20.30.40 ", 47620, host, port, ep, err ) && ep == "10.20.30.40:47620" ); CHECK( TrustedServers::NormalizeEndpoint( "10.20.30.40:8080", 47620, host, port, ep, err ) && port == 8080 && host == "10.20.30.40" );
	for ( const char *bad : { "", "http://10.0.0.1", "10.0.0.1/x", "10.0.0.1:0", "10.0.0.1:99999", "10.0.0.1:abc", "a@b", "[::1]:80", "bad host", "10.0.0.1:" } ) CHECK( !TrustedServers::NormalizeEndpoint( bad, 47620, host, port, ep, err ), "refused: '%s'", bad );
	printf( "trust on first use\n" ); std::string path = dir + "/trusted.json"; TrustedServers ts( path ); CHECK( ts.Load() ); std::string e1 = "10.20.30.40:47620";
	CHECK( ts.Check( e1, Ca( '1' ) ) == TrustState::Unknown, "never seen: ask the user" ); CHECK( !ts.Trust( e1, Ca( '1' ), "0000-0000-0000-0000-0000-0000-0000-0000", "club", "", false, 1000, err ), "a wrong or missing confirmation pins nothing: %s", err.c_str() ); CHECK( !ts.Trust( e1, Ca( '1' ), "", "club", "", false, 1000, err ) );
	CHECK( ts.Check( e1, Ca( '1' ) ) == TrustState::Unknown ); CHECK( ts.Trust( e1, Ca( '1' ), CaFingerprint( Ca( '1' ) ), "club", "ir", false, 1000, err ), "%s", err.c_str() ); CHECK( ts.Check( e1, Ca( '1' ) ) == TrustState::Trusted );
	CHECK( ts.Check( e1, Ca( '2' ) ) == TrustState::Mismatch, "another key at a pinned address: refused" ); CHECK( !ts.Trust( e1, Ca( '2' ), CaFingerprint( Ca( '2' ) ), "evil", "", true, 2000, err ) && err.find( "DIFFERENT" ) != std::string::npos, "Trust can never overwrite a pin: %s", err.c_str() ); CHECK( ts.Check( e1, Ca( '2' ) ) == TrustState::Mismatch );
	CHECK( ts.Trust( e1, Ca( '1' ), CaFingerprint( Ca( '1' ) ), "again", "", false, 3000, err ), "trusting the same key again is harmless" ); CHECK( ts.Find( e1 ) && ts.Find( e1 )->label == "club" && ts.Find( e1 )->firstTrustedMs == 1000 );
	CHECK( ts.Save( err ), "%s", err.c_str() ); TrustedServers again( path ); CHECK( again.Load() && again.Check( e1, Ca( '1' ) ) == TrustState::Trusted && again.Check( e1, Ca( '3' ) ) == TrustState::Mismatch && again.List().size() == 1, "survives a restart" );
	printf( "the operator really changed the key\n" ); CHECK( !again.Replace( e1, Ca( '2' ), CaFingerprint( Ca( '1' ) ), 4000, err ), "replacing needs the NEW fingerprint" ); CHECK( again.Replace( e1, Ca( '2' ), CaFingerprint( Ca( '2' ) ), 4000, err ) ); CHECK( again.Check( e1, Ca( '2' ) ) == TrustState::Trusted && again.Check( e1, Ca( '1' ) ) == TrustState::Mismatch && !again.Find( e1 )->comparedOutOfBand );
	CHECK( !again.Replace( "1.1.1.1:1", Ca( '2' ), CaFingerprint( Ca( '2' ) ), 1, err ), "only a pinned address can be replaced" ); CHECK( again.Forget( e1 ) && !again.Forget( e1 ) && again.Check( e1, Ca( '2' ) ) == TrustState::Unknown );
	printf( "what hosting on a server does with the store\n" ); { TrustedServers st; std::string pin, e, w; CHECK( st.Trust( "10.1.1.1:47620", Ca( '7' ), CaFingerprint( Ca( '7' ) ), "", "", false, 1, e ) );
		CHECK( ResolveServerPin( &st, true, "10.1.1.1:47620", pin, e, w ) && pin == Ca( '7' ) && w.empty(), "a trusted server is pinned" ); pin.clear();
		CHECK( !ResolveServerPin( &st, true, "10.1.1.2:47620", pin, e, w ) && pin.empty() && e.find( "not been verified" ) != std::string::npos, "an unknown one is refused when required: %s", e.c_str() );
		CHECK( ResolveServerPin( &st, false, "10.1.1.2:47620", pin, e, w ) && pin.empty() && w.find( "not verified" ) != std::string::npos, "allowed with a warning otherwise" ); w.clear();
		CHECK( ResolveServerPin( &st, true, "127.0.0.1:47620", pin, e, w ) && w.empty(), "this PC's own server is never asked about" ); CHECK( ResolveServerPin( nullptr, false, "10.9.9.9:1", pin, e, w ) && !w.empty(), "no store: warning" ); }
	printf( "damaged file\n" ); { std::ofstream f( path, std::ios::trunc ); f << "{not json"; } TrustedServers bad( path ); CHECK( !bad.Load() && bad.List().empty() && fs::exists( path + ".bad" ), "kept as .bad, starts empty" ); { std::ofstream f( path, std::ios::trunc ); f << "{\"servers\":[{\"endpoint\":\"1.2.3.4:5\",\"ca\":\"short\"}]}"; } TrustedServers bad2( path ); CHECK( !bad2.Load() && bad2.List().empty(), "an entry without a valid key makes the whole file unusable" );
	fs::remove_all( dir ); printf( "\nserverid test: %d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

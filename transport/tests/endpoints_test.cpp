// Endpoint manager + troubleshooting wizard tests with fakes only (no sockets, no firewall). WRITTEN IN WIP13, NOT YET RUN.
#include <gl/endpoints.h>
#include <gl/http.h>
#include <gl/netdiag.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
using namespace gl;
namespace fs = std::filesystem;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static fs::path Tmp() { static std::mt19937_64 r( std::random_device{}() ); fs::path p = fs::temp_directory_path() / ( "gl_ep_" + std::to_string( r() ) ); fs::create_directories( p ); return p; }
static std::string Slurp( const fs::path &p ) { std::ifstream i( p, std::ios::binary ); return std::string( std::istreambuf_iterator<char>( i ), {} ); }
static ep::Endpoint Srv( const std::string &n, const std::string &a ) { ep::Endpoint e; e.name = n; e.kind = ep::Kind::Server; e.address = a; return e; }
static ep::Endpoint Upd( const std::string &n, const std::string &a ) { ep::Endpoint e; e.name = n; e.kind = ep::Kind::Update; e.address = a; return e; }
static const std::string PIN1( 64, 'a' ), PIN2( 64, 'b' );

int main() {
	// ---- HTTP date and UDP probe (portable parts of the clock and socket checks)
	{ long long ms = 0; CHECK( ParseHttpDate( "Sun, 06 Nov 1994 08:49:37 GMT", ms ) && ms == 784111777000LL, "RFC 7231 example date: %lld", ms ); CHECK( ParseHttpDate( "Thu, 01 Jan 1970 00:00:00 GMT", ms ) && ms == 0, "epoch" ); CHECK( ParseHttpDate( "Sat, 29 Feb 2020 12:00:00 GMT", ms ) && ms == 1582977600000LL, "leap day" );
	  for ( const char *bad : { "", "yesterday", "Sun, 06 Nov 1994 08:49:37 PST", "Sun, 32 Nov 1994 08:49:37 GMT", "Sun, 06 Foo 1994 08:49:37 GMT", "Sun, 06 Nov 1969 08:49:37 GMT" } ) CHECK( !ParseHttpDate( bad, ms ), "date rejected: %s", bad );
	  CHECK( CanBindUdp( "127.0.0.1", 0 ), "loopback UDP can be opened" ); CHECK( !CanBindUdp( "not-an-ip", 0 ) && !CanBindUdp( "127.0.0.1", 70000 ), "bad address or port refused" ); CHECK( !CanBindUdp( "192.0.2.123", 0 ), "an address that is not on this PC cannot be bound" ); }
	// ---- validation
	std::string h; int p = 0;
	CHECK( ep::SplitHostPort( "play.example.org:8080", h, p ) && h == "play.example.org" && p == 8080, "host:port" ); CHECK( ep::SplitHostPort( "203.0.113.5:80", h, p ) && p == 80, "ipv4" ); CHECK( ep::SplitHostPort( "[::1]:9", h, p ) && h == "::1", "ipv6" );
	for ( const char *bad : { "", "host", "host:0", "host:65536", "host:abc", "a b:1", "999.1.1.1:5", "1.2.3:5", "01.2.3.4:5", "-x.com:5", "x..com:5", "user@host:5", "host:5/path", "a:b:c" } ) CHECK( !ep::SplitHostPort( bad, h, p ), "rejected: %s", bad );
	std::string sc, pa; CHECK( ep::ParseUrl( "https://updates.example.org/gl/", sc, h, p, pa ) && sc == "https" && p == 443 && pa == "/gl/", "https url" ); CHECK( ep::ParseUrl( "HTTP://127.0.0.1:8080", sc, h, p, pa ) && sc == "http" && p == 8080 && pa == "/", "loopback http" );
	for ( const char *bad : { "ftp://x.org/", "https://", "https://user:pw@x.org/", "https://x.org/?token=abc", "https://x.org/#f", "https://x .org/", "x.org/path", "https://x.org:99999/" } ) CHECK( !ep::ParseUrl( bad, sc, h, p, pa ), "url rejected: %s", bad );
	CHECK( ep::Validate( Srv( "A", "x.org:1" ) ).ok(), "valid" ); CHECK( !ep::Validate( Srv( "", "x.org:1" ) ).ok(), "empty name" ); CHECK( !ep::Validate( Srv( std::string( 65, 'n' ), "x.org:1" ) ).ok(), "long name" );
	CHECK( !ep::Validate( Upd( "U", "http://example.org/" ) ).ok(), "plain http to a remote host refused" ); CHECK( ep::Validate( Upd( "U", "http://127.0.0.1:8080/" ) ).ok(), "plain http loopback ok" );
	{ auto e = Srv( "S", "x.org:1" ); e.tlsPin = PIN1; CHECK( !ep::Validate( e ).ok(), "pin on a plain server refused" ); auto u = Upd( "U", "https://x.org/" ); u.tlsPin = "zz"; CHECK( !ep::Validate( u ).ok(), "bad pin refused" ); u.tlsPin = PIN1; CHECK( ep::Validate( u ).ok(), "good pin" ); }

	// ---- store CRUD + duplicates
	fs::path dir = Tmp(); ep::MemorySecretStore mem; ep::EndpointStore st( ( dir / "endpoints.json" ).string(), &mem ); std::string id, id2, err;
	CHECK( st.Load() && st.List().empty(), "empty start" ); CHECK( st.Add( Srv( "Home", "play.example.org:8080" ), id, err ) && id == "ep-1", "add: %s", err.c_str() ); CHECK( st.Add( Upd( "Updates", "https://u.example.org/" ), id2, err ) && id2 == "ep-2", "add 2" );
	CHECK( !st.Add( Srv( "home", "other.org:1" ), id, err ) && err.find( "name" ) != std::string::npos, "duplicate name (case-insensitive)" ); CHECK( !st.Add( Srv( "Other", "PLAY.example.org:8080" ), id, err ), "duplicate address" ); CHECK( !st.Add( Srv( "Bad", "nope" ), id, err ), "invalid refused" );
	{ auto e = *st.Get( "ep-1" ); e.name = "Home server"; CHECK( st.Update( "ep-1", e, err ) && st.Get( "ep-1" )->name == "Home server", "update" ); e.address = "dup"; CHECK( !st.Update( "ep-1", e, err ), "invalid update refused" ); CHECK( !st.Update( "ep-99", e, err ), "unknown id" ); }
	for ( int i = 0; i < 40; ++i ) { std::string x; if ( !st.Add( Srv( "N" + std::to_string( i ), "h" + std::to_string( i ) + ".org:1" ), x, err ) ) break; } CHECK( st.List().size() == ep::EndpointStore::kMax, "capped at 32 (%zu)", st.List().size() );
	CHECK( st.Remove( "ep-1" ) && !st.Get( "ep-1" ) && !st.Remove( "ep-1" ), "remove" ); CHECK( st.Save(), "save" ); { ep::EndpointStore s2( ( dir / "endpoints.json" ).string(), &mem ); CHECK( s2.Load() && s2.List().size() == st.List().size(), "reload" ); }
	{ ep::EndpointStore s3( ( dir / "bad.json" ).string(), &mem ); { std::ofstream( dir / "bad.json" ) << "{oops"; } CHECK( !s3.Load() && s3.List().empty() && fs::exists( dir / "bad.json.bad" ), "damaged list kept aside" ); }

	// ---- secrets never reach the list or an export
	{ ep::MemorySecretStore m2; ep::EndpointStore s( ( dir / "e2.json" ).string(), &m2 ); std::string x; s.Add( Srv( "Priv", "priv.org:1" ), x, err ); CHECK( s.SetSecret( x, "TOP-SECRET-TOKEN", err ) && s.HasSecret( x ), "set secret" ); std::string got; CHECK( s.GetSecret( x, got ) && got == "TOP-SECRET-TOKEN", "get secret" );
	  s.Save(); CHECK( Slurp( dir / "e2.json" ).find( "TOP-SECRET" ) == std::string::npos, "not in endpoints.json" ); CHECK( s.ExportJson().find( "TOP-SECRET" ) == std::string::npos && s.ExportJson().find( "\"hasSecret\":true" ) != std::string::npos && s.ExportJson().find( "ep:" ) == std::string::npos, "not in the export" ); CHECK( s.Remove( x ) && !m2.Has( "ep:" + x ), "removing the endpoint deletes its secret" ); }
	{ ep::ProtectedSecretStore noProt( ( dir / "s1.json" ).string(), IdentityProtector() ); CHECK( !noProt.Put( "ep:ep-1", "x" ) && !fs::exists( dir / "s1.json" ), "no protector, no opt-in: refuses and writes nothing" );
	  IdentityProtector rev; rev.wrap = []( const std::string &a, std::string &b ) { b = std::string( a.rbegin(), a.rend() ); return true; }; rev.unwrap = []( const std::string &a, std::string &b ) { b = std::string( a.rbegin(), a.rend() ); return true; };
	  ep::ProtectedSecretStore pr( ( dir / "s2.json" ).string(), rev ); CHECK( pr.Put( "ep:ep-1", "hunter2" ) && pr.Has( "ep:ep-1" ), "wrapped put" ); std::string g; CHECK( pr.Get( "ep:ep-1", g ) && g == "hunter2", "wrapped get" ); std::string file = Slurp( dir / "s2.json" ); CHECK( file.find( "hunter2" ) == std::string::npos && file.find( "GLP1:" ) != std::string::npos, "file holds only the wrapped value" ); CHECK( pr.Delete( "ep:ep-1" ) && !pr.Has( "ep:ep-1" ), "delete" );
	  ep::ProtectedSecretStore pl( ( dir / "s3.json" ).string(), IdentityProtector(), true ); CHECK( pl.Put( "ep:ep-2", "abc" ) && Slurp( dir / "s3.json" ).find( "PLAIN:" ) != std::string::npos, "explicit plaintext opt-in is tagged" ); std::string g2; CHECK( pl.Get( "ep:ep-2", g2 ) && g2 == "abc", "plain get" ); CHECK( !pr.Put( "bad ref", "x" ), "invalid ref refused" ); }

	// ---- TLS pin review: only AcceptPin sets a pin; a change is a mismatch
	{ ep::EndpointStore s( ( dir / "e3.json" ).string(), &mem ); std::string x; s.Add( Upd( "U", "https://u.example.org/" ), x, err ); auto e = *s.Get( x );
	  CHECK( ep::ReviewPin( e, PIN1 ).state == ep::PinState::Unpinned, "unpinned" ); CHECK( ep::ReviewPin( e, "" ).state == ep::PinState::NotApplicable, "nothing observed" ); CHECK( ep::ReviewPin( Srv( "S", "x.org:1" ), PIN1 ).state == ep::PinState::NotApplicable, "plain server n/a" );
	  CHECK( !s.AcceptPin( x, "short", 5, err ), "bad pin refused" ); CHECK( s.AcceptPin( x, PIN1, 1234, err ) && s.Get( x )->tlsPin == PIN1 && s.Get( x )->pinReviewedAt == 1234, "accepted" ); e = *s.Get( x ); CHECK( ep::ReviewPin( e, PIN1 ).state == ep::PinState::Match, "match" );
	  CHECK( ep::ReviewPin( e, PIN2 ).state == ep::PinState::Mismatch && s.Get( x )->tlsPin == PIN1, "mismatch does not touch the pin" ); auto changed = e; changed.address = "https://other.example.org/"; CHECK( s.Update( x, changed, err ) && s.Get( x )->tlsPin.empty() && s.Get( x )->pinReviewedAt == 0, "a different address drops the pin" ); }

	// ---- health with fake probes
	{ ep::Probes pr; pr.tcp = []( const std::string &host, int port, int, int &rtt, std::string &er ) { if ( host == "up.org" ) { rtt = 42; return true; } er = "connection refused"; return false; };
	  auto a = ep::CheckEndpoint( Srv( "A", "up.org:1" ), pr, 7 ); CHECK( a.state == "ok" && a.rttMs == 42 && a.at == 7, "up" ); auto b = ep::CheckEndpoint( Srv( "B", "down.org:1" ), pr, 7 ); CHECK( b.state == "unreachable" && b.detail == "connection refused", "down" );
	  auto d = Srv( "D", "up.org:1" ); d.enabled = false; CHECK( ep::CheckEndpoint( d, pr, 7 ).state == "unknown", "disabled is not probed" ); CHECK( ep::CheckEndpoint( Upd( "U", "https://u.org/" ), pr, 7 ).state == "unknown", "https without a TLS probe is unknown, not 'ok'" );
	  ep::Probes tp = pr; std::string observed = PIN1; tp.tlsPin = [&]( const std::string &, int, std::string &o, std::string & ) { o = observed; return true; };
	  auto u = Upd( "U", "https://u.org/" ); CHECK( ep::CheckEndpoint( u, tp, 1 ).state == "tls-unpinned", "unpinned" ); u.tlsPin = PIN1; CHECK( ep::CheckEndpoint( u, tp, 1 ).state == "ok", "pinned ok" ); observed = PIN2; auto m = ep::CheckEndpoint( u, tp, 1 ); CHECK( m.state == "tls-mismatch" && m.observedPin == PIN2, "mismatch reported" ); }

	// ---- wizard: read-only checks
	{ bool ruleThere = false, adminOK = true; int adds = 0, removes = 0; std::vector<std::string> logs; diag::Env env; 
	  env.localIPv4 = [] { return std::vector<std::string>{ "192.168.1.20" }; }; env.inSession = [] { return true; }; env.virtualAdapterPresent = [] { return true; }; env.firewallRuleExists = [&]( const std::string & ) { return ruleThere; };
	  env.addFirewallRule = [&]( const std::string &, std::string &e ) { if ( !adminOK ) { e = "access denied"; return false; } ruleThere = true; ++adds; return true; }; env.removeFirewallRule = [&]( const std::string &, std::string & ) { ruleThere = false; ++removes; return true; };
	  env.virtualIp = [] { return std::string( "10.77.0.2" ); }; env.canBindUdp = []( const std::string &ip ) { return ip == "10.77.0.2"; }; env.nowMs = [] { return (int64_t)1000000; }; env.serverClock = []( const ep::Endpoint &, int64_t &t, std::string & ) { t = 1000000 + 300000; return true; }; env.log = [&]( const std::string &op, const std::string &s, bool ok, const std::string & ) { logs.push_back( op + ":" + s + ":" + ( ok ? "ok" : "fail" ) ); };
	  ep::Probes pr; pr.tcp = []( const std::string &host, int, int, int &rtt, std::string &e ) { if ( host == "up.org" ) { rtt = 5; return true; } e = "timeout"; return false; };
	  std::vector<ep::Endpoint> eps = { Srv( "Up", "up.org:1" ), Srv( "Down", "down.org:1" ) }; eps[0].id = "ep-1"; eps[1].id = "ep-2";
	  auto find = [&]( const std::vector<diag::Finding> &f, const std::string &id ) -> const diag::Finding * { for ( auto &x : f ) if ( x.id == id ) return &x; return nullptr; };
	  auto f = diag::RunChecks( env, eps, pr ); CHECK( find( f, "adapter" ) && find( f, "adapter" )->status == diag::Status::Ok, "adapter ok" ); CHECK( find( f, "firewall" ) && find( f, "firewall" )->status == diag::Status::Warn && find( f, "firewall" )->repairId == "firewall-chat", "missing rule offered as a repair" );
	  CHECK( find( f, "endpoint:ep-1" )->status == diag::Status::Ok && find( f, "endpoint:ep-2" )->status == diag::Status::Fail, "servers" ); CHECK( find( f, "clock" ) && find( f, "clock" )->status == diag::Status::Fail, "300 s skew flagged" ); CHECK( adds == 0 && removes == 0, "checks changed nothing" );
	  env.localIPv4 = [] { return std::vector<std::string>{ "169.254.3.4" }; }; CHECK( diag::RunChecks( env, {}, pr )[0].status == diag::Status::Fail, "self-assigned only = fail" ); env.localIPv4 = [] { return std::vector<std::string>{ "100.70.1.2" }; }; { auto c = diag::RunChecks( env, {}, pr ); CHECK( find( c, "cgnat" ) != nullptr, "CGNAT warned" ); }
	  env.inSession = [] { return false; }; { auto c = diag::RunChecks( env, {}, pr ); CHECK( find( c, "session" ) && find( c, "session" )->status == diag::Status::Skipped && !find( c, "firewall" ), "not in a session: session checks skipped" ); } env.inSession = [] { return true; };
	  // ---- repairs
	  std::string err; fs::path jr = dir / "journal.json"; diag::RepairSession rs( env, jr.string() );
	  CHECK( !rs.Apply( "firewall-chat", false, err ) && adds == 0, "no consent, no change" ); CHECK( !rs.Apply( "nonsense", true, err ), "unknown repair" ); adminOK = false; CHECK( !rs.Apply( "firewall-chat", true, err ) && err == "access denied" && rs.Applied().empty(), "refused by Windows: nothing recorded" ); adminOK = true;
	  CHECK( rs.Apply( "firewall-chat", true, err ) && adds == 1 && ruleThere && rs.Applied().size() == 1, "applied with consent: %s", err.c_str() ); CHECK( !rs.Apply( "firewall-chat", true, err ), "not applied twice" );
	  { diag::RepairSession again( env, jr.string() ); CHECK( again.Applied().size() == 1, "the journal survives a restart" ); std::string e2; CHECK( again.Undo( "firewall-chat", e2 ) && !ruleThere && removes == 1 && again.Applied().empty(), "undo after restart: %s", e2.c_str() ); }
	  { ruleThere = true; diag::RepairSession foreign( env, ( dir / "j2.json" ).string() ); std::string e2; CHECK( !foreign.Apply( "firewall-chat", true, e2 ) && adds == 1, "a rule someone else made is not claimed" ); CHECK( !foreign.Undo( "firewall-chat", e2 ) && ruleThere, "GameLink does not undo what it did not do" ); }
	  bool hasRefused = false, hasApplied = false; for ( auto &l : logs ) { if ( l == "repair-refused:firewall-chat:fail" ) hasRefused = true; if ( l == "repair:firewall-chat:ok" ) hasApplied = true; } CHECK( hasRefused && hasApplied, "operation log sink got the repair events" ); }

	// ---- redaction
	{ std::string t = "C:\\Users\\Alice\\AppData\\x 8.8.8.8 192.168.1.5 aa:bb:cc:dd:ee:ff /home/bob/x " + std::string( 64, 'c' ) + " 203.0.113.77"; std::string r = diag::RedactText( t );
	  CHECK( r.find( "Alice" ) == std::string::npos && r.find( "bob" ) == std::string::npos, "user names removed: %s", r.c_str() ); CHECK( r.find( "8.8.8.8" ) == std::string::npos && r.find( "8.8.8.x" ) != std::string::npos && r.find( "203.0.113.x" ) != std::string::npos, "public addresses masked" ); CHECK( r.find( "192.168.1.5" ) != std::string::npos, "private addresses kept (useful for support)" ); CHECK( r.find( "aa:bb" ) == std::string::npos && r.find( "<mac>" ) != std::string::npos, "mac removed" ); CHECK( r.find( std::string( 64, 'c' ) ) == std::string::npos, "keys removed" ); }
	std::error_code ec; fs::remove_all( dir, ec ); printf( "endpoints_test: %d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

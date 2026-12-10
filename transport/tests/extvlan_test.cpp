#include <fstream>
// External VLAN core: adapter detection, manual addresses, server ranking/failover, the real TCP probe, diagnostics, saved networks and peers.
#include <algorithm>
#include <arpa/inet.h>
#include <cstdio>
#include <gl/extvlan.h>
#include <gl/json.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using namespace gl::vlan; using gl::Json; using gl::ParseJson;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static AdapterAddr A( const char *name, const char *desc, const char *ip, int prefix, bool up = true, bool ready = true ) { AdapterAddr a; a.name = name; a.description = desc; a.ip = ip; a.prefix = prefix; a.up = up; a.ready = ready && up; return a; }
static std::vector<AdapterAddr> Pc() { return {
	A( "Ethernet", "Intel(R) Ethernet Connection I217-V", "192.168.1.20", 24 ), A( "Wi-Fi", "Intel(R) Dual Band Wireless", "192.168.1.21", 24, false ),
	A( "ZeroTier One [8056c2e21c000001]", "ZeroTier Virtual Port", "10.147.17.5", 24 ), A( "Radmin VPN", "Famatech Radmin VPN Ethernet Adapter", "26.4.5.6", 8 ), A( "Hamachi", "LogMeIn Hamachi Virtual Ethernet Adapter", "25.1.2.3", 8 ),
	A( "Packet Raft", "Packet Raft Virtual Adapter", "172.30.8.4", 16 ), A( "Hotshare", "Hotshare Network Adapter", "10.5.0.1", 24, false ), A( "WireGuard", "WireGuard Tunnel", "10.9.0.2", 32 ),
	A( "vEthernet (WSL)", "Hyper-V Virtual Ethernet Adapter", "172.20.0.1", 20 ), A( "VirtualBox Host-Only Network", "VirtualBox Host-Only Ethernet Adapter", "192.168.56.1", 24 ),
	A( "GameLink", "GameLink Virtual LAN (Wintun)", "10.77.0.2", 16 ), A( "Loopback Pseudo-Interface 1", "Software Loopback Interface 1", "127.0.0.1", 8 ), A( "Ethernet 3", "Realtek PCIe", "169.254.3.4", 16 ), A( "Local Area Connection", "TAP-Windows Adapter V9", "10.8.0.6", 24, true, false ) }; }
static const VlanAdapter *By( const std::vector<VlanAdapter> &l, const char *name ) { for ( auto &a : l ) if ( a.name == name ) return &a; return nullptr; }

static void TestDetect() {
	printf( "adapter detection\n" ); auto l = DetectAdapters( Pc() );
	CHECK( By( l, "ZeroTier One [8056c2e21c000001]" ) && By( l, "ZeroTier One [8056c2e21c000001]" )->provider == "ZeroTier" && By( l, "ZeroTier One [8056c2e21c000001]" )->recommended );
	CHECK( By( l, "Radmin VPN" ) && By( l, "Radmin VPN" )->provider == "Radmin VPN" ); CHECK( By( l, "Hamachi" ) && By( l, "Hamachi" )->provider == "Hamachi" ); CHECK( By( l, "Packet Raft" ) && By( l, "Packet Raft" )->provider == "Packet Raft" && By( l, "Packet Raft" )->recommended );
	CHECK( By( l, "Hotshare" ) && By( l, "Hotshare" )->provider == "Hotshare" && By( l, "Hotshare" )->status == "disconnected" && !By( l, "Hotshare" )->recommended, "a disconnected VPN is listed, not recommended" );
	CHECK( By( l, "WireGuard" ) && By( l, "WireGuard" )->provider == "WireGuard" ); CHECK( By( l, "Local Area Connection" ) && By( l, "Local Area Connection" )->status == "starting" && !By( l, "Local Area Connection" )->recommended, "TAP still starting" );
	CHECK( !By( l, "vEthernet (WSL)" ) && !By( l, "VirtualBox Host-Only Network" ) && !By( l, "Loopback Pseudo-Interface 1" ) && !By( l, "Ethernet 3" ), "VM switches, loopback, link-local are hidden" ); CHECK( !By( l, "GameLink" ), "GameLink's own LAN is never offered as the VPN" );
	CHECK( !By( l, "Ethernet" ) && !By( l, "Wi-Fi" ), "physical NICs are hidden by default" ); DetectOptions o; o.includeOther = true; auto l2 = DetectAdapters( Pc(), o ); CHECK( By( l2, "Ethernet" ) && By( l2, "Ethernet" )->cls == AdapterClass::Other && !By( l2, "Ethernet" )->recommended, "but can be shown" );
	o = {}; o.includeExcluded = true; auto l3 = DetectAdapters( Pc(), o ); CHECK( By( l3, "GameLink" ) && By( l3, "GameLink" )->cls == AdapterClass::Excluded && !By( l3, "GameLink" )->note.empty() );
	CHECK( !l.empty() && l[0].recommended && l[0].cls == AdapterClass::Known, "best first" ); size_t firstNonKnown = 0; while ( firstNonKnown < l.size() && l[firstNonKnown].cls == AdapterClass::Known ) firstNonKnown++; for ( size_t i = firstNonKnown; i < l.size(); i++ ) CHECK( l[i].cls != AdapterClass::Known, "known providers are grouped first" );
	// the GameLink address is recognised by IP even when the adapter name says nothing
	std::vector<AdapterAddr> raw = { A( "Ethernet 5", "Wintun Userspace Tunnel", "10.77.0.7", 16 ) }; DetectOptions own; own.ownIps = { "10.77.0.7" }; CHECK( DetectAdapters( raw, own ).empty(), "own virtual-LAN address excluded by IP" ); CHECK( DetectAdapters( raw ).size() == 1, "(without ownIps a Wintun tunnel counts as virtual)" );
	// unknown name, Hamachi/Radmin address ranges
	CHECK( DetectAdapters( { A( "Ethernet 9", "Some Adapter", "25.9.9.9", 8 ) } )[0].provider == "Hamachi" ); CHECK( DetectAdapters( { A( "Ethernet 9", "Some Adapter", "26.9.9.9", 8 ) } )[0].provider == "Radmin VPN" );
	CHECK( DetectAdapters( { A( "Intel Laptop Ethernet", "Intel", "192.168.0.9", 24 ) } ).empty(), "\"Laptop\" is not \"TAP\"" ); CHECK( DetectAdapters( { A( "MyNet", "Contoso VPN Client Adapter", "172.31.5.5", 24 ) } ).size() == 1, "generic VPN adapters are compatible" );
	CHECK( DetectAdapters( { A( "x", "y", "not-an-ip", 24 ), A( "x", "y", "0.0.0.0", 0 ) } ).empty(), "garbage addresses skipped" );
	Json j; CHECK( ParseJson( AdaptersToJson( l ), j ) && j.type == Json::Arr && j.a.size() == l.size() && j.a[0].str( "provider" ) == l[0].provider );
	printf( "matching a saved network to an adapter survives an IP change\n" );
	auto pc2 = Pc(); for ( auto &a : pc2 ) if ( a.name.rfind( "ZeroTier", 0 ) == 0 ) a.ip = "10.147.17.99"; auto l4 = DetectAdapters( pc2 ); auto *f = FindAdapterFor( l4, "ZeroTier One [8056c2e21c000001]", "ZeroTier" ); CHECK( f && f->ip == "10.147.17.99", "found by name, new IP" );
	f = FindAdapterFor( l4, "renamed adapter", "ZeroTier" ); CHECK( f && f->ip == "10.147.17.99", "found by provider" ); CHECK( FindAdapterFor( l4, "GameLink", "" ) == nullptr, "never the excluded GameLink adapter" ); CHECK( FindAdapterFor( l4, "nothing", "" ) == nullptr );
	std::vector<AdapterAddr> two = { A( "ZeroTier One [a]", "ZeroTier Virtual Port", "10.1.1.1", 24, false ), A( "ZeroTier One [b]", "ZeroTier Virtual Port", "10.2.2.2", 24 ) }; f = FindAdapterFor( DetectAdapters( two ), "", "ZeroTier" ); CHECK( f && f->ip == "10.2.2.2", "prefers the connected one" );
	CHECK( OnLink( *By( l, "ZeroTier One [8056c2e21c000001]" ), "10.147.17.200" ), "same /24" ); CHECK( !OnLink( *By( l, "WireGuard" ), "10.9.0.3" ), "a /32 has no neighbours" ); CHECK( OnLink( *By( l, "Radmin VPN" ), "26.200.1.1" ), "/8" );
	CHECK( !OnLink( *By( l, "ZeroTier One [8056c2e21c000001]" ), "10.147.18.1" ) );
	printf( "what the host may advertise\n" ); std::string why; auto h = HostAddressesFor( By( l, "ZeroTier One [8056c2e21c000001]" ), why ); CHECK( h == std::vector<std::string>( { "10.147.17.5" } ) );
	h = HostAddressesFor( By( l, "Hotshare" ), why ); CHECK( h.empty() && why.find( "not connected" ) != std::string::npos ); h = HostAddressesFor( By( l, "Local Area Connection" ), why ); CHECK( h.empty() && why.find( "still starting" ) != std::string::npos ); h = HostAddressesFor( nullptr, why ); CHECK( h.empty() && !why.empty() );
	VlanAdapter ex; ex.cls = AdapterClass::Excluded; ex.up = ex.ready = true; ex.name = "x"; ex.note = "n"; CHECK( HostAddressesFor( &ex, why ).empty() );
}
static void TestEndpoints() {
	printf( "manual address entry\n" ); VlanEndpoint e; std::string err;
	CHECK( ParseVlanEndpoint( "10.147.17.5:47620", 1, e, err ) && e.ip == "10.147.17.5" && e.port == 47620 ); CHECK( ParseVlanEndpoint( "  10.147.17.5  ", kDefaultServerPort, e, err ) && e.port == kDefaultServerPort, "default port" ); CHECK( ParseVlanEndpoint( "25.4.9.1:5000", 1, e, err ) && e.port == 5000, "public-class VPN ranges are fine" );
	const char *bad[] = { "", "   ", "10.1.2", "10.1.2.3.4", "010.1.1.1", "10.1.1.256", "myhost.zerotier", "10.1.1.1:0", "10.1.1.1:65536", "10.1.1.1:abc", "10.1.1.1:", "[::1]:5", "fe80::1", "127.0.0.1", "0.0.0.0", "169.254.1.1", "224.0.0.1", "255.255.255.255", "10.1.1.1 :5", "-1.1.1.1", "1.1.1.1/24" };
	for ( auto *b : bad ) { err.clear(); CHECK( !ParseVlanEndpoint( b, kDefaultServerPort, e, err ) && !err.empty(), "accepted or silent: \"%s\"", b ); }
	ParseVlanEndpoint( "myhost", 1, e, err ); CHECK( err.find( "IPv4" ) != std::string::npos, "hostnames get a helpful message" ); ParseVlanEndpoint( "127.0.0.1", 1, e, err ); CHECK( err.find( "this PC" ) != std::string::npos );
	CHECK( InCidr( "10.77.3.4", "10.77.0.0/16" ) && !InCidr( "10.78.3.4", "10.77.0.0/16" ) && InCidr( "1.2.3.4", "0.0.0.0/0" ) && !InCidr( "1.2.3.4", "garbage" ) && !InCidr( "1.2.3.4", "1.2.3.4/33" ) );
}
static void TestServers() {
	printf( "server ranking and failover\n" ); ServerSet s; std::string err; CHECK( s.Add( "10.0.0.1", 47620, err ) && s.Add( "10.0.0.2", 47620, err ) && s.Add( "10.0.0.3", 47620, err ) && s.Add( "10.0.0.1", 47620, err ) && s.All().size() == 3, "duplicate ignored" );
	CHECK( !s.Add( "nope", 1, err ) && !err.empty() ); CHECK( !s.Add( "127.0.0.1", 47620, err ) ); int64_t now = 100000; ServerEntry b; CHECK( s.Best( now, b ), "untested servers are tried" );
	s.ProbeAll( [&]( const ServerEntry &e, int &rtt ) { if ( e.ip == "10.0.0.1" ) { rtt = 80; return true; } if ( e.ip == "10.0.0.2" ) { rtt = 20; return true; } return false; }, now );
	CHECK( s.Best( now, b ) && b.ip == "10.0.0.2", "fastest reachable first" ); auto r = s.Ranked( now ); CHECK( r[0].ip == "10.0.0.2" && r[1].ip == "10.0.0.1" && r[2].ip == "10.0.0.3" );
	ServerEntry n; CHECK( s.Failover( "10.0.0.2:47620", now, n ) && n.ip == "10.0.0.1", "the active server died: next fastest" ); CHECK( s.Failover( "10.0.0.1:47620", now, n ) == false || n.ip != "10.0.0.1", "never returns the one that failed" );
	ServerSet t; t.Add( "10.0.0.1", 1, err ); t.ProbeAll( []( const ServerEntry &, int & ) { return false; }, now ); CHECK( !t.Best( now, b ), "everything down and inside its back-off: nothing to offer" ); CHECK( t.Best( now + ServerSet::BackoffMs( 1 ), b ), "retried after the back-off" );
	t.ProbeAll( []( const ServerEntry &, int &rtt ) { rtt = 5; return true; }, now + 5000 ); CHECK( t.Best( now + 5000, b ) && t.All()[0].fails == 0, "recovers" );
	CHECK( ServerSet::BackoffMs( 0 ) == 0 && ServerSet::BackoffMs( 1 ) == 1000 && ServerSet::BackoffMs( 2 ) == 2000 && ServerSet::BackoffMs( 7 ) == 60000 && ServerSet::BackoffMs( 50 ) == 60000 );
	ServerSet u; for ( int i = 1; i <= 16; i++ ) CHECK( u.Add( "10.0.1." + std::to_string( i ), 1, err ) ); CHECK( !u.Add( "10.0.1.99", 1, err ) ); CHECK( u.Remove( "10.0.1.1:1" ) && !u.Remove( "10.0.1.1:1" ) );
	ServerSet w; w.Add( "10.0.0.1", 1, err ); w.Add( "10.0.0.2", 1, err ); w.RecordProbe( "10.0.0.1:1", true, 10, now ); w.RecordProbe( "10.0.0.2:1", false, -1, now ); ServerEntry nx; CHECK( !w.Failover( "10.0.0.1:1", now, nx ), "only a server inside its back-off is left" );
}
static int Listen( int &port ) { int s = socket( AF_INET, SOCK_STREAM, 0 ); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl( INADDR_LOOPBACK ); bind( s, (sockaddr *)&a, sizeof a ); listen( s, 8 ); socklen_t l = sizeof a; getsockname( s, (sockaddr *)&a, &l ); port = ntohs( a.sin_port ); return s; }
static void TestTcp() {
	printf( "real TCP probe\n" ); int port; int ls = Listen( port ); auto r = TcpConnect( "127.0.0.1", port, 2000 ); CHECK( r.outcome == ConnectOutcome::Connected && r.rttMs >= 0, "%d %s", int( r.outcome ), r.detail.c_str() );
	r = TcpConnect( "127.0.0.1", port, 2000, "127.0.0.1" ); CHECK( r.outcome == ConnectOutcome::Connected, "from a chosen source address" ); r = TcpConnect( "127.0.0.1", port, 2000, "10.254.254.1" ); CHECK( r.outcome == ConnectOutcome::SourceBindFailed, "source address not on this PC: %d", int( r.outcome ) );
	close( ls ); r = TcpConnect( "127.0.0.1", port, 2000 ); CHECK( r.outcome == ConnectOutcome::Refused && r.osError != 0, "closed port: %d", int( r.outcome ) ); r = TcpConnect( "nonsense", 80, 100 ); CHECK( r.outcome == ConnectOutcome::BadAddress ); r = TcpConnect( "10.1.1.1", 0, 100 ); CHECK( r.outcome == ConnectOutcome::BadAddress );
	r = TcpConnect( "10.255.254.253", 47620, 300 ); CHECK( r.outcome != ConnectOutcome::Connected && r.outcome != ConnectOutcome::BadAddress, "an address nobody serves is never reported as connected: %d (%s)", int( r.outcome ), r.detail.c_str() );   // which failure it is (timeout / no route / reset) depends on the network the test runs in
}
struct Probe { int calls = 0; std::string lastSrc; ConnectResult res; ConnectFn Fn() { return [this]( const std::string &, int, int, const std::string &s ) { calls++; lastSrc = s; return res; }; } };
static const DiagStep *Find( const std::vector<DiagStep> &s, const char *id ) { for ( auto &x : s ) if ( x.id == id ) return &x; return nullptr; }
static void TestDiag() {
	printf( "connection diagnostics\n" ); auto adapters = DetectAdapters( Pc() ); const std::string zt = "ZeroTier One [8056c2e21c000001]"; Probe p; p.res.outcome = ConnectOutcome::Connected; p.res.rttMs = 23;
	DiagInput in; in.adapters = adapters; in.adapterName = zt; in.targetIp = "10.147.17.9"; in.localIps = { "10.147.17.5", "192.168.1.20" };
	auto s = DiagnoseConnection( in, p.Fn() ); CHECK( p.calls == 1 && p.lastSrc == "10.147.17.5", "tested FROM the VPN adapter's address (%s)", p.lastSrc.c_str() ); CHECK( Find( s, "adapter" )->level == DiagLevel::Ok && Find( s, "route" )->level == DiagLevel::Ok && Find( s, "tcp" )->level == DiagLevel::Ok );
	CHECK( Find( s, "udp" ) && Find( s, "udp" )->level == DiagLevel::Info && Find( s, "udp" )->detail.find( "Not verified" ) != std::string::npos, "UDP is never claimed" ); CHECK( Verdict( s ).find( "UDP" ) != std::string::npos );
	Json j; CHECK( ParseJson( StepsToJson( s ), j ) && j.type == Json::Arr && j.a.size() == s.size() );
	in.adapterName = ""; p = Probe(); p.res.outcome = ConnectOutcome::Connected; s = DiagnoseConnection( in, p.Fn() ); CHECK( p.calls == 1 && p.lastSrc.empty() && Find( s, "adapter" )->level == DiagLevel::Info, "manual entry works without an adapter" );
	in.adapterName = "No Such VPN"; p = Probe(); s = DiagnoseConnection( in, p.Fn() ); CHECK( p.calls == 0 && Find( s, "adapter" )->level == DiagLevel::Fail && Verdict( s ).find( "not on this PC" ) != std::string::npos, "missing adapter: no connection attempted" );
	in.adapterName = "Hotshare"; p = Probe(); s = DiagnoseConnection( in, p.Fn() ); CHECK( p.calls == 0 && Find( s, "adapter" )->level == DiagLevel::Fail, "disconnected adapter" );
	in.adapterName = "Local Area Connection"; p = Probe(); s = DiagnoseConnection( in, p.Fn() ); CHECK( p.calls == 0 && Find( s, "adapter" )->level == DiagLevel::Warn, "adapter still starting" );
	in.adapterName = zt; in.targetIp = "10.147.17.5"; p = Probe(); s = DiagnoseConnection( in, p.Fn() ); CHECK( p.calls == 0 && Find( s, "target" )->detail.find( "THIS PC" ) != std::string::npos, "own address" );
	in.targetIp = "10.77.0.1"; p = Probe(); p.res.outcome = ConnectOutcome::Timeout; s = DiagnoseConnection( in, p.Fn() ); CHECK( Find( s, "target" ) && Find( s, "target" )->detail.find( "own virtual LAN" ) != std::string::npos && p.calls == 1, "GameLink's own LAN address is flagged, not confused with the VPN" );
	in.targetIp = "10.200.1.1"; p = Probe(); p.res.outcome = ConnectOutcome::Connected; s = DiagnoseConnection( in, p.Fn() ); CHECK( Find( s, "route" )->level == DiagLevel::Warn && Find( s, "route" )->detail.find( "outside" ) != std::string::npos, "off-link target" );
	in.targetIp = "192.168.1.50"; s = DiagnoseConnection( in, p.Fn() ); CHECK( Find( s, "route" )->detail.find( "different adapter" ) == std::string::npos, "(physical NICs are not in the VPN list, so this is just off-link)" );
	{ DetectOptions o; o.includeOther = true; DiagInput d2 = in; d2.adapters = DetectAdapters( Pc(), o ); d2.targetIp = "192.168.1.50"; s = DiagnoseConnection( d2, p.Fn() ); CHECK( Find( s, "route" )->detail.find( "different adapter" ) != std::string::npos, "target on another adapter's network" ); }
	in.targetIp = "10.147.17.9";
	p = Probe(); p.res.outcome = ConnectOutcome::Refused; p.res.osError = 111; s = DiagnoseConnection( in, p.Fn() ); CHECK( Find( s, "tcp" )->level == DiagLevel::Warn && Find( s, "tcp" )->detail.find( "network path works" ) != std::string::npos && Verdict( s ).rfind( "Almost", 0 ) == 0, "refused = path OK, server not running" );
	p = Probe(); p.res.outcome = ConnectOutcome::Timeout; s = DiagnoseConnection( in, p.Fn() ); CHECK( Find( s, "tcp" )->level == DiagLevel::Fail && Find( s, "tcp" )->detail.find( "Firewall" ) != std::string::npos && Verdict( s ).rfind( "Not working", 0 ) == 0, "timeout points at firewall/offline" );
	p = Probe(); p.res.outcome = ConnectOutcome::Unreachable; p.res.osError = 101; s = DiagnoseConnection( in, p.Fn() ); CHECK( Find( s, "tcp" )->level == DiagLevel::Fail && Find( s, "tcp" )->detail.find( "route" ) != std::string::npos );
	p = Probe(); p.res.outcome = ConnectOutcome::SourceBindFailed; p.res.detail = "this PC no longer has the address"; s = DiagnoseConnection( in, p.Fn() ); CHECK( Find( s, "tcp" )->level == DiagLevel::Fail && Find( s, "tcp" )->detail.find( "Reconnect" ) != std::string::npos );
	in.targetIp = "garbage"; p = Probe(); s = DiagnoseConnection( in, p.Fn() ); CHECK( p.calls == 0 && Find( s, "target" )->level == DiagLevel::Fail );
	// end to end with the real probe against a real listener on loopback (no adapters involved)
	int port; int ls = Listen( port ); DiagInput lo; lo.targetIp = "127.0.0.1"; lo.targetPort = port; ConnectFn real = []( const std::string &ip, int pt, int to, const std::string &src ) { return TcpConnect( ip, pt, to, src ); };
	s = DiagnoseConnection( lo, real ); CHECK( Find( s, "target" ) && Find( s, "target" )->level == DiagLevel::Fail, "loopback is refused as a peer address even if a server is listening" ); close( ls );
}
static void TestStore() {
	printf( "saved networks and recent peers\n" ); VlanStore st; SavedNetwork n; n.id = "net-abc123"; n.name = "Friday \"LAN\" \xC3\xA9"; n.adapterName = "ZeroTier One [x]"; n.provider = "ZeroTier"; n.invite = "GL1:abc"; n.servers = { "10.147.17.5:47620", "10.147.17.6", "10.147.17.5:47620" }; std::string err;
	CHECK( st.PutNetwork( n, err ), "%s", err.c_str() ); CHECK( st.Network( n.id )->servers == std::vector<std::string>( { "10.147.17.5:47620", "10.147.17.6:47620" } ), "validated, defaulted and de-duplicated" );
	SavedNetwork bad = n; bad.servers = { "10.0.0.1", "not-an-ip" }; CHECK( !st.PutNetwork( bad, err ) && err.find( "not-an-ip" ) != std::string::npos ); bad = n; bad.id = "has space"; CHECK( !st.PutNetwork( bad, err ) ); bad = n; bad.id = ""; CHECK( !st.PutNetwork( bad, err ) );
	n.name = "renamed"; CHECK( st.PutNetwork( n, err ) && st.Networks().size() == 1 && st.Network( n.id )->name == "renamed", "replace by id" ); st.TouchNetwork( n.id, 555 ); CHECK( st.Network( n.id )->lastUsedMs == 555 );
	for ( int i = 0; i < 31; i++ ) { SavedNetwork m; m.id = "n" + std::to_string( i ); CHECK( st.PutNetwork( m, err ) ); } SavedNetwork over; over.id = "overflow"; CHECK( !st.PutNetwork( over, err ) && err.find( "32" ) != std::string::npos ); CHECK( st.RemoveNetwork( "n0" ) && !st.RemoveNetwork( "n0" ) && st.PutNetwork( over, err ) );
	printf( "a peer is its key, not its IP\n" ); VlanStore p; p.NotePeer( "KEY-bob", "10.147.17.9", 47620, "Bob", 1000 ); p.NotePeer( "KEY-cleo", "10.147.17.10", 47620, "Cleo", 2000 ); p.NotePeer( "KEY-bob", "10.147.17.77", 47620, "", 3000 );
	CHECK( p.Peers().size() == 2 && p.Peers()[0].key == "KEY-bob" && p.Peers()[0].ip == "10.147.17.77" && p.Peers()[0].name == "Bob", "Bob came back with a new IP: one entry, name kept, newest first" );
	p.NotePeer( "", "10.147.17.55", 47620, "typed by hand", 4000 ); p.NotePeer( "", "10.147.17.55", 47620, "", 4500 ); CHECK( p.Peers().size() == 3, "key-less peers are keyed by address" ); p.NotePeer( "KEY-dan", "10.147.17.55", 47620, "Dan", 5000 ); CHECK( p.Peers().size() == 3 && p.Peers()[0].key == "KEY-dan", "learning the key merges the hand-typed entry" );
	p.NotePeer( "KEY-x", "bad", 1, "x", 6000 ); CHECK( p.Peers().size() == 3, "invalid IP ignored" ); for ( int i = 0; i < 100; i++ ) p.NotePeer( "K" + std::to_string( i ), "10.9.9." + std::to_string( i + 1 ), 47620, "p", 10000 + i ); CHECK( p.Peers().size() == 64 && p.Peers()[0].key == "K99", "bounded, newest kept" );
	printf( "persistence\n" ); std::string path = "/tmp/extvlan_store_test/vlan.json"; std::remove( path.c_str() ); VlanStore a( path ); CHECK( a.Load(), "no file yet is normal" ); a.PutNetwork( n, err ); a.NotePeer( "KEY-bob", "10.147.17.9", 47620, "B\"ob\n", 1000 ); CHECK( a.Save( err ), "%s", err.c_str() );
	VlanStore b( path ); CHECK( b.Load() && b.Networks().size() == 1 && b.Networks()[0].name == "renamed" && b.Networks()[0].invite == "GL1:abc" && b.Networks()[0].autoReconnect && b.Peers().size() == 1 && b.Peers()[0].name == "B\"ob\n", "round trip" ); CHECK( std::ifstream( path + ".tmp" ).good() == false, "no temp file left" );
	{ std::ofstream f( path, std::ios::trunc ); f << "{{{ not json"; } VlanStore c( path ); CHECK( !c.Load() && c.Networks().empty(), "corrupt file: starts clean" ); CHECK( std::ifstream( path + ".bad" ).good(), "and the bad file is kept" );
	VlanStore d; CHECK( d.FromJson( "{\"networks\":[{\"id\":\"ok\",\"servers\":[\"10.1.1.1:5\",\"junk\"]},{\"id\":\"bad id\"},5,{\"id\":\"ok2\",\"auto\":false}],\"peers\":[{\"ip\":\"x\"},{\"ip\":\"10.2.2.2\",\"port\":99999,\"key\":\"k\"}]}" ) );
	CHECK( d.Networks().size() == 2 && d.Network( "ok" )->servers == std::vector<std::string>( { "10.1.1.1:5" } ) && !d.Network( "ok2" )->autoReconnect && d.Peers().size() == 1 && d.Peers()[0].port == kDefaultServerPort, "bad entries skipped, good ones kept" );
}
int main() { TestDetect(); TestEndpoints(); TestServers(); TestTcp(); TestDiag(); TestStore(); printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0; }

#include <gl/builtin_host.h>
#include <gl/firewall.h>
#include <gl/netaddr.h>
#include <algorithm>

namespace gl::svc {
static std::string Trim( const std::string &s ) { size_t a = s.find_first_not_of( " \t\r\n" ), b = s.find_last_not_of( " \t\r\n" ); return a == std::string::npos ? "" : s.substr( a, b - a + 1 ); }

bool BuiltinHost::Start( const std::string &publicHostIn, bool useUpnp, BuiltinHostResult &out, std::string &err, const std::vector<std::string> &vlanIps ) {
	Stop(); out = BuiltinHostResult();
	if ( o_.serverExe.empty() ) { err = "the built-in server (gamelink-server.exe) is not installed"; return false; }
	if ( !o_.spawn ) { err = "the built-in server cannot be started on this system"; return false; }
	std::string publicHost = Trim( publicHostIn ), upnpIp, mapWarning;

	// 1. The router: our public address, and the ports opened for friends. Only worth opening when the address is really public.
	if ( useUpnp ) {
		upnp_ = std::make_unique<Upnp>( o_.upnp ); std::string uerr;
		if ( upnp_->Discover( uerr ) ) {
			upnpIp = upnp_->ExternalIp(); Log( "UPNP router found, external address " + upnpIp );
			if ( net::IsPublicStr( upnpIp ) ) {
				std::string merr; bool any = upnp_->Map( ServerPortMaps( o_.ports ), merr ); out.upnpMapped = any;
				if ( !any ) mapWarning = "Your router refused to open the ports automatically (UPnP). Friends outside your network cannot join until you forward TCP " + std::to_string( o_.ports.http ) + " and UDP " + std::to_string( o_.ports.stun ) + "-" + std::to_string( o_.ports.relay ) + " (and TCP " + std::to_string( o_.ports.relay ) + ") to this PC.";
				else if ( !merr.empty() ) mapWarning = "Some ports could not be opened automatically on your router (" + merr + "). Joining may be slower or fail for some friends.";
				if ( !merr.empty() ) Log( "UPNP " + merr );
			}
		} else { Log( "UPNP unavailable: " + uerr ); upnp_.reset(); }
	}

	// 2. Which addresses do we give out?
	std::string ip = upnpIp;
	if ( ValidPublicHost( publicHost ) ) {
		ip = o_.resolve ? o_.resolve( publicHost ) : ResolveIPv4( publicHost );
		if ( !upnpIp.empty() && !net::IsPublicStr( upnpIp ) ) ip = upnpIp;   // the router says we are behind CGNAT / another router: that beats a name
	}
	std::vector<std::string> lan = o_.localIPv4s ? o_.localIPv4s() : std::vector<std::string>();
	if ( upnp_ && !upnp_->LocalIp().empty() ) lan.push_back( upnp_->LocalIp() );   // BuildAdvert drops loopback and duplicates
	std::vector<std::string> vlan, vlanSkipped;   // never advertise an address this PC does not have (adapter still starting, IP changed, typo): the host would hand friends a dead address
	for ( auto &v : vlanIps ) { if ( std::find( lan.begin(), lan.end(), v ) != lan.end() ) vlan.push_back( v ); else vlanSkipped.push_back( v ); }
	Advert a = BuildAdvert( publicHost, ip, lan, o_.ports, vlan );
	for ( auto &v : vlanSkipped ) a.warnings.push_back( "The virtual-network address " + v + " is not assigned to this PC right now (is the VPN connected?), so it was not given to your friends." );
	if ( a.inviteServers.empty() ) { err = "GameLink could not find a network address to give your friends. Connect this PC to a network and try again."; Stop(); return false; }
	if ( !mapWarning.empty() ) a.warnings.push_back( mapWarning );

	// 3. Windows Firewall: inbound for gamelink-server.exe only (the builder refuses any other program). Failure is a warning.
	if ( o_.runNetsh ) {
		std::vector<std::string> argv; std::string ferr, nout;
		if ( firewall::BuildDeleteRule( o_.firewallRule, argv, ferr ) ) o_.runNetsh( argv, nout );   // a leftover from a crash would otherwise be duplicated
		if ( firewall::BuildAddServerRule( o_.firewallRule, o_.serverExe, argv, ferr ) && o_.runNetsh( argv, nout ) ) rule_ = o_.firewallRule;
		else { Log( "FIREWALL-ERROR server rule: " + ferr + nout ); a.warnings.push_back( "GameLink could not add its Windows Firewall rule, so Windows may block friends from connecting." ); }
	}

	// 4. The server itself.
	server_ = std::make_unique<EmbeddedServer>( o_.spawn );
	if ( !server_->Start( o_.serverExe, o_.ports, a, err, o_.readyMs ) ) { Stop(); return false; }
	Log( "built-in server running; invite addresses: " + [&] { std::string s; for ( auto &x : a.inviteServers ) s += ( s.empty() ? "" : "," ) + x; return s; }() );
	out.servers = { a.localServer }; out.inviteServers = a.inviteServers; out.warnings = a.warnings;
	out.reachableFromInternet = a.reachableFromInternet; out.publicHost = a.publicHost; out.firewallRule = rule_;
	return true;
}

void BuiltinHost::Stop() {
	server_.reset();        // kills the child
	if ( upnp_ ) { upnp_->Release(); upnp_.reset(); }
	if ( !rule_.empty() && o_.runNetsh ) { std::vector<std::string> argv; std::string e, nout; if ( firewall::BuildDeleteRule( rule_, argv, e ) ) o_.runNetsh( argv, nout ); }
	rule_.clear();
}
}

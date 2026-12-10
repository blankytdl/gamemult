// Everything "Host" needs when the player has no server of their own, behind one object:
//   UPnP (find the router, open the server's ports) -> work out the addresses friends should use -> Windows Firewall rule
//   -> start gamelink-server.exe.   Stop() undoes all of it in reverse (child killed, ports closed, rule removed).
// Portable and unit-tested on Linux with a fake router / spawner / netsh; the Windows service only injects the real ones.
// Best effort by design: no UPnP, no public address or a refused firewall rule become *warnings* the host sees, not failures.
// The only hard failures are "no usable address to give friends" and "the server would not start".
#pragma once
#include <gl/embedded_server.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace gl::svc {
struct BuiltinHostOptions {
	std::string serverExe;                                              // gamelink-server.exe; empty = not installed
	Spawner spawn;                                                      // Windows: CreateProcess inside a kill-on-close job
	ServerPorts ports;
	UpnpOptions upnp;                                                   // tests point ssdp at a fake router
	std::function<std::vector<std::string>()> localIPv4s;               // this PC's IPv4 addresses
	std::function<bool( const std::vector<std::string> &argv, std::string &out )> runNetsh;   // empty = no firewall handling
	std::function<std::string( const std::string & )> resolve;          // DNS name -> IPv4 ("" = fail); default ResolveIPv4
	std::function<void( const std::string & )> log;
	std::string firewallRule = "GameLink Server";
	int readyMs = 8000;
};

struct BuiltinHostResult {
	std::vector<std::string> servers;          // what the host's own engine connects to: {"127.0.0.1:<http>"}
	std::vector<std::string> inviteServers;    // what goes into the invite (public address first, then LAN)
	std::vector<std::string> warnings;         // plain-language problems for the host
	bool reachableFromInternet = false;
	std::string publicHost;                    // address friends on the internet use ("" if none)
	std::string firewallRule;                  // "" if none was added
	bool upnpMapped = false;
};

class BuiltinHost {
public:
	explicit BuiltinHost( BuiltinHostOptions o ) : o_( std::move( o ) ) {}
	~BuiltinHost() { Stop(); }
	// publicHost: what the player typed in Settings ("" = none, trimmed here). useUpnp=false skips the router entirely.
	// vlanIps (External VLAN): the virtual-network adapter addresses the host asked to advertise. Only those really assigned to this PC (localIPv4s) are used; the rest become a warning.
	bool Start( const std::string &publicHost, bool useUpnp, BuiltinHostResult &out, std::string &err, const std::vector<std::string> &vlanIps = {} );
	void Stop();                               // safe to call twice; always leaves nothing behind
	bool Running() const { return server_ && server_->Running(); }
	const std::string &FirewallRule() const { return rule_; }
	const ServerPorts &Ports() const { return o_.ports; }
private:
	void Log( const std::string &s ) const { if ( o_.log ) o_.log( s ); }
	BuiltinHostOptions o_; std::unique_ptr<Upnp> upnp_; std::unique_ptr<EmbeddedServer> server_; std::string rule_;
};
}

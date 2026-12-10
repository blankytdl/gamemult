// The built-in host server: pressing Host starts GameLink's own signaling + STUN + TURN + CA server (the same
// gamelink-server binary the standalone deployment uses) on the host's PC, so nobody has to rent or configure a server.
// Friends join through the host's address(es) carried in the invite. This file holds the portable parts:
//   - working out which addresses to advertise (public first, then LAN) and what warnings the host must see,
//   - the server's command line,
//   - starting it through an injected Spawner (Windows: CreateProcess inside a kill-on-close job) and waiting until it answers.
// Nothing here talks to any third-party service.
#pragma once
#include <gl/upnp.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace gl::svc {
// Fixed, unusual ports: stable for router rules and firewall; a second host on the same PC fails loudly instead of silently moving.
struct ServerPorts { int http = 47620 /*tcp*/, stun = 47621 /*udp*/, turn = 47622 /*udp*/, relay = 47623 /*udp+tcp*/; };

class ChildProcess { public: virtual ~ChildProcess() = default; virtual bool Alive() = 0; virtual void Kill() = 0; virtual std::string LogTail() { return ""; } /* last lines the child wrote, for error messages */ };
using Spawner = std::function<std::unique_ptr<ChildProcess>( const std::vector<std::string> &argv, std::string &err )>;

struct Advert {
	std::string localServer;                  // "127.0.0.1:<http>": the host's own client talks to its own server here
	std::vector<std::string> inviteServers;   // goes into the invite: public address first (if reachable), then LAN addresses; 0-6 entries
	std::string stun, turn, relayIp;          // what the server tells clients (STUN list may hold several addresses)
	std::string publicHost;                   // the address friends on the internet use, or empty
	bool reachableFromInternet = false;
	std::vector<std::string> warnings;        // plain-language problems the host should see
};
// publicHost: IPv4 literal or DNS name the host typed ("" = none); publicIp: the IPv4 known for it (UPnP / resolved) or "".
// lanIps: this PC's IPv4 addresses (any; unusable ones are filtered out).
// vlanIps (External VLAN): addresses of the virtual-network adapter the host chose (ZeroTier, Packet Raft, Hotshare, Radmin, Hamachi, ...). The caller must already have
// checked that each one is assigned to this PC. They are advertised FIRST and EVEN IF they look "public" (Hamachi 25.x and Radmin 26.x do), they are not limited by the
// 3-address LAN cap, when the host has no public address the relay address becomes the first of them (a home-LAN address means nothing to a player in another home), and the "no public address" warnings
// (which are about the internet, not about the VPN) are not raised. Empty = behaviour unchanged.
Advert BuildAdvert( const std::string &publicHost, const std::string &publicIp, const std::vector<std::string> &lanIps, const ServerPorts &p, const std::vector<std::string> &vlanIps = {} );
std::vector<std::string> BuildServerArgv( const std::string &exe, const ServerPorts &p, const Advert &a );
std::vector<PortMap> ServerPortMaps( const ServerPorts &p );   // what the router has to forward
bool ValidPublicHost( const std::string &h );                  // IPv4 literal or DNS name, no port/path/space
std::string ResolveIPv4( const std::string &host );            // "" on failure

class EmbeddedServer {
public:
	explicit EmbeddedServer( Spawner s ) : spawn_( std::move( s ) ) {}
	~EmbeddedServer() { Stop(); }
	// Starts the server and returns once GET /v1/ping on 127.0.0.1 answers (or fails with a reason the player can read).
	bool Start( const std::string &exe, const ServerPorts &p, const Advert &a, std::string &err, int readyMs = 8000 );
	void Stop();
	bool Running() const { return proc_ && proc_->Alive(); }
private:
	Spawner spawn_; std::unique_ptr<ChildProcess> proc_;
};
}

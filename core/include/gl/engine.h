// GameLink engine: the whole "Host" / "Join" flow behind two calls.
//   Host(servers)  -> picks the fastest reachable server, starts the transport and a host session, returns an invite code.
//   Join(invite)   -> reads the invite (servers, pinned CA, host key), picks the fastest reachable server from it,
//                     refuses a server whose CA differs from the invite, starts the transport and joins the session.
// Server choice measures real round trips; unreachable/blackholed servers (e.g. foreign ones when only domestic
// internet works) just time out and are skipped. Nothing outside the invite's own servers is ever contacted.
#pragma once
#include <gl/invite.h>
#include <gl/session.h>
#include <gl/transport.h>
#include <memory>
#include <string>
#include <vector>

namespace gl {
struct ServerProbe { std::string hostPort; int rttMs = -1; bool reachable = false; };
// Probes every server in parallel (median of `samples` GET /v1/ping); reachable ones first by ascending RTT.
std::vector<ServerProbe> ProbeServers( const std::vector<std::string> &servers, int samples = 3, int perTryMs = 1500 );

struct EngineOptions {
	std::string identityPath;                // empty = ephemeral identity
	vlan::Config router;                     // virtual network settings (profile, mtu, limits)
	int inviteValiditySec = 24 * 3600;       // 0 = invites never expire
	std::function<void( const std::string & )> onEvent;   // forwards session events + "SERVER <host:port> <rtt>ms"
	bool relayOnly = false;
	// host: called with the chosen server's host:port before connecting. Fill pinCaHex to require that CA key (a server the user has verified); return false (err set) to refuse it. Empty = trust what the server presents, as before.
	std::function<bool( const std::string &hostPort, std::string &pinCaHex, std::string &err )> serverPin;
	std::string password;                    // host: required of joiners (empty = open); join: the password to present
	bool requireApproval = false;            // host: every joiner waits for Approve()/Deny()
	int revocationPollMs = 30000;
	std::string tcpRelay = "auto";           // "auto" | "always" | "never": relay over a TLS/TCP tunnel when UDP is blocked
	// Host only: servers written into the invite when they differ from the ones this engine connects to. The built-in host server is
	// reached by its own client on 127.0.0.1, but friends need the public / LAN addresses. Empty = the invite carries `servers` as given.
	std::vector<std::string> advertiseServers;
};
class Engine {
public:
	Engine( vlan::PacketIO &io, EngineOptions o );
	~Engine();
	bool Host( const std::vector<std::string> &servers, std::string &inviteCode, std::string &err );
	bool Join( const std::string &inviteCode, std::string &err );
	void Leave();
	void SetAdvertiseServers( std::vector<std::string> s ) { o_.advertiseServers = std::move( s ); }   // before Host()
	std::string MyId() const { return t_.MyId(); }
	vlan::Session *session() { return s_.get(); }
	Transport &transport() { return t_; }
private:
	bool StartTransport( const std::string &hostPort, const std::string &pinCa, std::string &err );
	vlan::PacketIO &io_; EngineOptions o_; Transport t_; std::unique_ptr<vlan::Session> s_; bool active_ = false;
};
}

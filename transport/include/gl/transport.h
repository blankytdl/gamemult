// GameLink client transport: one authenticated peer-to-peer endpoint on GameNetworkingSockets (standalone,
// patched to require GameLink-CA certificates; no Steam). Handles identity, pinned-CA verification,
// certificate + relay-credential provisioning and refresh, signaling, connections, messages and live stats.
// One Transport per process (GameNetworkingSockets is a process-wide singleton).
#pragma once
#include <steam/steamnetworkingsockets.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <gl/tunnel.h>
#include <mutex>
#include <string>
#include <thread>
#include "identity.h"

namespace gl {
struct TransportOptions {
	std::string host; int port = 8443;       // signaling server (from the invite)
	std::string identityPath;                // empty = ephemeral identity
	std::string pinnedCaPubHex;              // CA key from the invite; the server's CA must match or Start() fails
	bool useTurn = true, relayOnly = false;  // relayOnly forces the TURN relay (tests / blocked direct paths)
	int refreshPercent = 50;                 // refresh certs/credentials after this % of their lifetime
	int httpTimeoutMs = 4000;
	std::string tcpRelay = "auto";           // UDP-blocked networks: "auto" (use the TLS tunnel only if UDP does not work), "always", "never"
	int revocationPollMs = 30000;            // how often the CA-signed revocation list is refreshed
	int peerTimeoutMs = 5000;                // a silent peer is declared gone after this long (game sessions need fast leave detection)
};
struct PeerStats { int pingMs = -1; float quality = -1; bool relayed = false; float outPacketsPerSec = 0; int pendingBytes = 0; };

class Transport {
public:
	using ConnectedFn = std::function<void( HSteamNetConnection, const std::string &peerHex, bool relayed )>;
	using MessageFn = std::function<void( HSteamNetConnection, const std::string &peerHex, const uint8_t *, size_t )>;
	using ClosedFn = std::function<void( HSteamNetConnection, const std::string &peerHex, const std::string &reason )>;
	Transport(); ~Transport();
	void SetCallbacks( ConnectedFn c, MessageFn m, ClosedFn x );   // call before Start; invoked on the pump thread
	bool Start( const TransportOptions &o, std::string &err );
	void Stop();
	std::string MyId() const { return id_.PublicHex(); }
	bool TunnelActive() const { return tunnel_ != nullptr; }   // relay traffic goes over the TLS tunnel (UDP blocked or forced)
	std::string CaPubHex() const { return caPubHex_; }   // the CA key of the server we connected to (known after Start)
	bool Listen();                                        // accept incoming P2P connections
	HSteamNetConnection Connect( const std::string &peerHex );
	bool Send( HSteamNetConnection c, const void *data, size_t n, bool reliable );   // unreliable never retransmits
	bool GetStats( HSteamNetConnection c, PeerStats &out );
	void Close( HSteamNetConnection c );
	int Refreshes() const { return refreshes_; }
	// Authenticated request to the signaling server (used for friends/presence). Not for game traffic.
	bool ServerRequest( const char *method, const std::string &path, const std::string &body, int &status, std::string &out ) { return Http( method, path, body, status, out, true ); }
	// Revocation: keys the server's CA has revoked (list is CA-signed, verified, and never rolled back).
	bool IsRevoked( const std::string &peerHex ) const;
	bool FetchRevocations();               // normally done by the refresh loop; public for tests
private:
	struct Sig; struct Ctx; friend struct Sig; friend struct Ctx;
	bool Provision( std::string &err );
	void PumpLoop(), PollLoop(), SendLoop(), RefreshLoop();
	void OnStatus( SteamNetConnectionStatusChangedCallback_t *p );
	static void StatusThunk( SteamNetConnectionStatusChangedCallback_t *p );
	void EnqueueSignal( const std::string &peerHex, const std::string &hexPayload );
	bool Http( const char *method, const std::string &path, const std::string &body, int &status, std::string &out, bool signedReq );

	TransportOptions o_; Identity id_; ConnectedFn onConn_; MessageFn onMsg_; ClosedFn onClosed_;
	std::atomic<bool> running_{ false }; std::atomic<int> refreshes_{ 0 };
	std::thread pump_, poll_, send_, refresh_; std::mutex mu_; std::condition_variable cv_;
	std::deque<std::pair<std::string, std::string>> inbox_, outbox_; std::map<HSteamNetConnection, std::string> peers_;
	HSteamListenSocket listen_ = k_HSteamListenSocket_Invalid; HSteamNetPollGroup group_ = k_HSteamNetPollGroup_Invalid;
	std::set<std::string> revoked_; long long revUpdated_ = 0, nextRevMs_ = 0;   // guarded by mu_
	std::unique_ptr<UdpTlsTunnel> tunnel_; std::string lastTunnelError_; bool relayForced_ = false, udpChecked_ = false, udpOk_ = true;
	std::string caPubHex_; long long refreshAtMs_ = 0; std::string turnUser_, turnPass_, turnHostPort_;
};
}

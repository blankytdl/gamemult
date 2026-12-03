// Virtual-LAN session: joins the packet Router (vlan.h) to the authenticated Transport (transport.h).
//  * The HOST is the single authority for addresses (.1 = host, others from the Allocator).
//  * Joiners connect to the host, send HELLO, receive their address + the member list, then connect to every
//    existing member (full mesh: game traffic goes directly peer-to-peer, never through the host).
//  * A peer's address binding only ever comes from the host over its authenticated connection; connections from
//    keys the host never announced are closed after a grace period. Data frames are unreliable (no retransmits),
//    control frames reliable.
// Create the Session BEFORE Transport::Start() (it installs the transport callbacks), then call Session::Start().
#pragma once
#include <gl/transport.h>
#include <gl/vlan.h>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

namespace gl::vlan {
class PacketIO {   // the Wintun adapter on Windows, a fake in tests
public:
	virtual ~PacketIO() = default;
	virtual int Read( uint8_t *buf, size_t cap, int timeoutMs ) = 0;   // >0 bytes, 0 timeout, <0 closed
	virtual bool Write( const uint8_t *p, size_t n ) = 0;
};
struct SessionConfig {
	Config router;                 // network/prefix/mtu/profile/limits; selfIp is filled in by the session
	bool isHost = false;
	std::string hostHex;           // when joining: the host's player key (from the invite)
	std::function<void( const std::string & )> onEvent;   // "VIP <ip>", "PEER <key> <ip>", "LEFT <key>", "REFUSED <key>",
	                                                      // host: "JOINREQ <key>" (approval needed); joiner: "WAITING" (host must approve), "DENIED <reason>" (wrong-password|declined|banned|timeout|full)
	std::string password;          // host: joiners must present it (empty = open); joiner: the password to present
	bool requireApproval = false;  // host: every joiner waits for Approve()/Deny()
	int approvalTimeoutMs = 60000;
	int unknownPeerGraceMs = 10000;
	int keepaliveMs = 1000;        // heartbeat to every peer
	int deadPeerMs = 3000;         // no message of any kind for this long => the peer is gone (crash/network loss)
};
class Session {
public:
	Session( Transport &t, PacketIO &io, SessionConfig c );
	~Session();
	bool Start( std::string &err );   // after Transport::Start
	void Stop();
	uint32_t SelfIp() const;
	size_t PeerCount() const;
	std::map<std::string, uint64_t> DropCounts() const;
	struct PeerInfo { std::string key; std::string ip; int pingMs = -1; bool relayed = false; float quality = -1; };
	std::vector<PeerInfo> Peers() const;                 // connected, announced members (with live link stats)
	std::vector<std::string> PendingRequests() const;    // host: keys waiting for approval
	bool Approve( const std::string &key );              // host: let a waiting joiner in
	bool Deny( const std::string &key );                 // host: refuse a waiting joiner
	bool KickPeer( const std::string &key, bool ban );   // host: remove a member (ban = refuse its key for the rest of the session)
private:
	bool Admit( HSteamNetConnection c, const std::string &peer );   // requires mu_; false = no address left
	void SendDenied( HSteamNetConnection c, uint8_t reason );
	void OnConnected( HSteamNetConnection, const std::string &peer, bool relayed );
	void OnMessage( HSteamNetConnection, const std::string &peer, const uint8_t *d, size_t n );
	void OnClosed( HSteamNetConnection, const std::string &peer, const std::string &why );
	void Control( HSteamNetConnection, const std::string &peer, const uint8_t *d, size_t n );
	void MaybeAdd( const std::string &key );   // requires mu_
	void SendCtrl( HSteamNetConnection c, const std::vector<uint8_t> &m ) { t_.Send( c, m.data(), m.size(), true ); }
	void DropConn( HSteamNetConnection c, const std::string &peer );   // forget a connection (all maps, router, host notice); no locks held by caller
	void Kick( HSteamNetConnection c );                                // local close + DropConn (the transport does not call back for local closes)
	void ReaderLoop();
	void Event( const std::string &e ) { if ( cfg_.onEvent ) cfg_.onEvent( e ); }
	Transport &t_; PacketIO &io_; SessionConfig cfg_; bool isHost_;
	mutable std::mutex mu_; std::unique_ptr<Router> router_; Allocator alloc_; uint32_t selfIp_ = 0;
	std::map<std::string, uint32_t> table_;                       // key -> ip, as announced by the host
	std::map<HSteamNetConnection, std::string> conns_; std::map<std::string, HSteamNetConnection> keyToConn_;
	std::set<HSteamNetConnection> added_;   // connections already registered with the router (events fire once)
	std::map<HSteamNetConnection, double> awaiting_;   // host: joiners waiting for approval -> since
	std::set<std::string> banned_;
	std::map<HSteamNetConnection, double> pending_, lastRx_; std::set<HSteamNetConnection> helloSeen_; HSteamNetConnection hostConn_ = 0;
	std::atomic<bool> running_{ false }; std::thread reader_;
};
}

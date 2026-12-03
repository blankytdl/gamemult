// GameLink virtual LAN core: pure packet-routing logic (no OS calls), so it is fully testable.
// The Windows adapter (Wintun, L3) feeds IPv4 packets from the local adapter into FromLocal() and
// injects what FromPeer() returns. The core guarantees:
//  * nothing is ever routed outside the virtual network (no internet leakage through the tunnel),
//  * a peer can only send from the address it was assigned (anti-spoofing) and only to us / LAN discovery,
//  * broadcast and multicast are forwarded in a controlled way (profile ports, allowed groups, rate limit),
//  * malformed input is dropped, never trusted.
// This is an IP-layer (L3) network, not Ethernet VLAN tagging / L2 bridging.
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace gl::vlan {
using PeerId = uint32_t;

constexpr uint32_t Ip4( int a, int b, int c, int d ) { return uint32_t( a ) << 24 | uint32_t( b ) << 16 | uint32_t( c ) << 8 | uint32_t( d ); }
std::string IpToString( uint32_t ip );
std::optional<uint32_t> ParseIp( const std::string &s );

struct PortRange { uint16_t lo, hi; };
// Per-game networking profile (format derived from MiniLAN shared/games.json, MIT).
struct Profile {
	std::string id, title, tip;
	std::vector<PortRange> udp, tcp;
	std::vector<uint32_t> extraMulticast;   // groups this game uses beyond the defaults
};
bool ParseProfiles( const std::string &json, std::map<std::string, Profile> &out );

struct Config {
	uint32_t network = Ip4( 10, 77, 0, 0 );
	int prefix = 24;
	uint32_t selfIp = Ip4( 10, 77, 0, 2 );
	int mtu = 1380;                          // adapter MTU; larger packets are dropped
	bool forwardAllMulticast = false;        // otherwise only default discovery groups + profile groups
	const Profile *profile = nullptr;        // if set: broadcast/multicast UDP restricted to its udp ports
	bool restrictUnicastToProfile = false;   // public-room style: inbound unicast limited to profile ports
	double peerPktsPerSec = 4000, peerBytesPerSec = 8e6;   // inbound limits per peer
	double bcastPktsPerSec = 300;            // outbound broadcast/multicast limit (flood control)
};

struct Decision { std::vector<PeerId> peers; std::vector<uint8_t> pkt; const char *drop = nullptr; };
struct Injected { std::vector<uint8_t> pkt; const char *drop = nullptr; };

class Router {
public:
	explicit Router( Config c );
	bool AddPeer( PeerId id, uint32_t ip );   // false if ip invalid/duplicate or outside the network
	void RemovePeer( PeerId id );
	Decision FromLocal( const uint8_t *p, size_t n, double nowSec );
	Injected FromPeer( PeerId id, const uint8_t *p, size_t n, double nowSec );
	const std::map<std::string, uint64_t> &DropCounts() const { return drops_; }
private:
	struct Bucket { double tokens = 0, last = -1; bool take( double rate, double burst, double cost, double now ); };
	struct Peer { uint32_t ip; Bucket pk, by; };
	Config cfg_; uint32_t mask_, bcast_;
	std::map<PeerId, Peer> peers_; Bucket bcastLimit_; std::map<std::string, uint64_t> drops_;
	bool isDiscoveryGroup( uint32_t g ) const;
	const char *udpPortAllowed( const uint8_t *p, size_t ihl, bool tcp, bool bcastOrMcast ) const;
	void note( const char *why ) { drops_[why]++; }
};

// Assigns stable, unique addresses inside the network (.0, .255 excluded; host gets .1).
class Allocator {
public:
	Allocator( uint32_t network, int prefix ) : net_( network ), prefix_( prefix ) {}
	std::optional<uint32_t> Assign( const std::string &key, bool isHost = false );
	std::optional<uint32_t> Get( const std::string &key ) const;
	void Release( const std::string &key ) { byKey_.erase( key ); }
private:
	uint32_t net_; int prefix_; std::map<std::string, uint32_t> byKey_;
};
}

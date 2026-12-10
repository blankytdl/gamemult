// External VLAN: use a virtual network the player already has (ZeroTier, Packet Raft, Hotshare, Radmin VPN, Hamachi, Tailscale, WireGuard, any IPv4 adapter)
// as the path between GameLink peers. Nothing here is specific to one provider: providers are only recognised to help the player pick, and a manual IPv4 always works.
// Pure logic (adapter list in, decisions out) so it is testable without Windows; the only system calls are ListAdapters() and TcpConnect().
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>
namespace gl::vlan {
constexpr int kDefaultServerPort = 47620;

// ---- adapters -------------------------------------------------------------------------------------------------------------------------------------------------
struct AdapterAddr { std::string name, description, ip; int prefix = 0; bool up = false, ready = false; };   // raw: one IPv4 of one interface (ready = bindable: not tentative, interface up)
std::vector<AdapterAddr> ListAdapters();                                                                       // this PC's IPv4 addresses (Windows: GetAdaptersAddresses; elsewhere getifaddrs)
enum class AdapterClass { Known, VirtualLike, Other, Excluded };   // Known: a recognised VPN. VirtualLike: looks like a tunnel/TAP. Other: probably a physical NIC. Excluded: never usable here (loopback, VM switches, GameLink's own LAN)
struct VlanAdapter { std::string name, description, ip, provider, status, note; int prefix = 0; bool up = false, ready = false, recommended = false; AdapterClass cls = AdapterClass::Other; };   // status: connected | starting | disconnected
struct DetectOptions { std::vector<std::string> ownIps; std::vector<std::string> ownNames = { "gamelink" }; bool includeOther = false; bool includeExcluded = false; };   // ownIps: GameLink's own virtual-LAN address (never confuse it with the VPN's)
std::vector<VlanAdapter> DetectAdapters( const std::vector<AdapterAddr> &raw, const DetectOptions &opt = {} );   // best first; the first recommended entry is the sensible default
bool OnLink( const VlanAdapter &a, const std::string &ip );                                                    // is ip inside the adapter's own subnet?
const VlanAdapter *FindAdapterFor( const std::vector<VlanAdapter> &list, const std::string &nameHint, const std::string &providerHint );   // match a saved network to an adapter by NAME/provider, never by IP (VPN addresses change)
std::string AdaptersToJson( const std::vector<VlanAdapter> &l );

// ---- manual addresses -------------------------------------------------------------------------------------------------------------------------------------
struct VlanEndpoint { std::string ip; int port = kDefaultServerPort; };
bool ParseIPv4Strict( const std::string &s, uint32_t &out );                                                   // a.b.c.d, decimal, no leading zeros, nothing else
bool ParseVlanEndpoint( const std::string &text, int defaultPort, VlanEndpoint &out, std::string &err );      // "10.1.2.3" or "10.1.2.3:47620"; rejects hostnames, IPv6, 0.0.0.0, loopback, link-local, multicast/broadcast. err is plain language.
bool ParsePort( const std::string &s, int &out );
// Which of this PC's addresses does a host give out for an adapter it chose? Only ready ones; empty + reason when the adapter is not usable (so Host never advertises a dead address).
std::vector<std::string> HostAddressesFor( const VlanAdapter *selected, std::string &reason );

// ---- several servers, fastest reachable first, automatic failover -----------------------------------------------------------------------------------
struct ServerEntry { std::string ip; int port = kDefaultServerPort; int rttMs = -1; bool reachable = false; int fails = 0; int64_t lastOkMs = 0, lastFailMs = 0; std::string Address() const { return ip + ":" + std::to_string( port ); } };
class ServerSet {
public:
	bool Add( const std::string &ip, int port, std::string &err );   // duplicates (same ip:port) are ignored, not an error; max 16
	bool Remove( const std::string &address );
	void RecordProbe( const std::string &address, bool ok, int rttMs, int64_t nowMs );
	void ProbeAll( const std::function<bool( const ServerEntry &e, int &rttMs )> &probe, int64_t nowMs );
	std::vector<ServerEntry> Ranked( int64_t nowMs ) const;                  // reachable by ping; then unreachable ones whose back-off has expired (retry); then the rest
	bool Best( int64_t nowMs, ServerEntry &out ) const;
	bool Failover( const std::string &failedAddress, int64_t nowMs, ServerEntry &next );   // marks the server failed and returns the next best (never the one that failed); false = none left right now
	const std::vector<ServerEntry> &All() const { return list_; }
	static int64_t BackoffMs( int fails );                                   // 1 s doubling to 60 s
private:
	std::vector<ServerEntry> list_;
};

// Joining over a manually typed VLAN server: the endpoint goes FIRST in the invite's server list (invite.cpp). Safe because the invite's pinned CA still has to vouch for whatever answers there.
bool AddServerToInvite( const std::string &code, const std::string &endpoint, int64_t nowUnix, std::string &out, std::string &err );

// ---- the network path, tested for real ----------------------------------------------------------------------------------------------------------------
enum class ConnectOutcome { Connected, Refused, Timeout, Unreachable, SourceBindFailed, BadAddress, Other };
struct ConnectResult { ConnectOutcome outcome = ConnectOutcome::Other; int rttMs = -1, osError = 0; std::string detail; };
ConnectResult TcpConnect( const std::string &ip, int port, int timeoutMs, const std::string &sourceIp = "" );   // a raw TCP connect, optionally FROM the chosen adapter's address
enum class DiagLevel { Ok, Info, Warn, Fail };
struct DiagStep { std::string id, title, detail; DiagLevel level = DiagLevel::Info; };
struct DiagInput { std::string targetIp; int targetPort = kDefaultServerPort; std::string adapterName; int timeoutMs = 3000; std::vector<VlanAdapter> adapters; std::vector<std::string> localIps; std::vector<std::string> ownCidrs = { "10.77.0.0/16" }; };   // adapterName empty = manual entry, Windows picks the route
using ConnectFn = std::function<ConnectResult( const std::string &ip, int port, int timeoutMs, const std::string &sourceIp )>;
std::vector<DiagStep> DiagnoseConnection( const DiagInput &in, const ConnectFn &connect );
std::string Verdict( const std::vector<DiagStep> &steps );                  // one sentence: what to do next
std::string StepsToJson( const std::vector<DiagStep> &s );
bool InCidr( const std::string &ip, const std::string &cidr );

// ---- saved networks and recently used peers ---------------------------------------------------------------------------------------------------------
struct SavedNetwork { std::string id, name, adapterName, provider, invite; std::vector<std::string> servers; int64_t lastUsedMs = 0; bool autoReconnect = true; };
struct RecentPeer { std::string key, ip, name; int port = kDefaultServerPort; int64_t lastSeenMs = 0; };
class VlanStore {
public:
	explicit VlanStore( std::string path = "" ) : path_( std::move( path ) ) {}
	bool Load();                                                              // false = the file existed but was unusable (it is kept as <file>.bad; the store starts empty)
	bool Save( std::string &err ) const;                                      // temp file + rename
	bool PutNetwork( const SavedNetwork &n, std::string &err );               // insert or replace by id; validates servers; max 32 networks
	bool RemoveNetwork( const std::string &id );
	void TouchNetwork( const std::string &id, int64_t nowMs );
	const SavedNetwork *Network( const std::string &id ) const;
	const std::vector<SavedNetwork> &Networks() const { return nets_; }
	// A peer is the same peer when its PLAYER KEY is the same, whatever its IP is now. Without a key it is identified by ip:port.
	void NotePeer( const std::string &key, const std::string &ip, int port, const std::string &name, int64_t nowMs );
	const std::vector<RecentPeer> &Peers() const { return peers_; }           // newest first, max 64
	std::string ToJson() const; bool FromJson( const std::string &text );
private:
	std::string path_; std::vector<SavedNetwork> nets_; std::vector<RecentPeer> peers_;
};
}

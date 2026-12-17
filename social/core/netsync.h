// Keeps every participating PC's copy of the network log (netlog.h) in step, and decides which PC currently coordinates. Independent of sockets, Qt and Node:
// it talks through hooks (send to a peer key, clock, "something changed"), so the tests run N simulated PCs in one process and the app plugs it into Node.
//
//   * Sync: on connect and every heartbeat a PC says what it holds (frontier + digest). The other side sends what is missing, parents first, in bounded batches;
//     new events are pushed to every connected member at once. Equal frontier but different digest (a fork) triggers the exact id-set exchange.
//   * Who gets data: only a peer that the LOG says is a present member. A stranger who connects gets nothing but the chance to ask to join (a signed-by-link
//     "joinreq"); an admin approves it by publishing member.add. Nothing is granted by IP, subnet or by connecting.
//   * Joining: the joiner knows only the network id (from the invite). It accepts exactly one genesis event, the one whose id is that network id, and then
//     everything else is verified by the log's own rules. No PC can give it a different network.
//   * Coordinator: NOT an owner of anything. All state lives in the log on every PC; the coordinator is only the PC the others prefer for services such as the
//     endpoint list and relay. Election is deterministic and local: candidates = present members we are connected to (plus us); the current coordinator is kept
//     while it is a candidate (no flapping); claims from other PCs are merged by lowest rank = sha256(netId|key), so PCs that disagree after a partition converge,
//     and two coordinators that find each other resolve to one. A coordinator that goes silent is replaced by the next candidate without anyone asking the creator.
//   * Persistence: <dir>/net.json (which network) and <dir>/net-<id>.log (the log, atomic writes). A restarted PC reloads, then catches up.
#pragma once
#include "netlog.h"
#include <gl/json.h>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
namespace gl::social::core {
struct NetSyncHooks {
	std::function<void( const std::string &peerKey, const std::string &body )> send;   // deliver one JSON body to that connected, authenticated peer (the Node signs it)
	std::function<int64_t()> now;                                                      // ms
	std::function<void()> changed;                                                     // state, membership, coordinator or join requests changed (may be called from any entry point)
};
struct NetJoinRequest { std::string key, name, addr; int64_t at = 0; };
struct NetMemberView { std::string key, name; Role role = Role::None; bool online = false, me = false, coordinator = false; std::string addr; };
struct NetView {
	bool active = false, waitingForGenesis = false; std::string netId, name, owner, coordinator, myKey; Role myRole = Role::None; int64_t lastSyncMs = 0;
	std::vector<NetMemberView> members; std::vector<RoomState> rooms; std::map<std::string, int> unread;   /* room id -> messages from others after my read marker */ std::vector<NetJoinRequest> joinRequests; size_t events = 0, pending = 0; std::vector<std::string> equivocators;
	std::vector<std::string> endpoints;   // addresses of connected members, coordinator first: what an invite or a reconnect may try
};
class NetSync {
public:
	NetSync( NetCrypto crypto, NetSyncHooks hooks, std::string selfKey, NetSigner signer, std::string dir );   // loads what is on disk
	// ---- which network
	bool Create( const std::string &netName, const std::string &myName, std::string &err );     // genesis; this PC becomes the owner, not a server
	bool Expect( const std::string &netId, const std::string &myName, std::string &err );        // join: wait for that network's genesis from a member
	void Forget();                                                                              // leave: stop syncing, delete the local copy
	bool Active() const { return log_ != nullptr && !log_->State().netId.empty(); } bool Waiting() const { return !expect_.empty() && !Active(); }
	// ---- peers (from the Node: an authenticated link came up / went down / delivered a body)
	void PeerUp( const std::string &key, const std::string &addr ); void PeerDown( const std::string &key ); void OnMessage( const std::string &key, const std::string &body );
	void Tick();                                                                                // ~every 200 ms: heartbeats, retries, persistence, silent peers
	// ---- actions (each is checked by the log's own rules before it is published, so a PC cannot publish what the others would refuse)
	bool Publish( const std::string &type, const std::string &body, std::string &err );
	bool ApproveJoin( const std::string &key, Role role, std::string &err );                    // admin: turns a join request into member.add
	bool RejectJoin( const std::string &key );
	bool RemoveMember( const std::string &key, std::string &err ); bool SetRole( const std::string &key, Role r, std::string &err );   // SetRole(x, Owner) = transfer ownership
	bool CreateRoom( const std::string &name, const std::string &desc, bool guestsMayPost, std::string &roomId, std::string &err );
	bool SendMessage( const std::string &room, const std::string &text, std::string &msgId, std::string &err );
	bool Rename( const std::string &name, std::string &err ); bool SetRoomPicture( const std::string &room, const std::string &imageBytes, std::string &err );   // PNG or JPEG, at most 48 KiB; empty bytes remove it. Creator of the room or an administrator.
	bool MarkRead( const std::string &room, std::string &err );   // "I have read this room up to its newest message" (replicated, so every PC can show it); a no-op when nothing is new
	// ---- views
	NetView View() const; const NetLog *Log() const { return log_.get(); } std::string Coordinator() const { return coord_; } std::string Digest() const { return log_ ? log_->Digest() : ""; }
	std::vector<std::string> ConnectedMembers() const;
	static std::string Rank( const std::string &netId, const std::string &key, const NetCrypto &c ) { return c.sha256Hex( netId + "|" + key ); }
	// test / tuning knobs
	int64_t heartbeatMs = 10000, silentMs = 35000, saveDebounceMs = 1000, joinRetryMs = 4000; size_t batchEvents = 100; bool persist = true;
private:
	struct Peer { std::string key, addr; bool up = false; int64_t heard = 0, lastHello = 0; std::string claim; std::map<std::string, uint64_t> fr; std::string dg; bool isMember = false; };
	void Hello( const std::string &key ); void SendEvents( const std::string &key, const std::vector<NetEvent> &evs ); void Push( const NetEvent &e, const std::string &exceptKey );
	void Elect(); bool Candidate( const std::string &key ) const; void Touch(); void Save( bool force ); std::string Name( const std::string &key ) const;
	void OnHello( Peer &p, const gl::Json &j ); void OnEvents( Peer &p, const gl::Json &j ); void OnIds( Peer &p, const gl::Json &j ); void OnJoinReq( Peer &p, const gl::Json &j );
	void Send( const std::string &key, const std::string &body ) { if ( h_.send ) h_.send( key, body ); } int64_t Now() const { return h_.now ? h_.now() : 0; }
	NetCrypto c_; NetSyncHooks h_; std::string self_, dir_, myName_, expect_, coord_; NetSigner sign_; std::unique_ptr<NetLog> log_; std::map<std::string, Peer> peers_; std::map<std::string, NetJoinRequest> joinReqs_;
	bool dirty_ = false; int64_t lastSave_ = 0, lastSync_ = 0, lastBeat_ = 0, lastJoinReq_ = 0, lastRepair_ = 0; bool inChanged_ = false;
};
}

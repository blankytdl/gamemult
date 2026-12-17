// The network's shared state: a signed, append-only log of events that EVERY participating PC keeps a full copy of.
//
//   * Identity is the Ed25519 public key (the existing GameLink identity). No event contains an IP address, so a PC that comes back with another
//     virtual IP (or on another VPN) is the same member, with the same roles, rooms and history.
//   * Nothing is trusted because of who sent it or where it came from. An event is accepted only if its signature and id verify and its parents are known;
//     whether it is AUTHORIZED is decided by replaying the whole log in a deterministic order. Every PC with the same events computes the same state,
//     whatever order the events arrived in, so there is no state owned by a coordinator and nothing is lost when one PC disappears.
//   * Network creator, administrators and members are roles inside the log (genesis author = owner). Ownership can be transferred; admins are never
//     granted automatically.
//   * Replay protection: ids are content hashes (a replayed event is a Duplicate), per-author sequence numbers expose forks (two different events with the
//     same author+seq: the earlier in the total order wins, the author is flagged as an equivocator), and an event for another network is refused.
//
// Total order = (lamport clock, id). lamport = 1 + max(parents), verified on insert. Replay is a full pass (fine for chat-sized logs; see docs/WIP14-NOTES.md).
// This file is the data model and its rules. Transport (who talks to whom), coordinator election and the UI are separate layers that are not built yet.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>
namespace gl::social::core {
struct NetCrypto {
	std::function<std::string( const std::string & )> sha256Hex;                                                                        // 64 hex chars
	std::function<bool( const std::string &pubHex, const std::string &msg, const std::string &sigHex )> verify;                         // Ed25519
};
NetCrypto OpenSslNetCrypto();                                   // gl::Sha256Hex / gl::VerifyEd25519 (netlog_crypto.cpp)
using NetSigner = std::function<bool( const std::string &msg, std::string &sigHex )>;   // signs as ONE identity; see SignerFor()

struct NetEvent { std::string id, net, author, type, body, sig; std::vector<std::string> parents; uint64_t seq = 0, lc = 0; int64_t ts = 0; };
// types: genesis | member.add | member.remove | member.name | role.set | room.create | room.update | msg. body = JSON text (kept verbatim: the signature covers its bytes).
enum class Role { None = 0, Guest = 1, Member = 2, Admin = 3, Owner = 4 };
const char *RoleName( Role r ); bool ParseRole( const std::string &s, Role &out );
struct MemberState { std::string key, name; Role role = Role::None; bool present = false; };
struct RoomState { std::string id, name, desc, creator; bool guestsMayPost = false; std::string pictureMime, pictureData; /* base64 of a PNG/JPEG of at most kMaxPictureBytes; empty = none */ };            // id = id of the room.create event
struct ChatMsg { std::string id, room, author, text; int64_t ts = 0; };                           // id = event id (stable, unique); ts = the author's claimed time (display only, never used for ordering)
struct NetState { std::string netId, name, owner; std::map<std::string, MemberState> members; std::map<std::string, RoomState> rooms; std::map<std::string, std::vector<ChatMsg>> messages; std::map<std::string, std::map<std::string, std::string>> reads;   /* room -> member -> id of the last message that member has read */ std::set<std::string> equivocators; };
enum class AddResult { Added, Duplicate, Pending, BadShape, BadId, BadSignature, WrongNetwork };   // Pending: parents not here yet; kept and applied when they arrive

// body builders (so callers never hand-write JSON)
std::string BodyGenesis( const std::string &netName, const std::string &ownerName );
std::string BodyMemberAdd( const std::string &key, const std::string &name, Role role ); std::string BodyMemberRemove( const std::string &key ); std::string BodyMemberName( const std::string &name );
std::string BodyRoleSet( const std::string &key, Role role ); std::string BodyRoomCreate( const std::string &name, const std::string &desc, bool guestsMayPost );
std::string BodyRoomUpdate( const std::string &room, const std::string *name, const std::string *desc, const bool *guestsMayPost ); std::string BodyReadSet( const std::string &room, const std::string &msgId );
std::string BodyRoomPicture( const std::string &room, const std::string &mime, const std::string &base64 );   // base64 "" = remove the picture
std::string Base64Encode( const std::string &raw ); bool Base64Decode( const std::string &text, std::string &raw );   // strict: standard alphabet, padding required, no whitespace
constexpr size_t kMaxPictureBytes = 49152;
std::string BodyMsg( const std::string &room, const std::string &text );

class NetLog {
public:
	explicit NetLog( NetCrypto c ) : c_( std::move( c ) ) {}
	static bool MakeGenesis( const NetCrypto &c, const std::string &authorPub, const NetSigner &sign, const std::string &netName, const std::string &ownerName, int64_t ts, NetEvent &out );
	AddResult Add( const NetEvent &e );                           // verifies, stores, releases waiting children
	// Compose + sign an event for this author on top of the current heads, and add it ONLY if the rules would accept it (so a PC cannot publish what the others would reject).
	bool Publish( const std::string &authorPub, const NetSigner &sign, const std::string &type, const std::string &body, int64_t ts, NetEvent &out, std::string &err );
	const NetState &State() const; bool IsValid( const std::string &eventId ) const; std::string InvalidReason( const std::string &eventId ) const;
	bool Has( const std::string &id ) const { return events_.count( id ) != 0; } size_t Size() const { return events_.size(); } size_t PendingCount() const { return pending_.size(); }
	Role RoleOf( const std::string &key ) const;                  // None if not a present member
	// ---- synchronisation between any two PCs (works the same with a coordinator, a relay or direct) ----
	std::map<std::string, uint64_t> Frontier() const;             // author -> highest contiguous seq held
	std::vector<NetEvent> Missing( const std::map<std::string, uint64_t> &theirs ) const;   // fast path: what a peer with that frontier lacks, parents first
	std::set<std::string> Ids() const; std::vector<NetEvent> MissingIds( const std::set<std::string> &theirs ) const;   // exact path (also exposes forks)
	std::string Digest() const;                                   // hash of the computed state: equal digests = converged
	// ---- persistence ----
	std::string Serialize() const;                                // one JSON event per line, parents first
	struct LoadReport { size_t lines = 0, accepted = 0, rejected = 0, ignoredTail = 0; };
	LoadReport Load( const std::string &text );                   // every line is re-verified; a torn last line is ignored; tampered lines are rejected
	bool SaveFile( const std::string &path, std::string &err ) const;   // write temp + rename: a crash never leaves a half-written database
	LoadReport LoadFile( const std::string &path, std::string &err );
	static std::string EncodeEvent( const NetEvent &e ); static bool DecodeEvent( const std::string &line, NetEvent &e );
private:
	std::string SigningString( const NetEvent &e ) const; bool Shape( const NetEvent &e, bool genesis ) const;
	bool Insert( const NetEvent &e, AddResult &why ); void ReleasePending(); void Replay() const; std::string Apply( const NetEvent &e, NetState &st, std::map<std::string, uint64_t> &last ) const;
	bool Finish( NetEvent &e, const NetSigner &sign ) const; std::vector<std::string> Heads() const;
	NetCrypto c_; std::string netId_; std::map<std::string, NetEvent> events_, pending_; mutable bool dirty_ = true; mutable NetState st_; mutable std::map<std::string, std::string> invalid_;
};
}

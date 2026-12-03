// Torrent-style download of one file: ask every online peer that has pieces we miss (rarest first, a few requests per peer), verify each
// piece, survive peers coming and going, pause/resume at any time (also across restarts: the piece map is on disk), and show "waiting for
// someone to be online" when nobody who has the missing pieces is around. No sockets here: the caller sends the requests Pump() returns.
#pragma once
#include "blobstore.h"
#include <map>
#include <set>
namespace gl::social::core {
enum class TState { Idle, Active, Paused, PeerPaused, Waiting, Done };   // Paused = I paused; PeerPaused = everyone who has it paused sending; Waiting = nobody who has it is online
struct PieceRequest { std::string peer; size_t piece = 0; };
struct TransferOptions { int maxInflight = 16, perPeer = 4, maxStrikes = 3; int64_t timeoutMs = 15000; };
class Transfer {
public:
	Transfer( BlobStore &store, Manifest m, TransferOptions o = {} ) : s_( store ), m_( std::move( m ) ), o_( o ) {}
	bool Start( std::string &err );                       // the user clicked Download: only now is anything written or requested (an offer alone costs no disk and no traffic)
	void Pause(); void Resume();                          // Pause keeps everything; in-flight requests are dropped
	void PeerOnline( const std::string &peer, const PieceMap &has );   // also used for "this peer now has more": call again with the new map
	void PeerHas( const std::string &peer, size_t piece );
	void PeerOffline( const std::string &peer );
	void PeerPaused( const std::string &peer );           // "I paused sending this": not a failure, no strike; its requests are dropped
	void PeerResumed( const std::string &peer );
	std::vector<PieceRequest> Pump( int64_t nowMs, size_t maxNew = size_t( -1 ) );   // maxNew: the bandwidth queue lets only this many new requests out now      // new requests to send (none while paused, done, or nothing is available)
	bool OnPiece( const std::string &peer, size_t piece, const std::string &data, int64_t nowMs, std::string &err );   // false: the peer sent garbage (strike; banned after maxStrikes)
	void OnReject( const std::string &peer, size_t piece );   // "I do not have it": forget that this peer has it
	TState State() const;
	uint64_t BytesDone() const { return s_.BytesDone( m_.id ); } uint64_t Size() const { return m_.size; }
	int Sources() const;                                  // online, not banned peers that have something we still miss
	int64_t SpeedBps( int64_t nowMs ) const;              // average over the last ~5 s
	const Manifest &GetManifest() const { return m_; }
	std::vector<std::string> PausedPeers() const;         // online peers that still have pieces we miss but paused sending to us
private:
	struct Peer { PieceMap has; bool online = false, pausedByPeer = false; int inflight = 0, strikes = 0; bool banned = false; };
	void Release( const std::string &peer ); bool Missing( size_t i ) const { return !s_.Map( m_.id ).Has( i ); }
	BlobStore &s_; Manifest m_; TransferOptions o_; bool started_ = false, paused_ = false; std::map<std::string, Peer> peers_;
	std::map<size_t, std::pair<std::string, int64_t>> inflight_;   // piece -> (peer, time asked)
	std::vector<std::pair<int64_t, uint64_t>> recv_;               // (time, bytes) for the speed
};
// Serving side: answers piece requests from the store, per-file pause (the sender can stop uploading too).
class Seeder {
public:
	explicit Seeder( BlobStore &s ) : s_( s ) {}
	static constexpr const char *kPaused = "paused";   // the error text of a refused request because uploading is paused: the downloader shows "paused by <sender>", not a failure
	// peer = who asks ("" = unknown). Uploading can be paused for a whole file (everyone) or for one person.
	bool Serve( const std::string &id, size_t piece, const std::string &peer, std::string &data, std::string &err ) const { if ( IsPaused( id, peer ) ) { err = kPaused; return false; } return s_.ReadPiece( id, piece, data, err ); }
	bool Serve( const std::string &id, size_t piece, std::string &data, std::string &err ) const { return Serve( id, piece, "", data, err ); }
	void Pause( const std::string &id ) { paused_.insert( id ); } void Resume( const std::string &id ) { paused_.erase( id ); } bool Paused( const std::string &id ) const { return paused_.count( id ) != 0; }
	void PausePeer( const std::string &id, const std::string &peer ) { pausedPeers_.insert( id + "|" + peer ); } void ResumePeer( const std::string &id, const std::string &peer ) { pausedPeers_.erase( id + "|" + peer ); }
	bool IsPaused( const std::string &id, const std::string &peer ) const { return paused_.count( id ) || pausedPeers_.count( id + "|" + peer ); }
	PieceMap Have( const std::string &id ) const { return s_.Map( id ); }
private:
	BlobStore &s_; std::set<std::string> paused_, pausedPeers_;
};
}

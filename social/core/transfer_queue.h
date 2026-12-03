// Unified transfer queue + bandwidth control (WIP12c, Qt-free, unit-tested; wired into Node in WIP12e: see node_files.cpp / node.h).
//  * Queue: add / pause / resume / cancel / retry / priority / per-transfer cap, automatic retry with backoff, persistence across restarts.
//  * Bandwidth: a global cap and optional per-transfer caps apply to BULK file data only. Voice and screen-share bytes are never delayed;
//    they are only *reported* (NoteRealtime) and are charged against the global cap first, so bulk gets what is left (voice > share > bulk).
//  * All time comes from an injected clock, so behaviour is deterministic in tests.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include <gl/json.h>
namespace gl::social::core {
using Clock = std::function<int64_t()>;   // milliseconds, monotonic
class TokenBucket {   // rate 0 = unlimited. Balance may go negative (debt): used for realtime traffic that must not wait.
public:
	explicit TokenBucket( Clock c ) : clk_( std::move( c ) ) {}
	void SetRate( int64_t bytesPerSec );
	int64_t Rate() const { return rate_; }
	int64_t Available();                        // bytes that may be sent right now (>= 0); huge when unlimited
	int64_t Take( int64_t want );               // grants min(want, Available()) and consumes it
	void Charge( int64_t bytes );               // consumes unconditionally (may go negative); debt bounded to 10 s of the cap (realtime traffic)
	void Debit( int64_t bytes );                // like Charge but for BULK pieces: debt bounded to 10 s of the cap + 4 MB, so a 256 KB piece at a tiny cap is still paid for in full
private:
	void Refill(); Clock clk_; int64_t rate_ = 0, tokens_ = 0, last_ = -1, cap() const;
};
enum class QState { Queued, Active, Paused, Done, Failed, Cancelled };
const char *QStateName( QState s );
struct TransferItem {
	uint64_t id = 0; std::string name, error; bool upload = false; int64_t size = 0, done = 0; QState state = QState::Queued;
	int priority = 0;            // user priority: higher first, then oldest first
	int retries = 0, maxRetries = 3; int64_t nextTryMs = 0, capBps = 0;
};
class TransferQueue {
public:
	TransferQueue( Clock c, int maxActive = 3 ) : clk_( c ), global_( c ), maxActive_( maxActive < 1 ? 1 : maxActive ) {}
	uint64_t Add( const std::string &name, bool upload, int64_t size, int priority = 0 );   // 0 when the queue is full (10000) or size < 0
	uint64_t AddActive( const std::string &name, bool upload, int64_t size );   // already running (restored after a restart, or an upload being served): Active at once, ignores maxActive
	void SetMaxActive( int n ) { maxActive_ = n < 1 ? 1 : n; }   // limits concurrent DOWNLOADS; uploads are served as peers ask (they are shaped by the caps, not counted here)
	int64_t AllowBytes( uint64_t id );          // how much this ACTIVE item may move right now: min(per-transfer, global); 0 = wait; huge = unlimited. Consumes nothing.
	void Debit( uint64_t id, int64_t bytes );   // pay for bytes that were requested / sent (after AllowBytes said yes); may overshoot by one piece, later calls then wait
	bool Pause( uint64_t id ); bool Resume( uint64_t id ); bool Cancel( uint64_t id ); bool Retry( uint64_t id );   // false when the state does not allow it
	bool SetPriority( uint64_t id, int p ); bool SetCap( uint64_t id, int64_t bps );
	std::vector<uint64_t> StartReady();         // moves up to maxActive-active queued items to Active (priority, then FIFO; backoff respected) and returns them
	int64_t Grant( uint64_t id, int64_t want ); // bytes this ACTIVE transfer may move now: per-transfer cap AND global bulk allowance; 0 when not active
	void Progress( uint64_t id, int64_t bytes );   // adds bytes; reaching size completes the item
	bool Complete( uint64_t id );
	bool Fail( uint64_t id, const std::string &err, bool retryable );   // retryable + retries left: back to Queued after 1s,2s,4s.. (max 60s); else Failed
	void SetGlobalCap( int64_t bps ) { global_.SetRate( bps ); }
	void NoteRealtime( int64_t bytes ) { global_.Charge( bytes ); }     // voice / screen-share bytes just sent
	const TransferItem *Find( uint64_t id ) const; std::vector<TransferItem> Items() const;
	int ActiveCount() const; void ClearFinished();
	Json ToJson() const;                          // persistent state; Active is saved as Queued (the process will have restarted)
	bool FromJson( const Json &j );               // validates everything; on false the queue is unchanged
private:
	TransferItem *F( uint64_t id ); Clock clk_; TokenBucket global_; std::map<uint64_t, TransferItem> items_; std::map<uint64_t, TokenBucket> caps_; uint64_t next_ = 1; int maxActive_;
};
}

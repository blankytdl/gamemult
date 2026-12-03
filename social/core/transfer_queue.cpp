#include "transfer_queue.h"
#include <algorithm>
#include <cmath>
namespace gl::social::core {
namespace { constexpr size_t kMaxItems = 10000; constexpr int64_t kUnlimited = INT64_C( 1 ) << 50; }
int64_t TokenBucket::cap() const { return std::max<int64_t>( rate_, 16 * 1024 ); }   // one second of burst, at least 16 KB so tiny caps still progress
void TokenBucket::SetRate( int64_t r ) { Refill(); rate_ = r < 0 ? 0 : r; tokens_ = std::min( tokens_, cap() ); if ( rate_ && last_ < 0 ) tokens_ = 0; }
void TokenBucket::Refill() {
	int64_t now = clk_(); if ( last_ < 0 ) { last_ = now; return; } int64_t dt = now - last_; if ( dt <= 0 ) return; last_ = now;
	if ( rate_ ) tokens_ = std::min<int64_t>( cap(), tokens_ + dt * rate_ / 1000 );
}
int64_t TokenBucket::Available() { if ( !rate_ ) return kUnlimited; Refill(); return std::max<int64_t>( 0, tokens_ ); }
int64_t TokenBucket::Take( int64_t want ) { if ( want <= 0 ) return 0; int64_t a = Available(); int64_t g = std::min( want, a ); if ( rate_ ) tokens_ -= g; return g; }
void TokenBucket::Charge( int64_t b ) { if ( !rate_ || b <= 0 ) return; Refill(); tokens_ = std::max<int64_t>( tokens_ - b, -10 * rate_ ); }   // debt is bounded to 10 s of the cap: bulk is starved for at most ~10 s
void TokenBucket::Debit( int64_t b ) { if ( !rate_ || b <= 0 ) return; Refill(); tokens_ = std::max<int64_t>( tokens_ - b, -( 10 * rate_ + 4 * 1024 * 1024 ) ); }
const char *QStateName( QState s ) { switch ( s ) { case QState::Queued: return "queued"; case QState::Active: return "active"; case QState::Paused: return "paused"; case QState::Done: return "done"; case QState::Failed: return "failed"; case QState::Cancelled: return "cancelled"; } return "?"; }

TransferItem *TransferQueue::F( uint64_t id ) { auto it = items_.find( id ); return it == items_.end() ? nullptr : &it->second; }
const TransferItem *TransferQueue::Find( uint64_t id ) const { auto it = items_.find( id ); return it == items_.end() ? nullptr : &it->second; }
uint64_t TransferQueue::Add( const std::string &name, bool up, int64_t size, int prio ) {
	if ( size < 0 || items_.size() >= kMaxItems ) return 0; TransferItem t; t.id = next_++; t.name = name.substr( 0, 256 ); t.upload = up; t.size = size; t.priority = std::clamp( prio, -100, 100 ); items_[t.id] = t; return t.id;
}
bool TransferQueue::Pause( uint64_t id ) { auto *t = F( id ); if ( !t || ( t->state != QState::Queued && t->state != QState::Active ) ) return false; t->state = QState::Paused; return true; }
bool TransferQueue::Resume( uint64_t id ) { auto *t = F( id ); if ( !t || t->state != QState::Paused ) return false; t->state = QState::Queued; return true; }
bool TransferQueue::Cancel( uint64_t id ) { auto *t = F( id ); if ( !t || t->state == QState::Done || t->state == QState::Cancelled ) return false; t->state = QState::Cancelled; caps_.erase( id ); return true; }
bool TransferQueue::Retry( uint64_t id ) { auto *t = F( id ); if ( !t || ( t->state != QState::Failed && t->state != QState::Cancelled ) ) return false; t->state = QState::Queued; t->retries = 0; t->nextTryMs = 0; t->error.clear(); return true; }
bool TransferQueue::SetPriority( uint64_t id, int p ) { auto *t = F( id ); if ( !t ) return false; t->priority = std::clamp( p, -100, 100 ); return true; }
bool TransferQueue::SetCap( uint64_t id, int64_t bps ) { auto *t = F( id ); if ( !t ) return false; t->capBps = bps < 0 ? 0 : bps; if ( !t->capBps ) caps_.erase( id ); else { auto it = caps_.emplace( id, TokenBucket( clk_ ) ).first; it->second.SetRate( t->capBps ); } return true; }
uint64_t TransferQueue::AddActive( const std::string &name, bool up, int64_t size ) { uint64_t id = Add( name, up, size ); if ( id ) items_[id].state = QState::Active; return id; }
int64_t TransferQueue::AllowBytes( uint64_t id ) {
	auto *t = F( id ); if ( !t || t->state != QState::Active ) return 0; int64_t a = global_.Available(); auto c = caps_.find( id ); if ( c != caps_.end() ) a = std::min( a, c->second.Available() ); return a;
}
void TransferQueue::Debit( uint64_t id, int64_t b ) { if ( b <= 0 || !F( id ) ) return; global_.Debit( b ); auto c = caps_.find( id ); if ( c != caps_.end() ) c->second.Debit( b ); }
int TransferQueue::ActiveCount() const { int n = 0; for ( auto &kv : items_ ) if ( kv.second.state == QState::Active ) ++n; return n; }
std::vector<uint64_t> TransferQueue::StartReady() {
	std::vector<TransferItem *> q; int64_t now = clk_(); for ( auto &kv : items_ ) if ( kv.second.state == QState::Queued && kv.second.nextTryMs <= now ) q.push_back( &kv.second );
	std::stable_sort( q.begin(), q.end(), []( const TransferItem *a, const TransferItem *b ) { return a->priority != b->priority ? a->priority > b->priority : a->id < b->id; } );
	std::vector<uint64_t> out; int downloads = 0; for ( auto &kv : items_ ) if ( kv.second.state == QState::Active && !kv.second.upload ) ++downloads;
	for ( auto *t : q ) { if ( !t->upload ) { if ( downloads >= maxActive_ ) continue; ++downloads; } t->state = QState::Active; out.push_back( t->id ); } return out;
}
int64_t TransferQueue::Grant( uint64_t id, int64_t want ) {
	auto *t = F( id ); if ( !t || t->state != QState::Active || want <= 0 ) return 0; want = std::min( want, t->size - t->done ); if ( want <= 0 ) return 0;
	auto c = caps_.find( id ); int64_t g = std::min( want, global_.Available() ); if ( c != caps_.end() ) g = std::min( g, c->second.Available() );
	if ( g <= 0 ) return 0; global_.Take( g ); if ( c != caps_.end() ) c->second.Take( g ); return g;
}
void TransferQueue::Progress( uint64_t id, int64_t b ) { auto *t = F( id ); if ( !t || t->state != QState::Active || b <= 0 ) return; t->done = std::min( t->size, t->done + b ); if ( t->done >= t->size ) Complete( id ); }
bool TransferQueue::Complete( uint64_t id ) { auto *t = F( id ); if ( !t || t->state != QState::Active ) return false; t->state = QState::Done; t->done = t->size; caps_.erase( id ); return true; }
bool TransferQueue::Fail( uint64_t id, const std::string &err, bool retryable ) {
	auto *t = F( id ); if ( !t || t->state != QState::Active ) return false; t->error = err.substr( 0, 256 );
	if ( retryable && t->retries < t->maxRetries ) { int64_t back = std::min<int64_t>( 60000, INT64_C( 1000 ) << t->retries ); ++t->retries; t->nextTryMs = clk_() + back; t->state = QState::Queued; } else t->state = QState::Failed;
	return true;
}
std::vector<TransferItem> TransferQueue::Items() const { std::vector<TransferItem> v; for ( auto &kv : items_ ) v.push_back( kv.second ); return v; }
void TransferQueue::ClearFinished() { for ( auto it = items_.begin(); it != items_.end(); ) { auto s = it->second.state; if ( s == QState::Done || s == QState::Cancelled ) { caps_.erase( it->first ); it = items_.erase( it ); } else ++it; } }

static Json Num( double n ) { Json j; j.type = Json::Num; j.n = n; return j; }
static Json Str( const std::string &s ) { Json j; j.type = Json::Str; j.s = s; return j; }
Json TransferQueue::ToJson() const {
	Json r; r.type = Json::Obj; r.o["next"] = Num( (double)next_ ); Json a; a.type = Json::Arr;
	for ( auto &kv : items_ ) { auto &t = kv.second; if ( t.state == QState::Done || t.state == QState::Cancelled ) continue;   // finished work is history, not state
		Json o; o.type = Json::Obj; o.o["id"] = Num( (double)t.id ); o.o["name"] = Str( t.name ); Json u; u.type = Json::Bool; u.b = t.upload; o.o["up"] = u; o.o["size"] = Num( (double)t.size ); o.o["done"] = Num( (double)t.done );
		o.o["state"] = Str( t.state == QState::Paused ? "paused" : t.state == QState::Failed ? "failed" : "queued" ); o.o["prio"] = Num( t.priority ); o.o["retries"] = Num( t.retries ); o.o["cap"] = Num( (double)t.capBps ); o.o["err"] = Str( t.error ); a.a.push_back( o ); }
	r.o["items"] = a; return r;
}
bool TransferQueue::FromJson( const Json &j ) {
	if ( j.type != Json::Obj ) return false; auto *arr = j.get( "items" ); if ( !arr || arr->type != Json::Arr || arr->a.size() > kMaxItems ) return false;
	std::map<uint64_t, TransferItem> in; uint64_t maxId = 0;
	for ( auto &o : arr->a ) { if ( o.type != Json::Obj ) return false; TransferItem t; double id = o.num( "id", -1 ), sz = o.num( "size", -1 ), dn = o.num( "done", -1 );
		if ( id < 1 || id > 9e15 || sz < 0 || sz > 9e15 || dn < 0 || dn > sz || id != std::floor( id ) || sz != std::floor( sz ) || dn != std::floor( dn ) ) return false;
		t.id = (uint64_t)id; t.size = (int64_t)sz; t.done = (int64_t)dn; t.name = o.str( "name" ).substr( 0, 256 ); t.error = o.str( "err" ).substr( 0, 256 ); auto *u = o.get( "up" ); t.upload = u && u->type == Json::Bool && u->b;
		std::string st = o.str( "state" ); if ( st == "paused" ) t.state = QState::Paused; else if ( st == "failed" ) t.state = QState::Failed; else if ( st == "queued" ) t.state = QState::Queued; else return false;
		t.priority = std::clamp( (int)o.num( "prio", 0 ), -100, 100 ); t.retries = std::clamp( (int)o.num( "retries", 0 ), 0, t.maxRetries ); t.capBps = (int64_t)std::max( 0.0, std::min( o.num( "cap", 0 ), 9e15 ) );
		if ( in.count( t.id ) ) return false; in[t.id] = t; maxId = std::max( maxId, t.id ); }
	items_ = in; caps_.clear(); next_ = std::max<uint64_t>( (uint64_t)j.num( "next", 1 ), maxId + 1 ); for ( auto &kv : items_ ) if ( kv.second.capBps ) SetCap( kv.first, kv.second.capBps ); return true;
}
}

// Node, part 4: cache policy glue. The rules live in BlobStore (Qt-free, unit-tested); this file decides what is PROTECTED (active transfers,
// contacts' profile pictures) and keeps the transfer objects and the UI in step with what was evicted.
#include "node.h"
namespace gl::social::core {
struct Node::Scope { Node &n; std::unique_lock<std::mutex> lk; explicit Scope( Node &x ) : n( x ), lk( x.mu_ ) {} ~Scope() { auto ev = std::move( n.pending_ ); n.pending_.clear(); lk.unlock(); for ( auto &f : ev ) f(); } };
std::set<std::string> Node::CacheProtected() {
	std::set<std::string> p; for ( auto &kv : transfers_ ) { TState st = kv.second->State(); if ( st != TState::Idle && st != TState::Done ) p.insert( kv.first ); }   // being downloaded / paused / waiting: never evicted
	for ( auto &c : contacts_ ) if ( !c.second.pfpId.empty() ) p.insert( c.second.pfpId );                                                                              // people's profile pictures
	for ( auto &r : rooms_ ) if ( !r.second.pic.empty() ) { Manifest m; std::string e; if ( ManifestFromJson2( r.second.pic, m, e ) ) p.insert( m.id ); }   // group pictures
	return p;
}
void Node::AfterEviction( const CacheReport &r ) {
	for ( auto &id : r.removedIds ) { transfers_.erase( id ); userPaused_.erase( id ); }   // a finished transfer whose file is gone must read as "not downloaded" again
	if ( r.removedIds.empty() ) return; auto ids = r.removedIds; Emit( [this, ids] { if ( ev_.cacheChanged ) ev_.cacheChanged( ids ); } );
}
CacheStats Node::CacheInfo() { Scope s( *this ); return blobs_.Stats( CacheProtected() ); }
void Node::SetCacheLimit( uint64_t bytes ) { Scope s( *this ); blobs_.SetLimit( bytes ); AfterEviction( blobs_.EnforceLimit( CacheProtected() ) ); }
CacheReport Node::EnforceCache() { Scope s( *this ); CacheReport r = blobs_.EnforceLimit( CacheProtected() ); AfterEviction( r ); return r; }
CacheReport Node::ClearCache( bool includePartial ) { Scope s( *this ); CacheReport r = blobs_.Clear( includePartial, CacheProtected() ); AfterEviction( r ); return r; }
void Node::TouchCached( const std::string &id ) { Scope s( *this ); blobs_.Touch( id ); }
void Node::TickCache() {   // called with the node lock held, from Tick(): cheap unless the cache is over its limit
	int64_t now = Now(); if ( now - lastCacheCheck_ >= 5000 ) { lastCacheCheck_ = now; if ( blobs_.Limit() ) { CacheStats st = blobs_.Stats( CacheProtected() ); if ( st.totalBytes > st.limit ) AfterEviction( blobs_.EnforceLimit( CacheProtected() ) ); } }
	if ( now - lastMetaFlush_ >= 30000 ) { lastMetaFlush_ = now; blobs_.FlushMeta(); }
}
}

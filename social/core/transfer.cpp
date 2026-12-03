#include "transfer.h"
#include <algorithm>
namespace gl::social::core {
bool Transfer::Start( std::string &err ) { if ( !s_.Open( m_, err ) ) return false; started_ = true; paused_ = false; return true; }
void Transfer::Pause() { paused_ = true; inflight_.clear(); for ( auto &kv : peers_ ) kv.second.inflight = 0; }
void Transfer::Resume() { if ( started_ ) paused_ = false; }
void Transfer::PeerOnline( const std::string &peer, const PieceMap &has ) { Peer &p = peers_[peer]; if ( p.banned ) return; p.online = true; p.has = has.size() == m_.PieceCount() ? has : PieceMap( m_.PieceCount() ); }
void Transfer::PeerHas( const std::string &peer, size_t piece ) { auto it = peers_.find( peer ); if ( it != peers_.end() && !it->second.banned ) it->second.has.Set( piece ); }
void Transfer::Release( const std::string &peer ) { for ( auto it = inflight_.begin(); it != inflight_.end(); ) it = it->second.first == peer ? inflight_.erase( it ) : std::next( it ); auto p = peers_.find( peer ); if ( p != peers_.end() ) p->second.inflight = 0; }
void Transfer::PeerPaused( const std::string &peer ) { auto it = peers_.find( peer ); if ( it == peers_.end() ) return; it->second.pausedByPeer = true; Release( peer ); }
void Transfer::PeerResumed( const std::string &peer ) { auto it = peers_.find( peer ); if ( it != peers_.end() ) it->second.pausedByPeer = false; }
void Transfer::PeerOffline( const std::string &peer ) { auto it = peers_.find( peer ); if ( it == peers_.end() ) return; it->second.online = false; Release( peer ); }
std::vector<PieceRequest> Transfer::Pump( int64_t now, size_t maxNew ) {
	std::vector<PieceRequest> out; if ( !started_ || paused_ ) return out;
	// requests that were never answered: free them, a strike for the peer
	std::set<std::string> silent;   // one strike per peer per round, however many requests it left unanswered
	for ( auto it = inflight_.begin(); it != inflight_.end(); ) { if ( now - it->second.second > o_.timeoutMs ) { auto &p = peers_[it->second.first]; p.inflight = std::max( 0, p.inflight - 1 ); silent.insert( it->second.first ); it = inflight_.erase( it ); } else ++it; }
	for ( auto &name : silent ) { auto &p = peers_[name]; if ( ++p.strikes >= o_.maxStrikes ) { p.banned = true; p.online = false; } }
	PieceMap mine = s_.Map( m_.id ); if ( mine.Complete() ) return out;
	// rarest first among pieces that some usable peer has
	size_t n = m_.PieceCount(); std::vector<std::pair<int, size_t>> cand;
	for ( size_t i = 0; i < n; i++ ) { if ( mine.Has( i ) || inflight_.count( i ) ) continue; int c = 0; for ( auto &kv : peers_ ) if ( kv.second.online && !kv.second.banned && !kv.second.pausedByPeer && kv.second.has.Has( i ) ) c++; if ( c ) cand.push_back( { c, i } ); }
	std::sort( cand.begin(), cand.end() );
	for ( auto &ci : cand ) {
		if ( int( inflight_.size() ) >= o_.maxInflight || out.size() >= maxNew ) break; size_t i = ci.second; std::string best; int bestLoad = 1 << 30;
		for ( auto &kv : peers_ ) { Peer &p = kv.second; if ( !p.online || p.banned || p.pausedByPeer || !p.has.Has( i ) || p.inflight >= o_.perPeer ) continue; if ( p.inflight < bestLoad ) { bestLoad = p.inflight; best = kv.first; } }   // least busy peer
		if ( best.empty() ) continue; peers_[best].inflight++; inflight_[i] = { best, now }; out.push_back( { best, i } );
	}
	return out;
}
bool Transfer::OnPiece( const std::string &peer, size_t piece, const std::string &data, int64_t now, std::string &err ) {
	auto f = inflight_.find( piece ); Peer &p = peers_[peer]; if ( f != inflight_.end() && f->second.first == peer ) { inflight_.erase( f ); p.inflight = std::max( 0, p.inflight - 1 ); }
	else if ( f == inflight_.end() && !Missing( piece ) ) return true;   // late duplicate of something we already have
	else { err = "unrequested piece"; return false; }
	if ( !s_.WritePiece( m_.id, piece, data, err ) ) { if ( ++p.strikes >= o_.maxStrikes ) { p.banned = true; p.online = false; Release( peer ); } return false; }
	recv_.push_back( { now, data.size() } ); while ( !recv_.empty() && now - recv_.front().first > 5000 ) recv_.erase( recv_.begin() ); return true;
}
void Transfer::OnReject( const std::string &peer, size_t piece ) { auto f = inflight_.find( piece ); if ( f != inflight_.end() && f->second.first == peer ) { inflight_.erase( f ); auto &p = peers_[peer]; p.inflight = std::max( 0, p.inflight - 1 ); } auto it = peers_.find( peer ); if ( it != peers_.end() ) { PieceMap fresh( m_.PieceCount() ); for ( size_t i = 0; i < m_.PieceCount(); i++ ) if ( i != piece && it->second.has.Has( i ) ) fresh.Set( i ); it->second.has = fresh; } }
int Transfer::Sources() const {
	PieceMap mine = s_.Map( m_.id ); int c = 0; for ( auto &kv : peers_ ) { const Peer &p = kv.second; if ( !p.online || p.banned || p.pausedByPeer ) continue; for ( size_t i = 0; i < m_.PieceCount(); i++ ) if ( !mine.Has( i ) && p.has.Has( i ) ) { c++; break; } } return c;
}
TState Transfer::State() const {
	if ( !started_ ) return TState::Idle; if ( s_.IsComplete( m_.id ) ) return TState::Done; if ( paused_ ) return TState::Paused;
	if ( Sources() == 0 && inflight_.empty() ) {   // nobody usable: is that because they paused, or because nobody is here?
		PieceMap mine = s_.Map( m_.id ); for ( auto &kv : peers_ ) { const Peer &p = kv.second; if ( !p.online || p.banned || !p.pausedByPeer ) continue; for ( size_t i = 0; i < m_.PieceCount(); i++ ) if ( !mine.Has( i ) && p.has.Has( i ) ) return TState::PeerPaused; }
		return TState::Waiting;
	}
	return TState::Active;
}
std::vector<std::string> Transfer::PausedPeers() const {
	std::vector<std::string> out; PieceMap mine = s_.Map( m_.id );
	for ( auto &kv : peers_ ) { const Peer &p = kv.second; if ( !p.online || p.banned || !p.pausedByPeer ) continue; for ( size_t i = 0; i < m_.PieceCount(); i++ ) if ( !mine.Has( i ) && p.has.Has( i ) ) { out.push_back( kv.first ); break; } }
	return out;
}
int64_t Transfer::SpeedBps( int64_t now ) const { uint64_t b = 0; for ( auto &r : recv_ ) if ( now - r.first <= 5000 ) b += r.second; return int64_t( b / 5 ); }
}

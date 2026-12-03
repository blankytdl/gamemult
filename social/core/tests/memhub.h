// An in-memory network for deterministic tests: nodes and raw (hostile) clients are "sinks"; Connect/Send/Close queue events that Run() delivers in order.
#pragma once
#include "../node.h"
#include <deque>
#include <map>
namespace gl::social::core {
struct Sink { virtual ~Sink() = default; virtual void OnOpen( int link, bool outgoing ) = 0; virtual void OnBytes( int link, const std::string &d ) = 0; virtual void OnClose( int link ) = 0; };
class MemHub {
public:
	void Register( const std::string &addr, Sink *s ) { eps_[addr] = s; up_[addr] = true; }
	void SetUp( const std::string &addr, bool up ) { up_[addr] = up; if ( !up ) { for ( auto it = peer_.begin(); it != peer_.end(); ) { /* drop its links */ ++it; } } }
	int Connect( Sink *from, const std::string &addr ) {
		auto e = eps_.find( addr ); if ( e == eps_.end() || !up_[addr] ) return 0; connects_++; int a = next_++, b = next_++; peer_[a] = { b, e->second }; peer_[b] = { a, from }; owner_[a] = from; owner_[b] = e->second;
		q_.push_back( { 0, e->second, b, false, "" } ); q_.push_back( { 0, from, a, true, "" } ); return a;
	}
	void Send( int link, const std::string &d ) { auto p = peer_.find( link ); if ( p == peer_.end() ) return; sent_ += d.size(); q_.push_back( { 1, p->second.second, p->second.first, false, d } ); }
	void Close( int link ) { auto p = peer_.find( link ); if ( p == peer_.end() ) return; auto o = p->second; peer_.erase( link ); peer_.erase( o.first ); q_.push_back( { 2, o.second, o.first, false, "" } ); }
	void CutAll( Sink *who ) { std::vector<int> ls; for ( auto &kv : owner_ ) if ( kv.second == who && peer_.count( kv.first ) ) ls.push_back( kv.first ); for ( int l : ls ) { auto p = peer_.find( l ); if ( p == peer_.end() ) continue; auto o = p->second; peer_.erase( l ); peer_.erase( o.first ); q_.push_back( { 2, o.second, o.first, false, "" } ); q_.push_back( { 2, who, l, false, "" } ); } }
	void Detach( Sink *s ) {   // a sink is going away (a test's hostile client): forget it, close its links, drop events addressed to it
		for ( auto it = eps_.begin(); it != eps_.end(); ) it = it->second == s ? eps_.erase( it ) : std::next( it );
		for ( auto &e : q_ ) if ( e.to == s ) e.to = nullptr;
		std::vector<int> mine; for ( auto &kv : peer_ ) if ( kv.second.second == s ) mine.push_back( kv.first );   // kv.first is the link id on the OTHER side
		for ( int other : mine ) { auto p = peer_.find( other ); if ( p == peer_.end() ) continue; int theirs = p->second.first; Sink *o = owner_.count( other ) ? owner_[other] : nullptr; peer_.erase( other ); peer_.erase( theirs ); if ( o ) q_.push_back( { 2, o, other, false, "" } ); }
	}
	int Run( int maxEvents = 100000 ) { int n = 0; while ( !q_.empty() && n++ < maxEvents ) { Ev e = q_.front(); q_.pop_front(); if ( !e.to ) continue; if ( e.kind == 0 ) e.to->OnOpen( e.link, e.outgoing ); else if ( e.kind == 1 ) e.to->OnBytes( e.link, e.data ); else e.to->OnClose( e.link ); } return n; }
	size_t sent_ = 0; int connects_ = 0;
private:
	struct Ev { int kind; Sink *to; int link; bool outgoing; std::string data; };
	std::map<std::string, Sink *> eps_; std::map<std::string, bool> up_; std::map<int, std::pair<int, Sink *>> peer_; std::map<int, Sink *> owner_; std::deque<Ev> q_; int next_ = 1;
};
class MemTransport : public Transport {
public:
	MemTransport( MemHub &h, Sink *s ) : h_( h ), s_( s ) {}
	int Connect( const std::string &addr ) override { return h_.Connect( s_, addr ); }
	void Send( int link, const std::string &b ) override { h_.Send( link, b ); }
	void Close( int link ) override { h_.Close( link ); }
private:
	MemHub &h_; Sink *s_;
};
}

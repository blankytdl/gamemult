// Node, watch together: a member who starts a watch session tells the other members of the chat where to join. The announcement is a SIGNED
// envelope of type "watch" from an authenticated link, accepted only if both ends are members of the room, fresh (60 s) and newer than the last
// one from that sender. It carries the address and password of the host's room server, so it goes to members only and is never stored or
// forwarded. The session itself (a Syncplay-compatible server on the virtual LAN) is in social/core/watch/.
#include "node.h"
#include <gl/json.h>
namespace gl::social::core {
struct Node::Scope { Node &n; std::unique_lock<std::mutex> lk; explicit Scope( Node &x ) : n( x ), lk( x.mu_ ) {} ~Scope() { auto ev = std::move( n.pending_ ); n.pending_.clear(); lk.unlock(); for ( auto &f : ev ) f(); } };
int Node::SendWatch( const std::string &room, const std::string &bodyJson ) {
	Scope s( *this ); if ( bodyJson.size() > 2048 || !Member( room, me_ ) ) return 0; Json b; if ( !ParseJson( bodyJson, b ) || b.type != Json::Obj ) return 0;
	std::string op = b.str( "op" ); if ( op != "open" && op != "close" ) return 0; auto rm = rooms_.find( room ); if ( rm == rooms_.end() ) return 0; int sent = 0;
	if ( op == "open" ) openWatch_[room] = bodyJson; else openWatch_.erase( room );
	for ( auto &m : rm->second.members ) { if ( m == me_ ) continue; Link *l = LinkOf( m ); if ( !l || !l->authed ) { if ( op == "open" ) EnsureLink( m ); continue; } Envelope e; e.type = "watch"; e.room = room; e.id = RandHex( 8 ); e.body = bodyJson; SendEnv( l->id, e ); sent++; }
	return sent;
}
void Node::ResendWatchTo( const std::string &key ) {   // a member's link just came up: if we are hosting a session in a chat they belong to, they get the invitation now
	Link *l = LinkOf( key ); if ( !l || !l->authed ) return;
	for ( auto &kv : openWatch_ ) { if ( !Member( kv.first, key ) ) continue; Envelope e; e.type = "watch"; e.room = kv.first; e.id = RandHex( 8 ); e.body = kv.second; SendEnv( l->id, e ); }
}
void Node::OnWatch( Link &l, const Envelope &e, const Json &b ) {
	const std::string &room = e.room; if ( !Member( room, me_ ) || !Member( room, l.key ) ) return;   // only members of the chat
	std::string op = b.str( "op" ); if ( op != "open" && op != "close" ) return; int64_t skew = Now() - e.ts; if ( skew > 60000 || skew < -60000 ) return;   // fresh
	double ctr = b.num( "ctr" ); if ( !( ctr >= 1 && ctr < 9e15 ) ) return; auto &last = watchCtr_[l.key]; if ( !( ctr > last ) ) return; last = ctr;                  // newer than the last one from this member
	if ( op == "open" ) { std::string host = b.str( "host" ); int port = (int)b.num( "port" ); if ( host.empty() || host.size() > 64 || port < 1 || port > 65535 ) return; }
	WatchEvent ev; ev.room = room; ev.from = l.key; ev.body = e.body; Emit( [this, ev] { if ( ev_.watch ) ev_.watch( ev ); } );
}
}

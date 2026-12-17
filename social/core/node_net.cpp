// Node, the shared network: members, rooms and chat that every participating PC keeps a signed copy of (netlog.h), synchronised over the authenticated links
// (netsync.h). The Node only supplies the transport (a signed "net" envelope per body, accepted from authenticated links only) and the identity; who may do
// what is decided by the log's own rules on every PC, never by who connected or from which address.
#include "node.h"
#include "netlog_crypto.h"
#include <gl/identity.h>
#include <gl/json.h>
namespace gl::social::core {
struct Node::Scope { Node &n; std::unique_lock<std::mutex> lk; explicit Scope( Node &x ) : n( x ), lk( x.mu_ ) {} ~Scope() { auto ev = std::move( n.pending_ ); n.pending_.clear(); lk.unlock(); for ( auto &f : ev ) f(); } };
void Node::InitNet() {
	NetSyncHooks h; h.now = [this] { return Now(); }; h.changed = [this] { Emit( [this] { if ( ev_.net ) ev_.net(); } ); };
	h.send = [this]( const std::string &key, const std::string &body ) { Link *l = LinkOf( key ); if ( !l || !l->authed ) return; Envelope e; e.type = "net"; e.id = RandHex( 8 ); e.body = body; SendEnv( l->id, e ); };   // called with the node lock held
	net_ = std::make_unique<NetSync>( OpenSslNetCrypto(), h, me_, SignerFor( id_ ), cfg_.dataDir + "/net" );
}
void Node::OnNet( Link &l, const Envelope &e, const Json & ) { if ( net_ && e.body.size() <= ( 3u << 20 ) ) net_->OnMessage( l.key, e.body ); }
bool Node::NetCreate( const std::string &name, std::string &err ) { Scope s( *this ); return net_->Create( name, cfg_.name, err ); }
bool Node::NetJoin( const std::string &netId, std::string &err ) { Scope s( *this ); return net_->Expect( netId, cfg_.name, err ); }
void Node::NetLeave() { Scope s( *this ); net_->Forget(); }
NetView Node::NetInfo() { Scope s( *this ); return net_->View(); }
std::vector<ChatMsg> Node::NetMessages( const std::string &room ) { Scope s( *this ); if ( !net_->Active() ) return {}; auto &m = net_->Log()->State().messages; auto it = m.find( room ); return it == m.end() ? std::vector<ChatMsg>() : it->second; }
bool Node::NetApprove( const std::string &key, Role role, std::string &err ) { Scope s( *this ); return net_->ApproveJoin( key, role, err ); }
bool Node::NetReject( const std::string &key ) { Scope s( *this ); return net_->RejectJoin( key ); }
bool Node::NetRemove( const std::string &key, std::string &err ) { Scope s( *this ); return net_->RemoveMember( key, err ); }
bool Node::NetSetRole( const std::string &key, Role role, std::string &err ) { Scope s( *this ); return net_->SetRole( key, role, err ); }
bool Node::NetSetRoomPicture( const std::string &room, const std::string &b, std::string &err ) { Scope s( *this ); return net_->SetRoomPicture( room, b, err ); }
bool Node::NetMarkRead( const std::string &room, std::string &err ) { Scope s( *this ); return net_->MarkRead( room, err ); }
bool Node::NetCreateRoom( const std::string &name, const std::string &desc, bool g, std::string &roomId, std::string &err ) { Scope s( *this ); return net_->CreateRoom( name, desc, g, roomId, err ); }
bool Node::NetSend( const std::string &room, const std::string &text, std::string &msgId, std::string &err ) { Scope s( *this ); return net_->SendMessage( room, text, msgId, err ); }
}

// Node, part 3: file offers, click-to-download, the swarm over real links, pause on both sides, profile pictures, Tick().
#include "node.h"
#include <algorithm>
#include <filesystem>
#include <gl/identity.h>
#include <gl/json.h>
namespace fs = std::filesystem;
namespace gl::social::core {
struct Node::Scope { Node &n; std::unique_lock<std::mutex> lk; explicit Scope( Node &x ) : n( x ), lk( x.mu_ ) {} ~Scope() { auto ev = std::move( n.pending_ ); n.pending_.clear(); lk.unlock(); for ( auto &f : ev ) f(); } };
static std::string Q( const std::string &s ) { return "\"" + JsonEscape( s ) + "\""; }

void Node::RegisterOffer( const Manifest &m, const std::string &room, const std::string &from, bool mine ) {
	Offer &o = offers_[m.id]; if ( o.m.id.empty() ) { o.m = m; o.from = from; o.mine = mine; } if ( !room.empty() ) o.rooms.insert( room ); if ( mine ) o.mine = true;
}
bool Node::MayFetch( const std::string &id, const std::string &key ) const {   // files go only to members of a room where they were shared (profile pictures: to any authenticated peer)
	auto o = offers_.find( id ); if ( o == offers_.end() ) return false; if ( o->second.isPublic ) return true; for ( auto &r : o->second.rooms ) if ( Member( r, key ) ) return true; return false;
}
std::vector<std::string> Node::FileAudience( const std::string &id ) const {
	std::set<std::string> s; auto o = offers_.find( id ); if ( o == offers_.end() ) return {}; if ( !o->second.from.empty() && o->second.from != me_ ) s.insert( o->second.from );
	for ( auto &r : o->second.rooms ) { auto rm = rooms_.find( r ); if ( rm != rooms_.end() ) for ( auto &m : rm->second.members ) if ( m != me_ ) s.insert( m ); }
	return std::vector<std::string>( s.begin(), s.end() );
}
Transfer *Node::GetTransfer( const std::string &id, bool create ) {
	auto t = transfers_.find( id ); if ( t != transfers_.end() ) return t->second.get(); auto o = offers_.find( id ); if ( !create || o == offers_.end() || o->second.mine ) return nullptr;
	return ( transfers_[id] = std::make_unique<Transfer>( blobs_, o->second.m ) ).get();
}
void Node::AskFile( const std::string &id ) {
	lastAsk_[id] = Now(); for ( auto &k : FileAudience( id ) ) { EnsureLink( k ); FileCtl c; c.kind = "ask"; c.id = id; SendTo( k, EncodeFileCtl( c ) ); }
}
void Node::PumpTransfers() {
	for ( auto &kv : transfers_ ) {
		Transfer &t = *kv.second; TState st = t.State(); if ( st == TState::Idle || st == TState::Done || st == TState::Paused ) continue;
		const Manifest &m = t.GetManifest(); size_t maxNew = size_t( -1 ); uint64_t it = DownloadItem( kv.first, true, true );   // a transfer restored after a restart joins the queue here
		if ( it ) { int64_t a = q_.AllowBytes( it ); if ( a <= 0 ) continue; if ( a < ( INT64_C( 1 ) << 40 ) ) maxNew = size_t( std::max<int64_t>( 1, a / std::max<int64_t>( 1, m.pieceSize ) ) ); }   // throttled: only as many requests as the caps allow now
		int64_t asked = 0;
		for ( auto &rq : t.Pump( Now(), maxNew ) ) { Link *l = LinkOf( rq.peer ); if ( !l ) { t.PeerOffline( rq.peer ); continue; } FileCtl c; c.kind = "req"; c.id = kv.first; c.piece = int64_t( rq.piece ); SendCtl( l->id, EncodeFileCtl( c ) ); asked += m.PieceLen( rq.piece ); }
		if ( it && asked ) q_.Debit( it, asked );
	}
}
// ---- bandwidth + queue. Downloads: one queue item per file (Queued until a slot is free); requests are paced by AllowBytes/Debit. Uploads: one Active item per
// file being served; a request that the caps cannot serve yet waits in deferred_ (and after 8 s the asker is told "paused" and later "resumed", so it never counts as a strike).
uint64_t Node::DownloadItem( const std::string &id, bool create, bool active ) {
	auto f = dlItem_.find( id );
	if ( f != dlItem_.end() ) { auto *qi = q_.Find( f->second ); if ( qi && qi->state != QState::Done && qi->state != QState::Failed && qi->state != QState::Cancelled ) return f->second; itemFile_.erase( f->second ); dlItem_.erase( f ); }
	auto o = offers_.find( id ); if ( !create || o == offers_.end() ) return 0;
	uint64_t n = active ? q_.AddActive( o->second.m.name, false, int64_t( o->second.m.size ) ) : q_.Add( o->second.m.name, false, int64_t( o->second.m.size ) ); if ( !n ) return 0;
	dlItem_[id] = n; itemFile_[n] = id; if ( perTransferBps_ ) q_.SetCap( n, perTransferBps_ ); return n;
}
uint64_t Node::UploadItem( const std::string &id ) {
	auto f = ulItem_.find( id );
	if ( f != ulItem_.end() ) { auto *qi = q_.Find( f->second ); if ( qi && qi->state == QState::Active ) return f->second; itemFile_.erase( f->second ); ulItem_.erase( f ); }
	auto o = offers_.find( id ); if ( o == offers_.end() ) return 0; uint64_t n = q_.AddActive( o->second.m.name, true, int64_t( o->second.m.size ) ); if ( !n ) return 0;
	ulItem_[id] = n; itemFile_[n] = id; if ( perTransferBps_ ) q_.SetCap( n, perTransferBps_ ); return n;
}
bool Node::ServePiece( const std::string &key, const std::string &id, int64_t piece ) {
	Link *l = LinkOf( key ); if ( !l ) return true; auto o = offers_.find( id );
	auto rej = [&]( const char *why ) { FileCtl r; r.kind = "rej"; r.id = id; r.piece = piece; r.why = why; SendCtl( l->id, EncodeFileCtl( r ) ); return true; };
	if ( o == offers_.end() || !MayFetch( id, key ) || !blobs_.Known( id ) || piece < 0 || piece >= int64_t( o->second.m.PieceCount() ) ) return rej( "missing" );
	if ( seeder_.IsPaused( id, key ) ) return rej( "paused" );
	uint64_t up = UploadItem( id ); if ( up && q_.AllowBytes( up ) <= 0 ) return false;   // throttled: keep the request
	std::string data, e2; if ( !seeder_.Serve( id, size_t( piece ), key, data, e2 ) ) return rej( e2 == Seeder::kPaused ? "paused" : "missing" );
	tr_.Send( l->id, EncodeFrame( FrameKind::Piece, EncodePiece( id, uint32_t( piece ), data ) ) ); if ( up ) { q_.Debit( up, int64_t( data.size() ) ); q_.Progress( up, int64_t( data.size() ) ); } return true;
}
void Node::ProcessDeferred() {
	int64_t now = Now();
	for ( auto it = deferred_.begin(); it != deferred_.end(); ) {
		Link *l = LinkOf( it->key ); if ( !l ) { it = deferred_.erase( it ); continue; }
		if ( now - it->at > 8000 ) { FileCtl r; r.kind = "rej"; r.id = it->id; r.piece = it->piece; r.why = "paused"; SendCtl( l->id, EncodeFileCtl( r ) ); resumeAsk_.insert( { it->key, it->id } ); it = deferred_.erase( it ); continue; }
		if ( ServePiece( it->key, it->id, it->piece ) ) it = deferred_.erase( it ); else ++it;
	}
	for ( auto it = resumeAsk_.begin(); it != resumeAsk_.end(); ) {
		Link *l = LinkOf( it->first ); if ( !l ) { it = resumeAsk_.erase( it ); continue; }
		bool pending = false; for ( auto &d : deferred_ ) if ( d.key == it->first && d.id == it->second ) { pending = true; break; }
		auto f = ulItem_.find( it->second ); bool room = f == ulItem_.end() || q_.AllowBytes( f->second ) > 0;
		if ( !pending && room && !seeder_.IsPaused( it->second, it->first ) ) { FileCtl s; s.kind = "state"; s.id = it->second; s.paused = false; SendCtl( l->id, EncodeFileCtl( s ) ); it = resumeAsk_.erase( it ); } else ++it;
	}
}
void Node::FinishQueued() {   // downloads that completed (or whose transfer is gone) give their slot back
	for ( auto &kv : dlItem_ ) { auto *qi = q_.Find( kv.second ); if ( !qi || qi->state != QState::Active ) continue; auto t = transfers_.find( kv.first ); if ( t == transfers_.end() ) q_.Cancel( kv.second ); else if ( t->second->State() == TState::Done ) q_.Complete( kv.second ); }
}
void Node::StartQueued() {
	for ( uint64_t n : q_.StartReady() ) {
		auto f = itemFile_.find( n ); if ( f == itemFile_.end() ) { q_.Cancel( n ); continue; } const std::string id = f->second; Transfer *t = GetTransfer( id, false ); if ( !t ) { q_.Cancel( n ); continue; }
		std::string e; if ( t->State() == TState::Idle ) { if ( !t->Start( e ) ) { q_.Fail( n, e, false ); continue; } } else t->Resume();
		userPaused_.erase( id ); SaveSets(); AskFile( id ); Emit( [this, id] { if ( ev_.transfer ) ev_.transfer( id ); } );
	}
}
void Node::SetBandwidth( int64_t total, int64_t per, int maxDl ) {
	Scope s( *this ); q_.SetGlobalCap( total < 0 ? 0 : total ); perTransferBps_ = per < 0 ? 0 : per; q_.SetMaxActive( maxDl );
	for ( auto &kv : itemFile_ ) q_.SetCap( kv.first, perTransferBps_ ); StartQueued(); PumpTransfers();
}
void Node::Tick() {
	Scope s( *this ); int64_t now = Now();
	if ( net_ ) { net_->Tick(); if ( net_->Active() ) for ( auto &m : net_->View().members ) if ( !m.me ) EnsureLink( m.key ); if ( net_->Waiting() ) for ( auto &kv : contacts_ ) EnsureLink( kv.first ); }   // a joiner dials everyone it knows: any member can hear the request   // the members of the shared network are dialled whenever their address is known
	for ( auto &kv : outbox_ ) { EnsureLink( kv.first ); }
	for ( auto &kv : roomAnnounce_ ) { EnsureLink( kv.first ); }
	for ( auto &kv : transfers_ ) {
		TState st = kv.second->State(); if ( st == TState::Idle || st == TState::Done || userPaused_.count( kv.first ) ) continue;
		for ( auto &k : FileAudience( kv.first ) ) EnsureLink( k );
		auto la = lastAsk_.find( kv.first ); if ( la == lastAsk_.end() || now - la->second >= cfg_.askEveryMs ) AskFile( kv.first );
	}
	q_.NoteRealtime( rtBytes_.exchange( 0 ) );   // voice / screen-share bytes are charged first: bulk gets what is left
	if ( now - lastQClean_ > 30000 ) { lastQClean_ = now; q_.ClearFinished(); for ( auto it = itemFile_.begin(); it != itemFile_.end(); ) { if ( q_.Find( it->first ) ) ++it; else { dlItem_.erase( it->second ); ulItem_.erase( it->second ); it = itemFile_.erase( it ); } } }
	ProcessDeferred(); FinishQueued(); StartQueued(); PumpTransfers(); TickCalls(); TickCache();
}
void Node::HandleFileCtl( Link &l, const std::string &json ) {
	FileCtl c; std::string err; if ( !DecodeFileCtl( json, c, err ) ) return; const std::string id = c.id; auto o = offers_.find( id );
	auto changed = [&] { Emit( [this, id] { if ( ev_.transfer ) ev_.transfer( id ); } ); };
	if ( c.kind == "ask" ) {
		if ( o == offers_.end() || !MayFetch( id, l.key ) || !blobs_.Known( id ) ) { FileCtl r; r.kind = "rej"; r.id = id; r.why = "missing"; SendCtl( l.id, EncodeFileCtl( r ) ); return; }
		FileCtl h; h.kind = "have"; h.id = id; h.mapHex = blobs_.Map( id ).ToHex(); SendCtl( l.id, EncodeFileCtl( h ) );
		FileCtl st; st.kind = "state"; st.id = id; st.paused = seeder_.IsPaused( id, l.key ); SendCtl( l.id, EncodeFileCtl( st ) ); return;
	}
	if ( c.kind == "req" ) { if ( !ServePiece( l.key, id, c.piece ) && deferred_.size() < 2048 ) deferred_.push_back( { l.key, id, c.piece, Now() } ); return; }   // throttled: served later by ProcessDeferred()
	Transfer *t = GetTransfer( id, false ); if ( !t ) return;   // only transfers the user started listen to answers
	if ( c.kind == "have" ) { auto &m = o->second.m; PieceMap pm; if ( PieceMap::FromHex( c.mapHex, m.PieceCount(), pm ) ) t->PeerOnline( l.key, pm ); }
	else if ( c.kind == "rej" ) { if ( c.why == "paused" ) t->PeerPaused( l.key ); else t->OnReject( l.key, size_t( c.piece ) ); }
	else if ( c.kind == "state" ) { if ( c.paused ) t->PeerPaused( l.key ); else t->PeerResumed( l.key ); }
	changed(); PumpTransfers();
}
void Node::HandlePiece( Link &l, const std::string &payload ) {
	std::string id, data, err; uint32_t idx; if ( !DecodePiece( payload, id, idx, data ) ) return; Transfer *t = GetTransfer( id, false ); if ( !t ) return;
	bool ok = t->OnPiece( l.key, idx, data, Now(), err ); (void)ok; Emit( [this, id] { if ( ev_.transfer ) ev_.transfer( id ); } );
	auto o = offers_.find( id ); if ( o != offers_.end() && o->second.isPublic && t->State() == TState::Done ) { std::string from = o->second.from; Emit( [this, from] { if ( ev_.profile ) ev_.profile( from ); } ); }
	PumpTransfers();
}
bool Node::Download( const std::string &id, std::string &err ) {
	Scope s( *this ); auto o = offers_.find( id ); if ( o == offers_.end() ) { err = "unknown file"; return false; } if ( o->second.mine ) { err = "this is your own file"; return false; }
	Transfer *t = GetTransfer( id, true ); if ( !t ) { err = "cannot start"; return false; }
	uint64_t it = DownloadItem( id, true, false ); if ( !it ) { err = "too many transfers in the queue"; return false; }
	if ( auto *qi = q_.Find( it ); qi && qi->state == QState::Paused ) q_.Resume( it );
	StartQueued(); PumpTransfers();   // a free slot: it starts right now; otherwise it waits as "queued"
	if ( auto *qi = q_.Find( it ); qi && qi->state == QState::Failed ) { err = qi->error.empty() ? "cannot start" : qi->error; return false; }
	Emit( [this, id] { if ( ev_.transfer ) ev_.transfer( id ); } ); return true;
}
void Node::PauseDownload( const std::string &id ) { Scope s( *this ); if ( Transfer *t = GetTransfer( id, false ) ) { t->Pause(); if ( uint64_t it = DownloadItem( id, false, false ) ) q_.Pause( it ); userPaused_.insert( id ); SaveSets(); Emit( [this, id] { if ( ev_.transfer ) ev_.transfer( id ); } ); } }
void Node::ResumeDownload( const std::string &id ) { Scope s( *this ); if ( Transfer *t = GetTransfer( id, false ) ) { (void)t; uint64_t it = DownloadItem( id, true, false ); if ( auto *qi = q_.Find( it ); qi && qi->state == QState::Paused ) q_.Resume( it ); StartQueued(); PumpTransfers(); Emit( [this, id] { if ( ev_.transfer ) ev_.transfer( id ); } ); } }
void Node::PauseUpload( const std::string &id, const std::string &peer ) {
	Scope s( *this ); if ( !offers_.count( id ) ) return; if ( peer.empty() ) { seeder_.Pause( id ); uploadPaused_.insert( id + "|*" ); } else { seeder_.PausePeer( id, peer ); uploadPaused_.insert( id + "|" + peer ); } SaveSets();
	FileCtl c; c.kind = "state"; c.id = id; c.paused = true; for ( auto &k : FileAudience( id ) ) if ( peer.empty() || k == peer ) SendTo( k, EncodeFileCtl( c ) );   // tell them now so their card says why
	Emit( [this, id] { if ( ev_.transfer ) ev_.transfer( id ); } );
}
void Node::ResumeUpload( const std::string &id, const std::string &peer ) {
	Scope s( *this ); if ( !offers_.count( id ) ) return; if ( peer.empty() ) { seeder_.Resume( id ); uploadPaused_.erase( id + "|*" ); } else { seeder_.ResumePeer( id, peer ); uploadPaused_.erase( id + "|" + peer ); } SaveSets();
	FileCtl c; c.kind = "state"; c.id = id; c.paused = false; for ( auto &k : FileAudience( id ) ) if ( ( peer.empty() || k == peer ) && !seeder_.IsPaused( id, k ) ) SendTo( k, EncodeFileCtl( c ) );
	Emit( [this, id] { if ( ev_.transfer ) ev_.transfer( id ); } );
}
std::string Node::SendFile( const std::string &room, const std::string &path, const std::string &name, std::string &err ) {
	Scope s( *this ); auto r = rooms_.find( room ); if ( r == rooms_.end() ) { err = "no such chat"; return ""; }
	Manifest m; if ( !BuildManifest( path, name.empty() ? fs::path( path ).filename().string() : name, m, err ) ) return ""; if ( !blobs_.AddSource( m, path, err ) ) return "";
	RegisterOffer( m, room, me_, true );
	StoredMsg msg; msg.id = RandHex( 12 ); msg.room = room; msg.from = me_; msg.fromName = cfg_.name; msg.ts = Now(); msg.outgoing = true; msg.deliv = Deliv::Sending; msg.manifestJson = ManifestToJson( m ); store_.Append( msg );
	for ( auto &k : r->second.members ) if ( k != me_ ) { AddOutbox( k, room, msg.id ); EnsureLink( k ); FlushOutbox( k ); }
	Emit( [this, msg] { if ( ev_.message ) ev_.message( msg ); } ); return m.id;
}
TransferInfo Node::Info( const std::string &id ) {
	Scope s( *this ); TransferInfo ti; auto o = offers_.find( id ); if ( o == offers_.end() ) return ti; ti.known = true; ti.name = o->second.m.name; ti.size = o->second.m.size; ti.incoming = !o->second.mine;
	if ( o->second.mine ) { ti.state = TState::Done; ti.done = ti.size; ti.uploadPaused = seeder_.Paused( id ); return ti; }
	{ auto d = dlItem_.find( id ); if ( d != dlItem_.end() ) if ( auto *qi = q_.Find( d->second ) ) ti.queued = qi->state == QState::Queued; }
	auto t = transfers_.find( id ); if ( t == transfers_.end() ) { ti.state = TState::Idle; return ti; }
	ti.state = t->second->State(); ti.done = t->second->BytesDone(); ti.sources = t->second->Sources(); ti.speedBps = t->second->SpeedBps( Now() );
	if ( ti.state == TState::PeerPaused ) { auto pp = t->second->PausedPeers(); if ( !pp.empty() ) { auto c = contacts_.find( pp[0] ); ti.pausedBy = c != contacts_.end() ? c->second.name : pp[0].substr( 0, 8 ); } }
	return ti;
}
bool Node::FilePath( const std::string &id, std::string &path ) { Scope s( *this ); return blobs_.FilePath( id, path ); }
bool Node::SaveToDownloads( const std::string &id, const std::string &dir, std::string &out, std::string &err ) { Scope s( *this ); return blobs_.SaveTo( id, dir, out, err ); }

// ---- profile pictures: small public files, fetched automatically (only from the contact that announced them)
bool Node::SetPicture( const std::string &path, std::string &err ) {
	Scope s( *this ); std::error_code ec; auto sz = fs::file_size( path, ec ); if ( ec || sz > cfg_.maxPfpBytes ) { err = "the picture must be under 256 KB"; return false; }
	Manifest m; if ( !BuildManifest( path, "picture", m, err ) ) return false; if ( !blobs_.AddSource( m, path, err ) ) return false;
	Offer &o = offers_[m.id]; o.m = m; o.mine = true; o.isPublic = true; o.from = me_; myPfpJson_ = ManifestToJson( m ); AnnounceProfile( "" ); return true;
}
void Node::RegisterPfp( const std::string &key, const Json &pfp ) {
	Manifest m; std::string err; if ( !ManifestFromJson( pfp, m, err ) || m.size > cfg_.maxPfpBytes ) return; Contact &c = contacts_[key]; if ( c.pfpId == m.id ) return; c.pfpId = m.id;
	Offer &o = offers_[m.id]; if ( o.m.id.empty() ) { o.m = m; o.from = key; } o.isPublic = true; if ( Transfer *t = GetTransfer( m.id, true ) ) { if ( t->State() == TState::Idle ) { std::string e2; t->Start( e2 ); } AskFile( m.id ); }
}
std::string Node::PictureFile( const std::string &key ) { Scope s( *this ); auto c = contacts_.find( key ); if ( c == contacts_.end() || c->second.pfpId.empty() ) return ""; std::string p; return blobs_.FilePath( c->second.pfpId, p ) ? p : ""; }
}

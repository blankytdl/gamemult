#include "watchcontroller.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
namespace gl::social {
namespace cw = core::watch;
static std::string S( const QString &q ) { return q.toStdString(); }
static QString Q( const std::string &s ) { return QString::fromStdString( s ); }
WatchController::WatchController( Env env, QObject *parent ) : QObject( parent ), env_( std::move( env ) ) {
	cw::WatchSession::Events ev;
	ev.changed = [this] { if ( !pending_.exchange( true ) ) QMetaObject::invokeMethod( this, "emitChanged", Qt::QueuedConnection ); };   // coalesced: many socket/player callbacks, one refresh
	ev.event = [this]( const cw::ClientEvent &e ) {
		if ( e.kind == cw::ClientEvent::Chat ) { QString u = Q( e.user ), t = Q( e.text ); QMetaObject::invokeMethod( this, [this, u, t] { emit chatLine( u, t ); }, Qt::QueuedConnection ); }
		else if ( e.kind == cw::ClientEvent::Message || e.kind == cw::ClientEvent::Warning || e.kind == cw::ClientEvent::Error ) { QString t = Q( e.text ), u = QString(); bool sys = true; QMetaObject::invokeMethod( this, [this, t, u, sys] { emit chatLine( u, t ); ( void )sys; }, Qt::QueuedConnection ); }
	};
	s_ = std::make_unique<cw::WatchSession>( ev ); load(); announceT_.setInterval( 15000 ); connect( &announceT_, &QTimer::timeout, this, &WatchController::reannounce );
}
WatchController::~WatchController() { if ( hosting_ ) announce( "close" ); s_.reset(); }
void WatchController::emitChanged() { pending_ = false; emit changed(); }
// ---------------------------------------------------------------- preferences
void WatchController::load() {
	QString dir = env_.dataDir ? env_.dataDir() : QString(); if ( dir.isEmpty() ) return; QFile f( QDir( dir ).filePath( "watch.json" ) ); if ( !f.open( QIODevice::ReadOnly ) ) return;
	QJsonObject o = QJsonDocument::fromJson( f.readAll() ).object(); playerExe_ = o["playerExe"].toString(); mediaDirs_.clear(); for ( auto v : o["mediaDirs"].toArray() ) if ( v.isString() && mediaDirs_.size() < 64 ) mediaDirs_ << v.toString();
	unpause_ = o["unpause"].toString() == "always" ? Always : IfOthersReady; slowdown_ = o["slowdown"].toBool( true );
}
void WatchController::save() const {
	QString dir = env_.dataDir ? env_.dataDir() : QString(); if ( dir.isEmpty() ) return; QDir().mkpath( dir ); QJsonObject o; o["playerExe"] = playerExe_; o["mediaDirs"] = QJsonArray::fromStringList( mediaDirs_ ); o["unpause"] = unpause_ == Always ? "always" : "others"; o["slowdown"] = slowdown_;
	QFile f( QDir( dir ).filePath( "watch.json" ) ); if ( f.open( QIODevice::WriteOnly | QIODevice::Truncate ) ) f.write( QJsonDocument( o ).toJson( QJsonDocument::Compact ) );
}
void WatchController::setPlayer( const QString &exe ) { playerExe_ = exe; save(); cw::PlayerChoice c; c.exe = S( exe ); c.kind = cw::KindOfExe( c.exe ); c.label = cw::FileNameOf( c.exe ); s_->SetPreferredPlayer( c ); emit changed(); }
void WatchController::setMediaDirs( const QStringList &d ) { mediaDirs_ = d; save(); for ( auto &x : d ) s_->AddMediaDir( S( x ) ); }
void WatchController::setUnpauseMode( Unpause u ) { unpause_ = u; save(); }
void WatchController::setSlowdown( bool on ) { slowdown_ = on; save(); }
cw::SessionConfig WatchController::config( const QString &syncRoom, const QString &password ) const {
	cw::SessionConfig c; c.username = S( env_.myName ? env_.myName() : QString( "Player" ) ); if ( c.username.empty() ) c.username = "Player"; c.room = S( syncRoom ); c.password = S( password ); for ( auto &d : mediaDirs_ ) c.mediaDirs.push_back( S( d ) );
	c.reconnectTries = 90;   /* ~3 min at 2 s: a VPN-backed GameLink session can take a while to come back */ c.sync.unpauseAction = unpause_ == Always ? cw::UnpauseAction::Always : cw::UnpauseAction::IfOthersReady; c.sync.slowOnDesync = slowdown_; return c;
}
// ---------------------------------------------------------------- invitations
QString WatchController::NameFor( const QString &key ) const { return env_.nameOf ? env_.nameOf( key ) : key.left( 8 ); }
void WatchController::announce( const char *op ) {
	if ( !env_.announce || room_.isEmpty() ) return; auto st = s_->Info(); QString ip = env_.bindIp ? env_.bindIp() : QString(); if ( ip.isEmpty() ) ip = Q( st.address ); ctr_ = std::max<qint64>( ctr_ + 1, QDateTime::currentMSecsSinceEpoch() );
	QJsonObject o; o["op"] = op; o["ctr"] = double( ctr_ ); if ( QString( op ) == "open" ) { o["host"] = ip; o["port"] = st.port; o["pass"] = password_; o["sroom"] = syncRoom_; o["title"] = env_.roomTitle ? env_.roomTitle( room_ ) : QString(); }
	env_.announce( room_, QString::fromUtf8( QJsonDocument( o ).toJson( QJsonDocument::Compact ) ) );
}
void WatchController::reannounce() { if ( hosting_ && s_->Active() ) announce( "open" ); }   // so a member who came online later, or reconnected, still gets the invitation
void WatchController::onAddressChanged( const QString &ip ) {
	if ( !hosting_ || !s_->Active() ) { waitingForAddress_ = false; return; }
	if ( ip.isEmpty() ) { if ( !waitingForAddress_ ) { waitingForAddress_ = true; emit notice( "Your GameLink connection dropped. The watch room continues when it is back." ); } return; }
	if ( Q( s_->Info().address ) == ip && s_->Info().hosting ) { waitingForAddress_ = false; return; }   // nothing changed (the same address came back)
	waitingForAddress_ = false; std::string e;
	if ( s_->Rebind( S( ip ), e ) ) { announce( "open" ); emit notice( "Your GameLink address changed to " + ip + ". The watch room moved with it; the others rejoin automatically." ); }
	else { QString why = Q( e ); leave(); emit notice( "The watch room could not move to your new GameLink address and was closed: " + why ); }
	emit changed();
}
void WatchController::onAnnouncement( const QString &room, const QString &fromKey, const QString &body ) {
	QJsonObject o = QJsonDocument::fromJson( body.toUtf8() ).object(); QString op = o["op"].toString();
	if ( op == "open" ) {
		WatchInvite v; v.room = room; v.fromKey = fromKey; v.host = o["host"].toString(); v.port = o["port"].toInt(); v.password = o["pass"].toString().left( 64 ); v.syncRoom = o["sroom"].toString().left( 35 ); v.title = o["title"].toString().left( 80 ); v.receivedMs = QDateTime::currentMSecsSinceEpoch();
		if ( v.host.isEmpty() || v.port < 1 || v.port > 65535 || v.syncRoom.isEmpty() ) return;
		if ( room_ == room && !hosting_ && fromKey == hostKey_ && s_->Active() ) {   // the host we joined re-announced: if it moved (its GameLink address changed) or we gave up while it was away, follow it; never for anyone else
			auto st = s_->Info(); bool sameRoom = v.syncRoom == syncRoom_ && v.password == password_; bool moved = v.host != joinedHost_ || v.port != joinedPort_; bool lost = st.phase == cw::SessionInfo::Failed || st.phase == cw::SessionInfo::Reconnecting;
			if ( !sameRoom ) { invites_[room] = v; emit changed(); return; }   // a new session by the same person: the usual invitation card
			if ( lost || ( moved && st.phase != cw::SessionInfo::Connected ) ) { std::string e; if ( s_->Retarget( S( v.host ), v.port, e ) ) { joinedHost_ = v.host; joinedPort_ = v.port; emit notice( NameFor( fromKey ) + " is back: reconnecting to the watch room." ); } else { joinedHost_ = v.host; joinedPort_ = v.port; } }
			invites_[room] = v; emit changed(); return; }
		bool fresh = !invites_.contains( room ) || invites_[room].host != v.host || invites_[room].port != v.port; invites_[room] = v;
		if ( fresh && room_ != room ) emit invitationReceived( room, NameFor( fromKey ) ); emit changed();
	} else if ( op == "close" ) {
		if ( invites_.contains( room ) && invites_[room].fromKey == fromKey ) { invites_.remove( room ); if ( room_ == room && !hosting_ ) { leave(); emit notice( NameFor( fromKey ) + " ended watching together." ); } emit changed(); }
	}
}
bool WatchController::invitation( const QString &room, WatchInvite *out ) const { auto it = invites_.find( room ); if ( it == invites_.end() ) return false; if ( QDateTime::currentMSecsSinceEpoch() - it->receivedMs > 60000 ) return false; if ( out ) *out = *it; return true; }
QString WatchController::inviterName( const QString &room ) const { auto it = invites_.find( room ); return it == invites_.end() ? QString() : NameFor( it->fromKey ); }
void WatchController::dismissInvitation( const QString &room ) { invites_.remove( room ); emit changed(); }
int WatchController::watching( const QString &room ) const {
	if ( room == room_ && s_->Active() ) { auto st = s_->Info(); return std::max<int>( 1, (int)st.snap.users.size() ); }
	return 0;
}
// ---------------------------------------------------------------- session
bool WatchController::start( const QString &room, QString &err ) {
	if ( s_->Active() ) { err = "You are already watching together in a chat. Leave it first."; return false; } QString ip = env_.bindIp ? env_.bindIp() : QString(); std::string e;
	if ( ip.isEmpty() ) { err = "Join a GameLink session first: watching together runs over the virtual LAN."; return false; }
	static const char *kAlpha = "abcdefghjkmnpqrstuvwxyz23456789"; QString pw; for ( int i = 0; i < 14; i++ ) pw += kAlpha[QRandomGenerator::system()->bounded( 31 )];
	room_ = room; password_ = pw; syncRoom_ = "GL-" + room.left( 10 ); hosting_ = true;
	if ( !s_->Host( S( ip ), 0, S( pw ), config( syncRoom_, pw ), e ) ) { err = Q( e ); room_.clear(); hosting_ = false; return false; }
	announce( "open" ); announceT_.start(); emit changed(); return true;
}
bool WatchController::join( const QString &room, QString &err ) {
	WatchInvite v; if ( !invitation( room, &v ) ) { err = "That invitation has expired. Ask them to start again."; return false; } if ( s_->Active() ) { err = "You are already watching together in a chat. Leave it first."; return false; } std::string e;
	room_ = room; syncRoom_ = v.syncRoom; password_ = v.password; hostKey_ = v.fromKey; joinedHost_ = v.host; joinedPort_ = v.port; hosting_ = false;
	if ( !s_->Join( S( v.host ), v.port, config( v.syncRoom, v.password ), e ) ) { err = Q( e ); room_.clear(); return false; } emit changed(); return true;
}
void WatchController::leave() { announceT_.stop(); if ( hosting_ ) announce( "close" ); s_->Leave(); QString r = room_; room_.clear(); hosting_ = false; if ( !r.isEmpty() ) invites_.remove( r ); emit changed(); }
// ---------------------------------------------------------------- players and the room
QList<WatchPlayerOption> WatchController::players() const { QList<WatchPlayerOption> o; for ( auto &c : cw::DetectPlayers() ) o.push_back( { Q( c.label ) + "  ·  " + Q( c.exe ), Q( c.exe ), c.kind == cw::PlayerKind::Vlc ? "vlc" : "mpv" } ); if ( !playerExe_.isEmpty() ) { bool have = false; for ( auto &x : o ) have = have || x.exe == playerExe_; if ( !have ) o.push_front( { QFileInfo( playerExe_ ).fileName() + "  ·  " + playerExe_, playerExe_, cw::KindOfExe( S( playerExe_ ) ) == cw::PlayerKind::Vlc ? "vlc" : "mpv" } ); } return o; }
bool WatchController::attachRunning( QString &err ) { std::string e; if ( !s_->AttachPlayer( "", e ) ) { err = Q( e ); return false; } emit changed(); return true; }
void WatchController::openFile( const QString &path ) {
	QFileInfo fi( path ); if ( fi.isFile() ) { QString d = fi.absolutePath(); if ( !mediaDirs_.contains( d ) ) { mediaDirs_ << d; save(); } s_->AddMediaDir( S( d ) ); }
	if ( !playerExe_.isEmpty() ) { cw::PlayerChoice c; c.exe = S( playerExe_ ); c.kind = cw::KindOfExe( c.exe ); c.label = cw::FileNameOf( c.exe ); s_->SetPreferredPlayer( c ); } s_->OpenFile( S( path ) );
}
void WatchController::playPause( bool paused ) { s_->ControlPause( paused ); } void WatchController::seek( double s ) { s_->ControlSeek( s ); } void WatchController::closePlayer() { s_->ClosePlayer( true ); emit changed(); }
void WatchController::setReady( bool r ) { s_->SetReady( r ); } void WatchController::sendChat( const QString &t ) { s_->SendChat( S( t ) ); } void WatchController::setOthersReady( const QString &u, bool r ) { s_->SetOthersReady( S( u ), r ); }
void WatchController::addToPlaylist( const QStringList &paths ) {
	auto st = s_->Info(); std::vector<std::string> list = st.snap.playlist; for ( auto &p : paths ) { QFileInfo fi( p ); if ( !fi.isFile() ) continue; QString d = fi.absolutePath(); if ( !mediaDirs_.contains( d ) ) mediaDirs_ << d; s_->AddMediaDir( S( d ) ); list.push_back( S( fi.fileName() ) ); } save(); s_->SetPlaylist( list );
}
void WatchController::removeFromPlaylist( int i ) { auto st = s_->Info(); auto list = st.snap.playlist; if ( i < 0 || i >= (int)list.size() ) return; list.erase( list.begin() + i ); s_->SetPlaylist( list ); }
void WatchController::playIndex( int i ) { s_->SetPlaylistIndex( i ); } void WatchController::clearPlaylist() { s_->SetPlaylist( {} ); }
WatchState WatchController::state() const {
	WatchState w; auto i = s_->Info(); w.room = room_; w.hosting = i.hosting; w.port = i.port; w.error = Q( i.error ); w.playerText = Q( i.playerText ); w.playerRunning = i.playerRunning; w.connections = i.connections;
	switch ( i.phase ) { case cw::SessionInfo::Idle: w.phase = WatchState::Idle; break; case cw::SessionInfo::Hosting: case cw::SessionInfo::Connecting: w.phase = WatchState::Starting; break; case cw::SessionInfo::Connected: w.phase = WatchState::Connected; break; case cw::SessionInfo::Reconnecting: w.phase = WatchState::Reconnecting; break; case cw::SessionInfo::Failed: w.phase = WatchState::Failed; break; }
	w.paused = i.snap.paused; w.position = i.snap.position; w.setBy = Q( i.snap.setBy ); w.fileName = Q( i.snap.file.name ); w.duration = i.snap.file.duration; w.ready = i.snap.ready; w.readiness = i.snap.readiness; w.rttMs = i.snap.rttMs; w.playlistIndex = i.snap.playlistIndex; for ( auto &p : i.snap.playlist ) w.playlist << Q( p );
	for ( auto &u : i.snap.users ) { WatchUser x; x.name = Q( u.name ); x.me = u.me; x.hasFile = u.hasFile; x.sameFile = u.sameFile; x.ready = u.ready; x.file = Q( u.file.name ); x.differences = Q( u.differences ); w.users << x; } return w;
}
}

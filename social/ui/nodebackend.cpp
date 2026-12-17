#include "nodebackend.h"
#include "../core/local_addrs.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <chrono>
#include <thread>
#include <QStandardPaths>
#include <gl/identity.h>
#include "../core/media/audiodsp.h"
#include "../core/settings_schema.h"
namespace gl::social {
using core::StoredMsg; using core::Deliv; using core::TState;
static QString Q( const std::string &s ) { return QString::fromStdString( s ); }
static std::string S( const QString &s ) { return s.toStdString(); }
static bool Hex64( const QString &s ) { static const QRegularExpression re( "^[0-9a-f]{64}$" ); return re.match( s ).hasMatch(); }

NodeBackend::NodeBackend( const NodeBackendOptions &o, QObject *parent ) : ChatBackend( parent ), opt_( o ) {
	qRegisterMetaType<core::StoredMsg>( "gl::social::core::StoredMsg" ); QDir().mkpath( o.dataDir ); loadSettings(); if ( !o.name.isEmpty() ) set_.name = o.name;
	if ( set_.downloadDir.isEmpty() ) set_.downloadDir = QStandardPaths::writableLocation( QStandardPaths::DownloadLocation ) + "/GameLink";
	core::ListenerOps lo; auto realCheck = []( const std::string &ip ) { return core::HasUsableLocalIpv4( ip ); }; lo.addressReady = opt_.addressReady ? opt_.addressReady : std::function<bool( const std::string & )>( realCheck ); lo.listen = [this]( const std::string &ip, int port ) { return tr_.ListenEx( ip, port ); }; lo.stop = [this] { tr_.StopListening(); };
	lo.nowMs = [] { return int64_t( std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now().time_since_epoch() ).count() ); }; listener_ = std::make_unique<core::ListenerSupervisor>( lo );
	id_ = std::make_unique<Identity>(); std::string err; if ( !id_->LoadOrCreate( S( o.dataDir + "/identity.key" ), err ) ) { err_ = "identity: " + Q( err ); return; }
	if ( !o.listenIp.isEmpty() ) { if ( !tr_.Listen( S( o.listenIp ), o.listenPort, err ) ) { err_ = "listen: " + Q( err ); return; } boundIp_ = o.listenIp; }
	core::NodeConfig c; c.dataDir = S( o.dataDir + "/node" ); c.name = S( set_.name ); core::NodeEvents ev; qRegisterMetaType<core::CallEvent>( "gl::social::core::CallEvent" );
	if ( !o.listenIp.isEmpty() ) setSubnet( o.listenIp );   // loopback/dev mode
	c.mediaHostOk = [this]( const std::string &h ) { unsigned a, b, cc, d; if ( sscanf( h.c_str(), "%u.%u.%u.%u", &a, &b, &cc, &d ) != 4 || a > 255 || b > 255 || cc > 255 || d > 255 ) return false; uint32_t net = subnet16_; return net != 0 && ( ( a << 8 ) | b ) == ( net & 0xFFFF ) && net >> 16 == 1; };   // only the session's own virtual subnet
	ev.net = [this] { emit evNet(); };
	ev.watch = [this]( const core::WatchEvent &e ) { emit evWatch( Q( e.room ), Q( e.from ), Q( e.body ) ); }; ev.call = [this]( const core::CallEvent &e ) { emit evCall( e ); };
	ev.cacheChanged = [this]( const std::vector<std::string> &ids ) { for ( auto &i : ids ) emit evTransfer( Q( i ) ); QMetaObject::invokeMethod( this, "cacheChanged", Qt::QueuedConnection ); };   // the cards of evicted files stop claiming they are cached
	ev.message = [this]( const StoredMsg &m ) { emit evMessage( m ); }; ev.delivery = [this]( const std::string &r, const std::string &i, Deliv ) { emit evDelivery( Q( r ), Q( i ) ); }; ev.rooms = [this] { emit evRooms(); };
	ev.transfer = [this]( const std::string &i ) { emit evTransfer( Q( i ) ); }; ev.presence = [this]( const std::string &, bool ) { emit evRooms(); }; ev.profile = [this]( const std::string &k ) { emit evProfile( Q( k ) ); };
	serviceCall_ = o.serviceCall; guiServer_ = o.guiServer; connect( this, &NodeBackend::evOverlay, this, &NodeBackend::onOverlay, Qt::QueuedConnection ); connect( this, &NodeBackend::evOverlayResult, this, [this]( const QString &m ) { joinBusy_ = false; emit notice( m ); emit overlayDataChanged(); }, Qt::QueuedConnection );
	if ( serviceCall_ ) ovPoll_ = std::thread( [this, ms = o.overlayPollMs] {   // asks only while an overlay is enabled or on screen; on a worker thread (the pipe can be slow)
		int waited = ms; while ( !stopPoll_ ) { std::this_thread::sleep_for( std::chrono::milliseconds( 50 ) ); waited += 50; if ( waited < ms || !overlayWanted_ ) continue; waited = 0;
			std::string fr = guiServer_.isEmpty() ? std::string() : serviceCall_( "{\"cmd\":\"friends\",\"server\":\"" + guiServer_.toStdString() + "\"}" ), st = serviceCall_( "{\"cmd\":\"status\"}" ); emit evOverlay( QString::fromStdString( fr ), QString::fromStdString( st ), !st.empty() ); } } );
	set_.bwTotalKBps = qBound( 0, set_.bwTotalKBps, 1000000 ); set_.bwPerFileKBps = qBound( 0, set_.bwPerFileKBps, 1000000 ); set_.maxDownloads = qBound( 1, set_.maxDownloads, 10 );
	set_.cacheLimitMB = qBound( 100, set_.cacheLimitMB, 200000 );   // corrupted or out-of-range values are clamped, never trusted
	node_ = std::make_unique<core::Node>( *id_, c, tr_, ev );
	{ WatchController::Env we; we.bindIp = [this] { return boundIp_; }; we.myName = [this] { return set_.name; }; we.dataDir = [this] { return opt_.dataDir; }; we.nameOf = [this]( const QString &k ) { return nameOf( k ); };
	  we.roomTitle = [this]( const QString &r ) { for ( auto &x : rooms() ) if ( x.id == r ) return x.title; return QString(); }; we.announce = [this]( const QString &room, const QString &body ) { return node_ ? node_->SendWatch( S( room ), S( body ) ) : 0; };
	  watch_ = std::make_unique<WatchController>( we, this ); connect( this, &NodeBackend::evWatch, this, [this]( const QString &room, const QString &from, const QString &body ) { if ( watch_ ) watch_->onAnnouncement( room, from, body ); }, Qt::QueuedConnection ); } node_->SetCacheLimit( quint64( set_.cacheLimitMB ) * 1024ull * 1024ull ); node_->SetBandwidth( int64_t( set_.bwTotalKBps ) * 1000, int64_t( set_.bwPerFileKBps ) * 1000, set_.maxDownloads ); node_->SetCallReconnect( int64_t( set_.callReconnectSec ) * 1000 ); tr_.Start( node_.get() );
	connect( this, &NodeBackend::evNet, this, &ChatBackend::networkChanged, Qt::QueuedConnection );
	connect( this, &NodeBackend::evMessage, this, &NodeBackend::onMessage, Qt::QueuedConnection ); connect( this, &NodeBackend::evDelivery, this, &NodeBackend::onDelivery, Qt::QueuedConnection ); connect( this, &NodeBackend::evTransfer, this, &NodeBackend::onTransfer, Qt::QueuedConnection );
	qRegisterMetaType<QStringList>( "QStringList" ); connect( this, &NodeBackend::evSession, this, &NodeBackend::onSession, Qt::QueuedConnection );
	connect( this, &NodeBackend::evCall, this, &NodeBackend::onCall, Qt::QueuedConnection ); connect( this, &NodeBackend::evShareFormat, this, &NodeBackend::onShareFormat, Qt::QueuedConnection ); connect( this, &NodeBackend::evShareLost, this, &NodeBackend::onShareLost, Qt::QueuedConnection ); connect( this, &NodeBackend::evVideo, this, &NodeBackend::onVideoSignal, Qt::QueuedConnection ); connect( this, &NodeBackend::evPreview, this, &NodeBackend::onPreview, Qt::QueuedConnection ); connect( this, &NodeBackend::evKeyReq, this, &NodeBackend::onKeyReq, Qt::QueuedConnection ); connect( this, &NodeBackend::evSpeaking, this, &NodeBackend::onSpeaking, Qt::QueuedConnection );
	qRegisterMetaType<CacheResult>( "gl::social::CacheResult" );
	worker_ = new AudioWorker; worker_->moveToThread( &audioThread_ ); audioThread_.start(); applyAudioEnhancement();
	connect( worker_, &AudioWorker::level, this, [this]( float db ) { level_ = db; emit inputLevel( db ); }, Qt::QueuedConnection ); connect( worker_, &AudioWorker::micStatus, this, &NodeBackend::onMicStatus, Qt::QueuedConnection ); connect( worker_, &AudioWorker::speakerStatus, this, &NodeBackend::onSpeakerStatus, Qt::QueuedConnection ); connect( worker_, &AudioWorker::devicesChanged, this, &ChatBackend::audioDevicesChanged, Qt::QueuedConnection );
	connect( this, &NodeBackend::evRooms, this, &NodeBackend::onRooms, Qt::QueuedConnection ); connect( this, &NodeBackend::evProfile, this, &NodeBackend::onProfile, Qt::QueuedConnection );
	connect( &tick_, &QTimer::timeout, this, [this] { node_->Tick(); syncListener(); } ); tick_.start( 200 ); connect( &flush_, &QTimer::timeout, this, &NodeBackend::flushTransfers ); flush_.start( 200 );
	if ( !set_.pfpPath.isEmpty() ) { std::string e2; node_->SetPicture( S( set_.pfpPath ), e2 ); }
	if ( o.statusCall ) {   // who is in my GameLink session? asked on a worker thread: the service pipe can be slow and must never freeze the window
		poll_ = std::thread( [this, call = o.statusCall, ms = o.pollMs] {
			while ( !stopPoll_ ) { core::SessionInfo si; if ( core::ParseStatus( call(), si ) ) { QStringList ps; for ( auto &p : si.peers ) ps << Q( p ); emit evSession( Q( si.state ), Q( si.vip ), ps, Q( si.adapter ), Q( si.adapterError ) ); } for ( int t = 0; t < ms && !stopPoll_; t += 50 ) std::this_thread::sleep_for( std::chrono::milliseconds( 50 ) ); }
		} );
	}
	ok_ = true;
}
NodeBackend::~NodeBackend() { if ( !voiceRoom_.isEmpty() ) endVoice( QString() ); if ( worker_ ) { QMetaObject::invokeMethod( worker_, "shutdown", Qt::BlockingQueuedConnection ); audioThread_.quit(); audioThread_.wait(); delete worker_; worker_ = nullptr; } stopPoll_ = true; if ( ovPoll_.joinable() ) ovPoll_.join(); if ( poll_.joinable() ) poll_.join(); tick_.stop(); flush_.stop(); watch_.reset(); tr_.Stop(); node_.reset(); }
void NodeBackend::onSession( const QString &state, const QString &vip, const QStringList &peers, const QString &adapter, const QString &adapterError ) {
	session_ = state; if ( !voiceRoom_.isEmpty() && opt_.listenIp.isEmpty() && ( vip.isEmpty() || vip != callIp_ ) ) endVoice( vip.isEmpty() ? "The call ended because the GameLink session ended." : "The call ended because your virtual-LAN address changed." );
	if ( opt_.listenIp.isEmpty() ) {   // the chat listens only on the virtual-LAN address, only while a session exists, and only once the adapter really has that address
		setSubnet( vip );
		core::ListenTarget t; t.ip = S( vip ); t.port = opt_.chatPort; t.wanted = !vip.isEmpty(); t.adapterUp = adapter.isEmpty() || adapter == "up" || state == "lan";   // "" = an older service that does not report it
		t.adapterError = S( adapterError ); listener_->SetTarget( t ); syncListener();
	}
	if ( vip.isEmpty() ) return; for ( auto &p : peers ) node_->ConnectAddress( S( p + ":" + QString::number( opt_.chatPort ) ) );
}
void NodeBackend::syncListener() {   // main thread only. Binds/retries/moves the chat listener; tells the user once per change, never once per poll
	if ( !listener_ || !opt_.listenIp.isEmpty() ) return;
	bool changed = listener_->Tick(); QString now = Q( listener_->BoundIp() ); const core::ListenerStatus &st = listener_->Status();
	if ( changed && st.state != core::ListenState::Idle ) {
		if ( st.state == core::ListenState::Listening ) { if ( listenNoticeShown_ ) emit notice( Q( core::ListenerSupervisor::Describe( st ) ) ); listenNoticeShown_ = false; }
		else if ( st.state != core::ListenState::WaitingForAdapter || !st.detail.empty() ) { listenNoticeShown_ = true; emit notice( Q( core::ListenerSupervisor::Describe( st ) ) ); }
	}
	if ( now != boundIp_ ) { boundIp_ = now; emit roomsChanged(); if ( watch_ ) watch_->onAddressChanged( now ); }
}
// A network room is text in the replicated log; voice, screen sharing and file transfer live in chat groups. The bridge: one chat group per network room, made once with the network's other members, remembered in <data>/net-chats.json.
QString NodeBackend::networkOpenChat( const QString &netRoom, QString &err ) {
	if ( !node_ ) { err = "The chat is not running."; return {}; } NetworkInfo n = networkInfo(); if ( !n.active ) { err = "You are not in a network."; return {}; }
	QString title; for ( auto &r : n.rooms ) if ( r.id == netRoom ) title = r.name; if ( title.isEmpty() ) { err = "That room does not exist."; return {}; }
	QString path = opt_.dataDir + "/net-chats.json"; QJsonObject map; { QFile f( path ); if ( f.open( QIODevice::ReadOnly ) ) map = QJsonDocument::fromJson( f.readAll() ).object(); } QString key = n.netId + "/" + netRoom;
	QString have = map.value( key ).toString(); if ( !have.isEmpty() ) for ( auto &r : rooms() ) if ( r.id == have ) return have;
	QStringList others; for ( auto &m : n.members ) if ( !m.me ) others << m.key; if ( others.size() < 2 ) { err = others.isEmpty() ? "Nobody else is in this network yet." : "Calls, screen sharing and files need at least two other people in the network; use the direct chat with them."; return {}; }
	QString id = createGroup( title + " (" + n.name + ")", others ); if ( id.isEmpty() ) { err = "The chat could not be created."; return {}; }
	map[key] = id; QFile f( path ); if ( f.open( QIODevice::WriteOnly | QIODevice::Truncate ) ) f.write( QJsonDocument( map ).toJson( QJsonDocument::Compact ) ); return id;
}
// ---- join a server by address: the service asks the server, pins its key after the user confirmed the fingerprint
static QJsonObject ServiceJson( const core::ServiceCall &call, const QJsonObject &req ) { std::string r = call ? call( QJsonDocument( req ).toJson( QJsonDocument::Compact ).toStdString() ) : std::string(); QJsonObject o = QJsonDocument::fromJson( QByteArray::fromStdString( r ) ).object(); if ( o.isEmpty() ) o["error"] = "GameLink's background service did not answer. Is it running?"; return o; }
ServerProbe NodeBackend::serverProbe( const QString &address ) {
	ServerProbe p; QJsonObject o = ServiceJson( serviceCall_, { { "cmd", "vlan_server_probe" }, { "text", address } } ); if ( !o["ok"].toBool() ) { p.error = o["error"].toString(); if ( p.error.isEmpty() ) p.error = "The server could not be checked."; return p; }
	p.ok = true; p.endpoint = o["endpoint"].toString(); p.caPub = o["caPub"].toString(); p.fingerprint = o["fingerprint"].toString(); p.state = o["state"].toString(); p.note = o["note"].toString(); p.region = o["region"].toString(); p.pinnedFingerprint = o["pinnedFingerprint"].toString(); p.rttMs = o["rttMs"].toInt( -1 ); return p;
}
bool NodeBackend::serverTrust( const QString &address, const ServerProbe &p, bool oob, bool replace, QString &err ) {
	QJsonObject o = ServiceJson( serviceCall_, { { "cmd", replace ? "vlan_server_replace" : "vlan_server_trust" }, { "text", address }, { "caPub", p.caPub }, { "confirm", p.fingerprint }, { "verified", oob } } ); if ( o["ok"].toBool() ) return true; err = o["error"].toString(); return false;
}
// ---- the shared network (core/netsync.h)
static QString RoleText( core::Role r ) { return Q( core::RoleName( r ) ); }
NetworkInfo NodeBackend::networkInfo() const {
	NetworkInfo n; if ( !node_ ) return n; core::NetView v = node_->NetInfo(); n.active = v.active; n.waiting = v.waitingForGenesis; n.netId = Q( v.netId ); n.name = Q( v.name ); n.myKey = Q( v.myKey ); n.myRole = RoleText( v.myRole ); n.coordinator = Q( v.coordinator );
	n.lastSyncMs = v.lastSyncMs; n.events = (int)v.events; n.pending = (int)v.pending;
	for ( auto &m : v.members ) { NetMember x; x.key = Q( m.key ); x.name = Q( m.name ); x.role = RoleText( m.role ); x.addr = Q( m.addr ); x.online = m.online; x.me = m.me; x.coordinator = m.coordinator; n.members.push_back( x ); if ( m.coordinator ) n.coordinatorName = x.name; }
	for ( auto &r : v.rooms ) { NetRoom x; x.id = Q( r.id ); x.name = Q( r.name ); x.desc = Q( r.desc ); x.creator = Q( r.creator ); if ( !r.pictureData.empty() ) { x.pictureMime = Q( r.pictureMime ); x.picture = QByteArray::fromBase64( QByteArray::fromStdString( r.pictureData ) ); } auto u = v.unread.find( r.id ); x.unread = u == v.unread.end() ? 0 : u->second; n.rooms.push_back( x ); }
	for ( auto &r : v.joinRequests ) { NetJoinReq x; x.key = Q( r.key ); x.name = Q( r.name ); x.addr = Q( r.addr ); n.requests.push_back( x ); }
	for ( auto &e : v.endpoints ) n.endpoints << Q( e ); for ( auto &e : v.equivocators ) n.equivocators << Q( e ); return n;
}
QList<NetMsg> NodeBackend::networkMessages( const QString &roomId ) const {
	QList<NetMsg> out; if ( !node_ ) return out; core::NetView v = node_->NetInfo(); std::map<std::string, std::string> names; for ( auto &m : v.members ) names[m.key] = m.name;
	for ( auto &m : node_->NetMessages( S( roomId ) ) ) { NetMsg x; x.id = Q( m.id ); x.authorKey = Q( m.author ); auto it = names.find( m.author ); x.authorName = it != names.end() ? Q( it->second ) : x.authorKey.left( 8 ); x.text = Q( m.text ); x.time = QDateTime::fromMSecsSinceEpoch( m.ts ); out.push_back( x ); }
	return out;
}
static bool RoleFrom( const QString &s, core::Role &r ) { return core::ParseRole( S( s ), r ); }
bool NodeBackend::networkCreate( const QString &name, QString &err ) { std::string e; bool ok = node_ && node_->NetCreate( S( name ), e ); if ( !ok ) err = Q( e ); return ok; }
bool NodeBackend::networkJoin( const QString &id, QString &err ) { std::string e; bool ok = node_ && node_->NetJoin( S( id.trimmed() ), e ); if ( !ok ) err = Q( e ); return ok; }
void NodeBackend::networkLeave() { if ( node_ ) node_->NetLeave(); }
bool NodeBackend::networkApprove( const QString &key, const QString &role, QString &err ) { core::Role r; std::string e; if ( !RoleFrom( role, r ) ) { err = "Unknown role."; return false; } bool ok = node_ && node_->NetApprove( S( key ), r, e ); if ( !ok ) err = Q( e ); return ok; }
bool NodeBackend::networkReject( const QString &key ) { return node_ && node_->NetReject( S( key ) ); }
bool NodeBackend::networkRemove( const QString &key, QString &err ) { std::string e; bool ok = node_ && node_->NetRemove( S( key ), e ); if ( !ok ) err = Q( e ); return ok; }
bool NodeBackend::networkSetRole( const QString &key, const QString &role, QString &err ) { core::Role r; std::string e; if ( !RoleFrom( role, r ) ) { err = "Unknown role."; return false; } bool ok = node_ && node_->NetSetRole( S( key ), r, e ); if ( !ok ) err = Q( e ); return ok; }
bool NodeBackend::networkCreateRoom( const QString &name, const QString &desc, QString &roomId, QString &err ) { std::string e, id; bool ok = node_ && node_->NetCreateRoom( S( name ), S( desc ), false, id, e ); if ( ok ) roomId = Q( id ); else err = Q( e ); return ok; }
bool NodeBackend::networkSetRoomPicture( const QString &roomId, const QByteArray &image, QString &err ) { std::string e; bool ok = node_ && node_->NetSetRoomPicture( S( roomId ), std::string( image.constData(), (size_t)image.size() ), e ); if ( !ok ) err = Q( e ); return ok; }
void NodeBackend::networkMarkRead( const QString &roomId ) { std::string e; if ( node_ ) node_->NetMarkRead( S( roomId ), e ); }
bool NodeBackend::networkSend( const QString &roomId, const QString &text, QString &err ) { std::string e, id; bool ok = node_ && node_->NetSend( S( roomId ), S( text ), id, e ); if ( !ok ) err = Q( e ); return ok; }
QString NodeBackend::myKey() const { return id_ ? Q( id_->PublicHex() ) : QString(); }
// 0 = never retry; 1..4 s would drop a person on every short network hiccup, so they are raised to the 5 s minimum; the top is 5 minutes (a call never retries forever)
static int normalizeReconnect( int s ) { return s <= 0 ? 0 : qBound( 5, s, 300 ); }
void NodeBackend::applyAudioEnhancement() {
	if ( !worker_ ) return; media::EnhanceConfig c; c.noiseSuppression = set_.audioNoiseSuppression; c.echoCancel = set_.audioEchoCancel; c.agc = set_.audioAgc; c.lowCpu = set_.audioLowCpu; worker_->setEnhancement( c );   // thread-safe; also lowers the Opus effort on a running engine
}
void NodeBackend::loadSettings() {
	set_ = Settings(); saved_.clear(); peerVol_.clear(); settingsReadOnly_ = false;   // defaults first: a key that is missing (or was reset) simply keeps its default
	Json root; core::SettingsReport rep; const std::string path = S( opt_.dataDir + "/settings.json" );
	if ( !core::LoadSettingsFile( path, root, rep ) ) return;   // main file and .bak both unreadable: start from the defaults
	if ( !core::MigrateSettings( root, rep ) ) { settingsReadOnly_ = true; return; }   // written by a NEWER GameLink: use the defaults and never overwrite that file
	core::NormalizeSettings( root, rep );   // wrong type / out of range values fall back to the default instead of crashing or leaking through
	QJsonObject j = QJsonDocument::fromJson( QByteArray::fromStdString( core::SerializeSettings( root ) ) ).object();
	set_.name = j["name"].toString( set_.name ); set_.pfpPath = j["pfp"].toString(); set_.downloadDir = j["downloadDir"].toString(); set_.cacheLimitMB = j["cacheLimitMB"].toInt( 2048 ); set_.bwTotalKBps = j["bwTotalKBps"].toInt( 0 ); set_.bwPerFileKBps = j["bwPerFileKBps"].toInt( 0 ); set_.maxDownloads = j["maxDownloads"].toInt( 3 ); set_.shareRes = ShareRes( qBound( 0, j["shareRes"].toInt( 1 ), 4 ) ); set_.shareFps = qBound( 5, j["shareFps"].toInt( 30 ), 60 ); set_.shareMaxRes = j.contains( "shareMaxRes" ) ? ShareRes( qBound( 0, j["shareMaxRes"].toInt( 2 ), 4 ) ) : set_.shareRes; set_.shareCursor = j["shareCursor"].toBool( true ); set_.shareHideNotifications = j["shareHideNotifs"].toBool( false ); set_.shareSource = j["shareSource"].toString();
	{ auto ov = j["overlay"].toObject(); auto rd = [&]( const QString &k, OverlayWin d ) { auto o = ov[k].toObject(); if ( o.isEmpty() ) return d; d.enabled = o["enabled"].toBool( false ); d.hotkey = Shortcut::fromJson( o["hotkey"], d.hotkey ); if ( k == "gaming" && d.hotkey == OldDefaultGaming() ) d.hotkey = DefaultGaming()   /* the previous default (never chosen by hand) moves to the new one */; d.opacity = qBound( 0.3, o["opacity"].toDouble( d.opacity ), 1.0 ); d.scale = qBound( 0.7, o["scale"].toDouble( d.scale ), 2.0 ); d.compact = o["compact"].toBool( d.compact ); d.screen = o["screen"].toString(); d.hasPos = o.contains( "x" ) && o.contains( "y" ); if ( d.hasPos ) d.pos = QPoint( qBound( -32000, o["x"].toInt(), 32000 ), qBound( -32000, o["y"].toInt(), 32000 ) ); return d; };   /* a corrupt value falls back to that overlay's own default; nothing leaks between the two */
	  set_.gaming = rd( "gaming", OverlayWin::Gaming() ); set_.voiceOverlay = rd( "voice", OverlayWin::Voice() ); }
	set_.autoDownloadImages = j["autoImages"].toBool( true ); set_.desktopNotifications = j["notifications"].toBool( false ); set_.notifyRespectDnd = j["notificationsDnd"].toBool( true ); set_.micDevice = j["mic"].toString(); set_.speakerDevice = j["spk"].toString(); set_.audioNoiseSuppression = j["audioNs"].toBool( false ); set_.audioEchoCancel = j["audioAec"].toBool( false ); set_.audioAgc = j["audioAgc"].toBool( false ); set_.audioLowCpu = j["audioLowCpu"].toBool( false ); set_.callReconnectSec = normalizeReconnect( j["callReconnectSec"].toInt( 30 ) ); for ( auto v : j["saved"].toArray() ) saved_.insert( v.toString() );
	QJsonObject pv = j["peerVolume"].toObject(); for ( auto it = pv.begin(); it != pv.end(); ++it ) if ( Hex64( it.key() ) ) peerVol_.insert( it.key(), qBound( 0, it.value().toInt( 100 ), 200 ) );
}
QJsonObject NodeBackend::settingsObject() const {
	QJsonObject j; j["version"] = core::kSettingsVersion; j["name"] = set_.name; j["pfp"] = set_.pfpPath; j["downloadDir"] = set_.downloadDir; j["cacheLimitMB"] = set_.cacheLimitMB; j["bwTotalKBps"] = set_.bwTotalKBps; j["bwPerFileKBps"] = set_.bwPerFileKBps; j["maxDownloads"] = set_.maxDownloads; j["shareRes"] = int( set_.shareRes ); j["shareFps"] = set_.shareFps; j["shareMaxRes"] = int( set_.shareMaxRes ); j["shareCursor"] = set_.shareCursor; j["shareHideNotifs"] = set_.shareHideNotifications; j["shareSource"] = set_.shareSource; { auto wr = []( const OverlayWin &w ) { QJsonObject o; o["enabled"] = w.enabled; o["hotkey"] = w.hotkey.toJson(); o["opacity"] = w.opacity; o["scale"] = w.scale; o["compact"] = w.compact; o["screen"] = w.screen; if ( w.hasPos ) { o["x"] = w.pos.x(); o["y"] = w.pos.y(); } return o; }; QJsonObject ov; ov["gaming"] = wr( set_.gaming ); ov["voice"] = wr( set_.voiceOverlay ); j["overlay"] = ov; } j["autoImages"] = set_.autoDownloadImages; j["notifications"] = set_.desktopNotifications; j["notificationsDnd"] = set_.notifyRespectDnd; j["mic"] = set_.micDevice; j["spk"] = set_.speakerDevice; j["audioNs"] = set_.audioNoiseSuppression; j["audioAec"] = set_.audioEchoCancel; j["audioAgc"] = set_.audioAgc; j["audioLowCpu"] = set_.audioLowCpu; j["callReconnectSec"] = set_.callReconnectSec;
	QJsonObject pvo; for ( auto it = peerVol_.begin(); it != peerVol_.end(); ++it ) if ( it.value() != 100 ) pvo[it.key()] = it.value(); j["peerVolume"] = pvo;
	QJsonArray sv; for ( auto &s : saved_ ) sv.append( s ); j["saved"] = sv; return j;
}
static bool ToCoreJson( const QJsonObject &o, Json &out ) { return ParseJson( QJsonDocument( o ).toJson( QJsonDocument::Compact ).toStdString(), out ); }
void NodeBackend::saveSettings() const {
	if ( settingsReadOnly_ ) return;   // the file belongs to a newer GameLink: never rewrite it
	Json root; if ( !ToCoreJson( settingsObject(), root ) ) return;
	std::string err; core::SaveSettingsFile( S( opt_.dataDir + "/settings.json" ), root, err );   // temp file + replace, previous file kept as .bak
}
// Re-read settings.json and apply the difference through setSettings, so the live pieces (name, cache limit, devices) follow.
void NodeBackend::reloadSettingsApplying() {
	Settings old = set_; loadSettings(); Settings fresh = set_; set_ = old;
	bool ro = settingsReadOnly_; settingsReadOnly_ = true; setSettings( fresh ); settingsReadOnly_ = ro;   // apply the live effects but do NOT re-save: the file keeps the keys the reset removed, so a future default still applies
}
bool NodeBackend::resetSettings( const QString &section, QString &err ) {
	if ( settingsReadOnly_ ) { err = "These settings were written by a newer GameLink and are read-only here."; return false; }
	Json root; if ( !ToCoreJson( settingsObject(), root ) ) { err = "Could not read the current settings."; return false; }
	if ( section.isEmpty() ) core::ResetAllSettings( root ); else if ( !core::ResetSection( root, S( section ) ) ) { err = "Unknown settings section."; return false; }
	std::string e; if ( !core::SaveSettingsFile( S( opt_.dataDir + "/settings.json" ), root, e ) ) { err = "Could not save: " + Q( e ); return false; }
	reloadSettingsApplying(); return true;
}
QString NodeBackend::exportPreferences() const { Json root; if ( !ToCoreJson( settingsObject(), root ) ) return {}; return Q( core::ExportPreferences( root ) ); }
bool NodeBackend::importPreferences( const QString &text, QString &report ) {
	if ( settingsReadOnly_ ) { report = "These settings were written by a newer GameLink and are read-only here."; return false; }
	Json root; if ( !ToCoreJson( settingsObject(), root ) ) { report = "Could not read the current settings."; return false; }
	core::SettingsReport rep; if ( !core::ImportPreferences( root, S( text ), rep ) ) {
		report = rep.error.empty() ? QString( "The file is not a valid GameLink preferences file." ) : Q( rep.error ); for ( auto &r : rep.rejected ) report += "\n- " + Q( r ); return false; }
	std::string e; if ( !core::SaveSettingsFile( S( opt_.dataDir + "/settings.json" ), root, e ) ) { report = "Could not save: " + Q( e ); return false; }
	reloadSettingsApplying(); report.clear(); for ( auto &r : rep.ignored ) report += ( report.isEmpty() ? "" : "\n" ) + QString( "Ignored: " ) + Q( r ); return true;
}
void NodeBackend::setSettings( const Settings &s ) {
	Settings old = set_; set_ = s; set_.cacheLimitMB = qBound( 100, set_.cacheLimitMB, 200000 ); set_.bwTotalKBps = qBound( 0, set_.bwTotalKBps, 1000000 ); set_.bwPerFileKBps = qBound( 0, set_.bwPerFileKBps, 1000000 ); set_.maxDownloads = qBound( 1, set_.maxDownloads, 10 ); set_.callReconnectSec = normalizeReconnect( set_.callReconnectSec ); saveSettings();
	if ( set_.audioNoiseSuppression != old.audioNoiseSuppression || set_.audioEchoCancel != old.audioEchoCancel || set_.audioAgc != old.audioAgc || set_.audioLowCpu != old.audioLowCpu ) applyAudioEnhancement();
	if ( node_ && set_.callReconnectSec != old.callReconnectSec ) node_->SetCallReconnect( int64_t( set_.callReconnectSec ) * 1000 );
	if ( node_ && ( set_.bwTotalKBps != old.bwTotalKBps || set_.bwPerFileKBps != old.bwPerFileKBps || set_.maxDownloads != old.maxDownloads ) ) node_->SetBandwidth( int64_t( set_.bwTotalKBps ) * 1000, int64_t( set_.bwPerFileKBps ) * 1000, set_.maxDownloads );
	if ( set_.cacheLimitMB != old.cacheLimitMB && node_ ) { quint64 lim = quint64( set_.cacheLimitMB ) * 1024ull * 1024ull; std::thread( [this, lim] { node_->SetCacheLimit( lim ); } ).detach(); } /* lowering the limit evicts right away, off the GUI thread */ if ( s.micDevice != old.micDevice && worker_ && ( !voiceRoom_.isEmpty() || micTest_ ) ) QMetaObject::invokeMethod( worker_, "startCapture", Qt::QueuedConnection, Q_ARG( QString, s.micDevice ) ); if ( s.speakerDevice != old.speakerDevice && worker_ && !voiceRoom_.isEmpty() ) QMetaObject::invokeMethod( worker_, "startPlayback", Qt::QueuedConnection, Q_ARG( QString, s.speakerDevice ) ); if ( s.name != old.name && node_ ) node_->SetName( S( s.name ) );
	if ( s.pfpPath != old.pfpPath && !s.pfpPath.isEmpty() && node_ ) { std::string e; if ( !node_->SetPicture( S( s.pfpPath ), e ) ) emit notice( "Picture not changed: " + Q( e ) ); pfps_.remove( myKey() ); }
	if ( sender_ && set_.shareMaxRes != old.shareMaxRes ) { sender_->SetConfig( shareConfig() ); emit shareChanged(); }   // the ceiling also applies to a share that is running now
	if ( capturer_ && set_.shareCursor != old.shareCursor ) { capturer_->SetCursor( set_.shareCursor ); emit shareChanged(); }
	emit roomsChanged();
}
QString NodeBackend::addContact( const QString &key, const QString &addr ) {
	QString k = key.trimmed().toLower(), a = addr.trimmed(); static const QRegularExpression ar( "^(\\d{1,3}\\.){3}\\d{1,3}:\\d{1,5}$" ); if ( !Hex64( k ) || !ar.match( a ).hasMatch() || k == myKey() || !node_ ) return {};
	node_->SetPeerAddress( S( k ), S( a ) ); QString room = Q( node_->OpenDm( S( k ) ) ); emit roomsChanged(); return room;
}
void NodeBackend::setPeerAddress( const QString &k, const QString &a ) { if ( node_ ) node_->SetPeerAddress( S( k ), S( a ) ); }
QString NodeBackend::nameOf( const QString &key ) const { if ( key == myKey() ) return set_.name; auto c = node_->GetContact( S( key ) ); return c.name.empty() ? key.left( 8 ) : Q( c.name ); }
QPixmap NodeBackend::pfp( const QString &key ) const {
	auto it = pfps_.find( key ); if ( it != pfps_.end() ) return it.value(); QPixmap pm; QString path = key == myKey() ? set_.pfpPath : Q( node_->PictureFile( S( key ) ) ); if ( !path.isEmpty() ) pm.load( path ); if ( !pm.isNull() && pm.width() > 256 ) pm = pm.scaledToWidth( 256, Qt::SmoothTransformation );
	if ( !pm.isNull() || key == myKey() ) pfps_.insert( key, pm ); return pm;
}
bool NodeBackend::isImage( const QString &n ) const { QString e = QFileInfo( n ).suffix().toLower(); return e == "png" || e == "jpg" || e == "jpeg" || e == "gif" || e == "webp" || e == "bmp"; }
Attachment NodeBackend::attachmentFor( const StoredMsg &m ) const {
	Attachment a; QJsonObject j = QJsonDocument::fromJson( QByteArray::fromStdString( m.manifestJson ) ).object(); a.id = j["id"].toString(); a.name = j["name"].toString(); a.size = qint64( j["size"].toDouble() ); a.image = isImage( a.name );
	auto info = node_->Info( S( a.id ) ); a.incoming = !m.outgoing; a.sources = info.sources; a.speedKBps = int( info.speedBps / 1024 ); a.saved = saved_.contains( a.id );
	if ( !info.incoming ) { a.state = info.uploadPaused ? XferState::Paused : XferState::Done; a.done = a.size; a.incoming = false; }
	else { a.done = qint64( info.done ); switch ( info.state ) { case TState::Idle: a.state = XferState::Idle; break; case TState::Active: a.state = XferState::Active; break; case TState::Paused: a.state = XferState::Paused; break; case TState::PeerPaused: a.state = XferState::PeerPaused; break; case TState::Waiting: a.state = XferState::WaitingForPeer; break; case TState::Done: a.state = XferState::Done; break; } a.queued = info.queued; }
	if ( a.image && a.state == XferState::Done ) { auto t = thumbs_.find( a.id ); if ( t == thumbs_.end() ) { QPixmap pm; std::string p; if ( node_->FilePath( S( a.id ), p ) && QFileInfo( Q( p ) ).size() < 20 * 1024 * 1024 ) { pm.load( Q( p ) ); if ( !pm.isNull() && pm.width() > 480 ) pm = pm.scaledToWidth( 480, Qt::SmoothTransformation ); } t = thumbs_.insert( a.id, pm ); } a.thumb = t.value(); }
	return a;
}
Message NodeBackend::convert( const StoredMsg &m, const QHash<QString, QString> *previews ) const {
	Message o; o.id = Q( m.id ); o.roomId = Q( m.room ); o.senderId = Q( m.from ); o.outgoing = m.outgoing; o.senderName = m.outgoing ? set_.name : Q( m.fromName ); o.text = Q( m.text ); o.time = QDateTime::fromMSecsSinceEpoch( m.ts );
	o.delivery = m.deliv == Deliv::Read ? Delivery::Read : m.deliv == Deliv::Sending ? Delivery::Sending : Delivery::Sent;
	if ( !m.replyTo.empty() ) { QString rid = Q( m.replyTo ); if ( previews ) o.replyToText = previews->value( rid ); else for ( auto &x : node_->Messages( m.room ) ) if ( x.id == m.replyTo ) { o.replyToText = ( x.outgoing ? set_.name : Q( x.fromName ) ) + ": " + ( x.text.empty() ? attachmentFor( x ).name : Q( x.text ) ); break; } }
	if ( !m.manifestJson.empty() ) { o.att = attachmentFor( m ); auto &lst = attMsgs_[o.att->id]; QPair<QString, QString> ref( o.roomId, o.id ); if ( !lst.contains( ref ) ) lst.append( ref ); }
	return o;
}
QList<Message> NodeBackend::messages( const QString &room ) const {
	auto list = node_->Messages( S( room ) ); QHash<QString, QString> pv; for ( auto &x : list ) pv.insert( Q( x.id ), ( x.outgoing ? set_.name : Q( x.fromName ) ) + ": " + ( x.text.empty() && !x.manifestJson.empty() ? QJsonDocument::fromJson( QByteArray::fromStdString( x.manifestJson ) ).object()["name"].toString() : Q( x.text ) ) );
	QList<Message> out; for ( auto &x : list ) out.append( convert( x, &pv ) ); return out;
}
QString NodeBackend::createGroup( const QString &title, const QStringList &keys ) {
	if ( !node_ ) return QString(); std::vector<std::string> v; for ( auto &k : keys ) v.push_back( S( k ) ); QString t = title.simplified(); if ( t.isEmpty() ) t = "Group"; std::string id = node_->CreateGroup( S( t ), v ); if ( id.empty() ) { emit notice( "A group needs at least one other person." ); return QString(); } emit roomsChanged(); return Q( id );
}
bool NodeBackend::setRoomPicture( const QString &room, const QString &path ) {
	if ( !node_ ) return false; QPixmap probe; if ( !probe.load( path ) || probe.isNull() ) { emit notice( "That file is not a picture Chat can show." ); return false; }
	std::string err; if ( !node_->SetRoomPicture( S( room ), S( path ), err ) ) { emit notice( "Group picture not changed: " + Q( err ) ); return false; } roomPix_.remove( room ); emit roomsChanged(); return true;
}
// the group's picture: ONE value read by the chat list, the chat header and the call header
static QPixmap LoadRoomPic( const QString &path ) { QPixmap pm; if ( !path.isEmpty() ) pm.load( path ); if ( !pm.isNull() && pm.width() > 256 ) pm = pm.scaledToWidth( 256, Qt::SmoothTransformation ); return pm; }
QList<Room> NodeBackend::rooms() const {
	QList<Room> out; if ( !node_ ) return out;
	for ( auto &sr : node_->Rooms() ) {
		Room r; r.id = Q( sr.id ); r.group = sr.group; r.title = Q( node_->RoomTitle( sr.id ) ); QString other;
		for ( auto &k : sr.members ) { Member m; m.id = Q( k ); m.name = nameOf( m.id ); m.pfp = pfp( m.id ); m.online = k == id_->PublicHex() || node_->IsOnline( k ); r.members.append( m ); if ( !sr.group && m.id != myKey() ) { other = m.id; r.pfp = m.pfp; r.online = m.online; } }
		if ( sr.group ) { QString pid = Q( node_->RoomPictureId( sr.id ) ); if ( !pid.isEmpty() ) { roomPicIds_[pid] = r.id; auto c = roomPix_.find( r.id ); if ( c == roomPix_.end() || c.value().first != pid || c.value().second.isNull() ) { QPixmap pm = LoadRoomPic( Q( node_->RoomPictureFile( sr.id ) ) ); if ( !pm.isNull() ) roomPix_[r.id] = qMakePair( pid, pm ); else roomPix_.remove( r.id ); } auto d = roomPix_.find( r.id ); if ( d != roomPix_.end() ) r.pfp = d.value().second; } else roomPix_.remove( r.id ); }
		auto l = last_.find( r.id ); if ( l == last_.end() ) { auto ms = node_->Messages( sr.id ); QPair<QString, QDateTime> v; if ( !ms.empty() ) { auto &x = ms.back(); v.first = x.text.empty() ? QString( "📎 " ) + QJsonDocument::fromJson( QByteArray::fromStdString( x.manifestJson ) ).object()["name"].toString() : Q( x.text ); v.second = QDateTime::fromMSecsSinceEpoch( x.ts ); } l = last_.insert( r.id, v ); }
		{ auto ci = node_->Call( sr.id ); r.voiceActive = ci.known; r.voiceJoined = ci.joined; r.voiceCount = int( ci.participants.size() ); for ( auto &p : ci.participants ) r.voiceIds << ( p.me ? myKey() : Q( p.key ) ); }
		r.lastText = l.value().first; r.lastTime = l.value().second; auto u = unread_.find( r.id ); if ( u == unread_.end() ) u = unread_.insert( r.id, node_->Unread( sr.id ) ); r.unread = u.value(); out.append( r );
	}
	return out;
}
void NodeBackend::sendText( const QString &room, const QString &text, const QString &reply ) { if ( node_ && node_->SendText( S( room ), S( text ), S( reply ) ).empty() ) emit notice( "The message could not be sent." ); }
void NodeBackend::sendFile( const QString &room, const QString &path ) { if ( !node_ ) return; std::string err; if ( node_->SendFile( S( room ), S( path ), "", err ).empty() ) emit notice( "Could not send " + QFileInfo( path ).fileName() + ": " + Q( err ) ); }
void NodeBackend::download( const QString &id ) { std::string err; if ( node_ && !node_->Download( S( id ), err ) ) emit notice( "Download not started: " + Q( err ) ); }
void NodeBackend::saveToDownloads( const QString &id ) {
	std::string out, err; if ( !node_->SaveToDownloads( S( id ), S( set_.downloadDir ), out, err ) ) { emit notice( "Could not save: " + Q( err ) ); return; } saved_.insert( id ); saveSettings(); dirty_.insert( id ); emit notice( "Saved to " + Q( out ) );
}
void NodeBackend::togglePause( const QString &id ) {
	auto info = node_->Info( S( id ) ); if ( !info.known ) return;
	if ( !info.incoming ) { if ( info.uploadPaused ) node_->ResumeUpload( S( id ) ); else node_->PauseUpload( S( id ) ); }
	else if ( info.queued ) node_->PauseDownload( S( id ) );   // tapping a card that waits in line takes it out of the line; tapping again puts it back
	else if ( info.state == TState::Paused ) node_->ResumeDownload( S( id ) ); else if ( info.state == TState::Active || info.state == TState::Waiting ) node_->PauseDownload( S( id ) );
	dirty_.insert( id );
}
void NodeBackend::markRead( const QString &room ) { if ( !node_ ) return; node_->MarkRead( S( room ) ); unread_[room] = 0; emit roomsChanged(); }
// ---- events from the network thread, now on the GUI thread
void NodeBackend::onMessage( const StoredMsg &m ) {
	QString room = Q( m.room ); QString att = m.manifestJson.empty() ? QString() : QJsonDocument::fromJson( QByteArray::fromStdString( m.manifestJson ) ).object()["name"].toString();
	last_.insert( room, { m.text.empty() ? QString( "📎 " ) + att : Q( m.text ), QDateTime::fromMSecsSinceEpoch( m.ts ) } ); if ( !m.outgoing && unread_.contains( room ) ) unread_[room]++;
	if ( !m.outgoing && !m.manifestJson.empty() && set_.autoDownloadImages ) { QJsonObject j = QJsonDocument::fromJson( QByteArray::fromStdString( m.manifestJson ) ).object(); if ( isImage( att ) && j["size"].toDouble() <= 8 * 1024 * 1024 ) { std::string e; node_->Download( S( j["id"].toString() ), e ); } }   // small photos only; everything else waits for a click
	emit messageAdded( convert( m ) ); emit roomsChanged();
}
void NodeBackend::onDelivery( const QString &room, const QString &id ) { for ( auto &x : node_->Messages( S( room ) ) ) if ( Q( x.id ) == id ) { emit messageChanged( convert( x ) ); break; } }
void NodeBackend::onTransfer( const QString &id ) { dirty_.insert( id ); if ( roomPicIds_.contains( id ) ) { roomPix_.remove( roomPicIds_.value( id ) ); emit roomsChanged(); } }   // a group picture finished arriving
void NodeBackend::flushTransfers() {
	if ( dirty_.isEmpty() ) return; auto ids = dirty_; dirty_.clear();
	for ( auto &id : ids ) { auto refs = attMsgs_.value( id ); for ( auto &ref : refs ) for ( auto &x : node_->Messages( S( ref.first ) ) ) if ( Q( x.id ) == ref.second ) { emit messageChanged( convert( x ) ); break; } }
}
void NodeBackend::onRooms() { emit roomsChanged(); }
void NodeBackend::onProfile( const QString &key ) { pfps_.remove( key ); emit roomsChanged(); }
// ---- overlay data
void NodeBackend::onOverlay( const QString &fr, const QString &st, bool reachable ) {
	serviceReachable_ = reachable; core::SessionDetail d; if ( reachable && core::ParseSessionDetail( st.toStdString(), d ) ) detail_ = d; else detail_ = core::SessionDetail();   // unreachable: nothing is shown as if it were current
	std::vector<core::FriendInfo> f; if ( !fr.isEmpty() && core::ParseFriends( fr.toStdString(), f ) ) { friends_.clear(); for ( auto &x : f ) friends_.append( x ); } else if ( !reachable ) friends_.clear(); emit overlayDataChanged();
}
SessionSummary NodeBackend::sessionSummary() const { SessionSummary s; s.serviceReachable = serviceReachable_; if ( !serviceReachable_ || !detail_.ok ) { s.state = serviceReachable_ ? "idle" : "unknown"; return s; } s.state = Q( detail_.state ); s.game = Q( detail_.game ); s.vip = Q( detail_.vip ); s.members = detail_.members; s.inSession = !detail_.vip.empty(); return s; }
QList<OverlayPeer> NodeBackend::sessionPeers() const { QList<OverlayPeer> out; for ( auto &p : detail_.peers ) { OverlayPeer o; o.key = Q( p.key ); o.name = p.key.empty() ? QString() : nameOf( o.key ); o.ip = Q( p.ip ); o.pingMs = p.pingMs; o.relayed = p.relayed; out.append( o ); } return out; }
QList<OverlayFriend> NodeBackend::overlayFriends() const {
	QList<OverlayFriend> out; for ( auto &f : friends_ ) { if ( !f.online ) continue; OverlayFriend o; o.key = Q( f.key ); o.status = Q( f.status ); o.game = Q( f.game ); QString chatName = nameOf( o.key ); o.name = !chatName.isEmpty() && chatName != o.key.left( 8 ) ? chatName : ( f.name.empty() ? o.key.left( 8 ) : Q( f.name ) );   // the same name Chat shows when Chat knows the person
		o.pfp = pfp( o.key ); o.joinable = !f.invite.empty(); for ( auto &p : detail_.peers ) if ( !p.key.empty() && p.key == f.key ) { o.pingMs = p.pingMs; o.relayed = p.relayed; } out.append( o ); }   // ping and route only when that friend is in OUR session and the service measured it
	return out;
}
QList<OverlayFriend> NodeBackend::overlayOfflineFriends() const {
	QList<OverlayFriend> out; for ( auto &f : friends_ ) { if ( f.online ) continue; OverlayFriend o; o.key = Q( f.key ); o.status = "offline"; QString chatName = nameOf( o.key ); o.name = !chatName.isEmpty() && chatName != o.key.left( 8 ) ? chatName : ( f.name.empty() ? o.key.left( 8 ) : Q( f.name ) ); o.pfp = pfp( o.key ); out.append( o ); } return out;
}
QString NodeBackend::overlayInviteBlockReason( const QString &key ) const {
	if ( !serviceCall_ ) return "The GameLink service is not available."; if ( !serviceReachable_ ) return "GameLink is not running."; const core::FriendInfo *fi = nullptr; for ( auto &f : friends_ ) if ( Q( f.key ) == key ) fi = &f;
	if ( !fi || !fi->online ) return "Offline"; if ( !detail_.ok || detail_.vip.empty() ) return "Host a session first"; if ( detail_.state != "hosting" || detail_.invite.empty() ) return "Only the host can invite";
	for ( auto &p : detail_.peers ) if ( !p.key.empty() && Q( p.key ) == key ) return "Already in your session"; return QString();
}
bool NodeBackend::overlayInvite( const QString &key ) {
	QString why = overlayInviteBlockReason( key ); if ( !why.isEmpty() ) { emit notice( "Cannot invite: " + why ); return false; }
	QString text = "Join my GameLink session" + ( detail_.game.empty() ? QString() : " (" + Q( detail_.game ) + ")" ) + ":\n" + Q( detail_.invite ); sendText( key, text ); emit notice( "Invitation sent to " + nameOf( key ) ); return true;
}
QString NodeBackend::overlayJoinBlockReason( const QString &key ) const {
	if ( !serviceCall_ ) return "The GameLink service is not available."; if ( !serviceReachable_ ) return "GameLink is not running."; const core::FriendInfo *fi = nullptr; for ( auto &f : friends_ ) if ( Q( f.key ) == key ) fi = &f;
	if ( !fi || !fi->online ) return "Offline"; if ( fi->invite.empty() ) return "Not joinable right now"; if ( detail_.ok && !detail_.vip.empty() ) return "Leave your current session first"; if ( joinBusy_ ) return "Joining…"; return QString();
}
bool NodeBackend::overlayJoin( const QString &key ) {
	QString why = overlayJoinBlockReason( key ); if ( !why.isEmpty() ) { emit notice( "Cannot join: " + why ); return false; } QString inv; for ( auto &f : friends_ ) if ( Q( f.key ) == key ) inv = Q( f.invite );
	QJsonObject req; req["cmd"] = "join"; req["invite"] = inv; req["password"] = ""; req["name"] = set_.name.isEmpty() ? QString( "Player" ) : set_.name; req["tcpRelay"] = "auto"; std::string line = QJsonDocument( req ).toJson( QJsonDocument::Compact ).toStdString();
	joinBusy_ = true; auto call = serviceCall_; std::thread( [this, call, line] { std::string r = call( line ); QString msg; auto o = QJsonDocument::fromJson( QString::fromStdString( r ).toUtf8() ).object();
		if ( r.empty() ) msg = "GameLink did not answer. Is it running?"; else if ( o["ok"].toBool() ) msg = "Joining your friend's session…"; else { QString e = o["error"].toString(); msg = e.contains( "password", Qt::CaseInsensitive ) ? QString( "That session needs a password: open GameLink and join from the Friends tab." ) : ( e.isEmpty() ? QString( "Could not join." ) : "Could not join: " + e.left( 160 ) ); }
		emit evOverlayResult( msg ); } ).detach(); return true;
}
// ---- cache
CacheUsage NodeBackend::cacheUsage() const { CacheUsage u; if ( !node_ ) return u; auto s = node_->CacheInfo(); u.totalBytes = qint64( s.totalBytes ); u.completeBytes = qint64( s.completeBytes ); u.partialBytes = qint64( s.partialBytes ); u.limitBytes = qint64( s.limit ); u.partialItems = int( s.partialItems ); return u; }
static CacheResult ToResult( const core::CacheReport &r ) { CacheResult o; o.freedBytes = qint64( r.freedBytes ); o.remainingBytes = qint64( r.remainingBytes ); o.removed = int( r.removed ); o.failed = int( r.failed ); o.keptInUse = int( r.keptProtected ); o.keptPartial = int( r.keptPartial ); o.note = Q( r.note ); for ( auto &e : r.errors ) o.errors << Q( e ); o.ok = r.failed == 0; return o; }
void NodeBackend::clearCache( bool includePartial ) {   // the work (file deletion) happens off the GUI thread; the answer reports what REALLY happened
	if ( !node_ ) return; std::thread( [this, includePartial] { auto r = node_->ClearCache( includePartial ); CacheResult o = ToResult( r ); QMetaObject::invokeMethod( this, [this, o] { emit cacheCleared( o ); emit cacheChanged(); }, Qt::QueuedConnection ); } ).detach();
}
// ---- voice: real
static bool ParseV4( const QString &ip, unsigned &a, unsigned &b ) { unsigned c, d; return sscanf( ip.toUtf8().constData(), "%u.%u.%u.%u", &a, &b, &c, &d ) == 4 && a <= 255 && b <= 255 && c <= 255 && d <= 255; }
void NodeBackend::setSubnet( const QString &ip ) { unsigned a, b; subnet16_ = ParseV4( ip, a, b ) ? ( 1u << 16 ) | ( a << 8 ) | b : 0; }
bool NodeBackend::voiceAvailable() const { return ok_ && !boundIp_.isEmpty(); }
QString NodeBackend::voiceUnavailableReason() const { return voiceAvailable() ? QString() : "Voice needs an active GameLink session (it only uses the virtual LAN)."; }
void NodeBackend::applyGains() { if ( !engine_ ) return; for ( auto it = peerVol_.begin(); it != peerVol_.end(); ++it ) engine_->SetPeerGain( S( it.key() ), it.value() / 100.0f ); }
void NodeBackend::startAudio() {
	if ( !worker_ ) return; worker_->setEngine( engine_ );
	QMetaObject::invokeMethod( worker_, "startCapture", Qt::QueuedConnection, Q_ARG( QString, set_.micDevice ) ); QMetaObject::invokeMethod( worker_, "startPlayback", Qt::QueuedConnection, Q_ARG( QString, set_.speakerDevice ) );
}
void NodeBackend::joinVoice( const QString &room ) {
	if ( !node_ ) return; if ( voiceRoom_ == room ) return; if ( !voiceRoom_.isEmpty() ) { emit notice( "Leave your current call before joining another." ); return; }
	if ( boundIp_.isEmpty() ) { emit notice( voiceUnavailableReason() ); return; }
	auto eng = std::make_shared<media::VoiceEngine>(); std::string err; media::VoiceEngineConfig vc; vc.bindHost = S( boundIp_ ); vc.port = 0; vc.bitrate = media::kDefaultBitrate;
	eng->onSpeaking = [this]( const std::string &k, bool on ) { emit evSpeaking( Q( k ), on ); };   // callbacks first, then Start(): the engine threads read them without a lock
	eng->onVideoFrame = [this]( const std::string &k, const media::DecodedFrame &f ) {   // decode thread: wrap the buffer (no copy), keep only the newest picture per person
		if ( !f.bgra || f.w < 2 || f.h < 2 ) return; auto *keep = new std::shared_ptr<std::vector<uint8_t>>( f.bgra ); QImage im( f.bgra->data(), f.w, f.h, f.w * 4, QImage::Format_RGB32, []( void *p ) { delete static_cast<std::shared_ptr<std::vector<uint8_t>> *>( p ); }, keep ); QString key = Q( k ); bool first;
		{ QMutexLocker l( &frameMu_ ); frames_[key] = im; first = !frameQueued_.contains( key ); frameQueued_.insert( key ); } if ( first ) emit evVideo( key ); };   // one signal per burst: the GUI thread paints the newest
	eng->onKeyframeNeeded = [this]( const std::string &k ) { emit evKeyReq( Q( k ) ); };
	{ auto *nd = node_.get(); eng->onSent = [nd]( size_t n ) { nd->NoteRealtimeBytes( int64_t( n ) ); }; }   // voice and screen-share bytes count against the bandwidth cap first, so a file transfer never starves a call
	if ( !eng->Start( vc, err ) ) { emit notice( "Voice could not start: " + Q( err ) ); return; }
	node_->SetMediaEndpoint( S( boundIp_ ), eng->Port() ); node_->SetCallState( false, false ); std::string e2;
	if ( !node_->JoinCall( S( room ), e2 ) ) { eng->Stop(); emit notice( "Could not join the call: " + Q( e2 ) ); return; }
	engine_ = eng; voiceRoom_ = room; callIp_ = boundIp_; muted_ = deafened_ = sharing_ = false; mutedBeforeDeaf_ = false; speaking_.clear(); dismissed_.remove( room ); announced_.insert( room ); micTest_ = false;
	startAudio(); rebuildVoice(); emit voiceChanged(); emit roomsChanged();
}
void NodeBackend::endVoice( const QString &why ) {   // everything that could still be running is stopped here: microphone, speaker, UDP socket, threads' work, keys
	if ( voiceRoom_.isEmpty() ) return; stopShareInternal( QString() ); /* capture stops before anything else is torn down */ QString room = voiceRoom_; voiceRoom_.clear(); callIp_.clear(); micTest_ = false;
	if ( worker_ ) { QMetaObject::invokeMethod( worker_, "stopCapture", Qt::BlockingQueuedConnection ); QMetaObject::invokeMethod( worker_, "stopPlayback", Qt::BlockingQueuedConnection ); worker_->setEngine( nullptr ); }
	if ( engine_ ) { engine_->Stop(); engine_.reset(); }   /* Stop() joins the threads before anything is destroyed */
	if ( node_ ) node_->LeaveCall(); voice_.clear(); speaking_.clear(); sharing_ = muted_ = deafened_ = false; micName_.clear(); spkName_.clear(); level_ = -120.f; announced_.remove( room );
	if ( !why.isEmpty() ) emit notice( why ); emit voiceChanged(); emit roomsChanged();
}
void NodeBackend::leaveVoice() { endVoice( QString() ); }
void NodeBackend::rebuildVoice() {
	voice_.clear(); if ( voiceRoom_.isEmpty() || !node_ ) return; auto ci = node_->Call( S( voiceRoom_ ) );
	VoiceUser me; me.id = myKey(); me.name = set_.name; me.pfp = pfp( me.id ); me.local = true; me.muted = muted_; me.deafened = deafened_; me.speaking = speaking_.value( QString() ) && !muted_; me.sharing = sharing_; me.sharePaused = sharePaused_; if ( sharing_ ) me.streamInfo = sharePaused_ ? QString( "Paused" ) : ( shareFmtW_ ? QString( "%1x%2 · %3 fps" ).arg( shareFmtW_ ).arg( shareFmtH_ ).arg( shareFmtFps_ ) : QString( "Starting…" ) ); voice_.append( me );
	for ( auto &p : ci.participants ) { if ( p.me ) continue; VoiceUser u; u.id = Q( p.key ); u.name = nameOf( u.id ); u.pfp = pfp( u.id ); u.muted = p.muted; u.deafened = p.deafened; u.reconnecting = !p.connected; u.speaking = speaking_.value( u.id ) && !p.muted && p.connected; u.volume = peerVol_.value( u.id, 100 ); u.sharing = p.share.on; u.sharePaused = p.share.paused; if ( p.share.on ) u.streamInfo = p.share.paused ? QString( "Paused" ) : QString( "%1x%2 · %3 fps" ).arg( p.share.w ).arg( p.share.h ).arg( p.share.fps ); voice_.append( u ); }
}
void NodeBackend::onCall( const core::CallEvent &e ) {
	QString room = Q( e.room ), peer = Q( e.peer );
	if ( room == voiceRoom_ && engine_ ) {
		if ( e.kind == core::CallEvent::PeerKeyed ) { media::PeerKeys k{ e.media.key, e.media.host, e.media.port, e.media.myIdx, e.media.theirIdx, e.media.sendKey, e.media.recvKey }; engine_->AddPeer( k ); if ( peerVol_.contains( peer ) ) engine_->SetPeerGain( e.media.key, peerVol_.value( peer ) / 100.0f ); }
		else if ( e.kind == core::CallEvent::PeerLost ) { engine_->RemovePeer( e.peer ); speaking_.remove( peer ); }
		else if ( e.kind == core::CallEvent::PeerLeft ) { engine_->RemovePeer( e.peer ); speaking_.remove( peer ); if ( e.reason == "reconnect timed out" ) emit notice( nameOf( peer ) + " was dropped from the call (connection lost)." ); }
		else if ( e.kind == core::CallEvent::Left ) { if ( node_->CallRoom().empty() ) { endVoice( QString() ); return; } }
		if ( e.kind == core::CallEvent::KeyframeRequested && sender_ ) sender_->RequestKeyframe();                  // a viewer lost sync
		if ( e.kind == core::CallEvent::PeerKeyed && sender_ && sharing_ && !sharePaused_ ) sender_->RequestKeyframe();   // a viewer joined mid-stream: it needs a full picture to start from
		if ( e.kind == core::CallEvent::PeerLost && sharing_ ) { bool any = false; for ( auto &p : node_->Call( e.room ).participants ) if ( !p.me && p.connected ) any = true;
			if ( !any ) stopShareInternal( "Sharing stopped because the connection was interrupted. Start sharing again when you are back (it never restarts by itself)." ); }   // privacy: capture does not continue unattended
		syncShareFlags();   // a late "left" from an earlier leave must not end a call we have since rejoined
		rebuildVoice(); emit voiceChanged();
	}
	auto ci = node_->Call( e.room );   // an incoming call is only ever a prompt
	if ( !ci.known ) { announced_.remove( room ); dismissed_.remove( room ); }
	else if ( !ci.joined && room != voiceRoom_ && !announced_.contains( room ) && !dismissed_.contains( room ) ) { announced_.insert( room ); QString who; for ( auto &p : ci.participants ) if ( !p.me ) { who = nameOf( Q( p.key ) ); break; } emit incomingCall( room, who ); }
	emit roomsChanged();
}
void NodeBackend::onSpeaking( const QString &key, bool on ) { if ( voiceRoom_.isEmpty() ) return; speaking_[key] = on; rebuildVoice(); emit voiceChanged(); }
void NodeBackend::onMicStatus( const QString &name, const QString &problem ) { micName_ = name; if ( !problem.isEmpty() ) emit notice( problem ); emit audioDevicesChanged(); }
void NodeBackend::onSpeakerStatus( const QString &name, const QString &problem ) { spkName_ = name; if ( !problem.isEmpty() ) emit notice( problem ); emit audioDevicesChanged(); }
void NodeBackend::declineCall( const QString &room ) { dismissed_.insert( room ); }
void NodeBackend::setMuted( bool m ) {
	if ( voiceRoom_.isEmpty() ) return; if ( !m && deafened_ ) { deafened_ = false; if ( engine_ ) engine_->SetDeafened( false ); }   // unmuting while deafened also undeafens
	muted_ = m; if ( engine_ ) engine_->SetMuted( m ); if ( node_ ) node_->SetCallState( muted_, deafened_ ); rebuildVoice(); emit voiceChanged();
}
void NodeBackend::setDeafened( bool d ) {
	if ( voiceRoom_.isEmpty() ) return; if ( d == deafened_ ) return; deafened_ = d;
	if ( d ) { mutedBeforeDeaf_ = muted_; muted_ = true; } else muted_ = mutedBeforeDeaf_;   // undeafen restores the mute choice the user had made before
	if ( engine_ ) { engine_->SetDeafened( d ); engine_->SetMuted( muted_ ); } if ( node_ ) node_->SetCallState( muted_, deafened_ ); rebuildVoice(); emit voiceChanged();
}
bool NodeBackend::setInputDevice( const QString &id ) { Settings s = set_; s.micDevice = id; setSettings( s ); if ( worker_ && ( !voiceRoom_.isEmpty() || micTest_ ) ) return true; return true; }
bool NodeBackend::setOutputDevice( const QString &id ) { Settings s = set_; s.speakerDevice = id; setSettings( s ); return true; }
void NodeBackend::startMicTest() { if ( !worker_ || micTest_ ) return; micTest_ = true; if ( voiceRoom_.isEmpty() ) { worker_->setEngine( nullptr ); QMetaObject::invokeMethod( worker_, "startCapture", Qt::QueuedConnection, Q_ARG( QString, set_.micDevice ) ); } }   // capture feeds the meter only: with no engine nothing is encoded or sent
void NodeBackend::stopMicTest() { if ( !micTest_ ) return; micTest_ = false; if ( voiceRoom_.isEmpty() && worker_ ) { QMetaObject::invokeMethod( worker_, "stopCapture", Qt::QueuedConnection ); level_ = -120.f; micName_.clear(); } }
void NodeBackend::setPeerVolume( const QString &id, int pct ) { if ( !Hex64( id ) ) return; pct = qBound( 0, pct, 200 ); if ( pct == 100 ) peerVol_.remove( id ); else peerVol_[id] = pct; saveSettings(); if ( engine_ ) engine_->SetPeerGain( S( id ), pct / 100.0f ); rebuildVoice(); emit voiceChanged(); }
void NodeBackend::resetPeerVolumes() { auto keys = peerVol_.keys(); peerVol_.clear(); saveSettings(); if ( engine_ ) for ( auto &k : keys ) engine_->SetPeerGain( S( k ), 1.0f ); rebuildVoice(); emit voiceChanged(); }
QList<VoiceDiag> NodeBackend::voiceDiagnostics() const {
	QList<VoiceDiag> out; if ( !engine_ || !node_ ) return out; auto ci = node_->Call( S( voiceRoom_ ) );
	for ( auto &p : ci.participants ) { if ( p.me ) continue; VoiceDiag d; d.id = Q( p.key ); d.name = nameOf( d.id ); d.connected = p.connected; d.codec = QString( "Opus, 48 kHz mono, 20 ms, %1 kbps" ).arg( media::kDefaultBitrate / 1000 );
		d.state = p.connected ? "Connected" : "Reconnecting…"; auto s = engine_->Stats( p.key ); if ( s.known ) { d.jitterMs = s.jitterMs; d.lossPercent = s.lossPercent; d.sendKbps = s.sendKbps; d.recvKbps = s.recvKbps; d.jitterDepthFrames = s.jitterDepthFrames; } out.append( d ); }
	return out;   // rttMs and route stay N/A: the voice path does not measure round-trip time and the chat layer does not know direct-versus-relay
}
// ---- screen sharing: real. The streamer owns the quality; everything the viewers receive is ONE stream at the streamer's size, never above the cap.
static media::ResChoice ToChoice( ShareRes r ) { return media::ResChoice( int( r ) ); }
bool NodeBackend::shareAvailable() const { return voiceAvailable() && !voiceRoom_.isEmpty() && engine_; }
QString NodeBackend::shareUnavailableReason() const { if ( voiceRoom_.isEmpty() ) return "Join the call first: a screen is shared with the people in it."; return voiceAvailable() ? QString() : voiceUnavailableReason(); }
QList<ShareSource> NodeBackend::shareSources() const { return sourceLister_ ? sourceLister_() : ListShareSources(); }
media::ShareConfig NodeBackend::shareConfig() const { media::ShareConfig c; c.res = ToChoice( set_.shareRes ); c.maxRes = ToChoice( set_.shareMaxRes ); c.fps = set_.shareFps; return c; }
ShareRes NodeBackend::effectiveShareRes() const { int sel = int( set_.shareRes ), cap = int( set_.shareMaxRes ); int sh = media::HeightOf( media::ResChoice( sel ) ), ch = media::HeightOf( media::ResChoice( cap ) ); if ( ch == 0 ) return set_.shareRes; if ( sh == 0 || sh > ch ) return set_.shareMaxRes; return set_.shareRes; }
void NodeBackend::startShare( ShareRes res, int fps ) {
	QString id = set_.shareSource; auto src = shareSources(); bool known = false; for ( auto &s : src ) if ( s.id == id ) known = true;
	if ( !known ) { id.clear(); for ( auto &s : src ) if ( !s.isWindow ) { id = s.id; break; } }   // the main screen when nothing was chosen (still only on an explicit Share click)
	if ( id.isEmpty() ) { emit notice( "There is no screen to share." ); return; } startShareSource( id, res, fps );
}
bool NodeBackend::beginCapture( const ShareSource &src, QString &err ) {
	capturer_ = captureFactory_ ? captureFactory_() : MakeCapturer(); if ( !capturer_ ) { err = "No screen capture is available on this system."; return false; }
	media::ScreenShareSender *snd = sender_.get();
	capturer_->onFrame = [this, snd]( const uint8_t *p, int w, int h, int stride ) { snd->PushFrame( p, w, h, stride, set_.shareFps );   // capture thread
		qint64 now = QDateTime::currentMSecsSinceEpoch(); if ( now - lastPreviewMs_ > 500 ) { lastPreviewMs_ = now; QImage im( p, w, h, stride, QImage::Format_RGB32 ); emit evPreview( im.scaledToWidth( qMin( w, 640 ), Qt::FastTransformation ) ); } };   // own preview: small, twice a second, never stored
	capturer_->onLost = [this]( const std::string &why ) { emit evShareLost( Q( why ) ); };
	std::string e; if ( !capturer_->Start( media::CaptureSource{ S( src.id ), S( src.name ), src.isWindow, src.w, src.h }, set_.shareFps, set_.shareCursor, e ) ) { err = Q( e ); capturer_.reset(); return false; } return true;
}
bool NodeBackend::startShareSource( const QString &id, ShareRes res, int fps ) {
	if ( !shareAvailable() ) { emit notice( shareUnavailableReason() ); return false; } if ( sharing_ ) { emit notice( "You are already sharing. Stop the current share first." ); return false; }
	ShareSource src; bool found = false; for ( auto &s : shareSources() ) if ( s.id == id ) { src = s; found = true; } if ( !found ) { emit notice( "That screen or window is no longer available. Choose again." ); return false; }
	set_.shareRes = res; set_.shareFps = qBound( 5, fps, 60 ); set_.shareSource = id; saveSettings(); sharePaused_ = false; shareError_.clear(); shareSrc_ = src; shareFmtW_ = shareFmtH_ = shareFmtFps_ = 0; { QMutexLocker l( &frameMu_ ); preview_ = QImage(); }
	auto eng = engine_; sender_ = std::make_unique<media::ScreenShareSender>( [eng]( const std::vector<uint8_t> &p ) { return eng->SendVideoFragment( p ); } ); sender_->onFormat = [this]( int w, int h, int f ) { emit evShareFormat( w, h, f ); };
	std::string err; if ( !sender_->Start( shareConfig(), err ) ) { emit notice( "Sharing could not start: " + Q( err ) ); sender_.reset(); return false; }
	QString cerr; if ( !beginCapture( src, cerr ) ) { sender_->Stop(); sender_.reset(); emit notice( "Sharing could not start: " + cerr ); return false; }
	sharing_ = true; sendShareState(); rebuildVoice(); emit voiceChanged(); emit shareChanged(); return true;
}
void NodeBackend::sendShareState() { if ( !node_ ) return; core::ShareState s; s.on = sharing_; s.paused = sharePaused_; s.w = shareFmtW_; s.h = shareFmtH_; s.fps = shareFmtFps_; node_->SetShareState( s ); }
void NodeBackend::stopShareInternal( const QString &why ) {   // idempotent; after this nothing is captured and nothing is sent
	if ( !sharing_ && !capturer_ && !sender_ ) return; if ( capturer_ ) { capturer_->Stop(); capturer_.reset(); } if ( sender_ ) { sender_->Stop(); sender_.reset(); }
	sharing_ = false; sharePaused_ = false; shareFmtW_ = shareFmtH_ = shareFmtFps_ = 0; { QMutexLocker l( &frameMu_ ); preview_ = QImage(); frames_.remove( myKey() ); } sendShareState(); if ( !why.isEmpty() ) emit notice( why ); if ( !voiceRoom_.isEmpty() ) rebuildVoice(); emit voiceChanged(); emit shareChanged();
}
void NodeBackend::stopShare() { stopShareInternal( QString() ); }
void NodeBackend::onShareLost( const QString &why ) { if ( sharing_ ) stopShareInternal( why.isEmpty() ? "Sharing stopped because the screen or window is gone. Choose what to share again." : why ); }   // never a silent switch to another source
void NodeBackend::onShareFormat( int w, int h, int fps ) { if ( !sharing_ ) return; shareFmtW_ = w; shareFmtH_ = h; shareFmtFps_ = fps; sendShareState(); rebuildVoice(); emit voiceChanged(); }   // viewers are told the REAL size and rate
void NodeBackend::onPreview( const QImage &img ) { if ( !sharing_ || sharePaused_ ) return; { QMutexLocker l( &frameMu_ ); preview_ = img; } emit videoFrame( myKey() ); }
void NodeBackend::pauseShare( bool paused ) {
	if ( !sharing_ || paused == sharePaused_ ) return;
	if ( paused ) { if ( capturer_ ) { capturer_->Stop(); capturer_.reset(); } if ( sender_ ) sender_->Pause( true ); sharePaused_ = true; { QMutexLocker l( &frameMu_ ); preview_ = QImage(); }   // capture really stops; viewers get a neutral placeholder, never the last frame
		sendShareState(); rebuildVoice(); emit voiceChanged(); emit shareChanged(); return; }
	QString err; bool found = false; for ( auto &s : shareSources() ) if ( s.id == shareSrc_.id ) { shareSrc_ = s; found = true; }   // resume only when the user asks, and only the SAME source: if it is gone, stop and ask again
	if ( !found ) { stopShareInternal( "The shared screen or window is gone. Choose what to share again." ); return; }
	if ( !beginCapture( shareSrc_, err ) ) { stopShareInternal( "Sharing could not resume: " + err ); return; } sender_->Pause( false ); sharePaused_ = false; sendShareState(); rebuildVoice(); emit voiceChanged(); emit shareChanged();
}
void NodeBackend::setShareQuality( ShareRes res, int fps ) { set_.shareRes = res; set_.shareFps = qBound( 5, fps, 60 ); saveSettings(); if ( sender_ ) sender_->SetConfig( shareConfig() ); if ( capturer_ ) capturer_->SetFps( set_.shareFps ); emit shareChanged(); }   // applied at the next keyframe; the cap still wins
void NodeBackend::setShareMaxRes( ShareRes max ) { set_.shareMaxRes = max; saveSettings(); if ( sender_ ) sender_->SetConfig( shareConfig() ); emit shareChanged(); }
void NodeBackend::setShareCursor( bool on ) { set_.shareCursor = on; saveSettings(); if ( capturer_ ) capturer_->SetCursor( on ); emit shareChanged(); }
ShareInfo NodeBackend::shareInfo() const {
	ShareInfo i; i.sending = sharing_; i.paused = sharePaused_; i.source = shareSrc_.name; i.lastError = shareError_; if ( sender_ ) { auto s = sender_->Stats(); i.w = s.w; i.h = s.h; i.targetFps = s.targetFps; i.fps = s.fps; i.kbps = s.kbps; i.encodeMs = s.encodeMs; i.limitedByCap = s.limitedByCap; } return i;
}
QImage NodeBackend::shareFrame( const QString &id ) const { QMutexLocker l( &frameMu_ ); if ( id == myKey() ) return preview_; return frames_.value( id ); }
void NodeBackend::onVideoSignal( const QString &key ) { { QMutexLocker l( &frameMu_ ); frameQueued_.remove( key ); } emit videoFrame( key ); }
void NodeBackend::onKeyReq( const QString &key ) { if ( node_ ) node_->RequestKeyframe( S( key ) ); }   // "my picture of you is broken": a signed message to the sharer
void NodeBackend::syncShareFlags() {   // what each participant says about their share decides whose video the engine accepts
	if ( !engine_ || !node_ || voiceRoom_.isEmpty() ) return; auto ci = node_->Call( S( voiceRoom_ ) );
	for ( auto &p : ci.participants ) { if ( p.me ) continue; bool live = p.share.on && !p.share.paused; engine_->SetPeerSharing( p.key, live ); if ( !live ) { QMutexLocker l( &frameMu_ ); frames_.remove( Q( p.key ) ); frameQueued_.remove( Q( p.key ) ); } }   // paused or stopped: no stale picture stays on screen
}
}

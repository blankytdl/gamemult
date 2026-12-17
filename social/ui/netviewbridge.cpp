#include "netviewbridge.h"
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#ifdef Q_OS_WIN
#include <QWinEventNotifier>
#include <windows.h>
#endif
namespace gl::social {
QString NetViewBridge::SnapshotPath() {
	QString o = qEnvironmentVariable( "GL_NETVIEW_FILE" ); if ( !o.isEmpty() ) return o;
	QString base = qEnvironmentVariable( "LOCALAPPDATA" ); if ( base.isEmpty() ) base = QStandardPaths::writableLocation( QStandardPaths::GenericDataLocation ); return base + "/GameLink/net-view.json";
}
QByteArray NetViewBridge::BuildJson( const NetworkInfo &n, qint64 nowMs ) {
	QJsonObject o; o["v"] = 1; o["t"] = nowMs; o["active"] = n.active; o["waiting"] = n.waiting; o["netId"] = n.netId; o["name"] = n.name; o["myRole"] = n.myRole; o["coordinator"] = n.coordinator; o["lastSync"] = n.lastSyncMs; o["events"] = n.events; o["pending"] = n.pending; o["equivocators"] = (int)n.equivocators.size();
	QJsonArray ms; for ( auto &m : n.members ) { QJsonObject x; x["name"] = m.name; x["role"] = m.role; x["online"] = m.online; x["me"] = m.me; x["coordinator"] = m.coordinator; x["addr"] = m.addr; x["key"] = m.key; ms.append( x ); } o["members"] = ms;
	QJsonArray rs; for ( auto &r : n.rooms ) { QJsonObject x; x["id"] = r.id; x["name"] = r.name; x["unread"] = r.unread; rs.append( x ); } o["rooms"] = rs;
	QJsonArray qs; for ( auto &r : n.requests ) { QJsonObject x; x["name"] = r.name; x["key"] = r.key; qs.append( x ); } o["requests"] = qs; QJsonArray es; for ( auto &e : n.endpoints ) es.append( e ); o["endpoints"] = es;
	return QJsonDocument( o ).toJson( QJsonDocument::Compact );
}
NetViewBridge::NetViewBridge( ChatBackend *b, QObject *parent ) : QObject( parent ), b_( b ) {
	tick_ = new QTimer( this ); connect( tick_, &QTimer::timeout, this, [this] { writeNow(); } ); tick_->start( 2000 ); connect( b_, &ChatBackend::networkChanged, this, [this] { if ( QDateTime::currentMSecsSinceEpoch() - lastWrite_ > 300 ) writeNow(); } );
#ifdef Q_OS_WIN
	HANDLE ev = CreateEventW( nullptr, FALSE, FALSE, L"Local\\GameLinkChatShowNetwork" );   // auto-reset; the GUI's button signals it
	if ( ev ) { event_ = ev; auto *nt = new QWinEventNotifier( ev, this ); notifier_ = nt; connect( nt, &QWinEventNotifier::activated, this, [this] { emit showNetworkRequested(); } ); }
#endif
	writeNow();
}
NetViewBridge::~NetViewBridge() {
#ifdef Q_OS_WIN
	if ( event_ ) CloseHandle( (HANDLE)event_ );
#endif
	QFile::remove( SnapshotPath() );   // a snapshot nobody keeps fresh must not look alive
}
void NetViewBridge::writeNow() {
	if ( !b_ ) return; lastWrite_ = QDateTime::currentMSecsSinceEpoch(); QByteArray js = BuildJson( b_->networkInfo(), lastWrite_ ); QString path = SnapshotPath(); QDir().mkpath( QFileInfo( path ).absolutePath() );
	QSaveFile f( path ); if ( !f.open( QIODevice::WriteOnly ) ) return; f.write( js ); f.commit();
}
}

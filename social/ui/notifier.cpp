// Include the Windows SDK headers before Qt headers. The Windows shell declarations
// depend on the base Windows types/macros being established first.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif
#include "notifier.h"
#include <QApplication>
#include <QColor>
#include <QGuiApplication>
#include <QIcon>
#include <QPixmap>
#include <QSystemTrayIcon>
namespace gl::social {
static bool WindowsQuiet() {
#ifdef _WIN32
	QUERY_USER_NOTIFICATION_STATE st = QUNS_ACCEPTS_NOTIFICATIONS; if ( FAILED( SHQueryUserNotificationState( &st ) ) ) return false;
	return st == QUNS_BUSY || st == QUNS_RUNNING_D3D_FULL_SCREEN || st == QUNS_PRESENTATION_MODE || st == QUNS_QUIET_TIME;
#else
	return false;
#endif
}
Notifier::Notifier( ChatBackend *b, QObject *parent ) : QObject( parent ), b_( b ) {
	osQuiet_ = WindowsQuiet;
	active_ = [] { return QGuiApplication::applicationState() == Qt::ApplicationActive; };
	connect( b_, &ChatBackend::messageAdded, this, &Notifier::onMessage ); connect( b_, &ChatBackend::incomingCall, this, &Notifier::onIncomingCall );
}
Notifier::Verdict Notifier::judge( bool own ) const {
	if ( !b_->settings().desktopNotifications ) return Verdict::Off;
	if ( own ) return Verdict::OwnMessage;
	if ( b_->notificationsSuppressed() ) return Verdict::HiddenWhileSharing;   // the flag from Settings > Screen share, true only while we are actually sharing
	if ( b_->settings().notifyRespectDnd && osQuiet_ && osQuiet_() ) return Verdict::OsQuiet;
	if ( active_ && active_() ) return Verdict::WindowActive;                   // you are looking at GameLink: the chat itself is the notification
	return Verdict::Show;
}
static QString OneLine( QString s, int max ) { s.replace( '\n', ' ' ).replace( '\r', ' ' ); s = s.simplified(); if ( s.size() > max ) s = s.left( max - 1 ) + QString::fromUtf8( "\xE2\x80\xA6" ); return s; }
void Notifier::onMessage( const Message &m ) {
	Verdict v = judge( m.outgoing ); if ( v == Verdict::HiddenWhileSharing ) ++held_; if ( v != Verdict::Show ) return;
	QString room, who = m.senderName.isEmpty() ? QString( "Someone" ) : m.senderName; bool group = false; for ( auto &r : b_->rooms() ) if ( r.id == m.roomId ) { room = r.title; group = r.group; break; }
	QString text = m.att ? ( m.att->image ? QString( "sent a photo" ) : "sent a file: " + m.att->name ) : OneLine( m.text, 140 );
	if ( group ) post( room.isEmpty() ? who : room, who + ": " + text ); else post( who, text );
}
void Notifier::onIncomingCall( const QString &, const QString &who ) {
	Verdict v = judge( false ); if ( v == Verdict::HiddenWhileSharing ) ++held_; if ( v != Verdict::Show ) return;
	post( "GameLink call", ( who.isEmpty() ? QString( "Someone" ) : who ) + " is calling" );
}
void Notifier::post( const QString &title, const QString &body ) {
	++shown_; if ( sink_ ) { sink_( title, body ); return; }
	if ( !QSystemTrayIcon::isSystemTrayAvailable() ) return;
	if ( !tray_ ) { QIcon ic = QApplication::windowIcon(); if ( ic.isNull() ) { QPixmap pm( 32, 32 ); pm.fill( QColor( "#5288c1" ) ); ic = QIcon( pm ); } tray_ = new QSystemTrayIcon( ic, this ); tray_->setToolTip( "GameLink" ); }
	tray_->show(); tray_->showMessage( title, body, QSystemTrayIcon::NoIcon, 6000 );
}
}

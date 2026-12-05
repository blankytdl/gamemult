// Desktop notifications for new messages and incoming calls (WIP13). OFF by default (Settings > "Show desktop notifications").
// This is the consumer of the "Hide GameLink notifications while I share" flag: while ChatBackend::notificationsSuppressed() is true nothing is
// shown at all, so a share never carries a pop-up with a private message. Held-back notifications are not queued or replayed: the unread badge
// and the chat list still show them. Windows "quiet" states are read with the documented SHQueryUserNotificationState (setting notificationsDnd, on by default): busy, full-screen
// Direct3D game, presentation mode, quiet time. How well Windows reports Focus Assist through it differs between Windows versions; it is not verified on any of them.
#pragma once
#include "backend.h"
#include <QObject>
#include <functional>
class QSystemTrayIcon;
namespace gl::social {
class Notifier : public QObject {
	Q_OBJECT
public:
	explicit Notifier( ChatBackend *b, QObject *parent = nullptr );
	using Sink = std::function<void( const QString &title, const QString &body )>;
	void setSink( Sink s ) { sink_ = std::move( s ); }                         // default: a system tray balloon; tests inject their own
	void setActiveProbe( std::function<bool()> p ) { active_ = std::move( p ); }   // default: the application is the active one
	enum class Verdict { Show, Off, OwnMessage, WindowActive, HiddenWhileSharing, OsQuiet };
	void setOsQuietProbe( std::function<bool()> p ) { osQuiet_ = std::move( p ); }   // default: Windows SHQueryUserNotificationState (busy, full-screen game, presentation, quiet time); false elsewhere
	Verdict judge( bool ownMessage ) const;
	int shown() const { return shown_; } int heldBackWhileSharing() const { return held_; }
public slots:
	void onMessage( const gl::social::Message &m ); void onIncomingCall( const QString &roomId, const QString &who );
private:
	void post( const QString &title, const QString &body ); ChatBackend *b_; Sink sink_; std::function<bool()> active_, osQuiet_; QSystemTrayIcon *tray_ = nullptr; int shown_ = 0, held_ = 0;
};
}

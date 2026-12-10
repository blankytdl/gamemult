// Watch together, Qt side: owns the core WatchSession (a Syncplay-compatible room on the virtual LAN, social/core/watch/), turns the chat's
// signed invitations into "Join" cards, keeps the person's player choice and media folders in <data>/watch.json, and hands the panel a plain
// snapshot. One session at a time, bound to one chat room. Nothing here touches the network layer of the chat except through Env.
#pragma once
#include "../core/watch/watch_session.h"
#include <QHash>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <atomic>
#include <functional>
#include <memory>
namespace gl::social {
struct WatchUser { QString name, file, differences; bool me = false, hasFile = false, sameFile = true; int ready = -1; };   // ready: -1 unknown, 0 not ready, 1 ready
struct WatchPlayerOption { QString label, exe, kind; };                                                                      // kind: mpv | vlc
struct WatchInvite { QString room, fromKey, host, syncRoom, password, title; int port = 0; qint64 receivedMs = 0; };
struct WatchState {
	enum Phase { Idle, Starting, Connected, Reconnecting, Failed } phase = Idle;
	QString room, error, playerText, fileName, setBy; bool hosting = false, playerRunning = false, paused = true, readiness = false; int ready = -1, port = 0, playlistIndex = -1, connections = 0; double position = 0, duration = 0, rttMs = -1;
	QList<WatchUser> users; QStringList playlist;
};
class WatchController : public QObject {
	Q_OBJECT
public:
	struct Env {
		std::function<QString()> bindIp, myName, dataDir;                       // bindIp: our virtual-LAN address ("" = not in a session)
		std::function<QString( const QString &key )> nameOf;                    // a member's display name
		std::function<QString( const QString &room )> roomTitle;
		std::function<int( const QString &room, const QString &bodyJson )> announce;   // sends the signed invitation to the room; returns how many members were reached
	};
	explicit WatchController( Env env, QObject *parent = nullptr ); ~WatchController() override;
	// the chat side
	void onAddressChanged( const QString &newIp );   // the chat listener moved to another virtual-LAN address ("" = it is gone): a room we host moves with it
	void onAnnouncement( const QString &room, const QString &fromKey, const QString &body );   // from Node (GUI thread)
	bool invitation( const QString &room, WatchInvite *out = nullptr ) const;                  // fresh invitation for that chat, if any
	QString inviterName( const QString &room ) const;                                        // who started the session offered in that chat
	QString sessionRoom() const { return room_; }                                              // the chat the running session belongs to ("" = none)
	int watching( const QString &room ) const;                                                 // how many are in the session of that chat we know of (0 = none)
	WatchState state() const;
	// start / join / leave
	bool start( const QString &room, QString &err ); bool join( const QString &room, QString &err ); void leave(); void dismissInvitation( const QString &room );
	// the player
	QList<WatchPlayerOption> players() const; QString preferredExe() const { return playerExe_; } void setPlayer( const QString &exe ); bool attachRunning( QString &err );
	void openFile( const QString &path ); void playPause( bool paused ); void seek( double seconds ); void closePlayer();
	// the room
	void setReady( bool ready ); void sendChat( const QString &text ); void setOthersReady( const QString &user, bool ready );
	void addToPlaylist( const QStringList &paths ); void removeFromPlaylist( int index ); void playIndex( int index ); void clearPlaylist();
	QStringList mediaDirs() const { return mediaDirs_; } void setMediaDirs( const QStringList &dirs );
	enum Unpause { IfOthersReady, Always }; Unpause unpauseMode() const { return unpause_; } void setUnpauseMode( Unpause u ); bool slowdown() const { return slowdown_; } void setSlowdown( bool on );
signals:
	void changed();                                                           // state or invitations changed: refresh the panel / header
	void invitationReceived( const QString &room, const QString &who );      // a member started a session in a chat we are in (a prompt, never auto-join)
	void chatLine( const QString &user, const QString &text );                // the room's own chat (also shown on the player)
	void notice( const QString &text );
private slots:
	void emitChanged(); void reannounce();
private:
	core::watch::SessionConfig config( const QString &syncRoom, const QString &password ) const; void load(); void save() const; void announce( const char *op ); QString NameFor( const QString &key ) const;
	Env env_; std::unique_ptr<core::watch::WatchSession> s_; QString room_, syncRoom_, password_, hostKey_, joinedHost_; int joinedPort_ = 0; bool hosting_ = false, waitingForAddress_ = false; QHash<QString, WatchInvite> invites_; QTimer announceT_; std::atomic<bool> pending_{ false }; qint64 ctr_ = 0;
	QString playerExe_, playerKind_; QStringList mediaDirs_; Unpause unpause_ = IfOthersReady; bool slowdown_ = true;
};
}

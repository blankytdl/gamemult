// What the window needs from the networking/storage side. MockBackend (mockbackend.cpp) fills it with demo data; the real backend
// (rooms over the GameLink virtual LAN, local cache, torrent-style file transfer, voice) implements the same interface.
#pragma once
#include "models.h"
#include <QObject>

namespace gl::social {
class WatchController;
class ChatBackend : public QObject {
	Q_OBJECT
public:
	using QObject::QObject;
	virtual QString selfId() const = 0;
	virtual QString myKey() const = 0;                                          // the ID friends paste to add you
	virtual QString listenAddress() const = 0;                                  // "ip:port" friends connect to
	virtual QString addContact( const QString &keyHex, const QString &address ) = 0;   // returns the 1:1 chat id, "" if the key or address is not valid
	virtual QList<Room> rooms() const = 0;
	virtual QList<Message> messages( const QString &roomId ) const = 0;       // oldest first, from the local cache
	virtual void sendText( const QString &roomId, const QString &text, const QString &replyToId = {} ) = 0;
	virtual void sendFile( const QString &roomId, const QString &path ) = 0;
	virtual void download( const QString &attachmentId ) = 0;                    // Idle -> Active: fetch it from whoever is online (torrent-style) into the cache
	virtual void saveToDownloads( const QString &attachmentId ) = 0;            // copy from the cache to the folder chosen in Settings
	virtual void togglePause( const QString &attachmentId ) = 0;               // pause <-> resume a transfer (also pauses/resumes uploads to others)
	virtual void markRead( const QString &roomId ) = 0;
	virtual Settings settings() const = 0;
	virtual void setSettings( const Settings &s ) = 0;
	// Settings centre: section is profile | voice | share | cache | chat | overlay, or "" for everything. Reset removes the keys so the defaults apply; chats, friends, saved items and identity are never touched.
	virtual bool resetSettings( const QString & /*section*/, QString &err ) { err = "Not available in this backend."; return false; }
	virtual QString exportPreferences() const { return {}; }                                  // portable keys only (no device ids, paths or window positions)
	virtual bool importPreferences( const QString &, QString &report ) { report = "Not available in this backend."; return false; }   // all-or-nothing; report lists what was rejected
	// voice room of a chat
	virtual void joinVoice( const QString &roomId ) = 0;
	virtual void leaveVoice() = 0;
	virtual QString voiceRoom() const = 0;                                      // "" when not in a call
	virtual QList<VoiceUser> voiceUsers() const = 0;
	virtual void setMuted( bool ) = 0;
	virtual void setDeafened( bool ) = 0;
	virtual bool muted() const = 0;
	virtual bool deafened() const = 0;
	virtual bool sharing() const = 0;
	virtual void startShare( ShareRes res, int fps ) = 0;   // the user pressed Share: starts the chosen source (settings().shareSource, else the main screen)
	virtual void stopShare() = 0;
	// ---- voice extras (default: not available, so a backend without real voice, like the demo one, still compiles)
	virtual bool voiceAvailable() const { return false; }
	// WIP13: one JSON request line to the GameLink service (compat_*, endpoint_*, net_* commands), the one-line answer back; "" = the service is not reachable. BLOCKS: call it off the GUI thread.
	virtual bool serviceAvailable() const { return false; }
	virtual QString serviceRequest( const QString & ) { return {}; }
	virtual QString voiceUnavailableReason() const { return "Voice is not available in this backend."; }
	virtual QList<AudioDeviceInfo> inputDevices() const { return {}; }
	virtual QList<AudioDeviceInfo> outputDevices() const { return {}; }
	virtual QString activeInputName() const { return {}; }                    // what the pipeline really uses right now ("" = none); may differ from the saved choice if that device is unplugged
	virtual bool setInputDevice( const QString & ) { return false; }          // updates Settings::micDevice (shared with the Settings dialog) AND the live capture
	virtual bool setOutputDevice( const QString & ) { return false; }
	virtual void startMicTest() {} virtual void stopMicTest() {} virtual bool micTesting() const { return false; }   // meter only: nothing is transmitted
	virtual float inputLevelDb() const { return -120; }
	virtual int peerVolume( const QString & ) const { return 100; }            // percent, 0..200, local to this PC, keyed by the person's GameLink identity
	virtual void setPeerVolume( const QString &, int ) {} virtual void resetPeerVolumes() {}
	virtual QList<VoiceDiag> voiceDiagnostics() const { return {}; }
	virtual void declineCall( const QString & ) {}
	// ---- the shared network: nobody has to stay online. Roles are "guest" | "member" | "admin" | "owner". All calls are quick (local state) and run on the GUI thread.
	virtual bool networkAvailable() const { return false; }
	virtual NetworkInfo networkInfo() const { return {}; }
	virtual QList<NetMsg> networkMessages( const QString & /*roomId*/ ) const { return {}; }
	virtual bool networkCreate( const QString &, QString &err ) { err = "Not available in this backend."; return false; }
	virtual bool networkJoin( const QString & /*networkId*/, QString &err ) { err = "Not available in this backend."; return false; }
	virtual void networkLeave() {}
	virtual bool networkApprove( const QString &, const QString & /*role*/, QString &err ) { err = "Not available in this backend."; return false; }
	virtual bool networkReject( const QString & ) { return false; }
	virtual bool networkRemove( const QString &, QString &err ) { err = "Not available in this backend."; return false; }
	virtual bool networkSetRole( const QString &, const QString & /*role*/, QString &err ) { err = "Not available in this backend."; return false; }
	virtual bool networkCreateRoom( const QString &, const QString & /*description*/, QString & /*roomId*/, QString &err ) { err = "Not available in this backend."; return false; }
	virtual bool networkSetRoomPicture( const QString & /*roomId*/, const QByteArray & /*pngOrJpeg*/, QString &err ) { err = "Not available in this backend."; return false; }   // empty bytes remove it
	virtual void networkMarkRead( const QString & /*roomId*/ ) {}   // this PC has read the room up to its newest message (replicated)
	virtual bool networkSend( const QString & /*roomId*/, const QString &, QString &err ) { err = "Not available in this backend."; return false; }
	// ---- join a server by its address alone: ask it for its CA key, show the fingerprint, trust it only after the user confirmed it; a changed key is refused. Blocking (up to a few seconds).
	virtual ServerProbe serverProbe( const QString & /*address*/ ) { ServerProbe p; p.error = "Not available in this backend."; return p; }
	virtual bool serverTrust( const QString & /*address*/, const ServerProbe &, bool /*comparedOutOfBand*/, bool /*replace*/, QString &err ) { err = "Not available in this backend."; return false; }
	// the chat that belongs to a network room, for voice calls, screen sharing and file transfer (those work in chat groups): created on first use with the network's members, found again later. "" + err if it cannot be made.
	virtual QString networkOpenChat( const QString & /*networkRoomId*/, QString &err ) { err = "Not available in this backend."; return {}; }
	virtual WatchController *watch() { return nullptr; }   // Watch together (Syncplay protocol over the virtual LAN); null where the backend has none (the demo one)
	virtual QString createGroup( const QString & /*title*/, const QStringList & /*memberKeys*/ ) { return {}; }   // a chat with 2+ other people; returns its room id
	// ---- overlay data (shared by the Gaming Overlay and the Voice Overlay: ONE backend, ONE identity, ONE call). Friends and presence come from the GameLink service, never from the raw session peer list.
	virtual void setOverlayDataWanted( bool /*wanted*/ ) {}                       // the friends/session poll runs only while an overlay needs it
	virtual QList<OverlayFriend> overlayFriends() const { return {}; }             // online mutual friends only
	virtual SessionSummary sessionSummary() const { return {}; } virtual QList<OverlayPeer> sessionPeers() const { return {}; }
	virtual QList<OverlayFriend> overlayOfflineFriends() const { return {}; }      // friends who are offline: the overlay lists them dimmed under the online ones
	virtual QString overlayInviteBlockReason( const QString & /*friendKey*/ ) const { return "Inviting is not available here."; }   // "" = allowed: you host a session and that friend is online and not in it yet
	virtual bool overlayInvite( const QString & /*friendKey*/ ) { return false; }   // sends that friend your session invitation as a chat message (the invite, never the password)
	virtual QString overlayJoinBlockReason( const QString & /*friendKey*/ ) const { return "Joining is not available here."; }   // "" = allowed
	virtual bool overlayJoin( const QString & /*friendKey*/ ) { return false; }    // asks the GameLink service to join that friend's session (the same request the main window sends)
	// ---- screen sharing (the streamer owns the quality; everybody receives the same stream)
	virtual QList<ShareSource> shareSources() const { return {}; }
	virtual bool startShareSource( const QString & /*sourceId*/, ShareRes /*res*/, int /*fps*/ ) { return false; }   // explicit user choice of a screen or window
	virtual void pauseShare( bool /*paused*/ ) {} virtual bool sharePaused() const { return false; }
	virtual ShareInfo shareInfo() const { return {}; }
	virtual QImage shareFrame( const QString & /*userId*/ ) const { return {}; }   // the latest picture of that person's shared screen (our own: a small local preview); null when none/paused
	virtual void setShareQuality( ShareRes /*res*/, int /*fps*/ ) {}              // while sharing: applied at a keyframe; the maximum is enforced by the backend
	virtual void setShareMaxRes( ShareRes /*max*/ ) {} virtual void setShareCursor( bool /*on*/ ) {}
	virtual ShareRes effectiveShareRes() const { return settings().shareRes; }     // the selection after the cap (what the menus should show as active)
	virtual bool shareAvailable() const { return false; } virtual QString shareUnavailableReason() const { return "Screen sharing is not available in this backend."; }
	virtual bool notificationsSuppressed() const { return false; }                // true while sharing with "hide GameLink notifications" on
	// ---- group picture: one per group room, shared by chat list, chat header and call header (Room::pfp); direct chats use the other person's profile picture
	virtual bool setRoomPicture( const QString & /*roomId*/, const QString & /*imagePath*/ ) { return false; }
	// ---- cache: downloaded attachments only (never your own files, Downloads copies, chat history, identity or settings)
	virtual CacheUsage cacheUsage() const { return {}; }
	virtual void clearCache( bool /*includePartial*/ ) {}                       // runs in the background; the result arrives as cacheCleared
signals:
	void cacheCleared( const gl::social::CacheResult &r ); void cacheChanged();   // cacheChanged: something was evicted (usage numbers and cards need refreshing)
	void overlayDataChanged(); void shareChanged(); void videoFrame( const QString &userId );              // shareChanged: our share started/stopped/paused/changed format; videoFrame: a new picture for that person's tile
	void incomingCall( const QString &roomId, const QString &who );           // somebody started a call in a chat we are in: a prompt, never an open microphone
	void inputLevel( float db ); void audioDevicesChanged();
	void roomsChanged(); void networkChanged();   // networkChanged: members, rooms, messages, coordinator or join requests of the shared network changed
	void messageAdded( const gl::social::Message &m );
	void messageChanged( const gl::social::Message &m );                       // progress, delivery ticks, pause state
	void voiceChanged();
	void typing( const QString &roomId, const QString &who );
	void notice( const QString &text );                                        // something the user should know (a file could not be sent...)
};
}

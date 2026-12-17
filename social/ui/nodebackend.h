// The real backend: ChatBackend over the peer-to-peer Node (social/core) and TcpTransport. Events from the network thread are
// marshalled to the GUI thread with queued signals; transfer progress is coalesced to ~5 updates a second.
#pragma once
#include "../core/chat_listener.h"
#include <QJsonObject>
#include "backend.h"
#include "voiceaudio.h"
#include "shareio.h"
#include "watchcontroller.h"
#include "../core/media/sharesender.h"
#include <QImage>
#include <QMutex>
#include <QThread>
#include <QHash>
#include <QSet>
#include <QTimer>
#include <memory>
#include "../core/node.h"
#include "../core/service_link.h"
#include "../core/tcp_transport.h"
#include <atomic>
#include <thread>
namespace gl { class Identity; }
Q_DECLARE_METATYPE( gl::social::core::StoredMsg )
Q_DECLARE_METATYPE( gl::social::core::CallEvent )
namespace gl::social {
struct NodeBackendOptions {
	QString dataDir; QString listenIp = "127.0.0.1"; int listenPort = 0; QString name;     // listenIp empty = listen only on the session's virtual-LAN address (statusCall)
	std::function<bool( const std::string & )> addressReady;   /* tests only: replaces the check "this IPv4 is really assigned to a local interface" (Linux does not list 127.0.0.2 as an address, Windows does for real adapters); empty = the real check */
	core::ServiceCall serviceCall; QString guiServer; int overlayPollMs = 5000;   // serviceCall: friends/join/status over the service pipe (null = no friends overlay data); guiServer: the GameLink server the friends list is asked from
	core::StatusCall statusCall; int chatPort = core::kChatPort; int pollMs = 2000;        // statusCall: asks the GameLink service who is in the session; null = no discovery (add friends by hand)
};
class NodeBackend : public ChatBackend {
	Q_OBJECT
public:
	explicit NodeBackend( const NodeBackendOptions &o, QObject *parent = nullptr );
	~NodeBackend() override;
	bool ok() const { return ok_; } QString error() const { return err_; }
	QString selfId() const override { return myKey(); }
	QString myKey() const override;
	QString listenAddress() const override { return tr_.Listening() ? QString( "%1:%2" ).arg( boundIp_ ).arg( tr_.Port() ) : QString( "(not in a session)" ); }
	QString sessionState() const { return session_; }
	QString addContact( const QString &keyHex, const QString &address ) override;
	void setPeerAddress( const QString &keyHex, const QString &address );
	QList<Room> rooms() const override;
	QList<Message> messages( const QString &roomId ) const override;
	void sendText( const QString &roomId, const QString &text, const QString &replyToId = {} ) override;
	void sendFile( const QString &roomId, const QString &path ) override;
	void download( const QString &attachmentId ) override;
	void saveToDownloads( const QString &attachmentId ) override;
	void togglePause( const QString &attachmentId ) override;
	void markRead( const QString &roomId ) override;
	Settings settings() const override { return set_; }
	void setSettings( const Settings &s ) override;
	bool resetSettings( const QString &section, QString &err ) override; QString exportPreferences() const override; bool importPreferences( const QString &text, QString &report ) override;
	// voice: real, between PCs (core::Node signalling + media::VoiceEngine over UDP on the virtual LAN). Screen share: see startShare.
	void joinVoice( const QString &roomId ) override;
	void leaveVoice() override;
	QString voiceRoom() const override { return voiceRoom_; }
	QList<VoiceUser> voiceUsers() const override { return voice_; }
	void setMuted( bool m ) override; void setDeafened( bool d ) override; bool muted() const override { return muted_; } bool deafened() const override { return deafened_; } bool sharing() const override { return sharing_; }
	bool voiceAvailable() const override; QString voiceUnavailableReason() const override;
	bool serviceAvailable() const override { return bool( serviceCall_ ); } QString serviceRequest( const QString &r ) override { return serviceCall_ ? QString::fromStdString( serviceCall_( r.toStdString() ) ) : QString(); }
	QList<AudioDeviceInfo> inputDevices() const override { return AudioWorker::inputs(); } QList<AudioDeviceInfo> outputDevices() const override { return AudioWorker::outputs(); } QString activeInputName() const override { return micName_; }
	bool setInputDevice( const QString &id ) override; bool setOutputDevice( const QString &id ) override; void startMicTest() override; void stopMicTest() override; bool micTesting() const override { return micTest_; } float inputLevelDb() const override { return level_; }
	int peerVolume( const QString &id ) const override { return peerVol_.value( id, 100 ); } void setPeerVolume( const QString &id, int pct ) override; void resetPeerVolumes() override;
	bool setRoomPicture( const QString &roomId, const QString &path ) override; QString createGroup( const QString &title, const QStringList &memberKeys ) override;
	CacheUsage cacheUsage() const override; void clearCache( bool includePartial ) override;
	void setOverlayDataWanted( bool wanted ) override { overlayWanted_ = wanted; } QList<OverlayFriend> overlayFriends() const override; QList<OverlayFriend> overlayOfflineFriends() const override; QString overlayInviteBlockReason( const QString &key ) const override; bool overlayInvite( const QString &key ) override; SessionSummary sessionSummary() const override; QList<OverlayPeer> sessionPeers() const override; QString overlayJoinBlockReason( const QString &friendKey ) const override; bool overlayJoin( const QString &friendKey ) override;
	QList<VoiceDiag> voiceDiagnostics() const override; void declineCall( const QString &roomId ) override;
	void startShare( ShareRes res, int fps ) override; void stopShare() override;
	bool shareAvailable() const override; QString shareUnavailableReason() const override; QList<ShareSource> shareSources() const override; bool startShareSource( const QString &id, ShareRes res, int fps ) override;
	void pauseShare( bool paused ) override; bool sharePaused() const override { return sharePaused_; } ShareInfo shareInfo() const override; QImage shareFrame( const QString &userId ) const override;
	void setShareQuality( ShareRes res, int fps ) override; void setShareMaxRes( ShareRes max ) override; void setShareCursor( bool on ) override; ShareRes effectiveShareRes() const override; bool notificationsSuppressed() const override { return sharing_ && set_.shareHideNotifications; }
	void setCaptureForTest( std::function<std::unique_ptr<media::Capturer>()> make, std::function<QList<ShareSource>()> list ) { captureFactory_ = std::move( make ); sourceLister_ = std::move( list ); }   // synthetic frames, no monitor needed
	WatchController *watch() override { return watch_.get(); }
	core::Node &node() { return *node_; }
	QString networkOpenChat( const QString &networkRoomId, QString &err ) override;
	ServerProbe serverProbe( const QString &address ) override; bool serverTrust( const QString &address, const ServerProbe &p, bool oob, bool replace, QString &err ) override;
	bool networkAvailable() const override { return ok_; } NetworkInfo networkInfo() const override; QList<NetMsg> networkMessages( const QString &roomId ) const override;
	bool networkCreate( const QString &name, QString &err ) override; bool networkJoin( const QString &networkId, QString &err ) override; void networkLeave() override;
	bool networkApprove( const QString &key, const QString &role, QString &err ) override; bool networkReject( const QString &key ) override; bool networkRemove( const QString &key, QString &err ) override;
	bool networkSetRole( const QString &key, const QString &role, QString &err ) override; bool networkCreateRoom( const QString &name, const QString &desc, QString &roomId, QString &err ) override; bool networkSend( const QString &roomId, const QString &text, QString &err ) override; void networkMarkRead( const QString &roomId ) override; bool networkSetRoomPicture( const QString &roomId, const QByteArray &image, QString &err ) override;
	void dropConnectionsForTest() { tr_.Stop(); }                                                  // an abrupt network loss: sockets close with no goodbye (tests the privacy stop)
	std::shared_ptr<media::VoiceEngine> voiceEngineForTest() const { return engine_; }          // tests drive synthetic audio through it (no microphone needed)
signals:
	void evOverlay( const QString &friendsJson, const QString &statusJson, bool reachable ); void evOverlayResult( const QString &msg );
	void evShareFormat( int w, int h, int fps ); void evShareLost( const QString &why ); void evVideo( const QString &key ); void evPreview( const QImage &img ); void evKeyReq( const QString &key );
	void evNet();   // from any thread (Node event) -> networkChanged on the GUI thread
	void evWatch( const QString &room, const QString &from, const QString &body ); void evCall( const gl::social::core::CallEvent &e ); void evSpeaking( const QString &key, bool on );
	void evSession( const QString &state, const QString &vip, const QStringList &peers, const QString &adapter, const QString &adapterError ); void evMessage( const gl::social::core::StoredMsg &m ); void evDelivery( const QString &room, const QString &id ); void evTransfer( const QString &id ); void evRooms(); void evProfile( const QString &key );   // from any thread
private slots:
	void onOverlay( const QString &friendsJson, const QString &statusJson, bool reachable );
	void onShareFormat( int w, int h, int fps ); void onShareLost( const QString &why ); void onVideoSignal( const QString &key ); void onPreview( const QImage &img ); void onKeyReq( const QString &key );
	void onCall( const gl::social::core::CallEvent &e ); void onSpeaking( const QString &key, bool on ); void onMicStatus( const QString &name, const QString &problem ); void onSpeakerStatus( const QString &name, const QString &problem );
	void onMessage( const gl::social::core::StoredMsg &m ); void onDelivery( const QString &room, const QString &id ); void onTransfer( const QString &id ); void onRooms(); void onProfile( const QString &key ); void flushTransfers(); void onSession( const QString &state, const QString &vip, const QStringList &peers, const QString &adapter, const QString &adapterError );
private:
	Message convert( const core::StoredMsg &m, const QHash<QString, QString> *previews = nullptr ) const; Attachment attachmentFor( const core::StoredMsg &m ) const; QPixmap pfp( const QString &key ) const; QString nameOf( const QString &key ) const;
	void applyAudioEnhancement(); void loadSettings(); void saveSettings() const; QJsonObject settingsObject() const; void reloadSettingsApplying(); bool settingsReadOnly_ = false; bool isImage( const QString &name ) const;
	NodeBackendOptions opt_; bool ok_ = false; QString err_; Settings set_; QSet<QString> saved_; core::TcpTransport tr_; std::unique_ptr<core::ListenerSupervisor> listener_; bool listenNoticeShown_ = false; void syncListener(); std::unique_ptr<Identity> id_; std::unique_ptr<core::Node> node_; QTimer tick_, flush_;
	QSet<QString> dirty_; mutable QHash<QString, QPixmap> thumbs_, pfps_; mutable QHash<QString, QPair<QString, QPixmap>> roomPix_; mutable QHash<QString, QString> roomPicIds_; /* roomPix_: room -> (manifest id, picture); roomPicIds_: manifest id -> room */ mutable QHash<QString, QPair<QString, QDateTime>> last_; mutable QHash<QString, int> unread_; mutable QHash<QString, QList<QPair<QString, QString>>> attMsgs_;   // manifest id -> (room, message id)
	QString boundIp_, session_; std::thread poll_; std::atomic<bool> stopPoll_{ false };
	void stopShareInternal( const QString &why ); void syncShareFlags(); void sendShareState(); media::ShareConfig shareConfig() const; bool beginCapture( const ShareSource &src, QString &err );
	void rebuildVoice(); void endVoice( const QString &why ); void applyGains(); void startAudio(); void setSubnet( const QString &ip );
	QString voiceRoom_, callIp_, micName_, spkName_; QList<VoiceUser> voice_; bool muted_ = false, deafened_ = false, sharing_ = false, micTest_ = false, mutedBeforeDeaf_ = false; std::atomic<float> level_{ -120.f };
	std::unique_ptr<media::ScreenShareSender> sender_; std::unique_ptr<media::Capturer> capturer_; std::function<std::unique_ptr<media::Capturer>()> captureFactory_; std::function<QList<ShareSource>()> sourceLister_;
	bool sharePaused_ = false; int shareFmtW_ = 0, shareFmtH_ = 0, shareFmtFps_ = 0; ShareSource shareSrc_; QString shareError_; qint64 lastPreviewMs_ = 0; mutable QMutex frameMu_; QHash<QString, QImage> frames_; QSet<QString> frameQueued_; QImage preview_;   // frames_: key -> latest decoded picture
	core::ServiceCall serviceCall_; QString guiServer_; std::atomic<bool> overlayWanted_{ false }, joinBusy_{ false }; std::thread ovPoll_; QList<core::FriendInfo> friends_; core::SessionDetail detail_; bool serviceReachable_ = false;
	std::shared_ptr<media::VoiceEngine> engine_; QThread audioThread_; AudioWorker *worker_ = nullptr; QHash<QString, bool> speaking_; QHash<QString, int> peerVol_; QSet<QString> announced_, dismissed_; std::atomic<uint32_t> subnet16_{ 0 };   // subnet16_: first two octets of the virtual LAN (0 = not in a session): only addresses in it may be named as a media endpoint
	std::unique_ptr<WatchController> watch_;   // declared last, and reset first in the destructor: it says goodbye to the room through node_
};
}

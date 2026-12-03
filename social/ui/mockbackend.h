// Demo backend: fake people, messages, moving transfers and a voice call, so the window can be developed and screenshot-tested
// without any network. The real backend implements the same ChatBackend interface.
#pragma once
#include "backend.h"
#include <QMap>
#include <QTimer>
namespace gl::social {
class MockBackend : public ChatBackend {
	Q_OBJECT
public:
	explicit MockBackend( QObject *parent = nullptr, bool animate = true );
	QString selfId() const override { return "me"; }
	QString myKey() const override { return QString( 64, 'a' ); }
	QString listenAddress() const override { return "127.0.0.1:47640"; }
	QString addContact( const QString &, const QString & ) override { return "maya"; }
	QList<Room> rooms() const override { return rooms_; }
	QList<Message> messages( const QString &roomId ) const override { return msgs_.value( roomId ); }
	void sendText( const QString &roomId, const QString &text, const QString &replyToId = {} ) override;
	void sendFile( const QString &roomId, const QString &path ) override;
	void download( const QString &attachmentId ) override;
	void saveToDownloads( const QString &attachmentId ) override;
	void togglePause( const QString &attachmentId ) override;
	void markRead( const QString &roomId ) override;
	Settings settings() const override { return set_; }
	void setSettings( const Settings &s ) override { set_ = s; emit roomsChanged(); }
	void joinVoice( const QString &roomId ) override;
	void leaveVoice() override;
	QString voiceRoom() const override { return voiceRoom_; }
	QList<VoiceUser> voiceUsers() const override { return voice_; }
	void setMuted( bool m ) override;
	void setDeafened( bool d ) override;
	bool muted() const override { return muted_; }
	bool deafened() const override { return deafened_; }
	bool sharing() const override { return sharing_; }
	void startShare( ShareRes res, int fps ) override;
	void stopShare() override;
	ShareRes shareRes() const { return shareRes_; }
	void setDemoShare( bool on ) { demoShare_ = on; }   // screenshots: does Sam share his screen when the call starts
private:
	void tick();
	Message *find( const QString &attId, int *roomIdx = nullptr );
	QPixmap fakePhoto( const QString &label, const QColor &a, const QColor &b, int w = 480, int h = 300 ) const;
	QPixmap fakePfp( const QColor &a, const QColor &b ) const;
	QPixmap fakeScreen( int w, int h ) const;
	QList<Room> rooms_; QMap<QString, QList<Message>> msgs_; Settings set_; QTimer timer_; int next_ = 1, tickN_ = 0;
	QString voiceRoom_; QList<VoiceUser> voice_; bool muted_ = false, deafened_ = false, sharing_ = false, demoShare_ = true; ShareRes shareRes_ = ShareRes::P720;
};
}

// The chat window: chat list (left) + conversation (Telegram style) + call screen (Discord style) + settings.
// Runs standalone today; the Win32 "Chat" tab embeds this window (see docs/SOCIAL-TAB.md).
#pragma once
#include "backend.h"
#include "overlays.h"
#include "chatlist.h"
#include "composer.h"
#include "messageview.h"
#include "voiceview.h"
#include <QLineEdit>
#include <QLabel>
#include <QPushButton>
#include <QMainWindow>
#include <QSplitter>
namespace gl::social {
class ChatHeader; class Notifier; class WatchPanel; class NetworkDialog; class NetViewBridge;
class MainWindow : public QMainWindow {
	Q_OBJECT
public:
	explicit MainWindow( ChatBackend *b, QWidget *parent = nullptr );
	void selectRoom( const QString &id );
	void showSettings();
	VoiceView *voiceView() { return voice_; }
	MessageView *messageView() { return msgs_; }
	void setChatPanelShown( bool on );
	void showIncomingCall( const QString &roomId, const QString &who );   // a prompt with Join / Decline; nothing is opened until the user accepts
	Room headerRoom() const;   // what the chat header is showing (tests compare its picture with the list and the call screen)
	VoiceView *voiceViewPtr() { return voice_; }
	void newGroup(); void fullscreenView( bool on ); bool callRoomShown() const { return !b_->voiceRoom().isEmpty() && b_->voiceRoom() == cur_; } bool leftPanelVisible() const { return left_ && !left_->isHidden(); } QSplitter *splitterPtr() { return split_; }   // pick a name and 2+ people from your chats
	bool incomingCallVisible() const { return ringBar_ && ringBar_->isVisible(); }
	QWidget *ringBar() { return ringBar_; }
	QString currentRoom() const { return cur_; }
	WatchPanel *watchPanel() { return watchPanel_; }
	RoomTree *roomTree() { return list_; }
private:
	Notifier *notifier_ = nullptr; WatchPanel *watchPanel_ = nullptr; NetworkDialog *netDlg_ = nullptr; NetViewBridge *netBridge_ = nullptr; int lastNetReqs_ = 0; void showNetwork(); void updateWatchHeader();
	void addFriend(); void onAttachment( const QString &attId, bool save ); void sendFiles( const QStringList &paths ); void updateCallLayout(); const Room *current() const;
	ChatBackend *b_; RoomModel *rooms_; RoomTree *list_; OverlayManager *overlays_ = nullptr; QWidget *left_ = nullptr, *sep_ = nullptr; QList<int> savedSizes_; QWidget *ringBar_ = nullptr; QLabel *ringLbl_ = nullptr; QString ringRoom_; QLineEdit *search_; MessageView *msgs_; Composer *composer_; VoiceView *voice_; ChatHeader *header_; QWidget *chatPane_, *empty_; QSplitter *split_; QString cur_; bool chatShown_ = false;
};
}

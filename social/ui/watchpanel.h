// The "Watch together" strip of a chat: an invitation card, a start card, or the running session (who is ready, what everyone is playing, the
// shared playlist, the room chat, and the player controls). It sits between the chat header and the messages, so the conversation stays open
// while you watch. All logic is in WatchController; this only draws it and forwards clicks.
#pragma once
#include "watchcontroller.h"
#include <QFrame>
class QLabel; class QPushButton; class QListWidget; class QPlainTextEdit; class QLineEdit; class QStackedWidget; class QComboBox; class QTimer;
namespace gl::social {
class WatchPanel : public QFrame {
	Q_OBJECT
public:
	WatchPanel( WatchController *c, QWidget *parent = nullptr );
	void setRoom( const QString &roomId, const QString &title ); void showStartCard();       // the header button: start card, or just reveal the running session
	bool shown() const { return !isHidden(); } int mode() const { return page_; }            // 0 none, 1 invitation, 2 start card, 3 running (tests)
	QString statusText() const; QStringList userLines() const; QStringList logLines() const;
	QPushButton *playButton() { return play_; } QPushButton *readyButton() { return ready_; } QPushButton *joinButton() { return join_; } QPushButton *startButton() { return start_; } QPushButton *leaveButton() { return leave_; } QLineEdit *chatInput() { return input_; }
	QListWidget *playlistList() { return playlist_; } QListWidget *userList() { return users_; } QPushButton *playlistToggle() { return plToggle_; }
public slots:
	void refresh();
signals:
	void layoutChanged();
private:
	void build(); void setPage( int p ); void playerMenu(); void addLog( const QString &user, const QString &text ); void pickAndOpen(); void chooseMedia();
	WatchController *c_; QString room_, title_; int page_ = 0; bool startRequested_ = false; QStackedWidget *stack_ = nullptr; QTimer *tick_ = nullptr;
	QLabel *inviteText_ = nullptr, *startText_ = nullptr, *head_ = nullptr, *now_ = nullptr, *hint_ = nullptr; QPushButton *join_ = nullptr, *dismiss_ = nullptr, *start_ = nullptr, *cancel_ = nullptr, *play_ = nullptr, *ready_ = nullptr, *open_ = nullptr, *player_ = nullptr, *plToggle_ = nullptr, *leave_ = nullptr;
	QComboBox *startPlayers_ = nullptr; QListWidget *users_ = nullptr, *playlist_ = nullptr; QWidget *plBox_ = nullptr; QPlainTextEdit *log_ = nullptr; QLineEdit *input_ = nullptr;
};
}

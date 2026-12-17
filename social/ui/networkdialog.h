// The shared network window: create / join a network, members and their roles, who coordinates right now, rooms and their chat, join requests, and plain
// diagnostics. Everything shown lives in the log every participating PC keeps, so the window looks the same on any PC and keeps working when another PC is off.
// Draws backend data and forwards clicks; the rules (who may do what) are enforced by the log, the buttons only reflect them.
#pragma once
#include "backend.h"
#include <QDialog>
class QCheckBox; class QLabel; class QLineEdit; class QListWidget; class QPlainTextEdit; class QPushButton; class QStackedWidget; class QTreeWidget; class QTimer;
namespace gl::social {
class NetworkDialog : public QDialog {
	Q_OBJECT
public:
	NetworkDialog( ChatBackend *b, QWidget *parent = nullptr );
	// for tests
	QStackedWidget *stack() { return stack_; } QTreeWidget *members() { return members_; } QListWidget *rooms() { return rooms_; } QListWidget *requests() { return reqs_; } QPlainTextEdit *diagnostics() { return diag_; } QPlainTextEdit *chat() { return chat_; }
	QLineEdit *createName() { return createName_; } QLineEdit *joinId() { return joinId_; } QPushButton *createButton() { return create_; } QPushButton *joinButton() { return join_; } QPushButton *approveMember() { return approve_; } QPushButton *approveAdmin() { return approveAdmin_; }
	QPushButton *rejectButton() { return reject_; } QPushButton *newRoomButton() { return newRoom_; } QPushButton *pictureButton() { return pic_; } QPushButton *removePictureButton() { return picRemove_; } QPushButton *openChatButton() { return openChat_; } QPushButton *removeButton() { return remove_; } QPushButton *adminButton() { return makeAdmin_; } QPushButton *transferButton() { return transfer_; } QLineEdit *input() { return input_; } QLabel *status() { return status_; }
	QLineEdit *serverAddress() { return srvAddr_; } QPushButton *serverCheck() { return srvCheck_; } QPushButton *serverTrust() { return srvTrust_; } QPushButton *serverReplace() { return srvReplace_; } QLabel *serverResult() { return srvResult_; } QCheckBox *serverVerified() { return srvVerified_; }
signals:
	void openChatRequested( const QString &roomId );   // the chat group that belongs to a network room (calls, screen sharing, files)
public slots:
	void refresh();
private:
	void build(); void send(); void selectedMember( QString &key, QString &role ) const; QString currentRoom() const; void showError( const QString &e );
	ChatBackend *b_; QStackedWidget *stack_ = nullptr; QLabel *status_ = nullptr, *head_ = nullptr, *hint_ = nullptr; QLineEdit *createName_ = nullptr, *joinId_ = nullptr, *input_ = nullptr; QPushButton *create_ = nullptr, *join_ = nullptr, *leave_ = nullptr, *copyId_ = nullptr, *newRoom_ = nullptr, *openChat_ = nullptr, *pic_ = nullptr, *picRemove_ = nullptr;
	QPushButton *approve_ = nullptr, *approveAdmin_ = nullptr, *reject_ = nullptr, *remove_ = nullptr, *makeAdmin_ = nullptr, *makeMember_ = nullptr, *transfer_ = nullptr, *cancelJoin_ = nullptr; QTreeWidget *members_ = nullptr; QListWidget *rooms_ = nullptr, *reqs_ = nullptr;
	QLineEdit *srvAddr_ = nullptr; QPushButton *srvCheck_ = nullptr, *srvTrust_ = nullptr, *srvReplace_ = nullptr; QLabel *srvResult_ = nullptr; QCheckBox *srvVerified_ = nullptr; ServerProbe probe_; void checkServer(); void trustServer( bool replace ); void showProbe(); void pickPicture();
	QPlainTextEdit *chat_ = nullptr, *diag_ = nullptr; QTimer *tick_ = nullptr; QString room_; NetworkInfo last_; bool refreshing_ = false;   // refresh() rebuilds the lists, which fires selection signals: no re-entry
};
}

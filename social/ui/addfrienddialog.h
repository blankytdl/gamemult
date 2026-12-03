// "Add a friend": shows your own ID and address (to give to a friend) and takes theirs. Until the GameLink service lists who is on the
// virtual LAN automatically, this is how two people find each other.
#pragma once
#include <QDialog>
class QLineEdit;
namespace gl::social {
class AddFriendDialog : public QDialog {
	Q_OBJECT
public:
	AddFriendDialog( const QString &myKey, const QString &myAddress, QWidget *parent = nullptr );
	QString key() const; QString address() const;
private:
	QLineEdit *key_, *addr_;
};
}

// Settings pages that talk to the GameLink service (WIP13): Servers (endpoint manager), Network check (troubleshooting wizard), Compatibility (Goldberg game folders).
// Every service call runs on a worker thread; the answer is delivered back on the GUI thread. Not compiled or run when this was written (no Qt in that session).
#pragma once
#include "backend.h"
#include <QWidget>
#include <functional>
class QListWidget; class QPlainTextEdit; class QLineEdit; class QLabel; class QPushButton; class QCheckBox;
namespace gl::social {
class EndpointsPage : public QWidget {
	Q_OBJECT
public:
	EndpointsPage( ChatBackend *b, QWidget *parent = nullptr );
private:
	void refresh(); void addOrEdit( bool edit ); void removeSelected(); void checkAll(); void pinSelected(); void secretSelected(); QString selectedId() const;
	ChatBackend *b_; QListWidget *list_; QLabel *info_;
};
class NetCheckPage : public QWidget {
	Q_OBJECT
public:
	NetCheckPage( ChatBackend *b, QWidget *parent = nullptr );
private:
	void run(); void fixSelected(); void undoRepair(); void copyReport(); ChatBackend *b_; QListWidget *res_; QLabel *info_; QPushButton *fix_, *undo_; QCheckBox *redact_;
};
class CompatPage : public QWidget {
	Q_OBJECT
public:
	CompatPage( ChatBackend *b, QWidget *parent = nullptr );
private:
	void call( const QString &cmd, const QString &extra, const QString &title ); QString dir() const; ChatBackend *b_; QLineEdit *dir_; QPlainTextEdit *out_;
};
}

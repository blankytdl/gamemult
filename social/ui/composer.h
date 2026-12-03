// Telegram-style input bar: attach, growing text box (Enter sends, Shift+Enter = new line), emoji, send; reply preview above it.
#pragma once
#include "widgets.h"
#include <QPlainTextEdit>
#include <QWidget>
namespace gl::social {
class Composer : public QWidget {
	Q_OBJECT
public:
	explicit Composer( QWidget *parent = nullptr );
	void setReply( const QString &msgId, const QString &preview );
	void clearReply();
	void focusInput() { edit_->setFocus(); }
	QString replyId() const { return replyId_; }
signals:
	void sendText( const QString &text, const QString &replyToId );
	void attachRequested();
protected:
	bool eventFilter( QObject *o, QEvent *e ) override; void paintEvent( QPaintEvent * ) override; void resizeEvent( QResizeEvent * ) override;
private:
	void submit(); void grow();
	QPlainTextEdit *edit_; IconButton *attach_, *emoji_, *send_, *closeReply_; QString replyId_, replyPreview_;
};
}

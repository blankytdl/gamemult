// Telegram-style message list: bubbles with name colours, reply quotes, image previews, file cards with a progress ring and
// pause / resume / download buttons, ticks, date separators, avatars in groups. Painted by one delegate (layout shared with sizeHint).
#pragma once
#include "backend.h"
#include <QAbstractListModel>
#include <QHash>
#include <QListView>
#include <QStyledItemDelegate>
namespace gl::social {
struct MsgItem { bool sep = false; QString sepText; QPixmap pfp; Message m; bool showName = false, showAvatar = false, group = false, tight = false; };
class MessageModel : public QAbstractListModel {
	Q_OBJECT
public:
	explicit MessageModel( ChatBackend *b, QObject *p = nullptr ) : QAbstractListModel( p ), b_( b ) {}
	int rowCount( const QModelIndex & = {} ) const override { return items_.size(); }
	QVariant data( const QModelIndex &i, int role ) const override { return role == Qt::UserRole && i.isValid() ? QVariant::fromValue( items_[i.row()] ) : QVariant(); }
	void setRoom( const Room &r );
	void changed( const Message &m );
	const MsgItem &item( int row ) const { return items_[row]; }
	QString roomId() const { return room_.id; }
private:
	void rebuild(); ChatBackend *b_; Room room_; QList<MsgItem> items_;
};
class MessageDelegate : public QStyledItemDelegate {
public:
	using QStyledItemDelegate::QStyledItemDelegate;
	void paint( QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &i ) const override;
	QSize sizeHint( const QStyleOptionViewItem &o, const QModelIndex &i ) const override;
	struct Hit { QString attId; bool save = false; };
	Hit hitTest( const QPoint &viewportPos ) const;
private:
	struct Lay { QRect bubble, name, reply, att, btn, save, text, foot, avatar; int h = 0; bool footOverImage = false; };
	Lay layout( const MsgItem &it, int width ) const;
	mutable QHash<QString, QRect> btn_, save_;   // viewport rectangles of the buttons painted last
};
class MessageView : public QListView {
	Q_OBJECT
public:
	explicit MessageView( ChatBackend *b, QWidget *parent = nullptr );
	void setRoom( const Room &r );
	void messageAdded( const Message &m );
	void messageChanged( const Message &m ) { model_->changed( m ); }
signals:
	void attachmentClicked( const QString &attId, bool save );
	void replyRequested( const QString &msgId, const QString &preview );
	void filesDropped( const QStringList &paths );
protected:
	void mouseReleaseEvent( QMouseEvent *e ) override; void mouseMoveEvent( QMouseEvent *e ) override; void mouseDoubleClickEvent( QMouseEvent *e ) override; void contextMenuEvent( QContextMenuEvent *e ) override;
	void resizeEvent( QResizeEvent *e ) override; void dragEnterEvent( QDragEnterEvent *e ) override; void dragMoveEvent( QDragMoveEvent *e ) override; void dropEvent( QDropEvent *e ) override;
private:
	MessageModel *model_; MessageDelegate *del_; ChatBackend *b_;
};
}
Q_DECLARE_METATYPE( gl::social::MsgItem )

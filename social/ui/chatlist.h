// Telegram-style chat list: avatar, title, last message, time, unread badge, online dot, "call in progress" marker.
#pragma once
#include "backend.h"
#include <QAbstractItemModel>
#include <QMouseEvent>
#include <QTreeView>
#include <QStyledItemDelegate>
namespace gl::social {
// A real two-level tree: every chat room is a top-level row; while that room has a voice call, ONE child row ("In voice") sits directly under
// it. The child is the same room (same id, members, picture): selecting it selects the parent room. No separate voice hierarchy exists.
class RoomModel : public QAbstractItemModel {
	Q_OBJECT
public:
	explicit RoomModel( ChatBackend *b, QObject *p = nullptr ) : QAbstractItemModel( p ), b_( b ) { refresh(); }
	static constexpr int kVoiceRole = Qt::UserRole + 1;
	QModelIndex index( int row, int col, const QModelIndex &parent = {} ) const override {
		if ( col != 0 || row < 0 ) return {}; if ( !parent.isValid() ) return row < rooms_.size() ? createIndex( row, 0, quintptr( 0 ) ) : QModelIndex();
		if ( parent.internalId() != 0 || parent.row() >= rooms_.size() ) return {}; return row == 0 && rooms_[parent.row()].voiceActive ? createIndex( 0, 0, quintptr( parent.row() + 1 ) ) : QModelIndex();
	}
	QModelIndex parent( const QModelIndex &i ) const override { if ( !i.isValid() || i.internalId() == 0 ) return {}; return createIndex( int( i.internalId() ) - 1, 0, quintptr( 0 ) ); }
	int rowCount( const QModelIndex &p = {} ) const override { if ( !p.isValid() ) return rooms_.size(); if ( p.internalId() != 0 || p.row() >= rooms_.size() ) return 0; return rooms_[p.row()].voiceActive ? 1 : 0; }
	int columnCount( const QModelIndex & = {} ) const override { return 1; }
	QVariant data( const QModelIndex &i, int role ) const override { if ( !i.isValid() ) return {}; if ( role == Qt::UserRole ) return QVariant::fromValue( roomOf( i ) ); if ( role == kVoiceRole ) return isVoice( i ); return {}; }
	Qt::ItemFlags flags( const QModelIndex &i ) const override { return i.isValid() ? Qt::ItemIsEnabled | Qt::ItemIsSelectable : Qt::NoItemFlags; }
	static bool isVoice( const QModelIndex &i ) { return i.isValid() && i.internalId() != 0; }
	const Room &roomOf( const QModelIndex &i ) const { return rooms_[isVoice( i ) ? int( i.internalId() ) - 1 : i.row()]; }
	void setFilter( const QString &f ) { filter_ = f; refresh(); }
	const Room &at( int row ) const { return rooms_[row]; }
	int rowOf( const QString &id ) const { for ( int i = 0; i < rooms_.size(); i++ ) if ( rooms_[i].id == id ) return i; return -1; }
	void refresh() { beginResetModel(); rooms_.clear(); for ( auto &r : b_->rooms() ) if ( filter_.isEmpty() || r.title.contains( filter_, Qt::CaseInsensitive ) ) rooms_.append( r ); std::stable_sort( rooms_.begin(), rooms_.end(), []( const Room &a, const Room &b ) { return a.lastTime > b.lastTime; } ); endResetModel(); }
private:
	ChatBackend *b_; QList<Room> rooms_; QString filter_;
};
class RoomDelegate : public QStyledItemDelegate {
public:
	using QStyledItemDelegate::QStyledItemDelegate;
	void paint( QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &i ) const override;
	QSize sizeHint( const QStyleOptionViewItem &, const QModelIndex &i ) const override { return QSize( 100, i.data( RoomModel::kVoiceRole ).toBool() ? 46 : 68 ); }
	static QRect JoinPill( const QRect &rowRect ) { return QRect( rowRect.right() - 12 - 54, rowRect.top() + 11, 54, 24 ); }
};
// the tree view: a click on the "Join" pill of a voice row asks to join; the rows are always expanded under their room
class RoomTree : public QTreeView {
	Q_OBJECT
public:
	explicit RoomTree( QWidget *p = nullptr ) : QTreeView( p ) { setHeaderHidden( true ); setRootIsDecorated( false ); setIndentation( 0 ); setExpandsOnDoubleClick( false ); setUniformRowHeights( false ); }
signals:
	void joinRequested( const QString &roomId );
protected:
	void mouseReleaseEvent( QMouseEvent *e ) override { QModelIndex i = indexAt( e->pos() ); if ( RoomModel::isVoice( i ) ) { Room r = i.data( Qt::UserRole ).value<Room>(); if ( !r.voiceJoined && RoomDelegate::JoinPill( visualRect( i ) ).contains( e->pos() ) ) { emit joinRequested( r.id ); return; } } QTreeView::mouseReleaseEvent( e ); }
};
QString ShortTime( const QDateTime &t );
}
Q_DECLARE_METATYPE( gl::social::Room )

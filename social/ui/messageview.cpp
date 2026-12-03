#include "messageview.h"
#include "chatlist.h"
#include "paint.h"
#include "theme.h"
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QUrl>
namespace gl::social {
static QString DayLabel( const QDate &d ) { QDate t = QDate::currentDate(); if ( d == t ) return "Today"; if ( d == t.addDays( -1 ) ) return "Yesterday"; return d.toString( d.year() == t.year() ? "MMMM d" : "MMMM d, yyyy" ); }
void MessageModel::setRoom( const Room &r ) { room_ = r; rebuild(); }
void MessageModel::rebuild() {
	beginResetModel(); items_.clear(); QList<Message> ms = b_->messages( room_.id ); QDate lastDay;
	for ( int i = 0; i < ms.size(); i++ ) {
		const Message &m = ms[i];
		if ( m.time.date() != lastDay ) { lastDay = m.time.date(); MsgItem s; s.sep = true; s.sepText = DayLabel( lastDay ); items_.append( s ); }
		MsgItem it; it.m = m; it.group = room_.group; bool prevSame = i > 0 && ms[i - 1].senderId == m.senderId && ms[i - 1].time.date() == m.time.date() && ms[i - 1].time.secsTo( m.time ) < 300;
		bool nextSame = i + 1 < ms.size() && ms[i + 1].senderId == m.senderId && ms[i + 1].time.date() == m.time.date() && m.time.secsTo( ms[i + 1].time ) < 300;
		for ( auto &mb : room_.members ) if ( mb.id == m.senderId ) it.pfp = mb.pfp;
		it.tight = prevSame; it.showName = room_.group && !m.outgoing && !prevSame; it.showAvatar = room_.group && !m.outgoing && !nextSame; items_.append( it );
	}
	endResetModel();
}
void MessageModel::changed( const Message &m ) { for ( int i = 0; i < items_.size(); i++ ) if ( !items_[i].sep && items_[i].m.id == m.id ) { items_[i].m = m; emit dataChanged( index( i ), index( i ) ); return; } }

static QString StatusLine( const Attachment &a, const QString &peer ) {
	int pct = a.size ? int( a.done * 100 / a.size ) : 0;
	if ( a.queued && a.incoming && a.state != XferState::Done ) return "Waiting in line · " + HumanSize( a.done ) + " / " + HumanSize( a.size );
	switch ( a.state ) {
	case XferState::Idle: return HumanSize( a.size ) + " · tap to download";
	case XferState::Active: { QString s = a.incoming ? QString::number( pct ) + "% · " + HumanSize( a.done ) + " / " + HumanSize( a.size ) : "Sending " + QString::number( pct ) + "% · " + HumanSize( a.size );
		if ( a.speedKBps > 0 ) s += " · " + QString::number( a.speedKBps / 1024.0, 'f', 1 ) + " MB/s"; if ( a.incoming && a.sources > 0 ) s += " · " + QString::number( a.sources ) + ( a.sources == 1 ? " peer" : " peers" ); return s; }
	case XferState::Paused: return a.incoming ? "Paused · " + HumanSize( a.done ) + " / " + HumanSize( a.size ) : QString( "Upload paused · nobody can download it" );
	case XferState::PeerPaused: return ( peer.isEmpty() ? QString( "The sender" ) : peer.section( ' ', 0, 0 ) ) + " paused sending · " + HumanSize( a.done ) + " / " + HumanSize( a.size );
	case XferState::WaitingForPeer: return "Waiting for " + ( peer.isEmpty() ? QString( "the other person" ) : peer.section( ' ', 0, 0 ) ) + " to be online · " + HumanSize( a.done ) + " / " + HumanSize( a.size );
	case XferState::Done: return HumanSize( a.size ) + ( a.incoming ? ( a.saved ? " · saved to your downloads" : " · in cache" ) : " · sent" );
	}
	return {};
}
MessageDelegate::Lay MessageDelegate::layout( const MsgItem &it, int W ) const {
	Lay L; if ( it.sep ) { L.h = 38; return L; }
	const Message &m = it.m; const int pad = 11, gap = 4, margin = 14, avatarSpace = it.group && !m.outgoing ? 42 : 0;
	int maxBubble = qMin( 520, int( ( W - 2 * margin - avatarSpace ) * 0.80 ) ), maxC = maxBubble - 2 * pad; QFontMetrics fm( theme::font( 15 ) ), fmb( theme::font( 14, true ) ), fmt( theme::font( 12 ) ), fms( theme::font( 13 ) );
	int y = it.tight ? 3 : 10, cw = 0, top = y; y += 7;
	if ( it.showName ) { int w = fmb.horizontalAdvance( m.senderName ); L.name = QRect( pad, y, w, 18 ); cw = qMax( cw, w ); y += 20; }
	if ( !m.replyToText.isEmpty() ) { int w = qMin( maxC, qMax( 150, fms.horizontalAdvance( m.replyToText ) + 14 ) ); L.reply = QRect( pad, y, w, 36 ); cw = qMax( cw, w ); y += 36 + gap; }
	bool imageAtt = false;
	if ( m.att ) {
		const Attachment &a = *m.att;
		if ( a.image && !a.thumb.isNull() ) { int w = qMin( maxC, 340 ); int h = qMin( 320, w * a.thumb.height() / qMax( 1, a.thumb.width() ) ); L.att = QRect( pad, y, w, h ); imageAtt = true; L.btn = QRect( L.att.center().x() - 24, L.att.center().y() - 24, 48, 48 ); y += h + gap; cw = qMax( cw, w ); }
		else { int w = qMin( maxC, 340 ); L.att = QRect( pad, y, w, 58 ); L.btn = QRect( pad, y + 7, 44, 44 ); if ( a.state == XferState::Done && a.incoming && !a.saved ) L.save = QRect( L.att.right() - 30, y + 15, 28, 28 ); y += 58 + gap; cw = qMax( cw, w ); }
	}
	QString time = m.time.toString( "HH:mm" ); int footW = fmt.horizontalAdvance( time ) + ( m.outgoing ? 22 : 2 ), textW = 0, textH = 0;
	if ( !m.text.isEmpty() ) {
		int wrapW = m.att ? qMin( maxC, qMax( cw, 160 ) ) : maxC; QRect tr = fm.boundingRect( QRect( 0, 0, wrapW, 100000 ), Qt::TextWordWrap | Qt::AlignLeft, m.text ); textW = tr.width(); textH = tr.height();
		bool inl = !m.att && textH < fm.lineSpacing() * 1.6 && textW + 10 + footW <= maxC; L.text = QRect( pad, y, textW, textH ); cw = qMax( cw, textW );
		if ( inl ) { cw = qMax( cw, textW + 10 + footW ); L.foot = QRect( pad + cw - footW, y + textH - 14, footW, 14 ); y += textH; }
		else { y += textH + 2; L.foot = QRect( 0, y, footW, 14 ); y += 15; }
	} else if ( imageAtt ) { L.footOverImage = true; L.foot = QRect( L.att.right() - footW - 8, L.att.bottom() - 22, footW, 16 ); y -= gap; }
	else { L.foot = QRect( 0, y, footW, 14 ); y += 15; }
	if ( !L.footOverImage && L.foot.x() == 0 ) { cw = qMax( cw, footW ); }
	int bw = cw + 2 * pad, bh = y + ( L.footOverImage ? 7 : 6 ) - top; if ( imageAtt && m.text.isEmpty() ) { bw = L.att.width() + 2 * pad; }
	int bx = m.outgoing ? W - margin - bw : margin + avatarSpace; L.bubble = QRect( bx, top, bw, bh - 0 );
	auto off = [&]( QRect &r ) { if ( !r.isNull() ) r.translate( bx, 0 ); };
	for ( QRect *r : { &L.name, &L.reply, &L.att, &L.btn, &L.save, &L.text } ) off( *r );
	if ( L.foot.x() == 0 ) L.foot.moveLeft( bx + bw - pad - L.foot.width() ); else L.foot.translate( bx, 0 );
	if ( avatarSpace ) L.avatar = QRect( margin, L.bubble.bottom() - 33, 34, 34 );
	L.h = top + bh + 1; return L;
}
QSize MessageDelegate::sizeHint( const QStyleOptionViewItem &o, const QModelIndex &i ) const { return QSize( o.rect.width(), layout( i.data( Qt::UserRole ).value<MsgItem>(), o.widget ? o.widget->width() - 2 : 400 ).h ); }
static QPainterPath Bubble( const QRectF &r, double tl, double tr, double br, double bl ) {
	QPainterPath p; p.moveTo( r.left() + tl, r.top() ); p.lineTo( r.right() - tr, r.top() ); p.arcTo( QRectF( r.right() - 2 * tr, r.top(), 2 * tr, 2 * tr ), 90, -90 ); p.lineTo( r.right(), r.bottom() - br ); p.arcTo( QRectF( r.right() - 2 * br, r.bottom() - 2 * br, 2 * br, 2 * br ), 0, -90 );
	p.lineTo( r.left() + bl, r.bottom() ); p.arcTo( QRectF( r.left(), r.bottom() - 2 * bl, 2 * bl, 2 * bl ), 270, -90 ); p.lineTo( r.left(), r.top() + tl ); p.arcTo( QRectF( r.left(), r.top(), 2 * tl, 2 * tl ), 180, -90 ); p.closeSubpath(); return p;
}
void MessageDelegate::paint( QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &idx ) const {
	MsgItem it = idx.data( Qt::UserRole ).value<MsgItem>(); Lay L = layout( it, o.widget ? o.widget->width() - 2 : 400 ); p->save(); p->setRenderHint( QPainter::Antialiasing ); p->setRenderHint( QPainter::SmoothPixmapTransform ); p->translate( o.rect.topLeft() );
	if ( it.sep ) { p->setFont( theme::font( 13, true ) ); int w = p->fontMetrics().horizontalAdvance( it.sepText ) + 22; QRectF r( ( o.rect.width() - w ) / 2.0, 8, w, 24 ); p->setPen( Qt::NoPen ); p->setBrush( QColor( 0x18, 0x25, 0x33, 220 ) ); p->drawRoundedRect( r, 12, 12 ); p->setPen( QColor( 0xc5, 0xd6, 0xe6 ) ); p->drawText( r, Qt::AlignCenter, it.sepText ); p->restore(); return; }
	const Message &m = it.m; QColor fill = m.outgoing ? theme::bubbleOut : theme::bubbleIn; bool lastInRun = !it.tight || true; Q_UNUSED( lastInRun );
	QPainterPath bp = m.outgoing ? Bubble( L.bubble, 14, 14, it.showAvatar || !it.group ? 4 : 14, 14 ) : Bubble( L.bubble, 14, 14, 14, it.showAvatar || !it.group ? 4 : 14 ); p->fillPath( bp, fill );
	if ( !L.avatar.isNull() && it.showAvatar ) { DrawAvatar( *p, L.avatar, m.senderId, m.senderName, it.pfp ); }
	QColor sub = m.outgoing ? QColor( 0xbf, 0xd9, 0xf2 ) : theme::dim;
	if ( !L.name.isNull() ) { p->setFont( theme::font( 14, true ) ); p->setPen( theme::nameColor( m.senderId ) ); p->drawText( L.name, Qt::AlignLeft | Qt::AlignVCenter, m.senderName ); }
	if ( !L.reply.isNull() ) {
		QColor ac = m.outgoing ? QColor( 0xcf, 0xe6, 0xff ) : theme::accent; p->setPen( Qt::NoPen ); p->setBrush( QColor( ac.red(), ac.green(), ac.blue(), 38 ) ); p->drawRoundedRect( L.reply, 6, 6 ); p->setBrush( ac ); p->drawRoundedRect( QRect( L.reply.left(), L.reply.top(), 3, L.reply.height() ), 1.5, 1.5 );
		QString who = m.replyToText.section( ": ", 0, 0 ), what = m.replyToText.contains( ": " ) ? m.replyToText.section( ": ", 1 ) : m.replyToText; if ( !m.replyToText.contains( ": " ) ) who.clear();
		p->setFont( theme::font( 13, true ) ); p->setPen( ac ); p->drawText( QRect( L.reply.left() + 10, L.reply.top() + 3, L.reply.width() - 14, 15 ), Qt::AlignVCenter, who.isEmpty() ? "Reply" : who );
		p->setFont( theme::font( 13 ) ); p->setPen( theme::text ); p->drawText( QRect( L.reply.left() + 10, L.reply.top() + 18, L.reply.width() - 14, 15 ), Qt::AlignVCenter, p->fontMetrics().elidedText( what, Qt::ElideRight, L.reply.width() - 14 ) );
	}
	if ( m.att ) {
		const Attachment &a = *m.att; double frac = a.size ? double( a.done ) / a.size : 0; bool moving = a.state == XferState::Active, paused = a.state == XferState::Paused || a.state == XferState::PeerPaused, wait = a.state == XferState::WaitingForPeer;
		auto vp = [&]( const QRect &r ) { return r.translated( o.rect.topLeft() ); };
		if ( a.image && !a.thumb.isNull() ) {
			QPainterPath clip; clip.addRoundedRect( L.att, 10, 10 ); p->save(); p->setClipPath( clip ); p->drawPixmap( L.att, a.thumb.scaled( L.att.size() * p->device()->devicePixelRatioF(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation ) );
			if ( a.state != XferState::Done ) { p->fillRect( L.att, QColor( 0, 0, 0, 120 ) ); } p->restore();
			if ( a.state != XferState::Done ) { p->setPen( Qt::NoPen ); p->setBrush( QColor( 0, 0, 0, 150 ) ); p->drawEllipse( L.btn ); DrawIcon( *p, moving ? Icon::Pause : a.state == XferState::Idle ? Icon::Download : Icon::Play, QRectF( L.btn ).adjusted( 12, 12, -12, -12 ), Qt::white ); if ( moving || paused ) { p->setBrush( Qt::NoBrush ); p->setPen( QPen( Qt::white, 3, Qt::SolidLine, Qt::RoundCap ) ); p->drawArc( QRectF( L.btn ).adjusted( 3, 3, -3, -3 ), 90 * 16, int( -frac * 360 * 16 ) ); } btn_[a.id] = vp( L.btn ); }
		} else {
			p->setPen( Qt::NoPen ); p->setBrush( m.outgoing ? QColor( 255, 255, 255, 40 ) : theme::accent ); p->drawEllipse( L.btn );
			Icon ic = a.state == XferState::Done ? Icon::File : a.state == XferState::Idle ? Icon::Download : moving ? Icon::Pause : Icon::Play; if ( wait || a.state == XferState::PeerPaused ) ic = Icon::Pause;   // PeerPaused: only the sender can resume
			DrawIcon( *p, ic, QRectF( L.btn ).adjusted( 11, 11, -11, -11 ), Qt::white );
			if ( moving || paused || wait ) { p->setBrush( Qt::NoBrush ); p->setPen( QPen( QColor( 255, 255, 255, 60 ), 3 ) ); p->drawEllipse( QRectF( L.btn ).adjusted( 2, 2, -2, -2 ) ); p->setPen( QPen( Qt::white, 3, Qt::SolidLine, Qt::RoundCap ) ); p->drawArc( QRectF( L.btn ).adjusted( 2, 2, -2, -2 ), 90 * 16, int( -frac * 360 * 16 ) ); }
			btn_[a.id] = vp( L.btn );
			int tx = L.btn.right() + 10, tw = L.att.right() - tx - ( L.save.isNull() ? 0 : 30 ); p->setFont( theme::font( 14, true ) ); p->setPen( theme::text ); p->drawText( QRect( tx, L.att.top() + 7, tw, 20 ), Qt::AlignVCenter, p->fontMetrics().elidedText( a.name, Qt::ElideMiddle, tw ) );
			p->setFont( theme::font( 12 ) ); p->setPen( sub ); p->drawText( QRect( tx, L.att.top() + 28, tw, 18 ), Qt::AlignVCenter, p->fontMetrics().elidedText( StatusLine( a, m.senderName ), Qt::ElideRight, tw ) );
			if ( ( moving || paused || wait ) && a.size ) { QRectF bar( tx, L.att.top() + 49, tw, 3 ); p->setPen( Qt::NoPen ); p->setBrush( QColor( 255, 255, 255, 40 ) ); p->drawRoundedRect( bar, 1.5, 1.5 ); p->setBrush( paused || wait ? QColor( 0xe5, 0xca, 0x77 ) : QColor( 0x8f, 0xc8, 0xff ) ); p->drawRoundedRect( QRectF( bar.left(), bar.top(), bar.width() * frac, 3 ), 1.5, 1.5 ); }
			if ( !L.save.isNull() ) { p->setBrush( QColor( 255, 255, 255, 28 ) ); p->setPen( Qt::NoPen ); p->drawEllipse( L.save ); DrawIcon( *p, Icon::Download, QRectF( L.save ).adjusted( 6, 6, -6, -6 ), theme::text ); save_[a.id] = vp( L.save ); } else save_.remove( a.id );
		}
	}
	if ( !L.text.isNull() ) { p->setFont( theme::font( 15 ) ); p->setPen( theme::text ); p->drawText( L.text.adjusted( 0, 0, 2, 0 ), Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop, m.text ); }
	// time + ticks
	{
		QString time = m.time.toString( "HH:mm" ); QRect f = L.foot; p->setFont( theme::font( 12 ) );
		if ( L.footOverImage ) { QRectF pill = QRectF( f ).adjusted( -6, -2, 4, 2 ); p->setPen( Qt::NoPen ); p->setBrush( QColor( 0, 0, 0, 120 ) ); p->drawRoundedRect( pill, 8, 8 ); p->setPen( Qt::white ); } else p->setPen( sub );
		int tw = p->fontMetrics().horizontalAdvance( time ); p->drawText( QRect( f.left(), f.top(), tw + 2, f.height() ), Qt::AlignLeft | Qt::AlignVCenter, time );
		if ( m.outgoing ) { QRectF ir( f.left() + tw + 4, f.top() + 1, 16, 12 ); QColor tc = m.delivery == Delivery::Read ? QColor( 0x8f, 0xd0, 0xff ) : sub; if ( L.footOverImage ) tc = Qt::white;
			if ( m.delivery == Delivery::Sending ) { p->setPen( QPen( tc, 1.4 ) ); p->setBrush( Qt::NoBrush ); p->drawEllipse( ir.center(), 4.5, 4.5 ); p->drawLine( ir.center(), ir.center() + QPointF( 0, -3 ) ); } else DrawIcon( *p, m.delivery == Delivery::Read ? Icon::Check2 : Icon::Check, ir.adjusted( -1, -1, 1, 1 ), tc ); }
	}
	p->restore();
}
MessageDelegate::Hit MessageDelegate::hitTest( const QPoint &pos ) const {
	for ( auto it = save_.begin(); it != save_.end(); ++it ) if ( it.value().contains( pos ) ) return { it.key(), true };
	for ( auto it = btn_.begin(); it != btn_.end(); ++it ) if ( it.value().contains( pos ) ) return { it.key(), false };
	return {};
}
MessageView::MessageView( ChatBackend *b, QWidget *parent ) : QListView( parent ), b_( b ) {
	model_ = new MessageModel( b, this ); del_ = new MessageDelegate( this ); setModel( model_ ); setItemDelegate( del_ ); setVerticalScrollMode( ScrollPerPixel ); setSelectionMode( NoSelection ); setFrameShape( NoFrame ); setMouseTracking( true ); setAcceptDrops( true );
	setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff ); setResizeMode( Adjust ); setUniformItemSizes( false ); setFocusPolicy( Qt::NoFocus ); verticalScrollBar()->setSingleStep( 24 );
	setStyleSheet( "QListView{background:#0e1621;} QScrollBar:vertical{background:transparent;width:8px;margin:0} QScrollBar::handle:vertical{background:#2b3a4a;border-radius:4px;min-height:40px} QScrollBar::add-line,QScrollBar::sub-line{height:0} QScrollBar::add-page,QScrollBar::sub-page{background:none}" );
}
void MessageView::setRoom( const Room &r ) { model_->setRoom( r ); doItemsLayout(); scrollToBottom(); }
void MessageView::messageAdded( const Message &m ) { bool atBottom = verticalScrollBar()->value() >= verticalScrollBar()->maximum() - 40 || m.outgoing; Room r; for ( auto &x : b_->rooms() ) if ( x.id == model_->roomId() ) r = x; model_->setRoom( r ); doItemsLayout(); if ( atBottom ) scrollToBottom(); }
void MessageView::resizeEvent( QResizeEvent *e ) { QListView::resizeEvent( e ); doItemsLayout(); }
void MessageView::mouseReleaseEvent( QMouseEvent *e ) { auto h = del_->hitTest( e->pos() ); if ( e->button() == Qt::LeftButton && !h.attId.isEmpty() ) { emit attachmentClicked( h.attId, h.save ); return; } QListView::mouseReleaseEvent( e ); }
void MessageView::mouseMoveEvent( QMouseEvent *e ) { viewport()->setCursor( del_->hitTest( e->pos() ).attId.isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor ); QListView::mouseMoveEvent( e ); }
static QString Preview( const MsgItem &it ) { return ( it.m.senderName.isEmpty() ? QString() : it.m.senderName + ": " ) + ( it.m.text.isEmpty() && it.m.att ? it.m.att->name : it.m.text ); }
void MessageView::mouseDoubleClickEvent( QMouseEvent *e ) { QModelIndex i = indexAt( e->pos() ); if ( i.isValid() && !model_->item( i.row() ).sep ) emit replyRequested( model_->item( i.row() ).m.id, Preview( model_->item( i.row() ) ) ); }
void MessageView::contextMenuEvent( QContextMenuEvent *e ) {
	QModelIndex i = indexAt( e->pos() ); if ( !i.isValid() || model_->item( i.row() ).sep ) return; const MsgItem &it = model_->item( i.row() ); QMenu menu( this );
	menu.setStyleSheet( "QMenu{background:#17212b;color:#f5f5f5;border:1px solid #0b1119;padding:6px} QMenu::item{padding:7px 22px;border-radius:5px} QMenu::item:selected{background:#2b5278}" );
	QAction *rep = menu.addAction( "Reply" ), *cp = menu.addAction( "Copy text" ); cp->setEnabled( !it.m.text.isEmpty() ); QAction *r = menu.exec( e->globalPos() );
	if ( r == rep ) emit replyRequested( it.m.id, Preview( it ) ); else if ( r == cp ) QApplication::clipboard()->setText( it.m.text );
}
void MessageView::dragEnterEvent( QDragEnterEvent *e ) { if ( e->mimeData()->hasUrls() ) e->acceptProposedAction(); }
void MessageView::dragMoveEvent( QDragMoveEvent *e ) { if ( e->mimeData()->hasUrls() ) e->acceptProposedAction(); }
void MessageView::dropEvent( QDropEvent *e ) { QStringList l; for ( auto &u : e->mimeData()->urls() ) if ( u.isLocalFile() ) l << u.toLocalFile(); if ( !l.isEmpty() ) emit filesDropped( l ); }
}

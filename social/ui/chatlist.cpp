#include "chatlist.h"
#include "paint.h"
#include "theme.h"
#include <QPainter>
namespace gl::social {
QString ShortTime( const QDateTime &t ) {
	QDate d = t.date(), today = QDate::currentDate(); if ( d == today ) return t.toString( "HH:mm" ); if ( d.daysTo( today ) < 7 ) return d.toString( "ddd" ); return d.toString( "dd.MM.yy" );
}
void RoomDelegate::paint( QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &idx ) const {
	Room r = idx.data( Qt::UserRole ).value<Room>(); p->save(); p->setRenderHint( QPainter::Antialiasing );
	if ( idx.data( RoomModel::kVoiceRole ).toBool() ) {   // the nested voice row: indented under its room, same room id / members / pictures
		bool sel = o.state & QStyle::State_Selected, hov = o.state & QStyle::State_MouseOver; QRect rc = o.rect; QColor bg = sel ? theme::sidebarSel : hov ? theme::sidebarHover : theme::sidebar; p->fillRect( rc, bg );
		p->setPen( QPen( QColor( 0x2b, 0x3a, 0x4a ), 2 ) ); p->drawLine( rc.left() + 37, rc.top(), rc.left() + 37, rc.center().y() ); p->drawLine( rc.left() + 37, rc.center().y(), rc.left() + 52, rc.center().y() );   // the tree branch
		DrawIcon( *p, Icon::Volume, QRectF( rc.left() + 58, rc.center().y() - 8, 16, 16 ), r.voiceJoined ? theme::green : theme::dim );
		p->setFont( theme::font( 13, true ) ); p->setPen( r.voiceJoined ? theme::green : theme::text ); QString lbl = r.voiceJoined ? "In voice" : "Voice"; p->drawText( QRect( rc.left() + 80, rc.top(), 80, rc.height() ), Qt::AlignVCenter, lbl );
		p->setFont( theme::font( 12 ) ); p->setPen( theme::dim ); int lw = p->fontMetrics().horizontalAdvance( lbl ) ; p->drawText( QRect( rc.left() + 80 + lw + 10, rc.top(), 44, rc.height() ), Qt::AlignVCenter, QString::number( r.voiceCount ) );
		int right = r.voiceJoined ? rc.right() - 12 : JoinPill( rc ).left() - 8; int shown = qMin( 4, int( r.voiceIds.size() ) ); int x = right - ( shown ? 24 + ( shown - 1 ) * 17 : 0 );   // compact participant avatars, the SAME pictures as the chat
		for ( int k = 0; k < shown; k++ ) { Member m; for ( auto &mm : r.members ) if ( mm.id == r.voiceIds[k] ) m = mm; QRectF a( x + k * 17, rc.center().y() - 12, 24, 24 ); DrawAvatar( *p, a, r.voiceIds[k], m.name, m.pfp ); p->setBrush( Qt::NoBrush ); p->setPen( QPen( bg, 2 ) ); p->drawEllipse( a ); }
		if ( !r.voiceJoined ) { QRect pr = JoinPill( rc ); p->setPen( Qt::NoPen ); p->setBrush( theme::green ); p->drawRoundedRect( pr, 12, 12 ); p->setPen( Qt::white ); p->setFont( theme::font( 12, true ) ); p->drawText( pr, Qt::AlignCenter, "Join" ); }
		p->restore(); return;
	}
	bool sel = o.state & QStyle::State_Selected, hov = o.state & QStyle::State_MouseOver; QRect rc = o.rect;
	p->fillRect( rc, sel ? theme::sidebarSel : hov ? theme::sidebarHover : theme::sidebar );
	QRectF av( rc.left() + 12, rc.top() + 9, 50, 50 ); DrawAvatar( *p, av, r.id, r.title, r.pfp );
	if ( !r.group && r.online ) { p->setBrush( theme::green ); p->setPen( QPen( sel ? theme::sidebarSel : theme::sidebar, 2.5 ) ); p->drawEllipse( QPointF( av.right() - 5, av.bottom() - 5 ), 6.5, 6.5 ); }
	QColor fg = theme::text, dim = sel ? QColor( 0xc5, 0xd6, 0xe6 ) : theme::dim; int x = rc.left() + 74, right = rc.right() - 12;
	QString time = r.lastTime.isValid() ? ShortTime( r.lastTime ) : QString(); p->setFont( theme::font( 12 ) ); p->setPen( dim ); int tw = p->fontMetrics().horizontalAdvance( time ); p->drawText( QRect( right - tw, rc.top() + 12, tw, 18 ), Qt::AlignRight | Qt::AlignVCenter, time );
	p->setFont( theme::font( 15, true ) ); p->setPen( fg ); int voiceW = r.voiceActive ? 22 : 0;
	p->drawText( QRect( x, rc.top() + 11, right - x - tw - 10 - voiceW, 20 ), Qt::AlignVCenter, p->fontMetrics().elidedText( r.title, Qt::ElideRight, right - x - tw - 10 - voiceW ) );
	if ( r.voiceActive ) { int tx = x + qMin( p->fontMetrics().horizontalAdvance( r.title ), right - x - tw - 10 - voiceW ) + 6; DrawIcon( *p, Icon::Volume, QRectF( tx, rc.top() + 13, 16, 16 ), sel ? Qt::white : theme::green ); }
	int badgeW = 0; if ( r.unread > 0 ) { QString n = r.unread > 99 ? "99+" : QString::number( r.unread ); p->setFont( theme::font( 12, true ) ); badgeW = qMax( 22, p->fontMetrics().horizontalAdvance( n ) + 14 ); QRectF b( right - badgeW, rc.top() + 36, badgeW, 22 ); p->setPen( Qt::NoPen ); p->setBrush( sel ? QColor( 255, 255, 255, 230 ) : theme::badge ); p->drawRoundedRect( b, 11, 11 ); p->setPen( sel ? theme::sidebarSel : Qt::white ); p->drawText( b, Qt::AlignCenter, n ); }
	p->setFont( theme::font( 14 ) ); p->setPen( dim ); int pw = right - x - ( badgeW ? badgeW + 8 : 0 ); p->drawText( QRect( x, rc.top() + 35, pw, 22 ), Qt::AlignVCenter, p->fontMetrics().elidedText( r.lastText.simplified(), Qt::ElideRight, pw ) );
	p->restore();
}
}

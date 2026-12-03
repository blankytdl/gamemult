#include "paint.h"
#include "theme.h"
#include <QPainterPath>
#include <QtMath>
namespace gl::social {
QString Initials( const QString &name ) {
	QStringList w = name.simplified().split( ' ', Qt::SkipEmptyParts ); if ( w.isEmpty() ) return "?";
	QString s = w[0].left( 1 ).toUpper(); if ( w.size() > 1 ) s += w[1].left( 1 ).toUpper(); return s;
}
void DrawAvatar( QPainter &p, const QRectF &r, const QString &id, const QString &name, const QPixmap &pfp ) {
	p.save(); p.setRenderHint( QPainter::Antialiasing ); QPainterPath clip; clip.addEllipse( r ); p.setClipPath( clip );
	if ( !pfp.isNull() ) { p.drawPixmap( r.toRect(), pfp.scaled( r.size().toSize(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation ) ); }
	else {
		QColor base = theme::nameColor( id ); QLinearGradient g( r.topLeft(), r.bottomRight() ); g.setColorAt( 0, base.lighter( 115 ) ); g.setColorAt( 1, base.darker( 120 ) ); p.fillRect( r, g );
		p.setPen( Qt::white ); p.setFont( theme::font( int( r.height() * 0.4 ), true ) ); p.drawText( r, Qt::AlignCenter, Initials( name ) );
	}
	p.restore();
}
void DrawIcon( QPainter &p, Icon i, const QRectF &r, const QColor &c ) {
	p.save(); p.setRenderHint( QPainter::Antialiasing ); double s = qMin( r.width(), r.height() ); p.translate( r.center() ); p.scale( s / 24.0, s / 24.0 ); p.translate( -12, -12 );
	QPen pen( c, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin ); p.setPen( pen ); p.setBrush( Qt::NoBrush );
	auto slash = [&] { QPen r2( c, 2.2, Qt::SolidLine, Qt::RoundCap ); p.setPen( r2 ); p.drawLine( QPointF( 4, 4 ), QPointF( 20, 20 ) ); };
	switch ( i ) {
	case Icon::Mic: case Icon::MicOff: p.drawRoundedRect( QRectF( 9, 3, 6, 11 ), 3, 3 ); p.drawArc( QRectF( 5.5, 7, 13, 11 ), 180 * 16, 180 * 16 ); p.drawLine( QPointF( 12, 18 ), QPointF( 12, 21 ) ); p.drawLine( QPointF( 9, 21 ), QPointF( 15, 21 ) ); if ( i == Icon::MicOff ) slash(); break;
	case Icon::Headphones: case Icon::HeadphonesOff: p.drawArc( QRectF( 4, 4, 16, 16 ), 0, 180 * 16 ); p.setBrush( c ); p.drawRoundedRect( QRectF( 3.5, 12, 4, 7 ), 1.5, 1.5 ); p.drawRoundedRect( QRectF( 16.5, 12, 4, 7 ), 1.5, 1.5 ); if ( i == Icon::HeadphonesOff ) slash(); break;
	case Icon::Camera: p.drawRoundedRect( QRectF( 3, 7, 12, 10 ), 2.5, 2.5 ); { QPainterPath t; t.moveTo( 15, 11 ); t.lineTo( 21, 8 ); t.lineTo( 21, 16 ); t.lineTo( 15, 13 ); t.closeSubpath(); p.drawPath( t ); } break;
	case Icon::Screen: p.drawRoundedRect( QRectF( 3, 4, 18, 12 ), 2, 2 ); p.drawLine( QPointF( 8, 20 ), QPointF( 16, 20 ) ); p.drawLine( QPointF( 12, 16 ), QPointF( 12, 20 ) ); break;
	case Icon::Phone: case Icon::PhoneHangup: { QPainterPath ph; ph.moveTo( 6, 4 ); ph.cubicTo( 4, 4, 3.5, 6, 4, 8.5 ); ph.cubicTo( 5.5, 14, 10, 18.5, 15.5, 20 ); ph.cubicTo( 18, 20.5, 20, 20, 20, 18 ); ph.lineTo( 20, 15.5 ); ph.lineTo( 16, 14.5 ); ph.lineTo( 14.5, 16 ); ph.cubicTo( 12.5, 15.2, 8.8, 11.5, 8, 9.5 ); ph.lineTo( 9.5, 8 ); ph.lineTo( 8.5, 4 ); ph.closeSubpath(); p.setBrush( c ); p.setPen( Qt::NoPen ); if ( i == Icon::PhoneHangup ) { p.translate( 12, 12 ); p.rotate( 135 ); p.translate( -12, -12 ); } p.drawPath( ph ); } break;
	case Icon::Paperclip: { QPainterPath a; a.moveTo( 16.5, 8 ); a.lineTo( 9, 15.5 ); a.cubicTo( 7.7, 16.8, 5.8, 15, 7.2, 13.6 ); a.lineTo( 14.5, 6.3 ); a.cubicTo( 16.8, 4, 20.2, 7.4, 17.9, 9.7 ); a.lineTo( 10.7, 16.9 ); a.cubicTo( 8, 19.6, 3.9, 15.5, 6.6, 12.8 ); p.drawPath( a ); } break;
	case Icon::Send: { QPainterPath a; a.moveTo( 3, 11 ); a.lineTo( 21, 3 ); a.lineTo( 15, 21 ); a.lineTo( 11.5, 13.5 ); a.closeSubpath(); p.setBrush( c ); p.setPen( Qt::NoPen ); p.drawPath( a ); } break;
	case Icon::Pause: p.setBrush( c ); p.setPen( Qt::NoPen ); p.drawRoundedRect( QRectF( 7, 5, 3.5, 14 ), 1, 1 ); p.drawRoundedRect( QRectF( 13.5, 5, 3.5, 14 ), 1, 1 ); break;
	case Icon::Play: { QPainterPath a; a.moveTo( 8, 5 ); a.lineTo( 19, 12 ); a.lineTo( 8, 19 ); a.closeSubpath(); p.setBrush( c ); p.setPen( Qt::NoPen ); p.drawPath( a ); } break;
	case Icon::Download: p.drawLine( QPointF( 12, 4 ), QPointF( 12, 15 ) ); p.drawLine( QPointF( 7, 11 ), QPointF( 12, 16 ) ); p.drawLine( QPointF( 17, 11 ), QPointF( 12, 16 ) ); p.drawLine( QPointF( 5, 20 ), QPointF( 19, 20 ) ); break;
	case Icon::File: { QPainterPath a; a.moveTo( 6, 3 ); a.lineTo( 14, 3 ); a.lineTo( 19, 8 ); a.lineTo( 19, 21 ); a.lineTo( 6, 21 ); a.closeSubpath(); p.drawPath( a ); p.drawLine( QPointF( 14, 3 ), QPointF( 14, 8 ) ); p.drawLine( QPointF( 14, 8 ), QPointF( 19, 8 ) ); } break;
	case Icon::Search: p.drawEllipse( QRectF( 4, 4, 11, 11 ) ); p.drawLine( QPointF( 13.5, 13.5 ), QPointF( 20, 20 ) ); break;
	case Icon::Settings: for ( int k = 0; k < 3; k++ ) { double y = 6 + k * 6; p.drawLine( QPointF( 4, y ), QPointF( 20, y ) ); p.setBrush( c ); p.drawEllipse( QPointF( 8 + ( k * 5 ) % 9, y ), 2.2, 2.2 ); p.setBrush( Qt::NoBrush ); } break;
	case Icon::Back: p.drawLine( QPointF( 15, 5 ), QPointF( 8, 12 ) ); p.drawLine( QPointF( 8, 12 ), QPointF( 15, 19 ) ); break;
	case Icon::Users: p.drawEllipse( QRectF( 8, 4, 8, 8 ) ); p.drawArc( QRectF( 4, 13, 16, 14 ), 0, 180 * 16 ); break;
	case Icon::Close: p.drawLine( QPointF( 6, 6 ), QPointF( 18, 18 ) ); p.drawLine( QPointF( 18, 6 ), QPointF( 6, 18 ) ); break;
	case Icon::Check: p.drawLine( QPointF( 5, 13 ), QPointF( 10, 18 ) ); p.drawLine( QPointF( 10, 18 ), QPointF( 19, 7 ) ); break;
	case Icon::Check2: p.drawLine( QPointF( 2, 13 ), QPointF( 7, 18 ) ); p.drawLine( QPointF( 7, 18 ), QPointF( 16, 7 ) ); p.drawLine( QPointF( 11, 16 ), QPointF( 13, 18 ) ); p.drawLine( QPointF( 13, 18 ), QPointF( 22, 7 ) ); break;
	case Icon::Emoji: p.drawEllipse( QRectF( 3, 3, 18, 18 ) ); p.setBrush( c ); p.drawEllipse( QPointF( 9, 10 ), 1.3, 1.3 ); p.drawEllipse( QPointF( 15, 10 ), 1.3, 1.3 ); p.setBrush( Qt::NoBrush ); p.drawArc( QRectF( 7, 8, 10, 9 ), 200 * 16, 140 * 16 ); break;
	case Icon::Plus: p.drawLine( QPointF( 12, 5 ), QPointF( 12, 19 ) ); p.drawLine( QPointF( 5, 12 ), QPointF( 19, 12 ) ); break;
	case Icon::Volume: { QPainterPath a; a.moveTo( 4, 9 ); a.lineTo( 8, 9 ); a.lineTo( 13, 5 ); a.lineTo( 13, 19 ); a.lineTo( 8, 15 ); a.lineTo( 4, 15 ); a.closeSubpath(); p.drawPath( a ); p.drawArc( QRectF( 12, 7, 8, 10 ), -60 * 16, 120 * 16 ); } break;
	}
	p.restore();
}
QPixmap IconPixmap( Icon i, int px, const QColor &c ) { QPixmap pm( px * 2, px * 2 ); pm.setDevicePixelRatio( 2 ); pm.fill( Qt::transparent ); QPainter p( &pm ); DrawIcon( p, i, QRectF( 0, 0, px, px ), c ); return pm; }
}

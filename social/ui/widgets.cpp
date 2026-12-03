#include "widgets.h"
#include <QPainter>
namespace gl::social {
IconButton::IconButton( Icon icon, int size, QWidget *parent ) : QAbstractButton( parent ), icon_( icon ), size_( size ) { setFixedSize( size, size ); setCursor( Qt::PointingHandCursor ); setFocusPolicy( Qt::NoFocus ); }
void IconButton::paintEvent( QPaintEvent * ) {
	QPainter p( this ); p.setRenderHint( QPainter::Antialiasing ); QColor bg = hov_ ? hover_ : bg_;
	if ( bg.alpha() ) { p.setPen( Qt::NoPen ); p.setBrush( bg ); if ( round_ ) p.drawEllipse( rect() ); else p.drawRoundedRect( rect(), 8, 8 ); }
	double m = size_ * 0.26; DrawIcon( p, icon_, QRectF( rect() ).adjusted( m, m, -m, -m ), fg_ );
	if ( dot_ ) { p.setPen( Qt::NoPen ); p.setBrush( theme::green ); p.drawEllipse( QPointF( width() - size_ * 0.22, size_ * 0.22 ), 4.5, 4.5 ); }
}
}

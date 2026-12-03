#pragma once
#include "paint.h"
#include "theme.h"
#include <QAbstractButton>
namespace gl::social {
// A round (or flat) button that draws a vector icon. Used by the composer, the header and the Discord-style call bar.
class IconButton : public QAbstractButton {
	Q_OBJECT
public:
	IconButton( Icon icon, int size, QWidget *parent = nullptr );
	void setIcon2( Icon i ) { icon_ = i; update(); }
	void setColors( const QColor &bg, const QColor &hover, const QColor &fg ) { bg_ = bg; hover_ = hover; fg_ = fg; update(); }
	void setRound( bool r ) { round_ = r; update(); }
	void setBadgeDot( bool b ) { dot_ = b; update(); }
	QSize sizeHint() const override { return QSize( size_, size_ ); }
protected:
	void paintEvent( QPaintEvent * ) override; void enterEvent( QEnterEvent * ) override { hov_ = true; update(); } void leaveEvent( QEvent * ) override { hov_ = false; update(); }
private:
	Icon icon_; int size_; QColor bg_ = Qt::transparent, hover_ = QColor( 255, 255, 255, 24 ), fg_ = theme::dim; bool round_ = true, hov_ = false, dot_ = false;
};
}

#include "netpicture.h"
#include "../core/netlog.h"
#include <QBuffer>
#include <QPainter>
namespace gl::social {
static QByteArray Encode( const QImage &img, const char *fmt, int quality ) { QByteArray b; QBuffer buf( &b ); buf.open( QIODevice::WriteOnly ); img.save( &buf, fmt, quality ); return b; }
bool PrepareRoomPicture( const QImage &source, QByteArray &out, QString &err ) {
	if ( source.isNull() || source.width() < 1 || source.height() < 1 ) { err = "That file is not a picture GameLink can read."; return false; }
	for ( int side : { 192, 128, 96, 64 } ) {
		QImage s = ( source.width() > side || source.height() > side ) ? source.scaled( side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation ) : source;
		QByteArray png = Encode( s, "PNG", 9 ); if ( (size_t)png.size() <= core::kMaxPictureBytes ) { out = png; return true; }
		QImage flat( s.size(), QImage::Format_RGB32 ); flat.fill( Qt::white ); { QPainter p( &flat ); p.drawImage( 0, 0, s ); }   // JPEG has no transparency
		for ( int q : { 85, 70, 55, 40 } ) { QByteArray jpg = Encode( flat, "JPEG", q ); if ( (size_t)jpg.size() <= core::kMaxPictureBytes ) { out = jpg; return true; } }
	}
	err = "The picture is too detailed to shrink enough. Pick a simpler one."; return false;
}
}

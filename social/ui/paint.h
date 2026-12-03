// Small drawing helpers: avatars (initials or picture) and vector icons (no image files to ship).
#pragma once
#include <QPainter>
#include <QPixmap>
#include <QString>
namespace gl::social {
enum class Icon { Mic, MicOff, Headphones, HeadphonesOff, Camera, Screen, Phone, PhoneHangup, Paperclip, Send, Pause, Play, Download, File, Search, Settings, Back, Users, Close, Check, Check2, Emoji, Plus, Volume };
void DrawIcon( QPainter &p, Icon i, const QRectF &r, const QColor &c );
QPixmap IconPixmap( Icon i, int px, const QColor &c );
void DrawAvatar( QPainter &p, const QRectF &r, const QString &id, const QString &name, const QPixmap &pfp );   // round
QString Initials( const QString &name );
}

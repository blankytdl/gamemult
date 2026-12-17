// Turns whatever image the user picked into a room picture that fits the network log: PNG or JPEG, at most 48 KiB, at most 192x192.
#pragma once
#include <QByteArray>
#include <QImage>
#include <QString>
namespace gl::social {
bool PrepareRoomPicture( const QImage &source, QByteArray &out, QString &err );
}

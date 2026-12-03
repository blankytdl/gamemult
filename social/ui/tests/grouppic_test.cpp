// The group picture is ONE value: chat list, chat header and call header must show exactly the same picture, it must follow a change by another
// member, and it must survive a restart. Real backends over loopback, offscreen.
#include "../mainwindow.h"
#include "../nodebackend.h"
#include "../voiceview.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QTemporaryDir>
#include <QThread>
using namespace gl::social;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static bool WaitFor( const std::function<bool()> &f, int ms = 12000 ) { QElapsedTimer t; t.start(); while ( !f() ) { QApplication::processEvents( QEventLoop::AllEvents, 20 ); QThread::msleep( 5 ); if ( t.elapsed() > ms ) return false; } return true; }
static QString Png( const QString &path, QColor c ) { QImage im( 64, 64, QImage::Format_RGB32 ); im.fill( c ); im.save( path, "PNG" ); return path; }
static QColor Center( const QPixmap &pm ) { if ( pm.isNull() ) return QColor(); QImage im = pm.toImage(); return im.pixelColor( im.width() / 2, im.height() / 2 ); }
static bool Is( const QPixmap &pm, QColor c ) { QColor x = Center( pm ); return x.isValid() && qAbs( x.red() - c.red() ) < 6 && qAbs( x.green() - c.green() ) < 6 && qAbs( x.blue() - c.blue() ) < 6; }
static Room Find( ChatBackend &b, const QString &id ) { for ( auto &r : b.rooms() ) if ( r.id == id ) return r; return Room(); }
int main( int argc, char **argv ) {
	QApplication app( argc, argv ); QTemporaryDir tmp; QString base = tmp.path(); NodeBackendOptions oa, ob; oa.dataDir = base + "/A"; oa.name = "Alice"; ob.dataDir = base + "/B"; ob.name = "Bob";
	auto A = std::make_unique<NodeBackend>( oa ); auto B = std::make_unique<NodeBackend>( ob ); CHECK( A->ok() && B->ok() ); if ( !A->ok() || !B->ok() ) return 1;
	QString dm = A->addContact( B->myKey(), B->listenAddress() ); B->addContact( A->myKey(), A->listenAddress() ); A->sendText( dm, "hi" ); CHECK( WaitFor( [&] { return B->rooms().size() == 1; } ) );
	QStringList notes; QObject::connect( A.get(), &ChatBackend::notice, [&]( const QString &t ) { notes << t; } );
	QString g = A->createGroup( "Squad", { B->myKey() } ); CHECK( !g.isEmpty() ); CHECK( A->createGroup( "x", {} ).isEmpty() && A->createGroup( "x", { A->myKey() } ).isEmpty(), "a group needs someone besides you" ); QString unnamed = A->createGroup( "  ", { B->myKey() } ); CHECK( !unnamed.isEmpty() && Find( *A, unnamed ).title == "Group", "a blank name becomes \"Group\"" ); CHECK( WaitFor( [&] { return !Find( *B, g ).id.isEmpty(); } ), "B sees the group" );
	CHECK( Find( *B, g ).pfp.isNull() && Find( *A, g ).pfp.isNull(), "no picture until one is chosen: nothing is faked" );
	MainWindow w( B.get() ); w.resize( 1180, 760 ); w.show(); QApplication::processEvents(); auto *model = static_cast<RoomModel *>( w.roomTree()->model() );
	printf( "the picture reaches every view\n" );
	CHECK( !A->setRoomPicture( dm, Png( base + "/x.png", Qt::green ) ), "a direct chat has no group picture" ); { QString txt = base + "/not.png"; QFile f( txt ); f.open( QIODevice::WriteOnly ); f.write( "this is not an image" ); f.close(); notes.clear(); CHECK( !A->setRoomPicture( g, txt ) && !notes.isEmpty(), "a non-image is refused with a message" ); }
	CHECK( A->setRoomPicture( g, Png( base + "/red.png", QColor( 220, 30, 30 ) ) ) ); QColor red( 220, 30, 30 ), blue( 30, 60, 220 );
	CHECK( WaitFor( [&] { return Is( Find( *B, g ).pfp, red ); } ), "B's backend has the picture" ); CHECK( Is( Find( *A, g ).pfp, red ), "and so does A's" );
	w.selectRoom( g ); QApplication::processEvents(); int row = model->rowOf( g ); CHECK( row >= 0 );
	CHECK( Is( model->roomOf( model->index( row, 0 ) ).pfp, red ), "chat list" ); CHECK( WaitFor( [&] { return Is( w.headerRoom().pfp, red ); } ), "chat header" );
	B->joinVoice( g ); CHECK( WaitFor( [&] { return B->voiceRoom() == g; } ) ); QApplication::processEvents(); CHECK( w.voiceViewPtr()->roomId() == g && Is( w.voiceViewPtr()->roomPicture(), red ), "call header shows the SAME picture" );
	CHECK( Center( Find( *B, g ).pfp ) == Center( model->roomOf( model->index( row, 0 ) ).pfp ) && Center( w.headerRoom().pfp ) == Center( w.voiceViewPtr()->roomPicture() ), "pixel-identical across list, header and call" );
	printf( "a change by another member updates all of them, live, even during a call\n" );
	QThread::msleep( 5 ); CHECK( A->setRoomPicture( g, Png( base + "/blue.png", QColor( 30, 60, 220 ) ) ) );
	CHECK( WaitFor( [&] { return Is( Find( *B, g ).pfp, blue ); } ), "B receives the new picture" ); CHECK( WaitFor( [&] { row = model->rowOf( g ); return row >= 0 && Is( model->roomOf( model->index( row, 0 ) ).pfp, blue ) && Is( w.headerRoom().pfp, blue ) && Is( w.voiceViewPtr()->roomPicture(), blue ); } ), "list, header and call header all switched together" );
	CHECK( B->voiceRoom() == g, "the call was not disturbed" );
	printf( "survives a restart\n" );
	B->leaveVoice(); w.hide(); QString dirB = ob.dataDir; B.reset(); B = std::make_unique<NodeBackend>( ob ); CHECK( B->ok() ); CHECK( WaitFor( [&] { return Is( Find( *B, g ).pfp, blue ); } ), "after restarting B the group picture is still there" );
	A.reset(); B.reset(); printf( "\n%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

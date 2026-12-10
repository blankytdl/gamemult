// Watch together through the Qt layer: two real NodeBackends over loopback, the real MainWindow with its Watch panel, offscreen. A starts a session
// in the chat; B sees the invitation card, joins; ready, room chat, playlist and leaving go through the real sockets. No player is needed (the
// players are covered by social/core/watch/tests/watch_player_test.cpp). Run with QT_QPA_PLATFORM=offscreen; with a directory it saves screenshots.
#include "../mainwindow.h"
#include "../nodebackend.h"
#include "../watchpanel.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTemporaryDir>
#include <QThread>
using namespace gl::social;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static bool WaitFor( const std::function<bool()> &f, int ms = 10000 ) { QElapsedTimer t; t.start(); while ( !f() ) { QApplication::processEvents( QEventLoop::AllEvents, 20 ); QThread::msleep( 10 ); if ( t.elapsed() > ms ) return false; } return true; }
static void Pump( int ms ) { QElapsedTimer t; t.start(); while ( t.elapsed() < ms ) { QApplication::processEvents( QEventLoop::AllEvents, 20 ); QThread::msleep( 10 ); } }
int main( int argc, char **argv ) {
	qputenv( "QT_QPA_PLATFORM", "offscreen" ); QApplication app( argc, argv ); QString shots = argc > 1 ? argv[1] : ""; QTemporaryDir tmp; QString base = tmp.path();
	NodeBackendOptions oa, ob; oa.dataDir = base + "/A"; oa.name = "Alice"; ob.dataDir = base + "/B"; ob.name = "Bob"; auto A = std::make_unique<NodeBackend>( oa ); auto B = std::make_unique<NodeBackend>( ob ); CHECK( A->ok() && B->ok() ); if ( !A->ok() || !B->ok() ) return 1;
	CHECK( A->watch() && B->watch(), "the real backend has a watch controller" ); QString room = A->addContact( B->myKey(), B->listenAddress() ); B->addContact( A->myKey(), A->listenAddress() );
	MainWindow wa( A.get() ), wb( B.get() ); wa.resize( 1100, 760 ); wb.resize( 1100, 760 ); wa.show(); wb.show(); wa.selectRoom( room ); wb.selectRoom( room ); Pump( 200 );
	WatchPanel *pa = wa.watchPanel(), *pb = wb.watchPanel(); CHECK( pa && pb ); CHECK( !pa->shown() && !pb->shown(), "nothing to show before anybody starts" );
	printf( "A starts watching together\n" ); QString err; QStringList bNotices;
	CHECK( A->watch()->start( room, err ), "%s", qPrintable( err ) ); CHECK( !A->watch()->start( room, err ) && err.contains( "already" ), "a second start is refused" );
	CHECK( WaitFor( [&] { return pa->mode() == 3; } ), "A's panel shows the running session" ); CHECK( A->watch()->watching( room ) >= 1 );
	CHECK( WaitFor( [&] { return B->watch()->invitation( room ); } ), "B receives the signed invitation" ); CHECK( WaitFor( [&] { return pb->mode() == 1; } ), "B's panel shows the invitation card" ); CHECK( pb->joinButton()->isEnabled() );
	if ( !shots.isEmpty() ) { Pump( 300 ); wb.grab().save( shots + "/watch_invite.png" ); }
	printf( "B joins\n" ); pb->joinButton()->click(); CHECK( WaitFor( [&] { return pb->mode() == 3 && B->watch()->state().phase == WatchState::Connected; } ), "B is in the room" );
	CHECK( WaitFor( [&] { return A->watch()->state().users.size() == 2 && B->watch()->state().users.size() == 2; } ), "both see two people" ); auto sa = A->watch()->state(); QStringList names; for ( auto &u : sa.users ) names << u.name; names.sort(); CHECK( names == QStringList( { "Alice", "Bob" } ), "%s", qPrintable( names.join( "," ) ) );
	CHECK( sa.hosting && !B->watch()->state().hosting ); CHECK( WaitFor( [&] { return pa->userLines().size() == 2 && pb->userLines().size() == 2; } ), "the panel lists them" );
	printf( "ready and chat\n" ); CHECK( WaitFor( [&] { return pb->readyButton()->isVisible() || B->watch()->state().readiness; } ) ); pb->readyButton()->click(); CHECK( WaitFor( [&] { for ( auto &u : A->watch()->state().users ) if ( u.name == "Bob" ) return u.ready == 1; return false; } ), "A sees Bob ready" );
	bool seen = false; QObject::connect( B->watch(), &WatchController::chatLine, [&]( const QString &u, const QString &t ) { if ( u == "Alice" && t == "hello room" ) seen = true; } ); A->watch()->sendChat( "hello room" ); CHECK( WaitFor( [&] { return seen; } ), "room chat arrives" ); CHECK( WaitFor( [&] { return pb->logLines().join( "\n" ).contains( "Alice: hello room" ); } ), "and is in B's panel" );
	pb->chatInput()->setText( "hi from Bob" ); QMetaObject::invokeMethod( pb->chatInput(), "returnPressed" ); CHECK( WaitFor( [&] { return pa->logLines().join( "\n" ).contains( "Bob: hi from Bob" ); } ), "typing in the panel sends to the room" );
	printf( "playlist\n" ); QString f1 = base + "/ep1.mkv", f2 = base + "/ep2.mkv"; for ( auto &f : { f1, f2 } ) { QFile x( f ); x.open( QIODevice::WriteOnly ); x.write( "x" ); } A->watch()->addToPlaylist( { f1, f2 } );
	CHECK( WaitFor( [&] { return B->watch()->state().playlist == QStringList( { "ep1.mkv", "ep2.mkv" } ); } ), "the playlist reaches B" ); CHECK( WaitFor( [&] { pb->playlistToggle()->setChecked( true ); return pb->playlistList()->count() == 2; } ) );
	B->watch()->removeFromPlaylist( 0 ); CHECK( WaitFor( [&] { return A->watch()->state().playlist == QStringList( { "ep2.mkv" } ); } ), "B removes an item for everyone" );
	if ( !shots.isEmpty() ) { Pump( 400 ); wa.grab().save( shots + "/watch_running_A.png" ); wb.grab().save( shots + "/watch_running_B.png" ); }
	printf( "media folders and preferences\n" ); CHECK( A->watch()->mediaDirs().contains( base ), "the folder of an added file is remembered" ); CHECK( QFile::exists( base + "/A/watch.json" ), "preferences are saved" );
	printf( "leaving\n" ); B->watch()->leave(); CHECK( WaitFor( [&] { return pb->mode() == 0 || pb->mode() == 1; } ) ); CHECK( WaitFor( [&] { return A->watch()->state().users.size() == 1; } ), "A sees Bob go" );
	CHECK( WaitFor( [&] { return B->watch()->sessionRoom().isEmpty(); } ) ); A->watch()->leave(); CHECK( WaitFor( [&] { return pa->mode() == 0; } ), "A's panel closes" ); CHECK( WaitFor( [&] { return !B->watch()->invitation( room ); } ), "the invitation is withdrawn when the host closes" );
	printf( "host ends while a guest is in the room\n" ); CHECK( A->watch()->start( room, err ) ); CHECK( WaitFor( [&] { return B->watch()->invitation( room ); } ) ); CHECK( B->watch()->join( room, err ) ); CHECK( WaitFor( [&] { return B->watch()->state().phase == WatchState::Connected; } ) );
	A->watch()->leave(); CHECK( WaitFor( [&] { return B->watch()->sessionRoom().isEmpty(); } ), "the guest is told and leaves" ); CHECK( WaitFor( [&] { return pb->mode() == 0; } ) );
	printf( "\nwatch ui test: %d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

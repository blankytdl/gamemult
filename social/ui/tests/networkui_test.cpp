// The shared network through the real Qt layer: three NodeBackends over loopback TCP, the real Network window, offscreen. A creates the network in the
// window, B and C ask to join with its id, A approves, a room and messages flow, A is shut down for good, B and C keep working, and a new A (same identity
// and data directory) comes back and finds everything. Run with QT_QPA_PLATFORM=offscreen; with a directory argument it saves screenshots.
#include "../networkdialog.h"
#include "../mockbackend.h"
#include "../netpicture.h"
#include "../netviewbridge.h"
#include "../nodebackend.h"
#include "../../../gui/netview.h"
#include <QFile>
#include <QCheckBox>
#include <QLabel>
#include <QApplication>
#include <QElapsedTimer>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QTreeWidget>
using namespace gl::social;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static bool WaitFor( const std::function<bool()> &f, int ms = 15000 ) { QElapsedTimer t; t.start(); while ( !f() ) { QApplication::processEvents( QEventLoop::AllEvents, 20 ); QThread::msleep( 10 ); if ( t.elapsed() > ms ) return f(); } return true; }
static void Pump( int ms ) { QElapsedTimer t; t.start(); while ( t.elapsed() < ms ) { QApplication::processEvents( QEventLoop::AllEvents, 20 ); QThread::msleep( 10 ); } }
static void Know( NodeBackend &a, NodeBackend &b ) { a.addContact( b.myKey(), b.listenAddress() ); b.addContact( a.myKey(), a.listenAddress() ); }
// a backend whose server answers can be scripted: the dialog's job is to show what it is told and to forward only what the user confirmed
struct TrustBackend : MockBackend {
	ServerProbe next; QString pinned; int trusts = 0, replaces = 0; ServerProbe lastTrusted; bool lastVerified = false;
	ServerProbe serverProbe( const QString &address ) override { ServerProbe p = next; if ( p.ok && !pinned.isEmpty() ) { p.state = p.caPub == pinned ? "trusted" : "mismatch"; p.pinnedFingerprint = "PINN-PINN"; } if ( p.endpoint.isEmpty() && p.ok ) p.endpoint = address; return p; }
	bool serverTrust( const QString &, const ServerProbe &p, bool oob, bool replace, QString &err ) override { if ( replace ) replaces++; else trusts++; lastTrusted = p; lastVerified = oob; if ( !replace && p.state == "mismatch" ) { err = "This address is already trusted with a DIFFERENT key."; return false; } pinned = p.caPub; return true; }
};
int main( int argc, char **argv ) {
	qputenv( "QT_QPA_PLATFORM", "offscreen" ); QApplication app( argc, argv ); QString shots = argc > 1 ? argv[1] : ""; QTemporaryDir tmp; QString base = tmp.path();
	NodeBackendOptions oa, ob, oc; oa.dataDir = base + "/A"; oa.name = "Alice"; ob.dataDir = base + "/B"; ob.name = "Bob"; oc.dataDir = base + "/C"; oc.name = "Cleo";
	auto A = std::make_unique<NodeBackend>( oa ); auto B = std::make_unique<NodeBackend>( ob ); auto C = std::make_unique<NodeBackend>( oc ); CHECK( A->ok() && B->ok() && C->ok() ); if ( !A->ok() || !B->ok() || !C->ok() ) return 1;
	Know( *A, *B ); Know( *A, *C ); Know( *B, *C ); CHECK( A->networkAvailable() );
	auto da = std::make_unique<NetworkDialog>( A.get() ), db = std::make_unique<NetworkDialog>( B.get() ), dc = std::make_unique<NetworkDialog>( C.get() ); for ( auto *d : { da.get(), db.get(), dc.get() } ) d->show(); Pump( 100 );
	printf( "nobody is in a network yet\n" ); CHECK( da->stack()->currentIndex() == 0 && db->stack()->currentIndex() == 0, "the create / join page" ); CHECK( !A->networkInfo().active );
	printf( "A creates the network in the window\n" ); da->createName()->setText( "movie club" ); da->createButton()->click(); Pump( 100 ); CHECK( A->networkInfo().active && da->stack()->currentIndex() == 1, "A is in; the network page shows" ); CHECK( A->networkInfo().myRole == "owner" ); QString id = A->networkInfo().netId; CHECK( id.size() == 64 );
	printf( "B and C ask to join with the network id\n" ); db->joinId()->setText( id ); db->joinButton()->click(); dc->joinId()->setText( id ); dc->joinButton()->click(); Pump( 100 ); CHECK( B->networkInfo().waiting && !B->networkInfo().active, "B waits for approval" );
	CHECK( WaitFor( [&] { return da->requests()->count() == 2; } ), "A sees both requests in its window" ); CHECK( B->networkInfo().members.isEmpty() && B->networkInfo().rooms.isEmpty(), "B has nothing before approval" );
	if ( !shots.isEmpty() ) { Pump( 200 ); da->grab().save( shots + "/network_requests.png" ); }
	da->requests()->setCurrentRow( 0 ); Pump( 50 ); CHECK( da->approveMember()->isEnabled() && da->approveAdmin()->isEnabled(), "the owner can approve" ); da->approveMember()->click();
	CHECK( WaitFor( [&] { return da->requests()->count() == 1; } ) ); da->requests()->setCurrentRow( 0 ); Pump( 50 ); da->approveMember()->click(); CHECK( WaitFor( [&] { return B->networkInfo().active && C->networkInfo().active; } ), "both are in after approval, no restart needed" );
	CHECK( WaitFor( [&] { return A->networkInfo().members.size() == 3 && B->networkInfo().members.size() == 3 && C->networkInfo().members.size() == 3; } ), "three members everywhere" ); CHECK( WaitFor( [&] { return db->stack()->currentIndex() == 1; } ) ); CHECK( B->networkInfo().myRole == "member", "approved as a plain member" );
	CHECK( !db->approveMember()->isEnabled() && !db->removeButton()->isEnabled() && !db->transferButton()->isEnabled(), "a member cannot administer" );
	printf( "a room and messages\n" ); QString room, err; CHECK( A->networkCreateRoom( "general", "", room, err ), "%s", qPrintable( err ) ); CHECK( WaitFor( [&] { return B->networkInfo().rooms.size() == 1 && C->networkInfo().rooms.size() == 1; } ) );
	CHECK( B->networkSend( room, "hello from bob", err ) && C->networkSend( room, "hello from cleo", err ) ); CHECK( WaitFor( [&] { return A->networkMessages( room ).size() == 2 && B->networkMessages( room ).size() == 2 && C->networkMessages( room ).size() == 2; } ), "everyone holds both messages" );
	CHECK( WaitFor( [&] { return db->rooms()->count() == 1 && db->rooms()->currentItem(); } ) ); db->input()->setText( "typed in the window" ); QMetaObject::invokeMethod( db->input(), "returnPressed" ); CHECK( WaitFor( [&] { return A->networkMessages( room ).size() == 3; } ), "the window sends" );
	CHECK( WaitFor( [&] { return db->chat()->toPlainText().contains( "typed in the window" ) && dc->chat()->toPlainText().contains( "hello from bob" ); } ), "and shows the history" );
	QString coord = A->networkInfo().coordinator; CHECK( !coord.isEmpty() && coord == B->networkInfo().coordinator && coord == C->networkInfo().coordinator, "one coordinator" ); if ( !shots.isEmpty() ) { Pump( 300 ); da->grab().save( shots + "/network_active.png" ); db->grab().save( shots + "/network_member.png" ); }
	printf( "room pictures\n" ); { QString e; QImage grad( 400, 300, QImage::Format_ARGB32 ); for ( int y = 0; y < 300; y++ ) for ( int x = 0; x < 400; x++ ) grad.setPixel( x, y, qRgba( x * 255 / 400, y * 255 / 300, 128, 255 ) );
		QByteArray pic; CHECK( PrepareRoomPicture( grad, pic, e ), "%s", qPrintable( e ) ); CHECK( pic.size() > 100 && pic.size() <= 49152, "fits the limit (%d bytes)", (int)pic.size() ); QImage back = QImage::fromData( pic ); CHECK( !back.isNull() && back.width() <= 192 && back.height() <= 192 && back.width() * 3 == back.height() * 4, "scaled down, proportions kept: %dx%d", back.width(), back.height() );
		QImage noise( 1024, 1024, QImage::Format_RGB32 ); uint32_t seed = 12345; for ( int y = 0; y < 1024; y++ ) for ( int x = 0; x < 1024; x++ ) { seed = seed * 1664525u + 1013904223u; noise.setPixel( x, y, seed | 0xff000000u ); } QByteArray npic; CHECK( PrepareRoomPicture( noise, npic, e ), "a noisy picture is still brought under the limit: %s", qPrintable( e ) ); CHECK( npic.size() <= 49152 && !QImage::fromData( npic ).isNull() );
		CHECK( !PrepareRoomPicture( QImage(), pic, e ) && !e.isEmpty(), "not a picture" );
		CHECK( A->networkSetRoomPicture( room, pic, e ), "the owner sets it: %s", qPrintable( e ) ); auto picOf = [&]( NodeBackend &n ) { for ( auto &r : n.networkInfo().rooms ) if ( r.id == room ) return r.picture; return QByteArray(); };
		CHECK( WaitFor( [&] { return picOf( *B ) == pic && picOf( *C ) == pic; } ), "every member holds the same picture" ); CHECK( !B->networkSetRoomPicture( room, pic, e ), "a plain member cannot change someone else's room picture" );
		CHECK( WaitFor( [&] { return db->rooms()->count() == 1 && !db->rooms()->item( 0 )->icon().isNull(); } ), "the room list shows it as an icon" ); CHECK( !db->pictureButton()->isEnabled() && da->pictureButton()->isEnabled(), "the button is for the creator / admins only" );
		CHECK( !A->networkSetRoomPicture( room, QByteArray( "GIF89a......" ), e ), "other formats are refused" ); CHECK( A->networkSetRoomPicture( room, QByteArray(), e ) && WaitFor( [&] { return picOf( *B ).isEmpty() && picOf( *C ).isEmpty(); } ), "removing it removes it everywhere" ); CHECK( A->networkSetRoomPicture( room, pic, e ) && WaitFor( [&] { return picOf( *C ) == pic; } ), "and it can be set again" ); }
	printf( "unread counts and read markers\n" ); { auto unread = [&]( NodeBackend &n ) { for ( auto &r : n.networkInfo().rooms ) if ( r.id == room ) return r.unread; return -1; }; QString e2; CHECK( C->networkSend( room, "ping for unread", e2 ) ); CHECK( WaitFor( [&] { auto m = B->networkMessages( room ); return !m.isEmpty() && m.last().text == "ping for unread" && unread( *B ) >= 1; } ), "B sees something new in the room" ); B->networkMarkRead( room ); CHECK( WaitFor( [&] { return unread( *B ) == 0; } ), "and marking it read clears it" ); CHECK( unread( *C ) == unread( *C ) && unread( *A ) >= 1, "A has not read it, and B's marker did not clear A's" ); A->networkMarkRead( room ); CHECK( WaitFor( [&] { return unread( *A ) == 0; } ) ); }
	printf( "the Windows GUI page's view of it (snapshot file -> glnet::BuildNetView)\n" ); { QString snap = base + "/net-view.json"; qputenv( "GL_NETVIEW_FILE", snap.toUtf8() ); QString e3;
		auto readSnap = [&]() { QFile f( snap ); return f.open( QIODevice::ReadOnly ) ? f.readAll().toStdString() : std::string(); };
		{ NetViewBridge br( B.get() ); br.writeNow(); std::string js = readSnap(); CHECK( !js.empty(), "the chat writes a snapshot" ); int64_t now = QDateTime::currentMSecsSinceEpoch(); glnet::NetViewModel m = glnet::BuildNetView( js, now, true );
			CHECK( m.state == glnet::NetViewModel::Active && m.members.size() == 3, "members as the page will list them" );
			bool me = false, alice = false; for ( auto &r : m.members ) { if ( r[0] == "Bob (you)" ) me = true; if ( r[0].rfind( "Alice", 0 ) == 0 && r[2] == "Online" ) alice = true; } CHECK( me && alice, "names, '(you)' and online status come through" ); CHECK( m.header.find( "movie club" ) != std::string::npos && m.header.find( "You are Member" ) != std::string::npos && m.header.find( "3 of 3 members online" ) != std::string::npos, "%s", m.header.c_str() );
			CHECK( m.rooms.size() == 1 && m.rooms[0][0] == "general", "rooms" ); bool coordLine = false; for ( auto &r : m.members ) if ( r[1].find( "coordinator" ) != std::string::npos ) coordLine = true; CHECK( coordLine, "the coordinator is marked" );
			CHECK( glnet::BuildNetView( js, now + 60000, false ).state == glnet::NetViewModel::Stale, "if the chat stops, the page says so instead of showing old data as live" ); }
		CHECK( !QFile::exists( snap ), "closing the chat removes the snapshot" ); qunsetenv( "GL_NETVIEW_FILE" ); }
	printf( "a network room's chat group, for calls / screen share / files\n" ); { QString e1; QString gid = B->networkOpenChat( room, e1 ); CHECK( !gid.isEmpty(), "%s", qPrintable( e1 ) ); QString again = B->networkOpenChat( room, e1 ); CHECK( again == gid, "opening it twice gives the same chat" );
		auto has = [&]( NodeBackend &n ) { for ( auto &r : n.rooms() ) if ( r.id == gid ) return true; return false; }; CHECK( has( *B ) ); CHECK( WaitFor( [&] { return has( *A ) && has( *C ); } ), "the other members get that chat too, where voice, screen sharing and files work" ); QString nope = B->networkOpenChat( "no-such-room", e1 ); CHECK( nope.isEmpty() && !e1.isEmpty() ); }
	printf( "A leaves for good (its PC is off)\n" ); QString aKey = A->myKey(); da.reset(); A.reset(); CHECK( WaitFor( [&] { for ( auto &m : B->networkInfo().members ) if ( m.key == aKey ) return !m.online; return false; } ), "B sees A offline" );
	CHECK( WaitFor( [&] { return B->networkInfo().coordinator == C->networkInfo().coordinator && B->networkInfo().coordinator != aKey && !B->networkInfo().coordinator.isEmpty(); } ), "B and C coordinate without A" );
	CHECK( C->networkSend( room, "A is gone", err ) && WaitFor( [&] { return B->networkMessages( room ).size() == 5; } ), "the room works without its creator: %s", qPrintable( err ) ); QString room2; CHECK( B->networkCreateRoom( "side", "", room2, err ) && WaitFor( [&] { return C->networkInfo().rooms.size() == 2; } ), "so do new rooms" );
	printf( "A comes back (same identity and data, new process)\n" ); A = std::make_unique<NodeBackend>( oa ); CHECK( A->ok() && A->networkInfo().active, "A reloads its copy from disk" ); CHECK( A->myKey() == aKey, "same identity" ); Know( *A, *B ); Know( *A, *C );
	CHECK( WaitFor( [&] { return A->networkInfo().rooms.size() == 2 && A->networkMessages( room ).size() == 5; } ), "A catches up on the new room and the messages it missed" ); CHECK( WaitFor( [&] { for ( auto &m : B->networkInfo().members ) if ( m.key == aKey ) return m.online; return false; } ), "B sees A online again" );
	CHECK( B->networkInfo().members.size() == 3, "recognised by identity: still three members, no duplicate" ); CHECK( A->networkInfo().myRole == "owner", "still the owner" );
	{ printf( "joining a server by address (the window's part)\n" ); TrustBackend tb; NetworkDialog d( &tb ); d.show(); Pump( 50 );
		CHECK( !d.serverTrust()->isEnabled() && d.serverResult()->text().isEmpty(), "nothing to trust before a server was checked" );
		tb.next.ok = false; tb.next.error = "The server did not answer: timed out"; d.serverAddress()->setText( "10.20.30.40" ); d.serverCheck()->click(); CHECK( d.serverResult()->text().contains( "did not answer" ) && !d.serverTrust()->isEnabled(), "an unreachable server cannot be trusted" );
		tb.next = ServerProbe(); tb.next.ok = true; tb.next.endpoint = "10.20.30.40:47620"; tb.next.caPub = QString( 64, 'a' ); tb.next.fingerprint = "A1B2-C3D4-E5F6-0718-293A-4B5C-6D7E-8F90"; tb.next.state = "new"; tb.next.note = "First contact."; tb.next.rttMs = 12;
		d.serverCheck()->click(); CHECK( d.serverResult()->text().contains( "A1B2-C3D4-E5F6-0718-293A-4B5C-6D7E-8F90" ) && d.serverResult()->text().contains( "First contact" ), "the fingerprint is shown" ); CHECK( d.serverTrust()->isEnabled() && !d.serverReplace()->isVisible() && tb.trusts == 0, "nothing is trusted by checking" );
		d.serverVerified()->setChecked( true ); d.serverTrust()->click(); CHECK( tb.trusts == 1 && tb.lastVerified && tb.lastTrusted.fingerprint == "A1B2-C3D4-E5F6-0718-293A-4B5C-6D7E-8F90", "trusting sends exactly the fingerprint that was shown, and whether the user compared it" );
		CHECK( d.serverResult()->text().contains( "already trust" ) && !d.serverTrust()->isEnabled(), "afterwards it shows as trusted" );
		tb.next.caPub = QString( 64, 'b' ); tb.next.fingerprint = "FFFF-FFFF-FFFF-FFFF-FFFF-FFFF-FFFF-FFFF"; d.serverCheck()->click();
		CHECK( d.serverResult()->text().contains( "NOT the key you trusted" ) && !d.serverTrust()->isEnabled() && d.serverReplace()->isVisibleTo( &d ), "a changed key is a warning, trust is off, only an explicit replace is offered" ); CHECK( tb.trusts == 1 ); }
	printf( "\nnetwork ui test: %d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

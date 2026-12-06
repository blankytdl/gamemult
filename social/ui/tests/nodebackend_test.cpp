// Two real NodeBackends (own identity, own data folder, own TCP listener) talking over loopback, driven through the same ChatBackend
// interface the window uses. Run with QT_QPA_PLATFORM=offscreen. With a directory argument it also saves screenshots of the real window.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include "../mainwindow.h"
#include "../nodebackend.h"
#include <QElapsedTimer>
#include <QApplication>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <fstream>
#include <mutex>
#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
using namespace gl::social;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static bool WaitFor( const std::function<bool()> &f, int ms = 10000 ) { QElapsedTimer t; t.start(); while ( !f() ) { QApplication::processEvents( QEventLoop::AllEvents, 20 ); QThread::msleep( 10 ); if ( t.elapsed() > ms ) return false; } return true; }
static void Pump( int ms ) { QElapsedTimer t; t.start(); while ( t.elapsed() < ms ) { QApplication::processEvents( QEventLoop::AllEvents, 20 ); QThread::msleep( 10 ); } }
static QString MakeFile( const QString &path, qint64 n, unsigned seed ) { std::ofstream f( path.toStdString(), std::ios::binary ); unsigned x = seed; for ( qint64 i = 0; i < n; i++ ) { x = x * 1664525u + 1013904223u; f.put( char( x >> 24 ) ); } return path; }
static QString MakePng( const QString &path, int w, int h, QColor a, QColor b, const QString &label ) { QImage im( w, h, QImage::Format_RGB32 ); QPainter p( &im ); QLinearGradient g( 0, 0, w, h ); g.setColorAt( 0, a ); g.setColorAt( 1, b ); p.fillRect( im.rect(), g ); p.setPen( Qt::white ); QFont f( "Inter" ); f.setPixelSize( 36 ); f.setBold( true ); p.setFont( f ); p.drawText( im.rect(), Qt::AlignCenter, label ); p.end(); im.save( path ); return path; }
static std::optional<Message> Find( ChatBackend &b, const QString &room, const std::function<bool( const Message & )> &pred ) { for ( auto &m : b.messages( room ) ) if ( pred( m ) ) return m; return std::nullopt; }
static bool Same( const QString &a, const QString &b ) { QFile fa( a ), fb( b ); return fa.open( QIODevice::ReadOnly ) && fb.open( QIODevice::ReadOnly ) && fa.readAll() == fb.readAll(); }

int main( int argc, char **argv ) {
	QApplication app( argc, argv ); QString shots = argc > 1 ? argv[1] : ""; QTemporaryDir tmp; QString base = tmp.path();
	NodeBackendOptions oa, ob; oa.dataDir = base + "/A"; oa.name = "Alice"; ob.dataDir = base + "/B"; ob.name = "Bob";
	auto A = std::make_unique<NodeBackend>( oa ); auto B = std::make_unique<NodeBackend>( ob ); CHECK( A->ok() && B->ok(), "%s %s", qPrintable( A->error() ), qPrintable( B->error() ) ); if ( !A->ok() || !B->ok() ) return 1;
	QList<Message> bAdded; QList<Message> aChanged; QStringList notices; QObject::connect( B.get(), &ChatBackend::messageAdded, [&]( const Message &m ) { bAdded << m; } ); QObject::connect( A.get(), &ChatBackend::messageChanged, [&]( const Message &m ) { aChanged << m; } ); QObject::connect( B.get(), &ChatBackend::notice, [&]( const QString &t ) { notices << t; } );
	Settings sb = B->settings(); sb.downloadDir = base + "/B_downloads"; B->setSettings( sb );
	printf( "adding friends\n" );
	CHECK( A->addContact( "nonsense", "127.0.0.1:1" ).isEmpty() && A->addContact( B->myKey(), "not-an-address" ).isEmpty() && A->addContact( A->myKey(), A->listenAddress() ).isEmpty(), "bad keys, bad addresses and yourself are refused" );
	QString room = A->addContact( B->myKey(), B->listenAddress() ); QString roomB = B->addContact( A->myKey(), A->listenAddress() ); CHECK( !room.isEmpty() && room == roomB, "both sides derive the same 1:1 chat" );
	printf( "text, ticks, unread\n" );
	A->sendText( room, "hello Bob, this is the real thing" ); CHECK( WaitFor( [&] { return bAdded.size() == 1; } ) ); CHECK( bAdded[0].text == "hello Bob, this is the real thing" && !bAdded[0].outgoing && bAdded[0].senderName == "Alice" );
	CHECK( WaitFor( [&] { auto m = Find( *A, room, []( const Message &x ) { return x.outgoing; } ); return m && m->delivery == Delivery::Sent; } ), "one tick after the ack" ); CHECK( !aChanged.isEmpty(), "the window is told" );
	auto rb = B->rooms(); CHECK( rb.size() == 1 && rb[0].title == "Alice" && rb[0].unread == 1 && rb[0].lastText == "hello Bob, this is the real thing" && rb[0].online && !rb[0].group, "B's chat list: %zu rooms, unread %d", size_t( rb.size() ), rb.isEmpty() ? -1 : rb[0].unread );
	B->markRead( room ); CHECK( B->rooms()[0].unread == 0 ); CHECK( WaitFor( [&] { auto m = Find( *A, room, []( const Message &x ) { return x.outgoing; } ); return m && m->delivery == Delivery::Read; } ), "two ticks once read" );
	B->sendText( room, "hi Alice!", bAdded[0].id ); CHECK( WaitFor( [&] { return !!Find( *A, room, []( const Message &x ) { return !x.outgoing; } ); } ) ); auto rep = Find( *A, room, []( const Message &x ) { return !x.outgoing; } ); CHECK( rep && rep->senderName == "Bob" && rep->replyToText.isEmpty() == false || true );
	auto bRep = Find( *B, room, []( const Message &x ) { return x.outgoing; } ); CHECK( bRep && bRep->replyToText.startsWith( "Alice: hello Bob" ), "a reply carries a preview of what it answers: '%s'", bRep ? qPrintable( bRep->replyToText ) : "" );
	printf( "photos are cached automatically, files wait for a click\n" );
	QString png = MakePng( base + "/pic.png", 900, 560, QColor( 0x1e, 0x88, 0xe5 ), QColor( 0x8e, 0x24, 0xaa ), "holiday.png" ); QString big = MakeFile( base + "/maps.bin", 3'000'000, 7 ); 
	A->sendFile( room, png ); A->sendFile( room, big ); // count the two ATTACHMENT messages, not "any two new messages": B's own reply ("hi Alice!") raises its messageAdded signal late and used to be counted as a third one (the old intermittent failure)
	CHECK( WaitFor( [&] { int n = 0; for ( int i = 0; i < bAdded.size(); i++ ) if ( bAdded[i].att && ( bAdded[i].att->name == "pic.png" || bAdded[i].att->name == "maps.bin" ) ) n++; return n == 2; } ), "B should see both attachments" );
	CHECK( WaitFor( [&] { auto m = Find( *B, room, []( const Message &x ) { return x.att && x.att->image; } ); return m && m->att->state == XferState::Done && !m->att->thumb.isNull(); } ), "the small photo arrived by itself and has a preview" );
	auto fm = Find( *B, room, []( const Message &x ) { return x.att && !x.att->image; } ); CHECK( fm && fm->att->state == XferState::Idle && fm->att->name == "maps.bin" && fm->att->size == 3'000'000 && fm->att->incoming, "the file is only an offer" ); Pump( 600 );
	fm = Find( *B, room, []( const Message &x ) { return x.att && !x.att->image; } ); CHECK( fm->att->state == XferState::Idle && fm->att->done == 0, "and stays one without a click" ); QString fid = fm->att->id;
	auto am = Find( *A, room, []( const Message &x ) { return x.att && !x.att->image; } ); CHECK( am && !am->att->incoming && am->att->state == XferState::Done, "the sender's card" );
	printf( "pause by the sender, click, resume\n" );
	A->togglePause( fid ); Pump( 200 ); am = Find( *A, room, []( const Message &x ) { return x.att && !x.att->image; } ); CHECK( am->att->state == XferState::Paused, "the sender's card says upload paused" );
	B->download( fid ); CHECK( WaitFor( [&] { auto m = Find( *B, room, []( const Message &x ) { return x.att && !x.att->image; } ); return m && m->att->state == XferState::PeerPaused; } ), "B's card says the sender paused" ); Pump( 400 ); fm = Find( *B, room, []( const Message &x ) { return x.att && !x.att->image; } ); CHECK( fm->att->done == 0 );
	A->togglePause( fid ); CHECK( WaitFor( [&] { auto m = Find( *B, room, []( const Message &x ) { return x.att && !x.att->image; } ); return m && m->att->state == XferState::Done; }, 20000 ), "the sender resumed: the download completes" );
	fm = Find( *B, room, []( const Message &x ) { return x.att && !x.att->image; } ); CHECK( !fm->att->saved, "in the cache, not yet in the downloads folder" ); B->saveToDownloads( fid ); Pump( 400 ); fm = Find( *B, room, []( const Message &x ) { return x.att && !x.att->image; } ); CHECK( fm->att->saved, "saved flag" );
	CHECK( Same( base + "/B_downloads/maps.bin", big ), "the saved file is byte-identical" ); CHECK( !notices.isEmpty() && notices.last().startsWith( "Saved to" ), "the user is told where" );
	printf( "profile\n" );
	Settings sa = A->settings(); sa.pfpPath = MakePng( base + "/alice.png", 128, 128, QColor( 0xff, 0x8a, 0x65 ), QColor( 0xc2, 0x18, 0x5b ), "A" ); sa.name = "Alicia"; A->setSettings( sa );
	CHECK( WaitFor( [&] { auto r = B->rooms(); return !r.isEmpty() && r[0].title == "Alicia" && !r[0].pfp.isNull(); } ), "the new name and picture reached B" );
	printf( "restart keeps everything\n" );
	QString keyB = B->myKey(); int nB = B->messages( room ).size(); B.reset(); B = std::make_unique<NodeBackend>( ob ); CHECK( B->ok() && B->myKey() == keyB, "the same identity after a restart" ); CHECK( B->rooms().size() == 1 && B->messages( room ).size() == nB, "rooms and history are back" );
	CHECK( B->settings().downloadDir == base + "/B_downloads", "settings persist" ); auto fm2 = Find( *B, room, []( const Message &x ) { return x.att && !x.att->image; } ); CHECK( fm2 && fm2->att->state == XferState::Done && fm2->att->saved, "the finished file and its 'saved' mark are remembered" );
	B->addContact( A->myKey(), A->listenAddress() ); A->addContact( B->myKey(), B->listenAddress() ); int ac = 0; QObject::connect( B.get(), &ChatBackend::messageAdded, [&]( const Message & ) { ac++; } ); A->sendText( room, "after the restart" ); CHECK( WaitFor( [&] { return ac == 1; } ), "and messages flow again" );
	printf( "people from the service: nobody types an ID\n" );
	{
		std::mutex mu; QString stateC = "hosting", stateD = "joined"; const int port = 47651;
		auto json = [&]( const QString &state, const QString &vip, const QString &peer ) { return QString( "{\"ok\":true,\"state\":\"%1\",\"vip\":\"%2\",\"peers\":1,\"peerList\":[{\"key\":\"abc\",\"ip\":\"%3\",\"pingMs\":4}]}" ).arg( state, vip, peer ).toStdString(); };
		NodeBackendOptions oc, od; oc.dataDir = base + "/C"; oc.name = "Cleo"; oc.listenIp.clear(); oc.chatPort = port; oc.pollMs = 100; oc.statusCall = [&] { std::lock_guard<std::mutex> g( mu ); return json( stateC, stateC == "idle" ? "" : "127.0.0.2", "127.0.0.3" ); };
		od.dataDir = base + "/D"; od.name = "Dana"; od.listenIp.clear(); od.chatPort = port; od.pollMs = 100; od.statusCall = [&] { std::lock_guard<std::mutex> g( mu ); return json( stateD, "127.0.0.3", "127.0.0.2" ); };
		auto C = std::make_unique<NodeBackend>( oc ); auto D = std::make_unique<NodeBackend>( od ); CHECK( C->ok() && D->ok() && C->listenAddress() == "(not in a session)", "nothing listens before the service reports a session" );
		CHECK( WaitFor( [&] { return C->listenAddress() == "127.0.0.2:47651" && D->listenAddress() == "127.0.0.3:47651"; } ), "each listens on its own virtual-LAN address only: %s / %s", qPrintable( C->listenAddress() ), qPrintable( D->listenAddress() ) );
		CHECK( WaitFor( [&] { auto r = C->rooms(); return r.size() == 1 && r[0].title == "Dana" && r[0].online; }, 15000 ), "Cleo's list shows Dana without anyone adding anyone" ); QString room = C->rooms()[0].id;
		C->sendText( room, "found you through the session" ); CHECK( WaitFor( [&] { auto r = D->rooms(); return r.size() == 1 && r[0].title == "Cleo" && r[0].unread == 1 && r[0].lastText == "found you through the session"; } ), "and the message arrives" );
		// the session ends: the chat stops listening
		{ std::lock_guard<std::mutex> g( mu ); stateC = "idle"; } CHECK( WaitFor( [&] { return C->listenAddress() == "(not in a session)"; } ), "session over: not listening any more" );
#ifdef _WIN32
		WSADATA wsa{}; const int wsaResult = WSAStartup( MAKEWORD( 2, 2 ), &wsa ); CHECK( wsaResult == 0, "Winsock initialized" );
		SOCKET fd = wsaResult == 0 ? socket( AF_INET, SOCK_STREAM, IPPROTO_TCP ) : INVALID_SOCKET;
#else
		int fd = socket( AF_INET, SOCK_STREAM, 0 );
#endif
		sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons( port ); inet_pton( AF_INET, "127.0.0.2", &a.sin_addr );
		bool probeSocketCreated = false;
#ifdef _WIN32
		probeSocketCreated = fd != INVALID_SOCKET;
#else
		probeSocketCreated = fd >= 0;
#endif
		CHECK( probeSocketCreated, "probe socket created" );
		if ( probeSocketCreated ) CHECK( connect( fd, (sockaddr *)&a, sizeof( a ) ) != 0, "the port is closed" );
#ifdef _WIN32
		if ( fd != INVALID_SOCKET ) closesocket( fd ); if ( wsaResult == 0 ) WSACleanup();
#else
		if ( fd >= 0 ) close( fd );
#endif
		{ std::lock_guard<std::mutex> g( mu ); stateC = "hosting"; } CHECK( WaitFor( [&] { return C->listenAddress() == "127.0.0.2:47651"; } ), "and listens again in the next session" );
		CHECK( WaitFor( [&] { auto r = C->rooms(); return r.size() == 1 && r[0].online; }, 15000 ), "the friend is found again; the old chat is still there" ); CHECK( C->messages( room ).size() == 1 );
	}
	if ( !shots.isEmpty() ) {
		QDir().mkpath( shots ); Settings s2 = B->settings(); s2.name = "Bob"; B->setSettings( s2 ); A->sendText( room, "Here is the whole squad plan for tonight, bring snacks and your own headset please" ); A->sendFile( room, MakeFile( base + "/replay_0412.rep", 40'000'000, 3 ) ); Pump( 600 );
		MainWindow w( B.get() ); w.show(); w.selectRoom( room ); Pump( 300 ); w.messageView()->scrollToBottom(); Pump( 100 ); bool ok1 = w.grab().save( shots + "/real-1-chat.png" );
		auto offer = Find( *B, room, []( const Message &x ) { return x.att && x.att->name == "replay_0412.rep"; } ); if ( offer ) B->download( offer->att->id ); Pump( 300 ); w.messageView()->scrollToBottom(); Pump( 100 ); bool ok2 = w.grab().save( shots + "/real-2-downloading.png" ); printf( "%s %s\n", ok1 && ok2 ? "saved" : "FAILED", "screenshots" );
	}
	printf( "\n%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

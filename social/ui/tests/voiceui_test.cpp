// UI behaviour of voice inside the chat window (offscreen): the nested voice row, the incoming-call prompt, room switching during a call,
// and the call header using the room's own title/picture. Backends are real (loopback).
#include "../mainwindow.h"
#include "../nodebackend.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>
using namespace gl::social;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static bool WaitFor( const std::function<bool()> &f, int ms = 10000 ) { QElapsedTimer t; t.start(); while ( !f() ) { QApplication::processEvents( QEventLoop::AllEvents, 20 ); QThread::msleep( 5 ); if ( t.elapsed() > ms ) return false; } return true; }
static QModelIndex RowOf( RoomModel *m, const QString &id ) { int r = m->rowOf( id ); return r < 0 ? QModelIndex() : m->index( r, 0 ); }
int main( int argc, char **argv ) {
	QApplication app( argc, argv ); QString shots = argc > 1 ? argv[1] : QString(); QTemporaryDir tmp; QString base = tmp.path(); NodeBackendOptions oa, ob; oa.dataDir = base + "/A"; oa.name = "Alice"; ob.dataDir = base + "/B"; ob.name = "Bob";
	auto A = std::make_unique<NodeBackend>( oa ); auto B = std::make_unique<NodeBackend>( ob ); CHECK( A->ok() && B->ok() ); if ( !A->ok() || !B->ok() ) return 1;
	QString room = A->addContact( B->myKey(), B->listenAddress() ); B->addContact( A->myKey(), A->listenAddress() ); A->sendText( room, "hi" ); QString other = B->addContact( QString( 64, 'a' ), "127.0.0.1:9" ); CHECK( !other.isEmpty() );
	CHECK( WaitFor( [&] { return B->rooms().size() == 2; } ) );
	MainWindow w( B.get() ); w.resize( 1180, 760 ); w.show(); auto *model = static_cast<RoomModel *>( w.roomTree()->model() ); QApplication::processEvents();
	printf( "no call: a plain flat list of chats\n" ); CHECK( model->rowCount() == 2 ); for ( int i = 0; i < 2; i++ ) CHECK( model->rowCount( model->index( i, 0 ) ) == 0 ); CHECK( !w.incomingCallVisible() );
	printf( "somebody starts a call in one chat\n" );
	A->joinVoice( room ); CHECK( WaitFor( [&] { return w.incomingCallVisible(); } ), "a prompt appears" ); CHECK( B->voiceRoom().isEmpty() && !B->voiceEngineForTest(), "and nothing is opened by it" );
	auto *lbl = w.ringBar()->findChild<QLabel *>(); CHECK( lbl && lbl->text().contains( "Alice" ) );
	CHECK( WaitFor( [&] { auto i = RowOf( model, room ); return i.isValid() && model->rowCount( i ) == 1; } ), "a child row appears under that chat" ); QModelIndex pr = RowOf( model, room ), po = RowOf( model, other ); CHECK( model->rowCount( po ) == 0, "no other chat is touched" );
	QModelIndex child = model->index( 0, 0, pr ); CHECK( child.isValid() && RoomModel::isVoice( child ) && child.parent() == pr && model->roomOf( child ).id == room, "the child is the same room, nested" ); CHECK( model->rowCount( child ) == 0 && !model->index( 1, 0, pr ).isValid(), "one level only, one voice row" );
	CHECK( model->roomOf( child ).voiceCount == 1 && !model->roomOf( child ).voiceJoined && model->roomOf( child ).voiceIds == QStringList{ A->myKey() } );
	printf( "selecting the nested row selects the chat; no separate voice destination\n" );
	w.roomTree()->setCurrentIndex( child ); QApplication::processEvents(); CHECK( w.currentRoom() == room, "the parent chat is open" ); CHECK( !w.voiceView()->isVisible(), "we are not in the call, so no call screen" );
	if ( !shots.isEmpty() ) w.grab().save( shots + "/tree_ring.png" );
	printf( "accept from the prompt\n" );
	w.ringBar()->findChild<QPushButton *>( "ringJoin" )->click(); CHECK( WaitFor( [&] { return B->voiceRoom() == room && w.voiceView()->isVisible(); } ), "the call screen opens in this chat" ); CHECK( w.voiceView()->roomId() == room && w.voiceView()->title() == "Alice", "call header = this room's id and title" ); CHECK( !w.incomingCallVisible() );
	CHECK( WaitFor( [&] { auto i = RowOf( model, room ); return model->roomOf( model->index( 0, 0, i ) ).voiceJoined && model->roomOf( model->index( 0, 0, i ) ).voiceCount == 2; } ), "the row now says we are in it, with both people" );
	QThread::msleep( 300 ); QApplication::processEvents(); if ( !shots.isEmpty() ) w.grab().save( shots + "/in_call.png" );
	printf( "switching chats does not leave the call\n" );
	w.selectRoom( other ); QApplication::processEvents(); CHECK( w.currentRoom() == other && B->voiceRoom() == room, "still in the call" ); CHECK( !w.voiceView()->isVisible(), "the other chat shows its messages" );
	w.roomTree()->setCurrentIndex( model->index( 0, 0, RowOf( model, room ) ) ); QApplication::processEvents(); CHECK( w.currentRoom() == room && w.voiceView()->isVisible(), "the nested row brings the call back" );
	printf( "the call ends for one chat only\n" );
	A->leaveVoice(); CHECK( WaitFor( [&] { return B->voiceUsers().size() == 1; } ) ); CHECK( RowOf( model, room ).isValid() && model->rowCount( RowOf( model, room ) ) == 1, "we are still in it alone: the row stays" ); CHECK( model->rowCount( RowOf( model, other ) ) == 0 );
	auto dgBefore = w.findChildren<QDialog *>().size(); w.voiceView()->showDiagnostics(); QApplication::processEvents(); auto dlgs = w.voiceView()->findChildren<QDialog *>(); CHECK( dlgs.size() >= 1 ); if ( !dlgs.isEmpty() ) { auto *tb = dlgs.first()->findChild<QTableWidget *>(); CHECK( tb && tb->rowCount() == 0, "no peers, no rows, no invented numbers" ); dlgs.first()->close(); } (void)dgBefore;
	B->leaveVoice(); QApplication::processEvents(); CHECK( WaitFor( [&] { return model->rowCount( RowOf( model, room ) ) == 0; } ), "the child disappears; the chat is intact" ); CHECK( model->rowCount() == 2 && !w.voiceView()->isVisible() );
	printf( "a declined call does not nag\n" );
	A->joinVoice( room ); CHECK( WaitFor( [&] { return w.incomingCallVisible(); } ) ); w.ringBar()->findChild<QPushButton *>( "ringDecline" )->click(); CHECK( !w.incomingCallVisible() && B->voiceRoom().isEmpty() ); CHECK( model->rowCount( RowOf( model, room ) ) == 1, "but the row still shows an active call you can join" ); A->leaveVoice();
	printf( "\n%d checks, %d failed\n", g_checks, g_fail ); w.hide(); A.reset(); B.reset(); return g_fail ? 1 : 0;
}

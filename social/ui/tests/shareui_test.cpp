// Full-screen viewing of a shared screen in the real window (offscreen), with a synthetic sharer.
#include "../mainwindow.h"
#include "../nodebackend.h"
#include "../voiceview.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QAction>
#include <QKeyEvent>
#include <QMenu>
#include <QTimer>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QThread>
#include <atomic>
using namespace gl::social;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static bool WaitFor( const std::function<bool()> &f, int ms = 15000 ) { QElapsedTimer t; t.start(); while ( !f() ) { QApplication::processEvents( QEventLoop::AllEvents, 20 ); QThread::msleep( 5 ); if ( t.elapsed() > ms ) return false; } return true; }
struct Fake : media::Capturer {
	static inline std::atomic<int> live{ 0 }, starts{ 0 }; static inline Fake *last = nullptr; static inline int W = 1920, H = 1080; static inline std::atomic<int> cursorSets{ 0 }; static inline std::atomic<bool> cursorOn{ true };
	std::atomic<bool> run{ false }; std::thread th; std::atomic<int> fps{ 30 };
	~Fake() override { Stop(); if( last == this ) last = nullptr; }
	bool Start( const media::CaptureSource &, int f, bool cur, std::string & ) override { fps = f; cursorOn = cur; run = true; ++live; ++starts; last = this; th = std::thread( [this] { int t = 0; while( run ) { int w = W, h = H; std::vector<uint8_t> b( size_t( w ) * h * 4 ); for( int y = 0; y < h; ++y ) for( int x = 0; x < w; ++x ) { uint8_t *p = &b[( size_t( y ) * w + x ) * 4]; bool box = x > w / 8 && x < w / 3 && y > h / 8 && y < h / 3; p[0] = box ? 40 : uint8_t( x * 255 / w + t ); p[1] = box ? 200 : uint8_t( y * 255 / h ); p[2] = box ? 60 : 128; p[3] = 255; } ++t; if( onFrame ) onFrame( b.data(), w, h, w * 4 ); std::this_thread::sleep_for( std::chrono::milliseconds( 1000 / qMax( 1, fps.load() ) ) ); } } ); return true; }
	void Stop() override { if( run.exchange( false ) ) { --live; } if( th.joinable() ) th.join(); }
	void SetCursor( bool on ) override { cursorOn = on; ++cursorSets; } void SetFps( int f ) override { fps = f; }
	void Lose() { if( run.exchange( false ) ) --live; if( onLost ) onLost( "The shared window was closed. Choose a window or screen to share again." ); }
};
static VoiceUser User( ChatBackend &b, const QString &id ) { for ( auto &u : b.voiceUsers() ) if ( u.id == id ) return u; return VoiceUser(); }
int main( int argc, char **argv ) {
	QApplication app( argc, argv ); QTemporaryDir tmp; QString base = tmp.path(); NodeBackendOptions oa, ob; oa.dataDir = base + "/A"; oa.name = "Alice"; ob.dataDir = base + "/B"; ob.name = "Bob";
	auto A = std::make_unique<NodeBackend>( oa ); auto B = std::make_unique<NodeBackend>( ob ); CHECK( A->ok() && B->ok() ); if ( !A->ok() || !B->ok() ) return 1;
	QList<ShareSource> srcs = { { "screen:fake1", "Display 1 (main) - 1920x1080", false, 1920, 1080 } }; A->setCaptureForTest( [] { return std::unique_ptr<media::Capturer>( new Fake ); }, [&] { return srcs; } );
	QString room = A->addContact( B->myKey(), B->listenAddress() ); B->addContact( A->myKey(), A->listenAddress() ); A->sendText( room, "hi" ); CHECK( WaitFor( [&] { return B->rooms().size() == 1 && B->rooms()[0].online; } ) );
	MainWindow w( B.get() ); w.resize( 1200, 780 ); w.show(); QApplication::processEvents(); VoiceView *vv = w.voiceView(); QString ak = A->myKey(), bk = B->myKey();
	A->joinVoice( room ); B->joinVoice( room ); w.selectRoom( room ); QApplication::processEvents(); CHECK( WaitFor( [&] { return B->voiceUsers().size() == 2 && vv->isVisible(); } ), "the call screen is up" ); w.grab();
	printf( "no share: nothing to full-screen\n" );
	CHECK( !vv->fullscreenButton()->isVisible() && !vv->exitFullscreenButton()->isVisible() && !vv->pauseButton()->isVisible() ); vv->setFullscreen( true ); CHECK( !vv->fullscreen(), "full screen is refused when there is nothing shared" );
	CHECK( A->startShareSource( "screen:fake1", ShareRes::P720, 30 ) ); CHECK( WaitFor( [&] { return !B->shareFrame( ak ).isNull(); } ) ); w.grab(); CHECK( WaitFor( [&] { w.grab(); return vv->fullscreenButton()->isVisible(); } ), "an obvious Full screen control appears" ); CHECK( !vv->pauseButton()->isVisible(), "the pause control is the streamer's, not the viewer's" );
	{ auto ids = vv->visibleTileIds(); CHECK( ids.contains( ak + "#screen" ) && ids.contains( ak ) && ids.contains( bk ), "normal view: the screen and everybody's tile" ); } if ( argc > 1 ) w.grab().save( QString( argv[1] ) + "/share_normal.png" );
	printf( "entering full screen\n" );
	vv->fullscreenButton()->click(); w.grab(); CHECK( vv->fullscreen() && !w.leftPanelVisible(), "the chat list steps aside" ); { auto sz = w.splitterPtr()->sizes(); CHECK( sz.size() == 3 && sz[1] == 0 && sz[2] == 0, "and no chat panel is left open" ); }
	{ auto ids = vv->visibleTileIds(); CHECK( ids.size() == 1 && ids[0] == ak + "#screen", "ONLY the shared screen is drawn (%d tiles)", (int)ids.size() ); }
	if ( argc > 1 ) w.grab().save( QString( argv[1] ) + "/share_fullscreen.png" ); CHECK( vv->exitFullscreenButton()->isVisible() && !vv->fullscreenButton()->isVisible(), "a visible exit control" ); CHECK( B->voiceRoom() == room && B->voiceUsers().size() == 2 && B->voiceEngineForTest() && B->voiceEngineForTest()->PeerCount() == 1, "everybody is still in the call and still heard: hiding is only visual" );
	{ QRect r = vv->visibleTileIds().isEmpty() ? QRect() : QRect(); (void)r; w.resize( 900, 600 ); QApplication::processEvents(); w.grab(); CHECK( vv->fullscreen() && vv->visibleTileIds().size() == 1, "a window resize keeps the mode" ); w.resize( 1200, 780 ); QApplication::processEvents(); }
	printf( "leaving full screen\n" );
	{ QKeyEvent esc( QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier ); QApplication::sendEvent( vv, &esc ); w.grab(); CHECK( !vv->fullscreen() && w.leftPanelVisible(), "Escape exits and restores the chat list" ); auto ids = vv->visibleTileIds(); CHECK( ids.contains( ak ) && ids.contains( bk ) && ids.contains( ak + "#screen" ), "the participants are back" ); }
	vv->setFullscreen( true ); w.grab(); CHECK( vv->fullscreen() ); vv->exitFullscreenButton()->click(); w.grab(); CHECK( !vv->fullscreen() && w.leftPanelVisible(), "the exit button works" );
	{ vv->setFullscreen( true ); w.grab(); QPoint c; for ( int y = 60; y < vv->height() - 90; y += 20 ) for ( int x = 40; x < vv->width() - 40; x += 40 ) if ( c.isNull() ) c = QPoint( x, y ); QMouseEvent dbl( QEvent::MouseButtonDblClick, QPointF( vv->width() / 2, vv->height() / 2 - 20 ), vv->mapToGlobal( QPointF( vv->width() / 2, vv->height() / 2 - 20 ) ), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier ); QApplication::sendEvent( vv, &dbl ); w.grab(); CHECK( !vv->fullscreen(), "double-clicking the video toggles it" ); }
	printf( "never stuck in full screen\n" );
	vv->setFullscreen( true ); w.grab(); CHECK( vv->fullscreen() ); A->stopShare(); CHECK( WaitFor( [&] { w.grab(); return !vv->fullscreen(); } ), "the share stopped: the view leaves full screen by itself" ); CHECK( w.leftPanelVisible(), "and the layout is restored" );
	CHECK( A->startShareSource( "screen:fake1", ShareRes::P720, 30 ) ); CHECK( WaitFor( [&] { w.grab(); return vv->fullscreenButton()->isVisible(); } ) ); vv->setFullscreen( true ); w.grab(); CHECK( vv->fullscreen() ); A->leaveVoice(); CHECK( WaitFor( [&] { w.grab(); return !vv->fullscreen(); } ), "the sharer left the call: back to normal" ); CHECK( w.leftPanelVisible() );
	CHECK( A->startShareSource( "screen:fake1", ShareRes::P720, 30 ) || true ); A->joinVoice( room ); CHECK( WaitFor( [&] { return B->voiceUsers().size() == 2; } ) ); CHECK( A->startShareSource( "screen:fake1", ShareRes::P720, 30 ) ); CHECK( WaitFor( [&] { w.grab(); return vv->fullscreenButton()->isVisible(); } ) ); vv->setFullscreen( true ); w.grab(); CHECK( vv->fullscreen() );
	B->leaveVoice(); QApplication::processEvents(); w.grab(); CHECK( w.leftPanelVisible() && !vv->isVisible(), "the call ended: the normal window is back" ); CHECK( WaitFor( [&] { w.grab(); return !vv->fullscreen(); } ) );
	// the share-quality menu button (WIP12 lesson: a swallowed line once left it unconnected and nothing noticed). Opens the real popup, picks an entry with the keyboard, checks the backend changed.
	{ QAbstractButton *qb = nullptr; for ( auto *b : vv->findChildren<QAbstractButton *>() ) if ( b->toolTip().startsWith( "Screen share quality" ) ) qb = b; CHECK( qb, "the quality button exists" );
	  if ( qb ) { auto pick = [&]( const QString &text ) { QTimer::singleShot( 250, [text] { auto *menu = qobject_cast<QMenu *>( QApplication::activePopupWidget() ); if ( !menu ) return; for ( auto *a : menu->actions() ) if ( a->text() == text ) { menu->setActiveAction( a ); QKeyEvent k( QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier ); QApplication::sendEvent( menu, &k ); return; } menu->close(); } ); };
		int f0 = B->settings().shareFps; QString want = f0 == 60 ? "15 fps" : "60 fps"; int wantFps = f0 == 60 ? 15 : 60; pick( want ); qb->click(); QApplication::processEvents(); CHECK( B->settings().shareFps == wantFps, "choosing '%s' in the quality menu changes the frame rate (%d -> %d)", qPrintable( want ), f0, B->settings().shareFps );
		bool c0 = B->settings().shareCursor; pick( "Show mouse cursor" ); qb->click(); QApplication::processEvents(); CHECK( B->settings().shareCursor != c0, "the cursor entry toggles the setting" ); } }
	A.reset(); B.reset(); printf( "\n%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

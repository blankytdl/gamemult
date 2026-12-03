// Screen share through the Qt layer with SYNTHETIC capture (no monitor): quality, cap, pause, lost source, privacy stops, viewers, full-screen view.
#include "../mainwindow.h"
#include "../nodebackend.h"
#include "../voiceview.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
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
	QApplication app( argc, argv ); QTemporaryDir tmp; QString base = tmp.path(); NodeBackendOptions oa, ob, oc; oa.dataDir = base + "/A"; oa.name = "Alice"; ob.dataDir = base + "/B"; ob.name = "Bob"; oc.dataDir = base + "/C"; oc.name = "Carol";
	auto A = std::make_unique<NodeBackend>( oa ); auto B = std::make_unique<NodeBackend>( ob ); NodeBackend C( oc ); CHECK( A->ok() && B->ok() && C.ok() ); if ( !A->ok() || !B->ok() ) return 1;
	QList<ShareSource> srcs = { { "screen:fake1", "Display 1 (main) - 1920x1080", false, 1920, 1080 }, { "window:42", "Notepad", true, 800, 600 } };
	A->setCaptureForTest( [] { return std::unique_ptr<media::Capturer>( new Fake ); }, [&] { return srcs; } ); QStringList notes; QObject::connect( A.get(), &ChatBackend::notice, [&]( const QString &t ) { notes << t; } );
	QString room = A->createGroup( "Trio", { B->myKey(), C.myKey() } ); A->addContact( B->myKey(), B->listenAddress() ); B->addContact( A->myKey(), A->listenAddress() ); A->addContact( C.myKey(), C.listenAddress() ); C.addContact( A->myKey(), A->listenAddress() );
	CHECK( WaitFor( [&] { return !B->rooms().isEmpty() && B->rooms().size() >= 2; } ) ); QString g; for ( auto &r : B->rooms() ) if ( r.group ) g = r.id; CHECK( !g.isEmpty() ); CHECK( g == room );
	printf( "nothing is captured until the user starts a share inside a call\n" );
	CHECK( !A->shareAvailable() && !A->startShareSource( "screen:fake1", ShareRes::P720, 30 ) && Fake::starts == 0, "not in a call: refused, nothing captured" ); CHECK( Fake::live == 0 );
	A->joinVoice( g ); B->joinVoice( g ); CHECK( WaitFor( [&] { return A->voiceUsers().size() == 2 && B->voiceUsers().size() == 2; } ) ); CHECK( Fake::starts == 0 && !A->sharing(), "being in a call does not start a share" );
	CHECK( !A->startShareSource( "screen:gone", ShareRes::P720, 30 ) && Fake::starts == 0, "an unknown source is refused" );
	printf( "the streamer's choice reaches the viewer, the same stream\n" );
	Settings sa = A->settings(); sa.shareMaxRes = ShareRes::P1080; A->setSettings( sa ); QString ak = A->myKey(); CHECK( A->startShareSource( "screen:fake1", ShareRes::P720, 30 ) && A->sharing() && Fake::live == 1 );
	CHECK( WaitFor( [&] { return User( *B, ak ).sharing && User( *B, ak ).streamInfo.startsWith( "1280x720" ); } ), "B is told the REAL size: %s", qPrintable( User( *B, ak ).streamInfo ) );
	CHECK( WaitFor( [&] { auto f = B->shareFrame( ak ); return f.width() == 1280 && f.height() == 720; } ), "B receives 1280x720 pictures" ); { QImage f = B->shareFrame( ak ); QColor c = f.pixelColor( f.width() / 4, f.height() / 4 ); CHECK( c.green() > 150 && c.blue() < 110, "and they show the real picture" ); }
	CHECK( WaitFor( [&] { return !A->shareFrame( ak ).isNull(); } ), "the streamer has a small local preview" ); auto info = A->shareInfo(); CHECK( info.sending && info.w == 1280 && info.h == 720 && !info.limitedByCap, "the streamer sees the real size too" );
	CHECK( C.voiceEngineForTest() == nullptr && C.shareFrame( ak ).isNull(), "someone who is in the chat but not in the call gets nothing" );
	printf( "the maximum is a hard ceiling in every path\n" );
	A->setShareMaxRes( ShareRes::P480 ); CHECK( A->effectiveShareRes() == ShareRes::P480, "the menu would show 480p as the active choice" ); CHECK( WaitFor( [&] { auto f = B->shareFrame( ak ); return f.width() == 854 && f.height() == 480; } ), "the picture shrinks to the cap: %dx%d", B->shareFrame( ak ).width(), B->shareFrame( ak ).height() );
	A->setShareQuality( ShareRes::Source, 30 ); QThread::msleep( 800 ); QApplication::processEvents(); CHECK( B->shareFrame( ak ).height() == 480 && A->effectiveShareRes() == ShareRes::P480, "choosing Source cannot bypass the cap" ); A->setShareQuality( ShareRes::P1440, 30 ); QThread::msleep( 600 ); QApplication::processEvents(); CHECK( B->shareFrame( ak ).height() == 480, "nor can choosing 1440p" );
	A->setShareMaxRes( ShareRes::Source ); A->setShareQuality( ShareRes::P720, 30 ); CHECK( WaitFor( [&] { return B->shareFrame( ak ).height() == 720; } ), "raising the cap lets the choice through again" );
	printf( "cursor\n" ); { int s0 = Fake::cursorSets; A->setShareCursor( false ); CHECK( Fake::cursorSets == s0 + 1 && !Fake::cursorOn && !A->settings().shareCursor, "the cursor option reaches the capturer while sharing" ); A->setShareCursor( true ); CHECK( Fake::cursorOn ); }
	printf( "pause and resume\n" );
	A->pauseShare( true ); CHECK( A->sharePaused() && Fake::live == 0, "pausing really stops the capturer" ); CHECK( WaitFor( [&] { return User( *B, ak ).sharePaused && B->shareFrame( ak ).isNull(); } ), "B sees 'paused' and NO stale picture" ); CHECK( User( *B, ak ).streamInfo == "Paused" && A->shareFrame( ak ).isNull() );
	int st = Fake::starts; A->pauseShare( false ); CHECK( !A->sharePaused() && Fake::live == 1 && Fake::starts == st + 1, "resume starts capture again, on the same source" ); CHECK( WaitFor( [&] { return !B->shareFrame( ak ).isNull() && !User( *B, ak ).sharePaused; } ), "and the picture returns" );
	printf( "viewer keyframe path: a viewer who joins late\n" );
	{ B->leaveVoice(); QThread::msleep( 400 ); QApplication::processEvents(); B->joinVoice( g ); CHECK( WaitFor( [&] { return User( *B, ak ).sharing && !B->shareFrame( ak ).isNull(); } ), "a late joiner gets the picture (a keyframe is sent for it)" ); }
	printf( "the selected source disappears\n" );
	{ notes.clear(); int st2 = Fake::starts; Fake::last->Lose(); CHECK( WaitFor( [&] { return !A->sharing(); } ), "sharing stops" ); CHECK( Fake::live == 0 && Fake::starts == st2, "nothing else is captured instead" ); CHECK( !notes.isEmpty() && notes.last().contains( "Choose" ), "the user is told to choose again: %s", notes.isEmpty() ? "" : qPrintable( notes.last() ) ); CHECK( WaitFor( [&] { return !User( *B, ak ).sharing && B->shareFrame( ak ).isNull(); } ), "viewers lose the share and the picture" ); }
	printf( "connection lost: capture stops, and does not come back by itself\n" );
	{ CHECK( A->startShareSource( "screen:fake1", ShareRes::P720, 30 ) ); CHECK( WaitFor( [&] { return !B->shareFrame( ak ).isNull(); } ) ); notes.clear(); B->dropConnectionsForTest(); CHECK( WaitFor( [&] { return !A->sharing(); }, 20000 ), "the connection to the only viewer is lost: sharing stopped" ); CHECK( Fake::live == 0 ); CHECK( WaitFor( [&] { for ( auto &n : notes ) if ( n.contains( "interrupted" ) ) return true; return false; } ), "the user is told why" );
	  QThread::msleep( 500 ); QApplication::processEvents(); CHECK( !A->sharing() && Fake::live == 0, "it does not restart on its own" ); }
	printf( "leaving the call ends capture\n" );
	{ B = std::make_unique<NodeBackend>( ob ); B->addContact( A->myKey(), A->listenAddress() ); CHECK( WaitFor( [&] { return !B->rooms().isEmpty(); } ) ); QString g2; for ( auto &r : B->rooms() ) if ( r.group ) g2 = r.id; if ( !g2.isEmpty() ) B->joinVoice( g2 ); CHECK( WaitFor( [&] { return A->voiceUsers().size() == 2; }, 20000 ) ); CHECK( A->startShareSource( "screen:fake1", ShareRes::P480, 15 ) && Fake::live == 1 ); A->leaveVoice(); CHECK( !A->sharing() && Fake::live == 0 && A->voiceRoom().isEmpty(), "leaving the call stops the capturer" ); }
	A.reset(); B.reset(); printf( "\n%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

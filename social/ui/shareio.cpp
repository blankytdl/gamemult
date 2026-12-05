#include "shareio.h"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QImage>
#include <QPixmap>
#include <QScreen>
#include <QThread>
#if defined( GL_HAVE_QSCREENCAPTURE ) && QT_VERSION >= QT_VERSION_CHECK( 6, 5, 0 )
#define GL_QSCREENCAPTURE_ACTIVE 1
#include <QMediaCaptureSession>
#include <QScreenCapture>
#include <QVideoFrame>
#include <QVideoSink>
#endif
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
namespace gl::social {
namespace {
// Portable fallback: grabs a QScreen on its own thread. (QScreen::grabWindow is used off the GUI thread here; it is reliable on Windows/X11 but not
// guaranteed by Qt on every platform, which is why the native capturer is preferred on Windows.) No cursor can be drawn by this path.
class QtGrab : public media::Capturer {
public:
	~QtGrab() override { Stop(); }
	bool Start( const media::CaptureSource &src, int fps, bool, std::string &err ) override {
		if( running_ ) { err = "already capturing"; return false; } id_ = QString::fromStdString( src.id ); if( !Find() ) { err = "that display is not available"; return false; }
		fps_ = qBound( 1, fps, 60 ); stop_ = false; running_ = true; th_ = std::thread( [this] { Loop(); } ); return true;
	}
	void Stop() override { { std::lock_guard<std::mutex> g( mu_ ); stop_ = true; } cv_.notify_all(); running_ = false; if( th_.joinable() && th_.get_id() != std::this_thread::get_id() ) th_.join(); }
	void SetCursor( bool ) override {} void SetFps( int f ) override { fps_ = qBound( 1, f, 60 ); }
private:
	QScreen *Find() { for( QScreen *s : QGuiApplication::screens() ) if( ( "screen:" + s->name() ) == id_ ) return s; return nullptr; }
	void Loop() {
		auto next = std::chrono::steady_clock::now();
		while( true ) {
			{ std::unique_lock<std::mutex> l( mu_ ); if( cv_.wait_until( l, next, [this] { return stop_; } ) ) break; } next = std::chrono::steady_clock::now() + std::chrono::milliseconds( 1000 / fps_ );
			QScreen *s = Find(); if( !s ) { running_ = false; if( onLost ) onLost( "The shared display is no longer available. Choose a screen to share again." ); break; }
			QImage im = s->grabWindow( 0 ).toImage().convertToFormat( QImage::Format_RGB32 ); if( im.isNull() || im.width() < 16 ) continue; if( onFrame ) onFrame( im.constBits(), im.width(), im.height(), int( im.bytesPerLine() ) );
		}
	}
	QString id_; std::atomic<int> fps_{ 30 }; std::atomic<bool> running_{ false }; bool stop_ = false; std::mutex mu_; std::condition_variable cv_; std::thread th_;
};
#ifdef GL_QSCREENCAPTURE_ACTIVE
// Qt 6.5+ screen capture (QScreenCapture -> QMediaCaptureSession -> QVideoSink). Everything lives on the GUI thread (Qt requires it), so onFrame is called from the GUI thread
// here, not from a capture thread: the sender copies the frame before it returns, like with the other capturers. It has NO cursor control and NO frame-rate setting of its own: the
// requested fps is enforced by dropping frames. Screens only (no window capture). Opt-in: GL_QSCREENCAPTURE=1. Written without Qt 6.5 at hand: never compiled or run.
class QtScreenCapture : public media::Capturer {
public:
	~QtScreenCapture() override { Stop(); }
	bool Start( const media::CaptureSource &src, int fps, bool, std::string &err ) override {
		bool ok = false; onGui( [&] { ok = startGui( src, fps, err ); } ); return ok;
	}
	void Stop() override { onGui( [this] { stopGui(); } ); }
	void SetCursor( bool ) override {} void SetFps( int f ) override { fps_ = qBound( 1, f, 60 ); }
private:
	static void onGui( const std::function<void()> &f ) { if( QThread::currentThread() == QCoreApplication::instance()->thread() ) f(); else QMetaObject::invokeMethod( QCoreApplication::instance(), f, Qt::BlockingQueuedConnection ); }
	bool startGui( const media::CaptureSource &src, int fps, std::string &err ) {
		if( cap_ ) { err = "already capturing"; return false; } QScreen *scr = nullptr; const QString id = QString::fromStdString( src.id );
		for( QScreen *s : QGuiApplication::screens() ) if( ( "screen:" + s->name() ) == id ) scr = s; if( !scr ) { err = "that display is not available"; return false; }
		fps_ = qBound( 1, fps, 60 ); cap_ = new QScreenCapture; sess_ = new QMediaCaptureSession; sink_ = new QVideoSink; cap_->setScreen( scr ); sess_->setScreenCapture( cap_ ); sess_->setVideoSink( sink_ ); last_ = {};
		QObject::connect( sink_, &QVideoSink::videoFrameChanged, sink_, [this]( const QVideoFrame &f ) {
			auto now = std::chrono::steady_clock::now(); if( last_.time_since_epoch().count() && now - last_ < std::chrono::milliseconds( 1000 / fps_ ) ) return; last_ = now;
			QImage im = f.toImage(); if( im.isNull() || im.width() < 16 ) return; im = im.convertToFormat( QImage::Format_RGB32 ); if( onFrame ) onFrame( im.constBits(), im.width(), im.height(), int( im.bytesPerLine() ) ); } );
		QObject::connect( cap_, &QScreenCapture::errorOccurred, sink_, [this]( QScreenCapture::Error, const QString &msg ) { if( onLost ) onLost( msg.isEmpty() ? std::string( "The shared display is no longer available. Choose a screen to share again." ) : msg.toStdString() ); } );
		cap_->start(); if( !cap_->isActive() ) { /* start() is asynchronous: an error arrives through errorOccurred */ } return true;
	}
	void stopGui() { if( !cap_ ) return; cap_->stop(); delete sink_; delete sess_; delete cap_; sink_ = nullptr; sess_ = nullptr; cap_ = nullptr; }
	QScreenCapture *cap_ = nullptr; QMediaCaptureSession *sess_ = nullptr; QVideoSink *sink_ = nullptr; std::atomic<int> fps_{ 30 }; std::chrono::steady_clock::time_point last_{};
};
#endif
}
QList<ShareSource> ListShareSources() {
	QList<ShareSource> out;
#ifdef _WIN32
	for( auto &s : media::ListNativeSources( { uint32_t( QCoreApplication::applicationPid() ) } ) ) { ShareSource x; x.id = QString::fromStdString( s.id ); x.name = QString::fromStdString( s.name ); x.isWindow = s.window; x.w = s.w; x.h = s.h; out.append( x ); }   // GameLink's own windows are not offered (and so cannot be captured by accident)
	if( !out.isEmpty() ) return out;
#endif
	int n = 0; for( QScreen *s : QGuiApplication::screens() ) { ShareSource x; x.id = "screen:" + s->name(); QSize sz = s->size() * s->devicePixelRatio(); x.w = sz.width(); x.h = sz.height(); x.name = QString( "Display %1%2 - %3x%4" ).arg( ++n ).arg( s == QGuiApplication::primaryScreen() ? " (main)" : "" ).arg( x.w ).arg( x.h ); out.append( x ); }
	return out;
}
std::unique_ptr<media::Capturer> MakeCapturer() {
#ifdef _WIN32
	if( auto c = media::MakeNativeCapturer() ) return c;
#endif
#ifdef GL_QSCREENCAPTURE_ACTIVE
	if( qEnvironmentVariableIntValue( "GL_QSCREENCAPTURE" ) == 1 ) return std::make_unique<QtScreenCapture>();   // opt-in, see the class comment
#endif
	return std::make_unique<QtGrab>();
}
}

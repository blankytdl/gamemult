// Windows capture with plain GDI: works on every supported Windows version and on old hardware, supports a chosen monitor OR a chosen window, and lets
// us decide whether the mouse cursor is drawn. (Desktop Duplication would be lighter on the GPU; GDI keeps the dependency list empty.)
#include "capture.h"
#ifdef _WIN32
#include <windows.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
namespace gl::social::media {
namespace {
std::string Utf8( const std::wstring &w ) { if( w.empty() ) return {}; int n = WideCharToMultiByte( CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr ); std::string s( n, '\0' ); WideCharToMultiByte( CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr ); return s; }
std::wstring Wide( const std::string &s ) { if( s.empty() ) return {}; int n = MultiByteToWideChar( CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0 ); std::wstring w( n, L'\0' ); MultiByteToWideChar( CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n ); return w; }
struct MonCtx { std::vector<CaptureSource> *out; int n; };
BOOL CALLBACK MonProc( HMONITOR m, HDC, LPRECT, LPARAM l ) { auto *c = (MonCtx *)l; MONITORINFOEXW mi{}; mi.cbSize = sizeof mi; if( !GetMonitorInfoW( m, &mi ) ) return TRUE; CaptureSource s; s.id = "monitor:" + Utf8( mi.szDevice ); s.w = mi.rcMonitor.right - mi.rcMonitor.left; s.h = mi.rcMonitor.bottom - mi.rcMonitor.top; ++c->n; s.name = "Display " + std::to_string( c->n ) + ( ( mi.dwFlags & MONITORINFOF_PRIMARY ) ? " (main)" : "" ) + " - " + std::to_string( s.w ) + "x" + std::to_string( s.h ); c->out->push_back( s ); return TRUE; }
struct WinCtx { std::vector<CaptureSource> *out; const std::vector<uint32_t> *ign; };
BOOL CALLBACK WinProc( HWND h, LPARAM l ) {
	auto *c = (WinCtx *)l; if( !IsWindowVisible( h ) || IsIconic( h ) || GetWindow( h, GW_OWNER ) ) return TRUE; LONG ex = GetWindowLongW( h, GWL_EXSTYLE ); if( ex & WS_EX_TOOLWINDOW ) return TRUE; wchar_t t[256] = {}; if( GetWindowTextW( h, t, 255 ) == 0 ) return TRUE;
	DWORD pid = 0; GetWindowThreadProcessId( h, &pid ); for( auto p : *c->ign ) if( p == pid ) return TRUE; RECT r; if( !GetWindowRect( h, &r ) || r.right - r.left < 64 || r.bottom - r.top < 64 ) return TRUE;
	CaptureSource s; s.window = true; s.id = "window:" + std::to_string( (unsigned long long)(uintptr_t)h ); s.name = Utf8( t ); s.w = r.right - r.left; s.h = r.bottom - r.top; c->out->push_back( s ); return TRUE;
}
class WinGdi : public Capturer {
public:
	~WinGdi() override { Stop(); }
	bool Start( const CaptureSource &src, int fps, bool cursor, std::string &err ) override {
		if( running_ ) { err = "already capturing"; return false; } src_ = src; fps_ = fps < 1 ? 1 : fps > 60 ? 60 : fps; cursor_ = cursor; hwnd_ = nullptr; mon_.clear();
		if( src.id.rfind( "window:", 0 ) == 0 ) { hwnd_ = (HWND)(uintptr_t)std::stoull( src.id.substr( 7 ) ); if( !IsWindow( hwnd_ ) ) { err = "that window is no longer open"; return false; } }
		else if( src.id.rfind( "monitor:", 0 ) == 0 ) { mon_ = Wide( src.id.substr( 8 ) ); RECT r; if( !MonitorRect( r ) ) { err = "that display is not available"; return false; } }
		else { err = "unknown capture source"; return false; }
		stop_ = false; running_ = true; th_ = std::thread( [this] { Loop(); } ); return true;
	}
	void Stop() override { { std::lock_guard<std::mutex> g( mu_ ); stop_ = true; } cv_.notify_all(); running_ = false; if( th_.joinable() && th_.get_id() != std::this_thread::get_id() ) th_.join(); }   /* always joins, even after the capture thread ended itself (source lost); never call from onFrame/onLost */
	void SetCursor( bool on ) override { cursor_ = on; } void SetFps( int f ) override { fps_ = f < 1 ? 1 : f > 60 ? 60 : f; }
private:
	bool MonitorRect( RECT &r ) { struct C { std::wstring dev; RECT r; bool ok; } c{ mon_, {}, false }; EnumDisplayMonitors( nullptr, nullptr, []( HMONITOR m, HDC, LPRECT, LPARAM l ) -> BOOL { auto *c = (C *)l; MONITORINFOEXW mi{}; mi.cbSize = sizeof mi; if( GetMonitorInfoW( m, &mi ) && c->dev == mi.szDevice ) { c->r = mi.rcMonitor; c->ok = true; return FALSE; } return TRUE; }, (LPARAM)&c ); r = c.r; return c.ok; }
	void Lost( const std::string &why ) { running_ = false; if( onLost ) onLost( why ); }
	void Loop() {
		HDC screen = GetDC( nullptr ); HDC mem = CreateCompatibleDC( screen ); HBITMAP bmp = nullptr; void *bits = nullptr; int bw = 0, bh = 0; auto next = std::chrono::steady_clock::now();
		while( true ) {
			{ std::unique_lock<std::mutex> l( mu_ ); if( cv_.wait_until( l, next, [this] { return stop_; } ) ) break; } next = std::chrono::steady_clock::now() + std::chrono::milliseconds( 1000 / fps_ );
			RECT r{}; if( hwnd_ ) { if( !IsWindow( hwnd_ ) ) { Lost( "The shared window was closed. Choose a window or screen to share again." ); break; } if( IsIconic( hwnd_ ) ) continue; if( !GetWindowRect( hwnd_, &r ) ) continue; }   // minimised: nothing to send (and never the desktop instead)
			else if( !MonitorRect( r ) ) { Lost( "The shared display is no longer available. Choose a screen to share again." ); break; }
			int w = r.right - r.left, h = r.bottom - r.top; if( w < 16 || h < 16 || w > 16384 || h > 16384 ) continue;
			if( w != bw || h != bh ) { if( bmp ) DeleteObject( bmp ); BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB; bmp = CreateDIBSection( screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0 ); if( !bmp ) { Lost( "Windows could not allocate a capture buffer." ); break; } SelectObject( mem, bmp ); bw = w; bh = h; }
			bool ok; if( hwnd_ ) { HDC wd = GetWindowDC( hwnd_ ); ok = PrintWindow( hwnd_, mem, 0x2 /*PW_RENDERFULLCONTENT*/ ) != 0; if( !ok ) ok = BitBlt( mem, 0, 0, w, h, wd, 0, 0, SRCCOPY ) != 0; ReleaseDC( hwnd_, wd ); } else ok = BitBlt( mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT ) != 0;
			if( !ok ) continue;
			if( cursor_ ) { CURSORINFO ci{}; ci.cbSize = sizeof ci; if( GetCursorInfo( &ci ) && ( ci.flags & CURSOR_SHOWING ) ) { ICONINFO ii{}; if( GetIconInfo( ci.hCursor, &ii ) ) { DrawIconEx( mem, ci.ptScreenPos.x - r.left - (int)ii.xHotspot, ci.ptScreenPos.y - r.top - (int)ii.yHotspot, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL ); if( ii.hbmMask ) DeleteObject( ii.hbmMask ); if( ii.hbmColor ) DeleteObject( ii.hbmColor ); } } }   // drawn only when the streamer wants it
			if( onFrame ) onFrame( (const uint8_t *)bits, w, h, w * 4 );
		}
		if( bmp ) DeleteObject( bmp ); DeleteDC( mem ); ReleaseDC( nullptr, screen );
	}
	CaptureSource src_; HWND hwnd_ = nullptr; std::wstring mon_; std::atomic<int> fps_{ 30 }; std::atomic<bool> cursor_{ true }, running_{ false }; bool stop_ = false; std::mutex mu_; std::condition_variable cv_; std::thread th_;
};
}
}
namespace gl::social::media {
std::vector<CaptureSource> ListNativeSources( const std::vector<uint32_t> &ign ) { std::vector<CaptureSource> v; MonCtx mc{ &v, 0 }; EnumDisplayMonitors( nullptr, nullptr, MonProc, (LPARAM)&mc ); WinCtx wc{ &v, &ign }; EnumWindows( WinProc, (LPARAM)&wc ); return v; }
std::unique_ptr<Capturer> MakeNativeCapturer() { return std::make_unique<WinGdi>(); }
}
#else
namespace gl::social::media {
std::vector<CaptureSource> ListNativeSources( const std::vector<uint32_t> & ) { return {}; }
std::unique_ptr<Capturer> MakeNativeCapturer() { return nullptr; }
}
#endif

// Windows-only: the GDI capturer against a real (Wine/Xvfb or Windows) desktop and a window we create. Run: capture_test.exe
#include "../media/capture.h"
#include <windows.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>
using namespace gl::social::media;
static int g_pass = 0, g_fail = 0;
#define CHECK(x, ...) do { if( x ) ++g_pass; else { ++g_fail; std::printf( "FAIL %s:%d  %s\n", __FILE__, __LINE__, #x ); fflush( stdout ); } } while( 0 )
template<class F> static bool WaitFor( F f, int ms = 6000 ) { auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds( ms ); while( !f() ) { MSG m; while( PeekMessageW( &m, nullptr, 0, 0, PM_REMOVE ) ) { TranslateMessage( &m ); DispatchMessageW( &m ); } if( std::chrono::steady_clock::now() > end ) return false; Sleep( 10 ); } return true; }
static LRESULT CALLBACK Proc( HWND h, UINT m, WPARAM w, LPARAM l ) { if( m == WM_PAINT ) { PAINTSTRUCT ps; HDC dc = BeginPaint( h, &ps ); RECT r; GetClientRect( h, &r ); HBRUSH b = CreateSolidBrush( RGB( 220, 30, 30 ) ); FillRect( dc, &r, b ); DeleteObject( b ); EndPaint( h, &ps ); return 0; } return DefWindowProcW( h, m, w, l ); }
static bool UnderWine() { HMODULE n = GetModuleHandleW( L"ntdll.dll" ); return n && GetProcAddress( n, "wine_get_version" ); }
int main() {
	WNDCLASSW wc{}; wc.lpfnWndProc = Proc; wc.hInstance = GetModuleHandleW( nullptr ); wc.lpszClassName = L"GLCapTest"; RegisterClassW( &wc ); HWND w = CreateWindowW( L"GLCapTest", L"GL capture test window", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 320, 240, nullptr, nullptr, wc.hInstance, nullptr ); CHECK( w != nullptr );
	WaitFor( [] { return false; }, 400 ); UpdateWindow( w );
	auto src = ListNativeSources(); CHECK( !src.empty() ); bool haveMon = false, haveWin = false; CaptureSource mon, win; for( auto &s : src ) { if( !s.window && !haveMon ) { mon = s; haveMon = true; } if( s.window && s.name == "GL capture test window" ) { win = s; haveWin = true; } }
	CHECK( haveMon && mon.w > 100 && mon.h > 100 && mon.name.find( "Display" ) == 0, "a monitor is listed with its size" ); CHECK( haveWin && win.w >= 200 && win.h >= 150, "our window is listed by its title" );
	auto mine = ListNativeSources( { GetCurrentProcessId() } ); bool stillThere = false; for( auto &s : mine ) if( s.window && s.name == "GL capture test window" ) stillThere = true; CHECK( !stillThere, "windows of an ignored process (GameLink's own) are not offered" );
	{	// monitor
		auto c = MakeNativeCapturer(); std::atomic<int> n{ 0 }, bw{ 0 }, bh{ 0 }, monpx{ -1 }; std::atomic<int> nonBlack{ 0 }; c->onFrame = [&]( const uint8_t *p, int fw, int fh, int stride ) { bw = fw; bh = fh; ++n; if( fw > 300 && fh > 260 ) monpx = ( p[( 160 * stride ) + 200 * 4 + 2] << 16 ) | ( p[( 160 * stride ) + 200 * 4 + 1] << 8 ) | p[( 160 * stride ) + 200 * 4]; if( stride == fw * 4 && fw > 0 ) for( int i = 0; i < fw * fh * 4; i += 4 * 997 ) if( p[i] | p[i + 1] | p[i + 2] ) { ++nonBlack; break; } };
		std::string err; CHECK( c->Start( mon, 20, true, err ), "%s", err.c_str() ); CHECK( WaitFor( [&] { return n >= 8; } ), "frames arrive" ); CHECK( bw == mon.w && bh == mon.h, "monitor frame is %dx%d (expected %dx%d)", bw.load(), bh.load(), mon.w, mon.h ); CHECK( nonBlack > 0, "the picture is not empty" ); std::printf( "  desktop pixel at the test window centre: 0x%06x\n", monpx.load() ); CHECK( monpx == 0xdc1e1e, "monitor capture shows the real desktop: the test window's red at its centre" );
		int before = n; c->SetFps( 5 ); Sleep( 1200 ); int slow = n - before; CHECK( slow <= 9, "SetFps slows capture (%d frames in 1.2 s)", slow ); c->Stop(); int after = n; Sleep( 300 ); CHECK( n == after, "after Stop() no frame arrives" ); c->Stop();
	}
	{	// window: real pixels, and the window closing is reported without any desktop fallback
		auto c = MakeNativeCapturer(); std::atomic<int> n{ 0 }, bw{ 0 }, bh{ 0 }, red{ 0 }, lastpx{ 0 }; std::atomic<bool> lost{ false }; std::string why; std::mutex m; c->onFrame = [&]( const uint8_t *p, int fw, int fh, int stride ) { bw = fw; bh = fh; ++n; const uint8_t *q = p + ( size_t( fh / 2 ) * stride + size_t( fw / 2 ) * 4 ); if( q[2] > 180 && q[1] < 80 && q[0] < 80 ) ++red; lastpx = ( q[2] << 16 ) | ( q[1] << 8 ) | q[0]; };
		c->onLost = [&]( const std::string &s ) { std::lock_guard<std::mutex> g( m ); why = s; lost = true; }; std::string err; CHECK( c->Start( win, 20, false, err ), "%s", err.c_str() ); CHECK( WaitFor( [&] { return n >= 5; } ) ); CHECK( bw == win.w && bh == win.h, "window frame is the window's size (%dx%d)", bw.load(), bh.load() ); if( UnderWine() ) std::printf( "  NOTE: window-pixel check NOT verified under Wine (PrintWindow limitation): needs a real Windows run\n" ); else CHECK( red > 0, "the window's own pixels are captured (red centre)" );
		int framesAtClose = n; DestroyWindow( w ); CHECK( WaitFor( [&] { return lost.load(); } ), "closing the window is reported" ); { std::lock_guard<std::mutex> g( m ); CHECK( why.find( "window" ) != std::string::npos, "message: %s", why.c_str() ); } Sleep( 300 ); int final = n; Sleep( 300 ); CHECK( n == final && final <= framesAtClose + 3, "nothing (and certainly not the desktop) is captured after the window is gone" ); c->Stop();
		auto d = MakeNativeCapturer(); CHECK( !d->Start( win, 10, false, err ) && !err.empty(), "a window that no longer exists cannot be started: %s", err.c_str() );
	}
	{	// refusing bad sources
		auto c = MakeNativeCapturer(); std::string err; CaptureSource bad; bad.id = "monitor:\\\\.\\DISPLAY99"; CHECK( !c->Start( bad, 10, true, err ) && !err.empty() ); bad.id = "nonsense"; CHECK( !c->Start( bad, 10, true, err ) ); bad.id = "window:12345678"; CHECK( !c->Start( bad, 10, true, err ) );
	}
	std::printf( "capture_test: %d passed, %d failed\n", g_pass, g_fail ); fflush( stdout ); return g_fail ? 1 : 0;
}

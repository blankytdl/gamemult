// GameLink overlay: a small always-on-top, click-through, never-focused window that shows the session (members, ping,
// direct/relay) over games running in borderless-windowed or windowed mode.
//
// It deliberately does NOT inject into the game or hook its graphics API, so it cannot trip anti-cheat and cannot crash a game.
// The price: it cannot draw over EXCLUSIVE fullscreen. (A D3D11 in-process overlay would, but needs injection; see docs/OVERLAY.md.)
//   Ctrl+Shift+F10  show/hide        Ctrl+Shift+F11  quit
// It only reads the service's `status` over the control pipe.
#ifdef _WIN32
#include <gl/json.h>
#include <windows.h>
#include <string>
#include <vector>

using namespace gl;
static HWND gWnd; static bool gShown = true; static std::vector<std::wstring> gLines; static const UINT_PTR kTimer = 1;
static std::wstring W( const std::string &s ) { if ( s.empty() ) return L""; int n = MultiByteToWideChar( CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0 ); std::wstring w( n, 0 ); MultiByteToWideChar( CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n ); return w; }

static bool Ask( const std::string &req, std::string &resp ) {
	HANDLE h = CreateFileW( L"\\\\.\\pipe\\GameLinkControl", GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr ); if ( h == INVALID_HANDLE_VALUE ) return false;
	std::string r = req + "\n"; DWORD w; bool ok = WriteFile( h, r.data(), (DWORD)r.size(), &w, nullptr ) != 0; resp.clear(); char b[4096]; DWORD n;
	while ( ok && resp.find( '\n' ) == std::string::npos && ReadFile( h, b, sizeof( b ), &n, nullptr ) && n ) { resp.append( b, n ); if ( resp.size() > ( 1 << 20 ) ) break; }
	CloseHandle( h ); return ok && !resp.empty();
}
static void Refresh() {
	std::string resp; Json j; gLines.clear();
	if ( !Ask( "{\"cmd\":\"status\"}", resp ) || !ParseJson( resp, j ) || j.type != Json::Obj || !j.get( "ok" ) ) { gLines.push_back( L"GameLink: service not running" ); }
	else {
		std::string st = j.str( "state" );
		if ( st == "idle" ) { gLines.clear(); }
		else {
			gLines.push_back( L"GameLink  " + W( st ) + L"   " + W( j.str( "vip" ) ) );
			if ( auto *pl = j.get( "peerList" ) ) if ( pl->type == Json::Arr ) for ( auto &p : pl->a ) {
				int ping = (int)p.num( "pingMs", -1 ); auto *rl = p.get( "relayed" ); bool relayed = rl && rl->type == Json::Bool && rl->b;
				gLines.push_back( L"  " + W( p.str( "key" ).substr( 0, 8 ) ) + L"   " + ( ping >= 0 ? std::to_wstring( ping ) + L" ms" : L"…" ) + L"   " + ( relayed ? L"relay" : L"direct" ) );
			}
		}
	}
	int h = gLines.empty() ? 0 : 12 + (int)gLines.size() * 20; SetWindowPos( gWnd, HWND_TOPMOST, 16, 16, 360, h ? h : 1, SWP_NOACTIVATE | ( gShown && h ? SWP_SHOWWINDOW : SWP_HIDEWINDOW ) );
	InvalidateRect( gWnd, nullptr, TRUE );
}
static LRESULT CALLBACK Proc( HWND w, UINT m, WPARAM wp, LPARAM lp ) {
	switch ( m ) {
	case WM_TIMER: Refresh(); return 0;
	case WM_HOTKEY: if ( wp == 1 ) { gShown = !gShown; Refresh(); } else if ( wp == 2 ) PostQuitMessage( 0 ); return 0;
	case WM_ERASEBKGND: return 1;
	case WM_PAINT: {
		PAINTSTRUCT ps; HDC dc = BeginPaint( w, &ps ); RECT rc; GetClientRect( w, &rc ); HBRUSH bg = CreateSolidBrush( RGB( 16, 20, 28 ) ); FillRect( dc, &rc, bg ); DeleteObject( bg );
		SetBkMode( dc, TRANSPARENT ); SetTextColor( dc, RGB( 230, 235, 245 ) ); HFONT f = CreateFontW( 16, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI" ); HGDIOBJ old = SelectObject( dc, f );
		int y = 6; for ( auto &l : gLines ) { TextOutW( dc, 10, y, l.c_str(), (int)l.size() ); y += 20; }
		SelectObject( dc, old ); DeleteObject( f ); EndPaint( w, &ps ); return 0; }
	case WM_NCHITTEST: return HTTRANSPARENT;   // clicks go to the game
	case WM_DESTROY: PostQuitMessage( 0 ); return 0;
	}
	return DefWindowProcW( w, m, wp, lp );
}
int WINAPI wWinMain( HINSTANCE inst, HINSTANCE, PWSTR, int ) {
	HANDLE once = CreateMutexW( nullptr, TRUE, L"Local\\GameLinkOverlay" ); if ( GetLastError() == ERROR_ALREADY_EXISTS ) return 0;
	WNDCLASSW wc{}; wc.lpfnWndProc = Proc; wc.hInstance = inst; wc.lpszClassName = L"GameLinkOverlay"; wc.hCursor = LoadCursor( nullptr, IDC_ARROW ); RegisterClassW( &wc );
	gWnd = CreateWindowExW( WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"GameLink", WS_POPUP, 16, 16, 360, 1, nullptr, nullptr, inst, nullptr );
	SetLayeredWindowAttributes( gWnd, 0, 210, LWA_ALPHA );
	RegisterHotKey( gWnd, 1, MOD_CONTROL | MOD_SHIFT, VK_F10 ); RegisterHotKey( gWnd, 2, MOD_CONTROL | MOD_SHIFT, VK_F11 );
	SetTimer( gWnd, kTimer, 1000, nullptr ); Refresh();
	MSG msg; while ( GetMessageW( &msg, nullptr, 0, 0 ) > 0 ) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
	CloseHandle( once ); return 0;
}
#endif

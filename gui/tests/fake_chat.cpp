// Stand-in for chat\gamelink-chat.exe used by the native-window scenarios (the real chat is a Qt program; these tests are about the HOST side:
// launching once, embedding as a child window, resizing, hiding, crash handling, clean shutdown). Behaviour is chosen with GL_FAKE_CHAT_MODE:
//   (unset)  normal: create a child window of the --embed parent, run until told to close
//   exit7    exit immediately with code 7 (a crash)       lock   exit with code 3 (another chat already running)
//   slow     wait 2 seconds before showing its window     none   run but never create a window (start-up timeout)
// Every start is appended to the file named by GL_FAKE_CHAT_LOG.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
static LRESULT CALLBACK Proc( HWND h, UINT m, WPARAM w, LPARAM l ) { if ( m == WM_CLOSE ) { DestroyWindow( h ); return 0; } if ( m == WM_DESTROY ) { PostQuitMessage( 0 ); return 0; } if ( m == WM_PAINT ) { PAINTSTRUCT ps; HDC dc = BeginPaint( h, &ps ); RECT r; GetClientRect( h, &r ); FillRect( dc, &r, (HBRUSH)GetStockObject( GRAY_BRUSH ) ); EndPaint( h, &ps ); return 0; } return DefWindowProcW( h, m, w, l ); }
int WINAPI wWinMain( HINSTANCE inst, HINSTANCE, PWSTR cmd, int ) {
	wchar_t mode[64] = L""; GetEnvironmentVariableW( L"GL_FAKE_CHAT_MODE", mode, 64 ); wchar_t log[MAX_PATH] = L""; bool embed = wcsstr( cmd, L"--embed" ) != nullptr;
	if ( GetEnvironmentVariableW( L"GL_FAKE_CHAT_LOG", log, MAX_PATH ) ) if ( FILE *f = _wfopen( log, L"a" ) ) { fprintf( f, embed ? "start embed\n" : "start standalone\n" ); fclose( f ); }
	if ( !wcscmp( mode, L"exit7" ) ) return 7; if ( !wcscmp( mode, L"lock" ) ) return 3;
	HWND parent = nullptr; if ( embed ) { const wchar_t *p = wcsstr( cmd, L"--embed" ) + 8; parent = (HWND)(uintptr_t)wcstoull( p, nullptr, 16 ); if ( !IsWindow( parent ) ) parent = nullptr; }
	WNDCLASSW wc{}; wc.lpfnWndProc = Proc; wc.hInstance = inst; wc.lpszClassName = L"GLFakeChat"; RegisterClassW( &wc );
	if ( !wcscmp( mode, L"slow" ) ) Sleep( 2000 );
	if ( !wcscmp( mode, L"none" ) ) { MSG m; while ( GetMessageW( &m, nullptr, 0, 0 ) > 0 ) { TranslateMessage( &m ); DispatchMessageW( &m ); } return 0; }
	HWND w = parent ? CreateWindowW( L"GLFakeChat", L"fake chat", WS_CHILD | WS_VISIBLE, 0, 0, 100, 100, parent, nullptr, inst, nullptr ) : CreateWindowW( L"GLFakeChat", L"fake chat (standalone)", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 600, 400, nullptr, nullptr, inst, nullptr );
	if ( !w ) return 5; MSG m; while ( GetMessageW( &m, nullptr, 0, 0 ) > 0 ) { TranslateMessage( &m ); DispatchMessageW( &m ); } return 0;
}

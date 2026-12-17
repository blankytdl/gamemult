// A stand-in for a game in the native-window scenarios: it records that it started (GL_FAKE_GAME_LOG, one line per start), stays alive for GL_FAKE_GAME_MS (default 1500) and exits.
#define UNICODE
#define _UNICODE
#include <windows.h>
int WINAPI wWinMain( HINSTANCE, HINSTANCE, LPWSTR, int ) {
	wchar_t log[MAX_PATH * 2], ms[16]; if ( GetEnvironmentVariableW( L"GL_FAKE_GAME_LOG", log, MAX_PATH * 2 ) ) { HANDLE f = CreateFileW( log, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr ); if ( f != INVALID_HANDLE_VALUE ) { DWORD n; WriteFile( f, "start\n", 6, &n, nullptr ); CloseHandle( f ); } }
	DWORD wait = GetEnvironmentVariableW( L"GL_FAKE_GAME_MS", ms, 16 ) ? (DWORD)_wtoi( ms ) : 1500; Sleep( wait ); return 0;
}

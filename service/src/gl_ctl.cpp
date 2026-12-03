// gl_ctl: tiny control-pipe client for the GameLink service (diagnostics and CI).
//   gl_ctl "<json request>"   -> prints the one-line JSON response, exit 0 if "ok":true, 1 if not, 2 if the service is unreachable
#ifdef _WIN32
#include <windows.h>
#include <cstdio>
#include <string>
int wmain( int argc, wchar_t **argv ) {
	if ( argc != 2 ) { fprintf( stderr, "usage: gl_ctl \"<json request>\"\n" ); return 2; }
	int n = WideCharToMultiByte( CP_UTF8, 0, argv[1], -1, nullptr, 0, nullptr, nullptr ); std::string req( n > 0 ? n - 1 : 0, 0 ); WideCharToMultiByte( CP_UTF8, 0, argv[1], -1, &req[0], n, nullptr, nullptr ); req += "\n";
	const wchar_t *name = L"\\\\.\\pipe\\GameLinkControl"; HANDLE h = INVALID_HANDLE_VALUE;
	for ( int i = 0; i < 50 && h == INVALID_HANDLE_VALUE; i++ ) { h = CreateFileW( name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr ); if ( h == INVALID_HANDLE_VALUE ) { if ( GetLastError() == ERROR_PIPE_BUSY ) WaitNamedPipeW( name, 200 ); else Sleep( 200 ); } }
	if ( h == INVALID_HANDLE_VALUE ) { fprintf( stderr, "cannot reach the GameLink service (error %lu)\n", GetLastError() ); return 2; }
	DWORD w; if ( !WriteFile( h, req.data(), (DWORD)req.size(), &w, nullptr ) ) return 2;
	std::string resp; char b[4096]; DWORD r;
	while ( resp.find( '\n' ) == std::string::npos && ReadFile( h, b, sizeof( b ), &r, nullptr ) && r ) resp.append( b, r );
	CloseHandle( h ); printf( "%s", resp.c_str() ); if ( resp.empty() || resp.back() != '\n' ) printf( "\n" );
	return resp.find( "\"ok\":true" ) != std::string::npos ? 0 : 1;
}
#endif

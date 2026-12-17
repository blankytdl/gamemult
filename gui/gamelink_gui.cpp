// GameLink - native Windows window (Win32 + common controls; no web view, no browser).
// Talks to the GameLink service over its control pipe (same JSON commands as docs/SERVICE.md).
// Every pipe call runs on a worker thread; results come back to the UI thread as window messages, so the window never freezes
// while a host/join/diagnostic takes seconds.
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef _WIN32_IE
#define _WIN32_IE 0x0600
#endif
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <memory>
#include <vector>
#include <ctime>
#include <gl/json.h>
#include "ids.h"
#include "netview.h"
#include "update_client.h"

using namespace gl;
#ifndef GL_VERSION_STRING
#define GL_VERSION_STRING "0.0.0-dev"
#endif

// ---------------------------------------------------------------- text helpers
static std::wstring W( const std::string &s ) { if ( s.empty() ) return L""; int n = MultiByteToWideChar( CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0 ); std::wstring w( n, 0 ); MultiByteToWideChar( CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n ); return w; }
static size_t LastPathSeparator( const std::wstring &s ) {
	for ( size_t i = s.size(); i > 0; --i )
		if ( s[i - 1] == L'\\' || s[i - 1] == L'/' ) return i - 1;
	return std::wstring::npos;
}
static std::string U( const std::wstring &w ) { if ( w.empty() ) return ""; int n = WideCharToMultiByte( CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr ); std::string s( n, 0 ); WideCharToMultiByte( CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr ); return s; }
static std::string Short( const std::string &k ) { return k.substr( 0, 8 ) + "…"; }
static std::string Trim( std::string s ) { size_t a = s.find_first_not_of( " \t\r\n" ), b = s.find_last_not_of( " \t\r\n" ); return a == std::string::npos ? "" : s.substr( a, b - a + 1 ); }
static bool IsTrue( const Json &j, const char *k ) { auto *v = j.get( k ); return v && v->type == Json::Bool && v->b; }
static bool Ok( const Json &j ) { return IsTrue( j, "ok" ); }

struct Req {   // tiny JSON request builder
	std::string s = "{"; bool first = true;
	explicit Req( const char *cmd ) { raw( "cmd", "\"" + std::string( cmd ) + "\"" ); }
	Req &raw( const char *k, const std::string &json ) { s += ( first ? "" : "," ) + std::string( "\"" ) + k + "\":" + json; first = false; return *this; }
	Req &str( const char *k, const std::string &v ) { return raw( k, "\"" + JsonEscape( v ) + "\"" ); }
	Req &b( const char *k, bool v ) { return raw( k, v ? "true" : "false" ); }
	Req &num( const char *k, int v ) { return raw( k, std::to_string( v ) ); }
	Req &list( const char *k, const std::vector<std::string> &v ) { std::string a = "["; for ( size_t i = 0; i < v.size(); i++ ) a += ( i ? "," : "" ) + std::string( "\"" ) + JsonEscape( v[i] ) + "\""; return raw( k, a + "]" ); }
	std::string done() const { return s + "}"; }
};

// ---------------------------------------------------------------- settings (per Windows user)
struct GbeChoice { std::string mode = "bundled", dir; };   // per game: bundled | custom (dir = the user's own Goldberg folder) | existing
struct Settings { std::map<std::string, GbeChoice> gbe; std::vector<std::string> servers; std::string name, updateUrl, tcpRelay = "auto", publicHost; bool presence = false, autoPlay = true; std::map<std::string, std::string> exes; /* game id -> program the player chose */ };
static Settings g_set;
static std::wstring ConfigPath() {
	wchar_t env[MAX_PATH]; if ( GetEnvironmentVariableW( L"GAMELINK_GUI_CONFIG", env, MAX_PATH ) ) return env;
	wchar_t ad[MAX_PATH]; if ( SHGetFolderPathW( nullptr, CSIDL_APPDATA, nullptr, 0, ad ) != S_OK ) return L"gui.json";
	std::wstring dir = std::wstring( ad ) + L"\\GameLink"; CreateDirectoryW( dir.c_str(), nullptr ); return dir + L"\\gui.json";
}
static bool ValidServer( const std::string &v ) {
	size_t c = v.rfind( ':' ); if ( c == std::string::npos || c == 0 || c + 1 >= v.size() || v.size() > 253 ) return false;
	for ( char ch : v ) if ( ch == ' ' || ch == '\t' || ch == '/' || ch == '\\' || ch == '"' ) return false;
	for ( size_t i = c + 1; i < v.size(); i++ ) if ( !isdigit( (unsigned char)v[i] ) ) return false;
	return true;
}
static void LoadSettings() {
	HANDLE h = CreateFileW( ConfigPath().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr ); if ( h == INVALID_HANDLE_VALUE ) return;
	std::string t; char b[4096]; DWORD n; while ( ReadFile( h, b, sizeof( b ), &n, nullptr ) && n ) t.append( b, n ); CloseHandle( h );
	Json j; if ( !ParseJson( t, j ) || j.type != Json::Obj ) return;
	g_set.servers.clear(); if ( auto *a = j.get( "servers" ) ) if ( a->type == Json::Arr ) for ( auto &s : a->a ) if ( s.type == Json::Str && ValidServer( s.s ) ) g_set.servers.push_back( s.s );
	g_set.name = j.str( "name" ); g_set.updateUrl = j.str( "updateUrl" ); g_set.presence = IsTrue( j, "presence" );
	std::string tr = j.str( "tcpRelay", "auto" ); g_set.tcpRelay = ( tr == "always" || tr == "never" ) ? tr : "auto";
	g_set.publicHost = j.str( "publicHost" ); { auto *v = j.get( "autoPlay" ); g_set.autoPlay = !v || ( v->type == Json::Bool && v->b ); }
	g_set.gbe.clear(); if ( auto *o = j.get( "gbe" ) ) if ( o->type == Json::Obj ) for ( auto &kv : o->o ) if ( kv.second.type == Json::Obj && g_set.gbe.size() < 500 ) { std::string m = kv.second.str( "mode" ), d = kv.second.str( "dir" ); if ( ( m == "custom" || m == "existing" ) && d.size() < 520 ) g_set.gbe[kv.first] = { m, d }; }
	g_set.exes.clear(); if ( auto *o = j.get( "exes" ) ) if ( o->type == Json::Obj ) for ( auto &kv : o->o ) if ( kv.second.type == Json::Str && kv.second.s.size() < 520 && g_set.exes.size() < 500 ) g_set.exes[kv.first] = kv.second.s;
}
static bool SaveSettings() {
	std::string ex = "{"; { bool f = true; for ( auto &kv : g_set.exes ) { ex += ( f ? "" : "," ) + std::string( "\"" ) + JsonEscape( kv.first ) + "\":\"" + JsonEscape( kv.second ) + "\""; f = false; } } ex += "}";
	std::string gb = "{"; { bool f = true; for ( auto &kv : g_set.gbe ) { if ( kv.second.mode == "bundled" ) continue; gb += ( f ? "" : "," ) + std::string( "\"" ) + JsonEscape( kv.first ) + "\":{\"mode\":\"" + JsonEscape( kv.second.mode ) + "\",\"dir\":\"" + JsonEscape( kv.second.dir ) + "\"}"; f = false; } } gb += "}";
	std::string s = Req( "settings" ).list( "servers", g_set.servers ).str( "name", g_set.name ).str( "updateUrl", g_set.updateUrl ).b( "presence", g_set.presence ).str( "tcpRelay", g_set.tcpRelay ).str( "publicHost", g_set.publicHost ).b( "autoPlay", g_set.autoPlay ).raw( "exes", ex ).raw( "gbe", gb ).done();
	std::wstring path = ConfigPath(), tmp = path + L".tmp"; HANDLE h = CreateFileW( tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr ); if ( h == INVALID_HANDLE_VALUE ) return false;
	DWORD w; bool ok = WriteFile( h, s.data(), (DWORD)s.size(), &w, nullptr ) != 0; CloseHandle( h ); return ok && MoveFileExW( tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING ) != 0;
}

// ---------------------------------------------------------------- control pipe
static const std::string kDownJson = "{\"ok\":false,\"error\":\"The GameLink service is not running.\"}";
static std::wstring PipeName() { wchar_t env[256]; if ( GetEnvironmentVariableW( L"GAMELINK_PIPE", env, 256 ) ) return env; return L"\\\\.\\pipe\\GameLinkControl"; }   // override for tests
static std::string PipeCall( const std::string &req ) {
	std::wstring name = PipeName(); HANDLE h = INVALID_HANDLE_VALUE;
	// The service opens a fresh pipe instance after each client, so right after another connection there can be a few
	// milliseconds with no instance (FILE_NOT_FOUND) or only busy ones: retry briefly before concluding that it is not running.
	for ( int i = 0; i < 12 && h == INVALID_HANDLE_VALUE; i++ ) {
		h = CreateFileW( name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr ); if ( h != INVALID_HANDLE_VALUE ) break;
		DWORD e = GetLastError(); if ( e == ERROR_PIPE_BUSY ) WaitNamedPipeW( name.c_str(), 2000 ); else if ( e == ERROR_FILE_NOT_FOUND && i < 8 ) Sleep( 25 ); else break;
	}
	if ( h == INVALID_HANDLE_VALUE ) return kDownJson;
	std::string line = req + "\n"; DWORD w; std::string resp;
	if ( !WriteFile( h, line.data(), (DWORD)line.size(), &w, nullptr ) ) { CloseHandle( h ); return kDownJson; }
	char b[4096]; DWORD n; while ( resp.find( '\n' ) == std::string::npos && resp.size() < ( 4u << 20 ) && ReadFile( h, b, sizeof( b ), &n, nullptr ) && n ) resp.append( b, n );
	CloseHandle( h ); while ( !resp.empty() && ( resp.back() == '\n' || resp.back() == '\r' ) ) resp.pop_back();
	return resp.empty() ? "{\"ok\":false,\"error\":\"The service did not answer.\"}" : resp;
}

// Plain Win32 threads (not std::thread): the window needs nothing from the C++ thread library, so it carries no winpthread dependency.
static void RunThread( std::function<void()> fn ) {
	auto *p = new std::function<void()>( std::move( fn ) );
	HANDLE h = CreateThread( nullptr, 0, []( LPVOID a ) -> DWORD { std::unique_ptr<std::function<void()>> f( (std::function<void()> *)a ); ( *f )(); return 0; }, p, 0, nullptr );
	if ( h ) CloseHandle( h ); else delete p;
}
static HWND g_hwnd; static const UINT WM_RESULT = WM_APP + 1;
using Cb = std::function<void( const Json & )>;
struct Result { Cb cb; Json j; };
static void Call( const std::string &req, Cb cb ) {
	RunThread( [req, cb] {
		auto *r = new Result{ cb, {} }; if ( !ParseJson( PipeCall( req ), r->j ) ) ParseJson( kDownJson, r->j );
		if ( !g_hwnd || !PostMessageW( g_hwnd, WM_RESULT, 0, (LPARAM)r ) ) delete r;
	} );
}

// ---------------------------------------------------------------- starting the game
// This window runs as the player (not as the SYSTEM service), so the game starts with the player's own rights, folders and Steam login.
// The game and everything it starts live in one job object: a launcher that starts the real game and exits does not look like "the game closed".
struct Launched { HANDLE job = nullptr, proc = nullptr; ULONGLONG startMs = 0; };
static Launched g_game; static bool g_autoEnd = false, g_launchedOnce = false, g_starting = false; static bool g_launchPending = false;   // g_autoEnd: closing the game ends the session (only when "start the game for me" was on); g_starting: a host/join attempt is still in progress
static std::string g_pendingExe, g_pendingTitle;
static void CloseGame() { if ( g_game.job ) CloseHandle( g_game.job ); if ( g_game.proc ) CloseHandle( g_game.proc ); g_game = Launched(); }
static bool GameActive() {
	if ( !g_game.proc ) return false;
	if ( g_game.job ) { JOBOBJECT_BASIC_ACCOUNTING_INFORMATION ai{}; if ( QueryInformationJobObject( g_game.job, JobObjectBasicAccountingInformation, &ai, sizeof( ai ), nullptr ) ) return ai.ActiveProcesses > 0; }
	return WaitForSingleObject( g_game.proc, 0 ) == WAIT_TIMEOUT;
}
static ULONGLONG MinRunMs() { wchar_t b[32]; return GetEnvironmentVariableW( L"GAMELINK_TEST_MINRUN_MS", b, 32 ) ? (ULONGLONG)_wtoi( b ) : 15000; }   // env var: test hook
// A game whose manifest demands administrator rights: ask the player, then let Windows show its own permission prompt (UAC). Only the process
// itself can be watched then (an elevated process cannot be put in our job), which is enough for "leave when the game closes".
static bool LaunchElevated( const std::wstring &we, const std::wstring &dir, std::string &err ) {
	wchar_t nop[8]; if ( !GetEnvironmentVariableW( L"GAMELINK_TEST_NOPROMPT", nop, 8 ) && MessageBoxW( g_hwnd, L"This game needs administrator rights.\n\nStart it with a Windows permission prompt? (GameLink itself stays a normal program.)", L"GameLink", MB_YESNO | MB_ICONQUESTION ) != IDYES ) { err = "The game was not started. Start it yourself from its shortcut; the session stays open."; return false; }
	SHELLEXECUTEINFOW sx{}; sx.cbSize = sizeof( sx ); sx.fMask = SEE_MASK_NOCLOSEPROCESS; sx.hwnd = g_hwnd; sx.lpVerb = L"runas"; sx.lpFile = we.c_str(); sx.lpDirectory = dir.empty() ? nullptr : dir.c_str(); sx.nShow = SW_SHOWNORMAL;
	if ( !ShellExecuteExW( &sx ) || !sx.hProcess ) { err = GetLastError() == ERROR_CANCELLED ? "The permission prompt was cancelled, so the game was not started. The session stays open." : "Windows could not start the game as administrator. Start it yourself; the session stays open."; return false; }
	g_game.job = nullptr; g_game.proc = sx.hProcess; g_game.startMs = GetTickCount64(); return true;
}
static bool LaunchGame( const std::string &exe, std::string &err ) {
	CloseGame(); std::wstring we = W( exe ); size_t sl = LastPathSeparator( we ); std::wstring dir = sl == std::wstring::npos ? L"" : we.substr( 0, sl );
	if ( GetFileAttributesW( we.c_str() ) == INVALID_FILE_ATTRIBUTES ) { err = "The game's program was not found: " + exe + ". Press Change Executable to choose the right file."; return false; }
	HANDLE job = CreateJobObjectW( nullptr, nullptr ); STARTUPINFOW si{}; si.cb = sizeof( si ); PROCESS_INFORMATION pi{}; std::wstring cmd = L"\"" + we + L"\""; std::vector<wchar_t> cl( cmd.begin(), cmd.end() ); cl.push_back( 0 );
	if ( !CreateProcessW( we.c_str(), cl.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, dir.empty() ? nullptr : dir.c_str(), &si, &pi ) ) {
		DWORD e = GetLastError(); if ( job ) CloseHandle( job );
		if ( e == 740 ) return LaunchElevated( we, dir, err );
		err = e == 5 ? "Windows refused to start the game (access denied). Check that your account may run it, or that antivirus is not blocking it. The session stays open." : e == 193 ? "That file is not a valid Windows program. Press Change Executable to choose the game's .exe. The session stays open." : ( e == 2 || e == 3 ) ? "Windows could not find the game's program or its folder. Press Change Executable to choose it. The session stays open." : "Windows could not start the game (error " + std::to_string( e ) + "). Start it yourself; the session stays open."; return false;
	}
	if ( job && !AssignProcessToJobObject( job, pi.hProcess ) ) { CloseHandle( job ); job = nullptr; }   // not possible inside some other jobs: then only the game's own process is watched
	ResumeThread( pi.hThread ); CloseHandle( pi.hThread ); g_game.job = job; g_game.proc = pi.hProcess; g_game.startMs = GetTickCount64(); return true;
}

// ---------------------------------------------------------------- state
struct Game { std::string id, title, dir, exe, category, profile; std::vector<std::string> blockers; };
struct Profile { std::string title, tip; };
static std::vector<Game> g_games; static std::map<std::string, Profile> g_profiles;
static Json g_status; static bool g_svcUp = false, g_statusBusy = false; static std::string g_invite, g_myKey; static unsigned g_evNext = 0; static std::vector<std::string> g_events;
static Json g_friends; static bool g_haveFriends = false; static std::vector<Json> g_lan;
static HFONT g_font; static int g_tab = 0; static HWND g_page[7], g_tabCtl, g_banner, g_status_bar; static int g_tick = 0;
static UpdateInfo g_upd; static bool g_updReady = false;
static std::vector<std::string> g_keysPeers, g_keysPending, g_keysFriends, g_keysReq, g_keysLan;
static std::vector<std::string> g_lanInvites, g_friendInvites;

static HWND C( int id ) { return GetDlgItem( g_hwnd, id ) ? GetDlgItem( g_hwnd, id ) : nullptr; }
static HWND Ctl( int id ) { for ( HWND p : g_page ) if ( HWND c = GetDlgItem( p, id ) ) return c; return GetDlgItem( g_hwnd, id ); }
static std::string Text( int id ) { HWND h = Ctl( id ); int n = GetWindowTextLengthW( h ); std::wstring w( n + 1, 0 ); GetWindowTextW( h, &w[0], n + 1 ); w.resize( n ); return U( w ); }
static void SetText( int id, const std::string &s ) { SetWindowTextW( Ctl( id ), W( s ).c_str() ); }
static bool Checked( int id ) { return SendMessageW( Ctl( id ), BM_GETCHECK, 0, 0 ) == BST_CHECKED; }
static void Check( int id, bool v ) { SendMessageW( Ctl( id ), BM_SETCHECK, v ? BST_CHECKED : BST_UNCHECKED, 0 ); }
static void Show( int id, bool v ) { ShowWindow( Ctl( id ), v ? SW_SHOW : SW_HIDE ); }
static void Enable( int id, bool v ) { EnableWindow( Ctl( id ), v ); }
static void Banner( const std::string &t, bool info = false ) { SetWindowTextW( g_banner, W( t ).c_str() ); SetWindowLongPtrW( g_banner, GWLP_USERDATA, info ? 1 : 0 ); ShowWindow( g_banner, t.empty() ? SW_HIDE : SW_SHOW ); InvalidateRect( g_banner, nullptr, TRUE ); PostMessageW( g_hwnd, WM_SIZE, 0, 0 ); }
static bool Fail( const Json &j ) { if ( Ok( j ) ) { Banner( "" ); return false; } Banner( j.str( "error", "Something went wrong." ) ); return true; }
static void CopyToClipboard( const std::string &s ) {
	std::wstring w = W( s ); if ( !OpenClipboard( g_hwnd ) ) return; EmptyClipboard(); HGLOBAL g = GlobalAlloc( GMEM_MOVEABLE, ( w.size() + 1 ) * sizeof( wchar_t ) );
	if ( g ) { memcpy( GlobalLock( g ), w.c_str(), ( w.size() + 1 ) * sizeof( wchar_t ) ); GlobalUnlock( g ); SetClipboardData( CF_UNICODETEXT, g ); } CloseClipboard();
}

// ---------------------------------------------------------------- list view helpers
static void LvCols( HWND lv, const std::vector<std::pair<const wchar_t *, int>> &cols ) {
	SendMessageW( lv, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER ); int i = 0;
	for ( auto &c : cols ) { LVCOLUMNW col{}; col.mask = LVCF_TEXT | LVCF_WIDTH; col.pszText = const_cast<wchar_t *>( c.first ); col.cx = c.second; SendMessageW( lv, LVM_INSERTCOLUMNW, i++, (LPARAM)&col ); }
}
static int LvSel( HWND lv ) { return (int)SendMessageW( lv, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED ); }
// Replaces the rows but keeps the selection on the same key, so a refresh every second never steals the user's selection.
static void LvFill( int id, const std::vector<std::vector<std::string>> &rows, const std::vector<std::string> &keys, std::vector<std::string> &store ) {
	HWND lv = Ctl( id ); int sel = LvSel( lv ); std::string selKey = sel >= 0 && sel < (int)store.size() ? store[sel] : "";
	SendMessageW( lv, WM_SETREDRAW, FALSE, 0 ); SendMessageW( lv, LVM_DELETEALLITEMS, 0, 0 ); store = keys;
	for ( size_t r = 0; r < rows.size(); r++ ) for ( size_t c = 0; c < rows[r].size(); c++ ) {
		std::wstring t = W( rows[r][c] ); LVITEMW it{}; it.mask = LVIF_TEXT; it.iItem = (int)r; it.iSubItem = (int)c; it.pszText = &t[0];
		SendMessageW( lv, c == 0 ? LVM_INSERTITEMW : LVM_SETITEMW, 0, (LPARAM)&it );
	}
	for ( size_t r = 0; r < keys.size(); r++ ) if ( !selKey.empty() && keys[r] == selKey ) { LVITEMW s{}; s.stateMask = s.state = LVIS_SELECTED | LVIS_FOCUSED; SendMessageW( lv, LVM_SETITEMSTATE, r, (LPARAM)&s ); }
	SendMessageW( lv, WM_SETREDRAW, TRUE, 0 ); InvalidateRect( lv, nullptr, TRUE );
}
static std::string Selected( int id, const std::vector<std::string> &store ) { int s = LvSel( Ctl( id ) ); return s >= 0 && s < (int)store.size() ? store[s] : ""; }

// ---------------------------------------------------------------- layout
enum { LB_GAME = 600, LB_HOSTPW, LB_INVITE, LB_JOINPW, LB_MYINV, LB_MEMBERS, LB_WAITING, LB_MYKEY, LB_ADDF, LB_REQ, LB_FR, LB_FNOTE, LB_LANHINT, LB_DIAGHINT, LB_SERV, LB_NAME, LB_RELAY, LB_RELAYHINT, LB_URL, LB_UPD, LB_PUBHOST, LB_PUBHINT, LB_VADAPT, LB_VIP, LB_VPORT, LB_VINV, LB_VPW, LB_VNETS, LB_VPEERS , LB_NMEM, LB_NROOMS, LB_NREQ, LB_GBE };
static int g_dpi = 96;
static int Sc( int v ) { return MulDiv( v, g_dpi, 96 ); }
static void Place( int id, int x, int y, int w, int h ) { if ( HWND c = Ctl( id ) ) SetWindowPos( c, nullptr, Sc( x ), Sc( y ), Sc( w ), Sc( h ), SWP_NOZORDER | SWP_NOACTIVATE ); }
static bool SessionActive() { std::string s = g_status.str( "state" ); return g_svcUp && !s.empty() && s != "idle"; }
static bool HostingNow() { return g_status.str( "state" ) == "hosting"; }

static void ChatFit(); static void ChatRetry(); static void ChatOpenStandalone(); static void ChatAutoStart(); static bool g_chatAutoTried = false;   // g_chatAutoTried: the chat was already started for this session
static void LayoutPages( int W, int H ) {   // W,H in logical (96-dpi) units
	int w = W - 16, colW = ( w - 12 ) / 2;
	// Play: setup mode
	Place( LB_GAME, 8, 8, 80, 18 ); Place( C_GAME, 8, 26, w - 150, 200 ); Place( B_ADDFOLDER, W - 8 - 136, 25, 136, 24 ); Place( S_GAMEINFO, 8, 58, w, 54 );
	Place( S_LAUNCH, 8, 116, w - 136, 20 ); Place( B_CHANGEEXE, W - 8 - 124, 112, 124, 24 ); Place( K_AUTOPLAY, 8, 140, w, 20 );
	Place( LB_GBE, 8, 170, 110, 20 ); Place( C_GBE, 120, 166, 300, 200 ); Place( B_GBEDIR, 428, 165, 130, 24 ); Place( S_GBE, 566, 170, std::max( 100, W - 8 - 566 ), 20 );
	Place( G_HOST, 8, 198, colW, 232 ); Place( LB_HOSTPW, 20, 218, 200, 18 ); Place( E_HOSTPW, 20, 236, colW - 24, 22 ); Place( K_APPROVAL, 20, 264, colW - 24, 20 ); Place( K_LAN, 20, 286, colW - 24, 20 ); Place( K_ANNOUNCE, 20, 308, colW - 24, 20 ); Place( K_RELAY, 20, 330, colW - 24, 20 ); Place( K_OWNSERVER, 20, 352, colW - 24, 20 ); Place( B_HOST, 20, 382, 170, 28 );
	Place( G_JOIN, 8 + colW + 12, 198, colW, 232 ); Place( LB_INVITE, 20 + colW + 12, 218, 200, 18 ); Place( E_INVITE, 20 + colW + 12, 236, colW - 24, 70 ); Place( LB_JOINPW, 20 + colW + 12, 312, 260, 18 ); Place( E_JOINPW, 20 + colW + 12, 330, colW - 24, 22 ); Place( B_JOIN, 20 + colW + 12, 382, 170, 28 );
	// Play: session mode
	Place( S_SESSION, 8, 8, w, 120 ); Place( S_JOINMSG, 8, 130, w, 20 ); Place( LB_MYINV, 8, 152, 300, 18 ); Place( E_MYINVITE, 8, 170, w - 112, 22 ); Place( B_COPYINVITE, W - 8 - 104, 169, 104, 24 );
	Place( S_AGAME, 8, 202, w - 300, 22 ); Place( B_LAUNCH, W - 8 - 290, 198, 130, 28 ); Place( B_CHANGEEXE2, W - 8 - 150, 198, 150, 28 );
	Place( LB_MEMBERS, 8, 232, 200, 18 ); Place( L_PEERS, 8, 250, w, 108 ); Place( LB_WAITING, 8, 362, 300, 18 ); Place( L_PENDING, 8, 380, w - 212, 64 ); Place( B_APPROVE, W - 8 - 200, 380, 96, 28 ); Place( B_DENY, W - 8 - 100, 380, 96, 28 );
	Place( B_KICK, 8, 452, 100, 28 ); Place( B_BAN, 116, 452, 100, 28 ); Place( B_LEAVE, W - 8 - 140, 452, 140, 30 ); Place( E_LOG, 8, 490, w, std::max( 40, H - 490 - 8 ) );
	// Friends
	Place( LB_MYKEY, 8, 8, w, 18 ); Place( E_MYKEY, 8, 26, w - 112, 22 ); Place( B_COPYKEY, W - 8 - 104, 25, 104, 24 ); Place( K_ONLINE, 8, 56, w, 22 ); Place( LB_FNOTE, 8, 80, w, 20 );
	Place( LB_ADDF, 8, 108, w, 18 ); Place( E_FRIENDKEY, 8, 126, w - 112, 22 ); Place( B_ADDFRIEND, W - 8 - 104, 125, 104, 24 );
	Place( LB_REQ, 8, 158, 300, 18 ); Place( L_REQUESTS, 8, 176, w - 212, 84 ); Place( B_ACCEPT, W - 8 - 200, 176, 96, 28 ); Place( B_DECLINE, W - 8 - 100, 176, 96, 28 );
	Place( LB_FR, 8, 268, 300, 18 ); Place( L_FRIENDS, 8, 286, w - 212, std::max( 60, H - 286 - 8 ) ); Place( B_FRIENDJOIN, W - 8 - 200, 286, 200, 28 ); Place( B_FRIENDREMOVE, W - 8 - 200, 320, 200, 28 );
	// Local network / Connection test
	Place( S_CHATMSG, 16, 16, w - 16, 90 ); Place( B_CHATRETRY, 16, 116, 120, 28 ); Place( B_CHATSTANDALONE, 146, 116, 230, 28 );
	Place( LB_LANHINT, 8, 8, w, 36 ); Place( L_LAN, 8, 48, w - 130, std::max( 60, H - 56 ) ); Place( B_LANJOIN, W - 8 - 112, 48, 112, 28 );
	Place( LB_DIAGHINT, 8, 8, w, 36 ); Place( B_RUNDIAG, 8, 48, 130, 28 ); Place( L_DIAG, 8, 86, w, std::max( 60, H - 94 ) );
	// Settings
	Place( LB_SERV, 8, 8, w, 18 ); Place( E_SERVERS, 8, 26, w, 90 ); Place( LB_NAME, 8, 124, 300, 18 ); Place( E_NAME, 8, 142, 300, 22 ); Place( LB_PUBHOST, 320, 124, w - 312, 18 ); Place( E_PUBHOST, 320, 142, w - 312, 22 ); Place( LB_PUBHINT, 8, 168, w, 34 );
	Place( LB_RELAY, 8, 208, 400, 18 ); Place( C_TCPRELAY, 8, 226, 420, 200 ); Place( LB_RELAYHINT, 8, 254, w, 34 );
	Place( B_SAVESET, 8, 294, 110, 28 ); Place( S_VERSION, 8, 338, w, 20 ); Place( LB_URL, 8, 362, 300, 18 ); Place( E_UPDURL, 8, 380, w, 22 ); Place( B_CHECKUPD, 8, 410, 170, 28 ); Place( B_APPLYUPD, 186, 410, 170, 28 ); Place( S_UPDMSG, 8, 446, w, 44 );
	// External VLAN: two views of one page, switched by the two buttons at the top (the connection tools, and the shared network)
	{ const int dy = 34; auto PV = [&]( int id, int x, int y, int ww, int hh ) { Place( id, x, y + dy, ww, hh ); }; int half = ( w - 12 ) / 2; PV( LB_VADAPT, 8, 8, w, 18 ); PV( L_VADAPT, 8, 26, w - 120, 84 ); PV( B_VREFRESH, W - 8 - 108, 26, 108, 26 ); PV( K_VOTHER, 8, 112, 300, 20 );
	  PV( LB_VIP, 8, 138, 200, 18 ); PV( E_VIP, 8, 156, 200, 22 ); PV( LB_VPORT, 216, 138, 60, 18 ); PV( E_VPORT, 216, 156, 70, 22 ); PV( B_VTEST, 296, 155, 140, 24 ); PV( B_VCONNECT, 444, 155, 110, 24 ); PV( B_VHOST, 562, 155, 120, 24 );
	  PV( LB_VINV, 8, 184, w - 200, 18 ); PV( E_VINVITE, 8, 202, w - 200, 22 ); PV( LB_VPW, W - 8 - 184, 184, 184, 18 ); PV( E_VPW, W - 8 - 184, 202, 184, 22 ); PV( K_VAUTO, 8, 228, 400, 20 );
	  PV( S_VVERDICT, 8, 252, w, 34 ); PV( L_VDIAG, 8, 288, w, 78 );
	  PV( LB_VNETS, 8, 372, half, 18 ); PV( L_VNETS, 8, 390, half, 84 ); PV( B_VNETUSE, 8, 478, 90, 26 ); PV( B_VNETSAVE, 106, 478, 140, 26 ); PV( B_VNETREMOVE, 254, 478, 90, 26 );
	  PV( LB_VPEERS, 8 + half + 12, 372, half, 18 ); PV( L_VPEERS, 8 + half + 12, 390, half, 84 ); PV( S_VHINT, 8, 510, w, std::max( 20, H - 510 - dy - 8 ) ); 
	  Place( B_VVCONN, 8, 6, 160, 26 ); Place( B_VVNET, 176, 6, 190, 26 );
	  Place( S_NHEAD, 8, 42, w, 34 ); Place( LB_NMEM, 8, 80, w, 18 ); Place( L_NMEMBERS, 8, 98, w, 150 ); Place( LB_NROOMS, 8, 256, half, 18 ); Place( L_NROOMS, 8, 274, half, 92 ); Place( LB_NREQ, 8 + half + 12, 256, half, 18 ); Place( L_NREQS, 8 + half + 12, 274, half, 92 );
	  Place( S_NDIAG, 8, 374, w, std::max( 40, H - 374 - 46 ) ); Place( B_NOPEN, 8, std::max( 380, H - 38 ), 230, 28 ); }
}
static void Layout() {
	RECT rc; GetClientRect( g_hwnd, &rc ); int bannerH = IsWindowVisible( g_banner ) ? Sc( 30 ) : 0;
	RECT sb; SendMessageW( g_status_bar, WM_SIZE, 0, 0 ); GetWindowRect( g_status_bar, &sb ); int sbH = sb.bottom - sb.top;
	SetWindowPos( g_banner, nullptr, 0, 0, rc.right, bannerH, SWP_NOZORDER ); SetWindowPos( g_tabCtl, nullptr, 0, bannerH, rc.right, rc.bottom - bannerH - sbH, SWP_NOZORDER );
	RECT r = { 0, 0, rc.right, rc.bottom - bannerH - sbH }; TabCtrl_AdjustRect( g_tabCtl, FALSE, &r ); r.top += bannerH; r.bottom += bannerH;
	for ( int i = 0; i < 7; i++ ) SetWindowPos( g_page[i], nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | ( i == g_tab ? SWP_SHOWWINDOW : SWP_HIDEWINDOW ) );
	LayoutPages( MulDiv( r.right - r.left, 96, g_dpi ), MulDiv( r.bottom - r.top, 96, g_dpi ) ); ChatFit();
}

// ---------------------------------------------------------------- Play page logic
static const Game *SelectedGame() { int i = (int)SendMessageW( Ctl( C_GAME ), CB_GETCURSEL, 0, 0 ); return i >= 1 && i <= (int)g_games.size() ? &g_games[i - 1] : nullptr; }
static std::string ExeFor( const Game &g ) { auto it = g_set.exes.find( g.id ); return it != g_set.exes.end() && !it->second.empty() ? it->second : g.exe; }   // the player's choice beats the guess
// ---- which Goldberg build a game uses (chosen per game, before Host/Join; sent with Host/Join; the service validates it again and never falls back silently)
static std::map<std::string, std::string> g_gbeNote;   // game id -> what the last look at its custom folder said
static GbeChoice GbeFor( const Game &g ) { auto it = g_set.gbe.find( g.id ); return it == g_set.gbe.end() ? GbeChoice() : it->second; }
static void UpdateGameInfo();
static void CheckGbeFolder( const Game &g ) {   // asks the service (read-only) what is in the folder; the answer is shown next to the choice
	GbeChoice c = GbeFor( g ); if ( c.mode != "custom" || c.dir.empty() ) return; std::string id = g.id; g_gbeNote[id] = "Checking\u2026";
	Call( Req( "compat_gbe_check" ).str( "dir", c.dir ).done(), [id]( const Json &j ) {
		auto *ck = j.get( "check" ); std::string note; if ( !Ok( j ) || !ck ) note = "Could not check this folder: " + j.str( "error", "the service did not answer" );
		else if ( !IsTrue( *ck, "ok" ) ) note = "Not usable: " + ck->str( "error" ); else { note = "Found " + ck->str( "summary" ); if ( ck->str( "cpu" ) == "unknown" ) note += "  (CPU compatibility not verified)"; }
		g_gbeNote[id] = note; UpdateGameInfo(); } );
}
static void RefreshLaunchUi() {   // the game row of the session view; called when things change and once a second
	const Game *g = SelectedGame(); bool can = g && g->category != "blocked", running = GameActive(); std::string exe = can ? ExeFor( *g ) : "";
	SetText( S_AGAME, !can ? "No game is selected for this session." : "Game: " + g->title + ( exe.empty() ? "   (its program is not set: press Change Executable)" : "   \u2014   " + exe ) );
	SetText( B_LAUNCH, running ? "Game is running" : g_launchedOnce ? "Launch Again" : "Launch Game" ); Enable( B_LAUNCH, can && !running ); Enable( B_CHANGEEXE2, can );
}
static void UpdateGameInfo() {
	const Game *g = SelectedGame(); std::string t;
	if ( !g ) t = "No game selected: GameLink only connects you. Pick a game and it is set up for you automatically.";
	else {
		auto p = g_profiles.find( g->profile ); std::string tip = p != g_profiles.end() && !p->second.tip.empty() ? " " + p->second.tip : "";
		if ( g->category == "blocked" ) { t = "Not supported. An anti-cheat was detected ("; for ( size_t i = 0; i < g->blockers.size(); i++ ) t += ( i ? ", " : "" ) + g->blockers[i]; t += "). GameLink never modifies protected games."; }
		else if ( g->category == "steamworks" ) t = "Steamworks game: for the session GameLink swaps in its Steam networking replacement automatically and restores your original files when you leave." + tip;
		else t = "Classic LAN game: once connected, use the virtual address shown for the host in the game's LAN/IP screen." + tip;
	}
	SetText( S_GAMEINFO, t ); bool blocked = g && g->category == "blocked"; Enable( B_HOST, !blocked ); Enable( B_JOIN, !blocked );
	bool can = g && !blocked, play = can && Checked( K_AUTOPLAY ); std::string exe = can ? ExeFor( *g ) : "";
	SetText( S_LAUNCH, !can ? "Pick a game above and GameLink can start it for you." : exe.empty() ? "GameLink could not find this game's program: click Change… to choose it." : "Will start: " + exe );
	Enable( B_CHANGEEXE, can ); Enable( K_AUTOPLAY, can ); SetText( B_HOST, play ? "Host and play" : "Host a session" ); SetText( B_JOIN, play ? "Join and play" : "Join" );
	{ bool sw = can && g->category == "steamworks"; GbeChoice gc = g ? GbeFor( *g ) : GbeChoice(); int sel = gc.mode == "custom" ? 1 : gc.mode == "existing" ? 2 : 0; SendMessageW( Ctl( C_GBE ), CB_SETCURSEL, sw ? sel : 0, 0 ); Enable( C_GBE, sw ); Enable( B_GBEDIR, sw && gc.mode == "custom" );
	  std::string gt = !sw ? ( can ? "Not used: this is not a Steamworks game." : "" ) : gc.mode == "bundled" ? "GameLink's bundled build will be used." : gc.mode == "existing" ? "The Goldberg already in the game folder is used and nothing is replaced. Hosting is refused if the game has none." : gc.dir.empty() ? "Press Choose folder and pick the folder that holds your steam_api64.dll and/or steam_api.dll." : ( g_gbeNote.count( g->id ) ? g_gbeNote[g->id] : gc.dir );
	  SetText( S_GBE, gt ); }
	Enable( B_HOST, !blocked && !g_starting ); Enable( B_JOIN, !blocked && !g_starting ); RefreshLaunchUi();
}
static void FillGames() {
	std::string keep; if ( const Game *g = SelectedGame() ) keep = g->id; HWND cb = Ctl( C_GAME ); SendMessageW( cb, CB_RESETCONTENT, 0, 0 ); SendMessageW( cb, CB_ADDSTRING, 0, (LPARAM)L"No game (just connect)" ); int sel = 0, i = 1;
	for ( auto &g : g_games ) { std::string label = g.title + ( g.category == "steamworks" ? "   [Steamworks]" : g.category == "lan" ? "   [LAN]" : "   [not supported]" ); SendMessageW( cb, CB_ADDSTRING, 0, (LPARAM)W( label ).c_str() ); if ( g.id == keep ) sel = i; i++; }
	SendMessageW( cb, CB_SETCURSEL, sel, 0 ); UpdateGameInfo();
}
static void LoadGames() {
	Call( Req( "profiles" ).done(), []( const Json &j ) { if ( !Ok( j ) ) return; g_profiles.clear(); if ( auto *a = j.get( "profiles" ) ) for ( auto &p : a->a ) g_profiles[p.str( "id" )] = { p.str( "title" ), p.str( "tip" ) }; UpdateGameInfo(); } );
	Call( Req( "games" ).done(), []( const Json &j ) {
		if ( !Ok( j ) ) return; g_games.clear();
		if ( auto *a = j.get( "games" ) ) for ( auto &e : a->a ) { Game g; g.id = e.str( "id" ); g.title = e.str( "title" ); g.dir = e.str( "dir" ); g.exe = e.str( "exe" ); g.category = e.str( "category" ); g.profile = e.str( "profile" ); if ( auto *b = e.get( "blockers" ) ) for ( auto &x : b->a ) g.blockers.push_back( x.s ); g_games.push_back( g ); }
		FillGames();
	} );
}
static void AddGameFields( Req &r ) {
	const Game *g = SelectedGame(); if ( !g || g->category == "blocked" ) return;
	if ( g->category == "steamworks" ) { GbeChoice gc = GbeFor( *g ); r.raw( "gbe", "{\"mode\":\"" + JsonEscape( gc.mode ) + "\",\"dir\":\"" + JsonEscape( gc.dir ) + "\"}" ); }
	std::string exe = ExeFor( *g ); r.str( "game", g->dir ); if ( !exe.empty() ) r.str( "exe", exe ); if ( !g->profile.empty() ) r.str( "profile", g->profile ); r.str( "gameName", g->title );
}
// "Start the game for me": the program to start, or "" for none. Sets `err` (and returns false) when the player asked for it but it cannot work.
static bool PlanLaunch( std::string &exe, std::string &title, std::string &err ) {
	exe.clear(); const Game *g = SelectedGame(); if ( !g || g->category == "blocked" || !Checked( K_AUTOPLAY ) ) return true;
	exe = ExeFor( *g ); title = g->title; if ( exe.empty() ) { err = "Click Change… to choose the program that starts " + g->title + ", or untick “Start the game for me”."; return false; } return true;
}
static void ShowHostWarnings( const Json &j ) {
	auto *w = j.get( "warnings" ); if ( !w || w->type != Json::Arr || w->a.empty() ) return;
	Banner( w->a[0].s + ( w->a.size() > 1 ? "  (and " + std::to_string( w->a.size() - 1 ) + " more below)" : "" ) );
}
static void DoHost() {
	std::string exe, title, perr; if ( !PlanLaunch( exe, title, perr ) ) { Banner( perr ); return; }
	const bool own = g_set.servers.empty() || Checked( K_OWNSERVER );   // no server of your own to use: this PC runs the server (the service does the rest)
	Req r( "host" ); if ( !own ) r.list( "servers", g_set.servers ); else { if ( !g_set.publicHost.empty() ) r.str( "publicHost", g_set.publicHost ); if ( !g_set.servers.empty() ) r.str( "friendsServer", g_set.servers[0] ); }
	r.str( "name", g_set.name.empty() ? "Player" : g_set.name ).str( "password", Text( E_HOSTPW ) ).b( "approval", Checked( K_APPROVAL ) ).b( "lan", Checked( K_LAN ) ).b( "announce", Checked( K_ANNOUNCE ) ).b( "relayOnly", Checked( K_RELAY ) ).str( "tcpRelay", g_set.tcpRelay );
	AddGameFields( r ); Enable( B_HOST, false ); Banner( own ? "Starting your session (opening your router and the built-in server)…" : "Starting your session…", true );
	Call( r.done(), [exe, title]( const Json &j ) {
		Enable( B_HOST, true );
		if ( !Fail( j ) ) { g_invite = j.str( "invite" ); ShowHostWarnings( j ); if ( !exe.empty() ) { g_pendingExe = exe; g_pendingTitle = title; g_launchPending = true; } g_launchedOnce = false; }
		UpdateGameInfo(); } );
}
static void DoJoin() {
	std::string inv = Trim( Text( E_INVITE ) ); if ( inv.empty() ) { Banner( "Paste an invite first." ); return; }
	std::string exe, title, perr; if ( !PlanLaunch( exe, title, perr ) ) { Banner( perr ); return; }
	Req r( "join" ); r.str( "invite", inv ).str( "password", Text( E_JOINPW ) ).str( "name", g_set.name.empty() ? "Player" : g_set.name ).str( "tcpRelay", g_set.tcpRelay ); AddGameFields( r ); Banner( "Connecting…", true );
	Call( r.done(), [exe, title]( const Json &j ) { if ( !Fail( j ) ) { g_launchedOnce = false; if ( !exe.empty() ) { g_pendingExe = exe; g_pendingTitle = title; g_launchPending = true; } } UpdateGameInfo(); } );
}
static void ChooseExe() {
	const Game *g = SelectedGame(); if ( !g || g->category == "blocked" ) return;
	wchar_t file[MAX_PATH * 2] = {}; std::wstring cur = W( ExeFor( *g ) ), dir = W( g->dir ); wcsncpy( file, cur.c_str(), MAX_PATH * 2 - 1 );
	OPENFILENAMEW o{}; o.lStructSize = sizeof( o ); o.hwndOwner = g_hwnd; o.lpstrFilter = L"Programs (*.exe)\0*.exe\0\0"; o.lpstrFile = file; o.nMaxFile = MAX_PATH * 2; o.lpstrInitialDir = dir.c_str();
	o.lpstrTitle = L"Choose the program that starts this game"; o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
	if ( !GetOpenFileNameW( &o ) ) return;
	std::string p = U( file ), lp = p, ld = g->dir; for ( auto &c : lp ) c = (char)tolower( (unsigned char)c ); for ( auto &c : ld ) c = (char)tolower( (unsigned char)c );
	if ( lp.size() < 5 || lp.compare( lp.size() - 4, 4, ".exe" ) != 0 ) { Banner( "Choose a program (.exe)." ); return; }
	g_set.exes[g->id] = p; SaveSettings(); UpdateGameInfo();
	if ( lp.compare( 0, ld.size(), ld ) != 0 ) Banner( "That program is outside the game's folder, so GameLink cannot open the Windows Firewall for it automatically.", true );
}
// Called once a second: the game closed -> the session ends (unless it closed so fast that it was probably only a launcher).
static void PollStatus();
static void WatchGame() {
	if ( !g_game.proc || GameActive() ) return;
	ULONGLONG ran = GetTickCount64() - g_game.startMs; CloseGame(); RefreshLaunchUi(); if ( !SessionActive() ) return;
	if ( !g_autoEnd ) { Banner( "The game closed. Your session stays open; press Launch Again when you want to play.", true ); return; }   // started by hand with \"start the game for me\" off: closing it is not a reason to end the session
	if ( ran < MinRunMs() ) { Banner( "The game closed after a few seconds, so GameLink kept your session open. Press Leave when you are done.", true ); return; }
	Banner( "The game closed, so GameLink is ending your session…", true );
	Call( Req( "leave" ).done(), []( const Json &j ) { if ( !Fail( j ) ) Banner( "The game closed, so your session ended and the original game files were restored.", true ); g_invite.clear(); PollStatus(); } );
}
static void ManualLaunch() {   // the Launch Game / Launch Again button of the session view: same LaunchGame, same job-object tracking
	const Game *g = SelectedGame(); if ( !g || g->category == "blocked" ) { Banner( "No game is selected for this session." ); return; }
	if ( !SessionActive() ) { Banner( "Host or join a session first." ); return; } if ( GameActive() ) { Banner( g->title + " is already running." ); RefreshLaunchUi(); return; }   // never a second copy
	std::string exe = ExeFor( *g ); if ( exe.empty() ) { Banner( "GameLink does not know which program starts " + g->title + ". Press Change Executable to choose it." ); return; }
	std::string err; if ( !LaunchGame( exe, err ) ) { Banner( err ); RefreshLaunchUi(); return; }
	g_launchedOnce = true; g_autoEnd = Checked( K_AUTOPLAY ); Banner( "Started " + g->title + ( g_autoEnd ? ". When you close it, GameLink ends the session." : ". The session stays open when you close it." ), true ); RefreshLaunchUi();
}
static void ChooseGbe( int sel ) {   // 0 bundled, 1 my own build, 2 the game's own
	const Game *g = SelectedGame(); if ( !g || g->category != "steamworks" ) return; if ( SessionActive() ) { Banner( "Change the Goldberg build before you host or join. Leave the session first." ); UpdateGameInfo(); return; }
	GbeChoice c = GbeFor( *g ); c.mode = sel == 1 ? "custom" : sel == 2 ? "existing" : "bundled"; if ( c.mode == "bundled" ) g_set.gbe.erase( g->id ); else g_set.gbe[g->id] = c; SaveSettings(); UpdateGameInfo(); if ( c.mode == "custom" && !c.dir.empty() ) CheckGbeFolder( *g );
}
static void ChooseGbeDir() {
	const Game *g = SelectedGame(); if ( !g || g->category != "steamworks" ) return; if ( SessionActive() ) { Banner( "Change the Goldberg build before you host or join. Leave the session first." ); return; }
	BROWSEINFOW bi{}; bi.hwndOwner = g_hwnd; bi.lpszTitle = L"Choose the folder with your Goldberg steam_api64.dll / steam_api.dll"; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE; PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW( &bi ); if ( !pidl ) return;
	wchar_t path[MAX_PATH]; bool ok = SHGetPathFromIDListW( pidl, path ) != 0; CoTaskMemFree( pidl ); if ( !ok ) return; GbeChoice c; c.mode = "custom"; c.dir = U( path ); g_set.gbe[g->id] = c; SaveSettings(); UpdateGameInfo(); CheckGbeFolder( *g );
}
static std::string JoinMessage( const std::string &js, bool &bad ) {
	bad = js.rfind( "denied:", 0 ) == 0; if ( js == "waiting" ) return "Waiting for the host to approve you…"; if ( !bad ) return "";
	std::string r = js.substr( 7 ); if ( r == "wrong-password" ) return "Wrong password. Leave and join again with the right one."; if ( r == "declined" ) return "The host declined your request."; if ( r == "banned" ) return "You were removed from this session.";
	if ( r == "timeout" ) return "The host did not answer in time."; if ( r == "full" ) return "The session is full."; return "The host refused the connection.";
}
static bool g_seenActive = false, g_viewActive = false;
// Setup view (game, host, join) when idle; session view (members, approvals, log) when in a session.
static void ApplyVisibility( bool active, bool host ) {
	for ( int id : std::initializer_list<int>{ LB_GAME, C_GAME, B_ADDFOLDER, S_GAMEINFO, G_HOST, LB_HOSTPW, E_HOSTPW, K_APPROVAL, K_LAN, K_ANNOUNCE, K_RELAY, K_OWNSERVER, S_LAUNCH, B_CHANGEEXE, K_AUTOPLAY, LB_GBE, C_GBE, B_GBEDIR, S_GBE, B_HOST, G_JOIN, LB_INVITE, E_INVITE, LB_JOINPW, E_JOINPW, B_JOIN } ) Show( id, !active );
	for ( int id : std::initializer_list<int>{ S_SESSION, S_JOINMSG, LB_MYINV, E_MYINVITE, B_COPYINVITE, LB_MEMBERS, L_PEERS, LB_WAITING, L_PENDING, B_APPROVE, B_DENY, B_LEAVE, E_LOG, S_AGAME, B_LAUNCH, B_CHANGEEXE2 } ) Show( id, active );
	Show( B_KICK, active && host ); Show( B_BAN, active && host );
	if ( active != g_viewActive ) { g_viewActive = active; InvalidateRect( g_page[0], nullptr, TRUE ); RedrawWindow( g_page[0], nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW ); UpdateWindow( g_page[0] ); }   // hiding children must repaint the area they covered
}
static void ApplyStatus( const Json &j ) {
	g_svcUp = Ok( j ); g_status = g_svcUp ? j : Json();
	SendMessageW( g_status_bar, SB_SETTEXTW, 0, (LPARAM)( g_svcUp ? L"Service connected" : L"Service not running" ) );
	{ bool st = g_svcUp && g_status.str( "state" ) == "starting"; if ( st != g_starting ) { g_starting = st; UpdateGameInfo(); } }   // a host/join attempt in progress keeps the SETUP page (Host/Join greyed, a banner says what is happening): the session page appears only once there is a session
	bool active = SessionActive() && !g_starting, host = HostingNow() && active;
	ApplyVisibility( active, host );
	if ( !g_svcUp ) { if ( g_tab == 0 ) Banner( j.str( "error", kDownJson ) ); return; }
	if ( !active ) { g_chatAutoTried = false; if ( g_seenActive ) { g_invite.clear(); g_seenActive = false; g_launchPending = false; } return; }   // only forget the invite after a session really ended: a stale "idle" answer that was already in flight when we started hosting must not erase it
	g_seenActive = true;
	std::string state = j.str( "state" ), head = state == "hosting" ? "You are hosting." : state == "joined" ? "Connected to a session." : "Working…";
	if ( !g_chatAutoTried && ( state == "hosting" || state == "joined" ) ) { g_chatAutoTried = true; ChatAutoStart(); }   // voice, chat, screen share and the overlays all live in the chat program: have it ready once a session is up
	std::string adapter = j.str( "adapter" ), relay = j.str( "relayMode" ) == "tls-tunnel" ? "TCP relay (UDP is blocked here; traffic goes through an encrypted tunnel)" : "UDP";
	std::string t = head + "\r\nYour address in the virtual network: " + ( j.str( "vip" ).empty() ? "…" : j.str( "vip" ) ) + "   (adapter: " + ( adapter == "up" ? "ready" : adapter == "error" ? "PROBLEM" : adapter ) + ")\r\nConnection: " + relay;
	if ( adapter == "error" ) t += "\r\nThe virtual network adapter could not start: " + j.str( "adapterError" );
	size_t nWarn = 0; if ( state == "hosting" && IsTrue( j, "builtin" ) ) { t += "\r\nHosting on this PC with the built-in server."; if ( auto *w = j.get( "warnings" ) ) if ( w->type == Json::Arr ) for ( auto &x : w->a ) { t += "\r\n! " + x.s; nWarn++; } if ( !nWarn ) t += " Friends on the internet can join you."; }
	if ( auto *g = j.get( "game" ) ) if ( g->type == Json::Obj ) t += std::string( "\r\nGame set up" ) + ( IsTrue( *g, "swapped" ) ? " (Steam replacement active)" : "" ) + ( IsTrue( *g, "firewall" ) ? ", firewall rule added" : "" ) + ". Everything is undone when you leave.";
	if ( g_launchPending ) {   // start the game once the virtual network is really up (and, for a joiner, once the host let us in)
		std::string js = j.str( "joinState" ); bool denied = false; JoinMessage( js, denied );
		if ( denied ) g_launchPending = false;
		else if ( adapter == "up" && ( state == "hosting" || ( state == "joined" && js == "admitted" ) ) ) {
			g_launchPending = false; std::string lerr;
			if ( LaunchGame( g_pendingExe, lerr ) ) { g_autoEnd = true; g_launchedOnce = true; RefreshLaunchUi(); if ( !nWarn ) Banner( "Started " + g_pendingTitle + ". When you close it, GameLink ends the session for you.", true ); } else Banner( lerr );
		}
	}
	SetText( S_SESSION, t ); bool bad = false; std::string jm = JoinMessage( j.str( "joinState" ), bad ); SetText( S_JOINMSG, jm ); ShowWindow( Ctl( S_JOINMSG ), jm.empty() ? SW_HIDE : SW_SHOW );
	SetText( E_MYINVITE, host ? g_invite : "" ); Show( LB_MYINV, host && !g_invite.empty() ); Show( E_MYINVITE, host && !g_invite.empty() ); Show( B_COPYINVITE, host && !g_invite.empty() );
	std::vector<std::vector<std::string>> rows; std::vector<std::string> keys;
	if ( auto *pl = j.get( "peerList" ) ) for ( auto &p : pl->a ) {
		std::string key = p.str( "key" ), name; if ( g_haveFriends ) if ( auto *f = g_friends.get( "friends" ) ) for ( auto &x : f->a ) if ( x.str( "Key" ) == key && !x.str( "Name" ).empty() ) name = x.str( "Name" );
		int ping = (int)p.num( "pingMs", -1 ); rows.push_back( { name.empty() ? Short( key ) : name, p.str( "ip" ), ping >= 0 ? std::to_string( ping ) + " ms" : "…", IsTrue( p, "relayed" ) ? "relay" : "direct" } ); keys.push_back( key );
	}
	LvFill( L_PEERS, rows, keys, g_keysPeers ); rows.clear(); keys.clear();
	if ( auto *pe = j.get( "pending" ) ) for ( auto &p : pe->a ) { rows.push_back( { Short( p.s ) } ); keys.push_back( p.s ); }
	LvFill( L_PENDING, rows, keys, g_keysPending );
	std::string log; for ( size_t i = g_events.size() > 40 ? g_events.size() - 40 : 0; i < g_events.size(); i++ ) log += g_events[i] + "\r\n"; if ( Text( E_LOG ) != log ) { SetText( E_LOG, log ); SendMessageW( Ctl( E_LOG ), EM_LINESCROLL, 0, 100000 ); }
}
static void PollStatus() {
	WatchGame(); if ( g_viewActive ) RefreshLaunchUi();
	if ( g_statusBusy ) return; g_statusBusy = true;
	Call( Req( "status" ).done(), []( const Json &j ) { g_statusBusy = false; ApplyStatus( j );
		if ( g_svcUp ) Call( Req( "events" ).num( "since", (int)g_evNext ).done(), []( const Json &e ) { if ( !Ok( e ) ) return; g_evNext = (unsigned)e.num( "next" ); if ( auto *a = e.get( "events" ) ) for ( auto &x : a->a ) g_events.push_back( x.s ); if ( g_events.size() > 200 ) g_events.erase( g_events.begin(), g_events.begin() + 100 ); } ); } );
}

// ---------------------------------------------------------------- Friends / LAN / diagnostics / settings
static void LoadFriends() {
	if ( g_set.servers.empty() ) return;
	Call( Req( "friends" ).str( "server", g_set.servers[0] ).done(), []( const Json &j ) {
		if ( !Ok( j ) ) { if ( g_tab == 1 ) Banner( j.str( "error" ) ); return; } auto *d = j.get( "data" ); if ( !d ) return; g_friends = *d; g_haveFriends = true;
		std::vector<std::vector<std::string>> rows; std::vector<std::string> keys; g_friendInvites.clear();
		if ( auto *f = d->get( "friends" ) ) for ( auto &x : f->a ) {
			bool on = IsTrue( x, "Online" ); std::string st = on ? ( x.str( "Status" ) == "ingame" ? "in game" : x.str( "Status" ) ) : "offline";
			rows.push_back( { x.str( "Name" ).empty() ? Short( x.str( "Key" ) ) : x.str( "Name" ), st, on ? x.str( "Game" ) : "" } ); keys.push_back( x.str( "Key" ) ); g_friendInvites.push_back( on ? x.str( "Invite" ) : "" );
		}
		LvFill( L_FRIENDS, rows, keys, g_keysFriends ); rows.clear(); keys.clear();
		if ( auto *in = d->get( "incoming" ) ) for ( auto &x : in->a ) { rows.push_back( { x.str( "name" ).empty() ? Short( x.str( "key" ) ) : x.str( "name" ), Short( x.str( "key" ) ) } ); keys.push_back( x.str( "key" ) ); }
		LvFill( L_REQUESTS, rows, keys, g_keysReq );
	} );
}
static void LoadLan() {
	Call( Req( "lan_list" ).done(), []( const Json &j ) {
		if ( !Ok( j ) ) return; std::vector<std::vector<std::string>> rows; std::vector<std::string> keys; g_lanInvites.clear();
		if ( auto *a = j.get( "sessions" ) ) for ( auto &s : a->a ) {
			std::string notes = ( IsTrue( s, "password" ) ? "password  " : "" ) + std::string( IsTrue( s, "approval" ) ? "needs approval" : "" );
			rows.push_back( { s.str( "game" ), s.str( "name" ).empty() ? Short( s.str( "host" ) ) : s.str( "name" ), s.str( "from" ), notes } ); keys.push_back( s.str( "host" ) ); g_lanInvites.push_back( s.str( "invite" ) );
		}
		LvFill( L_LAN, rows, keys, g_keysLan );
	} );
}
// ---------------------------------------------------------------- External VLAN
// Use a virtual network the player already has (ZeroTier, Packet Raft, Hotshare, Radmin VPN, Hamachi, any IPv4 adapter) as the path between GameLink peers.
// The logic lives in the service (vlan_* commands, tested there); this page only shows it. Not shown yet: members, rooms and coordinator of a replicated network
// (the replicated log exists in social/core but is not connected to the app) and UDP verification.
struct VAdapt { std::string name, ip, provider; };
static std::vector<VAdapt> g_vad; static std::vector<std::string> g_keysVAd, g_keysVNet, g_keysVPeer, g_keysVDiag, g_vNetInvite, g_vPeerAddr;
static ULONGLONG g_vAutoLast = 0; static bool g_vAutoBusy = false;
static const VAdapt *VlanAdapter() { int s = LvSel( Ctl( L_VADAPT ) ); return s >= 0 && s < (int)g_vad.size() ? &g_vad[s] : nullptr; }
static int VlanPort() { std::string t = Trim( Text( E_VPORT ) ); if ( t.empty() ) return 47620; if ( t.size() > 5 || t.find_first_not_of( "0123456789" ) != std::string::npos ) return 0; int n = atoi( t.c_str() ); return n >= 1 && n <= 65535 ? n : 0; }
static std::string Ago( double ms ) { if ( ms <= 0 ) return ""; long m = (long)( ( (double)time( nullptr ) * 1000.0 - ms ) / 60000.0 ); if ( m < 1 ) return "just now"; if ( m < 60 ) return std::to_string( m ) + " min ago"; if ( m < 1440 ) return std::to_string( m / 60 ) + " h ago"; return std::to_string( m / 1440 ) + " d ago"; }
static void LvSelectRow( int id, int row ) { LVITEMW s{}; s.stateMask = s.state = LVIS_SELECTED | LVIS_FOCUSED; SendMessageW( Ctl( id ), LVM_SETITEMSTATE, row, (LPARAM)&s ); }
static void VlanSetView( int v ); static void NetViewRefresh(); static void NetOpen();
static void VlanRefresh() {
	Call( Req( "vlan_adapters" ).b( "includeOther", Checked( K_VOTHER ) ).done(), []( const Json &j ) {
		if ( !Ok( j ) ) { SetText( S_VHINT, j.str( "error", "Could not list the network adapters." ) ); return; }
		std::string keep; if ( const VAdapt *c = VlanAdapter() ) keep = c->name; g_vad.clear(); std::vector<std::vector<std::string>> rows; std::vector<std::string> keys;
		if ( auto *a = j.get( "adapters" ) ) for ( auto &x : a->a ) { VAdapt v; v.name = x.str( "name" ); v.ip = x.str( "ip" ); v.provider = x.str( "provider" ); g_vad.push_back( v );
			rows.push_back( { v.name, v.provider.empty() ? "(not recognised)" : v.provider, v.ip + "/" + std::to_string( (int)x.num( "prefix", 0 ) ), x.str( "status" ) } ); keys.push_back( v.name + "\t" + v.ip ); }
		LvFill( L_VADAPT, rows, keys, g_keysVAd );
		if ( LvSel( Ctl( L_VADAPT ) ) < 0 ) { std::string want = keep.empty() ? j.str( "default" ) : keep; for ( size_t i = 0; i < g_vad.size(); i++ ) if ( g_vad[i].name == want ) { LvSelectRow( L_VADAPT, (int)i ); break; } }
		SetText( S_VHINT, g_vad.empty() ? "No virtual network adapter was found. Start your VPN app (ZeroTier, Packet Raft, Hotshare, Radmin VPN, Hamachi, …) and press Refresh. You can still type an address by hand." : "" );
	} );
	Call( Req( "vlan_networks" ).done(), []( const Json &j ) {
		if ( !Ok( j ) ) return; auto *st = j.get( "store" ); if ( !st ) return;
		std::vector<std::vector<std::string>> rows, prow; std::vector<std::string> keys, pkeys; g_vNetInvite.clear(); g_vPeerAddr.clear();
		if ( auto *a = st->get( "networks" ) ) for ( auto &n : a->a ) { std::string sv; if ( auto *s = n.get( "servers" ) ) for ( auto &e : s->a ) sv += ( sv.empty() ? "" : ", " ) + e.s; auto *ag = n.get( "auto" ); bool au = !ag || !( ag->type == Json::Bool && !ag->b );
			rows.push_back( { n.str( "name" ), n.str( "adapter" ), sv, au ? "yes" : "no" } ); keys.push_back( n.str( "id" ) ); g_vNetInvite.push_back( n.str( "invite" ) ); }
		if ( auto *a = st->get( "peers" ) ) for ( auto &p : a->a ) { std::string addr = p.str( "ip" ) + ":" + std::to_string( (int)p.num( "port", 47620 ) ); std::string nm = p.str( "name" ); if ( nm.empty() && !p.str( "key" ).empty() ) nm = Short( p.str( "key" ) );
			prow.push_back( { nm, addr, Ago( p.num( "seen", 0 ) ) } ); pkeys.push_back( p.str( "key" ).empty() ? addr : p.str( "key" ) ); g_vPeerAddr.push_back( addr ); }
		LvFill( L_VNETS, rows, keys, g_keysVNet ); LvFill( L_VPEERS, prow, pkeys, g_keysVPeer );
	} );
}
static void VlanTest() {
	int port = VlanPort(); if ( !port ) { Banner( "The port must be a number from 1 to 65535 (the default is 47620)." ); return; }
	std::string ip = Trim( Text( E_VIP ) ); if ( ip.empty() ) { Banner( "Enter your friend's VLAN IP address first (the address their VPN app shows)." ); return; }
	std::string ad; if ( const VAdapt *a = VlanAdapter() ) ad = a->name; Banner( "" ); Enable( B_VTEST, false ); SetText( S_VVERDICT, "Testing…" );
	Call( Req( "vlan_test" ).str( "text", ip ).num( "port", port ).str( "adapter", ad ).done(), []( const Json &j ) {
		Enable( B_VTEST, true ); std::vector<std::vector<std::string>> rows; std::vector<std::string> keys;
		if ( !Ok( j ) ) { SetText( S_VVERDICT, j.str( "error", "The test could not run." ) ); LvFill( L_VDIAG, rows, keys, g_keysVDiag ); return; }
		if ( auto *a = j.get( "steps" ) ) for ( auto &s : a->a ) { std::string lv = s.str( "level" ); rows.push_back( { s.str( "title" ), lv == "ok" ? "OK" : lv == "warn" ? "Check" : lv == "fail" ? "Problem" : "Info", s.str( "detail" ) } ); keys.push_back( s.str( "id" ) ); }
		LvFill( L_VDIAG, rows, keys, g_keysVDiag ); SetText( S_VVERDICT, j.str( "verdict" ) );
	} );
}
static void ShowPlay() { TabCtrl_SetCurSel( g_tabCtl, 0 ); g_tab = 0; Layout(); PollStatus(); }
static void VlanJoin( const std::string &inv, const std::string &extra, const std::string &pw ) {
	Req r( "join" ); r.str( "invite", inv ).str( "password", pw ).str( "name", g_set.name.empty() ? "Player" : g_set.name ).str( "tcpRelay", g_set.tcpRelay ); if ( !extra.empty() ) r.str( "extraServer", extra );   // the typed address is tried first; the invite's pinned CA still has to vouch for the server
	Banner( "Connecting over the virtual network…", true );
	Call( r.done(), [extra]( const Json &j ) {
		if ( Fail( j ) ) return;
		if ( !extra.empty() ) { size_t c = extra.find( ':' ); std::string h = extra.substr( 0, c ), p = c == std::string::npos ? "" : extra.substr( c + 1 ); Call( Req( "vlan_peer_note" ).str( "ip", h ).num( "port", p.empty() ? 47620 : atoi( p.c_str() ) ).done(), []( const Json & ) {} ); }
		ShowPlay();
	} );
}
static void VlanConnect() {
	std::string inv = Trim( Text( E_VINVITE ) ); if ( inv.empty() ) { Banner( "Paste the invite your friend sent you. It proves the server is genuine; the address you typed is tried first." ); return; }
	std::string ip = Trim( Text( E_VIP ) ), extra; if ( !ip.empty() ) { int port = VlanPort(); if ( !port ) { Banner( "The port must be a number from 1 to 65535 (the default is 47620)." ); return; } extra = ip.find( ':' ) == std::string::npos ? ip + ":" + std::to_string( port ) : ip; }
	VlanJoin( inv, extra, Text( E_VPW ) );
}
static void VlanHost() {
	const VAdapt *a = VlanAdapter(); if ( !a ) { Banner( "Select your virtual network adapter first (start your VPN app, then press Refresh)." ); return; }
	Req r( "host" ); r.str( "vlanAdapter", a->name ).b( "upnp", false ).str( "name", g_set.name.empty() ? "Player" : g_set.name ).str( "password", Text( E_VPW ) ).b( "approval", false ).b( "lan", false ).b( "announce", false ).str( "tcpRelay", g_set.tcpRelay );
	Enable( B_VHOST, false ); Banner( "Starting your server on " + a->name + " (" + a->ip + ")…", true );
	Call( r.done(), []( const Json &j ) { Enable( B_VHOST, true ); if ( Fail( j ) ) return; g_invite = j.str( "invite" ); ShowHostWarnings( j ); ShowPlay(); } );
}
static void VlanSaveNetwork() {
	std::string inv = Trim( Text( E_VINVITE ) ); if ( inv.empty() ) inv = g_invite; if ( inv.empty() ) { Banner( "Paste an invite, or host a session first: a network is saved from its invite." ); return; }
	std::string ad, prov; if ( const VAdapt *a = VlanAdapter() ) { ad = a->name; prov = a->provider; }
	Call( Req( "vlan_network_save" ).str( "invite", inv ).str( "adapter", ad ).str( "provider", prov ).b( "auto", Checked( K_VAUTO ) ).done(), []( const Json &j ) { if ( !Fail( j ) ) { Banner( "Network saved.", true ); VlanRefresh(); } } );
}
static void VlanUseNetwork() {
	int s = LvSel( Ctl( L_VNETS ) ); if ( s < 0 || s >= (int)g_vNetInvite.size() ) { Banner( "Select a saved network first." ); return; } if ( g_vNetInvite[s].empty() ) { Banner( "That network has no invite stored. Paste one above and save it again." ); return; }
	VlanJoin( g_vNetInvite[s], "", Text( E_VPW ) );
}
static void VlanRemoveNetwork() { std::string id = Selected( L_VNETS, g_keysVNet ); if ( id.empty() ) { Banner( "Select a saved network first." ); return; } Call( Req( "vlan_network_remove" ).str( "id", id ).done(), []( const Json &j ) { if ( !Fail( j ) ) VlanRefresh(); } ); }
static void VlanUsePeer() { int s = LvSel( Ctl( L_VPEERS ) ); if ( s < 0 || s >= (int)g_vPeerAddr.size() ) return; const std::string &a = g_vPeerAddr[s]; size_t c = a.find( ':' ); SetText( E_VIP, a.substr( 0, c ) ); if ( c != std::string::npos ) SetText( E_VPORT, a.substr( c + 1 ) ); }
// Rejoin a saved network by itself when its VPN adapter comes up. Matched by adapter NAME, so a changed VPN address does not matter. One try per 30 s; after a failure (for example a password is needed) it waits 10 minutes.
static void VlanAutoRejoin() {
	if ( !g_svcUp || SessionActive() || g_vAutoBusy || g_launchPending ) return; ULONGLONG now = GetTickCount64(); if ( now < g_vAutoLast ) return;
#ifdef GL_UI_TEST
	g_vAutoLast = now + 1000;   // the UI tests cannot wait 30 s between tries
#else
	g_vAutoLast = now + 30000;
#endif
	g_vAutoBusy = true;
	Call( Req( "vlan_ready" ).done(), []( const Json &j ) {
		g_vAutoBusy = false; if ( !Ok( j ) || SessionActive() ) return; auto *a = j.get( "networks" ); if ( !a || a->a.empty() ) return; const Json &n = a->a[0]; std::string inv = n.str( "invite" ); if ( inv.empty() ) return;
		Banner( "Your virtual network \"" + n.str( "name" ) + "\" is online: reconnecting…", true );
		Req r( "join" ); r.str( "invite", inv ).str( "name", g_set.name.empty() ? "Player" : g_set.name ).str( "tcpRelay", g_set.tcpRelay );
		Call( r.done(), []( const Json &k ) { if ( Ok( k ) ) { Banner( "" ); return; } g_vAutoLast = GetTickCount64() + 600000; Banner( "Could not reconnect to your saved network: " + k.str( "error", "unknown error" ) ); } );
	} );
}
static void GotoPlayWithInvite( const std::string &invite ) { if ( invite.empty() ) return; TabCtrl_SetCurSel( g_tabCtl, 0 ); g_tab = 0; Layout(); SetText( E_INVITE, invite ); SetFocus( Ctl( E_JOINPW ) ); }
static void SendPresence() { if ( g_set.servers.empty() ) return; Call( Req( "presence" ).str( "server", g_set.servers[0] ).str( "name", g_set.name.empty() ? "Player" : g_set.name ).str( "status", g_set.presence ? "online" : "offline" ).done(), []( const Json & ) {} ); }
static void RunDiag() {
	if ( g_set.servers.empty() ) { Banner( "The connection test needs a GameLink server: add one in Settings." ); return; } Enable( B_RUNDIAG, false ); SetText( B_RUNDIAG, "Testing…" );
	Call( Req( "diag" ).list( "servers", g_set.servers ).num( "samples", 8 ).done(), []( const Json &j ) {
		Enable( B_RUNDIAG, true ); SetText( B_RUNDIAG, "Run test" ); if ( Fail( j ) ) return; std::vector<std::vector<std::string>> rows; std::vector<std::string> keys, store;
		if ( auto *a = j.get( "servers" ) ) for ( auto &d : a->a ) {
			bool up = IsTrue( d, "reachable" ); int loss = (int)d.num( "lossPercent" ), jit = (int)d.num( "jitterMs" ), avg = (int)d.num( "avgMs" );
			std::string verdict = !up ? "Unreachable" : ( loss > 2 || jit > 30 || avg > 250 ) ? "Unstable" : avg > 120 ? "Slow" : "Good";
			rows.push_back( { d.str( "server" ), up ? std::to_string( (int)d.num( "minMs" ) ) + " / " + std::to_string( avg ) + " / " + std::to_string( (int)d.num( "maxMs" ) ) + " ms" : "-", up ? std::to_string( jit ) + " ms" : "-", std::to_string( loss ) + "%", verdict } ); keys.push_back( d.str( "server" ) );
		}
		LvFill( L_DIAG, rows, keys, store );
	} );
}
static void LoadSettingsIntoControls() {
	std::string s; for ( auto &v : g_set.servers ) s += v + "\r\n"; SetText( E_SERVERS, s ); SetText( E_NAME, g_set.name ); SetText( E_PUBHOST, g_set.publicHost ); SetText( E_UPDURL, g_set.updateUrl ); Check( K_AUTOPLAY, g_set.autoPlay ); Check( K_OWNSERVER, g_set.servers.empty() ); Enable( K_OWNSERVER, !g_set.servers.empty() ); Check( K_ONLINE, g_set.presence ); Check( K_ANNOUNCE, g_set.presence ); Enable( K_ANNOUNCE, g_set.presence );
	SendMessageW( Ctl( C_TCPRELAY ), CB_SETCURSEL, g_set.tcpRelay == "always" ? 1 : g_set.tcpRelay == "never" ? 2 : 0, 0 );
}
static void SaveSettingsFromControls() {
	std::vector<std::string> servers; std::string t = Text( E_SERVERS ); size_t p = 0;
	while ( p <= t.size() ) { size_t e = t.find_first_of( "\r\n", p ); std::string line = Trim( t.substr( p, e == std::string::npos ? std::string::npos : e - p ) ); if ( !line.empty() ) { if ( !ValidServer( line ) ) { Banner( "A server must look like host:port, not \"" + line + "\"." ); return; } if ( servers.size() < 16 ) servers.push_back( line ); } if ( e == std::string::npos ) break; p = e + 1; }
	std::string name = Trim( Text( E_NAME ) ); if ( name.size() > 32 || name.find_first_of( "\r\n" ) != std::string::npos ) { Banner( "The name can be 32 characters at most." ); return; }
	std::string pub = Trim( Text( E_PUBHOST ) ); if ( !pub.empty() ) { bool okc = pub.size() <= 100; for ( char c : pub ) if ( !( isalnum( (unsigned char)c ) || c == '.' || c == '-' ) ) okc = false; if ( !okc ) { Banner( "The public address must be an IP address or a host name (letters, digits, dots and dashes)." ); return; } }
	int rel = (int)SendMessageW( Ctl( C_TCPRELAY ), CB_GETCURSEL, 0, 0 );
	g_set.publicHost = pub; g_set.servers = servers; g_set.name = name; g_set.updateUrl = Trim( Text( E_UPDURL ) ); g_set.tcpRelay = rel == 1 ? "always" : rel == 2 ? "never" : "auto";
	if ( g_set.servers.empty() ) { g_set.presence = false; Check( K_ONLINE, false ); }
	Check( K_OWNSERVER, g_set.servers.empty() ); Enable( K_OWNSERVER, !g_set.servers.empty() );
	if ( !SaveSettings() ) { Banner( "Could not save the settings." ); return; } Banner( "Saved.", true ); SendPresence();
}
// ---- updates (signed manifest; see docs/RELEASE.md)
static void CheckUpdate() {
	g_set.updateUrl = Trim( Text( E_UPDURL ) ); SaveSettings(); g_updReady = false; Enable( B_APPLYUPD, false );
	if ( !UpdatesConfigured() ) { SetText( S_UPDMSG, "Updates are not configured in this build (no release key is pinned)." ); return; }
	if ( g_set.updateUrl.empty() ) { SetText( S_UPDMSG, "Enter the update address first." ); return; }
	SetText( S_UPDMSG, "Checking…" ); std::string url = g_set.updateUrl;
	RunThread( [url] { UpdateInfo u; std::string err; bool ok = CheckForUpdate( url, GL_VERSION_STRING, u, err ); auto *fn = new std::function<void()>( [=] {
		if ( !ok ) { SetText( S_UPDMSG, "Update check failed: " + err ); return; }
		if ( !u.available ) { SetText( S_UPDMSG, "You are up to date." ); return; }
		g_upd = u; g_updReady = true; Enable( B_APPLYUPD, true ); SetText( S_UPDMSG, "Version " + u.version + " is available and its signature is valid." + ( u.notes.empty() ? "" : "\r\n" + u.notes ) ); } );
		if ( !g_hwnd || !PostMessageW( g_hwnd, WM_APP + 2, 0, (LPARAM)fn ) ) delete fn; } );
}
static void ApplyUpdate() {
	if ( !g_updReady ) return; Enable( B_APPLYUPD, false ); Enable( B_CHECKUPD, false ); SetText( S_UPDMSG, "Downloading and verifying…" ); UpdateInfo u = g_upd;
	RunThread( [u] { std::wstring path; std::string err; bool ok = DownloadUpdate( u, path, err ); auto *fn = new std::function<void()>( [=] {
		Enable( B_CHECKUPD, true ); if ( !ok ) { SetText( S_UPDMSG, "Download failed: " + err ); Enable( B_APPLYUPD, true ); return; }
		SetText( S_UPDMSG, "The installer is starting…" ); ShellExecuteW( g_hwnd, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL ); PostMessageW( g_hwnd, WM_CLOSE, 0, 0 ); } );   // the installer asks for administrator rights itself
		if ( !g_hwnd || !PostMessageW( g_hwnd, WM_APP + 2, 0, (LPARAM)fn ) ) delete fn; } );
}
static void BrowseForGame() {
	BROWSEINFOW bi{}; bi.hwndOwner = g_hwnd; bi.lpszTitle = L"Choose the folder of a game"; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
	if ( PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW( &bi ) ) { wchar_t path[MAX_PATH]; if ( SHGetPathFromIDListW( pidl, path ) ) Call( Req( "addgame" ).str( "dir", U( path ) ).done(), []( const Json &j ) { if ( !Fail( j ) ) LoadGames(); } ); CoTaskMemFree( pidl ); }
}

// ---------------------------------------------------------------- window
static void OnCommand( int id, int code ) {
	switch ( id ) {
	case C_GAME: if ( code == CBN_SELCHANGE ) { UpdateGameInfo(); if ( const Game *sg = SelectedGame() ) CheckGbeFolder( *sg ); } break;
	case B_ADDFOLDER: BrowseForGame(); break;
	case B_CHANGEEXE: case B_CHANGEEXE2: ChooseExe(); break;
	case B_LAUNCH: ManualLaunch(); break;
	case C_GBE: if ( code == CBN_SELCHANGE ) ChooseGbe( (int)SendMessageW( Ctl( C_GBE ), CB_GETCURSEL, 0, 0 ) ); break;
	case B_GBEDIR: ChooseGbeDir(); break;
	case K_AUTOPLAY: g_set.autoPlay = Checked( K_AUTOPLAY ); SaveSettings(); UpdateGameInfo(); break;
	case B_HOST: DoHost(); break;
	case B_VVCONN: VlanSetView( 0 ); break; case B_VVNET: VlanSetView( 1 ); break; case B_NOPEN: NetOpen(); break;
	case B_VREFRESH: VlanRefresh(); break; case K_VOTHER: if ( code == BN_CLICKED ) VlanRefresh(); break; case B_VTEST: VlanTest(); break; case B_VCONNECT: VlanConnect(); break; case B_VHOST: VlanHost(); break;
	case B_VNETUSE: VlanUseNetwork(); break; case B_VNETSAVE: VlanSaveNetwork(); break; case B_VNETREMOVE: VlanRemoveNetwork(); break;
	case B_JOIN: DoJoin(); break;
	case B_COPYINVITE: CopyToClipboard( Text( E_MYINVITE ) ); break;
	case B_LEAVE: Call( Req( "leave" ).done(), []( const Json &j ) { Fail( j ); g_invite.clear(); PollStatus(); } ); break;
	case B_APPROVE: case B_DENY: { std::string k = Selected( L_PENDING, g_keysPending ); if ( k.empty() ) { Banner( "Select a waiting player first." ); break; } Call( Req( id == B_APPROVE ? "approve" : "deny" ).str( "key", k ).done(), []( const Json &j ) { Fail( j ); PollStatus(); } ); break; }
	case B_KICK: case B_BAN: { std::string k = Selected( L_PEERS, g_keysPeers ); if ( k.empty() ) { Banner( "Select a member first." ); break; } Call( Req( "kick" ).str( "key", k ).b( "ban", id == B_BAN ).done(), []( const Json &j ) { Fail( j ); PollStatus(); } ); break; }
	case B_COPYKEY: CopyToClipboard( g_myKey ); break;
	case K_ONLINE: {
		bool on = Checked( K_ONLINE ); if ( on && g_set.servers.empty() ) { Check( K_ONLINE, false ); Banner( "Friends need a GameLink server: add one in Settings." ); break; }
		g_set.presence = on; Check( K_ANNOUNCE, on ); Enable( K_ANNOUNCE, on ); SaveSettings(); SendPresence(); break; }
	case B_ADDFRIEND: { if ( g_set.servers.empty() ) { Banner( "Friends need a GameLink server: add one in Settings." ); break; } std::string k = Trim( Text( E_FRIENDKEY ) );
		Call( Req( "friend_add" ).str( "key", k ).str( "server", g_set.servers[0] ).done(), []( const Json &j ) { if ( !Fail( j ) ) { SetText( E_FRIENDKEY, "" ); Banner( "Request sent. They appear in your list once they add you too.", true ); LoadFriends(); } } ); break; }
	case B_ACCEPT: case B_DECLINE: { std::string k = Selected( L_REQUESTS, g_keysReq ); if ( k.empty() ) { Banner( "Select a request first." ); break; } Call( Req( id == B_ACCEPT ? "friend_add" : "friend_remove" ).str( "key", k ).done(), []( const Json &j ) { Fail( j ); LoadFriends(); } ); break; }
	case B_FRIENDJOIN: { int s = LvSel( Ctl( L_FRIENDS ) ); if ( s < 0 || s >= (int)g_friendInvites.size() || g_friendInvites[s].empty() ) { Banner( "That friend is not hosting a session you can join." ); break; } GotoPlayWithInvite( g_friendInvites[s] ); break; }
	case B_FRIENDREMOVE: { std::string k = Selected( L_FRIENDS, g_keysFriends ); if ( k.empty() ) { Banner( "Select a friend first." ); break; } Call( Req( "friend_remove" ).str( "key", k ).done(), []( const Json &j ) { Fail( j ); LoadFriends(); } ); break; }
	case B_CHATRETRY: ChatRetry(); break;
	case B_CHATSTANDALONE: ChatOpenStandalone(); break;
	case B_LANJOIN: { int s = LvSel( Ctl( L_LAN ) ); if ( s < 0 || s >= (int)g_lanInvites.size() ) { Banner( "Select a session first." ); break; } GotoPlayWithInvite( g_lanInvites[s] ); break; }
	case B_RUNDIAG: RunDiag(); break;
	case B_SAVESET: SaveSettingsFromControls(); break;
	case B_CHECKUPD: CheckUpdate(); break;
	case B_APPLYUPD: ApplyUpdate(); break;
	}
}
static LRESULT CALLBACK PageProc( HWND h, UINT m, WPARAM w, LPARAM l ) {
	switch ( m ) {   // pages only host controls: everything they report is handled by the main window
	case WM_COMMAND: case WM_NOTIFY: return SendMessageW( g_hwnd, m, w, l );
	case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: case WM_CTLCOLORBTN: return SendMessageW( g_hwnd, m, w, l );
	}
	return DefWindowProcW( h, m, w, l );
}
static HWND Mk( HWND parent, const wchar_t *cls, const wchar_t *text, DWORD style, int id, DWORD ex = 0 ) { return CreateWindowExW( ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, parent, (HMENU)(INT_PTR)id, GetModuleHandleW( nullptr ), nullptr ); }
static void Lbl( HWND p, int id, const wchar_t *t ) { Mk( p, L"STATIC", t, SS_LEFT, id ); }
static void BuildControls() {
	const DWORD TS = WS_TABSTOP, EDIT = ES_AUTOHSCROLL | WS_TABSTOP, LVS = LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP | WS_BORDER;
	HWND p = g_page[0];   // Play
	Lbl( p, LB_GAME, L"Game" ); Mk( p, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | TS, C_GAME ); Mk( p, L"BUTTON", L"Add game folder…", BS_PUSHBUTTON | TS, B_ADDFOLDER ); Mk( p, L"STATIC", L"", SS_LEFT, S_GAMEINFO ); Mk( p, L"STATIC", L"", SS_LEFT, S_LAUNCH ); Mk( p, L"BUTTON", L"Change…", BS_PUSHBUTTON | TS, B_CHANGEEXE ); Mk( p, L"BUTTON", L"Start the game for me, and end the session when it closes", BS_AUTOCHECKBOX | TS, K_AUTOPLAY );
	Lbl( p, LB_GBE, L"Goldberg build" ); Mk( p, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | TS, C_GBE ); Mk( p, L"BUTTON", L"Choose folder\u2026", BS_PUSHBUTTON | TS, B_GBEDIR ); Mk( p, L"STATIC", L"", SS_LEFT, S_GBE );
	Mk( p, L"STATIC", L"", SS_LEFT, S_AGAME ); Mk( p, L"BUTTON", L"Launch Game", BS_DEFPUSHBUTTON | TS, B_LAUNCH ); Mk( p, L"BUTTON", L"Change Executable", BS_PUSHBUTTON | TS, B_CHANGEEXE2 );
	Mk( p, L"BUTTON", L"Host a session", BS_GROUPBOX, G_HOST ); Lbl( p, LB_HOSTPW, L"Password (optional)" ); Mk( p, L"EDIT", L"", EDIT | ES_PASSWORD, E_HOSTPW, WS_EX_CLIENTEDGE );
	Mk( p, L"BUTTON", L"I approve each player before they join", BS_AUTOCHECKBOX | TS, K_APPROVAL ); Mk( p, L"BUTTON", L"Show on my local network", BS_AUTOCHECKBOX | TS, K_LAN ); Mk( p, L"BUTTON", L"Let friends join me (needs “Appear online”)", BS_AUTOCHECKBOX | TS, K_ANNOUNCE ); Mk( p, L"BUTTON", L"Hide my IP address (always relay; higher ping)", BS_AUTOCHECKBOX | TS, K_RELAY ); Mk( p, L"BUTTON", L"Host on this PC (no server needed)", BS_AUTOCHECKBOX | TS, K_OWNSERVER ); Mk( p, L"BUTTON", L"Host a session", BS_DEFPUSHBUTTON | TS, B_HOST );
	Mk( p, L"BUTTON", L"Join a session", BS_GROUPBOX, G_JOIN ); Lbl( p, LB_INVITE, L"Invite" ); Mk( p, L"EDIT", L"", ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL | TS, E_INVITE, WS_EX_CLIENTEDGE ); Lbl( p, LB_JOINPW, L"Password (if the host set one)" ); Mk( p, L"EDIT", L"", EDIT | ES_PASSWORD, E_JOINPW, WS_EX_CLIENTEDGE ); Mk( p, L"BUTTON", L"Join", BS_PUSHBUTTON | TS, B_JOIN );
	Mk( p, L"STATIC", L"", SS_LEFT, S_SESSION ); Mk( p, L"STATIC", L"", SS_LEFT, S_JOINMSG ); Lbl( p, LB_MYINV, L"Invite: send this to your friends" ); Mk( p, L"EDIT", L"", EDIT | ES_READONLY, E_MYINVITE, WS_EX_CLIENTEDGE ); Mk( p, L"BUTTON", L"Copy invite", BS_PUSHBUTTON | TS, B_COPYINVITE );
	Lbl( p, LB_MEMBERS, L"Players in this session" ); Mk( p, WC_LISTVIEWW, L"", LVS, L_PEERS, WS_EX_CLIENTEDGE ); Lbl( p, LB_WAITING, L"Waiting to join" ); Mk( p, WC_LISTVIEWW, L"", LVS | LVS_NOCOLUMNHEADER, L_PENDING, WS_EX_CLIENTEDGE );
	Mk( p, L"BUTTON", L"Approve", BS_PUSHBUTTON | TS, B_APPROVE ); Mk( p, L"BUTTON", L"Deny", BS_PUSHBUTTON | TS, B_DENY ); Mk( p, L"BUTTON", L"Kick", BS_PUSHBUTTON | TS, B_KICK ); Mk( p, L"BUTTON", L"Ban", BS_PUSHBUTTON | TS, B_BAN ); Mk( p, L"BUTTON", L"Leave session", BS_PUSHBUTTON | TS, B_LEAVE );
	Mk( p, L"EDIT", L"", ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL, E_LOG, WS_EX_CLIENTEDGE );
	LvCols( Ctl( L_PEERS ), { { L"Player", 220 }, { L"Address", 130 }, { L"Ping", 80 }, { L"Route", 80 } } ); LvCols( Ctl( L_PENDING ), { { L"Player", 260 } } );
	p = g_page[1];   // Friends
	Lbl( p, LB_MYKEY, L"Your player key: friends add you with this" ); Mk( p, L"EDIT", L"", EDIT | ES_READONLY, E_MYKEY, WS_EX_CLIENTEDGE ); Mk( p, L"BUTTON", L"Copy", BS_PUSHBUTTON | TS, B_COPYKEY );
	Mk( p, L"BUTTON", L"Appear online to my friends", BS_AUTOCHECKBOX | TS, K_ONLINE ); Lbl( p, LB_FNOTE, L"Your name is set in Settings. Friends only see you if you both added each other." );
	Lbl( p, LB_ADDF, L"Add a friend by player key" ); Mk( p, L"EDIT", L"", EDIT, E_FRIENDKEY, WS_EX_CLIENTEDGE ); Mk( p, L"BUTTON", L"Add", BS_PUSHBUTTON | TS, B_ADDFRIEND );
	Lbl( p, LB_REQ, L"Friend requests" ); Mk( p, WC_LISTVIEWW, L"", LVS, L_REQUESTS, WS_EX_CLIENTEDGE ); Mk( p, L"BUTTON", L"Accept", BS_PUSHBUTTON | TS, B_ACCEPT ); Mk( p, L"BUTTON", L"Decline", BS_PUSHBUTTON | TS, B_DECLINE );
	Lbl( p, LB_FR, L"Friends" ); Mk( p, WC_LISTVIEWW, L"", LVS, L_FRIENDS, WS_EX_CLIENTEDGE ); Mk( p, L"BUTTON", L"Join this friend's session", BS_PUSHBUTTON | TS, B_FRIENDJOIN ); Mk( p, L"BUTTON", L"Remove friend", BS_PUSHBUTTON | TS, B_FRIENDREMOVE );
	LvCols( Ctl( L_REQUESTS ), { { L"Name", 220 }, { L"Key", 120 } } ); LvCols( Ctl( L_FRIENDS ), { { L"Name", 220 }, { L"Status", 110 }, { L"Game", 200 } } );
	p = g_page[2];   // Local network
	{ HWND cp = g_page[5]; Mk( cp, L"STATIC", L"", SS_LEFT, S_CHATMSG ); Mk( cp, L"BUTTON", L"Retry", BS_PUSHBUTTON | TS, B_CHATRETRY ); Mk( cp, L"BUTTON", L"Open chat in its own window", BS_PUSHBUTTON | TS, B_CHATSTANDALONE ); ShowWindow( GetDlgItem( cp, B_CHATRETRY ), SW_HIDE ); }
	{ HWND vp = g_page[6];   // External VLAN
		Lbl( vp, LB_VADAPT, L"Virtual network adapter (start your VPN app first)" ); Mk( vp, WC_LISTVIEWW, L"", LVS, L_VADAPT, WS_EX_CLIENTEDGE ); Mk( vp, L"BUTTON", L"Refresh", BS_PUSHBUTTON | TS, B_VREFRESH ); Mk( vp, L"BUTTON", L"Show other adapters", BS_AUTOCHECKBOX | TS, K_VOTHER );
		Lbl( vp, LB_VIP, L"Friend's VLAN IP" ); Mk( vp, L"EDIT", L"", EDIT, E_VIP, WS_EX_CLIENTEDGE ); Lbl( vp, LB_VPORT, L"Port" ); Mk( vp, L"EDIT", L"47620", EDIT | ES_NUMBER, E_VPORT, WS_EX_CLIENTEDGE );
		Mk( vp, L"BUTTON", L"Test connection", BS_PUSHBUTTON | TS, B_VTEST ); Mk( vp, L"BUTTON", L"Connect", BS_PUSHBUTTON | TS, B_VCONNECT ); Mk( vp, L"BUTTON", L"Host server", BS_PUSHBUTTON | TS, B_VHOST );
		Lbl( vp, LB_VINV, L"Invite (needed to connect: it proves the server is genuine)" ); Mk( vp, L"EDIT", L"", EDIT, E_VINVITE, WS_EX_CLIENTEDGE ); Lbl( vp, LB_VPW, L"Password (if any)" ); Mk( vp, L"EDIT", L"", EDIT | ES_PASSWORD, E_VPW, WS_EX_CLIENTEDGE );
		Mk( vp, L"BUTTON", L"Reconnect to saved networks automatically", BS_AUTOCHECKBOX | TS, K_VAUTO ); Mk( vp, L"STATIC", L"", SS_LEFT, S_VVERDICT ); Mk( vp, WC_LISTVIEWW, L"", LVS, L_VDIAG, WS_EX_CLIENTEDGE );
		Lbl( vp, LB_VNETS, L"Saved networks" ); Mk( vp, WC_LISTVIEWW, L"", LVS, L_VNETS, WS_EX_CLIENTEDGE ); Mk( vp, L"BUTTON", L"Connect", BS_PUSHBUTTON | TS, B_VNETUSE ); Mk( vp, L"BUTTON", L"Save this network", BS_PUSHBUTTON | TS, B_VNETSAVE ); Mk( vp, L"BUTTON", L"Remove", BS_PUSHBUTTON | TS, B_VNETREMOVE );
		Lbl( vp, LB_VPEERS, L"Recently used peers (double-click to use)" ); Mk( vp, L"BUTTON", L"Connection", BS_PUSHBUTTON | TS, B_VVCONN ); Mk( vp, L"BUTTON", L"Shared network", BS_PUSHBUTTON | TS, B_VVNET );
		Mk( vp, L"STATIC", L"", SS_LEFT, S_NHEAD ); Lbl( vp, LB_NMEM, L"Members" ); Mk( vp, WC_LISTVIEWW, L"", LVS, L_NMEMBERS, WS_EX_CLIENTEDGE ); Lbl( vp, LB_NROOMS, L"Rooms" ); Mk( vp, WC_LISTVIEWW, L"", LVS, L_NROOMS, WS_EX_CLIENTEDGE ); Lbl( vp, LB_NREQ, L"Join requests (approve them in the Network window)" ); Mk( vp, WC_LISTVIEWW, L"", LVS, L_NREQS, WS_EX_CLIENTEDGE );
		Mk( vp, L"STATIC", L"", SS_LEFT, S_NDIAG ); Mk( vp, L"BUTTON", L"Open the Network window", BS_PUSHBUTTON | TS, B_NOPEN ); Mk( vp, WC_LISTVIEWW, L"", LVS, L_VPEERS, WS_EX_CLIENTEDGE ); Mk( vp, L"STATIC", L"", SS_LEFT, S_VHINT );
		Check( K_VAUTO, true ); VlanSetView( 0 ); for ( const wchar_t *it : { L"Bundled Goldberg (GameLink's build)", L"My own Goldberg build\u2026", L"Use the game's existing Goldberg" } ) SendMessageW( Ctl( C_GBE ), CB_ADDSTRING, 0, (LPARAM)it );
		LvCols( GetDlgItem( vp, L_VADAPT ), { { L"Adapter", 250 }, { L"Provider", 130 }, { L"Address", 130 }, { L"Status", 100 } } ); LvCols( GetDlgItem( vp, L_VDIAG ), { { L"Check", 170 }, { L"Result", 70 }, { L"Details", 640 } } );
		LvCols( GetDlgItem( vp, L_NMEMBERS ), { { L"Name", 200 }, { L"Role", 170 }, { L"Status", 80 }, { L"Address", 150 }, { L"ID", 140 } } ); LvCols( GetDlgItem( vp, L_NROOMS ), { { L"Room", 220 }, { L"New", 80 } } ); LvCols( GetDlgItem( vp, L_NREQS ), { { L"Name", 220 }, { L"ID", 140 } } );
		LvCols( GetDlgItem( vp, L_VNETS ), { { L"Network", 140 }, { L"Adapter", 150 }, { L"Servers", 200 }, { L"Auto", 50 } } ); LvCols( GetDlgItem( vp, L_VPEERS ), { { L"Player", 140 }, { L"Address", 160 }, { L"Last seen", 110 } } ); }
	Lbl( p, LB_LANHINT, L"Sessions found on this network without any server or internet. Hosts must choose “Show on my local network”." ); Mk( p, WC_LISTVIEWW, L"", LVS, L_LAN, WS_EX_CLIENTEDGE ); Mk( p, L"BUTTON", L"Join", BS_PUSHBUTTON | TS, B_LANJOIN );
	LvCols( Ctl( L_LAN ), { { L"Game", 200 }, { L"Hosted by", 160 }, { L"Address", 130 }, { L"Notes", 160 } } );
	p = g_page[3];   // Connection test
	Lbl( p, LB_DIAGHINT, L"Measures the round trip to your GameLink servers: ping, jitter (how much it varies) and lost replies." ); Mk( p, L"BUTTON", L"Run test", BS_PUSHBUTTON | TS, B_RUNDIAG ); Mk( p, WC_LISTVIEWW, L"", LVS, L_DIAG, WS_EX_CLIENTEDGE );
	LvCols( Ctl( L_DIAG ), { { L"Server", 220 }, { L"Ping min / avg / max", 190 }, { L"Jitter", 80 }, { L"Lost", 60 }, { L"Verdict", 110 } } );
	p = g_page[4];   // Settings
	Lbl( p, LB_SERV, L"GameLink servers (optional: leave empty to host on this PC; host:port, one per line; the first is used for friends)" ); Mk( p, L"EDIT", L"", ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | TS, E_SERVERS, WS_EX_CLIENTEDGE );
	Lbl( p, LB_NAME, L"Your name" ); Mk( p, L"EDIT", L"", EDIT, E_NAME, WS_EX_CLIENTEDGE ); Lbl( p, LB_PUBHOST, L"Public address (optional)" ); Mk( p, L"EDIT", L"", EDIT, E_PUBHOST, WS_EX_CLIENTEDGE ); Lbl( p, LB_PUBHINT, L"Only needed when friends cannot reach you while hosting on this PC: your public IP address or a dynamic-DNS name. Leave it empty to find it automatically through your router (UPnP)." ); Lbl( p, LB_RELAY, L"Networks that block UDP" ); HWND cb = Mk( p, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | TS, C_TCPRELAY );
	SendMessageW( cb, CB_ADDSTRING, 0, (LPARAM)L"Automatic (use the TCP relay only if UDP is blocked)" ); SendMessageW( cb, CB_ADDSTRING, 0, (LPARAM)L"Always use the TCP relay" ); SendMessageW( cb, CB_ADDSTRING, 0, (LPARAM)L"Never (UDP only)" );
	Lbl( p, LB_RELAYHINT, L"Games normally use UDP. If your network blocks it, GameLink can carry the relay over an encrypted TCP connection (slower, but it works)." ); Mk( p, L"BUTTON", L"Save", BS_PUSHBUTTON | TS, B_SAVESET );
	Mk( p, L"STATIC", W( std::string( "GameLink " ) + GL_VERSION_STRING + ( UpdatesConfigured() ? "" : "  -  updates are not configured in this build" ) ).c_str(), SS_LEFT, S_VERSION ); Lbl( p, LB_URL, L"Update address" ); Mk( p, L"EDIT", L"", EDIT, E_UPDURL, WS_EX_CLIENTEDGE );
	Mk( p, L"BUTTON", L"Check for updates", BS_PUSHBUTTON | TS, B_CHECKUPD ); Mk( p, L"BUTTON", L"Install update", BS_PUSHBUTTON | TS, B_APPLYUPD ); Mk( p, L"STATIC", L"", SS_LEFT, S_UPDMSG );
	Enable( B_APPLYUPD, false ); Enable( B_CHECKUPD, UpdatesConfigured() ); ApplyVisibility( false, false );   // start in the setup view (nothing from the session view may show before the first status arrives)
	for ( HWND page : g_page ) EnumChildWindows( page, []( HWND c, LPARAM f ) -> BOOL { DWORD pid = 0; GetWindowThreadProcessId( c, &pid ); if ( pid == GetCurrentProcessId() ) SendMessageW( c, WM_SETFONT, f, TRUE ); return TRUE; }, (LPARAM)g_font );   // never message the embedded chat process (it could block us)
}
#ifdef GL_UI_TEST
static void StartScenarios();
#endif
// ---------------------------------------------------------------- Chat tab: the Qt chat app, embedded as a child window of its page
// The chat is a separate process (chat\gamelink-chat.exe --embed <page hwnd>). It is started once, the first time the tab is opened; switching tabs
// only hides its window (a call keeps running); if it dies the tab says so and offers Retry / "open in its own window". Nothing here blocks the UI.
enum ChatState { CS_NONE, CS_STARTING, CS_RUNNING, CS_FAILED };
static ChatState g_chat = CS_NONE; static HANDLE g_chatProc = nullptr; static DWORD g_chatPid = 0, g_chatStartTick = 0; static HWND g_chatWnd = nullptr; static bool g_chatAttached = false; static DWORD g_chatAttachedThread = 0; static std::wstring g_chatErr; static int g_chatLaunches = 0;
static std::wstring ChatExe() {
#ifdef GL_UI_TEST
	wchar_t o[MAX_PATH]; if ( GetEnvironmentVariableW( L"GL_CHAT_EXE", o, MAX_PATH ) ) return o;   // tests only: a stand-in chat program
#endif
	wchar_t b[MAX_PATH]; GetModuleFileNameW( nullptr, b, MAX_PATH ); std::wstring d = b; d = d.substr( 0, LastPathSeparator( d ) ); return d + L"\\chat\\gamelink-chat.exe";
}
static bool ChatExeExists() { DWORD a = GetFileAttributesW( ChatExe().c_str() ); return a != INVALID_FILE_ATTRIBUTES && !( a & FILE_ATTRIBUTE_DIRECTORY ); }
static void ChatSetUi() {
	bool run = g_chat == CS_RUNNING; const wchar_t *msg = L"The chat opens here the first time you select this tab."; if ( g_chat == CS_STARTING ) msg = L"Starting chat…"; else if ( g_chat == CS_FAILED ) msg = g_chatErr.c_str();
	if ( HWND s = Ctl( S_CHATMSG ) ) { SetWindowTextW( s, msg ); ShowWindow( s, run ? SW_HIDE : SW_SHOW ); }
	if ( HWND b = Ctl( B_CHATRETRY ) ) ShowWindow( b, g_chat == CS_FAILED ? SW_SHOW : SW_HIDE );
	if ( HWND b = Ctl( B_CHATSTANDALONE ) ) { ShowWindow( b, run ? SW_HIDE : SW_SHOW ); EnableWindow( b, g_chat != CS_STARTING && ChatExeExists() ); }
}
static void ChatFit() { if ( g_chatWnd && IsWindow( g_chatWnd ) && g_page[5] ) { RECT rc; GetClientRect( g_page[5], &rc ); SetWindowPos( g_chatWnd, nullptr, 0, 0, rc.right, rc.bottom, SWP_NOZORDER | SWP_NOACTIVATE ); } }
static void ChatDetach() { if ( g_chatAttached ) { AttachThreadInput( GetCurrentThreadId(), g_chatAttachedThread, FALSE ); g_chatAttached = false; } }
static void ChatFocus() {   // keyboard input for the other process's window: share the input queue, then focus it
	if ( g_chat != CS_RUNNING || !g_chatWnd || !IsWindow( g_chatWnd ) ) return; DWORD t = GetWindowThreadProcessId( g_chatWnd, nullptr ); if ( !t ) return;
	if ( !g_chatAttached ) { if ( AttachThreadInput( GetCurrentThreadId(), t, TRUE ) ) { g_chatAttached = true; g_chatAttachedThread = t; } } SetFocus( g_chatWnd );
}
static void ChatFail( const std::wstring &why ) { ChatDetach(); if ( g_chatProc ) { CloseHandle( g_chatProc ); g_chatProc = nullptr; } g_chatWnd = nullptr; g_chatPid = 0; g_chat = CS_FAILED; g_chatErr = why; KillTimer( g_hwnd, 2 ); ChatSetUi(); }
static void ChatStart() {
	if ( g_chat == CS_STARTING || g_chat == CS_RUNNING ) return;   // never a second copy
	if ( !ChatExeExists() ) { ChatFail( L"Chat is not part of this installation (chat\\gamelink-chat.exe was not found). You can reinstall GameLink to get it." ); return; }
	std::wstring exe = ChatExe(), cmd = L"\"" + exe + L"\" --embed " + ( [] { wchar_t b[32]; swprintf( b, 32, L"%llx", (unsigned long long)(uintptr_t)g_page[5] ); return std::wstring( b ); } )();
	STARTUPINFOW si{ sizeof si }; PROCESS_INFORMATION pi{}; std::wstring dir = exe.substr( 0, LastPathSeparator( exe ) );
	if ( !CreateProcessW( exe.c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW * 0, nullptr, dir.c_str(), &si, &pi ) ) { ChatFail( L"Chat could not be started (Windows error " + std::to_wstring( GetLastError() ) + L"). Make sure the Qt files next to gamelink-chat.exe are present." ); return; }
	CloseHandle( pi.hThread ); g_chatProc = pi.hProcess; g_chatPid = pi.dwProcessId; g_chatStartTick = GetTickCount(); g_chat = CS_STARTING; g_chatWnd = nullptr; g_chatLaunches++; SetTimer( g_hwnd, 2, 200, nullptr ); ChatSetUi();
}
static void ChatPoll() {
	if ( g_chat != CS_STARTING && g_chat != CS_RUNNING ) { KillTimer( g_hwnd, 2 ); return; }
	if ( g_chatProc && WaitForSingleObject( g_chatProc, 0 ) == WAIT_OBJECT_0 ) {
		DWORD code = 0; GetExitCodeProcess( g_chatProc, &code ); if ( code == 3 ) { HANDLE ev = OpenEventW( EVENT_MODIFY_STATE, FALSE, L"Local\\GameLinkChatShowWindow" ); if ( ev ) { SetEvent( ev ); CloseHandle( ev ); }   /* the open chat window comes to the front instead of being a problem */
			ChatFail( L"The chat is already open in its own window; it was brought to the front. Close that window to use the chat here." ); }
		else ChatFail( L"The chat stopped unexpectedly (exit code " + std::to_wstring( (long long)(int)code ) + L"). Select Retry to start it again, or open it in its own window." ); return;
	}
	if ( g_chat == CS_STARTING ) {
		struct Ctx { DWORD pid; HWND found; } c{ g_chatPid, nullptr };
		EnumChildWindows( g_page[5], []( HWND h, LPARAM l ) -> BOOL { auto *c = (Ctx *)l; DWORD pid = 0; GetWindowThreadProcessId( h, &pid ); wchar_t cls[64] = {}; GetClassNameW( h, cls, 64 ); if ( pid == c->pid && GetParent( h ) == g_page[5] && ( wcsncmp( cls, L"Qt", 2 ) == 0 || wcsncmp( cls, L"GLFakeChat", 10 ) == 0 ) ) { c->found = h; return FALSE; } return TRUE; }, (LPARAM)&c );
		if ( c.found ) { g_chatWnd = c.found; g_chat = CS_RUNNING; ChatFit(); ChatSetUi(); if ( g_tab == 5 ) ChatFocus(); }
		else if ( GetTickCount() - g_chatStartTick > 20000 ) { TerminateProcess( g_chatProc, 1 ); ChatFail( L"The chat did not start in time. Select Retry, or open it in its own window." ); }
	} else if ( !g_chatWnd || !IsWindow( g_chatWnd ) ) { TerminateProcess( g_chatProc, 1 ); ChatFail( L"The chat window went away. Select Retry to start it again." ); }
}
static void ChatStop() {   // main window closing: ask the chat to quit, wait briefly, then end it
	KillTimer( g_hwnd, 2 ); ChatDetach(); if ( g_chatProc ) { if ( g_chatWnd && IsWindow( g_chatWnd ) ) PostMessageW( g_chatWnd, WM_CLOSE, 0, 0 ); if ( WaitForSingleObject( g_chatProc, 1500 ) != WAIT_OBJECT_0 ) TerminateProcess( g_chatProc, 0 ); CloseHandle( g_chatProc ); g_chatProc = nullptr; }
	g_chatWnd = nullptr; g_chat = CS_NONE;
}
static void ChatAutoStart() {   // the session just came up: start the chat in the background (same embedded start as opening the tab) so incoming calls, invites and the overlays work at once
	wchar_t off[8]; if ( GetEnvironmentVariableW( L"GL_NO_AUTOCHAT", off, 8 ) ) return;   // tests / support: "do not start it by yourself"
	if ( g_chat == CS_NONE && ChatExeExists() ) ChatStart();
}
static void ChatRetry() { if ( g_chat == CS_FAILED ) { g_chat = CS_NONE; ChatStart(); } }
// ---- the shared network view. The log lives in the chat process: it writes a read-only snapshot (social/ui/netviewbridge.cpp) that glnet::BuildNetView turns into text and rows.
static int g_vview = 0; static std::vector<std::string> g_keysNMem, g_keysNRoom, g_keysNReq;
static std::string NetViewFile() {
	wchar_t o[MAX_PATH]; if ( GetEnvironmentVariableW( L"GL_NETVIEW_FILE", o, MAX_PATH ) ) return U( o );
	wchar_t lp[MAX_PATH] = {}; std::string base; if ( SUCCEEDED( SHGetFolderPathW( nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, lp ) ) ) base = U( lp ); return base + "\\GameLink\\net-view.json";
}
static std::string ReadSmallFile( const std::string &path ) {
	HANDLE f = CreateFileW( W( path ).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr ); if ( f == INVALID_HANDLE_VALUE ) return ""; std::string out; char buf[8192]; DWORD n = 0;
	while ( out.size() < ( 1u << 20 ) && ReadFile( f, buf, sizeof buf, &n, nullptr ) && n ) out.append( buf, n ); CloseHandle( f ); return out;
}
static void NetViewRefresh() {
	glnet::NetViewModel m = glnet::BuildNetView( ReadSmallFile( NetViewFile() ), (int64_t)time( nullptr ) * 1000, g_chat == CS_RUNNING || g_chat == CS_STARTING );
	SetText( S_NHEAD, m.header ); SetText( S_NDIAG, m.diag ); std::vector<std::string> k;
	k.clear(); for ( size_t i = 0; i < m.members.size(); i++ ) k.push_back( std::to_string( i ) ); LvFill( L_NMEMBERS, m.members, k, g_keysNMem );
	k.clear(); for ( size_t i = 0; i < m.rooms.size(); i++ ) k.push_back( std::to_string( i ) ); LvFill( L_NROOMS, m.rooms, k, g_keysNRoom );
	k.clear(); for ( size_t i = 0; i < m.requests.size(); i++ ) k.push_back( std::to_string( i ) ); LvFill( L_NREQS, m.requests, k, g_keysNReq );
}
static void VlanSetView( int v ) {
	g_vview = v; static const int conn[] = { LB_VADAPT, L_VADAPT, B_VREFRESH, K_VOTHER, LB_VIP, E_VIP, LB_VPORT, E_VPORT, B_VTEST, B_VCONNECT, B_VHOST, LB_VINV, E_VINVITE, LB_VPW, E_VPW, K_VAUTO, S_VVERDICT, L_VDIAG, LB_VNETS, L_VNETS, B_VNETUSE, B_VNETSAVE, B_VNETREMOVE, LB_VPEERS, L_VPEERS, S_VHINT };
	static const int net[] = { S_NHEAD, LB_NMEM, L_NMEMBERS, LB_NROOMS, L_NROOMS, LB_NREQ, L_NREQS, S_NDIAG, B_NOPEN };
	for ( int id : conn ) Show( id, v == 0 ); for ( int id : net ) Show( id, v == 1 ); Enable( B_VVCONN, v != 0 ); Enable( B_VVNET, v != 1 ); if ( v == 1 ) NetViewRefresh();
}
static void NetOpen() {   // the chat shows its Network window; the event carries no data and changes nothing
	if ( g_chat != CS_RUNNING ) { if ( g_chat == CS_NONE || g_chat == CS_FAILED ) { g_chat = CS_NONE; ChatStart(); } Banner( "The chat is starting. Press the button again in a moment." ); return; }
	HANDLE e = OpenEventW( EVENT_MODIFY_STATE, FALSE, L"Local\\GameLinkChatShowNetwork" ); if ( !e ) { Banner( "This chat version cannot be asked to open its Network window. Open the Chat tab and use the Network button at the bottom." ); return; } SetEvent( e ); CloseHandle( e );
}
static void SelectTab( int i );
static void ChatOpenStandalone() {
	if ( g_chat == CS_RUNNING || g_chat == CS_STARTING ) { TabCtrl_SetCurSel( g_tabCtl, 5 ); SelectTab( 5 ); return; }   // already open: show it, do not warn
	std::wstring exe = ChatExe(); if ( !ChatExeExists() ) { Banner( "Chat is not installed (chat\\gamelink-chat.exe is missing)." ); return; }
	STARTUPINFOW si{ sizeof si }; PROCESS_INFORMATION pi{}; std::wstring cmd = L"\"" + exe + L"\"", dir = exe.substr( 0, LastPathSeparator( exe ) );
	if ( CreateProcessW( exe.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi ) ) { CloseHandle( pi.hThread ); CloseHandle( pi.hProcess ); } else Banner( "Chat could not be started." );
}
static void SelectTab( int i ) { g_tab = i; Layout(); if ( i == 1 ) LoadFriends(); if ( i == 2 ) LoadLan(); if ( i == 0 ) PollStatus(); if ( i == 6 ) { VlanRefresh(); if ( g_vview == 1 ) NetViewRefresh(); } if ( i == 5 ) { if ( g_chat == CS_NONE ) ChatStart(); ChatSetUi(); ChatFocus(); } }

static UINT g_msgShowChat = 0;   // another program instance (a second chat) asks for the chat tab to be shown
static LRESULT CALLBACK MainProc( HWND h, UINT m, WPARAM w, LPARAM l ) {
	if ( g_msgShowChat && m == g_msgShowChat ) { if ( IsIconic( h ) ) ShowWindow( h, SW_RESTORE ); SetForegroundWindow( h ); TabCtrl_SetCurSel( g_tabCtl, 5 ); SelectTab( 5 ); return 0; }
	switch ( m ) {
	case WM_SIZE: if ( g_tabCtl ) Layout(); return 0;
	case WM_GETMINMAXINFO: { auto *mi = (MINMAXINFO *)l; mi->ptMinTrackSize.x = Sc( 760 ); mi->ptMinTrackSize.y = Sc( 560 ); return 0; }
	case WM_COMMAND: OnCommand( LOWORD( w ), HIWORD( w ) ); return 0;
	case WM_NOTIFY: { auto *nh = (NMHDR *)l; if ( nh->idFrom == ID_TAB && nh->code == TCN_SELCHANGE ) SelectTab( TabCtrl_GetCurSel( g_tabCtl ) );
		if ( nh->code == NM_DBLCLK && nh->idFrom == L_LAN ) OnCommand( B_LANJOIN, 0 ); if ( nh->code == NM_DBLCLK && nh->idFrom == L_FRIENDS ) OnCommand( B_FRIENDJOIN, 0 ); if ( nh->code == NM_DBLCLK && nh->idFrom == L_VPEERS ) VlanUsePeer(); if ( nh->code == NM_DBLCLK && nh->idFrom == L_VNETS ) VlanUseNetwork(); return 0; }
	case WM_TIMER: { if ( w == 2 ) { ChatPoll(); return 0; } PollStatus(); g_tick++; if ( g_tab == 1 && g_tick % 5 == 0 ) LoadFriends(); if ( g_tab == 2 && g_tick % 3 == 0 ) LoadLan(); if ( g_tab == 6 && g_tick % 5 == 0 ) VlanRefresh(); if ( g_tab == 6 && g_vview == 1 && g_tick % 2 == 0 ) NetViewRefresh(); if ( g_tick % 10 == 3 ) VlanAutoRejoin(); return 0; }
	case WM_RESULT: { auto *r = (Result *)l; if ( r->cb ) r->cb( r->j ); delete r; return 0; }
	case WM_APP + 2: { auto *fn = (std::function<void()> *)l; ( *fn )(); delete fn; return 0; }
	case WM_CTLCOLORSTATIC: {
		HWND c = (HWND)l; if ( c == g_banner ) { bool info = GetWindowLongPtrW( c, GWLP_USERDATA ) == 1; SetTextColor( (HDC)w, RGB( 255, 255, 255 ) ); SetBkColor( (HDC)w, info ? RGB( 31, 90, 160 ) : RGB( 170, 40, 55 ) ); static HBRUSH bi = CreateSolidBrush( RGB( 31, 90, 160 ) ), be = CreateSolidBrush( RGB( 170, 40, 55 ) ); return (LRESULT)( info ? bi : be ); }
		int id = GetDlgCtrlID( c ); if ( id == S_JOINMSG ) { bool bad = false; JoinMessage( g_status.str( "joinState" ), bad ); SetTextColor( (HDC)w, bad ? RGB( 190, 30, 45 ) : RGB( 25, 90, 170 ) ); }
		SetBkMode( (HDC)w, TRANSPARENT ); return (LRESULT)GetSysColorBrush( COLOR_BTNFACE ); }
	case WM_DPICHANGED: { g_dpi = HIWORD( w ); auto *r = (RECT *)l; SetWindowPos( h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER ); return 0; }
	case WM_CLOSE: DestroyWindow( h ); return 0;
	case WM_DESTROY: KillTimer( h, 1 ); ChatStop(); CloseGame(); g_hwnd = nullptr; PostQuitMessage( 0 ); return 0;
	}
	return DefWindowProcW( h, m, w, l );
}

int WINAPI wWinMain( HINSTANCE inst, HINSTANCE, PWSTR, int show ) {
	HANDLE once = CreateMutexW( nullptr, TRUE, L"Local\\GameLinkGui" ); if ( GetLastError() == ERROR_ALREADY_EXISTS ) { if ( HWND other = FindWindowW( GL_WINDOW_CLASS, nullptr ) ) { ShowWindow( other, SW_RESTORE ); SetForegroundWindow( other ); } return 0; }   // one window
	INITCOMMONCONTROLSEX icc{ sizeof( icc ), ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES }; InitCommonControlsEx( &icc ); OleInitialize( nullptr );
	if ( HDC dc = GetDC( nullptr ) ) { g_dpi = GetDeviceCaps( dc, LOGPIXELSX ); ReleaseDC( nullptr, dc ); }
	NONCLIENTMETRICSW ncm{}; ncm.cbSize = sizeof( ncm ); SystemParametersInfoW( SPI_GETNONCLIENTMETRICS, sizeof( ncm ), &ncm, 0 ); g_font = CreateFontIndirectW( &ncm.lfMessageFont );
	LoadSettings();
	WNDCLASSW pc{}; pc.lpfnWndProc = PageProc; pc.hInstance = inst; pc.lpszClassName = L"GameLinkPage"; pc.hbrBackground = GetSysColorBrush( COLOR_BTNFACE ); pc.hCursor = LoadCursorW( nullptr, IDC_ARROW ); RegisterClassW( &pc );
	WNDCLASSW wc{}; wc.lpfnWndProc = MainProc; wc.hInstance = inst; wc.lpszClassName = GL_WINDOW_CLASS; wc.hbrBackground = GetSysColorBrush( COLOR_BTNFACE ); wc.hCursor = LoadCursorW( nullptr, IDC_ARROW ); wc.hIcon = LoadIconW( inst, MAKEINTRESOURCEW( 1 ) ); RegisterClassW( &wc );
	g_msgShowChat = RegisterWindowMessageW( L"GameLink.ShowChat" );
	g_hwnd = CreateWindowExW( 0, GL_WINDOW_CLASS, L"GameLink", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, Sc( 1040 ), Sc( 780 ), nullptr, nullptr, inst, nullptr );
	g_banner = CreateWindowExW( 0, L"STATIC", L"", WS_CHILD | SS_CENTERIMAGE | SS_CENTER, 0, 0, 10, 10, g_hwnd, (HMENU)(INT_PTR)ID_BANNER, inst, nullptr );
	g_tabCtl = CreateWindowExW( 0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP, 0, 0, 10, 10, g_hwnd, (HMENU)(INT_PTR)ID_TAB, inst, nullptr );
	g_status_bar = CreateWindowExW( 0, STATUSCLASSNAMEW, L"", WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0, 0, g_hwnd, (HMENU)(INT_PTR)ID_STATUSBAR, inst, nullptr );
	int parts[2] = { 220, -1 }; SendMessageW( g_status_bar, SB_SETPARTS, 2, (LPARAM)parts ); SendMessageW( g_status_bar, SB_SETTEXTW, 0, (LPARAM)L"Connecting…" ); SendMessageW( g_status_bar, SB_SETTEXTW, 1 | 0, (LPARAM)W( std::string( "GameLink " ) + GL_VERSION_STRING ).c_str() );
	const wchar_t *tabs[7] = { L"Play", L"Friends", L"Local network", L"Connection test", L"Settings", L"Chat", L"External VLAN" };
	for ( int i = 0; i < 7; i++ ) { TCITEMW it{}; it.mask = TCIF_TEXT; it.pszText = const_cast<wchar_t *>( tabs[i] ); SendMessageW( g_tabCtl, TCM_INSERTITEMW, i, (LPARAM)&it ); g_page[i] = CreateWindowExW( WS_EX_CONTROLPARENT, L"GameLinkPage", L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 10, 10, g_hwnd, (HMENU)(INT_PTR)( ID_PAGE_PLAY + i ), inst, nullptr ); }
	SendMessageW( g_tabCtl, WM_SETFONT, (WPARAM)g_font, TRUE ); SendMessageW( g_status_bar, WM_SETFONT, (WPARAM)g_font, TRUE ); SendMessageW( g_banner, WM_SETFONT, (WPARAM)g_font, TRUE );
	BuildControls(); LoadSettingsIntoControls(); SelectTab( 0 );
	ShowWindow( g_hwnd, show ); UpdateWindow( g_hwnd ); SetTimer( g_hwnd, 1, 1000, nullptr );
	Call( Req( "identity" ).done(), []( const Json &j ) { if ( Ok( j ) ) { g_myKey = j.str( "key" ); SetText( E_MYKEY, g_myKey ); } } ); LoadGames(); PollStatus(); if ( g_set.presence ) SendPresence();
#ifdef GL_UI_TEST
	StartScenarios();   // tests/ui_scenarios.inc: drives this very window from a second thread, then exits with the result
#endif
	MSG msg; while ( GetMessageW( &msg, nullptr, 0, 0 ) > 0 ) { if ( g_hwnd && IsDialogMessageW( g_page[g_tab], &msg ) ) continue; TranslateMessage( &msg ); DispatchMessageW( &msg ); }
	if ( once ) CloseHandle( once ); return 0;
}

#ifdef GL_UI_TEST
#include "tests/ui_scenarios.inc"
#endif

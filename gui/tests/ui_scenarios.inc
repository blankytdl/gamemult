// UI scenarios: compiled only into the test build (GL_UI_TEST). A second thread drives the real window with Win32 messages
// (clicks, typing, list selection) against tests/fake_service.exe and checks what the user would see. Exit code = failures.
#include <cstdio>
static int t_fail = 0, t_checks = 0;
#define EXPECT( c, ... ) do { t_checks++; if ( !( c ) ) { t_fail++; fprintf( stderr, "  FAIL line %d: %s  ", __LINE__, #c ); fprintf( stderr, " " __VA_ARGS__ ); fprintf( stderr, "\n" ); } } while ( 0 )
static void Section( const char *n ) { fprintf( stderr, "%s\n", n ); fflush( stderr ); }

struct FindCtx { int id; HWND r; };
static HWND F( int id ) { FindCtx c{ id, nullptr }; EnumChildWindows( g_hwnd, []( HWND h, LPARAM l ) -> BOOL { auto *c = (FindCtx *)l; if ( GetDlgCtrlID( h ) == c->id ) { c->r = h; return FALSE; } return TRUE; }, (LPARAM)&c ); return c.r; }
static std::string TxtOf( HWND h ) { int n = (int)SendMessageW( h, WM_GETTEXTLENGTH, 0, 0 ); std::wstring w( n + 1, 0 ); SendMessageW( h, WM_GETTEXT, n + 1, (LPARAM)&w[0] ); w.resize( n ); return U( w ); }
static std::string T( int id ) { return TxtOf( F( id ) ); }
static bool Vis( int id ) { HWND h = F( id ); return h && IsWindowVisible( h ); }
static bool Ena( int id ) { return IsWindowEnabled( F( id ) ) != 0; }
static bool g_trace = getenv( "GL_UI_TRACE" ) != nullptr;
static void Click( int id ) { if ( g_trace ) { fprintf( stderr, "    click %d\n", id ); fflush( stderr ); } SendMessageW( F( id ), BM_CLICK, 0, 0 ); }
static void Type( int id, const std::string &s ) { SendMessageW( F( id ), WM_SETTEXT, 0, (LPARAM)W( s ).c_str() ); }
static void Tick( int id, bool v ) { SendMessageW( F( id ), BM_SETCHECK, v ? BST_CHECKED : BST_UNCHECKED, 0 ); }
static void Pick( int id, int idx ) { HWND h = F( id ); SendMessageW( h, CB_SETCURSEL, idx, 0 ); SendMessageW( GetParent( h ), WM_COMMAND, MAKEWPARAM( id, CBN_SELCHANGE ), (LPARAM)h ); }
static int Rows( int id ) { return (int)SendMessageW( F( id ), LVM_GETITEMCOUNT, 0, 0 ); }
static std::string Cell( int id, int r, int c ) { wchar_t b[512] = {}; LVITEMW it{}; it.iSubItem = c; it.pszText = b; it.cchTextMax = 512; SendMessageW( F( id ), LVM_GETITEMTEXTW, r, (LPARAM)&it ); return U( b ); }
static void SelRow( int id, int r ) { if ( g_trace ) { fprintf( stderr, "    sel %d %d\n", id, r ); fflush( stderr ); } LVITEMW s{}; s.stateMask = s.state = LVIS_SELECTED | LVIS_FOCUSED; SendMessageW( F( id ), LVM_SETITEMSTATE, r, (LPARAM)&s ); }
static void GoTab( int i ) { TabCtrl_SetCurSel( g_tabCtl, i ); NMHDR nh{ g_tabCtl, (UINT_PTR)ID_TAB, TCN_SELCHANGE }; SendMessageW( g_hwnd, WM_NOTIFY, ID_TAB, (LPARAM)&nh ); }
static bool Until( const std::function<bool()> &f, int ms = 6000 ) { for ( int t = 0; t < ms; t += 50 ) { if ( f() ) return true; Sleep( 50 ); } return f(); }

// A screenshot of the whole window as a BMP (env GL_SHOT_DIR names the folder; without it nothing is written): to see what a state really looks like.
static void Shot( const char *name ) {
	wchar_t d[MAX_PATH]; if ( !GetEnvironmentVariableW( L"GL_SHOT_DIR", d, MAX_PATH ) ) return; RECT rc; GetWindowRect( g_hwnd, &rc ); int w = rc.right - rc.left, h = rc.bottom - rc.top; HDC sdc = GetDC( nullptr ); HDC mdc = CreateCompatibleDC( sdc ); HBITMAP bmp = CreateCompatibleBitmap( sdc, w, h ); HGDIOBJ old = SelectObject( mdc, bmp );
	SetForegroundWindow( g_hwnd ); RedrawWindow( g_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW ); Sleep( 400 ); BitBlt( mdc, 0, 0, w, h, sdc, rc.left, rc.top, SRCCOPY | CAPTUREBLT ); BITMAPINFOHEADER bi{}; bi.biSize = sizeof bi; bi.biWidth = w; bi.biHeight = -h; bi.biPlanes = 1; bi.biBitCount = 32; bi.biCompression = BI_RGB; std::vector<char> px( (size_t)w * h * 4 ); GetDIBits( mdc, bmp, 0, h, px.data(), (BITMAPINFO *)&bi, DIB_RGB_COLORS );
	std::wstring path = std::wstring( d ) + L"\\" + std::wstring( name, name + strlen( name ) ) + L".bmp"; if ( FILE *f = _wfopen( path.c_str(), L"wb" ) ) { BITMAPFILEHEADER fh{}; fh.bfType = 0x4D42; fh.bfOffBits = sizeof fh + sizeof bi; fh.bfSize = (DWORD)( fh.bfOffBits + px.size() ); bi.biHeight = -h; fwrite( &fh, sizeof fh, 1, f ); fwrite( &bi, sizeof bi, 1, f ); fwrite( px.data(), 1, px.size(), f ); fclose( f ); }
	SelectObject( mdc, old ); DeleteObject( bmp ); DeleteDC( mdc ); ReleaseDC( nullptr, sdc );
}
static std::string Svc( const std::string &req ) { return PipeCall( req ); }
static void SetStatus( const std::string &fields ) {   // replace the fake service's status answer
	Svc( Req( "_state" ).str( "json", "{\"ok\":true," + fields + "}" ).done() );
}
static std::vector<std::string> Calls() { Json j; ParseJson( Svc( "{\"cmd\":\"_calls\"}" ), j ); std::vector<std::string> v; if ( auto *a = j.get( "calls" ) ) for ( auto &e : a->a ) v.push_back( e.s ); return v; }
static int CountCalls( const std::string &needle ) { int n = 0; for ( auto &c : Calls() ) if ( c.find( needle ) != std::string::npos ) n++; return n; }
static std::string ClipText() { std::string r; if ( OpenClipboard( nullptr ) ) { if ( HANDLE h = GetClipboardData( CF_UNICODETEXT ) ) r = U( (const wchar_t *)GlobalLock( h ) ), GlobalUnlock( h ); CloseClipboard(); } return r; }
static std::string BannerText() { return IsWindowVisible( g_banner ) ? TxtOf( g_banner ) : ""; }
static const std::string KEY( char c ) { return std::string( 64, c ); }
static std::string Idle() { return "\"state\":\"idle\",\"vip\":\"\",\"adapter\":\"none\",\"adapterError\":\"\",\"joinState\":\"\",\"peers\":0,\"drops\":{},\"relayMode\":\"udp\",\"peerList\":[],\"pending\":[],\"game\":null"; }

static std::string Dump() { char b[400]; snprintf( b, sizeof( b ), "tab=%d state=%s up=%d page_vis=%d game=%d host=%d peers=%d leave=%d banner='%s'", g_tab, g_status.str( "state" ).c_str(), g_svcUp, IsWindowVisible( g_page[0] ), Vis( C_GAME ), Vis( B_HOST ), Vis( L_PEERS ), Vis( B_LEAVE ), TxtOf( g_banner ).c_str() ); return b; }
static void Auto( bool v ) { if ( ( SendMessageW( F( K_AUTOPLAY ), BM_GETCHECK, 0, 0 ) == BST_CHECKED ) != v ) Click( K_AUTOPLAY ); }   // through the real checkbox command, so the setting follows
static void ToIdle() { Svc( "{\"cmd\":\"_reset\"}" ); Until( [] { return Vis( B_HOST ) && !Vis( L_PEERS ); } ); }   // fake service idle AND the window showing the setup view
static void Scenarios() {
	Svc( "{\"cmd\":\"_reset\"}" ); Sleep( 1500 );   // a fresh slate even if a previous fake service is still around
	EXPECT( Until( [] { return IsWindowVisible( g_hwnd ) && g_svcUp && g_games.size() == 3; }, 20000 ), "window not ready: visible=%d svcUp=%d games=%zu", IsWindowVisible( g_hwnd ), g_svcUp, g_games.size() );
	Section( "start-up and the Play page (idle)" );
	EXPECT( Until( [] { return T( ID_STATUSBAR ) .find( "" ) != std::string::npos && SendMessageW( F( C_GAME ), CB_GETCOUNT, 0, 0 ) == 4; } ), "game list not filled" );
	EXPECT( Vis( C_GAME ) && Vis( B_HOST ) && Vis( B_JOIN ) && Vis( E_INVITE ), "setup controls must be visible when idle: %s", Dump().c_str() );
	EXPECT( !Vis( L_PEERS ) && !Vis( B_LEAVE ) && !Vis( B_COPYINVITE ) && !Vis( E_LOG ) && !Vis( S_SESSION ), "session controls must be hidden when idle" );
	EXPECT( T( E_MYKEY ) == KEY( 'a' ) || Until( [] { return T( E_MYKEY ) == KEY( 'a' ); } ), "player key" );
	EXPECT( T( S_GAMEINFO ).find( "only connects you" ) != std::string::npos );
	EXPECT( !Vis( ID_BANNER ) || BannerText().empty(), "no banner while all is well" );

	Section( "game picker: categories, blocked games, explanations" );
	Pick( C_GAME, 2 ); EXPECT( T( S_GAMEINFO ).find( "Classic LAN game" ) != std::string::npos && T( S_GAMEINFO ).find( "host IP" ) != std::string::npos, "%s", T( S_GAMEINFO ).c_str() );
	Pick( C_GAME, 3 ); EXPECT( T( S_GAMEINFO ).find( "EasyAntiCheat" ) != std::string::npos && !Ena( B_HOST ) && !Ena( B_JOIN ), "blocked game must disable Host and Join" );
	Pick( C_GAME, 1 ); EXPECT( T( S_GAMEINFO ).find( "Steam networking replacement" ) != std::string::npos && Ena( B_HOST ) && Ena( B_JOIN ) );

	Section( "hosting" );
	Type( E_HOSTPW, "hunter2" ); Tick( K_APPROVAL, true ); Click( B_HOST );
	EXPECT( Until( [] { return Vis( S_SESSION ) && T( E_MYINVITE ) == "GL1-ABCDEF-GHIJKL"; } ), "session view with the invite must appear: session=%d invite='%s'", Vis( S_SESSION ), T( E_MYINVITE ).c_str() );
	auto calls = Calls(); std::string host; for ( auto &c : calls ) if ( c.find( "\"cmd\":\"host\"" ) != std::string::npos ) host = c;
	EXPECT( host.find( "\"servers\":[\"relay.example.ir:8443\"]" ) != std::string::npos && host.find( "\"password\":\"hunter2\"" ) != std::string::npos && host.find( "\"approval\":true" ) != std::string::npos && host.find( "\"lan\":false" ) != std::string::npos, "%s", host.c_str() );
	EXPECT( host.find( "\"game\":\"C:\\\\Games\\\\Spacewar\"" ) != std::string::npos && host.find( "\"gameName\":\"Spacewar\"" ) != std::string::npos && host.find( "\"name\":\"Alice\"" ) != std::string::npos && host.find( "\"tcpRelay\":\"auto\"" ) != std::string::npos, "%s", host.c_str() );
	EXPECT( !Vis( B_HOST ) && !Vis( E_INVITE ) && Vis( L_PEERS ) && Vis( B_LEAVE ) && Vis( B_KICK ) && Vis( B_BAN ), "setup hidden, session shown, kick/ban visible for the host" );
	EXPECT( T( S_SESSION ).find( "You are hosting" ) != std::string::npos && T( S_SESSION ).find( "10.77.0.1" ) != std::string::npos && T( S_SESSION ).find( "UDP" ) != std::string::npos, "%s", T( S_SESSION ).c_str() );
	Click( B_COPYINVITE ); EXPECT( ClipText() == "GL1-ABCDEF-GHIJKL", "clipboard='%s'", ClipText().c_str() );

	Section( "members, waiting players, kick/ban" );
	SetStatus( "\"state\":\"hosting\",\"vip\":\"10.77.0.1\",\"adapter\":\"up\",\"adapterError\":\"\",\"joinState\":\"\",\"peers\":2,\"drops\":{},\"relayMode\":\"tls-tunnel\",\"peerList\":[{\"key\":\"" + KEY( 'c' ) + "\",\"ip\":\"10.77.0.2\",\"pingMs\":23,\"relayed\":false,\"quality\":1},{\"key\":\"" + KEY( 'd' ) + "\",\"ip\":\"10.77.0.3\",\"pingMs\":140,\"relayed\":true,\"quality\":0.8}],\"pending\":[\"" + KEY( 'b' ) + "\"],\"game\":{\"dir\":\"C:\\\\Games\\\\Spacewar\",\"swapped\":true,\"firewall\":true}" );
	EXPECT( Until( [] { return Rows( L_PEERS ) == 2 && Rows( L_PENDING ) == 1; } ), "peers=%d pending=%d", Rows( L_PEERS ), Rows( L_PENDING ) );
	EXPECT( Cell( L_PEERS, 0, 1 ) == "10.77.0.2" && Cell( L_PEERS, 0, 2 ) == "23 ms" && Cell( L_PEERS, 0, 3 ) == "direct" && Cell( L_PEERS, 1, 3 ) == "relay", "%s %s %s", Cell( L_PEERS, 0, 1 ).c_str(), Cell( L_PEERS, 0, 2 ).c_str(), Cell( L_PEERS, 0, 3 ).c_str() );
	EXPECT( T( S_SESSION ).find( "TCP relay" ) != std::string::npos && T( S_SESSION ).find( "Steam replacement active" ) != std::string::npos && T( S_SESSION ).find( "firewall rule added" ) != std::string::npos, "%s", T( S_SESSION ).c_str() );
	Click( B_APPROVE ); EXPECT( Until( [] { return BannerText().find( "Select a waiting player" ) != std::string::npos; } ), "approve without selection must explain" );
	SelRow( L_PENDING, 0 ); Click( B_APPROVE ); EXPECT( Until( [] { return CountCalls( "\"cmd\":\"approve\",\"key\":\"" + KEY( 'b' ) + "\"" ) == 1; } ), "approve call" );
	Click( B_DENY ); EXPECT( Until( [] { return CountCalls( "\"cmd\":\"deny\",\"key\":\"" + KEY( 'b' ) + "\"" ) == 1; } ), "deny call" );
	SelRow( L_PEERS, 0 ); Click( B_KICK ); EXPECT( Until( [] { return CountCalls( "\"cmd\":\"kick\",\"key\":\"" + KEY( 'c' ) + "\",\"ban\":false" ) == 1; } ), "kick call" );
	SelRow( L_PEERS, 1 ); Click( B_BAN ); EXPECT( Until( [] { return CountCalls( "\"cmd\":\"kick\",\"key\":\"" + KEY( 'd' ) + "\",\"ban\":true" ) == 1; } ), "ban call" );
	Click( B_LEAVE ); EXPECT( Until( [] { return Vis( B_HOST ) && !Vis( L_PEERS ); } ), "leave returns to the setup view" ); EXPECT( CountCalls( "\"cmd\":\"leave\"" ) == 1 );

	Section( "joining: waiting and denial messages, no kick for joiners" );
	Type( E_INVITE, "  GL1-XYZ  " ); Type( E_JOINPW, "pw" ); Click( B_JOIN );
	EXPECT( Until( [] { return Vis( S_SESSION ) && Vis( S_JOINMSG ) && T( S_JOINMSG ).find( "Waiting for the host" ) != std::string::npos; } ), "waiting message: '%s'", T( S_JOINMSG ).c_str() );
	{ std::string join; for ( auto &c : Calls() ) if ( c.find( "\"cmd\":\"join\"" ) != std::string::npos ) join = c; EXPECT( join.find( "\"invite\":\"GL1-XYZ\"" ) != std::string::npos && join.find( "\"password\":\"pw\"" ) != std::string::npos, "%s", join.c_str() ); }
	EXPECT( !Vis( B_KICK ) && !Vis( B_BAN ), "a joiner cannot kick" );
	struct { const char *state, *text; } denials[] = { { "denied:wrong-password", "Wrong password" }, { "denied:declined", "declined" }, { "denied:banned", "removed" }, { "denied:timeout", "did not answer" }, { "denied:full", "full" } };
	for ( auto &d : denials ) { SetStatus( "\"state\":\"joined\",\"vip\":\"\",\"adapter\":\"none\",\"adapterError\":\"\",\"joinState\":\"" + std::string( d.state ) + "\",\"peers\":0,\"drops\":{},\"relayMode\":\"udp\",\"peerList\":[],\"pending\":[],\"game\":null" ); EXPECT( Until( [&] { return T( S_JOINMSG ).find( d.text ) != std::string::npos; } ), "%s -> '%s'", d.state, T( S_JOINMSG ).c_str() ); }
	SetStatus( "\"state\":\"hosting\",\"vip\":\"10.77.0.1\",\"adapter\":\"error\",\"adapterError\":\"Wintun driver missing\",\"joinState\":\"\",\"peers\":0,\"drops\":{},\"relayMode\":\"udp\",\"peerList\":[],\"pending\":[],\"game\":null" );
	EXPECT( Until( [] { return T( S_SESSION ).find( "Wintun driver missing" ) != std::string::npos; } ), "adapter problem must be explained" );
	Svc( "{\"cmd\":\"leave\"}" ); EXPECT( Until( [] { return Vis( B_HOST ); } ) );
	Click( B_HOST ); Svc( "{\"cmd\":\"leave\"}" ); Until( [] { return Vis( B_HOST ); } );   // keep the fake service idle for the next sections
	Type( E_INVITE, "" ); Click( B_JOIN ); EXPECT( Until( [] { return BannerText().find( "Paste an invite" ) != std::string::npos; } ), "empty invite is refused locally" );

	Section( "friends" );
	Svc( Req( "_friends" ).str( "json", "{\"friends\":[{\"Key\":\"" + KEY( 'b' ) + "\",\"Name\":\"Bob\",\"Status\":\"ingame\",\"Game\":\"Generals\",\"Invite\":\"GL1-BOBS\",\"Online\":true},{\"Key\":\"" + KEY( 'e' ) + "\",\"Name\":\"Eve\",\"Status\":\"offline\",\"Game\":\"\",\"Invite\":\"\",\"Online\":false}],\"incoming\":[{\"key\":\"" + KEY( 'c' ) + "\",\"name\":\"Carol\"}],\"outgoing\":[\"" + KEY( 'f' ) + "\"]}" ).done() );
	GoTab( 1 ); EXPECT( Until( [] { return Rows( L_FRIENDS ) == 2 && Rows( L_REQUESTS ) == 1; } ), "friends=%d requests=%d", Rows( L_FRIENDS ), Rows( L_REQUESTS ) );
	EXPECT( Cell( L_FRIENDS, 0, 0 ) == "Bob" && Cell( L_FRIENDS, 0, 1 ) == "in game" && Cell( L_FRIENDS, 0, 2 ) == "Generals" && Cell( L_FRIENDS, 1, 1 ) == "offline" && Cell( L_REQUESTS, 0, 0 ) == "Carol", "%s/%s/%s", Cell( L_FRIENDS, 0, 0 ).c_str(), Cell( L_FRIENDS, 0, 1 ).c_str(), Cell( L_FRIENDS, 0, 2 ).c_str() );
	EXPECT( T( E_MYKEY ) == KEY( 'a' ) );
	SelRow( L_REQUESTS, 0 ); Click( B_ACCEPT ); EXPECT( Until( [] { return CountCalls( "\"cmd\":\"friend_add\",\"key\":\"" + KEY( 'c' ) + "\"" ) == 1; } ), "accept = friend_add" );
	SelRow( L_REQUESTS, 0 ); Click( B_DECLINE ); EXPECT( Until( [] { return CountCalls( "\"cmd\":\"friend_remove\",\"key\":\"" + KEY( 'c' ) + "\"" ) == 1; } ), "decline = friend_remove" );
	Tick( K_ONLINE, true ); Click( K_ONLINE ); /* BM_CLICK toggles: net effect below */
	{ bool on = SendMessageW( F( K_ONLINE ), BM_GETCHECK, 0, 0 ) == BST_CHECKED; EXPECT( Until( [&] { return CountCalls( "\"cmd\":\"presence\"" ) >= 1; } ), "presence call (checked=%d)", on ); EXPECT( g_set.presence == on, "setting follows the checkbox" ); }
	Type( E_FRIENDKEY, KEY( '9' ) ); Click( B_ADDFRIEND ); EXPECT( Until( [] { return CountCalls( "\"cmd\":\"friend_add\",\"key\":\"" + KEY( '9' ) + "\",\"server\":\"relay.example.ir:8443\"" ) == 1; } ), "add friend call" );
	Click( B_FRIENDJOIN ); EXPECT( Until( [] { return BannerText().find( "not hosting" ) != std::string::npos; } ), "no selection must explain" );
	SelRow( L_FRIENDS, 1 ); Click( B_FRIENDJOIN ); EXPECT( Until( [] { return BannerText().find( "not hosting" ) != std::string::npos; } ), "offline friend has no session" );
	SelRow( L_FRIENDS, 0 ); Click( B_FRIENDJOIN ); EXPECT( g_tab == 0 && T( E_INVITE ) == "GL1-BOBS", "joining a friend opens Play with the invite (tab=%d, invite='%s')", g_tab, T( E_INVITE ).c_str() );

	Section( "local network" );
	Svc( Req( "_lan" ).str( "json", "[{\"host\":\"" + KEY( 'd' ) + "\",\"from\":\"192.168.1.20\",\"ageMs\":100,\"game\":\"Generals\",\"name\":\"Dan\",\"invite\":\"GL1-LAN\",\"password\":true,\"approval\":true}]" ).done() );
	GoTab( 2 ); EXPECT( Until( [] { return Rows( L_LAN ) == 1; } ), "lan rows=%d", Rows( L_LAN ) );
	EXPECT( Cell( L_LAN, 0, 0 ) == "Generals" && Cell( L_LAN, 0, 1 ) == "Dan" && Cell( L_LAN, 0, 2 ) == "192.168.1.20" && Cell( L_LAN, 0, 3 ).find( "password" ) != std::string::npos && Cell( L_LAN, 0, 3 ).find( "needs approval" ) != std::string::npos );
	SelRow( L_LAN, 0 ); Click( B_LANJOIN ); EXPECT( g_tab == 0 && T( E_INVITE ) == "GL1-LAN", "invite='%s'", T( E_INVITE ).c_str() );

	Section( "connection test" );
	GoTab( 3 ); Click( B_RUNDIAG ); EXPECT( Until( [] { return Rows( L_DIAG ) == 2; } ), "diag rows=%d", Rows( L_DIAG ) );
	EXPECT( Cell( L_DIAG, 0, 1 ) == "40 / 55 / 80 ms" && Cell( L_DIAG, 0, 2 ) == "9 ms" && Cell( L_DIAG, 0, 3 ) == "0%" && Cell( L_DIAG, 0, 4 ) == "Good" && Cell( L_DIAG, 1, 4 ) == "Unreachable", "%s | %s", Cell( L_DIAG, 0, 1 ).c_str(), Cell( L_DIAG, 0, 4 ).c_str() );

	Section( "settings" );
	GoTab( 4 ); EXPECT( T( E_SERVERS ).find( "relay.example.ir:8443" ) != std::string::npos && T( E_NAME ) == "Alice" );
	Type( E_SERVERS, "no-port-here" ); Click( B_SAVESET ); EXPECT( BannerText().find( "host:port" ) != std::string::npos, "invalid server must be refused: '%s'", BannerText().c_str() ); EXPECT( g_set.servers.size() == 1 && g_set.servers[0] == "relay.example.ir:8443", "settings must not change on an invalid save" );
	Type( E_SERVERS, " a.example:1 \r\n\r\n b.example:2 " ); Type( E_NAME, " Zed " ); SendMessageW( F( C_TCPRELAY ), CB_SETCURSEL, 1, 0 ); Click( B_SAVESET );
	EXPECT( BannerText() == "Saved." && g_set.servers.size() == 2 && g_set.servers[1] == "b.example:2" && g_set.name == "Zed" && g_set.tcpRelay == "always", "banner='%s'", BannerText().c_str() );
	{ Settings keep = g_set; Settings loaded; std::swap( loaded, g_set ); LoadSettings(); EXPECT( g_set.servers == keep.servers && g_set.name == "Zed" && g_set.tcpRelay == "always", "settings must survive a restart" ); g_set = keep; }
	Type( E_NAME, std::string( 40, 'x' ) ); Click( B_SAVESET ); EXPECT( BannerText().find( "32 characters" ) != std::string::npos );
	EXPECT( !Ena( B_CHECKUPD ) && T( S_VERSION ).find( "not configured" ) != std::string::npos, "updates are disabled without a pinned key" );
	GoTab( 0 ); Type( E_INVITE, "GL1-Q" ); Click( B_JOIN ); EXPECT( Until( [] { return CountCalls( "\"tcpRelay\":\"always\"" ) >= 1; } ), "saved relay mode is sent with join" );
	Section( "host on this PC (no server of your own) + warnings" );
	GoTab( 4 ); Type( E_NAME, "Zed" ); Type( E_SERVERS, "" ); Type( E_PUBHOST, "home.example.org" ); Click( B_SAVESET );
	EXPECT( g_set.servers.empty() && g_set.publicHost == "home.example.org", "settings: servers=%zu pub='%s' banner='%s'", g_set.servers.size(), g_set.publicHost.c_str(), BannerText().c_str() );
	EXPECT( SendMessageW( F( K_OWNSERVER ), BM_GETCHECK, 0, 0 ) == BST_CHECKED && !Ena( K_OWNSERVER ), "without servers, hosting on this PC is the only way and is shown as such" );
	Type( E_PUBHOST, "bad host/x" ); Click( B_SAVESET ); EXPECT( BannerText().find( "public address must be" ) != std::string::npos && g_set.publicHost == "home.example.org", "bad public address is refused: '%s'", BannerText().c_str() );
	GoTab( 0 ); Pick( C_GAME, 0 ); Auto( false ); ToIdle(); Click( B_HOST );
	EXPECT( Until( [] { return Vis( S_SESSION ) && T( E_MYINVITE ) == "GL1-ABCDEF-GHIJKL"; } ), "session view: '%s'", T( E_MYINVITE ).c_str() );
	{ std::string host; for ( auto &c : Calls() ) if ( c.find( "\"cmd\":\"host\"" ) != std::string::npos ) host = c;
	  EXPECT( host.find( "\"servers\"" ) == std::string::npos && host.find( "\"publicHost\":\"home.example.org\"" ) != std::string::npos, "no server list, typed public address sent: %s", host.c_str() ); }
	EXPECT( BannerText().find( "CGNAT" ) != std::string::npos, "the warning is shown right away: '%s'", BannerText().c_str() );
	EXPECT( Until( [] { return T( S_SESSION ).find( "built-in server" ) != std::string::npos && T( S_SESSION ).find( "! Your internet provider" ) != std::string::npos; } ), "session text lists the warning: %s", T( S_SESSION ).c_str() );
	Click( B_LEAVE ); EXPECT( Until( [] { return Vis( B_HOST ); } ), "back to setup" );
	GoTab( 4 ); Type( E_SERVERS, "a.example:1" ); Type( E_PUBHOST, "" ); Click( B_SAVESET );
	EXPECT( Ena( K_OWNSERVER ) && SendMessageW( F( K_OWNSERVER ), BM_GETCHECK, 0, 0 ) == BST_UNCHECKED, "with a server of your own, hosting on this PC is a choice (off by default)" );
	GoTab( 0 ); ToIdle(); Click( K_OWNSERVER ); Click( B_HOST ); EXPECT( Until( [] { return Vis( S_SESSION ); } ) );
	{ std::string host; for ( auto &c : Calls() ) if ( c.find( "\"cmd\":\"host\"" ) != std::string::npos ) host = c; EXPECT( host.find( "\"servers\"" ) == std::string::npos && host.find( "publicHost" ) == std::string::npos, "ticked: built-in again, empty public address not sent: %s", host.c_str() ); }
	Click( B_LEAVE ); EXPECT( Until( [] { return Vis( B_HOST ); } ) ); Click( K_OWNSERVER );

	Section( "play: the program to start, Change, and the Host/Join captions" );
	ToIdle(); Pick( C_GAME, 1 ); Auto( true ); Pick( C_GAME, 1 );   // Pick refreshes the captions
	EXPECT( T( S_LAUNCH ) == "Will start: C:\\Games\\Spacewar\\sw.exe" && T( B_HOST ) == "Host and play" && T( B_JOIN ) == "Join and play" && Ena( B_CHANGEEXE ), "launch row: '%s' / '%s'", T( S_LAUNCH ).c_str(), T( B_HOST ).c_str() );
	Pick( C_GAME, 3 ); EXPECT( !Ena( B_CHANGEEXE ) && !Ena( K_AUTOPLAY ) && T( B_HOST ) == "Host a session", "a blocked game cannot be started by GameLink" );
	Pick( C_GAME, 0 ); EXPECT( T( S_LAUNCH ).find( "Pick a game" ) != std::string::npos && T( B_HOST ) == "Host a session", "no game: nothing to start" );
	Pick( C_GAME, 1 ); Click( B_HOST );   // sw.exe does not exist: the session still starts, the player is told
	EXPECT( Until( [] { return Vis( S_SESSION ); } ) && Until( [] { return BannerText().find( "program was not found" ) != std::string::npos; } ), "missing program is explained: '%s'", BannerText().c_str() );
	Click( B_LEAVE ); EXPECT( Until( [] { return Vis( B_HOST ); } ) );
	{	// a program that exists (this test exe: a second copy exits at once because the window is single-instance)
		wchar_t self[MAX_PATH]; GetModuleFileNameW( nullptr, self, MAX_PATH ); std::string selfPath = U( self ); g_set.exes[g_games[0].id] = selfPath; Pick( C_GAME, 1 );
		EXPECT( T( S_LAUNCH ) == "Will start: " + selfPath, "the player's choice beats the guess: '%s'", T( S_LAUNCH ).c_str() );
		{ Settings keep = g_set; SaveSettings(); Settings loaded; std::swap( loaded, g_set ); LoadSettings(); EXPECT( g_set.exes[g_games[0].id] == selfPath && g_set.autoPlay, "the choice survives a restart" ); g_set = keep; }
		SetEnvironmentVariableW( L"GAMELINK_TEST_MINRUN_MS", L"60000" ); ToIdle(); int leavesBefore = CountCalls( "\"cmd\":\"leave\"" );
		Click( B_HOST ); EXPECT( Until( [] { return Vis( S_SESSION ); } ) );
		EXPECT( Until( [] { return BannerText().find( "kept your session open" ) != std::string::npos; }, 15000 ), "a game that closes at once does not end the session: '%s'", BannerText().c_str() );
		EXPECT( CountCalls( "\"cmd\":\"leave\"" ) == leavesBefore && Vis( B_LEAVE ), "still in the session" );
		Click( B_LEAVE ); EXPECT( Until( [] { return Vis( B_HOST ); } ) );
		SetEnvironmentVariableW( L"GAMELINK_TEST_MINRUN_MS", L"0" ); ToIdle(); leavesBefore = CountCalls( "\"cmd\":\"leave\"" );
		Click( B_HOST ); EXPECT( Until( [] { return Vis( S_SESSION ); } ) );
		EXPECT( Until( [&] { return CountCalls( "\"cmd\":\"leave\"" ) > leavesBefore; }, 15000 ), "when the game closes, GameLink sends leave" );
		EXPECT( Until( [] { return Vis( B_HOST ) && !Vis( L_PEERS ); } ), "and returns to the setup view" );
		EXPECT( Until( [] { return BannerText().find( "original game files were restored" ) != std::string::npos; } ), "with an explanation: '%s'", BannerText().c_str() );
		SetEnvironmentVariableW( L"GAMELINK_TEST_MINRUN_MS", nullptr );
	}
	Auto( false ); Pick( C_GAME, 1 ); EXPECT( T( B_HOST ) == "Host a session", "with the box unticked the captions are plain" );
	Auto( true ); Pick( C_GAME, 1 ); g_set.exes.clear(); Pick( C_GAME, 1 );
	Type( E_INVITE, "GL1-PLAY" ); ToIdle(); { std::string keepExe = g_games[0].exe; g_games[0].exe = ""; Pick( C_GAME, 1 ); EXPECT( T( S_LAUNCH ).find( "click Change" ) != std::string::npos, "unknown program is explained" ); Click( B_JOIN );
	  EXPECT( BannerText().find( "Click Change" ) != std::string::npos && CountCalls( "\"cmd\":\"join\"" ) == 0, "asking to start a game that has no program is refused before joining: '%s'", BannerText().c_str() ); g_games[0].exe = keepExe; }
	Auto( false );
	Section( "control ids are unique across all pages" );
	{ int ids[] = { S_CHATMSG, B_CHATRETRY, B_CHATSTANDALONE, L_LAN, B_LANJOIN, B_RUNDIAG, L_DIAG, E_SERVERS, E_NAME, C_TCPRELAY, B_SAVESET, S_VERSION, E_UPDURL, B_CHECKUPD, S_UPDMSG, B_APPLYUPD, E_PUBHOST, L_VADAPT, B_VREFRESH, K_VOTHER, E_VIP, E_VPORT, B_VTEST, B_VCONNECT, B_VHOST, E_VINVITE, E_VPW, K_VAUTO, S_VVERDICT, L_VDIAG, L_VNETS, B_VNETUSE, B_VNETSAVE, B_VNETREMOVE, L_VPEERS, S_VHINT }; bool dup = false; for ( size_t i = 0; i < sizeof ids / sizeof *ids; i++ ) for ( size_t k = i + 1; k < sizeof ids / sizeof *ids; k++ ) if ( ids[i] == ids[k] ) dup = true; EXPECT( !dup, "no two controls on different pages share an id (Ctl() looks them up by id)" ); }
	Section( "Chat tab: a sixth tab hosting the chat as a child window" );
	{
		const wchar_t *fakeEnv = _wgetenv( L"GL_CHAT_EXE" ); EXPECT( fakeEnv != nullptr, "the stand-in chat program must be configured (GL_CHAT_EXE)" ); std::wstring fake = fakeEnv ? fakeEnv : L""; if ( !fakeEnv ) goto chat_done;
		{ wchar_t tb[32] = {}; TCITEMW ti{}; ti.mask = TCIF_TEXT; ti.pszText = tb; ti.cchTextMax = 32; SendMessageW( g_tabCtl, TCM_GETITEMW, 5, (LPARAM)&ti ); EXPECT( TabCtrl_GetItemCount( g_tabCtl ) == 7 && std::wstring( tb ) == L"Chat", "seven tabs, Chat is the sixth" ); }
		{ wchar_t tb[32] = {}; TCITEMW ti{}; ti.mask = TCIF_TEXT; ti.pszText = tb; ti.cchTextMax = 32; SendMessageW( g_tabCtl, TCM_GETITEMW, 6, (LPARAM)&ti ); EXPECT( std::wstring( tb ) == L"External VLAN", "the seventh tab is External VLAN" ); }
		auto logLines = []( const char *what ) { const wchar_t *lp = _wgetenv( L"GL_FAKE_CHAT_LOG" ); int n = 0; if ( !lp ) return -1; if ( FILE *f = _wfopen( lp, L"r" ) ) { char b[128]; while ( fgets( b, sizeof b, f ) ) if ( strstr( b, what ) ) n++; fclose( f ); } return n; };
		auto pageVis = []( int i ) { return IsWindowVisible( g_page[i] ) != 0; };
		EXPECT( g_chat == CS_NONE && g_chatLaunches == 0 && logLines( "start" ) == 0, "nothing is started before the tab is first opened" );
		for ( int i = 0; i < 5; i++ ) { GoTab( i ); bool only = true; for ( int k = 0; k < 6; k++ ) if ( pageVis( k ) != ( k == i ) ) only = false; EXPECT( only, "tab %d: exactly its own page is visible", i ); }
		EXPECT( g_chat == CS_NONE, "visiting the other five tabs does not start the chat" );
		GoTab( 5 ); EXPECT( Until( [] { return g_chat == CS_RUNNING; }, 15000 ), "the chat started and was found as a child window (state=%d err=%s)", (int)g_chat, U( g_chatErr ).c_str() );
		EXPECT( pageVis( 5 ) && !pageVis( 0 ) && !pageVis( 1 ) && !pageVis( 2 ) && !pageVis( 3 ) && !pageVis( 4 ), "only the Chat page shows" );
		EXPECT( g_chatWnd && IsWindow( g_chatWnd ) && GetParent( g_chatWnd ) == g_page[5] && IsWindowVisible( g_chatWnd ), "the chat window is a visible child of the Chat page" );
		{ RECT pr, cr; GetClientRect( g_page[5], &pr ); GetClientRect( g_chatWnd, &cr ); EXPECT( cr.right == pr.right && cr.bottom == pr.bottom && pr.right > 200, "it fills the page: child %ldx%ld page %ldx%ld", cr.right, cr.bottom, pr.right, pr.bottom ); }
		{ RECT pr, tr, sr; GetWindowRect( g_page[5], &pr ); GetWindowRect( g_tabCtl, &tr ); GetWindowRect( g_status_bar, &sr ); EXPECT( pr.top >= tr.top && pr.bottom <= sr.top, "it does not cover the status bar or the banner area" ); }
		EXPECT( !Vis( S_CHATMSG ) && !Vis( B_CHATRETRY ) && !Vis( B_CHATSTANDALONE ), "the placeholder controls are hidden while the chat runs" );
		EXPECT( g_chatLaunches == 1 && logLines( "start embed" ) == 1, "exactly one chat process" );
		// switching tabs hides it but never restarts it
		DWORD pid = g_chatPid; for ( int r = 0; r < 3; r++ ) { for ( int i = 0; i < 5; i++ ) { GoTab( i ); EXPECT( !IsWindowVisible( g_chatWnd ), "hidden while tab %d is shown", i ); } GoTab( 5 ); EXPECT( IsWindowVisible( g_chatWnd ), "back on the Chat tab it is visible again" ); }
		EXPECT( g_chatLaunches == 1 && logLines( "start" ) == 1 && g_chatPid == pid && WaitForSingleObject( g_chatProc, 0 ) == WAIT_TIMEOUT, "no duplicate process after many tab switches; the same one is still alive" );
		// resize follows the host
		{ RECT w0; GetWindowRect( g_hwnd, &w0 ); SetWindowPos( g_hwnd, nullptr, w0.left, w0.top, 900, 600, SWP_NOZORDER | SWP_NOACTIVATE ); Until( [] { RECT pr, cr; GetClientRect( g_page[5], &pr ); GetClientRect( g_chatWnd, &cr ); return cr.right == pr.right && cr.bottom == pr.bottom; } ); RECT pr, cr; GetClientRect( g_page[5], &pr ); GetClientRect( g_chatWnd, &cr ); EXPECT( cr.right == pr.right && cr.bottom == pr.bottom, "after resizing the main window the chat still fills its page (%ldx%ld vs %ldx%ld)", cr.right, cr.bottom, pr.right, pr.bottom );
		  SetWindowPos( g_hwnd, nullptr, w0.left, w0.top, w0.right - w0.left, w0.bottom - w0.top, SWP_NOZORDER | SWP_NOACTIVATE ); Until( [] { RECT pr, cr; GetClientRect( g_page[5], &pr ); GetClientRect( g_chatWnd, &cr ); return cr.right == pr.right && cr.bottom == pr.bottom; } ); }
		ShowWindow( g_hwnd, SW_MINIMIZE ); Sleep( 200 ); ShowWindow( g_hwnd, SW_RESTORE ); EXPECT( Until( [] { return IsWindowVisible( g_chatWnd ) != 0; } ) && g_chat == CS_RUNNING && g_chatLaunches == 1, "minimize and restore keep the same chat" );
		// the standalone button while embedded: refused, no second copy
		GoTab( 0 ); OnCommand( B_CHATSTANDALONE, 0 ); EXPECT( logLines( "standalone" ) == 0 && g_tab == 5 && BannerText().find( "already open" ) == std::string::npos, "asking for the chat while it is embedded shows it, starts no second one and warns about nothing (tab=%d, '%s')", g_tab, BannerText().c_str() );
		GoTab( 0 ); PostMessageW( g_hwnd, RegisterWindowMessageW( L"GameLink.ShowChat" ), 0, 0 ); EXPECT( Until( [] { return g_tab == 5; } ), "a second chat that finds this one asks for the Chat tab to be shown" );
		// the chat dies: the tab says so, the rest of the app is fine, Retry starts one new copy
		TerminateProcess( g_chatProc, 9 ); EXPECT( Until( [] { return g_chat == CS_FAILED; } ), "an unexpected exit is detected" ); GoTab( 5 );
		EXPECT( Until( [] { return Vis( S_CHATMSG ) && T( S_CHATMSG ).find( "stopped unexpectedly" ) != std::string::npos && Vis( B_CHATRETRY ) && Vis( B_CHATSTANDALONE ) && Ena( B_CHATSTANDALONE ); }, 3000 ), "the tab explains it and offers Retry and 'own window': text='%s' msg=%d retry=%d own=%d ena=%d page=%d tab=%d", T( S_CHATMSG ).c_str(), (int)Vis( S_CHATMSG ), (int)Vis( B_CHATRETRY ), (int)Vis( B_CHATSTANDALONE ), (int)Ena( B_CHATSTANDALONE ), (int)pageVis( 5 ), g_tab );
		GoTab( 0 ); EXPECT( IsWindowVisible( g_page[0] ) && IsWindow( g_hwnd ), "the main app is unaffected" ); GoTab( 5 );
		Click( B_CHATRETRY ); EXPECT( Until( [] { return g_chat == CS_RUNNING; }, 15000 ) && g_chatLaunches == 2 && logLines( "start embed" ) == 2, "Retry starts exactly one new chat" );
		// start-up failures, each with a clear message
		SetEnvironmentVariableW( L"GL_FAKE_CHAT_MODE", L"exit7" ); TerminateProcess( g_chatProc, 9 ); Until( [] { return g_chat == CS_FAILED; } ); Click( B_CHATRETRY ); EXPECT( Until( [] { return g_chat == CS_FAILED && T( S_CHATMSG ).find( "exit code 7" ) != std::string::npos; } ), "a crash on start-up shows its exit code: '%s'", T( S_CHATMSG ).c_str() );
		SetEnvironmentVariableW( L"GL_FAKE_CHAT_MODE", L"lock" ); Click( B_CHATRETRY ); EXPECT( Until( [] { return g_chat == CS_FAILED && T( S_CHATMSG ).find( "already open in its own window" ) != std::string::npos; } ), "'another chat is running' is explained: '%s'", T( S_CHATMSG ).c_str() );
		SetEnvironmentVariableW( L"GL_FAKE_CHAT_EXE_SAVE", fake.c_str() ); SetEnvironmentVariableW( L"GL_CHAT_EXE", L"Z:\\definitely\\not\\here\\gamelink-chat.exe" ); Click( B_CHATRETRY );
		EXPECT( g_chat == CS_FAILED && T( S_CHATMSG ).find( "not part of this installation" ) != std::string::npos && !Ena( B_CHATSTANDALONE ), "a missing chat program is reported, and 'own window' is disabled: '%s'", T( S_CHATMSG ).c_str() );
		SetEnvironmentVariableW( L"GL_CHAT_EXE", fake.c_str() ); SetEnvironmentVariableW( L"GL_FAKE_CHAT_MODE", L"none" ); Click( B_CHATRETRY ); EXPECT( g_chat == CS_STARTING && !Vis( B_CHATRETRY ) && Ena( B_CHATSTANDALONE ) == false, "while starting: a status message and nothing to click twice" );
		TerminateProcess( g_chatProc, 9 ); Until( [] { return g_chat == CS_FAILED; } );
		// standalone fallback launches the program without --embed
		SetEnvironmentVariableW( L"GL_FAKE_CHAT_MODE", nullptr ); int before = logLines( "start standalone" ); Click( B_CHATSTANDALONE ); EXPECT( Until( [&] { return logLines( "start standalone" ) == before + 1; }, 10000 ), "'Open chat in its own window' starts it without --embed" ); EXPECT( g_chat == CS_FAILED, "and the tab does not pretend it is embedded" );
		// back to a normal embedded chat, then a clean shutdown with the app
		Click( B_CHATRETRY ); EXPECT( Until( [] { return g_chat == CS_RUNNING; }, 15000 ), "recovered" ); HANDLE ph = OpenProcess( SYNCHRONIZE, FALSE, g_chatPid ); ChatStop(); EXPECT( g_chatProc == nullptr && g_chat == CS_NONE, "closing the app releases the chat" ); EXPECT( ph && WaitForSingleObject( ph, 5000 ) == WAIT_OBJECT_0, "the chat process is really gone" ); if ( ph ) CloseHandle( ph );
		{ HWND any = FindWindowW( L"GLFakeChat", L"fake chat (standalone)" ); if ( any ) PostMessageW( any, WM_CLOSE, 0, 0 ); }
		GoTab( 0 );
	}
	chat_done:;
	Section( "External VLAN tab: adapters, test, connect, host, saved networks, automatic rejoin" );
	{
		ToIdle(); GoTab( 6 );
		EXPECT( Until( [] { return Rows( L_VADAPT ) == 2 && Rows( L_VNETS ) == 1 && Rows( L_VPEERS ) == 1; } ), "adapters, saved network and recent peer are listed (rows=%d/%d/%d)", Rows( L_VADAPT ), Rows( L_VNETS ), Rows( L_VPEERS ) );
		EXPECT( Cell( L_VADAPT, 0, 0 ) == "ZeroTier One [fake]" && Cell( L_VADAPT, 0, 1 ) == "ZeroTier" && Cell( L_VADAPT, 0, 3 ) == "connected" && Cell( L_VADAPT, 1, 3 ) == "disconnected", "name, provider and status are shown" );
		EXPECT( Until( [] { return LvSel( F( L_VADAPT ) ) == 0; } ), "the recommended adapter is selected by default" );
		Click( B_VTEST ); EXPECT( Until( [] { return BannerText().find( "Enter your friend" ) != std::string::npos; } ), "an empty address is explained, nothing is sent (banner '%s')", BannerText().c_str() ); EXPECT( CountCalls( "\"cmd\":\"vlan_test\"" ) == 0 );
		Type( E_VIP, "10.147.17.9" ); Type( E_VPORT, "abc" ); Click( B_VTEST ); EXPECT( Until( [] { return BannerText().find( "port" ) != std::string::npos; } ), "a bad port is explained" ); EXPECT( CountCalls( "\"cmd\":\"vlan_test\"" ) == 0 ); Type( E_VPORT, "47620" );
		Click( B_VTEST ); EXPECT( Until( [] { return T( S_VVERDICT ).find( "UDP" ) != std::string::npos; } ), "verdict shown, and it does not claim UDP works: '%s'", T( S_VVERDICT ).c_str() ); EXPECT( Rows( L_VDIAG ) == 3 && Cell( L_VDIAG, 2, 1 ) == "Info", "three steps; UDP is Info, not OK" );
		EXPECT( CountCalls( "\"cmd\":\"vlan_test\"" ) == 1 && CountCalls( "\"text\":\"10.147.17.9\"" ) == 1 && CountCalls( "\"adapter\":\"ZeroTier One [fake]\"" ) >= 1, "the test runs from the selected adapter" );
		Click( B_VCONNECT ); EXPECT( Until( [] { return BannerText().find( "Paste the invite" ) != std::string::npos; } ), "connecting needs the invite that proves the server is genuine" ); EXPECT( CountCalls( "\"cmd\":\"join\"" ) == 0 );
		Type( E_VINVITE, "GL1-TEST" ); Click( B_VCONNECT ); EXPECT( Until( [] { return g_tab == 0 && Vis( L_PEERS ); } ), "after connecting the Play tab shows the session" ); EXPECT( CountCalls( "\"extraServer\":\"10.147.17.9:47620\"" ) == 1 && CountCalls( "\"invite\":\"GL1-TEST\"" ) >= 1, "the typed address is tried first" ); EXPECT( CountCalls( "\"cmd\":\"vlan_peer_note\"" ) == 1, "and remembered as a recent peer" );
		ToIdle(); GoTab( 6 ); Until( [] { return Rows( L_VADAPT ) == 2; } ); Click( B_VHOST ); EXPECT( Until( [] { return g_tab == 0 && HostingNow(); } ), "hosting on the VPN adapter opens the session view" ); EXPECT( CountCalls( "\"vlanAdapter\":\"ZeroTier One [fake]\"" ) == 1 && CountCalls( "\"upnp\":false" ) >= 1, "the service is told the ADAPTER (it looks the address up itself); no UPnP needed" );
		ToIdle(); GoTab( 6 ); Until( [] { return Rows( L_VNETS ) == 1; } ); SelRow( L_VNETS, 0 ); Click( B_VNETUSE ); EXPECT( Until( [] { return CountCalls( "\"invite\":\"GL1-SAVED\"" ) == 1; } ), "a saved network reconnects with its stored invite" ); ToIdle(); GoTab( 6 );
		Until( [] { return Rows( L_VPEERS ) == 1; } ); SelRow( L_VPEERS, 0 ); { NMHDR nh{ F( L_VPEERS ), (UINT_PTR)L_VPEERS, NM_DBLCLK }; SendMessageW( g_hwnd, WM_NOTIFY, L_VPEERS, (LPARAM)&nh ); } EXPECT( Until( [] { return T( E_VIP ) == "10.147.17.50"; } ) && T( E_VPORT ) == "47620", "double-clicking a recent peer fills in its address" );
		Type( E_VINVITE, "GL1-NEW" ); Click( B_VNETSAVE ); EXPECT( Until( [] { return CountCalls( "\"cmd\":\"vlan_network_save\"" ) == 1; } ) && CountCalls( "\"auto\":true" ) >= 1, "saving sends the invite with automatic reconnect on" );
		SelRow( L_VNETS, 0 ); Click( B_VNETREMOVE ); EXPECT( Until( [] { return CountCalls( "\"cmd\":\"vlan_network_remove\"" ) == 1 && CountCalls( "\"id\":\"net-1\"" ) >= 1; } ), "remove sends the network id" );
		// automatic rejoin: the service reports that a saved network's adapter is up; the window joins by itself (no tab needs to be open)
		ToIdle(); GoTab( 0 ); int joinsBefore = CountCalls( "\"invite\":\"GL1-AUTO\"" ); Svc( Req( "_vready" ).str( "json", "[{\"id\":\"net-9\",\"name\":\"Auto LAN\",\"adapter\":\"ZeroTier One [fake]\",\"ip\":\"10.147.17.99\",\"invite\":\"GL1-AUTO\"}]" ).done() );
		EXPECT( Until( [&] { return CountCalls( "\"invite\":\"GL1-AUTO\"" ) > joinsBefore; }, 25000 ), "a saved network whose adapter came online is rejoined automatically" );
		Svc( "{\"cmd\":\"_vready\",\"json\":\"[]\"}" ); ToIdle();
	}
	Section( "host failing: the Play page must come back whole" );
	{
		ToIdle(); GoTab( 0 ); Svc( "{\"cmd\":\"_hostmode\",\"mode\":\"fail\"}" ); Sleep( 2500 ); Shot( "play_idle" );
		Click( B_HOST ); EXPECT( Until( [] { return BannerText().find( "port is already in use" ) != std::string::npos; } ), "the error is shown (%s)", BannerText().c_str() ); Sleep( 3000 ); Shot( "play_after_fail" );
		EXPECT( Vis( B_HOST ) && Ena( B_HOST ) && Vis( B_JOIN ) && Vis( E_INVITE ) && Vis( C_GAME ) && !Vis( B_LEAVE ), "after a failed host the setup page is complete and usable again" );
		Svc( "{\"cmd\":\"_hostmode\",\"mode\":\"slowfail\"}" ); Click( B_HOST ); Sleep( 1800 ); Shot( "play_while_starting" ); EXPECT( Until( [] { return BannerText().find( "router did not answer" ) != std::string::npos; }, 9000 ), "a slow failure ends with its error (%s)", BannerText().c_str() );
		Sleep( 3000 ); Shot( "play_after_slowfail" ); EXPECT( Until( [] { return Vis( B_HOST ) && Ena( B_HOST ) && Vis( E_INVITE ) && Vis( C_GAME ) && !Vis( B_LEAVE ) && !Vis( S_SESSION ); } ), "after a slow failure too: host=%d en=%d invite=%d game=%d leave=%d session=%d", Vis( B_HOST ), Ena( B_HOST ), Vis( E_INVITE ), Vis( C_GAME ), Vis( B_LEAVE ), Vis( S_SESSION ) );
		Svc( "{\"cmd\":\"_hostmode\",\"mode\":\"ok\"}" );
	}
	Section( "in the session: game name, Launch Game / Launch Again, Change Executable, no duplicate, no unwanted end" );
	{
		wchar_t gx[MAX_PATH * 2]; if ( !GetEnvironmentVariableW( L"GL_FAKE_GAME_EXE", gx, MAX_PATH * 2 ) ) { EXPECT( false, "GL_FAKE_GAME_EXE is not set: the in-session launch scenarios need the fake game" ); }
		else {
			std::wstring glog = []{ wchar_t l[MAX_PATH * 2] = {}; GetEnvironmentVariableW( L"GL_FAKE_GAME_LOG", l, MAX_PATH * 2 ); return std::wstring( l ); }(); DeleteFileW( glog.c_str() );
			auto starts = [&]() { int n = 0; if ( FILE *f = _wfopen( glog.c_str(), L"r" ) ) { char b[64]; while ( fgets( b, sizeof b, f ) ) n++; fclose( f ); } return n; };
			std::string gexe = U( gx ); g_set.exes[g_games[0].id] = gexe; SetEnvironmentVariableW( L"GL_FAKE_GAME_MS", L"60000" ); SetEnvironmentVariableW( L"GAMELINK_TEST_MINRUN_MS", L"0" );
			ToIdle(); Auto( false ); Pick( C_GAME, 1 ); int leaves = CountCalls( "\"cmd\":\"leave\"" );
			Click( B_HOST ); EXPECT( Until( [] { return Vis( S_SESSION ); } ), "hosting without 'start the game for me'" ); Sleep( 2500 );
			EXPECT( starts() == 0, "nothing is launched by itself when the box is off" );
			EXPECT( Vis( S_AGAME ) && T( S_AGAME ).find( "Spacewar" ) != std::string::npos && T( S_AGAME ).find( gexe ) != std::string::npos, "the session shows the game and its program: '%s'", T( S_AGAME ).c_str() );
			EXPECT( Vis( B_LAUNCH ) && Ena( B_LAUNCH ) && T( B_LAUNCH ) == "Launch Game" && Vis( B_CHANGEEXE2 ) && Ena( B_CHANGEEXE2 ), "Launch Game and Change Executable are there: '%s'", T( B_LAUNCH ).c_str() ); Shot( "session_game_row" );
			Click( B_LAUNCH ); EXPECT( Until( [&] { return starts() == 1; } ), "Launch Game starts the game once" ); EXPECT( Until( [] { return T( B_LAUNCH ) == "Game is running" && !Ena( B_LAUNCH ); } ), "while it runs the button says so and is off: '%s'", T( B_LAUNCH ).c_str() );
			ManualLaunch(); Sleep( 1200 ); EXPECT( starts() == 1 && BannerText().find( "already running" ) != std::string::npos, "a second launch while it runs is refused and explained (starts=%d, '%s')", starts(), BannerText().c_str() );
			if ( g_game.proc ) TerminateProcess( g_game.proc, 0 );   // the player closes the game
			EXPECT( Until( [] { return BannerText().find( "session stays open" ) != std::string::npos; }, 10000 ), "closing a hand-started game does not end the session: '%s'", BannerText().c_str() );
			EXPECT( CountCalls( "\"cmd\":\"leave\"" ) == leaves && Vis( B_LEAVE ), "no leave was sent" ); EXPECT( Until( [] { return T( B_LAUNCH ) == "Launch Again" && Ena( B_LAUNCH ); } ), "the button becomes Launch Again: '%s'", T( B_LAUNCH ).c_str() );
			Click( B_LAUNCH ); EXPECT( Until( [&] { return starts() == 2; } ), "Launch Again starts it again, in the same session" ); if ( g_game.proc ) TerminateProcess( g_game.proc, 0 ); EXPECT( Until( [] { return GameActive() == false && Ena( B_LAUNCH ); }, 10000 ) );
			g_set.exes[g_games[0].id] = "C:\\no\\such\\folder\\Game.exe"; RefreshLaunchUi(); Click( B_LAUNCH ); EXPECT( Until( [] { return BannerText().find( "program was not found" ) != std::string::npos && BannerText().find( "Change Executable" ) != std::string::npos; } ), "a missing program is explained and the fix is named: '%s'", BannerText().c_str() ); EXPECT( starts() == 2, "and nothing was started" ); EXPECT( Ena( B_CHANGEEXE2 ), "Change Executable is available to fix it" );
			g_set.exes[g_games[0].id] = gexe; RefreshLaunchUi(); Click( B_LEAVE ); EXPECT( Until( [] { return Vis( B_HOST ); } ) ); ToIdle();
			// "start the game for me" on: launched at once, and closing it ends the session as before
			SetEnvironmentVariableW( L"GL_FAKE_GAME_MS", L"2500" ); Auto( true ); Pick( C_GAME, 1 ); leaves = CountCalls( "\"cmd\":\"leave\"" ); int before = starts(); Click( B_HOST ); EXPECT( Until( [] { return Vis( S_SESSION ); } ) );
			EXPECT( Until( [&] { return starts() == before + 1; }, 15000 ), "automatic launch still works" ); EXPECT( Until( [&] { return CountCalls( "\"cmd\":\"leave\"" ) > leaves; }, 20000 ), "and its automatic end of the session too" ); EXPECT( Until( [] { return Vis( B_HOST ) && !Vis( L_PEERS ); } ) );
			SetEnvironmentVariableW( L"GL_FAKE_GAME_MS", nullptr ); SetEnvironmentVariableW( L"GAMELINK_TEST_MINRUN_MS", nullptr ); g_set.exes.clear(); Auto( false ); Pick( C_GAME, 1 );
		}
	}
	Section( "Goldberg build per game: bundled / my own build / the game's existing one" );
	{
		ToIdle(); Pick( C_GAME, 1 ); const std::string id = g_games[0].id; HWND cb = Ctl( C_GBE );
		EXPECT( Ena( C_GBE ) && SendMessageW( cb, CB_GETCURSEL, 0, 0 ) == 0 && T( S_GBE ).find( "bundled build" ) != std::string::npos && !Ena( B_GBEDIR ), "a Steamworks game starts on the bundled build: '%s'", T( S_GBE ).c_str() );
		Pick( C_GAME, 2 ); EXPECT( !Ena( C_GBE ) && T( S_GBE ).find( "Not used" ) != std::string::npos, "a LAN game has no Goldberg choice: '%s'", T( S_GBE ).c_str() ); Pick( C_GAME, 3 ); EXPECT( !Ena( C_GBE ), "nor does a blocked game" ); Pick( C_GAME, 1 );
		Svc( "{\"cmd\":\"_reset\"}" ); Click( B_HOST ); EXPECT( Until( [] { return Vis( S_SESSION ); } ) ); EXPECT( CountCalls( "\"gbe\":{\"mode\":\"bundled\"" ) >= 1, "the request carries the choice (bundled)" ); Click( B_LEAVE ); EXPECT( Until( [] { return Vis( B_HOST ); } ) );
		g_set.gbe[id] = { "existing", "" }; Pick( C_GAME, 1 ); EXPECT( SendMessageW( cb, CB_GETCURSEL, 0, 0 ) == 2 && T( S_GBE ).find( "already in the game folder" ) != std::string::npos && !Ena( B_GBEDIR ), "'existing' is shown: '%s'", T( S_GBE ).c_str() ); Svc( "{\"cmd\":\"_reset\"}" );
		Click( B_HOST ); EXPECT( Until( [] { return Vis( S_SESSION ); } ) ); EXPECT( CountCalls( "\"gbe\":{\"mode\":\"existing\"" ) >= 1, "the request carries 'existing'" ); Click( B_LEAVE ); EXPECT( Until( [] { return Vis( B_HOST ); } ) );
		g_set.gbe[id] = { "custom", "C:\\GBE\\mine" }; Pick( C_GAME, 1 ); EXPECT( SendMessageW( cb, CB_GETCURSEL, 0, 0 ) == 1 && Ena( B_GBEDIR ), "custom enables the folder button" ); CheckGbeFolder( g_games[0] ); EXPECT( Until( [] { return T( S_GBE ).find( "Found x64 + x86, gbe_fork test-build" ) != std::string::npos; } ), "the folder's contents are shown: '%s'", T( S_GBE ).c_str() ); Shot( "play_goldberg_custom" ); EXPECT( T( S_GBE ).find( "CPU compatibility not verified" ) != std::string::npos, "and the CPU check is never claimed" );
		Svc( "{\"cmd\":\"_reset\"}" ); Click( B_HOST ); EXPECT( Until( [] { return Vis( S_SESSION ); } ) ); EXPECT( CountCalls( "\"gbe\":{\"mode\":\"custom\",\"dir\":\"C:" ) >= 1, "the request carries the custom folder" );
		{ Settings keep = g_set; ChooseGbe( 0 ); EXPECT( g_set.gbe.count( id ) && g_set.gbe[id].mode == "custom" && BannerText().find( "Leave the session first" ) != std::string::npos, "the choice cannot be changed during a session: '%s'", BannerText().c_str() ); g_set = keep; }
		Click( B_LEAVE ); EXPECT( Until( [] { return Vis( B_HOST ); } ) );
		g_set.gbe[id] = { "custom", "C:\\bad\\folder" }; CheckGbeFolder( g_games[0] ); Pick( C_GAME, 1 ); EXPECT( Until( [] { return T( S_GBE ).find( "Not usable: steam_api64.dll is a 32-bit DLL" ) != std::string::npos; } ), "an unusable folder is explained, never silently replaced: '%s'", T( S_GBE ).c_str() );
		{ Settings keep = g_set; SaveSettings(); Settings loaded; std::swap( loaded, g_set ); LoadSettings(); EXPECT( g_set.gbe.count( id ) && g_set.gbe[id].mode == "custom" && g_set.gbe[id].dir == "C:\\bad\\folder", "the choice survives a restart, per game" ); g_set = keep; }
		g_set.gbe.clear(); SaveSettings(); Pick( C_GAME, 1 );
	}
	Section( "done" );
	Section( "External VLAN tab: the shared network view (the chat's snapshot file; read-only)" );
	{
		ToIdle(); GoTab( 6 ); wchar_t tmp[MAX_PATH]; GetTempPathW( MAX_PATH, tmp ); std::wstring wp = std::wstring( tmp ) + L"gl_netview_test.json"; SetEnvironmentVariableW( L"GL_NETVIEW_FILE", wp.c_str() ); DeleteFileW( wp.c_str() );
		auto Write = [&]( const std::string &body ) { FILE *f = _wfopen( wp.c_str(), L"wb" ); if ( f ) { fwrite( body.data(), 1, body.size(), f ); fclose( f ); } };
		long long nowMs = (long long)time( nullptr ) * 1000; std::string k1( 64, 'a' ), k2( 64, 'b' ), k3( 64, 'c' );
		EXPECT( Vis( B_VVCONN ) && Vis( B_VVNET ) && Vis( B_VTEST ) && !Vis( L_NMEMBERS ), "the page opens on the connection tools, with the two view buttons" ); EXPECT( !Ena( B_VVCONN ) && Ena( B_VVNET ), "the current view's button is the disabled one" );
		Click( B_VVNET ); EXPECT( Until( [] { return Vis( L_NMEMBERS ) && !Vis( B_VTEST ) && !Vis( L_VADAPT ); } ), "switching hides the connection tools and shows the network" ); EXPECT( Until( [] { return T( S_NHEAD ).find( "not running" ) != std::string::npos || T( S_NHEAD ).find( "starting" ) != std::string::npos; } ), "no snapshot: it says the chat is not running or starting (%s)", T( S_NHEAD ).c_str() );
		Write( "{\"v\":1,\"t\":" + std::to_string( nowMs ) + ",\"active\":true,\"waiting\":false,\"netId\":\"" + std::string( 64, '9' ) + "\",\"name\":\"movie club\",\"myRole\":\"owner\",\"coordinator\":\"" + k1 + "\",\"lastSync\":" + std::to_string( nowMs - 3000 ) + ",\"events\":9,\"pending\":0,\"equivocators\":0,\"members\":[{\"name\":\"Alice\",\"role\":\"owner\",\"online\":true,\"me\":true,\"coordinator\":true,\"addr\":\"\",\"key\":\"" + k1 + "\"},{\"name\":\"Bob\",\"role\":\"member\",\"online\":true,\"me\":false,\"coordinator\":false,\"addr\":\"10.77.0.3:47630\",\"key\":\"" + k2 + "\"},{\"name\":\"Cleo\",\"role\":\"admin\",\"online\":false,\"me\":false,\"coordinator\":false,\"addr\":\"\",\"key\":\"" + k3 + "\"}],\"rooms\":[{\"id\":\"r1\",\"name\":\"general\",\"unread\":2}],\"requests\":[{\"name\":\"dave\",\"key\":\"" + std::string( 64, 'd' ) + "\"}],\"endpoints\":[\"10.77.0.3:47630\"]}" );
		EXPECT( Until( [] { return Rows( L_NMEMBERS ) == 3 && Rows( L_NROOMS ) == 1 && Rows( L_NREQS ) == 1; }, 8000 ), "members, rooms and join requests are listed (rows=%d/%d/%d)", Rows( L_NMEMBERS ), Rows( L_NROOMS ), Rows( L_NREQS ) );
		EXPECT( Cell( L_NMEMBERS, 0, 0 ) == "Alice (you)" && Cell( L_NMEMBERS, 0, 1 ) == "Owner - coordinator" && Cell( L_NMEMBERS, 1, 2 ) == "Online" && Cell( L_NMEMBERS, 1, 3 ) == "10.77.0.3:47630" && Cell( L_NMEMBERS, 2, 2 ) == "Offline", "names, roles, coordinator, status and address" );
		EXPECT( Cell( L_NROOMS, 0, 0 ) == "general" && Cell( L_NROOMS, 0, 1 ) == "2 new" && Cell( L_NREQS, 0, 0 ) == "dave", "room with unread count, and the waiting request" );
		EXPECT( T( S_NHEAD ).find( "movie club" ) != std::string::npos && T( S_NHEAD ).find( "2 of 3 members online" ) != std::string::npos && T( S_NHEAD ).find( "Coordinator: Alice" ) != std::string::npos, "header: %s", T( S_NHEAD ).c_str() ); EXPECT( T( S_NDIAG ).find( "join request" ) != std::string::npos && T( S_NDIAG ).find( "10.77.0.3:47630" ) != std::string::npos, "diagnostics mention the request and the endpoint" );
		Click( B_VVCONN ); EXPECT( Until( [] { return Vis( B_VTEST ) && !Vis( L_NMEMBERS ); } ), "back to the connection tools" ); Click( B_VVNET );
		Write( "{\"v\":1,\"t\":" + std::to_string( nowMs - 120000 ) + ",\"active\":true,\"name\":\"movie club\",\"myRole\":\"owner\",\"members\":[{\"name\":\"Alice\",\"role\":\"owner\",\"online\":true,\"me\":true,\"key\":\"" + k1 + "\"}]}" ); EXPECT( Until( [] { return T( S_NHEAD ).find( "last report" ) != std::string::npos; }, 8000 ), "an old snapshot is shown as stale, not as live (%s)", T( S_NHEAD ).c_str() );
		DeleteFileW( wp.c_str() ); SetEnvironmentVariableW( L"GL_NETVIEW_FILE", nullptr ); Click( B_VVCONN );
	}
}
static LONG WINAPI CrashFilter( EXCEPTION_POINTERS *ep ) {   // prints where a crash happened (test build only)
	fprintf( stderr, "CRASH code=%08lx at %p, access=%p\n", ep->ExceptionRecord->ExceptionCode, ep->ExceptionRecord->ExceptionAddress, ep->ExceptionRecord->NumberParameters > 1 ? (void *)ep->ExceptionRecord->ExceptionInformation[1] : nullptr );
#if defined(_M_X64) || defined(__x86_64__)
	fprintf( stderr, "  rip=%p rcx=%p rdx=%p rax=%p\\n", (void *)ep->ContextRecord->Rip, (void *)ep->ContextRecord->Rcx, (void *)ep->ContextRecord->Rdx, (void *)ep->ContextRecord->Rax );
#elif defined(_M_IX86) || defined(__i386__)
	fprintf( stderr, "  eip=%p ecx=%p edx=%p eax=%p\\n", (void *)ep->ContextRecord->Eip, (void *)ep->ContextRecord->Ecx, (void *)ep->ContextRecord->Edx, (void *)ep->ContextRecord->Eax );
#else
	fprintf( stderr, "  context registers unavailable on this architecture\\n" );
#endif
	void *fr[32]; USHORT n = CaptureStackBackTrace( 0, 32, fr, nullptr ); for ( USHORT i = 0; i < n; i++ ) fprintf( stderr, "  frame %u: %p\n", i, fr[i] ); fflush( stderr ); TerminateProcess( GetCurrentProcess(), 99 ); return EXCEPTION_EXECUTE_HANDLER;
}
static void StartScenarios() {
	SetUnhandledExceptionFilter( CrashFilter );
	if ( const char *log = getenv( "GL_UI_TEST_LOG" ); log && *log ) freopen( log, "w", stderr );   // GUI-subsystem builds have no console: CI reads this file
	RunThread( [] { Scenarios(); fprintf( stderr, "%d checks, %d failed\n", t_checks, t_fail ); fflush( stderr ); if ( !getenv( "GL_UI_TEST_KEEP" ) ) TerminateProcess( GetCurrentProcess(), t_fail ? 1 : 0 );   /* no teardown: Wine can crash while threads are still running */ } );
}

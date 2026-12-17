#include "mainwindow.h"
#include "mockbackend.h"
#include "nodebackend.h"
#include <QMessageBox>
#include <QStandardPaths>
#include "settingsdialog.h"
#include <QApplication>
#include <QDir>
#include <QFontDatabase>
#include <QLockFile>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QWindow>
#ifdef _WIN32
#include <windows.h>
#include <QWinEventNotifier>
#endif
using namespace gl::social;
#ifdef _WIN32
// --embed <hwnd>: only accept a real "GameLinkPage" window that belongs to the GameLink program installed one folder above this one. Anything else
// (a stale or hostile handle) is ignored and the chat simply opens as its own window.
static bool ValidEmbedParent( quintptr h ) {
	HWND p = (HWND)h; if ( !h || !IsWindow( p ) ) return false; wchar_t cls[64] = {}; GetClassNameW( p, cls, 64 ); if ( wcscmp( cls, L"GameLinkPage" ) != 0 ) return false;
	DWORD pid = 0; GetWindowThreadProcessId( p, &pid ); HANDLE ph = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid ); if ( !ph ) return false; wchar_t path[1024] = {}; DWORD n = 1024; bool ok = QueryFullProcessImageNameW( ph, 0, path, &n ) != 0; CloseHandle( ph ); if ( !ok ) return false;
	QDir hostDir = QFileInfo( QString::fromWCharArray( path ) ).absoluteDir(), mine( QCoreApplication::applicationDirPath() ); if ( !mine.cdUp() ) return false; return QDir::cleanPath( hostDir.absolutePath() ).compare( QDir::cleanPath( mine.absolutePath() ), Qt::CaseInsensitive ) == 0;
}
static bool EmbedInto( QWidget &w, quintptr h ) {
	w.setWindowFlags( Qt::FramelessWindowHint ); w.winId(); QWindow *fw = QWindow::fromWinId( (WId)h ); if ( !fw || !w.windowHandle() ) return false; w.windowHandle()->setParent( fw );
	RECT rc; GetClientRect( (HWND)h, &rc ); w.setGeometry( 0, 0, rc.right - rc.left, rc.bottom - rc.top ); w.show(); return true;   // the host keeps the size in step with its tab page
}
#endif
#ifdef _WIN32
// "open the chat" when one is already running: the running one comes to the front (or its GameLink window shows the Chat tab), instead of a warning
static bool SignalShowWindow() { HANDLE e = OpenEventW( EVENT_MODIFY_STATE, FALSE, L"Local\\GameLinkChatShowWindow" ); if ( !e ) return false; SetEvent( e ); CloseHandle( e ); return true; }
#endif
static void Pump() { for ( int i = 0; i < 6; i++ ) { QApplication::processEvents(); } }
static bool Shot( QWidget *w, const QString &path ) { Pump(); return w->grab().save( path ); }
int main( int argc, char **argv ) {
	QApplication app( argc, argv ); app.setApplicationName( "GameLink Chat" ); QFont f( "Inter" ); f.setPixelSize( 14 ); app.setFont( f ); app.setStyle( "Fusion" );
	QPalette pal; pal.setColor( QPalette::Window, QColor( 0x17, 0x21, 0x2b ) ); pal.setColor( QPalette::WindowText, Qt::white ); pal.setColor( QPalette::Base, QColor( 0x0e, 0x16, 0x21 ) ); pal.setColor( QPalette::Text, Qt::white ); pal.setColor( QPalette::Button, QColor( 0x24, 0x2f, 0x3d ) ); pal.setColor( QPalette::ButtonText, Qt::white ); app.setPalette( pal );
	QString shots, dataDir, listen, name; bool mock = false; quintptr embed = 0; QStringList peers;
	for ( int i = 1; i < argc; i++ ) { QString a = argv[i], v = i + 1 < argc ? argv[i + 1] : ""; if ( a == "--embed" ) { bool ok = false; embed = v.toULongLong( &ok, 16 ); if ( !ok ) embed = 0; i++; } else if ( a == "--screenshots" ) { shots = v; i++; mock = true; } else if ( a == "--data" ) { dataDir = v; i++; } else if ( a == "--listen" ) { listen = v; i++; } else if ( a == "--name" ) { name = v; i++; } else if ( a == "--peer" ) { peers << v; i++; } else if ( a == "--mock" ) mock = true; }
	if ( dataDir.isEmpty() ) dataDir = QStandardPaths::writableLocation( QStandardPaths::AppDataLocation ) + "/chat";
	// one chat per data folder: the embedded tab and a standalone window must not both run (they would fight over the listening port and the identity files)
	std::unique_ptr<QLockFile> lock; if ( !mock ) { QDir().mkpath( dataDir ); lock = std::make_unique<QLockFile>( dataDir + "/chat.lock" ); lock->setStaleLockTime( 15000 ); if ( !lock->tryLock( 200 ) ) {
#ifdef _WIN32
		bool shown = SignalShowWindow();   // the running chat raises itself (or asks its GameLink window to show the Chat tab)
#else
		bool shown = false;
#endif
		if ( embed ) return 3;   // embedded: the GameLink window explains it (exit code 3 = another chat is already running)
		if ( shown ) return 0;   // nothing to warn about: the chat that was already open is now in front
		QMessageBox::information( nullptr, "GameLink Chat", "GameLink Chat is already running (it may be open inside the GameLink window)." ); return 0; } }
	std::unique_ptr<ChatBackend> real; MockBackend *mockPtr = nullptr;
	if ( mock ) { auto m = std::make_unique<MockBackend>( nullptr, shots.isEmpty() ); mockPtr = m.get(); real = std::move( m ); }
	else {
		NodeBackendOptions o; o.dataDir = dataDir; o.name = name; o.listenIp.clear();
		if ( !listen.isEmpty() ) { int c = listen.lastIndexOf( ':' ); o.listenIp = listen.left( c ); o.listenPort = listen.mid( c + 1 ).toInt(); }   // --listen IP:PORT: fixed address (testing); otherwise only the session's virtual-LAN address
#ifdef _WIN32
		if ( listen.isEmpty() ) { o.statusCall = core::WinPipeStatusCall; o.serviceCall = core::WinPipeCall;
			{ QString cfg = qEnvironmentVariable( "GAMELINK_GUI_CONFIG" ); if ( cfg.isEmpty() ) cfg = qEnvironmentVariable( "APPDATA" ) + "/GameLink/gui.json"; QFile f( cfg ); if ( f.open( QIODevice::ReadOnly ) ) { auto arr = QJsonDocument::fromJson( f.readAll() ).object()["servers"].toArray(); if ( !arr.isEmpty() ) o.guiServer = arr[0].toString(); } } }   // the friends list is asked from the same GameLink server the main window uses (read only)
#endif
		auto nb = std::make_unique<NodeBackend>( o );
		if ( !nb->ok() ) { QMessageBox::critical( nullptr, "GameLink Chat", "Could not start: " + nb->error() ); return 1; }
		for ( auto &p : peers ) { int at = p.indexOf( '@' ); if ( at > 0 ) nb->addContact( p.left( at ), p.mid( at + 1 ) ); } real = std::move( nb );
	}
	ChatBackend &backend = *real; MainWindow w( &backend ); (void)mockPtr; bool embedded = false;
#ifdef _WIN32
	if ( embed && shots.isEmpty() ) { if ( ValidEmbedParent( embed ) && EmbedInto( w, embed ) ) { embedded = true; auto *watch = new QTimer( &app ); QObject::connect( watch, &QTimer::timeout, [embed] { if ( !IsWindow( (HWND)embed ) ) QCoreApplication::quit(); } ); watch->start( 2000 ); }   // host gone: do not linger
		else fprintf( stderr, "gamelink-chat: --embed ignored (invalid parent); opening as a normal window\n" ); }
#else
	if ( embed ) fprintf( stderr, "gamelink-chat: --embed is only supported on Windows; opening as a normal window\n" );
#endif
	if ( !embedded ) w.show();
#ifdef _WIN32
	if ( shots.isEmpty() && !mock ) {   // a second "open chat" asks this one to come forward
		if ( HANDLE ev = CreateEventW( nullptr, FALSE, FALSE, L"Local\\GameLinkChatShowWindow" ) ) { auto *nt = new QWinEventNotifier( ev, &app );
			QObject::connect( nt, &QWinEventNotifier::activated, &app, [&w, embedded] { HWND me = (HWND)w.winId(); HWND root = GetAncestor( me, GA_ROOT );
				if ( embedded && root && root != me ) PostMessageW( root, RegisterWindowMessageW( L"GameLink.ShowChat" ), 0, 0 );   // inside the GameLink window: that window shows its Chat tab
				else { w.setWindowState( w.windowState() & ~Qt::WindowMinimized ); w.show(); w.raise(); w.activateWindow(); } } ); } }
#endif
	if ( shots.isEmpty() ) { if ( mock ) w.selectRoom( "squad" ); return app.exec(); }
	QDir().mkpath( shots ); int bad = 0; auto ok = [&]( bool b, const char *n ) { printf( "%s %s\n", b ? "saved" : "FAILED", n ); if ( !b ) bad++; };
	w.selectRoom( "squad" ); ok( Shot( &w, shots + "/1-chat-group.png" ), "1-chat-group" );
	w.selectRoom( "dima" ); ok( Shot( &w, shots + "/2-chat-waiting.png" ), "2-chat-waiting" );
	w.selectRoom( "squad" ); Pump(); w.messageView()->scrollToBottom(); ok( Shot( &w, shots + "/8-chat-transfers.png" ), "8-chat-transfers" );
	w.selectRoom( "squad" ); backend.joinVoice( "squad" ); w.setChatPanelShown( true ); ok( Shot( &w, shots + "/3-call-screenshare-chat.png" ), "3-call-screenshare-chat" );
	w.setChatPanelShown( false ); ok( Shot( &w, shots + "/4-call-screenshare.png" ), "4-call-screenshare" );
	backend.leaveVoice(); mockPtr->setDemoShare( false ); backend.joinVoice( "squad" ); backend.setMuted( true ); ok( Shot( &w, shots + "/5-call-grid.png" ), "5-call-grid" ); backend.startShare( ShareRes::P1080, 60 ); ok( Shot( &w, shots + "/6-call-own-share.png" ), "6-call-own-share" ); backend.leaveVoice();
	{ SettingsDialog d( backend.settings(), &w ); d.show(); ok( Shot( &d, shots + "/7-settings.png" ), "7-settings" ); d.showCategory( "Voice and audio" ); ok( Shot( &d, shots + "/7b-settings-voice.png" ), "7b-settings-voice" ); d.showCategory( "Privacy" ); ok( Shot( &d, shots + "/7c-settings-privacy.png" ), "7c-settings-privacy" ); d.showCategory( "Screen share" ); ok( Shot( &d, shots + "/7d-settings-share.png" ), "7d-settings-share" ); d.showCategory( "Servers" ); ok( Shot( &d, shots + "/7e-settings-servers.png" ), "7e-settings-servers" ); }
	return bad;
}

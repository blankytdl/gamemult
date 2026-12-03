#include "capturehide.h"
#include <QApplication>
#include <QEvent>
#include <QWidget>
#ifdef _WIN32
#include <windows.h>
#endif
namespace gl::social {
#ifdef _WIN32
namespace {
constexpr DWORD kExcludeFromCapture = 0x00000011;   // WDA_EXCLUDEFROMCAPTURE (Windows 10 2004+); older SDK headers do not define it
constexpr DWORD kNone = 0;                          // WDA_NONE
typedef BOOL( WINAPI *SetAffinityFn )( HWND, DWORD );
typedef LONG( WINAPI *RtlGetVersionFn )( OSVERSIONINFOW * );
SetAffinityFn Fn() { static SetAffinityFn f = [] { HMODULE u = GetModuleHandleW( L"user32.dll" ); return u ? (SetAffinityFn)GetProcAddress( u, "SetWindowDisplayAffinity" ) : nullptr; }(); return f; }
}
bool CaptureExclusionSupported() {
	static const bool ok = [] {
		if ( !Fn() ) return false;
		HMODULE n = GetModuleHandleW( L"ntdll.dll" ); auto rtl = n ? (RtlGetVersionFn)GetProcAddress( n, "RtlGetVersion" ) : nullptr; if ( !rtl ) return false;   // GetVersionEx lies without a manifest; RtlGetVersion does not
		OSVERSIONINFOW vi{}; vi.dwOSVersionInfoSize = sizeof vi; if ( rtl( &vi ) != 0 ) return false;
		return vi.dwMajorVersion > 10 || ( vi.dwMajorVersion == 10 && vi.dwBuildNumber >= 19041 );
	}();
	return ok;
}
bool SetExcludedFromCapture( QWidget *w, bool on ) {
	if ( !w || !w->isWindow() || !CaptureExclusionSupported() ) return false;
	HWND h = (HWND)w->winId(); if ( !h ) return false;
	// only a window that belongs to this process can be changed; a chat embedded in the GameLink Chat tab hangs under the other process's window
	HWND root = GetAncestor( h, GA_ROOT ); DWORD pid = 0; if ( !root ) return false; GetWindowThreadProcessId( root, &pid ); if ( pid != GetCurrentProcessId() ) return false;
	if ( root != h ) h = root;
	return Fn()( h, on ? kExcludeFromCapture : kNone ) != FALSE;
}
#else
bool CaptureExclusionSupported() { return false; }
bool SetExcludedFromCapture( QWidget *, bool ) { return false; }
#endif

CaptureGuard &CaptureGuard::instance() { static CaptureGuard g; return g; }
void CaptureGuard::attach() { if ( attached_ || !qApp ) return; attached_ = true; qApp->installEventFilter( this ); }
void CaptureGuard::markAlways( QWidget *w ) { if ( w ) w->setProperty( "glExcludeCapture", true ); }
void CaptureGuard::apply( QWidget *w ) {
	if ( !w || !w->isWindow() ) return;
	const bool always = w->property( "glExcludeCapture" ).toBool();
	if ( always || sharing_ ) SetExcludedFromCapture( w, true );
	else if ( w->property( "glCaptureHidden" ).toBool() ) SetExcludedFromCapture( w, false );   // a share ended: the window comes back into captures
	w->setProperty( "glCaptureHidden", always || sharing_ );
}
void CaptureGuard::setSharing( bool on ) { if ( sharing_ == on ) return; sharing_ = on; if ( !qApp ) return; for ( QWidget *w : QApplication::topLevelWidgets() ) if ( w->isVisible() ) apply( w ); }
bool CaptureGuard::eventFilter( QObject *o, QEvent *e ) {
	if ( e->type() == QEvent::Show && o->isWidgetType() ) { auto *w = static_cast<QWidget *>( o ); if ( w->isWindow() ) apply( w ); }   // a window opened while sharing is hidden from the first frame it can appear in
	return QObject::eventFilter( o, e );
}
}

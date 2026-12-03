#include "hotkeys.h"
#include <QAbstractNativeEventFilter>
#include <QCoreApplication>
#include <set>
#ifdef _WIN32
#include <windows.h>
#endif
namespace gl::social {
#ifdef _WIN32
namespace {
class WinHotkeys : public HotkeyRegistrar, public QAbstractNativeEventFilter {
public:
	explicit WinHotkeys( std::function<void( int )> cb ) : cb_( std::move( cb ) ) { QCoreApplication::instance()->installNativeEventFilter( this ); }
	~WinHotkeys() override { for( int id : ids_ ) UnregisterHotKey( nullptr, kBase + id ); if( auto *a = QCoreApplication::instance() ) a->removeNativeEventFilter( this ); }
	bool Register( int id, const Shortcut &s, QString &err ) override {
		UINT mods = MOD_NOREPEAT | ( ( s.mods & ModAlt ) ? MOD_ALT : 0 ) | ( ( s.mods & ModCtrl ) ? MOD_CONTROL : 0 ) | ( ( s.mods & ModShift ) ? MOD_SHIFT : 0 ) | ( ( s.mods & ModWin ) ? MOD_WIN : 0 );
		if( !RegisterHotKey( nullptr, kBase + id, mods, s.vk ) ) { DWORD e = GetLastError(); err = e == ERROR_HOTKEY_ALREADY_REGISTERED ? QString( "already registered by another program" ) : QString( "Windows error %1" ).arg( e ); return false; } ids_.insert( id ); return true;
	}
	void Unregister( int id ) override { if( ids_.erase( id ) ) UnregisterHotKey( nullptr, kBase + id ); }
	bool nativeEventFilter( const QByteArray &type, void *msg, qintptr * ) override { if( type == "windows_generic_MSG" ) { MSG *m = static_cast<MSG *>( msg ); if( m->message == WM_HOTKEY && m->wParam >= (WPARAM)kBase && m->wParam < (WPARAM)( kBase + 16 ) ) { if( cb_ ) cb_( int( m->wParam ) - kBase ); return true; } } return false; }
private:
	static constexpr int kBase = 0x4C30; std::function<void( int )> cb_; std::set<int> ids_;
};
}
#endif
namespace {
class NoHotkeys : public HotkeyRegistrar { public: bool Register( int, const Shortcut &, QString &err ) override { err = "global shortcuts are only supported on Windows"; return false; } void Unregister( int ) override {} };
}
bool GlobalHotkeysSupported() {
#ifdef _WIN32
	return true;
#else
	return false;
#endif
}
std::unique_ptr<HotkeyRegistrar> MakeHotkeyRegistrar( std::function<void( int )> cb ) {
#ifdef _WIN32
	return std::make_unique<WinHotkeys>( std::move( cb ) );
#else
	(void)cb; return std::make_unique<NoHotkeys>();
#endif
}
}

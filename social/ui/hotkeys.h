// Global hotkey registration. Windows: RegisterHotKey (a registration that fails because another program owns the key is REPORTED, never forced).
// Elsewhere: a registrar that always says "not supported here", so the Settings page can explain instead of pretending.
#pragma once
#include "shortcut.h"
#include <functional>
#include <memory>
namespace gl::social {
std::unique_ptr<HotkeyRegistrar> MakeHotkeyRegistrar( std::function<void( int id )> onTrigger );
bool GlobalHotkeysSupported();
}

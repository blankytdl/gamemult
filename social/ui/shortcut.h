// Global shortcuts for the two overlays. Logic only (no widgets): the value type, validation / conflict rules, and the service that registers them
// through a HotkeyRegistrar (Windows: RegisterHotKey; tests: a fake). The rules: never silently take a shortcut from another program or from the
// other overlay, never accept a bare key, and when registration fails say why and keep what worked before.
#pragma once
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QPair>
#include <QString>
#include <functional>
#include <memory>
namespace gl::social {
// Windows modifier bits (MOD_ALT=1, MOD_CONTROL=2, MOD_SHIFT=4, MOD_WIN=8) and virtual-key codes, used on every platform so settings are portable.
enum : unsigned { ModAlt = 1, ModCtrl = 2, ModShift = 4, ModWin = 8 };
struct Shortcut {
	unsigned mods = 0, vk = 0; bool enabled = true;
	static Shortcut Make( unsigned mods, unsigned vk ) { Shortcut s; s.mods = mods; s.vk = vk; return s; }
	static Shortcut Disabled() { Shortcut s; s.enabled = false; return s; }
	bool valid() const { return vk != 0; }
	QString text() const;                                  // "Ctrl+Shift+F10", or "Disabled"
	bool sameKeys( const Shortcut &o ) const { return mods == o.mods && vk == o.vk; }
	bool operator==( const Shortcut &o ) const { return sameKeys( o ) && enabled == o.enabled; }
	QJsonObject toJson() const; static Shortcut fromJson( const QJsonValue &v, const Shortcut &fallback );   // a corrupt value falls back, it never throws or half-applies
};
unsigned VkFromQtKey( int qtKey );                         // Qt::Key_* -> Windows VK (0 = not usable as a shortcut key)
QString VkName( unsigned vk );
enum class ShortcutIssue { None, NoKey, ModifierOnly, NoModifier, Reserved, ConflictOverlay, ConflictQuit, ConflictApp, RegistrationFailed };
struct ShortcutCheck { ShortcutIssue issue = ShortcutIssue::None; QString message; bool ok() const { return issue == ShortcutIssue::None; } };
struct NamedShortcut { QString name; Shortcut s; };         // something that already owns a combination (the other overlay, the legacy quit key, other GameLink shortcuts)
ShortcutCheck ValidateShortcut( const Shortcut &s, const QList<NamedShortcut> &taken );
constexpr unsigned kDefaultGamingMods = ModCtrl | ModShift, kDefaultGamingVk = 0x79 /*F10*/, kDefaultVoiceVk = 0x78 /*F9*/, kLegacyQuitVk = 0x7A /*F11*/;
inline Shortcut DefaultGaming() { return Shortcut::Make( ModShift, 0x09 /*Tab*/ ); }   // Shift+Tab, like the Steam overlay
inline Shortcut OldDefaultGaming() { return Shortcut::Make( kDefaultGamingMods, kDefaultGamingVk ); }   // Ctrl+Shift+F10: the default before; a stored copy of it moves to the new default
// Shortcuts without Ctrl, Alt or the Windows key (Shift+Tab, Shift+letter...) are ordinary typing and navigation keys: a global hotkey would take them from every program, so these are registered only while a session is active.
inline bool GatedToSession( const Shortcut &s ) { return s.enabled && !( s.mods & ( ModCtrl | ModAlt | ModWin ) ); }
inline Shortcut DefaultVoice() { return Shortcut::Make( kDefaultGamingMods, kDefaultVoiceVk ); }
inline Shortcut LegacyQuit() { return Shortcut::Make( kDefaultGamingMods, kLegacyQuitVk ); }

class HotkeyRegistrar { public: virtual ~HotkeyRegistrar() = default; virtual bool Register( int id, const Shortcut &s, QString &err ) = 0; virtual void Unregister( int id ) = 0; };
// Owns the registrations of the overlay shortcuts. Apply() validates, then registers; a failure leaves the previous shortcut in place.
class ShortcutService {
public:
	explicit ShortcutService( HotkeyRegistrar *r ) : r_( r ) {}
	enum Id { Gaming = 1, Voice = 2, Quit = 3 };
	ShortcutCheck Apply( Id id, const Shortcut &s );          // s.enabled == false just unregisters
	Shortcut Current( Id id ) const { return cur_.value( id ); }
	QString NameOf( Id id ) const { return id == Gaming ? "Gaming Overlay" : id == Voice ? "Voice Overlay" : "Quit overlays"; }
	void SetAppShortcuts( const QList<NamedShortcut> &a ) { app_ = a; }   // other GameLink shortcuts that must not be taken
	void Release();                                           // unregister everything (exit)
	std::function<void( Id )> onTriggered;                    // the platform layer calls Trigger() when the key is pressed
	void Trigger( int id ) { if ( onTriggered && cur_.contains( Id( id ) ) ) onTriggered( Id( id ) ); }
private:
	QList<NamedShortcut> takenFor( Id id ) const;
	HotkeyRegistrar *r_; QMap<Id, Shortcut> cur_; QList<NamedShortcut> app_;
};
}

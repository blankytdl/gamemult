#include "../shortcut.h"
#include <QJsonDocument>
#include <cstdio>
using namespace gl::social;
static int g_pass = 0, g_fail = 0;
#define CHECK(x, ...) do { if ( x ) ++g_pass; else { ++g_fail; std::printf( "FAIL %s:%d  %s\n", __FILE__, __LINE__, #x ); } } while ( 0 )
struct Fake : HotkeyRegistrar { QMap<int, Shortcut> live; QList<Shortcut> foreign; int regs = 0, unregs = 0; bool Register( int id, const Shortcut &s, QString &err ) override { ++regs; for ( auto &f : foreign ) if ( f.sameKeys( s ) ) { err = "already registered by another program"; return false; } live[id] = s; return true; } void Unregister( int id ) override { ++unregs; live.remove( id ); } };
int main() {
	CHECK( DefaultGaming().text() == "Shift+Tab" && OldDefaultGaming().text() == "Ctrl+Shift+F10" && DefaultVoice().text() == "Ctrl+Shift+F9" && LegacyQuit().text() == "Ctrl+Shift+F11" && Shortcut::Disabled().text() == "Disabled" );
	CHECK( Shortcut::Make( ModCtrl | ModAlt, 'K' ).text() == "Ctrl+Alt+K" && VkFromQtKey( Qt::Key_F10 ) == 0x79 && VkFromQtKey( Qt::Key_K ) == 'K' && VkFromQtKey( Qt::Key_Shift ) == 0 && VkFromQtKey( Qt::Key_Control ) == 0 );
	// validation
	CHECK( ValidateShortcut( Shortcut::Make( 0, 0 ), {} ).issue == ShortcutIssue::NoKey ); CHECK( ValidateShortcut( Shortcut::Make( ModCtrl, 0 ), {} ).issue == ShortcutIssue::ModifierOnly ); CHECK( ValidateShortcut( Shortcut::Make( 0, 0x79 ), {} ).issue == ShortcutIssue::NoModifier, "a bare F10 would steal a game key" );
	CHECK( ValidateShortcut( Shortcut::Make( ModWin, 'L' ), {} ).issue == ShortcutIssue::Reserved && ValidateShortcut( Shortcut::Make( ModAlt, 0x09 ), {} ).issue == ShortcutIssue::Reserved && ValidateShortcut( Shortcut::Make( ModAlt, 0x73 ), {} ).issue == ShortcutIssue::Reserved && ValidateShortcut( Shortcut::Make( ModCtrl | ModAlt, 0x2E ), {} ).issue == ShortcutIssue::Reserved && ValidateShortcut( Shortcut::Make( ModCtrl | ModShift, 0x1B ), {} ).issue == ShortcutIssue::Reserved );
	CHECK( ValidateShortcut( DefaultGaming(), {} ).ok() && ValidateShortcut( Shortcut::Disabled(), {} ).ok() );
	{ auto c = ValidateShortcut( DefaultVoice(), { { "Gaming Overlay", DefaultVoice() } } ); CHECK( c.issue == ShortcutIssue::ConflictOverlay && c.message.contains( "Gaming Overlay" ) ); }
	CHECK( ValidateShortcut( LegacyQuit(), { { "Quit overlays", LegacyQuit() } } ).issue == ShortcutIssue::ConflictQuit ); CHECK( ValidateShortcut( DefaultGaming(), { { "Gaming Overlay", Shortcut::Disabled() } } ).ok(), "a disabled shortcut owns nothing" );
	// storage: round trip, corrupt values fall back
	Shortcut custom = Shortcut::Make( ModCtrl | ModAlt, 'G' ); CHECK( Shortcut::fromJson( custom.toJson(), DefaultGaming() ) == custom ); CHECK( Shortcut::fromJson( Shortcut::Disabled().toJson(), DefaultGaming() ).enabled == false );
	CHECK( Shortcut::fromJson( QJsonValue(), DefaultGaming() ) == DefaultGaming() && Shortcut::fromJson( QJsonObject{ { "mods", 99 }, { "vk", 5 }, { "enabled", true } }, DefaultGaming() ) == DefaultGaming() && Shortcut::fromJson( QJsonObject{ { "mods", 0 }, { "vk", 0x79 }, { "enabled", true } }, DefaultGaming() ) == DefaultGaming() && Shortcut::fromJson( QJsonObject{ { "mods", 2 } }, DefaultVoice() ) == DefaultVoice() );
	// service: independent shortcuts, collisions, registration failure, disable, release
	Fake reg; ShortcutService s( &reg ); int fired = 0, which = 0; s.onTriggered = [&]( ShortcutService::Id id ) { ++fired; which = id; };
	CHECK( s.Apply( ShortcutService::Gaming, DefaultGaming() ).ok() && s.Apply( ShortcutService::Voice, DefaultVoice() ).ok() && reg.live.size() == 2 );
	CHECK( s.Apply( ShortcutService::Voice, DefaultGaming() ).issue == ShortcutIssue::ConflictOverlay && s.Current( ShortcutService::Voice ) == DefaultVoice(), "the Voice Overlay cannot take the Gaming Overlay's keys, and keeps its own" );
	CHECK( s.Apply( ShortcutService::Voice, LegacyQuit() ).issue == ShortcutIssue::ConflictQuit, "F11 stays the legacy quit key" ); CHECK( s.Apply( ShortcutService::Gaming, Shortcut::Make( ModCtrl, 0x1B ) ).issue == ShortcutIssue::Reserved );
	reg.foreign.append( Shortcut::Make( ModCtrl | ModAlt, 'V' ) ); auto fail = s.Apply( ShortcutService::Voice, Shortcut::Make( ModCtrl | ModAlt, 'V' ) ); CHECK( fail.issue == ShortcutIssue::RegistrationFailed && fail.message.contains( "another program" ) && fail.message.contains( "Ctrl+Alt+V" ), "%s", qPrintable( fail.message ) );
	CHECK( s.Current( ShortcutService::Voice ) == DefaultVoice() && reg.live[ShortcutService::Voice] == DefaultVoice(), "after a failed change the previous shortcut still works" );
	CHECK( s.Apply( ShortcutService::Voice, Shortcut::Make( ModCtrl | ModAlt, 'M' ) ).ok() && reg.live[ShortcutService::Voice].text() == "Ctrl+Alt+M" && reg.live[ShortcutService::Gaming] == DefaultGaming(), "changing one never touches the other" );
	CHECK( s.Apply( ShortcutService::Gaming, Shortcut::Disabled() ).ok() && !reg.live.contains( ShortcutService::Gaming ) && reg.live.contains( ShortcutService::Voice ), "disabling one leaves the other registered" ); CHECK( s.Apply( ShortcutService::Voice, DefaultGaming() ).ok(), "a disabled shortcut frees its keys" );
	CHECK( VkFromQtKey( Qt::Key_Backtab ) == 0x09 && VkFromQtKey( Qt::Key_Tab ) == 0x09, "Shift+Tab arrives as Backtab" ); CHECK( ValidateShortcut( DefaultGaming(), {} ).ok() && GatedToSession( DefaultGaming() ) && GatedToSession( Shortcut::Make( ModShift, 'Q' ) ) && !GatedToSession( Shortcut::Make( ModCtrl, 'Q' ) ) && !GatedToSession( Shortcut::Make( ModAlt | ModShift, 'Q' ) ) && !GatedToSession( Shortcut::Disabled() ), "which keys are ordinary typing keys" );
	int regs = reg.regs; CHECK( s.Apply( ShortcutService::Voice, DefaultGaming() ).ok() && reg.regs == regs, "re-applying the same keys does nothing" );
	s.SetAppShortcuts( { { "GameLink search", Shortcut::Make( ModCtrl, 'K' ) } } ); CHECK( s.Apply( ShortcutService::Gaming, Shortcut::Make( ModCtrl, 'K' ) ).issue == ShortcutIssue::ConflictApp );
	s.Trigger( ShortcutService::Voice ); CHECK( fired == 1 && which == ShortcutService::Voice ); s.Trigger( 99 ); CHECK( fired == 1 );
	s.Release(); CHECK( reg.live.isEmpty() );
	std::printf( "shortcut_test: %d passed, %d failed\n", g_pass, g_fail ); return g_fail ? 1 : 0;
}

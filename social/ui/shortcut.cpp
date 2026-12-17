#include "shortcut.h"
#include <Qt>
namespace gl::social {
unsigned VkFromQtKey( int k ) {
	if ( k >= Qt::Key_F1 && k <= Qt::Key_F24 ) return 0x70 + unsigned( k - Qt::Key_F1 ); if ( k >= Qt::Key_A && k <= Qt::Key_Z ) return 0x41 + unsigned( k - Qt::Key_A ); if ( k >= Qt::Key_0 && k <= Qt::Key_9 ) return 0x30 + unsigned( k - Qt::Key_0 );
	switch ( k ) { case Qt::Key_Escape: return 0x1B; case Qt::Key_Tab: case Qt::Key_Backtab: return 0x09;   /* Shift+Tab arrives as Backtab */ case Qt::Key_Space: return 0x20; case Qt::Key_Return: case Qt::Key_Enter: return 0x0D; case Qt::Key_Backspace: return 0x08; case Qt::Key_Insert: return 0x2D; case Qt::Key_Delete: return 0x2E; case Qt::Key_Home: return 0x24; case Qt::Key_End: return 0x23;
		case Qt::Key_PageUp: return 0x21; case Qt::Key_PageDown: return 0x22; case Qt::Key_Left: return 0x25; case Qt::Key_Up: return 0x26; case Qt::Key_Right: return 0x27; case Qt::Key_Down: return 0x28; case Qt::Key_Pause: return 0x13; case Qt::Key_Print: return 0x2C; case Qt::Key_ScrollLock: return 0x91; default: return 0; }
}
QString VkName( unsigned v ) {
	if ( v >= 0x70 && v <= 0x87 ) return "F" + QString::number( v - 0x70 + 1 ); if ( ( v >= 0x30 && v <= 0x39 ) || ( v >= 0x41 && v <= 0x5A ) ) return QString( QChar( char( v ) ) );
	switch ( v ) { case 0x1B: return "Esc"; case 0x09: return "Tab"; case 0x20: return "Space"; case 0x0D: return "Enter"; case 0x08: return "Backspace"; case 0x2D: return "Insert"; case 0x2E: return "Delete"; case 0x24: return "Home"; case 0x23: return "End"; case 0x21: return "PageUp"; case 0x22: return "PageDown";
		case 0x25: return "Left"; case 0x26: return "Up"; case 0x27: return "Right"; case 0x28: return "Down"; case 0x13: return "Pause"; case 0x2C: return "PrintScreen"; case 0x91: return "ScrollLock"; default: return QString(); }
}
QString Shortcut::text() const {
	if ( !enabled ) return "Disabled"; if ( !vk ) return "Not set"; QStringList p; if ( mods & ModCtrl ) p << "Ctrl"; if ( mods & ModAlt ) p << "Alt"; if ( mods & ModShift ) p << "Shift"; if ( mods & ModWin ) p << "Win"; p << ( VkName( vk ).isEmpty() ? QString( "Key 0x%1" ).arg( vk, 2, 16 ) : VkName( vk ) ); return p.join( "+" );
}
QJsonObject Shortcut::toJson() const { QJsonObject o; o["enabled"] = enabled; o["mods"] = int( mods ); o["vk"] = int( vk ); return o; }
Shortcut Shortcut::fromJson( const QJsonValue &v, const Shortcut &fb ) {
	if ( !v.isObject() ) return fb; auto o = v.toObject(); int m = o["mods"].toInt( -1 ), k = o["vk"].toInt( -1 ); auto en = o["enabled"]; if ( m < 0 || m > 15 || k < 0 || k > 255 || !en.isBool() ) return fb;
	Shortcut s = Make( unsigned( m ), unsigned( k ) ); s.enabled = en.toBool(); if ( s.enabled && ValidateShortcut( s, {} ).issue != ShortcutIssue::None ) return fb; return s;   // a stored shortcut that breaks today's rules is not applied
}
ShortcutCheck ValidateShortcut( const Shortcut &s, const QList<NamedShortcut> &taken ) {
	auto bad = []( ShortcutIssue i, const QString &m ) { ShortcutCheck c; c.issue = i; c.message = m; return c; }; if ( !s.enabled ) return {};
	if ( !s.vk ) return bad( s.mods ? ShortcutIssue::ModifierOnly : ShortcutIssue::NoKey, s.mods ? "Press a key together with the modifiers (Ctrl, Alt, Shift)." : "Press the key combination you want to use." );
	if ( !s.mods ) return bad( ShortcutIssue::NoModifier, "Use at least one of Ctrl, Alt or Shift with the key, so normal typing and game controls are not captured." );
	if ( s.mods & ModWin ) return bad( ShortcutIssue::Reserved, "Combinations with the Windows key are reserved by Windows. Choose one with Ctrl, Alt or Shift." );
	struct R { unsigned m, v; const char *why; }; static const R res[] = { { ModCtrl | ModAlt, 0x2E, "Ctrl+Alt+Delete is reserved by Windows." }, { ModAlt, 0x09, "Alt+Tab switches windows." }, { ModAlt, 0x1B, "Alt+Esc switches windows." }, { ModAlt, 0x73, "Alt+F4 closes windows." }, { ModCtrl, 0x1B, "Ctrl+Esc opens the Start menu." },
		{ ModCtrl | ModShift, 0x1B, "Ctrl+Shift+Esc opens Task Manager." }, { ModAlt, 0x20, "Alt+Space opens the window menu." }, { ModCtrl | ModAlt, 0x09, "Ctrl+Alt+Tab is reserved by Windows." }, { ModAlt | ModShift, 0x09, "Alt+Shift+Tab switches windows." } };
	for ( auto &r : res ) if ( s.mods == r.m && s.vk == r.v ) return bad( ShortcutIssue::Reserved, r.why );
	for ( auto &t : taken ) if ( t.s.enabled && t.s.sameKeys( s ) ) { auto issue = t.name == "Quit overlays" ? ShortcutIssue::ConflictQuit : t.name.contains( "Overlay" ) ? ShortcutIssue::ConflictOverlay : ShortcutIssue::ConflictApp; return bad( issue, QString( "%1 is already used by %2. Choose a different combination." ).arg( s.text(), t.name ) ); }
	return {};
}
QList<NamedShortcut> ShortcutService::takenFor( Id id ) const {
	QList<NamedShortcut> t = app_; for ( auto it = cur_.begin(); it != cur_.end(); ++it ) if ( it.key() != id ) t.append( { NameOf( it.key() ), it.value() } );
	if ( !cur_.contains( Quit ) ) t.append( { "Quit overlays", LegacyQuit() } ); return t;   // the legacy quit key stays reserved even before it is registered
}
ShortcutCheck ShortcutService::Apply( Id id, const Shortcut &s ) {
	if ( !s.enabled ) { if ( cur_.contains( id ) ) r_->Unregister( id ); cur_[id] = s; return {}; }
	ShortcutCheck c = ValidateShortcut( s, takenFor( id ) ); if ( !c.ok() ) return c;
	if ( cur_.contains( id ) && cur_[id].enabled && cur_[id].sameKeys( s ) ) return {};              // nothing to change
	Shortcut prev = cur_.value( id, Shortcut::Disabled() ); QString err; if ( prev.enabled ) r_->Unregister( id );
	if ( !r_->Register( id, s, err ) ) {                                                              // another program owns it: say so, restore what worked, never override
		if ( prev.enabled ) { QString e2; r_->Register( id, prev, e2 ); }
		ShortcutCheck f; f.issue = ShortcutIssue::RegistrationFailed; f.message = QString( "%1 could not be registered%2. Another application is probably using it; choose a different combination." ).arg( s.text(), err.isEmpty() ? QString() : " (" + err + ")" ); return f;
	}
	cur_[id] = s; return {};
}
void ShortcutService::Release() { for ( auto it = cur_.begin(); it != cur_.end(); ++it ) if ( it.value().enabled ) r_->Unregister( it.key() ); cur_.clear(); }
}

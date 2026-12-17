// Settings widgets for the two overlays: a key-capture control (press the combination, see it, Save / Cancel / Reset / Disable; nobody types shortcut
// strings) and a panel with one independent section per overlay.
#pragma once
#include "overlays.h"
#include <QLabel>
#include <QPushButton>
#include <QWidget>
namespace gl::social {
class ShortcutCapture : public QWidget {
	Q_OBJECT
public:
	ShortcutCapture( const QString &title, const Shortcut &current, const Shortcut &def, QWidget *parent = nullptr );
	std::function<ShortcutCheck( const Shortcut & )> validator;               // conflicts with the other overlay, the legacy quit key, reserved keys, other programs
	Shortcut value() const { return saved_; } Shortcut candidate() const { return cand_; } bool capturing() const { return capturing_; }
	QPushButton *changeButton() { return change_; } QPushButton *saveButton() { return save_; } QPushButton *cancelButton() { return cancel_; } QPushButton *resetButton() { return reset_; } QPushButton *disableButton() { return disable_; } QString displayText() const { return disp_->text(); } QString messageText() const { return msg_->text(); }
	void setValue( const Shortcut &s );
signals:
	void saved( const Shortcut &s );
protected:
	bool event( QEvent * ) override; bool focusNextPrevChild( bool ) override;   // while capturing: Tab and Shift+Tab are keys to record, not focus movement; dialog shortcuts must not steal chords
	void keyPressEvent( QKeyEvent * ) override; void keyReleaseEvent( QKeyEvent * ) override; void focusOutEvent( QFocusEvent * ) override;
private:
	void show_( const Shortcut &s ); void evaluate(); void stop( bool revert );
	Shortcut saved_, def_, cand_; bool capturing_ = false; unsigned liveMods_ = 0; QLabel *disp_, *msg_; QPushButton *change_, *save_, *cancel_, *reset_, *disable_; QString title_;
};
class OverlaySettingsPanel : public QWidget {
	Q_OBJECT
public:
	OverlaySettingsPanel( OverlayManager *m, ChatBackend *b, QWidget *parent = nullptr );
	ShortcutCapture *capture( OverlayKind k ) { return k == OverlayKind::Gaming ? gcap_ : vcap_; }
private:
	QWidget *section( OverlayKind k, const QString &title, const QString &blurb, ShortcutCapture *&cap ); OverlayManager *m_; ChatBackend *b_; ShortcutCapture *gcap_ = nullptr, *vcap_ = nullptr;
};
}

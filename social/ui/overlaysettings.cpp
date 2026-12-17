#include "overlaysettings.h"
#include "hotkeys.h"
#include <QCheckBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QSlider>
#include <QVBoxLayout>
namespace gl::social {
ShortcutCapture::ShortcutCapture( const QString &title, const Shortcut &cur, const Shortcut &def, QWidget *p ) : QWidget( p ), saved_( cur ), def_( def ), cand_( cur ), title_( title ) {
	auto *v = new QVBoxLayout( this ); v->setContentsMargins( 0, 0, 0, 0 ); auto *row = new QHBoxLayout; row->addWidget( new QLabel( title ) ); disp_ = new QLabel; disp_->setObjectName( "shortcutDisplay" ); disp_->setStyleSheet( "background:#1e1f22;color:#f2f3f5;border-radius:5px;padding:5px 10px;font-weight:600" ); disp_->setMinimumWidth( 150 ); disp_->setAccessibleName( title + " shortcut" ); row->addWidget( disp_ ); change_ = new QPushButton( "Change…" ); row->addWidget( change_ ); row->addStretch(); v->addLayout( row );
	auto *r2 = new QHBoxLayout; save_ = new QPushButton( "Save" ); cancel_ = new QPushButton( "Cancel" ); reset_ = new QPushButton( "Reset to default" ); disable_ = new QPushButton( "Disable shortcut" ); for ( auto *b : { save_, cancel_, reset_, disable_ } ) r2->addWidget( b ); r2->addStretch(); v->addLayout( r2 ); msg_ = new QLabel; msg_->setWordWrap( true ); msg_->setObjectName( "shortcutMessage" ); v->addWidget( msg_ );
	setFocusPolicy( Qt::StrongFocus ); save_->setEnabled( false ); cancel_->setEnabled( false );
	connect( change_, &QPushButton::clicked, this, [this] { capturing_ = true; liveMods_ = 0; cand_ = saved_; disp_->setText( "Press the keys…" ); msg_->setText( "Hold the modifiers (Ctrl, Alt, Shift) and press a key." ); msg_->setStyleSheet( "color:#9aa0aa" ); cancel_->setEnabled( true ); save_->setEnabled( false ); setFocus(); } );
	connect( cancel_, &QPushButton::clicked, this, [this] { stop( true ); } );
	connect( save_, &QPushButton::clicked, this, [this] { ShortcutCheck c = validator ? validator( cand_ ) : ShortcutCheck(); if ( !c.ok() ) { msg_->setText( c.message ); msg_->setStyleSheet( "color:#f2a65a" ); return; } saved_ = cand_; stop( false ); emit saved( saved_ ); } );   // saved only if the real registration succeeded
	connect( reset_, &QPushButton::clicked, this, [this] { cand_ = def_; evaluate(); show_( cand_ ); cancel_->setEnabled( true ); } );
	connect( disable_, &QPushButton::clicked, this, [this] { cand_ = Shortcut::Disabled(); evaluate(); show_( cand_ ); cancel_->setEnabled( true ); } );
	show_( saved_ );
}
void ShortcutCapture::setValue( const Shortcut &s ) { saved_ = cand_ = s; capturing_ = false; show_( s ); save_->setEnabled( false ); cancel_->setEnabled( false ); msg_->clear(); }
void ShortcutCapture::show_( const Shortcut &s ) { disp_->setText( s.text() ); }
void ShortcutCapture::evaluate() { ShortcutCheck c = validator ? validator( cand_ ) : ValidateShortcut( cand_, {} ); save_->setEnabled( c.ok() && !( cand_ == saved_ ) ); msg_->setText( c.ok() ? ( cand_.enabled ? QString( "Press Save to use %1." ).arg( cand_.text() ) : QString( "The overlay stays available from its in-app button." ) ) : c.message ); msg_->setStyleSheet( c.ok() ? "color:#7fd18b" : "color:#f2a65a" ); }   // the conflict is explained BEFORE saving; nothing is taken silently
void ShortcutCapture::stop( bool revert ) { capturing_ = false; if ( revert ) cand_ = saved_; show_( saved_ ); save_->setEnabled( false ); cancel_->setEnabled( false ); if ( revert ) msg_->clear(); }
void ShortcutCapture::keyPressEvent( QKeyEvent *e ) {
	if ( !capturing_ ) { QWidget::keyPressEvent( e ); return; } int k = e->key(); unsigned mods = 0; Qt::KeyboardModifiers m = e->modifiers(); if ( k == Qt::Key_Backtab ) { k = Qt::Key_Tab; m |= Qt::ShiftModifier; }   /* Shift+Tab is delivered as Backtab */ if ( k == Qt::Key_Control ) m |= Qt::ControlModifier; else if ( k == Qt::Key_Shift ) m |= Qt::ShiftModifier; else if ( k == Qt::Key_Alt ) m |= Qt::AltModifier; else if ( k == Qt::Key_Meta ) m |= Qt::MetaModifier;   /* some platforms report the key being pressed only in the key, not the modifier state */ if ( m & Qt::ControlModifier ) mods |= ModCtrl; if ( m & Qt::AltModifier ) mods |= ModAlt; if ( m & Qt::ShiftModifier ) mods |= ModShift; if ( m & Qt::MetaModifier ) mods |= ModWin;
	if ( k == Qt::Key_Escape && !mods ) { stop( true ); return; }
	if ( k == Qt::Key_Control || k == Qt::Key_Shift || k == Qt::Key_Alt || k == Qt::Key_Meta ) { liveMods_ = mods; QStringList p; if ( mods & ModCtrl ) p << "Ctrl"; if ( mods & ModAlt ) p << "Alt"; if ( mods & ModShift ) p << "Shift"; if ( mods & ModWin ) p << "Win"; disp_->setText( p.join( "+" ) + "+…" ); return; }   // show the modifiers as they are held
	unsigned vk = VkFromQtKey( k ); if ( !vk ) { msg_->setText( "That key cannot be used as a shortcut." ); msg_->setStyleSheet( "color:#f2a65a" ); return; }
	cand_ = Shortcut::Make( mods, vk ); show_( cand_ ); evaluate(); capturing_ = false; cancel_->setEnabled( true );   // the exact keys are displayed, then Save / Cancel
}
bool ShortcutCapture::event( QEvent *e ) { if ( capturing_ && e->type() == QEvent::ShortcutOverride ) { e->accept(); return true; } return QWidget::event( e ); }
bool ShortcutCapture::focusNextPrevChild( bool next ) { if ( capturing_ ) return false; return QWidget::focusNextPrevChild( next ); }
void ShortcutCapture::keyReleaseEvent( QKeyEvent *e ) { QWidget::keyReleaseEvent( e ); }
void ShortcutCapture::focusOutEvent( QFocusEvent *e ) { QWidget::focusOutEvent( e ); }
QWidget *OverlaySettingsPanel::section( OverlayKind k, const QString &title, const QString &blurb, ShortcutCapture *&cap ) {
	auto *g = new QGroupBox( title ); g->setObjectName( k == OverlayKind::Gaming ? "gamingSection" : "voiceSection" ); auto *v = new QVBoxLayout( g ); auto *about = new QLabel( blurb ); about->setWordWrap( true ); about->setStyleSheet( "color:#9aa0aa" ); v->addWidget( about );
	Settings s = b_->settings(); const OverlayWin &w = k == OverlayKind::Gaming ? s.gaming : s.voiceOverlay; auto *en = new QCheckBox( "Enable the " + title ); en->setObjectName( "enable" ); en->setChecked( w.enabled ); v->addWidget( en ); connect( en, &QCheckBox::toggled, this, [this, k]( bool on ) { m_->setEnabled( k, on ); } );
	cap = new ShortcutCapture( "Show / hide shortcut", w.hotkey, k == OverlayKind::Gaming ? DefaultGaming() : DefaultVoice() ); cap->validator = [this, k]( const Shortcut &sc ) { Settings cs = b_->settings(); const OverlayWin &other = k == OverlayKind::Gaming ? cs.voiceOverlay : cs.gaming; QList<NamedShortcut> taken = { { k == OverlayKind::Gaming ? "Voice Overlay" : "Gaming Overlay", other.hotkey }, { "Quit overlays", LegacyQuit() } }; return ValidateShortcut( sc, taken ); };
	connect( cap, &ShortcutCapture::saved, this, [this, k, cap]( const Shortcut &sc ) { ShortcutCheck c = m_->setShortcut( k, sc ); if ( !c.ok() ) { cap->setValue( k == OverlayKind::Gaming ? b_->settings().gaming.hotkey : b_->settings().voiceOverlay.hotkey ); emit m_->message( c.message ); } } ); v->addWidget( cap );
	if ( !GlobalHotkeysSupported() ) { auto *n = new QLabel( "Global shortcuts need Windows. The overlay can still be shown and hidden from its in-app button." ); n->setWordWrap( true ); n->setStyleSheet( "color:#f2a65a" ); v->addWidget( n ); }
	auto *op = new QSlider( Qt::Horizontal ); op->setRange( 30, 100 ); op->setValue( int( w.opacity * 100 ) ); op->setObjectName( "opacity" ); auto *sz = new QSlider( Qt::Horizontal ); sz->setRange( 70, 200 ); sz->setValue( int( w.scale * 100 ) ); sz->setObjectName( "size" ); auto *cp = new QCheckBox( "Compact mode" ); cp->setObjectName( "compact" ); cp->setChecked( w.compact );
	auto edit = [this, k]( std::function<void( OverlayWin & )> f ) { Settings st = b_->settings(); f( k == OverlayKind::Gaming ? st.gaming : st.voiceOverlay ); b_->setSettings( st ); m_->apply(); };
	connect( op, &QSlider::valueChanged, this, [edit]( int v2 ) { edit( [v2]( OverlayWin &o ) { o.opacity = v2 / 100.0; } ); } ); connect( sz, &QSlider::valueChanged, this, [edit]( int v2 ) { edit( [v2]( OverlayWin &o ) { o.scale = v2 / 100.0; } ); } ); connect( cp, &QCheckBox::toggled, this, [edit]( bool c ) { edit( [c]( OverlayWin &o ) { o.compact = c; } ); } );
	auto *r1 = new QHBoxLayout; r1->addWidget( new QLabel( "Opacity" ) ); r1->addWidget( op ); v->addLayout( r1 ); auto *r2 = new QHBoxLayout; r2->addWidget( new QLabel( "Size" ) ); r2->addWidget( sz ); v->addLayout( r2 ); v->addWidget( cp ); return g;
}
OverlaySettingsPanel::OverlaySettingsPanel( OverlayManager *m, ChatBackend *b, QWidget *p ) : QWidget( p ), m_( m ), b_( b ) {
	auto *v = new QVBoxLayout( this ); v->setContentsMargins( 0, 0, 0, 0 );
	v->addWidget( section( OverlayKind::Gaming, "Gaming Overlay", "Online friends, your session, a Join button and measured ping. Useful with or without a call. It is an ordinary window on top of windowed or borderless games: it does not touch the game, and exclusive full-screen games may hide it.", gcap_ ) );
	v->addWidget( section( OverlayKind::Voice, "Voice Overlay", "Only the people in your current call, with a ring around each picture that lights while they really speak. Appears with the call and disappears when it ends. Off by default.", vcap_ ) );
	auto *rp = new QPushButton( "Restore overlay positions" ); rp->setObjectName( "restorePositions" ); connect( rp, &QPushButton::clicked, this, [this] { m_->restorePositions(); } ); v->addWidget( rp ); auto *note = new QLabel( "Ctrl+Shift+F11 hides both overlays for this session (legacy shortcut)." ); note->setStyleSheet( "color:#9aa0aa" ); v->addWidget( note );
}
}

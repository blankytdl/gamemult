// The two overlays. Both are ordinary top-most windows of the chat process (no injection, no graphics hooks, no access to any game): a Gaming Overlay
// (friends, session, join, ping) and a Voice Overlay (call participants with a live microphone ring). They share ONE backend (identity, call, friends
// data) and nothing else: separate settings, shortcuts, windows and visibility. Exclusive-fullscreen games may hide them (documented).
#pragma once
#include <QHash>
#include "backend.h"
#include "shortcut.h"
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <memory>
namespace gl::social {
enum class OverlayKind { Gaming, Voice };
enum class Ring { Speaking, Idle, Muted, Deafened, Disconnected };
Ring RingOf( const VoiceUser &u );                                          // from the REAL speaking state (VAD with hysteresis) and the real mute/deafen/connection state; never a timer
QString RingText( Ring r );                                                // text for tooltips and screen readers: colour is never the only signal
QRect ClampToScreens( const QRect &want, const QList<QRect> &screens );    // a window that fell off a removed monitor comes back fully inside one
QRect SafePlacement( const QRect &want, const QRect &other, const QRect &screen );   // never on top of the other overlay
enum class Hit { Transparent, Drag, Control };
// ---- shared window behaviour: frameless, translucent, non-activating, movable, remembers where it is
class OverlayBase : public QWidget {
	Q_OBJECT
public:
	OverlayBase( ChatBackend *b, OverlayKind k );
	virtual Hit hitTest( const QPoint &p ) const = 0;                       // click-through everywhere except the pieces the user can use
	OverlayKind kind() const { return kind_; } void applyLook( const OverlayWin &w );   // opacity, scale, compact
	double scale() const { return scale_; } bool compact() const { return compact_; }
signals:
	void moved(); void hideRequested(); void scaleWanted( double scale ); void compactWanted( bool compact );
protected:
	void mousePressEvent( QMouseEvent * ) override; void mouseMoveEvent( QMouseEvent * ) override; void mouseReleaseEvent( QMouseEvent * ) override; void wheelEvent( QWheelEvent * ) override;
	bool nativeEvent( const QByteArray &type, void *msg, qintptr *res ) override;
	virtual void control( const QPoint &p ) = 0;                            // a click on a control
	virtual void relayout() = 0; virtual QString tipAt( const QPoint & ) const { return QString(); } bool event( QEvent *e ) override;
	ChatBackend *b_; OverlayKind kind_; double scale_ = 1.0; bool compact_ = false; QPoint dragFrom_; bool dragging_ = false; QPoint pressPos_;
};
class VoiceOverlay : public OverlayBase {
	Q_OBJECT
public:
	explicit VoiceOverlay( ChatBackend *b );
	Hit hitTest( const QPoint &p ) const override; QString summary() const;   // "Alice: speaking; Bob: muted" (also the accessible description)
	struct TileInfo { QRect r; QString id; Ring ring; QString name; }; QList<TileInfo> tiles() const { return tiles_; } QRect micButton() const { return mic_; } QRect deafButton() const { return deaf_; } QRect hideButton() const { return hide_; }
	bool ringPulsing() const { return pulse_.isActive(); }
protected:
	void paintEvent( QPaintEvent * ) override; void control( const QPoint &p ) override; void relayout() override;
private:
	void refresh(); QList<TileInfo> tiles_; QRect mic_, deaf_, hide_, grip_; QTimer pulse_; double phase_ = 0;
};
class GamingOverlay : public OverlayBase {
	Q_OBJECT
public:
	explicit GamingOverlay( ChatBackend *b );
	Hit hitTest( const QPoint &p ) const override;
	struct Row { QRect r, join, invite; QString key, name, status, reason, inviteReason, pingText; bool enabled = false, inviteEnabled = false, invited = false; }; QList<Row> rows() const { return rows_; } /* rows(): online friends, each with Join and Invite */
	struct Section { QRect r; QString text; }; QList<Section> sections() const { return sections_; } QList<Row> offlineRows() const { return offline_; } QString hint() const { return hint_; } /* Steam-style groups (In game / Online / Offline), and the footer that names the shortcut */ QString header() const { return head_; } QString sessionLine() const { return sess_; } QString pingLine() const { return ping_; }
	QRect expandButton() const { return exp_; } bool expanded() const { return !compact_; }
protected:
	void paintEvent( QPaintEvent * ) override; void control( const QPoint &p ) override; void relayout() override;
private:
	void refresh(); QList<Row> rows_, offline_; QList<Section> sections_; QHash<QString, qint64> invitedAt_; QRect exp_, details_, hintR_; QString head_, sess_, ping_, hint_; bool showDetails_ = false; int hidden_ = 0;
};
// ---- owns both windows, their shortcuts and visibility. One instance per process.
class OverlayManager : public QObject {
	Q_OBJECT
public:
	using RegistrarFactory = std::function<std::unique_ptr<HotkeyRegistrar>( std::function<void( int )> onTrigger )>;
	OverlayManager( ChatBackend *b, RegistrarFactory makeRegistrar, QObject *parent = nullptr );
	~OverlayManager() override;
	void apply();                                                           // re-read the settings: register shortcuts, show/hide, move, restyle
	ShortcutCheck setShortcut( OverlayKind k, const Shortcut &s );        // validates, registers, then saves; a failure changes nothing
	void setEnabled( OverlayKind k, bool on );
	void toggle( OverlayKind k );                                          // what the shortcut and the in-app buttons do: show/hide without changing any setting
	bool shown( OverlayKind k ) const;                                     // is it visible on screen right now
	bool wantedVisible( OverlayKind k ) const { return k == OverlayKind::Gaming ? gamingShown_ : voiceShown_; }
	void restorePositions();                                               // back to a safe default spot on a screen that exists
	void quitForSession();                                                 // the legacy Ctrl+Shift+F11: hide both until the user turns one on again
	GamingOverlay *gaming() { return gaming_; } VoiceOverlay *voice() { return voice_; } ShortcutService *shortcuts() { return &svc_; }
	static int liveInstances() { return instances_; }
signals:
	void message( const QString &text );                                   // conflicts and registration failures, in words
	void visibilityChanged();
private:
	void place( OverlayBase *w, const OverlayWin &s, bool force ); void commit( OverlayKind k ); void syncVisibility(); void registerAll(); OverlayWin &cfg( Settings &s, OverlayKind k ) const;
	std::unique_ptr<HotkeyRegistrar> reg_; ChatBackend *b_; ShortcutService svc_; GamingOverlay *gaming_; VoiceOverlay *voice_; bool gamingShown_ = true, voiceShown_ = true, quit_ = false, lastIn_ = false; static inline int instances_ = 0;
};
}

// Discord-style call screen: dark stage with participant tiles (green ring while someone speaks), a big "LIVE" screen-share tile with a
// strip of participants below it, and a round-button control bar (mute, deafen, camera, share with quality menu, disconnect).
#pragma once
#include "backend.h"
#include "widgets.h"
#include <QDialog>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QWidget>
namespace gl::social {
class VoiceView : public QWidget {
	Q_OBJECT
public:
	explicit VoiceView( ChatBackend *b, QWidget *parent = nullptr );
	void setTitle( const QString &t ) { title_ = t; update(); }
	void setRoom( const Room &r ) { roomId_ = r.id; title_ = r.title; roomPfp_ = r.pfp; update(); }   // the SAME room picture and title as the chat header and the chat list
	void showDiagnostics();
	QString roomId() const { return roomId_; } QPixmap roomPicture() const { return roomPfp_; } QString title() const { return title_; }
	IconButton *micMenuButton() { return micMenu_; }
	void refresh();
	// full-screen viewing: the shared screen takes the whole stage, the other tiles are hidden (NOT removed from the call: their audio goes on); the host window also hides its side panels
	bool fullscreen() const { return fs_; } void setFullscreen( bool on ); QPushButton *fullscreenButton() { return fsBtn_; } QPushButton *exitFullscreenButton() { return exitFs_; } QPushButton *pauseButton() { return pause_; } QPushButton *overlayButton() { return overlayBtn_; }
	bool shareTileVisible() const { for ( auto &t : tiles_ ) if ( t.stream ) return true; return false; } QList<QString> visibleTileIds() const { QList<QString> v; for ( auto &t : tiles_ ) v << t.userId + ( t.stream ? "#screen" : "" ); return v; }
signals:
	void fullscreenChanged( bool on ); void overlayToggleRequested();   // the in-call control for the Voice Overlay
	void leaveRequested();
	void chatToggled( bool shown );
protected:
	void contextMenuEvent( QContextMenuEvent * ) override;
	void keyPressEvent( QKeyEvent * ) override; void mouseDoubleClickEvent( QMouseEvent * ) override;
	void paintEvent( QPaintEvent * ) override; void resizeEvent( QResizeEvent * ) override; void mouseReleaseEvent( QMouseEvent * ) override;
private:
	friend struct FsStripHelper;
	struct Tile { QRect r; QString userId; bool stream = false; };
	void layoutTiles( const QList<VoiceUser> &users, QRect stage ); void drawTile( QPainter &p, const Tile &t, const VoiceUser &u );
	void micMenu(); void tileMenu( const QString &userId, const QPoint &global );
	void shareMenu(); void applyShare( ShareRes r, int fps ); void chooseSource(); bool confirmSource( const ShareSource &s );
	QPushButton *overlayBtn_ = nullptr; bool fs_ = false; QPushButton *fsBtn_ = nullptr, *exitFs_ = nullptr, *pause_ = nullptr;
	ChatBackend *b_; QString title_, focus_; QList<Tile> tiles_; QString roomId_; QPixmap roomPfp_; float level_ = -120; QPointer<QDialog> diag_; IconButton *micMenu_, *mic_, *deaf_, *cam_, *share_, *quality_, *leave_, *chat_;
};
}

#include "voiceview.h"
#include "paint.h"
#include <QActionGroup>
#include <QKeyEvent>
#include <QMessageBox>
#include <QScreen>
#include <QGuiApplication>
#include <QContextMenuEvent>
#include <QHeaderView>
#include <QLabel>
#include <QSlider>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QWidgetAction>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
namespace gl::social {
VoiceView::VoiceView( ChatBackend *b, QWidget *parent ) : QWidget( parent ), b_( b ) {
	using namespace theme;
	auto mk = [&]( Icon i, int sz ) { auto *x = new IconButton( i, sz, this ); x->setColors( btn, btnHover, text ); return x; };
	mic_ = mk( Icon::Mic, 56 ); deaf_ = mk( Icon::Headphones, 56 ); cam_ = mk( Icon::Camera, 56 ); share_ = mk( Icon::Screen, 56 ); quality_ = mk( Icon::Back, 28 ); micMenu_ = mk( Icon::Back, 28 ); leave_ = mk( Icon::PhoneHangup, 56 ); chat_ = mk( Icon::Users, 40 ); chat_->setCheckable( true );
	leave_->setColors( danger, danger.lighter( 115 ), Qt::white ); quality_->setColors( btn, btnHover, text ); quality_->setToolTip( "Screen share quality" ); chat_->setToolTip( "Show or hide the chat" ); cam_->setToolTip( "Camera (coming later)" ); cam_->setEnabled( false );
	mic_->setToolTip( "Mute" ); deaf_->setToolTip( "Deafen" ); share_->setToolTip( "Share your screen" ); leave_->setToolTip( "Disconnect" ); chat_->setColors( Qt::transparent, btnHover, dim );
	connect( mic_, &QAbstractButton::clicked, this, [this] { b_->setMuted( !b_->muted() ); } ); connect( deaf_, &QAbstractButton::clicked, this, [this] { b_->setDeafened( !b_->deafened() ); } );
	fsBtn_ = new QPushButton( "Full screen", this ); fsBtn_->setObjectName( "fullscreenButton" ); exitFs_ = new QPushButton( "Exit full screen (Esc)", this ); exitFs_->setObjectName( "exitFullscreenButton" ); pause_ = new QPushButton( "Pause sharing", this ); pause_->setObjectName( "pauseShareButton" ); overlayBtn_ = new QPushButton( "Voice overlay", this ); overlayBtn_->setObjectName( "overlayToggleButton" ); overlayBtn_->setToolTip( "Show or hide the Voice Overlay (turn it on in Settings first)" ); overlayBtn_->hide(); connect( overlayBtn_, &QPushButton::clicked, this, [this] { emit overlayToggleRequested(); } );
	for ( auto *pb : { fsBtn_, exitFs_, pause_, overlayBtn_ } ) { pb->setCursor( Qt::PointingHandCursor ); pb->setStyleSheet( "QPushButton{background:#2b2d31;color:#f2f3f5;border:0;border-radius:6px;padding:6px 12px;font-weight:600} QPushButton:hover{background:#3a3d44}" ); pb->hide(); }
	setFocusPolicy( Qt::StrongFocus ); connect( fsBtn_, &QPushButton::clicked, this, [this] { setFullscreen( true ); } ); connect( exitFs_, &QPushButton::clicked, this, [this] { setFullscreen( false ); } ); connect( pause_, &QPushButton::clicked, this, [this] { b_->pauseShare( !b_->sharePaused() ); refresh(); } );
	connect( b_, &ChatBackend::videoFrame, this, [this]( const QString & ) { update(); } ); connect( b_, &ChatBackend::shareChanged, this, [this] { refresh(); } );
	connect( share_, &QAbstractButton::clicked, this, [this] { if ( b_->sharing() ) b_->stopShare(); else chooseSource(); } ); /* never captures until a source has been chosen and confirmed */ connect( quality_, &QAbstractButton::clicked, this, [this] { shareMenu(); } );
	connect( leave_, &QAbstractButton::clicked, this, &VoiceView::leaveRequested ); connect( chat_, &QAbstractButton::toggled, this, &VoiceView::chatToggled );
	micMenu_->setColors( btn, btnHover, text ); micMenu_->setToolTip( "Microphone and speaker" ); connect( micMenu_, &QAbstractButton::clicked, this, [this] { micMenu(); } );
	connect( b_, &ChatBackend::inputLevel, this, [this]( float db ) { level_ = db; update( mic_->x(), mic_->y() + mic_->height(), mic_->width(), 12 ); } ); connect( b_, &ChatBackend::audioDevicesChanged, this, [this] { refresh(); } );
	connect( b_, &ChatBackend::voiceChanged, this, [this] { refresh(); } ); refresh();
}
void VoiceView::applyShare( ShareRes r, int fps ) { b_->setShareQuality( r, fps ); refresh(); }   // while sharing this changes the live stream at a keyframe; the maximum still wins
void VoiceView::shareMenu() {
	Settings s = b_->settings(); QMenu m( this ); m.setStyleSheet( "QMenu{background:#111214;color:#f2f3f5;border:1px solid #1e1f22;padding:6px;border-radius:8px} QMenu::item{padding:7px 24px;border-radius:5px} QMenu::item:selected{background:#4752c4} QMenu::item:disabled{color:#6b6f78} QMenu::separator{height:1px;background:#2b2d31;margin:5px 4px} QMenu::section{color:#80848e;padding:4px 10px}" );
	ShareInfo si = b_->shareInfo(); if ( si.sending ) { QString t = si.paused ? "Sharing is paused" : si.w ? QString( "Sending %1x%2 · %3 fps%4" ).arg( si.w ).arg( si.h ).arg( si.fps >= 0 ? QString::number( si.fps, 'f', 0 ) : QString( "…" ) ).arg( si.limitedByCap ? " (limited by your maximum)" : "" ) : QString( "Starting…" ); m.addAction( t )->setEnabled( false ); }
	auto capH = []( ShareRes r ) { switch ( r ) { case ShareRes::P480: return 480; case ShareRes::P720: return 720; case ShareRes::P1080: return 1080; case ShareRes::P1440: return 1440; default: return 0; } };
	m.addSection( "Stream resolution" ); auto *rg = new QActionGroup( &m ); int cap = capH( s.shareMaxRes ); ShareRes eff = b_->effectiveShareRes();
	for ( ShareRes r : { ShareRes::P480, ShareRes::P720, ShareRes::P1080, ShareRes::P1440, ShareRes::Source } ) { int h = capH( r ); bool over = cap > 0 && ( h == 0 || h > cap ); QAction *a = m.addAction( ResLabel( r ) + ( over ? QString( "  (above your maximum)" ) : QString() ) ); a->setCheckable( true ); a->setChecked( eff == r ); a->setEnabled( !over ); a->setActionGroup( rg ); a->setData( int( r ) ); }   // the menu only shows the cap; the cap itself is enforced in the encoder path
	m.addSection( "Maximum stream resolution (a hard ceiling)" ); auto *cg = new QActionGroup( &m ); for ( ShareRes r : { ShareRes::P480, ShareRes::P720, ShareRes::P1080, ShareRes::P1440, ShareRes::Source } ) { QAction *a = m.addAction( r == ShareRes::Source ? QString( "No ceiling (Source)" ) : ResLabel( r ) ); a->setCheckable( true ); a->setChecked( s.shareMaxRes == r ); a->setActionGroup( cg ); a->setData( 2000 + int( r ) ); }
	m.addSection( "Frame rate" ); auto *fg = new QActionGroup( &m ); for ( int f : { 15, 30, 60 } ) { QAction *a = m.addAction( QString::number( f ) + " fps" ); a->setCheckable( true ); a->setChecked( s.shareFps == f ); a->setActionGroup( fg ); a->setData( 1000 + f ); }
	m.addSeparator(); QAction *cur = m.addAction( "Show mouse cursor" ); cur->setCheckable( true ); cur->setChecked( s.shareCursor ); cur->setData( 3000 ); QAction *nt = m.addAction( "Hide GameLink notifications while sharing" ); nt->setCheckable( true ); nt->setChecked( s.shareHideNotifications ); nt->setData( 3001 );
	QAction *c = m.exec( quality_->mapToGlobal( QPoint( 0, -m.sizeHint().height() - 6 ) ) ); if ( !c ) return; int v = c->data().toInt();
	if ( v >= 3000 ) { if ( v == 3000 ) b_->setShareCursor( c->isChecked() ); else { Settings n = b_->settings(); n.shareHideNotifications = c->isChecked(); b_->setSettings( n ); } }
	else if ( v >= 2000 ) b_->setShareMaxRes( ShareRes( v - 2000 ) ); else if ( v >= 1000 ) applyShare( s.shareRes, v - 1000 ); else applyShare( ShareRes( v ), s.shareFps ); refresh();
}
bool VoiceView::confirmSource( const ShareSource &src ) {
	Settings s = b_->settings(); QMessageBox mb( this ); mb.setIcon( QMessageBox::Question ); mb.setWindowTitle( "Share your screen" ); QString res = ResLabel( b_->effectiveShareRes() ), cap = s.shareMaxRes == ShareRes::Source ? QString( "no ceiling" ) : ResLabel( s.shareMaxRes );
	mb.setText( QString( "Share %1 with everyone in this call?" ).arg( src.name ) ); QString info = QString( "They will all see the same picture, sent at %1 (your maximum is %2) and %3 fps. You can pause or stop at any time." ).arg( res, cap ).arg( s.shareFps );
	bool prevWindow = s.shareSource.startsWith( "window:" ) && !src.isWindow; if ( prevWindow ) info += "\n\nYou shared a single window last time. This shares your WHOLE screen: everything on it, including notifications, will be visible."; mb.setInformativeText( info );
	for ( QScreen *sc : QGuiApplication::screens() ) if ( "screen:" + sc->name() == src.id ) { QPixmap pm = sc->grabWindow( 0 ); if ( !pm.isNull() ) mb.setIconPixmap( pm.scaledToWidth( 320, Qt::SmoothTransformation ) ); }   // a local preview of the screen about to be shared (never sent)
	QPushButton *go = mb.addButton( "Share", QMessageBox::AcceptRole ); mb.addButton( QMessageBox::Cancel ); mb.setDefaultButton( QMessageBox::Cancel ); mb.exec(); return mb.clickedButton() == go;
}
void VoiceView::chooseSource() {
	if ( !b_->shareAvailable() ) { QMessageBox::information( this, "Share your screen", b_->shareUnavailableReason() ); return; } auto src = b_->shareSources(); if ( src.isEmpty() ) { QMessageBox::information( this, "Share your screen", "There is no screen or window to share." ); return; }
	QMenu m( this ); m.setStyleSheet( "QMenu{background:#111214;color:#f2f3f5;border:1px solid #1e1f22;padding:6px;border-radius:8px} QMenu::item{padding:7px 24px;border-radius:5px} QMenu::item:selected{background:#4752c4} QMenu::section{color:#80848e;padding:4px 10px}" );
	QString last = b_->settings().shareSource; m.addSection( "Share a screen" ); bool any = false; for ( int i = 0; i < src.size(); i++ ) if ( !src[i].isWindow ) { QAction *a = m.addAction( src[i].name + ( src[i].id == last ? "  (last used)" : "" ) ); a->setData( i ); any = true; } if ( !any ) m.addAction( "(no screens found)" )->setEnabled( false );
	bool wins = false; for ( auto &s : src ) wins = wins || s.isWindow; if ( wins ) { m.addSection( "Share one window" ); for ( int i = 0; i < src.size(); i++ ) if ( src[i].isWindow ) { QAction *a = m.addAction( src[i].name.left( 60 ) + ( src[i].id == last ? "  (last used)" : "" ) ); a->setData( i ); } }
	QAction *c = m.exec( share_->mapToGlobal( QPoint( 0, -qMin( m.sizeHint().height(), 400 ) - 6 ) ) ); if ( !c ) return; ShareSource pick = src[c->data().toInt()]; if ( !confirmSource( pick ) ) return; Settings s = b_->settings(); b_->startShareSource( pick.id, s.shareRes, s.shareFps ); refresh();
}
void VoiceView::setFullscreen( bool on ) {
	bool anyShare = false; for ( auto &u : b_->voiceUsers() ) anyShare = anyShare || u.sharing; if ( on && !anyShare ) return; if ( on == fs_ ) return; fs_ = on; if ( on ) setFocus(); refresh(); resizeEvent( nullptr ); update(); emit fullscreenChanged( on );
}
void VoiceView::keyPressEvent( QKeyEvent *e ) { if ( e->key() == Qt::Key_Escape && fs_ ) { setFullscreen( false ); return; } QWidget::keyPressEvent( e ); }
void VoiceView::mouseDoubleClickEvent( QMouseEvent *e ) { for ( auto &t : tiles_ ) if ( t.stream && t.r.contains( e->pos() ) ) { setFullscreen( !fs_ ); return; } QWidget::mouseDoubleClickEvent( e ); }
void VoiceView::refresh() {
	using namespace theme; bool m = b_->muted(), d = b_->deafened(), sh = b_->sharing();
	mic_->setIcon2( m ? Icon::MicOff : Icon::Mic ); mic_->setColors( btn, btnHover, m ? danger : text ); mic_->setToolTip( m ? "Unmute" : "Mute" ); deaf_->setIcon2( d ? Icon::HeadphonesOff : Icon::Headphones ); deaf_->setColors( btn, btnHover, d ? danger : text ); deaf_->setToolTip( d ? "Undeafen" : "Deafen" );
	share_->setColors( sh ? speaking : btn, sh ? speaking.lighter( 110 ) : btnHover, sh ? Qt::white : text ); share_->setToolTip( sh ? "Stop sharing" : "Share your screen" );
	Settings s = b_->settings(); quality_->setToolTip( "Screen share quality: " + ResLabel( b_->effectiveShareRes() ) + ", " + QString::number( s.shareFps ) + " fps (maximum " + ( s.shareMaxRes == ShareRes::Source ? QString( "none" ) : ResLabel( s.shareMaxRes ) ) + ")" );
	bool anyShare = false; for ( auto &u : b_->voiceUsers() ) anyShare = anyShare || u.sharing; if ( fs_ && !anyShare ) { fs_ = false; emit fullscreenChanged( false ); }   // the share ended while we were in full screen: never stay stuck there
	overlayBtn_->setVisible( b_->settings().voiceOverlay.enabled && !fs_ ); pause_->setVisible( sh ); pause_->setText( b_->sharePaused() ? "Resume sharing" : "Pause sharing" ); fsBtn_->setVisible( anyShare && !fs_ ); exitFs_->setVisible( fs_ ); chat_->setVisible( !fs_ ); resizeEvent( nullptr ); update();
}
static QString Na( double v, const char *unit, int prec = 0 ) { return v < 0 ? QString( "N/A" ) : QString::number( v, 'f', prec ) + unit; }
void VoiceView::micMenu() {
	QMenu m( this ); m.setStyleSheet( "QMenu{background:#111214;color:#f2f3f5;border:1px solid #1e1f22;padding:6px;border-radius:8px} QMenu::item{padding:7px 24px;border-radius:5px} QMenu::item:selected{background:#2b2d31} QMenu::item:disabled{color:#80848e} QMenu::section{color:#80848e;padding:4px 10px}" );
	Settings s = b_->settings(); m.addSection( "Microphone" ); auto *ig = new QActionGroup( &m ); QAction *def = m.addAction( "System default" ); def->setCheckable( true ); def->setChecked( s.micDevice.isEmpty() ); def->setData( "i:" ); ig->addAction( def );
	auto ins = b_->inputDevices(); for ( auto &d : ins ) { QAction *a = m.addAction( d.name + ( d.isDefault ? "  (default)" : "" ) ); a->setCheckable( true ); a->setChecked( d.id == s.micDevice ); a->setData( "i:" + d.id ); ig->addAction( a ); }
	if ( ins.isEmpty() ) m.addAction( "No microphone found" )->setEnabled( false ); QString active = b_->activeInputName(); if ( !active.isEmpty() ) m.addAction( "In use: " + active )->setEnabled( false ); else if ( !ins.isEmpty() ) m.addAction( "In use: (none, see the notice)" )->setEnabled( false );
	m.addSection( "Speaker" ); auto *og = new QActionGroup( &m ); QAction *odef = m.addAction( "System default" ); odef->setCheckable( true ); odef->setChecked( s.speakerDevice.isEmpty() ); odef->setData( "o:" ); og->addAction( odef );
	auto outs = b_->outputDevices(); for ( auto &d : outs ) { QAction *a = m.addAction( d.name + ( d.isDefault ? "  (default)" : "" ) ); a->setCheckable( true ); a->setChecked( d.id == s.speakerDevice ); a->setData( "o:" + d.id ); og->addAction( a ); } if ( outs.isEmpty() ) m.addAction( "No speaker found" )->setEnabled( false );
	m.addSeparator(); QAction *diag = m.addAction( "Connection details…" ); QAction *c = m.exec( micMenu_->mapToGlobal( QPoint( 0, -m.sizeHint().height() - 6 ) ) ); if ( !c ) return;
	if ( c == diag ) { showDiagnostics(); return; } QString d = c->data().toString(); if ( d.startsWith( "i:" ) ) b_->setInputDevice( d.mid( 2 ) ); else if ( d.startsWith( "o:" ) ) b_->setOutputDevice( d.mid( 2 ) ); refresh();   // the same saved value the Settings dialog edits, applied to the live call
}
void VoiceView::tileMenu( const QString &id, const QPoint &g ) {
	QMenu m( this ); m.setStyleSheet( "QMenu{background:#111214;color:#f2f3f5;border:1px solid #1e1f22;padding:6px;border-radius:8px} QMenu::item{padding:7px 24px;border-radius:5px} QMenu::item:selected{background:#2b2d31}" ); int vol = b_->peerVolume( id );
	auto *wa = new QWidgetAction( &m ); auto *w = new QWidget; auto *vl = new QVBoxLayout( w ); vl->setContentsMargins( 12, 6, 12, 6 ); auto *lbl = new QLabel( QString( "Volume: %1%" ).arg( vol ) ); lbl->setStyleSheet( "color:#f2f3f5" ); auto *sl = new QSlider( Qt::Horizontal ); sl->setRange( 0, 200 ); sl->setValue( vol ); sl->setMinimumWidth( 200 ); sl->setAccessibleName( "Playback volume" ); vl->addWidget( lbl ); vl->addWidget( sl ); wa->setDefaultWidget( w ); m.addAction( wa );
	connect( sl, &QSlider::valueChanged, lbl, [lbl]( int v ) { lbl->setText( QString( "Volume: %1%" ).arg( v ) ); } ); connect( sl, &QSlider::sliderReleased, this, [this, id, sl] { b_->setPeerVolume( id, sl->value() ); } ); connect( sl, &QSlider::actionTriggered, this, [this, id, sl]( int ) { if ( !sl->isSliderDown() ) QTimer::singleShot( 0, this, [this, id, sl] { b_->setPeerVolume( id, sl->value() ); } ); } );
	QAction *mute = m.addAction( vol == 0 ? "Unmute this person (100%)" : "Mute this person (for me)" ); QAction *reset = m.addAction( "Reset to 100%" ); m.addSeparator(); QAction *diag = m.addAction( "Connection details…" ); QAction *c = m.exec( g ); if ( c == mute ) b_->setPeerVolume( id, vol == 0 ? 100 : 0 ); else if ( c == reset ) b_->setPeerVolume( id, 100 ); else if ( c == diag ) showDiagnostics(); refresh();
}
void VoiceView::contextMenuEvent( QContextMenuEvent *e ) { for ( auto &t : tiles_ ) if ( t.r.contains( e->pos() ) ) { for ( auto &u : b_->voiceUsers() ) if ( u.id == t.userId && !u.local ) { tileMenu( u.id, e->globalPos() ); return; } } }
void VoiceView::showDiagnostics() {
	if ( diag_ ) { diag_->raise(); return; } auto *d = new QDialog( this ); d->setAttribute( Qt::WA_DeleteOnClose ); d->setWindowTitle( "Call connection details" ); d->resize( 880, 300 ); auto *vl = new QVBoxLayout( d ); auto *sum = new QLabel; vl->addWidget( sum );
	auto *t = new QTableWidget( 0, 8 ); t->setHorizontalHeaderLabels( { "Person", "State", "Ping", "Jitter", "Packet loss", "Send", "Receive", "Route / codec" } ); t->setEditTriggers( QAbstractItemView::NoEditTriggers ); t->horizontalHeader()->setStretchLastSection( true ); t->verticalHeader()->hide(); t->setAccessibleName( "Per-person connection details" ); vl->addWidget( t );
	auto *note = new QLabel( "N/A means this measurement is not available; it is never shown as 0. Values refresh once a second while this window is open." ); note->setWordWrap( true ); vl->addWidget( note );
	auto *tm = new QTimer( d ); auto fill = [this, t, sum] { auto dg = b_->voiceDiagnostics(); int rec = 0; for ( auto &x : dg ) if ( !x.connected ) rec++; sum->setText( QString( "%1 other participant(s)%2  ·  microphone: %3" ).arg( dg.size() ).arg( rec ? QString( ", %1 reconnecting" ).arg( rec ) : QString() ).arg( b_->activeInputName().isEmpty() ? "none" : b_->activeInputName() ) );
		t->setRowCount( dg.size() ); for ( int i = 0; i < dg.size(); i++ ) { auto &x = dg[i]; QStringList c = { x.name, x.state, Na( x.rttMs, " ms" ), Na( x.jitterMs, " ms", 1 ), Na( x.lossPercent, " %", 1 ), Na( x.sendKbps, " kbps", 1 ), Na( x.recvKbps, " kbps", 1 ), x.route + " · " + x.codec }; for ( int k = 0; k < c.size(); k++ ) t->setItem( i, k, new QTableWidgetItem( c[k] ) ); } };
	connect( tm, &QTimer::timeout, d, fill ); tm->start( 1000 ); fill(); diag_ = d; d->show();
}
void VoiceView::resizeEvent( QResizeEvent * ) {
	{ int x = width() - ( fs_ ? 12 : 60 ); for ( QPushButton *pb : { exitFs_, fsBtn_, pause_, overlayBtn_ } ) { if ( !pb || pb->isHidden() ) continue; QSize z = pb->sizeHint(); x -= z.width(); pb->setGeometry( x, 12, z.width(), z.height() ); x -= 8; pb->raise(); } }
	int by = height() - 80 + 12; int gap = 14; int total = 56 * 4 + gap * 4 + 56 + 24 + 28 + 28 + 6; int x = ( width() - total ) / 2;
	mic_->move( x, by ); x += 56 + 4; micMenu_->move( x, by + 14 ); x += 28 + gap; deaf_->move( x, by ); x += 56 + gap; cam_->move( x, by ); x += 56 + gap; share_->move( x, by ); x += 56 + 4; quality_->move( x, by + 14 ); x += 28 + gap + 10; leave_->move( x, by ); chat_->move( width() - 52, 4 );
}
void VoiceView::layoutTiles( const QList<VoiceUser> &users, QRect stage ) {
	tiles_.clear(); const int gap = 12; stage.adjust( 14, 6, -14, -6 ); QString streamer; for ( auto &u : users ) if ( u.sharing && ( focus_.isEmpty() || u.id == focus_ ) ) { streamer = u.id; break; } if ( streamer.isEmpty() ) for ( auto &u : users ) if ( u.sharing ) { streamer = u.id; break; }
	if ( fs_ && !streamer.isEmpty() ) {   // full-screen viewing: ONLY the shared picture, as large as the stage allows; the others are still in the call, just not drawn
		QImage fr = b_->shareFrame( streamer ); double ar = fr.isNull() ? 16.0 / 9.0 : double( fr.width() ) / fr.height(); QRect big = stage.adjusted( 0, 34, 0, 0 ); int w = big.width(), h = int( w / ar ); if ( h > big.height() ) { h = big.height(); w = int( h * ar ); } tiles_.append( { QRect( big.left() + ( big.width() - w ) / 2, big.top() + ( big.height() - h ) / 2, w, h ), streamer, true } ); return;
	}
	if ( !streamer.isEmpty() ) {
		int stripH = users.size() > 1 ? 124 : 0; QRect big( stage.left(), stage.top(), stage.width(), stage.height() - stripH - ( stripH ? gap : 0 ) );
		int w = big.width(), h = w * 9 / 16; if ( h > big.height() ) { h = big.height(); w = h * 16 / 9; } QRect bt( big.left() + ( big.width() - w ) / 2, big.top() + ( big.height() - h ) / 2, w, h ); tiles_.append( { bt, streamer, true } );
		if ( stripH ) { int n = users.size(), tw = qMin( 190, ( stage.width() - ( n - 1 ) * gap ) / n ), x0 = stage.left() + ( stage.width() - ( n * tw + ( n - 1 ) * gap ) ) / 2; for ( int i = 0; i < n; i++ ) tiles_.append( { QRect( x0 + i * ( tw + gap ), stage.bottom() - stripH + 1, tw, stripH ), users[i].id, false } ); }
		return;
	}
	int n = users.size(); if ( !n ) return; int cols = n <= 1 ? 1 : n <= 4 ? 2 : n <= 9 ? 3 : 4, rows = ( n + cols - 1 ) / cols; int tw = ( stage.width() - ( cols - 1 ) * gap ) / cols, th = ( stage.height() - ( rows - 1 ) * gap ) / rows;
	if ( tw * 9 > th * 16 ) tw = th * 16 / 9; else th = tw * 9 / 16; int gw = cols * tw + ( cols - 1 ) * gap, gh = rows * th + ( rows - 1 ) * gap, x0 = stage.left() + ( stage.width() - gw ) / 2, y0 = stage.top() + ( stage.height() - gh ) / 2;
	for ( int i = 0; i < n; i++ ) tiles_.append( { QRect( x0 + ( i % cols ) * ( tw + gap ), y0 + ( i / cols ) * ( th + gap ), tw, th ), users[i].id, false } );
}
void VoiceView::drawTile( QPainter &p, const Tile &t, const VoiceUser &u ) {
	using namespace theme; QRectF r = t.r; QPainterPath clip; clip.addRoundedRect( r, 14, 14 ); p.save(); p.setClipPath( clip ); p.fillRect( r, callTile );
	if ( t.stream ) {
		QImage fr = u.sharePaused ? QImage() : b_->shareFrame( u.id ); p.fillRect( r, QColor( 0x11, 0x12, 0x14 ) );
		if( !fr.isNull() ) { QSize sz = fr.size().scaled( t.r.size(), Qt::KeepAspectRatio ); QRect dst( QPoint( t.r.center().x() - sz.width() / 2, t.r.center().y() - sz.height() / 2 ), sz ); p.setRenderHint( QPainter::SmoothPixmapTransform ); p.drawImage( dst, fr ); }   // the newest decoded frame, drawn straight from its buffer (no per-frame pixmap copy)
		else { p.setPen( theme::dim ); p.setFont( theme::font( 15, true ) ); p.drawText( r, Qt::AlignCenter, u.sharePaused ? ( u.local ? QString( "Your screen share is paused" ) : u.name + " paused the screen share" ) : ( u.local ? QString( "Starting your screen share…" ) : QString( "Waiting for the picture…" ) ) ); }   // neutral placeholder: a paused share never leaves its last frame on screen
	}
	else { double d = qMin( 96.0, r.height() * 0.46 ); QRectF av( r.center().x() - d / 2, r.center().y() - d / 2 - 6, d, d ); if ( u.speaking ) { p.setPen( Qt::NoPen ); p.setBrush( QColor( 0x23, 0xa5, 0x5a, 70 ) ); p.drawEllipse( av.adjusted( -7, -7, 7, 7 ) ); } DrawAvatar( p, av, u.id, u.name, u.pfp ); }
	p.restore(); p.setRenderHint( QPainter::Antialiasing ); if ( u.speaking && !t.stream ) { p.setPen( QPen( speaking, 3 ) ); p.setBrush( Qt::NoBrush ); p.drawRoundedRect( r.adjusted( 1.5, 1.5, -1.5, -1.5 ), 13, 13 ); }
	// name pill
	QString name = t.stream ? u.name + "'s screen" : u.name; if ( u.reconnecting ) name += "  ·  Reconnecting…"; p.setFont( theme::font( 13, true ) ); int tw = p.fontMetrics().horizontalAdvance( name ), ic = ( u.muted ? 18 : 0 ) + ( u.deafened ? 18 : 0 ) + ( u.sharing && !t.stream ? 18 : 0 ); QRectF pill( r.left() + 10, r.bottom() - 32, qMin( r.width() - 20, double( tw + 18 + ic ) ), 24 );
	p.setPen( Qt::NoPen ); p.setBrush( QColor( 0, 0, 0, 150 ) ); p.drawRoundedRect( pill, 7, 7 ); double x = pill.left() + 8;
	if ( u.muted ) { DrawIcon( p, Icon::MicOff, QRectF( x, pill.top() + 4, 16, 16 ), danger ); x += 18; } if ( u.deafened ) { DrawIcon( p, Icon::HeadphonesOff, QRectF( x, pill.top() + 4, 16, 16 ), danger ); x += 18; } if ( u.sharing && !t.stream ) { DrawIcon( p, Icon::Screen, QRectF( x, pill.top() + 4, 16, 16 ), speaking ); x += 18; }
	p.setPen( Qt::white ); p.drawText( QRectF( x, pill.top(), pill.right() - x - 6, 24 ), Qt::AlignVCenter, p.fontMetrics().elidedText( name, Qt::ElideRight, int( pill.right() - x - 6 ) ) );
	if ( t.stream ) {
		p.setFont( theme::font( 11, true ) ); QRectF live( r.left() + 12, r.top() + 12, 46, 20 ); p.setPen( Qt::NoPen ); p.setBrush( danger ); p.drawRoundedRect( live, 5, 5 ); p.setPen( Qt::white ); p.drawText( live, Qt::AlignCenter, "LIVE" );
		if ( !u.streamInfo.isEmpty() ) { p.setFont( theme::font( 12, true ) ); int w = p.fontMetrics().horizontalAdvance( u.streamInfo ) + 18; QRectF info( r.right() - w - 12, r.top() + 12, w, 22 ); p.setPen( Qt::NoPen ); p.setBrush( QColor( 0, 0, 0, 160 ) ); p.drawRoundedRect( info, 6, 6 ); p.setPen( Qt::white ); p.drawText( info, Qt::AlignCenter, u.streamInfo ); }
	}
}
void VoiceView::paintEvent( QPaintEvent * ) {
	struct FsStrip { VoiceView *v; ~FsStrip() { if( !v->fs_ ) return; QPainter q( v ); q.setRenderHint( QPainter::Antialiasing ); q.setPen( Qt::NoPen ); q.setBrush( QColor( 0, 0, 0, 150 ) ); q.drawRoundedRect( QRectF( 12, 8, qMin( v->width() - 24 - 170, 520 ), 34 ), 8, 8 ); QString who; QString info; for( auto &u : v->b_->voiceUsers() ) if( u.sharing ) { who = u.local ? QString( "Your screen" ) : u.name + "'s screen"; info = u.streamInfo; break; } q.setPen( Qt::white ); q.setFont( theme::font( 13, true ) ); q.drawText( QRectF( 24, 8, 500, 34 ), Qt::AlignVCenter, who + ( info.isEmpty() ? QString() : "  ·  " + info ) ); } } strip{ this };   // the name, the REAL size and rate, and the exit button live in this strip
	using namespace theme; QPainter p( this ); p.setRenderHint( QPainter::Antialiasing ); p.fillRect( rect(), callBg ); auto users = b_->voiceUsers();
	if ( !fs_ ) {   /* in full screen the strip (who is sharing, real size and rate) replaces the normal header */
		p.setFont( theme::font( 15, true ) ); p.setPen( text ); DrawAvatar( p, QRectF( 12, 8, 32, 32 ), roomId_, title_, roomPfp_ ); p.drawText( QRect( 52, 8, width() - 120, 32 ), Qt::AlignVCenter, title_ ); int tw = p.fontMetrics().horizontalAdvance( title_ );
	p.setFont( theme::font( 13 ) ); p.setPen( dim ); p.drawText( QRect( 52 + tw + 10, 8, 200, 32 ), Qt::AlignVCenter, QString( "%1 connected" ).arg( users.size() ) );
	}
	p.fillRect( QRect( 0, height() - 80, width(), 80 ), callBar );
	{ QRectF mr( mic_->x(), mic_->y() + mic_->height() + 4, mic_->width(), 4 ); p.setPen( Qt::NoPen ); p.setBrush( QColor( 255, 255, 255, 40 ) ); p.drawRoundedRect( mr, 2, 2 ); if ( !b_->muted() ) { double f = qBound( 0.0, ( level_ + 60.0 ) / 60.0, 1.0 ); p.setBrush( speaking ); p.drawRoundedRect( QRectF( mr.x(), mr.y(), mr.width() * f, 4 ), 2, 2 ); } }   // live input level: proof the chosen microphone is capturing p.setPen( QColor( 0, 0, 0, 90 ) ); p.drawLine( 0, 47, width(), 47 );
	layoutTiles( users, QRect( 0, fs_ ? 0 : 48, width(), height() - ( fs_ ? 0 : 48 ) - 80 ) ); for ( auto &t : tiles_ ) for ( auto &u : users ) if ( u.id == t.userId ) drawTile( p, t, u );
	if ( users.isEmpty() ) { p.setFont( theme::font( 15 ) ); p.setPen( dim ); p.drawText( QRect( 0, 48, width(), height() - 128 ), Qt::AlignCenter, "Nobody is in the call" ); }
	p.setFont( theme::font( 11 ) ); p.setPen( dim ); Settings s = b_->settings(); if ( b_->sharing() ) { p.setPen( speaking ); p.drawText( QRect( 0, height() - 20, width(), 16 ), Qt::AlignHCenter, "Sharing your screen · " + ResLabel( s.shareRes ) + " · " + QString::number( s.shareFps ) + " fps" ); }
}
void VoiceView::mouseReleaseEvent( QMouseEvent *e ) {
	if ( fs_ ) return; for ( auto &t : tiles_ ) if ( t.r.contains( e->pos() ) ) { if ( t.stream ) focus_.clear(); else for ( auto &u : b_->voiceUsers() ) if ( u.id == t.userId && u.sharing ) focus_ = u.id; update(); return; }
}
}

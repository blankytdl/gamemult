#include "overlays.h"
#include <QDateTime>
#include "capturehide.h"
#include "paint.h"
#include "theme.h"
#include <QApplication>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QToolTip>
#include <QWheelEvent>
#ifdef _WIN32
#include <windows.h>
#include <windowsx.h>
#endif
namespace gl::social {
// ---------------------------------------------------------------- pure helpers
Ring RingOf( const VoiceUser &u ) {
	if( u.reconnecting ) return Ring::Disconnected; if( u.deafened ) return Ring::Deafened; if( u.muted ) return Ring::Muted; return u.speaking ? Ring::Speaking : Ring::Idle;
}
QString RingText( Ring r ) { switch( r ) { case Ring::Speaking: return "speaking"; case Ring::Idle: return "microphone on"; case Ring::Muted: return "muted"; case Ring::Deafened: return "deafened"; default: return "reconnecting"; } }
QRect ClampToScreens( const QRect &want, const QList<QRect> &screens ) {
	if( screens.isEmpty() ) return want; const QRect *best = &screens[0]; qint64 bestA = -1; for( auto &s : screens ) { QRect i = want.intersected( s ); qint64 a = qint64( qMax( 0, i.width() ) ) * qMax( 0, i.height() ); if( a > bestA ) { bestA = a; best = &s; } }
	QRect r = want; if( r.width() > best->width() ) r.setWidth( best->width() ); if( r.height() > best->height() ) r.setHeight( best->height() ); r.moveLeft( qBound( best->left(), r.left(), best->right() - r.width() + 1 ) ); r.moveTop( qBound( best->top(), r.top(), best->bottom() - r.height() + 1 ) ); return r;
}
QRect SafePlacement( const QRect &want, const QRect &other, const QRect &screen ) {
	if( other.isNull() || !want.intersects( other ) ) return want; const int gap = 12; QRect c[4] = { want.translated( 0, other.bottom() + gap - want.top() ), want.translated( 0, other.top() - gap - want.bottom() ), want.translated( other.right() + gap - want.left(), 0 ), want.translated( other.left() - gap - want.right(), 0 ) };
	for( auto &r : c ) if( screen.contains( r ) && !r.intersects( other ) ) return r; return want;
}
// ---------------------------------------------------------------- shared window behaviour
OverlayBase::OverlayBase( ChatBackend *b, OverlayKind k ) : QWidget( nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus | Qt::NoDropShadowWindowHint ), b_( b ), kind_( k ) {
	setAttribute( Qt::WA_TranslucentBackground ); setAttribute( Qt::WA_ShowWithoutActivating ); setAttribute( Qt::WA_X11DoNotAcceptFocus ); setAttribute( Qt::WA_QuitOnClose, false ); setFocusPolicy( Qt::NoFocus ); setMouseTracking( true );   // never takes focus from a game
	CaptureGuard::markAlways( this ); CaptureGuard::instance().attach();   // a HUD is never part of a screen share (Windows 10 2004+)
}
void OverlayBase::applyLook( const OverlayWin &w ) { scale_ = qBound( 0.7, w.scale, 2.0 ); compact_ = w.compact; setWindowOpacity( qBound( 0.3, w.opacity, 1.0 ) ); relayout(); update(); }
void OverlayBase::mousePressEvent( QMouseEvent *e ) { if( e->button() != Qt::LeftButton ) return; Hit h = hitTest( e->pos() ); pressPos_ = e->pos(); dragging_ = false; if( h == Hit::Drag ) { dragging_ = true; dragFrom_ = e->globalPosition().toPoint() - frameGeometry().topLeft(); } }
void OverlayBase::mouseMoveEvent( QMouseEvent *e ) { if( dragging_ && ( e->buttons() & Qt::LeftButton ) ) move( e->globalPosition().toPoint() - dragFrom_ ); }
void OverlayBase::mouseReleaseEvent( QMouseEvent *e ) { if( e->button() != Qt::LeftButton ) return; if( dragging_ ) { dragging_ = false; if( ( e->pos() - pressPos_ ).manhattanLength() > 3 ) { emit moved(); return; } } if( hitTest( pressPos_ ) == Hit::Control && hitTest( e->pos() ) == Hit::Control && ( e->pos() - pressPos_ ).manhattanLength() < 12 ) control( e->pos() ); }
void OverlayBase::wheelEvent( QWheelEvent *e ) { if( e->modifiers() & Qt::ControlModifier ) { emit scaleWanted( qBound( 0.7, scale_ + e->angleDelta().y() / 1200.0, 2.0 ) ); e->accept(); } else e->ignore(); }
bool OverlayBase::event( QEvent *e ) { if( e->type() == QEvent::ToolTip ) { auto *h = static_cast<QHelpEvent *>( e ); QString t = tipAt( h->pos() ); if( t.isEmpty() ) QToolTip::hideText(); else QToolTip::showText( h->globalPos(), t, this ); return true; } return QWidget::event( e ); }
bool OverlayBase::nativeEvent( const QByteArray &type, void *msg, qintptr *res ) {
#ifdef _WIN32
	if( type == "windows_generic_MSG" ) { MSG *m = static_cast<MSG *>( msg ); if( m->message == WM_NCHITTEST ) { QPoint p = mapFromGlobal( QPoint( GET_X_LPARAM( m->lParam ), GET_Y_LPARAM( m->lParam ) ) ); if( hitTest( p ) == Hit::Transparent ) { *res = HTTRANSPARENT; return true; } } }   // clicks fall through to the game everywhere except on our controls
#else
	(void)type; (void)msg; (void)res;
#endif
	return false;
}
// ---------------------------------------------------------------- Voice Overlay
static QColor RingColor( Ring r ) { switch( r ) { case Ring::Speaking: return theme::speaking; case Ring::Idle: return QColor( 0x7a, 0x86, 0x99 ); case Ring::Muted: return QColor( 0x6b, 0x72, 0x80 ); case Ring::Deafened: return QColor( 0x6b, 0x72, 0x80 ); default: return QColor( 0x9a, 0xa0, 0xaa ); } }
VoiceOverlay::VoiceOverlay( ChatBackend *b ) : OverlayBase( b, OverlayKind::Voice ) {
	setObjectName( "voiceOverlay" ); connect( b_, &ChatBackend::voiceChanged, this, [this] { refresh(); } ); pulse_.setInterval( 60 ); connect( &pulse_, &QTimer::timeout, this, [this] { phase_ += 0.35; update(); } ); relayout();
}
void VoiceOverlay::refresh() { relayout(); update(); }
void VoiceOverlay::relayout() {
	auto users = b_->voiceUsers(); double s = scale_; int d = int( ( compact_ ? 34 : 46 ) * s ), pad = int( 8 * s ), tileW = compact_ ? d : qMax( d, int( 64 * s ) ), tileH = compact_ ? d : d + int( 34 * s ); const int perRow = 8;
	tiles_.clear(); int n = users.size(), cols = qMin( perRow, qMax( 1, n ) ), rows = ( n + perRow - 1 ) / perRow; int x0 = pad, y0 = pad;
	for( int i = 0; i < n; i++ ) { int cx = i % perRow, cy = i / perRow; TileInfo t; t.r = QRect( x0 + cx * ( tileW + pad ), y0 + cy * ( tileH + pad ), tileW, tileH ); t.id = users[i].id; t.ring = RingOf( users[i] ); t.name = users[i].name; tiles_.append( t ); }
	int w = pad + cols * ( tileW + pad ), h = pad + rows * ( tileH + pad ); mic_ = deaf_ = hide_ = QRect();
	if( !compact_ ) { int bs = int( 26 * s ); int y = h; h += bs + pad; int total = bs * 3 + pad * 2; int x = qMax( pad, ( w - total ) / 2 ); mic_ = QRect( x, y, bs, bs ); deaf_ = QRect( x + bs + pad, y, bs, bs ); hide_ = QRect( x + 2 * ( bs + pad ), y, bs, bs ); w = qMax( w, total + 2 * pad ); }
	setFixedSize( qMax( w, int( 60 * s ) ), qMax( h, int( 60 * s ) ) ); setAccessibleName( "Voice overlay" ); setAccessibleDescription( summary() );
}
QString VoiceOverlay::summary() const { QStringList p; for( auto &t : tiles_ ) p << t.name + ": " + RingText( t.ring ); return p.join( "; " ); }
Hit VoiceOverlay::hitTest( const QPoint &p ) const { if( mic_.contains( p ) || deaf_.contains( p ) || hide_.contains( p ) ) return Hit::Control; for( auto &t : tiles_ ) if( t.r.contains( p ) ) return Hit::Drag; return Hit::Transparent; }
void VoiceOverlay::control( const QPoint &p ) { if( mic_.contains( p ) ) b_->setMuted( !b_->muted() ); else if( deaf_.contains( p ) ) b_->setDeafened( !b_->deafened() ); else if( hide_.contains( p ) ) emit hideRequested(); }   // the SAME controller calls the call screen uses
void VoiceOverlay::paintEvent( QPaintEvent * ) {
	QPainter p( this ); p.setRenderHint( QPainter::Antialiasing ); p.setPen( Qt::NoPen ); p.setBrush( QColor( 17, 18, 20, 205 ) ); p.drawRoundedRect( rect(), 12 * scale_, 12 * scale_ ); auto users = b_->voiceUsers(); bool anySpeaking = false; double s = scale_;
	for( int i = 0; i < tiles_.size() && i < users.size(); i++ ) {
		const auto &t = tiles_[i]; const VoiceUser &u = users[i]; Ring r = RingOf( u ); int d = int( ( compact_ ? 34 : 46 ) * s ); QRectF av( t.r.left() + ( t.r.width() - d ) / 2.0, t.r.top(), d, d ); DrawAvatar( p, av.adjusted( 4 * s, 4 * s, -4 * s, -4 * s ), u.id, u.name, u.pfp );   // the SAME picture and name Chat shows
		QColor c = RingColor( r ); double w = r == Ring::Speaking ? 4 * s : r == Ring::Idle ? 2 * s : 3 * s; if( r == Ring::Speaking ) { anySpeaking = true; c.setAlphaF( 0.75 + 0.25 * std::sin( phase_ ) ); }
		p.setBrush( Qt::NoBrush ); QPen pen( c, w ); if( r == Ring::Disconnected ) pen.setStyle( Qt::DashLine ); p.setPen( pen ); p.drawEllipse( av.adjusted( w / 2, w / 2, -w / 2, -w / 2 ) );
		double bd = d * 0.38; QRectF badge( av.right() - bd, av.bottom() - bd, bd, bd );   // an icon, not just a colour
		if( r == Ring::Muted || r == Ring::Deafened ) { p.setPen( Qt::NoPen ); p.setBrush( theme::danger ); p.drawEllipse( badge ); DrawIcon( p, r == Ring::Muted ? Icon::MicOff : Icon::HeadphonesOff, badge.adjusted( bd * 0.2, bd * 0.2, -bd * 0.2, -bd * 0.2 ), Qt::white ); }
		else if( r == Ring::Disconnected ) { p.setPen( Qt::NoPen ); p.setBrush( QColor( 0x4b, 0x55, 0x63 ) ); p.drawEllipse( badge ); p.setPen( Qt::white ); p.setFont( theme::font( int( 9 * s ), true ) ); p.drawText( badge, Qt::AlignCenter, "…" ); }
		else if( r == Ring::Speaking ) { p.setPen( Qt::NoPen ); p.setBrush( theme::speaking ); p.drawEllipse( badge ); DrawIcon( p, Icon::Mic, badge.adjusted( bd * 0.2, bd * 0.2, -bd * 0.2, -bd * 0.2 ), Qt::white ); }
		if( !compact_ ) { p.setPen( theme::text ); p.setFont( theme::font( int( 10 * s ), true ) ); p.drawText( QRect( t.r.left(), t.r.top() + d + int( 2 * s ), t.r.width(), int( 14 * s ) ), Qt::AlignCenter, p.fontMetrics().elidedText( u.name, Qt::ElideRight, t.r.width() ) );
			p.setPen( r == Ring::Speaking ? theme::speaking : theme::dim ); p.setFont( theme::font( int( 9 * s ) ) ); p.drawText( QRect( t.r.left(), t.r.top() + d + int( 17 * s ), t.r.width(), int( 14 * s ) ), Qt::AlignCenter, RingText( r ) ); }   // the state in words as well
	}
	if( !compact_ ) { auto btn = [&]( const QRect &r, Icon ic, bool off ) { p.setPen( Qt::NoPen ); p.setBrush( off ? theme::danger : QColor( 0x3a, 0x3d, 0x44 ) ); p.drawEllipse( r ); DrawIcon( p, ic, r.adjusted( r.width() / 4, r.height() / 4, -r.width() / 4, -r.height() / 4 ), Qt::white ); };
		btn( mic_, b_->muted() ? Icon::MicOff : Icon::Mic, b_->muted() ); btn( deaf_, b_->deafened() ? Icon::HeadphonesOff : Icon::Headphones, b_->deafened() ); btn( hide_, Icon::Close, false ); }
	if( anySpeaking && !pulse_.isActive() ) pulse_.start(); else if( !anySpeaking && pulse_.isActive() ) pulse_.stop();
}
// ---------------------------------------------------------------- Gaming Overlay
GamingOverlay::GamingOverlay( ChatBackend *b ) : OverlayBase( b, OverlayKind::Gaming ) {
	setObjectName( "gamingOverlay" ); connect( b_, &ChatBackend::overlayDataChanged, this, [this] { refresh(); } ); relayout();
}
void GamingOverlay::refresh() { relayout(); update(); }
static QString RouteText( int relayed ) { return relayed == 0 ? "direct" : relayed == 1 ? "relay" : QString(); }
void GamingOverlay::relayout() {
	double s = scale_; SessionSummary ss = b_->sessionSummary(); auto onlineFriends = b_->overlayFriends(); head_ = onlineFriends.isEmpty() ? QString( "Friends" ) : QString( "Friends  \u00b7  %1 online" ).arg( onlineFriends.size() );
	if( !ss.serviceReachable ) sess_ = "GameLink is not running"; else if( ss.inSession ) { QString st = ss.state == "hosting" ? "Hosting" : ss.state == "lan" ? "Local network" : "In a session"; sess_ = st + ( ss.game.isEmpty() ? QString() : " · " + ss.game ) + QString( " · %1 player%2" ).arg( ss.members ).arg( ss.members == 1 ? "" : "s" ) + " · Virtual LAN " + ss.vip; } else sess_ = "Not in a session";
	ping_.clear(); if( ss.inSession ) { auto peers = b_->sessionPeers(); int n = 0, sum = 0, worst = 0, direct = 0, relay = 0; for( auto &p : peers ) { if( p.pingMs >= 0 ) { ++n; sum += p.pingMs; worst = qMax( worst, p.pingMs ); } if( p.relayed == 0 ) ++direct; else if( p.relayed == 1 ) ++relay; }
		if( n == 0 ) ping_ = "Ping: Not measured"; else { QString route = relay == 0 && direct > 0 ? "direct" : direct == 0 && relay > 0 ? "relay" : relay > 0 ? "direct and relay" : QString(); ping_ = QString( "Ping: %1 ms average (worst %2 ms)" ).arg( sum / n ).arg( worst ) + ( route.isEmpty() ? QString() : " · " + route ); } }
	rows_.clear(); int W = int( 300 * s ), pad = int( 10 * s ), lineH = int( 18 * s ), y = pad; int headerH = int( 22 * s ); y += headerH; y += lineH; if( !ping_.isEmpty() ) y += lineH; exp_ = QRect( W - pad - int( 22 * s ), pad, int( 22 * s ), int( 22 * s ) ); details_ = QRect();
	hidden_ = 0; rows_.clear(); offline_.clear(); sections_.clear(); hint_.clear(); hintR_ = QRect();
	if( !compact_ ) { QList<OverlayFriend> inGame, online; for( auto &f : onlineFriends ) ( f.status == "ingame" ? inGame : online ).append( f ); auto offlineFriends = b_->overlayOfflineFriends();
		int rowH = int( 40 * s ), shown = 0; y += int( 6 * s ); const int maxRows = 8; qint64 now = QDateTime::currentMSecsSinceEpoch(); int btnH = int( 24 * s );
		auto group = [&]( const QString &title, const QList<OverlayFriend> &list, bool isOnline ) {
			if( list.isEmpty() ) return; sections_.append( { QRect( pad, y, W - 2 * pad, lineH ), QString( "%1  \u2014  %2" ).arg( title ).arg( list.size() ) } ); y += lineH;
			for( auto &f : list ) { if( shown >= maxRows ) { ++hidden_; continue; } Row r; r.key = f.key; r.name = f.name; r.r = QRect( pad, y, W - 2 * pad, rowH );
				if( isOnline ) { r.status = f.status == "ingame" ? QString( "In game" ) + ( f.game.isEmpty() ? QString() : " \u00b7 " + f.game ) : f.status == "away" ? QString( "Away" ) : QString( "Online" );
					r.pingText = f.pingMs >= 0 ? QString::number( f.pingMs ) + " ms" + ( RouteText( f.relayed ).isEmpty() ? QString() : " \u00b7 " + RouteText( f.relayed ) ) : QString( "Not measured" ); r.reason = b_->overlayJoinBlockReason( f.key ); r.enabled = r.reason.isEmpty();
					r.inviteReason = b_->overlayInviteBlockReason( f.key ); r.inviteEnabled = r.inviteReason.isEmpty(); auto at = invitedAt_.find( f.key ); r.invited = at != invitedAt_.end() && now - at.value() < 30000;
					r.join = QRect( r.r.right() - int( 54 * s ), r.r.top() + int( 8 * s ), int( 54 * s ), btnH ); r.invite = QRect( r.join.left() - int( 6 * s ) - int( 60 * s ), r.join.top(), int( 60 * s ), btnH ); rows_.append( r ); }
				else { r.status = "Offline"; offline_.append( r ); }
				y += rowH; ++shown; } };
		group( "In game", inGame, true ); group( "Online", online, true ); group( "Offline", offlineFriends, false );
		if( onlineFriends.isEmpty() && offlineFriends.isEmpty() ) y += lineH; if( hidden_ ) y += lineH; details_ = QRect( pad, y, int( 120 * s ), lineH ); y += lineH; if( showDetails_ ) y += lineH * qMax( 1, qMin( 6, int( b_->sessionPeers().size() ) ) );
		hint_ = QString( "%1 to show or hide this overlay" ).arg( b_->settings().gaming.hotkey.enabled ? b_->settings().gaming.hotkey.text() : QString( "The shortcut" ) ); hintR_ = QRect( pad, y, W - 2 * pad, lineH ); y += lineH; }
	setFixedSize( W, y + pad ); setAccessibleName( "Gaming overlay" ); setAccessibleDescription( sess_ + ( ping_.isEmpty() ? QString() : ". " + ping_ ) );
}
Hit GamingOverlay::hitTest( const QPoint &p ) const { if( exp_.contains( p ) ) return Hit::Control; if( !compact_ && details_.contains( p ) ) return Hit::Control; for( auto &r : rows_ ) if( r.join.contains( p ) || r.invite.contains( p ) ) return Hit::Control; if( QRect( 0, 0, width(), int( 22 * scale_ + 10 * scale_ ) ).contains( p ) ) return Hit::Drag; return Hit::Transparent; }
void GamingOverlay::control( const QPoint &p ) {
	if( exp_.contains( p ) ) { emit compactWanted( !compact_ ); return; } if( details_.contains( p ) && !compact_ ) { showDetails_ = !showDetails_; refresh(); return; }
	for( auto &r : rows_ ) { if( r.invite.contains( p ) ) { if( r.inviteEnabled && !r.invited && b_->overlayInvite( r.key ) ) { invitedAt_[r.key] = QDateTime::currentMSecsSinceEpoch(); refresh(); } return; }   // a disabled Invite does nothing (its reason is shown); an enabled one sends the invitation once
		if( r.join.contains( p ) ) { if( r.enabled ) b_->overlayJoin( r.key ); return; } }   // a disabled Join does nothing (its reason is shown); an enabled one asks the real backend
}
void GamingOverlay::paintEvent( QPaintEvent * ) {
	QPainter p( this ); p.setRenderHint( QPainter::Antialiasing ); double s = scale_; p.setPen( Qt::NoPen ); p.setBrush( QColor( 17, 18, 20, 215 ) ); p.drawRoundedRect( rect(), 12 * s, 12 * s ); int pad = int( 10 * s ), lineH = int( 18 * s ), y = pad;
	p.setPen( theme::text ); p.setFont( theme::font( int( 13 * s ), true ) ); p.drawText( QRect( pad, y, width() - 2 * pad - int( 30 * s ), int( 22 * s ) ), Qt::AlignVCenter, head_ ); DrawIcon( p, compact_ ? Icon::Plus : Icon::Back, exp_.adjusted( 4 * s, 4 * s, -4 * s, -4 * s ), theme::dim ); y += int( 22 * s );
	p.setFont( theme::font( int( 10 * s ) ) ); bool ok = b_->sessionSummary().inSession; p.setPen( ok ? theme::text : theme::dim ); p.drawText( QRect( pad, y, width() - 2 * pad, lineH ), Qt::AlignVCenter, p.fontMetrics().elidedText( sess_, Qt::ElideRight, width() - 2 * pad ) ); y += lineH;
	if( !ping_.isEmpty() ) { p.setPen( ping_.contains( "Not measured" ) ? theme::dim : theme::text ); p.drawText( QRect( pad, y, width() - 2 * pad, lineH ), Qt::AlignVCenter, ping_ ); y += lineH; }
	if( compact_ ) return; auto fr = b_->overlayFriends(); auto off = b_->overlayOfflineFriends();
	p.setFont( theme::font( int( 9 * s ), true ) ); p.setPen( theme::dim ); for( auto &sec : sections_ ) p.drawText( sec.r, Qt::AlignVCenter, sec.text.toUpper() );   // Steam-style groups
	auto button = [&]( const QRect &rc, const QString &label, bool on, bool accent ) { p.setPen( Qt::NoPen ); p.setBrush( on ? ( accent ? theme::accent : theme::speaking ) : QColor( 0x3a, 0x3d, 0x44 ) ); p.drawRoundedRect( rc, 12 * s, 12 * s ); p.setPen( on ? Qt::white : theme::dim ); p.setFont( theme::font( int( 10 * s ), true ) ); p.drawText( rc, Qt::AlignCenter, label ); };
	auto drawRow = [&]( const Row &r, const QPixmap &pm, bool online, const QString &status ) { int ad = int( 28 * s ); QRect av( r.r.left(), r.r.top() + int( 6 * s ), ad, ad ); DrawAvatar( p, QRectF( av ), r.key, r.name, pm );   // Chat's picture and name
		QColor dot = !online ? QColor( 0x6b, 0x70, 0x78 ) : status.startsWith( "In game" ) ? theme::accent : status == "Away" ? QColor( 0xe0, 0xb0, 0x40 ) : theme::speaking; int dd = int( 9 * s ); p.setPen( QPen( QColor( 17, 18, 20 ), 2 * s ) ); p.setBrush( dot ); p.drawEllipse( QRect( av.right() - dd + int( 2 * s ), av.bottom() - dd + int( 2 * s ), dd, dd ) );   // presence dot
		int textL = r.r.left() + ad + int( 8 * s ), textR = ( online ? r.invite.left() : r.r.right() ) - int( 6 * s ); p.setPen( online ? theme::text : theme::dim ); p.setFont( theme::font( int( 11 * s ), true ) ); p.drawText( QRect( textL, r.r.top(), textR - textL, int( 18 * s ) ), Qt::AlignVCenter, p.fontMetrics().elidedText( r.name, Qt::ElideRight, textR - textL ) );
		p.setFont( theme::font( int( 9 * s ) ) ); p.setPen( status.startsWith( "In game" ) ? theme::speaking : theme::dim ); p.drawText( QRect( textL, r.r.top() + int( 17 * s ), textR - textL, int( 12 * s ) ), Qt::AlignVCenter, p.fontMetrics().elidedText( status, Qt::ElideRight, textR - textL ) );
		if( online && r.pingText != "Not measured" ) { p.setPen( theme::text ); p.drawText( QRect( textL, r.r.top() + int( 28 * s ), textR - textL, int( 12 * s ) ), Qt::AlignVCenter, r.pingText ); } };
	for( auto &r : rows_ ) { QPixmap pm; for( auto &f : fr ) if( f.key == r.key ) pm = f.pfp; drawRow( r, pm, true, r.status );
		button( r.invite, r.invited ? "Sent" : "Invite", r.inviteEnabled && !r.invited, true ); button( r.join, "Join", r.enabled, false );
		if( !r.enabled && !r.inviteEnabled && !r.invited ) { p.setFont( theme::font( int( 8 * s ) ) ); p.setPen( theme::dim ); p.drawText( QRect( r.invite.left() - int( 64 * s ), r.join.bottom(), int( 184 * s ), int( 12 * s ) ), Qt::AlignRight | Qt::AlignVCenter, p.fontMetrics().elidedText( r.reason, Qt::ElideRight, int( 184 * s ) ) ); } }   // a short reason instead of two dead buttons
	for( auto &r : offline_ ) { QPixmap pm; for( auto &f : off ) if( f.key == r.key ) pm = f.pfp; drawRow( r, pm, false, r.status ); }
	int endY = ( !rows_.isEmpty() || !offline_.isEmpty() ) ? qMax( rows_.isEmpty() ? 0 : rows_.last().r.bottom(), offline_.isEmpty() ? 0 : offline_.last().r.bottom() ) : y + int( 6 * s ); if( rows_.isEmpty() && offline_.isEmpty() ) { p.setPen( theme::dim ); p.setFont( theme::font( int( 10 * s ) ) ); p.drawText( QRect( pad, endY, width() - 2 * pad, lineH ), Qt::AlignVCenter, "No friends yet" ); endY += lineH; }
	if( hidden_ ) { p.setPen( theme::dim ); p.setFont( theme::font( int( 9 * s ) ) ); p.drawText( QRect( pad, endY, width() - 2 * pad, lineH ), Qt::AlignVCenter, QString( "+%1 more" ).arg( hidden_ ) ); endY += lineH; }
	p.setPen( theme::accent ); p.setFont( theme::font( int( 9 * s ) ) ); p.drawText( details_, Qt::AlignVCenter, showDetails_ ? "Hide details" : "Details" ); int dy = details_.bottom();
	if( showDetails_ ) { p.setPen( theme::dim ); auto peers = b_->sessionPeers(); int n = 0; for( auto &pe : peers ) { if( n++ >= 6 ) break; QString t = ( pe.name.isEmpty() ? pe.ip : pe.name + " (" + pe.ip + ")" ) + "  " + ( pe.pingMs >= 0 ? QString::number( pe.pingMs ) + " ms" : QString( "Not measured" ) ) + ( RouteText( pe.relayed ).isEmpty() ? QString() : " · " + RouteText( pe.relayed ) ); p.drawText( QRect( pad, dy, width() - 2 * pad, lineH ), Qt::AlignVCenter, p.fontMetrics().elidedText( t, Qt::ElideRight, width() - 2 * pad ) ); dy += lineH; } if( peers.isEmpty() ) p.drawText( QRect( pad, dy, width() - 2 * pad, lineH ), Qt::AlignVCenter, "Nobody else in the session" ); }
	if( !hint_.isEmpty() ) { p.setPen( theme::dim ); p.setFont( theme::font( int( 8 * s ) ) ); p.drawText( hintR_, Qt::AlignVCenter, p.fontMetrics().elidedText( hint_, Qt::ElideRight, width() - 2 * pad ) ); }
}
// ---------------------------------------------------------------- manager
OverlayManager::OverlayManager( ChatBackend *b, RegistrarFactory mk, QObject *parent ) : QObject( parent ), b_( b ), svc_( nullptr ) {
	++instances_; reg_ = mk( [this]( int id ) { svc_.Trigger( id ); } ); svc_ = ShortcutService( reg_.get() ); svc_.onTriggered = [this]( ShortcutService::Id id ) { if( id == ShortcutService::Gaming ) toggle( OverlayKind::Gaming ); else if( id == ShortcutService::Voice ) toggle( OverlayKind::Voice ); else quitForSession(); };
	gaming_ = new GamingOverlay( b ); voice_ = new VoiceOverlay( b ); for( OverlayBase *w : { static_cast<OverlayBase *>( gaming_ ), static_cast<OverlayBase *>( voice_ ) } ) { OverlayKind k = w->kind(); connect( w, &OverlayBase::moved, this, [this, k] { commit( k ); } ); connect( w, &OverlayBase::hideRequested, this, [this, k] { if( k == OverlayKind::Gaming ) gamingShown_ = false; else voiceShown_ = false; syncVisibility(); } );
		connect( w, &OverlayBase::scaleWanted, this, [this, k]( double sc ) { Settings s = b_->settings(); cfg( s, k ).scale = sc; b_->setSettings( s ); apply(); } ); connect( w, &OverlayBase::compactWanted, this, [this, k]( bool c ) { Settings s = b_->settings(); cfg( s, k ).compact = c; b_->setSettings( s ); apply(); } ); }
	connect( b_, &ChatBackend::voiceChanged, this, [this] { syncVisibility(); } );
	{ auto *gate = new QTimer( this ); gate->setInterval( 1000 ); connect( gate, &QTimer::timeout, this, [this] { bool in = b_->sessionSummary().inSession; if( in != lastIn_ ) { lastIn_ = in; registerAll(); } } ); gate->start(); }   // a Shift+Tab-style shortcut is registered when a session starts and released when it ends
	auto rescreen = [this] { for( OverlayBase *w : { static_cast<OverlayBase *>( gaming_ ), static_cast<OverlayBase *>( voice_ ) } ) if( w->isVisible() ) place( w, b_->settings().gaming, false ); };   // monitors changed: bring any window back onto a screen that exists
	connect( qGuiApp, &QGuiApplication::screenAdded, this, rescreen ); connect( qGuiApp, &QGuiApplication::screenRemoved, this, rescreen ); apply();
}
OverlayManager::~OverlayManager() { svc_.Release(); delete gaming_; delete voice_; --instances_; }
OverlayWin &OverlayManager::cfg( Settings &s, OverlayKind k ) const { return k == OverlayKind::Gaming ? s.gaming : s.voiceOverlay; }
void OverlayManager::registerAll() {
	Settings s = b_->settings(); bool any = s.gaming.enabled || s.voiceOverlay.enabled;
	auto one = [&]( ShortcutService::Id id, const OverlayWin &w ) { Shortcut sc = w.enabled && ( !GatedToSession( w.hotkey ) || b_->sessionSummary().inSession ) ? w.hotkey : Shortcut::Disabled(); /* Shift+Tab-style keys only while a session is active */ ShortcutCheck c = svc_.Apply( id, sc ); if( !c.ok() ) { emit message( svc_.NameOf( id ) + ": " + c.message ); svc_.Apply( id, Shortcut::Disabled() ); } };   // a refused shortcut is reported and left OFF: never forced, never silently replaced
	one( ShortcutService::Gaming, s.gaming ); one( ShortcutService::Voice, s.voiceOverlay ); ShortcutCheck q = svc_.Apply( ShortcutService::Quit, any ? LegacyQuit() : Shortcut::Disabled() ); if( !q.ok() ) emit message( "Quit overlays (Ctrl+Shift+F11): " + q.message );
}
void OverlayManager::apply() {
	Settings s = b_->settings(); gaming_->applyLook( s.gaming ); voice_->applyLook( s.voiceOverlay ); registerAll(); b_->setOverlayDataWanted( s.gaming.enabled ); syncVisibility();
}
ShortcutCheck OverlayManager::setShortcut( OverlayKind k, const Shortcut &sc ) {
	Settings s = b_->settings(); OverlayWin &me = cfg( s, k ), &other = cfg( s, k == OverlayKind::Gaming ? OverlayKind::Voice : OverlayKind::Gaming ); ShortcutService::Id id = k == OverlayKind::Gaming ? ShortcutService::Gaming : ShortcutService::Voice;
	ShortcutCheck c; if( me.enabled ) c = svc_.Apply( id, sc ); else { QList<NamedShortcut> taken = { { k == OverlayKind::Gaming ? "Voice Overlay" : "Gaming Overlay", other.hotkey }, { "Quit overlays", LegacyQuit() } }; c = ValidateShortcut( sc, taken ); }   // disabled overlays are checked against the other overlay's chosen keys too
	if( !c.ok() ) return c; me.hotkey = sc; b_->setSettings( s ); return c;
}
void OverlayManager::setEnabled( OverlayKind k, bool on ) { Settings s = b_->settings(); cfg( s, k ).enabled = on; b_->setSettings( s ); if( on ) { ( k == OverlayKind::Gaming ? gamingShown_ : voiceShown_ ) = true; quit_ = false; } apply(); }
void OverlayManager::toggle( OverlayKind k ) { bool &f = k == OverlayKind::Gaming ? gamingShown_ : voiceShown_; Settings s = b_->settings(); if( !cfg( s, k ).enabled ) { emit message( QString( "The %1 is turned off in Settings." ).arg( k == OverlayKind::Gaming ? "Gaming Overlay" : "Voice Overlay" ) ); return; } if( quit_ ) { quit_ = false; f = true; } else f = !f; syncVisibility(); }   /* after the quit key, the next toggle brings the overlay back */
bool OverlayManager::shown( OverlayKind k ) const { return k == OverlayKind::Gaming ? gaming_->isVisible() : voice_->isVisible(); }
void OverlayManager::syncVisibility() {
	Settings s = b_->settings(); bool inCall = !b_->voiceRoom().isEmpty() && !b_->voiceUsers().isEmpty(); bool g = s.gaming.enabled && gamingShown_ && !quit_, v = s.voiceOverlay.enabled && voiceShown_ && !quit_ && inCall;   // the Voice Overlay never outlives its call
	if( g && !gaming_->isVisible() ) { gaming_->applyLook( s.gaming ); place( gaming_, s.gaming, false ); gaming_->show(); } else if( !g && gaming_->isVisible() ) gaming_->hide();
	if( v && !voice_->isVisible() ) { voice_->applyLook( s.voiceOverlay ); place( voice_, s.voiceOverlay, false ); voice_->show(); } else if( !v && voice_->isVisible() ) voice_->hide(); else if( v ) { voice_->applyLook( s.voiceOverlay ); }
	emit visibilityChanged();
}
void OverlayManager::place( OverlayBase *w, const OverlayWin &, bool force ) {
	Settings st = b_->settings(); const OverlayWin &s = w->kind() == OverlayKind::Gaming ? st.gaming : st.voiceOverlay; QList<QRect> avail; QScreen *target = nullptr; for( QScreen *sc : QGuiApplication::screens() ) { avail << sc->availableGeometry(); if( sc->name() == s.screen ) target = sc; } if( !target ) target = QGuiApplication::primaryScreen(); if( avail.isEmpty() || !target ) return;
	QRect scr = target->availableGeometry(); QSize sz = w->size(); QRect want;
	if( s.hasPos && !force ) want = QRect( s.pos, sz ); else want = w->kind() == OverlayKind::Gaming ? QRect( scr.left() + 24, scr.top() + 80, sz.width(), sz.height() ) : QRect( scr.right() - sz.width() - 24, scr.top() + 80, sz.width(), sz.height() );   // separate default corners
	want = ClampToScreens( want, avail ); OverlayBase *other = w->kind() == OverlayKind::Gaming ? static_cast<OverlayBase *>( voice_ ) : static_cast<OverlayBase *>( gaming_ ); if( other && other->isVisible() ) want = SafePlacement( want, other->geometry(), scr ); w->move( want.topLeft() );
}
void OverlayManager::commit( OverlayKind k ) { OverlayBase *w = k == OverlayKind::Gaming ? static_cast<OverlayBase *>( gaming_ ) : static_cast<OverlayBase *>( voice_ ); Settings s = b_->settings(); OverlayWin &c = cfg( s, k ); c.hasPos = true; c.pos = w->pos(); QScreen *sc = QGuiApplication::screenAt( w->geometry().center() ); c.screen = sc ? sc->name() : QString(); b_->setSettings( s ); }
void OverlayManager::restorePositions() { Settings s = b_->settings(); s.gaming.hasPos = false; s.voiceOverlay.hasPos = false; s.gaming.screen.clear(); s.voiceOverlay.screen.clear(); b_->setSettings( s ); if( gaming_->isVisible() ) place( gaming_, s.gaming, true ); if( voice_->isVisible() ) place( voice_, s.voiceOverlay, true ); }
void OverlayManager::quitForSession() { quit_ = true; syncVisibility(); }
}

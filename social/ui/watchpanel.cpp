#include "watchpanel.h"
#include "paint.h"
#include "theme.h"
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
namespace gl::social {
static QString T( double s ) { if ( s < 0 || s != s ) s = 0; int t = int( s + 0.5 ), h = t / 3600, m = ( t % 3600 ) / 60, x = t % 60; return h ? QString( "%1:%2:%3" ).arg( h ).arg( m, 2, 10, QChar( '0' ) ).arg( x, 2, 10, QChar( '0' ) ) : QString( "%1:%2" ).arg( m, 2, 10, QChar( '0' ) ).arg( x, 2, 10, QChar( '0' ) ); }
static const char *kBtn = "QPushButton{background:#2b5278;color:#f5f5f5;border:0;border-radius:6px;padding:5px 12px;font-size:13px} QPushButton:hover{background:#34628f} QPushButton:disabled{background:#222d3a;color:#6d7f8f} QPushButton:checked{background:#23a55a}";
static const char *kBtn2 = "QPushButton{background:#242f3d;color:#c5d6e6;border:0;border-radius:6px;padding:5px 10px;font-size:13px} QPushButton:hover{background:#2b3a4a} QPushButton:checked{background:#2b5278;color:#fff}";
WatchPanel::WatchPanel( WatchController *c, QWidget *parent ) : QFrame( parent ), c_( c ) {
	setObjectName( "watchPanel" ); setStyleSheet( "QFrame#watchPanel{background:#111b26;border-bottom:1px solid #0b1119} QLabel{color:#f5f5f5;font-size:13px} QListWidget,QPlainTextEdit,QLineEdit,QComboBox{background:#17212b;color:#f5f5f5;border:1px solid #0b1119;border-radius:6px;font-size:13px}" ); build(); hide();
	connect( c_, &WatchController::changed, this, &WatchPanel::refresh ); connect( c_, &WatchController::chatLine, this, &WatchPanel::addLog );
	tick_ = new QTimer( this ); tick_->setInterval( 500 ); connect( tick_, &QTimer::timeout, this, &WatchPanel::refresh ); tick_->start();
}
void WatchPanel::build() {
	auto *root = new QVBoxLayout( this ); root->setContentsMargins( 12, 8, 12, 8 ); root->setSpacing( 6 ); stack_ = new QStackedWidget; root->addWidget( stack_ );
	// 0: invitation
	{ auto *w = new QWidget; auto *h = new QHBoxLayout( w ); h->setContentsMargins( 0, 0, 0, 0 ); inviteText_ = new QLabel; inviteText_->setWordWrap( true ); join_ = new QPushButton( "Join" ); dismiss_ = new QPushButton( "Not now" ); join_->setStyleSheet( kBtn ); dismiss_->setStyleSheet( kBtn2 );
	  h->addWidget( inviteText_, 1 ); h->addWidget( join_ ); h->addWidget( dismiss_ ); stack_->addWidget( w );
	  connect( join_, &QPushButton::clicked, this, [this] { QString e; if ( !c_->join( room_, e ) ) QMessageBox::warning( this, "Watch together", e ); refresh(); } ); connect( dismiss_, &QPushButton::clicked, this, [this] { c_->dismissInvitation( room_ ); refresh(); } ); }
	// 1: start card
	{ auto *w = new QWidget; auto *v = new QVBoxLayout( w ); v->setContentsMargins( 0, 0, 0, 0 ); startText_ = new QLabel; startText_->setWordWrap( true ); startText_->setText( "<b>Watch together</b><br>Everyone in this chat plays the same video at the same time: play, pause and seeking are shared. Each person uses their own copy of the file (send it in the chat first if they do not have it) and their own player. GameLink starts a private room on the virtual LAN and sends the invitation to this chat." );
	  auto *h = new QHBoxLayout; startPlayers_ = new QComboBox; startPlayers_->setMinimumWidth( 260 ); start_ = new QPushButton( "Start watching together" ); cancel_ = new QPushButton( "Cancel" ); start_->setStyleSheet( kBtn ); cancel_->setStyleSheet( kBtn2 ); h->addWidget( new QLabel( "Player:" ) ); h->addWidget( startPlayers_, 1 ); h->addWidget( start_ ); h->addWidget( cancel_ );
	  v->addWidget( startText_ ); v->addLayout( h ); stack_->addWidget( w );
	  connect( startPlayers_, &QComboBox::activated, this, [this]( int i ) { QString exe = startPlayers_->itemData( i ).toString(); if ( exe == "*browse" ) { QString f = QFileDialog::getOpenFileName( this, "Choose your video player (mpv, mpv.net, AnimePlayer or VLC)", QString(), "Programs (*.exe);;All files (*)" ); if ( !f.isEmpty() ) c_->setPlayer( f ); refresh(); } else if ( !exe.isEmpty() ) c_->setPlayer( exe ); } );
	  connect( start_, &QPushButton::clicked, this, [this] { QString e; startRequested_ = false; if ( !c_->start( room_, e ) ) { QMessageBox::warning( this, "Watch together", e ); } refresh(); } ); connect( cancel_, &QPushButton::clicked, this, [this] { startRequested_ = false; refresh(); } ); }
	// 2: running
	{ auto *w = new QWidget; auto *v = new QVBoxLayout( w ); v->setContentsMargins( 0, 0, 0, 0 ); v->setSpacing( 5 );
	  head_ = new QLabel; head_->setTextFormat( Qt::RichText ); now_ = new QLabel; now_->setStyleSheet( "color:#c5d6e6" ); now_->setWordWrap( true ); hint_ = new QLabel; hint_->setStyleSheet( "color:#e5ca77" ); hint_->setWordWrap( true ); hint_->hide();
	  auto *bar = new QHBoxLayout; play_ = new QPushButton( "Play" ); ready_ = new QPushButton( "I'm ready" ); ready_->setCheckable( true ); open_ = new QPushButton( "Open file…" ); player_ = new QPushButton( "Player ▾" ); plToggle_ = new QPushButton( "Playlist" ); plToggle_->setCheckable( true ); leave_ = new QPushButton( "Leave" );
	  play_->setStyleSheet( kBtn ); ready_->setStyleSheet( kBtn2 ); open_->setStyleSheet( kBtn2 ); player_->setStyleSheet( kBtn2 ); plToggle_->setStyleSheet( kBtn2 ); leave_->setStyleSheet( "QPushButton{background:#5a2a2e;color:#f5f5f5;border:0;border-radius:6px;padding:5px 12px;font-size:13px} QPushButton:hover{background:#7a3138}" );
	  for ( auto *b : { play_, ready_, open_, player_, plToggle_ } ) bar->addWidget( b ); bar->addStretch( 1 ); bar->addWidget( leave_ );
	  auto *mid = new QHBoxLayout; users_ = new QListWidget; users_->setMaximumHeight( 88 ); users_->setFocusPolicy( Qt::NoFocus ); log_ = new QPlainTextEdit; log_->setReadOnly( true ); log_->setMaximumHeight( 88 ); log_->setMaximumBlockCount( 200 ); mid->addWidget( users_, 1 ); mid->addWidget( log_, 1 );
	  input_ = new QLineEdit; input_->setPlaceholderText( "Message to the room (also shown on the player)…" ); input_->setMaxLength( 150 );
	  plBox_ = new QWidget; auto *pv = new QHBoxLayout( plBox_ ); pv->setContentsMargins( 0, 0, 0, 0 ); playlist_ = new QListWidget; playlist_->setMaximumHeight( 96 ); auto *pb = new QVBoxLayout; auto *add = new QPushButton( "Add files…" ), *rem = new QPushButton( "Remove" ), *clr = new QPushButton( "Clear" ); for ( auto *b : { add, rem, clr } ) { b->setStyleSheet( kBtn2 ); pb->addWidget( b ); } pb->addStretch( 1 ); pv->addWidget( playlist_, 1 ); pv->addLayout( pb ); plBox_->hide();
	  v->addWidget( head_ ); v->addWidget( now_ ); v->addWidget( hint_ ); v->addLayout( bar ); v->addLayout( mid ); v->addWidget( plBox_ ); v->addWidget( input_ ); stack_->addWidget( w );
	  connect( play_, &QPushButton::clicked, this, [this] { auto s = c_->state(); c_->playPause( !s.paused ); } ); connect( ready_, &QPushButton::clicked, this, [this]( bool on ) { c_->setReady( on ); } );
	  connect( open_, &QPushButton::clicked, this, [this] { pickAndOpen(); } ); connect( player_, &QPushButton::clicked, this, [this] { playerMenu(); } ); connect( leave_, &QPushButton::clicked, this, [this] { c_->leave(); refresh(); } );
	  connect( plToggle_, &QPushButton::toggled, this, [this]( bool on ) { plBox_->setVisible( on ); emit layoutChanged(); } );
	  connect( input_, &QLineEdit::returnPressed, this, [this] { QString t = input_->text().trimmed(); if ( !t.isEmpty() ) c_->sendChat( t ); input_->clear(); } );
	  connect( add, &QPushButton::clicked, this, [this] { QStringList f = QFileDialog::getOpenFileNames( this, "Add videos to the shared playlist", QString(), "Video and audio (*.mkv *.mp4 *.avi *.webm *.mov *.m4v *.flv *.wmv *.ts *.mp3 *.flac *.ogg *.m4a *.opus);;All files (*)" ); if ( !f.isEmpty() ) c_->addToPlaylist( f ); } );
	  connect( rem, &QPushButton::clicked, this, [this] { int r = playlist_->currentRow(); if ( r >= 0 ) c_->removeFromPlaylist( r ); } ); connect( clr, &QPushButton::clicked, this, [this] { c_->clearPlaylist(); } );
	  connect( playlist_, &QListWidget::itemDoubleClicked, this, [this]( QListWidgetItem * ) { int r = playlist_->currentRow(); if ( r >= 0 ) c_->playIndex( r ); } );
	  connect( users_, &QListWidget::itemDoubleClicked, this, [this]( QListWidgetItem *it ) { QString n = it->data( Qt::UserRole ).toString(); int rdy = it->data( Qt::UserRole + 1 ).toInt(); if ( !n.isEmpty() && !it->data( Qt::UserRole + 2 ).toBool() ) c_->setOthersReady( n, rdy != 1 ); } );   // double-click somebody to set them ready / not ready
	}
}
void WatchPanel::setRoom( const QString &id, const QString &title ) { if ( room_ != id ) { startRequested_ = false; log_->clear(); } room_ = id; title_ = title; refresh(); }
void WatchPanel::showStartCard() { WatchState s = c_->state(); if ( c_->sessionRoom() == room_ && s.phase != WatchState::Idle ) { refresh(); return; } startRequested_ = !startRequested_; refresh(); }
void WatchPanel::setPage( int p ) { int was = page_; page_ = p; if ( p == 0 ) { hide(); } else { stack_->setCurrentIndex( p - 1 ); for ( int i = 0; i < stack_->count(); i++ ) stack_->widget( i )->setSizePolicy( QSizePolicy::Preferred, i == p - 1 ? QSizePolicy::Preferred : QSizePolicy::Ignored ); show(); } if ( was != p ) emit layoutChanged(); }
void WatchPanel::addLog( const QString &user, const QString &text ) { if ( c_->sessionRoom().isEmpty() || c_->sessionRoom() != room_ ) return; log_->appendPlainText( user.isEmpty() ? QString( "· " ) + text : user + ": " + text ); }
void WatchPanel::refresh() {
	if ( room_.isEmpty() ) { setPage( 0 ); return; } WatchState s = c_->state(); WatchInvite inv;
	if ( c_->sessionRoom() == room_ && s.phase != WatchState::Idle ) {
		setPage( 3 ); QString who = s.hosting ? "you host" : "joined"; QString ph = s.phase == WatchState::Connected ? "<span style='color:#4fae4e'>●</span> Watching together" : s.phase == WatchState::Reconnecting ? "<span style='color:#e5ca77'>●</span> Reconnecting…" : s.phase == WatchState::Failed ? "<span style='color:#f23f42'>●</span> Not connected" : "<span style='color:#e5ca77'>●</span> Starting…";
		head_->setText( QString( "<b>%1</b> · %2 %3 · %4%5" ).arg( ph, title_.toHtmlEscaped(), s.phase == WatchState::Connected ? QString( "(%1 in the room)" ).arg( s.users.size() ) : QString(), who, s.rttMs >= 0 ? QString( " · %1 ms" ).arg( int( s.rttMs ) ) : QString() ) );
		QString file = s.fileName.isEmpty() ? QString( "No video open here yet" ) : s.fileName; now_->setText( s.fileName.isEmpty() ? file : QString( "%1   %2 / %3   %4%5" ).arg( file, T( s.position ), T( s.duration ), s.paused ? "⏸ paused" : "▶ playing", s.setBy.isEmpty() ? QString() : " · " + s.setBy ) );
		QString hint = !s.error.isEmpty() ? s.error : QString(); if ( hint.isEmpty() && !s.playerRunning && s.phase == WatchState::Connected ) hint = "No player attached. Use “Open file…” (starts " + ( c_->preferredExe().isEmpty() ? QString( "your player" ) : QFileInfo( c_->preferredExe() ).fileName() ) + "), or “Player ▾” → Attach to open mpv."; hint_->setText( hint ); hint_->setVisible( !hint.isEmpty() );
		play_->setText( s.paused ? "Play" : "Pause" ); play_->setEnabled( s.playerRunning ); ready_->setVisible( s.readiness ); ready_->blockSignals( true ); ready_->setChecked( s.ready == 1 ); ready_->blockSignals( false ); ready_->setText( s.ready == 1 ? "Ready ✓" : "I'm ready" );
		int sel = users_->currentRow(); users_->clear();
		for ( auto &u : s.users ) { QString line = u.name + ( u.me ? " (you)" : "" ); line += u.ready == 1 ? "   ✓ ready" : u.ready == 0 ? "   … not ready" : ""; if ( !u.hasFile ) line += "   — no file"; else if ( !u.me ) line += u.sameFile ? "   · same file" : "   · different " + u.differences; else line += "   · " + QFileInfo( u.file ).fileName();
		  auto *it = new QListWidgetItem( line, users_ ); it->setData( Qt::UserRole, u.name ); it->setData( Qt::UserRole + 1, u.ready ); it->setData( Qt::UserRole + 2, u.me ); if ( u.hasFile && !u.me && !u.sameFile ) it->setForeground( QColor( 0xe5, 0xca, 0x77 ) ); else if ( u.ready == 0 ) it->setForeground( QColor( 0xa0, 0xa8, 0xb0 ) ); }
		if ( sel >= 0 && sel < users_->count() ) users_->setCurrentRow( sel );
		if ( plBox_->isVisible() || !s.playlist.isEmpty() ) { int ps = playlist_->currentRow(); playlist_->clear(); for ( int i = 0; i < s.playlist.size(); i++ ) { auto *it = new QListWidgetItem( ( i == s.playlistIndex ? "▶ " : "   " ) + s.playlist[i], playlist_ ); if ( i == s.playlistIndex ) it->setForeground( QColor( 0x4f, 0xae, 0x4e ) ); } if ( ps >= 0 && ps < playlist_->count() ) playlist_->setCurrentRow( ps ); plToggle_->setText( s.playlist.isEmpty() ? "Playlist" : QString( "Playlist (%1)" ).arg( s.playlist.size() ) ); }
		return; }
	if ( c_->invitation( room_, &inv ) ) { setPage( 1 ); QString from = c_->state().room.isEmpty() ? QString() : QString(); ( void )from; inviteText_->setText( QString( "<b>%1</b> started <b>watching together</b>. Everyone's player is kept in step: play, pause and seeking are shared.<br><span style='color:#6d7f8f'>After joining, open the same video in your player (use “Open file…”).</span>" ).arg( c_->inviterName( room_ ).toHtmlEscaped() ) ); bool busy = !c_->sessionRoom().isEmpty(); join_->setEnabled( !busy ); join_->setToolTip( busy ? "Leave your current watch session first" : QString() ); return; }
	if ( startRequested_ ) { setPage( 2 ); startPlayers_->clear(); for ( auto &p : c_->players() ) startPlayers_->addItem( p.label, p.exe ); startPlayers_->addItem( "Choose another player…", "*browse" ); int idx = startPlayers_->findData( c_->preferredExe() ); startPlayers_->setCurrentIndex( idx >= 0 ? idx : 0 ); if ( c_->preferredExe().isEmpty() && startPlayers_->count() > 1 ) c_->setPlayer( startPlayers_->itemData( 0 ).toString() ); return; }
	setPage( 0 );
}
void WatchPanel::playerMenu() {
	QMenu m( this ); m.setStyleSheet( "QMenu{background:#17212b;color:#f5f5f5;border:1px solid #0b1119} QMenu::item:selected{background:#2b5278} QMenu::separator{height:1px;background:#0b1119}" ); for ( auto &p : c_->players() ) { auto *a = m.addAction( p.label ); a->setCheckable( true ); a->setChecked( p.exe == c_->preferredExe() ); a->setData( p.exe ); }
	m.addSeparator(); auto *browse = m.addAction( "Choose another player…" ); auto *attach = m.addAction( "Attach to an mpv that is already open" ); auto *media = m.addAction( "Media folders…" ); auto *close = m.addAction( "Close the player" ); m.addSeparator();
	auto *wait = m.addAction( "Wait for everyone to be ready before playing" ); wait->setCheckable( true ); wait->setChecked( c_->unpauseMode() == WatchController::IfOthersReady ); auto *slow = m.addAction( "Slow down slightly to catch up" ); slow->setCheckable( true ); slow->setChecked( c_->slowdown() );
	QAction *r = m.exec( player_->mapToGlobal( QPoint( 0, player_->height() ) ) ); if ( !r ) return;
	if ( r == browse ) { QString f = QFileDialog::getOpenFileName( this, "Choose your video player (mpv, mpv.net, AnimePlayer or VLC)", QString(), "Programs (*.exe);;All files (*)" ); if ( !f.isEmpty() ) c_->setPlayer( f ); }
	else if ( r == attach ) { QString e; if ( !c_->attachRunning( e ) ) QMessageBox::information( this, "Watch together", e ); } else if ( r == media ) chooseMedia(); else if ( r == close ) c_->closePlayer();
	else if ( r == wait ) c_->setUnpauseMode( wait->isChecked() ? WatchController::IfOthersReady : WatchController::Always ); else if ( r == slow ) c_->setSlowdown( slow->isChecked() ); else if ( !r->data().toString().isEmpty() ) c_->setPlayer( r->data().toString() );
}
void WatchPanel::chooseMedia() { QString d = QFileDialog::getExistingDirectory( this, "Add a folder where your videos are (playlist files are looked for here)" ); if ( d.isEmpty() ) return; QStringList l = c_->mediaDirs(); if ( !l.contains( d ) ) l << d; c_->setMediaDirs( l ); }
void WatchPanel::pickAndOpen() { QString f = QFileDialog::getOpenFileName( this, "Open a video", QString(), "Video and audio (*.mkv *.mp4 *.avi *.webm *.mov *.m4v *.flv *.wmv *.ts *.mp3 *.flac *.ogg *.m4a *.opus);;All files (*)" ); if ( !f.isEmpty() ) c_->openFile( f ); }
QString WatchPanel::statusText() const { return head_ ? head_->text() : QString(); }
QStringList WatchPanel::userLines() const { QStringList o; for ( int i = 0; i < users_->count(); i++ ) o << users_->item( i )->text(); return o; }
QStringList WatchPanel::logLines() const { return log_->toPlainText().split( '\n', Qt::SkipEmptyParts ); }
}

#include "capturehide.h"
#include "notifier.h"
#include "mainwindow.h"
#include "hotkeys.h"
#include "watchpanel.h"
#include "networkdialog.h"
#include "netviewbridge.h"
#include <QPushButton>
#include <QStatusBar>
#include "overlaysettings.h"
#include <QMenu>
#include <QListWidget>
#include <QDialogButtonBox>
#include "paint.h"
#include "addfrienddialog.h"
#include "settingsdialog.h"
#include <QStatusBar>
#include <QMessageBox>
#include "widgets.h"
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QStackedLayout>
#include <QVBoxLayout>
namespace gl::social {
class ChatHeader : public QWidget {
public:
	ChatHeader( QWidget *p ) : QWidget( p ) {
		setFixedHeight( 60 ); setMouseTracking( true ); call_ = new IconButton( Icon::Phone, 40, this ); search_ = new IconButton( Icon::Search, 40, this ); watch_ = new IconButton( Icon::Screen, 40, this ); call_->setToolTip( "Voice call" ); search_->setToolTip( "Search" ); watch_->setToolTip( "Watch together" ); watch_->hide();
	}
	void set( const Room &r, bool inCall ) { r_ = r; inCall_ = inCall; call_->setColors( inCall ? theme::green : Qt::transparent, inCall ? theme::green.lighter( 110 ) : QColor( 255, 255, 255, 24 ), inCall ? Qt::white : theme::dim ); call_->setToolTip( inCall ? "Open the call" : r.voiceActive ? "Join the call" : "Start a voice call" ); call_->setBadgeDot( r.voiceActive && !inCall ); update(); }
	Room room() const { return r_; }
	IconButton *call_, *search_, *watch_; std::function<void()> onAvatar;
	void setWatch( bool available, bool inSession, bool invited ) { watch_->setVisible( available ); watch_->setColors( inSession ? theme::green : Qt::transparent, inSession ? theme::green.lighter( 110 ) : QColor( 255, 255, 255, 24 ), inSession ? Qt::white : theme::dim ); watch_->setBadgeDot( invited && !inSession ); watch_->setToolTip( inSession ? "Watch together: running (click to show)" : invited ? "Join watching together" : "Watch together" ); }   // group chats: clicking the picture changes it
protected:
	void mouseReleaseEvent( QMouseEvent *e ) override { if ( r_.group && QRectF( 14, 8, 44, 44 ).contains( e->pos() ) && onAvatar ) onAvatar(); }
	void mouseMoveEvent( QMouseEvent *e ) override { setCursor( r_.group && QRectF( 14, 8, 44, 44 ).contains( e->pos() ) ? Qt::PointingHandCursor : Qt::ArrowCursor ); }
	void resizeEvent( QResizeEvent * ) override { call_->move( width() - 52, 10 ); search_->move( width() - 98, 10 ); watch_->move( width() - 144, 10 ); }
	void paintEvent( QPaintEvent * ) override {
		QPainter p( this ); p.setRenderHint( QPainter::Antialiasing ); p.fillRect( rect(), theme::header ); p.fillRect( QRect( 0, height() - 1, width(), 1 ), theme::line );
		if ( r_.id.isEmpty() ) return; DrawAvatar( p, QRectF( 14, 8, 44, 44 ), r_.id, r_.title, r_.pfp ); p.setFont( theme::font( 16, true ) ); p.setPen( theme::text ); p.drawText( QRect( 70, 9, width() - 236, 24 ), Qt::AlignVCenter, r_.title );
		int online = 0; for ( auto &m : r_.members ) if ( m.online ) online++; QString sub = r_.group ? QString( "%1 members, %2 online" ).arg( r_.members.size() ).arg( online ) : r_.online ? "online" : "last seen recently"; if ( r_.voiceActive ) sub += QString( "  ·  %1 in voice" ).arg( r_.voiceCount );
		p.setFont( theme::font( 13 ) ); p.setPen( ( !r_.group && r_.online ) ? theme::accent : theme::dim ); p.drawText( QRect( 70, 32, width() - 236, 20 ), Qt::AlignVCenter, sub );
	}
private:
	Room r_; bool inCall_ = false;
};
MainWindow::MainWindow( ChatBackend *b, QWidget *parent ) : QMainWindow( parent ), b_( b ) {
	notifier_ = new Notifier( b_, this );
	CaptureGuard::instance().attach(); connect( b_, &ChatBackend::shareChanged, this, [this] { CaptureGuard::instance().setSharing( b_->sharing() ); } );   // while WE share, none of GameLink's own windows appear in the picture (Windows 10 2004+)
	setWindowTitle( "GameLink Chat" ); resize( 1180, 760 ); setMinimumSize( 860, 560 ); auto *root = new QWidget; setCentralWidget( root ); auto *hl = new QHBoxLayout( root ); hl->setContentsMargins( 0, 0, 0, 0 ); hl->setSpacing( 0 );
	// left: search + chat list
	auto *left = new QWidget; left->setFixedWidth( 340 ); left->setStyleSheet( "background:#17212b;" ); auto *lv = new QVBoxLayout( left ); lv->setContentsMargins( 0, 0, 0, 0 ); lv->setSpacing( 0 );
	auto *top = new QWidget; top->setFixedHeight( 60 ); auto *th = new QHBoxLayout( top ); th->setContentsMargins( 10, 8, 12, 8 ); auto *menu = new IconButton( Icon::Settings, 42 ); menu->setToolTip( "Settings" ); th->addWidget( menu ); auto *plus = new IconButton( Icon::Plus, 42 ); plus->setToolTip( "Add a friend" ); th->addWidget( plus ); plus->setToolTip( "Add a friend or start a group" ); connect( plus, &QAbstractButton::clicked, this, [this, plus] { QMenu mn( this ); QAction *a1 = mn.addAction( "Add a friend…" ), *a2 = mn.addAction( "New group…" ); QAction *c = mn.exec( plus->mapToGlobal( QPoint( 0, plus->height() ) ) ); if ( c == a1 ) addFriend(); else if ( c == a2 ) newGroup(); } );
	search_ = new QLineEdit; search_->setPlaceholderText( "Search" ); search_->setStyleSheet( "QLineEdit{background:#242f3d;color:#f5f5f5;border:1px solid transparent;border-radius:19px;padding:0 16px;font-size:14px;min-height:38px} QLineEdit:focus{border:1px solid #5288c1;background:#0e1621}" ); th->addWidget( search_ ); lv->addWidget( top );
	rooms_ = new RoomModel( b ); list_ = new RoomTree; list_->setModel( rooms_ ); list_->setItemDelegate( new RoomDelegate( list_ ) ); list_->setFrameShape( QFrame::NoFrame ); list_->setMouseTracking( true ); list_->setVerticalScrollMode( QAbstractItemView::ScrollPerPixel ); list_->setFocusPolicy( Qt::NoFocus );
	list_->setStyleSheet( "QTreeView{background:#17212b;border:0} QScrollBar:vertical{background:transparent;width:8px} QScrollBar::handle:vertical{background:#2b3a4a;border-radius:4px;min-height:40px} QScrollBar::add-line,QScrollBar::sub-line{height:0}" ); lv->addWidget( list_, 1 );
	left_ = left; hl->addWidget( left ); auto *sep = new QWidget; sep_ = sep; sep->setFixedWidth( 1 ); sep->setStyleSheet( "background:#0b1119" ); hl->addWidget( sep );
	// right: [call | conversation]
	split_ = new QSplitter( Qt::Horizontal ); split_->setHandleWidth( 1 ); split_->setStyleSheet( "QSplitter::handle{background:#0b1119}" ); hl->addWidget( split_, 1 );
	voice_ = new VoiceView( b ); voice_->hide(); overlays_ = new OverlayManager( b_, []( std::function<void( int )> cb ) { return MakeHotkeyRegistrar( std::move( cb ) ); }, this ); connect( overlays_, &OverlayManager::message, this, [this]( const QString &t ) { statusBar()->showMessage( t, 8000 ); } ); connect( voice_, &VoiceView::overlayToggleRequested, this, [this] { overlays_->toggle( OverlayKind::Voice ); } ); connect( voice_, &VoiceView::fullscreenChanged, this, [this]( bool on ) { fullscreenView( on ); } ); split_->addWidget( voice_ ); split_->setCollapsible( 0, false );
	chatPane_ = new QWidget; auto *cv = new QVBoxLayout( chatPane_ ); cv->setContentsMargins( 0, 0, 0, 0 ); cv->setSpacing( 0 ); header_ = new ChatHeader( chatPane_ ); msgs_ = new MessageView( b ); composer_ = new Composer; watchPanel_ = b->watch() ? new WatchPanel( b->watch(), chatPane_ ) : nullptr; cv->addWidget( header_ ); if ( watchPanel_ ) cv->addWidget( watchPanel_ ); cv->addWidget( msgs_, 1 ); cv->addWidget( composer_ );
	auto *emptyLbl = new QLabel( "Select a chat to start messaging" ); empty_ = emptyLbl; emptyLbl->setAlignment( Qt::AlignCenter ); empty_->setStyleSheet( "background:#0e1621;color:#6d7f8f;font-size:15px" ); split_->addWidget( empty_ ); split_->addWidget( chatPane_ ); chatPane_->hide();
	split_->setStretchFactor( 0, 1 ); split_->setStretchFactor( 1, 1 ); split_->setStretchFactor( 2, 1 );
	connect( menu, &QAbstractButton::clicked, this, [this] { showSettings(); } );
	connect( search_, &QLineEdit::textChanged, this, [this]( const QString &t ) { rooms_->setFilter( t ); if ( !cur_.isEmpty() ) { int r = rooms_->rowOf( cur_ ); if ( r >= 0 ) list_->setCurrentIndex( rooms_->index( r, 0 ) ); } } );
	connect( list_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this]( const QModelIndex &i ) { if ( !i.isValid() ) return; const Room &r = rooms_->roomOf( i ); bool voiceRow = RoomModel::isVoice( i ); if ( r.id != cur_ ) selectRoom( r.id ); if ( voiceRow && b_->voiceRoom() == r.id ) { chatShown_ = false; updateCallLayout(); } } );   // the voice row IS its room: it selects the parent and opens that room's call when we are in it
	connect( list_, &RoomTree::joinRequested, this, [this]( const QString &id ) { selectRoom( id ); b_->joinVoice( id ); } );
	connect( b, &ChatBackend::roomsChanged, this, [this] { rooms_->refresh(); list_->expandAll(); int r = rooms_->rowOf( cur_ ); if ( r >= 0 ) { list_->selectionModel()->blockSignals( true ); list_->setCurrentIndex( rooms_->index( r, 0 ) ); list_->selectionModel()->blockSignals( false ); if ( auto *c = current() ) { header_->set( *c, !b_->voiceRoom().isEmpty() && b_->voiceRoom() == cur_ ); voice_->setRoom( *c ); } } } );
	connect( b, &ChatBackend::messageAdded, this, [this]( const Message &m ) { if ( m.roomId == cur_ ) msgs_->messageAdded( m ); } );
	connect( b, &ChatBackend::messageChanged, this, [this]( const Message &m ) { if ( m.roomId == cur_ ) msgs_->messageChanged( m ); } );
	connect( b, &ChatBackend::voiceChanged, this, [this] { updateCallLayout(); } );
	connect( msgs_, &MessageView::attachmentClicked, this, [this]( const QString &id, bool save ) { onAttachment( id, save ); } );
	connect( msgs_, &MessageView::replyRequested, this, [this]( const QString &id, const QString &pv ) { composer_->setReply( id, pv ); } ); connect( msgs_, &MessageView::filesDropped, this, [this]( const QStringList &l ) { sendFiles( l ); } );
	connect( composer_, &Composer::sendText, this, [this]( const QString &t, const QString &rid ) { if ( !cur_.isEmpty() ) b_->sendText( cur_, t, rid ); } );
	connect( composer_, &Composer::attachRequested, this, [this] { QStringList f = QFileDialog::getOpenFileNames( this, "Send files" ); if ( !f.isEmpty() ) sendFiles( f ); } );
	header_->onAvatar = [this] { if ( cur_.isEmpty() ) return; QString f = QFileDialog::getOpenFileName( this, "Choose a group picture (under 256 KB)", QString(), "Images (*.png *.jpg *.jpeg *.webp *.bmp *.gif)" ); if ( !f.isEmpty() ) b_->setRoomPicture( cur_, f ); };
	if ( watchPanel_ ) { connect( header_->watch_, &QAbstractButton::clicked, this, [this] { if ( !cur_.isEmpty() ) watchPanel_->showStartCard(); } ); connect( b->watch(), &WatchController::changed, this, [this] { updateWatchHeader(); } );
		connect( b->watch(), &WatchController::invitationReceived, this, [this]( const QString &room, const QString &who ) { QString t; for ( auto &r : b_->rooms() ) if ( r.id == room ) t = r.title; statusBar()->showMessage( QString( "%1 started watching together in %2. Open the chat to join." ).arg( who.isEmpty() ? "Someone" : who, t.isEmpty() ? "a chat" : t ), 12000 ); updateWatchHeader(); } );
		connect( b->watch(), &WatchController::notice, this, [this]( const QString &t ) { statusBar()->showMessage( t, 8000 ); } ); connect( watchPanel_, &WatchPanel::layoutChanged, this, [this] { updateWatchHeader(); } ); }
	if ( b->networkAvailable() ) {   // the shared network: members, rooms and chat every PC keeps; opened from the status bar, so no existing layout changes
		auto *netBtn = new QPushButton( "Network" ); netBtn->setFlat( true ); netBtn->setToolTip( "Shared network: members, rooms, who coordinates, join requests" ); statusBar()->addPermanentWidget( netBtn ); connect( netBtn, &QPushButton::clicked, this, [this] { showNetwork(); } );
		netBridge_ = new NetViewBridge( b, this ); connect( netBridge_, &NetViewBridge::showNetworkRequested, this, [this] { showNetwork(); } );   // the Windows GUI page's "Open Network window"
		connect( b, &ChatBackend::networkChanged, this, [this] { int n = b_->networkInfo().requests.size(); if ( n > lastNetReqs_ ) statusBar()->showMessage( "Someone asked to join your network. Open Network to approve.", 10000 ); lastNetReqs_ = n; } );
	}
	connect( header_->call_, &QAbstractButton::clicked, this, [this] { if ( cur_.isEmpty() ) return; if ( b_->voiceRoom().isEmpty() ) b_->joinVoice( cur_ ); else if ( b_->voiceRoom() == cur_ ) { chatShown_ = false; updateCallLayout(); } else { b_->leaveVoice(); b_->joinVoice( cur_ ); } } );
	connect( voice_, &VoiceView::leaveRequested, this, [this] { b_->leaveVoice(); } ); connect( voice_, &VoiceView::chatToggled, this, [this]( bool on ) { setChatPanelShown( on ); } );
	connect( b, &ChatBackend::notice, this, [this]( const QString &t ) { statusBar()->showMessage( t, 7000 ); } ); statusBar()->setStyleSheet( "QStatusBar{background:#17212b;color:#c5d6e6;border-top:1px solid #0b1119}" ); statusBar()->setSizeGripEnabled( false );
	ringBar_ = new QWidget; { auto *rl = new QHBoxLayout( ringBar_ ); rl->setContentsMargins( 8, 0, 8, 0 ); ringLbl_ = new QLabel; ringLbl_->setStyleSheet( "color:#f5f5f5;font-weight:600" ); auto *join = new QPushButton( "Join" ), *decl = new QPushButton( "Decline" ); join->setStyleSheet( "QPushButton{background:#23a55a;color:white;border:0;border-radius:6px;padding:4px 14px;font-weight:600}" ); decl->setStyleSheet( "QPushButton{background:#3a4654;color:white;border:0;border-radius:6px;padding:4px 14px}" ); join->setObjectName( "ringJoin" ); decl->setObjectName( "ringDecline" ); rl->addWidget( ringLbl_ ); rl->addWidget( join ); rl->addWidget( decl );
		connect( join, &QPushButton::clicked, this, [this] { QString r = ringRoom_; ringBar_->hide(); if ( r.isEmpty() ) return; selectRoom( r ); b_->joinVoice( r ); } ); connect( decl, &QPushButton::clicked, this, [this] { b_->declineCall( ringRoom_ ); ringBar_->hide(); ringRoom_.clear(); } ); }
	statusBar()->addPermanentWidget( ringBar_ ); ringBar_->hide(); connect( b, &ChatBackend::incomingCall, this, &MainWindow::showIncomingCall );
	connect( b, &ChatBackend::voiceChanged, this, [this] { if ( !b_->voiceRoom().isEmpty() && b_->voiceRoom() == ringRoom_ ) ringBar_->hide(); } );
	setStyleSheet( "QToolTip{background:#111214;color:#f2f3f5;border:1px solid #2b2d31;padding:4px 8px}" ); updateCallLayout();
}
const Room *MainWindow::current() const { static Room r; for ( auto &x : b_->rooms() ) if ( x.id == cur_ ) { r = x; return &r; } return nullptr; }
void MainWindow::selectRoom( const QString &id ) {
	cur_ = id; b_->markRead( id ); const Room *r = current(); if ( !r ) return; int row = rooms_->rowOf( id ); if ( row >= 0 ) list_->setCurrentIndex( rooms_->index( row, 0 ) );
	msgs_->setRoom( *r ); header_->set( *r, !b_->voiceRoom().isEmpty() && b_->voiceRoom() == id ); if ( watchPanel_ ) watchPanel_->setRoom( id, r->title ); updateWatchHeader(); voice_->setRoom( *r ); composer_->clearReply(); empty_->hide(); updateCallLayout(); composer_->focusInput();
}
Room MainWindow::headerRoom() const { return header_->room(); }
void MainWindow::fullscreenView( bool on ) {   // focused viewing: the chat list and the chat panel step aside; everything is restored on exit
	if ( on ) { savedSizes_ = split_->sizes(); left_->hide(); sep_->hide(); split_->setSizes( { qMax( 300, split_->width() ), 0, 0 } ); if ( centralWidget() && centralWidget()->layout() ) centralWidget()->layout()->activate(); voice_->setFocus(); }
	else { left_->show(); sep_->show(); if ( centralWidget() && centralWidget()->layout() ) centralWidget()->layout()->activate(); if ( savedSizes_.size() == 3 ) split_->setSizes( savedSizes_ ); if ( callRoomShown() ) updateCallLayout(); }
}
void MainWindow::newGroup() {
	QDialog d( this ); d.setWindowTitle( "New group" ); auto *v = new QVBoxLayout( &d ); auto *name = new QLineEdit; name->setPlaceholderText( "Group name" ); name->setMaxLength( 40 ); v->addWidget( name ); v->addWidget( new QLabel( "Add people (you need at least one):" ) ); auto *list = new QListWidget; list->setObjectName( "people" ); v->addWidget( list );
	for ( auto &r : b_->rooms() ) if ( !r.group ) for ( auto &m : r.members ) if ( m.id != b_->myKey() ) { auto *it = new QListWidgetItem( m.name, list ); it->setFlags( it->flags() | Qt::ItemIsUserCheckable ); it->setCheckState( Qt::Unchecked ); it->setData( Qt::UserRole, m.id ); }
	auto *bb = new QDialogButtonBox( QDialogButtonBox::Ok | QDialogButtonBox::Cancel ); v->addWidget( bb ); connect( bb, &QDialogButtonBox::accepted, &d, &QDialog::accept ); connect( bb, &QDialogButtonBox::rejected, &d, &QDialog::reject ); if ( d.exec() != QDialog::Accepted ) return;
	QStringList keys; for ( int i = 0; i < list->count(); i++ ) if ( list->item( i )->checkState() == Qt::Checked ) keys << list->item( i )->data( Qt::UserRole ).toString(); QString id = b_->createGroup( name->text().trimmed(), keys ); if ( !id.isEmpty() ) selectRoom( id );
}
void MainWindow::showIncomingCall( const QString &roomId, const QString &who ) {
	if ( !b_->voiceRoom().isEmpty() && b_->voiceRoom() == roomId ) return; QString title; for ( auto &r : b_->rooms() ) if ( r.id == roomId ) title = r.title;
	ringRoom_ = roomId; ringLbl_->setText( QString( "%1 started a call in %2" ).arg( who.isEmpty() ? "Someone" : who, title.isEmpty() ? "a chat" : title ) ); ringBar_->show();
}
void MainWindow::updateWatchHeader() {
	if ( !watchPanel_ || !b_->watch() ) return; WatchController *w = b_->watch(); bool here = !cur_.isEmpty() && w->sessionRoom() == cur_; bool inv = !cur_.isEmpty() && w->invitation( cur_ ); header_->setWatch( !cur_.isEmpty(), here, inv );
	const Room *r = current(); if ( r ) watchPanel_->setRoom( cur_, r->title );
}
void MainWindow::setChatPanelShown( bool on ) { chatShown_ = on; updateCallLayout(); }
void MainWindow::updateCallLayout() {
	bool inCall = !b_->voiceRoom().isEmpty(); const Room *r = current(); bool callHere = inCall && r && b_->voiceRoom() == cur_; voice_->setVisible( callHere );
	chatPane_->setVisible( !cur_.isEmpty() && ( !callHere || chatShown_ ) ); empty_->setVisible( cur_.isEmpty() ); if ( r ) header_->set( *r, callHere );
	if ( callHere ) { voice_->setRoom( *r ); voice_->refresh(); if ( chatShown_ ) split_->setSizes( { qMax( 300, split_->width() - 400 ), 0, 400 } ); }
}
void MainWindow::onAttachment( const QString &attId, bool save ) {
	for ( auto &m : b_->messages( cur_ ) ) if ( m.att && m.att->id == attId ) {
		if ( save ) { b_->saveToDownloads( attId ); return; }
		switch ( m.att->state ) { case XferState::Idle: if ( m.att->queued ) b_->togglePause( attId ); else b_->download( attId ); break; case XferState::Active: case XferState::Paused: case XferState::WaitingForPeer: b_->togglePause( attId ); break; case XferState::PeerPaused: break; /* only the sender can resume; it continues by itself */ case XferState::Done: if ( m.att->incoming && !m.att->saved ) b_->saveToDownloads( attId ); break; } return; }
}
void MainWindow::sendFiles( const QStringList &paths ) { if ( cur_.isEmpty() ) return; for ( auto &p : paths ) b_->sendFile( cur_, p ); }
void MainWindow::addFriend() {
	AddFriendDialog d( b_->myKey(), b_->listenAddress(), this ); if ( d.exec() != QDialog::Accepted ) return; QString room = b_->addContact( d.key(), d.address() );
	if ( room.isEmpty() ) { QMessageBox::warning( this, "Add a friend", "That ID or address does not look right. The ID has 64 letters and digits (0-9, a-f); the address is like 10.77.0.5:47640; and it cannot be your own." ); return; } selectRoom( room );
}
void MainWindow::showNetwork() { if ( !netDlg_ ) { netDlg_ = new NetworkDialog( b_, this ); connect( netDlg_, &NetworkDialog::openChatRequested, this, [this]( const QString &id ) { selectRoom( id ); netDlg_->hide(); } ); } netDlg_->show(); netDlg_->raise(); netDlg_->activateWindow(); }
void MainWindow::showSettings() { OverlaySettingsPanel *ovp = overlays_ ? new OverlaySettingsPanel( overlays_, b_ ) : nullptr; SettingsDialog d( b_->settings(), this, b_, ovp ); if ( d.exec() == QDialog::Accepted ) { b_->setSettings( d.result() ); voice_->refresh(); } }
}

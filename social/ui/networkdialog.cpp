#include "networkdialog.h"
#include <QApplication>
#include "netpicture.h"
#include <QCheckBox>
#include <QFileDialog>
#include <QIcon>
#include <QPixmap>
#include <QClipboard>
#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
namespace gl::social {
static QString Ago( qint64 ms ) { if ( ms <= 0 ) return "never"; qint64 s = ( QDateTime::currentMSecsSinceEpoch() - ms ) / 1000; if ( s < 0 ) s = 0; if ( s < 5 ) return "just now"; if ( s < 60 ) return QString::number( s ) + " s ago"; if ( s < 3600 ) return QString::number( s / 60 ) + " min ago"; return QString::number( s / 3600 ) + " h ago"; }
static QString Short( const QString &k ) { return k.size() > 12 ? k.left( 6 ) + "…" + k.right( 4 ) : k; }
static QString Title( const QString &role ) { return role.isEmpty() ? role : role.left( 1 ).toUpper() + role.mid( 1 ); }
NetworkDialog::NetworkDialog( ChatBackend *b, QWidget *parent ) : QDialog( parent ), b_( b ) { setWindowTitle( "Network" ); resize( 980, 620 ); build(); connect( b_, &ChatBackend::networkChanged, this, &NetworkDialog::refresh ); tick_ = new QTimer( this ); connect( tick_, &QTimer::timeout, this, &NetworkDialog::refresh ); tick_->start( 2000 ); refresh(); }
void NetworkDialog::build() {
	auto *root = new QVBoxLayout( this ); status_ = new QLabel; status_->setWordWrap( true ); root->addWidget( status_ ); stack_ = new QStackedWidget; root->addWidget( stack_, 1 );
	// page 0: not in a network (or waiting to be approved)
	auto *p0 = new QWidget; auto *v0 = new QVBoxLayout( p0 ); hint_ = new QLabel( "A network is a group of PCs that share members, rooms and chat. Nobody has to stay online: every PC keeps its own copy, and the PCs that are online take over for the ones that are not." ); hint_->setWordWrap( true ); v0->addWidget( hint_ );
	auto *c = new QHBoxLayout; createName_ = new QLineEdit; createName_->setPlaceholderText( "Name of a new network" ); create_ = new QPushButton( "Create network" ); c->addWidget( createName_, 1 ); c->addWidget( create_ ); v0->addLayout( c );
	auto *j = new QHBoxLayout; joinId_ = new QLineEdit; joinId_->setPlaceholderText( "Network ID from a member (64 characters)" ); join_ = new QPushButton( "Ask to join" ); cancelJoin_ = new QPushButton( "Stop waiting" ); j->addWidget( joinId_, 1 ); j->addWidget( join_ ); j->addWidget( cancelJoin_ ); v0->addLayout( j );
	// join a server by its address alone
	auto *sl = new QLabel( "<b>Use a server by its address</b><br>No invite needed: GameLink asks the server for its key and shows a fingerprint. Trust it only after you compared that fingerprint with the one the server's owner gave you (by message, not through this network)." ); sl->setWordWrap( true ); sl->setTextFormat( Qt::RichText ); v0->addWidget( sl );
	auto *sr = new QHBoxLayout; srvAddr_ = new QLineEdit; srvAddr_->setPlaceholderText( "Server address, e.g. 10.20.30.40 or 10.20.30.40:47620" ); srvCheck_ = new QPushButton( "Check server" ); sr->addWidget( srvAddr_, 1 ); sr->addWidget( srvCheck_ ); v0->addLayout( sr );
	srvResult_ = new QLabel; srvResult_->setWordWrap( true ); srvResult_->setTextFormat( Qt::RichText ); srvResult_->setTextInteractionFlags( Qt::TextSelectableByMouse ); v0->addWidget( srvResult_ );
	srvVerified_ = new QCheckBox( "I compared this fingerprint with the one the server's owner gave me" ); srvTrust_ = new QPushButton( "Trust this server" ); srvReplace_ = new QPushButton( "The owner changed the key: replace it" ); auto *tb = new QHBoxLayout; tb->addWidget( srvVerified_, 1 ); tb->addWidget( srvTrust_ ); tb->addWidget( srvReplace_ ); v0->addLayout( tb );
	v0->addWidget( new QLabel( "Joining needs a member to approve you. You will only see anything after that, and nobody is added just because their PC can reach yours." ) ); v0->addStretch( 1 ); stack_->addWidget( p0 );
	// page 1: in a network
	auto *p1 = new QWidget; auto *v1 = new QVBoxLayout( p1 ); head_ = new QLabel; head_->setWordWrap( true ); v1->addWidget( head_ ); auto *sp = new QSplitter; v1->addWidget( sp, 1 );
	auto *left = new QWidget; auto *lv = new QVBoxLayout( left ); lv->setContentsMargins( 0, 0, 0, 0 ); lv->addWidget( new QLabel( "Members" ) ); members_ = new QTreeWidget; members_->setHeaderLabels( { "Name", "Role", "Status", "Address", "ID" } ); members_->setRootIsDecorated( false ); members_->header()->setStretchLastSection( false ); members_->header()->setSectionResizeMode( 0, QHeaderView::Stretch ); members_->header()->setSectionResizeMode( 1, QHeaderView::ResizeToContents ); members_->header()->setSectionResizeMode( 2, QHeaderView::ResizeToContents ); lv->addWidget( members_, 1 );
	auto *mb = new QHBoxLayout; makeAdmin_ = new QPushButton( "Make admin" ); makeMember_ = new QPushButton( "Make member" ); transfer_ = new QPushButton( "Transfer ownership" ); remove_ = new QPushButton( "Remove" ); for ( auto *x : { makeAdmin_, makeMember_, transfer_, remove_ } ) mb->addWidget( x ); lv->addLayout( mb );
	lv->addWidget( new QLabel( "Join requests" ) ); reqs_ = new QListWidget; reqs_->setMaximumHeight( 110 ); lv->addWidget( reqs_ ); auto *rb = new QHBoxLayout; approve_ = new QPushButton( "Approve as member" ); approveAdmin_ = new QPushButton( "Approve as admin" ); reject_ = new QPushButton( "Reject" ); for ( auto *x : { approve_, approveAdmin_, reject_ } ) rb->addWidget( x ); lv->addLayout( rb ); sp->addWidget( left );
	auto *mid = new QWidget; auto *mv = new QVBoxLayout( mid ); mv->setContentsMargins( 0, 0, 0, 0 ); mv->addWidget( new QLabel( "Rooms" ) ); rooms_ = new QListWidget; rooms_->setIconSize( QSize( 32, 32 ) ); mv->addWidget( rooms_, 1 ); newRoom_ = new QPushButton( "New room…" ); mv->addWidget( newRoom_ ); pic_ = new QPushButton( "Room picture…" ); picRemove_ = new QPushButton( "Remove picture" ); mv->addWidget( pic_ ); mv->addWidget( picRemove_ ); openChat_ = new QPushButton( "Calls, screen & files…" ); openChat_->setToolTip( "Opens the chat group of this room, where voice calls, screen sharing and file transfer work" ); mv->addWidget( openChat_ ); sp->addWidget( mid );
	auto *right = new QWidget; auto *rv = new QVBoxLayout( right ); rv->setContentsMargins( 0, 0, 0, 0 ); chat_ = new QPlainTextEdit; chat_->setReadOnly( true ); rv->addWidget( chat_, 1 ); input_ = new QLineEdit; input_->setPlaceholderText( "Message to the room" ); rv->addWidget( input_ );
	rv->addWidget( new QLabel( "Diagnostics" ) ); diag_ = new QPlainTextEdit; diag_->setReadOnly( true ); diag_->setMaximumHeight( 150 ); rv->addWidget( diag_ ); sp->addWidget( right ); sp->setStretchFactor( 0, 3 ); sp->setStretchFactor( 1, 1 ); sp->setStretchFactor( 2, 3 );
	auto *bot = new QHBoxLayout; copyId_ = new QPushButton( "Copy network ID" ); leave_ = new QPushButton( "Leave network" ); bot->addWidget( copyId_ ); bot->addStretch( 1 ); bot->addWidget( leave_ ); v1->addLayout( bot ); stack_->addWidget( p1 );
	connect( srvCheck_, &QPushButton::clicked, this, [this] { checkServer(); } ); connect( srvTrust_, &QPushButton::clicked, this, [this] { trustServer( false ); } ); connect( srvReplace_, &QPushButton::clicked, this, [this] { trustServer( true ); } ); connect( srvAddr_, &QLineEdit::returnPressed, this, [this] { checkServer(); } ); showProbe();
	connect( create_, &QPushButton::clicked, this, [this] { QString e; if ( !b_->networkCreate( createName_->text().trimmed().isEmpty() ? QString( "My network" ) : createName_->text().trimmed(), e ) ) showError( e ); refresh(); } );
	connect( join_, &QPushButton::clicked, this, [this] { QString e; if ( !b_->networkJoin( joinId_->text(), e ) ) showError( e ); refresh(); } );
	connect( cancelJoin_, &QPushButton::clicked, this, [this] { b_->networkLeave(); refresh(); } );
	connect( leave_, &QPushButton::clicked, this, [this] { if ( QMessageBox::question( this, "Leave network", "Leave this network on this PC? The other members keep their copies and you can ask to join again." ) == QMessageBox::Yes ) { b_->networkLeave(); room_.clear(); refresh(); } } );
	connect( copyId_, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText( last_.netId ); status_->setText( "Network ID copied. Send it to the person who should join; you approve them here." ); } );
	connect( approve_, &QPushButton::clicked, this, [this] { auto *it = reqs_->currentItem(); if ( !it ) return; QString e; if ( !b_->networkApprove( it->data( Qt::UserRole ).toString(), "member", e ) ) showError( e ); refresh(); } );
	connect( approveAdmin_, &QPushButton::clicked, this, [this] { auto *it = reqs_->currentItem(); if ( !it ) return; QString e; if ( !b_->networkApprove( it->data( Qt::UserRole ).toString(), "admin", e ) ) showError( e ); refresh(); } );
	connect( reject_, &QPushButton::clicked, this, [this] { auto *it = reqs_->currentItem(); if ( it ) b_->networkReject( it->data( Qt::UserRole ).toString() ); refresh(); } );
	connect( remove_, &QPushButton::clicked, this, [this] { QString k, r; selectedMember( k, r ); if ( k.isEmpty() ) return; QString e; if ( !b_->networkRemove( k, e ) ) showError( e ); refresh(); } );
	connect( makeAdmin_, &QPushButton::clicked, this, [this] { QString k, r; selectedMember( k, r ); if ( k.isEmpty() ) return; QString e; if ( !b_->networkSetRole( k, "admin", e ) ) showError( e ); refresh(); } );
	connect( makeMember_, &QPushButton::clicked, this, [this] { QString k, r; selectedMember( k, r ); if ( k.isEmpty() ) return; QString e; if ( !b_->networkSetRole( k, "member", e ) ) showError( e ); refresh(); } );
	connect( transfer_, &QPushButton::clicked, this, [this] { QString k, r; selectedMember( k, r ); if ( k.isEmpty() ) return; if ( QMessageBox::question( this, "Transfer ownership", "Make this member the owner? You become an administrator." ) != QMessageBox::Yes ) return; QString e; if ( !b_->networkSetRole( k, "owner", e ) ) showError( e ); refresh(); } );
	connect( newRoom_, &QPushButton::clicked, this, [this] { bool ok = false; QString n = QInputDialog::getText( this, "New room", "Room name", QLineEdit::Normal, QString(), &ok ).trimmed(); if ( !ok || n.isEmpty() ) return; QString id, e; if ( !b_->networkCreateRoom( n, QString(), id, e ) ) showError( e ); else room_ = id; refresh(); } );
	connect( pic_, &QPushButton::clicked, this, [this] { pickPicture(); } );
	connect( picRemove_, &QPushButton::clicked, this, [this] { if ( room_.isEmpty() ) return; QString e; if ( !b_->networkSetRoomPicture( room_, QByteArray(), e ) ) showError( e ); refresh(); } );
	connect( openChat_, &QPushButton::clicked, this, [this] { if ( room_.isEmpty() ) return; QString e; QString id = b_->networkOpenChat( room_, e ); if ( id.isEmpty() ) { showError( e ); return; } emit openChatRequested( id ); } );
	connect( rooms_, &QListWidget::currentItemChanged, this, [this] { auto *it = rooms_->currentItem(); room_ = it ? it->data( Qt::UserRole ).toString() : QString(); refresh(); } );
	connect( input_, &QLineEdit::returnPressed, this, [this] { send(); } ); connect( members_, &QTreeWidget::currentItemChanged, this, [this] { refresh(); } ); connect( reqs_, &QListWidget::currentItemChanged, this, [this] { refresh(); } );
}
void NetworkDialog::pickPicture() {
	if ( room_.isEmpty() ) return; QString path = QFileDialog::getOpenFileName( this, "Room picture", QString(), "Pictures (*.png *.jpg *.jpeg *.bmp *.gif *.webp);;All files (*)" ); if ( path.isEmpty() ) return;
	QByteArray out; QString e; if ( !PrepareRoomPicture( QImage( path ), out, e ) || !b_->networkSetRoomPicture( room_, out, e ) ) { showError( e ); return; } refresh();
}
void NetworkDialog::checkServer() { probe_ = b_->serverProbe( srvAddr_->text() ); showProbe(); }
void NetworkDialog::showProbe() {
	srvTrust_->setEnabled( false ); srvReplace_->setVisible( false ); srvVerified_->setEnabled( false ); srvVerified_->setChecked( false ); if ( probe_.endpoint.isEmpty() && probe_.error.isEmpty() ) { srvResult_->clear(); return; }
	if ( !probe_.ok ) { srvResult_->setText( "<span style='color:#b00020'>" + probe_.error.toHtmlEscaped() + "</span>" ); return; }
	QString fp = "<span style='font-family:monospace;font-size:14pt'><b>" + probe_.fingerprint.toHtmlEscaped() + "</b></span>"; QString head = probe_.endpoint.toHtmlEscaped() + ( probe_.region.isEmpty() ? QString() : "  (" + probe_.region.toHtmlEscaped() + ")" ) + ( probe_.rttMs >= 0 ? QString( ", answered in %1 ms" ).arg( probe_.rttMs ) : QString() );
	if ( probe_.state == "trusted" ) srvResult_->setText( head + "<br>Fingerprint " + fp + "<br><span style='color:#0a7d33'>You already trust this server and its key is the same.</span>" );
	else if ( probe_.state == "mismatch" ) { srvResult_->setText( head + "<br>Now presents " + fp + "<br><span style='color:#b00020'><b>This is NOT the key you trusted</b> (" + probe_.pinnedFingerprint.toHtmlEscaped() + "). It may be an impostor on the network. Do not continue unless the server's owner told you the key changed.</span>" ); srvReplace_->setVisible( true ); srvVerified_->setEnabled( true ); }
	else { srvResult_->setText( head + "<br>Fingerprint " + fp + "<br>First contact: nothing is trusted yet. " + probe_.note.toHtmlEscaped() ); srvTrust_->setEnabled( true ); srvVerified_->setEnabled( true ); }
}
void NetworkDialog::trustServer( bool replace ) {
	if ( !probe_.ok ) return; if ( replace && QMessageBox::warning( this, "Replace trusted key", "Replace the key you trusted for " + probe_.endpoint + " with " + probe_.fingerprint + "?\n\nOnly do this if the server's owner told you the key changed. Otherwise somebody may be impersonating the server.", QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel ) != QMessageBox::Yes ) return;
	QString e; if ( !b_->serverTrust( srvAddr_->text(), probe_, srvVerified_->isChecked(), replace, e ) ) { srvResult_->setText( "<span style='color:#b00020'>" + e.toHtmlEscaped() + "</span>" ); return; }
	probe_ = b_->serverProbe( srvAddr_->text() ); showProbe(); status_->setText( "Server trusted: " + probe_.endpoint );
}
void NetworkDialog::showError( const QString &e ) { status_->setText( e ); }
void NetworkDialog::selectedMember( QString &key, QString &role ) const { auto *it = members_ ? members_->currentItem() : nullptr; if ( !it ) return; key = it->data( 0, Qt::UserRole ).toString(); role = it->data( 1, Qt::UserRole ).toString(); }
QString NetworkDialog::currentRoom() const { return room_; }
void NetworkDialog::send() { QString t = input_->text().trimmed(); if ( t.isEmpty() || room_.isEmpty() ) return; QString e; if ( !b_->networkSend( room_, t, e ) ) { showError( e ); return; } input_->clear(); refresh(); }
void NetworkDialog::refresh() {
	if ( !b_ || refreshing_ ) return; refreshing_ = true; struct Done { bool &f; ~Done() { f = false; } } done{ refreshing_ }; NetworkInfo n = b_->networkInfo(); last_ = n;
	if ( !n.active ) {
		stack_->setCurrentIndex( 0 ); bool waiting = n.waiting; create_->setEnabled( !waiting ); createName_->setEnabled( !waiting ); join_->setEnabled( !waiting ); joinId_->setEnabled( !waiting ); cancelJoin_->setVisible( waiting );
		if ( waiting ) status_->setText( "Waiting for a member to approve you into network " + Short( n.netId ) + ". Keep GameLink running and connected to the same virtual network (GameLink session or External VLAN); you will see everything as soon as you are approved." );
		else if ( !b_->networkAvailable() ) status_->setText( "The network feature is not available: the chat could not start." ); else if ( status_->text().isEmpty() || status_->text().startsWith( "Waiting" ) || status_->text().startsWith( "Network ID" ) ) status_->setText( "You are not in a network." );
		return;
	}
	stack_->setCurrentIndex( 1 ); if ( status_->text().startsWith( "You are not" ) || status_->text().startsWith( "Waiting" ) ) status_->clear(); QString coord = n.coordinatorName.isEmpty() ? ( n.coordinator.isEmpty() ? QString( "none" ) : Short( n.coordinator ) ) : n.coordinatorName;
	int online = 0; for ( auto &m : n.members ) if ( m.online ) online++;
	head_->setText( QString( "<b>%1</b> &nbsp; ID %2 &nbsp; You are %3 &nbsp; %4 of %5 members online &nbsp; Coordinator now: <b>%6</b> &nbsp; Last change: %7" ).arg( n.name.toHtmlEscaped(), Short( n.netId ), Title( n.myRole ), QString::number( online ), QString::number( n.members.size() ), coord.toHtmlEscaped(), Ago( n.lastSyncMs ) ) );
	QString selKey, selRole; selectedMember( selKey, selRole ); members_->clear();
	for ( auto &m : n.members ) { auto *it = new QTreeWidgetItem( members_ ); it->setText( 0, m.name + ( m.me ? " (you)" : "" ) ); it->setText( 1, Title( m.role ) + ( m.coordinator ? " · coordinator" : "" ) ); it->setText( 2, m.online ? "Online" : "Offline" ); it->setText( 3, m.addr ); it->setText( 4, Short( m.key ) ); it->setData( 0, Qt::UserRole, m.key ); it->setData( 1, Qt::UserRole, m.role ); it->setToolTip( 4, m.key ); if ( m.key == selKey ) members_->setCurrentItem( it ); }
	QString reqKey; if ( auto *ri = reqs_->currentItem() ) reqKey = ri->data( Qt::UserRole ).toString(); reqs_->clear(); for ( auto &r : n.requests ) { auto *it = new QListWidgetItem( QString( "%1 wants to join  (%2)" ).arg( r.name, Short( r.key ) ) ); it->setData( Qt::UserRole, r.key ); reqs_->addItem( it ); if ( r.key == reqKey ) reqs_->setCurrentItem( it ); }
	bool admin = n.myRole == "admin" || n.myRole == "owner", owner = n.myRole == "owner"; bool hasReq = reqs_->currentItem() != nullptr; QString k, r; selectedMember( k, r ); bool other = !k.isEmpty() && k != n.myKey;
	approve_->setEnabled( admin && hasReq ); approveAdmin_->setEnabled( admin && hasReq ); reject_->setEnabled( admin && hasReq ); reqs_->setVisible( admin ); remove_->setEnabled( admin && other && r != "owner" ); makeAdmin_->setEnabled( owner && other && r == "member" ); makeMember_->setEnabled( owner && other && r == "admin" ); transfer_->setEnabled( owner && other && r != "owner" ); newRoom_->setEnabled( n.myRole != "guest" ); openChat_->setEnabled( !room_.isEmpty() ); { bool mayPic = false, has = false; for ( auto &x : n.rooms ) if ( x.id == room_ ) { mayPic = admin || x.creator == n.myKey; has = !x.picture.isEmpty(); } pic_->setEnabled( mayPic ); picRemove_->setEnabled( mayPic && has ); }
	rooms_->blockSignals( true ); rooms_->clear(); for ( auto &x : n.rooms ) { auto *it = new QListWidgetItem( x.unread > 0 ? QString( "%1  (%2 new)" ).arg( x.name ).arg( x.unread ) : x.name ); if ( x.unread > 0 ) { QFont f = it->font(); f.setBold( true ); it->setFont( f ); } if ( !x.picture.isEmpty() ) { QPixmap pm; if ( pm.loadFromData( x.picture ) ) it->setIcon( QIcon( pm ) ); } it->setData( Qt::UserRole, x.id ); rooms_->addItem( it ); if ( x.id == room_ ) rooms_->setCurrentItem( it ); } if ( !rooms_->currentItem() && rooms_->count() ) { rooms_->setCurrentRow( 0 ); room_ = rooms_->currentItem()->data( Qt::UserRole ).toString(); } if ( rooms_->count() == 0 ) room_.clear(); rooms_->blockSignals( false );
	chat_->clear(); if ( !room_.isEmpty() ) { QStringList lines; for ( auto &m : b_->networkMessages( room_ ) ) lines << QString( "[%1] %2: %3" ).arg( m.time.toString( "dd.MM HH:mm" ), m.authorName, m.text ); chat_->setPlainText( lines.join( "\n" ) ); chat_->verticalScrollBar()->setValue( chat_->verticalScrollBar()->maximum() ); }
	input_->setEnabled( !room_.isEmpty() && n.myRole != "guest" ); if ( isVisible() && isActiveWindow() && !room_.isEmpty() ) for ( auto &x : n.rooms ) if ( x.id == room_ && x.unread > 0 ) b_->networkMarkRead( room_ );   // the room on screen counts as read
	QStringList d; d << "Coordinator: " + coord + ( n.coordinator.isEmpty() ? "" : "  (only a preferred service PC: all data is on every PC, nothing is lost if it leaves)" ); d << QString( "Events held: %1%2" ).arg( n.events ).arg( n.pending ? QString( "  (%1 waiting for earlier ones)" ).arg( n.pending ) : QString() );
	d << "Servers/endpoints to try (coordinator first): " + ( n.endpoints.isEmpty() ? QString( "none reachable right now" ) : n.endpoints.join( ", " ) ); d << "Last change received or made: " + Ago( n.lastSyncMs ); if ( !n.equivocators.isEmpty() ) d << "WARNING: " + QString::number( n.equivocators.size() ) + " member(s) published conflicting events; the earlier ones win.";
	if ( online <= 1 && n.members.size() > 1 ) d << "No other member is reachable. Check that both PCs are on the same virtual network and that GameLink runs on both (External VLAN: see Diagnostics on that page)."; diag_->setPlainText( d.join( "\n" ) );
}
}

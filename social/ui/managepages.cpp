#include "managepages.h"
#include <gl/json.h>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>
#include <thread>
namespace gl::social {
namespace {
struct Reply { bool reached = false, ok = false; QString error; Json root; const Json &data() const { auto *d = root.get( "data" ); return d && d->type == Json::Obj ? *d : root; } };
Reply Parse( const QString &raw ) { Reply r; if ( raw.trimmed().isEmpty() ) { r.error = "The GameLink service is not reachable."; return r; } r.reached = true; if ( !ParseJson( raw.toStdString(), r.root ) || r.root.type != Json::Obj ) { r.error = "Unreadable answer from the service."; return r; } auto *ok = r.root.get( "ok" ); r.ok = ok && ok->type == Json::Bool && ok->b; if ( !r.ok ) r.error = QString::fromStdString( r.root.str( "error", "The service refused the request." ) ); return r; }
QString Q( const std::string &s ) { return QString::fromStdString( s ); }
QString J( const QString &s ) { QString o = "\""; for ( QChar c : s ) { if ( c == '"' || c == '\\' ) { o += '\\'; o += c; } else if ( c == '\n' ) o += "\\n"; else if ( c == '\r' ) o += "\\r"; else if ( c == '\t' ) o += "\\t"; else if ( c.unicode() < 0x20 ) o += QString( "\\u%1" ).arg( uint( c.unicode() ), 4, 16, QChar( '0' ) ); else o += c; } return o + "\""; }   // JSON string literal
// The service can take seconds (a health check waits for every server): never on the GUI thread.
void CallAsync( ChatBackend *b, QObject *ctx, const QString &req, std::function<void( const Reply & )> done ) {
	QPointer<QObject> guard( ctx );
	std::thread( [b, guard, req, done] { Reply r = Parse( b->serviceRequest( req ) ); QMetaObject::invokeMethod( qApp, [guard, done, r] { if ( guard ) done( r ); }, Qt::QueuedConnection ); } ).detach();
}
QWidget *Unavailable( QWidget *p, const QString &what ) { auto *l = new QVBoxLayout( p ); l->setContentsMargins( 0, 0, 0, 0 ); auto *t = new QLabel( what + " needs the GameLink Windows service, which is not connected in this window." ); t->setObjectName( "hint" ); t->setWordWrap( true ); l->addWidget( t ); return p; }
}

// ================================ Servers ================================
EndpointsPage::EndpointsPage( ChatBackend *b, QWidget *parent ) : QWidget( parent ), b_( b ) {
	if ( !b_ || !b_->serviceAvailable() ) { Unavailable( this, "The server list" ); return; }
	auto *v = new QVBoxLayout( this ); v->setContentsMargins( 0, 0, 0, 0 ); list_ = new QListWidget; list_->setObjectName( "endpointList" ); list_->setMinimumHeight( 150 ); v->addWidget( list_ );
	auto *row = new QHBoxLayout;
	auto mk = [&]( const char *t, std::function<void()> f ) { auto *x = new QPushButton( t ); connect( x, &QPushButton::clicked, this, f ); row->addWidget( x ); };
	mk( "Add", [this] { addOrEdit( false ); } ); mk( "Edit", [this] { addOrEdit( true ); } ); mk( "Remove", [this] { removeSelected(); } ); mk( "Check all", [this] { checkAll(); } ); mk( "Pin certificate\u2026", [this] { pinSelected(); } ); mk( "Set secret\u2026", [this] { secretSelected(); } ); row->addStretch(); v->addLayout( row );
	info_ = new QLabel( "Addresses must not contain a password or token: secrets are stored separately, protected by Windows, and are never shown again. A pinned certificate is only ever changed by you." ); info_->setObjectName( "hint" ); info_->setWordWrap( true ); v->addWidget( info_ );
	refresh();
}
QString EndpointsPage::selectedId() const { auto *it = list_->currentItem(); return it ? it->data( Qt::UserRole ).toString() : QString(); }
void EndpointsPage::refresh() {
	CallAsync( b_, this, "{\"cmd\":\"endpoint_list\"}", [this]( const Reply &r ) {
		list_->clear(); if ( !r.ok ) { info_->setText( r.error ); return; } auto *l = r.data().get( "list" ); auto *a = l ? l->get( "endpoints" ) : nullptr; if ( !a ) return;
		for ( auto &e : a->a ) { QString st = Q( e.get( "last" ) ? e.get( "last" )->str( "state", "unknown" ) : "unknown" ); int rtt = e.get( "last" ) ? (int)e.get( "last" )->num( "rttMs", -1 ) : -1; auto *en = e.get( "enabled" ); bool on = !en || en->type != Json::Bool || en->b; auto *hs = e.get( "hasSecret" ); bool sec = hs && hs->type == Json::Bool && hs->b;
			QString text = Q( e.str( "name" ) ) + "  \u2014  " + Q( e.str( "kind" ) ) + "  " + Q( e.str( "address" ) ) + "  [" + ( on ? st : QString( "disabled" ) ) + ( rtt >= 0 ? QString( ", %1 ms" ).arg( rtt ) : QString() ) + "]" + ( e.str( "tlsPin" ).empty() ? "" : "  pinned" ) + ( sec ? "  has secret" : "" );
			auto *it = new QListWidgetItem( text ); it->setData( Qt::UserRole, Q( e.str( "id" ) ) ); list_->addItem( it ); } } );
}
void EndpointsPage::addOrEdit( bool edit ) {
	QString id = selectedId(); if ( edit && id.isEmpty() ) return; QDialog d( this ); d.setWindowTitle( edit ? "Edit server" : "Add server" ); auto *f = new QFormLayout( &d ); auto *name = new QLineEdit; auto *kind = new QComboBox; kind->addItems( { "server", "update", "relay" } ); auto *addr = new QLineEdit; auto *note = new QLineEdit; auto *on = new QCheckBox( "Enabled" ); on->setChecked( true );
	addr->setPlaceholderText( "host:port  (update sources: https://host/path/)" ); f->addRow( "Name", name ); f->addRow( "Kind", kind ); f->addRow( "Address", addr ); f->addRow( "Note", note ); f->addRow( "", on );
	if ( edit ) { auto *it = list_->currentItem(); QStringList p = it->text().split( "  \u2014  " ); name->setText( p.value( 0 ) ); QStringList k = p.value( 1 ).split( "  " ); kind->setCurrentText( k.value( 0 ) ); addr->setText( k.value( 1 ).split( "  [" ).value( 0 ) ); kind->setEnabled( false ); }
	auto *bb = new QDialogButtonBox( QDialogButtonBox::Ok | QDialogButtonBox::Cancel ); f->addRow( bb ); connect( bb, &QDialogButtonBox::accepted, &d, &QDialog::accept ); connect( bb, &QDialogButtonBox::rejected, &d, &QDialog::reject ); if ( d.exec() != QDialog::Accepted ) return;
	QString req = QString( "{\"cmd\":\"%1\"%2,\"name\":%3,\"kind\":%4,\"address\":%5,\"note\":%6,\"enabled\":%7}" ).arg( edit ? "endpoint_update" : "endpoint_add", edit ? ",\"id\":" + J( id ) : QString(), J( name->text() ), J( kind->currentText() ), J( addr->text().trimmed() ), J( note->text() ), on->isChecked() ? "true" : "false" );
	CallAsync( b_, this, req, [this]( const Reply &r ) { if ( !r.ok ) QMessageBox::warning( this, "Server", r.error ); refresh(); } );   // the service validates; its message is shown as is
}
void EndpointsPage::removeSelected() { QString id = selectedId(); if ( id.isEmpty() ) return; if ( QMessageBox::question( this, "Remove server", "Remove this server and its stored secret?" ) != QMessageBox::Yes ) return; CallAsync( b_, this, "{\"cmd\":\"endpoint_remove\",\"id\":" + J( id ) + "}", [this]( const Reply &r ) { if ( !r.ok ) QMessageBox::warning( this, "Server", r.error ); refresh(); } ); }
void EndpointsPage::checkAll() { info_->setText( "Checking\u2026" ); CallAsync( b_, this, "{\"cmd\":\"endpoint_check\"}", [this]( const Reply &r ) { info_->setText( r.ok ? "Check finished." : r.error ); refresh(); } ); }
void EndpointsPage::pinSelected() {
	QString id = selectedId(); if ( id.isEmpty() ) return; info_->setText( "Reading the certificate\u2026" );
	CallAsync( b_, this, "{\"cmd\":\"endpoint_review\",\"id\":" + J( id ) + "}", [this, id]( const Reply &r ) {
		info_->setText( QString() ); if ( !r.ok ) { QMessageBox::warning( this, "Pin certificate", r.error ); return; } QString state = Q( r.data().str( "pinState" ) ), msg = Q( r.data().str( "message" ) ); auto *c = r.data().get( "check" ); QString pin = c ? Q( c->str( "observedPin" ) ) : QString();
		if ( state == "match" ) { QMessageBox::information( this, "Pin certificate", msg ); return; } if ( state == "mismatch" ) { QMessageBox::critical( this, "Certificate changed", msg ); return; }   // a changed key is never offered as "accept"
		if ( state != "unpinned" || pin.isEmpty() ) { QMessageBox::information( this, "Pin certificate", msg.isEmpty() ? "No certificate could be read here (it needs the Windows TLS check)." : msg ); return; }
		if ( QMessageBox::question( this, "Pin this certificate?", msg ) != QMessageBox::Yes ) return;
		CallAsync( b_, this, "{\"cmd\":\"endpoint_pin\",\"id\":" + J( id ) + ",\"pin\":" + J( pin ) + ",\"confirm\":true}", [this]( const Reply &r2 ) { if ( !r2.ok ) QMessageBox::warning( this, "Pin certificate", r2.error ); refresh(); } ); } );
}
void EndpointsPage::secretSelected() {
	QString id = selectedId(); if ( id.isEmpty() ) return; bool ok = false; QString s = QInputDialog::getText( this, "Set secret", "Token or password for this server (stored protected, never shown again):", QLineEdit::Password, QString(), &ok ); if ( !ok || s.isEmpty() ) return;
	CallAsync( b_, this, "{\"cmd\":\"endpoint_secret\",\"id\":" + J( id ) + ",\"secret\":" + J( s ) + "}", [this]( const Reply &r ) { if ( !r.ok ) QMessageBox::warning( this, "Secret", r.error ); refresh(); } );
}

// ================================ Network check ================================
NetCheckPage::NetCheckPage( ChatBackend *b, QWidget *parent ) : QWidget( parent ), b_( b ) {
	if ( !b_ || !b_->serviceAvailable() ) { Unavailable( this, "The network check" ); return; }
	auto *v = new QVBoxLayout( this ); v->setContentsMargins( 0, 0, 0, 0 ); auto *row = new QHBoxLayout; auto *go = new QPushButton( "Run network check" ); row->addWidget( go ); fix_ = new QPushButton( "Fix selected\u2026" ); fix_->setEnabled( false ); row->addWidget( fix_ ); undo_ = new QPushButton( "Undo GameLink's fix" ); row->addWidget( undo_ ); row->addStretch(); v->addLayout( row );
	res_ = new QListWidget; res_->setObjectName( "netFindings" ); res_->setMinimumHeight( 170 ); v->addWidget( res_ ); info_ = new QLabel( "The check only reads. A fix is offered only when you press it, shows exactly what it will change and how to undo it, and does nothing without your OK." ); info_->setObjectName( "hint" ); info_->setWordWrap( true ); v->addWidget( info_ );
	auto *r2 = new QHBoxLayout; redact_ = new QCheckBox( "Remove personal details (user name, public addresses, device IDs) from the report" ); redact_->setChecked( true ); r2->addWidget( redact_, 1 ); auto *cp = new QPushButton( "Copy report" ); r2->addWidget( cp ); v->addLayout( r2 );
	connect( go, &QPushButton::clicked, this, [this] { run(); } ); connect( fix_, &QPushButton::clicked, this, [this] { fixSelected(); } ); connect( undo_, &QPushButton::clicked, this, [this] { undoRepair(); } ); connect( cp, &QPushButton::clicked, this, [this] { copyReport(); } );
	connect( res_, &QListWidget::currentItemChanged, this, [this] { auto *it = res_->currentItem(); fix_->setEnabled( it && !it->data( Qt::UserRole ).toString().isEmpty() ); } );
}
void NetCheckPage::run() {
	info_->setText( "Checking\u2026" ); res_->clear();
	CallAsync( b_, this, "{\"cmd\":\"net_check\"}", [this]( const Reply &r ) {
		if ( !r.ok ) { info_->setText( r.error ); return; } info_->setText( "Done. Select a line to see what can be done." ); auto *a = r.data().get( "findings" ); if ( !a ) return;
		for ( auto &f : a->a ) { QString st = Q( f.str( "status" ) ); QString mark = st == "ok" ? "[OK]   " : st == "warn" ? "[!]    " : st == "fail" ? "[FAIL] " : "[--]   "; auto *it = new QListWidgetItem( mark + Q( f.str( "title" ) ) + " \u2014 " + Q( f.str( "detail" ) ) ); it->setData( Qt::UserRole, Q( f.str( "repair" ) ) ); it->setToolTip( Q( f.str( "detail" ) ) ); res_->addItem( it ); } } );
}
void NetCheckPage::fixSelected() {
	auto *it = res_->currentItem(); if ( !it ) return; QString id = it->data( Qt::UserRole ).toString(); if ( id.isEmpty() ) return;
	// the wording comes from the service's repair catalogue so the dialog always matches what will really happen
	CallAsync( b_, this, "{\"cmd\":\"net_check\"}", [this, id]( const Reply &r ) {
		QString will, undo, title; if ( auto *a = r.data().get( "repairs" ) ) for ( auto &x : a->a ) if ( Q( x.str( "id" ) ) == id ) { title = Q( x.str( "title" ) ); will = Q( x.str( "willDo" ) ); undo = Q( x.str( "undoWill" ) ); }
		if ( will.isEmpty() ) { QMessageBox::warning( this, "Fix", "This fix is not available." ); return; }
		QMessageBox m( QMessageBox::Question, title, "GameLink will:\n\n" + will + "\n\nTo undo: " + undo + "\n\nWindows may ask for administrator permission.", QMessageBox::Yes | QMessageBox::Cancel, this ); m.setButtonText( QMessageBox::Yes, "Yes, make this change" ); if ( m.exec() != QMessageBox::Yes ) return;
		CallAsync( b_, this, "{\"cmd\":\"net_repair\",\"id\":" + J( id ) + ",\"consent\":true}", [this]( const Reply &r2 ) { if ( !r2.ok ) QMessageBox::warning( this, "Fix", r2.error ); else run(); } ); } );
}
void NetCheckPage::undoRepair() { if ( QMessageBox::question( this, "Undo", "Remove the Windows Firewall rule that GameLink added?" ) != QMessageBox::Yes ) return; CallAsync( b_, this, "{\"cmd\":\"net_undo\",\"id\":\"firewall-chat\"}", [this]( const Reply &r ) { if ( !r.ok ) QMessageBox::information( this, "Undo", r.error ); else run(); } ); }
void NetCheckPage::copyReport() { CallAsync( b_, this, QString( "{\"cmd\":\"net_report\",\"redact\":%1}" ).arg( redact_->isChecked() ? "true" : "false" ), [this]( const Reply &r ) { if ( !r.ok ) { info_->setText( r.error ); return; } QApplication::clipboard()->setText( Q( r.data().str( "text" ) ) ); info_->setText( "Report copied." ); } ); }

// ================================ Compatibility ================================
CompatPage::CompatPage( ChatBackend *b, QWidget *parent ) : QWidget( parent ), b_( b ) {
	if ( !b_ || !b_->serviceAvailable() ) { Unavailable( this, "The compatibility tools" ); return; }
	auto *v = new QVBoxLayout( this ); v->setContentsMargins( 0, 0, 0, 0 ); auto *row = new QHBoxLayout; dir_ = new QLineEdit; dir_->setPlaceholderText( "Game folder, for example C:\\Games\\MyGame" ); row->addWidget( dir_, 1 ); auto *br = new QPushButton( "Browse\u2026" ); row->addWidget( br ); v->addLayout( row );
	connect( br, &QPushButton::clicked, this, [this] { QString d = QFileDialog::getExistingDirectory( this, "Game folder" ); if ( !d.isEmpty() ) dir_->setText( QDir::toNativeSeparators( d ) ); } );
	auto *r2 = new QHBoxLayout; auto mk = [&]( const char *t, std::function<void()> f ) { auto *x = new QPushButton( t ); connect( x, &QPushButton::clicked, this, f ); r2->addWidget( x ); };
	mk( "Check compatibility", [this] { call( "compat_report", "", "Compatibility" ); } ); mk( "Verify install", [this] { call( "compat_verify", "", "Verify" ); } ); mk( "Back up settings", [this] { call( "compat_backup", "", "Backup" ); } );
	mk( "Restore backup\u2026", [this] {
		if ( dir().isEmpty() ) return; CallAsync( b_, this, "{\"cmd\":\"compat_backups\",\"dir\":" + J( dir() ) + "}", [this]( const Reply &r ) {
			if ( !r.ok ) { out_->setPlainText( r.error ); return; } QStringList ids, labels; if ( auto *a = r.data().get( "backups" ) ) for ( auto &x : a->a ) { ids << Q( x.str( "id" ) ); labels << QDateTime::fromMSecsSinceEpoch( (qint64)x.num( "at" ) ).toString( "yyyy-MM-dd HH:mm" ) + QString( "  (%1 files)" ).arg( (int)x.num( "files" ) ); }
			if ( ids.isEmpty() ) { out_->setPlainText( "There is no backup for this game yet." ); return; } bool ok = false; QString pick = QInputDialog::getItem( this, "Restore settings", "Restore the settings files from:", labels, 0, false, &ok ); if ( !ok ) return;
			call( "compat_restore_backup", ",\"id\":" + J( ids.value( labels.indexOf( pick ) ) ), "Restore" ); } ); } );
	mk( "Operation log", [this] { CallAsync( b_, this, "{\"cmd\":\"compat_log\",\"n\":100}", [this]( const Reply &r ) { if ( !r.ok ) { out_->setPlainText( r.error ); return; } QStringList l; if ( auto *a = r.data().get( "entries" ) ) for ( auto &e : a->a ) { auto *ok = e.get( "ok" ); l << QDateTime::fromMSecsSinceEpoch( (qint64)e.num( "at" ) ).toString( "yyyy-MM-dd HH:mm:ss" ) + ( ok && ok->type == Json::Bool && !ok->b ? "  FAILED  " : "  " ) + Q( e.str( "op" ) ) + "  " + Q( e.str( "subject" ) ) + "  " + Q( e.str( "detail" ) ); } out_->setPlainText( l.isEmpty() ? "The log is empty." : l.join( "\n" ) ); } ); } );
	r2->addStretch(); v->addLayout( r2 ); out_ = new QPlainTextEdit; out_->setReadOnly( true ); out_->setObjectName( "compatOut" ); out_->setMinimumHeight( 170 ); v->addWidget( out_ );
	auto *h = new QLabel( "Checks run before anything is changed. Anti-cheat games are never touched. Backups cover the settings files GameLink creates; the original game files are kept next to the replaced ones." ); h->setObjectName( "hint" ); h->setWordWrap( true ); v->addWidget( h );
}
QString CompatPage::dir() const { return dir_->text().trimmed(); }
void CompatPage::call( const QString &cmd, const QString &extra, const QString &title ) {
	if ( dir().isEmpty() ) { out_->setPlainText( "Choose a game folder first." ); return; } out_->setPlainText( "Working\u2026" );
	CallAsync( b_, this, "{\"cmd\":" + J( cmd ) + ",\"dir\":" + J( dir() ) + extra + "}", [this, title, cmd]( const Reply &r ) {
		if ( !r.ok ) { out_->setPlainText( title + ": " + r.error ); return; } QStringList l;
		if ( cmd == "compat_report" ) { auto *rep = r.data().get( "report" ); if ( rep ) { l << "Result: " + Q( rep->str( "verdict" ) ); if ( auto *is = rep->get( "issues" ) ) for ( auto &i : is->a ) l << "  [" + Q( i.str( "sev" ) ) + "] " + Q( i.str( "message" ) ); } }
		else if ( cmd == "compat_verify" ) { auto *in = r.data().get( "installed" ); auto *hl = r.data().get( "healthy" ); bool inst = in && in->type == Json::Bool && in->b, ok = hl && hl->type == Json::Bool && hl->b; l << ( !inst ? "Not installed in compatibility mode." : ok ? "Installed and healthy." : "Installed, but needs attention:" );
			if ( auto *fs = r.data().get( "files" ) ) for ( auto &f : fs->a ) if ( f.str( "status" ) != "ok" ) l << "  " + Q( f.str( "rel" ) ) + ": " + Q( f.str( "status" ) ); if ( auto *ms = r.data().get( "missingSettings" ) ) for ( auto &m : ms->a ) l << "  missing: " + Q( m.s ); }
		else if ( auto *ac = r.data().get( "actions" ) ) { l << title + " done."; for ( auto &a : ac->a ) l << "  " + Q( a.s ); } else l << title + " done.";
		out_->setPlainText( l.join( "\n" ) ); } );
}
}

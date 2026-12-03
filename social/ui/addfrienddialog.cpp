#include "addfrienddialog.h"
#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>
namespace gl::social {
AddFriendDialog::AddFriendDialog( const QString &myKey, const QString &myAddr, QWidget *parent ) : QDialog( parent ) {
	setWindowTitle( "Add a friend" ); setMinimumWidth( 560 );
	setStyleSheet( "QDialog{background:#17212b} QLabel{color:#f5f5f5;font-size:14px} QLabel#hint{color:#6d7f8f;font-size:12px} QLabel#head{color:#5288c1;font-weight:bold;font-size:13px;margin-top:8px} QLineEdit{background:#0e1621;color:#f5f5f5;border:1px solid #243242;border-radius:8px;padding:7px 10px;font-size:13px}"
		"QLineEdit:focus{border:1px solid #5288c1} QPushButton{background:#242f3d;color:#f5f5f5;border:none;border-radius:8px;padding:8px 16px;font-size:14px} QPushButton:hover{background:#2d3b4c} QPushButton#ok{background:#5288c1;font-weight:bold}" );
	auto *l = new QVBoxLayout( this ); l->setContentsMargins( 24, 18, 24, 18 ); auto head = [&]( const QString &t ) { auto *x = new QLabel( t ); x->setObjectName( "head" ); l->addWidget( x ); };
	head( "YOUR DETAILS (give these to your friend)" ); auto *mine = new QLineEdit( myKey ); mine->setReadOnly( true ); l->addWidget( mine ); auto *row = new QHBoxLayout; auto *ma = new QLineEdit( myAddr ); ma->setReadOnly( true ); row->addWidget( ma, 1 ); auto *cp = new QPushButton( "Copy both" ); row->addWidget( cp ); l->addLayout( row );
	connect( cp, &QPushButton::clicked, this, [=] { QApplication::clipboard()->setText( "ID: " + myKey + "\nAddress: " + myAddr ); } );
	head( "YOUR FRIEND'S DETAILS" ); key_ = new QLineEdit; key_->setPlaceholderText( "Friend's ID (64 characters)" ); l->addWidget( key_ ); addr_ = new QLineEdit; addr_->setPlaceholderText( "Friend's address, like 10.77.0.5:47640" ); l->addWidget( addr_ );
	auto *h = new QLabel( "Friends reach each other on the GameLink virtual network, so both of you need to be in the same session or network." ); h->setObjectName( "hint" ); h->setWordWrap( true ); l->addWidget( h );
	auto *bb = new QDialogButtonBox; auto *ok = bb->addButton( "Add", QDialogButtonBox::AcceptRole ); ok->setObjectName( "ok" ); bb->addButton( "Cancel", QDialogButtonBox::RejectRole ); l->addWidget( bb ); connect( bb, &QDialogButtonBox::accepted, this, &QDialog::accept ); connect( bb, &QDialogButtonBox::rejected, this, &QDialog::reject );
}
QString AddFriendDialog::key() const { return key_->text().trimmed(); } QString AddFriendDialog::address() const { return addr_->text().trimmed(); }
}

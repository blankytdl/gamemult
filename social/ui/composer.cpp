#include "composer.h"
#include <QKeyEvent>
#include <QPainter>
namespace gl::social {
Composer::Composer( QWidget *parent ) : QWidget( parent ) {
	edit_ = new QPlainTextEdit( this ); edit_->setPlaceholderText( "Write a message…" ); edit_->setFrameShape( QFrame::NoFrame ); edit_->setFont( theme::font( 15 ) ); edit_->installEventFilter( this ); edit_->setTabChangesFocus( true );
	edit_->setStyleSheet( "QPlainTextEdit{background:transparent;color:#f5f5f5;selection-background-color:#2b5278;} " ); edit_->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
	attach_ = new IconButton( Icon::Paperclip, 44, this ); emoji_ = new IconButton( Icon::Emoji, 44, this ); send_ = new IconButton( Icon::Send, 44, this ); closeReply_ = new IconButton( Icon::Close, 30, this ); closeReply_->hide();
	attach_->setToolTip( "Attach files (or drop them on the chat)" ); send_->setColors( Qt::transparent, QColor( 255, 255, 255, 20 ), theme::accent );
	connect( attach_, &QAbstractButton::clicked, this, &Composer::attachRequested ); connect( send_, &QAbstractButton::clicked, this, [this] { submit(); } ); connect( closeReply_, &QAbstractButton::clicked, this, [this] { clearReply(); } );
	connect( edit_, &QPlainTextEdit::textChanged, this, [this] { grow(); send_->setColors( Qt::transparent, QColor( 255, 255, 255, 20 ), edit_->toPlainText().trimmed().isEmpty() ? theme::dim : theme::accent ); } ); grow();
}
void Composer::grow() { int h = qBound( 24, int( edit_->document()->size().height() ) + 4, 140 ); int extra = replyId_.isEmpty() ? 0 : 44; setFixedHeight( h + 28 + extra ); update(); QMetaObject::invokeMethod( this, [this] { /* relayout */ resize( width(), height() ); }, Qt::QueuedConnection ); }
void Composer::setReply( const QString &id, const QString &preview ) { replyId_ = id; replyPreview_ = preview; closeReply_->show(); grow(); focusInput(); }
void Composer::clearReply() { replyId_.clear(); replyPreview_.clear(); closeReply_->hide(); grow(); }
void Composer::submit() { QString t = edit_->toPlainText().trimmed(); if ( t.isEmpty() ) return; emit sendText( t, replyId_ ); edit_->clear(); clearReply(); }
bool Composer::eventFilter( QObject *o, QEvent *e ) {
	if ( o == edit_ && e->type() == QEvent::KeyPress ) { auto *k = static_cast<QKeyEvent *>( e ); if ( ( k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter ) && !( k->modifiers() & Qt::ShiftModifier ) ) { submit(); return true; } if ( k->key() == Qt::Key_Escape && !replyId_.isEmpty() ) { clearReply(); return true; } }
	return QWidget::eventFilter( o, e );
}
void Composer::resizeEvent( QResizeEvent * ) {
	int top = replyId_.isEmpty() ? 0 : 44, h = height() - top; attach_->move( 6, top + ( h - 44 ) / 2 ); send_->move( width() - 50, top + ( h - 44 ) / 2 ); emoji_->move( width() - 100, top + ( h - 44 ) / 2 );
	edit_->setGeometry( 70, top + 12, width() - 70 - 110, h - 24 ); closeReply_->move( width() - 40, 7 );
}
void Composer::paintEvent( QPaintEvent * ) {
	QPainter p( this ); p.setRenderHint( QPainter::Antialiasing ); p.fillRect( rect(), theme::sidebar ); int top = replyId_.isEmpty() ? 0 : 44;
	if ( top ) { p.setPen( Qt::NoPen ); p.setBrush( theme::accent ); p.drawRoundedRect( QRect( 58, 8, 3, 30 ), 1.5, 1.5 ); p.setFont( theme::font( 13, true ) ); p.setPen( theme::accent ); p.drawText( QRect( 70, 6, width() - 150, 16 ), Qt::AlignVCenter, "Reply" ); p.setFont( theme::font( 13 ) ); p.setPen( theme::text ); p.drawText( QRect( 70, 22, width() - 150, 16 ), Qt::AlignVCenter, p.fontMetrics().elidedText( replyPreview_, Qt::ElideRight, width() - 150 ) ); DrawIcon( p, Icon::Back, QRectF( 22, 12, 22, 22 ), theme::accent ); }
	QRectF box( 52, top + 8, width() - 52 - 56, height() - top - 16 ); p.setPen( Qt::NoPen ); p.setBrush( QColor( 0x0e, 0x16, 0x21 ) ); p.drawRoundedRect( box, 20, 20 );
}
}

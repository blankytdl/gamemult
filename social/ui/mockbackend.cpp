#include "mockbackend.h"
#include <QFileInfo>
#include <QPainter>
#include <QRandomGenerator>
#include <QStandardPaths>
namespace gl::social {
static QDateTime Ago( int mins ) { return QDateTime::currentDateTime().addSecs( -mins * 60 ); }
QPixmap MockBackend::fakePhoto( const QString &label, const QColor &a, const QColor &b, int w, int h ) const {
	QPixmap pm( w, h ); QPainter p( &pm ); p.setRenderHint( QPainter::Antialiasing ); QLinearGradient g( 0, 0, w, h ); g.setColorAt( 0, a ); g.setColorAt( 1, b ); p.fillRect( pm.rect(), g );
	p.setPen( QColor( 255, 255, 255, 70 ) ); for ( int i = 0; i < 6; i++ ) p.drawEllipse( QPointF( w * ( 0.15 + 0.14 * i ), h * ( 0.7 - 0.07 * ( i % 3 ) ) ), 26 + i * 6, 26 + i * 6 );
	p.setPen( Qt::white ); QFont f( "Inter" ); f.setPixelSize( 26 ); f.setBold( true ); p.setFont( f ); p.drawText( pm.rect(), Qt::AlignCenter, label ); return pm;
}
QPixmap MockBackend::fakeScreen( int w, int h ) const {   // a pretend game window, so the stream tile can be judged
	QPixmap pm( w, h ); QPainter p( &pm ); p.setRenderHint( QPainter::Antialiasing ); QLinearGradient g( 0, 0, 0, h ); g.setColorAt( 0, QColor( 0x3b, 0x5d, 0x3a ) ); g.setColorAt( 1, QColor( 0x1c, 0x2b, 0x1f ) ); p.fillRect( pm.rect(), g );
	p.setPen( Qt::NoPen ); p.setBrush( QColor( 0x2a, 0x40, 0x2a ) ); for ( int i = 0; i < 9; i++ ) p.drawRect( QRect( w * i / 9, h * 0.62 + ( i % 3 ) * 10, w / 9 + 2, h ) );
	p.setBrush( QColor( 0xd9, 0xb0, 0x4a ) ); for ( int i = 0; i < 5; i++ ) p.drawRoundedRect( QRect( int( w * ( 0.18 + 0.15 * i ) ), int( h * 0.45 ), 26, 26 ), 5, 5 );
	p.setBrush( QColor( 0, 0, 0, 150 ) ); p.drawRect( 0, 0, w, 26 ); p.setPen( Qt::white ); QFont f( "Inter" ); f.setPixelSize( 14 ); p.setFont( f ); p.drawText( QRect( 10, 0, w, 26 ), Qt::AlignVCenter, "Generals · Shadow Valley     Gold 2450   Power 12/20" ); return pm;
}
QPixmap MockBackend::fakePfp( const QColor &a, const QColor &b ) const { return fakePhoto( "", a, b, 96, 96 ); }
MockBackend::MockBackend( QObject *parent, bool animate ) : ChatBackend( parent ) {
	set_.name = "Alex"; set_.downloadDir = QStandardPaths::writableLocation( QStandardPaths::DownloadLocation ) + "/GameLink";
	auto mem = []( const QString &id, const QString &n, bool on, QPixmap pf = QPixmap() ) { Member m; m.id = id; m.name = n; m.online = on; m.pfp = pf; return m; };
	Member maya = mem( "maya", "Maya Ortiz", true, fakePfp( QColor( 0xff, 0x8a, 0x65 ), QColor( 0xc2, 0x18, 0x5b ) ) ), dima = mem( "dima", "Dmitri Volkov", false ), sam = mem( "sam", "Sam", true ), lena = mem( "lena", "Lena K.", true ), me = mem( "me", "Alex", true );
	Room squad; squad.id = "squad"; squad.title = "Squad Night"; squad.group = true; squad.members = { me, maya, dima, sam }; squad.unread = 3; squad.voiceActive = true; squad.voiceCount = 3;
	Room m1; m1.id = "maya"; m1.title = maya.name; m1.members = { me, maya }; m1.pfp = maya.pfp; m1.online = true; m1.unread = 0;
	Room d1; d1.id = "dima"; d1.title = dima.name; d1.members = { me, dima }; d1.online = false;
	Room lan; lan.id = "lan"; lan.title = "LAN Party · Generals"; lan.group = true; lan.members = { me, maya, sam, lena, dima }; lan.unread = 12;
	Room s1; s1.id = "sam"; s1.title = "Sam"; s1.members = { me, sam }; s1.online = true;
	rooms_ = { squad, m1, d1, lan, s1 };
	auto add = [&]( const QString &room, const QString &from, const QString &text, int minsAgo, Delivery d = Delivery::Read ) {
		Message m; m.id = QString::number( next_++ ); m.roomId = room; m.senderId = from; m.outgoing = from == "me"; m.text = text; m.time = Ago( minsAgo ); m.delivery = d;
		for ( auto &r : rooms_ ) if ( r.id == room ) for ( auto &mm : r.members ) if ( mm.id == from ) m.senderName = mm.name; msgs_[room].append( m ); return &msgs_[room].last();
	};
	add( "squad", "maya", "Anyone up for Generals tonight? I fixed my router, UPnP finally works 🎉", 1500 );
	add( "squad", "me", "Yes! Hosting from my PC this time, no server needed.", 1490 );
	add( "squad", "sam", "I can join around 9. Sending the map pack I made.", 1480 );
	{ Message *m = add( "squad", "sam", "", 1478 ); Attachment a; a.id = "a1"; a.name = "shadow_valley_v3.zip"; a.size = 48'300'000; a.done = a.size; a.state = XferState::Done; a.saved = true; m->att = a; }
	add( "squad", "dima", "Count me in. Will be online after work", 700 );
	{ Message *m = add( "squad", "maya", "Look at the new loading screen I made", 62 ); Attachment a; a.id = "a2"; a.name = "loading_screen.png"; a.size = 2'400'000; a.done = a.size; a.image = true; a.thumb = fakePhoto( "loading_screen.png", QColor( 0x1e, 0x88, 0xe5 ), QColor( 0x8e, 0x24, 0xaa ) ); m->att = a; }
	{ Message *m = add( "squad", "me", "Looks great! Here is the full recording of last night", 55, Delivery::Read ); m->replyToText = "Maya Ortiz: Look at the new loading screen I made"; }
	{ Message *m = add( "squad", "me", "", 54, Delivery::Sent ); Attachment a; a.id = "a3"; a.name = "last_night_match.mp4"; a.size = 912'000'000; a.done = 0; a.state = XferState::Active; a.incoming = false; a.sources = 0; m->att = a; m->delivery = Delivery::Sent; }
	{ Message *m = add( "squad", "sam", "", 12 ); Attachment a; a.id = "a4"; a.name = "maps_pack_part2.7z"; a.size = 640'000'000; a.done = 252'000'000; a.state = XferState::Active; a.speedKBps = 5200; a.sources = 3; m->att = a; }
	{ Message *m = add( "squad", "maya", "", 9 ); Attachment a; a.id = "a5"; a.name = "mod_textures_hd.rar"; a.size = 1'800'000'000; a.done = 730'000'000; a.state = XferState::Paused; m->att = a; }
	{ Message *m = add( "squad", "maya", "Balance patch notes, read before we play", 30 ); Attachment a; a.id = "a7"; a.name = "balance_patch_notes.pdf"; a.size = 1'200'000; a.state = XferState::Idle; m->att = a; }
	{ Message *m = add( "squad", "sam", "", 20 ); Attachment a; a.id = "a8"; a.name = "sam_replays.zip"; a.size = 220'000'000; a.done = 88'000'000; a.state = XferState::PeerPaused; m->att = a; }
	{ Message *m = add( "squad", "me", "", 15, Delivery::Sent ); Attachment a; a.id = "a9"; a.name = "my_mod_pack.zip"; a.size = 75'000'000; a.done = 0; a.state = XferState::Paused; a.incoming = false; m->att = a; }
	add( "squad", "sam", "ok joining voice in 5", 3, Delivery::Sent ); add( "squad", "maya", "bring snacks 😄", 2 ); add( "squad", "dima", "downloading the map pack now", 1 );
	add( "maya", "maya", "Hey! Did you get my invite?", 130 ); add( "maya", "me", "Got it, joining now", 128 );
	{ Message *m = add( "dima", "dima", "", 400 ); Attachment a; a.id = "a6"; a.name = "replay_0412.rep"; a.size = 12'400'000; a.done = 3'100'000; a.state = XferState::WaitingForPeer; m->att = a; }
	add( "dima", "me", "No rush, it continues when you are back online", 395 );
	add( "lan", "lena", "Who is hosting?", 20 ); add( "lan", "sam", "Alex", 19 ); add( "sam", "sam", "gg earlier", 900 );
	for ( auto &r : rooms_ ) if ( !msgs_[r.id].isEmpty() ) { r.lastTime = msgs_[r.id].last().time; r.lastText = msgs_[r.id].last().att ? QString( "📎 " ) + msgs_[r.id].last().att->name : msgs_[r.id].last().text; }
	if ( animate ) { connect( &timer_, &QTimer::timeout, this, [this] { tick(); } ); timer_.start( 250 ); }
}
Message *MockBackend::find( const QString &attId, int *roomIdx ) {
	Q_UNUSED( roomIdx ); for ( auto it = msgs_.begin(); it != msgs_.end(); ++it ) for ( auto &m : it.value() ) if ( m.att && m.att->id == attId ) return &m; return nullptr;
}
void MockBackend::tick() {
	tickN_++;
	for ( auto it = msgs_.begin(); it != msgs_.end(); ++it ) for ( auto &m : it.value() ) if ( m.att && m.att->state == XferState::Active ) {
		Attachment &a = *m.att; qint64 step = qMax<qint64>( a.size / 400, 400'000 ); a.done = qMin( a.size, a.done + step ); a.speedKBps = int( step * 4 / 1024 ); if ( !a.incoming ) a.sources = 2;
		if ( a.done >= a.size ) { a.state = XferState::Done; a.speedKBps = 0; } emit messageChanged( m );
	}
	if ( !voiceRoom_.isEmpty() && tickN_ % 4 == 0 ) { for ( auto &u : voice_ ) if ( u.id == "maya" || u.id == "sam" ) u.speaking = QRandomGenerator::global()->bounded( 3 ) == 0; if ( muted_ ) for ( auto &u : voice_ ) if ( u.id == "me" ) u.speaking = false; emit voiceChanged(); }
}
void MockBackend::sendText( const QString &roomId, const QString &text, const QString &replyToId ) {
	Message m; m.id = QString::number( next_++ ); m.roomId = roomId; m.senderId = "me"; m.senderName = "Alex"; m.outgoing = true; m.text = text; m.time = QDateTime::currentDateTime(); m.delivery = Delivery::Sending;
	for ( auto &o : msgs_[roomId] ) if ( o.id == replyToId ) m.replyToText = ( o.senderName.isEmpty() ? QString() : o.senderName + ": " ) + ( o.text.isEmpty() && o.att ? o.att->name : o.text );
	msgs_[roomId].append( m ); for ( auto &r : rooms_ ) if ( r.id == roomId ) { r.lastText = text; r.lastTime = m.time; } emit messageAdded( m ); emit roomsChanged();
	QString id = m.id; QTimer::singleShot( 400, this, [this, roomId, id] { for ( auto &x : msgs_[roomId] ) if ( x.id == id ) { x.delivery = Delivery::Sent; emit messageChanged( x ); } } );
	QTimer::singleShot( 1400, this, [this, roomId, id] { for ( auto &x : msgs_[roomId] ) if ( x.id == id ) { x.delivery = Delivery::Read; emit messageChanged( x ); } } );
}
void MockBackend::sendFile( const QString &roomId, const QString &path ) {
	QFileInfo fi( path ); Message m; m.id = QString::number( next_++ ); m.roomId = roomId; m.senderId = "me"; m.outgoing = true; m.time = QDateTime::currentDateTime(); m.delivery = Delivery::Sent;
	Attachment a; a.id = "u" + m.id; a.name = fi.fileName(); a.size = qMax<qint64>( fi.size(), 1'000'000 ); a.state = XferState::Active; a.incoming = false; m.att = a; msgs_[roomId].append( m ); emit messageAdded( m );
}
void MockBackend::download( const QString &attId ) { if ( Message *m = find( attId ) ) if ( m->att->state == XferState::Idle ) { m->att->state = XferState::Active; m->att->sources = 2; emit messageChanged( *m ); } }
void MockBackend::saveToDownloads( const QString &attId ) { if ( Message *m = find( attId ) ) if ( m->att->state == XferState::Done ) { m->att->saved = true; emit messageChanged( *m ); } }
void MockBackend::togglePause( const QString &attId ) {
	if ( Message *m = find( attId ) ) { auto &s = m->att->state; if ( s == XferState::Active ) s = XferState::Paused; else if ( s == XferState::Paused ) s = XferState::Active; /* PeerPaused: only the sender can resume */ m->att->speedKBps = 0; emit messageChanged( *m ); }
}
void MockBackend::markRead( const QString &roomId ) { for ( auto &r : rooms_ ) if ( r.id == roomId && r.unread ) { r.unread = 0; emit roomsChanged(); } }
static VoiceUser VU( const QString &id, const QString &n, bool muted = false, bool deaf = false, bool share = false ) { VoiceUser u; u.id = id; u.name = n; u.muted = muted; u.deafened = deaf; u.sharing = share; return u; }
void MockBackend::joinVoice( const QString &roomId ) {
	voiceRoom_ = roomId; muted_ = deafened_ = sharing_ = false;
	voice_ = { VU( "me", "Alex" ), VU( "maya", "Maya Ortiz" ), VU( "sam", "Sam", false, false, demoShare_ ), VU( "dima", "Dmitri Volkov", true ) };
	for ( auto &u : voice_ ) if ( u.id == "maya" ) u.pfp = fakePfp( QColor( 0xff, 0x8a, 0x65 ), QColor( 0xc2, 0x18, 0x5b ) );
	voice_[1].speaking = true; for ( auto &u : voice_ ) if ( u.id == "sam" && demoShare_ ) { u.stream = fakeScreen( 1280, 720 ); u.streamInfo = "1080p · 60 fps"; } emit voiceChanged();
}
void MockBackend::leaveVoice() { voiceRoom_.clear(); voice_.clear(); sharing_ = false; emit voiceChanged(); }
void MockBackend::setMuted( bool m ) { muted_ = m; for ( auto &u : voice_ ) if ( u.id == "me" ) u.muted = m; emit voiceChanged(); }
void MockBackend::setDeafened( bool d ) { deafened_ = d; if ( d ) muted_ = true; for ( auto &u : voice_ ) if ( u.id == "me" ) { u.deafened = d; u.muted = muted_; } emit voiceChanged(); }
void MockBackend::startShare( ShareRes res, int fps ) { sharing_ = true; shareRes_ = res; for ( auto &u : voice_ ) if ( u.id == "me" ) { u.sharing = true; u.stream = fakeScreen( 1280, 720 ); u.streamInfo = ResLabel( res ) + " · " + QString::number( fps ) + " fps"; } emit voiceChanged(); }
void MockBackend::stopShare() { sharing_ = false; for ( auto &u : voice_ ) if ( u.id == "me" ) { u.sharing = false; u.stream = QPixmap(); } emit voiceChanged(); }
}

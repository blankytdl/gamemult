#include "settingsdialog.h"
#include "paint.h"
#include "theme.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QFile>
#include <QHBoxLayout>
#include <QDialogButtonBox>
#include <QMessageBox>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include "managepages.h"
#include <QProgressBar>
#include <QPainter>
#include <QGridLayout>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QUrl>
#include <QVBoxLayout>
#include "voiceaudio.h"
namespace gl::social {
static QLabel *Head( const QString &t ) { auto *l = new QLabel( t ); l->setStyleSheet( "color:#5288c1;font-weight:bold;font-size:13px;margin-top:10px" ); return l; }
SettingsDialog::SettingsDialog( const Settings &s, QWidget *parent, ChatBackend *backend, QWidget *extraPanel ) : QDialog( parent ), b_( backend ), s_( s ), pfpPath_( s.pfpPath ) {
	setWindowTitle( "Settings" ); setMinimumSize( 700, 460 ); resize( 840, 640 );
	setStyleSheet( "QDialog{background:#17212b} QLabel{color:#f5f5f5;font-size:14px} QLabel#hint{color:#6d7f8f;font-size:12px} QLineEdit,QSpinBox,QComboBox{background:#0e1621;color:#f5f5f5;border:1px solid #243242;border-radius:8px;padding:7px 10px;font-size:14px;min-height:20px}"
		"QLineEdit:focus,QSpinBox:focus,QComboBox:focus{border:1px solid #5288c1} QComboBox QAbstractItemView{background:#0e1621;color:#f5f5f5;selection-background-color:#2b5278;border:1px solid #243242} QComboBox::drop-down{border:none;width:22px}"
		"QPushButton{background:#242f3d;color:#f5f5f5;border:none;border-radius:8px;padding:8px 16px;font-size:14px} QPushButton:hover{background:#2d3b4c} QPushButton#ok{background:#5288c1;font-weight:bold} QPushButton#ok:hover{background:#6197d1} QCheckBox{color:#f5f5f5;font-size:14px}" );
	auto *outer = new QVBoxLayout( this ); outer->setContentsMargins( 24, 18, 24, 18 ); outer->setSpacing( 10 );
	search_ = new QLineEdit; search_->setObjectName( "settingsSearch" ); search_->setPlaceholderText( "Search settings…" ); search_->setClearButtonEnabled( true ); outer->addWidget( search_ );
	auto *body = new QHBoxLayout; body->setSpacing( 14 ); outer->addLayout( body, 1 );
	cats_ = new QListWidget; cats_->setObjectName( "settingsCategories" ); cats_->setFixedWidth( 176 ); cats_->setFrameShape( QFrame::NoFrame ); cats_->setStyleSheet( "QListWidget{background:#0e1621;border-radius:10px;padding:6px;outline:none} QListWidget::item{color:#c9d3dc;padding:9px 12px;border-radius:7px;font-size:14px} QListWidget::item:selected{background:#2b5278;color:#ffffff} QListWidget::item:hover:!selected{background:#17212b}" ); body->addWidget( cats_ );
	auto *scroll = new QScrollArea; scroll->setObjectName( "settingsScroll" ); scroll->setWidgetResizable( true ); scroll->setFrameShape( QFrame::NoFrame ); scroll->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff ); body->addWidget( scroll, 1 );
	auto *content = new QWidget; content->setObjectName( "settingsContent" ); scroll->setWidget( content ); auto *root = new QVBoxLayout( content ); root->setContentsMargins( 0, 0, 14, 0 ); root->setSpacing( 14 );
	struct Sec { QWidget *w; QString kw; QListWidgetItem *item; }; std::vector<Sec> secs; QVBoxLayout *lay = root;   // every section below is its own widget, so the category list can jump to it and the search can hide it
	auto section = [&]( const QString &id, const QString &head, const QString &label, const QString &kw ) { auto *g = new QWidget; g->setObjectName( "sec_" + id ); lay = new QVBoxLayout( g ); lay->setContentsMargins( 0, 0, 0, 0 ); lay->setSpacing( 6 ); root->addWidget( g ); lay->addWidget( Head( head ) );
		auto *it = new QListWidgetItem( label, cats_ ); it->setData( Qt::UserRole, id ); secs.push_back( { g, label + " " + kw, it } ); };
	section( "profile", "PROFILE", "Profile", "name picture avatar photo display" ); auto *row = new QHBoxLayout; pfp_ = new QLabel; pfp_->setFixedSize( 64, 64 ); row->addWidget( pfp_ ); auto *col = new QVBoxLayout; name_ = new QLineEdit( s.name ); name_->setPlaceholderText( "Your name" ); col->addWidget( name_ ); auto *pb = new QPushButton( "Choose picture…" ); col->addWidget( pb ); row->addLayout( col, 1 ); lay->addLayout( row ); connect( pb, &QPushButton::clicked, this, [this] { pickPfp(); } );
	section( "downloads", "DOWNLOADS AND CHAT", "Downloads and chat", "download folder save photos images automatic notifications pop-up desktop" ); auto *dr = new QHBoxLayout; folder_ = new QLineEdit( s.downloadDir ); dr->addWidget( folder_, 1 ); auto *br = new QPushButton( "Browse…" ); dr->addWidget( br ); lay->addLayout( dr ); connect( br, &QPushButton::clicked, this, [this] { pickFolder(); } );
	auto *dh = new QLabel( "Files you choose to download are saved here. Photos and chat history stay in the cache." ); dh->setObjectName( "hint" ); dh->setWordWrap( true ); lay->addWidget( dh );
	auto *ap = new QCheckBox( "Download small photos automatically" ); ap->setChecked( s.autoDownloadImages ); ap->setObjectName( "autoPhotos" ); lay->addWidget( ap ); auto *ah = new QLabel( "Files and videos always wait for you to tap Download. Either side can pause a transfer at any time." ); ah->setObjectName( "hint" ); ah->setWordWrap( true ); lay->addWidget( ah );
	auto *nt = new QCheckBox( "Show desktop notifications for new messages and calls" ); nt->setChecked( s.desktopNotifications ); nt->setObjectName( "desktopNotifications" ); lay->addWidget( nt ); auto *nh = new QLabel( "Only while GameLink is in the background. They are never shown while you share your screen if \"Hide GameLink notifications while I share\" is on. Windows Focus Assist is not read." ); nh->setObjectName( "hint" ); nh->setWordWrap( true ); lay->addWidget( nh );
	section( "cache", "CACHE", "Cache", "storage disk space clear limit" ); auto *cr = new QHBoxLayout; cr->addWidget( new QLabel( "Keep at most" ) ); cache_ = new QSpinBox; cache_->setRange( 100, 200000 ); cache_->setSingleStep( 256 ); cache_->setSuffix( " MB" ); cache_->setValue( s.cacheLimitMB ); cr->addWidget( cache_ ); cr->addStretch(); lay->addLayout( cr );
	cacheUse_ = new QLabel; cacheUse_->setObjectName( "cacheUse" ); cacheUse_->setWordWrap( true ); lay->addWidget( cacheUse_ ); auto *cr2 = new QHBoxLayout; clear_ = new QPushButton( "Clear cache…" ); clear_->setObjectName( "clearCache" ); cr2->addWidget( clear_ ); cr2->addStretch(); lay->addLayout( cr2 );
	cacheMsg_ = new QLabel; cacheMsg_->setObjectName( "cacheMsg" ); cacheMsg_->setWordWrap( true ); cacheMsg_->hide(); lay->addWidget( cacheMsg_ );
	auto *chint = new QLabel( "The cache holds attachments you downloaded from other people (and partial downloads you can resume). It never includes your own files, copies saved to your download folder, chat history, or your identity. When it grows past the limit, the files you used longest ago are removed first; anything being downloaded or used right now is kept, so the cache can briefly exceed the limit." ); chint->setObjectName( "hint" ); chint->setWordWrap( true ); lay->addWidget( chint );
	section( "transfers", "TRANSFERS AND BANDWIDTH", "Transfers", "bandwidth speed limit download upload queue slow network" );
	{ auto mk = [&]( const char *name, int v, int lo, int hi, const char *suffix, const char *special ) { auto *sp = new QSpinBox; sp->setObjectName( name ); sp->setRange( lo, hi ); sp->setSuffix( suffix ); if ( special ) sp->setSpecialValueText( special ); sp->setValue( v ); return sp; };
	  auto row = [&]( const char *label, QSpinBox *sp ) { auto *r = new QHBoxLayout; r->addWidget( new QLabel( label ) ); r->addWidget( sp ); r->addStretch(); lay->addLayout( r ); };
	  bwTotal_ = mk( "bwTotal", s.bwTotalKBps, 0, 1000000, " KB/s", "Unlimited" ); bwPerFile_ = mk( "bwPerFile", s.bwPerFileKBps, 0, 1000000, " KB/s", "Unlimited" ); maxDl_ = mk( "maxDownloads", s.maxDownloads, 1, 10, "", nullptr );
	  row( "File transfers, total speed", bwTotal_ ); row( "Each file at most", bwPerFile_ ); row( "Downloads at the same time", maxDl_ );
	  auto *th = new QLabel( "The total limit is shared by file uploads and downloads. Voice and screen sharing are never slowed down: their traffic is counted first, so files only use what is left. Extra downloads wait in line." ); th->setObjectName( "hint" ); th->setWordWrap( true ); lay->addWidget( th ); }
	if ( !b_ ) { clear_->setEnabled( false ); clear_->setToolTip( "Not available without a running chat" ); cacheUse_->setText( "Usage is not available." ); }
	else {
		connect( clear_, &QPushButton::clicked, this, [this] {
			auto u = b_->cacheUsage(); QMessageBox mb( this ); mb.setIcon( QMessageBox::Question ); mb.setWindowTitle( "Clear cache" ); mb.setText( QString( "Remove %1 of downloaded attachments from the cache?" ).arg( QLocale().formattedDataSize( u.completeBytes ) ) );
			mb.setInformativeText( "Those attachments will show as not downloaded and can be downloaded again if the sender or another member is online. Files you already saved to your download folder, your own files, chat history and settings are not touched. Partial downloads that can resume are kept unless you tick the box below." );
			auto *cb = new QCheckBox( "Also discard paused partial downloads" ); mb.setCheckBox( cb ); mb.setStandardButtons( QMessageBox::Cancel ); auto *go = mb.addButton( "Clear cache", QMessageBox::DestructiveRole ); mb.setDefaultButton( QMessageBox::Cancel ); mb.exec(); if ( mb.clickedButton() != go ) return;
			clear_->setEnabled( false ); cacheMsg_->setText( "Clearing…" ); cacheMsg_->show(); b_->clearCache( cb->isChecked() ); } );
		connect( b_, &ChatBackend::cacheCleared, this, [this]( const CacheResult &r ) {
			QString t = r.removed || r.failed ? QString( "Removed %1 item(s), freed %2." ).arg( r.removed ).arg( QLocale().formattedDataSize( r.freedBytes ) ) : QString( "Nothing needed removing." );
			if ( r.failed ) t += QString( " %1 file(s) could not be deleted (%2)." ).arg( r.failed ).arg( r.errors.value( 0 ) ); if ( !r.note.isEmpty() ) t += " " + r.note; t += QString( " In the cache now: %1." ).arg( QLocale().formattedDataSize( r.remainingBytes ) );
			cacheMsg_->setStyleSheet( r.ok ? "color:#7fd18b" : "color:#f2a65a" ); cacheMsg_->setText( t ); cacheMsg_->show(); clear_->setEnabled( true ); refreshCache(); } );
		connect( b_, &ChatBackend::cacheChanged, this, [this] { refreshCache(); } ); refreshCache();
	}
	section( "share", "SCREEN SHARE", "Screen sharing", "resolution frame rate fps quality" ); auto *sr = new QHBoxLayout; sr->addWidget( new QLabel( "Resolution" ) ); res_ = new QComboBox; for ( ShareRes r : { ShareRes::P480, ShareRes::P720, ShareRes::P1080, ShareRes::P1440, ShareRes::Source } ) res_->addItem( ResLabel( r ), int( r ) ); res_->setCurrentIndex( res_->findData( int( s.shareRes ) ) ); sr->addWidget( res_ );
	sr->addSpacing( 12 ); sr->addWidget( new QLabel( "Frame rate" ) ); fps_ = new QComboBox; for ( int f : { 15, 30, 60 } ) fps_->addItem( QString::number( f ) + " fps", f ); fps_->setCurrentIndex( fps_->findData( s.shareFps ) ); sr->addWidget( fps_ ); sr->addStretch(); lay->addLayout( sr );
	{ auto *mr = new QHBoxLayout; mr->addWidget( new QLabel( "Never send more than" ) ); maxRes_ = new QComboBox; maxRes_->setObjectName( "shareMaxRes" ); for ( ShareRes r : { ShareRes::P480, ShareRes::P720, ShareRes::P1080, ShareRes::P1440, ShareRes::Source } ) maxRes_->addItem( ResLabel( r ), int( r ) ); maxRes_->setCurrentIndex( maxRes_->findData( int( s.shareMaxRes ) ) ); mr->addWidget( maxRes_ ); mr->addStretch(); lay->addLayout( mr );
	  auto *sr2 = new QHBoxLayout; sr2->addWidget( new QLabel( "Start with source" ) ); src_ = new QComboBox; src_->setObjectName( "shareSource" ); src_->addItem( "Ask me / main screen", QString() );
	  if ( b_ ) for ( auto &x : b_->shareSources() ) src_->addItem( ( x.isWindow ? "Window: " : "Screen: " ) + x.name, x.id );
	  { int i = src_->findData( s.shareSource ); if ( i < 0 && !s.shareSource.isEmpty() ) { src_->addItem( "Unavailable source (will ask)", s.shareSource ); i = src_->count() - 1; } src_->setCurrentIndex( qMax( 0, i ) ); }
	  sr2->addWidget( src_, 1 ); lay->addLayout( sr2 );
	  cursor_ = new QCheckBox( "Show my mouse cursor in the shared picture" ); cursor_->setObjectName( "shareCursor" ); cursor_->setChecked( s.shareCursor ); lay->addWidget( cursor_ );
	  hideNotif_ = new QCheckBox( "Hide GameLink notifications while I share" ); hideNotif_->setObjectName( "shareHideNotifs" ); hideNotif_->setChecked( s.shareHideNotifications ); lay->addWidget( hideNotif_ ); }
	auto *sh = new QLabel( "Lower resolutions use less bandwidth; the maximum is a hard ceiling that a share can never exceed. The remembered source is only offered again, a share never starts without you pressing Share. You can also change quality while sharing, from the arrow next to the share button. GameLink's own windows are left out of a share on Windows 10 (version 2004) and newer." ); sh->setObjectName( "hint" ); sh->setWordWrap( true ); lay->addWidget( sh );
	section( "audio", "VOICE AND AUDIO", "Voice and audio", "microphone speakers voice call device test meter noise echo agc enhancement reconnect low cpu" ); auto *ar = new QGridLayout; mic_ = new QComboBox; spk_ = new QComboBox; mic_->addItem( "Default microphone", "" ); spk_->addItem( "Default speakers", "" );
	for ( auto &d : AudioWorker::inputs() ) mic_->addItem( d.name + ( d.isDefault ? " (default)" : "" ), d.id ); for ( auto &d : AudioWorker::outputs() ) spk_->addItem( d.name + ( d.isDefault ? " (default)" : "" ), d.id );   // stable device ids: the same value the in-call selector saves
	auto pick = []( QComboBox *cb, const QString &saved ) { int i = cb->findData( saved ); if ( i < 0 && !saved.isEmpty() ) { for ( int k = 0; k < cb->count(); k++ ) if ( cb->itemText( k ).startsWith( saved ) ) i = k; }   // older settings stored the device name
		if ( i < 0 && !saved.isEmpty() ) { cb->addItem( "Unavailable device (using the default)", saved ); i = cb->count() - 1; } cb->setCurrentIndex( qMax( 0, i ) ); };
	pick( mic_, s.micDevice ); pick( spk_, s.speakerDevice ); auto *l1 = new QLabel( "Microphone" ), *l2 = new QLabel( "Speakers" ); ar->addWidget( l1, 0, 0 ); ar->addWidget( mic_, 0, 1 ); ar->addWidget( l2, 1, 0 ); ar->addWidget( spk_, 1, 1 ); ar->setColumnStretch( 1, 1 ); lay->addLayout( ar );
	lay->addWidget( Head( "MICROPHONE TEST" ) );
	{ auto *tr = new QHBoxLayout; micTestBtn_ = new QPushButton( "Test microphone" ); micTestBtn_->setObjectName( "micTest" ); tr->addWidget( micTestBtn_ );
	  meter_ = new QProgressBar; meter_->setObjectName( "micMeter" ); meter_->setRange( 0, 100 ); meter_->setValue( 0 ); meter_->setTextVisible( false ); meter_->setFixedHeight( 14 );
	  meter_->setStyleSheet( "QProgressBar{background:#0e1621;border:1px solid #243242;border-radius:7px} QProgressBar::chunk{background:#4fae6a;border-radius:6px}" ); tr->addWidget( meter_, 1 ); lay->addLayout( tr );
	  meterInfo_ = new QLabel( "Speak: the bar should move. Nothing is sent or played back while you test." ); meterInfo_->setObjectName( "hint" ); meterInfo_->setWordWrap( true ); lay->addWidget( meterInfo_ );
	  if ( !b_ || !b_->voiceAvailable() ) { micTestBtn_->setEnabled( false ); meterInfo_->setText( b_ ? "Microphone test needs voice to be available." : "Microphone test is not available without a running chat." ); }
	  else {
		connect( micTestBtn_, &QPushButton::clicked, this, [this] { toggleMicTest(); } );
		connect( b_, &ChatBackend::inputLevel, this, [this]( float db ) { if ( !testing_ ) return; meter_->setValue( qBound( 0, int( ( db + 60.f ) * 100.f / 60.f ), 100 ) ); } );
		connect( b_, &ChatBackend::audioDevicesChanged, this, [this] { if ( testing_ ) meterInfo_->setText( b_->activeInputName().isEmpty() ? "No microphone is being used." : "Listening on: " + b_->activeInputName() ); } );
		connect( mic_, QOverload<int>::of( &QComboBox::currentIndexChanged ), this, [this] { applyLive(); } ); } }
	lay->addWidget( Head( "VOICE ENHANCEMENT" ) );
	{ ns_ = new QCheckBox( "Reduce steady background noise" ); ns_->setObjectName( "audioNs" ); ns_->setChecked( s.audioNoiseSuppression );
	  aec_ = new QCheckBox( "Cancel echo from my speakers" ); aec_->setObjectName( "audioAec" ); aec_->setChecked( s.audioEchoCancel );
	  agc_ = new QCheckBox( "Even out my volume (automatic gain)" ); agc_->setObjectName( "audioAgc" ); agc_->setChecked( s.audioAgc );
	  low_ = new QCheckBox( "Low CPU mode" ); low_->setObjectName( "audioLowCpu" ); low_->setChecked( s.audioLowCpu );
	  for ( auto *c : { ns_, aec_, agc_, low_ } ) { lay->addWidget( c ); connect( c, &QCheckBox::toggled, this, [this] { syncEnhanceUi(); applyLive(); } ); }
	  auto *eh = new QLabel( "All off by default. Noise reduction lowers constant noise (fans, hiss) between words; it does not remove noise while you talk. Echo cancellation needs a few seconds of the other person talking to adapt and handles echo up to about 0.13 s; headphones remain the best fix. Low CPU mode turns echo cancellation off and lowers the voice encoder effort. Changes are heard by the other side from the next frame; use Test microphone to watch the level." );
	  eh->setObjectName( "hint" ); eh->setWordWrap( true ); lay->addWidget( eh ); syncEnhanceUi(); }
	lay->addWidget( Head( "CALL CONNECTION" ) );
	{ recon_ = new QCheckBox( "Try to reconnect when someone drops out of a call" ); recon_->setObjectName( "reconnect" ); recon_->setChecked( s.callReconnectSec > 0 ); lay->addWidget( recon_ );
	  auto *rr = new QHBoxLayout; rr->addWidget( new QLabel( "Keep trying for" ) ); reconSec_ = new QSpinBox; reconSec_->setObjectName( "reconnectSec" ); reconSec_->setRange( 5, 300 ); reconSec_->setSuffix( " s" ); reconSec_->setValue( s.callReconnectSec > 0 ? s.callReconnectSec : 30 ); reconSec_->setEnabled( recon_->isChecked() ); rr->addWidget( reconSec_ ); rr->addStretch(); lay->addLayout( rr ); connect( recon_, &QCheckBox::toggled, reconSec_, &QWidget::setEnabled );
	  auto *rh = new QLabel( "While reconnecting the person shows as \"Reconnecting…\". After this time they are removed from the call (they can rejoin). It never retries forever." ); rh->setObjectName( "hint" ); rh->setWordWrap( true ); lay->addWidget( rh ); }
	if ( extraPanel ) { section( "overlays", "OVERLAYS", "Overlays", "overlay hotkey shortcut in-game gaming voice opacity size" ); lay->addWidget( extraPanel ); }
	section( "servers", "SERVERS", "Servers", "servers endpoints address update relay certificate pin secret token health check" ); lay->addWidget( new EndpointsPage( b_, this ) );
	section( "network", "NETWORK CHECK", "Network check", "network check troubleshoot firewall connection problem repair fix report diagnose" ); lay->addWidget( new NetCheckPage( b_, this ) );
	section( "compatibility", "GAME COMPATIBILITY", "Compatibility", "compatibility goldberg steam game folder backup restore verify report log anti-cheat" ); lay->addWidget( new CompatPage( b_, this ) );
	section( "manage", "MANAGE SETTINGS", "Manage settings", "reset export import backup defaults restore" );
	{ auto *mr = new QHBoxLayout; auto *sec = new QComboBox; sec->setObjectName( "resetSection" );
	  for ( auto &p : std::initializer_list<std::pair<const char *, const char *>>{ { "profile", "Profile" }, { "chat", "Downloads and chat" }, { "voice", "Voice and audio" }, { "share", "Screen share" }, { "cache", "Cache" }, { "transfers", "Transfers and bandwidth" }, { "overlay", "Overlays" } } ) sec->addItem( p.second, QString( p.first ) );
	  auto *rs = new QPushButton( "Reset this section…" ); rs->setObjectName( "resetSectionBtn" ); mr->addWidget( sec, 1 ); mr->addWidget( rs ); lay->addLayout( mr );
	  auto *mr2 = new QHBoxLayout; auto *ra = new QPushButton( "Reset all settings…" ), *ex = new QPushButton( "Export…" ), *im = new QPushButton( "Import…" ); ra->setObjectName( "resetAllBtn" ); ex->setObjectName( "exportBtn" ); im->setObjectName( "importBtn" ); mr2->addWidget( ra ); mr2->addWidget( ex ); mr2->addWidget( im ); mr2->addStretch(); lay->addLayout( mr2 );
	  auto *mh = new QLabel( "Reset puts settings back to their defaults. Chats, friends, saved items and your identity are never touched. Export and Import cover preferences only (no devices, folders or window positions)." ); mh->setObjectName( "hint" ); mh->setWordWrap( true ); lay->addWidget( mh );
	  if ( !b_ ) { for ( auto *w : { rs, ra, ex, im } ) w->setEnabled( false ); }
	  else {
		auto doReset = [this]( const QString &section, const QString &what ) {
			if ( QMessageBox::question( this, "Reset settings", QString( "Reset %1 to the defaults?" ).arg( what ) ) != QMessageBox::Yes ) return;
			QString err; if ( !b_->resetSettings( section, err ) ) { QMessageBox::warning( this, "Reset settings", err ); return; }
			QMessageBox::information( this, "Reset settings", "Done. Re-open Settings to see the new values." ); reject(); };
		connect( rs, &QPushButton::clicked, this, [=] { doReset( sec->currentData().toString(), "\"" + sec->currentText() + "\"" ); } );
		connect( ra, &QPushButton::clicked, this, [=] { doReset( QString(), "all settings" ); } );
		connect( ex, &QPushButton::clicked, this, [this] {
			QString f = QFileDialog::getSaveFileName( this, "Export preferences", "gamelink-preferences.json", "JSON (*.json)" ); if ( f.isEmpty() ) return;
			QFile o( f ); if ( !o.open( QIODevice::WriteOnly | QIODevice::Truncate ) || o.write( b_->exportPreferences().toUtf8() ) < 0 ) { QMessageBox::warning( this, "Export preferences", "Could not write the file." ); return; }
			QMessageBox::information( this, "Export preferences", "Preferences saved." ); } );
		connect( im, &QPushButton::clicked, this, [this] {
			QString f = QFileDialog::getOpenFileName( this, "Import preferences", {}, "JSON (*.json)" ); if ( f.isEmpty() ) return;
			QFile in( f ); if ( !in.open( QIODevice::ReadOnly ) || in.size() > 256 * 1024 ) { QMessageBox::warning( this, "Import preferences", "Could not read that file (or it is too large)." ); return; }
			QString report; if ( !b_->importPreferences( QString::fromUtf8( in.readAll() ), report ) ) { QMessageBox::warning( this, "Import preferences", "Nothing was changed.\n" + report ); return; }
			QMessageBox::information( this, "Import preferences", "Preferences imported." + ( report.isEmpty() ? QString() : "\n" + report ) ); reject(); } );
	  } }
	auto *bb = new QDialogButtonBox; auto *ok = bb->addButton( "Save", QDialogButtonBox::AcceptRole ); ok->setObjectName( "ok" ); bb->addButton( "Cancel", QDialogButtonBox::RejectRole ); outer->addWidget( bb ); connect( bb, &QDialogButtonBox::accepted, this, &QDialog::accept ); connect( bb, &QDialogButtonBox::rejected, this, &QDialog::reject );
	root->addStretch( 1 ); auto *noMatch = new QLabel( "No settings match your search." ); noMatch->setObjectName( "noMatch" ); noMatch->hide(); root->addWidget( noMatch );
	connect( cats_, &QListWidget::currentRowChanged, this, [=]( int r ) { if ( r < 0 || r >= int( secs.size() ) || !secs[size_t( r )].w->isVisible() ) return; scroll->verticalScrollBar()->setValue( secs[size_t( r )].w->y() ); } );
	connect( search_, &QLineEdit::textChanged, this, [=]( const QString &q0 ) {
		QString q = q0.trimmed(); int shown = 0;
		for ( auto &sc : secs ) { bool hit = q.isEmpty() || sc.kw.contains( q, Qt::CaseInsensitive ); if ( !hit ) { for ( auto *l : sc.w->findChildren<QLabel *>() ) if ( l->text().contains( q, Qt::CaseInsensitive ) ) { hit = true; break; } } if ( !hit ) { for ( auto *c : sc.w->findChildren<QCheckBox *>() ) if ( c->text().contains( q, Qt::CaseInsensitive ) ) { hit = true; break; } } if ( !hit ) { for ( auto *b : sc.w->findChildren<QPushButton *>() ) if ( b->text().contains( q, Qt::CaseInsensitive ) ) { hit = true; break; } }
			sc.w->setVisible( hit ); sc.item->setHidden( !hit ); shown += hit ? 1 : 0; }
		noMatch->setVisible( shown == 0 ); if ( shown && cats_->currentItem() && cats_->currentItem()->isHidden() ) { for ( int i = 0; i < cats_->count(); i++ ) if ( !cats_->item( i )->isHidden() ) { cats_->setCurrentRow( i ); break; } } } );
	cats_->setCurrentRow( 0 );
	auto draw = [this] { QPixmap pm( 128, 128 ); pm.setDevicePixelRatio( 2 ); pm.fill( Qt::transparent ); QPainter p( &pm ); QPixmap pf; if ( !pfpPath_.isEmpty() ) pf.load( pfpPath_ ); DrawAvatar( p, QRectF( 0, 0, 64, 64 ), "me", name_->text(), pf ); pfp_->setPixmap( pm ); }; draw(); connect( name_, &QLineEdit::textChanged, this, draw ); pfp_->setProperty( "redraw", QVariant() );
	connect( this, &QDialog::finished, this, [] {} ); connect( pb, &QPushButton::clicked, this, draw );
}
void SettingsDialog::refreshCache() {
	if ( !b_ ) return; auto u = b_->cacheUsage(); QString t = QString( "In the cache now: %1 of %2 allowed" ).arg( QLocale().formattedDataSize( u.totalBytes ) ).arg( u.limitBytes ? QLocale().formattedDataSize( u.limitBytes ) : QString( "unlimited" ) );
	if ( u.partialItems ) t += QString( " (including %1 partial download(s), %2)" ).arg( u.partialItems ).arg( QLocale().formattedDataSize( u.partialBytes ) ); cacheUse_->setText( t + "." );
}
void SettingsDialog::pickFolder() { QString d = QFileDialog::getExistingDirectory( this, "Choose the download folder", folder_->text() ); if ( !d.isEmpty() ) folder_->setText( d ); }
void SettingsDialog::pickPfp() { QString f = QFileDialog::getOpenFileName( this, "Choose a picture", {}, "Images (*.png *.jpg *.jpeg *.bmp)" ); if ( !f.isEmpty() ) pfpPath_ = f; }
Settings SettingsDialog::result() const {
	Settings s = s_; s.name = name_->text().trimmed().isEmpty() ? "Me" : name_->text().trimmed(); s.pfpPath = pfpPath_; s.downloadDir = folder_->text().trimmed(); s.cacheLimitMB = cache_->value(); s.bwTotalKBps = bwTotal_->value(); s.bwPerFileKBps = bwPerFile_->value(); s.maxDownloads = maxDl_->value(); s.shareRes = ShareRes( res_->currentData().toInt() ); s.shareFps = fps_->currentData().toInt();
	if ( auto *c = findChild<QCheckBox *>( "autoPhotos" ) ) s.autoDownloadImages = c->isChecked();
	if ( auto *c = findChild<QCheckBox *>( "desktopNotifications" ) ) s.desktopNotifications = c->isChecked();
	s.micDevice = mic_->currentData().toString(); s.speakerDevice = spk_->currentData().toString();
	if ( ns_ ) s.audioNoiseSuppression = ns_->isChecked(); if ( aec_ ) s.audioEchoCancel = aec_->isChecked(); if ( agc_ ) s.audioAgc = agc_->isChecked(); if ( low_ ) s.audioLowCpu = low_->isChecked(); if ( recon_ && reconSec_ ) s.callReconnectSec = recon_->isChecked() ? reconSec_->value() : 0;
	if ( maxRes_ ) s.shareMaxRes = ShareRes( maxRes_->currentData().toInt() ); if ( cursor_ ) s.shareCursor = cursor_->isChecked(); if ( hideNotif_ ) s.shareHideNotifications = hideNotif_->isChecked(); if ( src_ ) s.shareSource = src_->currentData().toString();
	return s;
}

// Low CPU mode switches echo cancellation off, so that box is shown as unavailable instead of silently ignored.
void SettingsDialog::syncEnhanceUi() { if ( !low_ || !aec_ ) return; aec_->setEnabled( !low_->isChecked() ); aec_->setToolTip( low_->isChecked() ? "Turned off by Low CPU mode" : QString() ); }
// While a test runs, the audio choices act at once so the meter shows their effect; Cancel puts the saved values back (see done()).
void SettingsDialog::applyLive() {
	if ( !b_ || !testing_ ) return; liveTouched_ = true; Settings cur = b_->settings();
	cur.micDevice = mic_->currentData().toString(); cur.audioNoiseSuppression = ns_->isChecked(); cur.audioEchoCancel = aec_->isChecked(); cur.audioAgc = agc_->isChecked(); cur.audioLowCpu = low_->isChecked(); b_->setSettings( cur );
}
void SettingsDialog::toggleMicTest() {
	if ( !b_ ) return;
	if ( testing_ ) { stopMicTest(); return; }
	testing_ = true; micTestBtn_->setText( "Stop test" ); meterInfo_->setText( "Starting the microphone\u2026" ); b_->startMicTest(); applyLive();   // applyLive: the test listens on the device chosen above, not only the saved one
	meterInfo_->setText( b_->activeInputName().isEmpty() ? "Waiting for the microphone\u2026" : "Listening on: " + b_->activeInputName() );
}
void SettingsDialog::stopMicTest() { if ( !testing_ ) return; testing_ = false; if ( b_ ) b_->stopMicTest(); if ( micTestBtn_ ) micTestBtn_->setText( "Test microphone" ); if ( meter_ ) meter_->setValue( 0 ); if ( meterInfo_ ) meterInfo_->setText( "Speak: the bar should move. Nothing is sent or played back while you test." ); }
void SettingsDialog::done( int r ) {
	stopMicTest();
	if ( b_ && liveTouched_ && r != QDialog::Accepted ) {   // cancelled after trying things live: back to what was saved
		Settings cur = b_->settings(); cur.micDevice = s_.micDevice; cur.audioNoiseSuppression = s_.audioNoiseSuppression; cur.audioEchoCancel = s_.audioEchoCancel; cur.audioAgc = s_.audioAgc; cur.audioLowCpu = s_.audioLowCpu; b_->setSettings( cur ); }
	QDialog::done( r );
}

void SettingsDialog::showCategory( const QString &title ) { for ( int i = 0; i < cats_->count(); ++i ) if ( cats_->item( i )->text() == title ) { search_->clear(); cats_->setCurrentRow( i ); return; } }
QStringList SettingsDialog::categories() const { QStringList l; for ( int i = 0; i < cats_->count(); ++i ) l << cats_->item( i )->text(); return l; }
}

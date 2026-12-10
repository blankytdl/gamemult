// Settings centre (categories, search, overview, privacy regrouping) and the pages that talk to the service, offscreen, with a fake service. WRITTEN IN WIP13, NOT YET RUN.
#include "../mockbackend.h"
#include "../notifier.h"
#include "../settingsdialog.h"
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <cstdio>
#include <functional>
using namespace gl::social;
static int g_checks = 0, g_fail = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( "" __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static bool WaitFor( const std::function<bool()> &f, int ms = 5000 ) { QElapsedTimer t; t.start(); while ( !f() ) { QApplication::processEvents( QEventLoop::AllEvents, 20 ); if ( t.elapsed() > ms ) return false; } return true; }
// the service as the settings pages see it: one canned answer per command (called from a worker thread, so it only reads constants)
class FakeSvc : public MockBackend {
public:
	FakeSvc() : MockBackend( nullptr, false ) {}
	bool serviceAvailable() const override { return true; }
	QString serviceRequest( const QString &r ) override {
		if ( r.contains( "\"endpoint_list\"" ) ) return R"({"ok":true,"list":{"version":1,"endpoints":[{"id":"ep-1","name":"Home","kind":"server","address":"play.example.org:8080","enabled":true,"tlsPin":"","hasSecret":true,"last":{"state":"ok","rttMs":12,"detail":"","observedPin":""}},{"id":"ep-2","name":"Updates","kind":"update","address":"https://u.example.org/","enabled":true,"tlsPin":"","hasSecret":false,"last":{"state":"unknown","rttMs":-1,"detail":"","observedPin":""}}]}})";
		if ( r.contains( "\"net_check\"" ) ) return R"({"ok":true,"findings":[{"id":"adapter","title":"Network connection","status":"ok","detail":"1 active address(es).","repair":""},{"id":"firewall","title":"Windows Firewall rule","status":"warn","detail":"missing","repair":"firewall-chat"}],"repairs":[{"id":"firewall-chat","title":"Allow chat","willDo":"Adds one rule.","undoWill":"Removes it.","needsAdmin":true}]})";
		return R"({"ok":false,"error":"not canned"})";
	}
};
static int PageOf( SettingsDialog &d, QWidget *w ) { auto *stack = d.findChild<QStackedWidget *>( "settingsPages" ); for ( QWidget *p = w; p; p = p->parentWidget() ) if ( p->parentWidget() == stack ) return stack->indexOf( p ); return -1; }
static QStringList Visible( QListWidget *l ) { QStringList v; for ( int i = 0; i < l->count(); ++i ) if ( !l->item( i )->isHidden() ) v << l->item( i )->text(); return v; }
int main( int argc, char **argv ) {
	QApplication app( argc, argv ); FakeSvc svc; MockBackend plain( nullptr, false );
	{ // ---- categories, overview, navigation
		SettingsDialog d( svc.settings(), nullptr, &svc ); d.show(); auto *cats = d.findChild<QListWidget *>( "settingsCategories" ); auto *search = d.findChild<QLineEdit *>( "settingsSearch" ); CHECK( cats && search, "centre widgets exist" ); if ( !cats || !search ) return 1;
		QStringList want = { "Overview", "Profile", "Downloads and chat", "Privacy", "Cache", "Transfers", "Servers", "Network check", "Compatibility", "Screen share", "Voice and audio", "Manage settings" };
		for ( auto &w : want ) CHECK( d.categories().contains( w ), "category %s", qPrintable( w ) ); CHECK( d.categories().first() == "Overview" && cats->currentItem() && cats->currentItem()->text() == "Overview", "opens on the overview" );
		auto *openCache = d.findChild<QPushButton *>( "open_Cache" ); CHECK( openCache != nullptr, "overview has an Open button per page" ); if ( openCache ) openCache->click(); CHECK( cats->currentItem()->text() == "Cache", "Open jumps to the page" );
		d.showCategory( "Voice and audio" ); CHECK( cats->currentItem()->text() == "Voice and audio", "showCategory" ); auto *stack = d.findChild<QStackedWidget *>( "settingsPages" ); CHECK( stack->currentIndex() == d.categories().indexOf( "Voice and audio" ), "page follows the list" );
		// ---- search
		search->setText( "microphone" ); QApplication::processEvents(); CHECK( Visible( cats ).contains( "Voice and audio" ) && !Visible( cats ).contains( "Profile" ) && !Visible( cats ).contains( "Overview" ), "search by a word on a page: %s", qPrintable( Visible( cats ).join( "," ) ) ); CHECK( cats->currentItem()->text() == "Voice and audio", "and the matching page opens" );
		search->setText( "cache" ); QApplication::processEvents(); CHECK( Visible( cats ).contains( "Cache" ) && !Visible( cats ).contains( "Overview" ) && cats->currentItem() && !cats->currentItem()->isHidden() && cats->currentItem()->text() != "Overview", "a cache search finds the Cache page and never selects the overview or a hidden page" );
		search->setText( "pin certificate" ); QApplication::processEvents(); CHECK( Visible( cats ).contains( "Servers" ), "button text is searchable" ); search->setText( "zzzzqqqq" ); QApplication::processEvents(); CHECK( Visible( cats ).isEmpty(), "nothing matches" );
		search->clear(); QApplication::processEvents(); CHECK( Visible( cats ).size() == cats->count(), "clearing the search shows everything again" );
		// ---- privacy regrouping: the three controls live on the Privacy page
		int priv = d.categories().indexOf( "Privacy" ); for ( const char *n : { "autoPhotos", "desktopNotifications", "shareHideNotifs" } ) { auto *c = d.findChild<QCheckBox *>( n ); CHECK( c && PageOf( d, c ) == priv, "%s is on the Privacy page", n ); }
		// ---- result(): new controls round trip and the dependencies hold
		Settings s0 = svc.settings(); Settings r0 = d.result(); CHECK( r0.audioNoiseSuppression == s0.audioNoiseSuppression && r0.audioEchoCancel == s0.audioEchoCancel && r0.audioAgc == s0.audioAgc && r0.audioLowCpu == s0.audioLowCpu && r0.callReconnectSec == s0.callReconnectSec && r0.desktopNotifications == s0.desktopNotifications && r0.shareHideNotifications == s0.shareHideNotifications && r0.shareMaxRes == s0.shareMaxRes && r0.shareCursor == s0.shareCursor, "an untouched dialog changes nothing" );
		d.findChild<QCheckBox *>( "audioNs" )->setChecked( true ); d.findChild<QCheckBox *>( "audioAec" )->setChecked( true ); d.findChild<QCheckBox *>( "audioAgc" )->setChecked( true ); Settings r1 = d.result(); CHECK( r1.audioNoiseSuppression && r1.audioEchoCancel && r1.audioAgc && !r1.audioLowCpu, "enhancement choices are read" );
		d.findChild<QCheckBox *>( "audioLowCpu" )->setChecked( true ); CHECK( !d.findChild<QCheckBox *>( "audioAec" )->isEnabled(), "Low CPU disables the echo box" ); CHECK( d.result().audioLowCpu, "low CPU read" );
		auto *rc = d.findChild<QCheckBox *>( "reconnect" ); auto *rs = d.findChild<QSpinBox *>( "reconnectSec" ); rs->setValue( 45 ); CHECK( d.result().callReconnectSec == 45, "reconnect seconds" ); rc->setChecked( false ); CHECK( d.result().callReconnectSec == 0 && !rs->isEnabled(), "reconnect off = 0 and the box is disabled" ); rc->setChecked( true ); CHECK( d.result().callReconnectSec == 45, "back on keeps the number" );
		CHECK( d.findChild<QCheckBox *>( "notifyDnd" ) && d.findChild<QCheckBox *>( "notifyDnd" )->isChecked() && PageOf( d, d.findChild<QCheckBox *>( "notifyDnd" ) ) == d.categories().indexOf( "Privacy" ), "do-not-disturb box is on the Privacy page, ticked by default" ); d.findChild<QCheckBox *>( "notifyDnd" )->setChecked( false ); CHECK( !d.result().notifyRespectDnd, "and is read" );
		d.findChild<QCheckBox *>( "desktopNotifications" )->setChecked( true ); d.findChild<QCheckBox *>( "shareHideNotifs" )->setChecked( true ); d.findChild<QCheckBox *>( "shareCursor" )->setChecked( false ); Settings r2 = d.result(); CHECK( r2.desktopNotifications && r2.shareHideNotifications && !r2.shareCursor, "privacy and share controls read" );
		// ---- every page can be drawn (a crash or an empty grab would show here)
		QTemporaryDir tmp; int saved = 0; for ( const QString &c : d.categories() ) { d.showCategory( c ); QApplication::processEvents(); QPixmap px = d.grab(); if ( !px.isNull() && px.save( tmp.path() + "/" + QString( c ).replace( ' ', '_' ) + ".png" ) ) ++saved; } CHECK( saved == d.categories().size(), "all %d pages render (%d saved)", (int)d.categories().size(), saved );
		// ---- the pages that use the service
		d.showCategory( "Servers" ); auto *list = d.findChild<QListWidget *>( "endpointList" ); CHECK( list != nullptr, "server list exists when the service is connected" ); if ( list ) { CHECK( WaitFor( [&] { return list->count() == 2; } ), "both servers listed (%d)", list->count() ); if ( list->count() == 2 ) CHECK( list->item( 0 )->text().contains( "Home" ) && list->item( 0 )->text().contains( "12 ms" ) && list->item( 0 )->text().contains( "has secret" ) && list->item( 1 )->text().contains( "Updates" ), "rows show name, round trip and secret flag: %s", qPrintable( list->item( 0 )->text() ) ); }
		d.showCategory( "Network check" ); QPushButton *go = nullptr, *fix = nullptr; for ( auto *b : d.findChildren<QPushButton *>() ) { if ( b->text() == "Run network check" ) go = b; if ( b->text().startsWith( "Fix selected" ) ) fix = b; } CHECK( go && fix && !fix->isEnabled(), "network check buttons; fix starts disabled" );
		if ( go && fix ) { go->click(); auto *res = d.findChild<QListWidget *>( "netFindings" ); CHECK( res && WaitFor( [&] { return res->count() == 2; } ), "findings listed" ); if ( res && res->count() == 2 ) { res->setCurrentRow( 0 ); CHECK( !fix->isEnabled(), "an OK finding has nothing to fix" ); res->setCurrentRow( 1 ); CHECK( fix->isEnabled(), "a finding with a repair enables the fix button" ); CHECK( res->item( 1 )->text().startsWith( "[!]" ) && res->item( 0 )->text().startsWith( "[OK]" ), "status marks" ); } }
	}
	{ // ---- notification verdicts (the consumer of the hide-while-sharing flag and of the Windows quiet state)
		Settings st = svc.settings(); st.desktopNotifications = true; st.notifyRespectDnd = true; svc.setSettings( st ); Notifier n( &svc ); bool active = false, quiet = false; n.setActiveProbe( [&] { return active; } ); n.setOsQuietProbe( [&] { return quiet; } );
		CHECK( n.judge( false ) == Notifier::Verdict::Show, "background, nothing quiet: show" ); CHECK( n.judge( true ) == Notifier::Verdict::OwnMessage, "never for my own message" ); active = true; CHECK( n.judge( false ) == Notifier::Verdict::WindowActive, "window active: the chat is the notification" ); active = false;
		quiet = true; CHECK( n.judge( false ) == Notifier::Verdict::OsQuiet, "Windows quiet state respected" ); st.notifyRespectDnd = false; svc.setSettings( st ); CHECK( n.judge( false ) == Notifier::Verdict::Show, "...unless the person turned that off" ); quiet = false;
		st.desktopNotifications = false; svc.setSettings( st ); CHECK( n.judge( false ) == Notifier::Verdict::Off, "notifications off" );
		int shown = 0; n.setSink( [&]( const QString &, const QString & ) { ++shown; } ); st.desktopNotifications = true; svc.setSettings( st ); Message m; m.roomId = "x"; m.senderName = "Bob"; m.text = "hi"; m.outgoing = false; n.onMessage( m ); CHECK( shown == 1 && n.shown() == 1, "a message is delivered to the sink" ); m.outgoing = true; n.onMessage( m ); CHECK( shown == 1, "an outgoing message is not" );
	}
	{ // ---- without a service link the pages say so instead of showing dead buttons
		SettingsDialog d( plain.settings(), nullptr, &plain ); d.show(); CHECK( d.findChild<QListWidget *>( "endpointList" ) == nullptr && d.findChild<QListWidget *>( "netFindings" ) == nullptr, "no service: no lists" );
		int hints = 0; for ( auto *l : d.findChildren<QLabel *>() ) if ( l->text().contains( "needs the GameLink Windows service" ) ) ++hints; CHECK( hints == 3, "three pages explain the missing service (%d)", hints );
		SettingsDialog d2( plain.settings(), nullptr, nullptr ); CHECK( !d2.findChild<QPushButton *>( "micTest" )->isEnabled(), "no backend: the mic test is disabled" );
	}
	printf( "settingscentre_test: %d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

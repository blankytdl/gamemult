// Settings centre + transfers through the Qt layer (WIP12e): persistence and migration, clamping, a file from a newer version stays untouched, per-section and full reset,
// export / import of preferences, the Settings dialog controls, and a real two-backend transfer with a speed cap and a one-slot download queue. Run with QT_QPA_PLATFORM=offscreen.
#include "../nodebackend.h"
#include "../settingsdialog.h"
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <fstream>
using namespace gl::social;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static bool WaitFor( const std::function<bool()> &f, int ms = 20000 ) { QElapsedTimer t; t.start(); while ( !f() ) { QApplication::processEvents( QEventLoop::AllEvents, 20 ); QThread::msleep( 5 ); if ( t.elapsed() > ms ) return false; } return true; }
static QString MakeFile( const QString &path, qint64 n, unsigned seed ) { std::ofstream f( path.toStdString(), std::ios::binary ); unsigned x = seed; for ( qint64 i = 0; i < n; i++ ) { x = x * 1664525u + 1013904223u; f.put( char( x >> 24 ) ); } return path; }
static QByteArray Raw( const QString &p ) { QFile f( p ); return f.open( QIODevice::ReadOnly ) ? f.readAll() : QByteArray(); }
static QJsonObject Json( const QString &p ) { return QJsonDocument::fromJson( Raw( p ) ).object(); }
static void Put( const QString &p, const QByteArray &d ) { QDir().mkpath( QFileInfo( p ).path() ); QFile f( p ); if ( f.open( QIODevice::WriteOnly | QIODevice::Truncate ) ) f.write( d ); }
static std::optional<Message> Att( ChatBackend &b, const QString &room, const QString &name ) { for ( auto &m : b.messages( room ) ) if ( m.att && m.att->name == name ) return m; return std::nullopt; }
static NodeBackendOptions Opt( const QString &dir, const QString &name = "" ) { NodeBackendOptions o; o.dataDir = dir; o.name = name; return o; }

int main( int argc, char **argv ) {
	QApplication app( argc, argv ); QTemporaryDir tmp; QString base = tmp.path();
	// ---- persistence, clamping
	{
		auto A = std::make_unique<NodeBackend>( Opt( base + "/A", "Alice" ) ); CHECK( A->ok() ); Settings s = A->settings(); CHECK( s.bwTotalKBps == 0 && s.bwPerFileKBps == 0 && s.maxDownloads == 3, "defaults: unlimited, 3 downloads" );
		s.bwTotalKBps = 500; s.bwPerFileKBps = 200; s.maxDownloads = 2; s.cacheLimitMB = 1024; A->setSettings( s ); auto j = Json( base + "/A/settings.json" );
		CHECK( j["version"].toInt() == 2 && j["bwTotalKBps"].toInt() == 500 && j["bwPerFileKBps"].toInt() == 200 && j["maxDownloads"].toInt() == 2, "the file is versioned and holds the transfer limits" );
		s.maxDownloads = 99; s.bwTotalKBps = -5; A->setSettings( s ); CHECK( A->settings().maxDownloads == 10 && A->settings().bwTotalKBps == 0, "out-of-range values are clamped" ); CHECK( Json( base + "/A/settings.json" )["maxDownloads"].toInt() == 10, "...and saved clamped" );
		s.maxDownloads = 2; s.bwTotalKBps = 500; A->setSettings( s );
	}
	{ auto A = std::make_unique<NodeBackend>( Opt( base + "/A", "Alice" ) ); Settings s = A->settings(); CHECK( s.bwTotalKBps == 500 && s.bwPerFileKBps == 200 && s.maxDownloads == 2 && s.cacheLimitMB == 1024, "settings survive a restart" ); }
	{ Put( base + "/B/settings.json", R"({"version":2,"maxDownloads":99,"bwTotalKBps":-5,"cacheLimitMB":3,"shareFps":500,"name":"Bea"})" ); auto B = std::make_unique<NodeBackend>( Opt( base + "/B" ) ); Settings s = B->settings();
	  CHECK( s.maxDownloads == 10 && s.bwTotalKBps == 0 && s.cacheLimitMB == 100 && s.shareFps == 60 && s.name == "Bea", "a hand-edited file is clamped on load (%d %d %d %d)", s.maxDownloads, s.bwTotalKBps, s.cacheLimitMB, s.shareFps ); }
	{ Put( base + "/old/settings.json", R"({"name":"Olga","shareRes":2,"cacheLimitMB":700})" ); auto O = std::make_unique<NodeBackend>( Opt( base + "/old" ) ); CHECK( O->settings().name == "Olga" && O->settings().cacheLimitMB == 700 && O->settings().maxDownloads == 3, "a WIP12 file (no version) still loads, new keys take their defaults" );
	  Settings s = O->settings(); s.cacheLimitMB = 800; O->setSettings( s ); CHECK( Json( base + "/old/settings.json" )["version"].toInt() == 2, "and is rewritten as version 2" ); }
	// ---- a file from a newer GameLink is never rewritten
	{
		QByteArray orig = R"({"version":99,"name":"Zed","bwTotalKBps":123})"; Put( base + "/C/settings.json", orig ); auto C = std::make_unique<NodeBackend>( Opt( base + "/C" ) ); Settings s = C->settings();
		CHECK( s.name != "Zed" && s.bwTotalKBps == 0, "a newer file is not interpreted" ); s.maxDownloads = 5; C->setSettings( s ); QString err; CHECK( !C->resetSettings( QString(), err ) && !err.isEmpty(), "reset refuses on a newer file" ); CHECK( Raw( base + "/C/settings.json" ) == orig, "the newer file is byte-for-byte untouched" );
	}
	// ---- reset, export, import
	{
		auto A = std::make_unique<NodeBackend>( Opt( base + "/A", "Alice" ) ); QString err; CHECK( A->resetSettings( "transfers", err ), "%s", qPrintable( err ) ); Settings s = A->settings();
		CHECK( s.bwTotalKBps == 0 && s.bwPerFileKBps == 0 && s.maxDownloads == 3 && s.cacheLimitMB == 1024 && s.name == "Alice", "resetting one section changes only that section" ); auto j = Json( base + "/A/settings.json" ); CHECK( !j.contains( "bwTotalKBps" ) && j.contains( "cacheLimitMB" ), "the keys are removed, not zeroed" );
		CHECK( !A->resetSettings( "bogus", err ) && !err.isEmpty(), "unknown section" );
		s.bwTotalKBps = 800; s.bwPerFileKBps = 100; s.maxDownloads = 4; s.downloadDir = "/x/private/dl"; s.micDevice = "device-id-1"; A->setSettings( s );
		QString text = A->exportPreferences(); auto ej = QJsonDocument::fromJson( text.toUtf8() ).object(); CHECK( ej["format"].toString() == "gamelink-prefs" && ej["prefs"].toObject()["bwTotalKBps"].toInt() == 800, "export holds the preferences" );
		CHECK( !text.contains( "/x/private" ) && !text.contains( "device-id-1" ) && !text.contains( "saved" ), "export never holds folders, device ids or saved items" );
		auto D = std::make_unique<NodeBackend>( Opt( base + "/D", "Dora" ) ); QString rep; CHECK( D->importPreferences( text, rep ), "%s", qPrintable( rep ) ); Settings d = D->settings();
		CHECK( d.bwTotalKBps == 800 && d.bwPerFileKBps == 100 && d.maxDownloads == 4 && d.name == "Alice" && d.downloadDir != "/x/private/dl" && d.micDevice.isEmpty(), "import applies the preferences, never paths or devices; the display name is a portable preference (bw %d/%d dl %d name %s dir %s mic %s)", d.bwTotalKBps, d.bwPerFileKBps, d.maxDownloads, qPrintable( d.name ), qPrintable( d.downloadDir ), qPrintable( d.micDevice ) );
		QString rep2; CHECK( !D->importPreferences( R"({"format":"gamelink-prefs","version":2,"prefs":{"maxDownloads":99,"bwTotalKBps":5}})", rep2 ) && !rep2.isEmpty() && D->settings().bwTotalKBps == 800, "an out-of-range import is refused whole: nothing changes" );
		QString rep3; CHECK( !D->importPreferences( "this is not json", rep3 ) && !rep3.isEmpty(), "garbage is refused" );
		CHECK( A->resetSettings( QString(), err ), "%s", qPrintable( err ) ); CHECK( A->settings().cacheLimitMB == 2048 && A->settings().maxDownloads == 3 && A->settings().name == "Me", "reset all: back to the defaults" );
	}
	// ---- the dialog
	{
		auto D = std::make_unique<NodeBackend>( Opt( base + "/D", "Dora" ) ); SettingsDialog dlg( D->settings(), nullptr, D.get() ); dlg.show();
		auto *tot = dlg.findChild<QSpinBox *>( "bwTotal" ); auto *per = dlg.findChild<QSpinBox *>( "bwPerFile" ); auto *mx = dlg.findChild<QSpinBox *>( "maxDownloads" ); CHECK( tot && per && mx, "the transfer controls exist" ); if ( !tot || !per || !mx ) return 1;
		CHECK( tot->value() == 800 && per->value() == 100 && mx->value() == 4, "they show the current values" ); tot->setValue( 0 ); mx->setValue( 6 ); per->setValue( 50 ); Settings r = dlg.result(); CHECK( r.bwTotalKBps == 0 && r.bwPerFileKBps == 50 && r.maxDownloads == 6, "and their values reach the result" );
		CHECK( tot->specialValueText() == "Unlimited" && tot->minimum() == 0 && mx->minimum() == 1 && mx->maximum() == 10, "0 reads as Unlimited; downloads 1..10" );
		for ( const char *n : { "resetSectionBtn", "resetAllBtn", "exportBtn", "importBtn" } ) CHECK( dlg.findChild<QPushButton *>( n ) && dlg.findChild<QPushButton *>( n )->isEnabled(), "%s exists", n );
		QTimer yes; yes.setInterval( 50 ); QObject::connect( &yes, &QTimer::timeout, [] { for ( auto *w : QApplication::topLevelWidgets() ) if ( auto *mb = qobject_cast<QMessageBox *>( w ) ) if ( mb->isVisible() ) { if ( auto *y = mb->button( QMessageBox::Yes ) ) y->click(); else if ( auto *ok = mb->button( QMessageBox::Ok ) ) ok->click(); } } ); yes.start();
		auto *sec = dlg.findChild<QComboBox *>( "resetSection" ); CHECK( sec && sec->findData( "transfers" ) >= 0, "the section list has Transfers" ); sec->setCurrentIndex( sec->findData( "transfers" ) ); dlg.findChild<QPushButton *>( "resetSectionBtn" )->click();
		CHECK( D->settings().maxDownloads == 3 && D->settings().bwTotalKBps == 0 && !dlg.isVisible(), "Reset this section (confirmed) resets and closes the dialog without applying stale values" );
		yes.stop();
	}
	// ---- a real transfer: speed cap on the sender, one download slot on the receiver
	{
		auto A = std::make_unique<NodeBackend>( Opt( base + "/TA", "Alice" ) ); auto B = std::make_unique<NodeBackend>( Opt( base + "/TB", "Bob" ) ); CHECK( A->ok() && B->ok() ); if ( !A->ok() || !B->ok() ) return 1;
		Settings sa = A->settings(); sa.bwTotalKBps = 300; A->setSettings( sa ); Settings sb = B->settings(); sb.maxDownloads = 1; sb.downloadDir = base + "/TB_dl"; B->setSettings( sb );
		QString room = A->addContact( B->myKey(), B->listenAddress() ); B->addContact( A->myKey(), A->listenAddress() ); A->sendFile( room, MakeFile( base + "/one.bin", 700000, 1 ) ); A->sendFile( room, MakeFile( base + "/two.bin", 700000, 2 ) );
		CHECK( WaitFor( [&] { return Att( *B, room, "one.bin" ) && Att( *B, room, "two.bin" ); } ) ); if ( !Att( *B, room, "one.bin" ) || !Att( *B, room, "two.bin" ) ) return 1; QString id1 = Att( *B, room, "one.bin" )->att->id, id2 = Att( *B, room, "two.bin" )->att->id;
		QElapsedTimer t; t.start(); B->download( id1 ); B->download( id2 ); auto a1 = Att( *B, room, "one.bin" ), a2 = Att( *B, room, "two.bin" ); CHECK( a1 && a2 && !a1->att->queued && a2->att->queued, "one slot: the first runs, the second is queued (card says so)" );
		B->togglePause( id2 ); a2 = Att( *B, room, "two.bin" ); CHECK( a2 && !a2->att->queued && a2->att->state != XferState::Done, "tapping a queued card takes it out of the line" ); B->download( id2 ); a2 = Att( *B, room, "two.bin" ); CHECK( a2 && a2->att->queued, "downloading it again puts it back in line" );
		CHECK( WaitFor( [&] { auto x = Att( *B, room, "one.bin" ), y = Att( *B, room, "two.bin" ); return x && y && x->att->state == XferState::Done && y->att->state == XferState::Done; }, 40000 ), "both finish" ); qint64 ms = t.elapsed();
		CHECK( ms > 3000, "300 KB/s really limits 1.4 MB: took %lld ms", (long long)ms ); CHECK( !Att( *B, room, "two.bin" )->att->queued, "nothing is queued any more" );
		B->saveToDownloads( id1 ); B->saveToDownloads( id2 ); QByteArray o1 = Raw( base + "/one.bin" ), o2 = Raw( base + "/two.bin" ); CHECK( Raw( base + "/TB_dl/one.bin" ) == o1 && Raw( base + "/TB_dl/two.bin" ) == o2 && !o1.isEmpty(), "the files arrive intact" );
	}
	printf( "\n%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

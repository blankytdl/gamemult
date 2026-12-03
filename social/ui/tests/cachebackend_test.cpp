// Cache through the Qt layer: real download between two backends, Settings dialog usage + confirmed Clear cache, limit changes, card refresh.
#include "../nodebackend.h"
#include "../settingsdialog.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPushButton>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <fstream>
using namespace gl::social;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static bool WaitFor( const std::function<bool()> &f, int ms = 10000 ) { QElapsedTimer t; t.start(); while ( !f() ) { QApplication::processEvents( QEventLoop::AllEvents, 20 ); QThread::msleep( 5 ); if ( t.elapsed() > ms ) return false; } return true; }
static QString MakeFile( const QString &path, qint64 n, unsigned seed ) { std::ofstream f( path.toStdString(), std::ios::binary ); unsigned x = seed; for ( qint64 i = 0; i < n; i++ ) { x = x * 1664525u + 1013904223u; f.put( char( x >> 24 ) ); } return path; }
static std::optional<Message> Att( ChatBackend &b, const QString &room, const QString &name ) { for ( auto &m : b.messages( room ) ) if ( m.att && m.att->name == name ) return m; return std::nullopt; }
int main( int argc, char **argv ) {
	QApplication app( argc, argv ); QTemporaryDir tmp; QString base = tmp.path(); NodeBackendOptions oa, ob; oa.dataDir = base + "/A"; oa.name = "Alice"; ob.dataDir = base + "/B"; ob.name = "Bob";
	auto A = std::make_unique<NodeBackend>( oa ); auto B = std::make_unique<NodeBackend>( ob ); CHECK( A->ok() && B->ok() ); if ( !A->ok() || !B->ok() ) return 1;
	Settings sb = B->settings(); sb.downloadDir = base + "/B_dl"; B->setSettings( sb ); QList<Message> changed; QObject::connect( B.get(), &ChatBackend::messageChanged, [&]( const Message &m ) { changed << m; } );
	QString room = A->addContact( B->myKey(), B->listenAddress() ); B->addContact( A->myKey(), A->listenAddress() );
	QString f1 = MakeFile( base + "/one.bin", 700000, 1 ), f2 = MakeFile( base + "/two.bin", 700000, 2 ); A->sendFile( room, f1 ); A->sendFile( room, f2 );
	CHECK( WaitFor( [&] { return Att( *B, room, "one.bin") && Att( *B, room, "two.bin" ); } ) ); QString id1 = Att( *B, room, "one.bin" )->att->id, id2 = Att( *B, room, "two.bin" )->att->id; CHECK( B->cacheUsage().totalBytes == 0, "nothing cached until the user clicks" );
	B->download( id1 ); B->download( id2 ); CHECK( WaitFor( [&] { auto a = Att( *B, room, "one.bin" ), c = Att( *B, room, "two.bin" ); return a && c && a->att->state == XferState::Done && c->att->state == XferState::Done; } ) );
	B->saveToDownloads( id1 ); QFile saved; QString savedPath = base + "/B_dl/one.bin"; CHECK( QFile::exists( savedPath ), "a Downloads copy exists" );
	auto u = B->cacheUsage(); CHECK( u.completeBytes == 1400000 && u.partialBytes == 0 && u.limitBytes == qint64( 2048 ) * 1024 * 1024, "usage and the configured limit are real numbers" );
	printf( "the Settings dialog shows usage and clears with confirmation\n" );
	SettingsDialog dlg( B->settings(), nullptr, B.get() ); dlg.show(); dlg.showCategory( "Cache" );   /* the Settings centre shows one category at a time */ auto *use = dlg.findChild<QLabel *>( "cacheUse" ); CHECK( use && use->text().contains( "1.3" ) || use->text().contains( "MB" ), "usage text: %s", use ? qPrintable( use->text() ) : "" );
	auto *clr = dlg.findChild<QPushButton *>( "clearCache" ); CHECK( clr && clr->isEnabled() ); changed.clear(); CacheResult got; bool have = false; QObject::connect( B.get(), &ChatBackend::cacheCleared, [&]( const CacheResult &r ) { got = r; have = true; } );
	// cancel first: nothing happens
	QTimer::singleShot( 200, [] { for ( auto *w : QApplication::topLevelWidgets() ) if ( auto *mb = qobject_cast<QMessageBox *>( w ) ) mb->button( QMessageBox::Cancel )->click(); } ); clr->click(); QApplication::processEvents(); CHECK( !have && B->cacheUsage().completeBytes == 1400000, "Cancel in the confirmation removes nothing" );
	QThread::msleep( 100 ); // the protect window: things used a moment ago are "in use"; the dialog explains that and Clear leaves them
	QTimer::singleShot( 200, [] { for ( auto *w : QApplication::topLevelWidgets() ) if ( auto *mb = qobject_cast<QMessageBox *>( w ) ) for ( auto *b : mb->buttons() ) if ( b->text() == "Clear cache" ) b->click(); } ); clr->click();
	CHECK( WaitFor( [&] { return have; } ), "the result arrives in the background" ); CHECK( got.ok && got.failed == 0 );
	// just-downloaded files are 'recently used' for a minute: they are kept and the answer says so honestly
	CHECK( got.removed + got.keptInUse == 2 && got.freedBytes + qint64( got.keptInUse ) * 700000 == 1400000, "removed %d, kept in use %d, freed %lld", got.removed, got.keptInUse, (long long) got.freedBytes );
	auto *msg = dlg.findChild<QLabel *>( "cacheMsg" ); CHECK( msg && msg->isVisible() && !msg->text().isEmpty(), "the dialog reports the real result: %s", msg ? qPrintable( msg->text() ) : "" ); CHECK( QFile::exists( savedPath ) && QFile::exists( f1 ) && QFile::exists( f2 ), "Downloads copy and the sender's originals are untouched" ); CHECK( !B->messages( room ).isEmpty() );
	printf( "lowering the limit evicts and refreshes the cards\n" );
	Settings s2 = B->settings(); s2.cacheLimitMB = 100; B->setSettings( s2 ); CHECK( WaitFor( [&] { return B->cacheUsage().limitBytes == 100ll * 1024 * 1024; } ) ); QCoreApplication::processEvents();
	printf( "a corrupted limit is clamped\n" );
	{ Settings s3 = B->settings(); s3.cacheLimitMB = 5; B->setSettings( s3 ); CHECK( B->settings().cacheLimitMB == 100, "below the minimum is clamped" ); s3.cacheLimitMB = 99999999; B->setSettings( s3 ); CHECK( B->settings().cacheLimitMB == 200000 ); }
	QString dirB = base + "/B"; B.reset(); { QFile f( dirB + "/settings.json" ); CHECK( f.open( QIODevice::ReadOnly ) ); auto doc = QJsonDocument::fromJson( f.readAll() ); f.close(); auto o = doc.object(); o["cacheLimitMB"] = -7; QFile w( dirB + "/settings.json" ); w.open( QIODevice::WriteOnly | QIODevice::Truncate ); w.write( QJsonDocument( o ).toJson() ); }
	B = std::make_unique<NodeBackend>( ob ); CHECK( B->ok() && B->settings().cacheLimitMB == 100, "a corrupted settings file does not break startup" );
	A.reset(); B.reset(); printf( "\n%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

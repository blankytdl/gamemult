// Tests for preflight, verification, snapshots, reports, the local DB and the operation log (fake game folders only). WRITTEN IN WIP13, NOT YET RUN.
#include <gl/compat_manage.h>
#include <cstdio>
#include <fstream>
#include <random>
using namespace gl::compat;
namespace fs = std::filesystem;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static std::string MakePe( bool x64, const std::string &tail ) {
	std::string s( 0x40, '\0' ); s[0] = 'M'; s[1] = 'Z'; s[0x3c] = 0x40; s += std::string( "PE\0\0", 4 ); s += x64 ? std::string( "\x64\x86", 2 ) : std::string( "\x4c\x01", 2 ); s += std::string( 600, '\0' ); return s + tail;
}
static void Put( const fs::path &p, const std::string &d ) { fs::create_directories( p.parent_path() ); std::ofstream( p, std::ios::binary ) << d; }
static std::string Get( const fs::path &p ) { std::ifstream i( p, std::ios::binary ); return std::string( std::istreambuf_iterator<char>( i ), {} ); }
static fs::path Tmp() { static std::mt19937_64 r( std::random_device{}() ); fs::path p = fs::temp_directory_path() / ( "gl_cmanage_" + std::to_string( r() ) ); fs::create_directories( p ); return p; }
static bool Has( const std::vector<Issue> &v, const char *code, Severity s ) { for ( auto &i : v ) if ( i.code == code && i.sev == s ) return true; return false; }

int main() {
	fs::path root = Tmp(), game = root / "Game", gbe = root / "gbe";
	Put( game / "steam_api64.dll", MakePe( true, "ORIGINAL" ) ); Put( game / "steam_appid.txt", "480\n"); Put( gbe / "x64/steam_api64.dll", MakePe( true, "GBE" ) ); Put( gbe / "x86/steam_api.dll", MakePe( false, "GBE86" ) );   // the installer needs both bundled architectures, like the real release

	// preflight
	auto p = RunPreflight( game, gbe ); CHECK( p.canInstall, "clean game passes" ); CHECK( Has( p.issues, "ready", Severity::Info ), "ready note" ); CHECK( p.freeBytes >= p.neededBytes, "disk" );
	CHECK( !RunPreflight( root / "nope", gbe ).canInstall && Has( RunPreflight( root / "nope", gbe ).issues, "no-folder", Severity::Block ), "missing folder blocks" );
	CHECK( !RunPreflight( game, root / "emptygbe" ).canInstall && Has( RunPreflight( game, root / "emptygbe" ).issues, "no-gbe", Severity::Block ), "missing bundled dll blocks" );
	{ fs::path g2 = root / "G2"; Put( g2 / "steam_api64.dll", MakePe( true, "x" ) ); Put( g2 / "EasyAntiCheat/x.dll", "x" ); auto q = RunPreflight( g2, gbe ); CHECK( !q.canInstall && Has( q.issues, "anti-cheat", Severity::Block ), "anti-cheat blocks" ); }
	{ fs::path g3 = root / "G3"; Put( g3 / "readme.txt", "x" ); CHECK( Has( RunPreflight( g3, gbe ).issues, "no-steam-api", Severity::Block ), "no dll blocks" ); }
	{ fs::path g4 = root / "G4"; Put( g4 / "steam_api64.dll", "not a pe file" ); CHECK( Has( RunPreflight( g4, gbe ).issues, "unknown-arch", Severity::Block ), "unknown arch blocks" ); }

	// report before install
	auto rep = BuildReport( "Test Game", game, gbe, 1000 ); CHECK( rep.verdict == "ready" && rep.appId == 480, "ready verdict %s", rep.verdict.c_str() );

	// install, verify, snapshot
	InstallRequest q; q.gameDir = game; q.gbeDir = gbe; q.gbeVersion = "test"; q.playerName = "Tester"; q.playerPublicHex = std::string( 64, 'a' );
	auto ir = Install( q ); CHECK( ir.ok, "install: %s", ir.error.c_str() );
	auto v = VerifyInstall( game ); CHECK( v.installed && v.healthy && v.files.size() == 1 && v.files[0].status == "ok", "fresh install verifies" );
	CHECK( BuildReport( "Test Game", game, gbe, 2000 ).verdict == "installed", "installed verdict" );
	std::string id; auto b = CreateBackup( game, &id, 5000 ); CHECK( b.ok && !id.empty(), "backup: %s", b.error.c_str() ); CHECK( ListBackups( game ).size() == 1 && ListBackups( game )[0].files >= 1, "listed" );
	std::string ini = Get( game / "steam_settings/configs.user.ini" ); CHECK( !ini.empty(), "settings written" );
	fs::remove( game / "steam_settings/configs.user.ini" ); auto v2 = VerifyInstall( game ); CHECK( !v2.healthy && v2.missingSettings.size() == 1, "missing settings file noticed" );
	auto rb = RestoreBackup( game, id ); CHECK( rb.ok && Get( game / "steam_settings/configs.user.ini" ) == ini, "snapshot restores the file: %s", rb.error.c_str() ); CHECK( VerifyInstall( game ).healthy, "healthy again" );
	CHECK( !RestoreBackup( game, "../evil" ).ok, "path-like id refused" ); CHECK( !RestoreBackup( game, "99999" ).ok, "unknown id refused" );
	{ // a damaged snapshot file is refused before anything is written
		fs::path f = game / ".gamelink/backups" / id / "files/steam_settings/configs.user.ini"; Put( f, "tampered" ); fs::remove( game / "steam_settings/configs.user.ini" );
		auto bad = RestoreBackup( game, id ); CHECK( !bad.ok && !fs::exists( game / "steam_settings/configs.user.ini" ), "tampered snapshot refused, nothing written" ); }
	for ( int i = 0; i < 7; ++i ) CreateBackup( game, nullptr, 6000 + i ); CHECK( ListBackups( game ).size() == 5, "only the newest 5 are kept (%zu)", ListBackups( game ).size() );
	// a game update replaces the dll
	Put( game / "steam_api64.dll", MakePe( true, "UPDATED" ) ); auto v3 = VerifyInstall( game ); CHECK( !v3.healthy && v3.files[0].status == "replaced-by-game-update", "update noticed" );
	CHECK( BuildReport( "Test Game", game, gbe, 3000 ).verdict == "needs-attention", "needs-attention verdict" );

	// redaction and JSON round trip
	CHECK( RedactPath( "C:\\Users\\Alice\\Games\\X" ) == "<home>\\Games\\X", "windows home: %s", RedactPath( "C:\\Users\\Alice\\Games\\X" ).c_str() ); CHECK( RedactPath( "/home/bob/g" ) == "<home>/g", "linux home" ); CHECK( RedactPath( "D:\\Games\\X" ) == "D:\\Games\\X", "other drives untouched" );
	CompatReport cr; cr.title = "A \"quoted\" title"; cr.gameDir = "C:/Users/Alice/G"; cr.verdict = "blocked"; cr.appId = 7; cr.at = 99; cr.issues.push_back( { Severity::Block, "x", "C:\\Users\\Alice\\a failed" } );
	std::string red = ReportToJson( cr, true ); CHECK( red.find( "Alice" ) == std::string::npos, "redacted export has no user name" ); CompatReport back; CHECK( ReportFromJson( ReportToJson( cr, false ), back ) && back.title == cr.title && back.appId == 7 && back.issues.size() == 1 && back.issues[0].sev == Severity::Block, "round trip" );

	// database
	{ CompatDb db( root / "db/compat-db.json" ); CHECK( db.Load() && db.size() == 0, "missing file = empty" ); db.Put( cr ); CHECK( db.Save(), "save" ); CompatDb db2( root / "db/compat-db.json" ); CHECK( db2.Load() && db2.size() == 1 && db2.Find( cr.gameDir ) && db2.Find( cr.gameDir )->verdict == "blocked", "reload" ); CHECK( db2.Remove( cr.gameDir ) && !db2.Remove( cr.gameDir ), "remove" );
	  Put( root / "db/bad.json", "{not json" ); CompatDb db3( root / "db/bad.json" ); CHECK( !db3.Load() && db3.size() == 0 && fs::exists( root / "db/bad.json.bad" ) && !fs::exists( root / "db/bad.json" ), "corrupt file kept aside" ); }

	// operation log
	{ OpLog log( root / "log/ops.jsonl", 400 ); for ( int i = 0; i < 12; ++i ) CHECK( log.Append( { (int64_t)i, "install", "game" + std::to_string( i ), "line \"with\" quotes\n", i % 2 == 0 } ), "append" );
	  auto t = log.Tail( 5 ); CHECK( t.size() <= 5 && !t.empty() && t.back().subject == "game11" && t.back().detail == "line \"with\" quotes\n" && !t.back().ok, "tail newest last" ); CHECK( fs::exists( root / "log/ops.jsonl.1" ), "rotated once the cap was reached" ); CHECK( fs::file_size( root / "log/ops.jsonl" ) <= 400 + 200, "current file stays near the cap" ); }

	std::error_code ec; fs::remove_all( root, ec ); printf( "compat_manage_test: %d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

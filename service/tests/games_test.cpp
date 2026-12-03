#include <gl/games.h>
#include <gl/compat.h>
#include <cstdio>
#include <fstream>
#include <random>
using namespace gl::games;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static void Put( const fs::path &p, const std::string &d ) { fs::create_directories( p.parent_path() ); std::ofstream( p, std::ios::binary ) << d; }
static const GameEntry *Find( const std::vector<GameEntry> &v, const std::string &title ) { for ( auto &g : v ) if ( g.title == title ) return &g; return nullptr; }
int main() {
	std::mt19937_64 r( std::random_device{}() ); fs::path root = fs::temp_directory_path() / ( "gl_games_" + std::to_string( r() ) ); fs::create_directories( root );
	std::map<std::string, gl::vlan::Profile> prof; { gl::vlan::Profile p; p.id = "age2"; p.title = "Age of Empires II"; prof["age2"] = p; gl::vlan::Profile q; q.id = "age1"; q.title = "Age of Empires"; prof["age1"] = q; gl::vlan::Profile g; g.id = "gzh"; g.title = "Command & Conquer: Generals Zero Hour"; prof["gzh"] = g; }

	printf( "library folders\n" );
	auto libs = ParseLibraryFolders( "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n\t\t\"label\"\t\t\"\"\n\t}\n\t\"1\"\n\t{\n\t\t\"path\"\t\t\"D:\\\\SteamLibrary\"\n\t}\n}\n" );
	CHECK( libs.size() == 2 && libs[0] == "C:\\Program Files (x86)\\Steam" && libs[1] == "D:\\SteamLibrary", "%zu", libs.size() );

	printf( "profile matching uses whole words\n" );
	CHECK( MatchProfile( "Age of Empires II: Definitive Edition", prof ) == "age2", "%s", MatchProfile( "Age of Empires II: Definitive Edition", prof ).c_str() );
	CHECK( MatchProfile( "Age of Empires", prof ) == "age1" );
	CHECK( MatchProfile( "Age of Mythology", prof ).empty() );
	CHECK( MatchProfile( "Generals Zero Hour", prof ) == "gzh" );
	CHECK( MatchProfile( "", prof ).empty() && MatchProfile( "Doom", prof ).empty() );

	printf( "steam library scan\n" );
	fs::path lib = root / "SteamLibrary"; fs::path apps = lib / "steamapps";
	Put( apps / "appmanifest_105450.acf", "\"AppState\"\n{\n\t\"appid\"\t\t\"105450\"\n\t\"name\"\t\t\"Age of Empires II: Definitive Edition\"\n\t\"installdir\"\t\t\"AoE2DE\"\n}\n" );
	Put( apps / "common/AoE2DE/AoE2DE_s.exe", std::string( 5000, 'x' ) ); Put( apps / "common/AoE2DE/steam_api64.dll", "MZ" ); Put( apps / "common/AoE2DE/unins000.exe", std::string( 9000, 'y' ) );
	Put( apps / "appmanifest_1.acf", "\"AppState\"\n{\n\t\"appid\"\t\t\"1\"\n\t\"name\"\t\t\"Evil\"\n\t\"installdir\"\t\t\"..\\\\..\\\\Windows\"\n}\n" );   // hostile manifest
	Put( apps / "appmanifest_2.acf", "\"AppState\"\n{\n\t\"appid\"\t\t\"2\"\n\t\"name\"\t\t\"Shooter\"\n\t\"installdir\"\t\t\"Shooter\"\n}\n" );
	Put( apps / "common/Shooter/Shooter.exe", "x" ); Put( apps / "common/Shooter/steam_api64.dll", "MZ" ); Put( apps / "common/Shooter/EasyAntiCheat/eac.dll", "x" );
	Put( apps / "common/Unlisted Game/game.exe", "x" );
	Put( root / "Loose/Generals Zero Hour/generals.exe", "x" );
	auto v = Detect( { lib.string(), ( root / "nope" ).string() }, { ( root / "Loose/Generals Zero Hour" ).string(), ( root / "missing" ).string() }, prof );
	CHECK( v.size() == 4, "%zu games", v.size() );
	auto *a = Find( v, "Age of Empires II: Definitive Edition" ); CHECK( a && a->category == "steamworks" && a->appId == 105450 && a->id == "steam:105450" && a->profileId == "age2" && fs::path( a->exe ).filename() == "AoE2DE_s.exe", "aoe2" );
	auto *s = Find( v, "Shooter" ); CHECK( s && s->category == "blocked" && !s->blockers.empty(), "anti-cheat game must be blocked" );
	auto *u = Find( v, "Unlisted Game" ); CHECK( u && u->category == "lan" && u->id.rfind( "dir:", 0 ) == 0, "unlisted" );
	auto *g = Find( v, "Generals Zero Hour" ); CHECK( g && g->category == "lan" && g->profileId == "gzh", "loose dir + profile" );
	for ( auto &e : v ) CHECK( e.dir.find( "Windows" ) == std::string::npos, "hostile installdir was followed: %s", e.dir.c_str() );
	CHECK( !a || a->exe.find( "unins" ) == std::string::npos );
	printf( "exe finder looks below the chosen folder\n" );
	fs::path ng = root / "Nested Game";
	Put( ng / "Nested Game.exe", std::string( 300, 'l' ) );                                           // tiny root launcher stub
	Put( ng / "Nested Game/Binaries/Win64/Nested Game-Win64-Shipping.exe", std::string( 9000, 'g' ) ); Put( ng / "Nested Game/Binaries/Win64/steam_api64.dll", "MZ" );
	Put( ng / "_CommonRedist/vcredist_x64.exe", std::string( 90000, 'r' ) ); Put( ng / "unins000.exe", std::string( 90000, 'u' ) ); Put( ng / "Nested Game/Binaries/Win64/CrashReportClient.exe", std::string( 90000, 'c' ) );
	auto ex = FindExes( ng, "Nested Game" );
	CHECK( !ex.empty() && fs::path( ex[0] ).filename() == "Nested Game-Win64-Shipping.exe", "best = exe next to steam_api64.dll: %s", ex.empty() ? "(none)" : ex[0].c_str() );
	CHECK( ex.size() == 2, "installers, redistributables and crash handlers are skipped (%zu found)", ex.size() );
	CHECK( GuessExe( ng, "Nested Game" ) == ex[0], "GuessExe = FindExes()[0]" );
	Put( root / "OnlyInstallers/setup.exe", "x" ); Put( root / "OnlyInstallers/unins000.exe", "x" ); fs::create_directories( root / "Empty" );
	CHECK( GuessExe( root / "OnlyInstallers", "Only" ).empty() && GuessExe( root / "Empty", "Empty" ).empty() && GuessExe( root / "does-not-exist", "x" ).empty(), "nothing launchable -> empty, no crash" );
	Put( root / "Deep/a/b/c/d/e/f/deep.exe", "x" ); Put( root / "Deep/top.exe", "x" );
	CHECK( FindExes( root / "Deep", "Deep" ).size() == 1, "search depth is bounded" );
	Put( root / "Title Match/other.exe", std::string( 5000, 'o' ) ); Put( root / "Title Match/titlematch.exe", std::string( 100, 't' ) );
	CHECK( fs::path( GuessExe( root / "Title Match", "Title Match" ) ).filename() == "titlematch.exe", "title match beats size" );
	std::error_code ec; fs::remove_all( root, ec );
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

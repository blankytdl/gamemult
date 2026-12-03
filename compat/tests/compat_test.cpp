// Tests for the Goldberg compatibility manager against fake game folders (no real games, no network).
#include <gl/compat.h>
#include <gl/identity.h>
#include <cstdio>
#include <fstream>
#include <map>
#include <random>
using namespace gl::compat;
namespace fs = std::filesystem;

static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )

static std::string MakePe( bool x64, const std::string &tail ) {
	std::string s( 0x40, '\0' ); s[0] = 'M'; s[1] = 'Z'; s[0x3c] = 0x40;
	s += std::string( "PE\0\0", 4 ); s += x64 ? std::string( "\x64\x86", 2 ) : std::string( "\x4c\x01", 2 );
	s += std::string( 600, '\0' ); return s + tail;
}
static void Put( const fs::path &p, const std::string &d ) { fs::create_directories( p.parent_path() ); std::ofstream( p, std::ios::binary ) << d; }
static std::string Get( const fs::path &p ) { std::ifstream i( p, std::ios::binary ); return std::string( std::istreambuf_iterator<char>( i ), {} ); }
typedef std::map<std::string, std::string> Snap;
static Snap Snapshot( const fs::path &root ) {
	Snap s; for ( auto &e : fs::recursive_directory_iterator( root ) ) s[fs::relative( e.path(), root ).generic_string()] = e.is_directory() ? "<dir>" : gl::Sha256Hex( Get( e.path() ) ); return s;
}
static fs::path Tmp() { static std::mt19937_64 r( std::random_device{}() ); fs::path p = fs::temp_directory_path() / ( "gl_compat_" + std::to_string( r() ) ); fs::create_directories( p ); return p; }

static const std::string kIfaces = std::string( "SteamUser021\0SteamFriends017\0SteamNetworkingSockets012\0junk", 55 );
static const std::string kOrig64 = MakePe( true, kIfaces + "ORIGINAL64" ), kOrig86 = MakePe( false, kIfaces + "ORIGINAL86" );

struct Env { fs::path root, game, gbe; };
static Env NewEnv( bool withAppId = true ) {
	Env e; e.root = Tmp(); e.game = e.root / "MyGame"; e.gbe = e.root / "gbe";
	Put( e.gbe / "x64" / "steam_api64.dll", MakePe( true, "GBE-FAKE-X64" ) ); Put( e.gbe / "x86" / "steam_api.dll", MakePe( false, "GBE-FAKE-X86" ) );
	Put( e.game / "Binaries/Win64/steam_api64.dll", kOrig64 ); Put( e.game / "steam_api.dll", kOrig86 ); Put( e.game / "game.exe", "exe" ); Put( e.game / "data/level.dat", "data" );
	if ( withAppId ) Put( e.game / "steam_appid.txt", "480\n" );
	return e;
}
static InstallRequest Req( const Env &e ) {
	InstallRequest q; q.gameDir = e.game; q.gbeDir = e.gbe; q.gbeVersion = "test"; q.playerName = "Alice"; q.playerPublicHex = std::string( 64, 'a' ); q.broadcastPeers = { "10.77.0.2", "10.77.0.255", "bad host!" }; return q;
}

int main() {
	printf( "PE architecture\n" );
	{ Env e = NewEnv(); CHECK( PeArch( e.game / "Binaries/Win64/steam_api64.dll" ) == Arch::X64, "x64" ); CHECK( PeArch( e.game / "steam_api.dll" ) == Arch::X86, "x86" ); CHECK( PeArch( e.game / "game.exe" ) == Arch::Unknown, "garbage" ); }

	printf( "install, idempotence, exact restore\n" );
	{
		Env e = NewEnv(); Snap before = Snapshot( e.game ); auto q = Req( e );
		auto s = Scan( e.game ); CHECK( s.steamApiDlls.size() == 2, "found nested + root dlls: %zu", s.steamApiDlls.size() ); CHECK( s.appId && *s.appId == 480, "appid" );
		auto r = Install( q ); CHECK( r.ok, "install: %s", r.error.c_str() );
		CHECK( Get( e.game / "Binaries/Win64/steam_api64.dll" ) == MakePe( true, "GBE-FAKE-X64" ), "x64 dll swapped for GBE x64" );
		CHECK( Get( e.game / "steam_api.dll" ) == MakePe( false, "GBE-FAKE-X86" ), "x86 dll swapped for GBE x86" );
		CHECK( Get( e.game / "Binaries/Win64/steam_api64.dll.gamelink-orig" ) == kOrig64, "x64 backup is the original" );
		std::string ini = Get( e.game / "Binaries/Win64/steam_settings/configs.user.ini" );
		CHECK( ini.find( "account_name=Alice" ) != std::string::npos, "player name written" );
		CHECK( ini.find( "account_steamid=7656" ) != std::string::npos, "local steamid derived: %s", ini.c_str() );
		CHECK( Get( e.game / "Binaries/Win64/steam_settings/steam_appid.txt" ) == "480\n", "appid" );
		std::string ifs = Get( e.game / "Binaries/Win64/steam_settings/steam_interfaces.txt" );
		CHECK( ifs.find( "SteamUser021" ) != std::string::npos && ifs.find( "SteamNetworkingSockets012" ) != std::string::npos, "interfaces generated from the ORIGINAL dll" );
		CHECK( Get( e.game / "steam_settings/custom_broadcasts.txt" ) == "10.77.0.2\n10.77.0.255\n", "only valid peers written" );
		CHECK( GetState( e.game ) == State::Installed, "state installed" );
		auto r2 = Install( q ); CHECK( r2.ok, "second install: %s", r2.error.c_str() );
		CHECK( Get( e.game / "Binaries/Win64/steam_api64.dll.gamelink-orig" ) == kOrig64, "backup still the ORIGINAL after re-install (not the emulator)" );
		auto rr = Restore( e.game ); CHECK( rr.ok, "restore: %s", rr.error.c_str() );
		CHECK( Snapshot( e.game ) == before, "game folder is byte-identical to before install (no leftovers)" );
		CHECK( GetState( e.game ) == State::NotInstalled, "state" );
		CHECK( Restore( e.game ).ok, "restore twice is fine" );
	}

	printf( "AppID from Steam appmanifest\n" );
	{
		Env e = NewEnv( false ); fs::path lib = e.root / "lib"; fs::path g = lib / "steamapps/common/MyGame"; fs::create_directories( g.parent_path() );
		fs::rename( e.game, g ); Put( lib / "steamapps/appmanifest_1234.acf", "\"AppState\"\n{\n\t\"appid\"\t\t\"1234\"\n\t\"installdir\"\t\t\"MyGame\"\n}\n" );
		Put( lib / "steamapps/appmanifest_9.acf", "\"AppState\"\n{\n\t\"appid\"\t\t\"9\"\n\t\"installdir\"\t\t\"Other\"\n}\n" );
		auto s = Scan( g ); CHECK( s.appId && *s.appId == 1234, "appid from manifest" );
	}

	printf( "game update / Steam file verification\n" );
	{
		Env e = NewEnv(); auto q = Req( e ); Install( q ); std::string v2 = MakePe( true, kIfaces + "ORIGINAL64-v2" );
		Put( e.game / "Binaries/Win64/steam_api64.dll", v2 );  // the game updated the dll
		CHECK( GetState( e.game ) == State::GameUpdated, "detects update" );
		auto r = Restore( e.game ); CHECK( r.ok, "restore after update" );
		CHECK( Get( e.game / "Binaries/Win64/steam_api64.dll" ) == v2, "restore must NOT clobber the game's newer dll" );
		CHECK( !fs::exists( e.game / "Binaries/Win64/steam_settings" ) && !fs::exists( e.game / ".gamelink" ) && !fs::exists( e.game / "Binaries/Win64/steam_api64.dll.gamelink-orig" ), "our files cleaned up" );
		// install, update, then install again: new original becomes the backup
		Env e2 = NewEnv(); auto q2 = Req( e2 ); Install( q2 ); Put( e2.game / "Binaries/Win64/steam_api64.dll", v2 );
		auto r2 = Install( q2 ); CHECK( r2.ok, "reinstall after update: %s", r2.error.c_str() );
		CHECK( Get( e2.game / "Binaries/Win64/steam_api64.dll.gamelink-orig" ) == v2, "new original backed up" );
		CHECK( Get( e2.game / "Binaries/Win64/steam_api64.dll" ) == MakePe( true, "GBE-FAKE-X64" ), "re-swapped" );
		Restore( e2.game ); CHECK( Get( e2.game / "Binaries/Win64/steam_api64.dll" ) == v2, "restores the NEW original" );
		// Steam 'verify integrity' puts the original back
		Env e3 = NewEnv(); auto q3 = Req( e3 ); Install( q3 ); Put( e3.game / "Binaries/Win64/steam_api64.dll", kOrig64 );
		CHECK( GetState( e3.game ) == State::GameUpdated, "verify-restored original seen as changed" );
		auto r3 = Install( q3 ); CHECK( r3.ok, "reinstall after verify: %s", r3.error.c_str() ); CHECK( GetState( e3.game ) == State::Installed, "installed again" );
		Restore( e3.game ); CHECK( Get( e3.game / "Binaries/Win64/steam_api64.dll" ) == kOrig64, "original back" );
	}

	printf( "refusals leave the game untouched\n" );
	{
		Env e = NewEnv(); fs::create_directories( e.game / "EasyAntiCheat" ); Snap b = Snapshot( e.game ); auto r = Install( Req( e ) );
		CHECK( !r.ok && r.error.find( "anti-cheat" ) != std::string::npos, "anti-cheat refused: %s", r.error.c_str() ); CHECK( Snapshot( e.game ) == b, "unchanged" );
		Env e2 = NewEnv(); Put( e2.gbe / "x64/steam_api64.dll", MakePe( false, "WRONG" ) ); Snap b2 = Snapshot( e2.game ); auto r2 = Install( Req( e2 ) );
		CHECK( !r2.ok && r2.error.find( "architecture" ) != std::string::npos, "wrong-arch bundle refused: %s", r2.error.c_str() ); CHECK( Snapshot( e2.game ) == b2, "unchanged" );
		Env e3 = NewEnv(); Put( e3.game / "Binaries/Win64/steam_settings/configs.user.ini", "[user::general]\naccount_name=Someone\n" ); Snap b3 = Snapshot( e3.game ); auto r3 = Install( Req( e3 ) );
		CHECK( !r3.ok, "foreign steam_settings refused" ); CHECK( Snapshot( e3.game ) == b3, "unchanged" );
		Env e4 = NewEnv(); Put( e4.game / "steam_api.dll", MakePe( false, "...gbe_fork build..." ) ); Snap b4 = Snapshot( e4.game ); auto r4 = Install( Req( e4 ) );
		CHECK( !r4.ok, "pre-existing emulator dll refused" ); CHECK( Snapshot( e4.game ) == b4, "unchanged" );
		Env e5 = NewEnv(); fs::remove( e5.game / "steam_api.dll" ); fs::remove( e5.game / "Binaries/Win64/steam_api64.dll" ); auto r5 = Install( Req( e5 ) ); CHECK( !r5.ok, "no steam_api dll" );
		Env e6 = NewEnv(); Put( e6.game / "steam_api.dll", MakePe( true, "x64 data in a 32-bit name" ) ); Snap b6 = Snapshot( e6.game ); auto r6 = Install( Req( e6 ) );
		CHECK( !r6.ok && Snapshot( e6.game ) == b6, "dll name/arch mismatch refused" );
	}

	printf( "crash recovery at every step\n" );
	for ( std::string fp : { "after-journal", "after-backup:Binaries/Win64/steam_api64.dll", "after-swap:Binaries/Win64/steam_api64.dll", "after-backup:steam_api.dll", "after-swap:steam_api.dll", "after-journal-settings", "after-settings" } ) {
		Env e = NewEnv(); Snap b = Snapshot( e.game ); auto q = Req( e ); q.failpoint = [&]( const std::string &s ) { return s == fp; };
		auto r = Install( q ); CHECK( !r.ok, "simulated crash at %s", fp.c_str() ); CHECK( GetState( e.game ) == State::Interrupted, "interrupted state at %s", fp.c_str() );
		auto rc = Recover( e.game ); CHECK( rc.ok, "recover at %s: %s", fp.c_str(), rc.error.c_str() ); CHECK( Snapshot( e.game ) == b, "folder identical after recovery from %s", fp.c_str() );
		// and a fresh Install after a crash recovers by itself
		auto q2 = Req( e ); q2.failpoint = [&]( const std::string &s ) { return s == fp; }; Install( q2 ); auto r3 = Install( Req( e ) ); CHECK( r3.ok && GetState( e.game ) == State::Installed, "install after crash at %s: %s", fp.c_str(), r3.error.c_str() );
		Restore( e.game ); CHECK( Snapshot( e.game ) == b, "restore after crash+install identical (%s)", fp.c_str() );
	}

	printf( "tampered record cannot escape the game folder\n" );
	{
		Env e = NewEnv(); Install( Req( e ) ); fs::path outside = e.root / "outside.txt"; Put( outside, "keep me" );
		std::string m = Get( e.game / ".gamelink/compat.json" ); size_t p = m.find( "\"created\":[" ); m.insert( p + 11, "\"../outside.txt\"," );
		Put( e.game / ".gamelink/compat.json", m ); Restore( e.game ); CHECK( fs::exists( outside ) && Get( outside ) == "keep me", "outside file untouched" );
		Env e2 = NewEnv(); Install( Req( e2 ) ); Put( e2.root / "victim.dll", "victim" ); std::string m2 = Get( e2.game / ".gamelink/compat.json" );
		size_t q = m2.find( "\"rel\":\"" ); m2.replace( q, 7 + std::string( "Binaries/Win64/steam_api64.dll" ).size(), "\"rel\":\"../victim.dll" ); Put( e2.game / ".gamelink/compat.json", m2 );
		auto r = Restore( e2.game ); CHECK( !r.ok, "tampered file path rejected" ); CHECK( Get( e2.root / "victim.dll" ) == "victim", "victim untouched" );
	}

	printf( "names and ids\n" );
	{
		Env e = NewEnv(); auto q = Req( e ); q.playerName = "Bob\n[evil]\r\nx=1"; Install( q );
		std::string ini = Get( e.game / "Binaries/Win64/steam_settings/configs.user.ini" ); CHECK( ini.find( "\n[evil]" ) == std::string::npos, "no INI injection: %s", ini.c_str() );
		CHECK( SanitizeName( "" ) == "Player" && SanitizeName( std::string( 100, 'x' ) ).size() == 31, "name rules" );
		std::string id = SteamId64FromPublicKey( std::string( 64, 'b' ) ); CHECK( id.size() == 17 && std::stoull( id ) > 76561197960265728ull && std::stoull( id ) < 76561197960265728ull + 4294967296ull, "steamid64 in the individual-account range %s", id.c_str() );
		CHECK( SteamId64FromPublicKey( std::string( 64, 'b' ) ) == id && SteamId64FromPublicKey( std::string( 64, 'c' ) ) != id, "deterministic, distinct" );
	}
	if ( const char *real = getenv( "GBE_DIR" ) ) { // optional: the REAL bundled GBE release files (regular/x64, regular/x86)
		printf( "real GBE binaries (%s)\n", real );
		Env e = NewEnv(); e.gbe = real; Snap b = Snapshot( e.game ); auto q = Req( e ); auto r = Install( q ); CHECK( r.ok, "install with real GBE: %s", r.error.c_str() );
		CHECK( PeArch( e.game / "Binaries/Win64/steam_api64.dll" ) == Arch::X64 && PeArch( e.game / "steam_api.dll" ) == Arch::X86, "real dlls have the right arch" );
		CHECK( gl::Sha256Hex( Get( e.game / "steam_api.dll" ) ) == gl::Sha256Hex( Get( e.gbe / "x86/steam_api.dll" ) ), "installed bytes == bundled" );
		CHECK( Restore( e.game ).ok && Snapshot( e.game ) == b, "restore exact with real binaries" );
	}

	// ======================= adopt mode: a game that already runs Goldberg (Unity layout like the real Plugins.zip) =======================
	printf( "INI editing\n" );
	{
		std::string a = "[main::general]\r\nx=1\r\n[user::general]\r\n# account_name=commented\r\nAccount_Name = old\r\nlanguage=german\r\n";
		std::string b = IniSet( a, "USER::general", "account_name", "New" );
		CHECK( b == "[main::general]\r\nx=1\r\n[user::general]\r\n# account_name=commented\r\nAccount_Name =New\r\nlanguage=german\r\n", "replaces the real key (any case), keeps comments and CRLF: [%s]", b.c_str() );
		std::string c = IniSet( a, "user::general", "account_steamid", "123" ); CHECK( c == "[main::general]\r\nx=1\r\n[user::general]\r\n# account_name=commented\r\nAccount_Name = old\r\nlanguage=german\r\naccount_steamid=123\r\n", "a missing key is added inside its section" );
		std::string d = IniSet( "[main::general]\nx=1\n", "user::general", "account_name", "N" ); CHECK( d == "[main::general]\nx=1\n\n[user::general]\naccount_name=N\n", "a missing section is appended" );
		CHECK( IniSet( "", "user::general", "k", "v" ) == "[user::general]\nk=v\n", "empty file" ); CHECK( IniGet( a, "user::general", "account_name" ) == std::optional<std::string>( "old" ) && !IniGet( a, "user::general", "nokey" ) && !IniGet( a, "other", "account_name" ), "IniGet" );
		CHECK( IniSet( a, "user::general", "account_name", "a\r\nb=c" ).find( "Account_Name =ab=c" ) != std::string::npos, "a value can never inject a new line" );
	}
	const std::string kGbeTail = std::string( "gbe_fork GSE Saves Goldberg\0", 28 ) + kIfaces;
	const std::string kUserIni = "[user::general]\r\naccount_name=hei1mao\r\naccount_steamid=76561197960265735", kAppIni = "[app::cloud_save::general]\r\ncreate_default_dir=1\r\n";
	auto NewUnity = [&]() { Env e; e.root = Tmp(); e.game = e.root / "UnityGame"; e.gbe = e.root / "gbe";
		Put( e.game / "Game.exe", "exe" ); Put( e.game / "Game_Data/Plugins/x86_64/steam_api64.dll", MakePe( true, kGbeTail ) ); Put( e.game / "Game_Data/Plugins/x86_64/steam_appid.txt", "3029750" ); Put( e.game / "Game_Data/Plugins/x86_64/lib_burst_generated.dll", "burst" );
		Put( e.game / "Game_Data/Plugins/x86_64/Steam_Settings/configs.user.ini", kUserIni ); Put( e.game / "Game_Data/Plugins/x86_64/Steam_Settings/configs.app.ini", kAppIni );
		Put( e.game / "Game_Data/Plugins/x86_64/UserData/7/3029750/save1.dat", "SAVEDATA" ); return e; };
	auto Cfg = []( const Env &e ) { return e.game / "Game_Data/Plugins/x86_64/Steam_Settings"; };
	const std::string myId = SteamId64FromPublicKey( std::string( 64, 'a' ) ); const unsigned long long myAcct = std::stoull( myId ) - 76561197960265728ull;
	printf( "adopt: structure recognition\n" );
	{
		Env e = NewUnity(); auto sc = Scan( e.game );
		CHECK( sc.steamApiDlls.size() == 1 && sc.layout == "unity" && sc.alreadyEmulated && sc.adoptable && sc.blockers.empty(), "unity layout, existing Goldberg, adoptable (layout '%s')", sc.layout.c_str() );
		CHECK( sc.appId && *sc.appId == 3029750 && sc.targets.size() == 1 && sc.targets[0].gbe && !sc.targets[0].foreign && sc.targets[0].arch == Arch::X64 && sc.targets[0].settingsExists && sc.targets[0].settingsDir.filename() == "Steam_Settings", "target: x64 GBE, appid from the DLL folder, settings folder keeps its own letter case" );
		auto sp = Scan( e.game / "Game_Data/Plugins" ); CHECK( sp.steamApiDlls.size() == 1 && sp.adoptable, "pointing at the Plugins folder itself works too" );
		Env p = NewEnv(); auto sw = Scan( p.game ); CHECK( !sw.alreadyEmulated && !sw.adoptable && sw.targets.size() == 2 && !sw.targets[0].gbe, "an ordinary Steam game is a normal swap, not an adopt" );
	}
	printf( "adopt: automatic configuration\n" );
	{
		Env e = NewUnity(); auto q = Req( e ); q.gbeDir.clear(); q.appId = std::nullopt; Snap before = Snapshot( e.game ); std::string dll0 = Get( e.game / "Game_Data/Plugins/x86_64/steam_api64.dll" ), app0 = Get( Cfg( e ) / "configs.app.ini" );
		auto r = Install( q ); CHECK( r.ok && r.mode == "adopt", "adopt without the bundled GBE files: %s", r.error.c_str() );
		CHECK( Get( e.game / "Game_Data/Plugins/x86_64/steam_api64.dll" ) == dll0, "the game's DLL is never touched" ); CHECK( Get( Cfg( e ) / "configs.app.ini" ) == app0, "other settings files are never touched" );
		std::string ini = Get( Cfg( e ) / "configs.user.ini" );
		CHECK( IniGet( ini, "user::general", "account_name" ) == std::optional<std::string>( "Alice" ) && IniGet( ini, "user::general", "account_steamid" ) == std::optional<std::string>( myId ), "name and Steam ID are now the GameLink player's: [%s]", ini.c_str() );
		CHECK( ini.find( "\r\n" ) != std::string::npos && ini.find( "language=english" ) != std::string::npos, "line endings kept, language added" );
		std::string bc = Get( Cfg( e ) / "custom_broadcasts.txt" ); CHECK( bc == "10.77.0.2\n10.77.0.255\n", "virtual LAN peers written, invalid host dropped: [%s]", bc.c_str() );
		CHECK( !fs::exists( Cfg( e ) / "steam_appid.txt" ), "no second AppID file when the DLL folder already has one" ); CHECK( !fs::exists( e.game / "Game_Data/Plugins/x86_64/steam_settings" ) || fs::equivalent( e.game / "Game_Data/Plugins/x86_64/steam_settings", Cfg( e ) ), "no duplicate settings folder next to the real one" );
		CHECK( Get( e.game / "Game_Data/Plugins/x86_64/UserData" / std::to_string( myAcct ) / "3029750/save1.dat" ) == "SAVEDATA" && Get( e.game / "Game_Data/Plugins/x86_64/UserData/7/3029750/save1.dat" ) == "SAVEDATA", "saves of the old Steam account were copied to the new account, the original kept" );
		CHECK( GetState( e.game ) == State::Installed, "state: installed" );
		Snap after = Snapshot( e.game ); auto r2 = Install( q ); CHECK( r2.ok && Snapshot( e.game ) == after, "running it again changes nothing (idempotent)" ); bool said = false; for ( auto &a : r2.actions ) if ( a.find( "nothing to change" ) != std::string::npos ) said = true; CHECK( said, "...and says so" );
		q.playerName = "Bob"; auto r3 = Install( q ); CHECK( r3.ok && IniGet( Get( Cfg( e ) / "configs.user.ini" ), "user::general", "account_name" ) == std::optional<std::string>( "Bob" ), "a changed player name is applied" );
		auto rs = Restore( e.game ); CHECK( rs.ok, "restore: %s", rs.error.c_str() ); std::error_code ec; fs::remove_all( e.game / "Game_Data/Plugins/x86_64/UserData" / std::to_string( myAcct ), ec );
		CHECK( Snapshot( e.game ) == before, "restore gives back the exact original files (the copied saves are the only addition and they were removed here)" );
	}
	printf( "adopt: a user's own files are merged, never replaced\n" );
	{
		Env e = NewUnity(); Put( Cfg( e ) / "custom_broadcasts.txt", "# my peers\r\n192.168.1.5\r\n10.77.0.2\r\n" ); Put( Cfg( e ) / "configs.user.ini", "[main::general]\nx=1\n" ); Snap before = Snapshot( e.game ); auto q = Req( e );
		CHECK( Install( q ).ok, "install" ); std::string bc = Get( Cfg( e ) / "custom_broadcasts.txt" ); CHECK( bc == "# my peers\r\n192.168.1.5\r\n10.77.0.2\r\n10.77.0.255\n", "existing lines kept, missing peer appended once: [%s]", bc.c_str() );
		std::string ini = Get( Cfg( e ) / "configs.user.ini" ); CHECK( ini.find( "[main::general]\nx=1\n" ) == 0 && IniGet( ini, "user::general", "account_name" ) == std::optional<std::string>( "Alice" ), "a settings file without the user section keeps its content" );
		CHECK( Restore( e.game ).ok, "restore" ); std::error_code ec; fs::remove_all( e.game / "Game_Data/Plugins/x86_64/UserData" / std::to_string( myAcct ), ec ); CHECK( Snapshot( e.game ) == before, "restore: byte-exact" );
	}
	{
		Env e = NewUnity(); Put( e.game / "Game_Data/Plugins/x86_64/steam_appid.txt", "3029750" ); fs::remove( e.game / "Game_Data/Plugins/x86_64/steam_appid.txt" ); Put( Cfg( e ) / "configs.user.ini", kUserIni ); auto q = Req( e ); q.appId = 3029750; CHECK( Install( q ).ok && Get( Cfg( e ) / "steam_appid.txt" ) == "3029750\n", "AppID file written only when none exists" ); CHECK( Restore( e.game ).ok && !fs::exists( Cfg( e ) / "steam_appid.txt" ), "...and removed again" );
	}
	{
		Env e = NewUnity(); Put( e.game / "Game_Data/Plugins/x86_64/UserData" / std::to_string( myAcct ) / "3029750/mine.dat", "ALREADY" ); auto q = Req( e ); CHECK( Install( q ).ok && !fs::exists( e.game / "Game_Data/Plugins/x86_64/UserData" / std::to_string( myAcct ) / "3029750/save1.dat" ), "saves are never copied over an existing folder of the new account" );
	}
	{
		Env e = NewUnity(); for ( int i = 0; i < 5001; i++ ) Put( e.game / "Game_Data/Plugins/x86_64/UserData/7/3029750" / ( "f" + std::to_string( i ) ), "x" ); auto q = Req( e ); auto r = Install( q ); bool said = false; for ( auto &a : r.actions ) if ( a.find( "were not copied" ) != std::string::npos ) said = true;
		CHECK( r.ok && said && !fs::exists( e.game / "Game_Data/Plugins/x86_64/UserData" / std::to_string( myAcct ) ), "a huge save folder is not copied (limit), and the user is told" );
	}
	printf( "adopt: crash safety\n" );
	for ( int n = 1; n <= 14; n++ ) {
		Env e = NewUnity(); Snap before = Snapshot( e.game ); auto q = Req( e ); int calls = 0; bool hit = false; q.failpoint = [&]( const std::string & ) { if ( ++calls == n ) { hit = true; return true; } return false; };
		auto r = Install( q ); if ( !hit ) { CHECK( r.ok, "step %d beyond the last failpoint: install completes", n ); break; }
		CHECK( !r.ok && GetState( e.game ) == State::Interrupted, "crash at step %d is recorded as interrupted", n ); auto rc = Recover( e.game ); CHECK( rc.ok && Snapshot( e.game ) == before, "crash at step %d: Recover restores every file exactly", n );
		auto r2 = Install( Req( e ) ); CHECK( r2.ok && GetState( e.game ) == State::Installed, "a fresh install after the crash works (step %d)", n );
	}
	printf( "adopt: what must still be refused\n" );
	{
		Env e = NewUnity(); Put( e.game / "Game_Data/Plugins/x86_64/steam_api64.dll", MakePe( true, "SmartSteamEmu steam_emu.ini" ) ); Snap before = Snapshot( e.game ); auto sc = Scan( e.game ); auto r = Install( Req( e ) );
		CHECK( sc.alreadyEmulated && !sc.adoptable && sc.targets[0].foreign && !r.ok && Snapshot( e.game ) == before, "another emulator family is never touched" );
	}
	{
		Env e = NewUnity(); Put( e.game / "Game_Data/Plugins/x86_64/steam_api64.dll", kOrig64 ); Snap before = Snapshot( e.game ); auto r = Install( Req( e ) ); CHECK( !Scan( e.game ).adoptable && !r.ok && Snapshot( e.game ) == before, "a genuine Valve DLL next to a foreign steam_settings is not adopted" );
	}
	{
		Env e = NewUnity(); Put( e.game / "other/steam_api.dll", kOrig86 ); Snap before = Snapshot( e.game ); auto r = Install( Req( e ) ); CHECK( !Scan( e.game ).adoptable && !r.ok && Snapshot( e.game ) == before, "mixed (one Goldberg DLL, one original) is not adopted" );
	}
	{
		Env e = NewUnity(); Put( e.game / "EasyAntiCheat/EasyAntiCheat.sys", "x" ); Snap before = Snapshot( e.game ); auto r = Install( Req( e ) ); CHECK( !Scan( e.game ).adoptable && !r.ok && Snapshot( e.game ) == before, "anti-cheat still blocks everything" );
	}
	{
		Env e = NewUnity(); auto q = Req( e ); CHECK( Install( q ).ok, "install" ); Put( Cfg( e ) / "configs.user.ini", "[user::general]\naccount_name=edited by the user\n" ); CHECK( GetState( e.game ) == State::GameUpdated, "a settings file changed behind GameLink's back is noticed" );
		CHECK( Install( q ).ok && IniGet( Get( Cfg( e ) / "configs.user.ini" ), "user::general", "account_name" ) == std::optional<std::string>( "Alice" ), "installing again re-applies the player's name" ); CHECK( Restore( e.game ).ok && Get( Cfg( e ) / "configs.user.ini" ).find( "edited by the user" ) != std::string::npos, "restore then returns the user's latest version of the file, not an older one" );
	}

	for ( auto &d : fs::directory_iterator( fs::temp_directory_path() ) ) if ( d.path().filename().string().rfind( "gl_compat_", 0 ) == 0 ) { std::error_code ec; fs::remove_all( d.path(), ec ); }
	printf( "%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

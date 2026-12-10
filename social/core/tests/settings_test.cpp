#include "../settings_schema.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
using namespace gl; using namespace gl::social::core;
static int g_pass = 0, g_fail = 0;
#define CHECK(x, ...) do { if( x ) ++g_pass; else { ++g_fail; std::printf( "FAIL %s:%d  %s\n", __FILE__, __LINE__, #x ); } } while( 0 )
static Json P( const std::string &t ) { Json j; bool ok = ParseJson( t, j ); if( !ok ) std::printf( "BAD TEST JSON: %s\n", t.c_str() ); return j; }
static double N( const Json &j, const char *p, double d = -999 ) { auto *v = JsonAt( j, p ); return v && v->type == Json::Num ? v->n : d; }
int main() {
	namespace fs = std::filesystem; const std::string dir = ( fs::temp_directory_path() / "gl_settings_test" ).string(); fs::remove_all( dir ); fs::create_directories( dir );
	// ---- migration
	{ Json j = P( R"({"name":"Ann","shareRes":3,"saved":["x"]})" ); SettingsReport r; CHECK( MigrateSettings( j, r ) ); CHECK( N( j, "version" ) == kSettingsVersion ); CHECK( N( j, "shareMaxRes" ) == 3, "v1 file: max resolution becomes the user's old resolution" ); CHECK( JsonAt( j, "saved" ) != nullptr, "unknown data survives" );
	  SettingsReport r2; CHECK( MigrateSettings( j, r2 ) && r2.fixed.empty(), "idempotent" ); }
	{ Json j = P( R"({"version":2,"shareRes":3,"shareMaxRes":1})" ); SettingsReport r; CHECK( MigrateSettings( j, r ) && N( j, "shareMaxRes" ) == 1, "an explicit value is never overwritten" ); }
	{ Json j = P( R"({"version":99,"x":1})" ); SettingsReport r; CHECK( !MigrateSettings( j, r ) && !r.error.empty(), "newer file refused" ); CHECK( N( j, "version" ) == 99 && N( j, "x" ) == 1, "and left untouched" ); }
	{ Json j = P( R"({"version":"two"})" ); SettingsReport r; CHECK( !MigrateSettings( j, r ) ); Json k = P( R"({"version":0})" ); SettingsReport r2; CHECK( !MigrateSettings( k, r2 ) ); Json a = P( "[1]" ); SettingsReport r3; CHECK( !MigrateSettings( a, r3 ) ); }
	{ Json j; SettingsReport r; CHECK( MigrateSettings( j, r ) && j.type == Json::Obj && N( j, "version" ) == kSettingsVersion, "empty file" ); }
	// ---- normalize
	{ Json j = P( R"({"cacheLimitMB":5,"shareFps":500,"shareRes":"hd","shareCursor":3,"name":")" + std::string( 100, 'a' ) + R"(","overlay":{"gaming":{"opacity":9,"scale":0.1,"x":5,"enabled":true},"voice":{"y":7}},"peerVolume":{"a":50}})" ); SettingsReport r; NormalizeSettings( j, r );
	  CHECK( N( j, "cacheLimitMB" ) == 100 && N( j, "shareFps" ) == 60, "clamped" ); CHECK( JsonAt( j, "shareRes" ) == nullptr && JsonAt( j, "shareCursor" ) == nullptr, "wrong type dropped" ); CHECK( JsonAt( j, "name" )->s.size() == 64, "long string cut" );
	  CHECK( N( j, "overlay.gaming.opacity" ) == 1.0 && N( j, "overlay.gaming.scale" ) == 0.7, "fractional clamp" ); CHECK( JsonAt( j, "overlay.gaming.x" ) == nullptr, "lone x dropped" ); CHECK( JsonAt( j, "overlay.voice.y" ) == nullptr, "lone y dropped" ); CHECK( JsonAt( j, "overlay.gaming.enabled" ) != nullptr && JsonAt( j, "peerVolume" ) != nullptr, "valid + unknown kept" ); CHECK( r.fixed.size() >= 7 ); }
	{ Json j = P( R"({"cacheLimitMB":1e999,"shareFps":NaN})" ); (void)j; }   // not valid JSON for our parser: nothing to normalize
	{ Json j = P( R"({"shareFps":30.4,"cacheLimitMB":2048.0})" ); SettingsReport r; NormalizeSettings( j, r ); CHECK( N( j, "shareFps" ) == 30 && r.fixed.size() == 1, "fraction rounds; 2048.0 is already fine" ); }
	// ---- reset
	{ Json j = P( R"({"version":2,"name":"Ann","mic":"m","shareFps":10,"cacheLimitMB":500,"autoImages":false,"saved":["a"],"peerVolume":{"k":10},"overlay":{"gaming":{"enabled":true,"opacity":0.5,"x":1,"y":2},"voice":{"enabled":true}}})" );
	  CHECK( ResetSection( j, "share" ) && JsonAt( j, "shareFps" ) == nullptr && JsonAt( j, "cacheLimitMB" ) != nullptr, "per-section" ); CHECK( !ResetSection( j, "nope" ), "unknown section" );
	  CHECK( ResetSection( j, "overlay" ) && JsonAt( j, "overlay" ) == nullptr, "overlay reset removes the whole block" ); ResetAllSettings( j );
	  CHECK( JsonAt( j, "name" ) == nullptr && JsonAt( j, "mic" ) == nullptr && JsonAt( j, "cacheLimitMB" ) == nullptr && JsonAt( j, "autoImages" ) == nullptr, "reset all" ); CHECK( JsonAt( j, "saved" ) != nullptr && JsonAt( j, "peerVolume" ) != nullptr && N( j, "version" ) == 2, "saved files, per-person volumes and version stay" ); }
	// ---- WIP13 keys: microphone enhancement, reconnect preference, notifications
	{ for ( const char *k : { "audioNs", "audioAec", "audioAgc", "audioLowCpu", "notifications" } ) { const SettingDef *d = nullptr; for ( auto &x : SettingsSchema() ) if ( std::string( x.path ) == k ) d = &x; CHECK( d != nullptr && d->type == SType::Bool && d->def == 0 && d->portable, "new bool key defaults to OFF and is portable" ); }
	  { const SettingDef *dn = nullptr; for ( auto &x : SettingsSchema() ) if ( std::string( x.path ) == "notificationsDnd" ) dn = &x; CHECK( dn != nullptr && dn->type == SType::Bool && dn->def == 1 && dn->portable, "respect Do Not Disturb defaults to ON" ); }
	  const SettingDef *rc = nullptr; for ( auto &x : SettingsSchema() ) if ( std::string( x.path ) == "callReconnectSec" ) rc = &x; CHECK( rc != nullptr && rc->type == SType::Int && rc->def == 30 && rc->min == 0 && rc->max == 300, "reconnect: default 30 s, range 0..300" );
	  Json j = P( R"({"version":2,"callReconnectSec":999,"audioNs":true,"audioAec":3,"audioAgc":false,"audioLowCpu":true,"notifications":"yes"})" ); SettingsReport r; NormalizeSettings( j, r );
	  CHECK( N( j, "callReconnectSec" ) == 300, "reconnect clamped to 300" ); CHECK( JsonAt( j, "audioAec" ) == nullptr && JsonAt( j, "notifications" ) == nullptr, "wrong-type bools dropped" ); CHECK( JsonAt( j, "audioNs" ) != nullptr && JsonAt( j, "audioLowCpu" ) != nullptr, "valid bools kept" );
	  Json k = P( R"({"version":2,"callReconnectSec":-5})" ); SettingsReport r2; NormalizeSettings( k, r2 ); CHECK( N( k, "callReconnectSec" ) == 0, "reconnect: negative becomes 0 (= do not retry)" );
	  Json v = P( R"({"version":2,"mic":"m","audioNs":true,"audioAgc":true,"callReconnectSec":60,"notifications":true,"name":"Ann"})" ); CHECK( ResetSection( v, "voice" ), "voice section resets" );
	  CHECK( JsonAt( v, "mic" ) == nullptr && JsonAt( v, "audioNs" ) == nullptr && JsonAt( v, "audioAgc" ) == nullptr && JsonAt( v, "callReconnectSec" ) == nullptr, "resetting voice clears the enhancement and reconnect keys" ); CHECK( JsonAt( v, "name" ) != nullptr && JsonAt( v, "notifications" ) != nullptr, "and nothing outside the section" ); }
	// ---- export / import
	std::string exported;
	{ Json j = P( R"({"version":2,"name":"Ann","pfp":"C:\\Users\\a.png","downloadDir":"D:\\dl","mic":"id1","shareFps":45,"shareSource":"win:3","cacheLimitMB":4096,"overlay":{"gaming":{"enabled":true,"opacity":0.8,"x":10,"y":20,"screen":"DISPLAY1","hotkey":{"key":121}}},"saved":["z"]})" ); exported = ExportPreferences( j );
	  Json e = P( exported ); CHECK( e.str( "format" ) == "gamelink-prefs" && N( e, "version" ) == kSettingsVersion ); CHECK( JsonAt( e, "prefs.shareFps" ) && JsonAt( e, "prefs.overlay.gaming.hotkey" ) && JsonAt( e, "prefs.overlay.gaming.opacity" ) );
	  CHECK( exported.find( "pfp" ) == std::string::npos && exported.find( "downloadDir" ) == std::string::npos && exported.find( "mic" ) == std::string::npos && exported.find( "shareSource" ) == std::string::npos && exported.find( "DISPLAY1" ) == std::string::npos && exported.find( "saved" ) == std::string::npos, "no paths, devices, window position or saved list leave the PC" ); CHECK( JsonAt( e, "prefs.overlay.gaming.x" ) == nullptr );
	  Json sh = P( ExportPreferences( j, { "share" } ) ); CHECK( JsonAt( sh, "prefs.shareFps" ) && !JsonAt( sh, "prefs.name" ) && !JsonAt( sh, "prefs.cacheLimitMB" ), "section filter" ); }
	{ Json dst = P( R"({"version":2,"mic":"mine","shareFps":10,"saved":["keep"]})" ); SettingsReport r; CHECK( ImportPreferences( dst, exported, r ), "round trip" ); CHECK( N( dst, "shareFps" ) == 45 && N( dst, "cacheLimitMB" ) == 4096 && JsonAt( dst, "mic" )->s == "mine" && JsonAt( dst, "saved" ), "applied, local-only data intact" ); CHECK( JsonAt( dst, "overlay.gaming.hotkey" ) != nullptr ); }
	{ Json dst = P( R"({"shareFps":10})" ); SettingsReport r; std::string bad = R"({"format":"gamelink-prefs","version":2,"prefs":{"shareFps":45,"cacheLimitMB":1,"pfp":"C:\\evil.exe","zzz":1,"mic":"x"}})"; CHECK( !ImportPreferences( dst, bad, r ), "out-of-range value: all-or-nothing" ); CHECK( N( dst, "shareFps" ) == 10, "destination unchanged" ); CHECK( r.rejected.size() == 1 && r.rejected[0] == "cacheLimitMB" ); CHECK( r.ignored.size() == 3, "non-portable + unknown keys reported as ignored" );
	  Json d2 = P( R"({"shareFps":10})" ); SettingsReport r2; CHECK( ImportPreferences( d2, R"({"format":"gamelink-prefs","version":2,"prefs":{"pfp":"C:\\evil.exe","mic":"x","zzz":1,"shareFps":50}})", r2 ) && JsonAt( d2, "pfp" ) == nullptr && JsonAt( d2, "mic" ) == nullptr && N( d2, "shareFps" ) == 50 && r2.ignored.size() == 3, "a file can never plant a path or device id" ); }
	for ( const char *t : { "", "not json", "[]", R"({"format":"other","version":2,"prefs":{}})", R"({"format":"gamelink-prefs","prefs":{}})", R"({"format":"gamelink-prefs","version":9,"prefs":{}})", R"({"format":"gamelink-prefs","version":2})", R"({"format":"gamelink-prefs","version":2,"prefs":{"shareFps":"fast"}})", R"({"format":"gamelink-prefs","version":2,"prefs":{"shareFps":30.5}})" } ) { Json d = P( R"({"shareFps":10})" ); SettingsReport r; CHECK( !ImportPreferences( d, t, r ) && N( d, "shareFps" ) == 10, "malformed / wrong-type import refused" ); }
	{ Json d; SettingsReport r; CHECK( !ImportPreferences( d, std::string( 300 * 1024, ' ' ), r ), "size cap" ); }
	// ---- serialize
	{ Json j = P( R"({"b":[1,2.5,"x\"y\n"],"a":{"t":true,"n":null}})" ); std::string s = SerializeSettings( j ); CHECK( s == "{\"a\":{\"n\":null,\"t\":true},\"b\":[1,2.5,\"x\\\"y\\u000a\"]}\n", "sorted, escaped" ); Json back; CHECK( ParseJson( s, back ) && SerializeSettings( back ) == s, "stable round trip" ); }
	// ---- files
	{ const std::string f = dir + "/settings.json"; Json j; SettingsReport r; CHECK( LoadSettingsFile( f, j, r ) && j.o.empty(), "first run: no file is not an error" );
	  Json a = P( R"({"version":2,"name":"one"})" ); std::string err; CHECK( SaveSettingsFile( f, a, err ), "save" ); CHECK( !fs::exists( f + ".tmp" ), "no temp file left" ); CHECK( !fs::exists( f + ".bak" ), "first save has nothing to back up" );
	  Json b = P( R"({"version":2,"name":"two"})" ); CHECK( SaveSettingsFile( f, b, err ) && fs::exists( f + ".bak" ) ); Json l; SettingsReport r2; CHECK( LoadSettingsFile( f, l, r2 ) && JsonAt( l, "name" )->s == "two" && r2.fixed.empty() );
	  { std::ofstream o( f, std::ios::trunc ); o << "{\"version\":2,\"na"; }   // a torn write
	  Json c; SettingsReport r3; CHECK( LoadSettingsFile( f, c, r3 ) && JsonAt( c, "name" )->s == "one" && r3.fixed.size() == 1, "corrupt main file: previous version restored from .bak, and reported" );
	  fs::remove( f + ".bak" ); Json d; SettingsReport r4; CHECK( !LoadSettingsFile( f, d, r4 ) && d.o.empty() && !r4.error.empty(), "corrupt and no backup: reported, defaults apply" );
	  std::string e2; CHECK( !SaveSettingsFile( dir + "/nodir/x/settings.json", a, e2 ) && !e2.empty(), "unwritable path reported" ); }
	fs::remove_all( dir );
	// WIP12e: the transfers section
	{ Json j = P( R"({"version":2,"bwTotalKBps":99999999,"maxDownloads":0,"bwPerFileKBps":500,"cacheLimitMB":500})" ); SettingsReport r; NormalizeSettings( j, r ); CHECK( N( j, "bwTotalKBps" ) == 1000000 && N( j, "maxDownloads" ) == 1 && N( j, "bwPerFileKBps" ) == 500, "transfer limits are clamped" );
	  CHECK( ResetSection( j, "transfers" ) && JsonAt( j, "bwTotalKBps" ) == nullptr && JsonAt( j, "maxDownloads" ) == nullptr && JsonAt( j, "bwPerFileKBps" ) == nullptr && JsonAt( j, "cacheLimitMB" ) != nullptr, "reset of the transfers section only" ); }
	{ Json src = P( R"({"version":2,"bwTotalKBps":800,"maxDownloads":2})" ); std::string ex = ExportPreferences( src ); Json dst = P( R"({"version":2})" ); SettingsReport r; CHECK( ImportPreferences( dst, ex, r ) && N( dst, "bwTotalKBps" ) == 800 && N( dst, "maxDownloads" ) == 2, "transfer limits are portable preferences" );
	  Json bad = P( R"({"version":2})" ); SettingsReport r2; CHECK( !ImportPreferences( bad, R"({"format":"gamelink-prefs","version":2,"prefs":{"maxDownloads":99}})", r2 ), "an out-of-range limit is rejected on import" ); }
	std::printf( "settings_test: %d passed, %d failed\n", g_pass, g_fail ); return g_fail ? 1 : 0;
}

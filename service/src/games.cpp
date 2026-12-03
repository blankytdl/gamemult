#include <gl/games.h>
#include <gl/compat.h>
#include <gl/identity.h>
#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>

namespace gl::games {
namespace {
std::string Lower( std::string s ) { for ( auto &c : s ) c = (char)tolower( (unsigned char)c ); return s; }
std::string Slurp( const fs::path &p ) { std::ifstream f( p, std::ios::binary ); std::stringstream ss; ss << f.rdbuf(); return f ? ss.str() : ""; }
std::vector<std::string> Words( const std::string &s ) {
	std::vector<std::string> w; std::string cur;
	for ( char ch : s ) { if ( isalnum( (unsigned char)ch ) ) cur += (char)tolower( (unsigned char)ch ); else if ( !cur.empty() ) { w.push_back( cur ); cur.clear(); } }
	if ( !cur.empty() ) w.push_back( cur );
	w.erase( std::remove_if( w.begin(), w.end(), []( const std::string &x ) { return x.size() < 2 || std::all_of( x.begin(), x.end(), []( char c ) { return isdigit( (unsigned char)c ); } ); } ), w.end() );   // "C&C" -> nothing, versions ("1.08") -> nothing
	static const std::set<std::string> skip = { "the", "of", "edition", "game", "year", "goty", "remastered", "definitive", "complete", "collection" };
	w.erase( std::remove_if( w.begin(), w.end(), [&]( const std::string &x ) { return skip.count( x ) > 0; } ), w.end() ); return w;
}
// value of a "key" "value" line in Valve KeyValues text
std::string Kv( const std::string &text, const std::string &key ) {
	std::string k = "\"" + key + "\""; size_t i = 0;
	while ( ( i = text.find( k, i ) ) != std::string::npos ) {
		size_t p = i + k.size(); while ( p < text.size() && ( text[p] == ' ' || text[p] == '\t' ) ) p++;
		if ( p < text.size() && text[p] == '"' ) { size_t e = text.find( '"', p + 1 ); if ( e != std::string::npos ) return text.substr( p + 1, e - p - 1 ); }
		i += k.size();
	}
	return "";
}
}

std::vector<std::string> ParseLibraryFolders( const std::string &vdf ) {
	std::vector<std::string> out; size_t i = 0; const std::string k = "\"path\"";
	while ( ( i = vdf.find( k, i ) ) != std::string::npos ) {
		size_t p = vdf.find( '"', i + k.size() ), e = p == std::string::npos ? p : vdf.find( '"', p + 1 );
		if ( e == std::string::npos ) break;
		std::string v; for ( size_t j = p + 1; j < e; j++ ) { if ( vdf[j] == '\\' && j + 1 < e && ( vdf[j + 1] == '\\' || vdf[j + 1] == '"' ) ) j++; v += vdf[j]; }
		if ( !v.empty() && std::find( out.begin(), out.end(), v ) == out.end() ) out.push_back( v );
		i = e + 1;
	}
	return out;
}

std::string MatchProfile( const std::string &title, const std::map<std::string, vlan::Profile> &profiles ) {
	auto tw = Words( title ); if ( tw.empty() ) return ""; std::string best; size_t bestLen = 0;
	for ( auto &kv : profiles ) {
		auto pw = Words( kv.second.title ); if ( pw.empty() ) continue;
		// the game title's words must all appear in the profile title, or the profile's in the game title (same order of magnitude)
		auto contains = []( const std::vector<std::string> &hay, const std::vector<std::string> &needle ) { return std::all_of( needle.begin(), needle.end(), [&]( const std::string &w ) { return std::find( hay.begin(), hay.end(), w ) != hay.end(); } ); };
		bool m = ( contains( pw, tw ) && tw.size() * 2 >= pw.size() ) || ( contains( tw, pw ) && pw.size() * 2 >= tw.size() );
		size_t score = ( pw.size() == tw.size() && contains( pw, tw ) ) ? 1000 : pw.size() + tw.size();   // identical word sets win outright
		if ( m && ( score > bestLen || ( score == bestLen && kv.first < best ) ) ) { best = kv.first; bestLen = score; }
	}
	return best;
}

namespace {
// Folders that never hold the game itself (installers, redistributables, our own bookkeeping).
bool SkipDirName( const std::string &n ) {
	static const char *skip[] = { "_commonredist", "commonredist", "redist", "redistributable", "redistributables", "directx", "dotnet", "vcredist", "__installer", "installer", "thirdparty", "crashreporter", "crashreportclient", ".gamelink", "steam_settings", "easyanticheat", "battleye" };
	for ( auto s : skip ) if ( n == s ) return true;
	return false;
}
// Executables that are not the game: uninstallers, redistributable installers, crash handlers, anti-cheat bootstrap.
bool BadExeName( const std::string &n ) {
	static const char *bad[] = { "unins", "setup", "crash", "redist", "vcredist", "dxsetup", "dxwebsetup", "launcherupdate", "report", "helper", "eac", "battleye", "prereq", "dotnet", "oalinst", "physx", "notification", "cefprocess", "vc_redist", "installer", "updater", "uninstall" };
	for ( auto b : bad ) if ( n.find( b ) != std::string::npos ) return true;
	return false;
}
}

// Finds the game's executables, best first. A game often keeps its real exe below the folder the player picked
// (bin/, Binaries/Win64/ ...), so this walks down a few levels. An exe that sits next to steam_api(64).dll is the one
// Goldberg has to serve, which makes it the strongest signal; a title match, a "shipping" build and a shallow location help too.
std::vector<std::string> FindExes( const fs::path &dir, const std::string &title, size_t maxN ) {
	std::error_code ec; auto tw = Words( title );
	struct Cand { fs::path path; int score; uintmax_t size; };
	std::vector<Cand> c; std::set<fs::path> apiDirs; size_t seen = 0;
	fs::recursive_directory_iterator it( dir, fs::directory_options::skip_permission_denied, ec ), end;
	for ( ; !ec && it != end; it.increment( ec ) ) {
		if ( ++seen > 30000 ) break;
		if ( it.depth() > 4 ) { it.disable_recursion_pending(); continue; }
		std::string name = Lower( it->path().filename().string() );
		if ( it->is_directory( ec ) ) { if ( SkipDirName( name ) ) it.disable_recursion_pending(); continue; }
		if ( !it->is_regular_file( ec ) ) continue;
		if ( name == "steam_api.dll" || name == "steam_api64.dll" ) { apiDirs.insert( it->path().parent_path() ); continue; }
		if ( Lower( it->path().extension().string() ) != ".exe" ) continue;
		std::string stem = Lower( it->path().stem().string() ); if ( BadExeName( stem ) ) continue;
		int score = 0; for ( auto &w : tw ) if ( stem.find( w ) != std::string::npos ) score += 2;
		if ( stem.find( "64" ) != std::string::npos ) score += 1;
		if ( stem.find( "shipping" ) != std::string::npos ) score += 1;
		if ( stem.find( "launcher" ) != std::string::npos ) score -= 1;
		score -= it.depth();
		c.push_back( { it->path(), score, it->file_size( ec ) } );
	}
	for ( auto &x : c ) if ( apiDirs.count( x.path.parent_path() ) ) x.score += 4;
	std::stable_sort( c.begin(), c.end(), []( const Cand &a, const Cand &b ) { if ( a.score != b.score ) return a.score > b.score; if ( a.size != b.size ) return a.size > b.size; return a.path < b.path; } );
	std::vector<std::string> out; for ( auto &x : c ) { if ( out.size() >= maxN ) break; out.push_back( x.path.string() ); }
	return out;
}
std::string GuessExe( const fs::path &dir, const std::string &title ) { auto v = FindExes( dir, title, 1 ); return v.empty() ? "" : v[0]; }

std::vector<GameEntry> Detect( const std::vector<std::string> &steamRoots, const std::vector<std::string> &looseDirs, const std::map<std::string, vlan::Profile> &profiles ) {
	std::vector<GameEntry> out; std::set<std::string> seen; std::error_code ec;
	auto add = [&]( const fs::path &dir, const std::string &title, uint32_t appId ) {
		fs::path canon = fs::weakly_canonical( dir, ec ); if ( ec ) canon = dir; std::string key = canon.string();
		if ( !fs::is_directory( canon, ec ) || !seen.insert( key ).second ) return;
		auto sc = compat::Scan( canon ); GameEntry g; g.dir = key; g.title = title.empty() ? canon.filename().string() : title; g.appId = appId ? appId : sc.appId.value_or( 0 );
		g.id = g.appId && appId ? "steam:" + std::to_string( g.appId ) : "dir:" + Sha256Hex( key ).substr( 0, 12 );
		g.blockers = sc.blockers; g.exe = GuessExe( canon, g.title ); g.profileId = MatchProfile( g.title, profiles ); g.emulated = compat::GetState( canon ) == compat::State::Installed;
		g.category = !sc.blockers.empty() ? "blocked" : ( !sc.steamApiDlls.empty() ? "steamworks" : "lan" ); out.push_back( g );
	};
	for ( auto &root : steamRoots ) {
		fs::path r( root ); fs::path apps = r / "steamapps"; if ( !fs::is_directory( apps, ec ) ) continue;
		std::set<std::string> viaManifest;
		for ( fs::directory_iterator it( apps, ec ), end; !ec && it != end; it.increment( ec ) ) {
			std::string n = it->path().filename().string(); if ( n.rfind( "appmanifest_", 0 ) != 0 || it->path().extension() != ".acf" ) continue;
			std::string acf = Slurp( it->path() ), inst = Kv( acf, "installdir" ), name = Kv( acf, "name" ), id = Kv( acf, "appid" );
			if ( inst.empty() || inst.find( ".." ) != std::string::npos || inst.find_first_of( "/\\" ) != std::string::npos ) continue;   // manifests are untrusted text
			viaManifest.insert( inst ); add( apps / "common" / inst, name, (uint32_t)strtoul( id.c_str(), nullptr, 10 ) );
		}
		for ( fs::directory_iterator it( apps / "common", ec ), end; !ec && it != end; it.increment( ec ) ) if ( it->is_directory( ec ) && !viaManifest.count( it->path().filename().string() ) ) add( it->path(), "", 0 );
	}
	for ( auto &d : looseDirs ) add( fs::path( d ), "", 0 );
	std::sort( out.begin(), out.end(), []( const GameEntry &a, const GameEntry &b ) { return Lower( a.title ) < Lower( b.title ); } );
	return out;
}
}

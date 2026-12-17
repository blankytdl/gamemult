#include <gl/compat.h>
#include <gl/compat_manage.h>
#include <gl/identity.h>
#include <gl/json.h>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>

namespace gl::compat {
namespace {
const char *kManifestDir = ".gamelink";
const char *kManifestName = "compat.json";
const char *kBackupSuffix = ".gamelink-orig";
const uintmax_t kMaxFile = 256u << 20;

std::string Lower( std::string s ) { for ( auto &c : s ) c = (char)tolower( (unsigned char)c ); return s; }

std::optional<std::string> ReadFile( const fs::path &p ) {
	std::error_code ec; auto sz = fs::file_size( p, ec ); if ( ec || sz > kMaxFile ) return std::nullopt;
	std::ifstream in( p, std::ios::binary ); if ( !in ) return std::nullopt;
	std::string s( (size_t)sz, '\0' ); in.read( s.data(), (std::streamsize)sz ); if ( (size_t)in.gcount() != sz ) return std::nullopt; return s;
}
// write to a temp file in the same directory, then rename over the target (atomic on the same volume)
bool WriteAtomic( const fs::path &p, const std::string &data ) {
	fs::path tmp = p; tmp += ".gl-tmp";
	{ std::ofstream out( tmp, std::ios::binary | std::ios::trunc ); if ( !out ) return false; out.write( data.data(), (std::streamsize)data.size() ); out.flush(); if ( !out ) { out.close(); std::error_code e; fs::remove( tmp, e ); return false; } }
	std::error_code ec; fs::rename( tmp, p, ec );
	if ( ec ) { fs::remove( tmp, ec ); return false; }
	return true;
}
std::string FileSha( const fs::path &p ) { auto c = ReadFile( p ); return c ? Sha256Hex( *c ) : ""; }

// Paths coming from a manifest are untrusted (a tampered file must not make us delete/overwrite elsewhere).
fs::path SafeJoin( const fs::path &root, const std::string &rel ) {
	fs::path r( rel );
	if ( rel.empty() || r.is_absolute() || r.has_root_name() ) return {};
	for ( auto &part : r ) if ( part == ".." ) return {};
	fs::path full = ( root / r ).lexically_normal(), nroot = root.lexically_normal();
	auto a = full.begin(), b = nroot.begin();
	for ( ; b != nroot.end(); ++a, ++b ) { if ( b->empty() ) break; if ( a == full.end() || *a != *b ) return {}; }
	return full;
}
std::string Rel( const fs::path &root, const fs::path &p ) { return fs::relative( p, root ).generic_string(); }

struct Entry { std::string rel, orig, installed, backup; };
struct Manifest {
	// mode: "" / "swap" = original DLL replaced by the bundled GBE; "adopt" = an existing GBE configured in place
	std::string status, gbe, mode; std::vector<Entry> files; std::vector<std::string> created, dirs;
};
fs::path ManifestPath( const fs::path &root ) { return root / kManifestDir / kManifestName; }

bool SaveManifest( const fs::path &root, const Manifest &m ) {
	std::error_code ec; fs::create_directories( root / kManifestDir, ec );
	std::ostringstream o; o << "{\"version\":1,\"status\":\"" << m.status << "\",\"mode\":\"" << JsonEscape( m.mode ) << "\",\"gbe\":\"" << JsonEscape( m.gbe ) << "\",\"files\":[";
	for ( size_t i = 0; i < m.files.size(); i++ ) { auto &f = m.files[i]; o << ( i ? "," : "" ) << "{\"rel\":\"" << JsonEscape( f.rel ) << "\",\"orig\":\"" << f.orig << "\",\"installed\":\"" << f.installed << "\",\"backup\":\"" << JsonEscape( f.backup ) << "\"}"; }
	o << "],\"created\":["; for ( size_t i = 0; i < m.created.size(); i++ ) o << ( i ? "," : "" ) << "\"" << JsonEscape( m.created[i] ) << "\"";
	o << "],\"dirs\":["; for ( size_t i = 0; i < m.dirs.size(); i++ ) o << ( i ? "," : "" ) << "\"" << JsonEscape( m.dirs[i] ) << "\"";
	o << "]}"; return WriteAtomic( ManifestPath( root ), o.str() );
}
bool LoadManifest( const fs::path &root, Manifest &m ) {
	auto txt = ReadFile( ManifestPath( root ) ); if ( !txt ) return false;
	Json j; if ( !ParseJson( *txt, j ) || j.type != Json::Obj || j.num( "version" ) != 1 ) return false;
	m = Manifest(); m.status = j.str( "status" ); m.gbe = j.str( "gbe" ); m.mode = j.str( "mode" );
	if ( auto *f = j.get( "files" ) ) for ( auto &e : f->a ) m.files.push_back( { e.str( "rel" ), e.str( "orig" ), e.str( "installed" ), e.str( "backup" ) } );
	if ( auto *c = j.get( "created" ) ) for ( auto &e : c->a ) m.created.push_back( e.s );
	if ( auto *d = j.get( "dirs" ) ) for ( auto &e : d->a ) m.dirs.push_back( e.s );
	return m.status == "installed" || m.status == "installing";
}
void Add( std::vector<std::string> &v, const std::string &s ) { if ( std::find( v.begin(), v.end(), s ) == v.end() ) v.push_back( s ); }

bool ContainsAny( const std::string &data, std::initializer_list<const char *> needles ) { for ( auto n : needles ) if ( data.find( n ) != std::string::npos ) return true; return false; }

std::optional<uint32_t> ParseAppIdFile( const fs::path &p ) {
	auto c = ReadFile( p ); if ( !c ) return std::nullopt; uint64_t v = 0; size_t n = 0;
	for ( char ch : *c ) { if ( ch >= '0' && ch <= '9' ) { v = v * 10 + ( ch - '0' ); if ( ++n > 10 || v > 0xFFFFFFFFull ) return std::nullopt; } else if ( n ) break; else if ( ch != ' ' && ch != '\r' && ch != '\n' && ch != '\t' && (unsigned char)ch != 0xEF && (unsigned char)ch != 0xBB && (unsigned char)ch != 0xBF ) return std::nullopt; }
	return n && v ? std::optional<uint32_t>( (uint32_t)v ) : std::nullopt;
}
// Steam library layout: <lib>/steamapps/common/<dir> with <lib>/steamapps/appmanifest_<id>.acf declaring "installdir".
std::optional<uint32_t> AppIdFromManifest( const fs::path &gameDir ) {
	fs::path common = gameDir.lexically_normal(); if ( common.filename().empty() ) common = common.parent_path();
	std::string dirName = common.filename().string(); fs::path steamapps = common.parent_path().parent_path();
	if ( Lower( common.parent_path().filename().string() ) != "common" ) return std::nullopt;
	std::error_code ec;
	for ( auto &e : fs::directory_iterator( steamapps, ec ) ) {
		std::string n = e.path().filename().string(); if ( n.rfind( "appmanifest_", 0 ) != 0 || e.path().extension() != ".acf" ) continue;
		auto t = ReadFile( e.path() ); if ( !t ) continue;
		auto val = [&]( const char *key ) -> std::string { size_t p = t->find( std::string( "\"" ) + key + "\"" ); if ( p == std::string::npos ) return ""; p = t->find( '"', p + strlen( key ) + 2 ); if ( p == std::string::npos ) return ""; size_t q = t->find( '"', p + 1 ); return q == std::string::npos ? "" : t->substr( p + 1, q - p - 1 ); };
		if ( val( "installdir" ) == dirName ) { std::string id = val( "appid" ); if ( !id.empty() && id.find_first_not_of( "0123456789" ) == std::string::npos && id.size() < 11 ) return (uint32_t)std::stoull( id ); }
	}
	return std::nullopt;
}

// Existing child of `dir` whose name equals `name` ignoring letter case (Windows is case-insensitive: Steam_Settings == steam_settings), else empty.
fs::path FindChildCI( const fs::path &dir, const std::string &name ) {
	std::error_code ec; std::string want = Lower( name );
	for ( auto &e : fs::directory_iterator( dir, ec ) ) if ( Lower( e.path().filename().string() ) == want ) return e.path();
	return {};
}
std::string Trim( const std::string &s ) { size_t a = s.find_first_not_of( " \t\r\n" ), b = s.find_last_not_of( " \t\r\n" ); return a == std::string::npos ? "" : s.substr( a, b - a + 1 ); }
std::vector<std::string> SplitLines( const std::string &s ) { std::vector<std::string> v; size_t i = 0; while ( i <= s.size() ) { size_t j = s.find( '\n', i ); if ( j == std::string::npos ) { if ( i < s.size() ) v.push_back( s.substr( i ) ); break; } v.push_back( s.substr( i, j - i ) ); i = j + 1; } for ( auto &l : v ) if ( !l.empty() && l.back() == '\r' ) l.pop_back(); return v; }
bool IsSectionLine( const std::string &t, std::string *name = nullptr ) { if ( t.size() < 2 || t.front() != '[' ) return false; size_t e = t.find( ']' ); if ( e == std::string::npos ) return false; if ( name ) *name = Lower( Trim( t.substr( 1, e - 1 ) ) ); return true; }
bool KeyMatches( const std::string &line, const std::string &key ) { std::string t = Trim( line ); if ( t.empty() || t[0] == '#' || t[0] == ';' ) return false; size_t eq = t.find( '=' ); return eq != std::string::npos && Lower( Trim( t.substr( 0, eq ) ) ) == Lower( key ); }
}  // namespace

Arch PeArch( const fs::path &file ) {
	std::ifstream in( file, std::ios::binary ); if ( !in ) return Arch::Unknown;
	unsigned char h[4096]; in.read( (char *)h, sizeof(h) ); size_t n = (size_t)in.gcount();
	if ( n < 0x40 || h[0] != 'M' || h[1] != 'Z' ) return Arch::Unknown;
	uint32_t pe = h[0x3c] | h[0x3d] << 8 | h[0x3e] << 16 | (uint32_t)h[0x3f] << 24;
	if ( pe + 6 > n || memcmp( h + pe, "PE\0\0", 4 ) ) return Arch::Unknown;
	uint16_t m = h[pe + 4] | h[pe + 5] << 8;
	return m == 0x8664 ? Arch::X64 : m == 0x014c ? Arch::X86 : Arch::Unknown;
}

std::string SanitizeName( const std::string &name ) {
	std::string o; for ( unsigned char c : name ) if ( c >= 0x20 && c != 0x7f ) o += (char)c;
	while ( !o.empty() && o.front() == ' ' ) o.erase( o.begin() ); while ( !o.empty() && o.back() == ' ' ) o.pop_back();
	if ( o.size() > 31 ) { o.resize( 31 ); while ( !o.empty() && ( (unsigned char)o.back() & 0xC0 ) == 0x80 ) o.pop_back(); if ( !o.empty() && (unsigned char)o.back() >= 0xC0 ) o.pop_back(); }
	return o.empty() ? "Player" : o;
}
std::optional<std::string> IniGet( const std::string &content, const std::string &section, const std::string &key ) {
	bool in = false; std::string want = Lower( section );
	for ( auto &l : SplitLines( content ) ) { std::string t = Trim( l ), nm; if ( IsSectionLine( t, &nm ) ) { in = nm == want; continue; } if ( in && KeyMatches( l, key ) ) return Trim( t.substr( t.find( '=' ) + 1 ) ); }
	return std::nullopt;
}
std::string IniSet( const std::string &content, const std::string &section, const std::string &key, const std::string &value ) {
	std::string eol = content.find( "\r\n" ) != std::string::npos ? "\r\n" : "\n"; std::string val; for ( char c : value ) if ( c != '\r' && c != '\n' ) val += c;
	auto lines = SplitLines( content ); std::string want = Lower( section ); long secStart = -1, secEnd = (long)lines.size(), lastUseful = -1;
	for ( size_t i = 0; i < lines.size(); i++ ) {
		std::string t = Trim( lines[i] ), nm;
		if ( IsSectionLine( t, &nm ) ) { if ( secStart >= 0 ) { secEnd = (long)i; break; } if ( nm == want ) { secStart = (long)i; lastUseful = (long)i; } continue; }
		if ( secStart >= 0 ) { if ( KeyMatches( lines[i], key ) ) { size_t eq = lines[i].find( '=' ); lines[i] = lines[i].substr( 0, eq + 1 ) + val; goto done; } if ( !t.empty() ) lastUseful = (long)i; }
	}
	if ( secStart >= 0 ) lines.insert( lines.begin() + ( lastUseful + 1 ), key + "=" + val );
	else { if ( !lines.empty() && !Trim( lines.back() ).empty() ) lines.push_back( "" ); lines.push_back( "[" + section + "]" ); lines.push_back( key + "=" + val ); }
	done:
	std::string out; for ( auto &l : lines ) out += l + eol; return out;
}
std::string SteamId64FromPublicKey( const std::string &publicHex ) {
	std::string h = Sha256Hex( publicHex ); uint32_t acct = (uint32_t)std::stoul( h.substr( 0, 8 ), nullptr, 16 ); if ( !acct ) acct = 1;
	return std::to_string( 76561197960265728ull + acct );
}

GameScan Scan( const fs::path &gameDir ) {
	GameScan s; s.root = gameDir; std::error_code ec;
	static const std::set<std::string> kBlockers = { "easyanticheat", "easyanticheat_eos_setup.exe", "easyanticheat_launcher.exe", "easyanticheat.sys", "beservice.exe", "beservice_x64.exe", "battleye", "beclient.dll", "beclient_x64.dll", "equ8", "xigncode", "x3.xem", "npggnt.des", "gameguard", "punkbuster", "pbsvc.exe", "nprotect", "vgc.exe", "vanguard" };
	fs::recursive_directory_iterator it( gameDir, fs::directory_options::skip_permission_denied, ec ), end;
	for ( ; !ec && it != end; it.increment( ec ) ) {
		if ( it.depth() > 6 ) { it.disable_recursion_pending(); continue; }
		std::string name = Lower( it->path().filename().string() );
		if ( name == kManifestDir ) { it.disable_recursion_pending(); continue; }
		if ( kBlockers.count( name ) ) Add( s.blockers, it->path().filename().string() );
		if ( it->is_regular_file( ec ) && ( name == "steam_api.dll" || name == "steam_api64.dll" ) ) s.steamApiDlls.push_back( fs::relative( it->path(), gameDir, ec ) );
	}
	std::sort( s.steamApiDlls.begin(), s.steamApiDlls.end() );
	if ( auto id = ParseAppIdFile( gameDir / "steam_appid.txt" ) ) s.appId = id;
	for ( auto &d : s.steamApiDlls ) if ( !s.appId ) s.appId = ParseAppIdFile( ( gameDir / d ).parent_path() / "steam_appid.txt" );
	if ( !s.appId ) s.appId = AppIdFromManifest( gameDir );
	if ( !s.appId ) s.notes.push_back( "AppID not found (no steam_appid.txt / appmanifest); some games need it" );
	Manifest m; bool ours = LoadManifest( gameDir, m );
	for ( auto &d : s.steamApiDlls ) {   // what is each DLL, and where does its settings folder live (any letter case)
		Target t; t.dll = d; t.arch = PeArch( gameDir / d ); auto c = ReadFile( gameDir / d );
		t.gbe = c && ContainsAny( *c, { "gbe_fork", "GSE Saves", "Goldberg" } ); t.foreign = c && !t.gbe && ContainsAny( *c, { "SmartSteamEmu", "steam_emu.ini", "ALI213" } );
		fs::path parent = ( gameDir / d ).parent_path(), sd = FindChildCI( parent, "steam_settings" ); t.settingsExists = !sd.empty() && fs::is_directory( sd, ec );
		t.settingsDir = fs::relative( t.settingsExists ? sd : parent / "steam_settings", gameDir, ec ); s.targets.push_back( t );
	}
	if ( !s.steamApiDlls.empty() ) {
		std::vector<std::string> parts; for ( auto &p : s.steamApiDlls.front() ) parts.push_back( Lower( p.string() ) ); bool unity = false;
		for ( size_t i = 0; i + 1 < parts.size(); i++ ) if ( parts[i].size() > 5 && parts[i].compare( parts[i].size() - 5, 5, "_data" ) == 0 && parts[i + 1] == "plugins" ) unity = true;
		s.layout = unity ? "unity" : parts.size() <= 2 ? "next to the game" : "nested";
		if ( unity ) s.notes.push_back( "Unity layout: " + s.steamApiDlls.front().parent_path().generic_string() );
	}
	if ( ours ) s.adoptable = m.mode == "adopt";
	else {
		bool allGbe = !s.targets.empty(), anyForeign = false;
		for ( auto &t : s.targets ) {
			if ( t.gbe ) { s.alreadyEmulated = true; s.notes.push_back( "a Goldberg (GBE) DLL is already installed: " + t.dll.generic_string() ); } else allGbe = false;
			if ( t.foreign ) { s.alreadyEmulated = true; anyForeign = true; s.notes.push_back( "another Steam emulator is installed: " + t.dll.generic_string() ); }
			if ( t.settingsExists ) { s.alreadyEmulated = true; s.notes.push_back( "existing settings folder next to " + t.dll.generic_string() ); }
		}
		s.adoptable = s.alreadyEmulated && allGbe && !anyForeign && s.blockers.empty();
	}
	return s;
}

State GetState( const fs::path &gameDir ) {
	Manifest m; if ( !LoadManifest( gameDir, m ) ) return State::NotInstalled;
	if ( m.status == "installing" ) return State::Interrupted;
	for ( auto &f : m.files ) { fs::path p = SafeJoin( gameDir, f.rel ); if ( p.empty() || FileSha( p ) != f.installed ) return State::GameUpdated; }
	return State::Installed;
}

Result Recover( const fs::path &gameDir ) {
	Result r; Manifest m; if ( !LoadManifest( gameDir, m ) ) { r.ok = true; return r; }
	if ( m.status != "installing" ) { r.ok = true; return r; }
	for ( auto &f : m.files ) {
		fs::path p = SafeJoin( gameDir, f.rel ), b = SafeJoin( gameDir, f.backup ); if ( p.empty() || b.empty() ) continue;
		std::error_code ec; if ( !fs::exists( b, ec ) ) continue;
		auto bc = ReadFile( b ); if ( !bc ) { r.error = "cannot read backup " + f.backup; return r; }
		if ( FileSha( p ) != Sha256Hex( *bc ) ) { if ( !WriteAtomic( p, *bc ) ) { r.error = "cannot restore " + f.rel; return r; } r.actions.push_back( "rolled back " + f.rel ); }
		fs::remove( b, ec );
	}
	for ( auto &c : m.created ) { fs::path p = SafeJoin( gameDir, c ); std::error_code ec; if ( !p.empty() ) fs::remove( p, ec ); }
	for ( auto it = m.dirs.rbegin(); it != m.dirs.rend(); ++it ) { fs::path p = SafeJoin( gameDir, *it ); std::error_code ec; if ( !p.empty() && fs::is_directory( p, ec ) && fs::is_empty( p, ec ) ) fs::remove( p, ec ); }
	std::error_code ec; fs::remove( ManifestPath( gameDir ), ec ); fs::remove( gameDir / kManifestDir, ec );
	r.ok = true; r.actions.push_back( "interrupted install rolled back" ); return r;
}

static std::string IniValue( const std::string &s ) { std::string o; for ( char c : s ) if ( c != '\r' && c != '\n' ) o += c; return o; }
static bool ValidPeer( const std::string &p ) { if ( p.empty() || p.size() > 253 ) return false; for ( char c : p ) if ( !( isalnum( (unsigned char)c ) || c == '.' || c == '-' || c == ':' ) ) return false; return true; }

// A game that already runs Goldberg: do NOT replace anything. Configure it in place for this player and this virtual LAN, and undo it exactly on Restore.
//  * configs.user.ini : account_name + account_steamid set to the GameLink player (every other line / comment / section kept)
//  * custom_broadcasts.txt : the virtual LAN's broadcast address and the host added (existing lines kept)
//  * steam_appid.txt : only when neither the DLL folder nor the settings folder has one
//  * saves: the cloud-save folder is named after the Steam account (UserData/<account>/<appid>), so the old account's saves are COPIED to the new account (the original is never touched)
static Result Adopt( const InstallRequest &q, const GameScan &sc, bool hadOld, const Manifest &old ) {
	Result r; r.mode = "adopt"; std::error_code ec; auto fail = [&]( const std::string &e ) { r.ok = false; r.error = e; return r; };
	if ( sc.targets.empty() ) return fail( "no steam_api.dll / steam_api64.dll found in the game folder" );
	std::optional<uint32_t> appId = q.appId ? q.appId : sc.appId;
	const std::string steamId = SteamId64FromPublicKey( q.playerPublicHex ), name = SanitizeName( q.playerName );
	Manifest m; m.status = "installing"; m.mode = "adopt"; m.gbe = hadOld ? old.gbe : "existing"; if ( hadOld ) { m.files = old.files; m.created = old.created; m.dirs = old.dirs; }
	struct Op { fs::path full; std::string rel, next, backupRel, curBytes; bool backup = false; };
	std::vector<Op> ops; std::vector<fs::path> newDirs; std::string perr;
	struct Move { fs::path userData; std::string oldId; };
	std::vector<Move> moves;
	auto plan = [&]( const fs::path &dir, const std::string &fileName, const std::function<std::string( const std::string &, bool )> &make ) {
		fs::path existing = FindChildCI( dir, fileName ), full = existing.empty() ? dir / fileName : existing; std::string rel = Rel( q.gameDir, full );
		bool exists = fs::is_regular_file( full, ec ); std::string cur; if ( exists ) { auto c = ReadFile( full ); if ( !c ) { perr = "cannot read " + rel; return; } cur = *c; }
		std::string next = make( cur, exists ); if ( exists && next == cur ) return;   // already configured: nothing to change
		bool inCreated = std::find( m.created.begin(), m.created.end(), rel ) != m.created.end(); Entry *oe = nullptr; for ( auto &e : m.files ) if ( e.rel == rel ) oe = &e;
		Op op; op.full = full; op.rel = rel; op.next = next;
		if ( !exists ) Add( m.created, rel );   // new file of ours
		else if ( inCreated ) {}                // our own file from an earlier run: just rewrite
		else if ( oe && Sha256Hex( cur ) == oe->installed ) oe->installed = Sha256Hex( next );   // our earlier edit of a package file: the first backup stays the original
		else { op.backup = true; op.curBytes = cur; op.backupRel = rel + kBackupSuffix;          // a file that belongs to the game package (or the user's own edit): back it up first
			if ( oe ) { oe->orig = Sha256Hex( cur ); oe->installed = Sha256Hex( next ); oe->backup = op.backupRel; } else m.files.push_back( { rel, Sha256Hex( cur ), Sha256Hex( next ), op.backupRel } ); }
		ops.push_back( std::move( op ) );
	};
	for ( auto &t : sc.targets ) {
		fs::path dllDir = ( q.gameDir / t.dll ).parent_path(), dir = q.gameDir / t.settingsDir;
		if ( !t.settingsExists ) { Add( m.dirs, Rel( q.gameDir, dir ) ); newDirs.push_back( dir ); }
		{ fs::path ex = FindChildCI( dir, "configs.user.ini" ); if ( !ex.empty() ) { auto c = ReadFile( ex ); if ( c ) if ( auto id = IniGet( *c, "user::general", "account_steamid" ) ) if ( *id != steamId ) { fs::path ud = FindChildCI( dllDir, "UserData" ); if ( !ud.empty() ) moves.push_back( { ud, *id } ); } } }
		plan( dir, "configs.user.ini", [&]( const std::string &cur, bool ) { std::string c = IniSet( IniSet( cur, "user::general", "account_name", name ), "user::general", "account_steamid", steamId ); if ( !IniGet( c, "user::general", "language" ) ) c = IniSet( c, "user::general", "language", "english" ); return c; } );
		std::vector<std::string> peers; for ( auto &a : q.broadcastPeers ) if ( ValidPeer( a ) ) peers.push_back( a );
		if ( !peers.empty() ) plan( dir, "custom_broadcasts.txt", [&]( const std::string &cur, bool ) { std::set<std::string> have; for ( auto &l : SplitLines( cur ) ) { std::string t2 = Trim( l ); if ( !t2.empty() && t2[0] != '#' ) have.insert( Lower( t2 ) ); } std::string out = cur; if ( !out.empty() && out.back() != '\n' ) out += "\n"; for ( auto &p : peers ) if ( !have.count( Lower( p ) ) ) out += p + "\n"; return out; } );
		if ( appId && FindChildCI( dllDir, "steam_appid.txt" ).empty() && FindChildCI( dir, "steam_appid.txt" ).empty() ) plan( dir, "steam_appid.txt", [&]( const std::string &, bool ) { return std::to_string( *appId ) + "\n"; } );
		if ( !perr.empty() ) return fail( perr );
	}
	auto step = [&]( const std::string &s ) { return q.failpoint && q.failpoint( s ); };
	if ( !ops.empty() ) {
		if ( !SaveManifest( q.gameDir, m ) ) return fail( "cannot write the compatibility journal" );   // plan journaled BEFORE the disk is touched
		if ( step( "after-journal" ) ) return fail( "simulated crash after-journal" );
		for ( auto &d : newDirs ) fs::create_directories( d, ec );
		for ( auto &op : ops ) {
			if ( op.backup ) { if ( !WriteAtomic( q.gameDir / op.backupRel, op.curBytes ) ) { Recover( q.gameDir ); return fail( "cannot write backup for " + op.rel ); } r.actions.push_back( "backed up " + op.rel ); }
			if ( step( "after-backup:" + op.rel ) ) return fail( "simulated crash after-backup" );
			if ( !WriteAtomic( op.full, op.next ) || FileSha( op.full ) != Sha256Hex( op.next ) ) { Recover( q.gameDir ); return fail( "cannot write " + op.rel + " (is the game running?)" ); }
			r.actions.push_back( ( Lower( op.rel ).find( "configs.user.ini" ) != std::string::npos ? "set Steam name and ID in " : "updated " ) + op.rel );
			if ( step( "after-write:" + op.rel ) ) return fail( "simulated crash after-write" );
		}
		m.status = "installed"; if ( !SaveManifest( q.gameDir, m ) ) return fail( "cannot finalize the compatibility record" );
	} else r.actions.push_back( "already configured for this player: nothing to change" );
	// saves follow the Steam account: copy (never move) the previous account's save folder to the new account's, once
	if ( appId ) for ( auto &mv : moves ) {
		if ( mv.oldId.empty() || mv.oldId.find_first_not_of( "0123456789" ) != std::string::npos || mv.oldId.size() > 19 ) continue;
		unsigned long long base = 76561197960265728ull, oid = std::stoull( mv.oldId ), nid = std::stoull( steamId ); if ( oid <= base || oid - base > 0xFFFFFFFFull ) continue;
		fs::path from = mv.userData / std::to_string( oid - base ) / std::to_string( *appId ), to = mv.userData / std::to_string( nid - base ) / std::to_string( *appId );
		if ( !fs::is_directory( from, ec ) || fs::exists( to, ec ) ) continue;
		uintmax_t total = 0; size_t files = 0; bool tooBig = false;
		for ( auto &e : fs::recursive_directory_iterator( from, ec ) ) if ( e.is_regular_file( ec ) ) { total += e.file_size( ec ); if ( ++files > 5000 || total > ( 200u << 20 ) ) { tooBig = true; break; } }
		if ( tooBig ) { r.actions.push_back( "saves of the previous Steam account were not copied (more than 5000 files / 200 MB): " + Rel( q.gameDir, from ) ); continue; }
		fs::create_directories( to.parent_path(), ec ); fs::copy( from, to, fs::copy_options::recursive, ec );
		if ( ec ) { fs::remove_all( to, ec ); r.actions.push_back( "could not copy the saves of the previous Steam account" ); } else r.actions.push_back( "copied saves from Steam account " + std::to_string( oid - base ) + " to " + std::to_string( nid - base ) + " (original kept): " + Rel( q.gameDir, to ) );
	}
	r.ok = true; return r;
}

Result Install( const InstallRequest &q ) {
	Result r; std::error_code ec; auto fail = [&]( const std::string &e ) { r.ok = false; r.error = e; return r; };
	if ( !fs::is_directory( q.gameDir, ec ) ) return fail( "game folder not found" );
	// Finish/rollback any interrupted earlier attempt first, so we always start from a known state.
	if ( GetState( q.gameDir ) == State::Interrupted ) { auto rr = Recover( q.gameDir ); if ( !rr.ok ) return fail( "could not recover earlier interrupted install: " + rr.error ); }
	GameScan sc = Scan( q.gameDir );
	if ( !sc.blockers.empty() ) { std::string b; for ( auto &x : sc.blockers ) b += ( b.empty() ? "" : ", " ) + x; return fail( "anti-cheat/protection detected (" + b + "); GameLink will not modify this game" ); }
	{ Manifest prev; if ( LoadManifest( q.gameDir, prev ) && prev.status == "installed" && prev.mode == "adopt" ) return Adopt( q, sc, true, prev ); }   // configured in place earlier: update that, never swap a DLL over it
	if ( sc.alreadyEmulated ) {
		if ( !sc.adoptable ) return fail( "this game uses a different Steam emulator or an unknown steam_settings; GameLink will not touch it" );
		return Adopt( q, sc, false, Manifest() );   // plain Goldberg already installed: configure it in place
	}
	if ( sc.steamApiDlls.empty() ) return fail( "no steam_api.dll / steam_api64.dll found in the game folder" );
	{   // the Goldberg build must have the DLL of each architecture THIS game uses (a user's own build may be x64-only or x86-only); an unknown architecture needs both, as before
		bool need64 = false, need86 = false, unknown = false; for ( auto &t : sc.targets ) { if ( t.arch == Arch::X64 ) need64 = true; else if ( t.arch == Arch::X86 ) need86 = true; else unknown = true; }
		if ( sc.targets.empty() || unknown ) need64 = need86 = true;
		if ( ( need64 && !fs::is_regular_file( q.gbeDir / "x64" / "steam_api64.dll", ec ) ) || ( need86 && !fs::is_regular_file( q.gbeDir / "x86" / "steam_api.dll", ec ) ) ) return fail( "bundled GBE files are missing" );
	}
	{ bool h64 = fs::is_regular_file( q.gbeDir / "x64" / "steam_api64.dll", ec ), h86 = fs::is_regular_file( q.gbeDir / "x86" / "steam_api.dll", ec );   // every file that is there must be the architecture its place promises
		if ( ( h64 && PeArch( q.gbeDir / "x64" / "steam_api64.dll" ) != Arch::X64 ) || ( h86 && PeArch( q.gbeDir / "x86" / "steam_api.dll" ) != Arch::X86 ) ) return fail( "bundled GBE files have the wrong architecture" ); }

	Manifest old; bool hadOld = LoadManifest( q.gameDir, old ) && old.status == "installed";
	struct Plan { fs::path rel; Arch arch; fs::path gbeFile; std::string origSha, instSha, backupRel, gbeBytes; bool needBackup = false; std::string origBytes; };
	std::vector<Plan> plans;
	for ( auto &rel : sc.steamApiDlls ) {
		Plan p; p.rel = rel; fs::path full = q.gameDir / rel; p.arch = PeArch( full );
		if ( p.arch == Arch::Unknown ) return fail( "not a valid Windows DLL: " + rel.generic_string() );
		bool is64 = Lower( rel.filename().string() ) == "steam_api64.dll";
		if ( ( is64 && p.arch != Arch::X64 ) || ( !is64 && p.arch != Arch::X86 ) ) return fail( "DLL name does not match its architecture: " + rel.generic_string() );
		p.gbeFile = q.gbeDir / ( p.arch == Arch::X64 ? "x64" : "x86" ) / ( p.arch == Arch::X64 ? "steam_api64.dll" : "steam_api.dll" );
		auto gb = ReadFile( p.gbeFile ); if ( !gb ) return fail( "cannot read bundled GBE file" ); p.gbeBytes = *gb; p.instSha = Sha256Hex( *gb );
		std::string cur = FileSha( full ); p.backupRel = rel.generic_string() + kBackupSuffix;
		const Entry *oe = nullptr; if ( hadOld ) for ( auto &e : old.files ) if ( e.rel == rel.generic_string() ) oe = &e;
		if ( oe && cur == oe->installed ) { // already ours: keep the existing backup as the original
			auto bc = ReadFile( SafeJoin( q.gameDir, p.backupRel ) ); if ( !bc ) return fail( "backup of the original is missing; cannot update safely" );
			p.needBackup = false; p.origBytes = *bc; p.origSha = Sha256Hex( *bc );
		} else { // a (possibly new/updated) original is on disk
			auto cb = ReadFile( full ); if ( !cb ) return fail( "cannot read " + rel.generic_string() );
			p.needBackup = true; p.origBytes = *cb; p.origSha = cur;
		}
		plans.push_back( std::move( p ) );
	}
	std::optional<uint32_t> appId = q.appId ? q.appId : sc.appId;

	Manifest m; m.status = "installing"; m.gbe = q.gbeVersion; if ( hadOld ) { m.created = old.created; m.dirs = old.dirs; }
	for ( auto &p : plans ) m.files.push_back( { p.rel.generic_string(), p.origSha, p.instSha, p.backupRel } );
	auto step = [&]( const std::string &s ) { return q.failpoint && q.failpoint( s ); };
	if ( !SaveManifest( q.gameDir, m ) ) return fail( "cannot write the compatibility journal" );
	if ( step( "after-journal" ) ) return fail( "simulated crash after-journal" );
	for ( auto &p : plans ) {
		fs::path full = q.gameDir / p.rel, backup = q.gameDir / p.backupRel;
		if ( p.needBackup ) { if ( !WriteAtomic( backup, p.origBytes ) ) return fail( "cannot write backup for " + p.rel.generic_string() ); r.actions.push_back( "backed up " + p.rel.generic_string() ); }
		if ( step( "after-backup:" + p.rel.generic_string() ) ) return fail( "simulated crash after-backup" );
		if ( !WriteAtomic( full, p.gbeBytes ) ) { Recover( q.gameDir ); return fail( "cannot replace " + p.rel.generic_string() + " (is the game running?)" ); }
		if ( FileSha( full ) != p.instSha ) { Recover( q.gameDir ); return fail( "verification failed for " + p.rel.generic_string() ); }
		r.actions.push_back( "installed GBE " + std::string( p.arch == Arch::X64 ? "x64" : "x86" ) + " over " + p.rel.generic_string() );
		if ( step( "after-swap:" + p.rel.generic_string() ) ) return fail( "simulated crash after-swap" );
	}
	// steam_settings next to each DLL (only files we create; never overwrite files we don't own).
	// Plan first, journal the plan, THEN touch the disk, so a crash can always be rolled back exactly.
	std::string steamId = SteamId64FromPublicKey( q.playerPublicHex );
	struct Pending { fs::path dir; std::string name, content; };
	std::vector<Pending> pend; std::vector<fs::path> newDirs;
	for ( auto &p : plans ) {
		fs::path dir = ( q.gameDir / p.rel ).parent_path() / "steam_settings"; std::string dirRel = Rel( q.gameDir, dir );
		bool exists = fs::exists( dir, ec ), ownedDir = std::find( m.dirs.begin(), m.dirs.end(), dirRel ) != m.dirs.end();
		if ( exists && !ownedDir ) { r.actions.push_back( "left foreign steam_settings untouched: " + dirRel ); continue; }
		if ( !exists ) { Add( m.dirs, dirRel ); newDirs.push_back( dir ); }
		auto add = [&]( const std::string &name, const std::string &content ) { pend.push_back( { dir, name, content } ); };
		add( "configs.user.ini", "[user::general]\naccount_name=" + IniValue( SanitizeName( q.playerName ) ) + "\naccount_steamid=" + steamId + "\nlanguage=english\n" );
		if ( appId ) add( "steam_appid.txt", std::to_string( *appId ) + "\n" );
		auto ifaces = FindSteamInterfaces( p.origBytes );
		if ( !ifaces.empty() ) { std::string t; for ( auto &i : ifaces ) t += i + "\n"; add( "steam_interfaces.txt", t ); }
		std::string peers; for ( auto &a : q.broadcastPeers ) if ( ValidPeer( a ) ) peers += a + "\n";
		if ( !peers.empty() ) add( "custom_broadcasts.txt", peers );
	}
	std::vector<Pending> toWrite;
	for ( auto &w : pend ) {
		fs::path f = w.dir / w.name; std::string rel = Rel( q.gameDir, f );
		bool ours = std::find( m.created.begin(), m.created.end(), rel ) != m.created.end();
		if ( fs::exists( f, ec ) && !ours ) { r.actions.push_back( "kept existing " + rel ); continue; }
		Add( m.created, rel ); toWrite.push_back( w );
	}
	if ( !SaveManifest( q.gameDir, m ) ) { Recover( q.gameDir ); return fail( "cannot update the compatibility journal" ); }
	if ( step( "after-journal-settings" ) ) return fail( "simulated crash after-journal-settings" );
	for ( auto &d : newDirs ) fs::create_directories( d, ec );
	for ( auto &w : toWrite ) { fs::path f = w.dir / w.name; if ( WriteAtomic( f, w.content ) ) r.actions.push_back( "wrote " + Rel( q.gameDir, f ) ); }
	if ( step( "after-settings" ) ) return fail( "simulated crash after-settings" );
	m.status = "installed"; if ( !SaveManifest( q.gameDir, m ) ) return fail( "cannot finalize the compatibility record" );
	if ( !appId ) r.actions.push_back( "note: AppID unknown; set one if the game does not start a session" );
	r.ok = true; return r;
}

Result Restore( const fs::path &gameDir ) {
	Result r; Manifest m;
	if ( !LoadManifest( gameDir, m ) ) { r.ok = true; r.actions.push_back( "nothing to restore" ); return r; }
	if ( m.status == "installing" ) return Recover( gameDir );
	std::error_code ec;
	for ( auto &f : m.files ) {
		fs::path p = SafeJoin( gameDir, f.rel ), b = SafeJoin( gameDir, f.backup );
		if ( p.empty() || b.empty() ) { r.error = "invalid path in compatibility record"; return r; }
		if ( FileSha( p ) == f.installed ) {
			auto bc = ReadFile( b ); if ( !bc ) { r.error = "backup missing for " + f.rel + "; refusing to leave the game without its original DLL silently"; return r; }
			if ( !WriteAtomic( p, *bc ) ) { r.error = "cannot restore " + f.rel + " (is the game running?)"; return r; }
			r.actions.push_back( "restored original " + f.rel );
		} else r.actions.push_back( "left " + f.rel + " as is (changed by a game update)" );
		fs::remove( b, ec );
	}
	for ( auto &c : m.created ) { fs::path p = SafeJoin( gameDir, c ); if ( !p.empty() ) fs::remove( p, ec ); }
	for ( auto it = m.dirs.rbegin(); it != m.dirs.rend(); ++it ) { fs::path p = SafeJoin( gameDir, *it ); if ( !p.empty() && fs::is_directory( p, ec ) && fs::is_empty( p, ec ) ) fs::remove( p, ec ); }
	fs::remove( ManifestPath( gameDir ), ec ); fs::remove( gameDir / kManifestDir, ec );
	r.ok = true; return r;
}

// ---- WIP13: verification and settings snapshots (they need the record format, which is private to this file) ----
VerifyReport VerifyInstall( const fs::path &gameDir ) {
	VerifyReport v; Manifest m; if ( !LoadManifest( gameDir, m ) || m.status != "installed" ) return v;
	v.installed = true; v.gbe = m.gbe; v.healthy = true; std::error_code ec;
	for ( auto &f : m.files ) {
		fs::path p = SafeJoin( gameDir, f.rel ), b = SafeJoin( gameDir, f.backup ); std::string st;
		if ( p.empty() || b.empty() ) st = "invalid-path";
		else if ( !fs::exists( p, ec ) ) st = "missing";
		else if ( FileSha( p ) != f.installed ) st = "replaced-by-game-update";
		else if ( !fs::exists( b, ec ) ) st = "backup-missing";
		else st = "ok";
		if ( st != "ok" ) v.healthy = false; v.files.push_back( { f.rel, st } );
	}
	for ( auto &c : m.created ) { fs::path p = SafeJoin( gameDir, c ); if ( p.empty() || !fs::exists( p, ec ) ) { v.missingSettings.push_back( c ); v.healthy = false; } }
	return v;
}
namespace {
fs::path BackupsDir( const fs::path &root ) { return root / kManifestDir / "backups"; }
bool ValidBackupId( const std::string &id ) { if ( id.empty() || id.size() > 40 ) return false; for ( char c : id ) if ( !( isalnum( (unsigned char)c ) || c == '-' || c == '_' ) ) return false; return true; }
}
Result CreateBackup( const fs::path &gameDir, std::string *idOut, int64_t nowMs, int keep ) {
	Result r; Manifest m; if ( !LoadManifest( gameDir, m ) || m.status != "installed" ) { r.error = "nothing installed to back up"; return r; }
	std::string id = std::to_string( nowMs ); fs::path dir = BackupsDir( gameDir ) / id; std::error_code ec;
	if ( fs::exists( dir, ec ) ) id += "-2", dir = BackupsDir( gameDir ) / id;
	fs::create_directories( dir / "files", ec ); if ( ec ) { r.error = "cannot create the backup folder"; return r; }
	std::ostringstream o; o << "{\"version\":1,\"at\":" << nowMs << ",\"files\":[";
	int n = 0;
	for ( auto &c : m.created ) {
		fs::path src = SafeJoin( gameDir, c ); if ( src.empty() ) continue; auto data = ReadFile( src ); if ( !data ) continue;
		fs::path dst = dir / "files" / fs::path( c ); fs::create_directories( dst.parent_path(), ec );
		if ( !WriteAtomic( dst, *data ) ) { fs::remove_all( dir, ec ); r.error = "cannot write the backup of " + c; return r; }
		o << ( n ? "," : "" ) << "{\"rel\":\"" << JsonEscape( c ) << "\",\"sha\":\"" << Sha256Hex( *data ) << "\"}"; ++n;
	}
	o << "]}"; if ( !WriteAtomic( dir / "backup.json", o.str() ) ) { fs::remove_all( dir, ec ); r.error = "cannot write the backup index"; return r; }
	r.actions.push_back( "backed up " + std::to_string( n ) + " settings file(s)" ); r.ok = true; if ( idOut ) *idOut = id;
	auto all = ListBackups( gameDir ); for ( size_t i = (size_t)std::max( 1, keep ); i < all.size(); ++i ) fs::remove_all( BackupsDir( gameDir ) / all[i].id, ec );   // newest first, drop the rest
	return r;
}
std::vector<BackupInfo> ListBackups( const fs::path &gameDir ) {
	std::vector<BackupInfo> v; std::error_code ec; fs::path root = BackupsDir( gameDir ); if ( !fs::is_directory( root, ec ) ) return v;
	for ( auto &e : fs::directory_iterator( root, ec ) ) {
		std::string id = e.path().filename().string(); if ( !ValidBackupId( id ) ) continue;
		auto txt = ReadFile( e.path() / "backup.json" ); if ( !txt ) continue; Json j; if ( !ParseJson( *txt, j ) || j.type != Json::Obj ) continue;
		BackupInfo b; b.id = id; b.createdMs = (int64_t)j.num( "at" ); if ( auto *f = j.get( "files" ) ) b.files = (int)f->a.size(); v.push_back( b );
	}
	std::sort( v.begin(), v.end(), []( const BackupInfo &a, const BackupInfo &b ) { return a.createdMs != b.createdMs ? a.createdMs > b.createdMs : a.id > b.id; } );
	return v;
}
Result RestoreBackup( const fs::path &gameDir, const std::string &id ) {
	Result r; if ( !ValidBackupId( id ) ) { r.error = "invalid backup id"; return r; }
	Manifest m; if ( !LoadManifest( gameDir, m ) || m.status != "installed" ) { r.error = "the game is not installed in GameLink compatibility mode"; return r; }
	fs::path dir = BackupsDir( gameDir ) / id; auto txt = ReadFile( dir / "backup.json" ); Json j;
	if ( !txt || !ParseJson( *txt, j ) || j.type != Json::Obj ) { r.error = "backup not found or damaged"; return r; }
	struct Item { fs::path src, dst; std::string data, rel; }; std::vector<Item> items;
	if ( auto *f = j.get( "files" ) ) for ( auto &e : f->a ) {   // verify everything first: a half-restored folder is worse than a refusal
		std::string rel = e.str( "rel" ), sha = e.str( "sha" ); fs::path dst = SafeJoin( gameDir, rel );
		if ( dst.empty() || std::find( m.created.begin(), m.created.end(), rel ) == m.created.end() ) { r.error = "the backup lists a file GameLink did not create: " + rel; return r; }
		fs::path src = dir / "files" / fs::path( rel ); auto data = ReadFile( src );
		if ( !data || Sha256Hex( *data ) != sha ) { r.error = "backup file damaged: " + rel; return r; }
		items.push_back( { src, dst, *data, rel } );
	}
	std::error_code ec;
	for ( auto &it : items ) { fs::create_directories( it.dst.parent_path(), ec ); if ( !WriteAtomic( it.dst, it.data ) ) { r.error = "cannot write " + it.rel; return r; } r.actions.push_back( "restored " + it.rel ); }
	r.ok = true; return r;
}
}

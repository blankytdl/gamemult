#include <gl/compat_manage.h>
#include <gl/json.h>
#include <algorithm>
#include <fstream>
#include <sstream>
namespace gl::compat {
namespace {
std::string ReadAll( const fs::path &p ) { std::ifstream in( p, std::ios::binary ); if ( !in ) return {}; std::ostringstream o; o << in.rdbuf(); return o.str(); }
bool WriteAtomicFile( const fs::path &p, const std::string &data ) {
	std::error_code ec; if ( p.has_parent_path() ) fs::create_directories( p.parent_path(), ec );
	fs::path tmp = p; tmp += ".gl-tmp";
	{ std::ofstream out( tmp, std::ios::binary | std::ios::trunc ); if ( !out ) return false; out.write( data.data(), (std::streamsize)data.size() ); out.flush(); if ( !out ) { out.close(); fs::remove( tmp, ec ); return false; } }
	fs::rename( tmp, p, ec ); if ( ec ) { fs::remove( tmp, ec ); return false; } return true;
}
void Add( PreflightReport &r, Severity s, const char *code, std::string msg ) { r.issues.push_back( { s, code, std::move( msg ) } ); if ( s == Severity::Block ) r.canInstall = false; }
const char *SevName( Severity s ) { return s == Severity::Block ? "block" : s == Severity::Warn ? "warn" : "info"; }
Severity SevFrom( const std::string &s ) { return s == "block" ? Severity::Block : s == "warn" ? Severity::Warn : Severity::Info; }
void IssuesJson( std::ostringstream &o, const std::vector<Issue> &v, bool redact ) {
	o << "["; for ( size_t i = 0; i < v.size(); ++i ) o << ( i ? "," : "" ) << "{\"sev\":\"" << SevName( v[i].sev ) << "\",\"code\":\"" << JsonEscape( v[i].code ) << "\",\"message\":\"" << JsonEscape( redact ? RedactPath( v[i].message ) : v[i].message ) << "\"}"; o << "]";
}
void ReadIssues( const Json *a, std::vector<Issue> &out ) { if ( !a ) return; for ( auto &e : a->a ) out.push_back( { SevFrom( e.str( "sev" ) ), e.str( "code" ), e.str( "message" ) } ); }
void ReportJson( std::ostringstream &o, const CompatReport &r, bool redact ) {
	o << "{\"title\":\"" << JsonEscape( r.title ) << "\",\"gameDir\":\"" << JsonEscape( redact ? RedactPath( r.gameDir ) : r.gameDir ) << "\",\"verdict\":\"" << JsonEscape( r.verdict ) << "\",\"gbe\":\"" << JsonEscape( r.gbe ) << "\",\"appId\":" << r.appId << ",\"at\":" << r.at << ",\"issues\":"; IssuesJson( o, r.issues, redact ); o << "}";
}
bool ReportRead( const Json &j, CompatReport &out ) {
	if ( j.type != Json::Obj ) return false; out = CompatReport(); out.title = j.str( "title" ); out.gameDir = j.str( "gameDir" ); out.verdict = j.str( "verdict" ); out.gbe = j.str( "gbe" ); out.appId = (uint32_t)j.num( "appId" ); out.at = (int64_t)j.num( "at" ); ReadIssues( j.get( "issues" ), out.issues ); return !out.gameDir.empty();
}
}

PreflightReport RunPreflight( const fs::path &gameDir, const fs::path &gbeDir ) {
	PreflightReport r; r.canInstall = true; std::error_code ec;
	if ( !fs::is_directory( gameDir, ec ) ) { Add( r, Severity::Block, "no-folder", "The game folder does not exist." ); return r; }
	r.scan = Scan( gameDir ); r.state = GetState( gameDir );
	for ( auto &b : r.scan.blockers ) Add( r, Severity::Block, "anti-cheat", "Protection detected (" + b + "): GameLink will not modify this game." );
	if ( r.scan.alreadyEmulated ) Add( r, Severity::Block, "other-emulator", "Another Steam emulator (or a steam_settings folder GameLink did not create) is already present." );
	if ( r.scan.steamApiDlls.empty() ) Add( r, Severity::Block, "no-steam-api", "No steam_api.dll / steam_api64.dll was found, so there is nothing to replace." );
	uint64_t dllBytes = 0;
	for ( auto &rel : r.scan.steamApiDlls ) {
		fs::path full = gameDir / rel; Arch a = PeArch( full ); auto sz = fs::file_size( full, ec ); if ( !ec ) dllBytes += sz;
		if ( a == Arch::Unknown ) { Add( r, Severity::Block, "unknown-arch", rel.generic_string() + ": cannot tell whether it is 32-bit or 64-bit." ); continue; }
		if ( !gbeDir.empty() ) { fs::path g = gbeDir / ( a == Arch::X64 ? "x64/steam_api64.dll" : "x86/steam_api.dll" ); if ( !fs::is_regular_file( g, ec ) ) Add( r, Severity::Block, "no-gbe", std::string( "The bundled " ) + ( a == Arch::X64 ? "64-bit" : "32-bit" ) + " compatibility DLL is missing (needed for " + rel.generic_string() + ")." ); }
		fs::path probe = full.parent_path() / ".gl-write-test"; { std::ofstream t( probe, std::ios::binary ); if ( !t ) Add( r, Severity::Block, "not-writable", "The folder of " + rel.generic_string() + " is not writable (is the game running, or installed in a protected location?)." ); }
		fs::remove( probe, ec );
	}
	r.neededBytes = dllBytes * 2 + ( 10u << 20 ); auto sp = fs::space( gameDir, ec ); if ( !ec ) { r.freeBytes = sp.available; if ( r.freeBytes < r.neededBytes ) Add( r, Severity::Block, "disk-space", "Not enough free disk space on the game's drive." ); }
	if ( r.state == State::Interrupted ) Add( r, Severity::Warn, "interrupted", "An earlier install was interrupted; it will be rolled back before anything else happens." );
	if ( r.state == State::GameUpdated ) Add( r, Severity::Warn, "game-updated", "The game was updated since the install; the compatibility DLL may have been replaced by the game." );
	if ( !r.scan.appId ) Add( r, Severity::Warn, "no-appid", "The game's Steam AppID could not be detected; sessions may not be found until one is set." );
	if ( r.canInstall ) Add( r, Severity::Info, "ready", "Preflight passed." );
	return r;
}

std::string RedactPath( const std::string &p ) {
	std::string s = p, low = p; for ( auto &c : low ) c = (char)tolower( (unsigned char)c );
	for ( const char *pre : { "c:\\users\\", "c:/users\\", "c:/users/", "/home/", "/users/" } ) {   // /Users covers macOS
		size_t k = low.find( pre ); if ( k == std::string::npos ) continue; size_t st = k + std::string( pre ).size(), e = st; while ( e < s.size() && s[e] != '\\' && s[e] != '/' ) ++e;
		s = s.substr( 0, k ) + "<home>" + s.substr( e ); low = s; for ( auto &c : low ) c = (char)tolower( (unsigned char)c );
	}
	return s;
}

CompatReport BuildReport( const std::string &title, const fs::path &gameDir, const fs::path &gbeDir, int64_t nowMs ) {
	CompatReport c; c.title = title; c.gameDir = gameDir.generic_string(); c.at = nowMs; PreflightReport p = RunPreflight( gameDir, gbeDir ); c.issues = p.issues; if ( p.scan.appId ) c.appId = *p.scan.appId;
	if ( p.state == State::Installed ) {
		VerifyReport v = VerifyInstall( gameDir ); c.gbe = v.gbe; c.verdict = v.healthy ? "installed" : "needs-attention";
		for ( auto &f : v.files ) if ( f.status != "ok" ) c.issues.push_back( { Severity::Warn, "verify-" + f.status, f.rel + ": " + f.status } );
		for ( auto &m : v.missingSettings ) c.issues.push_back( { Severity::Warn, "verify-missing-setting", m + ": missing" } );
	} else if ( p.state == State::GameUpdated || p.state == State::Interrupted ) c.verdict = "needs-attention";
	else c.verdict = p.canInstall ? "ready" : "blocked";
	return c;
}
std::string ReportToJson( const CompatReport &r, bool redact ) { std::ostringstream o; ReportJson( o, r, redact ); return o.str(); }
bool ReportFromJson( const std::string &json, CompatReport &out ) { Json j; return ParseJson( json, j ) && ReportRead( j, out ); }

bool CompatDb::Load() {
	rows_.clear(); std::error_code ec; if ( !fs::exists( file_, ec ) ) return true;
	Json j; std::string txt = ReadAll( file_ ); bool ok = ParseJson( txt, j ) && j.type == Json::Obj && j.num( "version" ) == 1;
	if ( ok ) { if ( auto *a = j.get( "games" ) ) for ( auto &e : a->a ) { CompatReport r; if ( ReportRead( e, r ) ) rows_[r.gameDir] = r; } return true; }
	fs::path bad = file_; bad += ".bad"; fs::remove( bad, ec ); fs::rename( file_, bad, ec ); return false;   // keep the damaged file for inspection, start clean
}
bool CompatDb::Save() const {
	std::ostringstream o; o << "{\"version\":1,\"games\":["; bool first = true; for ( auto &kv : rows_ ) { o << ( first ? "" : "," ); first = false; ReportJson( o, kv.second, false ); } o << "]}";
	return WriteAtomicFile( file_, o.str() );
}

bool OpLog::Append( const LogEntry &e ) {
	std::error_code ec; if ( file_.has_parent_path() ) fs::create_directories( file_.parent_path(), ec );
	std::ostringstream o; o << "{\"at\":" << e.at << ",\"op\":\"" << JsonEscape( e.op ) << "\",\"subject\":\"" << JsonEscape( e.subject ) << "\",\"ok\":" << ( e.ok ? "true" : "false" ) << ",\"detail\":\"" << JsonEscape( e.detail ) << "\"}\n"; std::string line = o.str();
	auto sz = fs::exists( file_, ec ) ? fs::file_size( file_, ec ) : 0; if ( !ec && sz + line.size() > max_ && sz > 0 ) { fs::path old = file_; old += ".1"; fs::remove( old, ec ); fs::rename( file_, old, ec ); }
	std::ofstream out( file_, std::ios::binary | std::ios::app ); if ( !out ) return false; out << line; out.flush(); return (bool)out;
}
std::vector<LogEntry> OpLog::Tail( size_t n ) const {
	std::vector<LogEntry> all; std::string txt = ReadAll( file_ ); std::istringstream in( txt ); std::string line;
	while ( std::getline( in, line ) ) { Json j; if ( line.empty() || !ParseJson( line, j ) || j.type != Json::Obj ) continue; LogEntry e; e.at = (int64_t)j.num( "at" ); e.op = j.str( "op" ); e.subject = j.str( "subject" ); e.detail = j.str( "detail" ); auto *ok = j.get( "ok" ); e.ok = !ok || ok->type != Json::Bool || ok->b; all.push_back( e ); }
	if ( all.size() > n ) all.erase( all.begin(), all.end() - (std::ptrdiff_t)n ); return all;
}
}

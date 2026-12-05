#include "settings_schema.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif
namespace gl::social::core {
namespace {
constexpr size_t kMaxImport = 256 * 1024;
const SettingDef kDefs[] = {
	// path                       section    type        def   min     max     portable
	{ "name",                    "profile", SType::Str,  0,    0,      64,     true  },   // Str: min/max = length limits (0 = may be empty)
	{ "pfp",                     "profile", SType::Str,  0,    0,      1024,   false },   // a file path of THIS PC
	{ "downloadDir",             "profile", SType::Str,  0,    0,      1024,   false },
	{ "mic",                     "voice",   SType::Str,  0,    0,      512,    false },   // device ids are machine specific
	{ "spk",                     "voice",   SType::Str,  0,    0,      512,    false },
	{ "audioNs",                 "voice",   SType::Bool, 0,    0,      1,      true  },   // optional microphone enhancement, all off by default
	{ "audioAec",                "voice",   SType::Bool, 0,    0,      1,      true  },
	{ "audioAgc",                "voice",   SType::Bool, 0,    0,      1,      true  },
	{ "audioLowCpu",             "voice",   SType::Bool, 0,    0,      1,      true  },
	{ "callReconnectSec",        "voice",   SType::Int,  30,   0,      300,    true  },   // 0 = do not retry; 1..4 are raised to 5 by the backend
	{ "shareRes",                "share",   SType::Int,  1,    0,      4,      true  },
	{ "shareFps",                "share",   SType::Int,  30,   5,      60,     true  },
	{ "shareMaxRes",             "share",   SType::Int,  2,    0,      4,      true  },
	{ "shareCursor",             "share",   SType::Bool, 1,    0,      1,      true  },
	{ "shareHideNotifs",         "share",   SType::Bool, 0,    0,      1,      true  },
	{ "shareSource",             "share",   SType::Str,  0,    0,      512,    false },
	{ "cacheLimitMB",            "cache",   SType::Int,  2048, 100,    200000, true  },
	{ "autoImages",              "chat",    SType::Bool, 1,    0,      1,      true  },
	{ "notifications",           "chat",    SType::Bool, 0,    0,      1,      true  },   // desktop notifications, off by default
	{ "notificationsDnd",        "chat",    SType::Bool, 1,    0,      1,      true  },   // stay quiet while Windows says "do not disturb" / a full-screen game is running
	{ "bwTotalKBps",             "transfers", SType::Int, 0,  0,      1000000, true },   // shared by file transfers and (charged first) voice / screen share; 0 = unlimited
	{ "bwPerFileKBps",           "transfers", SType::Int, 0,  0,      1000000, true },
	{ "maxDownloads",            "transfers", SType::Int, 3,  1,      10,     true  },
	{ "overlay.gaming.enabled",  "overlay", SType::Bool, 0,    0,      1,      true  },
	{ "overlay.gaming.hotkey",   "overlay", SType::Obj,  0,    0,      0,      true  },   // opaque; Shortcut::fromJson validates it on load
	{ "overlay.gaming.compact",  "overlay", SType::Bool, 0,    0,      1,      true  },
	{ "overlay.gaming.screen",   "overlay", SType::Str,  0,    0,      512,    false },
	{ "overlay.gaming.x",        "overlay", SType::Int,  0,    -32000, 32000,  false },
	{ "overlay.gaming.y",        "overlay", SType::Int,  0,    -32000, 32000,  false },
	{ "overlay.voice.enabled",   "overlay", SType::Bool, 0,    0,      1,      true  },
	{ "overlay.voice.hotkey",    "overlay", SType::Obj,  0,    0,      0,      true  },
	{ "overlay.voice.compact",   "overlay", SType::Bool, 0,    0,      1,      true  },
	{ "overlay.voice.screen",    "overlay", SType::Str,  0,    0,      512,    false },
	{ "overlay.voice.x",         "overlay", SType::Int,  0,    -32000, 32000,  false },
	{ "overlay.voice.y",         "overlay", SType::Int,  0,    -32000, 32000,  false },
};
// opacity (0.3..1.0) and scale (0.7..2.0) are fractional: they live in this second table of doubles, not in kDefs
struct FracDef { const char *path; double def, min, max; };
const FracDef kFrac[] = { { "overlay.gaming.opacity", 1.0, 0.3, 1.0 }, { "overlay.gaming.scale", 1.0, 0.7, 2.0 }, { "overlay.voice.opacity", 1.0, 0.3, 1.0 }, { "overlay.voice.scale", 1.0, 0.7, 2.0 } };
bool IsFrac( const std::string &p ) { for ( auto &f : kFrac ) if ( p == f.path ) return true; return false; }
std::string Section( const std::string &p ) { return p == "overlay" || p.rfind( "overlay.", 0 ) == 0 ? "overlay" : ""; }
std::vector<std::string> Split( const std::string &p ) { std::vector<std::string> v; std::string c; for ( char ch : p ) { if ( ch == '.' ) { v.push_back( c ); c.clear(); } else c += ch; } v.push_back( c ); return v; }
bool Erase( Json &root, const std::string &dotted ) {
	auto parts = Split( dotted ); Json *cur = &root;
	for ( size_t i = 0; i + 1 < parts.size(); ++i ) { if ( cur->type != Json::Obj ) return false; auto it = cur->o.find( parts[i] ); if ( it == cur->o.end() ) return false; cur = &it->second; }
	if ( cur->type != Json::Obj ) return false;
	return cur->o.erase( parts.back() ) > 0;
}
bool Valid( const SettingDef &d, const Json &v ) {
	switch ( d.type ) {
	case SType::Bool: return v.type == Json::Bool;
	case SType::Int: return v.type == Json::Num && std::isfinite( v.n ) && v.n == std::floor( v.n ) && v.n >= d.min && v.n <= d.max;
	case SType::Str: return v.type == Json::Str && v.s.size() >= (size_t)d.min && v.s.size() <= (size_t)d.max;
	case SType::Obj: return v.type == Json::Obj;
	}
	return false;
}
bool ValidFrac( const FracDef &d, const Json &v ) { return v.type == Json::Num && std::isfinite( v.n ) && v.n >= d.min && v.n <= d.max; }
void Put( Json &root, const std::string &dotted, const Json &v ) { Json *t = JsonAt( root, dotted, true ); if ( t ) *t = v; }
void Emit( const Json &j, std::string &o ) {
	switch ( j.type ) {
	case Json::Null: o += "null"; break;
	case Json::Bool: o += j.b ? "true" : "false"; break;
	case Json::Num: { char b[40]; if ( std::isfinite( j.n ) && j.n == std::floor( j.n ) && std::fabs( j.n ) < 1e15 ) std::snprintf( b, sizeof b, "%lld", (long long)j.n ); else if ( std::isfinite( j.n ) ) std::snprintf( b, sizeof b, "%.10g", j.n ); else std::snprintf( b, sizeof b, "0" ); o += b; break; }
	case Json::Str: o += '"'; o += JsonEscape( j.s ); o += '"'; break;
	case Json::Arr: o += '['; for ( size_t i = 0; i < j.a.size(); ++i ) { if ( i ) o += ','; Emit( j.a[i], o ); } o += ']'; break;
	case Json::Obj: { o += '{'; bool first = true; for ( auto &kv : j.o ) { if ( !first ) o += ','; first = false; o += '"'; o += JsonEscape( kv.first ); o += "\":"; Emit( kv.second, o ); } o += '}'; break; }
	}
}
}   // namespace

const std::vector<SettingDef> &SettingsSchema() {
	static const std::vector<SettingDef> v = [] { std::vector<SettingDef> r; for ( auto &d : kDefs ) { if ( IsFrac( d.path ) ) continue; r.push_back( d ); } return r; }();
	return v;
}
std::vector<std::string> SettingsSections() { return { "profile", "voice", "share", "cache", "transfers", "chat", "overlay" }; }

Json *JsonAt( Json &root, const std::string &dotted, bool create ) {
	Json *cur = &root;
	for ( auto &p : Split( dotted ) ) {
		if ( cur->type != Json::Obj ) { if ( !create || cur->type != Json::Null ) return nullptr; cur->type = Json::Obj; }
		auto it = cur->o.find( p ); if ( it == cur->o.end() ) { if ( !create ) return nullptr; it = cur->o.emplace( p, Json() ).first; }
		cur = &it->second;
	}
	return cur;
}
const Json *JsonAt( const Json &root, const std::string &dotted ) {
	const Json *cur = &root;
	for ( auto &p : Split( dotted ) ) { if ( cur->type != Json::Obj ) return nullptr; auto it = cur->o.find( p ); if ( it == cur->o.end() ) return nullptr; cur = &it->second; }
	return cur;
}

bool MigrateSettings( Json &root, SettingsReport &rep ) {
	if ( root.type == Json::Null ) root.type = Json::Obj;
	if ( root.type != Json::Obj ) { rep.error = "settings root is not an object"; return false; }
	int v = 1; if ( auto *p = root.get( "version" ) ) { if ( p->type != Json::Num || p->n < 1 || p->n != std::floor( p->n ) ) { rep.error = "invalid version"; return false; } v = (int)p->n; }
	if ( v > kSettingsVersion ) { rep.error = "settings were written by a newer GameLink (version " + std::to_string( v ) + ")"; return false; }
	if ( v < 2 ) {   // 1 -> 2: shareMaxRes becomes explicit (it used to default to the user's own resolution, so nothing changes for them)
		if ( !root.get( "shareMaxRes" ) ) if ( auto *r = root.get( "shareRes" ); r && r->type == Json::Num ) { root.o["shareMaxRes"] = *r; rep.fixed.push_back( "shareMaxRes" ); }
	}
	Json ver; ver.type = Json::Num; ver.n = kSettingsVersion; root.o["version"] = ver; return true;
}

void NormalizeSettings( Json &root, SettingsReport &rep ) {
	if ( root.type != Json::Obj ) return;
	for ( auto &d : SettingsSchema() ) { auto *v = JsonAt( root, d.path ); if ( !v ) continue;
		if ( d.type == SType::Int && v->type == Json::Num && std::isfinite( v->n ) ) {   // numbers are clamped, anything else is dropped
			double c = std::fmin( std::fmax( std::round( v->n ), d.min ), d.max ); if ( c != v->n ) { Json n; n.type = Json::Num; n.n = c; Put( root, d.path, n ); rep.fixed.push_back( d.path ); } continue; }
		if ( d.type == SType::Str && v->type == Json::Str && v->s.size() > (size_t)d.max ) { Json n = *v; n.s.resize( (size_t)d.max ); Put( root, d.path, n ); rep.fixed.push_back( d.path ); continue; }
		if ( !Valid( d, *v ) ) { Erase( root, d.path ); rep.fixed.push_back( d.path ); } }
	for ( auto &f : kFrac ) { auto *v = JsonAt( root, f.path ); if ( !v ) continue;
		if ( v->type == Json::Num && std::isfinite( v->n ) ) { double c = std::fmin( std::fmax( v->n, f.min ), f.max ); if ( c != v->n ) { Json n; n.type = Json::Num; n.n = c; Put( root, f.path, n ); rep.fixed.push_back( f.path ); } }
		else { Erase( root, f.path ); rep.fixed.push_back( f.path ); } }
	// a window position is only meaningful as a pair (the loader requires both): drop a lone half
	for ( const char *w : { "overlay.gaming", "overlay.voice" } ) { std::string x = std::string( w ) + ".x", y = std::string( w ) + ".y"; bool hx = JsonAt( root, x ), hy = JsonAt( root, y ); if ( hx != hy ) { Erase( root, hx ? x : y ); Erase( root, hx ? y : x ); rep.fixed.push_back( hx ? y : x ); } }
}

bool ResetSection( Json &root, const std::string &section ) {
	bool known = false; for ( auto &s : SettingsSections() ) if ( s == section ) known = true; if ( !known ) return false;
	for ( auto &d : SettingsSchema() ) if ( section == d.section ) Erase( root, d.path );
	if ( section == "overlay" ) for ( auto &f : kFrac ) Erase( root, f.path );
	if ( section == "overlay" ) { Erase( root, "overlay.gaming" ); Erase( root, "overlay.voice" ); Erase( root, "overlay" ); }   // empty shells go too: the loader treats an empty overlay as "use the default"
	return true;
}
void ResetAllSettings( Json &root ) { for ( auto &s : SettingsSections() ) ResetSection( root, s ); }

std::string ExportPreferences( const Json &root, const std::vector<std::string> &sections ) {
	auto want = [&]( const char *s ) { if ( sections.empty() ) return true; for ( auto &x : sections ) if ( x == s ) return true; return false; };
	Json out; out.type = Json::Obj; Json fmt; fmt.type = Json::Str; fmt.s = "gamelink-prefs"; out.o["format"] = fmt; Json ver; ver.type = Json::Num; ver.n = kSettingsVersion; out.o["version"] = ver;
	for ( auto &d : SettingsSchema() ) if ( d.portable && want( d.section ) ) if ( auto *v = JsonAt( root, d.path ) ) if ( Valid( d, *v ) ) Put( out, std::string( "prefs." ) + d.path, *v );
	if ( want( "overlay" ) ) for ( auto &f : kFrac ) if ( auto *v = JsonAt( root, f.path ) ) if ( ValidFrac( f, *v ) ) Put( out, std::string( "prefs." ) + f.path, *v );
	return SerializeSettings( out );
}

bool ImportPreferences( Json &root, const std::string &text, SettingsReport &rep ) {
	if ( text.size() > kMaxImport ) { rep.error = "file too large"; return false; }
	Json in; if ( !ParseJson( text, in ) || in.type != Json::Obj ) { rep.error = "not a valid preferences file"; return false; }
	if ( in.str( "format" ) != "gamelink-prefs" ) { rep.error = "not a GameLink preferences file"; return false; }
	auto *vp = in.get( "version" ); if ( !vp || vp->type != Json::Num ) { rep.error = "missing version"; return false; }
	if ( vp->n > kSettingsVersion ) { rep.error = "preferences were exported by a newer GameLink"; return false; }
	auto *prefs = in.get( "prefs" ); if ( !prefs || prefs->type != Json::Obj ) { rep.error = "no preferences in file"; return false; }
	Json cand = root; if ( cand.type != Json::Obj ) cand.type = Json::Obj; SettingsReport local;
	// flatten the (possibly nested) prefs object into dotted paths and apply each against the schema
	std::vector<std::pair<std::string, const Json *>> flat; std::vector<std::pair<std::string, const Json *>> st{ { "", prefs } };
	while ( !st.empty() ) { auto [pre, j] = st.back(); st.pop_back();
		for ( auto &kv : j->o ) { std::string p = pre.empty() ? kv.first : pre + "." + kv.first; bool isDef = false; for ( auto &d : SettingsSchema() ) if ( p == d.path ) isDef = true; for ( auto &f : kFrac ) if ( p == f.path ) isDef = true;
			if ( !isDef && kv.second.type == Json::Obj && Section( p ) == "overlay" ) st.push_back( { p, &kv.second } ); else flat.push_back( { p, &kv.second } ); } }
	for ( auto &[p, v] : flat ) {
		const SettingDef *def = nullptr; for ( auto &d : SettingsSchema() ) if ( p == d.path ) def = &d;
		const FracDef *fd = nullptr; for ( auto &f : kFrac ) if ( p == f.path ) fd = &f;
		if ( !def && !fd ) { local.ignored.push_back( p ); continue; }
		if ( def && !def->portable ) { local.ignored.push_back( p ); continue; }   // never accept a path / device id / window position from a file
		if ( ( def && !Valid( *def, *v ) ) || ( fd && !ValidFrac( *fd, *v ) ) ) { local.rejected.push_back( p ); continue; }
		Put( cand, p, *v );
	}
	rep.rejected.insert( rep.rejected.end(), local.rejected.begin(), local.rejected.end() ); rep.ignored.insert( rep.ignored.end(), local.ignored.begin(), local.ignored.end() );
	if ( !local.rejected.empty() ) { rep.error = "some values are out of range; nothing was imported"; return false; }   // all-or-nothing
	root = cand; return true;
}

std::string SerializeSettings( const Json &root ) { std::string o; Emit( root, o ); o += '\n'; return o; }

bool SaveSettingsFile( const std::string &path, const Json &root, std::string &err ) {
	namespace fs = std::filesystem; std::error_code ec; const std::string tmp = path + ".tmp", bak = path + ".bak", data = SerializeSettings( root );
	{ std::ofstream f( tmp, std::ios::binary | std::ios::trunc ); if ( !f ) { err = "cannot write " + tmp; return false; } f.write( data.data(), (std::streamsize)data.size() ); f.flush(); if ( !f ) { err = "write failed"; fs::remove( tmp, ec ); return false; } }
#ifndef _WIN32
	{ int fd = ::open( tmp.c_str(), O_RDONLY ); if ( fd >= 0 ) { ::fsync( fd ); ::close( fd ); } }   // data on disk before the rename makes it the live file
#endif
	if ( fs::exists( path, ec ) ) { fs::copy_file( path, bak, fs::copy_options::overwrite_existing, ec ); }   // best effort: a failed backup does not block the save
	fs::rename( tmp, path, ec ); if ( ec ) { err = "cannot replace " + path + ": " + ec.message(); fs::remove( tmp, ec ); return false; }
	return true;
}
bool LoadSettingsFile( const std::string &path, Json &root, SettingsReport &rep ) {
	namespace fs = std::filesystem; std::error_code ec; root = Json(); root.type = Json::Obj;
	auto tryRead = [&]( const std::string &p, Json &out ) { std::ifstream f( p, std::ios::binary ); if ( !f ) return false; std::stringstream ss; ss << f.rdbuf(); Json j; if ( !ParseJson( ss.str(), j ) || j.type != Json::Obj ) return false; out = j; return true; };
	if ( !fs::exists( path, ec ) && !fs::exists( path + ".bak", ec ) ) return true;   // first run
	Json j; if ( tryRead( path, j ) ) { root = j; return true; }
	if ( tryRead( path + ".bak", j ) ) { root = j; rep.fixed.push_back( "restored from " + path + ".bak" ); return true; }
	rep.error = "settings file is unreadable and has no usable backup"; return false;   // root stays empty: defaults apply, the caller decides whether to overwrite
}
}

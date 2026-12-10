#include <gl/endpoints.h>
#include <gl/http.h>
#include <gl/json.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
namespace fs = std::filesystem;
namespace gl::ep {
namespace {
bool IsHex64( const std::string &s ) { if ( s.size() != 64 ) return false; for ( char c : s ) if ( !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) || ( c >= 'A' && c <= 'F' ) ) ) return false; return true; }
std::string Lower( std::string s ) { for ( auto &c : s ) c = (char)tolower( (unsigned char)c ); return s; }
bool NoControl( const std::string &s ) { for ( unsigned char c : s ) if ( c < 0x20 || c == 0x7f ) return false; return true; }
bool IPv4Strict( const std::string &s ) {
	int fields = 0; size_t i = 0; if ( s.empty() ) return false;
	while ( true ) { size_t st = i; unsigned n = 0; while ( i < s.size() && isdigit( (unsigned char)s[i] ) ) { n = n * 10 + ( s[i] - '0' ); if ( n > 255 ) return false; ++i; } size_t len = i - st; if ( !len || ( len > 1 && s[st] == '0' ) ) return false; ++fields; if ( i == s.size() ) break; if ( s[i] != '.' ) return false; ++i; if ( i == s.size() ) return false; }
	return fields == 4;
}
bool AllDigitsAndDots( const std::string &s ) { for ( char c : s ) if ( !( isdigit( (unsigned char)c ) || c == '.' ) ) return false; return !s.empty(); }
bool ValidHostname( const std::string &h ) {
	if ( h.empty() || h.size() > 253 ) return false; if ( AllDigitsAndDots( h ) ) return IPv4Strict( h );   // a name made only of digits and dots must be a real address
	size_t st = 0; while ( st <= h.size() ) { size_t e = h.find( '.', st ); if ( e == std::string::npos ) e = h.size(); size_t len = e - st; if ( !len || len > 63 ) return false; for ( size_t i = st; i < e; ++i ) { unsigned char c = (unsigned char)h[i]; if ( !( isalnum( c ) || c == '-' ) ) return false; } if ( h[st] == '-' || h[e - 1] == '-' ) return false; if ( e == h.size() ) break; st = e + 1; }
	return true;
}
bool ValidV6( const std::string &h ) { if ( h.size() < 2 || h.size() > 45 ) return false; int colons = 0; for ( char c : h ) { if ( c == ':' ) ++colons; else if ( !( isxdigit( (unsigned char)c ) || c == '.' ) ) return false; } return colons >= 2; }
bool ParsePort( const std::string &s, int &port ) { if ( s.empty() || s.size() > 5 ) return false; int v = 0; for ( char c : s ) { if ( !isdigit( (unsigned char)c ) ) return false; v = v * 10 + ( c - '0' ); } if ( v < 1 || v > 65535 ) return false; port = v; return true; }
bool IsLoopbackHost( const std::string &h ) { std::string l = Lower( h ); return l == "localhost" || l == "::1" || l.rfind( "127.", 0 ) == 0; }
std::string ToHexS( const std::string &b ) { return ToHex( (const unsigned char *)b.data(), b.size() ); }
bool FromHexS( const std::string &h, std::string &out ) { if ( h.size() % 2 ) return false; out.clear(); for ( size_t i = 0; i < h.size(); i += 2 ) { auto v = []( char c ) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }; int a = v( h[i] ), b = v( h[i + 1] ); if ( a < 0 || b < 0 ) return false; out.push_back( (char)( a * 16 + b ) ); } return true; }
bool WriteAtomic( const std::string &path, const std::string &data, bool ownerOnly ) {
	std::error_code ec; fs::path p( path ); if ( p.has_parent_path() ) fs::create_directories( p.parent_path(), ec ); fs::path tmp = p; tmp += ".gl-tmp";
	{ std::ofstream o( tmp, std::ios::binary | std::ios::trunc ); if ( !o ) return false; o.write( data.data(), (std::streamsize)data.size() ); o.flush(); if ( !o ) { o.close(); fs::remove( tmp, ec ); return false; } }
#ifndef _WIN32
	if ( ownerOnly ) fs::permissions( tmp, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec );
#else
	(void)ownerOnly;   // on Windows the protection is the DPAPI wrap, not the file mode
#endif
	fs::rename( tmp, p, ec ); if ( ec ) { fs::remove( tmp, ec ); return false; } return true;
}
std::string ReadAll( const std::string &path ) { std::ifstream in( path, std::ios::binary ); if ( !in ) return {}; std::ostringstream o; o << in.rdbuf(); return o.str(); }
bool ValidRef( const std::string &r ) { if ( r.size() > 80 ) return false; for ( char c : r ) if ( !( isalnum( (unsigned char)c ) || c == ':' || c == '_' || c == '-' ) ) return false; return true; }
}
const char *KindName( Kind k ) { return k == Kind::Update ? "update" : k == Kind::Relay ? "relay" : "server"; }
bool KindFromName( const std::string &s, Kind &k ) { if ( s == "server" ) k = Kind::Server; else if ( s == "update" ) k = Kind::Update; else if ( s == "relay" ) k = Kind::Relay; else return false; return true; }

bool SplitHostPort( const std::string &s, std::string &host, int &port ) {
	if ( s.empty() || s.size() > 260 || !NoControl( s ) ) return false; std::string h, p;
	if ( s[0] == '[' ) { size_t e = s.find( ']' ); if ( e == std::string::npos || e + 1 >= s.size() || s[e + 1] != ':' ) return false; h = s.substr( 1, e - 1 ); p = s.substr( e + 2 ); if ( !ValidV6( h ) ) return false; }
	else { size_t c = s.rfind( ':' ); if ( c == std::string::npos || s.find( ':' ) != c ) return false; h = s.substr( 0, c ); p = s.substr( c + 1 ); if ( !ValidHostname( h ) ) return false; }
	int pv = 0; if ( !ParsePort( p, pv ) ) return false; host = h; port = pv; return true;
}
bool ParseUrl( const std::string &url, std::string &scheme, std::string &host, int &port, std::string &path ) {
	if ( url.empty() || url.size() > 300 || !NoControl( url ) || url.find( '?' ) != std::string::npos || url.find( '#' ) != std::string::npos || url.find( ' ' ) != std::string::npos ) return false;
	size_t k = url.find( "://" ); if ( k == std::string::npos ) return false; std::string sc = Lower( url.substr( 0, k ) ); if ( sc != "http" && sc != "https" ) return false;
	size_t as = k + 3, ae = url.find( '/', as ); std::string auth = url.substr( as, ae == std::string::npos ? std::string::npos : ae - as ); if ( auth.empty() || auth.find( '@' ) != std::string::npos ) return false;
	std::string h; int pv = sc == "https" ? 443 : 80; bool hasPort = false;
	if ( auth[0] == '[' ) { size_t e = auth.find( ']' ); if ( e == std::string::npos ) return false; hasPort = e + 1 < auth.size(); if ( hasPort && auth[e + 1] != ':' ) return false; if ( hasPort ) { if ( !ParsePort( auth.substr( e + 2 ), pv ) ) return false; } h = auth.substr( 1, e - 1 ); if ( !ValidV6( h ) ) return false; }
	else { size_t c = auth.find( ':' ); if ( c != std::string::npos ) { if ( auth.find( ':', c + 1 ) != std::string::npos || !ParsePort( auth.substr( c + 1 ), pv ) ) return false; h = auth.substr( 0, c ); } else h = auth; if ( !ValidHostname( h ) ) return false; }
	scheme = sc; host = h; port = pv; path = ae == std::string::npos ? "/" : url.substr( ae ); return true;
}
Validation Validate( const Endpoint &e ) {
	Validation v; auto bad = [&]( const std::string &m ) { v.errors.push_back( m ); };
	if ( e.name.empty() || e.name.size() > 64 ) bad( "The name must be 1 to 64 characters." ); else if ( !NoControl( e.name ) ) bad( "The name contains control characters." );
	std::string host, scheme, path; int port = 0;
	if ( e.kind == Kind::Update ) {
		if ( !ParseUrl( e.address, scheme, host, port, path ) ) bad( "The address must be a web address like https://updates.example.org/gamelink/ (no user name, password, ? or #)." );
		else if ( scheme == "http" && !IsLoopbackHost( host ) ) bad( "Plain http is only allowed for this computer (127.0.0.1); use https." );
	} else if ( !SplitHostPort( e.address, host, port ) ) bad( "The address must be host:port, for example play.example.org:8080 or 203.0.113.5:8080." );
	if ( !e.tlsPin.empty() ) { if ( !IsHex64( e.tlsPin ) ) bad( "A certificate pin is 64 hex characters (SHA-256)." ); if ( e.kind != Kind::Update || e.address.rfind( "https://", 0 ) != 0 ) bad( "Certificate pins apply to https update addresses only." ); }
	if ( !ValidRef( e.secretRef ) ) bad( "Invalid secret reference." );
	if ( e.note.size() > 200 || !NoControl( e.note ) ) bad( "The note is too long or has control characters." );
	return v;
}

// ---- secrets ----------------------------------------------------------------------------------------------------------------------------------------
bool ProtectedSecretStore::Load( std::map<std::string, std::string> &m ) const {
	m.clear(); std::error_code ec; if ( !fs::exists( path_, ec ) ) return true; Json j; if ( !ParseJson( ReadAll( path_ ), j ) || j.type != Json::Obj ) return false;
	if ( auto *s = j.get( "secrets" ) ) for ( auto &kv : s->o ) if ( kv.second.type == Json::Str ) m[kv.first] = kv.second.s; return true;
}
bool ProtectedSecretStore::Save( const std::map<std::string, std::string> &m ) const {
	std::ostringstream o; o << "{\"version\":1,\"secrets\":{"; bool f = true; for ( auto &kv : m ) { o << ( f ? "" : "," ) << "\"" << JsonEscape( kv.first ) << "\":\"" << JsonEscape( kv.second ) << "\""; f = false; } o << "}}"; return WriteAtomic( path_, o.str(), true );
}
bool ProtectedSecretStore::Put( const std::string &ref, const std::string &secret ) {
	if ( !ValidRef( ref ) || ref.empty() ) return false; std::string stored;
	if ( prot_.wrap ) { std::string w; if ( !prot_.wrap( secret, w ) ) return false; stored = "GLP1:" + ToHexS( w ); }
	else if ( plain_ ) stored = "PLAIN:" + ToHexS( secret );
	else return false;   // no protector and no explicit opt-in: refuse rather than write a secret in the clear
	std::map<std::string, std::string> m; if ( !Load( m ) ) return false; m[ref] = stored; return Save( m );
}
bool ProtectedSecretStore::Get( const std::string &ref, std::string &secret ) const {
	std::map<std::string, std::string> m; if ( !Load( m ) ) return false; auto it = m.find( ref ); if ( it == m.end() ) return false; const std::string &v = it->second; std::string raw;
	if ( v.rfind( "GLP1:", 0 ) == 0 ) { if ( !prot_.unwrap || !FromHexS( v.substr( 5 ), raw ) ) return false; return prot_.unwrap( raw, secret ); }
	if ( v.rfind( "PLAIN:", 0 ) == 0 && plain_ ) { if ( !FromHexS( v.substr( 6 ), raw ) ) return false; secret = raw; return true; }
	return false;
}
bool ProtectedSecretStore::Delete( const std::string &ref ) { std::map<std::string, std::string> m; if ( !Load( m ) ) return false; if ( !m.erase( ref ) ) return false; return Save( m ); }
bool ProtectedSecretStore::Has( const std::string &ref ) const { std::map<std::string, std::string> m; return Load( m ) && m.count( ref ) > 0; }

// ---- pins / health ----------------------------------------------------------------------------------------------------------------------------------
PinReview ReviewPin( const Endpoint &e, const std::string &observed ) {
	PinReview r; if ( e.kind != Kind::Update || e.address.rfind( "https://", 0 ) != 0 ) { r.message = "Certificate pins apply to https addresses only."; return r; }
	if ( observed.empty() ) { r.message = "No certificate was observed, so nothing can be compared."; return r; }
	if ( e.tlsPin.empty() ) { r.state = PinState::Unpinned; r.message = "This address is not pinned. The server's certificate key is " + observed + ". Pin it only if you trust it (compare it with what the server's owner publishes)."; return r; }
	if ( Lower( e.tlsPin ) == Lower( observed ) ) { r.state = PinState::Match; r.message = "The server's certificate matches the pin you accepted."; return r; }
	r.state = PinState::Mismatch; r.message = "The server's certificate key CHANGED (pinned " + e.tlsPin + ", now " + observed + "). Do not continue unless the owner confirms a planned certificate change; GameLink will not update the pin by itself."; return r;
}
Probes DefaultProbes() {
	Probes p;
	p.tcp = []( const std::string &host, int port, int timeoutMs, int &rttMs, std::string &err ) {
		auto t0 = std::chrono::steady_clock::now(); HttpResponse r = HttpRequest( "GET", host, port, "/", "", {}, timeoutMs ); rttMs = (int)std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count();
		if ( r.status > 0 ) return true; err = r.error.empty() ? "no answer" : r.error; return false; };   // any HTTP status proves the server is there; plain http only (the GameLink server speaks signed plain http)
	return p;
}
Health CheckEndpoint( const Endpoint &e, const Probes &p, int64_t nowMs, int timeoutMs ) {
	Health h; h.at = nowMs;
	if ( !e.enabled ) { h.detail = "disabled"; return h; }
	std::string host, scheme, path; int port = 0;
	if ( e.kind == Kind::Update ) { if ( !ParseUrl( e.address, scheme, host, port, path ) ) { h.state = "bad-response"; h.detail = "invalid address"; return h; } }
	else if ( !SplitHostPort( e.address, host, port ) ) { h.state = "bad-response"; h.detail = "invalid address"; return h; }
	if ( e.kind == Kind::Update && scheme == "https" ) {
		if ( !p.tlsPin ) { h.detail = "the certificate check needs the platform TLS probe, which is not available here"; return h; }
		std::string obs, err; if ( !p.tlsPin( host, port, obs, err ) ) { h.state = "unreachable"; h.detail = err.empty() ? "TLS connection failed" : err; return h; }
		h.observedPin = obs; PinReview r = ReviewPin( e, obs ); h.detail = r.message + ( err.empty() ? "" : " (" + err + ")" ); h.state = r.state == PinState::Mismatch ? "tls-mismatch" : r.state == PinState::Unpinned ? "tls-unpinned" : "ok"; return h;
	}
	if ( !p.tcp ) { h.detail = "no network probe available"; return h; }
	int rtt = -1; std::string err; if ( p.tcp( host, port, timeoutMs, rtt, err ) ) { h.state = "ok"; h.rttMs = rtt; } else { h.state = "unreachable"; h.detail = err; }
	return h;
}

// ---- the store ------------------------------------------------------------------------------------------------------------------------------------
bool EndpointStore::Check( const Endpoint &e, const std::string &exceptId, std::string &err ) const {
	Validation v = Validate( e ); if ( !v.ok() ) { err = v.errors[0]; return false; }
	for ( auto &o : eps_ ) { if ( o.id == exceptId ) continue; if ( Lower( o.name ) == Lower( e.name ) ) { err = "An endpoint with this name already exists."; return false; } if ( o.kind == e.kind && Lower( o.address ) == Lower( e.address ) ) { err = "This address is already in the list."; return false; } }
	return true;
}
bool EndpointStore::Add( Endpoint e, std::string &idOut, std::string &err ) {
	if ( eps_.size() >= kMax ) { err = "The list is full (32 endpoints)."; return false; } e.secretRef.clear(); e.last = Health(); if ( !Check( e, "", err ) ) return false;
	e.id = "ep-" + std::to_string( nextId_++ ); idOut = e.id; eps_.push_back( e ); return true;
}
bool EndpointStore::Update( const std::string &id, Endpoint e, std::string &err ) {
	auto it = std::find_if( eps_.begin(), eps_.end(), [&]( const Endpoint &x ) { return x.id == id; } ); if ( it == eps_.end() ) { err = "No such endpoint."; return false; }
	e.id = id; e.secretRef = it->secretRef; e.last = it->last; e.pinReviewedAt = it->pinReviewedAt;
	if ( e.address != it->address || e.kind != it->kind ) { e.tlsPin.clear(); e.pinReviewedAt = 0; e.last = Health(); }   // a pin and a health result belong to one server
	else if ( e.tlsPin != it->tlsPin ) { e.pinReviewedAt = 0; }                                                             // a pin typed by hand has not been reviewed
	if ( !Check( e, id, err ) ) return false; *it = e; return true;
}
bool EndpointStore::Remove( const std::string &id ) {
	auto it = std::find_if( eps_.begin(), eps_.end(), [&]( const Endpoint &x ) { return x.id == id; } ); if ( it == eps_.end() ) return false;
	if ( secrets_ && !it->secretRef.empty() ) secrets_->Delete( it->secretRef ); eps_.erase( it ); return true;
}
const Endpoint *EndpointStore::Get( const std::string &id ) const { for ( auto &e : eps_ ) if ( e.id == id ) return &e; return nullptr; }
bool EndpointStore::SetSecret( const std::string &id, const std::string &secret, std::string &err ) {
	auto it = std::find_if( eps_.begin(), eps_.end(), [&]( const Endpoint &x ) { return x.id == id; } ); if ( it == eps_.end() ) { err = "No such endpoint."; return false; } if ( !secrets_ ) { err = "No secure storage is available."; return false; }
	std::string ref = "ep:" + id; if ( !secrets_->Put( ref, secret ) ) { err = "The secret could not be stored securely (no Windows data protection available)."; return false; } it->secretRef = ref; return true;
}
bool EndpointStore::GetSecret( const std::string &id, std::string &secret ) const { auto *e = Get( id ); return e && secrets_ && !e->secretRef.empty() && secrets_->Get( e->secretRef, secret ); }
bool EndpointStore::HasSecret( const std::string &id ) const { auto *e = Get( id ); return e && secrets_ && !e->secretRef.empty() && secrets_->Has( e->secretRef ); }
bool EndpointStore::AcceptPin( const std::string &id, const std::string &obs, int64_t now, std::string &err ) {
	auto it = std::find_if( eps_.begin(), eps_.end(), [&]( const Endpoint &x ) { return x.id == id; } ); if ( it == eps_.end() ) { err = "No such endpoint."; return false; }
	if ( !IsHex64( obs ) ) { err = "Not a valid certificate pin."; return false; } if ( it->kind != Kind::Update || it->address.rfind( "https://", 0 ) != 0 ) { err = "Certificate pins apply to https addresses only."; return false; }
	it->tlsPin = Lower( obs ); it->pinReviewedAt = now; return true;
}
void EndpointStore::RecordHealth( const std::string &id, const Health &h ) { for ( auto &e : eps_ ) if ( e.id == id ) { e.last = h; return; } }
static void EpJson( std::ostringstream &o, const Endpoint &e, bool redact = false ) {   // redact: say THAT a secret exists, never its reference
	o << "{\"id\":\"" << JsonEscape( e.id ) << "\",\"name\":\"" << JsonEscape( e.name ) << "\",\"kind\":\"" << KindName( e.kind ) << "\",\"address\":\"" << JsonEscape( e.address ) << "\",\"enabled\":" << ( e.enabled ? "true" : "false" )
	  << ",\"tlsPin\":\"" << e.tlsPin << "\",\"pinReviewedAt\":" << e.pinReviewedAt << ",\"hasSecret\":" << ( e.secretRef.empty() ? "false" : "true" ) << ",\"secretRef\":\"" << JsonEscape( redact ? std::string() : e.secretRef ) << "\",\"note\":\"" << JsonEscape( e.note )
	  << "\",\"last\":{\"at\":" << e.last.at << ",\"state\":\"" << JsonEscape( e.last.state ) << "\",\"rttMs\":" << e.last.rttMs << ",\"detail\":\"" << JsonEscape( e.last.detail ) << "\",\"observedPin\":\"" << JsonEscape( e.last.observedPin ) << "\"}}";
}
bool EndpointStore::Save() const {
	std::ostringstream o; o << "{\"version\":1,\"next\":" << nextId_ << ",\"endpoints\":["; for ( size_t i = 0; i < eps_.size(); ++i ) { o << ( i ? "," : "" ); EpJson( o, eps_[i] ); } o << "]}"; return WriteAtomic( path_, o.str(), false );
}
std::string EndpointStore::ExportJson() const { std::ostringstream o; o << "{\"version\":1,\"endpoints\":["; for ( size_t i = 0; i < eps_.size(); ++i ) { o << ( i ? "," : "" ); EpJson( o, eps_[i], true ); } o << "]}"; return o.str(); }
bool EndpointStore::Load() {
	eps_.clear(); nextId_ = 1; skipped_ = 0; std::error_code ec; if ( !fs::exists( path_, ec ) ) return true;
	Json j; if ( !ParseJson( ReadAll( path_ ), j ) || j.type != Json::Obj || j.num( "version" ) != 1 ) { fs::path bad = path_; bad += ".bad"; fs::remove( bad, ec ); fs::rename( path_, bad, ec ); return false; }
	nextId_ = std::max( 1, (int)j.num( "next", 1 ) );
	if ( auto *a = j.get( "endpoints" ) ) for ( auto &x : a->a ) {
		Endpoint e; e.id = x.str( "id" ); e.name = x.str( "name" ); e.address = x.str( "address" ); e.tlsPin = x.str( "tlsPin" ); e.note = x.str( "note" ); e.secretRef = x.str( "secretRef" ); e.pinReviewedAt = (int64_t)x.num( "pinReviewedAt" );
		auto *en = x.get( "enabled" ); e.enabled = !en || en->type != Json::Bool || en->b; if ( !KindFromName( x.str( "kind" ), e.kind ) ) { ++skipped_; continue; }
		if ( auto *l = x.get( "last" ) ) { e.last.at = (int64_t)l->num( "at" ); e.last.state = l->str( "state", "unknown" ); e.last.rttMs = (int)l->num( "rttMs", -1 ); e.last.detail = l->str( "detail" ); e.last.observedPin = l->str( "observedPin" ); }
		if ( e.id.rfind( "ep-", 0 ) != 0 || !Validate( e ).ok() ) { ++skipped_; continue; } eps_.push_back( e ); int n = atoi( e.id.c_str() + 3 ); if ( n >= nextId_ ) nextId_ = n + 1;
	}
	return skipped_ == 0;
}
}

#include <gl/serverid.h>
#include <gl/http.h>
#include <gl/json.h>
#include <openssl/evp.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
namespace gl {
static bool Hex64( const std::string &s ) { if ( s.size() != 64 ) return false; for ( char c : s ) if ( !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) ) ) return false; return true; }
static std::string Q( const std::string &s ) { return "\"" + JsonEscape( s ) + "\""; }
std::string CaFingerprint( const std::string &hex ) {
	if ( !Hex64( hex ) ) return ""; unsigned char raw[32]; for ( int i = 0; i < 32; i++ ) { unsigned v; sscanf( hex.c_str() + 2 * i, "%2x", &v ); raw[i] = (unsigned char)v; }
	unsigned char h[EVP_MAX_MD_SIZE]; unsigned n = 0; if ( EVP_Digest( raw, 32, h, &n, EVP_sha256(), nullptr ) != 1 || n < 16 ) return ""; std::string out; char b[3];
	for ( int i = 0; i < 16; i++ ) { snprintf( b, sizeof b, "%02X", h[i] ); out += b; if ( i % 2 == 1 && i < 15 ) out += '-'; } return out;
}
HttpGetFn DefaultHttpGet() {
	return []( const std::string &host, int port, const std::string &path, int timeoutMs, int &status, std::string &body, std::string &err ) { HttpResponse r = HttpRequest( "GET", host, port, path, "", {}, timeoutMs ); status = r.status; body = r.body; err = r.error; return r.status > 0; };
}
bool FetchServerIdentity( const std::string &host, int port, int timeoutMs, ServerIdentity &out, std::string &err, const HttpGetFn &get ) {
	if ( host.empty() || port < 1 || port > 65535 ) { err = "That is not a server address."; return false; } int status = 0; std::string body, e; auto t0 = std::chrono::steady_clock::now();
	if ( !get( host, port, "/v1/info", timeoutMs, status, body, e ) ) { err = e.empty() ? "The server did not answer." : "The server did not answer: " + e; return false; }
	int rtt = (int)std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count();
	if ( status != 200 ) { err = "That address answered, but not like a GameLink server (HTTP " + std::to_string( status ) + ")."; return false; } if ( body.size() > 16384 ) { err = "The answer was too large for a GameLink server."; return false; }
	Json j; if ( !ParseJson( body, j ) || j.type != Json::Obj ) { err = "That address answered, but not like a GameLink server."; return false; }
	std::string ca = j.str( "ca_pub" ); int proto = (int)j.num( "proto", 0 ); if ( !Hex64( ca ) ) { err = "The server did not give a valid GameLink CA key."; return false; } if ( proto != 1 ) { err = "The server speaks another protocol version (" + std::to_string( proto ) + ")."; return false; }
	out = ServerIdentity(); out.host = host; out.port = port; out.proto = proto; out.caPubHex = ca; out.fingerprint = CaFingerprint( ca ); out.region = j.str( "region" ).substr( 0, 64 ); out.rttMs = rtt; return true;
}
bool TrustedServers::NormalizeEndpoint( const std::string &in, int defPort, std::string &host, int &port, std::string &endpoint, std::string &err ) {
	std::string s = in; while ( !s.empty() && isspace( (unsigned char)s.front() ) ) s.erase( s.begin() ); while ( !s.empty() && isspace( (unsigned char)s.back() ) ) s.pop_back();
	if ( s.empty() || s.size() > 100 ) { err = "Type the server's address, for example 10.20.30.40:47620."; return false; } if ( s.find( "://" ) != std::string::npos || s.find( '/' ) != std::string::npos || s.find( ' ' ) != std::string::npos || s.find( '@' ) != std::string::npos ) { err = "Type only the address (and port), not a link."; return false; }
	port = defPort; host = s; auto c = s.rfind( ':' ); if ( c != std::string::npos ) { host = s.substr( 0, c ); std::string p = s.substr( c + 1 ); if ( p.empty() || p.size() > 5 || p.find_first_not_of( "0123456789" ) != std::string::npos ) { err = "The port must be a number."; return false; } port = atoi( p.c_str() ); if ( port < 1 || port > 65535 ) { err = "The port must be between 1 and 65535."; return false; } }
	if ( host.empty() || host.find( ':' ) != std::string::npos ) { err = "Only IPv4 addresses and host names are supported here."; return false; }
	for ( char ch : host ) if ( !( isalnum( (unsigned char)ch ) || ch == '.' || ch == '-' ) ) { err = "The address contains characters that are not allowed."; return false; }
	endpoint = host + ":" + std::to_string( port ); return true;
}
bool TrustedServers::Load() {
	m_.clear(); if ( path_.empty() ) return true; std::ifstream f( path_, std::ios::binary ); if ( !f ) return true; std::ostringstream ss; ss << f.rdbuf(); Json j; bool ok = ParseJson( ss.str(), j ) && j.type == Json::Obj;
	if ( ok ) if ( auto *a = j.get( "servers" ) ) { if ( a->type != Json::Arr ) ok = false; else for ( auto &v : a->a ) { TrustedServer t; t.endpoint = v.str( "endpoint" ); t.caPubHex = v.str( "ca" ); if ( t.endpoint.empty() || !Hex64( t.caPubHex ) ) { ok = false; break; } t.fingerprint = CaFingerprint( t.caPubHex ); t.label = v.str( "label" ); t.region = v.str( "region" ); t.firstTrustedMs = (int64_t)v.num( "since", 0 ); if ( auto *c = v.get( "verified" ) ) t.comparedOutOfBand = c->type == Json::Bool && c->b; m_[t.endpoint] = t; } }
	if ( !ok ) { m_.clear(); std::error_code ec; std::filesystem::rename( path_, path_ + ".bad", ec ); return false; } return true;
}
std::string TrustedServers::ToJson() const { std::string o = "{\"servers\":["; bool first = true; for ( auto &kv : m_ ) { auto &t = kv.second; if ( !first ) o += ","; first = false; o += "{\"endpoint\":" + Q( t.endpoint ) + ",\"ca\":" + Q( t.caPubHex ) + ",\"fingerprint\":" + Q( t.fingerprint ) + ",\"label\":" + Q( t.label ) + ",\"region\":" + Q( t.region ) + ",\"since\":" + std::to_string( t.firstTrustedMs ) + ",\"verified\":" + ( t.comparedOutOfBand ? "true" : "false" ) + "}"; } return o + "]}"; }
bool TrustedServers::Save( std::string &err ) const {
	if ( path_.empty() ) return true; std::error_code ec; auto dir = std::filesystem::path( path_ ).parent_path(); if ( !dir.empty() ) std::filesystem::create_directories( dir, ec ); std::string tmp = path_ + ".tmp";
	{ std::ofstream f( tmp, std::ios::binary | std::ios::trunc ); if ( !f ) { err = "Could not write the trusted servers."; return false; } f << ToJson(); f.flush(); if ( !f ) { err = "Could not write the trusted servers."; return false; } }
	std::filesystem::rename( tmp, path_, ec ); if ( ec ) { err = "Could not save the trusted servers: " + ec.message(); return false; } return true;
}
TrustState TrustedServers::Check( const std::string &ep, const std::string &ca ) const { auto it = m_.find( ep ); if ( it == m_.end() ) return TrustState::Unknown; return it->second.caPubHex == ca ? TrustState::Trusted : TrustState::Mismatch; }
bool TrustedServers::Trust( const std::string &ep, const std::string &ca, const std::string &confirm, const std::string &label, const std::string &region, bool oob, int64_t now, std::string &err ) {
	if ( !Hex64( ca ) ) { err = "That is not a CA key."; return false; } if ( confirm != CaFingerprint( ca ) ) { err = "The fingerprint you confirmed does not match this server's key."; return false; }
	auto it = m_.find( ep ); if ( it != m_.end() ) { if ( it->second.caPubHex == ca ) return true; err = "This address is already trusted with a DIFFERENT key. If the operator really changed it, use Replace and confirm the new fingerprint."; return false; }
	TrustedServer t; t.endpoint = ep; t.caPubHex = ca; t.fingerprint = CaFingerprint( ca ); t.label = label.substr( 0, 64 ); t.region = region.substr( 0, 64 ); t.firstTrustedMs = now; t.comparedOutOfBand = oob; if ( m_.size() >= 64 ) { err = "Too many trusted servers."; return false; } m_[ep] = t; return true;
}
bool TrustedServers::Replace( const std::string &ep, const std::string &ca, const std::string &confirm, int64_t now, std::string &err ) {
	auto it = m_.find( ep ); if ( it == m_.end() ) { err = "This address is not trusted yet."; return false; } if ( !Hex64( ca ) || confirm != CaFingerprint( ca ) ) { err = "The fingerprint you confirmed does not match the new key."; return false; }
	it->second.caPubHex = ca; it->second.fingerprint = CaFingerprint( ca ); it->second.firstTrustedMs = now; it->second.comparedOutOfBand = false; return true;
}
bool TrustedServers::Forget( const std::string &ep ) { return m_.erase( ep ) != 0; }
std::vector<TrustedServer> TrustedServers::List() const { std::vector<TrustedServer> v; for ( auto &kv : m_ ) v.push_back( kv.second ); return v; }
const TrustedServer *TrustedServers::Find( const std::string &ep ) const { auto it = m_.find( ep ); return it == m_.end() ? nullptr : &it->second; }
bool ResolveServerPin( const TrustedServers *store, bool require, const std::string &hostPort, std::string &pin, std::string &err, std::string &warning ) {
	std::string host; int port = 0; auto c = hostPort.rfind( ':' ); if ( c == std::string::npos || c == 0 ) return true; host = hostPort.substr( 0, c ); port = atoi( hostPort.c_str() + c + 1 ); if ( port < 1 ) return true;
	if ( host == "127.0.0.1" || host == "localhost" || host == "::1" ) return true; std::string ep = host + ":" + std::to_string( port ); const TrustedServer *t = store ? store->Find( ep ) : nullptr;
	if ( t ) { pin = t->caPubHex; return true; }
	if ( require ) { err = "The server " + ep + " has not been verified. Open its details, compare the fingerprint with the one its operator gave you, and trust it first."; return false; }
	warning = "The server " + ep + " was not verified: its identity was accepted as presented. Confirm its fingerprint to protect against an impostor server."; return true;
}
}

// Joining a server by address alone (no invite): learn the server's GameLink CA key from the server itself, show the user its FINGERPRINT, and pin it only after
// the user confirmed that exact fingerprint (trust on first use). Everything after the first time is checked against the pin: a different key at a pinned address
// is refused, never silently replaced. The CA key is public (GET /v1/info -> ca_pub); what protects the user is the comparison of the fingerprint with the one the
// server's operator publishes, which only a human can do. Nothing here proves a server is honest on first contact, and the UI says so.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>
namespace gl {
struct ServerIdentity { std::string host; int port = 0, proto = 0; std::string caPubHex, fingerprint, region; int rttMs = -1; };
// 128 bits of SHA-256(caPub), 8 groups of 4 hex digits: "A1B2-C3D4-...". "" for anything that is not a 64-digit hex key. Short enough to read aloud, long enough that nobody can fake it.
std::string CaFingerprint( const std::string &caPubHex );
using HttpGetFn = std::function<bool( const std::string &host, int port, const std::string &path, int timeoutMs, int &status, std::string &body, std::string &err )>;
HttpGetFn DefaultHttpGet();
// Asks host:port who it is. Refuses answers that are not a well-formed GameLink server (bad key, wrong protocol, huge body). Does NOT trust anything.
bool FetchServerIdentity( const std::string &host, int port, int timeoutMs, ServerIdentity &out, std::string &err, const HttpGetFn &get = DefaultHttpGet() );
enum class TrustState { Unknown, Trusted, Mismatch };
struct TrustedServer { std::string endpoint, caPubHex, fingerprint, label, region; int64_t firstTrustedMs = 0; bool comparedOutOfBand = false; };
class TrustedServers {
public:
	explicit TrustedServers( std::string path = "" ) : path_( std::move( path ) ) {}
	bool Load();                                                      // false = unusable file (kept as <file>.bad, store starts empty)
	bool Save( std::string &err ) const;                              // temp file + rename
	TrustState Check( const std::string &endpoint, const std::string &caPubHex ) const;   // Unknown: never pinned. Mismatch: pinned to ANOTHER key: refuse
	// Pins the key. `confirmFingerprint` must equal the fingerprint of caPubHex (what the user was shown and agreed to). A pinned endpoint is never overwritten here.
	bool Trust( const std::string &endpoint, const std::string &caPubHex, const std::string &confirmFingerprint, const std::string &label, const std::string &region, bool comparedOutOfBand, int64_t nowMs, std::string &err );
	bool Replace( const std::string &endpoint, const std::string &newCaPubHex, const std::string &confirmFingerprint, int64_t nowMs, std::string &err );   // the operator really changed the key: needs the NEW fingerprint typed again
	bool Forget( const std::string &endpoint );
	std::vector<TrustedServer> List() const; const TrustedServer *Find( const std::string &endpoint ) const; std::string ToJson() const;
	static bool NormalizeEndpoint( const std::string &in, int defaultPort, std::string &host, int &port, std::string &endpoint, std::string &err );   // "10.1.2.3", "10.1.2.3:47620"; IPv4 or a plain host name, no schemes, no paths
private:
	std::string path_; std::map<std::string, TrustedServer> m_;
};
// What hosting on a remote server does with the trust store. Trusted: pin that CA key. Pinned to another key is impossible here (the pin IS the stored key; the transport then refuses a server
// that presents anything else). Unknown: refused when `require`, otherwise allowed with `warning` filled. This PC's own built-in server (loopback) is never asked about.
bool ResolveServerPin( const TrustedServers *store, bool require, const std::string &hostPort, std::string &pinCaHex, std::string &err, std::string &warning );
}

// Endpoint manager (WIP13): the list of GameLink servers / update sources the user (or an invite) points the app at, with validation, secrets kept out of the
// list, TLS pin review and health checks. Qt-free, no sockets of its own: probes are injected (a real TCP probe on HttpRequest is provided; a TLS probe is NOT,
// because this tree has no TLS client - the Windows GUI uses WinHTTP). Written without being run (see docs/WIP13-HANDOFF.md).
//
// Rules that are enforced here, not left to callers:
//   * an address never carries credentials (no user:pass@, no ?token=): secrets live in a SecretStore and are referenced by id only;
//   * endpoints.json never contains a secret, and neither does any export;
//   * a TLS pin is only ever recorded by AcceptPin() (an explicit user decision); a changed certificate is reported as a mismatch and never replaces the pin by itself;
//   * plain http is accepted only for loopback (same rule as the update client); pins make no sense for plain-http server endpoints and are refused there.
#pragma once
#include "identity.h"
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>
namespace gl::ep {
enum class Kind { Server, Update, Relay };
const char *KindName( Kind k );
bool KindFromName( const std::string &s, Kind &k );
struct Health { int64_t at = 0; std::string state = "unknown"; int rttMs = -1; std::string detail, observedPin; };   // state: unknown | ok | unreachable | bad-response | tls-mismatch | tls-unpinned
struct Endpoint {
	std::string id, name; Kind kind = Kind::Server;
	std::string address;                     // Server/Relay: host:port.  Update: https://host[:port]/path (http only for loopback)
	bool enabled = true; std::string tlsPin; // lowercase hex SHA-256 of the server certificate's public key (SPKI); empty = not pinned
	int64_t pinReviewedAt = 0; std::string secretRef, note; Health last;
};
struct Validation { std::vector<std::string> errors; bool ok() const { return errors.empty(); } };
Validation Validate( const Endpoint &e );                                                     // field rules only (no duplicate check: the store does that)
bool SplitHostPort( const std::string &s, std::string &host, int &port );                      // "host:port", "1.2.3.4:5", "[::1]:5"; validates both parts
bool ParseUrl( const std::string &url, std::string &scheme, std::string &host, int &port, std::string &path );   // http/https only, no userinfo
// ---- secrets ---------------------------------------------------------------------------------------------------------------------------------------
class SecretStore { public: virtual ~SecretStore() = default; virtual bool Put( const std::string &ref, const std::string &secret ) = 0; virtual bool Get( const std::string &ref, std::string &secret ) const = 0; virtual bool Delete( const std::string &ref ) = 0; virtual bool Has( const std::string &ref ) const = 0; };
class MemorySecretStore : public SecretStore {   // tests and "do not remember" sessions
public: bool Put( const std::string &r, const std::string &s ) override { m_[r] = s; return true; } bool Get( const std::string &r, std::string &s ) const override { auto it = m_.find( r ); if ( it == m_.end() ) return false; s = it->second; return true; }
	bool Delete( const std::string &r ) override { return m_.erase( r ) > 0; } bool Has( const std::string &r ) const override { return m_.count( r ) > 0; }
private: std::map<std::string, std::string> m_; };
// File-backed store. Every value is wrapped with the same IdentityProtector the identity key uses (DPAPI in the Windows service) and written as "GLP1:<hex>".
// Without a protector Put() FAILS, unless allowPlaintext was set explicitly (then the file is written owner-only where the OS supports it and values are tagged "PLAIN:").
class ProtectedSecretStore : public SecretStore {
public:
	ProtectedSecretStore( std::string path, IdentityProtector prot, bool allowPlaintext = false ) : path_( std::move( path ) ), prot_( std::move( prot ) ), plain_( allowPlaintext ) {}
	bool Put( const std::string &ref, const std::string &secret ) override; bool Get( const std::string &ref, std::string &secret ) const override; bool Delete( const std::string &ref ) override; bool Has( const std::string &ref ) const override;
private: bool Load( std::map<std::string, std::string> &m ) const; bool Save( const std::map<std::string, std::string> &m ) const; std::string path_; IdentityProtector prot_; bool plain_;
};
// ---- TLS pin review ----------------------------------------------------------------------------------------------------------------------------------
enum class PinState { NotApplicable, Unpinned, Match, Mismatch };   // Unpinned: https endpoint, nothing pinned yet, a certificate was observed (offer to pin it)
struct PinReview { PinState state = PinState::NotApplicable; std::string message; };
PinReview ReviewPin( const Endpoint &e, const std::string &observedPinHex );
// ---- health ------------------------------------------------------------------------------------------------------------------------------------------
struct Probes {
	std::function<bool( const std::string &host, int port, int timeoutMs, int &rttMs, std::string &err )> tcp;   // reachability + round trip; may be empty (then the check reports "unknown")
	std::function<bool( const std::string &host, int port, std::string &observedPinHex, std::string &err )> tlsPin;   // optional; supplied by the platform layer
};
Probes DefaultProbes();   // tcp = a bounded GET through gl::HttpRequest (any HTTP answer counts as reachable); tlsPin is left empty
Health CheckEndpoint( const Endpoint &e, const Probes &p, int64_t nowMs, int timeoutMs = 3000 );
// ---- the store -----------------------------------------------------------------------------------------------------------------------------------------
class EndpointStore {
public:
	static constexpr size_t kMax = 32;
	EndpointStore( std::string path, SecretStore *secrets ) : path_( std::move( path ) ), secrets_( secrets ) {}
	bool Load();                                          // missing file = empty (true); damaged file is moved to <path>.bad and the list starts empty (false)
	bool Save() const;                                    // atomic
	bool Add( Endpoint e, std::string &idOut, std::string &err );          // validates, rejects duplicates (same kind+address, same name ignoring case), assigns id "ep-N"
	bool Update( const std::string &id, Endpoint e, std::string &err );    // same checks; a changed address clears the pin and its review (a pin belongs to one server)
	bool Remove( const std::string &id );                 // also deletes its secret
	int Skipped() const { return skipped_; }             // entries of the file that failed validation on the last Load (they are not kept)
	const Endpoint *Get( const std::string &id ) const; const std::vector<Endpoint> &List() const { return eps_; }
	bool SetSecret( const std::string &id, const std::string &secret, std::string &err ); bool GetSecret( const std::string &id, std::string &secret ) const; bool HasSecret( const std::string &id ) const;
	bool AcceptPin( const std::string &id, const std::string &observedPinHex, int64_t nowMs, std::string &err );   // the ONLY way a pin gets set; the caller asks the user first
	void RecordHealth( const std::string &id, const Health &h );
	std::string ExportJson() const;                       // for support: no secrets, no pins' secrets (pins are public data and are included), addresses kept (the user chose to export)
private:
	std::string path_; SecretStore *secrets_; std::vector<Endpoint> eps_; int nextId_ = 1, skipped_ = 0; bool Check( const Endpoint &e, const std::string &exceptId, std::string &err ) const;
};
}

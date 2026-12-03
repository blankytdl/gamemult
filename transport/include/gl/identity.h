// Persistent Ed25519 player identity (OpenSSL EVP). The public key is the player's GameLink ID.
// The private seed is stored in a file readable only by its owner. A host application can additionally
// install a Protector (the Windows service installs DPAPI): the seed is then stored as "GLP1:<hex of wrapped seed>",
// and a plaintext file from an older version is migrated to the protected form on first load.
#pragma once
#include <functional>
#include <string>

namespace gl {
struct IdentityProtector {
	std::function<bool( const std::string &plain, std::string &wrapped )> wrap;
	std::function<bool( const std::string &wrapped, std::string &plain )> unwrap;
};
class Identity {
public:
	static void SetProtector( IdentityProtector p );   // process-wide; call before LoadOrCreate
	Identity(); ~Identity(); Identity( const Identity & ) = delete; Identity &operator=( const Identity & ) = delete;
	bool LoadOrCreate( const std::string &path, std::string &err );
	bool CreateEphemeral();
	std::string PublicHex() const;                 // 64 hex chars
	bool Sign( const std::string &msg, std::string &sigHex ) const;
private:
	void *pkey_ = nullptr;   // EVP_PKEY*
};
// Verifies an Ed25519 signature (hex public key, hex signature) over msg.
bool VerifyEd25519( const std::string &pubHex, const std::string &msg, const std::string &sigHex );
std::string Sha256Hex( const std::string &data );
std::string ToHex( const unsigned char *d, size_t n );
}

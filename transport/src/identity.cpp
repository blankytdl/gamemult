#include <gl/identity.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#endif

namespace gl {
std::string ToHex( const unsigned char *d, size_t n ) { static const char *h = "0123456789abcdef"; std::string o; for ( size_t i = 0; i < n; i++ ) { o += h[d[i] >> 4]; o += h[d[i] & 15]; } return o; }
static bool FromHex( const std::string &s, unsigned char *out, size_t n ) { if ( s.size() != n * 2 ) return false; for ( size_t i = 0; i < n; i++ ) { unsigned v; if ( sscanf( s.substr( i * 2, 2 ).c_str(), "%2x", &v ) != 1 ) return false; out[i] = (unsigned char)v; } return true; }
std::string Sha256Hex( const std::string &data ) { unsigned char md[32]; unsigned len = 32; EVP_Digest( data.data(), data.size(), md, &len, EVP_sha256(), nullptr ); return ToHex( md, 32 ); }

bool VerifyEd25519( const std::string &pubHex, const std::string &msg, const std::string &sigHex ) {
	unsigned char pub[32], sig[64]; if ( !FromHex( pubHex, pub, 32 ) || !FromHex( sigHex, sig, 64 ) ) return false;
	EVP_PKEY *k = EVP_PKEY_new_raw_public_key( EVP_PKEY_ED25519, nullptr, pub, 32 ); if ( !k ) return false;
	EVP_MD_CTX *c = EVP_MD_CTX_new(); bool ok = EVP_DigestVerifyInit( c, nullptr, nullptr, nullptr, k ) == 1 && EVP_DigestVerify( c, sig, 64, (const unsigned char *)msg.data(), msg.size() ) == 1;
	EVP_MD_CTX_free( c ); EVP_PKEY_free( k ); return ok;
}
Identity::Identity() {}
Identity::~Identity() { if ( pkey_ ) EVP_PKEY_free( (EVP_PKEY *)pkey_ ); }
bool Identity::CreateEphemeral() { unsigned char seed[32]; if ( RAND_bytes( seed, 32 ) != 1 ) return false; if ( pkey_ ) EVP_PKEY_free( (EVP_PKEY *)pkey_ ); pkey_ = EVP_PKEY_new_raw_private_key( EVP_PKEY_ED25519, nullptr, seed, 32 ); OPENSSL_cleanse( seed, 32 ); return pkey_ != nullptr; }
static IdentityProtector gProtector;
void Identity::SetProtector( IdentityProtector p ) { gProtector = std::move( p ); }
static bool WriteSeedFile( const std::string &path, const unsigned char *seed, std::string &err ) {
	std::string line = ToHex( seed, 32 );
	if ( gProtector.wrap ) {
		std::string wrapped; if ( !gProtector.wrap( std::string( (const char *)seed, 32 ), wrapped ) || wrapped.empty() ) { err = "cannot protect the identity key"; return false; }
		line = "GLP1:" + ToHex( (const unsigned char *)wrapped.data(), wrapped.size() );
	}
	std::string tmp = path + ".tmp"; { std::ofstream out( tmp, std::ios::trunc ); if ( !out ) { err = "cannot write identity file"; return false; } out << line << "\n"; }
#ifndef _WIN32
	chmod( tmp.c_str(), 0600 );
#endif
	std::remove( path.c_str() ); if ( std::rename( tmp.c_str(), path.c_str() ) != 0 ) { err = "cannot write identity file"; return false; }
	return true;
}
bool Identity::LoadOrCreate( const std::string &path, std::string &err ) {
	unsigned char seed[32];
	std::string line;
	{ std::ifstream in( path ); if ( in ) std::getline( in, line ); }   // closed before any rewrite: Windows cannot replace a file that is still open
	bool have = false;
	if ( !line.empty() ) {
		if ( line.rfind( "GLP1:", 0 ) == 0 ) {   // protected form
			if ( !gProtector.unwrap ) { err = "the identity key is protected and no unprotect method is available"; return false; }
			std::string hex = line.substr( 5 ), wrapped; if ( hex.empty() || hex.size() % 2 || hex.size() > 4096 ) { err = "corrupt identity file"; return false; }
			for ( size_t i = 0; i < hex.size(); i += 2 ) { unsigned char b; if ( !FromHex( hex.substr( i, 2 ), &b, 1 ) ) { err = "corrupt identity file"; return false; } wrapped += (char)b; }
			std::string plain; if ( !gProtector.unwrap( wrapped, plain ) || plain.size() != 32 ) { err = "cannot unprotect the identity key (different Windows machine or user?)"; return false; }
			memcpy( seed, plain.data(), 32 ); OPENSSL_cleanse( &plain[0], plain.size() ); have = true;
		} else if ( FromHex( line, seed, 32 ) ) {
			have = true; if ( gProtector.wrap && !WriteSeedFile( path, seed, err ) ) return false;   // migrate a plaintext file from an older version
		}
	}
	if ( have ) { /* loaded */ }
	else {
		if ( RAND_bytes( seed, 32 ) != 1 ) { err = "no randomness"; return false; }
		if ( !WriteSeedFile( path, seed, err ) ) return false;
#ifndef _WIN32
		chmod( path.c_str(), 0600 );
#endif
	}
	if ( pkey_ ) EVP_PKEY_free( (EVP_PKEY *)pkey_ );
	pkey_ = EVP_PKEY_new_raw_private_key( EVP_PKEY_ED25519, nullptr, seed, 32 );
	OPENSSL_cleanse( seed, 32 );
	if ( !pkey_ ) { err = "invalid identity key"; return false; }
	return true;
}
std::string Identity::PublicHex() const { unsigned char pub[32]; size_t n = 32; if ( !pkey_ || EVP_PKEY_get_raw_public_key( (EVP_PKEY *)pkey_, pub, &n ) != 1 ) return ""; return ToHex( pub, n ); }
bool Identity::Sign( const std::string &msg, std::string &sigHex ) const {
	if ( !pkey_ ) return false; EVP_MD_CTX *c = EVP_MD_CTX_new(); unsigned char sig[64]; size_t sl = 64;
	bool ok = EVP_DigestSignInit( c, nullptr, nullptr, nullptr, (EVP_PKEY *)pkey_ ) == 1 && EVP_DigestSign( c, sig, &sl, (const unsigned char *)msg.data(), msg.size() ) == 1;
	EVP_MD_CTX_free( c ); if ( ok ) sigHex = ToHex( sig, sl ); return ok;
}
}

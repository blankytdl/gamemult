#include "netlog_crypto.h"
#include <gl/identity.h>
namespace gl::social::core {
NetCrypto OpenSslNetCrypto() { NetCrypto c; c.sha256Hex = []( const std::string &s ) { return gl::Sha256Hex( s ); }; c.verify = []( const std::string &p, const std::string &m, const std::string &s ) { return gl::VerifyEd25519( p, m, s ); }; return c; }
NetSigner SignerFor( const gl::Identity &id ) { return [&id]( const std::string &m, std::string &sig ) { return id.Sign( m, sig ); }; }
}

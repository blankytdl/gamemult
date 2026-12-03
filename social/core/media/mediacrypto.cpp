#include "mediacrypto.h"
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>
#include <cstring>
#include <memory>
namespace gl::social::media {
namespace {
struct PkeyDel { void operator()( EVP_PKEY *p ) const { EVP_PKEY_free( p ); } };
struct CtxDel { void operator()( EVP_CIPHER_CTX *p ) const { EVP_CIPHER_CTX_free( p ); } };
struct PctxDel { void operator()( EVP_PKEY_CTX *p ) const { EVP_PKEY_CTX_free( p ); } };
void Put64( uint8_t *p, uint64_t v ) { for( int i = 7; i >= 0; --i ) { p[i] = uint8_t( v ); v >>= 8; } }
uint64_t Get64( const uint8_t *p ) { uint64_t v = 0; for( int i = 0; i < 8; ++i ) v = ( v << 8 ) | p[i]; return v; }
bool Hkdf( const std::string &secret, const std::string &salt, const std::string &info, std::string &out, size_t len ) {
	std::unique_ptr<EVP_PKEY_CTX, PctxDel> c( EVP_PKEY_CTX_new_id( EVP_PKEY_HKDF, nullptr ) ); if( !c ) return false;
	out.assign( len, '\0' ); size_t ol = len;
	if( EVP_PKEY_derive_init( c.get() ) <= 0 || EVP_PKEY_CTX_set_hkdf_md( c.get(), EVP_sha256() ) <= 0 ||
	    EVP_PKEY_CTX_set1_hkdf_salt( c.get(), (const unsigned char *)salt.data(), (int)salt.size() ) <= 0 ||
	    EVP_PKEY_CTX_set1_hkdf_key( c.get(), (const unsigned char *)secret.data(), (int)secret.size() ) <= 0 ||
	    EVP_PKEY_CTX_add1_hkdf_info( c.get(), (const unsigned char *)info.data(), (int)info.size() ) <= 0 ||
	    EVP_PKEY_derive( c.get(), (unsigned char *)&out[0], &ol ) <= 0 || ol != len ) return false;
	return true;
}
}
bool NewEphemeral( Ephemeral &e ) {
	std::unique_ptr<EVP_PKEY_CTX, PctxDel> c( EVP_PKEY_CTX_new_id( EVP_PKEY_X25519, nullptr ) ); EVP_PKEY *raw = nullptr;
	if( !c || EVP_PKEY_keygen_init( c.get() ) <= 0 || EVP_PKEY_keygen( c.get(), &raw ) <= 0 ) return false;
	std::unique_ptr<EVP_PKEY, PkeyDel> k( raw ); size_t n = 32; e.priv.assign( 32, '\0' ); e.pub.assign( 32, '\0' );
	return EVP_PKEY_get_raw_private_key( k.get(), (unsigned char *)&e.priv[0], &n ) == 1 && n == 32 && ( n = 32, EVP_PKEY_get_raw_public_key( k.get(), (unsigned char *)&e.pub[0], &n ) == 1 ) && n == 32;
}
bool DeriveKeys( const std::string &myPriv, const std::string &theirPub, const std::string &callId, bool iAmLow, std::string &sendKey, std::string &recvKey ) {
	if( myPriv.size() != 32 || theirPub.size() != 32 || callId.empty() ) return false;
	std::unique_ptr<EVP_PKEY, PkeyDel> a( EVP_PKEY_new_raw_private_key( EVP_PKEY_X25519, nullptr, (const unsigned char *)myPriv.data(), 32 ) );
	std::unique_ptr<EVP_PKEY, PkeyDel> b( EVP_PKEY_new_raw_public_key( EVP_PKEY_X25519, nullptr, (const unsigned char *)theirPub.data(), 32 ) );
	if( !a || !b ) return false;
	std::unique_ptr<EVP_PKEY_CTX, PctxDel> c( EVP_PKEY_CTX_new( a.get(), nullptr ) ); if( !c || EVP_PKEY_derive_init( c.get() ) <= 0 || EVP_PKEY_derive_set_peer( c.get(), b.get() ) <= 0 ) return false;
	size_t n = 32; std::string secret( 32, '\0' ); if( EVP_PKEY_derive( c.get(), (unsigned char *)&secret[0], &n ) <= 0 || n != 32 ) return false;
	if( secret == std::string( 32, '\0' ) ) return false;                    // low-order point
	std::string lo, hi; if( !Hkdf( secret, callId, "gamelink media low->high", lo, 32 ) || !Hkdf( secret, callId, "gamelink media high->low", hi, 32 ) ) return false;
	sendKey = iAmLow ? lo : hi; recvKey = iAmLow ? hi : lo; return true;
}
bool Sealer::Init( const std::string &key, uint16_t sender ) { if( key.size() != 32 ) return false; key_ = key; sender_ = sender; seq_ = 0; ok_ = true; return true; }
bool Sealer::Seal( MediaKind kind, uint32_t ts, const uint8_t *payload, size_t n, std::string &out ) {
	if( !ok_ || n + kHeaderLen + kTagLen > kMaxDatagram || seq_ == UINT64_MAX ) return false;
	uint8_t hdr[kHeaderLen] = { kWireVersion, uint8_t( kind ), uint8_t( sender_ >> 8 ), uint8_t( sender_ ) }; Put64( hdr + 4, seq_ + 1 );
	hdr[12] = uint8_t( ts >> 24 ); hdr[13] = uint8_t( ts >> 16 ); hdr[14] = uint8_t( ts >> 8 ); hdr[15] = uint8_t( ts );
	uint8_t nonce[12] = {}; Put64( nonce + 4, seq_ + 1 );
	std::unique_ptr<EVP_CIPHER_CTX, CtxDel> c( EVP_CIPHER_CTX_new() ); int l = 0; out.assign( (const char *)hdr, kHeaderLen ); out.resize( kHeaderLen + n + kTagLen );
	unsigned char *o = (unsigned char *)&out[0] + kHeaderLen;
	if( !c || EVP_EncryptInit_ex( c.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr ) != 1 || EVP_CIPHER_CTX_ctrl( c.get(), EVP_CTRL_GCM_SET_IVLEN, 12, nullptr ) != 1 ||
	    EVP_EncryptInit_ex( c.get(), nullptr, nullptr, (const unsigned char *)key_.data(), nonce ) != 1 || EVP_EncryptUpdate( c.get(), nullptr, &l, hdr, kHeaderLen ) != 1 ||
	    ( n && EVP_EncryptUpdate( c.get(), o, &l, payload, (int)n ) != 1 ) || EVP_EncryptFinal_ex( c.get(), o + n, &l ) != 1 || EVP_CIPHER_CTX_ctrl( c.get(), EVP_CTRL_GCM_GET_TAG, 16, o + n ) != 1 ) { out.clear(); return false; }
	++seq_; return true;
}
bool Opener::Init( const std::string &key, uint16_t sender ) { if( key.size() != 32 ) return false; key_ = key; sender_ = sender; ok_ = true; any_ = false; top_ = 0; win_.reset(); return true; }
OpenResult Opener::Open( const uint8_t *d, size_t n, Header &h, std::vector<uint8_t> &payload ) {
	if( !ok_ ) return OpenResult::NotReady;
	auto fail = [&]( OpenResult r ) { ++rejected_; return r; };
	if( n < kHeaderLen + kTagLen || n > kMaxDatagram || d[0] != kWireVersion || ( d[1] != 1 && d[1] != 2 ) ) return fail( OpenResult::Malformed );
	uint16_t sender = uint16_t( ( d[2] << 8 ) | d[3] ); uint64_t seq = Get64( d + 4 ); if( sender != sender_ ) return fail( OpenResult::WrongSender ); if( seq == 0 ) return fail( OpenResult::Malformed );
	if( any_ ) {   // cheap replay/too-old rejection before spending a decrypt (the window is only advanced after the tag verifies)
		if( seq + 256 <= top_ ) return fail( OpenResult::TooOld );
		if( seq <= top_ ) { uint64_t back = top_ - seq; if( win_[back] ) return fail( OpenResult::Replay ); }
	}
	size_t pl = n - kHeaderLen - kTagLen; uint8_t nonce[12] = {}; Put64( nonce + 4, seq ); std::vector<uint8_t> tmp( pl ); int l = 0;
	std::unique_ptr<EVP_CIPHER_CTX, CtxDel> c( EVP_CIPHER_CTX_new() ); if( !c ) return fail( OpenResult::BadTag );
	uint8_t tag[16]; std::memcpy( tag, d + kHeaderLen + pl, 16 );
	if( EVP_DecryptInit_ex( c.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr ) != 1 || EVP_CIPHER_CTX_ctrl( c.get(), EVP_CTRL_GCM_SET_IVLEN, 12, nullptr ) != 1 ||
	    EVP_DecryptInit_ex( c.get(), nullptr, nullptr, (const unsigned char *)key_.data(), nonce ) != 1 || EVP_DecryptUpdate( c.get(), nullptr, &l, d, kHeaderLen ) != 1 ||
	    ( pl && EVP_DecryptUpdate( c.get(), tmp.data(), &l, d + kHeaderLen, (int)pl ) != 1 ) || EVP_CIPHER_CTX_ctrl( c.get(), EVP_CTRL_GCM_SET_TAG, 16, tag ) != 1 ||
	    EVP_DecryptFinal_ex( c.get(), tmp.data() + pl, &l ) != 1 ) return fail( OpenResult::BadTag );
	// authentic: advance the window
	if( !any_ || seq > top_ ) {
		uint64_t shift = any_ ? seq - top_ : 0;
		if( shift >= 256 ) win_.reset(); else win_ <<= (size_t)shift;
		win_.set( 0 ); top_ = seq; any_ = true;
	} else { uint64_t back = top_ - seq; win_.set( back ); }
	h.kind = MediaKind( d[1] ); h.sender = sender; h.seq = seq; h.ts = uint32_t( d[12] ) << 24 | uint32_t( d[13] ) << 16 | uint32_t( d[14] ) << 8 | d[15]; payload = std::move( tmp ); return OpenResult::Ok;
}
std::string ToHex( const std::string &raw ) { static const char *h = "0123456789abcdef"; std::string o; for( unsigned char c : raw ) { o += h[c >> 4]; o += h[c & 15]; } return o; }
bool FromHex( const std::string &hex, std::string &raw ) {
	if( hex.size() % 2 ) return false; raw.clear(); auto v = []( char c ) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
	for( size_t i = 0; i < hex.size(); i += 2 ) { int a = v( hex[i] ), b = v( hex[i + 1] ); if( a < 0 || b < 0 ) { raw.clear(); return false; } raw += char( a << 4 | b ); } return true;
}
}

// Authenticated encryption for real-time media datagrams (voice now, screen share later). Qt-free, OpenSSL only.
// Design: the two PCs agree on a fresh key per call and per pair with an ephemeral X25519 exchange whose public halves are carried in
// SIGNED control envelopes (so the peer identity is the authenticated GameLink key, never an IP address). HKDF-SHA256 derives one
// AES-256-GCM key per direction. Every datagram carries a 64-bit sequence number that is part of the nonce and the AAD; the receiver
// keeps a sliding anti-replay window. Nothing is accepted unless the tag verifies.
#pragma once
#include <bitset>
#include <cstdint>
#include <string>
#include <vector>
namespace gl::social::media {
constexpr uint8_t kWireVersion = 1;
enum class MediaKind : uint8_t { Audio = 1, Video = 2 };
constexpr size_t kHeaderLen = 16, kTagLen = 16, kMaxDatagram = 1400;       // stays below a typical 1500 byte MTU on the virtual LAN
struct Ephemeral { std::string priv, pub; };                                // raw 32-byte X25519 keys
bool NewEphemeral( Ephemeral &e );
// shared secret -> (key for packets I send, key for packets I receive). "iAmLow": my identity key sorts lower than the peer's.
bool DeriveKeys( const std::string &myPriv, const std::string &theirPub, const std::string &callId, bool iAmLow, std::string &sendKey, std::string &recvKey );
struct Header { MediaKind kind = MediaKind::Audio; uint16_t sender = 0; uint64_t seq = 0; uint32_t ts = 0; };
class Sealer {                                                              // one per (call, peer) sending direction
public:
	bool Init( const std::string &key32, uint16_t senderId );
	bool Seal( MediaKind kind, uint32_t ts, const uint8_t *payload, size_t n, std::string &datagram );   // false: too large, not initialised or sequence exhausted (re-key)
	uint64_t Sent() const { return seq_; }
private:
	std::string key_; uint16_t sender_ = 0; uint64_t seq_ = 0; bool ok_ = false;
};
enum class OpenResult { Ok, Malformed, WrongSender, Replay, TooOld, BadTag, NotReady };
class Opener {                                                              // one per (call, peer) receiving direction
public:
	bool Init( const std::string &key32, uint16_t expectSender );
	OpenResult Open( const uint8_t *d, size_t n, Header &h, std::vector<uint8_t> &payload );
	uint64_t Rejected() const { return rejected_; }
private:
	std::string key_; uint16_t sender_ = 0; bool ok_ = false, any_ = false; uint64_t top_ = 0, rejected_ = 0; std::bitset<256> win_;   // 256-packet anti-replay window (bit i = packet top-i seen)
};
std::string ToHex( const std::string &raw ); bool FromHex( const std::string &hex, std::string &raw );
}

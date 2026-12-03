// What goes over the wire between two GameLink PCs (TCP on the virtual-LAN addresses): length-prefixed frames, and signed envelopes
// so a message can be attributed to a key and cannot be altered or replayed under another id.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace gl { class Identity; }
namespace gl::social::core {
enum class FrameKind : uint8_t { Json = 1, Piece = 2 };
constexpr size_t kMaxFrame = 4u << 20;           // 4 MiB: the largest legal frame is a manifest of 16384 pieces or a 256 KiB..2 MiB piece
std::string EncodeFrame( FrameKind k, const std::string &payload );           // u32 big-endian length (kind byte + payload) | kind | payload
class FrameReader {                                                           // feed it whatever the socket gives; it returns whole frames
public:
	struct Frame { FrameKind kind; std::string payload; };
	bool Feed( const char *d, size_t n, std::vector<Frame> &out );            // false: protocol violation (too big, unknown kind): drop the connection
private:
	std::string buf_;
};
// piece frames: u8 idLen(64) | id | u32 index | data
std::string EncodePiece( const std::string &manifestId, uint32_t index, const std::string &data );
bool DecodePiece( const std::string &payload, std::string &manifestId, uint32_t &index, std::string &data );

// File control messages (JSON frames, not signed: they only carry what a peer has / asks / refuses; every piece is verified anyway)
struct FileCtl { std::string kind, id, why, mapHex; int64_t piece = 0; bool paused = false; };   // kind: "ask" (who has it? answered with "have"), "have" (mapHex), "req" (piece), "rej" (piece, why = "paused"|"missing"), "state" (paused)
std::string EncodeFileCtl( const FileCtl &c );
bool DecodeFileCtl( const std::string &json, FileCtl &c, std::string &err );

struct Envelope { std::string type, room, id, from, body, sig; int64_t ts = 0; };    // body is JSON text, kept as a string so the signature covers its exact bytes
std::string SigningString( const Envelope &e );
bool SignEnvelope( const Identity &me, Envelope &e );                         // fills from + sig
bool VerifyEnvelope( const Envelope &e, int64_t nowMs, int64_t maxSkewMs );   // maxSkewMs < 0: do not check the time (stored history)
std::string EncodeEnvelope( const Envelope &e );
bool DecodeEnvelope( const std::string &json, Envelope &e, std::string &err );
}

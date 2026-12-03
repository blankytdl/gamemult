// A file offered in a chat: name, size and the SHA-256 of every piece. The manifest id is the hash of those fields, so anyone who
// knows the id can fetch the pieces from any peer and check each one. Pieces are verified before they are written.
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>
namespace gl { struct Json; }
namespace gl::social::core {
struct Manifest {
	std::string name, id; uint64_t size = 0; uint32_t pieceSize = 262144; std::vector<std::string> pieces;   // hex SHA-256 per piece
	size_t PieceCount() const { return pieces.size(); }
	uint32_t PieceLen( size_t i ) const { uint64_t off = uint64_t( i ) * pieceSize; return off >= size ? 0 : uint32_t( std::min<uint64_t>( pieceSize, size - off ) ); }
};
constexpr size_t kMaxPieces = 16384; constexpr uint64_t kMaxFileSize = 1ull << 40;
bool BuildManifest( const std::string &path, const std::string &displayName, Manifest &out, std::string &err, uint32_t forcePieceSize = 0 );
std::string ComputeManifestId( const Manifest &m );
std::string ManifestToJson( const Manifest &m );
bool ManifestFromJson( const Json &j, Manifest &out, std::string &err );   // validates everything, recomputes the id (a stated "id" must match)
std::string SafeFileName( const std::string &name );                         // no paths, no control or reserved characters, no Windows device names
}

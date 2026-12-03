// Signed-update verification (portable; mirrors pkg/update in Go and is checked against the same vectors).
// A release is a manifest (JSON) plus a detached Ed25519 signature made offline with the release key. A client accepts it only if
// the signature matches a PINNED key, the version is strictly newer (no rollback), every file name is safe, downloads use https,
// and each file later matches its signed SHA-256 and size.
#pragma once
#include <string>
#include <vector>

namespace gl::upd {
struct File { std::string name, url, sha256; long long size = 0; };
struct Manifest { std::string version, notes, minVersion; long long released = 0; std::vector<File> files; };
bool ParseKeys( const std::string &text, std::vector<std::string> &keysHex );   // hex public keys, one per line, '#' comments
bool VerifyManifest( const std::string &manifest, const std::string &sigText, const std::vector<std::string> &pinnedHex, Manifest &out, std::string &err );
bool Newer( const std::string &current, const std::string &candidate, bool &newer );   // false: malformed version
bool CanUpdateFrom( const Manifest &m, const std::string &current );
bool HttpsOrLoopback( const std::string &url );   // http is accepted only for 127.0.0.1 / ::1 (tests)
constexpr size_t kMaxManifest = 64 * 1024; constexpr long long kMaxFile = 300ll << 20;
}

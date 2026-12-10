// Watch together (Syncplay protocol, ported to C++): helpers shared by the server, the client and the player adapters.
// Syncplay (https://syncplay.pl, Apache-2.0) is the reference for every constant and rule in social/core/watch/: see docs/WATCH-TOGETHER.md.
#pragma once
#include <cstdint>
#include <string>
namespace gl::social::core::watch {
constexpr const char *kSyncplayVersion = "1.7.7";          // announced to servers; the protocol level this port implements
constexpr int kDefaultPort = 8999;
// syncplay/constants.py (only what the port uses)
namespace K {
constexpr double kRewindThreshold = 4, kFastforwardThreshold = 5, kSlowdownThreshold = 1.5;     // user-adjustable defaults
constexpr double kMinRewind = 3, kMinFastforward = 4, kMinSlowdown = 1.3;
constexpr double kFastforwardExtra = 0.25, kFastforwardReset = 3.0, kFastforwardBehind = 1.75, kSeekThreshold = 1.0;
constexpr double kSlowdownRate = 0.95, kSlowdownReset = 0.1, kDifferentDuration = 2.5, kProtocolTimeout = 12.5;
constexpr double kServerStateInterval = 1.0, kAutoplayDelay = 3.0, kPlayerAskDelay = 0.1, kPingWeight = 0.85;
constexpr double kLastPausedDiff = 2.0, kPlaylistNextMinLength = 10, kPlaylistNextFromEnd = 5;
constexpr size_t kMaxChat = 150, kMaxUsername = 16, kMaxRoomName = 35, kMaxFilename = 250, kPlaylistMaxItems = 250, kPlaylistMaxChars = 10000;
}
double WallSeconds();                                                  // seconds since 1970 (the ping timestamps of the protocol are echoed back, so any clock works)
std::string Md5Hex( const std::string &s );                            // the protocol's server password is the MD5 of the typed password (hex)
std::string Sha256Hex12( const std::string &s );                       // first 12 hex digits: how hashed file names / sizes are compared
std::string TruncateChars( const std::string &utf8, size_t maxChars ); // by characters, never in the middle of a UTF-8 sequence
bool IsUrl( const std::string &s );
std::string UrlDecode( const std::string &s );
std::string StripFilename( const std::string &name, bool stripUrl );   // what two file names are compared on (punctuation, case of URLs...)
std::string HashFilename( const std::string &name ); std::string HashFilesize( int64_t size );
std::string LowerAscii( std::string s );
std::string FormatTime( double seconds );                              // 01:23, 1:02:03 ...
struct FileSize { int64_t n = 0; std::string hashed; };                // a peer may send the size hashed (privacy mode): then n is 0 and hashed is set
struct FileInfo { std::string name; double duration = 0; FileSize size; };
bool SameFilename( const std::string &a, const std::string &b );
bool SameFilesize( const FileSize &a, const FileSize &b );
bool SameDuration( double a, double b );
bool SameFile( const FileInfo &a, const FileInfo &b );                 // name AND size AND duration (the three checks of Syncplay)
bool IsMusicFile( const std::string &name );
// A tiny JSON writer: every message of the protocol is built with these so strings are always escaped.
std::string JQ( const std::string &s );                                // "quoted \"and\" escaped"
std::string JN( double v );                                            // a number, never NaN/inf, no needless digits
std::string JB( bool v );
}

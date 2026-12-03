// Game detection (portable): finds installed games in Steam libraries and in folders the player added, classifies
// them (Steamworks / classic LAN / blocked by anti-cheat) and suggests a networking profile. Pure file-system code.
#pragma once
#include <gl/vlan.h>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace gl::games {
namespace fs = std::filesystem;
struct GameEntry {
	std::string id;            // stable: "steam:<appid>" or "dir:<sha-prefix of path>"
	std::string title, dir, exe;       // exe: best guess at the main executable (full path, may be empty)
	std::string category;      // "steamworks" (needs the Goldberg swap) | "lan" (classic LAN/IP game) | "blocked" (anti-cheat: GameLink will not touch it)
	std::string profileId;     // matching networking profile, or empty
	uint32_t appId = 0;
	std::vector<std::string> blockers;
	bool emulated = false;     // GameLink's Goldberg files are currently installed in it
};
// "path" entries of Steam's libraryfolders.vdf (Valve KeyValues text).
std::vector<std::string> ParseLibraryFolders( const std::string &vdf );
// Best profile for a game title ("" when none is a convincing match). Words, not substrings, so "Age of Empires II"
// does not match "Age of Empires".
std::string MatchProfile( const std::string &title, const std::map<std::string, vlan::Profile> &profiles );
// steamRoots: Steam install dirs or library dirs (containing steamapps/). looseDirs: single game folders added by the player.
std::vector<GameEntry> Detect( const std::vector<std::string> &steamRoots, const std::vector<std::string> &looseDirs, const std::map<std::string, vlan::Profile> &profiles );
// Executables of a game, best first (looks a few folders deep: games often keep the real exe in bin/ or Binaries/Win64/).
std::vector<std::string> FindExes( const fs::path &gameDir, const std::string &title, size_t maxN = 8 );
std::string GuessExe( const fs::path &gameDir, const std::string &title );   // FindExes()[0] or empty
}

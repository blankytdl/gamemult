// GameLink Steamworks compatibility manager: automatically (no user input beyond enabling the game)
// installs / updates / removes the Goldberg (GBE, LGPL-3.0) steam_api DLL and its steam_settings for a
// game, keeping every change reversible. GBE itself stays a separate, replaceable DLL.
//
// It will NOT: touch games with a detected anti-cheat, overwrite another emulator's setup, remove
// DRM, or modify anything outside the game folder it was pointed at.
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace gl::compat {
namespace fs = std::filesystem;

enum class Arch { Unknown, X86, X64 };
Arch PeArch( const fs::path &file );

// One steam_api(64).dll found in the game and what sits next to it.
struct Target {
	fs::path dll;            // relative to root
	Arch arch = Arch::Unknown;
	bool gbe = false;        // already a Goldberg/GBE build (not the original Valve DLL)
	bool foreign = false;    // another emulator family (SmartSteamEmu, ALI213 ...): never touched
	fs::path settingsDir;    // relative to root: the EXISTING settings folder whatever its letter case (steam_settings / Steam_Settings ...), else the planned steam_settings
	bool settingsExists = false;
};
struct GameScan {
	fs::path root;
	std::vector<Target> targets;           // same order as steamApiDlls
	bool adoptable = false;                // every DLL is a plain GBE build and nothing blocks: GameLink can configure it in place (name, Steam ID, LAN peers) without replacing anything
	std::string layout;                    // "unity" (<Game>_Data/Plugins/...), "next to the game", "nested" - for the log / UI
	std::vector<fs::path> steamApiDlls;   // relative to root
	std::vector<std::string> blockers;    // detected anti-cheat / protections (we refuse to modify)
	std::optional<uint32_t> appId;
	bool alreadyEmulated = false;         // another emulator (or GBE not installed by us) is present
	std::vector<std::string> notes;
};
GameScan Scan( const fs::path &gameDir );

struct InstallRequest {
	fs::path gameDir;
	fs::path gbeDir;                       // contains x64/steam_api64.dll and x86/steam_api.dll (the bundled GBE)
	std::string gbeVersion;                // recorded in the manifest
	std::string playerName;                // GameLink player name (sanitised)
	std::string playerPublicHex;           // GameLink identity; a local SteamID64 is derived from it
	std::optional<uint32_t> appId;         // override; otherwise detected
	std::vector<std::string> broadcastPeers; // virtual-LAN peer/broadcast addresses for custom_broadcasts.txt
	std::function<bool( const std::string & )> failpoint; // tests only: return true to simulate a crash at a step
};

struct Result { bool ok = false; std::string error; std::vector<std::string> actions; std::string mode;   /* "swap" = original DLL replaced by the bundled GBE; "adopt" = an existing GBE was configured in place */ };

enum class State { NotInstalled, Installed, GameUpdated, Interrupted };
State GetState( const fs::path &gameDir );

Result Install( const InstallRequest &req );   // idempotent
Result Restore( const fs::path &gameDir );     // exact undo; never clobbers files the game updated
Result Recover( const fs::path &gameDir );     // roll back an interrupted install

std::string SteamId64FromPublicKey( const std::string &publicHex );
std::string SanitizeName( const std::string &name );
// Surgical INI edit used for configs.user.ini: sets key under [section], keeps every other line, comment and the file's line endings. Exposed for tests.
std::string IniSet( const std::string &content, const std::string &section, const std::string &key, const std::string &value );
std::optional<std::string> IniGet( const std::string &content, const std::string &section, const std::string &key );
// Port of GBE tools/generate_interfaces (LGPL-3.0): interface version strings found in a steam_api dll.
std::vector<std::string> FindSteamInterfaces( const std::string &dllContents );
}

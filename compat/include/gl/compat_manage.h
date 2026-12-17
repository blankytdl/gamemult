// Management layer on top of gl::compat (WIP13): preflight, verification, settings snapshots, compatibility reports, a local per-game database and an operation log.
// Qt-free. Nothing here installs or removes a game DLL by itself; Install/Restore/Recover in compat.h stay the only functions that do.
// Written without being run (no compiler beyond a syntax check): see docs/WIP13-HANDOFF.md.
#pragma once
#include <gl/compat.h>
#include <map>
namespace gl::compat {
// ---- preflight: everything that can be checked BEFORE touching a game, so a refusal comes with a reason ----------------------------------------------
enum class Severity { Info, Warn, Block };
struct Issue { Severity sev = Severity::Info; std::string code, message; };
struct PreflightReport {
	bool canInstall = false; State state = State::NotInstalled; GameScan scan; std::vector<Issue> issues;
	uint64_t freeBytes = 0, neededBytes = 0;   // disk space on the game's volume, and what an install needs (2x the DLLs plus a margin)
};
// Blocks: folder missing, anti-cheat, another emulator, no steam_api dll, unknown architecture, no matching bundled GBE dll, folder not writable, too little disk space.
// Warns: an interrupted install (it is rolled back first), a game update since the install, unknown AppID. gbeDir may be empty (then only the game side is checked).
PreflightReport RunPreflight( const fs::path &gameDir, const fs::path &gbeDir );
// ---- verification of an installed game -------------------------------------------------------------------------------------------------------------
struct FileCheck { std::string rel, status; };   // ok | replaced-by-game-update | missing | backup-missing | invalid-path
struct VerifyReport { bool installed = false, healthy = false; std::string gbe; std::vector<FileCheck> files; std::vector<std::string> missingSettings; };
VerifyReport VerifyInstall( const fs::path &gameDir );   // read-only; healthy = installed, every DLL is the one we put there with its backup present, every settings file exists
// ---- snapshots of the GameLink-created settings (steam_settings files + the record), kept inside <game>/.gamelink/backups ---------------------------
// The original game DLLs are already backed up next to themselves (<name>.gamelink-orig) by Install; a snapshot is for the small text files in steam_settings.
struct BackupInfo { std::string id; int64_t createdMs = 0; int files = 0; };
Result CreateBackup( const fs::path &gameDir, std::string *idOut, int64_t nowMs, int keep = 5 );   // keeps the newest `keep`, deletes older ones
std::vector<BackupInfo> ListBackups( const fs::path &gameDir );                                  // newest first
Result RestoreBackup( const fs::path &gameDir, const std::string &id );                          // verifies every stored hash first; writes only files the record says GameLink created
// ---- the user's own Goldberg build (WIP19) -------------------------------------------------------------------------------------------------------------
// A folder the user chose that holds their own steam_api64.dll (x64) and/or steam_api.dll (x86): in the folder itself, or in x64/ and x86/ below it (searched 3 levels deep;
// if more than one candidate per architecture exists the folder is ambiguous and refused). Every file must be a PE of the architecture its name promises, and a Goldberg/GBE build
// (not Valve's original, not another emulator family). Nothing is copied or installed here; StageGbe lays validated files out the way Install() expects (x64/steam_api64.dll, x86/steam_api.dll).
struct GbeFileInfo { bool present = false; fs::path path; Arch arch = Arch::Unknown; uint64_t size = 0; std::string sha256, build; };   // build: the version/identity string found inside the DLL, "" if none
struct GbeCheck {
	bool ok = false; std::string error;                 // ok = usable for at least one architecture and nothing is wrong with what was found
	GbeFileInfo x64, x86; std::string summary;          // summary: one line for the UI, e.g. "x64 + x86, gbe_fork 2024-07-xx"
	std::string cpu = "unknown";                        // GameLink cannot prove a third-party DLL runs on a CPU without AVX2; this stays "unknown" (never "ok") without evidence
	std::vector<Issue> issues;
};
GbeCheck CheckGbeDir( const fs::path &dir );
Result StageGbe( const GbeCheck &check, const fs::path &stagingDir );   // copies the validated files into stagingDir/x64 and stagingDir/x86 (re-checking architecture and hash); never touches a game
std::string GbeCheckToJson( const GbeCheck &c );
// ---- reports and the local database --------------------------------------------------------------------------------------------------------------
struct CompatReport { std::string title, gameDir, verdict, gbe; uint32_t appId = 0; int64_t at = 0; std::vector<Issue> issues; };   // verdict: ready | blocked | installed | needs-attention
CompatReport BuildReport( const std::string &title, const fs::path &gameDir, const fs::path &gbeDir, int64_t nowMs );
std::string RedactPath( const std::string &p );           // C:\Users\<name>\... and /home/<name>/... become <home>/...
std::string ReportToJson( const CompatReport &r, bool redact );
bool ReportFromJson( const std::string &json, CompatReport &out );
class CompatDb {
public:
	explicit CompatDb( fs::path file ) : file_( std::move( file ) ) {}
	bool Load();                                         // a missing file is an empty database (true); a corrupt one is kept aside as .bad and treated as empty (false)
	bool Save() const;                                   // atomic (temp file + rename)
	void Put( const CompatReport &r ) { rows_[r.gameDir] = r; }
	const CompatReport *Find( const std::string &gameDir ) const { auto it = rows_.find( gameDir ); return it == rows_.end() ? nullptr : &it->second; }
	bool Remove( const std::string &gameDir ) { return rows_.erase( gameDir ) > 0; }
	std::vector<CompatReport> All() const { std::vector<CompatReport> v; for ( auto &kv : rows_ ) v.push_back( kv.second ); return v; }
	size_t size() const { return rows_.size(); }
private:
	fs::path file_; std::map<std::string, CompatReport> rows_;
};
// ---- operation log: append-only JSON lines, size-capped, shared by the compatibility manager and the endpoint / troubleshooting tools -------------------
struct LogEntry { int64_t at = 0; std::string op, subject, detail; bool ok = true; };
class OpLog {
public:
	explicit OpLog( fs::path file, size_t maxBytes = 512 * 1024 ) : file_( std::move( file ) ), max_( maxBytes ) {}
	bool Append( const LogEntry &e );                    // when the file would exceed maxBytes it is moved to <file>.1 (one generation kept) and a new one is started
	std::vector<LogEntry> Tail( size_t n ) const;        // newest last; unparsable lines are skipped
private:
	fs::path file_; size_t max_;
};
}

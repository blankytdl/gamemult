// Settings schema for the Settings centre (WIP12b). Qt-free so it is unit-tested without a GUI.
// It works on the SAME settings.json layout the chat already writes (flat keys + "overlay":{gaming,voice}); it adds:
//   * a "version" stamp and explicit migration (a file without it is version 1 = the WIP12 layout),
//   * clamping/validation of every known key (a wrong type or out-of-range value falls back to the default, never crashes),
//   * per-section Reset and Reset all (a reset REMOVES the keys, so the loader's own defaults apply; unknown data such as
//     "saved" and "peerVolume" is never touched),
//   * Export / Import of preferences (only keys marked portable: no device ids, no file paths, no window positions; import is strict:
//     an out-of-range value is rejected and reported, not silently clamped),
//   * crash-safe save (write temp, flush, replace) and load with a .bak fallback.
// Wired into NodeBackend / SettingsDialog in WIP12e (written without a Qt build, see docs/WIP12-HANDOFF.md section 0d).
#pragma once
#include <gl/json.h>
#include <string>
#include <vector>
namespace gl::social::core {
constexpr int kSettingsVersion = 2;   // 1 = WIP12 (no version key), 2 = adds "version" and an explicit shareMaxRes
enum class SType { Bool, Int, Str, Obj };
struct SettingDef { const char *path; const char *section; SType type; double def, min, max; bool portable; };
const std::vector<SettingDef> &SettingsSchema();
std::vector<std::string> SettingsSections();     // profile, voice, share, cache, transfers, chat, overlay

struct SettingsReport { std::vector<std::string> fixed, rejected, ignored; std::string error; };   // paths, in the order met
// Brings any older file up to kSettingsVersion in place. False (and error set) when the file is NEWER than this build: the caller must then
// NOT rewrite it (a downgrade would silently drop the newer keys).
bool MigrateSettings( Json &root, SettingsReport &rep );
// Clamps / drops invalid known keys in place; unknown keys are kept. Every correction is listed in rep.fixed.
void NormalizeSettings( Json &root, SettingsReport &rep );
bool ResetSection( Json &root, const std::string &section );   // false: unknown section
void ResetAllSettings( Json &root );                           // every schema key; "saved"/"peerVolume"/"version" stay
std::string ExportPreferences( const Json &root, const std::vector<std::string> &sections = {} );   // empty = every section
bool ImportPreferences( Json &root, const std::string &text, SettingsReport &rep );                  // all-or-nothing: on false root is unchanged
std::string SerializeSettings( const Json &root );             // deterministic (sorted keys), valid JSON
bool SaveSettingsFile( const std::string &path, const Json &root, std::string &err );   // temp file + replace; keeps the previous file as path + ".bak"
bool LoadSettingsFile( const std::string &path, Json &root, SettingsReport &rep );      // main file, else .bak (noted in rep.fixed); missing file = empty root, true
Json *JsonAt( Json &root, const std::string &dotted, bool create );
const Json *JsonAt( const Json &root, const std::string &dotted );
}

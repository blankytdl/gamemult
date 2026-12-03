// Signed-update client of the native window (WinHTTP + the portable manifest verifier in transport/src/update.cpp).
#pragma once
#include <string>
struct UpdateInfo { bool available = false; std::string version, notes, fileName, url, sha256; long long size = 0; };
bool UpdatesConfigured();                                                        // a release key is pinned in this build
bool CheckForUpdate( const std::string &manifestUrl, const std::string &current, UpdateInfo &out, std::string &err );
bool DownloadUpdate( const UpdateInfo &u, std::wstring &path, std::string &err);  // verified size and SHA-256 before it appears under its final name

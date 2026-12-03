// WinHTTP side of the signed-update client: fetches the manifest and signature, verifies them with the portable verifier
// (gl::upd), and downloads the installer with a size cap and a SHA-256 check before it gets its final name.
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <openssl/evp.h>
#include <gl/update.h>
#include "update_client.h"
#include "pinned_keys.inc"   // generated from gui/pinned_keys.txt by CMake

using namespace gl;
static std::vector<std::string> Pinned() { std::vector<std::string> k; if ( !upd::ParseKeys( kPinnedKeys, k ) ) k.clear(); return k; }
bool UpdatesConfigured() { return !Pinned().empty(); }
static std::wstring W( const std::string &s ) { int n = MultiByteToWideChar( CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0 ); std::wstring w( n, 0 ); MultiByteToWideChar( CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n ); return w; }

// Streams the body to `sink`; at most `limit` bytes. Returns an error text, or "" on success.
template <class Sink> static std::string Get( const std::string &url, long long limit, Sink sink ) {
	if ( !upd::HttpsOrLoopback( url ) ) return "https is required";
	std::wstring wu = W( url ); URL_COMPONENTS uc{}; uc.dwStructSize = sizeof( uc ); wchar_t host[256], path[2048]; uc.lpszHostName = host; uc.dwHostNameLength = 256; uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048; uc.dwExtraInfoLength = (DWORD)-1;
	if ( !WinHttpCrackUrl( wu.c_str(), 0, 0, &uc ) ) return "bad address";
	std::wstring target = std::wstring( path, uc.dwUrlPathLength ) + std::wstring( uc.lpszExtraInfo ? uc.lpszExtraInfo : L"", uc.dwExtraInfoLength == (DWORD)-1 ? 0 : uc.dwExtraInfoLength );
	HINTERNET s = WinHttpOpen( L"GameLink-Updater/1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0 ); if ( !s ) return "cannot start the network session";
	WinHttpSetTimeouts( s, 10000, 10000, 30000, 60000 ); std::string err;
	HINTERNET c = WinHttpConnect( s, std::wstring( host, uc.dwHostNameLength ).c_str(), uc.nPort, 0 ), r = c ? WinHttpOpenRequest( c, L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0 ) : nullptr;
	if ( !r ) err = "cannot connect";
	else if ( !WinHttpSendRequest( r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0 ) || !WinHttpReceiveResponse( r, nullptr ) ) err = "cannot reach the update server";
	else {
		DWORD code = 0, sz = sizeof( code ); WinHttpQueryHeaders( r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &sz, nullptr );
		if ( code != 200 ) err = "the update server answered HTTP " + std::to_string( code );
		else { long long total = 0; char buf[16384]; DWORD n; while ( WinHttpReadData( r, buf, sizeof( buf ), &n ) && n ) { total += n; if ( total > limit ) { err = "response too large"; break; } if ( !sink( buf, n ) ) { err = "cannot store the download"; break; } } }
	}
	if ( r ) WinHttpCloseHandle( r ); if ( c ) WinHttpCloseHandle( c ); WinHttpCloseHandle( s ); return err;
}

bool CheckForUpdate( const std::string &url, const std::string &current, UpdateInfo &out, std::string &err ) {
	std::string manifest, sig; auto keys = Pinned(); if ( keys.empty() ) { err = "updates are disabled: no release key is configured"; return false; }
	if ( !( err = Get( url, upd::kMaxManifest, [&]( const char *b, DWORD n ) { manifest.append( b, n ); return true; } ) ).empty() ) { err = "manifest: " + err; return false; }
	if ( !( err = Get( url + ".sig", 1024, [&]( const char *b, DWORD n ) { sig.append( b, n ); return true; } ) ).empty() ) { err = "signature: " + err; return false; }
	upd::Manifest m; if ( !upd::VerifyManifest( manifest, sig, keys, m, err ) ) return false;
	bool newer = false; if ( !upd::Newer( current, m.version, newer ) ) { err = "bad version"; return false; }
	out = UpdateInfo(); if ( !newer ) return true;   // verified, but nothing newer (also covers a server offering an older build)
	if ( !upd::CanUpdateFrom( m, current ) ) { err = "this version is too old to update directly; install " + m.version + " manually"; return false; }
	out.available = true; out.version = m.version; out.notes = m.notes; out.fileName = m.files[0].name; out.url = m.files[0].url; out.sha256 = m.files[0].sha256; out.size = m.files[0].size; return true;
}

bool DownloadUpdate( const UpdateInfo &u, std::wstring &path, std::string &err ) {
	wchar_t tmp[MAX_PATH]; GetTempPathW( MAX_PATH, tmp ); std::wstring dir = std::wstring( tmp ) + L"gamelink-update-" + std::to_wstring( GetCurrentProcessId() ) + L"-" + std::to_wstring( GetTickCount() ); CreateDirectoryW( dir.c_str(), nullptr );
	std::wstring part = dir + L"\\download.part", final = dir + L"\\" + W( u.fileName );
	HANDLE h = CreateFileW( part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr ); if ( h == INVALID_HANDLE_VALUE ) { err = "cannot create the download file"; return false; }
	EVP_MD_CTX *md = EVP_MD_CTX_new(); EVP_DigestInit_ex( md, EVP_sha256(), nullptr ); long long total = 0;
	err = Get( u.url, u.size, [&]( const char *b, DWORD n ) { DWORD w; EVP_DigestUpdate( md, b, n ); total += n; return WriteFile( h, b, n, &w, nullptr ) && w == n; } ); CloseHandle( h );
	unsigned char d[32]; unsigned dl = 0; EVP_DigestFinal_ex( md, d, &dl ); EVP_MD_CTX_free( md );
	auto bad = [&]( const std::string &e ) { DeleteFileW( part.c_str() ); RemoveDirectoryW( dir.c_str() ); err = e; return false; };
	if ( !err.empty() ) return bad( err ); if ( total != u.size ) return bad( "size " + std::to_string( total ) + ", expected " + std::to_string( u.size ) );
	static const char *hx = "0123456789abcdef"; std::string got; for ( unsigned i = 0; i < dl; i++ ) { got += hx[d[i] >> 4]; got += hx[d[i] & 15]; }
	std::string want = u.sha256; for ( auto &c : want ) c = (char)tolower( (unsigned char)c ); if ( got != want ) return bad( "SHA-256 does not match the signed manifest" );
	if ( !MoveFileExW( part.c_str(), final.c_str(), MOVEFILE_REPLACE_EXISTING ) ) return bad( "cannot store the installer" );
	path = final; return true;
}

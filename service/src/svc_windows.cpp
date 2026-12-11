// GameLink Windows service: runs as LocalSystem (needed to create the Wintun adapter and set its address),
// exposes the control pipe \\.\pipe\GameLinkControl to the UI, and delegates everything else to gl::svc::ServiceCore.
//   gamelink-svc.exe            started by the Service Control Manager
//   gamelink-svc.exe --console  run in the foreground (needs an elevated prompt; Ctrl+C stops)
//   gamelink-svc.exe --install [--allow-all-users] | --uninstall   register/remove the service (needs elevation)
// Control pipe: local clients only (PIPE_REJECT_REMOTE_CLIENTS); access for SYSTEM, Administrators and ONE user:
// the account that ran --install (recorded in HKLM\SOFTWARE\GameLink\PipeUserSid), or every interactive user when
// installed with --allow-all-users. Game-folder changes are made while impersonating that caller, never as SYSTEM. Requests are newline-delimited JSON, at most 64 KB each (see service_core.h).
#ifdef _WIN32
#include <gl/service_core.h>
#include <gl/wintun_adapter.h>
#include <gl/firewall.h>
#include <gl/identity.h>
#include <gl/games.h>
#include <gl/netaddr.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <sddl.h>
#include <wincrypt.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <winhttp.h>
#include <wincrypt.h>

using namespace gl;
static const wchar_t *kServiceName = L"GameLinkSvc";
static const wchar_t *kPipeName = L"\\\\.\\pipe\\GameLinkControl";
static const size_t kMaxRequest = 64 * 1024;
static const int kMaxClients = 8;

static std::string Narrow( const std::wstring &w ) { if ( w.empty() ) return ""; int n = WideCharToMultiByte( CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr ); std::string s( n, 0 ); WideCharToMultiByte( CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr ); return s; }

static size_t LastPathSeparator( const std::wstring &s ) { for ( size_t i = s.size(); i > 0; --i ) if ( s[i - 1] == L'\\' || s[i - 1] == L'/' ) return i - 1; return std::wstring::npos; }
static bool NeedsWindowsQuoting( const std::wstring &s ) { for ( wchar_t c : s ) if ( c == L' ' || c == L'\t' || c == L'"' ) return true; return false; }
static std::wstring ExeDir() { wchar_t p[MAX_PATH * 2]; DWORD n = GetModuleFileNameW( nullptr, p, (DWORD)( sizeof( p ) / sizeof( p[0] ) ) ); std::wstring s( p, n ); size_t i = LastPathSeparator( s ); return i == std::wstring::npos ? L"." : s.substr( 0, i ); }

// ---- data directory (identity + log), readable only by SYSTEM and Administrators ----
static std::wstring DataDir() {
	wchar_t pd[MAX_PATH]; DWORD n = GetEnvironmentVariableW( L"ProgramData", pd, MAX_PATH ); std::wstring base = n && n < MAX_PATH ? pd : L"C:\\ProgramData";
	std::wstring dir = base + L"\\GameLink";
	SECURITY_ATTRIBUTES sa{ sizeof( sa ), nullptr, FALSE }; PSECURITY_DESCRIPTOR sd = nullptr;
	if ( ConvertStringSecurityDescriptorToSecurityDescriptorW( L"D:P(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)", SDDL_REVISION_1, &sd, nullptr ) ) { sa.lpSecurityDescriptor = sd; CreateDirectoryW( dir.c_str(), &sa ); LocalFree( sd ); }
	else CreateDirectoryW( dir.c_str(), nullptr );
	return dir;
}
static std::mutex gLogMu; static std::wstring gLogPath; static bool gConsole = false;
static void Log( const std::string &line ) {
	SYSTEMTIME t; GetLocalTime( &t ); char ts[40]; snprintf( ts, sizeof( ts ), "%04d-%02d-%02d %02d:%02d:%02d ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond );
	std::string l = std::string( ts ) + line + "\r\n";
	std::lock_guard<std::mutex> g( gLogMu ); if ( gConsole ) fputs( l.c_str(), stderr );
	if ( gLogPath.empty() ) return;
	WIN32_FILE_ATTRIBUTE_DATA a; if ( GetFileAttributesExW( gLogPath.c_str(), GetFileExInfoStandard, &a ) && a.nFileSizeLow > 1024 * 1024 ) MoveFileExW( gLogPath.c_str(), ( gLogPath + L".old" ).c_str(), MOVEFILE_REPLACE_EXISTING );   // simple size cap
	HANDLE h = CreateFileW( gLogPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
	if ( h != INVALID_HANDLE_VALUE ) { DWORD w; WriteFile( h, l.data(), (DWORD)l.size(), &w, nullptr ); CloseHandle( h ); }
}

// ---- registry: the one user allowed on the pipe ----
static std::wstring ReadRegString( HKEY root, const wchar_t *sub, const wchar_t *name, REGSAM view = 0 ) {
	HKEY k; if ( RegOpenKeyExW( root, sub, 0, KEY_READ | view, &k ) != ERROR_SUCCESS ) return L"";
	wchar_t buf[1024]; DWORD sz = sizeof( buf ) - sizeof( wchar_t ), type = 0; std::wstring out;
	if ( RegQueryValueExW( k, name, nullptr, &type, (BYTE *)buf, &sz ) == ERROR_SUCCESS && type == REG_SZ ) { buf[sz / sizeof( wchar_t )] = 0; out = buf; }
	RegCloseKey( k ); return out;
}
static std::wstring CurrentUserSid() {
	HANDLE tok; if ( !OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &tok ) ) return L"";
	DWORD n = 0; GetTokenInformation( tok, TokenUser, nullptr, 0, &n ); std::vector<BYTE> b( n ); std::wstring out;
	if ( n && GetTokenInformation( tok, TokenUser, b.data(), n, &n ) ) { LPWSTR s = nullptr; if ( ConvertSidToStringSidW( ( (TOKEN_USER *)b.data() )->User.Sid, &s ) ) { out = s; LocalFree( s ); } }
	CloseHandle( tok ); return out;
}
static bool ValidSidString( const std::wstring &s ) { PSID sid = nullptr; if ( s.size() > 184 || s.compare( 0, 4, L"S-1-" ) != 0 || !ConvertStringSidToSidW( s.c_str(), &sid ) ) return false; LocalFree( sid ); return true; }

// ---- DPAPI (machine scope): the identity key file is unreadable on any other machine and not stored in clear ----
static bool DpapiWrap( const std::string &plain, std::string &wrapped ) {
	DATA_BLOB in{ (DWORD)plain.size(), (BYTE *)plain.data() }, ent{ 20, (BYTE *)"GameLink identity v1" }, out{};
	if ( !CryptProtectData( &in, L"GameLink identity", &ent, nullptr, nullptr, CRYPTPROTECT_LOCAL_MACHINE | CRYPTPROTECT_UI_FORBIDDEN, &out ) ) return false;
	wrapped.assign( (char *)out.pbData, out.cbData ); LocalFree( out.pbData ); return true;
}
static bool DpapiUnwrap( const std::string &wrapped, std::string &plain ) {
	DATA_BLOB in{ (DWORD)wrapped.size(), (BYTE *)wrapped.data() }, ent{ 20, (BYTE *)"GameLink identity v1" }, out{};
	if ( !CryptUnprotectData( &in, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out ) ) return false;
	plain.assign( (char *)out.pbData, out.cbData ); SecureZeroMemory( out.pbData, out.cbData ); LocalFree( out.pbData ); return true;
}

// ---- Steam libraries (registry + libraryfolders.vdf); SYSTEM has no HKCU, so the machine-wide key is used ----
static std::vector<std::string> FindSteamRoots() {
	std::vector<std::string> out; std::wstring dir = ReadRegString( HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath" );
	if ( dir.empty() ) dir = ReadRegString( HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath", KEY_WOW64_64KEY );
	if ( dir.empty() ) return out;
	out.push_back( Narrow( dir ) );
	std::string vdf = Narrow( dir + L"\\steamapps\\libraryfolders.vdf" ); std::ifstream f( std::filesystem::path( dir + L"\\steamapps\\libraryfolders.vdf" ), std::ios::binary );
	if ( f ) { std::stringstream ss; ss << f.rdbuf(); for ( auto &l : games::ParseLibraryFolders( ss.str() ) ) if ( std::find( out.begin(), out.end(), l ) == out.end() ) out.push_back( l ); }
	return out;
}

// The pipe client whose request this thread is serving (for impersonation).
static thread_local HANDLE tlsClientPipe = nullptr;

// ---- built-in host server (gamelink-server.exe) ----
static std::wstring Widen( const std::string &s ) { if ( s.empty() ) return L""; int n = MultiByteToWideChar( CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0 ); std::wstring w( n, 0 ); MultiByteToWideChar( CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n ); return w; }
// CommandLineToArgvW-compatible quoting (the arguments are ports and host:port, but the exe path may contain spaces).
static std::wstring QuoteArg( const std::wstring &a ) {
	if ( !a.empty() && !NeedsWindowsQuoting( a ) ) return a;
	std::wstring o = L"\""; size_t bs = 0;
	for ( wchar_t c : a ) { if ( c == L'\\' ) { bs++; continue; } if ( c == L'"' ) { o.append( bs * 2 + 1, L'\\' ); o += c; } else { o.append( bs, L'\\' ); o += c; } bs = 0; }
	o.append( bs * 2, L'\\' ); return o + L"\"";
}
// The server runs in a job object that kills it when the job handle closes, so it can never outlive the service (crash included).
struct JobChild : svc::ChildProcess {
	HANDLE job = nullptr, proc = nullptr; std::wstring logPath;
	std::string LogTail() override {   // the last ~500 bytes of what the server printed (its flags errors, "address already in use", ...)
		HANDLE h = CreateFileW( logPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr ); if ( h == INVALID_HANDLE_VALUE ) return "";
		LARGE_INTEGER sz{}; GetFileSizeEx( h, &sz ); LONGLONG off = sz.QuadPart > 500 ? sz.QuadPart - 500 : 0; LARGE_INTEGER p; p.QuadPart = off; SetFilePointerEx( h, p, nullptr, FILE_BEGIN );
		char b[512]; DWORD n = 0; ReadFile( h, b, 500, &n, nullptr ); CloseHandle( h ); std::string s( b, n ); for ( auto &c : s ) if ( c == '\r' || c == '\n' || c == '\t' ) c = ' ';
		size_t a = s.find_first_not_of( ' ' ), z = s.find_last_not_of( ' ' ); return a == std::string::npos ? "" : s.substr( a, z - a + 1 ); }
	~JobChild() override { Kill(); }
	bool Alive() override { return proc && WaitForSingleObject( proc, 0 ) == WAIT_TIMEOUT; }
	void Kill() override {
		if ( job ) { TerminateJobObject( job, 1 ); CloseHandle( job ); job = nullptr; }
		if ( proc ) { WaitForSingleObject( proc, 3000 ); CloseHandle( proc ); proc = nullptr; }
	}
};
// The service is LocalSystem; a network-facing server must NOT be. It is started with the token of the user who pressed Host
// (the pipe client being served on this thread), hidden, with the exe's folder as working directory. No client = refuse.
static std::unique_ptr<svc::ChildProcess> SpawnServer( const std::vector<std::string> &argv, std::string &err ) {
	if ( argv.empty() ) { err = "no program"; return nullptr; }
	if ( !tlsClientPipe ) { err = "cannot tell which user is hosting"; return nullptr; }
	HANDLE imp = nullptr, primary = nullptr;
	if ( !ImpersonateNamedPipeClient( tlsClientPipe ) ) { err = "cannot verify the calling user"; return nullptr; }
	bool got = OpenThreadToken( GetCurrentThread(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, TRUE, &imp ) != 0; RevertToSelf();
	if ( !got ) { err = "cannot read the calling user's token"; return nullptr; }
	bool dup = DuplicateTokenEx( imp, TOKEN_ALL_ACCESS, nullptr, SecurityImpersonation, TokenPrimary, &primary ) != 0; CloseHandle( imp );
	if ( !dup ) { err = "cannot prepare the server's token"; return nullptr; }
	std::wstring exe = Widen( argv[0] ), cmd = QuoteArg( exe ); for ( size_t i = 1; i < argv.size(); i++ ) cmd += L" " + QuoteArg( Widen( argv[i] ) );
	std::wstring dir = exe.substr( 0, LastPathSeparator( exe ) );
	auto child = std::make_unique<JobChild>();
	child->job = CreateJobObjectW( nullptr, nullptr ); if ( !child->job ) { CloseHandle( primary ); err = "cannot create the server's job object"; return nullptr; }
	JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{}; li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
	if ( !SetInformationJobObject( child->job, JobObjectExtendedLimitInformation, &li, sizeof( li ) ) ) { CloseHandle( primary ); err = "cannot configure the server's job object"; return nullptr; }
	// Output goes to <ProgramData>\GameLink\server.log (the service opens it; the child only inherits those two handles, nothing else of the service).
	child->logPath = DataDir() + L"\\server.log"; SECURITY_ATTRIBUTES sa{ sizeof( sa ), nullptr, TRUE };
	HANDLE logH = CreateFileW( child->logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr ), nulH = CreateFileW( L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr );
	STARTUPINFOEXW si{}; si.StartupInfo.cb = sizeof( si ); si.StartupInfo.dwFlags = STARTF_USESHOWWINDOW; si.StartupInfo.wShowWindow = SW_HIDE; si.StartupInfo.lpDesktop = const_cast<LPWSTR>( L"winsta0\\default" );
	HANDLE inherit[2] = { nulH, logH }; SIZE_T asz = 0; std::vector<BYTE> abuf; bool haveList = false, useStd = logH != INVALID_HANDLE_VALUE && nulH != INVALID_HANDLE_VALUE;
	if ( useStd ) {
		InitializeProcThreadAttributeList( nullptr, 1, 0, &asz ); abuf.resize( asz ); si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)abuf.data();
		haveList = InitializeProcThreadAttributeList( si.lpAttributeList, 1, 0, &asz ) && UpdateProcThreadAttribute( si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof( inherit ), nullptr, nullptr );
		if ( haveList ) { si.StartupInfo.dwFlags |= STARTF_USESTDHANDLES; si.StartupInfo.hStdInput = nulH; si.StartupInfo.hStdOutput = logH; si.StartupInfo.hStdError = logH; }
	}
	PROCESS_INFORMATION pi{}; std::vector<wchar_t> cl( cmd.begin(), cmd.end() ); cl.push_back( 0 );
	BOOL ok = CreateProcessAsUserW( primary, exe.c_str(), cl.data(), nullptr, nullptr, haveList ? TRUE : FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW | ( haveList ? EXTENDED_STARTUPINFO_PRESENT : 0 ), nullptr, dir.c_str(), &si.StartupInfo, &pi );
	DWORD e = GetLastError(); CloseHandle( primary ); if ( haveList ) DeleteProcThreadAttributeList( si.lpAttributeList ); if ( logH != INVALID_HANDLE_VALUE ) CloseHandle( logH ); if ( nulH != INVALID_HANDLE_VALUE ) CloseHandle( nulH );
	if ( !ok ) { err = "the built-in server could not be started (Windows error " + std::to_string( e ) + ")"; return nullptr; }
	child->proc = pi.hProcess;
	if ( !AssignProcessToJobObject( child->job, pi.hProcess ) ) { TerminateProcess( pi.hProcess, 1 ); CloseHandle( pi.hThread ); err = "cannot put the built-in server in its job object"; return nullptr; }   // ~JobChild closes the handles
	ResumeThread( pi.hThread ); CloseHandle( pi.hThread ); return child;
}
// This PC's IPv4 addresses: adapters that are up, not loopback, not GameLink's own virtual adapter (joiners cannot reach that one);
// adapters with a default gateway first, because only the first few addresses go into the invite.
static std::vector<std::string> LocalIPv4s() {
	std::vector<std::string> withGw, other; ULONG len = 16 * 1024; std::vector<BYTE> buf;
	for ( int i = 0; i < 3; i++ ) {
		buf.assign( len, 0 ); ULONG r = GetAdaptersAddresses( AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, (IP_ADAPTER_ADDRESSES *)buf.data(), &len );
		if ( r == ERROR_BUFFER_OVERFLOW ) continue; if ( r != NO_ERROR ) return {}; break;
	}
	for ( auto *a = (IP_ADAPTER_ADDRESSES *)buf.data(); a; a = a->Next ) {
		if ( a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || ( a->FriendlyName && wcscmp( a->FriendlyName, L"GameLink" ) == 0 ) ) continue;
		for ( auto *u = a->FirstUnicastAddress; u; u = u->Next ) {
			if ( !u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET ) continue;
			std::string ip = net::IPv4ToString( ntohl( ( (sockaddr_in *)u->Address.lpSockaddr )->sin_addr.s_addr ) ); ( a->FirstGatewayAddress ? withGw : other ).push_back( ip );
		}
	}
	withGw.insert( withGw.end(), other.begin(), other.end() ); return withGw;
}

// ---- Wintun adapter as PacketIO ----
struct WintunIO : vlan::PacketIO {
	vlan::WintunAdapter a;
	int Read( uint8_t *b, size_t c, int ms ) override { return a.Read( b, c, ms ); }
	bool Write( const uint8_t *p, size_t n ) override { return a.Write( p, n ); }
};
static std::unique_ptr<vlan::PacketIO> OpenWintun( uint32_t ip, int prefix, int mtu, std::string &err ) {
	auto io = std::make_unique<WintunIO>();
	if ( !io->a.Open( L"GameLink", ip, prefix, mtu, err ) ) { Log( "wintun: " + err ); return nullptr; }
	Log( "adapter up at " + vlan::IpToString( ip ) + "/" + std::to_string( prefix ) ); return io;
}

// ---- control pipe server ----
class PipeServer {
public:
	explicit PipeServer( svc::ServiceCore &core ) : core_( core ) { stop_ = CreateEventW( nullptr, TRUE, FALSE, nullptr ); }
	~PipeServer() { Stop(); CloseHandle( stop_ ); }
	void Start() { th_ = std::thread( &PipeServer::Accept, this ); }
	void Stop() { SetEvent( stop_ ); if ( th_.joinable() ) th_.join(); while ( clients_ > 0 ) Sleep( 20 ); }
private:
	void Accept() {
		SECURITY_ATTRIBUTES sa{ sizeof( sa ), nullptr, FALSE }; PSECURITY_DESCRIPTOR sd = nullptr;
		// SYSTEM + Administrators: full; plus the installing user (or all interactive users if installed with --allow-all-users).
		// No network access, no anonymous.
		std::wstring who = ReadRegString( HKEY_LOCAL_MACHINE, L"SOFTWARE\\GameLink", L"PipeUserSid" ); if ( who.empty() || !ValidSidString( who ) ) who = L"IU";
		std::wstring sddl = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;" + who + L")";
		if ( !ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl.c_str(), SDDL_REVISION_1, &sd, nullptr ) ) { Log( "cannot build the pipe security descriptor" ); return; }
		Log( "control pipe open to " + ( who == L"IU" ? std::string( "all interactive users" ) : Narrow( who ) ) );
		sa.lpSecurityDescriptor = sd; bool first = true;
		while ( WaitForSingleObject( stop_, 0 ) != WAIT_OBJECT_0 ) {
			if ( clients_ >= kMaxClients ) { Sleep( 50 ); continue; }
			HANDLE p = CreateNamedPipeW( kPipeName, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | ( first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0 ),
				PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES, 64 * 1024, 64 * 1024, 0, &sa );
			if ( p == INVALID_HANDLE_VALUE ) { Log( "CreateNamedPipe failed: " + std::to_string( GetLastError() ) + ( first ? " (another instance running?)" : "" ) ); if ( first ) break; Sleep( 200 ); continue; }
			first = false;
			OVERLAPPED ov{}; ov.hEvent = CreateEventW( nullptr, TRUE, FALSE, nullptr );
			BOOL ok = ConnectNamedPipe( p, &ov ); DWORD e = GetLastError(); bool connected = ok || e == ERROR_PIPE_CONNECTED;
			if ( !connected && e == ERROR_IO_PENDING ) { HANDLE w[2] = { stop_, ov.hEvent }; if ( WaitForMultipleObjects( 2, w, FALSE, INFINITE ) == WAIT_OBJECT_0 + 1 ) connected = true; else CancelIo( p ); }
			CloseHandle( ov.hEvent );
			if ( !connected ) { CloseHandle( p ); continue; }
			clients_++; std::thread( &PipeServer::Client, this, p ).detach();
		}
		LocalFree( sd );
	}
	// Overlapped read/write so that Stop() can interrupt a client that is idle.
	bool Io( HANDLE p, bool write, void *buf, DWORD n, DWORD &done ) {
		OVERLAPPED ov{}; ov.hEvent = CreateEventW( nullptr, TRUE, FALSE, nullptr ); done = 0;
		BOOL ok = write ? WriteFile( p, buf, n, nullptr, &ov ) : ReadFile( p, buf, n, nullptr, &ov ); bool good = ok;
		if ( !ok && GetLastError() == ERROR_IO_PENDING ) { HANDLE w[2] = { stop_, ov.hEvent }; if ( WaitForMultipleObjects( 2, w, FALSE, INFINITE ) == WAIT_OBJECT_0 + 1 ) good = true; else { CancelIo( p ); GetOverlappedResult( p, &ov, &done, TRUE ); CloseHandle( ov.hEvent ); return false; } }
		if ( good ) good = GetOverlappedResult( p, &ov, &done, TRUE ) != 0;
		CloseHandle( ov.hEvent ); return good;
	}
	void Client( HANDLE p ) {
		tlsClientPipe = p; std::string buf; char tmp[4096]; bool alive = true;
		while ( alive ) {
			DWORD n; if ( !Io( p, false, tmp, sizeof( tmp ), n ) || n == 0 ) break;
			buf.append( tmp, n );
			for ( size_t nl; ( nl = buf.find( '\n' ) ) != std::string::npos; ) {
				std::string line = buf.substr( 0, nl ); buf.erase( 0, nl + 1 ); if ( !line.empty() && line.back() == '\r' ) line.pop_back();
				std::string resp = core_.Handle( line ) + "\n"; DWORD w; if ( !Io( p, true, &resp[0], (DWORD)resp.size(), w ) ) { alive = false; break; }
			}
			if ( buf.size() > kMaxRequest ) { std::string r = "{\"ok\":false,\"error\":\"request too large\"}\n"; DWORD w; Io( p, true, &r[0], (DWORD)r.size(), w ); break; }   // no newline in 64 KB: hang up
		}
		FlushFileBuffers( p ); DisconnectNamedPipe( p ); CloseHandle( p ); clients_--;
	}
	svc::ServiceCore &core_; HANDLE stop_; std::thread th_; std::atomic<int> clients_{ 0 };
};

// ---- run (service or console) ----
// dotted IPv4 addresses of the adapters that are up (loopback excluded); feeds the network check
static std::vector<std::string> LocalAddresses() {
	std::vector<std::string> out; ULONG len = 15000; std::vector<char> buf( len );
	ULONG rc = GetAdaptersAddresses( AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, (PIP_ADAPTER_ADDRESSES)buf.data(), &len );
	if ( rc == ERROR_BUFFER_OVERFLOW ) { buf.resize( len ); rc = GetAdaptersAddresses( AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, (PIP_ADAPTER_ADDRESSES)buf.data(), &len ); }
	if ( rc != NO_ERROR ) return out;
	for ( auto *a = (PIP_ADAPTER_ADDRESSES)buf.data(); a; a = a->Next ) { if ( a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK ) continue;
		for ( auto *u = a->FirstUnicastAddress; u; u = u->Next ) { if ( !u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET ) continue; char b[64]; auto *sin = (sockaddr_in *)u->Address.lpSockaddr; if ( inet_ntop( AF_INET, &sin->sin_addr, b, sizeof b ) ) out.push_back( b ); } }
	return out;
}
// TLS probe for the endpoint manager: connects with WinHTTP and returns the SHA-256 of the server certificate's public key (SPKI), lowercase hex, the same value a pin holds.
// First try: normal validation. If Windows does not trust the certificate (self-signed, unknown CA) it retries once ignoring chain errors ONLY to read the key, and reports that in `err`
// on success so the person sees "not trusted by Windows" next to the key. Nothing but "HEAD /" is sent. Not run on Windows (written without it).
static bool WinTlsPin( const std::string &host, int port, std::string &pinHex, std::string &err ) {
	std::wstring whost( host.begin(), host.end() );   // host names were validated as ASCII by ep::Validate
	HINTERNET ses = WinHttpOpen( L"GameLink/endpoint-check", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 ); if ( !ses ) { err = "WinHTTP is not available"; return false; }
	WinHttpSetTimeouts( ses, 3000, 3000, 3000, 3000 ); bool ok = false, untrusted = false; err.clear();
	for ( int attempt = 0; attempt < 2 && !ok; ++attempt ) {
		HINTERNET con = WinHttpConnect( ses, whost.c_str(), (INTERNET_PORT)port, 0 ); if ( !con ) { err = "could not connect"; break; }
		HINTERNET req = WinHttpOpenRequest( con, L"HEAD", L"/", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE );
		if ( req ) {
			if ( attempt == 1 ) { DWORD fl = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE; WinHttpSetOption( req, WINHTTP_OPTION_SECURITY_FLAGS, &fl, sizeof fl ); }
			BOOL sent = WinHttpSendRequest( req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0 );
			if ( sent ) {   // the certificate is available as soon as the handshake is done; the HTTP answer itself does not matter
				PCCERT_CONTEXT ctx = nullptr; DWORD n = sizeof ctx;
				if ( WinHttpQueryOption( req, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &ctx, &n ) && ctx ) {
					BYTE *enc = nullptr; DWORD len = 0;
					if ( CryptEncodeObjectEx( X509_ASN_ENCODING, X509_PUBLIC_KEY_INFO, &ctx->pCertInfo->SubjectPublicKeyInfo, CRYPT_ENCODE_ALLOC_FLAG, nullptr, &enc, &len ) && enc ) { pinHex = Sha256Hex( std::string( (const char *)enc, len ) ); LocalFree( enc ); ok = true; untrusted = attempt == 1; }
					CertFreeCertificateContext( ctx );
				}
			} else if ( GetLastError() != ERROR_WINHTTP_SECURE_FAILURE && attempt == 0 ) err = "the server did not answer";
		} else err = "could not open the request";
		if ( req ) WinHttpCloseHandle( req ); WinHttpCloseHandle( con );
		if ( !ok && attempt == 0 && !err.empty() ) break;   // a failure that is not a certificate problem does not deserve a second try
	}
	WinHttpCloseHandle( ses );
	if ( ok ) err = untrusted ? "this certificate is not trusted by Windows" : ""; else if ( err.empty() ) err = "no certificate could be read";
	return ok;
}
static HANDLE gStopEvent = nullptr;
static int RunService() {
	std::wstring dd = DataDir(); gLogPath = dd + L"\\service.log";
	Identity::SetProtector( { DpapiWrap, DpapiUnwrap } );   // before the identity file is first read
	svc::ServiceOptions o; o.identityPath = Narrow( dd + L"\\identity.key" ); o.profilesPath = Narrow( ExeDir() + L"\\profiles\\games.json" );
	o.openAdapter = OpenWintun; o.log = []( const std::string &s ) { Log( s ); };
	o.compatDbFile = Narrow( dd + L"\\compat-db.json" ); o.opLogFile = Narrow( dd + L"\\operations.jsonl" ); o.endpointsFile = Narrow( dd + L"\\endpoints.json" ); o.vlanFile = Narrow( dd + L"\\vlan-networks.json" ); o.secretsFile = Narrow( dd + L"\\secrets.json" ); o.repairJournalFile = Narrow( dd + L"\\repairs.json" );
	o.secretProtector = { DpapiWrap, DpapiUnwrap }; o.localAddresses = LocalAddresses; o.endpointProbes = ep::DefaultProbes(); o.endpointProbes.tlsPin = WinTlsPin;   // secrets are DPAPI-wrapped like the identity key; allowPlainSecrets stays false
	o.gbeDir = Narrow( ExeDir() + L"\\gbe" ); o.stateFile = Narrow( dd + L"\\active-game.json" ); o.userGamesFile = Narrow( dd + L"\\games.json" ); o.steamRoots = FindSteamRoots;
	o.runNetsh = []( const std::vector<std::string> &argv, std::string &out ) { return firewall::RunNetsh( argv, out ); };
	o.beginCaller = [] { return tlsClientPipe && ImpersonateNamedPipeClient( tlsClientPipe ); }; o.endCaller = [] { RevertToSelf(); };
	{	// "Host" without a server of your own: gamelink-server.exe next to this exe, UPnP, firewall rule (see builtin_host.h)
		std::wstring srv = ExeDir() + L"\\gamelink-server.exe"; auto &b = o.builtinHost;
		if ( GetFileAttributesW( srv.c_str() ) != INVALID_FILE_ATTRIBUTES ) b.serverExe = Narrow( srv ); else Log( "gamelink-server.exe not found next to the service: hosting without your own server is unavailable" );
		{ std::wstring chat = ExeDir() + L"\\chat\\gamelink-chat.exe"; if ( GetFileAttributesW( chat.c_str() ) != INVALID_FILE_ATTRIBUTES ) o.chatExe = Narrow( chat ); }
		b.spawn = SpawnServer; b.localIPv4s = LocalIPv4s; b.runNetsh = o.runNetsh; b.log = o.log;
	}
	Log( "GameLink service starting" );
	svc::ServiceCore core( o ); PipeServer pipe( core ); pipe.Start();
	WaitForSingleObject( gStopEvent, INFINITE );
	Log( "GameLink service stopping" ); pipe.Stop(); core.Shutdown(); return 0;
}

static SERVICE_STATUS_HANDLE gSsh = nullptr; static SERVICE_STATUS gSt{};
static void SetState( DWORD s, DWORD wait = 0 ) {
	gSt.dwServiceType = SERVICE_WIN32_OWN_PROCESS; gSt.dwCurrentState = s; gSt.dwWaitHint = wait;
	gSt.dwControlsAccepted = s == SERVICE_START_PENDING ? 0 : ( SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_PRESHUTDOWN );
	if ( s == SERVICE_RUNNING || s == SERVICE_STOPPED ) gSt.dwCheckPoint = 0; else gSt.dwCheckPoint++;
	SetServiceStatus( gSsh, &gSt );
}
static DWORD WINAPI CtrlHandler( DWORD c, DWORD, LPVOID, LPVOID ) {
	if ( c == SERVICE_CONTROL_STOP || c == SERVICE_CONTROL_SHUTDOWN || c == SERVICE_CONTROL_PRESHUTDOWN ) { SetState( SERVICE_STOP_PENDING, 10000 ); SetEvent( gStopEvent ); return NO_ERROR; }
	return c == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}
static void WINAPI ServiceMain( DWORD, LPWSTR * ) {
	gSsh = RegisterServiceCtrlHandlerExW( kServiceName, CtrlHandler, nullptr ); if ( !gSsh ) return;
	gStopEvent = CreateEventW( nullptr, TRUE, FALSE, nullptr ); SetState( SERVICE_START_PENDING, 5000 );
	std::thread t( [] { RunService(); } ); SetState( SERVICE_RUNNING );
	t.join(); SetState( SERVICE_STOPPED );
}
static BOOL WINAPI ConsoleHandler( DWORD ) { if ( gStopEvent ) SetEvent( gStopEvent ); return TRUE; }

static int Install( bool allowAll ) {
	SC_HANDLE m = OpenSCManagerW( nullptr, nullptr, SC_MANAGER_CREATE_SERVICE ); if ( !m ) { fprintf( stderr, "cannot open the service manager (run as administrator): %lu\n", GetLastError() ); return 1; }
	wchar_t exe[MAX_PATH * 2]; GetModuleFileNameW( nullptr, exe, (DWORD)( sizeof( exe ) / sizeof( exe[0] ) ) ); std::wstring cmd = L"\"" + std::wstring( exe ) + L"\"";   // quoted: no unquoted-path hijack
	SC_HANDLE s = CreateServiceW( m, kServiceName, L"GameLink Network Service", SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, cmd.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr );
	if ( !s ) { DWORD e = GetLastError(); fprintf( stderr, e == ERROR_SERVICE_EXISTS ? "service already installed\n" : "CreateService failed: %lu\n", e ); CloseServiceHandle( m ); return e == ERROR_SERVICE_EXISTS ? 0 : 1; }
	wchar_t desc[] = L"Virtual LAN and peer-to-peer networking for GameLink."; SERVICE_DESCRIPTIONW d{ desc }; ChangeServiceConfig2W( s, SERVICE_CONFIG_DESCRIPTION, &d );
	SC_ACTION acts[3] = { { SC_ACTION_RESTART, 2000 }, { SC_ACTION_RESTART, 10000 }, { SC_ACTION_NONE, 0 } }; SERVICE_FAILURE_ACTIONSW fa{ 86400, nullptr, nullptr, 3, acts }; ChangeServiceConfig2W( s, SERVICE_CONFIG_FAILURE_ACTIONS, &fa );
	{	// who may use the control pipe: the installing account (unless --allow-all-users)
		HKEY k; std::wstring sid = allowAll ? L"" : CurrentUserSid();
		if ( RegCreateKeyExW( HKEY_LOCAL_MACHINE, L"SOFTWARE\\GameLink", 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr ) == ERROR_SUCCESS ) {
			if ( !sid.empty() && ValidSidString( sid ) ) { RegSetValueExW( k, L"PipeUserSid", 0, REG_SZ, (const BYTE *)sid.c_str(), (DWORD)( ( sid.size() + 1 ) * sizeof( wchar_t ) ) ); printf( "control pipe restricted to %ls\n", sid.c_str() ); }
			else { RegDeleteValueW( k, L"PipeUserSid" ); printf( "control pipe open to all interactive users\n" ); }
			RegCloseKey( k ); }
	}
	printf( "service installed (starts automatically)\n" ); CloseServiceHandle( s ); CloseServiceHandle( m ); return 0;
}
static int Uninstall() {
	SC_HANDLE m = OpenSCManagerW( nullptr, nullptr, SC_MANAGER_CONNECT ); if ( !m ) return 1;
	SC_HANDLE s = OpenServiceW( m, kServiceName, SERVICE_STOP | DELETE | SERVICE_QUERY_STATUS ); if ( !s ) { CloseServiceHandle( m ); fprintf( stderr, "service not installed\n" ); return 0; }
	SERVICE_STATUS st; ControlService( s, SERVICE_CONTROL_STOP, &st );
	for ( int i = 0; i < 50 && QueryServiceStatus( s, &st ) && st.dwCurrentState != SERVICE_STOPPED; i++ ) Sleep( 200 );
	bool ok = DeleteService( s ) != 0; CloseServiceHandle( s ); CloseServiceHandle( m ); printf( ok ? "service removed\n" : "DeleteService failed: %lu\n", GetLastError() ); return ok ? 0 : 1;
}

int wmain( int argc, wchar_t **argv ) {
	if ( argc > 1 ) {
		std::wstring a = argv[1];
		if ( a == L"--install" ) return Install( argc > 2 && std::wstring( argv[2] ) == L"--allow-all-users" );
		if ( a == L"--uninstall" ) return Uninstall();
		if ( a == L"--console" ) { gConsole = true; gStopEvent = CreateEventW( nullptr, TRUE, FALSE, nullptr ); SetConsoleCtrlHandler( ConsoleHandler, TRUE ); return RunService(); }
		fprintf( stderr, "usage: gamelink-svc [--console | --install [--allow-all-users] | --uninstall]\n" ); return 2;
	}
	SERVICE_TABLE_ENTRYW table[] = { { const_cast<LPWSTR>( kServiceName ), ServiceMain }, { nullptr, nullptr } };
	if ( !StartServiceCtrlDispatcherW( table ) ) { fprintf( stderr, "must be started by the Service Control Manager (use --console to run in the foreground)\n" ); return 1; }
	return 0;
}
#endif

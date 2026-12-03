#include <gl/firewall.h>
#include <cstdio>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#endif

namespace gl::firewall {
bool ValidRuleName( const std::string &n ) {
	if ( n.size() < 10 || n.size() > 80 || n.compare( 0, 9, "GameLink " ) != 0 ) return false;   // only rules we own: "GameLink <something>"
	bool alnum = false;
	for ( size_t i = 9; i < n.size(); i++ ) { unsigned char c = n[i]; if ( isalnum( c ) ) alnum = true; else if ( !( c == ' ' || c == '-' || c == '_' || c == '.' || c == '(' || c == ')' ) ) return false; }
	return alnum;   // something meaningful must follow the prefix
}
static bool ValidProgram( const std::string &p ) {
	if ( p.size() < 3 || p.size() > 260 ) return false;
#ifndef _WIN32
	if ( p[0] == '/' ) { for ( char c : p ) if ( (unsigned char)c < 0x20 ) return false; return p.find( ".." ) == std::string::npos; }   // POSIX test hosts only; the rules themselves are only ever run on Windows
#endif
	if ( p.size() < 6 || p[1] != ':' || p[2] != '\\' || !isalpha( (unsigned char)p[0] ) ) return false;   // absolute local path
	if ( p.compare( p.size() - 4, 4, ".exe" ) != 0 && p.compare( p.size() - 4, 4, ".EXE" ) != 0 ) return false;
	for ( unsigned char c : p ) if ( c < 0x20 || c == '"' || c == '|' || c == '&' || c == '<' || c == '>' || c == '^' || c == '%' || c == '*' || c == '?' ) return false;
	if ( p.find( ".." ) != std::string::npos ) return false;
	return true;
}
static bool ValidCidr( const std::string &c ) {
	unsigned a, b, d, e, pre; char x;
	if ( sscanf( c.c_str(), "%u.%u.%u.%u/%u%c", &a, &b, &d, &e, &pre, &x ) != 5 || a > 255 || b > 255 || d > 255 || e > 255 || pre < 8 || pre > 32 ) return false;
	return a == 10 || ( a == 172 && b >= 16 && b <= 31 ) || ( a == 192 && b == 168 ) || ( a == 100 && b >= 64 && b <= 127 );   // private/CGNAT ranges only
}
bool BuildAddRule( const std::string &name, const std::string &prog, const std::string &cidr, std::vector<std::string> &argv, std::string &err ) {
	if ( !ValidRuleName( name ) ) { err = "invalid rule name"; return false; }
	if ( !ValidProgram( prog ) ) { err = "invalid program path"; return false; }
	if ( !ValidCidr( cidr ) ) { err = "remote range must be a private network (e.g. 10.77.0.0/24)"; return false; }
	argv = { "netsh", "advfirewall", "firewall", "add", "rule", "name=" + name, "dir=in", "action=allow", "program=" + prog, "remoteip=" + cidr, "profile=any", "enable=yes", "description=GameLink virtual LAN" };
	return true;
}
bool BuildAddServerRule( const std::string &name, const std::string &prog, std::vector<std::string> &argv, std::string &err ) {
	if ( !ValidRuleName( name ) ) { err = "invalid rule name"; return false; }
	if ( !ValidProgram( prog ) ) { err = "invalid program path"; return false; }
	size_t sl = prog.find_last_of( "\\/" ); std::string base = prog.substr( sl == std::string::npos ? 0 : sl + 1 ); for ( auto &c : base ) c = (char)tolower( (unsigned char)c );
	if ( base != "gamelink-server.exe" ) { err = "only gamelink-server.exe may be opened to the internet"; return false; }
	argv = { "netsh", "advfirewall", "firewall", "add", "rule", "name=" + name, "dir=in", "action=allow", "program=" + prog, "profile=any", "enable=yes", "description=GameLink built-in host server" };
	return true;
}
bool BuildDeleteRule( const std::string &name, std::vector<std::string> &argv, std::string &err ) {
	if ( !ValidRuleName( name ) ) { err = "invalid rule name"; return false; }
	argv = { "netsh", "advfirewall", "firewall", "delete", "rule", "name=" + name }; return true;
}
#ifdef _WIN32
bool RunNetsh( const std::vector<std::string> &argv, std::string &out ) {
	std::string cmd;   // quote every argument that contains a space; validated inputs contain no quotes
	for ( size_t i = 0; i < argv.size(); i++ ) { const std::string &a = argv[i]; size_t eq = a.find( '=' ); bool q = a.find( ' ' ) != std::string::npos;
		if ( i ) cmd += ' '; if ( q && eq != std::string::npos ) cmd += a.substr( 0, eq + 1 ) + "\"" + a.substr( eq + 1 ) + "\""; else if ( q ) cmd += "\"" + a + "\""; else cmd += a; }
	char sysdir[MAX_PATH]; GetSystemDirectoryA( sysdir, MAX_PATH ); std::string exe = std::string( sysdir ) + "\\netsh.exe";   // never PATH-resolved
	SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE }; HANDLE rd = nullptr, wr = nullptr; if ( !CreatePipe( &rd, &wr, &sa, 0 ) ) return false; SetHandleInformation( rd, HANDLE_FLAG_INHERIT, 0 );
	STARTUPINFOA si{}; si.cb = sizeof(si); si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = si.hStdError = wr; PROCESS_INFORMATION pi{};
	std::string full = "\"" + exe + "\" " + cmd.substr( 5 );
	bool ok = CreateProcessA( exe.c_str(), full.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi ); CloseHandle( wr );
	if ( !ok ) { CloseHandle( rd ); return false; }
	char buf[512]; DWORD n; while ( ReadFile( rd, buf, sizeof(buf), &n, nullptr ) && n ) out.append( buf, n );
	WaitForSingleObject( pi.hProcess, 15000 ); DWORD code = 1; GetExitCodeProcess( pi.hProcess, &code ); CloseHandle( pi.hProcess ); CloseHandle( pi.hThread ); CloseHandle( rd ); return code == 0;
}
#endif
}

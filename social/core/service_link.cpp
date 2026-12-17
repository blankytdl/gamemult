#include "service_link.h"
#include <algorithm>
#include <gl/json.h>
#ifdef _WIN32
#include <windows.h>
#endif
namespace gl::social::core {
static bool Ipv4( const std::string &s ) {
	int parts = 0; size_t i = 0; if ( s.size() < 7 || s.size() > 15 ) return false;
	while ( i <= s.size() ) { size_t j = s.find( '.', i ); if ( j == std::string::npos ) j = s.size(); std::string p = s.substr( i, j - i ); if ( p.empty() || p.size() > 3 || ( p.size() > 1 && p[0] == '0' ) ) return false; int v = 0; for ( char c : p ) { if ( c < '0' || c > '9' ) return false; v = v * 10 + ( c - '0' ); } if ( v > 255 ) return false; parts++; if ( j == s.size() ) break; i = j + 1; }
	return parts == 4 && s != "0.0.0.0" && s != "255.255.255.255" && s.compare( 0, 2, "22" ) != 0 && s.compare( 0, 2, "23" ) != 0;   // no unspecified, broadcast or multicast
}
static std::string Clip( const std::string &s, size_t n );
bool ParseStatus( const std::string &json, SessionInfo &out ) {
	out = SessionInfo(); Json j; if ( json.empty() || json.size() > ( 4u << 20 ) || !ParseJson( json, j ) || j.type != Json::Obj ) return false; auto *ok = j.get( "ok" ); if ( !ok || ok->type != Json::Bool || !ok->b ) return false;
	out.state = j.str( "state" ); out.adapter = Clip( j.str( "adapter" ), 16 ); out.adapterError = Clip( j.str( "adapterError" ), 200 ); std::string vip = j.str( "vip" ); if ( Ipv4( vip ) && ( out.state == "hosting" || out.state == "joined" || out.state == "joining" || out.state == "lan" ) ) out.vip = vip;
	if ( !out.vip.empty() ) if ( auto *a = j.get( "peerList" ) ) if ( a->type == Json::Arr ) for ( auto &p : a->a ) { if ( p.type != Json::Obj ) continue; std::string ip = p.str( "ip" ); if ( Ipv4( ip ) && ip != out.vip && out.peers.size() < 256 && std::find( out.peers.begin(), out.peers.end(), ip ) == out.peers.end() ) out.peers.push_back( ip ); }
	out.ok = true; return true;
}
static std::string Clip( const std::string &s, size_t n ) { return s.size() <= n ? s : s.substr( 0, n ); }
static bool IsHexKey( const std::string &k ) { if ( k.size() != 64 ) return false; for ( char c : k ) if ( !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) ) ) return false; return true; }
bool ParseFriends( const std::string &json, std::vector<FriendInfo> &out ) {
	out.clear(); Json j; if ( json.empty() || json.size() > ( 4u << 20 ) || !ParseJson( json, j ) || j.type != Json::Obj ) return false; auto *ok = j.get( "ok" ); if ( !ok || ok->type != Json::Bool || !ok->b ) return false;
	auto *d = j.get( "data" ); if ( !d || d->type != Json::Obj ) return false; auto *f = d->get( "friends" ); if ( !f || f->type != Json::Arr ) return true;   // no friends yet is still a valid answer
	for ( auto &x : f->a ) { if ( x.type != Json::Obj || out.size() >= 512 ) continue; FriendInfo i; i.key = x.str( "Key" ); if ( !IsHexKey( i.key ) ) continue; auto *on = x.get( "Online" ); i.online = on && on->type == Json::Bool && on->b;
		i.name = Clip( x.str( "Name" ), 40 ); i.game = Clip( x.str( "Game" ), 80 ); i.invite = i.online ? Clip( x.str( "Invite" ), 600 ) : ""; std::string st = x.str( "Status" ); i.status = i.online ? ( st == "ingame" || st == "away" || st == "online" ? st : "online" ) : ""; out.push_back( i ); }
	return true;
}
bool ParseSessionDetail( const std::string &json, SessionDetail &out ) {
	out = SessionDetail(); Json j; if ( json.empty() || json.size() > ( 4u << 20 ) || !ParseJson( json, j ) || j.type != Json::Obj ) return false; auto *ok = j.get( "ok" ); if ( !ok || ok->type != Json::Bool || !ok->b ) return false;
	out.state = Clip( j.str( "state" ), 16 ); std::string vip = j.str( "vip" ); if ( Ipv4( vip ) && ( out.state == "hosting" || out.state == "joined" || out.state == "joining" || out.state == "lan" ) ) out.vip = vip; out.game = Clip( j.str( "game" ), 80 ); { std::string inv = j.str( "invite" ); bool good = out.state == "hosting" && inv.size() > 4 && inv.size() <= 600 && inv.compare( 0, 4, "GL1-" ) == 0; for ( unsigned char c : inv ) if ( c < 33 || c > 126 ) good = false; if ( good ) out.invite = inv; }
	if ( auto *a = j.get( "peerList" ) ) if ( a->type == Json::Arr ) for ( auto &p : a->a ) { if ( p.type != Json::Obj || out.peers.size() >= 256 ) continue; SessionPeer s; s.key = p.str( "key" ); if ( !IsHexKey( s.key ) ) s.key.clear(); s.ip = p.str( "ip" ); if ( !Ipv4( s.ip ) ) continue;
		double ping = p.num( "pingMs", -1 ); s.pingMs = ping >= 0 && ping < 60000 ? int( ping ) : -1; auto *r = p.get( "relayed" ); s.relayed = r && r->type == Json::Bool ? ( r->b ? 1 : 0 ) : -1; out.peers.push_back( s ); }
	out.members = out.vip.empty() ? 0 : int( out.peers.size() ) + 1; out.ok = true; return true;   // +1: this PC
}
#ifdef _WIN32
std::string WinPipeCall( const std::string &request ) {
	wchar_t env[256]; std::wstring name = GetEnvironmentVariableW( L"GAMELINK_PIPE", env, 256 ) ? std::wstring( env ) : L"\\\\.\\pipe\\GameLinkControl"; HANDLE h = INVALID_HANDLE_VALUE;
	for ( int i = 0; i < 12 && h == INVALID_HANDLE_VALUE; i++ ) {   // the service opens a fresh pipe instance after each client: retry briefly
		h = CreateFileW( name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr ); if ( h != INVALID_HANDLE_VALUE ) break;
		DWORD e = GetLastError(); if ( e == ERROR_PIPE_BUSY ) WaitNamedPipeW( name.c_str(), 2000 ); else if ( e == ERROR_FILE_NOT_FOUND && i < 8 ) Sleep( 25 ); else break;
	}
	if ( h == INVALID_HANDLE_VALUE ) return "";
	std::string line = request + "\n", resp; DWORD w; if ( !WriteFile( h, line.data(), (DWORD)line.size(), &w, nullptr ) ) { CloseHandle( h ); return ""; }
	char b[4096]; DWORD n; while ( resp.find( '\n' ) == std::string::npos && resp.size() < ( 4u << 20 ) && ReadFile( h, b, sizeof( b ), &n, nullptr ) && n ) resp.append( b, n );
	CloseHandle( h ); while ( !resp.empty() && ( resp.back() == '\n' || resp.back() == '\r' ) ) resp.pop_back(); return resp;
}
std::string WinPipeStatusCall() { return WinPipeCall( "{\"cmd\":\"status\"}" ); }
#endif
}

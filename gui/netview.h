// What the External VLAN page shows of the shared network (members, rooms, coordinator, join requests, diagnostics).
// The replicated log lives in the chat process, so the chat writes a small read-only snapshot (see social/ui/netviewbridge.*) and this page renders it.
// Nothing here can change the network: approving, removing, transferring ownership happen in the chat's own Network window (the page has a button for it),
// so no file on disk is ever an input to who gets admitted. Header-only and free of Win32 so it can be tested on Linux.
#pragma once
#include <gl/json.h>
#include <cstdint>
#include <string>
#include <vector>
namespace glnet {
struct NetViewModel {
	enum State { NoChat, Stale, NotInNetwork, Waiting, Active } state = NoChat;
	std::string header;                                       // one line: name, id, role, who is online, coordinator, last change
	std::string diag;                                         // plain-language diagnostics, several lines
	std::vector<std::vector<std::string>> members;            // Name, Role, Status, Address, ID
	std::vector<std::vector<std::string>> rooms;              // Room, New
	std::vector<std::vector<std::string>> requests;           // Name, ID
	bool canOpen = true;                                      // the "Open Network window" button
};
inline std::string Short( const std::string &k ) { return k.size() > 12 ? k.substr( 0, 6 ) + "..." + k.substr( k.size() - 4 ) : k; }
inline std::string AgoText( int64_t nowMs, int64_t thenMs ) {
	if ( thenMs <= 0 ) return "never"; int64_t s = ( nowMs - thenMs ) / 1000; if ( s < 0 ) s = 0; if ( s < 5 ) return "just now"; if ( s < 60 ) return std::to_string( s ) + " s ago"; if ( s < 3600 ) return std::to_string( s / 60 ) + " min ago"; return std::to_string( s / 3600 ) + " h ago";
}
inline std::string Title( std::string r ) { if ( !r.empty() && r[0] >= 'a' && r[0] <= 'z' ) r[0] = (char)( r[0] - 32 ); return r; }
constexpr int64_t kStaleMs = 8000;   // the chat refreshes the snapshot every 2 s; older than this it is closed, hung or from a previous run
// json = the snapshot file's content ("" = no file). chatRunning = this GUI knows the chat process is alive (embedded).
inline NetViewModel BuildNetView( const std::string &json, int64_t nowMs, bool chatRunning ) {
	NetViewModel m; gl::Json j;
	if ( json.empty() || !gl::ParseJson( json, j ) || j.type != gl::Json::Obj || (int)j.num( "v", 0 ) != 1 ) {
		m.state = NetViewModel::NoChat; m.header = chatRunning ? "The chat is starting; the shared network appears in a moment." : "The shared network is managed by the chat, which is not running.";
		m.diag = chatRunning ? "Waiting for the chat to report." : "Open the Chat tab (or press the button) to start it. Your network, rooms and messages are kept on this PC and come back as soon as it runs."; return m;
	}
	int64_t t = (int64_t)j.num( "t", 0 ); if ( t > 0 && nowMs - t > kStaleMs ) { m.state = NetViewModel::Stale; m.header = std::string( chatRunning ? "The chat is not responding" : "The chat is not running" ) + " (last report " + AgoText( nowMs, t ) + ")."; m.diag = chatRunning ? "The chat window is open but has stopped reporting. Give it a moment, or restart it from the Chat tab. What follows is the last state it reported, so it may be out of date." : "Open the Chat tab to start it. What follows is the last state it reported, so it may be out of date."; }
	bool stale = m.state == NetViewModel::Stale;
	bool active = j.get( "active" ) && j.get( "active" )->type == gl::Json::Bool && j.get( "active" )->b, waiting = j.get( "waiting" ) && j.get( "waiting" )->type == gl::Json::Bool && j.get( "waiting" )->b;
	if ( !active ) {
		if ( !stale ) m.state = waiting ? NetViewModel::Waiting : NetViewModel::NotInNetwork;
		if ( waiting ) { m.header = ( stale ? m.header + " " : std::string() ) + "Waiting for a member to approve you into network " + Short( j.str( "netId" ) ) + "."; m.diag += ( m.diag.empty() ? "" : "\n" ) + std::string( "Keep GameLink running on a virtual network you share with a member. You see everything as soon as you are approved." ); }
		else { m.header = ( stale ? m.header + " " : std::string() ) + "You are not in a shared network."; m.diag += ( m.diag.empty() ? "" : "\n" ) + std::string( "Create one or join one with its network ID in the chat's Network window (button below). Nobody has to stay online: every member keeps a copy." ); }
		return m;
	}
	if ( !stale ) m.state = NetViewModel::Active; int online = 0, total = 0; std::string coordName;
	if ( auto *a = j.get( "members" ) ) for ( auto &x : a->a ) {
		total++; bool on = x.get( "online" ) && x.get( "online" )->type == gl::Json::Bool && x.get( "online" )->b, me = x.get( "me" ) && x.get( "me" )->type == gl::Json::Bool && x.get( "me" )->b, co = x.get( "coordinator" ) && x.get( "coordinator" )->type == gl::Json::Bool && x.get( "coordinator" )->b; if ( on ) online++; if ( co ) coordName = x.str( "name" );
		m.members.push_back( { x.str( "name" ) + ( me ? " (you)" : "" ), Title( x.str( "role" ) ) + ( co ? " - coordinator" : "" ), stale ? "?" : ( on ? "Online" : "Offline" ), x.str( "addr" ), Short( x.str( "key" ) ) } );
	}
	if ( auto *a = j.get( "rooms" ) ) for ( auto &x : a->a ) { int u = (int)x.num( "unread", 0 ); m.rooms.push_back( { x.str( "name" ), u > 0 ? std::to_string( u ) + " new" : "" } ); }
	if ( auto *a = j.get( "requests" ) ) for ( auto &x : a->a ) m.requests.push_back( { x.str( "name" ), Short( x.str( "key" ) ) } );
	std::string coord = coordName.empty() ? ( j.str( "coordinator" ).empty() ? "none" : Short( j.str( "coordinator" ) ) ) : coordName;
	if ( !stale ) m.header = j.str( "name" ) + "   ID " + Short( j.str( "netId" ) ) + "   You are " + Title( j.str( "myRole" ) ) + "   " + std::to_string( online ) + " of " + std::to_string( total ) + " members online   Coordinator: " + coord + "   Last change: " + AgoText( nowMs, (int64_t)j.num( "lastSync", 0 ) );
	std::string d = m.diag; auto add = [&]( const std::string &s ) { if ( !d.empty() ) d += "\n"; d += s; };
	add( "Coordinator: " + coord + ( j.str( "coordinator" ).empty() ? "" : " (a preferred service PC only: all data is on every PC, nothing is lost if it leaves)" ) );
	{ std::string ep; if ( auto *a = j.get( "endpoints" ) ) for ( auto &e : a->a ) if ( e.type == gl::Json::Str ) ep += ( ep.empty() ? "" : ", " ) + e.s; add( "Servers/endpoints to try (coordinator first): " + ( ep.empty() ? std::string( "none reachable right now" ) : ep ) ); }
	int ev = (int)j.num( "events", 0 ), pend = (int)j.num( "pending", 0 ); add( "Events held: " + std::to_string( ev ) + ( pend > 0 ? "  (" + std::to_string( pend ) + " waiting for earlier ones)" : "" ) );
	int eq = (int)j.num( "equivocators", 0 ); if ( eq > 0 ) add( "WARNING: " + std::to_string( eq ) + " member(s) published conflicting events; the earlier ones win." );
	if ( !stale && online <= 1 && total > 1 ) add( "No other member is reachable. Check that both PCs are on the same virtual network (adapter above) and that GameLink runs on both. Use \"Test connection\" with a member's VLAN address." );
	if ( !m.requests.empty() ) add( std::to_string( m.requests.size() ) + " join request(s) waiting. Approve them in the Network window." );
	m.diag = d; return m;
}
}

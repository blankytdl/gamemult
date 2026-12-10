#include <gl/netdiag.h>
#include <gl/json.h>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
namespace fs = std::filesystem;
namespace gl::diag {
namespace {
const char *kChatRule = "GameLink Chat";
bool ParseV4( const std::string &s, uint32_t &v ) { unsigned a, b, c, d; char x; if ( sscanf( s.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &x ) != 4 || a > 255 || b > 255 || c > 255 || d > 255 ) return false; v = ( a << 24 ) | ( b << 16 ) | ( c << 8 ) | d; return true; }
bool In( uint32_t ip, uint32_t base, int prefix ) { uint32_t m = prefix == 0 ? 0 : ~0u << ( 32 - prefix ); return ( ip & m ) == ( base & m ); }
bool IsPrivateLike( uint32_t ip ) { return In( ip, 0x0A000000u, 8 ) || In( ip, 0xAC100000u, 12 ) || In( ip, 0xC0A80000u, 16 ) || In( ip, 0x7F000000u, 8 ) || In( ip, 0xA9FE0000u, 16 ) || In( ip, 0x64400000u, 10 ); }
void Log( const Env &e, const std::string &op, const std::string &subject, bool ok, const std::string &detail ) { if ( e.log ) e.log( op, subject, ok, detail ); }
}
const char *StatusName( Status s ) { return s == Status::Ok ? "ok" : s == Status::Warn ? "warn" : s == Status::Fail ? "fail" : "skipped"; }

std::vector<Finding> RunChecks( const Env &env, const std::vector<ep::Endpoint> &endpoints, const ep::Probes &probes ) {
	std::vector<Finding> out; auto add = [&]( const char *id, const std::string &title, Status s, const std::string &detail, const char *repair = "" ) { out.push_back( { id, title, s, detail, repair } ); };
	// 1. a usable network connection
	if ( !env.localIPv4 ) add( "adapter", "Network connection", Status::Skipped, "Not available on this system." );
	else { auto a = env.localIPv4(); bool real = false, selfAssigned = false; for ( auto &s : a ) { uint32_t v; if ( !ParseV4( s, v ) ) continue; if ( In( v, 0x7F000000u, 8 ) ) continue; if ( In( v, 0xA9FE0000u, 16 ) ) selfAssigned = true; else real = true; }
		if ( real ) add( "adapter", "Network connection", Status::Ok, std::to_string( a.size() ) + " active address(es)." );
		else if ( selfAssigned ) add( "adapter", "Network connection", Status::Fail, "Only a self-assigned 169.254.x.x address: the router did not give this computer an address. Check the cable / Wi-Fi and the router." );
		else add( "adapter", "Network connection", Status::Fail, "No active network connection was found." ); }
	// 2. address range sanity: a public-looking address is fine; CGNAT means no incoming connections from outside
	if ( env.localIPv4 ) for ( auto &s : env.localIPv4() ) { uint32_t v; if ( ParseV4( s, v ) && In( v, 0x64400000u, 10 ) ) { add( "cgnat", "Internet address type", Status::Warn, "Your provider shares one public address between customers (100.64.0.0/10). Hosting a game for people outside your home network needs a relay or the provider's help; joining other people's games is not affected." ); break; } }
	// 3. session-only checks
	const bool session = env.inSession && env.inSession();
	if ( !env.inSession ) add( "session", "Virtual network", Status::Skipped, "Not available on this system." );
	else if ( !session ) add( "session", "Virtual network", Status::Skipped, "You are not in a session right now; join or host one and run the check again for the session checks." );
	else {
		bool ad = env.virtualAdapterPresent ? env.virtualAdapterPresent() : false;
		add( "session", "Virtual network", ad ? Status::Ok : Status::Fail, ad ? "The GameLink adapter is present." : "A session is active but the GameLink network adapter was not found." );
		if ( env.firewallRuleExists ) { bool has = env.firewallRuleExists( kChatRule ); add( "firewall", "Windows Firewall rule for chat, voice and screen share", has ? Status::Ok : Status::Warn, has ? "The rule is present." : "The rule that lets friends on the virtual network reach chat, voice and screen share is missing, so those may not connect.", has ? "" : "firewall-chat" ); }
	}
	// 4. voice and screen share open a UDP socket on the virtual-LAN address (the port is chosen at random each time, so there is no fixed port to test)
	if ( session && env.canBindUdp && env.virtualIp ) { std::string ip = env.virtualIp(); if ( !ip.empty() ) { bool ok = env.canBindUdp( ip ); add( "udp-port", "Voice and screen-share socket", ok ? Status::Ok : Status::Fail, ok ? "A UDP socket can be opened on " + ip + "." : "A UDP socket could not be opened on " + ip + ". Check that the GameLink adapter is up, and that no security program blocks GameLink." ); } }
	// 5. servers
	bool clockDone = false;
	for ( auto &e : endpoints ) {
		if ( !e.enabled ) continue; ep::Health h = ep::CheckEndpoint( e, probes, env.nowMs ? env.nowMs() : 0 ); std::string title = "Server: " + e.name; std::string id = "endpoint:" + e.id;
		if ( h.state == "ok" ) add( id.c_str(), title, Status::Ok, h.rttMs >= 0 ? "Reachable, " + std::to_string( h.rttMs ) + " ms." : "Reachable." );
		else if ( h.state == "tls-mismatch" ) add( id.c_str(), title, Status::Fail, h.detail );
		else if ( h.state == "tls-unpinned" ) add( id.c_str(), title, Status::Warn, h.detail );
		else if ( h.state == "unreachable" ) add( id.c_str(), title, Status::Fail, "Not reachable: " + h.detail + ". Check the address, your internet connection and any firewall or VPN." );
		else add( id.c_str(), title, Status::Skipped, h.detail.empty() ? "Could not be checked here." : h.detail );
		// 6. clock (signed requests carry a timestamp): one reachable server is enough
		if ( !clockDone && h.state == "ok" && env.serverClock && env.nowMs && e.kind != ep::Kind::Update ) { int64_t st = 0; std::string err; if ( env.serverClock( e, st, err ) ) { clockDone = true; int64_t skew = env.nowMs() - st; if ( skew < 0 ) skew = -skew;
			if ( skew > 120000 ) add( "clock", "Computer clock", Status::Fail, "Your clock differs from the server's by about " + std::to_string( skew / 1000 ) + " seconds. Signed requests can be rejected when the time is off; turn on automatic time in Windows settings." );
			else add( "clock", "Computer clock", Status::Ok, "Within " + std::to_string( skew / 1000 + 1 ) + " s of the server." ); } }
	}
	return out;
}

std::vector<Repair> RepairSession::Catalog() {
	return { { "firewall-chat", "Allow chat, voice and screen share through Windows Firewall",
		"Adds ONE inbound Windows Firewall rule named \"GameLink Chat\" for the GameLink chat program, limited to the virtual-network addresses (not the internet).",
		"Removes that rule again. Nothing else is changed.", true } };
}
void RepairSession::LoadJournal() {
	applied_.clear(); std::ifstream in( journal_, std::ios::binary ); if ( !in ) return; std::ostringstream o; o << in.rdbuf(); Json j; if ( !ParseJson( o.str(), j ) || j.type != Json::Obj ) return;
	if ( auto *a = j.get( "applied" ) ) for ( auto &e : a->a ) if ( e.type == Json::Str ) applied_.push_back( e.s );
}
bool RepairSession::SaveJournal() const {
	std::ostringstream o; o << "{\"version\":1,\"applied\":["; for ( size_t i = 0; i < applied_.size(); ++i ) o << ( i ? "," : "" ) << "\"" << JsonEscape( applied_[i] ) << "\""; o << "]}";
	std::error_code ec; fs::path p( journal_ ); if ( p.has_parent_path() ) fs::create_directories( p.parent_path(), ec ); fs::path tmp = p; tmp += ".gl-tmp";
	{ std::ofstream out( tmp, std::ios::binary | std::ios::trunc ); if ( !out ) return false; out << o.str(); out.flush(); if ( !out ) return false; } fs::rename( tmp, p, ec ); return !ec;
}
bool RepairSession::Apply( const std::string &id, bool consent, std::string &err ) {
	if ( !consent ) { err = "The repair needs your explicit permission."; Log( env_, "repair-refused", id, false, "no consent" ); return false; }
	if ( id != "firewall-chat" ) { err = "Unknown repair."; return false; }
	if ( std::find( applied_.begin(), applied_.end(), id ) != applied_.end() ) { err = "This repair was already applied by GameLink; undo it first to apply it again."; return false; }
	if ( !env_.addFirewallRule ) { err = "Not available on this system."; return false; }
	if ( env_.firewallRuleExists && env_.firewallRuleExists( kChatRule ) ) { err = "The rule already exists, so there is nothing to repair."; return false; }   // never claim ownership of a rule someone else made
	std::string e2; if ( !env_.addFirewallRule( kChatRule, e2 ) ) { err = e2.empty() ? "Windows refused the change (administrator rights are needed)." : e2; Log( env_, "repair", id, false, err ); return false; }
	applied_.push_back( id ); if ( !SaveJournal() ) { std::string e3; if ( env_.removeFirewallRule ) env_.removeFirewallRule( kChatRule, e3 ); applied_.pop_back(); err = "The change could not be recorded, so it was rolled back."; Log( env_, "repair", id, false, err ); return false; }
	Log( env_, "repair", id, true, "applied with consent" ); return true;
}
bool RepairSession::Undo( const std::string &id, std::string &err ) {
	auto it = std::find( applied_.begin(), applied_.end(), id ); if ( it == applied_.end() ) { err = "GameLink did not make this change, so it will not undo it."; return false; }
	if ( !env_.removeFirewallRule ) { err = "Not available on this system."; return false; }
	std::string e2; if ( !env_.removeFirewallRule( kChatRule, e2 ) ) { err = e2.empty() ? "Windows refused the change." : e2; Log( env_, "repair-undo", id, false, err ); return false; }
	applied_.erase( it ); SaveJournal(); Log( env_, "repair-undo", id, true, "undone" ); return true;
}

std::string RedactText( const std::string &text ) {
	std::string s = text;
	s = std::regex_replace( s, std::regex( R"(([A-Za-z]:[\\/]+[Uu]sers[\\/]+)[^\\/\s"]+)" ), "$1<user>" );
	s = std::regex_replace( s, std::regex( R"((/home/|/Users/)[^/\s"]+)" ), "$1<user>" );
	s = std::regex_replace( s, std::regex( R"(\b([0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}\b)" ), "<mac>" );
	s = std::regex_replace( s, std::regex( R"(\b[0-9a-fA-F]{64}\b)" ), "<key>" );   // identity keys, pins, hashes: not needed to understand a network problem
	std::string out; std::regex ip( R"(\b(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})\b)" ); auto b = std::sregex_iterator( s.begin(), s.end(), ip ), e = std::sregex_iterator(); size_t last = 0;
	for ( auto it = b; it != e; ++it ) { const std::smatch &m = *it; out += s.substr( last, (size_t)m.position() - last ); uint32_t v; if ( ParseV4( m.str(), v ) && !IsPrivateLike( v ) ) out += m[1].str() + "." + m[2].str() + "." + m[3].str() + ".x"; else out += m.str(); last = (size_t)m.position() + (size_t)m.length(); }
	out += s.substr( last ); return out;
}
std::string ExportReport( const std::vector<Finding> &f, const std::vector<std::string> &applied, bool redact ) {
	std::ostringstream o; o << "GameLink network check\n";
	for ( auto &x : f ) o << "[" << StatusName( x.status ) << "] " << x.title << ": " << x.detail << "\n";
	if ( !applied.empty() ) { o << "Repairs applied by GameLink:"; for ( auto &a : applied ) o << " " << a; o << "\n"; }
	return redact ? RedactText( o.str() ) : o.str();
}
}

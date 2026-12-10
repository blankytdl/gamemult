#include <gl/engine.h>
#include <gl/http.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace gl {
std::vector<ServerProbe> ProbeServers( const std::vector<std::string> &servers, int samples, int perTryMs ) {
	// Probes run in parallel on detached threads. We return as soon as one server has finished all its samples and a
	// short grace period has passed for the others, so one blackholed (e.g. foreign) server never delays joining.
	struct State { std::mutex m; std::condition_variable cv; std::vector<ServerProbe> res; std::vector<bool> done; };
	auto st = std::make_shared<State>(); st->res.resize( servers.size() ); st->done.assign( servers.size(), false );
	for ( size_t i = 0; i < servers.size(); i++ ) st->res[i].hostPort = servers[i];
	for ( size_t i = 0; i < servers.size(); i++ ) std::thread( [st, i, servers, samples, perTryMs] {
		ServerProbe p; p.hostPort = servers[i]; std::string h; int port; std::vector<int> rtts;
		if ( SplitHostPort( servers[i], h, port ) ) for ( int s = 0; s < samples; s++ ) {
			auto t0 = std::chrono::steady_clock::now(); auto r = HttpRequest( "GET", h, port, "/v1/ping", "", {}, perTryMs );
			if ( r.error.empty() && r.status == 200 && r.body == "pong" ) rtts.push_back( (int)std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count() );
		}
		if ( !rtts.empty() ) { std::sort( rtts.begin(), rtts.end() ); p.rttMs = rtts[rtts.size() / 2]; p.reachable = true; }
		std::lock_guard<std::mutex> g( st->m ); st->res[i] = p; st->done[i] = true; st->cv.notify_all(); } ).detach();
	std::unique_lock<std::mutex> l( st->m ); const auto graceMs = std::chrono::milliseconds( 400 ); std::chrono::steady_clock::time_point firstOk{};
	for ( ;; ) {
		bool all = true, anyOk = false; for ( size_t i = 0; i < servers.size(); i++ ) { if ( !st->done[i] ) all = false; else if ( st->res[i].reachable ) anyOk = true; }
		if ( all ) break;
		if ( anyOk && firstOk == std::chrono::steady_clock::time_point{} ) firstOk = std::chrono::steady_clock::now();
		if ( anyOk && std::chrono::steady_clock::now() - firstOk >= graceMs ) break;
		st->cv.wait_for( l, std::chrono::milliseconds( 50 ) );
	}
	std::vector<ServerProbe> out = st->res;   // servers still measuring are reported unreachable (reachable=false)
	l.unlock();
	std::stable_sort( out.begin(), out.end(), []( const ServerProbe &a, const ServerProbe &b ) { if ( a.reachable != b.reachable ) return a.reachable; return a.rttMs < b.rttMs; } );
	return out;
}

Engine::Engine( vlan::PacketIO &io, EngineOptions o ) : io_( io ), o_( o ) {}
Engine::~Engine() { Leave(); }

bool Engine::StartTransport( const std::string &hostPort, const std::string &pinCa, std::string &err ) {
	TransportOptions to; if ( !SplitHostPort( hostPort, to.host, to.port ) ) { err = "invalid server address"; return false; }
	to.identityPath = o_.identityPath; to.pinnedCaPubHex = pinCa; to.relayOnly = o_.relayOnly; to.revocationPollMs = o_.revocationPollMs; to.tcpRelay = o_.tcpRelay; return t_.Start( to, err );
}

bool Engine::Host( const std::vector<std::string> &servers, std::string &code, std::string &err ) {
	if ( active_ ) { err = "already in a session"; return false; }
	if ( servers.empty() ) { err = "no server configured"; return false; }
	auto probes = ProbeServers( servers );
	if ( !probes[0].reachable ) { err = "no reachable GameLink server (check the server list or use LAN mode)"; return false; }
	if ( o_.onEvent ) for ( auto &p : probes ) o_.onEvent( "SERVER " + p.hostPort + ( p.reachable ? " " + std::to_string( p.rttMs ) + "ms" : " unreachable" ) );
	vlan::SessionConfig sc; sc.router = o_.router; sc.isHost = true; sc.onEvent = o_.onEvent; sc.password = o_.password; sc.requireApproval = o_.requireApproval;
	s_ = std::make_unique<vlan::Session>( t_, io_, sc );   // before Transport::Start (installs callbacks)
	std::string pin; if ( o_.serverPin && !o_.serverPin( probes[0].hostPort, pin, err ) ) { s_.reset(); return false; }
	if ( !StartTransport( probes[0].hostPort, pin, err ) ) { s_.reset(); return false; }
	if ( !s_->Start( err ) ) { t_.Stop(); s_.reset(); return false; }
	Invite iv; iv.servers = o_.advertiseServers.empty() ? servers : o_.advertiseServers;   // all of them: each joiner picks the fastest one reachable from THEIR location
	auto unhex = [&]( const std::string &h, uint8_t *o, size_t n ) { for ( size_t i = 0; i < n; i++ ) { unsigned v = 0; sscanf( h.substr( i * 2, 2 ).c_str(), "%2x", &v ); o[i] = (uint8_t)v; } };
	unhex( t_.CaPubHex(), iv.caPub.data(), 32 ); unhex( t_.MyId(), iv.host.data(), 32 );
	{ Identity r; r.CreateEphemeral(); std::string h = Sha256Hex( r.PublicHex() + std::to_string( std::chrono::steady_clock::now().time_since_epoch().count() ) ); unhex( h, iv.network.data(), 16 ); }
	iv.expires = o_.inviteValiditySec ? (int64_t)std::chrono::duration_cast<std::chrono::seconds>( std::chrono::system_clock::now().time_since_epoch() ).count() + o_.inviteValiditySec : 0;
	if ( !EncodeInvite( iv, code, err ) ) { s_->Stop(); t_.Stop(); s_.reset(); return false; }
	active_ = true; return true;
}

bool Engine::Join( const std::string &inviteCode, std::string &err ) {
	if ( active_ ) { err = "already in a session"; return false; }
	Invite iv; int64_t now = std::chrono::duration_cast<std::chrono::seconds>( std::chrono::system_clock::now().time_since_epoch() ).count();
	if ( !DecodeInvite( inviteCode, now, iv, err ) ) return false;
	auto probes = ProbeServers( iv.servers );
	if ( !probes[0].reachable ) { err = "none of the invite's servers is reachable from here"; return false; }
	if ( o_.onEvent ) for ( auto &p : probes ) o_.onEvent( "SERVER " + p.hostPort + ( p.reachable ? " " + std::to_string( p.rttMs ) + "ms" : " unreachable" ) );
	vlan::SessionConfig sc; sc.router = o_.router; sc.isHost = false; sc.hostHex = iv.HostHex(); sc.onEvent = o_.onEvent; sc.password = o_.password;
	s_ = std::make_unique<vlan::Session>( t_, io_, sc );
	if ( !StartTransport( probes[0].hostPort, iv.CaPubHex(), err ) ) { s_.reset(); return false; }   // pinned CA from the invite
	if ( !s_->Start( err ) ) { t_.Stop(); s_.reset(); return false; }
	active_ = true; return true;
}

void Engine::Leave() { if ( !active_ ) return; if ( s_ ) s_->Stop(); t_.Stop(); s_.reset(); active_ = false; }
}

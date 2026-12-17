#include <gl/service_core.h>
#include <gl/compat.h>
#include <gl/firewall.h>
#include <gl/http.h>
#include <gl/json.h>
#include <gl/netdiag.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>

namespace gl::svc {
namespace fs = std::filesystem;
// ---- LazyAdapter ----
void LazyAdapter::Attach( std::shared_ptr<vlan::PacketIO> io ) { std::lock_guard<std::mutex> g( mu_ ); io_ = std::move( io ); }
void LazyAdapter::Detach() { std::shared_ptr<vlan::PacketIO> old; { std::lock_guard<std::mutex> g( mu_ ); old = std::move( io_ ); } }   // destroyed outside the lock, after in-flight Read/Write return
bool LazyAdapter::Attached() const { std::lock_guard<std::mutex> g( mu_ ); return io_ != nullptr; }
int LazyAdapter::Read( uint8_t *buf, size_t cap, int timeoutMs ) {
	std::shared_ptr<vlan::PacketIO> io; { std::lock_guard<std::mutex> g( mu_ ); io = io_; }
	if ( !io ) { std::this_thread::sleep_for( std::chrono::milliseconds( timeoutMs > 0 ? timeoutMs : 1 ) ); return 0; }
	int n = io->Read( buf, cap, timeoutMs );
	if ( n < 0 ) { std::lock_guard<std::mutex> g( mu_ ); if ( io_ == io ) io_.reset(); return 0; }   // adapter died: go idle instead of ending the reader
	return n;
}
bool LazyAdapter::Write( const uint8_t *p, size_t n ) { std::shared_ptr<vlan::PacketIO> io; { std::lock_guard<std::mutex> g( mu_ ); io = io_; } return io && io->Write( p, n ); }

// ---- helpers ----
static std::string Err( const std::string &m ) { return "{\"ok\":false,\"error\":\"" + JsonEscape( m ) + "\"}"; }
static std::string Ok( const std::string &extra = "" ) { return extra.empty() ? "{\"ok\":true}" : "{\"ok\":true," + extra + "}"; }
static std::string Q( const std::string &s ) { return "\"" + JsonEscape( s ) + "\""; }
static const size_t kMaxRequest = 64 * 1024, kMaxEvents = 256;
static std::string ReadAll( const std::string &p ) { std::ifstream f( p, std::ios::binary ); std::stringstream ss; ss << f.rdbuf(); return f ? ss.str() : ""; }
static void WriteAll( const std::string &p, const std::string &d ) { if ( p.empty() ) return; std::string t = p + ".tmp"; { std::ofstream f( t, std::ios::binary | std::ios::trunc ); f << d; } std::error_code ec; fs::rename( t, p, ec ); }

ServiceCore::ServiceCore( ServiceOptions o ) : o_( std::move( o ) ) {
	if ( !o_.profilesPath.empty() ) { std::string t = ReadAll( o_.profilesPath ); if ( !t.empty() ) ParseProfiles( t, profiles_ ); }
	std::string err; if ( o_.identityPath.empty() || !identity_.LoadOrCreate( o_.identityPath, err ) ) identity_.CreateEphemeral();
	if ( !o_.userGamesFile.empty() ) { Json j; if ( ParseJson( ReadAll( o_.userGamesFile ), j ) && j.type == Json::Arr ) for ( auto &e : j.a ) if ( e.type == Json::Str ) userGames_.push_back( e.s ); }
	RecoverFromState(); InitManage();
	worker_ = std::thread( &ServiceCore::WorkerLoop, this ); presence_ = std::thread( &ServiceCore::PresenceLoop, this );
}
ServiceCore::~ServiceCore() {
	Shutdown(); { std::lock_guard<std::mutex> g( wMu_ ); wStop_ = true; } wCv_.notify_all(); { std::lock_guard<std::mutex> g( pMu_ ); pStop_ = true; } pCv_.notify_all();
	if ( worker_.joinable() ) worker_.join(); if ( presence_.joinable() ) presence_.join();
}

void ServiceCore::OnEvent( const std::string &e ) {
	{ std::lock_guard<std::mutex> g( evMu_ ); events_.push_back( e ); while ( events_.size() > kMaxEvents ) { events_.pop_front(); evBase_++; } }
	if ( o_.log ) o_.log( e );
	auto arg = [&]( size_t from ) { size_t sp = e.find( ' ', from ); return e.substr( from, sp == std::string::npos ? std::string::npos : sp - from ); };
	if ( e.rfind( "JOINREQ ", 0 ) == 0 ) { std::lock_guard<std::mutex> g( stateMu_ ); pendingReq_.insert( arg( 8 ) ); }
	else if ( e.rfind( "PEER ", 0 ) == 0 ) { std::lock_guard<std::mutex> g( stateMu_ ); pendingReq_.erase( arg( 5 ) ); }
	else if ( e.rfind( "LEFT ", 0 ) == 0 ) { std::lock_guard<std::mutex> g( stateMu_ ); pendingReq_.erase( arg( 5 ) ); }
	else if ( e.rfind( "REFUSED ", 0 ) == 0 ) { std::lock_guard<std::mutex> g( stateMu_ ); pendingReq_.erase( arg( 8 ) ); }
	else if ( e == "WAITING" ) { std::lock_guard<std::mutex> g( stateMu_ ); joinState_ = "waiting"; }
	else if ( e.rfind( "DENIED ", 0 ) == 0 ) { std::lock_guard<std::mutex> g( stateMu_ ); joinState_ = "denied:" + e.substr( 7 ); }
	if ( e.rfind( "VIP ", 0 ) == 0 ) {
		auto ip = vlan::ParseIp( e.substr( 4 ) ); if ( !ip ) return;
		{ std::lock_guard<std::mutex> g( stateMu_ ); vip_ = e.substr( 4 ); adapterState_ = "opening"; adapterErr_.clear(); if ( joinState_ == "waiting" || joinState_.empty() ) joinState_ = "admitted"; }
		{ std::lock_guard<std::mutex> g( wMu_ ); wq_.emplace_back( gen_.load(), *ip ); } wCv_.notify_one();   // never open the adapter on a network thread
	}
}

void ServiceCore::WorkerLoop() {
	for ( ;; ) {
		std::pair<uint64_t, uint32_t> t;
		{ std::unique_lock<std::mutex> l( wMu_ ); wCv_.wait( l, [&] { return wStop_ || !wq_.empty(); } ); if ( wStop_ ) return; t = wq_.front(); wq_.pop_front(); }
		if ( t.first != gen_.load() ) continue;   // the session this belonged to is gone
		std::string err; std::unique_ptr<vlan::PacketIO> io = o_.openAdapter ? o_.openAdapter( t.second, prefix_, mtu_, err ) : nullptr;
		std::lock_guard<std::mutex> g( stateMu_ );
		if ( t.first != gen_.load() ) continue;   // left while opening: drop it (io destroyed here)
		if ( !io ) { adapterState_ = "error"; adapterErr_ = err.empty() ? "adapter unavailable" : err; if ( o_.log ) o_.log( "ADAPTER-ERROR " + adapterErr_ ); continue; }
		lazy_.Attach( std::shared_ptr<vlan::PacketIO>( std::move( io ) ) ); adapterState_ = "up";
	}
}

// ---- games: Goldberg swap + firewall, undone on leave ----
void ServiceCore::SaveState() {
	std::lock_guard<std::mutex> g( stateMu_ );
	if ( game_.dir.empty() && serverRule_.empty() && chatRule_.empty() ) { std::error_code ec; if ( !o_.stateFile.empty() ) fs::remove( o_.stateFile, ec ); return; }
	WriteAll( o_.stateFile, "{\"dir\":" + Q( game_.dir ) + ",\"rule\":" + Q( game_.rule ) + ",\"swapped\":" + ( game_.swapped ? "true" : "false" ) + ",\"serverRule\":" + Q( serverRule_ ) + ",\"chatRule\":" + Q( chatRule_ ) + "}" );
}
void ServiceCore::RecoverFromState() {   // the service died with a game swapped: put everything back
	if ( o_.stateFile.empty() ) return; Json j; if ( !ParseJson( ReadAll( o_.stateFile ), j ) || j.type != Json::Obj ) return;
	std::string dir = j.str( "dir" ), rule = j.str( "rule" ), serverRule = j.str( "serverRule" ), chatRule = j.str( "chatRule" );
	if ( !dir.empty() ) { auto r = compat::Restore( dir ); if ( o_.log ) o_.log( r.ok ? "recovered game folder " + dir : "recover failed: " + r.error ); }
	for ( auto *r : { &rule, &serverRule, &chatRule } ) if ( !r->empty() && o_.runNetsh ) { std::vector<std::string> argv; std::string err, out; if ( firewall::BuildDeleteRule( *r, argv, err ) ) o_.runNetsh( argv, out ); }   // the game rule and the built-in server's rule
	std::error_code ec; fs::remove( o_.stateFile, ec );
}

bool ServiceCore::PrepareGame( const Json &req, std::string &err ) {
	std::string dir = req.str( "game" ); if ( dir.empty() ) return true;
	fs::path p( dir ); std::error_code ec;
	if ( !p.is_absolute() || !fs::is_directory( p, ec ) ) { err = "the game folder does not exist"; return false; }
	bool imp = o_.beginCaller && o_.beginCaller();
	if ( o_.beginCaller && !imp ) { err = "cannot verify the calling user"; return false; }
	struct Guard { const ServiceCore *c; bool on; ~Guard() { if ( on && c->o_.endCaller ) c->o_.endCaller(); } } guard{ this, imp };   // every file change below runs as the user, not as SYSTEM
	auto sc = compat::Scan( p );
	if ( !sc.blockers.empty() ) { err = "GameLink will not modify this game: anti-cheat detected (" + sc.blockers[0] + ")"; return false; }
	bool swapped = false;
	std::string gmode = "bundled", gdir; if ( auto *g = req.get( "gbe" ) ) { if ( g->type != Json::Obj ) { err = "the Goldberg choice is malformed"; return false; } gmode = g->str( "mode", "bundled" ); gdir = g->str( "dir" ); }
	if ( gmode != "bundled" && gmode != "custom" && gmode != "existing" ) { err = "unknown Goldberg choice \"" + gmode.substr( 0, 20 ) + "\" (use bundled, custom or existing)"; return false; }
	if ( !sc.steamApiDlls.empty() ) {
		if ( sc.alreadyEmulated && !sc.adoptable ) { err = "a different Steam emulator is already set up in this game; GameLink will not touch it"; return false; }
		compat::InstallRequest r; r.gameDir = p; r.gbeDir = o_.gbeDir; r.gbeVersion = "bundled"; fs::path stage; struct StageGuard { fs::path p; ~StageGuard() { std::error_code e; if ( !p.empty() ) fs::remove_all( p, e ); } } sg;
		if ( gmode == "existing" ) {   // adopt what the game already has: nothing is replaced
			if ( !sc.adoptable ) { err = "You chose \"Use existing Goldberg\", but this game has no Goldberg of its own to use. Choose the bundled build or your own build for this game."; return false; }
			r.gbeVersion = "existing";
		} else if ( gmode == "custom" ) {
			if ( sc.adoptable ) { err = "This game already has a Goldberg installed. GameLink will not replace it with your custom build; choose \"Use existing Goldberg\" for this game, or remove that Goldberg first."; return false; }
			auto chk = compat::CheckGbeDir( fs::path( gdir ) ); if ( !chk.ok ) { err = "Your custom Goldberg build cannot be used: " + chk.error; return false; }
			for ( auto &t : sc.targets ) {   // the build must have the DLL this game needs, in the game's own architecture
				if ( t.arch == compat::Arch::X64 && !chk.x64.present ) { err = "This game uses a 64-bit steam_api64.dll, but your custom build has no 64-bit DLL (found: " + chk.summary + ")."; return false; }
				if ( t.arch == compat::Arch::X86 && !chk.x86.present ) { err = "This game uses a 32-bit steam_api.dll, but your custom build has no 32-bit DLL (found: " + chk.summary + ")."; return false; }
				if ( t.arch == compat::Arch::Unknown ) { err = "GameLink could not tell whether " + t.dll.generic_string() + " is 32-bit or 64-bit, so it will not replace it."; return false; }
			}
			std::error_code se; fs::path base = o_.stateFile.empty() ? fs::temp_directory_path( se ) : fs::path( o_.stateFile ).parent_path(); stage = base / ( "gbe-stage-" + std::to_string( (long long)std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::system_clock::now().time_since_epoch() ).count() ) ); sg.p = stage;
			auto st = compat::StageGbe( chk, stage ); if ( !st.ok ) { err = "Your custom Goldberg build could not be prepared: " + st.error; return false; }
			r.gbeDir = stage; r.gbeVersion = "custom:" + ( chk.x64.present ? chk.x64.sha256 : chk.x86.sha256 ).substr( 0, 12 );
		} else if ( !sc.adoptable && o_.gbeDir.empty() ) { err = "the Goldberg files are not installed (see scripts/fetch-gbe)"; return false; }
		r.playerName = compat::SanitizeName( req.str( "name", "Player" ) ); r.playerPublicHex = identity_.PublicHex();
		r.broadcastPeers = { vlan::IpToString( network_ | ( ~0u >> prefix_ ) ), vlan::IpToString( network_ + 1 ) };   // virtual broadcast + the host (always .1)
		auto res = compat::Install( r );
		if ( !res.ok ) { auto rec = compat::Recover( p ); if ( o_.log ) o_.log( rec.ok ? "install failed; the game folder was rolled back" : "install failed; rollback problem: " + rec.error ); err = "Steamworks setup failed: " + res.error; return false; }   // a half-done install is undone here, not left for later
		if ( o_.log ) { o_.log( std::string( "game setup (" ) + ( res.mode.empty() ? "swap" : res.mode ) + ", layout " + sc.layout + ", Goldberg " + gmode + "): " + std::to_string( res.actions.size() ) + " action(s)" ); for ( auto &a : res.actions ) o_.log( "  " + a ); }
		swapped = true;
	}
	if ( guard.on && o_.endCaller ) o_.endCaller(); guard.on = false;   // back to SYSTEM for the firewall
	std::string rule, exe = req.str( "exe" ); if ( exe.empty() ) exe = games::GuessExe( p, p.filename().string() );
	if ( !exe.empty() && o_.runNetsh ) {
		fs::path e( exe ); bool inside = false; auto rel = e.lexically_relative( p ); if ( !rel.empty() && *rel.begin() != ".." ) inside = true;
		std::string name = "GameLink " + Sha256Hex( exe ).substr( 0, 12 ), cidr = vlan::IpToString( network_ ) + "/" + std::to_string( prefix_ ); std::vector<std::string> argv; std::string ferr, out;
		if ( inside && e.extension() == ".exe" && firewall::BuildAddRule( name, exe, cidr, argv, ferr ) && o_.runNetsh( argv, out ) ) rule = name;
		else if ( o_.log ) o_.log( "FIREWALL-ERROR " + ( inside ? ferr + out : std::string( "executable is outside the game folder" ) ) );
	}
	{ std::lock_guard<std::mutex> g( stateMu_ ); game_ = { dir, exe, rule, swapped }; }
	SaveState(); return true;
}
void ServiceCore::UndoGame() {
	ActiveGame g; { std::lock_guard<std::mutex> l( stateMu_ ); g = game_; game_ = {}; }
	if ( g.dir.empty() ) return;
	if ( g.swapped ) { bool imp = o_.beginCaller && o_.beginCaller(); auto r = compat::Restore( g.dir ); if ( imp && o_.endCaller ) o_.endCaller(); if ( !r.ok && o_.log ) o_.log( "RESTORE-ERROR " + r.error ); }
	if ( !g.rule.empty() && o_.runNetsh ) { std::vector<std::string> argv; std::string err, out; if ( firewall::BuildDeleteRule( g.rule, argv, err ) ) o_.runNetsh( argv, out ); }
	SaveState();
}

// The chat app listens on this PC's virtual-LAN address. Windows Firewall would block it, so for the length of a session the service opens
// that one program to the virtual network's address range (never to the internet or the local network). Failure only costs the chat.
void ServiceCore::AddChatRule() {
	if ( o_.chatExe.empty() || !o_.runNetsh ) return; std::string name = "GameLink Chat", cidr = vlan::IpToString( network_ ) + "/" + std::to_string( prefix_ ); std::vector<std::string> argv; std::string err, out;
	if ( firewall::BuildDeleteRule( name, argv, err ) ) o_.runNetsh( argv, out );   // a leftover from a crash would otherwise be duplicated
	if ( firewall::BuildAddRule( name, o_.chatExe, cidr, argv, err ) && o_.runNetsh( argv, out ) ) { { std::lock_guard<std::mutex> g( stateMu_ ); chatRule_ = name; } SaveState(); }
	else if ( o_.log ) o_.log( "FIREWALL-ERROR chat rule: " + err + out );
}
void ServiceCore::DropChatRule() {
	std::string r; { std::lock_guard<std::mutex> g( stateMu_ ); r = chatRule_; chatRule_.clear(); } if ( r.empty() ) return;
	if ( o_.runNetsh ) { std::vector<std::string> argv; std::string err, out; if ( firewall::BuildDeleteRule( r, argv, err ) ) o_.runNetsh( argv, out ); } SaveState();
}
bool ServiceCore::SetupEngine( const Json &req, std::string &err ) {
	EngineOptions eo; eo.identityPath = o_.identityPath; eo.relayOnly = false; eo.revocationPollMs = o_.revocationPollMs;
	if ( auto *r = req.get( "relayOnly" ) ) eo.relayOnly = r->type == Json::Bool && r->b;
	if ( auto *a = req.get( "approval" ) ) eo.requireApproval = a->type == Json::Bool && a->b;
	{ std::string tr = req.str( "tcpRelay", o_.tcpRelay ); if ( tr != "auto" && tr != "always" && tr != "never" ) { err = "tcpRelay must be auto, always or never"; return false; } eo.tcpRelay = tr; }
	eo.password = req.str( "password" ); if ( eo.password.size() > 64 ) { err = "password too long (64 characters at most)"; return false; }
	std::string pid = req.str( "profile" );
	if ( !pid.empty() ) { auto it = profiles_.find( pid ); if ( it == profiles_.end() ) { err = "unknown game profile"; return false; } eo.router.profile = &it->second; }
	eo.serverPin = [this]( const std::string &hp, std::string &pin, std::string &perr ) -> bool {   // a confirmed server is pinned; an unknown one is used with a warning (or refused if the operator asked for that)
		std::string warn; bool ok; { std::lock_guard<std::mutex> g( trustedMu_ ); ok = ResolveServerPin( trusted_.get(), o_.requireTrustedServers, hp, pin, perr, warn ); }
		if ( ok && !warn.empty() ) { std::lock_guard<std::mutex> sg( stateMu_ ); hostWarnings_.push_back( warn ); } return ok;
	};
	mtu_ = eo.router.mtu; prefix_ = eo.router.prefix; network_ = eo.router.network; AddChatRule();
	{ std::lock_guard<std::mutex> g( stateMu_ ); joinState_.clear(); pendingReq_.clear(); }
	eo.onEvent = [this]( const std::string &e ) { OnEvent( e ); };
	engine_ = std::make_shared<Engine>( lazy_, eo ); return true;
}

void ServiceCore::TeardownLocked() {   // cmdMu_ held
	gen_++;
	announcer_.reset();
	{ std::lock_guard<std::mutex> g( pMu_ ); pInvite_.clear(); if ( pStatus_ == "ingame" ) pStatus_ = "online"; }
	pCv_.notify_all();   // friends must stop seeing a dead invite right away, not at the next heartbeat
	std::shared_ptr<Engine> e; { std::lock_guard<std::mutex> g( stateMu_ ); e = std::move( engine_ ); }
	if ( e ) { std::unique_lock<std::shared_mutex> x( engMu_ ); e->Leave(); }   // stops the session's reader first, then the transport; status/approve wait (or skip) meanwhile
	lazy_.Detach(); e.reset();
	if ( builtin_ ) builtin_->Stop();   // after the session: the server is killed, the router ports closed, the firewall rule removed
	{ std::lock_guard<std::mutex> g( stateMu_ ); hostWarnings_.clear(); serverRule_.clear(); builtinOn_ = false; }
	DropChatRule();
	SaveState(); UndoGame();
	std::lock_guard<std::mutex> g( stateMu_ ); state_ = "idle"; vip_.clear(); adapterState_ = "none"; adapterErr_.clear(); joinState_.clear(); pendingReq_.clear();
}

bool ServiceCore::StartBuiltin( const Json &req, std::vector<std::string> &servers, std::string &err ) {
	if ( !builtin_ ) builtin_ = std::make_unique<BuiltinHost>( o_.builtinHost );
	bool useUpnp = true; if ( auto *u = req.get( "upnp" ) ) if ( u->type == Json::Bool ) useUpnp = u->b;
	std::string pub = req.str( "publicHost" ); if ( pub.size() > 200 ) { err = "the public address is too long"; return false; }
	std::vector<std::string> vlanIps;   // External VLAN: the GUI names the adapter; the service looks the address up NOW and refuses to host on a dead one (BuiltinHost checks it again)
	if ( std::string va = req.str( "vlanAdapter" ); !va.empty() ) {
		auto raw = o_.vlanAdapters ? o_.vlanAdapters() : vlan::ListAdapters(); auto list = vlan::DetectAdapters( raw ); const vlan::VlanAdapter *ad = vlan::FindAdapterFor( list, va, "" ); std::string why;
		if ( !ad ) { err = "The virtual network adapter \"" + va + "\" was not found. Is your VPN app running and connected?"; return false; }
		vlanIps = vlan::HostAddressesFor( ad, why ); if ( vlanIps.empty() ) { err = why; return false; }
	}
	BuiltinHostResult res; if ( !builtin_->Start( pub, useUpnp, res, err, vlanIps ) ) return false;
	servers = res.servers; engine_->SetAdvertiseServers( res.inviteServers );
	{ std::lock_guard<std::mutex> g( stateMu_ ); hostWarnings_ = res.warnings; serverRule_ = res.firewallRule; builtinOn_ = true; }
	SaveState();   // a crash from here on is cleaned up at the next start (RecoverFromState)
	return true;
}

std::string ServiceCore::DoHost( const Json &req ) {
	std::lock_guard<std::mutex> c( cmdMu_ );
	{ std::lock_guard<std::mutex> g( stateMu_ ); if ( state_ != "idle" ) return Err( "already in a session" ); state_ = "starting"; }
	std::vector<std::string> servers; if ( auto *a = req.get( "servers" ) ) if ( a->type == Json::Arr ) for ( auto &s : a->a ) if ( s.type == Json::Str && s.s.size() < 256 && servers.size() < 16 ) servers.push_back( s.s );
	std::string err, code; const bool builtin = servers.empty();   // no servers given = host on this PC with the built-in server
	if ( SetupEngine( req, err ) && PrepareGame( req, err ) && ( !builtin || StartBuiltin( req, servers, err ) ) ) {
		gen_++;
		if ( engine_->Host( servers, code, err ) ) {
			{ std::lock_guard<std::mutex> g( stateMu_ ); state_ = "hosting"; }
			if ( auto *an = req.get( "announce" ) ) if ( an->type == Json::Bool && an->b ) {   // show up in friends' lists with a join invite
				// Friends live on the GameLink server the player added in Settings. With the built-in server, servers[0] is this PC's own loopback server, which no friend can ask, so use the friends server the GUI sent (or the last one used).
				std::string fsrv = builtin ? req.str( "friendsServer" ) : servers[0];
				{ std::lock_guard<std::mutex> g( pMu_ ); if ( fsrv.empty() && builtin ) fsrv = lastServer_.empty() ? pServer_ : lastServer_; }
				if ( fsrv.empty() ) { std::lock_guard<std::mutex> g( stateMu_ ); hostWarnings_.push_back( "Your friends cannot see this session: no GameLink server is set in Settings. Friends can still join with your invite code." ); }
				else { { std::lock_guard<std::mutex> g( pMu_ ); pServer_ = fsrv; if ( pName_.empty() ) pName_ = req.str( "name", "Player" ); pStatus_ = "ingame"; pGame_ = req.str( "gameName", fs::path( req.str( "game" ) ).filename().string() ); pInvite_ = code; } pCv_.notify_all(); }
			}
			if ( auto *l = req.get( "lan" ) ) if ( l->type == Json::Bool && l->b ) {   // announce on the local network too: no server or internet needed to find us
				std::string payload = "{\"game\":" + Q( req.str( "gameName", fs::path( req.str( "game" ) ).filename().string() ) ) + ",\"name\":" + Q( req.str( "name", "Player" ) ) + ",\"invite\":" + Q( code ) + ",\"pw\":" + ( req.str( "password" ).empty() ? "false" : "true" ) + ",\"approval\":" + ( [&] { auto *a = req.get( "approval" ); return a && a->type == Json::Bool && a->b; }() ? "true" : "false" ) + "}";
				std::vector<std::string> targets = o_.lanTargets; if ( targets.empty() ) targets = { "255.255.255.255:" + std::to_string( o_.lanPort ), "239.255.77.77:" + std::to_string( o_.lanPort ) };
				if ( payload.size() <= lan::kMaxPayload ) announcer_ = std::make_unique<lan::Announcer>( identity_, [payload] { return payload; }, targets, 2000 );
			}
			std::string extra = "\"invite\":" + Q( code ) + ",\"builtin\":" + ( builtin ? "true" : "false" ) + ",\"warnings\":[";
			{ std::lock_guard<std::mutex> g( stateMu_ ); for ( size_t i = 0; i < hostWarnings_.size(); i++ ) extra += ( i ? "," : "" ) + Q( hostWarnings_[i] ); }
			return Ok( extra + "]" );
		}
	}
	TeardownLocked(); return Err( err );
}
std::string ServiceCore::DoJoin( const Json &req ) {
	std::lock_guard<std::mutex> c( cmdMu_ );
	{ std::lock_guard<std::mutex> g( stateMu_ ); if ( state_ != "idle" ) return Err( "already in a session" ); state_ = "starting"; }
	std::string invite = req.str( "invite" ), err;
	if ( invite.empty() || invite.size() > 4096 ) err = "missing or oversized invite";
	else if ( std::string extra = req.str( "extraServer" ); !extra.empty() && !vlan::AddServerToInvite( invite, extra, (int64_t)std::chrono::duration_cast<std::chrono::seconds>( std::chrono::system_clock::now().time_since_epoch() ).count(), invite, err ) ) {}   // External VLAN: try the typed address first
	else if ( SetupEngine( req, err ) && PrepareGame( req, err ) ) { gen_++; if ( engine_->Join( invite, err ) ) { std::lock_guard<std::mutex> g( stateMu_ ); state_ = "joined"; return Ok(); } }
	TeardownLocked(); return Err( err );
}
std::string ServiceCore::DoLeave() {
	std::lock_guard<std::mutex> c( cmdMu_ );
	{ std::lock_guard<std::mutex> g( stateMu_ ); if ( state_ == "idle" ) return Ok(); state_ = "leaving"; }
	TeardownLocked(); return Ok();
}

std::string ServiceCore::DoStatus() {
	std::string state, vip, ad, adErr, joinState, rule, gameDir; bool swapped, builtin; std::shared_ptr<Engine> e; std::vector<std::string> pend, warn;
	{ std::lock_guard<std::mutex> g( stateMu_ ); state = state_; vip = vip_; ad = adapterState_; adErr = adapterErr_; joinState = joinState_; gameDir = game_.dir; swapped = game_.swapped; rule = game_.rule; builtin = builtinOn_; warn = hostWarnings_;
	  pend.assign( pendingReq_.begin(), pendingReq_.end() ); if ( state_ == "hosting" || state_ == "joined" ) e = engine_; }   // NOT held below: session callbacks take stateMu_ while holding the session lock
	std::ostringstream o; o << "\"state\":" << Q( state ) << ",\"vip\":" << Q( vip ) << ",\"adapter\":" << Q( ad ) << ",\"adapterError\":" << Q( adErr ) << ",\"joinState\":" << Q( joinState ); (void)0;
	size_t peers = 0; std::string drops = "{}", list = "[]"; bool tunnel = false;
	std::shared_lock<std::shared_mutex> sl( engMu_, std::try_to_lock );   // a teardown in progress: report the basics only
	if ( e && sl.owns_lock() && e->session() ) {
		tunnel = e->transport().TunnelActive(); auto *s = e->session(); peers = s->PeerCount(); drops = "{"; bool first = true;
		for ( auto &kv : s->DropCounts() ) { drops += std::string( first ? "" : "," ) + Q( kv.first ) + ":" + std::to_string( kv.second ); first = false; } drops += "}";
		list = "["; first = true; for ( auto &p : s->Peers() ) { list += std::string( first ? "" : "," ) + "{\"key\":" + Q( p.key ) + ",\"ip\":" + Q( p.ip ) + ",\"pingMs\":" + std::to_string( p.pingMs ) + ",\"relayed\":" + ( p.relayed ? "true" : "false" ) + ",\"quality\":" + std::to_string( p.quality ) + "}"; first = false; } list += "]";
	}
	o << ",\"relayMode\":" << Q( tunnel ? "tls-tunnel" : "udp" ) << ",\"peers\":" << peers << ",\"drops\":" << drops << ",\"peerList\":" << list << ",\"pending\":[";
	for ( size_t i = 0; i < pend.size(); i++ ) o << ( i ? "," : "" ) << Q( pend[i] );
	o << "],\"builtin\":" << ( builtin ? "true" : "false" ) << ",\"warnings\":["; for ( size_t i = 0; i < warn.size(); i++ ) o << ( i ? "," : "" ) << Q( warn[i] );
	o << "],\"game\":" << ( gameDir.empty() ? std::string( "null" ) : "{\"dir\":" + Q( gameDir ) + ",\"swapped\":" + ( swapped ? "true" : "false" ) + ",\"firewall\":" + ( rule.empty() ? "false" : "true" ) + "}" );
	return Ok( o.str() );
}
std::string ServiceCore::DoDecide( const Json &req, int what ) {   // 0 approve, 1 deny, 2 kick
	std::string key = req.str( "key" ); if ( key.size() != 64 ) return Err( "missing or invalid player key" );
	std::shared_ptr<Engine> e; { std::lock_guard<std::mutex> g( stateMu_ ); if ( state_ == "hosting" ) e = engine_; }
	if ( !e ) return Err( "not hosting a session" );
	std::shared_lock<std::shared_mutex> sl( engMu_ ); if ( !e->session() ) return Err( "not hosting a session" );
	bool ok = what == 0 ? e->session()->Approve( key ) : what == 1 ? e->session()->Deny( key ) : e->session()->KickPeer( key, [&] { auto *b = req.get( "ban" ); return b && b->type == Json::Bool && b->b; }() );
	return ok ? Ok() : Err( what == 2 ? "no such member" : "no such waiting request" );
}
std::string ServiceCore::DoLanList() {
	{ std::lock_guard<std::mutex> g( stateMu_ ); if ( !lanListening_ ) { std::string err; if ( !lanListener_.Start( o_.lanPort, 7000, err ) ) return Err( err ); lanListening_ = true; } }
	std::string out = "\"sessions\":["; bool first = true; long long now = lan::NowMs();
	for ( auto &s : lanListener_.Sessions() ) {
		if ( s.hostHex == identity_.PublicHex() ) continue;   // not ourselves
		Json j; if ( !ParseJson( s.payload, j ) || j.type != Json::Obj || j.str( "invite" ).rfind( "GL1-", 0 ) != 0 ) continue;   // announcements are untrusted text: only well-formed invites are listed
		auto flag = [&]( const char *k ) { auto *v = j.get( k ); return v && v->type == Json::Bool && v->b; };
		out += std::string( first ? "" : "," ) + "{\"host\":" + Q( s.hostHex ) + ",\"from\":" + Q( s.from ) + ",\"ageMs\":" + std::to_string( now - s.lastSeenMs ) + ",\"game\":" + Q( j.str( "game" ).substr( 0, 64 ) ) + ",\"name\":" + Q( j.str( "name" ).substr( 0, 32 ) ) + ",\"invite\":" + Q( j.str( "invite" ) ) + ",\"password\":" + ( flag( "pw" ) ? "true" : "false" ) + ",\"approval\":" + ( flag( "approval" ) ? "true" : "false" ) + "}"; first = false;
	}
	return Ok( out + "]" );
}
std::string ServiceCore::DoEvents( const Json &req ) {
	std::lock_guard<std::mutex> g( evMu_ ); uint64_t since = (uint64_t)std::max( 0.0, req.num( "since", 0 ) ); if ( since < evBase_ ) since = evBase_;
	std::string out = "\"events\":["; bool first = true; uint64_t n = since;
	for ( ; n < evBase_ + events_.size(); n++ ) { out += std::string( first ? "" : "," ) + Q( events_[n - evBase_] ); first = false; }
	return Ok( "\"next\":" + std::to_string( n ) + "," + out + "]" );
}
// MiniLAN's tips talk about its old 100.77.x.x network; GameLink's virtual LAN is 10.77.0.x. games.json stays untouched (so it can be re-synced), the text is corrected when shown.
static std::string FixTip( std::string t ) {
	for ( size_t p; ( p = t.find( "100.77.x.x" ) ) != std::string::npos; ) t.replace( p, 10, "10.77.0.x" );
	for ( size_t p; ( p = t.find( "100.77" ) ) != std::string::npos; ) t.replace( p, 6, "10.77.0.x" );   // "the host's 100.77 IP"
	return t;
}
std::string ServiceCore::DoProfiles() {
	std::string out = "\"profiles\":["; bool first = true;
	for ( auto &kv : profiles_ ) { out += std::string( first ? "" : "," ) + "{\"id\":" + Q( kv.first ) + ",\"title\":" + Q( kv.second.title ) + ",\"tip\":" + Q( FixTip( kv.second.tip ) ) + "}"; first = false; }
	return Ok( out + "]" );
}

std::string ServiceCore::DoGames() {
	std::vector<std::string> roots = o_.steamRoots ? o_.steamRoots() : std::vector<std::string>(); std::vector<std::string> loose; { std::lock_guard<std::mutex> g( stateMu_ ); loose = userGames_; }
	bool imp = o_.beginCaller && o_.beginCaller();   // list what the CALLER can see
	auto v = games::Detect( roots, loose, profiles_ ); if ( imp && o_.endCaller ) o_.endCaller();
	std::string out = "\"games\":["; bool first = true;
	for ( auto &g : v ) {
		out += std::string( first ? "" : "," ) + "{\"id\":" + Q( g.id ) + ",\"title\":" + Q( g.title ) + ",\"dir\":" + Q( g.dir ) + ",\"exe\":" + Q( g.exe ) + ",\"category\":" + Q( g.category ) + ",\"profile\":" + Q( g.profileId ) + ",\"appId\":" + std::to_string( g.appId ) + ",\"emulated\":" + ( g.emulated ? "true" : "false" ) + ",\"blockers\":[";
		for ( size_t i = 0; i < g.blockers.size(); i++ ) out += ( i ? "," : "" ) + Q( g.blockers[i] ); out += "]}"; first = false;
	}
	return Ok( out + "]" );
}
std::string ServiceCore::DoAddGame( const Json &req, bool add ) {
	std::string dir = req.str( "dir" ); std::error_code ec;
	if ( add && ( !fs::path( dir ).is_absolute() || !fs::is_directory( dir, ec ) ) ) return Err( "the folder does not exist" );
	std::string text;
	{ std::lock_guard<std::mutex> g( stateMu_ ); auto it = std::find( userGames_.begin(), userGames_.end(), dir );
	  if ( add && it == userGames_.end() ) userGames_.push_back( dir ); if ( !add && it != userGames_.end() ) userGames_.erase( it );
	  if ( userGames_.size() > 500 ) { userGames_.pop_back(); return Err( "too many games" ); }
	  text = "["; for ( size_t i = 0; i < userGames_.size(); i++ ) text += ( i ? "," : "" ) + Q( userGames_[i] ); text += "]"; }
	WriteAll( o_.userGamesFile, text ); return Ok();
}

std::string ServiceCore::DoDiag( const Json &req ) {
	std::vector<std::string> servers; if ( auto *a = req.get( "servers" ) ) if ( a->type == Json::Arr ) for ( auto &s : a->a ) if ( s.type == Json::Str && servers.size() < 8 ) servers.push_back( s.s );
	if ( servers.empty() && !lastServer_.empty() ) servers.push_back( lastServer_ ); if ( servers.empty() ) return Err( "no servers given" );
	int samples = (int)std::min( 20.0, std::max( 1.0, req.num( "samples", 5 ) ) );
	struct R { std::string server; std::vector<int> rtt; int lost = 0; }; std::vector<R> res( servers.size() ); std::vector<std::thread> th;
	for ( size_t i = 0; i < servers.size(); i++ ) th.emplace_back( [&, i] {
		res[i].server = servers[i]; std::string h; int port; if ( !SplitHostPort( servers[i], h, port ) ) { res[i].lost = samples; return; }
		for ( int s = 0; s < samples; s++ ) { auto t0 = std::chrono::steady_clock::now(); auto r = HttpRequest( "GET", h, port, "/v1/ping", "", {}, 1500 );
			if ( r.error.empty() && r.status == 200 && r.body == "pong" ) res[i].rtt.push_back( (int)std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - t0 ).count() ); else res[i].lost++; } } );
	for ( auto &t : th ) t.join();
	std::string out = "\"servers\":["; bool first = true;
	for ( auto &r : res ) {
		int mn = 0, mx = 0; double avg = 0, jit = 0; if ( !r.rtt.empty() ) { mn = *std::min_element( r.rtt.begin(), r.rtt.end() ); mx = *std::max_element( r.rtt.begin(), r.rtt.end() ); for ( int v : r.rtt ) avg += v; avg /= r.rtt.size(); for ( size_t i = 1; i < r.rtt.size(); i++ ) jit += std::abs( r.rtt[i] - r.rtt[i - 1] ); if ( r.rtt.size() > 1 ) jit /= ( r.rtt.size() - 1 ); }
		out += std::string( first ? "" : "," ) + "{\"server\":" + Q( r.server ) + ",\"reachable\":" + ( r.rtt.empty() ? "false" : "true" ) + ",\"minMs\":" + std::to_string( mn ) + ",\"avgMs\":" + std::to_string( (int)avg ) + ",\"maxMs\":" + std::to_string( mx ) + ",\"jitterMs\":" + std::to_string( (int)jit ) + ",\"lossPercent\":" + std::to_string( r.lost * 100 / samples ) + "}"; first = false;
	}
	return Ok( out + "]" );
}

// ---- friends / presence (signed requests to the GameLink server; independent of any session) ----
std::string ServiceCore::ServerCall( const Json &req, const char *method, const std::string &path, const std::string &body, std::string &outBody, int &status ) {
	std::string server = req.str( "server" ); if ( server.empty() ) { std::lock_guard<std::mutex> g( pMu_ ); server = lastServer_.empty() ? pServer_ : lastServer_; }
	std::string h; int port; if ( server.empty() ) return "no GameLink server is set: add one in Settings (friends need a server; hosting on this PC does not)"; if ( !SplitHostPort( server, h, port ) ) return "the GameLink server address is not valid: " + server;
	{ std::lock_guard<std::mutex> g( pMu_ ); lastServer_ = server; }
	auto r = SignedRequest( identity_, method, h, port, path, body, 4000 ); if ( !r.error.empty() ) return "server unreachable: " + r.error;
	outBody = r.body; status = r.status; return "";
}
std::string ServiceCore::DoFriends( const std::string &cmd, const Json &req ) {
	if ( cmd == "presence" ) {
		std::string st = req.str( "status", "online" ); if ( st != "online" && st != "ingame" && st != "away" && st != "offline" ) return Err( "bad status" );
		{ std::lock_guard<std::mutex> g( pMu_ ); std::string sv = req.str( "server" ); if ( !sv.empty() ) pServer_ = sv; pName_ = req.str( "name", pName_ ); pGame_ = req.str( "game" ); pStatus_ = st == "offline" ? "" : st; if ( pServer_.empty() && st != "offline" ) { pStatus_.clear(); return Err( "no GameLink server is set: add one in Settings (friends need a server; hosting on this PC does not)" ); } }
		pCv_.notify_all(); return Ok();
	}
	std::string body, out; int st = 0; const char *method = "GET"; std::string path = "/v1/friends";
	if ( cmd == "friend_add" || cmd == "friend_remove" ) {
		std::string key = req.str( "key" ); if ( key.size() != 64 ) return Err( "missing or invalid player key" );
		method = "POST"; path = cmd == "friend_add" ? "/v1/friends/add" : "/v1/friends/remove"; body = "{\"key\":" + Q( key ) + "}";
	}
	std::string e = ServerCall( req, method, path, body, out, st ); if ( !e.empty() ) return Err( e );
	if ( st == 403 ) return Err( "this player key has been revoked by the server" );
	if ( st != 200 && st != 204 ) return Err( "server refused the request (HTTP " + std::to_string( st ) + ")" );
	if ( cmd == "friends" ) { Json j; if ( !ParseJson( out, j ) ) return Err( "unexpected server answer" ); while ( !out.empty() && isspace( (unsigned char)out.back() ) ) out.pop_back(); std::replace( out.begin(), out.end(), '\n', ' ' ); return Ok( "\"data\":" + out ); }   // one line: the pipe protocol is line-based
	return Ok();
}
void ServiceCore::PresenceLoop() {
	std::unique_lock<std::mutex> l( pMu_ );
	while ( !pStop_ ) {
		if ( !pStatus_.empty() && !pServer_.empty() ) {
			std::string server = pServer_, body = "{\"name\":" + Q( pName_ ) + ",\"status\":" + Q( pStatus_ ) + ",\"game\":" + Q( pGame_ ) + ( pInvite_.empty() ? "" : ",\"invite\":" + Q( pInvite_ ) ) + "}";
			l.unlock(); std::string h; int port; if ( SplitHostPort( server, h, port ) ) SignedRequest( identity_, "POST", h, port, "/v1/presence", body, 4000 ); l.lock();
		}
		pCv_.wait_for( l, std::chrono::seconds( 30 ) );   // presence lives 90 s on the server; a notify (state change) refreshes at once
	}
}

std::string ServiceCore::Handle( const std::string &line ) {
	try {
		if ( shut_ ) return Err( "shutting down" );
		if ( line.size() > kMaxRequest ) return Err( "request too large" );
		Json req; if ( !ParseJson( line, req ) || req.type != Json::Obj ) return Err( "invalid JSON" );
		std::string cmd = req.str( "cmd" );
		if ( cmd == "ping" ) return Ok( "\"version\":2" );
		if ( cmd == "host" ) return DoHost( req );
		if ( cmd == "join" ) return DoJoin( req );
		if ( cmd == "leave" ) return DoLeave();
		if ( cmd == "status" ) return DoStatus();
		if ( cmd == "events" ) return DoEvents( req );
		if ( cmd == "profiles" ) return DoProfiles();
		if ( cmd == "approve" ) return DoDecide( req, 0 );
		if ( cmd == "deny" ) return DoDecide( req, 1 );
		if ( cmd == "kick" ) return DoDecide( req, 2 );
		if ( cmd == "games" ) return DoGames();
		if ( cmd == "addgame" ) return DoAddGame( req, true );
		if ( cmd == "removegame" ) return DoAddGame( req, false );
		if ( cmd == "diag" ) return DoDiag( req );
		if ( cmd == "lan_list" ) return DoLanList();
		if ( cmd.rfind( "compat_", 0 ) == 0 ) return DoCompat( cmd, req );
		if ( cmd.rfind( "endpoint_", 0 ) == 0 ) return DoEndpoint( cmd, req );
		if ( cmd.rfind( "net_", 0 ) == 0 ) return DoNet( cmd, req );
		if ( cmd.rfind( "vlan_", 0 ) == 0 ) return DoVlan( cmd, req );
		if ( cmd == "identity" ) return Ok( "\"key\":" + Q( identity_.PublicHex() ) );
		if ( cmd == "presence" || cmd == "friends" || cmd == "friend_add" || cmd == "friend_remove" ) return DoFriends( cmd, req );
		return Err( "unknown command" );
	} catch ( const std::exception &e ) { return Err( std::string( "internal error: " ) + e.what() ); }
}
void ServiceCore::Shutdown() { if ( shut_.exchange( true ) ) return; std::lock_guard<std::mutex> c( cmdMu_ ); { std::lock_guard<std::mutex> g( stateMu_ ); if ( state_ != "idle" ) state_ = "leaving"; } TeardownLocked(); }
}

// ======================= WIP13: compatibility, endpoint and network-check commands =======================
// Not run: written without a compiler beyond a syntax check (see docs/WIP13-HANDOFF.md).
namespace gl::svc {
static int64_t NowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::system_clock::now().time_since_epoch() ).count(); }
static bool JBool( const Json &r, const char *k, bool def ) { auto *v = r.get( k ); return v && v->type == Json::Bool ? v->b : def; }
static std::string Sev( compat::Severity s ) { return s == compat::Severity::Block ? "block" : s == compat::Severity::Warn ? "warn" : "info"; }

void ServiceCore::InitManage() {
	if ( !o_.opLogFile.empty() ) opLog_.reset( new compat::OpLog( o_.opLogFile ) );
	if ( !o_.compatDbFile.empty() ) { compatDb_.reset( new compat::CompatDb( o_.compatDbFile ) ); if ( !compatDb_->Load() && o_.log ) o_.log( "compat database was damaged and was set aside" ); }
	if ( !o_.secretsFile.empty() ) secrets_.reset( new ep::ProtectedSecretStore( o_.secretsFile, o_.secretProtector, o_.allowPlainSecrets ) );
	if ( !o_.endpointsFile.empty() ) { eps_.reset( new ep::EndpointStore( o_.endpointsFile, secrets_.get() ) ); if ( !eps_->Load() && o_.log ) o_.log( "endpoint list had problems (" + std::to_string( eps_->Skipped() ) + " entries skipped)" ); }
	{ std::string tf = o_.trustedServersFile; if ( tf.empty() && !o_.vlanFile.empty() ) { auto sl = o_.vlanFile.find_last_of( "/\\" ); tf = ( sl == std::string::npos ? std::string() : o_.vlanFile.substr( 0, sl + 1 ) ) + "trusted-servers.json"; }
		if ( !tf.empty() ) { trusted_.reset( new TrustedServers( tf ) ); if ( !trusted_->Load() && o_.log ) o_.log( "the trusted servers file could not be read; starting empty (the old file was kept with a .bad ending)" ); } }
	if ( !o_.vlanFile.empty() ) { vlanStore_.reset( new vlan::VlanStore( o_.vlanFile ) ); if ( !vlanStore_->Load() && o_.log ) o_.log( "the saved virtual networks could not be read; starting empty (the old file was kept with a .bad ending)" ); }
}
void ServiceCore::ManageLog( const std::string &op, const std::string &subject, bool ok, const std::string &detail ) {
	if ( !opLog_ ) return; compat::LogEntry e; e.at = NowMs(); e.op = op; e.subject = subject; e.ok = ok; e.detail = detail; opLog_->Append( e );   // never called with a secret value
}

std::string ServiceCore::DoCompat( const std::string &cmd, const Json &req ) {
	std::lock_guard<std::mutex> mg( manageMu_ );
	if ( cmd == "compat_log" ) {
		if ( !opLog_ ) return Err( "the operation log is not configured" ); auto t = opLog_->Tail( (size_t)std::min( 500.0, std::max( 1.0, req.num( "n", 50 ) ) ) );
		std::string out = "\"entries\":["; for ( size_t i = 0; i < t.size(); ++i ) out += ( i ? "," : "" ) + std::string( "{\"at\":" ) + std::to_string( t[i].at ) + ",\"op\":" + Q( t[i].op ) + ",\"subject\":" + Q( t[i].subject ) + ",\"ok\":" + ( t[i].ok ? "true" : "false" ) + ",\"detail\":" + Q( t[i].detail ) + "}"; return Ok( out + "]" );
	}
	if ( cmd == "compat_db" ) {
		if ( !compatDb_ ) return Err( "the compatibility database is not configured" ); std::string out = "\"games\":["; bool first = true; for ( auto &r : compatDb_->All() ) { out += ( first ? "" : "," ) + compat::ReportToJson( r, false ); first = false; } return Ok( out + "]" );
	}
	if ( cmd == "compat_gbe_check" ) {   // read-only look at the user's own Goldberg folder; nothing is copied or changed
		std::string d = req.str( "dir" ); bool imp0 = o_.beginCaller && o_.beginCaller(); if ( o_.beginCaller && !imp0 ) return Err( "cannot verify the calling user" ); struct G0 { const ServiceCore *c; bool on; ~G0() { if ( on && c->o_.endCaller ) c->o_.endCaller(); } } g0{ this, imp0 };
		auto chk = compat::CheckGbeDir( fs::path( d ) ); ManageLog( "gbe-check", fs::path( d ).filename().string(), chk.ok, chk.ok ? chk.summary : chk.error ); return Ok( "\"check\":" + compat::GbeCheckToJson( chk ) );
	}
	std::string dir = req.str( "dir" ); std::error_code ec; fs::path p( dir );
	if ( !p.is_absolute() || !fs::is_directory( p, ec ) ) return Err( "the game folder does not exist" );
	bool imp = o_.beginCaller && o_.beginCaller(); if ( o_.beginCaller && !imp ) return Err( "cannot verify the calling user" );
	struct Guard { const ServiceCore *c; bool on; ~Guard() { if ( on && c->o_.endCaller ) c->o_.endCaller(); } } guard{ this, imp };   // game folders are read and written as the user
	if ( cmd == "compat_report" ) {
		std::string title = req.str( "title" ); if ( title.empty() ) title = p.filename().string(); auto rep = compat::BuildReport( title, p, o_.gbeDir, NowMs() );
		if ( compatDb_ ) { compatDb_->Put( rep ); compatDb_->Save(); } ManageLog( "compat-report", title, rep.verdict != "blocked", rep.verdict ); return Ok( "\"report\":" + compat::ReportToJson( rep, false ) );
	}
	if ( cmd == "compat_verify" ) {
		auto v = compat::VerifyInstall( p ); std::string out = "\"installed\":" + std::string( v.installed ? "true" : "false" ) + ",\"healthy\":" + ( v.healthy ? "true" : "false" ) + ",\"gbe\":" + Q( v.gbe ) + ",\"files\":[";
		for ( size_t i = 0; i < v.files.size(); ++i ) out += ( i ? "," : "" ) + std::string( "{\"rel\":" ) + Q( v.files[i].rel ) + ",\"status\":" + Q( v.files[i].status ) + "}"; out += "],\"missingSettings\":[";
		for ( size_t i = 0; i < v.missingSettings.size(); ++i ) out += ( i ? "," : "" ) + Q( v.missingSettings[i] ); return Ok( out + "]" );
	}
	if ( cmd == "compat_backups" ) {
		auto l = compat::ListBackups( p ); std::string out = "\"backups\":["; for ( size_t i = 0; i < l.size(); ++i ) out += ( i ? "," : "" ) + std::string( "{\"id\":" ) + Q( l[i].id ) + ",\"at\":" + std::to_string( l[i].createdMs ) + ",\"files\":" + std::to_string( l[i].files ) + "}"; return Ok( out + "]" );
	}
	if ( cmd == "compat_backup" || cmd == "compat_restore_backup" ) {
		std::lock_guard<std::mutex> cg( cmdMu_ );   // not while a session is starting/ending and swapping this very folder
		{ std::lock_guard<std::mutex> sg( stateMu_ ); std::error_code e1, e2; if ( !game_.dir.empty() && ( fs::equivalent( fs::path( game_.dir ), p, e1 ) || game_.dir == dir ) ) return Err( "A session is using this game right now. Leave the session first; the game's files are put back when you leave." ); (void)e2; }
		compat::Result r; std::string id = req.str( "id" );
		if ( cmd == "compat_backup" ) { r = compat::CreateBackup( p, &id, NowMs() ); ManageLog( "compat-backup", p.filename().string(), r.ok, r.ok ? id : r.error ); }
		else { r = compat::RestoreBackup( p, id ); ManageLog( "compat-restore-backup", p.filename().string(), r.ok, r.ok ? id : r.error ); }
		if ( !r.ok ) return Err( r.error ); std::string acts = "["; for ( size_t i = 0; i < r.actions.size(); ++i ) acts += ( i ? "," : "" ) + Q( r.actions[i] ); return Ok( "\"id\":" + Q( id ) + ",\"actions\":" + acts + "]" );
	}
	return Err( "unknown command" );
}

std::string ServiceCore::DoEndpoint( const std::string &cmd, const Json &req ) {
	std::lock_guard<std::mutex> mg( manageMu_ ); if ( !eps_ ) return Err( "the endpoint list is not configured" );
	auto fill = [&]( ep::Endpoint &e ) { if ( req.get( "name" ) ) e.name = req.str( "name" ); if ( req.get( "address" ) ) e.address = req.str( "address" ); if ( req.get( "note" ) ) e.note = req.str( "note" ); if ( req.get( "tlsPin" ) ) e.tlsPin = req.str( "tlsPin" ); if ( req.get( "enabled" ) ) e.enabled = JBool( req, "enabled", true ); if ( req.get( "kind" ) && !ep::KindFromName( req.str( "kind" ), e.kind ) ) return false; return true; };
	std::string err, id = req.str( "id" );
	if ( cmd == "endpoint_list" ) return Ok( "\"list\":" + eps_->ExportJson() );
	if ( cmd == "endpoint_export" ) return Ok( "\"export\":" + Q( diag::RedactText( eps_->ExportJson() ) ) );
	if ( cmd == "endpoint_add" ) { ep::Endpoint e; if ( !fill( e ) ) return Err( "unknown kind" ); if ( !eps_->Add( e, id, err ) ) return Err( err ); eps_->Save(); ManageLog( "endpoint-add", e.name, true, ep::KindName( e.kind ) ); return Ok( "\"id\":" + Q( id ) ); }
	if ( cmd == "endpoint_update" ) { auto *cur = eps_->Get( id ); if ( !cur ) return Err( "no such endpoint" ); ep::Endpoint e = *cur; if ( !fill( e ) ) return Err( "unknown kind" ); if ( !eps_->Update( id, e, err ) ) return Err( err ); eps_->Save(); ManageLog( "endpoint-update", e.name, true, "" ); return Ok(); }
	if ( cmd == "endpoint_remove" ) { auto *cur = eps_->Get( id ); std::string nm = cur ? cur->name : ""; if ( !eps_->Remove( id ) ) return Err( "no such endpoint" ); eps_->Save(); ManageLog( "endpoint-remove", nm, true, "" ); return Ok(); }
	if ( cmd == "endpoint_secret" ) {   // the value is never logged, echoed or listed
		if ( !eps_->SetSecret( id, req.str( "secret" ), err ) ) { ManageLog( "endpoint-secret", id, false, err ); return Err( err ); } eps_->Save(); ManageLog( "endpoint-secret", id, true, "stored" ); return Ok();
	}
	if ( cmd == "endpoint_check" || cmd == "endpoint_review" ) {
		ep::Probes pr = o_.endpointProbes; if ( !pr.tcp && !pr.tlsPin ) pr = ep::DefaultProbes(); std::string out = cmd == "endpoint_check" ? "\"results\":[" : ""; bool first = true;
		auto one = [&]( const ep::Endpoint &e ) { ep::Health h = ep::CheckEndpoint( e, pr, NowMs() ); eps_->RecordHealth( e.id, h );
			std::string j = "{\"id\":" + Q( e.id ) + ",\"state\":" + Q( h.state ) + ",\"rttMs\":" + std::to_string( h.rttMs ) + ",\"detail\":" + Q( h.detail ) + ",\"observedPin\":" + Q( h.observedPin ) + "}"; return j; };
		if ( cmd == "endpoint_review" ) { auto *e = eps_->Get( id ); if ( !e ) return Err( "no such endpoint" ); ep::Endpoint c = *e; std::string j = one( c ); ep::PinReview rv = ep::ReviewPin( *eps_->Get( id ), eps_->Get( id )->last.observedPin ); eps_->Save();
			return Ok( "\"check\":" + j + ",\"pinState\":" + Q( rv.state == ep::PinState::Match ? "match" : rv.state == ep::PinState::Mismatch ? "mismatch" : rv.state == ep::PinState::Unpinned ? "unpinned" : "not-applicable" ) + ",\"message\":" + Q( rv.message ) ); }
		std::vector<ep::Endpoint> list = eps_->List(); for ( auto &e : list ) { if ( !id.empty() && e.id != id ) continue; out += ( first ? "" : "," ) + one( e ); first = false; } eps_->Save(); return Ok( out + "]" );
	}
	if ( cmd == "endpoint_pin" ) {   // the only way a pin is ever set: the UI shows the observed key and sends confirm:true after the person agreed
		if ( !JBool( req, "confirm", false ) ) return Err( "pinning needs explicit confirmation" ); if ( !eps_->AcceptPin( id, req.str( "pin" ), NowMs(), err ) ) return Err( err ); eps_->Save(); ManageLog( "endpoint-pin", id, true, "accepted by the user" ); return Ok();
	}
	return Err( "unknown command" );
}

diag::Env ServiceCore::MakeDiagEnv() {
	diag::Env e; e.localIPv4 = o_.localAddresses; e.nowMs = [] { return NowMs(); };
	e.virtualIp = [this] { std::lock_guard<std::mutex> g( stateMu_ ); return vip_; };
	e.canBindUdp = o_.canBindUdp ? o_.canBindUdp : std::function<bool( const std::string & )>( []( const std::string &ip ) { return CanBindUdp( ip, 0 ); } );
	e.serverClock = o_.serverClock ? o_.serverClock : std::function<bool( const ep::Endpoint &, int64_t &, std::string & )>( []( const ep::Endpoint &ep, int64_t &t, std::string &err ) {
		std::string host; int port = 0; if ( !ep::SplitHostPort( ep.address, host, port ) ) { err = "not a host:port address"; return false; }
		HttpResponse r = HttpRequest( "GET", host, port, "/", "", {}, 3000 ); long long ms = 0;
		if ( r.status <= 0 ) { err = r.error.empty() ? "no answer" : r.error; return false; } if ( !ParseHttpDate( r.date, ms ) ) { err = "the server did not send a usable Date header"; return false; }
		t = ms; return true; } );
	e.inSession = [this] { std::lock_guard<std::mutex> g( stateMu_ ); return state_ != "idle" && state_ != "leaving"; };
	e.virtualAdapterPresent = [this] { std::lock_guard<std::mutex> g( stateMu_ ); return adapterState_ == "up"; };
	e.firewallRuleExists = [this]( const std::string &name ) { if ( !o_.runNetsh ) return false; std::string out; return o_.runNetsh( { "netsh", "advfirewall", "firewall", "show", "rule", "name=" + name }, out ); };
	// the repair goes through the same code that adds the rule at session start, so the rule is also removed again when the session ends
	e.addFirewallRule = [this]( const std::string &, std::string &err ) { if ( o_.chatExe.empty() || !o_.runNetsh ) { err = "the chat program or Windows Firewall access is not available"; return false; } AddChatRule(); std::lock_guard<std::mutex> g( stateMu_ ); if ( chatRule_.empty() ) { err = "Windows refused to add the rule (administrator rights are needed)"; return false; } return true; };
	e.removeFirewallRule = [this]( const std::string &, std::string &err ) { if ( !o_.runNetsh ) { err = "Windows Firewall access is not available"; return false; } DropChatRule(); return true; };
	e.log = [this]( const std::string &op, const std::string &s, bool ok, const std::string &d ) { ManageLog( op, s, ok, d ); };
	return e;
}
std::string ServiceCore::DoNet( const std::string &cmd, const Json &req ) {
	std::lock_guard<std::mutex> mg( manageMu_ ); diag::Env env = MakeDiagEnv(); std::vector<ep::Endpoint> eps; if ( eps_ ) eps = eps_->List();
	ep::Probes pr = o_.endpointProbes; if ( !pr.tcp && !pr.tlsPin ) pr = ep::DefaultProbes();
	if ( cmd == "net_check" || cmd == "net_report" ) {
		auto f = diag::RunChecks( env, eps, pr );
		if ( cmd == "net_report" ) { std::vector<std::string> applied; if ( !o_.repairJournalFile.empty() ) applied = diag::RepairSession( env, o_.repairJournalFile ).Applied(); return Ok( "\"text\":" + Q( diag::ExportReport( f, applied, JBool( req, "redact", true ) ) ) ); }
		std::string out = "\"findings\":["; for ( size_t i = 0; i < f.size(); ++i ) out += ( i ? "," : "" ) + std::string( "{\"id\":" ) + Q( f[i].id ) + ",\"title\":" + Q( f[i].title ) + ",\"status\":" + Q( diag::StatusName( f[i].status ) ) + ",\"detail\":" + Q( f[i].detail ) + ",\"repair\":" + Q( f[i].repairId ) + "}";
		out += "],\"repairs\":["; auto cat = diag::RepairSession::Catalog(); for ( size_t i = 0; i < cat.size(); ++i ) out += ( i ? "," : "" ) + std::string( "{\"id\":" ) + Q( cat[i].id ) + ",\"title\":" + Q( cat[i].title ) + ",\"willDo\":" + Q( cat[i].willDo ) + ",\"undoWill\":" + Q( cat[i].undoWill ) + ",\"needsAdmin\":" + ( cat[i].needsAdmin ? "true" : "false" ) + "}";
		return Ok( out + "]" );
	}
	if ( o_.repairJournalFile.empty() ) return Err( "repairs are not configured" ); diag::RepairSession rs( env, o_.repairJournalFile ); std::string err, id = req.str( "id" );
	if ( cmd == "net_repair" ) { if ( !rs.Apply( id, JBool( req, "consent", false ), err ) ) return Err( err ); return Ok(); }   // consent defaults to false: nothing happens unless the UI sent true
	if ( cmd == "net_undo" ) { if ( !rs.Undo( id, err ) ) return Err( err ); return Ok(); }
	return Err( "unknown command" );
}
// ======================= External VLAN commands =======================
// vlan_adapters {includeOther?}            -> detected virtual adapters (best first) and the suggested default
// vlan_parse {text, port?}                 -> validates a manually typed VLAN address (ip or ip:port) in plain language
// vlan_test {ip, port?, adapter?}          -> step by step connection test from the chosen adapter (TCP only: UDP is reported as not verified)
// vlan_networks                            -> saved networks + recent peers
// vlan_network_save / vlan_network_remove  -> manage saved networks;  vlan_peer_note -> remember a peer by player key
// vlan_ready                               -> which saved networks have their adapter connected right now (the GUI rejoins those automatically)
// vlan_server_probe {text}                        -> asks the server at that address for its CA key; returns its fingerprint and whether it is new / trusted / a MISMATCH. Changes nothing.
// vlan_server_trust {text, caPub, confirm, label?, verified?} -> pins that key, only if `confirm` is the fingerprint the user was shown AND the server still presents that exact key right now
// vlan_server_replace {text, caPub, confirm}       -> the operator changed the key: pins the new one (same checks; the old pin is only replaced by an explicit command)
// vlan_server_forget {text} / vlan_servers         -> remove a pin / list pins
std::string ServiceCore::DoServerTrust( const std::string &cmd, const Json &req ) {
	if ( !trusted_ ) return Err( "trusted servers are not configured" ); std::string err, host, ep; int port = 0;
	if ( cmd == "vlan_servers" ) { std::lock_guard<std::mutex> g( trustedMu_ ); return Ok( "\"store\":" + trusted_->ToJson() ); }
	if ( !TrustedServers::NormalizeEndpoint( req.str( "text" ), int( req.num( "port", vlan::kDefaultServerPort ) ), host, port, ep, err ) ) return Err( err );
	if ( cmd == "vlan_server_forget" ) { std::lock_guard<std::mutex> g( trustedMu_ ); if ( !trusted_->Forget( ep ) ) return Err( "that server is not trusted" ); trusted_->Save( err ); ManageLog( "server-forget", ep, true, "" ); return Ok(); }
	ServerIdentity id; if ( !FetchServerIdentity( host, port, 4000, id, err, o_.serverGet ? o_.serverGet : DefaultHttpGet() ) ) return Err( err );   // blocking network call, made without any lock
	std::lock_guard<std::mutex> g( trustedMu_ );
	if ( cmd == "vlan_server_probe" ) {
		TrustState st = trusted_->Check( ep, id.caPubHex ); const TrustedServer *t = trusted_->Find( ep );
		return Ok( "\"endpoint\":" + Q( ep ) + ",\"caPub\":" + Q( id.caPubHex ) + ",\"fingerprint\":" + Q( id.fingerprint ) + ",\"region\":" + Q( id.region ) + ",\"rttMs\":" + std::to_string( id.rttMs ) + ",\"state\":" + Q( st == TrustState::Trusted ? "trusted" : st == TrustState::Mismatch ? "mismatch" : "new" ) +
			( t ? ",\"pinnedFingerprint\":" + Q( t->fingerprint ) : std::string() ) + ",\"note\":" + Q( st == TrustState::Mismatch ? "WARNING: this address now presents a DIFFERENT key than the one you trusted. Do not continue unless its operator told you the key changed." : st == TrustState::Unknown ? "First contact: compare this fingerprint with the one the server's operator gave you (not through this network) before trusting it." : "Matches the key you trusted." ) );
	}
	std::string ca = req.str( "caPub" ), confirm = req.str( "confirm" ); if ( ca != id.caPubHex ) return Err( "The server no longer presents the key you were shown. Nothing was trusted; probe it again." );
	bool ok = cmd == "vlan_server_replace" ? trusted_->Replace( ep, ca, confirm, NowMs(), err ) : trusted_->Trust( ep, ca, confirm, req.str( "label" ), id.region, JBool( req, "verified", false ), NowMs(), err );
	if ( !ok ) return Err( err ); if ( !trusted_->Save( err ) ) return Err( err ); ManageLog( cmd == "vlan_server_replace" ? "server-replace" : "server-trust", ep, true, id.fingerprint ); return Ok( "\"endpoint\":" + Q( ep ) + ",\"fingerprint\":" + Q( id.fingerprint ) );
}
std::string ServiceCore::DoVlan( const std::string &cmd, const Json &req ) {
	std::lock_guard<std::mutex> g( vlanMu_ ); std::string err;
	auto adapters = [&]( bool other ) { vlan::DetectOptions o; o.includeOther = other; { std::lock_guard<std::mutex> sg( stateMu_ ); if ( !vip_.empty() ) o.ownIps.push_back( vip_ ); } return vlan::DetectAdapters( o_.vlanAdapters ? o_.vlanAdapters() : vlan::ListAdapters(), o ); };
	if ( cmd == "vlan_adapters" ) { auto l = adapters( JBool( req, "includeOther", false ) ); std::string def; for ( auto &a : l ) if ( a.recommended ) { def = a.name; break; } return Ok( "\"adapters\":" + vlan::AdaptersToJson( l ) + ",\"default\":" + Q( def ) ); }
	if ( cmd == "vlan_parse" ) { vlan::VlanEndpoint e; int dp = int( req.num( "port", vlan::kDefaultServerPort ) ); if ( !vlan::ParseVlanEndpoint( req.str( "text" ), dp, e, err ) ) return Err( err ); return Ok( "\"ip\":" + Q( e.ip ) + ",\"port\":" + std::to_string( e.port ) ); }
	if ( cmd == "vlan_test" ) {
		vlan::DiagInput in; in.targetIp = req.str( "ip" ); in.targetPort = int( req.num( "port", vlan::kDefaultServerPort ) );
		if ( std::string text = req.str( "text" ); !text.empty() ) { vlan::VlanEndpoint e; if ( !vlan::ParseVlanEndpoint( text, in.targetPort, e, err ) ) return Err( err ); in.targetIp = e.ip; in.targetPort = e.port; }   // "ip" or "ip:port" as typed; the port field is the default
		in.adapterName = req.str( "adapter" ); in.timeoutMs = std::max( 500, std::min( 10000, int( req.num( "timeoutMs", 3000 ) ) ) );
		vlan::DetectOptions all; all.includeOther = true; { std::lock_guard<std::mutex> sg( stateMu_ ); if ( !vip_.empty() ) { all.ownIps.push_back( vip_ ); } } auto raw = o_.vlanAdapters ? o_.vlanAdapters() : vlan::ListAdapters(); in.adapters = vlan::DetectAdapters( raw, all ); for ( auto &a : raw ) in.localIps.push_back( a.ip );
		vlan::ConnectFn conn = o_.vlanConnect ? o_.vlanConnect : vlan::ConnectFn( []( const std::string &ip, int port, int to, const std::string &src ) { return vlan::TcpConnect( ip, port, to, src ); } );
		auto steps = vlan::DiagnoseConnection( in, conn ); return Ok( "\"steps\":" + vlan::StepsToJson( steps ) + ",\"verdict\":" + Q( vlan::Verdict( steps ) ) );
	}
	if ( cmd == "vlan_server_probe" || cmd == "vlan_server_trust" || cmd == "vlan_server_replace" || cmd == "vlan_server_forget" || cmd == "vlan_servers" ) return DoServerTrust( cmd, req );
	if ( !vlanStore_ ) return Err( "saved networks are not configured" );
	if ( cmd == "vlan_networks" ) return Ok( "\"store\":" + vlanStore_->ToJson() );
	if ( cmd == "vlan_network_save" ) {
		vlan::SavedNetwork n; n.id = req.str( "id" ); n.name = req.str( "name" ); n.adapterName = req.str( "adapter" ); n.provider = req.str( "provider" ); n.invite = req.str( "invite" ); n.autoReconnect = JBool( req, "auto", true ); n.lastUsedMs = NowMs();
		if ( auto *s = req.get( "servers" ) ) if ( s->type == Json::Arr ) for ( auto &e : s->a ) if ( e.type == Json::Str ) n.servers.push_back( e.s );
		if ( n.id.empty() && !n.invite.empty() ) {   // "save this network" from an invite: the network id, a default name and the server list come from the invite itself
			Invite iv; int64_t nowS = (int64_t)std::chrono::duration_cast<std::chrono::seconds>( std::chrono::system_clock::now().time_since_epoch() ).count(); if ( !DecodeInvite( n.invite, nowS, iv, err ) ) return Err( err );
			static const char *hx = "0123456789abcdef"; std::string h; for ( auto b : iv.network ) { h += hx[b >> 4]; h += hx[b & 15]; } n.id = "net-" + h; if ( n.name.empty() ) n.name = "Network " + h.substr( 0, 6 );
			if ( n.servers.empty() ) for ( auto &sv : iv.servers ) { vlan::VlanEndpoint e; std::string er; if ( vlan::ParseVlanEndpoint( sv, vlan::kDefaultServerPort, e, er ) ) n.servers.push_back( sv ); }   // host names in the invite are skipped: this list is for addresses
		}
		if ( !vlanStore_->PutNetwork( n, err ) || !vlanStore_->Save( err ) ) return Err( err ); return Ok();
	}
	if ( cmd == "vlan_network_remove" ) { if ( !vlanStore_->RemoveNetwork( req.str( "id" ) ) ) return Err( "no such network" ); vlanStore_->Save( err ); return Ok(); }
	if ( cmd == "vlan_peer_note" ) { vlanStore_->NotePeer( req.str( "key" ), req.str( "ip" ), int( req.num( "port", vlan::kDefaultServerPort ) ), req.str( "name" ), NowMs() ); vlanStore_->Save( err ); return Ok(); }
	if ( cmd == "vlan_ready" ) {
		auto l = adapters( false ); std::string out = "\"networks\":["; bool first = true;
		for ( auto &n : vlanStore_->Networks() ) { if ( !n.autoReconnect ) continue; const vlan::VlanAdapter *a = vlan::FindAdapterFor( l, n.adapterName, n.provider ); if ( !a || !a->recommended ) continue;   // matched by adapter NAME/provider: the VPN address may have changed since last time
			out += ( first ? "" : "," ) + std::string( "{\"id\":" ) + Q( n.id ) + ",\"name\":" + Q( n.name ) + ",\"adapter\":" + Q( a->name ) + ",\"ip\":" + Q( a->ip ) + ",\"invite\":" + Q( n.invite ) + "}"; first = false; }
		return Ok( out + "]" );
	}
	return Err( "unknown command" );
}
}

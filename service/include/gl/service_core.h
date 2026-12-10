// GameLink service core (portable, no OS calls): everything the Windows service does, behind one function.
//   Handle("{\"cmd\":\"host\",...}")  ->  one JSON line back.
// The Windows service (svc_windows.cpp) only adds: the Service Control Manager glue, the named control pipe
// and the Wintun adapter factory. Keeping the rest here means it is tested on Linux with a fake adapter.
//
// Commands (newline-delimited JSON, one request -> one response):
//   {"cmd":"ping"}                                          -> {"ok":true,"version":1}
//   {"cmd":"host","servers":["h:p",...],"profile":"id"?,"relayOnly":bool?}  -> {"ok":true,"invite":"GL1-..."}
//        With NO "servers" the host's own PC runs the server (the bundled gamelink-server.exe): UPnP opens its ports, a firewall rule is
//        added, and the invite carries this PC's public + LAN addresses. Extra fields: "publicHost":"ip or name" (manual public address /
//        DDNS), "upnp":false. The answer then also has "builtin":true and "warnings":["plain-language problem",...] (CGNAT, no public
//        address, router refused...); status repeats both while the server runs; leave stops it and undoes everything.
//   {"cmd":"join","invite":"GL1-...","profile":"id"?}       -> {"ok":true}
//   {"cmd":"leave"}                                         -> {"ok":true}
//   {"cmd":"status"}   -> {"ok":true,"state":"idle|starting|hosting|joined|leaving","vip":"..","adapter":"none|opening|up|error",
//                          "adapterError":"..","peers":N,"drops":{reason:count}}
//   {"cmd":"events","since":N}                              -> {"ok":true,"next":M,"events":["..."]}
//   {"cmd":"profiles"}                                      -> {"ok":true,"profiles":[{"id":..,"title":..}]}
//   host/join also take: "game":"<folder>" (+"exe":"<path>"?) -> if the game needs Steamworks the Goldberg DLL is swapped in
//        automatically (refused for anti-cheat games) and a firewall rule for the game is added; both are undone by leave.
//        "name":"<player name>", "password":"..", and for host "approval":true, "announce":true (+"gameName") shows the invite to friends (every joiner waits for approve/deny).
//   {"cmd":"approve"|"deny","key":"<player key>"}           host: decide on a waiting joiner (see status.pending / event JOINREQ)
//   {"cmd":"kick","key":"..","ban":bool?}                   host: remove a member (ban = refuse its key for this session)
//   {"cmd":"games"}  / {"cmd":"addgame","dir":".."} / {"cmd":"removegame","dir":".."}   detected + player-added games
//   {"cmd":"diag","servers":["h:p"],"samples":N?}           server round-trip/jitter/loss for the connection-quality page
//        "tcpRelay":"auto|always|never": for networks that block UDP the relay leg goes over a TLS tunnel (auto = only when UDP fails)
//   {"cmd":"lan_list"}  -> sessions announced on this network (host with "lan":true): [{host,from,ageMs,game,name,invite,password,approval}]; needs no server
//   {"cmd":"identity"}                                      -> {"ok":true,"key":"<your player key>"}
//   friends: {"cmd":"presence","server":"h:p","name":"..","status":"online|ingame|away|offline","game":".."}
//            {"cmd":"friends"} | {"cmd":"friend_add","key":".."} | {"cmd":"friend_remove","key":".."}   ("server" optional after the first call)
// Errors: {"ok":false,"error":"..."}.
// The virtual adapter is opened only once the session knows our address (host: immediately; joiner: when the host
// assigns it), on a worker thread so the network threads are never blocked by Windows network calls.
#pragma once
#include <gl/compat_manage.h>
#include <gl/endpoints.h>
#include <gl/extvlan.h>
#include <gl/netdiag.h>
#include <gl/serverid.h>
#include <gl/builtin_host.h>
#include <gl/engine.h>
#include <gl/json.h>
#include <gl/games.h>
#include <gl/identity.h>
#include <gl/lan.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <thread>

namespace gl::svc {
using AdapterFactory = std::function<std::unique_ptr<vlan::PacketIO>( uint32_t ip, int prefix, int mtu, std::string &err )>;

// PacketIO that can be attached/detached at runtime. While detached: Read idles (returns 0 after the timeout,
// never <0, which would end the session's reader), Write drops.
class LazyAdapter : public vlan::PacketIO {
public:
	void Attach( std::shared_ptr<vlan::PacketIO> io );
	void Detach();
	bool Attached() const;
	int Read( uint8_t *buf, size_t cap, int timeoutMs ) override;
	bool Write( const uint8_t *p, size_t n ) override;
private:
	mutable std::mutex mu_; std::shared_ptr<vlan::PacketIO> io_;
};

struct ServiceOptions {
	std::string identityPath;      // empty = a new identity every session
	std::string profilesPath;      // games.json (optional)
	AdapterFactory openAdapter;    // required
	std::function<void( const std::string & )> log;   // optional
	// --- games / compatibility ---
	std::string gbeDir;            // folder with x64/steam_api64.dll + x86/steam_api.dll (bundled Goldberg); empty = no Goldberg swap
	std::string stateFile;         // remembers the active game + firewall rule so a crash can be undone at the next start
	std::string userGamesFile;     // JSON array of game folders the player added
	std::function<std::vector<std::string>()> steamRoots;   // Steam install/library folders (Windows: registry + libraryfolders.vdf)
	// File changes in a game folder are made AS THE CALLING USER (the service itself is SYSTEM): the Windows shell
	// impersonates the pipe client between beginCaller() and endCaller(); false from beginCaller = refuse.
	std::function<bool()> beginCaller; std::function<void()> endCaller;
	std::function<bool( const std::vector<std::string> &argv, std::string &out )> runNetsh;   // Windows Firewall (Windows: firewall::RunNetsh)
	int revocationPollMs = 30000;
	std::string tcpRelay = "auto";                          // default for sessions that do not say ("auto" | "always" | "never")
	std::string chatExe;                                    // gamelink-chat.exe: while a session exists it may be reached from the virtual LAN (and only from there); empty = no rule
	BuiltinHostOptions builtinHost;                         // built-in server for "host" without servers (the Windows shell fills in exe, spawner, LAN addresses)
	int lanPort = lan::kDefaultPort;                        // serverless discovery (see lan.h)
	std::vector<std::string> lanTargets;                    // where hosts announce; empty = LAN broadcast + multicast group
	// --- WIP13 management commands (each feature is off when its file is empty) ---
	std::string compatDbFile, opLogFile;                    // local compatibility database (compat_report) and the operation log (compat_log, repairs, endpoint changes)
	std::string endpointsFile, secretsFile;                 // endpoint list (no secrets) and the protected secret store
	std::string repairJournalFile;                          // what the troubleshooting repairs changed, so they can be undone after a restart
	IdentityProtector secretProtector;                      // Windows: DPAPI wrap/unwrap (same as the identity key); without it secrets are NOT stored
	bool allowPlainSecrets = false;                         // explicit opt-in to store secrets unprotected (never the default)
	ep::Probes endpointProbes;                              // empty = ep::DefaultProbes() (plain HTTP reachability); the Windows shell adds the TLS pin probe
	// --- External VLAN (use ZeroTier / Packet Raft / Hotshare / Radmin / Hamachi / any IPv4 adapter as the network path) ---
	std::string vlanFile;                                   // saved virtual networks and recent peers; empty = not stored
	std::string trustedServersFile;                         // servers whose GameLink CA key the user confirmed (by fingerprint); empty = <vlanFile's folder>/trusted-servers.json, or none when vlanFile is empty too
	bool requireTrustedServers = false;                     // true: hosting on a remote server is refused until its fingerprint was confirmed. false (default, as before): an unconfirmed server is used, with a warning
	gl::HttpGetFn serverGet;                                // default: a plain GET (tests inject answers)
	std::function<std::vector<vlan::AdapterAddr>()> vlanAdapters;   // default: vlan::ListAdapters() (tests inject a simulated PC)
	vlan::ConnectFn vlanConnect;                            // default: vlan::TcpConnect (tests inject outcomes)
	std::function<std::vector<std::string>()> localAddresses;   // dotted IPv4 of the adapters that are up (Windows: GetAdaptersAddresses); empty = that check is skipped
	std::function<bool( const std::string &ip )> canBindUdp;     // default: gl::CanBindUdp (a UDP socket on the virtual-LAN address)
	std::function<bool( const ep::Endpoint &e, int64_t &serverTimeMs, std::string &err )> serverClock;   // default: the HTTP Date header of the server (plain-http server/relay endpoints)
};

class ServiceCore {
public:
	explicit ServiceCore( ServiceOptions o );
	~ServiceCore();
	std::string Handle( const std::string &requestLine );   // never throws; bounded input
	void Shutdown();                                        // leaves any session; Handle() then answers "shutting down"
private:
	std::string DoHost( const Json &req ); std::string DoJoin( const Json &req ); std::string DoLeave(); std::string DoStatus(); std::string DoEvents( const Json &req ); std::string DoProfiles();
	std::string DoDecide( const Json &req, int what ); std::string DoGames(); std::string DoAddGame( const Json &req, bool add ); std::string DoDiag( const Json &req );
	std::string DoCompat( const std::string &cmd, const Json &req ); std::string DoEndpoint( const std::string &cmd, const Json &req ); std::string DoNet( const std::string &cmd, const Json &req ); std::string DoServerTrust( const std::string &cmd, const Json &req ); std::string DoVlan( const std::string &cmd, const Json &req );
	void InitManage(); void ManageLog( const std::string &op, const std::string &subject, bool ok, const std::string &detail ); diag::Env MakeDiagEnv();
	std::string DoFriends( const std::string &cmd, const Json &req ); std::string ServerCall( const Json &req, const char *method, const std::string &path, const std::string &body, std::string &outBody, int &status );
	void AddChatRule(); void DropChatRule();
	bool StartBuiltin( const Json &req, std::vector<std::string> &servers, std::string &err );   // cmdMu_ held
	bool PrepareGame( const Json &req, std::string &err );     // cmdMu_ held; swaps Goldberg + adds the firewall rule
	void UndoGame();                                           // cmdMu_ held; restores files and removes the rule
	void SaveState(); void RecoverFromState();
	void PresenceLoop(); std::string DoLanList();
	void OnEvent( const std::string &e );
	void WorkerLoop();
	bool SetupEngine( const Json &req, std::string &err );   // builds engine_ with the chosen profile; needs cmdMu_
	void TeardownLocked();

	ServiceOptions o_;
	std::unique_ptr<compat::OpLog> opLog_; std::unique_ptr<compat::CompatDb> compatDb_; std::unique_ptr<ep::ProtectedSecretStore> secrets_; std::unique_ptr<ep::EndpointStore> eps_; std::unique_ptr<vlan::VlanStore> vlanStore_; std::mutex vlanMu_; std::mutex manageMu_;   // WIP13
	std::map<std::string, vlan::Profile> profiles_;
	LazyAdapter lazy_;
	std::mutex cmdMu_;                      // serialises host/join/leave
	mutable std::mutex stateMu_;            // guards the fields below
	std::string state_ = "idle", vip_, adapterState_ = "none", adapterErr_;
	std::shared_ptr<Engine> engine_; std::shared_mutex engMu_;   // engMu_: exclusive while an engine is being torn down; status/approve take it shared. Never held while taking stateMu_.
	std::mutex evMu_; std::deque<std::string> events_; uint64_t evBase_ = 0;   // ring: events_[i] has number evBase_+i
	std::mutex wMu_; std::condition_variable wCv_; std::deque<std::pair<uint64_t, uint32_t>> wq_; bool wStop_ = false; std::thread worker_;
	std::atomic<uint64_t> gen_{ 0 };        // bumped on every session start/stop; stale adapter-open tasks are discarded
	std::atomic<bool> shut_{ false };
	int mtu_ = 1380, prefix_ = 24; uint32_t network_ = 0;
	Identity identity_;                                         // declared before the announcer/listener that use it
	std::unique_ptr<lan::Announcer> announcer_; lan::Listener lanListener_; bool lanListening_ = false;   // (identity_ uses the transport's key file, so the Goldberg SteamID matches the session identity)
	struct ActiveGame { std::string dir, exe, rule; bool swapped = false; } game_;   // under stateMu_
	std::string joinState_; std::set<std::string> pendingReq_;  // under stateMu_
	std::unique_ptr<BuiltinHost> builtin_;                      // cmdMu_
	std::unique_ptr<TrustedServers> trusted_; std::mutex trustedMu_; std::vector<std::string> hostWarnings_; std::string serverRule_, chatRule_; bool builtinOn_ = false;   // under stateMu_
	std::vector<std::string> userGames_; std::string lastServer_;
	std::mutex pMu_; std::condition_variable pCv_; std::string pServer_, pName_, pStatus_, pGame_, pInvite_; std::thread presence_; bool pStop_ = false;
};
}

// Network troubleshooting wizard core (WIP13): read-only checks first, then repairs that happen ONLY after explicit consent, are journaled, and can be undone.
// Qt-free and hardware-free: everything that touches the machine comes in through Env (the Windows layer fills it in), so the logic is testable with fakes.
// Written without being run (see docs/WIP13-HANDOFF.md). The only repair implemented is "add the GameLink Chat firewall rule"; there is deliberately no repair that changes
// adapters, routes, DNS, the clock or Windows settings in general.
#pragma once
#include "endpoints.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
namespace gl::diag {
struct Env {
	std::function<std::vector<std::string>()> localIPv4;                            // dotted addresses of the adapters that are up
	std::function<bool()> inSession;                                                // a virtual-LAN session is active (the adapter and the chat rule are only expected then)
	std::function<bool()> virtualAdapterPresent;
	std::function<bool( const std::string &name )> firewallRuleExists;
	std::function<bool( const std::string &name, std::string &err )> addFirewallRule;      // the platform layer binds program path and the virtual-LAN range
	std::function<bool( const std::string &name, std::string &err )> removeFirewallRule;
	std::function<std::string()> virtualIp;                                         // this PC's virtual-LAN address while in a session ("" = none)
	std::function<bool( const std::string &ip )> canBindUdp;                        // can a UDP socket be opened on that address (voice and screen share need exactly that)
	std::function<bool( const ep::Endpoint &e, int64_t &serverTimeMs, std::string &err )> serverClock;   // server time in ms since epoch (HTTP Date or API), for clock-skew
	std::function<int64_t()> nowMs;
	std::function<void( const std::string &op, const std::string &subject, bool ok, const std::string &detail )> log;   // optional: the operation log
};
enum class Status { Ok, Warn, Fail, Skipped };
const char *StatusName( Status s );
struct Finding { std::string id, title; Status status = Status::Skipped; std::string detail, repairId; };
std::vector<Finding> RunChecks( const Env &env, const std::vector<ep::Endpoint> &endpoints, const ep::Probes &probes );   // read-only; never changes anything
struct Repair { std::string id, title, willDo, undoWill; bool needsAdmin = false; };
class RepairSession {
public:
	RepairSession( Env env, std::string journalPath ) : env_( std::move( env ) ), journal_( std::move( journalPath ) ) { LoadJournal(); }
	static std::vector<Repair> Catalog();
	// consent must be true: the UI sets it only after showing willDo and undoWill to the person. Without it nothing happens.
	bool Apply( const std::string &repairId, bool consent, std::string &err );
	bool Undo( const std::string &repairId, std::string &err );                 // only undoes what this journal recorded as done by GameLink
	const std::vector<std::string> &Applied() const { return applied_; }
private:
	void LoadJournal(); bool SaveJournal() const; Env env_; std::string journal_; std::vector<std::string> applied_;
};
// Text for a support request. redact=true removes user names in paths, public IP addresses (last octet), MAC addresses and 64-hex keys/pins (kept as first 8 characters).
std::string RedactText( const std::string &text );
std::string ExportReport( const std::vector<Finding> &f, const std::vector<std::string> &appliedRepairs, bool redact );
}

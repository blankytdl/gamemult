#include "chat_listener.h"
#include <algorithm>
namespace gl::social::core {
static constexpr int64_t kAddrBackoffMax = 2000, kOtherBackoffMax = 10000, kVerifyEveryMs = 2000;
ListenerSupervisor::ListenerSupervisor( ListenerOps ops ) : ops_( std::move( ops ) ) {}
void ListenerSupervisor::SetTarget( const ListenTarget &t ) {
	bool same = t.wanted == t_.wanted && t.ip == t_.ip && t.port == t_.port && t.adapterUp == t_.adapterUp && t.adapterError == t_.adapterError; if ( same ) return;
	bool moved = t.wanted != t_.wanted || t.ip != t_.ip || t.port != t_.port || ( !t.adapterUp && t_.adapterUp ); t_ = t; dirty_ = true;
	if ( moved ) { backoff_ = 250; nextTry_ = 0; }      // a new target is tried at once; Tick() closes the old listener first
}
void ListenerSupervisor::Move( ListenState s, const std::string &detail, int os, bool &changed ) {
	if ( st_.state != s || st_.detail != detail || st_.ip != t_.ip ) changed = true;
	st_.state = s; st_.detail = detail; st_.osError = os; st_.ip = s == ListenState::Idle ? std::string() : t_.ip;
}
bool ListenerSupervisor::Tick() {
	bool changed = false; int64_t now = ops_.nowMs ? ops_.nowMs() : 0;
	const bool want = t_.wanted && !t_.ip.empty() && t_.port >= 0;
	if ( !want ) { if ( st_.state != ListenState::Idle ) { ops_.stop(); st_.attempts = 0; Move( ListenState::Idle, "", 0, changed ); } dirty_ = false; return changed; }
	// Already listening on exactly this target: just make sure the address has not vanished underneath us (adapter reset, DHCP/VPN change).
	if ( st_.state == ListenState::Listening && st_.ip == t_.ip && boundPort_ == t_.port ) {
		if ( !t_.adapterUp ) { ops_.stop(); Move( ListenState::WaitingForAdapter, t_.adapterError.empty() ? "the virtual adapter went down" : t_.adapterError, 0, changed ); nextTry_ = now; backoff_ = 250; return changed; }
		if ( now >= nextVerify_ ) { nextVerify_ = now + kVerifyEveryMs; if ( ops_.addressReady && !ops_.addressReady( t_.ip ) ) { ops_.stop(); Move( ListenState::WaitingForAddress, "the address disappeared from the adapter", 0, changed ); nextTry_ = now; backoff_ = 250; return changed; } }
		dirty_ = false; return changed;
	}
	if ( st_.state == ListenState::Listening ) { ops_.stop(); st_.state = ListenState::Idle; }   // moving to another address/port: the previous listener is closed BEFORE the next bind
	if ( !t_.adapterUp ) { Move( ListenState::WaitingForAdapter, t_.adapterError.empty() ? "the virtual adapter is still starting" : t_.adapterError, 0, changed ); dirty_ = false; return changed; }
	if ( now < nextTry_ && !dirty_ ) return changed;
	dirty_ = false;
	if ( ops_.addressReady && !ops_.addressReady( t_.ip ) ) { Move( ListenState::WaitingForAddress, "Windows has not assigned " + t_.ip + " to the adapter yet", 0, changed ); nextTry_ = now + backoff_; backoff_ = std::min<int64_t>( backoff_ * 2, kAddrBackoffMax ); return changed; }
	st_.attempts++; ListenResult r = ops_.listen( t_.ip, t_.port );
	if ( r.ok() ) { boundPort_ = t_.port; Move( ListenState::Listening, "", 0, changed ); nextVerify_ = now + kVerifyEveryMs; backoff_ = 250; changed = true; return changed; }
	switch ( r.status ) {
	case ListenStatus::AddressNotAvailable: Move( ListenState::WaitingForAddress, r.message, r.osError, changed ); nextTry_ = now + backoff_; backoff_ = std::min<int64_t>( backoff_ * 2, kAddrBackoffMax ); break;   // enumeration said ready but bind disagrees: the bind is the truth, retry
	case ListenStatus::PortInUse: Move( ListenState::PortBusy, r.message, r.osError, changed ); nextTry_ = now + backoff_; backoff_ = std::min<int64_t>( backoff_ * 2, kOtherBackoffMax ); break;
	case ListenStatus::AccessDenied: Move( ListenState::Blocked, r.message, r.osError, changed ); nextTry_ = now + backoff_; backoff_ = std::min<int64_t>( backoff_ * 2, kOtherBackoffMax ); break;
	default: Move( ListenState::Failed, r.message, r.osError, changed ); nextTry_ = now + backoff_; backoff_ = std::min<int64_t>( backoff_ * 2, kOtherBackoffMax ); }
	return changed;
}
std::string ListenerSupervisor::Describe( const ListenerStatus &s ) {
	switch ( s.state ) {
	case ListenState::Idle: return "Chat is not listening (no GameLink session).";
	case ListenState::Listening: return "Chat is listening on " + s.ip + ".";
	case ListenState::WaitingForAdapter: return "Chat is waiting for the virtual network adapter: " + s.detail + ".";
	case ListenState::WaitingForAddress: return "Chat is waiting for " + s.ip + " to become available (" + s.detail + "). It will start by itself.";
	case ListenState::PortBusy: return "Chat cannot use its port on " + s.ip + ": " + s.detail + ". Retrying.";
	case ListenState::Blocked: return "Chat was blocked on " + s.ip + ": " + s.detail + ". Retrying.";
	default: return "Chat could not listen on " + s.ip + ": " + s.detail + ". Retrying."; }
}
}

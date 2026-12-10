// Keeps the chat's TCP listener on the right address, however slowly Windows brings the virtual adapter up.
//
// The GameLink service reports this PC's virtual-LAN address as soon as the invite is accepted, but the Wintun adapter is created and
// configured afterwards, so binding right away fails ("cannot listen on that address and port"). This class decides WHEN to bind:
//   * never before the adapter reports "up" (when the service reports adapter state at all),
//   * never before the address is really assigned to a local interface and ready,
//   * and it retries with a back-off instead of giving up after one failure, so chat recovers by itself.
// It moves the listener when the address changes (closing the old one first), never creates a second listener for the same target, tells an unavailable
// address apart from an occupied port, and keeps the OS error code. All side effects go through Ops, so it is testable without sockets or Windows.
#pragma once
#include "tcp_transport.h"
#include <cstdint>
#include <functional>
#include <string>
namespace gl::social::core {
enum class ListenState {
	Idle,               // nothing to listen for (no session)
	WaitingForAdapter,  // the service says the adapter is not up yet (or failed: see detail)
	WaitingForAddress,  // adapter is up but the address is not assigned/ready on any interface yet
	PortBusy,           // the address is fine but the port is taken by another program
	Blocked,            // access refused (security software / policy)
	Failed,             // some other bind error; still retried
	Listening
};
struct ListenTarget { std::string ip; int port = 0; bool wanted = false; bool adapterUp = true; std::string adapterError; };   // wanted=false or empty ip: stop listening
struct ListenerStatus { ListenState state = ListenState::Idle; std::string ip, detail; int osError = 0; int attempts = 0; };
struct ListenerOps {
	std::function<bool( const std::string &ip )> addressReady;                 // is this IPv4 assigned to an operational local interface and ready to bind?
	std::function<ListenResult( const std::string &ip, int port )> listen;     // bind + listen (replaces nothing: the supervisor stops first when moving)
	std::function<void()> stop;                                                // close the current listener
	std::function<int64_t()> nowMs;                                            // monotonic clock
};
class ListenerSupervisor {
public:
	explicit ListenerSupervisor( ListenerOps ops );
	void SetTarget( const ListenTarget &t );     // cheap; call on every status poll
	bool Tick();                                 // does any due work (bind attempt, "did the address disappear?" check); true if the status changed in a way worth telling the user
	const ListenerStatus &Status() const { return st_; }
	bool Listening() const { return st_.state == ListenState::Listening; }
	std::string BoundIp() const { return Listening() ? st_.ip : std::string(); }
	static std::string Describe( const ListenerStatus &s );     // one user-facing sentence
private:
	void Move( ListenState s, const std::string &detail, int os, bool &changed );
	ListenerOps ops_; ListenTarget t_; ListenerStatus st_; int boundPort_ = -1; int64_t nextTry_ = 0, nextVerify_ = 0; int64_t backoff_ = 250; bool dirty_ = true;
};
}

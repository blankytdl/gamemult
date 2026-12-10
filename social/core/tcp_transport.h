// TCP for the Node: listens on this PC's virtual-LAN address and connects to friends' addresses (non-blocking, one I/O thread).
// Callbacks into the Node happen on that thread without any transport lock held, so the Node may call Send/Close/Connect from inside them.
#pragma once
#include "node.h"
#include <atomic>
#include <map>
#include <thread>
namespace gl::social::core {
// Why a listen attempt failed. The chat needs the difference: "that address is not on this PC (yet)" is a wait-and-retry condition
// (the Wintun adapter is still being configured), "the port is taken" is a different problem with a different message.
enum class ListenStatus { Ok, BadAddress, AddressNotAvailable, PortInUse, AccessDenied, Other };
struct ListenResult { ListenStatus status = ListenStatus::Other; int osError = 0; std::string message; bool ok() const { return status == ListenStatus::Ok; } };   // osError: WSAGetLastError() / errno
class TcpTransport : public Transport {
public:
	TcpTransport(); ~TcpTransport() override;
	ListenResult ListenEx( const std::string &ip, int port );               // classified failure + OS error code; on success replaces any previous listener (the old one is closed only after the new one is bound)
	bool Listen( const std::string &ip, int port, std::string &err );      // port 0 = pick one; use Port() afterwards. 127.0.0.1 in tests, the virtual-LAN address in the app. Can be called again to move to another address.
	void StopListening();                                                  // no inbound connections (outgoing and existing links keep working)
	bool Listening() const { return listen_ != -1; }
	int Port() const { return port_; }
	void Start( Node *node );                                              // starts the I/O thread
	void Stop();
	int Connect( const std::string &addr ) override;                       // "a.b.c.d:port" (numeric IPv4 only: friends are reached by their virtual-LAN address)
	void Send( int link, const std::string &bytes ) override;
	void Close( int link ) override;                                       // no event comes back for a close we asked for
private:
	struct Conn; struct Ev { int kind; int link; bool outgoing; std::string data; };
	void Loop(); void Wake();
	std::mutex mu_; std::map<int, std::unique_ptr<Conn>> conns_; int next_ = 1, port_ = 0; intptr_t listen_ = -1; int wakeR_ = -1, wakeW_ = -1; std::atomic<bool> run_{ false }; std::thread th_; Node *node_ = nullptr;
};
}

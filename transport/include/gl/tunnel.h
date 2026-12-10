// UDP-over-TLS tunnel for networks that block UDP. GameNetworkingSockets speaks TURN over UDP only, so GameLink points it
// at a local UDP port instead; every datagram is carried as a frame ([2-byte length][datagram], length 0 = keep-alive) over
// one TLS connection to the GameLink server's tunnel port (services/server/turn_stream.go), which hands it to its TURN server.
// The TLS certificate must be signed by the GameLink CA key pinned from the invite: no certificate authorities involved.
#pragma once
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace gl {
// STUN binding probe: true if the UDP server answers within totalMs (3 attempts). Used to decide whether UDP works at all.
bool UdpReachable( const std::string &host, int port, int totalMs );

class UdpTlsTunnel {
public:
	UdpTlsTunnel(); ~UdpTlsTunnel();
	// Connects (TCP + TLS + CA check) and starts forwarding; false with err set if the server cannot be reached or verified.
	bool Start( const std::string &host, int port, const std::string &caPubHex, std::string &err );
	int LocalPort() const { return localPort_; }          // local UDP port to give to GameNetworkingSockets
	const std::string &LocalAddress() const { return localIP_; } // non-loopback address selected by the TLS route
	bool Connected() const { return connected_; }
	unsigned long long FramesOut() const { return out_; } unsigned long long FramesIn() const { return in_; }
private:
	struct Impl; std::unique_ptr<Impl> p_;
	void Loop(); bool Connect( std::string &err );
	std::string host_, caPub_, localIP_; int port_ = 0, localPort_ = 0; std::atomic<bool> stop_{ false }, connected_{ false }; std::atomic<unsigned long long> out_{ 0 }, in_{ 0 }; std::thread th_;
};
}

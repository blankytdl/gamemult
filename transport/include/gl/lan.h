// Serverless LAN discovery (wire-compatible with pkg/lan): a host periodically broadcasts a signed announcement
// (Ed25519 by the player key, timestamped) carrying its invite; clients on the same network list sessions without
// any server or internet. Forged, tampered, stale, replayed and oversized packets are dropped.
#pragma once
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <gl/identity.h>

namespace gl::lan {
constexpr int kDefaultPort = 47731;
constexpr size_t kMaxPayload = 700;
constexpr long long kMaxSkewMs = 30000;
bool Encode( const Identity &id, const std::string &payload, long long nowMs, std::string &packet );
bool Decode( const std::string &packet, long long nowMs, std::string &hostHex, std::string &payload, long long &tsMs );
struct Session { std::string hostHex, payload, from; long long lastSeenMs = 0, tsMs = 0; };

// Sends the signed payload to every target ("ip:port") every interval until destroyed.
class Announcer {
public:
	Announcer( const Identity &id, std::function<std::string()> payload, std::vector<std::string> targets, int intervalMs );
	~Announcer();
private:
	void Loop(); const Identity &id_; std::function<std::string()> payload_; std::vector<std::string> targets_; int intervalMs_; std::atomic<bool> stop_{ false }; std::thread th_;
};
class Listener {
public:
	~Listener(); bool Start( int port, int ttlMs, std::string &err );    // port 0 = pick one (tests)
	int Port() const { return port_; }
	std::vector<Session> Sessions();                                      // live sessions, newest first
private:
	void Loop(); int sock_ = -1, port_ = 0, ttlMs_ = 0; std::atomic<bool> stop_{ false }; std::thread th_; std::mutex mu_; std::map<std::string, Session> sessions_;
};
long long NowMs();
}

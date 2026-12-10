// Line-oriented I/O for Watch together: TCP (Syncplay protocol, VLC's Lua interface) and local pipes (mpv's JSON IPC: a Windows named pipe,
// or a unix socket on Linux), plus starting and watching a player process. Each LineSocket has one reader thread; its callbacks run on that
// thread with no lock of ours held. Writes are synchronous and bounded by a timeout (a stuck peer is dropped, never waited for).
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
namespace gl::social::core::watch {
class LineSocket : public std::enable_shared_from_this<LineSocket> {
public:
	using LineFn = std::function<void( const std::string &line )>; using ClosedFn = std::function<void()>;
	~LineSocket(); LineSocket( const LineSocket & ) = delete;
	static std::shared_ptr<LineSocket> ConnectTcp( const std::string &host, int port, int timeoutMs, std::string &err );        // numeric IPv4 or a name
	static std::shared_ptr<LineSocket> ConnectLocal( const std::string &path, int timeoutMs, std::string &err );                // mpv: "\\.\pipe\name" (Windows) or a socket path (Linux)
	void Start( LineFn onLine, ClosedFn onClosed );                // begins reading; call once
	bool Send( const std::string &line, char terminator = '\n' );  // false: the connection is gone
	void Close();                                                  // no onClosed for a close we asked for
	bool Open() const { return open_.load(); }
	std::string Peer() const { return peer_; }
	static std::shared_ptr<LineSocket> FromHandle( intptr_t handle, bool pipe, const std::string &peer );   // used by TcpLineServer and the tests
private:
	LineSocket() = default; void ReadLoop();
	intptr_t h_ = -1; bool pipe_ = false; std::atomic<bool> open_{ false }, asked_{ false }; std::mutex wmu_; std::thread th_; LineFn onLine_; ClosedFn onClosed_; std::string peer_; std::string pending_;
};
class TcpLineServer {                                                // accepts connections on one address; every connection becomes a LineSocket
public:
	using AcceptFn = std::function<void( std::shared_ptr<LineSocket> )>;
	TcpLineServer() = default; ~TcpLineServer(); TcpLineServer( const TcpLineServer & ) = delete;
	bool Listen( const std::string &ip, int port, AcceptFn onAccept, std::string &err );   // port 0 = any
	void Stop(); int Port() const { return port_; }
private:
	void Loop(); intptr_t l_ = -1; int port_ = 0; std::atomic<bool> run_{ false }; std::thread th_; AcceptFn onAccept_;
};
// ---- a player process we started. Quit is polite first (the player asked to close), Kill is the last resort.
class Process {
public:
	Process() = default; ~Process(); Process( const Process & ) = delete;
	bool Start( const std::string &exe, const std::vector<std::string> &args, std::string &err );   // no shell: arguments are passed as given
	bool Running();                                                // also reaps a finished child
	void Kill(); long Id() const { return pid_; }
private:
#ifdef _WIN32
	void *h_ = nullptr;
#endif
	long pid_ = 0;
};
std::string LocalIpcPath( const std::string &tag );                // a fresh, unguessable path / pipe name for one player
bool FileExists( const std::string &path ); bool IsExecutable( const std::string &path );
std::string FileNameOf( const std::string &path ); long long FileSizeOf( const std::string &path );
}

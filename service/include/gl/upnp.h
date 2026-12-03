// Minimal UPnP Internet Gateway Device client (SSDP discovery + SOAP), so that hosting from a home PC needs no manual
// port forwarding: the router is asked to open the built-in server's ports and tells us the PC's public IPv4 address.
// Best effort by design: many routers have UPnP off, and ISPs using CGNAT cannot be reached at all; callers must work without it.
//
// Safety: only routers on a private/loopback IPv4 address are talked to (a hostile SSDP reply cannot make us contact an
// internet host), the control URL must be on the same host as the description, and nothing from the router is executed or
// stored except the external IPv4 address and (for deletion) the mappings we created ourselves.
// Portable (POSIX + Winsock); no third-party code.
#pragma once
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace gl::svc {
struct PortMap { int port = 0; bool udp = false, tcp = false; };

struct UpnpOptions {
	std::string ssdp = "239.255.255.250:1900";   // tests point this at a fake router on loopback
	int discoverMs = 2500;                       // how long to wait for the router to answer
	int leaseSec = 3600;                         // mappings are renewed at half of this; routers that only allow permanent leases get 0
	std::string description = "GameLink";
};

class Upnp {
public:
	explicit Upnp( UpnpOptions o = UpnpOptions() );
	~Upnp();                                          // = Release()
	Upnp( const Upnp & ) = delete; Upnp &operator=( const Upnp & ) = delete;

	bool Discover( std::string &err );                // finds the router and its external IPv4 address
	const std::string &ExternalIp() const { return extIp_; }
	const std::string &LocalIp() const { return localIp_; }   // this PC's address as seen by the router (the mapping target)
	// Opens each port (same external and internal number) and keeps the mappings alive until Release(). True when at least
	// one mapping was created; `err` then lists the ones that failed. Requires a successful Discover().
	bool Map( const std::vector<PortMap> &ports, std::string &err );
	void Release();                                   // removes exactly the mappings this object created; safe to call twice

	// pure helpers (unit-tested)
	static bool ParseUrl( const std::string &url, std::string &host, int &port, std::string &path );
	static bool ParseDescription( const std::string &xml, const std::string &locHost, int locPort, const std::string &locPath, std::string &serviceType, std::string &ctlHost, int &ctlPort, std::string &ctlPath );
	static int SoapErrorCode( const std::string &body );   // <errorCode> of a SOAP fault, or 0

private:
	struct Entry { int port; std::string proto; };
	bool Soap( const std::string &action, const std::string &args, std::string &body, int &status );
	bool AddOne( const Entry &e, int lease, std::string &why );
	void RenewLoop();
	UpnpOptions o_; std::string svcType_, ctlHost_, ctlPath_, extIp_, localIp_; int ctlPort_ = 0;
	std::vector<Entry> mapped_; std::mutex mu_; std::condition_variable cv_; std::thread renew_; bool stop_ = false; int lease_ = 0;
};
}

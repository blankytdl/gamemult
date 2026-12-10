// Minimal blocking HTTP/1.1 client (plain http; GameLink requests are Ed25519-signed, see docs).
// No third-party dependency and no DNS requirement beyond what the user's invite names.
#pragma once
#include <string>
#include <map>
#include "identity.h"

namespace gl {
struct HttpResponse { int status = 0; std::string body; std::string error; std::string date; };   // date: the server's "Date:" header as sent ("" if none)
// "Sun, 06 Nov 1994 08:49:37 GMT" -> milliseconds since 1970-01-01 UTC (RFC 7231 IMF-fixdate only). false for anything else.
bool ParseHttpDate( const std::string &s, long long &epochMs );
// Can this process open a UDP socket on ip:port right now (port 0 = any free port)? Used by the network check to prove the virtual-LAN address is usable. Closes it again at once.
bool CanBindUdp( const std::string &ip, int port );
HttpResponse HttpRequest( const std::string &method, const std::string &host, int port, const std::string &path,
	const std::string &body, const std::map<std::string, std::string> &headers, int timeoutMs );
// Signed request matching services/server auth.go (headers X-GL-Pub / X-GL-Ts / X-GL-Sig).
HttpResponse SignedRequest( const Identity &id, const std::string &method, const std::string &host, int port,
	const std::string &path, const std::string &body, int timeoutMs );
}

// Minimal blocking HTTP/1.1 client (plain http; GameLink requests are Ed25519-signed, see docs).
// No third-party dependency and no DNS requirement beyond what the user's invite names.
#pragma once
#include <string>
#include <map>
#include "identity.h"

namespace gl {
struct HttpResponse { int status = 0; std::string body; std::string error; };
HttpResponse HttpRequest( const std::string &method, const std::string &host, int port, const std::string &path,
	const std::string &body, const std::map<std::string, std::string> &headers, int timeoutMs );
// Signed request matching services/server auth.go (headers X-GL-Pub / X-GL-Ts / X-GL-Sig).
HttpResponse SignedRequest( const Identity &id, const std::string &method, const std::string &host, int port,
	const std::string &path, const std::string &body, int timeoutMs );
}

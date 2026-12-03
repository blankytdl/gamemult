# Engine: Host / Join in one call (`core/`, C++)

`gl::Engine` ties the pieces together:
- `Host(servers)`: probes the servers (parallel `GET /v1/ping`, median of 3; returns ~0.4 s after the first server finishes, so a blackholed one never stalls it), starts the transport on the fastest reachable one, starts the host session (`10.77.0.1`), and returns an **invite code** listing *all* given servers, the server's CA key, the host key and an expiry.
- `Join(invite)`: decodes and validates (checksum, version, expiry), probes only the invite's own servers, **pins the invite's CA key** (a server with a different CA is refused: "does not match the invite"), starts the transport and joins the host's session.
- `Leave()`: graceful goodbye, then shutdown.
The C++ invite codec (`transport/src/invite.cpp`) is byte-for-byte compatible with the Go one: both read shared vectors (`pkg/invite/testdata/vectors.json`, regenerate with `UPDATE_VECTORS=1 go test ./invite`), and a Go test decodes an invite produced by the C++ engine.

Verified on Linux (`services/server/invite_flow_test.go`, real server, real GameNetworkingSockets, fake adapter): host with a blackholed + a refusing + the real server in its list is ready in 0.4 s; a joiner given only the code connects in 0.6 s and packets flow both ways; an invite naming another CA, an expired invite, garbage and an all-dead server list each fail with a clear error.
Limits: the host trusts the server it picked the first time (no earlier invite to pin against); the invite is bearer-style (anyone holding the code can join until it expires; no per-joiner approval or password yet); LAN-mode discovery (`pkg/lan`, Go) is not wired into the C++ engine; Windows build and adapter wiring are still to do.

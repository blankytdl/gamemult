// Which IPv4 addresses does this PC really have right now? Used to decide whether the virtual-LAN address (or a VPN address) can be bound yet.
#pragma once
#include <string>
#include <vector>
namespace gl::social::core {
struct LocalIpv4 { std::string name, ip; bool up = false; bool usable = false; };   // up: interface is operational. usable: the address can be bound (Windows: past duplicate-address detection, not "tentative")
std::vector<LocalIpv4> ListLocalIpv4();                                              // empty on failure
bool HasUsableLocalIpv4( const std::string &ip );                                    // true only for an address that is assigned, on an operational interface, and ready
}

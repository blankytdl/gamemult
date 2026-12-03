// Windows Firewall rules for the GameLink virtual network. The argument builders are pure (portable,
// unit-tested) and strictly validated; running netsh is Windows-only and uses CreateProcess with an
// argument vector (no shell), so a hostile game path or name cannot inject commands.
#pragma once
#include <string>
#include <vector>

namespace gl::firewall {
// Rule allowing inbound traffic to `programPath` ONLY from the virtual network (e.g. "10.77.0.0/24").
bool BuildAddRule( const std::string &ruleName, const std::string &programPath, const std::string &remoteCidr, std::vector<std::string> &argv, std::string &err );
// Rule allowing inbound traffic from ANY address to GameLink's own built-in host server, so friends on the internet can reach a
// session hosted on this PC. Deliberately narrow: only a program named gamelink-server.exe qualifies, so this can never be used to open
// an arbitrary program to the internet. (The server only listens on its own few ports.)
bool BuildAddServerRule( const std::string &ruleName, const std::string &serverExePath, std::vector<std::string> &argv, std::string &err );
bool BuildDeleteRule( const std::string &ruleName, std::vector<std::string> &argv, std::string &err );
bool ValidRuleName( const std::string &name );
#ifdef _WIN32
bool RunNetsh( const std::vector<std::string> &argv, std::string &output );   // needs elevation
#endif
}

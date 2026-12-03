// SPDX-License-Identifier: LGPL-3.0-or-later
// Derived from gbe_fork tools/generate_interfaces/generate_interfaces.cpp (LGPL-3.0, see
// licenses/third-party/gbe_fork-LGPL-3.0.txt). This file is kept separate so the LGPL scope is clear.
#include <gl/compat.h>
#include <algorithm>
#include <regex>

namespace gl::compat {
static const std::vector<std::string> kPatterns = {
	R"(STEAMAPPS_INTERFACE_VERSION\d+)", R"(SteamApps\d+)", R"(STEAMAPPLIST_INTERFACE_VERSION\d+)", R"(STEAMAPPTICKET_INTERFACE_VERSION\d+)",
	R"(SteamClient\d+)", R"(STEAMCONTROLLER_INTERFACE_VERSION)", R"(SteamController\d+)", R"(SteamFriends\d+)",
	R"(SteamGameServerStats\d+)", R"(SteamGameCoordinator\d+)", R"(SteamGameServer\d+)", R"(STEAMHTMLSURFACE_INTERFACE_VERSION_\d+)",
	R"(STEAMHTTP_INTERFACE_VERSION\d+)", R"(SteamInput\d+)", R"(STEAMINVENTORY_INTERFACE_V\d+)", R"(SteamMatchMakingServers\d+)",
	R"(SteamMatchMaking\d+)", R"(SteamMatchGameSearch\d+)", R"(SteamParties\d+)", R"(STEAMMUSIC_INTERFACE_VERSION\d+)",
	R"(STEAMMUSICREMOTE_INTERFACE_VERSION\d+)", R"(SteamNetworkingMessages\d+)", R"(SteamNetworkingSockets\d+)", R"(SteamNetworkingUtils\d+)",
	R"(SteamNetworking\d+)", R"(STEAMPARENTALSETTINGS_INTERFACE_VERSION\d+)", R"(STEAMREMOTEPLAY_INTERFACE_VERSION\d+)",
	R"(STEAMREMOTESTORAGE_INTERFACE_VERSION\d+)", R"(STEAMSCREENSHOTS_INTERFACE_VERSION\d+)", R"(STEAMTIMELINE_INTERFACE_V\d+)",
	R"(STEAMUGC_INTERFACE_VERSION\d+)", R"(SteamUser\d+)", R"(STEAMUSERSTATS_INTERFACE_VERSION\d+)", R"(SteamUtils\d+)",
	R"(STEAMVIDEO_INTERFACE_V\d+)", R"(STEAMUNIFIEDMESSAGES_INTERFACE_VERSION\d+)", R"(SteamMasterServerUpdater\d+)",
};

std::vector<std::string> FindSteamInterfaces( const std::string &contents ) {
	std::vector<std::string> out;
	for ( const auto &patt : kPatterns ) {
		std::regex re( patt );
		std::vector<std::string> matches;
		for ( auto it = std::sregex_iterator( contents.cbegin(), contents.cend(), re ); it != std::sregex_iterator(); ++it ) matches.push_back( it->str() );
		if ( patt == R"(SteamClient\d+)" && matches.size() > 1 && std::find( matches.begin(), matches.end(), "SteamClient017" ) != matches.end() )
			matches.erase( std::remove_if( matches.begin(), matches.end(), []( const std::string &s ) { return s != "SteamClient017"; } ), matches.end() );
		out.insert( out.end(), matches.begin(), matches.end() );
	}
	return out;
}
}

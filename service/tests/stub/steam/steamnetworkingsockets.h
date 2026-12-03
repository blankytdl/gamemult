// STUB for Linux unit tests only (service_host_test): just enough of the GameNetworkingSockets API for transport.h to compile.
// Never added to a real target's include path.
#pragma once
#include <cstdint>
typedef uint32_t HSteamNetConnection; typedef uint32_t HSteamListenSocket; typedef uint32_t HSteamNetPollGroup;
const HSteamNetConnection k_HSteamNetConnection_Invalid = 0; const HSteamListenSocket k_HSteamListenSocket_Invalid = 0; const HSteamNetPollGroup k_HSteamNetPollGroup_Invalid = 0;
struct SteamNetConnectionStatusChangedCallback_t {};

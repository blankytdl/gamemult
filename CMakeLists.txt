cmake_minimum_required(VERSION 3.20)
project(GameLink CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(GL_WITH_GNS "Build targets that need patched GameNetworkingSockets" ON)
find_package(OpenSSL REQUIRED)

if(MSVC)
  # AVX1 at most: must run on i5-3470 class CPUs (never /arch:AVX2).
  add_compile_options(/utf-8 /W3 /arch:AVX /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /DWIN32_LEAN_AND_MEAN)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")   # static CRT, no vcruntime redistributable
endif()

set(GL_INC ${CMAKE_SOURCE_DIR}/transport/include ${CMAKE_SOURCE_DIR}/vlan/include ${CMAKE_SOURCE_DIR}/compat/include ${CMAKE_SOURCE_DIR}/core/include)
function(gl_link tgt)
  target_include_directories(${tgt} PRIVATE ${GL_INC})
  target_link_libraries(${tgt} PRIVATE OpenSSL::SSL OpenSSL::Crypto)
  if(WIN32)
    target_link_libraries(${tgt} PRIVATE ws2_32 iphlpapi winhttp crypt32 advapi32 user32)
  else()
    target_link_libraries(${tgt} PRIVATE pthread)
  endif()
endfunction()

set(GL_VERSION "0.0.0-dev" CACHE STRING "Version shown in the window and used by the update check (x.y.z[-pre])")
if(WIN32)
  # The service resolves its built-in game profiles relative to the executable directory.
  # Keep the runtime data beside binaries in the build tree, just as package-windows.sh does in distributions.
  file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/profiles")
  configure_file("${CMAKE_SOURCE_DIR}/profiles/games.json" "${CMAKE_BINARY_DIR}/profiles/games.json" COPYONLY)

  # The native window: plain Win32 + common controls, talks to the service over its control pipe (no GameNetworkingSockets, no browser).
  file(READ ${CMAKE_SOURCE_DIR}/gui/pinned_keys.txt GL_PINNED_KEYS)
  file(WRITE ${CMAKE_BINARY_DIR}/gui/pinned_keys.inc "static const char kPinnedKeys[] = R\"GLKEYS(\n${GL_PINNED_KEYS})GLKEYS\";\n")
  add_executable(gamelink WIN32 gui/gamelink_gui.cpp gui/update_client_win.cpp transport/src/json.cpp transport/src/update.cpp transport/src/identity.cpp gui/gamelink.rc)
  target_include_directories(gamelink PRIVATE ${CMAKE_SOURCE_DIR}/gui ${CMAKE_BINARY_DIR}/gui ${CMAKE_SOURCE_DIR}/transport/include)
  target_compile_definitions(gamelink PRIVATE GL_VERSION_STRING="${GL_VERSION}")
  target_link_libraries(gamelink PRIVATE OpenSSL::SSL OpenSSL::Crypto comctl32 comdlg32 shell32 ole32 winhttp user32 gdi32 advapi32 crypt32 ws2_32)
  if(MSVC)
    target_link_options(gamelink PRIVATE /MANIFEST:NO) # gui/gamelink.rc embeds the pinned manifest; do not generate a second one
  endif()
  if(MINGW)
    target_link_options(gamelink PRIVATE -municode)
  endif()
  # Test build of the same window: a second thread drives it (gui/tests/ui_scenarios.inc). Run against gui/tests/fake_service.exe (see docs/TESTING.md).
  set(GL_UITEST_KIND "")
  if(MSVC)
    set(GL_UITEST_KIND WIN32)   # MSVC infers the entry point (wWinMain) only for a GUI-subsystem target; MinGW keeps a console so its output is visible
  endif()
  add_executable(gamelink_uitest ${GL_UITEST_KIND} gui/gamelink_gui.cpp gui/update_client_win.cpp transport/src/json.cpp transport/src/update.cpp transport/src/identity.cpp gui/gamelink.rc)
  target_include_directories(gamelink_uitest PRIVATE ${CMAKE_SOURCE_DIR}/gui ${CMAKE_BINARY_DIR}/gui ${CMAKE_SOURCE_DIR}/transport/include)
  target_compile_definitions(gamelink_uitest PRIVATE GL_UI_TEST GL_VERSION_STRING="${GL_VERSION}")
  target_link_libraries(gamelink_uitest PRIVATE OpenSSL::SSL OpenSSL::Crypto comctl32 comdlg32 shell32 ole32 winhttp user32 gdi32 advapi32 crypt32 ws2_32)
  if(MSVC)
    target_link_options(gamelink_uitest PRIVATE /MANIFEST:NO) # gui/gamelink.rc embeds the pinned manifest; do not generate a second one
  endif()
  if(MINGW)
    target_link_options(gamelink_uitest PRIVATE -municode -mconsole)
  endif()
  add_executable(gl_fake_chat WIN32 gui/tests/fake_chat.cpp)   # stand-in for chat\gamelink-chat.exe in the native-window scenarios
  if(MINGW)
    target_link_options(gl_fake_chat PRIVATE -municode -mwindows)
  endif()
  add_executable(gl_fake_game WIN32 gui/tests/fake_game.cpp)   # stand-in for a game: logs its start, stays alive GL_FAKE_GAME_MS
  if(MINGW)
    target_link_options(gl_fake_game PRIVATE -municode -mwindows)
  endif()
  add_executable(gl_fake_service gui/tests/fake_service.cpp transport/src/json.cpp) # wmain() is a console entry point, not WinMain()
  target_include_directories(gl_fake_service PRIVATE ${CMAKE_SOURCE_DIR}/transport/include)
  if(MINGW)
    target_link_options(gl_fake_service PRIVATE -municode -mconsole)
  endif()
endif()

enable_testing()
set(T ${CMAKE_SOURCE_DIR}/transport/src)
add_executable(invite_test transport/tests/invite_test.cpp ${T}/invite.cpp ${T}/identity.cpp ${T}/json.cpp)
gl_link(invite_test)
add_test(NAME invite COMMAND invite_test ${CMAKE_SOURCE_DIR}/pkg/invite/testdata/vectors.json WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(identity_test transport/tests/identity_test.cpp ${T}/identity.cpp)
gl_link(identity_test)
add_test(NAME identity COMMAND identity_test)

add_executable(lan_test transport/tests/lan_test.cpp ${T}/lan.cpp ${T}/identity.cpp ${T}/json.cpp)
gl_link(lan_test)
add_test(NAME lan COMMAND lan_test pkg/lan/testdata/vectors.json WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(update_test transport/tests/update_test.cpp ${T}/update.cpp ${T}/identity.cpp ${T}/json.cpp)
gl_link(update_test)
add_test(NAME update COMMAND update_test pkg/update/testdata/vectors.json WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(endpoints_test transport/tests/endpoints_test.cpp ${T}/endpoints.cpp ${T}/netdiag.cpp ${T}/http.cpp ${T}/identity.cpp ${T}/json.cpp)
gl_link(endpoints_test)
add_test(NAME endpoints COMMAND endpoints_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(vlan_test vlan/tests/vlan_test.cpp vlan/src/vlan.cpp ${T}/json.cpp)
gl_link(vlan_test)
add_test(NAME vlan COMMAND vlan_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(firewall_test vlan/tests/firewall_test.cpp vlan/src/firewall.cpp)
gl_link(firewall_test)
add_test(NAME firewall COMMAND firewall_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(compat_test compat/tests/compat_test.cpp compat/src/compat.cpp compat/src/gbe_interfaces.cpp ${T}/identity.cpp ${T}/json.cpp)
gl_link(compat_test)
add_executable(compat_manage_test compat/tests/compat_manage_test.cpp compat/src/compat.cpp compat/src/compat_manage.cpp compat/src/gbe_interfaces.cpp ${T}/identity.cpp ${T}/json.cpp)
gl_link(compat_manage_test)
add_test(NAME compat_manage COMMAND compat_manage_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
if(EXISTS ${CMAKE_SOURCE_DIR}/compat/gbe/x64/steam_api64.dll)   # run scripts/fetch-gbe.sh first for the real-binary checks
  add_test(NAME compat COMMAND ${CMAKE_COMMAND} -E env GBE_DIR=${CMAKE_SOURCE_DIR}/compat/gbe $<TARGET_FILE:compat_test> WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
else()
  add_test(NAME compat COMMAND compat_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endif()

add_executable(games_test service/tests/games_test.cpp service/src/games.cpp compat/src/compat.cpp compat/src/gbe_interfaces.cpp ${T}/identity.cpp ${T}/json.cpp vlan/src/vlan.cpp)
target_include_directories(games_test PRIVATE ${CMAKE_SOURCE_DIR}/service/include)
gl_link(games_test)
add_test(NAME games COMMAND games_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Built-in host server: netaddr, UPnP client (against a fake router on loopback), BuildAdvert, EmbeddedServer (fake spawner).
add_executable(hosting_test service/tests/hosting_test.cpp service/src/upnp.cpp service/src/embedded_server.cpp ${T}/http.cpp ${T}/identity.cpp)
target_include_directories(hosting_test PRIVATE ${CMAKE_SOURCE_DIR}/service/include)
gl_link(hosting_test)
add_test(NAME hosting COMMAND hosting_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

set(GL_HOSTING_SRC service/src/builtin_host.cpp service/src/upnp.cpp service/src/embedded_server.cpp)
add_executable(builtin_host_test service/tests/builtin_host_test.cpp ${GL_HOSTING_SRC} vlan/src/firewall.cpp ${T}/http.cpp ${T}/identity.cpp)
target_include_directories(builtin_host_test PRIVATE ${CMAKE_SOURCE_DIR}/service/include)
gl_link(builtin_host_test)
add_test(NAME builtin_host COMMAND builtin_host_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Chat / file-transfer core (Qt-free; the Qt window is social/ui, built separately): verified resumable cache, torrent-style transfer,
# frames, signed envelopes, chat history.
add_executable(social_core_test social/core/tests/core_test.cpp social/core/service_link.cpp social/core/manifest.cpp social/core/blobstore.cpp social/core/transfer.cpp social/core/proto.cpp social/core/chatstore.cpp social/core/media/mediacrypto.cpp ${T}/json.cpp ${T}/identity.cpp)
gl_link(social_core_test)
add_test(NAME social_core COMMAND social_core_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# The peer-to-peer Node (handshake, rooms, messages, files) on an in-memory network, and over real loopback TCP.
set(GL_SOCIAL_NODE_SRC social/core/service_link.cpp social/core/node.cpp social/core/node_msg.cpp social/core/node_files.cpp social/core/node_call.cpp social/core/node_watch.cpp social/core/node_net.cpp social/core/node_cache.cpp social/core/node_roompic.cpp social/core/netsync.cpp social/core/netlog.cpp social/core/netlog_crypto.cpp social/core/transfer_queue.cpp social/core/manifest.cpp social/core/blobstore.cpp social/core/transfer.cpp social/core/proto.cpp social/core/chatstore.cpp social/core/media/mediacrypto.cpp ${T}/json.cpp ${T}/identity.cpp)
add_executable(social_net_test social/core/tests/net_test.cpp ${GL_SOCIAL_NODE_SRC})
gl_link(social_net_test)
add_test(NAME social_net COMMAND social_net_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
# Replicated network log (roles, rooms, messages as signed events). netlog_test uses a fake crypto scheme; netlog_real_test uses real Ed25519/SHA-256.
add_executable(social_netlog_test social/core/tests/netlog_test.cpp social/core/netlog.cpp ${T}/json.cpp)
gl_link(social_netlog_test)
add_test(NAME social_netlog COMMAND social_netlog_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_executable(social_netlog_real_test social/core/tests/netlog_real_test.cpp social/core/netlog.cpp social/core/netlog_crypto.cpp ${T}/json.cpp ${T}/identity.cpp)
gl_link(social_netlog_real_test)
add_test(NAME social_netlog_real COMMAND social_netlog_real_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
# Network log synchronisation + coordinator election between simulated PCs (in-memory bus, real Ed25519, real files)
add_executable(social_netsync_test social/core/tests/netsync_test.cpp social/core/netsync.cpp social/core/netlog.cpp social/core/netlog_crypto.cpp ${T}/json.cpp ${T}/identity.cpp)
gl_link(social_netsync_test)
add_test(NAME social_netsync COMMAND social_netsync_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# External VLAN core (adapter detection, manual addresses, server failover, TCP probe, diagnostics, saved networks). POSIX test: uses real loopback sockets.
if(NOT WIN32)
  add_executable(extvlan_test transport/tests/extvlan_test.cpp ${T}/extvlan.cpp ${T}/json.cpp)
  gl_link(extvlan_test)
  add_test(NAME extvlan COMMAND extvlan_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endif()
add_executable(extvlan_invite_test transport/tests/extvlan_invite_test.cpp ${T}/extvlan.cpp ${T}/extvlan_invite.cpp ${T}/invite.cpp ${T}/identity.cpp ${T}/json.cpp)
gl_link(extvlan_invite_test)
add_test(NAME extvlan_invite COMMAND extvlan_invite_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
# what the Windows GUI page makes of the chat's snapshot of the shared network (header-only model, no Win32)
add_executable(netview_test gui/tests/netview_test.cpp ${T}/json.cpp)
gl_link(netview_test)
add_test(NAME netview COMMAND netview_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
# join a server by address: fingerprint + trust on first use (a real loopback HTTP server stands in for the GameLink server).
# Its loopback HTTP harness uses POSIX sockets, so it is not built by the Windows/MinGW test targets.
if(NOT WIN32)
  add_executable(serverid_test transport/tests/serverid_test.cpp ${T}/serverid.cpp ${T}/http.cpp ${T}/json.cpp ${T}/identity.cpp)
  gl_link(serverid_test)
  add_test(NAME serverid COMMAND serverid_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endif()
# BuildAdvert with External VLAN addresses (the invite lists the VPN address first, even for Hamachi 25.x / Radmin 26.x)
add_executable(vlan_advert_test service/tests/vlan_advert_test.cpp service/src/embedded_server.cpp ${T}/http.cpp ${T}/identity.cpp)
target_include_directories(vlan_advert_test PRIVATE ${CMAKE_SOURCE_DIR}/service/include)
gl_link(vlan_advert_test)
add_test(NAME vlan_advert COMMAND vlan_advert_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Chat listener supervisor: adapter-startup races, retry, address changes, occupied port vs missing address. Real-socket checks run on Linux only.
add_executable(social_listener_test social/core/tests/listener_test.cpp social/core/chat_listener.cpp social/core/local_addrs.cpp social/core/tcp_transport.cpp ${GL_SOCIAL_NODE_SRC})
gl_link(social_listener_test)
find_package(Threads REQUIRED)
target_link_libraries(social_listener_test PRIVATE Threads::Threads)
add_test(NAME social_listener COMMAND social_listener_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
if(NOT WIN32)
  add_executable(social_tcp_test social/core/tests/tcp_test.cpp social/core/tcp_transport.cpp ${GL_SOCIAL_NODE_SRC})
  gl_link(social_tcp_test)
  find_package(Threads REQUIRED)
  target_link_libraries(social_tcp_test PRIVATE Threads::Threads)
  add_test(NAME social_tcp COMMAND social_tcp_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endif()

if(NOT WIN32)
  # ServiceCore "host" without servers, end to end, against a stub Transport (so no GameNetworkingSockets is needed; the stub header
  # directory is added to THIS target only).
  add_executable(service_host_test service/tests/service_host_test.cpp service/tests/transport_stub.cpp service/src/service_core.cpp compat/src/compat_manage.cpp ${T}/endpoints.cpp ${T}/extvlan.cpp ${T}/extvlan_invite.cpp ${T}/serverid.cpp ${T}/netdiag.cpp ${GL_HOSTING_SRC}
    ${T}/lan.cpp service/src/games.cpp compat/src/compat.cpp compat/src/gbe_interfaces.cpp vlan/src/firewall.cpp vlan/src/session.cpp vlan/src/vlan.cpp
    core/src/engine.cpp ${T}/invite.cpp ${T}/http.cpp ${T}/identity.cpp ${T}/json.cpp ${T}/tunnel.cpp)
  target_include_directories(service_host_test PRIVATE ${CMAKE_SOURCE_DIR}/service/include ${CMAKE_SOURCE_DIR}/service/tests ${CMAKE_SOURCE_DIR}/service/tests/stub)
  gl_link(service_host_test)
  add_test(NAME service_host COMMAND service_host_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endif()

if(GL_WITH_GNS)
  set(GNS_ROOT "" CACHE PATH "Patched GNS install prefix (static)")
  # GNS's static archive contains generated protobuf messages; explicitly link
  # the matching runtime because its exported target omits it on MSVC/vcpkg.
  # vcpkg exports a config package on Windows; Linux distro packages use CMake's
  # FindProtobuf module instead.
  if(WIN32)
    set(Protobuf_USE_STATIC_LIBS ON)
    find_package(protobuf CONFIG REQUIRED)
  else()
    find_package(Protobuf REQUIRED)
  endif()
  find_package(GameNetworkingSockets CONFIG REQUIRED)
  set(GL_NET ${T}/transport.cpp ${T}/tunnel.cpp ${T}/identity.cpp ${T}/http.cpp ${T}/json.cpp)
  add_executable(gl_peer transport/tests/gl_peer.cpp ${GL_NET})
  add_executable(gl_vlan_peer vlan/tests/gl_vlan_peer.cpp core/src/engine.cpp ${T}/invite.cpp vlan/src/session.cpp vlan/src/vlan.cpp ${GL_NET})
  add_executable(gl_auth_helper transport/tests/gl_auth_helper.cpp)
  add_executable(gl_svc_peer service/tests/gl_svc_peer.cpp service/src/service_core.cpp compat/src/compat_manage.cpp ${T}/endpoints.cpp ${T}/extvlan.cpp ${T}/extvlan_invite.cpp ${T}/serverid.cpp ${T}/netdiag.cpp ${GL_HOSTING_SRC} ${T}/lan.cpp service/src/games.cpp compat/src/compat.cpp compat/src/gbe_interfaces.cpp vlan/src/firewall.cpp core/src/engine.cpp ${T}/invite.cpp vlan/src/session.cpp vlan/src/vlan.cpp ${GL_NET})
  target_include_directories(gl_svc_peer PRIVATE ${CMAKE_SOURCE_DIR}/service/include)
  foreach(t gl_peer gl_vlan_peer gl_auth_helper gl_svc_peer)
    gl_link(${t})
    target_compile_definitions(${t} PRIVATE STEAMNETWORKINGSOCKETS_STATIC_LINK)
    target_link_libraries(${t} PRIVATE GameNetworkingSockets::GameNetworkingSockets_s protobuf::libprotobuf protobuf::libprotobuf-lite)
  endforeach()
  if(WIN32)
    # The Windows service (runs as LocalSystem) and its pipe client.
    add_executable(gamelink-svc service/src/svc_windows.cpp service/src/service_core.cpp compat/src/compat_manage.cpp ${T}/endpoints.cpp ${T}/extvlan.cpp ${T}/extvlan_invite.cpp ${T}/serverid.cpp ${T}/netdiag.cpp ${GL_HOSTING_SRC} ${T}/lan.cpp service/src/games.cpp compat/src/compat.cpp compat/src/gbe_interfaces.cpp core/src/engine.cpp ${T}/invite.cpp
      vlan/src/session.cpp vlan/src/vlan.cpp vlan/src/wintun_adapter.cpp vlan/src/firewall.cpp ${GL_NET})
    target_include_directories(gamelink-svc PRIVATE ${CMAKE_SOURCE_DIR}/service/include)
    target_compile_definitions(gamelink-svc PRIVATE STEAMNETWORKINGSOCKETS_STATIC_LINK)
    target_link_libraries(gamelink-svc PRIVATE GameNetworkingSockets::GameNetworkingSockets_s protobuf::libprotobuf protobuf::libprotobuf-lite)
    gl_link(gamelink-svc)
    if(MINGW)
      target_link_options(gamelink-svc PRIVATE -municode)
    endif()
    add_executable(gl_ctl service/src/gl_ctl.cpp)
    add_executable(gamelink-overlay WIN32 overlay/overlay.cpp ${T}/json.cpp)   # no injection: see overlay/overlay.cpp
    target_include_directories(gamelink-overlay PRIVATE ${GL_INC})
    target_link_libraries(gamelink-overlay PRIVATE user32 gdi32)
    if(MINGW)
      target_link_options(gamelink-overlay PRIVATE -municode)
    endif()
    if(MINGW)
      target_link_options(gl_ctl PRIVATE -municode)
    endif()
  endif()
endif()

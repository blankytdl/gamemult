// Finding, starting and attaching to players: mpv-family (mpv, mpv.net, AnimePlayer, ...) and VLC-family (VLC, VLC portable).
#pragma once
#include "player_common.h"
namespace gl::social::core::watch {
enum class PlayerKind { Mpv, Vlc };
struct PlayerChoice { PlayerKind kind = PlayerKind::Mpv; std::string exe, label, ipcPath; std::vector<std::string> extraArgs; };   // ipcPath: mpv only, "" = use the player's own configured pipe, else a fresh private one
PlayerKind KindOfExe( const std::string &exe );                         // a file name with "vlc" in it is VLC; anything else that is a player is driven like mpv
std::vector<PlayerChoice> DetectPlayers();                              // what is installed here (Program Files, scoop, PATH, ...), best first; AnimePlayer next to its AnimeLibrary is found as "AnimePlayer"
std::string MpvConfiguredIpc( const std::string &exe );                 // the input-ipc-server a portable mpv/mpv.net/AnimePlayer config sets ("" = none)
std::vector<std::string> MpvAttachCandidates();                         // pipes/sockets worth trying when the person already has a player open
struct LaunchResult { std::unique_ptr<LivePlayer> player; std::shared_ptr<Process> process; std::string error, describe; };
LaunchResult LaunchPlayer( const PlayerChoice &c, const std::string &file, const PlayerEvents &ev, int connectTimeoutMs = 20000 );
LaunchResult AttachMpv( const std::string &ipcPathOrEmpty, const PlayerEvents &ev );   // "" = try MpvAttachCandidates()
}

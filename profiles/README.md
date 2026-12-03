# Game profiles

`games.json` is imported unmodified from MiniLAN (https://github.com/Uss15/minilan-vpn, `shared/games.json`, MIT License,
see `licenses/third-party/MiniLAN-MIT.txt`). It lists, per game, the UDP/TCP ports used for LAN play; GameLink uses
the UDP ports to restrict broadcast/multicast forwarding. The `tip` texts mention MiniLAN's old 100.77.x.x addresses;
the service rewrites them to GameLink's 10.77.0.x network when it sends them to the UI (the file itself stays untouched for re-syncing).
GameLink-specific additions (extra multicast groups, Steamworks hints) belong in separate files so this file can be re-synced.
Profiles are community data: unverified for any game until tested.

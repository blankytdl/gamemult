// Control and page identifiers of the native GameLink window (shared with the UI test driver).
#pragma once
enum {
  ID_TAB = 100, ID_BANNER, ID_STATUSBAR,
  // pages (child windows that hold the controls of one tab)
  ID_PAGE_PLAY = 150, ID_PAGE_FRIENDS, ID_PAGE_LAN, ID_PAGE_DIAG, ID_PAGE_SETTINGS, ID_PAGE_CHAT, ID_PAGE_VLAN,
  // Play: setup
  C_GAME = 200, S_GAMEINFO, B_ADDFOLDER, G_HOST, E_HOSTPW, K_APPROVAL, K_LAN, K_ANNOUNCE, K_RELAY, B_HOST, G_JOIN, E_INVITE, E_JOINPW, B_JOIN, S_LAUNCH, B_CHANGEEXE, K_AUTOPLAY, K_OWNSERVER,
  // Play: session
  S_SESSION = 240, S_JOINMSG, E_MYINVITE, B_COPYINVITE, L_PEERS, L_PENDING, B_APPROVE, B_DENY, B_KICK, B_BAN, B_LEAVE, E_LOG,
  // Friends
  E_MYKEY = 270, B_COPYKEY, K_ONLINE, E_FRIENDKEY, B_ADDFRIEND, L_FRIENDS, B_FRIENDJOIN, B_FRIENDREMOVE, L_REQUESTS, B_ACCEPT, B_DECLINE,
  // Chat tab (the embedded Qt chat app; these controls only show while it is not running)
  S_CHATMSG = 350, B_CHATRETRY, B_CHATSTANDALONE,
  // Local network
  L_LAN = 300, B_LANJOIN,
  // Connection test
  B_RUNDIAG = 310, L_DIAG,
  // Settings
  E_SERVERS = 330, E_NAME, C_TCPRELAY, B_SAVESET, S_VERSION, E_UPDURL, B_CHECKUPD, S_UPDMSG, B_APPLYUPD, E_PUBHOST
};
#define GL_WINDOW_CLASS L"GameLinkMainWindow"

// External VLAN page (tab 7): use ZeroTier / Packet Raft / Hotshare / Radmin VPN / Hamachi / any IPv4 adapter as the network path
enum {
  L_VADAPT = 400, B_VREFRESH, K_VOTHER, E_VIP, E_VPORT, B_VTEST, B_VCONNECT, B_VHOST, E_VINVITE, E_VPW, K_VAUTO,
  S_VVERDICT, L_VDIAG, L_VNETS, B_VNETUSE, B_VNETSAVE, B_VNETREMOVE, L_VPEERS, S_VHINT,
  // the shared network view of this page (read-only; managing it happens in the chat's Network window)
  B_VVCONN, B_VVNET, S_NHEAD, L_NMEMBERS, L_NROOMS, L_NREQS, S_NDIAG, B_NOPEN,
  // per-game Goldberg choice (before Host/Join) and the game controls of the session view
  C_GBE, B_GBEDIR, S_GBE, S_AGAME, B_LAUNCH, B_CHANGEEXE2
};

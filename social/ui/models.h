// Plain data shown by the chat window. The window knows nothing about sockets or files: it talks to a ChatBackend (backend.h).
#pragma once
#include <QDateTime>
#include <QList>
#include <QImage>
#include <QPoint>
#include "shortcut.h"
#include <QPixmap>
#include <QString>
#include <optional>

namespace gl::social {
enum class Delivery { Sending, Sent, Read };
enum class XferState { Idle, Active, Paused, PeerPaused, WaitingForPeer, Done };   // Idle = offered, nothing happens until the user taps Download; Active = moving now; Paused = I paused; PeerPaused = the sender paused sending; WaitingForPeer = nobody who has it is online: it resumes by itself
struct Attachment {
	QString id, name; qint64 size = 0, done = 0; bool image = false; QPixmap thumb; XferState state = XferState::Done; bool incoming = true, saved = false;   // saved = copied to the download folder
	int speedKBps = 0; int sources = 0; bool queued = false;   /* waiting for a free download slot (Settings > Transfers) */
                                 // peers we currently fetch from (torrent-style)
};
struct Member { QString id, name; QPixmap pfp; bool online = false; };
struct Message {
	QString id, roomId, senderId, senderName, text, replyToText; QDateTime time; bool outgoing = false; Delivery delivery = Delivery::Sent;
	std::optional<Attachment> att;
};
struct Room {
	QString id, title; bool group = false; QList<Member> members; QPixmap pfp; QString lastText; QDateTime lastTime; int unread = 0; bool voiceActive = false, voiceJoined = false; int voiceCount = 0; QStringList voiceIds;   // voiceIds: member ids currently in this room's call (for the nested "In voice" row)
	bool online = false;                                             // 1:1 chats: is the other person online
};
// The shared network (members, rooms and chat that every participating PC keeps a signed copy of; core/netsync.h). Plain data for the Network window.
struct NetMember { QString key, name, role, addr; bool online = false, me = false, coordinator = false; };
struct NetRoom { QString id, name, desc, creator, pictureMime; QByteArray picture; int unread = 0; };   // picture: PNG/JPEG bytes, empty = none
struct NetJoinReq { QString key, name, addr; };
struct NetMsg { QString id, authorKey, authorName, text; QDateTime time; };
struct NetworkInfo {
	bool active = false, waiting = false; QString netId, name, myRole, myKey, coordinator, coordinatorName; qint64 lastSyncMs = 0; int events = 0, pending = 0;   // lastSyncMs: ms since 1970 of the last change received or made; 0 = never
	QList<NetMember> members; QList<NetRoom> rooms; QList<NetJoinReq> requests; QStringList endpoints, equivocators;
};
// A server asked who it is (GET /v1/info). Nothing here is trusted until the user confirms the fingerprint.
struct ServerProbe { bool ok = false; QString error, endpoint, caPub, fingerprint, state, note, region, pinnedFingerprint; int rttMs = -1; };   // state: "new" | "trusted" | "mismatch"
struct CacheUsage { qint64 totalBytes = 0, completeBytes = 0, partialBytes = 0, limitBytes = 0; int partialItems = 0; };
struct CacheResult { bool ok = true; qint64 freedBytes = 0, remainingBytes = 0; int removed = 0, failed = 0, keptInUse = 0, keptPartial = 0; QString note; QStringList errors; };   // ok = nothing failed
struct AudioDeviceInfo { QString id, name; bool isDefault = false; };      // id: the stable device identifier (hex), name: what the user sees
struct VoiceDiag { QString id, name, state, codec, route = "N/A"; double rttMs = -1, jitterMs = -1, lossPercent = -1, sendKbps = -1, recvKbps = -1; int jitterDepthFrames = -1; bool connected = false; };   // -1 = not available (shown as N/A, never as 0)
struct VoiceUser { QString id, name; QPixmap pfp; bool local = false, reconnecting = false, muted = false, deafened = false, speaking = false, sharing = false, sharePaused = false; int volume = 100; QPixmap stream; QString streamInfo; /* streamInfo: the REAL size and rate, e.g. "1280x720 · 30 fps", or "Paused"; the picture comes from ChatBackend::shareFrame() */ };
enum class ShareRes { P480, P720, P1080, P1440, Source };
struct OverlayWin {   // one overlay's own settings (the Gaming and Voice overlays never share any of these)
	bool enabled = false; Shortcut hotkey; double opacity = 0.9, scale = 1.0; bool compact = false, hasPos = false; QPoint pos; QString screen;
	static OverlayWin Gaming() { OverlayWin o; o.hotkey = DefaultGaming(); return o; } static OverlayWin Voice() { OverlayWin o; o.hotkey = DefaultVoice(); return o; }
};
struct Settings {
	QString name = "Me", pfpPath, downloadDir, micDevice, speakerDevice; int cacheLimitMB = 2048, bwTotalKBps = 0, bwPerFileKBps = 0, maxDownloads = 3;   /* transfers: 0 = unlimited */ ShareRes shareRes = ShareRes::P720; int shareFps = 30; bool autoDownloadImages = true;
	// voice (WIP13): all OFF by default. Noise suppression / echo cancellation / AGC run on the microphone before encoding; lowCpu turns echo cancellation off and lowers the Opus effort.
	bool audioNoiseSuppression = false, audioEchoCancel = false, audioAgc = false, audioLowCpu = false; int callReconnectSec = 30; bool desktopNotifications = false, notifyRespectDnd = true;   /* desktop pop-ups for new messages and incoming calls; never shown while sharing with "hide notifications" on */   // callReconnectSec: how long a call keeps trying to reconnect a lost person (0 = do not retry; 5..300 otherwise)
	ShareRes shareMaxRes = ShareRes::P1080;   // hard ceiling on what a share may send (upgraded users: set to their old resolution, so nothing silently gets better or worse)
	bool shareCursor = true, shareHideNotifications = false; QString shareSource;
	OverlayWin gaming = OverlayWin::Gaming(), voiceOverlay = OverlayWin::Voice();   // both OFF by default; independent shortcuts (F10 / F9), positions, sizes and opacity   // shareSource: the last chosen source id, offered again but never started without a click
};
struct OverlayFriend { QString key, name, status, game; bool joinable = false; QPixmap pfp; int pingMs = -1, relayed = -1; };   // status: online | ingame | away; pingMs -1 = not measured; relayed -1 = unknown, 0 direct, 1 relay
struct SessionSummary { QString state = "unknown", game, vip; int members = 0; bool inSession = false, serviceReachable = false; };
struct OverlayPeer { QString key, name, ip; int pingMs = -1, relayed = -1; };
struct ShareSource { QString id, name; bool isWindow = false; int w = 0, h = 0; };
struct ShareInfo { bool sending = false, paused = false; int w = 0, h = 0, targetFps = 0; double fps = -1, kbps = -1, encodeMs = -1; bool limitedByCap = false; QString source, lastError; };   // streamer side: what is REALLY being sent (-1 = not measured)
inline QString ResLabel( ShareRes r ) { switch ( r ) { case ShareRes::P480: return "480p"; case ShareRes::P720: return "720p"; case ShareRes::P1080: return "1080p"; case ShareRes::P1440: return "1440p"; default: return "Source"; } }
inline QString HumanSize( qint64 b ) { const char *u[] = { "B", "KB", "MB", "GB" }; double v = b; int i = 0; while ( v >= 1024 && i < 3 ) { v /= 1024; i++; } return QString::number( v, 'f', i ? 1 : 0 ) + " " + u[i]; }
}
Q_DECLARE_METATYPE( gl::social::CacheResult )

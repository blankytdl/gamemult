// The peer-to-peer brain of the chat tab, independent of sockets and of Qt. It talks through a Transport (TCP over the GameLink virtual
// LAN in the app, an in-memory hub in the tests). Responsibilities: authenticate the other PC (signed handshake with fresh nonces),
// rooms (1:1 and groups), messages with acks / read receipts / an offline queue that survives restarts, profile names and pictures,
// and file transfer between members (offers, click to download, torrent-style swarm, pause on both sides).
// Security rules: nothing is accepted from a link before it has authenticated; a message must be signed by the key that authenticated
// the link and sent by a member of the room; a file is only served to members of a room where it was shared.
#pragma once
#include "blobstore.h"
#include "chatstore.h"
#include "proto.h"
#include "transfer.h"
#include "transfer_queue.h"
#include <atomic>
#include <list>
#include "media/mediacrypto.h"
#include "netsync.h"
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
namespace gl { class Identity; }
namespace gl::social::core {
class Transport {
public:
	virtual ~Transport() = default;
	virtual int Connect( const std::string &addr ) = 0;               // "host:port"; returns a link id (> 0, 0 = failed). The Node hears OnLinkOpen when it is usable.
	virtual void Send( int link, const std::string &bytes ) = 0;
	virtual void Close( int link ) = 0;
};
// ---- voice call signalling (the media itself is in media/): one call per chat room, identified by the room
bool ManifestFromJson2( const std::string &json, Manifest &m, std::string &err );   // manifest from its JSON text
struct MediaPeer { std::string key, host; int port = 0; uint16_t myIdx = 0, theirIdx = 0; std::string sendKey, recvKey; };   // everything the UDP engine needs for one remote participant
struct CallEvent { enum Kind { Changed, PeerKeyed, PeerLost, PeerLeft, Left, ShareChanged, KeyframeRequested } kind = Changed; std::string room, peer, reason; MediaPeer media; };
struct WatchEvent { std::string room, from, body; };   // a room member announced or closed a watch-together session (body: the signed JSON text, validated; never stored)
struct ShareState { bool on = false, paused = false; int w = 0, h = 0, fps = 0; };   // what a participant announces about their screen share (w/h/fps = what is really being sent)
struct CallParticipant { std::string key; bool me = false, connected = false, muted = false, deafened = false; ShareState share; };
struct CallInfo { bool known = false, joined = false; std::string room; std::vector<CallParticipant> participants; };
struct NodeEvents {   // called after the Node's lock is released; they may call back into the Node
	std::function<void( const StoredMsg & )> message;                                   // a new message (incoming, or one we just sent)
	std::function<void( const std::string &room, const std::string &id, Deliv )> delivery;
	std::function<void()> rooms;                                                        // room list / titles / membership changed
	std::function<void( const std::string &manifestId )> transfer;                      // progress or state of a file changed
	std::function<void( const std::string &key, bool online )> presence;
	std::function<void( const std::string &key )> profile;                               // a contact's name or picture changed
	std::function<void( const std::vector<std::string> &manifestIds )> cacheChanged;     // cached files were evicted / cleared: cards for these manifests must stop claiming they are cached
	std::function<void( const WatchEvent & )> watch;                                     // an invitation to watch together (or its end) from a member of one of our chats
	std::function<void()> net;                                                           // the shared network changed: members, rooms, messages, coordinator or join requests
	std::function<void( const CallEvent & )> call;                                       // call roster / key / connection changes (never activates a microphone by itself)
};
struct NodeConfig {
	std::string dataDir, name = "Player"; std::function<int64_t()> now;   // now: milliseconds since 1970 (tests inject a fake clock)
	int64_t maxSkewMs = 10 * 60 * 1000, connectRetryMs = 4000, discoverRetryMs = 8000, askEveryMs = 3000; size_t maxPfpBytes = 256 * 1024;
	int64_t callReconnectMs = 30000;                                    // a call peer that stays unreachable this long is dropped from the call
	std::function<bool( const std::string &host )> mediaHostOk;         // may a peer name this address as its media endpoint? (the app restricts it to the virtual LAN); default: any IPv4 literal
};
struct Contact { std::string key, name, addr, pfpId; };
struct TransferInfo { bool known = false, incoming = false, uploadPaused = false, queued = false /* waiting for a free download slot */; std::string name, pausedBy; uint64_t size = 0, done = 0; TState state = TState::Idle; int sources = 0; int64_t speedBps = 0; };
class Node {
public:
	Node( Identity &id, NodeConfig cfg, Transport &tr, NodeEvents ev );
	~Node();
	// ---- from the transport
	void OnLinkOpen( int link, bool outgoing );
	void OnBytes( int link, const char *d, size_t n );
	void OnLinkClosed( int link );
	void Tick();                                                       // call every ~200 ms: reconnects, queued messages, file requests, timeouts
	// ---- people
	std::string MyKey() const { return me_; }
	void SetPeerAddress( const std::string &key, const std::string &addr );   // when the key is known
	void ConnectAddress( const std::string &addr );                           // from the GameLink service (who is on the virtual LAN): dial "ip:port", learn who answers, give them a chat
	std::vector<Contact> Contacts();
	void SetName( const std::string &name ); bool SetPicture( const std::string &path, std::string &err );   // broadcast to everyone online
	Contact GetContact( const std::string &key ); bool IsOnline( const std::string &key );
	std::string PictureFile( const std::string &key );
	// group picture: ONE per group room, shared by every member and by every view (chat list, chat header, call header). Direct chats use the other person's profile picture.
	bool SetRoomPicture( const std::string &room, const std::string &path, std::string &err );   // any member may change it; announced (signed) to the other members, newest version wins
	std::string RoomPictureFile( const std::string &room ); std::string RoomPictureId( const std::string &room );   // path once it is on this PC, else ""                  // path of a contact's picture once it has arrived, else ""
	// ---- rooms and messages
	std::string OpenDm( const std::string &otherKey );
	std::string CreateGroup( const std::string &title, const std::vector<std::string> &memberKeys );
	void LeaveGroup( const std::string &room );
	std::vector<StoredRoom> Rooms(); std::string RoomTitle( const std::string &room ); std::vector<StoredMsg> Messages( const std::string &room ); int Unread( const std::string &room );
	std::string SendText( const std::string &room, const std::string &text, const std::string &replyTo = "" );
	std::string SendFile( const std::string &room, const std::string &path, const std::string &displayName, std::string &err );
	void MarkRead( const std::string &room );
	// ---- files
	TransferInfo Info( const std::string &manifestId );
	bool Download( const std::string &manifestId, std::string &err );      // the user's click
	void PauseDownload( const std::string &manifestId ); void ResumeDownload( const std::string &manifestId );
	void PauseUpload( const std::string &manifestId, const std::string &peerKey = "" ); void ResumeUpload( const std::string &manifestId, const std::string &peerKey = "" );   // "" = everyone
	// ---- bandwidth + queue (WIP12e). 0 = unlimited. The total cap is shared by file uploads, file downloads and (charged first) voice / screen-share bytes;
	// the per-transfer cap applies to each file; maxActiveDownloads limits how many downloads run at once (the rest wait as "queued").
	void SetBandwidth( int64_t totalBytesPerSec, int64_t perTransferBytesPerSec, int maxActiveDownloads );
	void NoteRealtimeBytes( int64_t bytes ) { if ( bytes > 0 ) rtBytes_ += bytes; }   // voice / screen-share bytes just sent; any thread, lock-free
	bool FilePath( const std::string &manifestId, std::string &path );    // where a COMPLETE file is (cache or the sender's original), for previews
	bool SaveToDownloads( const std::string &manifestId, const std::string &dir, std::string &outPath, std::string &err );
	// ---- cache policy (downloaded data only; see blobstore.h). The sender's own files, Downloads copies, chat history, identities and settings are never touched.
	CacheStats CacheInfo(); void SetCacheLimit( uint64_t bytes );               // bytes; 0 = unlimited. Lowering the limit evicts immediately (oldest completed downloads first)
	CacheReport ClearCache( bool includePartial = false );                     // completed cached downloads (and, if asked, paused partial ones); active transfers and profile pictures stay
	CacheReport EnforceCache();                                               // also called automatically after downloads complete and periodically
	void TouchCached( const std::string &manifestId );                         // opened / previewed: counts as use
	// ---- the shared network (netlog.h / netsync.h): members, rooms and chat that EVERY participating PC keeps a signed copy of; nobody has to stay online.
	bool NetCreate( const std::string &name, std::string &err );                 // this PC creates a network and is its owner (not a server)
	bool NetJoin( const std::string &netId, std::string &err );                  // ask the members of that network (reachable on the virtual LAN or the external VLAN) to add this PC
	void NetLeave();                                                             // forget the network on this PC (the others keep their copies)
	NetView NetInfo(); std::vector<ChatMsg> NetMessages( const std::string &room );
	bool NetApprove( const std::string &key, Role role, std::string &err ); bool NetReject( const std::string &key ); bool NetRemove( const std::string &key, std::string &err ); bool NetSetRole( const std::string &key, Role role, std::string &err );
	bool NetSetRoomPicture( const std::string &room, const std::string &imageBytes, std::string &err );
	bool NetMarkRead( const std::string &room, std::string &err );
	bool NetCreateRoom( const std::string &name, const std::string &desc, bool guestsMayPost, std::string &roomId, std::string &err ); bool NetSend( const std::string &room, const std::string &text, std::string &msgId, std::string &err );
	// ---- voice calls (signalling only). Joining sends signed envelopes to the room's members; keys are agreed per pair with ephemeral X25519.
	void SetMediaEndpoint( const std::string &host, int port );          // where OUR UDP socket listens (the virtual-LAN address); port 0 = no media possible
	int SendWatch( const std::string &room, const std::string &bodyJson );   // signs and sends a watch-together announcement to the online members of the room; returns how many it reached (0 = nobody online)
	bool JoinCall( const std::string &room, std::string &err );          // the user's accept / start; one call at a time
	void LeaveCall();                                                  // explicit leave, session end or app close: tells everyone and forgets every key
	std::string CallRoom();                                            // "" when not in a call
	void SetCallState( bool muted, bool deafened );
	void SetCallReconnect( int64_t ms );                               // how long a lost call peer is retried before it is dropped (0 = drop at the next tick; the backend keeps 0 or 5..300 s)
	void SetShareState( const ShareState &s );                          // announce / update / stop our share (signed, to everyone in the call)
	void RequestKeyframe( const std::string &fromKey );                 // viewer -> sharer: "my picture is broken, send a keyframe" (signed, rate limited)                    // tell the other participants (signed); also sent with every join
	CallInfo Call( const std::string &room );                          // who is in that room's call (known = somebody is, or we are)
private:
	struct Link { int id = 0; bool outgoing = false, open = false, authed = false, sentAuth = false, gotHi = false; std::string nonceMine, nonceTheirs, key, expectKey, addr; FrameReader rd; };
	struct Offer { Manifest m; std::set<std::string> rooms; std::string from; bool mine = false, isPublic = false; };
	struct Scope; friend struct Scope;
	int64_t Now() const; std::string RandHex( int bytes ) const;
	void Emit( std::function<void()> f ) { pending_.push_back( std::move( f ) ); }
	void SendCtl( int link, const std::string &json ); void SendEnv( int link, Envelope e ); void SendTo( const std::string &key, const std::string &json );
	Link *LinkOf( const std::string &key ); void CloseLink( int link, const char *why ); void Handle( Link &l, const FrameReader::Frame &f );
	void HandleHi( Link &l, const std::string &json ); void HandleEnvelope( Link &l, const std::string &json ); void HandleCtl( Link &l, const Json &j, const std::string &json ); void HandleFileCtl( Link &l, const std::string &json ); void HandlePiece( Link &l, const std::string &payload );
	void OnAuth( Link &l, const Envelope &e, const Json &body ); void OnMsg( Link &l, const Envelope &e, const Json &body ); void OnRoomCreate( Link &l, const Envelope &e, const Json &body ); void OnLeave( Link &l, const Envelope &e ); void OnProfile( Link &l, const Envelope &e, const Json &body );
	void EnsureLink( const std::string &key ); void FlushOutbox( const std::string &key ); std::string RoomBody( const std::string &room ) const; void SendMsgEnv( int link, const StoredMsg &m ); void AddOutbox( const std::string &key, const std::string &room, const std::string &id ); void DelOutbox( const std::string &key, const std::string &id );
	void SaveOutboxLine( const std::string &line ); void LoadState(); void SaveContacts(); void SaveRoomsFile(); void SaveSets();
	bool Member( const std::string &room, const std::string &key ) const; bool MayFetch( const std::string &id, const std::string &key ) const; void RegisterOffer( const Manifest &m, const std::string &room, const std::string &from, bool mine );
	Transfer *GetTransfer( const std::string &id, bool create ); void StartTransferNetwork( const std::string &id ); void AskFile( const std::string &id ); void PumpTransfers(); std::vector<std::string> FileAudience( const std::string &id ) const;
	void AnnounceProfile( const std::string &onlyKey ); std::string AuthBody( const std::string &nonce ) const; void RegisterPfp( const std::string &key, const Json &pfp );
	Identity &id_; NodeConfig cfg_; Transport &tr_; NodeEvents ev_; std::string me_; mutable std::mutex mu_; std::vector<std::function<void()>> pending_;
	ChatStore store_; BlobStore blobs_; Seeder seeder_; std::map<int, Link> links_; std::map<std::string, int> keyLink_; std::map<std::string, Contact> contacts_; std::map<std::string, int64_t> lastConnect_;
	std::map<std::string, StoredRoom> rooms_; std::map<std::string, std::map<std::string, std::string>> outbox_;   // key -> msg id -> room
	std::map<std::string, Offer> offers_; std::map<std::string, std::unique_ptr<Transfer>> transfers_; std::map<std::string, int64_t> lastAsk_; std::set<std::string> userPaused_, uploadPaused_;
	struct CPeer { std::string key, theirPub, host, sendKey, recvKey; media::Ephemeral eph; bool hasEph = false, joined = false, connected = false, keyed = false, muted = false, deaf = false; ShareState share; int64_t lastKfReq = 0; int port = 0; uint16_t theirIdx = 0; uint64_t lastCtr = 0; int64_t lostAt = 0, nextTry = 0; int tries = 0; };
	struct CallRec { std::string room; bool me = false; uint16_t myIdx = 0; uint64_t ctr = 0; std::map<std::string, CPeer> peers; };
	void OnRoomPic( Link &l, const Envelope &e, const Json &body ); void SendRoomPic( const std::string &room, const std::string &key ); void RegisterRoomPic( const std::string &room, const std::string &from, const Manifest &m, int64_t ver ); void SendRoomPicsTo( const std::string &key );
	uint64_t NextCtr( CallRec &r ) { r.ctr = std::max<uint64_t>( r.ctr + 1, (uint64_t)Now() ); return r.ctr; }   // monotonic across leave/rejoin (and across restarts: seeded from the clock)
	void OnWatch( Link &l, const Envelope &e, const Json &body ); std::map<std::string, double> watchCtr_; std::map<std::string, std::string> openWatch_; void ResendWatchTo( const std::string &key );   // openWatch_: our own announcement per room while a session is open, handed to members whose link comes up later   // per sender: the newest announcement counter seen (replays are ignored)
	void OnCall( Link &l, const Envelope &e, const Json &body ); void SendCallJoin( CallRec &r, CPeer &p, bool re ); bool KeyCallPeer( CallRec &r, CPeer &p ); void CallLinkLost( const std::string &key ); void CallLinkBack( const std::string &key ); void TickCalls();
	void DropCallPeer( const std::string &room, const std::string &key, const char *reason ); void EmitCall( CallEvent ev ); void LeaveCallLocked(); static std::string CallId( const std::string &room );
	std::set<std::string> CacheProtected(); void AfterEviction( const CacheReport &r ); int64_t lastCacheCheck_ = 0, lastMetaFlush_ = 0; void TickCache();
	std::map<std::string, CallRec> calls_; std::string callRoom_, mediaHost_; int mediaPort_ = 0; bool myMuted_ = false, myDeaf_ = false; ShareState myShare_;
	// bandwidth + queue (node_files.cpp)
	struct Deferred { std::string key, id; int64_t piece = 0, at = 0; };
	bool ServePiece( const std::string &key, const std::string &id, int64_t piece );   // false = throttled: ask again later
	void ProcessDeferred(); void StartQueued(); void FinishQueued(); uint64_t UploadItem( const std::string &id ); uint64_t DownloadItem( const std::string &id, bool create, bool active );
	TransferQueue q_{ [this] { return Now(); }, 3 }; std::map<std::string, uint64_t> dlItem_, ulItem_; std::map<uint64_t, std::string> itemFile_; std::list<Deferred> deferred_;
	std::set<std::pair<std::string, std::string>> resumeAsk_; int64_t perTransferBps_ = 0, lastQClean_ = 0; std::atomic<int64_t> rtBytes_{ 0 };
	std::unique_ptr<NetSync> net_; void InitNet(); void OnNet( Link &l, const Envelope &e, const Json &body );   // node_net.cpp
	std::string myPfpJson_; std::set<std::string> fetchingPfp_, selfAddrs_; std::map<std::string, std::set<std::string>> roomAnnounce_;   // key -> group rooms that member has not been told about yet
};
}

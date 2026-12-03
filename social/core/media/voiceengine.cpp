#include "voiceengine.h"
#include <chrono>
#include <cstring>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef int socklen_t;
static void CloseSock( int s ) { closesocket( (SOCKET)s ); }
static bool SetNonBlocking( int s ) { u_long m = 1; return ioctlsocket( (SOCKET)s, FIONBIO, &m ) == 0; }
#define GL_POLL WSAPoll
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
static void CloseSock( int s ) { close( s ); }
static bool SetNonBlocking( int s ) { int f = fcntl( s, F_GETFL, 0 ); return f >= 0 && fcntl( s, F_SETFL, f | O_NONBLOCK ) == 0; }
#define GL_POLL poll
#endif
namespace gl::social::media {
VoiceEngine::VoiceEngine() {}
VoiceEngine::~VoiceEngine() { Stop(); }
int64_t VoiceEngine::Now() const { return now_ ? now_() : std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now().time_since_epoch() ).count(); }
bool VoiceEngine::Start( const VoiceEngineConfig &c, std::string &err ) {
	if( running_ ) { err = "already running"; return false; } in_addr a{}; if( c.bindHost.empty() || c.bindHost == "0.0.0.0" || inet_pton( AF_INET, c.bindHost.c_str(), &a ) != 1 || a.s_addr == 0 ) { err = "voice must bind to one specific virtual-LAN address"; return false; }
	if( c.port < 0 || c.port > 65535 ) { err = "bad port"; return false; }
#ifdef _WIN32
	WSADATA wd; WSAStartup( MAKEWORD( 2, 2 ), &wd );
#endif
	int s = (int)socket( AF_INET, SOCK_DGRAM, 0 ); if( s < 0 ) { err = "cannot create a UDP socket"; return false; }
	sockaddr_in sa{}; sa.sin_family = AF_INET; sa.sin_addr = a; sa.sin_port = htons( (uint16_t)c.port );
	if( bind( s, (sockaddr *)&sa, sizeof sa ) != 0 || !SetNonBlocking( s ) ) { CloseSock( s ); err = "cannot bind the voice socket to " + c.bindHost; return false; }
	socklen_t l = sizeof sa; getsockname( s, (sockaddr *)&sa, &l ); port_ = ntohs( sa.sin_port ); sock_ = s; now_ = c.now; enc_.SetBitrate( c.bitrate ); if( !enc_.Ok() ) { CloseSock( s ); sock_ = -1; err = "Opus encoder unavailable"; return false; }
	running_ = true; vstop_ = false; th_ = std::thread( [this] { RecvLoop(); } ); vth_ = std::thread( [this] { DecodeLoop(); } ); return true;
}
void VoiceEngine::Stop() {
	if( running_.exchange( false ) ) { { std::lock_guard<std::mutex> g( vmu_ ); vstop_ = true; vq_.clear(); } vcv_.notify_all(); if( th_.joinable() ) th_.join(); if( vth_.joinable() ) vth_.join(); }
	if( sock_ >= 0 ) { CloseSock( sock_ ); sock_ = -1; }
	std::lock_guard<std::mutex> g( mu_ ); peers_.clear(); port_ = 0; localSpeaking_ = false; inLevel_ = -120; localSd_.Reset();
}
void VoiceEngine::SetBitrate( int bps ) { std::lock_guard<std::mutex> g( mu_ ); enc_.SetBitrate( bps ); }
void VoiceEngine::SetLowCpu( bool on ) { std::lock_guard<std::mutex> g( mu_ ); enc_.SetComplexity( on ? 2 : 5 ); }
void VoiceEngine::AddPeer( const PeerKeys &k ) {
	auto p = std::make_unique<Peer>(); p->k = k; if( !p->op.Init( k.recvKey, k.theirIdx ) || !p->sl.Init( k.sendKey, k.myIdx ) || !p->dec.Ok() || k.port < 1 || k.port > 65535 ) return;
	in_addr a{}; if( inet_pton( AF_INET, k.host.c_str(), &a ) != 1 ) return; p->t0 = p->winStart = Now();
	std::lock_guard<std::mutex> g( mu_ ); peers_[k.key] = std::move( p );   // a new entry replaces the old one: new keys, fresh sequence space, no stale audio
}
void VoiceEngine::RemovePeer( const std::string &key ) { std::lock_guard<std::mutex> g( mu_ ); peers_.erase( key ); }
void VoiceEngine::ResetPeer( const std::string &key ) { std::lock_guard<std::mutex> g( mu_ ); auto it = peers_.find( key ); if( it != peers_.end() ) { it->second->jb.Reset(); it->second->dec.Reset(); it->second->sd.Reset(); it->second->speaking = false; } }
void VoiceEngine::SetPeerGain( const std::string &key, float g ) { std::lock_guard<std::mutex> l( mu_ ); mixer_.SetGain( key, g ); }
float VoiceEngine::PeerGain( const std::string &key ) const { return const_cast<VoiceEngine *>( this )->mixer_.Gain( key ); }
size_t VoiceEngine::PeerCount() const { return const_cast<VoiceEngine *>( this )->peers_.size(); }
void VoiceEngine::PushCaptured( const int16_t *pcm ) {
	if( !running_ ) return; float db = RmsDb( pcm, kFrameSamples ); inLevel_ = db; bool muted = muted_, was, now;
	std::vector<uint8_t> pk; std::vector<std::pair<std::string, sockaddr_in>> dst; std::vector<std::string> dgrams;
	{
		std::lock_guard<std::mutex> g( mu_ ); was = localSpeaking_; now = muted ? ( localSd_.Reset(), false ) : localSd_.Feed( db ); localSpeaking_ = now;
		if( !muted && !peers_.empty() && enc_.Encode( pcm, pk ) > 0 ) {
			tsMs_ += 20;
			for( auto &kv : peers_ ) { Peer &p = *kv.second; std::string d; if( !p.sl.Seal( MediaKind::Audio, tsMs_, pk.data(), pk.size(), d ) ) continue; sockaddr_in sa{}; sa.sin_family = AF_INET; inet_pton( AF_INET, p.k.host.c_str(), &sa.sin_addr ); sa.sin_port = htons( (uint16_t)p.k.port );
				if( sendto( sock_, d.data(), (int)d.size(), 0, (sockaddr *)&sa, sizeof sa ) == (int)d.size() ) { ++p.sent; p.bsent += d.size(); if( onSent ) onSent( d.size() ); } }   // non-blocking: a full buffer drops this packet, never stalls the capture thread
		}
	}
	if( was != now && onSpeaking ) onSpeaking( "", now );
}
void VoiceEngine::RecvLoop() {
	std::vector<uint8_t> buf( 2048 ), pl;
	while( running_ ) {
#ifdef _WIN32
		WSAPOLLFD pfd{}; pfd.fd = (SOCKET)sock_; pfd.events = POLLRDNORM;
#else
		pollfd pfd{}; pfd.fd = sock_; pfd.events = POLLIN;
#endif
		if( GL_POLL( &pfd, 1, 50 ) <= 0 ) continue;
		for( int burst = 0; burst < 256; ++burst ) {       // bounded work per wake-up
			sockaddr_in from{}; socklen_t fl = sizeof from; int n = (int)recvfrom( sock_, (char *)buf.data(), (int)buf.size(), 0, (sockaddr *)&from, &fl ); if( n <= 0 ) break;
			if( (size_t)n < kHeaderLen + kTagLen || (size_t)n > kMaxDatagram ) continue; uint16_t idx = uint16_t( ( buf[2] << 8 ) | buf[3] ); int64_t now = Now();
			std::vector<std::string> askKf; {
			std::lock_guard<std::mutex> g( mu_ );
			for( auto &kv : peers_ ) { Peer &p = *kv.second; if( p.k.theirIdx != idx ) continue; Header h; OpenResult r = p.op.Open( buf.data(), (size_t)n, h, pl );
				if( r == OpenResult::Ok ) {
					if( h.kind == MediaKind::Audio && pl.size() <= (size_t)kMaxPacket ) { ++p.recv; p.brecv += n; p.jb.Push( h.seq, now, h.ts, pl ); }
					else if( h.kind == MediaKind::Video ) {
						VideoHeader vh; const uint8_t *chunk = nullptr; size_t cl = 0;
						if( !p.sharing ) ++p.vNotSharing;                                         // nobody announced a share: authentic, but not accepted
						else if( ParseVideoPayload( pl.data(), pl.size(), vh, chunk, cl ) ) { EncodedFrame ef; p.vBytes += n; p.vBytesWin += n; if( p.reass.Push( vh, chunk, cl, now, ef ) ) { bool overflow = false; { std::lock_guard<std::mutex> vg( vmu_ ); size_t mine = 0; for( auto &q : vq_ ) if( q.key == kv.first && !q.reset ) ++mine;
								if( mine >= 3 && !ef.key ) { for( auto qi = vq_.begin(); qi != vq_.end(); ) qi = ( qi->key == kv.first && !qi->reset ) ? vq_.erase( qi ) : qi + 1; overflow = true; }   // the decoder cannot keep up: a delta frame can never be dropped on its own, so drop the lot and resynchronise on a keyframe
								else { if( ef.key ) for( auto qi = vq_.begin(); qi != vq_.end(); ) qi = ( qi->key == kv.first && !qi->reset ) ? vq_.erase( qi ) : qi + 1; vq_.push_back( { kv.first, std::move( ef ), false } ); vcv_.notify_one(); } }   // a keyframe makes everything queued before it useless
							  if( overflow ) { p.reass.Reset(); p.vDecErr += 0; } }   // Reset: wait for a keyframe (NeedKeyframe() is true now, so one is requested just below)
							if( p.reass.NeedKeyframe() && now - p.lastKfAsk > 700 ) { p.lastKfAsk = now; p.reass.KeyframeRequested(); askKf.push_back( kv.first ); } }
					}
					break; }
				else { ++p.rejected; if( r != OpenResult::BadTag ) break; } }   // BadTag: maybe another peer shares this index; any other verdict is final
			} if( onKeyframeNeeded ) for( auto &k : askKf ) onKeyframeNeeded( k );
		}
	}
}
bool VoiceEngine::SendVideoFragment( const std::vector<uint8_t> &payload ) {
	if( !running_ || payload.empty() ) return false; bool any = false; std::lock_guard<std::mutex> g( mu_ );
	for( auto &kv : peers_ ) { Peer &p = *kv.second; std::string d; if( !p.sl.Seal( MediaKind::Video, tsMs_, payload.data(), payload.size(), d ) ) continue; sockaddr_in sa{}; sa.sin_family = AF_INET; inet_pton( AF_INET, p.k.host.c_str(), &sa.sin_addr ); sa.sin_port = htons( (uint16_t)p.k.port );
		if( sendto( sock_, d.data(), (int)d.size(), 0, (sockaddr *)&sa, sizeof sa ) == (int)d.size() ) { p.bsent += d.size(); any = true; if( onSent ) onSent( d.size() ); } }   // non-blocking: a full socket buffer drops this fragment instead of stalling anything
	return any;
}
void VoiceEngine::SetPeerSharing( const std::string &key, bool on ) {
	{ std::lock_guard<std::mutex> g( mu_ ); auto it = peers_.find( key ); if( it == peers_.end() ) return; Peer &p = *it->second; if( p.sharing == on ) return; p.sharing = on; p.reass.Reset(); p.vFps = p.vKbps = -1; p.vw = p.vh = 0; p.vWinStart = Now(); p.vBytesWin = p.vFramesWin = 0; p.lastKfAsk = 0; }
	{ std::lock_guard<std::mutex> g( vmu_ ); for( auto it = vq_.begin(); it != vq_.end(); ) it = it->key == key ? vq_.erase( it ) : it + 1; vq_.push_back( { key, EncodedFrame(), true } ); } vcv_.notify_one();   // the decoder for this peer starts clean
}
void VoiceEngine::DecodeLoop() {
	std::map<std::string, std::unique_ptr<VideoDecoder>> decs; I420 yuv;
	while( true ) {
		VJob j; { std::unique_lock<std::mutex> l( vmu_ ); vcv_.wait( l, [this] { return vstop_ || !vq_.empty(); } ); if( vstop_ ) return; j = std::move( vq_.front() ); vq_.pop_front(); }
		if( j.reset ) { decs.erase( j.key ); continue; } auto &d = decs[j.key]; if( !d ) d = std::make_unique<VideoDecoder>(); auto t0 = std::chrono::steady_clock::now(); bool ok = d->Decode( j.f.data.data(), j.f.data.size(), yuv ) && yuv.w == j.f.w && yuv.h == j.f.h; /* a picture whose size disagrees with its own header was decoded against the wrong reference: not shown */ double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count(); bool askKey = false;
		DecodedFrame df; if( ok ) { df.w = yuv.w; df.h = yuv.h; df.bgra = std::make_shared<std::vector<uint8_t>>(); I420ToBgra( yuv, *df.bgra ); df.atMs = Now(); }
		{ std::lock_guard<std::mutex> g( mu_ ); auto it = peers_.find( j.key ); if( it == peers_.end() || !it->second->sharing ) continue; Peer &p = *it->second;   // the share ended while this frame was queued: show nothing
			if( ok ) { p.vw = yuv.w; p.vh = yuv.h; ++p.vFramesWin; p.vDecMs = p.vDecMs < 0 ? ms : p.vDecMs * 0.9 + ms * 0.1; int64_t now = Now(); if( now - p.vWinStart >= 1000 ) { double s = ( now - p.vWinStart ) / 1000.0; p.vFps = p.vFramesWin / s; p.vKbps = p.vBytesWin * 8 / 1000.0 / s; p.vFramesWin = 0; p.vBytesWin = 0; p.vWinStart = now; } }
			else { ++p.vDecErr; p.reass.Reset(); askKey = true; p.lastKfAsk = Now(); d->Reset(); } }
		if( ok && onVideoFrame ) onVideoFrame( j.key, df ); if( askKey && onKeyframeNeeded ) onKeyframeNeeded( j.key );
	}
}
PeerVideoStats VoiceEngine::VideoStats( const std::string &key ) {
	PeerVideoStats s; std::lock_guard<std::mutex> g( mu_ ); auto it = peers_.find( key ); if( it == peers_.end() ) return s; Peer &p = *it->second; auto &r = p.reass.Stats();
	s.known = true; s.fps = p.vFps; s.kbps = p.vKbps; s.w = p.vw; s.h = p.vh; s.framesComplete = r.framesComplete; s.framesDropped = r.framesDropped + r.staleDropped; s.decodeErrors = uint64_t( p.vDecErr ); s.bytes = p.vBytes; s.rejectedNotSharing = p.vNotSharing; s.decodeMs = p.vDecMs; return s;
}
bool VoiceEngine::PullPlayback( int16_t *out ) {
	std::vector<std::pair<std::string, bool>> changes; bool deaf = deafened_;
	{
		std::lock_guard<std::mutex> g( mu_ ); int16_t pcm[kFrameSamples]; std::vector<uint8_t> fr; int64_t now = Now();
		for( auto &kv : peers_ ) {
			Peer &p = *kv.second; JitterBuffer::Out o = p.jb.Pop( fr ); bool ok = false;
			if( o == JitterBuffer::Out::Frame ) ok = p.dec.Decode( fr.data(), fr.size(), pcm ); else if( o == JitterBuffer::Out::Lost ) ok = p.dec.Decode( nullptr, 0, pcm );
			float db = ok ? RmsDb( pcm, kFrameSamples ) : -120.f; p.level = db; bool sp = p.sd.Feed( db ); if( sp != p.speaking ) { p.speaking = sp; changes.push_back( { kv.first, sp } ); }
			if( ok && !deaf ) mixer_.Add( kv.first, pcm, kFrameSamples );   // deafened: the audio is decoded for state, then thrown away
			if( now - p.winStart >= 1000 ) { double s = ( now - p.winStart ) / 1000.0; p.sendKbps = ( p.bsent - p.sentWin ) * 8 / 1000.0 / s; p.recvKbps = ( p.brecv - p.recvWin ) * 8 / 1000.0 / s; p.sentWin = p.bsent; p.recvWin = p.brecv; p.winStart = now; }
		}
		if( deaf ) { std::memset( out, 0, sizeof( int16_t ) * kFrameSamples ); mixer_.Render( pcm, kFrameSamples ); } else mixer_.Render( out, kFrameSamples );
	}
	if( onSpeaking ) for( auto &c : changes ) onSpeaking( c.first, c.second );
	return !deaf;
}
PeerVoiceStats VoiceEngine::Stats( const std::string &key ) {
	PeerVoiceStats s; std::lock_guard<std::mutex> g( mu_ ); auto it = peers_.find( key ); if( it == peers_.end() ) return s; Peer &p = *it->second; const JitterStats &j = p.jb.Stats();
	s.known = true; s.packetsSent = p.sent; s.packetsReceived = p.recv; s.bytesSent = p.bsent; s.bytesReceived = p.brecv; s.rejected = p.rejected; s.lost = j.lost; s.concealed = j.concealed; s.speaking = p.speaking; s.levelDb = p.level; s.jitterDepthFrames = j.depthFrames;
	if( j.received > 0 ) { s.jitterMs = j.jitterMs; s.lossPercent = 100.0 * j.lost / double( j.received + j.lost ); } s.sendKbps = p.sendKbps; s.recvKbps = p.recvKbps; return s;   // rttMs stays -1: the voice path does not measure round-trip time
}
}

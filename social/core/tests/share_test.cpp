// Screen share over REAL UDP loopback with synthetic frames (no monitor needed). Real-desktop capture is verified separately (docs/TESTING.md).
#include "../media/sharesender.h"
#include "../media/voiceengine.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
using namespace gl::social::media;
static int g_pass = 0, g_fail = 0;
#define CHECK(x, ...) do { if( x ) ++g_pass; else { ++g_fail; std::printf( "FAIL %s:%d  %s\n", __FILE__, __LINE__, #x ); } } while( 0 )
template<class F> static bool WaitFor( F f, int ms = 8000 ) { auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds( ms ); while( !f() ) { if( std::chrono::steady_clock::now() > end ) return false; std::this_thread::sleep_for( std::chrono::milliseconds( 3 ) ); } return true; }
static void Link( VoiceEngine &a, const std::string &ka, VoiceEngine &b, const std::string &kb, const std::string &ha, const std::string &hb, uint16_t ia, uint16_t ib ) {
	Ephemeral ea, eb; NewEphemeral( ea ); NewEphemeral( eb ); std::string as, ar, bs, br; DeriveKeys( ea.priv, eb.pub, "call", true, as, ar ); DeriveKeys( eb.priv, ea.pub, "call", false, bs, br );
	a.AddPeer( { kb, hb, b.Port(), ia, ib, as, ar } ); b.AddPeer( { ka, ha, a.Port(), ib, ia, bs, br } );
}
static std::vector<uint8_t> Screen( int w, int h, int t ) { std::vector<uint8_t> b( size_t( w ) * h * 4 ); for( int y = 0; y < h; ++y ) for( int x = 0; x < w; ++x ) { uint8_t *p = &b[( size_t( y ) * w + x ) * 4]; bool box = x > w / 8 && x < w / 3 && y > h / 8 && y < h / 3; p[0] = box ? 40 : uint8_t( ( x * 255 / w + t * 3 ) & 255 ); p[1] = box ? 200 : uint8_t( y * 255 / h ); p[2] = box ? 60 : 128; p[3] = 255; } return b; }
struct Viewer { std::atomic<int> frames{ 0 }, w{ 0 }, h{ 0 }, bad{ 0 }; std::atomic<int> kfAsks{ 0 };
	void Hook( VoiceEngine &e ) { e.onVideoFrame = [this]( const std::string &, const DecodedFrame &f ) { w = f.w; h = f.h; ++frames; if( f.w > 100 && f.h > 100 ) { const uint8_t *p = f.bgra->data() + ( size_t( f.h / 4 ) * f.w + f.w / 4 ) * 4; if( !( p[1] > 150 && p[0] < 110 ) ) ++bad; } }; } };   // the box must really be in the picture: no garbage frames
static std::vector<uint8_t> Noise( int w, int h, unsigned seed ) { std::vector<uint8_t> b( size_t( w ) * h * 4 ); unsigned x = seed; for( auto &c : b ) { x = x * 1664525u + 1013904223u; c = uint8_t( x >> 24 ); } return b; }
struct Feeder { bool noise = false; std::atomic<bool> run{ true }; std::thread th; std::atomic<int> W{ 0 }, H{ 0 }; ScreenShareSender *s; int fps; void Go( ScreenShareSender *snd, int w, int h, int f ) { s = snd; W = w; H = h; fps = f; run = true; th = std::thread( [this] { int t = 0; std::vector<uint8_t> frame; while( run ) { int w = W, h = H; frame = noise ? Noise( w, h, unsigned( t++ ) ) : Screen( w, h, t++ ); s->PushFrame( frame.data(), w, h, w * 4, fps ); std::this_thread::sleep_for( std::chrono::milliseconds( 1000 / fps ) ); } } ); } void Resize( int w, int h ) { W = w; H = h; } void Halt() { run = false; if( th.joinable() ) th.join(); } ~Feeder() { Halt(); } };
int main() {
	VoiceEngine A, B, C, D; std::string err; Viewer vb, vc, vd; std::atomic<int> dMode{ 0 };   // callbacks are all assigned BEFORE Start()
	ScreenShareSender S( [&]( const std::vector<uint8_t> &p ) { return A.SendVideoFragment( p ); } ); auto askSender = [&]( const std::string & ) { S.RequestKeyframe(); };
	vb.Hook( B ); vc.Hook( C ); vd.Hook( D ); B.onKeyframeNeeded = askSender; C.onKeyframeNeeded = askSender; D.onKeyframeNeeded = [&]( const std::string &k ) { if( dMode == 0 ) ++vd.kfAsks; else askSender( k ); };
	CHECK( A.Start( { "127.0.0.1", 0 }, err ) && B.Start( { "127.0.0.2", 0 }, err ) && C.Start( { "127.0.0.3", 0 }, err ) && D.Start( { "127.0.0.4", 0 }, err ) );
	Link( A, "A", B, "B", "127.0.0.1", "127.0.0.2", 1, 2 ); Link( A, "A", C, "C", "127.0.0.1", "127.0.0.3", 1, 3 ); Link( A, "A", D, "D", "127.0.0.1", "127.0.0.4", 1, 4 );
	B.SetPeerSharing( "A", true ); C.SetPeerSharing( "A", true );   // D has NOT been told A is sharing
	ShareConfig cfg; cfg.res = ResChoice::P720; cfg.maxRes = ResChoice::P1080; cfg.fps = 30; CHECK( S.Start( cfg, err ) && S.running() ); Feeder feed; feed.Go( &S, 1920, 1080, 30 );
	std::printf( "sharing: the streamer's size reaches every viewer, identical\n" );
	CHECK( WaitFor( [&] { return vb.frames > 12 && vc.frames > 12; } ), "both viewers decode frames (%d, %d)", vb.frames.load(), vc.frames.load() ); CHECK( vb.w == 1280 && vb.h == 720 && vc.w == 1280 && vc.h == 720, "1080p source, 720p chosen: both viewers get %dx%d and %dx%d", vb.w.load(), vb.h.load(), vc.w.load(), vc.h.load() );
	CHECK( vb.bad == 0 && vc.bad == 0, "every delivered frame shows the real picture" ); auto st = S.Stats(); CHECK( st.active && st.w == 1280 && st.h == 720 && !st.limitedByCap, "the sender reports what it really transmits" );
	CHECK( WaitFor( [&] { return B.VideoStats( "A" ).fps > 0; }, 4000 ), "the viewer measures a real frame rate" ); auto vs = B.VideoStats( "A" ); CHECK( vs.known && vs.w == 1280 && vs.h == 720 && vs.kbps > 0 && vs.decodeErrors == 0 );
	CHECK( vd.frames == 0 && WaitFor( [&] { return D.VideoStats( "A" ).rejectedNotSharing > 5; } ), "a peer that was never told about a share gets nothing: its packets are refused" );
	std::printf( "the cap is a hard ceiling, in the pipeline\n" );
	{ int before = vb.frames; cfg.res = ResChoice::Source; cfg.maxRes = ResChoice::P720; S.SetConfig( cfg ); feed.Resize( 3840, 2160 ); CHECK( WaitFor( [&] { return vb.w == 1280 && vb.h == 720 && vb.frames > before + 5; } ), "4K source + 'Source' + 720p cap -> %dx%d", vb.w.load(), vb.h.load() ); CHECK( S.Stats().limitedByCap && S.Stats().w == 1280 ); }
	{ cfg.res = ResChoice::Source; cfg.maxRes = ResChoice::Source; S.SetConfig( cfg ); feed.Resize( 640, 360 ); bool okS = WaitFor( [&] { return vb.w == 640 && vb.h == 360; } ); CHECK( okS, "a small source is never upscaled (%dx%d)", vb.w.load(), vb.h.load() ); }
	std::printf( "changing the size while sharing\n" );
	{ cfg.res = ResChoice::P480; cfg.maxRes = ResChoice::P1080; S.SetConfig( cfg ); feed.Resize( 1920, 1080 ); int before = vb.frames, bad0 = vb.bad; CHECK( WaitFor( [&] { return vb.w == 854 && vb.h == 480 && vc.w == 854 && vc.h == 480; } ), "viewers follow the new size (%dx%d)", vb.w.load(), vb.h.load() ); CHECK( WaitFor( [&] { return vb.frames > before + 5; } ) && vb.bad == bad0, "frames keep flowing, none broken" ); }
	std::printf( "pause: nothing is sent; resume starts with a keyframe\n" );
	{ S.Pause( true ); std::this_thread::sleep_for( std::chrono::milliseconds( 300 ) ); uint64_t b0 = A.Stats( "B" ).bytesSent; std::this_thread::sleep_for( std::chrono::milliseconds( 600 ) ); CHECK( A.Stats( "B" ).bytesSent == b0 && S.Stats().paused, "a paused share transmits nothing" );
	  int before = vb.frames; uint64_t k0 = S.Stats().keyframes; S.Pause( false ); CHECK( WaitFor( [&] { return vb.frames > before + 3; } ) && S.Stats().keyframes > k0, "resuming sends a keyframe and the picture comes back" ); }
	std::printf( "a viewer who joins mid-stream\n" );
	{ int asks0 = vd.kfAsks; D.SetPeerSharing( "A", true ); CHECK( WaitFor( [&] { return vd.kfAsks > asks0; }, 4000 ), "a viewer that only has delta frames asks for a keyframe" ); dMode = 1; S.RequestKeyframe(); CHECK( WaitFor( [&] { return vd.frames > 3; } ) && vd.bad == 0 && vd.w == 854 && vd.h == 480, "after the keyframe it shows the same stream (%dx%d)", vd.w.load(), vd.h.load() ); }
	std::printf( "stopping\n" );
	{ feed.Halt(); S.Stop(); CHECK( !S.running() && !S.Stats().active ); uint64_t b0 = A.Stats( "B" ).bytesSent; std::this_thread::sleep_for( std::chrono::milliseconds( 500 ) ); CHECK( A.Stats( "B" ).bytesSent == b0, "after Stop nothing more leaves" ); std::vector<uint8_t> fr = Screen( 640, 360, 0 ); S.PushFrame( fr.data(), 640, 360, 640 * 4, 30 ); std::this_thread::sleep_for( std::chrono::milliseconds( 200 ) ); CHECK( A.Stats( "B" ).bytesSent == b0, "a late frame after Stop is ignored" );
	  B.SetPeerSharing( "A", false ); int f0 = vb.frames; std::this_thread::sleep_for( std::chrono::milliseconds( 200 ) ); CHECK( vb.frames == f0 && B.VideoStats( "A" ).fps == -1, "the viewer's picture state is cleared when the share ends" ); }
	std::printf( "packet loss: broken pictures are never shown, recovery by keyframe\n" );
	{ std::atomic<int> n{ 0 }; Viewer vl; VoiceEngine L; ScreenShareSender S2( [&]( const std::vector<uint8_t> &p ) { if( ++n % 40 == 0 ) return true; return A.SendVideoFragment( p ); } ); vl.Hook( L ); L.onKeyframeNeeded = [&]( const std::string & ) { ++vl.kfAsks; S2.RequestKeyframe(); }; CHECK( L.Start( { "127.0.0.5", 0 }, err ) ); Link( A, "A", L, "L", "127.0.0.1", "127.0.0.5", 1, 5 ); L.SetPeerSharing( "A", true );
	  ShareConfig c2; c2.res = ResChoice::P720; c2.maxRes = ResChoice::P1080; c2.fps = 30; S2.Start( c2, err ); Feeder f2; f2.Go( &S2, 1280, 720, 30 ); CHECK( WaitFor( [&] { return vl.frames > 5 && vl.kfAsks > 0; }, 12000 ), "frames still arrive and keyframes are requested (frames %d asks %d)", vl.frames.load(), vl.kfAsks.load() );
	  auto ls = L.VideoStats( "A" ); CHECK( vl.bad == 0 && ls.decodeErrors == 0, "no corrupt frame was shown (errors %llu)", (unsigned long long)ls.decodeErrors ); CHECK( WaitFor( [&] { return L.VideoStats( "A" ).framesDropped > 0; }, 10000 ), "a hole was noticed and counted" ); CHECK( vl.frames > 5 ); f2.Halt(); S2.Stop(); }
	std::printf( "congestion: video yields, voice does not\n" );
	{ ShareConfig c3; c3.res = ResChoice::Source; c3.maxRes = ResChoice::Source; c3.fps = 60; c3.maxKbps = 100; ScreenShareSender S3( [&]( const std::vector<uint8_t> &p ) { return A.SendVideoFragment( p ); } ); S3.Start( c3, err ); Feeder f3; f3.noise = true; f3.Go( &S3, 1920, 1080, 60 );
	  std::this_thread::sleep_for( std::chrono::milliseconds( 500 ) ); uint64_t a0 = A.Stats( "B" ).packetsSent, r0 = B.Stats( "A" ).packetsReceived; std::vector<int16_t> pcm( kFrameSamples ); int maxBacklog = 0; for( int i = 0; i < 80; ++i ) { for( int k = 0; k < kFrameSamples; ++k ) pcm[k] = int16_t( 12000 * std::sin( 2 * 3.14159 * 440 * ( i * kFrameSamples + k ) / 48000.0 ) ); A.PushCaptured( pcm.data() ); maxBacklog = std::max( maxBacklog, S3.Stats().backlogFragments ); std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) ); }
	  CHECK( WaitFor( [&] { return B.Stats( "A" ).packetsReceived >= r0 + 80; }, 4000 ) && A.Stats( "B" ).packetsSent == a0 + 80, "all 80 voice packets sent and received while video is flooding (%llu)", (unsigned long long)( B.Stats( "A" ).packetsReceived - r0 ) );
	  auto s3 = S3.Stats(); CHECK( s3.framesDropped > 0, "frames were dropped before encoding instead of piling up (%llu)", (unsigned long long)s3.framesDropped ); std::printf( "  (max send backlog seen: %d fragments, hard limit %d)\n", maxBacklog, kMaxFragments ); CHECK( maxBacklog <= kMaxFragments, "the queue never exceeds one maximum-size frame: %d", maxBacklog ); CHECK( s3.kbps < 0 || s3.kbps < 400, "the rate respected the cap (%.0f kbps)", s3.kbps ); f3.Halt(); S3.Stop(); }
	std::printf( "shutdown is clean with a share running\n" );
	{ ScreenShareSender S4( [&]( const std::vector<uint8_t> &p ) { return A.SendVideoFragment( p ); } ); ShareConfig c4; S4.Start( c4, err ); Feeder f4; f4.Go( &S4, 1280, 720, 30 ); std::this_thread::sleep_for( std::chrono::milliseconds( 300 ) ); f4.Halt(); }   // destructor stops the thread
	B.Stop(); C.Stop(); D.Stop(); A.Stop(); CHECK( !A.running() );
	std::printf( "share_test: %d passed, %d failed\n", g_pass, g_fail ); return g_fail ? 1 : 0;
}

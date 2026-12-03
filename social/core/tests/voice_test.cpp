// VoiceEngine on REAL UDP loopback sockets with synthetic audio (no microphone or speaker needed). Real-device verification is separate (docs/TESTING.md).
#include "../media/voiceengine.h"
#include <arpa/inet.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <netinet/in.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
using namespace gl::social::media;
static int g_pass = 0, g_fail = 0;
#define CHECK(x, ...) do { if( x ) ++g_pass; else { ++g_fail; std::printf( "FAIL %s:%d  %s\n", __FILE__, __LINE__, #x ); } } while( 0 )
template<class F> static bool WaitFor( F f, int ms = 3000 ) { auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds( ms ); while( !f() ) { if( std::chrono::steady_clock::now() > end ) return false; std::this_thread::sleep_for( std::chrono::milliseconds( 2 ) ); } return true; }
struct Tone { int ph = 0; void Fill( int16_t *p, double amp = 0.4 ) { for( int i = 0; i < kFrameSamples; ++i, ++ph ) p[i] = int16_t( amp * 32767 * std::sin( 2 * M_PI * 440.0 * ph / kSampleRate ) ); } };
static void Link( VoiceEngine &a, const std::string &ka, VoiceEngine &b, const std::string &kb, const std::string &ha, const std::string &hb, std::string *sendKeyAtoB = nullptr ) {
	Ephemeral ea, eb; NewEphemeral( ea ); NewEphemeral( eb ); std::string as, ar, bs, br; DeriveKeys( ea.priv, eb.pub, "call", true, as, ar ); DeriveKeys( eb.priv, ea.pub, "call", false, bs, br );
	a.AddPeer( { kb, hb, b.Port(), 11, 22, as, ar } ); b.AddPeer( { ka, ha, a.Port(), 22, 11, bs, br } ); if( sendKeyAtoB ) *sendKeyAtoB = as;
}
static double Energy( VoiceEngine &e, int frames, bool *anyPlayback = nullptr ) { double s = 0; int16_t o[kFrameSamples]; for( int f = 0; f < frames; ++f ) { bool r = e.PullPlayback( o ); if( anyPlayback ) *anyPlayback = *anyPlayback || r; for( int i = 0; i < kFrameSamples; ++i ) s += double( o[i] ) * o[i]; } return s; }
int main() {
	{   // refuses to listen on a wildcard or a non-IPv4 address
		VoiceEngine e; std::string err; CHECK( !e.Start( { "0.0.0.0", 0 }, err ) && !err.empty() ); CHECK( !e.Start( { "", 0 }, err ) ); CHECK( !e.Start( { "::1", 0 }, err ) ); CHECK( !e.Start( { "not-an-ip", 0 }, err ) ); CHECK( !e.running() );
	}
	VoiceEngine A, B; std::string err; std::vector<std::pair<std::string, bool>> spk; std::mutex sm; B.onSpeaking = [&]( const std::string &k, bool s ) { std::lock_guard<std::mutex> g( sm ); spk.push_back( { k, s } ); };   /* callbacks before Start() */
	CHECK( A.Start( { "127.0.0.1", 0 }, err ) && B.Start( { "127.0.0.2", 0 }, err ) ); CHECK( A.Port() > 0 && B.Port() > 0 );
	std::string aSend; Link( A, "A", B, "B", "127.0.0.1", "127.0.0.2", &aSend ); Tone tone; int16_t fr[kFrameSamples];
	// voice flows A -> B
	for( int i = 0; i < 40; ++i ) { tone.Fill( fr ); A.PushCaptured( fr ); }
	CHECK( WaitFor( [&] { return B.Stats( "A" ).packetsReceived >= 40; } ), "40 packets arrived over real UDP" ); CHECK( A.Stats( "B" ).packetsSent == 40 && B.Stats( "A" ).rejected == 0 );
	double e1 = Energy( B, 30 ); CHECK( e1 > 1e11, "the decoded tone reaches the speaker mix" ); { std::lock_guard<std::mutex> g( sm ); bool sawSpeak = false; for( auto &c : spk ) if( c.first == "A" && c.second ) sawSpeak = true; CHECK( sawSpeak, "remote speaking comes from real decoded audio level" ); }
	CHECK( A.LocalSpeaking() && A.InputLevelDb() > -20 );
	// per-peer gain is local and bounded
	for( int i = 0; i < 40; ++i ) { tone.Fill( fr ); A.PushCaptured( fr ); } WaitFor( [&] { return B.Stats( "A" ).packetsReceived >= 80; } ); B.SetPeerGain( "A", 0.0f ); double eMute = Energy( B, 20 ); CHECK( eMute < 1.0, "gain 0 silences that peer only" );
	for( int i = 0; i < 40; ++i ) { tone.Fill( fr ); A.PushCaptured( fr ); } WaitFor( [&] { return B.Stats( "A" ).packetsReceived >= 120; } ); B.SetPeerGain( "A", 1.0f ); double e100 = Energy( B, 20 );
	for( int i = 0; i < 40; ++i ) { tone.Fill( fr ); A.PushCaptured( fr ); } WaitFor( [&] { return B.Stats( "A" ).packetsReceived >= 160; } ); B.SetPeerGain( "A", 0.5f ); double e50 = Energy( B, 20 ); CHECK( e100 > 0 && e50 > 0 && e50 < e100 * 0.5 && e50 > e100 * 0.1, "50 % gain plays quieter than 100 %" ); B.SetPeerGain( "A", 9 ); CHECK( B.PeerGain( "A" ) == kMaxGain );
	B.SetPeerGain( "A", 1.0f ); CHECK( A.PeerGain( "B" ) == 1.0f, "the listener's gain never changes the sender" );
	// mute: nothing is sent, not just a flag
	uint64_t sentBefore = A.Stats( "B" ).packetsSent; A.SetMuted( true ); for( int i = 0; i < 25; ++i ) { tone.Fill( fr ); A.PushCaptured( fr ); } CHECK( A.Stats( "B" ).packetsSent == sentBefore, "muted microphone sends no packets" ); CHECK( A.InputLevelDb() > -30 && !A.LocalSpeaking(), "the meter still shows input while muted, but you are not 'speaking'" ); A.SetMuted( false );
	// deafen: remote audio never reaches the speaker
	for( int i = 0; i < 30; ++i ) { tone.Fill( fr ); A.PushCaptured( fr ); } WaitFor( [&] { return B.Stats( "A" ).packetsReceived >= 190; } ); B.SetDeafened( true ); bool any = false; double ed = Energy( B, 25, &any ); CHECK( ed == 0 && !any, "deafened: silence, packets discarded locally" ); B.SetDeafened( false );
	// hostile datagrams: replay, wrong key, garbage, oversize, truncated
	int rs = socket( AF_INET, SOCK_DGRAM, 0 ); sockaddr_in to{}; to.sin_family = AF_INET; inet_pton( AF_INET, "127.0.0.2", &to.sin_addr ); to.sin_port = htons( (uint16_t)B.Port() );
	Sealer good; good.Init( aSend, 11 ); std::vector<uint8_t> opus; { VoiceEncoder enc; tone.Fill( fr ); enc.Encode( fr, opus ); }
	// our test sealer must start past what A already sent: bump its sequence
	std::string d; for( int i = 0; i < 500; ++i ) good.Seal( MediaKind::Audio, 1, opus.data(), opus.size(), d ); uint64_t recv0 = B.Stats( "A" ).packetsReceived, rej0 = B.Stats( "A" ).rejected;
	good.Seal( MediaKind::Audio, 1, opus.data(), opus.size(), d ); sendto( rs, d.data(), d.size(), 0, (sockaddr *)&to, sizeof to ); WaitFor( [&] { return B.Stats( "A" ).packetsReceived > recv0; } ); CHECK( B.Stats( "A" ).packetsReceived == recv0 + 1, "a genuine packet is accepted" );
	sendto( rs, d.data(), d.size(), 0, (sockaddr *)&to, sizeof to ); sendto( rs, d.data(), d.size(), 0, (sockaddr *)&to, sizeof to ); WaitFor( [&] { return B.Stats( "A" ).rejected >= rej0 + 2; } ); CHECK( B.Stats( "A" ).rejected >= rej0 + 2 && B.Stats( "A" ).packetsReceived == recv0 + 1, "replays are dropped" );
	Sealer wrong; wrong.Init( std::string( 32, 'k' ), 11 ); std::string w; wrong.Seal( MediaKind::Audio, 1, opus.data(), opus.size(), w ); sendto( rs, w.data(), w.size(), 0, (sockaddr *)&to, sizeof to );
	std::string junk( 100, 'x' ), tiny( 3, 'y' ), big( 1900, 'z' ); sendto( rs, junk.data(), junk.size(), 0, (sockaddr *)&to, sizeof to ); sendto( rs, tiny.data(), tiny.size(), 0, (sockaddr *)&to, sizeof to ); sendto( rs, big.data(), big.size(), 0, (sockaddr *)&to, sizeof to );
	std::string trunc = d.substr( 0, 20 ); sendto( rs, trunc.data(), trunc.size(), 0, (sockaddr *)&to, sizeof to ); close( rs ); std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) ); CHECK( B.Stats( "A" ).packetsReceived == recv0 + 1, "wrong key, garbage, tiny, oversize and truncated datagrams are rejected" ); Energy( B, 5 );
	// stats are real or N/A, never fake zeros
	PeerVoiceStats st = B.Stats( "A" ); CHECK( st.known && st.jitterMs >= 0 && st.rttMs == -1, "round-trip time is N/A on the voice path" ); CHECK( !B.Stats( "nobody" ).known && B.Stats( "nobody" ).jitterMs == -1 && B.Stats( "nobody" ).lossPercent == -1 );
	// reset after a reconnect: no stale audio
	B.ResetPeer( "A" ); CHECK( Energy( B, 5 ) < 1.0, "nothing buffered survives a reset" );
	// bad peers are refused
	CHECK( B.PeerCount() == 1 ); B.AddPeer( { "X", "not-an-ip", 5000, 1, 2, std::string( 32, 'a' ), std::string( 32, 'b' ) } ); B.AddPeer( { "Y", "127.0.0.1", 0, 1, 2, std::string( 32, 'a' ), std::string( 32, 'b' ) } ); B.AddPeer( { "Z", "127.0.0.1", 5000, 1, 2, "short", "short" } ); CHECK( B.PeerCount() == 1 );
	// leaving: sockets closed, threads joined, nothing left
	int portB = B.Port(); B.Stop(); CHECK( !B.running() && B.PeerCount() == 0 && B.Port() == 0 ); { VoiceEngine again; CHECK( again.Start( { "127.0.0.2", portB }, err ), "the port was released" ); }
	for( int i = 0; i < 5; ++i ) { tone.Fill( fr ); A.PushCaptured( fr ); } A.Stop(); A.Stop(); CHECK( !A.running() ); A.PushCaptured( fr ); Energy( A, 1 );   // safe after stop
	std::printf( "voice_test: %d passed, %d failed\n", g_pass, g_fail ); return g_fail ? 1 : 0;
}

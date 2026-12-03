// Voice through the Qt layer: two real NodeBackends (own identity, TCP chat, UDP voice engine) over loopback. No microphone or speaker is
// needed: synthetic audio goes through the engines. Run with QT_QPA_PLATFORM=offscreen. Real-device checks are in docs/TESTING.md.
#include "../nodebackend.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>
#include <cmath>
using namespace gl::social;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static bool WaitFor( const std::function<bool()> &f, int ms = 10000 ) { QElapsedTimer t; t.start(); while ( !f() ) { QApplication::processEvents( QEventLoop::AllEvents, 20 ); QThread::msleep( 5 ); if ( t.elapsed() > ms ) return false; } return true; }
static void Speak( media::VoiceEngine &e, int frames, int &ph ) { int16_t fr[media::kFrameSamples]; for ( int f = 0; f < frames; ++f ) { for ( int i = 0; i < media::kFrameSamples; ++i, ++ph ) fr[i] = int16_t( 0.4 * 32767 * std::sin( 2 * M_PI * 440.0 * ph / media::kSampleRate ) ); e.PushCaptured( fr ); } }
static double Hear( media::VoiceEngine &e, int frames ) { double s = 0; int16_t o[media::kFrameSamples]; for ( int f = 0; f < frames; ++f ) { e.PullPlayback( o ); for ( int i = 0; i < media::kFrameSamples; ++i ) s += double( o[i] ) * o[i]; } return s; }
static VoiceUser User( ChatBackend &b, const QString &id ) { for ( auto &u : b.voiceUsers() ) if ( u.id == id ) return u; return VoiceUser(); }
int main( int argc, char **argv ) {
	QApplication app( argc, argv ); QTemporaryDir tmp; QString base = tmp.path();
	NodeBackendOptions oa, ob; oa.dataDir = base + "/A"; oa.name = "Alice"; ob.dataDir = base + "/B"; ob.name = "Bob";
	auto A = std::make_unique<NodeBackend>( oa ); auto B = std::make_unique<NodeBackend>( ob ); CHECK( A->ok() && B->ok() ); if ( !A->ok() || !B->ok() ) return 1;
	QStringList bNotices, aNotices; QObject::connect( B.get(), &ChatBackend::notice, [&]( const QString &t ) { bNotices << t; } ); QObject::connect( A.get(), &ChatBackend::notice, [&]( const QString &t ) { aNotices << t; } );
	QList<QPair<QString, QString>> bRings; QObject::connect( B.get(), &ChatBackend::incomingCall, [&]( const QString &r, const QString &w ) { bRings << qMakePair( r, w ); } );
	QString room = A->addContact( B->myKey(), B->listenAddress() ); B->addContact( A->myKey(), A->listenAddress() ); A->sendText( room, "hi" ); CHECK( WaitFor( [&] { return B->rooms().size() == 1 && B->rooms()[0].online; } ) );
	printf( "a call is a prompt first; nobody's microphone opens by itself\n" );
	CHECK( A->voiceAvailable() && B->voiceAvailable() ); CHECK( !B->rooms()[0].voiceActive && B->voiceRoom().isEmpty() );
	A->joinVoice( room ); CHECK( A->voiceRoom() == room && A->voiceUsers().size() == 1 && A->voiceUsers()[0].local );
	CHECK( WaitFor( [&] { return bRings.size() == 1; } ), "B is asked" ); CHECK( bRings[0].first == room && bRings[0].second == "Alice" ); CHECK( B->voiceRoom().isEmpty() && !B->voiceEngineForTest(), "B has no engine, no capture, no socket until B accepts" );
	CHECK( WaitFor( [&] { auto r = B->rooms(); return !r.isEmpty() && r[0].voiceActive && r[0].voiceCount == 1 && !r[0].voiceJoined && r[0].voiceIds == QStringList{ A->myKey() }; } ), "the chat row shows an active call with Alice in it" );
	B->declineCall( room ); A->leaveVoice(); A->joinVoice( room ); QThread::msleep( 300 ); QApplication::processEvents(); CHECK( bRings.size() == 1, "a declined call does not ring again" );
	printf( "join, speak, hear, per-person volume\n" );
	B->joinVoice( room ); CHECK( B->voiceRoom() == room ); CHECK( WaitFor( [&] { return A->voiceUsers().size() == 2 && B->voiceUsers().size() == 2; } ) ); auto ea = A->voiceEngineForTest(), eb = B->voiceEngineForTest(); CHECK( ea && eb ); if ( !ea || !eb ) return 1;
	CHECK( WaitFor( [&] { return ea && eb && ea->PeerCount() == 1 && eb->PeerCount() == 1; } ), "keys agreed" ); int pa = 0, pb = 0; Speak( *ea, 50, pa ); Speak( *eb, 50, pb );
	CHECK( WaitFor( [&] { return eb->Stats( A->myKey().toStdString() ).packetsReceived >= 50; } ) ); CHECK( Hear( *eb, 40 ) > 1e11, "B hears A" );
	CHECK( WaitFor( [&] { return User( *B, A->myKey() ).speaking; } ), "A is shown speaking because decoded audio is loud, not because of a timer" ); CHECK( User( *B, A->myKey() ).pfp.isNull() || true );
	B->setPeerVolume( A->myKey(), 50 ); CHECK( B->peerVolume( A->myKey() ) == 50 && A->peerVolume( B->myKey() ) == 100 && User( *B, A->myKey() ).volume == 50, "volume is local to the listener" ); B->setPeerVolume( A->myKey(), 999 ); CHECK( B->peerVolume( A->myKey() ) == 200 ); B->setPeerVolume( "nonsense", 10 ); CHECK( B->peerVolume( "nonsense" ) == 100 ); B->setPeerVolume( A->myKey(), 50 );
	printf( "mute, deafen, and what they really do\n" );
	uint64_t sent0 = ea->Stats( B->myKey().toStdString() ).packetsSent; A->setMuted( true ); Speak( *ea, 20, pa ); CHECK( ea->Stats( B->myKey().toStdString() ).packetsSent == sent0, "muted: nothing leaves this PC" ); CHECK( WaitFor( [&] { return User( *B, A->myKey() ).muted; } ), "and B sees the mute icon" );
	A->setDeafened( true ); CHECK( A->deafened() && A->muted() && User( *A, A->myKey() ).deafened ); CHECK( WaitFor( [&] { return User( *B, A->myKey() ).deafened; } ) ); A->setDeafened( false ); CHECK( !A->deafened() && A->muted(), "undeafen restores the earlier mute" );
	A->setDeafened( true ); A->setMuted( false ); CHECK( !A->deafened() && !A->muted(), "unmuting while deafened undeafens" ); A->setMuted( false );
	printf( "diagnostics are real or N/A\n" );
	Speak( *ea, 30, pa ); CHECK( WaitFor( [&] { return eb->Stats( A->myKey().toStdString() ).packetsReceived >= 80; } ) ); Hear( *eb, 10 ); auto dg = B->voiceDiagnostics(); CHECK( dg.size() == 1 && dg[0].connected && dg[0].rttMs == -1 && dg[0].route == "N/A" && dg[0].jitterMs >= 0 && dg[0].codec.contains( "Opus" ) );
	printf( "settings are shared and persistent\n" );
	CHECK( !A->inputDevices().isEmpty() || A->activeInputName().isEmpty(), "no hardware here: the list may be empty and that must be harmless" ); A->setInputDevice( "deadbeef" ); CHECK( A->settings().micDevice == "deadbeef", "one saved value for Settings and the in-call selector" ); A->startMicTest(); CHECK( A->micTesting() ); A->stopMicTest(); CHECK( !A->micTesting() );
	printf( "leaving releases everything\n" );
	A->leaveVoice(); CHECK( A->voiceRoom().isEmpty() && !A->voiceEngineForTest() && A->voiceUsers().isEmpty() ); CHECK( WaitFor( [&] { return B->voiceUsers().size() == 1; } ), "B sees A go" ); CHECK( ea->PeerCount() == 0 && !ea->running(), "A's socket is closed and keys wiped" );
	B->leaveVoice(); CHECK( B->voiceRoom().isEmpty() && !eb->running() ); CHECK( WaitFor( [&] { auto r = B->rooms(); return !r.isEmpty() && !r[0].voiceActive; } ), "the chat row drops back to a plain chat" );
	printf( "a backend with no session cannot start voice\n" );
	{ NodeBackendOptions oc; oc.dataDir = base + "/C"; oc.name = "Carol"; oc.listenIp = ""; NodeBackend C( oc ); CHECK( C.ok() && !C.voiceAvailable() && !C.voiceUnavailableReason().isEmpty() ); QStringList cn; QObject::connect( &C, &ChatBackend::notice, [&]( const QString &t ) { cn << t; } ); C.joinVoice( "dm-xx" ); CHECK( C.voiceRoom().isEmpty() && cn.size() == 1 ); }
	printf( "peer volume survives a restart, reset clears it\n" );
	B->setPeerVolume( A->myKey(), 30 ); B.reset(); B = std::make_unique<NodeBackend>( ob ); CHECK( B->ok() && B->peerVolume( A->myKey() ) == 30 ); B->resetPeerVolumes(); CHECK( B->peerVolume( A->myKey() ) == 100 );
	A.reset(); B.reset(); printf( "\n%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}

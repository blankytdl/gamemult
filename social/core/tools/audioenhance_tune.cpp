// Offline replay and tuning of the microphone enhancement on a real recording (WIP13). Qt-free, no audio device.
//   audioenhance_tune --list
//   audioenhance_tune call.glad [--ns] [--aec] [--agc] [--lowcpu] [--out processed.wav] [--ref-out far.wav] [--mic-out mic.wav] [--check] [name=value ...]
// call.glad comes from the chat with  GL_AUDIO_DUMP=<folder>  set (see AudioWorker::dumpFrame): reference, raw microphone and processed frames in the order the worker handled them.
// The tool replays the reference and raw microphone frames through AudioEnhancer with the stages and tunables you give, writes the result as a 48 kHz mono WAV you can listen to next to
// the unprocessed one, and prints one line per second: input / output level, AGC gain, noise floor, and a rough echo reduction while the far end talks.
//   --check   also compare with the processed frames the app recorded (same stages and defaults must give identical samples: a regression check for the DSP code)
// Written without being run or listened to.
#include "../media/audioenhance.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
using namespace gl::social::media;
static const int F = AudioEnhancer::kFrame;
struct Knob { const char *name; float EnhanceTuning::*f; int EnhanceTuning::*i; };
static const Knob kKnobs[] = {
	{ "floorFall", &EnhanceTuning::floorFall, nullptr }, { "floorCreep", &EnhanceTuning::floorCreep, nullptr }, { "floorSpeech", &EnhanceTuning::floorSpeech, nullptr },
	{ "nsHighpass", &EnhanceTuning::nsHighpass, nullptr }, { "nsThreshold", &EnhanceTuning::nsThreshold, nullptr }, { "nsMinGain", &EnhanceTuning::nsMinGain, nullptr }, { "nsHoldBlocks", nullptr, &EnhanceTuning::nsHoldBlocks },
	{ "nsAttack", &EnhanceTuning::nsAttack, nullptr }, { "nsRelease", &EnhanceTuning::nsRelease, nullptr },
	{ "agcTarget", &EnhanceTuning::agcTarget, nullptr }, { "agcMaxGain", &EnhanceTuning::agcMaxGain, nullptr }, { "agcMinGain", &EnhanceTuning::agcMinGain, nullptr }, { "agcUp", &EnhanceTuning::agcUp, nullptr }, { "agcDown", &EnhanceTuning::agcDown, nullptr },
	{ "agcSpeechMin", &EnhanceTuning::agcSpeechMin, nullptr }, { "limiterKnee", &EnhanceTuning::limiterKnee, nullptr },
	{ "aecStep", &EnhanceTuning::aecStep, nullptr }, { "aecFarActive", &EnhanceTuning::aecFarActive, nullptr }, { "aecGeigel", &EnhanceTuning::aecGeigel, nullptr }, { "aecResidualGain", &EnhanceTuning::aecResidualGain, nullptr }, { "aecWeakErleDb", &EnhanceTuning::aecWeakErleDb, nullptr },
};
static double Db( double lin ) { return lin < 1e-9 ? -120.0 : 20.0 * std::log10( lin ); }
static double RmsFs( const int16_t *p, int n ) { double s = 0; for ( int i = 0; i < n; ++i ) s += (double)p[i] * p[i]; return std::sqrt( s / n ) / 32768.0; }
struct Wav { FILE *f = nullptr; unsigned n = 0;
	bool Open( const char *path ) { f = std::fopen( path, "wb" ); if ( !f ) return false; unsigned char h[44] = { 'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,1,0,0x80,0xBB,0,0,0x00,0x77,0x01,0x00,2,0,16,0,'d','a','t','a',0,0,0,0 }; std::fwrite( h, 1, 44, f ); return true; }
	void Write( const int16_t *p, int n ) { if ( f ) { std::fwrite( p, 2, (size_t)n, f ); n_ += (unsigned)n; } }
	void Close() { if ( !f ) return; unsigned d = n_ * 2, r = d + 36; std::fseek( f, 4, SEEK_SET ); std::fwrite( &r, 4, 1, f ); std::fseek( f, 40, SEEK_SET ); std::fwrite( &d, 4, 1, f ); std::fclose( f ); f = nullptr; }
	unsigned n_ = 0; };
int main( int argc, char **argv ) {
	EnhanceConfig cfg; EnhanceTuning tune; const char *in = nullptr, *outPath = nullptr, *refOut = nullptr, *micOut = nullptr; bool check = false;
	for ( int a = 1; a < argc; ++a ) {
		std::string s = argv[a];
		if ( s == "--list" ) { for ( auto &k : kKnobs ) { if ( k.f ) std::printf( "%-16s %g\n", k.name, (double)( tune.*k.f ) ); else std::printf( "%-16s %d\n", k.name, tune.*k.i ); } return 0; }
		else if ( s == "--ns" ) cfg.noiseSuppression = true; else if ( s == "--aec" ) cfg.echoCancel = true; else if ( s == "--agc" ) cfg.agc = true; else if ( s == "--lowcpu" ) cfg.lowCpu = true; else if ( s == "--check" ) check = true;
		else if ( s == "--out" && a + 1 < argc ) outPath = argv[++a]; else if ( s == "--ref-out" && a + 1 < argc ) refOut = argv[++a]; else if ( s == "--mic-out" && a + 1 < argc ) micOut = argv[++a];
		else if ( s.find( '=' ) != std::string::npos ) { std::string k = s.substr( 0, s.find( '=' ) ), v = s.substr( s.find( '=' ) + 1 ); bool hit = false; for ( auto &kn : kKnobs ) if ( k == kn.name ) { if ( kn.f ) tune.*kn.f = (float)std::atof( v.c_str() ); else tune.*kn.i = std::atoi( v.c_str() ); hit = true; } if ( !hit ) { std::fprintf( stderr, "unknown tunable %s (try --list)\n", k.c_str() ); return 2; } }
		else if ( s[0] != '-' && !in ) in = argv[a]; else { std::fprintf( stderr, "unknown argument %s\n", s.c_str() ); return 2; }
	}
	if ( !in ) { std::fprintf( stderr, "usage: audioenhance_tune call.glad [--ns] [--aec] [--agc] [--lowcpu] [--out p.wav] [--ref-out f.wav] [--mic-out m.wav] [--check] [name=value ...]\n       audioenhance_tune --list\n" ); return 2; }
	FILE *fi = std::fopen( in, "rb" ); if ( !fi ) { std::perror( in ); return 1; } char magic[6]; if ( std::fread( magic, 1, 6, fi ) != 6 || std::memcmp( magic, "GLAD1\n", 6 ) != 0 ) { std::fprintf( stderr, "%s is not a GLAD1 capture\n", in ); return 1; }
	AudioEnhancer e; e.SetTuning( tune ); e.Configure( cfg ); Wav wo, wr, wm; if ( outPath && !wo.Open( outPath ) ) { std::perror( outPath ); return 1; } if ( refOut ) wr.Open( refOut ); if ( micOut ) wm.Open( micOut );
	std::vector<int16_t> frame( F ), mic( F ), ref( F ), rec( F ); bool haveRef = false; unsigned frames = 0, sec = 0, nIn = 0; double eIn = 0, eOut = 0, eFarIn = 0, eFarOut = 0; unsigned farFrames = 0, mismatch = 0, compared = 0;
	std::printf( "stages:%s%s%s%s\n", cfg.noiseSuppression ? " ns" : "", cfg.echoActive() ? " aec" : "", cfg.agc ? " agc" : "", cfg.lowCpu ? " lowcpu" : "" ); std::printf( "sec   in dBFS  out dBFS  agc dB  floor dBFS  echo reduction dB (far end talking)\n" );
	unsigned char type;
	while ( std::fread( &type, 1, 1, fi ) == 1 && std::fread( frame.data(), 2, (size_t)F, fi ) == (size_t)F ) {
		if ( type == 1 ) { e.FeedReference( frame.data() ); ref = frame; haveRef = true; wr.Write( frame.data(), F ); }
		else if ( type == 2 ) {
			mic = frame; wm.Write( mic.data(), F ); std::vector<int16_t> out = mic; e.Process( out.data() ); wo.Write( out.data(), F ); rec = out; ++frames; ++nIn;
			double ri = RmsFs( mic.data(), F ), ro = RmsFs( out.data(), F ); eIn += ri * ri; eOut += ro * ro; if ( haveRef && RmsFs( ref.data(), F ) > 0.003 ) { eFarIn += ri * ri; eFarOut += ro * ro; ++farFrames; }
			if ( frames % 50 == 0 ) { ++sec; std::printf( "%3u  %8.1f %8.1f %7.1f %10.1f  %s\n", sec, Db( std::sqrt( eIn / nIn ) ), Db( std::sqrt( eOut / nIn ) ), (double)e.AgcGainDb(), (double)e.NoiseFloorDb(), farFrames ? ( std::to_string( (int)std::lround( 10.0 * std::log10( ( eFarIn + 1e-12 ) / ( eFarOut + 1e-12 ) ) ) ) + ( e.echoConverging() ? " (converging)" : "" ) ).c_str() : "-" ); eIn = eOut = eFarIn = eFarOut = 0; nIn = 0; farFrames = 0; }
		} else if ( type == 3 && check ) { ++compared; if ( std::memcmp( frame.data(), rec.data(), sizeof( int16_t ) * (size_t)F ) != 0 ) ++mismatch; }   // type 3 always follows its type 2
	}
	std::fclose( fi ); wo.Close(); wr.Close(); wm.Close();
	if ( check ) { std::printf( "check: %u of %u processed frames differ from what the app recorded%s\n", mismatch, compared, mismatch ? "  (different stages or tunables than the call used, or the DSP code changed)" : "  (identical)" ); return mismatch ? 3 : 0; }
	return 0;
}

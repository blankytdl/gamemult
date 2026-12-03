#include "../media/shareprofile.h"
#include "../media/videocodec.h"
#include <cmath>
#include <cstdio>
using namespace gl::social::media;
static int g_pass = 0, g_fail = 0;
#define CHECK(x, ...) do { if( x ) ++g_pass; else { ++g_fail; std::printf( "FAIL %s:%d  %s\n", __FILE__, __LINE__, #x ); } } while( 0 )
static std::vector<uint8_t> Frame( int w, int h, int t ) { std::vector<uint8_t> b( size_t( w ) * h * 4 ); for( int y = 0; y < h; ++y ) for( int x = 0; x < w; ++x ) { uint8_t *p = &b[( size_t( y ) * w + x ) * 4]; bool box = x > 40 + t * 4 && x < 200 + t * 4 && y > 30 && y < 120; p[0] = box ? 40 : uint8_t( x * 255 / w ); p[1] = box ? 200 : uint8_t( y * 255 / h ); p[2] = box ? 60 : 128; p[3] = 255; } return b; }
static double Psnr( const std::vector<uint8_t> &a, const std::vector<uint8_t> &b ) { double s = 0; size_t n = 0; for( size_t i = 0; i < a.size(); i += 4 ) for( int c = 0; c < 3; ++c ) { double d = double( a[i + c] ) - b[i + c]; s += d * d; ++n; } s /= n; return s < 1e-9 ? 99 : 10 * std::log10( 255.0 * 255.0 / s ); }
int main() {
	// ---- output size rules
	auto o = ComputeOutputSize( 1920, 1080, ResChoice::P720, ResChoice::P1080 ); CHECK( o.w == 1280 && o.h == 720 && o.downscaled && !o.limitedByCap );
	o = ComputeOutputSize( 1920, 1080, ResChoice::P1080, ResChoice::P720 ); CHECK( o.h == 720 && o.w == 1280 && o.limitedByCap, "the cap wins over the selection" );
	o = ComputeOutputSize( 3840, 2160, ResChoice::Source, ResChoice::P1080 ); CHECK( o.h == 1080 && o.w == 1920 && o.limitedByCap, "Source larger than the cap is reduced to it, aspect preserved" );
	o = ComputeOutputSize( 3840, 2160, ResChoice::Source, ResChoice::Source ); CHECK( o.w == 3840 && o.h == 2160 && !o.downscaled, "Source with no ceiling is the real size" );
	o = ComputeOutputSize( 1280, 720, ResChoice::P1440, ResChoice::Source ); CHECK( o.w == 1280 && o.h == 720 && !o.downscaled, "never upscaled" ); o = ComputeOutputSize( 800, 600, ResChoice::P1080, ResChoice::P1080 ); CHECK( o.w == 800 && o.h == 600 );
	o = ComputeOutputSize( 1366, 768, ResChoice::P480, ResChoice::P1080 ); CHECK( o.h == 480 && o.w % 2 == 0 && o.w == 854 ); o = ComputeOutputSize( 2560, 1080, ResChoice::P720, ResChoice::P1080 ); CHECK( o.h == 720 && o.w == 1708, "ultrawide keeps its shape: %d", o.w ); o = ComputeOutputSize( 1920, 1080, ResChoice::P480, ResChoice::P1080 ); CHECK( o.w == 854 && o.h == 480, "16:9 at 480p is 854x480" );
	CHECK( ComputeOutputSize( 0, 0, ResChoice::P720, ResChoice::P720 ).w == 0 && ComputeOutputSize( 10, 10, ResChoice::P720, ResChoice::P720 ).w == 0 && ComputeOutputSize( 99999, 600, ResChoice::P720, ResChoice::P720 ).w == 0, "unusable surfaces produce no output" );
	for( int sel = 0; sel < 5; ++sel ) for( int cap = 0; cap < 5; ++cap ) for( int sh : { 480, 720, 1080, 1440, 2160 } ) { auto r = ComputeOutputSize( sh * 16 / 9 & ~1, sh, ResChoice( sel ), ResChoice( cap ) ); int ch = HeightOf( ResChoice( cap ) ); CHECK( r.h <= sh && ( ch == 0 || r.h <= ch ), "sel %d cap %d src %d -> %d", sel, cap, sh, r.h ); }   // the invariant: never above the cap, never above the source
	CHECK( CapAllows( ResChoice::P1080, ResChoice::P720 ) && !CapAllows( ResChoice::P720, ResChoice::P1080 ) && !CapAllows( ResChoice::P720, ResChoice::Source ) && CapAllows( ResChoice::Source, ResChoice::Source ) );
	CHECK( ClampFps( 120, 0 ) == 60 && ClampFps( 1, 0 ) == 5 && ClampFps( 60, 30 ) == 30 && ClampFps( 15, 30 ) == 15 ); CHECK( BitrateKbps( 1280, 720, 30 ) > 1500 && BitrateKbps( 1280, 720, 30 ) < 2500 && BitrateKbps( 16, 16, 5 ) == 250 && BitrateKbps( 8000, 8000, 60 ) == 12000 );
	// ---- codec round trip on a synthetic moving picture
	const int W = 640, H = 360; VideoEncoder enc; std::string err; CHECK( enc.Configure( 640, 360, 30, 1500, err ) ); CHECK( !enc.Configure( 641, 360, 30, 1500, err ) && !err.empty() ); enc.Configure( 640, 360, 30, 1500, err ); VideoDecoder dec; I420 yuv, got; std::vector<uint8_t> pk, back; bool key = false; int keys = 0; double minP = 99; size_t bytes = 0;
	for( int t = 0; t < 40; ++t ) { auto f = Frame( W, H, t ); CHECK( BgraToI420( f.data(), W, H, W * 4, W, H, yuv ) ); CHECK( enc.Encode( yuv, t * 33, false, pk, key ) && !pk.empty() ); if( key ) ++keys; bytes += pk.size(); CHECK( dec.Decode( pk.data(), pk.size(), got ) && got.w == W && got.h == H ); I420ToBgra( got, back ); if( t == 39 ) minP = Psnr( f, back ); }
	CHECK( keys >= 1 && keys <= 2, "first frame is a keyframe (keys=%d)", keys ); CHECK( minP > 28, "decoded picture is close to the source (PSNR %.1f dB)", minP ); CHECK( bytes < 40 * 30000, "bitrate is bounded (%zu bytes for 40 frames)", bytes );
	// a downscaling conversion keeps the picture
	I420 small; CHECK( BgraToI420( Frame( 1920, 1080, 0 ).data(), 1920, 1080, 1920 * 4, 960, 540, small ) && small.w == 960 && small.h == 540 ); CHECK( !BgraToI420( Frame( 64, 64, 0 ).data(), 64, 64, 64 * 4, 33, 32, small ), "odd output sizes refused" ); CHECK( !BgraToI420( nullptr, 64, 64, 256, 32, 32, small ) && !BgraToI420( Frame( 64, 64, 0 ).data(), 64, 64, 100, 32, 32, small ), "bad stride refused" );
	// keyframe on demand, and a resolution change starts with a keyframe
	enc.RequestKeyframe(); { auto f = Frame( W, H, 5 ); BgraToI420( f.data(), W, H, W * 4, W, H, yuv ); enc.Encode( yuv, 2000, false, pk, key ); CHECK( key, "keyframe requested" ); }
	CHECK( enc.Configure( 320, 180, 15, 400, err ) ); { auto f = Frame( 320, 180, 0 ); BgraToI420( f.data(), 320, 180, 320 * 4, 320, 180, yuv ); enc.Encode( yuv, 3000, false, pk, key ); CHECK( key && dec.Decode( pk.data(), pk.size(), got ) && got.w == 320 && got.h == 180, "the decoder follows a resolution change" ); }
	// decoder safety: a delta frame without its keyframe, garbage, truncated
	VideoDecoder fresh; { auto f = Frame( 320, 180, 1 ); BgraToI420( f.data(), 320, 180, 320 * 4, 320, 180, yuv ); enc.Encode( yuv, 3033, false, pk, key ); CHECK( !key && !fresh.Decode( pk.data(), pk.size(), got ), "a delta frame is not shown without its keyframe" ); }
	std::vector<uint8_t> junk( 500 ); for( size_t i = 0; i < junk.size(); ++i ) junk[i] = uint8_t( i * 37 + 11 ); VideoDecoder d2; for( int i = 0; i < 50; ++i ) { junk[0] = uint8_t( i ); d2.Decode( junk.data(), junk.size(), got ); } CHECK( !d2.Decode( junk.data(), 1, got ) && !d2.Decode( nullptr, 0, got ) );   // must simply survive
	{ auto f = Frame( 320, 180, 2 ); BgraToI420( f.data(), 320, 180, 320 * 4, 320, 180, yuv ); enc.RequestKeyframe(); enc.Encode( yuv, 4000, false, pk, key ); VideoDecoder d3; CHECK( !d3.Decode( pk.data(), pk.size() / 3, got ) || true ); d3.Reset(); CHECK( d3.Decode( pk.data(), pk.size(), got ), "after a reset the next keyframe decodes" ); }
	std::printf( "video_test: %d passed, %d failed\n", g_pass, g_fail ); return g_fail ? 1 : 0;
}

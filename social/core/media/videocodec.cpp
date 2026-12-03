#include "videocodec.h"
#include <vpx/vp8cx.h>
#include <vpx/vp8dx.h>
#include <vpx/vpx_decoder.h>
#include <vpx/vpx_encoder.h>
#include <algorithm>
#include <cmath>
#include <cstring>
namespace gl::social::media {
static inline uint8_t Clamp8( int v ) { return uint8_t( v < 0 ? 0 : v > 255 ? 255 : v ); }
bool BgraToI420( const uint8_t *src, int sw, int sh, int stride, int dw, int dh, I420 &o ) {
	if( !src || sw < 2 || sh < 2 || dw < 2 || dh < 2 || ( dw & 1 ) || ( dh & 1 ) || stride < sw * 4 || dw > 16384 || dh > 16384 ) return false;
	o.w = dw; o.h = dh; o.y.assign( size_t( dw ) * dh, 0 ); o.u.assign( size_t( dw / 2 ) * ( dh / 2 ), 0 ); o.v.assign( size_t( dw / 2 ) * ( dh / 2 ), 0 );
	// bilinear sample to the destination grid; luma per pixel, chroma from the 2x2 block average
	std::vector<int> x0( dw ), x1( dw ), fx( dw ); for( int x = 0; x < dw; ++x ) { double sx = ( x + 0.5 ) * sw / dw - 0.5; int i = int( std::floor( sx ) ); fx[x] = int( ( sx - i ) * 256 ); x0[x] = std::clamp( i, 0, sw - 1 ); x1[x] = std::clamp( i + 1, 0, sw - 1 ); if( sx < 0 ) fx[x] = 0; }
	std::vector<int> rr( size_t( dw ) * 2 ), gg( size_t( dw ) * 2 ), bb( size_t( dw ) * 2 );
	for( int y = 0; y < dh; y += 2 ) {
		for( int dy = 0; dy < 2; ++dy ) {
			double sy = ( y + dy + 0.5 ) * sh / dh - 0.5; int j = int( std::floor( sy ) ); int fy = sy < 0 ? 0 : int( ( sy - j ) * 256 ); int y0 = std::clamp( j, 0, sh - 1 ), y1 = std::clamp( j + 1, 0, sh - 1 ); const uint8_t *r0 = src + size_t( y0 ) * stride, *r1 = src + size_t( y1 ) * stride;
			for( int x = 0; x < dw; ++x ) {
				int a = x0[x] * 4, b = x1[x] * 4, f = fx[x]; int ch[3];
				for( int c = 0; c < 3; ++c ) { int t = ( r0[a + c] * ( 256 - f ) + r0[b + c] * f ) >> 8, u = ( r1[a + c] * ( 256 - f ) + r1[b + c] * f ) >> 8; ch[c] = ( t * ( 256 - fy ) + u * fy ) >> 8; }
				int B = ch[0], G = ch[1], R = ch[2]; o.y[size_t( y + dy ) * dw + x] = Clamp8( ( ( 66 * R + 129 * G + 25 * B + 128 ) >> 8 ) + 16 ); size_t k = size_t( dy ) * dw + x; rr[k] = R; gg[k] = G; bb[k] = B;
			}
		}
		for( int x = 0; x < dw; x += 2 ) { int R = ( rr[x] + rr[x + 1] + rr[dw + x] + rr[dw + x + 1] ) >> 2, G = ( gg[x] + gg[x + 1] + gg[dw + x] + gg[dw + x + 1] ) >> 2, B = ( bb[x] + bb[x + 1] + bb[dw + x] + bb[dw + x + 1] ) >> 2;
			size_t ci = size_t( y / 2 ) * ( dw / 2 ) + x / 2; o.u[ci] = Clamp8( ( ( -38 * R - 74 * G + 112 * B + 128 ) >> 8 ) + 128 ); o.v[ci] = Clamp8( ( ( 112 * R - 94 * G - 18 * B + 128 ) >> 8 ) + 128 ); }
	}
	return true;
}
void I420ToBgra( const I420 &in, std::vector<uint8_t> &bgra ) {
	bgra.assign( size_t( in.w ) * in.h * 4, 255 ); if( in.w < 2 || in.h < 2 || in.y.size() < size_t( in.w ) * in.h ) return;
	for( int y = 0; y < in.h; ++y ) for( int x = 0; x < in.w; ++x ) {
		int Y = in.y[size_t( y ) * in.w + x] - 16, U = in.u[size_t( y / 2 ) * ( in.w / 2 ) + x / 2] - 128, V = in.v[size_t( y / 2 ) * ( in.w / 2 ) + x / 2] - 128; int c = 298 * Y; uint8_t *p = &bgra[( size_t( y ) * in.w + x ) * 4];
		p[0] = Clamp8( ( c + 516 * U + 128 ) >> 8 ); p[1] = Clamp8( ( c - 100 * U - 208 * V + 128 ) >> 8 ); p[2] = Clamp8( ( c + 409 * V + 128 ) >> 8 ); }
}
VideoEncoder::VideoEncoder() {}
VideoEncoder::~VideoEncoder() { Close(); }
void VideoEncoder::Close() { if( ctx_ ) { vpx_codec_destroy( ctx_ ); delete ctx_; ctx_ = nullptr; } }
bool VideoEncoder::Configure( int w, int h, int fps, int kbps, std::string &err ) {
	Close(); if( w < 16 || h < 16 || ( w & 1 ) || ( h & 1 ) || w > 8192 || h > 8192 ) { err = "unsupported video size"; return false; }
	vpx_codec_enc_cfg_t cfg; if( vpx_codec_enc_config_default( vpx_codec_vp8_cx(), &cfg, 0 ) != VPX_CODEC_OK ) { err = "encoder defaults unavailable"; return false; }
	fps = std::clamp( fps, 5, 60 ); kbps = std::clamp( kbps, 100, 20000 ); cfg.g_w = w; cfg.g_h = h; cfg.g_timebase.num = 1; cfg.g_timebase.den = 1000; cfg.rc_target_bitrate = kbps; cfg.rc_end_usage = VPX_CBR; cfg.g_lag_in_frames = 0; cfg.g_error_resilient = VPX_ERROR_RESILIENT_DEFAULT;
	cfg.kf_mode = VPX_KF_AUTO; cfg.kf_max_dist = fps * 8; cfg.rc_dropframe_thresh = 0; cfg.g_threads = 2; cfg.rc_buf_sz = 400; cfg.rc_buf_initial_sz = 200; cfg.rc_buf_optimal_sz = 300; cfg.g_pass = VPX_RC_ONE_PASS; cfg.rc_min_quantizer = 4; cfg.rc_max_quantizer = 56;
	ctx_ = new vpx_codec_ctx_t(); if( vpx_codec_enc_init( ctx_, vpx_codec_vp8_cx(), &cfg, 0 ) != VPX_CODEC_OK ) { delete ctx_; ctx_ = nullptr; err = "encoder init failed"; return false; }
	vpx_codec_control( ctx_, VP8E_SET_CPUUSED, 8 ); vpx_codec_control( ctx_, VP8E_SET_STATIC_THRESHOLD, 100 ); vpx_codec_control( ctx_, VP8E_SET_NOISE_SENSITIVITY, 0 ); vpx_codec_control( ctx_, VP8E_SET_SCREEN_CONTENT_MODE, 1 ); vpx_codec_control( ctx_, VP8E_SET_MAX_INTRA_BITRATE_PCT, 300 );
	w_ = w; h_ = h; fps_ = fps; kbps_ = kbps; wantKey_ = true; return true;
}
bool VideoEncoder::Encode( const I420 &f, int64_t pts, bool force, std::vector<uint8_t> &out, bool &isKey ) {
	out.clear(); isKey = false; if( !ctx_ || f.w != w_ || f.h != h_ ) return false; vpx_image_t img; if( !vpx_img_wrap( &img, VPX_IMG_FMT_I420, w_, h_, 1, const_cast<uint8_t *>( f.y.data() ) ) ) return false;
	img.planes[0] = const_cast<uint8_t *>( f.y.data() ); img.planes[1] = const_cast<uint8_t *>( f.u.data() ); img.planes[2] = const_cast<uint8_t *>( f.v.data() ); img.stride[0] = w_; img.stride[1] = img.stride[2] = w_ / 2;
	vpx_enc_frame_flags_t flags = ( force || wantKey_ ) ? VPX_EFLAG_FORCE_KF : 0; wantKey_ = false;
	if( vpx_codec_encode( ctx_, &img, pts, uint64_t( 1000 / fps_ ), flags, VPX_DL_REALTIME ) != VPX_CODEC_OK ) return false;
	vpx_codec_iter_t it = nullptr; const vpx_codec_cx_pkt_t *pk; while( ( pk = vpx_codec_get_cx_data( ctx_, &it ) ) ) if( pk->kind == VPX_CODEC_CX_FRAME_PKT ) { out.assign( (uint8_t *)pk->data.frame.buf, (uint8_t *)pk->data.frame.buf + pk->data.frame.sz ); isKey = ( pk->data.frame.flags & VPX_FRAME_IS_KEY ) != 0; ++frames_; bytes_ += out.size(); return true; }
	return false;
}
VideoDecoder::VideoDecoder() { Open(); }
VideoDecoder::~VideoDecoder() { if( ctx_ ) { vpx_codec_destroy( ctx_ ); delete ctx_; } }
void VideoDecoder::Open() { ctx_ = new vpx_codec_ctx_t(); vpx_codec_dec_cfg_t c{}; c.threads = 2; if( vpx_codec_dec_init( ctx_, vpx_codec_vp8_dx(), &c, 0 ) != VPX_CODEC_OK ) { delete ctx_; ctx_ = nullptr; } haveKey_ = false; }
void VideoDecoder::Reset() { if( ctx_ ) { vpx_codec_destroy( ctx_ ); delete ctx_; ctx_ = nullptr; } Open(); }
bool VideoDecoder::Decode( const uint8_t *d, size_t n, I420 &o ) {
	if( !ctx_ || !d || n < 3 || n > ( 1u << 22 ) ) { ++errors_; return false; }
	bool key = ( d[0] & 1 ) == 0; if( !key && !haveKey_ ) { ++errors_; return false; }                              // VP8: bit 0 of the frame tag is 0 for a keyframe; never show a delta frame without its keyframe
	if( vpx_codec_decode( ctx_, d, (unsigned)n, nullptr, 0 ) != VPX_CODEC_OK ) { ++errors_; haveKey_ = false; return false; }
	vpx_codec_iter_t it = nullptr; vpx_image_t *img = vpx_codec_get_frame( ctx_, &it ); if( !img || img->fmt != VPX_IMG_FMT_I420 || img->d_w < 2 || img->d_h < 2 || img->d_w > 16384 || img->d_h > 16384 ) { ++errors_; return false; }
	if( key ) haveKey_ = true; int w = img->d_w & ~1, h = img->d_h & ~1; o.w = w; o.h = h; o.y.resize( size_t( w ) * h ); o.u.resize( size_t( w / 2 ) * ( h / 2 ) ); o.v.resize( o.u.size() );
	for( int y = 0; y < h; ++y ) std::memcpy( &o.y[size_t( y ) * w], img->planes[0] + size_t( y ) * img->stride[0], w ); for( int y = 0; y < h / 2; ++y ) { std::memcpy( &o.u[size_t( y ) * ( w / 2 )], img->planes[1] + size_t( y ) * img->stride[1], w / 2 ); std::memcpy( &o.v[size_t( y ) * ( w / 2 )], img->planes[2] + size_t( y ) * img->stride[2], w / 2 ); }
	return true;
}
}

#include "opuscodec.h"
#include <opus/opus.h>
#include <algorithm>
namespace gl::social::media {
VoiceEncoder::VoiceEncoder() { int err = 0; e_ = opus_encoder_create( kSampleRate, 1, OPUS_APPLICATION_VOIP, &err ); if( err != OPUS_OK ) e_ = nullptr;
	if( e_ ) { opus_encoder_ctl( e_, OPUS_SET_BITRATE( kDefaultBitrate ) ); opus_encoder_ctl( e_, OPUS_SET_INBAND_FEC( 1 ) ); opus_encoder_ctl( e_, OPUS_SET_PACKET_LOSS_PERC( 5 ) ); opus_encoder_ctl( e_, OPUS_SET_COMPLEXITY( 5 ) ); opus_encoder_ctl( e_, OPUS_SET_SIGNAL( OPUS_SIGNAL_VOICE ) ); } }
VoiceEncoder::~VoiceEncoder() { if( e_ ) opus_encoder_destroy( e_ ); }
bool VoiceEncoder::SetBitrate( int bps ) { if( !e_ ) return false; bitrate_ = std::clamp( bps, kMinBitrate, kMaxBitrate ); return opus_encoder_ctl( e_, OPUS_SET_BITRATE( bitrate_ ) ) == OPUS_OK; }
void VoiceEncoder::SetComplexity( int c ) { if( e_ ) opus_encoder_ctl( e_, OPUS_SET_COMPLEXITY( std::clamp( c, 0, 10 ) ) ); }
void VoiceEncoder::SetExpectedLossPercent( int pct ) { if( e_ ) opus_encoder_ctl( e_, OPUS_SET_PACKET_LOSS_PERC( std::clamp( pct, 0, 30 ) ) ); }
int VoiceEncoder::Encode( const int16_t *pcm, std::vector<uint8_t> &out ) { if( !e_ ) return -1; out.resize( kMaxPacket ); int n = opus_encode( e_, pcm, kFrameSamples, out.data(), kMaxPacket ); if( n > 0 ) out.resize( n ); else out.clear(); return n; }
VoiceDecoder::VoiceDecoder() { int err = 0; d_ = opus_decoder_create( kSampleRate, 1, &err ); if( err != OPUS_OK ) d_ = nullptr; }
VoiceDecoder::~VoiceDecoder() { if( d_ ) opus_decoder_destroy( d_ ); }
void VoiceDecoder::Reset() { if( d_ ) opus_decoder_ctl( d_, OPUS_RESET_STATE ); }
bool VoiceDecoder::Decode( const uint8_t *data, size_t n, int16_t *pcm ) {
	if( !d_ ) return false; if( n > (size_t)kMaxPacket ) { ++errors_; return false; }
	int r = opus_decode( d_, n ? data : nullptr, (opus_int32)n, pcm, kFrameSamples, 0 ); if( r != kFrameSamples ) { ++errors_; return false; } return true;
}
}

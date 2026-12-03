#include "videopacket.h"
#include <algorithm>
#include <cstring>
namespace gl::social::media {
static void P16( uint8_t *p, uint16_t v ) { p[0] = uint8_t( v >> 8 ); p[1] = uint8_t( v ); } static void P32( uint8_t *p, uint32_t v ) { for( int i = 0; i < 4; ++i ) p[i] = uint8_t( v >> ( 24 - 8 * i ) ); }
static uint16_t G16( const uint8_t *p ) { return uint16_t( p[0] << 8 | p[1] ); } static uint32_t G32( const uint8_t *p ) { return uint32_t( p[0] ) << 24 | uint32_t( p[1] ) << 16 | uint32_t( p[2] ) << 8 | p[3]; }
void Fragment( uint32_t id, bool key, int w, int h, int fps, const uint8_t *d, size_t n, std::vector<std::vector<uint8_t>> &out ) {
	out.clear(); if( !d || n == 0 || n > kMaxFrameBytes || w < 2 || h < 2 || w > 65535 || h > 65535 ) return; size_t cnt = ( n + kVideoChunk - 1 ) / kVideoChunk; if( cnt > (size_t)kMaxFragments ) return;
	for( size_t i = 0; i < cnt; ++i ) { size_t off = i * kVideoChunk, len = std::min( kVideoChunk, n - off ); std::vector<uint8_t> p( kVideoHeaderLen + len, 0 ); P32( &p[0], id ); P16( &p[4], uint16_t( i ) ); P16( &p[6], uint16_t( cnt ) ); p[8] = key ? 1 : 0; P16( &p[9], uint16_t( w ) ); P16( &p[11], uint16_t( h ) ); p[13] = uint8_t( std::clamp( fps, 0, 255 ) ); std::memcpy( &p[kVideoHeaderLen], d + off, len ); out.push_back( std::move( p ) ); }
}
bool ParseVideoPayload( const uint8_t *p, size_t n, VideoHeader &h, const uint8_t *&chunk, size_t &len ) {
	if( !p || n <= kVideoHeaderLen || n > kVideoHeaderLen + kVideoChunk ) return false; h.frameId = G32( p ); h.index = G16( p + 4 ); h.count = G16( p + 6 ); if( p[8] > 1 ) return false; h.key = p[8] == 1; h.w = G16( p + 9 ); h.h = G16( p + 11 ); h.fps = p[13];
	if( h.count == 0 || h.count > kMaxFragments || h.index >= h.count || h.w < 2 || h.h < 2 || p[14] != 0 || p[15] != 0 ) return false; chunk = p + kVideoHeaderLen; len = n - kVideoHeaderLen;
	if( h.index + 1 < h.count && len != kVideoChunk ) return false;                  // every fragment but the last is full: sizes cannot be lied about
	return true;
}
void VideoReassembler::Reset() { parts_.clear(); haveLast_ = false; needKey_ = true; }
void VideoReassembler::Expire( int64_t now ) { for( auto it = parts_.begin(); it != parts_.end(); ) { if( now - it->second.first > c_.timeoutMs ) { ++s_.framesDropped; needKey_ = true; it = parts_.erase( it ); } else ++it; } }
bool VideoReassembler::Push( const VideoHeader &h, const uint8_t *chunk, size_t n, int64_t now, EncodedFrame &out ) {
	Expire( now ); if( n == 0 || n > kVideoChunk || h.count == 0 || h.count > kMaxFragments || h.index >= h.count ) { ++s_.fragmentsRejected; return false; }
	if( haveLast_ && int32_t( h.frameId - last_ ) <= 0 ) { ++s_.staleDropped; return false; }        // an old (or already delivered) frame
	auto it = parts_.find( h.frameId );
	if( it == parts_.end() ) {
		while( (int)parts_.size() >= c_.maxPartial ) { parts_.erase( parts_.begin() ); ++s_.framesDropped; needKey_ = true; }   // bounded: the OLDEST incomplete frame goes
		Part p; p.h = h; p.got.assign( h.count, false ); p.data.assign( size_t( h.count ) * kVideoChunk, 0 ); p.first = now; it = parts_.emplace( h.frameId, std::move( p ) ).first;
	}
	Part &p = it->second; if( h.count != p.h.count || h.key != p.h.key || h.w != p.h.w || h.h != p.h.h ) { ++s_.fragmentsRejected; return false; }   // fragments of one frame must agree
	if( p.got[h.index] ) { ++s_.duplicates; return false; }
	std::memcpy( &p.data[size_t( h.index ) * kVideoChunk], chunk, n ); p.got[h.index] = true; ++p.have; p.size += n; if( p.size > kMaxFrameBytes ) { parts_.erase( it ); ++s_.framesDropped; needKey_ = true; return false; }
	if( p.have < p.h.count ) return false;
	// complete: only deliverable when it continues the sequence (or is a keyframe, which resets it)
	bool contiguous = haveLast_ && h.frameId == last_ + 1; EncodedFrame f; f.id = h.frameId; f.key = p.h.key; f.w = p.h.w; f.h = p.h.h; f.fps = p.h.fps; f.arrivedMs = now; size_t total = ( size_t( p.h.count ) - 1 ) * kVideoChunk + n;   // the last fragment carries the remainder (it is the shortest)
	if( h.index + 1 == p.h.count ) total = ( size_t( p.h.count ) - 1 ) * kVideoChunk + n; else total = p.size;
	f.data.assign( p.data.begin(), p.data.begin() + std::min( total, p.data.size() ) ); parts_.erase( it );
	for( auto o = parts_.begin(); o != parts_.end(); ) { if( int32_t( o->first - f.id ) < 0 ) { ++s_.framesDropped; o = parts_.erase( o ); } else ++o; }   // anything older than what we just completed is useless now
	if( !f.key && !contiguous ) { ++s_.framesDropped; needKey_ = true; if( haveLast_ ) last_ = f.id; return false; }   // the hole is permanent: anything older is stale, only a keyframe resynchronises               // a hole before this delta frame: its picture would be broken
	if( f.key ) needKey_ = false; last_ = f.id; haveLast_ = true; ++s_.framesComplete; s_.bytes += f.data.size(); out = std::move( f ); return true;
}
}

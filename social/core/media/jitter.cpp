#include "jitter.h"
#include <algorithm>
#include <cmath>
namespace gl::social::media {
void JitterBuffer::Reset() { q_.clear(); next_ = 0; started_ = primed_ = haveLast_ = false; target_ = c_.minFrames; consecLoss_ = 0; auto r = s_.resets + 1; s_ = JitterStats(); s_.resets = r; }
void JitterBuffer::Push( uint64_t seq, int64_t arr, uint32_t ts, std::vector<uint8_t> f ) {
	++s_.received;
	if( !started_ ) { next_ = seq; started_ = true; }
	if( seq < next_ ) { ++s_.late; return; }
	if( q_.count( seq ) ) { ++s_.duplicates; return; }
	if( seq - next_ > (uint64_t)c_.capacity * 4 ) { ++s_.overflowDropped; return; }    // absurd jump ahead: ignore it (a real new sequence space arrives via Reset)
	if( haveLast_ ) {   // RFC 3550 style interarrival jitter estimate
		double d = double( arr - lastArr_ ) - double( int32_t( ts - lastTs_ ) ); s_.jitterMs += ( std::fabs( d ) - s_.jitterMs ) / 16.0;
		int want = c_.minFrames + int( std::ceil( s_.jitterMs * 2.0 / 20.0 ) ); target_ = std::clamp( want, c_.minFrames, c_.maxFrames );   // assumes 20 ms frames
	}
	lastArr_ = arr; lastTs_ = ts; haveLast_ = true;
	q_.emplace( seq, std::move( f ) );
	while( (int)q_.size() > c_.capacity ) { q_.erase( q_.begin() ); ++s_.overflowDropped; if( !q_.empty() && q_.begin()->first > next_ ) next_ = q_.begin()->first; }
	s_.depthFrames = (int)q_.size(); s_.targetFrames = target_;
}
JitterBuffer::Out JitterBuffer::Pop( std::vector<uint8_t> &frame ) {
	if( !started_ ) return Out::Wait;
	if( !primed_ ) { if( (int)q_.size() < target_ ) return Out::Wait; primed_ = true; if( !q_.empty() ) next_ = q_.begin()->first; }
	auto it = q_.find( next_ );
	if( it != q_.end() ) { frame = std::move( it->second ); q_.erase( it ); ++next_; consecLoss_ = 0; s_.depthFrames = (int)q_.size(); return Out::Frame; }
	if( q_.empty() ) { if( ++consecLoss_ > c_.maxFrames ) { primed_ = false; consecLoss_ = 0; } ++s_.concealed; return primed_ ? Out::Lost : Out::Wait; }   // starved: conceal for a while, then re-prime
	// a gap with later packets waiting: it is lost once the buffer is deep enough to say the packet is not coming
	if( (int)q_.size() >= std::max( 2, target_ / 2 + 1 ) ) { ++next_; ++s_.lost; ++s_.concealed; s_.depthFrames = (int)q_.size(); return Out::Lost; }
	return Out::Wait;
}
}

#include "shareprofile.h"
#include <algorithm>
namespace gl::social::media {
int HeightOf( ResChoice c ) { switch( c ) { case ResChoice::P480: return 480; case ResChoice::P720: return 720; case ResChoice::P1080: return 1080; case ResChoice::P1440: return 1440; default: return 0; } }
const char *ResLabel( ResChoice c ) { switch( c ) { case ResChoice::P480: return "480p"; case ResChoice::P720: return "720p"; case ResChoice::P1080: return "1080p"; case ResChoice::P1440: return "1440p"; default: return "Source"; } }
bool CapAllows( ResChoice cap, ResChoice sel ) { int ch = HeightOf( cap ), sh = HeightOf( sel ); if( ch == 0 ) return true; if( sh == 0 ) return false; return sh <= ch; }   // a "Source" selection under a real cap is reduced to the cap
OutSize ComputeOutputSize( int sw, int sh, ResChoice sel, ResChoice cap ) {
	OutSize o; if( sw < 16 || sh < 16 || sw > 16384 || sh > 16384 ) return o;                                   // not a usable surface: no output
	int want = HeightOf( sel ), ceil = HeightOf( cap ), h = sh;
	if( want > 0 && want < h ) h = want;                                                                          // only ever smaller than the source (never upscale)
	if( ceil > 0 && ceil < h ) { h = ceil; o.limitedByCap = true; }                                               // the hard ceiling, enforced here and not by hiding menu entries
	if( ceil > 0 && want == 0 && sh > ceil ) o.limitedByCap = true;
	double scale = double( h ) / sh; int w = int( sw * scale + 0.5 );
	w = ( w + 1 ) & ~1; h &= ~1; if( w < 16 ) w = 16; if( h < 16 ) h = 16;                                       // even sizes (chroma is half resolution); odd widths round to the nearest even size (853 -> 854)
	if( w > sw ) w = sw & ~1; if( h > sh ) h = sh & ~1; o.w = w; o.h = h; o.downscaled = h < sh || w < sw; return o;
}
int ClampFps( int req, int src ) { int f = std::clamp( req, 5, 60 ); if( src > 0 && f > src ) f = std::max( 5, src ); return f; }
int BitrateKbps( int w, int h, int fps ) { double bps = 0.07 * double( w ) * h * std::clamp( fps, 5, 60 ); return std::clamp( int( bps / 1000.0 ), 250, 12000 ); }
}

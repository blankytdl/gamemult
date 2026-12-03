// What a screen share may send. The STREAMER chooses the output height and FPS; a separate "maximum stream resolution" is a hard ceiling that the
// output can never exceed, whatever is selected (including "Source"). Nothing is ever upscaled. Everybody in the call receives the same encoded size.
#pragma once
#include <cstdint>
namespace gl::social::media {
enum class ResChoice { P480 = 0, P720 = 1, P1080 = 2, P1440 = 3, Source = 4 };
int HeightOf( ResChoice c );                                  // 480/720/1080/1440; Source = 0 ("no limit of its own")
struct OutSize { int w = 0, h = 0; bool limitedByCap = false, downscaled = false; };
// srcW x srcH: the captured surface. Result keeps the aspect ratio, has even dimensions, is never larger than the source and never above the cap.
OutSize ComputeOutputSize( int srcW, int srcH, ResChoice selected, ResChoice maxCap );
int ClampFps( int requested, int sourceFps );                 // one of 5..60, never above what the source can deliver (0 = unknown source rate)
int BitrateKbps( int w, int h, int fps );                     // bounded: 250 .. 12000 kbps, ~0.07 bit per pixel per frame (screen content)
const char *ResLabel( ResChoice c );
bool CapAllows( ResChoice cap, ResChoice selected );          // would this selection fit under the cap without being reduced?
}

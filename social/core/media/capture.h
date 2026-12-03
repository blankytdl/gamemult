// Where screen pictures come from. Qt-free interface; implementations: WinGdiCapturer (Windows, below), QtGrabCapturer (ui/shareio.cpp, portable
// fallback) and test fakes. Rules every implementation follows: nothing is captured until Start() (called only after the user pressed Share); a
// selected window that disappears is REPORTED (onLost) and capture stops - it never falls back to the whole desktop; Stop() really stops; no frame is
// stored anywhere (the callback gets a pointer that is only valid during the call).
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>
namespace gl::social::media {
struct CaptureSource { std::string id, name; bool window = false; int w = 0, h = 0; };      // id is stable enough to re-find the source: "monitor:\\.\DISPLAY1", "window:<hwnd>"
class Capturer {
public:
	virtual ~Capturer() = default;
	virtual bool Start( const CaptureSource &src, int fps, bool cursor, std::string &err ) = 0;
	virtual void Stop() = 0;                                                // returns only after the capture thread is gone
	virtual void SetCursor( bool on ) = 0; virtual void SetFps( int fps ) = 0;
	std::function<void( const uint8_t *bgra, int w, int h, int stride )> onFrame;       // capture thread
	std::function<void( const std::string &why )> onLost;                              // the selected monitor/window is gone or unusable: capture has stopped
};
std::vector<CaptureSource> ListNativeSources( const std::vector<uint32_t> &ignoreWindowPids = {} );   // monitors, then windows (Windows only; empty elsewhere)
std::unique_ptr<Capturer> MakeNativeCapturer();                                                       // nullptr where there is no native implementation
}

// Keeps GameLink's own windows out of the screen share (WIP13). Windows 10 2004+ (build 19041) has SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE):
// the window is shown normally to the user but is left out of every screen capture, including the GDI capture the sharer uses.
//   * the two overlays are excluded all the time (they are in-game HUDs, never part of a share);
//   * every other top-level window of this process (call details, Settings, dialogs, the standalone chat window) is excluded while a share is active.
// Limits, stated plainly:
//   * On older Windows the call does not exist or fails: nothing is hidden (WDA_MONITOR is never used, it would blank the window for the user too).
//   * A chat window EMBEDDED in the GameLink "Chat" tab is a child of another process's window; this process may not change that window, so it is not hidden.
//     Share a single window (not the whole screen) to keep it out, or use the standalone chat window.
//   * The separate legacy gamelink-overlay.exe is another process and is not touched.
//   * Not verified on real Windows (written without one, see docs/WIP13-HANDOFF.md).
#pragma once
#include <QObject>
class QWidget;
namespace gl::social {
bool CaptureExclusionSupported();                     // Windows 10 build 19041+; false on every other system
bool SetExcludedFromCapture( QWidget *topLevel, bool on );   // false when unsupported, not a top-level window of this process, or the OS refused
class CaptureGuard : public QObject {
	Q_OBJECT
public:
	static CaptureGuard &instance();
	void attach();                                    // installs the application-wide filter once (safe to call again)
	void setSharing( bool on );                       // our share started / stopped: re-applies to every open top-level window
	bool sharing() const { return sharing_; }
	static void markAlways( QWidget *w );             // this window is excluded whether or not a share is running (overlays)
protected:
	bool eventFilter( QObject *o, QEvent *e ) override;
private:
	CaptureGuard() = default; void apply( QWidget *w ); bool attached_ = false, sharing_ = false;
};
}

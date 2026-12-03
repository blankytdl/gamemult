// Screen sources for the Qt layer: native Windows capture when available, otherwise QScreen grabbing (portable fallback, used on Linux/tests).
#pragma once
#include "models.h"
#include "../core/media/capture.h"
#include <memory>
namespace gl::social {
QList<ShareSource> ListShareSources();                         // monitors (and, on Windows, application windows); GameLink's own windows are not offered
std::unique_ptr<media::Capturer> MakeCapturer();               // native on Windows, QScreen-based elsewhere
}

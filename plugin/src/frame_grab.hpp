#pragma once
// One small picture of what is being recorded right now, for the "Replay saved" pop-up.
#include <QImage>
#include <QSize>

#include <functional>

namespace FrameGrab {

// Call on the UI thread. done() runs there too, about two frames later, or never if no picture could be taken.
// The frame is scaled to `size` and cropped to its shape. Ignored while another grab is under way.
void grab(QSize size, std::function<void(const QImage &)> done);
void stop(); // on shutdown: forget a grab under way

} // namespace FrameGrab

#pragma once
// The on-screen "clip saved" toast.
// Pure Qt + Win32 (no libobs). All functions must be called on the Qt UI thread.
// The toast window is excluded from screen capture (WDA_EXCLUDEFROMCAPTURE), never takes focus, is
// click-through, and costs nothing while no toast is visible.
#include <QString>

namespace Overlay {

enum class Kind { Clip, Success, Error };
enum class Corner { TopLeft = 0, TopRight = 1, BottomLeft = 2, BottomRight = 3 };

void init();     // create the hidden window (call once after the OBS main window exists)
void shutdown(); // destroy it (called on OBS exit)

void setEnabled(bool on); // false = notify() is a no-op
void setCorner(Corner c); // corner of the primary screen the toast appears in

// Show a toast, e.g. notify(Kind::Clip, "Saved the last 5 min"). A new toast replaces the current one.
// durationMs <= 0 uses the default (3 s).
void notify(Kind kind, const QString &title, const QString &detail = QString(), int durationMs = 0);

} // namespace Overlay

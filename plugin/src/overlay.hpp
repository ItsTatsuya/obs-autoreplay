#pragma once
// On-screen notifications (ShadowPlay-style toasts) + recording indicator.
// Pure Qt + Win32; no libobs dependency. All functions must be called on the Qt UI thread.
// The overlay window is excluded from screen capture (WDA_EXCLUDEFROMCAPTURE), never takes
// focus, is click-through, and draws nothing (no GPU/CPU cost) while no toast is visible.
#include <QString>

namespace Overlay {

enum class Kind { Info, Success, Error, Recording };
enum class Corner { TopLeft = 0, TopRight = 1, BottomLeft = 2, BottomRight = 3 };

void init();     // create hidden window (call once after the OBS main window exists)
void shutdown(); // destroy everything (called on OBS exit)

void setEnabled(bool on);       // false = notify() is a no-op and the indicator is hidden
void setCorner(Corner c);       // where toasts and the indicator appear
void setMonitor(int index);     // QGuiApplication::screens() index; -1 = primary

// Show a toast, e.g. notify(Kind::Success, "Replay saved", "Deadlock · 5:00").
// A new toast replaces the current one. durationMs <= 0 uses the default (3000).
void notify(Kind kind, const QString &title, const QString &detail = QString(), int durationMs = 0);

// Small persistent red "REC hh:mm:ss" pill while a manual recording runs.
void setRecording(bool on);

} // namespace Overlay

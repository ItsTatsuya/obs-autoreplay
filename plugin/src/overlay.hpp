#pragma once
// The on-screen "clip saved" toast: a small card in one of several styles.
// Pure Qt + Win32 (no libobs). All functions must be called on the Qt UI thread.
// The toast window is excluded from screen capture (WDA_EXCLUDEFROMCAPTURE), never takes focus, is
// click-through, and costs nothing while no toast is visible.
#include <QImage>
#include <QSize>
#include <QString>

namespace Overlay {

enum class Kind { Clip, Error };
enum class Corner { TopLeft = 0, TopRight = 1, BottomLeft = 2, BottomRight = 3, TopCenter = 4, BottomCenter = 5 };
constexpr int kCorners = 6;

enum class Style { Picture, Large, Compact, Slim, Accent, Light, Edge, Text };
struct StyleInfo {
	Style style;
	const char *id, *name; // id = in the settings file
};
inline constexpr StyleInfo kStyles[] = {
	{Style::Picture, "picture", "Picture card"},    {Style::Large, "large", "Large picture"},
	{Style::Compact, "compact", "Compact card"},    {Style::Slim, "slim", "Slim bar"},
	{Style::Accent, "accent", "Accent line"},       {Style::Light, "light", "Light card"},
	{Style::Edge, "edge", "Edge panel"},            {Style::Text, "text", "Text only"},
};
Style styleFromId(const QString &id); // Picture if unknown

void init();     // create the hidden window (call once after the OBS main window exists)
void shutdown(); // destroy it (called on OBS exit)

void setEnabled(bool on); // false = notify() is a no-op
void setCorner(Corner c); // where on the primary screen the toast appears
void setStyle(Style s);
void setSeconds(int s); // how long it stays
QSize pictureSize();    // the size to grab for setPicture(), empty if no picture is shown

// Show a toast, e.g. notify(Kind::Clip, "Replay saved", "Deadlock", "3:00"); the badge sits on the picture. The first
// frame is on screen when this returns. A toast that is already open changes in place.
void notify(Kind kind, const QString &title, const QString &detail = QString(), const QString &badge = QString());
void setPicture(const QImage &img); // the picture of the open Clip toast; it fades in (without one, a play sign is shown)

} // namespace Overlay

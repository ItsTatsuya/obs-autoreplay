// Standalone test driver for overlay.cpp. ~25 s, exits on its own.
// Set AR_OVERLAY_NO_EXCLUDE=1 to skip capture exclusion (so screenshots can see the toast).
#include "overlay.hpp"
#include <QApplication>
#include <QTimer>
#include <cstdio>
#include <windows.h>

using namespace Overlay;

static void fg(const char *tag)
{
    HWND h = GetForegroundWindow();
    wchar_t t[128] = {};
    GetWindowTextW(h, t, 128);
    std::printf("[%s] foreground HWND=%p title=%ls\n", tag, (void *)h, t);
    std::fflush(stdout);
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    init();
    int t = 500;
    auto at = [&](int delay, auto fn) { t += delay; QTimer::singleShot(t, &app, fn); };

    at(0, [] { fg("before"); notify(Kind::Success, "Replay saved", "Deadlock \u00b7 5:00"); });
    at(300, [] { fg("after-notify"); });
    at(2000, [] { notify(Kind::Info, "Auto-replay armed", "Watching for game: a_very_long_game_executable_name_that_must_be_elided_properly.exe in the library folder"); });
    at(3300, [] { notify(Kind::Error, "Save failed", "Replay buffer is not running"); });
    at(3300, [] { notify(Kind::Recording, "Recording started", "D:/Videos"); });
    at(0, [] { setRecording(true); });
    at(2000, [] { notify(Kind::Success, "Clip saved", "with indicator present"); });
    at(4000, [] { setRecording(false); });
    at(500, [] { setCorner(Corner::TopLeft); notify(Kind::Info, "Top left", "corner test"); setRecording(true); });
    at(3300, [] { setCorner(Corner::BottomLeft); notify(Kind::Info, "Bottom left", "corner test"); });
    at(3300, [] { setCorner(Corner::BottomRight); notify(Kind::Info, "Bottom right", "corner test"); });
    at(3300, [] { setEnabled(false); notify(Kind::Info, "SHOULD NOT SHOW", "disabled"); });
    at(1000, [] { setEnabled(true); setCorner(Corner::TopRight); });
    at(1500, [] { setRecording(false); });
    at(500, [&app] { shutdown(); app.quit(); });
    return app.exec();
}

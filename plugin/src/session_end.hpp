#pragma once
#include <functional>

// Notices Windows shutting down, restarting or signing out while OBS is running. OBS is ended by Windows
// before it can exit cleanly, which leaves a recording unfinalized and makes OBS offer safe mode on the next
// start. UI thread only.
namespace SessionEnd {

// busy(): true while something must be finished first (Windows then lists OBS as "Finishing the recording").
// onEnd(): runs when the session really ends (not when shutdown is cancelled); finish the work there.
void start(std::function<bool()> busy, std::function<void()> onEnd);
void stop();

// Removes OBS's "still running" markers (%APPDATA%\obs-studio\.sentinel\run_*), so the next start is treated
// as following a clean exit. Returns how many were removed.
int clearRunMarkers();

} // namespace SessionEnd

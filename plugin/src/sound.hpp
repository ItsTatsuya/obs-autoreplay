#pragma once
// Notification sounds. The tones are synthesised in memory (no sound files are shipped) and played
// asynchronously with PlaySound, so calling this never blocks the UI thread.
#include <QString>

namespace Sound {

// style: "chime" | "pop" | "system" | "off"; volume 0..100; ok=false plays the error variant.
// Returns false if the sound could not be started.
bool play(const QString &style, int volume, bool ok = true);

} // namespace Sound

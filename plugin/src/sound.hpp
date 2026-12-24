#pragma once
// Notification sounds: the WAV files in data/sounds (made by tools/sound/make_sounds.py), plus a note and an error
// sound synthesised in memory. Played asynchronously with PlaySound, so calling this never blocks the UI thread.
#include <QByteArray>
#include <QString>

namespace Sound {

struct Style {
	const char *id, *name; // id = the file name without .wav, also used in the settings file
};
inline constexpr Style kFiles[] = {
	{"captured", "Captured"},   {"pulled_back", "Pulled back"}, {"tape_stop", "Tape stop"},       {"rec_light", "Rec light"},
	{"locked_in", "Locked in"}, {"soft_stop", "Soft stop"},     {"three_frames", "Three frames"}, {"lens", "Lens"},
};
bool known(const QString &style); // a style play() accepts

void setFolder(const QString &dir); // where the WAV files are

// style: an id from kFiles, "tick", "system" (the Windows sound) or "off"; volume 0..100; ok=false plays the error
// variant. Returns false if the sound could not be started.
bool play(const QString &style, int volume, bool ok = true);

// The WAV data play() uses. A file that is missing or not 16-bit PCM gives the "tick" sound.
QByteArray render(const QString &style, int volume, bool ok);

} // namespace Sound

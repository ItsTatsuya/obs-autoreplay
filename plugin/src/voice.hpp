#pragma once
#include <QString>
#include <functional>

// Offline, zero-GPU voice trigger powered by Windows' built-in SAPI 5.4 in-process grammar recognizer.
// Runs on its own COM thread; no thread exists while it is disabled.
namespace VoiceTrigger {

struct Options {
	bool enabled = false;
	QString phrases = QStringLiteral("obs clip that"); // comma-separated phrases
	float min_confidence = 0.65f;                      // 0.0..1.0 (maps low/med/high sensitivity)
	int cooldown_sec = 3;
};

// UI thread only. Starts listening, applies new options to the running recognizer, or stops it when
// opts.enabled is false. Callbacks run on the voice thread; dispatch to the UI thread with post_ui().
void start(const Options &opts, std::function<void(const QString &phrase, float conf)> onPhrase,
	   std::function<void(const QString &status)> onStatus = {});
// UI thread only. Never blocks unless forShutdown, which waits (bounded) for the thread to finish.
void stop(bool forShutdown = false);
QString statusText();
// Recognizer threads that have not finished yet, including stopped ones still winding down (diagnostics/tests).
int threadsAlive();

// Offline test helper: runs the exact SAPI grammar + confidence filter against a 16-bit PCM WAV file
// instead of the live microphone. Returns matched phrase (or empty if rejected / error).
QString testWav(const QString &wavPath, const QString &phrases, float minConfidence, float *outConf = nullptr,
		QString *outError = nullptr);

} // namespace VoiceTrigger

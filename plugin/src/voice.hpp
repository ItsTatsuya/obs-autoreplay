#pragma once
#include <QString>
#include <QStringList>
#include <QVector>
#include <functional>

// Offline voice trigger: a small streaming keyword-spotting network (3.3 M parameters, CPU only) that listens for
// the user's phrases and nothing else. One background-priority thread does everything. A level gate keeps the
// network asleep unless somebody is talking, so an idle microphone costs practically nothing.
// No thread exists and no model is loaded while it is disabled.
namespace VoiceTrigger {

enum class Sensitivity { Strict, Normal, Sensitive };

struct Options {
	bool enabled = false;
	QString phrases = QStringLiteral("obs clip that"); // comma-separated phrases
	Sensitivity sensitivity = Sensitivity::Normal;
	int cooldown_sec = 3;
	QString mic_id;    // Windows audio endpoint id; empty = the Windows default recording device
	QString model_dir; // folder holding encoder/decoder/joiner.onnx, tokens.txt and pieces.txt
};

struct Microphone {
	QString id;   // pass as Options::mic_id
	QString name; // shown to the user
};

// UI thread only. Starts listening, applies new options to the running thread, or stops it when opts.enabled is
// false. Callbacks run on the voice thread; dispatch to the UI thread with post_ui().
// onIgnored reports a phrase that was heard but not acted on, with the reason (cooldown).
void start(const Options &opts, std::function<void(const QString &phrase)> onPhrase,
	   std::function<void(const QString &status)> onStatus = {},
	   std::function<void(const QString &phrase, const QString &why)> onIgnored = {});
// UI thread only. Never blocks unless forShutdown, which waits (bounded) for the thread to finish.
void stop(bool forShutdown = false);
QString statusText(); // "Off", "Starting…", "Listening on <microphone>", or what is wrong
// Input level for a meter: 0..1, and whether it currently counts as speech. Any thread.
float level();
bool hearingSpeech();
// Microphones that can be listened on. Any thread.
QVector<Microphone> microphones();
// Endpoint id for a microphone saved by 1.5 or older, which stored a speech-API registry path ending in that id.
QString migrateMicId(const QString &saved);
// What is wrong or risky about the phrases, worded for the user; empty when they are fine.
QString phraseProblem(const QString &phrases);
// Voice threads that have not finished yet, including stopped ones still winding down (diagnostics/tests).
int threadsAlive();

// Offline test helper: runs a 16 kHz mono 16-bit WAV through the exact gate + network used live.
struct Hit {
	QString phrase;
	double at = 0.0; // seconds into the file when it was detected
};
struct WavResult {
	QVector<Hit> hits;
	double seconds = 0.0;       // length of the audio
	double active_seconds = 0.0; // how much of it the network had to process
	QString error;
};
WavResult testWav(const QString &wavPath, const Options &opts);
// Subword units a phrase is spotted as, one string per accepted pronunciation (tests).
QStringList phraseUnits(const QString &phrase, const QString &model_dir);

} // namespace VoiceTrigger

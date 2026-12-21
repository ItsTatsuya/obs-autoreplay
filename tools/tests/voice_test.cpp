// Voice trigger tests:
//  1. recognition: Windows TTS speaks phrases into 16 kHz WAV files, which go through the plugin's exact SAPI
//     grammar + confidence filter (VoiceTrigger::testWav).
//  2. lifecycle: start / reconfigure / disable / shutdown, checked by the recognizer thread actually exiting.
// Usage: voice_test.exe <scratch dir>
#include "../../plugin/src/voice.hpp"
#include <windows.h>
#include <sapi.h>
#include <QDir>
#include <atomic>
#include <functional>
#include <mutex>
#include <cstdio>

static int g_fails = 0, g_checks = 0, g_skips = 0;
#define CHECK(cond, ...)                                                                                         \
	do {                                                                                                     \
		g_checks++;                                                                                      \
		if (!(cond)) {                                                                                   \
			g_fails++;                                                                               \
			printf("FAIL ");                                                                         \
			printf(__VA_ARGS__);                                                                     \
			printf("\n");                                                                            \
		}                                                                                                \
	} while (0)

static bool speakToWav(const QString &path, const wchar_t *text)
{
	ISpStream *stream = nullptr;
	ISpVoice *voice = nullptr;
	WAVEFORMATEX wfx = {WAVE_FORMAT_PCM, 1, 16000, 32000, 2, 16, 0};
	HRESULT hr = CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_ALL, IID_ISpStream, (void **)&stream);
	if (SUCCEEDED(hr))
		hr = stream->BindToFile((LPCWSTR)path.utf16(), SPFM_CREATE_ALWAYS, &SPDFID_WaveFormatEx, &wfx, 0);
	if (SUCCEEDED(hr))
		hr = CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, (void **)&voice);
	if (SUCCEEDED(hr))
		hr = voice->SetOutput(stream, TRUE);
	if (SUCCEEDED(hr))
		hr = voice->Speak(text, SPF_DEFAULT, nullptr);
	if (voice)
		voice->Release();
	if (stream) {
		stream->Close();
		stream->Release();
	}
	return SUCCEEDED(hr);
}

static bool waitFor(int ms, const std::function<bool()> &pred)
{
	for (int t = 0; t < ms; t += 20) {
		if (pred())
			return true;
		Sleep(20);
	}
	return pred();
}

static void recognitionTests(const QString &dir)
{
	const QString yes = dir + "/voice_yes.wav", alt = dir + "/voice_alt.wav", no = dir + "/voice_no.wav";
	if (!speakToWav(yes, L"obs clip that") || !speakToWav(alt, L"save replay") ||
	    !speakToWav(no, L"the weather is lovely this afternoon in the garden")) {
		printf("SKIP recognition: no text-to-speech voice installed\n");
		g_skips++;
		return;
	}
	const QString grammar = "obs clip that, save replay";
	float conf = 0;
	QString err;
	QString m = VoiceTrigger::testWav(yes, grammar, 0.5f, &conf, &err);
	if (m.isEmpty() && err.startsWith("SAPI error")) {
		printf("SKIP recognition: no speech recognizer for this language (%s)\n", qPrintable(err));
		g_skips++;
		return;
	}
	printf("  'obs clip that' -> \"%s\" conf=%.2f\n", qPrintable(m), conf);
	CHECK(m.compare("obs clip that", Qt::CaseInsensitive) == 0, "phrase 1 recognized (got \"%s\" %.2f %s)",
	      qPrintable(m), conf, qPrintable(err));
	m = VoiceTrigger::testWav(alt, grammar, 0.5f, &conf, &err);
	printf("  'save replay'   -> \"%s\" conf=%.2f\n", qPrintable(m), conf);
	CHECK(m.compare("save replay", Qt::CaseInsensitive) == 0, "phrase 2 recognized (got \"%s\" %.2f)",
	      qPrintable(m), conf);
	m = VoiceTrigger::testWav(no, grammar, 0.65f, &conf, &err);
	printf("  unrelated speech -> \"%s\" best conf=%.2f\n", qPrintable(m), conf);
	CHECK(m.isEmpty(), "unrelated speech rejected at medium sensitivity (got \"%s\" %.2f)", qPrintable(m), conf);
	m = VoiceTrigger::testWav(yes, grammar, 1.01f, &conf, &err);
	CHECK(m.isEmpty(), "confidence above any score rejects");
}

static std::mutex g_hist_mtx;
static QStringList g_hist; // every status the callback reported, in order

static QStringList takeHistory()
{
	std::lock_guard<std::mutex> lk(g_hist_mtx);
	QStringList h = g_hist;
	g_hist.clear();
	return h;
}

// Opening the microphone (SetRecoState) can block for ~20 s on some machines and cannot be interrupted, so
// "the thread is gone" is only checked with a generous timeout; the properties that matter to the user
// (no Listening, no trigger after disabling, the UI thread never waits) are checked strictly.
static void lifecycleTests()
{
	std::atomic<int> phrases{0};
	auto onStatus = [](const QString &s) {
		std::lock_guard<std::mutex> lk(g_hist_mtx);
		g_hist << s;
	};
	auto onPhrase = [&](const QString &, float) { phrases++; };
	VoiceTrigger::Options on;
	on.enabled = true;
	VoiceTrigger::Options off = on;
	off.enabled = false;
	const int kExitMs = 40000;

	CHECK(VoiceTrigger::threadsAlive() == 0, "no thread before start");
	VoiceTrigger::Options disabled = off;
	VoiceTrigger::start(disabled, onPhrase, onStatus);
	CHECK(VoiceTrigger::threadsAlive() == 0, "starting disabled creates no thread");

	ULONGLONG t0 = GetTickCount64();
	VoiceTrigger::start(on, onPhrase, onStatus);
	CHECK(GetTickCount64() - t0 < 50, "start() returns immediately");
	CHECK(VoiceTrigger::threadsAlive() == 1, "one thread while enabled");
	const bool listening = waitFor(kExitMs, [] { return VoiceTrigger::statusText() == "Listening"; });
	printf("  status while enabled: %s\n", qPrintable(VoiceTrigger::statusText()));
	CHECK(listening || VoiceTrigger::statusText().startsWith("No microphone"), "reaches Listening (or reports no mic)");
	QStringList h = takeHistory();
	printf("  status history: %s\n", qPrintable(h.join(" -> ")));
	CHECK(h.size() >= 2 && h.first().startsWith("Starting"), "reports Starting before Listening");

	// reconfigure while running keeps a single worker
	VoiceTrigger::Options other = on;
	other.phrases = "save replay, clip it";
	VoiceTrigger::start(other, onPhrase, onStatus);
	Sleep(300);
	CHECK(VoiceTrigger::threadsAlive() == 1, "reconfigure reuses the thread (%d)", VoiceTrigger::threadsAlive());
	waitFor(kExitMs, [] { return VoiceTrigger::statusText() == "Listening"; });

	// the bug in Gemini's version: start() with enabled=false only set the status; the worker kept listening
	takeHistory();
	t0 = GetTickCount64();
	VoiceTrigger::start(off, onPhrase, onStatus);
	CHECK(GetTickCount64() - t0 < 50, "disabling never blocks the UI thread");
	CHECK(VoiceTrigger::statusText() == "Off", "status Off right after disabling");
	CHECK(waitFor(kExitMs, [] { return VoiceTrigger::threadsAlive() == 0; }), "worker exits after disabling (%d alive)",
	      VoiceTrigger::threadsAlive());
	h = takeHistory();
	CHECK(h == QStringList{"Off"}, "no status from the stopped worker after disabling (%s)", qPrintable(h.join(",")));

	// rapid toggling: non-blocking, the stale workers never report, and they all finish
	t0 = GetTickCount64();
	for (int i = 0; i < 25; i++) {
		VoiceTrigger::start(on, onPhrase, onStatus);
		VoiceTrigger::start(off, onPhrase, onStatus);
	}
	const ULONGLONG spent = GetTickCount64() - t0;
	CHECK(spent < 200, "50 start/stop calls are non-blocking (%llu ms)", spent);
	CHECK(VoiceTrigger::statusText() == "Off", "Off after toggling ends disabled");
	CHECK(waitFor(kExitMs, [] { return VoiceTrigger::threadsAlive() == 0; }), "all toggled workers finish (%d alive)",
	      VoiceTrigger::threadsAlive());
	h = takeHistory();
	CHECK(!h.contains("Listening"), "no stale worker ever reported Listening (%s)", qPrintable(h.join(",")));
	CHECK(VoiceTrigger::statusText() == "Off", "still Off after the stale workers finished");

	// shutdown is bounded even while the worker is still opening the microphone
	VoiceTrigger::start(on, onPhrase, onStatus);
	Sleep(100);
	ULONGLONG s0 = GetTickCount64();
	VoiceTrigger::stop(true);
	ULONGLONG sd = GetTickCount64() - s0;
	printf("  shutdown during startup took %llu ms\n", sd);
	CHECK(sd < 1300, "shutdown during startup is bounded (%llu ms)", sd);
	CHECK(VoiceTrigger::statusText() == "Off", "status Off after shutdown");

	// and fast once listening
	waitFor(kExitMs, [] { return VoiceTrigger::threadsAlive() == 0; });
	VoiceTrigger::start(on, onPhrase, onStatus);
	waitFor(kExitMs, [] { return VoiceTrigger::statusText() == "Listening"; });
	s0 = GetTickCount64();
	VoiceTrigger::stop(true);
	sd = GetTickCount64() - s0;
	printf("  shutdown while listening took %llu ms\n", sd);
	CHECK(sd < 300, "shutdown while listening is fast (%llu ms)", sd);
	CHECK(VoiceTrigger::threadsAlive() == 0, "thread finished within the shutdown wait");
	CHECK(phrases == 0, "no phrase callbacks without speech");
}

int main(int argc, char **argv)
{
	const QString dir = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QDir::tempPath();
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	recognitionTests(dir);
	lifecycleTests();
	CoUninitialize();
	printf("voice: %d checks, %d failures, %d skipped groups\n", g_checks, g_fails, g_skips);
	return g_fails ? 1 : 0;
}

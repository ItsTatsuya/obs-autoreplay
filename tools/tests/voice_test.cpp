// Voice trigger tests, on the exact gate + network the plugin uses live.
//   voice_test.exe units|speech|lifecycle <scratch dir> <model dir>
//       units: phrase -> subword units   speech: phrases spoken by Windows text-to-speech
//       lifecycle: start / reconfigure / disable / shutdown on the real microphone
//   voice_test.exe scan <model dir> <strict|normal|sensitive> <phrases> <file.wav>...
//       lists every hit in 16 kHz mono recordings, with the CPU time it took
//   voice_test.exe idle <model dir> <seconds>
//       CPU time used while listening on the real microphone
#include "../../plugin/src/voice.hpp"
#include <windows.h>
#include <sapi.h>
#include <QDir>
#include <atomic>
#include <cstdio>
#include <functional>
#include <mutex>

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

using VoiceTrigger::Sensitivity;

static double cpuSeconds()
{
	FILETIME c, e, k, u;
	GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
	auto s = [](FILETIME f) { return (((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime) / 1e7; };
	return s(k) + s(u);
}

static bool speakToWav(const QString &path, const wchar_t *text, long rate, bool female)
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
	if (SUCCEEDED(hr)) {
		voice->SetRate(rate);
		const std::wstring xml = std::wstring(L"<voice required=\"Gender=") + (female ? L"Female" : L"Male") + L"\">" +
					 text + L"</voice>";
		hr = voice->Speak(xml.c_str(), SPF_IS_XML, nullptr);
	}
	if (voice)
		voice->Release();
	if (stream) {
		stream->Close();
		stream->Release();
	}
	return SUCCEEDED(hr);
}

static bool waitFor(int ms, const std::function<bool()> &ok)
{
	const ULONGLONG end = GetTickCount64() + ms;
	while (GetTickCount64() < end) {
		if (ok())
			return true;
		Sleep(20);
	}
	return ok();
}

static VoiceTrigger::Options options(const QString &model, const QString &phrases = "obs clip that")
{
	VoiceTrigger::Options o;
	o.enabled = true;
	o.model_dir = model;
	o.phrases = phrases;
	return o;
}

static void unitTests(const QString &model)
{
	// expected values come from the reference tokenizer (sentencepiece) on the model's own bpe.model
	struct {
		const char *phrase;
		QStringList units;
	} cases[] = {
		{"obs clip that", {"_O _B _S _C LI P _THAT", "_O B V IOUS _C LI P _THAT"}},
		{"OBS CLIP THAT", {"_O _B _S _C LI P _THAT", "_O B V IOUS _C LI P _THAT"}},
		{"Save replay", {"_SA VE _RE P LA Y"}},
		{"GG", {"_G _G"}},
		{"that's insane!", {"_THAT ' S _IN S AN E"}},
		{"clip 30", {"_C LI P _THREE _ Z ER O"}},
	};
	for (const auto &c : cases) {
		QStringList got = VoiceTrigger::phraseUnits(c.phrase, model);
		for (QString &g : got)
			g.replace(QChar(0x2581), '_');
		CHECK(got == c.units, "units of '%s': %s", c.phrase, qPrintable(got.join(" / ")));
	}
	CHECK(VoiceTrigger::phraseUnits(QString::fromUtf8("héllo"), model).isEmpty(), "non-English letters are refused");
	CHECK(VoiceTrigger::phraseProblem("obs clip that, save my replay").isEmpty(), "good phrases have no warning");
	CHECK(VoiceTrigger::phraseProblem("clip").contains("Short"), "a short phrase is warned about");
	CHECK(VoiceTrigger::phraseProblem(QString::fromUtf8("héllo wörld again")).contains("Ignored"), "unusable phrase is named");
	CHECK(!VoiceTrigger::phraseProblem(" , ").isEmpty(), "no phrase is reported");
	CHECK(VoiceTrigger::migrateMicId("HKEY_LOCAL_MACHINE\\SOFTWARE\\X\\TokenEnums\\MMAudioIn\\{0.0.1.0}.{ab}") == "{0.0.1.0}.{ab}",
	      "1.5 microphone id is migrated");
	CHECK(VoiceTrigger::migrateMicId("{0.0.1.0}.{ab}") == "{0.0.1.0}.{ab}" && VoiceTrigger::migrateMicId("").isEmpty(),
	      "new microphone ids are kept");
	VoiceTrigger::Options bad = options("Z:/nowhere");
	CHECK(VoiceTrigger::testWav("x.wav", bad).error.size() > 0, "a missing file is an error");
}

static void speechTests(const QString &dir, const QString &model)
{
	struct {
		const wchar_t *text;
		int hits;
	} cases[] = {
		{L"O B S clip that", 1},
		{L"oh my god did you see that, O B S clip that", 1},
		{L"O B S clip that, that was insane", 1},
		{L"wait wait O B S clip that right now please", 1},
		{L"save my replay", 1},
		{L"go left, push them, I'm reloading, watch the flank", 0},
		{L"oh this clip is fine, that was close", 0},
		{L"lol that was so bad, clip the replay later", 0},
		{L"oh boy, slip back, cover me", 0},
		{L"he cannot go back after slam", 0},
		{L"why did I clip that", 0},
		{L"open O B S and check that", 0},
		{L"obviously that's not going to work", 0},
		{L"well, obviously he was behind me", 0},
	};
	const QString wav = dir + "/voice_case.wav";
	const VoiceTrigger::Options o = options(model, "obs clip that, save my replay");
	for (const auto &c : cases)
		for (bool female : {false, true})
			for (long rate : {-1L, 3L}) {
				if (!speakToWav(wav, c.text, rate, female)) {
					g_skips++;
					continue;
				}
				const VoiceTrigger::WavResult r = VoiceTrigger::testWav(wav, o);
				CHECK(r.error.isEmpty() && r.hits.size() == c.hits, "'%ls' (%s, rate %ld): %d hits %s", c.text,
				      female ? "female" : "male", rate, (int)r.hits.size(), qPrintable(r.error));
			}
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

static bool listening()
{
	return VoiceTrigger::statusText().startsWith("Listening");
}

static void lifecycleTests(const QString &model)
{
	auto onStatus = [](const QString &s) {
		std::lock_guard<std::mutex> lk(g_hist_mtx);
		g_hist << s;
	};
	auto onPhrase = [](const QString &) {};
	const VoiceTrigger::Options on = options(model);
	VoiceTrigger::Options off = on;
	off.enabled = false;
	const int kMs = 8000;

	VoiceTrigger::start(off, onPhrase, onStatus);
	CHECK(VoiceTrigger::threadsAlive() == 0, "starting disabled creates no thread");
	if (VoiceTrigger::microphones().isEmpty()) {
		printf("SKIP lifecycle: no microphone\n");
		g_skips++;
		return;
	}
	ULONGLONG t0 = GetTickCount64();
	VoiceTrigger::start(on, onPhrase, onStatus);
	CHECK(GetTickCount64() - t0 < 50, "start() returns immediately");
	CHECK(waitFor(kMs, listening), "reaches Listening (%s)", qPrintable(VoiceTrigger::statusText()));
	printf("  listening after %llu ms: %s\n", GetTickCount64() - t0, qPrintable(VoiceTrigger::statusText()));
	QStringList h = takeHistory();
	CHECK(h.size() >= 2 && h.first().startsWith("Starting"), "reports Starting before Listening");

	VoiceTrigger::Options other = on;
	other.phrases = "save my replay";
	VoiceTrigger::start(other, onPhrase, onStatus);
	CHECK(waitFor(kMs, [] { std::lock_guard<std::mutex> lk(g_hist_mtx); return g_hist.size() >= 2 && listening(); }),
	      "listens again after a change");
	CHECK(VoiceTrigger::threadsAlive() == 1, "a change reuses the thread (%d)", VoiceTrigger::threadsAlive());
	other.phrases = QString::fromUtf8("ñ");
	VoiceTrigger::start(other, onPhrase, onStatus);
	CHECK(waitFor(kMs, [] { return VoiceTrigger::statusText() == "No usable phrase"; }), "unusable phrase is reported");
	VoiceTrigger::start(on, onPhrase, onStatus);
	CHECK(waitFor(kMs, listening), "recovers from an unusable phrase");

	takeHistory();
	t0 = GetTickCount64();
	VoiceTrigger::start(off, onPhrase, onStatus);
	CHECK(GetTickCount64() - t0 < 50, "disabling never blocks the UI thread");
	CHECK(VoiceTrigger::statusText() == "Off", "status Off right after disabling");
	CHECK(waitFor(kMs, [] { return VoiceTrigger::threadsAlive() == 0; }), "worker exits after disabling");
	h = takeHistory();
	CHECK(h == QStringList{"Off"}, "no status from the stopped worker (%s)", qPrintable(h.join(",")));

	t0 = GetTickCount64();
	for (int i = 0; i < 25; i++) {
		VoiceTrigger::start(on, onPhrase, onStatus);
		VoiceTrigger::start(off, onPhrase, onStatus);
	}
	CHECK(GetTickCount64() - t0 < 200, "50 start/stop calls are non-blocking");
	CHECK(waitFor(kMs * 2, [] { return VoiceTrigger::threadsAlive() == 0; }), "all toggled workers finish");
	h = takeHistory();
	CHECK(h.filter("Listening").isEmpty() && VoiceTrigger::statusText() == "Off", "stale workers never report");

	for (int warm : {30, 1500}) { // while loading, and while listening
		VoiceTrigger::start(on, onPhrase, onStatus);
		Sleep(warm);
		t0 = GetTickCount64();
		VoiceTrigger::stop(true);
		const ULONGLONG ms = GetTickCount64() - t0;
		CHECK(ms < 1700, "shutdown is bounded (%llu ms)", ms);
		printf("  shutdown %d ms after start took %llu ms\n", warm, ms);
		CHECK(waitFor(kMs, [] { return VoiceTrigger::threadsAlive() == 0; }), "thread finished");
	}

	const auto mics = VoiceTrigger::microphones();
	VoiceTrigger::Options chosen = on;
	chosen.mic_id = mics.first().id;
	VoiceTrigger::start(chosen, onPhrase, onStatus);
	waitFor(kMs, listening);
	CHECK(VoiceTrigger::statusText() == "Listening on " + mics.first().name, "listens on the chosen microphone (%s)",
	      qPrintable(VoiceTrigger::statusText()));
	chosen.mic_id = "{0.0.1.00000000}.{00000000-0000-0000-0000-000000000000}";
	VoiceTrigger::start(chosen, onPhrase, onStatus);
	CHECK(waitFor(kMs, [] { return VoiceTrigger::statusText().contains("not connected"); }),
	      "falls back to the default microphone (%s)", qPrintable(VoiceTrigger::statusText()));
	VoiceTrigger::stop(true);
}

int main(int argc, char **argv)
{
	SetConsoleOutputCP(CP_UTF8);
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	auto arg = [&](int i) { return i < argc ? QString::fromLocal8Bit(argv[i]) : QString(); };
	const QString mode = arg(1);
	if (mode == "scan") {
		VoiceTrigger::Options o = options(arg(2), arg(4));
		o.sensitivity = arg(3) == "strict"      ? Sensitivity::Strict
				: arg(3) == "sensitive" ? Sensitivity::Sensitive
							: Sensitivity::Normal;
		int files = 0, hits = 0;
		double audio = 0, active = 0;
		const double cpu0 = cpuSeconds();
		for (int i = 5; i < argc; i++) {
			const VoiceTrigger::WavResult r = VoiceTrigger::testWav(arg(i), o);
			files++;
			hits += (int)r.hits.size();
			audio += r.seconds;
			active += r.active_seconds;
			QStringList at;
			for (const auto &h : r.hits)
				at << QString::number(h.at, 'f', 1);
			if (!at.isEmpty() || !r.error.isEmpty())
				printf("  %s: %s%s\n", qPrintable(arg(i)), qPrintable(at.join(" ")), qPrintable(r.error));
		}
		printf("%d files, %d hits, %.0f s audio, network awake %.0f %%, CPU %.2f %% of one core\n", files, hits, audio,
		       100 * active / audio, 100 * (cpuSeconds() - cpu0) / audio);
		return 0;
	}
	if (mode == "idle") {
		VoiceTrigger::start(options(arg(2)), [](const QString &) {}, [](const QString &) {});
		waitFor(20000, listening);
		Sleep(1000);
		const double c0 = cpuSeconds();
		const ULONGLONG t0 = GetTickCount64();
		Sleep(arg(3).toInt() * 1000);
		printf("%s: CPU %.3f %% of one core\n", qPrintable(VoiceTrigger::statusText()),
		       100 * (cpuSeconds() - c0) / ((GetTickCount64() - t0) / 1000.0));
		VoiceTrigger::stop(true);
		return 0;
	}
	if (mode == "units")
		unitTests(arg(3));
	else if (mode == "speech")
		speechTests(arg(2), arg(3));
	else
		lifecycleTests(arg(3));
	CoUninitialize();
	printf("voice %s: %d checks, %d failures, %d skipped\n", qPrintable(mode), g_checks, g_fails, g_skips);
	return g_fails ? 1 : 0;
}

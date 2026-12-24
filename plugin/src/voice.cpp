#include "voice.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <QFile>
#include <QHash>
#include <QMutex>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <thread>
#include <utility>
#include <vector>
#include "c-api.h" // sherpa-onnx

#pragma comment(lib, "ole32.lib")

namespace VoiceTrigger {
namespace {

constexpr int kRate = 16000;

// ------------------------------------------------------------------ phrases -> network units

// Words said as letters ("OBS", "GG"): written in capitals, without a vowel, or "obs" itself.
bool saidAsLetters(const QString &word)
{
	if (word.size() < 2 || word.size() > 5)
		return false;
	bool upper = true, vowel = false;
	for (QChar c : word) {
		if (!c.isLetter() || c.unicode() >= 128)
			return false;
		upper = upper && c.isUpper();
		vowel = vowel || QStringLiteral("aeiouy").contains(c.toLower());
	}
	return upper || !vowel || word.compare(QStringLiteral("obs"), Qt::CaseInsensitive) == 0;
}

// The ways a phrase may be pronounced, in the upper-case letters-only spelling the network knows. Empty when it
// holds something that cannot be spelled that way.
QStringList spokenForms(const QString &phrase)
{
	static const char *digits[] = {"ZERO", "ONE", "TWO", "THREE", "FOUR", "FIVE", "SIX", "SEVEN", "EIGHT", "NINE"};
	QStringList forms{QString()};
	auto append = [&forms](const QStringList &ways) {
		QStringList next;
		for (const QString &f : forms)
			for (const QString &w : ways)
				next << (f.isEmpty() ? w : f + ' ' + w);
		forms = next;
	};
	// all-capitals phrases are just shouted, not a row of abbreviations
	const bool shouted = phrase.contains(' ') && phrase == phrase.toUpper();
	for (const QString &word : phrase.split(' ', Qt::SkipEmptyParts)) {
		if (saidAsLetters(shouted ? word.toLower() : word)) {
			QStringList ways{QStringList(word.toUpper().split(QString(), Qt::SkipEmptyParts)).join(' ')};
			// "O-B-S" at talking speed runs together into "obviess", which the network writes as OBVIOUS.
			// In real recordings that is how it is said nearly every time.
			if (word.compare(QStringLiteral("obs"), Qt::CaseInsensitive) == 0)
				ways << QStringLiteral("OBVIOUS");
			append(ways);
			continue;
		}
		QString out;
		for (QChar c : word) {
			const ushort u = c.toUpper().unicode();
			if (u >= '0' && u <= '9')
				out += ' ' + QString::fromLatin1(digits[u - '0']) + ' ';
			else if ((u >= 'A' && u <= 'Z') || u == '\'')
				out += QChar(u);
			else if (u == 0x2019)
				out += '\'';
			else if (u == '-')
				out += ' ';
			else if (u != '!' && u != '?' && u != '.')
				return {};
		}
		out = out.simplified();
		if (!out.isEmpty())
			append({out});
	}
	if (forms.first().isEmpty())
		return {};
	return forms;
}

// "OBS clip that" said fast or shouted runs together until the "clip" is gone. Of 23 real attempts recorded while
// playing, 5 were heard as one of these and nothing else, whatever the sensitivity. They are close to normal words
// ("obviously that's..."), so each one needs more certainty than the phrase itself and only counts before a pause.
struct SlurredForm {
	QString spoken;
	float threshold;
};
QList<SlurredForm> slurredForms(const QString &spoken, Sensitivity level)
{
	const QString clear = QStringLiteral("OBVIOUS CLIP THAT");
	if (level == Sensitivity::Strict || !spoken.contains(clear))
		return {};
	const bool eager = level == Sensitivity::Sensitive;
	QList<SlurredForm> out;
	for (const auto &[text, threshold] : {std::pair{"OBVIOUSLY THAT", eager ? 0.35f : 0.5f},
					      std::pair{"OBVIOUS GOOD THAT", eager ? 0.25f : 0.35f},
					      std::pair{"OBVIOUS GIVE THAT", eager ? 0.25f : 0.35f}})
		out.append({QString(spoken).replace(clear, QLatin1String(text)), threshold});
	return out;
}

QStringList splitPhrases(const QString &raw)
{
	QStringList out;
	for (const QString &part : raw.split(',', Qt::SkipEmptyParts)) {
		const QString t = part.simplified();
		if (!t.isEmpty() && !out.contains(t, Qt::CaseInsensitive))
			out.append(t);
	}
	return out;
}

// The network's subword units with their log probabilities; splits text into the most probable sequence.
class Units {
public:
	bool load(const QString &dir)
	{
		QFile f(dir + "/pieces.txt");
		if (!f.open(QIODevice::ReadOnly))
			return false;
		for (const QByteArray &line : f.readAll().split('\n')) {
			const int sp = (int)line.lastIndexOf(' ');
			if (sp <= 0)
				continue;
			const QString piece = QString::fromUtf8(line.left(sp));
			score_.insert(piece, line.mid(sp + 1).trimmed().toFloat());
			longest_ = std::max(longest_, (int)piece.size());
		}
		return !score_.isEmpty();
	}
	QStringList split(const QString &spoken) const
	{
		const QChar space(0x2581);
		QString t = space + spoken;
		t.replace(' ', space);
		const int n = (int)t.size();
		std::vector<float> best(n + 1, -1e9f);
		std::vector<int> from(n + 1, -1);
		best[0] = 0.0f;
		for (int i = 0; i < n; i++) {
			if (best[i] <= -1e9f)
				continue;
			for (int len = 1; len <= longest_ && i + len <= n; len++) {
				const auto it = score_.constFind(t.mid(i, len));
				if (it != score_.constEnd() && best[i] + it.value() > best[i + len]) {
					best[i + len] = best[i] + it.value();
					from[i + len] = i;
				}
			}
		}
		QStringList out;
		for (int i = n; i > 0; i = from[i]) {
			if (from[i] < 0)
				return {};
			out.prepend(t.mid(from[i], i - from[i]));
		}
		return out;
	}

private:
	QHash<QString, float> score_;
	int longest_ = 0;
};

// ------------------------------------------------------------------ level gate + network

// Feeds 16 kHz mono audio to the network, but only while somebody is talking. Every burst of speech starts from a
// clean state: the network was trained on short utterances and misses phrases after minutes of continuous audio.
class Spotter {
public:
	~Spotter()
	{
		endStream();
		if (kws_)
			SherpaOnnxDestroyKeywordSpotter(kws_);
	}

	// Returns an error for the user, or empty.
	QString load(const Options &o)
	{
		phrases_ = splitPhrases(o.phrases);
		Units units;
		for (const char *f : {"encoder.onnx", "decoder.onnx", "joiner.onnx", "tokens.txt"})
			if (!QFile::exists(o.model_dir + '/' + f))
				return QStringLiteral("Voice model missing, reinstall AutoReplay");
		if (!units.load(o.model_dir))
			return QStringLiteral("Voice model missing, reinstall AutoReplay");
		QStringList lines;
		auto listenFor = [&](int phrase, const QString &spoken, const QString &tuning, const char *kind) {
			const QStringList u = units.split(spoken);
			if (!u.isEmpty()) // the tag after @ comes back with a hit; it must be unique per line
				lines << u.join(' ') + tuning + QStringLiteral(" @%1_%2_%3").arg(phrase).arg(lines.size()).arg(kind);
		};
		for (int i = 0; i < phrases_.size(); i++)
			for (const QString &form : spokenForms(phrases_[i])) {
				listenFor(i, form, QString(), "clear");
				for (const SlurredForm &s : slurredForms(form, o.sensitivity)) // :bonus #threshold
					listenFor(i, s.spoken, QStringLiteral(" :0.5 #%1").arg(s.threshold), "slurred");
			}
		if (lines.isEmpty())
			return QStringLiteral("No usable phrase");

		const QByteArray enc = (o.model_dir + "/encoder.onnx").toUtf8(), dec = (o.model_dir + "/decoder.onnx").toUtf8(),
				 join = (o.model_dir + "/joiner.onnx").toUtf8(), tok = (o.model_dir + "/tokens.txt").toUtf8(),
				 kw = lines.join('\n').toUtf8();
		SherpaOnnxKeywordSpotterConfig c = {};
		c.feat_config.sample_rate = kRate;
		c.feat_config.feature_dim = 80;
		c.model_config.transducer.encoder = enc.constData();
		c.model_config.transducer.decoder = dec.constData();
		c.model_config.transducer.joiner = join.constData();
		c.model_config.tokens = tok.constData();
		c.model_config.num_threads = 1; // runs on the calling thread, no pool
		c.model_config.provider = "cpu";
		c.max_active_paths = 8;
		c.num_trailing_blanks = 1;
		// The bonus keeps a phrase in the search when its words are slurred. Measured on real game chat: all
		// three stay silent on ordinary talk; Normal also rejects near misses ("clip that"), Sensitive copes
		// better with a noisy room.
		c.keywords_score = o.sensitivity == Sensitivity::Strict ? 0.5f
				   : o.sensitivity == Sensitivity::Sensitive ? 2.0f
									 : 1.0f;
		c.keywords_threshold = o.sensitivity == Sensitivity::Strict ? 0.35f
				       : o.sensitivity == Sensitivity::Sensitive ? 0.10f
									 : 0.25f;
		c.keywords_buf = kw.constData();
		c.keywords_buf_size = (int32_t)kw.size();
		kws_ = SherpaOnnxCreateKeywordSpotter(&c);
		return kws_ ? QString() : QStringLiteral("Voice model failed to load");
	}

	// Calls onHit(phrase) for every phrase found.
	template <class Fn> void feed(const float *x, int n, Fn &&onHit)
	{
		while (n > 0) {
			const int take = std::min(n, kFrame - fill_);
			std::copy(x, x + take, frame_ + fill_);
			fill_ += take;
			x += take;
			n -= take;
			if (fill_ == kFrame) {
				fill_ = 0;
				frame(onHit);
			}
		}
	}

	// The device went away or the audio ended: look at what is still pending.
	template <class Fn> void flush(Fn &&onHit)
	{
		if (stream_)
			finish(onHit);
	}

	bool active() const { return stream_ != nullptr; }
	float lastDb() const { return db_; }
	double activeSeconds() const { return (double)fed_ / kRate; }

private:
	static constexpr int kFrame = kRate / 50;       // 20 ms
	static constexpr int kPreroll = 20;             // frames kept from before speech was noticed (0.4 s)
	static constexpr int kHang = 40;                // quiet frames that end a burst (0.8 s)
	static constexpr int kBatch = kRate / 10;       // samples handed over at once
	static constexpr int kHistory = kRate * 3 / 2;  // audio repeated after a forced restart
	static constexpr int kPause = 8;                // quiet frames that count as a pause (0.16 s)
	static constexpr int kPauseWait = 20;           // frames a slurred phrase waits for that pause (0.4 s)
	static constexpr int kMaxBurst = 50 * 20;       // frames before a restart in never-ending sound (20 s)

	template <class Fn> void frame(Fn &&onHit)
	{
		double e = 0.0;
		for (float v : frame_)
			e += (double)v * v;
		db_ = (float)(10.0 * std::log10(e / kFrame + 1e-10));
		const bool loud = db_ > std::max(floor_ + 9.0f, -62.0f);
		// the noise floor drops quickly and rises slowly, even slower while it is loud
		floor_ += (db_ < floor_ ? 0.2f : loud ? 0.0008f : 0.02f) * (db_ - floor_);
		floor_ = std::max(floor_, -80.0f);
		loudRun_ = loud ? loudRun_ + 1 : 0;
		quietRun_ = loud ? 0 : quietRun_ + 1;

		history_.insert(history_.end(), frame_, frame_ + kFrame);
		if ((int)history_.size() > kHistory * 2) // trimmed in bulk, not on every frame
			history_.erase(history_.begin(), history_.end() - kHistory);

		if (waiting_ >= 0) { // a slurred phrase: real when a pause follows, part of a sentence otherwise
			if (quietRun_ >= kPause)
				onHit(phrases_[std::exchange(waiting_, -1)]);
			else if (--waitFrames_ <= 0)
				waiting_ = -1;
		}
		if (!stream_) {
			if (loudRun_ >= 3)
				begin((kPreroll + 3) * kFrame);
			return;
		}
		pending_.insert(pending_.end(), frame_, frame_ + kFrame);
		burst_++;
		if ((int)pending_.size() >= kBatch)
			decode(onHit);
		if (quietRun_ > kHang) {
			finish(onHit);
		} else if (burst_ >= kMaxBurst) { // music or noise that never stops: fresh state, no gap
			decode(onHit);
			endStream();
			begin(kHistory);
		}
	}

	void begin(int samples)
	{
		stream_ = SherpaOnnxCreateKeywordStream(kws_);
		const size_t take = std::min(history_.size(), (size_t)samples);
		pending_.assign(history_.end() - (ptrdiff_t)take, history_.end());
		burst_ = 0;
	}

	template <class Fn> void finish(Fn &&onHit)
	{
		pending_.insert(pending_.end(), kRate / 2, 0.0f); // pushes the last words through the network
		decode(onHit);
		endStream();
	}

	void endStream()
	{
		if (stream_)
			SherpaOnnxDestroyOnlineStream(stream_);
		stream_ = nullptr;
		pending_.clear();
	}

	template <class Fn> void decode(Fn &&onHit)
	{
		if (!stream_)
			return;
		fed_ += (int64_t)pending_.size();
		SherpaOnnxOnlineStreamAcceptWaveform(stream_, kRate, pending_.data(), (int32_t)pending_.size());
		pending_.clear();
		while (SherpaOnnxIsKeywordStreamReady(kws_, stream_)) {
			SherpaOnnxDecodeKeywordStream(kws_, stream_);
			const SherpaOnnxKeywordResult *r = SherpaOnnxGetKeywordResult(kws_, stream_);
			if (!r)
				continue;
			if (r->keyword && *r->keyword) {
				const QList<QByteArray> tag = QByteArray(r->keyword).split('_');
				const int idx = tag.first().toInt();
				const bool slurred = tag.last() == "slurred" && quietRun_ < kPause;
				SherpaOnnxResetKeywordStream(kws_, stream_);
				history_.clear(); // a restart must not find the same words again
				if (idx >= 0 && idx < phrases_.size()) {
					waiting_ = slurred ? idx : -1;
					waitFrames_ = kPauseWait;
					if (!slurred)
						onHit(phrases_[idx]);
				}
			}
			SherpaOnnxDestroyKeywordResult(r);
		}
	}

	const SherpaOnnxKeywordSpotter *kws_ = nullptr;
	const SherpaOnnxOnlineStream *stream_ = nullptr;
	QStringList phrases_;
	float frame_[kFrame] = {};
	int fill_ = 0;
	std::vector<float> history_, pending_;
	float floor_ = -60.0f, db_ = -100.0f;
	int loudRun_ = 0, quietRun_ = 0, burst_ = 0;
	int waiting_ = -1, waitFrames_ = 0; // phrase waiting for a pause to be confirmed, -1 = none
	int64_t fed_ = 0;
};

// ------------------------------------------------------------------ microphone

template <class T> void safeRelease(T *&p)
{
	if (p) {
		p->Release();
		p = nullptr;
	}
}

IMMDeviceEnumerator *deviceEnumerator()
{
	IMMDeviceEnumerator *en = nullptr;
	CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
			 reinterpret_cast<void **>(&en));
	return en;
}

QString deviceId(IMMDevice *dev)
{
	LPWSTR id = nullptr;
	QString out;
	if (dev && SUCCEEDED(dev->GetId(&id)) && id)
		out = QString::fromWCharArray(id);
	CoTaskMemFree(id);
	return out;
}

QString deviceName(IMMDevice *dev)
{
	IPropertyStore *ps = nullptr;
	QString out;
	if (dev && SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps)) && ps) {
		PROPVARIANT v;
		PropVariantInit(&v);
		if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR && v.pwszVal)
			out = QString::fromWCharArray(v.pwszVal);
		PropVariantClear(&v);
	}
	safeRelease(ps);
	return out;
}

QString defaultMicId(IMMDeviceEnumerator *en)
{
	IMMDevice *dev = nullptr;
	QString id;
	if (en && SUCCEEDED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &dev)))
		id = deviceId(dev);
	safeRelease(dev);
	return id;
}

// Shared-mode capture, converted by Windows to 16 kHz mono. Polled a few times a second from a large buffer, so
// the thread does not wake for every 10 ms audio packet.
class Capture {
public:
	~Capture() { close(); }

	bool open(IMMDeviceEnumerator *en, const QString &wanted)
	{
		close();
		IMMDevice *dev = nullptr;
		if (!wanted.isEmpty() && SUCCEEDED(en->GetDevice(reinterpret_cast<LPCWSTR>(wanted.utf16()), &dev))) {
			DWORD st = 0;
			if (FAILED(dev->GetState(&st)) || st != DEVICE_STATE_ACTIVE)
				safeRelease(dev);
		}
		fallback = !wanted.isEmpty() && !dev;
		if (!dev && FAILED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &dev)))
			return false;
		id = deviceId(dev);
		name = deviceName(dev);
		WAVEFORMATEX f = {WAVE_FORMAT_IEEE_FLOAT, 1, kRate, kRate * 4, 4, 32, 0};
		HRESULT hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&client_));
		if (SUCCEEDED(hr))
			hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED,
						 AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
						 20000000 /* 2 s */, 0, &f, nullptr);
		if (SUCCEEDED(hr))
			hr = client_->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void **>(&cap_));
		if (SUCCEEDED(hr))
			hr = client_->Start();
		denied = hr == E_ACCESSDENIED;
		safeRelease(dev);
		if (FAILED(hr))
			close();
		return SUCCEEDED(hr);
	}

	// Hands every waiting packet to fn(samples, count); false when the device is gone.
	template <class Fn> bool read(Fn &&fn)
	{
		for (;;) {
			BYTE *data = nullptr;
			UINT32 n = 0;
			DWORD flags = 0;
			const HRESULT hr = cap_->GetBuffer(&data, &n, &flags, nullptr, nullptr);
			if (hr == AUDCLNT_S_BUFFER_EMPTY)
				return true;
			if (FAILED(hr))
				return false;
			if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
				silence_.assign(n, 0.0f);
				fn(silence_.data(), (int)n);
			} else {
				fn(reinterpret_cast<const float *>(data), (int)n);
			}
			cap_->ReleaseBuffer(n);
		}
	}

	void close()
	{
		if (client_)
			client_->Stop();
		safeRelease(cap_);
		safeRelease(client_);
	}

	QString id, name;
	bool fallback = false; // the chosen microphone is not there; this is the Windows default
	bool denied = false;   // blocked by the Windows privacy settings

private:
	IAudioClient *client_ = nullptr;
	IAudioCaptureClient *cap_ = nullptr;
	std::vector<float> silence_;
};

// ------------------------------------------------------------------ worker thread

// Each thread owns its stop flag and events, so a thread that is still winding down can never be mistaken for, or
// revived by, a newer one.
struct Worker {
	std::atomic<bool> stop{false};
	std::atomic<bool> reconfig{false};
	HANDLE wake = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	~Worker()
	{
		if (wake)
			CloseHandle(wake);
		if (done)
			CloseHandle(done);
	}
	bool interrupted() const { return stop.load() || reconfig.load(); }
};

QMutex g_state_mtx; // guards everything below except g_worker / g_retired (UI thread only)
Options g_opts;
QString g_status = QStringLiteral("Off");
std::function<void(const QString &)> g_on_phrase;
std::function<void(const QString &)> g_on_status;
std::function<void(const QString &, const QString &)> g_on_ignored;

std::shared_ptr<Worker> g_worker;               // the live thread, if any
std::vector<std::shared_ptr<Worker>> g_retired; // stopped threads that may still be finishing
std::atomic<int> g_alive{0};                    // worker threads not yet finished
std::atomic<float> g_level{0.0f};
std::atomic<bool> g_speech{false};

// Status updates from a stopped worker are dropped so they cannot overwrite the newer state.
void setStatus(const Worker *w, const QString &s)
{
	std::function<void(const QString &)> cb;
	{
		QMutexLocker lk(&g_state_mtx);
		if ((w && w->stop.load()) || g_status == s)
			return;
		g_status = s;
		cb = g_on_status;
	}
	if (cb)
		cb(s);
}

// Games come first: the lowest background priority, and Windows is told to prefer efficiency cores / clocks.
void becomeBackgroundThread()
{
	SetThreadDescription(GetCurrentThread(), L"AutoReplay voice trigger");
	THREAD_POWER_THROTTLING_STATE t = {};
	t.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
	t.ControlMask = t.StateMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
	SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &t, sizeof(t));
	SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
}

void report(Worker &w, const QString &phrase, const QString &ignoredWhy)
{
	std::function<void(const QString &)> onPhrase;
	std::function<void(const QString &, const QString &)> onIgnored;
	{
		QMutexLocker lk(&g_state_mtx);
		if (w.stop.load())
			return;
		onPhrase = g_on_phrase;
		onIgnored = g_on_ignored;
	}
	if (ignoredWhy.isEmpty()) {
		if (onPhrase)
			onPhrase(phrase);
	} else if (onIgnored) {
		onIgnored(phrase, ignoredWhy);
	}
}

// Listens until the options change, the thread is stopped or the microphone has to be reopened.
void listen(Worker &w, const Options &opts, Spotter &spot, Capture &cap, IMMDeviceEnumerator *en, ULONGLONG &lastTrigger)
{
	const QString listening =
		cap.fallback ? QStringLiteral("Listening on %1 (the selected microphone is not connected)").arg(cap.name)
			     : QStringLiteral("Listening on %1").arg(cap.name);
	const QString silent = QStringLiteral("No sound from %1 (muted?)").arg(cap.name);
	setStatus(&w, listening);
	auto onHit = [&](const QString &phrase) {
		const ULONGLONG now = GetTickCount64();
		if (lastTrigger && now - lastTrigger < (ULONGLONG)opts.cooldown_sec * 1000ULL) {
			report(w, phrase, QStringLiteral("cooldown"));
			return;
		}
		lastTrigger = now;
		report(w, phrase, QString());
	};
	ULONGLONG lastSound = GetTickCount64(), lastDeviceCheck = lastSound;
	while (WaitForSingleObject(w.wake, 100) == WAIT_TIMEOUT) {
		bool sound = false;
		float peak = 0.0f;
		const bool ok = cap.read([&](const float *x, int n) {
			for (int i = 0; i < n; i++)
				peak = std::max(peak, std::fabs(x[i]));
			spot.feed(x, n, onHit);
		});
		sound = peak > 0.00001f;
		// -60..-6 dB on the meter
		const float db = 20.0f * std::log10(peak + 1e-6f);
		g_level.store(std::clamp((db + 60.0f) / 54.0f, 0.0f, 1.0f));
		g_speech.store(spot.active());
		if (!ok)
			break; // unplugged or its format changed
		const ULONGLONG now = GetTickCount64();
		if (sound)
			lastSound = now;
		setStatus(&w, now - lastSound > 10000 ? silent : listening);
		if (now - lastDeviceCheck > 3000) {
			lastDeviceCheck = now;
			if (opts.mic_id.isEmpty() || cap.fallback) { // follow the Windows default device
				const QString def = defaultMicId(en);
				if (!def.isEmpty() && def != cap.id)
					break;
			}
			if (cap.fallback) { // the chosen microphone may be back
				IMMDevice *dev = nullptr;
				DWORD st = 0;
				const bool back = SUCCEEDED(en->GetDevice(reinterpret_cast<LPCWSTR>(opts.mic_id.utf16()), &dev)) &&
						  SUCCEEDED(dev->GetState(&st)) && st == DEVICE_STATE_ACTIVE;
				safeRelease(dev);
				if (back)
					break;
			}
		}
	}
	g_level.store(0.0f);
	g_speech.store(false);
	if (!w.interrupted())
		spot.flush(onHit);
}

void workerMain(std::shared_ptr<Worker> w)
{
	const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	{
		IMMDeviceEnumerator *en = deviceEnumerator();
		ULONGLONG lastTrigger = 0;
		bool background = false;
		while (!w->stop.load()) {
			Options opts;
			w->reconfig.store(false);
			ResetEvent(w->wake);
			{
				QMutexLocker lk(&g_state_mtx);
				opts = g_opts;
			}
			if (w->stop.load())
				break; // the stop's wake-up may just have been reset
			setStatus(w.get(), QString::fromUtf8("Starting…"));
			Spotter spot;
			const QString err = en ? spot.load(opts) : QStringLiteral("Windows audio is not available");
			if (!background) { // loading runs at normal speed, listening does not
				becomeBackgroundThread();
				background = true;
			}
			if (!err.isEmpty()) {
				setStatus(w.get(), err);
				if (!w->interrupted())
					WaitForSingleObject(w->wake, INFINITE);
				continue;
			}
			while (!w->interrupted()) {
				Capture cap;
				if (cap.open(en, opts.mic_id)) {
					listen(*w, opts, spot, cap, en, lastTrigger);
				} else {
					setStatus(w.get(), cap.denied ? QStringLiteral("Microphone blocked in Windows privacy settings")
								      : QStringLiteral("No microphone available"));
					WaitForSingleObject(w->wake, 5000);
				}
			}
		}
		safeRelease(en);
	}
	if (SUCCEEDED(coHr))
		CoUninitialize();
	g_alive--;
	SetEvent(w->done);
}

// Signals the live worker to stop and moves it to g_retired; does not wait. UI thread.
void retireWorker()
{
	if (!g_worker)
		return;
	{
		QMutexLocker lk(&g_state_mtx); // after this, the worker can no longer pick up a callback
		g_worker->stop.store(true);
	}
	SetEvent(g_worker->wake);
	g_retired.push_back(std::move(g_worker));
	g_worker.reset();
}

void pruneRetired()
{
	std::erase_if(g_retired, [](const auto &w) { return WaitForSingleObject(w->done, 0) == WAIT_OBJECT_0; });
}

} // namespace

void start(const Options &opts, std::function<void(const QString &)> onPhrase,
	   std::function<void(const QString &)> onStatus,
	   std::function<void(const QString &, const QString &)> onIgnored)
{
	{
		QMutexLocker lk(&g_state_mtx);
		g_opts = opts;
		g_on_phrase = std::move(onPhrase);
		g_on_status = std::move(onStatus);
		g_on_ignored = std::move(onIgnored);
	}
	pruneRetired();
	if (!opts.enabled) {
		stop();
		return;
	}
	if (g_worker) { // already listening: pick up the new options
		g_worker->reconfig.store(true);
		SetEvent(g_worker->wake);
		return;
	}
	auto w = std::make_shared<Worker>();
	if (!w->wake || !w->done) {
		setStatus(nullptr, QStringLiteral("Voice trigger failed to start"));
		return;
	}
	g_worker = w;
	g_alive++;
	std::thread(workerMain, std::move(w)).detach(); // lifetime is tracked with Worker::done instead
}

void stop(bool forShutdown)
{
	retireWorker();
	setStatus(nullptr, QStringLiteral("Off"));
	if (!forShutdown) {
		pruneRetired();
		return;
	}
	{
		QMutexLocker lk(&g_state_mtx);
		g_on_phrase = nullptr;
		g_on_status = nullptr;
		g_on_ignored = nullptr;
	}
	// The module is about to be unloaded, so no thread may still be running its code. An audio driver can stall;
	// wait a bounded time so OBS still exits quickly, and if a thread is stuck, pin the module in memory so that
	// thread can never execute unmapped code.
	const ULONGLONG deadline = GetTickCount64() + 1500;
	bool stuck = false;
	for (const auto &w : g_retired) {
		const ULONGLONG now = GetTickCount64();
		if (WaitForSingleObject(w->done, now >= deadline ? 0 : (DWORD)(deadline - now)) != WAIT_OBJECT_0)
			stuck = true;
	}
	if (stuck) {
		HMODULE self = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
				   reinterpret_cast<LPCWSTR>(&workerMain), &self);
	}
	g_retired.clear(); // a stuck thread keeps its Worker alive through its own shared_ptr
}

QVector<Microphone> microphones()
{
	QVector<Microphone> out;
	const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED); // S_FALSE / RPC_E_CHANGED_MODE are fine
	IMMDeviceEnumerator *en = deviceEnumerator();
	IMMDeviceCollection *col = nullptr;
	UINT n = 0;
	if (en && SUCCEEDED(en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col)) && SUCCEEDED(col->GetCount(&n)))
		for (UINT i = 0; i < n; i++) {
			IMMDevice *dev = nullptr;
			if (SUCCEEDED(col->Item(i, &dev))) {
				const QString id = deviceId(dev), name = deviceName(dev);
				out.append({id, name.isEmpty() ? id : name});
			}
			safeRelease(dev);
		}
	safeRelease(col);
	safeRelease(en);
	if (SUCCEEDED(coHr))
		CoUninitialize();
	return out;
}

QString migrateMicId(const QString &saved)
{
	return saved.startsWith(QLatin1String("HKEY_")) ? saved.section('\\', -1) : saved;
}

QString phraseProblem(const QString &raw)
{
	const QStringList phrases = splitPhrases(raw);
	if (phrases.isEmpty())
		return QStringLiteral("Enter at least one phrase.");
	QStringList bad, brief;
	for (const QString &p : phrases) {
		const QStringList forms = spokenForms(p);
		if (forms.isEmpty())
			bad << p;
		else if (QString(forms.first()).remove(' ').size() < 9)
			brief << p;
	}
	if (!bad.isEmpty())
		return QStringLiteral("Only English words and numbers can be recognized. Ignored: %1").arg(bad.join(", "));
	if (!brief.isEmpty())
		return QStringLiteral("Short phrases are easily said by accident: %1. Three words or more work best.")
			.arg(brief.join(", "));
	return QString();
}

int threadsAlive()
{
	return g_alive.load();
}

float level()
{
	return g_level.load();
}

bool hearingSpeech()
{
	return g_speech.load();
}

QString statusText()
{
	QMutexLocker lk(&g_state_mtx);
	return g_status;
}

QStringList phraseUnits(const QString &phrase, const QString &model_dir)
{
	Units u;
	QStringList out;
	if (u.load(model_dir))
		for (const QString &f : spokenForms(phrase.simplified()))
			out << u.split(f).join(' ');
	return out;
}

WavResult testWav(const QString &wavPath, const Options &opts)
{
	WavResult r;
	QFile f(wavPath);
	if (!f.open(QIODevice::ReadOnly)) {
		r.error = QStringLiteral("cannot open the file");
		return r;
	}
	const QByteArray raw = f.readAll();
	qsizetype pos = 12, data = -1, size = 0;
	bool format = false;
	while (raw.startsWith("RIFF") && pos + 8 <= raw.size()) { // walk the chunks
		uint32_t len = 0;
		memcpy(&len, raw.constData() + pos + 4, 4);
		const QByteArray id = raw.mid(pos, 4);
		if (id == "fmt " && pos + 24 <= raw.size()) {
			uint16_t h[8];
			memcpy(h, raw.constData() + pos + 8, 16);
			format = h[1] == 1 && h[2] == kRate && h[3] == 0 && h[7] == 16;
		} else if (id == "data") {
			data = pos + 8;
			size = std::min<qsizetype>(len, raw.size() - data);
			break;
		}
		pos += 8 + (qsizetype)len + (len & 1);
	}
	if (!format || data < 0) {
		r.error = QStringLiteral("not a 16 kHz mono 16-bit WAV file");
		return r;
	}
	Spotter spot;
	r.error = spot.load(opts);
	if (!r.error.isEmpty())
		return r;
	const int n = (int)(size / 2);
	std::vector<int16_t> pcm(n);
	memcpy(pcm.data(), raw.constData() + data, (size_t)n * 2);
	r.seconds = (double)n / kRate;
	float buf[kRate / 10];
	int at = 0;
	auto onHit = [&](const QString &p) { r.hits.append({p, (double)at / kRate}); };
	while (at < n) {
		const int take = std::min(n - at, (int)std::size(buf));
		for (int i = 0; i < take; i++)
			buf[i] = pcm[at + i] / 32768.0f;
		at += take;
		spot.feed(buf, take, onHit);
	}
	spot.flush(onHit);
	r.active_seconds = spot.activeSeconds();
	return r;
}

} // namespace VoiceTrigger

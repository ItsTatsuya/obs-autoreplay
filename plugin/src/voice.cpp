#include "voice.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <sapi.h>
#include <QMutex>
#include <QStringList>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "sapi.lib")

namespace VoiceTrigger {
namespace {

constexpr ULONGLONG kGrammarId = 1;
constexpr const wchar_t *kRuleName = L"ARClipCommand";
constexpr const wchar_t *kPhraseProp = L"phrase";
constexpr float kUnsureMargin = 0.03f;

// FALSE_RECOGNITION: utterances the engine judged too unsure to accept; read for near-miss logging
constexpr ULONGLONG kInterest = SPFEI(SPEI_RECOGNITION) | SPFEI(SPEI_FALSE_RECOGNITION);

// One recognizer thread. Each thread owns its own stop flag and events, so a thread that is still winding down
// (SAPI teardown can be slow) can never be mistaken for, or revived by, a newer one.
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
};

QMutex g_state_mtx; // guards everything below except g_worker / g_retired (UI thread only)
Options g_opts;
QString g_status = QStringLiteral("Off");
std::function<void(const QString &, float)> g_on_phrase;
std::function<void(const QString &)> g_on_status;
std::function<void(const QString &, float, const QString &)> g_on_rejected;

std::shared_ptr<Worker> g_worker;               // the live thread, if any
std::vector<std::shared_ptr<Worker>> g_retired; // stopped threads that may still be finishing
std::atomic<int> g_alive{0};                    // worker threads not yet finished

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

// Waits up to `ms` for the worker to be stopped or reconfigured, pumping this STA thread's messages meanwhile.
void idleWait(Worker &w, DWORD ms)
{
	const ULONGLONG deadline = GetTickCount64() + ms;
	while (!w.stop.load() && !w.reconfig.load()) {
		const ULONGLONG now = GetTickCount64();
		if (now >= deadline)
			return;
		const DWORD r = MsgWaitForMultipleObjects(1, &w.wake, FALSE, (DWORD)(deadline - now), QS_ALLINPUT);
		if (r == WAIT_OBJECT_0 + 1) {
			MSG msg;
			while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
				TranslateMessage(&msg);
				DispatchMessageW(&msg);
			}
		} else if (r != WAIT_TIMEOUT) {
			return;
		}
	}
}

// Waits for `ev` while letting other threads' SendMessage calls into this thread run (avoids cross-thread
// deadlocks during COM / audio teardown). Returns true when it was signalled.
bool waitPumpingSent(HANDLE ev, DWORD ms)
{
	const ULONGLONG deadline = GetTickCount64() + ms;
	for (;;) {
		const ULONGLONG now = GetTickCount64();
		const DWORD left = now >= deadline ? 0 : (DWORD)(deadline - now);
		const DWORD r = MsgWaitForMultipleObjects(1, &ev, FALSE, left, QS_SENDMESSAGE);
		if (r == WAIT_OBJECT_0)
			return true;
		if (r != WAIT_OBJECT_0 + 1)
			return false;
		MSG msg;
		PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
	}
}

QStringList splitPhrases(const QString &raw)
{
	QStringList out;
	for (const QString &part : raw.split(',', Qt::SkipEmptyParts)) {
		const QString t = part.trimmed();
		if (!t.isEmpty() && !out.contains(t, Qt::CaseInsensitive))
			out.append(t);
	}
	return out;
}

template <class T>
void safeRelease(T *&p)
{
	if (p) {
		p->Release();
		p = nullptr;
	}
}

// Words said as letters ("OBS", "GG") must be in the grammar as letters: the recognizer only knows them as
// a made-up word, and real speech of the letters scores near zero against it. A word counts as letters when it is
// written in capitals, has no vowel, or is "obs". Only the spelled form is offered: talk that happens to sound
// like the made-up word was the main source of false triggers.
QString spokenForm(const QString &word)
{
	if (word.size() < 2 || word.size() > 5)
		return word;
	bool letters = true, upper = true, vowel = false;
	for (QChar c : word) {
		letters = letters && c.isLetter() && c.unicode() < 128;
		upper = upper && c.isUpper();
		vowel = vowel || QStringLiteral("aeiouy").contains(c.toLower());
	}
	if (!letters || !(upper || !vowel || word.compare(QStringLiteral("obs"), Qt::CaseInsensitive) == 0))
		return word;
	QStringList spelled;
	for (QChar c : word)
		spelled.append(QString(c.toLower()));
	return spelled.join(' ');
}

// Each phrase sits between optional wildcards ("..." garbage) so it is still found when spoken straight after or
// before other speech: without them SAPI must fit the whole utterance to the phrase and rejects it. The first
// word of every phrase carries the phrase's index as a property, so the result says which phrase was heard.
bool buildGrammar(ISpRecoContext *ctx, const QStringList &phrases, ISpRecoGrammar **outGrammar)
{
	*outGrammar = nullptr;
	if (phrases.isEmpty())
		return false;
	ISpRecoGrammar *gr = nullptr;
	if (FAILED(ctx->CreateGrammar(kGrammarId, &gr)))
		return false;

	SPSTATEHANDLE rule = nullptr, before = nullptr, after = nullptr;
	HRESULT hr = gr->GetRule(kRuleName, 0, SPRAF_TopLevel | SPRAF_Active, TRUE, &rule);
	if (SUCCEEDED(hr))
		hr = gr->CreateNewState(rule, &before);
	if (SUCCEEDED(hr))
		hr = gr->CreateNewState(rule, &after);
	// leading speech: nothing, or anything
	if (SUCCEEDED(hr))
		hr = gr->AddWordTransition(rule, before, nullptr, nullptr, SPWT_LEXICAL, 1.0f, nullptr);
	if (SUCCEEDED(hr))
		hr = gr->AddRuleTransition(rule, before, SPRULETRANS_WILDCARD, 1.0f, nullptr);
	for (int i = 0; SUCCEEDED(hr) && i < phrases.size(); i++) {
		const QStringList words = phrases[i].split(' ', Qt::SkipEmptyParts);
		SPSTATEHANDLE from = before;
		for (int k = 0; SUCCEEDED(hr) && k < words.size(); k++) {
			SPSTATEHANDLE to = after;
			if (k + 1 < words.size())
				hr = gr->CreateNewState(rule, &to);
			if (FAILED(hr))
				break;
			SPPROPERTYINFO prop = {};
			prop.pszName = kPhraseProp;
			prop.ulId = (ULONG)i + 1;
			const std::wstring w = spokenForm(words[k]).toStdWString();
			hr = gr->AddWordTransition(from, to, w.c_str(), L" ", SPWT_LEXICAL, 1.0f, k == 0 ? &prop : nullptr);
			from = to;
		}
	}
	// trailing speech: nothing, or anything
	if (SUCCEEDED(hr))
		hr = gr->AddWordTransition(after, nullptr, nullptr, nullptr, SPWT_LEXICAL, 1.0f, nullptr);
	if (SUCCEEDED(hr))
		hr = gr->AddRuleTransition(after, nullptr, SPRULETRANS_WILDCARD, 1.0f, nullptr);
	if (SUCCEEDED(hr))
		hr = gr->Commit(0);
	if (SUCCEEDED(hr))
		hr = gr->SetRuleState(kRuleName, nullptr, SPRS_ACTIVE);
	if (FAILED(hr)) {
		gr->Release();
		return false;
	}
	*outGrammar = gr;
	return true;
}

ISpObjectTokenCategory *audioInCategory()
{
	ISpObjectTokenCategory *cat = nullptr;
	if (FAILED(CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_INPROC_SERVER,
				    IID_ISpObjectTokenCategory, reinterpret_cast<void **>(&cat))))
		return nullptr;
	if (FAILED(cat->SetId(SPCAT_AUDIOIN, FALSE)))
		safeRelease(cat);
	return cat;
}

// Calls fn(token, id) for every SAPI audio input; stops early when fn returns true.
template <class Fn>
void forEachAudioIn(ISpObjectTokenCategory *cat, Fn &&fn)
{
	IEnumSpObjectTokens *en = nullptr;
	if (FAILED(cat->EnumTokens(nullptr, nullptr, &en)) || !en)
		return;
	ISpObjectToken *tok = nullptr;
	ULONG got = 0;
	while (en->Next(1, &tok, &got) == S_OK && got == 1 && tok) {
		wchar_t *id = nullptr;
		bool done = false;
		if (SUCCEEDED(tok->GetId(&id)) && id)
			done = fn(tok, QString::fromWCharArray(id));
		if (id)
			CoTaskMemFree(id);
		safeRelease(tok);
		if (done)
			break;
	}
	safeRelease(en);
}

QString tokenName(ISpObjectToken *tok)
{
	wchar_t *name = nullptr;
	QString out;
	if (SUCCEEDED(tok->GetStringValue(nullptr, &name)) && name)
		out = QString::fromWCharArray(name);
	if (name)
		CoTaskMemFree(name);
	return out;
}

enum class MicBind { Chosen, DefaultFallback, Failed };

// Uses the microphone with token id `micId`, or the Windows default recording device when micId is empty or
// that device is gone. `outName` receives the device's name for the status line.
MicBind bindAudioInput(ISpRecognizer *rec, const QString &micId, QString *outName)
{
	ISpObjectTokenCategory *cat = audioInCategory();
	if (!cat)
		return MicBind::Failed;
	ISpObjectToken *tok = nullptr;
	if (!micId.isEmpty())
		forEachAudioIn(cat, [&](ISpObjectToken *t, const QString &id) {
			if (id.compare(micId, Qt::CaseInsensitive) != 0)
				return false;
			tok = t;
			tok->AddRef();
			return true;
		});
	const bool chosen = tok != nullptr;
	HRESULT hr = S_OK;
	if (!tok) {
		wchar_t *tokenId = nullptr;
		hr = cat->GetDefaultTokenId(&tokenId);
		if (SUCCEEDED(hr) && tokenId) {
			hr = CoCreateInstance(CLSID_SpObjectToken, nullptr, CLSCTX_INPROC_SERVER, IID_ISpObjectToken,
					      reinterpret_cast<void **>(&tok));
			if (SUCCEEDED(hr))
				hr = tok->SetId(nullptr, tokenId, FALSE);
		}
		if (tokenId)
			CoTaskMemFree(tokenId);
	}
	safeRelease(cat);
	if (SUCCEEDED(hr) && tok) {
		if (outName)
			*outName = tokenName(tok);
		hr = rec->SetInput(tok, TRUE); // shared capture endpoint (safe with Discord/games/OBS)
	} else if (SUCCEEDED(hr)) {
		hr = E_FAIL;
	}
	safeRelease(tok);
	if (FAILED(hr))
		return MicBind::Failed;
	return chosen || micId.isEmpty() ? MicBind::Chosen : MicBind::DefaultFallback;
}

float discreteConfidence(signed char c)
{
	return c == SP_HIGH_CONFIDENCE ? 0.90f : c == SP_NORMAL_CONFIDENCE ? 0.65f : 0.30f;
}

struct Heard {
	QString phrase;
	float conf = 0.0f; // mean confidence of the phrase's own words (not the speech around it)
};

// Reads which phrase a result holds and how sure the engine is of its words. Returns false when the result
// holds none of our phrases.
bool readResult(ISpRecoResult *res, const QStringList &phrases, Heard *out)
{
	SPPHRASE *phrase = nullptr;
	if (FAILED(res->GetPhrase(&phrase)) || !phrase)
		return false;
	int idx = -1;
	for (const SPPHRASEPROPERTY *p = phrase->pProperties; p; p = p->pNextSibling)
		if (p->pszName && wcscmp(p->pszName, kPhraseProp) == 0 && p->ulId >= 1 && p->ulId <= (ULONG)phrases.size()) {
			idx = (int)p->ulId - 1;
			break;
		}
	float sum = 0.0f;
	int n = 0;
	for (ULONG e = 0; e < phrase->Rule.ulCountOfElements; e++) {
		const SPPHRASEELEMENT &el = phrase->pElements[e];
		if (el.pszDisplayText && wcscmp(el.pszDisplayText, SPWILDCARD) == 0)
			continue; // speech around the phrase
		const float c = el.SREngineConfidence >= 0.0f ? el.SREngineConfidence : discreteConfidence(el.ActualConfidence);
		sum += c;
		n++;
	}
	if (n == 0) { // some engines only report the rule's confidence
		sum = phrase->Rule.SREngineConfidence >= 0.0f ? phrase->Rule.SREngineConfidence
							      : discreteConfidence(phrase->Rule.Confidence);
		n = 1;
	}
	CoTaskMemFree(phrase);
	if (idx < 0)
		return false;
	out->phrase = phrases[idx];
	out->conf = sum / (float)n;
	return true;
}

// Why a heard phrase is not acted on; empty when it is accepted. No single word is held to a minimum: accents
// often leave one word scored near zero ("clip") while the rest of the phrase is clear.
QString rejectReason(const Heard &h, bool engineAccepted, float minConfidence)
{
	// The engine's own accept/reject cut is fixed and strict for accented speech; a result it was unsure of is
	// still taken when the phrase scored a little above the user's sensitivity. Plain talk never carries one of
	// our phrases at all, so this does not let chatter through.
	if (!engineAccepted && h.conf < minConfidence + kUnsureMargin)
		return QStringLiteral("speech engine unsure, confidence below %1")
			.arg(minConfidence + kUnsureMargin, 0, 'f', 2);
	if (h.conf < minConfidence)
		return QStringLiteral("confidence below %1").arg(minConfidence, 0, 'f', 2);
	return QString();
}

void workerMain(std::shared_ptr<Worker> w)
{
	// SAPI's in-proc recognizer and SpMMAudioIn are STA components: give them their own apartment (and pump
	// it) so COM never marshals calls onto OBS's UI thread.
	const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	const bool needUninit = SUCCEEDED(coHr);
	while (!w->stop.load()) {
		Options opts;
		{
			QMutexLocker lk(&g_state_mtx);
			opts = g_opts;
		}
		w->reconfig.store(false);
		ResetEvent(w->wake);
		if (w->reconfig.load()) // a reconfigure raced with the reset: pick it up on the next pass
			continue;

		const QStringList phrases = splitPhrases(opts.phrases);
		if (phrases.isEmpty()) {
			setStatus(w.get(), QStringLiteral("No phrase set"));
			idleWait(*w, INFINITE);
			continue;
		}
		// opening the microphone (SetRecoState below) can take many seconds on some devices
		setStatus(w.get(), QString::fromUtf8("Starting…"));

		ISpRecognizer *rec = nullptr;
		ISpRecoContext *ctx = nullptr;
		ISpRecoGrammar *gr = nullptr;
		HRESULT hr = CoCreateInstance(CLSID_SpInprocRecognizer, nullptr, CLSCTX_INPROC_SERVER,
					      IID_ISpRecognizer, reinterpret_cast<void **>(&rec));
		if (FAILED(hr) || !rec) {
			setStatus(w.get(), QStringLiteral("Speech recognizer unavailable"));
			idleWait(*w, 5000);
			continue;
		}

		QString micName;
		const MicBind bound = bindAudioInput(rec, opts.mic_id, &micName);
		if (bound == MicBind::Failed) {
			safeRelease(rec);
			setStatus(w.get(), QStringLiteral("No microphone available"));
			idleWait(*w, 5000);
			continue;
		}

		hr = rec->CreateRecoContext(&ctx);
		if (SUCCEEDED(hr) && ctx)
			hr = ctx->SetInterest(kInterest, kInterest);
		if (SUCCEEDED(hr) && ctx && !buildGrammar(ctx, phrases, &gr))
			hr = E_FAIL;
		HANDLE ev = (SUCCEEDED(hr) && ctx) ? ctx->GetNotifyEventHandle() : nullptr;
		if (SUCCEEDED(hr) && ev)
			hr = rec->SetRecoState(SPRST_ACTIVE_ALWAYS);
		if (FAILED(hr) || !ev) {
			safeRelease(gr);
			safeRelease(ctx);
			safeRelease(rec);
			setStatus(w.get(), QStringLiteral("Voice trigger failed to start"));
			idleWait(*w, 5000);
			continue;
		}

		QString listening = QStringLiteral("Listening");
		if (bound == MicBind::DefaultFallback)
			listening += QStringLiteral(" (selected microphone not found, using the Windows default)");
		else if (!micName.isEmpty())
			listening += QStringLiteral(" on %1").arg(micName);
		setStatus(w.get(), listening);
		ULONGLONG lastTrigger = 0;
		bool triggered = false;

		HANDLE waits[2] = {w->wake, ev};
		while (!w->stop.load() && !w->reconfig.load()) {
			const DWORD wr = MsgWaitForMultipleObjects(2, waits, FALSE, INFINITE, QS_ALLINPUT);
			if (wr == WAIT_OBJECT_0)
				break; // stop / reconfigure
			if (wr == WAIT_OBJECT_0 + 2) {
				MSG msg;
				while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
					TranslateMessage(&msg);
					DispatchMessageW(&msg);
				}
				continue;
			}
			if (wr != WAIT_OBJECT_0 + 1)
				break; // WAIT_FAILED: never spin
			SPEVENT spev = {};
			ULONG fetched = 0;
			while (ctx->GetEvents(1, &spev, &fetched) == S_OK && fetched == 1) {
				const bool reco = spev.eEventId == SPEI_RECOGNITION;
				if ((reco || spev.eEventId == SPEI_FALSE_RECOGNITION) && spev.lParam &&
				    spev.elParamType == SPET_LPARAM_IS_OBJECT) {
					auto *res = reinterpret_cast<ISpRecoResult *>(spev.lParam);
					Heard heard;
					// a false recognition without one of our phrases is just other talk: ignore it
					if (readResult(res, phrases, &heard)) {
						const ULONGLONG now = GetTickCount64();
						QString why = rejectReason(heard, reco, opts.min_confidence);
						if (why.isEmpty() && triggered && now - lastTrigger < (ULONGLONG)opts.cooldown_sec * 1000ULL)
							why = QStringLiteral("cooldown");
						if (why.isEmpty()) {
							triggered = true;
							lastTrigger = now;
						}
						std::function<void(const QString &, float)> onPhrase;
						std::function<void(const QString &, float, const QString &)> onRejected;
						{
							QMutexLocker lk(&g_state_mtx);
							if (!w->stop.load()) {
								onPhrase = g_on_phrase;
								onRejected = g_on_rejected;
							}
						}
						if (why.isEmpty()) {
							if (onPhrase)
								onPhrase(heard.phrase, heard.conf);
						} else if (onRejected) {
							onRejected(heard.phrase, heard.conf, why);
						}
					}
				}
				if (spev.elParamType == SPET_LPARAM_IS_OBJECT && spev.lParam)
					reinterpret_cast<IUnknown *>(spev.lParam)->Release();
				memset(&spev, 0, sizeof(spev));
			}
		}

		// Stop the audio first (purging, not draining, what is buffered): releasing a grammar while the
		// recognizer is still active makes SAPI wait for the audio engine, which stalls for seconds.
		rec->SetRecoState(SPRST_INACTIVE_WITH_PURGE);
		ctx->SetInterest(0, 0);
		safeRelease(gr);
		safeRelease(ctx);
		safeRelease(rec);
	}

	if (needUninit)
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
	for (size_t i = 0; i < g_retired.size();)
		if (WaitForSingleObject(g_retired[i]->done, 0) == WAIT_OBJECT_0)
			g_retired.erase(g_retired.begin() + (ptrdiff_t)i);
		else
			i++;
}

} // namespace

void start(const Options &opts, std::function<void(const QString &phrase, float conf)> onPhrase,
	   std::function<void(const QString &status)> onStatus,
	   std::function<void(const QString &phrase, float conf, const QString &why)> onRejected)
{
	{
		QMutexLocker lk(&g_state_mtx);
		g_opts = opts;
		g_on_phrase = std::move(onPhrase);
		g_on_status = std::move(onStatus);
		g_on_rejected = std::move(onRejected);
	}
	pruneRetired();
	if (!opts.enabled) {
		stop();
		return;
	}
	if (g_worker) { // already listening: rebuild the grammar with the new options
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
		g_on_rejected = nullptr;
	}
	// The module is about to be unloaded, so no thread may still be running its code. SAPI's audio teardown
	// can occasionally stall inside winmm / MMDevAPI; give it a bounded wait so OBS still exits quickly, and if
	// a thread is still stuck, pin the module in memory so that thread can never execute unmapped code.
	const ULONGLONG deadline = GetTickCount64() + 1000;
	bool stuck = false;
	for (const auto &w : g_retired) {
		const ULONGLONG now = GetTickCount64();
		if (!waitPumpingSent(w->done, now >= deadline ? 0 : (DWORD)(deadline - now)))
			stuck = true;
	}
	if (stuck) {
		HMODULE self = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
				   reinterpret_cast<LPCWSTR>(&workerMain), &self);
		// The stuck threads keep their Worker alive through their own shared_ptr; just forget them here.
		g_retired.clear();
		return;
	}
	g_retired.clear();
}

QVector<Microphone> microphones()
{
	QVector<Microphone> out;
	const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); // S_FALSE / RPC_E_CHANGED_MODE are fine
	if (ISpObjectTokenCategory *cat = audioInCategory()) {
		forEachAudioIn(cat, [&](ISpObjectToken *t, const QString &id) {
			const QString name = tokenName(t);
			out.append({id, name.isEmpty() ? id : name});
			return false;
		});
		safeRelease(cat);
	}
	if (SUCCEEDED(coHr))
		CoUninitialize();
	return out;
}

int threadsAlive()
{
	return g_alive.load();
}

QString statusText()
{
	QMutexLocker lk(&g_state_mtx);
	return g_status;
}

QString testWav(const QString &wavPath, const QString &phrasesRaw, float minConfidence, float *outConf,
		QString *outError)
{
	if (outConf)
		*outConf = 0.0f;
	if (outError)
		outError->clear();
	const QStringList phrases = splitPhrases(phrasesRaw);
	if (phrases.isEmpty()) {
		if (outError)
			*outError = QStringLiteral("No phrases");
		return QString();
	}

	const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	const bool needUninit = SUCCEEDED(coHr);

	ISpStream *stream = nullptr;
	ISpRecognizer *rec = nullptr;
	ISpRecoContext *ctx = nullptr;
	ISpRecoGrammar *gr = nullptr;
	QString result;

	HRESULT hr = CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_INPROC_SERVER, IID_ISpStream,
				      reinterpret_cast<void **>(&stream));
	if (SUCCEEDED(hr)) {
		const std::wstring wpath = wavPath.toStdWString();
		hr = stream->BindToFile(wpath.c_str(), SPFM_OPEN_READONLY, nullptr, nullptr, 0);
	}
	if (SUCCEEDED(hr))
		hr = CoCreateInstance(CLSID_SpInprocRecognizer, nullptr, CLSCTX_INPROC_SERVER, IID_ISpRecognizer,
				      reinterpret_cast<void **>(&rec));
	if (SUCCEEDED(hr))
		hr = rec->SetInput(stream, FALSE);
	if (SUCCEEDED(hr))
		hr = rec->CreateRecoContext(&ctx);
	if (SUCCEEDED(hr)) {
		const ULONGLONG interest = kInterest | SPFEI(SPEI_END_SR_STREAM);
		hr = ctx->SetInterest(interest, interest);
	}
	if (SUCCEEDED(hr) && !buildGrammar(ctx, phrases, &gr))
		hr = E_FAIL;
	HANDLE ev = SUCCEEDED(hr) ? ctx->GetNotifyEventHandle() : nullptr;
	if (SUCCEEDED(hr) && ev)
		hr = rec->SetRecoState(SPRST_ACTIVE_ALWAYS);

	if (SUCCEEDED(hr) && ev) {
		bool done = false;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (!done && std::chrono::steady_clock::now() < deadline) {
			if (WaitForSingleObject(ev, 250) != WAIT_OBJECT_0)
				continue;
			SPEVENT spev = {};
			ULONG fetched = 0;
			while (ctx->GetEvents(1, &spev, &fetched) == S_OK && fetched == 1) {
				const bool reco = spev.eEventId == SPEI_RECOGNITION;
				if ((reco || spev.eEventId == SPEI_FALSE_RECOGNITION) && spev.lParam &&
				    spev.elParamType == SPET_LPARAM_IS_OBJECT) {
					auto *res = reinterpret_cast<ISpRecoResult *>(spev.lParam);
					Heard heard;
					if (readResult(res, phrases, &heard)) {
						if (rejectReason(heard, reco, minConfidence).isEmpty()) {
							result = heard.phrase;
							if (outConf)
								*outConf = heard.conf;
							done = true;
						} else if (outConf && heard.conf > *outConf) {
							*outConf = heard.conf;
						}
					}
				} else if (spev.eEventId == SPEI_END_SR_STREAM) {
					done = true;
				}
				if (spev.elParamType == SPET_LPARAM_IS_OBJECT && spev.lParam)
					reinterpret_cast<IUnknown *>(spev.lParam)->Release();
				memset(&spev, 0, sizeof(spev));
			}
		}
		rec->SetRecoState(SPRST_INACTIVE);
	} else if (outError) {
		*outError = QString("SAPI error 0x%1").arg((uint32_t)hr, 8, 16, QChar('0'));
	}

	safeRelease(gr);
	safeRelease(ctx);
	safeRelease(rec);
	safeRelease(stream);
	if (needUninit)
		CoUninitialize();
	return result;
}

} // namespace VoiceTrigger

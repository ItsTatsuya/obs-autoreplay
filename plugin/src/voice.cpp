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
constexpr ULONGLONG kInterest = SPFEI(SPEI_RECOGNITION);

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

bool buildGrammar(ISpRecoContext *ctx, const QStringList &phrases, ISpRecoGrammar **outGrammar)
{
	*outGrammar = nullptr;
	if (phrases.isEmpty())
		return false;
	ISpRecoGrammar *gr = nullptr;
	if (FAILED(ctx->CreateGrammar(kGrammarId, &gr)))
		return false;

	SPSTATEHANDLE rule = nullptr;
	HRESULT hr = gr->GetRule(kRuleName, 0, SPRAF_TopLevel | SPRAF_Active, TRUE, &rule);
	if (SUCCEEDED(hr)) {
		for (const QString &p : phrases) {
			const std::wstring w = p.toStdWString();
			hr = gr->AddWordTransition(rule, nullptr, w.c_str(), L" ", SPWT_LEXICAL, 1.0f, nullptr);
			if (FAILED(hr))
				break;
		}
	}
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

bool bindDefaultAudioInput(ISpRecognizer *rec)
{
	ISpObjectTokenCategory *cat = nullptr;
	HRESULT hr = CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_INPROC_SERVER,
				      IID_ISpObjectTokenCategory, reinterpret_cast<void **>(&cat));
	if (FAILED(hr))
		return false;
	hr = cat->SetId(SPCAT_AUDIOIN, FALSE);
	wchar_t *tokenId = nullptr;
	if (SUCCEEDED(hr))
		hr = cat->GetDefaultTokenId(&tokenId);
	ISpObjectToken *tok = nullptr;
	if (SUCCEEDED(hr) && tokenId) {
		hr = CoCreateInstance(CLSID_SpObjectToken, nullptr, CLSCTX_INPROC_SERVER, IID_ISpObjectToken,
				      reinterpret_cast<void **>(&tok));
		if (SUCCEEDED(hr))
			hr = tok->SetId(nullptr, tokenId, FALSE);
	}
	if (tokenId)
		CoTaskMemFree(tokenId);
	safeRelease(cat);
	if (SUCCEEDED(hr) && tok)
		hr = rec->SetInput(tok, TRUE); // shared capture endpoint (safe with Discord/games/OBS)
	safeRelease(tok);
	return SUCCEEDED(hr);
}

bool extractMatch(ISpRecoResult *res, float minConfidence, QString *outPhrase, float *outConf)
{
	SPPHRASE *phrase = nullptr;
	if (FAILED(res->GetPhrase(&phrase)) || !phrase)
		return false;
	float conf = phrase->Rule.SREngineConfidence;
	if (conf < 0.0f) {
		// Some engines report discrete confidence when SREngineConfidence is unset.
		conf = phrase->Rule.Confidence == SP_HIGH_CONFIDENCE   ? 0.90f
		       : phrase->Rule.Confidence == SP_NORMAL_CONFIDENCE ? 0.65f
									 : 0.30f;
	}
	wchar_t *text = nullptr;
	const bool gotText = SUCCEEDED(res->GetText(SP_GETWHOLEPHRASE, SP_GETWHOLEPHRASE, FALSE, &text, nullptr)) && text;
	const QString matched = gotText ? QString::fromWCharArray(text) : QString();
	if (text)
		CoTaskMemFree(text);
	CoTaskMemFree(phrase);

	if (outConf)
		*outConf = conf;
	if (outPhrase)
		*outPhrase = matched;
	return !matched.isEmpty() && conf >= minConfidence;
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

		if (!bindDefaultAudioInput(rec)) {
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

		setStatus(w.get(), QStringLiteral("Listening"));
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
				if (spev.eEventId == SPEI_RECOGNITION && spev.lParam) {
					auto *res = reinterpret_cast<ISpRecoResult *>(spev.lParam);
					QString matched;
					float conf = 0.0f;
					if (extractMatch(res, opts.min_confidence, &matched, &conf)) {
						const ULONGLONG now = GetTickCount64();
						if (!triggered || now - lastTrigger >= (ULONGLONG)opts.cooldown_sec * 1000ULL) {
							triggered = true;
							lastTrigger = now;
							std::function<void(const QString &, float)> cb;
							{
								QMutexLocker lk(&g_state_mtx);
								if (!w->stop.load())
									cb = g_on_phrase;
							}
							if (cb)
								cb(matched, conf);
						}
					}
					if (spev.elParamType == SPET_LPARAM_IS_OBJECT)
						res->Release();
				} else if (spev.elParamType == SPET_LPARAM_IS_OBJECT && spev.lParam) {
					reinterpret_cast<IUnknown *>(spev.lParam)->Release();
				}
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
	   std::function<void(const QString &status)> onStatus)
{
	{
		QMutexLocker lk(&g_state_mtx);
		g_opts = opts;
		g_on_phrase = std::move(onPhrase);
		g_on_status = std::move(onStatus);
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
		const ULONGLONG interest = SPFEI(SPEI_RECOGNITION) | SPFEI(SPEI_END_SR_STREAM);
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
				if (spev.eEventId == SPEI_RECOGNITION && spev.lParam) {
					auto *res = reinterpret_cast<ISpRecoResult *>(spev.lParam);
					QString matched;
					float conf = 0.0f;
					if (extractMatch(res, minConfidence, &matched, &conf)) {
						result = matched;
						if (outConf)
							*outConf = conf;
						done = true;
					} else if (outConf && conf > *outConf) {
						*outConf = conf;
					}
					if (spev.elParamType == SPET_LPARAM_IS_OBJECT)
						res->Release();
				} else {
					if (spev.eEventId == SPEI_END_SR_STREAM)
						done = true;
					if (spev.elParamType == SPET_LPARAM_IS_OBJECT && spev.lParam)
						reinterpret_cast<IUnknown *>(spev.lParam)->Release();
				}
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

#include "session_end.hpp"
#include "common.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <QDir>
#include <QFile>

namespace SessionEnd {
namespace {

constexpr const wchar_t *kClass = L"OBSAutoReplaySessionEnd";
HWND g_wnd = nullptr;
bool g_blocking = false;
std::function<bool()> g_busy;
std::function<void()> g_on_end;

void unblock()
{
	if (g_blocking && g_wnd)
		ShutdownBlockReasonDestroy(g_wnd);
	g_blocking = false;
}

LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_QUERYENDSESSION:
		// Never veto. If a recording is running, ask Windows to show why OBS needs a moment; the recording
		// itself is only stopped in WM_ENDSESSION, so a cancelled shutdown leaves it running.
		if (g_busy && g_busy() && !g_blocking)
			g_blocking = ShutdownBlockReasonCreate(h, L"Finishing the recording") != FALSE;
		return TRUE;
	case WM_ENDSESSION:
		if (wp && g_on_end) // the process may be ended any time after this returns
			g_on_end();
		unblock();
		return 0;
	default:
		return DefWindowProcW(h, msg, wp, lp);
	}
}

} // namespace

void start(std::function<bool()> busy, std::function<void()> onEnd)
{
	g_busy = std::move(busy);
	g_on_end = std::move(onEnd);
	if (g_wnd)
		return;
	HINSTANCE inst = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			   reinterpret_cast<LPCWSTR>(&wndProc), &inst);
	WNDCLASSW wc = {};
	wc.lpfnWndProc = wndProc;
	wc.hInstance = inst;
	wc.lpszClassName = kClass;
	RegisterClassW(&wc); // fails harmlessly if already registered
	// A hidden top-level window (not message-only: those do not get the session-end messages). Its messages
	// are dispatched by OBS's own UI loop.
	g_wnd = CreateWindowExW(WS_EX_TOOLWINDOW, kClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
	if (!g_wnd)
		ar_warn("could not watch for Windows shutdown (error %lu)", GetLastError());
}

void stop()
{
	unblock();
	if (g_wnd) {
		DestroyWindow(g_wnd);
		g_wnd = nullptr;
		HINSTANCE inst = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				   reinterpret_cast<LPCWSTR>(&wndProc), &inst);
		UnregisterClassW(kClass, inst); // the module may be unloaded after this
	}
	g_busy = nullptr;
	g_on_end = nullptr;
}

int clearRunMarkers()
{
	char *p = os_get_config_path_ptr("obs-studio/.sentinel");
	const QString dirPath = QString::fromUtf8(p ? p : "");
	bfree(p);
	if (dirPath.isEmpty())
		return 0;
	QDir dir(dirPath);
	int n = 0;
	for (const QString &f : dir.entryList({"run_*"}, QDir::Files | QDir::Hidden))
		if (QFile::remove(dir.filePath(f)))
			n++;
	return n;
}

} // namespace SessionEnd

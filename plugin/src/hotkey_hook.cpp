#include "hotkey_hook.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <thread>

namespace HotkeyHook {
namespace {

constexpr uint8_t kModCtrl = 1u << 0;
constexpr uint8_t kModAlt = 1u << 1;
constexpr uint8_t kModShift = 1u << 2;
constexpr uint8_t kModWin = 1u << 3;

// Packed lock-free binding: bits 0..31 = vk, bits 32..39 = required modifier mask.
std::atomic<uint64_t> g_table[kMaxBindings]{};
std::atomic<bool> g_running{false};
std::atomic<DWORD> g_thread_id{0};
std::thread g_thread;
HHOOK g_hook = nullptr;
std::function<void(int)> g_callback;
bool g_key_down[256] = {};

uint8_t packMods(bool ctrl, bool alt, bool shift, bool win)
{
	return (ctrl ? kModCtrl : 0) | (alt ? kModAlt : 0) | (shift ? kModShift : 0) | (win ? kModWin : 0);
}

uint8_t currentMods()
{
	// Physical modifier states so key ordering / left-vs-right keys never cause a missed combo.
	const bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
	const bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
	const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
	const bool win = ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) || ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
	return packMods(ctrl, alt, shift, win);
}

bool isModifierVk(DWORD vk)
{
	return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_CONTROL || vk == VK_LCONTROL ||
	       vk == VK_RCONTROL || vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU || vk == VK_LWIN ||
	       vk == VK_RWIN;
}

int matchBinding(DWORD vk, uint8_t mods)
{
	int bestIdx = -1;
	int bestExact = -1;
	for (int i = 0; i < kMaxBindings; i++) {
		const uint64_t packed = g_table[i].load(std::memory_order_relaxed);
		const uint32_t bvk = (uint32_t)(packed & 0xFFFFFFFFu);
		if (bvk == 0 || bvk != vk)
			continue;
		const uint8_t req = (uint8_t)((packed >> 32) & 0xFFu);
		if (req == mods)
			return i; // exact match always wins (e.g. Alt+Shift+F10 over Alt+F10)
		// Allow extra held Shift/Ctrl (common while sprinting/crouching in games) when the binding
		// already has at least one non-trivial modifier or is an F-key, and no exact match exists.
		const bool allReqHeld = (mods & req) == req;
		const uint8_t extra = (uint8_t)(mods & ~req);
		const bool onlyGameExtra = (extra & ~(kModShift | kModCtrl)) == 0;
		const bool safeCombo = req != 0 || (vk >= VK_F1 && vk <= VK_F24);
		if (allReqHeld && onlyGameExtra && safeCombo) {
			const int bits = ((req & 1) ? 1 : 0) + ((req & 2) ? 1 : 0) + ((req & 4) ? 1 : 0) +
					 ((req & 8) ? 1 : 0);
			if (bits > bestExact) {
				bestExact = bits;
				bestIdx = i;
			}
		}
	}
	return bestIdx;
}

LRESULT CALLBACK llKeyboardProc(int code, WPARAM wParam, LPARAM lParam)
{
	if (code == HC_ACTION && g_running.load(std::memory_order_relaxed)) {
		const auto *kb = reinterpret_cast<const KBDLLHOOKSTRUCT *>(lParam);
		const DWORD vk = kb->vkCode;
		if (vk > 0 && vk < 256 && !isModifierVk(vk)) {
			const bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
			const bool up = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
			if (down && !g_key_down[vk]) {
				g_key_down[vk] = true;
				const int idx = matchBinding(vk, currentMods());
				if (idx >= 0 && g_callback)
					g_callback(idx);
			} else if (up) {
				g_key_down[vk] = false;
			}
		}
	}
	return CallNextHookEx(g_hook, code, wParam, lParam);
}

void threadMain()
{
	// Ensure message queue exists before publishing thread id.
	MSG msg;
	PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
	g_thread_id.store(GetCurrentThreadId(), std::memory_order_release);
	memset(g_key_down, 0, sizeof(g_key_down));

	// Windows holds back every key press until this thread has seen it, also for the game: answer at once even when
	// all cores are busy. It only runs for a few microseconds per key.
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
	g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, llKeyboardProc, GetModuleHandleW(nullptr), 0);
	while (g_running.load(std::memory_order_acquire) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	if (g_hook) {
		UnhookWindowsHookEx(g_hook);
		g_hook = nullptr;
	}
	g_thread_id.store(0, std::memory_order_release);
}

} // namespace

void start(std::function<void(int idx)> onPressed)
{
	if (g_running.exchange(true))
		return;
	g_callback = std::move(onPressed);
	g_thread = std::thread(threadMain);
}

void stop()
{
	if (!g_running.exchange(false))
		return;
	for (int i = 0; i < 50 && g_thread_id.load(std::memory_order_acquire) == 0 && g_thread.joinable(); i++)
		Sleep(5);
	const DWORD tid = g_thread_id.load(std::memory_order_acquire);
	if (tid != 0)
		PostThreadMessageW(tid, WM_QUIT, 0, 0);
	if (g_thread.joinable())
		g_thread.join();
	g_callback = nullptr;
}

void setBindings(const Binding bindings[kMaxBindings])
{
	for (int i = 0; i < kMaxBindings; i++) {
		const uint64_t packed = (uint64_t)bindings[i].vk |
					((uint64_t)packMods(bindings[i].ctrl, bindings[i].alt, bindings[i].shift,
							    bindings[i].win)
					 << 32);
		g_table[i].store(packed, std::memory_order_relaxed);
	}
}

} // namespace HotkeyHook

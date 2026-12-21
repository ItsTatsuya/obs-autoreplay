#pragma once
#include <cstdint>
#include <functional>

// Event-driven read-only WH_KEYBOARD_LL hotkey listener running on a lightweight Win32 message thread.
// Eliminates missed quick taps caused by OBS's 25-39 ms polling loop and allows extra in-game modifiers
// (e.g. sprinting with Shift / crouching with Ctrl) as long as no other binding matches the exact superset.
// Never blocks or modifies key events (always calls CallNextHookEx).
namespace HotkeyHook {

struct Binding {
	uint32_t vk = 0; // Win32 virtual key (0 = unbound)
	bool ctrl = false;
	bool alt = false;
	bool shift = false;
	bool win = false;
};

static constexpr int kMaxBindings = 5;

void start(std::function<void(int idx)> onPressed);
void stop();
void setBindings(const Binding bindings[kMaxBindings]);

} // namespace HotkeyHook

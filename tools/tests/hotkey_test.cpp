// Hotkey hook tests: the matching rules (unit) and the real WH_KEYBOARD_LL hook driven by SendInput (F13/F14,
// which nothing else uses). Includes the .cpp to reach its internal matchBinding().
#include "../../plugin/src/hotkey_hook.cpp"
#include <cstdio>
#include <mutex>
#include <vector>

static int g_fails = 0, g_checks = 0;
#define CHECK(cond, what)                                                                                        \
	do {                                                                                                     \
		g_checks++;                                                                                      \
		if (!(cond)) {                                                                                   \
			g_fails++;                                                                               \
			printf("FAIL %s\n", what);                                                               \
		}                                                                                                \
	} while (0)

using namespace HotkeyHook;

static Binding bind(uint32_t vk, bool ctrl = false, bool alt = false, bool shift = false, bool win = false)
{
	Binding b;
	b.vk = vk;
	b.ctrl = ctrl;
	b.alt = alt;
	b.shift = shift;
	b.win = win;
	return b;
}

static void unitTests()
{
	const uint8_t C = kModCtrl, A = kModAlt, S = kModShift, W = kModWin;
	Binding b[kMaxBindings] = {bind(VK_F10), bind(VK_F10, false, true), bind('S', true, false, true), bind('S'),
				   bind(VK_F10, false, true, true)};
	setBindings(b);
	CHECK(matchBinding(VK_F10, 0) == 0, "F10 exact");
	CHECK(matchBinding(VK_F10, S) == 0, "F10 with extra Shift (sprinting) still fires");
	CHECK(matchBinding(VK_F10, C) == 0, "F10 with extra Ctrl (crouching) still fires");
	CHECK(matchBinding(VK_F10, A) == 1, "Alt+F10 exact beats F10");
	CHECK(matchBinding(VK_F10, A | S) == 4, "Alt+Shift+F10 exact beats Alt+F10 superset");
	CHECK(matchBinding(VK_F10, A | C) == 1, "Ctrl+Alt+F10 falls back to most specific subset Alt+F10");
	CHECK(matchBinding(VK_F10, W) == -1, "extra Win never matches");
	CHECK(matchBinding(VK_F10, A | W) == -1, "extra Win never matches (with Alt)");
	CHECK(matchBinding('S', 0) == 3, "plain S exact");
	CHECK(matchBinding('S', S) == -1, "typing capital S must not fire a plain-S binding");
	CHECK(matchBinding('S', C | S) == 2, "Ctrl+Shift+S exact");
	CHECK(matchBinding('S', C | S | A) == -1, "extra Alt never matches");
	CHECK(matchBinding('T', 0) == -1, "unbound key");
	Binding none[kMaxBindings] = {};
	setBindings(none);
	CHECK(matchBinding(VK_F10, 0) == -1, "cleared bindings");
}

static std::mutex g_mtx;
static std::vector<int> g_hits;

static void send(std::initializer_list<std::pair<WORD, bool>> keys)
{
	std::vector<INPUT> in;
	for (auto [vk, down] : keys) {
		INPUT i = {};
		i.type = INPUT_KEYBOARD;
		i.ki.wVk = vk;
		i.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
		in.push_back(i);
	}
	SendInput((UINT)in.size(), in.data(), sizeof(INPUT));
	Sleep(150);
}

static std::vector<int> takeHits()
{
	std::lock_guard<std::mutex> lk(g_mtx);
	auto h = g_hits;
	g_hits.clear();
	return h;
}

static void hookTests()
{
	Binding b[kMaxBindings] = {bind(VK_F13), bind(VK_F14, false, false, true)};
	setBindings(b);
	start([](int idx) {
		std::lock_guard<std::mutex> lk(g_mtx);
		g_hits.push_back(idx);
	});
	Sleep(200);
	send({{VK_F13, true}, {VK_F13, false}});
	auto h = takeHits();
	CHECK(h.size() == 1 && h[0] == 0, "hook: F13 fires binding 0");
	send({{VK_SHIFT, true}, {VK_F14, true}, {VK_F14, false}, {VK_SHIFT, false}});
	h = takeHits();
	CHECK(h.size() == 1 && h[0] == 1, "hook: Shift+F14 fires binding 1");
	send({{VK_F14, true}, {VK_F14, false}});
	CHECK(takeHits().empty(), "hook: F14 without Shift does not fire");
	send({{VK_F13, true}, {VK_F13, true}, {VK_F13, true}, {VK_F13, false}});
	h = takeHits();
	CHECK(h.size() == 1, "hook: auto-repeat while held fires once");
	stop();
	send({{VK_F13, true}, {VK_F13, false}});
	CHECK(takeHits().empty(), "hook: nothing after stop()");
	// restartable
	start([](int idx) {
		std::lock_guard<std::mutex> lk(g_mtx);
		g_hits.push_back(idx);
	});
	Sleep(200);
	send({{VK_F13, true}, {VK_F13, false}});
	CHECK(takeHits().size() == 1, "hook: works again after restart");
	stop();
}

int main()
{
	unitTests();
	hookTests();
	printf("hotkey: %d checks, %d failures\n", g_checks, g_fails);
	return g_fails ? 1 : 0;
}

// Dev tool: plays every notification sound once and reports whether PlaySound accepted it.
#include "../../plugin/src/sound.hpp"
#include <cstdio>
#include <windows.h>
int main()
{
	for (const char *s : {"chime", "pop", "system"})
		for (bool ok : {true, false}) {
			bool r = Sound::play(s, 70, ok);
			std::printf("%s ok=%d -> %s\n", s, ok, r ? "played" : "FAILED");
			Sleep(700);
		}
	return 0;
}

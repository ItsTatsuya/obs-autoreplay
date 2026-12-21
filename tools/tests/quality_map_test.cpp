// Checks the H.264-scale quality -> NVENC HEVC/AV1 CQP mapping (plugin/src/quality_map.hpp).
#include "../../plugin/src/quality_map.hpp"
#include <cstdio>

static int fails = 0, checks = 0;
static void check(bool ok, const char *what, int q, int got)
{
	checks++;
	if (!ok) {
		fails++;
		printf("FAIL %s (q=%d -> %d)\n", what, q, got);
	}
}

int main()
{
	using namespace QualityMap;
	int prev = 0;
	for (int q = kMinQ; q <= kMaxQ; q++) {
		int h = nvencCqp("obs_nvenc_h264_tex", q), e = nvencCqp("obs_nvenc_hevc_tex", q), a = nvencCqp("obs_nvenc_av1_tex", q);
		check(h == q, "H.264 is unchanged", q, h);
		check(e == q - 1, "HEVC is q-1", q, e);
		check(a >= 1 && a <= 63, "AV1 is in OBS's CQP range", q, a);
		check(a >= prev, "AV1 is monotonic", q, a);
		prev = a;
	}
	check(nvencCqp("obs_nvenc_av1_tex", 20) == 13, "AV1 at the High preset", 20, nvencCqp("obs_nvenc_av1_tex", 20));
	check(nvencCqp("obs_nvenc_av1_tex", 99) == nvencCqp("obs_nvenc_av1_tex", kMaxQ), "out of range clamps", 99, 0);
	check(nvencCqp("obs_nvenc_av1_tex", 0) == nvencCqp("obs_nvenc_av1_tex", kMinQ), "out of range clamps", 0, 0);
	printf("quality map: %d checks, %d failures\n", checks, fails);
	return fails ? 1 : 0;
}

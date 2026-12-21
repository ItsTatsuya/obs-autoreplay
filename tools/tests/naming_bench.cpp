// Naming microbenchmark: 1.3.0 reference vs Gemini's version vs the current plugin/src/naming.cpp.
// Build and run with: tools\tests\build.cmd bench
#include "../../plugin/src/naming.hpp"
#include "ref/naming_ref.hpp"
#include "ref/naming_gem.hpp"
#include <windows.h>
#include <cstdio>

template <class F> static double nsPerOp(F &&f, int iters)
{
	for (int i = 0; i < iters / 10; i++) // warm up
		f();
	LARGE_INTEGER fq, a, b;
	QueryPerformanceFrequency(&fq);
	double best = 1e30;
	for (int rep = 0; rep < 5; rep++) {
		QueryPerformanceCounter(&a);
		for (int i = 0; i < iters; i++)
			f();
		QueryPerformanceCounter(&b);
		best = qMin(best, (double)(b.QuadPart - a.QuadPart) * 1e9 / (double)fq.QuadPart / iters);
	}
	return best;
}

static volatile size_t g_sink;

template <class Ctx> static Ctx makeCtx()
{
	Ctx c;
	c.game = "Counter-Strike 2";
	c.type = "Replay";
	c.when = QDateTime::currentDateTime(); // local time, as the plugin uses
	c.lenSec = 90;
	c.fps = 60;
	c.width = 1920;
	c.height = 1080;
	return c;
}

int main()
{
	struct P {
		const char *name, *folder, *file;
	} pats[] = {
		{"classic", "", "{game} {YYYY}.{MM}.{DD} - {HH}.{mm}.{ss}"},
		{"month", "{YYYY}-{MM}\\{game:lower}", "{game:lower}_{type} {YYYY}-{MM}-{DD} {HH}-{mm}-{ss}"},
		{"rich", "{game}\\{MMMM} {YYYY}", "{game} {dddd} {hh}.{mm}{AP:lower} {res} {fps}fps {len}"},
	};
	const auto rc = makeCtx<NamingRef::NameContext>();
	const auto gc = makeCtx<NamingGem::NameContext>();
	const auto nc = makeCtx<Naming::NameContext>();
	const int N = 200000;
	printf("%-28s %12s %12s %12s %8s %8s\n", "ns/op", "1.3.0", "gemini", "now", "vs1.3", "vsGem");
	auto row = [](const char *what, double r, double g, double n) {
		printf("%-28s %12.1f %12.1f %12.1f %7.2fx %7.2fx\n", what, r, g, n, r / n, g / n);
	};
	for (const P &p : pats) {
		const QString f = p.folder, n = p.file;
		double r = nsPerOp([&] { g_sink += NamingRef::expand(f, n, rc).file.size(); }, N);
		double g = nsPerOp([&] { g_sink += NamingGem::expand(f, n, gc).file.size(); }, N);
		double c = nsPerOp([&] { g_sink += Naming::expand(f, n, nc).file.size(); }, N);
		row(qPrintable(QString("expand %1").arg(p.name)), r, g, c);
	}
	{
		const QString n = pats[2].file;
		double r = nsPerOp([&] { g_sink += NamingRef::usesToken(n, "len"); }, N);
		double g = nsPerOp([&] { g_sink += NamingGem::usesToken(n, "len"); }, N);
		double c = nsPerOp([&] { g_sink += Naming::usesToken(n, "len"); }, N);
		row("usesToken len", r, g, c);
		r = nsPerOp([&] { g_sink += NamingRef::parse(n).size(); }, N);
		g = nsPerOp([&] { g_sink += NamingGem::parse(n).size(); }, N);
		c = nsPerOp([&] { g_sink += Naming::parse(n).size(); }, N);
		row("parse rich", r, g, c);
	}
	return 0;
}

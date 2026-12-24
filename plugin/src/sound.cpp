#include "sound.hpp"

#include <QByteArray>
#include <QFile>
#include <QHash>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")

namespace Sound {
namespace {

constexpr int kRate = 48000;
using Buf = std::vector<float>;

struct Partial {
	double ratio, gain, decayMs;
};
using Partials = std::vector<Partial>;
const Partials kFelt = {{1, 1, 190}, {2, 0.28, 110}, {3, 0.10, 60}, {4, 0.04, 35}}; // like a muted piano string
const Partials kRound = {{1, 1, 150}, {2, 0.06, 60}};

struct Note {
	double startMs, hz, gain, pan, attackMs; // pan -1..1
	const Partials &partials;
};

void addNote(Buf &l, Buf &r, const Note &n)
{
	const double left = std::sqrt(0.5 * (1.0 - n.pan)), right = std::sqrt(0.5 * (1.0 + n.pan));
	const double attack = n.attackMs * kRate / 1000.0;
	double phase = 0.0;
	for (size_t i = size_t(n.startMs * kRate / 1000.0), k = 0; i < l.size(); i++, k++) {
		const double ms = 1000.0 * k / kRate;
		phase += 2.0 * M_PI * n.hz / kRate;
		double v = 0.0;
		for (const Partial &p : n.partials)
			v += p.gain * std::exp(-ms / p.decayMs) * std::sin(p.ratio * phase);
		if (k < attack)
			v *= 0.5 - 0.5 * std::cos(M_PI * k / attack); // no click
		l[i] += float(v * n.gain * left);
		r[i] += float(v * n.gain * right);
	}
}

uint32_t nextRandom(uint32_t &s)
{
	return s = s * 1664525u + 1013904223u;
}

void lowpass(Buf &x, double hz)
{
	const float a = float(1.0 - std::exp(-2.0 * M_PI * hz / kRate));
	float y = 0, z = 0;
	for (float &v : x) {
		y += a * (v - y);
		z += a * (y - z);
		v = z;
	}
}

// Sparse random echoes that die away: a small, soft room.
void addRoom(Buf &x, double wet, double ms, uint32_t seed)
{
	Buf in = x;
	lowpass(in, 2200);
	const int len = int(ms * 3 * kRate / 1000), grid = kRate / 1600;
	const double g = wet / std::sqrt(ms * 1.6 * 0.5);
	for (int t = kRate * 8 / 1000; t < len; t += grid) {
		const int at = t + int((nextRandom(seed) >> 8) % grid);
		const float a = float(g * std::exp(-1000.0 * at / kRate / ms) * ((nextRandom(seed) >> 31) ? 1 : -1));
		for (size_t i = at; i < x.size(); i++)
			x[i] += a * in[i - at];
	}
}

// Interleaved stereo, always equally loud.
Buf synth(bool ok)
{
	const size_t len = size_t(kRate * 1040 / 1000.0);
	Buf l(len, 0.0f), r(len, 0.0f);
	if (ok) { // one round note
		addNote(l, r, {0, 659.3, 0.8, 0, 4, kRound});
		addNote(l, r, {0, 329.6, 0.35, 0, 10, kFelt});
	} else { // the same instrument, two low notes going down
		addNote(l, r, {0, 293.7, 0.8, 0, 6, kFelt});
		addNote(l, r, {150, 220.0, 0.8, 0, 6, kFelt});
	}
	for (Buf *b : {&l, &r}) {
		lowpass(*b, 3000);
		addRoom(*b, 0.4, 170, b == &l ? 12345 : 54321);
	}
	const size_t fade = len / 4;
	Buf out(2 * len);
	for (size_t i = 0; i < len; i++) {
		const float g = i + fade < len ? 1.0f : float(0.5 - 0.5 * std::cos(M_PI * (len - 1 - i) / fade));
		out[2 * i] = l[i] * g;
		out[2 * i + 1] = r[i] * g;
	}
	double loudest = 1e-9; // over 100 ms
	for (size_t i = 0; i + 4800 < len; i += 480) {
		double e = 0;
		for (size_t j = 2 * i; j < 2 * (i + 4800); j++)
			e += out[j] * out[j];
		loudest = std::max(loudest, std::sqrt(e / 9600));
	}
	for (float &v : out)
		v = float(v / loudest);
	return out;
}

QByteArray wav(const Buf &samples, int volume)
{
	const double gain = 0.107 * qBound(0, volume, 100) / 100.0; // quiet: peaks stay below a quarter of full scale
	const uint32_t dataBytes = uint32_t(samples.size() * 2);
	QByteArray w;
	w.resize(44 + dataBytes);
	char *p = w.data();
	auto u32 = [&](int off, uint32_t v) { std::memcpy(p + off, &v, 4); };
	auto u16 = [&](int off, uint16_t v) { std::memcpy(p + off, &v, 2); };
	std::memcpy(p, "RIFF", 4);
	u32(4, 36 + dataBytes);
	std::memcpy(p + 8, "WAVEfmt ", 8);
	u32(16, 16);
	u16(20, 1); // PCM
	u16(22, 2); // stereo
	u32(24, kRate);
	u32(28, kRate * 4);
	u16(32, 4);
	u16(34, 16);
	std::memcpy(p + 36, "data", 4);
	u32(40, dataBytes);
	auto *out = reinterpret_cast<int16_t *>(p + 44);
	for (size_t i = 0; i < samples.size(); i++)
		out[i] = int16_t(qBound(-1.0, samples[i] * gain, 1.0) * 32767.0);
	return w;
}

} // namespace

static QString g_folder;

void setFolder(const QString &dir)
{
	g_folder = dir;
}

static bool isFile(const QString &style)
{
	return std::any_of(std::begin(kFiles), std::end(kFiles), [&](const Style &s) { return style == QLatin1String(s.id); });
}

bool known(const QString &style)
{
	return style == "tick" || style == "system" || style == "off" || isFile(style);
}

QByteArray render(const QString &style, int volume, bool ok)
{
	if (ok && isFile(style)) {
		QFile f(g_folder + "/" + style + ".wav");
		QByteArray w = f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
		// exactly what make_sounds.py writes: a 44-byte header and 16-bit samples
		if (w.size() > 44 && w.startsWith("RIFF") && w.mid(36, 4) == "data" && w[34] == 16) {
			auto *v = reinterpret_cast<int16_t *>(w.data() + 44);
			for (qsizetype i = 0, n = (w.size() - 44) / 2; i < n; i++)
				v[i] = int16_t(v[i] * qBound(0, volume, 100) / 100);
			return w;
		}
	}
	return wav(synth(ok), volume);
}

bool play(const QString &style, int volume, bool ok)
{
	if (style == "off" || style.isEmpty())
		return true;
	if (style == "system")
		return MessageBeep(ok ? MB_ICONASTERISK : MB_ICONHAND) != FALSE;
	// PlaySound(SND_MEMORY | SND_ASYNC) reads the buffer while it plays, so buffers are kept for the life of the process.
	static QHash<QString, QByteArray> cache;
	const QString key = QString("%1/%2").arg(ok ? style : QStringLiteral("error")).arg(volume);
	auto it = cache.find(key);
	if (it == cache.end())
		it = cache.insert(key, render(style, volume, ok));
	return PlaySoundW(reinterpret_cast<LPCWSTR>(it.value().constData()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT) != FALSE;
}

} // namespace Sound

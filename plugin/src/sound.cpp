#include "sound.hpp"

#include <QByteArray>
#include <QHash>
#include <QtMath>

#include <cmath>
#include <cstring>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")

namespace Sound {
namespace {

constexpr int kRate = 44100;

struct Note {
	double startMs, lengthMs, freqHz, freqEndHz, gain;
};

// Soft bell-like note: sine + a little 2nd/3rd harmonic, 4 ms attack, exponential decay.
void addNote(std::vector<float> &buf, const Note &n)
{
	const int s0 = int(n.startMs * kRate / 1000.0);
	const int len = int(n.lengthMs * kRate / 1000.0);
	if (s0 + len > (int)buf.size())
		buf.resize(s0 + len, 0.0f);
	double phase = 0.0;
	const double attack = 0.004 * kRate;
	const double tau = len / 4.5; // decays to ~1% by the end of the note
	for (int i = 0; i < len; i++) {
		const double t = double(i) / len;
		const double f = n.freqHz + (n.freqEndHz - n.freqHz) * t;
		phase += 2.0 * M_PI * f / kRate;
		double env = std::exp(-i / tau);
		if (i < attack)
			env *= i / attack;
		const double v = std::sin(phase) + 0.18 * std::sin(2 * phase) + 0.06 * std::sin(3 * phase);
		buf[s0 + i] += float(v * env * n.gain);
	}
}

std::vector<float> synth(const QString &style, bool ok)
{
	std::vector<float> b;
	if (style == "pop") {
		if (ok) {
			addNote(b, {0, 120, 620, 940, 0.9});
		} else {
			addNote(b, {0, 140, 520, 330, 0.9});
		}
	} else { // chime
		if (ok) {
			addNote(b, {0, 260, 880.0, 880.0, 0.55});      // A5
			addNote(b, {85, 420, 1318.5, 1318.5, 0.55});   // E6
		} else {
			addNote(b, {0, 220, 659.3, 659.3, 0.6});       // E5
			addNote(b, {120, 380, 493.9, 493.9, 0.6});     // B4
		}
	}
	b.resize(b.size() + kRate / 50, 0.0f); // 20 ms of silence so the tail is not clipped
	return b;
}

QByteArray wav(const std::vector<float> &samples, int volume)
{
	const double gain = 0.5 * qBound(0, volume, 100) / 100.0; // keep well below full scale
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
	u16(22, 1); // mono
	u32(24, kRate);
	u32(28, kRate * 2);
	u16(32, 2);
	u16(34, 16);
	std::memcpy(p + 36, "data", 4);
	u32(40, dataBytes);
	auto *out = reinterpret_cast<int16_t *>(p + 44);
	for (size_t i = 0; i < samples.size(); i++)
		out[i] = int16_t(qBound(-1.0, samples[i] * gain, 1.0) * 32767.0);
	return w;
}

} // namespace

bool play(const QString &style, int volume, bool ok)
{
	if (style == "off" || style.isEmpty())
		return true;
	if (style == "system")
		return MessageBeep(ok ? MB_ICONASTERISK : MB_ICONHAND) != FALSE;
	// PlaySound(SND_MEMORY | SND_ASYNC) reads the buffer while it plays, so buffers are cached for the
	// life of the process using a compact integer key (no QString formatting on every save).
	uint32_t styleId = style == "pop" ? 1u : 0u;
	uint32_t vol = (uint32_t)qBound(0, volume, 100);
	uint32_t key = (styleId << 8) | (vol << 1) | (ok ? 1u : 0u);
	static QHash<uint32_t, QByteArray> cache;
	auto it = cache.find(key);
	if (it == cache.end())
		it = cache.insert(key, wav(synth(style, ok), (int)vol));
	return PlaySoundW(reinterpret_cast<LPCWSTR>(it.value().constData()), nullptr,
			  SND_MEMORY | SND_ASYNC | SND_NODEFAULT) != FALSE;
}

} // namespace Sound

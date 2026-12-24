// Dev tool: plays every notification sound once and reports whether PlaySound accepted it.
// sound_test.exe <dir> writes them to WAV files instead, without playing anything.
#include "../../plugin/src/sound.hpp"
#include <QFile>
#include <QStringList>
#include <cstdio>
#include <windows.h>
int main(int argc, char **argv)
{
	Sound::setFolder(QFile::decodeName(argv[0]) + "/../../../plugin/data/sounds");
	QStringList styles;
	for (const Sound::Style &s : Sound::kFiles)
		styles << s.id;
	styles << "tick" << "error";
	const QByteArray tick = Sound::render("tick", 70, true);
	int failed = 0;
	for (const QString &s : styles) {
		const bool ok = s != "error";
		const QByteArray w = Sound::render(s, 70, ok);
		if (s != "tick" && w == tick) { // the fallback for a missing file
			std::printf("%s: file missing or unreadable\n", qPrintable(s));
			failed++;
		}
		if (argc > 1) {
			QFile f(QString("%1/%2.wav").arg(QString::fromLocal8Bit(argv[1]), s));
			if (!f.open(QIODevice::WriteOnly) || f.write(w) < 0)
				return 1;
			continue;
		}
		const bool played = Sound::play(s, 70, ok);
		std::printf("%s -> %s\n", qPrintable(s), played ? "played" : "FAILED");
		failed += !played;
		Sleep(1200);
	}
	return failed != 0;
}

// Dev tool: shows each toast style over a neutral backdrop and saves a screenshot of it (no OBS needed).
// Usage: toast_preview.exe [out_dir] [picture]   (sets AR_OVERLAY_NO_EXCLUDE=1 itself so the toast is capturable)
#include "../../plugin/src/overlay.hpp"
#include <QApplication>
#include <QDir>
#include <QGuiApplication>
#include <QLinearGradient>
#include <QPainter>
#include <QPixmap>
#include <QScreen>
#include <QTimer>
#include <QWidget>
#include <cstdio>
#include <vector>
#include <windows.h>

namespace {

// Dark gradient behind the toast so the screenshot never contains the real desktop.
class Backdrop : public QWidget {
public:
	Backdrop() : QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool)
	{
		setAttribute(Qt::WA_ShowWithoutActivating);
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		QLinearGradient g(rect().bottomLeft(), rect().topRight());
		g.setColorAt(0, QColor(0x5A, 0x34, 0x1E));
		g.setColorAt(0.5, QColor(0x26, 0x1D, 0x1B));
		g.setColorAt(1, QColor(0x12, 0x14, 0x17));
		p.fillRect(rect(), g);
	}
};

} // namespace

int main(int argc, char **argv)
{
	qputenv("AR_OVERLAY_NO_EXCLUDE", "1");
	QApplication app(argc, argv);
	const QString out = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QDir::currentPath();

	QImage picture(270, 152, QImage::Format_RGB32); // stands in for the frame from the game
	{
		QPainter p(&picture);
		QLinearGradient g(0, 0, 0, 152);
		g.setColorAt(0, QColor(0x31, 0x47, 0x5C));
		g.setColorAt(0.65, QColor(0xB9, 0x78, 0x5A));
		g.setColorAt(1, QColor(0x5B, 0x3A, 0x3A));
		p.fillRect(picture.rect(), g);
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(0xF4, 0xC3, 0x91));
		p.drawEllipse(QPointF(78, 74), 15, 15);
		p.setBrush(QColor(0x40, 0x30, 0x3C));
		p.drawPolygon(QPolygonF({{0, 110}, {60, 72}, {110, 104}, {170, 58}, {270, 112}, {270, 152}, {0, 152}}));
		p.setBrush(QColor(0x23, 0x1D, 0x28));
		p.drawPolygon(QPolygonF({{0, 128}, {90, 108}, {180, 130}, {270, 116}, {270, 152}, {0, 152}}));
	}
	if (argc > 2 && !picture.load(QString::fromLocal8Bit(argv[2]))) {
		std::printf("cannot read %s (use a PNG)\n", argv[2]);
		return 1;
	}

	const QRect screen = QGuiApplication::primaryScreen()->availableGeometry();
	Backdrop backdrop;
	backdrop.setGeometry(screen);
	backdrop.show();
	Overlay::init();

	struct Shot {
		QString file;
		Overlay::Style style;
		int corner;
		Overlay::Kind kind;
		const char *game;
	};
	static std::vector<Shot> shots;
	for (const Overlay::StyleInfo &s : Overlay::kStyles) {
		const QString id = s.id;
		shots.push_back({id, s.style, 1, Overlay::Kind::Clip, "Deadlock"});
		shots.push_back({id + "-long", s.style, 0, Overlay::Kind::Clip, "A game with a very long name"});
		shots.push_back({id + "-error", s.style, 3, Overlay::Kind::Error, "Check the disk"});
		shots.push_back({id + "-centre", s.style, 4, Overlay::Kind::Clip, "Deadlock"});
	}
	static size_t i = 0;
	static QTimer t;
	QObject::connect(&t, &QTimer::timeout, [&] {
		if (i > 0) {
			const int c = shots[i - 1].corner, w = 400, h = 280;
			const int x = c == 4 ? screen.center().x() - w / 2 : c % 2 ? screen.right() + 1 - w : screen.left();
			const int y = c == 3 ? screen.bottom() + 1 - h : screen.top();
			QGuiApplication::primaryScreen()->grabWindow(0, x, y, w, h).save(out + "/toast-" + shots[i - 1].file + ".png");
		}
		if (i == shots.size()) {
			Overlay::shutdown();
			app.quit();
			return;
		}
		const Shot &s = shots[i++];
		Overlay::setStyle(s.style);
		Overlay::setCorner((Overlay::Corner)s.corner);
		const bool error = s.kind == Overlay::Kind::Error;
		LARGE_INTEGER a, b, f;
		QueryPerformanceFrequency(&f);
		QueryPerformanceCounter(&a);
		Overlay::notify(s.kind, error ? "Replay not saved" : "Replay saved", s.game, error ? "" : "5:00");
		QueryPerformanceCounter(&b);
		std::printf("%s: first frame after %.1f ms\n", qPrintable(s.file), 1000.0 * (b.QuadPart - a.QuadPart) / f.QuadPart);
		QTimer::singleShot(40, [picture] { Overlay::setPicture(picture); }); // as in OBS, two frames later
	});
	t.start(600);
	return app.exec();
}

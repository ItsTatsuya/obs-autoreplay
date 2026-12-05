// Dev tool: shows each toast kind over a neutral backdrop and saves a screenshot of it (no OBS needed).
// Usage: toast_preview.exe [out_dir]   (sets AR_OVERLAY_NO_EXCLUDE=1 itself so the toast is capturable)
#include "../../plugin/src/overlay.hpp"
#include <QApplication>
#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QPixmap>
#include <QScreen>
#include <QTimer>
#include <QWidget>
#include <vector>
#include <windows.h>

namespace {

struct Shot {
	Overlay::Kind kind;
	const char *title;
	const char *detail;
	const char *file;
};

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
	// mimic OBS: the application icon is the OBS logo (taken from obs64.exe)
	HICON big = nullptr;
	if (ExtractIconExW(L"C:/Program Files/obs-studio/bin/64bit/obs64.exe", 0, &big, nullptr, 1) > 0 && big) {
		QApplication::setWindowIcon(QIcon(QPixmap::fromImage(QImage::fromHICON(big))));
		DestroyIcon(big);
	}
	const QString out = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QDir::currentPath();

	const QRect screen = QGuiApplication::primaryScreen()->availableGeometry();
	const QRect area(screen.right() + 1 - 560, screen.top(), 560, 120);
	Backdrop backdrop;
	backdrop.setGeometry(area);
	backdrop.show();

	Overlay::init();
	Overlay::setEnabled(true);
	Overlay::setCorner(Overlay::Corner::TopRight);
	static const std::vector<Shot> shots = {
		{Overlay::Kind::Clip, "Saved the last 5 min", "", "toast-clip.png"},
		{Overlay::Kind::Clip, "Saved the last 30 s", "", "toast-quick.png"},
		{Overlay::Kind::Error, "Save failed", "No file reported", "toast-error.png"},
		{Overlay::Kind::Success, "Screenshot saved", "", "toast-screenshot.png"},
	};
	static size_t i = 0;
	static QTimer t;
	QObject::connect(&t, &QTimer::timeout, [&] {
		if (i > 0)
			QGuiApplication::primaryScreen()->grabWindow(0, area.x(), area.y(), area.width(), area.height())
				.save(out + "/" + shots[i - 1].file);
		if (i == shots.size()) {
			Overlay::shutdown();
			app.quit();
			return;
		}
		Overlay::notify(shots[i].kind, shots[i].title, shots[i].detail, 2500);
		i++;
	});
	t.start(900);
	return app.exec();
}

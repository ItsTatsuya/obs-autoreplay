// "Clip saved" toast. See overlay.hpp for the contract.
//
// Test-only switch: environment variable AR_OVERLAY_NO_EXCLUDE=1 skips
// SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE) so the toast can be screenshotted.
#include "overlay.hpp"

#include <QFontMetrics>
#include <QGuiApplication>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QScreen>
#include <QTimer>
#include <QWidget>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <memory>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#pragma comment(lib, "user32.lib")

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace Overlay {
namespace {

constexpr int kMargin = 24; // distance from the screen work-area edge
constexpr int kDefaultMs = 3000;
constexpr int kMinW = 200;
constexpr int kMaxW = 460;
constexpr int kToastH = 56;  // card height (one line)
constexpr int kToastH2 = 64; // card height with a second (detail) line
constexpr int kLogo = 28;    // OBS logo size
constexpr int kDisc = 24;    // trailing status badge diameter
constexpr int kPad = 14;     // inner horizontal padding
constexpr int kSpace = 12;   // gap between logo, text and badge

const Qt::WindowFlags kFlags = Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool |
			       Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus;

QColor accentFor(Kind k)
{
	switch (k) {
	case Kind::Clip:
		return QColor(0xF5, 0xA5, 0x24);
	case Kind::Success:
		return QColor(0x4A, 0xC2, 0x6B);
	case Kind::Error:
		return QColor(0xE5, 0x48, 0x4D);
	}
	return QColor(0xF5, 0xA5, 0x24);
}

// Win32 extended styles, topmost and capture exclusion. Cached per HWND so repeated toasts skip redundant
// kernel / DWM calls; applied BEFORE show() so a toast never flashes into screen capture.
void applyNative(QWidget *w, HWND &appliedHwnd, bool raise)
{
	HWND hwnd = reinterpret_cast<HWND>(w->winId());
	if (!hwnd)
		return;
	if (hwnd != appliedHwnd) {
		LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
		LONG_PTR want = ex | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
		if (want != ex)
			SetWindowLongPtrW(hwnd, GWL_EXSTYLE, want);
		bool ok = true;
		if (qEnvironmentVariableIntValue("AR_OVERLAY_NO_EXCLUDE") != 1 &&
		    !SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE)) {
			qWarning("obs-autoreplay overlay: SetWindowDisplayAffinity failed (error %lu)", GetLastError());
			ok = false; // not cached: retried on the next call, so a toast never stays capturable
		}
		if (ok)
			appliedHwnd = hwnd;
	}
	if (raise)
		SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
}

class ToastWindow : public QWidget {
public:
	ToastWindow() : QWidget(nullptr, kFlags)
	{
		setAttribute(Qt::WA_TranslucentBackground);
		setAttribute(Qt::WA_ShowWithoutActivating);
		setAttribute(Qt::WA_NoSystemBackground);
		setFocusPolicy(Qt::NoFocus);
		m_titleFont = titleFont();
		m_detailFont = detailFont();
		m_hold.setSingleShot(true);
		connect(&m_hold, &QTimer::timeout, this, [this] { dismiss(); });
	}

	void present(Kind k, const QString &title, const QString &detail, int durationMs, const QPoint &anchor,
		     bool anchorRight, bool anchorBottom)
	{
		m_kind = k;
		m_anchor = anchor;
		m_right = anchorRight;
		m_bottom = anchorBottom;
		layoutContent(title, detail);

		m_hold.stop();
		place();
		applyNative(this, m_appliedHwnd, false);
		show();
		applyNative(this, m_appliedHwnd, true);
		update(); // a toast re-shown while visible must repaint its new content
		m_hold.start(durationMs);
	}

	// Move to a new anchor (corner changed); the hold timer keeps running.
	void reanchor(const QPoint &anchor, bool right, bool bottom)
	{
		m_anchor = anchor;
		m_right = right;
		m_bottom = bottom;
		if (isVisible())
			place();
	}

	void dismiss()
	{
		m_hold.stop();
		hide();
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const QColor accent = accentFor(m_kind);
		QPainterPath card;
		card.addRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);

		// single flat card
		p.fillPath(card, QColor(0x1C, 0x1D, 0x21));
		p.setPen(QPen(QColor(255, 255, 255, 18), 1));
		p.setBrush(Qt::NoBrush);
		p.drawPath(card);

		// [logo] [text] [badge]
		drawBrand(p, QPointF(kPad + kLogo / 2.0, height() / 2.0));
		const QRectF disc(width() - kPad - kDisc, (height() - kDisc) / 2.0, kDisc, kDisc);
		QColor tint = accent;
		tint.setAlphaF(0.16f);
		p.setPen(Qt::NoPen);
		p.setBrush(tint);
		p.drawEllipse(disc);
		drawIcon(p, disc.center(), accent);

		const int tx = kPad + kLogo + kSpace;
		const int tw = int(disc.left()) - kSpace - tx;
		const bool hasDetail = !m_detailElided.isEmpty();
		const int blockH = m_titleH + (hasDetail ? m_detailH : 0);
		const int y = (height() - blockH) / 2;
		p.setPen(QColor(0xF4, 0xF5, 0xF7));
		p.setFont(m_titleFont);
		p.drawText(QRect(tx, y, tw, m_titleH), Qt::AlignVCenter | Qt::AlignLeft, m_titleElided);
		if (hasDetail) {
			p.setPen(QColor(0x9A, 0x9D, 0xA6));
			p.setFont(m_detailFont);
			p.drawText(QRect(tx, y + m_titleH, tw, m_detailH), Qt::AlignVCenter | Qt::AlignLeft,
				   m_detailElided);
		}
	}

private:
	// The OBS logo, taken from OBS's application window icon (so no copy of the artwork is shipped) and cached
	// in layoutContent(); falls back to a drawn replay mark when no application icon is set.
	void drawBrand(QPainter &p, const QPointF &c) const
	{
		if (!m_logo.isNull()) {
			p.setRenderHint(QPainter::SmoothPixmapTransform);
			p.drawPixmap(QRectF(c.x() - kLogo / 2.0, c.y() - kLogo / 2.0, kLogo, kLogo), m_logo, m_logo.rect());
			return;
		}
		drawReplayMark(p, c);
	}

	// A circular "replay" arrow around a small play triangle.
	static void drawReplayMark(QPainter &p, const QPointF &c)
	{
		const QColor amber(0xF5, 0xA5, 0x24);
		const qreal R = 12;
		p.setPen(QPen(amber, 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(Qt::NoBrush);
		p.drawArc(QRectF(c.x() - R, c.y() - R, 2 * R, 2 * R), 110 * 16, 290 * 16); // gap at the top-left
		const qreal a = qDegreesToRadians(110.0);
		const QPointF tip(c.x() + R * std::cos(a), c.y() - R * std::sin(a));
		QPainterPath head; // arrowhead at the start of the arc
		head.moveTo(tip + QPointF(-4.5, 1.5));
		head.lineTo(tip + QPointF(3.5, -2.5));
		head.lineTo(tip + QPointF(2.5, 6.0));
		head.closeSubpath();
		p.setBrush(amber);
		p.setPen(QPen(amber, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.drawPath(head);
		QPainterPath tri;
		tri.moveTo(c + QPointF(-3.0, -5.0));
		tri.lineTo(c + QPointF(5.0, 0.0));
		tri.lineTo(c + QPointF(-3.0, 5.0));
		tri.closeSubpath();
		p.setPen(QPen(amber, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.drawPath(tri);
	}

	// check mark for Clip / Success, "!" for Error
	void drawIcon(QPainter &p, const QPointF &c, const QColor &accent) const
	{
		p.setPen(QPen(accent, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(Qt::NoBrush);
		if (m_kind == Kind::Error) {
			p.drawLine(c + QPointF(0, -4.5), c + QPointF(0, 1.2));
			p.drawPoint(c + QPointF(0, 4.6));
			return;
		}
		QPainterPath ck;
		ck.moveTo(c + QPointF(-4.5, 0.3));
		ck.lineTo(c + QPointF(-1.3, 3.5));
		ck.lineTo(c + QPointF(4.5, -3.2));
		p.drawPath(ck);
	}

	static QFont titleFont()
	{
		QFont f(QStringLiteral("Segoe UI"));
		f.setPointSizeF(12);
		f.setWeight(QFont::DemiBold);
		return f;
	}
	static QFont detailFont()
	{
		QFont f(QStringLiteral("Segoe UI"));
		f.setPointSizeF(9.5);
		return f;
	}

	// Sizes the toast and caches everything paintEvent needs (fonts, elided text, logo).
	void layoutContent(const QString &title, const QString &detail)
	{
		const QFontMetrics tfm(m_titleFont);
		const QFontMetrics dfm(m_detailFont);
		m_titleH = tfm.height(); // metrics follow the primary screen's DPI, which can change while OBS runs
		m_detailH = dfm.height();
		const int fixed = kPad + kLogo + kSpace + kSpace + kDisc + kPad;
		int textW = tfm.horizontalAdvance(title);
		if (!detail.isEmpty())
			textW = std::max(textW, dfm.horizontalAdvance(detail));
		const int w = std::clamp(fixed + textW + 2, kMinW, kMaxW);
		const int tw = w - fixed;
		m_titleElided = tfm.elidedText(title, Qt::ElideRight, tw);
		m_detailElided = detail.isEmpty() ? QString() : dfm.elidedText(detail, Qt::ElideRight, tw);
		// toasts always appear on the primary screen; cache logo per pixel ratio
		const QScreen *scr = QGuiApplication::primaryScreen();
		const qreal dpr = scr ? scr->devicePixelRatio() : 1.0;
		if (m_logo.isNull() || dpr != m_logoDpr) {
			const QIcon icon = QGuiApplication::windowIcon();
			m_logo = icon.isNull() ? QPixmap() : icon.pixmap(QSize(kLogo, kLogo), dpr);
			m_logoDpr = dpr;
		}
		const int h = detail.isEmpty() ? kToastH : kToastH2;
		if (width() != w || height() != h)
			setFixedSize(w, h);
	}

	// Rest position at the anchor.
	void place()
	{
		int x = m_right ? m_anchor.x() - width() : m_anchor.x();
		int y = m_bottom ? m_anchor.y() - height() : m_anchor.y();
		move(x, y);
	}

	Kind m_kind = Kind::Clip;
	QString m_titleElided, m_detailElided;
	QFont m_titleFont, m_detailFont;
	int m_titleH = 0, m_detailH = 0;
	QPixmap m_logo;
	qreal m_logoDpr = 0.0;
	HWND m_appliedHwnd = nullptr;
	QPoint m_anchor;
	bool m_right = true, m_bottom = false;
	QTimer m_hold;
};

struct State {
	std::unique_ptr<ToastWindow> toast;
	bool enabled = true;
	Corner corner = Corner::TopRight;
};
State *g = nullptr;

bool isRight(Corner c)
{
	return c == Corner::TopRight || c == Corner::BottomRight;
}
bool isBottom(Corner c)
{
	return c == Corner::BottomLeft || c == Corner::BottomRight;
}

// Corner anchor point (with margin) in the primary screen's available area.
QPoint cornerAnchor()
{
	QScreen *s = QGuiApplication::primaryScreen();
	const QRect a = s ? s->availableGeometry() : QRect(0, 0, 1920, 1080);
	const int x = isRight(g->corner) ? a.right() + 1 - kMargin : a.left() + kMargin;
	const int y = isBottom(g->corner) ? a.bottom() + 1 - kMargin : a.top() + kMargin;
	return QPoint(x, y);
}

} // namespace

void init()
{
	if (g)
		return;
	g = new State;
	g->toast = std::make_unique<ToastWindow>();
}

void shutdown()
{
	delete g; // the unique_ptr deletes the widget
	g = nullptr;
}

void setEnabled(bool on)
{
	if (!g || g->enabled == on)
		return;
	g->enabled = on;
	if (!on)
		g->toast->dismiss();
}

void setCorner(Corner c)
{
	if (!g)
		return;
	g->corner = c;
	g->toast->reanchor(cornerAnchor(), isRight(c), isBottom(c));
}

void notify(Kind kind, const QString &title, const QString &detail, int durationMs)
{
	if (!g || !g->enabled)
		return;
	g->toast->present(kind, title, detail, durationMs > 0 ? durationMs : kDefaultMs, cornerAnchor(),
			  isRight(g->corner), isBottom(g->corner));
}

} // namespace Overlay

// "Clip saved" toast. See overlay.hpp for the contract.
//
// Test-only switch: environment variable AR_OVERLAY_NO_EXCLUDE=1 skips
// SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE) so the toast can be screenshotted.
#include "overlay.hpp"

#include <QElapsedTimer>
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
constexpr int kFadeInMs = 150;
constexpr int kFadeOutMs = 250;
constexpr int kDefaultMs = 3000;
constexpr int kSlidePx = 16;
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

// Win32 extended styles, topmost and capture exclusion. Safe to call repeatedly (also after Qt recreated
// the native window).
void applyNative(QWidget *w)
{
	HWND hwnd = reinterpret_cast<HWND>(w->winId());
	if (!hwnd)
		return;
	LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
	LONG_PTR want = ex | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
	if (want != ex)
		SetWindowLongPtrW(hwnd, GWL_EXSTYLE, want);
	if (qEnvironmentVariableIntValue("AR_OVERLAY_NO_EXCLUDE") != 1) {
		if (!SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE))
			qWarning("obs-autoreplay overlay: SetWindowDisplayAffinity failed (error %lu)", GetLastError());
	}
	SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
}

class ToastWindow : public QWidget {
public:
	ToastWindow() : QWidget(nullptr, kFlags)
	{
		setAttribute(Qt::WA_TranslucentBackground);
		setAttribute(Qt::WA_ShowWithoutActivating);
		setAttribute(Qt::WA_NoSystemBackground);
		setFocusPolicy(Qt::NoFocus);
		m_tick.setInterval(16);
		connect(&m_tick, &QTimer::timeout, this, [this] { step(); });
		m_hold.setSingleShot(true);
		connect(&m_hold, &QTimer::timeout, this, [this] { beginOut(); });
	}

	void present(Kind k, const QString &title, const QString &detail, int durationMs, const QPoint &anchor,
		     bool anchorRight, bool anchorBottom)
	{
		m_kind = k;
		m_title = title;
		m_duration = durationMs;
		m_anchor = anchor;
		m_right = anchorRight;
		m_bottom = anchorBottom;
		layoutContent(detail);

		m_tick.stop();
		m_hold.stop();
		m_phase = Phase::In;
		m_clock.restart();
		place(0.0);
		setWindowOpacity(0.0);
		show();
		applyNative(this);
		m_tick.start();
	}

	// Move to a new anchor (corner changed) without restarting the timers.
	void reanchor(const QPoint &anchor, bool right, bool bottom)
	{
		m_anchor = anchor;
		m_right = right;
		m_bottom = bottom;
		if (isVisible())
			place(m_slide);
	}

	void dismiss()
	{
		m_tick.stop();
		m_hold.stop();
		m_phase = Phase::Idle;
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
		const QFontMetrics tfm(titleFont());
		const QFontMetrics dfm(detailFont());
		const bool hasDetail = !m_detailElided.isEmpty();
		const int blockH = tfm.height() + (hasDetail ? dfm.height() : 0);
		const int y = (height() - blockH) / 2;
		p.setPen(QColor(0xF4, 0xF5, 0xF7));
		p.setFont(titleFont());
		p.drawText(QRect(tx, y, tw, tfm.height()), Qt::AlignVCenter | Qt::AlignLeft,
			   tfm.elidedText(m_title, Qt::ElideRight, tw));
		if (hasDetail) {
			p.setPen(QColor(0x9A, 0x9D, 0xA6));
			p.setFont(detailFont());
			p.drawText(QRect(tx, y + tfm.height(), tw, dfm.height()), Qt::AlignVCenter | Qt::AlignLeft,
				   m_detailElided);
		}
	}

private:
	enum class Phase { Idle, In, Hold, Out };

	// The OBS logo, taken from OBS's application window icon (so no copy of the artwork is shipped); falls
	// back to a drawn replay mark when no application icon is set.
	void drawBrand(QPainter &p, const QPointF &c) const
	{
		const QIcon icon = QGuiApplication::windowIcon();
		if (!icon.isNull()) {
			const QPixmap px = icon.pixmap(QSize(kLogo, kLogo), devicePixelRatioF());
			if (!px.isNull()) {
				p.setRenderHint(QPainter::SmoothPixmapTransform);
				p.drawPixmap(QRectF(c.x() - kLogo / 2.0, c.y() - kLogo / 2.0, kLogo, kLogo), px, px.rect());
				return;
			}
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

	void layoutContent(const QString &detail)
	{
		const QFontMetrics tfm(titleFont());
		const QFontMetrics dfm(detailFont());
		const int fixed = kPad + kLogo + kSpace + kSpace + kDisc + kPad;
		int textW = tfm.horizontalAdvance(m_title);
		if (!detail.isEmpty())
			textW = std::max(textW, dfm.horizontalAdvance(detail));
		const int w = std::clamp(fixed + textW + 2, kMinW, kMaxW);
		m_detailElided = detail.isEmpty() ? QString() : dfm.elidedText(detail, Qt::ElideRight, w - fixed);
		setFixedSize(w, detail.isEmpty() ? kToastH : kToastH2);
	}

	// slide: 0 = fully offset, 1 = rest position. Slides in from the screen edge.
	void place(qreal slide)
	{
		m_slide = slide;
		const int off = int((1.0 - slide) * kSlidePx);
		int x = m_right ? m_anchor.x() - width() : m_anchor.x();
		int y = m_bottom ? m_anchor.y() - height() : m_anchor.y();
		y += m_bottom ? off : -off;
		move(x, y);
	}

	void step()
	{
		const qint64 e = m_clock.elapsed();
		if (m_phase == Phase::In) {
			qreal t = std::min<qreal>(1.0, qreal(e) / kFadeInMs);
			qreal s = 1.0 - (1.0 - t) * (1.0 - t); // ease-out
			setWindowOpacity(s);
			place(s);
			if (t >= 1.0) {
				m_tick.stop();
				m_phase = Phase::Hold;
				m_hold.start(m_duration);
			}
		} else if (m_phase == Phase::Out) {
			qreal t = std::min<qreal>(1.0, qreal(e) / kFadeOutMs);
			setWindowOpacity(1.0 - t);
			if (t >= 1.0)
				dismiss();
		} else {
			m_tick.stop();
		}
	}

	void beginOut()
	{
		m_phase = Phase::Out;
		m_clock.restart();
		m_tick.start();
	}

	Kind m_kind = Kind::Clip;
	QString m_title, m_detailElided;
	int m_duration = kDefaultMs;
	QPoint m_anchor;
	bool m_right = true, m_bottom = false;
	qreal m_slide = 1.0;
	Phase m_phase = Phase::Idle;
	QTimer m_tick, m_hold;
	QElapsedTimer m_clock;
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

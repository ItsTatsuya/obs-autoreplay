// "Clip saved" toast. See overlay.hpp for the contract.
//
// Test-only switch: environment variable AR_OVERLAY_NO_EXCLUDE=1 skips
// SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE) so the toast can be screenshotted.
#include "overlay.hpp"

#include <QFontDatabase>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QScreen>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>

#include <algorithm>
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

constexpr int kMarginX = 20, kMarginY = 48; // from the edges of the work area
constexpr int kErrorMs = 5000;            // errors stay at least this long
constexpr int kRadius = 8, kTextPad = 14, kStripe = 5;
constexpr int kShadow = 20; // room around the card for its shadow

// The animation, in ms: a quick fade with a short slide from the side of the screen.
constexpr int kFadeIn = 110, kSlideIn = 220, kSlide = 18, kOutMs = 180;
constexpr int kFirstFrame = 16; // start one frame in, so the very first frame already shows something
constexpr int kPictureIn = 140;
// Edge panel: the accent colour shoots in from the screen edge and the dark panel follows right behind it.
constexpr int kStripeIn = 130, kPanelAt = 30, kPanelIn = 170;

const QColor kDark(0x14, 0x15, 0x18), kBlue(0x3B, 0x7D, 0xF0), kGreen(0x76, 0xB9, 0x00), kRed(0xD6, 0x45, 0x4B);

const Qt::WindowFlags kFlags = Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool |
			       Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus;

// 0..1 for the part of an animation that starts at `start` and takes `length` ms
qreal part(int t, int start, int length)
{
	return std::clamp(qreal(t - start) / length, 0.0, 1.0);
}

// "Animation effects" in Windows' accessibility settings
bool animationsOn()
{
	BOOL on = TRUE;
	SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
	return on != FALSE;
}

// Hides the window from screen capture. OBS resets this on its own process's windows when they appear (its
// "Hide OBS windows from screen capture" option), so it is checked again before every step of the animation.
void excludeFromCapture(HWND hwnd)
{
	static const bool off = qEnvironmentVariableIntValue("AR_OVERLAY_NO_EXCLUDE") == 1;
	DWORD now = 0;
	if (off || !hwnd || (GetWindowDisplayAffinity(hwnd, &now) && now == WDA_EXCLUDEFROMCAPTURE))
		return;
	if (!SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE))
		qWarning("obs-autoreplay overlay: SetWindowDisplayAffinity failed (error %lu)", GetLastError());
}

// Win32 extended styles, capture exclusion and topmost. Applied before show() as well, so a toast never flashes
// into screen capture.
void applyNative(QWidget *w, bool raise)
{
	HWND hwnd = reinterpret_cast<HWND>(w->winId());
	if (!hwnd)
		return;
	const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
	const LONG_PTR want = ex | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
	if (want != ex)
		SetWindowLongPtrW(hwnd, GWL_EXSTYLE, want);
	excludeFromCapture(hwnd);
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
		m_titleFont = uiFont(14, QFont::DemiBold);
		m_detailFont = uiFont(12.5, QFont::Normal);
		m_badgeFont = uiFont(11, QFont::DemiBold);
		m_hold.setSingleShot(true);
		connect(&m_hold, &QTimer::timeout, this, [this] { run(true, 0); });
		m_pictureAnim.setStartValue(0.0);
		m_pictureAnim.setEndValue(1.0);
		connect(&m_pictureAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
			m_pictureIn = v.toReal();
			update();
		});
		// Repaints only while something moves (under half a second in all); at rest the card costs nothing.
		connect(&m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
			excludeFromCapture(reinterpret_cast<HWND>(winId()));
			m_t = v.toInt();
			update();
		});
		connect(&m_anim, &QVariantAnimation::finished, this, [this] {
			if (m_closing)
				close();
		});
		applyNative(this, false); // creates the window now, so the first toast does not have to wait for it
	}

	// `dir` points to the side of the screen the toast comes from.
	void present(Kind k, Style st, const QString &title, const QString &detail, const QString &badge, int ms, const QRect &screen,
		     QPoint dir, bool bottom)
	{
		const bool open = isVisible() && !m_closing && st == m_style;
		m_kind = k;
		m_style = st;
		m_dir = dir;
		m_bottom = bottom;
		m_badge = badge;
		layout(title, detail);
		m_pictureAnim.stop();
		m_picture = QPixmap();
		m_hold.start(k == Kind::Error ? std::max(ms, kErrorMs) : ms);
		setFixedSize(m_size + QSize(2 * kShadow, 2 * kShadow));
		move(cardPos(screen) - QPoint(kShadow, kShadow));
		if (!open) {
			m_anim.stop();
			m_closing = false;
			m_t = kFirstFrame;
			applyNative(this, false);
			show();
			applyNative(this, true);
			run(false, m_t);
		}
		repaint(); // now, not when the event loop gets to it
	}

	void setPicture(const QImage &img)
	{
		if (!isVisible() || m_kind != Kind::Clip || !hasPicture())
			return;
		m_picture = QPixmap::fromImage(img);
		m_pictureIn = 0.0;
		m_pictureAnim.stop();
		m_pictureAnim.setDuration(animationsOn() ? kPictureIn : 0);
		m_pictureAnim.start();
	}

	void dismiss()
	{
		m_hold.stop();
		m_anim.stop();
		m_pictureAnim.stop();
		close();
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		const QEasingCurve out(QEasingCurve::OutQuart), in(QEasingCurve::InQuad);
		const qreal gone = m_closing ? in.valueForProgress(part(m_t, 0, kOutMs)) : 0.0;
		const qreal alpha = m_closing ? 1.0 - gone : out.valueForProgress(part(m_t, 0, kFadeIn));
		const qreal away = m_closing ? gone : 1.0 - out.valueForProgress(part(m_t, 0, kSlideIn));
		if (alpha <= 0.0)
			return;

		QPainter p(this);
		p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
		const QRectF r(QPointF(kShadow, kShadow), QSizeF(m_size));
		if (flush())
			p.setClipRect(r); // it touches the screen edge: nothing may show on a monitor next to it
		if (m_style == Style::Edge) {
			paintEdge(p, r, alpha);
			return;
		}
		p.setOpacity(alpha);
		p.translate(QPointF(m_dir) * kSlide * away);
		if (m_style == Style::Text) {
			paintText(p, r);
			return;
		}

		const bool light = m_style == Style::Light;
		const qreal radius = m_style == Style::Slim ? 6 : kRadius;
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(0, 0, 0, 8)); // soft shadow: faint shapes that add up towards the card
		for (int i = kShadow - 4; i > 0; i -= 2)
			p.drawRoundedRect(r.adjusted(-i, -i + 4, i, i + 4), radius + i, radius + i);
		p.setBrush(light ? QColor(0xFA, 0xFA, 0xFA) : kDark);
		p.drawRoundedRect(r, radius, radius);
		const QColor title = light ? QColor(0x1B, 0x1C, 0x1F) : QColor(Qt::white);
		const QColor detail = light ? QColor(0x5D, 0x60, 0x68) : QColor(0xB1, 0xB4, 0xBC);

		switch (m_style) {
		case Style::Picture:
		case Style::Large: {
			const bool large = m_style == Style::Large;
			const QRectF pic(r.topLeft(), large ? QSizeF(r.width(), 144) : QSizeF(135, r.height()));
			QPainterPath card, part;
			card.addRoundedRect(r, radius, radius);
			part.addRect(pic);
			drawPicture(p, pic, card.intersected(part), alpha);
			if (large)
				drawLines(p, QRectF(r.left() + kTextPad, pic.bottom(), r.width(), r.bottom() - pic.bottom()), title, detail);
			else
				drawLines(p, QRectF(pic.right() + kTextPad, r.top(), r.width(), r.height()), title, detail);
			break;
		}
		case Style::Slim: {
			drawIcon(p, QPointF(r.left() + 20, r.center().y()), 18);
			const qreal x = r.left() + 38;
			drawLine(p, QRectF(x, r.top(), r.width(), r.height()), m_titleFont, title, m_title);
			drawLine(p, QRectF(x + m_titleW + 10, r.top(), r.width(), r.height()), m_detailFont, detail, m_detail);
			break;
		}
		case Style::Accent:
			p.setPen(Qt::NoPen);
			p.setBrush(m_kind == Kind::Error ? kRed : kBlue);
			p.drawRoundedRect(QRectF(r.left() + 12, r.top() + 13, 3, r.height() - 26), 1.5, 1.5);
			drawLines(p, r.adjusted(27, 0, 0, 0), title, detail);
			break;
		default: // Compact, Light
			drawIcon(p, QPointF(r.left() + 30, r.center().y()), 30);
			drawLines(p, r.adjusted(58, 0, 0, 0), title, detail);
		}
	}

private:
	void run(bool closing, int from)
	{
		const int end = closing ? kOutMs : kSlideIn;
		m_closing = closing;
		m_anim.stop();
		m_anim.setStartValue(from);
		m_anim.setEndValue(end);
		m_anim.setDuration(animationsOn() ? end - from : 0);
		m_anim.start();
	}

	void close()
	{
		hide();
		m_picture = QPixmap();
	}

	bool hasPicture() const { return m_style == Style::Picture || m_style == Style::Large; }
	bool flush() const { return m_style == Style::Edge || m_style == Style::Text; }
	bool centered() const { return m_dir.x() == 0; }

	// Sizes the card and shortens the texts. The styles without a picture have the clip length in the second line.
	void layout(const QString &title, const QString &detail)
	{
		int room = 0; // for a line of text
		switch (m_style) {
		case Style::Picture: // clears the player portraits at the top of Deadlock's screen at 1080p
			m_size = QSize(300, 76), room = 300 - 135 - 2 * kTextPad;
			break;
		case Style::Large:
			m_size = QSize(256, 144 + 56), room = 256 - 2 * kTextPad;
			break;
		case Style::Slim:
			m_size = QSize(0, 36), room = 180;
			break;
		case Style::Accent:
			m_size = QSize(220, 60), room = 220 - 27 - kTextPad;
			break;
		case Style::Edge:
			m_size = QSize(300, 64), room = 300 - kStripe - 62 - kTextPad;
			break;
		case Style::Text:
			m_size = QSize(320, 60), room = 200;
			break;
		default:
			m_size = QSize(248, 60), room = 248 - 58 - kTextPad;
		}
		const QFontMetrics tfm(m_titleFont), dfm(m_detailFont); // follow the screen's scaling, which can change
		m_title = tfm.elidedText(title, Qt::ElideRight, room);
		m_titleW = tfm.horizontalAdvance(m_title);
		const QString end = hasPicture() || m_badge.isEmpty() ? QString() : QString::fromUtf8(" · ") + m_badge;
		m_detail = dfm.elidedText(detail, Qt::ElideRight, room - dfm.horizontalAdvance(end)) + end;
		if (m_style == Style::Slim)
			m_size.setWidth(38 + m_titleW + 10 + dfm.horizontalAdvance(m_detail) + kTextPad);
	}

	// Top-left of the card on the screen's work area.
	QPoint cardPos(const QRect &a) const
	{
		const int mx = flush() ? 0 : kMarginX, w = m_size.width(), h = m_size.height();
		if (centered()) {
			const int my = flush() ? 0 : kMarginX;
			return QPoint(a.center().x() - w / 2, m_dir.y() < 0 ? a.top() + my : a.bottom() + 1 - my - h);
		}
		return QPoint(m_dir.x() > 0 ? a.right() + 1 - mx - w : a.left() + mx, m_bottom ? a.bottom() + 1 - kMarginY - h : a.top() + kMarginY);
	}

	void paintEdge(QPainter &p, const QRectF &r, qreal alpha) const
	{
		const QEasingCurve out(QEasingCurve::OutCubic);
		const qreal stripe = m_closing ? alpha : out.valueForProgress(part(m_t, 0, kStripeIn));
		const qreal panel = m_closing ? alpha : out.valueForProgress(part(m_t, kPanelAt, kPanelIn));
		const QPointF off(m_dir.x() * r.width(), m_dir.y() * r.height());
		p.fillRect(r.translated(off * (1.0 - stripe)), m_kind == Kind::Error ? kRed : kGreen);
		if (panel <= 0.0)
			return;
		// the stripe stays visible on the side that faces the middle of the screen
		const QRectF inner = r.adjusted(m_dir.x() > 0 ? kStripe : 0, m_dir.y() > 0 ? kStripe : 0, m_dir.x() < 0 ? -kStripe : 0,
						m_dir.y() < 0 ? -kStripe : 0);
		p.translate(off * (1.0 - panel));
		p.fillRect(inner, kDark);
		drawIcon(p, QPointF(inner.left() + 32, inner.center().y()), 30);
		drawLines(p, inner.adjusted(62, 0, 0, 0), Qt::white, QColor(0xB1, 0xB4, 0xBC));
	}

	// No card, only a dark fade behind the text.
	void paintText(QPainter &p, const QRectF &r) const
	{
		const QColor dark(0x0B, 0x0C, 0x0F, 225), none(0x0B, 0x0C, 0x0F, 0);
		QLinearGradient g(r.topLeft(), r.topRight());
		g.setColorAt(0, m_dir.x() < 0 ? dark : none);
		g.setColorAt(1, m_dir.x() > 0 ? dark : none);
		g.setColorAt(0.5, QColor(0x0B, 0x0C, 0x0F, centered() ? 225 : 190));
		p.fillRect(r.adjusted(-kSlide, 0, kSlide, 0), g);
		const int side = centered() ? Qt::AlignHCenter : m_dir.x() > 0 ? Qt::AlignRight : Qt::AlignLeft;
		drawLines(p, centered() ? r : r.adjusted(20, 0, -20, 0), m_kind == Kind::Error ? QColor(0xFF, 0x8A, 0x8A) : QColor(Qt::white),
			  QColor(0xD0, 0xD2, 0xD8), side);
	}

	static void drawLine(QPainter &p, const QRectF &r, const QFont &f, const QColor &c, const QString &text, int side = Qt::AlignLeft)
	{
		p.setPen(c);
		p.setFont(f);
		p.drawText(r, Qt::AlignVCenter | side, text);
	}

	// Title and detail, centred vertically in r.
	void drawLines(QPainter &p, const QRectF &r, const QColor &title, const QColor &detail, int side = Qt::AlignLeft) const
	{
		const qreal y = r.center().y() - (m_detail.isEmpty() ? 10 : 19);
		drawLine(p, QRectF(r.left(), y, r.width(), 20), m_titleFont, title, m_title, side);
		drawLine(p, QRectF(r.left(), y + 20, r.width(), 18), m_detailFont, detail, m_detail, side);
	}

	// A coloured tile with a play sign, or "!" for an error.
	void drawIcon(QPainter &p, const QPointF &c, qreal size) const
	{
		const qreal k = size / 30;
		p.setPen(Qt::NoPen);
		p.setBrush(m_kind == Kind::Error ? kRed : m_style == Style::Edge ? kGreen : kBlue);
		p.drawRoundedRect(QRectF(c.x() - size / 2, c.y() - size / 2, size, size), 7 * k, 7 * k);
		if (m_kind == Kind::Error) {
			p.setPen(QPen(Qt::white, 2.8 * k, Qt::SolidLine, Qt::RoundCap));
			p.drawLine(c + QPointF(0, -7) * k, c + QPointF(0, 1.5) * k);
			p.drawPoint(c + QPointF(0, 7) * k);
			return;
		}
		p.setBrush(Qt::white);
		p.drawPolygon(QPolygonF({c + QPointF(-4.5, -7) * k, c + QPointF(-4.5, 7) * k, c + QPointF(7.5, 0) * k}));
	}

	// The picture part of the card: the picture and the clip length, or "!" for an error.
	void drawPicture(QPainter &p, const QRectF &r, const QPainterPath &shape, qreal alpha) const
	{
		const QPointF c = r.center();
		const bool error = m_kind == Kind::Error;
		p.fillPath(shape, error ? QColor(0x8E, 0x2A, 0x2F) : QColor(0x25, 0x27, 0x2C));
		if (error) {
			p.setPen(QPen(Qt::white, 3.4, Qt::SolidLine, Qt::RoundCap));
			p.drawLine(c + QPointF(0, -11), c + QPointF(0, 3));
			p.drawPoint(c + QPointF(0, 11));
			return;
		}
		if (m_picture.isNull() || m_pictureIn < 1.0) {
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(255, 255, 255, 90));
			p.drawPolygon(QPolygonF({c + QPointF(-6, -9), c + QPointF(-6, 9), c + QPointF(10, 0)}));
		}
		if (!m_picture.isNull()) {
			QBrush b(m_picture);
			b.setTransform(QTransform(r.width() / m_picture.width(), 0, 0, r.height() / m_picture.height(), r.x(), r.y()));
			p.setOpacity(alpha * m_pictureIn);
			p.fillPath(shape, b);
			p.setOpacity(alpha);
		}
		if (m_badge.isEmpty())
			return;
		const qreal w = QFontMetricsF(m_badgeFont).horizontalAdvance(m_badge) + 10;
		const QRectF badge(r.right() - 6 - w, r.bottom() - 6 - 16, w, 16);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(0, 0, 0, 200));
		p.drawRoundedRect(badge, 3, 3);
		p.setPen(Qt::white);
		p.setFont(m_badgeFont);
		p.drawText(badge, Qt::AlignCenter, m_badge);
	}

	static QFont uiFont(qreal px, QFont::Weight weight)
	{
		const QString win11 = QStringLiteral("Segoe UI Variable Text");
		QFont f(QFontDatabase::hasFamily(win11) ? win11 : QStringLiteral("Segoe UI"));
		f.setPointSizeF(px * 0.75);
		f.setWeight(weight);
		return f;
	}

	Kind m_kind = Kind::Clip;
	QString m_title, m_detail, m_badge;
	QFont m_titleFont, m_detailFont, m_badgeFont;
	QPixmap m_picture;
	QVariantAnimation m_anim, m_pictureAnim;
	qreal m_pictureIn = 0; // how far the picture has faded in
	bool m_closing = false;
	int m_t = 0; // ms into the opening or closing
	Style m_style = Style::Picture;
	QSize m_size{300, 76}; // of the card, without the room for its shadow
	QPoint m_dir{1, 0};
	bool m_bottom = false;
	int m_titleW = 0;
	QTimer m_hold;
};

struct State {
	std::unique_ptr<ToastWindow> toast;
	bool enabled = true;
	Corner corner = Corner::TopRight;
	Style style = Style::Picture;
	int ms = 3000;
};
State *g = nullptr;

bool isBottom(Corner c)
{
	return c == Corner::BottomLeft || c == Corner::BottomRight || c == Corner::BottomCenter;
}

QPoint direction(Corner c)
{
	if (c == Corner::TopCenter || c == Corner::BottomCenter)
		return QPoint(0, isBottom(c) ? 1 : -1);
	return QPoint(c == Corner::TopRight || c == Corner::BottomRight ? 1 : -1, 0);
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
	if (!g || g->corner == c)
		return;
	g->corner = c;
	g->toast->dismiss();
}

Style styleFromId(const QString &id)
{
	for (const StyleInfo &s : kStyles)
		if (id == QLatin1String(s.id))
			return s.style;
	return Style::Picture;
}

void setStyle(Style s)
{
	if (!g || g->style == s)
		return;
	g->style = s;
	g->toast->dismiss();
}

void setSeconds(int s)
{
	if (g)
		g->ms = std::clamp(s, 1, 10) * 1000;
}

QSize pictureSize()
{
	// twice the size it is shown at, for scaled displays
	return !g || !g->enabled ? QSize() : g->style == Style::Picture ? QSize(270, 152) : g->style == Style::Large ? QSize(512, 288) : QSize();
}

void notify(Kind kind, const QString &title, const QString &detail, const QString &badge)
{
	if (!g || !g->enabled)
		return;
	QScreen *s = QGuiApplication::primaryScreen();
	g->toast->present(kind, g->style, title, detail, badge, g->ms, s ? s->availableGeometry() : QRect(0, 0, 1920, 1080),
			  direction(g->corner), isBottom(g->corner));
}

void setPicture(const QImage &img)
{
	if (g)
		g->toast->setPicture(img);
}

} // namespace Overlay

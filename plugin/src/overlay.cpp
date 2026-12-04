// ShadowPlay-style toast overlay + recording indicator. See overlay.hpp for the contract.
// Qt Widgets + Win32 only (no libobs). All calls on the Qt UI thread.
//
// Test-only switch: environment variable AR_OVERLAY_NO_EXCLUDE=1 skips
// SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE) so the overlay can be screenshotted.
#include "overlay.hpp"

#include <QApplication>
#include <QElapsedTimer>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QTimer>
#include <QWidget>
#include <QtGlobal>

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

constexpr int kMargin = 24;      // distance from the screen work-area edge
constexpr int kGap = 8;          // gap between indicator and toast
constexpr int kFadeInMs = 150;
constexpr int kFadeOutMs = 250;
constexpr int kDefaultMs = 3000;
constexpr int kSlidePx = 16;
constexpr int kMinW = 280;
constexpr int kMaxW = 420;

const Qt::WindowFlags kFlags = Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool |
                               Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus;

QColor accentFor(Kind k)
{
    switch (k) {
    case Kind::Success: return QColor(0x76, 0xB9, 0x00);
    case Kind::Info: return QColor(0x4D, 0xA3, 0xFF);
    case Kind::Error:
    case Kind::Recording: return QColor(0xE5, 0x48, 0x4D);
    }
    return QColor(0x4D, 0xA3, 0xFF);
}

// Apply Win32 extended styles, topmost and capture exclusion. Safe to call repeatedly
// (also after Qt recreated the native window).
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
}

void assertTopmost(QWidget *w)
{
    HWND hwnd = reinterpret_cast<HWND>(w->winId());
    if (hwnd)
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
}

QPainterPath cardPath(const QRectF &r, qreal radius)
{
    QPainterPath p;
    p.addRoundedRect(r, radius, radius);
    return p;
}

void drawCard(QPainter &p, const QRectF &r, const QColor &accent)
{
    p.setRenderHint(QPainter::Antialiasing);
    const QPainterPath card = cardPath(r.adjusted(0.5, 0.5, -0.5, -0.5), 10);
    QColor bg(0x1E, 0x1F, 0x22);
    bg.setAlphaF(0.92f);
    p.fillPath(card, bg);
    if (accent.isValid()) {
        p.save();
        p.setClipPath(card);
        p.fillRect(QRectF(r.left(), r.top(), 4, r.height()), accent);
        p.restore();
    }
    p.setPen(QPen(QColor(255, 255, 255, 28), 1));
    p.setBrush(Qt::NoBrush);
    p.drawPath(card);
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
        assertTopmost(this);
        m_tick.start();
    }

    // Move to a new anchor (indicator toggled, corner changed) without restarting timers.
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
        const QColor accent = accentFor(m_kind);
        drawCard(p, rect(), accent);

        // Icon in a tinted disc.
        const QRectF disc(4 + 14, (height() - 28) / 2.0, 28, 28);
        p.setRenderHint(QPainter::Antialiasing);
        QColor tint = accent;
        tint.setAlphaF(0.20f);
        p.setPen(Qt::NoPen);
        p.setBrush(tint);
        p.drawEllipse(disc);
        QPen pen(accent, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        const QPointF c = disc.center();
        switch (m_kind) {
        case Kind::Success: {
            QPainterPath ck;
            ck.moveTo(c + QPointF(-6, 0.5));
            ck.lineTo(c + QPointF(-2, 4.5));
            ck.lineTo(c + QPointF(6, -4));
            p.drawPath(ck);
            break;
        }
        case Kind::Info:
            p.drawPoint(c + QPointF(0, -6));
            p.drawLine(c + QPointF(0, -1.5), c + QPointF(0, 6));
            break;
        case Kind::Error:
            p.drawLine(c + QPointF(0, -6.5), c + QPointF(0, 1.5));
            p.drawPoint(c + QPointF(0, 6));
            break;
        case Kind::Recording:
            p.setPen(Qt::NoPen);
            p.setBrush(accent);
            p.drawEllipse(c, 6.0, 6.0);
            break;
        }

        const int tx = 4 + 14 + 28 + 12;
        const int tw = width() - tx - 16;
        p.setPen(QColor(0xF2, 0xF3, 0xF5));
        p.setFont(titleFont());
        const QFontMetrics tfm(titleFont());
        const QFontMetrics dfm(detailFont());
        const int th = tfm.height();
        const bool hasDetail = !m_detailElided.isEmpty();
        const int blockH = th + (hasDetail ? dfm.height() + 1 : 0);
        int y = (height() - blockH) / 2;
        p.drawText(QRect(tx, y, tw, th), Qt::AlignVCenter | Qt::AlignLeft,
                   tfm.elidedText(m_title, Qt::ElideRight, tw));
        if (hasDetail) {
            p.setPen(QColor(0xA6, 0xA9, 0xB0));
            p.setFont(detailFont());
            p.drawText(QRect(tx, y + th + 1, tw, dfm.height()), Qt::AlignVCenter | Qt::AlignLeft, m_detailElided);
        }
    }

private:
    enum class Phase { Idle, In, Hold, Out };

    static QFont titleFont()
    {
        QFont f(QStringLiteral("Segoe UI Semibold"));
        f.setPointSizeF(11);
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
        const int tx = 4 + 14 + 28 + 12;
        const int pad = 16;
        int textW = tfm.horizontalAdvance(m_title);
        if (!detail.isEmpty())
            textW = std::max(textW, dfm.horizontalAdvance(detail));
        const int w = std::clamp(tx + textW + pad, kMinW, kMaxW);
        const int tw = w - tx - pad;
        m_detailElided = detail.isEmpty() ? QString() : dfm.elidedText(detail, Qt::ElideRight, tw);
        const int h = std::max(56, 14 * 2 + tfm.height() + (detail.isEmpty() ? 0 : dfm.height() + 1));
        setFixedSize(w, h);
    }

    // slide: 0 = fully offset, 1 = rest position. Slides in from the screen edge side.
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

    Kind m_kind = Kind::Info;
    QString m_title, m_detailElided;
    int m_duration = kDefaultMs;
    QPoint m_anchor;
    bool m_right = true, m_bottom = false;
    qreal m_slide = 1.0;
    Phase m_phase = Phase::Idle;
    QTimer m_tick, m_hold;
    QElapsedTimer m_clock;
};

class IndicatorWindow : public QWidget {
public:
    IndicatorWindow() : QWidget(nullptr, kFlags)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
        m_timer.setInterval(1000);
        connect(&m_timer, &QTimer::timeout, this, [this] { update(); });
        setFixedSize(sizeHint());
    }

    QSize sizeHint() const override
    {
        const QFontMetrics fm(font_());
        return QSize(14 + 10 + 8 + fm.horizontalAdvance(QStringLiteral("REC 00:00:00")) + 14, 32);
    }

    void start(const QPoint &anchor, bool right, bool bottom)
    {
        m_anchor = anchor;
        m_right = right;
        m_bottom = bottom;
        m_clock.restart();
        reposition();
        show();
        applyNative(this);
        assertTopmost(this);
        m_timer.start();
        update();
    }

    void stop()
    {
        m_timer.stop();
        hide();
    }

    void reanchor(const QPoint &anchor, bool right, bool bottom)
    {
        m_anchor = anchor;
        m_right = right;
        m_bottom = bottom;
        if (isVisible())
            reposition();
    }

    void restartClock() { m_clock.restart(); }

    // Resume display after setEnabled(true) without resetting the elapsed time.
    void resume()
    {
        reposition();
        show();
        applyNative(this);
        assertTopmost(this);
        m_timer.start();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        drawCard(p, rect(), QColor());
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xE5, 0x48, 0x4D));
        p.drawEllipse(QPointF(14 + 5, height() / 2.0), 5, 5);
        const qint64 s = m_clock.elapsed() / 1000;
        const QString txt = QStringLiteral("REC %1:%2:%3")
                                .arg(s / 3600, 2, 10, QLatin1Char('0'))
                                .arg(s / 60 % 60, 2, 10, QLatin1Char('0'))
                                .arg(s % 60, 2, 10, QLatin1Char('0'));
        p.setPen(QColor(0xF2, 0xF3, 0xF5));
        p.setFont(font_());
        p.drawText(QRect(14 + 10 + 8, 0, width() - 32, height()), Qt::AlignVCenter | Qt::AlignLeft, txt);
    }

private:
    static QFont font_()
    {
        QFont f(QStringLiteral("Segoe UI Semibold"));
        f.setPointSizeF(10);
        f.setWeight(QFont::DemiBold);
        f.setStyleStrategy(QFont::PreferAntialias);
        f.setFeature(QFont::Tag("tnum"), 1);
        return f;
    }

    void reposition()
    {
        int x = m_right ? m_anchor.x() - width() : m_anchor.x();
        int y = m_bottom ? m_anchor.y() - height() : m_anchor.y();
        move(x, y);
    }

    QPoint m_anchor;
    bool m_right = true, m_bottom = false;
    QTimer m_timer;
    QElapsedTimer m_clock;
};

struct State {
    std::unique_ptr<ToastWindow> toast;
    std::unique_ptr<IndicatorWindow> indicator;
    bool enabled = true;
    bool recording = false;
    Corner corner = Corner::TopRight;
    int monitor = -1;
};
State *g = nullptr;

QScreen *targetScreen()
{
    const auto screens = QGuiApplication::screens();
    if (g->monitor >= 0 && g->monitor < screens.size())
        return screens[g->monitor];
    return QGuiApplication::primaryScreen();
}

bool isRight(Corner c) { return c == Corner::TopRight || c == Corner::BottomRight; }
bool isBottom(Corner c) { return c == Corner::BottomLeft || c == Corner::BottomRight; }

// Corner anchor point (with margin) in the target screen's available area.
QPoint cornerAnchor()
{
    QScreen *s = targetScreen();
    const QRect a = s ? s->availableGeometry() : QRect(0, 0, 1920, 1080);
    const int x = isRight(g->corner) ? a.right() + 1 - kMargin : a.left() + kMargin;
    const int y = isBottom(g->corner) ? a.bottom() + 1 - kMargin : a.top() + kMargin;
    return QPoint(x, y);
}

// Toast anchor: stacked beyond the indicator pill when it is visible.
QPoint toastAnchor()
{
    QPoint p = cornerAnchor();
    if (g->indicator && g->indicator->isVisible()) {
        const int d = g->indicator->height() + kGap;
        p.ry() += isBottom(g->corner) ? -d : d;
    }
    return p;
}

void reanchorAll()
{
    if (!g)
        return;
    const QPoint a = cornerAnchor();
    if (g->indicator)
        g->indicator->reanchor(a, isRight(g->corner), isBottom(g->corner));
    if (g->toast)
        g->toast->reanchor(toastAnchor(), isRight(g->corner), isBottom(g->corner));
}

void showIndicator(bool fresh)
{
    if (!g || !g->indicator)
        return;
    const QPoint a = cornerAnchor();
    if (fresh)
        g->indicator->start(a, isRight(g->corner), isBottom(g->corner));
    else {
        g->indicator->reanchor(a, isRight(g->corner), isBottom(g->corner));
        g->indicator->resume();
    }
}

} // namespace

void init()
{
    if (g)
        return;
    g = new State;
    g->toast = std::make_unique<ToastWindow>();
    g->indicator = std::make_unique<IndicatorWindow>();
}

void shutdown()
{
    if (!g)
        return;
    delete g; // unique_ptrs delete the widgets
    g = nullptr;
}

void setEnabled(bool on)
{
    if (!g || g->enabled == on)
        return;
    g->enabled = on;
    if (!on) {
        g->toast->dismiss();
        g->indicator->stop();
    } else if (g->recording) {
        showIndicator(false);
    }
}

void setCorner(Corner c)
{
    if (!g)
        return;
    g->corner = c;
    reanchorAll();
}

void setMonitor(int index)
{
    if (!g)
        return;
    g->monitor = index;
    reanchorAll();
}

void notify(Kind kind, const QString &title, const QString &detail, int durationMs)
{
    if (!g || !g->enabled)
        return;
    g->toast->present(kind, title, detail, durationMs > 0 ? durationMs : kDefaultMs, toastAnchor(),
                      isRight(g->corner), isBottom(g->corner));
}

void setRecording(bool on)
{
    if (!g || g->recording == on)
        return;
    g->recording = on;
    if (on)
        g->indicator->restartClock();
    if (!g->enabled)
        return;
    if (on)
        showIndicator(true);
    else
        g->indicator->stop();
    reanchorAll();
}

} // namespace Overlay

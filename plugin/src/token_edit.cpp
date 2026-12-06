#include "token_edit.hpp"
#include "naming.hpp"
#include <QAbstractTextDocumentLayout>
#include <cmath>
#include <QApplication>
#include <QDrag>
#include <QDragEnterEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLineEdit>
#include <QInputMethodEvent>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextLayout>
#include <QTextFragment>
#include <QUrl>

namespace {

constexpr int kPropKey = QTextFormat::UserProperty + 1;
constexpr int kPropMod = QTextFormat::UserProperty + 2;

bool isPill(const QTextCharFormat &f)
{
	return f.isImageFormat() && f.hasProperty(kPropKey);
}

QPixmap renderPill(const QString &label, const QFont &font, const QPalette &pal, qreal dpr, QSize *logical)
{
	QFontMetrics fm(font);
	int w = fm.horizontalAdvance(label) + 14;
	int h = fm.height();
	*logical = QSize(w, h);
	QPixmap pm(QSize(w, h) * dpr);
	pm.setDevicePixelRatio(dpr);
	pm.fill(Qt::transparent);
	// a mix of the highlight and the field background reads well in light and dark themes
	QColor hi = pal.color(QPalette::Highlight), base = pal.color(QPalette::Base);
	QColor bg((hi.red() * 7 + base.red() * 3) / 10, (hi.green() * 7 + base.green() * 3) / 10,
		  (hi.blue() * 7 + base.blue() * 3) / 10);
	QColor fg = bg.lightness() < 140 ? QColor(255, 255, 255) : QColor(20, 20, 20);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing);
	p.setRenderHint(QPainter::TextAntialiasing);
	p.setPen(Qt::NoPen);
	p.setBrush(bg);
	p.drawRoundedRect(QRectF(1, 1, w - 2, h - 2), (h - 2) / 2.0, (h - 2) / 2.0);
	p.setPen(fg);
	p.setFont(font);
	p.drawText(QRect(0, 0, w, h), Qt::AlignCenter, label);
	return pm;
}

} // namespace

// ------------------------------------------------------------------ TokenEdit

TokenEdit::TokenEdit(QWidget *parent) : QTextEdit(parent)
{
	setAcceptRichText(false);
	setTabChangesFocus(true);
	setLineWrapMode(QTextEdit::WidgetWidth);
	setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
	setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
	setAcceptDrops(true);
	viewport()->setMouseTracking(true);
	updateLineHeight();
	connect(this, &QTextEdit::textChanged, this, [this] {
		setHover(-1);
		if (!quiet_)
			notifyIfChanged();
	});
	connect(document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this,
		[this] { fitHeight(); });
	fitHeight();
}

// A single line is as tall as a QLineEdit in the current style, with the text centred in it.
void TokenEdit::updateLineHeight()
{
	QLineEdit probe(parentWidget());
	lineH_ = probe.sizeHint().height();
	updateMargin();
}

// Centres the first line in a QLineEdit-high box. Pills make a line taller than plain text, so this uses the
// laid-out height of the first line rather than the font height.
void TokenEdit::updateMargin()
{
	qreal lineHt = fontMetrics().height();
	if (QTextLayout *tl = document()->firstBlock().layout(); tl && tl->lineCount() > 0)
		lineHt = qMax(lineHt, tl->lineAt(0).height());
	int margin = qMax(0, (int)((lineH_ - chrome() - lineHt) / 2));
	if ((int)document()->documentMargin() != margin)
		document()->setDocumentMargin(margin); // relayout -> documentSizeChanged -> fitHeight; settles next pass
}

void TokenEdit::showEvent(QShowEvent *e)
{
	QTextEdit::showEvent(e);
	int old = lineH_;
	updateLineHeight();
	if (lineH_ != old)
		fitHeight();
}

// Space around the viewport: the frame plus any padding the theme's style sheet adds.
int TokenEdit::chrome() const
{
	int c = height() - viewport()->height();
	return c > 0 ? c : 2 * frameWidth();
}

void TokenEdit::fitHeight()
{
	updateMargin();
	int minH = lineH_;
	int h = qMax(minH, (int)std::ceil(document()->size().height()) + chrome());
	if (h != height() || h != minimumHeight())
		setFixedHeight(h);
	updateGeometry();
}

QSize TokenEdit::sizeHint() const
{
	return QSize(240, minimumHeight());
}

QSize TokenEdit::minimumSizeHint() const
{
	return QSize(60, minimumHeight());
}

QTextImageFormat TokenEdit::pillFormat(const QString &key, const QString &mod)
{
	QString label = Naming::pillLabel(key, mod);
	QSize sz;
	QPixmap pm = renderPill(label, font(), palette(), devicePixelRatioF(), &sz);
	QString name = "pill:" + key + "|" + mod;
	document()->addResource(QTextDocument::ImageResource, QUrl(name), pm);
	QTextImageFormat f;
	f.setName(name);
	f.setWidth(sz.width());
	f.setHeight(sz.height());
	f.setVerticalAlignment(QTextCharFormat::AlignMiddle);
	f.setProperty(kPropKey, key);
	f.setProperty(kPropMod, mod);
	return f;
}

void TokenEdit::resetFormat()
{
	if (isPill(currentCharFormat()))
		setCurrentCharFormat(QTextCharFormat());
}

void TokenEdit::insertPattern(QTextCursor &c, const QString &pattern)
{
	for (const Naming::Part &p : Naming::parse(pattern)) {
		if (p.token)
			c.insertImage(pillFormat(p.key, p.mod));
		else
			c.insertText(p.text, QTextCharFormat());
	}
}

void TokenEdit::setPattern(const QString &pattern)
{
	quiet_ = true;
	clear();
	QTextCursor c = textCursor();
	insertPattern(c, pattern);
	setTextCursor(c);
	document()->clearUndoRedoStacks();
	quiet_ = false;
	lastPattern_ = this->pattern();
	fitHeight();
}

// textChanged also fires for non-edits (margin or style changes, pill re-renders); only a different pattern counts.
void TokenEdit::notifyIfChanged()
{
	QString p = pattern();
	if (p == lastPattern_)
		return;
	lastPattern_ = p;
	emit changed();
}

void TokenEdit::insertToken(const QString &key)
{
	QTextCursor c = textCursor();
	c.insertImage(pillFormat(key, QString()));
	setTextCursor(c);
	resetFormat();
	setFocus();
}

QString TokenEdit::serialize(int from, int to) const
{
	QString out;
	for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
		for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
			QTextFragment fr = it.fragment();
			int a = qMax(from, fr.position()), e = qMin(to, fr.position() + fr.length());
			if (a >= e)
				continue;
			QString txt = fr.text().mid(a - fr.position(), e - a);
			QTextCharFormat cf = fr.charFormat();
			if (isPill(cf)) {
				QString tok = Naming::tokenText(cf.property(kPropKey).toString(), cf.property(kPropMod).toString());
				for (QChar ch : txt)
					if (ch == QChar::ObjectReplacementCharacter)
						out += tok;
			} else {
				out += txt;
			}
		}
	}
	return out;
}

QString TokenEdit::pattern() const
{
	return serialize(0, document()->characterCount() - 1);
}

QMimeData *TokenEdit::createMimeDataFromSelection() const
{
	QTextCursor c = textCursor();
	auto *m = new QMimeData;
	m->setText(serialize(c.selectionStart(), c.selectionEnd()));
	return m;
}

bool TokenEdit::canInsertFromMimeData(const QMimeData *src) const
{
	return src->hasText();
}

void TokenEdit::insertFromMimeData(const QMimeData *src)
{
	// plain text only; pasted "{tokens}" become pills again, line breaks become spaces
	QString t = src->text();
	t.replace(QRegularExpression("[\r\n]+"), " ");
	t.remove(QChar(0x5C)); // folders are separate fields
	QTextCursor c = textCursor();
	insertPattern(c, t);
	setTextCursor(c);
	resetFormat();
}

void TokenEdit::keyPressEvent(QKeyEvent *e)
{
	if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
		e->ignore(); // let the dialog handle Enter
		return;
	}
	if (e->text().contains(QChar(0x5C)))
		return; // folders are separate fields
	resetFormat();
	QTextEdit::keyPressEvent(e);
}

void TokenEdit::inputMethodEvent(QInputMethodEvent *e)
{
	if (e->commitString().contains(QChar(0x5C)))
		e->setCommitString(QString(e->commitString()).remove(QChar(0x5C)), e->replacementStart(),
				   e->replacementLength());
	resetFormat();
	QTextEdit::inputMethodEvent(e);
}

void TokenEdit::focusInEvent(QFocusEvent *e)
{
	QTextEdit::focusInEvent(e);
	emit gotFocus();
}

void TokenEdit::changeEvent(QEvent *e)
{
	QTextEdit::changeEvent(e);
	if (e->type() == QEvent::PaletteChange || e->type() == QEvent::StyleChange || e->type() == QEvent::FontChange) {
		if (quiet_)
			return;
		// re-render the pills with the new colors and font
		int pos = textCursor().position();
		QString p = pattern();
		setPattern(p);
		QTextCursor c = textCursor();
		c.setPosition(qMin(pos, document()->characterCount() - 1));
		setTextCursor(c);
	}
}

int TokenEdit::pillAt(const QPoint &vp) const
{
	QPointF pt(vp.x() + horizontalScrollBar()->value(), vp.y() + verticalScrollBar()->value());
	int pos = document()->documentLayout()->hitTest(pt, Qt::ExactHit);
	if (pos < 0)
		return -1;
	QTextCursor c(document());
	c.setPosition(pos);
	c.setPosition(pos + 1, QTextCursor::KeepAnchor);
	return isPill(c.charFormat()) ? pos : -1;
}

QRect TokenEdit::pillRect(int pos) const
{
	QTextCursor c(document());
	c.setPosition(pos);
	QRect cr = cursorRect(c);
	c.setPosition(pos + 1, QTextCursor::KeepAnchor);
	QTextImageFormat f = c.charFormat().toImageFormat();
	int w = (int)f.width(), h = (int)f.height();
	return QRect(cr.x(), cr.center().y() - h / 2, w, h);
}

QRect TokenEdit::badgeRect(int pos) const
{
	const int d = 14;
	QRect pr = pillRect(pos);
	QRect r(pr.right() + 1 - 3 - d / 2, pr.top() + 3 - d / 2, d, d);
	QRect vp = viewport()->rect();
	if (r.right() > vp.right())
		r.moveRight(vp.right());
	if (r.left() < vp.left())
		r.moveLeft(vp.left());
	if (r.top() < vp.top())
		r.moveTop(vp.top());
	if (r.bottom() > vp.bottom())
		r.moveBottom(vp.bottom());
	return r;
}

void TokenEdit::setHover(int pos)
{
	if (pos == hoverPill_)
		return;
	hoverPill_ = pos;
	viewport()->update();
	if (pos < 0)
		viewport()->setCursor(Qt::IBeamCursor);
}

void TokenEdit::mouseMoveEvent(QMouseEvent *e)
{
	QTextEdit::mouseMoveEvent(e);
	QPoint p = e->position().toPoint();
	int h = -1;
	if (!(e->buttons() & Qt::LeftButton)) {
		if (hoverPill_ >= 0 && (pillRect(hoverPill_).contains(p) || badgeRect(hoverPill_).contains(p))) {
			h = hoverPill_;
		} else {
			int pp = pillAt(p);
			if (pp >= 0 && pillRect(pp).contains(p))
				h = pp;
		}
	}
	setHover(h);
	if (h >= 0)
		viewport()->setCursor(badgeRect(h).contains(p) ? Qt::PointingHandCursor : Qt::IBeamCursor);
}

void TokenEdit::leaveEvent(QEvent *e)
{
	QTextEdit::leaveEvent(e);
	setHover(-1);
}

void TokenEdit::paintEvent(QPaintEvent *e)
{
	QTextEdit::paintEvent(e);
	if (hoverPill_ < 0 || hoverPill_ >= document()->characterCount())
		return;
	QRect b = badgeRect(hoverPill_);
	QPainter p(viewport());
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(Qt::NoPen);
	p.setBrush(QColor("#c0392b"));
	p.drawEllipse(b);
	QPen pen(Qt::white, 1.6);
	pen.setCapStyle(Qt::RoundCap);
	p.setPen(pen);
	QPointF c = b.center() + QPointF(0.5, 0.5);
	const qreal k = 2.6;
	p.drawLine(QPointF(c.x() - k, c.y() - k), QPointF(c.x() + k, c.y() + k));
	p.drawLine(QPointF(c.x() - k, c.y() + k), QPointF(c.x() + k, c.y() - k));
}

void TokenEdit::mousePressEvent(QMouseEvent *e)
{
	if (e->button() == Qt::LeftButton && hoverPill_ >= 0 && badgeRect(hoverPill_).contains(e->position().toPoint())) {
		QTextCursor c(document());
		c.setPosition(hoverPill_);
		c.setPosition(hoverPill_ + 1, QTextCursor::KeepAnchor);
		setHover(-1);
		c.removeSelectedText();
		swallowRelease_ = true;
		pressPill_ = -1;
		notifyIfChanged();
		e->accept();
		return;
	}
	pressPill_ = e->button() == Qt::LeftButton ? pillAt(e->position().toPoint()) : -1;
	pressPos_ = e->position().toPoint();
	QTextEdit::mousePressEvent(e);
}

void TokenEdit::mouseReleaseEvent(QMouseEvent *e)
{
	if (swallowRelease_) {
		swallowRelease_ = false;
		e->accept();
		return;
	}
	QTextEdit::mouseReleaseEvent(e);
	if (e->button() == Qt::LeftButton && pressPill_ >= 0 &&
	    (e->position().toPoint() - pressPos_).manhattanLength() < 5 && pillAt(e->position().toPoint()) == pressPill_) {
		int pos = pressPill_;
		pressPill_ = -1;
		showPillMenu(pos);
	}
	pressPill_ = -1;
}

void TokenEdit::showPillMenu(int pos)
{
	QTextCursor c(document());
	c.setPosition(pos);
	c.setPosition(pos + 1, QTextCursor::KeepAnchor);
	QTextCharFormat cf = c.charFormat();
	if (!isPill(cf))
		return;
	QString key = cf.property(kPropKey).toString();
	QString mod = cf.property(kPropMod).toString();
	QMenu menu(this);
	if (Naming::hasCaseOption(key)) {
		struct Opt {
			const char *text;
			const char *mod;
		};
		for (Opt o : {Opt{"As is", ""}, Opt{"lowercase", "lower"}, Opt{"UPPERCASE", "upper"}}) {
			QAction *a = menu.addAction(o.text);
			a->setCheckable(true);
			a->setChecked(mod == o.mod);
			QString nm = o.mod;
			connect(a, &QAction::triggered, this, [this, c, key, nm]() mutable {
				c.insertImage(pillFormat(key, nm)); // replaces the selected pill
				notifyIfChanged();
			});
		}
		menu.addSeparator();
	}
	QAction *rm = menu.addAction("Remove");
	connect(rm, &QAction::triggered, this, [this, c]() mutable {
		c.removeSelectedText();
		notifyIfChanged();
	});
	QTextCursor start(document());
	start.setPosition(pos);
	menu.exec(viewport()->mapToGlobal(cursorRect(start).bottomLeft() + QPoint(0, 2)));
}

void TokenEdit::dragEnterEvent(QDragEnterEvent *e)
{
	if (e->mimeData()->hasFormat(TokenButton::mimeType())) {
		setFocus(); // so the caret shows where the token will land
		e->acceptProposedAction();
		return;
	}
	QTextEdit::dragEnterEvent(e);
}

void TokenEdit::dragMoveEvent(QDragMoveEvent *e)
{
	if (e->mimeData()->hasFormat(TokenButton::mimeType())) {
		setTextCursor(cursorForPosition(e->position().toPoint()));
		e->acceptProposedAction();
		return;
	}
	QTextEdit::dragMoveEvent(e);
}

void TokenEdit::dropEvent(QDropEvent *e)
{
	if (e->mimeData()->hasFormat(TokenButton::mimeType())) {
		QString key = QString::fromUtf8(e->mimeData()->data(TokenButton::mimeType()));
		QTextCursor c = cursorForPosition(e->position().toPoint());
		setTextCursor(c);
		insertToken(key);
		e->acceptProposedAction();
		return;
	}
	QTextEdit::dropEvent(e);
}

// ------------------------------------------------------------------ TokenButton

TokenButton::TokenButton(const QString &key, const QString &text, QWidget *parent)
	: QPushButton(text, parent), key_(key)
{
	setObjectName("arPill");
	setFocusPolicy(Qt::NoFocus);
	setCursor(Qt::PointingHandCursor);
	setToolTip("Click to insert, or drag into a field");
}

void TokenButton::mousePressEvent(QMouseEvent *e)
{
	pressPos_ = e->position().toPoint();
	QPushButton::mousePressEvent(e);
}

void TokenButton::mouseMoveEvent(QMouseEvent *e)
{
	if ((e->buttons() & Qt::LeftButton) && (e->position().toPoint() - pressPos_).manhattanLength() >= QApplication::startDragDistance()) {
		setDown(false);
		auto *m = new QMimeData;
		m->setData(mimeType(), key_.toUtf8());
		QDrag drag(this);
		drag.setMimeData(m);
		drag.setPixmap(grab());
		drag.setHotSpot(e->position().toPoint());
		drag.exec(Qt::CopyAction);
		return;
	}
	QPushButton::mouseMoveEvent(e);
}

// ------------------------------------------------------------------ FlowLayout

FlowLayout::FlowLayout(QWidget *parent, int hSpacing, int vSpacing) : QLayout(parent), h_(hSpacing), v_(vSpacing)
{
	setContentsMargins(0, 0, 0, 0);
}

FlowLayout::~FlowLayout()
{
	while (QLayoutItem *it = takeAt(0))
		delete it;
}

void FlowLayout::addItem(QLayoutItem *item)
{
	items_.append(item);
}

QLayoutItem *FlowLayout::takeAt(int i)
{
	return i >= 0 && i < items_.size() ? items_.takeAt(i) : nullptr;
}

void FlowLayout::setGeometry(const QRect &r)
{
	QLayout::setGeometry(r);
	int need = layoutItems(r);
	// The form layout only knows one row (no height-for-width), so size the host widget to the wrapped height.
	if (QWidget *pw = parentWidget(); pw && need > 0 && pw->height() != need) {
		QMetaObject::invokeMethod(
			pw, [pw, need] {
				if (pw->height() != need)
					pw->setFixedHeight(need);
			},
			Qt::QueuedConnection);
	}
}

QSize FlowLayout::minimumSize() const
{
	QSize s;
	for (QLayoutItem *it : items_)
		s = s.expandedTo(it->minimumSize());
	QMargins m = contentsMargins();
	return s + QSize(m.left() + m.right(), m.top() + m.bottom());
}

int FlowLayout::layoutItems(const QRect &r) const
{
	QMargins m = contentsMargins();
	QRect eff = r.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
	int x = eff.x(), y = eff.y(), rowH = 0;
	for (QLayoutItem *it : items_) {
		QSize s = it->sizeHint();
		if (x + s.width() > eff.right() + 1 && rowH > 0) {
			x = eff.x();
			y += rowH + v_;
			rowH = 0;
		}
		it->setGeometry(QRect(QPoint(x, y), s));
		x += s.width() + h_;
		rowH = qMax(rowH, s.height());
	}
	return y + rowH - r.y() + m.bottom();
}

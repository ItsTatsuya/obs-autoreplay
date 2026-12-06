#pragma once
#include <QLayout>
#include <QPushButton>
#include <QTextEdit>

// A single-line-looking text field whose tokens ({game}, {YYYY}, ...) are atomic pills. Serialises to and from
// the pattern format of naming.hpp. Wraps onto more lines when it is too narrow; Enter is ignored.
class TokenEdit : public QTextEdit {
	Q_OBJECT
public:
	explicit TokenEdit(QWidget *parent = nullptr);
	QString pattern() const;
	void setPattern(const QString &pattern); // does not emit changed()
	void insertToken(const QString &key);    // at the cursor, replacing the selection

	QSize sizeHint() const override;
	QSize minimumSizeHint() const override;

signals:
	void changed();
	void gotFocus();

protected:
	void keyPressEvent(QKeyEvent *e) override;
	void inputMethodEvent(QInputMethodEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void leaveEvent(QEvent *e) override;
	void paintEvent(QPaintEvent *e) override;
	void showEvent(QShowEvent *e) override;
	void focusInEvent(QFocusEvent *e) override;
	void changeEvent(QEvent *e) override;
	void dragEnterEvent(QDragEnterEvent *e) override;
	void dragMoveEvent(QDragMoveEvent *e) override;
	void dropEvent(QDropEvent *e) override;
	bool canInsertFromMimeData(const QMimeData *src) const override;
	void insertFromMimeData(const QMimeData *src) override;
	QMimeData *createMimeDataFromSelection() const override;

private:
	QTextImageFormat pillFormat(const QString &key, const QString &mod);
	void insertPattern(QTextCursor &c, const QString &pattern);
	QString serialize(int from, int to) const;
	int pillAt(const QPoint &viewportPos) const; // document position of the pill under the point, or -1
	void showPillMenu(int pos);
	void fitHeight();
	void updateMargin();
	int chrome() const;
	void notifyIfChanged();
	void updateLineHeight();
	void resetFormat();
	QRect pillRect(int pos) const;   // viewport coordinates
	QRect badgeRect(int pos) const;  // the hover "x", viewport coordinates, clamped into the viewport
	void setHover(int pos);

	int pressPill_ = -1;
	QPoint pressPos_;
	bool quiet_ = false;
	QString lastPattern_; // the pattern last set or reported through changed()
	int hoverPill_ = -1;
	bool swallowRelease_ = false;
	int lineH_ = 0; // height of a QLineEdit in the current style
};

// Pill-shaped insert button. Never takes focus, so the field keeps its cursor; can be dragged into a field.
class TokenButton : public QPushButton {
public:
	TokenButton(const QString &key, const QString &text, QWidget *parent = nullptr);
	static const char *mimeType() { return "application/x-autoreplay-token"; }

protected:
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;

private:
	QString key_;
	QPoint pressPos_;
};

// Left to right layout that wraps onto new rows (Qt's flow layout example).
class FlowLayout : public QLayout {
public:
	explicit FlowLayout(QWidget *parent = nullptr, int hSpacing = 4, int vSpacing = 4);
	~FlowLayout() override;
	void addItem(QLayoutItem *item) override;
	int count() const override { return items_.size(); }
	QLayoutItem *itemAt(int i) const override { return items_.value(i); }
	QLayoutItem *takeAt(int i) override;
	Qt::Orientations expandingDirections() const override { return {}; }
	bool hasHeightForWidth() const override { return false; }
	void setGeometry(const QRect &r) override;
	QSize sizeHint() const override { return minimumSize(); }
	QSize minimumSize() const override;

private:
	int layoutItems(const QRect &r) const;
	QList<QLayoutItem *> items_;
	int h_, v_;
};

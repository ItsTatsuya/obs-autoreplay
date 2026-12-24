#include "settings_page.hpp"
#include "controller.hpp"
#include "overlay.hpp"
#include "sound.hpp"
#include "token_edit.hpp"
#include "voice.hpp"
#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPalette>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QProgressBar>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {

const char *kAmber = "#d29922";
const char *kExtNote = "Clips are saved as .mp4.";
const char *kDefaultPhrase = "obs clip that";
// in the order of Controller's hotkeys
const char *kHotkeyNames[Controller::kHotkeys] = {"Save a clip", "Turn instant replay on or off"};

void openFolder(const QString &dir)
{
	QDir().mkpath(dir);
	QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

QLabel *mutedLabel(const QString &text = QString(), bool wrap = false)
{
	auto *l = new QLabel(text);
	l->setProperty("muted", true);
	l->setWordWrap(wrap);
	QSizePolicy sp(QSizePolicy::Ignored, QSizePolicy::Preferred);
	sp.setHeightForWidth(wrap); // without it a form layout reserves the height of a much narrower label
	l->setSizePolicy(sp);
	return l;
}

// Combos must be able to shrink so nothing needs horizontal scrolling.
void tame(QComboBox *cb)
{
	cb->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	cb->setMinimumContentsLength(6);
	cb->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
}

// A duration in seconds shown the way people say it: "5 min", "4 min 30 s", "45 s".
// Typing "4:30", "5" (minutes), "90 s" or "2 min 15 s" all work.
class DurationSpinBox : public QSpinBox {
public:
	DurationSpinBox(int lo, int hi, int step)
	{
		setRange(lo, hi);
		setSingleStep(step);
	}

	static QString describe(int v)
	{
		const int m = v / 60, sec = v % 60;
		if (m == 0)
			return QString("%1 s").arg(sec);
		if (sec == 0)
			return QString("%1 min").arg(m);
		return QString("%1 min %2 s").arg(m).arg(sec);
	}

protected:
	QString textFromValue(int v) const override { return describe(v); }
	int valueFromText(const QString &text) const override
	{
		bool ok = false;
		int v = parse(text, &ok);
		return ok ? v : value();
	}
	QValidator::State validate(QString &text, int &) const override
	{
		bool ok = false;
		int v = parse(text, &ok);
		if (!ok)
			return text.trimmed().isEmpty() ? QValidator::Intermediate
			       : QRegularExpression(R"(^[0-9\s:minsec]*$)").match(text.toLower()).hasMatch()
				       ? QValidator::Intermediate
				       : QValidator::Invalid;
		return v >= minimum() && v <= maximum() ? QValidator::Acceptable : QValidator::Intermediate;
	}

private:
	static int parse(const QString &raw, bool *ok)
	{
		const QString t = raw.trimmed().toLower();
		*ok = false;
		QRegularExpressionMatch m;
		if ((m = QRegularExpression(R"(^(\d+)\s*:\s*(\d{1,2})$)").match(t)).hasMatch()) { // m:ss
			*ok = true;
			return m.captured(1).toInt() * 60 + m.captured(2).toInt();
		}
		if ((m = QRegularExpression(R"(^(\d+)$)").match(t)).hasMatch()) { // bare number = minutes
			*ok = true;
			return m.captured(1).toInt() * 60;
		}
		m = QRegularExpression(R"(^(?:(\d+)\s*m(?:in)?)?\s*(?:(\d+)\s*s(?:ec)?)?$)").match(t);
		if (m.hasMatch() && (!m.captured(1).isEmpty() || !m.captured(2).isEmpty())) {
			*ok = true;
			return m.captured(1).toInt() * 60 + m.captured(2).toInt();
		}
		return 0;
	}
};

// Scrolling the page must never change a value: combos, spin boxes and sliders only take the mouse wheel once
// they have been clicked (focused); otherwise the wheel event goes on to the scroll area.
class WheelGuard : public QObject {
public:
	using QObject::QObject;
	bool eventFilter(QObject *o, QEvent *e) override
	{
		if (e->type() == QEvent::Wheel) {
			auto *w = static_cast<QWidget *>(o);
			if (!w->hasFocus()) {
				e->ignore(); // propagates to the parent (the scroll area)
				return true;
			}
		}
		return false;
	}
};

void guardWheel(QObject *guard, QWidget *root)
{
	for (QWidget *w : root->findChildren<QWidget *>())
		if (qobject_cast<QComboBox *>(w) || qobject_cast<QAbstractSpinBox *>(w) || qobject_cast<QSlider *>(w)) {
			w->setFocusPolicy(Qt::StrongFocus);
			w->installEventFilter(guard); // installing twice is harmless
		}
}

QSpinBox *newSpin(int lo, int hi, int step, const QString &suffix)
{
	auto *s = new QSpinBox;
	s->setRange(lo, hi);
	s->setSingleStep(step);
	s->setSuffix(suffix);
	return s;
}

} // namespace

// ------------------------------------------------------------------ hotkey capture box

// A click-to-record hotkey field. While recording it polls the physical key state (GetAsyncKeyState) instead of
// relying on key events, so combinations that another program grabs system-wide (ShadowPlay, Discord, ...) can
// still be recorded. Esc cancels, Backspace / Delete clears; the first non-modifier key completes the combo.
class HotkeyEdit : public QLineEdit {
public:
	std::function<void(const HotkeyCombo &)> onCaptured;

	HotkeyEdit()
	{
		setReadOnly(true);
		setPlaceholderText("Not set");
		setCursor(Qt::PointingHandCursor);
		setContextMenuPolicy(Qt::NoContextMenu);
		setToolTip("Click, then press the keys. Esc cancels, Backspace clears.");
		setProperty("noDirty", true);
		poll_.setInterval(10);
		QObject::connect(&poll_, &QTimer::timeout, [this] { tick(); });
	}
	~HotkeyEdit() override { release(); }

	void setCombo(const HotkeyCombo &c)
	{
		combo_ = c;
		if (st_ != St::Capturing)
			showCombo();
	}
	HotkeyCombo combo() const { return combo_; }
	void setByUser(const HotkeyCombo &c)
	{
		setCombo(c);
		if (onCaptured)
			onCaptured(c);
	}

protected:
	void mousePressEvent(QMouseEvent *e) override
	{
		e->accept();
		if (e->button() == Qt::LeftButton && st_ != St::Capturing) {
			setFocus(Qt::MouseFocusReason);
			start();
		}
	}
	void mouseDoubleClickEvent(QMouseEvent *e) override { e->accept(); }
	void mouseMoveEvent(QMouseEvent *e) override { e->accept(); }
	void keyPressEvent(QKeyEvent *e) override
	{
		if (st_ != St::Idle) { // keys belong to the capture (and to its tail until they are released)
			e->accept();
			return;
		}
		switch (e->key()) {
		case Qt::Key_Return:
		case Qt::Key_Enter:
		case Qt::Key_Space:
			start();
			e->accept();
			return;
		case Qt::Key_Backspace:
		case Qt::Key_Delete:
			setByUser(HotkeyCombo());
			e->accept();
			return;
		default:
			e->ignore(); // Esc, Tab etc. behave as usual
		}
	}
	void keyReleaseEvent(QKeyEvent *e) override
	{
		if (st_ != St::Idle)
			e->accept();
		else
			QLineEdit::keyReleaseEvent(e);
	}
	bool event(QEvent *e) override
	{
		// keep dialog shortcuts / mnemonics (Alt+A = Apply ...) from firing while keys are being recorded
		if (e->type() == QEvent::ShortcutOverride && st_ != St::Idle) {
			e->accept();
			return true;
		}
		return QLineEdit::event(e);
	}
	bool focusNextPrevChild(bool next) override { return st_ == St::Idle ? QLineEdit::focusNextPrevChild(next) : false; }
	void focusOutEvent(QFocusEvent *e) override
	{
		QLineEdit::focusOutEvent(e);
		if (st_ == St::Capturing)
			finish(false, HotkeyCombo());
	}
	void hideEvent(QHideEvent *e) override
	{
		QLineEdit::hideEvent(e);
		if (st_ != St::Idle) {
			if (st_ == St::Capturing)
				showCombo();
			release();
		}
	}

private:
	enum class St { Idle, Capturing, Draining };

	static bool isDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }
	static bool skipVk(int vk)
	{
		return vk == VK_LBUTTON || vk == VK_RBUTTON || (vk >= VK_SHIFT && vk <= VK_MENU) ||
		       (vk >= VK_LSHIFT && vk <= VK_RMENU) || vk == VK_LWIN || vk == VK_RWIN || vk == VK_PACKET;
	}

	void start()
	{
		for (int vk = 1; vk < 256; vk++)
			prev_[vk] = !skipVk(vk) && isDown(vk);
		st_ = St::Capturing;
		clock_.start();
		if (!suspended_) { // start() can run again while Draining; hold exactly one suspension per edit
			suspended_ = true;
			Controller::get().setHotkeysSuspended(true);
		}
		setStyleSheet("QLineEdit { border: 1px solid palette(highlight); }");
		setText(QString::fromUtf8("Press keys…"));
		poll_.start();
	}
	void finish(bool accept, const HotkeyCombo &c)
	{
		st_ = St::Draining; // swallow the key events still queued for this combo until everything is released
		clock_.start();
		setStyleSheet(QString());
		if (accept)
			setByUser(c);
		else
			showCombo();
	}
	void release()
	{
		poll_.stop();
		st_ = St::Idle;
		setStyleSheet(QString());
		if (suspended_) {
			suspended_ = false;
			Controller::get().setHotkeysSuspended(false);
		}
	}
	void showCombo() { setText(Controller::comboText(combo_)); }

	void tick()
	{
		bool any = false;
		bool now[256] = {};
		for (int vk = 1; vk < 256; vk++) {
			if (vk == VK_LBUTTON || vk == VK_RBUTTON)
				continue;
			now[vk] = isDown(vk);
			any = any || now[vk];
		}
		if (st_ == St::Draining) {
			if (!any || clock_.elapsed() > 3000)
				release();
			return;
		}
		if (clock_.elapsed() > 15000) {
			finish(false, HotkeyCombo());
			return;
		}
		const bool ctrl = now[VK_CONTROL], alt = now[VK_MENU], shift = now[VK_SHIFT], win = now[VK_LWIN] || now[VK_RWIN];
		const bool mods = ctrl || alt || shift || win;
		for (int vk = 1; vk < 256; vk++) {
			if (skipVk(vk) || !now[vk] || prev_[vk])
				continue;
			if (vk == VK_ESCAPE && !mods) {
				finish(false, HotkeyCombo());
				return;
			}
			if ((vk == VK_BACK || vk == VK_DELETE) && !mods) {
				finish(true, HotkeyCombo());
				return;
			}
			HotkeyCombo c = Controller::comboFromVirtualKey(vk, ctrl, alt, shift, win);
			if (!c.isEmpty()) {
				finish(true, c);
				return;
			}
		}
		for (int vk = 1; vk < 256; vk++)
			if (!skipVk(vk))
				prev_[vk] = now[vk];
		// live preview of the modifiers held so far
		QStringList p;
		if (ctrl)
			p << "Ctrl";
		if (alt)
			p << "Alt";
		if (shift)
			p << "Shift";
		if (win)
			p << "Win";
		const QString t = p.isEmpty() ? QString::fromUtf8("Press keys…") : p.join("+") + QString::fromUtf8("+…");
		if (text() != t)
			setText(t);
	}

	HotkeyCombo combo_;
	St st_ = St::Idle;
	bool suspended_ = false; // this edit holds one Controller::setHotkeysSuspended(true)
	bool prev_[256] = {};
	QTimer poll_;
	QElapsedTimer clock_;
};

// ------------------------------------------------------------------ form helpers

QGroupBox *SettingsPage::addGroup(QVBoxLayout *page, const QString &title)
{
	auto *g = new QGroupBox(title);
	new QVBoxLayout(g);
	page->addWidget(g);
	return g;
}

QFormLayout *SettingsPage::addForm(QGroupBox *g)
{
	auto *f = new QFormLayout;
	f->setRowWrapPolicy(QFormLayout::DontWrapRows);
	f->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	f->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
	f->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
	static_cast<QVBoxLayout *>(g->layout())->addLayout(f);
	forms_[tabs_->count() - 1] << f;
	return f;
}

void SettingsPage::addRow(QFormLayout *f, const QString &label, QWidget *field)
{
	// OBS's own settings pages use labels without a trailing colon
	QString l = label;
	if (l.endsWith(':'))
		l.chop(1);
	f->addRow(l, field);
	rowForm_.insert(field, f);
}

void SettingsPage::addRow(QFormLayout *f, QWidget *field)
{
	f->addRow(QString(), field);
	rowForm_.insert(field, f);
}

// A sentence of explanation under the setting it belongs to.
QLabel *SettingsPage::addHint(QFormLayout *f, const QString &text)
{
	QLabel *l = mutedLabel(text, true);
	addRow(f, l);
	return l;
}

void SettingsPage::showRow(QWidget *field, bool on)
{
	if (QFormLayout *f = rowForm_.value(field))
		f->setRowVisible(field, on);
}

void SettingsPage::equalizeLabels(const QList<QFormLayout *> &forms)
{
	int w = 0;
	for (QFormLayout *f : forms)
		for (int r = 0; r < f->rowCount(); r++)
			if (QLayoutItem *it = f->itemAt(r, QFormLayout::LabelRole))
				if (it->widget())
					w = qMax(w, it->widget()->sizeHint().width());
	// One label column per tab, right-aligned and vertically centred on its field; fields fill
	// the width, exactly like OBS's own pages.
	for (QFormLayout *f : forms)
		for (int r = 0; r < f->rowCount(); r++) {
			QWidget *field = nullptr;
			if (QLayoutItem *fi = f->itemAt(r, QFormLayout::FieldRole))
				field = fi->widget();
			QLayoutItem *it = f->itemAt(r, QFormLayout::LabelRole);
			auto *lbl = it ? qobject_cast<QLabel *>(it->widget()) : nullptr;
			if (!lbl)
				continue;
			lbl->setMinimumWidth(w);
			int fh = field ? field->sizeHint().height() : 0;
			auto *text = qobject_cast<QLabel *>(field);
			if (text && text->wordWrap()) {
				lbl->setAlignment(Qt::AlignRight | Qt::AlignTop); // level with the first line
			} else if (fh > 48) {
				// tall field (list, multi-line text): label sits level with its first line
				lbl->setAlignment(Qt::AlignRight | Qt::AlignTop);
				lbl->setContentsMargins(0, 6, 0, 0);
				lbl->setMinimumHeight(fh);
			} else {
				lbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
				lbl->setMinimumHeight(fh);
			}
		}
}

// ------------------------------------------------------------------ construction

// A tab with its own scroll area; returns the layout its groups go into.
QVBoxLayout *SettingsPage::addTab(const QString &title)
{
	auto *sa = new QScrollArea;
	sa->setWidgetResizable(true);
	sa->setFrameShape(QFrame::NoFrame);
	sa->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	auto *body = new QWidget;
	auto *lay = new QVBoxLayout(body);
	lay->setContentsMargins(9, 0, 9, 0);
	lay->setSpacing(10);
	sa->setWidget(body);
	stack_->addWidget(sa);
	tabs_->addTab(title);
	forms_.append(QList<QFormLayout *>());
	return lay;
}

SettingsPage::SettingsPage(QWidget *parent) : QWidget(parent)
{
	setObjectName("arPage");
	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->setSpacing(8);
	lblPending_ = new QLabel; // only there while something needs attention
	lblPending_->setWordWrap(true);
	lblPending_->setContentsMargins(9, 0, 9, 0);
	lblPending_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	lblPending_->setStyleSheet(QString("color: %1;").arg(kAmber));
	lblPending_->hide();
	outer->addWidget(lblPending_);
	tabs_ = new QTabBar;
	tabs_->setDrawBase(false);
	tabs_->setExpanding(false);
	tabs_->setUsesScrollButtons(true);
	stack_ = new QStackedWidget;
	auto *tabRow = new QHBoxLayout; // in line with the cards below
	tabRow->setContentsMargins(9, 0, 9, 0);
	tabRow->addWidget(tabs_, 1);
	outer->addLayout(tabRow);
	outer->addWidget(stack_, 1);

	const QList<QPair<QString, void (SettingsPage::*)(QVBoxLayout *)>> pages = {
		{"Basics", &SettingsPage::buildBasics},    {"Quality", &SettingsPage::buildVideo},
		{"Audio", &SettingsPage::buildAudio},      {"Hotkeys", &SettingsPage::buildHotkeys},
		{"Voice", &SettingsPage::buildVoice},      {"Alerts", &SettingsPage::buildAlerts},
		{"File names", &SettingsPage::buildClips}, {"Advanced", &SettingsPage::buildAdvanced},
	};
	for (const auto &p : pages) {
		QVBoxLayout *lay = addTab(p.first);
		(this->*p.second)(lay);
		lay->addStretch(1);
	}
	static int lastTab = 0; // remembered while OBS runs
	connect(tabs_, &QTabBar::currentChanged, this, [this](int i) {
		lastTab = i;
		stack_->setCurrentIndex(i);
	});
	tabs_->setCurrentIndex(lastTab);
	stack_->setCurrentIndex(lastTab);

	setStyleSheet(R"(
QTabBar::tab { padding: 6px 12px; }
QListWidget#arExcluded { border: 1px solid palette(mid); border-radius: 4px; }
QToolButton#arTrack { border: 1px solid palette(mid); border-radius: 3px; padding: 1px; min-width: 18px; }
QPushButton#arPill { background: palette(button); color: palette(button-text); border: 1px solid palette(mid); border-radius: 10px; padding: 2px 10px; min-height: 16px; }
QPushButton#arPill:hover { background: palette(highlight); color: palette(highlighted-text); border-color: palette(highlight); }
QLabel#arSaves { background: palette(base); border-radius: 3px; padding: 6px 8px; }
QToolButton#arTrack:checked { background: #2f6fed; color: white; border: 1px solid #2f6fed; }
)");

	for (auto *cb : stack_->findChildren<QComboBox *>())
		if (!cb->property("noDirty").toBool())
			tame(cb);
	for (const QList<QFormLayout *> &forms : forms_)
		equalizeLabels(forms);
	hookDirty(stack_);
	auto *guard = new WheelGuard(this);
	guard->setObjectName("arWheelGuard");
	guardWheel(guard, stack_);

	timer_ = new QTimer(this);
	timer_->setInterval(1000);
	connect(timer_, &QTimer::timeout, this, [this] { refreshStatus(true); });
	meterTimer_ = new QTimer(this); // the voice level meter moves only while its tab is open
	meterTimer_->setInterval(100);
	connect(meterTimer_, &QTimer::timeout, this, [this] {
		if (tabs_->tabText(tabs_->currentIndex()) != "Voice")
			return;
		voiceMeter_->setValue((int)(VoiceTrigger::level() * 100.0f));
	});

	reloadFromConfig();
	applyMuted();
}

// Everything most people ever need, in the words they would use.
void SettingsPage::buildBasics(QVBoxLayout *page)
{
	QFormLayout *fr = addForm(addGroup(page, "Instant replay"));
	QFormLayout *f = addForm(addGroup(page, "What to record"));
	cmbTrigger_ = new QComboBox;
	cmbTrigger_->addItem("As soon as OBS opens", "obs_start");
	cmbTrigger_->addItem("When I launch a game", "game_launch");
	cmbTrigger_->addItem("Only when I turn it on", "manual");
	cmbMode_ = new QComboBox;
	cmbMode_->addItem("My game, or the desktop when no game is running", "game_and_desktop");
	cmbMode_->addItem("Only games", "game_only");
	cmbMode_->addItem("Only the desktop", "desktop_only");
	cmbMonitor_ = new QComboBox;
	spnSeconds_ = new DurationSpinBox(10, 3600, 30);
	chkStopExit_ = new QCheckBox("Turn off when the game closes");
	spnGrace_ = newSpin(0, 3600, 1, " s");
	edtDir_ = new QLineEdit;
	auto *btnBrowse = new QPushButton("Browse");
	auto *btnOpen = new QPushButton("Open");
	btnOpen->setToolTip("Open the folder in Explorer");
	auto *wDir = new QWidget;
	auto *h = new QHBoxLayout(wDir);
	h->setContentsMargins(0, 0, 0, 0);
	h->addWidget(edtDir_, 1);
	h->addWidget(btnBrowse);
	h->addWidget(btnOpen);

	lblGraceAfter_ = new QLabel("after");
	auto *wStop = new QWidget; // checkbox + its value on one line, the value only while the checkbox is on
	auto *hs = new QHBoxLayout(wStop);
	hs->setContentsMargins(0, 0, 0, 0);
	hs->setSpacing(8);
	hs->addWidget(chkStopExit_);
	hs->addSpacing(6);
	hs->addWidget(lblGraceAfter_);
	hs->addWidget(spnGrace_);
	hs->addStretch(1);
	spnGrace_->setFixedWidth(140);
	addRow(fr, "Turn on:", cmbTrigger_);
	addRow(fr, wStop);
	addRow(fr, "Clips save the last:", spnSeconds_);
	addRow(fr, "Save clips in:", wDir);
	addRow(f, "Record:", cmbMode_);
	addRow(f, "Monitor:", cmbMonitor_);

	connect(btnBrowse, &QPushButton::clicked, this, [this] {
		QString d = QFileDialog::getExistingDirectory(this, "Save clips in", edtDir_->text());
		if (!d.isEmpty()) {
			edtDir_->setText(QDir::toNativeSeparators(d));
			markDirty();
		}
	});
	connect(btnOpen, &QPushButton::clicked, this, [this] { openFolder(edtDir_->text()); });
	connect(edtDir_, &QLineEdit::textChanged, this, [this] { updateNamingPreview(); });
	connect(chkStopExit_, &QCheckBox::toggled, this, [this] { updateVisibility(); });
	connect(cmbMode_, &QComboBox::currentIndexChanged, this, [this](int) { updateVisibility(); });
	connect(cmbTrigger_, &QComboBox::currentIndexChanged, this, [this](int) { updateVisibility(); });
}

void SettingsPage::buildClips(QVBoxLayout *page)
{
	QFormLayout *f = addForm(addGroup(page, "How clips are named"));
	// clip naming: a preset, plus two pattern fields built from text and token pills
	cmbNaming_ = new QComboBox;
	cmbNaming_->setProperty("noDirty", true); // dirty only when a preset actually changes the patterns
	for (const Naming::Preset &p : Naming::presets())
		cmbNaming_->addItem(p.title, p.id);
	cmbNaming_->addItem("Custom", "custom");
	edtFile_ = new TokenEdit;
	edtFile_->setPlaceholderText("Replay");
	lastTok_ = edtFile_;
	auto *lblExt = new QLabel(".mp4");
	lblExt->setProperty("muted", true);
	lblExt->setToolTip(kExtNote);
	auto *wFile = new QWidget;
	auto *hf = new QHBoxLayout(wFile);
	hf->setContentsMargins(0, 0, 0, 0);
	hf->addWidget(edtFile_, 1);
	hf->addWidget(lblExt);
	addRow(f, "Style:", cmbNaming_);
	// up to four subfolder levels, one row each; only as many as needed are shown
	for (int i = 0; i < SUB_MAX; i++) {
		edtSub_[i] = new TokenEdit;
		edtSub_[i]->setPlaceholderText(i == 0 ? "None, save straight into the output folder" : "Empty folders are skipped");
		subRow_[i] = new QWidget;
		auto *hs = new QHBoxLayout(subRow_[i]);
		hs->setContentsMargins(0, 0, 0, 0);
		hs->setSpacing(4);
		hs->addWidget(edtSub_[i], 1);
		if (i > 0) {
			auto *rm = new QToolButton;
			rm->setText(QString::fromUtf8("✕"));
			rm->setAutoRaise(true);
			rm->setToolTip("Remove this subfolder");
			rm->setFocusPolicy(Qt::NoFocus);
			hs->addWidget(rm);
			connect(rm, &QToolButton::clicked, this, [this, i] { removeSubfolder(i); });
		}
		addRow(f, i == 0 ? QString("Subfolder") : QString("Subfolder %1").arg(i + 1), subRow_[i]);
	}
	auto *btnAddSub = new QPushButton("Add subfolder");
	btnAddSub->setObjectName("arPill");
	btnAddSub->setFocusPolicy(Qt::NoFocus);
	btnAddSub->setCursor(Qt::PointingHandCursor);
	wAddSub_ = new QWidget;
	{
		auto *ha = new QHBoxLayout(wAddSub_);
		ha->setContentsMargins(0, 0, 0, 0);
		ha->addWidget(btnAddSub);
		ha->addStretch(1);
	}
	connect(btnAddSub, &QPushButton::clicked, this, [this] {
		if (subCount_ >= SUB_MAX)
			return;
		setSubCount(subCount_ + 1);
		edtSub_[subCount_ - 1]->setFocus();
	});
	addRow(f, wAddSub_);
	addRow(f, "File name:", wFile);
	QLabel *hint = mutedLabel("Type text between values. Click a value to change it; hover it and press "
				  "× to remove it.", true);
	QFont hf2 = hint->font();
	if (hf2.pointSizeF() > 0)
		hf2.setPointSizeF(hf2.pointSizeF() * 0.92);
	hint->setFont(hf2);
	// one line: a word-wrapped label in a form layout gets sized for a narrow width and leaves gaps around it
	hint->setWordWrap(false);
	hint->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	addRow(f, hint);

	auto *wIns = new QWidget;
	auto *flow = new FlowLayout(wIns);
	for (const QString &k : Naming::mainTokens()) {
		auto *b = new TokenButton(k, Naming::tokenTitle(k));
		connect(b, &QPushButton::clicked, this, [this, k] { insertNamingToken(k); });
		flow->addWidget(b);
	}
	auto *btnMore = new QPushButton(QString::fromUtf8("More \u25BE"));
	btnMore->setObjectName("arPill");
	btnMore->setFocusPolicy(Qt::NoFocus);
	connect(btnMore, &QPushButton::clicked, this, [this, btnMore] {
		QMenu m(this);
		Naming::NameContext ctx = namingContext();
		for (const QString &k : Naming::moreTokens()) {
			QString ex = Naming::tokenValue(k, QString(), ctx);
			QAction *a = m.addAction(ex.isEmpty() ? Naming::tokenTitle(k) : Naming::tokenTitle(k) + "\t" + ex);
			connect(a, &QAction::triggered, this, [this, k] { insertNamingToken(k); });
		}
		m.exec(btnMore->mapToGlobal(QPoint(0, btnMore->height())));
	});
	flow->addWidget(btnMore);
	addRow(f, "Insert:", wIns);

	lblSaves_ = new QLabel;
	lblSaves_->setObjectName("arSaves");
	lblSaves_->setTextFormat(Qt::RichText);
	lblSaves_->setWordWrap(true);
	lblSaves_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	lblSaves_->setToolTip(kExtNote);
	addRow(f, "Example:", lblSaves_);
	lblNameWarn_ = new QLabel;
	lblNameWarn_->setWordWrap(true);
	lblNameWarn_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	lblNameWarn_->setStyleSheet(QString("color: %1;").arg(kAmber));
	addRow(f, lblNameWarn_);
	showRow(lblNameWarn_, false);

	setSubCount(1);
	for (TokenEdit *e : {edtSub_[0], edtSub_[1], edtSub_[2], edtSub_[3], edtFile_}) {
		connect(e, &TokenEdit::gotFocus, this, [this, e] { lastTok_ = e; });
		connect(e, &TokenEdit::changed, this, [this] { onNamingEdited(); });
	}
	connect(cmbNaming_, &QComboBox::activated, this, [this](int) {
		QString id = cmbNaming_->currentData().toString();
		for (const Naming::Preset &p : Naming::presets())
			if (id == p.id && (folderPattern() != QString::fromUtf8(p.folder) ||
					   edtFile_->pattern() != QString::fromUtf8(p.file))) {
				setFolderPattern(QString::fromUtf8(p.folder));
				edtFile_->setPattern(QString::fromUtf8(p.file));
				markDirty();
			}
		syncNamingCombo(); // "Custom" on patterns that match a preset snaps back to that preset
		updateNamingPreview();
	});
	connect(spnSeconds_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this] { updateNamingPreview(); });
}

// The subfolder rows hold one folder level each; the stored pattern joins the non-empty ones with a backslash.
QString SettingsPage::folderPattern() const
{
	QStringList parts;
	for (int i = 0; i < subCount_; i++) {
		QString p = edtSub_[i]->pattern();
		if (!p.isEmpty())
			parts << p;
	}
	return parts.join(QChar(0x5C));
}

void SettingsPage::setFolderPattern(const QString &pattern)
{
	QStringList lv = pattern.split(QChar(0x5C), Qt::SkipEmptyParts);
	if (lv.size() > SUB_MAX) { // edge case: more levels than rows, fold the extras into the last row
		QStringList rest = lv.mid(SUB_MAX - 1);
		lv = lv.mid(0, SUB_MAX - 1);
		lv << rest.join("-");
	}
	for (int i = 0; i < SUB_MAX; i++)
		edtSub_[i]->setPattern(i < lv.size() ? lv[i] : QString());
	setSubCount(qMax(1, (int)lv.size()));
}

void SettingsPage::setSubCount(int n)
{
	subCount_ = qBound(1, n, SUB_MAX);
	for (int i = 0; i < SUB_MAX; i++) {
		showRow(subRow_[i], i < subCount_);
		if (i >= subCount_) {
			edtSub_[i]->setPattern(QString());
			if (lastTok_ == edtSub_[i])
				lastTok_ = edtFile_;
		}
	}
	showRow(wAddSub_, subCount_ < SUB_MAX);
}

void SettingsPage::removeSubfolder(int k)
{
	if (k < 1 || k >= subCount_)
		return;
	for (int i = k; i < subCount_ - 1; i++)
		edtSub_[i]->setPattern(edtSub_[i + 1]->pattern());
	if (lastTok_ == edtSub_[subCount_ - 1])
		lastTok_ = edtSub_[qMin(k, subCount_ - 2)];
	setSubCount(subCount_ - 1);
	onNamingEdited();
}

Naming::NameContext SettingsPage::namingContext() const
{
	Naming::NameContext ctx = Controller::get().previewNameContext(cmbScale_ ? cmbScale_->currentData().toString() : QString());
	ctx.lenSec = spnSeconds_->value();
	ctx.when = exampleTime_; // fixed while the page is open, so the preview does not need a timer
	return ctx;
}

void SettingsPage::insertNamingToken(const QString &key)
{
	(lastTok_ ? lastTok_ : edtFile_)->insertToken(key);
}

void SettingsPage::onNamingEdited()
{
	syncNamingCombo();
	updateNamingPreview();
	markDirty();
}

// Selects the preset that matches both patterns exactly, else "Custom".
void SettingsPage::syncNamingCombo()
{
	QString fp = folderPattern(), np = edtFile_->pattern(), id = "custom";
	for (const Naming::Preset &p : Naming::presets())
		if (fp == QString::fromUtf8(p.folder) && np == QString::fromUtf8(p.file)) {
			id = p.id;
			break;
		}
	QSignalBlocker b(cmbNaming_);
	selectCombo(cmbNaming_, id);
}

void SettingsPage::updateNamingPreview()
{
	if (!lblSaves_ || !spnSeconds_)
		return;
	const QString fp = folderPattern(), np = edtFile_->pattern();
	Naming::Result r = Naming::expand(fp, np, namingContext());

	QString root = QDir::toNativeSeparators(edtDir_->text().trimmed().isEmpty() ? Config::defaultOutputDir()
										      : edtDir_->text().trimmed());
	if (!root.endsWith('\\'))
		root += '\\';
	const QChar zw(0x200B); // lets a long path wrap after a backslash
	bool dark = palette().color(QPalette::Window).lightness() < 128;
	QColor a = palette().color(QPalette::WindowText), b = palette().color(QPalette::Window);
	QColor dim((a.red() * 6 + b.red() * 4) / 10, (a.green() * 6 + b.green() * 4) / 10, (a.blue() * 6 + b.blue() * 4) / 10);
	auto span = [](const QString &color, const QString &t) {
		return QString("<span style=\"color:%1\">%2</span>").arg(color, t.toHtmlEscaped());
	};
	QString html = "<span style=\"font-family:Consolas,'Cascadia Mono',monospace\">" + span(dim.name(), root + zw);
	for (const QString &d : r.folders)
		html += span(dark ? "#e6c068" : "#9a6a00", d + '\\' + zw);
	html += span(dark ? "#9cdfff" : "#0a6aa1", r.file + ".mp4") + "</span>";
	if (lblSaves_->text() != html)
		lblSaves_->setText(html);

	auto badLiterals = [](const QList<Naming::Part> &parts) {
		for (const Naming::Part &p : parts)
			if (!p.token && Naming::hasInvalidChars(p.text, true))
				return true;
		return false;
	};
	const QList<Naming::Part> fpParts = Naming::parse(fp);
	const QList<Naming::Part> npParts = Naming::parse(np);
	bool hasSs = false;
	for (const Naming::Part &p : npParts)
		if (p.token && p.key == QLatin1String("ss")) {
			hasSs = true;
			break;
		}
	QStringList w;
	if (badLiterals(fpParts) || badLiterals(npParts))
		w << "These characters can't be used in Windows names and will become _ :  < > : \" / | ? *";
	if (!hasSs)
		w << "Without Second, clips saved in the same minute get (2), (3)... added to the end.";
	for (QString &t : w)
		t = QString::fromUtf8("\u26A0 ") + t;
	QString txt = w.join('\n');
	if (lblNameWarn_->text() != txt)
		lblNameWarn_->setText(txt);
	showRow(lblNameWarn_, !w.isEmpty());
}

void SettingsPage::buildVideo(QVBoxLayout *page)
{
	QFormLayout *f = addForm(addGroup(page, "Picture"));
	cmbPreset_ = new QComboBox;
	cmbPreset_->addItem("Balanced: smaller files, uses less memory", "balanced");
	cmbPreset_->addItem("High: sharp (recommended)", "high");
	cmbPreset_->addItem("Ultra: large files, uses the most memory", "ultra");
	cmbPreset_->addItem("Custom: set the details myself", "custom");
	cmbRate_ = new QComboBox;
	cmbRate_->addItem("Constant quality (CQP)", "cqp");
	cmbRate_->addItem("Variable bitrate (VBR)", "vbr");
	sldQuality_ = new QSlider(Qt::Horizontal);
	sldQuality_->setRange(14, 30);
	lblQuality_ = new QLabel;
	lblQuality_->setMinimumWidth(110);
	wQuality_ = new QWidget;
	{
		auto *h = new QHBoxLayout(wQuality_);
		h->setContentsMargins(0, 0, 0, 0);
		h->addWidget(sldQuality_, 1);
		h->addWidget(lblQuality_);
	}
	spnTarget_ = newSpin(1, 500, 1, " Mbps");
	spnMax_ = newSpin(1, 500, 1, " Mbps");
	cmbNvPreset_ = new QComboBox;
	for (const char *p : {"p3", "p4", "p5", "p6", "p7"})
		cmbNvPreset_->addItem(QString("%1%2").arg(p).arg(QString(p) == "p3" ? " (fastest)" : QString(p) == "p7" ? " (best quality)" : ""), p);
	cmbScale_ = new QComboBox;
	cmbScale_->addItem("Same as OBS", "canvas");
	cmbScale_->addItem("1440p", "1440");
	cmbScale_->addItem("1080p", "1080");
	cmbScale_->addItem("720p", "720");
	addRow(f, "Picture quality:", cmbPreset_);
	addRow(f, "Rate control:", cmbRate_);
	addRow(f, "Quality level:", wQuality_);
	addRow(f, "Target bitrate:", spnTarget_);
	addRow(f, "Max bitrate:", spnMax_);
	addRow(f, "NVENC preset:", cmbNvPreset_);
	addRow(f, "Resolution:", cmbScale_);
	lblMemory_ = mutedLabel(QString(), true);
	addRow(f, "Memory use:", lblMemory_);
	connect(cmbScale_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { updateNamingPreview(); });

	connect(sldQuality_, &QSlider::valueChanged, this, [this](int) {
		updateQualityLabel();
		syncPresetCombo();
	});
	connect(cmbNvPreset_, &QComboBox::currentIndexChanged, this, [this](int) { syncPresetCombo(); });
	connect(cmbRate_, &QComboBox::currentIndexChanged, this, [this](int) {
		syncPresetCombo();
		updateVisibility();
	});
	connect(cmbPreset_, &QComboBox::activated, this, [this](int) {
		QString p = cmbPreset_->currentData().toString();
		if (p == "custom") {
			customForced_ = true;
			updateVisibility();
			markDirty();
			return;
		}
		customForced_ = false;
		int q = p == "balanced" ? 23 : p == "high" ? 20 : 16;
		cmbRate_->setCurrentIndex(cmbRate_->findData("cqp"));
		sldQuality_->setValue(q);
		selectCombo(cmbNvPreset_, "p3");
		syncPresetCombo();
		updateVisibility();
		markDirty();
	});
}

void SettingsPage::buildAudio(QVBoxLayout *page)
{
	buildInputs(page);
	QFormLayout *f = addForm(addGroup(page, "Tracks"));
	cmbAudio_ = new QComboBox;
	for (int b : {128, 160, 192, 256, 320})
		cmbAudio_->addItem(QString("%1 kbps").arg(b), b);
	spnTracks_ = newSpin(1, 6, 1, QString());
	addRow(f, "Number of tracks:", spnTracks_);
	for (int i = 0; i < 6; i++) {
		edtTrack_[i] = new QLineEdit;
		edtTrack_[i]->setPlaceholderText(QString("Track %1").arg(i + 1));
		addRow(f, QString("Track %1 name:").arg(i + 1), edtTrack_[i]);
		connect(edtTrack_[i], &QLineEdit::textChanged, this, [this] { updateTrackUi(); });
	}
	addHint(f, "Players use track 1. The other tracks are for editing, for example to lower your voice afterwards.");
	addRow(f, "Bitrate per track:", cmbAudio_);
	connect(spnTracks_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this] { updateTrackUi(); });
}

void SettingsPage::buildInputs(QVBoxLayout *page)
{
	QGroupBox *g = addGroup(page, "What is recorded");
	auto *v = static_cast<QVBoxLayout *>(g->layout());
	v->addWidget(mutedLabel("Tick a source to record it, and pick the tracks it goes to."));
	lblInputsOwn_ = mutedLabel("With your own scenes, Desktop (OBS), Mic (OBS) and Game inputs are ignored: the "
				   "audio sources in your scenes are recorded on the tracks set in OBS's Advanced "
				   "Audio Properties. Device and application inputs still work.",
				   true);
	lblInputsOwn_->hide();
	v->addWidget(lblInputsOwn_);
	inputsGrid_ = new QGridLayout;
	inputsGrid_->setHorizontalSpacing(8);
	inputsGrid_->setVerticalSpacing(6);
	const int stretch[6] = {0, 2, 2, 3, 0, 0};
	const char *titles[6] = {"", "Name", "Source", "Device / app", "Tracks", ""};
	for (int c = 0; c < 6; c++) {
		inputsGrid_->setColumnStretch(c, stretch[c]);
		auto *l = mutedLabel(titles[c], false);
		inputHeaders_ << l;
		inputsGrid_->addWidget(l, 0, c);
	}
	v->addLayout(inputsGrid_);
	auto *btnAdd = new QPushButton("Add a source");
	v->addWidget(btnAdd, 0, Qt::AlignLeft);
	connect(btnAdd, &QPushButton::clicked, this, [this] {
		AudioInput a;
		a.name = "Audio input";
		a.type = "output_device";
		a.tracks = 1;
		addInputRow(a);
		updateTrackUi();
		markDirty();
	});
}

void SettingsPage::buildAlerts(QVBoxLayout *page)
{
	QFormLayout *f = addForm(addGroup(page, "Pop-up"));
	QFormLayout *fs = addForm(addGroup(page, "Sound"));
	chkOverlay_ = new QCheckBox("Show a pop-up when a clip is saved");
	cmbCorner_ = new QComboBox;
	cmbCorner_->addItem("Top left", 0);
	cmbCorner_->addItem("Top right", 1);
	cmbCorner_->addItem("Bottom left", 2);
	cmbCorner_->addItem("Bottom right", 3);
	cmbCorner_->addItem("Top centre", 4);
	cmbCorner_->addItem("Bottom centre", 5);
	cmbPopup_ = new QComboBox;
	for (const Overlay::StyleInfo &s : Overlay::kStyles)
		cmbPopup_->addItem(s.name, QString(s.id));
	spnPopup_ = new QSpinBox;
	spnPopup_->setRange(1, 10);
	spnPopup_->setSuffix(" s");

	// Sound: style combo + preview button
	cmbSound_ = new QComboBox;
	for (const Sound::Style &s : Sound::kFiles)
		cmbSound_->addItem(s.name, QString(s.id));
	cmbSound_->insertSeparator(cmbSound_->count());
	cmbSound_->addItem("Tick", "tick");
	cmbSound_->addItem("Windows sound", "system");
	cmbSound_->addItem("Off", "off");
	auto *btnPlay = new QPushButton("Listen");
	wSound_ = new QWidget;
	{
		auto *h = new QHBoxLayout(wSound_);
		h->setContentsMargins(0, 0, 0, 0);
		h->setSpacing(6);
		h->addWidget(cmbSound_, 1);
		h->addWidget(btnPlay);
	}
	// Volume: slider + percentage
	sldVolume_ = new QSlider(Qt::Horizontal);
	sldVolume_->setRange(0, 100);
	sldVolume_->setSingleStep(5);
	sldVolume_->setPageStep(10);
	lblVolume_ = new QLabel;
	lblVolume_->setMinimumWidth(40);
	wVolume_ = new QWidget;
	{
		auto *h = new QHBoxLayout(wVolume_);
		h->setContentsMargins(0, 0, 0, 0);
		h->setSpacing(10);
		h->addWidget(sldVolume_, 1);
		h->addWidget(lblVolume_);
	}
	auto *btnTest = new QPushButton("Try pop-up and sound");
	btnTest->setToolTip("Shows the pop-up and plays the sound with the settings above (before Apply)");
	auto *wTest = new QWidget;
	{
		auto *h = new QHBoxLayout(wTest);
		h->setContentsMargins(0, 0, 0, 0);
		h->addWidget(btnTest);
		h->addStretch(1);
	}

	addRow(f, chkOverlay_);
	addRow(f, "Style:", cmbPopup_);
	addRow(f, "Position:", cmbCorner_);
	addRow(f, "Show for:", spnPopup_);
	addHint(f, "Only you see it: it never shows up in clips or streams.");
	addRow(fs, "Play:", wSound_);
	addRow(fs, "Volume:", wVolume_);
	addRow(fs, wTest);

	connect(chkOverlay_, &QCheckBox::toggled, this, [this] { updateVisibility(); });
	connect(cmbSound_, &QComboBox::currentIndexChanged, this, [this](int) { updateVisibility(); });
	connect(sldVolume_, &QSlider::valueChanged, this, [this](int v) { lblVolume_->setText(QString("%1%").arg(v)); });
	connect(sldVolume_, &QSlider::sliderReleased, this, [this] { previewSound(); });
	connect(btnPlay, &QPushButton::clicked, this, [this] { previewSound(); });
	previewEnd_ = new QTimer(this); // after a preview, back to the applied settings
	previewEnd_->setSingleShot(true);
	connect(previewEnd_, &QTimer::timeout, this, [] {
		const Config &c = Controller::get().config();
		Overlay::setEnabled(c.overlay_enabled);
		Overlay::setCorner((Overlay::Corner)c.overlay_corner);
		Overlay::setStyle(Overlay::styleFromId(c.overlay_style));
		Overlay::setSeconds(c.overlay_seconds);
	});
	connect(btnTest, &QPushButton::clicked, this, [this] {
		previewToast();
		previewSound();
	});
	// choosing something shows or plays it right away
	connect(cmbCorner_, &QComboBox::activated, this, [this] { previewToast(); });
	connect(cmbPopup_, &QComboBox::activated, this, [this] { previewToast(); });
	connect(cmbSound_, &QComboBox::activated, this, [this] { previewSound(); });
}

void SettingsPage::buildHotkeys(QVBoxLayout *page)
{
	QFormLayout *f = addForm(addGroup(page, "Hotkeys"));
	addHint(f, "Click a box and press the keys. Esc cancels, Backspace clears.");
	for (int i = 0; i < HK; i++) {
		auto *e = new HotkeyEdit;
		hkEdit_[i] = e;
		auto *clr = new QToolButton;
		clr->setText(QString::fromUtf8("✕"));
		clr->setAutoRaise(true);
		clr->setToolTip("Clear");
		clr->setFocusPolicy(Qt::NoFocus);
		hkRow_[i] = new QWidget;
		auto *h = new QHBoxLayout(hkRow_[i]);
		h->setContentsMargins(0, 0, 0, 0);
		h->setSpacing(4);
		h->addWidget(e, 1);
		h->addWidget(clr);
		e->onCaptured = [this, i](const HotkeyCombo &c) { onHotkeyCaptured(i, c); };
		connect(clr, &QToolButton::clicked, this, [e] { e->setByUser(HotkeyCombo()); });
		addRow(f, kHotkeyNames[i], hkRow_[i]);
	}
	lblHkNote_ = mutedLabel(QString(), true);
	addRow(f, lblHkNote_);
	showRow(lblHkNote_, false);
}

void SettingsPage::onHotkeyCaptured(int idx, const HotkeyCombo &c)
{
	QString note;
	if (!c.isEmpty())
		for (int j = 0; j < HK; j++)
			if (j != idx && hkEdit_[j]->combo() == c) {
				hkEdit_[j]->setCombo(HotkeyCombo());
				note = QString("%1 was taken from \"%2\".")
					       .arg(Controller::comboText(c), kHotkeyNames[j]);
			}
	lblHkNote_->setText(note);
	showRow(lblHkNote_, !note.isEmpty());
	markDirty();
}

void SettingsPage::buildVoice(QVBoxLayout *page)
{
	QFormLayout *f = addForm(addGroup(page, "Save a clip by voice"));
	QFormLayout *ft = addForm(addGroup(page, "Try it"));
	voiceGroups_ = {ft->parentWidget()};
	chkVoice_ = new QCheckBox("Save a clip when I say a phrase");
	cmbVoicePhrase_ = new QComboBox;
	cmbVoicePhrase_->addItem("OBS clip that", kDefaultPhrase);
	cmbVoicePhrase_->addItem("My own phrase", "custom");
	edtVoicePhrases_ = new QLineEdit;
	edtVoicePhrases_->setPlaceholderText("save my replay");
	lblVoiceWarn_ = new QLabel;
	lblVoiceWarn_->setWordWrap(true);
	lblVoiceWarn_->setSizePolicy(mutedLabel(QString(), true)->sizePolicy());
	lblVoiceWarn_->setStyleSheet(QString("color: %1;").arg(kAmber));
	cmbVoiceMic_ = new QComboBox;
	cmbVoiceSens_ = new QComboBox;
	cmbVoiceSens_->addItem("Normal (recommended)", "normal");
	cmbVoiceSens_->addItem("It misses me: listen more eagerly", "sensitive");
	cmbVoiceSens_->addItem("It saves by accident: be stricter", "strict");
	addRow(f, chkVoice_);
	addRow(f, "Say:", cmbVoicePhrase_);
	addRow(f, "Phrase:", edtVoicePhrases_);
	addRow(f, lblVoiceWarn_);
	lblVoiceHint_ = addHint(f, "In English, three words or more. Separate several phrases with commas. Write words you "
				   "spell out in capitals, like GG.");
	addRow(f, "Microphone:", cmbVoiceMic_);
	addRow(f, "Recognition:", cmbVoiceSens_);
	addHint(f, "Works offline: nothing you say leaves this PC.");

	voiceMeter_ = new QProgressBar;
	voiceMeter_->setRange(0, 100);
	voiceMeter_->setTextVisible(false);
	voiceMeter_->setFixedHeight(8);
	auto *meterRow = new QWidget; // keeps the thin bar level with its label
	auto *hm = new QHBoxLayout(meterRow);
	hm->setContentsMargins(0, 6, 0, 6);
	hm->addWidget(voiceMeter_);
	lblVoiceStatus_ = new QLabel;
	lblVoiceStatus_->setWordWrap(true);
	lblVoiceStatus_->setSizePolicy(lblVoiceHint_->sizePolicy());
	lblVoiceHeard_ = mutedLabel(QString(), true);
	addRow(ft, "Your voice:", meterRow);
	addRow(ft, "Status:", lblVoiceStatus_);
	addRow(ft, "Last heard:", lblVoiceHeard_);

	connect(chkVoice_, &QCheckBox::toggled, this, [this] { updateVisibility(); });
	connect(cmbVoicePhrase_, &QComboBox::currentIndexChanged, this, [this](int) { updateVisibility(); });
	connect(cmbVoiceMic_, &QComboBox::currentIndexChanged, this, [this](int) { updateVoiceStatus(); });
	connect(cmbVoiceSens_, &QComboBox::currentIndexChanged, this, [this](int) { updateVoiceStatus(); });
	connect(edtVoicePhrases_, &QLineEdit::textChanged, this, [this] { updateVisibility(); });
}

QString SettingsPage::voicePhrases() const
{
	const QString own = edtVoicePhrases_->text().trimmed();
	return cmbVoicePhrase_->currentData().toString() == "custom" && !own.isEmpty() ? own : QString(kDefaultPhrase);
}

// One sentence that says what to do next; the engine itself only knows the applied settings.
void SettingsPage::updateVoiceStatus()
{
	Controller &c = Controller::get();
	const Config &cfg = c.config();
	const bool applied = cfg.voice_enabled && cfg.voice_phrases.compare(voicePhrases(), Qt::CaseInsensitive) == 0 &&
			     cfg.voice_mic == cmbVoiceMic_->currentData().toString() &&
			     cfg.voice_sensitivity == cmbVoiceSens_->currentData().toString();
	QString text = c.voiceStatus();
	bool good = false;
	if (!applied) {
		text = "Press Apply first, then say your phrase.";
	} else if (c.voiceListening()) {
		good = true;
		text += QString::fromUtf8(c.outputOn() ? ". Say “%1” now. It saves a real clip."
						       : ". Say “%1” now. Instant replay is off, so nothing is saved.")
				.arg(c.voicePhrase());
	}
	const QString style = good || !applied ? QString() : QString("color: %1;").arg(kAmber);
	if (lblVoiceStatus_->text() != text)
		lblVoiceStatus_->setText(text);
	if (lblVoiceStatus_->styleSheet() != style)
		lblVoiceStatus_->setStyleSheet(style);
	const QString heard = c.voiceHeard();
	const QString last = heard.isEmpty() ? QStringLiteral("Nothing yet") : heard;
	if (lblVoiceHeard_->text() != last)
		lblVoiceHeard_->setText(last);
}

QWidget *SettingsPage::buildExcluded()
{
	auto *wEx = new QWidget;
	auto *vEx = new QVBoxLayout(wEx);
	vEx->setContentsMargins(0, 0, 0, 0);
	vEx->setSpacing(6);
	lstExcluded_ = new QListWidget;
	lstExcluded_->setObjectName("arExcluded");
	lstExcluded_->setFixedHeight(120);
	lstExcluded_->setSelectionMode(QAbstractItemView::ExtendedSelection);
	vEx->addWidget(lstExcluded_);
	auto *rowEx = new QHBoxLayout;
	auto *btnAdd = new QPushButton(QString::fromUtf8("Add…"));
	auto *btnRem = new QPushButton("Remove");
	rowEx->addWidget(btnAdd);
	rowEx->addWidget(btnRem);
	rowEx->addStretch(1);
	vEx->addLayout(rowEx);
	connect(btnAdd, &QPushButton::clicked, this, [this] {
		bool ok = false;
		QString t = QInputDialog::getText(this, "Add excluded app", "Executable name (e.g. game.exe):",
						  QLineEdit::Normal, "", &ok)
				    .trimmed();
		if (!ok || t.isEmpty())
			return;
		if (!t.contains('.'))
			t += ".exe";
		t = t.toLower();
		if (lstExcluded_->findItems(t, Qt::MatchFixedString).isEmpty()) {
			lstExcluded_->addItem(t);
			markDirty();
		}
	});
	connect(btnRem, &QPushButton::clicked, this, [this] {
		if (lstExcluded_->selectedItems().isEmpty())
			return;
		qDeleteAll(lstExcluded_->selectedItems());
		markDirty();
	});
	return wEx;
}

// Things that are right for almost everybody as they are.
void SettingsPage::buildAdvanced(QVBoxLayout *page)
{
	QFormLayout *fs = addForm(addGroup(page, "Scenes"));
	QFormLayout *fx = addForm(addGroup(page, "Apps that are not games"));
	QFormLayout *fe = addForm(addGroup(page, "Encoder and memory"));
	QFormLayout *fo = addForm(addGroup(page, "OBS and Windows"));
	cmbScenes_ = new QComboBox;
	cmbScenes_->addItem("Set up for me", "plugin");
	cmbScenes_->addItem("Use my own scenes", "own");
	lblScenesHint_ = mutedLabel("AutoReplay records whatever OBS is showing and leaves your scenes, sources and "
				    "audio tracks as they are. Games are detected through the Game Capture sources "
				    "in your scenes, so a game is detected while a scene with its Game Capture is live.",
				    true);
	chkSwitch_ = new QCheckBox("Switch to the AutoReplay scene when OBS starts");
	addRow(fs, "Scenes:", cmbScenes_);
	addRow(fs, lblScenesHint_);
	addRow(fs, chkSwitch_);
	connect(cmbScenes_, &QComboBox::currentIndexChanged, this, [this](int) { updateVisibility(); });

	addHint(fx, "These are recorded as your desktop, even in fullscreen.");
	addRow(fx, "Apps:", buildExcluded());

	cmbEncoder_ = new QComboBox;
	for (auto &e : Controller::get().availableEncoders())
		cmbEncoder_->addItem(e.second, e.first);
	spnMb_ = newSpin(100, 32000, 100, " MB");
	auto *btnCanvas = new QPushButton("Match my monitor");
	cmbFps_ = new QComboBox;
	cmbFps_->setProperty("noDirty", true);
	for (int fps : {30, 60, 120, 144})
		cmbFps_->addItem(QString("%1 fps").arg(fps), fps);
	cmbFps_->setCurrentIndex(cmbFps_->findData(60));
	cmbFps_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	auto *wCanvas = new QWidget;
	{
		auto *h = new QHBoxLayout(wCanvas);
		h->setContentsMargins(0, 0, 0, 0);
		h->addWidget(btnCanvas);
		h->addWidget(cmbFps_);
		h->addStretch(1);
	}
	addRow(fe, "Encoder:", cmbEncoder_);
	addRow(fe, "Memory limit:", spnMb_);
	addHint(fe, "If a replay needs more memory than this, clips get shorter.");
	addRow(fe, "OBS canvas:", wCanvas);
	addHint(fe, "Sets OBS itself to your monitor's resolution at the chosen frame rate, right away.");
	connect(cmbEncoder_, &QComboBox::currentIndexChanged, this, [this](int) { updateVisibility(); });
	connect(btnCanvas, &QPushButton::clicked, this, [this] {
		QString err = Controller::get().setCanvasToMonitor(cmbFps_->currentData().toInt());
		if (!err.isEmpty())
			QMessageBox::warning(this, "AutoReplay", err);
	});

	cmbPriority_ = new QComboBox;
	cmbPriority_->addItem("Normal", "normal");
	cmbPriority_->addItem("Above normal (recommended)", "above_normal");
	cmbPriority_->addItem("High (can slow down your game)", "high");
	chkCleanShutdown_ = new QCheckBox("Close OBS cleanly when Windows shuts down");
	lblPerf_ = mutedLabel("-", true);
	addRow(fo, "OBS priority:", cmbPriority_);
	addRow(fo, chkCleanShutdown_);
	addHint(fo, "Stops OBS from offering safe mode the next time it starts.");
	addRow(fo, "Lost frames:", lblPerf_);
	auto *version = new QLabel(AR_VERSION);
	version->setTextInteractionFlags(Qt::TextSelectableByMouse);
	addRow(fo, "Version:", version);
}

// ------------------------------------------------------------------ dirty tracking / look

void SettingsPage::hookDirty(QWidget *root)
{
	auto mark = [this] { markDirty(); };
	QList<QWidget *> all = root->findChildren<QWidget *>();
	all.prepend(root);
	for (QWidget *w : all) {
		if (w->property("noDirty").toBool())
			continue;
		if (auto *cb = qobject_cast<QComboBox *>(w)) {
			connect(cb, &QComboBox::currentIndexChanged, this, mark);
			connect(cb, &QComboBox::currentTextChanged, this, mark);
		} else if (auto *ck = qobject_cast<QCheckBox *>(w)) {
			connect(ck, &QAbstractButton::toggled, this, mark);
		} else if (auto *tb = qobject_cast<QToolButton *>(w)) {
			if (tb->isCheckable())
				connect(tb, &QAbstractButton::toggled, this, mark);
		} else if (auto *sp = qobject_cast<QSpinBox *>(w)) {
			connect(sp, QOverload<int>::of(&QSpinBox::valueChanged), this, mark);
		} else if (auto *sl = qobject_cast<QSlider *>(w)) {
			connect(sl, &QSlider::valueChanged, this, mark);
		} else if (auto *le = qobject_cast<QLineEdit *>(w)) {
			connect(le, &QLineEdit::textEdited, this, mark);
		}
	}
}

// Edits only queue a check: the page is dirty exactly when it differs from what was loaded, so changing
// something back (or a widget signal that changes nothing) leaves it clean.
void SettingsPage::markDirty()
{
	if (loading_ || recheck_)
		return;
	recheck_ = true;
	QTimer::singleShot(0, this, [this] { recheckDirty(); });
}

void SettingsPage::recheckDirty()
{
	if (!recheck_)
		return;
	recheck_ = false;
	if (!loading_)
		setDirty(differsFromLoaded());
}

bool SettingsPage::dirty()
{
	recheckDirty(); // an edit made a moment ago still counts
	return dirty_;
}

bool SettingsPage::differsFromLoaded() const
{
	for (int i = 0; i < HK; i++) // hotkeys live outside Config
		if (hkEdit_[i]->combo() != hkLoaded_[i])
			return true;
	return collect() != baseline_;
}

void SettingsPage::setDirty(bool d)
{
	bool was = dirty_;
	dirty_ = d;
	if (d && !was && onDirty)
		onDirty();
}

void SettingsPage::discard()
{
	recheck_ = false;
	reloadFromConfig(); // back to the applied settings, so nothing is left to ask about
}

void SettingsPage::applyMuted()
{
	QColor a = palette().color(QPalette::WindowText);
	QColor b = palette().color(QPalette::Window);
	QColor m((a.red() * 6 + b.red() * 4) / 10, (a.green() * 6 + b.green() * 4) / 10, (a.blue() * 6 + b.blue() * 4) / 10);
	if (m.name() == mutedColor_)
		return;
	mutedColor_ = m.name();
	const QString css = QString("color: %1;").arg(mutedColor_);
	for (QLabel *l : findChildren<QLabel *>())
		if (l->property("muted").toBool())
			l->setStyleSheet(css);
}

void SettingsPage::changeEvent(QEvent *e)
{
	QWidget::changeEvent(e);
	if (e->type() == QEvent::PaletteChange)
		applyMuted();
}

// ------------------------------------------------------------------ helpers

void SettingsPage::selectCombo(QComboBox *cb, const QString &data)
{
	int i = cb->findData(data);
	if (i >= 0)
		cb->setCurrentIndex(i);
}

void SettingsPage::updateQualityLabel()
{
	lblQuality_->setText(QString("%1  (lower = better)").arg(sldQuality_->value()));
}

void SettingsPage::updateVisibility()
{
	// "stop when the game exits" only applies when replay is started by a game (Game only implies that)
	const QString trig = cmbTrigger_->currentData().toString();
	const bool own = cmbScenes_->currentData().toString() == "own";
	const bool gameOnly = !own && cmbMode_->currentData().toString() == "game_only";
	const bool byGame = trig == "game_launch" || (trig != "manual" && gameOnly);
	showRow(lblScenesHint_, own);
	showRow(cmbMode_, !own);
	showRow(chkSwitch_, !own);
	lblInputsOwn_->setVisible(own);
	showRow(chkStopExit_->parentWidget(), byGame);
	lblGraceAfter_->setVisible(chkStopExit_->isChecked());
	spnGrace_->setVisible(chkStopExit_->isChecked());
	showRow(cmbMonitor_, multiMonitor_ && !own && !gameOnly);
	for (QWidget *w : {(QWidget *)cmbPopup_, (QWidget *)cmbCorner_, (QWidget *)spnPopup_})
		showRow(w, chkOverlay_->isChecked());
	const QString snd = cmbSound_->currentData().toString();
	showRow(wVolume_, snd != "system" && snd != "off");
	const bool voiceOn = chkVoice_ && chkVoice_->isChecked();
	if (edtVoicePhrases_) {
		const bool own = cmbVoicePhrase_->currentData().toString() == "custom";
		showRow(cmbVoicePhrase_, voiceOn);
		showRow(edtVoicePhrases_, voiceOn && own);
		showRow(lblVoiceHint_, voiceOn && own);
		showRow(cmbVoiceMic_, voiceOn);
		showRow(cmbVoiceSens_, voiceOn);
		for (QWidget *g : voiceGroups_)
			g->setVisible(voiceOn);
		const QString text = edtVoicePhrases_->text().trimmed(); // empty falls back to the default phrase
		const QString warn = text.isEmpty() ? QString() : VoiceTrigger::phraseProblem(text);
		lblVoiceWarn_->setText(warn.isEmpty() ? warn : QString::fromUtf8("\u26A0 ") + warn);
		showRow(lblVoiceWarn_, voiceOn && own && !warn.isEmpty());
		updateVoiceStatus();
	}

	bool custom = cmbPreset_->currentData().toString() == "custom";
	bool vbr = cmbRate_->currentData().toString() == "vbr";
	bool nv = cmbEncoder_->currentData().toString().startsWith("obs_nvenc");
	showRow(cmbRate_, custom);
	showRow(wQuality_, custom && !vbr);
	showRow(spnTarget_, custom && vbr);
	showRow(spnMax_, custom && vbr);
	showRow(cmbNvPreset_, custom && nv);
}

void SettingsPage::syncPresetCombo()
{
	QString key = "custom";
	if (!customForced_ && cmbRate_->currentData().toString() == "cqp") {
		int q = sldQuality_->value();
		if (cmbNvPreset_->currentData().toString() == "p3")
			key = q == 23 ? "balanced" : q == 20 ? "high" : q == 16 ? "ultra" : "custom";
	}
	int i = cmbPreset_->findData(key);
	if (i >= 0 && i != cmbPreset_->currentIndex()) {
		QSignalBlocker b(cmbPreset_);
		cmbPreset_->setCurrentIndex(i);
	}
	updateVisibility();
}

// ------------------------------------------------------------------ config round trip

void SettingsPage::reloadFromConfig()
{
	loading_ = true;
	customForced_ = false;
	exampleTime_ = QDateTime::currentDateTime();
	Controller &c = Controller::get();
	const Config &cfg = c.config();
	selectCombo(cmbScenes_, cfg.scene_mode);
	selectCombo(cmbTrigger_, cfg.start_trigger);
	selectCombo(cmbMode_, cfg.capture_mode);
	chkStopExit_->setChecked(cfg.stop_on_game_exit);
	spnGrace_->setValue(cfg.stop_grace_sec);
	chkSwitch_->setChecked(cfg.switch_scene);
	chkCleanShutdown_->setChecked(cfg.clean_windows_shutdown);

	cmbMonitor_->clear();
	if (monitorChoices_.isEmpty()) // enumerated once per page (the page is rebuilt each time OBS Settings opens)
		monitorChoices_ = c.monitorChoices();
	for (auto &m : monitorChoices_)
		cmbMonitor_->addItem(m.second, m.first);
	selectCombo(cmbMonitor_, cfg.monitor_id.isEmpty() ? c.currentMonitorId() : cfg.monitor_id);
	multiMonitor_ = cmbMonitor_->count() > 1;
	for (int i = 0; i < HK; i++) {
		hkLoaded_[i] = c.hotkeyCombo(i);
		hkEdit_[i]->setCombo(hkLoaded_[i]);
	}
	lblHkNote_->clear();
	showRow(lblHkNote_, false);

	edtDir_->setText(cfg.output_dir);
	selectCombo(cmbSound_, cfg.notify_sound);
	sldVolume_->setValue(cfg.notify_volume);
	lblVolume_->setText(QString("%1%").arg(cfg.notify_volume));
	setFolderPattern(cfg.name_folder);
	edtFile_->setPattern(cfg.name_file);
	syncNamingCombo();
	updateNamingPreview();

	selectCombo(cmbEncoder_, cfg.encoder);
	selectCombo(cmbRate_, cfg.rate_mode);
	sldQuality_->setValue(cfg.quality);
	updateQualityLabel();
	spnTarget_->setValue(cfg.target_mbps);
	spnMax_->setValue(cfg.max_mbps);
	selectCombo(cmbNvPreset_, cfg.nvenc_preset);
	if (cmbNvPreset_->findData(cfg.nvenc_preset) < 0) {
		cmbNvPreset_->addItem(cfg.nvenc_preset, cfg.nvenc_preset);
		selectCombo(cmbNvPreset_, cfg.nvenc_preset);
	}
	selectCombo(cmbScale_, cfg.output_scale);
	syncPresetCombo();
	spnTracks_->setValue(cfg.trackCount());
	for (int i = 0; i < 6; i++)
		edtTrack_[i]->setText(i < cfg.track_names.size() ? cfg.track_names[i] : QString());
	for (InputCard &k : cards_)
		destroyCard(k, false);
	cards_.clear();
	for (const AudioInput &a : cfg.audio_inputs)
		addInputRow(a);
	relayoutInputs();
	updateTrackUi();
	chkOverlay_->setChecked(cfg.overlay_enabled);
	selectCombo(cmbPopup_, cfg.overlay_style);
	spnPopup_->setValue(cfg.overlay_seconds);
	{
		int ci = cmbCorner_->findData(cfg.overlay_corner);
		if (ci >= 0)
			cmbCorner_->setCurrentIndex(ci);
	}
	chkVoice_->setChecked(cfg.voice_enabled);
	const bool ownPhrase = cfg.voice_phrases.compare(kDefaultPhrase, Qt::CaseInsensitive) != 0;
	selectCombo(cmbVoicePhrase_, ownPhrase ? "custom" : kDefaultPhrase);
	edtVoicePhrases_->setText(ownPhrase ? cfg.voice_phrases : QString());
	selectCombo(cmbVoiceSens_, cfg.voice_sensitivity);
	cmbVoiceMic_->clear();
	cmbVoiceMic_->addItem("Windows default microphone", QString());
	for (const VoiceTrigger::Microphone &m : VoiceTrigger::microphones())
		cmbVoiceMic_->addItem(m.name, m.id);
	if (!cfg.voice_mic.isEmpty() && cmbVoiceMic_->findData(cfg.voice_mic) < 0) // unplugged: keep the choice
		cmbVoiceMic_->addItem("Selected microphone (not connected)", cfg.voice_mic);
	selectCombo(cmbVoiceMic_, cfg.voice_mic);
	selectCombo(cmbPriority_, cfg.process_priority);
	spnSeconds_->setValue(cfg.replay_seconds);
	spnMb_->setValue(cfg.replay_max_mb);
	int ai = cmbAudio_->findData(cfg.audio_bitrate);
	if (ai >= 0)
		cmbAudio_->setCurrentIndex(ai);

	lstExcluded_->clear();
	lstExcluded_->addItems(cfg.excludedList());
	updateVisibility();
	loading_ = false;
	recheck_ = false;
	baseline_ = collect(); // collect() normalises a few values, so compare against it, not the config
	setDirty(false);
	refreshStatus();
}

Config SettingsPage::collect() const
{
	Config c = Controller::get().config();
	c.scene_mode = cmbScenes_->currentData().toString();
	c.start_trigger = cmbTrigger_->currentData().toString();
	c.capture_mode = cmbMode_->currentData().toString();
	c.stop_on_game_exit = chkStopExit_->isChecked();
	c.stop_grace_sec = spnGrace_->value();
	c.switch_scene = chkSwitch_->isChecked();
	c.clean_windows_shutdown = chkCleanShutdown_->isChecked();
	if (cmbMonitor_->count() > 0)
		c.monitor_id = cmbMonitor_->currentData().toString();
	c.output_dir = edtDir_->text().trimmed().isEmpty() ? Config::defaultOutputDir() : edtDir_->text().trimmed();
	c.notify_sound = cmbSound_->currentData().toString();
	c.notify_volume = sldVolume_->value();
	if (cmbEncoder_->count() > 0)
		c.encoder = cmbEncoder_->currentData().toString();
	c.quality = sldQuality_->value();
	c.rate_mode = cmbRate_->currentData().toString();
	c.target_mbps = spnTarget_->value();
	c.max_mbps = qMax(spnMax_->value(), spnTarget_->value());
	c.nvenc_preset = cmbNvPreset_->currentData().toString();
	c.output_scale = cmbScale_->currentData().toString();
	c.name_folder = folderPattern();
	c.name_file = edtFile_->pattern();
	c.track_names.clear();
	for (int i = 0; i < spnTracks_->value(); i++) {
		QString n = edtTrack_[i]->text().trimmed();
		c.track_names << (n.isEmpty() ? QString("Track %1").arg(i + 1) : n);
	}
	c.audio_inputs = collectInputs();
	c.overlay_enabled = chkOverlay_->isChecked();
	c.overlay_corner = cmbCorner_->currentData().toInt();
	c.overlay_style = cmbPopup_->currentData().toString();
	c.overlay_seconds = spnPopup_->value();
	c.voice_enabled = chkVoice_->isChecked();
	c.voice_phrases = voicePhrases();
	c.voice_sensitivity = cmbVoiceSens_->currentData().toString();
	c.voice_mic = cmbVoiceMic_->currentData().toString();
	c.process_priority = cmbPriority_->currentData().toString();
	c.replay_seconds = spnSeconds_->value();
	c.replay_max_mb = spnMb_->value();
	c.audio_bitrate = cmbAudio_->currentData().toInt();
	QStringList ex;
	for (int i = 0; i < lstExcluded_->count(); i++)
		ex << lstExcluded_->item(i)->text();
	c.excluded = ex.join(',');
	return c;
}

void SettingsPage::applyNow()
{
	Controller &ctl = Controller::get();
	for (int i = 0; i < HK; i++)
		if (hkEdit_[i]->combo() != hkLoaded_[i])
			ctl.setHotkeyCombo(i, hkEdit_[i]->combo());
	ctl.applyConfig(collect()); // persists the hotkeys too
	reloadFromConfig();
}

// ------------------------------------------------------------------ status

void SettingsPage::refreshStatus(bool fromTick)
{
	Controller &c = Controller::get();
	const QString len = DurationSpinBox::describe(c.config().replay_seconds);
	const int mb = c.replayMegabytes();
	const QString mem = mb > 0 ? QString("About %2 MB for %1, going by your last clip. Lower quality or shorter clips need "
					     "less.").arg(len).arg(mb)
				   : QStringLiteral("The replay is kept in memory, not on disk. Lower quality or shorter clips need less.");
	if (lblMemory_->text() != mem)
		lblMemory_->setText(mem);
	QString pend; // warnings, one per line
	for (const QString &n : {c.sceneNotice(), c.encoderNotice()})
		if (!n.isEmpty())
			pend = pend.isEmpty() ? n : pend + QChar('\n') + n;
	if (lblPending_->text() != pend)
		lblPending_->setText(pend);
	if (lblPending_->isVisible() != !pend.isEmpty())
		lblPending_->setVisible(!pend.isEmpty());
	updateVoiceStatus();

	if (!fromTick) // the game name may have changed; the 1 s tick cannot change anything the preview shows
		updateNamingPreview();
	const Controller::PerfSnap snap = c.perfSnapshot();
	if (!lastPerfValid_ || snap != lastPerf_) {
		lastPerf_ = snap;
		lastPerfValid_ = true;
		lblPerf_->setText(c.perfLines(snap).join('\n'));
	}
}

void SettingsPage::showEvent(QShowEvent *e)
{
	QWidget::showEvent(e);
	exampleTime_ = QDateTime::currentDateTime();
	applyMuted();
	refreshStatus(); // also refreshes the naming preview
	timer_->start();
	meterTimer_->start();
}

void SettingsPage::hideEvent(QHideEvent *e)
{
	timer_->stop();
	meterTimer_->stop();
	QWidget::hideEvent(e);
}

// ------------------------------------------------------------------ audio tracks / inputs

static QString decodeWindowPart(QString s)
{
	return s.replace("#3A", ":").replace("#23", "#");
}

// (display name, value) pairs of a list property of an OBS source type. The Application list is reduced to
// the executable names of the running windows.
const SettingsPage::NameValueList &SettingsPage::sourceChoices(const QString &type)
{
	auto it = choiceCache_.find(type);
	if (it != choiceCache_.end())
		return it.value();
	NameValueList out;
	const char *id = type == "output_device" ? "wasapi_output_capture"
			 : type == "input_device"  ? "wasapi_input_capture"
						   : "wasapi_process_output_capture";
	const char *prop = type == "app" ? "window" : "device_id";
	if (obs_properties_t *ps = obs_get_source_properties(id)) {
		if (obs_property_t *p = obs_properties_get(ps, prop)) {
			size_t n = obs_property_list_item_count(p);
			QStringList seen;
			for (size_t i = 0; i < n; i++) {
				const char *nm = obs_property_list_item_name(p, i);
				const char *v = obs_property_list_item_string(p, i);
				if (!v || !*v)
					continue;
				if (type == "app") {
					QStringList parts = QString::fromUtf8(v).split(':');
					if (parts.size() < 3)
						continue;
					QString exe = decodeWindowPart(parts[2]);
					if (exe.isEmpty() || seen.contains(exe, Qt::CaseInsensitive))
						continue;
					seen << exe;
					out.append({exe, exe});
				} else {
					out.append({QString::fromUtf8(nm ? nm : v), QString::fromUtf8(v)});
				}
			}
		}
		obs_properties_destroy(ps);
	}
	if (type == "app")
		std::sort(out.begin(), out.end(), [](const QPair<QString, QString> &a, const QPair<QString, QString> &b) {
			return a.first.compare(b.first, Qt::CaseInsensitive) < 0;
		});
	return choiceCache_.insert(type, out).value();
}

void SettingsPage::setupDeviceCombo(InputCard &k, const QString &type, const QString &current)
{
	QComboBox *cb = k.dev;
	QSignalBlocker b(cb);
	cb->clear();
	bool dev = type == "output_device" || type == "input_device";
	bool app = type == "app";
	cb->setEditable(app);
	cb->setVisible(dev || app); // desktop / mic / game have no device to pick: show a dash instead
	k.dash->setVisible(!(dev || app));
	if (app)
		cb->setInsertPolicy(QComboBox::NoInsert);
	if (!dev && !app)
		return;
	for (const auto &p : sourceChoices(type))
		cb->addItem(p.first, p.second);
	if (app) {
		cb->setCurrentIndex(-1);
		cb->setEditText(current);
		cb->lineEdit()->setPlaceholderText("Executable, e.g. Spotify.exe");
		return;
	}
	QString want = current.isEmpty() ? QString("default") : current;
	int idx = cb->findData(want);
	if (idx < 0) {
		cb->addItem(want + " (not found)", want);
		idx = cb->count() - 1;
	}
	cb->setCurrentIndex(idx);
}

void SettingsPage::addInputRow(const AudioInput &a)
{
	QWidget *host = inputsGrid_->parentWidget();
	InputCard k;
	k.enabled = new QCheckBox(host);
	k.enabled->setToolTip("Enabled");
	k.enabled->setChecked(a.enabled);
	k.name = new QLineEdit(a.name, host);
	k.name->setPlaceholderText("Name");
	k.src = new QComboBox(host);
	k.src->addItem("Desktop (OBS)", "obs_desktop");
	k.src->addItem("Mic (OBS)", "obs_mic");
	k.src->addItem("Game", "game");
	k.src->addItem("Output device", "output_device");
	k.src->addItem("Input device", "input_device");
	k.src->addItem("Application", "app");
	k.src->setItemData(0, "Desktop audio device set in OBS Settings > Audio", Qt::ToolTipRole);
	k.src->setItemData(1, "Mic/aux device set in OBS Settings > Audio", Qt::ToolTipRole);
	k.src->setItemData(2, "Sound of the captured game only", Qt::ToolTipRole);
	k.src->setItemData(5, "One program, by its .exe name (it must have a window)", Qt::ToolTipRole);
	k.src->setCurrentIndex(qMax(0, k.src->findData(a.type)));
	k.dev = new QComboBox(host);
	k.dash = mutedLabel(QString::fromUtf8("—"), false);
	k.dash->setParent(host);
	if (!mutedColor_.isEmpty()) // created after applyMuted() ran
		k.dash->setStyleSheet(QString("color: %1;").arg(mutedColor_));
	tame(k.src);
	tame(k.dev);
	setupDeviceCombo(k, k.src->currentData().toString(), a.device);

	k.tracksW = new QWidget(host);
	auto *th = new QHBoxLayout(k.tracksW);
	th->setContentsMargins(0, 0, 0, 0);
	th->setSpacing(3);
	for (int i = 0; i < 6; i++) {
		k.tr[i] = new QToolButton(k.tracksW);
		k.tr[i]->setObjectName("arTrack");
		k.tr[i]->setText(QString::number(i + 1));
		k.tr[i]->setCheckable(true);
		k.tr[i]->setChecked((a.tracks >> i) & 1);
		k.tr[i]->setFixedSize(24, 24);
		th->addWidget(k.tr[i]);
	}
	k.rm = new QToolButton(host);
	k.rm->setAutoRaise(true);
	k.rm->setText(QString::fromUtf8("✕"));
	k.rm->setToolTip("Remove input");

	QComboBox *src = k.src;
	QToolButton *rm = k.rm;
	connect(src, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, src] { onInputTypeChanged(src); });
	connect(rm, &QToolButton::clicked, this, [this, rm] {
		for (int i = 0; i < cards_.size(); i++)
			if (cards_[i].rm == rm) {
				InputCard dead = cards_.takeAt(i);
				destroyCard(dead, true);
				break;
			}
		relayoutInputs();
		refreshSourceItems();
		markDirty();
	});
	for (QWidget *w : {(QWidget *)k.enabled, (QWidget *)k.name, (QWidget *)k.src, (QWidget *)k.dev, k.tracksW})
		hookDirty(w);
	cards_.append(k);
	relayoutInputs();
	refreshSourceItems();
}

void SettingsPage::destroyCard(InputCard &k, bool later)
{
	QWidget *ws[] = {k.enabled, k.name, k.src, k.dev, k.dash, k.tracksW, k.rm};
	for (QWidget *w : ws) {
		inputsGrid_->removeWidget(w);
		if (later) {
			w->hide();
			w->deleteLater();
		} else {
			delete w;
		}
	}
}

void SettingsPage::relayoutInputs()
{
	if (QObject *g = findChild<QObject *>("arWheelGuard"))
		guardWheel(g, this); // input rows are created after construction
	for (const InputCard &k : cards_)
		for (QWidget *w : {(QWidget *)k.enabled, (QWidget *)k.name, (QWidget *)k.src, (QWidget *)k.dev,
				   (QWidget *)k.dash, k.tracksW, (QWidget *)k.rm})
			inputsGrid_->removeWidget(w);
	for (int r = 0; r < cards_.size(); r++) {
		const InputCard &k = cards_[r];
		inputsGrid_->addWidget(k.enabled, r + 1, 0);
		inputsGrid_->addWidget(k.name, r + 1, 1);
		inputsGrid_->addWidget(k.src, r + 1, 2);
		inputsGrid_->addWidget(k.dev, r + 1, 3);
		inputsGrid_->addWidget(k.dash, r + 1, 3);
		inputsGrid_->addWidget(k.tracksW, r + 1, 4);
		inputsGrid_->addWidget(k.rm, r + 1, 5);
	}
	for (QLabel *l : inputHeaders_)
		l->setVisible(!cards_.isEmpty());
	updateDeviceColumn();
}

// The "Device / app" column is shown only when at least one input needs a device or app.
void SettingsPage::updateDeviceColumn()
{
	auto needs = [](const QString &t) { return t == "output_device" || t == "input_device" || t == "app"; };
	bool any = false;
	for (const InputCard &k : cards_)
		any = any || needs(k.src->currentData().toString());
	inputsGrid_->setColumnStretch(3, any ? 3 : 0);
	if (inputHeaders_.size() > 3)
		inputHeaders_[3]->setVisible(any && !cards_.isEmpty());
	for (const InputCard &k : cards_) {
		bool n = needs(k.src->currentData().toString());
		k.dev->setVisible(n);
		k.dash->setVisible(any && !n);
	}
}

void SettingsPage::onInputTypeChanged(QComboBox *src)
{
	for (InputCard &k : cards_)
		if (k.src == src)
			setupDeviceCombo(k, src->currentData().toString(), QString());
	updateDeviceColumn();
	refreshSourceItems();
}

// Desktop / microphone / game may exist once: disable them in the other rows' source lists.
void SettingsPage::refreshSourceItems()
{
	QStringList used;
	for (const InputCard &k : cards_)
		used << k.src->currentData().toString();
	for (const InputCard &k : cards_) {
		auto *m = qobject_cast<QStandardItemModel *>(k.src->model());
		if (!m)
			continue;
		QString mine = k.src->currentData().toString();
		for (int i = 0; i < k.src->count(); i++) {
			QString t = k.src->itemData(i).toString();
			bool single = t == "obs_desktop" || t == "obs_mic" || t == "game";
			bool free = !single || t == mine || !used.contains(t);
			if (QStandardItem *it = m->item(i))
				it->setEnabled(free);
		}
	}
}

void SettingsPage::updateTrackUi()
{
	int n = spnTracks_->value();
	for (int i = 0; i < 6; i++) {
		showRow(edtTrack_[i], i < n);
		QString nm = edtTrack_[i]->text().trimmed();
		QString tip = nm.isEmpty() ? QString("Track %1").arg(i + 1) : nm;
		for (const InputCard &k : cards_) {
			k.tr[i]->setVisible(i < n);
			k.tr[i]->setToolTip(tip);
		}
	}
}

QList<AudioInput> SettingsPage::collectInputs() const
{
	QList<AudioInput> out;
	uint32_t lim = (1u << spnTracks_->value()) - 1;
	for (const InputCard &k : cards_) {
		AudioInput a;
		a.enabled = k.enabled->isChecked();
		a.name = k.name->text().trimmed();
		a.type = k.src->currentData().toString();
		if (a.type == "app")
			a.device = k.dev->currentText().trimmed();
		else if (a.type == "output_device" || a.type == "input_device")
			a.device = k.dev->currentData().toString();
		for (int i = 0; i < 6; i++)
			if (k.tr[i]->isChecked())
				a.tracks |= 1u << i;
		a.tracks &= lim;
		if (a.name.isEmpty())
			a.name = k.src->currentText();
		out << a;
	}
	return out;
}

// The pop-up as the (not yet applied) settings on the page describe it.
void SettingsPage::previewToast()
{
	if (!chkOverlay_->isChecked())
		return;
	Overlay::setEnabled(true);
	Overlay::setCorner((Overlay::Corner)cmbCorner_->currentData().toInt());
	Overlay::setStyle(Overlay::styleFromId(cmbPopup_->currentData().toString()));
	Overlay::setSeconds(spnPopup_->value());
	Controller::get().showClipPopup("Game name", spnSeconds_->value());
	previewEnd_->start(spnPopup_->value() * 1000 + 1000);
}

void SettingsPage::previewSound()
{
	Sound::play(cmbSound_->currentData().toString(), sldVolume_->value(), true);
}

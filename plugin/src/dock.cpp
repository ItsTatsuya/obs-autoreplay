#include "common.hpp"
#include "dock.hpp"
#include "controller.hpp"
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QUrl>
#include <QVBoxLayout>

namespace {

const char *kGreen = "#3fb950";
const char *kAmber = "#d29922";
const char *kGrey = "#8b949e";

QString durationText(int sec)
{
	return sec % 60 == 0 ? QString("%1 min").arg(sec / 60)
	       : sec < 60    ? QString("%1 s").arg(sec)
			     : QString("%1 min %2 s").arg(sec / 60).arg(sec % 60);
}

QString clockText(int sec)
{
	const QString ms = QString("%1:%2").arg((sec / 60) % 60, sec >= 3600 ? 2 : 1, 10, QChar('0')).arg(sec % 60, 2, 10, QChar('0'));
	return sec >= 3600 ? QString("%1:%2").arg(sec / 3600).arg(ms) : ms;
}

// Setters that do nothing when nothing changed, so the once-a-second refresh repaints only what is new.
void putText(QLabel *l, const QString &t)
{
	if (l->text() != t)
		l->setText(t);
}
void putTip(QWidget *w, const QString &t)
{
	if (w->toolTip() != t)
		w->setToolTip(t);
}
void putStyle(QWidget *w, const QString &s)
{
	if (w->styleSheet() != s)
		w->setStyleSheet(s);
}
void setShown(QWidget *w, bool on)
{
	if (w->isHidden() == on)
		w->setVisible(on);
}
void setOn(QWidget *w, bool on)
{
	if (w->isEnabled() != on)
		w->setEnabled(on);
}

} // namespace

// A full-width button: what it does on the left, its hotkey on the right.
class ActionButton : public QPushButton {
public:
	explicit ActionButton(QWidget *parent) : QPushButton(parent)
	{
		auto *h = new QHBoxLayout(this);
		h->setContentsMargins(12, 0, 12, 0);
		h->setSpacing(8);
		title_ = new QLabel(this);
		key_ = new QLabel(this);
		for (QLabel *l : {title_, key_}) {
			l->setAttribute(Qt::WA_TransparentForMouseEvents);
			l->setTextFormat(Qt::PlainText);
		}
		title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		h->addWidget(title_, 1);
		h->addWidget(key_);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	}
	void set(const QString &title, const QString &key, bool enabled, const QString &tip)
	{
		putText(title_, title);
		putText(key_, key);
		setOn(this, enabled);
		putTip(this, tip);
		if (accessibleName() != title)
			setAccessibleName(title);
		fit();
	}
	// background: empty = the theme's own look
	void setLook(const QString &background, const QString &hover, int height, const QString &mutedColor)
	{
		setMinimumHeight(height);
		const bool filled = !background.isEmpty() && isEnabled();
		putStyle(this, filled ? QString("ActionButton, QPushButton { background-color: %1; border-color: %1; }"
						"QPushButton:hover { background-color: %2; border-color: %2; }")
						.arg(background, hover)
				      : QString());
		const QString clear = "background: transparent; border: none; padding: 0; ";
		putStyle(title_, clear + "font-weight: 600;" + (filled ? " color: white;" : ""));
		putStyle(key_, clear + (filled ? "color: rgba(255,255,255,190);" : QString("color: %1;").arg(mutedColor)));
	}
	QSize sizeHint() const override { return {160, qMax(minimumHeight(), 30)}; }
	QSize minimumSizeHint() const override { return {120, minimumHeight()}; }

protected:
	void resizeEvent(QResizeEvent *e) override
	{
		QPushButton::resizeEvent(e);
		fit();
	}

private:
	// What the button does matters more than its hotkey: in a narrow dock the hotkey goes first.
	void fit()
	{
		setShown(key_, width() >= title_->sizeHint().width() + key_->sizeHint().width() + 32);
	}
	QLabel *title_, *key_;
};

ReplayDock::ReplayDock(QWidget *parent) : QWidget(parent)
{
	setObjectName("arDock");
	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(0, 0, 0, 0);
	auto *scroll = new QScrollArea; // a dock can be made shorter than its contents
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	scroll->setMinimumWidth(250); // narrower than this, nothing in it can be read
	auto *body = new QWidget;
	scroll->setWidget(body);
	outer->addWidget(scroll);
	auto *root = new QVBoxLayout(body);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(6);

	auto label = [](bool wrap = false) {
		auto *l = new QLabel;
		l->setTextFormat(Qt::PlainText);
		l->setWordWrap(wrap);
		QSizePolicy sp(QSizePolicy::Ignored, QSizePolicy::Preferred);
		sp.setHeightForWidth(wrap);
		l->setSizePolicy(sp);
		return l;
	};

	// what is happening
	auto *head = new QHBoxLayout;
	head->setSpacing(8);
	dot_ = new QLabel;
	dot_->setFixedSize(10, 10);
	state_ = label();
	QFont bold = state_->font();
	bold.setBold(true);
	state_->setFont(bold);
	toggle_ = new QPushButton;
	head->addWidget(dot_);
	head->addWidget(state_, 1);
	head->addWidget(toggle_);
	root->addLayout(head);
	source_ = label();
	root->addWidget(source_);
	problem_ = label(true);
	putStyle(problem_, QString("color: %1;").arg(kAmber));
	problem_->hide();
	root->addWidget(problem_);
	root->addSpacing(4);

	// what can be done
	save_ = new ActionButton(this);
	root->addWidget(save_);
	auto *links = new QHBoxLayout;
	links->setSpacing(6);
	auto *folder = new QPushButton("Open folder");
	auto *settings = new QPushButton("Settings");
	folder->setToolTip("Open the folder your clips are saved in");
	settings->setToolTip("Open the AutoReplay settings");
	links->addWidget(folder, 1);
	links->addWidget(settings, 1);
	root->addLayout(links);
	root->addStretch(1);

	connect(toggle_, &QPushButton::clicked, this, [] { Controller::get().toggleBuffer("dock"); });
	connect(save_, &QPushButton::clicked, this, [] { Controller::get().saveReplay("dock"); });
	connect(settings, &QPushButton::clicked, this, [] { Controller::get().showSettings(); });
	connect(folder, &QPushButton::clicked, this, [] {
		const QString clip = Controller::get().lastClip(), dir = Controller::get().config().output_dir;
		if (!clip.isEmpty() && QFileInfo::exists(clip)) { // with the newest clip selected
			QProcess::startDetached("explorer.exe", {"/select,", QDir::toNativeSeparators(clip)});
			return;
		}
		QDir().mkpath(dir);
		QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
	});
	tick_.setInterval(1000);
	connect(&tick_, &QTimer::timeout, this, [this] { refresh(); });

	applyColors();
}

void ReplayDock::applyColors()
{
	const QColor a = palette().color(QPalette::WindowText), b = palette().color(QPalette::Window);
	const QString m = QColor((a.red() * 6 + b.red() * 4) / 10, (a.green() * 6 + b.green() * 4) / 10,
				 (a.blue() * 6 + b.blue() * 4) / 10)
				  .name();
	if (m == muted_)
		return;
	muted_ = m;
	putStyle(source_, QString("color: %1;").arg(m));
}

void ReplayDock::changeEvent(QEvent *e)
{
	QWidget::changeEvent(e);
	if (e->type() == QEvent::PaletteChange && !muted_.isEmpty())
		applyColors();
}

void ReplayDock::showEvent(QShowEvent *e)
{
	QWidget::showEvent(e);
	refresh();
	tick_.start();
}

void ReplayDock::hideEvent(QHideEvent *e)
{
	tick_.stop();
	QWidget::hideEvent(e);
}

void ReplayDock::refresh()
{
	if (g_shutdown || !isVisible() || window()->isMinimized())
		return;
	Controller &c = Controller::get();
	const Config &cfg = c.config();
	const Controller::State st = c.state();
	const bool active = st == Controller::State::Active;
	const bool busy = !active && st != Controller::State::Stopped;

	// what is happening
	putText(state_, active ? "Replay is on"
			: st == Controller::State::Starting       ? QString::fromUtf8("Starting…")
			: st == Controller::State::RestartPending ? QString::fromUtf8("Restarting…")
			: st == Controller::State::Stopping       ? QString::fromUtf8("Stopping…")
								  : "Replay is off");
	putStyle(dot_, QString("background: %1; border-radius: 5px;").arg(active ? kGreen : busy ? kAmber : kGrey));
	const QString toggleText = active || busy ? "Turn off" : "Turn on";
	if (toggle_->text() != toggleText)
		toggle_->setText(toggleText);
	setOn(toggle_, !busy);
	const QString hkToggle = c.hotkeyText(1);
	putTip(toggle_, hkToggle.isEmpty() ? QString() : "Hotkey: " + hkToggle);
	putText(source_, active || busy ? "Capturing " + c.currentGameName()
			 : cfg.start_trigger == "game_launch" ? QStringLiteral("Starts when you launch a game")
							      : QStringLiteral("Nothing is being kept"));
	const int have = c.bufferedSeconds(), want = cfg.replay_seconds;

	// only what needs attention; while all is well there is nothing here
	QString notes = c.lastProblem();
	for (const QString &n : {c.sceneNotice(), c.encoderNotice(), voiceNotice(), diskNotice(), framesNotice()})
		if (!n.isEmpty())
			notes += (notes.isEmpty() ? "" : "\n") + n;
	putText(problem_, notes);
	setShown(problem_, !notes.isEmpty());

	// what can be done
	const QString off = "Turn on instant replay first";
	save_->set(have >= want || !active ? QString("Save last %1").arg(durationText(want)) : QString("Save last %1").arg(clockText(have)),
		   c.hotkeyText(0), active, active ? "Save everything that is ready as a clip" : off);
	save_->setLook("#2f6fed", "#4680f0", 40, muted_);
}

QString ReplayDock::voiceNotice() const
{
	Controller &c = Controller::get();
	const QString status = c.voiceStatus();
	const bool starting = status.startsWith(QLatin1String("Starting"));
	return !c.config().voice_enabled || c.voiceListening() || starting || status.isEmpty() ? QString() : "Voice: " + status;
}

QString ReplayDock::diskNotice()
{
	Controller &c = Controller::get();
	const QString dir = c.config().output_dir, key = c.lastClip() + dir;
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	if (now - diskChecked_ >= 30 || now < diskChecked_ || key != diskKey_) { // changes slowly; do not ask every second
		diskChecked_ = now;
		diskKey_ = key;
		diskFree_ = c.freeDiskBytes();
	}
	if (diskFree_ == -2)
		return QString();
	if (diskFree_ < 0)
		return QStringLiteral("The clips folder cannot be reached");
	const double gb = diskFree_ / (1024.0 * 1024.0 * 1024.0);
	return gb < 10 ? QString("Only %1 GB left on %2").arg(gb, 0, 'f', 1).arg(dir.left(2)) : QString();
}

// Frames that never made it into the buffer, whatever the reason.
QString ReplayDock::framesNotice() const
{
	const Controller::PerfSnap p = Controller::get().perfSnapshot();
	const double pct = p.total ? 100.0 * (double)(p.lagged + p.skipped + p.dropped) / (double)p.total : 0.0;
	return p.total > 1800 && pct >= 1.0 ? QString("%1 % of frames lost: clips may stutter").arg(pct, 0, 'f', 1) : QString();
}

#include "common.hpp"
#include "dock.hpp"
#include "controller.hpp"
#include <QPushButton>
#include <QVBoxLayout>

namespace {

// Red "stop" look for a button that ends something running. Only colours are set, so the
// theme keeps its own shape, padding and font.
const char *kStopStyle = "QPushButton { background-color: #b42318; border-color: #b42318; color: white; }"
			 "QPushButton:hover { background-color: #c8352a; border-color: #c8352a; }"
			 "QPushButton:pressed { background-color: #912018; border-color: #912018; }";

QString durationText(int sec)
{
	return sec % 60 == 0 ? QString("%1 min").arg(sec / 60) : QString("%1 s").arg(sec);
}

QString withHotkey(const QString &text, int idx)
{
	QString k = Controller::get().hotkeyText(idx);
	return k.isEmpty() ? text : QString("%1 (%2)").arg(text, k);
}

QPushButton *makeButton(QWidget *parent)
{
	auto *b = new QPushButton(parent);
	b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	return b;
}

void setStyleIfChanged(QWidget *w, const QString &style)
{
	if (w->styleSheet() != style)
		w->setStyleSheet(style);
}

void setTextIfChanged(QPushButton *b, const QString &text)
{
	if (b->text() != text)
		b->setText(text);
}

void setTipIfChanged(QWidget *w, const QString &tip)
{
	if (w->toolTip() != tip)
		w->setToolTip(tip);
}

void setEnabledIfChanged(QWidget *w, bool on)
{
	if (w->isEnabled() != on)
		w->setEnabled(on);
}

} // namespace

ReplayDock::ReplayDock(QWidget *parent) : QWidget(parent)
{
	// one full-width button per row, like OBS's Controls dock
	toggle_ = makeButton(this);
	save_ = makeButton(this);
	quick_ = makeButton(this);
	record_ = makeButton(this);
	shot_ = makeButton(this);
	shot_->setText("Screenshot");

	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(6, 6, 6, 6);
	root->setSpacing(6);
	for (QPushButton *b : {toggle_, save_, quick_, record_, shot_})
		root->addWidget(b);
	root->addStretch(1);

	connect(toggle_, &QPushButton::clicked, this, [] { Controller::get().toggleBuffer("dock"); });
	connect(save_, &QPushButton::clicked, this, [] { Controller::get().saveReplay("dock"); });
	connect(quick_, &QPushButton::clicked, this, [] { Controller::get().saveQuick("dock"); });
	connect(record_, &QPushButton::clicked, this, [] { Controller::get().toggleRecording(); });
	connect(shot_, &QPushButton::clicked, this, [] { Controller::get().takeScreenshot(); });

	refresh();
}

void ReplayDock::showEvent(QShowEvent *e)
{
	QWidget::showEvent(e);
	refresh();
}

void ReplayDock::refresh()
{
	if (g_shutdown || !isVisible())
		return;
	Controller &c = Controller::get();
	const Controller::State st = c.state();
	const bool active = st == Controller::State::Active;
	const bool quickOn = c.quickOn();

	// instant replay on/off
	const bool transient = st == Controller::State::Starting || st == Controller::State::Stopping ||
			       st == Controller::State::RestartPending;
	if (st == Controller::State::Starting)
		setTextIfChanged(toggle_, QString::fromUtf8("Starting…"));
	else if (transient)
		setTextIfChanged(toggle_, QString::fromUtf8("Stopping…"));
	else
		setTextIfChanged(toggle_, c.outputOn() ? "Stop Instant Replay" : "Start Instant Replay");
	setEnabledIfChanged(toggle_, !transient);
	setStyleIfChanged(toggle_, c.outputOn() && !transient ? kStopStyle : "");
	setTipIfChanged(toggle_,
		withHotkey(QString("Start or stop the instant replay (capturing: %1)").arg(c.currentGameName()), 1));

	// save buttons
	const Config &cfg = c.config();
	if (quick_->isVisible() != cfg.quick_enabled)
		quick_->setVisible(cfg.quick_enabled);
	setTextIfChanged(save_, QString("Save Replay (%1)").arg(durationText(cfg.replay_seconds)));
	setEnabledIfChanged(save_, active);
	setTipIfChanged(save_, withHotkey(QString("Save the last %1").arg(durationText(cfg.replay_seconds)), 0));
	setTextIfChanged(quick_, QString("Save Quick Clip (%1)").arg(durationText(cfg.quick_seconds)));
	setEnabledIfChanged(quick_, quickOn);
	setTipIfChanged(quick_, withHotkey(QString("Save the last %1").arg(durationText(cfg.quick_seconds)), 3));

	// recording / screenshot
	// (the elapsed time is in OBS's status bar, like OBS's own recording)
	const bool recOn = c.recordingOn(), recBusy = c.recordingBusy();
	setTextIfChanged(record_, recOn ? "Stop Recording" : recBusy ? QString::fromUtf8("Finalizing…") : "Start Recording");
	setEnabledIfChanged(record_, !(recBusy && !recOn));
	setStyleIfChanged(record_, recOn ? kStopStyle : "");
	setTipIfChanged(record_, withHotkey("Start or stop a full recording", 2));
	setTipIfChanged(shot_, withHotkey("Take a screenshot", 4));

}

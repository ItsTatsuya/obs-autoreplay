#include "settings_dialog.hpp"
#include "controller.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QDir>

static void openFolder(const QString &dir)
{
	QDir().mkpath(dir);
	QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

SettingsDialog::SettingsDialog(QWidget *parent) : QDialog(parent)
{
	setWindowTitle("AutoReplay Settings");
	setModal(false);
	setAttribute(Qt::WA_DeleteOnClose, false);
	resize(560, 760);

	auto *outer = new QVBoxLayout(this);
	auto *scroll = new QScrollArea;
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	auto *body = new QWidget;
	auto *lay = new QVBoxLayout(body);
	scroll->setWidget(body);
	outer->addWidget(scroll, 1);

	// ---- Status
	auto *gStatus = new QGroupBox("Status");
	auto *fStatus = new QFormLayout(gStatus);
	lblState_ = new QLabel;
	lblGame_ = new QLabel;
	lblEncoder_ = new QLabel;
	lblClip_ = new QLabel;
	lblClip_->setTextFormat(Qt::RichText);
	lblClip_->setTextInteractionFlags(Qt::TextBrowserInteraction);
	lblClip_->setWordWrap(true);
	connect(lblClip_, &QLabel::linkActivated, this, [](const QString &) {
		QString clip = Controller::get().lastClip();
		if (!clip.isEmpty()) {
			// select the file in Explorer
			QProcess::startDetached("explorer.exe", {"/select,", QDir::toNativeSeparators(clip)});
		}
	});
	lblRec_ = new QLabel;
	lblPending_ = new QLabel;
	lblPending_->setWordWrap(true);
	lblPending_->setStyleSheet("color: #d08000;");
	lblPending_->hide();
	fStatus->addRow("Instant Replay:", lblState_);
	fStatus->addRow("Recording:", lblRec_);
	fStatus->addRow("Current game:", lblGame_);
	fStatus->addRow("Encoder:", lblEncoder_);
	fStatus->addRow("Last saved clip:", lblClip_);
	fStatus->addRow(lblPending_);
	lay->addWidget(gStatus);

	// ---- General
	auto *gGen = new QGroupBox("General");
	auto *fGen = new QFormLayout(gGen);
	cmbTrigger_ = new QComboBox;
	cmbTrigger_->addItem("When OBS starts", "obs_start");
	cmbTrigger_->addItem("When a game launches", "game_launch");
	cmbTrigger_->addItem("Manual only", "manual");
	cmbMode_ = new QComboBox;
	cmbMode_->addItem("Game and desktop (auto switch)", "game_and_desktop");
	cmbMode_->addItem("Game only (runs only while a game is hooked)", "game_only");
	cmbMode_->addItem("Desktop only", "desktop_only");
	chkStopExit_ = new QCheckBox("Stop when game exits");
	spnGrace_ = new QSpinBox;
	spnGrace_->setRange(0, 3600);
	spnGrace_->setSuffix(" s");
	auto *rowStop = new QHBoxLayout;
	rowStop->addWidget(chkStopExit_);
	rowStop->addWidget(new QLabel("after"));
	rowStop->addWidget(spnGrace_);
	rowStop->addStretch(1);
	chkSwitch_ = new QCheckBox("Switch OBS to the AutoReplay scene on startup");
	cmbMonitor_ = new QComboBox;
	fGen->addRow("Start instant replay:", cmbTrigger_);
	fGen->addRow("Capture mode:", cmbMode_);
	fGen->addRow(rowStop);
	fGen->addRow(chkSwitch_);
	fGen->addRow("Desktop monitor:", cmbMonitor_);
	lay->addWidget(gGen);

	// ---- Clips
	auto *gClips = new QGroupBox("Clips");
	auto *fClips = new QFormLayout(gClips);
	edtDir_ = new QLineEdit;
	auto *btnBrowse = new QPushButton("Browse...");
	auto *rowDir = new QHBoxLayout;
	rowDir->addWidget(edtDir_, 1);
	rowDir->addWidget(btnBrowse);
	connect(btnBrowse, &QPushButton::clicked, this, [this] {
		QString d = QFileDialog::getExistingDirectory(this, "Output folder", edtDir_->text());
		if (!d.isEmpty())
			edtDir_->setText(QDir::toNativeSeparators(d));
	});
	chkRename_ = new QCheckBox("Rename clips after the game (<Game> YYYY.MM.DD - HH.MM.SS)");
	chkSound_ = new QCheckBox("Play sound when a clip is saved");
	chkPerGame_ = new QCheckBox("Per-game folders (<output folder>\\<Game>\\)");
	auto *btnOpen = new QPushButton("Open folder");
	connect(btnOpen, &QPushButton::clicked, this, [this] { openFolder(edtDir_->text()); });
	fClips->addRow("Output folder:", rowDir);
	fClips->addRow(chkRename_);
	fClips->addRow(chkPerGame_);
	fClips->addRow(btnOpen);
	lay->addWidget(gClips);

	// ---- Quality
	auto *gQ = new QGroupBox("Quality");
	auto *fQ = new QFormLayout(gQ);
	cmbEncoder_ = new QComboBox;
	for (auto &e : Controller::get().availableEncoders())
		cmbEncoder_->addItem(e.second, e.first);
	cmbPreset_ = new QComboBox;
	cmbPreset_->addItem("Balanced", "balanced");
	cmbPreset_->addItem("High", "high");
	cmbPreset_->addItem("Ultra", "ultra");
	cmbPreset_->addItem("Custom", "custom");
	cmbRate_ = new QComboBox;
	cmbRate_->addItem("Constant quality (CQP)", "cqp");
	cmbRate_->addItem("Variable bitrate (VBR)", "vbr");
	sldQuality_ = new QSlider(Qt::Horizontal);
	sldQuality_->setRange(14, 30);
	lblQuality_ = new QLabel;
	auto *rowQ = new QHBoxLayout;
	rowQ->addWidget(sldQuality_, 1);
	rowQ->addWidget(lblQuality_);
	spnTarget_ = new QSpinBox;
	spnTarget_->setRange(1, 500);
	spnTarget_->setSuffix(" Mbps");
	spnMax_ = new QSpinBox;
	spnMax_->setRange(1, 500);
	spnMax_->setSuffix(" Mbps");
	cmbNvPreset_ = new QComboBox;
	for (const char *p : {"p3", "p4", "p5", "p6", "p7"})
		cmbNvPreset_->addItem(QString("%1%2").arg(p).arg(QString(p) == "p3" ? " (fastest)" : QString(p) == "p7" ? " (best quality)" : ""), p);
	cmbScale_ = new QComboBox;
	cmbScale_->addItem("Canvas resolution", "canvas");
	cmbScale_->addItem("1440p", "1440");
	cmbScale_->addItem("1080p", "1080");
	cmbScale_->addItem("720p", "720");
	spnSeconds_ = new QSpinBox;
	spnSeconds_->setRange(5, 3600);
	spnSeconds_->setSingleStep(5);
	spnSeconds_->setSuffix(" s");
	spnMb_ = new QSpinBox;
	spnMb_->setRange(100, 32000);
	spnMb_->setSingleStep(100);
	spnMb_->setSuffix(" MB");
	fQ->addRow("Encoder:", cmbEncoder_);
	fQ->addRow("Quality preset:", cmbPreset_);
	fQ->addRow("Rate control:", cmbRate_);
	fQ->addRow("Quality (CQP):", rowQ);
	fQ->addRow("Target bitrate:", spnTarget_);
	fQ->addRow("Max bitrate:", spnMax_);
	fQ->addRow("NVENC preset:", cmbNvPreset_);
	fQ->addRow("Output resolution:", cmbScale_);
	fQ->addRow("Replay length:", spnSeconds_);
	fQ->addRow("Max memory:", spnMb_);
	lay->addWidget(gQ);
	connect(sldQuality_, &QSlider::valueChanged, this, [this](int) {
		updateQualityLabel();
		syncPresetCombo();
	});
	connect(cmbNvPreset_, &QComboBox::currentIndexChanged, this, [this](int) { syncPresetCombo(); });
	connect(cmbRate_, &QComboBox::currentIndexChanged, this, [this](int) {
		updateRateEnables();
		syncPresetCombo();
	});
	connect(cmbEncoder_, &QComboBox::currentIndexChanged, this, [this](int) { updateRateEnables(); });
	connect(cmbPreset_, &QComboBox::activated, this, [this](int) {
		QString p = cmbPreset_->currentData().toString();
		if (p == "custom")
			return;
		int q = p == "balanced" ? 23 : p == "high" ? 20 : 16;
		QString nv = p == "balanced" ? "p4" : p == "high" ? "p5" : "p6";
		cmbRate_->setCurrentIndex(cmbRate_->findData("cqp"));
		sldQuality_->setValue(q);
		selectCombo(cmbNvPreset_, nv);
		updateRateEnables();
		syncPresetCombo();
	});

	// ---- Quick clip
	auto *gQc = new QGroupBox("Quick clip");
	auto *fQc = new QFormLayout(gQc);
	chkQuick_ = new QCheckBox("Enable quick clip (shorter buffer, saved with its own hotkey)");
	spnQuick_ = new QSpinBox;
	spnQuick_->setRange(5, 600);
	spnQuick_->setSingleStep(5);
	spnQuick_->setSuffix(" s");
	fQc->addRow(chkQuick_);
	fQc->addRow("Quick clip length:", spnQuick_);
	lay->addWidget(gQc);

	// ---- Recording
	auto *gRec = new QGroupBox("Recording");
	auto *vRec = new QVBoxLayout(gRec);
	btnRecord_ = new QPushButton("Start recording");
	connect(btnRecord_, &QPushButton::clicked, this, [] { Controller::get().toggleRecording(); });
	auto *noteRec = new QLabel("Format: crash-safe MP4. Recording runs alongside instant replay on the same encoders.");
	noteRec->setWordWrap(true);
	vRec->addWidget(btnRecord_, 0, Qt::AlignLeft);
	vRec->addWidget(noteRec);
	lay->addWidget(gRec);

	// ---- Audio
	auto *gAud = new QGroupBox("Audio");
	auto *fAud = new QFormLayout(gAud);
	chkSeparate_ = new QCheckBox("Separate audio tracks (1 = mix, 2 = game, 3 = microphone)");
	chkMic_ = new QCheckBox("Record microphone");
	cmbAudio_ = new QComboBox;
	for (int b : {128, 160, 192, 256, 320})
		cmbAudio_->addItem(QString("%1 kbps").arg(b), b);
	fAud->addRow(chkSeparate_);
	fAud->addRow(chkMic_);
	fAud->addRow("Audio bitrate:", cmbAudio_);
	lay->addWidget(gAud);

	// ---- Notifications
	auto *gNot = new QGroupBox("Notifications");
	auto *fNot = new QFormLayout(gNot);
	chkOverlay_ = new QCheckBox("Show a notification when a replay is saved");
	cmbCorner_ = new QComboBox;
	cmbCorner_->addItem("Top left", 0);
	cmbCorner_->addItem("Top right", 1);
	cmbCorner_->addItem("Bottom left", 2);
	cmbCorner_->addItem("Bottom right", 3);
	fNot->addRow(chkOverlay_);
	fNot->addRow("Position:", cmbCorner_);
	fNot->addRow(chkSound_);
	lay->addWidget(gNot);

	// ---- Performance
	auto *gPerf = new QGroupBox("Performance");
	auto *fPerf = new QFormLayout(gPerf);
	cmbPriority_ = new QComboBox;
	cmbPriority_->addItem("Normal", "normal");
	cmbPriority_->addItem("Above normal", "above_normal");
	cmbPriority_->addItem("High", "high");
	fPerf->addRow("OBS process priority:", cmbPriority_);
	for (int i = 0; i < 3; i++) {
		lblPerf_[i] = new QLabel;
		fPerf->addRow(lblPerf_[i]);
	}
	lay->addWidget(gPerf);

	// ---- Excluded
	auto *gEx = new QGroupBox("Excluded apps (never treated as a game)");
	auto *vEx = new QVBoxLayout(gEx);
	lstExcluded_ = new QListWidget;
	lstExcluded_->setMinimumHeight(110);
	lstExcluded_->setSelectionMode(QAbstractItemView::ExtendedSelection);
	auto *rowEx = new QHBoxLayout;
	auto *btnAdd = new QPushButton("Add...");
	auto *btnRem = new QPushButton("Remove");
	rowEx->addWidget(btnAdd);
	rowEx->addWidget(btnRem);
	rowEx->addStretch(1);
	vEx->addWidget(lstExcluded_);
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
		if (lstExcluded_->findItems(t, Qt::MatchFixedString).isEmpty())
			lstExcluded_->addItem(t);
	});
	connect(btnRem, &QPushButton::clicked, this, [this] { qDeleteAll(lstExcluded_->selectedItems()); });
	lay->addWidget(gEx);

	// ---- Hotkeys
	auto *gHk = new QGroupBox("Hotkeys");
	auto *fHk = new QFormLayout(gHk);
	for (int i = 0; i < HK; i++) {
		lblHk_[i] = new QLabel;
		fHk->addRow(Controller::hotkeyDesc(i).replace("AutoReplay: ", "") + ":", lblHk_[i]);
	}
	auto *note = new QLabel("Change in OBS Settings \u2192 Hotkeys (AutoReplay: \u2026)");
	note->setWordWrap(true);
	fHk->addRow(note);
	lay->addWidget(gHk);

	// ---- Actions
	auto *rowAct = new QHBoxLayout;
	auto *btnSave = new QPushButton("Save replay now");
	btnToggle_ = new QPushButton("Start instant replay");
	auto *btnQuick = new QPushButton("Save quick clip now");
	rowAct->addWidget(btnSave);
	rowAct->addWidget(btnQuick);
	rowAct->addWidget(btnToggle_);
	rowAct->addStretch(1);
	connect(btnSave, &QPushButton::clicked, this, [] { Controller::get().saveReplay("gui"); });
	connect(btnQuick, &QPushButton::clicked, this, [] { Controller::get().saveQuick("gui"); });
	connect(btnToggle_, &QPushButton::clicked, this, [] { Controller::get().toggleBuffer("gui"); });
	lay->addLayout(rowAct);

	auto *btnCanvas = new QPushButton("Set canvas to my monitor resolution @");
	cmbFps_ = new QComboBox;
	for (int f : {30, 60, 120, 144})
		cmbFps_->addItem(QString("%1 fps").arg(f), f);
	cmbFps_->setCurrentIndex(cmbFps_->findData(60));
	connect(btnCanvas, &QPushButton::clicked, this, [this] {
		QString err = Controller::get().setCanvasToMonitor(cmbFps_->currentData().toInt());
		if (!err.isEmpty())
			QMessageBox::warning(this, "AutoReplay", err);
	});
	auto *rowCanvas = new QHBoxLayout;
	rowCanvas->addWidget(btnCanvas);
	rowCanvas->addWidget(cmbFps_);
	rowCanvas->addStretch(1);
	lay->addLayout(rowCanvas);
	lay->addStretch(1);

	auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Apply | QDialogButtonBox::Cancel);
	outer->addWidget(bb);
	connect(bb->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, [this] { apply(); });
	connect(bb, &QDialogButtonBox::accepted, this, [this] {
		apply();
		hide();
	});
	connect(bb, &QDialogButtonBox::rejected, this, [this] { hide(); });

	timer_ = new QTimer(this);
	timer_->setInterval(1000);
	connect(timer_, &QTimer::timeout, this, [this] { refreshStatus(); });
}

void SettingsDialog::selectCombo(QComboBox *cb, const QString &data)
{
	int i = cb->findData(data);
	if (i >= 0)
		cb->setCurrentIndex(i);
}

void SettingsDialog::updateQualityLabel()
{
	lblQuality_->setText(QString("%1  (lower = better)").arg(sldQuality_->value()));
}

void SettingsDialog::updateRateEnables()
{
	bool vbr = cmbRate_->currentData().toString() == "vbr";
	sldQuality_->setEnabled(!vbr);
	spnTarget_->setEnabled(vbr);
	spnMax_->setEnabled(vbr);
	cmbNvPreset_->setEnabled(cmbEncoder_->currentData().toString().startsWith("obs_nvenc"));
}

void SettingsDialog::syncPresetCombo()
{
	QString key = "custom";
	if (cmbRate_->currentData().toString() == "cqp") {
		int q = sldQuality_->value();
		QString nv = cmbNvPreset_->currentData().toString();
		if (q == 23 && nv == "p4")
			key = "balanced";
		else if (q == 20 && nv == "p5")
			key = "high";
		else if (q == 16 && nv == "p6")
			key = "ultra";
	}
	int i = cmbPreset_->findData(key);
	if (i >= 0 && i != cmbPreset_->currentIndex()) {
		QSignalBlocker b(cmbPreset_);
		cmbPreset_->setCurrentIndex(i);
	}
}

void SettingsDialog::reloadFromConfig()
{
	Controller &c = Controller::get();
	const Config &cfg = c.config();
	selectCombo(cmbTrigger_, cfg.start_trigger);
	selectCombo(cmbMode_, cfg.capture_mode);
	chkStopExit_->setChecked(cfg.stop_on_game_exit);
	spnGrace_->setValue(cfg.stop_grace_sec);
	chkSwitch_->setChecked(cfg.switch_scene);

	cmbMonitor_->clear();
	for (auto &m : c.monitorChoices())
		cmbMonitor_->addItem(m.second, m.first);
	selectCombo(cmbMonitor_, cfg.monitor_id.isEmpty() ? c.currentMonitorId() : cfg.monitor_id);

	edtDir_->setText(cfg.output_dir);
	chkRename_->setChecked(cfg.rename_clips);
	chkSound_->setChecked(cfg.save_sound);
	chkPerGame_->setChecked(cfg.per_game_folders);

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
	updateRateEnables();
	syncPresetCombo();
	chkQuick_->setChecked(cfg.quick_enabled);
	spnQuick_->setValue(cfg.quick_seconds);
	chkSeparate_->setChecked(cfg.separate_audio_tracks);
	chkMic_->setChecked(cfg.record_mic);
	chkOverlay_->setChecked(cfg.overlay_enabled);
	{ int ci = cmbCorner_->findData(cfg.overlay_corner); if (ci >= 0) cmbCorner_->setCurrentIndex(ci); }
	selectCombo(cmbPriority_, cfg.process_priority);
	spnSeconds_->setValue(cfg.replay_seconds);
	spnMb_->setValue(cfg.replay_max_mb);
	selectCombo(cmbAudio_, QString::number(cfg.audio_bitrate));
	int ai = cmbAudio_->findData(cfg.audio_bitrate);
	if (ai >= 0)
		cmbAudio_->setCurrentIndex(ai);

	lstExcluded_->clear();
	lstExcluded_->addItems(cfg.excludedList());
	for (int i = 0; i < HK; i++)
		lblHk_[i]->setText(c.hotkeyText(i));
	refreshStatus();
}

Config SettingsDialog::collect() const
{
	Config c = Controller::get().config();
	c.start_trigger = cmbTrigger_->currentData().toString();
	c.capture_mode = cmbMode_->currentData().toString();
	c.stop_on_game_exit = chkStopExit_->isChecked();
	c.stop_grace_sec = spnGrace_->value();
	c.switch_scene = chkSwitch_->isChecked();
	if (cmbMonitor_->count() > 0)
		c.monitor_id = cmbMonitor_->currentData().toString();
	c.output_dir = edtDir_->text().trimmed().isEmpty() ? Config::defaultOutputDir() : edtDir_->text().trimmed();
	c.rename_clips = chkRename_->isChecked();
	c.save_sound = chkSound_->isChecked();
	if (cmbEncoder_->count() > 0)
		c.encoder = cmbEncoder_->currentData().toString();
	c.quality = sldQuality_->value();
	c.rate_mode = cmbRate_->currentData().toString();
	c.target_mbps = spnTarget_->value();
	c.max_mbps = qMax(spnMax_->value(), spnTarget_->value());
	c.nvenc_preset = cmbNvPreset_->currentData().toString();
	c.output_scale = cmbScale_->currentData().toString();
	c.per_game_folders = chkPerGame_->isChecked();
	c.quick_enabled = chkQuick_->isChecked();
	c.quick_seconds = spnQuick_->value();
	c.separate_audio_tracks = chkSeparate_->isChecked();
	c.record_mic = chkMic_->isChecked();
	c.overlay_enabled = chkOverlay_->isChecked();
	c.overlay_corner = cmbCorner_->currentData().toInt();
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

void SettingsDialog::apply()
{
	Controller::get().applyConfig(collect());
	for (int i = 0; i < HK; i++)
		lblHk_[i]->setText(Controller::get().hotkeyText(i));
}

void SettingsDialog::refreshStatus()
{
	Controller &c = Controller::get();
	lblState_->setText(c.stateText());
	lblGame_->setText(c.currentGameName());
	lblEncoder_->setText(c.encoderName());
	lblRec_->setText(c.recordingText());
	QString pend = c.pendingNotice();
	lblPending_->setText(pend);
	lblPending_->setVisible(!pend.isEmpty());
	QStringList perf = c.perfLines();
	for (int i = 0; i < 3 && i < perf.size(); i++)
		lblPerf_[i]->setText(perf[i]);
	btnRecord_->setText(c.recordingOn() ? "Stop recording" : "Start recording");
	btnRecord_->setEnabled(c.recordingOn() || !c.recordingBusy());
	QString clip = c.lastClip();
	lblClip_->setText(clip.isEmpty() ? QString("(none yet)")
					 : QString("<a href=\"clip\">%1</a>").arg(QFileInfo(clip).fileName().toHtmlEscaped()));
	lblClip_->setToolTip(clip);
	bool on = c.outputOn();
	btnToggle_->setText(on ? "Stop instant replay" : "Start instant replay");
	btnToggle_->setEnabled(c.state() == Controller::State::Stopped || on);
	for (int i = 0; i < HK; i++)
		lblHk_[i]->setText(c.hotkeyText(i));
}

void SettingsDialog::showEvent(QShowEvent *e)
{
	QDialog::showEvent(e);
	timer_->start();
}

void SettingsDialog::hideEvent(QHideEvent *e)
{
	timer_->stop();
	QDialog::hideEvent(e);
}

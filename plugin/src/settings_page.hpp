#pragma once
#include "config.hpp"
#include "controller.hpp"
#include <QHash>
#include <QList>
#include <QPair>
#include <QWidget>
#include <functional>

class QLabel;
class QComboBox;
class QCheckBox;
class QSpinBox;
class QSlider;
class QLineEdit;
class QListWidget;
class QToolButton;
class QTimer;
class QGroupBox;
class QFormLayout;
class QVBoxLayout;
class QGridLayout;
class HotkeyEdit;
class TokenEdit;

// The AutoReplay settings page, hosted as a page of the OBS Settings dialog. Edits are collected into a Config
// and only applied through the dialog's Apply / OK buttons; the status group refreshes once a second while
// the page is visible.
class SettingsPage : public QWidget {
public:
	explicit SettingsPage(QWidget *parent);
	void reloadFromConfig();
	void refreshStatus(bool fromTick = false); // the 1 s tick skips work that cannot have changed
	bool dirty(); // true when the page differs from what was loaded (settles a pending check first)
	void applyNow();
	void discard();
	std::function<void()> onDirty;

protected:
	void showEvent(QShowEvent *e) override;
	void hideEvent(QHideEvent *e) override;
	void changeEvent(QEvent *e) override;

private:
	struct InputCard {
		QCheckBox *enabled = nullptr;
		QLineEdit *name = nullptr;
		QComboBox *src = nullptr;
		QComboBox *dev = nullptr;
		QLabel *dash = nullptr;
		QWidget *tracksW = nullptr;
		QToolButton *tr[6] = {};
		QToolButton *rm = nullptr;
	};

	// build
	QGroupBox *addGroup(QVBoxLayout *page, const QString &title);
	QFormLayout *addForm(QGroupBox *g);
	void buildStatus(QVBoxLayout *page);
	void buildInstantReplay(QVBoxLayout *page);
	void buildClips(QVBoxLayout *page);
	void buildVideo(QVBoxLayout *page, QVBoxLayout *adv);
	void buildAudio(QVBoxLayout *page);
	void buildInputs(QVBoxLayout *page);
	void buildNotifications(QVBoxLayout *page);
	void buildHotkeys(QVBoxLayout *page);
	void buildVoice(QVBoxLayout *page);
	void buildAdvanced(QVBoxLayout *page);
	void onHotkeyCaptured(int idx, const HotkeyCombo &c);
	void hookDirty(QWidget *root);
	void applyMuted();
	void equalizeLabels();

	Config collect() const;
	void markDirty();
	void recheckDirty();
	bool differsFromLoaded() const;
	void setDirty(bool d);
	void updateVisibility();
	void updateQualityLabel();
	void syncNamingCombo();
	void updateNamingPreview();
	void onNamingEdited();
	QString folderPattern() const;
	void setFolderPattern(const QString &pattern);
	void setSubCount(int n);
	void removeSubfolder(int k);
	void insertNamingToken(const QString &key);
	Naming::NameContext namingContext() const;
	void syncPresetCombo();
	void selectCombo(QComboBox *cb, const QString &data);
	void showRow(QWidget *field, bool on);
	void addRow(QFormLayout *f, const QString &label, QWidget *field);
	void addRow(QFormLayout *f, QWidget *field); // checkbox etc. in the field column

	// audio tracks / inputs
	typedef QList<QPair<QString, QString>> NameValueList;
	const NameValueList &sourceChoices(const QString &type);
	void addInputRow(const AudioInput &a);
	void destroyCard(InputCard &k, bool later);
	void relayoutInputs();
	void updateDeviceColumn();
	void previewSound();
	void setupDeviceCombo(InputCard &k, const QString &type, const QString &current);
	void onInputTypeChanged(QComboBox *src);
	void refreshSourceItems();
	void updateTrackUi();
	QList<AudioInput> collectInputs() const;

	static constexpr int HK = 5;
	static constexpr int HK_QUICK = 3;

	bool loading_ = false;
	bool dirty_ = false;
	bool recheck_ = false;   // a dirty check is queued
	QDateTime exampleTime_;  // time shown in the naming preview; fixed since the page was loaded / shown
	QString mutedColor_;     // muted label color last applied
	QList<QPair<QString, QString>> monitorChoices_;
	Config baseline_;        // collect() right after the last load (O(1) struct equality)
	Controller::PerfSnap lastPerf_;
	bool lastPerfValid_ = false;
	bool customForced_ = false;

	// status
	QLabel *lblDot_, *lblState_, *lblRec_, *lblGame_, *lblClip_, *lblPending_;
	QString dotColor_;
	QWidget *statusBox_;

	// instant replay / clips
	QComboBox *cmbScenes_, *cmbTrigger_, *cmbMode_, *cmbMonitor_;
	QLabel *lblScenesHint_ = nullptr, *lblInputsOwn_ = nullptr;
	QCheckBox *chkStopExit_, *chkQuick_;
	QSpinBox *spnGrace_, *spnSeconds_, *spnMb_, *spnQuick_;
	QLabel *lblGraceAfter_ = nullptr, *lblQuickLen_ = nullptr;
	QLineEdit *edtDir_;
	// clip naming
	QComboBox *cmbNaming_ = nullptr;
	static constexpr int SUB_MAX = 4;
	TokenEdit *edtSub_[SUB_MAX] = {}, *edtFile_ = nullptr, *lastTok_ = nullptr;
	QWidget *subRow_[SUB_MAX] = {}, *wAddSub_ = nullptr;
	int subCount_ = 1;
	QLabel *lblSaves_ = nullptr, *lblNameWarn_ = nullptr;
	// video
	QComboBox *cmbEncoder_, *cmbPreset_, *cmbRate_, *cmbNvPreset_, *cmbFps_;
	QComboBox *cmbScale_ = nullptr;
	QSlider *sldQuality_;
	QLabel *lblQuality_;
	QSpinBox *spnTarget_, *spnMax_;
	QWidget *wQuality_;
	// audio
	QComboBox *cmbAudio_;
	QSpinBox *spnTracks_;
	QLineEdit *edtTrack_[6];
	QGridLayout *inputsGrid_;
	QList<QLabel *> inputHeaders_;
	QList<InputCard> cards_;
	QHash<QString, NameValueList> choiceCache_;
	// notifications / hotkeys / advanced
	QCheckBox *chkOverlay_, *chkSwitch_;
	QCheckBox *chkCleanShutdown_ = nullptr;
	QComboBox *cmbCorner_, *cmbPriority_, *cmbSound_;
	QSlider *sldVolume_ = nullptr;
	QLabel *lblVolume_ = nullptr;
	QWidget *wSound_ = nullptr, *wVolume_ = nullptr;
	QListWidget *lstExcluded_;
	HotkeyEdit *hkEdit_[HK] = {};
	QWidget *hkRow_[HK] = {};
	HotkeyCombo hkLoaded_[HK];
	QLabel *lblHkNote_ = nullptr;
	QCheckBox *chkVoice_ = nullptr;
	QLineEdit *edtVoicePhrases_ = nullptr;
	QComboBox *cmbVoiceSens_ = nullptr;
	QComboBox *cmbVoiceMic_ = nullptr;
	QSpinBox *spnVoiceCooldown_ = nullptr;
	QLabel *lblVoiceStatus_ = nullptr;
	QToolButton *btnAdvanced_ = nullptr;
	QWidget *advanced_ = nullptr;
	bool multiMonitor_ = false;
	QLabel *lblPerf_;

	QList<QFormLayout *> forms_;
	QHash<QWidget *, QFormLayout *> rowForm_;
	QTimer *timer_;
};

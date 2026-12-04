#pragma once
#include "config.hpp"
#include <QDialog>

class QLabel;
class QComboBox;
class QCheckBox;
class QSpinBox;
class QSlider;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTimer;

class SettingsDialog : public QDialog {
public:
	explicit SettingsDialog(QWidget *parent);
	void reloadFromConfig();
	void refreshStatus();

protected:
	void showEvent(QShowEvent *e) override;
	void hideEvent(QHideEvent *e) override;

private:
	Config collect() const;
	void apply();
	void updateQualityLabel();
	void updateRateEnables();
	void syncPresetCombo();
	void selectCombo(QComboBox *cb, const QString &data);

	static constexpr int HK = 5;

	QLabel *lblState_, *lblGame_, *lblEncoder_, *lblClip_, *lblQuality_, *lblPending_, *lblRec_;
	QComboBox *cmbTrigger_, *cmbMode_, *cmbMonitor_, *cmbEncoder_, *cmbAudio_;
	QComboBox *cmbPreset_, *cmbRate_, *cmbNvPreset_, *cmbScale_, *cmbCorner_, *cmbPriority_, *cmbFps_;
	QCheckBox *chkStopExit_, *chkSwitch_, *chkRename_, *chkSound_;
	QCheckBox *chkQuick_, *chkSeparate_, *chkMic_, *chkOverlay_, *chkPerGame_;
	QSpinBox *spnGrace_, *spnSeconds_, *spnMb_, *spnQuick_, *spnTarget_, *spnMax_;
	QSlider *sldQuality_;
	QLineEdit *edtDir_;
	QListWidget *lstExcluded_;
	QLabel *lblHk_[HK];
	QLabel *lblPerf_[3];
	QPushButton *btnToggle_, *btnRecord_;
	QTimer *timer_;
};

#pragma once
#include <QTimer>
#include <QWidget>

class QLabel;
class QPushButton;
class ActionButton;

// The AutoReplay dock: whether the replay is on, a button to save it, and the way to the clips and the settings.
// Trouble (voice trigger, disk, lost frames, ...) shows up as a line of text, only while there is some.
class ReplayDock : public QWidget {
public:
	explicit ReplayDock(QWidget *parent = nullptr);
	void refresh();

protected:
	void showEvent(QShowEvent *e) override;
	void hideEvent(QHideEvent *e) override;
	void changeEvent(QEvent *e) override;

private:
	void applyColors();
	// what to warn about, empty while all is well
	QString voiceNotice() const;
	QString diskNotice();
	QString framesNotice() const;

	QLabel *dot_, *state_, *source_;
	QPushButton *toggle_;
	ActionButton *save_;
	QLabel *problem_;
	QTimer tick_; // once a second, only while the dock can be seen
	QString muted_;
	qint64 diskFree_ = -1, diskChecked_ = 0; // free space, and when it was last read
	QString diskKey_;                        // last clip and output folder at that time
};

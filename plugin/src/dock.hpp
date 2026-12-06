#pragma once
#include <QWidget>

class QPushButton;
class QTimer;

// Manual controls for the plugin's own replay buffer, shown as an OBS dock.
class ReplayDock : public QWidget {
public:
	explicit ReplayDock(QWidget *parent = nullptr);
	void refresh();

protected:
	void showEvent(QShowEvent *e) override;

private:
	QPushButton *toggle_, *save_, *quick_, *record_, *shot_;
	QTimer *timer_;
};

#pragma once
#include <QString>
#include <QStringList>

struct Config {
	QString start_trigger = "obs_start"; // obs_start | game_launch | manual
	QString capture_mode = "game_and_desktop"; // game_and_desktop | game_only | desktop_only
	bool stop_on_game_exit = true;
	int stop_grace_sec = 15;
	QString excluded;
	QString output_dir;
	bool rename_clips = true;
	bool save_sound = true;
	int replay_seconds = 300;
	int replay_max_mb = 3000;
	QString encoder = "obs_nvenc_h264_tex";
	int quality = 20;
	int audio_bitrate = 192;
	bool switch_scene = true;
	QString monitor_id;

	// quick clip
	bool quick_enabled = true;
	int quick_seconds = 30;
	// audio
	bool separate_audio_tracks = true;
	bool record_mic = true;
	// rate control / video
	QString rate_mode = "cqp"; // cqp | vbr
	int target_mbps = 50;
	int max_mbps = 80;
	QString nvenc_preset = "p5"; // p1..p7
	QString output_scale = "canvas"; // canvas | 1080 | 1440 | 720
	// folders
	bool per_game_folders = false;
	// system
	QString process_priority = "above_normal"; // normal | above_normal | high
	// notifications
	bool overlay_enabled = true;
	int overlay_corner = 1; // 0 TL, 1 TR, 2 BL, 3 BR

	static QString defaultExcluded();
	static QString defaultOutputDir();
	QStringList excludedList() const;
	// true when the shared encoders must be recreated for the change to take effect
	bool encoderParamsDiffer(const Config &o) const;
	// true when a running replay output must be recreated for the change to take effect (superset of the above)
	bool outputParamsDiffer(const Config &o) const;
};

QString configFilePath();
void loadConfig(Config &c, struct obs_data *root);
void storeConfig(const Config &c, struct obs_data *root);

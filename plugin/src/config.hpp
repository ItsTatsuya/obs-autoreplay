#pragma once
#include <QString>
#include <QStringList>
#include <QList>
#include <cstdint>

struct AudioInput {
	QString name;   // user label
	QString type;   // obs_desktop | obs_mic | game | output_device | input_device | app
	QString device; // device_id (output_device/input_device) or exe file name (app); empty otherwise
	uint32_t tracks = 0; // bit i = track i+1
	bool enabled = true;
	bool operator==(const AudioInput &o) const
	{
		return name == o.name && type == o.type && device == o.device && tracks == o.tracks && enabled == o.enabled;
	}
	bool operator!=(const AudioInput &o) const { return !(*this == o); }
};

struct Config {
	QString start_trigger = "obs_start"; // obs_start | game_launch | manual
	QString capture_mode = "game_and_desktop"; // game_and_desktop | game_only | desktop_only
	bool stop_on_game_exit = true;
	int stop_grace_sec = 15;
	QString excluded;
	QString output_dir;
	QString notify_sound = "chime"; // chime | pop | system | off
	int notify_volume = 70;            // 0..100
	int replay_seconds = 300;
	int replay_max_mb = 3000;
	QString encoder = "obs_nvenc_h264_tex";
	int quality = 20;
	int audio_bitrate = 192;
	bool switch_scene = true;
	QString monitor_id;
	// scenes: "plugin" = the plugin's own AutoReplay scene (game/desktop auto switch);
	// "own" = record whatever OBS shows, detect games through the user's Game Capture sources
	QString scene_mode = "plugin"; // plugin | own
	bool ownScenes() const { return scene_mode == "own"; }

	// quick clip
	bool quick_enabled = true;
	int quick_seconds = 30;
	// audio
	QStringList track_names = {"Full mix", "Game", "Microphone"}; // 1..6 entries
	QList<AudioInput> audio_inputs;
	// rate control / video
	QString rate_mode = "cqp"; // cqp | vbr
	int target_mbps = 50;
	int max_mbps = 80;
	QString nvenc_preset = "p4"; // p1..p7 (p4 matches p5/p6 quality at a much higher encode speed)
	QString output_scale = "canvas"; // canvas | 1080 | 1440 | 720
	// folders
	QString name_folder;                                          // naming pattern of the subfolder(s), "\" = next level
	QString name_file = "{game} {YYYY}.{MM}.{DD} - {HH}.{mm}.{ss}"; // naming pattern of the file name
	// system
	QString process_priority = "above_normal"; // normal | above_normal | high
	bool clean_windows_shutdown = true; // finish recordings and skip OBS's safe-mode prompt after a Windows shutdown
	// notifications
	bool overlay_enabled = true;
	int overlay_corner = 1; // 0 TL, 1 TR, 2 BL, 3 BR
	// voice trigger (offline Windows SAPI 5 grammar)
	bool voice_enabled = false;
	QString voice_phrases = "obs clip that";
	QString voice_sensitivity = "medium"; // low | medium | high
	int voice_cooldown_sec = 3;
	QString voice_mic; // SAPI audio input token id; empty = Windows default recording device

	static QString defaultExcluded();
	static QString defaultOutputDir();
	QStringList excludedList() const;
	int trackCount() const { return qBound(1, (int)track_names.size(), 6); }
	bool operator==(const Config &) const = default;
	// true when the shared encoders must be recreated for the change to take effect
	bool encoderParamsDiffer(const Config &o) const;
	// true when a running replay output must be recreated for the change to take effect (superset of the above)
	bool outputParamsDiffer(const Config &o) const;
};

QString configFilePath();
void loadConfig(Config &c, struct obs_data *root);
void storeConfig(const Config &c, struct obs_data *root);

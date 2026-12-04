#include "config.hpp"
#include "common.hpp"
#include <QDir>
#include <QFileInfo>

QString Config::defaultExcluded()
{
	return "chrome.exe,msedge.exe,firefox.exe,zen.exe,brave.exe,opera.exe,vivaldi.exe,vlc.exe,mpv.exe,explorer.exe,"
	       "discord.exe,obs64.exe,steamwebhelper.exe,msedgewebview2.exe,spotify.exe,applicationframehost.exe";
}

QString Config::defaultOutputDir()
{
	if (QFileInfo::exists("D:/"))
		return QStringLiteral("D:") + QChar(0x5C) + "Recordings";
	return QDir::toNativeSeparators(QDir::homePath() + "/Videos/AutoReplay");
}

QStringList Config::excludedList() const
{
	QStringList out;
	for (const QString &s : excluded.toLower().split(',', Qt::SkipEmptyParts)) {
		QString t = s.trimmed();
		if (!t.isEmpty())
			out << t;
	}
	return out;
}

bool Config::encoderParamsDiffer(const Config &o) const
{
	return encoder != o.encoder || quality != o.quality || audio_bitrate != o.audio_bitrate ||
	       rate_mode != o.rate_mode || target_mbps != o.target_mbps || max_mbps != o.max_mbps ||
	       nvenc_preset != o.nvenc_preset || output_scale != o.output_scale ||
	       separate_audio_tracks != o.separate_audio_tracks || record_mic != o.record_mic;
}

bool Config::outputParamsDiffer(const Config &o) const
{
	return encoderParamsDiffer(o) || replay_seconds != o.replay_seconds || replay_max_mb != o.replay_max_mb ||
	       output_dir != o.output_dir || quick_enabled != o.quick_enabled || quick_seconds != o.quick_seconds;
}

QString configFilePath()
{
	char *dir = obs_module_config_path("");
	if (dir) {
		os_mkdirs(dir);
		bfree(dir);
	}
	char *p = obs_module_config_path("config.json");
	QString s = p ? QString::fromUtf8(p) : QString();
	bfree(p);
	return s;
}

void loadConfig(Config &c, obs_data_t *d)
{
	obs_data_set_default_string(d, "start_trigger", "obs_start");
	obs_data_set_default_string(d, "capture_mode", "game_and_desktop");
	obs_data_set_default_bool(d, "stop_on_game_exit", true);
	obs_data_set_default_int(d, "stop_grace_sec", 15);
	obs_data_set_default_string(d, "excluded", U8(Config::defaultExcluded()));
	obs_data_set_default_string(d, "output_dir", U8(Config::defaultOutputDir()));
	obs_data_set_default_bool(d, "rename_clips", true);
	obs_data_set_default_bool(d, "save_sound", true);
	obs_data_set_default_int(d, "replay_seconds", 300);
	obs_data_set_default_int(d, "replay_max_mb", 3000);
	obs_data_set_default_string(d, "encoder", "obs_nvenc_h264_tex");
	obs_data_set_default_int(d, "quality", 20);
	obs_data_set_default_int(d, "audio_bitrate", 192);
	obs_data_set_default_bool(d, "switch_scene", true);
	obs_data_set_default_string(d, "monitor_id", "");
	obs_data_set_default_bool(d, "quick_enabled", true);
	obs_data_set_default_int(d, "quick_seconds", 30);
	obs_data_set_default_bool(d, "separate_audio_tracks", true);
	obs_data_set_default_bool(d, "record_mic", true);
	obs_data_set_default_string(d, "rate_mode", "cqp");
	obs_data_set_default_int(d, "target_mbps", 50);
	obs_data_set_default_int(d, "max_mbps", 80);
	obs_data_set_default_string(d, "nvenc_preset", "p5");
	obs_data_set_default_string(d, "output_scale", "canvas");
	obs_data_set_default_bool(d, "per_game_folders", false);
	obs_data_set_default_string(d, "process_priority", "above_normal");
	obs_data_set_default_bool(d, "overlay_enabled", true);
	obs_data_set_default_int(d, "overlay_corner", 1);

	c.start_trigger = QString::fromUtf8(obs_data_get_string(d, "start_trigger"));
	c.capture_mode = QString::fromUtf8(obs_data_get_string(d, "capture_mode"));
	c.stop_on_game_exit = obs_data_get_bool(d, "stop_on_game_exit");
	c.stop_grace_sec = (int)obs_data_get_int(d, "stop_grace_sec");
	c.excluded = QString::fromUtf8(obs_data_get_string(d, "excluded"));
	c.output_dir = QString::fromUtf8(obs_data_get_string(d, "output_dir"));
	c.rename_clips = obs_data_get_bool(d, "rename_clips");
	c.save_sound = obs_data_get_bool(d, "save_sound");
	c.replay_seconds = (int)obs_data_get_int(d, "replay_seconds");
	c.replay_max_mb = (int)obs_data_get_int(d, "replay_max_mb");
	c.encoder = QString::fromUtf8(obs_data_get_string(d, "encoder"));
	c.quality = qBound(14, (int)obs_data_get_int(d, "quality"), 30);
	c.audio_bitrate = (int)obs_data_get_int(d, "audio_bitrate");
	c.switch_scene = obs_data_get_bool(d, "switch_scene");
	c.monitor_id = QString::fromUtf8(obs_data_get_string(d, "monitor_id"));
	c.quick_enabled = obs_data_get_bool(d, "quick_enabled");
	c.quick_seconds = qBound(5, (int)obs_data_get_int(d, "quick_seconds"), 600);
	c.separate_audio_tracks = obs_data_get_bool(d, "separate_audio_tracks");
	c.record_mic = obs_data_get_bool(d, "record_mic");
	c.rate_mode = QString::fromUtf8(obs_data_get_string(d, "rate_mode"));
	if (c.rate_mode != "cqp" && c.rate_mode != "vbr")
		c.rate_mode = "cqp";
	c.target_mbps = qBound(1, (int)obs_data_get_int(d, "target_mbps"), 500);
	c.max_mbps = qBound(1, (int)obs_data_get_int(d, "max_mbps"), 500);
	if (c.max_mbps < c.target_mbps)
		c.max_mbps = c.target_mbps;
	c.nvenc_preset = QString::fromUtf8(obs_data_get_string(d, "nvenc_preset"));
	if (!QStringList{"p1", "p2", "p3", "p4", "p5", "p6", "p7"}.contains(c.nvenc_preset))
		c.nvenc_preset = "p5";
	c.output_scale = QString::fromUtf8(obs_data_get_string(d, "output_scale"));
	if (!QStringList{"canvas", "1080", "1440", "720"}.contains(c.output_scale))
		c.output_scale = "canvas";
	c.per_game_folders = obs_data_get_bool(d, "per_game_folders");
	c.process_priority = QString::fromUtf8(obs_data_get_string(d, "process_priority"));
	if (!QStringList{"normal", "above_normal", "high"}.contains(c.process_priority))
		c.process_priority = "above_normal";
	c.overlay_enabled = obs_data_get_bool(d, "overlay_enabled");
	c.overlay_corner = qBound(0, (int)obs_data_get_int(d, "overlay_corner"), 3);
	if (c.stop_grace_sec < 0)
		c.stop_grace_sec = 0;
	if (c.replay_seconds < 5)
		c.replay_seconds = 5;
	if (c.output_dir.trimmed().isEmpty())
		c.output_dir = Config::defaultOutputDir();
}

void storeConfig(const Config &c, obs_data_t *d)
{
	obs_data_set_string(d, "start_trigger", U8(c.start_trigger));
	obs_data_set_string(d, "capture_mode", U8(c.capture_mode));
	obs_data_set_bool(d, "stop_on_game_exit", c.stop_on_game_exit);
	obs_data_set_int(d, "stop_grace_sec", c.stop_grace_sec);
	obs_data_set_string(d, "excluded", U8(c.excluded));
	obs_data_set_string(d, "output_dir", U8(c.output_dir));
	obs_data_set_bool(d, "rename_clips", c.rename_clips);
	obs_data_set_bool(d, "save_sound", c.save_sound);
	obs_data_set_int(d, "replay_seconds", c.replay_seconds);
	obs_data_set_int(d, "replay_max_mb", c.replay_max_mb);
	obs_data_set_string(d, "encoder", U8(c.encoder));
	obs_data_set_int(d, "quality", c.quality);
	obs_data_set_int(d, "audio_bitrate", c.audio_bitrate);
	obs_data_set_bool(d, "switch_scene", c.switch_scene);
	obs_data_set_string(d, "monitor_id", U8(c.monitor_id));
	obs_data_set_bool(d, "quick_enabled", c.quick_enabled);
	obs_data_set_int(d, "quick_seconds", c.quick_seconds);
	obs_data_set_bool(d, "separate_audio_tracks", c.separate_audio_tracks);
	obs_data_set_bool(d, "record_mic", c.record_mic);
	obs_data_set_string(d, "rate_mode", U8(c.rate_mode));
	obs_data_set_int(d, "target_mbps", c.target_mbps);
	obs_data_set_int(d, "max_mbps", c.max_mbps);
	obs_data_set_string(d, "nvenc_preset", U8(c.nvenc_preset));
	obs_data_set_string(d, "output_scale", U8(c.output_scale));
	obs_data_set_bool(d, "per_game_folders", c.per_game_folders);
	obs_data_set_string(d, "process_priority", U8(c.process_priority));
	obs_data_set_bool(d, "overlay_enabled", c.overlay_enabled);
	obs_data_set_int(d, "overlay_corner", c.overlay_corner);
}

#include "config.hpp"
#include "overlay.hpp"
#include "sound.hpp"
#include "common.hpp"
#include "naming.hpp"
#include "voice.hpp"
#include <QDir>

QString Config::defaultExcluded()
{
	return "chrome.exe,msedge.exe,firefox.exe,zen.exe,brave.exe,opera.exe,vivaldi.exe,vlc.exe,mpv.exe,explorer.exe,"
	       "discord.exe,obs64.exe,steamwebhelper.exe,msedgewebview2.exe,spotify.exe,applicationframehost.exe";
}

QString Config::defaultOutputDir()
{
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
	       track_names != o.track_names;
}

bool Config::outputParamsDiffer(const Config &o) const
{
	return encoderParamsDiffer(o) || replay_seconds != o.replay_seconds || replay_max_mb != o.replay_max_mb ||
	       output_dir != o.output_dir;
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

static AudioInput mkInput(const char *name, const char *type, uint32_t tracks, bool enabled = true)
{
	AudioInput a;
	a.name = name;
	a.type = type;
	a.tracks = tracks;
	a.enabled = enabled;
	return a;
}

static void loadAudio(Config &c, obs_data_t *d)
{
	c.track_names.clear();
	c.audio_inputs.clear();
	obs_data_array_t *tr = obs_data_get_array(d, "audio_tracks");
	if (!tr) {
		// migrate the old separate_audio_tracks / record_mic switches
		bool sep = obs_data_get_bool(d, "separate_audio_tracks");
		bool mic = obs_data_get_bool(d, "record_mic");
		if (sep) {
			c.track_names = {"Full mix", "Game", "Microphone"};
			c.audio_inputs = {mkInput("Desktop audio", "obs_desktop", 0x1),
					  mkInput("Microphone", "obs_mic", 0x5, mic), mkInput("Game audio", "game", 0x2)};
		} else {
			c.track_names = {"Mix"};
			c.audio_inputs = {mkInput("Desktop audio", "obs_desktop", 0x1),
					  mkInput("Microphone", "obs_mic", 0x1, mic), mkInput("Game audio", "game", 0)};
		}
		return;
	}
	size_t n = obs_data_array_count(tr);
	for (size_t i = 0; i < n && i < 6; i++) {
		obs_data_t *it = obs_data_array_item(tr, i);
		c.track_names << QString::fromUtf8(obs_data_get_string(it, "name"));
		obs_data_release(it);
	}
	obs_data_array_release(tr);
	if (c.track_names.isEmpty())
		c.track_names << "Mix";
	uint32_t valid = (1u << c.track_names.size()) - 1;
	QStringList types{"obs_desktop", "obs_mic", "game", "output_device", "input_device", "app"};
	QStringList once;
	obs_data_array_t *ia = obs_data_get_array(d, "audio_inputs");
	n = ia ? obs_data_array_count(ia) : 0;
	for (size_t i = 0; i < n; i++) {
		obs_data_t *it = obs_data_array_item(ia, i);
		AudioInput a;
		a.name = QString::fromUtf8(obs_data_get_string(it, "name"));
		a.type = QString::fromUtf8(obs_data_get_string(it, "type"));
		a.device = QString::fromUtf8(obs_data_get_string(it, "device"));
		a.tracks = (uint32_t)obs_data_get_int(it, "tracks") & valid;
		a.enabled = obs_data_has_user_value(it, "enabled") ? obs_data_get_bool(it, "enabled") : true;
		obs_data_release(it);
		if (!types.contains(a.type))
			continue;
		if (a.type == "obs_desktop" || a.type == "obs_mic" || a.type == "game") {
			if (once.contains(a.type))
				continue;
			once << a.type;
			a.device.clear();
		}
		c.audio_inputs << a;
	}
	if (ia)
		obs_data_array_release(ia);
}

static void storeAudio(const Config &c, obs_data_t *d)
{
	obs_data_array_t *tr = obs_data_array_create();
	for (const QString &n : c.track_names) {
		obs_data_t *it = obs_data_create();
		obs_data_set_string(it, "name", U8(n));
		obs_data_array_push_back(tr, it);
		obs_data_release(it);
	}
	obs_data_set_array(d, "audio_tracks", tr);
	obs_data_array_release(tr);
	obs_data_array_t *ia = obs_data_array_create();
	for (const AudioInput &a : c.audio_inputs) {
		obs_data_t *it = obs_data_create();
		obs_data_set_string(it, "name", U8(a.name));
		obs_data_set_string(it, "type", U8(a.type));
		obs_data_set_string(it, "device", U8(a.device));
		obs_data_set_int(it, "tracks", a.tracks);
		obs_data_set_bool(it, "enabled", a.enabled);
		obs_data_array_push_back(ia, it);
		obs_data_release(it);
	}
	obs_data_set_array(d, "audio_inputs", ia);
	obs_data_array_release(ia);
	// legacy keys are no longer written
	obs_data_unset_user_value(d, "separate_audio_tracks");
	obs_data_unset_user_value(d, "record_mic");
}

void loadConfig(Config &c, obs_data_t *d)
{
	obs_data_set_default_string(d, "start_trigger", "obs_start");
	obs_data_set_default_string(d, "capture_mode", "game_and_desktop");
	obs_data_set_default_bool(d, "stop_on_game_exit", true);
	obs_data_set_default_int(d, "stop_grace_sec", 15);
	obs_data_set_default_string(d, "excluded", U8(Config::defaultExcluded()));
	obs_data_set_default_string(d, "output_dir", U8(Config::defaultOutputDir()));
	obs_data_set_default_bool(d, "save_sound", true);
	obs_data_set_default_int(d, "replay_seconds", 300);
	obs_data_set_default_int(d, "replay_max_mb", 3000);
	obs_data_set_default_string(d, "encoder", "obs_nvenc_h264_tex");
	obs_data_set_default_int(d, "quality", 20);
	obs_data_set_default_int(d, "audio_bitrate", 192);
	obs_data_set_default_bool(d, "switch_scene", true);
	obs_data_set_default_string(d, "monitor_id", "");
	obs_data_set_default_string(d, "scene_mode", "plugin");
	obs_data_set_default_bool(d, "separate_audio_tracks", true); // legacy, migration only
	obs_data_set_default_bool(d, "record_mic", true);            // legacy, migration only
	obs_data_set_default_string(d, "rate_mode", "cqp");
	obs_data_set_default_int(d, "target_mbps", 50);
	obs_data_set_default_int(d, "max_mbps", 80);
	obs_data_set_default_string(d, "nvenc_preset", "p3");
	obs_data_set_default_string(d, "output_scale", "canvas");
	obs_data_set_default_string(d, "process_priority", "above_normal");
	obs_data_set_default_bool(d, "clean_windows_shutdown", true);
	obs_data_set_default_bool(d, "overlay_enabled", true);
	obs_data_set_default_int(d, "overlay_corner", 1);
	obs_data_set_default_string(d, "overlay_style", "picture");
	obs_data_set_default_int(d, "overlay_seconds", 3);
	obs_data_set_default_bool(d, "voice_enabled", false);
	obs_data_set_default_string(d, "voice_phrases", "obs clip that");
	obs_data_set_default_int(d, "voice_cooldown_sec", 3);
	obs_data_set_default_string(d, "voice_mic", "");
	obs_data_set_default_string(d, "notify_sound", "tick");
	obs_data_set_default_int(d, "notify_volume", 70);

	c.start_trigger = QString::fromUtf8(obs_data_get_string(d, "start_trigger"));
	c.capture_mode = QString::fromUtf8(obs_data_get_string(d, "capture_mode"));
	c.stop_on_game_exit = obs_data_get_bool(d, "stop_on_game_exit");
	c.stop_grace_sec = (int)obs_data_get_int(d, "stop_grace_sec");
	c.excluded = QString::fromUtf8(obs_data_get_string(d, "excluded"));
	c.output_dir = QString::fromUtf8(obs_data_get_string(d, "output_dir"));
	const bool saveSound = obs_data_get_bool(d, "save_sound"); // configs from before notify_sound existed
	c.notify_sound = QString::fromUtf8(obs_data_get_string(d, "notify_sound"));
	if (!obs_data_has_user_value(d, "notify_sound") && !saveSound)
		c.notify_sound = "off"; // an old config (from before notify_sound existed) that had sound switched off
	if (!Sound::known(c.notify_sound))
		c.notify_sound = "tick"; // also replaces the earlier "chime" and "pop"
	c.notify_volume = qBound(0, (int)obs_data_get_int(d, "notify_volume"), 100);
	c.replay_seconds = (int)obs_data_get_int(d, "replay_seconds");
	c.replay_max_mb = (int)obs_data_get_int(d, "replay_max_mb");
	c.encoder = QString::fromUtf8(obs_data_get_string(d, "encoder"));
	c.quality = qBound(14, (int)obs_data_get_int(d, "quality"), 30);
	c.audio_bitrate = (int)obs_data_get_int(d, "audio_bitrate");
	c.switch_scene = obs_data_get_bool(d, "switch_scene");
	c.monitor_id = QString::fromUtf8(obs_data_get_string(d, "monitor_id"));
	c.scene_mode = QString::fromUtf8(obs_data_get_string(d, "scene_mode"));
	if (c.scene_mode != "plugin" && c.scene_mode != "own")
		c.scene_mode = "plugin";
	loadAudio(c, d);
	c.rate_mode = QString::fromUtf8(obs_data_get_string(d, "rate_mode"));
	if (c.rate_mode != "cqp" && c.rate_mode != "vbr")
		c.rate_mode = "cqp";
	c.target_mbps = qBound(1, (int)obs_data_get_int(d, "target_mbps"), 500);
	c.max_mbps = qBound(1, (int)obs_data_get_int(d, "max_mbps"), 500);
	if (c.max_mbps < c.target_mbps)
		c.max_mbps = c.target_mbps;
	c.nvenc_preset = QString::fromUtf8(obs_data_get_string(d, "nvenc_preset"));
	if (!QStringList{"p1", "p2", "p3", "p4", "p5", "p6", "p7"}.contains(c.nvenc_preset))
		c.nvenc_preset = "p3";
	if (obs_data_get_int(d, "preset_rev") < 2 && c.rate_mode == "cqp") {
		// 1.4.0 moved the quality presets to faster NVENC presets with the same image quality
		// (Balanced p4 -> p3, High p5 -> p4, Ultra p6 -> p4); configs on one of the old presets follow them
		if (c.quality == 23 && c.nvenc_preset == "p4")
			c.nvenc_preset = "p3";
		else if ((c.quality == 20 && c.nvenc_preset == "p5") || (c.quality == 16 && c.nvenc_preset == "p6"))
			c.nvenc_preset = "p4";
	}
	// High and Ultra use p3 as well. On 1080p60 gameplay it needs 31 % less of the video engine than p4, for
	// the same VMAF and file size.
	if (obs_data_get_int(d, "preset_rev") < 3 && c.rate_mode == "cqp" && c.nvenc_preset == "p4" &&
	    (c.quality == 20 || c.quality == 16))
		c.nvenc_preset = "p3";
	c.output_scale = QString::fromUtf8(obs_data_get_string(d, "output_scale"));
	if (!QStringList{"canvas", "1080", "1440", "720"}.contains(c.output_scale))
		c.output_scale = "canvas";
	if (obs_data_has_user_value(d, "name_file")) {
		c.name_folder = QString::fromUtf8(obs_data_get_string(d, "name_folder"));
		c.name_file = QString::fromUtf8(obs_data_get_string(d, "name_file"));
	} else {
		// migrate the old "rename clips" / "per-game folders" switches
		bool per = obs_data_has_user_value(d, "per_game_folders") && obs_data_get_bool(d, "per_game_folders");
		bool ren = !obs_data_has_user_value(d, "rename_clips") || obs_data_get_bool(d, "rename_clips");
		const auto &pre = Naming::presets();
		c.name_folder = per ? QString("{game}") : QString();
		c.name_file = QString::fromUtf8((ren || per) ? pre[0].file : pre[3].file);
	}
	c.process_priority = QString::fromUtf8(obs_data_get_string(d, "process_priority"));
	c.clean_windows_shutdown = obs_data_get_bool(d, "clean_windows_shutdown");
	if (!QStringList{"normal", "above_normal", "high"}.contains(c.process_priority))
		c.process_priority = "above_normal";
	c.overlay_enabled = obs_data_get_bool(d, "overlay_enabled");
	c.overlay_corner = qBound(0, (int)obs_data_get_int(d, "overlay_corner"), Overlay::kCorners - 1);
	c.overlay_style = QString::fromUtf8(obs_data_get_string(d, "overlay_style"));
	c.overlay_seconds = qBound(1, (int)obs_data_get_int(d, "overlay_seconds"), 10);
	c.voice_enabled = obs_data_get_bool(d, "voice_enabled");
	c.voice_phrases = QString::fromUtf8(obs_data_get_string(d, "voice_phrases")).trimmed();
	if (c.voice_phrases.isEmpty())
		c.voice_phrases = "obs clip that";
	c.voice_sensitivity = QString::fromUtf8(obs_data_get_string(d, "voice_level"));
	if (!QStringList{"strict", "normal", "sensitive"}.contains(c.voice_sensitivity)) {
		// up to 1.5 the setting was a confidence cut-off: "low" triggered most easily, "high" least
		const QString old = QString::fromUtf8(obs_data_get_string(d, "voice_sensitivity"));
		c.voice_sensitivity = old == "low" ? "sensitive" : old == "high" ? "strict" : "normal";
	}
	c.voice_cooldown_sec = qBound(1, (int)obs_data_get_int(d, "voice_cooldown_sec"), 30);
	c.voice_mic = VoiceTrigger::migrateMicId(QString::fromUtf8(obs_data_get_string(d, "voice_mic")));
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
	obs_data_set_bool(d, "save_sound", c.notify_sound != "off");
	obs_data_set_string(d, "notify_sound", c.notify_sound.toUtf8().constData());
	obs_data_set_int(d, "notify_volume", c.notify_volume);
	obs_data_set_int(d, "replay_seconds", c.replay_seconds);
	obs_data_set_int(d, "replay_max_mb", c.replay_max_mb);
	obs_data_set_string(d, "encoder", U8(c.encoder));
	obs_data_set_int(d, "quality", c.quality);
	obs_data_set_int(d, "audio_bitrate", c.audio_bitrate);
	obs_data_set_bool(d, "switch_scene", c.switch_scene);
	obs_data_set_string(d, "monitor_id", U8(c.monitor_id));
	obs_data_set_string(d, "scene_mode", U8(c.scene_mode));
	storeAudio(c, d);
	obs_data_set_string(d, "rate_mode", U8(c.rate_mode));
	obs_data_set_int(d, "target_mbps", c.target_mbps);
	obs_data_set_int(d, "max_mbps", c.max_mbps);
	obs_data_set_string(d, "nvenc_preset", U8(c.nvenc_preset));
	obs_data_set_int(d, "preset_rev", 3);
	obs_data_set_string(d, "output_scale", U8(c.output_scale));
	obs_data_set_string(d, "name_folder", U8(c.name_folder));
	obs_data_set_string(d, "name_file", U8(c.name_file));
	// legacy keys are no longer written
	obs_data_unset_user_value(d, "rename_clips");
	obs_data_unset_user_value(d, "per_game_folders");
	obs_data_set_string(d, "process_priority", U8(c.process_priority));
	obs_data_set_bool(d, "clean_windows_shutdown", c.clean_windows_shutdown);
	obs_data_set_bool(d, "overlay_enabled", c.overlay_enabled);
	obs_data_set_int(d, "overlay_corner", c.overlay_corner);
	obs_data_set_string(d, "overlay_style", U8(c.overlay_style));
	obs_data_set_int(d, "overlay_seconds", c.overlay_seconds);
	obs_data_set_bool(d, "voice_enabled", c.voice_enabled);
	obs_data_set_string(d, "voice_phrases", U8(c.voice_phrases));
	obs_data_set_string(d, "voice_level", U8(c.voice_sensitivity));
	obs_data_set_int(d, "voice_cooldown_sec", c.voice_cooldown_sec);
	obs_data_set_string(d, "voice_mic", U8(c.voice_mic));
}

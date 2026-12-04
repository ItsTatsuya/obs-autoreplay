#include "controller.hpp"
#include "settings_dialog.hpp"
#include "overlay.hpp"
#include <cmath>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <util/config-file.h>
#include <windows.h>

struct SigCtx {
	int gen;
	int slot;
	obs_output_t *out;
};

namespace {

const char *SCENE_NAME = "AutoReplay";
const char *DESK_NAME = "AR Desktop";
const char *GAME_NAME = "AR Game";

struct HotkeyDef {
	const char *id;
	const char *desc;
	const char *key;
	const char *def;
};
const HotkeyDef HOTKEYS[5] = {
	{"autoreplay.save", "AutoReplay: Save replay", "hk_save", "{\"bindings\":[{\"key\":\"OBS_KEY_F10\",\"alt\":true}]}"},
	{"autoreplay.toggle_buffer", "AutoReplay: Toggle instant replay", "hk_toggle",
	 "{\"bindings\":[{\"key\":\"OBS_KEY_F10\",\"alt\":true,\"shift\":true}]}"},
	{"autoreplay.toggle_record", "AutoReplay: Toggle recording", "hk_record",
	 "{\"bindings\":[{\"key\":\"OBS_KEY_F9\",\"alt\":true}]}"},
	{"autoreplay.save_quick", "AutoReplay: Save quick clip", "hk_quick",
	 "{\"bindings\":[{\"key\":\"OBS_KEY_F8\",\"alt\":true}]}"},
	{"autoreplay.screenshot", "AutoReplay: Take screenshot", "hk_screenshot",
	 "{\"bindings\":[{\"key\":\"OBS_KEY_F1\",\"alt\":true}]}"},
};

void beep(bool ok)
{
	MessageBeep(ok ? MB_ICONASTERISK : MB_ICONHAND);
}

const char *stateName(int s)
{
	static const char *n[] = {"Stopped", "Starting", "Active", "Stopping", "RestartPending"};
	return n[s];
}

struct Cand {
	const char *id;
	const char *name;
};
const Cand ENCODERS[] = {
	{"obs_nvenc_h264_tex", "NVIDIA NVENC H.264"}, {"obs_nvenc_hevc_tex", "NVIDIA NVENC HEVC"},
	{"obs_nvenc_av1_tex", "NVIDIA NVENC AV1"},    {"h264_texture_amf", "AMD AMF H.264"},
	{"h265_texture_amf", "AMD AMF HEVC"},         {"av1_texture_amf", "AMD AMF AV1"},
	{"obs_qsv11_v2", "Intel QuickSync H.264"},    {"obs_x264", "x264 (CPU)"},
};

bool encoderRegistered(const char *id)
{
	const char *eid;
	for (size_t i = 0; obs_enum_encoder_types(i, &eid); i++)
		if (strcmp(eid, id) == 0)
			return true;
	return false;
}

bool outputRegistered(const char *id)
{
	const char *oid;
	for (size_t i = 0; obs_enum_output_types(i, &oid); i++)
		if (strcmp(oid, id) == 0)
			return true;
	return false;
}

void fillVideoSettings(obs_data_t *s, const QString &id, const Config &c)
{
	const bool vbr = c.rate_mode == "vbr";
	const int q = c.quality;
	const int kbps = c.target_mbps * 1000;
	const int maxkbps = qMax(c.max_mbps, c.target_mbps) * 1000;
	obs_data_set_int(s, "keyint_sec", 2);
	if (id.startsWith("obs_nvenc")) {
		obs_data_set_string(s, "rate_control", vbr ? "VBR" : "CQP");
		obs_data_set_int(s, "cqp", q);
		obs_data_set_int(s, "bitrate", kbps);
		obs_data_set_int(s, "max_bitrate", maxkbps);
		obs_data_set_string(s, "preset", U8(c.nvenc_preset)); // v2 encoders read "preset"
		obs_data_set_string(s, "preset2", U8(c.nvenc_preset)); // legacy key
		obs_data_set_string(s, "tune", "hq");
		obs_data_set_string(s, "multipass", "qres");
		if (id == "obs_nvenc_h264_tex")
			obs_data_set_string(s, "profile", "high");
		else if (id == "obs_nvenc_hevc_tex")
			obs_data_set_string(s, "profile", "main");
		obs_data_set_int(s, "bf", 2);
		obs_data_set_bool(s, "lookahead", false);
	} else if (id.endsWith("_texture_amf")) {
		obs_data_set_string(s, "rate_control", vbr ? "VBR" : "CQP");
		obs_data_set_int(s, "cqp", q);
		obs_data_set_int(s, "bitrate", kbps); // AMF has no separate max bitrate property
		obs_data_set_string(s, "preset", "quality");
		if (id.startsWith("h264")) {
			obs_data_set_string(s, "profile", "high");
			obs_data_set_int(s, "bf", 2);
		} else if (id.startsWith("h265")) {
			obs_data_set_string(s, "profile", "main");
		}
	} else if (id.startsWith("obs_qsv11")) {
		obs_data_set_string(s, "rate_control", vbr ? "VBR" : "ICQ");
		obs_data_set_int(s, "icq_quality", q);
		obs_data_set_int(s, "bitrate", kbps);
		obs_data_set_int(s, "max_bitrate", maxkbps);
		obs_data_set_string(s, "target_usage", "TU4");
		obs_data_set_string(s, "profile", "high");
		obs_data_set_int(s, "bframes", 2);
	} else {
		obs_data_set_string(s, "rate_control", vbr ? "VBR" : "CRF");
		obs_data_set_int(s, "crf", q);
		obs_data_set_int(s, "bitrate", kbps);
		obs_data_set_int(s, "buffer_size", maxkbps);
		obs_data_set_string(s, "preset", "veryfast");
	}
}

obs_source_t *ensureSource(const char *id, const char *name, void (*fill)(obs_data_t *))
{
	obs_source_t *src = obs_get_source_by_name(name);
	if (src)
		return src;
	obs_data_t *s = obs_data_create();
	fill(s);
	src = obs_source_create(id, name, s, nullptr);
	obs_data_release(s);
	if (src)
		ar_log("created source %s (%s)", name, id);
	else
		ar_warn("failed to create source %s", name);
	return src;
}

obs_sceneitem_t *ensureInScene(obs_scene_t *scene, obs_source_t *src, const char *name)
{
	obs_sceneitem_t *item = obs_scene_find_source(scene, name);
	if (!item) {
		item = obs_scene_add(scene, src);
		ar_log("added %s to scene", name);
	}
	return item;
}

void fitToCanvas(obs_sceneitem_t *item)
{
	if (!item)
		return;
	obs_video_info ovi;
	if (!obs_get_video_info(&ovi))
		return;
	vec2 pos = {{0.f, 0.f}};
	obs_sceneitem_set_pos(item, &pos);
	obs_sceneitem_set_alignment(item, OBS_ALIGN_LEFT | OBS_ALIGN_TOP);
	vec2 b = {{(float)ovi.base_width, (float)ovi.base_height}};
	obs_sceneitem_set_bounds_type(item, OBS_BOUNDS_SCALE_INNER);
	obs_sceneitem_set_bounds_alignment(item, 0);
	obs_sceneitem_set_bounds(item, &b);
}

} // namespace

Controller &Controller::get()
{
	static Controller *inst = new Controller(); // intentionally never destroyed
	return *inst;
}

int Controller::hotkeyCount()
{
	return 5;
}
QString Controller::hotkeyDesc(int i)
{
	return QString::fromUtf8(HOTKEYS[i].desc);
}

// ------------------------------------------------------------------ init / events

void Controller::init()
{
	QString path = configFilePath();
	obs_data_t *d = path.isEmpty() ? nullptr : obs_data_create_from_json_file_safe(U8(path), "bak");
	if (!d)
		d = obs_data_create();
	loadConfig(cfg_, d);
	saved_hotkeys_ = d;
	grace_timer_.setSingleShot(true);
	QObject::connect(&grace_timer_, &QTimer::timeout, [this] { graceElapsed(); });
	for (int i = 0; i < S_COUNT; i++) {
		wd_[i].setSingleShot(true);
		QObject::connect(&wd_[i], &QTimer::timeout, [this, i] {
			if (slots_[i].st == State::Stopping) {
				ar_warn("output %d did not stop in time, forcing", i);
				if (slots_[i].out)
					obs_output_force_stop(slots_[i].out);
				onOutputStopped(i, slots_[i].gen, 0, "forced stop (timeout)");
			}
		});
	}
	applySystemSettings();
	ar_log("config loaded: trigger=%s mode=%s encoder=%s dir=%s", U8(cfg_.start_trigger), U8(cfg_.capture_mode),
	       U8(cfg_.encoder), U8(cfg_.output_dir));
}

void Controller::onFrontendEvent(enum obs_frontend_event ev)
{
	if (shut_)
		return;
	switch (ev) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		loaded_ = true;
		Overlay::init();
		overlay_ready_ = true;
		applySystemSettings();
		registerHotkeys();
		setup();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		if (loaded_)
			setup();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
		teardownScene();
		break;
	case OBS_FRONTEND_EVENT_SCREENSHOT_TAKEN:
		onScreenshotTaken();
		break;
	case OBS_FRONTEND_EVENT_EXIT:
		shutdown();
		break;
	default:
		break;
	}
}

void Controller::shutdown()
{
	if (shut_)
		return;
	shut_ = true;
	g_shutdown = true;
	ar_log("shutdown");
	grace_timer_.stop();
	for (int i = 0; i < S_COUNT; i++)
		wd_[i].stop();
	persist();
	if (dialog_) {
		delete dialog_.data();
		dialog_ = nullptr;
	}
	teardownScene();
	logPerf("shutdown");
	// Finalize a running recording gracefully (bounded wait), then force-stop everything else.
	if (slots_[S_REC].out && obs_output_active(slots_[S_REC].out)) {
		obs_output_stop(slots_[S_REC].out);
		for (int n = 0; n < 100 && obs_output_active(slots_[S_REC].out); n++)
			Sleep(50);
	}
	for (int i = 0; i < S_COUNT; i++) {
		if (slots_[i].out && obs_output_active(slots_[i].out))
			obs_output_force_stop(slots_[i].out);
		destroySlot(i);
	}
	Overlay::shutdown();
	if (saved_hotkeys_) {
		obs_data_release(saved_hotkeys_);
		saved_hotkeys_ = nullptr;
	}
	ar_log("shutdown complete");
}

// ------------------------------------------------------------------ hotkeys / persistence

void Controller::registerHotkeys()
{
	if (hotkeys_registered_)
		return;
	hotkeys_registered_ = true;
	for (int i = 0; i < 5; i++) {
		hk_ids_[i] = obs_hotkey_register_frontend(
			HOTKEYS[i].id, HOTKEYS[i].desc,
			[](void *data, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
				if (!pressed)
					return;
				int idx = (int)(intptr_t)data;
				post_ui([idx] { Controller::get().onHotkey(idx); });
			},
			(void *)(intptr_t)i);
		// A saved (even empty) binding wins so the user can unbind; defaults only when never saved.
		bool loaded = false;
		if (saved_hotkeys_ && obs_data_has_user_value(saved_hotkeys_, HOTKEYS[i].key)) {
			obs_data_array_t *arr = obs_data_get_array(saved_hotkeys_, HOTKEYS[i].key);
			if (arr) {
				obs_hotkey_load(hk_ids_[i], arr);
				obs_data_array_release(arr);
				loaded = true;
			}
		}
		if (!loaded) {
			obs_data_t *d = obs_data_create_from_json(HOTKEYS[i].def);
			if (d) {
				obs_data_array_t *da = obs_data_get_array(d, "bindings");
				if (da) {
					obs_hotkey_load(hk_ids_[i], da);
					obs_data_array_release(da);
				}
				obs_data_release(d);
			}
		}
	}
	ar_log("hotkeys registered");
}

void Controller::onHotkey(int idx)
{
	if (shut_)
		return;
	switch (idx) {
	case 0:
		saveReplay("hotkey");
		break;
	case 1:
		toggleBuffer("hotkey");
		break;
	case 2:
		toggleRecording();
		break;
	case 3:
		saveQuick("hotkey");
		break;
	default:
		takeScreenshot();
		break;
	}
}

void Controller::persist()
{
	obs_data_t *d = obs_data_create();
	storeConfig(cfg_, d);
	for (int i = 0; i < 5; i++) {
		if (hk_ids_[i] == OBS_INVALID_HOTKEY_ID)
			continue;
		obs_data_array_t *arr = obs_hotkey_save(hk_ids_[i]);
		if (arr) {
			obs_data_set_array(d, HOTKEYS[i].key, arr);
			obs_data_array_release(arr);
		}
	}
	QString path = configFilePath();
	if (!path.isEmpty()) {
		if (obs_data_save_json_safe(d, U8(path), "tmp", "bak"))
			ar_log("config saved");
		else
			ar_warn("failed to save config to %s", U8(path));
	}
	obs_data_release(d);
}

QString Controller::hotkeyText(int idx) const
{
	if (hk_ids_[idx] == OBS_INVALID_HOTKEY_ID)
		return "(not registered)";
	obs_data_array_t *arr = obs_hotkey_save(hk_ids_[idx]);
	QStringList combos;
	if (arr) {
		for (size_t i = 0; i < obs_data_array_count(arr); i++) {
			obs_data_t *it = obs_data_array_item(arr, i);
			QStringList parts;
			if (obs_data_get_bool(it, "control"))
				parts << "Ctrl";
			if (obs_data_get_bool(it, "alt"))
				parts << "Alt";
			if (obs_data_get_bool(it, "shift"))
				parts << "Shift";
			if (obs_data_get_bool(it, "command"))
				parts << "Win";
			obs_key_t k = obs_key_from_name(obs_data_get_string(it, "key"));
			if (k != OBS_KEY_NONE) {
				struct dstr s;
				dstr_init(&s);
				obs_key_to_str(k, &s);
				parts << QString::fromUtf8(s.array ? s.array : "?");
				dstr_free(&s);
			}
			if (!parts.isEmpty())
				combos << parts.join("+");
			obs_data_release(it);
		}
		obs_data_array_release(arr);
	}
	return combos.isEmpty() ? QString("(not set)") : combos.join(", ");
}

// ------------------------------------------------------------------ game / trigger logic

bool Controller::isExcluded(const QString &exe) const
{
	QString e = exe.toLower();
	return !e.isEmpty() && cfg_.excludedList().contains(e);
}

QString Controller::effectiveTrigger() const
{
	if (cfg_.capture_mode == "game_only" && cfg_.start_trigger != "manual")
		return "game_launch";
	return cfg_.start_trigger;
}

QString Controller::friendlyName(const QString &title, const QString &exe)
{
	auto sanitize = [](const QString &s) {
		QString o;
		for (QChar c : s) {
			if (c.unicode() < 0x20 || QString("\\/:*?\"<>|").contains(c))
				continue;
			o += c;
		}
		o = o.trimmed();
		if (o.size() > 60) {
			int cut = 60;
			if (o[cut - 1].isHighSurrogate())
				cut--;
			o = o.left(cut).trimmed();
		}
		while (!o.isEmpty() && (o.endsWith('.') || o.endsWith(' ')))
			o.chop(1);
		return o;
	};
	QString n = sanitize(title);
	if (n.isEmpty()) {
		QString e = exe;
		if (e.endsWith(".exe", Qt::CaseInsensitive))
			e.chop(4);
		n = sanitize(e);
	}
	if (n.isEmpty())
		n = "Game";
	return n;
}

void Controller::applyVisibility(const QString &reason)
{
	if (!desk_item_)
		return;
	bool vis;
	if (cfg_.capture_mode == "game_only")
		vis = false;
	else if (cfg_.capture_mode == "desktop_only")
		vis = true;
	else
		vis = !gameActive();
	obs_sceneitem_set_visible(desk_item_, vis);
	if (last_vis_ != (int)vis) {
		last_vis_ = vis;
		ar_log("desktop capture %s (%s)", vis ? "VISIBLE" : "HIDDEN", U8(reason));
	}
}

void Controller::applyTrigger(const QString &reason, bool settingsChanged)
{
	QString t = effectiveTrigger();
	if (t == "obs_start") {
		cancelGrace("trigger is obs_start");
		startReplay("trigger obs_start (" + reason + ")");
	} else if (t == "game_launch") {
		if (gameActive()) {
			cancelGrace("game active");
			startReplay("game launch (" + reason + ")");
		} else if (cfg_.stop_on_game_exit && outputOn() && settingsChanged) {
			scheduleGrace();
		}
	} else {
		cancelGrace("trigger is manual");
	}
}

void Controller::onGameStateChanged(const QString &reason)
{
	applyVisibility(reason);
	if (!setup_done_)
		return;
	QString t = effectiveTrigger();
	if (gameActive()) {
		cancelGrace("game hooked");
		if (t == "game_launch")
			startReplay("game launch: " + friendlyName(hooked_.title, hooked_.exe));
	} else if (t == "game_launch" && cfg_.stop_on_game_exit && outputOn()) {
		scheduleGrace();
	}
	notifyStatus();
}

void Controller::setHooked(bool on, const QString &exe, const QString &title, const QString &cls)
{
	bool was = gameActive();
	if (!on && hooked_.on && !isExcluded(hooked_.exe)) {
		last_game_ = friendlyName(hooked_.title, hooked_.exe);
		last_game_time_ = time(nullptr);
	}
	hooked_.on = on;
	hooked_.exe = exe;
	hooked_.title = title;
	hooked_.cls = cls;
	if (on)
		ar_log("game_capture HOOKED exe=%s title=\"%s\" class=%s excluded=%s", U8(exe), U8(title), U8(cls),
		       isExcluded(exe) ? "true" : "false");
	else
		ar_log("game_capture UNHOOKED");
	if (was != gameActive() || on)
		onGameStateChanged(on ? "hooked" : "unhooked");
}

void Controller::queryHooked()
{
	if (!game_src_)
		return;
	proc_handler_t *ph = obs_source_get_proc_handler(game_src_);
	if (!ph)
		return;
	calldata_t cd = {};
	if (proc_handler_call(ph, "get_hooked", &cd)) {
		if (calldata_bool(&cd, "hooked")) {
			const char *e = calldata_string(&cd, "executable");
			const char *t = calldata_string(&cd, "title");
			const char *c = calldata_string(&cd, "class");
			setHooked(true, QString::fromUtf8(e ? e : ""), QString::fromUtf8(t ? t : ""),
				  QString::fromUtf8(c ? c : ""));
		} else {
			hooked_ = Hooked();
			ar_log("initial state: no game hooked");
		}
	} else {
		ar_warn("get_hooked proc call failed");
	}
	calldata_free(&cd);
}

void Controller::scheduleGrace()
{
	if (grace_timer_.isActive())
		return;
	int sec = qMax(0, cfg_.stop_grace_sec);
	ar_log("instant replay will stop in %ds unless a game hooks again", sec);
	grace_timer_.start(qMax(1, sec * 1000));
}

void Controller::cancelGrace(const QString &why)
{
	if (grace_timer_.isActive()) {
		grace_timer_.stop();
		ar_log("pending stop cancelled: %s", U8(why));
	}
}

void Controller::graceElapsed()
{
	if (shut_)
		return;
	if (!gameActive())
		stopReplay("game exited, grace period elapsed");
}

// ------------------------------------------------------------------ output lifecycle

QString Controller::effectiveEncoder() const
{
	if (encoderRegistered(U8(cfg_.encoder)))
		return cfg_.encoder;
	for (const Cand &c : ENCODERS)
		if (encoderRegistered(c.id)) {
			ar_warn("encoder %s not available, falling back to %s", U8(cfg_.encoder), c.id);
			return c.id;
		}
	return "obs_x264";
}

QList<QPair<QString, QString>> Controller::availableEncoders() const
{
	QList<QPair<QString, QString>> r;
	for (const Cand &c : ENCODERS)
		if (encoderRegistered(c.id))
			r.push_back(QPair<QString, QString>(c.id, c.name));
	if (r.isEmpty())
		r.push_back(QPair<QString, QString>("obs_x264", "x264 (CPU)"));
	return r;
}

QString Controller::encoderName() const
{
	QString id = (venc_ && !active_encoder_.isEmpty()) ? active_encoder_ : effectiveEncoder();
	for (const Cand &c : ENCODERS)
		if (id == c.id)
			return QString::fromUtf8(c.name) + (venc_ ? "" : " (configured)");
	return id;
}

void Controller::outStartCb(void *data, calldata_t *)
{
	SigCtx *c = static_cast<SigCtx *>(data);
	int s = c->slot, g = c->gen;
	post_ui([s, g] { Controller::get().onOutputStarted(s, g); });
}

void Controller::outStopCb(void *data, calldata_t *cd)
{
	SigCtx *c = static_cast<SigCtx *>(data);
	int s = c->slot, g = c->gen;
	int code = (int)calldata_int(cd, "code");
	const char *e = calldata_string(cd, "last_error");
	QString err = QString::fromUtf8(e ? e : "");
	post_ui([s, g, code, err] { Controller::get().onOutputStopped(s, g, code, err); });
}

void Controller::outSavedCb(void *data, calldata_t *)
{
	// Read the path here: the mux thread has just finished and a later save could overwrite it.
	SigCtx *ctx = static_cast<SigCtx *>(data);
	QString path;
	proc_handler_t *ph = obs_output_get_proc_handler(ctx->out);
	calldata_t pcd = {};
	if (ph && proc_handler_call(ph, "get_last_replay", &pcd)) {
		const char *p = calldata_string(&pcd, "path");
		if (p)
			path = QString::fromUtf8(p);
	}
	calldata_free(&pcd);
	int s = ctx->slot;
	post_ui([s, path] { Controller::get().onReplaySaved(s, path); });
}

Controller::State Controller::state() const
{
	State s = slots_[S_MAIN].st;
	if (s == State::Stopping && restart_after_stop_)
		return State::RestartPending;
	return s;
}

int Controller::trackCount() const
{
	if (!cfg_.separate_audio_tracks)
		return 1;
	return cfg_.record_mic ? 3 : 2;
}

void Controller::fail(const QString &title, const QString &detail)
{
	// Errors only beep: the on-screen toast is reserved for "replay saved".
	beep(false);
	ar_warn("%s%s%s", U8(title), detail.isEmpty() ? "" : ": ", U8(detail));
}

QString Controller::targetDir(const QString &name) const
{
	QString dir = QDir::fromNativeSeparators(cfg_.output_dir);
	if (cfg_.per_game_folders && !name.isEmpty())
		dir += "/" + name;
	QDir().mkpath(dir);
	return dir;
}

QString Controller::uniquePath(const QString &dir, const QString &base, const QString &ext) const
{
	QString target = dir + "/" + base + "." + ext;
	for (int i = 2; QFileInfo::exists(target); i++)
		target = dir + "/" + base + " (" + QString::number(i) + ")." + ext;
	return QDir::toNativeSeparators(target);
}

// Shared encoders: created when the first output starts, released when the last one is gone.
bool Controller::ensureEncoders()
{
	if (venc_)
		return true;
	applyAudioRouting();
	QString eid = effectiveEncoder();
	int tracks = trackCount();
	ar_log("creating shared encoders (encoder=%s rate=%s q=%d %d/%d Mbps preset=%s scale=%s audio=%dk x%d)", U8(eid),
	       U8(cfg_.rate_mode), cfg_.quality, cfg_.target_mbps, cfg_.max_mbps, U8(cfg_.nvenc_preset),
	       U8(cfg_.output_scale), cfg_.audio_bitrate, tracks);

	obs_data_t *vs = obs_data_create();
	fillVideoSettings(vs, eid, cfg_);
	venc_ = obs_video_encoder_create(U8(eid), "AutoReplay Video", vs, nullptr);
	obs_data_release(vs);

	bool ok = venc_ != nullptr;
	for (int t = 0; t < tracks; t++) {
		obs_data_t *as = obs_data_create();
		obs_data_set_int(as, "bitrate", cfg_.audio_bitrate);
		QString nm = QString("AutoReplay Audio %1").arg(t + 1);
		aenc_[t] = obs_audio_encoder_create("ffmpeg_aac", U8(nm), as, (size_t)t, nullptr);
		obs_data_release(as);
		ok = ok && aenc_[t] != nullptr;
	}
	if (!ok) {
		ar_warn("failed to create encoders (venc=%p)", (void *)venc_);
		releaseEncodersIfIdle();
		for (int t = 0; t < 3; t++)
			if (aenc_[t]) {
				obs_encoder_release(aenc_[t]);
				aenc_[t] = nullptr;
			}
		if (venc_) {
			obs_encoder_release(venc_);
			venc_ = nullptr;
		}
		return false;
	}
	obs_encoder_set_video(venc_, obs_get_video());
	for (int t = 0; t < tracks; t++)
		obs_encoder_set_audio(aenc_[t], obs_get_audio());

	if (cfg_.output_scale != "canvas") {
		obs_video_info ovi;
		int th = cfg_.output_scale.toInt();
		if (obs_get_video_info(&ovi) && th > 0 && (int)ovi.output_height > th) {
			int w = (int)std::lround((double)ovi.output_width * th / ovi.output_height);
			w &= ~1;
			th &= ~1;
			obs_encoder_set_scaled_size(venc_, (uint32_t)w, (uint32_t)th);
			obs_encoder_set_gpu_scale_type(venc_, OBS_SCALE_BICUBIC);
			ar_log("output scaled %ux%u -> %dx%d", ovi.output_width, ovi.output_height, w, th);
		}
	}
	active_encoder_ = eid;
	return true;
}

void Controller::releaseEncodersIfIdle()
{
	for (int i = 0; i < S_COUNT; i++)
		if (slots_[i].out)
			return;
	for (int t = 0; t < 3; t++)
		if (aenc_[t]) {
			obs_encoder_release(aenc_[t]);
			aenc_[t] = nullptr;
		}
	if (venc_) {
		obs_encoder_release(venc_);
		venc_ = nullptr;
		ar_log("shared encoders released");
	}
}

bool Controller::createAndStart(int i, const QString &why)
{
	OutSlot &sl = slots_[i];
	static const char *LABEL[] = {"instant replay", "quick clip", "recording"};
	const char *outId;
	const char *outName;
	obs_data_t *os = obs_data_create();
	if (i == S_REC) {
		outId = outputRegistered("mp4_output") ? "mp4_output" : "ffmpeg_muxer";
		outName = "AutoReplay Recording";
		obs_data_set_string(os, "path", U8(sl.path));
	} else {
		QString dir = QDir::fromNativeSeparators(cfg_.output_dir);
		QDir().mkpath(dir);
		outId = "replay_buffer";
		outName = i == S_MAIN ? "AutoReplay Output" : "AutoReplay Quick Clip";
		obs_data_set_int(os, "max_time_sec", i == S_MAIN ? cfg_.replay_seconds : cfg_.quick_seconds);
		obs_data_set_int(os, "max_size_mb", cfg_.replay_max_mb);
		obs_data_set_string(os, "directory", U8(dir));
		obs_data_set_string(os, "format",
				    i == S_MAIN ? "Replay %CCYY-%MM-%DD %hh-%mm-%ss" : "Clip %CCYY-%MM-%DD %hh-%mm-%ss");
		obs_data_set_string(os, "extension", "mp4");
		obs_data_set_bool(os, "allow_spaces", true);
	}
	ar_log("starting %s: %s (output=%s)", LABEL[i], U8(why), outId);
	sl.out = obs_output_create(outId, outName, os, nullptr);
	obs_data_release(os);
	if (!sl.out) {
		ar_warn("failed to create output %s", outId);
		destroySlot(i);
		return false;
	}
	obs_output_set_video_encoder(sl.out, venc_);
	for (int t = 0; t < trackCount(); t++)
		obs_output_set_audio_encoder(sl.out, aenc_[t], (size_t)t);

	sl.gen++;
	sl.sig.reset(new SigCtx{sl.gen, i, sl.out});
	signal_handler_t *sh = obs_output_get_signal_handler(sl.out);
	signal_handler_connect(sh, "start", &Controller::outStartCb, sl.sig.get());
	signal_handler_connect(sh, "stop", &Controller::outStopCb, sl.sig.get());
	if (i != S_REC)
		signal_handler_connect(sh, "saved", &Controller::outSavedCb, sl.sig.get());

	// Set before starting: the "start" signal may be delivered synchronously on this thread.
	sl.st = State::Starting;
	ar_log("%s state: Stopped -> Starting", LABEL[i]);
	if (!obs_output_start(sl.out)) {
		const char *e = obs_output_get_last_error(sl.out);
		ar_warn("obs_output_start failed (%s): %s", LABEL[i], e ? e : "(no error)");
		QString err = QString::fromUtf8(e ? e : "");
		destroySlot(i);
		fail(i == S_REC ? "Recording failed to start" : "Instant replay failed to start", err);
		return false;
	}
	return true;
}

void Controller::destroySlot(int i)
{
	OutSlot &sl = slots_[i];
	sl.gen++; // any queued/in-flight event from the old output is now stale
	if (sl.out) {
		signal_handler_t *sh = obs_output_get_signal_handler(sl.out);
		if (sh && sl.sig) {
			signal_handler_disconnect(sh, "start", &Controller::outStartCb, sl.sig.get());
			signal_handler_disconnect(sh, "stop", &Controller::outStopCb, sl.sig.get());
			if (i != S_REC)
				signal_handler_disconnect(sh, "saved", &Controller::outSavedCb, sl.sig.get());
		}
		obs_output_release(sl.out);
		sl.out = nullptr;
	}
	sl.sig.reset();
	sl.st = State::Stopped;
	releaseEncodersIfIdle();
}

void Controller::startReplay(const QString &why)
{
	if (shut_)
		return;
	if (replayBusy()) {
		if (!outputOn())
			ar_log("start request ignored (%s): replay output is stopping", U8(why));
		return;
	}
	if (!ensureEncoders()) {
		fail("Instant replay failed to start", "Could not create encoders");
		return;
	}
	if (!createAndStart(S_MAIN, why)) {
		notifyStatus();
		return;
	}
	if (cfg_.quick_enabled)
		createAndStart(S_QUICK, why);
	notifyStatus();
}

void Controller::stopSlot(int i, const QString &why)
{
	OutSlot &sl = slots_[i];
	if (!sl.out || !slotOn(i))
		return;
	static const char *LABEL[] = {"instant replay", "quick clip", "recording"};
	ar_log("stopping %s: %s", LABEL[i], U8(why));
	sl.st = State::Stopping;
	obs_output_stop(sl.out);
	wd_[i].start(i == S_REC ? 30000 : 10000);
	notifyStatus();
}

void Controller::stopReplay(const QString &why)
{
	stopSlot(S_MAIN, why);
	stopSlot(S_QUICK, why);
}

void Controller::requestRestart(const QString &why)
{
	if (!replayBusy())
		return;
	restart_after_stop_ = true;
	stopReplay(why);
}

void Controller::startRecording()
{
	if (shut_ || recordingBusy())
		return;
	if (after_stop_) {
		fail("Recording not started", "A canvas change is pending");
		return;
	}
	QString name = currentGameName();
	bool mp4 = outputRegistered("mp4_output");
	if (!mp4)
		ar_warn("mp4_output not registered, falling back to ffmpeg_muxer (.mkv)");
	QString dir = targetDir(name);
	slots_[S_REC].path = uniquePath(
		dir, name + " " + QDateTime::currentDateTime().toString("yyyy.MM.dd - HH.mm.ss") + " (recording)",
		mp4 ? "mp4" : "mkv");
	if (!ensureEncoders()) {
		fail("Recording failed to start", "Could not create encoders");
		return;
	}
	slots_[S_REC].name = name;
	createAndStart(S_REC, "manual: " + slots_[S_REC].path);
	notifyStatus();
}

void Controller::onOutputStarted(int i, int gen)
{
	OutSlot &sl = slots_[i];
	if (shut_ || gen != sl.gen || sl.st != State::Starting)
		return;
	sl.st = State::Active;
	sl.started = time(nullptr);
	ar_log("output %d: Starting -> Active", i);
	notifyStatus();
}

void Controller::onOutputStopped(int i, int gen, int code, const QString &err)
{
	OutSlot &sl = slots_[i];
	if (shut_ || gen != sl.gen)
		return;
	wd_[i].stop();
	State prev = sl.st;
	ar_log("output %d stopped (code=%d err=\"%s\", was %s)", i, code, U8(err), stateName((int)prev));
	if (i == S_MAIN)
		logPerf("replay stopped");
	time_t started = sl.started;
	sl.started = 0;
	destroySlot(i);
	ar_log("output %d state: %s -> Stopped", i, stateName((int)prev));
	if (i == S_REC) {
		if (code != 0) {
			ar_warn("recording stopped with error");
			fail("Recording error", err);
		} else {
			last_rec_ = slots_[S_REC].path;
			ar_log("recording saved: %s (%ds)", U8(last_rec_), started ? (int)(time(nullptr) - started) : 0);
		}
	} else if (code != 0 && prev != State::Stopping) {
		ar_warn("replay output stopped with error");
		fail("Instant replay stopped", err);
	}
	afterSlotStopped();
}

void Controller::afterSlotStopped()
{
	if (!recordingBusy() && pending_enc_) {
		pending_enc_ = false;
		if (replayBusy()) {
			ar_log("recording stopped: applying pending encoder changes");
			requestRestart("pending encoder changes");
		}
	}
	if (!replayBusy()) {
		if (!anyOut() && after_stop_) {
			auto f = std::move(after_stop_);
			after_stop_ = nullptr;
			f();
		}
		if (restart_after_stop_) {
			restart_after_stop_ = false;
			startReplay("restart after settings change");
		}
	}
	notifyStatus();
}

void Controller::toggleBuffer(const char *why)
{
	if (outputOn()) {
		cancelGrace("manual stop");
		stopReplay(QString("manual toggle (%1)").arg(why));
	} else if (!replayBusy()) {
		startReplay(QString("manual toggle (%1)").arg(why));
	} else {
		ar_log("toggle ignored (%s): output is stopping", why);
	}
}

static bool callSave(obs_output_t *out)
{
	proc_handler_t *ph = obs_output_get_proc_handler(out);
	calldata_t cd = {};
	bool ok = ph && proc_handler_call(ph, "save", &cd);
	calldata_free(&cd);
	return ok;
}

void Controller::saveReplay(const char *why)
{
	if (slots_[S_MAIN].st == State::Active && slots_[S_MAIN].out) {
		bool ok = callSave(slots_[S_MAIN].out);
		ar_log("%s: save replay%s", why, ok ? "" : " (proc call failed)");
		if (!ok)
			fail("Could not save replay");
	} else {
		ar_warn("%s: save replay ignored, instant replay is not active", why);
		fail("Instant replay is not active");
	}
}

void Controller::saveQuick(const char *why)
{
	if (slots_[S_QUICK].st == State::Active && slots_[S_QUICK].out) {
		bool ok = callSave(slots_[S_QUICK].out);
		ar_log("%s: save quick clip%s", why, ok ? "" : " (proc call failed)");
		if (!ok)
			fail("Could not save quick clip");
	} else {
		ar_warn("%s: quick clip ignored, quick clip buffer is not active", why);
		fail("Quick clip is not active");
	}
}

void Controller::toggleRecording()
{
	if (recordingOn()) {
		ar_log("hotkey: stop recording");
		stopSlot(S_REC, "manual toggle");
	} else if (!recordingBusy()) {
		ar_log("hotkey: start recording");
		startRecording();
	} else {
		ar_log("recording toggle ignored: output is busy");
	}
}

void Controller::takeScreenshot()
{
	screenshot_pending_ = true;
	screenshot_req_ms_ = QDateTime::currentMSecsSinceEpoch();
	obs_frontend_take_screenshot();
}

void Controller::onScreenshotTaken()
{
	if (!screenshot_pending_)
		return;
	screenshot_pending_ = false;
	if (QDateTime::currentMSecsSinceEpoch() - screenshot_req_ms_ > 10000)
		return;
	char *p = obs_frontend_get_last_screenshot();
	QString path = p ? QDir::toNativeSeparators(QString::fromUtf8(p)) : QString();
	bfree(p);
	if (path.isEmpty()) {
		fail("Screenshot failed");
		return;
	}
	QString name = currentGameName();
	QString final = moveToLibrary(path, name, QString(), true);
	if (cfg_.save_sound)
		beep(true);
	ar_log("screenshot saved: %s", U8(final));
}

QString Controller::clipName(int seconds) const
{
	if (gameActive())
		return friendlyName(hooked_.title, hooked_.exe);
	if (!last_game_.isEmpty() && (time(nullptr) - last_game_time_) < seconds)
		return last_game_;
	return "Desktop";
}

// Moves/renames a freshly written file into the library. Returns the final path.
QString Controller::moveToLibrary(const QString &path, const QString &name, const QString &suffix, bool always)
{
	if (!always && !cfg_.rename_clips && !cfg_.per_game_folders) {
		ar_log("saved: %s", U8(path));
		return path;
	}
	QFileInfo fi(path);
	QString ext = fi.suffix().isEmpty() ? QString("mp4") : fi.suffix();
	QString dir = targetDir(name);
	QString base = (always || cfg_.rename_clips)
			       ? name + " " + QDateTime::currentDateTime().toString("yyyy.MM.dd - HH.mm.ss") + suffix
			       : fi.completeBaseName();
	QString plain = QDir::toNativeSeparators(dir + "/" + base + "." + ext);
	if (plain.compare(path, Qt::CaseInsensitive) == 0) {
		ar_log("saved: %s", U8(path));
		return path;
	}
	QString target = uniquePath(dir, base, ext);
	if (MoveFileExW((LPCWSTR)path.utf16(), (LPCWSTR)target.utf16(), MOVEFILE_COPY_ALLOWED)) {
		ar_log("saved and renamed: %s", U8(target));
		return target;
	}
	ar_warn("rename failed (error %lu), file left at %s", GetLastError(), U8(path));
	return path;
}

void Controller::onReplaySaved(int slot, const QString &rawPath)
{
	if (shut_)
		return;
	if (rawPath.isEmpty()) {
		ar_warn("replay saved but no path reported");
		fail("Save failed", "No file reported");
		return;
	}
	QString path = QDir::toNativeSeparators(rawPath);
	if (cfg_.save_sound)
		beep(true);
	int secs = slot == S_MAIN ? cfg_.replay_seconds : cfg_.quick_seconds;
	QString name = clipName(secs);
	last_clip_ = moveToLibrary(path, name, slot == S_QUICK ? " (clip)" : QString(), false);
	int started = slots_[slot].started ? (int)(time(nullptr) - slots_[slot].started) : secs;
	int len = qMax(0, qMin(secs, started));
	QString lens = QString("%1:%2").arg(len / 60).arg(len % 60, 2, 10, QChar('0'));
	Overlay::notify(Overlay::Kind::Success, slot == S_MAIN ? "Instant replay saved" : "Quick clip saved",
			name + " · " + lens);
	notifyStatus();
}

// ------------------------------------------------------------------ audio routing / game capture

void Controller::applyGameCaptureSettings()
{
	if (!game_src_)
		return;
	bool wantAudio = cfg_.separate_audio_tracks;
	obs_data_t *s = obs_source_get_settings(game_src_);
	bool ca = obs_data_get_bool(s, "capture_audio"), lf = obs_data_get_bool(s, "limit_framerate");
	obs_data_release(s);
	if (ca != wantAudio || !lf) {
		obs_data_t *u = obs_data_create();
		obs_data_set_bool(u, "capture_audio", wantAudio);
		obs_data_set_bool(u, "limit_framerate", true);
		obs_source_update(game_src_, u);
		obs_data_release(u);
		ar_log("game capture: capture_audio=%d limit_framerate=1", (int)wantAudio);
	}
	obs_source_set_audio_mixers(game_src_, wantAudio ? 0x2 : 0x1); // track 2 = game audio only
	obs_source_set_monitoring_enabled(game_src_, false);
}

void Controller::applyAudioRouting()
{
	applyGameCaptureSettings();
	for (uint32_t ch = 1; ch <= 6; ch++) {
		obs_source_t *src = obs_get_output_source(ch);
		if (!src)
			continue;
		if (obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO) {
			uint32_t bits;
			if (ch <= 2) // desktop audio: full mix only
				bits = 0x1;
			else if (!cfg_.record_mic)
				bits = 0;
			else
				bits = cfg_.separate_audio_tracks ? 0x5 : 0x1; // mic: mix (+ track 3 when separate)
			uint32_t cur = obs_source_get_audio_mixers(src);
			uint32_t nw = (cur & ~0x7u) | bits;
			if (nw != cur) {
				obs_source_set_audio_mixers(src, nw);
				ar_log("audio channel %u mixers 0x%x -> 0x%x", ch, cur, nw);
			}
		}
		obs_source_release(src);
	}
}

void Controller::applySystemSettings()
{
	DWORD cls = NORMAL_PRIORITY_CLASS;
	if (cfg_.process_priority == "above_normal")
		cls = ABOVE_NORMAL_PRIORITY_CLASS;
	else if (cfg_.process_priority == "high")
		cls = HIGH_PRIORITY_CLASS;
	if (!SetPriorityClass(GetCurrentProcess(), cls))
		ar_warn("SetPriorityClass failed (%lu)", GetLastError());
	if (overlay_ready_) {
		Overlay::setEnabled(cfg_.overlay_enabled);
		Overlay::setCorner((Overlay::Corner)qBound(0, cfg_.overlay_corner, 3));
	}
}

// ------------------------------------------------------------------ performance stats

static QString fmtFrames(double bad, double total)
{
	return QString("%1 frames (%2 %)").arg((qulonglong)bad).arg(total > 0 ? bad * 100.0 / total : 0.0, 0, 'f', 2);
}

QStringList Controller::perfLines() const
{
	QStringList r;
	r << "Rendering lag: " + fmtFrames(obs_get_lagged_frames(), obs_get_total_frames());
	video_t *v = obs_get_video();
	r << "Encoding lag: " + (v ? fmtFrames(video_output_get_skipped_frames(v), video_output_get_total_frames(v))
				  : QString("n/a"));
	obs_output_t *o = slots_[S_MAIN].out;
	r << "Replay dropped: " + (o ? fmtFrames(obs_output_get_frames_dropped(o), obs_output_get_total_frames(o))
				    : QString("n/a"));
	return r;
}

void Controller::logPerf(const char *when) const
{
	QStringList l = perfLines();
	ar_log("performance (%s): %s | %s | %s", when, U8(l[0]), U8(l[1]), U8(l[2]));
}

// ------------------------------------------------------------------ scene

void Controller::fitAll()
{
	fitToCanvas(desk_item_);
	fitToCanvas(game_item_);
}

QList<QPair<QString, QString>> Controller::monitorChoices() const
{
	QList<QPair<QString, QString>> r;
	if (!desk_src_)
		return r;
	obs_properties_t *props = obs_source_properties(desk_src_);
	obs_property_t *p = props ? obs_properties_get(props, "monitor_id") : nullptr;
	if (p) {
		for (size_t i = 0; i < obs_property_list_item_count(p); i++) {
			const char *name = obs_property_list_item_name(p, i);
			const char *val = obs_property_list_item_string(p, i);
			if (val && *val && strcmp(val, "DUMMY") != 0)
				r.push_back(QPair<QString, QString>(QString::fromUtf8(val), QString::fromUtf8(name ? name : val)));
		}
	}
	if (props)
		obs_properties_destroy(props);
	return r;
}

QString Controller::currentMonitorId() const
{
	if (!desk_src_)
		return cfg_.monitor_id;
	obs_data_t *s = obs_source_get_settings(desk_src_);
	QString v = QString::fromUtf8(obs_data_get_string(s, "monitor_id"));
	obs_data_release(s);
	return v;
}

void Controller::ensureMonitor()
{
	if (!desk_src_)
		return;
	auto choices = monitorChoices();
	QString current = currentMonitorId();
	auto valid = [&](const QString &id) {
		for (auto &c : choices)
			if (c.first == id)
				return true;
		return false;
	};
	QString pick;
	if (!cfg_.monitor_id.isEmpty() && valid(cfg_.monitor_id)) {
		pick = cfg_.monitor_id;
	} else if (valid(current)) {
		return;
	} else {
		for (auto &c : choices)
			if (c.second.contains("Primary")) {
				pick = c.first;
				break;
			}
		if (pick.isEmpty() && !choices.isEmpty())
			pick = choices.first().first;
	}
	if (pick.isEmpty() || pick == current)
		return;
	obs_data_t *s = obs_source_get_settings(desk_src_);
	obs_data_set_string(s, "monitor_id", U8(pick));
	obs_source_update(desk_src_, s);
	obs_data_release(s);
	ar_log("desktop capture monitor set to %s", U8(pick));
}

bool Controller::setupScene()
{
	obs_source_t *scene_src = obs_get_source_by_name(SCENE_NAME);
	obs_scene_t *scene = nullptr;
	bool created = false;
	if (scene_src) {
		scene = obs_scene_from_source(scene_src);
	} else {
		scene = obs_scene_create(SCENE_NAME);
		created = true;
		ar_log("created scene %s", SCENE_NAME);
	}
	if (!scene) {
		ar_warn("could not get scene");
		if (scene_src)
			obs_source_release(scene_src);
		return false;
	}

	desk_src_ = ensureSource("monitor_capture", DESK_NAME,
				 [](obs_data_t *s) { obs_data_set_bool(s, "capture_cursor", true); });
	game_src_ = ensureSource("game_capture", GAME_NAME, [](obs_data_t *s) {
		obs_data_set_string(s, "capture_mode", "any_fullscreen");
		obs_data_set_bool(s, "capture_cursor", true);
		obs_data_set_bool(s, "allow_transparency", false);
		obs_data_set_bool(s, "anti_cheat_hook", true);
		obs_data_set_bool(s, "capture_audio", true);
		obs_data_set_bool(s, "limit_framerate", true);
	});

	ensureMonitor();

	if (desk_src_ && game_src_) {
		obs_sceneitem_t *di = ensureInScene(scene, desk_src_, DESK_NAME);
		obs_sceneitem_t *gi = ensureInScene(scene, game_src_, GAME_NAME);
		if (di) {
			obs_sceneitem_addref(di);
			desk_item_ = di;
			obs_sceneitem_set_order(di, OBS_ORDER_MOVE_BOTTOM);
		}
		if (gi) {
			obs_sceneitem_addref(gi);
			game_item_ = gi;
			obs_sceneitem_set_order(gi, OBS_ORDER_MOVE_TOP);
			obs_sceneitem_set_visible(gi, true); // must stay visible so it keeps hooking
		}
		fitAll();
	}

	if (cfg_.switch_scene) {
		obs_source_t *cur = obs_frontend_get_current_scene();
		obs_source_t *ss = obs_scene_get_source(scene);
		if (ss && cur != ss) {
			obs_frontend_set_current_scene(ss);
			ar_log("set current program scene to %s", SCENE_NAME);
		}
		if (cur)
			obs_source_release(cur);
	}

	if (created)
		obs_scene_release(scene);
	if (scene_src)
		obs_source_release(scene_src);
	return game_src_ && desk_src_ && desk_item_;
}

void Controller::teardownScene()
{
	cancelGrace("scene teardown");
	if (game_sh_) {
		signal_handler_disconnect(game_sh_, "hooked", &Controller::hookedCb, this);
		signal_handler_disconnect(game_sh_, "unhooked", &Controller::unhookedCb, this);
		game_sh_ = nullptr;
	}
	hooked_ = Hooked();
	if (desk_item_) {
		obs_sceneitem_release(desk_item_);
		desk_item_ = nullptr;
	}
	if (game_item_) {
		obs_sceneitem_release(game_item_);
		game_item_ = nullptr;
	}
	if (game_src_) {
		obs_source_release(game_src_);
		game_src_ = nullptr;
	}
	if (desk_src_) {
		obs_source_release(desk_src_);
		desk_src_ = nullptr;
	}
	last_vis_ = -1;
	if (setup_done_)
		ar_log("scene teardown");
	setup_done_ = false;
}

void Controller::hookedCb(void *, calldata_t *cd)
{
	const char *e = calldata_string(cd, "executable");
	const char *t = calldata_string(cd, "title");
	const char *c = calldata_string(cd, "class");
	QString exe = QString::fromUtf8(e ? e : ""), title = QString::fromUtf8(t ? t : ""),
		cls = QString::fromUtf8(c ? c : "");
	post_ui([exe, title, cls] {
		Controller &ctl = Controller::get();
		if (ctl.game_sh_)
			ctl.setHooked(true, exe, title, cls);
	});
}

void Controller::unhookedCb(void *, calldata_t *)
{
	post_ui([] {
		Controller &ctl = Controller::get();
		if (ctl.game_sh_)
			ctl.setHooked(false, "", "", "");
	});
}

void Controller::setup()
{
	teardownScene();
	if (!setupScene()) {
		ar_warn("scene setup incomplete");
		return;
	}
	game_sh_ = obs_source_get_signal_handler(game_src_);
	if (game_sh_) {
		signal_handler_connect(game_sh_, "hooked", &Controller::hookedCb, this);
		signal_handler_connect(game_sh_, "unhooked", &Controller::unhookedCb, this);
		ar_log("connected to game_capture signals");
	} else {
		ar_warn("no signal handler on %s", GAME_NAME);
	}
	applyAudioRouting();
	queryHooked();
	applyVisibility("setup");
	setup_done_ = true;
	applyTrigger("setup", false);
	notifyStatus();
}

// ------------------------------------------------------------------ settings

void Controller::applyConfig(const Config &c)
{
	Config old = cfg_;
	cfg_ = c;
	ar_log("settings changed: trigger=%s mode=%s encoder=%s rate=%s q=%d", U8(c.start_trigger), U8(c.capture_mode),
	       U8(c.encoder), U8(c.rate_mode), c.quality);
	persist();
	applySystemSettings();
	if (desk_src_ && !c.monitor_id.isEmpty() && c.monitor_id != old.monitor_id)
		ensureMonitor();
	if (setup_done_) {
		bool encDiff = old.encoderParamsDiffer(c);
		bool outDiff = old.outputParamsDiffer(c);
		if (!recordingBusy())
			pending_enc_ = false;
		if (recordingBusy() && encDiff) {
			// Everything stays as-is until the recording stops.
			pending_enc_ = true;
			ar_log("encoder changes pending: apply when the recording stops");
		} else if (outDiff && replayBusy()) {
			requestRestart("settings changed");
		}
		if (!anyOut())
			applyAudioRouting();
		bool trig = old.start_trigger != c.start_trigger || old.capture_mode != c.capture_mode ||
			    old.stop_on_game_exit != c.stop_on_game_exit || old.excluded != c.excluded;
		onGameStateChanged("settings changed"); // refreshes visibility, hooks/exclusion effects
		if (trig)
			applyTrigger("settings changed", true);
	}
	notifyStatus();
}

QString Controller::stateText() const
{
	switch (state()) {
	case State::Active:
		return cfg_.quick_enabled && slots_[S_QUICK].st == State::Active ? "ON (replay buffer + quick clip active)"
										  : "ON (replay buffer active)";
	case State::Starting:
		return "Starting...";
	case State::Stopping:
		return "Stopping...";
	case State::RestartPending:
		return "Restarting...";
	default:
		return "OFF";
	}
}

QString Controller::recordingText() const
{
	const OutSlot &r = slots_[S_REC];
	switch (r.st) {
	case State::Starting:
		return "Starting...";
	case State::Stopping:
		return "Finalizing file...";
	case State::Active: {
		int s = r.started ? (int)(time(nullptr) - r.started) : 0;
		return QString("Recording %1:%2:%3")
			.arg(s / 3600)
			.arg((s / 60) % 60, 2, 10, QChar('0'))
			.arg(s % 60, 2, 10, QChar('0'));
	}
	default:
		return "Not recording";
	}
}

QString Controller::pendingNotice() const
{
	if (pending_enc_ && recordingBusy())
		return "Pending: encoder/audio changes apply when the recording stops";
	return QString();
}

QString Controller::currentGameName() const
{
	return gameActive() ? friendlyName(hooked_.title, hooked_.exe) : QString("Desktop");
}

QString Controller::setCanvasToMonitor(int fps)
{
	if (obs_frontend_streaming_active() || obs_frontend_recording_active() || obs_frontend_virtualcam_active() ||
	    obs_frontend_replay_buffer_active())
		return "Another output (stream, recording, virtual camera or OBS replay buffer) is active. Stop it first.";
	if (recordingBusy())
		return "An AutoReplay recording is running. Stop it first.";
	int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
	if (w <= 0 || h <= 0)
		return "Could not determine monitor resolution.";
	if (fps < 1)
		fps = 60;
	auto doit = [this, w, h, fps]() {
		if (obs_video_active()) {
			ar_warn("canvas change skipped: video still active");
			fail("Canvas change failed", "Video is still active");
			return;
		}
		config_t *pc = obs_frontend_get_profile_config();
		if (!pc) {
			ar_warn("no profile config available");
			return;
		}
		config_set_uint(pc, "Video", "BaseCX", w);
		config_set_uint(pc, "Video", "BaseCY", h);
		config_set_uint(pc, "Video", "OutputCX", w);
		config_set_uint(pc, "Video", "OutputCY", h);
		config_set_uint(pc, "Video", "FPSType", 1);
		config_set_uint(pc, "Video", "FPSInt", (uint32_t)fps);
		config_save(pc);
		obs_frontend_reset_video();
		fitAll();
		ar_log("canvas set to %dx%d @ %d fps", w, h, fps);
	};
	if (!replayBusy()) {
		doit();
	} else {
		after_stop_ = doit;
		restart_after_stop_ = true;
		stopReplay("canvas change");
		ar_log("canvas change deferred until the replay outputs have stopped");
	}
	return QString();
}

// ------------------------------------------------------------------ GUI glue

void Controller::showDialog()
{
	if (shut_)
		return;
	if (!dialog_) {
		QWidget *parent = static_cast<QWidget *>(obs_frontend_get_main_window());
		dialog_ = new SettingsDialog(parent);
	}
	dialog_->reloadFromConfig();
	dialog_->show();
	dialog_->raise();
	dialog_->activateWindow();
}

void Controller::notifyStatus()
{
	if (dialog_ && dialog_->isVisible())
		dialog_->refreshStatus();
}

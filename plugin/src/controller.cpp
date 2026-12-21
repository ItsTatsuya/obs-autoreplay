#include "controller.hpp"
#include "settings_page.hpp"
#include "sound.hpp"
#include "overlay.hpp"
#include "dock.hpp"
#include "hotkey_hook.hpp"
#include "voice.hpp"
#include "session_end.hpp"
#include "quality_map.hpp"
#include <cmath>
#include <QDateTime>
#include <QDir>
#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <QFileInfo>
#include <QMainWindow>
#include <QStatusBar>
#include <QThreadPool>
#include <util/config-file.h>
#include <util/windows/window-helpers.h>
#include <windows.h>

static void showSavedInStatusBar(const char *what, const QString &path);

// Off-UI-thread file moves; shutdown waits for it so no task runs while the module unloads.
static QThreadPool &filePool()
{
	static QThreadPool pool;
	return pool;
}

// Moves `from` to `to`; when the name is taken it tries "name (2).ext", "(3)" ... Returns the final path, or an
// empty string with the Win32 error in *err. Touches only its arguments, so it is safe on a pool thread.
static QString moveUnique(const QString &from, const QString &to, DWORD *err)
{
	const QFileInfo fi(to);
	const QString base = fi.path() + "/" + fi.completeBaseName();
	const QString ext = fi.suffix().isEmpty() ? QString() : "." + fi.suffix();
	QString target = to;
	for (int i = 2;; i++) {
		if (MoveFileExW((LPCWSTR)from.utf16(), (LPCWSTR)target.utf16(), MOVEFILE_COPY_ALLOWED))
			return target;
		*err = GetLastError();
		if ((*err != ERROR_ALREADY_EXISTS && *err != ERROR_FILE_EXISTS) || i > 50)
			return QString();
		target = QDir::toNativeSeparators(base + " (" + QString::number(i) + ")" + ext);
	}
}

// Moves a freshly written file to `targetDir/base.ext` on the file pool (creating folders and picking a unique
// suffix off the UI thread), then calls done(finalPath) on the UI thread (finalPath is `from` when the move
// failed). Never called after the plugin shut down.
static void moveAsyncToDir(const QString &from, const QString &targetDir, const QString &base, const QString &ext,
			   std::function<void(const QString &)> done)
{
	filePool().start([from, targetDir, base, ext, done] {
		QDir().mkpath(targetDir);
		const QString target = QDir::toNativeSeparators(targetDir + "/" + base + "." + ext);
		if (target.compare(from, Qt::CaseInsensitive) == 0) {
			post_ui([from, done] { done(from); });
			return;
		}
		DWORD err = 0;
		const QString final = moveUnique(from, target, &err);
		post_ui([from, final, err, done] {
			if (final.isEmpty())
				ar_warn("rename failed (error %lu), file left at %s", err, U8(from));
			done(final.isEmpty() ? from : final);
		});
	});
}

// Size the encoder outputs at: the canvas output size, or scaled down to the chosen height.
static void recordedSize(const obs_video_info &ovi, const QString &scale, int *w, int *h, bool *scaled = nullptr)
{
	*w = (int)ovi.output_width;
	*h = (int)ovi.output_height;
	if (scaled)
		*scaled = false;
	int th = scale == "canvas" ? 0 : scale.toInt();
	if (th > 0 && (int)ovi.output_height > th) {
		*w = (int)std::lround((double)ovi.output_width * th / ovi.output_height) & ~1;
		*h = th & ~1;
		if (scaled)
			*scaled = true;
	}
}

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
		obs_data_set_int(s, "cqp", QualityMap::nvencCqp(id, q)); // HEVC/AV1: the CQP with H.264's quality at q
		obs_data_set_int(s, "bitrate", kbps);
		obs_data_set_int(s, "max_bitrate", maxkbps);
		obs_data_set_string(s, "preset", U8(c.nvenc_preset)); // v2 encoders read "preset"
		obs_data_set_string(s, "preset2", U8(c.nvenc_preset)); // legacy key
		obs_data_set_string(s, "tune", "hq");
		obs_data_set_string(s, "multipass", "disabled");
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
		obs_data_set_string(s, "preset", "balanced");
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

template <typename FillFn>
obs_source_t *ensureSource(const char *id, const char *name, FillFn &&fill)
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


// ------------------------------------------------------------------ OBS Settings page injection

namespace {

// Asks whether to keep unsaved AutoReplay edits when the Settings dialog is closed.
class CloseGuard : public QObject {
public:
	CloseGuard(QWidget *dlg, SettingsPage *page) : QObject(dlg), page_(page) {}
	bool eventFilter(QObject *o, QEvent *e) override
	{
		if (e->type() == QEvent::Close && page_ && page_->dirty()) {
			auto r = QMessageBox::question(static_cast<QWidget *>(o), "AutoReplay", "Save AutoReplay changes?",
						       QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
						       QMessageBox::Yes);
			if (r == QMessageBox::Cancel) {
				e->ignore();
				return true;
			}
			if (r == QMessageBox::Yes)
				page_->applyNow();
			else
				page_->discard();
		}
		return false;
	}

private:
	QPointer<SettingsPage> page_;
};

void injectPage(QWidget *dlg)
{
	auto *list = dlg->findChild<QListWidget *>("listWidget");
	auto *stack = dlg->findChild<QStackedWidget *>("settingsPages");
	auto *bb = dlg->findChild<QDialogButtonBox *>("buttonBox");
	if (!list || !stack || !bb || list->count() != stack->count()) {
		ar_log("warning: OBS Settings layout not recognised, AutoReplay page not added");
		return;
	}
	auto *page = new SettingsPage(stack);
	QIcon icon = list->count() > 3 ? list->item(3)->icon() : QIcon();
	auto *item = new QListWidgetItem(icon, "AutoReplay");
	if (list->count() > 0) {
		item->setSizeHint(list->item(0)->sizeHint());
	}
	list->addItem(item);
	stack->addWidget(page);

	QPointer<SettingsPage> pp(page);
	Controller::get().setPage(page);
	if (QPushButton *apply = bb->button(QDialogButtonBox::Apply)) {
		QPointer<QPushButton> ap(apply);
		page->onDirty = [ap] {
			if (ap)
				ap->setEnabled(true);
		};
		QObject::connect(apply, &QAbstractButton::pressed, page, [pp] {
			if (pp && pp->dirty())
				pp->applyNow();
		});
	}
	if (QPushButton *ok = bb->button(QDialogButtonBox::Ok))
		QObject::connect(ok, &QAbstractButton::pressed, page, [pp] {
			if (pp && pp->dirty())
				pp->applyNow();
		});
	if (QPushButton *cancel = bb->button(QDialogButtonBox::Cancel))
		QObject::connect(cancel, &QAbstractButton::pressed, page, [pp] {
			if (pp)
				pp->discard();
		});
	dlg->installEventFilter(new CloseGuard(dlg, page));
	// OBS's Hotkeys page may have changed our bindings: refresh the dock tooltips on Apply / OK as well
	// (connected after OBS's own handlers, so the new bindings are already in place).
	for (auto which : {QDialogButtonBox::Apply, QDialogButtonBox::Ok})
		if (QPushButton *b = bb->button(which))
			QObject::connect(b, &QAbstractButton::clicked, page, [] { Controller::get().hotkeysMayHaveChanged(); });
	if (auto *qd = qobject_cast<QDialog *>(dlg))
		QObject::connect(qd, &QDialog::finished, qd, [] { Controller::get().hotkeysMayHaveChanged(); });

	if (Controller::get().takeOpenFlag()) {
		int row = list->count() - 1;
		list->setCurrentRow(row);
		QPointer<QListWidget> lp(list);
		QTimer::singleShot(0, list, [lp, row] {
			if (lp)
				lp->setCurrentRow(row);
		});
	}
}

} // namespace

class SettingsInjector : public QObject {
public:
	bool eventFilter(QObject *o, QEvent *e) override
	{
		if (e->type() == QEvent::Show && o->isWidgetType()) {
			auto *w = static_cast<QWidget *>(o);
			if (w->isWindow() && w->inherits("OBSBasicSettings") && !w->property("arInjected").toBool()) {
				w->setProperty("arInjected", true);
				injectPage(w);
			}
		}
		return false;
	}
};

Controller &Controller::get()
{
	static Controller *inst = new Controller(); // intentionally never destroyed
	return *inst;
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

// Called from obs_module_load: OBS restores the saved dock layout (visibility, position, floating) once,
// near the end of its startup, and only for docks that exist by then. A dock added later (e.g. on
// FINISHED_LOADING) comes up hidden on every start.
void Controller::addDock()
{
	if (dock_registered_)
		return;
	dock_ = new ReplayDock();
	dock_registered_ = obs_frontend_add_dock_by_id("obs-autoreplay-dock", obs_module_text("AutoReplay.Dock"), dock_);
	if (!dock_registered_) {
		ar_warn("could not add the AutoReplay dock");
		delete dock_;
	}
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
		applyVoiceSettings();
		SessionEnd::start(
			[] {
				Controller &c = Controller::get();
				return c.config().clean_windows_shutdown && (c.recordingOn() || obs_frontend_recording_active());
			},
			[] { Controller::get().onWindowsSessionEnd(); });
		setup();
		if (!injector_)
			injector_ = new SettingsInjector;
		qApp->installEventFilter(injector_);
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		if (loaded_)
			setup();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
		teardownScene();
		clearAuxSources();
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

// Windows is shutting down / restarting / signing out and will end OBS without a normal exit: finish the
// recordings now, and clear OBS's run marker so the next start does not offer safe mode.
void Controller::onWindowsSessionEnd()
{
	if (shut_ || !cfg_.clean_windows_shutdown)
		return;
	ar_log("Windows is shutting down: finishing recordings");
	persist();
	obs_output_t *own = recordingOn() ? slots_[S_REC].out : nullptr;
	if (own)
		obs_output_stop(own);
	obs_output_t *obsRec = obs_frontend_recording_active() ? obs_frontend_get_recording_output() : nullptr;
	if (obsRec)
		obs_frontend_recording_stop();
	// Windows lists OBS as "Finishing the recording" meanwhile; the user can still choose to shut down anyway
	const ULONGLONG deadline = GetTickCount64() + 15000;
	while (GetTickCount64() < deadline &&
	       ((own && obs_output_active(own)) || (obsRec && obs_output_active(obsRec))))
		Sleep(50);
	const bool done = !(own && obs_output_active(own)) && !(obsRec && obs_output_active(obsRec));
	if (obsRec)
		obs_output_release(obsRec);
	const int markers = SessionEnd::clearRunMarkers();
	ar_log("Windows shutdown: recordings %s; cleared %d OBS run marker(s)", done ? "finished" : "still finishing",
	       markers);
}

void Controller::shutdown()
{
	if (shut_)
		return;
	shut_ = true;
	g_shutdown = true;
	filePool().waitForDone(10000); // a screenshot still being copied across drives
	if (dock_registered_) {
		obs_frontend_remove_dock("obs-autoreplay-dock");
		dock_registered_ = false;
		dock_ = nullptr;
	}
	ar_log("shutdown");
	SessionEnd::stop();
	grace_timer_.stop();
	HotkeyHook::stop();
	for (int i = 0; i < S_COUNT; i++)
		wd_[i].stop();
	persist();
	if (injector_) {
		qApp->removeEventFilter(injector_);
		delete injector_;
		injector_ = nullptr;
	}
	teardownScene();
	clearAuxSources();
	VoiceTrigger::stop(true);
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
				post_ui([idx] { Controller::get().onHotkey(idx, "hotkey (obs)"); });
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
	for (bool &v : hk_text_valid_)
		v = false;
	if (saved_hotkeys_) { // only read above
		obs_data_release(saved_hotkeys_);
		saved_hotkeys_ = nullptr;
	}
	syncHotkeyHook();
	HotkeyHook::start([](int idx) { post_ui([idx] { Controller::get().onHotkey(idx, "hotkey (ll)"); }); });
	ar_log("hotkeys registered (+ low-latency hook active)");
}

void Controller::setHotkeysSuspended(bool s)
{
	if (s)
		hk_suspend_depth_++;
	else if (hk_suspend_depth_ > 0)
		hk_suspend_depth_--;
}

void Controller::syncHotkeyHook()
{
	HotkeyHook::Binding b[HotkeyHook::kMaxBindings];
	for (int i = 0; i < HotkeyHook::kMaxBindings; i++) {
		const HotkeyCombo c = hotkeyCombo(i);
		if (c.isEmpty())
			continue;
		const obs_key_t k = obs_key_from_name(U8(c.key));
		const int vk = k != OBS_KEY_NONE ? obs_key_to_virtual_key(k) : 0;
		if (vk > 0 && vk < 256) {
			b[i].vk = (uint32_t)vk;
			b[i].ctrl = c.ctrl;
			b[i].alt = c.alt;
			b[i].shift = c.shift;
			b[i].win = c.win;
		}
	}
	HotkeyHook::setBindings(b);
}

void Controller::onHotkey(int idx, const char *why)
{
	if (shut_ || idx < 0 || idx >= 5)
		return;
	if (hk_suspend_depth_ > 0) {
		ar_log("%s: %s ignored (capturing hotkey in Settings)", why, HOTKEYS[idx].id);
		return;
	}
	const qint64 now = (qint64)GetTickCount64(); // monotonic: a wall-clock jump must not swallow a press
	if (hk_last_ms_[idx] && now - hk_last_ms_[idx] < 250)
		return; // dedupe between OBS's polling hotkey thread and the low-latency LL keyboard hook
	hk_last_ms_[idx] = now;
	switch (idx) {
	case 0:
		saveReplay(why);
		break;
	case 1:
		toggleBuffer(why);
		break;
	case 2:
		toggleRecording();
		break;
	case 3:
		saveQuick(why);
		break;
	default:
		takeScreenshot();
		break;
	}
}

void Controller::applyVoiceSettings()
{
	VoiceTrigger::Options opts;
	opts.enabled = cfg_.voice_enabled;
	opts.phrases = cfg_.voice_phrases;
	// real "obs clip that" attempts score about 0.55-0.8 (TTS ~0.9); talk that only resembles it is mostly
	// rejected by the engine itself
	opts.min_confidence = cfg_.voice_sensitivity == "low"    ? 0.40f
			      : cfg_.voice_sensitivity == "high" ? 0.65f
								 : 0.50f;
	opts.mic_id = cfg_.voice_mic;
	opts.cooldown_sec = qBound(1, cfg_.voice_cooldown_sec, 30);
	if (!loaded_ || shut_)
		return;
	if (!opts.enabled) { // stays off without creating a thread
		VoiceTrigger::stop();
		return;
	}
	VoiceTrigger::start(
		opts,
		[](const QString &phrase, float conf) {
			post_ui([phrase, conf] {
				ar_log("voice trigger matched \"%s\" (conf=%.2f)", U8(phrase), conf);
				Controller::get().saveReplay("voice");
			});
		},
		[](const QString &status) {
			post_ui([status] {
				ar_log("voice trigger status: %s", U8(status));
				Controller::get().notifyStatus();
			});
		},
		[](const QString &phrase, float conf, const QString &why) {
			post_ui([phrase, conf, why] {
				ar_log("voice trigger heard \"%s\" (conf=%.2f) but did not save: %s", U8(phrase), conf, U8(why));
			});
		});
}

QString Controller::voiceStatus() const
{
	return VoiceTrigger::statusText();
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

HotkeyCombo Controller::hotkeyCombo(int idx) const
{
	HotkeyCombo c;
	if (idx < 0 || idx >= 5 || hk_ids_[idx] == OBS_INVALID_HOTKEY_ID)
		return c;
	obs_data_array_t *arr = obs_hotkey_save(hk_ids_[idx]);
	if (!arr)
		return c;
	for (size_t i = 0; i < obs_data_array_count(arr) && c.isEmpty(); i++) {
		obs_data_t *it = obs_data_array_item(arr, i);
		const char *key = obs_data_get_string(it, "key");
		if (key && *key && obs_key_from_name(key) != OBS_KEY_NONE) {
			c.key = QString::fromUtf8(key);
			c.ctrl = obs_data_get_bool(it, "control");
			c.alt = obs_data_get_bool(it, "alt");
			c.shift = obs_data_get_bool(it, "shift");
			c.win = obs_data_get_bool(it, "command");
		}
		obs_data_release(it);
	}
	obs_data_array_release(arr);
	return c;
}

void Controller::setHotkeyCombo(int idx, const HotkeyCombo &c)
{
	if (idx < 0 || idx >= 5 || hk_ids_[idx] == OBS_INVALID_HOTKEY_ID)
		return;
	obs_data_array_t *arr = obs_data_array_create();
	if (!c.isEmpty()) {
		obs_data_t *it = obs_data_create();
		obs_data_set_string(it, "key", U8(c.key));
		obs_data_set_bool(it, "control", c.ctrl);
		obs_data_set_bool(it, "alt", c.alt);
		obs_data_set_bool(it, "shift", c.shift);
		obs_data_set_bool(it, "command", c.win);
		obs_data_array_push_back(arr, it);
		obs_data_release(it);
	}
	obs_hotkey_load(hk_ids_[idx], arr); // replaces the existing bindings
	obs_data_array_release(arr);
	hk_text_valid_[idx] = false;
	syncHotkeyHook();
	ar_log("hotkey %s set to %s", HOTKEYS[idx].id, c.isEmpty() ? "(none)" : U8(comboText(c)));
}

void Controller::hotkeysMayHaveChanged()
{
	for (bool &v : hk_text_valid_)
		v = false;
	syncHotkeyHook();
	notifyStatus();
}

QString Controller::hotkeyText(int idx) const
{
	if (idx < 0 || idx >= 5)
		return QString();
	if (!hk_text_valid_[idx]) {
		hk_text_[idx] = comboText(hotkeyCombo(idx));
		hk_text_valid_[idx] = true;
	}
	return hk_text_[idx];
}

QString Controller::comboText(const HotkeyCombo &c)
{
	if (c.isEmpty())
		return QString();
	QStringList parts;
	if (c.ctrl)
		parts << "Ctrl";
	if (c.alt)
		parts << "Alt";
	if (c.shift)
		parts << "Shift";
	if (c.win)
		parts << "Win";
	obs_key_t k = obs_key_from_name(U8(c.key));
	struct dstr s;
	dstr_init(&s);
	obs_key_to_str(k, &s);
	parts << QString::fromUtf8(s.array && *s.array ? s.array : "?");
	dstr_free(&s);
	return parts.join("+");
}

HotkeyCombo Controller::comboFromVirtualKey(int vk, bool ctrl, bool alt, bool shift, bool win)
{
	HotkeyCombo c;
	obs_key_t k = obs_key_from_virtual_key(vk);
	if (k == OBS_KEY_NONE)
		return c;
	const char *name = obs_key_to_name(k);
	if (!name || !*name)
		return c;
	c.key = QString::fromUtf8(name);
	c.ctrl = ctrl;
	c.alt = alt;
	c.shift = shift;
	c.win = win;
	return c;
}

// ------------------------------------------------------------------ game / trigger logic

bool Controller::isExcludedLower(const QString &exeLower) const
{
	return !exeLower.isEmpty() && excludedSet().contains(exeLower);
}

bool Controller::isExcluded(const QString &exe) const
{
	return !exe.isEmpty() && excludedSet().contains(exe.toLower());
}

const QSet<QString> &Controller::excludedSet() const
{
	if (excluded_for_ != cfg_.excluded) { // both start empty, matching the empty set
		excluded_set_.clear();
		for (const QString &s : cfg_.excludedList())
			excluded_set_.insert(s);
		excluded_for_ = cfg_.excluded;
	}
	return excluded_set_;
}

QString Controller::effectiveTrigger() const
{
	if (!cfg_.ownScenes() && cfg_.capture_mode == "game_only" && cfg_.start_trigger != "manual")
		return "game_launch";
	return cfg_.start_trigger;
}

QString Controller::friendlyName(const QString &title, const QString &exe)
{
	return Naming::gameName(title, exe);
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
			startReplay("game launch: " + hooked_.friendly);
	} else if (t == "game_launch" && cfg_.stop_on_game_exit && outputOn()) {
		scheduleGrace();
	}
	notifyStatus();
}

void Controller::onSourceHook(obs_source_t *src, bool on, const QString &exe, const QString &title,
			      const QString &cls)
{
	int i = 0;
	while (i < watched_.size() && watched_[i].key != src)
		i++;
	if (shut_ || i == watched_.size())
		return; // no longer followed
	Watched &w = watched_[i];
	w.h.on = on;
	w.h.exe = exe;
	w.h.exe_lower = exe.toLower();
	w.h.title = title;
	w.h.friendly = on ? friendlyName(title, exe) : QString();
	if (on) {
		w.seq = ++hook_seq_;
		ar_log("game_capture \"%s\" HOOKED exe=%s title=\"%s\" class=%s excluded=%s", U8(w.name), U8(exe),
		       U8(title), U8(cls), isExcludedLower(w.h.exe_lower) ? "true" : "false");
	} else {
		ar_log("game_capture \"%s\" UNHOOKED", U8(w.name));
	}
	updateHooked(on ? "hooked" : "unhooked");
}

// Picks the game that counts from the followed sources: the most recently hooked one that is not excluded,
// or an excluded app when nothing else is hooked.
void Controller::updateHooked(const QString &reason)
{
	const Watched *best = nullptr;
	for (const Watched &w : watched_) {
		if (!w.h.on)
			continue;
		bool ex = isExcludedLower(w.h.exe_lower), bestEx = best && isExcludedLower(best->h.exe_lower);
		if (!best || (bestEx && !ex) || (ex == bestEx && w.seq > best->seq))
			best = &w;
	}
	Hooked nh = best ? best->h : Hooked();
	bool was = gameActive();
	bool changed = nh.on != hooked_.on || nh.exe != hooked_.exe || nh.title != hooked_.title;
	if (was && changed) {
		last_game_ = hooked_.friendly;
		last_game_time_ = time(nullptr);
	}
	hooked_ = nh;
	if (was != gameActive() || (changed && nh.on))
		onGameStateChanged(reason);
}

void Controller::queryHooked(int idx, obs_source_t *src)
{
	Watched &w = watched_[idx];
	proc_handler_t *ph = obs_source_get_proc_handler(src);
	if (!ph)
		return;
	calldata_t cd = {};
	if (proc_handler_call(ph, "get_hooked", &cd)) {
		if (calldata_bool(&cd, "hooked")) {
			const char *e = calldata_string(&cd, "executable");
			const char *t = calldata_string(&cd, "title");
			w.h.on = true;
			w.h.exe = QString::fromUtf8(e ? e : "");
			w.h.exe_lower = w.h.exe.toLower();
			w.h.title = QString::fromUtf8(t ? t : "");
			w.h.friendly = friendlyName(w.h.title, w.h.exe);
			w.seq = ++hook_seq_;
			ar_log("game_capture \"%s\" already hooked: exe=%s", U8(w.name), U8(w.h.exe));
		} else {
			w.h = Hooked();
		}
	} else {
		ar_warn("get_hooked proc call failed on \"%s\"", U8(w.name));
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

// The configured encoder, or the first available one when it is missing. Cached per configured encoder, so the
// fallback is worked out and logged once.
QString Controller::effectiveEncoder() const
{
	if (!eff_encoder_.isEmpty() && eff_for_ == cfg_.encoder)
		return eff_encoder_;
	eff_for_ = cfg_.encoder;
	if (encoderRegistered(U8(cfg_.encoder))) {
		eff_encoder_ = cfg_.encoder;
		return eff_encoder_;
	}
	eff_encoder_ = "obs_x264";
	for (const Cand &c : ENCODERS)
		if (encoderRegistered(c.id)) {
			eff_encoder_ = c.id;
			break;
		}
	ar_warn("encoder %s not available, falling back to %s", U8(cfg_.encoder), U8(eff_encoder_));
	return eff_encoder_;
}

QString Controller::encoderNotice() const
{
	const QString eff = effectiveEncoder();
	if (eff == cfg_.encoder)
		return QString();
	QString name = eff;
	for (const Cand &c : ENCODERS)
		if (eff == c.id)
			name = QString::fromUtf8(c.name);
	QString msg = QString("Your selected encoder isn't available; recording with %1 instead.").arg(name);
	if (eff == "obs_x264")
		msg += " x264 uses the CPU and may affect game performance.";
	return msg;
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

// Track title shown in players: both the ffmpeg muxer and mp4_output use the audio encoder's name.
QString Controller::trackTitle(int t) const
{
	QString n = t < cfg_.track_names.size() ? cfg_.track_names[t].trimmed() : QString();
	return n.isEmpty() ? QString("Track %1").arg(t + 1) : n;
}

void Controller::fail(const QString &title, const QString &detail)
{
	// Errors only play the error sound: the on-screen toast is reserved for "saved".
	Sound::play(cfg_.notify_sound, cfg_.notify_volume, false);
	ar_warn("%s%s%s", U8(title), detail.isEmpty() ? "" : ": ", U8(detail));
}

Naming::NameContext Controller::nameContext(const QString &type, const QString &game, const QDateTime &when,
					     int lenSec, const QString &scale) const
{
	Naming::NameContext c;
	c.type = type;
	c.game = game;
	c.when = when;
	c.lenSec = lenSec;
	obs_video_info ovi;
	if (obs_get_video_info(&ovi)) {
		if (ovi.fps_den)
			c.fps = (double)ovi.fps_num / ovi.fps_den;
		recordedSize(ovi, scale.isEmpty() ? cfg_.output_scale : scale, &c.width, &c.height);
	}
	return c;
}

Naming::NameContext Controller::previewNameContext(const QString &scale) const
{
	QString game = gameActive() ? hooked_.friendly
		       : !last_game_.isEmpty() ? last_game_
					       : QStringLiteral("Deadlock");
	return nameContext("Replay", game, QDateTime::currentDateTime(), cfg_.replay_seconds, scale);
}

// Path for a file under the output folder, following the naming patterns. With `unique` the folders are
// created and a free name is picked.
QString Controller::libraryPath(const Naming::Patterns &p, const Naming::NameContext &ctx, const QString &ext,
				bool unique) const
{
	Naming::Result r = Naming::expand(p.folder, p.file, ctx);
	QString dir = QDir::fromNativeSeparators(cfg_.output_dir);
	for (const QString &f : r.folders)
		dir += "/" + f;
	if (!unique)
		return QDir::toNativeSeparators(dir + "/" + r.file + "." + ext);
	if (!QDir().mkpath(dir))
		ar_warn("could not create folder %s", U8(QDir::toNativeSeparators(dir)));
	return uniquePath(dir, r.file, ext);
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
	enc_tracks_ = tracks;
	ar_log("creating shared encoders (encoder=%s rate=%s q=%d (cqp %d) %d/%d Mbps preset=%s scale=%s audio=%dk x%d)",
	       U8(eid), U8(cfg_.rate_mode), cfg_.quality,
	       eid.startsWith("obs_nvenc") ? QualityMap::nvencCqp(eid, cfg_.quality) : cfg_.quality, cfg_.target_mbps, cfg_.max_mbps, U8(cfg_.nvenc_preset),
	       U8(cfg_.output_scale), cfg_.audio_bitrate, tracks);

	obs_data_t *vs = obs_data_create();
	fillVideoSettings(vs, eid, cfg_);
	venc_ = obs_video_encoder_create(U8(eid), "AutoReplay Video", vs, nullptr);
	obs_data_release(vs);

	bool ok = venc_ != nullptr;
	for (int t = 0; t < tracks; t++) {
		obs_data_t *as = obs_data_create();
		obs_data_set_int(as, "bitrate", cfg_.audio_bitrate);
		aenc_[t] = obs_audio_encoder_create("ffmpeg_aac", U8(trackTitle(t)), as, (size_t)t, nullptr);
		obs_data_release(as);
		ok = ok && aenc_[t] != nullptr;
	}
	if (!ok) {
		ar_warn("failed to create encoders (venc=%p)", (void *)venc_);
		releaseEncodersIfIdle(); // no output exists yet, so this releases whatever was created
		return false;
	}
	obs_encoder_set_video(venc_, obs_get_video());
	for (int t = 0; t < tracks; t++)
		obs_encoder_set_audio(aenc_[t], obs_get_audio());

	if (cfg_.output_scale != "canvas") {
		obs_video_info ovi;
		int w = 0, th = 0;
		bool scaled = false;
		if (obs_get_video_info(&ovi))
			recordedSize(ovi, cfg_.output_scale, &w, &th, &scaled);
		if (scaled) {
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
	for (int t = 0; t < 6; t++)
		if (aenc_[t]) {
			obs_encoder_release(aenc_[t]);
			aenc_[t] = nullptr;
		}
	enc_tracks_ = 0;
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
	for (int t = 0; t < enc_tracks_; t++)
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
	// the length is not known yet; {len} is filled in by a rename once the recording stops
	// Snapshot the naming now: the final rename at stop must not follow settings changed meanwhile.
	slots_[S_REC].names = patterns();
	slots_[S_REC].nameCtx = nameContext("Recording", name, QDateTime::currentDateTime(), -1);
	slots_[S_REC].path = libraryPath(slots_[S_REC].names, slots_[S_REC].nameCtx, mp4 ? "mp4" : "mkv", true);
	if (!ensureEncoders()) {
		fail("Recording failed to start", "Could not create encoders");
		return;
	}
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
			const OutSlot &r = slots_[S_REC];
			const QString path = r.path;
			const int len = started ? (int)(time(nullptr) - started) : -1;
			last_rec_ = path;
			auto finish = [this, len](const QString &final) {
				if (shut_)
					return;
				last_rec_ = final;
				ar_log("recording saved: %s (%ds)", U8(final), qMax(0, len));
				showSavedInStatusBar("Recording", final);
			};
			// {len} is only known now: expand once and move off the UI thread
			if (Naming::usesToken(r.names.folder, "len") || Naming::usesToken(r.names.file, "len")) {
				Naming::NameContext ctx = r.nameCtx;
				ctx.lenSec = len;
				Naming::Result res = Naming::expand(r.names.folder, r.names.file, ctx);
				QString dir = QDir::fromNativeSeparators(cfg_.output_dir);
				for (const QString &f : res.folders)
					dir += "/" + f;
				QString ext = QFileInfo(path).suffix();
				moveAsyncToDir(path, dir, res.file, ext.isEmpty() ? QStringLiteral("mp4") : ext, finish);
			} else {
				finish(path);
			}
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
	// Expand once; mkpath + unique name check + move all run off the UI thread on filePool().
	Naming::Result res = Naming::expand(cfg_.name_folder, cfg_.name_file,
					    nameContext("Screenshot", name, QDateTime::currentDateTime(), -1));
	QString dir = QDir::fromNativeSeparators(cfg_.output_dir);
	for (const QString &f : res.folders)
		dir += "/" + f;
	QString ext = QFileInfo(path).suffix();
	const QString sound = cfg_.notify_sound;
	const int volume = cfg_.notify_volume;
	auto finish = [sound, volume](const QString &final) {
		Sound::play(sound, volume, true);
		ar_log("screenshot saved: %s", U8(final));
		showSavedInStatusBar("Screenshot", final);
	};
	moveAsyncToDir(path, dir, res.file, ext.isEmpty() ? QStringLiteral("png") : ext, finish);
}

// Same wording and duration as OBS's own "Recording saved to '...'" status bar message.
static void showSavedInStatusBar(const char *what, const QString &path)
{
	if (path.isEmpty())
		return;
	auto *mw = qobject_cast<QMainWindow *>(static_cast<QWidget *>(obs_frontend_get_main_window()));
	QStatusBar *sb = mw ? mw->statusBar() : nullptr;
	if (!sb)
		return;
	// OBSBasicStatusBar hides QStatusBar::showMessage with its own (non-virtual) slot that writes to its
	// message label, so call it through the meta-object; fall back to the plain QStatusBar one.
	QString msg = QString("%1 saved to '%2'").arg(what, QDir::fromNativeSeparators(path));
	if (!QMetaObject::invokeMethod(sb, "showMessage", Q_ARG(QString, msg), Q_ARG(int, 10000)))
		sb->showMessage(msg, 10000);
}

QString Controller::clipName(int seconds) const
{
	if (gameActive())
		return hooked_.friendly;
	if (!last_game_.isEmpty() && (time(nullptr) - last_game_time_) < seconds)
		return last_game_;
	return QStringLiteral("Desktop");
}

// The library path a freshly written file belongs at (folders created, free name picked), or the file itself
// when it is already there.
QString Controller::libraryTarget(const Naming::Patterns &p, const QString &path, const Naming::NameContext &ctx) const
{
	QString ext = QFileInfo(path).suffix();
	if (ext.isEmpty())
		ext = "mp4";
	if (libraryPath(p, ctx, ext, false).compare(path, Qt::CaseInsensitive) == 0)
		return path;
	return libraryPath(p, ctx, ext, true);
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
	Sound::play(cfg_.notify_sound, cfg_.notify_volume, true);
	int secs = slot == S_MAIN ? cfg_.replay_seconds : cfg_.quick_seconds;
	QString name = clipName(secs);
	int started = slots_[slot].started ? (int)(time(nullptr) - slots_[slot].started) : secs;
	int len = qMax(0, qMin(secs, started));
	// Expand once; mkpath + unique name check + move all run off the UI thread on filePool().
	Naming::Result res = Naming::expand(cfg_.name_folder, cfg_.name_file,
					    nameContext(slot == S_QUICK ? "Clip" : "Replay", name, QDateTime::currentDateTime(), len));
	QString dir = QDir::fromNativeSeparators(cfg_.output_dir);
	for (const QString &f : res.folders)
		dir += "/" + f;
	QString ext = QFileInfo(path).suffix();
	// The move can copy across drives, so it runs off the UI thread; the toast and last_clip_ follow it.
	auto finish = [this, slot, len](const QString &final) {
		if (shut_)
			return;
		last_clip_ = final;
		ar_log("saved: %s", U8(final));
		// "Saved the last 20 s" / "5 min" / "4 min 32 s" (same wording as the settings page)
		QString lens = len < 60 ? QString("%1 s").arg(len)
			       : len % 60 == 0 ? QString("%1 min").arg(len / 60)
					       : QString("%1 min %2 s").arg(len / 60).arg(len % 60);
		Overlay::notify(Overlay::Kind::Clip, "Saved the last " + lens);
		showSavedInStatusBar(slot == S_QUICK ? "Quick clip" : "Replay", final);
		notifyStatus();
	};
	moveAsyncToDir(path, dir, res.file, ext.isEmpty() ? QStringLiteral("mp4") : ext, finish);
}

// ------------------------------------------------------------------ audio routing / game capture

// Mask of tracks (low trackCount() bits) an input feeds; a disabled input feeds none.
static uint32_t inputMask(const AudioInput &a, uint32_t lim)
{
	return a.enabled ? (a.tracks & lim) : 0;
}

void Controller::applyGameCaptureSettings(uint32_t mask)
{
	if (!game_src_)
		return;
	bool wantAudio = mask != 0;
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
	if (obs_source_get_audio_mixers(game_src_) != mask)
		obs_source_set_audio_mixers(game_src_, mask);
	obs_source_set_monitoring_enabled(game_src_, false);
}

// "title:class:exe" window string as read by win-wasapi / window-helpers (':' -> #3A, '#' -> #23).
static QString windowStringForExe(const QString &exe)
{
	QString e = exe;
	e.replace("#", "#23").replace(":", "#3A");
	return "::" + e;
}

static constexpr uint32_t AUX_FIRST_CHANNEL = 10;

// Plugin-owned capture sources for output/input devices and single applications. They live on output
// channels >= 10 (the frontend saves only channels 1-6 and clears all channels on a collection change).
void Controller::applyAuxSources(uint32_t lim)
{
	struct Want {
		QString key, name, type, device;
		uint32_t mask;
	};
	QList<Want> want;
	for (const AudioInput &a : cfg_.audio_inputs) {
		if (a.type != "output_device" && a.type != "input_device" && a.type != "app")
			continue;
		uint32_t m = inputMask(a, lim);
		if (!m || (a.type == "app" && a.device.trimmed().isEmpty()))
			continue;
		want.append({a.type + "|" + a.device, "AR Audio: " + (a.name.isEmpty() ? a.type : a.name), a.type,
			     a.device, m});
	}
	// drop sources no longer wanted
	QList<bool> used;
	for (int i = 0; i < want.size(); i++)
		used << false;
	for (int i = aux_.size() - 1; i >= 0; i--) {
		int match = -1;
		for (int j = 0; j < want.size(); j++)
			if (!used[j] && want[j].key == aux_[i].key) {
				match = j;
				break;
			}
		if (match >= 0) {
			used[match] = true;
			continue;
		}
		ar_log("audio input removed: channel %u", aux_[i].ch);
		obs_source_t *cur = obs_get_output_source(aux_[i].ch);
		if (cur == aux_[i].src)
			obs_set_output_source(aux_[i].ch, nullptr);
		if (cur)
			obs_source_release(cur);
		obs_source_release(aux_[i].src);
		aux_.removeAt(i);
	}
	// update kept sources, create the new ones
	QList<bool> taken;
	for (int i = 0; i < aux_.size(); i++)
		taken << false;
	for (int j = 0; j < want.size(); j++) {
		const Want &w = want[j];
		int idx = -1;
		for (int i = 0; i < aux_.size(); i++)
			if (!taken[i] && aux_[i].key == w.key) {
				idx = i;
				break;
			}
		if (idx < 0) {
			obs_data_t *st = obs_data_create();
			const char *id;
			if (w.type == "app") {
				id = "wasapi_process_output_capture";
				obs_data_set_string(st, "window", U8(windowStringForExe(w.device)));
				obs_data_set_int(st, "priority", WINDOW_PRIORITY_EXE);
			} else {
				id = w.type == "output_device" ? "wasapi_output_capture" : "wasapi_input_capture";
				obs_data_set_string(st, "device_id", w.device.isEmpty() ? "default" : U8(w.device));
			}
			// private: OBS saves every public source into the scene collection, which would bring these
			// back as orphan duplicates on the next start
			obs_source_t *src = obs_source_create_private(id, U8(w.name), st);
			obs_data_release(st);
			if (!src) {
				ar_warn("failed to create audio source %s (%s)", id, U8(w.name));
				continue;
			}
			AuxSrc a;
			a.key = w.key;
			a.src = src;
			for (uint32_t ch = AUX_FIRST_CHANNEL;; ch++) {
				bool mine = false;
				for (const AuxSrc &o : aux_)
					mine = mine || o.ch == ch;
				if (mine)
					continue;
				obs_source_t *cur = obs_get_output_source(ch);
				if (cur) {
					obs_source_release(cur);
					continue;
				}
				a.ch = ch;
				break;
			}
			aux_.append(a);
			taken << true;
			idx = aux_.size() - 1;
			ar_log("audio input '%s' (%s) on channel %u", U8(w.name), id, a.ch);
		} else {
			taken[idx] = true;
			if (w.name != QString::fromUtf8(obs_source_get_name(aux_[idx].src)))
				obs_source_set_name(aux_[idx].src, U8(w.name));
		}
		AuxSrc &a = aux_[idx];
		obs_source_t *cur = obs_get_output_source(a.ch);
		if (cur != a.src)
			obs_set_output_source(a.ch, a.src); // new, or cleared by a scene collection change
		if (cur)
			obs_source_release(cur);
		if (obs_source_get_audio_mixers(a.src) != w.mask) {
			obs_source_set_audio_mixers(a.src, w.mask);
			ar_log("audio channel %u (%s) mixers -> 0x%x", a.ch, U8(w.name), w.mask);
		}
		obs_source_set_monitoring_enabled(a.src, false);
	}
}

void Controller::clearAuxSources()
{
	for (const AuxSrc &a : aux_) {
		obs_source_t *cur = obs_get_output_source(a.ch);
		if (cur == a.src)
			obs_set_output_source(a.ch, nullptr);
		if (cur)
			obs_source_release(cur);
		obs_source_release(a.src);
	}
	aux_.clear();
}

void Controller::applyAudioRouting()
{
	const uint32_t lim = (1u << trackCount()) - 1;
	uint32_t desk = 0, mic = 0, game = 0;
	for (const AudioInput &a : cfg_.audio_inputs) {
		if (a.type == "obs_desktop")
			desk = inputMask(a, lim);
		else if (a.type == "obs_mic")
			mic = inputMask(a, lim);
		else if (a.type == "game")
			game = inputMask(a, lim);
	}
	applyGameCaptureSettings(game); // no-op with the user's own scenes (no plugin game capture)
	// With the user's own scenes, OBS's global audio sources keep the tracks set in Advanced Audio Properties.
	for (uint32_t ch = 1; ch <= 6 && !cfg_.ownScenes(); ch++) {
		obs_source_t *src = obs_get_output_source(ch);
		if (!src)
			continue;
		if (obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO) {
			uint32_t bits = ch <= 2 ? desk : mic; // channels 1-2 desktop, 3-6 aux/mic
			uint32_t cur = obs_source_get_audio_mixers(src);
			uint32_t nw = (cur & ~lim) | bits;
			if (nw != cur) {
				obs_source_set_audio_mixers(src, nw);
				ar_log("audio channel %u mixers 0x%x -> 0x%x", ch, cur, nw);
			}
		}
		obs_source_release(src);
	}
	applyAuxSources(lim);
}

void Controller::applySystemSettings()
{
	DWORD cls = NORMAL_PRIORITY_CLASS;
	if (cfg_.process_priority == "above_normal")
		cls = ABOVE_NORMAL_PRIORITY_CLASS;
	else if (cfg_.process_priority == "high")
		cls = HIGH_PRIORITY_CLASS;
	// Only touch the priority when it differs from what the plugin last set, and never for "normal" before the
	// plugin changed anything, so OBS's own Advanced > Process Priority stays in charge.
	const bool untouched = prio_applied_ == 0;
	if (cls != prio_applied_ && !(untouched && cls == NORMAL_PRIORITY_CLASS)) {
		if (SetPriorityClass(GetCurrentProcess(), cls))
			prio_applied_ = cls;
		else
			ar_warn("SetPriorityClass failed (%lu)", GetLastError());
	}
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

Controller::PerfSnap Controller::perfSnapshot() const
{
	PerfSnap s;
	s.lagged = obs_get_lagged_frames();
	s.total = obs_get_total_frames();
	if (video_t *v = obs_get_video()) {
		s.hasVideo = true;
		s.skipped = video_output_get_skipped_frames(v);
		s.vtotal = video_output_get_total_frames(v);
	}
	if (obs_output_t *o = slots_[S_MAIN].out) {
		s.hasOut = true;
		s.dropped = obs_output_get_frames_dropped(o);
		s.ototal = obs_output_get_total_frames(o);
	}
	return s;
}

QStringList Controller::perfLines() const
{
	return perfLines(perfSnapshot());
}

QStringList Controller::perfLines(const PerfSnap &s) const
{
	QStringList r;
	r.reserve(3);
	r << "Rendering lag: " + fmtFrames(s.lagged, s.total);
	r << "Encoding lag: " + (s.hasVideo ? fmtFrames(s.skipped, s.vtotal) : QStringLiteral("n/a"));
	r << "Replay dropped: " + (s.hasOut ? fmtFrames(s.dropped, s.ototal) : QStringLiteral("n/a"));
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
	if (global_sigs_) {
		signal_handler_t *gsh = obs_get_signal_handler();
		signal_handler_disconnect(gsh, "source_create", &Controller::sourceCreateCb, this);
		signal_handler_disconnect(gsh, "source_remove", &Controller::sourceGoneCb, this);
		signal_handler_disconnect(gsh, "source_destroy", &Controller::sourceGoneCb, this);
		global_sigs_ = false;
	}
	unwatchAll();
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

// data is the game_capture source the handler was connected to
void Controller::hookedCb(void *data, calldata_t *cd)
{
	obs_source_t *src = static_cast<obs_source_t *>(data);
	const char *e = calldata_string(cd, "executable");
	const char *t = calldata_string(cd, "title");
	const char *c = calldata_string(cd, "class");
	QString exe = QString::fromUtf8(e ? e : ""), title = QString::fromUtf8(t ? t : ""),
		cls = QString::fromUtf8(c ? c : "");
	post_ui([src, exe, title, cls] { Controller::get().onSourceHook(src, true, exe, title, cls); });
}

void Controller::unhookedCb(void *data, calldata_t *)
{
	obs_source_t *src = static_cast<obs_source_t *>(data);
	post_ui([src] { Controller::get().onSourceHook(src, false, "", "", ""); });
}

// src must be a live source the caller holds a reference to
void Controller::watchGameSource(obs_source_t *src)
{
	if (!src)
		return;
	for (const Watched &w : watched_)
		if (w.key == src)
			return;
	signal_handler_t *sh = obs_source_get_signal_handler(src);
	if (!sh) {
		ar_warn("no signal handler on \"%s\"", obs_source_get_name(src));
		return;
	}
	Watched w;
	w.key = src;
	w.weak = obs_source_get_weak_source(src);
	w.name = QString::fromUtf8(obs_source_get_name(src));
	watched_.append(w);
	signal_handler_connect(sh, "hooked", &Controller::hookedCb, src);
	signal_handler_connect(sh, "unhooked", &Controller::unhookedCb, src);
	ar_log("following game capture \"%s\"", U8(w.name));
	queryHooked(watched_.size() - 1, src);
}

void Controller::unwatchGameSource(obs_source_t *key)
{
	for (int i = 0; i < watched_.size(); i++) {
		Watched &w = watched_[i];
		if (w.key != key)
			continue;
		// a source that is already being destroyed takes its signal handler (and our connection) with it
		if (obs_source_t *src = obs_weak_source_get_source(w.weak)) {
			signal_handler_t *sh = obs_source_get_signal_handler(src);
			if (sh) {
				signal_handler_disconnect(sh, "hooked", &Controller::hookedCb, key);
				signal_handler_disconnect(sh, "unhooked", &Controller::unhookedCb, key);
			}
			obs_source_release(src);
		}
		obs_weak_source_release(w.weak);
		ar_log("no longer following game capture \"%s\"", U8(w.name));
		watched_.removeAt(i);
		return;
	}
}

void Controller::unwatchAll()
{
	while (!watched_.isEmpty())
		unwatchGameSource(watched_.last().key);
}

static bool isGameCapture(obs_source_t *src)
{
	const char *id = obs_source_get_unversioned_id(src);
	return id && strcmp(id, "game_capture") == 0;
}

void Controller::watchAllGameSources()
{
	QList<obs_source_t *> found;
	obs_enum_sources(
		[](void *param, obs_source_t *src) {
			if (isGameCapture(src) && !obs_source_removed(src)) {
				if (obs_source_t *ref = obs_source_get_ref(src))
					static_cast<QList<obs_source_t *> *>(param)->append(ref);
			}
			return true;
		},
		&found);
	for (obs_source_t *src : found) {
		watchGameSource(src);
		obs_source_release(src);
	}
}

// own-scenes mode: a Game Capture source added to the collection is followed right away
void Controller::sourceCreateCb(void *, calldata_t *cd)
{
	obs_source_t *src = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!src || !isGameCapture(src))
		return;
	obs_weak_source_t *weak = obs_source_get_weak_source(src);
	post_ui([weak] {
		obs_source_t *s = obs_weak_source_get_source(weak);
		obs_weak_source_release(weak);
		if (!s)
			return;
		Controller &ctl = Controller::get();
		if (ctl.global_sigs_ && !ctl.shut_ && !obs_source_removed(s)) {
			ctl.watchGameSource(s);
			ctl.updateHooked("game capture added");
			ctl.notifyStatus();
		}
		obs_source_release(s);
	});
}

void Controller::sourceGoneCb(void *, calldata_t *cd)
{
	obs_source_t *src = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!src || !isGameCapture(src))
		return;
	// src is used only as a key from here on: it may already be freed when this runs
	post_ui([src] {
		Controller &ctl = Controller::get();
		if (!ctl.global_sigs_ || ctl.shut_)
			return;
		ctl.unwatchGameSource(src);
		ctl.updateHooked("game capture removed");
		ctl.notifyStatus();
	});
}

void Controller::setup()
{
	teardownScene();
	if (!cfg_.ownScenes() && !setupScene()) {
		ar_warn("scene setup incomplete");
		return;
	}
	applyAudioRouting();
	if (cfg_.ownScenes()) {
		signal_handler_t *gsh = obs_get_signal_handler();
		signal_handler_connect(gsh, "source_create", &Controller::sourceCreateCb, this);
		signal_handler_connect(gsh, "source_remove", &Controller::sourceGoneCb, this);
		signal_handler_connect(gsh, "source_destroy", &Controller::sourceGoneCb, this);
		global_sigs_ = true;
		watchAllGameSources();
		ar_log("using the scenes of the collection: following %d game capture source(s)", (int)watched_.size());
	} else {
		watchGameSource(game_src_);
	}
	updateHooked("setup");
	if (!hooked_.on)
		ar_log("initial state: no game hooked");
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
	for (bool &v : hk_text_valid_) // the settings page may have changed hotkeys just before
		v = false;
	ar_log("settings changed: trigger=%s mode=%s encoder=%s rate=%s q=%d", U8(c.start_trigger), U8(c.capture_mode),
	       U8(c.encoder), U8(c.rate_mode), c.quality);
	persist();
	applySystemSettings();
	// only touch the recognizer when its own options change (rebuilding it drops audio for a moment)
	if (c.voice_enabled != old.voice_enabled || c.voice_phrases != old.voice_phrases ||
	    c.voice_sensitivity != old.voice_sensitivity || c.voice_cooldown_sec != old.voice_cooldown_sec ||
	    c.voice_mic != old.voice_mic)
		applyVoiceSettings();
	if (desk_src_ && !c.monitor_id.isEmpty() && c.monitor_id != old.monitor_id)
		ensureMonitor();
	if (loaded_ && !shut_ && old.scene_mode != c.scene_mode) {
		ar_log("scenes: %s", c.ownScenes() ? "the collection's own scenes" : "the AutoReplay scene");
		setup(); // rebuilds game detection and, for the AutoReplay scene, the scene itself
	}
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
		applyAudioRouting(); // masks/inputs apply live; track count changes restart via outDiff
		bool trig = old.start_trigger != c.start_trigger || old.capture_mode != c.capture_mode ||
			    old.scene_mode != c.scene_mode ||
			    old.stop_on_game_exit != c.stop_on_game_exit || old.excluded != c.excluded;
		updateHooked("settings changed");       // the excluded list decides which hooked app counts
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

QString Controller::sceneNotice() const
{
	if (cfg_.ownScenes() && setup_done_ && watched_.isEmpty())
		return "No Game Capture source in this scene collection: games are not detected, so clips are named "
		       "\"Desktop\" and \"When a game launches\" never starts the replay.";
	return QString();
}

QString Controller::currentGameName() const
{
	return gameActive() ? hooked_.friendly : QStringLiteral("Desktop");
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

void Controller::setPage(SettingsPage *p)
{
	page_ = p;
}

void Controller::showSettings()
{
	if (shut_)
		return;
	QWidget *mw = static_cast<QWidget *>(obs_frontend_get_main_window());
	QAction *a = mw ? mw->findChild<QAction *>("action_Settings") : nullptr;
	if (!a) {
		ar_log("OBS Settings action not found");
		return;
	}
	open_page_ = true;
	a->trigger(); // modal: returns when the Settings dialog closes
	open_page_ = false;
}

void Controller::notifyStatus()
{
	if (page_ && page_->isVisible())
		page_->refreshStatus();
	if (dock_)
		dock_->refresh();
}

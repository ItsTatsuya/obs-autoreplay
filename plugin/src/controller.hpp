#pragma once
#include "common.hpp"
#include "config.hpp"
#include "naming.hpp"
#include <QPointer>
#include <QTimer>
#include <QList>
#include <QPair>
#include <QSet>
#include <QStringList>
#include <memory>
#include <ctime>

class SettingsPage;
class ReplayDock;

// One key combination of a hotkey binding (key is an OBS key name such as "OBS_KEY_SEMICOLON").
struct HotkeyCombo {
	QString key;
	bool ctrl = false, alt = false, shift = false, win = false;
	bool isEmpty() const { return key.isEmpty(); }
	bool operator==(const HotkeyCombo &) const = default;
};
struct SigCtx;

class Controller {
public:
	enum class State { Stopped, Starting, Active, Stopping, RestartPending };

	static constexpr int kHotkeys = 2; // save, instant replay on/off

	static Controller &get();

	void init(); // module load: read config
	void addDock(); // module load, so OBS restores the dock's saved layout
	void onFrontendEvent(enum obs_frontend_event ev);
	void shutdown(); // idempotent

	const Config &config() const { return cfg_; }
	void applyConfig(const Config &c);
	void persist();

	// state of the instant replay (RestartPending while it stops for a restart)
	State state() const;
	bool outputOn() const { return replay_.st == State::Starting || replay_.st == State::Active; }
	void toggleBuffer(const char *why);
	void showClipPopup(const QString &game, int seconds); // with a picture of what is being captured
	void saveReplay(const char *why); // shows the pop-up and plays the sound right away

	// status for the GUI
	QString sceneNotice() const; // own-scenes mode: warning when no Game Capture source is found
	QString encoderNotice() const; // warning when the chosen encoder is missing and another one is used
	QString voicePhrase() const; // the first phrase, as shown to the user
	QString voiceStatus() const;
	bool voiceListening() const { return voiceStatus().startsWith(QLatin1String("Listening")); }
	QString voiceHeard() const; // what the voice trigger last heard and when; empty = nothing yet
	int bufferedSeconds() const; // how much the instant replay would save right now
	int replayMegabytes() const; // memory a full instant replay takes, going by the last clip; 0 = none saved yet
	QString lastProblem() const; // the last failure, for a minute after it happened
	struct PerfSnap {
		uint64_t lagged = 0, total = 0, skipped = 0, vtotal = 0;
		uint64_t dropped = 0, ototal = 0;
		bool hasVideo = false, hasOut = false;
		bool operator==(const PerfSnap &) const = default;
	};
	PerfSnap perfSnapshot() const;
	QStringList perfLines() const;
	QStringList perfLines(const PerfSnap &s) const; // formats a snapshot without reading the counters again
	QString currentGameName() const;
	Naming::NameContext previewNameContext(const QString &scale) const; // example values for the naming preview; scale = output scale to show
	QString encoderName() const;
	QString lastClip() const { return last_clip_; }
	qint64 freeDiskBytes() const; // on the output folder's drive; -1 = not reachable, -2 = network share
	QList<QPair<QString, QString>> availableEncoders() const; // id, friendly name
	QList<QPair<QString, QString>> monitorChoices() const;    // id, name
	QString currentMonitorId() const;
	static QString hotkeyDesc(int idx);
	HotkeyCombo hotkeyCombo(int idx) const;               // first binding, empty if none
	void setHotkeyCombo(int idx, const HotkeyCombo &c);   // replaces all bindings (persisted on the next persist())
	static QString comboText(const HotkeyCombo &c);       // "Ctrl+Alt+;"
	void hotkeysMayHaveChanged(); // e.g. OBS's own Hotkeys page was edited: refresh the cached texts and the dock
	QString hotkeyText(int idx) const;                    // comboText(hotkeyCombo(idx)), cached until a hotkey changes
	static HotkeyCombo comboFromVirtualKey(int vk, bool ctrl, bool alt, bool shift, bool win);
	void setHotkeysSuspended(bool s); // depth-counted while the settings page captures a combo

	// returns an error message for the user, or empty on success / deferred
	QString setCanvasToMonitor(int fps);

	void showSettings(); // open OBS Settings on the AutoReplay page
	bool takeOpenFlag()
	{
		bool f = open_page_;
		open_page_ = false;
		return f;
	}
	void setPage(SettingsPage *p);
	void notifyStatus();

private:
	struct Hooked {
		bool on = false;
		QString exe, exe_lower, title, friendly;
	};

	struct Output {
		obs_output_t *out = nullptr;
		State st = State::Stopped; // Stopped / Starting / Active / Stopping only
		int gen = 0;
		std::unique_ptr<SigCtx> sig;
		time_t started = 0;
	};
	bool replayBusy() const { return replay_.st != State::Stopped; }

	// output lifecycle
	QString effectiveEncoder() const;
	bool ensureEncoders();
	void releaseEncodersIfIdle();
	bool createAndStart(const QString &why);
	void destroyOutput();
	void startReplay(const QString &why);
	void stopReplay(const QString &why);
	void requestRestart(const QString &why);
	void onOutputStarted(int gen);
	void onOutputStopped(int gen, int code, const QString &err);
	void onReplaySaved(const QString &path);
	void logPerf(const char *when) const;
	int trackCount() const { return cfg_.trackCount(); }
	QString trackTitle(int t) const;
	void applyAudioRouting();
	void applyGameCaptureSettings(uint32_t mask);
	void applyAuxSources(uint32_t lim);
	void clearAuxSources();
	void applySystemSettings();
	void fail(const QString &title, const QString &detail = QString());
	// scale: output scale for {res}; empty = the configured one
	Naming::NameContext nameContext(const QString &game, const QDateTime &when, int lenSec,
					const QString &scale = QString()) const;

	// trigger / game logic
	bool isExcluded(const QString &exe) const;
	bool isExcludedLower(const QString &exeLower) const;
	const QSet<QString> &excludedSet() const;
	bool gameActive() const { return hooked_.on && !isExcludedLower(hooked_.exe_lower); }
	QString effectiveTrigger() const;
	void applyVisibility(const QString &reason);
	void applyTrigger(const QString &reason, bool settingsChanged);
	void onGameStateChanged(const QString &reason);
	void onSourceHook(obs_source_t *src, bool on, const QString &exe, const QString &title, const QString &cls);
	void updateHooked(const QString &reason);
	void queryHooked(int idx, obs_source_t *src);
	void scheduleGrace();
	void cancelGrace(const QString &why);
	void graceElapsed();

	// scene
	void setup();
	bool setupScene();
	void ensureMonitor();
	void fitAll();
	void teardownScene();
	void watchGameSource(obs_source_t *src); // follow hooked/unhooked of a game_capture source
	void unwatchGameSource(obs_source_t *src);
	void unwatchAll();
	void watchAllGameSources(); // own-scenes mode
	static void sourceCreateCb(void *data, calldata_t *cd);
	static void sourceGoneCb(void *data, calldata_t *cd); // source_remove / source_destroy

	static void hookedCb(void *data, calldata_t *cd);
	static void unhookedCb(void *data, calldata_t *cd);
	static void outStartCb(void *data, calldata_t *cd);
	static void outStopCb(void *data, calldata_t *cd);
	static void outSavedCb(void *data, calldata_t *cd);
	void registerHotkeys();
	void syncHotkeyHook();
	void applyVoiceSettings();
	void onWindowsSessionEnd();
	void onHotkey(int idx, const char *why = "hotkey");
	QString clipName(int seconds) const;
	static QString friendlyName(const QString &title, const QString &exe);

	Config cfg_;
	bool loaded_ = false, setup_done_ = false, shut_ = false;
	bool restart_after_stop_ = false;
	std::function<void()> after_stop_;

	Output replay_;
	QTimer stop_timer_; // forces the replay to stop if it does not by itself
	obs_encoder_t *venc_ = nullptr;
	obs_encoder_t *aenc_[6] = {};
	int enc_tracks_ = 0; // audio encoders currently created
	struct AuxSrc {
		QString key; // type|device
		obs_source_t *src = nullptr;
		uint32_t ch = 0;
	};
	QList<AuxSrc> aux_; // plugin-owned audio sources on output channels >= AUX_FIRST_CHANNEL
	QString active_encoder_;
	mutable QSet<QString> excluded_set_; // cfg_.excluded split & lowercased, for excluded_for_
	mutable QString excluded_for_;
	mutable QString eff_encoder_, eff_for_; // effectiveEncoder() result for the configured encoder eff_for_
	uint32_t prio_applied_ = 0; // process priority class the plugin last set; 0 = never changed it
	QString last_clip_;
	double clip_bytes_per_sec_ = 0; // size of the last clip per second of video
	QString problem_;
	time_t problem_time_ = 0;
	QString voice_heard_;
	time_t voice_heard_time_ = 0;
	bool voice_heard_saved_ = false;
	QTimer save_timer_; // runs while a clip is being written; reports a save that never finishes
	bool overlay_ready_ = false;
	QTimer grace_timer_;

	obs_source_t *game_src_ = nullptr;
	obs_source_t *desk_src_ = nullptr;
	obs_sceneitem_t *desk_item_ = nullptr;
	obs_sceneitem_t *game_item_ = nullptr;
	struct Watched {
		obs_source_t *key = nullptr;       // identity only, never dereferenced
		obs_weak_source_t *weak = nullptr; // weak, so a deleted source can still be destroyed
		QString name;
		Hooked h;
		qint64 seq = 0; // hook order: the most recent hook wins
	};
	QList<Watched> watched_; // game_capture sources followed for game detection
	qint64 hook_seq_ = 0;
	bool global_sigs_ = false; // own-scenes mode: following source_create / source_remove
	Hooked hooked_;          // the game that counts (most recently hooked of watched_)
	QString last_game_;
	time_t last_game_time_ = 0;
	int last_vis_ = -1;
	obs_hotkey_id hk_ids_[kHotkeys] = {OBS_INVALID_HOTKEY_ID, OBS_INVALID_HOTKEY_ID};
	obs_data_t *saved_hotkeys_ = nullptr; // loaded config root, released once registerHotkeys read the bindings
	bool hotkeys_registered_ = false;
	int hk_suspend_depth_ = 0;
	qint64 hk_last_ms_[kHotkeys] = {}; // dedupe between OBS's polling hotkey thread and the LL keyboard hook
	mutable QString hk_text_[kHotkeys];
	mutable bool hk_text_valid_[kHotkeys] = {};
	QPointer<SettingsPage> page_;
	QPointer<ReplayDock> dock_;
	bool dock_registered_ = false;
	QObject *injector_ = nullptr;
	bool open_page_ = false;
};

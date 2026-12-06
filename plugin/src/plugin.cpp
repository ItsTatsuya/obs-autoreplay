#include "common.hpp"
#include "controller.hpp"
#include <QAction>
#include <QObject>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("obs-autoreplay", "en-US")

std::atomic<bool> g_shutdown{false};

void post_ui(std::function<void()> fn)
{
	if (g_shutdown)
		return;
	auto *p = new std::function<void()>(std::move(fn));
	obs_queue_task(
		OBS_TASK_UI,
		[](void *param) {
			auto *f = static_cast<std::function<void()> *>(param);
			if (!g_shutdown)
				(*f)();
			delete f;
		},
		p, false);
}

static void frontend_event(enum obs_frontend_event ev, void *)
{
	Controller::get().onFrontendEvent(ev);
}

const char *obs_module_description(void)
{
	return obs_module_text("AutoReplay.Description");
}

const char *obs_module_name(void)
{
	return "AutoReplay";
}

bool obs_module_load(void)
{
	blog(LOG_INFO, AR_TAG "plugin loaded (version " AR_VERSION ")");
	Controller::get().init();
	obs_frontend_add_event_callback(frontend_event, nullptr);
	Controller::get().addDock();
	QAction *action = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction(obs_module_text("AutoReplay.Menu")));
	if (action)
		QObject::connect(action, &QAction::triggered, [] { Controller::get().showSettings(); });
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(frontend_event, nullptr);
	Controller::get().shutdown();
	blog(LOG_INFO, AR_TAG "plugin unloaded");
}

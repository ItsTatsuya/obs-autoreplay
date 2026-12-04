#pragma once
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>
#include <util/dstr.h>
#include <functional>
#include <string>
#include <atomic>
#include <QString>

#define AR_TAG "[AutoReplay] "
#define ar_log(fmt, ...) blog(LOG_INFO, AR_TAG fmt, ##__VA_ARGS__)
#define ar_warn(fmt, ...) blog(LOG_WARNING, AR_TAG fmt, ##__VA_ARGS__)
#define U8(qs) ((qs).toUtf8().constData())

extern std::atomic<bool> g_shutdown;

// Run fn on the OBS UI thread (safe to call from any thread). Dropped after shutdown.
void post_ui(std::function<void()> fn);

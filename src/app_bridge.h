#ifndef TILEFINCH_APP_BRIDGE_H
#define TILEFINCH_APP_BRIDGE_H
#include "tilefinch/application.h"
#include "tilefinch/js_runtime.h"

struct BridgeLoad {
    const TilefinchBridgeConfig *config;
    TilefinchWaker waker;
    TilefinchApp *managed;
};
struct AppBridge;
/* Report allowance for one diagnostic class of a packaged-app context. */
typedef struct { unsigned tokens, skipped; uint64_t stamp; } TfAllowance;
const TilefinchAppConfig *tf_active_app(void);
size_t tf_app_bundle_charge(const Budget *budget);
bool tf_app_watchdog_expired(TilefinchApp *app, uint64_t started_ms, uint64_t now_ms);
TilefinchApp *tf_bridge_runner(const struct AppBridge *bridge);
/* Rate-limited delivery to the selected context's report callback. */
void tf_app_report(TilefinchAppDiagnostic kind, const char *text);
/* The selected context declines all HTTP (bridge and packaged-app contexts). */
bool tf_offline_context(void);
/* Library-only setup of each new realm: rejection reports, offline beacons. */
void tf_app_document(ScriptRuntime *runtime);
bool tf_bridge_valid(const TilefinchBridgeConfig *config);
bool tf_bridge_attach(ScriptRuntime *runtime, const struct BridgeLoad *load);
void tf_bridge_destroy(ScriptRuntime *runtime);
struct AppBridge *tf_bridge_get(ScriptRuntime *runtime);
bool tf_app_ready(const struct AppBridge *bridge);
TilefinchAppFault tf_app_fault(const struct AppBridge *bridge);
void tf_app_script_oom(ScriptRuntime *runtime);
struct AppBridge *tf_bridge_for_view(TilefinchView *view);
void tf_bridge_tick(struct AppBridge *bridge, unsigned elapsed);
void tf_bridge_schedule(struct AppBridge *bridge, TilefinchStep *result);
#endif

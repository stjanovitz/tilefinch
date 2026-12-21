/* Bodies of the JavaScript runtime's validation probes
   (js_runtime_probes.h). */
#define TF_PROBE_BODIES 1
#include "js_runtime/js_runtime_probes.h"

#include <stdio.h>

void tf_probe_runtime_script_exception(JSContext *context,
                                       const ScriptResult *result)
{
    DomBridge *bridge = JS_GetContextOpaque(context);
    char diagnostic[768];
    snprintf(diagnostic, sizeof(diagnostic),
        "tilefinch-script-exception: interrupted=%d heap-remaining=%zu "
        "heap-rejections=%zu error=\"%.600s\"",
        bridge != NULL && bridge->host != NULL
            && bridge->host->watchdog.interrupted,
        bridge == NULL || bridge->host == NULL ? 0u
            : script_runtime_heap_remaining(bridge->host),
        bridge == NULL || bridge->host == NULL ? 0u
            : script_runtime_heap_rejections(bridge->host), result->error);
    tilefinch_platform_log_message(diagnostic);
    js_runtime_report_heap_failure(bridge == NULL ? NULL : bridge->host);
}

void tf_probe_runtime_compile_pressure_gc(
    const DomBridge *bridge, uint64_t gc_started, size_t remaining_before,
    size_t length)
{
    uint64_t gc_finished = js_rt_monotonic_time_ns();
    char gc_message[192];
    snprintf(gc_message, sizeof(gc_message),
        "tilefinch-compile-pressure-gc: elapsed=%lluus remaining=%zu->%zu "
        "source-bytes=%zu",
        (unsigned long long) ((gc_finished - gc_started) / UINT64_C(1000)),
        remaining_before, script_runtime_heap_remaining(bridge->host), length);
    tilefinch_platform_log_message(gc_message);
}

void tf_probe_runtime_fetch_deliver_begin(const DomBridge *bridge,
                                          uint64_t id)
{
    char fetch_timeline[192];
    snprintf(fetch_timeline, sizeof(fetch_timeline),
           "tilefinch-fetch-timeline: stage=deliver-begin scheduler=%p id=%llu at-us=%llu",
           (void *) bridge->fetch_scheduler,
           (unsigned long long) id,
           (unsigned long long) tilefinch_platform_monotonic_time_us());
    tilefinch_platform_log_message(fetch_timeline);
}

void tf_probe_runtime_fetch_deliver_end(const DomBridge *bridge,
                                        uint64_t id, bool delivered)
{
    char fetch_timeline[192];
    snprintf(fetch_timeline, sizeof(fetch_timeline),
           "tilefinch-fetch-timeline: stage=deliver-end scheduler=%p id=%llu at-us=%llu success=%d",
           (void *) bridge->fetch_scheduler,
           (unsigned long long) id,
           (unsigned long long) tilefinch_platform_monotonic_time_us(),
           delivered ? 1 : 0);
    tilefinch_platform_log_message(fetch_timeline);
}

void tf_probe_runtime_callback_error(ScriptRuntime *runtime,
                                     bool newly_uncaught,
                                     int64_t uncaught_count,
                                     const char *text)
{
    if (newly_uncaught) {
        char diagnostic[768];
        snprintf(diagnostic, sizeof(diagnostic),
            "tilefinch-script-callback-error: count=%lld "
            "heap-remaining=%zu heap-rejections=%zu error=\"%.600s\"",
            (long long) uncaught_count,
            script_runtime_heap_remaining(runtime),
            script_runtime_heap_rejections(runtime), text);
        tilefinch_platform_log_message(diagnostic);
    }
}

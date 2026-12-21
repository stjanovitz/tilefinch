/* The JavaScript runtime's validation probes (src/tf_probe.h): the
   reports its evaluation, delivery and callback steps make in a validation
   log. The bodies are in js_runtime_probes.c, which only PSP validation
   builds compile. */
#ifndef TILEFINCH_JS_RUNTIME_PROBES_H
#define TILEFINCH_JS_RUNTIME_PROBES_H

#include "js_runtime/js_runtime_private.h"
#include "tf_probe.h"

/* A script raised an exception that was recorded in `result`. */
void tf_probe_runtime_script_exception(JSContext *context,
                                       const ScriptResult *result);

/* A collection run before compiling a large external script. */
void tf_probe_runtime_compile_pressure_gc(
    const DomBridge *bridge, uint64_t gc_started, size_t remaining_before,
    size_t length);

/* A fetched response is handed to script, and script has returned. */
void tf_probe_runtime_fetch_deliver_begin(const DomBridge *bridge,
                                          uint64_t id);

void tf_probe_runtime_fetch_deliver_end(const DomBridge *bridge,
                                        uint64_t id, bool delivered);

/* A callback left an uncaught error that had not been reported. */
void tf_probe_runtime_callback_error(ScriptRuntime *runtime,
                                     bool newly_uncaught,
                                     int64_t uncaught_count,
                                     const char *text);

#endif

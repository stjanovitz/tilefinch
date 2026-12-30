void js_rt_runtime_finish_slice_state(ScriptRuntime *runtime)
{
    js_rt_watchdog_finish_slice(&runtime->watchdog);
    /* an entry stopped for refused allocations ran out of memory, not time */
    runtime->result.interrupted = runtime->watchdog.interrupted
        && !runtime->watchdog.memory_exhausted;
    runtime->result.watchdog_polls = runtime->watchdog.polls;
    uint64_t watchdog_now = monotonic_time_ms();
    runtime->result.watchdog_elapsed_ms =
        watchdog_now < runtime->watchdog.started_ms ? 0ul
        : (unsigned long) (watchdog_now - runtime->watchdog.started_ms);
}

/* Host tests, labs and validation input scripts report through the
   page-writable `pocSummary` global. The shipping build never reads it, so
   ScriptResult.summary there holds only engine-authored status. */
void js_rt_runtime_read_lab_summary(ScriptRuntime *runtime,
                                           JSValue global)
{
#ifdef JS_RT_TEST_INSTRUMENTS
    JSValue summary = JS_GetPropertyStr(runtime->context, global,
                                        "pocSummary");
    if (!JS_IsUndefined(summary)) {
        const char *text = JS_ToCString(runtime->context, summary);
        if (text != NULL) {
            snprintf(runtime->result.summary,
                     sizeof(runtime->result.summary), "%s", text);
            JS_FreeCString(runtime->context, text);
        }
    }
    JS_FreeValue(runtime->context, summary);
#else
    (void) runtime;
    (void) global;
#endif
}

/* What the page loop acts on: the form submission request, uncaught
   callback errors (which become the page error), and the lab summary. Cheap
   enough for every frame: a handful of global lookups. */
static void js_rt_runtime_update_core(ScriptRuntime *runtime, JSValue global)
{
    js_rt_runtime_read_lab_summary(runtime, global);
    JSValue submitted = JS_GetPropertyStr(runtime->context, global,
                                          "__tilefinchSubmitted");
    runtime->result.form_submission_requested =
        JS_ToBool(runtime->context, submitted) > 0;
    JS_FreeValue(runtime->context, submitted);
    JSValue uncaught = JS_GetPropertyStr(runtime->context, global,
                                         "__tilefinchUncaughtErrors");
    JSValue uncaught_length = JS_GetPropertyStr(runtime->context, uncaught,
                                                "length");
    int64_t uncaught_count = 0;
    (void)JS_ToInt64(runtime->context, &uncaught_count, uncaught_length);
    int64_t reported_count = 0;
    JSValue reports = JS_GetPropertyStr(runtime->context, global,
                                        "__tilefinchUncaughtErrorCount");
    if (JS_ToInt64(runtime->context, &reported_count, reports) != 0)
        reported_count = 0;
    JS_FreeValue(runtime->context, reports);
    if (reported_count < uncaught_count) reported_count = uncaught_count;
    if (reported_count > 0) {
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        bool newly_uncaught = (size_t) reported_count
            != runtime->result.uncaught_callback_errors;
#endif
        runtime->result.uncaught_callback_errors = (size_t) reported_count;
        JSValue last = uncaught_count > 0 ? JS_GetPropertyUint32(
            runtime->context, uncaught, (uint32_t) (uncaught_count - 1)) : JS_UNDEFINED;
        const char *text = uncaught_count > 0 ? JS_ToCString(runtime->context, last) : NULL;
        if (text != NULL) {
            snprintf(runtime->result.last_uncaught_callback_error,
                     sizeof(runtime->result.last_uncaught_callback_error),
                     "%s", text);
            if (runtime->result.error[0] == '\0') {
                snprintf(runtime->result.error,
                         sizeof(runtime->result.error), "%s", text);
            }
            TF_PROBE(runtime_callback_error(
                runtime, newly_uncaught, uncaught_count, text));
            JS_FreeCString(runtime->context, text);
        } else if (runtime->result.error[0] == '\0') {
            snprintf(runtime->result.error, sizeof(runtime->result.error),
                "callback exception (details unavailable)");
        }
        JS_FreeValue(runtime->context, last);
    }
    JS_FreeValue(runtime->context, uncaught_length);
    JS_FreeValue(runtime->context, uncaught);
}

/* Diagnostic counters read by labs, validation reports and traces: dozens
   of global lookups and string copies. Builds without tracing do not refresh
   them per frame; they are refreshed at load boundaries, on failures, and
   by script_runtime_refresh_result(). The shipping PSP build (tracing off,
   no validation log) has no reader for any of them, so it never fills
   them. */
#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PSP_VALIDATION_LOG)
#define JS_RT_RUNTIME_TELEMETRY 1
#endif

#ifdef JS_RT_RUNTIME_TELEMETRY
static void js_rt_runtime_update_telemetry(ScriptRuntime *runtime,
                                           JSValue global)
{
    JSValue xhr_calls = JS_GetPropertyStr(runtime->context, global,
                                          "__tilefinchXHRSendCalls");
    int64_t xhr_call_count = 0;
    if (JS_ToInt64(runtime->context, &xhr_call_count, xhr_calls) == 0
        && xhr_call_count > 0) {
        runtime->result.xhr_send_calls = (size_t) xhr_call_count;
    }
    JS_FreeValue(runtime->context, xhr_calls);
    JSValue xhr_error = JS_GetPropertyStr(runtime->context, global,
                                          "__tilefinchXHRLastError");
    if (!JS_IsUndefined(xhr_error)) {
        const char *text = JS_ToCString(runtime->context, xhr_error);
        if (text != NULL) {
            snprintf(runtime->result.last_xhr_error,
                     sizeof(runtime->result.last_xhr_error), "%s", text);
            JS_FreeCString(runtime->context, text);
        }
    }
    JS_FreeValue(runtime->context, xhr_error);
    JSValue xhr_responses = JS_GetPropertyStr(
        runtime->context, global, "__tilefinchXHRResponseCount");
    int64_t xhr_response_count = 0;
    if (JS_ToInt64(runtime->context, &xhr_response_count, xhr_responses) == 0
        && xhr_response_count > 0) {
        runtime->result.xhr_response_count = (size_t) xhr_response_count;
    }
    JS_FreeValue(runtime->context, xhr_responses);
    JSValue xhr_status = JS_GetPropertyStr(
        runtime->context, global, "__tilefinchXHRLastStatus");
    int64_t xhr_status_code = 0;
    if (JS_ToInt64(runtime->context, &xhr_status_code, xhr_status) == 0) {
        runtime->result.last_xhr_status = (long) xhr_status_code;
    }
    JS_FreeValue(runtime->context, xhr_status);
    JSValue xhr_text_length = JS_GetPropertyStr(
        runtime->context, global, "__tilefinchXHRLastTextLength");
    int64_t xhr_text_units = 0;
    if (JS_ToInt64(runtime->context, &xhr_text_units, xhr_text_length) == 0
        && xhr_text_units >= 0) {
        runtime->result.last_xhr_response_text_units =
            (size_t) xhr_text_units;
    }
    JS_FreeValue(runtime->context, xhr_text_length);
    JSValue xhr_byte_length = JS_GetPropertyStr(
        runtime->context, global, "__tilefinchXHRLastByteLength");
    int64_t xhr_bytes = 0;
    if (JS_ToInt64(runtime->context, &xhr_bytes, xhr_byte_length) == 0
        && xhr_bytes >= 0) {
        runtime->result.last_xhr_response_bytes = (size_t) xhr_bytes;
    }
    JS_FreeValue(runtime->context, xhr_byte_length);
    JSValue xhr_type = JS_GetPropertyStr(
        runtime->context, global, "__tilefinchXHRLastResponseType");
    const char *xhr_type_text = JS_ToCString(runtime->context, xhr_type);
    if (xhr_type_text != NULL) {
        snprintf(runtime->result.last_xhr_response_type,
                 sizeof(runtime->result.last_xhr_response_type), "%s",
                 xhr_type_text);
        JS_FreeCString(runtime->context, xhr_type_text);
    }
    JS_FreeValue(runtime->context, xhr_type);
    JSValue xhr_states = JS_GetPropertyStr(
        runtime->context, global, "__tilefinchXHRLastStates");
    const char *xhr_states_text = JS_ToCString(runtime->context, xhr_states);
    if (xhr_states_text != NULL) {
        snprintf(runtime->result.last_xhr_ready_states,
                 sizeof(runtime->result.last_xhr_ready_states), "%s",
                 xhr_states_text);
        JS_FreeCString(runtime->context, xhr_states_text);
    }
    JS_FreeValue(runtime->context, xhr_states);
#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    JSValue reject_stack = JS_GetPropertyStr(
        runtime->context, global, "__tilefinchLastRejectStack");
    if (!JS_IsUndefined(reject_stack)) {
        const char *text = JS_ToCString(runtime->context, reject_stack);
        if (text != NULL) {
            snprintf(runtime->result.last_reject_stack,
                     sizeof(runtime->result.last_reject_stack), "%s", text);
            JS_FreeCString(runtime->context, text);
        }
    }
    JS_FreeValue(runtime->context, reject_stack);
#endif
    JSValue uncaught_task = JS_GetPropertyStr(
        runtime->context, global, "__tilefinchLastUncaughtTask");
    if (!JS_IsUndefined(uncaught_task)) {
        const char *text = JS_ToCString(runtime->context, uncaught_task);
        if (text != NULL) {
            snprintf(runtime->result.last_uncaught_callback_task,
                     sizeof(runtime->result.last_uncaught_callback_task),
                     "%s", text);
            JS_FreeCString(runtime->context, text);
        }
    }
    JS_FreeValue(runtime->context, uncaught_task);
    /* The records behind __tilefinchNetworkQueueStats and
       __tilefinchIndexedDBStats: the same values without a getter call per
       field per advance. */
    JSValue network_queue = JS_DupValue(
        runtime->context, runtime->host_network_queue_stats);
#define READ_NETWORK_QUEUE(field, property)                                  \
    do {                                                                     \
        JSValue value = JS_GetPropertyStr(runtime->context, network_queue,   \
                                          property);                         \
        int64_t converted = 0;                                               \
        if (JS_ToInt64(runtime->context, &converted, value) == 0             \
            && converted >= 0) runtime->result.field = (size_t) converted;  \
        JS_FreeValue(runtime->context, value);                               \
    } while (0)
    if (JS_IsObject(network_queue)) {
        READ_NETWORK_QUEUE(async_network_logical_admitted, "admitted");
        READ_NETWORK_QUEUE(async_network_logical_completed, "completed");
        READ_NETWORK_QUEUE(async_network_logical_rejected, "rejected");
        READ_NETWORK_QUEUE(async_network_logical_cancelled, "cancelled");
        READ_NETWORK_QUEUE(async_network_logical_timed_out, "timedOut");
        READ_NETWORK_QUEUE(async_network_logical_peak, "peakCount");
        READ_NETWORK_QUEUE(async_network_logical_peak_bytes, "peakBytes");
        READ_NETWORK_QUEUE(async_network_active_native, "active");
        READ_NETWORK_QUEUE(async_network_pending_logical, "waiting");
    }
#undef READ_NETWORK_QUEUE
    JS_FreeValue(runtime->context, network_queue);
    JSValue indexed_db = JS_DupValue(
        runtime->context, runtime->host_indexed_db_stats);
#define READ_INDEXED_DB(field, property)                                     \
    do {                                                                     \
        JSValue value = JS_GetPropertyStr(runtime->context, indexed_db,      \
                                          property);                         \
        int64_t converted = 0;                                               \
        if (JS_ToInt64(runtime->context, &converted, value) == 0             \
            && converted >= 0) runtime->result.field = (size_t) converted;  \
        JS_FreeValue(runtime->context, value);                               \
    } while (0)
    if (JS_IsObject(indexed_db)) {
        READ_INDEXED_DB(indexed_db_opens, "opens");
        READ_INDEXED_DB(indexed_db_deletes, "deletes");
        READ_INDEXED_DB(indexed_db_transactions, "transactions");
        READ_INDEXED_DB(indexed_db_requests, "requests");
        READ_INDEXED_DB(indexed_db_records, "records");
        READ_INDEXED_DB(indexed_db_bytes, "bytes");
        READ_INDEXED_DB(indexed_db_peak_bytes, "peakBytes");
        READ_INDEXED_DB(indexed_db_quota_errors, "quotaErrors");
    }
#undef READ_INDEXED_DB
    JS_FreeValue(runtime->context, indexed_db);
    JSValue clipboard = JS_GetPropertyStr(
        runtime->context, global, "__tilefinchClipboardStats");
    if (JS_IsObject(clipboard)) {
        JSValue writes = JS_GetPropertyStr(runtime->context, clipboard,
                                           "writes");
        int64_t converted = 0;
        if (JS_ToInt64(runtime->context, &converted, writes) == 0
            && converted >= 0) {
            runtime->result.clipboard_writes = (size_t) converted;
        }
        JS_FreeValue(runtime->context, writes);
        JSValue copied = JS_GetPropertyStr(runtime->context, clipboard,
                                           "text");
        const char *copied_text = JS_ToCString(runtime->context, copied);
        if (copied_text != NULL) {
            snprintf(runtime->result.last_clipboard_text,
                     sizeof(runtime->result.last_clipboard_text), "%s",
                     copied_text);
            JS_FreeCString(runtime->context, copied_text);
        }
        JS_FreeValue(runtime->context, copied);
    }
    JS_FreeValue(runtime->context, clipboard);
    JSValue retention = JS_GetPropertyStr(
        runtime->context, global, "__tilefinchRetentionStats");
#define READ_RETENTION(field, property)                                      \
    do {                                                                     \
        JSValue value = JS_GetPropertyStr(runtime->context, retention,       \
                                          property);                         \
        int64_t converted = 0;                                               \
        if (JS_ToInt64(runtime->context, &converted, value) == 0             \
            && converted >= 0) runtime->result.field = (size_t) converted;  \
        JS_FreeValue(runtime->context, value);                               \
    } while (0)
    if (JS_IsObject(retention)) {
        READ_RETENTION(retention_listener_drops, "listenerDrops");
        READ_RETENTION(retention_handler_drops, "handlerDrops");
        READ_RETENTION(retention_observer_drops, "observerDrops");
        READ_RETENTION(retention_record_drops, "recordDrops");
    }
#undef READ_RETENTION
    JS_FreeValue(runtime->context, retention);
    JSValue roots = JS_GetPropertyStr(
        runtime->context, global, "__tilefinchRootCensus");
#define READ_ROOT(field, property)                                           \
    do {                                                                     \
        JSValue value = JS_GetPropertyStr(runtime->context, roots, property);\
        int64_t converted = 0;                                               \
        if (JS_ToInt64(runtime->context, &converted, value) == 0             \
            && converted >= 0) runtime->result.field = (size_t) converted;  \
        JS_FreeValue(runtime->context, value);                               \
    } while (0)
    if (JS_IsObject(roots)) {
        READ_ROOT(root_timers, "timers");
        READ_ROOT(root_node_wrappers, "nodeWrappers");
        READ_ROOT(root_mutation_observers, "mutationObservers");
        READ_ROOT(root_pending_network, "pendingNetwork");
        READ_ROOT(root_frame_windows, "frameWindows");
        READ_ROOT(root_workers, "workers");
        READ_ROOT(root_worker_starts, "workerStarts");
        READ_ROOT(root_worker_start_completions, "workerStartCompletions");
        READ_ROOT(root_worker_start_failures, "workerStartFailures");
        READ_ROOT(root_worker_constructor_option_arguments,
                  "workerConstructorOptionArguments");
        READ_ROOT(root_worker_timer_callbacks, "workerTimerCallbacks");
        READ_ROOT(root_worker_pending_timers, "workerPendingTimers");
        READ_ROOT(root_worker_inbound_queued, "workerInboundQueued");
        READ_ROOT(root_worker_inbound_delivered, "workerInboundDelivered");
        READ_ROOT(root_worker_inbound_dropped, "workerInboundDropped");
        READ_ROOT(root_worker_outbound_queued, "workerOutboundQueued");
        READ_ROOT(root_worker_outbound_delivered, "workerOutboundDelivered");
        READ_ROOT(root_worker_outbound_dropped, "workerOutboundDropped");
        READ_ROOT(root_worker_outbound_dropped_inactive,
                  "workerOutboundDroppedInactive");
        READ_ROOT(root_worker_outbound_dropped_queue,
                  "workerOutboundDroppedQueue");
        READ_ROOT(root_worker_inbound_transfer_arguments,
                  "workerInboundTransferArguments");
        READ_ROOT(root_worker_outbound_transfer_arguments,
                  "workerOutboundTransferArguments");
        READ_ROOT(root_worker_terminations, "workerTerminations");
        READ_ROOT(root_worker_last_id, "workerLastId");
        READ_ROOT(root_worker_last_termination_reason,
                  "workerLastTerminationReason");
        JSValue last_worker_task = JS_GetPropertyStr(
            runtime->context, roots, "workerLastTaskMs");
        double last_worker_task_ms = 0;
        if (JS_ToFloat64(runtime->context, &last_worker_task_ms,
                         last_worker_task) == 0
            && last_worker_task_ms >= 0) {
            runtime->result.root_worker_last_task_ms = last_worker_task_ms;
        }
        JS_FreeValue(runtime->context, last_worker_task);
    }
#undef READ_ROOT
    JS_FreeValue(runtime->context, roots);
}
#endif /* JS_RT_RUNTIME_TELEMETRY */

void js_rt_runtime_update_result(ScriptRuntime *runtime,
                                 ScriptResult *result)
{
    js_rt_runtime_finish_slice_state(runtime);
    JSValue global = JS_GetGlobalObject(runtime->context);
    js_rt_runtime_update_core(runtime, global);
#ifdef JS_RT_RUNTIME_TELEMETRY
    js_rt_runtime_update_telemetry(runtime, global);
#endif
    JS_FreeValue(runtime->context, global);
    if (result != NULL) *result = runtime->result;
}

void js_rt_runtime_update_frame_result(ScriptRuntime *runtime,
                                       ScriptResult *result)
{
    js_rt_runtime_finish_slice_state(runtime);
    JSValue global = JS_GetGlobalObject(runtime->context);
    js_rt_runtime_update_core(runtime, global);
#ifndef TILEFINCH_NO_TRACE
    /* Hosts, labs and tests read the counters after any advance. Builds
       with tracing compiled out (the PSP) read them only in reports, which
       call script_runtime_refresh_result() first. */
    js_rt_runtime_update_telemetry(runtime, global);
#endif
    JS_FreeValue(runtime->context, global);
    if (result != NULL) *result = runtime->result;
}

void script_runtime_refresh_result(ScriptRuntime *runtime,
                                   ScriptResult *result)
{
    if (runtime != NULL) js_rt_runtime_update_result(runtime, result);
}

void script_runtime_telemetry(const ScriptRuntime *runtime,
                              ScriptRuntimeTelemetry *telemetry)
{
    if (telemetry == NULL) return;
    memset(telemetry, 0, sizeof(*telemetry));
    if (runtime == NULL) return;
    telemetry->host_compile_total_us =
        runtime->result.host_compile_total_us;
    telemetry->host_callback_total_us =
        runtime->result.host_callback_total_us;
    telemetry->scripts_evaluated = runtime->result.scripts_evaluated;
    telemetry->dom_mutations = runtime->result.dom_mutations;
}

#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PSP_VALIDATION_LOG)
void script_runtime_dom_handle_counters(const ScriptRuntime *runtime,
                                        ScriptDomHandleCounters *counters)
{
    if (counters == NULL) return;
    memset(counters, 0, sizeof(*counters));
    if (runtime == NULL) return;
    const ScriptResult *result = &runtime->result;
    counters->live = result->dom_handle_slots_live;
    counters->peak = result->dom_handle_slots_peak;
    counters->capacity = result->dom_handle_slot_capacity;
    counters->growths = result->dom_handle_growths;
    counters->growth_refusals = result->dom_handle_growth_refusals;
    counters->exhaustions = result->dom_handle_exhaustions;
    counters->connected_releases = result->dom_handle_connected_releases;
    counters->connected_preserves = result->dom_handle_connected_preserves;
}
#endif

void script_runtime_preserve_first_error(const ScriptRuntime *runtime,
                                         ScriptResult *result)
{
    if (runtime == NULL || result == NULL) return;
    /* Preserve the first diagnostic text, but keep monotonic execution facts
       current.  Parser-stage recovery can call this after several failures;
       freezing these counters at the first error makes the retained snapshot
       contradict the loader metrics. */
    result->interrupted = result->interrupted || runtime->result.interrupted;
    if (runtime->result.scripts_evaluated > result->scripts_evaluated) {
        result->scripts_evaluated = runtime->result.scripts_evaluated;
    }
    if (runtime->result.scripts_failed > result->scripts_failed) {
        result->scripts_failed = runtime->result.scripts_failed;
    }
    if (result->error[0] != '\0' || runtime->result.error[0] == '\0') return;
    snprintf(result->error, sizeof(result->error), "%s",
             runtime->result.error);
    snprintf(result->error_source_context,
             sizeof(result->error_source_context), "%s",
             runtime->result.error_source_context);
}

static const char *form_submission_body_slot(bool native_dispatch)
{
    return native_dispatch ? "__tilefinchNativeSubmittedBody"
                           : "__tilefinchSubmittedBody";
}

void script_runtime_clear_form_submission_body(
    ScriptRuntime *runtime, bool native_dispatch)
{
    if (runtime == NULL) return;
    JSValue global = JS_GetGlobalObject(runtime->context);
    if (JS_SetPropertyStr(runtime->context, global,
                          form_submission_body_slot(native_dispatch),
                          JS_NULL) < 0)
        JS_FreeValue(runtime->context, JS_GetException(runtime->context));
    JS_FreeValue(runtime->context, global);
}

ScriptFormBodyTake script_runtime_take_form_submission_body(
    ScriptRuntime *runtime, bool native_dispatch, Budget *budget,
    size_t maximum_length,
    char **output, size_t *length)
{
    if (length != NULL) *length = 0;
    if (output != NULL) *output = NULL;
    if (runtime == NULL || budget == NULL || output == NULL)
        return SCRIPT_FORM_BODY_NONE;
    JSValue global = JS_GetGlobalObject(runtime->context);
    const char *slot = form_submission_body_slot(native_dispatch);
    JSValue body = JS_GetPropertyStr(runtime->context, global, slot);
    ScriptFormBodyTake taken = JS_IsNull(body) || JS_IsUndefined(body)
        ? SCRIPT_FORM_BODY_NONE : SCRIPT_FORM_BODY_REFUSED;
    if (JS_IsString(body) || JS_IsObject(body)) {
        size_t body_length = 0;
        bool binary = JS_IsObject(body);
        const char *bytes = binary
            ? (const char *) JS_GetArrayBuffer(runtime->context, &body_length, body)
            : JS_ToCStringLen(runtime->context, &body_length, body);
        char *copy = bytes != NULL && body_length <= maximum_length && body_length < SIZE_MAX
            ? budget_malloc_category(budget, BUDGET_CATEGORY_NAVIGATION,
                                     body_length + 1u)
            : NULL;
        if (copy != NULL) {
            memcpy(copy, bytes, body_length);
            copy[body_length] = '\0';
            *output = copy;
            if (length != NULL) *length = body_length;
            taken = binary ? SCRIPT_FORM_BODY_BINARY : SCRIPT_FORM_BODY_TAKEN;
        }
        if (bytes == NULL) JS_FreeValue(runtime->context, JS_GetException(runtime->context));
        else if (!binary) JS_FreeCString(runtime->context, bytes);
    }
    JS_FreeValue(runtime->context, body);
    if (JS_SetPropertyStr(runtime->context, global, slot, JS_NULL) < 0)
        JS_FreeValue(runtime->context, JS_GetException(runtime->context));
    JS_FreeValue(runtime->context, global);
    return taken;
}

bool script_runtime_take_form_submission(
    ScriptRuntime *runtime, lxb_dom_node_t **form,
    lxb_dom_node_t **submitter)
{
    if (form != NULL) *form = NULL;
    if (submitter != NULL) *submitter = NULL;
    if (runtime == NULL || form == NULL || submitter == NULL) return false;
    JSValue global = JS_GetGlobalObject(runtime->context);
    if (JS_IsException(global)) {
        JS_FreeValue(runtime->context, JS_GetException(runtime->context));
        return false;
    }
    JSValue queued = JS_GetPropertyStr(
        runtime->context, global, "__tilefinchSubmitted");
    bool pending = !JS_IsException(queued)
        && JS_ToBool(runtime->context, queued) > 0;
    if (JS_HasException(runtime->context)) {
        JS_FreeValue(runtime->context, JS_GetException(runtime->context));
    }
    JS_FreeValue(runtime->context, queued);
    if (!pending) {
        JS_FreeValue(runtime->context, global);
        return false;
    }
    JSValue form_value = JS_GetPropertyStr(
        runtime->context, global, "__tilefinchSubmittedFormHandle");
    JSValue submitter_value = JS_IsException(form_value)
        ? JS_UNDEFINED
        : JS_GetPropertyStr(runtime->context, global,
                            "__tilefinchSubmittedSubmitterHandle");
    int64_t form_handle = 0, submitter_handle = 0;
    bool converted = !JS_IsException(form_value)
        && !JS_IsException(submitter_value)
        && JS_ToInt64(runtime->context, &form_handle, form_value) == 0
        && JS_ToInt64(runtime->context, &submitter_handle, submitter_value) == 0;
    if (JS_HasException(runtime->context)) {
        JS_FreeValue(runtime->context, JS_GetException(runtime->context));
    }
    JS_FreeValue(runtime->context, form_value);
    JS_FreeValue(runtime->context, submitter_value);
    if (JS_SetPropertyStr(runtime->context, global, "__tilefinchSubmitted",
                          JS_FALSE) < 0 && JS_HasException(runtime->context)) {
        JS_FreeValue(runtime->context, JS_GetException(runtime->context));
    }
    if (JS_SetPropertyStr(runtime->context, global,
                          "__tilefinchSubmittedFormHandle",
                          JS_NewInt32(runtime->context, 0)) < 0
        && JS_HasException(runtime->context)) {
        JS_FreeValue(runtime->context, JS_GetException(runtime->context));
    }
    if (JS_SetPropertyStr(runtime->context, global,
                          "__tilefinchSubmittedSubmitterHandle",
                          JS_NewInt32(runtime->context, 0)) < 0
        && JS_HasException(runtime->context)) {
        JS_FreeValue(runtime->context, JS_GetException(runtime->context));
    }
    JS_FreeValue(runtime->context, global);
    runtime->result.form_submission_requested = false;
    if (!converted || form_handle <= 0) {
        script_runtime_clear_form_submission_body(runtime, false);
        return false;
    }
    JSValue form_handle_value = JS_NewInt64(
        runtime->context, form_handle);
    *form = js_rt_bridge_node_arg(
        runtime->context, &runtime->bridge, form_handle_value);
    JS_FreeValue(runtime->context, form_handle_value);
    if (submitter_handle > 0) {
        JSValue submitter_handle_value = JS_NewInt64(
            runtime->context, submitter_handle);
        *submitter = js_rt_bridge_node_arg(
            runtime->context, &runtime->bridge, submitter_handle_value);
        JS_FreeValue(runtime->context, submitter_handle_value);
    }
    if (*form == NULL) script_runtime_clear_form_submission_body(runtime, false);
    return *form != NULL;
}

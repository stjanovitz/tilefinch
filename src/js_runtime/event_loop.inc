/* Diagnostic (TILEFINCH_JS_TRAP_ALLOC_SIZE): print the JS interpreter
   stack when the allocator trap fires, so giant allocations can be
   attributed to page code.  Reenters the VM from inside an allocation;
   host-only, one-shot, best-effort. */
#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PSP_VALIDATION_LOG)
static void js_rt_dump_interpreter_stack(void *opaque)
{
    ScriptRuntime *runtime = opaque;
    if (runtime == NULL || runtime->context == NULL) return;
    JSContext *ctx = runtime->context;
    JS_ThrowInternalError(ctx, "tilefinch alloc trap");
    JSValue error = JS_GetException(ctx);
    JSValue stack = JS_GetPropertyStr(ctx, error, "stack");
    const char *text = JS_ToCString(ctx, stack);
    fprintf(stderr, "js-alloc-trap-js-stack:\n%s\n",
            text == NULL ? "<unavailable>" : text);
    if (text != NULL) JS_FreeCString(ctx, text);
    JS_FreeValue(ctx, stack);
    JS_FreeValue(ctx, error);
}
#endif

void js_rt_runtime_arm_watchdog(ScriptRuntime *runtime)
{
    /* Every entry into JavaScript starts here. Computed styles retained
       across entries are keyed on the host style generation instead
       (document_style_generation()), which the parser and native DOM
       writes between entries advance. */
    /* References dropped by the previous entry may be collectable now: let
       its first handle-table exhaustion collect again. */
    runtime->bridge.node_reclaim_gc_skip = 0;
    runtime->bridge.shadow_reclaim_gc_skip = 0;
    watchdog_finish_slice(&runtime->watchdog);
    runtime->watchdog.started_ms = monotonic_time_ms();
    runtime->watchdog.deadline_ms = runtime->timeout_ms
            > UINT64_MAX - runtime->watchdog.started_ms
        ? UINT64_MAX
        : runtime->watchdog.started_ms + runtime->timeout_ms;
    if (runtime->execution_deadline_cap_ms != 0u
        && runtime->watchdog.deadline_ms
               > runtime->execution_deadline_cap_ms) {
        runtime->watchdog.deadline_ms =
            runtime->execution_deadline_cap_ms;
    }
#if defined(CONFIG_EXECUTION_PROFILE)
    runtime->watchdog.next_profile_ms = runtime->watchdog.started_ms + 1000u;
#endif
    runtime->watchdog.polls = 0;
    runtime->watchdog.interrupted = false;
    runtime->watchdog.memory_exhausted = false;
    runtime->watchdog.pool = runtime->quickjs_pool;
    runtime->watchdog.pool_rejections_started =
        budget_quickjs_pool_rejection_count(runtime->quickjs_pool);
    runtime->watchdog.slice_started_ns = js_rt_monotonic_time_ns();
    runtime->watchdog.slice_work_units = 0;
    script_profile_enter(runtime);
}

void script_runtime_limit_execution_for_us(ScriptRuntime *runtime,
                                           uint64_t remaining_us)
{
    if (runtime == NULL) return;
    /* Round the absolute deadline up, not the start down. A whole-ms start
       (up to 0.999 ms early) let the watchdog stop the script before the
       caller's microsecond deadline, so the parser stage accounted just
       under its limit and left its time breaker closed. */
    uint64_t now_us = js_rt_monotonic_time_ns() / UINT64_C(1000);
    /* Zero is the public sentinel for "no cap", so an exhausted allowance
       is represented by the current nonzero monotonic instant. */
    if (remaining_us > UINT64_MAX - UINT64_C(999) - now_us) {
        runtime->execution_deadline_cap_ms = UINT64_MAX;
    } else {
        runtime->execution_deadline_cap_ms =
            (now_us + remaining_us + UINT64_C(999)) / UINT64_C(1000);
        if (runtime->execution_deadline_cap_ms == 0u) {
            runtime->execution_deadline_cap_ms = 1u;
        }
    }
}

void script_runtime_clear_execution_limit(ScriptRuntime *runtime)
{
    if (runtime != NULL) runtime->execution_deadline_cap_ms = 0u;
}

static uint64_t runtime_lazy_memory_failures(const ScriptRuntime *runtime)
{
    JSLazyFunctionStats stats;
    if (runtime == NULL || runtime->runtime == NULL) return 0;
    JS_GetLazyFunctionStats(runtime->runtime, &stats);
    return stats.memory_failures;
}

static bool runtime_job_exception_is_fatal(const ScriptRuntime *runtime)
{
    if (runtime == NULL) return true;
    /* Error text is author-controlled and result.interrupted describes the
       previous completed slice until js_rt_runtime_update_result() runs.  Only
       the watchdog stopping this job makes it fatal. An allocation refusal is
       an ordinary author exception here, as in a timer or a listener: the
       host judges the realm's memory at the task boundary
       (navigation_assess_script_memory), however the refusal surfaced. */
    return runtime->watchdog.interrupted;
}

static void runtime_record_author_job_exception(ScriptRuntime *runtime)
{
    js_rt_saturating_add_size(&runtime->result.uncaught_callback_errors, 1);
    snprintf(runtime->result.last_uncaught_callback_error,
             sizeof(runtime->result.last_uncaught_callback_error),
             "microtask: %s", runtime->result.error[0] == '\0'
                 ? "JavaScript exception" : runtime->result.error);
}

#ifdef TILEFINCH_PSP_VALIDATION_LOG
static void runtime_log_reentrant_checkpoint(ScriptRuntime *runtime)
{
    static unsigned logged;
    if (logged >= 6u) return;
    logged++;
    char message[400];
    int length = snprintf(message, sizeof(message),
                          "tilefinch-reentrant-checkpoint: skipped=%zu stack=",
                          runtime->reentrant_checkpoints_skipped);
    for (int level = 0; level < 16 && length > 0
         && (size_t) length < sizeof(message) - 2u; level++) {
        JSAtom atom = JS_GetScriptOrModuleName(runtime->context, level);
        if (atom == JS_ATOM_NULL) continue;
        const char *name = JS_AtomToCString(runtime->context, atom);
        JS_FreeAtom(runtime->context, atom);
        if (name == NULL) break;
        const char *base = strrchr(name, '/');
        length += snprintf(message + length, sizeof(message) - (size_t) length,
                           "%s<", base == NULL ? name : base + 1);
        JS_FreeCString(runtime->context, name);
    }
    tilefinch_platform_log_message(message);
}
#endif

static bool runtime_run_jobs_checkpoint(ScriptRuntime *runtime);

bool js_rt_runtime_run_jobs(ScriptRuntime *runtime)
{
#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
    js_rt_validation_cpu_enter(runtime, SCRIPT_RUNTIME_CPU_JOBS);
#endif
    unsigned ledger = work_ledger_enter(WORK_LEDGER_SCRIPT);
    unsigned split = script_split_enter(SCRIPT_SPLIT_JS);
    bool ok = runtime_run_jobs_checkpoint(runtime);
    script_split_leave(split);
    work_ledger_leave(ledger);
#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
    js_rt_validation_cpu_leave(runtime, SCRIPT_RUNTIME_CPU_JOBS);
#endif
    return ok;
}

static bool runtime_run_jobs_checkpoint(ScriptRuntime *runtime)
{
    /* HTML performs a microtask checkpoint only once the JavaScript
       execution context stack is empty. A host path reached from script
       (a synchronous layout callback, a nested dispatch) leaves queued jobs
       for the outer checkpoint: running them here executed chatgpt.com's
       deferred signal writes inside its own render. */
    if (JS_IsStackActive(runtime->runtime)) {
        js_rt_saturating_add_size(&runtime->reentrant_checkpoints_skipped, 1);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        if (!runtime->checkpoint_trace_suppressed)
            runtime_log_reentrant_checkpoint(runtime);
#endif
        return true;
    }
    /*
     * A full browser can usually drain a microtask checkpoint before the
     * next task.  On the PSP, a long promise chain can otherwise monopolize
     * the only thread long enough that its own timeout never gets a turn.
     * Bound each checkpoint; the next runtime tick continues the queue.
     */
    size_t work = 0;
    const bool trace_steps =
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        !runtime->checkpoint_trace_suppressed;
#else
        tilefinch_trace_runtime_steps();
#endif
    uint64_t checkpoint_begin_us = trace_steps
        ? tilefinch_platform_monotonic_time_us() : 0;
#ifdef TILEFINCH_SCRIPT_SPLIT
    /* Where the checkpoint's and its longest job's time went
       (script_split.h), for the record below. */
    ScriptSplitTotals split_begin = {0}, split_longest = {0};
    bool split_on = trace_steps && script_split_enabled();
    if (split_on) script_split_snapshot(&split_begin);
#endif
    size_t gc_collections_before = runtime->heap_collections;
    size_t promise_jobs = 0, continuations = 0;
    uint64_t promise_job_us = 0, promise_job_max_us = 0;
    uint64_t continuation_us = 0, continuation_max_us = 0;
    uint64_t recovery_us = 0;
    while (work < 64) {
#ifdef TILEFINCH_LIBRARY
        /* Like the existing 64-job boundary, leave jobs in the VM queue;
           no later task may pass an unfinished checkpoint. Only yield in
           the runtime pump, never midway through startup or nested input. */
        if (tf_turn && tf_turn->phase == TILEFINCH_PHASE_RUNTIME &&
            (JS_IsJobPending(runtime->runtime) || runtime->checkpoint_continuation_count) &&
            (tf_turn->report->stop != TILEFINCH_TURN_COMPLETE ||
             (work && !tf_turn_admit(TILEFINCH_PHASE_RUNTIME)))) break;
#endif
        if (!JS_IsJobPending(runtime->runtime)) {
            if (runtime->checkpoint_continuation_count == 0u) break;
            size_t slot = runtime->checkpoint_continuation_head;
            JSValue callback = runtime->checkpoint_continuations[slot];
            runtime->checkpoint_continuations[slot] = JS_UNDEFINED;
            runtime->checkpoint_continuation_head = (uint8_t) (
                (slot + 1u) % SCRIPT_CHECKPOINT_CONTINUATION_LIMIT);
            runtime->checkpoint_continuation_count--;
            uint64_t lazy_memory_failures_before =
                runtime_lazy_memory_failures(runtime);
            BudgetAllocationOwner previous_owner =
                document_allocation_owner_enter(runtime->document);
            uint64_t continuation_started_ns = trace_steps
                ? js_rt_monotonic_time_ns() : 0;
            script_profile_enter(runtime);
            if (runtime->profile != NULL) runtime->profile->phase = 2;
            JSValue value = JS_Call(
                runtime->context, callback, JS_UNDEFINED, 0, NULL);
            script_profile_leave(runtime);
            if (runtime->profile != NULL) runtime->profile->phase = 0;
            if (trace_steps) {
                uint64_t elapsed_us =
                    (js_rt_monotonic_time_ns() - continuation_started_ns)
                    / UINT64_C(1000);
                continuations++;
                continuation_us += elapsed_us;
                if (elapsed_us > continuation_max_us)
                    continuation_max_us = elapsed_us;
            }
            JS_FreeValue(runtime->context, callback);
            document_allocation_owner_leave(
                runtime->document, previous_owner);
            if (JS_IsException(value)) {
                JS_FreeValue(runtime->context, value);
                js_rt_record_exception(runtime->context, &runtime->result);
                bool fatal = runtime_job_exception_is_fatal(runtime);
                uint64_t recovery_started_ns = trace_steps
                    ? js_rt_monotonic_time_ns() : 0;
                js_lazy_webpack_recover_failure(runtime);
                if (trace_steps) {
                    recovery_us +=
                        (js_rt_monotonic_time_ns() - recovery_started_ns)
                        / UINT64_C(1000);
                }
                if (fatal) return false;
                /* Continuations are the remainder of a browser-dispatched
                   callback checkpoint.  An ordinary author exception has the
                   same containment boundary as a rejected promise job: report
                   it, then keep the realm usable for later tasks. */
                runtime_record_author_job_exception(runtime);
                work++;
                if (runtime_lazy_memory_failures(runtime)
                        != lazy_memory_failures_before) break;
                continue;
            }
            JS_FreeValue(runtime->context, value);
            uint64_t recovery_started_ns = trace_steps
                ? js_rt_monotonic_time_ns() : 0;
            js_lazy_webpack_recover_failure(runtime);
            if (trace_steps) {
                recovery_us +=
                    (js_rt_monotonic_time_ns() - recovery_started_ns)
                    / UINT64_C(1000);
            }
            work++;
            /* A Promise executor or a catch inside the continuation can turn
               the refused compile into a rejection and return normally; the
               queue behind it would retry the same compile (see below). */
            if (runtime_lazy_memory_failures(runtime)
                    != lazy_memory_failures_before) break;
            continue;
        }
        /* Short promise jobs may never hit the VM instruction interrupt.
           Keep their bounded drain cooperative too, without a new task or
           resetting the existing execution deadline. */
        if (!js_rt_runtime_native_checkpoint(runtime)) return false;
        JSContext *job_context = NULL;
        uint64_t started_ns = js_rt_monotonic_time_ns();
        size_t polls_before = runtime->watchdog.polls;
        uint64_t lazy_memory_failures_before =
            runtime_lazy_memory_failures(runtime);
        BudgetAllocationOwner previous_owner =
            document_allocation_owner_enter(runtime->document);
#ifdef TILEFINCH_SCRIPT_SPLIT
        ScriptSplitTotals split_job_before = {0};
        if (split_on) script_split_snapshot(&split_job_before);
#endif
        script_profile_enter(runtime);
        ScriptProfileJobSnapshot job_profile = script_profile_job_snapshot(runtime);
        if (runtime->profile != NULL) {
            runtime->profile->phase = 1;
            runtime->profile->job_begin_ns = started_ns;
        }
#ifdef CONFIG_TILEFINCH_EXECUTION_CENSUS
        uint32_t census_job = script_census_job_begin(started_ns / UINT64_C(1000));
#endif
        int executed = JS_ExecutePendingJob(runtime->runtime, &job_context);
#ifdef CONFIG_TILEFINCH_EXECUTION_CENSUS
        uint64_t census_end_us = census_job
            ? js_rt_monotonic_time_ns() / UINT64_C(1000) : 0;
#endif
        script_profile_leave(runtime);
        script_profile_job_finish(runtime, job_profile, started_ns);
        if (runtime->profile != NULL) runtime->profile->phase = 0;
        document_allocation_owner_leave(runtime->document, previous_owner);
        js_rt_runtime_record_host_callback(
            runtime, "<promise-job>", started_ns, polls_before);
        if (trace_steps) {
            uint64_t elapsed_us =
                (js_rt_monotonic_time_ns() - started_ns) / UINT64_C(1000);
            promise_jobs++;
            promise_job_us += elapsed_us;
#ifdef TILEFINCH_SCRIPT_SPLIT
            if (split_on && elapsed_us > promise_job_max_us) {
                ScriptSplitTotals split_job_after;
                script_split_snapshot(&split_job_after);
                script_split_difference(&split_job_after, &split_job_before,
                                        &split_longest);
            }
#endif
            if (elapsed_us > promise_job_max_us)
                promise_job_max_us = elapsed_us;
        }
#ifdef CONFIG_TILEFINCH_EXECUTION_CENSUS
        if (census_job) {
            /* Emit after the exact job timers close. Diagnostic output is
               host bookkeeping, not execution of the measured callback. */
            unsigned census_split = script_split_enter(SCRIPT_SPLIT_HOST);
            script_census_job_end(census_job, census_end_us);
            script_split_leave(census_split);
        }
#endif
        if (executed < 0) {
            js_rt_record_exception(job_context == NULL ? runtime->context
                                                 : job_context,
                             &runtime->result);
            bool fatal = runtime_job_exception_is_fatal(runtime);
            uint64_t recovery_started_ns = trace_steps
                ? js_rt_monotonic_time_ns() : 0;
            js_lazy_webpack_recover_failure(runtime);
            if (trace_steps) {
                recovery_us +=
                    (js_rt_monotonic_time_ns() - recovery_started_ns)
                    / UINT64_C(1000);
            }
            if (fatal) return false;
            /* A browser reports an exception thrown by an author microtask,
               then continues the checkpoint. It does not turn an optional
               resource event into a failed navigation. */
            runtime_record_author_job_exception(runtime);
        }
        work++;
        /* A function that could not compile for lack of memory stays
           uncompiled and threw uncatchably; inside a promise reaction that
           still becomes a rejection, and the reactions queued behind it
           call the same function and fail the same way: one refusal at the
           wall became 30-40 out-of-memory rejections in a replay. End the
           checkpoint here, as at the 64-job bound: the rest of the queue
           runs next turn, after the host's growth and collection have had
           their chance, instead of retrying at the same wall now. */
        if (runtime_lazy_memory_failures(runtime)
                != lazy_memory_failures_before) break;
    }
    if (runtime->heap_collections - gc_collections_before
            > runtime->gc_checkpoint_collections_max)
        runtime->gc_checkpoint_collections_max =
            runtime->heap_collections - gc_collections_before;
    js_rt_bridge_computed_style_release_records(&runtime->bridge);
    /* Task boundary: a WebAssembly runtime left idle by this task's
       operations is released here (see wasm_runtime_leave). */
    uint64_t wasm_release_started_ns = trace_steps
        ? js_rt_monotonic_time_ns() : 0;
    js_wasm_release_idle_runtime();
    if (trace_steps && (promise_jobs != 0u || continuations != 0u)) {
        uint64_t wasm_release_us =
            (js_rt_monotonic_time_ns() - wasm_release_started_ns)
            / UINT64_C(1000);
        uint64_t checkpoint_end_us = tilefinch_platform_monotonic_time_us();
        /* Keep short device checkpoints silent; wall endpoints let the
           analyzer assign costly ones to their containing event or advance.
           Sum/max distinguish many cheap jobs from one indivisible job. */
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        if (checkpoint_end_us - checkpoint_begin_us >= 1000u)
#endif
        {
            char message[320 + 2u * (SCRIPT_SPLIT_FORMAT_BYTES + 16u)];
            int written = snprintf(message, 320,
                "runtime-checkpoint promise=%zu/%llu/%llu "
                "continuation=%zu/%llu/%llu recovery=%llu wasm-release=%llu "
                "begin-us=%llu end-us=%llu pending=%d",
                promise_jobs, (unsigned long long) promise_job_us,
                (unsigned long long) promise_job_max_us,
                continuations, (unsigned long long) continuation_us,
                (unsigned long long) continuation_max_us,
                (unsigned long long) recovery_us,
                (unsigned long long) wasm_release_us,
                (unsigned long long) checkpoint_begin_us,
                (unsigned long long) checkpoint_end_us,
                JS_IsJobPending(runtime->runtime)
                    || runtime->checkpoint_continuation_count != 0u);
#ifdef TILEFINCH_SCRIPT_SPLIT
            if (split_on && written > 0 && written < 320) {
                ScriptSplitTotals split_end, split_all;
                char all[SCRIPT_SPLIT_FORMAT_BYTES];
                char longest[SCRIPT_SPLIT_FORMAT_BYTES];
                script_split_snapshot(&split_end);
                script_split_difference(&split_end, &split_begin, &split_all);
                (void) script_split_format(&split_all, all, sizeof(all));
                (void) script_split_format(&split_longest, longest,
                                           sizeof(longest));
                snprintf(message + written, sizeof(message) - (size_t) written,
                         " split={%s} longest-split={%s}", all, longest);
            }
#else
            (void) written;
#endif
            tilefinch_platform_log_message(message);
        }
    }
    return true;
}

bool js_rt_runtime_checkpoint_pending(const ScriptRuntime *runtime)
{
    return runtime != NULL
        && (JS_IsJobPending(runtime->runtime)
            || runtime->checkpoint_continuation_count != 0u);
}

bool script_runtime_has_pending_startup_scripts(ScriptRuntime *runtime)
{
    return runtime != NULL
        && (runtime->bridge.dynamic_script_count != 0u
            || js_rt_runtime_checkpoint_pending(runtime)
            || js_rt_dynamic_classic_continuation_pending(runtime));
}

bool script_runtime_message_dispatch_ready(ScriptRuntime *runtime)
{
    return runtime != NULL
        && !js_rt_runtime_checkpoint_pending(runtime)
        && !js_rt_dynamic_classic_continuation_pending(runtime);
}

bool script_runtime_has_pending_author_work(ScriptRuntime *runtime)
{
    /* Do not use result.pending_tasks here. That diagnostic also counts an
       open EventSource, WebSocket, or multiplayer channel, none of which has
       a finite quiescent state. A timer is deliberately conservative: it may
       be the page's bounded delayed hydration root. */
    return runtime != NULL
        && (runtime->image_load_pending != 0u
            || runtime->pending_timer_tasks != 0u
            || runtime->pending_network_tasks != 0u
            || runtime->bridge.async_fetch_count != 0u
            || script_runtime_has_pending_startup_scripts(runtime)
            || runtime->fullscreen_exit_pending
            || runtime->page_visibility_queue_count != 0u
            || runtime->viewport_resize_phase != 0u
            || js_rt_media_capture_event_pending(runtime));
}


static uint64_t callback_observation_threshold(const ScriptRuntime *runtime)
{
    return runtime == NULL
           || runtime->bridge.execution_policy.slow_callback_threshold_us == 0
        ? SCRIPT_DEFAULT_SLOW_DEPENDENCY_US
        : runtime->bridge.execution_policy.slow_callback_threshold_us;
}

/* Designated so each name sits at its enum slot whatever the order; the
   size check below catches an enum entry appended without a name, and
   runtime_capture_host_callbacks() refuses a NULL gap left in the middle. */
static const char *const runtime_host_callback_names[] = {
    [SCRIPT_HOST_REFRESH_NAMED_PROPERTIES] = "__tilefinchRefreshNamedProperties",
    [SCRIPT_HOST_PARSER_MUTATION_CHECKPOINT] = "__tilefinchParserMutationCheckpoint",
    [SCRIPT_HOST_RECEIVE_MESSAGE] = "__tilefinchReceiveMessage",
    [SCRIPT_HOST_RECEIVE_KEY_MESSAGE] = "__tilefinchReceiveKeyMessage",
    [SCRIPT_HOST_SET_FRAME_WINDOW_STATE] = "__tilefinchSetFrameWindowState",
    [SCRIPT_HOST_INTERSECTION_RECHECK] = "__tilefinchIntersectionRecheck",
    [SCRIPT_HOST_MEDIA_RECHECK] = "__tilefinchMediaRecheck",
    [SCRIPT_HOST_RECORD_RESOURCE_TIMING] = "__tilefinchRecordResourceTiming",
    [SCRIPT_HOST_RECORD_NAVIGATION_TIMING] = "__tilefinchRecordNavigationTiming",
    [SCRIPT_HOST_DELIVER_NETWORK] = "__tilefinchDeliverNetwork",
    [SCRIPT_HOST_PUMP_TIMERS] = "__tilefinchPumpTimers",
    [SCRIPT_HOST_SCHEDULER_SNAPSHOT] = "__tilefinchSchedulerSnapshot",
    [SCRIPT_HOST_COMMIT_SAME_DOCUMENT] = "__tilefinchCommitSameDocument",
    [SCRIPT_HOST_RESTORE_SAME_DOCUMENT] = "__tilefinchRestoreSameDocument",
    [SCRIPT_HOST_UPDATE_GAMEPAD] = "__tilefinchUpdateGamepad",
    [SCRIPT_HOST_APPLY_PAGE_SCROLL] = "__tilefinchApplyPageScroll",
    [SCRIPT_HOST_FLUSH_PAGE_SCROLL] = "__tilefinchFlushPageScroll",
    [SCRIPT_HOST_DISPATCH_AT] = "__tilefinchDispatchAt",
    [SCRIPT_HOST_DISPATCH_HANDLE] = "__tilefinchDispatchHandle",
    [SCRIPT_HOST_DISPATCH_ACTIVATION_HANDLE] = "__tilefinchDispatchActivationHandle",
    [SCRIPT_HOST_DISPATCH_INPUT_HANDLE] = "__tilefinchDispatchInputHandle",
    [SCRIPT_HOST_DISPATCH_SUBMIT_HANDLE] = "__tilefinchDispatchSubmitHandle",
    [SCRIPT_HOST_DISPATCH_DOM_CONTENT_LOADED] = "__tilefinchDispatchDOMContentLoaded",
    [SCRIPT_HOST_MEDIA_STATE_FOR] = "__tilefinchMediaStateFor",
    [SCRIPT_HOST_APPLY_PAGE_VISIBILITY] = "__tilefinchApplyPageVisibility",
    [SCRIPT_HOST_EXIT_FULLSCREEN] = "__tilefinchExitFullscreenFromHost",
    [SCRIPT_HOST_WRAP_NODE] = "__tilefinchWrap",
    [SCRIPT_HOST_RETIRE_NATIVE_NODE_STATE] = "__tilefinchRetireNativeNodeState",
    [SCRIPT_HOST_HOLD_EVENT_STATE] = "__tilefinchHoldEventState",
    [SCRIPT_HOST_RELEASE_EVENT_HOLDERS] = "__tilefinchReleaseEventHolders",
    [SCRIPT_HOST_PERMISSIONS_CHANGED] = "__tilefinchPermissionsChanged",
    [SCRIPT_HOST_SELECTED_FILE] = "__tilefinchSelectedFile",
#ifdef TILEFINCH_WINDOW_ACTIONS
    [SCRIPT_HOST_BEFORE_UNLOAD] = "__tilefinchBeforeUnload",
#endif
    [SCRIPT_HOST_POST_PARENT_MESSAGE] = "__tilefinchPostParentMessage",
    [SCRIPT_HOST_POST_TOP_MESSAGE] = "__tilefinchPostTopMessage"
};
_Static_assert(sizeof(runtime_host_callback_names)
                   / sizeof(runtime_host_callback_names[0])
               == SCRIPT_HOST_CALLBACK_COUNT,
               "every ScriptHostCallback needs a global name");
_Static_assert(SCRIPT_HOST_POST_TOP_MESSAGE == SCRIPT_HOST_POST_PARENT_MESSAGE + 1
               && SCRIPT_HOST_POST_TOP_MESSAGE + 1 == SCRIPT_HOST_CALLBACK_COUNT,
               "the ancestor senders close the table");

static bool runtime_capture_host_callbacks(ScriptRuntime *runtime,
                                           JSValueConst global)
{
    if (runtime == NULL || runtime->context == NULL) return false;
    for (size_t i = 0; i < SCRIPT_HOST_CALLBACK_COUNT; i++) {
        if (runtime_host_callback_names[i] == NULL) return false;
        JSValue function = JS_GetPropertyStr(
            runtime->context, global, runtime_host_callback_names[i]);
        if (!JS_IsFunction(runtime->context, function)) {
            JS_FreeValue(runtime->context, function);
            return false;
        }
        runtime->host_callbacks[i] = function;
        if (i == SCRIPT_HOST_RECEIVE_KEY_MESSAGE
            || i >= SCRIPT_HOST_SELECTED_FILE) {
            JSAtom atom = JS_NewAtom(
                runtime->context, runtime_host_callback_names[i]);
            if (atom == JS_ATOM_NULL) return false;
            bool removed = JS_DeleteProperty(runtime->context, global,
                                             atom, 0) > 0;
            JS_FreeAtom(runtime->context, atom);
            if (!removed) return false;
        }
    }
    runtime->host_global = JS_DupValue(runtime->context, global);
    return true;
}

void js_rt_runtime_record_host_callback(ScriptRuntime *runtime,
                                        const char *name,
                                        uint64_t started_ns,
                                        size_t polls_before)
{
    if (runtime == NULL) return;
    uint64_t finished_ns = js_rt_monotonic_time_ns();
    uint64_t elapsed_us = finished_ns >= started_ns
        ? (finished_ns - started_ns) / UINT64_C(1000) : 0;
    js_rt_saturating_add_size(&runtime->result.host_callback_calls, 1);
    js_rt_saturating_add_u64(&runtime->result.host_callback_total_us, elapsed_us);
    if (runtime->watchdog.polls != polls_before) {
        js_rt_saturating_add_size(
            &runtime->result.host_callback_calls_with_interrupt_polls, 1);
        return;
    }
    if (elapsed_us > runtime->result.max_nonpreemptible_callback_us) {
        runtime->result.max_nonpreemptible_callback_us = elapsed_us;
        snprintf(runtime->result.max_nonpreemptible_callback_name,
                 sizeof(runtime->result.max_nonpreemptible_callback_name),
                 "%s", name == NULL ? "<callback>" : name);
    }
    if (elapsed_us > callback_observation_threshold(runtime)) {
        js_rt_saturating_add_size(
            &runtime->result.nonpreemptible_callback_count, 1);
    }
}

static bool runtime_call_host(ScriptRuntime *runtime,
                              ScriptHostCallback callback,
                              int argc, JSValueConst *argv,
                              JSValue *returned)
{
    if (runtime == NULL || callback < 0
        || callback >= SCRIPT_HOST_CALLBACK_COUNT) return false;
    const char *name = runtime_host_callback_names[callback];
    BudgetAllocationOwner previous_owner =
        document_allocation_owner_enter(runtime->document);
    JSValueConst function = runtime->host_callbacks[callback];
    JSValue value;
    if (JS_IsFunction(runtime->context, function)) {
        uint64_t started_ns = js_rt_monotonic_time_ns();
        size_t polls_before = runtime->watchdog.polls;
        /* The timer pump's caller knows whether it runs a task; a
           scheduler snapshot is bookkeeping. Everything else runs script. */
        unsigned ledger = callback == SCRIPT_HOST_PUMP_TIMERS
                || callback == SCRIPT_HOST_SCHEDULER_SNAPSHOT
            ? WORK_LEDGER_KIND_COUNT : work_ledger_enter(WORK_LEDGER_SCRIPT);
        unsigned split = ledger == WORK_LEDGER_KIND_COUNT
            ? SCRIPT_SPLIT_KIND_COUNT + 1u : script_split_enter(SCRIPT_SPLIT_JS);
        script_profile_enter(runtime);
        value = JS_Call(runtime->context, function, runtime->host_global,
                        argc, argv);
        script_profile_leave(runtime);
        script_split_leave(split);
        work_ledger_leave(ledger);
        js_rt_runtime_record_host_callback(runtime, name, started_ns,
                                     polls_before);
    } else {
        value = JS_ThrowTypeError(runtime->context, "%s is not callable",
                                  name);
    }
    if (JS_IsException(value)) {
        JS_FreeValue(runtime->context, value);
        js_rt_record_exception(runtime->context, &runtime->result);
        js_lazy_webpack_recover_failure(runtime);
        document_allocation_owner_leave(runtime->document, previous_owner);
        return false;
    }
    if (returned != NULL) *returned = value;
    else JS_FreeValue(runtime->context, value);
    js_lazy_webpack_recover_failure(runtime);
    document_allocation_owner_leave(runtime->document, previous_owner);
    return true;
}

static bool runtime_call_captured(ScriptRuntime *runtime,
                                  JSValueConst function,
                                  const char *diagnostic_name,
                                  int argc, JSValueConst *argv,
                                  JSValue *returned);

static bool runtime_dispatch_viewport_resize(ScriptRuntime *runtime, bool visual)
{
    if (JS_IsUndefined(runtime->viewport_resize_dispatch)) {
        /* Private, first-use code: eager bootstrap closures tip the small
           parser realms over their unchanged heap limit. Captured objects
           and dispatchers cannot be replaced by author globals. */
        static const char source[] =
            "(function(visual,vp,dispatch,dispatchVp,EventCtor,trusted){"
            "const event=trusted(new EventCtor('resize'));"
            "if(!visual){dispatch(event);return;}"
            "dispatchVp(vp,event,null,null,()=>{"
            "const handler=vp.onresize;if(typeof handler!=='function')return;"
            "try{__tilefinchRunTask('visual-viewport-handler:resize',handler,vp,[event]);}"
            "catch(error){__tilefinchReportUncaught(error,'visualViewport resize');}"
            "});"
            "})";
        JSValue function = JS_Eval(runtime->context, source, sizeof(source) - 1u,
                                   "<viewport-resize>",
                                   JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_TRUSTED);
        if (JS_IsException(function)) {
            js_rt_record_exception(runtime->context, &runtime->result);
            return false;
        }
        runtime->viewport_resize_dispatch = function;
    }
    JSValue arguments[] = {JS_NewBool(runtime->context, visual), runtime->host_visual_viewport,
        runtime->host_window_dispatch, runtime->host_viewport_dispatch,
        runtime->host_event_constructor, runtime->host_trusted_event};
    return runtime_call_captured(runtime, runtime->viewport_resize_dispatch,
        "viewport resize", 6, arguments, NULL);
}

static bool gamepad_state_equal(const TilefinchGamepadState *left,
                                const TilefinchGamepadState *right)
{
    if (left == NULL || right == NULL
        || left->connected != right->connected
        || left->buttons != right->buttons
        || left->timestamp_ms != right->timestamp_ms) return false;
    for (size_t i = 0; i < TILEFINCH_GAMEPAD_AXIS_COUNT; i++) {
        if (left->axes[i] != right->axes[i]) return false;
    }
    return true;
}

bool script_runtime_set_gamepad_state(
    ScriptRuntime *runtime, const TilefinchGamepadState *state)
{
    if (runtime == NULL || runtime->context == NULL || state == NULL)
        return false;
    if (runtime->gamepad_state_valid
        && gamepad_state_equal(&runtime->gamepad_state, state)) return true;

    JSValue arguments[5] = {
        JS_NewBool(runtime->context, state->connected),
        JS_NewUint32(runtime->context, state->buttons),
        JS_NewInt32(runtime->context, state->axes[0]),
        JS_NewInt32(runtime->context, state->axes[1]),
        JS_NewFloat64(runtime->context, (double) state->timestamp_ms)
    };
    bool ok = runtime_call_host(runtime, SCRIPT_HOST_UPDATE_GAMEPAD,
                                5, arguments, NULL);
    for (size_t i = 0; i < sizeof(arguments) / sizeof(arguments[0]); i++)
        JS_FreeValue(runtime->context, arguments[i]);
    if (!ok) return false;
    runtime->gamepad_state = *state;
    runtime->gamepad_state_valid = true;
    return true;
}

bool script_runtime_refresh_named_properties(ScriptRuntime *runtime)
{
    if (runtime == NULL || runtime->context == NULL) return false;
    return runtime_call_host(runtime, SCRIPT_HOST_REFRESH_NAMED_PROPERTIES,
                        0, NULL, NULL);
}

static bool runtime_parser_insertion_append(ScriptRuntime *runtime,
                                            JSValue batch, uint32_t *at,
                                            lxb_dom_node_t *const nodes[4])
{
    for (size_t k = 0; k < 4; k++) {
        int64_t handle = nodes[k] == NULL ? 0
            : js_rt_bridge_register_node(&runtime->bridge, nodes[k]);
        if (js_rt_define_index(runtime->context, batch, (*at)++,
                                 JS_NewInt64(runtime->context, handle)) < 0)
            return false;
    }
    return true;
}

/* Flatten the parser-insertion journal into [parent, node, previous, next]
   handle quadruples (0 for an absent or unregistrable node) and empty it.
   Each coalesced root {parent, first} follows as one quadruple per child of
   its run while the expansion stays within the journal limit; past that, as
   the parent reported as added (the document's element for the document),
   which a subtree scan still covers. */
static JSValue runtime_parser_insertion_batch(ScriptRuntime *runtime,
                                              PocDocument *document)
{
    JSContext *context = runtime->context;
    DocumentParserInsertionJournal *journal = &document->parser_insertions;
    JSValue batch = JS_NewArray(context);
    if (JS_IsException(batch)) return batch;
    uint32_t at = 0;
    bool ok = true;
    for (size_t i = 0; ok && i < journal->count; i++) {
        const DocumentParserInsertion *entry = &journal->entries[i];
        lxb_dom_node_t *const nodes[4] = {
            entry->parent, entry->node, entry->previous, entry->next
        };
        ok = runtime_parser_insertion_append(runtime, batch, &at, nodes);
    }
    size_t expansion = DOCUMENT_PARSER_INSERTION_LIMIT;
    for (size_t i = 0; ok && i < journal->root_count; i++) {
        lxb_dom_node_t *parent = journal->roots[i].parent;
        lxb_dom_node_t *first = journal->roots[i].first;
        size_t run = 0;
        for (lxb_dom_node_t *child = first;
             child != NULL && child->parent == parent && run <= expansion;
             child = child->next) run++;
        if (first != NULL && first->parent == parent && run <= expansion) {
            expansion -= run;
            for (lxb_dom_node_t *child = first; ok && run-- > 0;
                 child = child->next) {
                lxb_dom_node_t *const nodes[4] = {
                    parent, child, child->prev, child->next
                };
                ok = runtime_parser_insertion_append(
                    runtime, batch, &at, nodes);
            }
            continue;
        }
        lxb_dom_node_t *added = parent;
        if (parent != NULL && parent->type == LXB_DOM_NODE_TYPE_DOCUMENT) {
            added = lxb_dom_interface_node(
                lxb_dom_interface_document(parent)->element);
        }
        lxb_dom_node_t *const nodes[4] = { parent, added, NULL, NULL };
        ok = runtime_parser_insertion_append(runtime, batch, &at, nodes);
    }
    document_parser_insertions_clear(document);
    if (!ok || js_rt_define_field(context, batch, "coalesced",
                                 JS_NewInt64(context,
                                             (int64_t) journal->coalesced))
                   < 0) {
        JS_FreeValue(context, batch);
        return JS_EXCEPTION;
    }
    return batch;
}

bool script_runtime_parser_mutation_checkpoint(ScriptRuntime *runtime)
{
    if (runtime == NULL || runtime->context == NULL) return false;
    /* With nothing journaled (no observer armed it, or the parser inserted
       nothing) the checkpoint is only the microtask checkpoint. */
    if (document_parser_insertions_pending(runtime->document)) {
        BudgetAllocationOwner previous_owner =
            document_allocation_owner_enter(runtime->document);
        JSValue batch = runtime_parser_insertion_batch(
            runtime, runtime->document);
        document_allocation_owner_leave(runtime->document, previous_owner);
        if (JS_IsException(batch)) {
            js_rt_record_exception(runtime->context, &runtime->result);
            return false;
        }
        bool delivered = runtime_call_host(
            runtime, SCRIPT_HOST_PARSER_MUTATION_CHECKPOINT, 1,
            (JSValueConst *) &batch, NULL);
        JS_FreeValue(runtime->context, batch);
        if (!delivered) return false;
    }
    return js_rt_runtime_run_jobs(runtime);
}

static bool runtime_call_captured(ScriptRuntime *runtime,
                                  JSValueConst function,
                                  const char *diagnostic_name,
                                  int argc, JSValueConst *argv,
                                  JSValue *returned)
{
    if (runtime == NULL || runtime->context == NULL
        || !JS_IsFunction(runtime->context, function)) return false;
    BudgetAllocationOwner previous_owner =
        document_allocation_owner_enter(runtime->document);
    JSValue global = JS_GetGlobalObject(runtime->context);
    uint64_t started_ns = js_rt_monotonic_time_ns();
    size_t polls_before = runtime->watchdog.polls;
    unsigned ledger = work_ledger_enter(WORK_LEDGER_SCRIPT);
    unsigned split = script_split_enter(SCRIPT_SPLIT_JS);
    script_profile_enter(runtime);
    JSValue value = JS_Call(runtime->context, function, global, argc, argv);
    script_profile_leave(runtime);
    script_split_leave(split);
    work_ledger_leave(ledger);
    js_rt_runtime_record_host_callback(runtime, diagnostic_name, started_ns,
                                 polls_before);
    JS_FreeValue(runtime->context, global);
    if (JS_IsException(value)) {
        JS_FreeValue(runtime->context, value);
        js_rt_record_exception(runtime->context, &runtime->result);
        js_lazy_webpack_recover_failure(runtime);
        document_allocation_owner_leave(runtime->document, previous_owner);
        return false;
    }
    if (returned != NULL) *returned = value;
    else JS_FreeValue(runtime->context, value);
    js_lazy_webpack_recover_failure(runtime);
    document_allocation_owner_leave(runtime->document, previous_owner);
    return true;
}

void script_runtime_watch_frame_sources(ScriptRuntime *runtime,
                                        ScriptFrameSourceCallback callback)
{
    if (runtime != NULL && runtime->bridge.post_message != NULL)
        runtime->bridge.frame_source_changed = callback;
}

bool script_runtime_configure_messaging(
    ScriptRuntime *runtime, bool child_context, bool parent_same_origin,
    bool child_opaque_origin, bool top_is_parent,
    ScriptPostMessageCallback callback, void *opaque)
{
    if (runtime == NULL || callback == NULL) return false;
    if (!child_context) {
        /* Once a realm has exposed child WindowProxy globals, treating it as
           a top-level realm again would reopen top-level-only host bindings. */
        if (runtime->document_scope
            == SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME) return false;
        runtime->bridge.post_message = callback;
        runtime->bridge.post_message_opaque = opaque;
        runtime->bridge.frame_source_changed = NULL;
        return true;
    }

    /* The scope transition is deliberately irreversible, including when the
       fallible JavaScript setup below fails. Clear both host surfaces before
       child globals become observable; a failed setup must never leave the
       new callback opaque callable by partially-installed author objects. */
    runtime->bridge.post_message = NULL;
    runtime->bridge.post_message_opaque = NULL;
    runtime->bridge.frame_source_changed = NULL;
    runtime->bridge.opaque_origin = runtime->bridge.opaque_origin
                                    || child_opaque_origin;
    runtime->document_scope = SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME;
    /* Lab and validation builds record where a child frame posted a
       {event:'reject'} message to its parent, for the frame capability
       trace (navigation_collect_frame_capability_trace). Shipping builds
       leave the page's message alone. */
#if defined(TILEFINCH_NO_TRACE) && !defined(TILEFINCH_PSP_VALIDATION_LOG)
#define CHILD_REJECT_STACK_CAPTURE ""
#else
#define CHILD_REJECT_STACK_CAPTURE                                           \
    "if(data&&data.event==='reject')globalThis.__tilefinchLastRejectStack="  \
    "String(new Error('frame reject').stack||'');"
#endif
    static const char same_origin_child_setup[] =
        "(()=>{globalThis.__tilefinchTaskRealm='child';const topIsParent=!!globalThis.__tilefinchTopIsParent,postParent=__tilefinchPostParentMessage,postTop=__tilefinchPostTopMessage;delete globalThis.__tilefinchTopIsParent;"
        "const makeAncestor=(send,parentOf,topOf)=>{let windowProxy;const target={};Object.defineProperties(target,{"
        "postMessage:{enumerable:true,configurable:true,writable:true,value:send},"
        "window:{enumerable:true,configurable:true,get:()=>windowProxy},self:{enumerable:true,configurable:true,get:()=>windowProxy},"
        "frames:{enumerable:true,configurable:true,get:()=>windowProxy},parent:{enumerable:true,configurable:true,get:parentOf},"
        "top:{enumerable:true,configurable:true,get:topOf},closed:{enumerable:true,configurable:true,get:()=>false},"
        "length:{enumerable:true,configurable:true,get:()=>0},opener:{enumerable:true,configurable:true,get:()=>null},"
        "focus:{enumerable:true,configurable:true,writable:true,value:function focus(){}},"
        "blur:{enumerable:true,configurable:true,writable:true,value:function blur(){}},"
        "close:{enumerable:true,configurable:true,writable:true,value:function close(){}}});"
        "Object.defineProperty(target,Symbol.toStringTag,{configurable:true,value:'Window'});windowProxy=target;return target};"
        "const parentSend=function postMessage(data,targetOrigin='/'){"
        CHILD_REJECT_STACK_CAPTURE
        "postParent(data,targetOrigin,arguments.length)};let parentWindow,topWindow;"
        "if(topIsParent){parentWindow=makeAncestor(parentSend,()=>parentWindow,()=>parentWindow);topWindow=parentWindow}"
        "else{topWindow=makeAncestor(function postMessage(data,targetOrigin='/'){postTop(data,targetOrigin,arguments.length)},()=>topWindow,()=>topWindow);"
        "parentWindow=makeAncestor(parentSend,()=>topWindow,()=>topWindow)}globalThis.parent=parentWindow;globalThis.top=topWindow;Object.defineProperty(globalThis,'opener',"
        "{value:null,writable:false,configurable:false});})();";
    static const char cross_origin_child_setup[] =
        "(()=>{globalThis.__tilefinchTaskRealm='child';const topIsParent=!!globalThis.__tilefinchTopIsParent,postParent=__tilefinchPostParentMessage,postTop=__tilefinchPostTopMessage;delete globalThis.__tilefinchTopIsParent;"
        "const makeAncestor=(send,parentOf,topOf)=>{let windowProxy;const target={};const denied=()=>{throw new DOMException("
        "'Blocked cross-origin Window access','SecurityError')};Object.defineProperties(target,{"
        "postMessage:{enumerable:true,configurable:false,get:()=>send,set:denied},"
        "window:{enumerable:true,configurable:false,get:()=>windowProxy},self:{enumerable:true,configurable:false,get:()=>windowProxy},"
        "frames:{enumerable:true,configurable:false,get:()=>windowProxy},parent:{enumerable:true,configurable:false,get:parentOf},"
        "top:{enumerable:true,configurable:false,get:topOf},closed:{enumerable:true,configurable:false,get:()=>false},"
        "length:{enumerable:true,configurable:false,get:()=>0},opener:{enumerable:true,configurable:false,get:()=>null},"
        "focus:{enumerable:true,configurable:false,get:()=>function focus(){},set:denied},"
        "blur:{enumerable:true,configurable:false,get:()=>function blur(){},set:denied},"
        "close:{enumerable:true,configurable:false,get:()=>function close(){},set:denied}});"
        "Object.defineProperty(target,Symbol.toStringTag,{configurable:false,value:'Window'});"
        "windowProxy=new Proxy(target,{get:(object,key,receiver)=>Reflect.has(object,key)?Reflect.get(object,key,receiver):denied(),"
        "set:(object,key,value,receiver)=>Reflect.has(object,key)?Reflect.set(object,key,value,receiver):denied()});return windowProxy};"
        "const send=function postMessage(data,targetOrigin='/'){"
        CHILD_REJECT_STACK_CAPTURE
        "postParent(data,targetOrigin,arguments.length);};let parentWindow,topWindow;"
        "if(topIsParent){parentWindow=makeAncestor(send,()=>parentWindow,()=>parentWindow);topWindow=parentWindow}"
        "else{topWindow=makeAncestor(function postMessage(data,targetOrigin='/'){postTop(data,targetOrigin,arguments.length)},()=>topWindow,()=>topWindow);"
        "parentWindow=makeAncestor(send,()=>topWindow,()=>topWindow)}globalThis.parent=parentWindow;globalThis.top=topWindow;"
        "Object.defineProperty(globalThis,'opener',{value:null,writable:false,"
        "configurable:false});})();";
#undef CHILD_REJECT_STACK_CAPTURE
    const char *child_setup = parent_same_origin
        ? same_origin_child_setup : cross_origin_child_setup;
    size_t child_setup_length = parent_same_origin
        ? sizeof(same_origin_child_setup) - 1
        : sizeof(cross_origin_child_setup) - 1;
    JSValue global = JS_GetGlobalObject(runtime->context);
    bool top_state_ok = JS_SetPropertyStr(
        runtime->context, global, "__tilefinchTopIsParent",
        JS_NewBool(runtime->context, top_is_parent)) >= 0;
    /* The set-up takes the parent and top senders runtime creation
       captured (runtime_capture_host_callbacks) from their old names for
       its own evaluation only. Only TRUE counts: a page-owned
       non-configurable name would hand the set-up the page's value. */
    for (int i = SCRIPT_HOST_POST_PARENT_MESSAGE;
         top_state_ok && i <= SCRIPT_HOST_POST_TOP_MESSAGE; i++)
        top_state_ok = JS_DefinePropertyValueStr(
            runtime->context, global, runtime_host_callback_names[i],
            JS_DupValue(runtime->context, runtime->host_callbacks[i]),
            JS_PROP_CONFIGURABLE) > 0;
    bool ok = top_state_ok;
    if (ok) {
        js_rt_runtime_arm_watchdog(runtime);
        /* The messaging set-up below is the browser's code: what it
           defines (parent, top) is the browser's binding, not a page's
           replacement. */
        ok = js_rt_evaluate_browser_source(
            runtime->context, child_setup, child_setup_length,
            "<frame-messaging>", &runtime->result);
    }
    for (int i = SCRIPT_HOST_POST_PARENT_MESSAGE;
         i <= SCRIPT_HOST_POST_TOP_MESSAGE; i++) {
        JSAtom sender = JS_NewAtom(runtime->context,
                                   runtime_host_callback_names[i]);
        bool removed = sender != JS_ATOM_NULL
            && JS_DeleteProperty(runtime->context, global, sender, 0) > 0;
        if (sender != JS_ATOM_NULL) JS_FreeAtom(runtime->context, sender);
        ok = ok && removed;
    }
    JS_FreeValue(runtime->context, global);
    if (!top_state_ok) {
        js_rt_record_exception(runtime->context, &runtime->result);
        runtime->result.success = false;
        return false;
    }
    if (ok) ok = js_rt_runtime_run_jobs(runtime);
    if (ok && child_opaque_origin) {
        static const char opaque_setup[] =
            "(()=>{globalThis.__tilefinchMarkLocationOpaque?.();"
            "Object.defineProperty(globalThis,'origin',{value:'null',"
            "writable:false,configurable:false});"
            "const denyStorage=()=>{throw new DOMException('Opaque origin',"
            "'SecurityError')};"
            "Object.defineProperty(globalThis,'localStorage',{get:denyStorage,"
            "configurable:false});"
            "Object.defineProperty(globalThis,'sessionStorage',{get:denyStorage,"
            "configurable:false});"
            "try{Object.defineProperty(document,'domain',{get(){return ''},"
            "set(){throw new DOMException('Opaque origin','SecurityError')},"
            "configurable:false})}catch(_){}})();";
        ok = js_rt_evaluate_browser_source(
            runtime->context, opaque_setup, sizeof(opaque_setup) - 1,
            "<frame-opaque-origin>", &runtime->result);
        if (ok) ok = js_rt_runtime_run_jobs(runtime);
    }
    if (ok) {
        runtime->bridge.post_message = callback;
        runtime->bridge.post_message_opaque = opaque;
    }
    runtime->result.success = ok;
    return ok;
}

bool script_runtime_origin_is_opaque(const ScriptRuntime *runtime)
{
    return runtime != NULL && runtime->bridge.opaque_origin;
}

void script_runtime_relocate_messaging_opaque(ScriptRuntime *runtime,
                                              void *opaque)
{
    if (runtime == NULL || runtime->bridge.post_message == NULL) return;
    runtime->bridge.post_message_opaque = opaque;
}

typedef enum {
    EVENT_COMPLETE,
    EVENT_CALL_FAILED,
    EVENT_JOBS_FAILED,
    EVENT_REFRESH_FAILED
} RuntimeEventCompletion;

/* One synchronous host event, not one callback in a batched timer or
   network turn. Release borrowed arguments before this checkpoint. The
   job runner defers nested checkpoints to the outer JavaScript stack. */
static RuntimeEventCompletion runtime_complete_event(
    ScriptRuntime *runtime, bool called, uint64_t *jobs_us)
{
    RuntimeEventCompletion status = called ? EVENT_COMPLETE : EVENT_CALL_FAILED;
    if (called && !js_rt_runtime_run_jobs(runtime))
        status = EVENT_JOBS_FAILED;
    if (jobs_us != NULL) *jobs_us = tilefinch_platform_monotonic_time_us();
    if (status == EVENT_COMPLETE && !js_rt_runtime_refresh(runtime))
        status = EVENT_REFRESH_FAILED;
    runtime->result.success = status == EVENT_COMPLETE;
    return status;
}

bool script_runtime_dispatch_message(ScriptRuntime *runtime,
                                     const char *json,
                                     const char *source_origin,
                                     long source_frame_handle,
                                     ScriptResult *result)
{
    return script_runtime_dispatch_message_with_keys(
        runtime, json, source_origin, source_frame_handle, NULL, 0, result);
}

typedef struct {
    size_t length;
    uint8_t bytes[];
} ScriptMessageKeyScratch;

static void runtime_free_message_key_scratch(JSRuntime *rt, void *opaque,
                                             void *data)
{
    ScriptMessageKeyScratch *scratch = opaque;
    if (data == NULL) return;
    tilefinch_web_crypto_zeroize(scratch->bytes, scratch->length);
    js_free_rt(rt, scratch);
}

bool script_runtime_dispatch_message_with_keys(ScriptRuntime *runtime,
                                               const char *json,
                                               const char *source_origin,
                                               long source_frame_handle,
                                               const uint8_t *key_bytes,
                                               size_t key_length,
                                               ScriptResult *result)
{
    const size_t json_length = json == NULL ? 0 : strlen(json);
    if (runtime == NULL || json == NULL || source_origin == NULL
        || json_length > SCRIPT_FRAME_MESSAGE_BYTE_LIMIT
        || key_length > SCRIPT_FRAME_MESSAGE_BYTE_LIMIT - json_length
        || (key_length != 0 && key_bytes == NULL)
        || strlen(source_origin) > 2048) return false;
    js_rt_runtime_arm_watchdog(runtime);
    JSContext *context = runtime->context;
    JSValue arguments[4] = {
        JS_NewStringLen(context, json, json_length),
        JS_NewString(context, source_origin),
        JS_NewInt64(context, source_frame_handle),
        JS_UNDEFINED
    };
    JSValue buffer = JS_UNDEFINED;
    bool keyed = key_length != 0;
    bool ok = !JS_IsException(arguments[0]) && !JS_IsException(arguments[1]);
    if (ok && keyed) {
        ScriptMessageKeyScratch *scratch =
            js_malloc(context, sizeof(*scratch) + key_length);
        ok = scratch != NULL;
        if (ok) {
            scratch->length = key_length;
            buffer = JS_NewArrayBuffer(context, scratch->bytes, key_length,
                                       runtime_free_message_key_scratch,
                                       scratch, false);
            if (JS_IsException(buffer)) {
                js_free(context, scratch);
                ok = false;
            } else {
                memcpy(scratch->bytes, key_bytes, key_length);
                JSValueConst view[3] = {buffer, JS_UNDEFINED, JS_UNDEFINED};
                arguments[3] = JS_NewTypedArray(
                    context, 3, view, JS_TYPED_ARRAY_UINT8);
                ok = !JS_IsException(arguments[3]);
            }
        }
    }
    if (ok) {
        ok = runtime_call_host(
            runtime, keyed ? SCRIPT_HOST_RECEIVE_KEY_MESSAGE
                           : SCRIPT_HOST_RECEIVE_MESSAGE,
            keyed ? 4 : 3, arguments, NULL);
    } else {
        js_rt_record_exception(context, &runtime->result);
    }
    /* The captured keyed hook synchronously hydrates the opaque key data.
       Detach and zero its temporary input before running any queued jobs. */
    if (!JS_IsUndefined(buffer) && !JS_IsException(buffer))
        JS_DetachArrayBuffer(context, buffer);
    JS_FreeValue(context, buffer);
    for (size_t i = 0; i < 4; i++) JS_FreeValue(context, arguments[i]);
    RuntimeEventCompletion status = runtime_complete_event(runtime, ok, NULL);
    js_rt_runtime_update_result(runtime, result);
    return status == EVENT_COMPLETE;
}

bool script_runtime_set_frame_window_state(ScriptRuntime *runtime,
                                           long frame_handle, bool active,
                                           bool same_origin,
                                           bool opaque_origin,
                                           const char *committed_url,
                                           bool document_committed,
                                           ScriptResult *result)
{
    if (runtime == NULL || frame_handle <= 0) return false;
    JSValue arguments[6] = {
        JS_NewInt64(runtime->context, frame_handle),
        JS_NewBool(runtime->context, active),
        JS_NewBool(runtime->context, same_origin),
        JS_NewBool(runtime->context, opaque_origin),
        committed_url == NULL
            ? JS_NULL : JS_NewString(runtime->context, committed_url),
        JS_NewBool(runtime->context, document_committed)
    };
    bool ok = runtime_call_host(runtime, SCRIPT_HOST_SET_FRAME_WINDOW_STATE, 6,
                           arguments, NULL);
    for (size_t i = 0; i < 6; i++) JS_FreeValue(runtime->context, arguments[i]);
    if (ok) ok = js_rt_runtime_refresh(runtime);
    runtime->result.success = ok;
    js_rt_runtime_update_result(runtime, result);
    return ok;
}

void script_runtime_set_frame_dynamic_code(ScriptRuntime *runtime,
                                           long frame_handle, bool allowed)
{
    if (runtime == NULL || frame_handle <= 0) return;
    for (size_t i = 0; i < SCRIPT_FRAME_REALM_LIMIT; i++) {
        if (runtime->frame_realms[i].context == NULL
            || runtime->frame_realms[i].frame_handle != frame_handle) continue;
        runtime->frame_realms[i].dynamic_code_allowed = allowed;
#if defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
        JS_SetDynamicCodeEnabled(runtime->frame_realms[i].context, allowed);
#endif
    }
}

void script_runtime_intersection_recheck(ScriptRuntime *runtime)
{
    /* Schedules the page-side IntersectionObserver recomputation
       microtask after a layout commit, mirroring browsers' post-layout
       observer cadence.  Cheap no-op when the page defines no hook. */
    if (runtime == NULL) return;
    (void) runtime_call_host(runtime, SCRIPT_HOST_INTERSECTION_RECHECK, 0, NULL,
                        NULL);
}

void script_runtime_media_recheck(ScriptRuntime *runtime)
{
    if (runtime == NULL) return;
    (void) runtime_call_host(runtime, SCRIPT_HOST_MEDIA_RECHECK, 0, NULL, NULL);
}

void script_runtime_report_memory(ScriptRuntime *runtime, FILE *output)
{
    if (runtime == NULL || runtime->runtime == NULL || output == NULL) return;
    /* Force a full collection first so the report reads the retained
       floor, not whatever garbage the last slice left behind. */
#if defined(CONFIG_TILEFINCH_HEAP_DETAIL) && !defined(TILEFINCH_NO_TRACE)
    if (js_rt_jsmem_enabled())
        js_rt_jsmem_census(runtime, "report", false);
#endif
    JS_RunGC(runtime->runtime);
    JSMemoryUsage usage;
    js_rt_heap_census(runtime, &usage);
    if (tilefinch_dump_js_memory()) {
        JS_DumpMemoryUsage(stderr, &usage, runtime->runtime);
        fprintf(stderr, "script-arenas count=%lld capacity=%lld used=%lld\n",
            (long long)usage.malloc_arena_count,
            (long long)usage.malloc_arena_capacity,
            (long long)usage.malloc_arena_used);
    }
    if (tilefinch_dump_js_pool()) {
        budget_quickjs_pool_report_classes(runtime->quickjs_pool, stderr);
    }
    fprintf(output, "script-js-malloc-peak bytes=%zu largest-request=%zu\n",
            budget_quickjs_pool_js_malloc_peak(runtime->quickjs_pool),
            budget_quickjs_pool_largest_request(runtime->quickjs_pool));
    /* Allocation-free records cover every realm in this process, including
       child frames whose runtime is destroyed before the top-level report.
       Printing them with the ordinary browser memory census makes a heap
       ceiling distinguishable from the shared page budget in one PSP log. */
    budget_quickjs_pool_report_rejects(output);
    if (runtime->boot_window_bytes != 0) {
        fprintf(output,
                "script-boot-window base=%zu window=%zu active=%d "
                "peak=%zu returned-advance=%llu\n",
                runtime->base_memory_limit, runtime->boot_window_bytes,
                runtime->boot_window_active ? 1 : 0,
                runtime->boot_window_peak,
                (unsigned long long) runtime->boot_window_returned_advance);
    }
    fprintf(output,
            "script-memory retained=%lld malloc=%lld allocs=%lld "
            "atoms=%lld/%lld strings=%lld/%lld objects=%lld/%lld "
            "props=%lld shapes=%lld/%lld funcs=%lld code=%lld "
            "pc2line=%lld arrays=%lld/%lld binaries=%lld/%lld\n",
            (long long) usage.memory_used_size,
            (long long) usage.malloc_size,
            (long long) usage.malloc_count,
            (long long) usage.atom_count, (long long) usage.atom_size,
            (long long) usage.str_count, (long long) usage.str_size,
            (long long) usage.obj_count, (long long) usage.obj_size,
            (long long) usage.prop_size,
            (long long) usage.shape_count, (long long) usage.shape_size,
            (long long) usage.js_func_count,
            (long long) usage.js_func_code_size,
            (long long) usage.js_func_pc2line_size,
            (long long) usage.fast_array_count,
            (long long) usage.fast_array_elements,
            (long long) usage.binary_object_count,
            (long long) usage.binary_object_size);
    JSLazyFunctionStats lazy;
    JS_GetLazyFunctionStats(runtime->runtime, &lazy);
    fprintf(output,
            "script-lazy-functions deferred=%llu deferred-bytes=%llu "
            "restored=%llu compiled=%llu compiled-bytes=%llu failures=%llu "
            "preparsed=%llu preparsed-bytes=%llu preparse-fallbacks=%llu "
            "preparse-restarts=%llu\n",
            (unsigned long long) lazy.deferred,
            (unsigned long long) lazy.deferred_source_bytes,
            (unsigned long long) lazy.restored,
            (unsigned long long) lazy.compiled,
            (unsigned long long) lazy.compiled_source_bytes,
            (unsigned long long) lazy.compile_failures,
            (unsigned long long) lazy.preparsed,
            (unsigned long long) lazy.preparsed_source_bytes,
            (unsigned long long) lazy.preparse_fallbacks,
            (unsigned long long) lazy.preparse_restarts);
}

void script_runtime_report_roots(ScriptRuntime *runtime, FILE *output,
                                 const char *phase, const char *realm,
                                 long realm_handle)
{
    if (runtime == NULL || runtime->runtime == NULL || output == NULL) return;
    JSMemoryUsage usage;
    js_rt_heap_census(runtime, &usage);
    const ScriptResult *result = &runtime->result;
    fprintf(output,
            "script-roots phase=%s realm=%s handle=%ld retained=%lld "
            "timers=%zu node-wrappers=%zu observers=%zu "
            "network=%zu frame-windows=%zu\n",
            phase == NULL ? "unknown" : phase,
            realm == NULL ? "unknown" : realm, realm_handle,
            (long long) usage.memory_used_size, result->root_timers,
            result->root_node_wrappers,
            result->root_mutation_observers, result->root_pending_network,
            result->root_frame_windows);
}

bool script_runtime_evaluate_diagnostic(ScriptRuntime *runtime,
                                        const char *source,
                                        const char *source_url,
                                        ScriptResult *result)
{
    if (runtime == NULL || source == NULL || source_url == NULL) return false;
    bool preserve_failure_telemetry = !runtime->result.success;
    bool previous_interrupted = runtime->result.interrupted;
    size_t previous_watchdog_polls = runtime->result.watchdog_polls;
    unsigned long previous_watchdog_elapsed_ms =
        runtime->result.watchdog_elapsed_ms;
    js_rt_runtime_arm_watchdog(runtime);
    /* Diagnostics are commonly used after a complete parser/script pass,
       when short-lived parser callbacks may still occupy a tight realm.
       Match the lifecycle boundary's pressure behavior before admitting a
       fresh diagnostic program. */
    if (script_runtime_heap_remaining(runtime) < 256u * 1024u)
        (void) script_runtime_collect_and_trim(runtime);
    bool ok = evaluate_source_type(
        runtime->context, source, strlen(source), source_url,
        JS_EVAL_TYPE_GLOBAL, SCRIPT_COMPILE_SOURCE_DIAGNOSTIC,
        &runtime->result);
    const char *failed_stage = ok ? NULL : "evaluation";
    js_lazy_webpack_recover_failure(runtime);
    if (ok && !js_rt_runtime_run_jobs(runtime)) {
        ok = false;
        failed_stage = "microtasks";
    }
    if (ok && !js_rt_runtime_refresh(runtime)) {
        ok = false;
        failed_stage = "document-refresh";
    }
    if (!ok && tilefinch_trace_script_failures()) {
        fprintf(stderr,
                "diagnostic-script-failure source=\"%s\" stage=%s "
                "error=\"%s\"\n",
                source_url, failed_stage == NULL ? "unknown" : failed_stage,
                runtime->result.error);
    }
    runtime->result.success = ok;
    js_rt_runtime_update_result(runtime, result);
    if (preserve_failure_telemetry) {
        runtime->result.interrupted = previous_interrupted;
        runtime->result.watchdog_polls = previous_watchdog_polls;
        runtime->result.watchdog_elapsed_ms = previous_watchdog_elapsed_ms;
        if (result != NULL) {
            result->interrupted = previous_interrupted;
            result->watchdog_polls = previous_watchdog_polls;
            result->watchdog_elapsed_ms = previous_watchdog_elapsed_ms;
        }
    }
    return ok;
}

static void js_rt_runtime_finish_slice_state(ScriptRuntime *runtime);

bool script_runtime_evaluate_probe(ScriptRuntime *runtime,
                                   const char *source,
                                   const char *source_url,
                                   ScriptResult *result)
{
    if (runtime == NULL || source == NULL || source_url == NULL) return false;
    bool preserve_failure_telemetry = !runtime->result.success;
    bool previous_interrupted = runtime->result.interrupted;
    size_t previous_polls = runtime->result.watchdog_polls;
    unsigned long previous_elapsed = runtime->result.watchdog_elapsed_ms;
    Watchdog previous_watchdog = runtime->watchdog;
    js_rt_runtime_arm_watchdog(runtime);
    bool ok = evaluate_source_type(
        runtime->context, source, strlen(source), source_url,
        JS_EVAL_TYPE_GLOBAL, SCRIPT_COMPILE_SOURCE_DIAGNOSTIC,
        &runtime->result);
    /* ClipboardWrite stores its bounded result in this bootstrap record.
       Read only that channel: a full snapshot visits author-visible globals
       unrelated to the predicate, and can itself execute their getters. */
    if (ok) {
        JSValue global = JS_GetGlobalObject(runtime->context);
        JSValue clipboard = JS_GetPropertyStr(
            runtime->context, global, "__tilefinchClipboardStats");
        JSValue writes = JS_UNDEFINED, text = JS_UNDEFINED;
        const char *copied = NULL;
        if (JS_IsException(clipboard)) ok = false;
        else if (JS_IsObject(clipboard)) {
            writes = JS_GetPropertyStr(runtime->context, clipboard, "writes");
            if (JS_IsException(writes)) ok = false;
            int64_t count = 0;
            if (ok && JS_ToInt64(runtime->context, &count, writes) < 0)
                ok = false;
            if (ok) {
                text = JS_GetPropertyStr(runtime->context, clipboard, "text");
                if (JS_IsException(text)) ok = false;
                else {
                    copied = JS_ToCString(runtime->context, text);
                    if (copied == NULL) ok = false;
                }
            }
            if (ok) {
                if (count >= 0 && (uint64_t) count <= SIZE_MAX)
                    runtime->result.clipboard_writes = (size_t) count;
                snprintf(runtime->result.last_clipboard_text,
                         sizeof(runtime->result.last_clipboard_text),
                         "%s", copied);
            }
        }
        if (copied != NULL) JS_FreeCString(runtime->context, copied);
        JS_FreeValue(runtime->context, text);
        JS_FreeValue(runtime->context, writes);
        JS_FreeValue(runtime->context, clipboard);
        JS_FreeValue(runtime->context, global);
        if (!ok) js_rt_record_exception(runtime->context, &runtime->result);
    }
    js_rt_runtime_finish_slice_state(runtime);
    runtime->result.success = ok;
    if (preserve_failure_telemetry) {
        runtime->result.interrupted = previous_interrupted;
        runtime->result.watchdog_polls = previous_polls;
        runtime->result.watchdog_elapsed_ms = previous_elapsed;
    }
    /* A probe owns a bounded entry, not the interrupted task's deadline or
       counters. arm_watchdog already finished any preceding active slice;
       resume its clock from here rather than charging the probe twice. */
    runtime->watchdog = previous_watchdog;
    if (runtime->watchdog.slice_started_ns != 0)
        runtime->watchdog.slice_started_ns = js_rt_monotonic_time_ns();
    if (result != NULL) *result = runtime->result;
    return ok;
}

#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
bool script_runtime_call_boolean_probe(ScriptRuntime *runtime,
                                       const char *function_name,
                                       bool *matched)
{
    if (matched != NULL) *matched = false;
    if (runtime == NULL || function_name == NULL || matched == NULL)
        return false;
    size_t length = 0;
    while (length <= 96u && function_name[length] != '\0') length++;
    if (length == 0 || length > 96u) return false;
    bool preserve_failure_telemetry = !runtime->result.success;
    bool previous_interrupted = runtime->result.interrupted;
    size_t previous_polls = runtime->result.watchdog_polls;
    unsigned long previous_elapsed = runtime->result.watchdog_elapsed_ms;
    Watchdog previous_watchdog = runtime->watchdog;
    js_rt_runtime_arm_watchdog(runtime);
    JSValue global = JS_GetGlobalObject(runtime->context);
    JSValue function = JS_GetPropertyStr(
        runtime->context, global, function_name);
    JSValue value = JS_UNDEFINED;
    bool ok = !JS_IsException(function);
    if (ok && !JS_IsFunction(runtime->context, function)) {
        JS_ThrowTypeError(runtime->context, "diagnostic predicate is not callable");
        ok = false;
    }
    if (ok) {
        value = JS_Call(runtime->context, function, global, 0, NULL);
        ok = !JS_IsException(value);
        if (ok) {
            int boolean = JS_ToBool(runtime->context, value);
            ok = boolean >= 0;
            if (ok) *matched = boolean != 0;
        }
    }
    JS_FreeValue(runtime->context, value);
    JS_FreeValue(runtime->context, function);
    JS_FreeValue(runtime->context, global);
    if (!ok) js_rt_record_exception(runtime->context, &runtime->result);
    js_rt_runtime_finish_slice_state(runtime);
    runtime->result.success = ok;
    if (preserve_failure_telemetry) {
        runtime->result.interrupted = previous_interrupted;
        runtime->result.watchdog_polls = previous_polls;
        runtime->result.watchdog_elapsed_ms = previous_elapsed;
    }
    runtime->watchdog = previous_watchdog;
    if (runtime->watchdog.slice_started_ns != 0)
        runtime->watchdog.slice_started_ns = js_rt_monotonic_time_ns();
    return ok;
}
#endif

bool script_runtime_record_resource_timing(ScriptRuntime *runtime,
                                           const char *url,
                                           const char *initiator_type)
{
    return script_runtime_record_resource_timing_details(
        runtime, url, initiator_type, NULL);
}

static TILEFINCH_OUT_OF_LINE void runtime_timing_connect_args(
    JSContext *ctx, JSValue *arguments, const uint32_t times[5])
{
    for (size_t i = 0; i < 5; i++) {
        arguments[i] = JS_NewUint32(ctx, times[i]);
    }
}

static TILEFINCH_OUT_OF_LINE bool runtime_timing_publish(
    ScriptRuntime *runtime, ScriptHostCallback target, int count,
    JSValue *arguments)
{
    bool ok = runtime_call_host(runtime, target, count, arguments, NULL);
    for (int i = 0; i < count; i++) {
        JS_FreeValue(runtime->context, arguments[i]);
    }
    return ok;
}

bool script_runtime_record_resource_timing_details(
    ScriptRuntime *runtime, const char *url, const char *initiator_type,
    const ScriptResourceTiming *timing)
{
    if (runtime == NULL || url == NULL || initiator_type == NULL) return false;
    const ScriptResourceTiming empty = {0};
    if (timing == NULL) timing = &empty;
    JSContext *ctx = runtime->context;
    const uint32_t times[5] = {
        timing->name_lookup_us, timing->connect_us, timing->appconnect_us,
        timing->first_byte_us, timing->total_us,
    };
    JSValue arguments[16];
    arguments[0] = JS_NewString(ctx, url);
    arguments[1] = JS_NewString(ctx, initiator_type);
    runtime_timing_connect_args(ctx, arguments + 2, times);
    arguments[7] = JS_NewUint32(ctx, timing->encoded_body_bytes);
    arguments[8] = JS_NewUint32(ctx, timing->decoded_body_bytes);
    arguments[9] = JS_NewBool(ctx, timing->measured);
    arguments[10] = JS_NewBool(ctx, timing->cache_hit);
    arguments[11] = JS_NewBool(ctx, timing->cache_validated);
    arguments[12] = JS_NewBool(ctx, timing->timing_allowed);
    arguments[13] = JS_NewUint32(ctx, timing->next_hop_protocol);
    arguments[14] = JS_NewUint32(ctx, timing->response_status);
    arguments[15] = JS_NewString(ctx, timing->content_type == NULL
        ? "" : timing->content_type);
    return runtime_timing_publish(runtime, SCRIPT_HOST_RECORD_RESOURCE_TIMING,
                                  16, arguments);
}

bool script_runtime_record_navigation_timing(
    ScriptRuntime *runtime, const ScriptNavigationTiming *timing)
{
    if (runtime == NULL || timing == NULL) return false;
    const uint32_t times[5] = {
        timing->name_lookup_us, timing->connect_us, timing->appconnect_us,
        timing->first_byte_us, timing->total_us,
    };
    JSContext *ctx = runtime->context;
    JSValue arguments[15];
    runtime_timing_connect_args(ctx, arguments, times);
    arguments[5] = JS_NewFloat64(ctx, (double) timing->response_start_us);
    arguments[6] = JS_NewFloat64(ctx, (double) timing->response_end_us);
    arguments[7] = JS_NewUint32(ctx, timing->encoded_body_bytes);
    arguments[8] = JS_NewUint32(ctx, timing->decoded_body_bytes);
    arguments[9] = JS_NewBool(ctx, timing->measured);
    arguments[10] = JS_NewBool(ctx, timing->response_complete);
    arguments[11] = JS_NewBool(ctx, timing->encoded_body_bytes_measured);
    arguments[12] = JS_NewUint32(ctx, timing->response_status);
    arguments[13] = JS_NewString(ctx, timing->next_hop_protocol == NULL
        ? "" : timing->next_hop_protocol);
    arguments[14] = JS_NewString(ctx, timing->content_type == NULL
        ? "" : timing->content_type);
    return runtime_timing_publish(runtime, SCRIPT_HOST_RECORD_NAVIGATION_TIMING,
                                  15, arguments);
}

long script_runtime_node_handle(ScriptRuntime *runtime,
                                lxb_dom_node_t *node)
{
    if (runtime == NULL) return 0;
    int64_t handle = js_rt_bridge_register_node(&runtime->bridge, node);
    size_t slot = 0;
    if (js_rt_bridge_node_slot_for_handle(&runtime->bridge, handle, &slot)) {
        /* Public native handles may outlive any particular JavaScript
           wrapper (frame routing is the current user), so finalizers must
           not recycle their slots until document invalidation. */
        bridge_pin_node_slot(&runtime->bridge, slot);
    }
    return (long) handle;
}

long script_runtime_node_weak_handle(ScriptRuntime *runtime,
                                     lxb_dom_node_t *node)
{
    if (runtime == NULL) return 0;
    /* Native holders keep weak handles across turns: the slot is kept. */
    int64_t handle = js_rt_bridge_register_node(&runtime->bridge, node);
    js_rt_bridge_keep_node_handle(&runtime->bridge, handle);
    return (long) handle;
}

void script_runtime_node_handle_release(ScriptRuntime *runtime, long handle)
{
    if (runtime != NULL && handle != 0)
        bridge_release_native_node_pin(&runtime->bridge, (int64_t) handle);
}

bool script_runtime_node_handle_capacity_available(
    const ScriptRuntime *runtime)
{
    if (runtime == NULL) return true;
    const DomBridge *bridge = &runtime->bridge;
    if (bridge->node_count < bridge->node_capacity
        || js_rt_bridge_node_table_can_grow(bridge)) return true;
    for (size_t slot = 0; slot < bridge->node_count; slot++) {
        if (bridge->nodes[slot] == NULL
            && bridge->node_generations[slot] != 0
            && bridge->node_generations[slot]
                   < DOM_BRIDGE_NODE_GENERATION_MAX) return true;
    }
    return false;
}

lxb_dom_node_t *script_runtime_node_handle_resolve(
    const ScriptRuntime *runtime, long handle)
{
    size_t slot = 0;
    return runtime != NULL
        && js_rt_bridge_node_slot_for_handle(
               &runtime->bridge, (int64_t) handle, &slot)
            ? runtime->bridge.nodes[slot] : NULL;
}

lxb_dom_node_t *script_runtime_node_handle_resolve_connected(
    const ScriptRuntime *runtime, long handle)
{
    lxb_dom_node_t *node = script_runtime_node_handle_resolve(runtime, handle);
    return node != NULL && bridge_node_is_connected(node) ? node : NULL;
}

bool script_runtime_dynamic_script_is_scheduled(
    const ScriptRuntime *runtime, const lxb_dom_node_t *node)
{
    if (runtime == NULL || node == NULL) return false;
    const DomBridge *bridge = &runtime->bridge;
    for (size_t i = 0; i < bridge->script_element_count; i++) {
        const ScriptElementState *state = &bridge->script_elements[i];
        if (state->node == node && state->already_started) return true;
    }
    return false;
}

void script_runtime_script_mark_started(ScriptRuntime *runtime,
                                        const lxb_dom_node_t *node)
{
    ScriptElementState *state = runtime == NULL ? NULL
        : js_rt_script_element_state_find(&runtime->bridge, node);
    if (state == NULL || state->already_started) return;
    lxb_dom_node_t *element = state->node;
    size_t source_length = 0;
    if (dynamic_attribute_present(element, "src")
        || !script_node_source_length(element, &source_length)
        || source_length != 0) state->already_started = true;
}

void script_runtime_whole_document_write_begin(ScriptRuntime *runtime,
                                               const lxb_dom_node_t *script)
{
    if (runtime != NULL) runtime->bridge.whole_document_writer = script;
}

char *script_runtime_whole_document_write_end(ScriptRuntime *runtime,
                                              size_t *length)
{
    if (length != NULL) *length = 0;
    if (runtime == NULL) return NULL;
    DomBridge *bridge = &runtime->bridge;
    char *written = bridge->whole_document_written;
    if (length != NULL) *length = bridge->whole_document_written_length;
    bridge->whole_document_writer = NULL;
    bridge->whole_document_written = NULL;
    bridge->whole_document_written_length = 0;
    return written;
}

bool script_runtime_script_parser_inserted(
    const ScriptRuntime *runtime, const lxb_dom_node_t *node)
{
    if (runtime == NULL || node == NULL) return true;
    const DomBridge *bridge = &runtime->bridge;
    for (size_t i = 0; i < bridge->script_element_count; i++) {
        const ScriptElementState *state = &bridge->script_elements[i];
        if (state->node == node) return !state->programmatic;
    }
    return true;
}

ScriptQuotaReserveResult script_runtime_script_quota_reserve(
    ScriptRuntime *runtime, ScriptQuotaCountMode count_mode,
    size_t requested_max_bytes, ScriptQuotaReservation *reservation)
{
    return runtime == NULL ? SCRIPT_QUOTA_RESERVE_REJECTED
        : js_rt_bridge_script_quota_reserve(
              &runtime->bridge, count_mode, requested_max_bytes,
              reservation);
}

bool script_runtime_script_slot_available(const ScriptRuntime *runtime)
{
    return runtime != NULL
        && (runtime->bridge.maximum_scripts == 0
            || runtime->bridge.script_quota_count
                < runtime->bridge.maximum_scripts);
}

bool script_runtime_script_quota_commit(
    ScriptRuntime *runtime, ScriptQuotaReservation *reservation,
    size_t actual_source_bytes)
{
    return runtime != NULL && js_rt_bridge_script_quota_commit(
        &runtime->bridge, reservation, actual_source_bytes);
}

void script_runtime_script_quota_abort(
    ScriptRuntime *runtime, ScriptQuotaReservation *reservation)
{
    if (runtime != NULL) {
        js_rt_bridge_script_quota_abort(&runtime->bridge, reservation);
    }
}

#if !defined(__PSP__)
void script_runtime_test_refuse_next_document_refresh(void)
{
    tilefinch_test_faults()->refuse_next_document_refresh = true;
}

void script_runtime_test_mark_document_refresh_failed(
    ScriptRuntime *runtime)
{
    if (runtime != NULL)
        runtime->document_refresh_failed_after_mutation = true;
}
#endif

bool script_runtime_document_refresh_failed(const ScriptRuntime *runtime)
{
    return runtime != NULL
        && runtime->document_refresh_failed_after_mutation;
}

bool js_rt_runtime_refresh(ScriptRuntime *runtime)
{
    if (runtime->bridge.stats_mutations != runtime->refreshed_mutations) {
        bool refreshed = true;
#if !defined(__PSP__)
        if (tilefinch_test_faults()->refuse_next_document_refresh) {
            tilefinch_test_faults()->refuse_next_document_refresh = false;
            refreshed = false;
        } else
#endif
        {
            refreshed = document_refresh(runtime->document);
        }
        if (!refreshed) {
            runtime->document_refresh_failed_after_mutation = true;
            snprintf(runtime->result.error, sizeof(runtime->result.error),
                     "could not refresh mutated DOM");
            return false;
        }
        runtime->refreshed_mutations = runtime->bridge.stats_mutations;
    }
    /* Pending timers and waiting network requests, each capped at 65535,
       read from the bootstrap's native-readable state (no JS entry). */
    double timers = runtime->host_state[SCRIPT_HOST_STATE_TIMERS];
    runtime->pending_timer_tasks = timers >= 65535.0 ? 65535u
        : timers > 0 ? (size_t) timers : 0u;
    runtime->result.pending_tasks = runtime->pending_timer_tasks
        + runtime->image_load_pending + image_preloads_pending(runtime);
    int64_t waiting = 0;
    if (JS_IsObject(runtime->host_network_queue_stats)) {
        JSValue value = JS_GetPropertyStr(
            runtime->context, runtime->host_network_queue_stats, "waiting");
        if (JS_ToInt64(runtime->context, &waiting, value) < 0) waiting = 0;
        JS_FreeValue(runtime->context, value);
    }
    runtime->pending_network_tasks = waiting >= 65535 ? 65535u
        : waiting > 0 ? (size_t) waiting : 0u;
    runtime->result.pending_tasks += runtime->pending_network_tasks;
    runtime->result.pending_tasks += runtime->bridge.async_fetch_count;
    runtime->result.pending_tasks += runtime->bridge.event_source_count;
    runtime->result.pending_tasks += runtime->bridge.websocket_count;
    runtime->result.pending_tasks += runtime->bridge.multiplayer.active ? 1u : 0u;
    runtime->result.pending_tasks += runtime->bridge.dynamic_script_count;
    return true;
}

bool js_rt_network_error_is_timeout(const char *error)
{
    return error != NULL
        && (strstr(error, "timeout") != NULL
            || strstr(error, "Timeout") != NULL
            || strstr(error, "timed out") != NULL);
}

size_t script_runtime_cancel_network(
    ScriptRuntime *runtime, const char *reason)
{
    if (runtime == NULL) return 0;
    size_t cancelled = fetch_scheduler_cancel_all(
        runtime->bridge.fetch_scheduler, reason);
    return cancelled + js_rt_websockets_abort(&runtime->bridge)
        + js_rt_multiplayer_abort(&runtime->bridge);
}

size_t script_runtime_requeue_dynamic_scripts(ScriptRuntime *runtime)
{
    return runtime == NULL ? 0
        : js_rt_dynamic_requeue_fetching(&runtime->bridge);
}

static bool runtime_pump_network(ScriptRuntime *runtime,
                                 size_t completion_budget,
                                 unsigned wait_ms,
                                 size_t *completed_out)
{
    if (completed_out != NULL) *completed_out = 0;
    DomBridge *bridge = &runtime->bridge;
    if (bridge->document == NULL) {
        /* This guard keeps a partial/OOM cleanup from turning a stale count
           into a document-budget dereference. */
        (void) script_runtime_cancel_network(runtime, "document detached");
        return true;
    }
    for (;;) {
        if (bridge->fetch_scheduler != NULL
            && fetch_scheduler_pending(bridge->fetch_scheduler)
                   >= SCRIPT_DYNAMIC_INFLIGHT_REQUESTS) break;
        ScriptDynamicTask *next = NULL;
        for (size_t i = 0; i < bridge->dynamic_capacity; i++) {
            ScriptDynamicTask *task = js_rt_dynamic_slot(bridge, i);
            /* One whose preload is still in flight waits for it. */
            if (task->active && task->state == SCRIPT_DYNAMIC_QUEUED
                && (next == NULL || task->sequence < next->sequence)
                && !js_rt_dynamic_task_awaits_preload(bridge, task)) {
                next = task;
            }
        }
        if (next == NULL) break;
        bool deferred = false;
        if (!js_rt_dynamic_start_task(runtime, next, &deferred)) return false;
        if (deferred) break;
    }
    /* The zero-budget preparation call is the single transport-progress
       boundary for this host turn.  Author-task delivery calls below may
       consume several already-completed results, but must not advance the
       transport again: doing so makes replay delays (and sufficiently fast
       live responses) overtake an async script which was already ready at
       the start of the turn. */
    if (completion_budget == 0
        && bridge->fetch_scheduler != NULL
        && fetch_scheduler_pending(bridge->fetch_scheduler) != 0) {
        (void) fetch_scheduler_pump(
            bridge->fetch_scheduler, 1,
            wait_ms > 4 ? 4 : wait_ms);
    } else if (completion_budget == 0) {
        /* A parked response that finished still ages and is released. */
        (void) fetch_scheduler_release_parked(bridge->fetch_scheduler, false);
    }
    if (completion_budget == 0) js_rt_cors_preflights_settle(bridge);
    size_t author_tasks = 0;
    /*
     * A segmented classic script remains one author task. Once its first
     * registration has executed, finish its next slice before delivering
     * fetch promises or another dynamic script; otherwise page code could
     * observe a partially registered ResourceLoader response.
     */
    if (completion_budget != 0
        && js_rt_dynamic_classic_continuation_pending(runtime)) {
        if (!js_rt_dynamic_execute_ready(runtime, 1, &author_tasks)) {
            return false;
        }
        if (completed_out != NULL) *completed_out = author_tasks;
        return true;
    }
    if (!js_rt_websockets_deliver(
            runtime, completion_budget, &author_tasks)) {
        return false;
    }
    if (author_tasks != 0) {
        if (completed_out != NULL) *completed_out = author_tasks;
        return true;
    }
    if (!js_rt_multiplayer_deliver(
            runtime, completion_budget, &author_tasks)) {
        return false;
    }
    if (author_tasks != 0) {
        if (completed_out != NULL) *completed_out = author_tasks;
        return true;
    }
    if (!js_rt_event_sources_deliver(
            runtime, completion_budget, &author_tasks)) {
        return false;
    }
    if (author_tasks != 0) {
        if (completed_out != NULL) *completed_out = author_tasks;
        return true;
    }
    for (size_t i = 0;
         completion_budget != 0 && i < bridge->async_fetch_count;) {
        bool success = false;
        if (!fetch_scheduler_request_complete(bridge->fetch_scheduler,
                                              bridge->async_fetches[i].id)) {
            i++;
            continue;
        }
        FetchResult *fetched = fetch_result_create(bridge->document->budget);
        if (fetched == NULL) {
            js_rt_note_delivery_refusal(runtime);
            break;
        }
        ScriptAsyncFetch async_fetch = bridge->async_fetches[i];
        uint64_t id = async_fetch.id;
        if (!fetch_scheduler_take(bridge->fetch_scheduler, id,
                                  &success, fetched)) {
            fetch_result_free(fetched);
            i++;
            continue;
        }
        /* The result is taken: retire the record now, while i still names
           it. Delivery below runs page script, which can abort another
           request and so remove and shift records of this same table; an
           index kept across that call would retire the wrong request, or
           underflow the move length once the table shrank below it. The
           local copy owns the integrity metadata from here on. */
        bridge->async_fetch_count--;
        memmove(bridge->async_fetches + i,
                bridge->async_fetches + i + 1,
                (bridge->async_fetch_count - i)
                    * sizeof(bridge->async_fetches[0]));
        if (success && !fetched->opaque_redirect
            && async_fetch.integrity_length != 0u) {
            TilefinchIntegrityResult integrity =
                tilefinch_resource_integrity_verify(
                    async_fetch.integrity, async_fetch.integrity_length,
                    (const uint8_t *) fetched->data, fetched->length);
            if (integrity == TILEFINCH_INTEGRITY_MISMATCH
                || integrity == TILEFINCH_INTEGRITY_INVALID) {
                success = false;
                snprintf(fetched->error, sizeof(fetched->error), "%s",
                         integrity == TILEFINCH_INTEGRITY_MISMATCH
                             ? "response integrity mismatch"
                             : "invalid response integrity metadata");
            }
        }
        if (success && !js_rt_script_response_origin_allowed(
                bridge, fetched, async_fetch.target_origin,
                async_fetch.destination, async_fetch.mode,
                async_fetch.credentials)) {
            success = false;
            snprintf(fetched->error, sizeof(fetched->error), "%s",
                     "CORS or cross-origin redirect response blocked");
        }
        const char *response_url = fetched->effective_url[0] != '\0'
            ? fetched->effective_url : async_fetch.target_origin;
        bool opaque_response = success && !fetched->opaque_redirect
            && async_fetch.destination == TILEFINCH_DESTINATION_FETCH
            && async_fetch.mode == TILEFINCH_REQUEST_MODE_NO_CORS
            && (bridge->opaque_origin || bridge->document_url == NULL
                || response_url == NULL
                || !tilefinch_url_same_origin(
                       bridge->document_url, response_url));
        JSValue payload;
        if (success) {
            /* Large textual responses are commonly followed by an immediate
               parser/compiler burst inside the fetch/XHR callback.  Enter
               that burst from the post-GC retained floor rather than from
               whatever cyclic event/DOM garbage the realm accumulated while
               transport was in flight.  The threshold keeps ordinary API
               responses off this comparatively expensive boundary; the
               native response remains authoritative until the JavaScript
               payload below has been created. */
            (void) js_rt_prepare_network_response_delivery(
                runtime, fetched->length);
            if (bridge->result != NULL) js_rt_record_network_response(
                bridge->result, fetched);
            if (!fetched->opaque_redirect && !opaque_response)
                js_rt_remember_media_json(
                    bridge, fetched, async_fetch.destination);
            js_rt_script_store_response_cookies(
                bridge, fetched, fetched->effective_url,
                async_fetch.mode, async_fetch.credentials,
                async_fetch.destination);
            char visible_headers[FETCH_RESPONSE_HEADERS_LIMIT];
            size_t visible_headers_length = js_rt_script_visible_response_headers(
                bridge, fetched, async_fetch.credentials, visible_headers,
                sizeof(visible_headers));
            payload = JS_NewObject(runtime->context);
            if (!JS_IsException(payload)) {
                bool filtered = fetched->opaque_redirect || opaque_response;
                (void) js_rt_define_field(runtime->context, payload, "status",
                    JS_NewInt64(runtime->context,
                        filtered ? 0 : fetched->status_code));
                (void) js_rt_define_field(runtime->context, payload, "url",
                    JS_NewString(runtime->context,
                        filtered ? "" : fetched->effective_url));
                (void) js_rt_define_field(runtime->context, payload,
                    "contentType", JS_NewString(runtime->context,
                        filtered ? "" : fetched->content_type));
                (void) js_rt_define_field(runtime->context, payload,
                    "headers", JS_NewStringLen(
                        runtime->context, visible_headers,
                        filtered ? 0u : visible_headers_length));
                (void) js_rt_define_field(runtime->context, payload,
                    "redirected", JS_NewBool(runtime->context,
                                               fetched->redirected));
                (void) js_rt_define_field(runtime->context, payload, "type",
                    JS_NewString(runtime->context,
                        fetched->opaque_redirect ? "opaqueredirect"
                            : opaque_response ? "opaque"
                            : async_fetch.mode == TILEFINCH_REQUEST_MODE_CORS
                                && (bridge->opaque_origin
                                    || !tilefinch_url_same_origin(
                                           bridge->document_url,
                                           fetched->effective_url))
                              ? "cors" : "basic"));
                if (!filtered) {
                    if (!js_rt_script_set_response_body(
                            runtime->context, payload, fetched,
                            async_fetch.prefer_text_response)) {
                        JS_FreeValue(runtime->context, payload);
                        payload = JS_EXCEPTION;
                    }
                }
            }
        } else {
            if (bridge->result != NULL) {
                bridge->result->network_failures++;
                if (js_rt_network_error_is_timeout(fetched->error)) {
                    bridge->result->async_network_timed_out++;
                }
            }
            payload = JS_NewString(runtime->context,
                                   fetched->error[0] == '\0'
                                   ? "network request failed"
                                   : fetched->error);
        }
        char timing_content_type[128] = {0};
        const char *timing_response_url = fetched->effective_url[0] != '\0'
            ? fetched->effective_url : NULL;
        bool timing_body_info_visible = success
            && timing_response_url != NULL
            && js_rt_resource_timing_body_info_visible(
                bridge, async_fetch.mode, timing_response_url,
                fetched->redirect_origin_tainted);
        if (timing_body_info_visible && fetched->content_type[0] != '\0') {
            (void) js_rt_resource_timing_minimize_content_type(
                fetched->content_type, timing_content_type,
                sizeof(timing_content_type));
        }
        uint32_t timing_encoded_bytes =
            fetched->transport_timing.encoded_body_bytes_measured
                ? fetched->transport_timing.encoded_body_bytes
                : fetched->length > UINT32_MAX
                    ? UINT32_MAX : (uint32_t) fetched->length;
        uint32_t timing_decoded_bytes = fetched->length > UINT32_MAX
            ? UINT32_MAX : (uint32_t) fetched->length;
        uint16_t timing_response_status = timing_body_info_visible
            && fetched->status_code > 0
            && fetched->status_code <= UINT16_MAX
            && fetched->status_code != 304
                ? (uint16_t) fetched->status_code : 0;
        JSValue arguments[18] = {
            JS_NewInt64(runtime->context, (int64_t) id),
            JS_NewBool(runtime->context, success), payload,
            JS_NewBool(runtime->context, true),
            JS_NewUint32(runtime->context,
                         fetched->transport_timing.name_lookup_us),
            JS_NewUint32(runtime->context,
                         fetched->transport_timing.connect_us),
            JS_NewUint32(runtime->context,
                         fetched->transport_timing.appconnect_us),
            JS_NewUint32(runtime->context,
                         fetched->transport_timing.first_byte_us),
            JS_NewUint32(runtime->context,
                         fetched->transport_timing.total_us),
            JS_NewUint32(runtime->context, timing_encoded_bytes),
            JS_NewUint32(runtime->context, timing_decoded_bytes),
            JS_NewBool(runtime->context,
                       fetched->transport_timing.measured),
            JS_NewBool(runtime->context, false),
            JS_NewBool(runtime->context, fetched->status_code == 304),
            JS_NewBool(runtime->context,
                       timing_response_url != NULL
                       && js_rt_script_resource_timing_allowed(
                              bridge, fetched, timing_response_url)),
            JS_NewUint32(runtime->context,
                         js_rt_script_resource_timing_protocol(
                             fetched->negotiated_http_version)),
            JS_NewUint32(runtime->context, timing_response_status),
            JS_NewString(runtime->context, timing_content_type)
        };
        /* Every response field the page can observe now lives in the bounded
           JavaScript payload.  Release the native transport copy before the
           author callback runs: large XHR bodies otherwise occupy both the
           native Budget and the QuickJS heap throughout parsing/dispatch,
           exactly when a constrained realm most needs callback headroom. */
        fetch_result_free(fetched);
        fetched = NULL;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        char fetch_timeline[192];
        snprintf(fetch_timeline, sizeof(fetch_timeline),
               "tilefinch-fetch-timeline: stage=deliver-begin scheduler=%p id=%llu at-us=%llu",
               (void *) bridge->fetch_scheduler,
               (unsigned long long) id,
               (unsigned long long) tilefinch_platform_monotonic_time_us());
        tilefinch_platform_log_message(fetch_timeline);
#endif
        bool delivered = runtime_call_host(runtime, SCRIPT_HOST_DELIVER_NETWORK, 18,
                                      arguments, NULL);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        snprintf(fetch_timeline, sizeof(fetch_timeline),
               "tilefinch-fetch-timeline: stage=deliver-end scheduler=%p id=%llu at-us=%llu success=%d",
               (void *) bridge->fetch_scheduler,
               (unsigned long long) id,
               (unsigned long long) tilefinch_platform_monotonic_time_us(),
               delivered ? 1 : 0);
        tilefinch_platform_log_message(fetch_timeline);
#endif
        for (size_t value = 0; value < 18; value++) {
            JS_FreeValue(runtime->context, arguments[value]);
        }
        budget_free(bridge->budget, async_fetch.integrity);
        if (bridge->result != NULL) {
            bridge->result->async_network_completed++;
        }
        if (!delivered) return false;
        author_tasks = 1;
        break;
    }
    for (size_t i = 0; i < bridge->dynamic_capacity; i++) {
        if (!js_rt_dynamic_take_completion(
                runtime, js_rt_dynamic_slot(bridge, i))) return false;
    }
    if (author_tasks == 0 && completion_budget != 0) {
        size_t dynamic_tasks = 0;
        if (!js_rt_dynamic_execute_ready(runtime, 1, &dynamic_tasks)) return false;
        author_tasks += dynamic_tasks;
    }
    if (completed_out != NULL) *completed_out = author_tasks;
    return true;
}

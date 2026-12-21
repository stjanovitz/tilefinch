/* Probe bodies for js_runtime_loop.c (src/tf_probe.h): the timing
   metrics one advance accumulates, which read the runtime's private
   record. Only a PSP validation build reads this file. */
TF_PROBE_SEAM_BODIES;

/* What one advance reads before its work, for the totals after it. */
typedef struct {
    uint64_t advance_started_ns;
    uint64_t prelude_started_ns;
    uint64_t webgl_before_us;
    size_t webgl_before_frames;
    BudgetQuickJSActivity allocator_before;
} TfProbeRuntimeAdvance;

static void tf_probe_runtime_advance_begin(ScriptRuntime *runtime,
                                           TfProbeRuntimeAdvance *advance)
{
    advance->advance_started_ns = js_rt_monotonic_time_ns();
    advance->prelude_started_ns = advance->advance_started_ns;
    advance->webgl_before_us = runtime->bridge.webgl_native_total_us;
    advance->webgl_before_frames = runtime->bridge.webgl_native_frames;
    advance->allocator_before = (BudgetQuickJSActivity) {0};
    budget_quickjs_pool_activity(runtime->quickjs_pool,
                                 &advance->allocator_before);
    runtime->timing_metrics.advance_timer_late_max_us = 0;
}

/* One timer turn of an advance: how late it ran and what it cost. */
static void tf_probe_runtime_timer_turn(ScriptRuntime *runtime,
                                        size_t timer_callbacks,
                                        bool frame_callback,
                                        double timer_late_ms,
                                        uint64_t timer_turn_ns)
{
    if (timer_callbacks != 0 && frame_callback) {
        runtime->timing_metrics.frame_callbacks++;
        if (timer_late_ms > 0)
            runtime->timing_metrics.frame_callback_late_us +=
                (uint64_t) (timer_late_ms * 1000.0);
    } else if (timer_callbacks != 0 && timer_late_ms > 0) {
        uint64_t late_us = (uint64_t) (timer_late_ms * 1000.0);
        runtime->timing_metrics.timer_late_us += late_us;
        if (late_us > runtime->timing_metrics.advance_timer_late_max_us)
            runtime->timing_metrics.advance_timer_late_max_us = late_us;
        if (late_us >= UINT64_C(16667))
            runtime->timing_metrics.timer_late_frames++;
    }
    if (timer_callbacks != 0) {
        uint64_t timer_turn_us = timer_turn_ns / UINT64_C(1000);
        runtime->timing_metrics.timer_callbacks += timer_callbacks;
        runtime->timing_metrics.timer_callback_us += timer_turn_us;
        if (timer_turn_us
                > runtime->timing_metrics.maximum_timer_callback_us) {
            runtime->timing_metrics.maximum_timer_callback_us =
                timer_turn_us;
        }
    }
}

/* The advance is over: its totals, allocator activity and heap census. */
static void tf_probe_runtime_advance_end(ScriptRuntime *runtime,
                                         const TfProbeRuntimeAdvance *advance,
                                         uint64_t network_elapsed_ns,
                                         uint64_t microtask_elapsed_ns)
{
    runtime->timing_metrics.network_us +=
        network_elapsed_ns / UINT64_C(1000);
    runtime->timing_metrics.microtask_us +=
        microtask_elapsed_ns / UINT64_C(1000);
    uint64_t advance_us =
        (js_rt_monotonic_time_ns() - advance->advance_started_ns) / UINT64_C(1000);
    runtime->timing_metrics.advances++;
    runtime->timing_metrics.total_us += advance_us;
    runtime->timing_metrics.webgl_native_us +=
        runtime->bridge.webgl_native_total_us - advance->webgl_before_us;
    runtime->timing_metrics.webgl_native_frames +=
        runtime->bridge.webgl_native_frames - advance->webgl_before_frames;
    BudgetQuickJSActivity allocator_after = {0};
    budget_quickjs_pool_activity(runtime->quickjs_pool, &allocator_after);
    runtime->timing_metrics.js_allocation_calls +=
        allocator_after.allocation_calls - advance->allocator_before.allocation_calls;
    runtime->timing_metrics.js_free_calls +=
        allocator_after.free_calls - advance->allocator_before.free_calls;
    runtime->timing_metrics.js_reallocation_calls +=
        allocator_after.reallocation_calls
            - advance->allocator_before.reallocation_calls;
    runtime->timing_metrics.js_allocated_bytes +=
        allocator_after.allocated_bytes - advance->allocator_before.allocated_bytes;
    runtime->timing_metrics.js_freed_bytes +=
        allocator_after.freed_bytes - advance->allocator_before.freed_bytes;
    runtime->timing_metrics.js_reallocated_bytes +=
        allocator_after.reallocated_bytes
            - advance->allocator_before.reallocated_bytes;
    runtime->timing_metrics.js_live_bytes = allocator_after.live_bytes;
    /* Exact js_malloc census: rises are heap-garbage production the pool
       counters above cannot see; a drop this large between two advances is
       a full collection.  Steady gameplay must hold rises near zero, or the
       accumulated garbage paces full-GC pauses onto presented frames. */
    {
        size_t js_heap_now = budget_quickjs_pool_js_malloc_current(
            runtime->quickjs_pool);
        ScriptRuntimeTimingMetrics *census = &runtime->timing_metrics;
        if (census->js_heap_samples == 0) {
            census->js_heap_low_bytes = js_heap_now;
            census->js_heap_high_bytes = js_heap_now;
        } else {
            size_t previous = census->js_heap_last_bytes;
            if (js_heap_now > previous) {
                census->js_heap_risen_bytes += js_heap_now - previous;
            } else if (previous - js_heap_now >= 32u * 1024u) {
                census->js_heap_gc_drops++;
                if (previous - js_heap_now > census->js_heap_gc_drop_max_bytes)
                    census->js_heap_gc_drop_max_bytes =
                        previous - js_heap_now;
            }
            if (js_heap_now < census->js_heap_low_bytes)
                census->js_heap_low_bytes = js_heap_now;
            if (js_heap_now > census->js_heap_high_bytes)
                census->js_heap_high_bytes = js_heap_now;
        }
        census->js_heap_last_bytes = js_heap_now;
        census->js_heap_samples++;
    }
    if (advance_us > runtime->timing_metrics.maximum_total_us)
        runtime->timing_metrics.maximum_total_us = advance_us;
}

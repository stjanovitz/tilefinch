/* The realm's memory: heap limits and growth, GC pacing, collection and
   the memory census; with heavy_pages.inc, heavy-page admission, and with
   document_evaluation.inc, inline data scripts and document state reads.
   Part of the js_runtime owner (src/js_runtime/js_runtime_private.h). */

#include "js_runtime/js_runtime_private.h"
#include "tilefinch/platform.h"

void script_runtime_relocate_document_storage(ScriptRuntime *runtime,
                                              PocDocument *document)
{
    if (runtime == NULL || document == NULL) return;
    js_rt_image_preload_cancel_job(runtime);
    runtime->document = document;
    document->script_realm_bound = true;
    runtime->bridge.document = document;
    runtime->bridge.document_base_dirty = true;
}

/* Where automatic collection re-arms once the live heap is known (after an
   explicit full collection, and after the bootstrap): QuickJS's own 1.5x
   of live, with at least its default 256 KiB window. */
uint64_t js_rt_gc_rearm_threshold(uint64_t live)
{
    uint64_t growth = live >> 1;
    if (growth < 256u * 1024u) growth = 256u * 1024u;
    return live > UINT64_MAX - growth ? UINT64_MAX : live + growth;
}

size_t script_runtime_collect_and_trim_phase(
    ScriptRuntime *runtime, ScriptRuntimeCollectPhase phase)
{
    if (runtime == NULL || runtime->runtime == NULL
        || runtime->quickjs_pool == NULL
        || phase >= SCRIPT_RUNTIME_COLLECT_PHASE_COUNT) return 0;
    if (phase == SCRIPT_RUNTIME_COLLECT_FIRST_GC
        || phase == SCRIPT_RUNTIME_COLLECT_SECOND_GC) {
        JS_RunGC(runtime->runtime);
        return 0;
    }
    /* The trim phase follows both graph passes. Re-arm automatic collection
       from the post-collection live heap before returning cached pages to the
       shared browser Budget. The allocator maintains malloc_size and every
       limit change mirrors script_runtime_current_limit(), so this needs no
       heap census. */
    uint64_t current =
        budget_quickjs_pool_js_malloc_current(runtime->quickjs_pool);
    uint64_t threshold = js_rt_gc_rearm_threshold(current);
    uint64_t limit = script_runtime_current_limit(runtime);
    if (limit > 0 && threshold >= limit) {
        uint64_t reserve = limit / 8u;
        if (reserve > 256u * 1024u) reserve = 256u * 1024u;
        threshold = limit > reserve ? limit - reserve : current;
        /* Within the reserve of the limit, a threshold at the live heap
           would collect the graph just collected at the next object; at
           the limit it collects only an object that would not fit. */
        if (threshold < current) threshold = limit;
    }
    JS_SetGCThreshold(
        runtime->runtime,
        threshold > SIZE_MAX ? SIZE_MAX : (size_t) threshold);
    return budget_quickjs_pool_trim(runtime->quickjs_pool, 0);
}

size_t script_runtime_collect_and_trim(ScriptRuntime *runtime)
{
    if (runtime == NULL || runtime->runtime == NULL
        || runtime->quickjs_pool == NULL) return 0;
    js_rt_picture_blobs_sweep(runtime);
    /* A DOM wrapper can participate in a self-cycle (classList and author
       listeners are common examples).  Bellard QuickJS removes that cycle
       in one pass and clears its WeakRef/FinalizationRegistry target in the
       next.  This explicit full-collection boundary therefore needs both
       bounded passes before allocator trimming. Service input only at
       complete graph boundaries. A pending cancellation belongs to the
       caller: it must not skip the second pass or threshold rearming. */
    (void) tilefinch_platform_cooperate("script-collect", 0);
    (void) script_runtime_collect_and_trim_phase(
        runtime, SCRIPT_RUNTIME_COLLECT_FIRST_GC);
    (void) tilefinch_platform_cooperate("script-collect", 1);
    (void) script_runtime_collect_and_trim_phase(
        runtime, SCRIPT_RUNTIME_COLLECT_SECOND_GC);
    /* QuickJS raises its automatic-GC threshold from the allocation peak
       which triggered a collection. An embedding-requested full collection
       can reduce the live heap dramatically while leaving that old threshold
       above the hard memory limit, so a later synchronous allocation burst
       reaches OOM without another automatic collection. Re-arm the ordinary
       1.5x heuristic from post-collection live usage, retaining at least the
       dependency's default 256 KiB growth window and a bounded pre-limit
       reserve. */
    size_t reclaimed = script_runtime_collect_and_trim_phase(
        runtime, SCRIPT_RUNTIME_COLLECT_TRIM);
    /* The collection above may have finalized the last instance. */
    js_wasm_release_idle_runtime();
    (void) tilefinch_platform_cooperate("script-collect", 2);
    return reclaimed;
}

/* A boundary collection the allocator cannot justify: a structure that
   was live at the last collection and has been dropped since is garbage
   without any allocation (dropping it frees only its root by refcount).
   It is worth marking the heap for when the page Budget is short, here
   when the heap live at the last collection is more than half of what
   the Budget has left and some of that older data has been freed. */
static bool js_rt_gc_boundary_pressure(const ScriptRuntime *runtime)
{
    if (runtime->budget == NULL || runtime->heap_collections == 0
        || budget_quickjs_pool_old_freed(runtime->quickjs_pool) == 0)
        return false;
    return runtime->heap_live_after_gc > budget_remaining(runtime->budget) / 2u;
}

size_t script_runtime_collect_and_trim_when_due(ScriptRuntime *runtime)
{
    if (runtime == NULL) return 0;
    /* Skipping the collection must not also keep the pool's cached free
       blocks charged to the page Budget: near the heap ceiling those bytes
       are what the next heap growth asks the Budget for. */
    return js_rt_gc_due(runtime) || js_rt_gc_boundary_pressure(runtime)
        ? script_runtime_collect_and_trim(runtime)
        : script_runtime_trim_pool(runtime);
}

size_t script_runtime_collect_idle(ScriptRuntime *runtime)
{
    if (runtime == NULL || runtime->budget == NULL
        || !js_rt_gc_due(runtime)) return 0;
    size_t before = budget_remaining(runtime->budget);
    (void) script_runtime_collect_and_trim_phase(
        runtime, SCRIPT_RUNTIME_COLLECT_FIRST_GC);
    (void) script_runtime_collect_and_trim_phase(
        runtime, SCRIPT_RUNTIME_COLLECT_TRIM);
    size_t after = budget_remaining(runtime->budget);
    return after > before ? after - before : 0;
}

size_t js_rt_prepare_network_response_delivery(ScriptRuntime *runtime,
                                               size_t response_bytes)
{
    /* Below this size the collection cost is more likely to dominate the
       callback than the response's temporary parser/compiler expansion. */
    if (response_bytes < 512u * 1024u) return 0;
    size_t reclaimed = script_runtime_collect_and_trim(runtime);
    /* A large author response is already leased by the completion which is
       about to receive it.  Older HTTP and provider entries are optional at
       this boundary and otherwise compete with the transient JS string,
       decoder, and compiler expansion of this response.  Eviction is safe:
       shared bodies which still have a live lease remain alive, and the
       session helper reports only bytes physically returned to the common
       page Budget. */
    if (runtime != NULL && runtime->session != NULL
        && runtime->session->budget == runtime->budget) {
        size_t cache_reclaimed = browser_session_cache_reclaim(
            runtime->session, response_bytes);
        reclaimed = cache_reclaimed > SIZE_MAX - reclaimed
            ? SIZE_MAX : reclaimed + cache_reclaimed;
    }
    return reclaimed;
}

void js_rt_heap_census(ScriptRuntime *runtime, JSMemoryUsage *usage)
{
    runtime->heap_censuses++;
    JS_ComputeMemoryUsage(runtime->runtime, usage);
}

#if defined(TILEFINCH_JSMEM_CENSUS)
/* Heap composition census (CONFIG_TILEFINCH_HEAP_DETAIL). In the host lab
   TILEFINCH_TRACE_JS_HEAP_DETAIL=1 prints
   a heap composition census (jsmem-* lines on stderr) at the first safe
   point after the realm's allocator refused a request, at every
   TILEFINCH_TRACE_JS_HEAP_DETAIL_STEP_KB (default 4096) high-water step, and with each
   memory report. TILEFINCH_TRACE_JS_HEAP_DETAIL=gc also collects after an OOM
   census and takes a second one, measuring what a forced GC would free;
   =compact prints the bounded row set a PSP validation build logs. A PSP
   validation build takes a census only when its report asks
   (validation_js_heap_detail=1), always compact, through the validation
   log. */
#if defined(__PSP__)
static int jsmem_mode(void) { return 0; }
#else
static int jsmem_mode(void)
{
    static int mode = -1;
    if (mode < 0) {
        const char *value = getenv("TILEFINCH_TRACE_JS_HEAP_DETAIL");
        mode = value == NULL || value[0] == '\0' ? 0
            : strcmp(value, "gc") == 0 ? 2
            : strcmp(value, "compact") == 0 ? 3 : 1;
    }
    return mode;
}
#endif

#if defined(CONFIG_TILEFINCH_HEAP_DETAIL) && !defined(TILEFINCH_NO_TRACE)
bool js_rt_jsmem_enabled(void)
{
    return jsmem_mode() != 0;
}

static size_t jsmem_step(void)
{
    static size_t step = 0;
    if (step == 0) {
        const char *value = getenv("TILEFINCH_TRACE_JS_HEAP_DETAIL_STEP_KB");
        long kb = value == NULL ? 4096 : atol(value);
        step = (size_t) (kb > 0 ? kb : 4096) * 1024u;
    }
    return step;
}
#endif

/* One output line, emitted whole: the PSP validation log takes a line per
   call (at most 1 KiB), the host lab writes stderr. */
typedef struct {
    char text[960];
    size_t length;
} JsmemLine;

static void jsmem_append(JsmemLine *line, const char *format, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
static void jsmem_append(JsmemLine *line, const char *format, ...)
{
    if (line->length >= sizeof(line->text) - 1u) return;
    va_list arguments;
    va_start(arguments, format);
    int written = vsnprintf(line->text + line->length,
                            sizeof(line->text) - line->length,
                            format, arguments);
    va_end(arguments);
    if (written < 0) return;
    line->length += (size_t) written;
    if (line->length >= sizeof(line->text))
        line->length = sizeof(line->text) - 1u;
}

/* Appends `text` with spaces/controls (and quotes) replaced. A PSP
   validation log stops a script URL at its query or fragment: the log
   leaves the device and must not carry tokens a page put there. */
static void jsmem_append_safe(JsmemLine *line, const char *text,
                              bool quoted)
{
    for (const char *c = text; c != NULL && *c != '\0'
         && line->length < sizeof(line->text) - 1u; c++) {
        unsigned char ch = (unsigned char) *c;
#if defined(__PSP__)
        if (ch == '?' || ch == '#') break;
#endif
        bool bad = quoted ? (ch == '"' || ch < 32) : ch < 33;
        line->text[line->length++] = bad ? '_' : (char) ch;
    }
    line->text[line->length] = '\0';
}

static void jsmem_flush(JsmemLine *line)
{
#if defined(__PSP__)
    psp_log_printf("%s\n", line->text);
#else
    fprintf(stderr, "%s\n", line->text);
#endif
    line->length = 0;
    line->text[0] = '\0';
}

/* Compact mode keeps the log bounded: every row kind except the per-file
   and prototype tables passes through; prototypes stop after the first
   JSMEM_COMPACT_PROTOS (the walk emits them largest first); files are
   summed into one file-total row and only the JSMEM_COMPACT_FILES largest
   are kept, printed after the walk. The tostring row is dropped. */
#define JSMEM_COMPACT_PROTOS 12
#define JSMEM_COMPACT_FILES 8
#define JSMEM_FILE_VALUES 13
#define JSMEM_FILE_NAME_BYTES 120

typedef struct {
    char name[JSMEM_FILE_NAME_BYTES];
    int64_t values[JSMEM_FILE_VALUES];
    int count;
    int64_t weight;
} JsmemFileRow;

typedef struct {
    unsigned sequence;
    const void *runtime;
    bool compact;
    int protos;
    size_t files;
    int file_values;
    int64_t file_total[JSMEM_FILE_VALUES];
    JsmemFileRow top[JSMEM_COMPACT_FILES];
} JsmemRowContext;

static void jsmem_emit_row(const JsmemRowContext *row, const char *kind,
                           const char *name, const int64_t *values,
                           int count)
{
    JsmemLine line = {{0}, 0};
    jsmem_append(&line, "jsmem-row seq=%u rt=%p kind=%s", row->sequence,
                 row->runtime, kind);
    for (int i = 0; i < count; i++)
        jsmem_append(&line, " v%d=%lld", i, (long long) values[i]);
    jsmem_append(&line, " name=\"");
    jsmem_append_safe(&line, name, true);
    jsmem_append(&line, "\"");
    jsmem_flush(&line);
}

/* The file bytes jsmem_report.py ranks scripts by. */
static int64_t jsmem_file_weight(const int64_t *values, int count)
{
    static const int byte_fields[] = {1, 3, 4, 5, 6, 8, 9};
    int64_t weight = 0;
    for (size_t i = 0; i < sizeof(byte_fields) / sizeof(byte_fields[0]); i++)
        if (byte_fields[i] < count) weight += values[byte_fields[i]];
    return weight;
}

static void jsmem_row(void *opaque, const char *kind, const char *name,
                      const int64_t *values, int count)
{
    JsmemRowContext *row = opaque;
    if (!row->compact) {
        jsmem_emit_row(row, kind, name, values, count);
        return;
    }
    if (strcmp(kind, "tostring") == 0) return;
    if (strcmp(kind, "proto") == 0) {
        if (row->protos++ < JSMEM_COMPACT_PROTOS)
            jsmem_emit_row(row, kind, name, values, count);
        return;
    }
    if (strcmp(kind, "file") != 0) {
        jsmem_emit_row(row, kind, name, values, count);
        return;
    }
    if (count > JSMEM_FILE_VALUES) count = JSMEM_FILE_VALUES;
    if (count > row->file_values) row->file_values = count;
    row->files++;
    for (int i = 0; i < count; i++) row->file_total[i] += values[i];
    int64_t weight = jsmem_file_weight(values, count);
    size_t slot = JSMEM_COMPACT_FILES;
    for (size_t i = 0; i < JSMEM_COMPACT_FILES; i++) {
        if (row->top[i].count == 0) { slot = i; break; }
        if (slot == JSMEM_COMPACT_FILES
            || row->top[i].weight < row->top[slot].weight) slot = i;
    }
    if (slot == JSMEM_COMPACT_FILES) return;
    if (row->top[slot].count != 0 && row->top[slot].weight >= weight) return;
    JsmemFileRow *top = &row->top[slot];
    snprintf(top->name, sizeof(top->name), "%s", name == NULL ? "" : name);
    memcpy(top->values, values, (size_t) count * sizeof(values[0]));
    top->count = count;
    top->weight = weight;
}

static void jsmem_flush_files(JsmemRowContext *row)
{
    if (!row->compact || row->files == 0) return;
    char name[32];
    snprintf(name, sizeof(name), "<all-files:%zu>", row->files);
    jsmem_emit_row(row, "file-total", name, row->file_total,
                   row->file_values);
    /* Largest first. */
    for (size_t emitted = 0; emitted < JSMEM_COMPACT_FILES; emitted++) {
        size_t best = JSMEM_COMPACT_FILES;
        for (size_t i = 0; i < JSMEM_COMPACT_FILES; i++)
            if (row->top[i].count != 0
                && (best == JSMEM_COMPACT_FILES
                    || row->top[i].weight > row->top[best].weight))
                best = i;
        if (best == JSMEM_COMPACT_FILES) break;
        jsmem_emit_row(row, "file", row->top[best].name,
                       row->top[best].values, row->top[best].count);
        row->top[best].count = 0;
    }
}

static void jsmem_census_run(ScriptRuntime *runtime, const char *reason,
                             bool gc, bool compact)
{
    if (runtime == NULL || runtime->runtime == NULL) return;
    for (int pass = 0; pass < (gc ? 2 : 1); pass++) {
        if (pass == 1) JS_RunGC(runtime->runtime);
        JsmemRowContext row;
        memset(&row, 0, sizeof(row));
        row.sequence = ++runtime->jsmem_sequence;
        row.runtime = (const void *) runtime;
        row.compact = compact;
        uint64_t started = js_rt_monotonic_time_ns();
        JSMemoryUsage usage;
        js_rt_heap_census(runtime, &usage);
        JsmemLine line = {{0}, 0};
        jsmem_append(&line,
                "jsmem-census seq=%u rt=%p reason=", row.sequence,
                row.runtime);
        jsmem_append_safe(&line, reason, false);
        jsmem_append(&line, "%s pool-current=%zu "
                "pool-peak=%zu pool-reserved=%zu rejections=%zu "
                "retained=%lld atoms=%lld/%lld strings=%lld/%lld "
                "objects=%lld/%lld props=%lld shapes=%lld/%lld "
                "funcs=%lld/%lld code=%lld pc2line=%lld binaries=%lld/%lld",
                pass ? "-aftergc" : "",
                budget_quickjs_pool_js_malloc_current(runtime->quickjs_pool),
                budget_quickjs_pool_js_malloc_peak(runtime->quickjs_pool),
                budget_quickjs_pool_reserved_current(runtime->quickjs_pool),
                budget_quickjs_pool_rejection_count(runtime->quickjs_pool),
                (long long) usage.memory_used_size,
                (long long) usage.atom_count, (long long) usage.atom_size,
                (long long) usage.str_count, (long long) usage.str_size,
                (long long) usage.obj_count, (long long) usage.obj_size,
                (long long) usage.prop_size,
                (long long) usage.shape_count, (long long) usage.shape_size,
                (long long) usage.js_func_count,
                (long long) usage.js_func_size,
                (long long) usage.js_func_code_size,
                (long long) usage.js_func_pc2line_size,
                (long long) usage.binary_object_count,
                (long long) usage.binary_object_size);
        if (runtime->budget != NULL) {
            jsmem_append(&line, " budget=%zu", runtime->budget->current);
            for (size_t i = 0; i < BUDGET_CATEGORY_COUNT; i++)
                jsmem_append(&line, " %s=%zu",
                        budget_category_name((BudgetCategory) i),
                        runtime->budget->categories[i].current);
        }
        {
            BudgetQuickJSActivity activity;
            budget_quickjs_pool_activity(runtime->quickjs_pool, &activity);
            jsmem_append(&line,
                    " reject-old=%zu reject-new=%zu reject-live=%zu",
                    activity.rejected_old_bytes, activity.rejected_new_bytes,
                    activity.rejected_live_bytes);
        }
        if (runtime->jsmem_compile_name != NULL) {
            jsmem_append(&line, " compiling-bytes=%zu compiling=",
                    runtime->jsmem_compile_bytes);
            jsmem_append_safe(&line, runtime->jsmem_compile_name, false);
        }
        jsmem_append(&line, " wrappers=%zu%s", runtime->bridge.node_count,
                     compact ? " compact=1" : "");
        jsmem_flush(&line);
        JS_ComputeMemoryDetail(runtime->runtime, jsmem_row, &row);
        jsmem_flush_files(&row);
#if !defined(__PSP__)
        if (getenv("TILEFINCH_TRACE_JS_HEAP_DETAIL_RESOURCE") != NULL && pass == 0
            && strncmp(reason, "oom", 3) == 0 && runtime->budget != NULL
            && runtime->jsmem_oom_censuses == 1)
            budget_report_active(runtime->budget, BUDGET_CATEGORY_RESOURCE,
                                 4096, stderr);
#endif
        jsmem_append(&line, "jsmem-end seq=%u census-us=%llu", row.sequence,
                (unsigned long long) ((js_rt_monotonic_time_ns() - started)
                                      / UINT64_C(1000)));
        jsmem_flush(&line);
    }
}

void js_rt_jsmem_census(ScriptRuntime *runtime, const char *reason, bool gc)
{
    jsmem_census_run(runtime, reason, gc, jsmem_mode() == 3);
}

void script_runtime_heap_detail_census(ScriptRuntime *runtime,
                                       const char *reason)
{
    jsmem_census_run(runtime, reason == NULL ? "report" : reason, false,
                     true);
}

#if defined(CONFIG_TILEFINCH_HEAP_DETAIL) && !defined(TILEFINCH_NO_TRACE)
void js_rt_jsmem_census_check(ScriptRuntime *runtime, const char *where,
                              bool safe)
{
    int mode = jsmem_mode();
    if (mode == 0 || runtime == NULL || runtime->quickjs_pool == NULL)
        return;
    /* Refusals by the realm's limit and by the page Budget alike. */
    size_t rejections = script_runtime_allocation_refusals(runtime);
    if (rejections > runtime->jsmem_rejections_seen) {
        runtime->jsmem_rejections_seen = rejections;
        if (runtime->jsmem_oom_censuses < 6) {
            runtime->jsmem_oom_censuses++;
            char reason[64];
            snprintf(reason, sizeof(reason), "oom-%s", where);
            js_rt_jsmem_census(runtime, reason, mode == 2 && safe);
        }
        return;
    }
    size_t current = budget_quickjs_pool_js_malloc_current(
        runtime->quickjs_pool);
    if (runtime->jsmem_next_high_water == 0)
        runtime->jsmem_next_high_water = jsmem_step();
    if (current >= runtime->jsmem_next_high_water) {
        while (runtime->jsmem_next_high_water <= current)
            runtime->jsmem_next_high_water += jsmem_step();
        char reason[64];
        snprintf(reason, sizeof(reason), "hw-%s", where);
        js_rt_jsmem_census(runtime, reason, false);
    }
}
#endif
#endif /* TILEFINCH_JSMEM_CENSUS */
#if defined(TILEFINCH_MEMORY_DIAGNOSTICS) && !defined(TILEFINCH_JSMEM_CENSUS)
/* No census compiled in (a validation build without the heap walk). */
void script_runtime_heap_detail_census(ScriptRuntime *runtime,
                                       const char *reason)
{
    (void) runtime;
    (void) reason;
}
#endif

size_t script_runtime_heap_used(const ScriptRuntime *runtime)
{
    return runtime == NULL || runtime->quickjs_pool == NULL ? 0
        : budget_quickjs_pool_js_malloc_current(runtime->quickjs_pool);
}

size_t script_runtime_heap_remaining(const ScriptRuntime *runtime)
{
    if (runtime == NULL || runtime->runtime == NULL
        || runtime->quickjs_pool == NULL) return 0;
    size_t limit = runtime->base_memory_limit;
    if (runtime->boot_window_active) {
        limit = runtime->boot_window_bytes > SIZE_MAX - limit
            ? SIZE_MAX : limit + runtime->boot_window_bytes;
    }
    /* The budget allocator maintains the exact QuickJS malloc_size at every
       allocation/free, so admission can be O(1). JS_ComputeMemoryUsage walks
       the entire live heap and is reserved for explicit diagnostics. */
    size_t current =
        budget_quickjs_pool_js_malloc_current(runtime->quickjs_pool);
    return current < limit ? limit - current : 0;
}

size_t script_runtime_current_limit(const ScriptRuntime *runtime)
{
    size_t limit = runtime->base_memory_limit;
    if (runtime->boot_window_active) {
        limit = runtime->boot_window_bytes > SIZE_MAX - limit
            ? SIZE_MAX : limit + runtime->boot_window_bytes;
    }
    return limit;
}

size_t script_runtime_trim_pool(ScriptRuntime *runtime)
{
    if (runtime == NULL || runtime->quickjs_pool == NULL) return 0;
    size_t released = budget_quickjs_pool_trim(runtime->quickjs_pool, 0);
#if defined(TILEFINCH_FRAME_LITE)
    tilefinch_frame_lite_counters.pool_trims++;
    tilefinch_frame_lite_counters.pool_trim_bytes += released;
#endif
    return released;
}

#if defined(TILEFINCH_MEMORY_DIAGNOSTICS)
void js_rt_note_bootstrap_memory(ScriptRuntime *runtime)
{
    if (runtime == NULL) return;
    runtime->heap_after_bootstrap = script_runtime_heap_used(runtime);
    BudgetQuickJSPoolSplit pool;
    budget_quickjs_pool_split(runtime->quickjs_pool, &pool);
    ScriptSourceStoreStats source = {0};
    if (runtime->source_store != NULL)
        script_source_store_stats(runtime->source_store, &source);
    runtime->budget_after_bootstrap = pool.budget_bytes + source.held_bytes;
}

bool script_runtime_memory_split(const ScriptRuntime *runtime,
                                 ScriptRuntimeMemorySplit *split)
{
    if (split == NULL) return false;
    memset(split, 0, sizeof(*split));
    if (runtime == NULL || runtime->quickjs_pool == NULL) return false;
    BudgetQuickJSPoolSplit pool;
    budget_quickjs_pool_split(runtime->quickjs_pool, &pool);
    split->heap_used = script_runtime_heap_used(runtime);
    split->heap_limit = script_runtime_current_limit(runtime);
    split->heap_after_bootstrap = runtime->heap_after_bootstrap;
    split->budget_after_bootstrap = runtime->budget_after_bootstrap;
    split->pool_requested = pool.requested;
    split->pool_budget_bytes = pool.budget_bytes;
    split->pool_header_bytes = pool.header_bytes;
    split->pool_live_blocks = pool.live_blocks;
    split->pool_cached_blocks = pool.cached_blocks;
    split->pool_cached_bytes = pool.cached_bytes;
    split->pool_slack_bytes = pool.live_capacity > pool.requested
        ? pool.live_capacity - pool.requested : 0;
    if (runtime->source_store != NULL) {
        ScriptSourceStoreStats source;
        script_source_store_stats(runtime->source_store, &source);
        split->source_entries = source.entries;
        split->source_text_bytes = source.text_bytes;
        split->source_held_bytes = source.held_bytes;
        split->source_plain_bytes = source.plain_bytes;
    }
    const DomBridge *bridge = &runtime->bridge;
    size_t net = budget_allocation_charge(bridge->websocket_event_scratch,
                                          NULL)
        + budget_allocation_charge(bridge->multiplayer_event_scratch, NULL);
    for (size_t i = 0; i < SCRIPT_EVENT_SOURCE_LIMIT; i++)
        net += budget_allocation_charge(bridge->event_sources[i].pending,
                                        NULL);
    for (size_t i = 0; i < bridge->dynamic_capacity; i++) {
        const ScriptDynamicTask *task = js_rt_dynamic_slot(bridge, i);
        if (i % SCRIPT_DYNAMIC_TASK_BLOCK == 0)
            net += budget_allocation_charge(task, NULL);
        net += budget_allocation_charge(
            task->resource_loader_source, NULL);
    }
    split->net_buffer_bytes = net;
    split->classic_queue_count = runtime->bytecode_pending_count;
    split->classic_queue_source_bytes = runtime->bytecode_pending_bytes;
    split->classic_queue_bytes =
        budget_allocation_charge(runtime->bytecode_pending, NULL);
    split->memory_rescue_bytes =
        budget_allocation_charge(runtime->memory_rescue.markup, NULL);
    /* The slot table is one block carved at `nodes`; the wrapper cache,
       owner tags, node index and deferred discards are blocks of their own
       (a pointer into the slot block carries no header and charges 0). */
    split->bridge_table_bytes =
        budget_allocation_charge(bridge->nodes, NULL)
        + budget_allocation_charge(bridge->wrapper_refs, NULL)
        + budget_allocation_charge(bridge->node_owner_tags, NULL)
        + budget_allocation_charge(bridge->node_index, NULL)
        + budget_allocation_charge(bridge->deferred_discards, NULL);
    split->wrappers = runtime->bridge.node_count;
    return true;
}
#endif

/* From the growth hook: the response cache's sole-owned classic script
   bodies (source this page compiled) give way for `needed` more bytes. */
static void script_runtime_release_script_bodies(ScriptRuntime *runtime,
                                                 size_t needed)
{
    if (runtime->session == NULL
        || runtime->session->budget != runtime->budget || needed == 0)
        return;
    size_t releases = runtime->session->cache_script_body_releases;
    size_t freed = browser_session_cache_release_script_bodies(
        runtime->session, needed);
    js_rt_saturating_add_size(&runtime->result.script_body_cache_releases,
        runtime->session->cache_script_body_releases - releases);
    js_rt_saturating_add_size(
        &runtime->result.script_body_cache_released_bytes, freed);
}

size_t script_runtime_admission_reclaimable(const ScriptRuntime *runtime,
                                            bool include_store)
{
    if (runtime == NULL || runtime->budget == NULL) return 0;
    size_t total = js_rt_preloaded_reclaimable(&runtime->bridge);
    size_t parked = fetch_scheduler_parked_bytes(
        runtime->bridge.fetch_scheduler);
    total = total > SIZE_MAX - parked ? SIZE_MAX : total + parked;
    if (runtime->session != NULL
        && runtime->session->budget == runtime->budget) {
        size_t session = browser_session_admission_reclaimable_bytes(
            runtime->session);
        total = total > SIZE_MAX - session ? SIZE_MAX : total + session;
    }
    if (include_store) {
        size_t store = script_source_store_reclaimable(runtime->source_store);
        store = store > SIZE_MAX - runtime->lazy_webpack_plain_text_bytes
            ? SIZE_MAX : store + runtime->lazy_webpack_plain_text_bytes;
        total = total > SIZE_MAX - store ? SIZE_MAX : total + store;
    }
    return total;
}

size_t script_runtime_reclaim_for_admission(ScriptRuntime *runtime,
                                            size_t needed, bool include_store)
{
    if (runtime == NULL || runtime->budget == NULL || needed == 0) return 0;
    size_t before = budget_remaining(runtime->budget);
    size_t wanted = before > SIZE_MAX - needed ? SIZE_MAX : before + needed;
    (void) budget_make_room_between_builds(runtime->budget, wanted);
    size_t free_bytes = budget_remaining(runtime->budget);
    /* Image responses nobody has adopted yet: a later look fetches again. */
    if (free_bytes < wanted) {
        (void) fetch_scheduler_release_parked(runtime->bridge.fetch_scheduler,
                                              true);
        free_bytes = budget_remaining(runtime->budget);
    }
    if (free_bytes < wanted) {
        script_runtime_release_script_bodies(runtime, wanted - free_bytes);
        free_bytes = budget_remaining(runtime->budget);
    }
    if (free_bytes < wanted) {
        (void) script_runtime_release_preloaded_scripts(
            runtime, wanted - free_bytes);
        free_bytes = budget_remaining(runtime->budget);
    }
    if (include_store && free_bytes < wanted
        && (runtime->source_store != NULL
            || runtime->lazy_webpack_bundles != NULL)) {
        (void) js_rt_source_store_relieve(runtime, wanted - free_bytes);
        free_bytes = budget_remaining(runtime->budget);
    }
    return free_bytes > before ? free_bytes - before : 0;
}

size_t script_runtime_reclaim_source_store(ScriptRuntime *runtime,
                                           size_t needed)
{
    if (runtime == NULL || needed == 0
        || (runtime->source_store == NULL
            && runtime->lazy_webpack_bundles == NULL))
        return 0;
    return js_rt_source_store_relieve(runtime, needed);
}

/* Called by the allocator (no JavaScript, and no allocation except the
   memory-rescue copy on refusal) when a request would pass the limit.
   Grows in whole steps so the next allocations do not each ask again, and
   only while the page Budget keeps its reserve. */
size_t js_rt_heap_growth_hook(void *opaque, size_t live, size_t growth,
                              size_t limit)
{
    ScriptRuntime *runtime = opaque;
    if (runtime == NULL || !runtime->heap_growth_enabled) return 0;
    /* Only the part of the request the current headroom cannot hold. */
    size_t needed;
    uint8_t reason = 3;
    if (live >= limit) {
        needed = live - limit;
        if (growth > SIZE_MAX - needed) goto refuse;
        needed += growth;
    } else {
        needed = growth > limit - live ? growth - (limit - live) : 0;
    }
    if (needed == 0) return limit;
    /* A request the ceiling cannot hold must not cost the optional caches
       anything. */
    reason = 2;
    if (limit >= runtime->heap_growth_ceiling
        || needed > runtime->heap_growth_ceiling - limit) goto refuse;
    size_t step = needed <= SCRIPT_HEAP_GROWTH_STEP
        ? SCRIPT_HEAP_GROWTH_STEP
        : needed + (SCRIPT_HEAP_GROWTH_STEP - 1u)
              - (needed + (SCRIPT_HEAP_GROWTH_STEP - 1u))
                  % SCRIPT_HEAP_GROWTH_STEP;
    if (step > runtime->heap_growth_ceiling - limit)
        step = runtime->heap_growth_ceiling - limit;
    reason = 1;
    /* Headroom already granted under the current limit can still be drawn
       from the Budget after the raise, so it is not spare: counting it let
       the realm end up to one unused step below the page reserve. */
    size_t granted = live < limit ? limit - live : 0;
    size_t wanted = runtime->heap_growth_reserve > SIZE_MAX - granted
            || runtime->heap_growth_reserve + granted > SIZE_MAX - step
        ? SIZE_MAX : runtime->heap_growth_reserve + granted + step;
    /* Optional caches (module bytecode, decoded images, responses, layout
       reuse, optional render tiles, rebuildable rasters) give way to the live
       page before growth is refused. Heap growth only runs from QuickJS
       malloc/realloc, never inside a layout build or foreground frame paint. */
    if (wanted < SIZE_MAX)
        (void) budget_make_room_between_builds(runtime->budget, wanted);
    size_t free_bytes = budget_remaining(runtime->budget);
    /* Then the cached bodies of classic/module scripts, as much as this step
       needs: the page compiled them, and a revisit can fetch them again. */
    if (free_bytes < wanted) {
        script_runtime_release_script_bodies(runtime, wanted - free_bytes);
        free_bytes = budget_remaining(runtime->budget);
    }
    /* Then preloaded script responses no script has consumed yet: their
       consumer, if one comes, fetches the URL itself. */
    if (free_bytes < wanted) {
        (void) script_runtime_release_preloaded_scripts(
            runtime, wanted - free_bytes);
        free_bytes = budget_remaining(runtime->budget);
    }
    /* Then the body of the script running now: compiled before it started,
       it is read again only by a refetch. Its cached copy, if any, is then
       the cache's alone. */
    if (free_bytes < wanted && runtime->running_source.release != NULL) {
        ScriptSourceReleaseFn release = runtime->running_source.release;
        runtime->running_source.release = NULL;
        release(runtime->running_source.opaque);
        runtime->running_source.released = true;
        runtime->result.script_body_sources_released++;
        js_rt_saturating_add_size(
            &runtime->result.script_body_sources_released_bytes,
            runtime->running_source.length);
        free_bytes = budget_remaining(runtime->budget);
        if (free_bytes < wanted) {
            script_runtime_release_script_bodies(runtime,
                                                 wanted - free_bytes);
            free_bytes = budget_remaining(runtime->budget);
        }
    }
    /* Last, retained function source no uncompiled function needs gives
       way before growth is refused (js_runtime_evaluation.c, "Function source
       outside the heap"): unlike a body, dropped text is not fetched
       again. Compression allocates only Budget memory (smaller than what
       it frees), as the memory rescue below does. */
    if ((runtime->source_store != NULL
         || runtime->lazy_webpack_bundles != NULL)
        && runtime->heap_growth_reserve <= SIZE_MAX - granted
        && runtime->heap_growth_reserve + granted <= SIZE_MAX - needed
        && free_bytes < runtime->heap_growth_reserve + granted + needed) {
        (void) js_rt_source_store_relieve(
            runtime, runtime->heap_growth_reserve + granted + needed
                         - free_bytes);
        free_bytes = budget_remaining(runtime->budget);
    }
    if (free_bytes <= runtime->heap_growth_reserve
        || free_bytes - runtime->heap_growth_reserve <= granted) goto refuse;
    size_t spare = free_bytes - runtime->heap_growth_reserve - granted;
    reason = 3;
    if (step > spare) step = spare;
    if (step < needed || step > SIZE_MAX - runtime->base_memory_limit)
        goto refuse;
    runtime->base_memory_limit += step;
    runtime->heap_growth_bytes += step;
    runtime->heap_growth_raises++;
    size_t raised = script_runtime_current_limit(runtime);
    if (raised > runtime->heap_growth_peak_limit)
        runtime->heap_growth_peak_limit = raised;
    /* When less than one more growth step of page Budget remains, arm the
       automatic GC threshold slightly below the new limit so a safe object
       allocation collects uncollected garbage before a raw js_malloc slams
       into the Budget ceiling. Never lower below live + 64 KiB so we do not
       collect on every single allocation. */
    if (spare - step < SCRIPT_HEAP_GROWTH_STEP && runtime->runtime != NULL
        && !runtime->bridge.deterministic_clock) {
        size_t margin = 256u * 1024u;
        size_t target = raised > margin ? raised - margin : raised;
        size_t floor_t = live > SIZE_MAX - (64u * 1024u)
            ? SIZE_MAX : live + (64u * 1024u);
        if (target < floor_t) target = floor_t < raised ? floor_t : raised;
        size_t current_gc = JS_GetGCThreshold(runtime->runtime);
        if (current_gc > target) {
            JS_SetGCThreshold(runtime->runtime, target);
        }
    }
    return raised;
refuse:
    runtime->heap_growth_refusals++;
    runtime->heap_growth_refused_bytes = needed;
    runtime->heap_growth_refused_reason = reason;
    /* The one exception to "no allocation" here: a bounded copy of the body
       from the page Budget (never the QuickJS heap), at most a few times
       per realm. */
    js_rt_memory_rescue_capture(runtime);
    return 0;
}

void script_runtime_offer_source_release(ScriptRuntime *runtime,
                                         ScriptSourceReleaseFn release,
                                         void *opaque)
{
    if (runtime == NULL) return;
    runtime->source_release = release;
    runtime->source_release_opaque = opaque;
    runtime->source_released = false;
}

bool script_runtime_source_released(const ScriptRuntime *runtime)
{
    return runtime != NULL && runtime->source_released;
}

bool script_runtime_withdraw_source_release(ScriptRuntime *runtime)
{
    if (runtime == NULL) return false;
    bool released = runtime->source_released;
    runtime->source_release = NULL;
    runtime->source_release_opaque = NULL;
    runtime->source_released = false;
    return released;
}

/* Collection pacing wants garbage headroom above the live graph, but the
   limit only grows when an allocation fails it, and a page that mostly
   allocates garbage never fails it: every collection then reclaims just
   below a limit that sits a sliver above live, and the realm collects its
   whole heap every few hundred KiB. Raise the limit toward `want` at a safe
   point while the page Budget has spare memory above its reserve; under
   pressure this does nothing and pacing stays tight. Never evicts caches. */
void script_runtime_heap_pregrow(ScriptRuntime *runtime, size_t want)
{
    if (runtime == NULL || !runtime->heap_growth_enabled
        || runtime->budget == NULL) return;
    size_t limit = script_runtime_current_limit(runtime);
    if (want > runtime->heap_growth_ceiling)
        want = runtime->heap_growth_ceiling;
    if (want <= limit) return;
    size_t free_bytes = budget_remaining(runtime->budget);
    size_t granted = script_runtime_heap_remaining(runtime);
    if (free_bytes <= runtime->heap_growth_reserve
        || free_bytes - runtime->heap_growth_reserve <= granted) return;
    size_t step = want - limit;
    size_t spare = free_bytes - runtime->heap_growth_reserve - granted;
    if (step > spare) step = spare - spare % SCRIPT_HEAP_GROWTH_STEP;
    if (step < SCRIPT_HEAP_GROWTH_STEP) return;
    runtime->base_memory_limit += step;
    runtime->heap_growth_bytes += step;
    runtime->heap_growth_pregrows++;
    size_t raised = script_runtime_current_limit(runtime);
    if (raised > runtime->heap_growth_peak_limit)
        runtime->heap_growth_peak_limit = raised;
    JS_SetMemoryLimit(runtime->runtime, raised);
}

/* The automatic-collection growth percentage knob
   (TILEFINCH_JS_GC_GROWTH_PCT, which the PSP app exports from boot.cfg),
   read once for the process: -1 when unset, otherwise at least 0. Every
   reader (the pacing hook, the threshold re-arm, growth returns and
   deterministic replay) goes through here. */
long js_rt_gc_growth_knob(void)
{
    static bool resolved;
    static long knob;
    if (!resolved) {
        const char *value = getenv("TILEFINCH_JS_GC_GROWTH_PCT");
        knob = value == NULL ? -1 : atol(value);
        if (value != NULL && knob < 0) knob = 0;
        resolved = true;
    }
    return knob;
}

/* QuickJS's unconstrained threshold growth can reach a realm's hard
   ceiling before collecting dead cyclic browser state. A 125% live-heap
   threshold remains logarithmic while there is room, then the reserve
   clamp (runtime_apply_gc_slack) leaves ordinary event construction
   headroom. 0 leaves QuickJS's own pacing. */
#define SCRIPT_GC_DEFAULT_GROWTH_PCT 125
long js_rt_gc_growth_pct(void)
{
    long knob = js_rt_gc_growth_knob();
    return knob < 0 ? SCRIPT_GC_DEFAULT_GROWTH_PCT : knob;
}

/* Lab: a fixed GC-threshold slack in KiB (TILEFINCH_JS_GC_SLACK_KB),
   0 when unset. */
long js_rt_gc_slack_kb(void)
{
    static bool resolved;
    static long slack_kb;
    if (!resolved) {
        const char *value = tilefinch_lab_getenv("TILEFINCH_JS_GC_SLACK_KB");
        slack_kb = value == NULL ? 0 : atol(value);
        if (slack_kb < 0) slack_kb = 0;
        resolved = true;
    }
    return slack_kb;
}

/* A full collection marks the whole live graph, so it pays for itself only
   after enough allocation: at least a sixteenth of the live heap (and 256
   KiB). Less than that between collections is collection thrash. */
#define SCRIPT_GC_AMORTIZED_MINIMUM (256u * 1024u)
/* Starved automatic collections (less than an amortized step of headroom
   left below the limit) that also freed little, per advance and stage, in
   a realm that cannot grow: first at QuickJS's own spacing, then only at
   exhaustion, then not at all until the next advance, when the refusal
   reports exhaustion. A starved collection that frees a useful amount
   (garbage churn near the limit) is progress and resets the count. */
#define SCRIPT_GC_STARVED_STAGE 8u
#define SCRIPT_GC_INEFFECTIVE_MINIMUM (64u * 1024u)

/* Lab A/B switch: TILEFINCH_JS_GC_PACING=0 restores the collection
   behavior before amortized pacing (QuickJS's threshold re-arm and the
   pressure collections before every compile). */
static bool js_rt_gc_pacing_disabled(void)
{
    static int disabled = -1;
    if (disabled < 0) {
        const char *value = tilefinch_lab_getenv("TILEFINCH_JS_GC_PACING");
        disabled = value != NULL && strcmp(value, "0") == 0;
    }
    return disabled != 0;
}

size_t js_rt_gc_amortized_step(size_t live)
{
    size_t step = live / 16u;
    return step < SCRIPT_GC_AMORTIZED_MINIMUM ? SCRIPT_GC_AMORTIZED_MINIMUM
                                              : step;
}

bool js_rt_gc_due(const ScriptRuntime *runtime)
{
    if (runtime == NULL || runtime->heap_collections == 0
        || js_rt_gc_pacing_disabled()) return true;
    size_t now = script_runtime_heap_used(runtime);
    size_t after = runtime->heap_live_after_gc;
    size_t step = js_rt_gc_amortized_step(after);
    if (now > after && now - after >= step) return true;
    /* Refcount frees and shrinking blocks can return older allocations,
       masking new cyclic garbage even when the heap did not grow.
       Only an undercount of a step or more makes it due: a step's worth of
       blocks allocated since and still live (all a collection can find
       among them) while at least a step of older data was freed. New data
       alone, with little freed, is the page growing, which net growth
       already paces. */
    const BudgetQuickJSPool *pool = runtime->quickjs_pool;
    return budget_quickjs_pool_new_live(pool) >= step
        && budget_quickjs_pool_old_freed(pool) >= step;
}

/* After every collection the allocation threshold runs (JS_SetGCPacingHook).
   QuickJS re-arms at half the remaining headroom, so as live data
   approaches the limit (a growable realm's limit rises only 512 KiB at a
   time, when an allocation fails it) the heap is collected every few
   hundred KiB, each time a full mark of 10-16 MB that frees nothing
   (xe.com on the PSP: 165 collections, 25.6 s of one 27.7 s task).

   QuickJS's spacing stands while it leaves an amortized step (a sixteenth
   of the live heap). Below that the heap is starved. Where collections
   still free garbage (churn), keep QuickJS's spacing: collecting early is
   what keeps that garbage under the limit. Where they free almost nothing
   (live data growing toward the limit), collecting early is pure cost: a
   realm that can still grow collects once per growth step instead of a
   dozen times; a realm that cannot stops collecting for the rest of the
   advance after a bounded number, so a heap that truly cannot fit reaches
   the allocation refusal (and memory rescue) promptly instead of
   thrashing. The limit itself is never raised here: growth stays on
   demand, under the page reserve. */
size_t js_rt_gc_pacing(void *opaque, size_t live, size_t limit,
                              size_t proposed)
{
    ScriptRuntime *runtime = opaque;
    if (runtime == NULL || js_rt_gc_growth_pct() == 0
        || js_rt_gc_pacing_disabled())
        return proposed;
    size_t available = script_runtime_heap_available(runtime);
    size_t real_ceiling = live > SIZE_MAX - available
        ? SIZE_MAX : live + available;
    /* Keep a 256 KiB safety margin below the real Budget-backed ceiling when
       possible, so raw js_malloc (which does not trigger GC) does not hit the
       wall while megabytes of cyclic garbage sit uncollected. */
    size_t safe_ceiling = real_ceiling > SCRIPT_GC_AMORTIZED_MINIMUM
        ? real_ceiling - SCRIPT_GC_AMORTIZED_MINIMUM : real_ceiling;
    /* Script text moved to the function-source store (js_runtime_evaluation.c,
       "Function source outside the heap") was part of `live` when it sat
       in the heap. Without it QuickJS re-arms (at half of live) sooner and
       collects the same object graph more often for the same allocation;
       space collections as if the text were still live, up to the safe
       ceiling. */
    size_t text_cap = limit < safe_ceiling ? limit : safe_ceiling;
    size_t text = (script_source_store_text_bytes(runtime->source_store)
                   + runtime->lazy_webpack_external_text_bytes) / 2u;
    if (text != 0 && proposed > live && proposed < text_cap) {
        proposed = text > text_cap - proposed ? text_cap : proposed + text;
    }
    /* QuickJS's own re-arm (half the live heap, or half the remaining
       headroom near the limit) stands while it leaves an amortized step,
       and always far from the limit (a small heap early in startup). */
    if ((proposed > live && proposed - live >= js_rt_gc_amortized_step(live))
        || (live < limit && live <= limit - live)) {
        runtime->gc_task_starved = 0;
        if (safe_ceiling > live && proposed > safe_ceiling)
            return safe_ceiling;
        return proposed;
    }
    runtime->gc_pacing_starved++;
    /* Growable: the limit can still take a whole growth step, and has not
       refused one this advance. */
    size_t remaining = script_runtime_heap_remaining(runtime);
    bool growable = runtime->heap_growth_enabled
        && available > remaining
        && available - remaining >= SCRIPT_HEAP_GROWTH_STEP
        && runtime->heap_growth_refusals == runtime->gc_advance_refusals;
    size_t freed = runtime->gc_live_before > live
        ? runtime->gc_live_before - live : 0;
    size_t ineffective = live / 64u < SCRIPT_GC_INEFFECTIVE_MINIMUM
        ? SCRIPT_GC_INEFFECTIVE_MINIMUM : live / 64u;
    /* Churn: collecting early is what keeps the garbage out of the
       limit. Keep QuickJS's spacing. */
    if (freed >= ineffective) {
        runtime->gc_task_starved = 0;
        if (safe_ceiling > live && proposed > safe_ceiling)
            return safe_ceiling;
        return proposed;
    }
    runtime->gc_task_starved++;
    /* Normally collect one step past the current limit. On large heaps
       scanning the entire graph every fixed increment becomes quadratic.
       Only space ineffective scans by a sixteenth of live when that spans
       more than four increments and twice that much room remains above
       the reserve. Growth itself is still granted one step at a time.
       The small-heap and near-refusal paths are unchanged. */
    if (growable) {
        size_t step = js_rt_gc_amortized_step(live);
        size_t target;
        if ((step > 4u * SCRIPT_HEAP_GROWTH_STEP && step <= available / 2u)
            || (runtime->gc_task_starved >= 2u
                && step >= SCRIPT_HEAP_GROWTH_STEP
                && step <= available / 2u)) {
            /* A sustained burst of live allocations can otherwise scan the
               growing graph many times inside one author callback. Back off
               after repeated misses, keeping a second interval free. */
            if (runtime->gc_task_starved >= 2u && step <= available / 4u)
                step *= 2u;
            target = step > SIZE_MAX - live ? SIZE_MAX : live + step;
            size_t min_target = limit > SIZE_MAX - SCRIPT_HEAP_GROWTH_STEP
                ? SIZE_MAX : limit + SCRIPT_HEAP_GROWTH_STEP;
            if (target < min_target) target = min_target;
        } else {
            target = limit > SIZE_MAX - SCRIPT_HEAP_GROWTH_STEP
                ? SIZE_MAX : limit + SCRIPT_HEAP_GROWTH_STEP;
        }
        if (safe_ceiling > live && target > safe_ceiling)
            target = safe_ceiling;
        return target;
    }
    /* JS_SetGCThreshold semantics: a threshold at the limit collects only
       when an object allocation would otherwise not fit. */
    if (runtime->gc_task_starved <= SCRIPT_GC_STARVED_STAGE) return proposed;
    if (runtime->gc_task_starved == SCRIPT_GC_STARVED_STAGE + 1u)
        runtime->gc_pacing_backoffs++;
    if (runtime->gc_task_starved <= 2u * SCRIPT_GC_STARVED_STAGE)
        return limit;
    return SIZE_MAX;
}

void script_runtime_enable_heap_growth(ScriptRuntime *runtime,
                                       size_t ceiling, size_t page_reserve)
{
    if (runtime == NULL || runtime->quickjs_pool == NULL) return;
    runtime->heap_growth_enabled = ceiling > runtime->base_memory_limit;
    runtime->heap_growth_floor = runtime->base_memory_limit;
    runtime->heap_growth_ceiling = ceiling;
    runtime->heap_growth_reserve = page_reserve;
    runtime->heap_growth_peak_limit = script_runtime_current_limit(runtime);
    budget_quickjs_pool_set_limit_growth(
        runtime->quickjs_pool,
        runtime->heap_growth_enabled ? js_rt_heap_growth_hook : NULL,
        runtime);
}

size_t script_runtime_heap_available(const ScriptRuntime *runtime)
{
    size_t remaining = script_runtime_heap_remaining(runtime);
    if (runtime == NULL || !runtime->heap_growth_enabled
        || runtime->budget == NULL) return remaining;
    size_t limit = script_runtime_current_limit(runtime);
    if (limit >= runtime->heap_growth_ceiling) return remaining;
    size_t free_bytes = budget_remaining(runtime->budget);
    if (free_bytes <= runtime->heap_growth_reserve) return remaining;
    size_t growable = free_bytes - runtime->heap_growth_reserve;
    if (growable > runtime->heap_growth_ceiling - limit)
        growable = runtime->heap_growth_ceiling - limit;
    return remaining > SIZE_MAX - growable ? SIZE_MAX : remaining + growable;
}

/* The heap a compile could reach after `budget_taken_first` more Budget
   bytes are taken. With `count_stored_text`, as if the function text kept
   in the source store were in the heap (the unstripped realm): the heap
   would hold all of it, past the current limit if need be, and the Budget
   would hold only what the store keeps in fewer bytes (compressed blocks)
   on top of what it already holds. The store's own bytes are already out
   of the free Budget, so they are not taken again. */
static size_t js_rt_heap_reachable_raw(const ScriptRuntime *runtime,
                                       size_t budget_taken_first,
                                       size_t budget_freed_first,
                                       bool count_stored_text)
{
    if (runtime == NULL || runtime->runtime == NULL
        || runtime->quickjs_pool == NULL || runtime->budget == NULL)
        return 0;
    size_t remaining = script_runtime_heap_remaining(runtime);
    size_t limit = script_runtime_current_limit(runtime);
    size_t ceiling_room = runtime->heap_growth_enabled
            && limit < runtime->heap_growth_ceiling
        ? runtime->heap_growth_ceiling - limit : 0;
    size_t taken = budget_taken_first;
    if (count_stored_text && runtime->source_store != NULL) {
        ScriptSourceStoreStats stats;
        script_source_store_stats(runtime->source_store, &stats);
        size_t text = stats.text_bytes;
        size_t in_limit = text < remaining ? text : remaining;
        remaining -= in_limit;
        /* Text past the headroom would have raised the limit. */
        size_t past_limit = text - in_limit;
        ceiling_room = ceiling_room > past_limit
            ? ceiling_room - past_limit : 0;
        size_t unheld = text > stats.held_bytes
            ? text - stats.held_bytes : 0;
        taken = taken > SIZE_MAX - unheld ? SIZE_MAX : taken + unheld;
    }
    size_t free_bytes = budget_remaining(runtime->budget);
    free_bytes = free_bytes > SIZE_MAX - budget_freed_first
        ? SIZE_MAX : free_bytes + budget_freed_first;
    free_bytes = free_bytes > taken ? free_bytes - taken : 0;
    /* Allocations under the current limit still come from the page
       Budget: headroom the Budget cannot back is not reachable. */
    size_t reachable = remaining < free_bytes ? remaining : free_bytes;
    /* Growth as js_rt_heap_growth_hook grants it: only Budget above the
       growth reserve and above the headroom already granted under the
       limit (which is drawn from the same Budget) is spare. */
    if (ceiling_room != 0
        && free_bytes > runtime->heap_growth_reserve
        && free_bytes - runtime->heap_growth_reserve > remaining) {
        size_t spare = free_bytes - runtime->heap_growth_reserve - remaining;
        if (spare > ceiling_room) spare = ceiling_room;
        reachable = reachable > SIZE_MAX - spare
            ? SIZE_MAX : reachable + spare;
    }
    return reachable;
}

size_t script_runtime_heap_reachable(const ScriptRuntime *runtime,
                                     size_t budget_taken_first)
{
    return js_rt_heap_reachable_raw(runtime, budget_taken_first, 0, true);
}

size_t script_runtime_heap_reachable_after_release(
    const ScriptRuntime *runtime, size_t budget_freed)
{
    return js_rt_heap_reachable_raw(runtime, 0, budget_freed, true);
}

size_t script_runtime_heap_obtainable(const ScriptRuntime *runtime)
{
    return js_rt_heap_reachable_raw(runtime, 0, 0, false);
}

/* The free page Budget the realm needs before it can obtain `wanted` more
   heap (script_runtime_heap_obtainable): `wanted` itself while it fits
   under the current limit, and past that the growth reserve as well, which
   growth leaves after backing the whole request. SIZE_MAX when no Budget
   gives it: the limit cannot grow that far, or the page Budget is smaller. */
static size_t js_rt_heap_budget_needed(const ScriptRuntime *runtime,
                                       size_t wanted)
{
    size_t room = script_runtime_heap_remaining(runtime);
    size_t needed = wanted;
    if (wanted > room) {
        size_t limit = script_runtime_current_limit(runtime);
        if (!runtime->heap_growth_enabled
            || limit >= runtime->heap_growth_ceiling
            || wanted - room > runtime->heap_growth_ceiling - limit
            || runtime->heap_growth_reserve > SIZE_MAX - wanted)
            return SIZE_MAX;
        needed += runtime->heap_growth_reserve;
    }
    return needed <= runtime->budget->limit ? needed : SIZE_MAX;
}

size_t js_rt_reclaim_cached_responses_for_heap(ScriptRuntime *runtime,
                                               size_t wanted)
{
    if (runtime == NULL || runtime->budget == NULL
        || runtime->session == NULL
        || runtime->session->budget != runtime->budget) return 0;
    size_t needed = js_rt_heap_budget_needed(runtime, wanted);
    size_t free_bytes = budget_remaining(runtime->budget);
    if (needed == SIZE_MAX || needed <= free_bytes) return 0;
    /* Evicting what others still hold frees nothing: when all of it could
       not cover the shortfall, the cache stays. */
    if (browser_session_cache_reclaimable_bytes(runtime->session)
        < needed - free_bytes) return 0;
    return browser_session_cache_reclaim(runtime->session,
                                         needed - free_bytes);
}

void script_runtime_reclaim_heap_headroom(ScriptRuntime *runtime,
                                          size_t wanted)
{
    if (runtime == NULL || runtime->budget == NULL) return;
    size_t free_needed = js_rt_heap_budget_needed(runtime, wanted);
    if (free_needed == SIZE_MAX) return;
    size_t free_bytes = budget_remaining(runtime->budget);
    if (free_needed > free_bytes)
        (void) script_runtime_reclaim_for_admission(
            runtime, free_needed - free_bytes, true);
    /* Then the session's other cached responses (stylesheets, images,
       data, script bodies with bytecode attached): optional, and the
       alternative here is stopping the realm. The failed task's own memory
       is gone by now: its body went with its task, or above with the
       cache's sole-owned script bodies, and its garbage with the
       collection before this. */
    (void) js_rt_reclaim_cached_responses_for_heap(runtime, wanted);
}

void js_rt_make_room_for_compile(ScriptRuntime *runtime, size_t heap_bytes,
                                 size_t budget_bytes)
{
    size_t needed = js_rt_heap_budget_needed(runtime, heap_bytes);
    if (needed == SIZE_MAX) return;
    size_t free_bytes = budget_remaining(runtime->budget);
    bool budget_short = free_bytes < budget_bytes;
    if (needed < budget_bytes) needed = budget_bytes;
    if (needed > free_bytes
        && script_runtime_admission_reclaimable(runtime, budget_short)
               >= needed - free_bytes)
        (void) script_runtime_reclaim_for_admission(
            runtime, needed - free_bytes, budget_short);
    (void) js_rt_reclaim_cached_responses_for_heap(runtime, heap_bytes);
}

size_t script_runtime_heap_admission_available(const ScriptRuntime *runtime)
{
    size_t available = script_runtime_heap_available(runtime);
    if (runtime == NULL || runtime->source_store == NULL) return available;
    /* The text would be in the heap (the store's, and lazy-webpack factory
       text named by external id); what holds it now is counted in the
       Budget (the store), or already was (a factory's compressed copy), so
       this is never above what the unstripped realm had. */
    size_t text = script_source_store_text_bytes(runtime->source_store);
    text = text > SIZE_MAX - runtime->lazy_webpack_external_text_bytes
        ? SIZE_MAX : text + runtime->lazy_webpack_external_text_bytes;
    return available > text ? available - text : 0;
}

void script_runtime_heap_growth(const ScriptRuntime *runtime,
                                ScriptHeapGrowth *growth)
{
    if (growth == NULL) return;
    memset(growth, 0, sizeof(*growth));
    if (runtime == NULL) return;
    growth->floor = runtime->heap_growth_enabled
        ? runtime->heap_growth_floor : runtime->base_memory_limit;
    growth->limit = script_runtime_current_limit(runtime);
    growth->peak_limit = runtime->heap_growth_peak_limit;
    growth->grown = runtime->heap_growth_bytes;
    growth->raises = runtime->heap_growth_raises;
    growth->pregrows = runtime->heap_growth_pregrows;
    growth->refusals = runtime->heap_growth_refusals;
    growth->returns = runtime->heap_growth_returns;
    growth->refused_bytes = runtime->heap_growth_refused_bytes;
    growth->refused_reason = runtime->heap_growth_refused_reason;
    growth->reentrant_checkpoints = runtime->reentrant_checkpoints_skipped;
    growth->collections = runtime->heap_collections;
    growth->threshold_collections = runtime->gc_threshold_collections;
    growth->max_advance_collections = runtime->gc_advance_collections_max;
    size_t open_advance = runtime->heap_collections
        - runtime->gc_advance_collections_begin;
    if (open_advance > growth->max_advance_collections)
        growth->max_advance_collections = open_advance;
    growth->max_checkpoint_collections =
        runtime->gc_checkpoint_collections_max;
    growth->pacing_starved = runtime->gc_pacing_starved;
    growth->pacing_backoffs = runtime->gc_pacing_backoffs;
    growth->collection_us = runtime->gc_total_ns / UINT64_C(1000);
    if (runtime->runtime != NULL) {
        JSLazyFunctionStats stats;
        JS_GetLazyFunctionStats(runtime->runtime, &stats);
        growth->lazy_compile_failures = (size_t) stats.compile_failures;
    }
    growth->source_committed = runtime->bridge.script_quota_bytes;
    growth->source_limit = runtime->bridge.maximum_script_bytes;
    growth->source_raises = runtime->bridge.script_quota_pressure_raises;
}

bool script_runtime_grow_heap_limit(ScriptRuntime *runtime,
                                    size_t additional, size_t ceiling)
{
    if (runtime == NULL || runtime->runtime == NULL || additional == 0
        || runtime->base_memory_limit >= ceiling) return false;
    if (additional > ceiling - runtime->base_memory_limit)
        additional = ceiling - runtime->base_memory_limit;
    runtime->base_memory_limit += additional;
    size_t limit = runtime->base_memory_limit;
    if (runtime->boot_window_active) {
        limit = runtime->boot_window_bytes > SIZE_MAX - limit
            ? SIZE_MAX : limit + runtime->boot_window_bytes;
    }
    JS_SetMemoryLimit(runtime->runtime, limit);
    return true;
}

size_t script_runtime_boot_window_checks(const ScriptRuntime *runtime)
{
    return runtime == NULL ? 0 : runtime->boot_window_checks;
}

void script_runtime_lazy_function_counts(const ScriptRuntime *runtime,
                                         size_t *deferred, size_t *compiled)
{
    size_t deferred_count = 0, compiled_count = 0;
    if (runtime != NULL && runtime->runtime != NULL) {
        JSLazyFunctionStats stats;
        JS_GetLazyFunctionStats(runtime->runtime, &stats);
        deferred_count = (size_t) (stats.deferred + stats.restored);
        compiled_count = (size_t) stats.compiled;
    }
    if (deferred != NULL) *deferred = deferred_count;
    if (compiled != NULL) *compiled = compiled_count;
}

size_t script_runtime_heap_rejections(const ScriptRuntime *runtime)
{
    if (runtime == NULL) return 0;
    /* Rejections inside a compile that was abandoned as a memory refusal
       left the realm intact; they are not exhaustion. */
    size_t count = budget_quickjs_pool_rejection_count(runtime->quickjs_pool);
    return count > runtime->compile_heap_rejections_absorbed
        ? count - runtime->compile_heap_rejections_absorbed : 0;
}

size_t script_runtime_allocation_refusals(const ScriptRuntime *runtime)
{
    if (runtime == NULL) return 0;
    size_t limit = script_runtime_heap_rejections(runtime);
    size_t budget = budget_quickjs_pool_budget_refusal_count(
        runtime->quickjs_pool);
    js_rt_saturating_add_size(&budget, runtime->delivery_refusals);
    return limit > SIZE_MAX - budget ? SIZE_MAX : limit + budget;
}

void js_rt_note_delivery_refusal(ScriptRuntime *runtime)
{
    js_rt_saturating_add_size(&runtime->delivery_refusals, 1);
}

void script_runtime_last_allocation_refusal(const ScriptRuntime *runtime,
    size_t *old_bytes, size_t *new_bytes, size_t *live_bytes)
{
    BudgetQuickJSActivity activity = {0};
    if (runtime != NULL) budget_quickjs_pool_activity(runtime->quickjs_pool, &activity);
    if (old_bytes != NULL) *old_bytes = activity.rejected_old_bytes;
    if (new_bytes != NULL) *new_bytes = activity.rejected_new_bytes;
    if (live_bytes != NULL) *live_bytes = activity.rejected_live_bytes;
}

bool script_runtime_last_slice_interrupted(const ScriptRuntime *runtime)
{
    return runtime != NULL && runtime->result.interrupted;
}

bool script_runtime_last_script_author_error(const ScriptRuntime *runtime)
{
    return runtime != NULL && runtime->last_script_author_error;
}

size_t script_runtime_inline_execution_reserve(
    const ScriptRuntime *runtime, size_t source_length)
{
    if (runtime == NULL || runtime->runtime == NULL) return 0;
    const uint64_t minimum = SCRIPT_ADMISSION_EXECUTION_RESERVE_BYTES;
    const uint64_t maximum = 2u * 1024u * 1024u;
    const uint64_t qualified_minimum = 4u * 1024u * 1024u;
    uint64_t limit = runtime->base_memory_limit;
    if (runtime->boot_window_active) {
        limit = runtime->boot_window_bytes > UINT64_MAX - limit
            ? UINT64_MAX : limit + runtime->boot_window_bytes;
    }
    if (limit < qualified_minimum) return 0;
    /* A fixed half-heap reserve made a small late inline script disappear
       whenever platform/test-library state happened to occupy just over half
       the heap. Scale the prospective expansion with source size while
       retaining a 512 KiB floor for DOM work and a 2 MiB ceiling for large
       bootstraps. This remains conservative on PSP without making execution
       depend on incidental pre-script heap occupancy. */
    uint64_t source_bytes = (uint64_t) source_length;
    uint64_t expansion = source_bytes > UINT64_MAX / 4u
        ? UINT64_MAX : source_bytes * 4u;
    uint64_t reserve = minimum;
    if (expansion > reserve) reserve = expansion;
    if (reserve > maximum) reserve = maximum;
    if (reserve > limit / 2u) reserve = limit / 2u;
    return reserve > SIZE_MAX ? SIZE_MAX : (size_t) reserve;
}

void script_runtime_bound_allocator_cache(ScriptRuntime *runtime,
                                          size_t small_class_limit,
                                          size_t large_class_limit)
{
    if (runtime == NULL) return;
    budget_quickjs_pool_set_cache_limits(
        runtime->quickjs_pool, small_class_limit, large_class_limit);
}

bool script_runtime_commit_same_document(ScriptRuntime *runtime,
                                         const char *url,
                                         const char *old_url,
                                         ScriptResult *result)
{
    if (runtime == NULL || url == NULL || old_url == NULL) return false;
    if (!js_rt_bridge_set_document_url(&runtime->bridge, url)) return false;
    JSValue arguments[2] = {
        JS_NewString(runtime->context, url),
        JS_NewString(runtime->context, old_url)
    };
    bool committed = !JS_IsException(arguments[0])
        && !JS_IsException(arguments[1])
        && js_runtime_call_host(runtime, SCRIPT_HOST_COMMIT_SAME_DOCUMENT, 2,
                        arguments, NULL);
    JS_FreeValue(runtime->context, arguments[1]);
    JS_FreeValue(runtime->context, arguments[0]);
    /* Native history is authoritative and has already committed. A throwing
       hashchange listener may fail the advisory callback, but rolling only
       the bridge URL back would split location/baseURI from native history. */
    if (!committed) {
        if (runtime->result.error[0] == '\0') {
            js_rt_record_exception(runtime->context, &runtime->result);
        } else if (JS_HasException(runtime->context)) {
            JSValue exception = JS_GetException(runtime->context);
            JS_FreeValue(runtime->context, exception);
        }
    }
    js_rt_runtime_update_result(runtime, result);
    return committed;
}

bool script_runtime_restore_same_document(ScriptRuntime *runtime,
                                          uint32_t position,
                                          const char *url,
                                          const char *old_url,
                                          bool *restore_view,
                                          ScriptResult *result)
{
    if (runtime == NULL || url == NULL || old_url == NULL) return false;
    if (!js_rt_bridge_set_document_url(&runtime->bridge, url)) return false;
    JSValue arguments[3] = {
        JS_NewString(runtime->context, url),
        JS_NewString(runtime->context, old_url),
        JS_NewUint32(runtime->context, position)
    };
    JSValue automatic = JS_UNDEFINED;
    bool restored = !JS_IsException(arguments[0])
        && !JS_IsException(arguments[1])
        && js_runtime_call_host(runtime, SCRIPT_HOST_RESTORE_SAME_DOCUMENT, 3,
                        arguments, &automatic);
    if (restored && JS_IsBool(automatic) && !JS_ToBool(runtime->context, automatic)) {
        /* The native cursor moved before dispatch. Publish the actual
           viewport even if the handler left it exactly where it was. */
        runtime->bridge.scroll_y = runtime->bridge.page_scroll_y;
        runtime->bridge.scroll_requested = true;
        *restore_view = false;
    }
    JS_FreeValue(runtime->context, automatic);
    JS_FreeValue(runtime->context, arguments[1]);
    JS_FreeValue(runtime->context, arguments[0]);
    /* popstate/hashchange delivery is likewise advisory after native history
       restoration. Keep the bridge at the restored URL even when a handler
       throws so all URL and base views remain coherent. */
    if (!restored && runtime->result.error[0] == '\0')
        js_rt_record_exception(runtime->context, &runtime->result);
    js_rt_runtime_update_result(runtime, result);
    return restored;
}

static void capture_cached_error_source(ScriptRuntime *runtime)
{
    if (runtime == NULL || runtime->session == NULL
        || runtime->result.error_source_context[0] != '\0') return;
    const char *open = strchr(runtime->result.error, '(');
    const char *close = open == NULL ? NULL : strchr(open, ')');
    if (close == NULL) return;
    const char *column_colon = close;
    while (column_colon > open && column_colon[-1] != ':') column_colon--;
    if (column_colon == open) return;
    const char *line_colon = column_colon - 1;
    while (line_colon > open && line_colon[-1] != ':') line_colon--;
    if (line_colon == open) return;
    size_t url_length = (size_t) ((line_colon - 1) - (open + 1));
    if (url_length == 0 || url_length >= 2048) return;
    char url[2048];
    memcpy(url, open + 1, url_length);
    url[url_length] = '\0';
    const BrowserCacheEntry *entry = browser_session_cache_lookup(
        runtime->session, url);
    if (entry != NULL) {
        js_rt_capture_error_source_context((const char *) entry->data,
                                     entry->length, url,
                                     &runtime->result);
    }
}

#include "js_runtime/heavy_pages.inc"
#include "js_runtime/document_evaluation.inc"

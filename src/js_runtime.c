#include "js_runtime/js_runtime_private.h"

#include "js_runtime/bridge_state.inc"

/* What the deterministic replay derivation fixed for one realm before
   anything was allocated (runtime_create_derive_replay). */
typedef struct {
    bool deterministic;
    uint64_t seed;
    uint64_t clock_origin_ms;
} RuntimeReplayDerivation;

/* Rejects options no realm can be created from; clears `result` once the
   arguments can be trusted with it. */
static bool runtime_create_check_options(
    const PocDocument *document, const Budget *budget,
    const ScriptRuntimeOptions *options, ScriptResult *result)
{
    if (options == NULL
        || (options->document_scope != SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL
            && options->document_scope
                   != SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME)) {
        return false;
    }
    const ViewportContext *viewport = &options->viewport;
    if (document == NULL || budget == NULL || result == NULL
        || viewport->css_width <= 0 || viewport->css_height <= 0
        || viewport->device_width <= 0 || viewport->device_height <= 0)
        return false;
    memset(result, 0, sizeof(*result));
    if (!canvas_2d_limits_valid(options->canvas_2d)) {
        snprintf(result->error, sizeof(result->error),
                 "invalid Canvas 2D limits");
        return false;
    }
#if !defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
    if (options->dynamic_code_disabled) {
        snprintf(result->error, sizeof(result->error), "%s",
                 "QuickJS build cannot enforce CSP dynamic-code policy");
        return false;
    }
#endif
    return true;
}

static bool runtime_create_derive_replay(const char *document_url,
                                         ScriptResult *result,
                                         RuntimeReplayDerivation *replay)
{
    /* Freeze and validate every input to the replay derivation before any
       realm allocation or entropy state is created.  In particular, do not
       let the bounded host buffer silently turn two distinct overlong URLs
       into the same replay identity. */
    const uint64_t replay_seed = deterministic_replay.seed;
    uint64_t replay_clock_origin_ms = 0;
    replay->deterministic = deterministic_replay.enabled;
    replay->seed = replay_seed;
    replay->clock_origin_ms = 0;
    if (replay->deterministic) {
        size_t document_url_length = 0;
        if (!replay_document_url_exact(document_url, &document_url_length)
            || document_url_length
                   >= sizeof(((ScriptRuntime *) 0)->document_url)) {
            snprintf(result->error, sizeof(result->error), "%s",
                     "deterministic replay requires an exact canonical "
                     "HTTP(S) document URL");
            return false;
        }
        const uint64_t maximum_date_ms = UINT64_C(8640000000000000);
        if (fetch_trace_clock_origin_ms(&replay_clock_origin_ms)) {
            if (replay_clock_origin_ms > maximum_date_ms) {
                snprintf(result->error, sizeof(result->error), "%s",
                         "deterministic replay clock origin exceeds the "
                         "ECMAScript Date range");
                return false;
            }
        } else {
            /* Keep a useful contemporary epoch while making every seed safe
               without unsigned addition wrap.  The bounded seed component is
               part of the fallback policy, not an entropy-stream input. */
            replay_clock_origin_ms = UINT64_C(1700000000000)
                + replay_seed % UINT64_C(31557600000);
        }
        replay->clock_origin_ms = replay_clock_origin_ms;
    }
    return true;
}

/* The one unwind for a creation that fails before
   runtime_create_bind_bridge(): frees the QuickJS context, runtime and
   allocator pool that exist, then the host. From the bridge binding on,
   script_runtime_destroy() owns the host instead. */
static ScriptRuntime *runtime_create_abandon(ScriptRuntime *host)
{
    /* No script has run, so the profile holds no atoms to free. */
    budget_free(host->budget, host->profile);
    if (host->context != NULL) JS_FreeContext(host->context);
    if (host->runtime != NULL) JS_FreeRuntime(host->runtime);
    if (host->quickjs_pool != NULL)
        (void) budget_quickjs_pool_destroy(host->quickjs_pool);
    budget_free(host->budget, host);
    return NULL;
}

/* Allocates the host and sets every field creation reads before the
   engine exists: undefined callbacks, the realm's options and clamped
   script quotas, and its document and top-level URLs. */
static ScriptRuntime *runtime_create_host(
    PocDocument *document, Budget *budget, unsigned timeout_ms,
    const char *document_url, const ScriptRuntimeOptions *options,
    ScriptResult *result)
{
    ScriptRuntime *host = budget_calloc(budget, 1, sizeof(*host));
    if (host == NULL) {
        snprintf(result->error, sizeof(result->error),
                 "could not allocate script runtime host");
        return NULL;
    }
    host->budget = budget;
    host->host_network_queue_stats = JS_UNDEFINED;
    host->host_indexed_db_stats = JS_UNDEFINED;
    host->motion_style_flushed = JS_UNDEFINED;
    host->media_update = JS_UNDEFINED;
    host->document_all_cache = JS_UNDEFINED;
    host->window_name = JS_UNDEFINED;
    host->window_status = JS_UNDEFINED;
    for (size_t i = 0; i < sizeof(host->reflect_hooks)
                               / sizeof(host->reflect_hooks[0]); i++)
        host->reflect_hooks[i] = JS_UNDEFINED;
    host->opfs_storage_manager = JS_UNDEFINED;
    host->streams_writable_stream = JS_UNDEFINED;
    host->game_audio_host_suspend = JS_UNDEFINED;
    host->game_audio_host_complete = JS_UNDEFINED;
    host->media_capture_host_event = JS_UNDEFINED;
    host->media_capture_stream_track = JS_UNDEFINED;
    host->media_capture_permission_epoch =
        tilefinch_media_capture_permission_epoch();
#ifdef TILEFINCH_GAME_AUDIO_REFERENCE
    host->game_audio_internal_slots = options->game_audio_internal_slots;
#else
    host->game_audio_internal_slots = true;
#endif
    host->function_to_string = JS_UNDEFINED;
    host->host_global = JS_UNDEFINED;
    host->host_visual_viewport = JS_UNDEFINED;
    host->host_window_dispatch = JS_UNDEFINED;
    host->host_viewport_dispatch = JS_UNDEFINED;
    host->host_event_constructor = JS_UNDEFINED;
    host->host_trusted_event = JS_UNDEFINED;
    host->dom_share = JS_UNDEFINED;
    host->viewport_resize_dispatch = JS_UNDEFINED;
#ifdef JS_RT_XHR_DIAGNOSTICS
    host->private_outcome_classifier = JS_UNDEFINED;
    host->xhr_diagnostics_install = JS_UNDEFINED;
#endif
    for (size_t callback = 0; callback < SCRIPT_HOST_CALLBACK_COUNT;
         callback++) {
        host->host_callbacks[callback] = JS_UNDEFINED;
    }
    host->bridge.current_script = JS_NULL;
    host->page_visibility_desired = true;
    host->document = document;
    if (document != NULL) {
        document->script_realm_bound = true;
        StyleAnimations *animations = document->html == NULL ? NULL
            : document_animations(lxb_dom_interface_node(document->html));
        if (animations != NULL) animations->clocked = true;
    }
    host->document_scope = options->document_scope;
    host->timeout_ms = timeout_ms;
    host->session = options->session;
    host->watchdog.result = &host->result;
    host->bridge.execution_policy = options->execution_policy;
    host->bridge.dynamic_code_allowed = !options->dynamic_code_disabled;
    host->bridge.allow_test_network_primitive_overrides =
        options->allow_test_network_primitive_overrides;
    host->interface_snapshot = !options->interface_snapshot_disabled
        && js_runtime_interface_snapshot_switch();
#ifdef JS_RT_TEST_INSTRUMENTS
    host->test_probes = !options->omit_test_probes;
#endif
#ifdef JS_RT_BOOTSTRAP_SHIPPING_TWIN
    /* The shipping copy has no probes to publish. */
    host->shipping_bootstrap = options->shipping_bootstrap_copy;
    if (host->shipping_bootstrap) host->test_probes = false;
#endif
    host->bridge.stylesheet = options->stylesheet;
    host->bridge.maximum_scripts = options->maximum_scripts == 0
        ? SCRIPT_DEFAULT_MAXIMUM_SCRIPTS : options->maximum_scripts;
    if (host->bridge.maximum_scripts > SCRIPT_REALM_MAXIMUM_SCRIPTS) {
        host->bridge.maximum_scripts = SCRIPT_REALM_MAXIMUM_SCRIPTS;
    }
    host->bridge.maximum_script_bytes =
        options->maximum_script_bytes == 0
            ? SCRIPT_DYNAMIC_DEFAULT_TOTAL_BYTES
            : options->maximum_script_bytes;
    if (host->bridge.maximum_script_bytes
        > SCRIPT_REALM_MAXIMUM_TOTAL_BYTES) {
        host->bridge.maximum_script_bytes =
            SCRIPT_REALM_MAXIMUM_TOTAL_BYTES;
    }
    host->bridge.maximum_script_file_bytes =
        options->maximum_script_file_bytes == 0
            ? SCRIPT_DYNAMIC_DEFAULT_FILE_BYTES
            : options->maximum_script_file_bytes;
    if (host->bridge.maximum_script_file_bytes
        > SCRIPT_REALM_MAXIMUM_FILE_BYTES) {
        host->bridge.maximum_script_file_bytes =
            SCRIPT_REALM_MAXIMUM_FILE_BYTES;
    }
    if (host->bridge.maximum_script_file_bytes
        > host->bridge.maximum_script_bytes) {
        host->bridge.maximum_script_file_bytes =
            host->bridge.maximum_script_bytes;
    }
    if (host->bridge.execution_policy.slow_compile_threshold_us == 0) {
        host->bridge.execution_policy.slow_compile_threshold_us =
            SCRIPT_DEFAULT_SLOW_DEPENDENCY_US;
    }
    if (host->bridge.execution_policy.slow_callback_threshold_us == 0) {
        host->bridge.execution_policy.slow_callback_threshold_us =
            SCRIPT_DEFAULT_SLOW_DEPENDENCY_US;
    }
    host->result.host_compile_source_limit_bytes =
        host->bridge.execution_policy.maximum_host_compile_source_bytes;
    snprintf(host->document_url, sizeof(host->document_url), "%s",
             document_url == NULL ? "" : document_url);
    const char *top_level_url = options->top_level_url == NULL
        ? document_url : options->top_level_url;
    if (top_level_url == NULL
        || strlen(top_level_url) >= sizeof(host->top_level_url)) {
        snprintf(result->error, sizeof(result->error),
                 "invalid top-level document URL");
        return runtime_create_abandon(host);
    }
    snprintf(host->top_level_url, sizeof(host->top_level_url), "%s",
             top_level_url);
    return host;
}

/* The QuickJS allocator pool, runtime (memory and stack limits, watchdog,
   hooks) and context, and the WebAssembly bindings. On failure the caller
   abandons the host (runtime_create_abandon). */
static bool runtime_create_engine(ScriptRuntime *host, Budget *budget,
                                  size_t js_memory_limit,
                                  ScriptResult *result,
                                  RuntimeStartupClock *clock)
{
    host->quickjs_pool = budget_quickjs_pool_create(budget);

    if (host->quickjs_pool == NULL) {
        snprintf(result->error, sizeof(result->error),
                 "could not create QuickJS allocator pool");
        return false;
    }
    host->runtime = JS_NewRuntime2(budget_quickjs_pool_allocator(),
                                  host->quickjs_pool);
    if (host->runtime == NULL) {
        snprintf(result->error, sizeof(result->error),
                 "could not create QuickJS runtime");
        return false;
    }
    /* First, before anything else interns an atom: the embedded bytecode
       names these atoms by index. Without them it cannot be restored
       (bootstrap source fallback, or a failed realm on the PSP). */
    {
        const unsigned char *atoms = browser_bootstrap_atom_table;
        size_t atoms_length = browser_bootstrap_atom_table_length;
#ifdef JS_RT_BOOTSTRAP_SHIPPING_TWIN
        if (host->shipping_bootstrap)
            atoms = js_rt_bootstrap_shipping_twin_atoms(&atoms_length);
#endif
        (void) JS_PinAtomTable(host->runtime, atoms, atoms_length);
    }
    clock->runtime_ready_ns = js_rt_monotonic_time_ns();
    {
        const char *window_env = getenv("TILEFINCH_JS_BOOT_WINDOW_KB");
        long window_kb = window_env == NULL ? 0 : atol(window_env);
        host->base_memory_limit = js_memory_limit;
        if (window_kb > 0
            && js_memory_limit <= SIZE_MAX - (size_t) window_kb * 1024u) {
            host->boot_window_bytes = (size_t) window_kb * 1024u;
            host->boot_window_active = true;
            js_memory_limit += host->boot_window_bytes;
        }
    }
    JS_SetMemoryLimit(host->runtime, js_memory_limit);
    /* Modern transformed bundles can have finite, standards-shaped call paths
       above 2 MiB in an unoptimized host build.  Use one host bound in Debug
       and Release so replay behaviour does not depend on compiler frame
       packing.  This QuickJS limit is a C-stack guard, not an up-front heap
       reservation; TILEFINCH_JS_STACK_KB remains an escape hatch for constrained
       or diagnostic builds. */
    size_t stack_limit = 4u * 1024u * 1024u;
#if defined(__PSP__)
    /* The PSP has no guard pages: overrunning the physical thread stack
       silently tramples whatever the heap placed below it (observed as a
       corrupt JSString after OOM-exception recursion).  The script EBOOT
       provides a 2560KB stack; a 1536KB guard leaves a full megabyte for
       the engine frames between the guard check and the physical edge. */
    stack_limit = 1536u * 1024u;
#endif
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
    stack_limit = 4u * 1024u * 1024u;
#endif
#elif defined(__SANITIZE_ADDRESS__)
    stack_limit = 4u * 1024u * 1024u;
#endif
    const char *stack_kib_value = tilefinch_lab_getenv("TILEFINCH_JS_STACK_KB");
    if (stack_kib_value != NULL && stack_kib_value[0] != '\0') {
        char *end = NULL;
        unsigned long stack_kib = strtoul(stack_kib_value, &end, 10);
        if (end != stack_kib_value && *end == '\0'
            && stack_kib >= 64 && stack_kib <= 8192) {
            stack_limit = (size_t) stack_kib * 1024u;
        }
    }
    JS_SetMaxStackSize(host->runtime, stack_limit);
    js_rt_runtime_arm_watchdog(host);
    JS_SetInterruptHandler(host->runtime, js_rt_interrupt_handler, &host->watchdog);
    if (js_rt_script_profile_enabled()) {
        /* Diagnostic only: a refused allocation leaves profiling off. */
        host->profile = budget_calloc(budget, 1, sizeof(*host->profile));
    }
    JS_SetGCHook(host->runtime, script_runtime_gc_hook, host);
    JS_SetGCPacingHook(host->runtime, js_rt_gc_pacing, host);
    /* The bootstrap's graph is all reachable and makes no cycles, so a
       collection while it runs frees nothing, yet QuickJS's 256 KiB first
       threshold and 1.5x re-arm collect it about five times. Until the
       bootstrap is done (script_runtime_create_internal re-arms then),
       collect only for an object that would not otherwise fit. */
    JS_SetGCThreshold(host->runtime, js_memory_limit);
    JS_SetLazyCompileHook(host->runtime, script_runtime_lazy_compile_hook,
                          host);
    /* The page runtime's thread owns the script split (script_split.h).
       TILEFINCH_SCRIPT_SPLIT=0 leaves it off and =1 keeps the timed kinds
       without the poll sample, to measure its own cost in one binary. */
    {
        const char *split_mode = tilefinch_lab_getenv("TILEFINCH_SCRIPT_SPLIT");
        bool split_off = split_mode != NULL && strcmp(split_mode, "0") == 0;
        script_split_set_sampling(split_mode == NULL
                                  || strcmp(split_mode, "1") != 0);
        if (!split_off) script_split_set_enabled(true);
    }
    host->promise_rejection_state.result = &host->result;
    JS_SetHostPromiseRejectionTracker(host->runtime,
                                      js_rt_promise_rejection_tracker,
                                      &host->promise_rejection_state);

    host->context = JS_NewContext(host->runtime);
#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    if (host->context != NULL
        && getenv("TILEFINCH_JS_TRAP_ALLOC_SIZE") != NULL) {
        budget_quickjs_pool_set_stack_dump_hook(
            js_rt_dump_interpreter_stack, host);
    }
#endif
    if (host->context == NULL) {
        snprintf(result->error, sizeof(result->error), "could not create QuickJS context");
        return false;
    }
    /* Before any bootstrap code exists in the realm: its closures bind
       the globals they name apart from page closures. */
    if (host->interface_snapshot) JS_PlanInterfaceSnapshot(host->context);
    if (!js_wasm_runtime_init(host->runtime)
        || !js_wasm_guard_buffer_transfer(host->context)) {
        snprintf(result->error, sizeof(result->error),
                 "could not initialize WebAssembly bindings");
        return false;
    }
    if (!js_collation_install(host->context)) {
        snprintf(result->error, sizeof(result->error),
                 "could not initialize string collation");
        return false;
    }
    clock->context_ready_ns = js_rt_monotonic_time_ns();
    return true;
}

/* Binds the bridge to the document, page Budget, session and options;
   allocates the DOM handle table; fixes the realm's clocks (performance
   origin, replay) and entropy, and makes the bridge the context opaque.
   Called once the engine exists: on failure the caller destroys the host
   with script_runtime_destroy(). */
static bool runtime_create_bind_bridge(
    ScriptRuntime *host, PocDocument *document, Budget *budget,
    unsigned timeout_ms, const ScriptRuntimeOptions *options,
    const RuntimeReplayDerivation *replay, ScriptResult *result,
    uint64_t *time_origin_ms)
{
    const bool deterministic = replay->deterministic;
    const uint64_t replay_seed = replay->seed;
    const uint64_t replay_clock_origin_ms = replay->clock_origin_ms;
    host->bridge.canvas_2d =
        canvas_2d_limits_default_requested(options->canvas_2d)
        ? canvas_2d_default_limits() : options->canvas_2d;
#ifdef TILEFINCH_MULTITOUCH
    host->multitouch = options->multitouch;
#endif
#ifdef TILEFINCH_WINDOW_ACTIONS
    host->offer_new_windows = options->offer_new_windows;
#endif
    host->maximum_detached_image_bytes =
        options->maximum_detached_image_bytes <= SCRIPT_DETACHED_IMAGE_BYTES_MAX
        ? options->maximum_detached_image_bytes : SCRIPT_DETACHED_IMAGE_BYTES_MAX;
    host->bridge.document = document;
    host->bridge.budget = budget;
    host->bridge.result = &host->result;
    host->bridge.relayout_dirty = &host->relayout_dirty;
    host->bridge.session = options->session;
    if (options->session != NULL)
        host->bridge.session_storage_scope = options->session->session_storage_scope;
    host->bridge.expect_navigation_layout = options->expect_navigation_layout;
    host->bridge.frames_owned = options->frames_owned;
    host->bridge.load_owned = options->load_owned;
    host->bridge.fonts = options->fonts;
    script_runtime_set_author_fonts(host, options->author_fonts,
                                    options->author_fonts_opaque);
    script_runtime_set_node_retirement_callback(
        host, options->node_retirement, options->node_retirement_opaque);
    host->bridge.document_url = host->document_url;
    host->bridge.top_level_url = host->top_level_url;
    host->bridge.document_base_dirty = true;
    host->bridge.document_url_revision = 1u;
    /* Acquire a borrowed page domain only after the last manual early-failure
       cleanup path. From here onward script_runtime_destroy() owns it.
       Standalone runtimes defer their private domain until network is used. */
    if (options->fetch_scheduler_domain != NULL) {
        host->bridge.fetch_scheduler_domain =
            fetch_scheduler_domain_retain(
                options->fetch_scheduler_domain);
    }
    if (options->fetch_scheduler_domain != NULL
        && host->bridge.fetch_scheduler_domain == NULL) {
        snprintf(result->error, sizeof(result->error),
                 "could not acquire script fetch scheduler domain");
        return false;
    }
    if (!js_rt_bridge_node_table_init(
            &host->bridge,
            host->bridge.execution_policy.dom_handle_slot_capacity,
            options->document_scope == SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME
                ? SCRIPT_DOM_HANDLE_SLOT_INITIAL_CHILD_FRAME
                : SCRIPT_DOM_HANDLE_SLOT_INITIAL_TOP_LEVEL)) {
        snprintf(result->error, sizeof(result->error),
                 "could not allocate the DOM node handle table");
        return false;
    }
    host->result.dom_handle_slot_capacity = host->bridge.node_capacity;
    snprintf(host->bridge.referrer_policy,
             sizeof(host->bridge.referrer_policy), "%s",
             options->referrer_policy == NULL
               ? "" : options->referrer_policy);
    host->window_name_slot = options->window_name;
    host->bridge.fetch_timeout_ms = timeout_ms;
    host->bridge.viewport_width = options->viewport.css_width;
    host->bridge.viewport_height = options->viewport.css_height;
    host->bridge.host = host;
    if (!js_webgl_realm_epoch_advance(&host->bridge)) {
        snprintf(result->error, sizeof(result->error),
                 "could not assign WebGL realm identity");
        return false;
    }
    uint64_t performance_created_ns = js_rt_monotonic_time_ns();
    host->bridge.performance_origin_ns = performance_created_ns;
    uint64_t performance_time_origin_ms = deterministic
        ? replay_clock_origin_ms : wall_time_ms();
    if (!deterministic && options->navigation_started_us != 0
        && options->navigation_started_us <= performance_created_ns / 1000u) {
        uint64_t elapsed_us = performance_created_ns / 1000u
            - options->navigation_started_us;
        /* Reject nonsensical or stale embedding anchors rather than exposing
           a clock whose epoch and monotonic halves no longer correspond. */
        if (elapsed_us <= UINT64_C(3600000000)) {
            host->bridge.performance_origin_ns =
                options->navigation_started_us * UINT64_C(1000);
            uint64_t elapsed_ms = elapsed_us / UINT64_C(1000);
            performance_time_origin_ms = performance_time_origin_ms >= elapsed_ms
                ? performance_time_origin_ms - elapsed_ms : 0;
        }
    }
#ifdef TILEFINCH_TEST_FAULTS
    unsigned performance_origin_backdate_ms =
        tilefinch_test_faults()
            ->runtime_performance_origin_backdate_ms;
    tilefinch_test_faults()->runtime_performance_origin_backdate_ms = 0;
    uint64_t performance_origin_backdate_ns =
        (uint64_t) performance_origin_backdate_ms * UINT64_C(1000000);
    if (!deterministic && performance_origin_backdate_ms != 0
        && host->bridge.performance_origin_ns
               >= performance_origin_backdate_ns
        && performance_time_origin_ms >= performance_origin_backdate_ms) {
        host->bridge.performance_origin_ns -= performance_origin_backdate_ns;
        performance_time_origin_ms -= performance_origin_backdate_ms;
    }
#endif
    host->bridge.deterministic_entropy = deterministic;
    host->bridge.deterministic_clock = deterministic;
    host->bridge.fixed_wall_clock = deterministic && fetch_trace_fixed_wall_clock();
    host->bridge.wall_clock_timers =
        !deterministic && timer_clock == SCRIPT_TIMERS_WALL;
    host->bridge.scripted_frames = !deterministic && timer_clock == SCRIPT_TIMERS_SCRIPTED;
    host->bridge.replay_seed = replay_seed;
    host->bridge.clock_origin_ms = replay_clock_origin_ms;
    host->bridge.entropy_state = host->bridge.deterministic_entropy
        ? script_runtime_deterministic_entropy_state_v1(
              replay_seed, host->document_url,
              options->document_scope)
        : 0;
    JS_SetContextOpaque(host->context, &host->bridge);
#if defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
    JS_SetHostGetCodeForEval(
        host->context, js_runtime_host_get_code_for_eval, NULL);
#endif
    *time_origin_ms = performance_time_origin_ms;
    return true;
}

/* Natives published only after the bootstrap: the legacy surface
   (document.all and friends) and CSS.registerProperty, whose lazy function
   entry then stays cold on pages that never register a property. */
static bool runtime_install_late_surface(ScriptRuntime *host,
                                         JSValue global)
{
    bool evaluated = true;
    if (evaluated)
        evaluated = js_runtime_install_legacy_surface(host, global);
    if (evaluated)
        evaluated = js_runtime_install_reflected_attributes(host, global);
    if (evaluated)
        evaluated = js_runtime_install_page_dialogs(host, global);
    if (evaluated) {
        /* Publish after bootstrap reflection so QuickJS's lazy function
           entry remains cold on pages that never register a property. */
        static const JSCFunctionListEntry css_functions[] = {
            { "registerProperty", JS_PROP_C_W_E, JS_DEF_CFUNC, 0,
              .u = { .func = { 1, JS_CFUNC_generic,
                  { .generic = js_css_register_property } } } }
        };
        JSValue css = JS_GetPropertyStr(host->context, global, "CSS");
        if (JS_IsException(css)) evaluated = false;
        else evaluated = JS_SetPropertyFunctionList(host->context, css,
            css_functions, sizeof(css_functions) / sizeof(css_functions[0])) == 0;
        JS_FreeValue(host->context, css);
    }
    return evaluated;
}

/* Captures the bootstrap hooks native code calls (host_callbacks[]) and
   navigator.storage before author code can replace them. */
static bool runtime_capture_trusted_hooks(ScriptRuntime *host,
                                          JSValue global)
{
    bool evaluated = true;
    if (evaluated) {
        JSValue navigator = JS_GetPropertyStr(
            host->context, global, "navigator");
        if (!JS_IsException(navigator)) {
            host->opfs_storage_manager = JS_GetPropertyStr(
                host->context, navigator, "storage");
            if (JS_IsException(host->opfs_storage_manager)) {
                JS_FreeValue(host->context,
                             host->opfs_storage_manager);
                host->opfs_storage_manager = JS_UNDEFINED;
            }
        }
        JS_FreeValue(host->context, navigator);
        host->host_visual_viewport = JS_GetPropertyStr(
            host->context, global, "visualViewport");
        host->host_window_dispatch = JS_GetPropertyStr(
            host->context, global, "__tilefinchDispatchWindowEventCheckpointed");
        host->host_event_constructor = JS_GetPropertyStr(
            host->context, global, "Event");
        host->host_trusted_event = JS_GetPropertyStr(
            host->context, global, "__tilefinchTrustedEvent");
        host->dom_share = JS_GetPropertyStr(
            host->context, global, "__tilefinchDomShared");
        host->host_viewport_dispatch = JS_GetPropertyStr(
            host->context, global, "__tilefinchDispatchEventTargetCheckpointed");
        evaluated = !JS_IsException(host->host_visual_viewport)
            && JS_IsFunction(host->context, host->host_window_dispatch)
            && JS_IsFunction(host->context, host->host_viewport_dispatch)
            && JS_IsFunction(host->context, host->host_event_constructor)
            && JS_IsFunction(host->context, host->host_trusted_event)
            && JS_IsObject(host->dom_share)
            && js_runtime_capture_host_callbacks(host, global);
        /* A query of parsed defaults needs the trusted node wrapper above.
           No author script runs until the CSS validity bits are ready. */
        if (evaluated && host->document && host->document->authored_constraints_present) {
            JSValue init = JS_GetPropertyStr(host->context, host->dom_share, "initConstraints");
            JSValue done = JS_IsException(init) ? JS_EXCEPTION
                : JS_Call(host->context, init, JS_UNDEFINED, 0, NULL);
            evaluated = !JS_IsException(done);
            JS_FreeValue(host->context, done);
            JS_FreeValue(host->context, init);
        }
        /* The marker sets an event's isTrusted. compat.js leaves it for
           this capture only; a page that could call it could forge
           trusted events. dom.js's share is left for it too: a page that
           could reach it could fill the reserved timer slots or stop the
           browser's own work. Lazy worker.js receives both from its
           loader, and motion.js the share. */
        static const char *const taken[] = {
            "__tilefinchTrustedEvent", "__tilefinchDomShared"
        };
        for (size_t i = 0; evaluated && i < 2; i++) {
            JSAtom atom = JS_NewAtom(host->context, taken[i]);
            evaluated = atom != JS_ATOM_NULL
                && JS_DeleteProperty(host->context, global, atom, 0) > 0;
            if (atom != JS_ATOM_NULL) JS_FreeAtom(host->context, atom);
        }
    }
    return evaluated;
}

/* Takes what the bootstrap handed over through its private host
   channel: the XHR recorder installer (test-probe realms) and the network
   queue statistics. */
static bool runtime_take_host_handoffs(ScriptRuntime *host, JSValue global)
{
    bool evaluated = true;
#ifdef JS_RT_XHR_DIAGNOSTICS
    /* Test-probe realms hand over the XHR recorder installer; it never
       becomes a page-reachable global. */
    if (evaluated) {
        JSValue channel = JS_GetPropertyStr(
            host->context, global, "__tilefinchHostChannel");
        JSValue install = JS_IsObject(channel)
            ? JS_GetPropertyStr(host->context, channel, "xhrDiagnostics")
            : JS_UNDEFINED;
        if (JS_IsFunction(host->context, install)) {
            host->xhr_diagnostics_install = install;
        } else {
            JS_FreeValue(host->context, install);
        }
        JS_FreeValue(host->context, channel);
    }
#else
    (void) global;
#endif
    if (evaluated) {
        evaluated = js_runtime_take_host_channel(
            host, "networkQueueStats", &host->host_network_queue_stats);
    }
    return evaluated;
}

static bool runtime_remove_transient_globals(ScriptRuntime *host,
                                            JSValue global)
{
    bool evaluated = true;
    /* Remove temporary bootstrap bridges before author code; native code
       has already captured their callable values. Worker installs and
       removes its compiler bridge inside the first-use loader. */
    if (evaluated) {
        JSAtom media_state_atom = JS_NewAtom(
            host->context, "__tilefinchMediaStateFor");
        JSAtom fullscreen_exit_atom = JS_NewAtom(
            host->context, "__tilefinchExitFullscreenFromHost");
        JSAtom visibility_apply_atom = JS_NewAtom(
            host->context, "__tilefinchApplyPageVisibility");
        JSAtom visibility_query_atom = JS_NewAtom(
            host->context, "__tilefinchPageVisible");
        JSAtom user_activation_atom = JS_NewAtom(
            host->context, "__tilefinchUserActivationState");
        JSAtom permissions_atom = JS_NewAtom(
            host->context, "__tilefinchPermissionsChanged");
        if (media_state_atom == JS_ATOM_NULL
            || fullscreen_exit_atom == JS_ATOM_NULL
            || visibility_apply_atom == JS_ATOM_NULL
            || visibility_query_atom == JS_ATOM_NULL
            || user_activation_atom == JS_ATOM_NULL
            || JS_DeleteProperty(
                   host->context, global, media_state_atom, 0) < 0
            || JS_DeleteProperty(
                   host->context, global, fullscreen_exit_atom, 0) < 0
            || JS_DeleteProperty(
                   host->context, global, visibility_apply_atom, 0) <= 0
            || JS_DeleteProperty(
                   host->context, global, visibility_query_atom, 0) <= 0
            || JS_DeleteProperty(
                   host->context, global, user_activation_atom, 0) <= 0
            || permissions_atom == JS_ATOM_NULL
            || JS_DeleteProperty(
                   host->context, global, permissions_atom, 0) <= 0) {
            evaluated = false;
        }
        if (permissions_atom != JS_ATOM_NULL)
            JS_FreeAtom(host->context, permissions_atom);
        JS_FreeAtom(host->context, media_state_atom);
        JS_FreeAtom(host->context, fullscreen_exit_atom);
        JS_FreeAtom(host->context, visibility_apply_atom);
        JS_FreeAtom(host->context, visibility_query_atom);
        JS_FreeAtom(host->context, user_activation_atom);
    }
    /* The bootstrap has captured these; a page that could call one would
       queue bytes no encoder produced, or send a frame where it may not. */
    static const char *const senders[] = {
        "__tilefinchPostMessage", "__tilefinchPostKeyMessage",
        "__tilefinchNavigateFrame"
    };
    for (size_t i = 0;
         evaluated && i < sizeof(senders) / sizeof(senders[0]); i++) {
        JSAtom sender = JS_NewAtom(host->context, senders[i]);
        evaluated = sender != JS_ATOM_NULL
            && JS_DeleteProperty(host->context, global, sender, 0) > 0;
        if (sender != JS_ATOM_NULL) JS_FreeAtom(host->context, sender);
    }
    return evaluated;
}

/* A <meta> policy that joined the document after the realm adopted its
   dynamic-code decision: eval and Function turn off from here on if the
   policy now refuses them. A later policy can only restrict, so this never
   turns them back on. */
static void runtime_document_policy_changed(void *opaque)
{
    ScriptRuntime *host = opaque;
    if (host == NULL || host->document == NULL
        || !host->bridge.dynamic_code_allowed
        || tilefinch_csp_allows_dynamic_code(
               &host->document->content_security_policy)) return;
    host->bridge.dynamic_code_allowed = false;
#if defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
    JS_SetDynamicCodeEnabled(host->context, 0);
#endif
    for (size_t i = 0; i < SCRIPT_FRAME_REALM_LIMIT; i++) {
        if (host->frame_realms[i].context == NULL
            || host->frame_realms[i].dynamic_code_overridden) continue;
        host->frame_realms[i].dynamic_code_allowed = false;
#if defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
        JS_SetDynamicCodeEnabled(host->frame_realms[i].context, 0);
#endif
    }
}

/* The last steps before author code: the lab's census probe, the
   document's dynamic-code policy, and a fresh deterministic clock. */
static bool runtime_prepare_author_code(
    ScriptRuntime *host, const ScriptRuntimeOptions *options)
{
    bool evaluated = true;
#if !defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
    (void) options;
#endif
#ifndef TILEFINCH_NO_TRACE
    /* Lab-only site-census instrumentation (tools/site-census): run a
       file in the top-level page realm before author code. A failing
       probe is reported and never fails the page. */
    if (evaluated && tilefinch_lab_init_script_path() != NULL
        && host->document_scope == SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL) {
        js_runtime_evaluate_lab_init_script(host);
    }
#endif
    /* Trusted bootstrap may use dynamic compilation to construct bounded
       browser shims. Author code begins only after the native QuickJS
       gate adopts the document's CSP decision. Wrapping eval in page JS
       would be bypassable through aliases and Function prototypes. */
#if defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
    if (evaluated) {
        JS_SetDynamicCodeEnabled(
            host->context, options->dynamic_code_disabled ? 0 : 1);
    }
#endif
    /* The realm follows <meta> policies parsed or script-inserted after
       this point. */
    if (evaluated && host->document != NULL) {
        host->document->content_security_policy_changed =
            runtime_document_policy_changed;
        host->document->content_security_policy_changed_opaque = host;
        host->document->picture_blob = js_rt_picture_blob_read;
        host->document->picture_blob_opaque = host;
    }
    /* Host bootstrap activity is not part of the page-visible contract.
       timeOrigin was captured from zero; author code and future event-loop
       ticks now start from the same independent wall/monotonic origin. */
    if (evaluated && host->bridge.deterministic_clock) {
        host->bridge.clock_host_elapsed_ms = 0;
        host->bridge.clock_wall_elapsed_ms = 0;
        host->bridge.clock_monotonic_elapsed_ms = 0;
        memset(host->bridge.clock_source_counts, 0,
               sizeof(host->bridge.clock_source_counts));
    }
    return evaluated;
}

/* Runs the document's parser-inserted scripts, then DOMContentLoaded and
   the microtasks it queued; deferred runtimes skip the scripts and the
   event (script_runtime_finish_loading() runs them later). */
static bool runtime_start_document(ScriptRuntime *host,
                                   PocDocument *document,
                                   bool run_document_scripts)
{
    bool evaluated = true;
    if (evaluated && run_document_scripts) {
        evaluated = js_rt_evaluate_scripts(host->context,
            lxb_dom_interface_node(document->html), &host->result);
        if (evaluated) evaluated = js_rt_runtime_script_checkpoint(host, 1);
    }
    if (evaluated && run_document_scripts) {
        /*
         * Bootstrap and parser-script garbage is dead before the loading
         * lifecycle begins.  On deliberately small realms, collect it
         * before allocating the DOMContentLoaded/load event graph rather
         * than turning recoverable pressure into a failed navigation, once
         * enough was allocated since the last collection (js_rt_gc_due).
         */
        if (script_runtime_heap_remaining(host) < 256u * 1024u)
            (void) script_runtime_collect_and_trim_when_due(host);
        static const char dispatch[] = "__tilefinchDispatchDOMContentLoaded()";
        evaluated = js_runtime_evaluate_checkpointed(
            host, dispatch, sizeof(dispatch) - 1,
            "<dom-content-loaded>");
        host->result.dom_content_loaded_dispatched = evaluated;
    }
    if (evaluated) {
        evaluated = js_rt_runtime_run_jobs(host)
                    && js_rt_runtime_script_checkpoint(host, 1);
    }
    return evaluated;
}

static ScriptRuntime *script_runtime_create_internal(
    PocDocument *document, Budget *budget, size_t js_memory_limit,
    unsigned timeout_ms, const char *document_url,
    const ScriptRuntimeOptions *options,
    ScriptResult *result)
{
    if (!runtime_create_check_options(document, budget, options, result))
        return NULL;
    const bool run_document_scripts = !options->defer_document_scripts;
    const bool trace_startup =
        tilefinch_trace_js_startup();
    RuntimeStartupClock clock = { .started_ns = js_rt_monotonic_time_ns() };
    RuntimeReplayDerivation replay;
    if (!runtime_create_derive_replay(document_url, result, &replay))
        return NULL;
    ScriptRuntime *host = runtime_create_host(
        document, budget, timeout_ms, document_url, options, result);
    if (host == NULL) return NULL;
    if (!runtime_create_engine(host, budget, js_memory_limit, result, &clock))
        return runtime_create_abandon(host);
    uint64_t performance_time_origin_ms = 0;
    if (!runtime_create_bind_bridge(host, document, budget, timeout_ms,
                                    options, &replay, result,
                                    &performance_time_origin_ms)) {
        script_runtime_destroy(host);
        return NULL;
    }

    JSValue global = JS_GetGlobalObject(host->context);
    JSValue js_document = JS_NewObject(host->context);
    bool setup_ok = !JS_IsException(global) && !JS_IsException(js_document);
    if (setup_ok)
        setup_ok = js_runtime_install_globals(host, global, &js_document,
                                           options,
                                           performance_time_origin_ms);
    clock.native_ready_ns = js_rt_monotonic_time_ns();
    if (setup_ok) setup_ok = js_rt_runtime_script_checkpoint(host, 1);
    bool evaluated = false;
    if (!setup_ok) {
        js_rt_record_exception(host->context, &host->result);
    } else {
        evaluated = js_runtime_evaluate_bootstrap_sequence(
            host, trace_startup, &clock);
        /* dom.js deletes it; keep it from author code even when its
           evaluation failed first. */
        JSAtom marker = JS_NewAtom(host->context,
                                   "__tilefinchMarkPlatformLayer");
        if (marker != JS_ATOM_NULL) {
            (void) JS_DeleteProperty(host->context, global, marker, 0);
            JS_FreeAtom(host->context, marker);
        }
        if (evaluated)
            evaluated = runtime_install_late_surface(host, global);
        if (evaluated) js_runtime_mark_platform_interfaces(host);
        if (evaluated)
            evaluated = runtime_capture_trusted_hooks(host, global);
#ifdef JS_RT_TEST_INSTRUMENTS
        if (evaluated && host->test_probes)
            evaluated = js_rt_define_prop_flags(
                host->context, global, "__tilefinchTestBrowserPatch",
                JS_NewCFunction(host->context, js_runtime_test_browser_patch,
                                "__tilefinchTestBrowserPatch", 3),
                JS_PROP_CONFIGURABLE) > 0;
#endif
        if (evaluated && host->interface_snapshot)
            js_runtime_snapshot_interfaces(host->context, true);
#if !defined(TILEFINCH_BOOTSTRAP_BYTECODE_ONLY)
        if (evaluated && tilefinch_trace_eval_source()) {
#ifndef TILEFINCH_NO_TRACE
            JSValue trace_eval_source = JS_NewCFunction(
                host->context, js_runtime_trace_eval_source,
                "__tilefinchTraceEvalSource", 1);
            if (JS_IsException(trace_eval_source)
                || JS_DefinePropertyValueStr(
                       host->context, global,
                       "__tilefinchTraceEvalSource", trace_eval_source,
                       JS_PROP_CONFIGURABLE) < 0) {
                if (JS_IsException(trace_eval_source)) {
                    JS_FreeValue(host->context, trace_eval_source);
                }
                evaluated = false;
            }
#endif
            if (evaluated) evaluated = js_runtime_evaluate_checkpointed(host,
                browser_eval_source_diagnostic,
                browser_eval_source_diagnostic_length,
                "<eval-source-diagnostic>");
        }
#endif
        if (evaluated)
            evaluated = runtime_take_host_handoffs(host, global);
        if (evaluated)
            evaluated = runtime_remove_transient_globals(host, global);
        /* A handler can create the realm after parsing, without another
           parser checkpoint. Adopt pending roots once the lazy shadow
           helpers are ready and before the first author code can run. */
        if (evaluated && document->declared_shadow_root_count != 0)
            evaluated = script_runtime_refresh_named_properties(host);
        if (evaluated)
            evaluated = js_rt_capture_frame_page_names(host, global);
        if (evaluated)
            evaluated = runtime_prepare_author_code(host, options);
#if defined(TILEFINCH_MEMORY_DIAGNOSTICS)
        if (evaluated) js_rt_note_bootstrap_memory(host);
#endif
        /* Page script makes garbage: arm automatic collection from the
           bootstrap's live heap, as after an explicit collection. */
        {
            uint64_t threshold = js_rt_gc_rearm_threshold(
                budget_quickjs_pool_js_malloc_current(host->quickjs_pool));
            size_t limit = script_runtime_current_limit(host);
            JS_SetGCThreshold(host->runtime,
                              limit > 0 && threshold > limit
                                  ? limit : (size_t) threshold);
        }
        if (evaluated)
            evaluated = runtime_start_document(host, document,
                                               run_document_scripts);
    }
    if (evaluated) evaluated = js_rt_runtime_refresh(host);

    if (evaluated) {
        js_rt_runtime_read_lab_summary(host, global);
        JSValue submitted = JS_GetPropertyStr(host->context, global,
                                              "__tilefinchSubmitted");
        host->result.form_submission_requested =
            JS_ToBool(host->context, submitted) > 0;
        JS_FreeValue(host->context, submitted);
        host->result.success = true;
    }

    JS_FreeValue(host->context, js_document);
    JS_FreeValue(host->context, global);
    js_rt_runtime_update_result(host, result);
    if (trace_startup) {
        uint64_t finished_ns = js_rt_monotonic_time_ns();
        uint64_t total_us = finished_ns >= clock.started_ns
            ? (finished_ns - clock.started_ns) / UINT64_C(1000) : 0;
        uint64_t runtime_us = clock.runtime_ready_ns >= clock.started_ns
            ? (clock.runtime_ready_ns - clock.started_ns) / UINT64_C(1000) : 0;
        uint64_t context_us = clock.context_ready_ns >= clock.runtime_ready_ns
            ? (clock.context_ready_ns - clock.runtime_ready_ns) / UINT64_C(1000) : 0;
        uint64_t native_us = clock.native_ready_ns >= clock.context_ready_ns
            ? (clock.native_ready_ns - clock.context_ready_ns) / UINT64_C(1000) : 0;
        uint64_t accounted_us = runtime_us + context_us + native_us;
        accounted_us = accounted_us > UINT64_MAX - clock.bootstrap_total_us
            ? UINT64_MAX : accounted_us + clock.bootstrap_total_us;
        fprintf(stderr,
                "javascript-startup-summary total-us=%llu runtime-us=%llu "
                "context-us=%llu native-install-us=%llu bootstraps-us=%llu "
                "bootstrap-compile-us=%llu bootstrap-execute-us=%llu "
                "post-us=%llu success=%s\n",
                (unsigned long long) total_us,
                (unsigned long long) runtime_us,
                (unsigned long long) context_us,
                (unsigned long long) native_us,
                (unsigned long long) clock.bootstrap_total_us,
                (unsigned long long) clock.bootstrap_compile_us,
                (unsigned long long) (clock.bootstrap_total_us
                    >= clock.bootstrap_compile_us
                    ? clock.bootstrap_total_us - clock.bootstrap_compile_us : 0),
                (unsigned long long) (total_us >= accounted_us
                    ? total_us - accounted_us : 0),
                host->result.success ? "yes" : "no");
    }
    if (!host->result.success) {
        script_runtime_destroy(host);
        return NULL;
    }
    script_census_attach(host->runtime, budget);
    return host;
}

ScriptRuntime *script_runtime_create_with_session(
    PocDocument *document, Budget *budget, size_t js_memory_limit,
    unsigned timeout_ms, const char *document_url,
    BrowserSession *session, ScriptResult *result)
{
    ViewportContext viewport;
    if (!viewport_context_init(&viewport, 480, 272, 480, 272)) return NULL;
    ScriptRuntimeOptions options = {
        .session = session, .viewport = viewport
    };
    return script_runtime_create_configured(
        document, budget, js_memory_limit, timeout_ms, document_url,
        &options, result);
}

ScriptRuntime *script_runtime_create_configured(
    PocDocument *document, Budget *budget, size_t js_memory_limit,
    unsigned timeout_ms, const char *document_url,
    const ScriptRuntimeOptions *options, ScriptResult *result)
{
    return script_runtime_create_internal(
        document, budget, js_memory_limit, timeout_ms, document_url,
        options, result);
}

ScriptRuntime *script_runtime_create_deferred(
    PocDocument *document, Budget *budget, size_t js_memory_limit,
    unsigned timeout_ms, const char *document_url,
    BrowserSession *session, ScriptResult *result)
{
    ViewportContext viewport;
    if (!viewport_context_init(&viewport, 480, 272, 480, 272)) return NULL;
    ScriptRuntimeOptions options = {
        .session = session, .viewport = viewport,
        .defer_document_scripts = true
    };
    return script_runtime_create_configured(
        document, budget, js_memory_limit, timeout_ms, document_url,
        &options, result);
}

ScriptRuntime *script_runtime_create(PocDocument *document, Budget *budget,
                                     size_t js_memory_limit,
                                     unsigned timeout_ms,
                                     const char *document_url,
                                     ScriptResult *result)
{
    return script_runtime_create_with_session(
        document, budget, js_memory_limit, timeout_ms, document_url, NULL,
        result);
}

#include "js_runtime/destruction_runners.inc"

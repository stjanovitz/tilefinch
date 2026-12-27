/* Managed applications use the same incremental loader, task scheduler and
   presentation path as a normal SDK view. There is never a second realm
   or a second framebuffer held in reserve for recovery. */
static void app_fault(TilefinchApp *a, TilefinchAppFault reason)
{
    a->status.fault = reason;
    a->status.phase = TILEFINCH_APP_FAILED;
    /* Immediately invalidate tickets. A refused shutdown is retryable. */
    if (tilefinch_view_destroy(a->view)) a->view = NULL;
}

bool tilefinch_app_diagnostics(const TilefinchApp *a, TilefinchAppDiagnostics *out)
{
    if (!a || !a->config.context || !out || out->struct_size != sizeof(*out)) return false;
    const TilefinchContext *ctx = a->config.context;
    const Budget *b = &ctx->budget;
    *out = (TilefinchAppDiagnostics){
        .struct_size=sizeof(*out), .status=a->status,
        .dom=b->categories[BUDGET_CATEGORY_DOM].current,
        .javascript=b->categories[BUDGET_CATEGORY_JAVASCRIPT].current,
        .style=b->categories[BUDGET_CATEGORY_STYLE].current,
        .resources=b->categories[BUDGET_CATEGORY_RESOURCE].current,
        .layout=b->categories[BUDGET_CATEGORY_LAYOUT].current,
        .render=b->categories[BUDGET_CATEGORY_RENDER].current,
        .allocation_failures=b->failure_count, .pressure_decisions=b->pressure_decisions,
        .missing=ctx->diagnostics[TILEFINCH_APP_MISSING],
        .blocked=ctx->diagnostics[TILEFINCH_APP_BLOCKED],
        .limited=ctx->diagnostics[TILEFINCH_APP_LIMIT],
        .errors=ctx->diagnostics[TILEFINCH_APP_ERROR],
        .last_turn=a->last_turn, .turns=a->turns, .over_budget=a->over_budget,
        .worst_overrun_us=a->worst_overrun_us
    };
    if (!tilefinch_context_memory(ctx,&out->memory)) return false;
    out->other=b->current-out->dom-out->javascript-out->style-out->resources-out->layout-out->render;
    if (a->view) {
        const NavigationSession *ns=browser_engine_navigation_view(a->view->engine);
        out->layout_us=ns->performance.layout_us;
        out->relayout_us=ns->performance.relayout_us;
        out->longest_script_slice_us=ns->page.script_result.script_max_slice_us;
        tilefinch_bridge_stats(a->view,&out->bridge);
    }
    return true;
}

void tilefinch_app_set_watchdog(TilefinchApp *a, unsigned ms)
{
    if (a) a->watchdog_ms = ms;
}

bool tf_app_watchdog_expired(TilefinchApp *a, uint64_t started_ms, uint64_t now_ms)
{
    if (!a || !a->watchdog_ms || !a->view) return false;
    if (now_ms >= started_ms && now_ms - started_ms >= a->watchdog_ms)
        a->watchdog_expired = true;
    return a->watchdog_expired;
}

static bool app_start_once(TilefinchApp *a)
{
    if (!a || a->status.generation == UINT64_MAX) return false;
    if (!tilefinch_view_destroy(a->view)) {
        a->status.phase = TILEFINCH_APP_FAILED;
        a->status.fault = TILEFINCH_APP_CREATE_FAILED;
        return false;
    }
    /* Visibility belongs to the host, not to a package generation. */
    a->status = (TilefinchAppStatus){.phase=TILEFINCH_APP_LOADING,
                                    .activity=a->status.activity,
                                    .generation=a->status.generation+1};
    a->remaining = a->timeout;
    a->probation_left = a->source==TILEFINCH_BUNDLE_TRIAL ? a->config.context->probation_ms : 0;
    a->watchdog_expired = false;
    a->last_turn = (TilefinchTurnReport){0};
    a->turns = a->over_budget = a->worst_overrun_us = 0;
    a->resume = a->ready_paint = a->throttle = false;
    a->background_ms = 0;
    a->view = tilefinch_view_create(&a->config, NULL, 0);
    if (!a->view) {
        app_fault(a, TILEFINCH_APP_CREATE_FAILED);
        return false;
    }
    if (!tilefinch_view_navigate(a->view, TILEFINCH_APP_ORIGIN "/")) {
        app_fault(a, TILEFINCH_APP_LOAD_FAILED);
        return false;
    }
    return true;
}

bool tilefinch_app_restart(TilefinchApp *a)
{
    if (!a) return false;
    a->starting = true;
    /* Trial -> confirmed package -> built-in, at most one of each. */
    do {
        if (app_start_once(a)) return true;
    } while (bundle_fallback(a));
    return false;
}

TilefinchApp *tilefinch_app_create(const TilefinchViewConfig *cfg,
    const TilefinchBridgeConfig *bridge, unsigned timeout)
{
    if (!cfg || !valid_config_size(cfg->struct_size) || !cfg->javascript ||
        !registered(cfg->context) || !cfg->context->app.count || !timeout ||
        (bridge && !tf_bridge_valid(bridge))) return NULL;
    TilefinchViewConfig config = {0};
    memcpy(&config, cfg, cfg->struct_size < sizeof(config) ? cfg->struct_size : sizeof(config));
    /* Never grant the bridge to a host resolver's replacement document. */
    if (config.resolve_pages || config.replay_directory) return NULL;
    TilefinchApp *a = &config.context->runner;
    if (a->config.context) return NULL;
    a->config = config;
    a->config.struct_size = sizeof(a->config);
    if (bridge) a->bridge = *bridge;
    else tilefinch_bridge_config_init(&a->bridge);
    a->timeout = timeout;
    bundle_choose(a);
    (void)tilefinch_app_restart(a);
    return a;
}

bool tilefinch_app_reload_pending(TilefinchApp *a)
{
    size_t size=0;
    if (!a || !a->config.context || !a->config.context->builtin.count ||
        a->source==TILEFINCH_BUNDLE_TRIAL || a->status.activity==TILEFINCH_APP_SUSPENDED ||
        (a->status.phase!=TILEFINCH_APP_RUNNING && a->status.phase!=TILEFINCH_APP_FAILED) ||
        slot_read(a->config.context,TILEFINCH_SLOT_PENDING,NULL,&size)!=TILEFINCH_APP_STORE_OK)
        return false;
    if (!tilefinch_view_destroy(a->view)) return false;
    a->view=NULL;
    bundle_release(a);
    a->result=TILEFINCH_UPDATE_NONE;
    a->rejected_fault=TILEFINCH_APP_OK;
    bundle_choose(a);
    return tilefinch_app_restart(a);
}

bool tilefinch_app_destroy(TilefinchApp *a)
{
    if (!a) return true;
    if (!tilefinch_view_destroy(a->view)) {
        a->status.phase = TILEFINCH_APP_FAILED;
        return false;
    }
    bundle_release(a);
    *a = (TilefinchApp){0};
    return true;
}

TilefinchAppStatus tilefinch_app_status(const TilefinchApp *a)
{
    return a ? a->status : (TilefinchAppStatus){.phase=TILEFINCH_APP_FAILED,
                                              .fault=TILEFINCH_APP_CREATE_FAILED};
}

TilefinchView *tilefinch_app_view(TilefinchApp *a)
{
    return a && a->status.document && a->status.phase != TILEFINCH_APP_FAILED &&
        a->status.activity != TILEFINCH_APP_SUSPENDED ? a->view : NULL;
}

unsigned tilefinch_view_dial(TilefinchView *view, int detents, bool groups)
{
    if (!active(view) || !view->context || !view->context->app.count ||
        !detents || request_blocks_input(view)) return 0;
    tilefinch_view_note_user_input(view);
    unsigned done = 0;
    uint64_t doc = browser_engine_document_id(view->engine);
    while (detents && done < 16 && doc == browser_engine_document_id(view->engine) &&
           browser_engine_focus_dial(view->engine, detents > 0, groups)) {
        done++;
        detents += detents > 0 ? -1 : 1;
    }
    if (done) browser_engine_schedule_page_paint(view->engine, true, true);
    return done;
}

bool tilefinch_app_set_activity(TilefinchApp *a, TilefinchAppActivity activity)
{
    if (!a || a->status.phase == TILEFINCH_APP_FAILED ||
        (unsigned)activity > TILEFINCH_APP_SUSPENDED) return false;
    if (a->status.activity == activity) return true;
    if (a->status.document && !browser_engine_set_page_visibility(a->view->engine,
            activity == TILEFINCH_APP_FOREGROUND)) return false;
    if (a->status.activity == TILEFINCH_APP_SUSPENDED) a->resume = true;
    a->throttle = false;
    a->status.activity = activity;
    return true;
}

/* A normal SDK step wakes at least once per clock quantum. Only drop
   that fallback when no time-driven work is left, including a bridge
   deadline longer than the quantum. The host interrupts sleep on input. */
static unsigned app_wakeup(TilefinchApp *a, const TilefinchStep *s)
{
    unsigned wake = s->next_wakeup_ms;
    if (wake == TILEFINCH_MAX_STEP_MS && a->status.document) {
        ScriptRuntime *runtime = browser_engine_navigation(a->view->engine)->page.runtime;
        TilefinchStep pending = {.next_wakeup_ms=UINT_MAX};
        ScriptRunnableState js;
        tf_bridge_schedule(tf_bridge_for_view(a->view), &pending);
        if (!pending.changes && pending.next_wakeup_ms == UINT_MAX &&
            !browser_engine_pointer_state_due(a->view->engine) &&
            !script_runtime_has_pending_author_work(runtime) &&
            !script_runtime_has_pending_navigation(runtime) &&
            !script_runtime_has_pending_mutations(runtime) &&
            browser_engine_runnable_state(a->view->engine, &js) && !js.timers &&
            !js.jobs_pending && !js.cleanup_pending && !js.continuation_pending &&
            !js.requests_in_flight && !js.responses_ready)
            wake = UINT_MAX;
    }
    if (a->status.activity == TILEFINCH_APP_BACKGROUND && wake < TILEFINCH_MAX_STEP_MS)
        wake = TILEFINCH_MAX_STEP_MS;
    if (a->status.phase != TILEFINCH_APP_RUNNING && a->remaining < wake) wake = a->remaining;
    if (a->probation_left && a->status.activity==TILEFINCH_APP_FOREGROUND &&
        wake>TILEFINCH_MAX_STEP_MS) wake=TILEFINCH_MAX_STEP_MS;
    return wake;
}

static TilefinchAppFault app_advance(TilefinchApp *a, TilefinchStep *s)
{
    TilefinchView *v = a->view;
    if (a->status.document && (s->navigation != TILEFINCH_NAV_SUCCEEDED ||
        tilefinch_bridge_document(v) != a->status.document)) return TILEFINCH_APP_DEPARTED;
    if (s->navigation == TILEFINCH_NAV_LOADING) return TILEFINCH_APP_OK;
    if (s->navigation != TILEFINCH_NAV_SUCCEEDED)
        return v->failure.code == TILEFINCH_FAILURE_MEMORY ? TILEFINCH_APP_MEMORY
                                                         : TILEFINCH_APP_LOAD_FAILED;
    const NavigationPage *page = &browser_engine_navigation_view(v->engine)->page;
    if (page->script_memory_limited || page->script_memory_rescued ||
        v->failure.code == TILEFINCH_FAILURE_MEMORY) return TILEFINCH_APP_MEMORY;
    struct AppBridge *b = tf_bridge_for_view(v);
    if (tf_app_fault(b)) return tf_app_fault(b);
    if (s->paint == TILEFINCH_PAINT_FAILED) return TILEFINCH_APP_RENDER_FAILED;
    if (v->failure.operation == TILEFINCH_OPERATION_SCRIPT || page->script_result.interrupted ||
        page->script_result.scripts_failed || page->script_result.external_scripts_failed)
        return TILEFINCH_APP_SCRIPT_FAILED;
    if (!a->status.document) {
        a->status.document = tilefinch_bridge_document(v);
        a->status.phase = TILEFINCH_APP_WAITING;
        if (a->status.activity == TILEFINCH_APP_BACKGROUND)
            browser_engine_set_page_visibility(v->engine, false);
    }
    if (a->status.phase == TILEFINCH_APP_WAITING && tf_app_ready(b)) {
        if (s->paint == TILEFINCH_PAINT_READY) a->status.phase = TILEFINCH_APP_RUNNING;
        else if (!a->ready_paint) {
            /* ready() needn't mutate the DOM. Re-offer the first complete
               frame even if the page was already painted while waiting. */
            browser_engine_schedule_page_paint(v->engine, true, true);
            a->ready_paint = true;
            s->next_wakeup_ms = 0;
        }
    }
    return TILEFINCH_APP_OK;
}

TilefinchStep tilefinch_app_step(TilefinchApp *a, unsigned elapsed_ms,
    const TilefinchTurnOptions *options, TilefinchTurnReport *report)
{
    TilefinchStep s = {.next_wakeup_ms=UINT_MAX};
    TilefinchTurnOptions unlimited = {.struct_size=sizeof(unlimited), .budget_us=UINT_MAX};
    TilefinchTurnReport local = {.struct_size=sizeof(local)};
    if (!report) report = &local;
    if (report->struct_size != sizeof(*report)) {
        /* Answer as an idle step would rather than "sleep forever". */
        s.next_wakeup_ms = TILEFINCH_MAX_STEP_MS;
        if (a && a->view) s.navigation = a->view->load.status;
        return s;
    }
    *report = local;
    if (!a || a->status.phase == TILEFINCH_APP_FAILED ||
        a->status.activity == TILEFINCH_APP_SUSPENDED) return s;
    if (a->resume) elapsed_ms = 0;
    /* The page clock can drain previously accepted background ticks on
       this turn. Only new foreground time counts towards confirmation. */
    unsigned foreground_ms = a->status.activity == TILEFINCH_APP_FOREGROUND
        ? (elapsed_ms > TILEFINCH_MAX_STEP_MS ? TILEFINCH_MAX_STEP_MS : elapsed_ms) : 0;
    /* A host driving multiple panels can wake for another one. Coalesce
       these short ticks without advancing the hidden page every time. */
    if (a->status.phase == TILEFINCH_APP_RUNNING) {
        unsigned left = TILEFINCH_MAX_STEP_MS - a->background_ms;
        if (a->throttle && elapsed_ms < left &&
            (!options || (options->struct_size == sizeof(*options) && options->budget_us))) {
            a->background_ms += elapsed_ms;
            report->advanced = true; /* elapsed time accepted, no author work */
            s.navigation = TILEFINCH_NAV_SUCCEEDED;
            s.next_wakeup_ms = left - elapsed_ms;
            return s;
        }
        elapsed_ms = elapsed_ms >= left ? TILEFINCH_MAX_STEP_MS : elapsed_ms + a->background_ms;
    }
    TilefinchView *v = a->view;
    NavigationSession *ns = browser_engine_navigation(v->engine);
    struct BridgeLoad entry = {.config=&a->bridge, .managed=a,
                               .waker=tilefinch_context_waker(v->context)};
    /* Bind only during an explicit entry load. Never stash a pointer
       between pumps or grant it on a script-initiated navigation. */
    if (a->status.phase == TILEFINCH_APP_LOADING) ns->pending_bridge = &entry;
    s = tilefinch_view_step_budgeted(v, elapsed_ms, options ? options : &unlimited, report);
    ns->pending_bridge = NULL;
    if (!report->advanced) return s;
    ++a->turns;
    if (report->overrun_us) ++a->over_budget;
    if (report->overrun_us > a->worst_overrun_us) a->worst_overrun_us = report->overrun_us;
    a->resume = false;
    a->background_ms = 0;
    a->throttle = a->status.activity == TILEFINCH_APP_BACKGROUND;
    bool running=a->status.phase==TILEFINCH_APP_RUNNING;
    TilefinchAppFault fault = a->watchdog_expired ? TILEFINCH_APP_WATCHDOG : app_advance(a, &s);
    if (running && a->probation_left)
        a->probation_left = foreground_ms >= a->probation_left ? 0 : a->probation_left - foreground_ms;
    if (!fault && a->status.phase == TILEFINCH_APP_RUNNING && !a->probation_left) {
        if (a->source == TILEFINCH_BUNDLE_TRIAL && !bundle_confirm(a))
            fault = TILEFINCH_APP_LOAD_FAILED;
        else a->starting = false;
    }
    if (!fault && a->status.phase != TILEFINCH_APP_RUNNING) {
        if (elapsed_ms >= a->remaining) fault = TILEFINCH_APP_READY_TIMEOUT;
        else a->remaining -= elapsed_ms;
    }
    if (fault || a->status.phase != TILEFINCH_APP_RUNNING) {
        s.frame = (TilefinchFrame){0};
        s.paint = fault ? TILEFINCH_PAINT_FAILED : TILEFINCH_PAINT_PENDING;
        report->frame_sequence = report->ready_us = 0;
    }
    /* Diagnostics must not advertise a frame the managed runner withheld. */
    a->last_turn = *report;
    if (fault) {
        app_fault(a, fault);
        if (a->starting && bundle_fallback(a) && tilefinch_app_restart(a)) {
            *report = (TilefinchTurnReport){.struct_size=sizeof(*report), .advanced=true};
            return (TilefinchStep){.navigation=TILEFINCH_NAV_LOADING,
                                   .paint=TILEFINCH_PAINT_PENDING};
        }
        s.next_wakeup_ms = UINT_MAX;
        s.changes = 0;
    } else s.next_wakeup_ms = app_wakeup(a, &s);
    return s;
}

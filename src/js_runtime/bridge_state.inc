void js_rt_bridge_settle_pending_sheets(DomBridge *bridge)
{
    if (bridge == NULL || bridge->sheet_settle == NULL
        || bridge->mutations_unrecorded || bridge->mutations == NULL)
        return;
    ScriptMutationJournal *journal = bridge->mutations;
    if (!script_mutations_owe(journal, SCRIPT_MUTATIONS_OWE_SHEET)
        || script_mutations_trust(journal) != SCRIPT_MUTATIONS_COMPLETE)
        return;
    /* A refused change is not retried read by read: the walk that refused
       it would only refuse again until the DOM changes. */
    if (bridge->sheet_settle_refused
        && bridge->sheet_settle_refused_version == bridge->dom_version)
        return;
    /* Navigation reports where the change it installs reaches
       (js_rt_bridge_computed_style_drop_within) while it installs it. */
    bridge->computed_style_cache.scope_reports = 0;
    bridge->computed_style_cache.scope_whole = false;
    unsigned split = script_split_enter(SCRIPT_SPLIT_LAYOUT);
    bool settled = bridge->sheet_settle(bridge->sheet_settle_opaque);
    script_split_leave(split);
    bridge->sheet_settle_refused = !settled;
    bridge->sheet_settle_refused_version = bridge->dom_version;
    if (!settled) return;
    /* The cascade holds the change now: the relayout keeps the sheet, and
       no answer resolved against the old rules may stand. Navigation
       queued the drops for where it reaches; without its report, all go. */
    journal->stylesheet_rebuild_required = false;
    for (size_t i = 0; i < journal->count; i++)
        journal->records[i].sheet_settled = true;
    bool scoped = bridge->computed_style_cache.scope_reports != 0
        && !bridge->computed_style_cache.scope_whole;
    uint64_t before = document_style_generation();
    document_style_changed();
    if (scoped) js_rt_bridge_computed_style_host_described(bridge, before);
    else bridge->computed_style_cache.dirty_all = true;
}

bool js_rt_bridge_ensure_stylesheet(DomBridge *bridge)
{
    if (bridge == NULL) return false;
    js_rt_bridge_note_parser_writes(bridge);
    if (bridge->stylesheet != NULL) {
        js_rt_bridge_settle_pending_sheets(bridge);
        return bridge->stylesheet != NULL;
    }
    if (bridge->sheet_settle == NULL) return false;
    if (bridge->sheet_settle_refused
        && bridge->sheet_settle_refused_version == bridge->dom_version)
        return false;
    bridge->computed_style_cache.scope_reports = 0;
    bridge->computed_style_cache.scope_whole = false;
    unsigned split = script_split_enter(SCRIPT_SPLIT_LAYOUT);
    bool settled = bridge->sheet_settle(bridge->sheet_settle_opaque);
    script_split_leave(split);
    bridge->sheet_settle_refused = !settled;
    bridge->sheet_settle_refused_version = bridge->dom_version;
    if (!settled || bridge->stylesheet == NULL) return false;
    ScriptMutationJournal *journal = bridge->mutations;
    if (script_mutations_trust(journal) == SCRIPT_MUTATIONS_COMPLETE) {
        journal->stylesheet_rebuild_required = false;
        for (size_t i = 0; i < journal->count; i++)
            journal->records[i].sheet_settled = true;
    }
    document_style_changed();
    bridge->computed_style_cache.dirty_all = true;
    return true;
}

bool js_rt_bridge_flush_synchronous_layout(DomBridge *bridge,
                                           lxb_dom_node_t *node)
{
    if (bridge == NULL || bridge->synchronous_layout == NULL) return false;
    js_rt_bridge_settle_pending_sheets(bridge);
    if (bridge->synchronous_layout_images_only
        && !bridge->synchronous_layout_loading) {
        size_t length = 0;
        const char *name = document_element_name(node, &length);
        if (name == NULL || length != 3 || memcmp(name, "img", 3) != 0)
            return false;
    }
    uint64_t started = js_rt_monotonic_time_ns();
    unsigned split = script_split_enter(SCRIPT_SPLIT_LAYOUT);
    bool flushed = bridge->synchronous_layout(bridge->synchronous_layout_opaque);
    script_split_leave(split);
    uint64_t finished = js_rt_monotonic_time_ns();
    uint64_t elapsed_us = finished >= started
        ? (finished - started) / UINT64_C(1000) : 0;
    bridge->synchronous_layout_calls++;
    bridge->synchronous_layout_us += elapsed_us;
    if (elapsed_us > bridge->synchronous_layout_max_us)
        bridge->synchronous_layout_max_us = elapsed_us;
    return flushed;
}

/* The rule: script never observes a truncated layout.

   A provisional layout (content_limit_y != 0) holds only the screens
   around the reader; after a bounded focus relayout it is the page's
   published layout while idle work completes the rest. Nothing past its
   limit exists in it, so no answer derived from it may reach script:

   - every runtime read of the published layout goes through
     js_rt_bridge_layout, which returns NULL for a truncated layout (the
     answers a page gets before its first layout, never truncated ones);
   - every script entry that reads geometry (element geometry and the
     CSSOM View metrics built on it, getComputedStyle values other than
     transition snapshots, window scroll clamping, and through them
     elementFromPoint and the IntersectionObserver / ResizeObserver
     passes) first completes it through the page's geometry callback,
     exactly like a dirty layout: that builds the complete layout as the
     forced-geometry scratch, which the next relayout or the idle
     completion adopts instead of building it again.

   If the complete build is refused (memory), script reads no layout. */
const LayoutDocument *js_rt_bridge_layout(const DomBridge *bridge)
{
    if (bridge == NULL || bridge->layout == NULL
        || bridge->layout->content_limit_y != 0) return NULL;
    return bridge->layout;
}

bool js_rt_bridge_layout_truncated(const DomBridge *bridge)
{
    return bridge != NULL && bridge->layout != NULL
        && bridge->layout->content_limit_y != 0;
}

/* `node`'s box in a truncated layout when that box is provably the
   complete layout's own: laid out before the cut (a complete prefix,
   layout_note_preview_cut) and wholly inside the region the bounded focus
   relayout proved (navigation_bounded_focus_region). Such an answer is the
   complete layout's answer, so reading it does not observe the truncation.
   NULL otherwise: no proven region, no box, a box the cut ran through or
   that lies past the region. */
const LayoutNodeBox *js_rt_bridge_proven_box(const DomBridge *bridge,
                                             const lxb_dom_node_t *node)
{
    if (!js_rt_bridge_layout_truncated(bridge) || node == NULL
        || bridge->layout_region_end <= 0) return NULL;
    const LayoutDocument *layout = bridge->layout;
    const LayoutNodeBox *box = layout_box_for_node(layout, node);
    if (box == NULL
        || (size_t) (box - layout->node_boxes)
               >= layout->preview_cut_box_count
        || (int64_t) box->y + box->height > bridge->layout_region_end)
        return NULL;
    return box;
}

bool js_rt_style_flushed_pending(JSContext *context)
{
    DomBridge *bridge = JS_GetContextOpaque(context);
    ScriptRuntime *runtime = bridge == NULL ? NULL : bridge->host;
    if (runtime == NULL
        || !JS_IsFunction(context, runtime->motion_style_flushed)) return false;
    return !runtime->motion_style_flushed_notified
        || runtime->motion_last_dom_gen != (bridge->document == NULL
               ? 0 : bridge->document->content_generation)
        || runtime->motion_last_style_gen != document_style_generation()
        || runtime->motion_last_sheet_gen != (bridge->stylesheet == NULL
               ? 0 : bridge->stylesheet->build_generation);
}

bool js_rt_notify_style_flushed(JSContext *context)
{
    DomBridge *bridge = JS_GetContextOpaque(context);
    ScriptRuntime *runtime = bridge == NULL ? NULL : bridge->host;
    if (runtime == NULL
        || !JS_IsFunction(context, runtime->motion_style_flushed)) return true;
    uint64_t dom_gen = bridge->document == NULL
        ? 0 : bridge->document->content_generation;
    uint64_t style_gen = document_style_generation();
    uint64_t sheet_gen = bridge->stylesheet == NULL
        ? 0 : bridge->stylesheet->build_generation;
    if (runtime->motion_style_flushed_notified
        && runtime->motion_last_dom_gen == dom_gen
        && runtime->motion_last_style_gen == style_gen
        && runtime->motion_last_sheet_gen == sheet_gen) {
        return true;
    }
    runtime->motion_style_flushed_notified = true;
    runtime->motion_last_dom_gen = dom_gen;
    runtime->motion_last_style_gen = style_gen;
    runtime->motion_last_sheet_gen = sheet_gen;
    /* Captured during trusted lazy initialization, not looked up through
       mutable page globals. The watcher samples cascade only, never layout. */
    JSValue result = JS_Call(context, runtime->motion_style_flushed,
                             JS_UNDEFINED, 0, NULL);
    bool ok = !JS_IsException(result);
    JS_FreeValue(context, result);
    return ok;
}

static FetchScheduler *bridge_fetch_scheduler_create(
    DomBridge *bridge, size_t maximum_reserved_bytes)
{
    if (bridge == NULL || bridge->budget == NULL) return NULL;
    FetchSchedulerDomain *domain = bridge->fetch_scheduler_domain;
    bool created_domain = domain == NULL;
    if (created_domain) {
        domain = fetch_scheduler_domain_create(
            bridge->budget, SCRIPT_RUNTIME_FETCH_CONCURRENCY);
        if (domain == NULL) return NULL;
    }
    FetchScheduler *scheduler = fetch_scheduler_create_in_domain(
        domain, SCRIPT_RUNTIME_FETCH_CONCURRENCY,
        maximum_reserved_bytes);
    if (scheduler == NULL && created_domain) {
        fetch_scheduler_domain_release(domain);
        return NULL;
    }
    if (created_domain) bridge->fetch_scheduler_domain = domain;
    /* The bridge still owns CORS, credentials, redirect policy and promise /
       script delivery. On PSP only each resulting immutable wire hop is
       produced by the bounded curl worker, preserving the shared domain's
       concurrency cap and all browser-thread observable ordering. */
    (void) fetch_scheduler_enable_background_transport(scheduler, true);
    return scheduler;
}

uintptr_t js_rt_node_owner_identity(const lxb_dom_node_t *node)
{
    return node == NULL ? 0 : (uintptr_t) node->owner_document;
}

ElementScrollIntent *js_rt_bridge_scroll_intent_find(
    DomBridge *bridge, const lxb_dom_node_t *node)
{
    if (bridge == NULL || node == NULL) return NULL;
    for (size_t i = 0; i < bridge->scroll_intent_count; i++) {
        if (bridge->scroll_intents[i].node == node) {
            return &bridge->scroll_intents[i];
        }
    }
    return NULL;
}

ElementScrollIntent *js_rt_bridge_scroll_intent_wanted(
    DomBridge *bridge, const lxb_dom_node_t *node)
{
    ElementScrollIntent *intent = js_rt_bridge_scroll_intent_find(bridge, node);
    return intent == NULL || intent->state != SCROLL_INTENT_WANTED
        ? NULL : intent;
}

void js_rt_bridge_scroll_intents_retire(DomBridge *bridge,
                                        const lxb_dom_node_t *root)
{
    size_t kept = 0;
    for (size_t i = 0; i < bridge->scroll_intent_count; i++) {
        const lxb_dom_node_t *at = bridge->scroll_intents[i].node;
        while (at != NULL && at != root) at = at->parent;
        if (at == NULL)
            bridge->scroll_intents[kept++] = bridge->scroll_intents[i];
    }
    bridge->scroll_intent_count = kept;
}

ElementScrollIntent *js_rt_bridge_scroll_intent_set(
    DomBridge *bridge, lxb_dom_node_t *node, int scroll_x, int scroll_y)
{
    if (bridge == NULL || node == NULL) return NULL;
    ElementScrollIntent *intent = js_rt_bridge_scroll_intent_find(bridge, node);
    if (intent == NULL
        && bridge->scroll_intent_count < DOM_SCROLL_INTENT_LIMIT) {
        intent = &bridge->scroll_intents[bridge->scroll_intent_count++];
    } else if (intent == NULL) {
        size_t oldest = 0;
        for (size_t i = 1; i < bridge->scroll_intent_count; i++) {
            const ElementScrollIntent *at = &bridge->scroll_intents[i];
            const ElementScrollIntent *least = &bridge->scroll_intents[oldest];
            bool wanted = at->state == SCROLL_INTENT_WANTED;
            if (wanted == (least->state == SCROLL_INTENT_WANTED)
                ? at->sequence < least->sequence : !wanted) oldest = i;
        }
        intent = &bridge->scroll_intents[oldest];
    }
    uint32_t sequence = ++bridge->scroll_intent_sequence;
    if (sequence == 0) sequence = ++bridge->scroll_intent_sequence;
    *intent = (ElementScrollIntent) {
        .node = node,
        .sequence = sequence,
        .scroll_x = scroll_x,
        .scroll_y = scroll_y
    };
    return intent;
}

void js_rt_bridge_scroll_intents_apply(DomBridge *bridge,
                                       LayoutDocument *layout,
                                       ScrollIntentLayout kind)
{
    bool whole = kind != SCROLL_INTENT_STALE_LAYOUT
        && layout->content_limit_y == 0;
    for (size_t i = 0; i < bridge->scroll_intent_count; i++) {
        ElementScrollIntent *intent = &bridge->scroll_intents[i];
        if (!whole && intent->state != SCROLL_INTENT_WANTED) continue;
        if (intent->state != SCROLL_INTENT_HELD)
            (void) layout_scroll_node(layout, intent->node, intent->scroll_x,
                                      intent->scroll_y);
        const LayoutNodeBox *box = whole
            ? layout_box_for_node(layout, intent->node) : NULL;
        /* A box that cannot scroll at all lost its position as one that is
           gone did: overflow:visible for a while. */
        if (box != NULL && !box->clips_x && !box->clips_y) box = NULL;
        if (box == NULL) {
            if (whole && intent->state == SCROLL_INTENT_HELD)
                intent->state = SCROLL_INTENT_AWAY;
            continue;
        }
        bool taken = box->scroll_x == intent->scroll_x
            && box->scroll_y == intent->scroll_y;
        if (intent->state == SCROLL_INTENT_WANTED && !taken
            && kind != SCROLL_INTENT_SNAPSHOT) continue;
        /* A layout made for a script's question may never be shown. */
        if (kind != SCROLL_INTENT_SNAPSHOT) intent->state = SCROLL_INTENT_HELD;
        intent->scroll_x = box->scroll_x;
        intent->scroll_y = box->scroll_y;
    }
}

void js_rt_bridge_scroll_element(DomBridge *bridge, lxb_dom_node_t *node,
                                 int x, int y, bool moving)
{
    bool current = bridge->relayout_dirty == NULL || !*bridge->relayout_dirty
        || js_rt_bridge_flush_synchronous_layout(bridge, node);
    LayoutDocument *layout = bridge->layout;
    if (layout != NULL && layout_scroll_node(layout, node, x, y)) {
        if (!moving) (void) layout_scroll_node_snap(layout, node);
        const LayoutNodeBox *box = !current || layout->content_limit_y != 0
            ? NULL : layout_box_for_node(layout, node);
        if (box != NULL) {
            /* What the box can take is where it is from now on. */
            x = box->scroll_x;
            y = box->scroll_y;
        }
    }
    (void) js_rt_bridge_scroll_intent_set(bridge, node, x, y);
    if (current && layout != NULL && bridge->host != NULL
        && bridge->host->geometry_layout == NULL
        && !bridge->layout_from_parser)
        js_rt_bridge_scroll_intents_apply(bridge, layout, SCROLL_INTENT_PAGE);
}

ScriptElementState *js_rt_script_element_state_find(
    DomBridge *bridge, const lxb_dom_node_t *node)
{
    if (bridge == NULL || node == NULL) return NULL;
    for (size_t i = 0; i < bridge->script_element_count; i++) {
        if (bridge->script_elements[i].node == node) {
            return &bridge->script_elements[i];
        }
    }
    return NULL;
}

ScriptElementState *js_rt_script_element_state_register(
    DomBridge *bridge, lxb_dom_node_t *node, bool html)
{
    ScriptElementState *state = js_rt_script_element_state_find(bridge, node);
    if (state != NULL) return state;
    if (bridge == NULL || node == NULL
        || bridge->script_element_count >= SCRIPT_DYNAMIC_NODE_LIMIT) {
        return NULL;
    }
    if (bridge->script_element_count == bridge->script_element_capacity) {
        size_t capacity = bridge->script_element_capacity == 0 ? 32u
            : bridge->script_element_capacity * 2u;
        ScriptElementState *grown = budget_realloc(
            bridge->budget, bridge->script_elements,
            capacity * sizeof(*grown));
        if (grown == NULL) return NULL;
        bridge->script_elements = grown;
        bridge->script_element_capacity = capacity;
    }
    state = &bridge->script_elements[bridge->script_element_count++];
    uint32_t identity = ++bridge->next_script_element_identity;
    if (identity == 0) identity = ++bridge->next_script_element_identity;
    *state = (ScriptElementState) {
        .node = node,
        .identity = identity,
        .programmatic = true,
        .html = html,
        .force_async = html
    };
    return state;
}

bool js_rt_node_is_strict_descendant(const lxb_dom_node_t *node,
                                     const lxb_dom_node_t *ancestor)
{
    if (node == NULL || ancestor == NULL || node == ancestor) return false;
    size_t climbed = 0;
    for (const lxb_dom_node_t *at = node->parent;
         at != NULL && climbed++ < DOM_TRAVERSAL_VISIT_LIMIT;
         at = at->parent) {
        if (at == ancestor) return true;
    }
    return false;
}

void js_rt_script_element_states_purge_retiring(DomBridge *bridge)
{
    if (bridge == NULL) return;
    size_t output = 0;
    for (size_t i = 0; i < bridge->script_element_count; i++) {
        if (bridge->script_elements[i].retiring) continue;
        if (output != i) bridge->script_elements[output] =
            bridge->script_elements[i];
        output++;
    }
    bridge->script_element_count = output;
}

/* The configured source total is a floor, not a ceiling. Committed source
   is compiled and then dropped or stripped, so the total bounds work rather
   than memory; once past it, a script is still admitted while the page
   Budget keeps the realm's growth reserve free for the body in flight. On
   the PSP chatgpt.com's client committed ~2 MiB of modules at startup and
   every module its send path imports was refused. */
void js_rt_bridge_script_bytes_admit(DomBridge *bridge, size_t bytes)
{
    const ScriptRuntime *runtime = bridge == NULL ? NULL : bridge->host;
    if (runtime == NULL || !runtime->heap_growth_enabled || bytes == 0
        || runtime->budget == NULL
        || bridge->script_quota_bytes
               > SIZE_MAX - bridge->script_quota_reserved_bytes) return;
    size_t used = bridge->script_quota_bytes
        + bridge->script_quota_reserved_bytes;
    if (used <= bridge->maximum_script_bytes
        && bytes <= bridge->maximum_script_bytes - used) return;
    /* Compiled-script tables give way before the raise is limited. */
    if (bytes <= SIZE_MAX - runtime->heap_growth_reserve)
        (void) budget_make_room(runtime->budget,
                                runtime->heap_growth_reserve + bytes);
    size_t free_bytes = budget_remaining(runtime->budget);
    if (free_bytes <= runtime->heap_growth_reserve) return;
    size_t spare = free_bytes - runtime->heap_growth_reserve;
    if (bytes > spare) bytes = spare;
    if (bytes > SIZE_MAX - used) return;
    if (used + bytes > bridge->maximum_script_bytes) {
        bridge->maximum_script_bytes = used + bytes;
        bridge->script_quota_pressure_raises++;
    }
}

ScriptQuotaReserveResult js_rt_bridge_script_quota_reserve_bounded(
DomBridge *bridge, ScriptQuotaCountMode count_mode,
size_t requested_max_bytes, size_t reservation_ceiling,
ScriptQuotaReservation *reservation)
{
    if (bridge == NULL || reservation == NULL || reservation->active
        || (count_mode != SCRIPT_QUOTA_NEW_EXECUTABLE
            && count_mode != SCRIPT_QUOTA_PRECOUNTED_EXECUTABLE)
        || requested_max_bytes == SIZE_MAX || reservation_ceiling == 0
        || reservation_ceiling == SIZE_MAX) {
        return SCRIPT_QUOTA_RESERVE_REJECTED;
    }
    if (count_mode == SCRIPT_QUOTA_NEW_EXECUTABLE
        && bridge->script_quota_count >= bridge->maximum_scripts) {
        js_rt_trace_script_quota_rejection(bridge, "count");
        return SCRIPT_QUOTA_RESERVE_REJECTED;
    }

    size_t desired = requested_max_bytes;
    if (desired > reservation_ceiling) desired = reservation_ceiling;
    js_rt_bridge_script_bytes_admit(bridge, desired);
    if (desired != 0) {
        if (bridge->script_quota_bytes >= bridge->maximum_script_bytes) {
            js_rt_trace_script_quota_rejection(bridge, "source-bytes");
            return SCRIPT_QUOTA_RESERVE_REJECTED;
        }
        size_t logical_remaining = bridge->maximum_script_bytes
            - bridge->script_quota_bytes;
        if (desired > logical_remaining) desired = logical_remaining;
        if (bridge->script_quota_reserved_bytes > logical_remaining) {
            js_rt_trace_script_quota_rejection(
                bridge, "reservation-accounting");
            return SCRIPT_QUOTA_RESERVE_REJECTED;
        }
        size_t available = logical_remaining
            - bridge->script_quota_reserved_bytes;
        /* Reservations are temporary, while logical_remaining reflects
           source bytes already committed to the realm.  Starting an unknown
           network response with a limit reduced only by a peer reservation
           can reject a body that would fit as soon as that peer commits its
           smaller actual length.  Wait instead; after peer settlement the
           logical clamp above determines any genuinely permanent reduction. */
        if (desired > available) return SCRIPT_QUOTA_RESERVE_DEFERRED;
    }

    if (count_mode == SCRIPT_QUOTA_NEW_EXECUTABLE) {
        bridge->script_quota_count++;
    }
    bridge->script_quota_reserved_bytes += desired;
    reservation->reserved_bytes = desired;
    reservation->active = true;
    return SCRIPT_QUOTA_RESERVE_GRANTED;
}

ScriptQuotaReserveResult js_rt_bridge_script_quota_reserve(
DomBridge *bridge, ScriptQuotaCountMode count_mode,
size_t requested_max_bytes, ScriptQuotaReservation *reservation)
{
    return js_rt_bridge_script_quota_reserve_bounded(
        bridge, count_mode, requested_max_bytes,
        bridge == NULL ? 0 : bridge->maximum_script_file_bytes, reservation);
}

ScriptQuotaReserveResult js_rt_bridge_script_quota_reserve_known(
DomBridge *bridge, ScriptQuotaCountMode count_mode,
size_t exact_source_bytes, ScriptQuotaReservation *reservation)
{
    if (bridge != NULL && exact_source_bytes != SIZE_MAX)
        js_rt_bridge_script_bytes_admit(bridge, exact_source_bytes);
    if (bridge == NULL || reservation == NULL || reservation->active
        || (count_mode != SCRIPT_QUOTA_NEW_EXECUTABLE
            && count_mode != SCRIPT_QUOTA_PRECOUNTED_EXECUTABLE)
        || exact_source_bytes == SIZE_MAX
        || exact_source_bytes > bridge->maximum_script_bytes
        || (count_mode == SCRIPT_QUOTA_NEW_EXECUTABLE
            && bridge->script_quota_count >= bridge->maximum_scripts)
        || bridge->script_quota_bytes
               > bridge->maximum_script_bytes - exact_source_bytes
        || bridge->script_quota_reserved_bytes
               > SIZE_MAX - exact_source_bytes) {
        return SCRIPT_QUOTA_RESERVE_REJECTED;
    }
    /* A fresh cache hit has an exact, already-owned length and consumes no
       scheduler response reservation. Let it race an unknown network peer:
       whichever commits first wins the logical byte quota, while the loser
       fails closed at commit. This preserves as-ready classic-script order
       without permitting the sum of committed source bytes to exceed the
       realm limit. */
    if (count_mode == SCRIPT_QUOTA_NEW_EXECUTABLE) {
        bridge->script_quota_count++;
    }
    bridge->script_quota_reserved_bytes += exact_source_bytes;
    reservation->reserved_bytes = exact_source_bytes;
    reservation->active = true;
    return SCRIPT_QUOTA_RESERVE_GRANTED;
}

bool js_rt_bridge_script_quota_expand(
DomBridge *bridge, ScriptQuotaReservation *reservation,
size_t exact_source_bytes)
{
    if (bridge != NULL && reservation != NULL && reservation->active
        && exact_source_bytes > reservation->reserved_bytes)
        js_rt_bridge_script_bytes_admit(
            bridge, exact_source_bytes - reservation->reserved_bytes);
    if (bridge == NULL || reservation == NULL || !reservation->active
        || exact_source_bytes < reservation->reserved_bytes
        || exact_source_bytes > bridge->maximum_script_bytes
        || bridge->script_quota_bytes > bridge->maximum_script_bytes
        || bridge->script_quota_reserved_bytes
               > bridge->maximum_script_bytes - bridge->script_quota_bytes) {
        return false;
    }
    size_t additional = exact_source_bytes - reservation->reserved_bytes;
    size_t available = bridge->maximum_script_bytes
        - bridge->script_quota_bytes
        - bridge->script_quota_reserved_bytes;
    if (additional > available) return false;
    bridge->script_quota_reserved_bytes += additional;
    reservation->reserved_bytes = exact_source_bytes;
    return true;
}

bool js_rt_bridge_script_quota_commit(
DomBridge *bridge, ScriptQuotaReservation *reservation,
size_t actual_source_bytes)
{
    if (bridge == NULL || reservation == NULL || !reservation->active
        || actual_source_bytes > reservation->reserved_bytes
        || reservation->reserved_bytes > bridge->script_quota_reserved_bytes
        || actual_source_bytes > bridge->maximum_script_bytes
                              - bridge->script_quota_bytes) {
        return false;
    }
    bridge->script_quota_reserved_bytes -= reservation->reserved_bytes;
    bridge->script_quota_bytes += actual_source_bytes;
    memset(reservation, 0, sizeof(*reservation));
    return true;
}

void js_rt_bridge_script_quota_abort(
DomBridge *bridge, ScriptQuotaReservation *reservation)
{
    if (bridge == NULL || reservation == NULL || !reservation->active) return;
    if (reservation->reserved_bytes <= bridge->script_quota_reserved_bytes) {
        bridge->script_quota_reserved_bytes -= reservation->reserved_bytes;
    } else {
        bridge->script_quota_reserved_bytes = 0;
    }
    memset(reservation, 0, sizeof(*reservation));
}

typedef struct {
    bool enabled;
    uint64_t seed;
} DeterministicReplayConfig;

static DeterministicReplayConfig deterministic_replay;
static ScriptTimerClock timer_clock;

bool script_execution_policy_for_profile(
    ScriptExecutionProfile profile, ScriptExecutionPolicy *policy)
{
    if (policy == NULL) return false;
    *policy = (ScriptExecutionPolicy) {
        .slow_compile_threshold_us = SCRIPT_DEFAULT_SLOW_DEPENDENCY_US,
        .slow_callback_threshold_us = SCRIPT_DEFAULT_SLOW_DEPENDENCY_US
    };
    switch (profile) {
    case SCRIPT_EXECUTION_PROFILE_LAB:
        return true;
    case SCRIPT_EXECUTION_PROFILE_PSP_STRICT:
        policy->maximum_advance_time_us = 16000;
        policy->maximum_host_compile_source_bytes =
            SCRIPT_PSP_STRICT_MAXIMUM_HOST_COMPILE_BYTES;
        return true;
    case SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC:
        policy->maximum_advance_time_us = 16000;
        /* The source ceiling (4 MiB): the page heap grows with the Budget,
           so whether a unit compiles is a memory question that
           js_rt_compile_source_admitted answers from the measured compile
           working set (script_admission.h). The 512 KiB unit this replaced
           refused app bundles on 17 of 55 census pages. Strict remains at
           the smaller 256 KiB unit. */
        policy->maximum_host_compile_source_bytes =
            SCRIPT_PSP_MAXIMUM_HOST_COMPILE_BYTES;
        /* News front pages carry 9-10 thousand elements and walk them
           all, and component pages keep tens of thousands of touched nodes
           connected: the table grows as memory allows, up to the bound
           the handle encoding needs. Strict keeps the base table. */
        policy->dom_handle_slot_capacity =
            SCRIPT_DOM_HANDLE_SLOT_CAPACITY_REALISTIC;
        return true;
    default:
        *policy = (ScriptExecutionPolicy) {0};
        return false;
    }
}

void script_runtime_configure_deterministic_replay(bool enabled,
                                                   unsigned long long seed)
{
    deterministic_replay.enabled = enabled;
    /* Zero is an explicit seed in the versioned derivation, not a sentinel. */
    deterministic_replay.seed = (uint64_t) seed;
}

void script_runtime_configure_timer_clock(ScriptTimerClock clock)
{
    timer_clock = clock;
}

static uint64_t replay_random_mix(uint64_t value)
{
    value = (value ^ (value >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    value = (value ^ (value >> 27)) * UINT64_C(0x94d049bb133111eb);
    return value ^ (value >> 31);
}

static uint64_t replay_entropy_hash_byte(uint64_t hash, uint8_t byte)
{
    return (hash ^ (uint64_t) byte) * UINT64_C(0x100000001b3);
}

static bool replay_document_url_exact(const char *url, size_t *length)
{
    if (length != NULL) *length = 0;
    if (url == NULL) return false;
    size_t size = 0;
    while (size < TILEFINCH_URL_SERIALIZED_LIMIT && url[size] != '\0') size++;
    if (size == 0 || size >= TILEFINCH_URL_SERIALIZED_LIMIT) return false;
    char normalized[TILEFINCH_URL_SERIALIZED_LIMIT];
    if (!tilefinch_url_normalize(url, normalized, sizeof(normalized))
        || strlen(normalized) != size || memcmp(normalized, url, size) != 0) {
        return false;
    }
    if (length != NULL) *length = size;
    return true;
}

uint64_t script_runtime_deterministic_entropy_state_v1(
    uint64_t seed, const char *serialized_document_url,
    ScriptDocumentScope scope)
{
    /* `splitmix64-url-scope-v1` hashes this exact byte stream with FNV-1a-64:
         ASCII contract label including its trailing NUL,
         seed as eight little-endian bytes,
         one scope byte (0 top-level, 1 child-frame),
         URL byte length as uint64 little-endian,
         serialized URL bytes excluding their trailing NUL.
       The standard SplitMix64 finalizer (without the stream gamma) avalanches
       the hash. This is allocation-free and independent of host endianness. */
    static const uint8_t contract[] = "splitmix64-url-scope-v1";
    size_t url_length = 0;
    if (scope != SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL
        && scope != SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME) return 0;
    if (!replay_document_url_exact(
            serialized_document_url, &url_length)) return 0;
    const uint8_t *url = (const uint8_t *) serialized_document_url;
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (size_t index = 0; index < sizeof(contract); index++) {
        hash = replay_entropy_hash_byte(hash, contract[index]);
    }
    for (unsigned shift = 0; shift < 64; shift += 8) {
        hash = replay_entropy_hash_byte(hash, (uint8_t) (seed >> shift));
    }
    hash = replay_entropy_hash_byte(
        hash, scope == SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME ? 1u : 0u);
    uint64_t serialized_length = (uint64_t) url_length;
    for (unsigned shift = 0; shift < 64; shift += 8) {
        hash = replay_entropy_hash_byte(
            hash, (uint8_t) (serialized_length >> shift));
    }
    for (size_t index = 0; index < url_length; index++) {
        hash = replay_entropy_hash_byte(hash, url[index]);
    }
    uint64_t state = replay_random_mix(hash);
    return state == 0 ? UINT64_C(1) : state;
}

uint64_t js_rt_replay_random_next(uint64_t *state)
{
    *state += UINT64_C(0x9e3779b97f4a7c15);
    return replay_random_mix(*state);
}

FetchScheduler *script_runtime_fetch_scheduler(ScriptRuntime *runtime)
{
    if (runtime == NULL) return NULL;
    DomBridge *bridge = &runtime->bridge;
    if (bridge->fetch_scheduler == NULL) {
        /* Room for SCRIPT_DYNAMIC_INFLIGHT_REQUESTS responses at the
           realm's full source bound (see the constant). */
        size_t pool = bridge->maximum_script_bytes;
        pool = pool > SCRIPT_REALM_MAXIMUM_TOTAL_BYTES
                          / SCRIPT_DYNAMIC_INFLIGHT_REQUESTS
            ? SCRIPT_REALM_MAXIMUM_TOTAL_BYTES
            : pool * SCRIPT_DYNAMIC_INFLIGHT_REQUESTS;
        bridge->fetch_scheduler = bridge_fetch_scheduler_create(
            bridge, pool);
    }
    return bridge->fetch_scheduler;
}

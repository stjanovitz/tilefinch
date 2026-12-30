#include "browser_engine_internal.h"
#include "tilefinch/browser_services.h"
#include "browser_engine_probes.h"

static bool browser_engine_complete_layout(
    BrowserEngine *engine, const lxb_dom_node_t *const *through,
    size_t through_count);

static bool browser_engine_find_refresh(BrowserEngine *engine);

bool browser_engine_input_ready(const BrowserEngine *engine)
{
    return engine != NULL && engine->state == BROWSER_ENGINE_ACTIVE
        && engine->navigation_ready && engine->navigation.page.loaded
        && engine->controller_ready;
}

/* The frontend half of the rule that nothing answers from past a bounded
   focus layout's region (NavigationPage bounded_focus_region_end; script's
   half is js_rt_bridge_layout). Input that could read the page beyond the
   region (scrolling, pointer hit tests outside a proof, activation, text
   editing, view and anchor restores, find) completes the layout first;
   only focus moves the controller proves confined to the region skip it.
   Author mutations still pending publish first (the completion waits for
   them). A refused completion refuses the input, with an error, instead of
   answering it from the truncated layout. */
bool browser_engine_settle_bounded_layout(BrowserEngine *engine)
{
    if (navigation_bounded_focus_region_end(&engine->navigation) == 0)
        return true;
    engine->navigation.performance.bounded_focus_input_settles++;
    (void) browser_engine_complete_layout(engine, NULL, 0);
    /* The pending mutations' relayout can retire a page that no longer
       fits: the input then has no page to act on. */
    if (!engine->navigation.page.loaded)
        return browser_engine_report_retired_update(engine, "input-settle");
    if (navigation_bounded_focus_region_end(&engine->navigation) == 0)
        return true;
    return browser_engine_set_error_code(
        engine, TILEFINCH_SUBSYSTEM_ENGINE,
        TILEFINCH_DIAGNOSTIC_LAYOUT_FAILED, "bounded-layout-settle",
        "the page's layout could not be completed for this input");
}

static bool browser_engine_settle_for_focus_move(
    BrowserEngine *engine, bool relative, bool forward,
    ControllerFocusDirection direction)
{
    int region_end = navigation_bounded_focus_region_end(&engine->navigation);
    return region_end == 0
        || controller_focus_move_within(&engine->controller, relative,
                                        forward, direction, region_end)
        || browser_engine_settle_bounded_layout(engine);
}

/* The page's focus() and blur() reach the frontend's focus once per turn,
   and never between a press and its click, which they must not retarget. */
static bool browser_engine_follow_page_focus(BrowserEngine *engine)
{
    ScriptRuntime *runtime = engine->navigation.page.runtime;
    BrowserController *controller = &engine->controller;
    if (runtime == NULL || controller->pointer_down_active
        || controller->pointer_click_pending
        || engine->navigation.page.basic_presentation
        || navigation_bounded_focus_region_end(&engine->navigation) != 0)
        return false;
    long handle = 0;
    unsigned news = script_runtime_take_focus_news(runtime, &handle);
    if (news == 0) return false;
    lxb_dom_node_t *node = handle == 0 ? NULL
        : script_runtime_node_handle_resolve_connected(runtime, handle);
    if (handle != 0 && node == NULL) return false;
    return controller_follow_page_focus(
        controller, node, (news & SCRIPT_FOCUS_KEEPS_SCROLL) == 0);
}

static bool browser_engine_finish_input_with_focus(BrowserEngine *engine,
                                                    bool succeeded, bool user_focus)
{
    if (engine != NULL && !engine->navigation.page.loaded) {
        /* Event dispatch may have committed a destructive DOM mutation before
           its replacement layout was refused. The controller can still
           report a delivered/default action from the now-retired realm, so
           page lifetime—not the action outcome—is the authoritative shell
           ownership check. */
        return browser_engine_report_retired_update(engine, "input-publication");
    }
    if (!succeeded) {
        return false;
    }
    /* Initial autofocus may be retried after a resource relayout. Once an
       explicit focus or scroll has succeeded, the user's view owns the
       viewport, even if that input did not activate a control. */
    engine->autofocus_pending = false;
    /* Explicit focus/scroll/pointer actions retain immediate feedback, even
       during the provider's short automatic first-paint coalescing window. */
    engine->initial_tile_hold = false;
    if (engine->render_ready)
        (void) navigation_prepare_near_vector_images(&engine->navigation);
    if (engine->render_ready
        && engine->render_relayout_generation
               != engine->navigation.incremental_relayouts
        && !browser_engine_apply_layout_damage(engine)) return false;
    (void) browser_engine_follow_page_focus(engine);
    if (!browser_engine_apply_focus_paint(engine)) return false;
    if (provider_result_focused(engine))
        provider_browsing(engine, user_focus);
    browser_engine_store_current_focus(engine);
    browser_engine_clear_error(engine);
    return true;
}

bool browser_engine_finish_input(BrowserEngine *engine, bool succeeded)
{
    return browser_engine_finish_input_with_focus(engine, succeeded, false);
}

static bool browser_engine_finish_focus_input(BrowserEngine *engine, bool succeeded)
{
    return browser_engine_finish_input_with_focus(engine, succeeded, true);
}

bool browser_engine_focus_move(BrowserEngine *engine, bool forward)
{
    if (!browser_engine_input_ready(engine)) return false;
    if (forward) provider_browsing(engine, false);
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_for_focus_move(
            engine, true, forward, CONTROLLER_FOCUS_DOWN)) return false;
    bool moved = forward ? controller_focus_next(&engine->controller)
                         : controller_focus_previous(&engine->controller);
    if (!moved && engine->navigation.page.basic_presentation
        && engine->navigation.page.layout_provisional
        && browser_engine_complete_layout(engine, NULL, 0u)) {
        moved = forward ? controller_focus_next(&engine->controller)
                        : controller_focus_previous(&engine->controller);
    }
    return browser_engine_finish_focus_input(engine, moved);
}

#ifdef TILEFINCH_LIBRARY_BRIDGE
bool browser_engine_focus_dial(BrowserEngine *engine, bool forward, bool groups)
{
    if (!browser_engine_input_ready(engine)) return false;
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    return browser_engine_finish_focus_input(
        engine, controller_focus_dial(&engine->controller, forward, groups));
}
#endif

bool browser_engine_focus_direction(BrowserEngine *engine,
                                    ControllerFocusDirection direction)
{
    if (!browser_engine_input_ready(engine)) return false;
    if (direction == CONTROLLER_FOCUS_DOWN) provider_browsing(engine, false);
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_for_focus_move(
            engine, false, false, direction)) return false;
    return browser_engine_finish_focus_input(
        engine, controller_focus_direction(&engine->controller, direction));
}

bool browser_engine_press_arrow(BrowserEngine *engine,
                                ControllerFocusDirection direction)
{
    if (!browser_engine_input_ready(engine)
        || direction < CONTROLLER_FOCUS_UP
        || direction > CONTROLLER_FOCUS_RIGHT) return false;
    browser_engine_cancel_idle_work(engine);
    if (navigation_dispatch_page_arrow(&engine->navigation, (int) direction))
        return browser_engine_finish_focus_input(engine, true);
    return browser_engine_focus_direction(engine, direction);
}

bool browser_engine_focus_at(BrowserEngine *engine, int x, int y)
{
    if (!browser_engine_input_ready(engine)) return false;
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    return browser_engine_finish_focus_input(
        engine, controller_focus_at(&engine->controller, x, y));
}

#ifdef TILEFINCH_MULTITOUCH
bool browser_engine_contact(BrowserEngine *engine, unsigned id, ControllerPointerPhase phase,
                            int x, int y, bool tap, bool *claimed, bool *activate)
{
    if (!browser_engine_input_ready(engine)) return false;
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    return browser_engine_finish_focus_input(engine,
        controller_contact(&engine->controller, id, phase, x, y, tap, claimed, activate));
}
#endif

bool browser_engine_pointer_event(BrowserEngine *engine,
                                  ControllerPointerPhase phase,
                                  int x, int y, bool *activate,
                                  bool *page_changed)
{
    if (activate != NULL) *activate = false;
    if (page_changed != NULL) *page_changed = false;
    if (!browser_engine_input_ready(engine)) return false;
    if (phase == CONTROLLER_POINTER_MOVE && y > engine->controller.pointer_y)
        provider_browsing(engine, false);
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    size_t relayouts = engine->navigation.incremental_relayouts;
    const NavigationEntry *before_entry =
        navigation_current(&engine->navigation);
    int scroll_y = before_entry == NULL ? 0 : before_entry->scroll_y;
    if (!browser_engine_finish_focus_input(
            engine, controller_pointer_event(
                        &engine->controller, phase, x, y, activate))) {
        return false;
    }
    const NavigationEntry *after_entry =
        navigation_current(&engine->navigation);
    bool scrolled = after_entry != NULL && after_entry->scroll_y != scroll_y;
    if (scrolled) provider_browsing(engine, true);
    if (page_changed != NULL) {
        *page_changed =
            relayouts != engine->navigation.incremental_relayouts || scrolled;
    }
    return true;
}

bool browser_engine_pointer_commit_click(BrowserEngine *engine)
{
    if (!browser_engine_input_ready(engine)) return false;
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    return browser_engine_finish_focus_input(
        engine, controller_commit_pointer_click(&engine->controller));
}

bool browser_engine_focus_node(BrowserEngine *engine, lxb_dom_node_t *node)
{
    if (!browser_engine_input_ready(engine) || node == NULL) return false;
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    return browser_engine_finish_focus_input(
        engine, controller_focus_node(&engine->controller, node));
}

static void provider_scroll_input(BrowserEngine *engine, int direction)
{
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    if (direction > 0 || (direction < 0 && entry != NULL && entry->scroll_y > 0))
        provider_browsing(engine, true);
}

bool browser_engine_scroll_by(BrowserEngine *engine, int delta_y)
{
    if (!browser_engine_input_ready(engine)) return false;
    provider_scroll_input(engine, delta_y);
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    return browser_engine_finish_input(
        engine, controller_scroll_by(
                    &engine->controller, delta_y,
                    engine->config.device.framebuffer_height));
}

bool browser_engine_scroll_settle(BrowserEngine *engine)
{
    if (!browser_engine_input_ready(engine)) return false;
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    return browser_engine_finish_input(
        engine, controller_scroll_settle(&engine->controller));
}

LayoutCursor browser_engine_pointer_cursor(const BrowserEngine *engine)
{
    return engine == NULL ? LAYOUT_CURSOR_AUTO
        : controller_pointer_cursor(&engine->controller);
}

LayoutScrollbarWidth browser_engine_root_scrollbar_width(
    const BrowserEngine *engine)
{
    return engine == NULL ? LAYOUT_SCROLLBAR_AUTO
        : controller_root_scrollbar_width(&engine->controller);
}

bool browser_engine_scroll_step(BrowserEngine *engine, int direction,
                                unsigned held_frames)
{
    if (!browser_engine_input_ready(engine)) return false;
    provider_scroll_input(engine, direction);
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    return browser_engine_finish_input(
        engine, controller_scroll_step(
                    &engine->controller, direction, held_frames,
                    engine->config.device.framebuffer_height));
}

bool browser_engine_scroll_page(BrowserEngine *engine, int direction)
{
    if (!browser_engine_input_ready(engine)) return false;
    provider_scroll_input(engine, direction);
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    return browser_engine_finish_input(
        engine, controller_scroll_page(
                    &engine->controller, direction,
                    engine->config.device.framebuffer_height));
}

/* A layout completion, or a provisional relayout, is building beside the
   committed page: page presses may scroll and raster it at checkpoints. */
bool browser_engine_layout_completion_running(const BrowserEngine *engine)
{
    return engine != NULL && (engine->layout_completion_running
                              || engine->navigation.committed_layout_servable);
}

bool browser_engine_completion_scroll_page(BrowserEngine *engine,
                                           int direction)
{
    if (!browser_engine_layout_completion_running(engine)
        || !engine->render_ready || !engine->navigation.page.loaded
        || engine->render.preparation_polling || engine->render.frame_composing)
        return false;
    if (!controller_scroll_page(&engine->controller, direction,
                                engine->config.device.framebuffer_height))
        return false;
    /* Publish the move at once; the checkpoints fill the rest. */
    engine->completion_frame_pending = true;
    engine->completion_scrolled = true;
    (void) browser_engine_render_placeholder_frame(engine, NULL);
    return true;
}

bool browser_engine_preview_page_presses(BrowserEngine *engine, int presses)
{
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (engine != NULL && engine->frame_held) return false;
#endif
    if (engine == NULL || !engine->render_ready
        || !engine->navigation.page.loaded) return false;
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    int step = controller_page_press_preview_step(&engine->controller);
    if (entry == NULL || step <= 0) return false;
    long long target = (long long) entry->scroll_y + (long long) presses * step;
    if (target < 0) target = 0;
    if (target > INT_MAX) target = INT_MAX;
    if (!tile_cache_compose_resident(
            &engine->render,
            viewport_css_to_device(&engine->navigation.viewport, (int) target),
            engine->config.device.framebuffer_width,
            engine->config.device.framebuffer_height)) return false;
    engine->press_preview_shown = true;
    return true;
}

bool browser_engine_take_press_preview(BrowserEngine *engine)
{
    if (engine == NULL || !engine->press_preview_shown) return false;
    engine->press_preview_shown = false;
    return true;
}

bool browser_engine_completion_raster_step(BrowserEngine *engine,
                                           bool show_progress)
{
    if (!browser_engine_layout_completion_running(engine)
        || !engine->completion_frame_pending || !engine->render_ready
        || !engine->navigation.page.loaded || engine->render.preparation_polling
        || engine->render.frame_composing) return false;
    size_t before = engine->render.frame_job_units;
    /* The 8 ms budget bounds the slice; the unit cap only stops a run of
       cheap tiles from outlasting it. */
    BrowserRenderJobStatus status =
        browser_engine_render_frame_bounded(engine, 8000, 16);
    if (status == BROWSER_RENDER_JOB_COMPLETE) {
        engine->completion_frame_pending = false;
        return true;
    }
    if (status != BROWSER_RENDER_JOB_PENDING) {
        engine->completion_frame_pending = false;
        return false;
    }
    return show_progress && engine->render.frame_job_units > before
        && browser_engine_render_placeholder_frame(engine, NULL);
}

bool browser_engine_completion_frame_pending(const BrowserEngine *engine)
{
    return browser_engine_layout_completion_running(engine)
        && engine->completion_frame_pending;
}

bool browser_engine_scroll_to_edge(BrowserEngine *engine, bool bottom)
{
    if (!browser_engine_input_ready(engine)) return false;
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    /* An explicit End command means the document's end, not merely the
       last readable screen the new Basic presentation has built so far. */
    if (bottom && engine->navigation.page.basic_presentation
        && engine->navigation.page.layout_provisional
        && (!browser_engine_complete_layout(engine, NULL, 0u)
            || engine->navigation.page.layout_provisional)) return false;
    return browser_engine_finish_input(
        engine, bottom
            ? controller_scroll_to_bottom(
                  &engine->controller,
                  engine->config.device.framebuffer_height)
            : controller_scroll_to_top(
                  &engine->controller,
                  engine->config.device.framebuffer_height));
}

/* What a scroll press can change that the next frame shows. */
typedef struct {
    int scroll_y;
    uint32_t scroll_generation;
    size_t relayouts, render_relayouts, render_focus_paint;
    uint64_t render_shell;
    bool loaded, provisional, tile_hold;
} BrowserScrollMark;

static void browser_engine_scroll_mark(const BrowserEngine *engine,
                                       BrowserScrollMark *mark)
{
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    mark->scroll_y = entry != NULL ? entry->scroll_y : -1;
    mark->scroll_generation = engine->navigation.page.layout.scroll_generation;
    mark->relayouts = engine->navigation.incremental_relayouts;
    mark->render_relayouts = engine->render_relayout_generation;
    mark->render_focus_paint = engine->render_focus_paint_generation;
    mark->render_shell = engine->render_shell_serial;
    mark->loaded = engine->navigation.page.loaded;
    mark->provisional = engine->navigation.page.layout_provisional;
    mark->tile_hold = engine->initial_tile_hold;
}

bool browser_engine_scroll(BrowserEngine *engine,
                           BrowserScrollRequest request, int amount,
                           bool *changed)
{
    if (changed != NULL) *changed = false;
    if (engine == NULL) return false;
    BrowserScrollMark before, after;
    browser_engine_scroll_mark(engine, &before);
    bool succeeded;
    switch (request) {
        case BROWSER_SCROLL_BY:
            succeeded = browser_engine_scroll_by(engine, amount); break;
        case BROWSER_SCROLL_PAGE:
            succeeded = browser_engine_scroll_page(engine, amount); break;
        case BROWSER_SCROLL_EDGE:
            succeeded = browser_engine_scroll_to_edge(engine, amount != 0);
            break;
        default:
            return false;
    }
    if (!succeeded || changed == NULL) return succeeded;
    browser_engine_scroll_mark(engine, &after);
    *changed = after.scroll_y != before.scroll_y
        || after.scroll_generation != before.scroll_generation
        || after.relayouts != before.relayouts
        || after.render_relayouts != before.render_relayouts
        || after.render_focus_paint != before.render_focus_paint
        || after.render_shell != before.render_shell
        || after.loaded != before.loaded || !after.loaded
        || after.provisional != before.provisional
        || after.tile_hold != before.tile_hold;
    return true;
}

/* Find in page and its highlights, plus the text anchors that keep a
   reading position across a view switch. */

static void browser_engine_find_copy_snapshot(
    const BrowserEngine *engine, BrowserFindSnapshot *snapshot)
{
    if (snapshot == NULL) return;
    memset(snapshot, 0, sizeof(*snapshot));
    if (engine == NULL || engine->find.query[0] == '\0') return;
    snprintf(snapshot->query, sizeof(snapshot->query), "%s",
             engine->find.query);
    snapshot->match_count = engine->find.match_count;
    snapshot->selected = engine->find.selected;
    /* Matches of a provisional layout are those laid out so far ("+"):
       the count refreshes when idle work completes it. */
    snapshot->truncated = engine->find.truncated
        || engine->navigation.page.layout_provisional;
    snapshot->wrapped = engine->find.wrapped;
}

void browser_engine_find_clear(BrowserEngine *engine)
{
    if (engine == NULL) return;
    page_find_clear(&engine->find);
    engine->find_page = 0;
    engine->find_layout_generation = 0;
}

/* Rebuilds the index and selects the first match at or below the selected
   one's top, or the selected one itself when it kept its index and top (a
   line holding two matches, laid out further). */
static bool browser_engine_find_rebuild(BrowserEngine *engine,
                                        int nearest_y)
{
    char query[PAGE_FIND_QUERY_LIMIT + 1u];
    snprintf(query, sizeof(query), "%s", engine->find.query);
    size_t kept = engine->find.match_count != 0 ? engine->find.selected
                                                : SIZE_MAX;
    if (!page_find_build(
            &engine->find, ENGINE_MEMORY(engine),
            &engine->navigation.page.layout, query)) return false;
    engine->find_page = engine->navigation.page.instance_id;
    engine->find_layout_generation = engine->navigation.incremental_relayouts;
    if (engine->find.match_count != 0)
        (void) page_find_select_nearest(&engine->find, nearest_y);
    if (kept < engine->find.match_count
        && engine->find.matches[kept].top == nearest_y)
        engine->find.selected = kept;
    return true;
}

static bool browser_engine_find_refresh(BrowserEngine *engine)
{
    if (engine == NULL || engine->find.query[0] == '\0') return false;
    if (!browser_engine_input_ready(engine)
        || !navigation_page_current(&engine->navigation, engine->find_page)) {
        browser_engine_find_clear(engine);
        return false;
    }
    if (engine->find_layout_generation
            == engine->navigation.incremental_relayouts) return true;
    /* Matches span the whole page: never refresh them from a bounded
       focus layout. */
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    if (engine->find_layout_generation
            == engine->navigation.incremental_relayouts) return true;
    const PageFindMatch *selected = page_find_selected(&engine->find);
    int nearest_y = selected == NULL ? 0 : selected->top;
    if (page_find_refresh_geometry(
            &engine->find, &engine->navigation.page.layout)) {
        engine->find_layout_generation =
            engine->navigation.incremental_relayouts;
        return true;
    }
    if (!browser_engine_find_rebuild(engine, nearest_y)) {
        browser_engine_find_clear(engine);
        return false;
    }
    return true;
}

static bool browser_engine_find_jump(BrowserEngine *engine)
{
    const PageFindMatch *match = page_find_selected(&engine->find);
    if (match == NULL) return false;
    LayoutDocument *layout = &engine->navigation.page.layout;
    int top = match->top;
    PageFindRect rect;
    if (layout->scroll_container_count && page_find_match_rects(
            &engine->find, layout, engine->find.selected, &rect, 1)) {
        layout_scroll_command_reveal(layout, rect.command_index,
                                     rect.x, rect.y, rect.width, rect.height);
        LayoutScrollPlacement at;
        if (layout_command_scroll_placement(layout, rect.command_index, &at))
            top = rect.y + at.dy;
    }
    if (match->fixed) return true;
    int context = engine->navigation.viewport.css_height / 3;
    int target = top > context ? top - context : 0;
    browser_engine_cancel_idle_work(engine);
    return navigation_set_scroll(&engine->navigation, target);
}

/* Adopts the complete layout of a provisional page now, for a caller that
   reads all of it, or with `through` one laid out only as far as the first
   of those nodes (navigation_layout_through). The render shell keeps tiles
   outside the damage. A bounded focus layout's completion waits for
   pending author mutations (navigation_complete_layout_step): they are
   published first, by the relayout their next runtime turn would run. */
static bool browser_engine_complete_layout(
    BrowserEngine *engine, const lxb_dom_node_t *const *through,
    size_t through_count)
{
    /* Not gated by the idle retry backoff: this caller needs it now. */
    if (!engine->navigation.page.loaded
        || !engine->navigation.page.layout_provisional)
        return true;
    size_t before = engine->navigation.incremental_relayouts;
    ScriptRuntime *runtime = engine->navigation.page.runtime;
    bool relaid = true;
    if (navigation_bounded_focus_region_end(&engine->navigation) != 0
        && runtime != NULL && script_runtime_has_pending_mutations(runtime)) {
        (void) script_runtime_consume_relayout(runtime);
        relaid = navigation_relayout(&engine->navigation);
    }
    if (relaid && engine->navigation.page.loaded
        && engine->navigation.page.layout_provisional)
        (void) (through_count != 0
            ? navigation_layout_through(&engine->navigation, through,
                                        through_count)
            : navigation_complete_layout_sync(&engine->navigation));
    if (engine->navigation.incremental_relayouts == before) return relaid;
    (void) controller_rebind_focus(&engine->controller);
    return browser_engine_apply_layout_damage(engine) && relaid;
}

/* Whether `match` is where the complete layout puts it, and so is the
   screen around it: in a provisional layout, drawn by commands recorded
   before the cut, with that screen above the cut and above any container
   the cut may have moved (navigation_exact_box's test). */
static bool browser_engine_find_match_exact(const BrowserEngine *engine,
                                            const PageFindMatch *match)
{
    const LayoutDocument *layout = &engine->navigation.page.layout;
    if (layout->content_limit_y == 0) return true;
    int64_t screen_end = (int64_t) (match->top > 0 ? match->top : 0)
        + engine->navigation.viewport.css_height;
    return match->end.command_index < layout->preview_cut_command_count
        && screen_end <= layout->content_limit_y
        && (!layout->preview_moved || screen_end <= layout->preview_moved_top);
}

/* The match the complete layout's index would select next, when the
   provisional index proves it: its matches before the cut are the
   complete index's first ones, in order. From the start (`direction` 0)
   that is the first at or below `document_y`, every one before it known to
   lie above; otherwise the selected match's neighbour. Wrapping needs the
   whole index. */
static bool browser_engine_find_proven(BrowserEngine *engine, int direction,
                                       int document_y)
{
    const PageFindIndex *find = &engine->find;
    if (!engine->navigation.page.layout_provisional) return true;
    if (direction != 0) {
        size_t next = direction > 0 ? find->selected + 1u
                                    : find->selected - 1u;
        return find->selected < find->match_count
            && (direction > 0 || find->selected != 0)
            && next < find->match_count
            && browser_engine_find_match_exact(engine, &find->matches[next]);
    }
    for (size_t i = 0; i < find->match_count; i++) {
        if (!browser_engine_find_match_exact(engine, &find->matches[i]))
            return false;
        if (find->matches[i].top >= document_y) return true;
    }
    return false;
}

/* The first text nodes after the cut where the query ends, reading the
   text in document order outside style and script as one run (a match may
   span inline elements): how far Find lays a provisional page out (as far
   as the first of them with a box, so text that is not displayed does not
   carry the layout to the end). A guide only: the index decides, and none
   seen completes the layout. Returns how many it stored. */
static size_t browser_engine_find_text_after_cut(
    BrowserEngine *engine, const lxb_dom_node_t *found[LAYOUT_THROUGH_TARGETS])
{
    const LayoutDocument *layout = &engine->navigation.page.layout;
    size_t cut = layout->preview_cut_box_count < layout->node_box_count
        ? layout->preview_cut_box_count : layout->node_box_count;
    lxb_dom_node_t *node = cut == 0 ? NULL : layout->node_boxes[cut - 1].node;
    bool skip = true;
    PageFindTextScan scan = {0};
    size_t count = 0;
    for (size_t visited = 0; node != NULL && visited < 65536u
                             && count < LAYOUT_THROUGH_TARGETS; visited++) {
        if (!skip && node->first_child != NULL) {
            node = node->first_child;
        } else {
            while (node != NULL && node->next == NULL) node = node->parent;
            if (node == NULL) break;
            node = node->next;
        }
        skip = node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && (node->local_name == LXB_TAG_STYLE
                || node->local_name == LXB_TAG_SCRIPT
                || node->local_name == LXB_TAG_TEMPLATE);
        if (node->type != LXB_DOM_NODE_TYPE_TEXT) continue;
        size_t length = 0;
        const char *text = document_text_data(node, &length);
        if (page_find_text_scan(engine->find.query, &scan, text, length))
            found[count++] = node;
    }
    return count;
}

/* Lays a provisional page out until the index proves the match Find moves
   to (browser_engine_find_proven): through the next text holding the
   query a few times, then completely. A completion refused for memory
   leaves the index of what is laid out, as before. */
static bool browser_engine_find_reach(BrowserEngine *engine, int direction,
                                      int document_y)
{
    for (unsigned round = 0;
         !browser_engine_find_proven(engine, direction, document_y);
         round++) {
        if (round == 4u) return true;
        const lxb_dom_node_t *through[LAYOUT_THROUGH_TARGETS] = {0};
        size_t through_count = direction >= 0 && round < 3u
            ? browser_engine_find_text_after_cut(engine, through) : 0;
        const PageFindMatch *selected = page_find_selected(&engine->find);
        int nearest_y = selected == NULL ? document_y : selected->top;
        if (!browser_engine_complete_layout(engine, through, through_count)
            || !browser_engine_find_rebuild(engine, nearest_y)) return false;
        if (direction == 0 && engine->find.match_count != 0)
            (void) page_find_select_nearest(&engine->find, document_y);
    }
    return true;
}

bool browser_engine_find_begin(BrowserEngine *engine, const char *query,
                               BrowserFindSnapshot *snapshot)
{
    if (snapshot != NULL) memset(snapshot, 0, sizeof(*snapshot));
    if (!browser_engine_input_ready(engine) || query == NULL) return false;
    /* Find matches every text run, including those below a placeholder:
       never answered from a bounded focus layout, which is settled first
       (refused when it cannot be). A scriptless provisional layout is laid
       out as far as the match it selects (browser_engine_find_reach). */
    if (!browser_engine_settle_bounded_layout(engine)
        || (engine->navigation.page.runtime != NULL
            && !browser_engine_complete_layout(engine, NULL, 0))) return false;
    browser_engine_find_clear(engine);
    if (!page_find_build(
            &engine->find, ENGINE_MEMORY(engine),
            &engine->navigation.page.layout, query)) return false;
    engine->find_page = engine->navigation.page.instance_id;
    engine->find_layout_generation = engine->navigation.incremental_relayouts;
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    int scroll_y = entry == NULL ? 0 : entry->scroll_y;
    if (engine->find.match_count != 0)
        (void) page_find_select_nearest(&engine->find, scroll_y);
    if (!browser_engine_find_reach(engine, 0, scroll_y)) return false;
    if (engine->find.match_count != 0)
        (void) browser_engine_find_jump(engine);
    browser_engine_find_copy_snapshot(engine, snapshot);
    browser_engine_clear_error(engine);
    return true;
}

bool browser_engine_find_move(BrowserEngine *engine, int direction,
                              BrowserFindSnapshot *snapshot)
{
    if (snapshot != NULL) memset(snapshot, 0, sizeof(*snapshot));
    if (!browser_engine_find_refresh(engine) || direction == 0
        || !browser_engine_find_reach(engine, direction, 0)
        || !page_find_move(&engine->find, direction)) return false;
    (void) browser_engine_find_jump(engine);
    browser_engine_find_copy_snapshot(engine, snapshot);
    browser_engine_clear_error(engine);
    return true;
}

bool browser_engine_find_snapshot(BrowserEngine *engine,
                                  BrowserFindSnapshot *snapshot)
{
    if (snapshot == NULL) return false;
    memset(snapshot, 0, sizeof(*snapshot));
    if (!browser_engine_find_refresh(engine)) return false;
    browser_engine_find_copy_snapshot(engine, snapshot);
    return true;
}

bool browser_engine_capture_text_anchor(
    const BrowserEngine *engine,
    char anchor[BROWSER_TEXT_ANCHOR_LIMIT + 1u], int *document_y)
{
    if (anchor != NULL) anchor[0] = '\0';
    if (!browser_engine_input_ready(engine) || anchor == NULL) return false;
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    int scroll_y = entry == NULL ? 0 : entry->scroll_y;
    int64_t bottom = (int64_t) scroll_y
        + engine->navigation.viewport.css_height;
    const LayoutDocument *layout = &engine->navigation.page.layout;
    /* A bounded focus layout is const here: answer only from its region,
       where its commands are the complete layout's own and come first. */
    int region_end = navigation_bounded_focus_region_end(&engine->navigation);
    for (size_t at = 0; at < layout->count; at++) {
        const DrawCommand *command = &layout->commands[at];
        if (region_end != 0 && command->y >= region_end) return false;
        if (command->type != DRAW_TEXT || command->text == NULL
            || command->text_length < 4u
            || draw_command_is_text_shadow(command)
            || draw_command_text_find_excluded(command)
            || (layout->command_flags != NULL
                && (layout->command_flags[at] & LAYOUT_COMMAND_UNTILED) != 0)
            || command->y >= bottom
            || (int64_t) command->y + command->height <= scroll_y) continue;
        size_t length = command->text_length;
        if (length > BROWSER_TEXT_ANCHOR_LIMIT)
            length = BROWSER_TEXT_ANCHOR_LIMIT;
        while (length != 0 && length < command->text_length
               && (((unsigned char) command->text[length] & 0xc0u)
                       == 0x80u)) length--;
        memcpy(anchor, command->text, length);
        anchor[length] = '\0';
        if (document_y != NULL) *document_y = command->y;
        return length >= 4u;
    }
    return false;
}

bool browser_engine_match_text_anchor(
    BrowserEngine *engine, const char *anchor, int nearest_y,
    bool unique_distant, int *matched_y)
{
    if (!browser_engine_input_ready(engine) || anchor == NULL
        || anchor[0] == '\0'
        || !browser_engine_settle_bounded_layout(engine)) return false;
    PageFindIndex temporary = {0};
    bool restored = page_find_build(
        &temporary, ENGINE_MEMORY(engine), &engine->navigation.page.layout,
        anchor);
    const PageFindMatch *closest = NULL;
    const PageFindMatch *only = NULL;
    size_t eligible = 0;
    /* If the visible phrase disappeared (for example into a folded menu),
       an unrelated repeat in the footer is not a useful reading position.
       Allow more movement deeper in differently reflowed documents. */
    int64_t nearest_distance = 4 * (int64_t) engine->navigation.viewport.css_height;
    if (nearest_y > nearest_distance) nearest_distance = nearest_y;
    const LayoutDocument *layout = &engine->navigation.page.layout;
    for (size_t i = 0; restored && i < temporary.match_count; i++) {
        const PageFindMatch *match = &temporary.matches[i];
        if (match->fixed || (layout->command_flags != NULL
                && (layout->command_flags[match->start.command_index]
                        & LAYOUT_COMMAND_STICKY) != 0)) continue;
        only = match;
        eligible++;
        int64_t delta = (int64_t) match->top - nearest_y;
        int64_t distance = delta < 0 ? -delta : delta;
        if (distance < nearest_distance) {
            closest = match;
            nearest_distance = distance;
            if (distance == 0 && !unique_distant) break;
        }
    }
    /* Find-next deliberately wraps and biases downward. A mode switch
       needs the closest body text, not a later repeat or a floating bar. */
    if (closest == NULL && unique_distant && eligible == 1u
        && temporary.match_count == 1u && strlen(anchor) >= 24u) closest = only;
    restored = closest != NULL;
    if (restored) *matched_y = closest->top;
    page_find_clear(&temporary);
    return restored;
}

/* Samples two different portions of the visible content. The first paint
   command may belong to a header, a late-stacked card, or a label omitted
   by Basic. Do not use repeated decoration as a distant scroll target. */
void browser_engine_basic_text_anchors(
    const BrowserEngine *engine, int scroll_y, BrowserBasicTextAnchor out[2])
{
    const NavigationSession *nav = &engine->navigation;
    const LayoutDocument *layout = &nav->page.layout;
    int height = nav->viewport.css_height;
    int64_t bottom = (int64_t) scroll_y + height;
    int64_t split = (int64_t) scroll_y + height / 2;
    for (size_t i = 0, best[2] = {0}; i < layout->count; i++) {
        const DrawCommand *draw = &layout->commands[i];
        if (draw->y < scroll_y || draw->y >= bottom
            || draw->type != DRAW_TEXT || draw->text == NULL
            || draw->text_length < 8u
            || draw_command_is_text_shadow(draw)
            || draw_command_text_find_excluded(draw)
            || (layout->command_flags != NULL
                && (layout->command_flags[i] & LAYOUT_COMMAND_UNTILED) != 0))
            continue;
        size_t slot = draw->y < split ? 0u : 1u;
        size_t length = draw->text_length;
        if (length > BROWSER_TEXT_ANCHOR_LIMIT)
            length = BROWSER_TEXT_ANCHOR_LIMIT;
        while (length != 0 && length < draw->text_length
               && ((unsigned char) draw->text[length] & 0xc0u) == 0x80u) length--;
        if (length <= best[slot]) continue;
        memcpy(out[slot].text, draw->text, length);
        out[slot].text[length] = '\0';
        out[slot].y = draw->y;
        best[slot] = length;
    }
}

bool browser_engine_restore_text_anchor(
    BrowserEngine *engine, const char *anchor, int nearest_y)
{
    int matched_y;
    return browser_engine_match_text_anchor(
               engine, anchor, nearest_y, false, &matched_y)
        && navigation_set_scroll(&engine->navigation, matched_y);
}

void browser_engine_paint_find_highlights(BrowserEngine *engine,
                                                 int scroll_y)
{
    if (!browser_engine_find_refresh(engine)
        || engine->find.match_count == 0) return;
    const LayoutDocument *layout = &engine->navigation.page.layout;
    const ViewportContext *viewport = &engine->navigation.viewport;
    int viewport_width = engine->config.device.framebuffer_width;
    int viewport_height = engine->config.device.framebuffer_height;
    int visible_top = scroll_y;
    int visible_bottom = scroll_y + viewport->css_height;
    for (size_t match_index = 0;
         match_index < engine->find.match_count; match_index++) {
        const PageFindMatch *match = &engine->find.matches[match_index];
        if (!match->fixed && !layout->scroll_container_count
            && (match->bottom < visible_top || match->top > visible_bottom))
            continue;
        PageFindRect rects[PAGE_FIND_RECT_LIMIT];
        size_t count = page_find_match_rects(
            &engine->find, layout, match_index,
            rects, PAGE_FIND_RECT_LIMIT);
        for (size_t i = 0; i < count; i++) {
            LayoutScrollPlacement at;
            if (layout->scroll_container_count &&
                layout_command_scroll_placement(layout, rects[i].command_index, &at)) {
                int x = rects[i].x + at.dx, y = rects[i].y + at.dy;
                int right = x + rects[i].width, bottom = y + rects[i].height;
                if (x < at.clip_left) x = at.clip_left;
                if (y < at.clip_top) y = at.clip_top;
                if (right > at.clip_right) right = at.clip_right;
                if (bottom > at.clip_bottom) bottom = at.clip_bottom;
                if (right <= x || bottom <= y) continue;
                rects[i].x = x;
                rects[i].y = y;
                rects[i].width = right - x;
                rects[i].height = bottom - y;
            }
            int css_y = rects[i].fixed ? rects[i].y
                                      : rects[i].y - scroll_y;
            int left = viewport_css_to_device(viewport, rects[i].x);
            int top = viewport_css_to_device(viewport, css_y);
            int right = viewport_css_to_device(
                viewport, rects[i].x + rects[i].width);
            int bottom = viewport_css_to_device(
                viewport, css_y + rects[i].height);
            render_paint_find_highlight(
                engine->render.frame, engine->render.frame_pixels,
                viewport_width, viewport_height,
                left, top, right - left, bottom - top,
                match_index == engine->find.selected);
#ifdef TILEFINCH_LIBRARY_DISPLAY
            tf_damage_mark(engine->render.damage, left, top, right, bottom);
#endif
        }
    }
}

bool browser_engine_text_value(const BrowserEngine *engine, char *output,
                               size_t capacity, size_t *length)
{
    return browser_engine_input_ready(engine)
        && controller_text_value(
               &engine->controller, output, capacity, length);
}

bool browser_engine_text_input_info(
    const BrowserEngine *engine, ControllerTextInputInfo *info)
{
    return browser_engine_input_ready(engine)
        && controller_text_input_info(&engine->controller, info);
}

bool browser_engine_keyboard_done_submits(const BrowserEngine *engine)
{
    return browser_engine_input_ready(engine)
        && controller_keyboard_done_submits(&engine->controller);
}

/* Editing a field takes control of the page: a pending refresh would
   discard what was typed. */
static bool browser_engine_begin_edit(BrowserEngine *engine)
{
    if (!browser_engine_input_ready(engine)) return false;
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    (void) navigation_cancel_refresh(&engine->navigation);
    return true;
}

static bool browser_engine_finish_edit(BrowserEngine *engine, bool edited)
{
    if (edited) provider_search_edited(engine);
    return browser_engine_finish_input(engine, edited);
}

bool browser_engine_replace_text(BrowserEngine *engine, const char *utf8,
                                 size_t length)
{
    if (utf8 == NULL || !browser_engine_begin_edit(engine)) return false;
    provider_note_text_edit(engine);
    return browser_engine_finish_edit(
        engine, controller_replace_text(&engine->controller, utf8, length));
}

bool browser_engine_insert_text(BrowserEngine *engine, const char *utf8,
                                size_t length)
{
    if (utf8 == NULL || !browser_engine_begin_edit(engine)) return false;
    provider_note_text_edit(engine);
    return browser_engine_finish_edit(
        engine, controller_insert_text(&engine->controller, utf8, length));
}

bool browser_engine_backspace(BrowserEngine *engine)
{
    return browser_engine_begin_edit(engine)
        && browser_engine_finish_edit(
               engine, controller_backspace(&engine->controller));
}

#ifdef TILEFINCH_HOST_VIEWS
bool browser_engine_insert_composed(BrowserEngine *engine, const char *utf8,
                                    size_t length)
{
    if (utf8 == NULL || !browser_engine_begin_edit(engine)) return false;
    provider_note_text_edit(engine);
    return browser_engine_finish_edit(
        engine, controller_insert_composed(&engine->controller, utf8, length));
}

bool browser_engine_delete_forward(BrowserEngine *engine)
{
    return browser_engine_begin_edit(engine)
        && browser_engine_finish_edit(
               engine, controller_delete_forward(&engine->controller));
}

bool browser_engine_select_text(BrowserEngine *engine, size_t anchor,
                                size_t caret)
{
    return browser_engine_input_ready(engine)
        && browser_engine_finish_input(
               engine, controller_select_text(&engine->controller, anchor, caret));
}

bool browser_engine_move_caret(BrowserEngine *engine, ControllerCaretMove move,
                               bool extend)
{
    return browser_engine_input_ready(engine)
        && browser_engine_finish_input(
               engine, controller_move_caret(&engine->controller, move, extend));
}

bool browser_engine_selected_text(BrowserEngine *engine, char *output,
                                  size_t capacity)
{
    return browser_engine_input_ready(engine)
        && browser_engine_finish_input(
               engine, controller_selected_text(&engine->controller, output,
                                                capacity));
}
#endif

bool browser_engine_activate(BrowserEngine *engine,
                             ControllerAction *action)
{
    if (!browser_engine_input_ready(engine) || action == NULL) return false;
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    size_t activations_before = engine->controller.activations;
    TF_PROBE_SNAPSHOT(uint64_t, activation_begin,
                      tilefinch_platform_monotonic_time_us());
    bool activated = controller_activate(&engine->controller, action);
    /* A layout generation can retire the last focus region immediately
       before activation. If failure occurred before the controller counted
       an activation, no page event or default action ran. Resolve the exact
       authored autofocus target and retry once so a single user press is not
       split into repair-then-activate. Script/handler failures occur after
       the activation count changes and are never replayed. */
    if (!activated
        && engine->controller.activations == activations_before
        && browser_engine_apply_autofocus(engine)) {
        engine->autofocus_pending = false;
        activated = controller_activate(&engine->controller, action);
    }
    /* A delivered user action supersedes the deferred initial autofocus.
       Otherwise the next idle turn can return to the search field while a
       provider edit is still being confirmed, moving both focus and scroll. */
    if (activated) engine->autofocus_pending = false;
    provider_note_activation(engine, action);
    bool provider_finished = false;
    if (provider_activate(engine, action, activated,
                                        &provider_finished))
        return provider_finished;
    if (activated && action->type == CONTROLLER_ACTION_NAVIGATE
        && action->prefer_native_media) {
        const char *entry = provider_play_entry(
            engine, controller_focused_node(&engine->controller));
        if (entry != NULL)
            (void) provider_playback_url(
                entry, action->url, sizeof(action->url));
    }
    if (activated && action->type == CONTROLLER_ACTION_NAVIGATE
        && navigation_url_is_same_document(
               &engine->navigation, action->url)
        && !(action->prefer_native_media && provider_media_supported(action->url))) {
        /* Except for explicit native Play, fragment activation is a local
           HTML default action. Resolve it
           before returning to chrome so the PSP never associates Wi-Fi,
           leaves Reader, or paints a network loading surface for work that
           must not issue request bytes. */
        activated = browser_engine_commit_same_document_action(
            engine, action->url);
        if (activated) {
            action->type = CONTROLLER_ACTION_CONTROL;
            action->url[0] = '\0';
        }
        return activated;
    }
    TF_PROBE_SNAPSHOT(uint64_t, activation_dispatched,
                      tilefinch_platform_monotonic_time_us());
    bool finished = browser_engine_finish_input(engine, activated);
    TF_PROBE(browser_engine_activation_phases(
        activation_begin, activation_dispatched));
    return finished;
}

static bool browser_engine_adopt_script_focus_of(
    BrowserEngine *engine, bool text_only)
{
    if (!browser_engine_input_ready(engine)
        || !browser_engine_settle_bounded_layout(engine)) return false;
    const LayoutDocument *layout = &engine->navigation.page.layout;
    static const lxb_char_t focus_attribute[] = "data-tilefinch-focus";
    for (size_t i = 0; i < layout->control_count; i++) {
        const ControlRegion *control = &layout->controls[i];
        lxb_dom_node_t *node = control->node;
        if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
            || !lxb_dom_element_has_attribute(
                   lxb_dom_interface_element(node), focus_attribute,
                   sizeof(focus_attribute) - 1)) continue;
        if (text_only && control->type != CONTROL_INPUT
            && control->type != CONTROL_TEXTAREA
            && control->type != CONTROL_EDITABLE) return false;
        return controller_focus_node(&engine->controller, node);
    }
    return false;
}

bool browser_engine_adopt_script_focus(BrowserEngine *engine)
{
    return browser_engine_adopt_script_focus_of(engine, false);
}

bool browser_engine_adopt_script_text_focus(BrowserEngine *engine)
{
    return browser_engine_adopt_script_focus_of(engine, true);
}

bool browser_engine_restore_autofocus(BrowserEngine *engine)
{
    if (!browser_engine_input_ready(engine)) return false;
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    engine->autofocus_pending = false;
    return browser_engine_finish_input(
        engine, browser_engine_apply_autofocus(engine));
}


bool browser_engine_focused_provider_media_url(
    const BrowserEngine *engine, char *url, size_t capacity)
{
    if (url != NULL && capacity != 0) url[0] = '\0';
    if (engine == NULL || url == NULL || capacity == 0
        || !browser_engine_input_ready(engine)
        || engine->navigation.page.network_document
        || browser_engine_captive_portal_active(engine)) {
        return false;
    }
    const LinkRegion *link = NULL;
    if (!controller_focused_link_region(&engine->controller, &link)) {
        return false;
    }
    lxb_dom_node_t *node = link->node;
    static const lxb_char_t provider_media_attribute[] =
        "data-tilefinch-provider-media";
    if (browser_engine_attribute_owner(
            node, provider_media_attribute,
            sizeof(provider_media_attribute) - 1u) == NULL) {
        return false;
    }
    const char *entry = provider_play_entry(engine, node);
    if (entry != NULL)
        return provider_playback_url(entry, url, capacity);
    const char *current_url =
        navigation_active_document_url(&engine->navigation);
    if (current_url != NULL
        && fetch_resolve_url(current_url, link->url, url, capacity)) {
        return true;
    }
    if (link->url_length >= capacity) return false;
    memcpy(url, link->url, link->url_length);
    url[link->url_length] = '\0';
    return true;
}

static lxb_dom_node_t *browser_engine_provider_media_thumbnail(
    const BrowserEngine *engine)
{
    if (engine == NULL || !browser_engine_input_ready(engine)
        || engine->navigation.page.network_document
        || browser_engine_captive_portal_active(engine)) return NULL;
    const LinkRegion *link = NULL;
    if (!controller_focused_link_region(&engine->controller, &link)) {
        return NULL;
    }
    static const lxb_char_t provider_media_attribute[] =
        "data-tilefinch-provider-media";
    lxb_dom_node_t *root = browser_engine_attribute_owner(
        link->node, provider_media_attribute,
        sizeof(provider_media_attribute) - 1u);
    if (root == NULL) return NULL;

    /* Provider cards are deliberately shallow, but keep the search generic
       and bounded so malformed markup cannot turn a focus sample into a
       document traversal. */
    lxb_dom_node_t *node = root->first_child;
    for (unsigned inspected = 0; node != NULL && inspected < 64u;
         inspected++) {
        size_t name_length = 0;
        const char *name = document_element_name(node, &name_length);
        if (name != NULL && name_length == 3u
            && strncasecmp(name, "img", 3u) == 0) {
            return node;
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        if (node == root) break;
        node = node->next;
    }
    return NULL;
}

bool browser_engine_prepare_focused_provider_media_thumbnail(
    BrowserEngine *engine)
{
    lxb_dom_node_t *thumbnail =
        browser_engine_provider_media_thumbnail(engine);
    if (thumbnail == NULL) return true;
    NavigationPage *page = &engine->navigation.page;
    const ImageResource *image = images_find_node(&page->images, thumbnail);
    if (image != NULL && image->pixels != NULL) {
        return true;
    }
    if (navigation_prioritize_deferred_image(
            &engine->navigation, thumbnail)) return false;
    /* The target was omitted or exhausted its bounded retry. Do not block
       video resolution forever for pixels the image pipeline has already
       classified as terminal. */
    return true;
}

#ifdef TILEFINCH_LOCAL_PAYLOADS
ScriptLocalPayload *browser_engine_take_local(BrowserEngine *engine, bool audio)
{
    return browser_engine_input_ready(engine)
        ? script_runtime_take_local(engine->navigation.page.runtime, audio) : NULL;
}

bool browser_engine_file_connected(BrowserEngine *engine, long handle)
{
    return browser_engine_input_ready(engine) && handle &&
        controller_is_file_input(script_runtime_node_handle_resolve_connected(
            engine->navigation.page.runtime, handle));
}
#endif

long browser_engine_file_target(const BrowserEngine *engine)
{
    return browser_engine_input_ready(engine) ? controller_file_target(&engine->controller) : 0;
}

bool browser_engine_selected_file(BrowserEngine *engine, long handle,
    const char *name, const char *mime, const void *data, size_t length)
{
#ifdef TILEFINCH_LOCAL_PAYLOADS
    if (!browser_engine_file_connected(engine, handle)) return false;
#else
    if (!handle || browser_engine_file_target(engine) != handle) return false;
#endif
    NavigationPage *page = &engine->navigation.page;
    if (!script_runtime_node_handle_resolve_connected(page->runtime, handle)) return false;
    bool sent = script_runtime_selected_file(page->runtime, handle, name, mime, data,
                                             length, &page->script_result);
    return browser_engine_finish_input(engine, sent);
}

bool browser_engine_consume_media_request(
    BrowserEngine *engine, ScriptMediaRequest *request)
{
    if (!browser_engine_input_ready(engine) || request == NULL
        || engine->navigation.page.runtime == NULL
        || !script_runtime_consume_media_request(
               engine->navigation.page.runtime, request)) return false;
    /* Native page media owns the scarce PSP audio hardware. Keep decoded
       game sounds resident but suspend their channel across the top-level
       page and all live child frames until explicitly resumed. */
    navigation_suspend_game_audio(&engine->navigation);
    bool allowed = request->source[0] != '\0'
        && tilefinch_csp_allows_request(
            &engine->navigation.page.document.content_security_policy,
            TILEFINCH_DESTINATION_MEDIA, request->source);
    if (!allowed) {
        (void) navigation_update_media_state(
            &engine->navigation, request->node_handle,
            SCRIPT_MEDIA_STATE_ERROR, 0, 0);
        request->source[0] = '\0';
    }
    return true;
}

bool browser_engine_update_media_state(
    BrowserEngine *engine, int64_t node_handle, ScriptMediaState state,
    double current_time, double duration)
{
    return browser_engine_input_ready(engine) && node_handle != 0
        && navigation_update_media_state(
               &engine->navigation, node_handle, state,
               current_time, duration);
}

bool browser_engine_advance_runtime(BrowserEngine *engine,
                                    unsigned elapsed_ms,
                                    size_t maximum_callbacks,
                                    bool *visible_layout_changed)
{
    if (visible_layout_changed != NULL) *visible_layout_changed = false;
    if (!browser_engine_input_ready(engine)
        || maximum_callbacks == 0) return false;
    size_t before = engine->navigation.incremental_relayouts;
    if (engine->controller.pointer_state_ms != 0
        && browser_engine_settle_bounded_layout(engine))
        (void) controller_advance_pointer(&engine->controller, elapsed_ms);
    bool advanced = navigation_advance_runtime(
        &engine->navigation, elapsed_ms, maximum_callbacks);
    if (advanced && !engine->navigation.defer_script_navigation) {
        /* Synchronous embedders must service submissions produced by timers
           and promise jobs too, not just forms queued during initial load.
           Follow at most one here; another committed form waits for the next
           owner turn. Deferred frontends retain ownership of their action. */
        ControllerAction action;
        if (browser_engine_collect_script_form_submission(engine, &action))
            advanced = browser_engine_execute_action(
                engine, &action, engine->config.maximum_document_bytes,
                engine->config.navigation_timeout_ms);
    }
    if (!engine->navigation.page.loaded) {
        /* Timer/microtask dispatch shares the same mutation→relayout boundary
           as direct input. A failed replacement retires the page; never leave
           the old render/controller shell externally observable. */
        return browser_engine_report_retired_update(engine, "runtime-publication");
    }
    bool changed = engine->navigation.incremental_relayouts != before;
    if (changed && engine->render_ready
        && !browser_engine_apply_layout_damage(engine)) return false;
    bool focus_moved = browser_engine_follow_page_focus(engine);
    bool visible_changed = focus_moved
        || (changed && engine->navigation.relayout_damage_valid);
    if (visible_layout_changed != NULL) {
        *visible_layout_changed = visible_changed;
    }
    if (changed && !visible_changed) {
        engine->unchanged_runtime_frames_suppressed++;
    }
    if (advanced) browser_engine_clear_error(engine);
    return advanced;
}

bool browser_engine_pointer_state_due(const BrowserEngine *engine)
{
    return engine->controller.pointer_state_ms != 0;
}

bool browser_engine_page_gamepad_available(const BrowserEngine *engine)
{
    return browser_engine_input_ready(engine)
        && engine->navigation.page.loaded
        && engine->navigation.page.runtime != NULL;
}

bool browser_engine_set_gamepad_state(
    BrowserEngine *engine, const TilefinchGamepadState *state)
{
    /* A pending transactional navigation makes ordinary page input not-ready,
       but its incumbent runtime is still live and may be restored on failure.
       Deliver the disconnect to that realm instead of leaving a connected
       Gamepad object behind after browser input authority has returned. */
    return engine != NULL && engine->state == BROWSER_ENGINE_ACTIVE
        && navigation_set_gamepad_state(&engine->navigation, state);
}

bool browser_engine_set_page_visibility(BrowserEngine *engine, bool visible)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready || !engine->navigation.page.loaded)
        return false;
    if (!visible) navigation_suspend_game_audio(&engine->navigation);
    ScriptRuntime *runtime = engine->navigation.page.runtime;
    return runtime == NULL
        || script_runtime_set_page_visibility(runtime, visible);
}

bool browser_engine_page_fullscreen_active(BrowserEngine *engine)
{
    return engine != NULL && engine->state == BROWSER_ENGINE_ACTIVE
        && engine->navigation_ready && engine->navigation.page.loaded
        && script_runtime_page_fullscreen_active(
               engine->navigation.page.runtime);
}

bool browser_engine_take_page_controls_notice(BrowserEngine *engine)
{
    return engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready || !engine->navigation.page.loaded
        || script_runtime_take_page_controls_notice(
               engine->navigation.page.runtime);
}

bool browser_engine_page_controls_requested(const BrowserEngine *engine)
{
    return engine != NULL && engine->state == BROWSER_ENGINE_ACTIVE
        && engine->navigation_ready && engine->navigation.page.loaded
        && script_runtime_page_controls_requested(
               engine->navigation.page.runtime);
}

bool browser_engine_is_network_document(const BrowserEngine *engine)
{
    return engine != NULL && engine->navigation_ready
        && engine->navigation.page.loaded
        && engine->navigation.page.network_document;
}

bool browser_engine_exit_page_fullscreen(BrowserEngine *engine)
{
    return engine != NULL && engine->state == BROWSER_ENGINE_ACTIVE
        && engine->navigation_ready && engine->navigation.page.loaded
        && navigation_exit_page_fullscreen(&engine->navigation);
}

void browser_engine_suspend_page_presentations(BrowserEngine *engine)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready || !engine->navigation.page.loaded)
        return;
    navigation_suspend_game_audio(&engine->navigation);
    script_runtime_defer_page_fullscreen_exit(engine->navigation.page.runtime);
}

/* Inspection lives on the browser owner. A frontend may keep a token
   across input frames but cannot submit a stale DOM pointer for resolution. */
#include "tilefinch/file_download.h"

static bool word(const char *text, size_t length, const char *wanted)
{
    size_t matched = 0;
    if (length > 256) length = 256;
    for (size_t i = 0; text && i <= length; ++i) {
        unsigned c = i == length ? 0u : (unsigned char) text[i];
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c >= 'a' && c <= 'z') {
            if (matched != SIZE_MAX)
                matched = c == (unsigned) wanted[matched] ? matched + 1 : SIZE_MAX;
        } else {
            if (matched != SIZE_MAX && !wanted[matched]) return true;
            matched = 0;
        }
    }
    return false;
}

/* Suggest only substantial images on L/R. A deliberate hold may still
   inspect a logo. Keep attribute scanning out of ordinary Cross presses. */
static bool suggest(const ImageResource *image)
{
    int w = image_resource_intrinsic_width(image), h = image_resource_intrinsic_height(image);
    if (w < 48 || h < 48 || (w < 80 && h < 80)) return false;
    static const char *const names[] = {"class", "id", "alt", "src"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i) {
        size_t n = 0;
        const char *s = document_attribute(image->node, names[i], &n);
        if (word(s, n, "logo") || word(s, n, "icon") || word(s, n, "avatar"))
            return false;
    }
    return true;
}

static void collect_images(BrowserImageGallery *gallery, const DrawCommand *commands,
                           size_t count, const ImageResource *selected)
{
    gallery->index = gallery->count = 0;
    if (!commands || !selected) return;
    const unsigned limit = sizeof(gallery->indices) / sizeof(*gallery->indices);
    bool found = false;
    for (size_t i = 0; i < count; ++i) {
        const ImageResource *image = controller_inspectable_image(&commands[i]);
        if (!image || (image != selected && !suggest(image))) continue;
        unsigned j = 0;
        while (j < gallery->count && commands[gallery->indices[j]].image != image) j++;
        if (j != gallery->count) continue;
        /* Keep neighbours of the held image rather than jumping to the
           beginning of a long feed. Advance a half-window at a time. */
        if (gallery->count == limit) {
            if (found && gallery->index < limit / 2u) break;
            gallery->count -= limit / 2u;
            memmove(gallery->indices, gallery->indices + limit / 2u,
                    gallery->count * sizeof(*gallery->indices));
            if (found) gallery->index -= limit / 2u;
        }
        if (image == selected) {
            found = true;
            gallery->index = gallery->count;
        }
        gallery->indices[gallery->count++] = i;
    }
    if (!found) gallery->count = 0;
}

static bool resolve_image_url(const BrowserEngine *engine,
                              const ImageResource *image, char *url, size_t capacity)
{
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    if (!url || !capacity) return false;
    url[0] = 0;
    if (!nav || !nav->page.loaded || !image || !image->node || image->request_replaced)
        return false;
    size_t length = 0;
    const char *source = image_select_source(&nav->page.stylesheet, image->node, &length);
    if (!source || !length || length >= NAVIGATION_URL_LIMIT || memchr(source, 0, length)
        || image_source_hash(source, length) != image->source_hash) return false;
    char raw[NAVIGATION_URL_LIMIT];
    memcpy(raw, source, length);
    raw[length] = 0;
    return tilefinch_url_resolve(nav->page.resource_base_url, raw, url, capacity);
}

unsigned tilefinch_address_actions(TilefinchTargetKind kind, const char *url)
{
    static const char local[] = "tilefinch.local";
    TilefinchUrl parsed;
    if (!tilefinch_url_parse(url, &parsed)) return 0;
    const char *host = url + parsed.host_offset;
    size_t length = parsed.host_length;
    while (length && host[length - 1u] == '.') length--;
    if (tilefinch_host_within(host, length, local, sizeof(local) - 1u)) return 0;
    if (kind == BROWSER_TARGET_PAGE) return BROWSER_ACTION_SHARE;
    if (kind != BROWSER_TARGET_LINK && kind != BROWSER_TARGET_IMAGE) return 0;
    return BROWSER_ACTION_SHARE | BROWSER_ACTION_COPY | BROWSER_ACTION_OPEN_TAB
        | (kind == BROWSER_TARGET_LINK ? BROWSER_ACTION_BOOKMARK : 0)
        | (file_download_url_supported(url) ? BROWSER_ACTION_SAVE : 0);
}

static const ImageResource *image_token(const BrowserEngine *engine, size_t index,
                                        BrowserPageTarget *out)
{
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    if (!nav || !out || index >= nav->page.layout.count || !nav->page.loaded
        || browser_engine_navigation_pending(engine)) return NULL;
    const ImageResource *image = controller_inspectable_image(&nav->page.layout.commands[index]);
    if (image) *out = (BrowserPageTarget){nav->page.instance_id, image->source_hash,
        (uintptr_t) image->node, index, BROWSER_TARGET_IMAGE};
    return image;
}

/* A pointed link retains its one-based region number. Zero means that the
   menu belongs to the focused link and must follow focus validation. */
static const LinkRegion *target_link(const BrowserEngine *engine, size_t region)
{
    const BrowserController *c = browser_engine_controller_view(engine);
    if (!c || !c->navigation || (!region && c->focus_kind != CONTROLLER_FOCUS_LINK)) return NULL;
    const LayoutDocument *layout = &c->navigation->page.layout;
    size_t index = region ? region - 1 : c->focus_index;
    return index < layout->link_count ? &layout->links[index] : NULL;
}

static bool link_token(const BrowserEngine *engine, size_t region, BrowserPageTarget *out)
{
    const LinkRegion *link = target_link(engine, region);
    if (!link || !link->node || !link->url || !*link->url) return false;
    *out = (BrowserPageTarget){browser_engine_document_id(engine),
        image_source_hash(link->url, strlen(link->url)), (uintptr_t)link->node,
        region, BROWSER_TARGET_LINK};
    return true;
}

static bool current_link(const BrowserEngine *engine, const BrowserPageTarget *target)
{
    BrowserPageTarget now;
    return target && target->kind == BROWSER_TARGET_LINK
        && !browser_engine_navigation_pending(engine) && link_token(engine, target->index, &now)
        && now.document == target->document && now.identity == target->identity
        && now.source == target->source;
}

bool browser_engine_target(const BrowserEngine *engine, BrowserTargetKind kind,
    bool pointing, int x, int y, BrowserPageTarget *out)
{
    if (!out) return false;
    *out = (BrowserPageTarget){0};
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    if (!nav || !nav->page.loaded || browser_engine_navigation_pending(engine)) return false;
    const BrowserController *controller = browser_engine_controller_view(engine);
    if (kind == BROWSER_TARGET_IMAGE)
        return image_token(engine, controller_image_target(controller, pointing, x, y), out) != NULL;
    const char *url;
    if (kind == BROWSER_TARGET_LINK) return link_token(engine, 0, out);
    if (kind == BROWSER_TARGET_PAGE) {
        const NavigationEntry *entry = navigation_current(nav);
        url = entry ? entry->url : NULL;
    } else return false;
    if (!url || !*url) return false;
    out->document = nav->page.instance_id;
    out->source = image_source_hash(url, strlen(url));
    out->kind = kind;
    return true;
}

static const ImageResource *target_preview(const BrowserEngine *engine,
                                          const BrowserPageTarget *target)
{
    BrowserPageTarget current;
    if (!target || target->kind != BROWSER_TARGET_IMAGE) return NULL;
    const ImageResource *image = image_token(engine, target->index, &current);
    return image && current.document == target->document && current.source == target->source
        && current.identity == target->identity ? image : NULL;
}

unsigned browser_engine_target_url(const BrowserEngine *engine,
    const BrowserPageTarget *target, char *url, size_t capacity)
{
    if (!url || !capacity) return 0;
    url[0] = 0;
    if (!target) return 0;
    bool ok;
    if (target->kind == BROWSER_TARGET_IMAGE) {
        const ImageResource *image = target_preview(engine, target);
        ok = image && resolve_image_url(engine, image, url, capacity);
    } else if (target->kind == BROWSER_TARGET_LINK) {
        const BrowserController *c = browser_engine_controller_view(engine);
        ok = current_link(engine, target) && controller_link_url_at(c,
            target->index ? target->index - 1 : c->focus_index, url, capacity);
    } else {
        BrowserPageTarget current;
        ok = target->kind == BROWSER_TARGET_PAGE
            && browser_engine_target(engine, target->kind, false, 0, 0, &current)
            && current.document == target->document && current.source == target->source
            && current.identity == target->identity
            && browser_engine_current_entry(engine, url, capacity, NULL);
    }
    unsigned actions = ok ? tilefinch_address_actions(target->kind, url) : 0;
    if (!actions) url[0] = 0;
    return actions;
}

bool browser_engine_image_gallery(const BrowserEngine *engine,
    const BrowserPageTarget *selected, BrowserImageGallery *out)
{
    if (!out) return false;
    out->count = out->index = 0;
    const ImageResource *image = target_preview(engine, selected);
    if (!image) return false;
    const LayoutDocument *layout = &browser_engine_navigation_view(engine)->page.layout;
    out->document = selected->document;
    collect_images(out, layout->commands, layout->count, image);
    return out->count != 0;
}

const ImageResource *browser_engine_gallery_preview(const BrowserEngine *engine,
    const BrowserImageGallery *gallery, unsigned index, BrowserPageTarget *target)
{
    if (!gallery || index >= gallery->count || index >= 64
        || gallery->document != browser_engine_document_id(engine)) return NULL;
    return image_token(engine, gallery->indices[index], target);
}

#include "tilefinch/internal_url.h"

/* Page tools. Keep labels, not DOM references. Even a preview may disappear
   between displaying the menu and receiving Confirm. */
static bool outline_attr(lxb_dom_node_t *node, const char *name, const char *value)
{
    size_t n = 0;
    const char *s = document_attribute(node, name, &n);
    return s && n == strlen(value) && !strncasecmp(s, value, n);
}

static unsigned outline_level(lxb_dom_node_t *node)
{
    if (!node || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return 0;
    if (node->local_name >= LXB_TAG_H1 && node->local_name <= LXB_TAG_H6)
        return 1u + (unsigned)(node->local_name - LXB_TAG_H1);
    if (!outline_attr(node, "role", "heading")) return 0;
    size_t n = 0;
    const char *s = document_attribute(node, "aria-level", &n);
    return s && n == 1 && *s >= '1' && *s <= '6' ? (unsigned)(*s - '0') : 2;
}

static bool outline_skip(lxb_dom_node_t *node)
{
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    switch (node->local_name) {
        case LXB_TAG_SCRIPT: case LXB_TAG_STYLE: case LXB_TAG_TEMPLATE:
        case LXB_TAG_NAV: case LXB_TAG_FOOTER: case LXB_TAG_NOSCRIPT:
            return true;
        default: break;
    }
    size_t n = 0;
    return document_attribute(node, "hidden", &n) != NULL
        || outline_attr(node, "aria-hidden", "true")
        || outline_attr(node, "role", "navigation");
}

static lxb_dom_node_t *outline_next(lxb_dom_node_t *root, lxb_dom_node_t *node, bool skip)
{
    if (!skip && node->first_child) return node->first_child;
    while (node && node != root && !node->next) node = node->parent;
    return node && node != root ? node->next : NULL;
}

static bool outline_label(lxb_dom_node_t *heading, PageHeading *row)
{
    size_t used = 0, bytes = 0;
    bool space = false;
    lxb_dom_node_t *node = heading;
    for (unsigned count = 0; node && count < 128 && bytes < 1024; count++) {
        bool skip = node != heading && outline_skip(node);
        size_t length = 0;
        const char *s = NULL;
        if (node == heading) {
            s = document_attribute(node, "aria-label", &length);
            skip = s && length;
        } else if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            s = document_text_data(node, &length);
        } else if (!skip && document_node_is_tag(node, LXB_TAG_IMG)) {
            s = document_attribute(node, "alt", &length);
        }
        for (size_t i = 0; s && i < length && bytes++ < 1024; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c <= 32) { space = used != 0; continue; }
            if (used + space + 1 >= sizeof(row->text)) goto done;
            if (space) row->text[used++] = ' ';
            space = false;
            row->text[used++] = (char)c;
        }
        node = outline_next(heading, node, skip);
    }
done:
    if (used) {
        size_t at = used - 1;
        while (at && ((unsigned char)row->text[at] & 192) == 128) at--;
        unsigned char c = (unsigned char)row->text[at];
        if (used - at < (c >= 240 ? 4u : c >= 224 ? 3u : c >= 192 ? 2u : 1u))
            used = at;
    }
    row->text[used] = 0;
    return used != 0;
}

static bool outline_append(BrowserEngine *engine, PageOutline **list, PageHeading row)
{
    unsigned n = *list ? (*list)->count : 0;
    if (n == PAGE_OUTLINE_LIMIT) return false;
    if (!(n % 8)) {
        PageOutline *next = budget_realloc_category(ENGINE_MEMORY(engine),
            BUDGET_CATEGORY_NAVIGATION, *list, sizeof(*next) + (n + 8) * sizeof(row));
        if (!next) return false;
        if (!n) memset(next, 0, sizeof(*next));
        *list = next;
    }
    (*list)->rows[n] = row;
    (*list)->count++;
    return true;
}

/* Read nodes only while the parser lends them to the paint callback. */
void browser_engine_outline_capture_preview(BrowserEngine *engine, const LayoutDocument *layout)
{
    engine->preview_revision++;
    budget_free(ENGINE_MEMORY(engine), engine->preview_headings);
    engine->preview_headings = NULL;
    for (size_t i = 0; i < layout->node_box_count && i < 4096; i++) {
        const LayoutNodeBox *box = &layout->node_boxes[i];
        if (!box->node || box->height <= 0 || box->width <= 0) continue;
        unsigned level = outline_level(box->node);
        if (!level) continue;
        bool skip = false;
        unsigned depth = 0;
        for (lxb_dom_node_t *p = box->node; p && depth++ < 128; p = p->parent)
            if (outline_skip(p)) { skip = true; break; }
        PageHeading row = {.level = level, .y = box->y};
        if (!skip && outline_label(box->node, &row)
            && !outline_append(engine, &engine->preview_headings, row)) break;
    }
}

void browser_engine_release_outline(BrowserEngine *engine)
{
    if (!engine) return;
    budget_free(ENGINE_MEMORY(engine), engine->outline);
    engine->outline = NULL;
    budget_free(ENGINE_MEMORY(engine), engine->tab_history);
    engine->tab_history = NULL;
    engine->page_tools = (PageToolsView){0};
    engine->outline_preview = 0;
}

/* The extracted tree and original article may both be connected. Index
   only the active one, including headings beyond a partial layout. */
static lxb_dom_node_t *outline_walk(BrowserEngine *engine, const PageHeading *target)
{
    NavigationPage *page = &engine->navigation.page;
    lxb_dom_node_t *body = document_body_node(&page->document);
    if (!body) return NULL;
    lxb_dom_node_t *clone = page->reader_root_kind == READER_PAGE_RAW ? NULL
        : browser_engine_resolve_reader_root(page, page->reader_root_kind);
    /* The native root and marker survive leaving Reader. Author CSS can
       even override hidden, so the presence of a box is not proof either. */
    bool active = clone && (page->basic_presentation
        || engine->reader_view_owner == page->instance_id);
    lxb_dom_node_t *root = active ? clone : body;
    lxb_dom_node_t *node = root;
    unsigned ordinal = 0;
    while (node && ++ordinal <= 65536) {
        if (target && target->ordinal == ordinal) {
            PageHeading check = {0};
            return outline_level(node) == target->level && outline_label(node, &check)
                && !strcmp(target->text, check.text) ? node : NULL;
        }
        /* The native extraction root deliberately carries hidden so the
           ordinary page ignores it; presentation CSS reveals it. */
        bool skip = (!active && node == clone) || (node != root && outline_skip(node));
        unsigned level = skip || target ? 0 : outline_level(node);
        if (level) {
            const LayoutNodeBox *box = layout_box_for_node(&page->layout, node);
            if ((box && box->width > 0 && box->height > 0)
                || (!box && page->layout_provisional)) {
                PageHeading row = {.level = level, .ordinal = ordinal,
                                   .y = box ? box->y : -1};
                if (outline_label(node, &row)
                    && !outline_append(engine, &engine->outline, row)) break;
            }
        }
        node = outline_next(root, node, skip);
    }
    if (node && engine->outline) engine->outline->partial = true;
    return NULL;
}

static int outline_header(const LayoutDocument *layout, int y)
{
    int top, bottom;
    controller_page_obstructions(layout, y, layout->viewport.css_width,
                                  layout->viewport.css_height, &top, &bottom);
    return top;
}

const PageOutline *browser_engine_page_outline(BrowserEngine *engine)
{
    if (!engine) return NULL;
    browser_engine_release_outline(engine);
    int y;
    if (engine->navigation_work.status == BROWSER_NAVIGATION_JOB_PENDING) {
        PageOutline *preview = engine->preview_headings;
        if (!preview || !browser_preview_view_live(engine->provisional_view)) return NULL;
        for (unsigned i = 0; i < preview->count; i++)
            if (!outline_append(engine, &engine->outline, preview->rows[i])) break;
        if (engine->outline) engine->outline->partial = true;
        engine->outline_preview = engine->preview_revision;
        y = engine->provisional_scroll_y;
    } else {
        if (!browser_engine_input_ready(engine)) return NULL;
        const NavigationEntry *entry = navigation_current(&engine->navigation);
        if (!entry) return NULL;
        y = entry->scroll_y;
        engine->outline_owner = engine->navigation.page.instance_id;
        engine->outline_generation = engine->navigation.page.document.content_generation;
        outline_walk(engine, NULL);
    }
    PageOutline *list = engine->outline;
    if (!list) return NULL;
    const LayoutDocument *layout = engine->outline_preview
        ? engine->provisional_layout : &engine->navigation.page.layout;
    int64_t top = (int64_t)y + outline_header(layout, y);
    for (unsigned i = 0; i < list->count; i++)
        if (list->rows[i].y >= 0 && list->rows[i].y <= top)
            list->current = i;
    return list;
}

/* A script can replace an entry or prune the Forward list under an open
   menu. Validate the whole resident window, including duplicate URLs. */
static uint64_t history_signature(const NavigationSession *nav)
{
    uint64_t h = nav->page.instance_id;
    for (size_t i = 0; i < nav->history_count; ++i) {
        const NavigationEntry *entry = &nav->history[i];
        h ^= entry->history_document_id;
        h = (h ^ entry->script_history_position) * UINT64_C(1099511628211);
        const char *s = navigation_entry_effective_url(entry);
        if (!s) return 0;
        do h = (h ^ (unsigned char)*s) * UINT64_C(1099511628211); while (*s++);
    }
    return h;
}

const PageOutline *browser_engine_tab_history(BrowserEngine *engine)
{
    if (!engine) return NULL;
    budget_free(ENGINE_MEMORY(engine), engine->tab_history);
    engine->tab_history = NULL;
    engine->page_tools.history = NULL;
    engine->page_tools.history_signature = 0;
    const NavigationSession *nav = &engine->navigation;
    if (browser_engine_navigation_pending(engine) || !navigation_current(nav)
        || nav->history_count < 2) return NULL;
    for (size_t i = 0; i < nav->history_count; i++) {
        const NavigationEntry *entry = &nav->history[i];
        const char *title = entry->title;
        if (!title || !title[0]) title = navigation_entry_effective_url(entry);
        PageHeading row = {.level = 1};
        if (!title) break;
        size_t n = strlen(title);
        if (n >= sizeof(row.text)) {
            n = sizeof(row.text) - 1;
            while (n && ((unsigned char)title[n] & 192) == 128) n--;
        }
        memcpy(row.text, title, n);
        if (!outline_append(engine, &engine->tab_history, row)) break;
    }
    PageOutline *list = engine->tab_history;
    if (list && list->count == nav->history_count) {
        list->current = (unsigned)nav->history_index;
        list->partial = nav->page.earlier || nav->page.later;
        engine->page_tools.history = list;
        engine->page_tools.history_signature = history_signature(nav);
    } else {
        budget_free(ENGINE_MEMORY(engine), engine->tab_history);
        engine->tab_history = NULL;
    }
    return engine->page_tools.history;
}

int browser_engine_history_pick(const BrowserEngine *engine, unsigned row,
                                char *url, size_t capacity, bool *same_document)
{
    if (same_document) *same_document = false;
    if (!engine || !url || !capacity || browser_engine_navigation_pending(engine)) return 0;
    const PageOutline *list = engine->page_tools.history;
    const NavigationSession *nav = &engine->navigation;
    if (!list || row >= list->count || list->count != nav->history_count
        || list->current != nav->history_index || list->current == row
        || engine->page_tools.history_signature != history_signature(nav)) return 0;
    int delta = (int)row - (int)list->current;
    bool local = false;
    const char *target = navigation_history_destination(nav, delta, &local);
    if (!target || !browser_engine_copy_entry_text(url, capacity, target)) return 0;
    if (same_document) *same_document = local;
    return delta;
}

const PageToolsView *browser_engine_page_tools(BrowserEngine *engine, bool feeds)
{
    if (!engine) return NULL;
    const PageOutline *outline = browser_engine_page_outline(engine);
    engine->page_tools = (PageToolsView){
        .outline = outline, .feeds = feeds ? browser_engine_feed_choices(engine) : NULL
    };
    browser_engine_tab_history(engine);
    return &engine->page_tools;
}

static void remember_reading_jump(BrowserEngine *engine, int before, int after)
{
    const NavigationSession *nav = &engine->navigation;
    if (before == after) return;
    engine->heading_return_owner = nav->page.instance_id;
    engine->heading_return_position = navigation_current(nav)->script_history_position;
    engine->heading_return_y = before;
    engine->heading_return_basic = nav->page.basic_presentation;
    engine->heading_return_reader = engine->reader_view_owner == nav->page.instance_id;
}

bool browser_engine_jump_to_heading(BrowserEngine *engine, unsigned index)
{
    if (!engine || !engine->outline || index >= engine->outline->count) return false;
    PageHeading row = engine->outline->rows[index];
    if (engine->outline_preview) {
        if (!browser_preview_view_live(engine->provisional_view)
            || engine->preview_revision != engine->outline_preview) return false;
        int top = outline_header(engine->provisional_layout, row.y);
        int y = row.y > top ? row.y - top : 0;
        return y == engine->provisional_scroll_y
            || browser_engine_scroll_provisional_by(engine, y - engine->provisional_scroll_y);
    }
    NavigationSession *nav = &engine->navigation;
    if (!browser_engine_input_ready(engine)
        || engine->navigation_work.status == BROWSER_NAVIGATION_JOB_PENDING
        || !navigation_content_current(nav, engine->outline_owner, engine->outline_generation)) return false;
    browser_engine_cancel_idle_work(engine);
    lxb_dom_node_t *target = outline_walk(engine, &row);
    if (target && nav->page.layout_provisional) {
        (void)navigation_complete_layout_through(nav, target);
        target = outline_walk(engine, &row);
    }
    const LayoutNodeBox *box = target ? layout_box_for_node(&nav->page.layout, target) : NULL;
    const NavigationEntry *entry = navigation_current(nav);
    if (!box || box->height <= 0 || !entry) return false;
    int old = entry->scroll_y;
    int max = viewport_max_scroll_css(&nav->viewport, nav->page.layout.height);
    int top = outline_header(&nav->page.layout, box->y);
    int y = box->y > top ? box->y - top : 0;
    if (y > max) y = max;
    if (!navigation_set_scroll(nav, y)) return false;
    navigation_note_layout_jump(nav, target);
    remember_reading_jump(engine, old, y);
    return browser_engine_finish_input(engine, true);
}

ReadingPosition browser_engine_reading_position(const BrowserEngine *engine)
{
    if (!browser_engine_input_ready(engine) || browser_engine_navigation_pending(engine))
        return (ReadingPosition){0};
    const NavigationSession *nav = &engine->navigation;
    const NavigationEntry *entry = navigation_current(nav);
    const char *url = navigation_active_document_url(nav);
    if (!entry || !navigation_entry_is_same_document(nav, entry) || entry->feed_view
        || !url || browser_internal_url(url)
        || (strncmp(url, "https://", 8) && strncmp(url, "http://", 7)))
        return (ReadingPosition){0};
    unsigned mode = nav->page.basic_presentation ? 1 :
        engine->reader_view_owner == nav->page.instance_id ? 2 : 0;
    uint64_t key = UINT64_C(14695981039346656037) ^ mode;
    for (size_t i = 0; i < NAVIGATION_URL_LIMIT && url[i] && url[i] != '#'; ++i)
        key = (key ^ (unsigned char)url[i]) * UINT64_C(1099511628211);
    int max = viewport_max_scroll_css(&nav->viewport, nav->page.layout.height);
    return (ReadingPosition){key, entry->scroll_y, nav->page.layout_provisional ? 0 : max};
}

bool browser_engine_resume_reading(BrowserEngine *engine, ReadingPosition saved)
{
    if (!saved.key || saved.y <= 0 || saved.maximum <= saved.y
        || browser_engine_reading_position(engine).key != saved.key) return false;
    browser_engine_cancel_idle_work(engine);
    NavigationSession *nav = &engine->navigation;
    if (nav->page.layout_provisional && !navigation_complete_layout_sync(nav)) return false;
    ReadingPosition now = browser_engine_reading_position(engine);
    if (now.key != saved.key || now.maximum <= 0) return false;
    int y = (int)(((int64_t)saved.y * now.maximum + saved.maximum / 2) / saved.maximum);
    if (!navigation_set_scroll(nav, y)) return false;
    remember_reading_jump(engine, now.y, y);
    return browser_engine_finish_input(engine, true);
}

bool browser_engine_outline_can_back(const BrowserEngine *engine)
{
    if (!browser_engine_input_ready(engine) || !engine->heading_return_owner
        || engine->navigation_work.status == BROWSER_NAVIGATION_JOB_PENDING) return false;
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    return entry && navigation_page_current(&engine->navigation, engine->heading_return_owner)
        && engine->heading_return_position == entry->script_history_position
        && engine->heading_return_reader == (engine->reader_view_owner == engine->heading_return_owner)
        && engine->heading_return_basic == engine->navigation.page.basic_presentation;
}

bool browser_engine_outline_back(BrowserEngine *engine)
{
    if (!browser_engine_outline_can_back(engine)) return false;
    engine->heading_return_owner = 0;
    return browser_engine_finish_input(engine,
        navigation_set_scroll(&engine->navigation, engine->heading_return_y));
}

void browser_engine_set_image_policy(BrowserEngine *engine,
    bool (*automatic)(const void *, const char *), const void *context)
{
    if (!engine) return;
    ENGINE_SESSION(engine)->automatic_images = automatic;
    ENGINE_SESSION(engine)->image_policy_context = context;
}

bool browser_engine_images_on_demand(const BrowserEngine *engine)
{
    return browser_engine_input_ready(engine) && !engine->navigation.page.images.load_requested
        && ENGINE_SESSION(engine)->automatic_images && !ENGINE_SESSION(engine)->automatic_images(
            ENGINE_SESSION(engine)->image_policy_context, engine->navigation.page.document_url);
}

bool browser_engine_load_page_images(BrowserEngine *engine)
{
    if (!browser_engine_input_ready(engine)
        || engine->navigation_work.status == BROWSER_NAVIGATION_JOB_PENDING) return false;
    NavigationPage *page = &engine->navigation.page;
    page->images.load_requested = ENGINE_SESSION(engine)->automatic_images
        && !ENGINE_SESSION(engine)->automatic_images(ENGINE_SESSION(engine)->image_policy_context,
                                              page->document_url);
    page->viewport_images_pending = true;
    page->viewport_images_moved = true;
    page->image_reveal_look = true;
    return true;
}

/* The native picker works on the active presentation's retained text.
   Walk only as the cursor moves, without copying the DOM or indexing all
   page words. Ignore fixed bars, form values, shadows and clipped scrollers. */
static bool selection_run(const LayoutDocument *layout, size_t at, int width)
{
    const DrawCommand *c = &layout->commands[at];
    return c->type == DRAW_TEXT && c->text && c->text_length && c->text_length <= 4096
        && c->opacity_scale && c->width > 0 && c->height > 0 && c->x < width
        && (int64_t)c->x + c->width > 0 && (int64_t)c->y + c->height > 0
        && !draw_command_is_text_shadow(c) && !draw_command_text_find_excluded(c)
        && !(c->radius & LAYOUT_TEXT_CONTROL)
        && (!layout->command_flags || !(layout->command_flags[at] &
            (LAYOUT_COMMAND_UNTILED | LAYOUT_COMMAND_DYNAMIC_OVERFLOW)));
}

bool browser_engine_link_label(const BrowserEngine *engine,
                               const BrowserPageTarget *target, PageHeading *label)
{
    if (!label || !current_link(engine, target)) return false;
    return outline_label(target_link(engine, target->index)->node, label);
}

bool browser_engine_context_target(const BrowserEngine *e, bool pointing, int x, int y,
                                   BrowserPageTarget *out)
{
    if (!out || !browser_engine_input_ready(e) || browser_engine_navigation_pending(e))
        return false;
    const BrowserController *c = &e->controller;
    const LayoutDocument *layout = &e->navigation.page.layout;
    size_t at = c->focus_index;
    ControllerFocusKind kind = pointing ? controller_inspect_at(c, x, y, &at) : c->focus_kind;
    if (kind == CONTROLLER_FOCUS_LINK) return link_token(e, pointing ? at + 1 : 0, out);
    uint64_t doc = browser_engine_document_id(e);
    if (kind == CONTROLLER_FOCUS_CONTROL && at < layout->control_count) {
        const ControlRegion *control = &layout->controls[at];
        ControllerTextInputInfo info;
        if (!controller_control_input_info(control, &info) || !info.editable
            || !info.voice_allowed) return false;
        *out = (BrowserPageTarget){doc, e->navigation.incremental_relayouts,
            (uintptr_t)control->node, at, BROWSER_TARGET_FIELD};
        return true;
    }
    if (!pointing || kind == CONTROLLER_FOCUS_CONTROL) return false;
    const NavigationEntry *entry = navigation_current(&e->navigation);
    if (!entry) return false;
    int left = viewport_device_to_css(&layout->viewport, x);
    int64_t top = (int64_t)viewport_device_to_css(&layout->viewport, y) + entry->scroll_y;
    for (size_t i = layout->count; i-- > 0;) {
        const DrawCommand *cmd = &layout->commands[i];
        if (cmd->type != DRAW_TEXT || top < cmd->y || top - cmd->y >= cmd->height
            || left < cmd->x || (int64_t)left - cmd->x >= cmd->width
            || !selection_run(layout, i, layout->viewport.css_width)) continue;
        *out = (BrowserPageTarget){doc, layout->text_fingerprint,
            (uintptr_t)cmd->text, i, BROWSER_TARGET_TEXT};
        return true;
    }
    return false;
}

static bool selection_space(const char *p, size_t n)
{
    return (unsigned char)*p <= 32 || (n == 2 && !memcmp(p, "\xc2\xa0", 2));
}

/* Find the next whole word or single character cluster, in either
   direction. Always walk UTF-8 forward, even when finding a predecessor. */
static bool selection_unit(const DrawCommand *c, unsigned at, unsigned boundary,
                           bool forward, bool fine, SelectionUnit *out)
{
    bool have = false;
    for (unsigned i = forward ? boundary : 0; i < c->text_length;) {
        unsigned first = i;
        size_t len = layout_text_cluster_length(c->text + i, c->text_length - i);
        if (!len) break;
        i += (unsigned)len;
        if (selection_space(c->text + first, len)) continue;
        if (!forward && first >= boundary) break;
        while (!fine && i < c->text_length && (forward || i < boundary)) {
            len = layout_text_cluster_length(c->text + i, c->text_length - i);
            if (!len || selection_space(c->text + i, len)) break;
            i += (unsigned)len;
        }
        *out = (SelectionUnit){at, first, i};
        have = true;
        if (forward) break;
    }
    return have;
}

static bool selection_rect(PageSelection *s, const ViewportContext *vp,
                           int x, int y, int width, int height)
{
    int64_t r = (int64_t)x + width, b = (int64_t)y + height - s->preview.scroll;
    if (r <= 0 || x >= vp->css_width || b <= 0 || (int64_t)y - s->preview.scroll >= vp->css_height)
        return true;
    if (s->preview.count == PAGE_SELECTION_RECTS) return false;
    int left = viewport_css_to_device(vp, x < 0 ? 0 : x);
    int top = viewport_css_to_device(vp, y < s->preview.scroll ? 0 : y - s->preview.scroll);
    int right = viewport_css_to_device(vp, r > vp->css_width ? vp->css_width : (int)r);
    int bottom = viewport_css_to_device(vp, b > vp->css_height ? vp->css_height : (int)b);
    s->preview.rects[s->preview.count++] = (TilefinchRect){left, top, right > left ? right-left : 1,
                                         bottom > top ? bottom-top : 1};
    return true;
}

static bool selection_span(PageSelection *s, const NavigationSession *nav, SelectionUnit u)
{
    const LayoutDocument *layout = &nav->page.layout;
    const DrawCommand *c = &layout->commands[u.run];
    if (layout_bidi_command_for_index(layout, u.run)) {
        PageFindMatch range = {.start = {u.run, u.first}, .end = {u.run, u.end}};
        PageFindIndex one = {.matches = &range, .match_count = 1};
        PageFindRect rects[PAGE_FIND_RECT_LIMIT];
        size_t n = page_find_match_rects(&one, layout, 0, rects, PAGE_FIND_RECT_LIMIT);
        for (size_t i = 0; i < n; i++)
            if (!selection_rect(s, &nav->viewport, rects[i].x, rects[i].y,
                                rects[i].width, rects[i].height)) return false;
        return n != 0;
    }
    int a = layout_text_prefix_width(layout, c, u.first, false, NULL);
    int b = layout_text_prefix_width(layout, c, u.end, false, NULL);
    if (b < a) b = a;
    int x = c->x + (draw_command_text_rtl(c) ? c->width - b : a);
    return selection_rect(s, &nav->viewport, x, c->y, b - a, c->height);
}

static bool selection_build(const NavigationSession *nav, PageSelection *s)
{
    SelectionUnit a = s->preview.extending ? s->anchor : s->cursor, b = s->cursor;
    if (b.run < a.run || (b.run == a.run && b.first < a.first)) {
        SelectionUnit tmp = a; a = b; b = tmp;
    }
    if (b.run - a.run > 256) return false;
    const LayoutDocument *layout = &nav->page.layout;
    const DrawCommand *tip = &layout->commands[s->cursor.run];
    int top = outline_header(layout, s->preview.scroll);
    int room = nav->viewport.css_height;
    if ((int64_t)tip->y + tip->height > (int64_t)s->preview.scroll + room
        || tip->y < (int64_t)s->preview.scroll + top) {
        int max = viewport_max_scroll_css(&nav->viewport, layout->height);
        int target = tip->y - room/2;
        s->preview.scroll = target < 0 ? 0 : target > max ? max : target;
    }
    s->preview.tip_y = viewport_css_to_device(&nav->viewport, tip->y - s->preview.scroll);
    s->preview.count = 0;
    size_t used = 0;
    bool space = false;
    const DrawCommand *previous = NULL;
    for (unsigned i = a.run; i <= b.run; i++) {
        const DrawCommand *c = &layout->commands[i];
        if (!selection_run(layout, i, nav->viewport.css_width)) {
            if (c->type == DRAW_TEXT && (c->radius & LAYOUT_TEXT_CONTROL)) space = true;
            continue;
        }
        unsigned first = i == a.run ? a.first : 0;
        unsigned end = i == b.run ? b.end : c->text_length;
        if (end > c->text_length || first >= end) return false;
        /* Independent boxes (for instance adjacent navigation and article
           blocks) can have no authored whitespace. Keep inline fragments
           joined and do not invent spaces at ordinary soft wraps. */
        space |= draw_command_text_find_space_before(c) || draw_command_text_find_block_start(c)
            || (previous && llabs((int64_t)c->y - previous->y)
                 > (int64_t)c->height + previous->height);
        previous = c;
        for (unsigned j = first; j < end;) {
            size_t n = end - j >= 2 && !memcmp(c->text + j, "\xc2\xa0", 2) ? 2 : 1;
            if (selection_space(c->text+j, n)) { space = true; j += (unsigned)n; continue; }
            if (space && used) {
                if (used == PAGE_SELECTION_BYTES) return false;
                s->preview.text[used++] = ' ';
            }
            space = false;
            if (used == PAGE_SELECTION_BYTES) return false;
            s->preview.text[used++] = c->text[j++];
        }
        if (!selection_span(s, nav, (SelectionUnit){i, first, end})) return false;
    }
    s->preview.text[used] = 0;
    return used && s->preview.count;
}

static bool selection_valid_unit(const NavigationSession *nav, SelectionUnit u)
{
    const LayoutDocument *layout = &nav->page.layout;
    return u.run < layout->count && u.first < u.end
        && selection_run(layout, u.run, nav->viewport.css_width)
        && u.end <= layout->commands[u.run].text_length;
}

bool browser_engine_selection_current(const BrowserEngine *e, const PageSelection *s)
{
    return s && browser_engine_input_ready(e) && !browser_engine_navigation_pending(e)
        && navigation_layout_current(&e->navigation, s->owner, s->generation)
        && s->fingerprint == e->navigation.page.layout.text_fingerprint
        && selection_valid_unit(&e->navigation, s->cursor)
        && (!s->preview.extending || selection_valid_unit(&e->navigation, s->anchor));
}

bool browser_engine_selection_begin(BrowserEngine *e, PageSelection *s, int x, int y)
{
    if (!s || !browser_engine_input_ready(e) || browser_engine_navigation_pending(e)
        || !browser_engine_settle_bounded_layout(e)) return false;
    NavigationSession *nav = &e->navigation;
    const NavigationEntry *entry = navigation_current(nav);
    if (!entry) return false;
    const LayoutDocument *layout = &nav->page.layout;
    memset(s, 0, sizeof(*s));
    s->preview.start_scroll = s->preview.scroll = entry->scroll_y;
    int64_t best = INT64_MAX;
    int left = viewport_device_to_css(&nav->viewport, x);
    int top = outline_header(layout, s->preview.scroll);
    int desired = viewport_device_to_css(&nav->viewport, y);
    if (desired < top) desired = top;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *c = &layout->commands[i];
        int64_t dy = (int64_t)c->y - s->preview.scroll;
        if (dy < top || dy >= nav->viewport.css_height
            || !selection_run(layout, i, nav->viewport.css_width)) continue;
        int64_t dx = left < c->x ? (int64_t)c->x - left : left - (int64_t)c->x - c->width;
        /* A pointer near the bottom of a line can be closer to the next
           line's top. Prefer the actual hit, in paint order like the hold. */
        bool hit = desired >= dy && desired - dy < c->height
            && left >= c->x && (int64_t)left - c->x < c->width;
        int64_t score = hit ? 0 : 1 + llabs(dy - desired) * 4 + (dx > 0 ? dx : 0);
        SelectionUnit first;
        if ((hit || score < best) && selection_unit(c, (unsigned)i, 0, true, false, &first)) {
            best = score;
            s->cursor = first;
        }
    }
    if (best == INT64_MAX) return false;
    const DrawCommand *c = &layout->commands[s->cursor.run];
    SelectionUnit next;
    for (unsigned i = 0; i < 128 && (int64_t)left - c->x >
             layout_text_prefix_width(layout, c, s->cursor.end, false, NULL)
         && selection_unit(c, s->cursor.run, s->cursor.end, true, false, &next); i++)
        s->cursor = next;
    if (!selection_build(nav, s)) return false;
    s->generation = nav->incremental_relayouts;
    s->fingerprint = layout->text_fingerprint;
    s->owner = nav->page.instance_id;
    return true;
}

bool browser_engine_selection_move(BrowserEngine *e, PageSelection *s, PageSelectionMove move)
{
    if (!browser_engine_selection_current(e, s)) return false;
    s->preview.limit = false;
    if (move == SELECT_ANCHOR) {
        s->anchor = s->cursor;
        s->preview.extending = true;
        return true;
    }
    NavigationSession *nav = &e->navigation;
    const LayoutDocument *layout = &nav->page.layout;
    bool forward = move == SELECT_NEXT_WORD || move == SELECT_LINE_DOWN || move == SELECT_NEXT_LETTER;
    bool fine = move == SELECT_NEXT_LETTER || move == SELECT_PREVIOUS_LETTER;
    bool line = move == SELECT_LINE_DOWN || move == SELECT_LINE_UP;
    SelectionUnit old = s->cursor;
    int original = s->preview.scroll;
    const DrawCommand *origin = &layout->commands[old.run];
    unsigned boundary = forward ? old.end : old.first;
    /* Enter character mode at the indicated edge of a whole word. When
       shrinking the anchor word, step back over one complete cluster. */
    if (fine && (!s->preview.extending || (!forward && old.first == s->anchor.first
        && old.run == s->anchor.run))) {
        SelectionUnit last;
        if (selection_unit(origin, old.run, old.end, false, true, &last)
            && last.first > old.first) {
            if (s->preview.extending) boundary = last.first;
            else {
                s->cursor = last;
                if (!forward && !selection_unit(origin, old.run, old.first, true, true,
                                                 &s->cursor)) return false;
                return selection_build(nav, s);
            }
        }
    }
    for (int i = (int)old.run; i >= 0 && (size_t)i < layout->count; i += forward ? 1 : -1) {
        if (!selection_run(layout, (size_t)i, nav->viewport.css_width)) continue;
        const DrawCommand *c = &layout->commands[i];
        if (line && llabs((int64_t)c->y - origin->y) < (origin->height + 1)/2) continue;
        unsigned pos = (unsigned)i == old.run ? boundary : forward ? 0 : c->text_length;
        if (!selection_unit(c, (unsigned)i, pos, forward, fine, &s->cursor)) continue;
        if (!selection_build(nav, s)) {
            s->cursor = old;
            s->preview.scroll = original;
            s->preview.limit = true;
            return selection_build(nav, s);
        }
        return true;
    }
    return true;
}

bool browser_engine_selection_render(BrowserEngine *e, const PageSelection *s)
{
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (e != NULL && e->frame_held) return false;
#endif
    /* Never call navigation_set_scroll for a temporary selection preview:
       the page could react to the scroll or start a lazy image update. */
    return browser_engine_selection_current(e, s) && e->render_ready
        && !e->render.preparation_polling
        && (e->render_relayout_generation == e->navigation.incremental_relayouts
            || browser_engine_apply_layout_damage(e))
        && tile_cache_render_frame(&e->render, s->preview.scroll, e->config.device.framebuffer_width,
                                   e->config.device.framebuffer_height, NULL);
}

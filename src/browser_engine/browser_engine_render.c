#include "browser_engine_internal.h"

#ifdef TILEFINCH_LIBRARY_DISPLAY
#include "browser_engine/display.inc"
#endif
void browser_engine_note_layout_rendered(BrowserEngine *engine)
{
    NavigationSession *session = &engine->navigation;
    engine->render_relayout_generation = session->incremental_relayouts;
    memset(session->owed_damage, 0, sizeof(session->owed_damage));
    session->owed_layout_damage = false;
}

static void browser_engine_reset_render_shell(BrowserEngine *engine)
{
    if (engine == NULL) return;
    if (engine->render_ready) tile_cache_destroy(&engine->render);
    else memset(&engine->render, 0, sizeof(engine->render));
    engine->render_ready = false;
    engine->paint_requested = false;
    engine->render_relayout_generation = 0;
    engine->render_focus_paint_generation = 0;
}

void browser_engine_reset_shell(BrowserEngine *engine)
{
    if (engine == NULL) return;
    browser_engine_reset_render_shell(engine);
    memset(&engine->controller, 0, sizeof(engine->controller));
    engine->controller_ready = false;
}

bool browser_engine_report_retired_update(
    BrowserEngine *engine, const char *phase)
{
    browser_engine_reset_shell(engine);
    engine->page_memory_retirement_pending = strcmp(
        engine->navigation.last_error,
        NAVIGATION_PAGE_OUT_OF_MEMORY_ERROR) == 0;
    return browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_ENGINE,
        TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED, phase,
        engine->navigation.last_error[0] != '\0'
            ? engine->navigation.last_error
            : "page update failed; reload or return to the previous page");
}

static bool browser_engine_init_tile_cache(
    BrowserEngine *engine, TileCache *cache, const LayoutDocument *layout,
    size_t tile_capacity)
{
    if (engine == NULL || cache == NULL || layout == NULL
        || !tile_cache_init(
               cache, ENGINE_MEMORY(engine), layout, tile_capacity)) {
        return false;
    }
    tile_cache_set_forced_dark(cache, engine->forced_dark);
    /* Only the caches the reclaim hook reaches hold a paint pass's decode;
       stack previews and child frames decode per command. */
    tile_cache_hold_decodes(cache, cache == &engine->render
        || cache == &engine->candidate_render
        || cache == &engine->provisional_renders[0]
        || cache == &engine->provisional_renders[1]);
    return true;
}

static void browser_engine_drop_provisional_render(BrowserEngine *engine)
{
    for (size_t i = 0; i < 2u; i++) {
        TileCache *cache = &engine->provisional_renders[i];
        /* The borrowed layout may already be gone; destroying the cache
           touches only what the cache owns. */
        if (cache->budget != NULL) tile_cache_destroy(cache);
        memset(cache, 0, sizeof(*cache));
    }
    engine->provisional_layout = NULL;
    if (browser_preview_view_live(engine->provisional_view))
        engine->provisional_view = BROWSER_PREVIEW_VIEW_FRAME;
}

/* The front cache only: a repaint may be rasterizing the other one (a
   scroll during its cooperative slices reaches here). */
static void browser_engine_drop_provisional_front(BrowserEngine *engine)
{
    TileCache *front = &engine->provisional_renders[engine->provisional_front];
    if (front->budget != NULL) tile_cache_destroy(front);
    memset(front, 0, sizeof(*front));
    engine->provisional_layout = NULL;
    if (browser_preview_view_live(engine->provisional_view))
        engine->provisional_view = BROWSER_PREVIEW_VIEW_FRAME;
}

void browser_engine_reset_provisional_viewport(BrowserEngine *engine)
{
    if (engine == NULL) return;
    browser_engine_drop_provisional_render(engine);
    budget_free(ENGINE_MEMORY(engine), engine->preview_headings);
    engine->preview_headings = NULL;
    if (engine->provisional_frame != NULL)
        tilefinch_platform_retire_frame(engine->provisional_frame);
    budget_free(ENGINE_MEMORY(engine), engine->provisional_frame);
    engine->provisional_frame = NULL;
    engine->provisional_frame_pixels = 0;
    engine->provisional_scroll_y = 0;
    engine->provisional_maximum_scroll = 0;
    engine->provisional_content_end = 0;
    engine->provisional_viewport_height = 0;
    engine->provisional_focus_node = NULL;
    if (engine->provisional_activation == BROWSER_DEFERRED_ACTIVATION_WAITING)
        browser_engine_discard_activation(engine);
    engine->provisional_view = BROWSER_PREVIEW_VIEW_NONE;
    engine->navigation.provisional_reader_y = 0;
}

static void browser_engine_begin_initial_tile_hold(BrowserEngine *engine)
{
    /* Give the native provider up to one second to finish its cold screen,
       retaining the previous pixels instead of flashing an initial
       checkerboard. This never delays raster work or input. */
    engine->initial_tile_hold = engine->render_ready
        && engine->render.frames_rendered == 0
        && provider_home(engine->navigation.page.document_url);
    engine->initial_tile_hold_started_us = engine->initial_tile_hold
        ? tilefinch_platform_monotonic_time_us() : 0;
}

static bool browser_engine_initialize_render_shell(
    BrowserEngine *engine, const char *diagnostic_name,
    const char *failure_message)
{
    if (browser_engine_test_consume_render_shell_refusal()) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_RENDER,
            TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED, diagnostic_name,
            failure_message);
    }
    if (engine->config.tile_capacity == 0) {
        browser_engine_clear_error(engine);
        return true;
    }
    if (engine->framebuffer == NULL
        || !browser_engine_init_tile_cache(
               engine, &engine->render,
               &engine->navigation.page.layout,
               engine->config.tile_capacity)
        || !tile_cache_set_frame(
               &engine->render, engine->framebuffer,
               engine->framebuffer_pixels)) {
        if (engine->render.budget != NULL)
            tile_cache_destroy(&engine->render);
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_RENDER,
            TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED, diagnostic_name,
            failure_message);
    }
    engine->render_ready = true;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    tf_damage_bind(&engine->damage, &engine->render);
#endif
    engine->render_shell_serial++;
    browser_engine_begin_initial_tile_hold(engine);
    browser_engine_note_layout_rendered(engine);
    engine->render_focus_paint_generation =
        engine->navigation.focus_paint_generation;
    browser_engine_clear_error(engine);
    return true;
}

static void browser_engine_paint_replacement_failure(BrowserEngine *engine)
{
    if (engine == NULL || engine->framebuffer == NULL
        || engine->framebuffer_pixels == 0) return;
    size_t width = (size_t) engine->config.device.framebuffer_width;
    size_t height = (size_t) engine->config.device.framebuffer_height;
    if (width == 0 || height == 0
        || width > engine->framebuffer_pixels / height) return;
    uint16_t *frame = engine->framebuffer;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (engine->frame_held) {
        engine->held_repaint = true;
        return;
    }
    tf_damage_reset(&engine->damage);
#endif
    if (!engine->replacement_frame_frozen) {
        for (size_t i = 0; i < width * height; i++) frame[i] = UINT16_C(0xef7d);
    }
    size_t banner_height = height < 40 ? height : 40;
    for (size_t y = 0; y < banner_height; y++) {
        for (size_t x = 0; x < width; x++) {
            frame[y * width + x] = y < 3 ? UINT16_C(0xffff)
                                         : UINT16_C(0xb104);
        }
    }
    /* Allocation-free retry glyph: a white return arrow in the fixed banner.
       The detailed failure text remains in NavigationSession for assistive
       UI and logs rather than requiring a font allocation here. */
    size_t center_x = width < 30 ? width / 2 : width - 22;
    size_t center_y = banner_height / 2;
    for (size_t x = center_x > 8 ? center_x - 8 : 0;
         x < width && x <= center_x + 6; x++) {
        if (center_y < height) frame[center_y * width + x] = UINT16_C(0xffff);
    }
    for (size_t d = 0; d < 7; d++) {
        size_t x = center_x > 8 ? center_x - 8 + d : d;
        if (x >= width) break;
        if (center_y >= d && center_y - d < height)
            frame[(center_y - d) * width + x] = UINT16_C(0xffff);
        if (center_y + d < height)
            frame[(center_y + d) * width + x] = UINT16_C(0xffff);
    }
}

bool browser_engine_freeze_replacement_frame(
    void *opaque, const NavigationSession *incumbent)
{
    BrowserEngine *engine = opaque;
    if (engine == NULL || incumbent != &engine->navigation) return false;
    bool frozen = engine->framebuffer != NULL && engine->render_ready
        && engine->render.frames_rendered != 0;
    engine->replacement_frame_frozen = frozen;
    browser_engine_reset_shell(engine);
    return frozen;
}

void browser_engine_replacement_outcome(
    void *opaque, const NavigationSession *session, bool success)
{
    BrowserEngine *engine = opaque;
    if (engine == NULL || session != &engine->navigation) return;
    if (!success) browser_engine_paint_replacement_failure(engine);
    else engine->replacement_frame_frozen = false;
}

void browser_engine_abort_candidate_shell(void *opaque)
{
    BrowserEngine *engine = opaque;
    if (engine == NULL) return;
    if (engine->candidate_render.budget != NULL)
        tile_cache_destroy(&engine->candidate_render);
    else
        memset(&engine->candidate_render, 0,
               sizeof(engine->candidate_render));
    memset(&engine->candidate_controller, 0,
           sizeof(engine->candidate_controller));
    engine->candidate_controller_ready = false;
    engine->candidate_render_ready = false;
    engine->candidate_shell_prepared = false;
}

bool browser_engine_restore_candidate_controls(
    void *opaque, NavigationSession *candidate)
{
    BrowserEngine *engine = opaque;
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready
        || candidate == NULL || candidate->budget != ENGINE_MEMORY(engine)
        || !candidate->page.loaded) {
        return false;
    }
    BrowserEngineNavigationWork *work = &engine->navigation_work;
    const BrowserTabRestore *tab = engine->tab_restore;
    if (tab != NULL) {
        if (navigation_urls_share_document(
                (const char *) (tab->controls + tab->count), candidate->page.document_url))
            return browser_engine_restore_controls(
                candidate, tab->controls, tab->count);
    } else if (work->history_move) {
        const NavigationEntry *target = navigation_current(
            &engine->navigation);
        if (navigation_urls_share_document(
                navigation_entry_view_url(target), candidate->page.document_url)) {
            if (!work->restore.state.basic_view && !browser_engine_restore_controls(
                candidate, work->restore.controls,
                work->restore.control_count)) return false;
        }
    }
    return true;
}

bool browser_engine_prepare_candidate_shell(
    void *opaque, NavigationSession *candidate)
{
    BrowserEngine *engine = opaque;
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready || candidate == NULL
        || candidate->budget != ENGINE_MEMORY(engine) || !candidate->page.loaded)
        return false;
    bool keep_progressive_render = engine->candidate_render_ready
        && engine->candidate_render.budget == ENGINE_MEMORY(engine)
        && engine->candidate_render.source_layout
               == &candidate->page.layout;
    if (!keep_progressive_render) {
        browser_engine_abort_candidate_shell(engine);
    } else {
        /* The progressive callback already rasterized this exact final
           layout. Preserve its bounded tile and decoded-image caches; only
           the controller side of the transaction remains to be prepared. */
        memset(&engine->candidate_controller, 0,
               sizeof(engine->candidate_controller));
        engine->candidate_controller_ready = false;
        engine->candidate_shell_prepared = false;
    }
    if (!controller_init(&engine->candidate_controller,
                         candidate)) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED, "candidate-controller",
            "candidate controller initialization failed");
    }
    engine->candidate_controller_ready = true;
    if (provider_publishing(engine)
        && engine->controller.focus_kind == CONTROLLER_FOCUS_CONTROL
        && engine->controller.focus_index < candidate->page.layout.control_count) {
        (void) controller_restore_focus_node(&engine->candidate_controller,
            candidate->page.layout.controls[engine->controller.focus_index].node);
    } else if (provider_publishing(engine)
        && engine->controller.focus_kind == CONTROLLER_FOCUS_LINK
        && engine->controller.focus_index < candidate->page.layout.link_count) {
        (void) controller_restore_focus_node(&engine->candidate_controller,
            candidate->page.layout.links[engine->controller.focus_index].node);
    }
    if (engine->config.tile_capacity != 0 && !keep_progressive_render) {
        bool injected_refusal =
            browser_engine_test_consume_render_shell_refusal();
        if (injected_refusal)
            budget_inject_failure_after(ENGINE_MEMORY(engine), 0u);
        if (engine->framebuffer == NULL
            || !browser_engine_init_tile_cache(
                   engine, &engine->candidate_render,
                   &candidate->page.layout, engine->config.tile_capacity)
            || !tile_cache_set_frame(
                   &engine->candidate_render, engine->framebuffer,
                   engine->framebuffer_pixels)) {
            if (injected_refusal)
                budget_clear_failure_injection(ENGINE_MEMORY(engine));
            return browser_engine_set_error_code(
                engine, TILEFINCH_SUBSYSTEM_RENDER,
                TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED,
                "candidate-render",
                "candidate render shell exceeded its bounded memory");
        }
#ifdef TILEFINCH_LIBRARY_DISPLAY
        tf_damage_bind(&engine->damage, &engine->candidate_render);
#endif
        engine->candidate_render_ready = true;
    }
    engine->candidate_shell_prepared = true;
    return true;
}

void browser_engine_commit_candidate_shell(void *opaque)
{
    BrowserEngine *engine = opaque;
    if (engine == NULL || !engine->candidate_shell_prepared) return;
    browser_engine_reset_shell(engine);
    engine->controller = engine->candidate_controller;
    /* A streamed URL candidate is built in a temporary NavigationSession
       which is memcpy-promoted immediately before this no-fail callback. */
    engine->controller.navigation = &engine->navigation;
    engine->controller_ready = engine->candidate_controller_ready;
    engine->render = engine->candidate_render;
    engine->render.source_layout = &engine->navigation.page.layout;
    if (engine->render.owns_visual_layout) {
        engine->render.layout = &engine->render.visual_layout;
    } else {
        engine->render.layout = engine->render.source_layout;
    }
    engine->render_ready = engine->candidate_render_ready;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    tf_damage_bind(&engine->damage, &engine->render);
#endif
    engine->render_shell_serial++;
    browser_engine_begin_initial_tile_hold(engine);
    browser_engine_note_layout_rendered(engine);
    engine->render_focus_paint_generation =
        engine->navigation.focus_paint_generation;
    memset(&engine->candidate_controller, 0,
           sizeof(engine->candidate_controller));
    memset(&engine->candidate_render, 0,
           sizeof(engine->candidate_render));
    engine->candidate_controller_ready = false;
    engine->candidate_render_ready = false;
    engine->candidate_shell_prepared = false;
}

/* Provisional preview painting: the preview tile cache, the focus
   indicator, composing and capturing the provisional viewport, and the
   progressive preview paint. Its public scroll, focus and activation calls
   come after the shell refresh and damage code below. */

/* Enough tiles for one screen at any scroll position: one row more than
   the viewport spans when it starts mid-tile. */
static size_t browser_engine_provisional_tile_capacity(
    size_t width, size_t height)
{
    size_t columns = (width + TILEFINCH_TILE_SIZE - 1u) / TILEFINCH_TILE_SIZE;
    size_t rows = (height + TILEFINCH_TILE_SIZE - 1u) / TILEFINCH_TILE_SIZE;
    return columns * (rows + 1u);
}

static int browser_engine_provisional_viewport_height(
    const BrowserEngine *engine, const LayoutDocument *layout)
{
    return layout != NULL && layout->viewport.css_height > 0
        ? layout->viewport.css_height
        : engine->config.device.framebuffer_height;
}

static int browser_engine_provisional_clamp(
    const BrowserEngine *engine, const LayoutDocument *layout, int *maximum)
{
    /* The pending document's viewport; the session's is the incumbent's
       (or unset before a first page). */
    int viewport_height =
        browser_engine_provisional_viewport_height(engine, layout);
    int limit = layout->height > viewport_height
        ? layout->height - viewport_height : 0;
    if (maximum != NULL) *maximum = limit;
    int y = engine->provisional_scroll_y;
    return y < 0 ? 0 : (y > limit ? limit : y);
}

/* What the band [top, bottom) of a layout paints in its viewport width:
   non-space text, a decoded image, both or neither. A command with a zero
   opacity scale (opacity 0, visibility:hidden) shows nothing. */
unsigned browser_engine_band_content(
    const LayoutDocument *layout, int top, int bottom)
{
    unsigned found = 0;
    int width = layout->viewport.css_width;
    for (size_t i = 0; i < layout->count
         && found != (BROWSER_SCREEN_TEXT | BROWSER_SCREEN_IMAGE); i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->width <= 0 || command->height <= 0
            || command->opacity_scale == 0
            || (width > 0 && command->x >= width)
            || (int64_t) command->x + command->width <= 0
            || command->y >= bottom
            || (int64_t) command->y + command->height <= top) continue;
        if (command->type == DRAW_IMAGE) {
            if (command->image != NULL) found |= BROWSER_SCREEN_IMAGE;
            continue;
        }
        if (command->type != DRAW_TEXT || command->text == NULL
            || (found & BROWSER_SCREEN_TEXT) != 0) continue;
        for (uint32_t byte = 0; byte < command->text_length; byte++) {
            unsigned char character = (unsigned char) command->text[byte];
            if (character != ' ' && character != '\t' && character != '\n'
                && character != '\r' && character != '\f') {
                found |= BROWSER_SCREEN_TEXT;
                break;
            }
        }
    }
    return found;
}

static uint64_t browser_engine_navigation_now(
    const BrowserEngineNavigationWork *work)
{
    uint64_t now_us = tilefinch_platform_monotonic_time_us();
    uint64_t relative_us = now_us >= work->started_us
        ? now_us - work->started_us : 0;
    return relative_us != 0 ? relative_us : 1u;
}

/* The reading hint ends, at `at_us`; it never shows again for this load. */
void browser_engine_end_reading_hint(BrowserEngine *engine,
                                            uint64_t at_us)
{
    BrowserNavigationJobMetrics *metrics = &engine->navigation_work.metrics;
    if (metrics->reading_hint_shown_us != 0
        && metrics->reading_hint_cleared_us == 0)
        metrics->reading_hint_cleared_us = at_us != 0 ? at_us : 1u;
}

/* A screen the reader can see was presented at `at_us` (0: now): the
   layout at y, fully rasterized. Records when it first held content and
   text, and starts or ends the reading hint. `pageable` says a page press
   can move this preview (a retained layout), so the hint may offer one. */
static void browser_engine_note_reader_screen(
    BrowserEngine *engine, const LayoutDocument *layout, int y,
    int viewport_height, bool pageable, uint64_t at_us)
{
    BrowserNavigationJobMetrics *metrics = &engine->navigation_work.metrics;
    bool hint_open = metrics->reading_hint_shown_us == 0
        && metrics->first_content_us == 0 && metrics->provisional_scrolls == 0
        && pageable;
    bool hint_shown = metrics->reading_hint_shown_us != 0
        && metrics->reading_hint_cleared_us == 0;
    if (layout == NULL || viewport_height <= 0
        || (metrics->first_text_us != 0 && !hint_open && !hint_shown))
        return;
    int bottom = y <= INT_MAX - viewport_height
        ? y + viewport_height : INT_MAX;
    unsigned screen = browser_engine_band_content(layout, y, bottom);
    uint64_t now_us = at_us != 0 ? at_us
        : browser_engine_navigation_now(&engine->navigation_work);
    if (screen != 0) {
        if (metrics->first_content_us == 0) metrics->first_content_us = now_us;
        if ((screen & BROWSER_SCREEN_TEXT) != 0 && metrics->first_text_us == 0)
            metrics->first_text_us = now_us;
        browser_engine_end_reading_hint(engine, now_us);
        return;
    }
    if (!hint_open) return;
    int end = layout->content_limit_y != 0
        ? layout->content_limit_y : layout->height;
    if (end > bottom && browser_engine_band_content(layout, bottom, end) != 0)
        metrics->reading_hint_shown_us = now_us;
}

/* The front cache is usable only while the stream still offers the layout
   it was built over; re-resolved image pointers invalidate what it derived
   from them (scaled clone, decoded-image cache). */
static TileCache *browser_engine_provisional_front(BrowserEngine *engine)
{
    if (!browser_preview_view_live(engine->provisional_view)) return NULL;
    TileCache *front =
        &engine->provisional_renders[engine->provisional_front];
    bool images_changed = false;
    const LayoutDocument *layout = navigation_load_retained_preview(
        engine->navigation_work.load, &images_changed);
    if (layout == NULL || layout != engine->provisional_layout) {
        browser_engine_drop_provisional_front(engine);
        return NULL;
    }
    if (images_changed) {
        size_t capacity = front->tile_capacity;
        tile_cache_destroy(front);
        memset(front, 0, sizeof(*front));
        if (!browser_engine_init_tile_cache(
                engine, front, layout, capacity)) {
            memset(front, 0, sizeof(*front));
            browser_engine_drop_provisional_front(engine);
            return NULL;
        }
        tile_cache_set_fast_text_raster(front, true);
    }
    return front;
}

/* Keep a focus indicator inside the overflow clips around its element, as
   the element itself is painted: a composer textarea that overflows the
   rounded form clipping it must not draw its indicator past the form. The
   clips are where the reader sees them, after the scroll containers around
   them scrolled and with any viewport-fixed pinning. An element clipped
   away entirely keeps its unclipped indicator so focus is never invisible. */
static void browser_engine_clip_focus_rect(
    const BrowserController *controller,
    int *x, int *y, int *width, int *height)
{
    int clip_left = 0, clip_top = 0, clip_right = 0, clip_bottom = 0;
    bool clips_x = false, clips_y = false;
    if (!controller_focused_clip(controller, &clip_left, &clip_top,
                                 &clip_right, &clip_bottom,
                                 &clips_x, &clips_y)) return;
    int left = *x, top = *y;
    int right = *x + *width, bottom = *y + *height;
    if (clips_x) {
        if (left < clip_left) left = clip_left;
        if (right > clip_right) right = clip_right;
    }
    if (clips_y) {
        if (top < clip_top) top = clip_top;
        if (bottom > clip_bottom) bottom = clip_bottom;
    }
    if (right <= left || bottom <= top) return;
    *x = left;
    *y = top;
    *width = right - left;
    *height = bottom - top;
}

bool browser_engine_focus_indicator_rect(const BrowserEngine *engine,
                                         int *x, int *y,
                                         int *width, int *height)
{
    if (engine == NULL || x == NULL || y == NULL || width == NULL
        || height == NULL || engine->controller.focus_indicator_hidden
        || !controller_focused_rect(&engine->controller, x, y,
                                    width, height)) return false;
    browser_engine_clip_focus_rect(&engine->controller,
                                   x, y, width, height);
    return true;
}

/* Selection, drawing and activation must agree on the visible fragment.
   Offscreen links can share a row with the first visible target. */
static bool preview_region_visible(const BrowserEngine *engine,
    const LayoutDocument *layout, int x, int y, int width, int height)
{
    int right = layout->viewport.css_width > 0 ? layout->viewport.css_width
        : engine->config.device.framebuffer_width;
    int top = engine->provisional_scroll_y;
    return width > 0 && height > 0 && x < right && (int64_t)x + width > 0
        && (int64_t)y + height > top
        && y < (int64_t)top + browser_engine_provisional_viewport_height(engine, layout);
}

static bool browser_engine_preview_region(
    const BrowserEngine *engine, const LayoutDocument *layout, const lxb_dom_node_t *node,
    int *x, int *y, int *width, int *height, const LinkRegion **link)
{
    if (link != NULL) *link = NULL;
    if (layout == NULL || node == NULL) return false;
    for (size_t i = 0; i < layout->link_count; i++) {
        const LinkRegion *region = &layout->links[i];
        if (region->node != node || !preview_region_visible(engine, layout,
                region->x, region->y, region->width, region->height)) continue;
        *x = region->x; *y = region->y;
        *width = region->width; *height = region->height;
        if (link != NULL) *link = region;
        return true;
    }
    for (size_t i = 0; i < layout->control_count; i++) {
        const ControlRegion *region = &layout->controls[i];
        if (region->node != node || !preview_region_visible(engine, layout,
                region->x, region->y, region->width, region->height)) continue;
        *x = region->x; *y = region->y;
        *width = region->width; *height = region->height;
        return true;
    }
    return false;
}

static void browser_engine_paint_provisional_focus(
    BrowserEngine *engine, const LayoutDocument *layout, int scroll_y)
{
    int x = 0, y = 0, width = 0, height = 0;
    if (engine->provisional_focus_node == NULL
        || !browser_engine_preview_region(
               engine, layout, engine->provisional_focus_node,
               &x, &y, &width, &height, NULL)) return;
    const ViewportContext *viewport = &layout->viewport;
    render_paint_focus_outline(
        engine->provisional_frame, engine->provisional_frame_pixels,
        engine->config.device.framebuffer_width,
        engine->config.device.framebuffer_height,
        viewport_css_to_device(viewport, x),
        viewport_css_to_device(viewport, y - scroll_y),
        viewport_css_to_device(viewport, width),
        viewport_css_to_device(viewport, height));
}

/* Compose the preview frame at the reader's position from resident tiles,
   a checkerboard where one is missing, rasterizing at most raster_units
   first, and present it. */
static bool browser_engine_compose_provisional(
    BrowserEngine *engine, size_t raster_units)
{
    if (engine->provisional_view == BROWSER_PREVIEW_VIEW_NONE
        || engine->provisional_frame == NULL)
        return false;
    TileCache *front = browser_engine_provisional_front(engine);
    if (front == NULL) return false;
    int width = engine->config.device.framebuffer_width;
    int height = engine->config.device.framebuffer_height;
    int y = browser_engine_provisional_clamp(
        engine, engine->provisional_layout,
        &engine->provisional_maximum_scroll);
    engine->provisional_scroll_y = y;
    RenderFrameWorkResult prepared = tile_cache_prepare_frame_bounded(
        front, y, width, height,
        raster_units == 0 ? 0 : BROWSER_PROVISIONAL_RASTER_SLICE_US,
        raster_units);
    if (prepared == RENDER_FRAME_WORK_FAILED) return false;
    bool complete = prepared == RENDER_FRAME_WORK_READY;
    front->placeholder_missing = !complete;
    bool rendered = tile_cache_set_frame(
            front, engine->provisional_frame,
            engine->provisional_frame_pixels)
        && tile_cache_render_frame(front, y, width, height, NULL);
    front->placeholder_missing = false;
    /* The load runs between fill steps: hold no decode across them. */
    tile_cache_end_paint_pass(front);
    if (!rendered) return false;
    browser_engine_paint_provisional_focus(
        engine, engine->provisional_layout, y);
    engine->provisional_view = complete
        ? BROWSER_PREVIEW_VIEW_LIVE : BROWSER_PREVIEW_VIEW_FILLING;
    (void) tilefinch_platform_present_rgb565(
        engine->provisional_frame, (size_t) width, (size_t) height,
        (size_t) width);
    if (complete) {
        browser_engine_note_reader_screen(
            engine, engine->provisional_layout, y,
            browser_engine_provisional_viewport_height(
                engine, engine->provisional_layout), true, 0);
    }
    return true;
}

/* Reject a first frame that is one flat surface or a lone border or
   placeholder row, structurally rather than by a pixel count: a line of
   text or a logo marks several scanlines, a rule marks one or two. (A
   count of two scanlines' worth of pixels rejected a page header logo at
   929 of 960 and accepted it at 960 on another run, so first paint flipped
   between about 4 s and the end of the load.) */
static bool browser_engine_provisional_frame_has_contrast(
    const uint16_t *frame, size_t width, size_t height)
{
    const size_t required_rows = 6u;
    const size_t required_pixels = width / 2u;
    size_t contrasting = 0, contrasting_rows = 0;
    uint16_t background = frame[0];
    for (size_t row = 0; row < height
         && (contrasting_rows < required_rows
             || contrasting < required_pixels); row++) {
        const uint16_t *line = frame + row * width;
        size_t before = contrasting;
        for (size_t x = 0; x < width; x++) {
            if (line[x] != background) contrasting++;
        }
        if (contrasting != before) contrasting_rows++;
    }
    return contrasting_rows >= required_rows
        && contrasting >= required_pixels;
}

/* Every tile of the frame at y, in bounded slices between which the
   frontend may run. */
static RenderFrameWorkResult browser_engine_provisional_raster_frame(
    TileCache *cache, int y, int width, int height)
{
    for (size_t slice = 1; ; slice++) {
        RenderFrameWorkResult prepared = tile_cache_prepare_frame_bounded(
            cache, y, width, height, BROWSER_PROVISIONAL_RASTER_SLICE_US,
            SIZE_MAX);
        if (prepared != RENDER_FRAME_WORK_PENDING) return prepared;
        if (!tilefinch_platform_cooperate("provisional-raster", slice))
            return RENDER_FRAME_WORK_CANCELLED;
    }
}

/* Night mode maps light surfaces into a narrow dark range, so a page whose
   first screen is a white masthead over a light grey band (bbc.com/news)
   rasterizes to one colour although the page itself has contrast. Judge
   such a frame as the page is authored: rasterize the screen again without
   the night transform and, when that has contrast, once more with it, to
   present. Only a first frame that came out flat at night pays for this.
   True when `frame` then holds the night frame to present. */
static bool browser_engine_provisional_contrast_before_night(
    TileCache *cache, uint16_t *frame, size_t pixels, int y,
    int width, int height)
{
    if (cache == NULL || !cache->forced_dark) return false;
    tile_cache_set_forced_dark(cache, false);
    bool contrast = browser_engine_provisional_raster_frame(
            cache, y, width, height) == RENDER_FRAME_WORK_READY
        && tile_cache_set_frame(cache, frame, pixels)
        && tile_cache_render_frame(cache, y, width, height, NULL)
        && browser_engine_provisional_frame_has_contrast(
               frame, (size_t) width, (size_t) height);
    tile_cache_set_forced_dark(cache, true);
    return contrast
        && browser_engine_provisional_raster_frame(
               cache, y, width, height) == RENDER_FRAME_WORK_READY
        && tile_cache_render_frame(cache, y, width, height, NULL);
}

static bool browser_engine_capture_provisional_viewport(
    BrowserEngine *engine, NavigationSession *candidate,
    const LayoutDocument *layout, size_t width, size_t height)
{
    if (engine == NULL || candidate == NULL || layout == NULL
        || width == 0 || height == 0 || width > INT_MAX
        || height > INT_MAX || width > SIZE_MAX / height) return false;
    BrowserEngineNavigationWork *work = &engine->navigation_work;
    if (work->metrics.provisional_capture_started_us == 0) {
        uint64_t now_us = tilefinch_platform_monotonic_time_us();
        work->metrics.provisional_capture_started_us =
            now_us >= work->started_us ? now_us - work->started_us : 0;
    }
    size_t pixels = width * height;
    if (pixels > SIZE_MAX / sizeof(uint16_t)) return false;
    const size_t frame_bytes = pixels * sizeof(uint16_t);
    bool retains = candidate->progressive_paint_retains;
    bool first = engine->provisional_view == BROWSER_PREVIEW_VIEW_NONE;
    if (engine->provisional_frame == NULL) {
        if (budget_pressure_required(
                ENGINE_MEMORY(engine), frame_bytes,
                BROWSER_PROVISIONAL_FINAL_RESERVE)) {
            budget_record_pressure(
                ENGINE_MEMORY(engine), BUDGET_PRESSURE_SPECULATION,
                frame_bytes, 0);
            return false;
        }
        uint64_t alloc_started_us = tilefinch_platform_monotonic_time_us();
        engine->provisional_frame = budget_malloc_category(
            ENGINE_MEMORY(engine), BUDGET_CATEGORY_RENDER, frame_bytes);
        uint64_t alloc_finished_us = tilefinch_platform_monotonic_time_us();
        if (alloc_finished_us >= alloc_started_us) {
            candidate->performance.streaming_preview_frame_alloc_us +=
                alloc_finished_us - alloc_started_us;
        }
        if (engine->provisional_frame == NULL) return false;
        engine->provisional_frame_pixels = pixels;
    }
    size_t capacity =
        browser_engine_provisional_tile_capacity(width, height);
    /* Two caches only when there is room for both; otherwise give up
       scrolling the preview on screen while its successor rasterizes. */
    if (browser_preview_view_live(engine->provisional_view)
        && budget_pressure_required(
               ENGINE_MEMORY(engine), capacity * sizeof(RenderTile),
               BROWSER_PROVISIONAL_FINAL_RESERVE)) {
        browser_engine_drop_provisional_render(engine);
    }
    unsigned back_index = browser_preview_view_live(engine->provisional_view)
        ? engine->provisional_front ^ 1u : 0u;
    TileCache *back = &engine->provisional_renders[back_index];
    if (back->budget != NULL) tile_cache_destroy(back);
    memset(back, 0, sizeof(*back));
    uint64_t cache_started_us = tilefinch_platform_monotonic_time_us();
    if (!browser_engine_init_tile_cache(engine, back, layout, capacity)) {
        memset(back, 0, sizeof(*back));
        if (first) browser_engine_reset_provisional_viewport(engine);
        return false;
    }
    uint64_t cache_ready_us = tilefinch_platform_monotonic_time_us();
    if (cache_ready_us >= cache_started_us) {
        candidate->performance.streaming_preview_cache_init_us +=
            cache_ready_us - cache_started_us;
    }
    tile_cache_set_fast_text_raster(back, true);
    /* Rasterize off screen in bounded slices; between them the frontend
       keeps scrolling (and filling) the preview already on screen, and each
       slice follows the reader's latest position. */
    uint64_t raster_started_us = tilefinch_platform_monotonic_time_us();
    RenderFrameWorkResult prepared = RENDER_FRAME_WORK_PENDING;
    int y = 0;
    for (size_t slice = 1; ; slice++) {
        y = browser_engine_provisional_clamp(engine, layout, NULL);
        prepared = tile_cache_prepare_frame_bounded(
            back, y, (int) width, (int) height,
            BROWSER_PROVISIONAL_RASTER_SLICE_US, SIZE_MAX);
        if (prepared != RENDER_FRAME_WORK_PENDING) break;
        if (!tilefinch_platform_cooperate("provisional-raster", slice)) {
            prepared = RENDER_FRAME_WORK_CANCELLED;
            break;
        }
    }
    uint64_t raster_finished_us = tilefinch_platform_monotonic_time_us();
    if (raster_finished_us >= raster_started_us) {
        candidate->performance.streaming_preview_raster_us +=
            raster_finished_us - raster_started_us;
    }
    candidate->performance.progressive_decoded_image_builds +=
        back->decoded_image_builds;
    candidate->performance.progressive_scaled_image_builds +=
        back->scaled_image_builds;
    bool composed = prepared == RENDER_FRAME_WORK_READY
        && tile_cache_set_frame(
               back, engine->provisional_frame, pixels)
        && tile_cache_render_frame(
               back, y, (int) width, (int) height, NULL);
    /* A structurally nonempty body can still rasterize as one flat
       background while its first visible content remains in a later
       response chunk. Publishing that frame would satisfy a timer without
       giving the user a page; the stream retries at a later checkpoint. */
    if (composed && first
        && !browser_engine_provisional_frame_has_contrast(
               engine->provisional_frame, width, height)
        && !browser_engine_provisional_contrast_before_night(
               back, engine->provisional_frame, pixels, y,
               (int) width, (int) height)) {
        candidate->performance.streaming_preview_empty_raster_skips++;
        composed = false;
    }
    if (!composed) {
        tile_cache_destroy(back);
        memset(back, 0, sizeof(*back));
        if (first) {
            browser_engine_reset_provisional_viewport(engine);
        } else {
            /* The frame may hold the rejected composition. */
            (void) browser_engine_compose_provisional(engine, 0);
        }
        return false;
    }
    engine->provisional_scroll_y = y;
    browser_engine_paint_provisional_focus(engine, layout, y);
    __sync_synchronize();
    if (engine->provisional_view == BROWSER_PREVIEW_VIEW_NONE)
        engine->provisional_view = BROWSER_PREVIEW_VIEW_FRAME;
    if (retains) {
        if (browser_preview_view_live(engine->provisional_view)) {
            TileCache *old =
                &engine->provisional_renders[engine->provisional_front];
            tile_cache_destroy(old);
            memset(old, 0, sizeof(*old));
        }
        engine->provisional_front = back_index;
        engine->provisional_layout = layout;
        browser_engine_outline_capture_preview(engine, layout);
        engine->provisional_view = BROWSER_PREVIEW_VIEW_LIVE;
        engine->provisional_content_end = layout->content_limit_y != 0
            ? layout->content_limit_y : layout->height;
        engine->provisional_viewport_height =
            browser_engine_provisional_viewport_height(engine, layout);
        (void) browser_engine_provisional_clamp(
            engine, layout, &engine->provisional_maximum_scroll);
    } else {
        tile_cache_destroy(back);
        memset(back, 0, sizeof(*back));
    }
    work->metrics.provisional_paints++;
    work->metrics.provisional_bytes =
        budget_usable_size(engine->provisional_frame);
    uint64_t now_us = tilefinch_platform_monotonic_time_us();
    uint64_t relative_us = now_us >= work->started_us
        ? now_us - work->started_us : 0;
    if (work->metrics.provisional_first_present_us == 0)
        work->metrics.provisional_first_present_us = relative_us;
    int reach = layout->content_limit_y != 0
        ? layout->content_limit_y : layout->height;
    if (reach > work->metrics.provisional_reach_px) {
        work->metrics.provisional_reach_px = reach;
        work->metrics.provisional_reach_us = relative_us;
    }
    uint64_t present_started_us = now_us;
    (void) tilefinch_platform_present_rgb565(
        engine->provisional_frame, width, height, width);
    uint64_t present_finished_us = tilefinch_platform_monotonic_time_us();
    if (present_finished_us >= present_started_us) {
        candidate->performance.streaming_preview_present_us +=
            present_finished_us - present_started_us;
    }
    browser_engine_note_reader_screen(
        engine, layout, y,
        browser_engine_provisional_viewport_height(engine, layout), retains,
        work->metrics.provisional_first_present_us == relative_us
            ? relative_us : 0);
    return true;
}

bool browser_engine_paint_progressive_preview(
    void *opaque, NavigationSession *candidate,
    const LayoutDocument *layout)
{
    BrowserEngine *engine = opaque;
    if (engine == NULL || candidate == NULL
        || candidate->budget != ENGINE_MEMORY(engine)
        || engine->config.device.framebuffer_width <= 0
        || engine->config.device.framebuffer_height <= 0) return false;
    /* A raw preview uses another focus order and scroll range. Keep the
       incumbent on screen until the destination's Basic view can commit. */
    if (layout != NULL && engine->navigation_work.history_move
        && engine->navigation_work.restore.state.basic_view) return false;
    size_t width = (size_t) engine->config.device.framebuffer_width;
    size_t height = (size_t) engine->config.device.framebuffer_height;
    if (width > SIZE_MAX / height
        || width * height > SIZE_MAX / sizeof(uint16_t)) return false;
    size_t pixels = width * height;
    bool asynchronous =
        engine->navigation_work.status == BROWSER_NAVIGATION_JOB_PENDING;
    if (asynchronous) {
        if (layout == NULL) {
            browser_engine_reset_provisional_viewport(engine);
            browser_engine_abort_candidate_shell(engine);
            return true;
        }
        return browser_engine_capture_provisional_viewport(
            engine, candidate, layout, width, height);
    }
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (engine->frame_held) {
        /* The host holds the frame: leave it and repaint after the release. */
        engine->held_repaint = true;
        if (layout != NULL) return false;
        browser_engine_abort_candidate_shell(engine);
        return true;
    }
#endif
    if (layout == NULL) {
        /* A failed cold-start candidate has no incumbent frame to restore.
           Clear its already-presented preview immediately; the frontend can
           then overlay the navigation error without retaining dead content. */
        if (engine->framebuffer != NULL
            && engine->framebuffer_pixels >= pixels) {
#ifdef TILEFINCH_LIBRARY_DISPLAY
            tf_damage_reset(&engine->damage);
#endif
            for (size_t i = 0; i < pixels; i++)
                engine->framebuffer[i] = UINT16_C(0xffff);
            (void) tilefinch_platform_present_rgb565(
                engine->framebuffer, width, height, width);
        }
        browser_engine_abort_candidate_shell(engine);
        return true;
    }
    bool transient_preview =
        candidate->performance.partial_layouts != 0;
    if (!transient_preview
        && engine->config.tile_capacity != 0 && engine->framebuffer != NULL
        && engine->framebuffer_pixels >= pixels) {
        browser_engine_abort_candidate_shell(engine);
        bool painted = browser_engine_init_tile_cache(
                engine, &engine->candidate_render, layout,
                engine->config.tile_capacity)
            && tile_cache_set_frame(
                &engine->candidate_render, engine->framebuffer,
                engine->framebuffer_pixels)
#ifdef TILEFINCH_LIBRARY_DISPLAY
            && browser_engine_display_bind(engine, &engine->candidate_render)
#endif
            && tile_cache_render_frame(
                &engine->candidate_render, 0, (int) width, (int) height,
                NULL);
        if (!painted) {
            browser_engine_abort_candidate_shell(engine);
            return false;
        }
        engine->candidate_render_ready = true;
        (void) tilefinch_platform_present_rgb565(
            engine->framebuffer, width, height, width);
        /* Presentation is the first-paint boundary. Paint-only preparation
           below must not move this timestamp merely because the browser is
           not interactive yet. */
        if (candidate->performance.first_paint_us == 0
            && candidate->navigation_started_us != 0) {
            uint64_t now_us = tilefinch_platform_monotonic_time_us();
            candidate->performance.first_paint_us =
                now_us >= candidate->navigation_started_us
                ? now_us - candidate->navigation_started_us : 0;
        }
        int prefetch_y = candidate->viewport.css_height
                         + TILEFINCH_TILE_SIZE - 1;
        if (prefetch_y < layout->height) {
            tile_cache_prepare_startup_visuals(
                &engine->candidate_render, prefetch_y, (int) width,
                3000, 4);
        }
        candidate->performance.progressive_decoded_image_builds +=
            engine->candidate_render.decoded_image_builds;
        candidate->performance.progressive_scaled_image_builds +=
            engine->candidate_render.scaled_image_builds;
        return true;
    }
    if (transient_preview && engine->framebuffer != NULL
        && engine->framebuffer_pixels >= pixels) {
        size_t capacity = engine->config.tile_capacity;
        if (capacity == 0) {
            capacity = engine->config.device.maximum_tile_capacity;
        }
        if (capacity > 8) capacity = 8;
        TileCache preview = {0};
        bool painted = capacity != 0
            && browser_engine_init_tile_cache(
                   engine, &preview, layout, capacity)
            && tile_cache_set_frame(
                   &preview, engine->framebuffer,
                   engine->framebuffer_pixels)
#ifdef TILEFINCH_LIBRARY_DISPLAY
            && browser_engine_display_bind(engine, &preview)
#endif
            && tile_cache_render_frame(
                   &preview, 0, (int) width, (int) height, NULL);
        if (painted) {
            candidate->performance.progressive_decoded_image_builds +=
                preview.decoded_image_builds;
            candidate->performance.progressive_scaled_image_builds +=
                preview.scaled_image_builds;
            (void) tilefinch_platform_present_rgb565(
                engine->framebuffer, width, height, width);
        }
        if (preview.budget != NULL) tile_cache_destroy(&preview);
        return painted;
    }
    uint16_t *frame = budget_malloc_category(
        ENGINE_MEMORY(engine), BUDGET_CATEGORY_RENDER,
        pixels * sizeof(*frame));
    if (frame == NULL) return false;
    size_t capacity = engine->config.tile_capacity;
    if (capacity == 0) capacity = engine->config.device.maximum_tile_capacity;
    if (capacity > 8) capacity = 8;
    TileCache preview = {0};
    bool painted = capacity != 0
        && browser_engine_init_tile_cache(
               engine, &preview, layout, capacity)
        && tile_cache_set_frame(&preview, frame, pixels)
        && tile_cache_render_frame(
               &preview, 0, (int) width, (int) height, NULL);
    if (painted) {
        candidate->performance.progressive_decoded_image_builds +=
            preview.decoded_image_builds;
        candidate->performance.progressive_scaled_image_builds +=
            preview.scaled_image_builds;
        /* A host lab without a presentation service still has a genuine
           raster-ready first paint.  PSP and platform-simulator frontends
           install this service and receive the preview immediately. */
        (void) tilefinch_platform_present_rgb565(
            frame, width, height, width);
    }
    if (preview.budget != NULL) tile_cache_destroy(&preview);
    budget_free(ENGINE_MEMORY(engine), frame);
    return painted;
}

bool browser_engine_refresh_shell(BrowserEngine *engine)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready || !engine->navigation.page.loaded) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "shell-refresh",
            "no committed page is available");
    }
    lxb_dom_node_t *focused_node = engine->controller_ready
        ? controller_focused_node(&engine->controller) : NULL;
    uint32_t focus_serial = engine->controller.focus_serial;
    browser_engine_reset_shell(engine);
    if (!controller_init(&engine->controller, &engine->navigation))
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED, "controller-init",
            "controller initialization failed");
    engine->controller_ready = true;
    if (focused_node != NULL
        && controller_restore_focus_node(&engine->controller, focused_node))
        engine->controller.focus_serial = focus_serial;
    return browser_engine_initialize_render_shell(
        engine, "render-shell-init",
        "render shell initialization failed");
}

bool browser_engine_refresh_render_shell(BrowserEngine *engine)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready || !engine->navigation.page.loaded
        || engine->config.tile_capacity == 0) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_RENDER,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "render-shell-refresh",
            "no engine-owned render shell can be refreshed");
    }
    browser_engine_cancel_idle_work(engine);
    browser_engine_reset_render_shell(engine);
    return browser_engine_initialize_render_shell(
        engine, "render-shell-refresh", "render shell refresh failed");
}

static void browser_engine_evict_canvas_rasters(BrowserEngine *engine)
{
    const ImageResources *images = &engine->navigation.page.images;
    for (size_t i = 0; i < images->count; i++) {
        if (images->items[i].is_canvas)
            tile_cache_invalidate_image_identity(&engine->render,
                image_resource_backing_identity(&images->items[i]));
    }
}

bool browser_engine_apply_layout_damage(BrowserEngine *engine)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready || !engine->navigation.page.loaded
        || !engine->render_ready) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_RENDER,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "render-layout-damage",
            "render shell is not ready for layout damage");
    }
    if (engine->render_relayout_generation
        == engine->navigation.incremental_relayouts) {
        browser_engine_clear_error(engine);
        return true;
    }
    browser_engine_cancel_idle_work(engine);
    NavigationSession *session = &engine->navigation;
    bool several = session->incremental_relayouts
        != engine->render_relayout_generation + 1u;
    int *owed = session->owed_damage;
    if (several && owed[2] > owed[0] && owed[3] > owed[1]) {
        session->relayout_damage_left = owed[0];
        session->relayout_damage_top = owed[1];
        session->relayout_damage_right = owed[2];
        session->relayout_damage_bottom = owed[3];
        session->relayout_damage_valid = true;
    }
    if (session->canvas_paint_damage_pending
        && (!several || !session->owed_layout_damage)) {
        browser_engine_evict_canvas_rasters(engine);
        /* The fixed-image proof only admits script-free pages. Runtime canvas
           updates retain their unrelated overlay caches on every frame. */
        bool (*sync_pixels)(TileCache *, int, int, int, int) =
            engine->navigation.page.runtime == NULL
                ? tile_cache_sync_document_image_paint
                : tile_cache_sync_canvas_paint;
        if (sync_pixels(
                &engine->render,
                engine->navigation.relayout_damage_left,
                engine->navigation.relayout_damage_top,
                engine->navigation.relayout_damage_right,
                engine->navigation.relayout_damage_bottom)) {
            engine->navigation.canvas_paint_damage_pending = false;
            browser_engine_note_layout_rendered(engine);
            browser_engine_clear_error(engine);
            return true;
        }
        /* An embedder may have replaced the source document before refreshing
           its visual shell. Same-geometry sync then declines; stage the
           current paint list through the ordinary transactional fallback. */
        engine->navigation.canvas_paint_damage_pending = false;
    }
    bool preserve_fixed = engine->navigation.incremental_relayouts != 0u
        && engine->render_relayout_generation
            == engine->navigation.incremental_relayouts - 1u
        && engine->navigation.fixed_paint_relayout_generation
            == engine->navigation.incremental_relayouts;
    bool (*replace_damage)(TileCache *, const LayoutDocument *, int, int, int, int) =
        preserve_fixed ? tile_cache_replace_layout_damage_preserving_fixed
                       : tile_cache_replace_layout_damage;
    /* A generation without damage leaves every painted tile valid. */
    bool damaged = engine->navigation.relayout_damage_valid;
    if (!replace_damage(
            &engine->render, &engine->navigation.page.layout,
            damaged ? engine->navigation.relayout_damage_left : 0,
            damaged ? engine->navigation.relayout_damage_top : 0,
            damaged ? engine->navigation.relayout_damage_right : 0,
            damaged ? engine->navigation.relayout_damage_bottom : 0)) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_RENDER,
            TILEFINCH_DIAGNOSTIC_RENDER_FAILED, "render-layout-damage",
            "render shell could not apply layout damage");
    }
    /* Canvases painted in this turn: their tiles and rasters. With other
       visible damage, whether the canvas frame or the tiles draw the next
       frame stays the replacement's decision; without it, the turn painted
       only canvases and asks for a canvas frame. */
    int *canvas = engine->navigation.painted_canvas_damage;
    if (canvas[2] > canvas[0] && canvas[3] > canvas[1]) {
        browser_engine_evict_canvas_rasters(engine);
        (void) (damaged ? tile_cache_sync_canvas_pixels
                        : tile_cache_sync_canvas_paint)(&engine->render,
            canvas[0], canvas[1], canvas[2], canvas[3]);
    }
    memset(canvas, 0, sizeof(engine->navigation.painted_canvas_damage));
    browser_engine_note_layout_rendered(engine);
    engine->render_focus_paint_generation =
        engine->navigation.focus_paint_generation;
    browser_engine_clear_error(engine);
    return true;
}

static bool element_named(const lxb_dom_node_t *node, const char *name)
{
    size_t length = 0;
    const char *element = node == NULL || node->type
        != LXB_DOM_NODE_TYPE_ELEMENT
        ? NULL : document_element_name((lxb_dom_node_t *) node, &length);
    return element != NULL && length == strlen(name)
        && strncasecmp(element, name, length) == 0;
}

static bool color_scheme_lists_dark(const char *value, size_t length)
{
    for (size_t at = 0; at + 4u <= length; at++) {
        if (strncasecmp(value + at, "dark", 4) == 0
            && (at == 0 || isspace((unsigned char) value[at - 1])
                || value[at - 1] == ',')
            && (at + 4u == length
                || isspace((unsigned char) value[at + 4u])
                || value[at + 4u] == ',')) return true;
    }
    return false;
}

/* A page that declares a dark rendering of its own (<meta name=
   "color-scheme"> or a root color-scheme listing dark) already honours
   night mode through prefers-color-scheme; the forced-dark pixel transform
   would only fight it (chatgpt.com's logo and menu icon, inline SVG, stayed
   black on its dark surface). */
static bool browser_engine_page_declares_dark(BrowserEngine *engine)
{
    NavigationSession *navigation = &engine->navigation;
    if (!navigation->page.loaded || navigation->page.document.html == NULL)
        return false;
    uint64_t document_generation = document_style_generation();
    uint64_t content_generation = navigation->page.document.content_generation;
    uint64_t stylesheet_generation = navigation->page.stylesheet.build_generation;
    if (engine->page_dark_valid
        && engine->page_dark_owner == navigation->page.instance_id
        && engine->page_dark_document_generation == document_generation
        && engine->page_dark_content_generation == content_generation
        && engine->page_dark_stylesheet_generation == stylesheet_generation)
        return engine->page_dark;
    bool declares = false;
    lxb_dom_node_t *root = NULL;
    for (lxb_dom_node_t *child = lxb_dom_interface_node(
             navigation->page.document.html)->first_child;
         child != NULL; child = child->next) {
        if (element_named(child, "html")) {
            root = child;
            break;
        }
    }
    if (root == NULL) return false;
    char value[96];
    if (style_retained_property_value(
            &navigation->page.stylesheet, root, "color-scheme",
            sizeof("color-scheme") - 1u, value, sizeof(value))
        && color_scheme_lists_dark(value, strlen(value))) declares = true;
    size_t visited = 0;
    for (lxb_dom_node_t *section = root->first_child;
         !declares && section != NULL && visited < 256u;
         section = section->next, visited++) {
        if (!element_named(section, "head")) continue;
        for (lxb_dom_node_t *child = section->first_child;
             !declares && child != NULL && visited < 256u;
             child = child->next, visited++) {
            if (!element_named(child, "meta")) continue;
            size_t name_length = 0, content_length = 0;
            const char *name = document_attribute(child, "name", &name_length);
            const char *content = document_attribute(
                child, "content", &content_length);
            declares = name != NULL && content != NULL
                && name_length == sizeof("color-scheme") - 1u
                && strncasecmp(name, "color-scheme", name_length) == 0
                && color_scheme_lists_dark(content, content_length);
        }
    }
    engine->page_dark = declares;
    engine->page_dark_owner = navigation->page.instance_id;
    engine->page_dark_document_generation = document_generation;
    engine->page_dark_content_generation = content_generation;
    engine->page_dark_stylesheet_generation = stylesheet_generation;
    engine->page_dark_valid = true;
    return declares;
}

bool browser_engine_forced_dark(const BrowserEngine *engine)
{
    return engine != NULL && engine->forced_dark;
}

bool browser_engine_set_forced_dark(BrowserEngine *engine, bool enabled)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE) {
        return false;
    }
    /* Night mode is also the reader's colour-scheme preference: sites with
       their own dark theme select it through prefers-color-scheme. It takes
       effect as stylesheets are next built. */
    stylesheet_set_prefers_dark_color_scheme(enabled);
    if (engine->forced_dark == enabled) return true;
    engine->forced_dark = enabled;
    engine->page_dark_valid = false;
    /*
     * The load preview's frame and tiles are raster products. Keeping them
     * across an appearance change would briefly reintroduce the old palette
     * during a pending navigation, so discard them rather than
     * post-processing pixels whose image provenance has already been lost.
     */
    browser_engine_reset_provisional_viewport(engine);
    if (engine->render_ready) {
        tile_cache_set_forced_dark(&engine->render, enabled);
    }
    if (engine->candidate_render_ready) {
        tile_cache_set_forced_dark(&engine->candidate_render, enabled);
    }
    browser_engine_clear_error(engine);
    return true;
}

bool browser_engine_optional_glyphs_updated(BrowserEngine *engine)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE)
        return false;
    browser_engine_reset_provisional_viewport(engine);
    if (engine->render_ready)
        tile_cache_invalidate_glyphs(&engine->render);
    if (engine->candidate_render_ready)
        tile_cache_invalidate_glyphs(&engine->candidate_render);
    engine->optional_glyph_repaint_pending = true;
    browser_engine_clear_error(engine);
    return true;
}

bool browser_engine_optional_glyph_payloads_ready(BrowserEngine *engine)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE)
        return false;
    browser_engine_reset_provisional_viewport(engine);
    if (engine->render_ready)
        tile_cache_repaint_glyphs(&engine->render);
    if (engine->candidate_render_ready)
        tile_cache_repaint_glyphs(&engine->candidate_render);
    engine->optional_glyph_repaint_pending = true;
    browser_engine_clear_error(engine);
    return true;
}

bool browser_engine_take_optional_glyph_repaint(BrowserEngine *engine)
{
    if (engine == NULL || !engine->optional_glyph_repaint_pending)
        return false;
    engine->optional_glyph_repaint_pending = false;
    return true;
}

uint16_t browser_engine_glyph_script_mask(const BrowserEngine *engine)
{
    return engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        ? 0 : engine->navigation.page.document.glyph_script_mask;
}

const DocumentGlyphCensus *browser_engine_glyph_census(
    const BrowserEngine *engine)
{
    return engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        ? NULL : &engine->navigation.page.document.glyph_census;
}


bool browser_engine_apply_focus_paint(BrowserEngine *engine)
{
    if (engine == NULL || !engine->render_ready
        || engine->render_focus_paint_generation
               == engine->navigation.focus_paint_generation) return true;
    if (!engine->navigation.focus_paint_damage_valid
        || !tile_cache_sync_layout_paint(
            &engine->render,
            engine->navigation.focus_paint_damage_left,
            engine->navigation.focus_paint_damage_top,
            engine->navigation.focus_paint_damage_right,
            engine->navigation.focus_paint_damage_bottom)) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_RENDER,
            TILEFINCH_DIAGNOSTIC_RENDER_FAILED, "render-focus-paint",
            "render shell could not apply focus paint damage");
    }
    engine->render_focus_paint_generation =
        engine->navigation.focus_paint_generation;
    return true;
}

bool browser_engine_bind_document_backing(BrowserEngine *engine,
                                          const DocumentBacking *backing)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready
        || !document_backing_valid(backing)) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "backing-bind",
            "invalid document backing");
    }
    if (backing->kind == DOCUMENT_BACKING_FULL
        && (!engine->navigation.page.loaded
            || backing->full_document != &engine->navigation.page.document)) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "backing-bind",
            "full backing must reference the committed document");
    }
    engine->backing = *backing;
    browser_engine_clear_error(engine);
    return true;
}

bool browser_engine_bind_current_full_document(BrowserEngine *engine)
{
    DocumentBacking full;
    return document_backing_init_full(
               &full, &engine->navigation.page.document)
        && browser_engine_bind_document_backing(engine, &full);
}

/* Provisional preview input: the provisional viewport, scrolling, focus
   movement and activation inside the preview, and its raster step. */

bool browser_engine_provisional_viewport(
    const BrowserEngine *engine, BrowserProvisionalViewport *viewport)
{
    if (viewport != NULL) memset(viewport, 0, sizeof(*viewport));
    if (engine == NULL || viewport == NULL
        || engine->navigation_work.status
               != BROWSER_NAVIGATION_JOB_PENDING
        || engine->provisional_view == BROWSER_PREVIEW_VIEW_NONE
        || engine->provisional_frame == NULL) {
        return false;
    }
    __sync_synchronize();
    bool live = browser_preview_view_live(engine->provisional_view);
    *viewport = (BrowserProvisionalViewport) {
        .pixels = engine->provisional_frame,
        .pixel_count = engine->provisional_frame_pixels,
        .scroll_y = engine->provisional_scroll_y,
        .maximum_scroll_y = engine->provisional_maximum_scroll,
        .content_end_y = live ? engine->provisional_content_end : 0,
        .viewport_height = live && engine->provisional_viewport_height > 0
            ? engine->provisional_viewport_height
            : engine->config.device.framebuffer_height,
        .complete = engine->provisional_view != BROWSER_PREVIEW_VIEW_FILLING,
        .ready = true,
        .reading_hint = live
            && engine->navigation_work.metrics.reading_hint_shown_us != 0
            && engine->navigation_work.metrics.reading_hint_cleared_us == 0
    };
    return true;
}

bool browser_engine_scroll_provisional_by(BrowserEngine *engine, int delta)
{
    if (engine == NULL || delta == 0
        || engine->navigation_work.status
               != BROWSER_NAVIGATION_JOB_PENDING) return false;
    /* Only a live preview moves; a press on a frame nothing can move stays
       with the frontend until one is live again. */
    if (browser_engine_provisional_front(engine) == NULL) return false;
    (void) browser_engine_provisional_clamp(
        engine, engine->provisional_layout,
        &engine->provisional_maximum_scroll);
    int maximum = engine->provisional_maximum_scroll;
    int64_t target = (int64_t) engine->provisional_scroll_y + delta;
    int y = target < 0 ? 0 : (target > maximum ? maximum : (int) target);
    if (y == engine->provisional_scroll_y) return false;
    /* Move at once, with a checkerboard where tiles are not rasterized or
       content is not laid out yet; raster steps fill it in. The stream
       lays out the next preview, and a provisional commit the page,
       through where the reader is. */
    engine->provisional_scroll_y = y;
    engine->navigation.provisional_reader_y = y;
    engine->navigation_work.metrics.provisional_scrolls++;
    engine->navigation_work.metrics.provisional_scroll_y = y;
    /* The reader is paging: whatever the next screen holds, the hint has
       done its work. */
    browser_engine_end_reading_hint(
        engine, browser_engine_navigation_now(&engine->navigation_work));
    (void) browser_engine_compose_provisional(engine, 0);
    return true;
}

bool browser_engine_scroll_provisional_page(
    BrowserEngine *engine, int direction)
{
    if (engine == NULL || direction == 0
        || browser_engine_provisional_front(engine) == NULL) return false;
    /* The same step as Page Down on a loaded page. */
    ViewportContext viewport = engine->provisional_layout->viewport;
    viewport.css_height = browser_engine_provisional_viewport_height(
        engine, engine->provisional_layout);
    int step = controller_page_step(
        engine->provisional_layout, &viewport,
        engine->provisional_scroll_y, direction);
    if (step <= 0) return false;
    return browser_engine_scroll_provisional_by(
        engine, direction > 0 ? step : -step);
}

bool browser_engine_provisional_focus_direction(
    BrowserEngine *engine, ControllerFocusDirection direction)
{
    if (engine == NULL
        || engine->navigation_work.status
               != BROWSER_NAVIGATION_JOB_PENDING
        || browser_engine_provisional_front(engine) == NULL) return false;
    const LayoutDocument *layout = engine->provisional_layout;
    bool backward = direction == CONTROLLER_FOCUS_LEFT
        || direction == CONTROLLER_FOCUS_UP;
    bool vertical = direction == CONTROLLER_FOCUS_UP
        || direction == CONTROLLER_FOCUS_DOWN;
    int fx = 0, fy = 0, fw = 0, fh = 0;
    bool from = engine->provisional_focus_node != NULL
        && browser_engine_preview_region(
               engine, layout, engine->provisional_focus_node,
               &fx, &fy, &fw, &fh, NULL);
    lxb_dom_node_t *best = NULL;
    bool best_beam = false;
    int64_t best_score = INT64_MAX;
    for (size_t kind = 0; kind < 2; kind++) {
        size_t count = kind == 0 ? layout->link_count : layout->control_count;
        for (size_t i = 0; i < count; i++) {
            lxb_dom_node_t *node;
            int x, y, width, height;
            if (kind == 0) {
                const LinkRegion *r = &layout->links[i];
                node = r->node; x = r->x; y = r->y;
                width = r->width; height = r->height;
            } else {
                const ControlRegion *r = &layout->controls[i];
                node = r->node; x = r->x; y = r->y;
                width = r->width; height = r->height;
            }
            /* Only what the reader can see; scrolling reaches the rest. */
            if (node == NULL || node == engine->provisional_focus_node
                || !preview_region_visible(engine, layout, x, y, width, height)) continue;
            int64_t score;
            bool beam = false;
            if (!from) {
                /* Enter at the first visible item, or the last going back. */
                score = (int64_t) y * 65536 + x;
                if (backward) score = -score;
            } else {
                int64_t from_c = vertical ? (int64_t) fy * 2 + fh
                                          : (int64_t) fx * 2 + fw;
                int64_t to_c = vertical ? (int64_t) y * 2 + height
                                        : (int64_t) x * 2 + width;
                if (backward ? to_c >= from_c : to_c <= from_c) continue;
                int64_t primary = to_c > from_c
                    ? to_c - from_c : from_c - to_c;
                int from_lo = vertical ? fx : fy;
                int from_hi = vertical ? fx + fw : fy + fh;
                int to_lo = vertical ? x : y;
                int to_hi = vertical ? x + width : y + height;
                beam = to_lo < from_hi && from_lo < to_hi;
                int64_t secondary = to_hi <= from_lo ? from_lo - to_hi
                    : (from_hi <= to_lo ? to_lo - from_hi : 0);
                score = primary * 1024 + secondary * 64;
                /* A target on the requested axis beats any diagonal one. */
                if (best != NULL && best_beam && !beam) continue;
                if (beam && !best_beam) best_score = INT64_MAX;
            }
            if (score >= best_score) continue;
            best_score = score;
            best_beam = beam;
            best = node;
        }
    }
    if (best == NULL) return false;
    lxb_dom_node_t *previous = engine->provisional_focus_node;
    engine->provisional_focus_node = best;
    if (!browser_engine_compose_provisional(engine, 0)) {
        engine->provisional_focus_node = previous;
        return false;
    }
    browser_engine_discard_activation(engine);
    return true;
}

BrowserPreviewActivation browser_engine_provisional_activate(
    BrowserEngine *engine, bool at_point, int device_x, int device_y,
    ControllerAction *action)
{
    if (action != NULL) memset(action, 0, sizeof(*action));
    if (engine == NULL || action == NULL
        || engine->navigation_work.status
               != BROWSER_NAVIGATION_JOB_PENDING
        || browser_engine_provisional_front(engine) == NULL)
        return BROWSER_PREVIEW_ACTIVATION_NONE;
    const LayoutDocument *layout = engine->provisional_layout;
    lxb_dom_node_t *node = NULL;
    const LinkRegion *link = NULL;
    if (at_point) {
        const ViewportContext *viewport = &layout->viewport;
        int x = viewport_device_to_css(viewport, device_x);
        int y = viewport_device_to_css(viewport, device_y)
            + engine->provisional_scroll_y;
        /* The topmost region under the cursor: highest z, then latest. */
        int best_z = INT_MIN;
        for (size_t i = 0; i < layout->link_count; i++) {
            const LinkRegion *r = &layout->links[i];
            if (r->node == NULL || x < r->x || x >= r->x + r->width
                || y < r->y || y >= r->y + r->height
                || r->z_index < best_z) continue;
            best_z = r->z_index;
            node = r->node;
            link = r;
        }
        for (size_t i = 0; i < layout->control_count; i++) {
            const ControlRegion *r = &layout->controls[i];
            if (r->node == NULL || x < r->x || x >= r->x + r->width
                || y < r->y || y >= r->y + r->height
                || r->z_index < best_z) continue;
            best_z = r->z_index;
            node = r->node;
            link = NULL;
        }
        if (node == NULL) return BROWSER_PREVIEW_ACTIVATION_NONE;
    } else {
        int x, y, width, height;
        node = engine->provisional_focus_node;
        if (node == NULL
            || !browser_engine_preview_region(
                   engine, layout, node, &x, &y, &width, &height, &link)) {
            /* Nothing focused: the first press focuses, as on a page. */
            engine->provisional_focus_node = NULL;
            return browser_engine_provisional_focus_direction(
                       engine, CONTROLLER_FOCUS_RIGHT)
                ? BROWSER_PREVIEW_ACTIVATION_FOCUSED
                : BROWSER_PREVIEW_ACTIVATION_NONE;
        }
    }
    engine->provisional_focus_node = node;
    bool same_document = false;
    if (link != NULL && link->url != NULL
        && navigation_load_resolve_preview_link(
               engine->navigation_work.load, link->url, link->url_length,
               action->url, sizeof(action->url), &same_document)
        && !same_document
        && (strncmp(action->url, "https://", 8) == 0
            || strncmp(action->url, "http://", 7) == 0)) {
        /* Leaving the page: the frontend cancels this load and follows. */
        action->type = CONTROLLER_ACTION_NAVIGATE;
        snprintf(action->method, sizeof(action->method), "GET");
        browser_engine_discard_activation(engine);
        return BROWSER_PREVIEW_ACTIVATION_NAVIGATE;
    }
    /* A control, a link within this page, or anything but a plain web
       link acts on the committed page. */
    memset(action, 0, sizeof(*action));
    engine->provisional_activation = BROWSER_DEFERRED_ACTIVATION_WAITING;
    (void) browser_engine_compose_provisional(engine, 0);
    return BROWSER_PREVIEW_ACTIVATION_DEFERRED;
}

void browser_engine_discard_activation(BrowserEngine *engine)
{
    engine->provisional_activation = BROWSER_DEFERRED_ACTIVATION_IDLE;
    engine->deferred_activation_target = NULL;
    engine->deferred_activation_page = 0;
    engine->deferred_activation_focus_serial = 0;
}

bool browser_engine_take_deferred_activation(BrowserEngine *engine)
{
    if (engine == NULL || engine->provisional_activation
            != BROWSER_DEFERRED_ACTIVATION_READY) return false;
    lxb_dom_node_t *target = engine->deferred_activation_target;
    bool current = engine->deferred_activation_page == engine->navigation.page.instance_id
        && engine->deferred_activation_focus_serial == engine->controller.focus_serial;
    browser_engine_discard_activation(engine);
    /* The frontend activates current focus on a true result. Do not hand
       it an old press if intervening input or author work changed focus. */
    return current && target != NULL && browser_engine_input_ready(engine)
        && controller_focused_node(&engine->controller) == target;
}

bool browser_engine_provisional_raster_step(BrowserEngine *engine)
{
    if (engine == NULL
        || engine->navigation_work.status
               != BROWSER_NAVIGATION_JOB_PENDING
        || engine->provisional_view != BROWSER_PREVIEW_VIEW_FILLING)
        return false;
    /* A raster slice (as many tiles as fit), then one recompose. */
    if (!browser_engine_compose_provisional(engine, SIZE_MAX)) {
        /* Stop retrying a raster that failed; a scroll composes again. */
        if (engine->provisional_view == BROWSER_PREVIEW_VIEW_FILLING)
            engine->provisional_view = BROWSER_PREVIEW_VIEW_LIVE;
        return false;
    }
    return engine->provisional_view == BROWSER_PREVIEW_VIEW_FILLING;
}

bool browser_engine_canvas_materialize(BrowserEngine *engine)
{
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (engine != NULL && engine->frame_held) return false;
#endif
    return engine == NULL || tile_cache_canvas_materialize(&engine->render);
}

/* The focus outline and find highlights are drawn into the frame after
   composition, and a canvas frame keeps the last frame outside the canvas.
   Until a frame shows them as they are now, a partial canvas frame is
   refused (an opaque canvas covering the view still composes it alone).
   True while there is a focus region. */
static bool browser_engine_check_decorations(BrowserEngine *engine)
{
    int at[4] = {0};
    bool focus = browser_engine_focus_indicator_rect(
        engine, &at[0], &at[1], &at[2], &at[3]);
    engine->render.canvas_frame_outside_stale = engine->focus_outline_blended
        || engine->find_highlights_shown
        || engine->find.query[0] != '\0'
        || (engine->focus_outline_shown
            && (!focus || memcmp(at, engine->focus_outline_drawn, sizeof(at))));
    return focus;
}

static void browser_engine_prepare_frame_palette(BrowserEngine *engine)
{
    tile_cache_set_forced_dark(&engine->render,
        engine->forced_dark && !browser_engine_page_declares_dark(engine));
}

bool browser_engine_render_frame(BrowserEngine *engine,
                                 const char *optional_ppm_path)
{
    if (engine != NULL && engine->render.preparation_polling) return false;
    if (engine == NULL || !engine->render_ready
        || !engine->navigation.page.loaded) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_RENDER,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "frame-render",
            "render shell is not ready");
    }
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (engine->frame_held) {
        /* The host holds the frame: paint in a step after the release. */
        engine->paint_requested = true;
        engine->held_paint_waiting = true;
        return true;
    }
#endif
    if (engine->render_relayout_generation
            != engine->navigation.incremental_relayouts
        && !browser_engine_apply_layout_damage(engine)) return false;
    if (!browser_engine_apply_focus_paint(engine)) return false;
    browser_engine_prepare_frame_palette(engine);
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    int scroll_y = entry == NULL ? 0 : entry->scroll_y;
    bool previous_scroll_valid = engine->render.last_frame_scroll_valid;
    int previous_scroll_y = viewport_device_to_css(
        &engine->navigation.viewport, engine->render.last_frame_scroll_y);
    /* Defer only when nothing below paints into this frame. */
    engine->render.canvas_defer_allowed = !browser_engine_check_decorations(engine)
        && engine->find.query[0] == '\0';
    RenderCanvasFrameResult canvas_frame =
        tile_cache_render_canvas_frame_fast(
            &engine->render, scroll_y,
            engine->config.device.framebuffer_width,
            engine->config.device.framebuffer_height);
    bool frame_rendered = canvas_frame == RENDER_CANVAS_FRAME_COMPLETE;
    if (canvas_frame == RENDER_CANVAS_FRAME_FAILED
        || (!frame_rendered && !tile_cache_render_frame(
            &engine->render, scroll_y,
            engine->config.device.framebuffer_width,
            engine->config.device.framebuffer_height, NULL))) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_RENDER,
            TILEFINCH_DIAGNOSTIC_RENDER_FAILED, "frame-render",
            "frame rendering failed");
    }
    browser_engine_paint_find_highlights(engine, scroll_y);
    engine->find_highlights_shown = engine->find.query[0] != '\0';
    int focus_x = 0, focus_y = 0, focus_width = 0, focus_height = 0;
    ControllerFocusOutline focus_outline = {0};
    engine->focus_outline_shown = browser_engine_focus_indicator_rect(
            engine, &focus_x, &focus_y, &focus_width, &focus_height)
        && controller_focused_outline_style(
            &engine->controller, &focus_outline);
    /* A translucent outline must blend against clean pixels every time. */
    engine->focus_outline_blended = engine->focus_outline_shown && focus_outline.alpha < 255;
    memcpy(engine->focus_outline_drawn,
           ((int[4]) {focus_x, focus_y, focus_width, focus_height}),
           sizeof(engine->focus_outline_drawn));
    if (engine->focus_outline_shown) {
        const ViewportContext *viewport = &engine->navigation.viewport;
        int left = viewport_css_to_device(viewport, focus_x);
        int top = viewport_css_to_device(
            viewport, focus_y - scroll_y);
        int right = viewport_css_to_device(
            viewport, focus_x + focus_width);
        int bottom = viewport_css_to_device(
            viewport, focus_y - scroll_y + focus_height);
        int outline_width = viewport_css_to_device(
            viewport, focus_outline.width);
        if (outline_width < 1) outline_width = 1;
        int outline_offset = viewport_css_to_device(
            viewport, focus_outline.offset);
        if (!provider_paint_focus(engine, left, top, right - left, bottom - top,
                                  outline_width, outline_offset)) {
            render_paint_authored_focus_outline(
                engine->render.frame, engine->render.frame_pixels,
                engine->config.device.framebuffer_width,
                engine->config.device.framebuffer_height,
                left, top, right - left, bottom - top,
                outline_width, outline_offset,
                focus_outline.style,
                focus_outline.color, focus_outline.alpha);
#ifdef TILEFINCH_LIBRARY_DISPLAY
            int outset = outline_width + (outline_offset > 0 ? outline_offset : 0) + 2;
            tf_damage_mark(engine->render.damage, left - outset, top - outset,
                           right + outset, bottom + outset);
#endif
        }
    }
    if (optional_ppm_path != NULL)
        (void) tile_cache_canvas_materialize(&engine->render);
    if (optional_ppm_path != NULL
        && !render_write_frame_ppm(
            optional_ppm_path, engine->render.frame,
            engine->render.frame_pixels,
            engine->config.device.framebuffer_width,
            engine->config.device.framebuffer_height)) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_RENDER,
            TILEFINCH_DIAGNOSTIC_RENDER_FAILED, "frame-write",
            "rendered frame could not be written");
    }
    bool scrolled = !previous_scroll_valid || scroll_y != previous_scroll_y;
    if (scrolled) {
        engine->paint_ahead_direction =
            previous_scroll_valid && scroll_y < previous_scroll_y ? -1 : 1;
    }
    /* A repaint at the same position (a toast, focus, chrome) follows an
       idle cancel on the frontend; paint ahead again unless it finished. */
    if (scrolled || !tile_cache_prefetch_satisfied(&engine->render)) {
        int prefetch_y = engine->paint_ahead_direction < 0
            ? scroll_y - 1
            : scroll_y + engine->navigation.viewport.css_height
                + TILEFINCH_TILE_SIZE - 1;
        if (prefetch_y >= 0
            && prefetch_y < engine->navigation.page.layout.height) {
            tile_cache_schedule_prefetch_row(
                &engine->render, prefetch_y,
                engine->config.device.framebuffer_width);
            /* Publication is foreground work. Leave speculative offscreen
               rasterization to the caller's idle pump after presenting. */
        }
    }
    browser_engine_clear_error(engine);
    size_t compile_rejections =
        engine->navigation.page.script_result.host_compile_rejections;
    if (compile_rejections > engine->observed_compile_rejections) {
        (void) browser_engine_emit_diagnostic(
            engine, TILEFINCH_DIAGNOSTIC_WARNING,
            TILEFINCH_SUBSYSTEM_SCRIPT, TILEFINCH_DIAGNOSTIC_LIMIT_REACHED,
            "compile-admission",
            engine->navigation.page.script_result.error,
            compile_rejections,
            engine->navigation.page.script_result
                .host_compile_projected_rejections);
    }
    engine->observed_compile_rejections = compile_rejections;
    (void) browser_engine_emit_diagnostic(
        engine, TILEFINCH_DIAGNOSTIC_DEBUG,
        TILEFINCH_SUBSYSTEM_RENDER, TILEFINCH_DIAGNOSTIC_OK,
        "frame-rendered", "", engine->render.frames_rendered,
        engine->render.max_frame_us);
    return true;
}

bool browser_engine_render_placeholder_frame(BrowserEngine *engine,
                                             size_t *placeholders)
{
    if (placeholders != NULL) *placeholders = 0;
    if (engine == NULL || !engine->render_ready
        || !engine->navigation.page.loaded) return false;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (engine->frame_held) return false;
#endif
    if (engine->initial_tile_hold) {
        uint64_t now = tilefinch_platform_monotonic_time_us();
        const NavigationEntry *entry = navigation_current(&engine->navigation);
        if (entry != NULL && entry->scroll_y == 0
            && !engine->render.presented_scroll_valid
            && now >= engine->initial_tile_hold_started_us
            && now - engine->initial_tile_hold_started_us < UINT64_C(1000000))
            return false;
        engine->initial_tile_hold = false;
    }
    engine->render.placeholder_missing = true;
    bool rendered = browser_engine_render_frame(engine, NULL);
    engine->render.placeholder_missing = false;
    if (placeholders != NULL) *placeholders = engine->render.placeholder_tiles;
    return rendered;
}

BrowserRenderJobStatus browser_engine_render_frame_bounded(
    BrowserEngine *engine, uint64_t budget_us, size_t maximum_units)
{
    return browser_engine_render_frame_bounded_cancelable(
        engine, budget_us, maximum_units, NULL);
}

BrowserRenderJobStatus browser_engine_render_frame_bounded_cancelable(
    BrowserEngine *engine, uint64_t budget_us, size_t maximum_units,
    const TilefinchCancellation *cancellation)
{
    if (engine != NULL && engine->render.preparation_polling)
        return BROWSER_RENDER_JOB_PENDING;
    if (engine == NULL || !engine->render_ready
        || !engine->navigation.page.loaded) {
        (void) browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_RENDER,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "frame-job",
            "render shell is not ready");
        return BROWSER_RENDER_JOB_FAILED;
    }
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (engine->frame_held) {
        /* No tile is prepared for a frame that may never be shown. */
        engine->held_paint_waiting = true;
        return BROWSER_RENDER_JOB_PENDING;
    }
#endif
    if (tilefinch_cancellation_requested(cancellation)) {
        browser_engine_cancel_render_job(engine);
        return BROWSER_RENDER_JOB_CANCELLED;
    }
    if (engine->render_relayout_generation
            != engine->navigation.incremental_relayouts
        && !browser_engine_apply_layout_damage(engine)) {
        return BROWSER_RENDER_JOB_FAILED;
    }
    /* Switch before preparing tiles; a palette change invalidates them. */
    browser_engine_prepare_frame_palette(engine);
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    int scroll_y = entry == NULL ? 0 : entry->scroll_y;
    (void) browser_engine_check_decorations(engine);
    if (tile_cache_canvas_frame_fast_eligible(
            &engine->render, scroll_y,
            engine->config.device.framebuffer_width,
            engine->config.device.framebuffer_height)) {
        bool rendered = browser_engine_render_frame(engine, NULL);
        if (tilefinch_cancellation_requested(cancellation)) {
            return BROWSER_RENDER_JOB_CANCELLED;
        }
        return rendered ? BROWSER_RENDER_JOB_COMPLETE
                        : BROWSER_RENDER_JOB_FAILED;
    }
    RenderFrameWorkResult prepared =
        tile_cache_prepare_frame_bounded_cancelable(
        &engine->render, scroll_y,
        engine->config.device.framebuffer_width,
        engine->config.device.framebuffer_height,
        budget_us, maximum_units, cancellation);
    if (prepared == RENDER_FRAME_WORK_CANCELLED) {
        return BROWSER_RENDER_JOB_CANCELLED;
    }
    if (prepared == RENDER_FRAME_WORK_FAILED) {
        (void) browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_RENDER,
            TILEFINCH_DIAGNOSTIC_RENDER_FAILED, "frame-job",
            "bounded tile preparation failed");
        return BROWSER_RENDER_JOB_FAILED;
    }
    if (prepared == RENDER_FRAME_WORK_PENDING) {
        return BROWSER_RENDER_JOB_PENDING;
    }
#ifdef TILEFINCH_LIBRARY
    /* Completed tiles remain ready; composition is atomic and can wait. */
    if (tf_turn && tf_turn->phase == TILEFINCH_PHASE_PAINT &&
        !tf_turn_admit(TILEFINCH_PHASE_PAINT)) return BROWSER_RENDER_JOB_PENDING;
#endif
    bool rendered = browser_engine_render_frame(engine, NULL);
    if (tilefinch_cancellation_requested(cancellation)) {
        browser_engine_cancel_render_job(engine);
        return BROWSER_RENDER_JOB_CANCELLED;
    }
    return rendered ? BROWSER_RENDER_JOB_COMPLETE
                    : BROWSER_RENDER_JOB_FAILED;
}

void browser_engine_cancel_render_job(BrowserEngine *engine)
{
    if (!engine) return;
    engine->paint_requested = false;
    if (engine->render_ready) tile_cache_cancel_frame_work(&engine->render);
}

bool browser_engine_page_paint_pending(const BrowserEngine *engine)
{
    return engine && engine->paint_requested;
}

BrowserPaintState browser_engine_schedule_page_paint(
    BrowserEngine *engine, bool visible, bool changed)
{
    if (!visible || !engine || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->render_ready || !engine->navigation.page.loaded) {
        if (browser_engine_page_paint_pending(engine))
            browser_engine_cancel_render_job(engine);
        return BROWSER_PAINT_UNAVAILABLE;
    }
    if (changed) {
        engine->paint_requested = true;
        browser_engine_cancel_idle_work(engine);
    }
    if (browser_engine_navigation_pending(engine)) return BROWSER_PAINT_SUSPENDED;
    return engine->paint_requested ? BROWSER_PAINT_RUNNABLE : BROWSER_PAINT_CLEAN;
}

BrowserRenderJobStatus browser_engine_paint_scheduled_page(
    BrowserEngine *engine, uint64_t budget_us, size_t maximum_units,
    const TilefinchCancellation *cancellation)
{
    BrowserPaintState state = browser_engine_schedule_page_paint(engine, true, false);
    if (state == BROWSER_PAINT_SUSPENDED && engine->paint_requested)
        return BROWSER_RENDER_JOB_PENDING;
    if (state != BROWSER_PAINT_RUNNABLE) return BROWSER_RENDER_JOB_CANCELLED;
    BrowserRenderJobStatus status = browser_engine_render_frame_bounded_cancelable(
        engine, budget_us, maximum_units, cancellation);
    if (status == BROWSER_RENDER_JOB_FAILED || status == BROWSER_RENDER_JOB_CANCELLED)
        browser_engine_cancel_render_job(engine);
    else if (status == BROWSER_RENDER_JOB_COMPLETE)
        engine->paint_requested = false;
    return status;
}

bool browser_engine_render_frame_pending(const BrowserEngine *engine)
{
    return engine != NULL && tile_cache_frame_work_pending(&engine->render);
}

bool browser_engine_canvas_frame_pending(const BrowserEngine *engine)
{
    return engine != NULL
        && (engine->navigation.canvas_paint_damage_pending
            || tile_cache_canvas_frame_work_pending(&engine->render));
}

bool browser_engine_poll_tasks(const BrowserEngine *engine, ScriptTaskSchedule *schedule)
{
    if (!browser_engine_input_ready(engine)
        || !engine->navigation.page.loaded) return false;
    const NavigationPage *page = &engine->navigation.page;
    if (script_runtime_poll_tasks(page->runtime, schedule)) return true;
    for (size_t i = 0; i < page->frame_count; i++) {
        if (page->frames[i]->loaded
            && script_runtime_poll_tasks(page->frames[i]->runtime, schedule))
            return true;
    }
    return false;
}

bool browser_engine_frame_clock_delay_ms(const BrowserEngine *engine,
                                         unsigned *delay_ms)
{
    return browser_engine_input_ready(engine)
        && engine->navigation.page.loaded
        && script_runtime_frame_clock_delay_ms(
            engine->navigation.page.runtime, delay_ms);
}

#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
bool browser_engine_runnable_state(BrowserEngine *engine,
                                   ScriptRunnableState *state)
{
    if (state != NULL) *state = (ScriptRunnableState) {0};
    return engine != NULL && engine->state == BROWSER_ENGINE_ACTIVE
        && engine->navigation_ready && engine->navigation.page.loaded
        && script_runtime_runnable_state(
               engine->navigation.page.runtime, state);
}
#endif

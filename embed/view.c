#include "view_internal.h"
#include "tilefinch/media_failure_message.h"
#include "tilefinch/url.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MIB = 1024 * 1024, DEFAULT_DOCUMENT_BYTES = 2 * MIB,
       MAX_INPUT_BYTES = 16 * 1024 };

struct TilefinchView {
    BrowserEngine *engine;
    const char *error;
    size_t document_limit;
    long timeout_ms;
    int width, height;
    TilefinchNavigation navigation;
    bool navigation_changed, dirty, closing;
    const char *media_unavailable;
};

static bool active(const TilefinchView *view)
{
    return view != NULL && !view->closing;
}

static void config_error(char *error, size_t capacity, const char *message)
{
    if (error != NULL && capacity != 0) snprintf(error, capacity, "%s", message);
}

void tilefinch_view_config_init(TilefinchViewConfig *config)
{
    if (config != NULL)
        *config = (TilefinchViewConfig) {800, 480, 32u * MIB, true};
}

TilefinchView *tilefinch_view_create(const TilefinchViewConfig *options,
                                   char *error, size_t capacity)
{
    if (options == NULL || options->width <= 0 || options->width > 1920
        || options->height <= 0 || options->height > 1080
        || options->memory_bytes < 16u * MIB ||
        options->memory_bytes > 512u * MIB) {
        config_error(error, capacity,
            "expected a viewport up to 1920x1080 and a 16-512 MiB budget");
        return NULL;
    }
    /* Admit the visible tiles at any vertical scroll offset. Extra tiles
       let the existing cache paint ahead without evicting the viewport. */
    size_t columns = ((size_t) options->width + TILEFINCH_TILE_SIZE - 1u)
        / TILEFINCH_TILE_SIZE;
    size_t rows = ((size_t) options->height + 2u * TILEFINCH_TILE_SIZE - 2u)
        / TILEFINCH_TILE_SIZE;
    size_t tiles = columns * rows + columns;
    const BrowserDeviceProfile profile = {
        .name = "Tilefinch embedder", .framebuffer_width = options->width,
        .framebuffer_height = options->height,
        .navigation_viewport_width = options->width,
        .recommended_memory_limit = options->memory_bytes,
        .maximum_tile_capacity = tiles
    };
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.tile_capacity = tiles;
    config.javascript.enabled = options->javascript;
    config.javascript.document_scripts_enabled = options->javascript;
    config.resources.enabled = true;
    config.maximum_document_bytes = DEFAULT_DOCUMENT_BYTES;
    config.navigation_timeout_ms = 10000;
    if (options->sans_font_path != NULL && !browser_config_set_font_paths(
            &config, options->sans_font_path, NULL, NULL, NULL, NULL, NULL, NULL,
            config.fonts.maximum_total_bytes)) {
        config_error(error, capacity, "invalid fallback font path");
        return NULL;
    }
    return tilefinch_view_create_config(&config, error, capacity);
}

TilefinchView *tilefinch_view_create_config(const BrowserConfig *config,
                                          char *error, size_t capacity)
{
    /* Fixed host-side owner, like BrowserEngine itself. Page and frame
       allocations still go through the engine Budget. */
    TilefinchView *view = calloc(1, sizeof(*view));
    if (view == NULL) {
        config_error(error, capacity, "could not allocate the embedding view");
        return NULL;
    }
    view->engine = browser_engine_create(config, error, capacity);
    if (view->engine == NULL) {
        free(view);
        return NULL;
    }
    view->width = config->device.framebuffer_width;
    view->height = config->device.framebuffer_height;
    view->document_limit = config->maximum_document_bytes;
    view->timeout_ms = config->navigation_timeout_ms;
    browser_engine_set_defer_script_navigation(view->engine, true);
    return view;
}

bool tilefinch_view_destroy(TilefinchView *view)
{
    if (view == NULL) return true;
    view->closing = true;
    view->error = NULL;
    if (!browser_engine_shutdown(view->engine)) return false;
    browser_engine_destroy(view->engine);
    free(view);
    return true;
}

BrowserEngine *tilefinch_view_engine(TilefinchView *view)
{
    return active(view) ? view->engine : NULL;
}

const char *tilefinch_view_error(const TilefinchView *view)
{
    if (view == NULL) return "no embedding view";
    return view->error != NULL ? view->error
        : browser_engine_last_error(view->engine);
}

static bool idle_navigation(TilefinchView *view)
{
    if (!active(view)) return false;
    if (view->navigation == TILEFINCH_NAV_LOADING
        || (view->navigation == TILEFINCH_NAV_CANCELLED && view->navigation_changed)) {
        view->error = "navigation is already in progress";
        return false;
    }
    view->error = NULL;
    return true;
}

static void navigation_status(TilefinchView *view, TilefinchNavigation status)
{
    view->navigation = status;
    view->navigation_changed = true;
}

static bool begin_result(TilefinchView *view, bool accepted)
{
    navigation_status(view, accepted ? TILEFINCH_NAV_LOADING : TILEFINCH_NAV_FAILED);
    return accepted;
}

static bool begin_url(TilefinchView *view, const char *url, bool record_history)
{
    view->error = NULL;
    return begin_result(view,
        browser_engine_begin_navigation_url(view->engine, url,
            view->document_limit, view->timeout_ms, record_history));
}

bool tilefinch_view_navigate(TilefinchView *view, const char *url)
{
    if (!idle_navigation(view)) return false;
    TilefinchUrl parsed;
    if (!tilefinch_url_parse(url, &parsed)) {
        view->error = "an absolute HTTP or HTTPS address is required";
        return begin_result(view, false);
    }
    return begin_url(view, url, true);
}

bool tilefinch_view_cancel(TilefinchView *view)
{
    if (!active(view) || !browser_engine_navigation_pending(view->engine)) return false;
    view->error = NULL;
    browser_engine_cancel_navigation(view->engine, NULL);
    navigation_status(view, TILEFINCH_NAV_CANCELLED);
    return true;
}

static bool check_html(TilefinchView *view, const char *html, size_t length)
{
    if (html != NULL && length <= view->document_limit) return true;
    view->error = "local HTML exceeds the document limit or is missing";
    return false;
}

bool tilefinch_view_load_html(TilefinchView *view, const char *url,
                             const char *html, size_t length)
{
    if (!idle_navigation(view) || !check_html(view, html, length) ||
        !browser_engine_commit_html(view->engine, url, html, length, true)) return false;
    view->dirty = true;
    navigation_status(view, TILEFINCH_NAV_SUCCEEDED);
    return true;
}

bool tilefinch_view_history(TilefinchView *view, bool forward)
{
    return idle_navigation(view) && begin_result(view,
        browser_engine_begin_navigation_history(view->engine, forward,
            view->document_limit, view->timeout_ms));
}

bool tilefinch_view_history_target(const TilefinchView *view, bool forward,
                                  char *url, size_t capacity)
{
    return active(view) && view->navigation != TILEFINCH_NAV_LOADING
        && browser_engine_history_peek(view->engine, forward, url, capacity);
}

bool tilefinch_view_history_html(TilefinchView *view, bool forward,
                                const char *expected_url,
                                const char *html, size_t length)
{
    if (!idle_navigation(view) || !check_html(view, html, length)) return false;
    char url[NAVIGATION_URL_LIMIT];
    if (!tilefinch_view_history_target(view, forward, url, sizeof(url))
        || expected_url == NULL || strcmp(url, expected_url) != 0) {
        view->error = "local history target no longer matches";
        return false;
    }
    if (!browser_engine_history_step(view->engine, forward, NULL, NULL)) return false;
    if (!browser_engine_commit_history_html(view->engine, url, html, length)) {
        (void) browser_engine_history_step_rollback(view->engine, forward);
        return false;
    }
    view->dirty = true;
    navigation_status(view, TILEFINCH_NAV_SUCCEEDED);
    return true;
}

bool tilefinch_view_location(const TilefinchView *view, char *url, size_t capacity)
{
    if (url == NULL || capacity == 0) return false;
    url[0] = '\0';
    return active(view) && browser_engine_committed_location(view->engine, url, capacity);
}

bool tilefinch_view_state(const TilefinchView *view, TilefinchViewState *state)
{
    if (state == NULL) return false;
    *state = (TilefinchViewState) {0};
    if (!active(view)) return false;
    ControllerTextInputInfo field;
    state->page_loaded = browser_engine_page_loaded(view->engine);
    state->editable = browser_engine_text_input_info(view->engine, &field) && field.editable;
    state->can_back = tilefinch_view_history_target(view, false, NULL, 0);
    state->can_forward = tilefinch_view_history_target(view, true, NULL, 0);
    (void) browser_engine_current_entry(view->engine, NULL, 0, &state->scroll_y);
    return true;
}

static bool dispatch_action(TilefinchView *view, const ControllerAction *action)
{
    switch (action->type) {
    case CONTROLLER_ACTION_NAVIGATE:
    case CONTROLLER_ACTION_FORM_SUBMIT:
        return idle_navigation(view) && begin_result(view,
            browser_engine_begin_navigation_action(view->engine, action,
                view->document_limit, view->timeout_ms));
    case CONTROLLER_ACTION_MEDIA:
        if (action->media_kind == MEDIA_DISCOVERY_DRM) {
            view->media_unavailable =
                media_failure_headline(MEDIA_FAILURE_COPY_PROTECTED);
            view->error = view->media_unavailable;
        } else {
            view->media_unavailable =
                "Native media is not wired in this prototype";
            view->error =
                "native media playback is not available through this interface";
        }
        return false;
    default:
        return true;
    }
}

const char *tilefinch_view_take_unsupported_media(TilefinchView *view)
{
    if (!active(view)) return NULL;
    const char *result = view->media_unavailable;
    view->media_unavailable = NULL;
    return result;
}

void tilefinch_view_note_user_input(TilefinchView *view)
{
    if (active(view)) browser_engine_note_user_input(view->engine);
}

static bool activate(TilefinchView *view)
{
    ControllerAction action;
    bool handled = browser_engine_activate(view->engine, &action);
    if (handled) handled = dispatch_action(view, &action);
    (void) browser_engine_adopt_script_text_focus(view->engine);
    view->dirty = true;
    return handled;
}

bool tilefinch_view_activate(TilefinchView *view)
{
    if (!active(view)) return false;
    view->error = NULL;
    tilefinch_view_note_user_input(view);
    return activate(view);
}

bool tilefinch_view_pointer(TilefinchView *view, TilefinchPointer phase, int x, int y)
{
    if (!active(view) || (unsigned) phase > TILEFINCH_POINTER_CANCEL) return false;
    static const ControllerPointerPhase phases[] = {
        CONTROLLER_POINTER_MOVE, CONTROLLER_POINTER_DOWN,
        CONTROLLER_POINTER_UP, CONTROLLER_POINTER_CANCEL
    };
    if (phase != TILEFINCH_POINTER_CANCEL &&
        (x < 0 || x >= view->width || y < 0 || y >= view->height)) {
        /* A release outside the page ends the gesture without clicking. */
        if (phase != TILEFINCH_POINTER_UP) return false;
        phase = TILEFINCH_POINTER_CANCEL;
    }
    if (phase == TILEFINCH_POINTER_DOWN) tilefinch_view_note_user_input(view);
    if (phase != TILEFINCH_POINTER_MOVE) view->error = NULL;
    bool fire = false, changed = false;
    if (!browser_engine_pointer_event(view->engine, phases[phase], x, y,
                                     &fire, &changed)) return false;
    if (fire) (void) activate(view);
    view->dirty |= changed || phase != TILEFINCH_POINTER_MOVE;
    return true;
}

bool tilefinch_view_scroll(TilefinchView *view, int dy)
{
    if (!active(view)) return false;
    tilefinch_view_note_user_input(view);
    bool moved = browser_engine_scroll_by(view->engine, dy);
    view->dirty |= moved;
    return moved;
}

bool tilefinch_view_focus(TilefinchView *view, bool forward)
{
    if (!active(view)) return false;
    tilefinch_view_note_user_input(view);
    bool moved = browser_engine_focus_move(view->engine, forward);
    view->dirty |= moved;
    return moved;
}

bool tilefinch_view_insert_text(TilefinchView *view, const char *text, size_t length)
{
    if (!active(view) || text == NULL || length > MAX_INPUT_BYTES) return false;
    bool changed = browser_engine_insert_text(view->engine, text, length);
    view->dirty |= changed;
    return changed;
}

bool tilefinch_view_backspace(TilefinchView *view)
{
    if (!active(view)) return false;
    bool changed = browser_engine_backspace(view->engine);
    view->dirty |= changed;
    return changed;
}

static void dispatch_deferred_navigation(TilefinchView *view)
{
    ControllerAction action;
    char url[NAVIGATION_URL_LIMIT];
    bool record = false;
    if (browser_engine_take_script_form_submission(view->engine, &action))
        (void) dispatch_action(view, &action);
    /* The engine must consume the navigation's one-shot attribution even
       if starting a deferred request fails. */
    else if (browser_engine_take_script_navigation(view->engine, url, sizeof(url), &record))
        (void) begin_url(view, url, record);
    else if (browser_engine_take_refresh_navigation(view->engine, url, sizeof(url))
             == NAVIGATION_REFRESH_TAKE_NAVIGATE)
        (void) begin_url(view, url, false);
}

TilefinchStep tilefinch_view_step(TilefinchView *view, unsigned elapsed_ms)
{
    TilefinchStep result = {0};
    if (!active(view)) return result;
    BrowserEngine *engine = view->engine;
    if (view->navigation == TILEFINCH_NAV_LOADING) {
        const BrowserNavigationJobQuota quota = { .load = {
            .fetch = {.maximum_body_bytes = 32u * 1024u, .maximum_body_callbacks = 4,
                      .maximum_time_us = 2000},
            .maximum_parser_body_bytes = 32u * 1024u, .maximum_parser_time_us = 2000
        }};
        BrowserNavigationJobStatus status = browser_engine_pump_navigation(engine, &quota);
        if (status != BROWSER_NAVIGATION_JOB_PENDING) {
            view->error = NULL;
            view->dirty |= status == BROWSER_NAVIGATION_JOB_SUCCEEDED;
            navigation_status(view, status == BROWSER_NAVIGATION_JOB_SUCCEEDED
                ? TILEFINCH_NAV_SUCCEEDED : status == BROWSER_NAVIGATION_JOB_CANCELLED
                ? TILEFINCH_NAV_CANCELLED : TILEFINCH_NAV_FAILED);
        }
    }
    if (browser_engine_page_loaded(engine)) {
        bool changed = false;
        if (browser_engine_advance_runtime(engine, elapsed_ms > 100u ? 100u : elapsed_ms,
                                           4, &changed)) view->dirty |= changed;
        /* Deliver a terminal result once before admitting another job. */
        if (!view->navigation_changed && view->navigation != TILEFINCH_NAV_LOADING)
            dispatch_deferred_navigation(view);
        if (view->navigation != TILEFINCH_NAV_LOADING && !view->dirty
            && browser_engine_run_idle_work(engine, &changed)) view->dirty |= changed;
        view->dirty |= browser_engine_canvas_frame_pending(engine);
        if (view->dirty) {
            BrowserRenderJobStatus status = browser_engine_render_frame_bounded(engine, 3500, 4);
            view->dirty = status == BROWSER_RENDER_JOB_PENDING;
            if (view->dirty) result.paint = TILEFINCH_PAINT_PENDING;
            else if (status == BROWSER_RENDER_JOB_COMPLETE) {
                size_t count = 0;
                const uint16_t *pixels = browser_engine_framebuffer(engine, &count);
                if (pixels != NULL && count == (size_t) view->width * (size_t) view->height) {
                    result.paint = TILEFINCH_PAINT_READY;
                    result.frame = (TilefinchFrame) {
                        pixels, view->width, view->height, (size_t) view->width
                    };
                } else result.paint = TILEFINCH_PAINT_FAILED;
            } else result.paint = TILEFINCH_PAINT_FAILED;
        }
    }
    result.navigation = view->navigation;
    result.navigation_changed = view->navigation_changed;
    view->navigation_changed = false;
    return result;
}

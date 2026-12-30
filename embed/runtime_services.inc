#include "tilefinch/runtime_services.h"
#include "tilefinch/browser_policy.h"
#include "tilefinch/site_adapter.h"
#include "tilefinch/browser_report.h"

_Static_assert(sizeof(((BrowserBasicDefault *)0)->url) == NAVIGATION_URL_LIMIT &&
               sizeof(((BrowserBasicDefault *)0)->full_sites[0]) == CONTENT_BLOCKER_HOST_LIMIT &&
               sizeof(((NavigationHeavyFrames *)0)->url) == NAVIGATION_URL_LIMIT,
               "public runtime value sizes must match the engine");

bool tilefinch_view_run_scripts(TilefinchView *v, unsigned elapsed_ms, size_t callbacks,
                                bool *changed)
{
    if (changed) *changed = false;
    return active(v) && !draft_waiting(v) && !browser_engine_navigation_pending(v->engine)
        && !browser_engine_optional_memory_reclaim_pending(&v->reclaim)
        && browser_engine_advance_runtime(v->engine, elapsed_ms, callbacks, changed);
}

bool tilefinch_view_set_javascript(TilefinchView *v, bool enabled)
{
    return active(v) && browser_engine_set_javascript_enabled(v->engine, enabled);
}

bool tilefinch_view_has_page(const TilefinchView *v)
{
    return active(v) && browser_engine_page_loaded(v->engine);
}

TilefinchActivationStamp tilefinch_view_activation_stamp(TilefinchView *v)
{
    if (!active(v)) return (TilefinchActivationStamp){0};
    return (TilefinchActivationStamp){browser_engine_activation_count(v->engine),
        browser_engine_page_incremental_relayouts(v->engine)};
}

bool tilefinch_view_refocus(TilefinchView *v)
{
    return active(v) && !draft_waiting(v) && !browser_engine_navigation_pending(v->engine)
        && (browser_engine_restore_autofocus(v->engine) || browser_engine_focus_move(v->engine, true));
}

bool tilefinch_view_load_report(const TilefinchView *v, TilefinchLoadReport *out)
{
    if (!out) return false;
    BrowserLoadReport r;
    bool ok = browser_engine_load_report(active(v) ? v->engine : NULL, &r);
    *out = (TilefinchLoadReport){r.http_status, r.transport_code, r.tls_verify_result,
        r.tls_verify_result_available, r.tls_verification_failed, r.transport_timed_out,
        r.tls12_compatibility_retry, r.tls_version, r.tls_peer_issuer, r.server, r.cf_mitigated,
        r.error, r.images_loaded, r.images_discovered, r.full_relayouts, r.fast_relayouts,
        r.stream.bytes_received, r.stream.chunks_received, r.stream.peak_buffered_bytes,
        r.stream.cancelled, r.stream.truncated};
    return ok;
}

bool tilefinch_view_block_notice(const TilefinchView *v, TilefinchBlockNotice *out)
{
    if (!out) return false;
    *out = (TilefinchBlockNotice){0};
    NavigationBotWall wall;
    if (!active(v) || !browser_engine_bot_wall(v->engine, &wall)) return false;
    _Static_assert(sizeof(wall.site) == sizeof(out->site), "blocked site notice size");
    memcpy(out->site, wall.site, sizeof(out->site));
    out->paints_nothing = wall.paints_nothing;
    return true;
}

bool tilefinch_view_update_zoom(TilefinchView *v, unsigned percent, bool *changed)
{
    if (changed) *changed = false;
    if (!active(v)) return false;
    if (browser_engine_navigation_pending(v->engine) || !browser_engine_page_loaded(v->engine))
        return browser_engine_set_page_zoom(v->engine, percent);
    uint64_t serial = browser_engine_render_shell_serial(v->engine);
    if (!tilefinch_view_zoom(v, percent)) return false;
    if (changed) *changed = serial != browser_engine_render_shell_serial(v->engine);
    return true;
}

bool tilefinch_view_begin_policy(TilefinchView *v, BrowserBasicDefault *state,
                                 const char *url, const char *method)
{
    if (!active(v) || !v->storage.records || !state || !url ||
        !browser_basic_default_begin(state, v->storage.records, v->engine, url, method)) return false;
    browser_engine_prefer_feed(v->engine, tilefinch_settings_feed_mode(v->storage.records, url) == FEED_PREFER
        && !tilefinch_settings_reader_site_always(v->storage.records, url));
    return true;
}

void tilefinch_view_abandon_policy(TilefinchView *v, BrowserBasicDefault *state)
{
    if (active(v) && state && v->storage.records)
        browser_basic_default_abandon(state, v->storage.records, v->engine);
}

bool tilefinch_view_stop_scripts(TilefinchView *v)
{
    if (!active(v) || !browser_engine_stop_page_scripts(v->engine)) return false;
    v->script_prompt.id = 0;
    return true;
}

bool tilefinch_view_script_event(TilefinchView *v, TilefinchScriptEvent event)
{
    if (!active(v)) return false;
    switch (event) {
    case TILEFINCH_SCRIPT_RESCUED: return browser_engine_page_memory_rescued(v->engine);
    case TILEFINCH_SCRIPT_MEMORY_STOP: return browser_engine_page_scripts_stopped_for_memory(v->engine);
    case TILEFINCH_SCRIPT_RECOVERY_DUE: return browser_engine_page_memory_recovery_due(v->engine);
    case TILEFINCH_SCRIPT_TAKE_RETIRED: return browser_engine_take_page_memory_retirement(v->engine);
    case TILEFINCH_SCRIPT_TAKE_MEDIA_STOP: return browser_engine_take_media_room_scripts_stopped(v->engine);
    default: return false;
    }
}

void tilefinch_view_script_policy(TilefinchView *v, ScriptHeavyPolicy policy,
                                   ScriptHeavyPolicyResolver resolver, void *user)
{
    if (!active(v) || (unsigned)policy > SCRIPT_HEAVY_POLICY_REFUSE) return;
    browser_engine_set_heavy_page_policy(v->engine, policy);
    browser_engine_set_heavy_page_resolver(v->engine, resolver, user);
}

bool tilefinch_view_script_cost(TilefinchView *v, ScriptHeavyState *state, NavigationHeavyFrames *frames)
{
    if (!active(v) || !state || !browser_engine_heavy_page(v->engine, state)) return false;
    if (frames && !browser_engine_heavy_frames(v->engine, frames)) *frames = (NavigationHeavyFrames){0};
    return true;
}

uint64_t tilefinch_view_script_prompt(TilefinchView *v, bool frames)
{
    if (!active(v) || next_request > UINT64_MAX - 2) return 0;
    /* Reserve the low bit for the recipient without retaining a frame handle. */
    next_request++;
    if ((next_request & 1u) != frames) next_request++;
    v->script_prompt = browser_native_request(v->engine, next_request);
    return v->script_prompt.id;
}

bool tilefinch_view_answer_scripts(TilefinchView *v, uint64_t id, bool frames, bool allow)
{
    return active(v) && (id & 1u) == frames
        && browser_native_scripts(v->engine, &v->script_prompt, id, frames, allow);
}

static bool resolve_reading_style(BrowserEngine *engine, const char *url, void *opaque)
{
    TilefinchView *v = opaque;
    BrowserReadingStyle style = {0};
    return v->reading_resolver && v->reading_resolver(url, &style, v->reading_user)
        && style.mode == BROWSER_READING_BASIC && browser_engine_set_reading_style(engine, &style, true);
}

void tilefinch_view_reading_resolver(TilefinchView *v, TilefinchReadingResolver resolver, void *user)
{
    if (!active(v)) return;
    v->reading_resolver = resolver;
    v->reading_user = resolver ? user : NULL;
    browser_engine_set_basic_history_style(v->engine, resolver ? resolve_reading_style : NULL,
                                          resolver ? v : NULL);
}

void tilefinch_view_set_reader_candidate(TilefinchView *v, bool enabled)
{
    if (active(v)) browser_engine_set_reader_candidate_mode(v->engine, enabled);
}

bool tilefinch_view_reading_style(TilefinchView *v, TilefinchStyleAction action,
                                  const BrowserReadingStyle *style, ReaderDocumentAnalysis *analysis)
{
    if (!active(v)) return false;
    if (!style) return action == TILEFINCH_STYLE_STAGE && browser_engine_set_user_css(v->engine, "", 0);
    if ((unsigned)style->mode > BROWSER_READING_READER) return false;
    if (action == TILEFINCH_STYLE_ACTIVATE)
        return browser_engine_change_reading_mode(v->engine, style, analysis);
    return (action == TILEFINCH_STYLE_STAGE || action == TILEFINCH_STYLE_RELAYOUT)
        && browser_engine_set_reading_style(v->engine, style, action == TILEFINCH_STYLE_RELAYOUT);
}

bool tilefinch_view_reading_analysis(TilefinchView *v, TilefinchReadingAction action,
                                     ReaderDocumentAnalysis *analysis)
{
    if (!active(v) || !analysis) return false;
    switch (action) {
    case TILEFINCH_READING_INSPECT: return browser_engine_reader_analysis(v->engine, analysis);
    case TILEFINCH_READING_ANALYZE: return browser_engine_analyze_reader(v->engine, analysis);
    case TILEFINCH_READING_PREPARE: return browser_engine_prepare_reader(v->engine, analysis);
    case TILEFINCH_BASIC_PREPARE: return browser_engine_prepare_basic_view(v->engine, analysis);
    default: return false;
    }
}

BrowserBasicViewRecovery tilefinch_view_recover_basic(TilefinchView *v, ReaderDocumentAnalysis *a)
{
    return active(v) && a ? browser_engine_prepare_basic_view_recovery(v->engine, a)
                          : BROWSER_BASIC_VIEW_RECOVERY_NONE;
}

BrowserBlankReaderRecovery tilefinch_view_recover_reader(TilefinchView *v, ReaderDocumentAnalysis *a)
{
    return active(v) && a ? browser_engine_prepare_blank_reader_recovery(v->engine, a)
                          : BROWSER_BLANK_READER_RECOVERY_NONE;
}

bool tilefinch_view_prepare_reclaim(TilefinchView *v, size_t target)
{
    if (!active(v)) return false;
    browser_engine_prepare_optional_memory_reclaim(v->engine, target, &v->reclaim);
    return browser_engine_optional_memory_reclaim_pending(&v->reclaim);
}

bool tilefinch_view_reclaim_pending(const TilefinchView *v)
{
    return active(v) && browser_engine_optional_memory_reclaim_pending(&v->reclaim);
}

bool tilefinch_view_pump_reclaim(TilefinchView *v, TilefinchReclaimProgress *progress)
{
    if (!active(v)) return false;
    bool done = browser_engine_pump_optional_memory_reclaim(v->engine, &v->reclaim);
    if (progress) *progress = (TilefinchReclaimProgress){v->reclaim.reclaimed,
        v->reclaim.target_remaining_bytes, (unsigned)v->reclaim.phase};
    return done;
}

bool tilefinch_view_reclaim_now(TilefinchView *v, BrowserOptionalMemoryReclaim *out)
{
    return active(v) && out && browser_engine_reclaim_optional_memory(v->engine, out);
}

void tilefinch_view_reap_workers(TilefinchView *v)
{
    if (active(v)) (void)browser_engine_maintain_background_workers(v->engine);
}



bool tilefinch_view_web_fonts(TilefinchView *v, WebFontMode mode, WebFontMode *effective)
{
    if (!active(v)) return false;
    bool applied = browser_engine_set_web_font_mode(v->engine, mode);
    if (effective) *effective = browser_engine_config(v->engine)->resources.web_font_mode;
    return applied;
}

bool tilefinch_view_prepare_fonts(TilefinchView *v, TilefinchFontStep step, const char *url)
{
    if (!active(v)) return false;
    switch (step) {
    case TILEFINCH_FONT_HOME: return browser_engine_prepare_native_home_font(v->engine);
    case TILEFINCH_FONT_READY: return browser_engine_baseline_fonts_ready(v->engine);
    case TILEFINCH_FONT_PUMP:
        (void)browser_engine_pump_baseline_fonts(v->engine);
        return browser_engine_baseline_fonts_ready(v->engine);
    case TILEFINCH_FONT_NAVIGATION:
        return url && site_adapter_navigation_requires_stable_typography("GET", url)
            && browser_engine_prepare_navigation_fonts(v->engine, "GET", url);
    default: return false;
    }
}

TilefinchChromeFonts tilefinch_view_chrome_fonts(TilefinchView *v, bool metric_bold)
{
    if (!active(v)) return (TilefinchChromeFonts){0};
    const FontFace *regular = browser_engine_font_face(v->engine, FONT_SANS);
    if (!regular) regular = browser_engine_native_home_font(v->engine);
    return (TilefinchChromeFonts){regular, browser_engine_font_face_variant(
        v->engine, metric_bold ? FONT_METRIC_SANS : FONT_SANS, false, true)};
}

uint16_t tilefinch_view_glyph_scripts(TilefinchView *v, const DocumentGlyphCensus **census)
{
    if (census) *census = active(v) ? browser_engine_glyph_census(v->engine) : NULL;
    return active(v) ? browser_engine_glyph_script_mask(v->engine) : 0;
}

bool tilefinch_view_glyph_update(TilefinchView *v, TilefinchGlyphEvent event)
{
    if (!active(v)) return false;
    switch (event) {
    case TILEFINCH_GLYPH_ATTACH: return browser_engine_optional_glyphs_updated(v->engine);
    case TILEFINCH_GLYPH_PAYLOAD: return browser_engine_optional_glyph_payloads_ready(v->engine);
    case TILEFINCH_GLYPH_TAKE_REPAINT: return browser_engine_take_optional_glyph_repaint(v->engine);
    default: return false;
    }
}

bool tilefinch_view_visibility(TilefinchView *v, TilefinchPageVisibility visibility)
{
    if (!active(v) || (unsigned)visibility > TILEFINCH_PAGE_SUSPEND) return false;
    if (visibility == TILEFINCH_PAGE_SUSPEND) browser_engine_cancel_idle_work(v->engine);
    bool ok = browser_engine_set_page_visibility(v->engine, visibility == TILEFINCH_PAGE_VISIBLE);
    if (visibility == TILEFINCH_PAGE_SUSPEND) browser_engine_suspend_page_presentations(v->engine);
    return ok;
}

bool tilefinch_view_gamepad_available(TilefinchView *v)
{
    return active(v) && browser_engine_page_gamepad_available(v->engine);
}

bool tilefinch_view_take_controls_notice(TilefinchView *v)
{
    return active(v) && browser_engine_take_page_controls_notice(v->engine);
}

bool tilefinch_view_page_controls_requested(const TilefinchView *v)
{
    return active(v) && browser_engine_page_controls_requested(v->engine);
}

bool tilefinch_view_publish_gamepad(TilefinchView *v, const TilefinchGamepadState *state)
{
    return active(v) && state && browser_engine_set_gamepad_state(v->engine, state);
}

bool tilefinch_view_fullscreen(TilefinchView *v)
{
    return active(v) && browser_engine_page_fullscreen_active(v->engine);
}

bool tilefinch_view_leave_fullscreen(TilefinchView *v)
{
    return active(v) && browser_engine_exit_page_fullscreen(v->engine);
}

bool tilefinch_view_frame_delay(TilefinchView *v, unsigned *delay_ms)
{
    return active(v) && delay_ms && browser_engine_frame_clock_delay_ms(v->engine, delay_ms);
}

bool tilefinch_view_pump_images(TilefinchView *v, bool *changed)
{
    if (changed) *changed = false;
    return active(v) && browser_engine_run_deferred_image_work(v->engine, changed);
}

bool tilefinch_view_visible_focus(TilefinchView *v, TilefinchFocusRect *out)
{
    if (!active(v) || !out) return false;
    ViewportContext viewport;
    int scroll, x, y, w, h;
    if (!browser_engine_viewport(v->engine, &viewport)
        || !browser_engine_current_entry(v->engine, NULL, 0, &scroll)
        || !browser_engine_focus_indicator_rect(v->engine, &x, &y, &w, &h)) return false;
    /* The incumbent pixels have not scrolled yet. Offscreen targets are
       published by the normal reveal/render path, not the early overlay. */
    int64_t top = (int64_t)y - scroll;
    if (top < 0 || top + h > viewport.css_height || top > INT_MAX) return false;
    *out = (TilefinchFocusRect){viewport_css_to_device(&viewport, x),
        viewport_css_to_device(&viewport, (int)top), viewport_css_to_device(&viewport, w),
        viewport_css_to_device(&viewport, h)};
    return true;
}

bool tilefinch_view_completion(TilefinchView *v, TilefinchCompletionStep step, int value)
{
    if (!active(v)) return false;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    /* These steps paint the frame at once. */
    if (browser_engine_frame_held(v->engine) && (step == TILEFINCH_COMPLETION_SCROLL
        || step == TILEFINCH_COMPLETION_RASTER || step == TILEFINCH_PRESS_PREVIEW)) return false;
#endif
    switch (step) {
    case TILEFINCH_COMPLETION_RUNNING: return browser_engine_layout_completion_running(v->engine);
    case TILEFINCH_COMPLETION_PENDING: return browser_engine_completion_frame_pending(v->engine);
    case TILEFINCH_COMPLETION_SCROLL:
        return (value == -1 || value == 1) && browser_engine_completion_scroll_page(v->engine, value);
    case TILEFINCH_COMPLETION_RASTER: return browser_engine_completion_raster_step(v->engine, !!value);
    case TILEFINCH_PRESS_PREVIEW: return browser_engine_preview_page_presses(v->engine, value);
    default: return false;
    }
}

bool tilefinch_view_materialize_canvas(TilefinchView *v)
{
    return active(v) && browser_engine_canvas_materialize(v->engine);
}

#ifdef TILEFINCH_DEVICE_VIEW
#include "tilefinch/browser_services.h"
#include "tilefinch/display_device.h"
#include "tilefinch/canvas_ge_presenter.h"

bool tilefinch_view_seed_replay(TilefinchView *v, char *error, size_t capacity)
{
    return active(v) && browser_engine_replay_seed(v->engine, error, capacity);
}

bool tilefinch_view_clear_display(TilefinchView *v, uint16_t background)
{
    return active(v) && browser_engine_fill_frame(v->engine, background);
}

bool tilefinch_view_render_initial(TilefinchView *v)
{
    return active(v) && browser_engine_render_frame(v->engine, NULL);
}

int tilefinch_view_publish_canvas(TilefinchView *v, CanvasGePresenter *presenter,
        const uint16_t *frame, uint16_t *back, size_t stride, unsigned width,
        unsigned top, unsigned end, bool owner)
{
    if (!presenter || (v && !active(v))) return CANVAS_GE_PRESENT_REFUSE;
    if (v) canvas_ge_presenter_set_page(presenter, browser_engine_document_id(v->engine));
    return canvas_ge_presenter_publish(presenter, v ? browser_engine_render_shell(v->engine) : NULL,
                                       frame, back, stride, width, top, end, owner);
}
#endif

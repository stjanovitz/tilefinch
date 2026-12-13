/* Page load, reader presentation, session persistence, and profile-backed
 * document pages for the PSP browser. The built-in start surface is native
 * chrome and never comes through this generator.
 */
#include "psp_app_validation.h"

static BrowserReadingStyle psp_reading_style(
    const PspUiState *ui, const TilefinchSettings *profile, BrowserReadingMode mode,
    const char *url, unsigned font_percent)
{
    return (BrowserReadingStyle){
        .mode = mode, .url = url, .font_percent = font_percent,
        .normal_zoom = ui->page_zoom_percent, .serif = ui->reader_font_serif,
        .cosmetic = profile != NULL && url != NULL
            && tilefinch_settings_content_blocker_mode(profile) != CONTENT_BLOCKER_OFF
            && tilefinch_settings_content_blocker_cosmetic_hiding(profile)
            && !tilefinch_settings_content_blocker_site_allowed(profile, url),
        .hide_cookie_banner = tilefinch_settings_cookie_banner_hidden(profile, url)
    };
}

bool psp_set_presentation_css(
    TilefinchView *view, const PspUiState *ui,
    const TilefinchSettings *profile, bool reader_mode,
    const char *url, unsigned font_percent, bool relayout)
{
    BrowserReadingMode mode = !reader_mode ? BROWSER_READING_NORMAL
        : ui->basic_mode ? BROWSER_READING_BASIC : BROWSER_READING_READER;
    BrowserReadingStyle style = psp_reading_style(ui, profile, mode, url, font_percent);
    return tilefinch_view_reading_style(view, relayout ? TILEFINCH_STYLE_RELAYOUT
        : TILEFINCH_STYLE_STAGE, &style, NULL);
}

bool psp_app_change_reader(PspApp *app, const char *url, unsigned percent, bool enable)
{
    BrowserReadingStyle style = psp_reading_style(
        &app->process->presentation.ui, app->browser->profile,
        enable ? BROWSER_READING_READER : BROWSER_READING_NORMAL, url, percent);
    return tilefinch_view_reading_style(app->browser->view, TILEFINCH_STYLE_ACTIVATE, &style, NULL);
}

void psp_leave_reader_for_navigation(
    TilefinchView *view, PspUiState *ui, const TilefinchSettings *profile,
    const char *url)
{
    tilefinch_view_set_reader_candidate(view, false);
    unsigned global_percent = tilefinch_settings_page_font_percent(profile);
    psp_reader_mark_left(ui);
    ui->basic_mode = false;
    ui->page_font_percent = global_percent;
    if (!psp_set_presentation_css(
            view, ui, profile, false, url, global_percent, false)) {
        /* Never let a page-specific reader sheet leak into the next origin.
           Removing all user CSS is the allocation-free safe fallback. */
        (void) tilefinch_view_reading_style(view, TILEFINCH_STYLE_STAGE, NULL, NULL);
    }
}

bool psp_app_set_basic_view(PspApp *app, const char *url, bool enable,
                            bool *page_dirty, ReaderDocumentAnalysis *analysis)
{
    TilefinchView *view = app->browser->view;
    TilefinchSettings *profile = app->browser->profile;
    PspUiState *ui = &app->process->presentation.ui;
    unsigned percent = tilefinch_settings_page_font_percent(profile);
    BrowserReadingStyle style = psp_reading_style(ui, profile,
        enable ? BROWSER_READING_BASIC : BROWSER_READING_NORMAL, url, percent);
    if (!tilefinch_view_reading_style(view, TILEFINCH_STYLE_ACTIVATE, &style, analysis)) return false;
    ui->basic_mode = enable;
    ui->reader_mode = false;
    ui->page_font_percent = percent;
    tilefinch_view_set_reader_candidate(view, false);
    (void) psp_engine_views_refresh(app->views, app->browser->view);
    if (page_dirty != NULL) *page_dirty = true;
    return true;
}

bool psp_app_restore_basic_history_style(
    const char *url, BrowserReadingStyle *style, void *opaque)
{
    const PspApp *app = opaque;
    const TilefinchSettings *profile = app->browser->profile;
    *style = psp_reading_style(&app->process->presentation.ui,
        profile, BROWSER_READING_BASIC, url, tilefinch_settings_page_font_percent(profile));
    return true;
}

bool psp_reader_navigation_prepare(
    TilefinchView *view, PspUiState *ui, const TilefinchSettings *profile,
    PspReaderNavigation *reader, const char *url)
{
    if (view == NULL || ui == NULL || profile == NULL
        || reader == NULL || url == NULL
        || !psp_reader_carries_to_navigation(ui)
        || reader->pending) {
        return false;
    }
    unsigned destination_percent =
        tilefinch_settings_page_font_percent(profile);
    if (ui->remember_reader_site_scale) {
        (void) tilefinch_settings_reader_site_font_percent(
            profile, url, &destination_percent);
    }
    PspReaderNavigation prepared = {
        .pending = true,
        .incumbent_percent = ui->page_font_percent,
        .destination_percent = destination_percent
    };
    /* Set, rather than apply, the destination sheet. The incumbent pixels
       stay immutable while the candidate is loading, while the candidate's
       very first stylesheet build sees Reader CSS and avoids doing a full
       author layout only to throw it away. */
    if (!psp_set_presentation_css(
            view, ui, profile, true, url,
            destination_percent, false)) {
        return false;
    }
    tilefinch_view_set_reader_candidate(view, true);
    *reader = prepared;
    ui->page_font_percent = destination_percent;
    return true;
}

void psp_reader_navigation_finish(
    TilefinchView *view, PspUiState *ui, const TilefinchSettings *profile,
    PspReaderNavigation *reader, const char *current_url,
    bool succeeded)
{
    if (view == NULL || ui == NULL || profile == NULL
        || reader == NULL || !reader->pending) {
        return;
    }
    if (succeeded) {
        psp_reader_mark_engaged(ui, false);
        ui->page_font_percent = reader->destination_percent;
    } else {
        const char *incumbent_url =
            current_url == NULL ? ui->url : current_url;
        psp_reader_mark_engaged(ui, false);
        ui->page_font_percent = reader->incumbent_percent;
        /* Candidate failure leaves the incumbent page and its already-drawn
           Reader layout intact. Restore only the configured sheet so the
           next rebuild or navigation cannot inherit the failed target's
           site adapter. */
        if (!psp_set_presentation_css(
                view, ui, profile, true, incumbent_url,
                reader->incumbent_percent, false)) {
            (void) tilefinch_view_reading_style(view, TILEFINCH_STYLE_STAGE, NULL, NULL);
            psp_reader_mark_left(ui);
            ui->basic_mode = false;
            ui->page_font_percent =
                tilefinch_settings_page_font_percent(profile);
        }
    }
    *reader = (PspReaderNavigation) {0};
}

/* Failure-only diagnostics must not inflate the already-ratcheted controller
   loop on Allegrex. Keep this out of main even under whole-TU optimization. */
__attribute__((noinline))
void psp_report_job_failure(
    const char *kind, const char *checkpoint, int status, long http_status,
    const char *error)
{
    printf("tilefinch-job-failure: kind=%s status=%d http=%ld "
           "error=\"%.300s\" system-free=%d system-largest=%d\n",
           kind == NULL ? "unknown" : kind, status, http_status,
           error == NULL ? "" : error,
           sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize());
    if (checkpoint != NULL) psp_log_checkpoint(checkpoint);
}

/* Opening in Basic view by default and "Try full page"
   (browser_policy.h): one state for the browser, moved by every
   navigation start below and by the commit and failure handlers. */
static BrowserBasicDefault browser_basic_default_state_storage;

BrowserBasicDefault *psp_app_basic_default(void)
{
    return &browser_basic_default_state_storage;
}

bool psp_begin_page_load(PspBrowserResources *browser, PspUiState *ui,
                                const TilefinchSettings *profile,
                                const uint16_t *frame,
                                PspTextInputService *text_input,
                                const char *url, bool record_history,
                                size_t maximum_bytes, long timeout_ms)
{
    (void) tilefinch_view_site_option(
        browser->view, url, TILEFINCH_SITE_COOKIES, tilefinch_settings_third_party_cookie_site_allowed(profile, url));
    if (!tilefinch_view_begin_policy(browser->view, psp_app_basic_default(), url, "GET")) {
        psp_ui_show_status(ui, "JAVASCRIPT POLICY UNAVAILABLE", 240);
        return false;
    }
    psp_leave_reader_for_navigation(browser->view, ui, profile, url);
    /* The destination belongs to chrome as soon as the user accepts it.
       Candidate navigation still preserves the incumbent page pixels and
       history until commit, but leaving its old URL in the omnibar makes the
       browser look as though it ignored the request. */
    psp_ui_set_navigation_target(ui, url);
    psp_ui_set_loading(ui, true, -1);
    psp_ui_show_loading_status(ui, TILEFINCH_NAVIGATION_PHASE_CONNECTING, 120);
    psp_navigation_cooperate_begin(ui, frame, browser->view);
    psp_text_input_before_navigation(text_input);
    /* The loading surface is already visible while the provider's bounded
       trusted-face set is prepared. Rebind chrome once here as metric bold
       may have become available. Navigation through a page control can
       instead prepare these faces after its first provider transport turn. */
    if (tilefinch_view_prepare_fonts(browser->view, TILEFINCH_FONT_NAVIGATION, url)) {
        TilefinchChromeFonts fonts = tilefinch_view_chrome_fonts(browser->view, true);
        psp_presentation_rebind_chrome_fonts(fonts.regular, fonts.bold, ui->browser_ui_scale);
        psp_report_chrome_glyph_preload();
    }
    bool started = tilefinch_view_begin_load(browser->view, (TilefinchLoad){
        .url = url, .maximum_bytes = maximum_bytes, .timeout_ms = timeout_ms,
        .record_history = record_history}) == TILEFINCH_NAV_LOADING;
    if (!started) {
        tilefinch_view_abandon_policy(browser->view, psp_app_basic_default());
        (void) psp_write_failure_report(
            "navigation-start", tilefinch_view_error(browser->view), url,
            0, 0);
        psp_report_job_failure(
            "navigation-url-start", "interactive-navigation-start-failed",
            -1, 0, tilefinch_view_error(browser->view));
        psp_navigation_cooperate_end("interactive-start-failed");
        psp_ui_set_loading(ui, false, 0);
        psp_ui_show_status(ui, tilefinch_view_error(browser->view), 300);
    }
    return started;
}

bool psp_open_keyboard_for_late_script_focus(PspApp *app)
{
    PspInteractiveState *interactive = app->interactive;
    if (interactive->script_text_focus_deadline_us == 0) return false;
    if ((uint64_t) sceKernelGetSystemTimeWide()
            > interactive->script_text_focus_deadline_us
        || app->process->presentation.ui.screen != PSP_UI_SCREEN_PAGE) {
        interactive->script_text_focus_deadline_us = 0;
        return false;
    }
    if (tilefinch_view_work(app->browser->view, TILEFINCH_WORK_LOADING)
        || !tilefinch_view_field(app->browser->view, TILEFINCH_FIELD_LATE, NULL)) return false;
    interactive->script_text_focus_deadline_us = 0;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    printf("tilefinch-script-text-focus: adopted=1\n");
#endif
    (void) psp_engine_views_refresh(app->views, app->browser->view);
    /* This keyboard does not submit: no activation follows it. */
    if (psp_replace_focused_text(
            app->browser->view, app->views->frame, &app->process->presentation.ui,
            &app->process->text_input, false, NULL))
        (void) psp_engine_views_refresh(app->views, app->browser->view);
    interactive->previous_buttons = 0;
    return true;
}

bool psp_replace_focused_text(
    TilefinchView *view, const uint16_t *frame, PspUiState *ui,
    PspTextInputService *text_input, bool voice_requested,
    bool *submit_requested)
{
    if (submit_requested != NULL) *submit_requested = false;
    TilefinchField text_info;
    if (!tilefinch_view_field(view, TILEFINCH_FIELD_CURRENT, &text_info)
        || (voice_requested && !text_info.voice_allowed)) {
        if (voice_requested)
            psp_ui_show_status(ui, "VOICE UNAVAILABLE FOR THIS FIELD", 180);
        return false;
    }
    char current[PSP_TEXT_INPUT_CAPACITY + 1] = {0};
    char replacement[PSP_TEXT_INPUT_CAPACITY + 1] = {0};
    if (!tilefinch_view_field_value(view, &text_info, current, sizeof(current))) {
        psp_ui_show_status(ui, "FIELD IS NO LONGER AVAILABLE", 180);
        return false;
    }
    PspTextInputRequest request = {
        .description = "ENTER TEXT",
        .initial = current,
        .keyboard_url_mode = text_info.keyboard_url_mode,
        .allow_submit = !text_info.multiline
    };
    bool requested_submit = false;
    bool accepted = voice_requested
        ? psp_text_input_request_voice(
              text_input, frame, ui, &request,
              replacement, sizeof(replacement))
        : psp_text_input_request_with_submit(
              text_input, frame, ui, &request,
              replacement, sizeof(replacement), &requested_submit);
    if (!accepted || !tilefinch_view_commit_field(
            view, &text_info, replacement, strlen(replacement), requested_submit,
            voice_requested ? NULL : submit_requested)) return false;
    if (!submit_requested || !*submit_requested) {
        psp_ui_show_status(
            ui,
            request.allow_submit
                ? "TEXT UPDATED - START ENTER"
                : "TEXT UPDATED",
            120);
    }
    return true;
}

bool psp_run_initial_page_load(
    PspBrowserResources *browser, PspUiState *ui, const uint16_t *frame,
    const char *url, size_t maximum_bytes, long timeout_ms,
    const char *argv0, bool dump_provisional, bool *stopped)
{
    if (stopped != NULL) *stopped = false;
    psp_ui_set_loading(ui, true, -1);
    psp_ui_show_loading_status(ui, TILEFINCH_NAVIGATION_PHASE_CONNECTING, 600);
    psp_navigation_cooperate_begin(ui, frame, browser->view);
    if (tilefinch_view_begin_load(browser->view, (TilefinchLoad){
            .url = url, .maximum_bytes = maximum_bytes, .timeout_ms = timeout_ms,
            .record_history = true}) != TILEFINCH_NAV_LOADING) {
        psp_navigation_cooperate_end("initial-start-failed");
        return false;
    }
    uint64_t started_us = (uint64_t) sceKernelGetSystemTimeWide();
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    uint64_t fetch_wait_started = 0;
    fetch_sync_wait_totals(&fetch_wait_started, NULL);
#endif
    PspNavigationWatchdog watchdog;
    psp_navigation_watchdog_start(&watchdog, started_us, 0);
    /* A page dialog's open time is not a stall; and the Circle that
       dismissed one, still held, is not a cancel. */
    uint64_t dialog_open_us = psp_page_dialog_open_us();
    bool circle_released = true;
    TilefinchNavigation status = TILEFINCH_NAV_LOADING;
    bool provisional_dump_attempted = false;
    bool provisional_dumped = false;
    bool user_cancelled = false;
    size_t pump_boundaries = 0;
    while (status == TILEFINCH_NAV_LOADING) {
        psp_log_heartbeat();
        SceCtrlData pad = {0};
        bool sampled = sceCtrlPeekBufferPositive(&pad, 1) > 0;
        if (!sampled || (pad.Buttons & PSP_CTRL_CIRCLE) == 0)
            circle_released = true;
        if (sampled && circle_released
            && (pad.Buttons & PSP_CTRL_CIRCLE) != 0) {
            user_cancelled = true;
            status = tilefinch_view_stop_navigation(browser->view, "cancelled from PSP browser UI");
        } else {
            status = tilefinch_view_pump_navigation(browser->view, &pump_boundaries);
            if (status == TILEFINCH_NAV_CANCELLED) user_cancelled = true;
            if (status == TILEFINCH_NAV_LOADING && psp_navigation_cancel_requested()) {
                user_cancelled = true;
                status = tilefinch_view_stop_navigation(browser->view, "cancelled from PSP browser UI");
            }
        }
        if (PSP_VALIDATION_KNOB(dump_provisional)
            && !provisional_dump_attempted) {
            TilefinchPreview provisional = {0};
            if (tilefinch_view_preview(browser->view, &provisional)) {
                provisional_dump_attempted = true;
                uint32_t dump_operation =
                    psp_log_operation_begin("provisional-frame-dump");
                provisional_dumped = psp_dump_frame_named(
                    argv0, "frame-provisional.ppm",
                    provisional.pixels, provisional.pixel_count);
                printf(
                    "tilefinch-psp-script: provisional-frame-dumped=%d "
                    "y=%d/%d content-end=%d\n",
                    provisional_dumped ? 1 : 0, provisional.scroll_y,
                    provisional.maximum_scroll_y,
                    provisional.content_end_y);
                psp_log_operation_end(
                    dump_operation, "provisional-frame-dump",
                    provisional_dumped ? "ok" : "failed");
            }
        }
        TilefinchLoadProgress metrics = {0};
        (void) tilefinch_view_navigation_progress(browser->view, &metrics);
        psp_ui_set_loading(
            ui, true, (int) metrics.per_mille);
        if (status == TILEFINCH_NAV_LOADING)
            psp_ui_follow_loading_phase(
                ui, metrics.phase,
                !metrics.preview_presented);
        uint64_t now_us = (uint64_t) sceKernelGetSystemTimeWide();
        if (psp_page_dialog_open_us() != dialog_open_us) {
            psp_navigation_watchdog_pause(
                &watchdog, psp_page_dialog_open_us() - dialog_open_us);
            dialog_open_us = psp_page_dialog_open_us();
            circle_released = false;
        }
        if (status == TILEFINCH_NAV_LOADING)
            status = tilefinch_view_supervise_navigation(browser->view, &watchdog, now_us,
                metrics.transport_units + metrics.parser_units);
    }
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    psp_vprobe_initial_navigation(browser->view, status, fetch_wait_started);
#endif
    if (dump_provisional && !provisional_dump_attempted) {
        printf("tilefinch-psp-script: provisional-frame-dumped=0 "
               "reason=unavailable\n");
    }
    psp_ui_set_loading(
        ui, false,
        status == TILEFINCH_NAV_SUCCEEDED ? 1000 : 0);
    TilefinchBlockNotice bot_wall;
    if (status == TILEFINCH_NAV_SUCCEEDED
        && tilefinch_view_block_notice(browser->view, &bot_wall))
        (void) psp_ui_show_site_blocked_status(ui, bot_wall.site, 480);
    if (status == TILEFINCH_NAV_FAILED) {
        char visible_error[PSP_UI_STATUS_CAPACITY];
        TilefinchTlsGuidance tls_guidance = TILEFINCH_TLS_GUIDANCE_NONE;
        TilefinchLoadOutcome failure = tilefinch_view_load_outcome(browser->view);
        const char *visible_detail = psp_user_visible_error(
            tilefinch_view_error(browser->view),
            failure.tls_result,
            failure.tls_available,
            failure.tls_failed,
            &tls_guidance, visible_error, sizeof(visible_error));
        if (tls_guidance == TILEFINCH_TLS_GUIDANCE_NONE) {
            /* The engine's sentence stays in the failure report. */
            unsigned code = failure.reason;
            snprintf(visible_error, sizeof(visible_error), "%s\n%s",
                     psp_ui_failure_headline(code),
                     psp_ui_failure_next_step(code));
            psp_ui_show_status(ui, visible_error, 300);
        }
        else
            psp_ui_show_tls_status(
                ui, visible_detail, tls_guidance, 300);
    }
    if (stopped != NULL)
        *stopped = user_cancelled;
    psp_navigation_cooperate_end("initial");
    return status == TILEFINCH_NAV_SUCCEEDED;
}

void psp_report_chrome_glyph_preload(void)
{
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    PspUiChromeGlyphPreload preload = psp_ui_chrome_glyph_preload();
    printf("tilefinch-chrome-glyphs: preloaded=%u scale=%u elapsed=%lluus\n",
           preload.glyphs, preload.scale,
           (unsigned long long) preload.elapsed_us);
#endif
}

bool psp_site_data_load(
    TilefinchView *view, const char *path, TilefinchSnapshotKind kind,
    size_t cache_bytes, bool *unread)
{
    TilefinchSnapshotResult result = tilefinch_view_load_snapshot(view, path, kind, cache_bytes);
    *unread = result.unread;
    if (!result.ok && !result.missing)
        printf("tilefinch-site-data: load=%s path=%s\n", result.message, path);
    return result.ok;
}

bool psp_site_data_save(
    TilefinchView *view, const char *path, TilefinchSnapshotKind kind,
    size_t cache_bytes)
{
    TilefinchSnapshotResult result = tilefinch_view_save_snapshot(view, path, kind, cache_bytes);
    if (!result.ok)
        printf("tilefinch-site-data: save=%s path=%s\n", result.message, path);
    return result.ok;
}

void psp_report_budget_counters(const Budget *budget,
                                       const char *phase)
{
    if (budget == NULL) return;
    printf("tilefinch-budget: phase=%s current=%zu peak=%zu limit=%zu "
           "allocs=%zu frees=%zu failures=%zu external=%zu/%zu\n",
           phase == NULL ? "unknown" : phase,
           budget->current, budget->peak, budget->limit,
           budget->allocation_count, budget->free_count,
           budget->failure_count, budget->external_reserved,
           budget->external_reserved_peak);
    for (size_t index = 0; index < BUDGET_CATEGORY_COUNT; index++) {
        const BudgetCategoryStats *stats = &budget->categories[index];
        printf("tilefinch-budget-category: phase=%s name=%s current=%zu "
               "peak=%zu active=%zu allocs=%zu frees=%zu\n",
               phase == NULL ? "unknown" : phase,
               budget_category_name((BudgetCategory) index),
               stats->current, stats->peak, stats->active_allocations,
               stats->allocation_count, stats->free_count);
    }
}

void psp_profile_record_current(
    TilefinchSettings *profile, PspProfileStore *store,
    TilefinchView *page, uint64_t now_us)
{
    TilefinchEntryText entry;
    if (!tilefinch_view_entry_text(page, &entry)
        || strncmp(entry.url, "tilefinch://", 12u) == 0
        || psp_ui_internal_url(entry.url))
        return;
    if (tilefinch_settings_record_history(
            profile, entry.url, entry.title))
        psp_profile_store_mark_dirty(store, now_us);
}


bool psp_profile_open_page_history(
    PspBrowserResources *browser, PspUiState *ui, TilefinchSettings *profile,
    PspProfilePageKind kind, bool record_history)
{
    if (kind == PSP_PROFILE_PAGE_NONE) return false;
    TilefinchSettingsDocument doc = {0};
    if (!tilefinch_settings_document(profile, kind == PSP_PROFILE_PAGE_HOMEPAGE
            ? TILEFINCH_SETTINGS_HOME : kind == PSP_PROFILE_PAGE_HISTORY
            ? TILEFINCH_SETTINGS_HISTORY : TILEFINCH_SETTINGS_BOOKMARKS, &doc)) return false;
    psp_leave_reader_for_navigation(browser->view, ui, profile, doc.url);
    bool loaded = tilefinch_view_commit_local_html(
        browser->view, doc.url, doc.html, doc.length, record_history, false);
    tilefinch_settings_release_document(profile, &doc);
    if (loaded) loaded = tilefinch_view_refresh_page(browser->view, true);
    psp_sync_ui(ui, browser->view, profile);
    return loaded;
}

bool psp_profile_open_page(
    PspBrowserResources *browser, PspUiState *ui, TilefinchSettings *profile,
    PspProfilePageKind kind)
{
    return psp_profile_open_page_history(
        browser, ui, profile, kind, true);
}

/* Page tools -> Reader: enter or leave the extracted Reader presentation for the current page. */
__attribute__((noinline))
void psp_app_toggle_reader(
    PspApp *app, PspAppFrameState *frame)
{
    TilefinchSettings *profile = app->browser->profile;
    char reader_buffer[TILEFINCH_URL_CAPACITY];
    const char *reader_url = tilefinch_view_current_url(
        app->browser->view, reader_buffer, sizeof(reader_buffer));
    if (app->process->presentation.ui.basic_mode) {
        psp_ui_show_status(
            &app->process->presentation.ui,
            "TURN BASIC VIEW OFF BEFORE READER", 180);
        return;
    }
    bool enable = !app->process->presentation.ui.reader_mode;
    unsigned target_percent = tilefinch_settings_page_font_percent(profile);
    if (enable && app->process->presentation.ui.remember_reader_site_scale) {
        (void) tilefinch_settings_reader_site_font_percent(
            profile, reader_url, &target_percent);
    }
    if (psp_app_change_reader(app, reader_url, target_percent, enable)) {
        /* A user's Reader is sticky; turning it off also ends an
           automatically engaged one. */
        if (enable) {
            psp_reader_mark_engaged(
                &app->process->presentation.ui, false);
        } else {
            psp_reader_mark_left(&app->process->presentation.ui);
        }
        app->process->presentation.ui.basic_mode = false;
        tilefinch_view_set_reader_candidate(app->browser->view, enable);
        app->process->presentation.ui.page_font_percent = target_percent;
        (void) psp_engine_views_refresh(app->views, app->browser->view);
        frame->page_dirty = true;
        psp_ui_show_status(
            &app->process->presentation.ui,
            enable ? "READER MODE ON" : "READER MODE OFF",
            180);
    } else {
        psp_ui_show_status(
            &app->process->presentation.ui, enable ? "READER MODE UNAVAILABLE"
                        : "READER MODE COULD NOT CLOSE",
            240);
    }
}

/* The notice's ordinary run, and how close to running out it is extended:
   the wall is weighed only in that last stretch. */
#define PSP_BOT_WALL_NOTICE_FRAMES 480u
#define PSP_BOT_WALL_NOTICE_RENEW_FRAMES 30u

void psp_app_bot_wall_poll(PspApp *app)
{
    if (app == NULL || app->browser == NULL || !app->browser->view)
        return;
    PspUiState *ui = &app->process->presentation.ui;
    if (ui->screen != PSP_UI_SCREEN_PAGE || ui->toast_frames == 0
        || ui->toast_frames > PSP_BOT_WALL_NOTICE_RENEW_FRAMES
        || tilefinch_view_work(app->browser->view, TILEFINCH_WORK_LOADING))
        return;
    TilefinchBlockNotice wall;
    if (tilefinch_view_block_notice(app->browser->view, &wall)
        && wall.paints_nothing)
        (void) psp_ui_keep_site_blocked_status(
            ui, wall.site, PSP_BOT_WALL_NOTICE_FRAMES);
}

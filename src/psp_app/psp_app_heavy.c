#include "psp_app_internal.h"

#include <stdio.h>
#include <string.h>

#include "tilefinch/content_blocker.h"
#include "tilefinch/browser_heavy_notice.h"
#include "tilefinch/platform.h"

/*
 * Heavy pages on the PSP frontend (docs/USER_GUIDE.md, "Heavy pages"). The
 * engine weighs each page's author script and classes it
 * (internal/include/tilefinch/script_admission.h); this file turns the class into
 * what the user sees:
 *
 * - (b) an empty app shell whose big scripts would take 15 s or more: the
 *   engine holds them and the heavy-page offer asks first, with the size
 *   and the time it may take. X runs them for this session, Triangle
 *   always for this site (profile HS record), O leaves the page as it is.
 * - (c) scripts that cannot fit even in the best case: they are refused
 *   and the recovery sheet, titled "Too heavy for the PSP", offers Basic
 *   view (unless the Basic view fallback is Off), Reader and Return.
 * - a frame on the page whose large script is held: the frame offer asks
 *   about the frame alone, with its site and its scripts' size, after the
 *   page's own notice. X starts it, O does not; neither changes the page's
 *   answer or the site's allowance.
 * - (a) a heavy page that already shows content: its scripts run in the
 *   background; a status says so once, and X stops them. If the page then
 *   runs low on memory (a script was refused memory and little is left,
 *   script_heavy_state_low_on_memory) the status offers it once more.
 *
 * Settings > Browsing & input > Heavy pages chooses Ask (the above), Run
 * (never ask) or Basic view (refuse the big scripts of (b) and (c) pages).
 */

#define PSP_HEAVY_STATUS_FRAMES 360u
#define PSP_HEAVY_SHELL_GRACE_US UINT64_C(5000000)
/* The poll runs every loop iteration for the page's whole life; weighing
   the page on one in this many is prompt enough for its notices. */
#define PSP_HEAVY_MEASURE_INTERVAL 8u

static ScriptHeavyPolicy heavy_policy_for_mode(BrowserHeavyPagesMode mode)
{
    return mode == BROWSER_HEAVY_PAGES_RUN ? SCRIPT_HEAVY_POLICY_RUN
        : mode == BROWSER_HEAVY_PAGES_BASIC ? SCRIPT_HEAVY_POLICY_REFUSE
        : SCRIPT_HEAVY_POLICY_ASK;
}

static bool heavy_site_key(const char *url, char site[CONTENT_BLOCKER_HOST_LIMIT])
{
    return url != NULL && content_blocker_site_from_url(url, site);
}

static bool heavy_session_allowed(const PspInteractiveState *interactive,
                                  const char *url)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (!heavy_site_key(url, site)) return false;
    for (size_t i = 0; i < interactive->heavy_session_site_count; i++) {
        if (strcmp(interactive->heavy_session_sites[i], site) == 0)
            return true;
    }
    return false;
}

static void heavy_session_allow(PspApp *app, const char *url)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    PspInteractiveState *interactive = app->interactive;
    if (!heavy_site_key(url, site) || heavy_session_allowed(interactive, url))
        return;
    size_t at = interactive->heavy_session_site_count;
    if (at >= PSP_HEAVY_SESSION_SITE_LIMIT) {
        /* Oldest out. */
        memmove(interactive->heavy_session_sites[0],
                interactive->heavy_session_sites[1],
                (PSP_HEAVY_SESSION_SITE_LIMIT - 1u)
                    * sizeof(interactive->heavy_session_sites[0]));
        at = PSP_HEAVY_SESSION_SITE_LIMIT - 1u;
    } else {
        interactive->heavy_session_site_count++;
    }
    snprintf(interactive->heavy_session_sites[at],
             sizeof(interactive->heavy_session_sites[at]), "%s", site);
}

static ScriptHeavyPolicy heavy_policy_for_url(
    const PspInteractiveState *interactive, const char *url)
{
    const TilefinchSettings *profile = interactive->heavy_profile;
    if (tilefinch_settings_heavy_site_allowed(profile, url)
        || heavy_session_allowed(interactive, url))
        return SCRIPT_HEAVY_POLICY_RUN;
    return heavy_policy_for_mode(tilefinch_settings_heavy_pages_mode(profile));
}

/* The engine asks as it creates each page realm, with the page's URL. */
static ScriptHeavyPolicy heavy_resolve(void *opaque, const char *url)
{
    return heavy_policy_for_url((const PspInteractiveState *) opaque, url);
}

void psp_app_heavy_boot(TilefinchView *view, const TilefinchSettings *profile,
                        PspInteractiveState *interactive, PspUiState *ui)
{
    BrowserHeavyPagesMode mode = tilefinch_settings_heavy_pages_mode(profile);
    interactive->heavy_profile = profile;
    tilefinch_view_script_policy(view, heavy_policy_for_mode(mode), heavy_resolve, interactive);
    if (ui != NULL) ui->heavy_pages_mode = (unsigned) mode;
}

static void heavy_format_status(char *out, size_t capacity,
                                const ScriptHeavyState *state,
                                const char *headline)
{
    char size[16];
    psp_ui_format_bytes(size, sizeof(size), state->script_bytes);
    unsigned seconds = (state->estimate_ms + 500u) / 1000u;
    snprintf(out, capacity, "%s: %s, ABOUT %u SECONDS", headline, size,
             seconds);
}

/* (c): scripts that cannot fit. On an empty shell the recovery sheet says
   why and offers Basic view and Reader; on a page that already shows its
   content a status says a large script was skipped, and reading goes on. */
static void heavy_show_over(PspApp *app, const ScriptHeavyState *state)
{
    PspUiState *ui = &app->process->presentation.ui;
    if (state->visible_text_bytes >= SCRIPT_HEAVY_SHELL_TEXT_BYTES) {
        psp_ui_show_status(ui, "A LARGE PAGE SCRIPT WAS SKIPPED: NOT ENOUGH "
                               "MEMORY",
                           PSP_HEAVY_STATUS_FRAMES);
        return;
    }
    char line[96];
    if (state->memory_needed != 0) {
        char needed[16], free_text[16];
        psp_ui_format_bytes(needed, sizeof(needed), state->memory_needed);
        psp_ui_format_bytes(free_text, sizeof(free_text),
                            state->memory_free);
        snprintf(line, sizeof(line),
                 "ITS SCRIPTS NEED ABOUT %s MORE MEMORY; %s IS FREE",
                 needed, free_text);
    } else {
        char size[16];
        psp_ui_format_bytes(size, sizeof(size), state->oversized_bytes);
        snprintf(line, sizeof(line),
                 "ITS APP SCRIPT (OVER %s) IS TOO LARGE FOR THE PSP", size);
    }
    /* The page's DOM is there, so Basic view can show it, unless the
       Basic view fallback setting is Off. */
    psp_present_heavy_recovery(
        app, ui->url, line,
        psp_basic_fallback_failure_actions(
            tilefinch_settings_basic_fallback_mode(app->browser->profile), true,
            ui->basic_mode, false)
            | PSP_UI_FAILURE_READER);
}


bool psp_app_heavy_poll(PspApp *app)
{
    if (app == NULL || app->interactive == NULL || app->views == NULL
        || !app->browser || !app->browser->view) return false;
    PspInteractiveState *interactive = app->interactive;
    PspUiState *ui = &app->process->presentation.ui;
    if (tilefinch_view_work(app->browser->view, TILEFINCH_WORK_LOADING)) return false;
    uint64_t generation = tilefinch_view_document_id(app->browser->view);
    /* An offer left unanswered (it ran out, or the reader went on to
       another page) is not shown for its site again this session. */
    psp_scripts_off_session_settle(
        &interactive->scripts_off_session, ui,
        interactive->heavy_generation != generation);
    if (interactive->heavy_generation != generation) {
        interactive->heavy_generation = generation;
        interactive->heavy_offer_shown = false;
        interactive->heavy_frame_offer_shown = false;
        interactive->heavy_status_shown = false;
        interactive->heavy_low_memory_shown = false;
        interactive->heavy_rescue_shown = false;
        interactive->script_memory_noted = false;
        interactive->scripts_off_offer_checked = false;
        interactive->heavy_shell_since_us = 0;
        interactive->heavy_measure_countdown = 0;
    }
    /* A page whose scripts ran out of memory is noted for its site; the
       site's next page offers, once, to load without scripts. Never on the
       visit that stopped, and never by itself. */
    TilefinchSettings *profile = app->browser->profile;
    if (!interactive->script_memory_noted
        && tilefinch_view_script_event(app->browser->view, TILEFINCH_SCRIPT_MEMORY_STOP)) {
        interactive->script_memory_noted = true;
        if (psp_scripts_off_note_stop(profile, ui))
            psp_profile_store_mark_dirty(&app->browser->profile_store,
                                         psp_time_us(NULL));
    }
    if (!interactive->scripts_off_offer_checked
        && ui->screen == PSP_UI_SCREEN_PAGE) {
        interactive->scripts_off_offer_checked = true;
        /* Under Automatic the site opens in Basic view by default
           instead (browser_basic_default_*). */
        if (!interactive->script_memory_noted
            && browser_basic_default_scripts_off_offer_allowed(
                   tilefinch_settings_basic_fallback_mode(profile),
                   psp_app_basic_default(), profile, ui->url)
            && psp_scripts_off_session_due(
                   &interactive->scripts_off_session, profile, ui)) {
            psp_ui_show_scripts_off_offer(ui);
            psp_scripts_off_session_shown(
                &interactive->scripts_off_session, ui);
            return true;
        }
    }
    /* A software-decoded video needed the room the page's scripts held
       (browser_engine_make_media_room). Said once, back on the page. */
    if (ui->screen == PSP_UI_SCREEN_PAGE
        && tilefinch_view_script_event(app->browser->view, TILEFINCH_SCRIPT_TAKE_MEDIA_STOP)) {
        psp_ui_show_status(ui, "PAGE SCRIPTS STOPPED: NOT ENOUGH MEMORY",
                           PSP_HEAVY_STATUS_FRAMES);
        return true;
    }
    /* The page's scripts ran out of memory and wiped it; the engine put the
       server's page back and stopped them. Its realm is gone, so this comes
       before the heavy state. */
    if (!interactive->heavy_rescue_shown
        && tilefinch_view_script_event(app->browser->view, TILEFINCH_SCRIPT_RESCUED)) {
        interactive->heavy_rescue_shown = true;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        printf("tilefinch-heavy: memory-rescue=1 screen=%d\n",
               (int) ui->screen);
#endif
        if (ui->screen == PSP_UI_SCREEN_PAGE) {
            psp_ui_show_status(ui, "PAGE SCRIPTS STOPPED: NOT ENOUGH MEMORY",
                               PSP_HEAVY_STATUS_FRAMES);
            return true;
        }
    }
    /* Only the offer's own screen and the page show heavy notices. */
    if (ui->screen != PSP_UI_SCREEN_PAGE
        && ui->screen != PSP_UI_SCREEN_HEAVY_OFFER) return false;
    uint64_t now_us = tilefinch_platform_monotonic_time_us();
    BrowserHeavyNoticeInput input = {
        .offer_shown = interactive->heavy_offer_shown,
        .status_shown = interactive->heavy_status_shown,
        .low_memory_shown = interactive->heavy_low_memory_shown,
        .frame_offer_shown = interactive->heavy_frame_offer_shown,
        .on_page = ui->screen == PSP_UI_SCREEN_PAGE,
        .on_offer = ui->screen == PSP_UI_SCREEN_HEAVY_OFFER,
        .offer_is_frames = ui->heavy_offer_frame != 0u,
        .scripts_off_offer_open =
            ui->toast_kind == PSP_UI_TOAST_SCRIPTS_OFF_OFFER
            && ui->toast_frames != 0,
    };
    if (browser_heavy_notice_done(&input)) return false;
    if (interactive->heavy_measure_countdown != 0) {
        interactive->heavy_measure_countdown--;
        return false;
    }
    interactive->heavy_measure_countdown = PSP_HEAVY_MEASURE_INTERVAL - 1u;
    ScriptHeavyState state;
    NavigationHeavyFrames frames;
    if (!tilefinch_view_script_cost(app->browser->view, &state, &frames)) return false;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    if ((unsigned) state.page_class != interactive->heavy_logged_class
        || state.waiting_scripts != interactive->heavy_logged_waiting) {
        interactive->heavy_logged_class = (unsigned) state.page_class;
        interactive->heavy_logged_waiting = state.waiting_scripts;
        printf("tilefinch-heavy: class=%u script=%zu estimate-ms=%u "
               "waiting=%zu/%zu needed=%zu free=%zu text=%zu "
               "oversized=%zu answered=%d frames-waiting=%zu screen=%d\n",
               (unsigned) state.page_class, state.script_bytes,
               (unsigned) state.estimate_ms, state.waiting_scripts,
               state.waiting_bytes, state.memory_needed, state.memory_free,
               state.visible_text_bytes, state.oversized_scripts,
               state.answered ? (state.allowed ? 1 : 0) : -1,
               frames.waiting_scripts,
               (int) ui->screen);
    }
#endif
    /* A shell's big scripts usually arrive after its first ones (the
       offer then asks first); give them PSP_HEAVY_SHELL_GRACE_US before
       saying the app is starting, so the status does not precede an
       offer to start it. */
    if (state.page_class == SCRIPT_HEAVY_CLASS_SHELL
        && interactive->heavy_shell_since_us == 0)
        interactive->heavy_shell_since_us = now_us;
    input.shell_settled = state.page_class == SCRIPT_HEAVY_CLASS_SHELL
        && now_us - interactive->heavy_shell_since_us
               >= PSP_HEAVY_SHELL_GRACE_US;
    input.site_runs = heavy_policy_for_url(interactive, ui->url)
        == SCRIPT_HEAVY_POLICY_RUN;
    char line[96];
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    switch (browser_heavy_notice_next(&input, &state,
                                  &frames)) {
        case BROWSER_HEAVY_NOTICE_RUN_SILENTLY:
            interactive->heavy_offer_shown = true;
            (void) tilefinch_view_answer_scripts(app->browser->view,
                tilefinch_view_script_prompt(app->browser->view, false), false, true);
            return false;
        case BROWSER_HEAVY_NOTICE_OFFER:
            interactive->script_prompt = tilefinch_view_script_prompt(app->browser->view, false);
            interactive->heavy_offer_shown = true;
            snprintf(interactive->heavy_offer_url,
                     sizeof(interactive->heavy_offer_url), "%s", ui->url);
            psp_ui_show_heavy_offer(
                ui, heavy_site_key(ui->url, site) ? site : ui->url,
                state.script_bytes, state.estimate_ms);
            return true;
        case BROWSER_HEAVY_NOTICE_OVER_REFUSE:
        case BROWSER_HEAVY_NOTICE_OVER_REPLACES_OFFER:
            interactive->heavy_offer_shown = true;
            (void) tilefinch_view_answer_scripts(app->browser->view,
                tilefinch_view_script_prompt(app->browser->view, false), false, false);
            heavy_show_over(app, &state);
            return true;
        case BROWSER_HEAVY_NOTICE_OVER:
            interactive->heavy_offer_shown = true;
            heavy_show_over(app, &state);
            return true;
        case BROWSER_HEAVY_NOTICE_SETTING_REFUSED:
            /* Heavy pages: Basic view refused the big scripts by itself. */
            interactive->heavy_offer_shown = true;
            psp_ui_show_status(ui, "LARGE APP NOT STARTED (HEAVY PAGES "
                                   "SETTING)",
                               PSP_HEAVY_STATUS_FRAMES);
            return true;
        case BROWSER_HEAVY_NOTICE_FRAME_OFFER:
            interactive->script_prompt = tilefinch_view_script_prompt(app->browser->view, true);
            /* The frame's own site and its held scripts' size; the page's
               bytes and estimate are not the frame's. */
            interactive->heavy_frame_offer_shown = true;
            psp_ui_show_heavy_frame_offer(
                ui, heavy_site_key(frames.url, site) ? site : frames.url,
                frames.waiting_bytes);
            return true;
        case BROWSER_HEAVY_NOTICE_SCRIPTS_STATUS:
            interactive->heavy_status_shown = true;
            heavy_format_status(line, sizeof(line), &state,
                                state.page_class == SCRIPT_HEAVY_CLASS_SHELL
                                    ? "LARGE APP STARTING" : "PAGE SCRIPTS");
            psp_ui_show_heavy_scripts_status(ui, line,
                                             PSP_HEAVY_STATUS_FRAMES);
            return true;
        case BROWSER_HEAVY_NOTICE_LOW_MEMORY:
            interactive->heavy_low_memory_shown = true;
            psp_ui_show_heavy_scripts_status(
                ui, "PAGE SCRIPTS ARE RUNNING LOW ON MEMORY",
                PSP_HEAVY_STATUS_FRAMES);
            return true;
        case BROWSER_HEAVY_NOTICE_NONE:
        default:
            return false;
    }
}

void psp_app_heavy_action(PspApp *app, PspAppFrameState *frame,
                          const PspUiIntent *intent)
{
    PspUiState *ui = &app->process->presentation.ui;
    const char *url = app->interactive->heavy_offer_url;
    if (intent->action != PSP_UI_ACTION_HEAVY_STOP_SCRIPTS) {
        bool frames = intent->action == PSP_UI_ACTION_HEAVY_FRAME_START
                   || intent->action == PSP_UI_ACTION_HEAVY_FRAME_NOT_NOW;
        bool allow = intent->action == PSP_UI_ACTION_HEAVY_RUN_SESSION
                  || intent->action == PSP_UI_ACTION_HEAVY_RUN_ALWAYS
                  || intent->action == PSP_UI_ACTION_HEAVY_FRAME_START;
        if (!tilefinch_view_answer_scripts(app->browser->view, app->interactive->script_prompt,
                frames, allow)) return;
    }
    switch (intent->action) {
        case PSP_UI_ACTION_HEAVY_RUN_SESSION:
            heavy_session_allow(app, url);
            psp_ui_show_status(ui, "STARTING THE SITE'S APP", 180);
            break;
        case PSP_UI_ACTION_HEAVY_RUN_ALWAYS: {
            bool remembered = tilefinch_settings_set_heavy_site_allowed(
                app->browser->profile, url, true);
            if (remembered) {
                psp_profile_store_mark_dirty(
                    &app->browser->profile_store, frame->ui_sample_us);
            } else {
                heavy_session_allow(app, url);
            }
            psp_ui_show_status(ui,
                               remembered ? "THIS SITE'S APP ALWAYS STARTS"
                                          : "SITE LIST FULL - THIS SESSION ONLY",
                               180);
            break;
        }
        case PSP_UI_ACTION_HEAVY_CANCEL:
            psp_ui_show_status(ui, "APP NOT STARTED. PAGE KEPT AS IS", 180);
            break;
        /* The frame offer answers the page's frames only: the page's own
           answer and the site's allowance stay as they are. */
        case PSP_UI_ACTION_HEAVY_FRAME_START:
            psp_ui_show_status(ui, "STARTING THE FRAME'S SCRIPT", 180);
            break;
        case PSP_UI_ACTION_HEAVY_FRAME_NOT_NOW:
            psp_ui_show_status(ui, "FRAME SCRIPT NOT STARTED", 180);
            break;
        case PSP_UI_ACTION_HEAVY_STOP_SCRIPTS:
            psp_ui_show_status(ui,
                               tilefinch_view_stop_scripts(app->browser->view)
                                   ? "PAGE SCRIPTS STOPPED"
                                   : "PAGE SCRIPTS ALREADY STOPPED",
                               180);
            break;
        default:
            break;
    }
}

bool psp_app_heavy_setting(PspApp *app, PspAppFrameState *frame,
                           const PspUiIntent *intent)
{
    if (intent->setting.id != PSP_UI_SETTING_HEAVY_PAGES) return false;
    TilefinchSettings *profile = app->browser->profile;
    BrowserHeavyPagesMode mode = intent->setting.value.heavy_pages_mode;
    if (tilefinch_settings_set_heavy_pages_mode(profile, mode))
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
    PspUiState *ui = &app->process->presentation.ui;
    ui->heavy_pages_mode = (unsigned) tilefinch_settings_heavy_pages_mode(profile);
    tilefinch_view_script_policy(app->browser->view,
        heavy_policy_for_url(app->interactive, ui->url), heavy_resolve, app->interactive);
    psp_ui_show_status(
        ui,
        mode == BROWSER_HEAVY_PAGES_RUN ? "HEAVY PAGES: RUN"
            : mode == BROWSER_HEAVY_PAGES_BASIC ? "HEAVY PAGES: BASIC VIEW"
            : "HEAVY PAGES: ASK",
        180);
    return true;
}

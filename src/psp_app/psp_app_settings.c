/* Executes Options intents, including transactional boot overrides and the
 * content-blocker allowlist import.
 */
#include "psp_app_internal.h"
#include "tilefinch/ca_bundle_validate.h"

static bool psp_app_update_trust_configured(
    const TilefinchSettings *profile, const PspBootConfig *config)
{
    return tilefinch_update_root_is_configured()
        || (tilefinch_settings_update_channel(profile)
                == BROWSER_UPDATE_CHANNEL_DEVELOPER
            && config != NULL && config->developer_update_url[0] != '\0');
}

bool psp_app_update_check_configured(const TilefinchSettings *profile,
                                     const PspBootConfig *config)
{
    return tilefinch_settings_update_check_enabled(profile)
        && psp_app_update_trust_configured(profile, config);
}

static bool psp_app_boot_override_path(
    const TilefinchInstallPaths *paths, char *output, size_t capacity)
{
    if (paths == NULL) return false;
    return tilefinch_install_data_path(
        paths, paths->slotted ? "boot-overrides.cfg" : "boot.cfg",
        output, capacity);
}

static bool psp_app_theme_filename_valid(const char *filename)
{
    if (filename == NULL) return false;
    size_t length = strlen(filename);
    if (length <= 5u || length >= BROWSER_PROFILE_THEME_FILE_LIMIT
        || filename[0] == '.'
        || strcmp(filename + length - 5u, ".tfth") != 0)
        return false;
    for (size_t at = 0; at < length; at++) {
        char byte = filename[at];
        bool alphanumeric = (byte >= 'a' && byte <= 'z')
            || (byte >= 'A' && byte <= 'Z')
            || (byte >= '0' && byte <= '9');
        if (!alphanumeric && byte != '-' && byte != '_' && byte != '.')
            return false;
    }
    return true;
}

bool psp_app_apply_chrome_theme(
    PspProcessResources *process, BrowserChromeTheme theme,
    const char *custom_filename,
    char *error, size_t error_capacity)
{
    if (error != NULL && error_capacity != 0u) error[0] = '\0';
    if (process == NULL || theme < BROWSER_CHROME_THEME_FINCH
        || theme >= BROWSER_CHROME_THEME_COUNT) return false;
    if (theme == BROWSER_CHROME_THEME_CUSTOM) {
        char path[TILEFINCH_INSTALL_PATH_LIMIT];
        char relative[BROWSER_PROFILE_THEME_FILE_LIMIT + 8u];
        const char *theme_path = "theme.tfth";
        if (custom_filename != NULL && custom_filename[0] != '\0') {
            if (!psp_app_theme_filename_valid(custom_filename)) {
                if (error != NULL && error_capacity != 0u)
                    snprintf(error, error_capacity, "THEME NAME INVALID");
                return false;
            }
            int relative_length = snprintf(
                relative, sizeof(relative), "themes/%s", custom_filename);
            if (relative_length < 0
                || (size_t) relative_length >= sizeof(relative)) {
                if (error != NULL && error_capacity != 0u)
                    snprintf(error, error_capacity, "THEME NAME INVALID");
                return false;
            }
            theme_path = relative;
        }
        if (!tilefinch_install_data_path(
                &process->install_paths, theme_path, path, sizeof(path))) {
            if (error != NULL && error_capacity != 0u)
                snprintf(error, error_capacity, "THEME PATH UNAVAILABLE");
            return false;
        }
        if (!psp_ui_theme_load_custom_file(path, error, error_capacity))
            return false;
    }
    process->presentation.ui.chrome_theme = (unsigned) theme;
    psp_ui_theme_select(theme);
    return true;
}

static void psp_app_close_theme_catalog(PspBrowserResources *browser)
{
    if (browser == NULL) return;
    psp_ui_theme_catalog_bind(NULL);
    psp_ui_theme_catalog_destroy(browser->theme_catalog);
    browser->theme_catalog = NULL;
}

void psp_app_handle_theme_catalog(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    if (app == NULL || app->process == NULL || app->browser == NULL
        || frame == NULL || intent == NULL) return;
    TilefinchSettings *profile = app->browser->profile;
    PspUiState *ui = &app->process->presentation.ui;

    if (intent->theme_catalog_probe_requested) {
        psp_app_close_theme_catalog(app->browser);
        char directory[TILEFINCH_INSTALL_PATH_LIMIT];
        char error[64] = "";
        if (!tilefinch_install_data_path(
                &app->process->install_paths, "themes",
                directory, sizeof(directory))) {
            snprintf(error, sizeof(error), "THEME FOLDER UNAVAILABLE");
        } else {
            app->browser->theme_catalog = psp_ui_theme_catalog_create(
                app->browser->budget, directory,
                tilefinch_settings_chrome_theme_file(profile),
                error, sizeof(error));
        }
        psp_ui_theme_catalog_bind(app->browser->theme_catalog);
        BrowserChromeTheme active = tilefinch_settings_chrome_theme(profile);
        size_t selected = active < BROWSER_CHROME_THEME_CUSTOM
            ? (size_t) active : 0u;
        if (active == BROWSER_CHROME_THEME_CUSTOM) {
            size_t custom = psp_ui_theme_catalog_selected(
                app->browser->theme_catalog);
            if (custom != SIZE_MAX)
                selected = (size_t) BROWSER_CHROME_THEME_CUSTOM + custom;
        }
        ui->data_options_selection = (uint8_t) selected;
        if (error[0] != '\0') psp_ui_show_status(ui, error, 240);
    }

    if (intent->theme_selected) {
        const size_t builtins = BROWSER_CHROME_THEME_CUSTOM;
        BrowserChromeTheme selected_theme;
        const char *selected_file = NULL;
        if (intent->theme_index < builtins) {
            selected_theme = (BrowserChromeTheme) intent->theme_index;
        } else {
            size_t custom_index = (size_t) intent->theme_index - builtins;
            selected_file = psp_ui_theme_catalog_filename(
                app->browser->theme_catalog, custom_index);
            if (selected_file == NULL) {
                psp_ui_show_status(ui, "THEME FILE NO LONGER AVAILABLE", 240);
                psp_app_close_theme_catalog(app->browser);
                return;
            }
            selected_theme = BROWSER_CHROME_THEME_CUSTOM;
        }
        char error[64];
        if (!psp_app_apply_chrome_theme(
                app->process, selected_theme, selected_file,
                error, sizeof(error))) {
            psp_ui_theme_select(tilefinch_settings_chrome_theme(profile));
            ui->chrome_theme = tilefinch_settings_chrome_theme(profile);
            psp_ui_show_status(
                ui, error[0] == '\0' ? "THEME COULD NOT BE APPLIED" : error,
                240);
        } else {
            tilefinch_settings_set_chrome_theme(profile, selected_theme);
            if (selected_file != NULL)
                (void) tilefinch_settings_set_chrome_theme_file(
                    profile, selected_file);
            psp_profile_store_mark_dirty(
                &app->browser->profile_store, frame->ui_sample_us);
            char status[64];
            snprintf(status, sizeof(status), "THEME %s",
                     selected_theme == BROWSER_CHROME_THEME_CUSTOM
                         ? psp_ui_theme_custom_label()
                         : selected_theme == BROWSER_CHROME_THEME_FINCH
                               ? "MIDNIGHT"
                               : selected_theme == BROWSER_CHROME_THEME_OCEAN
                                     ? "COBALT"
                                     : selected_theme
                                               == BROWSER_CHROME_THEME_PLUM
                                           ? "SLATE"
                                           : selected_theme
                                                     == BROWSER_CHROME_THEME_EMBER
                                                 ? "EMBER" : "DAYLIGHT");
            psp_ui_show_status(ui, status, 180);
        }
        psp_app_close_theme_catalog(app->browser);
    } else if (intent->theme_catalog_closed) {
        psp_app_close_theme_catalog(app->browser);
    }
}

/*
 * The Developer endpoint is deliberately local configuration, not profile
 * data: a web page cannot write it, it survives A/B slot changes, and an
 * older slot already knows how to read the same boot override. Keep the
 * editor in this settings receiver so the validation, transactional write,
 * update-client reset, and UI availability bit change as one operation.
 */
__attribute__((noinline))
bool psp_app_edit_developer_update_url(
    PspApp *app, PspAppFrameState *frame)
{
    if (app == NULL || app->process == NULL || frame == NULL
        || app->browser->profile == NULL) return false;

    if (strlen(app->process->config.developer_update_url)
        > PSP_TEXT_INPUT_CAPACITY) {
        psp_ui_show_status(
            &app->process->presentation.ui, "URL TOO LONG FOR IN-APP EDITOR", 240);
        return false;
    }

    char edited[PSP_TEXT_INPUT_CAPACITY + 1u] = {0};
    PspTextInputRequest request = {
        .description = "DEVELOPER UPDATE URL",
        .initial = app->process->config.developer_update_url,
        .keyboard_url_mode = true,
        .suggest_navigation = false
    };
    bool accepted = psp_text_input_request(
        &app->process->text_input, app->views->frame, &app->process->presentation.ui, &request,
        edited, sizeof(edited));
    if (!accepted) return false;
    if (edited[0] != '\0'
        && !tilefinch_update_url_is_valid(edited, sizeof(edited))) {
        psp_ui_show_status(
            &app->process->presentation.ui, "ENTER A PUBLIC HTTPS URL", 240);
        return false;
    }
    if (strcmp(edited, app->process->config.developer_update_url) == 0) {
        psp_ui_show_status(&app->process->presentation.ui, "DEVELOPER URL UNCHANGED", 120);
        return false;
    }

    char override_path[TILEFINCH_INSTALL_PATH_LIMIT];
    char previous[sizeof(app->process->config.developer_update_url)];
    snprintf(previous, sizeof(previous), "%s",
             app->process->config.developer_update_url);
    if (!psp_app_boot_override_path(
            &app->process->install_paths, override_path, sizeof(override_path))) {
        psp_ui_show_status(&app->process->presentation.ui, "UPDATE SETTINGS PATH FAILED", 240);
        return false;
    }
    snprintf(app->process->config.developer_update_url,
             sizeof(app->process->config.developer_update_url), "%s", edited);
    if (!psp_boot_config_write_overrides(
            &app->process->config, override_path,
            PSP_BOOT_CONFIG_KEY_DEVELOPER_UPDATE_URL)) {
        snprintf(app->process->config.developer_update_url,
                 sizeof(app->process->config.developer_update_url), "%s", previous);
        psp_ui_show_status(&app->process->presentation.ui, "DEVELOPER URL NOT SAVED", 240);
        return false;
    }

    bool configured = edited[0] != '\0';
    bool endpoint_was_active =
        tilefinch_settings_update_channel(app->browser->profile)
            == BROWSER_UPDATE_CHANNEL_DEVELOPER;
    app->process->presentation.ui.developer_update_available = configured;
    if (!configured && endpoint_was_active) {
        tilefinch_settings_set_update_channel(
            app->browser->profile, BROWSER_UPDATE_CHANNEL_STABLE);
        app->process->presentation.ui.update_channel = BROWSER_UPDATE_CHANNEL_STABLE;
    }
    /* Only an active Developer endpoint owns the current offer/session.
       Editing an unused URL must not discard a Stable or Beta offer. */
    if (endpoint_was_active) {
        tilefinch_settings_set_update_check_available_sequence(app->browser->profile, 0);
        tilefinch_settings_set_update_check_last_unix(app->browser->profile, 0);
        app->process->presentation.ui.update_release_available = false;
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
        psp_update_session_destroy(&app->browser->update_session);
#ifdef TILEFINCH_PSP_LIVE_NETWORK
        psp_update_check_reset(
            app->update_check, psp_app_update_check_configured(
                                   app->browser->profile,
                                   &app->process->config));
#endif
    }
    printf("tilefinch-update-config: source=in-app configured=%d\n",
           configured ? 1 : 0);
    psp_ui_show_status(
        &app->process->presentation.ui,
        configured ? "DEVELOPER URL SAVED"
                   : endpoint_was_active
                         ? "DEVELOPER URL CLEARED - STABLE SELECTED"
                         : "DEVELOPER URL CLEARED",
        240);
    return true;
}

#ifdef TILEFINCH_PSP_VALIDATION_LOG
/* Open the picker on the spelling this boot really used. Keep the table walk
   out of line and beside the picker itself. */
__attribute__((noinline))
void psp_app_seed_video_decoder_choice(
    PspUiState *ui, const PspBootConfig *config)
{
    if (ui == NULL || config == NULL) return;
    ui->experimental_decoder_choice =
        psp_media_wide_program_choice_index(config->experimental_wide_video);
}

/*
 * The Experimental screen's decoder-program picker.
 *
 * The knob it writes -- boot.cfg `experimental_wide_video` -- is read once at
 * startup, before the Media Engine pool is reserved and long before a video
 * can open, so it cannot be applied to a running process: this saves it and
 * offers a restart, which saves a hand edit of boot.cfg when switching between
 * the wide program and the 240p compatibility program on a device.
 *
 * Two phases through one action, because the receiver owns the bit that tells
 * them apart: the first press saves and raises the prompt, and a press while
 * the prompt is up means "restart now". Declining leaves the value saved.
 *
 * The picker can only offer spellings psp_media_wide_program_choice lists,
 * every one of which psp_media_wide_program_name_valid accepts, so no
 * selection here can reach the boot-time config gate's halt. A hand-edited
 * typo in boot.cfg still halts exactly as it does today.
 */
__attribute__((noinline))
bool psp_app_set_video_decoder(PspApp *app)
{
    if (app == NULL || app->process == NULL
        || app->interactive == NULL) return false;

    if (app->process->presentation.ui.experimental_decoder_restart_prompt) {
        app->process->presentation.ui.experimental_decoder_restart_prompt = 0;
        psp_exit_plan_request(
            &app->interactive->exit, PSP_EXIT_CONFIG_RESTART);
        /* The relaunch itself is the updater's: the clean-exit tail execs the
           installed launcher, which only exists for a slotted install. Say so
           rather than promising a restart that will land on the XMB. */
        psp_ui_show_status(
            &app->process->presentation.ui,
            app->process->install_paths.slotted
                ? "RESTARTING..." : "EXITING - RELAUNCH TO APPLY",
            240);
        return true;
    }

    const char *selected = psp_media_wide_program_choice(
        app->process->presentation.ui.experimental_decoder_choice
        % PSP_MEDIA_WIDE_PROGRAM_CHOICE_COUNT);
    if (selected == NULL) return false;
    if (psp_media_wide_program_from_name(selected)
            == psp_media_wide_program_configured(
                   app->process->config.experimental_wide_video)) {
        psp_ui_show_status(&app->process->presentation.ui, "VIDEO DECODER UNCHANGED", 120);
        return false;
    }

    char override_path[TILEFINCH_INSTALL_PATH_LIMIT];
    if (!psp_app_boot_override_path(
            &app->process->install_paths, override_path, sizeof(override_path))) {
        psp_ui_show_status(&app->process->presentation.ui, "DECODER SETTINGS PATH FAILED", 240);
        return false;
    }
    char previous[sizeof(app->process->config.experimental_wide_video)];
    snprintf(previous, sizeof(previous), "%s",
             app->process->config.experimental_wide_video);
    snprintf(app->process->config.experimental_wide_video,
             sizeof(app->process->config.experimental_wide_video), "%s", selected);
    if (!psp_boot_config_write_overrides(
            &app->process->config, override_path,
            PSP_BOOT_CONFIG_KEY_EXPERIMENTAL_WIDE_VIDEO)) {
        snprintf(app->process->config.experimental_wide_video,
                 sizeof(app->process->config.experimental_wide_video), "%s",
                 previous);
        psp_ui_show_status(&app->process->presentation.ui, "VIDEO DECODER NOT SAVED", 240);
        return false;
    }
    printf("tilefinch-media-decoder: event=knob-saved source=in-app "
           "value=%s previous=%s\n",
           selected, previous[0] == '\0' ? "wide-default" : previous);
    app->process->presentation.ui.experimental_decoder_restart_prompt = 1;
    psp_ui_show_status(&app->process->presentation.ui, "SAVED - RESTART TO APPLY?", 300);
    return true;
}
#endif

/* Reload mechanics are identical across policy settings. Keep their status
   strings and cancellation policy at the caller; a local surface remains a
   successful no-navigation result rather than a failed reload. */
static void psp_app_reload_after_setting(
    PspApp *app, const uint16_t *const *engine_frame,
    const char *reloading_status, const char *saved_status,
    const char *failed_status, const char *cancel_reason)
{
    char reload_url[TILEFINCH_URL_CAPACITY];
    snprintf(reload_url, sizeof(reload_url), "%s", app->process->presentation.ui.url);
    PspLocalRoute route = psp_local_route_classify(reload_url);
    bool local_surface = app->process->presentation.ui.base_screen == PSP_UI_SCREEN_HOME
        || route.profile_page != PSP_PROFILE_PAGE_NONE
        || route.kind == PSP_LOCAL_ROUTE_OFFLINE;
    if (cancel_reason != NULL && !local_surface
        && tilefinch_view_work(app->browser->view, TILEFINCH_WORK_LOADING)) {
        (void)tilefinch_view_stop_navigation(
            app->browser->view, cancel_reason);
    }
    bool started = local_surface || psp_begin_page_load(
        app->browser, &app->process->presentation.ui, app->browser->profile, *engine_frame,
        &app->process->text_input, reload_url, false, PSP_NAVIGATION_DOCUMENT_BYTES, PSP_NAVIGATION_TIMEOUT_MS);
    if (started && !local_surface) {
        app->interactive->navigation_job_started_us =
            psp_time_us(NULL);
    }
    psp_ui_show_status(
        &app->process->presentation.ui,
        started && !local_surface ? reloading_status
            : (started ? saved_status : failed_status),
        240);
}

void psp_app_scripts_off_answer(PspApp *app, PspAppFrameState *frame,
                                bool accept)
{
    psp_scripts_off_session_answered(&app->interactive->scripts_off_session);
    if (psp_scripts_off_offer_answer(
            app->browser->profile, app->browser->view,
            &app->process->presentation.ui, accept) != PSP_SETTING_APPLIED)
        return;
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    if (accept)
        psp_app_reload_after_setting(
            app, &app->views->frame, "SITE JAVASCRIPT OFF - RELOADING",
            "SITE JAVASCRIPT OFF", "SITE JAVASCRIPT SAVED - RELOAD FAILED",
            NULL);
}

static void psp_app_reload_for_site_security_setting(
    PspApp *app, PspAppFrameState *frame,
    const char *reloading_status, const char *saved_status)
{
    psp_app_reload_after_setting(
        app, &app->views->frame, reloading_status, saved_status,
        "SETTING SAVED - RELOAD FAILED",
        "site security exception changed");
    (void) frame;
}

void psp_app_refresh_network_profile_label(PspApp *app, int profile)
{
    if (app == NULL || app->process == NULL) return;
    char ssid[33];
    ssid[0] = '\0';
#ifdef TILEFINCH_PSP_LIVE_NETWORK
    (void) psp_network_profile_ssid(profile, ssid, sizeof(ssid));
#endif
    psp_ui_set_network_profile(
        &app->process->presentation.ui,
        profile >= 1 && profile <= 100 ? (unsigned) profile : 1u,
        ssid);
}

/*
 * Options screen commands: one command with a setting payload rather than
 * sixty. An intent carries exactly one setting, and psp_app_apply_setting
 * dispatches it to one handler below. Policy toggles reload with the frame
 * snapshot taken when their handler starts; security toggles instead pass
 * the live frame field to the helper.
 */
static void psp_setting_network_profile(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    (void) frame;
    unsigned operation = intent->setting.value.unsigned_value;
    int saved = (int) app->process->config.network_profile;
    int current = (int) app->process->presentation.ui.network_profile;
    if (operation == 3u) {
        psp_app_refresh_network_profile_label(app, saved);
    } else if (operation < 2u) {
        int direction = operation == 0u ? -1 : 1;
#ifdef TILEFINCH_PSP_LIVE_NETWORK
        int selected = psp_network_choose_saved_profile(current, direction);
#else
        int selected = current + direction;
        if (selected < 1) selected = 100;
        else if (selected > 100) selected = 1;
#endif
        if (selected == 0) {
            psp_ui_show_status(
                &app->process->presentation.ui,
                "NO SAVED WI-FI PROFILE FOUND", 240);
        } else if (selected == current) {
            psp_ui_show_status(
                &app->process->presentation.ui,
                "ONLY ONE WI-FI PROFILE IS SAVED", 180);
        } else {
            char status[48];
            psp_app_refresh_network_profile_label(app, selected);
            snprintf(status, sizeof(status),
                     "PROFILE %d - PRESS X TO SAVE", selected);
            psp_ui_show_status(
                &app->process->presentation.ui, status, 180);
        }
    } else {
        int selected = current;
#ifdef TILEFINCH_PSP_LIVE_NETWORK
        bool available = psp_network_profile_is_saved(selected);
#else
        bool available = selected >= 1 && selected <= 100;
#endif
        if (!available) {
            psp_app_refresh_network_profile_label(app, saved);
            psp_ui_show_status(
                &app->process->presentation.ui,
                "THAT WI-FI PROFILE IS NOT SAVED", 240);
        } else if (selected == saved) {
            psp_ui_show_status(
                &app->process->presentation.ui,
                "WI-FI PROFILE ALREADY SELECTED", 120);
        } else {
            char override_path[TILEFINCH_INSTALL_PATH_LIMIT];
            bool have_path = psp_app_boot_override_path(
                &app->process->install_paths, override_path,
                sizeof(override_path));
            app->process->config.network_profile = selected;
            if (!have_path || !psp_boot_config_write_overrides(
                                  &app->process->config, override_path,
                                  PSP_BOOT_CONFIG_KEY_NETWORK_PROFILE)) {
                app->process->config.network_profile = saved;
                psp_app_refresh_network_profile_label(app, saved);
                psp_ui_show_status(
                    &app->process->presentation.ui,
                    "WI-FI PROFILE NOT SAVED", 240);
            } else {
                char status[48];
                psp_app_refresh_network_profile_label(app, selected);
                snprintf(
                    status, sizeof(status),
                    "WI-FI PROFILE %d SAVED FOR NEXT CONNECT", selected);
                psp_ui_show_status(
                    &app->process->presentation.ui, status, 240);
            }
        }
    }
}

static void psp_setting_page_font_percent(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    unsigned page_font_percent =
        intent->setting.value.unsigned_value;
    char entry_buffer[TILEFINCH_URL_CAPACITY];
    const char *entry_url = tilefinch_view_current_url(
        app->browser->view, entry_buffer, sizeof(entry_buffer));
    if (!psp_set_presentation_css(
            app->browser->view, &app->process->presentation.ui, profile,
            app->process->presentation.ui.reader_mode
                || app->process->presentation.ui.basic_mode,
            entry_url,
            page_font_percent, true)) {
        unsigned fallback =
            tilefinch_settings_page_font_percent(profile);
        app->process->presentation.ui.page_font_percent = fallback;
        (void) psp_set_presentation_css(
            app->browser->view, &app->process->presentation.ui, profile,
            app->process->presentation.ui.reader_mode
                || app->process->presentation.ui.basic_mode,
            entry_url,
            fallback, true);
        psp_ui_show_status(
            &app->process->presentation.ui, "WEB FONT SIZE UNAVAILABLE", 240);
    } else {
        (void) psp_engine_views_refresh(app->views, app->browser->view);
        frame->page_dirty = true;
        char status[48];
        snprintf(status, sizeof(status), "WEB PAGE TEXT %u%%",
                 page_font_percent);
        psp_ui_show_status(&app->process->presentation.ui, status, 180);
        if (app->process->presentation.ui.reader_mode) {
            if (app->process->presentation.ui.remember_reader_site_scale
                && entry_url != NULL
                && tilefinch_settings_record_reader_site_font_percent(
                       profile, entry_url,
                       page_font_percent)) {
                psp_profile_store_mark_dirty(
                    &app->browser->profile_store, frame->ui_sample_us);
            }
        } else {
            tilefinch_settings_set_page_font_percent(
                profile, page_font_percent);
            psp_profile_store_mark_dirty(
                &app->browser->profile_store, frame->ui_sample_us);
        }
    }
}

/* A Left/Right press shows the new Page zoom at once; the page follows
   when the choice rests this long, so stepping through several values
   costs one relayout. */
#define PSP_PAGE_ZOOM_SETTLE_US UINT64_C(400000)

static void psp_setting_page_zoom(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    unsigned percent = intent->setting.value.unsigned_value;
    if (!viewport_page_zoom_valid(percent)) return;
    app->process->presentation.ui.page_zoom_percent = percent;
    app->interactive->page_zoom_pending = true;
    app->interactive->page_zoom_changed_us = frame->ui_sample_us;
    char status[48];
    snprintf(status, sizeof(status), "%s %u%%", "PAGE ZOOM", percent);
    psp_ui_show_status(&app->process->presentation.ui, status, 180);
}

void psp_app_page_zoom_settle(PspApp *app, PspAppFrameState *frame)
{
    PspInteractiveState *interactive = app->interactive;
    if (!interactive->page_zoom_pending
        || frame->ui_sample_us - interactive->page_zoom_changed_us
               < PSP_PAGE_ZOOM_SETTLE_US) return;
    TilefinchSettings *profile = app->browser->profile;
    PspUiState *ui = &app->process->presentation.ui;
    bool extracted = ui->reader_mode || ui->basic_mode;
    unsigned percent = ui->page_zoom_percent;
    /* A navigation in flight resolves its page at the stored zoom; the
       page it commits is checked again on a later frame. */
    if (tilefinch_view_work(app->browser->view, TILEFINCH_WORK_LOADING)) {
        (void) tilefinch_view_update_zoom(app->browser->view,
            extracted ? VIEWPORT_PAGE_ZOOM_DEFAULT : percent, NULL);
        return;
    }
    interactive->page_zoom_pending = false;
    bool applied;
    if (extracted) {
        /* Reader and Basic view lay out at 100%; leaving them applies the
           stored zoom with the page's own sheet. */
        applied = true;
    } else if (!tilefinch_view_has_page(app->browser->view)) {
        applied = tilefinch_view_update_zoom(app->browser->view,
            extracted ? VIEWPORT_PAGE_ZOOM_DEFAULT : percent, NULL);
    } else {
        bool changed = false;
        /* A delayed apply is still potentially expensive. Keep native input
           and cancellation serviced over the immutable incumbent frame. */
        bool scope = !psp_navigation_cooperate_active();
        bool owner_scope = scope && !ui->page_gamepad_capture;
        if (owner_scope)
            psp_runtime_cooperate_begin(ui, app->views->frame,
                                        &interactive->toolbar_input);
        else if (scope)
            psp_work_cooperate_begin(ui, app->views->frame,
                true, true, false, "STOPPING PAGE UPDATE...", "page-zoom",
                app->browser->view, NULL);
        applied = tilefinch_view_update_zoom(app->browser->view, percent, &changed);
        if (owner_scope) {
            uint32_t observed = 0;
            if (psp_runtime_cooperate_end(&observed))
                interactive->previous_buttons = psp_ui_buttons(observed);
        } else if (scope)
            psp_navigation_cooperate_end_adopting_buttons(
                "page-zoom", &interactive->previous_buttons);
        if (applied && changed) {
            (void) psp_engine_views_refresh(app->views, app->browser->view);
            frame->page_dirty = true;
        }
    }
    if (applied) {
        if (tilefinch_settings_page_zoom_percent(profile) != percent) {
            tilefinch_settings_set_page_zoom_percent(profile, percent);
            psp_profile_store_mark_dirty(
                &app->browser->profile_store, frame->ui_sample_us);
        }
        return;
    }
    /* Refused (usually for memory): the transaction left the page, its
       zoom and its sheet as they were. Show the zoom it still has. */
    printf("tilefinch-page-zoom: percent=%u refused error=\"%s\"\n",
           percent, tilefinch_view_error(app->browser->view));
    ui->page_zoom_percent = tilefinch_settings_page_zoom_percent(profile);
    psp_ui_show_status(ui, "PAGE ZOOM UNAVAILABLE", 240);
}

static void psp_setting_reader_font(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    BrowserReaderFont requested =
        intent->setting.value.reader_font;
    BrowserReaderFont previous =
        tilefinch_settings_reader_font(profile);
    tilefinch_settings_set_reader_font(profile, requested);
    bool applied = true;
    if (app->process->presentation.ui.reader_mode
        || app->process->presentation.ui.basic_mode) {
        char entry_buffer[TILEFINCH_URL_CAPACITY];
        const char *entry_url = tilefinch_view_current_url(
            app->browser->view, entry_buffer, sizeof(entry_buffer));
        applied = psp_set_presentation_css(
            app->browser->view, &app->process->presentation.ui, profile, true,
            entry_url,
            app->process->presentation.ui.page_font_percent, true);
    }
    if (!applied) {
        tilefinch_settings_set_reader_font(profile, previous);
        app->process->presentation.ui.reader_font_serif =
            previous == BROWSER_READER_FONT_SERIF;
        char entry_buffer[TILEFINCH_URL_CAPACITY];
        const char *entry_url = tilefinch_view_current_url(
            app->browser->view, entry_buffer, sizeof(entry_buffer));
        (void) psp_set_presentation_css(
            app->browser->view, &app->process->presentation.ui, profile, true,
            entry_url,
            app->process->presentation.ui.page_font_percent, true);
        psp_ui_show_status(
            &app->process->presentation.ui, "READER FONT UNAVAILABLE", 240);
    } else {
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
        frame->page_dirty = app->process->presentation.ui.reader_mode
            || app->process->presentation.ui.basic_mode
            || frame->page_dirty;
        psp_ui_show_status(
            &app->process->presentation.ui,
            requested == BROWSER_READER_FONT_SERIF
                ? "READER FONT SERIF"
                : "READER FONT SANS",
            180);
    }
}

static void psp_setting_remember_reader_site_scale(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    bool enabled = intent->setting.value.boolean;
    tilefinch_settings_set_remember_reader_site_scale(
        profile, enabled);
    if (enabled && app->process->presentation.ui.reader_mode) {
        char entry_buffer[TILEFINCH_URL_CAPACITY];
        const char *entry_url = tilefinch_view_current_url(
            app->browser->view, entry_buffer, sizeof(entry_buffer));
        if (entry_url != NULL) {
            (void) tilefinch_settings_record_reader_site_font_percent(
                profile, entry_url, app->process->presentation.ui.page_font_percent);
        }
    }
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    psp_ui_show_status(
        &app->process->presentation.ui,
        enabled ? "READER SIZE REMEMBERED PER SITE"
                : "READER SIZE MEMORY OFF",
        180);
}

static void psp_setting_basic_fallback(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    if (psp_basic_fallback_setting_apply(
            app->browser->profile, &app->process->presentation.ui,
            intent->setting.value.basic_fallback_mode) == PSP_SETTING_APPLIED)
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
}

static void psp_setting_web_fonts(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    if (psp_web_font_setting_apply(
            app->browser->profile, app->browser->view,
            &app->process->presentation.ui,
            intent->setting.value.web_font_mode) == PSP_SETTING_APPLIED)
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
}

static void psp_setting_browser_ui_scale(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    /* Owner thread, page work paused by the menu: fill the chrome cache
       at the new size before the next frame draws at it. */
    psp_presentation_preload_chrome_scale(
        intent->setting.value.unsigned_value);
    psp_report_chrome_glyph_preload();
    tilefinch_settings_set_ui_scale(
        profile, intent->setting.value.unsigned_value);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
}

static void psp_setting_update_check(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    bool enabled = intent->setting.value.boolean;
    tilefinch_settings_set_update_check_enabled(
        profile, enabled);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
#ifdef TILEFINCH_PSP_LIVE_NETWORK
    /* Re-arm or disarm this boot's deferred check; a check
       already in flight simply completes. */
    psp_update_check_rearm(
        app->update_check,
        enabled && psp_app_update_check_configured(
                       profile, &app->process->config));
#endif
    psp_ui_show_status(
        &app->process->presentation.ui, enabled
            ? "UPDATE CHECK ON" : "UPDATE CHECK OFF",
        180);
}

static void psp_setting_update_channel(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    BrowserUpdateChannel channel = intent->setting.value.update_channel;
    tilefinch_settings_set_update_channel(profile, channel);
    /* An offer belongs to exactly one endpoint. A channel change clears
       it rather than letting stable/beta/developer state bleed across. */
    tilefinch_settings_set_update_check_available_sequence(profile, 0);
    tilefinch_settings_set_update_check_last_unix(profile, 0);
    app->process->presentation.ui.update_release_available = false;
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
#ifdef TILEFINCH_PSP_LIVE_NETWORK
    psp_update_check_rearm(
        app->update_check,
        psp_app_update_check_configured(profile, &app->process->config));
#endif
    psp_ui_show_status(
        &app->process->presentation.ui,
        channel == BROWSER_UPDATE_CHANNEL_BETA
            ? "BETA UPDATES SELECTED"
            : channel == BROWSER_UPDATE_CHANNEL_DEVELOPER
                  ? "DEVELOPER URL - UNSIGNED CODE"
                  : "STABLE UPDATES SELECTED",
        240);
}

static void psp_setting_javascript(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    const uint16_t *engine_frame = app->views->frame;
    bool enabled = intent->setting.value.boolean;
    if (tilefinch_view_work(app->browser->view, TILEFINCH_WORK_LOADING))
        (void)tilefinch_view_stop_navigation(
            app->browser->view, "global JavaScript policy changed");
    bool effective = enabled
        && tilefinch_settings_site_javascript_enabled(
               profile, app->process->presentation.ui.url);
    if (!tilefinch_view_set_javascript(app->browser->view, effective)) {
        app->process->presentation.ui.javascript_enabled =
            tilefinch_settings_javascript_enabled(profile);
        psp_ui_show_status(
            &app->process->presentation.ui, "JAVASCRIPT SETTING UNAVAILABLE", 240);
    } else {
        tilefinch_settings_set_javascript_enabled(profile, enabled);
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
        psp_app_reload_after_setting(
            app, &engine_frame, enabled ? "JAVASCRIPT ON - RELOADING"
                         : "JAVASCRIPT OFF - RELOADING",
            enabled ? "JAVASCRIPT ON" : "JAVASCRIPT OFF",
            "JAVASCRIPT SAVED - RELOAD FAILED", NULL);
    }
}

static void psp_setting_site_javascript(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    const uint16_t *engine_frame = app->views->frame;
    bool enabled = intent->setting.value.boolean;
    /* The helper cancels a pending load only for a change it applies. */
    if (psp_site_javascript_setting_apply(
            app->browser->profile, app->browser->view, &app->process->presentation.ui,
            enabled) == PSP_SETTING_APPLIED) {
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
        psp_app_reload_after_setting(
            app, &engine_frame, enabled ? "SITE JAVASCRIPT ON - RELOADING"
                         : "SITE JAVASCRIPT OFF - RELOADING",
            enabled ? "SITE JAVASCRIPT ON" : "SITE JAVASCRIPT OFF",
            "SITE JAVASCRIPT SAVED - RELOAD FAILED", NULL);
    }
}

static void psp_setting_site_data_allowed(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    const uint16_t *engine_frame = app->views->frame;
    bool allowed = intent->setting.value.boolean;
    if (!allowed && !psp_app_youtube_login_clear(app))
        psp_ui_show_status(&app->process->presentation.ui, "SAVED LOGIN COULD NOT BE REMOVED", 300);
    tilefinch_view_allow_site_data(app->browser->view, allowed);
    tilefinch_settings_set_site_data_allowed(profile, allowed);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    if (tilefinch_view_work(app->browser->view, TILEFINCH_WORK_LOADING))
        (void)tilefinch_view_stop_navigation(
            app->browser->view, "global site-data policy changed");
    psp_app_reload_after_setting(
        app, &engine_frame, allowed ? "SITE DATA ALLOWED - RELOADING"
                     : "SITE DATA BLOCKED - RELOADING",
        allowed ? "SITE DATA ALLOWED" : "SITE DATA BLOCKED",
        "SITE DATA SAVED - RELOAD FAILED", NULL);
}

static void psp_setting_mixed_content_site(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    bool allowed = intent->setting.value.boolean;
    bool previous = tilefinch_view_site_summary(app->browser->view, app->process->presentation.ui.url, false).mixed_content;
    if (tilefinch_view_site_option(
            app->browser->view, app->process->presentation.ui.url, TILEFINCH_SITE_MIXED_CONTENT, allowed)) {
        psp_app_reload_for_site_security_setting(
            app, frame,
            allowed ? "HTTP ALLOWED THIS SESSION - RELOADING"
                    : "MIXED CONTENT BLOCKED - RELOADING",
            allowed ? "HTTP ALLOWED THIS SESSION"
                    : "MIXED CONTENT BLOCKED");
    } else {
        app->process->presentation.ui.mixed_content_site_allowed = previous;
        psp_ui_show_status(&app->process->presentation.ui, "SITE EXCEPTION LIMIT REACHED", 240);
    }
}

/* The unencrypted-audio answer only gates the next audio open, so nothing
   reloads: the page's Play asks, plays or is refused accordingly. */
static void psp_setting_insecure_audio_site(
    PspApp *app, const PspUiIntent *intent)
{
    PspUiState *ui = &app->process->presentation.ui;
    BrowserInsecureAudioAnswer previous =
        tilefinch_view_site_summary(app->browser->view, ui->url, false).insecure_audio;
    BrowserInsecureAudioAnswer answer =
        (BrowserInsecureAudioAnswer) intent->setting.value.unsigned_value;
    if (tilefinch_view_audio_policy(app->browser->view, ui->url, answer)) {
        psp_ui_show_status(
            ui, answer == BROWSER_INSECURE_AUDIO_ALLOWED
                    ? "UNENCRYPTED AUDIO ALLOWED THIS SESSION"
                : answer == BROWSER_INSECURE_AUDIO_DECLINED
                    ? "UNENCRYPTED AUDIO BLOCKED"
                    : "UNENCRYPTED AUDIO WILL ASK", 180);
    } else {
        ui->insecure_audio_site_answer = (unsigned) previous;
        psp_ui_show_status(ui, "SITE EXCEPTION LIMIT REACHED", 240);
    }
}

/* Permissions & controls > Microphone: Ask, Allow or Block for the page's
   origin, remembered in the profile (Ask forgets it). A change takes away
   every "Allow this time" too, and anything but Allow stops a live
   capture now; the page sees the permission change at its next task. */
static void psp_setting_microphone_site(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    PspUiState *ui = &app->process->presentation.ui;
    TilefinchSettings *profile = app->browser->profile;
    MediaCapturePermission previous =
        tilefinch_settings_microphone_site(profile, ui->url);
    unsigned value = intent->setting.value.unsigned_value;
    MediaCapturePermission permission = value == 1u
        ? MEDIA_CAPTURE_PERMISSION_GRANTED
        : value == 2u ? MEDIA_CAPTURE_PERMISSION_DENIED
                      : MEDIA_CAPTURE_PERMISSION_PROMPT;
    if (!tilefinch_settings_set_microphone_site(profile, ui->url, permission)) {
        ui->microphone_site_answer = (uint8_t) previous;
        psp_ui_show_status(ui, "SITE EXCEPTION LIMIT REACHED", 240);
        return;
    }
    psp_profile_store_mark_dirty(&app->browser->profile_store,
                                 frame->ui_sample_us);
    tilefinch_media_capture_permissions_changed();
    if (permission != MEDIA_CAPTURE_PERMISSION_GRANTED
        && tilefinch_media_capture_live()) {
        tilefinch_media_capture_stop(MEDIA_CAPTURE_END_PERMISSION);
        ui->microphone_live = false;
    }
    psp_ui_show_status(
        ui, permission == MEDIA_CAPTURE_PERMISSION_GRANTED
                ? "MICROPHONE ALLOWED ON THIS SITE"
            : permission == MEDIA_CAPTURE_PERMISSION_DENIED
                ? "MICROPHONE BLOCKED ON THIS SITE"
                : "MICROPHONE WILL ASK", 180);
}

static void psp_setting_third_party_cookies_site(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    bool allowed = intent->setting.value.boolean;
    bool previous = tilefinch_settings_third_party_cookie_site_allowed(
        profile, app->process->presentation.ui.url);
    bool session_changed =
        tilefinch_view_site_option(
            app->browser->view, app->process->presentation.ui.url, TILEFINCH_SITE_COOKIES, allowed);
    bool changed = session_changed
        && tilefinch_settings_set_third_party_cookie_site_allowed(
            profile, app->process->presentation.ui.url, allowed);
    if (changed) {
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
        psp_app_reload_for_site_security_setting(
            app, frame,
            allowed ? "3RD-PARTY COOKIES ON - RELOADING"
                    : "3RD-PARTY COOKIES BLOCKED - RELOADING",
            allowed ? "3RD-PARTY COOKIES ALLOWED"
                    : "3RD-PARTY COOKIES BLOCKED");
    } else {
        if (session_changed) {
            (void) tilefinch_view_site_option(
                app->browser->view, app->process->presentation.ui.url, TILEFINCH_SITE_COOKIES, previous);
        }
        app->process->presentation.ui.third_party_cookie_site_allowed = previous;
        psp_ui_show_status(&app->process->presentation.ui, "SITE EXCEPTION LIMIT REACHED", 240);
    }
}

static void psp_setting_search_engine(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    BrowserSearchEngine search_engine =
        intent->setting.value.search_engine;
    tilefinch_settings_set_search_engine(
        profile, search_engine);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    char status[48];
    snprintf(
        status, sizeof(status), "SEARCH ENGINE %s",
        browser_search_engine_name(search_engine));
    psp_ui_show_status(&app->process->presentation.ui, status, 180);
}

static void psp_setting_color_mode(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    PspUiState *ui = &app->process->presentation.ui;
    bool previous_dark = ui->page_dark;
    /* The chrome has already stored the new mode in ui->color_mode. */
    psp_refresh_page_color_mode(ui);
    PspSettingResult result = psp_color_mode_setting_apply(
        app->browser->profile, app->browser->view, ui,
        intent->setting.value.color_mode, previous_dark);
    frame->page_dirty = true;
    if (result == PSP_SETTING_APPLIED)
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
}

static void psp_setting_chrome_theme(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    BrowserChromeTheme theme =
        intent->setting.value.chrome_theme;
    BrowserChromeTheme previous =
        tilefinch_settings_chrome_theme(profile);
    char theme_error[64];
    if (!psp_app_apply_chrome_theme(
            app->process, theme,
            tilefinch_settings_chrome_theme_file(profile),
            theme_error, sizeof(theme_error))) {
        app->process->presentation.ui.chrome_theme = (unsigned) previous;
        psp_ui_theme_select(previous);
        psp_ui_show_status(
            &app->process->presentation.ui,
            theme_error[0] == '\0' ? "CUSTOM THEME INVALID" : theme_error,
            240);
        return;
    }
    tilefinch_settings_set_chrome_theme(profile, theme);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    char status[40];
    snprintf(
        status, sizeof(status), "THEME %s",
        theme == BROWSER_CHROME_THEME_FINCH ? "MIDNIGHT"
        : theme == BROWSER_CHROME_THEME_OCEAN ? "COBALT"
        : theme == BROWSER_CHROME_THEME_PLUM ? "PLUM"
        : theme == BROWSER_CHROME_THEME_EMBER ? "EMBER"
        : theme == BROWSER_CHROME_THEME_LIGHT ? "DAYLIGHT"
        : "CUSTOM");
    psp_ui_show_status(&app->process->presentation.ui, status, 180);
}

static void psp_setting_glyph_language(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    BrowserGlyphLanguage language = intent->setting.value.glyph_language;
    tilefinch_settings_set_glyph_language(profile, language);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    psp_ui_show_status(
        &app->process->presentation.ui,
        language == BROWSER_GLYPH_LANGUAGE_EMBEDDED
            ? "EMBEDDED GLYPHS SELECTED"
            : "LANGUAGE PACK APPLIES AFTER RESTART",
        180);
}

static void psp_setting_glyph_offers_reset(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    (void) intent;
    bool any = tilefinch_settings_glyph_offer_declined_mask(profile) != 0;
    tilefinch_settings_set_glyph_offer_declined_mask(profile, 0);
    if (any)
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
    psp_ui_show_status(
        &app->process->presentation.ui,
        any ? "DECLINED LANGUAGE PACK OFFERS RESET"
            : "NO DECLINED OFFERS TO RESET",
        150);
}

/* Apply the selected preference, then use the common persistence/toast tail. */
static void psp_setting_video_preference(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    const char *status, *preresolve_reason = NULL;
    switch (intent->setting.id) {
    case PSP_UI_SETTING_VIDEO_SCALING: {
        BrowserVideoScaling scaling = intent->setting.value.video_scaling;
        /* The presenters pick this up on the next media open. */
        tilefinch_settings_set_video_scaling(profile, scaling);
        status = scaling == BROWSER_VIDEO_SCALING_SHARP
            ? "VIDEO SCALING SHARP" : "VIDEO SCALING SMOOTH";
        break;
    }
    case PSP_UI_SETTING_YOUTUBE_QUALITY: {
        BrowserYoutubeQuality quality = intent->setting.value.youtube_quality;
        tilefinch_settings_set_youtube_quality(profile, quality);
        status = quality == BROWSER_YOUTUBE_QUALITY_360P
            ? "YOUTUBE QUALITY 360P" : "YOUTUBE QUALITY 240P";
        break;
    }
    case PSP_UI_SETTING_VIDEO_LANGUAGE: {
        BrowserVideoLanguage language = intent->setting.value.video_language;
        tilefinch_settings_set_video_language(profile, language);
        preresolve_reason = "video language changed";
        status = language == BROWSER_VIDEO_LANGUAGE_ORIGINAL
            ? "VIDEO LANGUAGE ORIGINAL - NEXT VIDEO"
            : "VIDEO LANGUAGE SAVED - NEXT VIDEO";
        break;
    }
    case PSP_UI_SETTING_SUBTITLE_LANGUAGE:
        tilefinch_settings_set_subtitle_language(
            profile, intent->setting.value.subtitle_language);
        preresolve_reason = "subtitle language changed";
        status = "SUBTITLE PREF SAVED - CAPTIONS OFF";
        break;
    case PSP_UI_SETTING_ALTERNATE_LANGUAGE: {
        BrowserAlternateLanguage language =
            intent->setting.value.alternate_language;
        tilefinch_settings_set_alternate_language(profile, language);
        preresolve_reason = "alternate language changed";
        status = language == BROWSER_ALTERNATE_LANGUAGE_NONE
            ? "ALTERNATE LANGUAGE OFF"
            : "ALTERNATE LANGUAGE SAVED - NEXT VIDEO";
        break;
    }
    case PSP_UI_SETTING_SUBTITLE_SIZE: {
        BrowserSubtitleSize size = intent->setting.value.subtitle_size;
        tilefinch_settings_set_subtitle_size(profile, size);
        psp_ui_media_set_subtitle_style(
            &app->browser->media.ui, size,
            tilefinch_settings_subtitle_background(profile));
        status = size == BROWSER_SUBTITLE_SIZE_SMALL
            ? "SUBTITLES SMALL" : "SUBTITLES STANDARD";
        break;
    }
    case PSP_UI_SETTING_SUBTITLE_BACKGROUND: {
        BrowserSubtitleBackground background =
            intent->setting.value.subtitle_background;
        tilefinch_settings_set_subtitle_background(profile, background);
        psp_ui_media_set_subtitle_style(
            &app->browser->media.ui,
            tilefinch_settings_subtitle_size(profile), background);
        status = background == BROWSER_SUBTITLE_BACKGROUND_SHADOW
            ? "SUBTITLE BACKGROUND SHADOW" : "SUBTITLE BACKGROUND BOX";
        break;
    }
    default:
        return;
    }
    if (preresolve_reason != NULL)
        psp_youtube_preresolve_reset(
            &app->browser->youtube_preresolve, preresolve_reason);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    psp_ui_show_status(&app->process->presentation.ui, status, 180);
}

static void psp_setting_playback_positions(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    bool clear = intent->setting.id == PSP_UI_SETTING_CLEAR_PLAYBACK_POSITIONS;
    if (clear) tilefinch_settings_clear_playback_positions(profile);
    else tilefinch_settings_set_save_playback_positions(
        profile, intent->setting.value.boolean);
    /* No stale in-memory dirty flag should resurrect a cleared record.
       Continued playback may record a new position only when opted in. */
    psp_media_clear_resume_evidence(&app->browser->media);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    psp_ui_show_status(&app->process->presentation.ui,
        clear ? "PLAYBACK POSITIONS CLEARED"
            : (intent->setting.value.boolean
                ? "SAVE PLAYBACK POSITIONS ON" : "PLAYBACK POSITIONS OFF - CLEARED"),
        180);
}

static void psp_setting_content_blocker_mode(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    const char *content_blocker_path = app->process->storage.content_blocker;
    ContentBlockerMode requested =
        intent->setting.value.content_blocker_mode;
    ContentBlockerMode previous =
        tilefinch_settings_content_blocker_mode(profile);
    if (!tilefinch_view_set_blocker(app->browser->view, requested, content_blocker_path)) {
        ContentBlockerMetrics retained = {0};
        app->process->presentation.ui.content_blocker_mode = (uint8_t)
            (tilefinch_view_blocker_stats(app->browser->view, &retained)
                ? retained.mode : previous);
        app->process->presentation.ui.content_blocker_site_allowed =
            app->process->presentation.ui.content_blocker_mode != CONTENT_BLOCKER_OFF
            && retained.allowed_site_count
                   == tilefinch_settings_content_blocker_allowed_site_count(
                          profile)
            && tilefinch_settings_content_blocker_site_allowed(
                   profile, app->process->presentation.ui.url);
        psp_ui_show_status(
            &app->process->presentation.ui, "CUSTOM LIST NOT AVAILABLE", 240);
    } else {
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
        app->process->presentation.ui.content_blocker_site_allowed =
            requested != CONTENT_BLOCKER_OFF
            && tilefinch_settings_content_blocker_site_allowed(
                   profile, app->process->presentation.ui.url);
        ContentBlockerMetrics blocker_metrics = {0};
        (void) tilefinch_view_blocker_stats(app->browser->view, &blocker_metrics);
        printf(
            "tilefinch-content-blocker: mode=%u rules=%zu "
            "allow-rules=%zu ignored=%zu retained=%zu\n",
            (unsigned) blocker_metrics.mode,
            blocker_metrics.rule_count,
            blocker_metrics.allow_rule_count,
            blocker_metrics.ignored_rule_count,
            blocker_metrics.retained_bytes);
        if (requested == CONTENT_BLOCKER_CUSTOM) {
            char status[64];
            snprintf(status, sizeof(status),
                     blocker_metrics.truncated
                         ? "CUSTOM %u RULES - %u IGNORED - LIST TOO LONG"
                         : "CUSTOM %u RULES - %u IGNORED",
                     (unsigned) blocker_metrics.rule_count,
                     (unsigned) blocker_metrics.ignored_rule_count);
            psp_ui_show_status(&app->process->presentation.ui, status, 180);
        } else {
            psp_ui_show_status(&app->process->presentation.ui,
                               requested == CONTENT_BLOCKER_OFF
                                   ? "CONTENT BLOCKER: OFF"
                                   : "CONTENT BLOCKER: BASIC", 180);
        }
        char entry_buffer[TILEFINCH_URL_CAPACITY];
        const char *entry_url = tilefinch_view_current_url(
            app->browser->view, entry_buffer, sizeof(entry_buffer));
        (void) psp_set_presentation_css(
            app->browser->view, &app->process->presentation.ui, profile,
            app->process->presentation.ui.reader_mode
                || app->process->presentation.ui.basic_mode,
            entry_url == NULL ? app->process->presentation.ui.url : entry_url,
            app->process->presentation.ui.page_font_percent, true);
        (void) psp_engine_views_refresh(app->views, app->browser->view);
        frame->page_dirty = true;
    }
}

/* Applies to the requests that follow; the open page keeps the scripts it
   already has until it is reloaded. */
static void psp_setting_content_blocker_paywall_scripts(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    bool blocked = intent->setting.value.boolean;
    if (!tilefinch_view_set_paywall_scripts(app->browser->view, blocked)) {
        app->process->presentation.ui.content_blocker_paywall_scripts =
            tilefinch_settings_content_blocker_paywall_scripts(app->browser->profile);
        return;
    }
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    psp_ui_show_status(&app->process->presentation.ui,
                       blocked ? "PAYWALL SCRIPTS: BLOCKED"
                               : "PAYWALL SCRIPTS: ALLOWED", 180);
}

static void psp_setting_content_blocker_cosmetic_hiding(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    bool enabled = intent->setting.value.boolean;
    bool previous =
        tilefinch_settings_content_blocker_cosmetic_hiding(profile);
    tilefinch_settings_set_content_blocker_cosmetic_hiding(
        profile, enabled);
    char entry_buffer[TILEFINCH_URL_CAPACITY];
    const char *entry_url = tilefinch_view_current_url(
        app->browser->view, entry_buffer, sizeof(entry_buffer));
    bool applied = psp_set_presentation_css(
        app->browser->view, &app->process->presentation.ui, profile,
        app->process->presentation.ui.reader_mode
            || app->process->presentation.ui.basic_mode,
        entry_url == NULL ? app->process->presentation.ui.url : entry_url,
        app->process->presentation.ui.page_font_percent, true);
    if (!applied) {
        tilefinch_settings_set_content_blocker_cosmetic_hiding(
            profile, previous);
        app->process->presentation.ui.content_blocker_cosmetic_hiding = previous;
        (void) psp_set_presentation_css(
            app->browser->view, &app->process->presentation.ui, profile,
            app->process->presentation.ui.reader_mode
                || app->process->presentation.ui.basic_mode,
            entry_url == NULL ? app->process->presentation.ui.url : entry_url,
            app->process->presentation.ui.page_font_percent, true);
    } else {
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
    }
    (void) psp_engine_views_refresh(app->views, app->browser->view);
    frame->page_dirty = true;
    psp_ui_show_status(
        &app->process->presentation.ui,
        applied ? (enabled ? "PAGE AD HIDING ON"
                           : "PAGE AD HIDING OFF")
                : "PAGE AD HIDING UNAVAILABLE",
        180);
}

static void psp_setting_content_blocker_site_allowed(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    bool desired = intent->setting.value.boolean;
    bool previous =
        tilefinch_settings_content_blocker_site_allowed(
            profile, app->process->presentation.ui.url);
    bool changed =
        tilefinch_settings_set_content_blocker_site_allowed(
            profile, app->process->presentation.ui.url, desired);
    if (changed)
        changed = tilefinch_view_sync_blocker_exceptions(app->browser->view);
    if (!changed) {
        (void) tilefinch_settings_set_content_blocker_site_allowed(
            profile, app->process->presentation.ui.url, previous);
        (void) tilefinch_view_sync_blocker_exceptions(app->browser->view);
        app->process->presentation.ui.content_blocker_site_allowed = previous;
        psp_ui_show_status(
            &app->process->presentation.ui, "SITE ALLOWLIST IS FULL", 240);
    } else {
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
        psp_app_reload_for_site_security_setting(
            app, frame,
            desired ? "SITE ALLOWED - RELOADING"
                    : "BLOCKING SITE - RELOADING",
            desired ? "SITE ALLOWLIST SAVED"
                    : "SITE BLOCKING SAVED");
    }
}

static void psp_setting_cookie_banner_hidden(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    bool hidden = intent->setting.value.boolean;
    bool previous = tilefinch_settings_cookie_banner_hidden(
        profile, app->process->presentation.ui.url);
    bool changed = tilefinch_settings_set_cookie_banner_hidden(
        profile, app->process->presentation.ui.url, hidden);
    char entry_buffer[TILEFINCH_URL_CAPACITY];
    const char *entry_url = tilefinch_view_current_url(
        app->browser->view, entry_buffer, sizeof(entry_buffer));
    const char *url = entry_url == NULL
        ? app->process->presentation.ui.url : entry_url;
    bool applied = changed && psp_set_presentation_css(
        app->browser->view, &app->process->presentation.ui, profile,
        app->process->presentation.ui.reader_mode
            || app->process->presentation.ui.basic_mode, url,
        app->process->presentation.ui.page_font_percent, true);
    if (!applied) {
        (void) tilefinch_settings_set_cookie_banner_hidden(
            profile, app->process->presentation.ui.url, previous);
        app->process->presentation.ui.cookie_banner_hidden = previous;
        (void) psp_set_presentation_css(
            app->browser->view, &app->process->presentation.ui, profile,
            app->process->presentation.ui.reader_mode
                || app->process->presentation.ui.basic_mode, url,
            app->process->presentation.ui.page_font_percent, true);
    } else {
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
    }
    (void) psp_engine_views_refresh(app->views, app->browser->view);
    frame->page_dirty = true;
    psp_ui_show_status(
        &app->process->presentation.ui,
        applied ? (hidden ? "COOKIE NOTICES HIDDEN"
                          : "COOKIE NOTICES SHOWN")
                : "COOKIE NOTICE SETTING UNAVAILABLE",
        180);
}

static void psp_setting_restore_last_page(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    const char *recovery_path = app->process->storage.recovery;
    const char *tab_session_path = app->process->storage.tab_session;
    bool restore = intent->setting.value.boolean;
    tilefinch_settings_set_restore_last_page(
        profile, restore);
    if (restore) {
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
        bool saved = tilefinch_view_checkpoint_recovery(
            app->browser->view, recovery_path, psp_time_us(NULL));
        psp_ui_show_status(
            &app->process->presentation.ui, saved ? "LAST PAGE RESTORE ON"
                       : "RESTORE ON - SAVES NEXT PAGE",
            180);
    } else {
        bool recovery_cleared = tilefinch_view_clear_recovery(app->browser->view, recovery_path);
        bool tabs_cleared = tilefinch_view_clear_tab_session(
            app->browser->view, tab_session_path);
        bool setting_saved = psp_profile_store_commit_edit(
            &app->browser->profile_store, frame->ui_sample_us);
        psp_ui_show_status(
            &app->process->presentation.ui,
            !recovery_cleared || !tabs_cleared
                ? (setting_saved ? "RESTORE OFF - SAVED TABS OR PAGE REMAIN"
                    : "RESTORE OFF THIS RUN - SAVED DATA MAY REMAIN")
                : (!setting_saved ? "RESTORE OFF THIS RUN - SETTING NOT SAVED"
                    : "LAST PAGE RESTORE OFF"), 240);
    }
}

static void psp_setting_tab_hibernation(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    const char *tab_hibernation_path = app->process->storage.tab_hibernation;
    bool enabled = intent->setting.value.boolean;
    bool applied = enabled || tilefinch_view_wake_tabs(app->browser->view, tab_hibernation_path);
    if (!applied) {
        app->process->presentation.ui.tab_hibernation_enabled = true;
        psp_ui_show_status(
            &app->process->presentation.ui, "TAB NEEDS MEMORY BEFORE DISABLING", 240);
    } else {
        tilefinch_settings_set_tab_hibernation_enabled(
            profile, enabled);
        if (!enabled) (void) remove(tab_hibernation_path);
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
        psp_tabs_sync_ui(&app->process->presentation.ui, app->browser->view, &app->process->presentation.tab_view);
        psp_ui_show_status(
            &app->process->presentation.ui,
            enabled ? "TAB HIBERNATION ON"
                    : "TAB HIBERNATION OFF",
            180);
    }
}

static void psp_setting_experimental_voice(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    bool enabled = intent->setting.value.boolean;
    bool applied = psp_text_input_set_voice_enabled(
        &app->process->text_input, enabled);
    if (!applied && enabled) {
        app->process->presentation.ui.experimental_voice_input = false;
        tilefinch_settings_set_experimental_voice_input(
            profile, false);
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
        psp_ui_show_status(
            &app->process->presentation.ui, "VOICE MEMORY IS NOT AVAILABLE", 180);
    } else {
        tilefinch_settings_set_experimental_voice_input(
            profile, enabled);
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
        psp_ui_show_status(
            &app->process->presentation.ui, enabled
                ? "VOICE ON - SQUARE IN A TEXT FIELD"
                : "EXPERIMENTAL VOICE OFF",
            180);
    }
}

static void psp_setting_adaptive_voice_memory(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    bool adaptive = intent->setting.value.boolean;
    tilefinch_settings_set_adaptive_voice_memory(
        profile, adaptive);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    psp_text_input_set_adaptive_voice_memory(
        &app->process->text_input, adaptive);
    psp_ui_show_status(
        &app->process->presentation.ui, adaptive
            ? "VOICE MEMORY ADAPTIVE"
            : "VOICE MEMORY FULL SPEED",
        180);
}

static void psp_setting_text_entry_mode(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    BrowserTextEntryMode mode =
        intent->setting.value.text_entry_mode;
    tilefinch_settings_set_text_entry_mode(profile, mode);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    psp_text_input_set_danzeff_enabled(
        &app->process->text_input, mode == BROWSER_TEXT_ENTRY_DANZEFF);
    psp_ui_show_status(
        &app->process->presentation.ui, mode == BROWSER_TEXT_ENTRY_DANZEFF
            ? "DANZEFF ON - START OPENS IT"
            : "PSP KEYBOARD ON",
        180);
}

static void psp_setting_gamepad_face_mapping(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    TilefinchGamepadFaceMapping mapping =
        intent->setting.value.gamepad_face_mapping;
    tilefinch_settings_set_gamepad_face_mapping(profile, mapping);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    psp_ui_show_status(
        &app->process->presentation.ui,
        mapping == TILEFINCH_GAMEPAD_FACE_O_PRIMARY
            ? "GAME BUTTONS - O IS PRIMARY"
            : "GAME BUTTONS - X IS PRIMARY",
        180);
}

static void psp_setting_persistent_cache_mb(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    const char *persistent_cache_path = app->process->storage.persistent_cache;
    unsigned persistent_cache_mb =
        intent->setting.value.unsigned_value;
    unsigned previous_cache_mb =
        tilefinch_settings_persistent_cache_mb(profile);
    bool removed = true;
    if (persistent_cache_mb == 0
        && app->process->persistent_site_data_available) {
        psp_site_data_restore_cancel_mask(
            &app->interactive->site_data_restore, TILEFINCH_SNAPSHOT_CACHE);
        removed = tilefinch_view_remove_snapshot(app->browser->view,
            persistent_cache_path);
    }
    tilefinch_settings_set_persistent_cache_mb(
        profile, persistent_cache_mb);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    if (!removed
        || !psp_profile_store_flush(&app->browser->profile_store)) {
        tilefinch_settings_set_persistent_cache_mb(
            profile, previous_cache_mb);
        app->process->presentation.ui.persistent_cache_mb = previous_cache_mb;
        psp_ui_show_status(
            &app->process->presentation.ui, !removed
                 ? "CACHE FILE COULD NOT BE REMOVED"
                 : "CACHE SETTING NOT SAVED",
            240);
    } else if (persistent_cache_mb == 0) {
        psp_ui_show_status(&app->process->presentation.ui, "DISK CACHE OFF", 180);
    } else {
        char status[48];
        snprintf(
            status, sizeof(status),
            "DISK CACHE %u MB - SAVES ON EXIT",
            persistent_cache_mb);
        psp_ui_show_status(&app->process->presentation.ui, status, 240);
    }
}

static void psp_setting_live_cache_kib(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    unsigned live_cache_kib =
        intent->setting.value.unsigned_value;
    size_t new_limit = (size_t) live_cache_kib * KIB;
    if (tilefinch_view_cache_limit(app->browser->view, new_limit)) {
        tilefinch_settings_set_live_cache_kib(
            profile, live_cache_kib);
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
        char status[48];
        if (live_cache_kib < 1024u) {
            snprintf(
                status, sizeof(status),
                "MEMORY CACHE %u KB",
                live_cache_kib);
        } else {
            snprintf(
                status, sizeof(status),
                "MEMORY CACHE %u MB",
                live_cache_kib / 1024u);
        }
        psp_ui_show_status(&app->process->presentation.ui, status, 180);
    } else {
        app->process->presentation.ui.live_cache_kib =
            tilefinch_settings_live_cache_kib(profile);
        psp_ui_show_status(
            &app->process->presentation.ui, "MEMORY CACHE SIZE UNAVAILABLE", 240);
    }
}

static void psp_setting_persist_local_storage(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    const char *local_storage_path = app->process->storage.local_storage;
    bool persist = intent->setting.value.boolean;
    bool previous =
        tilefinch_settings_persist_local_storage(profile);
    bool removed = true;
    if (!persist
        && app->process->persistent_site_data_available) {
        psp_site_data_restore_cancel_mask(
            &app->interactive->site_data_restore, TILEFINCH_SNAPSHOT_LOCAL);
        removed = tilefinch_view_remove_snapshot(app->browser->view,
            local_storage_path);
    }
    tilefinch_settings_set_persist_local_storage(
        profile, persist);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    if (!removed
        || !psp_profile_store_flush(&app->browser->profile_store)) {
        tilefinch_settings_set_persist_local_storage(
            profile, previous);
        app->process->presentation.ui.persist_local_storage = previous;
        psp_ui_show_status(
            &app->process->presentation.ui, !removed
                 ? "LOCAL FILE COULD NOT BE REMOVED"
                 : "LOCAL SETTING NOT SAVED",
            240);
    } else {
        psp_ui_show_status(
            &app->process->presentation.ui, persist
                ? "RAM STORAGE SAVED AT EXIT"
                : "RAM STORAGE NOT SAVED AT EXIT",
        240);
    }
}

static void psp_setting_tls_session_persistence(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    bool enabled = intent->setting.value.boolean;
    bool previous =
        tilefinch_settings_tls_session_persistence(profile);
    tilefinch_settings_set_tls_session_persistence(profile, enabled);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    if (!psp_profile_store_flush(&app->browser->profile_store)) {
        tilefinch_settings_set_tls_session_persistence(profile, previous);
        app->process->presentation.ui.tls_session_persistence = previous;
        psp_ui_show_status(
            &app->process->presentation.ui,
            "TLS TICKET SETTING NOT SAVED", 240);
    } else {
        bool store_ok =
            fetch_set_tls_session_persistence_enabled(enabled);
        psp_ui_show_status(
            &app->process->presentation.ui,
            enabled ? "TLS TICKET SAVING ON"
                    : (store_ok ? "TLS TICKET SAVING OFF"
                                : "OFF - OLD TICKETS NOT REMOVED"),
            240);
    }
}

/* The change applies at the next start (psp_custom_roots_* in
   psp_ui_settings.h): the running transport keeps its trust set. */
static void psp_setting_custom_ca_bundle(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    PspUiState *ui = &app->process->presentation.ui;
    bool enabled = intent->setting.value.boolean;
    bool previous = tilefinch_settings_custom_ca_bundle(profile);
    bool same_bundle = false;
    if (enabled) {
        char path[TILEFINCH_INSTALL_PATH_LIMIT];
        TilefinchCaBundleSummary summary = {0};
        bool valid = tilefinch_install_data_path(
                &app->process->install_paths, "custom-roots.pem",
                path, sizeof(path))
            && tilefinch_ca_bundle_validate_file(
                   path, TILEFINCH_CA_BUNDLE_MAX_BYTES, &summary);
        /* A refused allocation says nothing about the file: save the
           choice, and the next start validates it again. */
        if (!valid && summary.error != TILEFINCH_CA_BUNDLE_NO_MEMORY) {
            ui->custom_ca_bundle = previous ? 1u : 0u;
            psp_ui_show_status(ui, "CUSTOM ROOTS MISSING OR INVALID", 240);
            return;
        }
        /* The pin, not the loaded bundle: the transport loads the roots
           with the first HTTPS request, and until then the pin already
           says which bytes this run will trust. */
        uint8_t in_use[TILEFINCH_CA_BUNDLE_SHA256_BYTES];
        same_bundle = valid && fetch_ca_bundle_pinned_digest(in_use)
            && memcmp(in_use, summary.sha256, sizeof(in_use)) == 0;
    }
    tilefinch_settings_set_custom_ca_bundle(profile, enabled);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    if (!psp_profile_store_flush(&app->browser->profile_store)) {
        tilefinch_settings_set_custom_ca_bundle(profile, previous);
        ui->custom_ca_bundle = previous ? 1u : 0u;
        psp_ui_show_status(ui, "CUSTOM ROOTS SETTING NOT SAVED", 240);
        return;
    }
    (void) fetch_tls_session_store_clear();
    psp_custom_roots_changed(ui, enabled, same_bundle);
}

static void psp_setting_save_diagnostic_reports(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    bool enabled = intent->setting.value.boolean;
    tilefinch_settings_set_save_diagnostic_reports(profile, enabled);
    bool storage_ok = psp_failure_report_configure(enabled, !enabled);
    psp_profile_store_mark_dirty(
        &app->browser->profile_store, frame->ui_sample_us);
    psp_ui_show_status(
        &app->process->presentation.ui,
        enabled ? "ERROR REPORT SAVING ON"
                : (storage_ok ? "ERROR REPORT SAVING OFF"
                              : "OFF - OLD REPORT NOT REMOVED"),
        240);
}

static void psp_setting_wifi_diagnostics(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    TilefinchSettings *profile = app->browser->profile;
    bool enabled = intent->setting.value.boolean;
    tilefinch_settings_set_wifi_diagnostics(profile, enabled);
    psp_network_diagnostics_enable(enabled);
    if (!enabled) psp_wifi_diagnostic_clear();
    psp_profile_store_mark_dirty(&app->browser->profile_store, frame->ui_sample_us);
    psp_ui_show_status(&app->process->presentation.ui,
        enabled ? "WI-FI DETAILS IN RAM - RETRY, THEN DIAGNOSTIC QR"
                : "WI-FI DIAGNOSTICS OFF", 240);
}

static void psp_setting_youtube_signin_diagnostics(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    (void) frame;
    bool enabled = intent->setting.value.boolean;
    tilefinch_view_login_diagnostics(app->browser->view, enabled);
    psp_ui_set_diagnostic_qr(&app->process->presentation.ui, NULL);
    tilefinch_diagnostic_qr_destroy(app->process->diagnostic_qr);
    app->process->diagnostic_qr = NULL;
    /* Session-only: enabling collection never writes a profile or log. */
    psp_ui_show_status(&app->process->presentation.ui,
        enabled ? "SIGN-IN COUNTS IN RAM - RETRY, THEN DIAGNOSTIC QR"
                : "SIGN-IN DIAGNOSTICS CLEARED", 240);
}

static void psp_setting_youtube_login(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    psp_app_youtube_login_setting(app, frame, intent->setting.value.unsigned_value);
}

/* A plain on/off setting (psp_ui_settings.c). */
static void psp_setting_bool(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent,
    const PspBoolSetting *setting)
{
    if (psp_bool_setting_apply(
            setting, app->browser->profile, app->browser->view,
            &app->process->presentation.ui,
            intent->setting.value.boolean) == PSP_SETTING_APPLIED)
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
}

void psp_app_apply_setting(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent)
{
    if (intent == NULL || intent->setting.id == PSP_UI_SETTING_NONE) return;
    if (app->interactive->deferred_boot_services_pending) {
        (void) psp_boot_run_deferred_services(
            app->process, app->browser, app->interactive,
            app->process->presentation.ui.url);
    }
    if (psp_app_site_storage_setting(app, frame, intent)) return;
    if (psp_app_heavy_setting(app, frame, intent)) return;
    const PspBoolSetting *bool_setting =
        psp_bool_setting_find(intent->setting.id);
    if (bool_setting != NULL) {
        psp_setting_bool(app, frame, intent, bool_setting);
        return;
    }
    switch (intent->setting.id) {
    case PSP_UI_SETTING_NETWORK_PROFILE:
        psp_setting_network_profile(app, frame, intent);
        break;
    case PSP_UI_SETTING_PAGE_FONT_PERCENT:
        psp_setting_page_font_percent(app, frame, intent);
        break;
    case PSP_UI_SETTING_PAGE_ZOOM:
        psp_setting_page_zoom(app, frame, intent);
        break;
    case PSP_UI_SETTING_READER_FONT:
        psp_setting_reader_font(app, frame, intent);
        break;
    case PSP_UI_SETTING_REMEMBER_READER_SITE_SCALE:
        psp_setting_remember_reader_site_scale(app, frame, intent);
        break;
    case PSP_UI_SETTING_READING:
        tilefinch_settings_set_reading_enabled(app->browser->profile, intent->setting.value.boolean);
        app->process->presentation.ui.reading_enabled = intent->setting.value.boolean;
        psp_profile_store_mark_dirty(&app->browser->profile_store, frame->ui_sample_us);
        break;
    case PSP_UI_SETTING_SITE_IMAGE_MODE:
    case PSP_UI_SETTING_IMAGE_MODE: {
        TilefinchSettings *profile = app->browser->profile;
        PspUiState *ui = &app->process->presentation.ui;
        const char *url = intent->setting.id == PSP_UI_SETTING_SITE_IMAGE_MODE ? ui->url : NULL;
        bool withheld = tilefinch_view_images_deferred(app->browser->view);
        if (tilefinch_settings_set_image_mode(profile, url,
                (PageImageMode)intent->setting.value.unsigned_value)) {
            psp_profile_store_mark_dirty(&app->browser->profile_store, frame->ui_sample_us);
            if (withheld && !tilefinch_view_images_deferred(app->browser->view))
                (void)tilefinch_view_load_images(app->browser->view);
        } else psp_ui_show_status(ui, "SITE LIST FULL", 180);
        ui->image_mode = tilefinch_settings_image_mode(profile, NULL);
        ui->image_site = tilefinch_settings_image_override(profile, ui->url);
        break;
    }
    case PSP_UI_SETTING_SITE_FEED_VIEW:
    case PSP_UI_SETTING_FEED_VIEW: {
        TilefinchSettings *profile = app->browser->profile;
        PspUiState *ui = &app->process->presentation.ui;
        const char *url = intent->setting.id == PSP_UI_SETTING_SITE_FEED_VIEW ? ui->url : NULL;
        if (tilefinch_settings_set_feed_mode(profile, url,
                (FeedMode)intent->setting.value.unsigned_value))
            psp_profile_store_mark_dirty(&app->browser->profile_store, frame->ui_sample_us);
        else psp_ui_show_status(ui, "SITE LIST FULL", 180);
        ui->feed_mode = (unsigned)tilefinch_settings_feed_mode(profile, NULL);
        ui->feed_site = (unsigned)tilefinch_settings_feed_override(profile, ui->url);
        break;
    }
    case PSP_UI_SETTING_BASIC_FALLBACK:
        psp_setting_basic_fallback(app, frame, intent);
        break;
    case PSP_UI_SETTING_WEB_FONTS:
        psp_setting_web_fonts(app, frame, intent);
        break;
    case PSP_UI_SETTING_SCREEN_TIMEOUT: {
        TilefinchSettings *profile = app->browser->profile;
        unsigned mode = intent->setting.value.unsigned_value;
        if (mode < BROWSER_SCREEN_TIMEOUT_MODE_COUNT
            && tilefinch_settings_set_screen_timeout(
                profile, (BrowserScreenTimeoutMode) mode))
            psp_profile_store_mark_dirty(
                &app->browser->profile_store, frame->ui_sample_us);
        app->process->presentation.ui.screen_timeout_mode =
            (unsigned) tilefinch_settings_screen_timeout(profile);
        break;
    }
    case PSP_UI_SETTING_BROWSER_UI_SCALE:
        psp_setting_browser_ui_scale(app, frame, intent);
        break;
    case PSP_UI_SETTING_UPDATE_CHECK:
        psp_setting_update_check(app, frame, intent);
        break;
    case PSP_UI_SETTING_UPDATE_CHANNEL:
        psp_setting_update_channel(app, frame, intent);
        break;
    case PSP_UI_SETTING_JAVASCRIPT:
        psp_setting_javascript(app, frame, intent);
        break;
    case PSP_UI_SETTING_SITE_JAVASCRIPT:
        psp_setting_site_javascript(app, frame, intent);
        break;
    case PSP_UI_SETTING_SITE_DATA_ALLOWED:
        psp_setting_site_data_allowed(app, frame, intent);
        break;
    case PSP_UI_SETTING_MIXED_CONTENT_SITE:
        psp_setting_mixed_content_site(app, frame, intent);
        break;
    case PSP_UI_SETTING_INSECURE_AUDIO_SITE:
        psp_setting_insecure_audio_site(app, intent);
        break;
    case PSP_UI_SETTING_MICROPHONE_SITE:
        psp_setting_microphone_site(app, frame, intent);
        break;
    case PSP_UI_SETTING_THIRD_PARTY_COOKIES_SITE:
        psp_setting_third_party_cookies_site(app, frame, intent);
        break;
    case PSP_UI_SETTING_QUICK_LEFT:
    case PSP_UI_SETTING_QUICK_RIGHT:
        tilefinch_settings_set_quick_search(app->browser->profile,
            intent->setting.id == PSP_UI_SETTING_QUICK_RIGHT,
            (BrowserQuickSearch)intent->setting.value.unsigned_value);
        psp_profile_store_mark_dirty(&app->browser->profile_store, frame->ui_sample_us);
        break;
    case PSP_UI_SETTING_SEARCH_ENGINE:
        psp_setting_search_engine(app, frame, intent);
        break;
    case PSP_UI_SETTING_COLOR_MODE:
        psp_setting_color_mode(app, frame, intent);
        break;
    case PSP_UI_SETTING_CHROME_THEME:
        psp_setting_chrome_theme(app, frame, intent);
        break;
    case PSP_UI_SETTING_GLYPH_LANGUAGE:
        psp_setting_glyph_language(app, frame, intent);
        break;
    case PSP_UI_SETTING_GLYPH_OFFERS_RESET:
        psp_setting_glyph_offers_reset(app, frame, intent);
        break;
    case PSP_UI_SETTING_VIDEO_SCALING:
    case PSP_UI_SETTING_YOUTUBE_QUALITY:
    case PSP_UI_SETTING_VIDEO_LANGUAGE:
    case PSP_UI_SETTING_SUBTITLE_LANGUAGE:
    case PSP_UI_SETTING_ALTERNATE_LANGUAGE:
    case PSP_UI_SETTING_SUBTITLE_SIZE:
    case PSP_UI_SETTING_SUBTITLE_BACKGROUND:
        psp_setting_video_preference(app, frame, intent);
        break;
    case PSP_UI_SETTING_SAVE_PLAYBACK_POSITIONS:
    case PSP_UI_SETTING_CLEAR_PLAYBACK_POSITIONS:
        psp_setting_playback_positions(app, frame, intent);
        break;
    case PSP_UI_SETTING_CONTENT_BLOCKER_MODE:
        psp_setting_content_blocker_mode(app, frame, intent);
        break;
    case PSP_UI_SETTING_CONTENT_BLOCKER_COSMETIC_HIDING:
        psp_setting_content_blocker_cosmetic_hiding(app, frame, intent);
        break;
    case PSP_UI_SETTING_CONTENT_BLOCKER_PAYWALL_SCRIPTS:
        psp_setting_content_blocker_paywall_scripts(app, frame, intent);
        break;
    case PSP_UI_SETTING_CONTENT_BLOCKER_SITE_ALLOWED:
        psp_setting_content_blocker_site_allowed(app, frame, intent);
        break;
    case PSP_UI_SETTING_COOKIE_BANNER_HIDDEN:
        psp_setting_cookie_banner_hidden(app, frame, intent);
        break;
    case PSP_UI_SETTING_RESTORE_LAST_PAGE:
        psp_setting_restore_last_page(app, frame, intent);
        break;
    case PSP_UI_SETTING_TAB_HIBERNATION:
        psp_setting_tab_hibernation(app, frame, intent);
        break;
    case PSP_UI_SETTING_EXPERIMENTAL_VOICE:
        psp_setting_experimental_voice(app, frame, intent);
        break;
    case PSP_UI_SETTING_ADAPTIVE_VOICE_MEMORY:
        psp_setting_adaptive_voice_memory(app, frame, intent);
        break;
    case PSP_UI_SETTING_TEXT_ENTRY_MODE:
        psp_setting_text_entry_mode(app, frame, intent);
        break;
    case PSP_UI_SETTING_GAMEPAD_FACE_MAPPING:
        psp_setting_gamepad_face_mapping(app, frame, intent);
        break;
    case PSP_UI_SETTING_PERSISTENT_CACHE_MB:
        psp_setting_persistent_cache_mb(app, frame, intent);
        break;
    case PSP_UI_SETTING_LIVE_CACHE_KIB:
        psp_setting_live_cache_kib(app, frame, intent);
        break;
    case PSP_UI_SETTING_PERSIST_LOCAL_STORAGE:
        psp_setting_persist_local_storage(app, frame, intent);
        break;
    case PSP_UI_SETTING_TLS_SESSION_PERSISTENCE:
        psp_setting_tls_session_persistence(app, frame, intent);
        break;
    case PSP_UI_SETTING_CUSTOM_CA_BUNDLE:
        psp_setting_custom_ca_bundle(app, frame, intent);
        break;
    case PSP_UI_SETTING_SAVE_DIAGNOSTIC_REPORTS:
        psp_setting_save_diagnostic_reports(app, frame, intent);
        break;
    case PSP_UI_SETTING_WIFI_DIAGNOSTICS:
        psp_setting_wifi_diagnostics(app, frame, intent);
        break;
    case PSP_UI_SETTING_YOUTUBE_SIGNIN_DIAGNOSTICS:
        psp_setting_youtube_signin_diagnostics(app, frame, intent);
        break;
    case PSP_UI_SETTING_YOUTUBE_LOGIN:
        psp_setting_youtube_login(app, frame, intent);
        break;
    default:
        break;
    }
}

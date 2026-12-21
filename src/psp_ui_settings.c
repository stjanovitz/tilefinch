/*
 * Settings shared between the PSP chrome and the app: the plain on/off
 * settings' descriptors, and the profile -> chrome mirror boot fills before
 * the first frame. Host-built with the chrome so both are unit-tested.
 */
#include "tilefinch/psp_ui_settings.h"

#include "tilefinch/build_version.h"

#include <string.h>

#define PSP_UI_BOOL_MIRROR(field) \
    static void psp_ui_mirror_##field(PspUiState *ui, bool enabled) \
    { \
        ui->field = enabled; \
    }

PSP_UI_BOOL_MIRROR(reader_auto_mode)
PSP_UI_BOOL_MIRROR(custom_homepage_enabled)
PSP_UI_BOOL_MIRROR(history_enabled)
PSP_UI_BOOL_MIRROR(color_emoji)
PSP_UI_BOOL_MIRROR(rotate_hint_always)
PSP_UI_BOOL_MIRROR(youtube_compact_results)
PSP_UI_BOOL_MIRROR(youtube_channel_banners)
PSP_UI_BOOL_MIRROR(youtube_channel_switching)
PSP_UI_BOOL_MIRROR(youtube_system_language)
PSP_UI_BOOL_MIRROR(youtube_audio_only)
PSP_UI_BOOL_MIRROR(video_startup_buffering)
PSP_UI_BOOL_MIRROR(resume_offline_downloads)
PSP_UI_BOOL_MIRROR(analog_cursor_enabled)
PSP_UI_BOOL_MIRROR(page_arrow_keys)
PSP_UI_BOOL_MIRROR(link_hint)
PSP_UI_BOOL_MIRROR(youtube_topics)

/* The chrome stores the inverse: offers are on unless switched off. */
static void psp_ui_mirror_glyph_offers(PspUiState *ui, bool enabled)
{
    ui->glyph_offers_off = !enabled;
}

static const PspBoolSetting psp_bool_setting_table[] = {
    {
        .id = PSP_UI_SETTING_READER_AUTO_MODE,
        .profile_get = tilefinch_settings_reader_auto_mode,
        .profile_set = tilefinch_settings_set_reader_auto_mode,
        .ui_set = psp_ui_mirror_reader_auto_mode,
        .on_status = "AUTO READER ON",
        .off_status = "AUTO READER OFF",
        .status_frames = 180
    },
    {
        .id = PSP_UI_SETTING_CUSTOM_HOMEPAGE,
        .profile_get = tilefinch_settings_custom_homepage_enabled,
        .profile_set = tilefinch_settings_set_custom_homepage_enabled,
        .ui_set = psp_ui_mirror_custom_homepage_enabled,
        .on_status = "HOME OPENS MY LINKS",
        .off_status = "HOME OPENS BUILT-IN PAGE",
        .status_frames = 180
    },
    {
        .id = PSP_UI_SETTING_HISTORY,
        .profile_get = tilefinch_settings_history_enabled,
        .profile_set = tilefinch_settings_set_history_enabled,
        .ui_set = psp_ui_mirror_history_enabled,
        .on_status = "URL HISTORY ON",
        .off_status = "URL HISTORY OFF",
        .status_frames = 180
    },
    {
        .id = PSP_UI_SETTING_COLOR_EMOJI,
        .profile_get = tilefinch_settings_color_emoji,
        .profile_set = tilefinch_settings_set_color_emoji,
        .ui_set = psp_ui_mirror_color_emoji,
        .on_status = "COLOR EMOJI APPLIES AFTER RESTART",
        .off_status = "EMBEDDED EMOJI SELECTED",
        .status_frames = 180
    },
    {
        .id = PSP_UI_SETTING_GLYPH_OFFERS,
        .profile_get = tilefinch_settings_glyph_offers_enabled,
        .profile_set = tilefinch_settings_set_glyph_offers_enabled,
        .ui_set = psp_ui_mirror_glyph_offers,
        .on_status = "LANGUAGE PACK OFFERS ON",
        .off_status = "LANGUAGE PACK OFFERS OFF",
        .status_frames = 150
    },
    {
        .id = PSP_UI_SETTING_ROTATE_HINT_ALWAYS,
        .profile_get = tilefinch_settings_rotate_hint_always,
        .profile_set = tilefinch_settings_set_rotate_hint_always,
        .ui_set = psp_ui_mirror_rotate_hint_always,
        .on_status = "ROTATE HINT ALWAYS",
        .off_status = "ROTATE HINT AUTO",
        .status_frames = 150
    },
    {
        .id = PSP_UI_SETTING_YOUTUBE_COMPACT_RESULTS,
        .profile_get = tilefinch_settings_youtube_compact_results,
        .profile_set = tilefinch_settings_set_youtube_compact_results,
        .ui_set = psp_ui_mirror_youtube_compact_results,
        .option = TILEFINCH_POLICY_COMPACT,
        .engine_set = tilefinch_view_set_option,
        .engine_get = tilefinch_view_option,
        .on_status = "YOUTUBE RESULTS COMPACT - RELOAD TO APPLY",
        .off_status = "YOUTUBE RESULTS DETAILED - RELOAD TO APPLY",
        .status_frames = 240
    },
    {
        .id = PSP_UI_SETTING_YOUTUBE_CHANNEL_BANNERS,
        .profile_get = tilefinch_settings_youtube_channel_banners,
        .profile_set = tilefinch_settings_set_youtube_channel_banners,
        .ui_set = psp_ui_mirror_youtube_channel_banners,
        .option = TILEFINCH_POLICY_BANNERS,
        .engine_set = tilefinch_view_set_option,
        .engine_get = tilefinch_view_option,
        .on_status = "CHANNEL BANNERS SHOWN - RELOAD TO APPLY",
        .off_status = "CHANNEL BANNERS HIDDEN - RELOAD TO APPLY",
        .status_frames = 240
    },
    {
        .id = PSP_UI_SETTING_YOUTUBE_SYSTEM_LANGUAGE,
        .profile_get = tilefinch_settings_youtube_system_language,
        .profile_set = tilefinch_settings_set_youtube_system_language,
        .ui_set = psp_ui_mirror_youtube_system_language,
        .option = TILEFINCH_POLICY_SYSTEM_LANGUAGE,
        .engine_set = tilefinch_view_set_option,
        .engine_get = tilefinch_view_option,
        .on_status = "Follow system",
        .off_status = "Interface language",
        .status_frames = 120
    },
    {
        .id = PSP_UI_SETTING_YOUTUBE_CHANNEL_SWITCHING,
        .profile_get = tilefinch_settings_youtube_channel_switching,
        .profile_set = tilefinch_settings_set_youtube_channel_switching,
        .ui_set = psp_ui_mirror_youtube_channel_switching,
        .option = TILEFINCH_POLICY_CHANNELS,
        .engine_set = tilefinch_view_set_option,
        .engine_get = tilefinch_view_option,
        .on_status = "On",
        .off_status = "Off",
        .status_frames = 180
    },
    {
        .id = PSP_UI_SETTING_YOUTUBE_AUDIO_ONLY,
        .profile_get = tilefinch_settings_youtube_audio_only,
        .profile_set = tilefinch_settings_set_youtube_audio_only,
        .ui_set = psp_ui_mirror_youtube_audio_only,
        .on_status = "AUDIO-ONLY ON - NEXT VIDEO",
        .off_status = "AUDIO-ONLY OFF - NEXT VIDEO",
        .status_frames = 180
    },
    {
        .id = PSP_UI_SETTING_VIDEO_STARTUP_BUFFERING,
        .profile_get = tilefinch_settings_video_startup_buffering,
        .profile_set = tilefinch_settings_set_video_startup_buffering,
        .ui_set = psp_ui_mirror_video_startup_buffering,
        .on_status = "VIDEO START BUFFERED",
        .off_status = "VIDEO START IMMEDIATE",
        .status_frames = 180
    },
    {
        .id = PSP_UI_SETTING_RESUME_OFFLINE_DOWNLOADS,
        .profile_get = tilefinch_settings_resume_offline_downloads,
        .profile_set = tilefinch_settings_set_resume_offline_downloads,
        .ui_set = psp_ui_mirror_resume_offline_downloads,
        .on_status = "AUTO-RESUME SAVES ON",
        .off_status = "AUTO-RESUME SAVES OFF",
        .status_frames = 180
    },
    {
        .id = PSP_UI_SETTING_ANALOG_CURSOR,
        .profile_get = tilefinch_settings_analog_cursor_enabled,
        .profile_set = tilefinch_settings_set_analog_cursor_enabled,
        .ui_set = psp_ui_mirror_analog_cursor_enabled,
        .on_status = "ANALOG CURSOR ON",
        .off_status = "ANALOG SCROLLING ON",
        .status_frames = 180
    },
    {
        .id = PSP_UI_SETTING_LINK_HINT,
        .profile_get = tilefinch_settings_link_hint,
        .profile_set = tilefinch_settings_set_link_hint,
        .ui_set = psp_ui_mirror_link_hint,
        .on_status = "On",
        .off_status = "Off",
        .status_frames = 150
    },
    {
        .id = PSP_UI_SETTING_PAGE_ARROW_KEYS,
        .profile_get = tilefinch_settings_page_arrow_keys,
        .profile_set = tilefinch_settings_set_page_arrow_keys,
        .ui_set = psp_ui_mirror_page_arrow_keys,
        .on_status = "On",
        .off_status = "Off",
        .status_frames = 150
    },
    {
        .id = PSP_UI_SETTING_YOUTUBE_TOPICS,
        .profile_get = tilefinch_settings_youtube_topics,
        .profile_set = tilefinch_settings_set_youtube_topics,
        .ui_set = psp_ui_mirror_youtube_topics,
        .option = TILEFINCH_POLICY_TOPICS,
        .engine_set = tilefinch_view_set_option,
        .engine_get = tilefinch_view_option,
        .on_status = "YOUTUBE HOME TOPICS ON",
        .off_status = "YOUTUBE HOME TOPICS OFF - RELOAD TO HIDE",
        .status_frames = 240
    }
};

#define PSP_BOOL_SETTING_COUNT \
    (sizeof(psp_bool_setting_table) / sizeof(psp_bool_setting_table[0]))

const PspBoolSetting *psp_bool_setting_find(PspUiSettingId id)
{
    for (size_t i = 0; i < PSP_BOOL_SETTING_COUNT; i++) {
        if (psp_bool_setting_table[i].id == id)
            return &psp_bool_setting_table[i];
    }
    return NULL;
}

const PspBoolSetting *psp_bool_settings(size_t *count)
{
    if (count != NULL) *count = PSP_BOOL_SETTING_COUNT;
    return psp_bool_setting_table;
}

PspSettingResult psp_bool_setting_apply(
    const PspBoolSetting *setting, TilefinchSettings *profile,
    TilefinchView *view, PspUiState *ui, bool enabled)
{
    bool previous = setting->profile_get(profile);
    setting->profile_set(profile, enabled);
    PspSettingResult result = PSP_SETTING_APPLIED;
    if (setting->profile_get(profile) != enabled) {
        result = PSP_SETTING_PROFILE_REFUSED;
    } else if (setting->engine_set != NULL
               && !setting->engine_set(view, setting->option, enabled)) {
        setting->profile_set(profile, previous);
        result = PSP_SETTING_ENGINE_REFUSED;
    }
    bool in_effect = setting->profile_get(profile);
    if (setting->ui_set != NULL) setting->ui_set(ui, in_effect);
    psp_ui_show_status(
        ui, in_effect ? setting->on_status : setting->off_status,
        setting->status_frames);
    return result;
}

PspSettingResult psp_web_font_setting_apply(
    TilefinchSettings *profile, TilefinchView *view, PspUiState *ui,
    WebFontMode mode)
{
    WebFontMode previous = tilefinch_settings_web_font_mode(profile);
    PspSettingResult result = PSP_SETTING_APPLIED;
    if (!tilefinch_settings_set_web_font_mode(profile, mode)) {
        result = PSP_SETTING_PROFILE_REFUSED;
    } else if (!tilefinch_view_web_fonts(view, mode, NULL)) {
        (void) tilefinch_settings_set_web_font_mode(profile, previous);
        result = PSP_SETTING_ENGINE_REFUSED;
    }
    WebFontMode in_effect = tilefinch_settings_web_font_mode(profile);
    ui->web_font_mode = (unsigned) in_effect;
    psp_ui_show_status(ui,
        in_effect == WEB_FONTS_ON ? "WEBSITE FONTS ON"
            : in_effect == WEB_FONTS_OFF ? "WEBSITE FONTS OFF" : "WEBSITE FONTS SMART", 180);
    return result;
}

PspSettingResult psp_color_mode_setting_apply(
    TilefinchSettings *profile, TilefinchView *view, PspUiState *ui,
    BrowserColorMode mode, bool previous_dark)
{
    BrowserColorMode previous = tilefinch_settings_color_mode(profile);
    tilefinch_settings_set_color_mode(profile, mode);
    PspSettingResult result = PSP_SETTING_APPLIED;
    if (tilefinch_settings_color_mode(profile) != mode) {
        result = PSP_SETTING_PROFILE_REFUSED;
    } else if (!tilefinch_view_set_option(view, TILEFINCH_POLICY_DARK, ui->page_dark)) {
        tilefinch_settings_set_color_mode(profile, previous);
        result = PSP_SETTING_ENGINE_REFUSED;
    }
    if (result != PSP_SETTING_APPLIED) {
        ui->color_mode = tilefinch_settings_color_mode(profile);
        ui->page_dark = previous_dark;
    }
    psp_ui_show_status(
        ui,
        ui->color_mode == BROWSER_COLOR_MODE_AUTO
            ? (ui->page_dark
                   ? "NIGHT MODE AUTO: DARK"
                   : "NIGHT MODE AUTO: LIGHT")
            : (ui->page_dark
                   ? "NIGHT MODE DARK"
                   : "NIGHT MODE LIGHT"),
        180);
    return result;
}

bool psp_color_mode_refresh_apply(
    TilefinchView *view, PspUiState *ui, bool was_dark)
{
    if (ui->page_dark == was_dark) return false;
    if (tilefinch_view_set_option(view, TILEFINCH_POLICY_DARK, ui->page_dark)) return true;
    ui->page_dark = was_dark;
    return false;
}

PspSettingResult psp_web_font_setting_boot(
    TilefinchSettings *profile, TilefinchView *view)
{
    WebFontMode effective = tilefinch_settings_web_font_mode(profile);
    if (tilefinch_view_web_fonts(view, effective, &effective))
        return PSP_SETTING_APPLIED;
    (void)tilefinch_settings_set_web_font_mode(profile, effective);
    return PSP_SETTING_ENGINE_REFUSED;
}

unsigned psp_engine_settings_boot(
    TilefinchSettings *profile, TilefinchView *view, PspUiState *ui)
{
    unsigned refused = 0u;
    if (!tilefinch_view_set_option(view, TILEFINCH_POLICY_DARK, ui->page_dark)) {
        bool dark = tilefinch_view_option(view, TILEFINCH_POLICY_DARK);
        BrowserColorMode mode = tilefinch_settings_color_mode(profile);
        if (mode != BROWSER_COLOR_MODE_AUTO
            && (mode == BROWSER_COLOR_MODE_DARK) != dark)
            tilefinch_settings_set_color_mode(
                profile,
                dark ? BROWSER_COLOR_MODE_DARK : BROWSER_COLOR_MODE_LIGHT);
        ui->color_mode = tilefinch_settings_color_mode(profile);
        ui->page_dark = dark;
        refused++;
    }
    for (size_t i = 0; i < PSP_BOOL_SETTING_COUNT; i++) {
        const PspBoolSetting *setting = &psp_bool_setting_table[i];
        if (setting->engine_set == NULL
            || setting->engine_set(view, setting->option, setting->profile_get(profile)))
            continue;
        setting->profile_set(profile, setting->engine_get(view, setting->option));
        if (setting->ui_set != NULL)
            setting->ui_set(ui, setting->profile_get(profile));
        refused++;
    }
    return refused;
}

PspSettingResult psp_site_javascript_setting_apply(
    TilefinchSettings *profile, TilefinchView *view, PspUiState *ui,
    bool enabled)
{
    bool previous = tilefinch_settings_site_javascript_enabled(profile, ui->url);
    if (previous == enabled) {
        ui->site_javascript_enabled = previous;
        psp_ui_show_status(
            ui, previous ? "SITE JAVASCRIPT ON" : "SITE JAVASCRIPT OFF", 240);
        return PSP_SETTING_UNCHANGED;
    }
    bool changed = tilefinch_settings_set_site_javascript_enabled(
        profile, ui->url, enabled);
    bool effective = tilefinch_settings_javascript_enabled(profile) && enabled;
    /* The engine takes no policy during a load: cancel it only for a
       change, which the caller follows with a reload. */
    if (changed && tilefinch_view_work(view, TILEFINCH_WORK_LOADING))
        (void)tilefinch_view_stop_navigation(
            view, "site JavaScript policy changed");
    if (changed && tilefinch_view_set_javascript(view, effective))
        return PSP_SETTING_APPLIED;
    if (changed) {
        (void) tilefinch_settings_set_site_javascript_enabled(
            profile, ui->url, previous);
    }
    ui->site_javascript_enabled = previous;
    psp_ui_show_status(ui, "SITE JAVASCRIPT SETTING UNAVAILABLE", 240);
    return changed ? PSP_SETTING_ENGINE_REFUSED : PSP_SETTING_PROFILE_REFUSED;
}

static bool scripts_on_for_page(const TilefinchSettings *profile,
                                const PspUiState *ui)
{
    return ui != NULL && tilefinch_settings_javascript_enabled(profile)
        && tilefinch_settings_site_javascript_enabled(profile, ui->url);
}

bool psp_scripts_off_note_stop(TilefinchSettings *profile, const PspUiState *ui)
{
    return scripts_on_for_page(profile, ui)
        && tilefinch_settings_set_site_script_memory_stopped(
               profile, ui->url, true);
}

bool psp_scripts_off_offer_due(const TilefinchSettings *profile,
                               const PspUiState *ui)
{
    return scripts_on_for_page(profile, ui)
        && tilefinch_settings_site_script_memory_stopped(profile, ui->url);
}

PspSettingResult psp_scripts_off_offer_answer(
    TilefinchSettings *profile, TilefinchView *view, PspUiState *ui,
    bool accept)
{
    if (ui == NULL) return PSP_SETTING_PROFILE_REFUSED;
    bool forgot = tilefinch_settings_set_site_script_memory_stopped(
        profile, ui->url, false);
    if (accept) {
        PspSettingResult result = psp_site_javascript_setting_apply(
            profile, view, ui, false);
        if (result == PSP_SETTING_APPLIED) ui->site_javascript_enabled = 0u;
        /* Refused, scripts stay on: the note stays for the next visit. */
        if ((result == PSP_SETTING_PROFILE_REFUSED
             || result == PSP_SETTING_ENGINE_REFUSED) && forgot)
            (void) tilefinch_settings_set_site_script_memory_stopped(
                profile, ui->url, true);
        return result;
    }
    return forgot ? PSP_SETTING_APPLIED : PSP_SETTING_UNCHANGED;
}

static bool scripts_off_session_ignored(const PspScriptsOffSession *session,
                                        const char *site)
{
    for (size_t i = 0; i < session->ignored_count; i++)
        if (strcmp(session->ignored[i], site) == 0) return true;
    return false;
}

bool psp_scripts_off_session_due(const PspScriptsOffSession *session,
                                 const TilefinchSettings *profile,
                                 const PspUiState *ui)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    return session != NULL && ui != NULL
        && content_blocker_site_from_url(ui->url, site)
        && !scripts_off_session_ignored(session, site)
        && psp_scripts_off_offer_due(profile, ui);
}

void psp_scripts_off_session_shown(PspScriptsOffSession *session,
                                   const PspUiState *ui)
{
    if (session == NULL) return;
    if (ui == NULL || !content_blocker_site_from_url(ui->url, session->pending))
        session->pending[0] = '\0';
}

void psp_scripts_off_session_settle(PspScriptsOffSession *session,
                                    const PspUiState *ui, bool page_changed)
{
    if (session == NULL || ui == NULL || session->pending[0] == '\0') return;
    bool showing = ui->toast_kind == PSP_UI_TOAST_SCRIPTS_OFF_OFFER
        && ui->toast_frames != 0;
    if (showing && !page_changed) return;
    if (!scripts_off_session_ignored(session, session->pending)) {
        /* A full list forgets its oldest site. */
        if (session->ignored_count == PSP_SCRIPTS_OFF_IGNORED_SITE_LIMIT) {
            memmove(session->ignored[0], session->ignored[1],
                    (PSP_SCRIPTS_OFF_IGNORED_SITE_LIMIT - 1u)
                        * sizeof(session->ignored[0]));
            session->ignored_count--;
        }
        memcpy(session->ignored[session->ignored_count++], session->pending,
               sizeof(session->pending));
    }
    session->pending[0] = '\0';
}

void psp_scripts_off_session_answered(PspScriptsOffSession *session)
{
    if (session != NULL) session->pending[0] = '\0';
}

PspSettingResult psp_basic_fallback_setting_apply(
    TilefinchSettings *profile, PspUiState *ui, BrowserBasicFallbackMode mode)
{
    PspSettingResult result =
        tilefinch_settings_set_basic_fallback_mode(profile, mode)
            ? PSP_SETTING_APPLIED : PSP_SETTING_PROFILE_REFUSED;
    BrowserBasicFallbackMode in_effect =
        tilefinch_settings_basic_fallback_mode(profile);
    ui->basic_fallback_mode = (unsigned) in_effect;
    psp_ui_show_status(
        ui,
        in_effect == BROWSER_BASIC_FALLBACK_ASK
            ? "BASIC VIEW FALLBACK: ASK"
            : (in_effect == BROWSER_BASIC_FALLBACK_OFF
                   ? "BASIC VIEW FALLBACK OFF"
                   : "BASIC VIEW FALLBACK: AUTOMATIC"),
        180);
    return result;
}

void psp_custom_roots_boot(PspUiState *ui, bool requested, bool checked,
                           bool active)
{
    if (ui == NULL) return;
    ui->custom_ca_bundle = requested ? 1u : 0u;
    ui->custom_ca_bundle_active = active ? 1u : 0u;
    /* A start that does not check the bundle (a trace run) applies the
       saved choice at the next ordinary start. */
    ui->custom_ca_bundle_restart = requested && !checked ? 1u : 0u;
}

const char *psp_custom_roots_notice(const PspUiState *ui)
{
    return ui != NULL && ui->custom_ca_bundle && !ui->custom_ca_bundle_active
            && !ui->custom_ca_bundle_restart
        ? "CUSTOM ROOTS MISSING OR INVALID" : NULL;
}

void psp_custom_roots_changed(PspUiState *ui, bool enabled, bool same_bundle)
{
    if (ui == NULL) return;
    bool active = ui->custom_ca_bundle_active != 0u;
    bool restart = enabled ? !(active && same_bundle) : active;
    ui->custom_ca_bundle = enabled ? 1u : 0u;
    ui->custom_ca_bundle_restart = restart ? 1u : 0u;
    psp_ui_show_status(
        ui,
        enabled ? (restart ? "CUSTOM ROOTS SAVED - RESTART TO APPLY"
                           : "CUSTOM ROOTS ACTIVE")
                : (restart ? "BUNDLED ROOTS SAVED - RESTART TO APPLY"
                           : "BUNDLED ROOTS RESTORED"),
        240);
}

void psp_custom_roots_refused(PspUiState *ui)
{
    if (ui == NULL || !ui->custom_ca_bundle_active) return;
    ui->custom_ca_bundle_active = 0u;
    /* The bundled roots are in use now, which is what Off asks for. */
    ui->custom_ca_bundle_restart = 0u;
    const char *notice = psp_custom_roots_notice(ui);
    if (notice != NULL) psp_ui_show_status(ui, notice, 240);
}

bool psp_custom_roots_disk_cache_saves(const PspUiState *ui)
{
    return ui != NULL && !ui->custom_ca_bundle_active;
}

void psp_app_ui_sync_from_profile(
    PspUiState *ui, const TilefinchSettings *profile)
{
    if (ui == NULL || profile == NULL) return;
    for (size_t i = 0; i < PSP_BOOL_SETTING_COUNT; i++) {
        const PspBoolSetting *setting = &psp_bool_setting_table[i];
        if (setting->ui_set != NULL)
            setting->ui_set(ui, setting->profile_get(profile));
    }
    ui->browser_ui_scale = tilefinch_settings_ui_scale(profile);
    ui->page_font_percent = tilefinch_settings_page_font_percent(profile);
    ui->page_zoom_percent = tilefinch_settings_page_zoom_percent(profile);
    ui->reader_font_serif =
        tilefinch_settings_reader_font(profile) == BROWSER_READER_FONT_SERIF;
    ui->remember_reader_site_scale =
        tilefinch_settings_remember_reader_site_scale(profile);
    ui->feed_mode = (unsigned)tilefinch_settings_feed_mode(profile, NULL);
    ui->feed_site = FEED_INHERIT;
    ui->image_mode = tilefinch_settings_image_mode(profile, NULL);
    ui->reading_enabled = tilefinch_settings_reading_enabled(profile);
    ui->image_site = PAGE_IMAGES_INHERIT;
    ui->basic_fallback_mode =
        (unsigned) tilefinch_settings_basic_fallback_mode(profile);
    ui->web_font_mode = (unsigned) tilefinch_settings_web_font_mode(profile);
    ui->restore_last_page = tilefinch_settings_restore_last_page(profile);
    ui->tab_hibernation_enabled =
        tilefinch_settings_tab_hibernation_enabled(profile);
    ui->adaptive_voice_memory =
        tilefinch_settings_adaptive_voice_memory(profile);
    ui->danzeff_text_input =
        tilefinch_settings_text_entry_mode(profile)
            == BROWSER_TEXT_ENTRY_DANZEFF;
    ui->gamepad_circle_primary =
        tilefinch_settings_gamepad_face_mapping(profile)
            == TILEFINCH_GAMEPAD_FACE_O_PRIMARY;
    ui->persist_local_storage =
        tilefinch_settings_persist_local_storage(profile);
    ui->custom_ca_bundle =
        tilefinch_settings_custom_ca_bundle(profile) ? 1u : 0u;
    ui->keep_compiled_scripts =
        tilefinch_settings_keep_compiled_scripts(profile);
    ui->save_diagnostic_reports =
        tilefinch_settings_save_diagnostic_reports(profile);
    ui->screen_timeout_mode =
        (unsigned) tilefinch_settings_screen_timeout(profile);
    ui->wifi_diagnostics = tilefinch_settings_wifi_diagnostics(profile);
    ui->youtube_login_policy = (uint8_t)
        tilefinch_settings_youtube_login_policy(profile);
    ui->search_engine = tilefinch_settings_search_engine(profile);
    ui->has_search_url = tilefinch_settings_search_url(profile)[0] != '\0';
    ui->quick_left = tilefinch_settings_quick_search(profile, false);
    ui->quick_right = tilefinch_settings_quick_search(profile, true);
    ui->color_mode = tilefinch_settings_color_mode(profile);
    ui->glyph_language = (unsigned) tilefinch_settings_glyph_language(profile);
    ui->ui_language = tilefinch_settings_ui_language(profile);
    ui->youtube_240p =
        tilefinch_settings_youtube_quality(profile)
            == BROWSER_YOUTUBE_QUALITY_240P;
    ui->video_language = (uint8_t) tilefinch_settings_video_language(profile);
    ui->subtitle_language = (uint8_t)
        tilefinch_settings_subtitle_language(profile);
    ui->alternate_language = (uint8_t)
        tilefinch_settings_alternate_language(profile);
    ui->subtitle_size = (uint8_t) tilefinch_settings_subtitle_size(profile);
    ui->subtitle_background = (uint8_t)
        tilefinch_settings_subtitle_background(profile);
    ui->video_scaling_sharp =
        tilefinch_settings_video_scaling(profile) == BROWSER_VIDEO_SCALING_SHARP;
    ui->save_playback_positions =
        tilefinch_settings_save_playback_positions(profile);
    ui->content_blocker_cosmetic_hiding =
        tilefinch_settings_content_blocker_cosmetic_hiding(profile);
    ui->content_blocker_paywall_scripts =
        tilefinch_settings_content_blocker_paywall_scripts(profile);
    ui->update_check_enabled = tilefinch_settings_update_check_enabled(profile);
    ui->update_channel = (uint8_t) tilefinch_settings_update_channel(profile);
    /* A release recorded by an earlier boot's background check stays marked
       until this build's own sequence catches up to it. */
    ui->update_release_available =
        tilefinch_settings_update_check_available_sequence(profile)
            > TILEFINCH_RELEASE_SEQUENCE;
}

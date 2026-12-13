#include "psp_ui_menu.h"

#include "tilefinch/content_blocker.h"
#include "psp_ui_theme.h"

static void menu_disarm_exit(PspUiState *ui)
{
    if (ui->data_clear_confirmation == UI_MENU_EXIT_CONFIRMATION)
        ui->data_clear_confirmation = 0u;
}

static void menu_open_overlay(PspUiState *ui, PspUiScreen screen)
{
    if (ui == NULL) return;
    menu_disarm_exit(ui);
    ui->screen = screen;
    ui->overlay_animation_frames = PSP_THEME_MOTION_PANEL_FRAMES;
    ui->overlay_motion = 0u;
    ui->chrome_visible = true;
}

static void menu_open_child(PspUiState *ui, PspUiScreen screen)
{
    menu_open_overlay(ui, screen);
    if (ui != NULL) ui->overlay_motion = 1u;
}

static void menu_open_parent(PspUiState *ui, PspUiScreen screen)
{
    menu_open_overlay(ui, screen);
    if (ui != NULL) ui->overlay_motion = 2u;
}

static void menu_close(PspUiState *ui)
{
    if (ui == NULL) return;
    menu_disarm_exit(ui);
    ui->screen = (PspUiScreen) ui->base_screen;
}

bool psp_ui_update_priority(PspUiState *ui, const PspUiInput *input)
{
    if (ui == NULL || input == NULL || ui->page_gamepad_capture) return false;
    uint32_t buttons = input->pressed;
    bool admitted = false;
    switch (ui->screen) {
        case PSP_UI_SCREEN_PAGE:
            admitted = (buttons & (PSP_UI_BUTTON_MENU | PSP_UI_BUTTON_TOOLBAR)) != 0
                || (buttons == 0 && ui->analog_cursor_enabled
                    && (input->analog_x < 104 || input->analog_x > 152
                        || input->analog_y < 104 || input->analog_y > 152));
            break;
        case PSP_UI_SCREEN_MENU:
            admitted = (buttons & (PSP_UI_BUTTON_MENU | PSP_UI_BUTTON_TOOLBAR
                | PSP_UI_BUTTON_CANCEL | PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN
                | PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_RIGHT)) != 0
                || ((buttons & PSP_UI_BUTTON_CONFIRM) != 0
                    && (ui->menu_selection == UI_MENU_ROW_TABS
                        || ui->menu_selection == UI_MENU_ROW_PAGE_TOOLS
                        || ui->menu_selection == UI_MENU_ROW_SETTINGS
                        || ui->menu_selection == UI_MENU_ROW_HELP));
            break;
        case PSP_UI_SCREEN_OPTIONS:
            admitted = (buttons & (PSP_UI_BUTTON_MENU | PSP_UI_BUTTON_CANCEL
                | PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN
                | PSP_UI_BUTTON_PAGE_UP | PSP_UI_BUTTON_PAGE_DOWN)) != 0
                || ((buttons & PSP_UI_BUTTON_CONFIRM) != 0
                    && ui->options_group_selection != 6u);
            break;
        case PSP_UI_SCREEN_OPTION_ITEMS:
            admitted = (buttons & (PSP_UI_BUTTON_MENU | PSP_UI_BUTTON_UP
                | PSP_UI_BUTTON_DOWN)) != 0;
            break;
        case PSP_UI_SCREEN_PAGE_TOOLS:
        case PSP_UI_SCREEN_SHARE:
        case PSP_UI_SCREEN_HELP:
        case PSP_UI_SCREEN_TABS:
            admitted = (buttons & (PSP_UI_BUTTON_MENU | PSP_UI_BUTTON_UP
                | PSP_UI_BUTTON_DOWN | PSP_UI_BUTTON_CANCEL)) != 0;
            break;
        default:
            break;
    }
    if (!admitted) return false;
    /* Chords can request page-control capture or another lifecycle action
       before ordinary menu routing. Leave all chords to the main receiver. */
    if (buttons != 0 && (buttons & (buttons - 1u)) != 0) return false;
    PspUiIntent intent = psp_ui_update(ui, input);
    (void) intent; /* Admission above contains only presentation transitions. */
    return true;
}

bool psp_ui_page_work_paused(const PspUiState *ui)
{
    return ui != NULL && ui->screen != PSP_UI_SCREEN_PAGE
        && ui->screen != PSP_UI_SCREEN_FIND
        && !psp_ui_screen_is_native_surface(ui->screen);
}

bool psp_ui_update_priority_with_page_queue(PspUiState *ui,
    const PspUiInput *input, uint8_t *queued_page_inputs)
{
    /* Only presentation state is touched here, regardless of queue depth. */
    PspUiScreen before = ui == NULL ? PSP_UI_SCREEN_PAGE : ui->screen;
    bool handled = psp_ui_update_priority(ui, input);
    if (handled && queued_page_inputs != NULL
        && before == PSP_UI_SCREEN_PAGE && ui->screen != before)
        *queued_page_inputs = 0;
    return handled;
}

void psp_ui_adopt_priority(PspUiState *ui, const PspUiState *snapshot,
                           PspUiScreen original_screen, bool original_chrome_visible)
{
    if (ui == NULL || snapshot == NULL) return;
    /* Never copy URL, title, document geometry, borrowed views, or settings
       over a concurrently completed page transaction. */
    /* Apply interaction deltas, not stale state. A loading reveal made by
       page work must survive cursor-only/menu snapshots. On a conflicting
       screen transition the live lifecycle owner wins. */
    if (ui->screen != original_screen && ui->screen != snapshot->screen) return;
    if (snapshot->screen != original_screen) ui->screen = snapshot->screen;
    if (snapshot->chrome_visible != original_chrome_visible
        && ui->chrome_visible == original_chrome_visible)
        ui->chrome_visible = snapshot->chrome_visible;
    ui->menu_selection = snapshot->menu_selection;
    if (original_screen == PSP_UI_SCREEN_PAGE_TOOLS && ui->outline_checked
        && snapshot->outline_checked && ui->page_tools == snapshot->page_tools) {
        ui->outline_open = snapshot->outline_open;
        ui->history_open = snapshot->history_open;
        ui->outline_selection = snapshot->outline_selection;
    }
    ui->data_clear_confirmation = snapshot->data_clear_confirmation;
    ui->options_selection = snapshot->options_selection;
    ui->options_group_selection = snapshot->options_group_selection;
    ui->tab_selection = snapshot->tab_selection;
    ui->overlay_animation_frames = snapshot->overlay_animation_frames;
    ui->overlay_motion = snapshot->overlay_motion;
    ui->activity_frames = snapshot->activity_frames;
    ui->cursor_x_milli = snapshot->cursor_x_milli;
    ui->cursor_y_milli = snapshot->cursor_y_milli;
    ui->cursor_visible = snapshot->cursor_visible;
    ui->cursor_fade = snapshot->cursor_fade;
    ui->cursor_idle_ms = snapshot->cursor_idle_ms;
}

static bool menu_site_available(const PspUiState *ui)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    return ui != NULL && content_blocker_site_from_url(ui->url, site);
}

static PspUiAction menu_root_action(size_t selection)
{
    static const PspUiAction actions[PSP_UI_MENU_ITEM_COUNT] = {
        PSP_UI_ACTION_HOME,
        PSP_UI_ACTION_NONE, /* Tabs */
        PSP_UI_ACTION_NONE, /* Page tools */
        PSP_UI_ACTION_SHOW_OFFLINE,
        PSP_UI_ACTION_NONE, /* Settings */
        PSP_UI_ACTION_NONE, /* Help */
        PSP_UI_ACTION_EXIT
    };
    return selection < PSP_UI_MENU_ITEM_COUNT
        ? actions[selection] : PSP_UI_ACTION_NONE;
}

static bool menu_handle_escape(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    if ((pressed & PSP_UI_BUTTON_MENU) == 0u) return false;
    ui->cursor_visible = false;
    if (ui->screen == PSP_UI_SCREEN_PAGE
        || psp_ui_screen_is_native_surface(ui->screen)) {
        menu_open_overlay(ui, PSP_UI_SCREEN_MENU);
    } else {
        bool storage_from_site_info = ui->site_storage_from_site_info;
        ui->site_storage_from_site_info = 0u;
        if (ui->screen == PSP_UI_SCREEN_DIAGNOSTIC_QR)
            intent->action = PSP_UI_ACTION_CLOSE_DIAGNOSTIC_QR;
        else if (ui->screen == PSP_UI_SCREEN_SHARE_QR) {
            ui->share_qr = NULL;
            intent->action = PSP_UI_ACTION_CLOSE_SHARE_QR;
        }
        else if (ui->screen == PSP_UI_SCREEN_FAILURE_RECOVERY)
            intent->action = PSP_UI_ACTION_RECOVERY_RETURN;
        else if (ui->screen == PSP_UI_SCREEN_OFFLINE_APP_PREVIEW)
            intent->action = PSP_UI_ACTION_CANCEL_OFFLINE_APP;
        else if (ui->screen == PSP_UI_SCREEN_FILE_DOWNLOAD) {
            intent->action = PSP_UI_ACTION_CANCEL_FILE_DOWNLOAD;
            ui->download_preview = NULL;
        }
        else if (ui->screen == PSP_UI_SCREEN_ZIP_INSTALL) {
            intent->action = PSP_UI_ACTION_CANCEL_ZIP_INSTALL;
            ui->zip_install_preview = NULL;
        }
        else if (ui->screen == PSP_UI_SCREEN_UPDATE_VERSIONS)
            intent->update_versions_closed = true;
        else if (ui->screen == PSP_UI_SCREEN_THEME_OPTIONS)
            intent->theme_catalog_closed = true;
        else if (ui->screen == PSP_UI_SCREEN_STORAGE_OFFER)
            intent->action = PSP_UI_ACTION_STORAGE_OFFER_DECLINE;
        else if (ui->screen == PSP_UI_SCREEN_GLYPH_OFFER)
            intent->glyph_offer_answer = PSP_UI_GLYPH_OFFER_CANCEL;
        else if (ui->screen == PSP_UI_SCREEN_HEAVY_OFFER)
            intent->action = ui->heavy_offer_frame
                ? PSP_UI_ACTION_HEAVY_FRAME_NOT_NOW
                : PSP_UI_ACTION_HEAVY_CANCEL;
        else if (ui->screen == PSP_UI_SCREEN_YOUTUBE_LOGIN)
            intent->action = PSP_UI_ACTION_YOUTUBE_LOGIN_NOT_NOW;
        else if (ui->screen == PSP_UI_SCREEN_FIND) {
            psp_ui_clear_find(ui);
            intent->action = PSP_UI_ACTION_FIND_CLOSE;
        }
        if (ui->screen == PSP_UI_SCREEN_PAGE_TOOLS
            || ui->screen == PSP_UI_SCREEN_SHARE
            || ui->screen == PSP_UI_SCREEN_SHARE_QR
            || ui->screen == PSP_UI_SCREEN_SITE_CONTROLS
            || ui->screen == PSP_UI_SCREEN_PAGE_INFORMATION
            || ui->screen == PSP_UI_SCREEN_OFFLINE_APP_PREVIEW
            || ((ui->screen == PSP_UI_SCREEN_DATA_OPTIONS
                 || ui->screen == PSP_UI_SCREEN_STORAGE_SITE)
                && storage_from_site_info))
            ui->menu_selection = UI_MENU_ROW_PAGE_TOOLS;
        else if (ui->screen == PSP_UI_SCREEN_HELP
                 || ui->screen == PSP_UI_SCREEN_HELP_DETAIL
                 || ui->screen == PSP_UI_SCREEN_DIAGNOSTIC_QR)
            ui->menu_selection = UI_MENU_ROW_HELP;
        else if (ui->screen == PSP_UI_SCREEN_OPTIONS
                 || ui->screen == PSP_UI_SCREEN_OPTION_ITEMS
                 || ui->screen == PSP_UI_SCREEN_THEME_OPTIONS
                 || ui->screen == PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS
                 || ui->screen == PSP_UI_SCREEN_GLYPH_OPTIONS
                 || ui->screen == PSP_UI_SCREEN_UPDATE
                 || ui->screen == PSP_UI_SCREEN_UPDATE_VERSIONS
                 || ui->screen == PSP_UI_SCREEN_DATA_OPTIONS
                 || ui->screen == PSP_UI_SCREEN_STORAGE_SITE)
            ui->menu_selection = UI_MENU_ROW_SETTINGS;
        else if (ui->screen == PSP_UI_SCREEN_TABS)
            ui->menu_selection = UI_MENU_ROW_TABS;
        if (ui->screen == PSP_UI_SCREEN_OFFLINE_APP_PREVIEW)
            ui->offline_app_preview = NULL;
        menu_close(ui);
    }
    intent->visual_changed = true;
    return true;
}

static void menu_update_offline_app_preview(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    if (ui->offline_app_preview != NULL
        && ui->offline_app_preview->operation
               == PSP_UI_OFFLINE_APP_RECOMPILE) {
        /* Offered from Library > Saved: every answer returns there. */
        intent->action = (pressed & PSP_UI_BUTTON_CONFIRM)
            ? PSP_UI_ACTION_RECOMPILE_OFFLINE_APP
            : (pressed & PSP_UI_BUTTON_RELOAD)
            ? PSP_UI_ACTION_OPEN_OFFLINE_APP_ANYWAY
            : (pressed & PSP_UI_BUTTON_CANCEL)
            ? PSP_UI_ACTION_CANCEL_OFFLINE_APP : PSP_UI_ACTION_NONE;
        if (intent->action != PSP_UI_ACTION_NONE) {
            ui->offline_app_preview = NULL;
            menu_close(ui);
            intent->visual_changed = true;
        }
        return;
    }
    if (pressed & PSP_UI_BUTTON_CONFIRM) {
        intent->action = PSP_UI_ACTION_CONFIRM_OFFLINE_APP;
        menu_close(ui);
        ui->offline_app_preview = NULL;
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        intent->action = PSP_UI_ACTION_CANCEL_OFFLINE_APP;
        ui->offline_app_preview = NULL;
        ui->menu_selection = 7u;
        menu_open_parent(ui, PSP_UI_SCREEN_PAGE_TOOLS);
        intent->visual_changed = true;
    }
}

static void menu_update_site_controls(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    if (pressed & PSP_UI_BUTTON_UP) {
        ui->menu_selection = (uint8_t) (
            (ui->menu_selection + UI_SITE_CONTROLS_ITEM_COUNT - 1u)
            % UI_SITE_CONTROLS_ITEM_COUNT);
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_DOWN) {
        ui->menu_selection = (uint8_t) (
            (ui->menu_selection + 1u) % UI_SITE_CONTROLS_ITEM_COUNT);
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CONFIRM) {
        switch (ui->menu_selection) {
            case 0:
                if (ui->javascript_enabled) {
                    ui->site_javascript_enabled =
                        !ui->site_javascript_enabled;
                    intent->setting.id = PSP_UI_SETTING_SITE_JAVASCRIPT;
                    intent->setting.value.boolean =
                        ui->site_javascript_enabled;
                } else {
                    psp_ui_show_status(
                        ui, "JAVASCRIPT IS OFF FOR ALL SITES\n"
                            "SETTINGS > BROWSING & INPUT", 240);
                }
                break;
            case 1:
                if (ui->content_blocker_mode != CONTENT_BLOCKER_OFF
                    && menu_site_available(ui)) {
                    ui->content_blocker_site_allowed =
                        !ui->content_blocker_site_allowed;
                    intent->setting.id =
                        PSP_UI_SETTING_CONTENT_BLOCKER_SITE_ALLOWED;
                    intent->setting.value.boolean =
                        ui->content_blocker_site_allowed;
                } else if (ui->content_blocker_mode == CONTENT_BLOCKER_OFF) {
                    psp_ui_show_status(
                        ui, "CONTENT BLOCKER IS OFF\n"
                            "SETTINGS > PRIVACY & SECURITY", 240);
                } else {
                    psp_ui_show_status(ui, "NOT AVAILABLE ON THIS PAGE",
                                       180);
                }
                break;
            case 2:
                if (menu_site_available(ui)) {
                    ui->cookie_banner_hidden = !ui->cookie_banner_hidden;
                    intent->setting.id =
                        PSP_UI_SETTING_COOKIE_BANNER_HIDDEN;
                    intent->setting.value.boolean =
                        ui->cookie_banner_hidden;
                } else {
                    psp_ui_show_status(ui, "NOT AVAILABLE ON THIS PAGE",
                                       180);
                }
                break;
            case 3:
                ui->reader_site_always = !ui->reader_site_always;
                intent->action = PSP_UI_ACTION_TOGGLE_READER_SITE;
                break;
            case 4:
                ui->third_party_cookie_site_allowed =
                    !ui->third_party_cookie_site_allowed;
                intent->setting.id =
                    PSP_UI_SETTING_THIRD_PARTY_COOKIES_SITE;
                intent->setting.value.boolean =
                    ui->third_party_cookie_site_allowed;
                break;
            case 5:
                ui->mixed_content_site_allowed =
                    !ui->mixed_content_site_allowed;
                intent->setting.id = PSP_UI_SETTING_MIXED_CONTENT_SITE;
                intent->setting.value.boolean =
                    ui->mixed_content_site_allowed;
                break;
            case 6: {
                /* Ask -> Allow -> Block -> Ask, in BrowserInsecureAudioAnswer
                   order; held for this session only. */
                ui->insecure_audio_site_answer =
                    (ui->insecure_audio_site_answer + 1u) % 3u;
                intent->setting.id = PSP_UI_SETTING_INSECURE_AUDIO_SITE;
                intent->setting.value.unsigned_value =
                    ui->insecure_audio_site_answer;
                break;
            }
            case 7:
                /* Ask -> Allow -> Block -> Ask, remembered for the page's
                   origin (MediaCapturePermission order). */
                ui->microphone_site_answer =
                    (uint8_t) ((ui->microphone_site_answer + 1u) % 3u);
                intent->setting.id = PSP_UI_SETTING_MICROPHONE_SITE;
                intent->setting.value.unsigned_value =
                    ui->microphone_site_answer;
                break;
            case 8: {
                /* Ask -> Memory Stick -> RAM only -> Ask; a this-session
                   grant (3) steps to Memory Stick, making it permanent. */
                static const uint8_t next[4] = {
                    BROWSER_SITE_STORAGE_STICK,
                    BROWSER_SITE_STORAGE_MEMORY_ONLY,
                    BROWSER_SITE_STORAGE_ASK,
                    BROWSER_SITE_STORAGE_STICK
                };
                ui->site_storage_state = next[ui->site_storage_state];
                intent->setting.id = PSP_UI_SETTING_SITE_STORAGE_SITE;
                intent->setting.value.unsigned_value =
                    ui->site_storage_state;
                break;
            }
            /* 11, Blocked here, only shows the page's count. */
            case 10:
                if (menu_site_available(ui)) {
                    ui->image_site = (ui->image_site + 1u) % 3u;
                    intent->setting.id = PSP_UI_SETTING_SITE_IMAGE_MODE;
                    intent->setting.value.unsigned_value = ui->image_site;
                } else psp_ui_show_status(ui, "NOT AVAILABLE ON THIS PAGE", 180);
                break;
            case 9:
                if (menu_site_available(ui)) {
                    ui->feed_site = (ui->feed_site + 1u) % 4u;
                    intent->setting.id = PSP_UI_SETTING_SITE_FEED_VIEW;
                    intent->setting.value.unsigned_value = ui->feed_site;
                } else psp_ui_show_status(ui, "NOT AVAILABLE ON THIS PAGE", 180);
                break;
        }
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        if (ui->data_clear_confirmation == 3u) {
            ui->data_clear_confirmation = 0u;
            ui->menu_selection = 0u;
            menu_open_parent(ui, PSP_UI_SCREEN_PAGE_INFORMATION);
        } else {
            ui->menu_selection = 6u;
            menu_open_parent(ui, PSP_UI_SCREEN_PAGE_TOOLS);
        }
        intent->visual_changed = true;
    }
}

static void menu_update_page_information(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    if (pressed & PSP_UI_BUTTON_UP) {
        ui->menu_selection = (uint8_t) (
            (ui->menu_selection + UI_SITE_INFO_ACTION_COUNT - 1u)
            % UI_SITE_INFO_ACTION_COUNT);
        ui->data_clear_confirmation = 0u;
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_DOWN) {
        ui->menu_selection = (uint8_t) (
            (ui->menu_selection + 1u) % UI_SITE_INFO_ACTION_COUNT);
        ui->data_clear_confirmation = 0u;
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CONFIRM) {
        if (ui->menu_selection == 0u) {
            ui->data_clear_confirmation = 3u;
            ui->menu_selection = 0u;
            menu_open_child(ui, PSP_UI_SCREEN_SITE_CONTROLS);
        } else if (ui->menu_selection == UI_SITE_INFO_ROW_SITE_STORAGE) {
            menu_open_child(ui, PSP_UI_SCREEN_DATA_OPTIONS);
            ui->data_clear_confirmation = 0u;
            ui->data_options_selection = 0u;
            ui->site_storage = NULL;
            ui->site_storage_from_site_info = 1u;
            intent->action = PSP_UI_ACTION_SHOW_SITE_STORAGE;
        } else {
            uint8_t confirmation = (uint8_t) (ui->menu_selection + 1u);
            if (ui->data_clear_confirmation != confirmation) {
                ui->data_clear_confirmation = confirmation;
            } else {
                intent->clear_site_data_requested =
                    ui->menu_selection == 2u;
                intent->reset_site_permissions_requested =
                    ui->menu_selection == 3u;
                ui->data_clear_confirmation = 0u;
            }
        }
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        ui->data_clear_confirmation = 0u;
        ui->menu_selection = 6u;
        menu_open_parent(ui, PSP_UI_SCREEN_PAGE_TOOLS);
        intent->visual_changed = true;
    }
}

/* Bit 7 is local to this table, never a saved failure action. */
enum { MENU_FAILURE_RETRY = 0x80u, MENU_FAILURE_SAVED = 0x7fu,
       MENU_FAILURE_FEED = 0x100u };

static const struct {
    unsigned flag;
    PspUiAction action;
    const char *label;
} menu_failure_choices[] = {
    {MENU_FAILURE_RETRY, PSP_UI_ACTION_RELOAD, "Retry"},
    {MENU_FAILURE_FEED, PSP_UI_ACTION_OPEN_FEED, "RSS / Atom"},
    {PSP_UI_FAILURE_BASIC_VIEW, PSP_UI_ACTION_RECOVERY_BASIC, "Show Basic view"},
    {PSP_UI_FAILURE_RELOAD_BASIC, PSP_UI_ACTION_RECOVERY_RELOAD_BASIC, "Reload in Basic view"},
    {PSP_UI_FAILURE_READER, PSP_UI_ACTION_RECOVERY_READER, "Try Reader mode"},
    {PSP_UI_FAILURE_WIFI, PSP_UI_ACTION_CHECK_WIFI_SIGN_IN, "Open Wi-Fi sign-in"},
    {PSP_UI_FAILURE_DISABLE_JAVASCRIPT, PSP_UI_ACTION_RECOVERY_DISABLE_JAVASCRIPT, "Disable JavaScript for this site"},
    {PSP_UI_FAILURE_AUDIO_ONLY, PSP_UI_ACTION_RECOVERY_AUDIO_ONLY, "Use audio-only"},
    {PSP_UI_FAILURE_LOWER_QUALITY, PSP_UI_ACTION_RECOVERY_LOWER_QUALITY, "Lower video quality"},
    {0u, PSP_UI_ACTION_RECOVERY_RETURN, "Return to the last usable page"}
};

static unsigned menu_failure_mask(const PspUiState *ui)
{
    /* Heavy pages omit Retry; Return is always present through its zero
       mask. */
    return (ui->failure_actions & MENU_FAILURE_SAVED)
        | (ui->failure_recovery_heavy ? 0u : MENU_FAILURE_RETRY)
        | (ui->feed_count && (ui->failure_recovery_heavy
            || (ui->failure_actions & PSP_UI_FAILURE_BASIC_VIEW)) ? MENU_FAILURE_FEED : 0u);
}

size_t psp_ui_menu_failure_labels(
    const PspUiState *ui, const char **labels, size_t capacity)
{
    unsigned mask = menu_failure_mask(ui);
    size_t count = 0;
    for (size_t row = 0; row < sizeof(menu_failure_choices)
                                    / sizeof(menu_failure_choices[0]); row++) {
        unsigned flag = menu_failure_choices[row].flag;
        if (flag != 0u && (mask & flag) == 0u) continue;
        if (count == capacity) break;
        if (labels != NULL) labels[count] = menu_failure_choices[row].label;
        count++;
    }
    return count;
}

static PspUiAction menu_failure_action(
    const PspUiState *ui, size_t selected)
{
    unsigned mask = menu_failure_mask(ui);
    for (size_t row = 0; row < sizeof(menu_failure_choices)
                                    / sizeof(menu_failure_choices[0]); row++) {
        unsigned flag = menu_failure_choices[row].flag;
        if (flag == 0u || (mask & flag) != 0u) {
            if (selected-- == 0u) return menu_failure_choices[row].action;
        }
    }
    return PSP_UI_ACTION_RECOVERY_RETURN;
}

static void menu_update_failure_recovery(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    /* Match the visible recovery rows. */
    size_t count = psp_ui_menu_failure_labels(ui, NULL, SIZE_MAX);
    if (pressed & PSP_UI_BUTTON_UP) {
        ui->menu_selection = (uint8_t) (
            (ui->menu_selection + count - 1u) % count);
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_DOWN) {
        ui->menu_selection = (uint8_t) (
            (ui->menu_selection + 1u) % count);
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CONFIRM) {
        intent->action = menu_failure_action(ui, ui->menu_selection);
        if (intent->action == PSP_UI_ACTION_OPEN_FEED && ui->feed_count > 1) {
            intent->action = PSP_UI_ACTION_NONE;
            ui->menu_selection = (uint8_t)(psp_ui_page_tools_count(ui) - ui->feed_count);
            menu_open_child(ui, PSP_UI_SCREEN_PAGE_TOOLS);
        } else menu_close(ui);
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        intent->action = PSP_UI_ACTION_RECOVERY_RETURN;
        menu_close(ui);
        intent->visual_changed = true;
    }
}

static void menu_update_page_tools(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    const PageOutline *list = psp_ui_section_list(ui);
    if (list && list->count) {
        unsigned n = list->count;
        unsigned at = ui->outline_selection;
        if (pressed & PSP_UI_BUTTON_CANCEL) ui->outline_open = ui->history_open = false;
        else if (pressed & PSP_UI_BUTTON_UP) at = at ? at - 1u : n - 1u;
        else if (pressed & PSP_UI_BUTTON_DOWN) at = (at + 1u) % n;
        else if (pressed & (PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_PAGE_UP))
            at = at > 7 ? at - 7 : 0;
        else if (pressed & (PSP_UI_BUTTON_RIGHT | PSP_UI_BUTTON_PAGE_DOWN))
            at = at + 7 < n ? at + 7 : n - 1u;
        else if (pressed & PSP_UI_BUTTON_CONFIRM) {
            if (ui->history_open && at == list->current) {
                ui->history_open = false;
                intent->visual_changed = true;
                return;
            }
            intent->action = ui->history_open ? PSP_UI_ACTION_PICK_HISTORY : PSP_UI_ACTION_JUMP_HEADING;
            intent->list_index = (uint8_t)at;
            ui->outline_open = ui->history_open = false;
            ui->menu_selection = UI_MENU_ROW_PAGE_TOOLS;
            menu_close(ui);
        } else return;
        ui->outline_selection = at;
        intent->visual_changed = true;
        return;
    }
    size_t count = psp_ui_page_tools_count(ui);
    if (ui->menu_selection >= count) ui->menu_selection = 0;
    if (pressed & PSP_UI_BUTTON_UP) {
        ui->menu_selection = (uint8_t) (
            (ui->menu_selection + count - 1u) % count);
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_DOWN) {
        ui->menu_selection = (uint8_t) (
            (ui->menu_selection + 1u) % count);
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CONFIRM) {
        size_t row = psp_ui_page_tools_row(ui, ui->menu_selection);
        if (row == UI_PAGE_TOOLS_ROW_OUTLINE || row == UI_PAGE_TOOLS_ROW_HISTORY) {
            ui->outline_open = row == UI_PAGE_TOOLS_ROW_OUTLINE;
            ui->history_open = row == UI_PAGE_TOOLS_ROW_HISTORY;
            ui->outline_selection = psp_ui_section_list(ui)->current;
            intent->visual_changed = true;
            return;
        }
        if (row == UI_PAGE_TOOLS_ROW_RESUME) {
            intent->action = PSP_UI_ACTION_RESUME_READING;
        } else if (row == UI_PAGE_TOOLS_ROW_IMAGES) {
            intent->action = PSP_UI_ACTION_LOAD_IMAGES;
        } else if (row >= UI_PAGE_TOOLS_ROW_FEED) {
            intent->action = PSP_UI_ACTION_OPEN_FEED;
            intent->list_index = (uint8_t)(row - UI_PAGE_TOOLS_ROW_FEED);
        } else switch (row) {
            case 0: intent->action = PSP_UI_ACTION_OPEN_FIND; break;
            case 1: intent->action = PSP_UI_ACTION_TOGGLE_READER; break;
            case 2: intent->action = PSP_UI_ACTION_TOGGLE_BASIC; break;
            case 3: intent->action = PSP_UI_ACTION_TOGGLE_BOOKMARK; break;
            case 4: intent->action = PSP_UI_ACTION_SAVE_FOR_LATER; break;
            case 5: intent->action = PSP_UI_ACTION_SCREENSHOT; break;
            case 6:
                ui->menu_selection = 0u;
                ui->data_clear_confirmation = 0u;
                menu_open_child(ui, PSP_UI_SCREEN_PAGE_INFORMATION);
                intent->visual_changed = true;
                return;
            case 7: intent->action = PSP_UI_ACTION_INSTALL_OFFLINE_APP; break;
            case 8: intent->action = PSP_UI_ACTION_DOWNLOAD_LINK; break;
            case UI_PAGE_TOOLS_ROW_SHARE:
                ui->menu_selection = 0;
                menu_open_child(ui, PSP_UI_SCREEN_SHARE);
                intent->visual_changed = true;
                return;
            case UI_PAGE_TOOLS_ROW_YOUTUBE:
                intent->action = PSP_UI_ACTION_YOUTUBE_SIGNIN_CONTINUE;
                break;
            case UI_PAGE_TOOLS_ROW_MICROPHONE:
                intent->action = PSP_UI_ACTION_STOP_MICROPHONE;
                break;
            case UI_PAGE_TOOLS_ROW_FULL_PAGE:
                intent->action = PSP_UI_ACTION_TRY_FULL_PAGE;
                break;
        }
        ui->menu_selection = UI_MENU_ROW_PAGE_TOOLS;
        menu_close(ui);
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        ui->menu_selection = UI_MENU_ROW_PAGE_TOOLS;
        menu_open_parent(ui, PSP_UI_SCREEN_MENU);
        intent->visual_changed = true;
    }
}

const PspShareItem psp_share_items[UI_SHARE_ITEM_COUNT] = {
    {"Page QR", PSP_UI_ACTION_SHARE_PAGE}, {"Focused link QR", PSP_UI_ACTION_SHARE_LINK},
    {"Open link in new tab", PSP_UI_ACTION_OPEN_LINK_TAB},
    {"Bookmark link", PSP_UI_ACTION_BOOKMARK_LINK}, {"Copy link", PSP_UI_ACTION_COPY_LINK},
    {"Select text", PSP_UI_ACTION_SELECT_TEXT},
    {"Paste in address bar", PSP_UI_ACTION_PASTE_LINK}
};

static void menu_update_share(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    if (ui->menu_selection >= UI_SHARE_ITEM_COUNT) ui->menu_selection = 0;
    if (pressed & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN)) {
        unsigned step = pressed & PSP_UI_BUTTON_UP ? UI_SHARE_ITEM_COUNT - 1u : 1u;
        ui->menu_selection = (uint8_t) ((ui->menu_selection + step) % UI_SHARE_ITEM_COUNT);
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        ui->menu_selection = UI_PAGE_TOOLS_ROW_SHARE + ui->basic_default_page;
        menu_open_parent(ui, PSP_UI_SCREEN_PAGE_TOOLS);
    } else if (pressed & PSP_UI_BUTTON_CONFIRM) {
        intent->action = psp_share_items[ui->menu_selection].intent;
        /* QR opens only after encoding succeeds. Stay here on refusal. */
        if (intent->action != PSP_UI_ACTION_SHARE_PAGE
            && intent->action != PSP_UI_ACTION_SHARE_LINK) {
            ui->menu_selection = UI_MENU_ROW_PAGE_TOOLS;
            menu_close(ui);
        }
    } else return;
    intent->visual_changed = true;
}

static void menu_update_help(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    if (pressed & PSP_UI_BUTTON_UP) {
        ui->menu_selection = (uint8_t) (
            (ui->menu_selection + UI_HELP_ITEM_COUNT - 1u)
            % UI_HELP_ITEM_COUNT);
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_DOWN) {
        ui->menu_selection = (uint8_t) (
            (ui->menu_selection + 1u) % UI_HELP_ITEM_COUNT);
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CONFIRM) {
        if (ui->menu_selection == 0u) {
            intent->action = PSP_UI_ACTION_CHECK_WIFI_SIGN_IN;
            ui->menu_selection = UI_MENU_ROW_HELP;
            menu_close(ui);
        } else if (ui->menu_selection == 1u) {
            ui->status[0] = '\0';
            ui->toast_frames = 0u;
            menu_open_child(ui, PSP_UI_SCREEN_DIAGNOSTIC_QR);
        } else {
            menu_open_child(ui, PSP_UI_SCREEN_HELP_DETAIL);
        }
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        ui->menu_selection = UI_MENU_ROW_HELP;
        menu_open_parent(ui, PSP_UI_SCREEN_MENU);
        intent->visual_changed = true;
    }
}

static void menu_update_settings(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    if (pressed & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_PAGE_UP)) {
        ui->options_group_selection =
            (ui->options_group_selection + UI_SETTINGS_GROUP_COUNT - 1u)
            % UI_SETTINGS_GROUP_COUNT;
        intent->visual_changed = true;
    } else if (pressed & (PSP_UI_BUTTON_DOWN | PSP_UI_BUTTON_PAGE_DOWN)) {
        ui->options_group_selection =
            (ui->options_group_selection + 1u) % UI_SETTINGS_GROUP_COUNT;
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CONFIRM) {
        if (ui->options_group_selection == 6u) {
            menu_open_child(ui, PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS);
            ui->experimental_options_selection = 0u;
            intent->voice_component_probe_requested = true;
        } else {
            ui->options_selection = psp_ui_menu_option_first_in_group(
                ui->options_group_selection);
            menu_open_child(ui, PSP_UI_SCREEN_OPTION_ITEMS);
        }
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        menu_open_parent(ui, PSP_UI_SCREEN_MENU);
        intent->visual_changed = true;
    }
}

static void menu_update_tabs(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    /* Preserve the pre-extraction global toolbar behavior for this one menu
       screen, which used to be reached after the toolbar branch. */
    if (pressed & PSP_UI_BUTTON_TOOLBAR) {
        ui->cursor_visible = false;
        ui->chrome_visible = !ui->chrome_visible;
        ui->screen = PSP_UI_SCREEN_PAGE;
        intent->visual_changed = true;
        return;
    }
    size_t tab_count = ui->tabs == NULL ? 1u : ui->tabs->count;
    if (tab_count == 0u || tab_count > PSP_UI_TAB_LIMIT) tab_count = 1u;
    bool can_create = ui->tabs != NULL && ui->tabs->can_create
        && tab_count < PSP_UI_TAB_LIMIT;
    size_t row_count = tab_count + (can_create ? 1u : 0u);
    if (pressed & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_LEFT)) {
        ui->tab_selection = (uint8_t) (
            (ui->tab_selection + row_count - 1u) % row_count);
        intent->visual_changed = true;
    } else if (pressed & (PSP_UI_BUTTON_DOWN | PSP_UI_BUTTON_RIGHT)) {
        ui->tab_selection = (uint8_t) (
            (ui->tab_selection + 1u) % row_count);
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CONFIRM) {
        menu_close(ui);
        if (ui->tab_selection < tab_count) {
            intent->action = PSP_UI_ACTION_SWITCH_TAB;
            intent->tab_index = ui->tab_selection;
        } else {
            intent->action = PSP_UI_ACTION_NEW_TAB;
        }
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_RELOAD) {
        if (ui->tab_selection < tab_count && tab_count > 1u) {
            intent->action = PSP_UI_ACTION_CLOSE_TAB;
            intent->tab_index = ui->tab_selection;
            menu_close(ui);
        }
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        menu_open_parent(ui, PSP_UI_SCREEN_MENU);
        intent->visual_changed = true;
    }
}

static void menu_update_root(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    /* These two shortcuts preceded the root-menu branch before extraction. */
    if (pressed & PSP_UI_BUTTON_TOOLBAR) {
        ui->cursor_visible = false;
        ui->chrome_visible = !ui->chrome_visible;
        ui->screen = PSP_UI_SCREEN_PAGE;
        intent->visual_changed = true;
        return;
    }
    if (pressed & PSP_UI_BUTTON_ADDRESS) {
        ui->cursor_visible = false;
        menu_close(ui);
        ui->chrome_visible = true;
        intent->action = PSP_UI_ACTION_OPEN_ADDRESS;
        intent->visual_changed = true;
        return;
    }
    /* Exit waits for a second X on its row; any other press disarms it.
       Frames without a press (a release) leave it armed. */
    bool exit_armed =
        ui->data_clear_confirmation == UI_MENU_EXIT_CONFIRMATION;
    if (pressed != 0u) menu_disarm_exit(ui);
    if (pressed & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_LEFT)) {
        ui->menu_selection = (uint8_t) (
            (ui->menu_selection + PSP_UI_MENU_ITEM_COUNT - 1u)
            % PSP_UI_MENU_ITEM_COUNT);
        intent->visual_changed = true;
    } else if (pressed & (PSP_UI_BUTTON_DOWN | PSP_UI_BUTTON_RIGHT)) {
        ui->menu_selection = (uint8_t) (
            (ui->menu_selection + 1u) % PSP_UI_MENU_ITEM_COUNT);
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CONFIRM) {
        if (ui->menu_selection == UI_MENU_ROW_TABS) {
            menu_open_child(ui, PSP_UI_SCREEN_TABS);
            ui->tab_selection = ui->tabs == NULL ? 0u : ui->tabs->active_index;
        } else if (ui->menu_selection == UI_MENU_ROW_PAGE_TOOLS) {
            ui->menu_selection = 0u;
            menu_open_child(ui, PSP_UI_SCREEN_PAGE_TOOLS);
        } else if (ui->menu_selection == UI_MENU_ROW_SETTINGS) {
            menu_open_child(ui, PSP_UI_SCREEN_OPTIONS);
            ui->options_group_selection = 0u;
        } else if (ui->menu_selection == UI_MENU_ROW_HELP) {
            ui->menu_selection = 0u;
            menu_open_child(ui, PSP_UI_SCREEN_HELP);
        } else if (ui->menu_selection == UI_MENU_ROW_EXIT && !exit_armed) {
            ui->data_clear_confirmation = UI_MENU_EXIT_CONFIRMATION;
        } else {
            menu_close(ui);
            intent->action = menu_root_action(ui->menu_selection);
        }
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        menu_close(ui);
        intent->visual_changed = true;
    }
}

bool psp_ui_menu_update(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    if (ui == NULL || intent == NULL) return false;
    if (menu_handle_escape(ui, pressed, intent)) return true;
    switch (ui->screen) {
        case PSP_UI_SCREEN_ZIP_INSTALL:
            if (pressed & (PSP_UI_BUTTON_CONFIRM | PSP_UI_BUTTON_CANCEL)) {
                intent->action = (pressed & PSP_UI_BUTTON_CANCEL)
                    ? PSP_UI_ACTION_CANCEL_ZIP_INSTALL : PSP_UI_ACTION_CONFIRM_ZIP_INSTALL;
                ui->zip_install_preview = NULL;
                menu_close(ui);
                intent->visual_changed = true;
            }
            return true;
        case PSP_UI_SCREEN_FILE_DOWNLOAD:
            if (pressed & (PSP_UI_BUTTON_CONFIRM | PSP_UI_BUTTON_CANCEL)) {
                intent->action = (pressed & PSP_UI_BUTTON_CANCEL)
                    ? PSP_UI_ACTION_CANCEL_FILE_DOWNLOAD : PSP_UI_ACTION_CONFIRM_FILE_DOWNLOAD;
                ui->download_preview = NULL;
                menu_close(ui);
                intent->visual_changed = true;
            }
            return true;
        case PSP_UI_SCREEN_OFFLINE_APP_PREVIEW:
            menu_update_offline_app_preview(ui, pressed, intent);
            return true;
        case PSP_UI_SCREEN_PAGE_INFORMATION:
            menu_update_page_information(ui, pressed, intent);
            return true;
        case PSP_UI_SCREEN_FAILURE_RECOVERY:
            menu_update_failure_recovery(ui, pressed, intent);
            return true;
        case PSP_UI_SCREEN_HELP_DETAIL:
            if (pressed & PSP_UI_BUTTON_CANCEL) {
                menu_open_parent(ui, PSP_UI_SCREEN_HELP);
                intent->visual_changed = true;
            }
            return true;
        case PSP_UI_SCREEN_SITE_CONTROLS:
            menu_update_site_controls(ui, pressed, intent);
            return true;
        case PSP_UI_SCREEN_PAGE_TOOLS:
            menu_update_page_tools(ui, pressed, intent);
            return true;
        case PSP_UI_SCREEN_SHARE:
            menu_update_share(ui, pressed, intent);
            return true;
        case PSP_UI_SCREEN_SHARE_QR:
            if (pressed & PSP_UI_BUTTON_CANCEL) {
                bool from_page = ui->share_qr && ui->share_qr->from_page;
                ui->share_qr = NULL;
                if (from_page) menu_close(ui);
                else menu_open_parent(ui, PSP_UI_SCREEN_SHARE);
                intent->action = PSP_UI_ACTION_CLOSE_SHARE_QR;
                intent->visual_changed = true;
            }
            return true;
        case PSP_UI_SCREEN_HELP:
            menu_update_help(ui, pressed, intent);
            return true;
        case PSP_UI_SCREEN_OPTIONS:
            menu_update_settings(ui, pressed, intent);
            return true;
        case PSP_UI_SCREEN_TABS:
            menu_update_tabs(ui, pressed, intent);
            return true;
        case PSP_UI_SCREEN_MENU:
            menu_update_root(ui, pressed, intent);
            return true;
        default:
            return false;
    }
}

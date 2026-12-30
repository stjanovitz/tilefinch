/*
 * The browser chrome behind tilefinch/psp_ui.h: state setters, the options
 * model and input. The chrome is five translation units; their map is at
 * the top of src/psp_ui_internal.h.
 */
#include "psp_ui_internal.h"

_Static_assert(TILEFINCH_GLYPH_PACK_COUNT
                   <= PSP_UI_GLYPH_INSTALLED_MASK_BITS,
               "installed glyph packs exceed PspUiState mask width");
_Static_assert(BROWSER_CHROME_THEME_COUNT <= 8,
               "chrome themes exceed PspUiState representation");
_Static_assert(TILEFINCH_UI_LANGUAGE_COUNT <= 16,
               "interface languages exceed PspUiState representation");

_Static_assert(BROWSER_SCREEN_TIMEOUT_MODE_COUNT <= 4,
               "screen timeout mode no longer fits PspUiState");
_Static_assert(BROWSER_VIDEO_LANGUAGE_COUNT <= 16,
               "video language no longer fits PspUiState");
_Static_assert(BROWSER_SUBTITLE_LANGUAGE_COUNT <= 16,
               "subtitle language no longer fits PspUiState");
_Static_assert(BROWSER_ALTERNATE_LANGUAGE_COUNT <= 16,
               "alternate language no longer fits PspUiState");
_Static_assert(BROWSER_SUBTITLE_SIZE_COUNT <= 2
               && BROWSER_SUBTITLE_BACKGROUND_COUNT <= 2,
               "subtitle style no longer fits PspUiState");

/* The IDs above are stable selection indices for input scripts. Append new
   IDs there, and insert them next to their neighbours in this display order. */
static const uint8_t ui_option_order[] = {
    UI_OPTION_BROWSER_UI_SCALE,
    UI_OPTION_PAGE_FONT_PERCENT,
    UI_OPTION_PAGE_ZOOM,
    UI_OPTION_READER_FONT,
    UI_OPTION_REMEMBER_READER_SCALE,
    UI_OPTION_CUSTOM_HOMEPAGE,
    UI_OPTION_HISTORY,
    UI_OPTION_RESTORE_LAST_PAGE,
    UI_OPTION_TAB_HIBERNATION,
    UI_OPTION_EXPERIMENTAL,
    UI_OPTION_TEXT_ENTRY,
    UI_OPTION_ANALOG_CURSOR,
    UI_OPTION_JAVASCRIPT,
    UI_OPTION_SITE_JAVASCRIPT,
    UI_OPTION_SEARCH_ENGINE,
    UI_OPTION_SEARCH_URL,
    UI_OPTION_QUICK_LEFT,
    UI_OPTION_QUICK_RIGHT,
    UI_OPTION_COLOR_MODE,
    UI_OPTION_CHROME_THEME,
    UI_OPTION_LANGUAGE_AND_EMOJI,
    UI_OPTION_VIDEO_SCALING,
    UI_OPTION_YOUTUBE_QUALITY,
    UI_OPTION_YOUTUBE_AUDIO_ONLY,
    UI_OPTION_YOUTUBE_RESULTS,
    UI_OPTION_YOUTUBE_CHANNEL_BANNERS,
    UI_OPTION_YOUTUBE_LANGUAGE,
    UI_OPTION_VIDEO_STARTUP_BUFFERING,
    UI_OPTION_RESUME_DOWNLOADS,
    UI_OPTION_CONTENT_BLOCKER,
    UI_OPTION_COSMETIC_HIDING,
    UI_OPTION_COOKIE_BANNERS,
    UI_OPTION_ALLOW_SITE,
    UI_OPTION_LOAD_ALLOWLIST,
    UI_OPTION_SITE_DATA_ALLOWED,
    UI_OPTION_TLS_SESSION_PERSISTENCE,
    UI_OPTION_CUSTOM_CA_BUNDLE,
    UI_OPTION_MIXED_CONTENT_SITE,
    UI_OPTION_THIRD_PARTY_COOKIES_SITE,
    UI_OPTION_NETWORK_PROFILE,
    UI_OPTION_DIAGNOSTIC_QR,
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
    UI_OPTION_POWER_TEST,
    UI_OPTION_MEDIA_TEST,
#endif
    UI_OPTION_UPDATE_CHECK,
    UI_OPTION_UPDATE,
    UI_OPTION_SITE_DATA,
    UI_OPTION_READER_AUTO_MODE,
    UI_OPTION_VIDEO_LANGUAGE,
    UI_OPTION_GAMEPAD_FACE_MAPPING,
    UI_OPTION_SAVE_PLAYBACK_POSITIONS,
    UI_OPTION_CLEAR_PLAYBACK_POSITIONS,
    UI_OPTION_SAVE_DIAGNOSTIC_REPORTS,
    UI_OPTION_BASIC_FALLBACK,
    UI_OPTION_HEAVY_PAGES,
    UI_OPTION_WIFI_DIAGNOSTICS,
    UI_OPTION_YOUTUBE_TOPICS,
    UI_OPTION_YOUTUBE_LOGIN,
    UI_OPTION_ROTATE_HINT,
    UI_OPTION_WEB_FONTS,
    UI_OPTION_YOUTUBE_SIGNIN_DIAGNOSTICS,
    UI_OPTION_PAYWALL_SCRIPTS,
    UI_OPTION_SCREEN_TIMEOUT,
    UI_OPTION_FEED_VIEW,
    UI_OPTION_IMAGE_MODE,
    UI_OPTION_READING,
    UI_OPTION_LINK_HINT,
    UI_OPTION_PAGE_ARROW_KEYS,
};
_Static_assert(sizeof(ui_option_order) == UI_OPTIONS_ITEM_COUNT
               && UI_OPTION_CUSTOM_CA_BUNDLE + 1 == UI_OPTIONS_ITEM_COUNT,
               "include every settings row in display order");

UiOptionId psp_ui_option_id(size_t selection)
{
    return selection < UI_OPTIONS_ITEM_COUNT ? (UiOptionId)selection : UI_OPTION_BROWSER_UI_SCALE;
}

size_t psp_ui_option_at_display(size_t position)
{
    return ui_option_order[position];
}

static size_t ui_option_display_position(size_t selection)
{
    /* Only needed when stepping through settings, not when painting. */
    for (size_t position = 0; position < UI_OPTIONS_ITEM_COUNT; position++)
        if (psp_ui_option_at_display(position) == selection) return position;
    return 0;
}

static const UiOptionDesc ui_option_descs[] = {
    [UI_OPTION_BROWSER_UI_SCALE] = {"Browser UI",
        "Changes browser controls, not page text", 0},
    [UI_OPTION_PAGE_FONT_PERCENT] = {NULL,
        "Larger page text means more scrolling", 0},
    [UI_OPTION_PAGE_ZOOM] = {"Page zoom",
        "Smaller zoom fits more of the page", 0},
    [UI_OPTION_READER_FONT] = {"Reader font",
        "Typeface used by Reader mode", 0},
    [UI_OPTION_REMEMBER_READER_SCALE] = {"Remember size",
        "Remember Reader size for this site", 0},
    [UI_OPTION_CUSTOM_HOMEPAGE] = {"Home page",
        "Use your bookmark launch page", 1},
    [UI_OPTION_HISTORY] = {"URL history",
        "Keep at most 100 recent addresses", 1},
    [UI_OPTION_RESTORE_LAST_PAGE] = {"Restore page",
        "Restore tabs after a controlled exit", 1},
    [UI_OPTION_TAB_HIBERNATION] = {"Hibernate tab",
        "Trade Memory Stick latency for free RAM", 1},
    [UI_OPTION_EXPERIMENTAL] = {"Experimental",
        "Optional features still being validated", 6},
    [UI_OPTION_TEXT_ENTRY] = {"Keyboard",
        "Danzeff uses analog groups and face buttons", 1},
    [UI_OPTION_ANALOG_CURSOR] = {"Analog cursor",
        "Move a pointer with the analog stick", 1},
    [UI_OPTION_JAVASCRIPT] = {"JavaScript",
        "Run scripts on pages across all sites", 1},
    [UI_OPTION_SITE_JAVASCRIPT] = {"This site JS",
        "Override scripts for the current website", UI_OPTION_NO_GROUP},
    [UI_OPTION_SEARCH_ENGINE] = {"Search",
        "Used when the address is not a URL", 1},
    [UI_OPTION_COLOR_MODE] = {"Night mode",
        "Auto follows the PSP clock", 0},
    [UI_OPTION_CHROME_THEME] = {"Theme",
        "X chooses built-in or data/themes file", 0},
    [UI_OPTION_LANGUAGE_AND_EMOJI] = {"Language & emoji",
        "Optional signed packs; embedded fallback remains", 0},
    [UI_OPTION_VIDEO_SCALING] = {"Video scaling",
        "Smooth uses the graphics chip; Sharp the CPU", 2},
    [UI_OPTION_YOUTUBE_QUALITY] = {"YouTube",
        "360p is sharper; 240p uses less memory", 2},
    [UI_OPTION_YOUTUBE_AUDIO_ONLY] = {"Audio-only",
        "Skip video downloads and decoding on YouTube", 2},
    [UI_OPTION_YOUTUBE_RESULTS] = {"YouTube results",
        "Choose detailed cards or denser rows", 2},
    [UI_OPTION_VIDEO_STARTUP_BUFFERING] = {"Video start",
        "Wait for a stable source prefix before play", 2},
    [UI_OPTION_RESUME_DOWNLOADS] = {"Resume saves",
        "Continue queued saves after startup", 2},
    [UI_OPTION_CONTENT_BLOCKER] = {"Content blocker",
        "Blocks ads and heavy tracking scripts", 3},
    [UI_OPTION_PAYWALL_SCRIPTS] = {"Paywall scripts",
        "Let Basic blocking stop paywall scripts", 3},
    [UI_OPTION_COSMETIC_HIDING] = {"Hide page ads",
        "Hide empty ad spaces in page layout", 3},
    [UI_OPTION_COOKIE_BANNERS] = {"Cookie notices",
        "Hide common cookie notices on this site", UI_OPTION_NO_GROUP},
    [UI_OPTION_ALLOW_SITE] = {"Allow site",
        "Allow this site and reload its content", UI_OPTION_NO_GROUP},
    [UI_OPTION_LOAD_ALLOWLIST] = {"Load allowlist",
        "Read more allowed sites from the stick", 3},
    [UI_OPTION_SITE_DATA_ALLOWED] = {"Cookies & storage",
        "Allow cookies and web storage globally", 3},
    [UI_OPTION_TLS_SESSION_PERSISTENCE] = {"TLS ticket saving",
        "Keep short-lived TLS tickets between starts", 3},
    [UI_OPTION_MIXED_CONTENT_SITE] = {"Mixed HTTP (session)",
        "Compatibility: allow HTTP resources here", UI_OPTION_NO_GROUP},
    [UI_OPTION_THIRD_PARTY_COOKIES_SITE] = {"Third-party cookies",
        "Compatibility: allow unpartitioned cookies here", UI_OPTION_NO_GROUP},
    [UI_OPTION_NETWORK_PROFILE] = {"Wi-Fi profile",
        "Left/right choose; X saves next connection", 4},
    [UI_OPTION_DIAGNOSTIC_QR] = {"Diagnostic QR",
        "Photograph logs without removing the stick", UI_OPTION_NO_GROUP},
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
    [UI_OPTION_POWER_TEST] = {"Power test",
        "Run the controlled clocking test", 4},
    [UI_OPTION_MEDIA_TEST] = {"Video test",
        "Run the controlled video test", 4},
#endif
    [UI_OPTION_UPDATE_CHECK] = {"Update check",
        "Look for new releases once a week", 5},
    [UI_OPTION_UPDATE] = {"Version and update",
        "Check and install a signed release", 5},
    [UI_OPTION_SITE_DATA] = {"Site data & storage",
        "Sites' storage, caches, and clearing", 4},
    [UI_OPTION_READER_AUTO_MODE] = {"Auto Reader",
        "Use Reader automatically on clear matches", 0},
    [UI_OPTION_VIDEO_LANGUAGE] = {"Audio & subtitles",
        "Rank YouTube audio and subtitle tracks", 2},
    [UI_OPTION_GAMEPAD_FACE_MAPPING] = {"Game buttons",
        "Primary face button while Page controls are on", 1},
    [UI_OPTION_SAVE_PLAYBACK_POSITIONS] = {"Save playback position",
        "Remember video positions; Off clears them", 2},
    [UI_OPTION_CLEAR_PLAYBACK_POSITIONS] = {"Clear playback positions",
        "Forget all saved video positions", 2},
    [UI_OPTION_SAVE_DIAGNOSTIC_REPORTS] = {"Save error reports",
        "Write failure details to the Memory Stick", 4},
    [UI_OPTION_BASIC_FALLBACK] = {"Basic view fallback",
        "When page scripts fail and leave it blank", 1},
    [UI_OPTION_HEAVY_PAGES] = {"Heavy pages",
        "When a site needs a large app to start", 1},
    [UI_OPTION_WIFI_DIAGNOSTICS] = {"Wi-Fi diagnostics",
        "Keep connection details in RAM for Diagnostic QR", 4},
    [UI_OPTION_YOUTUBE_TOPICS] = {"YouTube home topics",
        "Load Explore topics after the YouTube search box", 2},
    [UI_OPTION_YOUTUBE_LOGIN] = {"Save YouTube login",
        "Ask, always save, or never save YouTube login", 2},
    [UI_OPTION_ROTATE_HINT] = {"Rotate hint",
        "Auto checks the first five seconds of playback", 2},
    [UI_OPTION_WEB_FONTS] = {"Website fonts",
        "Smart uses built-in fonts when memory is low", 0},
    [UI_OPTION_YOUTUBE_SIGNIN_DIAGNOSTICS] = {"YouTube sign-in diagnostics",
        "Session-only counts; QR excludes browsing logs", 4},
    [UI_OPTION_YOUTUBE_CHANNEL_BANNERS] = {"Channel banners",
        "Hide skips loading each channel's banner image", 2},
    [UI_OPTION_SCREEN_TIMEOUT] = {"Screen timeout",
        "Smart keeps the screen on during video", 4},
    [UI_OPTION_PAGE_ARROW_KEYS] = {"Arrow keys",
        "Send D-pad presses to web pages", 1},
    [UI_OPTION_FEED_VIEW] = {"RSS / Atom", "Page tools", 1},
    [UI_OPTION_QUICK_LEFT] = {NULL, "Home page", 1},
    [UI_OPTION_QUICK_RIGHT] = {NULL, "Home page", 1},
    [UI_OPTION_SEARCH_URL] = {NULL, "X Edit URL   O Back", 1},
    [UI_OPTION_IMAGE_MODE] = {"Page images", "Page tools", 1},
    [UI_OPTION_READING] = {"Reading progress", "Save to the Memory Stick.", 1},
    [UI_OPTION_LINK_HINT] = {"Link hint", "Hold X for options", 1},
    [UI_OPTION_YOUTUBE_LANGUAGE] = {"Language", "YouTube results", 2},
    [UI_OPTION_CUSTOM_CA_BUNDLE] = {"Custom root CAs",
        "Use data/custom-roots.pem", 3},
};
_Static_assert(sizeof(ui_option_descs) / sizeof(ui_option_descs[0])
                   == (size_t) UI_OPTION_CUSTOM_CA_BUNDLE + 1u,
               "every UiOptionId needs a UiOptionDesc");

const UiOptionDesc *psp_ui_option_desc(UiOptionId option)
{
    static const UiOptionDesc none = {NULL, "", 0u};
    return (size_t) option
            < sizeof(ui_option_descs) / sizeof(ui_option_descs[0])
        ? &ui_option_descs[option] : &none;
}

size_t psp_ui_option_group_index(UiOptionId option)
{
    return psp_ui_option_desc(option)->group;
}

size_t psp_ui_menu_option_first_in_group(size_t group)
{
    /* Keyboard choice is the entry point to the browsing group. It used to
       sit behind four unrelated rows even though Start/text-field activation
       is the only way users encounter it, making the shipped Danzeff option
       effectively undiscoverable. Keep the serialized option IDs and the
       remaining navigation order stable; only choose the useful first row. */
    if (group == 1u) {
        for (size_t at = 0; at < UI_OPTIONS_ITEM_COUNT; at++) {
            if (psp_ui_option_id(at) == UI_OPTION_TEXT_ENTRY) return at;
        }
    }
    for (size_t position = 0; position < UI_OPTIONS_ITEM_COUNT; position++) {
        size_t at = psp_ui_option_at_display(position);
        if (psp_ui_option_group_index(psp_ui_option_id(at)) == group) return at;
    }
    return 0u;
}

static size_t ui_option_step_in_group(size_t selection, int direction)
{
    size_t group = psp_ui_option_group_index(psp_ui_option_id(selection));
    size_t position = ui_option_display_position(selection);
    for (size_t visited = 0; visited < UI_OPTIONS_ITEM_COUNT; visited++) {
        position = direction < 0
            ? (position == 0 ? UI_OPTIONS_ITEM_COUNT - 1u : position - 1u)
            : (position + 1u) % UI_OPTIONS_ITEM_COUNT;
        size_t at = psp_ui_option_at_display(position);
        if (psp_ui_option_group_index(psp_ui_option_id(at)) == group) return at;
    }
    return selection;
}

#define UI_CHROME_THEME_CYCLE_COUNT ((unsigned) BROWSER_CHROME_THEME_CUSTOM)

static unsigned ui_chrome_theme_step(unsigned theme, int direction)
{
    int selected = (int) theme;
    int count = (int) UI_CHROME_THEME_CYCLE_COUNT;
    if (selected < 0 || selected >= count) selected = 0;
    selected = (selected + count + direction) % count;
    return (unsigned) selected;
}

static bool ui_has_overlay(const PspUiState *ui)
{
    return ui != NULL && ui->screen != PSP_UI_SCREEN_PAGE;
}

static void ui_open_overlay(PspUiState *ui, PspUiScreen screen)
{
    if (ui == NULL) return;
    ui->screen = screen;
    ui->overlay_animation_frames = PSP_THEME_MOTION_PANEL_FRAMES;
    ui->overlay_motion = 0u;
    ui->chrome_visible = true;
}

static void ui_open_child_overlay(PspUiState *ui, PspUiScreen screen)
{
    ui_open_overlay(ui, screen);
    if (ui != NULL) ui->overlay_motion = 1u;
}

static void ui_open_parent_overlay(PspUiState *ui, PspUiScreen screen)
{
    ui_open_overlay(ui, screen);
    if (ui != NULL) ui->overlay_motion = 2u;
}

/* Dismiss an overlay to whatever surface is actually underneath it. */
static void ui_close_overlay(PspUiState *ui)
{
    if (ui == NULL) return;
    ui->screen = (PspUiScreen) ui->base_screen;
}

bool psp_ui_set_focus_target_label(PspUiState *ui, const char *label,
    uint64_t navigation_generation, uint32_t target_serial)
{
    if (ui == NULL) return false;
    bool valid = ui->screen == PSP_UI_SCREEN_PAGE
        && label != NULL && label[0] != '\0';
    if (!valid) {
        bool changed = ui->focus_label_valid;
        ui->focus_label_valid = false;
        ui->focus_hint_visible = false;
        return changed;
    }
    bool changed = !ui->focus_label_valid
        || ui->focus_navigation_generation != navigation_generation
        || ui->focus_target_serial != target_serial
        || strncmp(ui->focus_label, label, sizeof(ui->focus_label)) != 0;
    /* The label shares its storage with the overlays' strings. */
    ui->network_profile_label_valid = false;
    ui->focus_label_valid = true;
    if (!changed) return false;
    copy_string(ui->focus_label, sizeof(ui->focus_label), label);
    ui->focus_navigation_generation = navigation_generation;
    ui->focus_target_serial = target_serial;
    if (!ui->chrome_visible) {
        ui->focus_hint_visible = true;
        if (ui->activity_frames == 0)
            ui->activity_frames = UI_AUTOHIDE_FRAMES;
    }
    return true;
}

bool psp_ui_set_focus_label(PspUiState *ui, const char *label)
{
    return psp_ui_set_focus_target_label(ui, label, 0, 0);
}

bool psp_ui_content_blocker_site_available(const PspUiState *ui)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    return ui != NULL && content_blocker_site_from_url(ui->url, site);
}

PspUiToolbarGestureResult psp_ui_toolbar_gesture_update(
    PspUiToolbarGesture *gesture, bool held, bool page_eligible,
    unsigned elapsed_ms)
{
    if (gesture == NULL) return PSP_UI_TOOLBAR_GESTURE_NONE;
    PspUiToolbarGestureResult result = PSP_UI_TOOLBAR_GESTURE_NONE;
    if (held && !gesture->held) {
        /* elapsed_ms precedes this first observation: charging it can turn
           a tap after a slow layout into an immediate Reader hold. */
        gesture->hold_ms = 0;
        gesture->triggered = false;
        gesture->started_on_page = page_eligible;
    }
    else if (held && gesture->started_on_page) {
        unsigned remaining = 700u - gesture->hold_ms;
        gesture->hold_ms += elapsed_ms < remaining ? elapsed_ms : remaining;
        if (gesture->hold_ms == 700u && !gesture->triggered) {
            gesture->triggered = true;
            result = PSP_UI_TOOLBAR_GESTURE_READER;
        }
    } else if (!held && gesture->held) {
        if (gesture->started_on_page && !gesture->triggered)
            result = PSP_UI_TOOLBAR_GESTURE_TAP;
        gesture->hold_ms = 0;
        gesture->triggered = false;
        gesture->started_on_page = false;
    }
    gesture->held = held;
    return result;
}

bool psp_ui_filter_toolbar_input(PspUiToolbarInputState *state, PspUiInput *input,
                                bool page_eligible, uint64_t now_ms)
{
    if (state == NULL || input == NULL) return false;
    uint64_t delta = now_ms >= state->sample_ms ? now_ms - state->sample_ms : 0;
    state->sample_ms = now_ms;
    bool held = (input->held & PSP_UI_BUTTON_TOOLBAR) != 0;
    PspUiToolbarGestureResult result = psp_ui_toolbar_gesture_update(
        &state->gesture, held, page_eligible,
        (unsigned) (delta > 700u ? 700u : delta));
    if (held && state->gesture.started_on_page)
        input->pressed &= ~PSP_UI_BUTTON_TOOLBAR;
    else if (result == PSP_UI_TOOLBAR_GESTURE_TAP)
        input->pressed |= PSP_UI_BUTTON_TOOLBAR;
    return result == PSP_UI_TOOLBAR_GESTURE_READER;
}

/* Both the cooperative input owner and the ordinary loop see Triangle.
   Only the ordinary loop can rescale a committed page. */
bool psp_ui_page_toolbar(PspUiToolbarInputState *state, PspUiInput *input,
                         const PspUiState *ui, uint64_t now_ms)
{
    bool page = ui && ui->screen == PSP_UI_SCREEN_PAGE;
    bool reader = psp_ui_filter_toolbar_input(state, input, page, now_ms);
    if (!state || !input) return reader;
    /* Don't let a slow turn (or releasing Triangle first) start a repeat
       in the new orientation. */
    if (state->consume_up) {
        state->consume_up = (input->held & PSP_UI_BUTTON_UP) != 0;
        input->held &= ~PSP_UI_BUTTON_UP;
    }
    if (!page || ui->page_gamepad_capture || ui->page_fullscreen
        || psp_ui_glyph_offer_visible(ui))
        return reader;
    if (!ui->portrait && state->gesture.started_on_page && state->gesture.held
        && !state->gesture.triggered && (input->held & PSP_UI_BUTTON_UP)) {
        state->gesture.triggered = true;
        state->portrait_pending = true;
        state->consume_up = true;
        input->held &= ~PSP_UI_BUTTON_UP;
        input->pressed &= ~PSP_UI_BUTTON_UP;
    } else if (ui->portrait && (input->pressed & PSP_UI_BUTTON_TOOLBAR)) {
        state->portrait_pending = true;
        input->pressed &= ~PSP_UI_BUTTON_TOOLBAR;
    }
    return reader;
}

static uint32_t portrait_arrows(uint32_t buttons)
{
    uint32_t result = buttons & ~(PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN
        | PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_RIGHT);
    if (buttons & PSP_UI_BUTTON_UP) result |= PSP_UI_BUTTON_LEFT;
    if (buttons & PSP_UI_BUTTON_DOWN) result |= PSP_UI_BUTTON_RIGHT;
    if (buttons & PSP_UI_BUTTON_LEFT) result |= PSP_UI_BUTTON_DOWN;
    if (buttons & PSP_UI_BUTTON_RIGHT) result |= PSP_UI_BUTTON_UP;
    return result;
}

PspUiInput psp_ui_portrait_input(PspUiInput input)
{
    input.held = portrait_arrows(input.held);
    input.pressed = portrait_arrows(input.pressed);
    uint8_t x = input.analog_x;
    input.analog_x = input.analog_y;
    input.analog_y = (uint8_t) (255u - x);
    return input;
}

void psp_ui_init(PspUiState *ui)
{
    if (ui == NULL) return;
    memset(ui, 0, sizeof(*ui));
    ui->chrome_visible = true;
    ui->quick_left = QUICK_SEARCH_PROVIDER;
    ui->quick_right = QUICK_SEARCH_WIKIPEDIA;
    ui->progress_per_mille = -1;
    ui->update_progress_per_mille = -1;
    ui->activity_frames = UI_AUTOHIDE_FRAMES;
    ui->browser_ui_scale = 1;
    ui->page_font_percent = 100;
    ui->page_zoom_percent = VIEWPORT_PAGE_ZOOM_DEFAULT;
    ui->web_font_mode = WEB_FONTS_SMART;
    ui->analog_cursor_enabled = true;
    ui->link_hint = true;
    ui->youtube_topics = true;
    ui->youtube_compact_results = true;
    ui->youtube_channel_banners = true;
    ui->javascript_enabled = 1u;
    ui->site_javascript_enabled = 1u;
    ui->site_data_allowed = 1u;
    ui->content_blocker_mode = CONTENT_BLOCKER_BASIC;
    ui->content_blocker_cosmetic_hiding = true;
    ui->cookie_banner_hidden = true;
    ui->update_check_enabled = true;
    /* Frontends replace this from the profile before the menu is shown. */
    ui->live_cache_kib = 512u;
    ui->cursor_x_milli = 240000;
    ui->cursor_y_milli = 136000;
    copy_string(ui->title, sizeof(ui->title), "TILEFINCH");
    copy_string(ui->status, sizeof(ui->status),
                "START SEARCH/URL   SELECT MENU");
    copy_string(
        ui->update_status, sizeof(ui->update_status),
        "PRESS X TO CHECK FOR UPDATES");
    copy_string(
        ui->update_primary_label, sizeof(ui->update_primary_label),
        "CHECK NOW");
}

void psp_ui_set_page(PspUiState *ui, const char *title, const char *url,
                     bool secure)
{
    if (ui == NULL) return;
    /* The title is page text wherever it is shown (address field, tabs):
       its placeholder is the catalog's logical text. */
    copy_string(ui->title, sizeof(ui->title),
                title == NULL || title[0] == '\0'
                    ? tilefinch_ui_logical_text("UNTITLED PAGE") : title);
    copy_string(ui->url, sizeof(ui->url), url);
    ui->secure = secure;
}

void psp_ui_set_network_profile(
    PspUiState *ui, unsigned profile, const char *ssid)
{
    if (ui == NULL) return;
    if (profile < 1u || profile > 100u) profile = 1u;
    ui->network_profile = profile;
    if (ssid != NULL && ssid[0] != '\0') {
        /* The value column is deliberately compact. Retain the profile
           number for support reports even when a long SSID is clipped. */
        snprintf(ui->network_profile_label,
                 sizeof(ui->network_profile_label),
                 "%.14s (P%u)", ssid, profile);
    } else {
        /* Named when drawn, in the interface language. */
        ui->network_profile_label[0] = '\0';
    }
    ui->network_profile_label_valid = true;
}

void psp_ui_set_navigation_target(PspUiState *ui, const char *url)
{
    if (ui == NULL || url == NULL || url[0] == '\0') return;
    copy_string(ui->title, sizeof(ui->title),
                tilefinch_ui_logical_text("Opening page"));
    copy_string(ui->url, sizeof(ui->url), url);
    ui->secure = strncmp(url, "https://", 8u) == 0;
    /* This is a new accepted destination, not a progress notification for
       the incumbent load. Announce it even when that load was still active. */
    ui->loading = false;
    psp_ui_set_loading(ui, true, -1);
}

void psp_ui_set_history(PspUiState *ui, bool can_go_back,
                        bool can_go_forward)
{
    if (ui == NULL) return;
    ui->can_go_back = can_go_back;
    ui->can_go_forward = can_go_forward;
}

void psp_ui_set_loading(PspUiState *ui, bool loading,
                        int progress_per_mille)
{
    if (ui == NULL) return;
    bool started = loading && !ui->loading;
    if (progress_per_mille < -1) progress_per_mille = -1;
    if (progress_per_mille > 1000) progress_per_mille = 1000;
    if (loading && ui->loading
        && progress_per_mille >= 0 && ui->progress_per_mille >= 0
        && progress_per_mille < ui->progress_per_mille) {
        progress_per_mille = ui->progress_per_mille;
    }
    ui->loading = loading;
    ui->progress_per_mille = progress_per_mille;
    if (!loading && (ui->toast_kind == PSP_UI_TOAST_LOADING
                     || ui->toast_kind == PSP_UI_TOAST_VIDEO_DETAILS)) {
        ui->toast_kind = PSP_UI_TOAST_PLAIN;
        ui->toast_frames = 0;
        ui->toast_entry_frames = 0;
        memset(ui->status, 0, sizeof(ui->status));
    }
    if (loading) {
        /* Announce a new load, but respect Triangle during its continuation. */
        if (started) ui->chrome_visible = true;
        ui->activity_frames = UI_AUTOHIDE_FRAMES;
    }
}

bool psp_ui_retract_chrome_for_page_fullscreen(PspUiState *ui,
                                               bool page_fullscreen_active)
{
    if (ui == NULL || !page_fullscreen_active || ui->page_fullscreen
        || !ui->chrome_visible || ui->screen != PSP_UI_SCREEN_PAGE)
        return false;
    ui->chrome_visible = false;
    ui->focus_hint_visible = false;
    return true;
}

bool psp_ui_set_page_activation(PspUiState *ui, bool active)
{
    if (ui == NULL) return false;
    active = active && ui->screen == PSP_UI_SCREEN_PAGE
        && !ui->page_gamepad_capture;
    bool changed = ui->page_activation_busy != (unsigned) active;
    ui->page_activation_busy = active;
    return changed;
}

bool psp_ui_finish_page_activation(PspUiState *ui, const char *receipt)
{
    if (ui == NULL) return false;
    bool changed = psp_ui_set_page_activation(ui, false);
    if (receipt != NULL && ui->toast_frames != 0
        && strcmp(ui->status, receipt) == 0) {
        ui->toast_frames = 0;
        ui->toast_entry_frames = 0;
        changed = true;
    }
    return changed;
}

void psp_ui_set_scroll(PspUiState *ui, int scroll_y, int maximum_scroll_y)
{
    if (ui == NULL) return;
    if (maximum_scroll_y < 0) maximum_scroll_y = 0;
    if (scroll_y < 0) scroll_y = 0;
    if (scroll_y > maximum_scroll_y) scroll_y = maximum_scroll_y;
    ui->scroll_y = scroll_y;
    ui->maximum_scroll_y = maximum_scroll_y;
}

void psp_ui_set_page_interaction(PspUiState *ui, PspUiCursorShape cursor,
                                 unsigned scrollbar_width)
{
    if (ui == NULL) return;
    ui->cursor_shape = (uint8_t) cursor;
    ui->page_scrollbar_width =
        scrollbar_width > 2u ? 0u : (uint8_t) scrollbar_width;
}

void psp_ui_set_focus(PspUiState *ui, bool visible, int x, int y,
                      int width, int height)
{
    if (ui == NULL) return;
    /*
     * A zero-sized form control is still a real sequential/script focus
     * target. psp_ui_draw_focus() inflates the authored box by four pixels on each
     * edge, so retaining it here produces an accessible 8x8 marker instead
     * of making focus silently disappear. Negative extents are invalid.
     */
    ui->has_focus = visible && width >= 0 && height >= 0;
    ui->focus_x = x;
    ui->focus_y = y;
    ui->focus_width = width;
    ui->focus_height = height;
}

void psp_ui_keep_status(PspUiState *ui, const char *status,
                        unsigned duration_frames)
{
    if (ui == NULL || status == NULL) return;
    if (ui->toast_frames == 0 || strcmp(ui->status, status) != 0) {
        psp_ui_show_status(ui, status, duration_frames);
        return;
    }
    /* Already showing: extend it without replaying the entry motion. */
    if (ui->toast_frames < duration_frames)
        ui->toast_frames = (uint16_t) (duration_frames > UINT16_MAX
            ? UINT16_MAX : duration_frames);
}

#define PSP_UI_PREVIEW_HINT "PREVIEW READY  R TO READ"

void psp_ui_set_preview_hint(PspUiState *ui, bool shown)
{
    if (ui == NULL) return;
    if (!shown) {
        psp_ui_dismiss_status(ui, PSP_UI_PREVIEW_HINT);
        return;
    }
    if (ui->toast_frames != 0 && ui->toast_kind != PSP_UI_TOAST_LOADING
        && (ui->toast_kind != PSP_UI_TOAST_PLAIN
            || (strcmp(ui->status, PSP_UI_PREVIEW_HINT) != 0
                && strncmp(ui->status, "LOADING", 7u) != 0))) return;
    psp_ui_keep_status(ui, PSP_UI_PREVIEW_HINT, 600);
}

const char *psp_ui_loading_status_text(unsigned phase)
{
    switch (phase) {
        case 0u: return "CONNECTING  O CANCEL";
        case 1u: return "RECEIVING PAGE  O CANCEL";
        case 2u: return "RUNNING PAGE SCRIPTS  O CANCEL";
        default: return "LOADING PAGE  O CANCEL";
    }
}

void psp_ui_show_video_details(PspUiState *ui, const char *title, const char *channel)
{
    if (!ui || !ui->loading || !title || !*title) return;
    psp_ui_show_status(ui, "Video", 600u);
    copy_string(ui->video_details.title, sizeof(ui->video_details.title), title);
    copy_string(ui->video_details.channel, sizeof(ui->video_details.channel), channel);
    ui->toast_kind = PSP_UI_TOAST_VIDEO_DETAILS;
    ui->toast_entry_frames = 0;
}

void psp_ui_show_loading_status(PspUiState *ui, unsigned phase,
                                unsigned duration_frames)
{
    if (ui == NULL) return;
    psp_ui_show_status(ui, psp_ui_loading_status_text(phase),
                       duration_frames);
    ui->toast_kind = PSP_UI_TOAST_LOADING;
    ui->toast_payload = (uint8_t) (phase > 3u ? 3u : phase);
}

void psp_ui_follow_loading_phase(PspUiState *ui, unsigned phase,
                                 bool may_show)
{
    if (ui == NULL || (ui->toast_kind == PSP_UI_TOAST_VIDEO_DETAILS && ui->toast_frames)) return;
    if (phase > 3u) phase = 3u;
    if (ui->toast_frames == 0) {
        /* An ended loading status keeps its kind and phase (until the load
           ends), so it comes back only for a new phase. */
        if (may_show && (ui->toast_kind != PSP_UI_TOAST_LOADING
                         || ui->toast_payload != phase))
            psp_ui_show_loading_status(ui, phase, 120u);
    } else if (ui->toast_kind == PSP_UI_TOAST_LOADING
               && ui->toast_payload != phase) {
        /* In place: the toast is already up, so no entry motion. */
        copy_string(ui->status, sizeof(ui->status),
                    psp_ui_loading_status_text(phase));
        ui->toast_payload = (uint8_t) phase;
        if ((ui->toast_frames & UI_TOAST_TIMED) == 0
            && ui->toast_frames < 120u)
            ui->toast_frames = 120u;
    }
}

void psp_ui_keep_progress_status(PspUiState *ui, const char *status,
                                 size_t family_length,
                                 unsigned duration_frames)
{
    if (ui == NULL || status == NULL) return;
    if (ui->toast_frames == 0) {
        psp_ui_show_status(ui, status, duration_frames);
        return;
    }
    if (strncmp(ui->status, status, family_length) != 0) return;
    copy_string(ui->status, sizeof(ui->status), status);
    if (ui->toast_frames < duration_frames)
        ui->toast_frames = (uint16_t) (duration_frames > UINT16_MAX
            ? UINT16_MAX : duration_frames);
}

void psp_ui_show_status(PspUiState *ui, const char *status,
                        unsigned duration_frames)
{
    if (ui == NULL) return;
    if (ui->toast_kind == PSP_UI_TOAST_VIDEO_DETAILS)
        memset(ui->status + sizeof(ui->video_details.key), 0,
               sizeof(ui->status) - sizeof(ui->video_details.key));
    ui->toast_kind = PSP_UI_TOAST_PLAIN;
    ui->toast_payload = 0;
    copy_string(ui->status, sizeof(ui->status), status);
    unsigned frames = duration_frames == 0
        ? UI_TOAST_DEFAULT_FRAMES : duration_frames;
    ui->toast_frames = (uint16_t) (frames > UINT16_MAX ? UINT16_MAX : frames);
    ui->toast_entry_frames = PSP_THEME_MOTION_TOAST_FRAMES;
    ui->toast_on_page = ui->screen == PSP_UI_SCREEN_PAGE;
}

void psp_ui_dismiss_status(PspUiState *ui, const char *status)
{
    if (ui == NULL || status == NULL || ui->toast_frames == 0
        || strcmp(ui->status, status) != 0) return;
    ui->toast_frames = 0;
    ui->toast_entry_frames = 0;
    ui->status[0] = '\0';
}

void psp_ui_show_status_ms(PspUiState *ui, const char *status,
                           unsigned duration_ms)
{
    if (ui == NULL) return;
    psp_ui_show_status(ui, status, 2u);
    if (duration_ms > 60000u) duration_ms = 60000u;
    ui->toast_frames = (uint16_t) (UI_TOAST_TIMED | (duration_ms / 4u));
}

void psp_ui_show_wifi_sign_in_status(
    PspUiState *ui, const char *headline, unsigned duration_frames)
{
    if (ui == NULL) return;
    psp_ui_show_status(ui, headline, duration_frames);
    ui->toast_kind = PSP_UI_TOAST_WIFI_SIGN_IN;
}

void psp_ui_show_glyph_offer(PspUiState *ui, uint8_t pack)
{
    const TilefinchGlyphPackSpec *spec =
        tilefinch_glyph_pack_spec((TilefinchGlyphPack) pack);
    if (ui == NULL || spec == NULL) return;
    /* The pack's name is the stable status; the painter translates it. */
    psp_ui_show_status_ms(ui, spec->label, PSP_UI_GLYPH_OFFER_MS);
    ui->toast_kind = PSP_UI_TOAST_GLYPH_OFFER;
    ui->toast_payload = pack;
}

bool psp_ui_glyph_offer_visible(const PspUiState *ui)
{
    return ui != NULL && ui->toast_kind == PSP_UI_TOAST_GLYPH_OFFER
        && ui->toast_frames != 0;
}

/* Real time the offer has been up, from its timed toast budget. */
static bool ui_glyph_offer_armed(const PspUiState *ui)
{
    if (!(ui->toast_frames & UI_TOAST_TIMED)) return true;
    unsigned left_ms = (ui->toast_frames & (UI_TOAST_TIMED - 1u)) * 4u;
    return left_ms + PSP_UI_GLYPH_OFFER_ARMING_MS <= PSP_UI_GLYPH_OFFER_MS;
}

/* The offer takes X (open the confirmation) and Triangle (Don't ask
   again) once armed. Circle is never taken: it stays Back and closes the
   offer, which would otherwise outlive the page it was about. */
static TILEFINCH_OUT_OF_LINE bool ui_update_glyph_offer(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    if (ui->screen != PSP_UI_SCREEN_PAGE) return false;
    uint8_t pack = ui->toast_payload;
    if (pressed & PSP_UI_BUTTON_CANCEL) {
        ui->toast_kind = PSP_UI_TOAST_PLAIN;
        ui->toast_frames = 0;
        intent->visual_changed = true;
        return false;
    }
    if (!ui_glyph_offer_armed(ui)) return false;
    PspUiGlyphOfferAnswer answer = PSP_UI_GLYPH_OFFER_NONE;
    if (pressed & PSP_UI_BUTTON_CONFIRM)
        answer = PSP_UI_GLYPH_OFFER_CONFIRM;
    else if (pressed & PSP_UI_BUTTON_TOOLBAR)
        answer = PSP_UI_GLYPH_OFFER_NEVER;
    if (answer == PSP_UI_GLYPH_OFFER_NONE) return false;
    intent->glyph_offer_answer = (uint8_t) answer;
    intent->glyph_component_pack = pack;
    ui->toast_kind = PSP_UI_TOAST_PLAIN;
    ui->toast_frames = 0;
    if (answer == PSP_UI_GLYPH_OFFER_CONFIRM) {
        ui->glyph_confirm_bytes = 0;
        ui->glyph_confirm_phase = PSP_UI_GLYPH_CONFIRM_CHECKING;
        ui->glyph_confirm_pack = pack;
        ui->glyph_confirm_message[0] = '\0';
        ui->cursor_visible = false;
        ui_open_overlay(ui, PSP_UI_SCREEN_GLYPH_OFFER);
    }
    intent->visual_changed = true;
    return true;
}

bool psp_ui_glyph_offer_confirming(const PspUiState *ui, uint8_t *pack)
{
    if (ui == NULL || ui->screen != PSP_UI_SCREEN_GLYPH_OFFER) return false;
    if (pack != NULL) *pack = ui->glyph_confirm_pack;
    return true;
}

bool psp_ui_language_repair_offer_ready(const PspUiState *ui)
{
    return ui != NULL && ui->toast_frames == 0
        && (ui->screen == PSP_UI_SCREEN_HOME
            || (ui->screen == PSP_UI_SCREEN_PAGE && !ui->loading))
        && !ui->page_fullscreen && !ui->page_gamepad_capture
        && !ui->captive_portal_active;
}

bool psp_ui_show_language_repair_offer(PspUiState *ui, unsigned language,
                                       bool font_pack)
{
    if (!psp_ui_language_repair_offer_ready(ui)
        || language == TILEFINCH_UI_LANGUAGE_ENGLISH
        || tilefinch_ui_language_spec(language) == NULL) return false;
    /* What is missing is the stable status; the painter adds the name. */
    psp_ui_show_status_ms(ui, font_pack ? "Needs a font pack update"
                                        : "Interface text needs a download",
                          PSP_UI_GLYPH_OFFER_MS);
    ui->toast_kind = PSP_UI_TOAST_LANGUAGE_REPAIR;
    ui->toast_payload = (uint8_t) language;
    return true;
}

/* X goes where Settings > Appearance > Language & emoji > Interface
   language is, as if reached through the menu, so Back retraces that path;
   the row shows the saved language and its X installs it. O closes. */
static TILEFINCH_OUT_OF_LINE bool ui_update_language_repair(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    if (ui->screen != PSP_UI_SCREEN_PAGE && ui->screen != PSP_UI_SCREEN_HOME)
        return false;
    bool confirm = (pressed & PSP_UI_BUTTON_CONFIRM) != 0
        && ui_glyph_offer_armed(ui);
    if (!confirm && !(pressed & PSP_UI_BUTTON_CANCEL)) return false;
    unsigned language = ui->toast_payload;
    ui->toast_kind = PSP_UI_TOAST_PLAIN;
    ui->toast_frames = 0;
    ui->status[0] = '\0';
    intent->visual_changed = true;
    if (!confirm) return true;
    ui->menu_selection = UI_MENU_ROW_SETTINGS;
    ui->options_group_selection = (uint8_t) psp_ui_option_group_index(
        UI_OPTION_LANGUAGE_AND_EMOJI);
    for (size_t at = 0; at < UI_OPTIONS_ITEM_COUNT; at++)
        if (psp_ui_option_id(at) == UI_OPTION_LANGUAGE_AND_EMOJI)
            ui->options_selection = (uint8_t) at;
    ui_open_child_overlay(ui, PSP_UI_SCREEN_GLYPH_OPTIONS);
    ui->glyph_options_selection = UI_GLYPH_OPTION_INTERFACE_LANGUAGE;
    ui->glyph_component_remove_confirmation = false;
    ui->ui_language = language;
    intent->glyph_component_probe_requested = true;
    return true;
}

void psp_ui_set_glyph_offer_size(PspUiState *ui, uint8_t pack,
                                 uint64_t bytes)
{
    uint8_t showing = 0;
    if (!psp_ui_glyph_offer_confirming(ui, &showing) || showing != pack)
        return;
    ui->glyph_confirm_bytes = bytes > UINT32_MAX
        ? UINT32_MAX : (uint32_t) bytes;
    ui->glyph_confirm_phase = PSP_UI_GLYPH_CONFIRM_READY;
}

void psp_ui_set_glyph_offer_error(PspUiState *ui, uint8_t pack,
                                  const char *message)
{
    uint8_t showing = 0;
    if (!psp_ui_glyph_offer_confirming(ui, &showing) || showing != pack)
        return;
    snprintf(ui->glyph_confirm_message,
             sizeof(ui->glyph_confirm_message), "%s",
             message == NULL || message[0] == '\0'
                 ? "SIGNED PACK DOWNLOAD UNAVAILABLE" : message);
    psp_ui_status_sentence_case(ui->glyph_confirm_message);
    ui->glyph_confirm_phase = PSP_UI_GLYPH_CONFIRM_ERROR;
}

/* Modal like the Memory Stick offer: only X (once the signed size is
   shown) and O answer it. */
static TILEFINCH_OUT_OF_LINE void ui_update_glyph_confirm(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    uint8_t pack = ui->glyph_confirm_pack;
    PspUiGlyphOfferAnswer answer = PSP_UI_GLYPH_OFFER_NONE;
    if (pressed & PSP_UI_BUTTON_CANCEL)
        answer = PSP_UI_GLYPH_OFFER_CANCEL;
    else if ((pressed & PSP_UI_BUTTON_CONFIRM)
             && ui->glyph_confirm_phase == PSP_UI_GLYPH_CONFIRM_READY)
        answer = PSP_UI_GLYPH_OFFER_INSTALL;
    if (answer == PSP_UI_GLYPH_OFFER_NONE) return;
    intent->glyph_offer_answer = (uint8_t) answer;
    intent->glyph_component_pack = pack;
    intent->glyph_component_primary_requested =
        answer == PSP_UI_GLYPH_OFFER_INSTALL;
    ui_close_overlay(ui);
    intent->visual_changed = true;
}

bool psp_ui_show_site_blocked_status(PspUiState *ui, const char *site,
                                     unsigned duration_frames)
{
    char notice[PSP_UI_STATUS_CAPACITY];
    if (ui == NULL
        || !tilefinch_bot_wall_notice(site, notice, sizeof(notice))) {
        return false;
    }
    psp_ui_show_status(ui, notice, duration_frames);
    return true;
}

bool psp_ui_keep_site_blocked_status(PspUiState *ui, const char *site,
                                     unsigned duration_frames)
{
    char notice[PSP_UI_STATUS_CAPACITY];
    if (ui == NULL || ui->toast_frames == 0
        || ui->toast_kind != PSP_UI_TOAST_PLAIN
        || !tilefinch_bot_wall_notice(site, notice, sizeof(notice))
        || strcmp(ui->status, notice) != 0) {
        return false;
    }
    psp_ui_keep_status(ui, notice, duration_frames);
    return true;
}

void psp_ui_show_tls_status(
    PspUiState *ui, const char *headline,
    TilefinchTlsGuidance guidance, unsigned duration_frames)
{
    if (ui == NULL) return;
    psp_ui_show_status(ui, headline, duration_frames);
    if (guidance > TILEFINCH_TLS_GUIDANCE_NONE
        && guidance <= TILEFINCH_TLS_GUIDANCE_DETAILS) {
        ui->toast_kind = PSP_UI_TOAST_TLS;
        ui->toast_payload = (uint8_t) guidance;
    }
}

void psp_ui_set_update(
    PspUiState *ui, const char *version, const char *status,
    const char *notes, int progress_per_mille, const char *primary_label,
    bool primary_enabled, bool cancel_enabled)
{
    if (ui == NULL) return;
    ui->network_profile_label_valid = false;
    copy_string(ui->update_version, sizeof(ui->update_version), version);
    copy_string(ui->update_status, sizeof(ui->update_status), status);
    copy_string(ui->update_notes, sizeof(ui->update_notes), notes);
    copy_string(
        ui->update_primary_label, sizeof(ui->update_primary_label),
        primary_label);
    if (progress_per_mille < -1) progress_per_mille = -1;
    if (progress_per_mille > 1000) progress_per_mille = 1000;
    ui->update_progress_per_mille = progress_per_mille;
    ui->update_primary_enabled = primary_enabled;
    ui->update_cancel_enabled = cancel_enabled;
    ui->update_discard_enabled = 0u;
}

void psp_ui_set_update_discard(PspUiState *ui, bool enabled)
{
    if (ui != NULL) ui->update_discard_enabled = enabled ? 1u : 0u;
}

void psp_ui_set_update_history(
    PspUiState *ui, const TilefinchUpdateHistorySnapshot *snapshot)
{
    if (ui == NULL || snapshot == NULL) return;
    memset(ui->update_history_versions, 0,
           sizeof(ui->update_history_versions));
    size_t count = snapshot->count;
    if (count > TILEFINCH_UPDATE_HISTORY_LIMIT)
        count = TILEFINCH_UPDATE_HISTORY_LIMIT;
    for (size_t index = 0; index < count; index++) {
        copy_string(ui->update_history_versions[index],
                    sizeof(ui->update_history_versions[index]),
                    snapshot->versions[index]);
    }
    ui->update_history_count = (unsigned) count;
    ui->update_history_phase = (unsigned) snapshot->phase;
    if (ui->data_options_selection >= count)
        ui->data_options_selection = 0u;
}

bool psp_ui_update_history_tag(
    const PspUiState *ui, size_t index, char *output, size_t capacity)
{
    if (ui == NULL || index >= ui->update_history_count
        || output == NULL || capacity == 0) return false;
    int written = snprintf(
        output, capacity, "v%s", ui->update_history_versions[index]);
    return written > 0 && (size_t) written < capacity;
}

void psp_ui_set_voice_component(
    PspUiState *ui, PspUiVoiceComponentPhase phase,
    int progress_per_mille)
{
    if (ui == NULL) return;
    ui->voice_component_phase = (uint8_t) phase;
    if (progress_per_mille < -1) progress_per_mille = -1;
    if (progress_per_mille > 1000) progress_per_mille = 1000;
    ui->voice_component_progress_plus_one =
        (unsigned) (progress_per_mille + 1);
    if (phase != PSP_UI_VOICE_COMPONENT_READY)
        ui->voice_component_remove_confirmation = false;
}

void psp_ui_set_glyph_component(
    PspUiState *ui, uint16_t installed_mask, uint8_t operation_pack,
    PspUiGlyphComponentPhase phase, int progress_per_mille)
{
    if (ui == NULL) return;
    ui->glyph_installed_mask = installed_mask;
    ui->glyph_operation_pack = operation_pack;
    ui->glyph_component_phase = (uint8_t) phase;
    if (progress_per_mille < -1) progress_per_mille = -1;
    if (progress_per_mille > 1000) progress_per_mille = 1000;
    ui->glyph_component_progress_plus_one =
        (unsigned) (progress_per_mille + 1);
    if (phase != PSP_UI_GLYPH_COMPONENT_READY)
        ui->glyph_component_remove_confirmation = false;
}

void psp_ui_set_tabs(PspUiState *ui, const PspUiTabsView *tabs)
{
    if (ui == NULL) return;
    ui->tabs = tabs;
    size_t row_count = tabs == NULL ? 1u : tabs->count;
    if (row_count > PSP_UI_TAB_LIMIT) row_count = PSP_UI_TAB_LIMIT;
    if (tabs != NULL && tabs->can_create
        && row_count < PSP_UI_TAB_LIMIT) row_count++;
    if (ui->tab_selection >= row_count) {
        ui->tab_selection = row_count == 0 ? 0 : (uint8_t) (row_count - 1u);
    }
}

bool psp_ui_screen_is_native_surface(PspUiScreen screen)
{
    return screen == PSP_UI_SCREEN_HOME
        || screen == PSP_UI_SCREEN_COLLECTIONS;
}

size_t psp_ui_home_row_count(const PspUiState *ui)
{
    if (ui == NULL || ui->home == NULL) return 0u;
    size_t tiles = ui->home->tile_count;
    if (tiles > PSP_UI_HOME_TILE_LIMIT) tiles = PSP_UI_HOME_TILE_LIMIT;
    size_t continues = ui->home->continue_count;
    if (continues > PSP_UI_HOME_CONTINUE_LIMIT)
        continues = PSP_UI_HOME_CONTINUE_LIMIT;
    return tiles + continues;
}

size_t psp_ui_collections_row_count(const PspUiState *ui)
{
    if (ui == NULL || ui->collections == NULL) return 0u;
    size_t count = ui->collections->count;
    return count > PSP_UI_COLLECTIONS_ROW_LIMIT
        ? PSP_UI_COLLECTIONS_ROW_LIMIT : count;
}

void psp_ui_set_home(PspUiState *ui, const PspUiHomeView *home)
{
    if (ui == NULL) return;
    ui->home = home;
    size_t rows = psp_ui_home_row_count(ui);
    if (rows == 0) ui->home_selection = 0;
    else if (ui->home_selection >= rows)
        ui->home_selection = (uint8_t) (rows - 1u);
}

static void ui_collections_reveal(PspUiState *ui);

void psp_ui_set_collections(
    PspUiState *ui, const PspUiCollectionsView *collections)
{
    if (ui == NULL) return;
    ui->collections = collections;
    ui->collections_delete_confirmation = 0;
    size_t rows = psp_ui_collections_row_count(ui);
    if (rows == 0) {
        ui->collections_selection = 0;
        ui->collections_first_row = 0;
        return;
    }
    if (ui->collections_selection >= rows)
        ui->collections_selection = (uint8_t) (rows - 1u);
    if (ui->collections_first_row > ui->collections_selection)
        ui->collections_first_row = ui->collections_selection;
    if (ui->collections_section == PSP_UI_COLLECTION_BOOKMARKS)
        ui_collections_reveal(ui);
}

static bool ui_offline_collection(unsigned section)
{
    return section == PSP_UI_COLLECTION_SAVED
        || section == PSP_UI_COLLECTION_DOWNLOADS;
}

uint32_t psp_ui_collections_armed_offline_id(const PspUiState *ui)
{
    if (ui == NULL || ui->screen != PSP_UI_SCREEN_COLLECTIONS
        || !ui_offline_collection(ui->collections_section)
        || ui->collections_delete_confirmation
            != ui->collections_selection + 1u
        || ui->collections_selection >= psp_ui_collections_row_count(ui))
        return 0;
    const PspUiCollectionsRow *row =
        &ui->collections->rows[ui->collections_selection];
    return row->deletable ? row->offline_id : 0;
}

void psp_ui_refresh_collections(
    PspUiState *ui, const PspUiCollectionsView *collections, uint32_t armed_id)
{
    psp_ui_set_collections(ui, collections);
    if (armed_id == 0 || ui == NULL
        || !ui_offline_collection(ui->collections_section)
        || ui->collections_selection >= psp_ui_collections_row_count(ui))
        return;
    const PspUiCollectionsRow *row =
        &collections->rows[ui->collections_selection];
    if (row->deletable && row->offline_id == armed_id)
        ui->collections_delete_confirmation = ui->collections_selection + 1u;
}

void psp_ui_show_collections(
    PspUiState *ui, PspUiCollectionSection section)
{
    if (ui == NULL) return;
    if (ui->screen != PSP_UI_SCREEN_COLLECTIONS) {
        ui->collections_return_home =
            ui->screen == PSP_UI_SCREEN_HOME
            || ui->base_screen == PSP_UI_SCREEN_HOME;
    }
    ui->collections_section =
        (unsigned) section % PSP_UI_COLLECTION_SECTION_COUNT;
    ui->collections_selection = 0;
    ui->collections_first_row = 0;
    ui->collections_delete_confirmation = 0;
    ui_open_overlay(ui, PSP_UI_SCREEN_COLLECTIONS);
    ui->base_screen = (uint8_t) PSP_UI_SCREEN_COLLECTIONS;
}

void psp_ui_show_file_download(PspUiState *ui,
                               const PspUiFileDownloadPreview *preview)
{
    if (ui == NULL || preview == NULL) return;
    ui->base_screen = PSP_UI_SCREEN_PAGE;
    ui->download_preview = preview;
    ui_open_overlay(ui, PSP_UI_SCREEN_FILE_DOWNLOAD);
}

void psp_ui_show_zip_install(PspUiState *ui, const ZipInstallPreview *preview)
{
    if (ui == NULL || preview == NULL) return;
    ui->base_screen = PSP_UI_SCREEN_PAGE;
    ui->zip_install_preview = preview;
    ui_open_overlay(ui, PSP_UI_SCREEN_ZIP_INSTALL);
}

bool psp_ui_release_view(PspUiState *ui, const void *view)
{
    if (ui == NULL || view == NULL) return false;
    if (ui->screen == PSP_UI_SCREEN_SHARE_QR && ui->share_qr == view) {
        ui->screen = ui->share_qr->from_page ? PSP_UI_SCREEN_PAGE : PSP_UI_SCREEN_SHARE;
        ui->share_qr = NULL;
        return true;
    }
    bool shown = (ui->screen == PSP_UI_SCREEN_OFFLINE_APP_PREVIEW
                  && (const void *) ui->offline_app_preview == view)
        || (ui->screen == PSP_UI_SCREEN_FILE_DOWNLOAD
            && (const void *) ui->download_preview == view)
        || (ui->screen == PSP_UI_SCREEN_ZIP_INSTALL
            && (const void *) ui->zip_install_preview == view);
    if (!shown) return false;
    /* The recompile offer's base is the Library, whose view this slot held
       before the offer took it, so only the page is safe to fall back to. */
    ui->screen = PSP_UI_SCREEN_PAGE;
    ui->base_screen = (uint8_t) PSP_UI_SCREEN_PAGE;
    ui->zip_install_preview = NULL;
    return true;
}

void psp_ui_show_page_dialog(PspUiState *ui, const PspUiPageDialogView *view)
{
    if (ui == NULL || view == NULL) return;
    ui->page_dialog = view;
    ui_open_overlay(ui, PSP_UI_SCREEN_PAGE_DIALOG);
    /* Shown at once: no panel motion, which is the native panels' entrance. */
    ui->overlay_animation_frames = 0;
}

void psp_ui_clear_page_dialog(PspUiState *ui)
{
    if (ui == NULL) return;
    ui->page_dialog = NULL;
    if (ui->screen == PSP_UI_SCREEN_PAGE_DIALOG) ui->screen = PSP_UI_SCREEN_PAGE;
}

void psp_ui_show_microphone_prompt(PspUiState *ui,
                                   const PspUiMicrophonePromptView *view)
{
    if (ui == NULL || view == NULL) return;
    ui->microphone_prompt = view;
    ui_open_overlay(ui, PSP_UI_SCREEN_MICROPHONE_PROMPT);
    ui->overlay_animation_frames = 0;
}

void psp_ui_clear_microphone_prompt(PspUiState *ui)
{
    if (ui == NULL) return;
    ui->microphone_prompt = NULL;
    if (ui->screen == PSP_UI_SCREEN_MICROPHONE_PROMPT)
        ui->screen = PSP_UI_SCREEN_PAGE;
}

void psp_ui_show_offline_app_preview(
    PspUiState *ui, const PspUiOfflineAppPreview *preview)
{
    if (ui == NULL || preview == NULL) return;
    ui->base_screen = (uint8_t) PSP_UI_SCREEN_PAGE;
    ui->offline_app_preview = preview;
    ui->menu_selection = 0u;
    ui_open_overlay(ui, PSP_UI_SCREEN_OFFLINE_APP_PREVIEW);
}

void psp_ui_show_offline_app_offer(
    PspUiState *ui, const PspUiOfflineAppPreview *preview)
{
    if (ui == NULL || preview == NULL) return;
    ui->base_screen = (uint8_t) PSP_UI_SCREEN_COLLECTIONS;
    ui->offline_app_preview = preview;
    ui->menu_selection = 0u;
    ui_open_overlay(ui, PSP_UI_SCREEN_OFFLINE_APP_PREVIEW);
}

void psp_ui_show_failure_recovery_actions(
    PspUiState *ui, const char *detail, uint8_t available_actions)
{
    if (ui == NULL) return;
    /* Preserve guidance for the same failure, not for a later unrelated
       recovery sheet that did not first raise its own status. */
    if ((detail == NULL || detail[0] == '\0' || strcmp(ui->status, detail) != 0)
        && ui->toast_kind == PSP_UI_TOAST_TLS)
        ui->toast_kind = PSP_UI_TOAST_PLAIN;
    ui->base_screen = (uint8_t) (psp_ui_screen_is_native_surface(ui->screen)
        ? ui->screen : PSP_UI_SCREEN_PAGE);
    _Static_assert(PSP_UI_FAILURE_RELOAD_BASIC < (1u << 7),
                   "failure actions outgrew their seven bits");
    ui->failure_recovery_heavy = false;
    ui->failure_actions = (uint8_t) (available_actions & 0x7fu);
    ui->menu_selection = 0u;
    snprintf(ui->status, sizeof(ui->status), "%s",
             detail == NULL || detail[0] == '\0'
                ? "The page could not be opened" : detail);
    ui_open_overlay(ui, PSP_UI_SCREEN_FAILURE_RECOVERY);
}

void psp_ui_show_failure_recovery(
    PspUiState *ui, const char *detail, uint8_t available_actions)
{
    psp_ui_show_failure_recovery_actions(
        ui, detail, available_actions | PSP_UI_FAILURE_READER);
}

bool psp_ui_legacy_collection_url(
    const char *url, PspUiCollectionSection *section)
{
    if (url == NULL) return false;
    /* Only these three exact internal URLs -- the pre-upgrade HTML
       generators' addresses -- map onto a COLLECTIONS section. A trailing
       slash is tolerated; anything with a further path (an offline item
       route such as /offline/video?id=, an /offline/youtube save link) is
       left for the ordinary navigation arms and is not a collection. */
    static const struct {
        const char *path;
        PspUiCollectionSection section;
    } legacy[] = {
        {"https://tilefinch.local/bookmarks", PSP_UI_COLLECTION_BOOKMARKS},
        {"https://tilefinch.local/history", PSP_UI_COLLECTION_HISTORY},
        {"https://tilefinch.local/offline", PSP_UI_COLLECTION_OFFLINE},
    };
    for (size_t i = 0; i < sizeof(legacy) / sizeof(legacy[0]); i++) {
        size_t length = strlen(legacy[i].path);
        if (strncmp(url, legacy[i].path, length) != 0) continue;
        if (url[length] != '\0'
            && !(url[length] == '/' && url[length + 1u] == '\0'))
            continue;
        if (section != NULL) *section = legacy[i].section;
        return true;
    }
    return false;
}

bool psp_ui_native_home_url(const char *url)
{
    if (url == NULL) return false;
    /* Spelled out rather than taken from TILEFINCH_HOMEPAGE_URL so this file
       keeps its light include set, exactly as the legacy classifier above
       spells its three URLs. A trailing slash is tolerated and nothing else
       is: a further path under /home is a different address and must stay
       with the ordinary navigation arms. */
    static const char home[] = "https://tilefinch.local/home";
    size_t length = sizeof(home) - 1u;
    if (strncmp(url, home, length) != 0) return false;
    return url[length] == '\0'
        || (url[length] == '/' && url[length + 1u] == '\0');
}

bool psp_ui_internal_url(const char *url)
{
    return browser_internal_url(url);
}

void psp_ui_show_home(PspUiState *ui)
{
    if (ui == NULL) return;
    ui_open_overlay(ui, PSP_UI_SCREEN_HOME);
    ui->home_selection = 0;
    ui->base_screen = (uint8_t) PSP_UI_SCREEN_HOME;
}

void psp_ui_leave_native_surface(PspUiState *ui)
{
    if (ui == NULL) return;
    ui->base_screen = (uint8_t) PSP_UI_SCREEN_PAGE;
    if (psp_ui_screen_is_native_surface(ui->screen))
        ui->screen = PSP_UI_SCREEN_PAGE;
}

void psp_ui_set_text_entry(
    PspUiState *ui, const PspUiTextEntryView *view)
{
    if (ui == NULL || view == NULL) return;
    ui->text_entry = view;
    ui_open_overlay(ui, PSP_UI_SCREEN_TEXT_ENTRY);
}

void psp_ui_clear_text_entry(PspUiState *ui)
{
    if (ui != NULL) ui->text_entry = NULL;
}

void psp_ui_set_find(PspUiState *ui, const PspUiFindView *view)
{
    if (ui == NULL || view == NULL) return;
    ui->find_view = view;
    ui_open_overlay(ui, PSP_UI_SCREEN_FIND);
}

void psp_ui_clear_find(PspUiState *ui)
{
    if (ui == NULL) return;
    ui->find_view = NULL;
    if (ui->screen == PSP_UI_SCREEN_FIND)
        ui->screen = PSP_UI_SCREEN_PAGE;
}

void psp_ui_set_diagnostic_qr(
    PspUiState *ui, const TilefinchDiagnosticQrView *view)
{
    if (ui != NULL) ui->diagnostic_qr = view;
}

void psp_ui_set_site_storage(PspUiState *ui,
                             const PspUiSiteStorageView *view)
{
    if (ui != NULL && (ui->screen == PSP_UI_SCREEN_DATA_OPTIONS
                       || ui->screen == PSP_UI_SCREEN_STORAGE_SITE))
        ui->site_storage = view;
}

static uint32_t ui_clamp_u32(size_t value)
{
    return value > UINT32_MAX ? UINT32_MAX : (uint32_t) value;
}

void psp_ui_show_storage_offer(
    PspUiState *ui, const char *origin, size_t current_bytes,
    size_t needed_bytes, size_t limit_bytes, bool free_known,
    uint64_t free_bytes)
{
    if (ui == NULL || origin == NULL) return;
    psp_ui_host_label(origin, ui->storage_offer_origin,
                      sizeof(ui->storage_offer_origin));
    ui->storage_offer_current = ui_clamp_u32(current_bytes);
    ui->storage_offer_needed = ui_clamp_u32(needed_bytes);
    ui->storage_offer_limit = ui_clamp_u32(limit_bytes);
    ui->storage_offer_free_kib = free_bytes / 1024u > UINT32_MAX
        ? UINT32_MAX : (uint32_t) (free_bytes / 1024u);
    ui->storage_offer_free_known = free_known;
    ui->storage_offer_arming = PSP_UI_STORAGE_OFFER_ARMING_FRAMES;
    ui->cursor_visible = false;
    ui_open_overlay(ui, PSP_UI_SCREEN_STORAGE_OFFER);
}

void psp_ui_show_heavy_offer(PspUiState *ui, const char *site,
                             size_t script_bytes, uint32_t estimate_ms)
{
    if (ui == NULL || site == NULL) return;
    psp_ui_host_label(site, ui->heavy_offer_site, sizeof(ui->heavy_offer_site));
    ui->heavy_offer_script_bytes = ui_clamp_u32(script_bytes);
    uint32_t seconds = (estimate_ms + 500u) / 1000u;
    ui->heavy_offer_seconds = (uint16_t) (seconds > UINT16_MAX
                                              ? UINT16_MAX : seconds);
    ui->heavy_offer_arming = PSP_UI_STORAGE_OFFER_ARMING_FRAMES;
    ui->heavy_offer_frame = 0u;
    ui->cursor_visible = false;
    ui_open_overlay(ui, PSP_UI_SCREEN_HEAVY_OFFER);
}

void psp_ui_show_heavy_frame_offer(PspUiState *ui, const char *site,
                                   size_t script_bytes)
{
    if (ui == NULL || site == NULL) return;
    psp_ui_show_heavy_offer(ui, site, script_bytes, 0u);
    ui->heavy_offer_frame = 1u;
}

void psp_ui_show_youtube_login_offer(PspUiState *ui)
{
    if (ui == NULL) return;
    ui->heavy_offer_arming = PSP_UI_STORAGE_OFFER_ARMING_FRAMES;
    ui->cursor_visible = false;
    ui_open_overlay(ui, PSP_UI_SCREEN_YOUTUBE_LOGIN);
    ui->menu_selection = 2u; /* Not now: confirming a held button cannot opt in. */
}

void psp_ui_dismiss_youtube_login_offer(PspUiState *ui)
{
    if (ui != NULL && ui->screen == PSP_UI_SCREEN_YOUTUBE_LOGIN) ui_close_overlay(ui);
}

void psp_ui_show_heavy_scripts_status(PspUiState *ui, const char *status,
                                      unsigned duration_frames)
{
    if (ui == NULL) return;
    psp_ui_show_status(ui, status, duration_frames);
    ui->toast_kind = PSP_UI_TOAST_HEAVY_SCRIPTS;
}

void psp_ui_show_scripts_off_offer(PspUiState *ui)
{
    if (ui == NULL) return;
    psp_ui_show_status_ms(ui, "THIS PAGE RAN OUT OF SCRIPT MEMORY LAST TIME",
                          PSP_UI_SCRIPTS_OFF_OFFER_MS);
    ui->toast_kind = PSP_UI_TOAST_SCRIPTS_OFF_OFFER;
}

void psp_ui_show_basic_default_notice(PspUiState *ui)
{
    if (ui == NULL) return;
    psp_ui_show_basic_default_status(ui);
    ui->toast_kind = PSP_UI_TOAST_BASIC_DEFAULT;
}

void psp_ui_show_basic_default_status(PspUiState *ui)
{
    if (ui == NULL) return;
    psp_ui_show_status_ms(ui, "BASIC VIEW: SCRIPTS RAN OUT OF MEMORY LAST TIME",
                          PSP_UI_BASIC_DEFAULT_NOTICE_MS);
}

void psp_ui_show_commit_status(PspUiState *ui, const char *ready_status,
                               unsigned ready_frames,
                               const char *bot_wall_site,
                               unsigned bot_wall_frames,
                               PspUiCommitNotice notice)
{
    if (ui == NULL) return;
    if (bot_wall_site != NULL && bot_wall_site[0] != '\0'
        && psp_ui_show_site_blocked_status(ui, bot_wall_site,
                                           bot_wall_frames))
        return;
    if (notice == PSP_UI_COMMIT_NOTICE_BASIC_DEFAULT) {
        psp_ui_show_basic_default_notice(ui);
        return;
    }
    if (notice == PSP_UI_COMMIT_NOTICE_BASIC_DEFAULT_PASSIVE) {
        psp_ui_show_basic_default_status(ui);
        return;
    }
    if (ready_status != NULL)
        psp_ui_show_status(ui, ready_status, ready_frames);
}

void psp_ui_show_heavy_recovery(PspUiState *ui, const char *detail,
                                uint8_t actions)
{
    if (ui == NULL) return;
    psp_ui_show_failure_recovery_actions(ui, detail, actions);
    ui->failure_recovery_heavy = true;
}

static int analog_scroll_delta(PspUiState *ui, const PspUiInput *input)
{
    int analog = (int) input->analog_y - 128;
    int magnitude = analog < 0 ? -analog : analog;
    if (magnitude <= UI_ANALOG_DEAD_ZONE) {
        ui->analog_hold_ms = 0;
        ui->analog_scroll_remainder = 0;
        ui->analog_scroll_direction = 0;
        return 0;
    }
    int8_t direction = analog < 0 ? -1 : 1;
    if (direction != ui->analog_scroll_direction) {
        ui->analog_hold_ms = 0;
        ui->analog_scroll_remainder = 0;
        ui->analog_scroll_direction = direction;
    }
    unsigned elapsed_ms = input->elapsed_ms == 0 ? 16u : input->elapsed_ms;
    if (elapsed_ms > UI_ANALOG_MAX_ELAPSED_MS)
        elapsed_ms = UI_ANALOG_MAX_ELAPSED_MS;
    if (ui->analog_hold_ms < UI_ANALOG_MAX_HOLD_MS) {
        unsigned remaining = UI_ANALOG_MAX_HOLD_MS - ui->analog_hold_ms;
        ui->analog_hold_ms = (uint16_t) (
            ui->analog_hold_ms
            + (elapsed_ms < remaining ? elapsed_ms : remaining));
    }

    /* Quadratic stick response retains fine control near the dead zone.
       After half a second, a bounded time-based boost makes long documents
       practical without making frame-rate fluctuations change the distance. */
    unsigned active = (unsigned) (magnitude - UI_ANALOG_DEAD_ZONE);
    unsigned velocity = 60u + active * active * 1540u / (104u * 104u);
    if (ui->analog_hold_ms > 500u) {
        unsigned boost_ms = ui->analog_hold_ms - 500u;
        if (boost_ms > 1000u) boost_ms = 1000u;
        velocity += boost_ms * 800u / 1000u;
    }
    unsigned distance_milli =
        velocity * elapsed_ms + ui->analog_scroll_remainder;
    unsigned distance = distance_milli / 1000u;
    ui->analog_scroll_remainder = (uint16_t) (distance_milli % 1000u);
    return (int) direction * (int) distance;
}

static int analog_cursor_delta(int analog, unsigned elapsed_ms)
{
    int offset = analog - 128;
    int magnitude = offset < 0 ? -offset : offset;
    if (magnitude <= UI_ANALOG_DEAD_ZONE) return 0;
    unsigned active = (unsigned) (magnitude - UI_ANALOG_DEAD_ZONE);
    unsigned velocity = 24u + active * active * 376u / (103u * 103u);
    unsigned distance_milli = velocity * elapsed_ms;
    /* A live stick sample must move a visible pixel in the same frame. Near
       the dead zone the time-based subpixel distance used to need two or
       three frames before integer presentation changed, which felt like
       input latency even though sampling was current. */
    if (distance_milli < 1000u) distance_milli = 1000u;
    return (offset < 0 ? -1 : 1) * (int) distance_milli;
}

void psp_ui_suspend_page_input(PspUiState *ui)
{
    if (ui == NULL) return;
    ui->cursor_pointer_down = false;
    ui->analog_hold_ms = 0;
    ui->analog_scroll_remainder = 0;
    ui->analog_scroll_direction = 0;
    ui->focus_repeat_direction = 0;
    ui->focus_repeat_elapsed_ms = 0;
}

unsigned psp_ui_loading_input(PspUiState *ui, PspUiInput *input,
                              bool forwarded, bool media_visible)
{
    if (ui->screen == PSP_UI_SCREEN_PAGE) {
        if (input->pressed & PSP_UI_BUTTON_CANCEL) {
            input->pressed &= ~PSP_UI_BUTTON_CANCEL;
            return PSP_UI_LOAD_INPUT_CANCEL;
        }
        if (input->pressed == PSP_UI_BUTTON_CONFIRM && !media_visible
            && ui->toast_kind == PSP_UI_TOAST_VIDEO_DETAILS && ui->toast_frames
            && !ui->cursor_visible) return PSP_UI_LOAD_INPUT_DETAILS;
    }
    if (!forwarded) {
        /* Unsupervised loads accept only their own Cancel/Play controls. */
        psp_ui_suspend_page_input(ui);
        input->pressed = input->held = 0;
    }
    return PSP_UI_LOAD_INPUT_PENDING;
}

void psp_ui_finish_details_press(PspUiState *ui, PspUiIntent *intent,
                                 bool forwarded, bool played)
{
    if (played || !forwarded) intent->action = PSP_UI_ACTION_NONE;
    if (!played && !forwarded) psp_ui_suspend_page_input(ui);
}

bool psp_ui_color_mode_is_dark(BrowserColorMode mode, unsigned local_hour)
{
    if (mode == BROWSER_COLOR_MODE_DARK) return true;
    if (mode == BROWSER_COLOR_MODE_LIGHT) return false;
    /* A deliberately unsurprising local-time schedule. */
    return local_hour >= 19u || local_hour < 7u;
}

static unsigned dark_clamp6(int value)
{
    if (value < 0) return 0;
    if (value > 63) return 63;
    return (unsigned) value;
}

void psp_ui_apply_page_dark_rgb565(
    uint16_t *pixels, int width, int height, int stride)
{
    if (pixels == NULL || width <= 0 || height <= 0 || stride < width)
        return;
    for (int y = 0; y < height; y++) {
        uint16_t *row = pixels + (size_t) y * (size_t) stride;
        for (int x = 0; x < width; x++) {
            uint16_t source = row[x];
            int red = (int) tilefinch_rgb565_red_code(source) << 1;
            int green = (int) tilefinch_rgb565_green_code(source);
            int blue = (int) tilefinch_rgb565_blue_code(source) << 1;
            int luminance = (red + (green << 1) + blue) >> 2;
            int target = 56 - ((luminance * 3) >> 2);
            int delta = target - luminance;
            unsigned output_red = dark_clamp6(red + delta);
            unsigned output_green = dark_clamp6(green + delta);
            unsigned output_blue = dark_clamp6(blue + delta);
            row[x] = tilefinch_rgb565_pack_codes(
                output_red >> 1, output_green, output_blue >> 1);
        }
    }
}

static uint32_t repeat_directions(PspUiState *ui, uint32_t pressed,
                                  uint32_t held, uint32_t mask,
                                  unsigned elapsed_ms)
{
    uint32_t directional = pressed & mask;
    if ((pressed & ~mask) != 0) {
        ui->focus_repeat_direction = 0;
        ui->focus_repeat_elapsed_ms = 0;
    }
    uint32_t held_direction = held & mask;
    bool one_held_direction = held_direction != 0
        && (held_direction & (held_direction - 1u)) == 0;
    if (directional != 0) {
        ui->focus_repeat_direction =
            (uint16_t) (directional & (~directional + 1u));
        ui->focus_repeat_elapsed_ms = 0;
    } else if (one_held_direction
               && held_direction == ui->focus_repeat_direction) {
        unsigned accumulated = ui->focus_repeat_elapsed_ms + elapsed_ms;
        if (accumulated >= UI_FOCUS_REPEAT_DELAY_MS) {
            pressed |= held_direction;
            accumulated =
                UI_FOCUS_REPEAT_DELAY_MS - UI_FOCUS_REPEAT_INTERVAL_MS;
        }
        ui->focus_repeat_elapsed_ms = (uint16_t) accumulated;
    } else {
        ui->focus_repeat_direction =
            (uint16_t) (one_held_direction ? held_direction : 0u);
        ui->focus_repeat_elapsed_ms = 0;
    }
    return pressed;
}

/*
 * Squared distance from a point to a rectangle, zero inside it. Used only by
 * the cursor handoff, which wants the nearest row to where the cursor was.
 */
static long ui_rect_distance_squared(UiRect rect, int x, int y)
{
    long dx = x < rect.x ? rect.x - x
        : (x >= rect.x + rect.width ? x - (rect.x + rect.width - 1) : 0);
    long dy = y < rect.y ? rect.y - y
        : (y >= rect.y + rect.height ? y - (rect.y + rect.height - 1) : 0);
    return dx * dx + dy * dy;
}

static size_t ui_home_nearest_row(const PspUiState *ui, int x, int y)
{
    size_t rows = psp_ui_home_row_count(ui);
    size_t nearest = 0;
    long best = -1;
    for (size_t at = 0; at < rows; at++) {
        long distance = ui_rect_distance_squared(
            psp_ui_home_row_rect(ui, at), x, y);
        if (best < 0 || distance < best) {
            best = distance;
            nearest = at;
        }
    }
    return nearest;
}

/* Only rows currently on screen can be under the cursor. */
static size_t ui_collections_nearest_row(const PspUiState *ui, int y)
{
    size_t rows = psp_ui_collections_row_count(ui);
    if (rows == 0) return 0;
    size_t first = ui->collections_first_row;
    size_t end = first + UI_COLLECTIONS_VISIBLE_ROWS;
    if (end > rows) end = rows;
    int offset = y - UI_COLLECTIONS_ROW_TOP;
    if (offset < 0) return first;
    size_t at = first + (size_t) (offset / UI_COLLECTIONS_ROW_STRIDE);
    return at >= end ? (end == 0 ? 0 : end - 1u) : at;
}

static size_t ui_home_step(const PspUiState *ui, size_t selection,
                           uint32_t pressed)
{
    size_t rows = psp_ui_home_row_count(ui);
    if (rows == 0) return 0;
    size_t tiles = psp_ui_home_tile_count(ui);
    size_t tile_rows = (tiles + UI_HOME_TILE_COLUMNS - 1u)
        / UI_HOME_TILE_COLUMNS;
    if (selection < tiles) {
        size_t column = selection % UI_HOME_TILE_COLUMNS;
        size_t row = selection / UI_HOME_TILE_COLUMNS;
        size_t row_first = row * UI_HOME_TILE_COLUMNS;
        size_t row_width = tiles - row_first;
        if (row_width > UI_HOME_TILE_COLUMNS)
            row_width = UI_HOME_TILE_COLUMNS;
        if (pressed & PSP_UI_BUTTON_LEFT)
            return row_first + (column + row_width - 1u) % row_width;
        if (pressed & PSP_UI_BUTTON_RIGHT)
            return row_first + (column + 1u) % row_width;
        if (pressed & PSP_UI_BUTTON_DOWN) {
            size_t below = selection + UI_HOME_TILE_COLUMNS;
            if (below < tiles) return below;
            /* Past the last tile row the list is what comes next; with no
               CONTINUE entries the grid wraps to its own top. */
            return rows > tiles ? tiles : column;
        }
        if (pressed & PSP_UI_BUTTON_UP) {
            if (row > 0) return selection - UI_HOME_TILE_COLUMNS;
            return rows > tiles ? rows - 1u
                                : row_first
                                      + (tile_rows - 1u)
                                            * UI_HOME_TILE_COLUMNS + column;
        }
        return selection;
    }
    if (pressed & PSP_UI_BUTTON_DOWN)
        return selection + 1u < rows ? selection + 1u : 0u;
    if (pressed & PSP_UI_BUTTON_UP) {
        if (selection > tiles) return selection - 1u;
        /* Back into the grid, landing on the last row's first column. */
        return tiles == 0 ? rows - 1u
                          : (tile_rows - 1u) * UI_HOME_TILE_COLUMNS;
    }
    return selection;
}

/*
 * Native-surface input. Kept in one place so both surfaces share the same
 * traversal, cursor handoff, and hint ownership rules; the page handling in
 * psp_ui_update() below never runs while a surface is showing.
 */
/* Keeps the selected row inside the fixed row window. */
static void ui_collections_reveal(PspUiState *ui)
{
    size_t rows = psp_ui_collections_row_count(ui);
    if (rows == 0) {
        ui->collections_first_row = 0;
        return;
    }
    size_t selection = ui->collections_selection;
    size_t first = ui->collections_first_row;
    if (selection < first) first = selection;
    else if (selection >= first + UI_COLLECTIONS_VISIBLE_ROWS)
        first = selection - UI_COLLECTIONS_VISIBLE_ROWS + 1u;
    size_t maximum_first = rows > UI_COLLECTIONS_VISIBLE_ROWS
        ? rows - UI_COLLECTIONS_VISIBLE_ROWS : 0u;
    if (first > maximum_first) first = maximum_first;
    ui->collections_first_row = (uint8_t) first;
}

/*
 * The five sections switch with L/R, matching the settings overlay. The
 * surface changes section itself and reports it, because the row data behind
 * a section belongs to the frontend and has to be refreshed with it.
 */
static PspUiAction ui_collections_section_action(unsigned section)
{
    switch (section % PSP_UI_COLLECTION_SECTION_COUNT) {
        case PSP_UI_COLLECTION_BOOKMARKS:
            return PSP_UI_ACTION_SHOW_BOOKMARKS;
        case PSP_UI_COLLECTION_HISTORY:
            return PSP_UI_ACTION_SHOW_HISTORY;
        case PSP_UI_COLLECTION_DOWNLOADS:
            return PSP_UI_ACTION_SHOW_DOWNLOADS;
        case PSP_UI_COLLECTION_SCREENSHOTS:
            return PSP_UI_ACTION_SHOW_SCREENSHOTS;
        case PSP_UI_COLLECTION_SAVED:
        default:
            return PSP_UI_ACTION_SHOW_OFFLINE;
    }
}

static void ui_update_collections(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    size_t rows = psp_ui_collections_row_count(ui);
    if (pressed & (PSP_UI_BUTTON_PAGE_UP | PSP_UI_BUTTON_PAGE_DOWN)) {
        unsigned section = ui->collections_section;
        section = (pressed & PSP_UI_BUTTON_PAGE_UP)
            ? (section + PSP_UI_COLLECTION_SECTION_COUNT - 1u)
                  % PSP_UI_COLLECTION_SECTION_COUNT
            : (section + 1u) % PSP_UI_COLLECTION_SECTION_COUNT;
        psp_ui_show_collections(ui, (PspUiCollectionSection) section);
        intent->action = ui_collections_section_action(section);
        intent->visual_changed = true;
        return;
    }
    if (ui->collections_section == PSP_UI_COLLECTION_BOOKMARKS && ui->collections) {
        unsigned mode = ui->collections->bookmark_mode;
        if ((pressed & PSP_UI_BUTTON_CANCEL) && mode != PSP_BOOKMARK_ALL)
            intent->action = PSP_UI_ACTION_BOOKMARK_BACK;
        else if (mode > PSP_BOOKMARK_FILTERED) {
            if ((pressed & PSP_UI_BUTTON_CONFIRM) && rows)
                intent->action = PSP_UI_ACTION_BOOKMARK_CHOOSE;
            else pressed &= ~PSP_UI_BUTTON_RELOAD;
        } else if ((pressed & PSP_UI_BUTTON_RELOAD) && rows)
            intent->action = PSP_UI_ACTION_BOOKMARK_TOOLS;
        else if (pressed & PSP_UI_BUTTON_RIGHT)
            intent->action = PSP_UI_ACTION_BOOKMARK_SEARCH;
        if (intent->action != PSP_UI_ACTION_NONE) {
            intent->list_index = ui->collections_selection;
            intent->visual_changed = true;
            return;
        }
    }
    if (pressed & PSP_UI_BUTTON_CANCEL) {
        if (ui->collections_delete_confirmation != 0) {
            ui->collections_delete_confirmation = 0;
        } else {
            PspUiScreen destination = ui->collections_return_home
                ? PSP_UI_SCREEN_HOME : PSP_UI_SCREEN_PAGE;
            /* Home and Collections borrow the same union slot. Its rows
               are not Home tiles, and a bookmark edit can also change
               which URLs those tiles should open. */
            ui->collections = NULL;
            if (destination == PSP_UI_SCREEN_HOME)
                intent->action = PSP_UI_ACTION_LIBRARY_RETURN_HOME;
            ui->base_screen = (uint8_t) destination;
            ui->screen = destination;
        }
        intent->visual_changed = true;
        return;
    }
    if (rows == 0) return;
    if (pressed & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN)) {
        ui->collections_delete_confirmation = 0;
        size_t selection = ui->collections_selection;
        selection = (pressed & PSP_UI_BUTTON_UP)
            ? (selection + rows - 1u) % rows
            : (selection + 1u) % rows;
        ui->collections_selection = (uint8_t) selection;
        ui_collections_reveal(ui);
        ui->focus_settle_frames = PSP_THEME_MOTION_FOCUS_FRAMES;
        intent->visual_changed = true;
        return;
    }
    if (pressed & PSP_UI_BUTTON_RELOAD) {
        /* Deletion is destructive and unattended, so it always costs two
           deliberate presses on the same row. */
        if (!ui->collections->rows[ui->collections_selection].deletable) {
            psp_ui_show_status(ui, "THIS CANNOT BE DELETED", 120);
            intent->visual_changed = true;
            return;
        }
        uint8_t confirmation = (uint8_t) (ui->collections_selection + 1u);
        if (ui->collections_delete_confirmation != confirmation) {
            ui->collections_delete_confirmation = confirmation;
        } else {
            ui->collections_delete_confirmation = 0;
            intent->action = PSP_UI_ACTION_COLLECTION_DELETE;
            intent->list_index = ui->collections_selection;
        }
        intent->visual_changed = true;
        return;
    }
    if (pressed & PSP_UI_BUTTON_CONFIRM) {
        ui->collections_delete_confirmation =
            UI_COLLECTIONS_ACTIVATION_FEEDBACK;
        intent->action = PSP_UI_ACTION_COLLECTION_ACTIVATE;
        intent->list_index = ui->collections_selection;
        intent->visual_changed = true;
    }
}

static void ui_update_native_surface(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    if (ui->screen != PSP_UI_SCREEN_HOME) {
        ui_update_collections(ui, pressed, intent);
        return;
    }

    size_t rows = psp_ui_home_row_count(ui);
    if (pressed & PSP_UI_BUTTON_CANCEL) {
        /* Home is the floor of the chrome, not a page with a back entry.
           Say so instead of silently doing nothing. */
        psp_ui_show_status(ui, "ALREADY HOME", 120);
        intent->visual_changed = true;
        return;
    }
    if (rows == 0) return;
    uint32_t directional = pressed
        & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN
           | PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_RIGHT);
    if (directional != 0) {
        size_t next = ui_home_step(ui, ui->home_selection, directional);
        if (next >= rows) next = rows - 1u;
        if (next != ui->home_selection) {
            ui->home_selection = (uint8_t) next;
            ui->focus_settle_frames = PSP_THEME_MOTION_FOCUS_FRAMES;
        }
        intent->visual_changed = true;
        return;
    }
    if (pressed & PSP_UI_BUTTON_CONFIRM) {
        intent->action = PSP_UI_ACTION_HOME_ACTIVATE;
        intent->list_index = ui->home_selection;
        intent->visual_changed = true;
    }
}

size_t psp_ui_site_data_sites(const PspUiState *ui)
{
    return ui->site_storage != NULL ? ui->site_storage->count : 0u;
}

/* Ask -> Memory Stick -> RAM only -> Ask; This session steps to Memory
   Stick (and Left back to Ask). */
static uint8_t ui_site_storage_step(uint8_t state, int direction)
{
    static const uint8_t next[4] = {
        BROWSER_SITE_STORAGE_STICK, BROWSER_SITE_STORAGE_MEMORY_ONLY,
        BROWSER_SITE_STORAGE_ASK, BROWSER_SITE_STORAGE_STICK
    };
    static const uint8_t previous[4] = {
        BROWSER_SITE_STORAGE_MEMORY_ONLY, BROWSER_SITE_STORAGE_ASK,
        BROWSER_SITE_STORAGE_STICK, BROWSER_SITE_STORAGE_ASK
    };
    return direction < 0 ? previous[state & 3u] : next[state & 3u];
}

static unsigned ui_cycle_size(const unsigned *sizes, size_t count,
                              unsigned current, unsigned fallback,
                              int direction)
{
    size_t selected = fallback;
    for (size_t at = 0; at < count; at++)
        if (sizes[at] == current) selected = at;
    return sizes[(selected + count + (size_t) (direction < 0 ? -1 : 1))
                 % count];
}

static void ui_site_data_leave(PspUiState *ui)
{
    ui->site_storage = NULL;
    ui->data_clear_confirmation = 0;
    if (ui->site_storage_from_site_info) {
        ui->site_storage_from_site_info = 0u;
        ui->menu_selection = UI_SITE_INFO_ROW_SITE_STORAGE;
        ui_open_parent_overlay(ui, PSP_UI_SCREEN_PAGE_INFORMATION);
    } else {
        ui_open_parent_overlay(ui, PSP_UI_SCREEN_OPTION_ITEMS);
    }
}

static TILEFINCH_OUT_OF_LINE void ui_update_site_data(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    size_t sites = psp_ui_site_data_sites(ui);
    size_t rows = sites + UI_SITE_DATA_FIXED_ROWS;
    size_t selection = ui->data_options_selection < rows
        ? ui->data_options_selection : rows - 1u;
    if (pressed & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN)) {
        selection = (selection
                     + ((pressed & PSP_UI_BUTTON_UP) ? rows - 1u : 1u))
            % rows;
        ui->data_clear_confirmation = 0;
    } else if (pressed & (PSP_UI_BUTTON_PAGE_UP | PSP_UI_BUTTON_PAGE_DOWN)) {
        /* L/R jump between sections: sites, Memory Stick, caches, clear. */
        const size_t starts[4] = {
            0u, sites + UI_SITE_DATA_OFFER, sites + UI_SITE_DATA_MEMORY_CACHE,
            sites + UI_SITE_DATA_CLEAR_CACHE
        };
        size_t section = 0;
        for (size_t at = 0; at < 4u; at++)
            if (selection >= starts[at]) section = at;
        if (pressed & PSP_UI_BUTTON_PAGE_DOWN)
            section = section == 3u ? 3u : section + 1u;
        else if (selection == starts[section] && section != 0u)
            section--;
        if (section == 0u && sites == 0u && (pressed & PSP_UI_BUTTON_PAGE_UP))
            section = 1u;
        selection = starts[section];
        ui->data_clear_confirmation = 0;
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        if (ui->data_clear_confirmation != 0)
            ui->data_clear_confirmation = 0;
        else
            ui_site_data_leave(ui);
        intent->visual_changed = true;
        return;
    } else if (pressed & (PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_RIGHT
                          | PSP_UI_BUTTON_CONFIRM)) {
        int direction = (pressed & PSP_UI_BUTTON_LEFT) ? -1 : 1;
        if (selection < sites) {
            if (pressed & PSP_UI_BUTTON_CONFIRM) {
                ui->data_options_selection = (uint8_t) selection;
                ui->data_clear_confirmation = 0;
                ui_open_child_overlay(ui, PSP_UI_SCREEN_STORAGE_SITE);
                intent->visual_changed = true;
                return;
            }
            intent->setting.id = PSP_UI_SETTING_SITE_STORAGE_LISTED;
            intent->setting.value.unsigned_value = ui_site_storage_step(
                ui->site_storage->rows[selection].state, direction);
            intent->list_index = (uint8_t) selection;
        } else {
            size_t row = selection - sites;
            if (row == UI_SITE_DATA_OFFER) {
                ui->site_storage_offers = !ui->site_storage_offers;
                intent->setting.id = PSP_UI_SETTING_SITE_STORAGE_OFFERS;
                intent->setting.value.boolean = ui->site_storage_offers;
            } else if (row == UI_SITE_DATA_SAVE_AT_EXIT) {
                ui->persist_local_storage = !ui->persist_local_storage;
                intent->setting.id = PSP_UI_SETTING_PERSIST_LOCAL_STORAGE;
                intent->setting.value.boolean = ui->persist_local_storage;
            } else if (row == UI_SITE_DATA_MEMORY_CACHE) {
                static const unsigned sizes[] = {256, 512, 1024, 2048, 4096};
                ui->live_cache_kib = ui_cycle_size(
                    sizes, sizeof(sizes) / sizeof(sizes[0]),
                    ui->live_cache_kib, 1u, direction);
                intent->setting.id = PSP_UI_SETTING_LIVE_CACHE_KIB;
                intent->setting.value.unsigned_value = ui->live_cache_kib;
            } else if (row == UI_SITE_DATA_DISK_CACHE) {
                static const unsigned sizes[] = {0, 1, 2, 4};
                ui->persistent_cache_mb = ui_cycle_size(
                    sizes, sizeof(sizes) / sizeof(sizes[0]),
                    ui->persistent_cache_mb, 0u, direction);
                intent->setting.id = PSP_UI_SETTING_PERSISTENT_CACHE_MB;
                intent->setting.value.unsigned_value =
                    ui->persistent_cache_mb;
            } else if (row == UI_SITE_DATA_COMPILED_SCRIPTS) {
                ui->keep_compiled_scripts = !ui->keep_compiled_scripts;
                intent->setting.id = PSP_UI_SETTING_KEEP_COMPILED_SCRIPTS;
                intent->setting.value.boolean = ui->keep_compiled_scripts;
            } else if (pressed & PSP_UI_BUTTON_CONFIRM) {
                uint8_t confirmation = (uint8_t) (selection + 1u);
                if (ui->data_clear_confirmation != confirmation) {
                    ui->data_clear_confirmation = confirmation;
                } else {
                    ui->data_clear_confirmation = 0;
                    intent->clear_cache_requested =
                        row == UI_SITE_DATA_CLEAR_CACHE;
                    intent->clear_compiled_scripts_requested =
                        row == UI_SITE_DATA_CLEAR_COMPILED;
                    intent->clear_cookies_requested =
                        row == UI_SITE_DATA_CLEAR_COOKIES;
                    intent->clear_local_storage_requested =
                        row == UI_SITE_DATA_CLEAR_LOCAL;
                    intent->clear_session_storage_requested =
                        row == UI_SITE_DATA_CLEAR_SESSION;
                }
            }
        }
    } else {
        return;
    }
    ui->data_options_selection = (uint8_t) selection;
    intent->visual_changed = true;
}

/* One site's panel. data_clear_confirmation holds its row: 0 the choice,
   1 Delete, 2 Delete waiting for its second X. */
static TILEFINCH_OUT_OF_LINE void ui_update_storage_site(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    size_t site = ui->data_options_selection;
    if (site >= psp_ui_site_data_sites(ui)) {
        ui->data_clear_confirmation = 0;
        ui_open_parent_overlay(ui, PSP_UI_SCREEN_DATA_OPTIONS);
        intent->visual_changed = true;
        return;
    }
    uint8_t row = ui->data_clear_confirmation;
    if (pressed & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN)) {
        ui->data_clear_confirmation = row == 0u ? 1u : 0u;
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        if (row == 2u) {
            ui->data_clear_confirmation = 1u;
        } else {
            ui->data_clear_confirmation = 0;
            ui_open_parent_overlay(ui, PSP_UI_SCREEN_DATA_OPTIONS);
        }
    } else if (row == 0u
               && (pressed & (PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_RIGHT
                              | PSP_UI_BUTTON_CONFIRM))) {
        intent->setting.id = PSP_UI_SETTING_SITE_STORAGE_LISTED;
        intent->setting.value.unsigned_value = ui_site_storage_step(
            ui->site_storage->rows[site].state,
            (pressed & PSP_UI_BUTTON_LEFT) ? -1 : 1);
        intent->list_index = (uint8_t) site;
    } else if (row != 0u && (pressed & PSP_UI_BUTTON_CONFIRM)) {
        if (row == 1u) {
            ui->data_clear_confirmation = 2u;
        } else {
            ui->data_clear_confirmation = 0;
            intent->action = PSP_UI_ACTION_SITE_STORAGE_DELETE;
            intent->list_index = (uint8_t) site;
            ui_open_parent_overlay(ui, PSP_UI_SCREEN_DATA_OPTIONS);
        }
    } else {
        return;
    }
    intent->visual_changed = true;
}

static TILEFINCH_OUT_OF_LINE void ui_update_heavy_offer(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    PspUiAction answer = PSP_UI_ACTION_NONE;
    bool frame = ui->heavy_offer_frame != 0u;
    if (pressed & PSP_UI_BUTTON_CONFIRM)
        answer = frame ? PSP_UI_ACTION_HEAVY_FRAME_START
                       : PSP_UI_ACTION_HEAVY_RUN_SESSION;
    else if ((pressed & PSP_UI_BUTTON_TOOLBAR) && !frame)
        answer = PSP_UI_ACTION_HEAVY_RUN_ALWAYS;
    else if (pressed & PSP_UI_BUTTON_CANCEL)
        answer = frame ? PSP_UI_ACTION_HEAVY_FRAME_NOT_NOW
                       : PSP_UI_ACTION_HEAVY_CANCEL;
    if (answer == PSP_UI_ACTION_NONE) return;
    intent->action = answer;
    ui_close_overlay(ui);
    intent->visual_changed = true;
}

static TILEFINCH_OUT_OF_LINE void ui_update_storage_offer(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    PspUiAction answer = PSP_UI_ACTION_NONE;
    if (pressed & PSP_UI_BUTTON_CONFIRM)
        answer = PSP_UI_ACTION_STORAGE_OFFER_SESSION;
    else if (pressed & PSP_UI_BUTTON_TOOLBAR)
        answer = PSP_UI_ACTION_STORAGE_OFFER_ALWAYS;
    else if (pressed & PSP_UI_BUTTON_CANCEL)
        answer = PSP_UI_ACTION_STORAGE_OFFER_DECLINE;
    if (answer == PSP_UI_ACTION_NONE) return;
    intent->action = answer;
    ui_close_overlay(ui);
    intent->visual_changed = true;
}

static TILEFINCH_OUT_OF_LINE void ui_update_youtube_login(
    PspUiState *ui, uint32_t pressed, PspUiIntent *intent)
{
    static const PspUiAction answers[] = {
        PSP_UI_ACTION_YOUTUBE_LOGIN_SAVE, PSP_UI_ACTION_YOUTUBE_LOGIN_ALWAYS,
        PSP_UI_ACTION_YOUTUBE_LOGIN_NOT_NOW, PSP_UI_ACTION_YOUTUBE_LOGIN_NEVER
    };
    if (pressed & PSP_UI_BUTTON_UP) {
        ui->menu_selection = (ui->menu_selection + 3u) % 4u;
        intent->visual_changed = true;
    } else if (pressed & PSP_UI_BUTTON_DOWN) {
        ui->menu_selection = (ui->menu_selection + 1u) % 4u;
        intent->visual_changed = true;
    }
    if (pressed & PSP_UI_BUTTON_CANCEL)
        intent->action = PSP_UI_ACTION_YOUTUBE_LOGIN_NOT_NOW;
    else if (pressed & PSP_UI_BUTTON_CONFIRM)
        intent->action = answers[ui->menu_selection % 4u];
    if (intent->action != PSP_UI_ACTION_NONE) {
        ui_close_overlay(ui);
        intent->visual_changed = true;
    }
}

PspUiIntent psp_ui_update(PspUiState *ui, const PspUiInput *input)
{
    PspUiIntent intent = { .action = PSP_UI_ACTION_NONE };
    if (ui == NULL || input == NULL) return intent;
    bool portrait = ui->portrait && ui->screen == PSP_UI_SCREEN_PAGE;
    PspUiInput logical;
    if (portrait) {
        logical = psp_ui_portrait_input(*input);
        input = &logical;
    }
    if (ui->portrait_scrolling &&
        (!portrait || !(input->held & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN)))) {
        ui->portrait_scrolling = false;
        intent.scroll_settle = portrait && !ui->page_gamepad_capture;
    }
    ui->loading_phase = (ui->loading_phase + 1u) % 1024u;
    if (ui->overlay_animation_frames > 0) {
        ui->overlay_animation_frames--;
        intent.visual_changed = true;
    }
    if (ui->toast_entry_frames > 0) {
        ui->toast_entry_frames--;
        intent.visual_changed = true;
    }
    if (ui->focus_settle_frames > 0) {
        ui->focus_settle_frames--;
        intent.visual_changed = true;
    }
    /*
     * The cursor arrives and leaves over the same focus-settle budget the
     * rings use, instead of appearing at full strength mid-gesture and
     * vanishing mid-press. The step runs here, before every early exit this
     * function has, so no path can skip a frame of the fade; the frame that
     * first moves the cursor lights it directly so the fade never costs the
     * user a frame of feedback.
     */
    unsigned cursor_fade_target = ui->cursor_visible
        ? PSP_THEME_MOTION_FOCUS_FRAMES : 0u;
    if (ui->cursor_fade != cursor_fade_target) {
        ui->cursor_fade = ui->cursor_fade < cursor_fade_target
            ? ui->cursor_fade + 1u : ui->cursor_fade - 1u;
        intent.visual_changed = true;
    }
    if (ui->toast_frames & UI_TOAST_TIMED) {
        /* A timed toast counts real time, whatever the frame rate. */
        unsigned spent = input->elapsed_ms == 0 ? 16u : input->elapsed_ms;
        unsigned left = ui->toast_frames & (UI_TOAST_TIMED - 1u);
        spent = spent < 4u ? 1u : spent / 4u;
        ui->toast_frames = (uint16_t) (spent >= left
            ? 1u : UI_TOAST_TIMED | (left - spent));
    }
    if (ui->toast_frames > 0 && !(ui->toast_frames & UI_TOAST_TIMED)) {
        ui->toast_frames--;
        if (ui->toast_frames == 0) {
            /* TLS guidance outlives its toast (the failure sheet); a
               heavy-scripts toast answers only while showing. */
            if (ui->toast_kind == PSP_UI_TOAST_WIFI_SIGN_IN
                || ui->toast_kind == PSP_UI_TOAST_GLYPH_OFFER
                || ui->toast_kind == PSP_UI_TOAST_LANGUAGE_REPAIR)
                ui->toast_kind = PSP_UI_TOAST_PLAIN;
            intent.visual_changed = true;
        }
    }

    uint32_t pressed = input->pressed;
    unsigned elapsed_ms = input->elapsed_ms == 0 ? 16u : input->elapsed_ms;
    if (elapsed_ms > UI_ANALOG_MAX_ELAPSED_MS)
        elapsed_ms = UI_ANALOG_MAX_ELAPSED_MS;
    if (ui->cursor_pointer_down
        && !(input->held & PSP_UI_BUTTON_CONFIRM)) {
        ui->cursor_pointer_down = false;
        intent.pointer_phase = PSP_UI_POINTER_UP;
        intent.pointer_x = ui->cursor_x_milli / 1000;
        intent.pointer_y = ui->cursor_y_milli / 1000;
    }
    uint32_t directional = pressed
        & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN
           | PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_RIGHT);
    if ((pressed & ~PSP_UI_BUTTON_CONFIRM) != 0
        && ui->cursor_pointer_down) {
        ui->cursor_pointer_down = false;
        intent.pointer_phase = PSP_UI_POINTER_CANCEL;
        intent.pointer_x = ui->cursor_x_milli / 1000;
        intent.pointer_y = ui->cursor_y_milli / 1000;
    }
    /*
     * Implicit cursor handoff. There is no mode switch between pointing and
     * pressing: analog movement fades the cursor in, and the first direction
     * pressed while it is visible hands its position to focus rather than
     * moving focus from wherever it happened to be. The press is spent on
     * the handoff; the next press moves.
     */
    bool cursor_handoff = directional != 0 && ui->cursor_visible
        && ui->analog_cursor_enabled;
    int handoff_x = ui->cursor_x_milli / 1000;
    int handoff_y = ui->cursor_y_milli / 1000;
    if (directional != 0) {
        if (ui->cursor_visible) intent.visual_changed = true;
        ui->cursor_visible = false;
    }
    bool activity = pressed != 0 || input->held != 0
        || input->analog_x < 104 || input->analog_x > 152
        || input->analog_y < 104 || input->analog_y > 152;
    if (activity) {
        ui->activity_frames = UI_AUTOHIDE_FRAMES;
    } else if (ui->activity_frames > 0) {
        ui->activity_frames--;
        if (ui->activity_frames == 0 && !ui->loading
            && !ui_has_overlay(ui)) {
            ui->chrome_visible = false;
            ui->focus_hint_visible = false;
            intent.visual_changed = true;
        }
    }
    if (ui_has_overlay(ui)) {
        /* Overlay time must not count as sustained page scrolling. */
        ui->analog_hold_ms = 0;
        ui->analog_scroll_remainder = 0;
        ui->analog_scroll_direction = 0;
        if (ui->screen != PSP_UI_SCREEN_FIND) {
            ui->focus_repeat_direction = 0;
            ui->focus_repeat_elapsed_ms = 0;
        }
        /* Native surfaces are chrome the cursor is meant to reach; only the
           panel overlays above the page take it away. */
        if (!psp_ui_screen_is_native_surface(ui->screen))
            ui->cursor_visible = false;
    }

    if ((ui->screen == PSP_UI_SCREEN_HEAVY_OFFER
         || ui->screen == PSP_UI_SCREEN_YOUTUBE_LOGIN)
        && ui->heavy_offer_arming != 0) {
        ui->heavy_offer_arming--;
        return intent;
    }
    if (ui->screen == PSP_UI_SCREEN_STORAGE_OFFER
        && ui->storage_offer_arming != 0) {
        ui->storage_offer_arming--;
        return intent;
    }

    /* Only these surfaces have free shoulder buttons. Reuse the Start
       path so closing a menu and cancelling the keyboard work as usual. */
    if ((ui->screen == PSP_UI_SCREEN_HOME || ui->screen == PSP_UI_SCREEN_MENU)
        && (pressed == PSP_UI_BUTTON_PAGE_UP || pressed == PSP_UI_BUTTON_PAGE_DOWN)) {
        intent.quick_search = pressed == PSP_UI_BUTTON_PAGE_UP ? ui->quick_left : ui->quick_right;
        if (intent.quick_search) pressed = PSP_UI_BUTTON_ADDRESS;
    }

    /* Menu-owned screens and the global Menu-button escape are routed through
       one controller. Ordinary page frames do not cross the function
       boundary, keeping this refactor out of the steady browsing hot path. */
    if ((pressed & PSP_UI_BUTTON_MENU) != 0u
        || psp_ui_menu_owns_screen(ui->screen)) {
        if (psp_ui_menu_update(ui, pressed, &intent)) return intent;
    }

    if (psp_ui_glyph_offer_visible(ui)
        && ui_update_glyph_offer(ui, pressed, &intent)) return intent;
    if (ui->toast_kind == PSP_UI_TOAST_LANGUAGE_REPAIR
        && ui->toast_frames != 0
        && ui_update_language_repair(ui, pressed, &intent)) return intent;

    if (ui->toast_kind == PSP_UI_TOAST_HEAVY_SCRIPTS && ui->toast_frames != 0
        && ui->screen == PSP_UI_SCREEN_PAGE) {
        if (pressed & PSP_UI_BUTTON_CONFIRM) {
            ui->toast_kind = PSP_UI_TOAST_PLAIN;
            ui->toast_frames = 0;
            intent.action = PSP_UI_ACTION_HEAVY_STOP_SCRIPTS;
            intent.visual_changed = true;
            return intent;
        }
        if (pressed & PSP_UI_BUTTON_CANCEL) {
            ui->toast_kind = PSP_UI_TOAST_PLAIN;
            ui->toast_frames = 0;
            intent.visual_changed = true;
            return intent;
        }
    }
    if (ui->toast_kind == PSP_UI_TOAST_BASIC_DEFAULT
        && ui->toast_frames != 0 && ui->screen == PSP_UI_SCREEN_PAGE
        && (pressed & (PSP_UI_BUTTON_CONFIRM | PSP_UI_BUTTON_CANCEL)) != 0) {
        if ((pressed & PSP_UI_BUTTON_CONFIRM) != 0)
            intent.action = PSP_UI_ACTION_TRY_FULL_PAGE;
        ui->toast_kind = PSP_UI_TOAST_PLAIN;
        ui->toast_frames = 0;
        intent.visual_changed = true;
        return intent;
    }
    if (ui->toast_kind == PSP_UI_TOAST_SCRIPTS_OFF_OFFER
        && ui->toast_frames != 0 && ui->screen == PSP_UI_SCREEN_PAGE
        && (pressed & (PSP_UI_BUTTON_CONFIRM | PSP_UI_BUTTON_CANCEL)) != 0) {
        intent.action = (pressed & PSP_UI_BUTTON_CONFIRM) != 0
            ? PSP_UI_ACTION_SCRIPTS_OFF_ACCEPT
            : PSP_UI_ACTION_SCRIPTS_OFF_DECLINE;
        ui->toast_kind = PSP_UI_TOAST_PLAIN;
        ui->toast_frames = 0;
        intent.visual_changed = true;
        return intent;
    }
    if (ui->toast_kind == PSP_UI_TOAST_WIFI_SIGN_IN && ui->toast_frames != 0) {
        if (pressed & PSP_UI_BUTTON_CONFIRM) {
            ui->toast_kind = PSP_UI_TOAST_PLAIN;
            ui->toast_frames = 0;
            intent.action = PSP_UI_ACTION_CHECK_WIFI_SIGN_IN;
            intent.visual_changed = true;
            return intent;
        }
        if (pressed & PSP_UI_BUTTON_CANCEL) {
            ui->toast_kind = PSP_UI_TOAST_PLAIN;
            ui->toast_frames = 0;
            intent.visual_changed = true;
            return intent;
        }
    }

    if (ui->screen == PSP_UI_SCREEN_UPDATE) {
        if (pressed & PSP_UI_BUTTON_CONFIRM) {
            if (ui->update_primary_enabled)
                intent.update_primary_requested = true;
            intent.visual_changed = true;
        } else if ((pressed & PSP_UI_BUTTON_RELOAD)
                   && ui->update_discard_enabled) {
            intent.update_discard_requested = true;
            intent.visual_changed = true;
        } else if ((pressed & PSP_UI_BUTTON_RELOAD)
                   && !ui->update_cancel_enabled
                   && ui->update_channel == BROWSER_UPDATE_CHANNEL_STABLE) {
            ui->data_options_selection = 0u;
            ui->update_history_count = 0u;
            ui->update_history_phase = TILEFINCH_UPDATE_HISTORY_LOADING;
            ui_open_child_overlay(ui, PSP_UI_SCREEN_UPDATE_VERSIONS);
            intent.update_versions_requested = true;
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_CANCEL) {
            if (ui->update_cancel_enabled) {
                intent.update_cancel_requested = true;
            } else {
                ui_open_parent_overlay(ui, PSP_UI_SCREEN_OPTION_ITEMS);
            }
            intent.visual_changed = true;
        }
        return intent;
    }

    if (ui->screen == PSP_UI_SCREEN_UPDATE_VERSIONS) {
        size_t count = ui->update_history_count;
        bool ready = ui->update_history_phase
            == TILEFINCH_UPDATE_HISTORY_READY;
        if (ready && count != 0 && (pressed & PSP_UI_BUTTON_UP)) {
            ui->data_options_selection = (uint8_t) (
                (ui->data_options_selection + count - 1u) % count);
            intent.visual_changed = true;
        } else if (ready && count != 0 && (pressed & PSP_UI_BUTTON_DOWN)) {
            ui->data_options_selection = (uint8_t) (
                (ui->data_options_selection + 1u) % count);
            intent.visual_changed = true;
        } else if (ready && count != 0
                   && (pressed & PSP_UI_BUTTON_CONFIRM)) {
            intent.update_version_selected = true;
            intent.list_index = ui->data_options_selection;
            ui_open_parent_overlay(ui, PSP_UI_SCREEN_UPDATE);
            intent.visual_changed = true;
        } else if (ui->update_history_phase
                       == TILEFINCH_UPDATE_HISTORY_ERROR
                   && (pressed & PSP_UI_BUTTON_CONFIRM)) {
            ui->update_history_phase = TILEFINCH_UPDATE_HISTORY_LOADING;
            intent.update_versions_requested = true;
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_CANCEL) {
            ui_open_parent_overlay(ui, PSP_UI_SCREEN_UPDATE);
            intent.update_versions_closed = true;
            intent.visual_changed = true;
        }
        return intent;
    }

    if (ui->screen == PSP_UI_SCREEN_DIAGNOSTIC_QR) {
        if (pressed & PSP_UI_BUTTON_CANCEL) {
            ui_open_parent_overlay(ui, PSP_UI_SCREEN_HELP);
            intent.action = PSP_UI_ACTION_CLOSE_DIAGNOSTIC_QR;
            intent.visual_changed = true;
        } else if (pressed & (PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_PAGE_UP)) {
            if (ui->diagnostic_qr != NULL
                && ui->diagnostic_qr->page_count > 1u)
                intent.action = PSP_UI_ACTION_DIAGNOSTIC_QR_PREVIOUS;
            intent.visual_changed = true;
        } else if (pressed & (PSP_UI_BUTTON_RIGHT | PSP_UI_BUTTON_PAGE_DOWN)) {
            if (ui->diagnostic_qr != NULL
                && ui->diagnostic_qr->page_count > 1u)
                intent.action = PSP_UI_ACTION_DIAGNOSTIC_QR_NEXT;
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_UP) {
            if (ui->diagnostic_qr != NULL
                && ui->diagnostic_qr->part_count > 1u)
                intent.action = PSP_UI_ACTION_DIAGNOSTIC_QR_PART_PREVIOUS;
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_DOWN) {
            if (ui->diagnostic_qr != NULL
                && ui->diagnostic_qr->part_count > 1u)
                intent.action = PSP_UI_ACTION_DIAGNOSTIC_QR_PART_NEXT;
            intent.visual_changed = true;
        } else if (pressed & (PSP_UI_BUTTON_CONFIRM | PSP_UI_BUTTON_RELOAD)) {
            intent.action = PSP_UI_ACTION_BUILD_DIAGNOSTIC_QR;
            intent.visual_changed = true;
        }
        return intent;
    }

    if (ui->screen == PSP_UI_SCREEN_GLYPH_OPTIONS) {
        if (pressed & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_PAGE_UP)) {
            ui->glyph_component_remove_confirmation = false;
            ui->glyph_options_selection =
                (ui->glyph_options_selection + UI_GLYPH_OPTION_ROWS - 1u)
                % UI_GLYPH_OPTION_ROWS;
            intent.visual_changed = true;
        } else if (pressed & (PSP_UI_BUTTON_DOWN
                              | PSP_UI_BUTTON_PAGE_DOWN)) {
            ui->glyph_component_remove_confirmation = false;
            ui->glyph_options_selection =
                (ui->glyph_options_selection + 1u) % UI_GLYPH_OPTION_ROWS;
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_CANCEL) {
            if (ui->glyph_component_remove_confirmation) {
                ui->glyph_component_remove_confirmation = false;
            } else {
                ui_open_parent_overlay(ui, PSP_UI_SCREEN_OPTION_ITEMS);
            }
            intent.visual_changed = true;
        } else if (ui->glyph_options_selection == 6u
                   && (pressed & (PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_RIGHT))) {
            int direction = (pressed & PSP_UI_BUTTON_LEFT) ? -1 : 1;
            ui->ui_language = ((int)ui->ui_language + TILEFINCH_UI_LANGUAGE_COUNT + direction)
                % TILEFINCH_UI_LANGUAGE_COUNT;
            intent.visual_changed = true;
        } else if (ui->glyph_options_selection == 6u
                   && (pressed & PSP_UI_BUTTON_CONFIRM)) {
            intent.setting.id = PSP_UI_SETTING_UI_LANGUAGE;
            intent.setting.value.unsigned_value = ui->ui_language;
            intent.visual_changed = true;
        } else if (ui->glyph_options_selection == 0u
                   && (pressed & (PSP_UI_BUTTON_LEFT
                                  | PSP_UI_BUTTON_RIGHT
                                  | PSP_UI_BUTTON_CONFIRM))) {
            int direction = (pressed & PSP_UI_BUTTON_LEFT) ? -1 : 1;
            int language = (int) ui->glyph_language;
            language = (language + (int) BROWSER_GLYPH_LANGUAGE_COUNT
                        + direction)
                % (int) BROWSER_GLYPH_LANGUAGE_COUNT;
            ui->glyph_language = (unsigned) language;
            intent.setting.id = PSP_UI_SETTING_GLYPH_LANGUAGE;
            intent.setting.value.glyph_language =
                (BrowserGlyphLanguage) language;
            intent.visual_changed = true;
        } else if (ui->glyph_options_selection == 1u
                   && (pressed & (PSP_UI_BUTTON_LEFT
                                  | PSP_UI_BUTTON_RIGHT
                                  | PSP_UI_BUTTON_CONFIRM))) {
            ui->color_emoji = !ui->color_emoji;
            intent.setting.id = PSP_UI_SETTING_COLOR_EMOJI;
            intent.setting.value.boolean = ui->color_emoji;
            intent.visual_changed = true;
        } else if (ui->glyph_options_selection == 4u
                   && (pressed & (PSP_UI_BUTTON_LEFT
                                  | PSP_UI_BUTTON_RIGHT
                                  | PSP_UI_BUTTON_CONFIRM))) {
            ui->glyph_offers_off = !ui->glyph_offers_off;
            intent.setting.id = PSP_UI_SETTING_GLYPH_OFFERS;
            intent.setting.value.boolean = !ui->glyph_offers_off;
            intent.visual_changed = true;
        } else if (ui->glyph_options_selection == 5u
                   && (pressed & PSP_UI_BUTTON_CONFIRM)) {
            intent.setting.id = PSP_UI_SETTING_GLYPH_OFFERS_RESET;
            intent.visual_changed = true;
        } else if ((ui->glyph_options_selection == 2u
                    || ui->glyph_options_selection == 3u)
                   && (pressed & (PSP_UI_BUTTON_CONFIRM
                                  | PSP_UI_BUTTON_RELOAD))) {
            TilefinchGlyphPack pack = TILEFINCH_GLYPH_PACK_COLOR_EMOJI;
            bool available = ui->glyph_options_selection == 3u
                || tilefinch_glyph_pack_for_language(
                       ui->glyph_language, &pack);
            if (available) {
                bool installed =
                    (ui->glyph_installed_mask & (1u << (unsigned) pack)) != 0;
                bool active = ui->glyph_operation_pack == (unsigned) pack
                    && (ui->glyph_component_phase
                            == PSP_UI_GLYPH_COMPONENT_CHECKING
                        || ui->glyph_component_phase
                            == PSP_UI_GLYPH_COMPONENT_DOWNLOADING
                        || ui->glyph_component_phase
                            == PSP_UI_GLYPH_COMPONENT_INSTALLING);
                intent.glyph_component_pack = (uint8_t) pack;
                if (pressed & PSP_UI_BUTTON_RELOAD) {
                    if (installed) {
                        if (ui->glyph_component_remove_confirmation) {
                            intent.glyph_component_remove_requested = true;
                            ui->glyph_component_remove_confirmation = false;
                        } else {
                            ui->glyph_component_remove_confirmation = true;
                        }
                    }
                } else if (active) {
                    intent.glyph_component_cancel_requested = true;
                } else {
                    intent.glyph_component_primary_requested = true;
                }
                intent.visual_changed = true;
            }
        }
        return intent;
    }

    if (ui->screen == PSP_UI_SCREEN_THEME_OPTIONS) {
        const PspUiThemeCatalog *catalog = psp_ui_theme_catalog_bound();
        size_t count = (size_t) BROWSER_CHROME_THEME_CUSTOM
            + psp_ui_theme_catalog_count(catalog);
        if (count == 0u) count = BROWSER_CHROME_THEME_CUSTOM;
        if (pressed & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_PAGE_UP)) {
            ui->data_options_selection = (uint8_t) (
                (ui->data_options_selection + count - 1u) % count);
            intent.visual_changed = true;
        } else if (pressed & (PSP_UI_BUTTON_DOWN
                              | PSP_UI_BUTTON_PAGE_DOWN)) {
            ui->data_options_selection = (uint8_t) (
                (ui->data_options_selection + 1u) % count);
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_CONFIRM) {
            intent.theme_selected = true;
            intent.theme_index = ui->data_options_selection;
            ui_open_parent_overlay(ui, PSP_UI_SCREEN_OPTION_ITEMS);
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_CANCEL) {
            intent.theme_catalog_closed = true;
            ui_open_parent_overlay(ui, PSP_UI_SCREEN_OPTION_ITEMS);
            intent.visual_changed = true;
        }
        return intent;
    }

    if (ui->screen == PSP_UI_SCREEN_VIDEO_LANGUAGE_OPTIONS) {
        if (pressed & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_PAGE_UP)) {
            ui->data_options_selection =
                (uint8_t) ((ui->data_options_selection + 4u) % 5u);
            intent.visual_changed = true;
        } else if (pressed & (PSP_UI_BUTTON_DOWN
                              | PSP_UI_BUTTON_PAGE_DOWN)) {
            ui->data_options_selection =
                (uint8_t) ((ui->data_options_selection + 1u) % 5u);
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_CANCEL) {
            ui_open_parent_overlay(ui, PSP_UI_SCREEN_OPTION_ITEMS);
            intent.visual_changed = true;
        } else if (pressed & (PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_RIGHT
                              | PSP_UI_BUTTON_CONFIRM)) {
            int direction = (pressed & PSP_UI_BUTTON_LEFT) ? -1 : 1;
            if (ui->data_options_selection == 0u) {
                int language = (int) ui->video_language;
                language = (language + (int) BROWSER_VIDEO_LANGUAGE_COUNT
                            + direction)
                    % (int) BROWSER_VIDEO_LANGUAGE_COUNT;
                ui->video_language = (uint16_t) language;
                intent.setting.id = PSP_UI_SETTING_VIDEO_LANGUAGE;
                intent.setting.value.video_language =
                    (BrowserVideoLanguage) language;
            } else if (ui->data_options_selection == 1u) {
                int language = (int) ui->subtitle_language;
                language =
                    (language + (int) BROWSER_SUBTITLE_LANGUAGE_COUNT
                     + direction)
                    % (int) BROWSER_SUBTITLE_LANGUAGE_COUNT;
                ui->subtitle_language = (uint16_t) language;
                intent.setting.id = PSP_UI_SETTING_SUBTITLE_LANGUAGE;
                intent.setting.value.subtitle_language =
                    (BrowserSubtitleLanguage) language;
            } else if (ui->data_options_selection == 2u) {
                int language = (int) ui->alternate_language;
                if (direction > 0)
                    language = language == BROWSER_ALTERNATE_LANGUAGE_NONE
                        ? BROWSER_ALTERNATE_LANGUAGE_ENGLISH
                        : language + 1 >= BROWSER_ALTERNATE_LANGUAGE_COUNT
                            ? BROWSER_ALTERNATE_LANGUAGE_NONE
                            : language + 1;
                else
                    language = language == BROWSER_ALTERNATE_LANGUAGE_NONE
                        ? BROWSER_ALTERNATE_LANGUAGE_RUSSIAN
                        : language == BROWSER_ALTERNATE_LANGUAGE_ENGLISH
                            ? BROWSER_ALTERNATE_LANGUAGE_NONE
                            : language - 1;
                ui->alternate_language = (uint16_t) language;
                intent.setting.id = PSP_UI_SETTING_ALTERNATE_LANGUAGE;
                intent.setting.value.alternate_language =
                    (BrowserAlternateLanguage) language;
            } else if (ui->data_options_selection == 3u) {
                ui->subtitle_size ^= 1u;
                intent.setting.id = PSP_UI_SETTING_SUBTITLE_SIZE;
                intent.setting.value.subtitle_size =
                    (BrowserSubtitleSize) ui->subtitle_size;
            } else {
                ui->subtitle_background ^= 1u;
                intent.setting.id = PSP_UI_SETTING_SUBTITLE_BACKGROUND;
                intent.setting.value.subtitle_background =
                    (BrowserSubtitleBackground) ui->subtitle_background;
            }
            intent.visual_changed = true;
        }
        return intent;
    }

    if (ui->screen == PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS) {
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
        /* A saved selection is already on the card; this only asks whether to
           apply it now. Confirm re-emits the picker's one action, which the
           receiver reads as "restart" because it set this bit; cancel leaves
           the value saved for the next launch and returns to the row. */
        if (ui->experimental_decoder_restart_prompt) {
            if (pressed & PSP_UI_BUTTON_CONFIRM) {
                intent.action = PSP_UI_ACTION_SET_VIDEO_DECODER;
                intent.visual_changed = true;
            } else if (pressed & PSP_UI_BUTTON_CANCEL) {
                ui->experimental_decoder_restart_prompt = 0;
                intent.visual_changed = true;
            }
            return intent;
        }
#endif
        if (pressed & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_PAGE_UP)) {
            ui->experimental_options_selection =
                (ui->experimental_options_selection
                 + UI_EXPERIMENTAL_OPTIONS_ITEM_COUNT - 1u)
                % UI_EXPERIMENTAL_OPTIONS_ITEM_COUNT;
            intent.visual_changed = true;
        } else if (pressed & (PSP_UI_BUTTON_DOWN
                              | PSP_UI_BUTTON_PAGE_DOWN)) {
            ui->experimental_options_selection =
                (ui->experimental_options_selection + 1u)
                % UI_EXPERIMENTAL_OPTIONS_ITEM_COUNT;
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_CANCEL) {
            if (ui->voice_component_remove_confirmation) {
                ui->voice_component_remove_confirmation = false;
                intent.visual_changed = true;
                return intent;
            }
            ui_open_parent_overlay(ui, PSP_UI_SCREEN_OPTIONS);
            ui->options_group_selection = 6u;
            intent.visual_changed = true;
        } else if (pressed & (PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_RIGHT
                              | PSP_UI_BUTTON_CONFIRM)) {
            if (ui->experimental_options_selection == 0) {
                if (ui->voice_component_phase
                        == PSP_UI_VOICE_COMPONENT_READY
                    || ui->voice_component_phase
                        == PSP_UI_VOICE_COMPONENT_LEGACY) {
                    ui->experimental_voice_input =
                        !ui->experimental_voice_input;
                    intent.setting.id = PSP_UI_SETTING_EXPERIMENTAL_VOICE;
                    intent.setting.value.boolean =
                        ui->experimental_voice_input;
                } else {
                    /* Downloading is an explicit action on the size-labelled
                       model row. Selecting Voice input without a model moves
                       there; it never starts network I/O by surprise. */
                    ui->experimental_options_selection = 1;
                }
            } else if (ui->experimental_options_selection == 1) {
                if (ui->voice_component_phase
                        == PSP_UI_VOICE_COMPONENT_READY) {
                    if (ui->voice_component_remove_confirmation) {
                        intent.voice_component_remove_requested = true;
                        ui->voice_component_remove_confirmation = false;
                    } else {
                        ui->voice_component_remove_confirmation = true;
                    }
                } else if (ui->voice_component_phase
                               == PSP_UI_VOICE_COMPONENT_CHECKING
                           || ui->voice_component_phase
                               == PSP_UI_VOICE_COMPONENT_DOWNLOADING
                           || ui->voice_component_phase
                               == PSP_UI_VOICE_COMPONENT_INSTALLING) {
                    intent.voice_component_cancel_requested = true;
                } else {
                    intent.voice_component_primary_requested = true;
                }
            } else if (ui->experimental_options_selection == 2) {
                if ((pressed & PSP_UI_BUTTON_CONFIRM)
                    && ui->experimental_voice_input) {
                    ui->screen = PSP_UI_SCREEN_PAGE;
                    intent.action = PSP_UI_ACTION_OPEN_VOICE_ADDRESS;
                }
            } else if (ui->experimental_options_selection == 3) {
                ui->adaptive_voice_memory =
                    !ui->adaptive_voice_memory;
                intent.setting.id = PSP_UI_SETTING_ADAPTIVE_VOICE_MEMORY;
                intent.setting.value.boolean =
                    ui->adaptive_voice_memory;
            } else if (ui->experimental_options_selection == 4) {
                unsigned channel = ui->update_channel;
                bool backwards = (pressed & PSP_UI_BUTTON_LEFT) != 0;
                do {
                    channel = backwards
                        ? (channel == BROWSER_UPDATE_CHANNEL_STABLE
                               ? BROWSER_UPDATE_CHANNEL_DEVELOPER
                               : channel - 1u)
                        : (channel == BROWSER_UPDATE_CHANNEL_DEVELOPER
                               ? BROWSER_UPDATE_CHANNEL_STABLE
                               : channel + 1u);
                } while (channel == BROWSER_UPDATE_CHANNEL_DEVELOPER
                         && !ui->developer_update_available);
                ui->update_channel = (uint8_t) channel;
                intent.setting.id = PSP_UI_SETTING_UPDATE_CHANNEL;
                intent.setting.value.update_channel =
                    (BrowserUpdateChannel) channel;
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
            } else if (ui->experimental_options_selection
                       == UI_EXPERIMENTAL_ROW_VIDEO_DECODER) {
                /* Left/Right browses the spellings without touching the card.
                   Only Confirm commits, so a walk through the list costs one
                   Memory Stick write rather than one per step. */
                if (pressed & PSP_UI_BUTTON_CONFIRM) {
                    intent.action = PSP_UI_ACTION_SET_VIDEO_DECODER;
                } else {
                    unsigned choice = ui->experimental_decoder_choice;
                    choice = (pressed & PSP_UI_BUTTON_LEFT)
                        ? (choice + PSP_MEDIA_WIDE_PROGRAM_CHOICE_COUNT - 1u)
                        : (choice + 1u);
                    ui->experimental_decoder_choice = (uint8_t)
                        (choice % PSP_MEDIA_WIDE_PROGRAM_CHOICE_COUNT);
                }
#endif
            } else if (ui->experimental_options_selection == 5
                       && (pressed & PSP_UI_BUTTON_CONFIRM)) {
                intent.action = PSP_UI_ACTION_EDIT_DEVELOPER_URL;
            } else if (ui->experimental_options_selection
                       == UI_EXPERIMENTAL_OPTIONS_ITEM_COUNT - 1u) {
                ui->youtube_channel_switching = !ui->youtube_channel_switching;
                intent.setting.id = PSP_UI_SETTING_YOUTUBE_CHANNEL_SWITCHING;
                intent.setting.value.boolean = ui->youtube_channel_switching;
            }
            intent.visual_changed = true;
        }
        return intent;
    }

    if (ui->screen == PSP_UI_SCREEN_DATA_OPTIONS) {
        ui_update_site_data(ui, pressed, &intent);
        return intent;
    }
    if (ui->screen == PSP_UI_SCREEN_STORAGE_SITE) {
        ui_update_storage_site(ui, pressed, &intent);
        return intent;
    }
    if (ui->screen == PSP_UI_SCREEN_YOUTUBE_LOGIN) {
        ui_update_youtube_login(ui, pressed, &intent);
        return intent;
    }
    if (ui->screen == PSP_UI_SCREEN_HEAVY_OFFER) {
        ui_update_heavy_offer(ui, pressed, &intent);
        return intent;
    }
    if (ui->screen == PSP_UI_SCREEN_STORAGE_OFFER) {
        ui_update_storage_offer(ui, pressed, &intent);
        return intent;
    }
    if (ui->screen == PSP_UI_SCREEN_GLYPH_OFFER) {
        ui_update_glyph_confirm(ui, pressed, &intent);
        return intent;
    }

    if (ui->screen == PSP_UI_SCREEN_OPTION_ITEMS) {
        if (pressed & (PSP_UI_BUTTON_PAGE_UP | PSP_UI_BUTTON_PAGE_DOWN)) {
            size_t group = psp_ui_option_group_index(
                psp_ui_option_id(ui->options_selection));
            group = (pressed & PSP_UI_BUTTON_PAGE_UP)
                ? (group + UI_SETTINGS_GROUP_COUNT - 1u)
                    % UI_SETTINGS_GROUP_COUNT
                : (group + 1u) % UI_SETTINGS_GROUP_COUNT;
            ui->options_group_selection = (uint8_t) group;
            if (group == 6u) {
                ui_open_child_overlay(
                    ui, PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS);
                ui->experimental_options_selection = 0u;
                intent.voice_component_probe_requested = true;
            } else {
                ui->options_selection =
                    psp_ui_menu_option_first_in_group(group);
            }
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_UP) {
            ui->options_selection = ui_option_step_in_group(
                ui->options_selection, -1);
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_DOWN) {
            ui->options_selection = ui_option_step_in_group(
                ui->options_selection, 1);
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_CANCEL) {
            if (psp_ui_option_id(ui->options_selection)
                    == UI_OPTION_NETWORK_PROFILE) {
                intent.setting.id = PSP_UI_SETTING_NETWORK_PROFILE;
                /* Discard an uncommitted Left/Right preview. */
                intent.setting.value.unsigned_value = 3u;
            }
            ui_open_parent_overlay(ui, PSP_UI_SCREEN_OPTIONS);
            intent.visual_changed = true;
        } else if (pressed & (PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_RIGHT
                              | PSP_UI_BUTTON_CONFIRM)) {
            int direction = (pressed & PSP_UI_BUTTON_LEFT) ? -1 : 1;
            switch (psp_ui_option_id(ui->options_selection)) {
                case UI_OPTION_BROWSER_UI_SCALE:
                    ui->browser_ui_scale =
                        ui->browser_ui_scale >= 2u ? 1u : 2u;
                    intent.setting.id = PSP_UI_SETTING_BROWSER_UI_SCALE;
                    intent.setting.value.unsigned_value =
                        ui->browser_ui_scale;
                    break;
                case UI_OPTION_PAGE_FONT_PERCENT: {
                    const unsigned *sizes = tilefinch_settings_page_font_sizes();
                    int count = (int) BROWSER_PAGE_FONT_STEP_COUNT;
                    int selected = -1;
                    for (int i = 0; i < count; i++)
                        if (sizes[i] == ui->page_font_percent) selected = i;
                    if (selected < 0) {
                        for (int i = 0; i < count; i++)
                            if (sizes[i] == 100u) selected = i;
                    }
                    selected = (selected + count + direction) % count;
                    ui->page_font_percent = sizes[selected];
                    intent.setting.id = PSP_UI_SETTING_PAGE_FONT_PERCENT;
                    intent.setting.value.unsigned_value =
                        ui->page_font_percent;
                    break;
                }
                case UI_OPTION_PAGE_ZOOM:
                    ui->page_zoom_percent = viewport_page_zoom_step(
                        ui->page_zoom_percent, direction);
                    intent.setting.id = PSP_UI_SETTING_PAGE_ZOOM;
                    intent.setting.value.unsigned_value =
                        ui->page_zoom_percent;
                    break;
                case UI_OPTION_READER_FONT:
                    ui->reader_font_serif = !ui->reader_font_serif;
                    intent.setting.id = PSP_UI_SETTING_READER_FONT;
                    intent.setting.value.reader_font =
                        ui->reader_font_serif
                            ? BROWSER_READER_FONT_SERIF
                            : BROWSER_READER_FONT_SANS;
                    break;
                case UI_OPTION_WEB_FONTS:
                    ui->web_font_mode = (ui->web_font_mode + WEB_FONTS_MODE_COUNT + direction) % WEB_FONTS_MODE_COUNT;
                    intent.setting.id = PSP_UI_SETTING_WEB_FONTS;
                    intent.setting.value.web_font_mode = (WebFontMode) ui->web_font_mode;
                    break;
                case UI_OPTION_REMEMBER_READER_SCALE:
                    ui->remember_reader_site_scale =
                        !ui->remember_reader_site_scale;
                    intent.setting.id =
                        PSP_UI_SETTING_REMEMBER_READER_SITE_SCALE;
                    intent.setting.value.boolean =
                        ui->remember_reader_site_scale;
                    break;
                case UI_OPTION_READER_AUTO_MODE:
                    ui->reader_auto_mode = !ui->reader_auto_mode;
                    intent.setting.id = PSP_UI_SETTING_READER_AUTO_MODE;
                    intent.setting.value.boolean = ui->reader_auto_mode;
                    break;
                case UI_OPTION_HEAVY_PAGES: {
                    int count = (int) BROWSER_HEAVY_PAGES_MODE_COUNT;
                    int selected = (int) ui->heavy_pages_mode % count;
                    selected = (selected + count + direction) % count;
                    ui->heavy_pages_mode = (unsigned) selected;
                    intent.setting.id = PSP_UI_SETTING_HEAVY_PAGES;
                    intent.setting.value.heavy_pages_mode =
                        (BrowserHeavyPagesMode) selected;
                    break;
                }
                case UI_OPTION_LINK_HINT:
                    ui->link_hint = !ui->link_hint;
                    intent.setting.id = PSP_UI_SETTING_LINK_HINT;
                    intent.setting.value.boolean = ui->link_hint;
                    break;
                case UI_OPTION_READING:
                    ui->reading_enabled = !ui->reading_enabled;
                    intent.setting.id = PSP_UI_SETTING_READING;
                    intent.setting.value.boolean = ui->reading_enabled;
                    break;
                case UI_OPTION_IMAGE_MODE:
                    ui->image_mode = !ui->image_mode;
                    intent.setting.id = PSP_UI_SETTING_IMAGE_MODE;
                    intent.setting.value.unsigned_value = ui->image_mode;
                    break;
                case UI_OPTION_FEED_VIEW:
                    ui->feed_mode = (ui->feed_mode + (direction < 0 ? 2u : 1u)) % 3u;
                    intent.setting.id = PSP_UI_SETTING_FEED_VIEW;
                    intent.setting.value.unsigned_value = ui->feed_mode;
                    break;
                case UI_OPTION_BASIC_FALLBACK: {
                    int count = (int) BROWSER_BASIC_FALLBACK_MODE_COUNT;
                    int selected = (int) ui->basic_fallback_mode % count;
                    selected = (selected + count + direction) % count;
                    ui->basic_fallback_mode = (unsigned) selected;
                    intent.setting.id = PSP_UI_SETTING_BASIC_FALLBACK;
                    intent.setting.value.basic_fallback_mode =
                        (BrowserBasicFallbackMode) selected;
                    break;
                }
                case UI_OPTION_CUSTOM_HOMEPAGE:
                    ui->custom_homepage_enabled =
                        !ui->custom_homepage_enabled;
                    intent.setting.id = PSP_UI_SETTING_CUSTOM_HOMEPAGE;
                    intent.setting.value.boolean =
                        ui->custom_homepage_enabled;
                    break;
                case UI_OPTION_HISTORY:
                    ui->history_enabled = !ui->history_enabled;
                    intent.setting.id = PSP_UI_SETTING_HISTORY;
                    intent.setting.value.boolean = ui->history_enabled;
                    break;
                case UI_OPTION_RESTORE_LAST_PAGE:
                    ui->restore_last_page = !ui->restore_last_page;
                    intent.setting.id = PSP_UI_SETTING_RESTORE_LAST_PAGE;
                    intent.setting.value.boolean = ui->restore_last_page;
                    break;
                case UI_OPTION_TAB_HIBERNATION:
                    ui->tab_hibernation_enabled =
                        !ui->tab_hibernation_enabled;
                    intent.setting.id = PSP_UI_SETTING_TAB_HIBERNATION;
                    intent.setting.value.boolean =
                        ui->tab_hibernation_enabled;
                    break;
                case UI_OPTION_EXPERIMENTAL:
                    ui_open_child_overlay(
                        ui, PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS);
                    ui->experimental_options_selection = 0;
                    intent.voice_component_probe_requested = true;
                    break;
                case UI_OPTION_ANALOG_CURSOR:
                    ui->analog_cursor_enabled =
                        !ui->analog_cursor_enabled;
                    ui->cursor_visible = false;
                    intent.setting.id = PSP_UI_SETTING_ANALOG_CURSOR;
                    intent.setting.value.boolean =
                        ui->analog_cursor_enabled;
                    break;
                case UI_OPTION_PAGE_ARROW_KEYS:
                    ui->page_arrow_keys = !ui->page_arrow_keys;
                    intent.setting.id = PSP_UI_SETTING_PAGE_ARROW_KEYS;
                    intent.setting.value.boolean = ui->page_arrow_keys;
                    break;
                case UI_OPTION_JAVASCRIPT:
                    ui->javascript_enabled = !ui->javascript_enabled;
                    intent.setting.id = PSP_UI_SETTING_JAVASCRIPT;
                    intent.setting.value.boolean = ui->javascript_enabled;
                    break;
                case UI_OPTION_SITE_JAVASCRIPT:
                    ui->site_javascript_enabled =
                        !ui->site_javascript_enabled;
                    intent.setting.id = PSP_UI_SETTING_SITE_JAVASCRIPT;
                    intent.setting.value.boolean =
                        ui->site_javascript_enabled;
                    break;
                case UI_OPTION_TEXT_ENTRY:
                    ui->danzeff_text_input = !ui->danzeff_text_input;
                    intent.setting.id = PSP_UI_SETTING_TEXT_ENTRY_MODE;
                    intent.setting.value.text_entry_mode =
                        ui->danzeff_text_input
                            ? BROWSER_TEXT_ENTRY_DANZEFF
                            : BROWSER_TEXT_ENTRY_OSK;
                    break;
                case UI_OPTION_GAMEPAD_FACE_MAPPING:
                    ui->gamepad_circle_primary =
                        !ui->gamepad_circle_primary;
                    intent.setting.id =
                        PSP_UI_SETTING_GAMEPAD_FACE_MAPPING;
                    intent.setting.value.gamepad_face_mapping =
                        ui->gamepad_circle_primary
                            ? TILEFINCH_GAMEPAD_FACE_O_PRIMARY
                            : TILEFINCH_GAMEPAD_FACE_X_PRIMARY;
                    break;
                case UI_OPTION_QUICK_LEFT:
                case UI_OPTION_QUICK_RIGHT: {
                    bool right = psp_ui_option_id(ui->options_selection) == UI_OPTION_QUICK_RIGHT;
                    uint8_t *slot = right ? &ui->quick_right : &ui->quick_left;
                    *slot = (uint8_t)((*slot + QUICK_SEARCH_COUNT + direction) % QUICK_SEARCH_COUNT);
                    intent.setting.id = right ? PSP_UI_SETTING_QUICK_RIGHT : PSP_UI_SETTING_QUICK_LEFT;
                    intent.setting.value.unsigned_value = *slot;
                    break;
                }
                case UI_OPTION_SEARCH_URL:
                    if (pressed & PSP_UI_BUTTON_CONFIRM)
                        intent.action = PSP_UI_ACTION_EDIT_SEARCH_URL;
                    break;
                case UI_OPTION_SEARCH_ENGINE: {
                    int count = BROWSER_SEARCH_CUSTOM + (ui->has_search_url ? 1 : 0);
                    int selected = (int) ui->search_engine;
                    selected = (selected + count + direction) % count;
                    ui->search_engine = (BrowserSearchEngine) selected;
                    intent.setting.id = PSP_UI_SETTING_SEARCH_ENGINE;
                    intent.setting.value.search_engine = ui->search_engine;
                    break;
                }
                case UI_OPTION_COLOR_MODE: {
                    int selected = (int) ui->color_mode;
                    selected = (selected + 3 + direction) % 3;
                    ui->color_mode = (BrowserColorMode) selected;
                    intent.setting.id = PSP_UI_SETTING_COLOR_MODE;
                    intent.setting.value.color_mode = ui->color_mode;
                    break;
                }
                case UI_OPTION_CHROME_THEME: {
                    if (pressed & PSP_UI_BUTTON_CONFIRM) {
                        ui_open_child_overlay(
                            ui, PSP_UI_SCREEN_THEME_OPTIONS);
                        ui->data_options_selection = ui->chrome_theme
                                < BROWSER_CHROME_THEME_CUSTOM
                            ? ui->chrome_theme : BROWSER_CHROME_THEME_CUSTOM;
                        intent.theme_catalog_probe_requested = true;
                    } else {
                        ui->chrome_theme = ui_chrome_theme_step(
                            ui->chrome_theme, direction);
                        intent.setting.id = PSP_UI_SETTING_CHROME_THEME;
                        intent.setting.value.chrome_theme =
                            (BrowserChromeTheme) ui->chrome_theme;
                    }
                    break;
                }
                case UI_OPTION_LANGUAGE_AND_EMOJI:
                    ui_open_child_overlay(
                        ui, PSP_UI_SCREEN_GLYPH_OPTIONS);
                    ui->glyph_options_selection = 0;
                    intent.glyph_component_probe_requested = true;
                    break;
                case UI_OPTION_VIDEO_SCALING:
                    ui->video_scaling_sharp = !ui->video_scaling_sharp;
                    intent.setting.id = PSP_UI_SETTING_VIDEO_SCALING;
                    intent.setting.value.video_scaling =
                        ui->video_scaling_sharp
                            ? BROWSER_VIDEO_SCALING_SHARP
                            : BROWSER_VIDEO_SCALING_SMOOTH;
                    break;
                case UI_OPTION_ROTATE_HINT:
                    ui->rotate_hint_always = !ui->rotate_hint_always;
                    intent.setting.id = PSP_UI_SETTING_ROTATE_HINT_ALWAYS;
                    intent.setting.value.boolean = ui->rotate_hint_always;
                    break;
                case UI_OPTION_YOUTUBE_QUALITY:
                    ui->youtube_240p = !ui->youtube_240p;
                    intent.setting.id = PSP_UI_SETTING_YOUTUBE_QUALITY;
                    intent.setting.value.youtube_quality =
                        ui->youtube_240p
                            ? BROWSER_YOUTUBE_QUALITY_240P
                            : BROWSER_YOUTUBE_QUALITY_360P;
                    break;
                case UI_OPTION_VIDEO_LANGUAGE: {
                    ui_open_child_overlay(
                        ui, PSP_UI_SCREEN_VIDEO_LANGUAGE_OPTIONS);
                    ui->data_options_selection = 0u;
                    break;
                }
                case UI_OPTION_YOUTUBE_AUDIO_ONLY:
                    ui->youtube_audio_only = !ui->youtube_audio_only;
                    intent.setting.id = PSP_UI_SETTING_YOUTUBE_AUDIO_ONLY;
                    intent.setting.value.boolean = ui->youtube_audio_only;
                    break;
                case UI_OPTION_YOUTUBE_RESULTS:
                    ui->youtube_compact_results =
                        !ui->youtube_compact_results;
                    intent.setting.id =
                        PSP_UI_SETTING_YOUTUBE_COMPACT_RESULTS;
                    intent.setting.value.boolean =
                        ui->youtube_compact_results;
                    break;
                case UI_OPTION_YOUTUBE_CHANNEL_BANNERS:
                    ui->youtube_channel_banners =
                        !ui->youtube_channel_banners;
                    intent.setting.id =
                        PSP_UI_SETTING_YOUTUBE_CHANNEL_BANNERS;
                    intent.setting.value.boolean =
                        ui->youtube_channel_banners;
                    break;
                case UI_OPTION_YOUTUBE_LANGUAGE:
                    ui->youtube_system_language = !ui->youtube_system_language;
                    intent.setting.id = PSP_UI_SETTING_YOUTUBE_SYSTEM_LANGUAGE;
                    intent.setting.value.boolean = ui->youtube_system_language;
                    break;
                case UI_OPTION_YOUTUBE_TOPICS:
                    ui->youtube_topics = !ui->youtube_topics;
                    intent.setting.id = PSP_UI_SETTING_YOUTUBE_TOPICS;
                    intent.setting.value.boolean = ui->youtube_topics;
                    break;
                case UI_OPTION_YOUTUBE_LOGIN:
                    ui->youtube_login_policy = (uint8_t)
                        ((ui->youtube_login_policy + ((pressed & PSP_UI_BUTTON_LEFT) ? 2u : 1u)) % 3u);
                    intent.setting.id = PSP_UI_SETTING_YOUTUBE_LOGIN;
                    intent.setting.value.unsigned_value = ui->youtube_login_policy;
                    break;
                case UI_OPTION_WIFI_DIAGNOSTICS:
                    ui->wifi_diagnostics = !ui->wifi_diagnostics;
                    intent.setting.id = PSP_UI_SETTING_WIFI_DIAGNOSTICS;
                    intent.setting.value.boolean = ui->wifi_diagnostics;
                    break;
                case UI_OPTION_YOUTUBE_SIGNIN_DIAGNOSTICS:
                    ui->youtube_signin_diagnostics = !ui->youtube_signin_diagnostics;
                    intent.setting.id = PSP_UI_SETTING_YOUTUBE_SIGNIN_DIAGNOSTICS;
                    intent.setting.value.boolean = ui->youtube_signin_diagnostics;
                    break;
                case UI_OPTION_VIDEO_STARTUP_BUFFERING:
                    ui->video_startup_buffering =
                        !ui->video_startup_buffering;
                    intent.setting.id =
                        PSP_UI_SETTING_VIDEO_STARTUP_BUFFERING;
                    intent.setting.value.boolean =
                        ui->video_startup_buffering;
                    break;
                case UI_OPTION_SAVE_PLAYBACK_POSITIONS:
                    ui->save_playback_positions = !ui->save_playback_positions;
                    intent.setting.id = PSP_UI_SETTING_SAVE_PLAYBACK_POSITIONS;
                    intent.setting.value.boolean = ui->save_playback_positions;
                    break;
                case UI_OPTION_CLEAR_PLAYBACK_POSITIONS:
                    if (pressed & PSP_UI_BUTTON_CONFIRM)
                        intent.setting.id = PSP_UI_SETTING_CLEAR_PLAYBACK_POSITIONS;
                    break;
                case UI_OPTION_RESUME_DOWNLOADS:
                    ui->resume_offline_downloads =
                        !ui->resume_offline_downloads;
                    intent.setting.id =
                        PSP_UI_SETTING_RESUME_OFFLINE_DOWNLOADS;
                    intent.setting.value.boolean =
                        ui->resume_offline_downloads;
                    break;
                case UI_OPTION_CONTENT_BLOCKER: {
                    int selected = (int) ui->content_blocker_mode;
                    selected = (selected + 3 + direction) % 3;
                    ui->content_blocker_mode = (uint8_t) selected;
                    if (ui->content_blocker_mode == CONTENT_BLOCKER_OFF)
                        ui->content_blocker_site_allowed = false;
                    intent.setting.id = PSP_UI_SETTING_CONTENT_BLOCKER_MODE;
                    intent.setting.value.content_blocker_mode =
                        (ContentBlockerMode) ui->content_blocker_mode;
                    break;
                }
                case UI_OPTION_PAYWALL_SCRIPTS:
                    ui->content_blocker_paywall_scripts =
                        !ui->content_blocker_paywall_scripts;
                    intent.setting.id =
                        PSP_UI_SETTING_CONTENT_BLOCKER_PAYWALL_SCRIPTS;
                    intent.setting.value.boolean =
                        ui->content_blocker_paywall_scripts;
                    break;
                case UI_OPTION_SCREEN_TIMEOUT:
                    ui->screen_timeout_mode =
                        (ui->screen_timeout_mode + BROWSER_SCREEN_TIMEOUT_MODE_COUNT
                         + direction) % BROWSER_SCREEN_TIMEOUT_MODE_COUNT;
                    intent.setting.id = PSP_UI_SETTING_SCREEN_TIMEOUT;
                    intent.setting.value.unsigned_value = ui->screen_timeout_mode;
                    break;
                case UI_OPTION_COSMETIC_HIDING:
                    ui->content_blocker_cosmetic_hiding =
                        !ui->content_blocker_cosmetic_hiding;
                    intent.setting.id =
                        PSP_UI_SETTING_CONTENT_BLOCKER_COSMETIC_HIDING;
                    intent.setting.value.boolean =
                        ui->content_blocker_cosmetic_hiding;
                    break;
                case UI_OPTION_COOKIE_BANNERS:
                    if (psp_ui_content_blocker_site_available(ui)) {
                        ui->cookie_banner_hidden =
                            !ui->cookie_banner_hidden;
                        intent.setting.id =
                            PSP_UI_SETTING_COOKIE_BANNER_HIDDEN;
                        intent.setting.value.boolean =
                            ui->cookie_banner_hidden;
                    }
                    break;
                case UI_OPTION_ALLOW_SITE:
                    if (ui->content_blocker_mode != CONTENT_BLOCKER_OFF
                        && psp_ui_content_blocker_site_available(ui)) {
                        ui->content_blocker_site_allowed =
                            !ui->content_blocker_site_allowed;
                        intent.setting.id =
                            PSP_UI_SETTING_CONTENT_BLOCKER_SITE_ALLOWED;
                        intent.setting.value.boolean =
                            ui->content_blocker_site_allowed;
                    }
                    break;
                case UI_OPTION_LOAD_ALLOWLIST:
                    if (pressed & PSP_UI_BUTTON_CONFIRM)
                        intent.load_content_blocker_allowlist_requested = true;
                    break;
                case UI_OPTION_SITE_DATA_ALLOWED:
                    ui->site_data_allowed = !ui->site_data_allowed;
                    intent.setting.id = PSP_UI_SETTING_SITE_DATA_ALLOWED;
                    intent.setting.value.boolean = ui->site_data_allowed;
                    break;
                case UI_OPTION_TLS_SESSION_PERSISTENCE:
                    ui->tls_session_persistence =
                        !ui->tls_session_persistence;
                    intent.setting.id =
                        PSP_UI_SETTING_TLS_SESSION_PERSISTENCE;
                    intent.setting.value.boolean =
                        ui->tls_session_persistence;
                    break;
                case UI_OPTION_CUSTOM_CA_BUNDLE:
                    ui->custom_ca_bundle = !ui->custom_ca_bundle;
                    intent.setting.id = PSP_UI_SETTING_CUSTOM_CA_BUNDLE;
                    intent.setting.value.boolean = ui->custom_ca_bundle != 0u;
                    break;
                case UI_OPTION_MIXED_CONTENT_SITE:
                    ui->mixed_content_site_allowed =
                        !ui->mixed_content_site_allowed;
                    intent.setting.id = PSP_UI_SETTING_MIXED_CONTENT_SITE;
                    intent.setting.value.boolean =
                        ui->mixed_content_site_allowed;
                    break;
                case UI_OPTION_THIRD_PARTY_COOKIES_SITE:
                    ui->third_party_cookie_site_allowed =
                        !ui->third_party_cookie_site_allowed;
                    intent.setting.id =
                        PSP_UI_SETTING_THIRD_PARTY_COOKIES_SITE;
                    intent.setting.value.boolean =
                        ui->third_party_cookie_site_allowed;
                    break;
                case UI_OPTION_NETWORK_PROFILE:
                    intent.setting.id = PSP_UI_SETTING_NETWORK_PROFILE;
                    /* Left/Right preview; X commits exactly one boot-config
                       write. Circle emits operation 3 above and restores the
                       saved value. */
                    intent.setting.value.unsigned_value =
                        (pressed & PSP_UI_BUTTON_CONFIRM)
                            ? 2u : (direction < 0 ? 0u : 1u);
                    break;
                case UI_OPTION_DIAGNOSTIC_QR:
                    if (pressed & PSP_UI_BUTTON_CONFIRM) {
                        ui->status[0] = '\0';
                        ui->toast_frames = 0u;
                        ui_open_child_overlay(
                            ui, PSP_UI_SCREEN_DIAGNOSTIC_QR);
                    }
                    break;
                case UI_OPTION_SAVE_DIAGNOSTIC_REPORTS:
                    ui->save_diagnostic_reports =
                        !ui->save_diagnostic_reports;
                    intent.setting.id =
                        PSP_UI_SETTING_SAVE_DIAGNOSTIC_REPORTS;
                    intent.setting.value.boolean =
                        ui->save_diagnostic_reports;
                    break;
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
                case UI_OPTION_POWER_TEST:
                    if (pressed & PSP_UI_BUTTON_CONFIRM) {
                        ui->screen = PSP_UI_SCREEN_PAGE;
                        intent.action = PSP_UI_ACTION_POWER_TEST;
                    }
                    break;
                case UI_OPTION_MEDIA_TEST:
                    if (pressed & PSP_UI_BUTTON_CONFIRM) {
                        ui->screen = PSP_UI_SCREEN_PAGE;
                        intent.action = PSP_UI_ACTION_MEDIA_TEST;
                    }
                    break;
#endif
                case UI_OPTION_UPDATE_CHECK:
                    ui->update_check_enabled = !ui->update_check_enabled;
                    intent.setting.id = PSP_UI_SETTING_UPDATE_CHECK;
                    intent.setting.value.boolean =
                        ui->update_check_enabled;
                    break;
                case UI_OPTION_UPDATE:
                    ui_open_child_overlay(ui, PSP_UI_SCREEN_UPDATE);
                    break;
                case UI_OPTION_SITE_DATA:
                    ui_open_child_overlay(ui, PSP_UI_SCREEN_DATA_OPTIONS);
                    ui->site_storage_from_site_info = 0u;
                    ui->data_options_selection = 0;
                    ui->data_clear_confirmation = 0;
                    ui->site_storage = NULL;
                    intent.action = PSP_UI_ACTION_SHOW_SITE_STORAGE;
                    break;
            }
            intent.visual_changed = true;
        }
        return intent;
    }

    if (ui->screen == PSP_UI_SCREEN_FIND) {
        const uint32_t find_direction_mask =
            PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN
            | PSP_UI_BUTTON_PAGE_UP | PSP_UI_BUTTON_PAGE_DOWN;
        pressed = repeat_directions(
            ui, pressed, input->held, find_direction_mask, elapsed_ms);
        int analog_delta = analog_scroll_delta(ui, input);
        if (analog_delta != 0) {
            intent.scroll_delta = analog_delta;
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_PAGE_UP) {
            intent.action = PSP_UI_ACTION_PAGE_UP;
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_PAGE_DOWN) {
            intent.action = PSP_UI_ACTION_PAGE_DOWN;
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_UP) {
            intent.action = PSP_UI_ACTION_FIND_PREVIOUS;
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_DOWN) {
            intent.action = PSP_UI_ACTION_FIND_NEXT;
            intent.visual_changed = true;
        } else if (pressed
                   & (PSP_UI_BUTTON_CONFIRM | PSP_UI_BUTTON_ADDRESS)) {
            psp_ui_clear_find(ui);
            intent.action = PSP_UI_ACTION_FIND_EDIT;
            intent.visual_changed = true;
        } else if (pressed & PSP_UI_BUTTON_CANCEL) {
            psp_ui_clear_find(ui);
            intent.action = PSP_UI_ACTION_FIND_CLOSE;
            intent.visual_changed = true;
        }
        return intent;
    }

    /* A native surface has no page chrome to retract, so Triangle is inert
       there rather than silently dropping the surface. */
    if ((pressed & PSP_UI_BUTTON_TOOLBAR)
        && !psp_ui_screen_is_native_surface(ui->screen)) {
        ui->cursor_visible = false;
        ui->chrome_visible = !ui->chrome_visible;
        ui->focus_hint_visible = false;
        ui->screen = PSP_UI_SCREEN_PAGE;
        intent.visual_changed = true;
        return intent;
    }
    if (pressed & PSP_UI_BUTTON_ADDRESS) {
        bool submit_focused = ui->screen == PSP_UI_SCREEN_PAGE
            && ui->focus_editable;
        ui->cursor_visible = false;
        ui_close_overlay(ui);
        ui->chrome_visible = true;
        intent.action = submit_focused
            ? PSP_UI_ACTION_SUBMIT_FOCUSED_TEXT
            : PSP_UI_ACTION_OPEN_ADDRESS;
        intent.visual_changed = true;
        return intent;
    }

    const uint32_t direction_mask =
        PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN
        | PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_RIGHT;
    uint32_t unrepeated_pressed = pressed;
    pressed = repeat_directions(
        ui, pressed, input->held, direction_mask, elapsed_ms);
    if (pressed != unrepeated_pressed) {
        directional = pressed & direction_mask;
        if (ui->cursor_visible) intent.visual_changed = true;
        ui->cursor_visible = false;
    }

    bool cursor_moved = false;
    if (ui->analog_cursor_enabled && directional == 0) {
        int dx = analog_cursor_delta(input->analog_x, elapsed_ms);
        int dy = analog_cursor_delta(input->analog_y, elapsed_ms);
        if (dx != 0 || dy != 0) {
            int old_x = ui->cursor_x_milli / 1000;
            int old_y = ui->cursor_y_milli / 1000;
            ui->cursor_x_milli += dx;
            ui->cursor_y_milli += dy;
            if (ui->cursor_x_milli < 0) ui->cursor_x_milli = 0;
            int max_x = portrait ? UI_CURSOR_MAX_Y : UI_CURSOR_MAX_X;
            int max_y = portrait ? UI_CURSOR_MAX_X : UI_CURSOR_MAX_Y;
            if (ui->cursor_x_milli > max_x)
                ui->cursor_x_milli = max_x;
            if (ui->cursor_y_milli < 0) ui->cursor_y_milli = 0;
            if (ui->cursor_y_milli > max_y)
                ui->cursor_y_milli = max_y;
            int x = ui->cursor_x_milli / 1000;
            int y = ui->cursor_y_milli / 1000;
            cursor_moved = x != old_x || y != old_y;
            ui->cursor_visible = true;
            /* Movement feedback is immediate. Fade-out remains useful, but
               fading in made the first acknowledged sample nearly invisible
               on the physical LCD. */
            ui->cursor_fade = PSP_THEME_MOTION_FOCUS_FRAMES;
            ui->cursor_idle_ms = 0;
            intent.visual_changed = true;
            if (cursor_moved && intent.pointer_phase == PSP_UI_POINTER_NONE) {
                intent.pointer_phase = PSP_UI_POINTER_MOVE;
                intent.pointer_x = x;
                intent.pointer_y = y;
            }
            bool edge_scroll =
                (dy < 0 && ui->cursor_y_milli == 0)
                || (dy > 0 && ui->cursor_y_milli == max_y);
            if (edge_scroll) {
                intent.scroll_delta = analog_scroll_delta(ui, input);
            } else {
                ui->analog_hold_ms = 0;
                ui->analog_scroll_remainder = 0;
                ui->analog_scroll_direction = 0;
            }
        } else if (!ui->cursor_pointer_down && ui->cursor_visible) {
            unsigned remaining = ui->cursor_idle_ms < UI_CURSOR_HIDE_MS
                ? UI_CURSOR_HIDE_MS - ui->cursor_idle_ms : 0;
            ui->cursor_idle_ms = (uint16_t) (
                ui->cursor_idle_ms
                + (elapsed_ms < remaining ? elapsed_ms : remaining));
            if (ui->cursor_idle_ms >= UI_CURSOR_HIDE_MS) {
                ui->cursor_visible = false;
                intent.visual_changed = true;
            }
        }
    }

    /*
     * Native surfaces share everything above this point -- cursor movement,
     * direction repeat, chrome activity -- and nothing below it: page
     * scrolling, pointer events, and history verbs belong to a document.
     */
    if (psp_ui_screen_is_native_surface(ui->screen)) {
        intent.scroll_delta = 0;
        bool cursor_activate = ui->analog_cursor_enabled
            && ui->cursor_visible
            && intent.pointer_phase != PSP_UI_POINTER_CANCEL
            && (pressed & PSP_UI_BUTTON_CONFIRM) != 0;
        if (cursor_handoff || cursor_activate) {
            int at_x = cursor_activate
                ? ui->cursor_x_milli / 1000 : handoff_x;
            int at_y = cursor_activate
                ? ui->cursor_y_milli / 1000 : handoff_y;
            if (ui->screen == PSP_UI_SCREEN_HOME) {
                size_t nearest = ui_home_nearest_row(ui, at_x, at_y);
                if (nearest != ui->home_selection) {
                    ui->home_selection = (uint8_t) nearest;
                    ui->focus_settle_frames = PSP_THEME_MOTION_FOCUS_FRAMES;
                }
            } else {
                size_t nearest = ui_collections_nearest_row(ui, at_y);
                if (nearest != ui->collections_selection) {
                    ui->collections_selection = (uint8_t) nearest;
                    ui->collections_delete_confirmation = 0;
                    ui->focus_settle_frames = PSP_THEME_MOTION_FOCUS_FRAMES;
                }
            }
            intent.visual_changed = true;
            if (!cursor_activate) return intent;
            /* X with the cursor visible activates what is under it. */
            pressed = PSP_UI_BUTTON_CONFIRM;
        }
        ui_update_native_surface(ui, pressed, &intent);
        return intent;
    }

    bool pointer_confirm = ui->analog_cursor_enabled
        && ui->cursor_visible
        && intent.pointer_phase != PSP_UI_POINTER_CANCEL
        && (pressed & PSP_UI_BUTTON_CONFIRM) != 0;
    if (pointer_confirm) {
        ui->cursor_pointer_down = true;
        intent.pointer_phase = PSP_UI_POINTER_DOWN;
        intent.pointer_x = ui->cursor_x_milli / 1000;
        intent.pointer_y = ui->cursor_y_milli / 1000;
    }

    if (pressed & PSP_UI_BUTTON_CANCEL) {
        intent.action = PSP_UI_ACTION_BACK;
    } else if (pressed & PSP_UI_BUTTON_RELOAD) {
        intent.action = PSP_UI_ACTION_RELOAD;
    } else if ((pressed & PSP_UI_BUTTON_CONFIRM) && !pointer_confirm) {
        intent.action = PSP_UI_ACTION_ACTIVATE;
    } else if (cursor_handoff) {
        intent.action = PSP_UI_ACTION_FOCUS_AT;
        intent.pointer_x = handoff_x;
        intent.pointer_y = handoff_y;
    } else if (portrait && (pressed & direction_mask) && !ui->page_gamepad_capture) {
        if (pressed & (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN)) {
            intent.scroll_delta = (pressed & PSP_UI_BUTTON_DOWN) ? 40 : -40;
            ui->portrait_scrolling = true;
            intent.scroll_settle = false;
        } else intent.action = (pressed & PSP_UI_BUTTON_LEFT)
            ? PSP_UI_ACTION_FOCUS_PREVIOUS : PSP_UI_ACTION_FOCUS_NEXT;
    } else if (pressed & PSP_UI_BUTTON_UP) {
        intent.action = PSP_UI_ACTION_FOCUS_UP;
    } else if (pressed & PSP_UI_BUTTON_DOWN) {
        intent.action = PSP_UI_ACTION_FOCUS_DOWN;
    } else if (pressed & PSP_UI_BUTTON_LEFT) {
        intent.action = PSP_UI_ACTION_FOCUS_LEFT;
    } else if (pressed & PSP_UI_BUTTON_RIGHT) {
        intent.action = PSP_UI_ACTION_FOCUS_RIGHT;
    } else if (pressed & PSP_UI_BUTTON_PAGE_UP) {
        intent.action = PSP_UI_ACTION_PAGE_UP;
    } else if (pressed & PSP_UI_BUTTON_PAGE_DOWN) {
        intent.action = PSP_UI_ACTION_PAGE_DOWN;
    }

    if (!ui->analog_cursor_enabled) {
        bool was_scrolling = ui->analog_scroll_direction != 0;
        int analog = analog_scroll_delta(ui, input);
        if (analog != 0) intent.scroll_delta = analog;
        if (ui->analog_scroll_direction || ui->portrait_scrolling) intent.scroll_settle = false;
        else if (was_scrolling) intent.scroll_settle = true;
    }
    if (intent.action != PSP_UI_ACTION_NONE || intent.scroll_delta != 0
        || intent.pointer_phase != PSP_UI_POINTER_NONE) {
        intent.visual_changed = true;
    }
    return intent;
}

bool psp_ui_motion_pending(const PspUiState *ui)
{
    return ui != NULL
        && (ui->overlay_animation_frames != 0
            || ui->toast_entry_frames != 0
            || ui->focus_settle_frames != 0);
}

bool psp_ui_intent_has_predispatch_visual(const PspUiIntent *intent)
{
    if (intent == NULL || !intent->visual_changed) return false;
    switch (intent->action) {
        case PSP_UI_ACTION_FOCUS_PREVIOUS:
        case PSP_UI_ACTION_FOCUS_NEXT:
        case PSP_UI_ACTION_FOCUS_UP:
        case PSP_UI_ACTION_FOCUS_DOWN:
        case PSP_UI_ACTION_FOCUS_LEFT:
        case PSP_UI_ACTION_FOCUS_RIGHT:
        case PSP_UI_ACTION_FOCUS_AT:
        case PSP_UI_ACTION_PAGE_UP:
        case PSP_UI_ACTION_PAGE_DOWN:
        case PSP_UI_ACTION_SCROLL_TOP:
        case PSP_UI_ACTION_SCROLL_BOTTOM:
        case PSP_UI_ACTION_FIND_PREVIOUS:
        case PSP_UI_ACTION_FIND_NEXT:
        case PSP_UI_ACTION_FIND_CLOSE:
            return false;
        case PSP_UI_ACTION_NONE:
        case PSP_UI_ACTION_ACTIVATE:
        case PSP_UI_ACTION_SUBMIT_FOCUSED_TEXT:
        case PSP_UI_ACTION_BACK:
        case PSP_UI_ACTION_FORWARD:
        case PSP_UI_ACTION_RELOAD:
        case PSP_UI_ACTION_TOGGLE_READER:
        case PSP_UI_ACTION_TOGGLE_BASIC:
        case PSP_UI_ACTION_SELECT_TEXT:
        case PSP_UI_ACTION_LOAD_IMAGES:
        case PSP_UI_ACTION_PICK_HISTORY:
        case PSP_UI_ACTION_RESUME_READING:
        case PSP_UI_ACTION_JUMP_HEADING:
        case PSP_UI_ACTION_OPEN_FEED:
        case PSP_UI_ACTION_TOGGLE_READER_SITE:
        case PSP_UI_ACTION_OPEN_ADDRESS:
        case PSP_UI_ACTION_OPEN_VOICE_ADDRESS:
        case PSP_UI_ACTION_OPEN_FIND:
        case PSP_UI_ACTION_FIND_EDIT:
        case PSP_UI_ACTION_VOICE_FOCUSED_TEXT:
        case PSP_UI_ACTION_HOME:
        case PSP_UI_ACTION_SAVE_FOR_LATER:
        case PSP_UI_ACTION_SHOW_OFFLINE:
        case PSP_UI_ACTION_SHOW_DOWNLOADS:
        case PSP_UI_ACTION_SHOW_SCREENSHOTS:
        case PSP_UI_ACTION_TOGGLE_BOOKMARK:
        case PSP_UI_ACTION_SWITCH_TAB:
        case PSP_UI_ACTION_NEW_TAB:
        case PSP_UI_ACTION_CLOSE_TAB:
        case PSP_UI_ACTION_SHOW_BOOKMARKS:
        case PSP_UI_ACTION_SHOW_HOMEPAGE:
        case PSP_UI_ACTION_SHOW_HISTORY:
        case PSP_UI_ACTION_EDIT_SEARCH_URL:
        case PSP_UI_ACTION_EDIT_DEVELOPER_URL:
        case PSP_UI_ACTION_SET_VIDEO_DECODER:
        case PSP_UI_ACTION_EXIT:
        default:
            return true;
    }
}

bool psp_ui_intent_predispatch_is_complete(const PspUiIntent *intent)
{
    return psp_ui_intent_has_predispatch_visual(intent)
        && intent->action == PSP_UI_ACTION_NONE
        && intent->scroll_delta == 0
        && intent->pointer_phase == PSP_UI_POINTER_NONE
        && intent->setting.id == PSP_UI_SETTING_NONE
        && !intent->clear_cache_requested
        && !intent->clear_cookies_requested
        && !intent->clear_local_storage_requested
        && !intent->clear_session_storage_requested
        && !intent->clear_compiled_scripts_requested
        && !intent->update_primary_requested
        && !intent->update_cancel_requested
        && !intent->update_discard_requested;
}

size_t psp_ui_state_bytes(void)
{
    return sizeof(PspUiState);
}

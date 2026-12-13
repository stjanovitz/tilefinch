#include "tilefinch/psp_ui.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/omnibox.h"
#include "tilefinch/psp_image_view.h"
#include "tilefinch/psp_bookmarks.h"
#include "tilefinch/internal_url.h"
#include "tilefinch/text_bidi.h"
#include "tilefinch/utf8_encode.h"
#include "tilefinch/psp_ui_theme.h"
#include "tilefinch/public_suffix.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#if defined(__PSP__)
#include <pspkernel.h>
#endif

#include "tilefinch/danzeff_input.h"
#include "tilefinch/bot_wall.h"
#include "tilefinch/build_version.h"
#include "tilefinch/glyph_component_store.h"
#include "tilefinch/media_capture.h"
#include "tilefinch/ui_language.h"
#include "tilefinch/offline_library.h"
#include "tilefinch/update_history.h"
#include "tilefinch/viewport.h"
#include "psp_boot_mark.h"
#include "psp_ui_menu.h"
#include "psp_ui_theme.h"
#include "tilefinch_compiler.h"
#include "tilefinch_test_faults.h"
/* The decoder-program picker offers exactly the spellings the boot config
   gate accepts, from the one table that defines them, so no selection can
   ever produce the halt a hand-edited typo still gets. */
#include "media_backend_psp_policy.h"

_Static_assert(TILEFINCH_GLYPH_PACK_COUNT
                   <= PSP_UI_GLYPH_INSTALLED_MASK_BITS,
               "installed glyph packs exceed PspUiState mask width");
_Static_assert(BROWSER_CHROME_THEME_COUNT <= 8,
               "chrome themes exceed PspUiState representation");
_Static_assert(TILEFINCH_UI_LANGUAGE_COUNT <= 16,
               "interface languages exceed PspUiState representation");

/* The private token sheet supplies geometry and the built-in palette source.
   Painters use the selected runtime palette for colors. Presentation is
   serialized on PSP, so selection and painting cannot race. */
#undef PSP_THEME_GROUND
#undef PSP_THEME_GROUND_READER
#undef PSP_THEME_CHROME_BAR
#undef PSP_THEME_HINT_BAR
#undef PSP_THEME_PANEL
#undef PSP_THEME_SURFACE
#undef PSP_THEME_SURFACE_FOCUS
#undef PSP_THEME_LINE
#undef PSP_THEME_TEXT
#undef PSP_THEME_TEXT_BODY
#undef PSP_THEME_TEXT_MUTED
#undef PSP_THEME_TEXT_FAINT
/* The built-in accents are palette sources only (psp_ui_theme.c). Left
   defined, an Ember token here would paint the old orange whatever theme
   is selected; undefined, any use fails to compile. */
#undef PSP_THEME_ACCENT_MIDNIGHT
#undef PSP_THEME_ACCENT_MIDNIGHT_HI
#undef PSP_THEME_ACCENT_EMBER
#undef PSP_THEME_ACCENT_EMBER_HI
#undef PSP_THEME_ACCENT_COBALT
#undef PSP_THEME_ACCENT_COBALT_HI
#undef PSP_THEME_ACCENT_SLATE
#undef PSP_THEME_ACCENT_SLATE_HI
#undef PSP_THEME_ON_ACCENT
#undef PSP_THEME_OK
#undef PSP_THEME_WARN
#undef PSP_THEME_DANGER
#define PSP_THEME_GROUND (psp_ui_theme_active_palette->ground)
#define PSP_THEME_GROUND_READER (psp_ui_theme_active_palette->ground_reader)
#define PSP_THEME_CHROME_BAR (psp_ui_theme_active_palette->chrome_bar)
#define PSP_THEME_HINT_BAR (psp_ui_theme_active_palette->hint_bar)
#define PSP_THEME_PANEL (psp_ui_theme_active_palette->panel)
#define PSP_THEME_SURFACE (psp_ui_theme_active_palette->surface)
#define PSP_THEME_SURFACE_FOCUS (psp_ui_theme_active_palette->surface_focus)
#define PSP_THEME_LINE (psp_ui_theme_active_palette->line)
#define PSP_THEME_TEXT (psp_ui_theme_active_palette->text)
#define PSP_THEME_TEXT_BODY (psp_ui_theme_active_palette->text_body)
#define PSP_THEME_TEXT_MUTED (psp_ui_theme_active_palette->text_muted)
#define PSP_THEME_TEXT_FAINT (psp_ui_theme_active_palette->text_faint)
#define PSP_THEME_ACCENT (psp_ui_theme_active_palette->accent)
#define PSP_THEME_ACCENT_HI (psp_ui_theme_active_palette->accent_high)
#define PSP_THEME_ON_ACCENT (psp_ui_theme_active_palette->on_accent)
#define PSP_THEME_OK (psp_ui_theme_active_palette->ok)
#define PSP_THEME_WARN (psp_ui_theme_active_palette->warn)
/* Destructive actions only (Clear, Delete, Remove, Reset); warnings and
   failures keep PSP_THEME_WARN. */
#define PSP_THEME_DANGER (psp_ui_theme_active_palette->danger)
#define UI_COLLECTIONS_ACTIVATION_FEEDBACK UINT8_C(0x80)

#define UI_TOP_HEIGHT 39
#define UI_BOTTOM_HEIGHT 21
#define UI_BROWSER_CHROME_CACHE_WIDTH 480
#define UI_BROWSER_CHROME_CACHE_BOTTOM_HEIGHT 29
#define UI_AUTOHIDE_FRAMES 240u
#define UI_TOAST_DEFAULT_FRAMES 180u
#define UI_TOAST_TIMED 0x8000u
/* Language & emoji: language, emoji, the two pack rows, offers, reset. */
#define UI_GLYPH_OPTION_ROWS 7u
#define UI_GLYPH_OPTION_INTERFACE_LANGUAGE 6u
#define UI_MEDIA_CONTROLS_MS 3000u
/* A video still opening after this long says so beside its Cancel. */
#define UI_MEDIA_SLOW_LOAD_MS 10000u
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
#define UI_OPTIONS_ITEM_COUNT 65u
#else
#define UI_OPTIONS_ITEM_COUNT 63u
#endif
#define UI_SITE_DATA_VISIBLE_LINES 8u
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
/* The decoder-program picker rides with the other validation-only diagnostic
   rows (Power test, Video test): a shipping build has no A/B to run and must
   not offer a knob whose non-default settings hardware has already rejected. */
#define UI_EXPERIMENTAL_OPTIONS_ITEM_COUNT 8u
#define UI_EXPERIMENTAL_ROW_VIDEO_DECODER 6u
#else
#define UI_EXPERIMENTAL_OPTIONS_ITEM_COUNT 7u
#endif
#define UI_OPTIONS_VISIBLE_ROWS 7u
#define UI_ROUTED_LIST_VISIBLE_ROWS 7u
#define UI_ANALOG_DEAD_ZONE 24
#define UI_ANALOG_MAX_ELAPSED_MS 64u
#define UI_ANALOG_MAX_HOLD_MS 1500u
#define UI_CURSOR_HIDE_MS 2000u
#define UI_FOCUS_REPEAT_DELAY_MS 360u
#define UI_FOCUS_REPEAT_INTERVAL_MS 120u
#define UI_CURSOR_MAX_X 479000
#define UI_CURSOR_MAX_Y 271000
#define UI_TEXT_SUGGESTION_LABEL_CAPACITY 64
/*
 * HOME geometry. Fixed at build time so hit-testing, focus traversal, and
 * drawing all read the same numbers and no frame has to measure anything.
 * Three columns of tiles in two rows, then the CONTINUE list.
 *
 * The margin is PSP_THEME_SPACE_XL and the numbers below are derived from
 * it so the two rails agree: 3 * 144 + 2 * 8 gutter = 448 = 480 - 2 * 16,
 * exactly the CONTINUE row width, so the grid and the list share both
 * edges. Bars stay full-bleed at inset PSP_THEME_SPACE_L -- that chrome
 * -vs-surface distinction is deliberate.
 */
#define UI_HOME_MARGIN 16
#define UI_HOME_TILE_COLUMNS 3
#define UI_HOME_TILE_WIDTH 144
#define UI_HOME_TILE_HEIGHT 56
#define UI_HOME_TILE_STRIDE_X 152
#define UI_HOME_TILE_STRIDE_Y 64
#define UI_HOME_TILE_TOP 26
#define UI_HOME_CONTINUE_LABEL_Y 152
#define UI_HOME_CONTINUE_TOP 166
#define UI_HOME_CONTINUE_HEIGHT 19
#define UI_HOME_CONTINUE_STRIDE 20

/* COLLECTIONS geometry: a full-size title and compact secondary line.
   Descenders and optional-script glyphs must not meet between the lines. */
#define UI_COLLECTIONS_SECTION_TOP 22
#define UI_COLLECTIONS_SECTION_HEIGHT 16
#define UI_COLLECTIONS_ROW_TOP 46
#define UI_COLLECTIONS_ROW_HEIGHT 34
#define UI_COLLECTIONS_ROW_STRIDE 35
#define UI_COLLECTIONS_ROW_DETAIL_DY 20
#define UI_COLLECTIONS_VISIBLE_ROWS 6u

#define UI_CHROME_GLYPH_FIRST 32u
#define UI_CHROME_GLYPH_LAST 126u
#define UI_CHROME_GLYPH_COUNT \
    (UI_CHROME_GLYPH_LAST - UI_CHROME_GLYPH_FIRST + 1u)
/* Non-ASCII chrome glyphs, and glyphs from a preferred face (the media
   title's), share one LRU. Sized so a title and two subtitle lines of CJK
   fit instead of evicting each other on every present. */
/* A complete Arabic settings page needs contextual forms at both weights.
   Keep enough retained slots to avoid cycling its visible glyphs forever. */
#define UI_CHROME_UNICODE_GLYPH_LIMIT 160u
/* A translated menu measures and paints each of its few hundred glyphs
   several times per frame; a hint finds most entries without scanning the
   whole (about 10 KB) table. Two ways per set, so two glyphs that share a
   set in one frame do not evict each other's hint. */
#define UI_CHROME_UNICODE_HINT_SLOTS 256u
#define UI_CHROME_UNICODE_HINT_WAYS 2u
_Static_assert(UI_CHROME_UNICODE_GLYPH_LIMIT < 256u,
               "Unicode hints store an entry index + 1 in a byte");

typedef struct {
    FontGlyph glyph;
    /* NULL for a chrome face (by weight); else the preferred face. */
    const FontFace *face;
    uint32_t codepoint;
    uint32_t age;
    uint8_t weight;
    uint8_t size;
    uint8_t loaded;
} UiChromeUnicodeGlyph;

typedef struct {
    FontGlyph glyphs[2][2][UI_CHROME_GLYPH_COUNT];
    uint8_t loaded[2][2][UI_CHROME_GLYPH_COUNT];
    UiChromeUnicodeGlyph unicode[UI_CHROME_UNICODE_GLYPH_LIMIT];
    /* Two-way set-associative guesses (entry index + 1) into `unicode`,
       most recently used first. */
    uint8_t unicode_hint[UI_CHROME_UNICODE_HINT_SLOTS]
                        [UI_CHROME_UNICODE_HINT_WAYS];
    uint32_t unicode_clock;
    /* font_optional_glyph_generation() the Unicode entries were loaded
       under. */
    uint64_t unicode_generation;
    const FontFace *faces[2];
    /* Glyph loads allocate on the faces' Budget, whose ledger is unlocked
       and owned by the thread that binds the faces. The loading-UI
       supervisor draws chrome from the callback thread, so it may only use
       what is already cached. */
#if defined(__PSP__)
    int owner_thread;
#endif
    PspUiChromeGlyphPreload preload;
} UiChromeFontCache;

static UiChromeFontCache chrome_font_cache;
static uint32_t chrome_font_epoch = 1u;
/* Moves on every write to a chrome glyph slot's loaded state, so the media
   raster's ink check rescans the cache only after one. Glyph slots are
   written on the owner thread only, which is also where that check runs. */
static uint32_t chrome_glyph_state_generation = 1u;
/* A measured fallback is provisional while its payload or allocation is
   pending. Do not retain row widths computed during one of those loads. */
static uint32_t chrome_glyph_unsettled_generation;

static void chrome_glyph_state_changed(void)
{
    if (++chrome_glyph_state_generation == 0)
        chrome_glyph_state_generation = 1u;
}

typedef struct {
    uint8_t hour;
    uint8_t minute;
    uint8_t battery_percent;
    bool charging;
    /* Mirrors PSP_SYSTEMPARAM_ID_INT_TIME_FORMAT; the device reads it once
       at startup because it cannot change mid-session. */
    bool twelve_hour;
    bool valid;
    /* Wifi strength as 0..4 filled bars. Gated separately from `valid`
       because the interface report only answers while the link is READY:
       the clock and battery can be valid with no signal to show. When
       `wifi_valid` is false the bars are absent, not zero -- the same
       discipline the clock keeps when it has no reading. */
    bool wifi_valid;
    uint8_t wifi_bars;
    char clock[9];
} UiDeviceStatus;

#define UI_WIFI_BARS_MAX 4u

static UiDeviceStatus device_status;

static void ui_format_clock(char *out, size_t size);

typedef enum {
    UI_OPTION_BROWSER_UI_SCALE = 0,
    UI_OPTION_PAGE_FONT_PERCENT,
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
    UI_OPTION_COLOR_MODE,
    UI_OPTION_CHROME_THEME,
    UI_OPTION_LANGUAGE_AND_EMOJI,
    UI_OPTION_VIDEO_SCALING,
    UI_OPTION_YOUTUBE_QUALITY,
    UI_OPTION_YOUTUBE_AUDIO_ONLY,
    UI_OPTION_YOUTUBE_RESULTS,
    UI_OPTION_VIDEO_STARTUP_BUFFERING,
    UI_OPTION_RESUME_DOWNLOADS,
    UI_OPTION_CONTENT_BLOCKER,
    UI_OPTION_COSMETIC_HIDING,
    UI_OPTION_COOKIE_BANNERS,
    UI_OPTION_ALLOW_SITE,
    UI_OPTION_LOAD_ALLOWLIST,
    UI_OPTION_SITE_DATA_ALLOWED,
    UI_OPTION_TLS_SESSION_PERSISTENCE,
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
    UI_OPTION_YOUTUBE_CHANNEL_BANNERS,
    UI_OPTION_PAGE_ZOOM,
    UI_OPTION_PAYWALL_SCRIPTS,
    UI_OPTION_SCREEN_TIMEOUT,
    UI_OPTION_PAGE_ARROW_KEYS,
    UI_OPTION_FEED_VIEW,
    UI_OPTION_QUICK_LEFT,
    UI_OPTION_QUICK_RIGHT,
    UI_OPTION_SEARCH_URL,
    UI_OPTION_IMAGE_MODE,
    UI_OPTION_READING,
    UI_OPTION_LINK_HINT
} UiOptionId;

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

static const UiOptionId ui_option_order[UI_OPTIONS_ITEM_COUNT] = {
    UI_OPTION_BROWSER_UI_SCALE,
    UI_OPTION_PAGE_FONT_PERCENT,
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
    UI_OPTION_COLOR_MODE,
    UI_OPTION_CHROME_THEME,
    UI_OPTION_LANGUAGE_AND_EMOJI,
    UI_OPTION_VIDEO_SCALING,
    UI_OPTION_YOUTUBE_QUALITY,
    UI_OPTION_YOUTUBE_AUDIO_ONLY,
    UI_OPTION_YOUTUBE_RESULTS,
    UI_OPTION_VIDEO_STARTUP_BUFFERING,
    UI_OPTION_RESUME_DOWNLOADS,
    UI_OPTION_CONTENT_BLOCKER,
    UI_OPTION_COSMETIC_HIDING,
    UI_OPTION_COOKIE_BANNERS,
    UI_OPTION_ALLOW_SITE,
    UI_OPTION_LOAD_ALLOWLIST,
    UI_OPTION_SITE_DATA_ALLOWED,
    UI_OPTION_TLS_SESSION_PERSISTENCE,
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
    /* Appended so existing option indices remain stable for input scripts
       and deterministic previews. Group navigation still presents each row
       under its declared category. */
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
    /* The last row of Privacy & security, after the content blocker's. */
    UI_OPTION_PAYWALL_SCRIPTS,
    /* Shown right after YouTube results (see below). */
    UI_OPTION_YOUTUBE_CHANNEL_BANNERS,
    /* Shown right after the page text size (see below). */
    UI_OPTION_PAGE_ZOOM,
    UI_OPTION_SCREEN_TIMEOUT,
    UI_OPTION_PAGE_ARROW_KEYS,
    UI_OPTION_FEED_VIEW,
    UI_OPTION_QUICK_LEFT,
    UI_OPTION_QUICK_RIGHT,
    UI_OPTION_SEARCH_URL,
    UI_OPTION_IMAGE_MODE,
    UI_OPTION_READING,
    UI_OPTION_LINK_HINT
};

static UiOptionId ui_option_id(size_t selection)
{
    return ui_option_order[
        selection < UI_OPTIONS_ITEM_COUNT ? selection : 0u];
}

/* Keep existing option indices stable. Show appended options next to
   their related settings without renumbering input scripts. */
#define UI_OPTION_FONT_INDEX 1u
#define UI_OPTION_RESULTS_INDEX 20u
#define UI_OPTION_QUICK_INDEX (UI_OPTIONS_ITEM_COUNT - 6u)
#define UI_OPTION_ZOOM_INDEX (UI_OPTION_QUICK_INDEX - 4u)
#define UI_OPTION_BANNERS_INDEX (UI_OPTION_QUICK_INDEX - 5u)
#define UI_OPTION_SEARCH_INDEX 13u
_Static_assert(UI_OPTION_FONT_INDEX < UI_OPTION_RESULTS_INDEX
               && UI_OPTION_RESULTS_INDEX + 1u < UI_OPTION_BANNERS_INDEX,
               "Page zoom and Channel banners move up the list");

static size_t ui_option_at_display(size_t position)
{
    /* Images, reading progress and the link hint precede Arrow keys. */
    if (position == UI_OPTIONS_ITEM_COUNT - 1u) position -= 3u;
    else if (position >= UI_OPTIONS_ITEM_COUNT - 4u) return position + 1u;
    /* Search URL and both shortcuts follow Search, after the moved zoom row. */
    if (position == UI_OPTION_SEARCH_INDEX + 2u) return UI_OPTIONS_ITEM_COUNT - 4u;
    if (position >= UI_OPTION_SEARCH_INDEX + 3u) {
        if (position < UI_OPTION_SEARCH_INDEX + 5u)
            return UI_OPTION_QUICK_INDEX + position - (UI_OPTION_SEARCH_INDEX + 3u);
        position -= 3u;
    }
    /* Leave Arrow keys at the end of Browsing without renumbering it. */
    if (position == UI_OPTION_QUICK_INDEX - 1u) return position - 1u;
    if (position == UI_OPTION_QUICK_INDEX - 2u) return position + 1u;
    if (position > UI_OPTION_ZOOM_INDEX) return position;
    if (position <= UI_OPTION_FONT_INDEX) return position;
    if (position == UI_OPTION_FONT_INDEX + 1u) return UI_OPTION_ZOOM_INDEX;
    if (position <= UI_OPTION_RESULTS_INDEX + 1u) return position - 1u;
    if (position == UI_OPTION_RESULTS_INDEX + 2u)
        return UI_OPTION_BANNERS_INDEX;
    return position - 2u;
}

static size_t ui_option_display_position(size_t selection)
{
    /* Only needed when stepping through settings, not when painting. */
    for (size_t position = 0; position < UI_OPTIONS_ITEM_COUNT; position++)
        if (ui_option_at_display(position) == selection) return position;
    return 0;
}

/*
 * Each Options row's fixed label, its one-line description, and the
 * category (Options group) that lists it. A row whose label depends on
 * state has a NULL label and sets it in ui_option_row_presentation, which
 * also renders every row's value. No Options category lists a
 * UI_OPTION_NO_GROUP row.
 */
#define UI_OPTION_NO_GROUP ((uint8_t) UI_SETTINGS_GROUP_COUNT)
typedef struct {
    const char *label;
    const char *description;
    uint8_t group;
} UiOptionDesc;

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
};
_Static_assert(sizeof(ui_option_descs) / sizeof(ui_option_descs[0])
                   == (size_t) UI_OPTION_LINK_HINT + 1u,
               "every UiOptionId needs a UiOptionDesc");

static const UiOptionDesc *ui_option_desc(UiOptionId option)
{
    static const UiOptionDesc none = {NULL, "", 0u};
    return (size_t) option
            < sizeof(ui_option_descs) / sizeof(ui_option_descs[0])
        ? &ui_option_descs[option] : &none;
}

static size_t ui_option_group_index(UiOptionId option)
{
    return ui_option_desc(option)->group;
}

static const char *ui_option_group_at(size_t group)
{
    static const char *groups[] = {
        "Appearance", "Browsing & input", "Video",
        "Privacy & security", "Device & storage", "Updates",
        "Advanced & experimental"
    };
    return tilefinch_ui_text(groups[group < UI_SETTINGS_GROUP_COUNT ? group : 0u]);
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
            if (ui_option_id(at) == UI_OPTION_TEXT_ENTRY) return at;
        }
    }
    for (size_t position = 0; position < UI_OPTIONS_ITEM_COUNT; position++) {
        size_t at = ui_option_at_display(position);
        if (ui_option_group_index(ui_option_id(at)) == group) return at;
    }
    return 0u;
}

static size_t ui_option_step_in_group(size_t selection, int direction)
{
    size_t group = ui_option_group_index(ui_option_id(selection));
    size_t position = ui_option_display_position(selection);
    for (size_t visited = 0; visited < UI_OPTIONS_ITEM_COUNT; visited++) {
        position = direction < 0
            ? (position == 0 ? UI_OPTIONS_ITEM_COUNT - 1u : position - 1u)
            : (position + 1u) % UI_OPTIONS_ITEM_COUNT;
        size_t at = ui_option_at_display(position);
        if (ui_option_group_index(ui_option_id(at)) == group) return at;
    }
    return selection;
}

static const char *ui_option_description(UiOptionId option)
{
    return ui_option_desc(option)->description;
}

static const char *ui_search_engine_name(BrowserSearchEngine engine)
{
    switch (engine) {
        case BROWSER_SEARCH_BING: return "Bing";
        case BROWSER_SEARCH_DUCKDUCKGO: return "DuckDuckGo Lite";
        case BROWSER_SEARCH_CUSTOM: return "Custom";
        case BROWSER_SEARCH_GOOGLE:
        default: return "Google";
    }
}

#define UI_CHROME_THEME_CYCLE_COUNT ((unsigned) BROWSER_CHROME_THEME_CUSTOM)

static const char *ui_chrome_theme_name(BrowserChromeTheme theme)
{
    switch (theme) {
        case BROWSER_CHROME_THEME_FINCH: return tilefinch_ui_text("Midnight");
        case BROWSER_CHROME_THEME_OCEAN: return tilefinch_ui_text("Cobalt");
        case BROWSER_CHROME_THEME_PLUM: return tilefinch_ui_text("Slate");
        case BROWSER_CHROME_THEME_EMBER: return tilefinch_ui_text("Ember");
        case BROWSER_CHROME_THEME_LIGHT: return tilefinch_ui_text("Daylight");
        /* A theme file's own name is shown as written. */
        case BROWSER_CHROME_THEME_CUSTOM:
            return psp_ui_theme_custom_label();
        default: return tilefinch_ui_text("Midnight");
    }
}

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

/*
 * Motion is offsets read out of small precomputed tables, never computed per
 * frame and never floating point. Each table is indexed by frames remaining,
 * so the last entry is always zero and the panel lands exactly where the
 * static layout puts it.
 */
static const uint8_t ui_panel_rise[PSP_THEME_MOTION_PANEL_FRAMES + 1] = {
    0, 1, 3, 5, 8, 12, 16, 21, 26
};

/* A 26px side entrance read as a flash on the 480px panel.  Nested screens
 * now travel far enough to make direction unmistakable, while root panels
 * retain the restrained vertical rise above.  Both tables have the same
 * eight-frame, integer-only budget. */
static const uint8_t ui_panel_slide[PSP_THEME_MOTION_PANEL_FRAMES + 1] = {
    0, 2, 6, 12, 21, 32, 45, 59, 72
};

static const uint8_t ui_toast_rise[PSP_THEME_MOTION_TOAST_FRAMES + 1] = {
    0, 1, 3, 5, 8, 11
};

/*
 * The boot entrance's glide, in sixty-fourths of the way there, indexed by
 * frames elapsed since the glide began. Ease-out: the mark leaves the centre
 * quickly and settles into the status line, rather than arriving at speed.
 * The mark's path and the tiles' rise are both read off this one table, so
 * they cannot drift apart.
 */
static const uint8_t ui_entrance_ease[
    PSP_UI_BOOT_ENTRANCE_FRAMES - PSP_UI_BOOT_ENTRANCE_GLIDE_FRAME + 1u] = {
    0, 8, 19, 30, 39, 47, 54, 59, 62, 63, 64
};

static int ui_overlay_slide(const PspUiState *ui)
{
    if (ui == NULL) return 0;
    unsigned frames = ui->overlay_animation_frames;
    if (frames > PSP_THEME_MOTION_PANEL_FRAMES)
        frames = PSP_THEME_MOTION_PANEL_FRAMES;
    return (int) (ui != NULL && ui->overlay_motion != 0u
        ? ui_panel_slide[frames] : ui_panel_rise[frames]);
}

/* Dismiss an overlay to whatever surface is actually underneath it. */
static void ui_close_overlay(PspUiState *ui)
{
    if (ui == NULL) return;
    ui->screen = (PspUiScreen) ui->base_screen;
}

typedef struct {
    int x;
    int y;
    int width;
    int height;
} UiRect;

static void ui_apply_overlay_motion(const PspUiState *ui, UiRect *rect)
{
    if (rect == NULL) return;
    int offset = ui_overlay_slide(ui);
    if (ui != NULL && ui->overlay_motion == 1u)
        rect->x += offset;
    else if (ui != NULL && ui->overlay_motion == 2u)
        rect->x -= offset;
    else
        rect->y += offset;
}

static uint16_t rgb565(unsigned red, unsigned green, unsigned blue)
{
    return tilefinch_rgb565_pack_u8(red, green, blue);
}

typedef struct {
    uint16_t panel;
    uint16_t accent;
    uint16_t text;
    uint16_t muted;
} UiChromePalette;

static UiChromePalette ui_chrome_palette(BrowserChromeTheme theme)
{
    psp_ui_theme_select(theme);
    UiChromePalette palette = {
        .panel = PSP_THEME_PANEL,
        .accent = PSP_THEME_ACCENT,
        .text = PSP_THEME_TEXT,
        .muted = PSP_THEME_TEXT_MUTED
    };
    return palette;
}

/*
 * The native surfaces are drawn entirely from the token sheet: they are new
 * chrome, so nothing about them has to stay compatible with the older
 * per-theme panel colors above. Only the accent pair follows the theme.
 */
typedef struct {
    uint16_t accent;
    uint16_t accent_high;
} UiSurfaceAccent;

static UiSurfaceAccent ui_surface_accent(BrowserChromeTheme theme)
{
    psp_ui_theme_select(theme);
    return (UiSurfaceAccent) {
        PSP_THEME_ACCENT, PSP_THEME_ACCENT_HI };
}

/*
 * Integer alpha-over in RGB565. `foreground_parts` runs 0..8 (eighths):
 * the fill/outline paths speak in quarters and scale up, while glyph
 * antialiasing needs the finer ladder so a faint coverage edge does not
 * jump straight to a quarter-strength fringe on the dark grounds.
 */
#define UI_BLEND_PARTS 8u

static uint16_t blend565(uint16_t foreground, uint16_t background,
                         unsigned foreground_parts)
{
    unsigned inverse = UI_BLEND_PARTS - foreground_parts;
    unsigned fr = tilefinch_rgb565_red_code(foreground);
    unsigned fg = tilefinch_rgb565_green_code(foreground);
    unsigned fb = tilefinch_rgb565_blue_code(foreground);
    unsigned br = tilefinch_rgb565_red_code(background);
    unsigned bg = tilefinch_rgb565_green_code(background);
    unsigned bb = tilefinch_rgb565_blue_code(background);
    return tilefinch_rgb565_pack_codes(
        (fr * foreground_parts + br * inverse) / UI_BLEND_PARTS,
        (fg * foreground_parts + bg * inverse) / UI_BLEND_PARTS,
        (fb * foreground_parts + bb * inverse) / UI_BLEND_PARTS);
}

/*
 * A list panel drawn for a right-to-left interface language is mirrored
 * about a vertical axis: the painter keeps its left-to-right coordinates and
 * these primitives map x to `ui_mirror_axis - x` (a pixel) or the rectangle
 * that mirrors it. Zero, as for everything else, draws as given. Text is
 * placed by the mirrored rule but its glyphs are never flipped
 * (draw_text_with_font). Only the owner of the chrome paints, one surface at
 * a time, so one value serves.
 */
static int ui_mirror_axis;

static bool ui_chrome_right_to_left(void)
{
    return tilefinch_ui_language_right_to_left(
        tilefinch_ui_translation_bound_language());
}

/* A joining piece: spaces and the punctuation that separates or encloses
   the parts of a line, which a right-to-left line reads the other way. */
static bool ui_joining_piece(const char *piece)
{
    if (piece[0] == '\0') return false;
    for (const char *at = piece; *at != '\0'; at++)
        if (strchr(" |()<>[]/:,-", *at) == NULL) return false;
    return true;
}

static char ui_mirrored_punctuation(char character)
{
    switch (character) {
        case '(': return ')';
        case ')': return '(';
        case '<': return '>';
        case '>': return '<';
        case '[': return ']';
        case ']': return '[';
        default: return character;
    }
}

const char *psp_ui_join_reading_order(char *output, size_t capacity,
                                      const char *const *pieces,
                                      size_t count)
{
    if (output == NULL || capacity == 0u) return output;
    output[0] = '\0';
    if (pieces == NULL) return output;
    bool leftward = ui_chrome_right_to_left();
    size_t used = 0;
    for (size_t step = 0; step < count; step++) {
        const char *piece = pieces[leftward ? count - 1u - step : step];
        if (piece == NULL) continue;
        size_t length = strlen(piece);
        if (leftward && ui_joining_piece(piece)) {
            for (size_t at = length; at-- > 0u && used + 1u < capacity;)
                output[used++] = ui_mirrored_punctuation(piece[at]);
            continue;
        }
        if (length > capacity - 1u - used) {
            /* Cut before a UTF-8 continuation byte, never inside one. */
            length = capacity - 1u - used;
            while (length > 0u
                   && ((unsigned char) piece[length] & 0xc0u) == 0x80u)
                length--;
        }
        memcpy(output + used, piece, length);
        used += length;
    }
    output[used] = '\0';
    return output;
}

static inline UiRect ui_mirrored(UiRect rect)
{
    if (ui_mirror_axis != 0)
        rect.x = ui_mirror_axis - rect.x - rect.width;
    return rect;
}

static void put_pixel(uint16_t *pixels, int width, int height, int stride,
                      int x, int y, uint16_t color)
{
    if (ui_mirror_axis != 0) x = ui_mirror_axis - 1 - x;
    if (pixels == NULL || x < 0 || y < 0 || x >= width || y >= height) return;
    pixels[(size_t) y * (size_t) stride + (size_t) x] = color;
}

static void fill_rect(uint16_t *pixels, int width, int height, int stride,
                      UiRect rect, uint16_t color, unsigned opacity)
{
    rect = ui_mirrored(rect);
    int left = rect.x < 0 ? 0 : rect.x;
    int top = rect.y < 0 ? 0 : rect.y;
    int right = rect.x + rect.width;
    int bottom = rect.y + rect.height;
    if (right > width) right = width;
    if (bottom > height) bottom = height;
    if (left >= right || top >= bottom) return;
    /* HOME and panel backgrounds are opaque. Keep their common fill free
       of a per-pixel blend branch on Allegrex; translucent fills retain
       exactly the existing rounding and read/modify/write behavior. */
    if (opacity >= 4u) {
        /* Large opaque panels repeat an identical row. Seed it once and use
           the platform's word-copy path rather than a halfword loop for every
           pixel. Keep short rules/highlights on the cheaper scalar path. */
        if (right - left >= 32 && bottom - top >= 4) {
            uint16_t *seed = pixels + (size_t) top * (size_t) stride + left;
            for (int x = 0; x < right - left; x++) seed[x] = color;
            size_t bytes = (size_t) (right - left) * sizeof(*seed);
            for (int y = top + 1; y < bottom; y++)
                memcpy(pixels + (size_t) y * (size_t) stride + left, seed, bytes);
            return;
        }
        for (int y = top; y < bottom; y++) {
            uint16_t *row = pixels + (size_t) y * (size_t) stride;
            for (int x = left; x < right; x++) row[x] = color;
        }
        return;
    }
    /* RGB565 half-black is exactly each channel divided by two. Preserve
       blend565()'s floor semantics with a channel-safe mask, while avoiding
       three extracts, multiplies, divisions, and a repack for every shadow
       pixel. Toasts and panel shells use this path heavily. */
    if (color == 0u && opacity == 2u) {
        for (int y = top; y < bottom; y++) {
            uint16_t *row = pixels + (size_t) y * (size_t) stride;
            for (int x = left; x < right; x++)
                row[x] = (uint16_t) ((row[x] & 0xf7deu) >> 1u);
        }
        return;
    }
    for (int y = top; y < bottom; y++) {
        uint16_t *row = pixels + (size_t) y * (size_t) stride;
        for (int x = left; x < right; x++) {
            row[x] = blend565(color, row[x], opacity * 2u);
        }
    }
}

static void outline_rect(uint16_t *pixels, int width, int height, int stride,
                         UiRect rect, uint16_t color, int thickness)
{
    if (rect.width <= 0 || rect.height <= 0 || thickness <= 0) return;
    fill_rect(pixels, width, height, stride,
              (UiRect) { rect.x, rect.y, rect.width, thickness }, color, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) { rect.x, rect.y + rect.height - thickness,
                         rect.width, thickness }, color, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) { rect.x, rect.y, thickness, rect.height }, color, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) { rect.x + rect.width - thickness, rect.y,
                         thickness, rect.height }, color, 4);
}

static void fill_round_rect(uint16_t *pixels, int width, int height, int stride,
                            UiRect rect, int radius, uint16_t color,
                            unsigned opacity)
{
    if (radius < 1) {
        fill_rect(pixels, width, height, stride, rect, color, opacity);
        return;
    }
    /* Mirrored once, here: the corners below are written directly. */
    int axis = ui_mirror_axis;
    rect = ui_mirrored(rect);
    ui_mirror_axis = 0;
    fill_rect(pixels, width, height, stride,
              (UiRect) { rect.x + radius, rect.y,
                         rect.width - radius * 2, rect.height },
              color, opacity);
    fill_rect(pixels, width, height, stride,
              (UiRect) { rect.x, rect.y + radius,
                         rect.width, rect.height - radius * 2 },
              color, opacity);
    int radius_squared = radius * radius;
    for (int y = 0; y < radius; y++) {
        for (int x = 0; x < radius; x++) {
            int dx = radius - x - 1;
            int dy = radius - y - 1;
            if (dx * dx + dy * dy > radius_squared) continue;
            int points[4][2] = {
                { rect.x + x, rect.y + y },
                { rect.x + rect.width - x - 1, rect.y + y },
                { rect.x + x, rect.y + rect.height - y - 1 },
                { rect.x + rect.width - x - 1,
                  rect.y + rect.height - y - 1 }
            };
            for (size_t at = 0; at < 4; at++) {
                int px = points[at][0], py = points[at][1];
                if (px < 0 || py < 0 || px >= width || py >= height) continue;
                uint16_t *target =
                    &pixels[(size_t) py * (size_t) stride + (size_t) px];
                *target = opacity >= 4u
                    ? color : blend565(color, *target, opacity * 2u);
            }
        }
    }
    ui_mirror_axis = axis;
}

/*
 * How far row `y` of a `radius`-rounded `bounds` is inset from its own
 * straight edge. Uses the same corner test fill_round_rect uses, so an
 * accent drawn through it lands exactly on the rounded silhouette instead
 * of standing proud of the corner.
 */
static int round_rect_inset(UiRect bounds, int radius, int y)
{
    if (radius < 1) return 0;
    int dy;
    if (y < bounds.y + radius) {
        dy = radius - (y - bounds.y) - 1;
    } else if (y >= bounds.y + bounds.height - radius) {
        dy = radius - (bounds.y + bounds.height - y);
    } else {
        return 0;
    }
    if (dy < 0) dy = 0;
    for (int inset = 0; inset < radius; inset++) {
        int dx = radius - inset - 1;
        if (dx * dx + dy * dy <= radius * radius) return inset;
    }
    return radius;
}

/*
 * A vertical accent bar hugging the left edge of a rounded surface: the
 * bar's own top and bottom follow the surface's corners.
 */
static void fill_round_edge_bar(
    uint16_t *pixels, int width, int height, int stride,
    UiRect bounds, int radius, int thickness, uint16_t color)
{
    for (int y = bounds.y; y < bounds.y + bounds.height; y++) {
        int inset = round_rect_inset(bounds, radius, y);
        if (inset >= thickness) continue;
        fill_rect(pixels, width, height, stride,
                  (UiRect) {bounds.x + inset, y, thickness - inset, 1},
                  color, 4);
    }
}

/*
 * Overlay furniture, shared by every panel so the family reads as one.
 *
 * Geometry is deliberately taken from the caller unchanged -- these helpers
 * recolor what each panel already drew (its shadow, its ground, its rule,
 * and the band its legend sits on) rather than re-laying anything out.
 */
static void draw_panel_shell(uint16_t *pixels, int width, int height,
                             int stride, UiRect box)
{
    /* The light stays where it is when a panel is mirrored. */
    fill_round_rect(pixels, width, height, stride,
                    (UiRect) {box.x + (ui_mirror_axis != 0 ? -4 : 4),
                              box.y + 5, box.width, box.height},
                    PSP_THEME_RADIUS_PANEL, rgb565(0, 0, 0), 2);
    fill_round_rect(pixels, width, height, stride, box,
                    PSP_THEME_RADIUS_PANEL, PSP_THEME_PANEL, 4);
}

/* The separator under a panel title. */
static void draw_panel_rule(uint16_t *pixels, int width, int height,
                            int stride, UiRect box, int y)
{
    fill_rect(pixels, width, height, stride,
              (UiRect) {box.x, y, box.width, 1}, PSP_THEME_LINE, 4);
}

/*
 * The hint row a panel's legend sits on: a HINT_BAR band running to the
 * panel's bottom edge, its corners following the panel's own silhouette.
 * `text_top` is the y the legend already draws at, so the band is sized to
 * the text instead of the text being moved to fit a band.
 */
static void draw_panel_hint_bar(uint16_t *pixels, int width, int height,
                                int stride, UiRect box, int text_top)
{
    int top = text_top - 3;
    if (top < box.y) top = box.y;
    for (int y = top; y < box.y + box.height; y++) {
        int inset = round_rect_inset(box, PSP_THEME_RADIUS_PANEL, y);
        fill_rect(pixels, width, height, stride,
                  (UiRect) {box.x + inset, y, box.width - 2 * inset, 1},
                  PSP_THEME_HINT_BAR, 4);
    }
}

/* Keep the repeated panel setup out of each painter. Offsets belong to the
   caller: differing separator and hint positions are intentional. */
static TILEFINCH_OUT_OF_LINE void draw_panel_furniture(
    uint16_t *pixels, int width, int height, int stride, UiRect box,
    int separator_offset, int hint_bottom_offset)
{
    draw_panel_shell(pixels, width, height, stride, box);
    draw_panel_rule(pixels, width, height, stride, box,
                    box.y + separator_offset);
    draw_panel_hint_bar(pixels, width, height, stride, box,
                        box.y + box.height - hint_bottom_offset);
}

static int triangle_edge(
    int ax, int ay, int bx, int by, int px, int py)
{
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

static void fill_triangle(
    uint16_t *pixels, int width, int height, int stride,
    int ax, int ay, int bx, int by, int cx, int cy, uint16_t color)
{
    if (ui_mirror_axis != 0) {
        ax = ui_mirror_axis - 1 - ax;
        bx = ui_mirror_axis - 1 - bx;
        cx = ui_mirror_axis - 1 - cx;
    }
    int left = ax < bx ? ax : bx;
    if (cx < left) left = cx;
    int right = ax > bx ? ax : bx;
    if (cx > right) right = cx;
    int top = ay < by ? ay : by;
    if (cy < top) top = cy;
    int bottom = ay > by ? ay : by;
    if (cy > bottom) bottom = cy;
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right >= width) right = width - 1;
    if (bottom >= height) bottom = height - 1;
    for (int y = top; y <= bottom; y++) {
        for (int x = left; x <= right; x++) {
            int first = triangle_edge(ax, ay, bx, by, x, y);
            int second = triangle_edge(bx, by, cx, cy, x, y);
            int third = triangle_edge(cx, cy, ax, ay, x, y);
            bool negative = first < 0 || second < 0 || third < 0;
            bool positive = first > 0 || second > 0 || third > 0;
            if (negative && positive) continue;
            pixels[(size_t) y * (size_t) stride + (size_t) x] = color;
        }
    }
}

/* Compact 5x7 uppercase font. Each byte is one five-bit row. */
static const uint8_t *glyph_rows(char character)
{
    static const uint8_t blank[7] = {0};
    static const uint8_t unknown[7] = {31, 17, 2, 4, 4, 0, 4};
    static const uint8_t glyphs[][7] = {
        {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30},
        {14,17,16,16,16,17,14}, {30,17,17,17,17,17,30},
        {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
        {14,17,16,23,17,17,15}, {17,17,17,31,17,17,17},
        {14,4,4,4,4,4,14},      {7,2,2,2,2,18,12},
        {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17}, {17,25,21,19,17,17,17},
        {14,17,17,17,17,17,14}, {30,17,17,30,16,16,16},
        {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
        {15,16,16,14,1,1,30},   {31,4,4,4,4,4,4},
        {17,17,17,17,17,17,14}, {17,17,17,17,17,10,4},
        {17,17,17,21,21,21,10}, {17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4},     {31,1,2,4,8,16,31}
    };
    static const uint8_t digits[][7] = {
        {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14},
        {14,17,1,2,4,8,31},     {30,1,1,14,1,1,30},
        {2,6,10,18,31,2,2},     {31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8},
        {14,17,17,14,17,17,14}, {14,17,17,15,1,1,14}
    };
    static const uint8_t period[7] = {0,0,0,0,0,6,6};
    static const uint8_t comma[7] = {0,0,0,0,0,6,4};
    static const uint8_t colon[7] = {0,6,6,0,6,6,0};
    static const uint8_t slash[7] = {1,2,2,4,8,8,16};
    static const uint8_t dash[7] = {0,0,0,31,0,0,0};
    static const uint8_t plus[7] = {0,4,4,31,4,4,0};
    static const uint8_t percent[7] = {17,2,4,8,17,0,0};
    static const uint8_t open[7] = {2,4,8,8,8,4,2};
    static const uint8_t close[7] = {8,4,2,2,2,4,8};
    static const uint8_t exclaim[7] = {4,4,4,4,4,0,4};
    static const uint8_t underscore[7] = {0,0,0,0,0,0,31};
    static const uint8_t ampersand[7] = {12,18,20,8,21,18,13};
    static const uint8_t apostrophe[7] = {4,4,2,0,0,0,0};
    static const uint8_t quote[7] = {10,10,5,0,0,0,0};
    unsigned char value = (unsigned char) character;
    value = (unsigned char) toupper(value);
    if (value >= 'A' && value <= 'Z') return glyphs[value - 'A'];
    if (value >= '0' && value <= '9') return digits[value - '0'];
    switch (value) {
        case ' ': return blank;
        case '.': return period;
        case ',': return comma;
        case ':': return colon;
        case '/': return slash;
        case '-': return dash;
        case '+': return plus;
        case '%': return percent;
        case '(': return open;
        case ')': return close;
        case '!': return exclaim;
        case '_': return underscore;
        case '&': return ampersand;
        case '\'': return apostrophe;
        case '"': return quote;
        default: return unknown;
    }
}

static void draw_character(uint16_t *pixels, int width, int height, int stride,
                           int x, int y, char character, uint16_t color,
                           int scale)
{
    const uint8_t *rows = glyph_rows(character);
    for (int row = 0; row < 7; row++) {
        for (int column = 0; column < 5; column++) {
            if ((rows[row] & (1u << (4 - column))) == 0) continue;
            fill_rect(pixels, width, height, stride,
                      (UiRect) { x + column * scale, y + row * scale,
                                 scale, scale }, color, 4);
        }
    }
}

static void draw_unicode_fallback(uint16_t *pixels, int width, int height,
                                  int stride, int x, int y, uint16_t color,
                                  int scale)
{
    outline_rect(pixels, width, height, stride,
                 (UiRect) {x, y, 5 * scale, 7 * scale}, color, scale);
}

static void draw_font_glyph(uint16_t *pixels, int width, int height,
                            int stride, int x, int baseline,
                            const FontGlyph *glyph, uint16_t color)
{
    if (glyph == NULL || glyph->pixels == NULL) return;
    int left = x + glyph->x_offset;
    int top = baseline + glyph->y_offset;
    for (int row = 0; row < glyph->height; row++) {
        int destination_y = top + row;
        if (destination_y < 0 || destination_y >= height) continue;
        for (int column = 0; column < glyph->width; column++) {
            unsigned coverage =
                glyph->pixels[(size_t) row * (size_t) glyph->width
                              + (size_t) column];
            if (coverage == 0) continue;
            int destination_x = left + column;
            if (destination_x < 0 || destination_x >= width) continue;
            uint16_t *destination =
                &pixels[(size_t) destination_y * (size_t) stride
                        + (size_t) destination_x];
            /*
             * Round coverage to the nearest eighth. The old ceiling
             * (`(coverage + 63) / 64`) promoted a 2%-coverage edge pixel
             * to a full quarter blend, so light-on-dark 11px text grew a
             * wide gray fringe; rounding keeps near-zero coverage near
             * zero and halves the visible step between fringe levels.
             */
            unsigned parts = (coverage + 16u) / 32u;
            if (parts > UI_BLEND_PARTS) parts = UI_BLEND_PARTS;
            if (parts == 0u) continue;
            *destination = parts == UI_BLEND_PARTS
                ? color : blend565(color, *destination, parts);
        }
    }
}

PspUiChromeGlyphPreload psp_ui_chrome_glyph_preload(void)
{
    return chrome_font_cache.preload;
}

void psp_ui_clear_chrome_font(void)
{
    if (++chrome_font_epoch == 0) chrome_font_epoch = 1u;
    for (size_t weight = 0; weight < 2u; weight++) {
        for (size_t size = 0; size < 2u; size++) {
            for (size_t at = 0; at < UI_CHROME_GLYPH_COUNT; at++) {
                if (chrome_font_cache.loaded[weight][size][at] == 1u)
                    font_glyph_destroy(
                        chrome_font_cache.faces[weight],
                        &chrome_font_cache.glyphs[weight][size][at]);
            }
        }
    }
    for (size_t at = 0; at < UI_CHROME_UNICODE_GLYPH_LIMIT; at++) {
        UiChromeUnicodeGlyph *entry = &chrome_font_cache.unicode[at];
        if (entry->loaded == 1u && entry->weight < 2u)
            font_glyph_destroy(
                chrome_font_cache.faces[entry->weight], &entry->glyph);
    }
    memset(&chrome_font_cache, 0, sizeof(chrome_font_cache));
    chrome_glyph_state_changed();
}

static const FontGlyph *chrome_font_glyph(
    unsigned codepoint, int scale, bool bold, bool *known_missing);
static bool chrome_glyph_load_allowed(void);
static bool chrome_glyph_slot_retryable(uint8_t state);
static size_t ui_text_next_glyph(const char *text, size_t bytes,
                                 unsigned *codepoint, size_t *characters);
/* The player menu's tabs in painted (and pointer) order. */
static const struct {
    uint8_t tab;
    const char *label;
} media_menu_tabs[] = {
    {PSP_UI_MEDIA_TAB_CHAPTERS, "Chapters"}, {PSP_UI_MEDIA_TAB_AUDIO, "Audio"},
    {PSP_UI_MEDIA_TAB_SUBTITLES, "Subtitles"}, {PSP_UI_MEDIA_TAB_QUEUE, "Queue"}
};

static unsigned media_menu_tab_column(unsigned tab)
{
    unsigned column = 0;
    while (column + 1u < sizeof(media_menu_tabs) / sizeof(media_menu_tabs[0])
           && media_menu_tabs[column].tab != tab) column++;
    return column;
}

/* Rasterize every printable ASCII glyph at one chrome scale, both weights,
   on the calling thread. Idempotent: cached glyphs are not reloaded. */
static void chrome_preload_scale_weights(int scale, size_t weights)
{
    if (chrome_font_cache.faces[0] == NULL) return;
#if defined(__PSP__)
    uint64_t started = sceKernelGetSystemTimeWide();
#endif
    unsigned loaded = 0;
    for (size_t weight = 0; weight < weights; weight++) {
        for (unsigned codepoint = UI_CHROME_GLYPH_FIRST;
             codepoint <= UI_CHROME_GLYPH_LAST; codepoint++) {
            size_t at = codepoint - UI_CHROME_GLYPH_FIRST;
            if (!chrome_glyph_slot_retryable(
                    chrome_font_cache.loaded[weight][scale >= 2 ? 1u : 0u][at]))
                continue;
            if (chrome_font_glyph(codepoint, scale, weight == 1u, NULL)
                != NULL) loaded++;
        }
    }
    chrome_font_cache.preload.glyphs = loaded;
    chrome_font_cache.preload.scale = (unsigned) scale;
#if defined(__PSP__)
    chrome_font_cache.preload.elapsed_us =
        sceKernelGetSystemTimeWide() - started;
#else
    chrome_font_cache.preload.elapsed_us = 0;
#endif
}

void psp_ui_preload_chrome_scale(unsigned scale)
{
    if (!chrome_glyph_load_allowed()) return;
    chrome_preload_scale_weights(scale >= 2u ? 2 : 1, 2u);
}

void psp_ui_preload_media_chrome(void)
{
    if (!chrome_glyph_load_allowed()) return;
    /* General chrome and percentages need the small set. Playback's title,
       timeline and hints use regular large glyphs, not an entire bold set.
       Error buttons need only the small explicit set below. */
    chrome_preload_scale_weights(1, 2u);
    chrome_preload_scale_weights(2, 1u);
    /* The supervisor can also paint a failed open or a track chooser. Warm
       their actual bold labels, not all 95 glyphs. A first chooser must not
       allocate/rasterize its headers while audible playback is running. */
    const char *buttons[] = {"X .", tilefinch_ui_text("Retry"),
                            tilefinch_ui_text("O Back"),
                            tilefinch_ui_text("O Cancel"), "< >"};
    size_t button_count = sizeof(buttons) / sizeof(buttons[0]);
    size_t tab_count = sizeof(media_menu_tabs) / sizeof(media_menu_tabs[0]);
    for (size_t label = 0; label < button_count + tab_count; label++) {
        const char *text = label < button_count ? buttons[label]
            : tilefinch_ui_text(media_menu_tabs[label - button_count].label);
        size_t at = 0, length = strlen(text);
        while (at < length) {
            unsigned codepoint = 0;
            size_t used = ui_text_next_glyph(text + at,
                length - at, &codepoint, NULL);
            if (used == 0) break;
            (void) chrome_font_glyph(codepoint, 2, true, NULL);
            /* Translated tabs and the Retry word can fall back to compact
               text. Use exactly the painter's cluster decoder for optional
               shaped glyph packs. */
            if (label == 1u || label >= button_count)
                (void) chrome_font_glyph(codepoint, 1, true, NULL);
            at += used;
        }
    }
}

void psp_ui_set_chrome_fonts(
    const FontFace *regular, const FontFace *bold, unsigned scale)
{
    if (bold == NULL) bold = regular;
    if (chrome_font_cache.faces[0] == regular
        && chrome_font_cache.faces[1] == bold) return;
    psp_ui_clear_chrome_font();
    chrome_font_cache.faces[0] = regular;
    chrome_font_cache.faces[1] = bold;
#if defined(__PSP__)
    chrome_font_cache.owner_thread = sceKernelGetThreadId();
#endif
    /* Rasterize every printable ASCII glyph at the current chrome scale now,
       on the owning thread, so the supervisor's status text and chrome
       labels never miss during page work. The scale changes only through
       the option-items screen, whose toggle the supervisor never admits, so
       it changes on this thread, and its handler preloads the other size
       before the next frame draws at it. Non-ASCII
       stays lazy (bounded LRU) and is owner-only. */
    chrome_preload_scale_weights(scale >= 2u ? 2 : 1, 2u);
}

void psp_ui_set_device_status(
    unsigned hour, unsigned minute, int battery_percent, bool charging,
    bool twelve_hour, int wifi_bars)
{
    if (hour >= 24u || minute >= 60u || battery_percent < 0) {
        memset(&device_status, 0, sizeof(device_status));
        return;
    }
    /*
     * Some packs report over 100% transiently while charging. That is a
     * reading to clamp, not a reason to blank the clock and the battery
     * along with it.
     */
    if (battery_percent > 100) battery_percent = 100;
    device_status.hour = (uint8_t) hour;
    device_status.minute = (uint8_t) minute;
    device_status.battery_percent = (uint8_t) battery_percent;
    device_status.charging = charging;
    device_status.twelve_hour = twelve_hour;
    device_status.valid = true;
    ui_format_clock(device_status.clock, sizeof(device_status.clock));
    /* A negative count means the link is not READY (or this is not a
       live-network build): show no bars at all rather than an empty
       cluster. Otherwise clamp into the drawable 0..MAX range. */
    if (wifi_bars < 0) {
        device_status.wifi_valid = false;
        device_status.wifi_bars = 0;
    } else {
        device_status.wifi_valid = true;
        device_status.wifi_bars =
            (uint8_t) (wifi_bars > (int) UI_WIFI_BARS_MAX
                           ? UI_WIFI_BARS_MAX : (unsigned) wifi_bars);
    }
}

unsigned psp_ui_ratio_extent_u64(
    uint64_t value, uint64_t total, unsigned extent)
{
    if (total == 0 || extent == 0) return 0;
    if (value >= total) return extent;
    uint64_t maximum = UINT32_MAX / extent;
    unsigned shift = 0;
    while ((total >> shift) > maximum && shift < 32u) shift++;
    uint32_t scaled_total = (uint32_t) (total >> shift);
    uint32_t scaled_value = (uint32_t) (value >> shift);
    if (scaled_total == 0) return 0;
    return scaled_value * extent / scaled_total;
}

void psp_ui_collection_format_bytes(PspUiCollectionsRow *row, uint64_t bytes)
{
    char *out = row->trailing;
    size_t capacity = sizeof(row->trailing);
    if (bytes >= UINT64_C(1048576)) {
        /* Bound the whole-MB digits so the figure fits in the row. */
        unsigned long long whole = bytes / UINT64_C(1048576);
        if (whole > UINT64_C(99999)) whole = UINT64_C(99999);
        unsigned remainder = (unsigned) (bytes % UINT64_C(1048576));
        snprintf(out, capacity, "%llu.%u MB", whole,
                 remainder * 10u / 1048576u);
    } else if (bytes >= 1024u) {
        snprintf(out, capacity, "%llu KB",
                 (unsigned long long) (bytes / 1024u));
    } else {
        snprintf(out, capacity, "%llu B", (unsigned long long) bytes);
    }
}

void psp_ui_collection_download_progress(
    PspUiCollectionsRow *row, uint64_t received, uint64_t total)
{
    row->progress_per_mille = (uint16_t)
        psp_ui_ratio_extent_u64(received, total, 1000u);
    if (total != 0)
        snprintf(row->trailing, sizeof(row->trailing), "%u%%",
                 row->progress_per_mille / 10u);
    else if (received != 0)
        psp_ui_collection_format_bytes(row, received);
    else
        row->trailing[0] = '\0';
}

/*
 * Formats the cached wall clock into `out` honouring the PSP's
 * PSP_SYSTEMPARAM_ID_INT_TIME_FORMAT preference: "13:42" in 24-hour mode,
 * "1:42 PM" in 12-hour mode (no leading zero on the hour, as the XMB
 * renders it). Needs 9 bytes.
 */
static void ui_format_clock(char *out, size_t size)
{
    unsigned hour = device_status.hour;
    if (!device_status.twelve_hour) {
        snprintf(out, size, "%u:%02u", hour,
                 (unsigned) device_status.minute);
        return;
    }
    const char *suffix = hour < 12u ? "AM" : "PM";
    unsigned display = hour % 12u;
    if (display == 0u) display = 12u;
    snprintf(out, size, "%u:%02u %s", display,
             (unsigned) device_status.minute, suffix);
}

/*
 * Load one chrome glyph, reporting 1 for a hit and 2 for a miss.
 *
 * The coverage question has to be asked separately: font_glyph_load()
 * succeeds for a codepoint the face does not have, because .notdef is a
 * legal glyph. The face the device ships, fonts/DejaVuSans-Latin.ttf, has an
 * empty .notdef, so a missing character came back as a blank cell with a real
 * advance; its bold sibling's .notdef is a box, so the same character came
 * back as tofu. Either way the load "succeeded", `known_missing` stayed false
 * for every caller, and the substitutions below in draw_text_with_font --
 * U+2212 to '-', an unmapped codepoint to the fallback tile -- became
 * unreachable the moment a chrome face was set. Out of line so the
 * composite's instruction-cache ratchet does not pay for it.
 */
/* Whether this thread may rasterize into the cache. Only a cache miss asks. */
static bool chrome_glyph_load_allowed(void)
{
#if defined(__PSP__)
    return chrome_font_cache.owner_thread == 0
        || sceKernelGetThreadId() == chrome_font_cache.owner_thread;
#else
    return true;
#endif
}

/* Cache slot states. A character the face lacks is settled; a load the
   Budget refused is not, because pressure passes. Such a slot is retried on
   later owner-thread misses, a bounded number of times, and only then
   treated as missing. */
#define UI_CHROME_GLYPH_LOADED 1u
#define UI_CHROME_GLYPH_MISSING 2u
#define UI_CHROME_GLYPH_REFUSED_FIRST 3u
#define UI_CHROME_GLYPH_REFUSED_LIMIT 4u
#define UI_CHROME_GLYPH_PENDING \
    (UI_CHROME_GLYPH_REFUSED_FIRST + UI_CHROME_GLYPH_REFUSED_LIMIT)

static __attribute__((noinline)) uint8_t chrome_glyph_load(
    size_t weight, unsigned codepoint, int pixel_height, FontGlyph *glyph,
    uint8_t previous)
{
    /* Every caller stores the result in the glyph's slot. */
    chrome_glyph_state_changed();
    const FontFace *face = chrome_font_cache.faces[weight];
    if (!font_face_has_codepoint(face, codepoint))
        return UI_CHROME_GLYPH_MISSING;
    bool loaded = font_glyph_load(face, codepoint, pixel_height, false, glyph);
    /* Opaque cluster keys have no .notdef fallback. A queued payload is
       still pending when the load returns false, not a Budget refusal. */
    if (glyph->provider_pending) {
        font_glyph_destroy(face, glyph);
        chrome_glyph_unsettled_generation++;
        return UI_CHROME_GLYPH_PENDING;
    }
    if (loaded) return UI_CHROME_GLYPH_LOADED;
    chrome_glyph_unsettled_generation++;
    unsigned refusals = previous >= UI_CHROME_GLYPH_REFUSED_FIRST
            && previous < UI_CHROME_GLYPH_PENDING
        ? previous - UI_CHROME_GLYPH_REFUSED_FIRST + 1u : 0u;
    return refusals + 1u >= UI_CHROME_GLYPH_REFUSED_LIMIT
        ? UI_CHROME_GLYPH_MISSING
        : (uint8_t) (UI_CHROME_GLYPH_REFUSED_FIRST + refusals);
}

static bool chrome_glyph_slot_retryable(uint8_t state)
{
    return state == 0u || state >= UI_CHROME_GLYPH_REFUSED_FIRST;
}

/* Optional glyph packs change what a chrome face covers and what an opaque
   cluster key names, so retained Unicode entries (glyphs, settled misses,
   preferred-face glyphs) hold only for the pack arrangement they were
   loaded under. The owner drops them once it changes, and bumps the epoch
   that keys the cached chrome bars and media rasters; off the owner they
   are not trusted until it has. */
static bool chrome_unicode_cache_current(void)
{
    uint64_t generation = font_optional_glyph_generation();
    if (chrome_font_cache.unicode_generation == generation) return true;
    if (!chrome_glyph_load_allowed()) return false;
    for (size_t at = 0; at < UI_CHROME_UNICODE_GLYPH_LIMIT; at++) {
        UiChromeUnicodeGlyph *entry = &chrome_font_cache.unicode[at];
        if (entry->loaded == 1u)
            font_glyph_destroy(entry->face != NULL ? entry->face
                    : chrome_font_cache.faces[entry->weight],
                &entry->glyph);
        memset(entry, 0, sizeof(*entry));
    }
    /* The drop clears refused slots too, which the media ink check reads. */
    chrome_glyph_state_changed();
    chrome_font_cache.unicode_generation = generation;
    if (++chrome_font_epoch == 0) chrome_font_epoch = 1u;
    return true;
}

static uint8_t *chrome_unicode_hint(
    const FontFace *face, unsigned codepoint, size_t weight, size_t size)
{
    uint32_t key = (uint32_t) codepoint * 0x9e3779b1u
        ^ (uint32_t) (weight * 4u + size) * 0x85ebca6bu
        ^ (face != NULL ? 0xc2b2ae35u : 0u);
    return chrome_font_cache.unicode_hint[key >> 24];
}

/* Makes INDEX + 1 the set's most recent way. */
static void chrome_unicode_hint_set(uint8_t *set, size_t index)
{
    uint8_t value = (uint8_t) (index + 1u);
    if (set[0] == value) return;
    set[1] = set[0];
    set[0] = value;
}

static bool chrome_unicode_entry_is(
    const UiChromeUnicodeGlyph *entry, const FontFace *face,
    unsigned codepoint, size_t weight, size_t size)
{
    return entry->loaded != 0u && entry->face == face
        && entry->codepoint == codepoint
        && entry->weight == weight && entry->size == size;
}

/* The retained entry for a chrome-face (face NULL, by weight) or
   preferred-face glyph. A hint is only a guess, checked against the entry;
   on a miss the whole table is scanned, which also picks the LRU victim. */
static UiChromeUnicodeGlyph *chrome_unicode_find(
    const FontFace *face, unsigned codepoint, size_t weight, size_t size,
    UiChromeUnicodeGlyph **victim)
{
    uint8_t *hint = chrome_unicode_hint(face, codepoint, weight, size);
    *victim = NULL;
#ifndef __PSP__
    tilefinch_test_faults()->chrome_unicode_lookups++;
#endif
    for (size_t way = 0; way < UI_CHROME_UNICODE_HINT_WAYS; way++) {
        if (hint[way] == 0u) continue;
        UiChromeUnicodeGlyph *entry = &chrome_font_cache.unicode[hint[way] - 1u];
        if (chrome_unicode_entry_is(entry, face, codepoint, weight, size)) {
            if (way != 0u)
                chrome_unicode_hint_set(hint, (size_t) (entry - chrome_font_cache.unicode));
            return entry;
        }
    }
#ifndef __PSP__
    tilefinch_test_faults()->chrome_unicode_scans++;
#endif
    for (size_t at = 0; at < UI_CHROME_UNICODE_GLYPH_LIMIT; at++) {
        UiChromeUnicodeGlyph *entry = &chrome_font_cache.unicode[at];
        if (chrome_unicode_entry_is(entry, face, codepoint, weight, size)) {
#ifndef __PSP__
            tilefinch_test_faults()->chrome_unicode_scan_hits++;
#endif
            chrome_unicode_hint_set(hint, at);
            return entry;
        }
        if (*victim == NULL || entry->loaded == 0u
            || ((*victim)->loaded != 0u && entry->age < (*victim)->age)) {
            *victim = entry;
        }
    }
    return NULL;
}

static void chrome_unicode_remember(
    const UiChromeUnicodeGlyph *entry, size_t weight, size_t size)
{
    chrome_unicode_hint_set(
        chrome_unicode_hint(entry->face, entry->codepoint, weight, size),
        (size_t) (entry - chrome_font_cache.unicode));
}

static const FontGlyph *chrome_font_glyph(
    unsigned codepoint, int scale, bool bold, bool *known_missing)
{
    if (known_missing != NULL) *known_missing = false;
    size_t weight = bold ? 1u : 0u;
    if (chrome_font_cache.faces[weight] == NULL) return NULL;
    size_t size = scale >= 2 ? 1u : 0u;
    if (codepoint < UI_CHROME_GLYPH_FIRST
        || codepoint > UI_CHROME_GLYPH_LAST) {
        if (!chrome_unicode_cache_current()) return NULL;
        UiChromeUnicodeGlyph *victim = NULL;
        UiChromeUnicodeGlyph *entry = chrome_unicode_find(
            NULL, codepoint, weight, size, &victim);
        if (entry != NULL) {
            entry->age = ++chrome_font_cache.unicode_clock;
            if (chrome_glyph_slot_retryable(entry->loaded)
                && chrome_glyph_load_allowed())
                entry->loaded = chrome_glyph_load(
                    weight, codepoint, size == 0u ? 11 : 15,
                    &entry->glyph, entry->loaded);
            if (entry->loaded != 1u) {
                if (known_missing != NULL) *known_missing = true;
                return NULL;
            }
            return &entry->glyph;
        }
        if (victim == NULL || !chrome_glyph_load_allowed()) return NULL;
        if (victim->loaded == 1u)
            font_glyph_destroy(
                chrome_font_cache.faces[victim->weight], &victim->glyph);
        memset(victim, 0, sizeof(*victim));
        victim->codepoint = codepoint;
        victim->weight = (uint8_t) weight;
        victim->size = (uint8_t) size;
        victim->age = ++chrome_font_cache.unicode_clock;
        chrome_unicode_remember(victim, weight, size);
        int pixel_height = size == 0u ? 11 : 15;
        victim->loaded = chrome_glyph_load(
            weight, codepoint, pixel_height, &victim->glyph, 0u);
        if (victim->loaded != 1u) {
            if (known_missing != NULL) *known_missing = true;
            return NULL;
        }
        return &victim->glyph;
    }
    size_t at = (size_t) (codepoint - UI_CHROME_GLYPH_FIRST);
    uint8_t *state = &chrome_font_cache.loaded[weight][size][at];
    if (chrome_glyph_slot_retryable(*state)) {
        /* An off-owner miss draws the built-in bitmap for this tick; the
           owner loads the glyph on its next frame. */
        if (!chrome_glyph_load_allowed()) return NULL;
        /* Compact chrome is viewed on a physical 4.3-inch panel. One extra
           pixel materially improves it without changing panel geometry. */
        int pixel_height = size == 0u ? 11 : 15;
        *state = chrome_glyph_load(
            weight, codepoint, pixel_height,
            &chrome_font_cache.glyphs[weight][size][at], *state);
    }
    if (*state != UI_CHROME_GLYPH_LOADED) {
        if (known_missing != NULL) *known_missing = true;
        return NULL;
    }
    return &chrome_font_cache.glyphs[weight][size][at];
}

/* A glyph from a preferred (non-chrome) face, retained in the same LRU.
   Only the owning thread rasterizes; the caller draws the fallback on a
   miss elsewhere. Entries are dropped when the preferred face changes. */
static const FontGlyph *preferred_face_glyph(const FontFace *face,
                                             unsigned codepoint, int scale)
{
    if (face == NULL || !chrome_unicode_cache_current()) return NULL;
    uint8_t size = (uint8_t) (scale >= 2 ? 2 : 1);
    UiChromeUnicodeGlyph *victim = NULL;
    UiChromeUnicodeGlyph *entry = chrome_unicode_find(
        face, codepoint, 0u, size, &victim);
    if (entry != NULL) {
        entry->age = ++chrome_font_cache.unicode_clock;
        return entry->loaded == 1u ? &entry->glyph : NULL;
    }
    if (victim == NULL || !chrome_glyph_load_allowed()) return NULL;
    if (victim->loaded == 1u) font_glyph_destroy(face, &victim->glyph);
    memset(victim, 0, sizeof(*victim));
    chrome_glyph_state_changed();
    victim->face = face;
    victim->codepoint = codepoint;
    victim->size = size;
    victim->age = ++chrome_font_cache.unicode_clock;
    chrome_unicode_remember(victim, 0u, size);
    victim->loaded = font_face_has_codepoint(face, codepoint)
            && font_glyph_load(face, codepoint, 7 * scale, false,
                               &victim->glyph)
        ? 1u : 2u;
    return victim->loaded == 1u ? &victim->glyph : NULL;
}

/* Forget every preferred-face glyph; the face may be about to go away. */
static void preferred_face_glyphs_clear(void)
{
    for (size_t at = 0; at < UI_CHROME_UNICODE_GLYPH_LIMIT; at++) {
        UiChromeUnicodeGlyph *entry = &chrome_font_cache.unicode[at];
        if (entry->loaded == 0u || entry->face == NULL) continue;
        if (entry->loaded == 1u) font_glyph_destroy(entry->face, &entry->glyph);
        memset(entry, 0, sizeof(*entry));
        chrome_glyph_state_changed();
    }
}

static size_t utf8_character_count(const char *text, size_t bytes)
{
    /* Chrome labels are overwhelmingly ASCII. Preserve the decoder's exact
       malformed-UTF-8 behavior for every non-ASCII string, but avoid walking
       the font decoder for the ordinary one-byte case. */
    bool ascii = true;
    for (size_t at = 0; at < bytes; at++) {
        if ((unsigned char) text[at] >= 0x80u) {
            ascii = false;
            break;
        }
    }
    if (ascii) return bytes;
    size_t characters = 0;
    for (size_t at = 0; at < bytes;) {
        unsigned codepoint = 0;
        size_t used = font_utf8_next(text + at, bytes - at, &codepoint);
        if (used == 0) break;
        at += used;
        characters++;
    }
    return characters;
}

/* Indic vowel/conjunct clusters and accented capitals are pre-shaped in optional packs. Measurement
   and painting must consume the same longest sequence instead of separating
   its marks into unrelated character cells. Ordinary labels stay unchanged. */
static size_t ui_text_next_glyph(const char *text, size_t bytes,
                                 unsigned *codepoint, size_t *characters)
{
    size_t used = font_utf8_next(text, bytes, codepoint);
    if (characters) *characters = used ? 1u : 0u;
    if (used && ((*codepoint >= 0x0900u && *codepoint <= 0x09ffu)
        || (*codepoint >= 0xa8e0u && *codepoint <= 0xa8ffu)
        /* A capital and its accent (U+0300-036F). */
        || (*codepoint >= 'A' && *codepoint <= 0x052fu && used < bytes
            && ((unsigned char) text[used] & 0xfeu) == 0xccu))) {
        size_t matched = 0;
        unsigned key;
        if (font_optional_glyph_match_sequence(text, bytes, &matched, &key)) {
            if (characters) *characters = utf8_character_count(text, matched);
            *codepoint = key;
            return matched;
        }
    }
    return used;
}

/*
 * Truncation ellipsis metrics. The dots belong to whichever face is
 * drawing the run: builtin dots advanced a flat 6 * scale span ~36px at
 * scale 2 and read as three separate periods, and on the scale-1 grid
 * they sit above the proportional face's baseline, so an ellipsis floated
 * mid-height beside a real period. Returns the per-dot advance and hands
 * back the glyph when the chrome face can serve it.
 */
static int ui_ellipsis_advance(int scale, bool bold, const FontGlyph **dot)
{
    bool missing = false;
    const FontGlyph *glyph = chrome_font_glyph('.', scale, bold, &missing);
    if (dot != NULL) *dot = glyph;
    if (glyph != NULL && glyph->advance > 0) return glyph->advance;
    return 6 * scale;
}

/* Steps to the next glyph of a run. A pre-base vowel draws ahead of its
   cluster and is skipped on arrival. */
static size_t ui_text_walk_glyph(
    const char *text, size_t bytes, size_t *byte_at, size_t *prebase_skip,
    unsigned *codepoint, size_t *consumed)
{
    if (*byte_at == *prebase_skip) {
        *prebase_skip = SIZE_MAX;
        *byte_at += 3u;
        if (*byte_at >= bytes) return 0;
    }
    size_t vowel = (unsigned char) text[*byte_at] == 0xe0u
            && *prebase_skip == SIZE_MAX
        ? font_indic_prebase_vowel(text + *byte_at, bytes - *byte_at) : 0;
    size_t used = ui_text_next_glyph(
        text + *byte_at + vowel, bytes - *byte_at - vowel,
        codepoint, consumed);
    if (used == 0) return 0;
    if (vowel != 0) *prebase_skip = *byte_at + vowel;
    else *byte_at += used;
    return used;
}

/* The tallest chrome glyph box, and so the farthest one can reach below its
   baseline. Only a run this close to the bottom edge is measured. */
#define UI_TEXT_TALLEST_GLYPH 16

/* Controller outlines are built into chrome and need no optional glyphs. */
#define UI_TRIANGLE_SYMBOL "\xe2\x96\xb3"

static int ui_button_symbol_side(unsigned codepoint, int scale)
{
    /* Give the open Triangle an extra pixel; the closed Square has more ink. */
    if (codepoint == 0x25b3u) return scale >= 2 ? 13 : 9;
    return codepoint == 0x25a1u ? (scale >= 2 ? 12 : 8) : 0;
}

static inline void draw_triangle_edge_pixel(uint16_t *pixels, int width, int x,
                                            uint16_t color, unsigned coverage)
{
    if ((unsigned) x < (unsigned) width)
        pixels[x] = blend565(color, pixels[x], coverage);
}

static void draw_triangle_outline(uint16_t *pixels, int width, int height, int stride,
                                  int x, int y, int side, uint16_t color)
{
    fill_rect(pixels, width, height, stride, (UiRect) {x, y + side - 1, side, 1}, color, 4);
    int center = ui_mirrored((UiRect) {x, y, side, side}).x + side / 2;
    /* Each diagonal advances half a pixel per row. Split its coverage
       between the two neighboring pixels, leaving the flat base crisp. */
    for (int row = 0; row < side - 1; row++) {
        if ((unsigned) (y + row) >= (unsigned) height) continue;
        uint16_t *line = pixels + (size_t) (y + row) * (size_t) stride;
        if (row == 0) {
            draw_triangle_edge_pixel(line, width, center, color, 6);
            continue;
        }
        int reach = row / 2;
        unsigned outer = (row & 1) != 0 ? 6u : 2u;
        unsigned inner = UI_BLEND_PARTS - outer;
        draw_triangle_edge_pixel(line, width, center - reach, color,
                                 reach != 0 ? inner : 2u * inner);
        if (reach != 0)
            draw_triangle_edge_pixel(line, width, center + reach, color, inner);
        draw_triangle_edge_pixel(line, width, center - reach - 1, color, outer);
        draw_triangle_edge_pixel(line, width, center + reach + 1, color, outer);
    }
}

/*
 * How far a run must rise for every glyph box to stay on the surface. A pack
 * with baseline metrics keeps its descent in the cell, reaching lower than the
 * rows laid out for the built-in face. The whole run rises, so it keeps one
 * baseline and does not depend on which letters it holds. ASCII comes from the
 * built-in face, whose rows already fit.
 */
static TILEFINCH_OUT_OF_LINE int ui_text_bottom_lift(
    const char *text, size_t bytes, size_t visible,
    int baseline, int height, int scale, bool bold)
{
    size_t scan = 0;
    while (scan < bytes && (unsigned char) text[scan] < 0x80u) scan++;
    if (scan == bytes) return 0;
    int bottom = height;
    size_t byte_at = 0, prebase_skip = SIZE_MAX;
    for (size_t at = 0; at < visible && byte_at < bytes;) {
        unsigned codepoint = 0;
        size_t consumed = 0;
        if (ui_text_walk_glyph(text, bytes, &byte_at, &prebase_skip,
                               &codepoint, &consumed) == 0
            || consumed > visible - at) break;
        at += consumed;
        if (ui_button_symbol_side(codepoint, scale) != 0) continue;
        const FontGlyph *glyph = chrome_font_glyph(codepoint, scale, bold, NULL);
        if (glyph != NULL && baseline + glyph->y_offset + glyph->height > bottom)
            bottom = baseline + glyph->y_offset + glyph->height;
    }
    return bottom - height;
}

static int draw_text_physical(
    uint16_t *pixels, int width, int height, int stride,
    int x, int y, const char *text, size_t maximum_characters,
    int maximum_x, uint16_t color, int scale, const FontFace *font,
    bool chrome_bold)
{
    if (text == NULL) return x;
    int baseline_offset = scale >= 2 ? 13 : 10;
    const FontGlyph *dot = NULL;
    int dot_advance = ui_ellipsis_advance(scale, chrome_bold, &dot);
    int ellipsis_reserve = 3 * dot_advance;
    size_t bytes = strlen(text);
    size_t characters = utf8_character_count(text, bytes);
    bool ellipsis = characters > maximum_characters;
    size_t visible = characters < maximum_characters
        ? characters : maximum_characters;
    if (ellipsis && visible > 3u) visible -= 3u;
    if (y > height - baseline_offset - UI_TEXT_TALLEST_GLYPH)
        y -= ui_text_bottom_lift(text, bytes, visible, y + baseline_offset,
                                 height, scale, chrome_bold);
    /* A refused/off-owner glyph can share a line with retained font ink.
       Anchor the built-in 5x7 replacement to that same baseline. Before a
       font is bound, keep the boot bitmap's original top-based geometry. */
    int bitmap_y = y + ((font != NULL
        || chrome_font_cache.faces[chrome_bold ? 1u : 0u] != NULL)
        ? baseline_offset - 7 * scale : 0);
#ifdef TILEFINCH_UI_TEXT_OBSERVER
    const int original_x = x;
    int ink_left = x, ink_right = x, ink_top = y, ink_bottom = y;
    bool missing_glyph = false;
#endif
    size_t byte_at = 0;
    size_t prebase_skip = SIZE_MAX;
    for (size_t at = 0; at < visible && byte_at < bytes;) {
        unsigned codepoint = 0;
        size_t consumed = 0;
        if (ui_text_walk_glyph(text, bytes, &byte_at, &prebase_skip,
                               &codepoint, &consumed) == 0) break;
        if (consumed > visible - at) { ellipsis = true; break; }
        at += consumed;
        const FontGlyph *glyph = NULL;
        /* Always prefer the retained chrome cache for ASCII and any Unicode
           glyph it can serve. A preferred face is a fallback, not a reason
           to bypass the cache: doing so made ASCII media titles such as
           "Retrying at 240p" fall back to the blocky boot bitmap. */
        int symbol_side = ui_button_symbol_side(codepoint, scale);
        if (symbol_side == 0) {
            glyph = chrome_font_glyph(codepoint, scale, chrome_bold, NULL);
            if (glyph == NULL && font != NULL)
                glyph = preferred_face_glyph(font, codepoint, scale);
        }
        int advance = symbol_side != 0 ? symbol_side + 2
            : glyph != NULL ? glyph->advance : 6 * scale;
        if (advance < 0) advance = 0;
        bool more = byte_at < bytes;
        int limit = maximum_x - (more ? ellipsis_reserve : 0);
        if (x > limit - advance) {
            ellipsis = true;
            break;
        }
        if (symbol_side != 0) {
            /* Enlarge the Triangle around the original visual center. */
            int symbol_y = y + (codepoint == 0x25b3u ? 1 : 2);
            if (codepoint == 0x25a1u)
                outline_rect(pixels, width, height, stride,
                             (UiRect) {x, symbol_y, symbol_side, symbol_side}, color, 1);
            else
                draw_triangle_outline(pixels, width, height, stride,
                                      x, symbol_y, symbol_side, color);
#ifdef TILEFINCH_UI_TEXT_OBSERVER
            if (x + symbol_side > ink_right) ink_right = x + symbol_side;
            if (symbol_y + symbol_side > ink_bottom) ink_bottom = symbol_y + symbol_side;
#endif
        } else if (glyph != NULL) {
            int baseline = y + baseline_offset;
#ifdef TILEFINCH_UI_TEXT_OBSERVER
            if (x + glyph->x_offset < ink_left) ink_left = x + glyph->x_offset;
            if (x + glyph->x_offset + glyph->width > ink_right)
                ink_right = x + glyph->x_offset + glyph->width;
            if (baseline + glyph->y_offset < ink_top) ink_top = baseline + glyph->y_offset;
            if (baseline + glyph->y_offset + glyph->height > ink_bottom)
                ink_bottom = baseline + glyph->y_offset + glyph->height;
#endif
            draw_font_glyph(pixels, width, height, stride, x,
                            baseline, glyph, color);
        } else if (codepoint <= 0x7fu) {
#ifdef TILEFINCH_UI_TEXT_OBSERVER
            if (x + 5 * scale > ink_right) ink_right = x + 5 * scale;
            if (bitmap_y < ink_top) ink_top = bitmap_y;
            if (bitmap_y + 7 * scale > ink_bottom) ink_bottom = bitmap_y + 7 * scale;
#endif
            draw_character(pixels, width, height, stride, x, bitmap_y,
                           (char) codepoint, color, scale);
        } else {
#ifdef TILEFINCH_UI_TEXT_OBSERVER
            missing_glyph = true;
#endif
            /*
             * Browser chrome deliberately uses the tiny built-in face so it
             * remains available before page fonts are loaded. Map common
             * Unicode punctuation to its readable ASCII equivalent instead
             * of drawing the generic '?' tile. Page titles commonly contain
             * U+2013 between the article and site name.
             */
            char fallback = '\0';
            switch (codepoint) {
                case 0x00a0: fallback = ' '; break;
                case 0x2010:
                case 0x2011:
                case 0x2012:
                case 0x2013:
                case 0x2014:
                case 0x2212: fallback = '-'; break;
                case 0x2018:
                case 0x2019: fallback = '\''; break;
                case 0x201c:
                case 0x201d: fallback = '"'; break;
                case 0x2022:
                case 0x00b7: fallback = '.'; break;
                default: break;
            }
            if (fallback != '\0') {
                draw_character(pixels, width, height, stride, x, bitmap_y,
                               fallback, color, scale);
            } else if (codepoint == 0x2026) {
                draw_character(pixels, width, height, stride, x, bitmap_y,
                               '.', color, scale);
            } else {
                draw_unicode_fallback(pixels, width, height, stride,
                                      x, bitmap_y, color, scale);
            }
        }
        x += advance;
    }
    if (ellipsis) {
        for (int at = 0; at < 3 && x <= maximum_x - dot_advance; at++) {
            if (dot != NULL) {
                draw_font_glyph(pixels, width, height, stride, x,
                                y + baseline_offset, dot, color);
            } else {
                draw_character(pixels, width, height, stride, x, bitmap_y, '.',
                               color, scale);
            }
            x += dot_advance;
        }
    }
#ifdef TILEFINCH_UI_TEXT_OBSERVER
    if (height > 0)
        TILEFINCH_UI_TEXT_OBSERVER(text, original_x, y, x, maximum_x,
            ink_left, ink_top, ink_right, ink_bottom, ellipsis, missing_glyph);
#endif
    return x;
}

/* How far a run drawn from x would advance, cut as it would be cut. The
   painter itself measures on an empty surface, so the two cannot differ. */
static int ui_text_drawn_width(
    const char *text, size_t maximum_characters, int x, int maximum_x,
    int scale, const FontFace *font, bool bold)
{
    return draw_text_physical(NULL, 0, 0, 0, x, INT_MIN / 4, text,
                               maximum_characters, maximum_x, 0, scale,
                               font, bold) - x;
}

/*
 * Draws a run that starts at x and may reach maximum_x. In a mirrored panel
 * the run starts at the mirror of x and ends toward the left, its glyphs in
 * their own order; a lone chevron turns to point the panel's way. Returns
 * where the run ends, in the caller's coordinates.
 */
static int draw_text_with_font(
    uint16_t *pixels, int width, int height, int stride,
    int x, int y, const char *text, size_t maximum_characters,
    int maximum_x, uint16_t color, int scale, const FontFace *font,
    bool chrome_bold)
{
    int axis = ui_mirror_axis;
    if (axis == 0 || text == NULL)
        return draw_text_physical(pixels, width, height, stride, x, y, text,
                                  maximum_characters, maximum_x, color, scale,
                                  font, chrome_bold);
    if ((text[0] == '>' || text[0] == '<') && text[1] == '\0')
        text = text[0] == '>' ? "<" : ">";
    int drawn = ui_text_drawn_width(text, maximum_characters, x, maximum_x,
                                    scale, font, chrome_bold);
    int left = axis - x - drawn;
    ui_mirror_axis = 0;
    draw_text_physical(pixels, width, height, stride, left, y, text,
                       maximum_characters, left + (maximum_x - x), color,
                       scale, font, chrome_bold);
    ui_mirror_axis = axis;
    return x + drawn;
}

static int draw_text(uint16_t *pixels, int width, int height, int stride,
                     int x, int y, const char *text, size_t maximum_characters,
                     uint16_t color, int scale)
{
    return draw_text_with_font(
        pixels, width, height, stride, x, y, text, maximum_characters,
        0x3fffffff, color, scale, NULL, false);
}

static int draw_text_bold(
    uint16_t *pixels, int width, int height, int stride,
    int x, int y, const char *text, size_t maximum_characters,
    uint16_t color, int scale)
{
    return draw_text_with_font(
        pixels, width, height, stride, x, y, text, maximum_characters,
        0x3fffffff, color, scale, NULL, true);
}

/*
 * Page text (a title, a host, a track name) reads from its own start edge,
 * whichever way the panel around it runs: a right-to-left row against the
 * right of the space x..maximum_x is given, a left-to-right one against its
 * left, in screen terms, so a mirrored panel moves the space but not the
 * text's side of it. Text is in display order. A right-to-left row too wide
 * for its space loses its left end, which is where it ends, behind three
 * dots, unless `cut_start` is false because it was cut to the space already.
 */
static int draw_directional_text(
    uint16_t *pixels, int width, int height, int stride,
    int x, int y, const char *text, size_t maximum_characters,
    int maximum_x, int limit, bool right_to_left, bool cut_start,
    uint16_t color, int scale, const FontFace *font, bool bold)
{
    int axis = ui_mirror_axis;
    int left = axis != 0 ? axis - maximum_x : x;
    int right = axis != 0 ? axis - x : maximum_x;
    int drawn = 0;
    if (right_to_left) {
        drawn = ui_text_drawn_width(text, maximum_characters, 0, INT_MAX / 4,
                                    scale, font, bold);
        if (drawn <= right - left || !cut_start) {
            left = right - drawn > left ? right - drawn : left;
            limit = INT_MAX / 4;
        } else {
            /* Keep the longest end that fits beside the dots. */
            int dots = 3 * ui_ellipsis_advance(scale, bold, NULL);
            size_t bytes = strlen(text), at = 0;
            while (at < bytes && drawn > right - left - dots) {
                unsigned codepoint = 0;
                size_t used = ui_text_next_glyph(text + at, bytes - at,
                                                 &codepoint, NULL);
                if (used == 0) break;
                at += used;
                drawn = ui_text_drawn_width(text + at, maximum_characters, 0,
                                            INT_MAX / 4, scale, font, bold);
            }
            ui_mirror_axis = 0;
            draw_text_physical(pixels, width, height, stride,
                               right - drawn - dots, y, "...", 3u,
                               INT_MAX / 4, color, scale, font, bold);
            ui_mirror_axis = axis;
            text += at;
            left = right - drawn;
            limit = INT_MAX / 4;
        }
    } else if (limit < INT_MAX / 4) {
        limit = left + (limit - x);
    }
    ui_mirror_axis = 0;
    int end = draw_text_physical(pixels, width, height, stride, left, y, text,
                                 maximum_characters, limit, color, scale,
                                 font, bold);
    ui_mirror_axis = axis;
    return axis != 0 ? axis - left : end;
}

enum { UI_PAGE_TEXT_BYTES = 256 };

/* A player menu row that psp_ui_media_prepare_row_text put in display order
   and found to read right to left starts with RIGHT-TO-LEFT MARK. */
static const char ui_row_right_to_left_mark[] = "\xe2\x80\x8f";

/* A player menu row (a track, chapter or queue title), cut to its space now,
   with the packs attached now, from the end it reads to. */
static int draw_media_row_text(
    uint16_t *pixels, int width, int height, int stride, int x, int y,
    const char *text, size_t maximum_characters, int maximum_x,
    uint16_t color, const FontFace *font)
{
    size_t mark = sizeof(ui_row_right_to_left_mark) - 1u;
    bool right_to_left = strncmp(text, ui_row_right_to_left_mark, mark) == 0;
    /* Counting characters would cut a right-to-left row at its start. */
    return draw_directional_text(
        pixels, width, height, stride, x, y,
        right_to_left ? text + mark : text,
        right_to_left ? UI_PAGE_TEXT_BYTES : maximum_characters, maximum_x,
        maximum_x, right_to_left, true, color, 1, font, false);
}

/*
 * Page-supplied text in the chrome (the title of a page, tab, bookmark or
 * suggestion) on one row, in display order: right-to-left runs reversed and
 * shaped, cut on the side the text ends, and set against the side it starts
 * (draw_directional_text). Catalog strings are stored already shaped and
 * must not come here, or they would be reversed twice. Left-to-right text
 * in an unmirrored panel draws exactly as draw_text_with_font would.
 */
static const char *ui_page_text_visual(const char *text, int maximum_width,
                                       int scale, const FontFace *font,
                                       bool bold, bool *right_to_left);
/* As ui_page_text_visual; a file name too wide for its space is cut inside
   its stem, keeping its extension (ui_file_name_cut). */
static const char *ui_page_text_shown(const char *text, int maximum_width,
                                      int scale, const FontFace *font,
                                      bool bold, bool file_name,
                                      bool *right_to_left);

static int draw_page_text(
    uint16_t *pixels, int width, int height, int stride,
    int x, int y, const char *text, size_t maximum_characters,
    int maximum_x, uint16_t color, int scale, const FontFace *font,
    bool bold)
{
    bool right_to_left = false;
    const char *shown = ui_page_text_visual(text, maximum_x - x, scale, font,
                                            bold, &right_to_left);
    /* Text put in display order is already cut to the width, dots
       included: the painter must not cut it again, which would take the
       wrong end of a right-to-left row. */
    return draw_directional_text(
        pixels, width, height, stride, x, y, shown,
        shown == text ? maximum_characters : UI_PAGE_TEXT_BYTES, maximum_x,
        shown == text ? maximum_x
                      : maximum_x + 3 * ui_ellipsis_advance(scale, bold, NULL),
        right_to_left, false, color, scale, font, bold);
}

/*
 * A file name, or a path to one, is page text too: it starts from its own
 * first strong side whatever the interface language, and one too wide for
 * its space keeps its extension (".mp4"), which says what the file is, and
 * gives up the end of its stem instead.
 */
static int draw_file_name_text(
    uint16_t *pixels, int width, int height, int stride, int x, int y,
    const char *name, int maximum_x, uint16_t color, int scale, bool bold)
{
    bool right_to_left = false;
    const char *shown = ui_page_text_shown(name, maximum_x - x, scale, NULL,
                                           bold, true, &right_to_left);
    /* A cut name holds its own dots; a whole one must not lose its last
       glyphs to the painter's room for dots. */
    bool whole = shown != name
        || ui_text_drawn_width(name, UI_PAGE_TEXT_BYTES, 0, INT_MAX / 4,
                               scale, NULL, bold) <= maximum_x - x;
    return draw_directional_text(
        pixels, width, height, stride, x, y, shown, UI_PAGE_TEXT_BYTES,
        maximum_x,
        whole ? maximum_x + 3 * ui_ellipsis_advance(scale, bold, NULL)
              : maximum_x,
        right_to_left, false, color, scale, NULL, bold);
}

/* The advance the chrome painter gives one glyph (or opaque cluster key). */
static int chrome_glyph_advance(unsigned codepoint, int scale, bool bold)
{
    int symbol_side = ui_button_symbol_side(codepoint, scale);
    if (symbol_side != 0) return symbol_side + 2;
    bool known_missing = false;
    const FontGlyph *glyph = chrome_font_glyph(
        codepoint, scale, bold, &known_missing);
    int advance = glyph != NULL ? glyph->advance : 6 * scale;
    return advance > 0 ? advance : 0;
}

static int chrome_text_width_bytes(
    const char *text, size_t maximum_bytes, int scale, bool bold)
{
    if (text == NULL) return 0;
    size_t bytes = strlen(text);
    if (bytes > maximum_bytes) bytes = maximum_bytes;
    int width = 0;
    for (size_t at = 0; at < bytes;) {
        unsigned codepoint = 0;
        size_t used = ui_text_next_glyph(text + at, bytes - at, &codepoint, NULL);
        if (used == 0 || at + used > bytes) break;
        at += used;
        width += chrome_glyph_advance(codepoint, scale, bold);
    }
    return width;
}

/* Native labels are bounded catalog strings, not page titles. Measure in
   pixels, using compact chrome only when necessary; never abbreviate a label
   merely because its translation contains more characters than English. */
static int draw_fitted_ui_text(
    uint16_t *pixels, int width, int height, int stride, int x, int y,
    const char *text, int right, uint16_t color, int scale, bool bold)
{
    if (scale > 1 && chrome_text_width_bytes(text, strlen(text), scale, bold) > right - x)
        scale = 1;
    bool fits = chrome_text_width_bytes(text, strlen(text), scale, bold) <= right - x;
    return draw_text_with_font(pixels, width, height, stride, x, y, text,
        TILEFINCH_UI_TRANSLATION_BYTES,
        right + (fits ? 3 * ui_ellipsis_advance(scale, bold, NULL) : 0),
        color, scale, NULL, bold);
}

/* A file name where a catalog label would stand: compact chrome when it is
   too wide at the larger scale, as for draw_fitted_ui_text. */
static int draw_fitted_file_name(
    uint16_t *pixels, int width, int height, int stride, int x, int y,
    const char *name, int right, uint16_t color, int scale, bool bold)
{
    if (scale > 1
        && chrome_text_width_bytes(name, strlen(name), scale, bold) > right - x)
        scale = 1;
    return draw_file_name_text(pixels, width, height, stride, x, y, name,
                               right, color, scale, bold);
}

/*
 * A hint reworded after its catalog shipped. The published catalogs are
 * immutable, so a language that translated the earlier wording keeps that
 * translation until a catalog carries the new key; English, and a language
 * that had neither, read the new wording.
 */
static const char *ui_text_or_legacy(const char *english, const char *legacy)
{
    const char *text = tilefinch_ui_text(english);
    if (text != english) return text;
    const char *earlier = tilefinch_ui_text(legacy);
    return earlier != legacy ? earlier : english;
}

/*
 * The hint bar's name for the focused element. A provider label may join a
 * catalog action to a name it does not translate ("Play from here: Episode
 * 1"); the action half still needs its pre-shaped display form.
 */
static const char *ui_focus_label_display(const char *label, char *buffer,
                                          size_t capacity)
{
    const char *display = tilefinch_ui_display_name(label);
    const char *separator = strstr(label, ": ");
    char action[64];
    if (display != label || separator == NULL || separator == label
        || (size_t) (separator - label) >= sizeof(action)) return display;
    memcpy(action, label, (size_t) (separator - label));
    action[separator - label] = '\0';
    const char *shaped = tilefinch_ui_display_name(action);
    if (shaped == action) return label;
    snprintf(buffer, capacity, "%s%s", shaped, separator);
    return buffer;
}

static void draw_ui_label_value(
    uint16_t *pixels, int width, int height, int stride, int left, int right,
    int y, const char *label, const char *value, uint16_t ink,
    uint16_t value_ink, int scale)
{
    const int gap = 10;
    size_t label_bytes = strlen(label), value_bytes = strlen(value);
    int label_width = chrome_text_width_bytes(label, label_bytes, scale, false);
    int value_width = chrome_text_width_bytes(value, value_bytes, scale, true);
    if (scale > 1 && label_width + value_width + gap > right - left) {
        scale = 1;
        value_width = chrome_text_width_bytes(value, value_bytes, scale, true);
    }
    int value_left = right - value_width;
    draw_fitted_ui_text(pixels, width, height, stride, left, y, label,
        value_left - gap, ink, scale, false);
    draw_fitted_ui_text(pixels, width, height, stride, value_left, y, value,
        right, value_ink, scale, true);
}

static void draw_ui_settings_heading(
    uint16_t *pixels, int width, int height, int stride, UiRect box,
    const char *category, uint16_t text, uint16_t accent)
{
    /* The hint row starts here. A pack's descent must rise above it, which
       the text path does at the bottom of the surface it is given. */
    int bottom = box.y + 31 < height ? box.y + 31 : height;
    const char *settings = tilefinch_ui_text("Settings");
    int left = box.x + 16, right = box.x + box.width - 16;
    int scale = 2;
    if (chrome_text_width_bytes(settings, strlen(settings), scale, true)
        + chrome_text_width_bytes(category, strlen(category), scale, true)
        + 24 > right - left) scale = 1;
    if (scale == 1
        && chrome_text_width_bytes(settings, strlen(settings), scale, true)
            + chrome_text_width_bytes(category, strlen(category), scale, true)
            + 24 > right - left) {
        /* Two compact lines fit above the existing hint/rule. Do not truncate
           the category just because the translated parent title is wider. */
        draw_fitted_ui_text(pixels, width, bottom, stride, left,
            box.y + 4, settings, right, text, 1, true);
        draw_fitted_ui_text(pixels, width, bottom, stride, left,
            box.y + 18, category, right, accent, 1, true);
        return;
    }
    int end = draw_fitted_ui_text(pixels, width, bottom, stride, left,
        box.y + 14, settings, right, text, scale, true);
    end = draw_fitted_ui_text(pixels, width, bottom, stride, end + 8,
        box.y + 14, ">", right, accent, scale, true);
    draw_fitted_ui_text(pixels, width, bottom, stride, end + 8,
        box.y + 14, category, right, accent, scale, true);
}

static int draw_text_right_aligned(
    uint16_t *pixels, int width, int height, int stride,
    int right, int y, const char *text, size_t maximum_characters,
    uint16_t color, int scale, bool bold)
{
    size_t bytes = text == NULL ? 0u : strlen(text);
    int text_width = chrome_text_width_bytes(text, bytes, scale, bold);
    int x = right - text_width;
    if (x < 0) x = 0;
    /* The run is already measured to end on `right`, so cancel out the
       helper's ellipsis reserve rather than truncating a string that fits. */
    return draw_text_with_font(
        pixels, width, height, stride, x, y, text, maximum_characters,
        right + 3 * ui_ellipsis_advance(scale, bold, NULL),
        color, scale, NULL, bold);
}

static int browser_ui_scale(const PspUiState *ui)
{
    return ui != NULL && ui->browser_ui_scale >= 2u ? 2 : 1;
}

static int browser_bottom_height(const PspUiState *ui)
{
    return browser_ui_scale(ui) == 2 ? 29 : UI_BOTTOM_HEIGHT;
}

static void copy_string(char *destination, size_t capacity,
                        const char *source);

/* The bottom bar shown alone for a focus change (focus_hint_visible). */
static bool ui_focus_hint_shown(const PspUiState *ui)
{
    return ui != NULL && !ui->chrome_visible && ui->focus_hint_visible
        && ui->screen == PSP_UI_SCREEN_PAGE && ui->focus_label_valid
        && !ui->focus_editable && !ui->page_gamepad_capture
        && !ui->page_fullscreen;
}

/* Whether the page's bottom bar covers its last rows this frame. */
static bool ui_bottom_bar_shown(const PspUiState *ui)
{
    return (ui->chrome_visible && ui->screen == PSP_UI_SCREEN_PAGE)
        || ui_focus_hint_shown(ui);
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

void psp_ui_opaque_chrome_rows(
    const PspUiState *ui, unsigned *top_rows, unsigned *bottom_rows)
{
    unsigned top = 0u, bottom = 0u;
    /* Diagnostic QR owns its full surface and bypasses browser chrome. Native
       HOME/Collections likewise do not use the page base-copy path. */
    if (ui != NULL && ui->chrome_visible
        && ui->screen != PSP_UI_SCREEN_DIAGNOSTIC_QR
        && ui->screen != PSP_UI_SCREEN_SHARE_QR
        && !psp_ui_screen_is_native_surface(ui->screen)) {
        top = UI_TOP_HEIGHT;
        if (ui->screen == PSP_UI_SCREEN_PAGE)
            bottom = (unsigned) browser_bottom_height(ui);
    } else if (ui_focus_hint_shown(ui)) {
        bottom = (unsigned) browser_bottom_height(ui);
    }
    if (top_rows != NULL) *top_rows = top;
    if (bottom_rows != NULL) *bottom_rows = bottom;
}

static void draw_chevron(uint16_t *pixels, int width, int height, int stride,
                         int center_x, int center_y, int direction,
                         uint16_t color)
{
    for (int at = -4; at <= 4; at++) {
        int distance = at < 0 ? -at : at;
        /* One pixel per row: a 45-degree ">" rather than a ")". */
        int x = center_x + direction * (2 - distance);
        put_pixel(pixels, width, height, stride, x, center_y + at, color);
        put_pixel(pixels, width, height, stride, x + direction,
                  center_y + at, color);
    }
}

static void draw_vertical_chevron(
    uint16_t *pixels, int width, int height, int stride,
    int center_x, int center_y, int direction, uint16_t color, int half)
{
    for (int at = -half; at <= half; at++) {
        int distance = at < 0 ? -at : at;
        int y = center_y + direction * (half / 2 - distance);
        put_pixel(pixels, width, height, stride, center_x + at, y, color);
        put_pixel(pixels, width, height, stride, center_x + at,
                  y + direction, color);
    }
}

static bool ui_content_blocker_site_available(const PspUiState *ui)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    return ui != NULL && content_blocker_site_from_url(ui->url, site);
}

static void draw_lock(uint16_t *pixels, int width, int height, int stride,
                      int x, int y, bool secure, uint16_t color)
{
    if (!secure) {
        outline_rect(pixels, width, height, stride,
                     (UiRect) { x, y + 4, 8, 7 }, color, 1);
        draw_text(pixels, width, height, stride, x + 2, y + 4, "!", 1,
                  color, 1);
        return;
    }
    outline_rect(pixels, width, height, stride,
                 (UiRect) { x, y + 4, 8, 7 }, color, 1);
    for (int at = 0; at < 4; at++) {
        put_pixel(pixels, width, height, stride, x + 2 + at, y + 1, color);
    }
    put_pixel(pixels, width, height, stride, x + 1, y + 2, color);
    put_pixel(pixels, width, height, stride, x + 6, y + 2, color);
    put_pixel(pixels, width, height, stride, x + 1, y + 3, color);
    put_pixel(pixels, width, height, stride, x + 6, y + 3, color);
}

/*
 * A site's host as the chrome shows it. The end of a host names its owner,
 * so a host that does not fit gives way at its start, never its end:
 * "...evil.example", not "accounts.google.com.aaaa...". Whole labels go
 * first, down to the registrable domain (eTLD+1); only a registrable
 * domain, IP address or single name too long by itself loses characters,
 * still from the left. Desktop browsers elide the address bar the same way.
 *
 * text is a host with an optional ":port", optionally after "scheme://";
 * the scheme stays when there is room, anything after the host is dropped,
 * and a leading "..." from an earlier shortening is kept. room is pixels
 * at scale/bold, or INT_MAX to bound only bytes (no glyph is looked up
 * then, so producers off the paint path may use it). Returns the shown
 * width in pixels (0 in byte mode or for an empty host), or -1 when not
 * even "..." and the last character fit.
 */
/* A shown host: wider than any row, so the room, not this, bounds it.
   The paint path may run on the 8 KiB supervisor stack; keep it small. */
enum { UI_HOST_SHOWN_BYTES = 160 };

typedef struct {
    int room;
    int scale;
    bool bold;
    size_t capacity;
} UiHostFit;

static int ui_host_fit_text(const char *text, const UiHostFit *fit, char *out)
{
    if (out == NULL || fit == NULL || fit->capacity == 0) return -1;
    out[0] = '\0';
    if (text == NULL) return -1;
    bool pixels = fit->room != INT_MAX;
    size_t prefix = 0;
    const char *separator = strstr(text, "://");
    if (separator != NULL && (size_t) (separator - text) <= 16u
        && strcspn(text, ":/?#") == (size_t) (separator - text))
        prefix = (size_t) (separator - text) + 3u;
    const char *host = text + prefix;
    bool elided = strncmp(host, "...", 3u) == 0;
    if (elided) host += 3;
    size_t authority = strcspn(host, "/?#");
    if (authority == 0) return 0;
    /* The name, without a port, decides what must stay. */
    size_t name = authority;
    if (host[0] == '[') {
        const char *close = memchr(host, ']', authority);
        if (close != NULL) name = (size_t) (close - host) + 1u;
    } else {
        const char *colon = memchr(host, ':', authority);
        if (colon != NULL) name = (size_t) (colon - host);
    }
    /* keep is where the registrable domain starts: the label before the
       longest public suffix. Suffixes are tried one by one, so a label
       DNS would refuse (one over 63 bytes) cannot hide the domain after
       it. An address or a bare suffix has none, and stays whole. */
    size_t keep = 0;
    char suffixes[254];
    if (name > 0 && name < sizeof(suffixes) && host[0] != '[') {
        memcpy(suffixes, host, name);
        suffixes[name] = '\0';
        size_t previous = SIZE_MAX;
        for (size_t at = 0; at < name;) {
            bool is_public = false;
            if (tilefinch_public_suffix_classify(suffixes + at, &is_public)
                && is_public) {
                if (previous != SIZE_MAX) keep = previous;
                break;
            }
            const char *dot = memchr(suffixes + at, '.', name - at);
            if (dot == NULL) break;
            previous = at;
            at = (size_t) (dot - suffixes) + 1u;
        }
    }
    /* Only the last capacity bytes can ever be shown. */
    size_t first = authority > fit->capacity ? authority - fit->capacity : 0;
    if (first > keep) keep = first;
    int dots_width = pixels
        ? chrome_text_width_bytes("...", 3u, fit->scale, fit->bold) : 0;
    int host_width = pixels
        ? chrome_text_width_bytes(host + first, authority - first,
                                  fit->scale, fit->bold) : 0;
    int prefix_width = pixels && prefix != 0
        ? chrome_text_width_bytes(text, prefix, fit->scale, fit->bold) : 0;
    for (int pass = 0; pass < (prefix != 0 ? 2 : 1); pass++) {
        /* The scheme stays while whole labels can make room; it goes
           before the registrable domain loses a character. */
        bool labels_only = pass == 0 && prefix != 0;
        size_t shown_prefix = pass == 0 ? prefix : 0;
        int shown_prefix_width = pass == 0 ? prefix_width : 0;
        int tail_width = host_width;
        for (size_t start = first; start < authority;) {
            bool dots = elided || start != 0;
            /* Whole labels down to the registrable domain, then single
               characters. */
            bool boundary = start == 0 || host[start - 1u] == '.';
            bool candidate = labels_only ? boundary && start <= keep
                                         : boundary || start > keep;
            size_t bytes = shown_prefix + (dots ? 3u : 0u)
                + (authority - start);
            int shown_width = shown_prefix_width
                + (dots ? dots_width : 0) + tail_width;
            if (candidate && bytes < fit->capacity
                && (!pixels || shown_width <= fit->room)) {
                memcpy(out, text, shown_prefix);
                size_t used = shown_prefix;
                if (dots) {
                    memcpy(out + used, "...", 3u);
                    used += 3u;
                }
                memcpy(out + used, host + start, authority - start);
                out[used + authority - start] = '\0';
                return pixels ? shown_width : 0;
            }
            unsigned codepoint = 0;
            size_t used = ui_text_next_glyph(host + start, authority - start,
                                             &codepoint, NULL);
            if (used == 0) break;
            if (pixels)
                tail_width -= chrome_glyph_advance(codepoint, fit->scale,
                                                   fit->bold);
            start += used;
        }
    }
    return -1;
}

void psp_ui_host_label(const char *text, char *output, size_t capacity)
{
    if (output == NULL || capacity == 0) return;
    UiHostFit fit = {INT_MAX, 1, false, capacity};
    if (ui_host_fit_text(text, &fit, output) < 0) output[0] = '\0';
}

/* Draws a host (see ui_host_fit_text) from x within right. The painter
   never cuts the fitted text again, so its end is always on screen. */
static int draw_host_text(
    uint16_t *pixels, int width, int height, int stride, int x, int y,
    const char *host, int right, uint16_t color, int scale, bool bold)
{
    char shown[UI_HOST_SHOWN_BYTES];
    UiHostFit fit = {right - x, scale, bold, sizeof(shown)};
    bool fits = ui_host_fit_text(host, &fit, shown) >= 0;
    if (!fits) copy_string(shown, sizeof(shown), "...");
    /* A host reads left to right, in a mirrored panel too. */
    return draw_directional_text(
        pixels, width, height, stride, x, y, shown, sizeof(shown), right,
        right + (fits ? 3 * ui_ellipsis_advance(scale, bold, NULL) : 0),
        false, false, color, scale, NULL, bold);
}

/* Draws a saved page's address from x within right. An http(s) address
   whose host and the ellipsis fit is cut at its right, in its path; one
   whose host does not fit is drawn as its host alone (draw_host_text), so
   the registrable domain is never the part that gives way. Anything else
   (tilefinch:, data:, a title) is cut at its right as before. */
static int draw_url_text(
    uint16_t *pixels, int width, int height, int stride, int x, int y,
    const char *url, size_t characters, int right, uint16_t color,
    int scale, bool bold)
{
    if (url == NULL) url = "";
    size_t prefix = strncmp(url, "https://", 8u) == 0 ? 8u
        : (strncmp(url, "http://", 7u) == 0 ? 7u : 0u);
    if (prefix != 0) {
        /* Only pixels bound an address: a character cap could keep a
           host's start and drop its end. */
        size_t length = strlen(url);
        size_t authority = prefix + strcspn(url + prefix, "/?#");
        int room = right - x;
        if (chrome_text_width_bytes(url, length, scale, bold) > room
            && chrome_text_width_bytes(url, authority, scale, bold)
                       + 3 * ui_ellipsis_advance(scale, bold, NULL) > room)
            return draw_host_text(pixels, width, height, stride, x, y, url,
                                  right, color, scale, bold);
        characters = length;
    }
    return draw_directional_text(pixels, width, height, stride, x, y, url,
                                 characters, right, right, false, false,
                                 color, scale, NULL, bold);
}

/* The address field's two lines. Returns whether domain is the page's
   host and port, which is drawn with draw_host_text so it keeps its end;
   otherwise it is the title or Tilefinch's own name. */
static bool ui_url_presentation(
    const PspUiState *ui, char *domain, size_t domain_capacity,
    char *detail, size_t detail_capacity)
{
    if (domain == NULL || domain_capacity == 0
        || detail == NULL || detail_capacity == 0) return false;
    domain[0] = '\0';
    detail[0] = '\0';
    const char *url = ui == NULL ? NULL : ui->url;
    if (url == NULL || url[0] == '\0') {
        copy_string(domain, domain_capacity, ui == NULL ? "" : ui->title);
        return false;
    }
    const char *at = url;
    if (strncmp(at, "https://", 8u) == 0) at += 8;
    else if (strncmp(at, "http://", 7u) == 0) at += 7;
    else if (strncmp(at, "tilefinch://", 12u) == 0) {
        copy_string(domain, domain_capacity, "Tilefinch");
        /* The second line is page text: a placeholder is the catalog's
           logical text. */
        if (strcmp(url, "tilefinch://home") == 0
            || strcmp(url, "tilefinch://home/") == 0)
            copy_string(detail, detail_capacity,
                        tilefinch_ui_logical_text("Home"));
        else
            copy_string(detail, detail_capacity,
                        ui->title[0] == '\0'
                            ? tilefinch_ui_logical_text("Page") : ui->title);
        return false;
    }
    const char *end = at;
    while (*end != '\0' && *end != '/' && *end != '?' && *end != '#')
        end++;
    psp_ui_host_label(at, domain, domain_capacity);
    if (*end != '\0') copy_string(detail, detail_capacity, end);
    else if (ui != NULL && ui->title[0] != '\0')
        copy_string(detail, detail_capacity, ui->title);
    return domain[0] != '\0';
}

static void copy_string(char *destination, size_t capacity, const char *source)
{
    if (destination == NULL || capacity == 0) return;
    int written = snprintf(
        destination, capacity, "%s", source == NULL ? "" : source);
    if (written >= (int) capacity)
        destination[tilefinch_utf8_complete_prefix(
            destination, capacity - 1u)] = '\0';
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
     * target. draw_focus() inflates the authored box by four pixels on each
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
    ui->options_group_selection = (uint8_t) ui_option_group_index(
        UI_OPTION_LANGUAGE_AND_EMOJI);
    for (size_t at = 0; at < UI_OPTIONS_ITEM_COUNT; at++)
        if (ui_option_id(at) == UI_OPTION_LANGUAGE_AND_EMOJI)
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

static size_t ui_home_row_count(const PspUiState *ui)
{
    if (ui == NULL || ui->home == NULL) return 0u;
    size_t tiles = ui->home->tile_count;
    if (tiles > PSP_UI_HOME_TILE_LIMIT) tiles = PSP_UI_HOME_TILE_LIMIT;
    size_t continues = ui->home->continue_count;
    if (continues > PSP_UI_HOME_CONTINUE_LIMIT)
        continues = PSP_UI_HOME_CONTINUE_LIMIT;
    return tiles + continues;
}

static size_t ui_collections_row_count(const PspUiState *ui)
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
    size_t rows = ui_home_row_count(ui);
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
    size_t rows = ui_collections_row_count(ui);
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
        || ui->collections_selection >= ui_collections_row_count(ui))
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
        || ui->collections_selection >= ui_collections_row_count(ui))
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

/* Row geometry is declared with the drawing code; both need the same rects. */
static UiRect ui_home_row_rect(const PspUiState *ui, size_t row);
static size_t ui_home_tile_count(const PspUiState *ui);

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
    size_t rows = ui_home_row_count(ui);
    size_t nearest = 0;
    long best = -1;
    for (size_t at = 0; at < rows; at++) {
        long distance = ui_rect_distance_squared(
            ui_home_row_rect(ui, at), x, y);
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
    size_t rows = ui_collections_row_count(ui);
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
    size_t rows = ui_home_row_count(ui);
    if (rows == 0) return 0;
    size_t tiles = ui_home_tile_count(ui);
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
    size_t rows = ui_collections_row_count(ui);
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
    size_t rows = ui_collections_row_count(ui);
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

    size_t rows = ui_home_row_count(ui);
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

/*
 * Settings > Device & storage > Site data & storage. Selection indexes the
 * selectable rows: each listed site, then the fixed rows below. Section
 * headings are drawn but never selected. The selection and confirmation
 * bytes are this screen's alone (Previous versions cannot be open with it).
 */
enum {
    UI_SITE_DATA_OFFER = 0,
    UI_SITE_DATA_SAVE_AT_EXIT,
    UI_SITE_DATA_MEMORY_CACHE,
    UI_SITE_DATA_DISK_CACHE,
    UI_SITE_DATA_COMPILED_SCRIPTS,
    UI_SITE_DATA_CLEAR_CACHE,
    UI_SITE_DATA_CLEAR_COMPILED,
    UI_SITE_DATA_CLEAR_COOKIES,
    UI_SITE_DATA_CLEAR_LOCAL,
    UI_SITE_DATA_CLEAR_SESSION,
    UI_SITE_DATA_FIXED_ROWS
};

static size_t ui_site_data_sites(const PspUiState *ui)
{
    return ui->site_storage != NULL ? ui->site_storage->count : 0u;
}

static const char *const ui_site_storage_states[4] = {
    "Ask", "Memory Stick", "RAM only", "This session"
};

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
    size_t sites = ui_site_data_sites(ui);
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
    if (site >= ui_site_data_sites(ui)) {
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
            size_t group = ui_option_group_index(
                ui_option_id(ui->options_selection));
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
            if (ui_option_id(ui->options_selection)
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
            switch (ui_option_id(ui->options_selection)) {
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
                    bool right = ui_option_id(ui->options_selection) == UI_OPTION_QUICK_RIGHT;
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
                    if (ui_content_blocker_site_available(ui)) {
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
                        && ui_content_blocker_site_available(ui)) {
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
            if (ui->cursor_x_milli > UI_CURSOR_MAX_X)
                ui->cursor_x_milli = UI_CURSOR_MAX_X;
            if (ui->cursor_y_milli < 0) ui->cursor_y_milli = 0;
            if (ui->cursor_y_milli > UI_CURSOR_MAX_Y)
                ui->cursor_y_milli = UI_CURSOR_MAX_Y;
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
                || (dy > 0 && ui->cursor_y_milli == UI_CURSOR_MAX_Y);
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
        intent.scroll_delta = analog_scroll_delta(ui, input);
        intent.scroll_settle =
            was_scrolling && ui->analog_scroll_direction == 0;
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

/*
 * One legend entry on the bottom hint bar. The accent is spent on the button
 * glyph alone; the word it names is muted, exactly as on the native
 * surfaces' hint line. The filled per-button chips (each in its own colour)
 * went with the cold era -- four saturated pills on a 21px bar were the
 * loudest thing on screen and none of the colours meant anything.
 *
 * Spacing is measured from the chrome face, never from fixed columns: a
 * word sits closer to its own glyph than to the next pair's glyph, or
 * "Open O Back" reads as "Open O" + "Back". `x` is the glyph's left edge;
 * the return value is the label's end. The label is an English catalog key
 * ("Open", "Back"), shown in the interface language; the bar keeps its
 * left-to-right geometry in every language, as the top bar does.
 */
enum {
    UI_LEGEND_INNER_GAP = PSP_THEME_SPACE_S,
    UI_LEGEND_PAIR_GAP = PSP_THEME_SPACE_XL
};

static int button_legend_width(const char *button, const char *label,
                               int scale)
{
    label = tilefinch_ui_text(label);
    int label_width = chrome_text_width_bytes(label, strlen(label), scale,
                                              false);
    return chrome_text_width_bytes(button, strlen(button), scale, false)
        + (label_width > 0 ? UI_LEGEND_INNER_GAP + label_width : 0);
}

static int draw_button_legend(uint16_t *pixels, int width, int height,
                              int stride, int x, int y, const char *button,
                              const char *label, uint16_t accent, int scale)
{
    int button_end = draw_text(pixels, width, height, stride,
                               x, y, button, 8, accent, scale);
    if (label[0] == '\0') return button_end;
    return draw_text(pixels, width, height, stride,
                     button_end + UI_LEGEND_INNER_GAP, y,
                     tilefinch_ui_text(label), TILEFINCH_UI_TRANSLATION_BYTES,
                     PSP_THEME_TEXT_MUTED, scale);
}

/* One pair of a legend row, in display order. Lower `keep` drops first
   when the measured row is wider than its space. */
typedef struct {
    const char *button;
    const char *label;
    uint8_t keep;
} UiLegendPair;

enum { UI_LEGEND_PAIR_LIMIT = 8 };

/* Which pairs of `pairs` fit between left and right at this scale. */
static void legend_row_fit(const UiLegendPair *pairs, size_t count,
                           int space, int scale, bool *shown)
{
    int total = 0;
    size_t visible = 0;
    for (size_t at = 0; at < count; at++) {
        shown[at] = true;
        total += button_legend_width(pairs[at].button, pairs[at].label,
                                     scale);
        visible++;
    }
    if (visible > 1) total += (int) (visible - 1) * UI_LEGEND_PAIR_GAP;
    while (visible > 0 && total > space) {
        size_t drop = count;
        for (size_t at = 0; at < count; at++)
            if (shown[at] && (drop == count
                              || pairs[at].keep < pairs[drop].keep))
                drop = at;
        shown[drop] = false;
        total -= button_legend_width(pairs[drop].button, pairs[drop].label,
                                     scale);
        if (--visible > 0) total -= UI_LEGEND_PAIR_GAP;
    }
}

static void draw_legend_row(uint16_t *pixels, int width, int height,
                            int stride, int left, int right, int y,
                            const UiLegendPair *pairs, size_t count,
                            uint16_t accent, int scale)
{
    bool shown[UI_LEGEND_PAIR_LIMIT];
    if (count > UI_LEGEND_PAIR_LIMIT) count = UI_LEGEND_PAIR_LIMIT;
    legend_row_fit(pairs, count, right - left, scale, shown);
    int x = left;
    for (size_t at = 0; at < count; at++) {
        if (!shown[at]) continue;
        x = draw_button_legend(pixels, width, height, stride, x, y,
                               pairs[at].button, pairs[at].label, accent,
                               scale)
            + UI_LEGEND_PAIR_GAP;
    }
}

static void draw_focus(const PspUiState *ui, uint16_t *pixels, int width,
                       int height, int stride, uint16_t accent)
{
    if (!ui->has_focus) return;
    UiRect focus = {
        ui->focus_x - 4, ui->focus_y - 4,
        ui->focus_width + 8, ui->focus_height + 8
    };
    if (focus.x + focus.width < 0 || focus.y + focus.height < 0
        || focus.x >= width || focus.y >= height) return;
    outline_rect(pixels, width, height, stride, focus,
                 PSP_THEME_GROUND, 4);
    outline_rect(pixels, width, height, stride,
                 (UiRect) {focus.x + 1, focus.y + 1,
                           focus.width - 2, focus.height - 2},
                 accent, 2);
}

static void draw_cursor(const PspUiState *ui, uint16_t *pixels, int width,
                        int height, int stride, uint16_t accent)
{
    if (!ui->analog_cursor_enabled || ui->cursor_fade == 0u
        || ui->cursor_shape == PSP_UI_CURSOR_HIDDEN) return;
    int x = ui->cursor_x_milli / 1000;
    int y = ui->cursor_y_milli / 1000;
    uint16_t shadow = PSP_THEME_GROUND;
    /* The fade is the fill's own opacity ladder: three steps between gone
       and present, no second code path and no per-pixel arithmetic beyond
       the blend the primitive already does. */
    unsigned ink = ui->cursor_fade + 1u;
    if (ui->cursor_shape == PSP_UI_CURSOR_POINTER) {
        fill_rect(pixels, width, height, stride,
                  (UiRect) {x, y, 2, 11}, shadow, ink);
        fill_rect(pixels, width, height, stride,
                  (UiRect) {x + 2, y + 2, 2, 8}, shadow, ink);
        fill_rect(pixels, width, height, stride,
                  (UiRect) {x + 4, y + 4, 2, 6}, shadow, ink);
        fill_rect(pixels, width, height, stride,
                  (UiRect) {x + 1, y + 1, 1, 9}, accent, ink);
        fill_rect(pixels, width, height, stride,
                  (UiRect) {x + 3, y + 3, 1, 7}, accent, ink);
        return;
    }
    if (ui->cursor_shape == PSP_UI_CURSOR_TEXT) {
        fill_rect(pixels, width, height, stride,
                  (UiRect) {x - 3, y - 6, 7, 2}, shadow, ink);
        fill_rect(pixels, width, height, stride,
                  (UiRect) {x - 1, y - 5, 3, 11}, shadow, ink);
        fill_rect(pixels, width, height, stride,
                  (UiRect) {x - 3, y + 5, 7, 2}, shadow, ink);
        fill_rect(pixels, width, height, stride,
                  (UiRect) {x, y - 5, 1, 11}, accent, ink);
        return;
    }
    if (ui->cursor_shape == PSP_UI_CURSOR_RESIZE_HORIZONTAL
        || ui->cursor_shape == PSP_UI_CURSOR_RESIZE_VERTICAL) {
        bool horizontal =
            ui->cursor_shape == PSP_UI_CURSOR_RESIZE_HORIZONTAL;
        fill_rect(pixels, width, height, stride,
                  horizontal ? (UiRect) {x - 6, y - 1, 13, 3}
                             : (UiRect) {x - 1, y - 6, 3, 13},
                  shadow, ink);
        fill_rect(pixels, width, height, stride,
                  horizontal ? (UiRect) {x - 5, y, 11, 1}
                             : (UiRect) {x, y - 5, 1, 11},
                  accent, ink);
        /* Arrowheads keep the resize cursor from reading as two parallel
           bars when the dark outline and accent centre line separate on a
           low-response LCD. */
        if (horizontal) {
            fill_rect(pixels, width, height, stride,
                      (UiRect) {x - 5, y - 2, 1, 5}, accent, ink);
            fill_rect(pixels, width, height, stride,
                      (UiRect) {x + 5, y - 2, 1, 5}, accent, ink);
        } else {
            fill_rect(pixels, width, height, stride,
                      (UiRect) {x - 2, y - 5, 5, 1}, accent, ink);
            fill_rect(pixels, width, height, stride,
                      (UiRect) {x - 2, y + 5, 5, 1}, accent, ink);
        }
        return;
    }
    fill_rect(pixels, width, height, stride,
              (UiRect) {x - 6, y - 1, 13, 3}, shadow, ink);
    fill_rect(pixels, width, height, stride,
              (UiRect) {x - 1, y - 6, 3, 13}, shadow, ink);
    fill_rect(pixels, width, height, stride,
              (UiRect) {x - 5, y, 11, 1}, accent, ink);
    fill_rect(pixels, width, height, stride,
              (UiRect) {x, y - 5, 1, 11}, accent, ink);
}

static void draw_scrollbar(const PspUiState *ui, uint16_t *pixels, int width,
                           int height, int stride, uint16_t accent)
{
    if (ui->maximum_scroll_y <= 0
        || ui->page_scrollbar_width == 2u) return;
    int track_top = ui->chrome_visible ? UI_TOP_HEIGHT + 4 : 4;
    int track_bottom = ui->chrome_visible
        ? height - browser_bottom_height(ui) - 4 : height - 4;
    int track_height = track_bottom - track_top;
    if (track_height < 16) return;
    int viewport_estimate = ui->maximum_scroll_y + height;
    int thumb_height = height * track_height / viewport_estimate;
    if (thumb_height < 14) thumb_height = 14;
    if (thumb_height > track_height) thumb_height = track_height;
    int travel = track_height - thumb_height;
    int thumb_y = track_top;
    if (travel > 0) {
        thumb_y += ui->scroll_y * travel / ui->maximum_scroll_y;
    }
    int track_width = ui->page_scrollbar_width == 1u ? 2 : 4;
    int thumb_width = ui->page_scrollbar_width == 1u ? 3 : 5;
    fill_round_rect(pixels, width, height, stride,
                    (UiRect) {
                        width - track_width - 2, track_top,
                        track_width, track_height
                    },
                    1, PSP_THEME_SURFACE, 2);
    fill_round_rect(pixels, width, height, stride,
                    (UiRect) {
                        width - thumb_width - 2, thumb_y,
                        thumb_width, thumb_height
                    },
                    2, accent, 4);
}

static void draw_battery_status(uint16_t *pixels, int width, int height, int stride,
                                UiRect body, uint16_t outline, uint16_t accent)
{
    int center_x = body.x + body.width / 2;
    int center_y = body.y + body.height / 2;
    outline_rect(pixels, width, height, stride, body, outline, 1);
    fill_rect(pixels, width, height, stride,
              (UiRect) {body.x + body.width, center_y - 1, 2, 3}, outline, 4);
    int fill = (body.width - 4) * (int) device_status.battery_percent / 100;
    if (fill > 0)
        fill_rect(pixels, width, height, stride,
                  (UiRect) {body.x + 2, body.y + 2, fill, body.height - 4},
                  device_status.battery_percent <= 15u ? PSP_THEME_WARN : accent, 4);
    if (device_status.charging) {
        /* Align to the battery body, not to a font's baseline or bearings. */
        fill_rect(pixels, width, height, stride,
                  (UiRect) {center_x - 2, center_y, 5, 1}, PSP_THEME_TEXT, 4);
        fill_rect(pixels, width, height, stride,
                  (UiRect) {center_x, center_y - 2, 1, 5}, PSP_THEME_TEXT, 4);
    }
}

static void draw_top_bar(const PspUiState *ui, uint16_t *pixels, int width,
                         int height, int stride, uint16_t panel,
                         uint16_t accent, uint16_t text, uint16_t muted)
{
    int scale = browser_ui_scale(ui);
    (void) panel;
    (void) text;
    fill_rect(pixels, width, height, stride,
              (UiRect) { 0, 0, width, UI_TOP_HEIGHT },
              PSP_THEME_CHROME_BAR, 4);
    /*
     * The common case is this dark bar over a light page, so the bar has to
     * hold its own edge: a LINE hairline at the content edge, not an accent
     * rule that competes with the progress band right below it.
     */
    fill_rect(pixels, width, height, stride,
              (UiRect) { 0, UI_TOP_HEIGHT - 1, width, 1 },
              PSP_THEME_LINE, 4);

    uint16_t back_color =
        ui->can_go_back ? PSP_THEME_TEXT : PSP_THEME_TEXT_FAINT;
    uint16_t forward_color =
        ui->can_go_forward ? PSP_THEME_TEXT : PSP_THEME_TEXT_FAINT;
    fill_round_rect(pixels, width, height, stride,
                    (UiRect) { 7, 7, 25, 25 }, PSP_THEME_RADIUS_CHIP,
                    PSP_THEME_SURFACE, 4);
    fill_round_rect(pixels, width, height, stride,
                    (UiRect) { 37, 7, 25, 25 }, PSP_THEME_RADIUS_CHIP,
                    PSP_THEME_SURFACE, 4);
    draw_chevron(pixels, width, height, stride, 20, 19, -1, back_color);
    draw_chevron(pixels, width, height, stride, 49, 19, 1, forward_color);

    /* Same clock preference as the native surfaces; the address field
       yields whatever the formatted string actually needs. */
    /* Reload is a Square shortcut rather than a pointer target. Keep the
       device status at the trailing edge and spend the reclaimed chip width
       on the address, where it helps on every page. */
    int clock_right = width - 33;
    int clock_left = clock_right;
    if (device_status.valid) {
        clock_left = clock_right
            - chrome_text_width_bytes(
                  device_status.clock, strlen(device_status.clock), 1, false);
    }
    int address_right = device_status.valid
        ? clock_left - PSP_THEME_SPACE_S : width - 8;
    fill_round_rect(pixels, width, height, stride,
                    (UiRect) { 68, 5, address_right - 68, 29 },
                    PSP_THEME_RADIUS_CARD, PSP_THEME_SURFACE, 4);
    /* Semantic, never the accent: secure is OK, a request in flight borrows
       the accent because it is the same "working" signal the progress band
       carries, and anything else is simply muted. */
    draw_lock(pixels, width, height, stride, 77, 12, ui->secure,
              ui->loading ? accent
                          : (ui->secure ? PSP_THEME_OK
                                        : PSP_THEME_TEXT_MUTED));
    char domain[128], detail[256];
    if (ui_url_presentation(
            ui, domain, sizeof(domain), detail, sizeof(detail)))
        draw_host_text(
            pixels, width, height, stride, 91, scale == 2 ? 8 : 7,
            domain, address_right - 5, PSP_THEME_TEXT, scale, true);
    else
        draw_page_text(
            pixels, width, height, stride, 91, scale == 2 ? 8 : 7,
            domain, scale == 2 ? 32 : 64, address_right - 5,
            PSP_THEME_TEXT, scale, NULL, true);
    if (scale == 1 && detail[0] != '\0')
        draw_page_text(
            pixels, width, height, stride, 91, 20, detail, 80,
            address_right - 5, PSP_THEME_TEXT_MUTED, 1, NULL, false);

    if (device_status.valid) {
        const int clock_y = 14;
        draw_text_right_aligned(pixels, width, height, stride,
                                clock_right, clock_y, device_status.clock,
                                sizeof(device_status.clock) - 1u,
                                muted, 1, false);
        /* The chrome face's numerals sit below the text origin. Align the
           battery's center to their visible ink rather than to that origin. */
        draw_battery_status(pixels, width, height, stride,
                            (UiRect) {width - 27, clock_y + 1, 17, 9}, muted, accent);
    }

}

static void draw_bottom_bar(const PspUiState *ui, uint16_t *pixels, int width,
                            int height, int stride, uint16_t panel,
                            uint16_t accent, uint16_t text)
{
    int scale = browser_ui_scale(ui);
    int bottom_height = browser_bottom_height(ui);
    int top = height - bottom_height;
    (void) panel;
    (void) text;
    fill_rect(pixels, width, height, stride,
              (UiRect) { 0, top, width, bottom_height },
              PSP_THEME_HINT_BAR, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) { 0, top, width, 1 }, PSP_THEME_LINE, 4);
    if (ui->page_gamepad_capture) {
        draw_fitted_ui_text(
            pixels, width, height, stride, 7,
            top + (scale == 2 ? 7 : 6),
            scale == 2 ? tilefinch_ui_text("PAGE CONTROLS  START+SELECT EXIT")
                       : tilefinch_ui_text("PAGE CONTROLS  HOLD START+SELECT TO EXIT"),
            width - 7, accent, scale == 2 ? 2 : 1, true);
        return;
    }
    if (ui->captive_portal_active) {
        char domain[128], detail[256];
        bool host = ui_url_presentation(
            ui, domain, sizeof(domain), detail, sizeof(detail));
        int cancel_x = width - 7
            - button_legend_width("O", "Cancel", scale);
        int label_scale = scale == 2 ? 2 : 1;
        int label_right = cancel_x - UI_LEGEND_PAIR_GAP;
        char label[256];
        int used = snprintf(label, sizeof(label), "%s: ",
                            tilefinch_ui_text("WI-FI SIGN-IN"));
        bool fits = false;
        if (used > 0 && (size_t) used < sizeof(label)) {
            /* The portal's host follows the label and keeps its end. */
            int label_width = chrome_text_width_bytes(
                label, (size_t) used, label_scale, true);
            UiHostFit fit = {label_right - 7 - label_width, label_scale,
                             true, sizeof(label) - (size_t) used};
            fits = host && ui_host_fit_text(
                domain, &fit, label + used) >= 0;
            if (!host)
                copy_string(label + used, sizeof(label) - (size_t) used,
                            domain);
            /* A right-to-left label reads first, from the right, and the
               host after it, on its left. */
            if (fits && ui_chrome_right_to_left()) {
                copy_string(detail, sizeof(detail), label + used);
                const char *pieces[] = {
                    tilefinch_ui_text("WI-FI SIGN-IN"), ": ", detail};
                psp_ui_join_reading_order(label, sizeof(label), pieces, 3u);
            }
        }
        draw_text_with_font(
            pixels, width, height, stride, 7, top + (scale == 2 ? 7 : 6),
            label, sizeof(label),
            label_right + (fits ? 3 * ui_ellipsis_advance(
                                          label_scale, true, NULL) : 0),
            accent, label_scale, NULL, true);
        draw_button_legend(pixels, width, height, stride, cancel_x,
                           top + 7, "O", "Cancel", accent, scale);
        return;
    }
    if (ui->screen == PSP_UI_SCREEN_PAGE && ui->focus_label_valid
        && ui->focus_label[0] != '\0' && !ui->focus_editable) {
        int back_x = width - 7 - button_legend_width("O", "Back", scale);
        int name_x = draw_button_legend(pixels, width, height, stride, 10,
                                        top + 7, "X", "", accent, scale)
            + UI_LEGEND_INNER_GAP;
        char named[320];
        const char *name = ui_focus_label_display(ui->focus_label, named, sizeof(named));
        if (ui->focus_link_actions && ui->link_hint) {
            const char *hint = tilefinch_ui_text("Hold X for options");
            int start = back_x - UI_LEGEND_PAIR_GAP
                - chrome_text_width_bytes(hint, strlen(hint), scale, false);
            if (start - UI_LEGEND_PAIR_GAP >= name_x
                    + chrome_text_width_bytes(name, strlen(name), scale, false))
                draw_fitted_ui_text(pixels, width, height, stride, start,
                    top + (scale == 2 ? 7 : 6), hint, back_x - UI_LEGEND_PAIR_GAP,
                    accent, scale, false);
        }
        draw_fitted_ui_text(pixels, width, height, stride, name_x,
            top + (scale == 2 ? 7 : 6), name,
            back_x - UI_LEGEND_PAIR_GAP, PSP_THEME_TEXT_MUTED, scale, false);
        draw_button_legend(pixels, width, height, stride, back_x,
                           top + 7, "O", "Back", accent, scale);
        return;
    }
    const UiLegendPair pairs[] = {
        {"X", ui->focus_editable ? "Edit" : "Open", 4u},
        {"O", "Back", 3u},
        {UI_TRIANGLE_SYMBOL, "Bar", 0u},
        {"START", ui->focus_editable ? "Enter" : "Search", 2u},
        {"\xe2\x96\xa1", "Reload", 1u}
    };
    /* Scale 2 gives the legend the whole row; scale 1 keeps the scroll
       position, and the blocked-request count a pair gap before it, on
       the right. */
    int legend_right = width - 7;
    if (scale == 1) {
        int percent = ui->maximum_scroll_y <= 0 ? 100
            : ui->scroll_y * 100 / ui->maximum_scroll_y;
        char progress[16];
        snprintf(progress, sizeof(progress), "%d%%", percent);
        draw_text(pixels, width, height, stride, width - 34, top + 7,
                  progress, 5, PSP_THEME_TEXT_MUTED, 1);
        legend_right = width - 34 - UI_LEGEND_PAIR_GAP;
        if (ui->page_requests_blocked != 0) {
            char blocked[12];
            if (ui->page_requests_blocked > 999u)
                snprintf(blocked, sizeof(blocked), "B999+");
            else
                snprintf(blocked, sizeof(blocked), "B%u",
                         (unsigned) ui->page_requests_blocked);
            draw_text_right_aligned(pixels, width, height, stride,
                                    legend_right, top + 7, blocked, 6,
                                    accent, 1, false);
            legend_right -= chrome_text_width_bytes(
                blocked, strlen(blocked), 1, false) + UI_LEGEND_PAIR_GAP;
        }
    }
    draw_legend_row(pixels, width, height, stride, 10, legend_right,
                    top + 7, pairs, sizeof(pairs) / sizeof(pairs[0]),
                    accent, scale);
}

/*
 * Page chrome is opaque and changes far less often than an animated canvas.
 * Rasterizing its proportional text and rounded controls for every frame
 * costs several milliseconds on Allegrex, even though the resulting rows
 * are byte-identical. Retain exactly one bounded top/bottom pair and copy it
 * into each rotating scanout buffer. The key stores the complete inputs used
 * by the painters rather than relying on a hash, so a collision can never
 * expose stale URL, security, or device state.
 *
 * This is application chrome, not page-owned storage. Pixel storage is fixed
 * at 65,280 bytes and does not grow with the document or number of canvases.
 */
typedef struct {
    PspUiThemePalette palette;
    UiDeviceStatus device;
    const FontFace *regular_font;
    const FontFace *bold_font;
    uint32_t font_epoch;
    uint8_t scale;
    uint8_t can_go_back;
    uint8_t can_go_forward;
    uint8_t secure;
    uint8_t loading;
    char url[PSP_UI_URL_CAPACITY];
    char title[PSP_UI_TITLE_CAPACITY];
} UiTopBarCacheKey;

typedef struct {
    PspUiThemePalette palette;
    const FontFace *regular_font;
    const FontFace *bold_font;
    uint32_t font_epoch;
    int32_t scroll_y;
    int32_t maximum_scroll_y;
    uint32_t page_requests_blocked;
    uint8_t scale;
    uint8_t page_gamepad_capture;
    uint8_t captive_portal_active;
    uint8_t focus_editable;
    uint8_t link_hint;
    char focus_label[64];
    char url[PSP_UI_URL_CAPACITY];
} UiBottomBarCacheKey;

typedef struct {
    bool top_valid;
    bool bottom_valid;
    UiTopBarCacheKey top_key;
    UiBottomBarCacheKey bottom_key;
    uint16_t top[UI_BROWSER_CHROME_CACHE_WIDTH * UI_TOP_HEIGHT];
    uint16_t bottom[UI_BROWSER_CHROME_CACHE_WIDTH
                    * UI_BROWSER_CHROME_CACHE_BOTTOM_HEIGHT];
} UiBrowserChromeCache;

static UiBrowserChromeCache browser_chrome_cache;

static void ui_copy_cached_rows(
    uint16_t *destination, int destination_stride,
    const uint16_t *source, int rows)
{
    for (int row = 0; row < rows; row++) {
        memcpy(destination + (size_t) row * (size_t) destination_stride,
               source + (size_t) row * UI_BROWSER_CHROME_CACHE_WIDTH,
               UI_BROWSER_CHROME_CACHE_WIDTH * sizeof(uint16_t));
    }
}

/* The cached bars are checked against the live inputs in place: every
   present with chrome visible asks, and building a ~0.7 KiB key copy to
   compare would clear and copy that much each time (on the callback
   thread's small stack too). The strings fit their key fields exactly
   (same capacities), so copy_string stores them whole and strcmp is the
   key's equality. Keys are filled before the painter runs, as the inputs
   it was drawn from. */
_Static_assert(sizeof(((UiTopBarCacheKey *) 0)->url)
                   == sizeof(((PspUiState *) 0)->url)
               && sizeof(((UiTopBarCacheKey *) 0)->title)
                   == sizeof(((PspUiState *) 0)->title)
               && sizeof(((UiBottomBarCacheKey *) 0)->url)
                   == sizeof(((PspUiState *) 0)->url)
               && sizeof(((UiBottomBarCacheKey *) 0)->focus_label)
                   == sizeof(((PspUiState *) 0)->focus_label),
               "chrome cache key strings hold the UI strings whole");

static bool top_bar_cache_current(const PspUiState *ui)
{
    const UiTopBarCacheKey *key = &browser_chrome_cache.top_key;
    return browser_chrome_cache.top_valid
        && memcmp(&key->palette, psp_ui_theme_active_palette,
                  sizeof(key->palette)) == 0
        && memcmp(&key->device, &device_status, sizeof(key->device)) == 0
        && key->regular_font == chrome_font_cache.faces[0]
        && key->bold_font == chrome_font_cache.faces[1]
        && key->font_epoch == chrome_font_epoch
        && key->scale == (uint8_t) browser_ui_scale(ui)
        && key->can_go_back == (uint8_t) ui->can_go_back
        && key->can_go_forward == (uint8_t) ui->can_go_forward
        && key->secure == (uint8_t) ui->secure
        && key->loading == (uint8_t) ui->loading
        && strcmp(key->url, ui->url) == 0
        && strcmp(key->title, ui->title) == 0;
}

static void draw_cached_top_bar(
    const PspUiState *ui, uint16_t *pixels, int width, int height, int stride,
    uint16_t panel, uint16_t accent, uint16_t text, uint16_t muted)
{
    if (width != UI_BROWSER_CHROME_CACHE_WIDTH || height < UI_TOP_HEIGHT) {
        draw_top_bar(ui, pixels, width, height, stride,
                     panel, accent, text, muted);
        return;
    }
    if (!top_bar_cache_current(ui)) {
        UiTopBarCacheKey *key = &browser_chrome_cache.top_key;
        memset(key, 0, sizeof(*key));
        memcpy(&key->palette, psp_ui_theme_active_palette,
               sizeof(key->palette));
        memcpy(&key->device, &device_status, sizeof(key->device));
        key->regular_font = chrome_font_cache.faces[0];
        key->bold_font = chrome_font_cache.faces[1];
        key->font_epoch = chrome_font_epoch;
        key->scale = (uint8_t) browser_ui_scale(ui);
        key->can_go_back = ui->can_go_back;
        key->can_go_forward = ui->can_go_forward;
        key->secure = ui->secure;
        key->loading = ui->loading;
        copy_string(key->url, sizeof(key->url), ui->url);
        copy_string(key->title, sizeof(key->title), ui->title);
        draw_top_bar(
            ui, browser_chrome_cache.top,
            UI_BROWSER_CHROME_CACHE_WIDTH, UI_TOP_HEIGHT,
            UI_BROWSER_CHROME_CACHE_WIDTH, panel, accent, text, muted);
        browser_chrome_cache.top_valid = true;
    }
    ui_copy_cached_rows(
        pixels, stride, browser_chrome_cache.top, UI_TOP_HEIGHT);
}

/* The focus label the bottom bar shows, or "" when it shows none. */
static const char *bottom_bar_focus_label(const PspUiState *ui)
{
    return ui->screen == PSP_UI_SCREEN_PAGE && ui->focus_label_valid
        ? ui->focus_label : "";
}

static bool bottom_bar_cache_current(const PspUiState *ui)
{
    const UiBottomBarCacheKey *key = &browser_chrome_cache.bottom_key;
    return browser_chrome_cache.bottom_valid
        && memcmp(&key->palette, psp_ui_theme_active_palette,
                  sizeof(key->palette)) == 0
        && key->regular_font == chrome_font_cache.faces[0]
        && key->bold_font == chrome_font_cache.faces[1]
        && key->font_epoch == chrome_font_epoch
        && key->scroll_y == ui->scroll_y
        && key->maximum_scroll_y == ui->maximum_scroll_y
        && key->page_requests_blocked == ui->page_requests_blocked
        && key->scale == (uint8_t) browser_ui_scale(ui)
        && key->page_gamepad_capture == (uint8_t) ui->page_gamepad_capture
        && key->captive_portal_active == (uint8_t) ui->captive_portal_active
        && key->focus_editable == (uint8_t) ui->focus_editable
        && key->link_hint == (ui->link_hint && ui->focus_link_actions)
        && strcmp(key->focus_label, bottom_bar_focus_label(ui)) == 0
        && strcmp(key->url, ui->url) == 0;
}

static void draw_cached_bottom_bar(
    const PspUiState *ui, uint16_t *pixels, int width, int height, int stride,
    uint16_t panel, uint16_t accent, uint16_t text)
{
    int bottom_height = browser_bottom_height(ui);
    if (width != UI_BROWSER_CHROME_CACHE_WIDTH
        || bottom_height > UI_BROWSER_CHROME_CACHE_BOTTOM_HEIGHT
        || height < bottom_height) {
        draw_bottom_bar(ui, pixels, width, height, stride,
                        panel, accent, text);
        return;
    }
    if (!bottom_bar_cache_current(ui)) {
        UiBottomBarCacheKey *key = &browser_chrome_cache.bottom_key;
        memset(key, 0, sizeof(*key));
        memcpy(&key->palette, psp_ui_theme_active_palette,
               sizeof(key->palette));
        key->regular_font = chrome_font_cache.faces[0];
        key->bold_font = chrome_font_cache.faces[1];
        key->font_epoch = chrome_font_epoch;
        key->scroll_y = ui->scroll_y;
        key->maximum_scroll_y = ui->maximum_scroll_y;
        key->page_requests_blocked = ui->page_requests_blocked;
        key->scale = (uint8_t) browser_ui_scale(ui);
        key->page_gamepad_capture = ui->page_gamepad_capture;
        key->captive_portal_active = ui->captive_portal_active;
        key->focus_editable = ui->focus_editable;
        key->link_hint = ui->link_hint && ui->focus_link_actions;
        copy_string(key->focus_label, sizeof(key->focus_label),
                    bottom_bar_focus_label(ui));
        copy_string(key->url, sizeof(key->url), ui->url);
        draw_bottom_bar(
            ui, browser_chrome_cache.bottom,
            UI_BROWSER_CHROME_CACHE_WIDTH, bottom_height,
            UI_BROWSER_CHROME_CACHE_WIDTH, panel, accent, text);
        browser_chrome_cache.bottom_valid = true;
    }
    ui_copy_cached_rows(
        pixels + (size_t) (height - bottom_height) * (size_t) stride,
        stride, browser_chrome_cache.bottom, bottom_height);
}

static TILEFINCH_OUT_OF_LINE void draw_menu(
                      const PspUiState *ui, uint16_t *pixels, int width,
                      int height, int stride, uint16_t panel,
                      uint16_t accent, uint16_t text, uint16_t muted)
{
    static const char *items[PSP_UI_MENU_ITEM_COUNT] = {
        "Home", "Tabs", "Page tools", "Library", "Settings",
        "Help & diagnostics", "Exit to XMB"
    };
    /* Chrome menu text is always 15px (scale 2): it names browser controls,
       not page content, so it must not shrink with the page-zoom setting.
       The panel then matches the options/tabs overlays' top and height for a
       steady frame when switching between them; only its width stays
       narrower and centred, which is deliberate. */
    const int scale = 2;
    const int row_spacing = 23;
    const int row_height = 21;
    UiRect shadow = { 58, 10, width - 116, 252 };
    ui_apply_overlay_motion(ui, &shadow);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, shadow, 40, 18);
    draw_text_bold(pixels, width, height, stride,
                   shadow.x + 16, shadow.y + 14,
                   "Tilefinch", 24, text, scale);
    size_t first = 0;
    size_t end = first + UI_MENU_VISIBLE_ROWS;
    if (end > PSP_UI_MENU_ITEM_COUNT) end = PSP_UI_MENU_ITEM_COUNT;
    for (size_t at = first; at < end; at++) {
        int row_y = shadow.y + 52 + (int) (at - first) * row_spacing;
        if (at == ui->menu_selection) {
            fill_round_rect(pixels, width, height, stride,
                            (UiRect) { shadow.x + 8, row_y - 4,
                                       shadow.width - 16, row_height },
                            PSP_THEME_RADIUS_ROW, accent, 4);
        }
        bool exit_armed = at == UI_MENU_ROW_EXIT
            && ui->data_clear_confirmation == UI_MENU_EXIT_CONFIRMATION;
        draw_fitted_ui_text(
                  pixels, width, height, stride, shadow.x + 18, row_y,
                  tilefinch_ui_text(exit_armed ? "Press X again to exit" : items[at]),
                  shadow.x + shadow.width - 32,
                  at == ui->menu_selection
                      ? PSP_THEME_ON_ACCENT
                      : (at == PSP_UI_MENU_ITEM_COUNT - 1
                             ? PSP_THEME_TEXT_MUTED : PSP_THEME_TEXT_BODY),
                  scale, false);
        if (at >= UI_MENU_ROW_TABS && at <= UI_MENU_ROW_HELP)
            draw_chevron(
                pixels, width, height, stride,
                shadow.x + shadow.width - 20, row_y + 4, 1,
                at == ui->menu_selection ? PSP_THEME_ON_ACCENT : accent);
    }
    draw_fitted_ui_text(pixels, width, height, stride, shadow.x + 16,
              shadow.y + shadow.height - 18,
              tilefinch_ui_text("X Open   O Back   Start Address"),
              shadow.x + shadow.width - 12,
              muted, scale, false);
}

static void draw_routed_list(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, const char *title, const char *context,
    const char *const *labels, const char *const *values,
    size_t count, size_t selection, uint16_t accent, uint16_t text,
    uint16_t muted)
{
    /* Keep the long link actions legible beside the list's scroll gutter,
       including the Download row directly above Share. */
    int inset = ui->screen == PSP_UI_SCREEN_IMAGE ? 20
        : ui->screen == PSP_UI_SCREEN_PAGE_TOOLS || ui->screen == PSP_UI_SCREEN_SHARE
            || ui->screen == PSP_UI_SCREEN_CONTEXT
        ? 36 : 58;
    UiRect box = {inset, 10, width - 2 * inset, 252};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 45, 20);
    int title_right = box.x + box.width - 16;
    if (context && (ui->screen == PSP_UI_SCREEN_IMAGE
                    || ui->screen == PSP_UI_SCREEN_PAGE_TOOLS)) {
        /* Image and outline positions are numbers, not URLs. Host fitting
           stops at the slash in a position such as 2/6. */
        int left = title_right - chrome_text_width_bytes(context, strlen(context), 1, true);
        if (left < box.x + box.width / 2) left = box.x + box.width / 2;
        draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 15,
                            context, title_right, accent, 1, true);
        title_right = left - 10;
    } else if (context != NULL && context[0] != '\0') {
        /* The context is the page's site: right-aligned in the title row's
           right half, and shortened at its start so its end shows. */
        char shown[UI_HOST_SHOWN_BYTES];
        int room = title_right - (box.x + box.width / 2);
        UiHostFit fit = {room, 1, true, sizeof(shown)};
        int shown_width = ui_host_fit_text(context, &fit, shown);
        if (shown_width < 0) {
            copy_string(shown, sizeof(shown), "...");
            shown_width = room;
        }
        int context_left = title_right - shown_width;
        draw_text_with_font(pixels, width, height, stride, context_left,
            box.y + 15, shown, sizeof(shown),
            title_right + 3 * ui_ellipsis_advance(1, true, NULL), accent, 1,
            NULL, true);
        title_right = context_left - 10;
    }
    draw_fitted_ui_text(pixels, width, height, stride,
        box.x + 16, box.y + 14, tilefinch_ui_text(title),
        title_right, text, 2, true);
    /* Seven 24px rows fit above the fixed hint bar. Longer routed lists are
       selection-windowed; drawing an eighth physical row would overlap the
       bottom hint and make its action label unreadable. */
    size_t visible = count < UI_ROUTED_LIST_VISIBLE_ROWS
        ? count : UI_ROUTED_LIST_VISIBLE_ROWS;
    size_t first = 0u;
    if (count > visible) {
        if (selection >= count) first = count - visible;
        else if (selection >= visible) first = selection - visible + 1u;
    }
    size_t end = first + visible;
    /* A list longer than the window gives up a narrow right gutter for its
       arrows, as the Settings lists do. */
    bool scrolls = count > visible;
    int value_right = box.x + box.width - (scrolls ? 40 : 18);
    int pill_width = box.width - (scrolls ? 42 : 20);
    int rows_y = box.y + 57;
    if (ui->screen == PSP_UI_SCREEN_CONTEXT && ui->context_menu
        && ui->context_menu->preview && count < UI_ROUTED_LIST_VISIBLE_ROWS) {
        /* A selection is page content, not a URL or a translation key. */
        draw_page_text(pixels, width, height, stride, box.x + 18, rows_y,
            ui->context_menu->preview, PSP_UI_TEXT_ENTRY_CAPACITY,
            value_right, muted, 1, NULL, false);
        rows_y += 24;
    }
    for (size_t at = first; at < end; at++) {
        int row_y = rows_y + (int) (at - first) * 24;
        bool selected = at == selection;
        if (selected)
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, row_y - 5, pill_width, 22},
                PSP_THEME_RADIUS_ROW, accent, 4);
        if (!labels) {
            /* Article titles are content, never keys in the UI catalog. */
            const PageOutline *list = psp_ui_section_list(ui);
            const PageHeading *row = &list->rows[at];
            int x = box.x + 18 + ((int)row->level - 1) * 10;
            if (ui->history_open) {
                if (at == list->current)
                    draw_chevron(pixels, width, height, stride, x, row_y + 4, 1,
                                 selected ? PSP_THEME_ON_ACCENT : accent);
                x += 16;
            }
            draw_fitted_ui_text(pixels, width, height, stride, x, row_y,
                row->text, value_right, selected ? PSP_THEME_ON_ACCENT : text, 2, false);
            continue;
        }
        draw_ui_label_value(
            pixels, width, height, stride, box.x + 18, value_right, row_y,
            tilefinch_ui_text(labels[at]),
            values != NULL && values[at] != NULL ? tilefinch_ui_text(values[at]) : "",
            selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY,
            selected ? PSP_THEME_ON_ACCENT : accent, 2);
    }
    if (first != 0)
        draw_vertical_chevron(pixels, width, height, stride,
                              box.x + box.width - 17, box.y + 60, -1,
                              muted, 3);
    if (end < count)
        draw_vertical_chevron(
            pixels, width, height, stride, box.x + box.width - 17,
            box.y + 60 + ((int) visible - 1) * 24, 1, muted, 3);
    draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16,
        box.y + box.height - 20, tilefinch_ui_text(ui->screen == PSP_UI_SCREEN_CONTEXT
            ? "X Select   O Back" : "X Open or toggle   O Back"),
        box.x + box.width - 14, muted, 2, false);
}

static const char *const feed_modes[] = {"Show", "Automatic", "Off", "Default"};
static const char *const image_modes[] = {"Automatic", "On demand", "Default"};

static TILEFINCH_OUT_OF_LINE void draw_page_tools(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    const PageOutline *list = psp_ui_section_list(ui);
    if (list) {
        char position[32];
        snprintf(position, sizeof(position), "%u/%u%s", ui->outline_selection + 1u,
                 list->count, list->partial ? "+" : "");
        draw_routed_list(ui, pixels, width, height, stride,
            ui->history_open ? "Back / Forward" : "Page outline",
            position, NULL, NULL, list->count, ui->outline_selection,
            accent, text, muted);
        return;
    }
    static const char *const row_labels[UI_PAGE_TOOLS_ROW_LIMIT] = {
        "Find in page", "Reader mode", "Basic view",
        "Add/remove bookmark", "Save article", "Save screenshot",
        "Site information", "Install offline app", "Download focused link",
        "Share & links", "Continue to YouTube", "Stop microphone", "Try full page"
    };
    const char *row_values[UI_PAGE_TOOLS_ROW_LIMIT] = {
        ">", ui->reader_mode ? "On" : "Off",
        ui->basic_mode ? "On" : "Off", NULL, NULL, NULL, ">", NULL, ">", ">", ">",
        NULL, NULL
    };
    /* Rows in display order (psp_ui_page_tools_row): the optional ones
       appear only while they apply. */
    const char *labels[UI_PAGE_TOOLS_ROW_LIMIT];
    const char *values[UI_PAGE_TOOLS_ROW_LIMIT];
    char resume[8], progress[8] = "";
    snprintf(resume, sizeof(resume), "%u%%", (unsigned)ui->resume_percent);
    if (ui->maximum_scroll_y > 0 && !ui->loading)
        snprintf(progress, sizeof(progress), "%u%%",
                 (unsigned)((int64_t)ui->scroll_y * 100 / ui->maximum_scroll_y));
    for (size_t row = 0; row < psp_ui_page_tools_count(ui); row++) {
        size_t at = psp_ui_page_tools_row(ui, row);
        if (at == UI_PAGE_TOOLS_ROW_HISTORY || at == UI_PAGE_TOOLS_ROW_RESUME) {
            labels[row] = at == UI_PAGE_TOOLS_ROW_HISTORY ? "Back / Forward" : "Resume reading";
            values[row] = at == UI_PAGE_TOOLS_ROW_HISTORY ? ">" : resume;
        } else if (at == UI_PAGE_TOOLS_ROW_OUTLINE || at == UI_PAGE_TOOLS_ROW_IMAGES) {
            labels[row] = at == UI_PAGE_TOOLS_ROW_OUTLINE ? "Page outline" : "Load images";
            values[row] = ">";
        } else if (at >= UI_PAGE_TOOLS_ROW_FEED) {
            labels[row] = ui->feed_original ? "Try full page" : "RSS / Atom";
            values[row] = ui->feed_count > 1 && ui->page_tools && ui->page_tools->feeds
                ? ui->page_tools->feeds->label[at - UI_PAGE_TOOLS_ROW_FEED] : ">";
        } else {
            labels[row] = row_labels[at];
            values[row] = row_values[at];
        }
    }
    draw_routed_list(
        ui, pixels, width, height, stride, "Page tools", progress[0] ? progress : NULL,
        labels, values, psp_ui_page_tools_count(ui), ui->menu_selection,
        accent, text, muted);
}

static TILEFINCH_OUT_OF_LINE void draw_share_menu(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    const char *labels[UI_SHARE_ITEM_COUNT];
    for (unsigned i = 0; i < UI_SHARE_ITEM_COUNT; ++i) labels[i] = psp_share_items[i].label;
    draw_routed_list(ui, pixels, width, height, stride, "Share & links", NULL,
                     labels, NULL, UI_SHARE_ITEM_COUNT, ui->menu_selection,
                     accent, text, muted);
}

static TILEFINCH_OUT_OF_LINE void draw_site_controls(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    static const char *const labels[UI_SITE_CONTROLS_ITEM_COUNT] = {
        "JavaScript", "Content blocking", "Cookie notices",
        "Always Reader", "Third-party cookies", "Mixed HTTP (session)",
        "Unencrypted audio", "Microphone", "Site storage", "RSS / Atom",
        "Page images", "Blocked here"
    };
    static const char *const audio_answers[3] = {"Ask", "Allow", "Block"};
    char domain[64], detail[64];
    ui_url_presentation(ui, domain, sizeof(domain), detail, sizeof(detail));
    bool blocker_available = ui->content_blocker_mode != CONTENT_BLOCKER_OFF
        && ui_content_blocker_site_available(ui);
    /* The requests the blocker refused while this page loaded (the
       count the page legend shows as "B12"); no URLs are kept. */
    char blocked[12];
    snprintf(blocked, sizeof(blocked), "%u",
             (unsigned) ui->page_requests_blocked);
    const char *values[UI_SITE_CONTROLS_ITEM_COUNT] = {
        !ui->javascript_enabled ? "Global off"
            : (ui->site_javascript_enabled ? "On" : "Off"),
        !blocker_available ? "N/A"
            : (ui->content_blocker_site_allowed ? "Off" : "On"),
        !ui_content_blocker_site_available(ui) ? "N/A"
            : (ui->cookie_banner_hidden ? "Hidden" : "Shown"),
        ui->reader_site_always ? "On" : "Off",
        ui->third_party_cookie_site_allowed ? "Allow" : "Block",
        ui->mixed_content_site_allowed ? "Allow" : "Block",
        audio_answers[ui->insecure_audio_site_answer % 3u],
        /* MediaCapturePermission order is Ask, Allow, Block too. */
        audio_answers[ui->microphone_site_answer % 3u],
        ui_site_storage_states[ui->site_storage_state],
        ui_content_blocker_site_available(ui) ? feed_modes[ui->feed_site] : "N/A",
        ui_content_blocker_site_available(ui) ? image_modes[ui->image_site % 3] : "N/A",
        ui_content_blocker_site_available(ui) ? blocked : "N/A"
    };
    draw_routed_list(
        ui, pixels, width, height, stride, "Permissions & controls", domain,
        labels, values, UI_SITE_CONTROLS_ITEM_COUNT,
        ui->menu_selection, accent, text, muted);
}

static TILEFINCH_OUT_OF_LINE void draw_help(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    static const char *const labels[UI_HELP_ITEM_COUNT] = {
        "Check Wi-Fi sign-in", "Diagnostic QR", "Last error summary",
        "Controls guide", "Version & system", "Licences"
    };
    static const char *const values[UI_HELP_ITEM_COUNT] = {
        ">", ">", ">", ">", ">", ">"
    };
    draw_routed_list(
        ui, pixels, width, height, stride, "Help & diagnostics", NULL,
        labels, values, UI_HELP_ITEM_COUNT, ui->menu_selection,
        accent, text, muted);
}

/* Where the site's storage is kept, in the words the Site data & storage
   list uses for it (psp_app_storage.c): "Memory Stick", "This session",
   "RAM only", or "RAM", which is the same in every language. A
   this-session grant reads "Memory Stick (This session)" where the row has
   room for it. */
static const char *ui_site_information_place(const PspUiState *ui,
                                             bool compact, char *out,
                                             size_t capacity)
{
    switch (ui->site_storage_state) {
    case 1u: return tilefinch_ui_text("Memory Stick");
    case 2u: return tilefinch_ui_text("RAM only");
    case 3u: {
        if (compact) return tilefinch_ui_text("This session");
        const char *pieces[] = {tilefinch_ui_text("Memory Stick"), " (",
                                tilefinch_ui_text("This session"), ")"};
        return psp_ui_join_reading_order(out, capacity, pieces, 4u);
    }
    default: return "RAM";
    }
}

/* "Cookies: 3  |  Storage: 12  |  1400 KB", in reading order. The site
   name, TLS version and certificate issuer come from the page and stay as
   sent. */
static void ui_site_information_data(const PspUiState *ui, char *out,
                                     size_t capacity)
{
    char cookies[12], storage[12], size[16];
    snprintf(cookies, sizeof(cookies), "%u", (unsigned) ui->site_cookie_count);
    snprintf(storage, sizeof(storage), "%u",
             (unsigned) ui->site_storage_count);
    snprintf(size, sizeof(size), "%u KB",
             (unsigned) ((ui->site_data_bytes + 1023u) / 1024u));
    const char *pieces[] = {
        tilefinch_ui_text("Cookies:"), " ", cookies, "  |  ",
        tilefinch_ui_text("Storage:"), " ", storage, "  |  ", size
    };
    psp_ui_join_reading_order(out, capacity, pieces, 9u);
}

static TILEFINCH_OUT_OF_LINE void draw_page_information(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {42, 12, width - 84, 248};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 40, 20);
    int left = box.x + 16, right = box.x + box.width - 16;
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 14,
                        tilefinch_ui_text("Site information"), right, text,
                        2, true);
    char domain[64], detail[128];
    char connection[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 24u];
    char data[2u * TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 48u];
    char session_place[2u * TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 4u];
    ui_url_presentation(ui, domain, sizeof(domain), detail, sizeof(detail));
    bool tls_verified = ui->secure
        && ui->site_tls_verify_result_available
        && ui->site_tls_verify_result == 0;
    const char *connection_pieces[] = {
        tilefinch_ui_text(tls_verified ? "Secure"
            : (ui->secure && !ui->site_tls_verify_result_available
                   ? "TLS status unavailable"
                   : (ui->secure ? "Certificate warning" : "Not secure"))),
        "  |  ", ui->site_tls_version
    };
    psp_ui_join_reading_order(connection, sizeof(connection),
                              connection_pieces, 3u);
    ui_site_information_data(ui, data, sizeof(data));
    draw_host_text(pixels, width, height, stride,
                   left, box.y + 49, domain, right, accent, 2, true);
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 72,
        connection, right,
        tls_verified ? PSP_THEME_TEXT_BODY : PSP_THEME_WARN, 1, false);
    /* The issuer is the server's own text, page text; only the placeholder
       for its absence is the catalog's. */
    const char *issuer = ui->site_tls_issuer;
    if (strcmp(issuer, tilefinch_ui_text("Certificate issuer unavailable")) == 0
        || strcmp(issuer, tilefinch_ui_text("No TLS certificate")) == 0)
        draw_text_with_font(pixels, width, height, stride,
            left, box.y + 89, issuer, 54, right, muted, 1, NULL, false);
    else
        draw_page_text(pixels, width, height, stride, left, box.y + 89,
            issuer, 54, right, muted, 1, NULL, false);
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 107,
        data, right, muted, 1, false);
    static const char *const site_info_actions[UI_SITE_INFO_ACTION_COUNT] = {
        "Permissions & controls", "Site storage",
        "Clear data for this site", "Reset permissions"
    };
    for (size_t at = 0; at < UI_SITE_INFO_ACTION_COUNT; at++) {
        UiRect row = {box.x + 12, box.y + 124 + (int) at * 24,
                      box.width - 24, 22};
        bool selected = ui->menu_selection == at;
        bool confirm = selected
            && ui->data_clear_confirmation == (uint8_t) (at + 1u);
        bool child = at <= UI_SITE_INFO_ROW_SITE_STORAGE && !confirm;
        if (selected)
            fill_round_rect(pixels, width, height, stride, row,
                            PSP_THEME_RADIUS_ROW,
                            PSP_THEME_SURFACE_FOCUS, 4);
        /* Clear data and Reset permissions destroy what the site kept or
           was granted; they read as danger focused or not, and armed. */
        bool destructive = at > UI_SITE_INFO_ROW_SITE_STORAGE;
        uint16_t ink = destructive ? PSP_THEME_DANGER
            : (selected ? text : PSP_THEME_TEXT_BODY);
        const char *label = tilefinch_ui_text(
            confirm ? "Press X again to confirm" : site_info_actions[at]);
        int label_right = row.x + row.width - (child ? 22 : 8);
        if (at == UI_SITE_INFO_ROW_SITE_STORAGE) {
            /* Where its storage is kept, right-aligned before the arrow. */
            int place_right = row.x + row.width - 26;
            int room = place_right - 10 - (row.x + 8)
                - chrome_text_width_bytes(label, strlen(label), 1, false);
            const char *place = ui_site_information_place(
                ui, false, session_place, sizeof(session_place));
            int place_width = chrome_text_width_bytes(
                place, strlen(place), 1, false);
            if (place_width > room) {
                place = ui_site_information_place(
                    ui, true, session_place, sizeof(session_place));
                place_width = chrome_text_width_bytes(
                    place, strlen(place), 1, false);
            }
            draw_text_right_aligned(pixels, width, height, stride,
                place_right, row.y + 4, place,
                TILEFINCH_UI_TRANSLATION_BYTES, selected ? accent : muted,
                1, false);
            label_right = place_right - 10 - place_width;
        }
        draw_fitted_ui_text(pixels, width, height, stride,
            row.x + 8, row.y + 4, label, label_right, ink, 1, false);
        if (child)
            draw_text_right_aligned(
                pixels, width, height, stride,
                row.x + row.width - 8, row.y + 4, ">", 2,
                selected ? accent : muted, 1, true);
    }
    draw_fitted_ui_text(pixels, width, height, stride,
        left, box.y + box.height - 20,
        tilefinch_ui_text("X Open / confirm   O Back"),
        right, muted, 1, false);
}

/* Out of line: inlined, it grew the browser composite (a measured hot
   function) past its ceiling in validation builds. */
static TILEFINCH_OUT_OF_LINE void draw_file_download(
    const PspUiState *ui, uint16_t *pixels,
    int width, int height, int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    const PspUiFileDownloadPreview *view = ui->download_preview;
    if (view == NULL) return;
    UiRect box = {42, 22, width - 84, 228};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 40, 20);
    int left = box.x + 16, right = box.x + box.width - 16;
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 14,
        tilefinch_ui_text("Save file?"), right, text, 2, true);
    draw_fitted_file_name(pixels, width, height, stride, left, box.y + 54,
        view->name, right, accent, 2, true);
    draw_host_text(pixels, width, height, stride, left, box.y + 82,
        view->origin, right, muted, 1, false);
    static const char *const notes[] = {
        "Save to the Memory Stick.", "The server may change the filename.",
        "Files are not installed or run.", "The link is kept for retry."
    };
    for (size_t i = 0; i < sizeof(notes) / sizeof(notes[0]); i++)
        draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 110 + (int)i * 20,
            tilefinch_ui_text(notes[i]), right, muted, 1, false);
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + box.height - 20,
        tilefinch_ui_text("X Save   O Cancel"), right, muted, 1, false);
}

static void draw_zip_install(const PspUiState *ui, uint16_t *pixels,
    int width, int height, int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    const ZipInstallPreview *view = ui->zip_install_preview;
    if (view == NULL) return;
    UiRect box = {42, 16, width - 84, 240};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 40, 20);
    int left = box.x + 16, right = box.x + box.width - 16;
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 14,
        tilefinch_ui_text(view->removing ? "Remove homebrew?" : "Install homebrew?"), right, text, 2, true);
    /* The app's title and where it goes are file names, page text. */
    draw_fitted_file_name(pixels, width, height, stride, left, box.y + 54,
        view->title[0] ? view->title : view->name, right, accent, 2, true);
    draw_file_name_text(pixels, width, height, stride, left, box.y + 82,
        view->destination, right, muted, 1, false);
    char counts[320], number[12], size[24];
    snprintf(number, sizeof(number), "%u", (unsigned) view->files);
    snprintf(size, sizeof(size), "%lu KB",
        (unsigned long) ((view->unpacked_bytes + 1023u) / 1024u));
    const char *files[] = {number, " ", tilefinch_ui_text("files"), " | ", size};
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 106,
        psp_ui_join_reading_order(counts, sizeof(counts), files, 5u), right,
        muted, 1, false);
    if (!view->removing) {
        snprintf(number, sizeof(number), "%u", (unsigned) view->skipped_files);
        const char *extras[] = {number, " ", tilefinch_ui_text("extras kept in ZIP")};
        draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 124,
            psp_ui_join_reading_order(counts, sizeof(counts), extras, 3u),
            right, muted, 1, false);
    }
    static const char *const notes[] = {
        "Only install software you trust.", "Existing folders are not replaced.",
        "The ZIP is kept. Nothing runs automatically."
    };
    /* Removal states what it deletes in the danger color. */
    for (size_t i = 0; i < sizeof(notes) / sizeof(notes[0]); i++)
        draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 146 + (int)i * 20,
            tilefinch_ui_text(view->removing ? (i == 0 ? "The whole app folder will be deleted." : i == 1
                ? "Saved data inside it will also be deleted." : "Downloaded ZIP files are kept.") : notes[i]), right,
            view->removing && i < 2u ? PSP_THEME_DANGER : muted, 1, false);
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + box.height - 20,
        tilefinch_ui_text(view->removing ? "X Remove   O Cancel" : "X Install   O Cancel"), right, muted, 1, false);
}

/*
 * A page's alert(), confirm() or prompt(). Deliberately not the panel
 * family: square corners, no shadow, no accent and no hint band, so page
 * text never wears the look of Tilefinch's own questions. The real address
 * bar stays above it, and the requesting host is named under a catalog
 * label rather than built into a sentence. Page text is wrapped here and
 * cut with an ellipsis; it arrives plain and bounded.
 */
enum {
    UI_PAGE_DIALOG_LINE = 16,
    UI_PAGE_DIALOG_LINE_BYTES = PAGE_DIALOG_MESSAGE_BYTES
};

/* One display line from TEXT: the whole words that fit MAXIMUM pixels (a
   longer word breaks between glyphs). Returns its byte length; *next is
   where the following line starts. */
static size_t ui_page_dialog_line(const char *text, size_t length,
                                  int maximum, int scale, size_t *next)
{
    size_t at = 0, space = SIZE_MAX;
    int used_width = 0;
    while (at < length) {
        if (text[at] == '\n') {
            *next = at + 1u;
            return at;
        }
        unsigned codepoint = 0;
        size_t used = ui_text_next_glyph(text + at, length - at, &codepoint,
                                         NULL);
        if (used == 0 || used > length - at) break;
        int advance = chrome_glyph_advance(codepoint, scale, false);
        if (used_width + advance > maximum && at != 0) {
            if (codepoint == ' ') {
                *next = at + 1u;
                return at;
            }
            if (space != SIZE_MAX) {
                *next = space + 1u;
                return space;
            }
            *next = at;
            return at;
        }
        if (codepoint == ' ') space = at;
        used_width += advance;
        at += used;
    }
    *next = length;
    return length;
}

/* The chrome faces have no U+2026; the painter's own ellipsis is three
   dots, the same three bytes wide in UTF-8, so the swap is in place. */
static void ui_page_dialog_dots(char *text)
{
    for (char *at = text; (at = strstr(at, "\xe2\x80\xa6")) != NULL; at += 3)
        memcpy(at, "...", 3);
}

static void ui_page_dialog_outline(uint16_t *pixels, int width, int height,
                                   int stride, UiRect box, uint16_t color)
{
    fill_rect(pixels, width, height, stride,
              (UiRect) {box.x, box.y, box.width, 1}, color, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) {box.x, box.y + box.height - 1, box.width, 1}, color, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) {box.x, box.y, 1, box.height}, color, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) {box.x + box.width - 1, box.y, 1, box.height}, color, 4);
}

static TILEFINCH_OUT_OF_LINE void draw_page_dialog(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t text, uint16_t muted)
{
    const PspUiPageDialogView *view = ui->page_dialog;
    if (view == NULL) return;
    UiRect box = {32, UI_TOP_HEIGHT + 6, width - 64,
                  height - UI_TOP_HEIGHT - 12};
    fill_rect(pixels, width, height, stride, box, PSP_THEME_PANEL, 4);
    ui_page_dialog_outline(pixels, width, height, stride, box, muted);
    int left = box.x + 12, right = box.x + box.width - 12;
    int y = box.y + 7;
    draw_fitted_ui_text(pixels, width, height, stride, left, y,
        view->browser_draft ? "Tilefinch" : tilefinch_ui_text("Page message"), right, muted, 1, false);
    y += UI_PAGE_DIALOG_LINE;
    /* The host keeps its right end, where the registrable name is:
       "...pay.example.com", never "pay.example.com.attacker...". */
    if (view->host != NULL && view->host[0] != '\0')
        draw_host_text(pixels, width, height, stride, left, y, view->host,
                       right, text, 1, true);
    y += UI_PAGE_DIALOG_LINE + 2;
    fill_rect(pixels, width, height, stride,
              (UiRect) {box.x + 1, y, box.width - 2, 1}, muted, 2);
    y += 6;

    bool prompt = view->kind == PAGE_DIALOG_PROMPT;
    int hints = view->browser_draft ? 1 : view->offer_suppress ? 3 : 2;
    int hint_top = box.y + box.height - 6 - hints * UI_PAGE_DIALOG_LINE;
    int message_bottom = hint_top - 4 - (prompt ? 24 : 0);
    const char *message = view->message != NULL ? view->message : "";
    size_t length = strlen(message), at = 0;
    char line[UI_PAGE_DIALOG_LINE_BYTES + 4];
    /* Bounded by the box: at most one pass per display row. */
    while (at < length && y + UI_PAGE_DIALOG_LINE <= message_bottom) {
        size_t next = at;
        size_t bytes = ui_page_dialog_line(message + at, length - at,
                                           right - left, 1, &next);
        if (bytes > UI_PAGE_DIALOG_LINE_BYTES) bytes = UI_PAGE_DIALOG_LINE_BYTES;
        memcpy(line, message + at, bytes);
        line[bytes] = '\0';
        at += next == 0 ? 1u : next;
        /* More text than room: the last row says so. */
        if (y + 2 * UI_PAGE_DIALOG_LINE > message_bottom && at < length)
            memcpy(line + bytes, "...", 4);
        ui_page_dialog_dots(line);
        int row_left = left, row_right = right;
        int row_width = chrome_text_width_bytes(line, strlen(line), 1, false);
        /* A row that fits (every row psp_ui_page_dialog_prepare cut, in
           either direction, whatever the first paragraph's) is drawn whole:
           without the ellipsis allowance the painter cut its last glyphs,
           for a right-to-left row the start of the sentence. A right-to-left
           dialog ends each such row at the box edge. */
        if (row_width <= right - left) {
            if (view->right_to_left) row_left = right - row_width;
            row_right = right + 3 * ui_ellipsis_advance(1, false, NULL);
        }
        draw_text_with_font(pixels, width, height, stride, row_left, y, line,
            sizeof(line), row_right, text, 1, NULL, false);
        y += UI_PAGE_DIALOG_LINE;
    }
    if (prompt) {
        UiRect field = {left, message_bottom + 2, right - left, 20};
        fill_rect(pixels, width, height, stride, field, PSP_THEME_SURFACE, 4);
        ui_page_dialog_outline(pixels, width, height, stride, field, muted);
        if (view->value != NULL && view->value[0] != '\0') {
            snprintf(line, sizeof(line), "%s", view->value);
            ui_page_dialog_dots(line);
            /* A prepared answer is cut to the field already; one that fits
               is drawn whole, as the message rows are. */
            int value_right = field.x + field.width - 5;
            if (chrome_text_width_bytes(line, strlen(line), 1, false)
                    <= value_right - (field.x + 5))
                value_right += 3 * ui_ellipsis_advance(1, false, NULL);
            draw_text_with_font(pixels, width, height, stride, field.x + 5,
                field.y + 4, line, PAGE_DIALOG_PROMPT_BYTES,
                value_right, text, 1, NULL, false);
        }
    }
    const char *primary = view->browser_draft ? "X Leave without saving   O Stay"
        : view->kind == PAGE_DIALOG_ALERT ? "X OK"
        : prompt ? "X Edit   START OK   O Cancel" : "X OK   O Cancel";
    int hint_y = hint_top;
    draw_fitted_ui_text(pixels, width, height, stride, left, hint_y,
        tilefinch_ui_text(primary), right, muted, 1, false);
    if (view->browser_draft) return;
    hint_y += UI_PAGE_DIALOG_LINE;
    draw_fitted_ui_text(pixels, width, height, stride, left, hint_y,
        tilefinch_ui_text("Triangle Leave page"), right, muted, 1, false);
    hint_y += UI_PAGE_DIALOG_LINE;
    if (view->offer_suppress)
        draw_fitted_ui_text(pixels, width, height, stride, left, hint_y,
            tilefinch_ui_text("Square Don't let this page show dialogs"),
            right, muted, 1, false);
}

/*
 * The browser's microphone question. Tilefinch's own panel, attached under
 * the real address bar (the modal forces it visible), naming the top-level
 * host from the URL: a page cannot draw over it, change its words, or
 * answer it, since the modal loop owns the pad while it shows.
 */
static TILEFINCH_OUT_OF_LINE void draw_microphone_prompt(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    const PspUiMicrophonePromptView *view = ui->microphone_prompt;
    if (view == NULL) return;
    UiRect box = {36, UI_TOP_HEIGHT + 4, width - 72, 216};
    draw_panel_furniture(pixels, width, height, stride, box, 38, 24);
    int left = box.x + 14, right = box.x + box.width - 14;
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 11,
        tilefinch_ui_text("Use your microphone?"), right, text, 2, true);
    /* The host keeps its right end, where the registrable name is. */
    draw_host_text(pixels, width, height, stride, left, box.y + 46,
                   view->host != NULL && view->host[0] != '\0'
                       ? view->host : "?",
                   right, accent, 2, false);
    /* A delegated frame asks in the top-level site's name: the decision
       and the host shown are that site's. */
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 72,
        tilefinch_ui_text("This site wants to hear you."),
        right, PSP_THEME_TEXT_BODY, 1, false);
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 88,
        tilefinch_ui_text("A red microphone shows while it listens."),
        right, muted, 1, false);
    static const char *const rows[MEDIA_CAPTURE_PROMPT_ROW_COUNT] = {
        "Allow this time", "Always allow on this site", "Block"
    };
    int row_y = box.y + 108;
    for (unsigned at = 0; at < MEDIA_CAPTURE_PROMPT_ROW_COUNT; at++) {
        bool disabled = at == 1u && !view->can_remember;
        UiRect row = {box.x + 8, row_y, box.width - 16, 24};
        if (at == view->selection && !disabled) {
            fill_round_rect(pixels, width, height, stride, row,
                            PSP_THEME_RADIUS_ROW, PSP_THEME_SURFACE_FOCUS, 4);
            fill_rect(pixels, width, height, stride,
                      (UiRect) {row.x, row.y + 4, 3, row.height - 8},
                      accent, 4);
        }
        /* A full site list cannot remember: the row shows, faint, and
           the selection steps over it. */
        draw_fitted_ui_text(pixels, width, height, stride, left, row_y + 5,
            tilefinch_ui_text(rows[at]),
            right, disabled ? PSP_THEME_TEXT_FAINT : text, 1,
            at == view->selection);
        row_y += 26;
    }
    draw_fitted_ui_text(pixels, width, height, stride, left,
        box.y + box.height - 18,
        tilefinch_ui_text("X OK   O Cancel"), right, muted, 1, false);
}

/* The "microphone on" mark: a red pill with a microphone, drawn last over
   everything, under the address bar when it shows and at the top edge
   otherwise. Drawn from primitives, in no language. */
void psp_ui_draw_microphone_indicator(uint16_t *pixels, int width,
                                      int height, int stride,
                                      bool below_chrome)
{
    if (pixels == NULL || width < 40 || height < 40) return;
    const uint16_t red = rgb565(214, 32, 40);
    const uint16_t white = rgb565(255, 255, 255);
    int w = 30, h = 20;
    int x = width - w - 6, y = below_chrome ? UI_TOP_HEIGHT + 4 : 4;
    fill_round_rect(pixels, width, height, stride,
                    (UiRect) {x - 1, y - 1, w + 2, h + 2}, 10, white, 4);
    fill_round_rect(pixels, width, height, stride, (UiRect) {x, y, w, h}, 9,
                    red, 4);
    int cx = x + w / 2;
    /* Capsule, cradle, stem and foot. */
    fill_round_rect(pixels, width, height, stride,
                    (UiRect) {cx - 3, y + 3, 7, 9}, 3, white, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) {cx - 6, y + 7, 2, 4}, white, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) {cx + 5, y + 7, 2, 4}, white, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) {cx - 5, y + 11, 2, 2}, white, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) {cx + 4, y + 11, 2, 2}, white, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) {cx - 3, y + 13, 7, 1}, white, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) {cx, y + 14, 1, 2}, white, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) {cx - 3, y + 16, 7, 1}, white, 4);
}

static TILEFINCH_OUT_OF_LINE void draw_offline_app_preview(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    const PspUiOfflineAppPreview *preview = ui->offline_app_preview;
    UiRect box = {42, 12, width - 84, 248};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 40, 20);
    static const char *const operations[] = {
        "Install offline app", "Update offline app", "Reinstall offline app",
        "Recompile offline app"
    };
    static const char *const modes[] = {
        "Browser", "Minimal UI", "Standalone", "Fullscreen"
    };
    unsigned operation = preview == NULL
            || preview->operation > PSP_UI_OFFLINE_APP_RECOMPILE
        ? 0u : preview->operation;
    bool recompile = operation == PSP_UI_OFFLINE_APP_RECOMPILE;
    unsigned mode = preview == NULL || preview->display_mode >= 4u
        ? 0u : preview->display_mode;
    draw_text_bold(pixels, width, height, stride, box.x + 16, box.y + 14,
                   operations[operation], 36, text, 2);
    if (preview == NULL) return;
    /* The app's name is the page's own text. */
    draw_page_text(pixels, width, height, stride, box.x + 16, box.y + 54,
                   preview->name, 48, box.x + box.width - 16, accent, 2,
                   NULL, true);
    char size_line[64], resource_line[72], mode_line[48];
    uint64_t kib = (preview->estimated_bytes + 1023u) / 1024u;
    const char *size_label = recompile ? "Saved size" : "Estimated size";
    if (kib < 1024u)
        snprintf(size_line, sizeof(size_line), "%s: %llu KB", size_label,
                 (unsigned long long) kib);
    else
        snprintf(size_line, sizeof(size_line), "%s: %llu.%01llu MB",
                 size_label, (unsigned long long) (kib / 1024u),
                 (unsigned long long) ((kib % 1024u) * 10u / 1024u));
    if (recompile)
        snprintf(resource_line, sizeof(resource_line),
                 "%u scripts to recompile",
                 (unsigned) preview->captured_resources);
    else
        snprintf(resource_line, sizeof(resource_line),
                 "%u captured  |  %u unavailable",
                 (unsigned) preview->captured_resources,
                 (unsigned) preview->unavailable_resources);
    snprintf(mode_line, sizeof(mode_line), "Display: %s", modes[mode]);
    draw_text(pixels, width, height, stride,
              box.x + 16, box.y + 84, size_line, 54,
              PSP_THEME_TEXT_BODY, 1);
    draw_text(pixels, width, height, stride,
              box.x + 16, box.y + 106, resource_line, 60,
              preview->unavailable_resources == 0 ? muted : PSP_THEME_WARN, 1);
    draw_text(pixels, width, height, stride,
              box.x + 16, box.y + 128, mode_line, 40, muted, 1);
    if (preview->theme_color_valid) {
        uint16_t swatch = rgb565(
            (preview->theme_color >> 16) & 0xffu,
            (preview->theme_color >> 8) & 0xffu,
            preview->theme_color & 0xffu);
        /* A 1 px muted ring keeps a theme color close to the panel's own
           (a dark app on a dark theme) from vanishing into the sheet. */
        fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {box.x + 15, box.y + 150, 26, 16},
            PSP_THEME_RADIUS_CHIP + 1, muted, 4);
        fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {box.x + 16, box.y + 151, 24, 14},
            PSP_THEME_RADIUS_CHIP, swatch, 4);
        draw_text(pixels, width, height, stride,
                  box.x + 48, box.y + 152, "App theme color", 30, muted, 1);
    }
    draw_text_with_font(
        pixels, width, height, stride,
        box.x + 16, box.y + 177,
        recompile
            ? "Saved by an older browser. Recompiling now avoids a slow "
              "first start."
            : preview->unavailable_resources == 0
            ? "Only already-loaded same-origin resources are included."
            : "Unavailable resources may still need a network connection.",
        64, box.x + box.width - 16, muted, 1, NULL, false);
    draw_fitted_ui_text(pixels, width, height, stride,
              box.x + 16, box.y + box.height - 20,
              recompile ? "X Recompile   Square Open anyway   O Back"
                        : tilefinch_ui_text("X Confirm   O Back"),
              box.x + box.width - 16, muted, 1, false);
}

static const char *ui_tls_guidance_text(unsigned guidance)
{
    switch ((TilefinchTlsGuidance) guidance) {
        case TILEFINCH_TLS_GUIDANCE_TIME:
            return tilefinch_ui_text(
                "Make sure date/time in XMB Settings is correct");
        case TILEFINCH_TLS_GUIDANCE_UNTRUSTED:
            return tilefinch_ui_text("Try another Wi-Fi or update Tilefinch");
        case TILEFINCH_TLS_GUIDANCE_REDIRECTED:
            return tilefinch_ui_text(
                "Secure connection was redirected. Try another Wi-Fi network");
        case TILEFINCH_TLS_GUIDANCE_UNSUPPORTED:
            return tilefinch_ui_text(
                "Secure connection unsupported. Update Tilefinch");
        case TILEFINCH_TLS_GUIDANCE_DETAILS:
            return tilefinch_ui_text("Open Help & diagnostics for details");
        default:
            return "";
    }
}

const char *psp_ui_failure_headline(unsigned diagnostic_code)
{
    switch ((TilefinchDiagnosticCode) diagnostic_code) {
        case TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED:
            return "Not enough memory to open this page";
        case TILEFINCH_DIAGNOSTIC_LIMIT_REACHED:
            return "This page is too large for the PSP";
        case TILEFINCH_DIAGNOSTIC_TIMEOUT:
            return "The site took too long to answer";
        case TILEFINCH_DIAGNOSTIC_NETWORK_FAILED:
            return "Could not reach the site";
        case TILEFINCH_DIAGNOSTIC_PARSE_FAILED:
            return "The page could not be read";
        case TILEFINCH_DIAGNOSTIC_SCRIPT_FAILED:
            return "The page's scripts could not run";
        case TILEFINCH_DIAGNOSTIC_LAYOUT_FAILED:
        case TILEFINCH_DIAGNOSTIC_RENDER_FAILED:
            return "The page could not be drawn";
        default:
            return "Something went wrong opening this page";
    }
}

const char *psp_ui_failure_next_step(unsigned diagnostic_code)
{
    switch ((TilefinchDiagnosticCode) diagnostic_code) {
        case TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED:
            return "Basic view uses less memory";
        case TILEFINCH_DIAGNOSTIC_LIMIT_REACHED:
        case TILEFINCH_DIAGNOSTIC_PARSE_FAILED:
        case TILEFINCH_DIAGNOSTIC_LAYOUT_FAILED:
        case TILEFINCH_DIAGNOSTIC_RENDER_FAILED:
            return "Basic view may still show it";
        case TILEFINCH_DIAGNOSTIC_TIMEOUT:
            return "Retry, or try again later";
        case TILEFINCH_DIAGNOSTIC_NETWORK_FAILED:
            return "Check Wi-Fi, then Retry";
        case TILEFINCH_DIAGNOSTIC_SCRIPT_FAILED:
            return "Turning JavaScript off may help";
        default:
            return "Retry. Diagnostic QR has the details";
    }
}

static TILEFINCH_OUT_OF_LINE void draw_failure_recovery(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {38, 8, width - 76, 256};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 40, 20);
    /* Titled like every other panel, in the theme's text: the fixed
       warning orange read as the retired Ember accent under every theme. */
    draw_text_bold(pixels, width, height, stride,
                   box.x + 15, box.y + 13,
                   ui->failure_recovery_heavy ? "Too heavy for the PSP"
                                              : "Page did not open", 34,
                   text, 2);
    /* A failed load's detail is two catalog lines, its headline and next
       step (psp_ui_failure_headline); any other detail is one line, as
       sent. */
    const char *second = strchr(ui->status, '\n');
    if (second != NULL) {
        char first[PSP_UI_STATUS_CAPACITY];
        size_t length = (size_t) (second - ui->status);
        memcpy(first, ui->status, length);
        first[length] = '\0';
        draw_fitted_ui_text(pixels, width, height, stride, box.x + 15,
            box.y + 48, tilefinch_ui_text(first), box.x + box.width - 15,
            text, 1, false);
        draw_fitted_ui_text(pixels, width, height, stride, box.x + 15,
            box.y + 64, tilefinch_ui_text(second + 1),
            box.x + box.width - 15, muted, 1, false);
    } else {
        draw_text_with_font(
            pixels, width, height, stride, box.x + 15, box.y + 48,
            ui->status, 64, box.x + box.width - 15, muted, 1, NULL, false);
    }
    bool clock_hint = second == NULL && ui->toast_kind == PSP_UI_TOAST_TLS
        && ui->toast_payload == TILEFINCH_TLS_GUIDANCE_TIME;
    if (clock_hint) {
        draw_text_with_font(
            pixels, width, height, stride, box.x + 15, box.y + 64,
            ui_tls_guidance_text(TILEFINCH_TLS_GUIDANCE_TIME), 64,
            box.x + box.width - 15, muted, 1, NULL, false);
    }
    const char *labels[10] = {0};
    size_t count = psp_ui_menu_failure_labels(ui, labels, 10u);
    int top = box.y + (clock_hint || second != NULL ? 86 : 70);
    /* Rows share the space between the detail and the hint bar. */
    int available = box.height - (top - box.y) - 22;
    int row_height = count > 6u ? 23 : 25;
    if (count != 0u && row_height * (int) count > available)
        row_height = available / (int) count;
    for (size_t at = 0; at < count; at++) {
        UiRect row = {box.x + 11, top + (int) at * row_height,
                      box.width - 22, row_height - 2};
        bool selected = ui->menu_selection == at;
        /* The chosen action wears the accent pill, as in the menus. */
        if (selected)
            fill_round_rect(pixels, width, height, stride, row,
                            PSP_THEME_RADIUS_ROW, accent, 4);
        draw_text(pixels, width, height, stride, row.x + 8, row.y + 3,
                  labels[at], 48,
                  selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY, 1);
    }
    draw_fitted_ui_text(pixels, width, height, stride,
              box.x + 15, box.y + box.height - 20,
              tilefinch_ui_text("X Choose   O Return"),
              box.x + box.width - 15, muted, 1, false);
}

static TILEFINCH_OUT_OF_LINE void draw_help_detail(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {52, 24, width - 104, 224};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 43, 20);
    const char *title;
    const char *lines[6] = {NULL, NULL, NULL, NULL, NULL, NULL};
    /* Each line is a whole catalog sentence. The version string, the
       screen size and clock, and "MIT" are the same in every language. */
    if (ui->menu_selection == 2u) {
        title = "Last error summary";
        lines[0] = tilefinch_ui_text("Included first in Diagnostic QR");
        lines[1] = tilefinch_ui_text(
            "Photograph every part to keep the full report.");
    } else if (ui->menu_selection == 3u) {
        title = "Controls guide";
        lines[0] = tilefinch_ui_text("Up/Down selects a menu item.");
        lines[1] = tilefinch_ui_text("X opens or toggles.  O goes back.");
        lines[2] = tilefinch_ui_text("Start opens Address.  Square reloads.");
        lines[3] = tilefinch_ui_text("Select: menu.  L/R: page/category.");
        lines[4] = tilefinch_ui_text("Analog moves the pointer or scrolls.");
        lines[5] = tilefinch_ui_text("Hold Start+Select for page controls.");
    } else if (ui->menu_selection == 4u) {
        title = "Version & system";
        lines[0] = "Tilefinch " TILEFINCH_VERSION_STRING;
        lines[1] = tilefinch_ui_text("Sony PSP release build");
        lines[2] = "480 x 272  |  333 MHz";
    } else {
        title = "Licences";
        lines[0] = "Tilefinch Community License 1.0";
        lines[1] = tilefinch_ui_text(
            "Third-party and font licences are included.");
        lines[2] = "fonts/NOTICES.txt";
    }
    draw_fitted_ui_text(pixels, width, height, stride,
                        box.x + 16, box.y + 14, tilefinch_ui_text(title),
                        box.x + box.width - 16, text, 2, true);
    for (size_t at = 0; at < 6u; at++) {
        if (lines[at] == NULL) continue;
        draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 18,
            box.y + 61 + (int) at * 24, lines[at],
            box.x + box.width - 18,
            at == 0u ? accent : PSP_THEME_TEXT_BODY,
            at == 0u ? 2 : 1, false);
    }
    draw_fitted_ui_text(pixels, width, height, stride,
        box.x + 16, box.y + box.height - 20, tilefinch_ui_text("O Back"),
        box.x + box.width - 16, muted, 2, false);
}

static TILEFINCH_OUT_OF_LINE void draw_tabs(
                      const PspUiState *ui, uint16_t *pixels, int width,
                      int height, int stride, uint16_t panel,
                      uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {52, 8, width - 104, 256};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, box, 40, 19);
    draw_text_bold(pixels, width, height, stride, box.x + 16, box.y + 13,
                   tilefinch_ui_text("Tabs"), 32, text, 2);

    size_t count = ui->tabs == NULL ? 1u : ui->tabs->count;
    if (count == 0 || count > PSP_UI_TAB_LIMIT) count = 1u;
    size_t rows = count
        + (ui->tabs != NULL && ui->tabs->can_create
               && count < PSP_UI_TAB_LIMIT ? 1u : 0u);
    for (size_t at = 0; at < rows; at++) {
        int y = box.y + 46 + (int) at * 34;
        bool selected = at == ui->tab_selection;
        if (selected) {
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 8, y - 3, box.width - 16, 33},
                PSP_THEME_RADIUS_ROW, accent, 4);
        }
        if (at < count) {
            bool active = ui->tabs != NULL
                && at == ui->tabs->active_index;
            char label[PSP_UI_TAB_TITLE_CAPACITY + 8];
            /* Titles are page text, laid out by their own direction, so
               a placeholder is the catalog's logical text. */
            const char *title = ui->tabs == NULL
                ? tilefinch_ui_logical_text("CURRENT PAGE")
                : ui->tabs->titles[at];
            bool hibernated = ui->tabs != NULL
                && (ui->tabs->hibernated_mask & (uint8_t) (1u << at)) != 0;
            snprintf(
                label, sizeof(label), "%s%s",
                title == NULL || title[0] == '\0'
                    ? tilefinch_ui_logical_text("Untitled") : title,
                hibernated ? " [Z]" : "");
            bool has_thumbnail = ui->tabs != NULL
                && (ui->tabs->thumbnail_valid_mask
                    & (uint8_t) (1u << at)) != 0;
            UiRect thumbnail_box = {
                box.x + 13, y - 2,
                PSP_UI_TAB_THUMBNAIL_WIDTH,
                PSP_UI_TAB_THUMBNAIL_HEIGHT
            };
            if (ui->tabs && (ui->tabs->queued_mask & (1u << at))) {
                /* Keep this visible even when the title is shortened. */
                fill_round_rect(pixels, width, height, stride, thumbnail_box,
                                PSP_THEME_RADIUS_ROW, PSP_THEME_SURFACE, 4);
                const char *badge = tilefinch_ui_text("New");
                int w = chrome_text_width_bytes(badge, strlen(badge), 1, true);
                int pad = w < thumbnail_box.width ? (thumbnail_box.width - w) / 2 : 0;
                draw_fitted_ui_text(pixels, width, height, stride,
                    thumbnail_box.x + pad, thumbnail_box.y + 11, badge,
                    thumbnail_box.x + thumbnail_box.width,
                    selected ? PSP_THEME_TEXT : accent, 1, true);
            } else if (has_thumbnail) {
                const uint16_t *thumbnail = ui->tabs->thumbnails[at];
                /* Copied, not drawn: placed by hand in a mirrored panel,
                   and the page's picture itself never turns. */
                UiRect placed = ui_mirrored(thumbnail_box);
                int left = placed.x < 0 ? 0 : placed.x;
                int top = placed.y < 0 ? 0 : placed.y;
                int right = placed.x + placed.width;
                int bottom = placed.y + placed.height;
                if (right > width) right = width;
                if (bottom > height) bottom = height;
                if (left < right && top < bottom) {
                    size_t source_x = (size_t) (left - placed.x);
                    size_t row_bytes = (size_t) (right - left)
                        * sizeof(uint16_t);
                    for (int destination_y = top;
                         destination_y < bottom; destination_y++) {
                        size_t source_y =
                            (size_t) (destination_y - thumbnail_box.y);
                        memcpy(
                            pixels + (size_t) destination_y * (size_t) stride
                                + (size_t) left,
                            thumbnail
                                + source_y * PSP_UI_TAB_THUMBNAIL_WIDTH
                                + source_x,
                            row_bytes);
                    }
                }
            } else {
                /*
                 * The placeholder is one letter, so it must be copied out
                 * rather than character-capped: capping a longer title
                 * trips the shared helper's ellipsis path, and with no
                 * maximum_x to stop them the three dots marched out of the
                 * box and landed on the domain line beside it.
                 */
                char initial[8] = "?";
                const char *source = title == NULL || title[0] == '\0'
                    ? "?" : title;
                unsigned codepoint = 0;
                size_t used = font_utf8_next(
                    source, strlen(source), &codepoint);
                if (used != 0 && used < sizeof(initial)) {
                    memcpy(initial, source, used);
                    initial[used] = '\0';
                }
                fill_round_rect(
                    pixels, width, height, stride, thumbnail_box,
                    PSP_THEME_RADIUS_ROW, PSP_THEME_SURFACE, 4);
                int initial_width = chrome_text_width_bytes(
                    initial, strlen(initial), 2, true);
                draw_text_bold(
                    pixels, width, height, stride,
                    thumbnail_box.x
                        + (PSP_UI_TAB_THUMBNAIL_WIDTH - initial_width) / 2,
                    thumbnail_box.y + 10, initial, 1,
                    selected ? PSP_THEME_TEXT : accent, 2);
            }
            if (active) {
                fill_rect(
                    pixels, width, height, stride,
                    (UiRect) {box.x + 9, y - 2, 3, 30},
                    selected ? PSP_THEME_ON_ACCENT : accent, 4);
            }
            draw_page_text(
                pixels, width, height, stride, box.x + 82, y + 3,
                label, 38, box.x + box.width - 14,
                selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT, 1, NULL,
                true);
            const char *domain = ui->tabs == NULL
                ? "" : ui->tabs->domains[at];
            draw_host_text(
                pixels, width, height, stride, box.x + 82, y + 16,
                domain, box.x + box.width - 14,
                /* Was a dark teal companion to the pre-ember accent; on an
                   ember selection fill it hue-clashed. The selected row now
                   uses the on-accent ink its title uses. */
                selected ? PSP_THEME_ON_ACCENT : muted, 1, false);
        } else {
            draw_text(
                pixels, width, height, stride, box.x + 22, y,
                "+  New tab", 12,
                selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY, 1);
        }
    }
    draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16,
        box.y + box.height - 19,
        count > 1u ? tilefinch_ui_text("X Open   Square Close   O Back")
                   : tilefinch_ui_text("X Open   O Back"),
        box.x + box.width - 12, muted, 1, false);
}

static TILEFINCH_OUT_OF_LINE void draw_options(
                      const PspUiState *ui, uint16_t *pixels, int width,
                         int height, int stride, uint16_t panel,
                         uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {42, 17, width - 84, 238};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, box, 43, 20);
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 16, box.y + 14,
        tilefinch_ui_text("Settings"), box.x + box.width - 16, text, 2, true);
    for (size_t at = 0; at < UI_SETTINGS_GROUP_COUNT; at++) {
        int row_y = box.y + 55 + (int) at * 24;
        bool selected = at == ui->options_group_selection;
        if (selected) {
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, row_y - 5, box.width - 20, 23},
                PSP_THEME_RADIUS_ROW, accent, 4);
        }
        draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 20, row_y,
            ui_option_group_at(at), box.x + box.width - 42,
            selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY,
            2, false);
        draw_text_right_aligned(
            pixels, width, height, stride, box.x + box.width - 20,
            row_y, ">", 1,
            selected ? PSP_THEME_ON_ACCENT : accent, 2, true);
    }
    draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16,
        box.y + box.height - 20, tilefinch_ui_text("X Open   O Back"),
        box.x + box.width - 14, muted, 2, false);
}

static const char *ui_video_language_name(unsigned language)
{
    switch ((BrowserVideoLanguage) language) {
        case BROWSER_VIDEO_LANGUAGE_SYSTEM: return "PSP system";
        case BROWSER_VIDEO_LANGUAGE_ORIGINAL: return "Original";
        case BROWSER_VIDEO_LANGUAGE_ENGLISH: return "English";
        case BROWSER_VIDEO_LANGUAGE_SPANISH: return "Spanish";
        case BROWSER_VIDEO_LANGUAGE_FRENCH: return "French";
        case BROWSER_VIDEO_LANGUAGE_GERMAN: return "German";
        case BROWSER_VIDEO_LANGUAGE_ITALIAN: return "Italian";
        case BROWSER_VIDEO_LANGUAGE_PORTUGUESE: return "Portuguese";
        case BROWSER_VIDEO_LANGUAGE_JAPANESE: return "Japanese";
        case BROWSER_VIDEO_LANGUAGE_KOREAN: return "Korean";
        case BROWSER_VIDEO_LANGUAGE_CHINESE_SIMPLIFIED:
            return "Chinese (S)";
        case BROWSER_VIDEO_LANGUAGE_CHINESE_TRADITIONAL:
            return "Chinese (T)";
        case BROWSER_VIDEO_LANGUAGE_RUSSIAN: return "Russian";
        case BROWSER_VIDEO_LANGUAGE_COUNT:
        default: return "PSP system";
    }
}

static const char *ui_subtitle_language_name(unsigned language)
{
    if (language == BROWSER_SUBTITLE_LANGUAGE_SYSTEM) return "PSP system";
    if (language == BROWSER_SUBTITLE_LANGUAGE_SAME_AS_AUDIO)
        return "Same as audio";
    return ui_video_language_name(language);
}

static const char *ui_alternate_language_name(unsigned language)
{
    return language == BROWSER_ALTERNATE_LANGUAGE_NONE
        ? "None" : ui_video_language_name(language);
}

static const char *ui_subtitle_size_name(unsigned size)
{
    return size == BROWSER_SUBTITLE_SIZE_SMALL ? "Small" : "Standard";
}

static const char *ui_subtitle_background_name(unsigned background)
{
    return background == BROWSER_SUBTITLE_BACKGROUND_SHADOW
        ? "Shadow" : "Box";
}

static TILEFINCH_OUT_OF_LINE void ui_option_row_presentation(
    const PspUiState *ui, size_t selection, const char **label,
    const char **value, char *formatted, size_t formatted_size)
{
    UiOptionId option = ui_option_id(selection);
    const char *fixed_label = ui_option_desc(option)->label;
    *label = fixed_label == NULL ? "" : fixed_label;
    *value = "";
    if (formatted_size != 0u) formatted[0] = '\0';
    switch (option) {
        case UI_OPTION_BROWSER_UI_SCALE:
            *value = ui->browser_ui_scale >= 2u ? "Large" : "Compact";
            break;
        case UI_OPTION_PAGE_FONT_PERCENT:
            *label = (ui->reader_mode || ui->basic_mode)
                ? "Extracted text" : "Web pages";
            snprintf(formatted, formatted_size, "%u%%", ui->page_font_percent);
            *value = formatted;
            break;
        case UI_OPTION_PAGE_ZOOM:
            snprintf(formatted, formatted_size, "%u%%",
                     ui->page_zoom_percent);
            *value = formatted;
            break;
        case UI_OPTION_READER_FONT:
            *value = ui->reader_font_serif ? "Serif" : "Sans";
            break;
        case UI_OPTION_WEB_FONTS:
            *value = ui->web_font_mode == WEB_FONTS_ON ? "On"
                : ui->web_font_mode == WEB_FONTS_OFF ? "Off" : "Smart";
            break;
        case UI_OPTION_REMEMBER_READER_SCALE:
            *value = ui->remember_reader_site_scale ? "Per site" : "Off";
            break;
        case UI_OPTION_READER_AUTO_MODE:
            *value = ui->reader_auto_mode ? "On" : "Off";
            break;
        case UI_OPTION_HEAVY_PAGES:
            *value = ui->heavy_pages_mode == BROWSER_HEAVY_PAGES_RUN
                ? "Run"
                : (ui->heavy_pages_mode == BROWSER_HEAVY_PAGES_BASIC
                       ? "Basic view" : "Ask");
            break;
        case UI_OPTION_LINK_HINT:
            *value = ui->link_hint ? "On" : "Off";
            break;
        case UI_OPTION_READING:
            *value = ui->reading_enabled ? "On" : "Off";
            break;
        case UI_OPTION_IMAGE_MODE:
            *value = image_modes[ui->image_mode];
            break;
        case UI_OPTION_FEED_VIEW:
            *value = feed_modes[ui->feed_mode];
            break;
        case UI_OPTION_BASIC_FALLBACK:
            *value = ui->basic_fallback_mode == BROWSER_BASIC_FALLBACK_ASK
                ? "Ask"
                : (ui->basic_fallback_mode == BROWSER_BASIC_FALLBACK_OFF
                       ? "Off" : "Automatic");
            break;
        case UI_OPTION_CUSTOM_HOMEPAGE:
            *value = ui->custom_homepage_enabled ? "My links" : "Built-in";
            break;
        case UI_OPTION_HISTORY:
            *value = ui->history_enabled ? "On" : "Off";
            break;
        case UI_OPTION_RESTORE_LAST_PAGE:
            *value = ui->restore_last_page ? "On" : "Off";
            break;
        case UI_OPTION_TAB_HIBERNATION:
            *value = ui->tab_hibernation_enabled ? "On" : "Off";
            break;
        case UI_OPTION_EXPERIMENTAL:
            *value = ">";
            break;
        case UI_OPTION_ANALOG_CURSOR:
            *value = ui->analog_cursor_enabled ? "On" : "Off";
            break;
        case UI_OPTION_JAVASCRIPT:
            *value = ui->javascript_enabled ? "On" : "Off";
            break;
        case UI_OPTION_SITE_JAVASCRIPT:
            *value = !ui->javascript_enabled
                ? "Global off" : (ui->site_javascript_enabled ? "On" : "Off");
            break;
        case UI_OPTION_TEXT_ENTRY:
            *value = ui->danzeff_text_input ? "Danzeff" : "PSP OSK";
            break;
        case UI_OPTION_GAMEPAD_FACE_MAPPING:
            *value = ui->gamepad_circle_primary ? "O primary" : "X primary";
            break;
        case UI_OPTION_QUICK_LEFT:
        case UI_OPTION_QUICK_RIGHT: {
            bool right = option == UI_OPTION_QUICK_RIGHT;
            snprintf(formatted, formatted_size, "%s  %s", right ? "R" : "L", tilefinch_ui_text("Search"));
            *label = formatted;
            *value = browser_quick_search_name(right ? ui->quick_right : ui->quick_left);
            break;
        }
        case UI_OPTION_SEARCH_URL:
            snprintf(formatted, formatted_size, "%s URL", tilefinch_ui_text("Search"));
            *label = formatted;
            *value = ui->has_search_url ? "Edit" : "Set";
            break;
        case UI_OPTION_SEARCH_ENGINE:
            *value = ui_search_engine_name(ui->search_engine);
            break;
        case UI_OPTION_COLOR_MODE:
            *value = ui->color_mode == BROWSER_COLOR_MODE_DARK
                ? "Dark" : (ui->color_mode == BROWSER_COLOR_MODE_LIGHT
                                ? "Light" : "Auto");
            break;
        case UI_OPTION_CHROME_THEME:
            *value = ui_chrome_theme_name((BrowserChromeTheme) ui->chrome_theme);
            break;
        case UI_OPTION_LANGUAGE_AND_EMOJI:
            *value = ">";
            break;
        case UI_OPTION_VIDEO_SCALING:
            *value = ui->video_scaling_sharp ? "Sharp" : "Smooth";
            break;
        case UI_OPTION_ROTATE_HINT:
            *value = ui->rotate_hint_always ? "Always" : "Auto";
            break;
        case UI_OPTION_YOUTUBE_QUALITY:
            snprintf(formatted, formatted_size, "%up",
                     ui->youtube_240p ? 240u : 360u);
            *value = formatted;
            break;
        case UI_OPTION_VIDEO_LANGUAGE:
            *value = ">";
            break;
        case UI_OPTION_YOUTUBE_AUDIO_ONLY:
            *value = ui->youtube_audio_only ? "On" : "Off";
            break;
        case UI_OPTION_YOUTUBE_RESULTS:
            *value = ui->youtube_compact_results ? "Compact" : "Detailed";
            break;
        case UI_OPTION_YOUTUBE_CHANNEL_BANNERS:
            *value = ui->youtube_channel_banners ? "Show" : "Hide";
            break;
        case UI_OPTION_VIDEO_STARTUP_BUFFERING:
            *value = ui->video_startup_buffering ? "Buffered" : "Immediate";
            break;
        case UI_OPTION_RESUME_DOWNLOADS:
            *value = ui->resume_offline_downloads ? "On" : "Off";
            break;
        case UI_OPTION_SAVE_PLAYBACK_POSITIONS:
            *value = ui->save_playback_positions ? "On" : "Off";
            break;
        case UI_OPTION_CLEAR_PLAYBACK_POSITIONS:
            *value = ">";
            break;
        case UI_OPTION_CONTENT_BLOCKER: {
            const char *mode = ui->content_blocker_mode == CONTENT_BLOCKER_BASIC
                ? "Basic" : (ui->content_blocker_mode == CONTENT_BLOCKER_CUSTOM
                                ? "Custom" : "Off");
            char count[12];
            if (ui->total_requests_blocked >= UINT64_C(1000000))
                snprintf(count, sizeof(count), "%lluM", (unsigned long long)
                         (ui->total_requests_blocked / UINT64_C(1000000)));
            else if (ui->total_requests_blocked >= UINT64_C(1000))
                snprintf(count, sizeof(count), "%lluK", (unsigned long long)
                         (ui->total_requests_blocked / UINT64_C(1000)));
            else
                snprintf(count, sizeof(count), "%llu",
                         (unsigned long long) ui->total_requests_blocked);
            const char *pieces[] = {tilefinch_ui_text(mode), " / ", count};
            *value = psp_ui_join_reading_order(formatted, formatted_size,
                                               pieces, 3u);
            break;
        }
        case UI_OPTION_COSMETIC_HIDING:
            *value = ui->content_blocker_cosmetic_hiding ? "On" : "Off";
            break;
        case UI_OPTION_PAYWALL_SCRIPTS:
            *value = ui->content_blocker_paywall_scripts ? "Block" : "Allow";
            break;
        case UI_OPTION_SCREEN_TIMEOUT:
            *value = ui->screen_timeout_mode == BROWSER_SCREEN_TIMEOUT_SYSTEM
                ? "Follow system"
                : (ui->screen_timeout_mode == BROWSER_SCREEN_TIMEOUT_ALWAYS_ON
                    ? "Always on" : "Smart");
            break;
        case UI_OPTION_PAGE_ARROW_KEYS:
            *value = ui->page_arrow_keys ? "On" : "Off";
            break;
        case UI_OPTION_COOKIE_BANNERS:
            *value = !ui_content_blocker_site_available(ui)
                ? "N/A" : (ui->cookie_banner_hidden ? "Hidden" : "Shown");
            break;
        case UI_OPTION_ALLOW_SITE:
            *value = ui->content_blocker_mode == CONTENT_BLOCKER_OFF
                    || !ui_content_blocker_site_available(ui)
                ? "N/A" : (ui->content_blocker_site_allowed ? "Yes" : "No");
            break;
        case UI_OPTION_LOAD_ALLOWLIST:
            *value = ">";
            break;
        case UI_OPTION_SITE_DATA_ALLOWED:
            *value = ui->site_data_allowed ? "Allow" : "Block";
            break;
        case UI_OPTION_TLS_SESSION_PERSISTENCE:
            *value = ui->tls_session_persistence ? "On" : "Off";
            break;
        case UI_OPTION_MIXED_CONTENT_SITE:
            *value = ui->mixed_content_site_allowed ? "Allow" : "Block";
            break;
        case UI_OPTION_THIRD_PARTY_COOKIES_SITE:
            *value = ui->third_party_cookie_site_allowed ? "Allow" : "Block";
            break;
        case UI_OPTION_NETWORK_PROFILE:
            if (ui->network_profile_label_valid
                && ui->network_profile_label[0] != '\0') {
                *value = ui->network_profile_label;
            } else {
                char number[12];
                snprintf(number, sizeof(number), "%u",
                         ui->network_profile == 0u ? 1u
                                                   : (unsigned) ui->network_profile);
                const char *pieces[] = {tilefinch_ui_text("Profile"), " ",
                                        number};
                *value = psp_ui_join_reading_order(formatted, formatted_size,
                                                   pieces, 3u);
            }
            break;
        case UI_OPTION_DIAGNOSTIC_QR:
            *value = ">";
            break;
        case UI_OPTION_SAVE_DIAGNOSTIC_REPORTS:
            *value = ui->save_diagnostic_reports ? "On" : "Off";
            break;
        case UI_OPTION_WIFI_DIAGNOSTICS:
            *value = ui->wifi_diagnostics ? "Verbose (RAM)" : "Off";
            break;
        case UI_OPTION_YOUTUBE_SIGNIN_DIAGNOSTICS:
            *value = ui->youtube_signin_diagnostics ? "On (RAM)" : "Off";
            break;
        case UI_OPTION_YOUTUBE_TOPICS:
            *value = ui->youtube_topics ? "On" : "Off";
            break;
        case UI_OPTION_YOUTUBE_LOGIN:
            *value = ui->youtube_login_policy == 1u ? "Always"
                : ui->youtube_login_policy == 2u ? "Never" : "Ask";
            break;
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
        case UI_OPTION_POWER_TEST:
            *value = ui->validation_power_test_phase != 0
                ? "Running" : "2 min auto";
            break;
        case UI_OPTION_MEDIA_TEST:
            *value = ui->validation_media_test_phase != 0 ? "Running" : "Auto";
            break;
#endif
        case UI_OPTION_UPDATE_CHECK:
            *value = ui->update_check_enabled ? "On" : "Off";
            break;
        case UI_OPTION_UPDATE:
            *value = ui->update_release_available ? "New" : ">";
            break;
        case UI_OPTION_SITE_DATA:
            *value = ">";
            break;
    }
}

static TILEFINCH_OUT_OF_LINE void draw_option_items(
                              const PspUiState *ui, uint16_t *pixels,
                              int width, int height, int stride,
                              uint16_t panel, uint16_t accent,
                              uint16_t text, uint16_t muted)
{
    UiRect box = {58, 10, width - 116, 252};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, box, 48, 18);
    draw_ui_settings_heading(pixels, width, height, stride, box,
        ui_option_group_at(ui_option_group_index(
            ui_option_id(ui->options_selection))), text, accent);
    draw_text_right_aligned(
        pixels, width, height, stride, box.x + box.width - 16,
        box.y + 31, tilefinch_ui_text("X or Left/Right change   L/R category   O Back"), 48,
        muted, 1, false);
    size_t group = ui_option_group_index(
        ui_option_id(ui->options_selection));
    size_t group_items[UI_OPTIONS_ITEM_COUNT];
    size_t group_count = 0;
    size_t selected_row = 0;
    for (size_t position = 0; position < UI_OPTIONS_ITEM_COUNT; position++) {
        size_t at = ui_option_at_display(position);
        if (ui_option_group_index(ui_option_id(at)) != group) continue;
        if (at == ui->options_selection) selected_row = group_count;
        group_items[group_count++] = at;
    }
    size_t first = 0;
    if (selected_row >= UI_OPTIONS_VISIBLE_ROWS)
        first = selected_row - UI_OPTIONS_VISIBLE_ROWS + 1u;
    size_t maximum_first = group_count > UI_OPTIONS_VISIBLE_ROWS
        ? group_count - UI_OPTIONS_VISIBLE_ROWS : 0u;
    if (first > maximum_first) first = maximum_first;
    size_t end = first + UI_OPTIONS_VISIBLE_ROWS;
    if (end > group_count) end = group_count;
    const int row_spacing = 23;
    const int row_height = 21;
    /* A group that fits on one screen reserves no right gutter, so its values
       and selection pill run to a normal margin. Only a scrolling group gives
       up a narrow strip on the right for its (smaller) chevrons; values and
       the pill stop short of it so neither can merge with an arrow. */
    bool scrolls = first != 0 || end != group_count;
    const int value_right = box.x + box.width - (scrolls ? 46 : 16);
    const int pill_width = box.width - (scrolls ? 48 : 20);
    const int scroll_gutter_x = box.x + box.width - 17;
    for (size_t row = first; row < end; row++) {
        size_t at = group_items[row];
        const char *label = "";
        const char *value = "";
        char formatted[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 16];
        ui_option_row_presentation(
            ui, at, &label, &value, formatted, sizeof(formatted));
        int row_y = box.y + 60 + (int) (row - first) * row_spacing;
        bool selected = at == ui->options_selection;
        if (selected)
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {
                    box.x + 10, row_y - 4, pill_width, row_height
                },
                PSP_THEME_RADIUS_ROW, accent, 4);
        /* Clear playback positions acts on one press. */
        bool destructive =
            ui_option_id(at) == UI_OPTION_CLEAR_PLAYBACK_POSITIONS;
        draw_ui_label_value(
            pixels, width, height, stride, box.x + 18, value_right, row_y,
            tilefinch_ui_text(label), ui_option_id(at) == UI_OPTION_NETWORK_PROFILE
                ? value : tilefinch_ui_text(value),
            selected ? PSP_THEME_ON_ACCENT
                : (destructive ? PSP_THEME_DANGER : PSP_THEME_TEXT_BODY),
            selected ? PSP_THEME_ON_ACCENT : accent, 2);
    }
    if (first != 0)
        draw_vertical_chevron(
            pixels, width, height, stride,
            scroll_gutter_x, box.y + 63, -1, muted, 3);
    if (end < group_count)
        draw_vertical_chevron(
            pixels, width, height, stride,
            scroll_gutter_x,
            box.y + 63
                + ((int) UI_OPTIONS_VISIBLE_ROWS - 1) * row_spacing,
            1, muted, 3);
    draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16, box.y + box.height - 18,
        tilefinch_ui_text(
            ui_option_description(ui_option_id(ui->options_selection))),
        box.x + box.width - 16, muted, 1, false);
}

static TILEFINCH_OUT_OF_LINE void draw_experimental_options(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t panel, uint16_t accent, uint16_t text,
    uint16_t muted)
{
    /* The optional component row made this a full-height menu. Keep every
       highlight above the fixed hint band in both shipping and validation
       builds; a shorter panel caused the last rows to overlap the footer. */
    UiRect box = {42, 14, width - 84, 244};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
                        box.y + 14, tilefinch_ui_text("Experimental"),
                        box.x + box.width - 16, text, 2, true);
    /* Each row is a catalog name and its catalog value, joined in reading
       order. */
    enum { ROW_BYTES = 2u * TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 16u };
    char voice[ROW_BYTES], model[ROW_BYTES], search[ROW_BYTES],
        memory[ROW_BYTES], updates[ROW_BYTES], developer[ROW_BYTES],
        channels[ROW_BYTES];
    const char *voice_pieces[] = {
        tilefinch_ui_text("Voice input"), "  ",
        tilefinch_ui_text(ui->experimental_voice_input ? "On" : "Off")};
    psp_ui_join_reading_order(voice, sizeof(voice), voice_pieces, 3u);
    const char *search_pieces[] = {
        tilefinch_ui_text("Voice search"),
        ui->experimental_voice_input ? "..." : "  (",
        ui->experimental_voice_input ? NULL : tilefinch_ui_text("Off"),
        ui->experimental_voice_input ? NULL : ")"};
    psp_ui_join_reading_order(search, sizeof(search), search_pieces, 4u);
    const char *memory_pieces[] = {
        tilefinch_ui_text("Voice memory"), " ",
        tilefinch_ui_text(ui->adaptive_voice_memory ? "Adaptive" : "Full")};
    psp_ui_join_reading_order(memory, sizeof(memory), memory_pieces, 3u);
    static const char *const model_states[] = {
        "Checking...", "Not installed", "Checking...", "Downloading...",
        "Installing...", "Installed", "Try again", "Legacy slot model"
    };
    unsigned model_phase = ui->voice_component_phase;
    if (model_phase >= sizeof(model_states) / sizeof(model_states[0]))
        model_phase = 0;
    char percent[8];
    const char *model_state = tilefinch_ui_text(model_states[model_phase]);
    if (ui->voice_component_remove_confirmation) {
        model_state = tilefinch_ui_text("Remove?");
    } else if ((model_phase == PSP_UI_VOICE_COMPONENT_DOWNLOADING
                || model_phase == PSP_UI_VOICE_COMPONENT_INSTALLING)
               && ui->voice_component_progress_plus_one != 0) {
        snprintf(percent, sizeof(percent), "%d%%",
                 ((int) ui->voice_component_progress_plus_one - 1) / 10);
        model_state = percent;
    } else if (model_phase == PSP_UI_VOICE_COMPONENT_NOT_INSTALLED) {
        model_state = tilefinch_ui_text("Download (9.1 MB)");
    }
    const char *model_pieces[] = {
        tilefinch_ui_text("Voice model"), "  ", model_state};
    psp_ui_join_reading_order(model, sizeof(model), model_pieces, 3u);
    const char *updates_pieces[] = {
        tilefinch_ui_text(ui->update_channel == BROWSER_UPDATE_CHANNEL_DEVELOPER
                              ? "Updates" : "Update channel"), "  ",
        tilefinch_ui_text(
            ui->update_channel == BROWSER_UPDATE_CHANNEL_DEVELOPER
                ? "Dev URL (untrusted)"
                : (ui->update_channel == BROWSER_UPDATE_CHANNEL_BETA
                       ? "Beta" : "Stable"))};
    psp_ui_join_reading_order(updates, sizeof(updates), updates_pieces, 3u);
    const char *developer_pieces[] = {
        tilefinch_ui_text("Developer URL"), "  ",
        tilefinch_ui_text(ui->developer_update_available ? "Edit" : "Set"),
        "..."};
    psp_ui_join_reading_order(developer, sizeof(developer),
                              developer_pieces, 4u);
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
    char decoder[48];
    snprintf(decoder, sizeof(decoder), "%s  %s",
             ui->experimental_decoder_restart_prompt
                 ? "Restart to apply?" : "Video decoder",
             ui->experimental_decoder_restart_prompt
                 ? "X Yes  O Later"
                 : psp_media_wide_program_choice(
                       ui->experimental_decoder_choice
                       % PSP_MEDIA_WIDE_PROGRAM_CHOICE_COUNT));
#endif
    const char *channel_pieces[] = {
        "YouTube channel switching", "  ",
        tilefinch_ui_text(ui->youtube_channel_switching ? "On" : "Off")};
    psp_ui_join_reading_order(channels, sizeof(channels), channel_pieces, 3u);
    const char *rows[UI_EXPERIMENTAL_OPTIONS_ITEM_COUNT] = {
        voice, model, search, memory, updates, developer,
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
        decoder,
#endif
        channels
    };
    for (size_t at = 0; at < UI_EXPERIMENTAL_OPTIONS_ITEM_COUNT; at++) {
        int row_y = box.y + 55 + (int) at * 21;
        if (at == ui->experimental_options_selection) {
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, row_y - 5, box.width - 20, 20},
                PSP_THEME_RADIUS_ROW, accent, 4);
        }
        draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 18, row_y,
            rows[at], box.x + box.width - 14,
            at == ui->experimental_options_selection
                ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY,
            2, false);
    }
    const char *hint = ui->experimental_options_selection == 5
        ? "X Edit URL   O Back" : "X Select   O Back";
    if (ui->experimental_options_selection == 1) {
        hint = ui->voice_component_remove_confirmation
            ? "X Remove model   O Cancel"
                   : (ui->voice_component_phase == PSP_UI_VOICE_COMPONENT_READY
                   ? "X Remove model   O Back"
                   : ui->voice_component_phase
                              == PSP_UI_VOICE_COMPONENT_LEGACY
                          ? "X Download shared copy   O Back"
                   : (ui->voice_component_phase
                              == PSP_UI_VOICE_COMPONENT_CHECKING
                          || ui->voice_component_phase
                              == PSP_UI_VOICE_COMPONENT_DOWNLOADING
                          || ui->voice_component_phase
                              == PSP_UI_VOICE_COMPONENT_INSTALLING
                          ? "X Cancel   O Back"
                          : "X Download 9.1 MB   O Back"));
    }
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
    if (ui->experimental_decoder_restart_prompt)
        hint = "X Restart now   O Apply next launch";
    else if (ui->experimental_options_selection
             == UI_EXPERIMENTAL_ROW_VIDEO_DECODER)
        hint = "Left/Right choose   X Save   O Back";
#endif
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
              box.y + box.height - 22, tilefinch_ui_text(hint),
              box.x + box.width - 16, muted, 2, false);
}

static const char *ui_glyph_language_name(unsigned language)
{
    switch ((BrowserGlyphLanguage) language) {
        case BROWSER_GLYPH_LANGUAGE_JAPANESE: return "Japanese";
        case BROWSER_GLYPH_LANGUAGE_CHINESE_SIMPLIFIED:
            return "Chinese (Simplified)";
        case BROWSER_GLYPH_LANGUAGE_CHINESE_TRADITIONAL:
            return "Chinese (Traditional)";
        case BROWSER_GLYPH_LANGUAGE_KOREAN: return "Korean";
        case BROWSER_GLYPH_LANGUAGE_CYRILLIC: return "Cyrillic";
        case BROWSER_GLYPH_LANGUAGE_LATIN_EXTENDED:
            return "Extended Latin";
        case BROWSER_GLYPH_LANGUAGE_ARABIC: return "Arabic";
        case BROWSER_GLYPH_LANGUAGE_HEBREW: return "Hebrew";
        case BROWSER_GLYPH_LANGUAGE_DEVANAGARI: return "Devanagari (Hindi)";
        case BROWSER_GLYPH_LANGUAGE_BENGALI_ASSAMESE: return "Bengali-Assamese";
        case BROWSER_GLYPH_LANGUAGE_COUNT:
        case BROWSER_GLYPH_LANGUAGE_EMBEDDED:
        default: return "Embedded";
    }
}

/* A translated "Downloading"/"Installing" (up to 35 bytes in the v11
   catalogs) plus " 100%" and the terminator, with headroom for a longer
   future translation. */
#define UI_GLYPH_PACK_STATE_BYTES 64u

static const char *ui_glyph_pack_state(
    const PspUiState *ui, TilefinchGlyphPack pack,
    char output[UI_GLYPH_PACK_STATE_BYTES])
{
    unsigned phase = ui->glyph_operation_pack == (unsigned) pack
        ? ui->glyph_component_phase : PSP_UI_GLYPH_COMPONENT_UNKNOWN;
    if ((phase == PSP_UI_GLYPH_COMPONENT_DOWNLOADING
         || phase == PSP_UI_GLYPH_COMPONENT_INSTALLING)
        && ui->glyph_component_progress_plus_one != 0) {
        char percent[8];
        snprintf(percent, sizeof(percent), "%d%%",
                 ((int) ui->glyph_component_progress_plus_one - 1) / 10);
        const char *pieces[] = {
            phase == PSP_UI_GLYPH_COMPONENT_DOWNLOADING
                ? tilefinch_ui_text("Downloading")
                : tilefinch_ui_text("Installing"),
            " ", percent
        };
        return psp_ui_join_reading_order(output, UI_GLYPH_PACK_STATE_BYTES,
                                         pieces, 3u);
    }
    switch ((PspUiGlyphComponentPhase) phase) {
        case PSP_UI_GLYPH_COMPONENT_CHECKING: return "Checking...";
        case PSP_UI_GLYPH_COMPONENT_DOWNLOADING: return "Downloading...";
        case PSP_UI_GLYPH_COMPONENT_INSTALLING: return "Installing...";
        case PSP_UI_GLYPH_COMPONENT_ERROR: return "Try again";
        default:
            return (ui->glyph_installed_mask & (1u << (unsigned) pack)) != 0
                ? "Installed" : "Not installed";
    }
}

static TILEFINCH_OUT_OF_LINE void draw_theme_options(
    const PspUiState *ui, uint16_t *pixels, int width, int height, int stride,
    uint16_t accent, uint16_t text, uint16_t muted)
{
    const PspUiThemeCatalog *catalog = psp_ui_theme_catalog_bound();
    const size_t builtins = BROWSER_CHROME_THEME_CUSTOM;
    size_t custom_count = psp_ui_theme_catalog_count(catalog);
    size_t count = builtins + custom_count;
    UiRect box = {58, 10, width - 116, 252};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 48, 18);
    draw_ui_settings_heading(pixels, width, height, stride, box,
        tilefinch_ui_text("Themes"), text, accent);
    draw_text_right_aligned(pixels, width, height, stride,
                            box.x + box.width - 16, box.y + 31,
                            tilefinch_ui_text("X Apply   O Back"), 48, muted,
                            1, false);

    size_t selected = ui->data_options_selection;
    if (selected >= count) selected = 0u;
    size_t first = selected >= UI_OPTIONS_VISIBLE_ROWS
        ? selected - UI_OPTIONS_VISIBLE_ROWS + 1u : 0u;
    size_t maximum_first = count > UI_OPTIONS_VISIBLE_ROWS
        ? count - UI_OPTIONS_VISIBLE_ROWS : 0u;
    if (first > maximum_first) first = maximum_first;
    size_t end = first + UI_OPTIONS_VISIBLE_ROWS;
    if (end > count) end = count;
    size_t active_custom = psp_ui_theme_catalog_selected(catalog);
    for (size_t row = first; row < end; row++) {
        bool row_selected = row == selected;
        bool custom = row >= builtins;
        size_t custom_index = custom ? row - builtins : 0u;
        const char *label = custom
            ? psp_ui_theme_catalog_label(catalog, custom_index)
            : ui_chrome_theme_name((BrowserChromeTheme) row);
        const PspUiThemePalette *palette = custom ? NULL
            : psp_ui_theme_palette((BrowserChromeTheme) row);
        uint16_t row_accent = custom
            ? psp_ui_theme_catalog_accent(catalog, custom_index)
            : palette->accent;
        bool active = custom
            ? ui->chrome_theme == BROWSER_CHROME_THEME_CUSTOM
                && active_custom == custom_index
            : ui->chrome_theme == row;
        int row_y = box.y + 60 + (int) (row - first) * 23;
        if (row_selected)
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, row_y - 4, box.width - 20, 21},
                PSP_THEME_RADIUS_ROW, accent, 4);
        fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {box.x + box.width - 48, row_y - 1, 18, 10},
            PSP_THEME_RADIUS_CHIP, row_accent, 4);
        const char *active_label = tilefinch_ui_text("Active");
        int label_right = box.x + box.width - 82;
        if (active) {
            int active_left = box.x + box.width - 58
                - chrome_text_width_bytes(active_label, strlen(active_label), 1, true);
            if (label_right > active_left - 10) label_right = active_left - 10;
        }
        draw_text_with_font(
            pixels, width, height, stride, box.x + 18, row_y,
            label == NULL ? tilefinch_ui_text("Unnamed") : label,
            TILEFINCH_UI_TRANSLATION_BYTES, label_right,
            row_selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY,
            2, NULL, false);
        if (active)
            draw_text_right_aligned(
                pixels, width, height, stride, box.x + box.width - 58,
                row_y, active_label, TILEFINCH_UI_TRANSLATION_BYTES,
                row_selected ? PSP_THEME_ON_ACCENT : accent, 1, true);
    }
    const char *hint = custom_count == 0u
        ? "Copy .tfth files into data/themes"
        : (psp_ui_theme_catalog_truncated(catalog)
               ? "Showing first 12 valid theme files"
               : "Built-ins and downloaded theme files");
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
                        box.y + box.height - 18, tilefinch_ui_text(hint),
                        box.x + box.width - 16, muted, 1, false);
}

static TILEFINCH_OUT_OF_LINE void draw_glyph_options(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t panel, uint16_t accent, uint16_t text,
    uint16_t muted)
{
    UiRect box = {42, 14, width - 84, 244};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    draw_fitted_ui_text(pixels, width, height, stride,
                   box.x + 16, box.y + 14,
                   tilefinch_ui_text("Language & emoji"),
                   box.x + box.width - 16, text, 2, true);
    TilefinchGlyphPack language_pack = TILEFINCH_GLYPH_PACK_JAPANESE;
    bool downloadable = tilefinch_glyph_pack_for_language(
        ui->glyph_language, &language_pack);
    char language_state[UI_GLYPH_PACK_STATE_BYTES];
    char emoji_state[UI_GLYPH_PACK_STATE_BYTES];
    const TilefinchUiLanguageSpec *locale = tilefinch_ui_language_spec(ui->ui_language);
    const char *labels[UI_GLYPH_OPTION_ROWS] = {
        "Page glyphs", "Emoji", "Language pack", "Color emoji pack",
        "Offer language packs", "Reset declined offers", "Interface language"
    };
    const char *values[UI_GLYPH_OPTION_ROWS] = {
        ui_glyph_language_name(ui->glyph_language),
        ui->color_emoji ? "Color pack" : "Embedded",
        downloadable ? ui_glyph_pack_state(ui, language_pack, language_state) : "Built-in",
        ui_glyph_pack_state(ui, TILEFINCH_GLYPH_PACK_COLOR_EMOJI, emoji_state),
        ui->glyph_offers_off ? "Off" : "Ask", "", locale ? locale->label : "English"
    };
    for (size_t at = 0; at < UI_GLYPH_OPTION_ROWS; at++) {
        int row_y = box.y + 54 + (int) at * 24;
        bool selected = at == ui->glyph_options_selection;
        if (selected)
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, row_y - 5, box.width - 20, 24},
                PSP_THEME_RADIUS_ROW, accent, 4);
        draw_ui_label_value(
            pixels, width, height, stride, box.x + 18, box.x + box.width - 14, row_y,
            tilefinch_ui_text(labels[at]), tilefinch_ui_text(values[at]),
            selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY,
            selected ? PSP_THEME_ON_ACCENT : accent, 2);
    }
    const char *hint = "Left/Right choose   O Back";
    if (ui->glyph_options_selection == 6u) {
        hint = "X Install language   O Back";
    } else if (ui->glyph_options_selection == 5u) {
        hint = "X Reset   O Back";
    } else if (ui->glyph_options_selection == 2u
               || ui->glyph_options_selection == 3u) {
        TilefinchGlyphPack pack = ui->glyph_options_selection == 2u
            ? language_pack : TILEFINCH_GLYPH_PACK_COLOR_EMOJI;
        bool available = ui->glyph_options_selection != 2u || downloadable;
        bool active = available
            && ui->glyph_operation_pack == (unsigned) pack
            && (ui->glyph_component_phase
                    == PSP_UI_GLYPH_COMPONENT_CHECKING
                || ui->glyph_component_phase
                    == PSP_UI_GLYPH_COMPONENT_DOWNLOADING
                || ui->glyph_component_phase
                    == PSP_UI_GLYPH_COMPONENT_INSTALLING);
        bool installed = available
            && (ui->glyph_installed_mask & (1u << (unsigned) pack)) != 0;
        if (!available) hint = "Choose a language above   O Back";
        else if (active) hint = "X Cancel   O Back";
        else if (ui->glyph_component_remove_confirmation)
            hint = "Square remove   O Cancel";
        else if (installed) hint = "X Check update   Square remove";
        else hint = "X Download pack   O Back";
    }
    draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16,
        box.y + box.height - 22, tilefinch_ui_text(hint),
        box.x + box.width - 14, muted, 1, false);
}

static TILEFINCH_OUT_OF_LINE void draw_video_language_options(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t panel, uint16_t accent, uint16_t text,
    uint16_t muted)
{
    UiRect box = {42, 30, width - 84, 210};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    draw_ui_settings_heading(pixels, width, height, stride, box,
        tilefinch_ui_text("Audio & subtitles"), text, accent);
    static const char *const labels[5] = {
        "Audio language", "Subtitle language", "Alternate language",
        "Subtitle size", "Subtitle background"
    };
    const char *values[5] = {
        ui_video_language_name(ui->video_language),
        ui_subtitle_language_name(ui->subtitle_language),
        ui_alternate_language_name(ui->alternate_language),
        ui_subtitle_size_name(ui->subtitle_size),
        ui_subtitle_background_name(ui->subtitle_background)
    };
    for (size_t at = 0; at < 5u; at++) {
        int row_y = box.y + 51 + (int) at * 27;
        bool selected = at == ui->data_options_selection;
        if (selected)
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, row_y - 5, box.width - 20, 22},
                PSP_THEME_RADIUS_ROW, accent, 4);
        uint16_t color = selected ? PSP_THEME_ON_ACCENT
                                  : PSP_THEME_TEXT_BODY;
        draw_ui_label_value(pixels, width, height, stride, box.x + 18,
            box.x + box.width - 18, row_y, tilefinch_ui_text(labels[at]),
            tilefinch_ui_text(values[at]), color, color, 1);
    }
    draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16,
        box.y + box.height - 22, tilefinch_ui_text("Left/Right choose   O Back"),
        box.x + box.width - 14, muted, 1, false);
}

static TILEFINCH_OUT_OF_LINE void draw_update(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t panel, uint16_t accent, uint16_t text,
    uint16_t muted)
{
    UiRect box = {42, 14, width - 84, 244};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, box, 41, 18);
    int right = box.x + box.width - 14;
    draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16, box.y + 14,
        tilefinch_ui_text("Tilefinch update"), right, text, 2, false);
    /* The status, notes and button label are English keys; messages built
       from runtime text (a version, a server error) have none and stay as
       they are. */
    char current[128];
    const char *version[] = {
        tilefinch_ui_text("Current version"), "  ",
        ui->update_version[0] == '\0'
            ? tilefinch_ui_text("Unknown") : ui->update_version
    };
    psp_ui_join_reading_order(current, sizeof(current), version, 3u);
    draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16, box.y + 56,
        current, right, PSP_THEME_TEXT_BODY, 2, false);
    draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16, box.y + 80,
        tilefinch_ui_text(ui->update_status), right, accent, 2, false);
    if (ui->update_notes[0] != '\0') {
        draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 16, box.y + 101,
            tilefinch_ui_text(ui->update_notes), right,
            PSP_THEME_TEXT_BODY, 2, false);
    }
    if (ui->update_progress_per_mille >= 0) {
        UiRect track = {box.x + 16, box.y + 119, box.width - 32, 8};
        fill_round_rect(
            pixels, width, height, stride, track, PSP_THEME_RADIUS_CHIP,
            PSP_THEME_SURFACE, 4);
        int filled = track.width * ui->update_progress_per_mille / 1000;
        if (filled > 0) {
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {track.x, track.y, filled, track.height},
                PSP_THEME_RADIUS_CHIP, accent, 4);
        }
    }
    if (ui->update_primary_label[0] != '\0') {
        /* Disabled is a surface with faint ink, never a filled button in a
           colour that still invites the press. */
        fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {box.x + 16, box.y + box.height - 48,
                      box.width - 32, 25},
            PSP_THEME_RADIUS_CHIP,
            ui->update_primary_enabled ? accent : PSP_THEME_SURFACE, 4);
        draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 28,
            box.y + box.height - 42,
            tilefinch_ui_text(ui->update_primary_label),
            box.x + box.width - 28,
            ui->update_primary_enabled
                ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_FAINT, 2, false);
    }
    if (ui->update_discard_enabled
        || (!ui->update_cancel_enabled
            && ui->update_channel == BROWSER_UPDATE_CHANNEL_STABLE)) {
        draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 16,
            box.y + box.height - 15,
            tilefinch_ui_text(ui->update_discard_enabled
                                  ? "Square Discard   O Back"
                                  : "Square Versions   O Back"),
            right, muted, 1, false);
    } else {
        draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 16,
            box.y + box.height - 18,
            tilefinch_ui_text(ui->update_cancel_enabled ? "O Stop" : "O Back"),
            right, muted, 2, false);
    }
}

static TILEFINCH_OUT_OF_LINE void draw_update_versions(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {70, 14, width - 140, 244};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    int right = box.x + box.width - 14;
    /* The range counter ("1-6 of 9") keeps its place at the right. */
    draw_fitted_ui_text(pixels, width, height, stride,
                        box.x + 16, box.y + 14,
                        tilefinch_ui_text("Previous versions"),
                        ui->update_history_count > 6u
                            ? box.x + box.width - 88 : right,
                        text, 2, true);
    draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16, box.y + 49,
        tilefinch_ui_text("Signed and installed as an A/B trial"), right,
        muted, 1, false);
    size_t count = ui->update_history_count;
    if (ui->update_history_phase == TILEFINCH_UPDATE_HISTORY_LOADING) {
        draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 20, box.y + 92,
            tilefinch_ui_text("Loading releases..."), right, text, 1, false);
    } else if (ui->update_history_phase == TILEFINCH_UPDATE_HISTORY_ERROR) {
        draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 20, box.y + 92,
            tilefinch_ui_text("Could not load releases"), right, text, 1,
            false);
        draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 20, box.y + 115,
            tilefinch_ui_text("Check Wi-Fi, then press X to retry"), right,
            muted, 1, false);
    } else if (count == 0) {
        draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 20, box.y + 92,
            tilefinch_ui_text("No earlier releases found"), right, text, 1,
            false);
    } else {
        const size_t visible_capacity = 6u;
        size_t visible = count < visible_capacity
            ? count : visible_capacity;
        size_t start = 0;
        if (ui->data_options_selection >= visible)
            start = ui->data_options_selection - visible + 1u;
        if (start + visible > count) start = count - visible;
        if (count > visible) {
            char range[16];
            snprintf(range, sizeof(range), "%u-%u of %u",
                     (unsigned) start + 1u,
                     (unsigned) (start + visible), (unsigned) count);
            draw_text_with_font(
                pixels, width, height, stride,
                box.x + box.width - 82, box.y + 16,
                range, 14, box.x + box.width - 14,
                muted, 1, NULL, false);
        }
        for (size_t row = 0; row < visible; row++) {
            size_t index = start + row;
            int y = box.y + 68 + (int) row * 27;
            bool selected = index == ui->data_options_selection;
            if (selected) {
                fill_round_rect(
                    pixels, width, height, stride,
                    (UiRect) {box.x + 10, y - 3, box.width - 20, 24},
                    PSP_THEME_RADIUS_CHIP, PSP_THEME_SURFACE, 4);
                fill_rect(
                    pixels, width, height, stride,
                    (UiRect) {box.x + 10, y - 3, 3, 24}, accent, 4);
            }
            char label[24];
            snprintf(label, sizeof(label), "Tilefinch %s",
                     ui->update_history_versions[index]);
            draw_text_with_font(
                pixels, width, height, stride, box.x + 20, y,
                label, 22, box.x + box.width - 14,
                selected ? text : PSP_THEME_TEXT_BODY,
                1, NULL, false);
        }
    }
    const char *hint = ui->update_history_phase
            == TILEFINCH_UPDATE_HISTORY_ERROR
        ? tilefinch_ui_text("X Retry   O Back")
        : count != 0 ? tilefinch_ui_text("X Select   O Back") : tilefinch_ui_text("O Back");
    draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16,
        box.y + box.height - 18, hint,
        box.x + box.width - 14, muted, 1, false);
}

/* "812 KB", "1.4 MB", "3.2 GB": one decimal once past a megabyte. */
void psp_ui_format_bytes(char *out, size_t capacity, uint64_t bytes)
{
    if (bytes < 1024u * 1024u) {
        snprintf(out, capacity, "%u KB",
                 (unsigned) ((bytes + 1023u) / 1024u));
        return;
    }
    const char *unit = "MB";
    uint64_t scale = 1024u * 1024u;
    if (bytes >= scale * 1024u) {
        unit = "GB";
        scale *= 1024u;
    }
    unsigned tenths = (unsigned) ((bytes * 10u + scale / 2u) / scale);
    snprintf(out, capacity, "%u.%u %s", tenths / 10u, tenths % 10u, unit);
}

/* One display line of Site data & storage; a heading has row -1 and the
   empty-list note -2. */
typedef struct {
    const char *label;
    int row;
} UiSiteDataLine;

static TILEFINCH_OUT_OF_LINE void draw_site_data(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {54, 15, width - 108, 242};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    const PspUiSiteStorageView *view = ui->site_storage;
    const char *title = tilefinch_ui_text("Site data & storage");
    int title_left = box.x + 16, title_right = box.x + box.width - 14;
    int title_y = box.y + 14, free_y = box.y + 19;
    if (view != NULL && view->stick_free[0] != '\0') {
        /* The free space sits right of the title; when even a compact
           title would not fit beside it, the two take a line each. */
        int free_width = chrome_text_width_bytes(
            view->stick_free, strlen(view->stick_free), 1, false);
        if (chrome_text_width_bytes(title, strlen(title), 1, true)
            > title_right - title_left - free_width - 10) {
            title_y = box.y + 4;
            free_y = box.y + 20;
        } else {
            title_right -= free_width + 10;
        }
        draw_text_right_aligned(
            pixels, width, height, stride, box.x + box.width - 14,
            free_y, view->stick_free, TILEFINCH_UI_TRANSLATION_BYTES,
            muted, 1, false);
    }
    draw_fitted_ui_text(pixels, width, height, stride, title_left, title_y,
                        title, title_right, text,
                        title_y == box.y + 14 ? 2 : 1, true);
    enum {
        LINE_LIMIT = 4 + PSP_UI_SITE_STORAGE_ROW_LIMIT + 1
            + UI_SITE_DATA_FIXED_ROWS
    };
    UiSiteDataLine lines[LINE_LIMIT];
    size_t count = 0;
    size_t sites = ui_site_data_sites(ui);
    lines[count++] = (UiSiteDataLine) {"SITES", -1};
    if (sites == 0)
        lines[count++] = (UiSiteDataLine) {"No site is storing data", -2};
    for (size_t at = 0; at < sites; at++)
        lines[count++] = (UiSiteDataLine) {view->rows[at].origin,
                                             (int) at};
    static const char *const fixed[UI_SITE_DATA_FIXED_ROWS] = {
        "Offer Memory Stick", "Save RAM storage at exit", "Memory cache",
        "Disk cache", "Keep compiled scripts", "Clear HTTP caches",
        "Clear compiled scripts", "Clear cookies", "Clear local storage",
        "Clear session storage"
    };
    for (size_t at = 0; at < UI_SITE_DATA_FIXED_ROWS; at++) {
        if (at == UI_SITE_DATA_OFFER)
            lines[count++] = (UiSiteDataLine) {"MEMORY STICK", -1};
        else if (at == UI_SITE_DATA_MEMORY_CACHE)
            lines[count++] = (UiSiteDataLine) {"CACHES", -1};
        else if (at == UI_SITE_DATA_CLEAR_CACHE)
            lines[count++] = (UiSiteDataLine) {"CLEAR ALL SITES", -1};
        lines[count++] = (UiSiteDataLine) {fixed[at], (int) (sites + at)};
    }
    size_t rows = sites + UI_SITE_DATA_FIXED_ROWS;
    size_t selection = ui->data_options_selection < rows
        ? ui->data_options_selection : rows - 1u;
    size_t selected_line = 0;
    for (size_t at = 0; at < count; at++)
        if (lines[at].row == (int) selection) selected_line = at;
    size_t first = selected_line >= UI_SITE_DATA_VISIBLE_LINES
        ? selected_line - UI_SITE_DATA_VISIBLE_LINES + 1u : 0u;
    size_t end = first + UI_SITE_DATA_VISIBLE_LINES < count
        ? first + UI_SITE_DATA_VISIBLE_LINES : count;
    int right = box.x + box.width - 36;
    char live[16], disk[16], compiled[16];
    if (ui->live_cache_kib < 1024u)
        snprintf(live, sizeof(live), "%u KB", ui->live_cache_kib);
    else
        snprintf(live, sizeof(live), "%u MB", ui->live_cache_kib / 1024u);
    snprintf(disk, sizeof(disk), "%u MB", ui->persistent_cache_mb);
    /* On, it shows the Memory Stick space its files use. */
    psp_ui_format_bytes(compiled, sizeof(compiled),
                        (uint64_t) ui->compiled_scripts_kib * 1024u);
    for (size_t at = first; at < end; at++) {
        int line_y = box.y + 49 + (int) (at - first) * 21;
        int row = lines[at].row;
        if (row < 0) {
            draw_fitted_ui_text(pixels, width, height, stride, box.x + 18,
                                line_y + (row == -1 ? 5 : 3),
                                tilefinch_ui_text(lines[at].label), right,
                                row == -1 ? accent : muted,
                                row == -1 ? 1 : 2, false);
            continue;
        }
        bool selected = (size_t) row == selection;
        if (selected)
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, line_y - 4, box.width - 42, 20},
                PSP_THEME_RADIUS_ROW, accent, 4);
        size_t fixed_row = (size_t) row >= sites ? (size_t) row - sites
                                                 : UI_SITE_DATA_FIXED_ROWS;
        bool destructive = fixed_row >= UI_SITE_DATA_CLEAR_CACHE
            && fixed_row < UI_SITE_DATA_FIXED_ROWS;
        bool armed = destructive
            && ui->data_clear_confirmation == (uint8_t) (row + 1);
        uint16_t color = selected ? PSP_THEME_ON_ACCENT
            : (destructive ? PSP_THEME_DANGER : PSP_THEME_TEXT_BODY);
        const char *value = NULL;
        if ((size_t) row < sites) {
            /* The origin is the site's own name; its size and where it is
               kept were translated when the view was filled. */
            const char *detail = view->rows[row].detail;
            int detail_width = chrome_text_width_bytes(
                detail, strlen(detail), 1, false);
            draw_text_right_aligned(
                pixels, width, height, stride, right, line_y + 3,
                detail, TILEFINCH_UI_TRANSLATION_BYTES,
                selected ? PSP_THEME_ON_ACCENT : muted, 1, false);
            draw_host_text(
                pixels, width, height, stride, box.x + 18, line_y,
                lines[at].label, right - detail_width - 10, color, 2,
                false);
            continue;
        }
        if (fixed_row == UI_SITE_DATA_OFFER)
            value = tilefinch_ui_text(ui->site_storage_offers ? "Ask" : "Off");
        else if (fixed_row == UI_SITE_DATA_SAVE_AT_EXIT)
            value = tilefinch_ui_text(ui->persist_local_storage ? "On" : "Off");
        else if (fixed_row == UI_SITE_DATA_MEMORY_CACHE)
            value = live;
        else if (fixed_row == UI_SITE_DATA_DISK_CACHE)
            value = ui->persistent_cache_mb == 0
                ? tilefinch_ui_text("Off") : disk;
        else if (fixed_row == UI_SITE_DATA_COMPILED_SCRIPTS)
            value = !ui->keep_compiled_scripts ? tilefinch_ui_text("Off")
                : ui->compiled_scripts_kib == 0 ? tilefinch_ui_text("On")
                : compiled;
        int label_right = right;
        if (value != NULL) {
            int value_width = chrome_text_width_bytes(
                value, strlen(value), 2, true);
            draw_text_right_aligned(
                pixels, width, height, stride, right, line_y, value,
                TILEFINCH_UI_TRANSLATION_BYTES,
                selected ? PSP_THEME_ON_ACCENT : accent, 2, true);
            label_right = right - value_width - 10;
        }
        /* Both armed rows ask for the same second press. */
        draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 18, line_y,
            tilefinch_ui_text(armed ? "Press X again to confirm"
                                    : lines[at].label),
            label_right, color, 2, false);
    }
    if (first != 0)
        draw_vertical_chevron(pixels, width, height, stride,
                              box.x + box.width - 17, box.y + 52, -1,
                              muted, 3);
    if (end < count)
        draw_vertical_chevron(
            pixels, width, height, stride, box.x + box.width - 17,
            box.y + 52 + ((int) UI_SITE_DATA_VISIBLE_LINES - 1) * 21, 1,
            muted, 3);
    const char *hint = ui->data_clear_confirmation != 0
        ? tilefinch_ui_text("X Confirm clear   O Cancel")
        : selection < sites ? tilefinch_ui_text("X Open   Left/Right change   O Back")
        : selection == sites + UI_SITE_DATA_COMPILED_SCRIPTS
            ? tilefinch_ui_text("Faster revisits; uses Memory Stick space")
            : tilefinch_ui_text("X or Left/Right change   L/R section");
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
              box.y + box.height - 22, hint,
              box.x + box.width - 16, muted, 2, false);
}

static TILEFINCH_OUT_OF_LINE void draw_storage_site(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    static const char *const explanations[4] = {
        "Offers the Memory Stick when RAM runs out.",
        "Kept on the Memory Stick across restarts.",
        "Stays in RAM; the Memory Stick is never offered.",
        "On the Memory Stick until you exit."
    };
    const PspUiSiteStorageView *view = ui->site_storage;
    size_t site = ui->data_options_selection;
    UiRect box = {54, 15, width - 108, 242};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    if (view == NULL || site >= view->count) return;
    const PspUiSiteStorageRow *row = &view->rows[site];
    draw_host_text(pixels, width, height, stride, box.x + 16,
                   box.y + 14, row->origin, box.x + box.width - 14,
                   text, 2, true);
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 18,
                        box.y + 52, row->detail, box.x + box.width - 18,
                        muted, 2, false);
    uint8_t focus = ui->data_clear_confirmation;
    for (size_t at = 0; at < 2u; at++) {
        int line_y = box.y + 84 + (int) at * 26;
        bool selected = (at == 0u) == (focus == 0u);
        if (selected)
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, line_y - 4, box.width - 20, 21},
                PSP_THEME_RADIUS_ROW, accent, 4);
        uint16_t color = selected ? PSP_THEME_ON_ACCENT
            : (at == 1u ? PSP_THEME_DANGER : PSP_THEME_TEXT_BODY);
        if (at == 0u)
            draw_ui_label_value(
                pixels, width, height, stride, box.x + 18,
                box.x + box.width - 18, line_y,
                tilefinch_ui_text("Site storage"),
                tilefinch_ui_text(ui_site_storage_states[row->state & 3u]),
                color, selected ? PSP_THEME_ON_ACCENT : accent, 2);
        else
            draw_fitted_ui_text(
                pixels, width, height, stride, box.x + 18, line_y,
                tilefinch_ui_text(focus == 2u ? "Press X again to confirm"
                                              : "Delete its data"),
                box.x + box.width - 18, color, 2, false);
    }
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 18,
                        box.y + 146,
                        tilefinch_ui_text(explanations[row->state & 3u]),
                        box.x + box.width - 14, muted, 1, false);
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
              box.y + box.height - 22,
              focus == 0u ? tilefinch_ui_text("X or Left/Right change   O Back")
                          : tilefinch_ui_text("X Delete   O Back"),
              box.x + box.width - 16, muted, 2, false);
}

/* The language-pack confirmation, in the Memory Stick offer's panel
   style: the size comes from the signed metadata, never the catalog. */
static TILEFINCH_OUT_OF_LINE void draw_glyph_confirm(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t text, uint16_t muted)
{
    const TilefinchGlyphPackSpec *spec =
        tilefinch_glyph_pack_spec((TilefinchGlyphPack) ui->glyph_confirm_pack);
    if (spec == NULL) return;
    UiRect box = {50, 66, width - 100, 140};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    /* The pack's catalog name and its signed size, then the question. */
    char title[128], size[16];
    bool ready = ui->glyph_confirm_phase == PSP_UI_GLYPH_CONFIRM_READY;
    bool failed = ui->glyph_confirm_phase == PSP_UI_GLYPH_CONFIRM_ERROR;
    const char *label = tilefinch_ui_text(spec->label);
    if (ready) {
        psp_ui_format_bytes(size, sizeof(size), ui->glyph_confirm_bytes);
        const char *pieces[] = {label, "  (", size, ")"};
        psp_ui_join_reading_order(title, sizeof(title), pieces, 4u);
    } else {
        snprintf(title, sizeof(title), "%s", label);
    }
    int right = box.x + box.width - 14;
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
                        box.y + 14, title, right, text, 2, true);
    /* A failure's message is stored sentence-cased; the catalog lookup
       ignores case, and its translations are already sentence-cased. */
    const char *body = failed
        ? tilefinch_ui_text(ui->glyph_confirm_message)
        : tilefinch_ui_text(ready ? "Install this font pack?"
                                  : "Checking size...");
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
                        box.y + 54, body, right, PSP_THEME_TEXT_BODY, 2,
                        false);
    if (ready)
        draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 16, box.y + 76,
            tilefinch_ui_text("Signed, verified, kept on the Memory Stick."),
            right, PSP_THEME_TEXT_BODY, 2, false);
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
                        box.y + box.height - 22,
                        tilefinch_ui_text(ready ? "X Install   O Cancel"
                                          : failed ? "O Close" : "O Cancel"),
                        right, muted, 2, false);
}

static TILEFINCH_OUT_OF_LINE void draw_youtube_login_offer(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {24, 24, width - 48, 224};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_shell(pixels, width, height, stride, box);
    const char *lines[] = {
        "Save YouTube login?", "Session cookies, not your password.",
        "Unencrypted on the Memory Stick.", "Anyone with the card may use your login.",
        "Save; ask next time", "Always save; don't ask", "Not now; ask next time", "Never save; don't ask"
    };
    for (unsigned i = 0; i < 8u; i++) {
        char line[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 4];
        /* The marker points at the choice, from where the line starts. */
        const char *pieces[] = {
            i >= 4u && ui->menu_selection == i - 4u ? "> " : NULL,
            tilefinch_ui_text(lines[i])
        };
        psp_ui_join_reading_order(line, sizeof(line), pieces, 2u);
        int y = i < 4u ? box.y + 14 + (int) i * 23 : box.y + 100 + (int) (i - 4u) * 25;
        /* The chosen answer wears the accent pill, as in the menus. */
        bool chosen = i >= 4u && ui->menu_selection == i - 4u;
        if (chosen)
            fill_round_rect(pixels, width, height, stride,
                            (UiRect) {box.x + 8, y - 4, box.width - 16, 23},
                            PSP_THEME_RADIUS_ROW, accent, 4);
        /* A line too wide at the larger scale (most translations) drops
           to the compact one rather than losing its end. */
        draw_fitted_ui_text(pixels, width, height, stride, box.x + 14, y,
            line, box.x + box.width - 14,
            chosen ? PSP_THEME_ON_ACCENT
                   : (i == 0u || i >= 4u ? text : muted),
            i == 0u || i >= 4u ? 2 : 1, i == 0u);
    }
    /* Circle and Select both answer Not now (psp_ui_menu's Select). */
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 14, box.y + 203,
        tilefinch_ui_text("Up/Down Choose   X Confirm   O/Select Not now"),
        box.x + box.width - 14, muted, 1, false);
}

/* The frame offer (psp_ui_show_heavy_frame_offer), in the interface
   language: the frame's site, its held scripts' size, no time. */
static TILEFINCH_OUT_OF_LINE void draw_heavy_frame_offer(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, UiRect box, uint16_t text, uint16_t muted)
{
    int left = box.x + 16, right = box.x + box.width - 14;
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 14,
                        tilefinch_ui_text("A frame has a large script"),
                        right, text, 2, true);
    draw_host_text(pixels, width, height, stride, left, box.y + 52,
                   ui->heavy_offer_site, right, text, 2, false);
    char size[16];
    psp_ui_format_bytes(size, sizeof(size), ui->heavy_offer_script_bytes);
    const char *pieces[] = {tilefinch_ui_text("Script size:"), " ", size};
    char line[160];
    psp_ui_join_reading_order(line, sizeof(line), pieces,
                              sizeof(pieces) / sizeof(pieces[0]));
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 78,
                        line, right, text, 2, false);
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 100,
                        tilefinch_ui_text("It may take a minute or more."),
                        right, text, 2, false);
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 126,
                        tilefinch_ui_text("Start it?"), right, text, 2,
                        false);
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 152,
                        tilefinch_ui_text("Scripts can run out of PSP memory."),
                        right, muted, 1, false);
    draw_fitted_ui_text(pixels, width, height, stride, left,
                        box.y + box.height - 22,
                        tilefinch_ui_text("X Start   O Not now"), right,
                        muted, 2, false);
}

static TILEFINCH_OUT_OF_LINE void draw_heavy_offer(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t text, uint16_t muted)
{
    UiRect box = {40, 34, width - 80, 204};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    if (ui->heavy_offer_frame) {
        draw_heavy_frame_offer(ui, pixels, width, height, stride, box, text,
                               muted);
        return;
    }
    draw_text_bold(pixels, width, height, stride,
                   box.x + 16, box.y + 14, "This site is a large app", 28,
                   text, 2);
    char size[16], line[96];
    psp_ui_format_bytes(size, sizeof(size), ui->heavy_offer_script_bytes);
    int right = box.x + box.width - 14;
    draw_host_text(pixels, width, height, stride, box.x + 16,
                   box.y + 52, ui->heavy_offer_site, right, text, 2, false);
    snprintf(line, sizeof(line), "It needs about %s of script.", size);
    draw_text_with_font(pixels, width, height, stride, box.x + 16,
                        box.y + 78, line, 48, right, PSP_THEME_TEXT_BODY,
                        2, NULL, false);
    if (ui->heavy_offer_seconds >= 60u) {
        snprintf(line, sizeof(line),
                 "It may take about %u min to start.",
                 (unsigned) (ui->heavy_offer_seconds + 30u) / 60u);
    } else {
        snprintf(line, sizeof(line), "It may take about %u s to start.",
                 (unsigned) ui->heavy_offer_seconds);
    }
    draw_text_with_font(pixels, width, height, stride, box.x + 16,
                        box.y + 100, line, 48, right, PSP_THEME_TEXT_BODY,
                        2, NULL, false);
    draw_text_with_font(pixels, width, height, stride, box.x + 16,
                        box.y + 126, "Start it anyway?", 48, right,
                        PSP_THEME_TEXT_BODY, 2, NULL, false);
    draw_text_with_font(pixels, width, height, stride, box.x + 16,
                        box.y + 152,
                        "Large apps can run out of PSP memory.",
                        96, right, muted, 1, NULL, false);
    draw_text(pixels, width, height, stride, box.x + 16,
              box.y + box.height - 22,
              "X This session   Triangle Always   O Not now", 46, muted, 2);
}

static TILEFINCH_OUT_OF_LINE void draw_storage_offer(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t text, uint16_t muted)
{
    UiRect box = {40, 34, width - 80, 204};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    draw_text_bold(pixels, width, height, stride,
                   box.x + 16, box.y + 14, "Site storage is full", 28,
                   text, 2);
    char current[16], needed[16], limit[16], line[80];
    psp_ui_format_bytes(current, sizeof(current), ui->storage_offer_current);
    psp_ui_format_bytes(needed, sizeof(needed), ui->storage_offer_needed);
    psp_ui_format_bytes(limit, sizeof(limit), ui->storage_offer_limit);
    int right = box.x + box.width - 14;
    draw_host_text(pixels, width, height, stride, box.x + 16,
                   box.y + 52, ui->storage_offer_origin, right, text, 2,
                   false);
    snprintf(line, sizeof(line), "Stored %s in memory; needs %s.",
             current, needed);
    draw_text_with_font(pixels, width, height, stride, box.x + 16,
                        box.y + 78, line, 48, right, PSP_THEME_TEXT_BODY,
                        2, NULL, false);
    snprintf(line, sizeof(line), "Keep it on the Memory Stick, up to %s?",
             limit);
    draw_text_with_font(pixels, width, height, stride, box.x + 16,
                        box.y + 100, line, 48, right, PSP_THEME_TEXT_BODY,
                        2, NULL, false);
    if (ui->storage_offer_free_known) {
        char free_text[16];
        psp_ui_format_bytes(free_text, sizeof(free_text),
                        (uint64_t) ui->storage_offer_free_kib * 1024u);
        snprintf(line, sizeof(line), "Memory Stick free: %s", free_text);
        draw_text_with_font(pixels, width, height, stride, box.x + 16,
                            box.y + 122, line, 48, right, muted, 2, NULL,
                            false);
    }
    draw_text_with_font(pixels, width, height, stride, box.x + 16,
                        box.y + 148,
                        "The write that ran out failed; reload the page "
                        "if it stops working.",
                        96, right, muted, 1, NULL, false);
    draw_text(pixels, width, height, stride, box.x + 16,
              box.y + box.height - 22,
              "X This session   Triangle Always   O No", 44, muted, 2);
}

/* Full-screen QR transport. Version 27 at two pixels per module plus
   the four-module quiet zone is exactly 266 pixels square, so the PSP's
   272-pixel height preserves three untouched rows above and below it. Every
   dark run is an integer rectangle; no filtered texture or fractional scale
   can soften module edges. */
static TILEFINCH_OUT_OF_LINE void draw_qr_square(
    const TilefinchDiagnosticQrView *view, uint16_t *pixels, int width,
    int height, int stride)
{
    const uint16_t black = rgb565(0, 0, 0);
    const uint16_t white = rgb565(255, 255, 255);
    const int qr_x = 3, qr_y = 3;
    const int module_pixels = (int) (TILEFINCH_DIAGNOSTIC_QR_RENDER_PIXELS
        / (view->module_count + 2u * TILEFINCH_DIAGNOSTIC_QR_QUIET_MODULES));
    const int quiet_pixels = ((int) TILEFINCH_DIAGNOSTIC_QR_RENDER_PIXELS
        - module_pixels * (int) view->module_count) / 2;
    fill_rect(
        pixels, width, height, stride,
        (UiRect) {qr_x, qr_y, (int) TILEFINCH_DIAGNOSTIC_QR_RENDER_PIXELS,
                  (int) TILEFINCH_DIAGNOSTIC_QR_RENDER_PIXELS}, white, 4);
    int modules = (int) view->module_count;
    for (int y = 0; y < modules; y++) {
        int x = 0;
        while (x < modules) {
            while (x < modules && !tilefinch_diagnostic_qr_module(
                       view, (unsigned) x, (unsigned) y)) x++;
            int first = x;
            while (x < modules && tilefinch_diagnostic_qr_module(
                       view, (unsigned) x, (unsigned) y)) x++;
            if (first < x) {
                fill_rect(
                    pixels, width, height, stride,
                    (UiRect) {
                        qr_x + quiet_pixels + first * module_pixels,
                        qr_y + quiet_pixels + y * module_pixels,
                        (x - first) * module_pixels, module_pixels
                    }, black, 4);
            }
        }
    }
}

static TILEFINCH_OUT_OF_LINE void draw_share_qr(
    const PspUiShareQr *share, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, bool image)
{
    fill_rect(pixels, width, height, stride,
              (UiRect) {0, 0, width, height}, PSP_THEME_GROUND, 4);
    if (share == NULL || share->modules == NULL || share->module_count < 21u
        || share->module_count > TILEFINCH_DIAGNOSTIC_QR_MODULES) return;
    TilefinchDiagnosticQrView matrix = {
        .modules = share->modules, .module_count = share->module_count
    };
    draw_qr_square(&matrix, pixels, width, height, stride);
    const int left = 284, right = width - 12;
    draw_fitted_ui_text(pixels, width, height, stride, left, 91,
        tilefinch_ui_text(image ? "Image QR" : share->link ? "Focused link QR" : "Page QR"),
        right, PSP_THEME_TEXT, 2, true);
    char shown[UI_HOST_SHOWN_BYTES];
    UiHostFit fit = {right - left, 1, false, sizeof(shown)};
    if (ui_host_fit_text(share->host, &fit, shown) >= 0)
        draw_page_text(pixels, width, height, stride, left, 126,
                       shown, sizeof(shown), right, PSP_THEME_TEXT_BODY, 1, NULL, false);
    draw_fitted_ui_text(pixels, width, height, stride, left, 232,
                        tilefinch_ui_text("O Back"), right, accent, 2, false);
}

static TILEFINCH_OUT_OF_LINE void draw_image_panel(
    const PspUiState *ui, uint16_t *pixels, int width, int height, int stride,
    uint16_t accent, uint16_t text, uint16_t muted)
{
    const PspImagePanel *panel = ui->image_panel;
    if (!panel || width != 480 || height != 272) return;
    if (panel->qr) {
        draw_share_qr(panel->qr, pixels, width, height, stride, accent, true);
        return;
    }
    if (panel->viewing) {
        if (!psp_image_view_paint(&panel->view, panel->rgba, panel->width,
                                  panel->height, pixels, stride)) return;
        if (!panel->menu) {
            psp_image_view_overlay(&panel->view, panel->index + 1, panel->count,
                                   pixels, stride);
            return;
        }
    }
    char dimensions[48];
    snprintf(dimensions, sizeof(dimensions), "%u/%u   %d x %d",
             panel->index + 1, panel->count, panel->view.width, panel->view.height);
    if (panel->info) {
        UiRect box = {58, 66, width - 116, 140};
        draw_panel_furniture(pixels, width, height, stride, box, 44, 24);
        draw_fitted_ui_text(pixels, width, height, stride, box.x + 16, box.y + 15,
            tilefinch_ui_text("Image info"), width - 76, text, 2, true);
        draw_fitted_ui_text(pixels, width, height, stride, box.x + 16, box.y + 70,
            dimensions, width - 76, accent, 2, false);
        draw_fitted_ui_text(pixels, width, height, stride, box.x + 16, box.y + 116,
            tilefinch_ui_text("O Back"), width - 76, muted, 1, false);
        return;
    }
    PspImageChoice items[6];
    const char *labels[6];
    unsigned count = psp_image_menu_items(panel, items);
    for (unsigned i = 0; i < count; ++i) labels[i] = psp_image_menu_label(items[i]);
    draw_routed_list(ui, pixels, width, height, stride,
        panel->message ? panel->message : "View image", dimensions,
        labels, NULL, count, panel->selected, accent, text, muted);
}

static TILEFINCH_OUT_OF_LINE void draw_diagnostic_qr(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent)
{
    fill_rect(pixels, width, height, stride,
              (UiRect) {0, 0, width, height}, PSP_THEME_GROUND, 4);
    const TilefinchDiagnosticQrView *view = ui->diagnostic_qr;
    if (view == NULL || view->modules == NULL
        || view->module_count != TILEFINCH_DIAGNOSTIC_QR_MODULES) {
        UiRect box = {54, 31, width - 108, 210};
        draw_panel_shell(pixels, width, height, stride, box);
        fill_round_edge_bar(pixels, width, height, stride, box,
                            PSP_THEME_RADIUS_PANEL, 4, accent);
        draw_text_bold(pixels, width, height, stride,
                       box.x + 18, box.y + 18,
                       "Diagnostic QR", 24, PSP_THEME_TEXT, 2);
        draw_text(pixels, width, height, stride,
                  box.x + 18, box.y + 54,
                  "Build a QR report from Tilefinch's", 42,
                  PSP_THEME_TEXT_BODY, 2);
        draw_text(pixels, width, height, stride,
                  box.x + 18, box.y + 76,
                  "existing diagnostic logs.", 42,
                  PSP_THEME_TEXT_BODY, 2);
        draw_text_with_font(
            pixels, width, height, stride,
            box.x + 18, box.y + 112,
            ui->status[0] == '\0'
                ? "The log files stay unchanged." : ui->status,
            46, box.x + box.width - 18,
            ui->status[0] == '\0' ? PSP_THEME_TEXT_MUTED : PSP_THEME_WARN,
            2, NULL, false);
        draw_text(pixels, width, height, stride,
                  box.x + 18, box.y + box.height - 34,
                  "X Build report     O Back", 38,
                  accent, 2);
        return;
    }

    draw_qr_square(view, pixels, width, height, stride);

    const int text_x = 3 + (int) TILEFINCH_DIAGNOSTIC_QR_RENDER_PIXELS + 10;
    char page[24];
    char part[24];
    char version[32];
    char firmware[32];
    snprintf(page, sizeof(page), "Page %u of %u",
             view->page_index + 1u, view->page_count);
    snprintf(part, sizeof(part), "Part %u of %u",
             view->part_index + 1u, view->part_count);
    snprintf(version, sizeof(version), "Tilefinch %s", view->app_version);
    snprintf(firmware, sizeof(firmware), "Firmware %s", view->firmware);
    draw_text_bold(pixels, width, height, stride, text_x, 10,
                   "Diagnostic", 22, PSP_THEME_TEXT, 2);
    draw_text_bold(pixels, width, height, stride, text_x, 29,
                   "report", 22, PSP_THEME_TEXT, 2);
    draw_text(pixels, width, height, stride, text_x, 58,
              version, 30, PSP_THEME_TEXT_BODY, 1);
    draw_text(pixels, width, height, stride, text_x, 71,
              view->device, 24, PSP_THEME_TEXT_BODY, 1);
    draw_text(pixels, width, height, stride, text_x, 84,
              firmware, 26, PSP_THEME_TEXT_BODY, 1);
    draw_text(pixels, width, height, stride, text_x, 103,
              part, 22, accent, 2);
    draw_text(pixels, width, height, stride, text_x, 120,
              page, 22, accent, 1);
    draw_text(pixels, width, height, stride, text_x, 136,
              tilefinch_ui_text("Error"), 12, PSP_THEME_TEXT_MUTED, 1);
    draw_text_with_font(
        pixels, width, height, stride, text_x, 149,
        view->error_summary, 34, width - 6,
        PSP_THEME_TEXT_BODY, 1, NULL, false);
    draw_text(pixels, width, height, stride, text_x, 174,
              "Take a clear photo", 30, PSP_THEME_TEXT, 1);
    draw_text(pixels, width, height, stride, text_x, 187,
              "of every QR page.", 30, PSP_THEME_TEXT, 1);
    draw_text(pixels, width, height, stride, text_x, 207,
              "Report ID", 20, PSP_THEME_TEXT_MUTED, 1);
    draw_text(pixels, width, height, stride, text_x, 220,
              view->report_id, 12, PSP_THEME_TEXT_BODY, 1);
    draw_text(pixels, width, height, stride, text_x, 243,
              "L/R Page", 20, accent, 1);
    draw_text(pixels, width, height, stride, text_x, 256,
              tilefinch_ui_text("Up/Down Part  O Back"), 28, PSP_THEME_TEXT_BODY, 1);
}

/*
 * Native-surface furniture. Both surfaces own the whole panel, so they draw
 * their own ground, a compact device status line, and the single bottom hint
 * line the one-legend rule allows.
 */
#define UI_SURFACE_STATUS_HEIGHT 18
#define UI_SURFACE_HINT_HEIGHT 15

static uint16_t ui_fade_step(uint16_t token, unsigned step);

/* `fade` is the boot entrance's settle step; every ordinary caller passes
   2, the settled value, and pays nothing for it. */
static void draw_surface_status(
    uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, const char *heading, unsigned fade)
{
    fill_rect(pixels, width, height, stride,
              (UiRect) {0, 0, width, UI_SURFACE_STATUS_HEIGHT},
              PSP_THEME_CHROME_BAR, 4);
    /*
     * One vertical rule for the whole bar: cap-height text drawn at y=3
     * puts the 11px face's caps on rows 5..12, which shares an optical
     * centre with the battery outline's rows 4..12. Heading, clock and
     * battery then read as a single line.
     */
    draw_text(pixels, width, height, stride, PSP_THEME_SPACE_L, 3,
              heading, 20, ui_fade_step(PSP_THEME_TEXT_BODY, fade), 1);
    if (!device_status.valid) return;
    UiRect battery = {width - 34, 4, 17, 9};
    /* The clock right-aligns against whatever is next to it: the battery
       when there is no signal to show, or the wifi cluster when there is. */
    int clock_anchor = battery.x - PSP_THEME_SPACE_S;
    if (device_status.wifi_valid) {
        /* Four ascending bars sharing the battery's 4..13 row band, filled
           on the active accent and empty on TEXT_FAINT -- absent, not zero,
           whenever the link is not READY (handled by `wifi_valid`). */
        const int bar_width = 2, bar_gap = 1;
        int cluster_width = (int) UI_WIFI_BARS_MAX * bar_width
            + ((int) UI_WIFI_BARS_MAX - 1) * bar_gap;
        int cluster_left = battery.x - PSP_THEME_SPACE_S - cluster_width;
        int base_y = battery.y + battery.height;
        for (unsigned i = 0; i < UI_WIFI_BARS_MAX; i++) {
            int bar_height = 3 + 2 * (int) i;
            int bar_x = cluster_left + (int) i * (bar_width + bar_gap);
            uint16_t color = i < device_status.wifi_bars
                ? ui_fade_step(accent, fade)
                : ui_fade_step(PSP_THEME_TEXT_FAINT, fade);
            fill_rect(pixels, width, height, stride,
                      (UiRect) {bar_x, base_y - bar_height,
                                bar_width, bar_height},
                      color, 4);
        }
        clock_anchor = cluster_left - PSP_THEME_SPACE_S;
    }
    /* Right-align against the neighbour rather than a fixed column:
       the 12-hour string is wider than the 24-hour one. */
    draw_text_right_aligned(
        pixels, width, height, stride, clock_anchor, 3,
        device_status.clock, sizeof(device_status.clock) - 1u,
        ui_fade_step(PSP_THEME_TEXT_BODY, fade), 1, false);
    draw_battery_status(pixels, width, height, stride, battery,
                        ui_fade_step(PSP_THEME_TEXT_MUTED, fade), accent);
}

static void draw_surface_hint(
    uint16_t *pixels, int width, int height, int stride, const char *hint,
    unsigned fade)
{
    int top = height - UI_SURFACE_HINT_HEIGHT;
    fill_rect(pixels, width, height, stride,
              (UiRect) {0, top, width, UI_SURFACE_HINT_HEIGHT},
              PSP_THEME_HINT_BAR, 4);
    /* Caps of the label face occupy y+2..y+9, so +2 centres the 8px caps
       in the 15px bar. */
    draw_text(pixels, width, height, stride, PSP_THEME_SPACE_L, top + 2,
              hint, 60, ui_fade_step(PSP_THEME_TEXT_MUTED, fade), 1);
}

static size_t ui_home_tile_count(const PspUiState *ui)
{
    if (ui == NULL || ui->home == NULL) return 0u;
    size_t tiles = ui->home->tile_count;
    return tiles > PSP_UI_HOME_TILE_LIMIT ? PSP_UI_HOME_TILE_LIMIT : tiles;
}

static UiRect ui_home_row_rect(const PspUiState *ui, size_t row)
{
    size_t tiles = ui_home_tile_count(ui);
    if (row < tiles) {
        return (UiRect) {
            UI_HOME_MARGIN
                + (int) (row % UI_HOME_TILE_COLUMNS) * UI_HOME_TILE_STRIDE_X,
            UI_HOME_TILE_TOP
                + (int) (row / UI_HOME_TILE_COLUMNS) * UI_HOME_TILE_STRIDE_Y,
            UI_HOME_TILE_WIDTH, UI_HOME_TILE_HEIGHT
        };
    }
    size_t entry = row - tiles;
    return (UiRect) {
        UI_HOME_MARGIN,
        UI_HOME_CONTINUE_TOP + (int) entry * UI_HOME_CONTINUE_STRIDE,
        480 - 2 * UI_HOME_MARGIN, UI_HOME_CONTINUE_HEIGHT
    };
}

/* Shared ordered ramp matrix for static accent fills; it costs nothing
   between presentations. */
static const uint8_t ui_ordered_bayer[16] = {
     0,  8,  2, 10,
    12,  4, 14,  6,
     3, 11,  1,  9,
    15,  7, 13,  5
};

/*
 * How much of HOME the boot entrance has assembled. All-zero -- the settled
 * surface -- is what every ordinary composite passes.
 */
typedef struct {
    int tile_rise;      /* pixels the tiles still have to climb */
    unsigned furniture; /* 0 hidden, 1 fading, 2 settled */
    bool entering;
} UiHomeEntrance;

/*
 * One step down the text ramp. The entrance's fade-in is spent in the ramp's
 * own steps rather than per-pixel alpha: the same flat fills, drawn in a
 * dimmer token, instead of a blend over every glyph.
 */
static uint16_t ui_fade_step(uint16_t token, unsigned step)
{
    const uint16_t ramp[4] = {
        PSP_THEME_TEXT, PSP_THEME_TEXT_BODY,
        PSP_THEME_TEXT_MUTED, PSP_THEME_TEXT_FAINT
    };
    if (step >= 2u) return token;
    for (unsigned at = 0; at < 4u; at++) {
        if (ramp[at] != token) continue;
        unsigned down = at + (2u - step);
        return ramp[down > 3u ? 3u : down];
    }
    return token;
}

static void draw_home_entering(const PspUiState *ui, uint16_t *pixels,
                               int width, int height, int stride,
                               UiSurfaceAccent accent,
                               UiHomeEntrance entrance)
{
    fill_rect(pixels, width, height, stride,
              (UiRect) {0, 0, width, height}, PSP_THEME_GROUND, 4);
    if (entrance.furniture != 0u)
        draw_surface_status(
            pixels, width, height, stride, accent.accent, "TILEFINCH",
            entrance.furniture);
    if (entrance.furniture && ui->home && ui->home->engine_ready) {
        for (int i = 0; i < 2; i++) {
            BrowserQuickSearch target = i ? ui->quick_right : ui->quick_left;
            if (!target) continue;
            const char *name = target == QUICK_SEARCH_DEFAULT
                ? ui_search_engine_name(ui->search_engine) : browser_quick_search_name(target);
            int x = 110 + i * 116;
            draw_text(pixels, width, height, stride, x, 3, i ? "R" : "L", 1,
                      ui_fade_step(accent.accent, entrance.furniture), 1);
            draw_text_with_font(pixels, width, height, stride, x + 13, 3,
                name, 16, x + 112, ui_fade_step(PSP_THEME_TEXT_BODY, entrance.furniture),
                1, NULL, false);
        }
    }

    size_t tiles = ui_home_tile_count(ui);
    size_t rows = ui_home_row_count(ui);
    /* The focus-settle budget is spent brightening the ring the move landed
       on, so a move reads as arriving somewhere rather than teleporting. */
    bool settling = ui->focus_settle_frames != 0;
    for (size_t at = 0; at < tiles; at++) {
        UiRect tile = ui_home_row_rect(ui, at);
        /* The entrance's rise is one offset added to the layout, so the
           tiles that climb are the same tiles hit-testing already knows
           about; nothing about the settled geometry moves. */
        tile.y += entrance.tile_rise;
        bool selected = at == ui->home_selection && !entrance.entering;
        /* The ring is the card's silhouette grown by the stroke, painted
           first and then covered by the card itself. A square outline_rect
           around a radius-5 card left its corner pixels poking out. */
        if (selected)
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {tile.x - PSP_THEME_FOCUS_STROKE,
                          tile.y - PSP_THEME_FOCUS_STROKE,
                          tile.width + 2 * PSP_THEME_FOCUS_STROKE,
                          tile.height + 2 * PSP_THEME_FOCUS_STROKE},
                PSP_THEME_RADIUS_CARD + PSP_THEME_FOCUS_STROKE,
                settling ? accent.accent_high : accent.accent, 4);
        fill_round_rect(
            pixels, width, height, stride, tile, PSP_THEME_RADIUS_CARD,
            selected ? PSP_THEME_SURFACE_FOCUS : PSP_THEME_SURFACE, 4);
        /* No per-tile adornment: the title is the tile. */
        draw_page_text(
            pixels, width, height, stride,
            tile.x + PSP_THEME_SPACE_M, tile.y + PSP_THEME_SPACE_M + 2,
            ui->home->tiles[at].label, PSP_UI_HOME_LABEL_CAPACITY,
            tile.x + tile.width - PSP_THEME_SPACE_S,
            PSP_THEME_TEXT, 2, NULL, true);
        if (ui->home->tiles[at].detail_is_host)
            draw_host_text(
                pixels, width, height, stride,
                tile.x + PSP_THEME_SPACE_M, tile.y + 38,
                ui->home->tiles[at].detail,
                tile.x + tile.width - PSP_THEME_SPACE_S,
                PSP_THEME_TEXT_MUTED, 1, false);
        else
            draw_text_with_font(
                pixels, width, height, stride,
                tile.x + PSP_THEME_SPACE_M, tile.y + 38,
                ui->home->tiles[at].detail, PSP_UI_HOME_DETAIL_CAPACITY,
                tile.x + tile.width - PSP_THEME_SPACE_S,
                PSP_THEME_TEXT_MUTED, 1, NULL, false);
    }

    /* CONTINUE, the status line and the hint are the last things to arrive:
       the tiles are what the entrance is delivering, and the furniture
       around them settles once they have landed. */
    if (entrance.furniture == 0u) return;

    /* The label names the list, not the cards, so it sits on the rows'
       TEXT rail rather than their card edge. */
    draw_fitted_ui_text(pixels, width, height, stride,
                        UI_HOME_MARGIN + PSP_THEME_SPACE_M,
                        UI_HOME_CONTINUE_LABEL_Y, tilefinch_ui_text("CONTINUE"),
                        width - UI_HOME_MARGIN - PSP_THEME_SPACE_M,
                        ui_fade_step(PSP_THEME_TEXT_MUTED, entrance.furniture),
                        1, false);
    if (rows == tiles) {
        draw_fitted_ui_text(
            pixels, width, height, stride,
            UI_HOME_MARGIN + PSP_THEME_SPACE_M,
            UI_HOME_CONTINUE_TOP + 4, tilefinch_ui_text("NOTHING OPEN YET"),
            width - UI_HOME_MARGIN - PSP_THEME_SPACE_M,
            ui_fade_step(PSP_THEME_TEXT_BODY, entrance.furniture), 1, false);
    }
    for (size_t at = tiles; at < rows; at++) {
        UiRect row = ui_home_row_rect(ui, at);
        bool selected = at == ui->home_selection && !entrance.entering;
        const PspUiHomeEntry *entry = &ui->home->continues[at - tiles];
        if (selected) {
            fill_round_rect(
                pixels, width, height, stride, row, PSP_THEME_RADIUS_ROW,
                PSP_THEME_SURFACE_FOCUS, 4);
            fill_round_edge_bar(
                pixels, width, height, stride, row, PSP_THEME_RADIUS_ROW,
                PSP_THEME_FOCUS_STROKE,
                settling ? accent.accent_high : accent.accent);
        }
        draw_page_text(
            pixels, width, height, stride,
            row.x + PSP_THEME_SPACE_M, row.y + 4, entry->label,
            PSP_UI_HOME_LABEL_CAPACITY, row.x + row.width - 150,
            ui_fade_step(selected ? PSP_THEME_TEXT : PSP_THEME_TEXT_BODY,
                         entrance.furniture), 1, NULL, selected);
        draw_text_right_aligned(
            pixels, width, height, stride,
            row.x + row.width - PSP_THEME_SPACE_M, row.y + 4,
            entry->detail, PSP_UI_HOME_DETAIL_CAPACITY,
            ui_fade_step(PSP_THEME_TEXT_MUTED, entrance.furniture),
            1, false);
    }

    draw_surface_hint(
        pixels, width, height, stride,
        ui->home != NULL && !ui->home->engine_ready
            ? tilefinch_ui_text("X OPEN WHEN READY   SELECT MENU")
            : tilefinch_ui_text("X OPEN   START SEARCH   SELECT MENU"),
        entrance.furniture);
}

static TILEFINCH_OUT_OF_LINE void draw_home(
                      const PspUiState *ui, uint16_t *pixels, int width,
                      int height, int stride, UiSurfaceAccent accent)
{
    draw_home_entering(
        ui, pixels, width, height, stride, accent,
        (UiHomeEntrance) {0, 2u, false});
}

/*
 * A Collections tab's name in the interface language. Keys match without
 * regard to ASCII case, so BOOKMARKS, HISTORY and DOWNLOADS share the rows
 * the menu uses, in their natural case. SAVED would find the "saved" status
 * word, so its tab looks up "Saved items" and English keeps SAVED.
 */
static const char *ui_collection_section_name(unsigned section)
{
    switch (section % PSP_UI_COLLECTION_SECTION_COUNT) {
        case PSP_UI_COLLECTION_BOOKMARKS:
            return tilefinch_ui_text("BOOKMARKS");
        case PSP_UI_COLLECTION_HISTORY: return tilefinch_ui_text("HISTORY");
        case PSP_UI_COLLECTION_DOWNLOADS:
            return tilefinch_ui_text("DOWNLOADS");
        case PSP_UI_COLLECTION_SCREENSHOTS: return tilefinch_ui_text("SHOTS");
        default: {
            static const char saved[] = "Saved items";
            const char *name = tilefinch_ui_text(saved);
            return name != saved ? name : "SAVED";
        }
    }
}

static UiRect ui_collections_row_rect(const PspUiState *ui, size_t row)
{
    size_t first = ui->collections_first_row;
    return (UiRect) {
        UI_HOME_MARGIN,
        UI_COLLECTIONS_ROW_TOP
            + (int) (row - first) * UI_COLLECTIONS_ROW_STRIDE,
        480 - 2 * UI_HOME_MARGIN, UI_COLLECTIONS_ROW_HEIGHT
    };
}

static void draw_collection_icon(uint16_t *pixels, int width, int height,
                                 int stride, int x, int y,
                                 const unsigned char *rgba)
{
    if (rgba == NULL) return;
    for (int row = 0; row < (int) OFFLINE_LIBRARY_APP_ICON_EDGE; row++) {
        for (int column = 0; column < (int) OFFLINE_LIBRARY_APP_ICON_EDGE;
             column++) {
            const unsigned char *source = rgba
                + ((size_t) row * OFFLINE_LIBRARY_APP_ICON_EDGE + column) * 4u;
            unsigned parts = (source[3] * UI_BLEND_PARTS + 127u) / 255u;
            if (parts == 0 || x + column < 0 || x + column >= width
                || y + row < 0 || y + row >= height) continue;
            uint16_t color = rgb565(source[0], source[1], source[2]);
            uint16_t *target = pixels + (size_t) (y + row) * stride
                + x + column;
            *target = parts == UI_BLEND_PARTS
                ? color : blend565(color, *target, parts);
        }
    }
}

static TILEFINCH_OUT_OF_LINE void draw_collections(
                             const PspUiState *ui, uint16_t *pixels,
                             int width, int height, int stride,
                             UiSurfaceAccent accent)
{
    fill_rect(pixels, width, height, stride,
              (UiRect) {0, 0, width, height}, PSP_THEME_GROUND, 4);
    bool bookmarks = ui->collections_section == PSP_UI_COLLECTION_BOOKMARKS
        && ui->collections;
    unsigned mode = bookmarks ? ui->collections->bookmark_mode : PSP_BOOKMARK_ALL;
    const char *heading = mode == PSP_BOOKMARK_FILTERED ? "Filtered bookmarks"
        : mode == PSP_BOOKMARK_GROUPS ? "Browse groups"
        : mode == PSP_BOOKMARK_MOVE ? "Move to group"
        : mode == PSP_BOOKMARK_HOME ? "Home page"
        : mode == PSP_BOOKMARK_REMOVE ? "Remove?"
        : mode == PSP_BOOKMARK_TOOLS ? "Edit" : "COLLECTIONS";
    draw_surface_status(
        pixels, width, height, stride, accent.accent,
        tilefinch_ui_text(heading), 2u);

    size_t rows = ui_collections_row_count(ui);
    char count[16];
    snprintf(count, sizeof(count), "%u", (unsigned) rows);
    /* Same right rail the rows' trailing details use, so the column has
       one edge instead of two 8px apart. */
    int count_right = width - UI_HOME_MARGIN - PSP_THEME_SPACE_M;
    draw_text_right_aligned(
        pixels, width, height, stride, count_right,
        UI_COLLECTIONS_SECTION_TOP + 3, count, 8,
        PSP_THEME_TEXT_FAINT, 1, false);

    /* Section strip: the same L/R convention the options overlay uses.
       When the names are wider than the row (Cyrillic, Arabic and Hebrew
       names are), it shows the run of chips around the open section that
       fits, with an arrow on each side that has more. */
    enum { SECTIONS = PSP_UI_COLLECTION_SECTION_COUNT,
           ARROW = 6 + PSP_THEME_SPACE_XS };
    const char *names[SECTIONS];
    int chips[SECTIONS];
    int strip_right = count_right
        - chrome_text_width_bytes(count, strlen(count), 1, false)
        - PSP_THEME_SPACE_L;
    int space = strip_right - UI_HOME_MARGIN;
    int total = -PSP_THEME_SPACE_XS;
    unsigned active_section = ui->collections_section % SECTIONS;
    for (unsigned at = 0; at < SECTIONS; at++) {
        names[at] = ui_collection_section_name(at);
        chips[at] = chrome_text_width_bytes(names[at], strlen(names[at]), 1,
                                            true)
            + 2 * PSP_THEME_SPACE_M;
        total += chips[at] + PSP_THEME_SPACE_XS;
    }
    unsigned first_shown = 0, last_shown = SECTIONS - 1u;
    if (total > space) {
        first_shown = last_shown = active_section;
        int used = chips[active_section];
        for (bool grew = true; grew;) {
            grew = false;
            for (int side = 0; side < 2; side++) {
                unsigned next_first = first_shown
                    - (side == 1 && first_shown > 0);
                unsigned next_last = last_shown
                    + (side == 0 && last_shown + 1u < SECTIONS);
                if (next_first == first_shown && next_last == last_shown)
                    continue;
                int added = chips[side == 0 ? next_last : next_first]
                    + PSP_THEME_SPACE_XS;
                int arrows = (next_first > 0 ? ARROW : 0)
                    + (next_last + 1u < SECTIONS ? ARROW : 0);
                if (used + added + arrows > space) continue;
                used += added;
                first_shown = next_first;
                last_shown = next_last;
                grew = true;
            }
        }
    }
    int section_x = UI_HOME_MARGIN;
    int arrow_y = UI_COLLECTIONS_SECTION_TOP
        + UI_COLLECTIONS_SECTION_HEIGHT / 2;
    if (first_shown > 0) {
        draw_chevron(pixels, width, height, stride, section_x + 2, arrow_y,
                     -1, PSP_THEME_TEXT_FAINT);
        section_x += ARROW;
    }
    for (unsigned at = first_shown; at <= last_shown; at++) {
        UiRect chip = {
            section_x, UI_COLLECTIONS_SECTION_TOP,
            chips[at], UI_COLLECTIONS_SECTION_HEIGHT
        };
        bool active = at == active_section;
        if (active)
            fill_round_rect(
                pixels, width, height, stride, chip,
                PSP_THEME_RADIUS_CHIP, accent.accent, 4);
        draw_text_with_font(
            pixels, width, height, stride,
            chip.x + PSP_THEME_SPACE_M, chip.y + 3, names[at],
            TILEFINCH_UI_TRANSLATION_BYTES,
            /* The chip is sized to its own label, so the ellipsis reserve
               the shared text helper applies would clip a name that fits. */
            chip.x + chip.width + 3 * ui_ellipsis_advance(1, active, NULL),
            active ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_MUTED,
            1, NULL, active);
        section_x += chip.width + PSP_THEME_SPACE_XS;
    }
    if (last_shown + 1u < SECTIONS)
        draw_chevron(pixels, width, height, stride, section_x + 1, arrow_y,
                     1, PSP_THEME_TEXT_FAINT);
    fill_rect(pixels, width, height, stride,
              (UiRect) {0, UI_COLLECTIONS_ROW_TOP - 6, width, 1},
              PSP_THEME_LINE, 4);

    if (rows == 0) {
        const char *empty = ui->collections == NULL
                || ui->collections->empty_message == NULL
            ? "NOTHING HERE YET" : ui->collections->empty_message;
        draw_fitted_ui_text(pixels, width, height, stride, UI_HOME_MARGIN,
                            UI_COLLECTIONS_ROW_TOP + 8,
                            tilefinch_ui_text(empty),
                            width - UI_HOME_MARGIN, PSP_THEME_TEXT_MUTED, 1,
                            false);
        draw_surface_hint(
            pixels, width, height, stride,
            tilefinch_ui_text(mode == PSP_BOOKMARK_FILTERED
                ? "RIGHT SEARCH   O CLEAR" : "L/R SECTION   O BACK"), 2u);
        return;
    }

    size_t first = ui->collections_first_row;
    size_t end = first + UI_COLLECTIONS_VISIBLE_ROWS;
    if (end > rows) end = rows;
    bool confirming = false;
    for (size_t at = first; at < end; at++) {
        const PspUiCollectionsRow *row = &ui->collections->rows[at];
        UiRect box = ui_collections_row_rect(ui, at);
        bool selected = at == ui->collections_selection;
        bool activating = selected
            && ui->collections_delete_confirmation
                   == UI_COLLECTIONS_ACTIVATION_FEEDBACK;
        bool confirm = selected
            && ui->collections_delete_confirmation == (uint8_t) (at + 1u);
        if (confirm) confirming = true;
        if (selected) {
            fill_round_rect(
                pixels, width, height, stride, box, PSP_THEME_RADIUS_ROW,
                activating
                    ? blend565(accent.accent, PSP_THEME_SURFACE_FOCUS, 2)
                    : PSP_THEME_SURFACE_FOCUS,
                4);
            fill_round_edge_bar(
                pixels, width, height, stride, box, PSP_THEME_RADIUS_ROW,
                PSP_THEME_FOCUS_STROKE,
                confirm ? PSP_THEME_DANGER
                        : (ui->focus_settle_frames != 0
                               ? accent.accent_high : accent.accent));
        }
        int trailing_width = row->trailing[0] == '\0' ? 0
            : chrome_text_width_bytes(
                  row->trailing, strlen(row->trailing), 2, false)
              + PSP_THEME_SPACE_L;
        int content_x = box.x + PSP_THEME_SPACE_M;
        if (row->app_theme_valid) {
            /* The install preview's 1 px muted ring: it clears the focus
               bar on the left and leaves 3 px before the icon. */
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {content_x - 1, box.y + 6, 7, 24}, 3,
                PSP_THEME_TEXT_MUTED, 4);
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {content_x, box.y + 7, 5, 22}, 2,
                row->app_theme_rgb565, 4);
            content_x += 9;
        }
        if (row->icon_rgba != NULL) {
            draw_collection_icon(
                pixels, width, height, stride, content_x, box.y + 5,
                row->icon_rgba);
            content_x += (int) OFFLINE_LIBRARY_APP_ICON_EDGE
                + PSP_THEME_SPACE_S;
        }
        int row_right = box.x + box.width - PSP_THEME_SPACE_M
            - trailing_width;
        /* An untitled page's title is its address, which keeps its host;
           so does the address line under every saved page. */
        if (row->title != NULL && row->title == row->detail)
            draw_url_text(
                pixels, width, height, stride, content_x, box.y + 1,
                row->title, 64, row_right,
                selected ? PSP_THEME_TEXT : PSP_THEME_TEXT_BODY, 2,
                selected);
        else if (row->is_file && row->title != NULL)
            draw_file_name_text(
                pixels, width, height, stride, content_x, box.y + 1,
                row->title, row_right,
                selected ? PSP_THEME_TEXT : PSP_THEME_TEXT_BODY, 2,
                selected);
        else
            draw_page_text(
                pixels, width, height, stride,
                content_x, box.y + 1, row->title, 64, row_right,
                selected ? PSP_THEME_TEXT : PSP_THEME_TEXT_BODY, 2, NULL,
                selected);
        if (confirm)
            draw_text_with_font(
                pixels, width, height, stride,
                content_x, box.y + UI_COLLECTIONS_ROW_DETAIL_DY,
                tilefinch_ui_text(row->is_web_app
                                      ? "PRESS SQUARE AGAIN TO UNINSTALL"
                                      : "PRESS SQUARE AGAIN TO DELETE"),
                TILEFINCH_UI_TRANSLATION_BYTES, row_right, PSP_THEME_DANGER, 1,
                NULL, false);
        else if (mode > PSP_BOOKMARK_FILTERED)
            draw_page_text(
                pixels, width, height, stride, content_x, box.y + UI_COLLECTIONS_ROW_DETAIL_DY,
                row->detail, 64, row_right, PSP_THEME_TEXT_MUTED, 1, NULL, false);
        else
            draw_url_text(
                pixels, width, height, stride,
                content_x, box.y + UI_COLLECTIONS_ROW_DETAIL_DY,
                row->detail, 64, row_right, PSP_THEME_TEXT_MUTED, 1, false);
        if (row->trailing[0] != '\0')
            draw_text_right_aligned(
                pixels, width, height, stride,
                /* Shares the title's baseline rather than floating
                   between the row's two lines: on the selected row the
                   white title and its trailing figure then read as one
                   line. */
                box.x + box.width - PSP_THEME_SPACE_M, box.y + 1,
                row->trailing, PSP_UI_COLLECTIONS_TRAILING_CAPACITY,
                selected ? PSP_THEME_TEXT_BODY : PSP_THEME_TEXT_MUTED,
                2, false);
    }
    if (first != 0)
        draw_vertical_chevron(
            pixels, width, height, stride, width - 10,
            UI_COLLECTIONS_ROW_TOP + 4, -1, PSP_THEME_TEXT_FAINT, 4);
    if (end < rows)
        draw_vertical_chevron(
            pixels, width, height, stride, width - 10,
            UI_COLLECTIONS_ROW_TOP
                + (int) (UI_COLLECTIONS_VISIBLE_ROWS - 1u)
                      * UI_COLLECTIONS_ROW_STRIDE + 4,
            1, PSP_THEME_TEXT_FAINT, 4);

    bool deletable = ui->collections_selection < rows
        && ui->collections->rows[ui->collections_selection].deletable;
    const PspUiCollectionsRow *selected =
        ui->collections_selection < rows
            ? &ui->collections->rows[ui->collections_selection] : NULL;
    /* Whole catalog hints, never assembled from pieces: a saved item is
       always deletable, and only a web app (installed offline app) needs a
       recompile or says uninstall. */
    bool web_app = selected != NULL && selected->is_web_app;
    const char *hint;
    if (confirming) {
        hint = web_app ? tilefinch_ui_text("SQUARE UNINSTALL   O CANCEL")
                       : tilefinch_ui_text("SQUARE DELETE   O CANCEL");
    } else if (bookmarks) {
        hint = tilefinch_ui_text(mode > PSP_BOOKMARK_FILTERED ? "X Choose   O Return"
            : mode == PSP_BOOKMARK_FILTERED ? "X OPEN   SQUARE EDIT   RIGHT SEARCH   O CLEAR"
            : "X OPEN   SQUARE EDIT   RIGHT SEARCH   L/R SECTION");
    } else if (ui->collections_section == PSP_UI_COLLECTION_DOWNLOADS
               && selected != NULL && selected->offline_state != UINT8_MAX) {
        if (selected->offline_state == OFFLINE_ITEM_DOWNLOADING)
            hint = tilefinch_ui_text("X PAUSE   SQUARE DELETE   L/R SECTION");
        else if (selected->offline_state != OFFLINE_ITEM_READY)
            hint = tilefinch_ui_text("X RESUME   SQUARE DELETE   L/R SECTION");
        else if (selected->is_file)
            hint = tilefinch_ui_text("X DETAILS   SQUARE DELETE   L/R SECTION");
        else
            hint = tilefinch_ui_text("X PLAY   SQUARE DELETE   L/R SECTION");
    } else if (deletable && web_app && selected->needs_recompile) {
        hint = tilefinch_ui_text(
            "X RECOMPILE   SQUARE UNINSTALL   L/R SECTION");
    } else if (deletable && web_app) {
        hint = tilefinch_ui_text("X OPEN   SQUARE UNINSTALL   L/R SECTION");
    } else if (deletable) {
        hint = tilefinch_ui_text("X OPEN   SQUARE DELETE   L/R SECTION");
    } else {
        hint = tilefinch_ui_text("X OPEN   L/R SECTION");
    }
    draw_surface_hint(pixels, width, height, stride, hint, 2u);
}

/*
 * A dithered accent -> accent-hi ramp across `rect`, using the shared 4x4
 * ordered matrix. Ordered, not error-diffused: a pixel is a pure function
 * of (x, y), so a band that slides does not shimmer.
 */
static void fill_accent_ramp(uint16_t *pixels, int width, int height,
                             int stride, UiRect rect,
                             uint16_t from, uint16_t to)
{
    if (rect.width <= 0 || rect.height <= 0) return;
    unsigned fr = tilefinch_rgb565_red_code(from);
    unsigned fg = tilefinch_rgb565_green_code(from);
    unsigned fb = tilefinch_rgb565_blue_code(from);
    unsigned tr = tilefinch_rgb565_red_code(to);
    unsigned tg = tilefinch_rgb565_green_code(to);
    unsigned tb = tilefinch_rgb565_blue_code(to);
    unsigned span = (unsigned) rect.width;
    for (int y = 0; y < rect.height; y++) {
        /* weight == x * 16 / span, stepped without a per-pixel divide. */
        unsigned weight = 0u;
        unsigned remainder = 0u;
        for (int x = 0; x < rect.width; x++) {
            if (x != 0) {
                remainder += 16u;
                while (remainder >= span) {
                    remainder -= span;
                    weight++;
                }
            }
            unsigned threshold =
                ui_ordered_bayer[((unsigned) y & 3u) * 4u
                                 + ((unsigned) x & 3u)];
            unsigned red =
                (tr * weight + fr * (16u - weight) + threshold) / 16u;
            unsigned green =
                (tg * weight + fg * (16u - weight) + threshold) / 16u;
            unsigned blue =
                (tb * weight + fb * (16u - weight) + threshold) / 16u;
            if (red > 31u) red = 31u;
            if (green > 63u) green = 63u;
            if (blue > 31u) blue = 31u;
            put_pixel(pixels, width, height, stride,
                      rect.x + x, rect.y + y,
                      tilefinch_rgb565_pack_codes(red, green, blue));
        }
    }
}

static void draw_loading(const PspUiState *ui, uint16_t *pixels, int width,
                         int height, int stride, uint16_t accent)
{
    if (!ui->loading && !ui->page_activation_busy) return;
    /* One strip: determinate progress when known, otherwise a moving segment.
       Stacking activity and completion in adjacent rows read as two bars. */
    UiSurfaceAccent ramp = ui_surface_accent(
        (BrowserChromeTheme) ui->chrome_theme);
    (void) accent;
    int y = ui->chrome_visible ? UI_TOP_HEIGHT : 0;
    if (ui->loading && ui->progress_per_mille >= 0) {
        int filled = width * ui->progress_per_mille / 1000;
        fill_rect(pixels, width, height, stride,
                  (UiRect) { 0, y, width, 3 }, PSP_THEME_LINE, 4);
        fill_accent_ramp(pixels, width, height, stride,
                         (UiRect) { 0, y, filled, 3 },
                         ramp.accent, ramp.accent_high);
    } else {
        int segment = width / 4;
        int range = width + segment;
        int position = (int) (ui->loading_phase * 4u % (unsigned) range);
        fill_accent_ramp(pixels, width, height, stride,
                         (UiRect) { position - segment, y, segment, 3 },
                         ramp.accent, ramp.accent_high);
    }
}

static void draw_danzeff_character(
    uint16_t *pixels, int width, int height, int stride,
    int x, int y, char character, uint16_t color, int scale)
{
    char label[2] = {character, '\0'};
    if (character == '\0') return;
    if (character == '\b') label[0] = '<';
    else if (character == ' ') label[0] = '_';
    draw_text(pixels, width, height, stride, x, y, label, 1, color, scale);
}

static TILEFINCH_OUT_OF_LINE void draw_text_entry(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t panel, uint16_t accent, uint16_t text,
    uint16_t muted)
{
    const PspUiTextEntryView *view = ui->text_entry;
    if (view == NULL || view->text == NULL) return;
    /* Keep the panel and both legend baselines above the physical LCD edge.
       The former 7..265 extent left the second bitmap-font descent in the
       last scanlines, where overscan and the panel clip made it look cut. */
    UiRect box = {8, 5, width - 16, height - 18};
    /* Text entry owns a synchronous controller loop and only presents when
       its contents change. Applying the ordinary overlay entrance transform
       here would therefore freeze the modal at its first, downward-offset
       animation frame until the user moved a control. Draw it settled. */
    uint16_t field = PSP_THEME_SURFACE;
    (void) panel;
    draw_panel_shell(pixels, width, height, stride, box);
    /* Keep the control legends out of the LCD's least reliable bottom
       scanlines. The keyboard is lifted below to leave this full-height
       hint region without overlapping its selected-cell expansion. */
    draw_panel_hint_bar(pixels, width, height, stride, box,
                        box.y + box.height - 40);
    draw_text(
        pixels, width, height, stride, box.x + 14, box.y + 11,
        view->description == NULL ? "Enter text" : view->description,
        30, text, 2);
    draw_text(
        pixels, width, height, stride, box.x + box.width - 114,
        box.y + 14,
        view->numbers
            ? (view->shifted ? "Symbols" : "Numbers")
            : (view->shifted ? "Uppercase" : "Lowercase"),
        12, accent, 1);

    UiRect input = {box.x + 12, box.y + 39, box.width - 24, 30};
    if (view->replace_all) {
        fill_round_rect(pixels, width, height, stride, input,
                        PSP_THEME_RADIUS_ROW + PSP_THEME_FOCUS_STROKE,
                        accent, 4);
        fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {input.x + PSP_THEME_FOCUS_STROKE,
                      input.y + PSP_THEME_FOCUS_STROKE,
                      input.width - 2 * PSP_THEME_FOCUS_STROKE,
                      input.height - 2 * PSP_THEME_FOCUS_STROKE},
            PSP_THEME_RADIUS_ROW, field, 4);
    } else {
        fill_round_rect(pixels, width, height, stride, input,
                        PSP_THEME_RADIUS_ROW, field, 4);
    }
    size_t length = strlen(view->text);
    size_t cursor = view->cursor;
    if (cursor > length) cursor = length;
    const size_t visible_characters = 69;
    size_t start = cursor > visible_characters / 2u
        ? cursor - visible_characters / 2u : 0u;
    if (length - start > visible_characters
        && cursor + visible_characters / 2u >= length)
        start = length - visible_characters;
    while (start < length
           && ((unsigned char) view->text[start] & 0xc0u)
                  == 0x80u) start++;
    draw_text(
        pixels, width, height, stride, input.x + 9, input.y + 10,
        view->text + start, visible_characters, text, 1);
    if (!view->replace_all) {
        size_t cursor_offset = cursor >= start ? cursor - start : 0;
        if (cursor_offset > visible_characters)
            cursor_offset = visible_characters;
        int cursor_x = input.x + 9 + chrome_text_width_bytes(
            view->text + start, cursor_offset, 1, false);
        if (cursor_x > input.x + input.width - 4)
            cursor_x = input.x + input.width - 4;
        fill_rect(
            pixels, width, height, stride,
            (UiRect) {cursor_x, input.y + 8, 1, 16}, accent, 4);
    }

    draw_text(
        pixels, width, height, stride, box.x + 15, box.y + 80,
        "BOOKMARKS AND HISTORY", 24, muted, 1);
    if (view->suggestion_count == 0) {
        draw_text(
            pixels, width, height, stride, box.x + 15, box.y + 102,
            view->replace_all
                ? "TYPE TO FIND A SAVED PAGE"
                : "NO SAVED PAGE MATCHES YET",
            34, muted, 1);
    }
    size_t suggestion_count = view->suggestion_count;
    if (suggestion_count > PSP_UI_TEXT_SUGGESTION_LIMIT)
        suggestion_count = PSP_UI_TEXT_SUGGESTION_LIMIT;
    for (size_t i = 0; i < suggestion_count; i++) {
        /* The selected row carries a second URL line. Leave real descent
           space below it instead of ending the highlight on the glyphs. */
        int row_y = box.y + 98 + (int) i * 32;
        bool selected = view->suggestion_selection == (int) i;
        if (selected) {
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 11, row_y - 5, 282, 30},
                PSP_THEME_RADIUS_ROW, accent, 4);
        }
        const TilefinchSettingsSuggestion *suggestion =
            view->suggestions == NULL ? NULL : &view->suggestions[i];
        const char *suggestion_text = suggestion == NULL
            ? "" : (suggestion->title == NULL
                         || suggestion->title[0] == '\0'
                     ? suggestion->url : suggestion->title);
        bool bookmark = suggestion != NULL && suggestion->bookmark;
        /* Bookmark carries the accent, history a plain raised surface; on
           the accent-filled selected row both invert to the dark ink so the
           chip never fights the fill it sits on. */
        UiRect source_badge = {box.x + 17, row_y - 2, 14, 12};
        fill_round_rect(
            pixels, width, height, stride, source_badge,
            PSP_THEME_RADIUS_CHIP,
            selected ? PSP_THEME_ON_ACCENT
                     : (bookmark ? accent : PSP_THEME_SURFACE_FOCUS), 4);
        const char *source_label = bookmark ? "B" : "H";
        int source_label_width = chrome_text_width_bytes(
            source_label, 1u, 1, true);
        draw_text_bold(
            pixels, width, height, stride,
            source_badge.x + (source_badge.width - source_label_width) / 2,
            source_badge.y + 2, source_label, 1,
            selected ? PSP_THEME_TEXT
                     : (bookmark ? PSP_THEME_ON_ACCENT
                                 : PSP_THEME_TEXT_BODY), 1);
        /* An untitled page shows its address, which keeps its host. */
        if (suggestion != NULL && suggestion_text == suggestion->url)
            draw_url_text(
                pixels, width, height, stride, box.x + 37, row_y,
                suggestion_text, 39, box.x + 293,
                selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY,
                1, true);
        else
            draw_page_text(
                pixels, width, height, stride, box.x + 37, row_y,
                suggestion_text == NULL ? "" : suggestion_text, 39,
                box.x + 293,
                selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY,
                1, NULL, true);
        if (selected && suggestion != NULL && suggestion->url != NULL)
            draw_url_text(
                pixels, width, height, stride, box.x + 37, row_y + 11,
                suggestion->url, 39, box.x + 293,
                PSP_THEME_ON_ACCENT, 1, false);
    }

    const int keyboard_x = box.x + box.width - 143;
    const int keyboard_y = box.y + 76;
    /* The keyboard ends above the two-line control legend even when the
       selected cell expands by three pixels. */
    const int cell_size = 44;
    const int gap = 2;
    for (unsigned pass = 0; pass < 2u; pass++) {
      for (unsigned cell = 0; cell < 9u; cell++) {
        int x = keyboard_x + (int) (cell % 3u) * (cell_size + gap);
        int y = keyboard_y + (int) (cell / 3u) * (cell_size + gap);
        bool selected = cell == view->cell;
        if (selected != (pass == 1u)) continue;
        int expansion = selected ? 3 : 0;
        int character_scale = selected ? 2 : 1;
        uint16_t cell_color = selected ? accent : field;
        uint16_t character_color =
            selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY;
        fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {x - expansion, y - expansion,
                      cell_size + expansion * 2,
                      cell_size + expansion * 2},
            PSP_THEME_RADIUS_ROW, cell_color, 4);
        DanzeffInputMode mode = view->numbers
            ? DANZEFF_INPUT_NUMBERS : DANZEFF_INPUT_LETTERS;
        draw_danzeff_character(
            pixels, width, height, stride,
            x + (selected ? 18 : 20), y + (selected ? 0 : 4),
            danzeff_input_character(
                mode, view->shifted, cell,
                DANZEFF_INPUT_TRIANGLE), character_color, character_scale);
        draw_danzeff_character(
            pixels, width, height, stride,
            x + (selected ? 2 : 6), y + (selected ? 16 : 18),
            danzeff_input_character(
                mode, view->shifted, cell,
                DANZEFF_INPUT_SQUARE), character_color, character_scale);
        draw_danzeff_character(
            pixels, width, height, stride,
            x + (selected ? 18 : 20), y + (selected ? 32 : 31),
            danzeff_input_character(
                mode, view->shifted, cell,
                DANZEFF_INPUT_CROSS), character_color, character_scale);
        draw_danzeff_character(
            pixels, width, height, stride,
            x + (selected ? 34 : 34), y + (selected ? 16 : 18),
            danzeff_input_character(
                mode, view->shifted, cell,
                DANZEFF_INPUT_CIRCLE), character_color, character_scale);
      }
    }
    draw_text(
        pixels, width, height, stride, box.x + 14,
        box.y + box.height - 35,
        "Stick center + TRI Delete   L Mode   R Shift", 48, muted, 1);
    draw_text(
        pixels, width, height, stride, box.x + 14,
        box.y + box.height - 21,
        view->allow_submit
            ? "Start Done   R+Start Enter   Select Cancel"
            : (view->navigation
                   ? "X Pick   Start Go   Select Cancel"
                   : "X Pick   Start Done   Select Cancel"),
        52,
        PSP_THEME_TEXT_BODY, 1);
}

static TILEFINCH_OUT_OF_LINE void draw_text_picker(const TilefinchSelection *s,
    uint16_t *pixels, int width, int height, int stride, uint16_t accent)
{
    if (!s) return;
    for (unsigned i = 0; i < s->count; i++) {
        TilefinchRect r = s->rects[i];
        /* Page coordinates are physical even in a mirrored browser UI. */
        UiRect box = ui_mirrored((UiRect){r.x, r.y, r.width, r.height});
        fill_rect(pixels, width, height, stride, box, accent, 1);
        outline_rect(pixels, width, height, stride, box, accent, 1);
    }
    /* Keep the moving endpoint visible even on the last line. */
    UiRect box = {6, s->tip_y >= height / 2 ? 4 : height - 48, width - 12, 44};
    draw_panel_shell(pixels, width, height, stride, box);
    draw_panel_hint_bar(pixels, width, height, stride, box, box.y + 24);
    const char *action = s->limit ? "Selection too long"
        : s->extending ? "X Copy   □ More" : "X Start   □ More";
    const char *label = tilefinch_ui_text(action);
    int left = box.x + box.width - 12 - chrome_text_width_bytes(label, strlen(label), 1, true);
    if (left < box.x + box.width / 2) left = box.x + box.width / 2;
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 12, box.y + 8,
        s->text, left - 8, PSP_THEME_TEXT_BODY, 1, false);
    draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 8, label,
        box.x + box.width - 8, accent, 1, true);
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 12, box.y + 26,
        tilefinch_ui_text("Left/right: word   Up/down: line   L/R: letter"),
        box.x + box.width - 8, PSP_THEME_TEXT_BODY, 1, false);
}

static TILEFINCH_OUT_OF_LINE void draw_find(
                      const PspUiState *ui, uint16_t *pixels, int width,
                      int height, int stride, uint16_t panel,
                      uint16_t accent, uint16_t text, uint16_t muted)
{
    const PspUiFindView *view = ui->find_view;
    if (view == NULL) return;
    UiRect box = {14, height - UI_BOTTOM_HEIGHT - 48, width - 28, 42};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_shell(pixels, width, height, stride, box);
    draw_panel_hint_bar(pixels, width, height, stride, box, box.y + 26);
    fill_round_edge_bar(pixels, width, height, stride, box,
                        PSP_THEME_RADIUS_PANEL, 4, accent);
    char count[24];
    if (view->match_count == 0) {
        snprintf(count, sizeof(count), "NO MATCHES");
    } else {
        snprintf(count, sizeof(count), "%u / %u%s",
                 (unsigned) view->selected + 1u,
                 (unsigned) view->match_count,
                 view->truncated ? "+" : "");
    }
    draw_text(pixels, width, height, stride, box.x + 13, box.y + 8,
              "FIND", 6, accent, 1);
    draw_text(pixels, width, height, stride, box.x + 54, box.y + 8,
              view->query, 48, text, 1);
    draw_text(pixels, width, height, stride, box.x + box.width - 82,
              box.y + 8, count, 13, PSP_THEME_TEXT_BODY, 1);
    draw_text(pixels, width, height, stride, box.x + 13, box.y + 26,
              view->wrapped
                  ? "WRAPPED  UP/DOWN MATCH  L/R SCROLL"
                  : "UP/DOWN MATCH  L/R SCROLL  X EDIT",
              46, muted, 1);
}

/* Words that stay capitalised when a legacy all-caps status is presented in
   sentence case. Single letters other than the article "A" are button names
   (X, O, L/R) and are kept as well. */
static bool ui_status_word_keeps_case(const char *word, size_t length)
{
    static const char *const kept[] = {
        "ABI", "AP", "CPU", "CSS", "DNS", "GB", "HTML", "HTTP", "HTTPS",
        "ID", "IP", "JS", "KB", "MB", "OK", "OSK", "PSP", "QR", "RAM", "SSL",
        "TLS", "UI", "UMD", "URL", "URLS", "USB", "UTC", "WPA", "XMB"
    };
    if (length == 1) return word[0] != 'A';
    for (size_t at = 0; at < sizeof(kept) / sizeof(kept[0]); at++) {
        if (strlen(kept[at]) == length
            && memcmp(kept[at], word, length) == 0) return true;
    }
    return false;
}

/* Case of a Latin letter the Latin-script catalogs (Spanish, French,
   German, Portuguese) write in their all-caps status translations: ASCII,
   Latin-1 Supplement and Latin Extended-A. 1 is a capital, -1 a small
   letter, 0 anything else; other scripts keep their bytes untouched. */
static int ui_status_latin_case(unsigned codepoint)
{
    if (codepoint >= 'A' && codepoint <= 'Z') return 1;
    if (codepoint >= 'a' && codepoint <= 'z') return -1;
    if (codepoint < 0xc0u || codepoint > 0x17fu || codepoint == 0xd7u
        || codepoint == 0xf7u) return 0;
    if (codepoint < 0x100u) return codepoint < 0xdfu ? 1 : -1;
    if (codepoint == 0x130u || codepoint == 0x178u) return 1;
    if (codepoint == 0x131u || codepoint == 0x138u || codepoint == 0x149u
        || codepoint == 0x17fu) return -1;
    bool odd_capitals = (codepoint >= 0x139u && codepoint <= 0x148u)
        || codepoint >= 0x179u;
    return ((codepoint & 1u) != 0) == odd_capitals ? 1 : -1;
}

/* Lowercases one capital in place. Every Latin-1/Extended-A capital and its
   small letter are both two UTF-8 bytes, so the text keeps its length.
   U+0130 has no single-codepoint small form and stays as written. */
static void ui_status_lowercase_letter(char *letter, unsigned codepoint)
{
    if (codepoint < 0x80u) {
        *letter = (char) tolower((unsigned char) *letter);
        return;
    }
    unsigned lower = codepoint < 0x100u ? codepoint + 0x20u
        : codepoint == 0x178u ? 0xffu
        : codepoint == 0x130u ? codepoint : codepoint + 1u;
    letter[0] = (char) (0xc0u | (lower >> 6));
    letter[1] = (char) (0x80u | (lower & 0x3fu));
}

void psp_ui_status_sentence_case(char *text)
{
    if (text == NULL) return;
    size_t bytes = strlen(text);
    unsigned codepoint = 0;
    for (size_t at = 0; at < bytes;) {
        at += font_utf8_next(text + at, bytes - at, &codepoint);
        if (ui_status_latin_case(codepoint) < 0) return;
    }
    bool first_word = true;
    for (size_t at = 0; at < bytes;) {
        size_t used = font_utf8_next(text + at, bytes - at, &codepoint);
        if (ui_status_latin_case(codepoint) <= 0) {
            at += used;
            continue;
        }
        /* An accented capital continues its word ("TÉLÉCHARGEMENT"); it
           never splits it into separately cased pieces. */
        size_t start = at;
        size_t initial = used;
        while (at < bytes && ui_status_latin_case(codepoint) > 0) {
            at += used;
            if (at < bytes)
                used = font_utf8_next(text + at, bytes - at, &codepoint);
        }
        size_t length = at - start;
        /* "WI-FI" is a trademark spelling, "Wi-Fi": its second half keeps
           a capital initial like the start of a sentence. */
        bool capital_initial = first_word
            || (length == 2 && memcmp(text + start, "FI", 2) == 0
                && start >= 3 && text[start - 1] == '-'
                && toupper((unsigned char) text[start - 3]) == 'W'
                && toupper((unsigned char) text[start - 2]) == 'I');
        if (!ui_status_word_keeps_case(text + start, length)) {
            for (size_t letter = capital_initial ? start + initial : start;
                 letter < at;) {
                size_t letter_bytes = font_utf8_next(
                    text + letter, at - letter, &codepoint);
                ui_status_lowercase_letter(text + letter, codepoint);
                letter += letter_bytes;
            }
        }
        first_word = false;
    }
}

/* The language-pack offer: the toast's shape and motion with a third line
   for the question. Lines step down to scale 1 when the chosen chrome
   scale cannot fit the longest label ("Traditional Chinese"). */
/* The two offer toasts: the language-pack offer and the interface-language
   repair offer. Whole catalog lines, never a sentence built around a name. */
static TILEFINCH_OUT_OF_LINE void draw_offer_toast(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent)
{
    const char *lines[3];
    if (ui->toast_kind == PSP_UI_TOAST_LANGUAGE_REPAIR) {
        const TilefinchUiLanguageSpec *language =
            tilefinch_ui_language_spec(ui->toast_payload);
        if (language == NULL) return;
        /* The English name: the native one may need the missing pack. */
        lines[0] = language->label;
        lines[1] = tilefinch_ui_text(ui->status);
        lines[2] = tilefinch_ui_text("X Open   O Back");
    } else {
        const TilefinchGlyphPackSpec *spec =
            tilefinch_glyph_pack_spec(
                (TilefinchGlyphPack) ui->toast_payload);
        if (spec == NULL) return;
        lines[0] = tilefinch_ui_text(spec->label);
        lines[1] = tilefinch_ui_text(
            "This page needs this language pack. Install it?");
        lines[2] = tilefinch_ui_text(
            "X Install...   Triangle Don't ask again");
    }
    int scale = browser_ui_scale(ui);
    int text_width = 0;
    for (int attempt = 0; attempt < 2; attempt++) {
        text_width = 0;
        for (size_t at = 0; at < 3u; at++) {
            int line = chrome_text_width_bytes(
                lines[at], strlen(lines[at]), scale, at == 0u);
            if (line > text_width) text_width = line;
        }
        if (scale == 1 || text_width <= width - 48) break;
        scale = 1;
    }
    int box_width = text_width + 24;
    if (box_width > width - 24) box_width = width - 24;
    int line_step = scale == 2 ? 22 : 16;
    int box_height = 3 * line_step + (scale == 2 ? 8 : 6);
    int reserved_bottom = ui_bottom_bar_shown(ui) ? browser_bottom_height(ui) : 0;
    UiRect box = { (width - box_width) / 2,
                   height - reserved_bottom - box_height - 8,
                   box_width, box_height };
    unsigned toast_frames = ui->toast_entry_frames;
    if (toast_frames > PSP_THEME_MOTION_TOAST_FRAMES)
        toast_frames = PSP_THEME_MOTION_TOAST_FRAMES;
    box.y += (int) ui_toast_rise[toast_frames];
    fill_round_rect(
        pixels, width, height, stride,
        (UiRect) {box.x + 2, box.y + 3, box.width, box.height},
        PSP_THEME_RADIUS_PANEL, rgb565(0, 0, 0), 2);
    fill_round_rect(pixels, width, height, stride, box,
                    PSP_THEME_RADIUS_PANEL, PSP_THEME_PANEL, 4);
    fill_round_edge_bar(pixels, width, height, stride, box,
                        PSP_THEME_RADIUS_PANEL, 4, accent);
    /* A line that was measured to fit is drawn without a right bound: the
       ellipsis reserve would otherwise clip its last word. */
    int right = text_width <= box.width - 22
        ? 0x3fffffff : box.x + box.width - 10;
    const uint16_t colors[3] = {
        PSP_THEME_TEXT, PSP_THEME_TEXT_BODY, PSP_THEME_TEXT_MUTED
    };
    int y = box.y + (scale == 2 ? 5 : 4);
    for (size_t at = 0; at < 3u; at++) {
        draw_text_with_font(pixels, width, height, stride, box.x + 12,
                            y + (int) at * line_step, lines[at],
                            96, right, colors[at], scale,
                            NULL, at == 0u);
    }
}

/* Bytes of the first `characters` UTF-8 characters of text. */
static size_t ui_utf8_prefix_bytes(const char *text, size_t characters)
{
    size_t bytes = strlen(text), at = 0;
    for (size_t counted = 0; counted < characters && at < bytes; counted++) {
        unsigned codepoint = 0;
        at += font_utf8_next(text + at, bytes - at, &codepoint);
    }
    return at;
}

/* The space at which a toast too long for one line wraps: the last one
   that leaves the first line within `maximum` characters and `limit`
   pixels. Visual-order RTL text reads from its right end, so there it is
   the first space whose right part fits. Only single spaces break; NULL
   when the text fits or has no usable space. */
static char *ui_toast_wrap_space(char *text, size_t maximum, int limit,
                                 int scale, bool right_to_left)
{
    size_t bytes = strlen(text);
    size_t total = utf8_character_count(text, bytes);
    int total_width = chrome_text_width_bytes(text, bytes, scale, false);
    if (total <= maximum && total_width <= limit) return NULL;
    char *chosen = NULL;
    size_t characters = 0;
    int line_width = 0;
    for (size_t at = 0; at < bytes;) {
        unsigned codepoint = 0;
        size_t consumed = 0;
        size_t used = ui_text_next_glyph(
            text + at, bytes - at, &codepoint, &consumed);
        if (used == 0) break;
        int advance = chrome_glyph_advance(codepoint, scale, false);
        bool breakable = codepoint == ' ' && at > 0 && at + 1u < bytes
            && text[at + 1u] != ' ' && text[at - 1u] != ' ';
        if (breakable && right_to_left) {
            if (total - characters - 1u <= maximum
                && total_width - line_width - advance <= limit)
                return text + at;
        } else if (breakable) {
            if (characters > maximum || line_width > limit) break;
            chosen = text + at;
        }
        characters += consumed;
        line_width += advance;
        at += used;
    }
    return chosen;
}

/* Appends one status line's display text at output + at: its catalog
   value, or for a line ending in a progress count (" 45%"), the value of
   the text before the count followed by the count as is. A line with no
   key stays English. Returns the new end. */
static size_t ui_toast_append_line(char *output, size_t capacity, size_t at,
                                   char *line, bool *translated)
{
    const char *value = tilefinch_ui_text(line);
    const char *count = "";
    char *space = strrchr(line, ' ');
    if (value == line && space != NULL && space != line
        && space[1] >= '0' && space[1] <= '9') {
        const char *digit = space + 1;
        while (*digit >= '0' && *digit <= '9') digit++;
        if (digit[0] == '%' && digit[1] == '\0') {
            *space = '\0';
            value = tilefinch_ui_text(line);
            *space = ' ';
            if (value != line) count = space;
            else value = line;
        }
    }
    if (translated != NULL) *translated = value != line;
    /* The count stays where the line reads to: on the left of a
       right-to-left value. */
    const char *pieces[] = {value, count[0] == ' ' ? " " : NULL,
                            count[0] == ' ' ? count + 1 : NULL};
    if (at >= capacity) return at;
    psp_ui_join_reading_order(output + at, capacity - at, pieces, 3u);
    return at + strlen(output + at);
}

/* The toast's display text: callers keep a stable English status for
   progress and expiry comparisons, so it is translated here, one line at a
   time (a catalog key holds no line break). True when its first line came
   from the catalog. */
static bool ui_toast_presentation(const char *status, char *output,
                                  size_t capacity)
{
    char english[PSP_UI_STATUS_CAPACITY];
    copy_string(english, sizeof(english), status);
    char *second = strchr(english, '\n');
    if (second != NULL) *second++ = '\0';
    bool translated = false;
    size_t at = ui_toast_append_line(output, capacity, 0, english,
                                     &translated);
    if (second != NULL && at + 1u < capacity) {
        output[at++] = '\n';
        output[at] = '\0';
        (void) ui_toast_append_line(output, capacity, at, second, NULL);
    }
    return translated;
}

static void draw_toast(const PspUiState *ui, uint16_t *pixels, int width,
                       int height, int stride, uint16_t panel,
                       uint16_t accent, uint16_t text)
{
    if (ui->toast_frames == 0 || ui->status[0] == '\0') return;
    /* A menu's own feedback shows over it; a page toast raised before the
       menu opened waits until the page is back. */
    if (ui->screen != PSP_UI_SCREEN_PAGE && ui->toast_on_page) return;
    if (ui->toast_kind == PSP_UI_TOAST_VIDEO_DETAILS) {
        /* Every progress presentation shows the same selected row. Use a
           fixed strip, not three text measurement passes and a blended
           shadow per frame. The existing native Circle route cancels it. */
        int scale = browser_ui_scale(ui), line = scale == 2 ? 22 : 16;
        int bottom = height - (ui_bottom_bar_shown(ui) ? browser_bottom_height(ui) : 0);
        int top = bottom - 3 * line - 8;
        fill_rect(pixels, width, height, stride, (UiRect){0,top,width,bottom-top}, panel, 4);
        fill_rect(pixels, width, height, stride, (UiRect){0,top,width,1}, accent, 4);
        draw_page_text(pixels,width,height,stride,12,top+4,ui->video_details.title,
                            48,width-12,text,scale,NULL,true);
        draw_page_text(pixels,width,height,stride,12,top+4+line,ui->video_details.channel,
                            24,width-12,PSP_THEME_TEXT_BODY,scale,NULL,false);
        char controls[288];
        const char *cancel = tilefinch_ui_text("O Cancel");
        if (ui->cursor_visible) copy_string(controls, sizeof(controls), cancel);
        else snprintf(controls, sizeof(controls), "%s    %s", tilefinch_ui_text("X PLAY"), cancel);
        draw_text_with_font(pixels,width,height,stride,12,top+4+2*line,controls,
                            64,width-12,PSP_THEME_TEXT_MUTED,scale,NULL,false);
        return;
    }
    if (ui->toast_kind == PSP_UI_TOAST_GLYPH_OFFER
        || ui->toast_kind == PSP_UI_TOAST_LANGUAGE_REPAIR) {
        if (ui->screen == PSP_UI_SCREEN_PAGE
            || (ui->screen == PSP_UI_SCREEN_HOME
                && ui->toast_kind == PSP_UI_TOAST_LANGUAGE_REPAIR))
            draw_offer_toast(ui, pixels, width, height, stride, accent);
        return;
    }
    /* Two catalog values of at most 256 bytes, in practice far shorter. */
    char presented[384];
    bool translated = ui_toast_presentation(
        ui->status, presented, sizeof(presented));
    psp_ui_status_sentence_case(presented);
    char *embedded_second_line = strchr(presented, '\n');
    const char *second_line = embedded_second_line;
    if (embedded_second_line != NULL) {
        *embedded_second_line++ = '\0';
        second_line = embedded_second_line;
        /* Toasts intentionally support one explanatory continuation line.
           Flatten any later line break rather than letting an error grow an
           unbounded modal over the page. */
        char *extra_line = strchr(embedded_second_line, '\n');
        if (extra_line != NULL) *extra_line = ' ';
    }
    if (ui->toast_kind == PSP_UI_TOAST_TLS)
        second_line = ui_tls_guidance_text(ui->toast_payload);
    else if (ui->toast_kind == PSP_UI_TOAST_WIFI_SIGN_IN)
        second_line = tilefinch_ui_text("X Open Wi-Fi sign-in  O Cancel");
    else if (ui->toast_kind == PSP_UI_TOAST_HEAVY_SCRIPTS)
        second_line = tilefinch_ui_text("X Stop page scripts  O Keep reading");
    else if (ui->toast_kind == PSP_UI_TOAST_SCRIPTS_OFF_OFFER)
        second_line = tilefinch_ui_text("Load without scripts?  X Yes  O No");
    else if (ui->toast_kind == PSP_UI_TOAST_BASIC_DEFAULT)
        second_line = tilefinch_ui_text("X Try full page  O Keep Basic view");
    bool multiline = second_line != NULL && second_line[0] != '\0';
    int scale = browser_ui_scale(ui);
    size_t viewport_maximum = width > 48
        ? (size_t) (width - 48) / (size_t) (6 * scale)
        : 1u;
    const char *first_line = presented;
    if (!multiline) {
        /* A status longer than one line (a long key, or its translation)
           wraps at a space into the explanatory second line rather than
           losing its end, often the action, to the ellipsis. */
        size_t single_maximum = scale == 2
            ? PSP_UI_LARGE_TOAST_CHARACTER_LIMIT : 56u;
        if (single_maximum > viewport_maximum)
            single_maximum = viewport_maximum;
        bool right_to_left = translated && ui_chrome_right_to_left();
        char *space = ui_toast_wrap_space(
            presented, single_maximum, width - 48, scale, right_to_left);
        if (space != NULL) {
            *space = '\0';
            /* Visual-order RTL text starts its sentence at the right. */
            first_line = right_to_left ? space + 1 : presented;
            second_line = right_to_left ? presented : space + 1;
            multiline = true;
        }
    }
    if (multiline && scale > 1) {
        size_t first_length = strlen(first_line);
        size_t second_length = strlen(second_line);
        int first_scaled = chrome_text_width_bytes(
            first_line, first_length, scale, false);
        int second_scaled = chrome_text_width_bytes(
            second_line, second_length, scale, false);
        if (first_scaled > width - 48 || second_scaled > width - 48)
            scale = 1;
    }
    /* Derive the final text capacity from the actual toast interior. Large
       single-line status remains conservatively cell-bounded. A multiline
       diagnostic gets a slightly longer bound when the proportional face's
       measured pixels fit, and falls back to the cell bound on a narrow
       surface. */
    size_t preferred_maximum = multiline
        ? PSP_UI_MULTILINE_TOAST_CHARACTER_LIMIT
        : (scale == 2 ? PSP_UI_LARGE_TOAST_CHARACTER_LIMIT : 56u);
    size_t maximum = preferred_maximum;
    if (!multiline && maximum > viewport_maximum)
        maximum = viewport_maximum;
    /* Limits count characters, as draw_text does; a translation's
       multibyte characters are measured whole. ASCII is unchanged. */
    size_t first_characters = utf8_character_count(
        first_line, strlen(first_line));
    size_t second_characters = second_line == NULL ? 0u
        : utf8_character_count(second_line, strlen(second_line));
    size_t characters = first_characters > second_characters
        ? first_characters : second_characters;
    if (characters > maximum) characters = maximum;
    int first_width = chrome_text_width_bytes(
        first_line, ui_utf8_prefix_bytes(first_line, maximum),
        scale, false);
    int second_width = second_line == NULL ? 0 : chrome_text_width_bytes(
        second_line, ui_utf8_prefix_bytes(second_line, maximum),
        scale, false);
    int text_width = first_width > second_width ? first_width : second_width;
    if (multiline && text_width > width - 48) {
        maximum = preferred_maximum < viewport_maximum
            ? preferred_maximum : viewport_maximum;
        first_width = chrome_text_width_bytes(
            first_line, ui_utf8_prefix_bytes(first_line, maximum),
            scale, false);
        second_width = second_line == NULL ? 0 : chrome_text_width_bytes(
            second_line, ui_utf8_prefix_bytes(second_line, maximum),
            scale, false);
        text_width = first_width > second_width ? first_width : second_width;
    }
    int box_width = multiline
        ? text_width + 24 : (int) characters * 6 * scale + 24;
    /* Translated text can be wider than its character cells: grow the
       panel only when the text would otherwise cross its right edge. */
    if (box_width < text_width + 12) box_width = text_width + 24;
    if (box_width > width - 24) box_width = width - 24;
    int reserved_bottom = ui->screen == PSP_UI_SCREEN_PAGE
                           && ui_bottom_bar_shown(ui)
        ? browser_bottom_height(ui)
        : (psp_ui_screen_is_native_surface(ui->screen)
               ? UI_SURFACE_HINT_HEIGHT : 0);
    int box_height = multiline
        ? (scale == 2 ? 52 : 38) : (scale == 2 ? 32 : 23);
    UiRect box = { (width - box_width) / 2,
                   height - reserved_bottom - box_height - 8,
                   box_width, box_height };
    unsigned toast_frames = ui->toast_entry_frames;
    if (toast_frames > PSP_THEME_MOTION_TOAST_FRAMES)
        toast_frames = PSP_THEME_MOTION_TOAST_FRAMES;
    box.y += (int) ui_toast_rise[toast_frames];
    (void) panel;
    (void) text;
    fill_round_rect(
        pixels, width, height, stride,
        (UiRect) {box.x + 2, box.y + 3, box.width, box.height},
        PSP_THEME_RADIUS_PANEL, rgb565(0, 0, 0), 2);
    fill_round_rect(pixels, width, height, stride, box,
                    PSP_THEME_RADIUS_PANEL, PSP_THEME_PANEL, 4);
    fill_round_edge_bar(pixels, width, height, stride, box,
                        PSP_THEME_RADIUS_PANEL, 4, accent);
    int first_y = box.y + (multiline
        ? (scale == 2 ? 5 : 4) : (scale == 2 ? 9 : 8));
    draw_text(pixels, width, height, stride, box.x + 12, first_y,
              first_line, maximum, PSP_THEME_TEXT, scale);
    if (multiline) {
        draw_text(
            pixels, width, height, stride, box.x + 12,
            box.y + (scale == 2 ? 27 : 20), second_line, maximum,
            PSP_THEME_TEXT, scale);
    }
}

typedef struct {
    const PspUiState *ui;
    uint16_t *pixels;
    int width;
    int height;
    int stride;
    UiChromePalette palette;
} PspUiCompositeContext;

#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
static PspUiCompositeTiming psp_ui_validation_timing;
#endif

/* Native surfaces are common during a session but absent from the steady
   browser frame. Keep their substantial painters out of the browser's
   instruction-cache footprint without mislabeling them as cold code. */
static TILEFINCH_OUT_OF_LINE void psp_ui_composite_native(
    const PspUiCompositeContext *context)
{
    const PspUiState *ui = context->ui;
    UiSurfaceAccent surface_accent = ui_surface_accent(
        (BrowserChromeTheme) ui->chrome_theme);
    if (ui->screen == PSP_UI_SCREEN_HOME) {
        draw_home(ui, context->pixels, context->width, context->height,
                  context->stride, surface_accent);
    } else {
        draw_collections(ui, context->pixels, context->width,
                         context->height, context->stride, surface_accent);
    }
    draw_cursor(ui, context->pixels, context->width, context->height,
                context->stride, surface_accent.accent);
    draw_toast(ui, context->pixels, context->width, context->height,
               context->stride, PSP_THEME_PANEL, surface_accent.accent,
               PSP_THEME_TEXT);
}

/*
 * The panels that mirror for a right-to-left interface language: lists moved
 * through with Up and Down, and the questions asked in the same panel family.
 * The bars, HOME and Collections (pointer targets and a grid moved through
 * with Left and Right), the keyboard, find, a page's own dialog (which sets
 * itself by its text) and the player's tabs (L and R) keep their geometry.
 */
static bool ui_screen_mirrors(PspUiScreen screen)
{
    switch (screen) {
        case PSP_UI_SCREEN_MENU:
        case PSP_UI_SCREEN_TABS:
        case PSP_UI_SCREEN_OPTIONS:
        case PSP_UI_SCREEN_OPTION_ITEMS:
        case PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS:
        case PSP_UI_SCREEN_THEME_OPTIONS:
        case PSP_UI_SCREEN_GLYPH_OPTIONS:
        case PSP_UI_SCREEN_VIDEO_LANGUAGE_OPTIONS:
        case PSP_UI_SCREEN_DATA_OPTIONS:
        case PSP_UI_SCREEN_STORAGE_SITE:
        case PSP_UI_SCREEN_STORAGE_OFFER:
        case PSP_UI_SCREEN_GLYPH_OFFER:
        case PSP_UI_SCREEN_HEAVY_OFFER:
        case PSP_UI_SCREEN_YOUTUBE_LOGIN:
        case PSP_UI_SCREEN_UPDATE:
        case PSP_UI_SCREEN_UPDATE_VERSIONS:
        case PSP_UI_SCREEN_PAGE_TOOLS:
        case PSP_UI_SCREEN_SHARE:
        case PSP_UI_SCREEN_SITE_CONTROLS:
        case PSP_UI_SCREEN_PAGE_INFORMATION:
        case PSP_UI_SCREEN_ZIP_INSTALL:
        case PSP_UI_SCREEN_MICROPHONE_PROMPT:
        case PSP_UI_SCREEN_FILE_DOWNLOAD:
        case PSP_UI_SCREEN_FAILURE_RECOVERY:
        case PSP_UI_SCREEN_HELP:
        case PSP_UI_SCREEN_HELP_DETAIL:
            return true;
        default:
            return false;
    }
}

static TILEFINCH_OUT_OF_LINE void draw_context_menu(
    const PspUiCompositeContext *context)
{
    const PspContextMenu *menu = context->ui->context_menu;
    if (!menu) return;
    if (ui_chrome_right_to_left()) ui_mirror_axis = context->width;
    draw_routed_list(context->ui, context->pixels, context->width,
                     context->height, context->stride, menu->title, menu->address,
                     menu->labels, NULL, menu->count, menu->selected,
                     context->palette.accent, context->palette.text,
                     context->palette.muted);
    ui_mirror_axis = 0;
}

/* This is the resident browser-composition core. Mode-specific painters are
   deliberately out of line; their order here remains the visible z-order. */
static TILEFINCH_OUT_OF_LINE void psp_ui_composite_browser(
    const PspUiCompositeContext *context)
{
    const PspUiState *ui = context->ui;
    uint16_t *pixels = context->pixels;
    int width = context->width;
    int height = context->height;
    int stride = context->stride;
    uint16_t panel = context->palette.panel;
    uint16_t accent = context->palette.accent;
    uint16_t text = context->palette.text;
    uint16_t muted = context->palette.muted;
#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
    uint64_t timing_started_us = (uint64_t) sceKernelGetSystemTimeWide();
    uint64_t timing_focus_us = timing_started_us;
    uint64_t timing_chrome_us = timing_started_us;
    uint64_t timing_cursor_us = timing_started_us;
    uint64_t timing_screen_us = timing_started_us;
    uint64_t timing_toast_us = timing_started_us;
#endif

    if (ui->screen == PSP_UI_SCREEN_SHARE_QR) {
        draw_share_qr(ui->share_qr, pixels, width, height, stride, accent, false);
        return;
    }
    if (ui->screen == PSP_UI_SCREEN_CONTEXT) {
        draw_context_menu(context);
        return;
    }
    if (ui->screen == PSP_UI_SCREEN_SELECT_TEXT) {
        draw_text_picker(ui->selection, pixels, width, height, stride, accent);
        return;
    }
    if (ui->screen == PSP_UI_SCREEN_IMAGE) {
        /* Mirror only native list geometry, not the picture, overview
           rectangle or machine-scannable QR. */
        if (ui->image_panel && ui->image_panel->menu
            && !ui->image_panel->qr && ui_chrome_right_to_left())
            ui_mirror_axis = width;
        draw_image_panel(ui, pixels, width, height, stride, accent, text, muted);
        ui_mirror_axis = 0;
        return;
    }
    if (ui->screen == PSP_UI_SCREEN_DIAGNOSTIC_QR) {
        draw_diagnostic_qr(ui, pixels, width, height, stride, accent);
        return;
    }

    if (ui->screen != PSP_UI_SCREEN_FIND)
        draw_focus(ui, pixels, width, height, stride, accent);
    draw_scrollbar(ui, pixels, width, height, stride, accent);
#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
    timing_focus_us = (uint64_t) sceKernelGetSystemTimeWide();
#endif
    if (ui->chrome_visible) {
        draw_cached_top_bar(ui, pixels, width, height, stride, panel, accent,
                            text, muted);
        if (ui->screen == PSP_UI_SCREEN_PAGE)
            draw_cached_bottom_bar(
                ui, pixels, width, height, stride, panel, accent, text);
    } else if (ui_focus_hint_shown(ui)) {
        /* The same retained rows the full bars use: no new raster work. */
        draw_cached_bottom_bar(
            ui, pixels, width, height, stride, panel, accent, text);
    }
#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
    timing_chrome_us = (uint64_t) sceKernelGetSystemTimeWide();
#endif
    if (ui->screen != PSP_UI_SCREEN_FIND)
        draw_cursor(ui, pixels, width, height, stride, accent);
#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
    timing_cursor_us = (uint64_t) sceKernelGetSystemTimeWide();
#endif
    /* The panels are centred, so the surface's own middle is their axis. */
    if (ui_screen_mirrors(ui->screen) && ui_chrome_right_to_left())
        ui_mirror_axis = width;
    if (ui->screen == PSP_UI_SCREEN_MENU) {
        draw_menu(ui, pixels, width, height, stride, panel, accent, text,
                  muted);
    }
    if (ui->screen == PSP_UI_SCREEN_UPDATE) {
        draw_update(
            ui, pixels, width, height, stride, panel, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_UPDATE_VERSIONS) {
        draw_update_versions(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS) {
        draw_experimental_options(
            ui, pixels, width, height, stride, panel, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_THEME_OPTIONS) {
        draw_theme_options(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_GLYPH_OPTIONS) {
        draw_glyph_options(
            ui, pixels, width, height, stride, panel, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_VIDEO_LANGUAGE_OPTIONS) {
        draw_video_language_options(
            ui, pixels, width, height, stride, panel, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_DATA_OPTIONS) {
        draw_site_data(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_STORAGE_SITE) {
        draw_storage_site(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_STORAGE_OFFER) {
        draw_storage_offer(ui, pixels, width, height, stride, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_GLYPH_OFFER) {
        draw_glyph_confirm(ui, pixels, width, height, stride, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_HEAVY_OFFER) {
        draw_heavy_offer(ui, pixels, width, height, stride, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_YOUTUBE_LOGIN) {
        draw_youtube_login_offer(ui, pixels, width, height, stride, accent,
                                 text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_OPTIONS) {
        draw_options(ui, pixels, width, height, stride, panel, accent, text,
                     muted);
    } else if (ui->screen == PSP_UI_SCREEN_OPTION_ITEMS) {
        draw_option_items(ui, pixels, width, height, stride, panel, accent,
                          text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_PAGE_TOOLS) {
        draw_page_tools(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_SHARE) {
        draw_share_menu(ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_SITE_CONTROLS) {
        draw_site_controls(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_PAGE_INFORMATION) {
        draw_page_information(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_ZIP_INSTALL) {
        draw_zip_install(ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_PAGE_DIALOG) {
        draw_page_dialog(ui, pixels, width, height, stride, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_MICROPHONE_PROMPT) {
        draw_microphone_prompt(ui, pixels, width, height, stride, accent,
                               text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_FILE_DOWNLOAD) {
        draw_file_download(ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_OFFLINE_APP_PREVIEW) {
        draw_offline_app_preview(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_FAILURE_RECOVERY) {
        draw_failure_recovery(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_HELP) {
        draw_help(ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_HELP_DETAIL) {
        draw_help_detail(
            ui, pixels, width, height, stride, accent, text, muted);
    }
    if (ui->screen == PSP_UI_SCREEN_TABS) {
        draw_tabs(ui, pixels, width, height, stride, panel, accent, text,
                  muted);
    } else if (ui->screen == PSP_UI_SCREEN_TEXT_ENTRY) {
        draw_text_entry(
            ui, pixels, width, height, stride,
            panel, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_FIND) {
        draw_find(ui, pixels, width, height, stride,
                  panel, accent, text, muted);
    }
    ui_mirror_axis = 0;
#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
    timing_screen_us = (uint64_t) sceKernelGetSystemTimeWide();
#endif
    if (ui->screen != PSP_UI_SCREEN_TEXT_ENTRY)
        draw_toast(ui, pixels, width, height, stride, panel, accent, text);
#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
    timing_toast_us = (uint64_t) sceKernelGetSystemTimeWide();
#endif
    if (ui->screen == PSP_UI_SCREEN_PAGE)
        draw_loading(ui, pixels, width, height, stride, accent);
#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
    uint64_t timing_finished_us = (uint64_t) sceKernelGetSystemTimeWide();
    uint32_t sequence = psp_ui_validation_timing.sequence + 1u;
    if (sequence == 0) sequence = 1u;
    psp_ui_validation_timing = (PspUiCompositeTiming) {
        .focus_scroll_us = timing_focus_us - timing_started_us,
        .chrome_us = timing_chrome_us - timing_focus_us,
        .cursor_us = timing_cursor_us - timing_chrome_us,
        .screen_us = timing_screen_us - timing_cursor_us,
        .toast_us = timing_toast_us - timing_screen_us,
        .loading_us = timing_finished_us - timing_toast_us,
        .sequence = sequence
    };
#endif
}

#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
bool psp_ui_validation_last_timing(PspUiCompositeTiming *timing)
{
    if (timing == NULL || psp_ui_validation_timing.sequence == 0)
        return false;
    *timing = psp_ui_validation_timing;
    return true;
}
#endif

void psp_ui_composite(const PspUiState *ui, uint16_t *pixels,
                      int width, int height, int stride)
{
    if (ui == NULL || pixels == NULL || width <= 0 || height <= 0
        || stride < width) return;
    /* Settle a pack change before the cached bars compare their keys. */
    (void) chrome_unicode_cache_current();
    PspUiCompositeContext context = {
        .ui = ui,
        .pixels = pixels,
        .width = width,
        .height = height,
        .stride = stride,
        .palette = ui_chrome_palette((BrowserChromeTheme) ui->chrome_theme)
    };
    /* A native surface owns the panel, so page chrome must never run below
       it. The dispatcher is intentionally small; the two child symbols are
       what the PSP hot-path ratchets measure. */
    if (psp_ui_screen_is_native_surface(ui->screen))
        psp_ui_composite_native(&context);
    else
        psp_ui_composite_browser(&context);
    /* Last, over every screen the page or a menu shows. */
    if (tilefinch_media_capture_indicator())
        psp_ui_draw_microphone_indicator(
            pixels, width, height, stride,
            ui->chrome_visible
                && !psp_ui_screen_is_native_surface(ui->screen));
}

/*
 * The mark, drawn from primitives at any size so the entrance can glide it
 * from the centre into the status line. It is deliberately not an asset:
 * the first visible frame must never depend on a file the Memory Stick has
 * not handed over yet.
 *
 * Every offset below is in the mark's own 48-unit box, scaled on the way
 * out. The layout is the splash's finch, unchanged.
 */
static void draw_boot_mark(uint16_t *pixels, int width, int height,
                           int stride, int x, int y, int size,
                           uint16_t accent)
{
#define MARK(value) ((value) * size / TILEFINCH_BOOT_MARK_UNITS)
    if (size < 8) return;
    uint16_t body = PSP_THEME_ON_ACCENT;
    uint16_t eye = PSP_THEME_TEXT;
#define UI_DRAW_MARK_ROUND(rx, ry, rw, rh, radius, color)          \
    fill_round_rect(                                                \
        pixels, width, height, stride,                              \
        (UiRect) {x + MARK(rx), y + MARK(ry), MARK(rw), MARK(rh)}, \
        MARK(radius), color, 4);
    TILEFINCH_BOOT_MARK_ROUND_RECTS(UI_DRAW_MARK_ROUND)
#undef UI_DRAW_MARK_ROUND
#define UI_DRAW_MARK_TRIANGLE(ax, ay, bx, by, cx, cy, color) \
    fill_triangle(                                           \
        pixels, width, height, stride,                       \
        x + MARK(ax), y + MARK(ay), x + MARK(bx), y + MARK(by), \
        x + MARK(cx), y + MARK(cy), color);
    TILEFINCH_BOOT_MARK_TRIANGLES(UI_DRAW_MARK_TRIANGLE)
#undef UI_DRAW_MARK_TRIANGLE
    if (size >= 24) {
#define UI_DRAW_MARK_RECT(rx, ry, rw, rh, color)                    \
        fill_rect(                                                   \
            pixels, width, height, stride,                          \
            (UiRect) {x + MARK(rx), y + MARK(ry), MARK(rw), MARK(rh)}, \
            color, 4);
        TILEFINCH_BOOT_MARK_RECTS(UI_DRAW_MARK_RECT)
#undef UI_DRAW_MARK_RECT
    }
#undef MARK
}

/* Where the mark rests on frame one, and where it lands: the status line's
   own text rail, which HOME's heading then takes over. */
#define UI_ENTRANCE_MARK_SIZE TILEFINCH_BOOT_MARK_UNITS
#define UI_ENTRANCE_MARK_TOP TILEFINCH_BOOT_MARK_TOP
#define UI_ENTRANCE_MARK_LANDED_SIZE 12
#define UI_ENTRANCE_MARK_LANDED_X PSP_THEME_SPACE_L
#define UI_ENTRANCE_MARK_LANDED_Y 3

void psp_ui_boot_entrance_composite(
    const PspUiBootEntranceView *view, const PspUiState *home,
    uint16_t *pixels, int width, int height, int stride)
{
    if (view == NULL || pixels == NULL || width <= 0 || height <= 0
        || stride < width) return;
    UiSurfaceAccent accent = ui_surface_accent(
        home == NULL ? BROWSER_CHROME_THEME_FINCH
                     : (BrowserChromeTheme) home->chrome_theme);
    unsigned frame = view->frame;
    if (frame > PSP_UI_BOOT_ENTRANCE_FRAMES)
        frame = PSP_UI_BOOT_ENTRANCE_FRAMES;
    /*
     * The slow branch holds everything: a boot that has gone somewhere
     * unusual should not also be animating. The mark stays where frame one
     * put it and one muted line says where boot is.
     */
    bool held = view->branch_status != NULL
        && view->branch_status[0] != '\0';
    if (held) frame = 0u;

    fill_rect(pixels, width, height, stride,
              (UiRect) {0, 0, width, height}, PSP_THEME_GROUND, 4);

    if (frame >= PSP_UI_BOOT_ENTRANCE_GLIDE_FRAME && home != NULL) {
        unsigned step = frame - PSP_UI_BOOT_ENTRANCE_GLIDE_FRAME;
        unsigned eased = ui_entrance_ease[step];
        int rise = 40 * (int) (64u - eased) / 64;
        UiHomeEntrance entrance = {
            .tile_rise = rise,
            /* The furniture is the last thing to arrive, and it arrives
               through the text ramp rather than through an alpha blend. */
            .furniture = eased >= 62u ? 2u : (eased >= 47u ? 1u : 0u),
            .entering = eased < 64u
        };
        draw_home_entering(
            home, pixels, width, height, stride, accent, entrance);
        /* The mark hands the status line over to HOME's own heading, so it
           stops being drawn once it has arrived. */
        if (eased < 64u) {
            int mark_x = (width - UI_ENTRANCE_MARK_SIZE) / 2;
            /*
             * The mark climbs to the status line's row at twice the rate it
             * crosses to it, so it leaves the grid the tiles are rising
             * into almost at once and spends the rest of the glide on the
             * rail it is going to land on. A straight line between the two
             * points flew through the tiles for the whole transit.
             */
            unsigned lift = eased * 3u / 2u;
            if (lift > 64u) lift = 64u;
            int size = UI_ENTRANCE_MARK_SIZE
                - (UI_ENTRANCE_MARK_SIZE - UI_ENTRANCE_MARK_LANDED_SIZE)
                      * (int) lift / 64;
            draw_boot_mark(
                pixels, width, height, stride,
                mark_x
                    + (UI_ENTRANCE_MARK_LANDED_X - mark_x)
                          * (int) eased / 64,
                UI_ENTRANCE_MARK_TOP
                    + (UI_ENTRANCE_MARK_LANDED_Y - UI_ENTRANCE_MARK_TOP)
                          * (int) lift / 64,
                size, accent.accent);
        }
        return;
    }

    /* Before the glide: the mark alone, centred. */
    draw_boot_mark(
        pixels, width, height, stride,
        (width - UI_ENTRANCE_MARK_SIZE) / 2, UI_ENTRANCE_MARK_TOP,
        UI_ENTRANCE_MARK_SIZE, accent.accent);
    if (held) {
        int text_width = chrome_text_width_bytes(
            view->branch_status, strlen(view->branch_status), 1, false);
        draw_text(
            pixels, width, height, stride, (width - text_width) / 2,
            UI_ENTRANCE_MARK_TOP + UI_ENTRANCE_MARK_SIZE + PSP_THEME_SPACE_XL,
            view->branch_status, 44, PSP_THEME_TEXT_MUTED, 1);
    }
    /* Safe-start input belongs to the launcher before this process exists.
       Advertising it on the browser's later splash makes a correctly timed
       press look broken, so this surface intentionally carries no controls. */
}

static void startup_fill(
    uint16_t *pixels, int width, int height, int stride, uint16_t color)
{
    fill_rect(
        pixels, width, height, stride, (UiRect) {0, 0, width, height},
        color, 4);
}

static void draw_startup_splash(
    const char *status, int progress_per_mille, uint16_t *pixels,
    int width, int height, int stride)
{
    /* Startup draws the default palette (psp_ui_startup_composite); its
       neutrals are that palette's tokens, as the launcher's are, not the
       retired navy ones. */
    uint16_t background = PSP_THEME_GROUND;
    uint16_t panel = PSP_THEME_LINE;
    uint16_t accent = PSP_THEME_ACCENT;
    uint16_t text = PSP_THEME_TEXT;
    uint16_t muted = PSP_THEME_TEXT_MUTED;
    startup_fill(pixels, width, height, stride, background);

    int mark_x = width / 2 - TILEFINCH_BOOT_MARK_UNITS / 2;
    /* Use the same canonical mark as the launcher and ordinary entrance.
       This diagnostic/failure path must not revive the older navy variant. */
    draw_boot_mark(
        pixels, width, height, stride, mark_x, 54,
        TILEFINCH_BOOT_MARK_UNITS, accent);

    int title_width = 9 * 12 - 2;
    draw_text(
        pixels, width, height, stride, (width - title_width) / 2, 119,
        "TILEFINCH", 9, text, 2);

    /* This view normally lasts only a fraction of boot. Keep one quiet,
       truthful progress cue so a slow Memory Stick never looks like a hang. */
    UiRect track = {width / 2 - 90, 158, 180, 3};
    fill_round_rect(
        pixels, width, height, stride, track, 1, panel, 4);
    int progress = progress_per_mille;
    if (progress < 0) progress = 80;
    if (progress > 1000) progress = 1000;
    int filled = track.width * progress / 1000;
    if (filled < 20) filled = 20;
    fill_round_rect(
        pixels, width, height, stride,
        (UiRect) {track.x, track.y, filled, track.height}, 1, accent, 4);

    /* Translated only once the profile's catalog is bound (a failure after
       startup); before that the catalog answers in English. */
    const char *message = tilefinch_ui_text(
        status == NULL || status[0] == '\0' ? "STARTING BROWSER" : status);
    int message_width = chrome_text_width_bytes(message, strlen(message), 1,
                                                false);
    if (message_width > width - 32) message_width = width - 32;
    draw_fitted_ui_text(
        pixels, width, height, stride, (width - message_width) / 2, 174,
        message, width - 16, text, 1, false);
    const char *hold = tilefinch_ui_text("HOLD L WHILE STARTING");
    int hold_width = chrome_text_width_bytes(hold, strlen(hold), 1, false);
    if (hold_width > width - 32) hold_width = width - 32;
    draw_fitted_ui_text(
        pixels, width, height, stride, (width - hold_width) / 2, height - 18,
        hold, width - 16, muted, 1, false);
}

static void draw_startup_homepage(
    const char *status, int progress_per_mille, uint16_t *pixels,
    int width, int height, int stride)
{
    uint16_t page = rgb565(247, 247, 248);
    uint16_t card = rgb565(255, 255, 255);
    uint16_t border = rgb565(215, 219, 223);
    uint16_t heading = rgb565(16, 20, 24);
    uint16_t muted = rgb565(92, 102, 112);
    uint16_t accent = PSP_THEME_ACCENT;
    startup_fill(pixels, width, height, stride, page);

    /* Match the profile-backed homepage without reading page or font assets. */
    draw_text(
        pixels, width, height, stride, 16, 53, "TILEFINCH", 9,
        heading, 2);
    UiRect search = {16, 75, width - 32, 34};
    fill_round_rect(
        pixels, width, height, stride, search, 9, card, 4);
    outline_rect(
        pixels, width, height, stride, search, accent, 2);
    draw_text(
        pixels, width, height, stride, search.x + 13, search.y + 12,
        "SEARCH OR ENTER AN ADDRESS", 30, muted, 1);

    const UiRect cards[2] = {
        {16, 119, (width - 41) / 2, 64},
        {25 + (width - 41) / 2, 119, (width - 41) / 2, 64}
    };
    const char *names[2] = {"YOUTUBE", "WIKIPEDIA"};
    const char *descriptions[2] = {
        "BROWSE AND PLAY VIDEO",
        "ARTICLES AND SEARCH"
    };
    for (size_t at = 0; at < 2; at++) {
        fill_round_rect(
            pixels, width, height, stride, cards[at], 8, card, 4);
        outline_rect(
            pixels, width, height, stride, cards[at], border, 1);
        draw_text(
            pixels, width, height, stride,
            cards[at].x + 14, cards[at].y + 11, names[at],
            strlen(names[at]),
            heading, 2);
        draw_text(
            pixels, width, height, stride,
            cards[at].x + 14, cards[at].y + 39,
            descriptions[at], strlen(descriptions[at]), muted, 1);
    }

    const char *message =
        status == NULL || status[0] == '\0' ? "PREPARING HOME" : status;
    size_t message_length = strlen(message);
    if (message_length > 46u) message_length = 46u;
    draw_text(
        pixels, width, height, stride, 16, 232, message, message_length,
        muted, 1);

    PspUiState shell;
    psp_ui_init(&shell);
    shell.loading_phase =
        progress_per_mille < 0 ? 0u : (unsigned) progress_per_mille;
    psp_ui_set_page(&shell, "TILEFINCH", "tilefinch://home", false);
    psp_ui_set_loading(&shell, true, progress_per_mille);
    shell.toast_frames = 0;
    psp_ui_composite(
        &shell, pixels, width, height, stride);

    /* Mirror the first real target's focus marker so the final homepage
       handoff is spatially stable as well as stylistically stable. */
    outline_rect(
        pixels, width, height, stride,
        (UiRect) {12, 71, width - 24, 42}, accent, 2);
}

void psp_ui_startup_composite(
    PspUiStartupView view, const char *status, int progress_per_mille,
    uint16_t *pixels, int width, int height, int stride)
{
    /* Startup is deliberately file-independent. A custom palette is selected
       only after the profile has explicitly requested and loaded it. A
       startup surface drawn after that (a failure, a validation step) puts
       the selected palette back, so painters that read the active palette
       directly, such as the video overlay, do not fall back to the
       default. */
    if (pixels == NULL || width <= 0 || height <= 0 || stride < width)
        return;
    const PspUiThemePalette *selected = psp_ui_theme_active_palette;
    psp_ui_theme_select(BROWSER_CHROME_THEME_FINCH);
    if (view == PSP_UI_STARTUP_HOMEPAGE) {
        draw_startup_homepage(
            status, progress_per_mille, pixels, width, height, stride);
    } else {
        draw_startup_splash(
            status, progress_per_mille, pixels, width, height, stride);
    }
    psp_ui_theme_active_palette = selected;
}

size_t psp_ui_state_bytes(void)
{
    return sizeof(PspUiState);
}

static void media_format_time(uint64_t microseconds,
                              char *text, size_t capacity)
{
    if (microseconds <= UINT32_MAX) {
        uint32_t total_seconds = (uint32_t) microseconds / UINT32_C(1000000);
        uint32_t minutes = total_seconds / 60u;
        uint32_t seconds = total_seconds % 60u;
        if (minutes > 999u) minutes = 999u;
        snprintf(text, capacity, "%lu:%02lu",
                 (unsigned long) minutes, (unsigned long) seconds);
    } else {
        uint64_t total_seconds = microseconds / UINT64_C(1000000);
        uint64_t minutes = total_seconds / 60u;
        uint64_t seconds = total_seconds % 60u;
        if (minutes > 999u) minutes = 999u;
        snprintf(text, capacity, "%llu:%02llu",
                 (unsigned long long) minutes,
                 (unsigned long long) seconds);
    }
}

#define UI_MEDIA_TIMELINE_PIXELS 432u
#define UI_MEDIA_BUFFER_VISUAL_INTERVAL_MS 500u

static uint16_t media_timeline_pixel(uint64_t time_us, uint64_t duration_us)
{
    if (duration_us == 0u || time_us == 0u) return 0u;
    uint64_t bounded = time_us < duration_us ? time_us : duration_us;
    return (uint16_t) psp_ui_ratio_extent_u64(
        bounded, duration_us, UI_MEDIA_TIMELINE_PIXELS);
}

static void media_timeline_visual_set(
    PspUiMediaState *media, uint64_t time_us, bool force)
{
    if (media == NULL) return;
    uint16_t next = media_timeline_pixel(time_us, media->duration_us);
    uint16_t previous = media->timeline_visual_pixel;
    unsigned distance = next >= previous
        ? (unsigned) (next - previous) : (unsigned) (previous - next);
    /* A one-pixel dead band prevents the AA knob fringe from alternating
       between adjacent columns as timestamp rounding jitters at a boundary.
       Larger moves, endpoints and explicit lifecycle resets remain prompt. */
    if (force || distance > 1u || next == 0u
        || next == UI_MEDIA_TIMELINE_PIXELS) {
        media->timeline_visual_pixel = next;
    }
}

static void media_buffer_visual_refresh(PspUiMediaState *media)
{
    if (media == NULL) return;
    media->buffered_visual_pixel = media_timeline_pixel(
        media->buffered_until_us, media->duration_us);
}

void psp_ui_media_init(PspUiMediaState *media)
{
    if (media == NULL) return;
    memset(media, 0, sizeof(*media));
    media->controls_visible = true;
    media->controls_remaining_ms = UI_MEDIA_CONTROLS_MS;
}

void psp_ui_media_bind_presentation(
    PspUiMediaState *media, PspUiMediaPresentation *presentation)
{
    if (media == NULL) return;
    media->presentation = presentation;
    if (presentation == NULL) return;
    memset(presentation, 0, sizeof(*presentation));
    presentation->selected_audio_track = -1;
    presentation->selected_subtitle_track = -1;
}

bool psp_ui_media_fence_acquire(const PspUiMediaState *media)
{
    const PspUiMediaPresentation *p =
        media == NULL ? NULL : media->presentation;
    return p != NULL && p->fence.acquire != NULL && p->fence.acquire();
}

void psp_ui_media_fence_release(const PspUiMediaState *media, bool held)
{
    if (held) media->presentation->fence.release(true);
}

void psp_ui_media_set_title_font(PspUiMediaState *media,
                                 const FontFace *font)
{
    if (media == NULL || media->presentation == NULL) return;
    /* Glyphs retained from the previous title face must not outlive it,
       nor be matched by a new face allocated at the same address. */
    if (media->presentation->title_font != font)
        preferred_face_glyphs_clear();
    media->presentation->title_font = font;
}

void psp_ui_media_set_tracks(
    PspUiMediaState *media,
    const PspUiMediaTrack *audio_tracks, size_t audio_count,
    int selected_audio,
    const PspUiMediaTrack *subtitle_tracks, size_t subtitle_count,
    int selected_subtitle)
{
    if (media == NULL || media->presentation == NULL) return;
    PspUiMediaPresentation *presentation = media->presentation;
    if (audio_count > PSP_UI_MEDIA_TRACK_LIMIT)
        audio_count = PSP_UI_MEDIA_TRACK_LIMIT;
    if (subtitle_count > PSP_UI_MEDIA_TRACK_LIMIT)
        subtitle_count = PSP_UI_MEDIA_TRACK_LIMIT;
    bool held = psp_ui_media_fence_acquire(media);
    memset(presentation->audio_tracks, 0,
           sizeof(presentation->audio_tracks));
    memset(presentation->subtitle_tracks, 0,
           sizeof(presentation->subtitle_tracks));
    if (audio_tracks != NULL && audio_count != 0)
        memcpy(presentation->audio_tracks, audio_tracks,
               audio_count * sizeof(*audio_tracks));
    if (subtitle_tracks != NULL && subtitle_count != 0)
        memcpy(presentation->subtitle_tracks, subtitle_tracks,
               subtitle_count * sizeof(*subtitle_tracks));
    presentation->audio_track_count = (uint8_t) audio_count;
    presentation->subtitle_track_count = (uint8_t) subtitle_count;
    presentation->selected_audio_track = selected_audio >= 0
            && (size_t) selected_audio < audio_count
        ? (int8_t) selected_audio : -1;
    presentation->selected_subtitle_track = selected_subtitle >= 0
            && (size_t) selected_subtitle < subtitle_count
        ? (int8_t) selected_subtitle : -1;
    psp_ui_media_fence_release(media, held);
}

void psp_ui_media_set_chapters(PspUiMediaState *media,
                               const MediaChapter *chapters, size_t count)
{
    if (media == NULL || media->presentation == NULL) return;
    PspUiMediaPresentation *p = media->presentation;
    bool held = psp_ui_media_fence_acquire(media);
    p->chapter_count = 0;
    if (count > MEDIA_CHAPTER_LIMIT) count = MEDIA_CHAPTER_LIMIT;
    for (size_t at = 0; chapters != NULL && at < count; at++) {
        if (chapters[at].title[0] == '\0'
            || memchr(chapters[at].title, '\0', sizeof(chapters[at].title)) == NULL
            || chapters[at].seconds > 604800u
            || (p->chapter_count != 0 && chapters[at].seconds
                <= p->chapters[p->chapter_count - 1u].seconds)) continue;
        p->chapters[p->chapter_count++] = chapters[at];
    }
    p->track_menu_open = false;
    psp_ui_media_fence_release(media, held);
}

void psp_ui_media_set_subtitle(PspUiMediaState *media, const char *text)
{
    if (media == NULL || media->presentation == NULL) return;
    bool held = psp_ui_media_fence_acquire(media);
    copy_string(media->presentation->subtitle_text,
                sizeof(media->presentation->subtitle_text),
                text == NULL ? "" : text);
    media->presentation->subtitle_right_to_left = false;
    psp_ui_media_fence_release(media, held);
}

void psp_ui_media_set_subtitle_style(
    PspUiMediaState *media, BrowserSubtitleSize size,
    BrowserSubtitleBackground background)
{
    if (media == NULL || media->presentation == NULL) return;
    media->presentation->subtitle_size = (uint8_t) (
        size >= BROWSER_SUBTITLE_SIZE_STANDARD
            && size < BROWSER_SUBTITLE_SIZE_COUNT
            ? size : BROWSER_SUBTITLE_SIZE_STANDARD);
    media->presentation->subtitle_background = (uint8_t) (
        background >= BROWSER_SUBTITLE_BACKGROUND_BOX
            && background < BROWSER_SUBTITLE_BACKGROUND_COUNT
            ? background : BROWSER_SUBTITLE_BACKGROUND_BOX);
}

void psp_ui_media_set(PspUiMediaState *media, bool visible, bool playing,
                      bool ended, uint64_t current_time_us,
                      uint64_t duration_us, const char *title)
{
    if (media == NULL) return;
    bool became_visible = visible && !media->visible;
    bool duration_changed = duration_us != media->duration_us;
    if (media->resolving && media->presentation != NULL)
        media->presentation->lower_quality_retry = false;
    media->visible = visible;
    media->resolving = false;
    media->seek_in_progress = false;
    media->failed = false;
    media->audio_only_recovery_available = false;
    media->lower_quality_recovery_available = false;
    media->status[0] = '\0';
    media->playing = playing;
    media->ended = ended;
    media->buffering = false;
    media->live = false;
    media->controls_enabled = visible;
    media->play_pause_enabled = visible;
    media->seek_enabled = visible && duration_us != 0;
    media->resolving_progress_per_mille = 0;
    media->current_time_us = current_time_us;
    media->duration_us = duration_us;
    if (duration_changed) {
        media->buffered_visual_pixel = 0u;
        media->buffered_visual_elapsed_ms = 0u;
    }
    if (!media->seek_preview_active)
        media_timeline_visual_set(
            media, current_time_us, became_visible || duration_changed);
    copy_string(media->title, sizeof(media->title),
                title == NULL || title[0] == '\0'
                    ? tilefinch_ui_text("VIDEO") : title);
    if (became_visible || !playing || ended) {
        media->controls_visible = true;
        media->controls_remaining_ms = UI_MEDIA_CONTROLS_MS;
    }
}

/* The status an open shows: the generic word becomes the 240p retry while
   one is in progress. */
static const char *media_resolving_status(const PspUiMediaState *media,
                                          const char *status)
{
    if (media->presentation != NULL && media->presentation->lower_quality_retry
        && strcmp(status, "Loading...") == 0)
        return "Retrying at 240p";
    return status;
}

/* The loading panel's words for audio-only media, which has no video to
   open or restart. Applied when drawn, so a status set before the player
   knew it was audio-only still reads right. */
static const char *media_status_text(const PspUiMediaState *media,
                                     const char *status)
{
    if (!media->audio_only || media->seek_in_progress) return status;
    if (strcmp(status, "Loading...") == 0
        || strcmp(status, "STARTING VIDEO") == 0) return "Opening audio";
    if (strcmp(status, "RESTARTING VIDEO") == 0) return "RESTARTING AUDIO";
    return status;
}

void psp_ui_media_note_lower_quality_retry(PspUiMediaState *media)
{
    if (media == NULL || media->presentation == NULL) return;
    media->presentation->lower_quality_retry = true;
    if (media->resolving)
        copy_string(media->status, sizeof(media->status),
                    media_resolving_status(media, media->status));
}

static void media_set_resolving(PspUiMediaState *media, const char *title,
                                bool keep_menu)
{
    if (media == NULL) return;
    if (media->presentation != NULL) {
        if (!keep_menu) media->presentation->track_menu_open = false;
        /* A fresh open starts the slow-load clock; the open's own later
           phases and a 240p retry inside it keep counting. */
        if (!media->resolving) {
            media->presentation->resolving_elapsed_ms = 0;
            media->presentation->parked_action = PSP_UI_MEDIA_ACTION_NONE;
        }
    }
    media->visible = true;
    media->controls_visible = true;
    media->resolving = true;
    media->seek_in_progress = false;
    media->failed = false;
    media->audio_only_recovery_available = false;
    media->lower_quality_recovery_available = false;
    media->playing = false;
    media->ended = false;
    media->buffering = false;
    media->live = false;
    media->seek_preview_active = false;
    media->controls_enabled = false;
    media->play_pause_enabled = false;
    media->seek_enabled = false;
    media->analog_seek_direction = 0;
    media->buffered_until_us = 0;
    media->timeline_visual_pixel = 0u;
    media->buffered_visual_pixel = 0u;
    media->buffered_visual_elapsed_ms = 0u;
    media->current_time_us = 0;
    media->duration_us = 0;
    media->controls_remaining_ms = UI_MEDIA_CONTROLS_MS;
    copy_string(media->title, sizeof(media->title),
                title == NULL || title[0] == '\0'
                    ? tilefinch_ui_text("VIDEO") : title);
    copy_string(media->status, sizeof(media->status),
                media_resolving_status(media, "Loading..."));
    media->resolving_progress_per_mille = 0;
}

void psp_ui_media_set_resolving(PspUiMediaState *media, const char *title)
{
    media_set_resolving(media, title, false);
}

void psp_ui_media_continue_resolving(PspUiMediaState *media,
                                     const char *title)
{
    media_set_resolving(media, title, true);
}

void psp_ui_media_set_audio(PspUiMediaState *media, bool audio_only,
                            const char *detail, const char *source,
                            bool unencrypted, bool reconnecting)
{
    if (media == NULL) return;
    media->audio_only = audio_only;
    media->reconnecting = audio_only && reconnecting;
    if (audio_only) {
        /* Nothing to uncover: a listening view keeps its controls. */
        media->controls_visible = true;
        media->controls_remaining_ms = UI_MEDIA_CONTROLS_MS;
    }
    PspUiMediaPresentation *p = media->presentation;
    if (p == NULL) return;
    /* Called every frame: store (under the fence) only what changed. */
    char shown_detail[sizeof(p->audio_detail)];
    char shown_source[sizeof(p->audio_source)];
    copy_string(shown_detail, sizeof(shown_detail),
                audio_only && detail != NULL ? detail : "");
    copy_string(shown_source, sizeof(shown_source),
                audio_only && source != NULL ? source : "");
    bool plain = audio_only && unencrypted;
    if (strcmp(p->audio_detail, shown_detail) == 0
        && strcmp(p->audio_source, shown_source) == 0
        && p->audio_unencrypted == plain) return;
    bool held = psp_ui_media_fence_acquire(media);
    memcpy(p->audio_detail, shown_detail, strlen(shown_detail) + 1u);
    memcpy(p->audio_source, shown_source, strlen(shown_source) + 1u);
    p->audio_unencrypted = plain;
    psp_ui_media_fence_release(media, held);
}

void psp_ui_media_set_resolving_progress(
    PspUiMediaState *media, const char *status,
    unsigned progress_per_mille)
{
    if (media == NULL || !media->resolving) return;
    copy_string(media->status, sizeof(media->status),
                status == NULL || status[0] == '\0'
                    ? "STARTING VIDEO" : media_resolving_status(media, status));
    media->resolving_progress_per_mille =
        progress_per_mille > 1000u ? 1000u : progress_per_mille;
}

/*
 * The failed player surface carries two lines. The headline names the failed
 * stage the way it always has; the muted second line names the underlying
 * cause, which shipping builds otherwise lose entirely because their printf
 * telemetry compiles to nothing. Both share the existing bounded `status`
 * field, separated by a newline, so the media state keeps its size ratchet.
 */
void psp_ui_media_set_error_reason(PspUiMediaState *media,
                                   const char *message, const char *reason)
{
    psp_ui_media_set_error(media, message);
    if (media == NULL || reason == NULL || reason[0] == '\0'
        || strchr(media->status, '\n') != NULL) return;
    size_t used = strlen(media->status);
    if (used + 2u >= sizeof(media->status)) return;
    media->status[used] = '\n';
    copy_string(media->status + used + 1u,
                sizeof(media->status) - used - 1u, reason);
}

/*
 * A backend failure string is the only cause a shipping build can still show,
 * and the interesting part -- the firmware status code -- is at its end. One
 * headline row fits about 32 glyphs, so fold the message onto the panel's
 * second row at a word boundary rather than clipping the code away. Replacing
 * a space keeps the bounded field's length unchanged.
 */
#define UI_MEDIA_ERROR_ROW_CHARACTERS 32u

static void media_error_wrap(char *status, size_t capacity)
{
    if (strchr(status, '\n') != NULL) return;
    size_t length = strlen(status);
    if (length <= UI_MEDIA_ERROR_ROW_CHARACTERS
        || capacity <= UI_MEDIA_ERROR_ROW_CHARACTERS) return;
    size_t limit = length < UI_MEDIA_ERROR_ROW_CHARACTERS + 2u
        ? length : UI_MEDIA_ERROR_ROW_CHARACTERS + 2u;
    for (size_t at = limit; at > 8u; at--) {
        if (status[at - 1u] != ' ') continue;
        status[at - 1u] = '\n';
        return;
    }
}

void psp_ui_media_set_error(PspUiMediaState *media, const char *message)
{
    if (media == NULL) return;
    if (media->presentation != NULL) {
        media->presentation->track_menu_open = false;
        media->presentation->lower_quality_retry = false;
    }
    media->visible = true;
    media->controls_visible = true;
    media->resolving = false;
    media->seek_in_progress = false;
    media->failed = true;
    media->retry_unavailable = false;
    media->insecure_audio_offer = false;
    media->insecure_audio_blocked = false;
    media->audio_only_recovery_available = false;
    media->lower_quality_recovery_available = false;
    media->playing = false;
    media->ended = false;
    media->buffering = false;
    media->live = false;
    media->seek_preview_active = false;
    media->controls_enabled = true;
    media->play_pause_enabled = false;
    media->seek_enabled = false;
    media->analog_seek_direction = 0;
    media->seek_preview_time_us = 0;
    media->buffered_until_us = 0;
    media->timeline_visual_pixel = 0u;
    media->buffered_visual_pixel = 0u;
    media->buffered_visual_elapsed_ms = 0u;
    media->controls_remaining_ms = UI_MEDIA_CONTROLS_MS;
    media->resolving_progress_per_mille = 0;
    copy_string(media->status, sizeof(media->status),
                message == NULL || message[0] == '\0'
                    ? "VIDEO UNAVAILABLE" : message);
    media_error_wrap(media->status, sizeof(media->status));
}

void psp_ui_media_set_buffering(PspUiMediaState *media, bool buffering,
                                uint64_t buffered_until_us)
{
    if (media == NULL) return;
    bool moved_backward = buffered_until_us < media->buffered_until_us;
    media->buffering = buffering;
    media->buffered_until_us = buffered_until_us;
    if (moved_backward
        || (media->buffered_visual_pixel == 0u
            && buffered_until_us != 0u)) {
        media_buffer_visual_refresh(media);
        media->buffered_visual_elapsed_ms = 0u;
    }
    /* A network pause is not a user request to reopen the chrome. Forcing
       controls visible made the opaque title and scrubber bars flash in and
       out around short refills on the physical panel. The compositor can draw
       the bounded centre pill by itself while preserving an already-visible
       controls state. */
}

void psp_ui_media_apply_projection(
    PspUiMediaState *media, const PspMediaUiProjection *projection)
{
    if (media == NULL || projection == NULL) return;
    bool continuing_seek = media->seek_in_progress
        && (projection->mode == PSP_MEDIA_UI_OPENING
            || projection->mode == PSP_MEDIA_UI_PRIMING
            || projection->mode == PSP_MEDIA_UI_SEEKING
            || projection->mode == PSP_MEDIA_UI_RECOVERING);
    bool local_analog_preview = media->analog_seek_direction != 0
        && media->seek_preview_active && projection->seek_enabled;
    media->visible = projection->visible;
    media->playing = projection->playing;
    media->failed = projection->mode == PSP_MEDIA_UI_FAILED;
    media->retry_unavailable = media->failed
        && !projection->retry_available;
    media->resolving = projection->mode == PSP_MEDIA_UI_OPENING
        || projection->mode == PSP_MEDIA_UI_PRIMING
        || projection->mode == PSP_MEDIA_UI_SEEKING
        || projection->mode == PSP_MEDIA_UI_RECOVERING
        || projection->mode == PSP_MEDIA_UI_STOPPING;
    media->seek_in_progress =
        projection->mode == PSP_MEDIA_UI_SEEKING || continuing_seek;
    media->buffering = projection->mode == PSP_MEDIA_UI_BUFFERING;
    if (media->seek_in_progress) {
        copy_string(media->status, sizeof(media->status),
                    projection->mode == PSP_MEDIA_UI_SEEKING
                        ? "Seeking..." : "Buffering after seek");
    }
    /* The controller owns decoder-preview transactions, but the nub's target
       is deliberately UI-local until release coalesces it into one request.
       Preserve that target across unrelated controller projections (notably
       source-starved/stable edges); otherwise the timeline alternates between
       the current and preview positions while the nub remains held. A state
       which disables seeking still clears it immediately. */
    media->seek_preview_active = projection->preview_active
        || local_analog_preview;
    media->ended = projection->ended;
    media->controls_enabled = projection->controls_enabled;
    media->play_pause_enabled = projection->play_pause_enabled;
    media->seek_enabled = projection->seek_enabled;
}

void psp_ui_media_set_seek_preview(PspUiMediaState *media,
                                   uint64_t target_time_us)
{
    if (media == NULL || !media->visible || media->duration_us == 0) return;
    media->seek_preview_active = true;
    media->seek_preview_time_us = target_time_us < media->duration_us
        ? target_time_us : media->duration_us;
    media_timeline_visual_set(media, media->seek_preview_time_us, false);
    psp_ui_media_show_controls(media);
}

void psp_ui_media_commit_seek(PspUiMediaState *media,
                              uint64_t target_time_us)
{
    if (media == NULL || !media->visible) return;
    uint64_t target = media->duration_us != 0u
            && target_time_us > media->duration_us
        ? media->duration_us : target_time_us;
    media->seek_preview_active = false;
    media->seek_preview_time_us = target;
    media->analog_seek_direction = 0;
    media->current_time_us = target;
    media->seek_in_progress = true;
    media->resolving = true;
    media_timeline_visual_set(media, target, true);
    copy_string(media->status, sizeof(media->status), "Seeking...");
    psp_ui_media_show_controls(media);
}

void psp_ui_media_set_continuation(PspUiMediaState *media,
                                   uint64_t position_us,
                                   uint64_t duration_us, bool playing)
{
    if (media == NULL || !media->visible || duration_us == 0u) return;
    media->duration_us = duration_us;
    media->current_time_us =
        position_us < duration_us ? position_us : duration_us;
    media->playing = playing;
    /* The control bar (not just its ground) is what a resolving player draws
       while a seek is in progress, so the timeline and any highlight stay on
       screen through the replacement open. */
    media->seek_in_progress = true;
    media->controls_enabled = true;
    media->play_pause_enabled = true;
    media->seek_enabled = true;
    if (!media->seek_preview_active)
        media_timeline_visual_set(media, media->current_time_us, true);
}

void psp_ui_media_cancel_seek_preview(PspUiMediaState *media)
{
    if (media == NULL) return;
    media->seek_preview_active = false;
    media->seek_preview_time_us = 0;
    media->analog_seek_direction = 0;
    media_timeline_visual_set(media, media->current_time_us, true);
}

void psp_ui_media_show_controls(PspUiMediaState *media)
{
    if (media == NULL || !media->visible) return;
    media->controls_visible = true;
    media->controls_remaining_ms = UI_MEDIA_CONTROLS_MS;
}

void psp_ui_media_tick(PspUiMediaState *media, unsigned elapsed_ms)
{
    if (media == NULL) return;
    unsigned visual_elapsed = media->buffered_visual_elapsed_ms;
    visual_elapsed = elapsed_ms > UINT16_MAX - visual_elapsed
        ? UINT16_MAX : visual_elapsed + elapsed_ms;
    if (visual_elapsed >= UI_MEDIA_BUFFER_VISUAL_INTERVAL_MS) {
        media_buffer_visual_refresh(media);
        visual_elapsed %= UI_MEDIA_BUFFER_VISUAL_INTERVAL_MS;
    }
    media->buffered_visual_elapsed_ms = (uint16_t) visual_elapsed;
    if (!media->visible || !media->controls_visible || media->audio_only
        || !media->playing || media->ended || media->resolving
        || media->seek_preview_active
        || (media->presentation != NULL
            && media->presentation->track_menu_open)) return;
    if (elapsed_ms >= media->controls_remaining_ms) {
        media->controls_remaining_ms = 0;
        media->controls_visible = false;
    } else {
        media->controls_remaining_ms -= elapsed_ms;
    }
}

static uint64_t media_seek_clamped(const PspUiMediaState *media,
                                   uint64_t current_time_us,
                                   int64_t delta_us)
{
    uint64_t target;
    if (delta_us < 0) {
        uint64_t magnitude = (uint64_t) (-(delta_us + 1)) + 1u;
        target = magnitude >= current_time_us
            ? 0 : current_time_us - magnitude;
    } else {
        uint64_t delta = (uint64_t) delta_us;
        target = delta > UINT64_MAX - current_time_us
            ? UINT64_MAX : current_time_us + delta;
    }
    if (media->duration_us != 0 && target > media->duration_us) {
        target = media->duration_us;
    }
    return target;
}

static uint64_t media_seek_position_time(
    unsigned position, unsigned extent, uint64_t duration_us)
{
    if (extent == 0 || duration_us == 0) return 0;
    if (position >= extent) return duration_us;
    uint64_t whole = duration_us / extent;
    uint64_t remainder = duration_us % extent;
    return whole * position + remainder * position / extent;
}

static TILEFINCH_OUT_OF_LINE int media_current_chapter(const PspUiMediaState *media)
{
    const PspUiMediaPresentation *p = media->presentation;
    uint64_t time = media->seek_preview_active
        ? media->seek_preview_time_us : media->current_time_us;
    int chapter = -1;
    for (unsigned at = 0; p != NULL && at < p->chapter_count; at++) {
        if ((uint64_t) p->chapters[at].seconds * 1000000u > time) break;
        chapter = (int) at;
    }
    return chapter;
}

static bool media_queue_ended(const PspUiMediaState *media)
{
    const PspUiMediaPresentation *p = media->presentation;
    return p && p->queue_active && media->ended && !p->queue_next
        && !p->queue_loading && !p->queue_failed;
}

static bool media_queue_upcoming(const PspUiMediaState *media)
{
    const PspUiMediaPresentation *p = media->presentation;
    return p && p->queue_active && p->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE
        && !p->queue_failed && !media_queue_ended(media);
}

/* One row geometry for full/partial painting and pointer activation.
   Hit cells include the one-pixel gap below the 17-pixel focus ground. */
enum {
    UI_MEDIA_QUEUE_ROWS = 5,
    UI_MEDIA_QUEUE_ROW_TEXT_TOP = 90,
    UI_MEDIA_QUEUE_ROW_STRIDE = 18,
    UI_MEDIA_QUEUE_ROW_INK_OFFSET = 3,
    UI_MEDIA_QUEUE_ROW_INK_HEIGHT = 17,
    UI_MEDIA_QUEUE_ROW_HIT_TOP = UI_MEDIA_QUEUE_ROW_TEXT_TOP - UI_MEDIA_QUEUE_ROW_INK_OFFSET,
    UI_MEDIA_QUEUE_ROW_HIT_END = UI_MEDIA_QUEUE_ROW_HIT_TOP
        + UI_MEDIA_QUEUE_ROWS * UI_MEDIA_QUEUE_ROW_STRIDE
};

static TILEFINCH_OUT_OF_LINE unsigned media_menu_count(const PspUiMediaState *media, unsigned tab)
{
    const PspUiMediaPresentation *p = media->presentation;
    return tab == PSP_UI_MEDIA_TAB_AUDIO ? p->audio_track_count
        : tab == PSP_UI_MEDIA_TAB_SUBTITLES
            ? media->resolving && p->subtitle_track_count == 0 ? 0u
                : (unsigned) p->subtitle_track_count + 1u
        : tab == PSP_UI_MEDIA_TAB_QUEUE ? media_queue_ended(media) ? 2u + (p->queue_position != 0)
            : p->queue_active && (p->queue_failed || p->queue_count > 1u)
                ? (unsigned) (p->queue_count > 6u ? 6u : p->queue_count) + PSP_UI_MEDIA_QUEUE_CONTROL_ROWS : 0u
        : media->seek_enabled && !media->live && media->duration_us != 0
            ? p->chapter_count : 0u;
}

static TILEFINCH_OUT_OF_LINE void media_menu_select_tab(PspUiMediaState *media, unsigned tab)
{
    PspUiMediaPresentation *p = media->presentation;
    int selected = tab == PSP_UI_MEDIA_TAB_AUDIO ? p->selected_audio_track
        : tab == PSP_UI_MEDIA_TAB_SUBTITLES ? p->selected_subtitle_track + 1
        : tab == PSP_UI_MEDIA_TAB_QUEUE ? media_queue_ended(media) || p->queue_failed ? 0
            : (int) PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 1
        : media_current_chapter(media);
    unsigned count = media_menu_count(media, tab);
    p->track_menu_tab = (uint8_t) tab;
    p->track_menu_selection = (uint8_t) (selected < 0 || (unsigned) selected >= count
        ? 0 : selected);
}

static unsigned media_menu_first(const PspUiMediaPresentation *p)
{
    return p->track_menu_selection > PSP_UI_MEDIA_TRACK_LIMIT
        ? p->track_menu_selection - PSP_UI_MEDIA_TRACK_LIMIT : 0u;
}

static bool media_caption_toggle_available(const PspUiMediaState *media);

/* Square: off remembers the track that was showing; on picks it again, or
   the first track (the resolver ranks the preferred language first). */
static void media_caption_toggle(PspUiMediaState *media,
                                 PspUiMediaIntent *intent)
{
    PspUiMediaPresentation *presentation = media->presentation;
    intent->action = PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK;
    int selected = presentation->selected_subtitle_track;
    if (selected >= 0 && selected < presentation->subtitle_track_count) {
        copy_string(presentation->last_subtitle_label,
                    sizeof(presentation->last_subtitle_label),
                    presentation->subtitle_tracks[selected].label);
        intent->track_index = UINT8_MAX;
        return;
    }
    intent->track_index = 0;
    for (uint8_t at = 0; at < presentation->subtitle_track_count; at++) {
        if (presentation->last_subtitle_label[0] != '\0'
            && strcmp(presentation->subtitle_tracks[at].label,
                      presentation->last_subtitle_label) == 0) {
            intent->track_index = at;
            break;
        }
    }
}

PspUiMediaIntent psp_ui_media_update(PspUiMediaState *media,
                                     const PspUiInput *input)
{
    PspUiMediaIntent intent = {0};
    if (media == NULL || input == NULL || !media->visible) return intent;
    PspUiMediaPresentation *presentation = media->presentation;
    if (presentation != NULL && media->resolving && !media->seek_in_progress) {
        unsigned before = presentation->resolving_elapsed_ms;
        unsigned spent = input->elapsed_ms == 0 ? 16u : input->elapsed_ms;
        unsigned now = spent > UINT16_MAX - before ? UINT16_MAX : before + spent;
        presentation->resolving_elapsed_ms = (uint16_t) now;
        /* One repaint when the slow-load note appears; none before or after. */
        intent.visual_changed = before < UI_MEDIA_SLOW_LOAD_MS
            && now >= UI_MEDIA_SLOW_LOAD_MS;
    }
    PspUiInput rotated;
    if (presentation != NULL && presentation->clockwise) {
        rotated = *input;
        uint32_t arrows = PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN
            | PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_RIGHT;
        rotated.pressed &= ~arrows;
        if (input->pressed & PSP_UI_BUTTON_UP) rotated.pressed |= PSP_UI_BUTTON_LEFT;
        if (input->pressed & PSP_UI_BUTTON_DOWN) rotated.pressed |= PSP_UI_BUTTON_RIGHT;
        if (input->pressed & PSP_UI_BUTTON_LEFT) rotated.pressed |= PSP_UI_BUTTON_DOWN;
        if (input->pressed & PSP_UI_BUTTON_RIGHT) rotated.pressed |= PSP_UI_BUTTON_UP;
        rotated.analog_x = input->analog_y;
        rotated.analog_y = (uint8_t) (255u - input->analog_x);
        input = &rotated;
    }
    uint32_t pressed = input->pressed;
    if (presentation != NULL && presentation->track_menu_open) {
        unsigned count = media_menu_count(media, presentation->track_menu_tab);
        unsigned first = count != 0 && media_queue_upcoming(media)
            ? PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 1u : 0u;
        if (presentation->track_menu_selection >= count)
            presentation->track_menu_selection = 0;
        if (presentation->track_menu_selection < first)
            presentation->track_menu_selection = (uint8_t) first;
        if (pressed & PSP_UI_BUTTON_CANCEL) {
            presentation->track_menu_open = false;
            if (media_queue_ended(media)) intent.action = PSP_UI_MEDIA_ACTION_CLOSE;
            /* Circle dismisses the modal back to unobscured playback. Keeping
               controls alive here rebuilt two full-width chrome bands on the
               same frame and caused a visible one-frame hitch on hardware. */
            media->controls_visible = media->audio_only;
            media->controls_remaining_ms = 0u;
        } else if ((pressed & (PSP_UI_BUTTON_PAGE_UP
                               | PSP_UI_BUTTON_PAGE_DOWN))) {
            unsigned tab = presentation->track_menu_tab;
            unsigned tabs = presentation->queue_active ? 4u : 3u;
            for (unsigned step = 0; step < tabs; step++) {
                tab = (tab + ((pressed & PSP_UI_BUTTON_PAGE_DOWN) ? 1u : tabs - 1u)) % tabs;
                if (media_menu_count(media, tab) != 0
                    || (tab == PSP_UI_MEDIA_TAB_QUEUE && presentation->queue_active)) break;
            }
            media_menu_select_tab(media, tab);
        } else if (presentation->queue_active && presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE
                   && (pressed & PSP_UI_BUTTON_RELOAD)) {
            presentation->automatic_next = !presentation->automatic_next;
            intent.action = PSP_UI_MEDIA_ACTION_AUTOMATIC_NEXT;
            /* A busy-player mailbox retains the newest intent. Publish an
               absolute value so two presses coalesce without losing parity. */
            intent.track_index = presentation->automatic_next;
        } else if (count != 0 && (pressed & PSP_UI_BUTTON_UP)) {
            presentation->track_menu_selection =
                presentation->track_menu_selection <= first
                ? (uint8_t) (count - 1u)
                : (uint8_t) (presentation->track_menu_selection - 1u);
        } else if (count != 0 && (pressed & PSP_UI_BUTTON_DOWN)) {
            presentation->track_menu_selection = (uint8_t)
                (presentation->track_menu_selection + 1u < count
                    ? presentation->track_menu_selection + 1u : first);
        } else if (count != 0 && (pressed & PSP_UI_BUTTON_CONFIRM)) {
            if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_AUDIO) {
                intent.action = PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK;
                intent.track_index = presentation->track_menu_selection;
            } else if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_SUBTITLES) {
                intent.action = PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK;
                intent.track_index = presentation->track_menu_selection == 0
                    ? UINT8_MAX
                    : (uint8_t) (presentation->track_menu_selection - 1u);
                if (intent.track_index != UINT8_MAX)
                    copy_string(presentation->last_subtitle_label,
                        sizeof(presentation->last_subtitle_label),
                        presentation->subtitle_tracks[intent.track_index].label);
            } else if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE) {
                unsigned at = presentation->track_menu_selection;
                if (media_queue_ended(media)) {
                    intent.action = at == 0 ? PSP_UI_MEDIA_ACTION_QUEUE_SELECT
                        : at == 1 && presentation->queue_position
                            ? PSP_UI_MEDIA_ACTION_PREVIOUS : PSP_UI_MEDIA_ACTION_CLOSE;
                    intent.track_index = 0;
                } else if (at == 0) intent.action = presentation->queue_retry
                    ? PSP_UI_MEDIA_ACTION_QUEUE_RETRY : PSP_UI_MEDIA_ACTION_CLOSE;
                else if (at >= PSP_UI_MEDIA_QUEUE_CONTROL_ROWS) {
                    intent.action = PSP_UI_MEDIA_ACTION_QUEUE_SELECT;
                    intent.track_index = (uint8_t) (at - PSP_UI_MEDIA_QUEUE_CONTROL_ROWS);
                }
            } else {
                intent.action = PSP_UI_MEDIA_ACTION_SEEK;
                intent.seek_time_us = media_seek_clamped(media,
                    (uint64_t) presentation->chapters[presentation->track_menu_selection].seconds
                        * 1000000u, 0);
                psp_ui_media_set_seek_preview(media, intent.seek_time_us);
            }
            presentation->track_menu_open = intent.action == PSP_UI_MEDIA_ACTION_AUTOMATIC_NEXT
                || intent.action == PSP_UI_MEDIA_ACTION_QUEUE_RETRY
                || intent.action == PSP_UI_MEDIA_ACTION_NONE;
        }
        intent.visual_changed = pressed != 0;
        return intent;
    }
    if (pressed == 0 && !media->failed && media->seek_enabled
        && media->duration_us != 0) {
        int analog = (int) input->analog_x - 128;
        int magnitude = analog < 0 ? -analog : analog;
        if (magnitude > UI_ANALOG_DEAD_ZONE) {
            int direction = analog < 0 ? -1 : 1;
            unsigned elapsed_ms =
                input->elapsed_ms == 0 ? 16u : input->elapsed_ms;
            if (elapsed_ms > UI_ANALOG_MAX_ELAPSED_MS)
                elapsed_ms = UI_ANALOG_MAX_ELAPSED_MS;
            unsigned active =
                (unsigned) (magnitude - UI_ANALOG_DEAD_ZONE);
            unsigned velocity = 1u + active * 29u / 103u;
            int64_t delta_us =
                (int64_t) velocity * elapsed_ms * 1000;
            uint64_t base = media->seek_preview_active
                ? media->seek_preview_time_us : media->current_time_us;
            intent.seek_time_us = media_seek_clamped(
                media, base, direction < 0 ? -delta_us : delta_us);
            psp_ui_media_set_seek_preview(media, intent.seek_time_us);
            media->analog_seek_direction = (int8_t) direction;
            intent.visual_changed = true;
            return intent;
        }
        if (media->analog_seek_direction != 0) {
            media->analog_seek_direction = 0;
            if (media->seek_preview_active) {
                intent.action = PSP_UI_MEDIA_ACTION_PREVIEW_SEEK;
                intent.seek_time_us = media->seek_preview_time_us;
                intent.visual_changed = true;
            }
            return intent;
        }
    }
    if (pressed == 0) {
        media->analog_seek_direction = 0;
        return intent;
    }
    media->analog_seek_direction = 0;
    psp_ui_media_show_controls(media);
    intent.visual_changed = true;
    if (!media->failed && presentation != NULL
        && presentation->rotation_available
        && !media->resolving && (pressed & PSP_UI_BUTTON_MENU)) {
        intent.action = PSP_UI_MEDIA_ACTION_ROTATE;
    } else if (presentation != NULL
        && ((!media->failed && (!media->resolving || media->seek_in_progress)) || presentation->queue_active)
        && (pressed & PSP_UI_BUTTON_TOOLBAR)
        && (presentation->audio_track_count != 0
            || presentation->subtitle_track_count != 0
            || media_menu_count(media, 2u) != 0 || presentation->queue_active)) {
        presentation->track_menu_open = true;
        media_menu_select_tab(media, presentation->queue_active ? 3u : media_menu_count(media, 2u) != 0
            ? 2u : presentation->audio_track_count == 0 ? 1u : 0u);
    } else if (presentation != NULL && presentation->queue_active && !media->seek_preview_active
        && (pressed & (PSP_UI_BUTTON_PAGE_UP | PSP_UI_BUTTON_PAGE_DOWN))) {
        if ((pressed & PSP_UI_BUTTON_PAGE_UP) && presentation->queue_position)
            intent.action = PSP_UI_MEDIA_ACTION_PREVIOUS;
        else if ((pressed & PSP_UI_BUTTON_PAGE_DOWN) && presentation->queue_next)
            intent.action = PSP_UI_MEDIA_ACTION_NEXT;
    } else if ((pressed & PSP_UI_BUTTON_RELOAD)
               && media_caption_toggle_available(media)) {
        media_caption_toggle(media, &intent);
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        if (media->seek_preview_active) {
            psp_ui_media_cancel_seek_preview(media);
            intent.action = PSP_UI_MEDIA_ACTION_CANCEL_SEEK_PREVIEW;
        } else {
            intent.action = PSP_UI_MEDIA_ACTION_CLOSE;
        }
    } else if (media->failed) {
        if (!media->retry_unavailable
            && (pressed & PSP_UI_BUTTON_TOOLBAR) != 0
            && media->audio_only_recovery_available)
            intent.action = PSP_UI_MEDIA_ACTION_AUDIO_ONLY;
        else if (!media->retry_unavailable
                 && (pressed & PSP_UI_BUTTON_RELOAD) != 0
                 && media->lower_quality_recovery_available) {
            intent.action = PSP_UI_MEDIA_ACTION_LOWER_QUALITY;
            psp_ui_media_note_lower_quality_retry(media);
        }
        else if ((pressed & PSP_UI_BUTTON_CONFIRM) != 0
            && !media->retry_unavailable)
            intent.action = PSP_UI_MEDIA_ACTION_RETRY;
        return intent;
    } else if (pressed & PSP_UI_BUTTON_CONFIRM) {
        if (media->seek_preview_active) {
            /* A preview decoder transaction may still be restoring the
               original source position. Direction input remains responsive
               and is coalesced by the session. Commit is also a one-entry
               request: the session applies it at the first safe boundary
               instead of dropping Cross until the picture returns. */
            intent.action = PSP_UI_MEDIA_ACTION_SEEK;
            intent.seek_time_us = media->seek_preview_time_us;
            /* The session atomically replaces this tentative target with a
               committed one. Clearing it here exposed the old playback clock
               during the pre-dispatch repaint, making the scrubber snap back
               for one or more frames before decoder preparation began. */
        } else if (media->play_pause_enabled) {
            intent.action = PSP_UI_MEDIA_ACTION_PLAY_PAUSE;
        }
    } else if (media->seek_enabled
               && (pressed
                   & (PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_PAGE_UP)) != 0) {
        uint64_t base = media->seek_preview_active
            ? media->seek_preview_time_us : media->current_time_us;
        intent.action = PSP_UI_MEDIA_ACTION_PREVIEW_SEEK;
        intent.seek_time_us = media_seek_clamped(
            media, base, pressed & PSP_UI_BUTTON_PAGE_UP
                ? -UINT64_C(60000000) : -UINT64_C(10000000));
        psp_ui_media_set_seek_preview(media, intent.seek_time_us);
    } else if (media->seek_enabled
               && (pressed
                   & (PSP_UI_BUTTON_RIGHT | PSP_UI_BUTTON_PAGE_DOWN)) != 0) {
        uint64_t base = media->seek_preview_active
            ? media->seek_preview_time_us : media->current_time_us;
        intent.action = PSP_UI_MEDIA_ACTION_PREVIEW_SEEK;
        intent.seek_time_us = media_seek_clamped(
            media, base, pressed & PSP_UI_BUTTON_PAGE_DOWN
                ? INT64_C(60000000) : INT64_C(10000000));
        psp_ui_media_set_seek_preview(media, intent.seek_time_us);
    } else if (media->controls_enabled) {
        media->controls_visible = !media->controls_visible;
    }
    return intent;
}

PspUiMediaIntent psp_ui_media_update_detached(
    PspUiMediaState *media, PspUiMediaPresentation *own,
    const PspUiInput *input, bool *detached)
{
    PspUiMediaPresentation *shared =
        media == NULL ? NULL : media->presentation;
    bool already = shared != NULL && shared == own;
    if (detached != NULL) *detached = already;
    if (shared == NULL || own == NULL || already)
        return psp_ui_media_update(media, input);
    memcpy(own, shared, sizeof(*own));
    media->presentation = own;
    PspUiMediaIntent intent = psp_ui_media_update(media, input);
    /* The slow-load clock alone is not worth keeping a private copy: the
       owner's own frames advance it. */
    own->resolving_elapsed_ms = shared->resolving_elapsed_ms;
    if (memcmp(own, shared, sizeof(*own)) == 0)
        media->presentation = shared;
    else if (detached != NULL)
        *detached = true;
    return intent;
}

bool psp_ui_media_press_queue_push(PspUiMediaPressQueue *queue,
                                   uint32_t pressed)
{
    if (queue == NULL || queue->count >= PSP_UI_MEDIA_PRESS_LIMIT)
        return false;
    queue->pressed[queue->count++] = pressed;
    return true;
}

bool psp_ui_media_timeline_action(PspUiMediaAction action)
{
    return action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK
        || action == PSP_UI_MEDIA_ACTION_SEEK
        || action == PSP_UI_MEDIA_ACTION_CANCEL_SEEK_PREVIEW
        || action == PSP_UI_MEDIA_ACTION_PLAY_PAUSE;
}

void psp_ui_media_press_queue_settle(PspUiMediaPressQueue *queue,
                                     PspUiMediaState *owner,
                                     PspUiMediaMailbox *mailbox)
{
    if (queue == NULL || mailbox == NULL) return;
    PspUiInput input = {.analog_x = 128, .analog_y = 128, .elapsed_ms = 16};
    for (uint8_t at = 0; at < queue->count && at < PSP_UI_MEDIA_PRESS_LIMIT;
         at++) {
        input.pressed = input.held = queue->pressed[at];
        PspUiMediaIntent intent = psp_ui_media_update(owner, &input);
        if (intent.action == PSP_UI_MEDIA_ACTION_NONE) continue;
        if (psp_ui_media_timeline_action(intent.action)) {
            mailbox->timeline = intent;
        } else {
            mailbox->command = intent;
            if (owner != NULL && owner->presentation != NULL)
                owner->presentation->parked_action = (uint8_t) intent.action;
        }
    }
    queue->count = 0;
}

const char *psp_ui_media_parked_note(PspUiMediaAction action)
{
    switch (action) {
        case PSP_UI_MEDIA_ACTION_NEXT:
            return "Next video after this opens";
        case PSP_UI_MEDIA_ACTION_PREVIOUS:
            return "Previous video after this opens";
        case PSP_UI_MEDIA_ACTION_QUEUE_SELECT:
        case PSP_UI_MEDIA_ACTION_QUEUE_RETRY:
            return "Chosen video plays after this opens";
        case PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK:
        case PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK:
            return "Track changes after this opens";
        case PSP_UI_MEDIA_ACTION_ROTATE:
            return "Rotates after this opens";
        case PSP_UI_MEDIA_ACTION_CLOSE:
            return "Closes after this opens";
        case PSP_UI_MEDIA_ACTION_NONE:
        case PSP_UI_MEDIA_ACTION_PLAY_PAUSE:
        case PSP_UI_MEDIA_ACTION_PREVIEW_SEEK:
        case PSP_UI_MEDIA_ACTION_CANCEL_SEEK_PREVIEW:
        case PSP_UI_MEDIA_ACTION_SEEK:
            return NULL;
        default:
            return "Applies after this opens";
    }
}

void psp_ui_media_clear_parked(PspUiMediaState *media)
{
    if (media != NULL && media->presentation != NULL)
        media->presentation->parked_action = PSP_UI_MEDIA_ACTION_NONE;
}

bool psp_ui_media_supervisor_press(
    PspUiMediaState *copy, PspUiMediaPresentation *own,
    PspUiMediaPressQueue *queue, uint32_t pressed,
    PspUiMediaIntent *intent)
{
    if (intent != NULL) *intent = (PspUiMediaIntent) {0};
    if (copy == NULL || queue == NULL
        || queue->count >= PSP_UI_MEDIA_PRESS_LIMIT) return false;
    /* One frame of the press with the stick centred, as the owner will
       apply it (psp_ui_media_press_queue_settle). */
    PspUiInput input = {
        .pressed = pressed, .held = pressed,
        .analog_x = 128, .analog_y = 128, .elapsed_ms = 16
    };
    bool detached = false;
    PspUiMediaIntent shown =
        psp_ui_media_update_detached(copy, own, &input, &detached);
    /* A command the open holds back says so on the copy at once (its own
       presentation: the borrowed one is the owner's). */
    if (psp_ui_media_parked_note(shown.action) != NULL && own != NULL
        && copy->presentation != NULL) {
        if (copy->presentation != own) {
            memcpy(own, copy->presentation, sizeof(*own));
            copy->presentation = own;
        }
        own->parked_action = (uint8_t) shown.action;
        shown.visual_changed = true;
    }
    (void) psp_ui_media_press_queue_push(queue, pressed);
    if (intent != NULL) *intent = shown;
    return true;
}

bool psp_ui_media_intent_has_predispatch_visual(
    const PspUiMediaIntent *intent)
{
    if (intent == NULL || !intent->visual_changed) return false;
    /* Play/Pause has not changed presentation state yet: the session reducer
       does that when it consumes the intent. An ACTION_NONE update is the
       analog seek preview moving while the nub remains held; it performs no
       slow backend work and belongs in the ordinary end-of-frame present.
       Publishing either here would rotate scanout once now and once again at
       frame end. The old/new pair flashes on resume, while repeating it at
       nub cadence makes the whole control surface flicker. Actual actions
       keep the early present because seek, retry, and close can block while
       the already-mutated preview or controls should remain responsive. */
    return intent->action != PSP_UI_MEDIA_ACTION_NONE
        && intent->action != PSP_UI_MEDIA_ACTION_PLAY_PAUSE
        && intent->action != PSP_UI_MEDIA_ACTION_ROTATE;
}

/*
 * The failed panel and its two chips have one definition so compositing and
 * hit testing cannot drift apart. A quarantined decoder replaces the Retry
 * chip with the restart note and drops Back onto the row below it.
 *
 * The Retry chip shows the X button and the catalog's shared "Retry" word.
 * It is 132 px, as in English, unless the translated word needs more: then
 * the chip grows and the panel widens with it, up to the screen's margins.
 */
enum {
    UI_MEDIA_FAILED_PANEL_WIDTH = 324,
    UI_MEDIA_FAILED_CHIP_WIDTH = 132,
    UI_MEDIA_FAILED_CHIP_PADDING = 14,
    UI_MEDIA_FAILED_MARGIN = 18,
    UI_MEDIA_FAILED_CHIP_GAP = 24
};

/* The unencrypted-audio question's Retry is its "yes". */
static void media_retry_label(const PspUiMediaState *media, char *out,
                              size_t capacity)
{
    const char *pieces[] = {"X", " ", tilefinch_ui_text(
        media->insecure_audio_offer ? "Play anyway" : "Retry")};
    psp_ui_join_reading_order(out, capacity, pieces, 3u);
}

static int media_failed_retry_width(const PspUiMediaState *media)
{
    char label[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 4];
    media_retry_label(media, label, sizeof(label));
    int chip = chrome_text_width_bytes(label, strlen(label), 2, true)
        + 2 * UI_MEDIA_FAILED_CHIP_PADDING;
    return chip > UI_MEDIA_FAILED_CHIP_WIDTH
        ? chip : UI_MEDIA_FAILED_CHIP_WIDTH;
}

static UiRect media_failed_panel_rect(const PspUiMediaState *media,
                                      int width, int height)
{
    int panel = 2 * UI_MEDIA_FAILED_MARGIN + media_failed_retry_width(media)
        + UI_MEDIA_FAILED_CHIP_GAP + UI_MEDIA_FAILED_CHIP_WIDTH;
    if (panel < UI_MEDIA_FAILED_PANEL_WIDTH)
        panel = UI_MEDIA_FAILED_PANEL_WIDTH;
    if (panel > width - 32) panel = width - 32;
    return (UiRect) {width / 2 - panel / 2, height / 2 - 63, panel, 126};
}

static UiRect media_failed_retry_rect(const PspUiMediaState *media,
                                      UiRect message)
{
    int chip = media_failed_retry_width(media);
    int room = message.width - 2 * UI_MEDIA_FAILED_MARGIN
        - UI_MEDIA_FAILED_CHIP_GAP - UI_MEDIA_FAILED_CHIP_WIDTH;
    if (chip > room) chip = room;
    return (UiRect) {message.x + UI_MEDIA_FAILED_MARGIN, message.y + 72,
                     chip, 36};
}

static UiRect media_failed_back_rect(UiRect message, bool retry_unavailable)
{
    return retry_unavailable
        ? (UiRect) {message.x + message.width - 150,
                    message.y + 84, 132, 32}
        : (UiRect) {message.x + message.width - 150,
                    message.y + 72, 132, 36};
}

static bool ui_rect_contains(UiRect rect, int x, int y)
{
    return x >= rect.x && x < rect.x + rect.width
        && y >= rect.y && y < rect.y + rect.height;
}

static UiRect media_track_menu_rect(const PspUiMediaState *media, int width, int height);

/* Equal columns needlessly clip long translated category names in portrait.
   Reserve their compact measured widths, then share the remaining space. The
   painter and pointer use these same bounded edges. */
static bool media_menu_tab_edges(UiRect box, int edges[5], unsigned count)
{
    int widths[4], total = 0;
    for (unsigned at = 0; at < count; at++) {
        const char *label = tilefinch_ui_text(media_menu_tabs[at].label);
        widths[at] = chrome_text_width_bytes(label, strlen(label), 1, true) + 8;
        total += widths[at];
    }
    edges[0] = box.x;
    int used = 0;
    for (unsigned at = 0; at < count; at++) {
        used += widths[at];
        edges[at + 1u] = total > box.width
            ? box.x + (int) (at + 1u) * box.width / (int) count
            : box.x + used + (box.width - total) * (int) (at + 1u) / (int) count;
    }
    return count == 4u && total > box.width;
}

static bool media_rotation_hint(const PspUiMediaState *media)
{
    return media->presentation != NULL && media->presentation->rotation_available
        && (media->presentation->rotation_hint_always
            || media->presentation->rotation_suggested || media->presentation->clockwise);
}

/* Square turns captions on or off in one press while a video plays: the
   track menu is closed, nothing failed, and the video has captions. */
static bool media_caption_toggle_available(const PspUiMediaState *media)
{
    return media->presentation != NULL && !media->failed
        && !media->resolving && !media->seek_preview_active
        && !media->presentation->track_menu_open
        && media->presentation->subtitle_track_count != 0;
}

static int media_control_offset(const PspUiMediaState *media)
{
    return media_rotation_hint(media) ? 0 : 16;
}

PspUiMediaIntent psp_ui_media_activate_at(PspUiMediaState *media,
                                          int x, int y,
                                          int width, int height)
{
    PspUiMediaIntent intent = {0};
    if (media == NULL || !media->visible || width <= 0 || height <= 0
        || x < 0 || y < 0 || x >= width || y >= height) return intent;
    if (media->presentation != NULL && media->presentation->clockwise) {
        int logical_y = width - 1 - x;
        x = y;
        y = logical_y;
        int swap = width;
        width = height;
        height = swap;
    }
    bool controls_were_hidden = !media->controls_visible;
    psp_ui_media_show_controls(media);
    intent.visual_changed = true;
    if (controls_were_hidden) return intent;
    if (media->presentation != NULL && media->presentation->track_menu_open) {
        UiRect box = media_track_menu_rect(media, width, height);
        PspUiMediaPresentation *p = media->presentation;
        if (!ui_rect_contains(box, x, y)) return intent;
        if (y < box.y + 35) {
            int edges[5];
            unsigned columns = p->queue_active ? 4u : 3u;
            if (media_menu_tab_edges(box, edges, columns)) {
                if (x < box.x + 22 || x >= box.x + box.width - 22) {
                    PspUiInput input = {.pressed = x < box.x + 22
                        ? PSP_UI_BUTTON_PAGE_UP : PSP_UI_BUTTON_PAGE_DOWN};
                    return psp_ui_media_update(media, &input);
                }
                return intent;
            }
            unsigned column = 0;
            while (column + 1u < columns && x >= edges[column + 1u]) column++;
            unsigned tab = media_menu_tabs[column].tab;
            if (media_menu_count(media, tab) != 0
                || (tab == PSP_UI_MEDIA_TAB_QUEUE && p->queue_active))
                media_menu_select_tab(media, tab);
        } else if (media_queue_upcoming(media)) {
            if (y >= box.y + box.height - 20) {
                PspUiInput input = {.pressed = PSP_UI_BUTTON_RELOAD};
                return psp_ui_media_update(media, &input);
            }
            if (y >= box.y + UI_MEDIA_QUEUE_ROW_HIT_TOP
                && y < box.y + UI_MEDIA_QUEUE_ROW_HIT_END) {
                unsigned at = PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 1u
                    + (unsigned) (y - box.y - UI_MEDIA_QUEUE_ROW_HIT_TOP)
                        / UI_MEDIA_QUEUE_ROW_STRIDE;
                if (at < media_menu_count(media, PSP_UI_MEDIA_TAB_QUEUE)) {
                    p->track_menu_selection = (uint8_t) at;
                    PspUiInput input = {.pressed = PSP_UI_BUTTON_CONFIRM};
                    return psp_ui_media_update(media, &input);
                }
            }
        } else if (y >= box.y + 41 && y < box.y + 153) {
            unsigned at = media_menu_first(p) + (unsigned) (y - box.y - 41) / 16u;
            if (at < media_menu_count(media, p->track_menu_tab)) {
                p->track_menu_selection = (uint8_t) at;
                PspUiInput input = {.pressed = PSP_UI_BUTTON_CONFIRM};
                return psp_ui_media_update(media, &input);
            }
        }
        return intent;
    }
    if (media->failed) {
        UiRect message = media_failed_panel_rect(media, width, height);
        UiRect retry = media_failed_retry_rect(media, message);
        UiRect back = media_failed_back_rect(
            message, media->retry_unavailable);
        if (!media->retry_unavailable
            && ui_rect_contains(retry, x, y)) {
            intent.action = PSP_UI_MEDIA_ACTION_RETRY;
        } else if (ui_rect_contains(back, x, y)) {
            intent.action = PSP_UI_MEDIA_ACTION_CLOSE;
        }
        return intent;
    }
    /* The black startup surface is intentionally non-interactive. A pointer
       click must not toggle a backend which is only partially constructed;
       Circle is what stops an opening video. */
    if (media->resolving) return intent;
    int progress_y = height - 69 + media_control_offset(media);
    if (y >= progress_y - 8 && y <= progress_y + 10
        && media->duration_us != 0) {
        int left = 24, right = width - 24;
        if (x < left) x = left;
        if (x > right) x = right;
        intent.action = PSP_UI_MEDIA_ACTION_PREVIEW_SEEK;
        intent.seek_time_us = media_seek_position_time(
            (unsigned) (x - left), (unsigned) (right - left),
            media->duration_us);
        psp_ui_media_set_seek_preview(media, intent.seek_time_us);
        return intent;
    }
    intent.action = PSP_UI_MEDIA_ACTION_PLAY_PAUSE;
    return intent;
}

/*
 * Four subpixel samples per axis, at the centres of the sixteen sub-cells a
 * pixel splits into. The engine's own rasterizer answers the same coverage
 * question for a page's rounded box with four samples
 * (rounded_rect_coverage_quarters, src/render/raster_primitives.inc); the
 * chrome blends in eighths, so sixteen samples are what that ladder can
 * actually spend.
 */
static const int ui_subpixel_offsets[4] = {1, 3, 5, 7};

/* Exact coverage produced by the sampler below for the two fixed player
   radii and the fixed play glyph. Keeping the sampled result in rodata
   removes thousands of multiplies from every controls-visible frame while
   retaining the generic sampler for variable geometry. */
static const uint8_t ui_round_12_coverage[144] = {
     0,  0,  0,  0,  0,  0,  0,  2,  7, 12, 15, 16,
     0,  0,  0,  0,  0,  2, 10, 16, 16, 16, 16, 16,
     0,  0,  0,  0,  6, 15, 16, 16, 16, 16, 16, 16,
     0,  0,  0,  6, 16, 16, 16, 16, 16, 16, 16, 16,
     0,  0,  6, 16, 16, 16, 16, 16, 16, 16, 16, 16,
     0,  2, 15, 16, 16, 16, 16, 16, 16, 16, 16, 16,
     0, 10, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
     2, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
     7, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    12, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    15, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
};

static const uint8_t ui_round_11_coverage[121] = {
     0,  0,  0,  0,  0,  0,  1,  7, 11, 15, 16,
     0,  0,  0,  0,  1,  8, 15, 16, 16, 16, 16,
     0,  0,  0,  3, 13, 16, 16, 16, 16, 16, 16,
     0,  0,  3, 15, 16, 16, 16, 16, 16, 16, 16,
     0,  1, 13, 16, 16, 16, 16, 16, 16, 16, 16,
     0,  8, 16, 16, 16, 16, 16, 16, 16, 16, 16,
     1, 15, 16, 16, 16, 16, 16, 16, 16, 16, 16,
     7, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    11, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    15, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
};

static const uint8_t ui_play_15_coverage[225] = {
    12,  4,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    16, 16, 12,  4,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    16, 16, 16, 16, 12,  4,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    16, 16, 16, 16, 16, 16, 12,  4,  0,  0,  0,  0,  0,  0,  0,
    16, 16, 16, 16, 16, 16, 16, 16, 12,  4,  0,  0,  0,  0,  0,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 12,  4,  0,  0,  0,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 12,  4,  0,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,  8,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 12,  4,  0,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 12,  4,  0,  0,  0,
    16, 16, 16, 16, 16, 16, 16, 16, 12,  4,  0,  0,  0,  0,  0,
    16, 16, 16, 16, 16, 16, 12,  4,  0,  0,  0,  0,  0,  0,  0,
    16, 16, 16, 16, 12,  4,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    16, 16, 12,  4,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    12,  4,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
};

/*
 * fill_round_rect decides each corner pixel with one inside/outside test, so
 * a 12px arc lands as five visible stair steps -- fine for a chip whose
 * radius is 4, wrong for the largest rounded silhouette the chrome draws.
 * This is the same decomposition with sampled corners, and it is deliberately
 * a separate primitive: every other panel keeps the cheap path.
 *
 * The three straight bands below do not overlap, unlike fill_round_rect's
 * two, whose intersection is blended twice and leaves a translucent surface
 * denser in the middle than along its own edges.
 */
static __attribute__((noinline)) void fill_round_rect_aa_resolved(
    uint16_t *pixels, int width, int height, int stride,
    UiRect rect, int radius, uint16_t color, unsigned opacity,
    uint16_t matte, bool edge_over_destination)
{
    unsigned parts = opacity >= 4u ? UI_BLEND_PARTS : opacity * 2u;
    if (parts == 0u) return;
    if (radius < 1 || rect.width < radius * 2 || rect.height < radius * 2) {
        uint16_t surface = parts >= UI_BLEND_PARTS
            ? color : blend565(color, matte, parts);
        fill_round_rect(pixels, width, height, stride, rect, radius,
                        surface, 4);
        return;
    }
    /*
     * Player chrome sits over a different decoded picture every frame. The
     * authored surface therefore resolves against one fixed matte and is
     * written opaquely. Most sampled fringes use that matte too. The light
     * play/pause rim is the exception: its outer fringe resolves against the
     * destination so a dark matte cannot leave an aliased halo around it.
     */
    uint16_t surface = parts >= UI_BLEND_PARTS
        ? color : blend565(color, matte, parts);
    int inner_top = rect.y + radius;
    int inner_height = rect.height - radius * 2;
    fill_rect(pixels, width, height, stride,
              (UiRect) {rect.x + radius, rect.y,
                        rect.width - radius * 2, rect.height},
              surface, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) {rect.x, inner_top, radius, inner_height},
              surface, 4);
    fill_rect(pixels, width, height, stride,
              (UiRect) {rect.x + rect.width - radius, inner_top,
                        radius, inner_height},
              surface, 4);
    const uint8_t *fixed_coverage = radius == 12
        ? ui_round_12_coverage
        : (radius == 11 ? ui_round_11_coverage : NULL);
    int radius_squared = radius * 8 * (radius * 8);
    for (unsigned corner = 0; corner < 4u; corner++) {
        bool right = (corner & 1u) != 0u;
        bool bottom = (corner & 2u) != 0u;
        int corner_x = right ? rect.x + rect.width - radius : rect.x;
        int corner_y = bottom ? rect.y + rect.height - radius : rect.y;
        int center_x = (right ? corner_x : corner_x + radius) * 8;
        int center_y = (bottom ? corner_y : corner_y + radius) * 8;
        for (int y = corner_y; y < corner_y + radius; y++) {
            if (y < 0 || y >= height) continue;
            int reach[4];
            if (fixed_coverage == NULL) {
                for (unsigned sy = 0; sy < 4u; sy++) {
                    int dy = y * 8 + ui_subpixel_offsets[sy] - center_y;
                    reach[sy] = radius_squared - dy * dy;
                }
            }
            uint16_t *row = pixels + (size_t) y * (size_t) stride;
            for (int x = corner_x; x < corner_x + radius; x++) {
                if (x < 0 || x >= width) continue;
                unsigned covered;
                if (fixed_coverage != NULL) {
                    int local_x = x - corner_x;
                    int local_y = y - corner_y;
                    if (right) local_x = radius - 1 - local_x;
                    if (bottom) local_y = radius - 1 - local_y;
                    covered = fixed_coverage[
                        (size_t) local_y * (size_t) radius
                        + (size_t) local_x];
                } else {
                    covered = 0;
                    for (unsigned sx = 0; sx < 4u; sx++) {
                        int dx = x * 8 + ui_subpixel_offsets[sx] - center_x;
                        int squared = dx * dx;
                        for (unsigned sy = 0; sy < 4u; sy++)
                            if (squared <= reach[sy]) covered++;
                    }
                }
                unsigned blend =
                    (covered * UI_BLEND_PARTS + 8u) / 16u;
                if (blend == 0u) continue;
                row[x] = blend >= UI_BLEND_PARTS
                    ? surface
                    : blend565(surface,
                               edge_over_destination ? row[x] : matte,
                               blend);
            }
        }
    }
}

/*
 * The pointer, drawn rather than typeset: a right-pointing isoceles triangle
 * whose flat edge is the left of a `size`-square box and whose apex is the
 * middle of the right. Because the flat edge sits on a pixel boundary it
 * needs no coverage, and the two slopes are symmetric about the box's
 * horizontal axis, so a row's reach is one subtraction.
 */
static __attribute__((noinline)) void fill_play_triangle_aa(
    uint16_t *pixels, int width, int height, int stride,
    int left, int top, int size, uint16_t color)
{
    const uint8_t *fixed_coverage = size == 15
        ? ui_play_15_coverage : NULL;
    int apex = (left + size) * 8;
    int axis = top * 8 + size * 4;
    for (int y = top; y < top + size; y++) {
        if (y < 0 || y >= height) continue;
        int reach[4];
        if (fixed_coverage == NULL) {
            for (unsigned sy = 0; sy < 4u; sy++) {
                int dy = y * 8 + ui_subpixel_offsets[sy] - axis;
                if (dy < 0) dy = -dy;
                reach[sy] = apex - dy * 2;
            }
        }
        uint16_t *row = pixels + (size_t) y * (size_t) stride;
        for (int x = left; x < left + size; x++) {
            if (x < 0 || x >= width) continue;
            unsigned covered;
            if (fixed_coverage != NULL) {
                covered = fixed_coverage[
                    (size_t) (y - top) * (size_t) size
                    + (size_t) (x - left)];
            } else {
                covered = 0;
                for (unsigned sx = 0; sx < 4u; sx++) {
                    int sample = x * 8 + ui_subpixel_offsets[sx];
                    for (unsigned sy = 0; sy < 4u; sy++)
                        if (sample <= reach[sy]) covered++;
                }
            }
            if (covered == 0u) continue;
            unsigned parts = (covered + 1u) / 2u;
            row[x] = parts >= UI_BLEND_PARTS
                ? color : blend565(color, row[x], parts);
        }
    }
}

/*
 * The watch page's own overlay, which this control is held to, is authored in
 * src/youtube_lite.c: `.play-icon` reserves a 52x40 box over the thumbnail
 * and paints a 50x38 rounded rectangle inset by one pixel, radius 12,
 * #25282b at fill-opacity .76; `.play-glyph` centres a #e4e6e8 pointer in the
 * same box, which the engine renders about 14px square. Those numbers are
 * this control's, scaled to nothing and tinted by nothing. The fullscreen
 * player adds a one-pixel light rim inside that silhouette: the thumbnail
 * always has image context around it, while the player badge must remain
 * legible over a nearly-black decoded frame. The rim and fill use the same
 * sampled rounded primitive. Its outer fringe resolves against the decoded
 * picture rather than black, while its inner fringe resolves against the
 * light rim, so neither side exposes a dark rectangular halo.
 *
 * What it replaces: a mid-grey surface under a lighter halo, both with
 * stepped corners, and a pointer taken from the chrome face at U+25BA. That
 * codepoint is absent from the shipped Latin face on the device and on the
 * host, so the fallback ran every frame and drew a 21-row scanline staircase
 * a third taller than it was wide.
 */
#define UI_MEDIA_BADGE_WIDTH 50
#define UI_MEDIA_BADGE_HEIGHT 38
#define UI_MEDIA_BADGE_RADIUS 12
#define UI_MEDIA_BADGE_OUTLINE 1
#define UI_MEDIA_GLYPH_SIZE 15

/* The stream's title. psp_ui_media_shown_title put a right-to-left one in
   display order, cut to the title bar with its dots on the left: room for
   the painter's own dots keeps it from cutting the title's start a second
   time, and a narrower space cuts it further from the left. */
static void draw_media_title_text(
    const PspUiMediaState *media, uint16_t *pixels, int width, int height,
    int stride, int x, int y, int maximum_x, uint16_t color, int scale)
{
    const PspUiMediaPresentation *presentation = media->presentation;
    bool prepared = presentation != NULL
        && presentation->shown_title[0] != '\0'
        && strcmp(media->title, presentation->shown_title) == 0;
    draw_directional_text(
        pixels, width, height, stride, x, y, media->title,
        PSP_UI_MEDIA_TITLE_CAPACITY, maximum_x,
        maximum_x + (prepared ? 3 * ui_ellipsis_advance(scale, false, NULL)
                              : 0),
        prepared && presentation->shown_title_right_to_left, true, color,
        scale, presentation == NULL ? NULL : presentation->title_font, false);
}

static void draw_media_play_pause(uint16_t *pixels, int width, int height,
                                  int stride, int center_x, int center_y,
                                  bool playing)
{
    uint16_t badge = rgb565(37, 40, 43);
    uint16_t color = rgb565(228, 230, 232);
    UiRect badge_bounds = {
        center_x - UI_MEDIA_BADGE_WIDTH / 2,
        center_y - UI_MEDIA_BADGE_HEIGHT / 2,
        UI_MEDIA_BADGE_WIDTH, UI_MEDIA_BADGE_HEIGHT
    };
    /* Resolve the rim's outer fringe against the actual picture. A dark
       matte leaves a visible aliased seam outside the light outline. */
    fill_round_rect_aa_resolved(
        pixels, width, height, stride, badge_bounds,
        UI_MEDIA_BADGE_RADIUS, color, 4, rgb565(0, 0, 0), true);
    UiRect badge_fill = {
        badge_bounds.x + UI_MEDIA_BADGE_OUTLINE,
        badge_bounds.y + UI_MEDIA_BADGE_OUTLINE,
        badge_bounds.width - UI_MEDIA_BADGE_OUTLINE * 2,
        badge_bounds.height - UI_MEDIA_BADGE_OUTLINE * 2
    };
    fill_round_rect_aa_resolved(
        pixels, width, height, stride, badge_fill,
        UI_MEDIA_BADGE_RADIUS - UI_MEDIA_BADGE_OUTLINE,
        badge, 4, color, false);
    int top = center_y - UI_MEDIA_GLYPH_SIZE / 2;
    if (playing) {
        /* Two bars in the pointer's own 15px envelope, softened at the ends
           by the same sampler, so neither state looks heavier than the
           other when CROSS swaps them. */
        fill_round_rect_aa_resolved(
            pixels, width, height, stride,
            (UiRect) {center_x - 7, top, 4, UI_MEDIA_GLYPH_SIZE},
            1, color, 4, badge, false);
        fill_round_rect_aa_resolved(
            pixels, width, height, stride,
            (UiRect) {center_x + 4, top, 4, UI_MEDIA_GLYPH_SIZE},
            1, color, 4, badge, false);
        return;
    }
    /* A triangle centred on its bounding box reads as sitting left of
       centre, because its mass is not. One pixel of rightward bias is what
       that costs at this size. */
    fill_play_triangle_aa(
        pixels, width, height, stride,
        center_x - UI_MEDIA_GLYPH_SIZE / 2 + 1, top,
        UI_MEDIA_GLYPH_SIZE, color);
}

static void draw_media_buffering(uint16_t *pixels, int width, int height,
                                 int stride, int center_x, int center_y)
{
    UiRect pill = {center_x - 63, center_y - 19, 126, 38};
    /* Keep the message ground and its sampled fringe independent of the
       moving picture. The old blend changed the badge at video cadence,
       which reads as chrome shimmer during a short refill. */
    fill_round_rect_aa_resolved(
        pixels, width, height, stride, pill, 12,
        rgb565(37, 40, 43), 4, rgb565(0, 0, 0), false);
    const char *label = "Buffering...";
    int label_width = chrome_text_width_bytes(
        label, strlen(label), 2, false);
    draw_text_with_font(
        pixels, width, height, stride,
        center_x - label_width / 2, center_y - 8,
        label, strlen(label), pill.x + pill.width - 10,
        rgb565(228, 230, 232), 2, NULL, false);
}

/* The overlay's geometry, named once so the composite below and the band
   report above it cannot describe different rectangles. */
#define UI_MEDIA_TITLE_BAR_HEIGHT PSP_UI_MEDIA_TITLE_BAR_HEIGHT
#define UI_MEDIA_CONTROL_BAR_HEIGHT 78
#define UI_MEDIA_PREVIEW_TOP 48
#define UI_MEDIA_PREVIEW_HEIGHT 72
#define UI_MEDIA_PREVIEW_PANEL_MARGIN 3
#define UI_MEDIA_PREVIEW_PANEL_EXTRA 31
#define UI_MEDIA_BUFFERING_REGION_HALF_WIDTH 80

typedef struct {
    int left;
    int top;
    int right;
    int bottom;
    bool needs_backdrop;
} UiMediaRawRegion;

#define UI_MEDIA_RAW_REGION_LIMIT 6u

static int media_control_bar_height(const PspUiMediaState *media)
{
    return UI_MEDIA_CONTROL_BAR_HEIGHT + (media->presentation != NULL
        && media->presentation->chapter_count != 0 && media->duration_us != 0
        && !media->live ? 12 : 0) - media_control_offset(media);
}

unsigned psp_ui_media_track_menu_height(const PspUiMediaState *media)
{
    return media != NULL && media->presentation != NULL
        && media->presentation->queue_active
        && media->presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE
            ? PSP_UI_MEDIA_TRACK_MENU_MAX_HEIGHT : PSP_UI_MEDIA_TRACK_MENU_HEIGHT;
}

static UiRect media_track_menu_rect(const PspUiMediaState *media, int width, int height)
{
    (void) height;
    int menu_width = (int) PSP_UI_MEDIA_TRACK_MENU_WIDTH;
    if (menu_width > width - 16) menu_width = width - 16;
    return (UiRect) {
        (width - menu_width) / 2,
        48 - ((int) psp_ui_media_track_menu_height(media)
            - (int) PSP_UI_MEDIA_TRACK_MENU_HEIGHT) / 2,
        menu_width,
        (int) psp_ui_media_track_menu_height(media)
    };
}

static UiRect media_subtitle_rect(
    const PspUiMediaState *media, int width, int height)
{
    int bottom = media != NULL && media->controls_visible
        ? height - media_control_bar_height(media) - 8 : height - 18;
    bool small = media != NULL && media->presentation != NULL
        && media->presentation->subtitle_size
               == BROWSER_SUBTITLE_SIZE_SMALL;
    /* Keep the opaque ground stable while adjacent cues alternate between
       one and two rows. Resizing this rectangle at a cue boundary reads as
       black flicker against moving video on the physical panel. One-row text
       is centered in the same bounded two-row box. */
    int subtitle_height = small ? 36 : 50;
    int subtitle_width = width < 428 ? width - 24 : 404;
    return (UiRect) {(width - subtitle_width) / 2,
                     bottom - subtitle_height, subtitle_width, subtitle_height};
}

static int media_badge_center_y(
    const PspUiMediaState *media, int height)
{
    if (media != NULL && media->controls_visible
        && media->presentation != NULL
        && media->presentation->subtitle_text[0] != '\0') {
        /* The two-row caption ground grows upward from the control bar. Lift
           the transient play/buffering badge into the free picture above it
           rather than allowing the opaque caption ground to cover the lower
           edge of the badge. */
        return height / 2 - 26;
    }
    return height / 2;
}

static void ui_media_add_raw_region(
    UiMediaRawRegion *raw, size_t *count, int left, int top,
    int right, int bottom, int width, int height, bool needs_backdrop)
{
    if (raw == NULL || count == NULL || *count >= UI_MEDIA_RAW_REGION_LIMIT)
        return;
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > width) right = width;
    if (bottom > height) bottom = height;
    if (right <= left || bottom <= top) return;
    raw[*count] = (UiMediaRawRegion) {
        left, top, right, bottom, needs_backdrop
    };
    (*count)++;
}

static void ui_media_sort_unique_edges(int *edges, size_t *count)
{
    if (edges == NULL || count == NULL) return;
    for (size_t at = 1; at < *count; at++) {
        int value = edges[at];
        size_t before = at;
        while (before != 0u && edges[before - 1u] > value) {
            edges[before] = edges[before - 1u];
            before--;
        }
        edges[before] = value;
    }
    size_t unique = 0;
    for (size_t at = 0; at < *count; at++) {
        if (unique == 0u || edges[at] != edges[unique - 1u])
            edges[unique++] = edges[at];
    }
    *count = unique;
}

static bool ui_media_emit_region(
    PspUiOverlayRegion *regions, size_t *count,
    const PspUiOverlayRegion *region)
{
    if (regions == NULL || count == NULL || region == NULL) return false;
    /* Identical horizontal spans in adjacent sweep strips are one rectangle,
       so ordinary player states retain only three or four regions. */
    for (size_t at = 0; at < *count; at++) {
        PspUiOverlayRegion *previous = &regions[at];
        if (previous->left == region->left
            && previous->right == region->right
            && previous->bottom == region->top
            && previous->needs_backdrop == region->needs_backdrop) {
            previous->bottom = region->bottom;
            return true;
        }
    }
    if (*count >= PSP_UI_MEDIA_OVERLAY_REGION_LIMIT) return false;
    regions[(*count)++] = *region;
    return true;
}

static size_t ui_media_union_regions(
    const UiMediaRawRegion *raw, size_t raw_count,
    int width, int height, PspUiOverlayRegion *regions, size_t capacity)
{
    if (raw_count == 0u || regions == NULL || capacity == 0u) return 0u;
    int x_edges[UI_MEDIA_RAW_REGION_LIMIT * 2u];
    int y_edges[UI_MEDIA_RAW_REGION_LIMIT * 2u];
    size_t x_count = 0u, y_count = 0u;
    for (size_t at = 0; at < raw_count; at++) {
        x_edges[x_count++] = raw[at].left;
        x_edges[x_count++] = raw[at].right;
        y_edges[y_count++] = raw[at].top;
        y_edges[y_count++] = raw[at].bottom;
    }
    ui_media_sort_unique_edges(x_edges, &x_count);
    ui_media_sort_unique_edges(y_edges, &y_count);

    PspUiOverlayRegion exact[PSP_UI_MEDIA_OVERLAY_REGION_LIMIT];
    size_t exact_count = 0u;
    bool overflow = false;
    for (size_t y = 0; y + 1u < y_count && !overflow; y++) {
        PspUiOverlayRegion strip[UI_MEDIA_RAW_REGION_LIMIT * 2u];
        size_t strip_count = 0u;
        for (size_t x = 0; x + 1u < x_count; x++) {
            bool covered = false;
            bool needs_backdrop = false;
            for (size_t at = 0; at < raw_count; at++) {
                bool contains = raw[at].left <= x_edges[x]
                    && raw[at].right >= x_edges[x + 1u]
                    && raw[at].top <= y_edges[y]
                    && raw[at].bottom >= y_edges[y + 1u];
                if (!contains) continue;
                covered = true;
                needs_backdrop = needs_backdrop || raw[at].needs_backdrop;
            }
            if (!covered) continue;
            if (strip_count != 0u
                && strip[strip_count - 1u].right == x_edges[x]
                && strip[strip_count - 1u].needs_backdrop
                       == needs_backdrop) {
                strip[strip_count - 1u].right = x_edges[x + 1u];
            } else {
                strip[strip_count++] = (PspUiOverlayRegion) {
                    x_edges[x], y_edges[y], x_edges[x + 1u],
                    y_edges[y + 1u], needs_backdrop
                };
            }
        }
        for (size_t at = 0; at < strip_count; at++) {
            if (!ui_media_emit_region(exact, &exact_count, &strip[at])) {
                overflow = true;
                break;
            }
        }
    }
    if (overflow || exact_count > capacity) {
        /* The fixed player geometry never reaches this path. If a future
           overlay exceeds the compact union, retain correctness by importing
           one full backdrop rather than silently omitting written pixels. */
        regions[0] = (PspUiOverlayRegion) {
            0, 0, width, height, true
        };
        return 1u;
    }
    memcpy(regions, exact, exact_count * sizeof(*regions));
    return exact_count;
}

static size_t ui_media_overlay_regions(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    int width, int height, PspUiOverlayRegion *regions, size_t capacity,
    bool include_track_menu)
{
    if (media == NULL || !media->visible || regions == NULL || capacity == 0u
        || width <= 0 || height <= 0) return 0u;
    const PspUiMediaPresentation *presentation = media->presentation;
    UiMediaRawRegion raw[UI_MEDIA_RAW_REGION_LIMIT];
    size_t raw_count = 0u;
    if (media->audio_only) {
        /* The listening view paints every pixel opaquely. */
        regions[0] = (PspUiOverlayRegion) {0, 0, width, height, false};
        return 1u;
    }
    if (!media->controls_visible) {
        if (media->buffering) {
            ui_media_add_raw_region(
                raw, &raw_count,
                width / 2 - UI_MEDIA_BUFFERING_REGION_HALF_WIDTH,
                height / 2 - 19,
                width / 2 + UI_MEDIA_BUFFERING_REGION_HALF_WIDTH,
                height / 2 + 19,
                width, height, true);
        }
        if (presentation != NULL && presentation->subtitle_text[0] != '\0') {
            UiRect subtitle = media_subtitle_rect(media, width, height);
            ui_media_add_raw_region(
                raw, &raw_count, subtitle.x, subtitle.y,
                subtitle.x + subtitle.width, subtitle.y + subtitle.height,
                width, height,
                presentation->subtitle_background
                    == BROWSER_SUBTITLE_BACKGROUND_SHADOW);
        }
        return ui_media_union_regions(
            raw, raw_count, width, height, regions, capacity);
    }
    bool track_menu_open = presentation != NULL
        && presentation->track_menu_open;
    /* The chooser is modal and already carries its own opaque ground. Do not
       spend a video frame painting the title, timeline, badge, or subtitles
       behind it; on the PSP those obscured layers materially slow decoding. */
    if (track_menu_open) {
        if (include_track_menu) {
            UiRect menu = media_track_menu_rect(media, width, height);
            ui_media_add_raw_region(
                raw, &raw_count, menu.x, menu.y,
                menu.x + menu.width, menu.y + menu.height,
                width, height, false);
        }
        return ui_media_union_regions(
            raw, raw_count, width, height, regions, capacity);
    }
    ui_media_add_raw_region(
        raw, &raw_count, 0, 0, width, UI_MEDIA_TITLE_BAR_HEIGHT,
        width, height, false);
    if (media->resolving || media->failed) {
        UiRect message = media->failed
            ? media_failed_panel_rect(media, width, height)
            : (UiRect) {width / 2 - 152, height / 2 - 41, 304, 82};
        ui_media_add_raw_region(
            raw, &raw_count, message.x, message.y,
            message.x + message.width + 4,
            message.y + message.height + 5,
            width, height, true);
        if (media->resolving) {
            ui_media_add_raw_region(
                raw, &raw_count, 0,
                height - media_control_bar_height(media), width, height,
                width, height, false);
        }
        return ui_media_union_regions(
            raw, raw_count, width, height, regions, capacity);
    }
    if (media->seek_preview_active && preview != NULL
        && preview->pixels != NULL && preview->width > 0
        && preview->height > 0 && preview->stride >= preview->width) {
        int top = UI_MEDIA_PREVIEW_TOP - UI_MEDIA_PREVIEW_PANEL_MARGIN;
        ui_media_add_raw_region(
            raw, &raw_count,
            18 - UI_MEDIA_PREVIEW_PANEL_MARGIN, top,
            18 + 128 + UI_MEDIA_PREVIEW_PANEL_MARGIN,
            top + UI_MEDIA_PREVIEW_HEIGHT + UI_MEDIA_PREVIEW_PANEL_EXTRA,
            width, height, true);
    }
    int badge_center_y = media_badge_center_y(media, height);
    int half_width = media->buffering
        ? UI_MEDIA_BUFFERING_REGION_HALF_WIDTH
        : UI_MEDIA_BADGE_WIDTH / 2;
    ui_media_add_raw_region(
        raw, &raw_count, width / 2 - half_width,
        badge_center_y - UI_MEDIA_BADGE_HEIGHT / 2,
        width / 2 + half_width,
        badge_center_y - UI_MEDIA_BADGE_HEIGHT / 2
            + UI_MEDIA_BADGE_HEIGHT,
        width, height, true);
    ui_media_add_raw_region(
        raw, &raw_count, 0, height - media_control_bar_height(media),
        width, height, width, height, false);
    if (presentation != NULL && presentation->subtitle_text[0] != '\0') {
        UiRect subtitle = media_subtitle_rect(media, width, height);
        ui_media_add_raw_region(
            raw, &raw_count, subtitle.x, subtitle.y,
            subtitle.x + subtitle.width, subtitle.y + subtitle.height,
            width, height,
            presentation->subtitle_background
                == BROWSER_SUBTITLE_BACKGROUND_SHADOW);
    }
    return ui_media_union_regions(
        raw, raw_count, width, height, regions, capacity);
}

size_t psp_ui_media_overlay_regions(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    int width, int height, PspUiOverlayRegion *regions, size_t capacity)
{
    return ui_media_overlay_regions(
        media, preview, width, height, regions, capacity, true);
}

size_t psp_ui_media_overlay_regions_without_track_menu(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    int width, int height, PspUiOverlayRegion *regions, size_t capacity)
{
    return ui_media_overlay_regions(
        media, preview, width, height, regions, capacity, false);
}

static void draw_media_control_bar_ground(
    const PspUiMediaState *media, uint16_t *pixels, int width, int height, int stride)
{
    int bar_top = height - media_control_bar_height(media);
    int hint_top = height - 38 + media_control_offset(media);
    fill_rect(pixels, width, height, stride,
              (UiRect) {0, bar_top, width, hint_top - bar_top},
              PSP_THEME_CHROME_BAR, 4);
    /* The hint backdrop is the opaque bar above, never video. Blend the two
       uniform colors once, not once per pixel after an overlapping fill. */
    fill_rect(pixels, width, height, stride,
              (UiRect) {0, hint_top, width, height - hint_top},
              blend565(PSP_THEME_HINT_BAR, PSP_THEME_CHROME_BAR, 6u), 4);
}

/*
 * The buttons the main legend has no room for, small and right-aligned on
 * the time row: the D-pad's 10-second seek, Square's captions and Circle.
 * The bar keeps its height; `left` is where the time text ends.
 */
/* The immutable catalogs carry TRI as a controller token. Substitute only
   that standalone token after translation; the wording and order stay as
   authored, including for right-to-left layouts. Both are three bytes. */
static const char *media_triangle_hint(
    const char *text, char buffer[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 1u])
{
    for (const char *at = text; (at = strstr(at, "TRI")) != NULL; at += 3) {
        if ((at != text && at[-1] != ' ') || (at[3] != ' ' && at[3] != '\0')) continue;
        size_t bytes = strlen(text);
        if (bytes > TILEFINCH_UI_TRANSLATION_VALUE_BYTES) break;
        memcpy(buffer, text, bytes + 1u);
        memcpy(buffer + (at - text), UI_TRIANGLE_SYMBOL, 3u);
        return buffer;
    }
    return text;
}

static TILEFINCH_OUT_OF_LINE void draw_media_button_hint(
                                   uint16_t *pixels, int width, int height, int stride,
                                   int left, int y, const char *text, int right,
                                   uint16_t color, int scale)
{
    char hint[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 1u];
    draw_fitted_ui_text(pixels, width, height, stride, left, y,
                        media_triangle_hint(text, hint), right, color, scale, false);
}

static void draw_media_secondary_hint(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride, int left, int right, int y,
    uint16_t muted)
{
    /* Named from the video, not from the moment's enabled state, so a seek
       that rebuilds the decoder hands back exactly the bar it showed. */
    const char *parts[5];
    size_t count = 0;
    if (media->duration_us != 0 && !media->live)
        parts[count++] = tilefinch_ui_text("LEFT/RIGHT 10S");
    if (media->presentation != NULL
        && media->presentation->subtitle_track_count != 0) {
        if (count != 0) parts[count++] = "   ";
        parts[count++] = tilefinch_ui_text("\xe2\x96\xa1 CAPTIONS");
    }
    if (!media->seek_preview_active) {
        if (count != 0) parts[count++] = "   ";
        parts[count++] = tilefinch_ui_text("O CLOSE");
    }
    char legend[256];
    psp_ui_join_reading_order(legend, sizeof(legend), parts, count);
    if (legend[0] == '\0') return;
    int legend_width = chrome_text_width_bytes(
        legend, strlen(legend), 1, false);
    int x = right - legend_width;
    if (x < left + UI_LEGEND_PAIR_GAP) x = left + UI_LEGEND_PAIR_GAP;
    draw_fitted_ui_text(pixels, width, height, stride, x, y + 3, legend,
                        right, muted, 1, false);
}

/* A catalog label centred between left and right, compact if it must. */
static void draw_centered_ui_text(
    uint16_t *pixels, int width, int height, int stride, int left,
    int right, int y, const char *text, uint16_t color, int scale)
{
    int text_width = chrome_text_width_bytes(text, strlen(text), scale, false);
    if (scale > 1 && text_width > right - left) {
        scale = 1;
        text_width = chrome_text_width_bytes(text, strlen(text), 1, false);
    }
    int x = text_width >= right - left
        ? left : left + (right - left - text_width) / 2;
    draw_fitted_ui_text(pixels, width, height, stride, x, y, text, right,
                        color, scale, false);
}

void psp_image_view_overlay(const PspImageView *v, unsigned index,
                            unsigned count, uint16_t *pixels, int stride)
{
    if (!v || !v->hint_ms || !pixels || stride < 480 || !v->width) return;
    unsigned opacity = v->hint_ms >= 240 ? 3u : (v->hint_ms + 79) / 80;
    uint16_t ink = blend565(0xffffu, 0, opacity * 2u + 2u);
    int natural = v->width > v->height ? v->width : v->height;
    int longest = v->scaled_w > v->scaled_h ? v->scaled_w : v->scaled_h;
    unsigned zoom = (unsigned) (((int64_t) longest * 100 + natural / 2) / natural);
    char info[96];
    snprintf(info, sizeof(info), "%u/%u     %d x %d     %u%%", index, count,
             v->width, v->height, zoom);
    fill_rect(pixels, 480, 272, stride, (UiRect){0, 0, 480, 26}, 0, opacity);
    draw_fitted_ui_text(pixels, 480, 272, stride, 12, 6, info, 396, ink, 2, false);
    if (count > 1) {
        int left = 468 - chrome_text_width_bytes("L/R", 3, 2, false);
        draw_fitted_ui_text(pixels, 480, 272, stride, left, 6, "L/R", 468, ink, 2, false);
    }
    fill_rect(pixels, 480, 272, stride, (UiRect){0, 224, 480, 48}, 0, opacity);
    char hints[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 1u];
    draw_centered_ui_text(pixels, 480, 272, stride, 8, 472, 230,
        media_triangle_hint(tilefinch_ui_text("X FIT/1:1  □ WIDTH  TRI OPTIONS  O BACK"),
                            hints), ink, 1);
    draw_centered_ui_text(pixels, 480, 272, stride, 8, 472, 252,
        tilefinch_ui_text("UP/DOWN ZOOM  STICK PAN  SELECT ROTATE"), ink, 1);
    if (v->scaled_w <= 480 && v->scaled_h <= 272) return;
    /* The outline is in display orientation, like the stick's axes. */
    int w = 1 + (int) (72LL * v->scaled_w / longest);
    int h = 1 + (int) (72LL * v->scaled_h / longest);
    int x = 466 - w, y = 210 - h;
    int vw = v->scaled_w > 480 ? 1 + 480 * (w - 1) / v->scaled_w : w;
    int vh = v->scaled_h > 272 ? 1 + 272 * (h - 1) / v->scaled_h : h;
    fill_rect(pixels, 480, 272, stride, (UiRect){x-3, y-3, w+6, h+6}, 0, opacity);
    outline_rect(pixels, 480, 272, stride, (UiRect){x-1, y-1, w+2, h+2},
                 blend565(ink, 0, 4), 1);
    x += (int) ((int64_t) v->x * w / v->scaled_w);
    y += (int) ((int64_t) v->y * h / v->scaled_h);
    outline_rect(pixels, 480, 272, stride, (UiRect){x, y, vw, vh}, ink, 1);
}

/* Author or network text (a station description, a host), centred and
   ellipsized inside its row; drawn with the title's face so it can carry
   the station's own script. */
static void draw_centered_author_text(
    const PspUiMediaState *media, uint16_t *pixels, int width, int height,
    int stride, int left, int right, int y, const char *text,
    uint16_t color)
{
    if (text == NULL || text[0] == '\0') return;
    int text_width = chrome_text_width_bytes(text, strlen(text), 1, false);
    bool fits = text_width <= right - left;
    int x = fits ? left + (right - left - text_width) / 2 : left;
    /* The painter reserves room for an ellipsis while text remains; text
       that fits must not lose its last characters to that reserve. */
    draw_text_with_font(
        pixels, width, height, stride, x, y, text,
        PSP_UI_MEDIA_AUDIO_TEXT_CAPACITY,
        fits ? x + text_width + 3 * ui_ellipsis_advance(1, false, NULL)
             : right,
        color, 1,
        media->presentation == NULL ? NULL : media->presentation->title_font,
        false);
}

/* The listening state under the badge: what the listener hears now. */
static const char *media_audio_state_key(const PspUiMediaState *media)
{
    if (media->reconnecting) return "Reconnecting...";
    if (media->buffering) return "Buffering...";
    if (media->ended) return "Finished";
    return media->playing ? "Playing" : "Playback paused";
}

/*
 * Audio-only media's body: no picture, so the space between the title and
 * control bars becomes a listening card -- the play/pause badge, the state
 * in words, the station's description and where the audio comes from, with
 * a marker when it arrives unencrypted. Every row is bounded to the panel
 * and ellipsized; nothing depends on the listening time.
 */
/* Cold beside the video overlay: kept out of the hot compositor. */
static __attribute__((noinline)) void draw_media_audio_body(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride)
{
    const PspUiMediaPresentation *p = media->presentation;
    int top = UI_MEDIA_TITLE_BAR_HEIGHT;
    int bottom = height - media_control_bar_height(media);
    int middle = (top + bottom) / 2;
    int left = 24, right = width - 24;
    draw_media_play_pause(pixels, width, height, stride, width / 2,
                          middle - 38, media->playing && !media->ended);
    draw_centered_ui_text(
        pixels, width, height, stride, left, right, middle - 8,
        tilefinch_ui_text(media_audio_state_key(media)),
        media->reconnecting ? PSP_THEME_WARN : PSP_THEME_TEXT, 2);
    bool detail = p != NULL && p->audio_detail[0] != '\0';
    if (detail)
        draw_centered_author_text(
            media, pixels, width, height, stride, left, right, middle + 18,
            p->audio_detail, PSP_THEME_TEXT_MUTED);
    if (p == NULL || (p->audio_source[0] == '\0' && !p->audio_unencrypted))
        return;
    /* The source row: host, then the marker as a small chip. The chip is
       never shortened; a long host gives way to it. */
    int y = middle + (detail ? 38 : 18);
    const char *marker = tilefinch_ui_text("Not encrypted");
    int chip_width = p->audio_unencrypted
        ? chrome_text_width_bytes(marker, strlen(marker), 1, false) + 12 : 0;
    if (chip_width > right - left) chip_width = right - left;
    int gap = p->audio_source[0] != '\0' && chip_width != 0 ? 8 : 0;
    /* The host gives way at its start, so its registrable end shows. */
    int host_room = right - left - chip_width - gap;
    char host[UI_HOST_SHOWN_BYTES];
    UiHostFit fit = {host_room, 1, false, sizeof(host)};
    int host_width = ui_host_fit_text(p->audio_source, &fit, host);
    bool host_fits = host_width >= 0;
    if (!host_fits) {
        copy_string(host, sizeof(host), "...");
        host_width = host_room;
    }
    int x = left + (right - left - host_width - gap - chip_width) / 2;
    if (p->audio_source[0] != '\0')
        draw_text_with_font(
            pixels, width, height, stride, x, y, host, sizeof(host),
            x + host_width
                + (host_fits ? 3 * ui_ellipsis_advance(1, false, NULL) : 0),
            PSP_THEME_TEXT_MUTED, 1, NULL, false);
    if (chip_width == 0) return;
    UiRect chip = {x + host_width + gap, y - 2, chip_width, 16};
    fill_round_rect(pixels, width, height, stride, chip,
                    PSP_THEME_RADIUS_CHIP, PSP_THEME_SURFACE, 4);
    draw_fitted_ui_text(pixels, width, height, stride, chip.x + 6, y,
                        marker, chip.x + chip.width - 6, PSP_THEME_WARN, 1,
                        false);
}

/*
 * Audio without a timeline -- a live station, or a file of unknown length
 * that cannot seek: no scrubber that would promise seeking. The time row
 * names LIVE and counts listening time; the hint names only what works.
 */
/* Cold beside the video overlay: kept out of the hot compositor. */
static __attribute__((noinline)) void draw_media_audio_bar(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride, bool tracks_available)
{
    int offset = media_control_offset(media);
    int left = 24, right = width - 24, y = height - 53 + offset;
    int x = left;
    if (media->live) {
        const char *live = tilefinch_ui_text("LIVE");
        int live_width = chrome_text_width_bytes(live, strlen(live), 1, true);
        UiRect chip = {x, y - 1, live_width + 12, 18};
        fill_round_rect(pixels, width, height, stride, chip,
                        PSP_THEME_RADIUS_CHIP, PSP_THEME_ACCENT, 4);
        draw_fitted_ui_text(pixels, width, height, stride, chip.x + 6,
                            y + 2, live, chip.x + chip.width - 6,
                            PSP_THEME_ON_ACCENT, 1, true);
        x = chip.x + chip.width + 10;
    }
    char elapsed[24];
    media_format_time(media->current_time_us, elapsed, sizeof(elapsed));
    int time_end = draw_fitted_ui_text(
        pixels, width, height, stride, x, y, elapsed, right,
        PSP_THEME_TEXT, 2, false);
    draw_media_secondary_hint(media, pixels, width, height, stride,
                              time_end, right, y, PSP_THEME_TEXT_MUTED);
    draw_media_button_hint(pixels, width, height, stride, left, height - 31 + offset,
              tilefinch_ui_text(tracks_available
                  ? (media->playing ? "X PAUSE  TRI TRACKS"
                                    : "X PLAY  TRI TRACKS")
                  : (media->playing ? "X PAUSE" : "X PLAY")),
              right, PSP_THEME_TEXT_MUTED, width < 360 ? 1 : 2);
}

static void draw_media_control_bar(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride)
{
    uint16_t text = PSP_THEME_TEXT;
    uint16_t muted = PSP_THEME_TEXT_MUTED;
    uint16_t accent = PSP_THEME_ACCENT;
    bool tracks_available = media->presentation != NULL
        && (media->presentation->audio_track_count != 0
            || media->presentation->subtitle_track_count != 0
            || media_menu_count(media, 2u) != 0 || media->presentation->queue_active);
    draw_media_control_bar_ground(media, pixels, width, height, stride);
    if (media->audio_only && (media->live || media->duration_us == 0)
        && !media->seek_preview_active) {
        draw_media_audio_bar(media, pixels, width, height, stride,
                             tracks_available);
        return;
    }
    int offset = media_control_offset(media);
    int left = 24, right = width - 24, track_y = height - 69 + offset;
    fill_round_rect(pixels, width, height, stride,
                    (UiRect) {left, track_y, right - left, 4}, 2,
                    PSP_THEME_TEXT_FAINT, 4);
    if (media->live) {
        /* A rolling window has no stable zero or duration. Keep the familiar
           control surface but make its timeline explicitly non-seekable. */
        fill_round_rect(pixels, width, height, stride,
                        (UiRect) {right - 26, track_y, 26, 4}, 2,
                        accent, 4);
        fill_round_rect(pixels, width, height, stride,
                        (UiRect) {right - 5, track_y - 3, 10, 10}, 5,
                        PSP_THEME_ACCENT_HI, 4);
        int live_end = draw_fitted_ui_text(
            pixels, width, height, stride, left, height - 53 + offset,
            tilefinch_ui_text("LIVE"), right, text, 2, false);
        draw_media_secondary_hint(media, pixels, width, height, stride,
                                  live_end, right, height - 53 + offset,
                                  muted);
        draw_media_button_hint(pixels, width, height, stride, left, height - 31 + offset,
                  tilefinch_ui_text(tracks_available
                      ? (media->playing
                          ? "X PAUSE  TRI TRACKS"
                          : "X PLAY  TRI TRACKS")
                      : (media->playing ? "X PAUSE" : "X PLAY")),
                  right, muted, width < 360 ? 1 : 2);
        if (media_rotation_hint(media))
            draw_fitted_ui_text(pixels, width, height, stride, left, height - 13,
                      tilefinch_ui_text("SELECT ROTATE"), right, muted, 1, false);
        return;
    }
    if (media->duration_us != 0 && media->buffered_visual_pixel != 0u) {
        int buffered_width = (int) (
            (unsigned) media->buffered_visual_pixel
                * (unsigned) (right - left)
            / UI_MEDIA_TIMELINE_PIXELS);
        if (buffered_width > 0)
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {left, track_y, buffered_width, 4},
                2, muted, 4);
    }
    int filled = (int) (
        (unsigned) media->timeline_visual_pixel
            * (unsigned) (right - left)
        / UI_MEDIA_TIMELINE_PIXELS);
    uint64_t display_time = media->seek_preview_active
        ? media->seek_preview_time_us : media->current_time_us;
    if (filled > 0) {
        fill_round_rect(pixels, width, height, stride,
                        (UiRect) {left, track_y, filled, 4},
                        2, accent, 4);
    }
    if (media->presentation != NULL && media->duration_us != 0) {
        const PspUiMediaPresentation *p = media->presentation;
        for (unsigned at = 0; at < p->chapter_count; at++) {
            uint64_t time = (uint64_t) p->chapters[at].seconds * 1000000u;
            if (time >= media->duration_us) break;
            int x = left + (int) ((unsigned) media_timeline_pixel(time, media->duration_us)
                * (unsigned) (right - left) / UI_MEDIA_TIMELINE_PIXELS);
            fill_rect(pixels, width, height, stride,
                (UiRect) {x - 1, track_y - 2, 2, 8}, muted, 4);
        }
        int chapter = media_current_chapter(media);
        if (chapter >= 0)
            draw_media_row_text(pixels, width, height, stride, left, height - 85 + offset,
                p->chapters[chapter].title, MEDIA_CHAPTER_TITLE_CAPACITY - 1u,
                right, text, p->title_font);
    }
    fill_round_rect(pixels, width, height, stride,
                    (UiRect) {left + filled - 4, track_y - 3, 10, 10},
                    5, PSP_THEME_ACCENT_HI, 4);
    char current[24], duration[24], legend[64];
    media_format_time(display_time, current, sizeof(current));
    media_format_time(media->duration_us, duration, sizeof(duration));
    /* The times read left to right, as one piece. */
    char times[48];
    snprintf(times, sizeof(times), "%s / %s", current, duration);
    const char *pieces[] = {
        media->seek_preview_active ? tilefinch_ui_text("SEEK") : NULL,
        media->seek_preview_active ? " " : NULL, times
    };
    psp_ui_join_reading_order(legend, sizeof(legend), pieces, 3u);
    int time_end = draw_fitted_ui_text(
        pixels, width, height, stride, left, height - 53 + offset,
        legend, right, text, 2, false);
    draw_media_secondary_hint(media, pixels, width, height, stride,
                              time_end, right, height - 53 + offset, muted);
    draw_media_button_hint(pixels, width, height, stride, left, height - 31 + offset,
              tilefinch_ui_text(media->seek_preview_active
                  ? "X GO   O CANCEL"
                  : media->presentation != NULL && media->presentation->queue_active
                      ? (media->playing ? "X PAUSE  TRI QUEUE  L/R VIDEO" : "X PLAY  TRI QUEUE  L/R VIDEO")
                  : tracks_available
                      ? (media->playing
                          ? "X PAUSE  TRI MENU  L/R SEEK"
                          : "X PLAY  TRI MENU  L/R SEEK")
                      : (media->playing
                          ? "STICK/L/R SEEK  X PAUSE"
                          : "STICK/L/R SEEK  X PLAY")),
              right, muted, width < 360 ? 1 : 2);
    if (media_rotation_hint(media))
        draw_fitted_ui_text(pixels, width, height, stride, left, height - 13,
                  tilefinch_ui_text("SELECT ROTATE"), right, muted, 1, false);
}

static void draw_media_subtitle(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride)
{
    if (media == NULL || media->presentation == NULL
        || media->presentation->subtitle_text[0] == '\0') return;
    const PspUiMediaPresentation *presentation = media->presentation;
    UiRect box = media_subtitle_rect(media, width, height);
    int scale = presentation->subtitle_size == BROWSER_SUBTITLE_SIZE_SMALL
        ? 1 : 2;
    char lines[2][PSP_UI_MEDIA_SUBTITLE_TEXT_CAPACITY] = {{0}};
    const char *text = presentation->subtitle_text;
    size_t bytes = strlen(text);
    size_t at = 0, last_break = SIZE_MAX, after_break = 0;
    int line_width = 0;
    int maximum_width = box.width - 20;
    while (at < bytes) {
        unsigned codepoint = 0;
        size_t used = ui_text_next_glyph(text + at, bytes - at, &codepoint, NULL);
        if (used == 0) break;
        int advance = chrome_glyph_advance(codepoint, scale, false);
        if (codepoint == '\n') {
            last_break = at;
            after_break = at + used;
            break;
        }
        if (line_width > maximum_width - advance) break;
        if (codepoint == ' ' || codepoint == '\t') {
            last_break = at;
            after_break = at + used;
        }
        line_width += advance;
        at += used;
    }
    size_t first_bytes = bytes;
    size_t second_at = bytes;
    if (at < bytes) {
        if (last_break != SIZE_MAX) {
            first_bytes = last_break;
            second_at = after_break;
        } else if (at != 0) {
            first_bytes = at;
            second_at = at;
        } else {
            unsigned ignored = 0;
            size_t used = font_utf8_next(text, bytes, &ignored);
            first_bytes = used;
            second_at = used;
        }
        while (second_at < bytes
               && (text[second_at] == ' ' || text[second_at] == '\t'
                   || text[second_at] == '\n' || text[second_at] == '\r'))
            second_at++;
    }
    if (first_bytes >= sizeof(lines[0])) first_bytes = sizeof(lines[0]) - 1u;
    memcpy(lines[0], text, first_bytes);
    lines[0][first_bytes] = '\0';
    size_t second_bytes = bytes - second_at;
    if (second_bytes >= sizeof(lines[1]))
        second_bytes = sizeof(lines[1]) - 1u;
    memcpy(lines[1], text + second_at, second_bytes);
    lines[1][second_bytes] = '\0';
    unsigned line_count = lines[1][0] == '\0' ? 1u : 2u;
    int line_step = scale == 1 ? 14 : 20;
    int text_height = (int) line_count * line_step;
    int text_y = box.y + (box.height - text_height) / 2;
    if (presentation->subtitle_background
            == BROWSER_SUBTITLE_BACKGROUND_BOX) {
        /* An opaque ground avoids importing the moving 8888 picture for
           every captioned frame. */
        fill_rect(pixels, width, height, stride, box,
                  PSP_THEME_CHROME_BAR, 4);
    }
    for (unsigned line = 0; line < line_count; line++) {
        int y = text_y + (int) line * line_step;
        int x = box.x + 10;
        int row_width = chrome_text_width_bytes(
            lines[line], SIZE_MAX, scale, false);
        /* A row of right-to-left text starts at the box's right edge. */
        if (presentation->subtitle_right_to_left && row_width < maximum_width)
            x += maximum_width - row_width;
        /* A row that fits needs no room kept for an ellipsis. */
        int row_limit = box.x + box.width - 10;
        if (row_width <= maximum_width)
            row_limit += 3 * ui_ellipsis_advance(scale, false, NULL);
        if (presentation->subtitle_background
                == BROWSER_SUBTITLE_BACKGROUND_SHADOW) {
            draw_text_with_font(
                pixels, width, height, stride, x + 1, y + 1,
                lines[line], 96, row_limit + 1,
                rgb565(0, 0, 0), scale, NULL, false);
        }
        draw_text_with_font(
            pixels, width, height, stride, x, y,
            lines[line], 96, row_limit,
            PSP_THEME_TEXT, scale, NULL, false);
    }
}

static int ui_visual_advance(unsigned codepoint, int scale,
                             const FontFace *font, bool bold)
{
    if (font_codepoint_default_ignorable(codepoint)) return 0;
    const FontGlyph *glyph = chrome_font_glyph(codepoint, scale, bold, NULL);
    if (glyph == NULL && font != NULL)
        glyph = preferred_face_glyph(font, codepoint, scale);
    if (glyph == NULL) return chrome_glyph_advance(codepoint, scale, bold);
    return glyph->advance > 0 ? glyph->advance : 0;
}

/* Where the row starting at unit `at` ends, and where the next row starts. A
   row is limited by width and by the bytes its display form takes, as Arabic's
   presentation forms are longer than the letters they replace, and never
   leaves a mark or a ligature's absorbed letter for the next row. */
static size_t ui_visual_row_end(
    const TextBidiUnit *units, size_t count, size_t at, int maximum_width,
    int scale, const FontFace *font, bool bold, size_t maximum_bytes,
    size_t *next)
{
    size_t last_break = SIZE_MAX;
    int line_width = 0;
    size_t line_bytes = 0;
    for (size_t cursor = at; cursor < count; cursor++) {
        uint32_t codepoint = units[cursor].shaped_codepoint;
        if (codepoint == '\n') {
            *next = cursor + 1u;
            return cursor;
        }
        unsigned char bytes[4];
        size_t size = tilefinch_utf8_encode(codepoint, bytes);
        int advance = ui_visual_advance(codepoint, scale, font, bold);
        if (cursor != at
            && (line_width > maximum_width - advance
                || size > maximum_bytes - line_bytes
                || cursor - at >= TEXT_BIDI_LINE_UNIT_LIMIT)) {
            if (last_break != SIZE_MAX) {
                *next = last_break + 1u;
                return last_break;
            }
            while (cursor > at + 1u && units[cursor].cluster_extender) cursor--;
            *next = cursor;
            return cursor;
        }
        if (size > maximum_bytes - line_bytes) break;
        if (codepoint == ' ' || codepoint == '\t') last_break = cursor;
        line_width += advance;
        line_bytes += size;
    }
    *next = count;
    return count;
}

static bool ui_visual_text(Budget *budget, const char *text, int maximum_width,
                           int scale, const FontFace *font, bool bold,
                           unsigned rows, char *output, size_t capacity,
                           bool *right_to_left)
{
    if (budget == NULL || text == NULL || output == NULL || capacity < 8u
        || rows == 0 || !text_bidi_maybe_needed(text, strlen(text)))
        return false;
    TextBidiStatus status;
    TextBidiParagraph *paragraph = text_bidi_paragraph_create(
        budget, text, strlen(text), TEXT_BIDI_BASE_AUTO_LTR, &status);
    if (paragraph == NULL) return false;
    const TextBidiUnit *units = text_bidi_paragraph_units(paragraph);
    size_t count = text_bidi_paragraph_count(paragraph);
    int dots = 3 * ui_ellipsis_advance(scale, bold, NULL);
    bool leftward = (text_bidi_paragraph_level(paragraph) & 1u) != 0;
    size_t used = 0, at = 0;
    bool okay = true;
    /* Three dots and the terminator always have room. */
    size_t limit = capacity - 4u;
    for (unsigned row = 0; okay && row < rows && at < count; row++) {
        bool last = row + 1u == rows;
        size_t next = count;
        if (row != 0u) {
            if (used >= limit) break;
            output[used++] = '\n';
        }
        /* The last row keeps room for its ellipsis, on the side text ends. */
        size_t end = ui_visual_row_end(
            units, count, at, last ? maximum_width - dots : maximum_width,
            scale, font, bold, limit - used, &next);
        bool cut = last && next < count;
        if (cut && leftward) {
            memcpy(output + used, "...", 3u);
            used += 3u;
        }
        okay = end == at
            || text_bidi_line_append_utf8(
                paragraph, at, end - at, output, capacity - 4u + (cut ? 3u : 0u),
                &used);
        if (cut && !leftward) {
            memcpy(output + used, "...", 3u);
            used += 3u;
        }
        at = next;
    }
    if (okay) {
        output[used] = '\0';
        if (right_to_left != NULL) *right_to_left = leftward;
    }
    text_bidi_paragraph_destroy(paragraph);
    return okay;
}

bool psp_ui_visual_text(Budget *budget, const char *text, int maximum_width,
                        int scale, const FontFace *font, unsigned rows,
                        char *output, size_t capacity, bool *right_to_left)
{
    return ui_visual_text(budget, text, maximum_width, scale, font, false,
                          rows, output, capacity, right_to_left);
}

/*
 * Rows of page text already put in display order, keyed by everything the cut
 * depends on. A surface draws the same titles every frame it is up, and HOME,
 * the busiest, shows ten.
 */
enum { UI_PAGE_TEXT_SLOTS = 12 };
typedef struct {
    uint32_t hash;
    int width;
    int scale;
    bool bold;
    bool valid;
    bool right_to_left;
    bool file_name;
    const FontFace *font;
    const FontFace *face;
    uint64_t glyphs;
    uint32_t font_epoch;
    char source[UI_PAGE_TEXT_BYTES];
    char shown[UI_PAGE_TEXT_BYTES];
} UiPageTextRow;
static UiPageTextRow ui_page_text_rows[UI_PAGE_TEXT_SLOTS];
static unsigned ui_page_text_next;
/* The owner thread's Budget, charged for the bidi scratch of one cut
   (about 12 KiB plus 20 bytes per code point, returned before the call
   ends) so it counts against the app ceiling like any other allocation.
   Unset, page text in chrome draws as stored (logical order). */
static Budget *ui_page_text_budget;

void psp_ui_set_text_budget(Budget *budget)
{
    ui_page_text_budget = budget;
}

/* Where a file name's extension starts: its last dot, when one to five ASCII
   letters or digits follow it and the stem before it is not empty. */
static size_t ui_file_extension_at(const char *name, size_t length)
{
    const char *dot = strrchr(name, '.');
    if (dot == NULL || dot == name) return SIZE_MAX;
    size_t at = (size_t) (dot - name), letters = length - at - 1u;
    if (letters == 0u || letters > 5u) return SIZE_MAX;
    for (size_t index = at + 1u; index < length; index++) {
        unsigned char c = (unsigned char) name[index];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z')
              || (c >= 'A' && c <= 'Z'))) return SIZE_MAX;
    }
    return at;
}

/* How wide TEXT draws in display order, which is left in output (a copy
   when TEXT needs no reordering); -1 when it could not be ordered. */
static int ui_display_width(Budget *budget, const char *text, int scale,
                            const FontFace *font, bool bold, char *output,
                            size_t capacity, bool *right_to_left)
{
    size_t length = strlen(text);
    *right_to_left = false;
    if (text_bidi_maybe_needed(text, length)) {
        if (!ui_visual_text(budget, text, INT_MAX / 4, scale, font, bold, 1u,
                            output, capacity, right_to_left)) return -1;
    } else {
        if (length >= capacity) return -1;
        memcpy(output, text, length + 1u);
    }
    return ui_text_drawn_width(output, UI_PAGE_TEXT_BYTES, 0, INT_MAX / 4,
                               scale, font, bold);
}

/*
 * A file name wider than maximum_width, in display order: the longest start
 * of its stem that fits, three dots, then its extension ("a-long-na....mp4";
 * a right-to-left stem keeps its start on the right and the extension
 * stands at the left end, where the paragraph ends). False when the name
 * fits, has no extension, or not even the dots and the extension fit.
 */
static bool ui_file_name_cut(Budget *budget, const char *name,
                             int maximum_width, int scale,
                             const FontFace *font, bool bold, char *output,
                             size_t capacity, bool *right_to_left)
{
    size_t length = strlen(name);
    size_t extension = ui_file_extension_at(name, length);
    /* Only the chrome's owner gets here (ui_page_text_shown), so its
       scratch need not sit on a painter's small stack. */
    static char candidate[UI_PAGE_TEXT_BYTES], shown[UI_PAGE_TEXT_BYTES];
    static uint8_t ends[UI_PAGE_TEXT_BYTES];
    if (extension == SIZE_MAX || length >= sizeof(candidate)) return false;
    bool direction = false;
    int whole = ui_display_width(budget, name, scale, font, bold, shown,
                                 sizeof(shown), &direction);
    if (whole >= 0 && whole <= maximum_width) return false;
    /* Glyph (cluster) boundaries inside the stem, so a cut never splits a
       character or a conjunct. */
    size_t boundaries = 0;
    for (size_t at = 0; at < extension;) {
        unsigned codepoint = 0;
        size_t used = ui_text_next_glyph(name + at, extension - at,
                                         &codepoint, NULL);
        if (used == 0u) break;
        at += used;
        ends[boundaries++] = (uint8_t) at;
    }
    /* The most boundaries kept with the result still fitting; a shorter
       stem is never wider, so the search halves. */
    size_t low = 0, high = boundaries;
    bool found = false;
    while (low <= high) {
        size_t middle = low + (high - low) / 2u;
        size_t stem = middle == 0u ? 0u : ends[middle - 1u];
        /* A space before the dots would read as the end of the name. */
        while (stem > 0u && name[stem - 1u] == ' ') stem--;
        int written = snprintf(candidate, sizeof(candidate), "%.*s...%s",
                               (int) stem, name, name + extension);
        int drawn = written > 0 && (size_t) written < sizeof(candidate)
            ? ui_display_width(budget, candidate, scale, font, bold, shown,
                               sizeof(shown), &direction)
            : -1;
        if (drawn >= 0 && drawn <= maximum_width
            && strlen(shown) < capacity) {
            found = true;
            *right_to_left = direction;
            memcpy(output, shown, strlen(shown) + 1u);
            low = middle + 1u;
        } else {
            if (middle == 0u) break;
            high = middle - 1u;
        }
    }
    return found;
}

static const char *ui_page_text_visual(const char *text, int maximum_width,
                                       int scale, const FontFace *font,
                                       bool bold, bool *right_to_left)
{
    return ui_page_text_shown(text, maximum_width, scale, font, bold, false,
                              right_to_left);
}

static const char *ui_page_text_shown(const char *text, int maximum_width,
                                      int scale, const FontFace *font,
                                      bool bold, bool file_name,
                                      bool *right_to_left)
{
    *right_to_left = false;
    if (text == NULL || maximum_width <= 0) return text;
    size_t length = strlen(text);
    bool reorder = text_bidi_maybe_needed(text, length);
    /* A left-to-right file name that fits, or has no extension to keep,
       draws as stored, as other left-to-right text does. */
    if (!reorder
        && (!file_name || ui_file_extension_at(text, length) == SIZE_MAX
            || ui_text_drawn_width(text, UI_PAGE_TEXT_BYTES, 0, INT_MAX / 4,
                                   scale, font, bold) <= maximum_width))
        return text;
    uint32_t hash = 2166136261u;
    for (const unsigned char *at = (const unsigned char *) text; *at; at++)
        hash = (hash ^ *at) * 16777619u;
    const FontFace *face = chrome_font_cache.faces[bold ? 1u : 0u];
    uint64_t glyphs = font_optional_glyph_generation();
    for (unsigned at = 0; at < UI_PAGE_TEXT_SLOTS; at++) {
        const UiPageTextRow *row = &ui_page_text_rows[at];
        if (row->valid && row->hash == hash && row->width == maximum_width
            && row->scale == scale && row->bold == bold && row->font == font
            && row->face == face && row->glyphs == glyphs
            && row->font_epoch == chrome_font_epoch
            && row->file_name == file_name
            && strcmp(row->source, text) == 0) {
            *right_to_left = row->right_to_left;
            return row->shown;
        }
    }
    /* Only the thread that owns the chrome may allocate here, as for a
       glyph load; another draws the text as stored until the owner has. */
    if (!chrome_glyph_load_allowed() || ui_page_text_budget == NULL)
        return text;
    UiPageTextRow *row = &ui_page_text_rows[ui_page_text_next];
    ui_page_text_next = (ui_page_text_next + 1u) % UI_PAGE_TEXT_SLOTS;
    row->valid = false;
    uint32_t unsettled = chrome_glyph_unsettled_generation;
    bool cut = file_name
        && ui_file_name_cut(ui_page_text_budget, text, maximum_width, scale,
                            font, bold, row->shown, sizeof(row->shown),
                            &row->right_to_left);
    if (!cut && (!reorder
                 || !ui_visual_text(ui_page_text_budget, text, maximum_width,
                                    scale, font, bold, 1u, row->shown,
                                    sizeof(row->shown), &row->right_to_left)))
        return text;
    *right_to_left = row->right_to_left;
    row->file_name = file_name;
    row->hash = hash;
    row->width = maximum_width;
    row->scale = scale;
    row->bold = bold;
    row->font = font;
    row->face = face;
    row->glyphs = glyphs;
    row->font_epoch = chrome_font_epoch;
    /* Longer inputs still draw, but cannot be identified exactly in the
       fixed source slot. Pending metrics are retried on the next frame. */
    if (length < sizeof(row->source)
        && unsettled == chrome_glyph_unsettled_generation) {
        memcpy(row->source, text, length + 1u);
        row->valid = true;
    }
    return row->shown;
}

void psp_ui_page_dialog_prepare(
    Budget *budget, PspUiPageDialogView *view,
    char message[PSP_UI_PAGE_DIALOG_SHOWN_MESSAGE_BYTES],
    char value[PSP_UI_PAGE_DIALOG_SHOWN_VALUE_BYTES])
{
    /* The dialog box's text width, at the chrome's small scale. */
    enum { WIDTH = 480 - 64 - 24, FIELD_WIDTH = WIDTH - 10, ROWS = 10 };
    if (budget == NULL || view == NULL) return;
    view->right_to_left = false;
    if (view->value != NULL
        && psp_ui_visual_text(budget, view->value, FIELD_WIDTH, 1, NULL, 1u,
                              value, PSP_UI_PAGE_DIALOG_SHOWN_VALUE_BYTES, NULL))
        view->value = value;
    const char *source = view->message;
    if (source == NULL || !text_bidi_maybe_needed(source, strlen(source))) return;
    size_t used = 0;
    unsigned rows = 0;
    bool any = false, right_to_left = false, first = true;
    char piece[PAGE_DIALOG_MESSAGE_BYTES];
    char shown[PSP_UI_PAGE_DIALOG_SHOWN_MESSAGE_BYTES];
    /* A line break the page wrote is a new paragraph. */
    while (rows < ROWS) {
        size_t length = strcspn(source, "\n");
        if (length >= sizeof(piece)) length = sizeof(piece) - 1u;
        memcpy(piece, source, length);
        piece[length] = '\0';
        bool leftward = false;
        size_t room = PSP_UI_PAGE_DIALOG_SHOWN_MESSAGE_BYTES - used;
        if (room < 16u) break;
        if (psp_ui_visual_text(budget, piece, WIDTH, 1, NULL, ROWS - rows,
                               shown, room - 2u, &leftward)) {
            any = true;
        } else {
            /* Plain text: keep it, and let the painter wrap it. */
            snprintf(shown, room - 2u, "%s", piece);
        }
        if (first) right_to_left = leftward;
        first = false;
        size_t added = strlen(shown);
        memcpy(message + used, shown, added);
        used += added;
        for (size_t at = 0; at < added; at++) rows += shown[at] == '\n';
        rows++;
        source += length;
        if (*source != '\n') break;
        source++;
        message[used++] = '\n';
    }
    message[used] = '\0';
    if (!any) return;
    view->message = message;
    view->right_to_left = right_to_left;
}

const char *psp_ui_media_shown_title(PspUiMediaState *media, Budget *budget,
                                     const char *source)
{
    if (media == NULL || media->presentation == NULL || source == NULL
        || !text_bidi_maybe_needed(source, strlen(source))) return source;
    PspUiMediaPresentation *p = media->presentation;
    uint32_t hash = 2166136261u;
    for (const unsigned char *at = (const unsigned char *) source; *at; at++)
        hash = (hash ^ *at) * 16777619u;
    uint64_t glyphs = font_optional_glyph_generation();
    if (p->shown_title[0] != '\0' && p->shown_title_hash == hash
        && p->shown_title_glyphs == glyphs) return p->shown_title;
    /* The painter's own bounds: from x=14 to the bar's clock, at scale 2.
       Shaped aside, then stored under the fence. */
    char shown[sizeof(p->shown_title)];
    bool right_to_left = false;
    bool prepared = psp_ui_visual_text(budget, source, 480 - 46 - 14, 2,
                                       p->title_font, 1u, shown,
                                       sizeof(shown), &right_to_left);
    p->shown_title_hash = hash;
    p->shown_title_glyphs = glyphs;
    if (prepared || p->shown_title[0] != '\0') {
        bool held = psp_ui_media_fence_acquire(media);
        if (prepared) memcpy(p->shown_title, shown, strlen(shown) + 1u);
        else p->shown_title[0] = '\0';
        p->shown_title_right_to_left = prepared && right_to_left;
        psp_ui_media_fence_release(media, held);
    }
    return prepared ? p->shown_title : source;
}

void psp_ui_media_prepare_row_text(PspUiMediaState *media, Budget *budget,
                                   char *text, size_t capacity)
{
    char shown[128];
    if (media == NULL || text == NULL || capacity > sizeof(shown)
        || capacity < 16u) return;
    /* Ordered and shaped only: wide enough that only the capacity, never
       the width, cuts it (draw_media_row_text cuts it when drawn). */
    bool right_to_left = false;
    size_t mark = sizeof(ui_row_right_to_left_mark) - 1u;
    if (!psp_ui_visual_text(
            budget, text, INT_MAX / 4, 1,
            media->presentation == NULL ? NULL : media->presentation->title_font,
            1u, shown + mark, capacity - mark, &right_to_left)) return;
    memcpy(shown, ui_row_right_to_left_mark, mark);
    const char *row = right_to_left ? shown : shown + mark;
    memcpy(text, row, strlen(row) + 1u);
}

void psp_ui_media_set_subtitle_bidi(PspUiMediaState *media, Budget *budget,
                                    const char *text)
{
    if (media == NULL || media->presentation == NULL) return;
    PspUiMediaPresentation *presentation = media->presentation;
    /* Shaped aside, then stored under the fence: the cue as it is when it
       needs no reordering or cannot be prepared. */
    char rows[PSP_UI_MEDIA_SUBTITLE_TEXT_CAPACITY];
    int scale = presentation->subtitle_size == BROWSER_SUBTITLE_SIZE_SMALL
        ? 1 : 2;
    bool right_to_left = false;
    bool prepared = psp_ui_visual_text(
        budget, text, media_subtitle_rect(media, 480, 272).width - 20,
        scale, NULL, 2u, rows, sizeof(rows), &right_to_left);
    bool held = psp_ui_media_fence_acquire(media);
    if (prepared) {
        memcpy(presentation->subtitle_text, rows, strlen(rows) + 1u);
        presentation->subtitle_right_to_left = right_to_left;
    } else {
        copy_string(presentation->subtitle_text,
                    sizeof(presentation->subtitle_text),
                    text == NULL ? "" : text);
        presentation->subtitle_right_to_left = false;
    }
    psp_ui_media_fence_release(media, held);
}

static TILEFINCH_OUT_OF_LINE void draw_media_queue_row(
    const PspUiMediaPresentation *p, unsigned at, uint16_t *pixels,
    int width, int height, int stride, UiRect box)
{
    char number[20];
    int y = box.y + UI_MEDIA_QUEUE_ROW_TEXT_TOP
        + ((int) at - 1) * UI_MEDIA_QUEUE_ROW_STRIDE;
    bool focused = p->track_menu_selection == at + PSP_UI_MEDIA_QUEUE_CONTROL_ROWS;
    if (focused) fill_round_rect(pixels, width, height, stride,
        (UiRect){box.x + 10, y - UI_MEDIA_QUEUE_ROW_INK_OFFSET,
                 box.width - 20, UI_MEDIA_QUEUE_ROW_INK_HEIGHT}, 4, PSP_THEME_SURFACE, 4);
    snprintf(number, sizeof(number), "%u.", (unsigned) p->queue_position + at + 1u);
    draw_text(pixels, width, height, stride, box.x + 20, y, number, 8,
        PSP_THEME_TEXT_MUTED, 1);
    draw_media_row_text(pixels, width, height, stride, box.x + 62, y,
        p->queue_titles[at], 42, box.x + box.width - 20,
        focused ? PSP_THEME_TEXT : PSP_THEME_TEXT_MUTED, p->title_font);
}

/* The axis a right-to-left interface language mirrors the player menu's
   rows about: the menu's own middle. Zero otherwise. */
static int media_menu_mirror_axis(UiRect box)
{
    return ui_chrome_right_to_left() ? 2 * box.x + box.width : 0;
}

static void draw_media_queue_toggle(const PspUiMediaPresentation *p,
    uint16_t *pixels, int width, int height, int stride, UiRect box)
{
    int y = box.y + box.height - 15;
    int button_end = draw_text(pixels, width, height, stride,
        box.x + 16, y, "□", 1, PSP_THEME_TEXT_MUTED, 1);
    draw_fitted_ui_text(pixels, width, height, stride,
        button_end + UI_LEGEND_INNER_GAP, y,
        tilefinch_ui_text(p->automatic_next ? "Automatic next: On" : "Automatic next: Off"),
        box.x + box.width - 16, PSP_THEME_TEXT_MUTED, 1, false);
}

static bool media_chrome_ink_scan(void)
{
#ifndef __PSP__
    tilefinch_test_faults()->chrome_media_ink_scans++;
#endif
    const unsigned char *loaded = (const unsigned char *) chrome_font_cache.loaded;
    for (size_t at = 0; at < sizeof(chrome_font_cache.loaded); at++)
        if (loaded[at] >= UI_CHROME_GLYPH_REFUSED_FIRST) return false;
    for (size_t at = 0; at < UI_CHROME_UNICODE_GLYPH_LIMIT; at++)
        if (chrome_font_cache.unicode[at].loaded >= UI_CHROME_GLYPH_REFUSED_FIRST)
            return false;
    return true;
}

/* Asked twice a frame with the video controls up; the answer changes only
   when a glyph slot does, so the 380 slot bytes and 160 strided LRU
   entries are scanned once per change rather than per frame. */
static bool media_chrome_ink_complete(void)
{
    static uint32_t checked_generation;
    static bool checked_complete;
    if (checked_generation != chrome_glyph_state_generation) {
        checked_complete = media_chrome_ink_scan();
        checked_generation = chrome_glyph_state_generation;
    }
    return checked_complete;
}

uint32_t psp_ui_media_raster_generation(void)
{
    return media_chrome_ink_complete() ? chrome_font_epoch : 0;
}

uint32_t psp_ui_chrome_font_epoch(void)
{
    return chrome_font_epoch;
}

bool psp_ui_media_raster_queue_update(const PspUiMediaState *media,
    unsigned old_selection, bool old_automatic_next,
    uint16_t *pixels, int width, int height, int stride)
{
    if (media == NULL || !media_queue_upcoming(media) || pixels == NULL
        || width < (int) PSP_UI_MEDIA_TRACK_MENU_WIDTH
        || height < (int) PSP_UI_MEDIA_TRACK_MENU_MAX_HEIGHT || stride < width)
        return false;
    /* A full repaint also retries pending/refused chrome glyphs. Keep that
       recovery behavior until the retained ink is complete; unused slots
       (zero) and permanently missing glyphs do not need a retry. */
    if (!media_chrome_ink_complete()) return false;
    const PspUiMediaPresentation *p = media->presentation;
    unsigned count = p->queue_count > 6 ? 6 : p->queue_count;
    unsigned first = PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 1u;
    if (old_selection != p->track_menu_selection
        && (old_selection < first || old_selection >= count + PSP_UI_MEDIA_QUEUE_CONTROL_ROWS
            || p->track_menu_selection < first || p->track_menu_selection >= count + PSP_UI_MEDIA_QUEUE_CONTROL_ROWS))
        return false;
    UiRect box = {0, 0, PSP_UI_MEDIA_TRACK_MENU_WIDTH, PSP_UI_MEDIA_TRACK_MENU_MAX_HEIGHT};
    ui_mirror_axis = media_menu_mirror_axis(box);
    if (old_selection != p->track_menu_selection) {
        unsigned choices[] = {old_selection, p->track_menu_selection};
        for (unsigned at = 0; at < 2; at++) {
            unsigned item = choices[at] - PSP_UI_MEDIA_QUEUE_CONTROL_ROWS;
            int y = UI_MEDIA_QUEUE_ROW_TEXT_TOP
                + ((int) item - 1) * UI_MEDIA_QUEUE_ROW_STRIDE;
            fill_rect(pixels, width, height, stride,
                (UiRect){10, y - UI_MEDIA_QUEUE_ROW_INK_OFFSET,
                         box.width - 20, UI_MEDIA_QUEUE_ROW_INK_HEIGHT}, PSP_THEME_PANEL, 4);
            draw_media_queue_row(p, item, pixels, width, height, stride, box);
        }
    }
    if (old_automatic_next != p->automatic_next) {
        fill_rect(pixels, width, height, stride,
            (UiRect){0, box.height - 15, box.width, 15}, PSP_THEME_PANEL, 4);
        draw_media_queue_toggle(p, pixels, width, height, stride, box);
    }
    ui_mirror_axis = 0;
    return true;
}

static inline __attribute__((always_inline)) void draw_media_queue_body(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride, UiRect box)
{
    const PspUiMediaPresentation *presentation = media->presentation;
    char number[20];
    /* The marker points at the title, which side of it that is. */
    snprintf(number, sizeof(number), ui_mirror_axis != 0 ? "#%u <" : "> #%u",
             (unsigned) presentation->queue_position + 1u);
    draw_text(pixels, width, height, stride, box.x + 20, box.y + 48,
        number, 16, PSP_THEME_ACCENT_HI, 1);
    if (presentation->queue_count)
        draw_media_row_text(pixels, width, height, stride, box.x + 78,
            box.y + 48, presentation->queue_titles[0], 42,
            box.x + box.width - 16, PSP_THEME_TEXT, presentation->title_font);
    else
        draw_media_title_text(media, pixels, width, height, stride,
            box.x + 78, box.y + 48, box.x + box.width - 16, PSP_THEME_TEXT, 1);
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 20, box.y + 66,
        tilefinch_ui_text("Up next"), box.x + box.width - 16,
        PSP_THEME_TEXT_MUTED, 1, false);
    unsigned count = presentation->queue_count > 6u ? 6u : presentation->queue_count;
    for (unsigned at = 1; at < count; at++)
        draw_media_queue_row(presentation, at, pixels, width, height, stride, box);
    draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
        box.y + box.height - 29,
        presentation->queue_loading ? tilefinch_ui_text("Loading...")
            : ui_text_or_legacy("L/R TAB  X SELECT  O BACK",
                                "L/R  X SELECT  O BACK"),
        box.x + box.width - 16, PSP_THEME_TEXT_MUTED, 1, false);
    draw_media_queue_toggle(presentation, pixels, width, height, stride, box);
}

static void draw_media_track_row(
    const PspUiMediaState *media, unsigned first, unsigned at,
    uint16_t *pixels, int width, int height, int stride, UiRect box)
{
    const PspUiMediaPresentation *presentation = media->presentation;
    unsigned row = at - first;
    int y = box.y + 44 + (int) row * 16;
    bool queue_ended = media_queue_ended(media);
    bool selected = presentation->track_menu_tab == PSP_UI_MEDIA_TAB_AUDIO
        ? presentation->selected_audio_track == (int) at
        : presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE ? !queue_ended && at == PSP_UI_MEDIA_QUEUE_CONTROL_ROWS
        : presentation->track_menu_tab == PSP_UI_MEDIA_TAB_CHAPTERS
            ? (int) at == media_current_chapter(media)
            : (at == 0 ? presentation->selected_subtitle_track < 0
                   : presentation->selected_subtitle_track
                         == (int) at - 1);
    if (at == presentation->track_menu_selection)
        fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {box.x + 10, y - 3, box.width - 20, 17},
            4, PSP_THEME_SURFACE, 4);
    const char *label = presentation->track_menu_tab == PSP_UI_MEDIA_TAB_AUDIO
        ? presentation->audio_tracks[at].label
        : presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE
            ? queue_ended ? tilefinch_ui_text(at == 0 ? "X PLAY"
                : at == 1 && presentation->queue_position ? "Video" : "O Back")
            : at == 0 ? tilefinch_ui_text(presentation->queue_retry ? "Retry queue" : "O Cancel")
            : presentation->queue_titles[at - PSP_UI_MEDIA_QUEUE_CONTROL_ROWS]
        : presentation->track_menu_tab == PSP_UI_MEDIA_TAB_CHAPTERS ? presentation->chapters[at].title
        : (at == 0 ? tilefinch_ui_text("Off")
                   : presentation->subtitle_tracks[at - 1u].label);
    int label_x = box.x + 20;
    if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_CHAPTERS) {
        char time[24];
        media_format_time((uint64_t) presentation->chapters[at].seconds * 1000000u,
                          time, sizeof(time));
        draw_text(pixels, width, height, stride, label_x, y, time, 10,
                  PSP_THEME_TEXT_MUTED, 1);
        label_x += 62;
    } else if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE
        && ((queue_ended && at == 1 && presentation->queue_position)
            || (!queue_ended && at >= PSP_UI_MEDIA_QUEUE_CONTROL_ROWS))) {
        char number[16];
        snprintf(number, sizeof(number), "%s%u.", queue_ended ? "L " : "",
            queue_ended ? (unsigned) presentation->queue_position
                : (unsigned) presentation->queue_position + at + 1u - PSP_UI_MEDIA_QUEUE_CONTROL_ROWS);
        draw_text(pixels, width, height, stride, label_x, y, number, 8, PSP_THEME_TEXT_MUTED, 1);
        label_x += queue_ended ? 58 : 42;
    }
    draw_media_row_text(
        pixels, width, height, stride, label_x, y,
        label, 42, box.x + box.width - 42,
        at == presentation->track_menu_selection
            ? PSP_THEME_TEXT : PSP_THEME_TEXT_MUTED,
        presentation->title_font);
    if (selected)
        draw_text(pixels, width, height, stride,
                  box.x + box.width - 30, y,
                  presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE ? ">" : "X", 1,
                  PSP_THEME_ACCENT_HI, 1);
}

bool psp_ui_media_raster_menu_update(const PspUiMediaState *media,
    unsigned old_selection, bool old_automatic_next,
    uint16_t *pixels, int width, int height, int stride)
{
    if (media == NULL || media->presentation == NULL) return false;
    const PspUiMediaPresentation *p = media->presentation;
    if (p->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE)
        return psp_ui_media_raster_queue_update(media, old_selection,
            old_automatic_next, pixels, width, height, stride);
    if (p->track_menu_tab > PSP_UI_MEDIA_TAB_SUBTITLES || !p->track_menu_open || pixels == NULL
        || width < (int) PSP_UI_MEDIA_TRACK_MENU_WIDTH
        || height < (int) PSP_UI_MEDIA_TRACK_MENU_HEIGHT || stride < width
        || !media_chrome_ink_complete()) return false;
    unsigned count = media_menu_count(media, p->track_menu_tab);
    unsigned first = media_menu_first(p);
    unsigned old_first = old_selection > PSP_UI_MEDIA_TRACK_LIMIT
        ? old_selection - PSP_UI_MEDIA_TRACK_LIMIT : 0u;
    if (first != old_first || old_selection >= count
        || p->track_menu_selection >= count) return false;
    if (old_selection == p->track_menu_selection) return true;
    unsigned choices[2] = {old_selection, p->track_menu_selection};
    if (choices[0] > choices[1]) {
        unsigned swap = choices[0]; choices[0] = choices[1]; choices[1] = swap;
    }
    UiRect box = {0, 0, PSP_UI_MEDIA_TRACK_MENU_WIDTH, PSP_UI_MEDIA_TRACK_MENU_HEIGHT};
    /* Clear both before painting, then use global row order. Adjacent 17px
       highlight rectangles overlap by one pixel on the 16px row cadence. */
    ui_mirror_axis = media_menu_mirror_axis(box);
    for (unsigned i = 0; i < 2; i++)
        fill_rect(pixels, width, height, stride,
            (UiRect){10, 41 + (int) (choices[i] - first) * 16,
                     box.width - 20, 17}, PSP_THEME_PANEL, 4);
    for (unsigned i = 0; i < 2; i++)
        draw_media_track_row(media, first, choices[i], pixels, width, height, stride, box);
    ui_mirror_axis = 0;
    return true;
}

static void draw_media_track_menu_box(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride, UiRect box)
{
    if (media == NULL || media->presentation == NULL
        || !media->presentation->track_menu_open) return;
    const PspUiMediaPresentation *presentation = media->presentation;
    /* The chooser remains visible over many moving video frames.
       Its surface is intentionally opaque so the 8888 bridge
       can clear and redraw it without narrowing the moving video pixels
       to RGB565 on every frame. */
    fill_rect(pixels, width, height, stride, box, PSP_THEME_PANEL, 4);
    int edges[5];
    unsigned columns = presentation->queue_active ? 4u : 3u;
    bool folded = media_menu_tab_edges(box, edges, columns);
    if (folded) {
        unsigned column = media_menu_tab_column(presentation->track_menu_tab);
        draw_fitted_ui_text(pixels, width, height, stride, box.x + 24, box.y + 12,
            tilefinch_ui_text(media_menu_tabs[column].label), box.x + box.width - 24,
            PSP_THEME_ACCENT_HI, 2, true);
        draw_text(pixels, width, height, stride, box.x + 8, box.y + 12, "<", 1,
            PSP_THEME_TEXT_MUTED, 2);
        draw_text(pixels, width, height, stride, box.x + box.width - 18, box.y + 12, ">", 1,
            PSP_THEME_TEXT_MUTED, 2);
    }
    for (unsigned column = 0; !folded && column < columns; column++) {
        unsigned tab = media_menu_tabs[column].tab;
        if (media_menu_count(media, tab) == 0
            && !(tab == PSP_UI_MEDIA_TAB_QUEUE && presentation->queue_active)) continue;
        draw_fitted_ui_text(pixels, width, height, stride, edges[column] + 4, box.y + 12,
            tilefinch_ui_text(media_menu_tabs[column].label), edges[column + 1u] - 4,
            presentation->track_menu_tab == tab
                ? PSP_THEME_ACCENT_HI : PSP_THEME_TEXT_MUTED, 2, true);
    }
    draw_panel_rule(pixels, width, height, stride, box, box.y + 35);
    /* The tabs keep their order (L and R step through them); the rows
       below mirror like any list panel. */
    ui_mirror_axis = media_menu_mirror_axis(box);
    if (media_queue_upcoming(media)) {
        draw_media_queue_body(media, pixels, width, height, stride, box);
        ui_mirror_axis = 0;
        return;
    }
    unsigned count = media_menu_count(media, presentation->track_menu_tab);
    unsigned first = media_menu_first(presentation);
    for (unsigned row = 0; row < PSP_UI_MEDIA_TRACK_LIMIT + 1u && first + row < count;
         row++)
        draw_media_track_row(media, first, first + row,
            pixels, width, height, stride, box);
    draw_fitted_ui_text(pixels, width, height, stride,
              box.x + 16, box.y + box.height - 17,
              presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE && presentation->queue_failed && presentation->queue_error[0]
                ? presentation->queue_error
                : presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE && presentation->queue_loading
                    ? tilefinch_ui_text("Loading...")
                    : ui_text_or_legacy("L/R TAB  X SELECT  O BACK",
                                        "L/R  X SELECT  O BACK"),
              box.x + box.width - (presentation->track_menu_tab >= PSP_UI_MEDIA_TAB_CHAPTERS ? 62 : 16),
              PSP_THEME_TEXT_MUTED, 1, false);
    if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_CHAPTERS || presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE) {
        char position[12];
        if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE)
            snprintf(position, sizeof(position), "#%u", (unsigned) presentation->queue_position + 1u);
        else snprintf(position, sizeof(position), "%u/%u",
            (unsigned) presentation->track_menu_selection + 1u, count);
        draw_text_right_aligned(pixels, width, height, stride,
            box.x + box.width - 16, box.y + box.height - 17,
            position, 8, PSP_THEME_TEXT_MUTED, 1, false);
    }
    ui_mirror_axis = 0;
}

static void draw_media_track_menu(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride)
{
    draw_media_track_menu_box(
        media, pixels, width, height, stride,
        media_track_menu_rect(media, width, height));
}

void psp_ui_media_raster_track_menu(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride)
{
    unsigned menu_height = psp_ui_media_track_menu_height(media);
    if (width < (int) PSP_UI_MEDIA_TRACK_MENU_WIDTH
        || height < (int) menu_height) return;
    draw_media_track_menu_box(
        media, pixels, width, height, stride,
        (UiRect) {0, 0, (int) PSP_UI_MEDIA_TRACK_MENU_WIDTH,
                  (int) menu_height});
}

void psp_ui_media_composite_controls(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride)
{
    if (media == NULL || !media->visible || !media->controls_visible
        || media->failed || pixels == NULL
        || width <= 0 || height < UI_MEDIA_CONTROL_BAR_HEIGHT
        || stride < width) return;
    if (media->resolving) {
        if (media->seek_in_progress)
            draw_media_control_bar(media, pixels, width, height, stride);
        else
            draw_media_control_bar_ground(media, pixels, width, height, stride);
        return;
    }
    draw_media_control_bar(media, pixels, width, height, stride);
}

void psp_ui_media_composite_supervisor_565(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride)
{
    if (media != NULL && media->visible && media->resolving
        && !media->seek_in_progress && pixels != NULL
        && width > 0 && height > 0 && stride >= width) {
        /* Fresh opens remain on the 565 loading stage until a picture exists.
           The supervisor owns presentation throughout asynchronous resolve;
           updating only the footer copied the original central "0%" forever.
           Rebuild on a clean stage, not already blended panel edges. The
           active 8888 path and picture-preserving seek path remain unchanged. */
        for (int y = 0; y < height; y++)
            memset(pixels + (size_t) y * (size_t) stride, 0,
                   (size_t) width * sizeof(*pixels));
        psp_ui_media_composite(media, pixels, width, height, stride);
        return;
    }
    psp_ui_media_composite_controls(media, pixels, width, height, stride);
}

bool psp_ui_media_overlay_paints(const PspUiMediaState *media)
{
    return media != NULL && media->visible
        && (media->controls_visible || media->audio_only || media->buffering
            || (media->presentation != NULL
                && media->presentation->subtitle_text[0] != '\0'));
}

void psp_ui_media_composite_layers(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    uint16_t *pixels, int width, int height, int stride,
    bool include_track_menu, bool include_title)
{
    if (!psp_ui_media_overlay_paints(media) || pixels == NULL
        || width <= 0 || height <= 0 || stride < width) return;
    if (media->audio_only) {
        /* No picture underneath: the listening view owns the whole panel,
           title and control bars included, behind any panel or menu. */
        int ground_top = include_title ? 0 : UI_MEDIA_TITLE_BAR_HEIGHT;
        fill_rect(pixels, width, height, stride,
                  (UiRect) {0, ground_top, width, height - ground_top},
                  PSP_THEME_GROUND, 4);
    }
    if (!media->controls_visible && !media->audio_only) {
        if (media->buffering)
            draw_media_buffering(
                pixels, width, height, stride, width / 2, height / 2);
        draw_media_subtitle(media, pixels, width, height, stride);
        return;
    }
    bool track_menu_open = media->presentation != NULL
        && media->presentation->track_menu_open;
    if (track_menu_open) {
        if (include_track_menu)
            draw_media_track_menu(media, pixels, width, height, stride);
        return;
    }
    /* Overlay language: the theme's chrome ground, token text, accent
       scrubber and play glyph. All static chrome uses a stable opaque ground.
       Moving video behind an RGB565 blend visibly shimmers at glyph and shape
       edges on the physical panel. */
    uint16_t bar = PSP_THEME_CHROME_BAR;
    uint16_t panel = PSP_THEME_PANEL;
    uint16_t text = PSP_THEME_TEXT;
    uint16_t muted = PSP_THEME_TEXT_MUTED;
    uint16_t accent = PSP_THEME_ACCENT;
    if (include_title) {
        fill_rect(pixels, width, height, stride,
                  (UiRect) {0, 0, width, UI_MEDIA_TITLE_BAR_HEIGHT}, bar, 4);
        /* A title psp_ui_media_shown_title put in display order is already
           cut to these bounds, dots included: room for the painter's own
           dots keeps it from cutting the title's start a second time. */
        draw_media_title_text(media, pixels, width, height, stride, 14, 12,
                              width - 46, text, 2);
    }

    if (media->resolving || media->failed) {
        if (media->resolving) {
            /* A decoded frame may already own the 32-bit scanout during
               Priming. Paint the eventual bar's stable ground now so the
               loading-to-playing handoff changes controls, not 78 rows of
               moving picture. */
            if (media->seek_in_progress)
                draw_media_control_bar(
                    media, pixels, width, height, stride);
            else
                draw_media_control_bar_ground(
                    media, pixels, width, height, stride);
        }
        UiRect message = media->failed
            ? media_failed_panel_rect(media, width, height)
            : (UiRect) {width / 2 - 152, height / 2 - 41, 304, 82};
        draw_panel_shell(pixels, width, height, stride, message);
        char headline[PSP_UI_STATUS_CAPACITY];
        const char *reason = strchr(media->status, '\n');
        copy_string(headline, sizeof(headline),
                    media->resolving
                        ? media_status_text(media, media->status)
                        : media->status);
        const char *shown = NULL;
        if (reason != NULL) {
            /* A long headline was folded onto the second row when it was
               set (media_error_wrap); its key is the unfolded text. */
            headline[(size_t) (reason - media->status)] = ' ';
            shown = tilefinch_ui_text(headline);
            if (shown != headline) {
                reason = NULL;
            } else {
                headline[(size_t) (reason - media->status)] = '\0';
                reason++;
            }
        }
        if (shown == NULL || shown == headline)
            shown = tilefinch_ui_text(headline);
        /* The theme's text, as the page's failure panel: a fixed pink was
           near-invisible on the Daylight panel. The accent Retry marks it. */
        draw_fitted_ui_text(
            pixels, width, height, stride,
            message.x + 18, message.y + 17,
            shown, message.x + message.width - 18, text, 2, false);
        /* A details line may carry a short code for bug reports on its
           own line after the cause ("Check Wi-Fi, then press X to
           retry\nfetch failed"); the code is drawn small in the panel's
           bottom-right corner. */
        char cause[PSP_UI_STATUS_CAPACITY];
        const char *code = NULL;
        if (reason != NULL && strchr(reason, '\n') != NULL) {
            copy_string(cause, sizeof(cause), reason);
            char *split = strchr(cause, '\n');
            *split = '\0';
            code = reason + (split - cause) + 1;
            reason = cause;
        }
        if (reason != NULL) {
            /* A catalog details line (psp_media_raise_error's cause) is
               translated and fitted like the headline; engine text keeps
               its bounded English row. */
            const char *details = tilefinch_ui_text(reason);
            if (details != reason || code != NULL)
                draw_fitted_ui_text(
                    pixels, width, height, stride,
                    message.x + 18, message.y + 36,
                    details, message.x + message.width - 18,
                    muted, 2, false);
            else
                draw_text_with_font(
                    pixels, width, height, stride,
                    message.x + 18, message.y + 36,
                    reason, 34, message.x + message.width - 18,
                    muted, 2, NULL, false);
        }
        if (media->resolving) {
            int track_x = message.x + 18;
            int track_y = message.y + 50;
            int track_width = message.width - 74;
            fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {track_x, track_y, track_width, 5}, 2,
                PSP_THEME_TEXT_FAINT, 4);
            unsigned progress = media->resolving_progress_per_mille > 1000u
                ? 1000u : media->resolving_progress_per_mille;
            int filled = (int) ((unsigned) track_width
                * progress / 1000u);
            if (filled > 0)
                fill_round_rect(
                    pixels, width, height, stride,
                    (UiRect) {track_x, track_y, filled, 5}, 2,
                    accent, 4);
            char percent[8];
            snprintf(percent, sizeof(percent), "%u%%",
                     progress / 10u);
            draw_text_right_aligned(
                pixels, width, height, stride,
                message.x + message.width - 16, message.y + 44,
                percent, 5, muted, 1, false);
            const char *parked = media->presentation == NULL ? NULL
                : psp_ui_media_parked_note(
                      (PspUiMediaAction) media->presentation->parked_action);
            if (parked != NULL)
                draw_fitted_ui_text(pixels, width, height, stride,
                    track_x, message.y + 66, tilefinch_ui_text(parked),
                    message.x + message.width - 18, text, 1, false);
            else if (!media->seek_in_progress)
                draw_fitted_ui_text(pixels, width, height, stride,
                    track_x, message.y + 66,
                    tilefinch_ui_text(media->presentation != NULL
                        && media->presentation->resolving_elapsed_ms
                               >= UI_MEDIA_SLOW_LOAD_MS
                        ? "Still loading \xe2\x80\x94 O to cancel"
                        : "O Cancel"),
                    message.x + message.width - 18, muted, 1, false);
        } else {
            draw_panel_rule(
                pixels, width, height, stride, message,
                message.y + 55);
            UiRect back = media_failed_back_rect(
                message, media->retry_unavailable);
            if (media->retry_unavailable) {
                /* Quarantine needs a restart, but an exhausted playlist
                   simply has no request left to retry. Do not suggest an
                   application restart for that terminal queue outcome. */
                if (!media->insecure_audio_blocked
                    && (media->presentation == NULL
                        || !media->presentation->queue_active
                        || !media->presentation->queue_terminal))
                    draw_fitted_ui_text(
                        pixels, width, height, stride,
                        message.x + 18, message.y + 63,
                        tilefinch_ui_text("Restart Tilefinch to use video"),
                        message.x + message.width - 18, muted, 2, false);
            } else {
                UiRect retry = media_failed_retry_rect(media, message);
                fill_round_rect(
                    pixels, width, height, stride, retry,
                    PSP_THEME_RADIUS_CHIP, accent, 4);
                /* The X button, then the shared catalog word. A word too
                   wide for the widest chip drops to compact text. */
                char label[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 4];
                media_retry_label(media, label, sizeof(label));
                int inner = retry.width - 2 * UI_MEDIA_FAILED_CHIP_PADDING;
                int scale = 2;
                int retry_width = chrome_text_width_bytes(
                    label, strlen(label), scale, true);
                if (retry_width > inner) {
                    scale = 1;
                    retry_width = chrome_text_width_bytes(
                        label, strlen(label), scale, true);
                }
                int left = retry.x + (retry.width - retry_width) / 2;
                if (left < retry.x + UI_MEDIA_FAILED_CHIP_PADDING)
                    left = retry.x + UI_MEDIA_FAILED_CHIP_PADDING;
                draw_fitted_ui_text(
                    pixels, width, height, stride, left,
                    retry.y + (retry.height - (scale == 2 ? 18 : 12)) / 2,
                    label, retry.x + retry.width
                        - UI_MEDIA_FAILED_CHIP_PADDING,
                    PSP_THEME_ON_ACCENT, scale, true);
            }
            fill_round_rect(
                pixels, width, height, stride, back,
                PSP_THEME_RADIUS_CHIP, PSP_THEME_SURFACE, 4);
            const char *back_label = tilefinch_ui_text(media->presentation != NULL
                && media->presentation->queue_active ? "O Cancel" : "O Back");
            int back_width = chrome_text_width_bytes(
                back_label, strlen(back_label), 2, true);
            draw_text_bold(
                pixels, width, height, stride,
                back.x + (back.width - back_width) / 2,
                back.y + (back.height - 18) / 2, back_label,
                TILEFINCH_UI_TRANSLATION_BYTES, text, 2);
            bool queue_recovery = media->presentation != NULL
                && media->presentation->queue_active && media->presentation->queue_next
                && !media->presentation->queue_failed;
            bool quality_recovery = !media->retry_unavailable
                && (media->audio_only_recovery_available
                    || media->lower_quality_recovery_available);
            /* The recovery shortcuts need the whole row for longer
               translations. When present, put the report code above the
               action chips, below the explanatory line. */
            int hint_inset = width < 360 && (queue_recovery || quality_recovery) ? 6 : 18;
            int hint_right = message.x + message.width - hint_inset;
            if (code != NULL && code[0] != '\0') {
                draw_text_right_aligned(
                    pixels, width, height, stride, hint_right,
                    message.y + (queue_recovery || quality_recovery ? 54 : 112),
                    code, 23, PSP_THEME_TEXT_FAINT, 1, false);
            }
            if (queue_recovery) {
                draw_media_button_hint(pixels, width, height, stride,
                    message.x + hint_inset, message.y + 112,
                    ui_text_or_legacy("R Skip   TRI Queue",
                                      "R Skip   Triangle Queue"),
                    hint_right, muted, 1);
            } else if (quality_recovery) {
                /* Named the way every other player hint names the buttons;
                   "Audio-only" is the catalog's shared word. */
                char audio[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 16];
                char recovery[sizeof(audio) + 24];
                const char *audio_pieces[] = {
                    UI_TRIANGLE_SYMBOL, " ", tilefinch_ui_text("Audio-only")};
                psp_ui_join_reading_order(audio, sizeof(audio),
                                          audio_pieces, 3u);
                const char *lower = "\xe2\x96\xa1 240p";
                if (!media->lower_quality_recovery_available)
                    snprintf(recovery, sizeof(recovery), "%s", audio);
                else if (!media->audio_only_recovery_available)
                    snprintf(recovery, sizeof(recovery), "%s", lower);
                else {
                    const char *both[] = {audio, "   ", lower};
                    psp_ui_join_reading_order(recovery, sizeof(recovery),
                                              both, 3u);
                }
                draw_fitted_ui_text(
                    pixels, width, height, stride,
                    message.x + hint_inset, message.y + 112, recovery,
                    hint_right, muted, 1, false);
            }
        }
        return;
    }

    if (media->seek_preview_active && preview != NULL
        && preview->pixels != NULL && preview->width > 0
        && preview->height > 0 && preview->stride >= preview->width) {
        int preview_width = 128;
        int preview_height = UI_MEDIA_PREVIEW_HEIGHT;
        int preview_left = 18;
        int preview_top = UI_MEDIA_PREVIEW_TOP;
        fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {preview_left - UI_MEDIA_PREVIEW_PANEL_MARGIN,
                      preview_top - UI_MEDIA_PREVIEW_PANEL_MARGIN,
                      preview_width + 2 * UI_MEDIA_PREVIEW_PANEL_MARGIN,
                      preview_height + UI_MEDIA_PREVIEW_PANEL_EXTRA},
            PSP_THEME_RADIUS_PANEL, panel, 5);
        fill_rect(
            pixels, width, height, stride,
            (UiRect) {preview_left, preview_top,
                      preview_width, preview_height}, bar, 6);
        for (int y = 0; y < preview_height; y++) {
            int source_y = y * preview->height / preview_height;
            uint16_t *destination = pixels
                + (size_t) (preview_top + y) * stride + preview_left;
            const uint16_t *source = preview->pixels
                + (size_t) source_y * preview->stride;
            for (int x = 0; x < preview_width; x++)
                destination[x] =
                    source[x * preview->width / preview_width];
        }
        char target[24];
        media_format_time(
            media->seek_preview_time_us, target, sizeof(target));
        draw_text(pixels, width, height, stride,
                  preview_left + 6, preview_top + preview_height + 7,
                  target, 9, text, 2);
    }

    if (media->audio_only) {
        draw_media_audio_body(media, pixels, width, height, stride);
        draw_media_control_bar(media, pixels, width, height, stride);
        return;
    }
    int badge_center_y = media_badge_center_y(media, height);
    if (media->buffering)
        draw_media_buffering(
            pixels, width, height, stride, width / 2, badge_center_y);
    else
        draw_media_play_pause(pixels, width, height, stride,
                              width / 2, badge_center_y,
                              media->playing && !media->ended);

    draw_media_control_bar(media, pixels, width, height, stride);
    draw_media_subtitle(media, pixels, width, height, stride);
}

void psp_ui_media_composite_with_preview(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    uint16_t *pixels, int width, int height, int stride)
{
    psp_ui_media_composite_layers(
        media, preview, pixels, width, height, stride, true, true);
}

void psp_ui_media_composite_without_track_menu(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    uint16_t *pixels, int width, int height, int stride)
{
    psp_ui_media_composite_layers(
        media, preview, pixels, width, height, stride, false, true);
}

void psp_ui_media_composite(const PspUiMediaState *media, uint16_t *pixels,
                            int width, int height, int stride)
{
    psp_ui_media_composite_with_preview(
        media, NULL, pixels, width, height, stride);
}

size_t psp_ui_media_state_bytes(void)
{
    return sizeof(PspUiMediaState);
}

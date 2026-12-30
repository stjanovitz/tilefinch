/*
 * Private to the browser chrome's translation units: the declarations,
 * tokens and small inline helpers they share. Other subsystems use
 * tilefinch/psp_ui.h.
 *
 * The chrome's translation units:
 *   psp_ui.c           state setters, the options model and input;
 *   psp_ui_draw.c      drawing kit, chrome glyph cache, text, browser bars;
 *   psp_ui_panels.c    overlay panels, toasts and the frame compositor;
 *   psp_ui_surfaces.c  native surfaces (HOME, COLLECTIONS, text entry,
 *                      loading, QR) and the startup splash;
 *   psp_ui_media.c     media player chrome.
 */
#ifndef TILEFINCH_PSP_UI_INTERNAL_H
#define TILEFINCH_PSP_UI_INTERNAL_H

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
#define UI_OPTIONS_ITEM_COUNT 67u
#else
#define UI_OPTIONS_ITEM_COUNT 65u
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
PspUiInput psp_ui_portrait_input(PspUiInput input);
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
    UI_OPTION_PAYWALL_SCRIPTS,
    UI_OPTION_YOUTUBE_CHANNEL_BANNERS,
    UI_OPTION_PAGE_ZOOM,
    UI_OPTION_SCREEN_TIMEOUT,
    UI_OPTION_PAGE_ARROW_KEYS,
    UI_OPTION_FEED_VIEW,
    UI_OPTION_QUICK_LEFT,
    UI_OPTION_QUICK_RIGHT,
    UI_OPTION_SEARCH_URL,
    UI_OPTION_IMAGE_MODE,
    UI_OPTION_READING,
    UI_OPTION_LINK_HINT,
    UI_OPTION_YOUTUBE_LANGUAGE,
    UI_OPTION_CUSTOM_CA_BUNDLE
} UiOptionId;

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

typedef struct {
    int x;
    int y;
    int width;
    int height;
} UiRect;

typedef struct {
    uint16_t panel;
    uint16_t accent;
    uint16_t text;
    uint16_t muted;
} UiChromePalette;

/*
 * The native surfaces are drawn entirely from the token sheet: they are new
 * chrome, so nothing about them has to stay compatible with the older
 * per-theme panel colors above. Only the accent pair follows the theme.
 */
typedef struct {
    uint16_t accent;
    uint16_t accent_high;
} UiSurfaceAccent;

/*
 * Integer alpha-over in RGB565. `foreground_parts` runs 0..8 (eighths):
 * the fill/outline paths speak in quarters and scale up, while glyph
 * antialiasing needs the finer ladder so a faint coverage edge does not
 * jump straight to a quarter-strength fringe on the dark grounds.
 */
#define UI_BLEND_PARTS 8u

/* Controller outlines are built into chrome and need no optional glyphs. */
#define UI_TRIANGLE_SYMBOL "\xe2\x96\xb3"

enum { UI_PAGE_TEXT_BYTES = 256 };
/* A shown host: wider than any row, so the room, not this, bounds it.
   The paint path may run on the 8 KiB supervisor stack; keep it small. */
enum { UI_HOST_SHOWN_BYTES = 160 };

typedef struct {
    int room;
    int scale;
    bool bold;
    size_t capacity;
} UiHostFit;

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
enum {
    UI_LEGEND_INNER_GAP = PSP_THEME_SPACE_S,
    UI_LEGEND_PAIR_GAP = PSP_THEME_SPACE_XL
};

/*
 * Native-surface furniture. Both surfaces own the whole panel, so they draw
 * their own ground, a compact device status line, and the single bottom hint
 * line the one-legend rule allows.
 */
#define UI_SURFACE_STATUS_HEIGHT 18
#define UI_SURFACE_HINT_HEIGHT 15

/* File-scope state shared by the units. */
extern UiDeviceStatus psp_ui_device_status;
extern int psp_ui_mirror_axis;

static inline uint16_t rgb565(unsigned red, unsigned green, unsigned blue)
{
    return tilefinch_rgb565_pack_u8(red, green, blue);
}

static inline uint16_t blend565(uint16_t foreground, uint16_t background,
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

static inline UiRect ui_mirrored(UiRect rect)
{
    if (psp_ui_mirror_axis != 0)
        rect.x = psp_ui_mirror_axis - rect.x - rect.width;
    return rect;
}

static inline void put_pixel(uint16_t *pixels, int width, int height, int stride,
                      int x, int y, uint16_t color)
{
    if (psp_ui_mirror_axis != 0) x = psp_ui_mirror_axis - 1 - x;
    if (pixels == NULL || x < 0 || y < 0 || x >= width || y >= height) return;
    pixels[(size_t) y * (size_t) stride + (size_t) x] = color;
}

static inline void copy_string(char *destination, size_t capacity, const char *source)
{
    if (destination == NULL || capacity == 0) return;
    int written = snprintf(
        destination, capacity, "%s", source == NULL ? "" : source);
    if (written >= (int) capacity)
        destination[tilefinch_utf8_complete_prefix(
            destination, capacity - 1u)] = '\0';
}

/* Defined in src/psp_ui.c (chrome state, options and input). */
UiOptionId psp_ui_option_id(size_t selection);
size_t psp_ui_option_at_display(size_t position);
const UiOptionDesc *psp_ui_option_desc(UiOptionId option);
size_t psp_ui_option_group_index(UiOptionId option);
bool psp_ui_content_blocker_site_available(const PspUiState *ui);
size_t psp_ui_home_row_count(const PspUiState *ui);
size_t psp_ui_collections_row_count(const PspUiState *ui);
size_t psp_ui_site_data_sites(const PspUiState *ui);

/* Defined in src/psp_ui_draw.c (drawing kit, glyph cache, text and browser bars). */
UiChromePalette psp_ui_chrome_palette(BrowserChromeTheme theme);
UiSurfaceAccent psp_ui_surface_accent(BrowserChromeTheme theme);
bool psp_ui_chrome_right_to_left(void);
void psp_ui_fill_rect(uint16_t *pixels, int width, int height, int stride,
                      UiRect rect, uint16_t color, unsigned opacity);
void psp_ui_outline_rect(uint16_t *pixels, int width, int height, int stride,
                         UiRect rect, uint16_t color, int thickness);
void psp_ui_fill_round_rect(uint16_t *pixels, int width, int height, int stride,
                            UiRect rect, int radius, uint16_t color,
                            unsigned opacity);
void psp_ui_fill_round_edge_bar(
    uint16_t *pixels, int width, int height, int stride,
    UiRect bounds, int radius, int thickness, uint16_t color);
void psp_ui_draw_panel_shell(uint16_t *pixels, int width, int height,
                             int stride, UiRect box);
void psp_ui_draw_panel_rule(uint16_t *pixels, int width, int height,
                            int stride, UiRect box, int y);
void psp_ui_draw_panel_hint_bar(uint16_t *pixels, int width, int height,
                                int stride, UiRect box, int text_top);
void psp_ui_chrome_preload_scale_weights(int scale, size_t weights);
bool psp_ui_chrome_glyph_load_allowed(void);
bool psp_ui_chrome_unicode_cache_current(void);
const FontGlyph *psp_ui_chrome_font_glyph(
    unsigned codepoint, int scale, bool bold, bool *known_missing);
void psp_ui_preferred_face_glyphs_clear(void);
size_t psp_ui_utf8_character_count(const char *text, size_t bytes);
size_t psp_ui_text_next_glyph(const char *text, size_t bytes,
                                 unsigned *codepoint, size_t *characters);
int psp_ui_ellipsis_advance(int scale, bool bold, const FontGlyph **dot);
int psp_ui_draw_text_with_font(
    uint16_t *pixels, int width, int height, int stride,
    int x, int y, const char *text, size_t maximum_characters,
    int maximum_x, uint16_t color, int scale, const FontFace *font,
    bool chrome_bold);
int psp_ui_draw_text(uint16_t *pixels, int width, int height, int stride,
                     int x, int y, const char *text, size_t maximum_characters,
                     uint16_t color, int scale);
int psp_ui_draw_text_bold(
    uint16_t *pixels, int width, int height, int stride,
    int x, int y, const char *text, size_t maximum_characters,
    uint16_t color, int scale);
int psp_ui_draw_directional_text(
    uint16_t *pixels, int width, int height, int stride,
    int x, int y, const char *text, size_t maximum_characters,
    int maximum_x, int limit, bool right_to_left, bool cut_start,
    uint16_t color, int scale, const FontFace *font, bool bold);
int psp_ui_draw_page_text(
    uint16_t *pixels, int width, int height, int stride,
    int x, int y, const char *text, size_t maximum_characters,
    int maximum_x, uint16_t color, int scale, const FontFace *font,
    bool bold);
int psp_ui_draw_file_name_text(
    uint16_t *pixels, int width, int height, int stride, int x, int y,
    const char *name, int maximum_x, uint16_t color, int scale, bool bold);
int psp_ui_chrome_glyph_advance(unsigned codepoint, int scale, bool bold);
int psp_ui_chrome_text_width_bytes(
    const char *text, size_t maximum_bytes, int scale, bool bold);
int psp_ui_draw_fitted_ui_text(
    uint16_t *pixels, int width, int height, int stride, int x, int y,
    const char *text, int right, uint16_t color, int scale, bool bold);
int psp_ui_draw_text_right_aligned(
    uint16_t *pixels, int width, int height, int stride,
    int right, int y, const char *text, size_t maximum_characters,
    uint16_t color, int scale, bool bold);
int psp_ui_browser_ui_scale(const PspUiState *ui);
int psp_ui_browser_bottom_height(const PspUiState *ui);
bool psp_ui_focus_hint_shown(const PspUiState *ui);
bool psp_ui_bottom_bar_shown(const PspUiState *ui);
void psp_ui_draw_chevron(uint16_t *pixels, int width, int height, int stride,
                         int center_x, int center_y, int direction,
                         uint16_t color);
void psp_ui_draw_vertical_chevron(
    uint16_t *pixels, int width, int height, int stride,
    int center_x, int center_y, int direction, uint16_t color, int half);
int psp_ui_host_fit_text(const char *text, const UiHostFit *fit, char *out);
int psp_ui_draw_host_text(
    uint16_t *pixels, int width, int height, int stride, int x, int y,
    const char *host, int right, uint16_t color, int scale, bool bold);
bool psp_ui_url_presentation(
    const PspUiState *ui, char *domain, size_t domain_capacity,
    char *detail, size_t detail_capacity);
void psp_ui_draw_focus(const PspUiState *ui, uint16_t *pixels, int width,
                       int height, int stride, uint16_t accent);
void psp_ui_draw_cursor(const PspUiState *ui, uint16_t *pixels, int width,
                        int height, int stride, uint16_t accent);
void psp_ui_draw_scrollbar(const PspUiState *ui, uint16_t *pixels, int width,
                           int height, int stride, uint16_t accent);
void psp_ui_draw_battery_status(uint16_t *pixels, int width, int height, int stride,
                                UiRect body, uint16_t outline, uint16_t accent);
void psp_ui_draw_cached_top_bar(
    const PspUiState *ui, uint16_t *pixels, int width, int height, int stride,
    uint16_t panel, uint16_t accent, uint16_t text, uint16_t muted);
void psp_ui_draw_cached_bottom_bar(
    const PspUiState *ui, uint16_t *pixels, int width, int height, int stride,
    uint16_t panel, uint16_t accent, uint16_t text);
bool psp_ui_media_chrome_ink_complete(void);

/* Defined in src/psp_ui_panels.c (overlay panels, toasts and compositing). */
const char *psp_ui_search_engine_name(BrowserSearchEngine engine);

/* Defined in src/psp_ui_surfaces.c (native surfaces and startup). */
void psp_ui_draw_share_qr(
    const PspUiShareQr *share, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, bool image);
void psp_ui_draw_diagnostic_qr(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent);
size_t psp_ui_home_tile_count(const PspUiState *ui);
/* Row geometry is declared with the drawing code; both need the same rects. */
UiRect psp_ui_home_row_rect(const PspUiState *ui, size_t row);
void psp_ui_draw_home(
                      const PspUiState *ui, uint16_t *pixels, int width,
                      int height, int stride, UiSurfaceAccent accent);
void psp_ui_draw_collections(
                             const PspUiState *ui, uint16_t *pixels,
                             int width, int height, int stride,
                             UiSurfaceAccent accent);
void psp_ui_draw_loading(const PspUiState *ui, uint16_t *pixels, int width,
                         int height, int stride, uint16_t accent);
void psp_ui_draw_text_entry(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t panel, uint16_t accent, uint16_t text,
    uint16_t muted);
void psp_ui_draw_text_picker(const TilefinchSelection *s,
    uint16_t *pixels, int width, int height, int stride, uint16_t accent);

#endif

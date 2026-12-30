#include "tilefinch/browser_profile.h"
#include "tilefinch/psp_ui.h"
#include "tilefinch/psp_ui_settings.h"
#include "tilefinch/build_version.h"
#include "tilefinch/glyph_component_store.h"
#include "tilefinch/glyph_component.h"
#include "tilefinch/ui_language.h"
#include "tilefinch/pixel_math.h"
#include "tilefinch/psp_power_policy.h"
#include "tilefinch/media_capture.h"
#include "tilefinch/platform.h"
#include "../src/psp_ui_menu.h"
#include "tilefinch/youtube_subtitles.h"
#include "../src/psp_ui_theme.h"
#include "../src/tilefinch_test_faults.h"
#include "tilefinch/psp_input_route.h"
#include "media_presentation_fence_probe.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        return false; \
    } \
} while (0)

static unsigned menu_blit_calls;
static unsigned menu_blit_source_changes;
static bool menu_blit_valid;

static bool test_menu_blit(
    void *context, const uint16_t *source, int source_width,
    int source_height, int source_stride, bool source_changed,
    uint32_t *destination, int destination_stride, int left, int top)
{
    (void) context;
    if (source_width == (int) PSP_UI_MEDIA_TRACK_MENU_WIDTH
        && (source_height == (int) PSP_UI_MEDIA_TRACK_MENU_HEIGHT
            || source_height == (int) PSP_UI_MEDIA_TRACK_MENU_MAX_HEIGHT)) {
        menu_blit_calls++;
        if (source_changed) menu_blit_source_changes++;
    }
    if (source == NULL || destination == NULL || source_width <= 0
        || source_height <= 0 || source_stride < source_width
        || destination_stride < left + source_width || left < 0 || top < 0) {
        menu_blit_valid = false;
        return false;
    }
    for (int y = 0; y < source_height; y++) {
        for (int x = 0; x < source_width; x++) {
            uint16_t pixel = source[(size_t) y * source_stride + x];
            unsigned red = (unsigned) (pixel >> 11) & 31u;
            unsigned green = (unsigned) (pixel >> 5) & 63u;
            unsigned blue = (unsigned) pixel & 31u;
            red = (red << 3) | (red >> 2);
            green = (green << 2) | (green >> 4);
            blue = (blue << 3) | (blue >> 2);
            destination[(size_t) (top + y) * destination_stride + left + x]
                = (uint32_t) red | ((uint32_t) green << 8)
                    | ((uint32_t) blue << 16) | UINT32_C(0xff000000);
        }
    }
    return true;
}

static bool test_portrait_page(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiToolbarInputState toolbar = {0};
    PspUiInput input = {.analog_x = 128, .analog_y = 128};
    input.held = input.pressed = PSP_UI_BUTTON_TOOLBAR | PSP_UI_BUTTON_UP;
    CHECK(!psp_ui_page_toolbar(&toolbar, &input, &ui, 1000));
    CHECK(toolbar.portrait_pending && !input.pressed && !(input.held & PSP_UI_BUTTON_UP));
    toolbar.portrait_pending = false;
    ui.portrait = true;
    ui.chrome_visible = false;
    input.held = PSP_UI_BUTTON_TOOLBAR | PSP_UI_BUTTON_UP;
    CHECK(!psp_ui_page_toolbar(&toolbar, &input, &ui, 1800));
    CHECK(!(input.held & PSP_UI_BUTTON_UP));
    input.held = PSP_UI_BUTTON_UP;
    CHECK(!psp_ui_page_toolbar(&toolbar, &input, &ui, 1820));
    CHECK(!input.held);
    input.held = 0;
    CHECK(!psp_ui_page_toolbar(&toolbar, &input, &ui, 1850));
    CHECK(!toolbar.portrait_pending && !input.pressed);
    input.held = PSP_UI_BUTTON_LEFT;
    input.pressed = PSP_UI_BUTTON_LEFT;
    CHECK(psp_ui_update(&ui, &input).scroll_delta == 40);
    input.pressed = 0;
    CHECK(!psp_ui_update(&ui, &input).scroll_settle);
    input.held = 0;
    CHECK(psp_ui_update(&ui, &input).scroll_settle);
    CHECK(!psp_ui_update(&ui, &input).scroll_settle);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    CHECK(psp_ui_update(&ui, &input).scroll_delta == -40);
    input.pressed = PSP_UI_BUTTON_UP;
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_FOCUS_PREVIOUS);
    input.pressed = PSP_UI_BUTTON_DOWN;
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_FOCUS_NEXT);
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_PAGE_DOWN);
    ui.analog_cursor_enabled = true;
    input.pressed = PSP_UI_BUTTON_RIGHT;
    CHECK(psp_ui_update(&ui, &input).scroll_delta == -40);
    input.pressed = 0;
    CHECK(psp_ui_update(&ui, &input).scroll_settle);
    ui.cursor_x_milli = 270000;
    ui.cursor_y_milli = 478000;
    input = (PspUiInput){.analog_x = 0, .analog_y = 255, .elapsed_ms = 64};
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(intent.pointer_x == 271 && intent.pointer_y == 479 && intent.scroll_delta > 0);
    input = (PspUiInput){.analog_x = 128, .analog_y = 128};
    input.pressed = input.held = PSP_UI_BUTTON_TOOLBAR;
    CHECK(!psp_ui_page_toolbar(&toolbar, &input, &ui, 2000));
    input.pressed = input.held = 0;
    CHECK(!psp_ui_page_toolbar(&toolbar, &input, &ui, 2050));
    CHECK(!input.pressed && toolbar.portrait_pending);
    /* A logical screen and the physical scanout must agree at every
       pixel, including the clipped cursor, ring and scroll thumb. */
    static uint16_t logical[272 * 480], physical[512 * 272];
    for (int i = 0; i < 272 * 480; ++i) logical[i] = (uint16_t)(i * 127);
    /* Alternating aligned and unaligned rows, with guard pixels. */
    memset(physical, 0xab, sizeof(physical));
    psp_ui_copy_portrait(logical, physical + 1, 481);
    for (int y = 0; y < 272; ++y) {
        CHECK(physical[y * 481] == 0xabab);
        for (int x = 0; x < 480; ++x)
            CHECK(physical[1 + y * 481 + x] == logical[(479 - x) * 272 + y]);
    }
    memset(physical, 0xab, sizeof(physical));
    psp_ui_copy_portrait(logical, physical, 512);
    psp_ui_set_focus(&ui, true, 11, 319, 109, 16);
    ui.scroll_y = 320;
    ui.maximum_scroll_y = 800;
    ui.cursor_fade = 3;
    ui.cursor_shape = PSP_UI_CURSOR_POINTER;
    ui.loading = true;
    ui.progress_per_mille = 400;
    psp_ui_composite(&ui, physical, 480, 272, 512);
    ui.portrait = false;
    psp_ui_composite(&ui, logical, 272, 480, 272);
    for (int y = 0; y < 272; ++y) {
        for (int x = 0; x < 480; ++x)
            CHECK(physical[y * 512 + x] == logical[(479 - x) * 272 + y]);
        for (int x = 480; x < 512; ++x)
            CHECK(physical[y * 512 + x] == 0xabab);
    }
    return true;
}

static bool test_page_activation_activity(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t normal[WIDTH * HEIGHT], busy[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    ui.chrome_visible = false;
    ui.loading_phase = 30;
    ui.toast_frames = 0;
    psp_ui_composite(&ui, normal, WIDTH, HEIGHT, WIDTH);
    CHECK(psp_ui_set_page_activation(&ui, true)
          && !ui.loading && ui.page_activation_busy);
    psp_ui_composite(&ui, busy, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(normal, busy, sizeof(normal)) != 0);
    /* Activity uses the same three-row strip, never page pixels beneath it. */
    CHECK(memcmp(normal + 3 * WIDTH, busy + 3 * WIDTH,
                 sizeof(normal) - 3 * WIDTH * sizeof(uint16_t)) == 0);
    CHECK(psp_ui_set_page_activation(&ui, false));
    memset(busy, 0, sizeof(busy));
    psp_ui_composite(&ui, busy, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(normal, busy, sizeof(normal)) == 0);
    ui.page_gamepad_capture = true;
    CHECK(!psp_ui_set_page_activation(&ui, true)
          && !ui.page_activation_busy);
    ui.page_gamepad_capture = false;
    ui.screen = PSP_UI_SCREEN_HOME;
    CHECK(!psp_ui_set_page_activation(&ui, true));
    ui.screen = PSP_UI_SCREEN_PAGE;
    psp_ui_set_loading(&ui, true, 700);
    CHECK(psp_ui_set_page_activation(&ui, true)
          && psp_ui_set_page_activation(&ui, false)
          && ui.loading && ui.progress_per_mille == 700);
    /* A JS-handled click may return no native control/navigation action.
       Completion still removes its receipt, even with no intervening ticks. */
    psp_ui_set_loading(&ui, false, 1000);
    const char *receipt = "ACTION RECEIVED - OPENING...";
    psp_ui_show_status(&ui, receipt, 90);
    CHECK(psp_ui_set_page_activation(&ui, true));
    CHECK(psp_ui_finish_page_activation(&ui, receipt));
    CHECK(!ui.page_activation_busy && ui.toast_frames == 0);
    /* A real result must survive the receipt cleanup. */
    psp_ui_show_status(&ui, "REQUEST FAILED", 180);
    CHECK(psp_ui_set_page_activation(&ui, true));
    CHECK(psp_ui_finish_page_activation(&ui, receipt));
    CHECK(ui.toast_frames == 180 && strcmp(ui.status, "REQUEST FAILED") == 0);
    CHECK(!psp_ui_finish_page_activation(&ui, receipt));
    CHECK(!psp_ui_finish_page_activation(NULL, receipt));
    return true;
}

/* The retained top and bottom bars repaint when any input they draw from
   changes, and a return to earlier inputs paints the earlier pixels. */
static bool test_chrome_cache_follows_its_inputs(void)
{
    enum { W = 480, H = 272 };
    static uint16_t base[W * H], changed[W * H];
    PspUiState ui;
    psp_ui_init(&ui);
    ui.screen = PSP_UI_SCREEN_PAGE;
    ui.chrome_visible = true;
    ui.toast_frames = 0;
    psp_ui_set_page(&ui, "Example page", "https://example.org/a", true);
    psp_ui_set_scroll(&ui, 100, 4000);
    const PspUiState original = ui;
    memset(base, 0, sizeof(base));
    psp_ui_composite(&ui, base, W, H, W);
    for (unsigned change = 0; change < 6u; change++) {
        ui = original;
        switch (change) {
        case 0:
            snprintf(ui.url, sizeof(ui.url), "https://other.example/a");
            break;
        case 1: ui.secure = !ui.secure; break;
        case 2: ui.can_go_back = !ui.can_go_back; break;
        case 3: ui.scroll_y = 2000; break;
        case 4: ui.page_requests_blocked = 7; break;
        default:
            ui.focus_label_valid = true;
            snprintf(ui.focus_label, sizeof(ui.focus_label), "Search");
            break;
        }
        memset(changed, 0, sizeof(changed));
        psp_ui_composite(&ui, changed, W, H, W);
        if (memcmp(base, changed, sizeof(base)) == 0)
            fprintf(stderr, "chrome input %u did not repaint\n", change);
        CHECK(memcmp(base, changed, sizeof(base)) != 0);
        ui = original;
        memset(changed, 0, sizeof(changed));
        psp_ui_composite(&ui, changed, W, H, W);
        CHECK(memcmp(base, changed, sizeof(base)) == 0);
    }
    return true;
}

static bool test_focused_action_hint(void)
{
    enum { W = 480, H = 272 };
    static uint16_t ordinary[W * H], named[W * H], changed[W * H];
    PspUiState ui;
    psp_ui_init(&ui);
    ui.screen = PSP_UI_SCREEN_PAGE;
    ui.chrome_visible = true;
    ui.focus_label_valid = true;
    for (unsigned scale = 1; scale <= 2; scale++) {
        ui.browser_ui_scale = scale;
        ui.focus_label[0] = '\0';
        memset(ordinary, 0, sizeof(ordinary));
        psp_ui_composite(&ui, ordinary, W, H, W);
        snprintf(ui.focus_label, sizeof(ui.focus_label), "Like");
        memset(named, 0, sizeof(named));
        psp_ui_composite(&ui, named, W, H, W);
        CHECK(memcmp(ordinary, named, sizeof(ordinary)) != 0);
        CHECK(memcmp(ordinary, named, W * 240u * sizeof(uint16_t)) == 0);
        snprintf(ui.focus_label, sizeof(ui.focus_label), "Watch Later");
        memset(changed, 0, sizeof(changed));
        psp_ui_composite(&ui, changed, W, H, W);
        CHECK(memcmp(named, changed, sizeof(named)) != 0);
        ui.focus_label[0] = '\0';
        memset(changed, 0, sizeof(changed));
        psp_ui_composite(&ui, changed, W, H, W);
        CHECK(memcmp(ordinary, changed, sizeof(ordinary)) == 0);
    }
    return true;
}

/* The user's own YouTube Sign out ends with a short note over the Home
   page it lands on; the provider's rejection names YouTube instead. */
static bool test_signed_out_note(void)
{
    enum { W = 480, H = 272 };
    static uint16_t quiet[W * H], noted[W * H];
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_page(&ui, "YouTube", "https://www.youtube.com/", true);
    ui.chrome_visible = false;
    memset(quiet, 0, sizeof(quiet));
    psp_ui_composite(&ui, quiet, W, H, W);
    psp_ui_show_status(&ui, "SIGNED OUT", 180);
    ui.toast_entry_frames = 0;
    CHECK(strcmp(ui.status, "SIGNED OUT") == 0 && ui.toast_frames == 180);
    memset(noted, 0, sizeof(noted));
    psp_ui_composite(&ui, noted, W, H, W);
    CHECK(memcmp(quiet, noted, sizeof(quiet)) != 0);
    char sentence[] = "SIGNED OUT";
    psp_ui_status_sentence_case(sentence);
    CHECK(strcmp(sentence, "Signed out") == 0);
    return true;
}

static bool test_every_interface_language_fits_the_ui_state(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    ui.screen = PSP_UI_SCREEN_GLYPH_OPTIONS;
    ui.glyph_options_selection = 6u;
    for (unsigned language = 0; language < TILEFINCH_UI_LANGUAGE_COUNT; language++) {
        ui.ui_language = language;
        CHECK(ui.ui_language == language);
        PspUiInput input = {.pressed = PSP_UI_BUTTON_RIGHT};
        psp_ui_update(&ui, &input);
        CHECK(ui.ui_language == (language + 1u) % TILEFINCH_UI_LANGUAGE_COUNT);
        input.pressed = PSP_UI_BUTTON_CONFIRM;
        PspUiIntent intent = psp_ui_update(&ui, &input);
        CHECK(intent.setting.id == PSP_UI_SETTING_UI_LANGUAGE
            && intent.setting.value.unsigned_value == ui.ui_language);
    }
    return true;
}

/* The single loading strip is a dithered accent ramp: pixel x carries weight
   x*16/width between the two accent ends, offset by the ordered matrix. */
static bool test_loading_progress_ramp_pixels(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t pixels[WIDTH * HEIGHT];
    static const unsigned bayer_row2[4] = {3u, 11u, 1u, 9u};
    PspUiState ui;
    psp_ui_init(&ui);
    ui.toast_frames = 0;
    static uint16_t other[WIDTH * HEIGHT];
    psp_ui_set_loading(&ui, true, 650);
    ui.chrome_visible = false;
    ui.loading_phase = 30;
    psp_ui_composite(&ui, pixels, WIDTH, HEIGHT, WIDTH);
    ui.loading_phase = 100;
    psp_ui_composite(&ui, other, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(pixels, other, 3u * WIDTH * sizeof(*pixels)) == 0);
    psp_ui_set_loading(&ui, true, 1000);
    ui.chrome_visible = false;
    psp_ui_composite(&ui, pixels, WIDTH, HEIGHT, WIDTH);
    const PspUiThemePalette *palette = psp_ui_theme_palette(
        (BrowserChromeTheme) ui.chrome_theme);
    uint16_t from = palette->accent, to = palette->accent_high;
    unsigned fr = tilefinch_rgb565_red_code(from);
    unsigned fg = tilefinch_rgb565_green_code(from);
    unsigned fb = tilefinch_rgb565_blue_code(from);
    unsigned tr = tilefinch_rgb565_red_code(to);
    unsigned tg = tilefinch_rgb565_green_code(to);
    unsigned tb = tilefinch_rgb565_blue_code(to);
    for (unsigned x = 0; x < WIDTH; x++) {
        unsigned weight = x * 16u / WIDTH;
        unsigned threshold = bayer_row2[x & 3u];
        unsigned red = (tr * weight + fr * (16u - weight) + threshold) / 16u;
        unsigned green =
            (tg * weight + fg * (16u - weight) + threshold) / 16u;
        unsigned blue = (tb * weight + fb * (16u - weight) + threshold) / 16u;
        if (red > 31u) red = 31u;
        if (green > 63u) green = 63u;
        if (blue > 31u) blue = 31u;
        uint16_t expected = tilefinch_rgb565_pack_codes(red, green, blue);
        CHECK(pixels[2 * WIDTH + x] == expected);
    }
    for (unsigned chrome = 0; chrome < 2; chrome++) {
        unsigned top = chrome ? 39u : 0u;
        psp_ui_set_loading(&ui, false, 1000);
        psp_ui_set_loading(&ui, true, 650);
        ui.chrome_visible = chrome != 0;
        ui.loading_phase = 30;
        memset(pixels, 0, sizeof(pixels));
        psp_ui_composite(&ui, pixels, WIDTH, HEIGHT, WIDTH);
        ui.loading_phase = 100;
        memset(other, 0, sizeof(other));
        psp_ui_composite(&ui, other, WIDTH, HEIGHT, WIDTH);
        CHECK(memcmp(pixels + top * WIDTH, other + top * WIDTH,
                     3u * WIDTH * sizeof(*pixels)) == 0);
        psp_ui_set_loading(&ui, false, 1000);
        psp_ui_set_loading(&ui, true, -1);
        ui.chrome_visible = chrome != 0;
        ui.loading_phase = 30;
        memset(pixels, 0, sizeof(pixels));
        psp_ui_composite(&ui, pixels, WIDTH, HEIGHT, WIDTH);
        ui.loading_phase = 100;
        memset(other, 0, sizeof(other));
        psp_ui_composite(&ui, other, WIDTH, HEIGHT, WIDTH);
        CHECK(memcmp(pixels + top * WIDTH, other + top * WIDTH,
                     3u * WIDTH * sizeof(*pixels)) != 0);
    }
    return true;
}

/* The install sheet rings the app's theme-color swatch in the theme's muted
   text color, so a dark app color on a dark sheet still shows its edges. */
static bool test_offline_app_preview_swatch_outline(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t pixels[WIDTH * HEIGHT];
    PspUiOfflineAppPreview preview = {
        .estimated_bytes = 1024u * 1024u,
        .theme_color = UINT32_C(0x102b38),
        .captured_resources = 8,
        .theme_alpha = 255,
        .display_mode = 3,
        .theme_color_valid = true
    };
    snprintf(preview.name, sizeof(preview.name), "Swatch app");
    const uint16_t swatch = tilefinch_rgb565_pack_u8(0x10, 0x2b, 0x38);
    static const BrowserChromeTheme themes[] = {
        BROWSER_CHROME_THEME_FINCH, BROWSER_CHROME_THEME_LIGHT
    };
    for (size_t at = 0; at < sizeof(themes) / sizeof(themes[0]); at++) {
        PspUiState ui;
        psp_ui_init(&ui);
        ui.toast_frames = 0;
        ui.chrome_theme = themes[at];
        psp_ui_show_offline_app_preview(&ui, &preview);
        ui.overlay_animation_frames = 0;
        ui.overlay_motion = 0;
        memset(pixels, 0, sizeof(pixels));
        psp_ui_composite(&ui, pixels, WIDTH, HEIGHT, WIDTH);
        uint16_t ring = psp_ui_theme_palette(themes[at])->text_muted;
        CHECK(ring != swatch);
        /* Sheet at (42, 12); swatch 24x14 at (+16, +151), ring 1 px out. */
        int left = 42 + 15, top = 12 + 150, right = left + 25,
            bottom = top + 15;
        CHECK(pixels[(top + 8) * WIDTH + left] == ring
              && pixels[(top + 8) * WIDTH + right] == ring
              && pixels[top * WIDTH + left + 12] == ring
              && pixels[bottom * WIDTH + left + 12] == ring);
        CHECK(pixels[(top + 8) * WIDTH + left + 1] == swatch
              && pixels[(top + 8) * WIDTH + right - 1] == swatch);
    }
    return true;
}

/* The Library's app-color strip gets the same muted ring, on the selected
   row's focus surface and on a plain row alike. */
static bool test_library_app_strip_outline(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t pixels[WIDTH * HEIGHT];
    static PspUiCollectionsView view;
    memset(&view, 0, sizeof(view));
    view.section = PSP_UI_COLLECTION_SAVED;
    view.count = 2;
    const uint16_t strip = tilefinch_rgb565_pack_u8(0x10, 0x2b, 0x38);
    for (size_t at = 0; at < view.count; at++) {
        view.rows[at].title = "Strip app";
        view.rows[at].detail = "example.org";
        view.rows[at].is_web_app = true;
        view.rows[at].app_theme_valid = true;
        view.rows[at].app_theme_rgb565 = strip;
    }
    static const BrowserChromeTheme themes[] = {
        BROWSER_CHROME_THEME_FINCH, BROWSER_CHROME_THEME_LIGHT
    };
    for (size_t at = 0; at < sizeof(themes) / sizeof(themes[0]); at++) {
        PspUiState ui;
        psp_ui_init(&ui);
        ui.toast_frames = 0;
        ui.chrome_theme = themes[at];
        psp_ui_show_collections(&ui, PSP_UI_COLLECTION_SAVED);
        psp_ui_set_collections(&ui, &view);
        CHECK(ui.collections_selection == 0);
        memset(pixels, 0, sizeof(pixels));
        psp_ui_composite(&ui, pixels, WIDTH, HEIGHT, WIDTH);
        uint16_t ring = psp_ui_theme_palette(themes[at])->text_muted;
        CHECK(ring != strip);
        /* Rows at x 16, y 46 + 35n; strip 5x22 at (+8, +7), ring 1 px out.
           Row 0 is selected, row 1 is not. */
        for (int row = 0; row < 2; row++) {
            int left = 16 + 7, top = 46 + 35 * row + 6, right = left + 6,
                bottom = top + 23;
            CHECK(pixels[(top + 11) * WIDTH + left] == ring
                  && pixels[(top + 11) * WIDTH + right] == ring
                  && pixels[top * WIDTH + left + 3] == ring
                  && pixels[bottom * WIDTH + left + 3] == ring);
            CHECK(pixels[(top + 11) * WIDTH + left + 1] == strip
                  && pixels[(top + 11) * WIDTH + right - 1] == strip);
            /* Clear of the focus bar and of the title text beside it. */
            CHECK(pixels[(top + 11) * WIDTH + left - 1] != ring
                  && pixels[(top + 11) * WIDTH + right + 1] != ring);
        }
    }
    return true;
}

static bool test_priority_menu_during_page_work(void)
{
    PspUiState live;
    psp_ui_init(&live);
    psp_ui_set_page(&live, "Old page", "https://page.test/old", true);
    PspUiState snapshot = live;
    /* Cursor-only supervision must not undo a concurrent loading reveal,
       nor a lifecycle transition to another native surface. */
    live.chrome_visible = false;
    snapshot = live;
    psp_ui_set_loading(&live, true, 100);
    psp_ui_adopt_priority(&live, &snapshot, PSP_UI_SCREEN_PAGE, false);
    CHECK(live.chrome_visible && live.loading);
    live.screen = PSP_UI_SCREEN_HOME;
    psp_ui_adopt_priority(&live, &snapshot, PSP_UI_SCREEN_PAGE, false);
    CHECK(live.screen == PSP_UI_SCREEN_HOME);
    live.screen = PSP_UI_SCREEN_PAGE;
    live.chrome_visible = false;
    psp_ui_set_navigation_target(&live, "https://page.test/next");
    CHECK(live.loading && live.chrome_visible && live.progress_per_mille == -1);
    live.chrome_visible = false;
    psp_ui_set_loading(&live, true, 200);
    CHECK(!live.chrome_visible); /* Continuation still respects Triangle. */
    live.chrome_visible = true;
    snapshot = live;
    PspUiInput input = { .pressed = PSP_UI_BUTTON_MENU,
        .analog_x = 128, .analog_y = 128, .elapsed_ms = 16 };
    CHECK(psp_ui_update_priority(&snapshot, &input)
          && snapshot.screen == PSP_UI_SCREEN_MENU
          && psp_ui_page_work_paused(&snapshot));
    input.pressed = PSP_UI_BUTTON_DOWN;
    for (unsigned at = 0; at < 4; at++)
        CHECK(psp_ui_update_priority(&snapshot, &input));
    CHECK(snapshot.menu_selection == 4u);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    CHECK(psp_ui_update_priority(&snapshot, &input)
          && snapshot.screen == PSP_UI_SCREEN_OPTIONS);
    input.pressed = PSP_UI_BUTTON_DOWN;
    CHECK(psp_ui_update_priority(&snapshot, &input)
          && snapshot.options_group_selection == 1u);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    CHECK(psp_ui_update_priority(&snapshot, &input)
          && snapshot.screen == PSP_UI_SCREEN_MENU);
    /* A page transaction may have replaced metadata while the menu was up. */
    psp_ui_set_page(&live, "New page", "https://page.test/new", true);
    live.scroll_y = 123;
    psp_ui_adopt_priority(&live, &snapshot, PSP_UI_SCREEN_PAGE, true);
    CHECK(live.screen == PSP_UI_SCREEN_MENU && live.menu_selection == 4u
          && strcmp(live.url, "https://page.test/new") == 0
          && live.scroll_y == 123);
    input.pressed = PSP_UI_BUTTON_MENU;
    CHECK(psp_ui_update_priority(&live, &input)
          && live.screen == PSP_UI_SCREEN_PAGE
          && !psp_ui_page_work_paused(&live));
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    bool chrome = live.chrome_visible;
    PspUiToolbarInputState toolbar = {0};
    input.held = PSP_UI_BUTTON_TOOLBAR;
    CHECK(!psp_ui_filter_toolbar_input(&toolbar, &input, true, 1000));
    CHECK(!psp_ui_update_priority(&live, &input) && live.chrome_visible == chrome);
    snapshot = live; /* The supervisor owns the release. */
    input.pressed = input.held = 0;
    CHECK(!psp_ui_filter_toolbar_input(&toolbar, &input, true, 1100));
    CHECK(psp_ui_update_priority(&snapshot, &input));
    psp_ui_adopt_priority(&live, &snapshot, PSP_UI_SCREEN_PAGE, chrome);
    input.pressed = 0;
    CHECK(!psp_ui_filter_toolbar_input(&toolbar, &input, true, 1116));
    CHECK(input.pressed == 0 && live.chrome_visible != chrome);
    chrome = live.chrome_visible;
    input.pressed = input.held = PSP_UI_BUTTON_TOOLBAR;
    CHECK(!psp_ui_filter_toolbar_input(&toolbar, &input, true, 1200));
    CHECK(psp_ui_filter_toolbar_input(&toolbar, &input, true, 1900));
    CHECK(input.pressed == 0 && live.chrome_visible == chrome);
    input.pressed = input.held = 0;
    CHECK(!psp_ui_filter_toolbar_input(&toolbar, &input, true, 2000));
    CHECK(input.pressed == 0 && live.chrome_visible == chrome);
    live.analog_cursor_enabled = true;
    input.pressed = 0;
    input.analog_x = 255;
    int x = live.cursor_x_milli;
    CHECK(psp_ui_update_priority(&live, &input) && live.cursor_x_milli > x);
    input.analog_x = 128;
    input.pressed = PSP_UI_BUTTON_MENU;
    CHECK(psp_ui_update_priority(&live, &input));
    live.menu_selection = 0u; /* Home requires ordinary lifecycle dispatch. */
    snapshot = live;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    CHECK(!psp_ui_update_priority(&live, &input)
          && memcmp(&live, &snapshot, sizeof(live)) == 0);
    input.pressed = PSP_UI_BUTTON_MENU | PSP_UI_BUTTON_CONFIRM;
    CHECK(!psp_ui_update_priority(&live, &input)
          && memcmp(&live, &snapshot, sizeof(live)) == 0);
    live.page_gamepad_capture = true;
    input.pressed = PSP_UI_BUTTON_MENU;
    CHECK(!psp_ui_update_priority(&live, &input));
    return true;
}

static bool test_input_mapping_and_menu(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    ui.javascript_enabled = true;
    ui.site_javascript_enabled = true;
    ui.site_data_allowed = true;
    CHECK(!ui.experimental_voice_input
          && ui.screen == PSP_UI_SCREEN_PAGE
          && ui.content_blocker_mode == CONTENT_BLOCKER_BASIC
          && ui.content_blocker_cosmetic_hiding
          && ui.cookie_banner_hidden);
    PspUiInput input = {
        .pressed = PSP_UI_BUTTON_DOWN,
        .analog_x = 128,
        .analog_y = 128
    };
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_FOCUS_DOWN);
    CHECK(!psp_ui_intent_has_predispatch_visual(&intent));
    input.pressed = PSP_UI_BUTTON_UP;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_FOCUS_UP);
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_FOCUS_LEFT);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_FOCUS_RIGHT);

    input.pressed = PSP_UI_BUTTON_MENU;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_MENU && ui.chrome_visible);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_HOME
          && ui.screen == PSP_UI_SCREEN_PAGE);

    PspUiTabsView tabs = {
        .count = 2,
        .active_index = 0,
        .can_create = true
    };
    snprintf(tabs.titles[0], sizeof(tabs.titles[0]), "Wikipedia");
    snprintf(tabs.titles[1], sizeof(tabs.titles[1]), "YouTube");
    psp_ui_set_tabs(&ui, &tabs);
    input.pressed = PSP_UI_BUTTON_MENU;
    intent = psp_ui_update(&ui, &input);
    ui.menu_selection = 2;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE_TOOLS);
    ui.menu_selection = 1;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_TOGGLE_READER
          && ui.screen == PSP_UI_SCREEN_PAGE);

    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 2;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 2;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_TOGGLE_BASIC
          && ui.screen == PSP_UI_SCREEN_PAGE);

    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 2;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 6;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE_INFORMATION);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_SITE_CONTROLS);
    psp_ui_set_page(&ui, "Publisher", "https://publisher.example/", true);
    ui.menu_selection = 0;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.site_javascript_enabled
          && intent.setting.id == PSP_UI_SETTING_SITE_JAVASCRIPT
          && !intent.setting.value.boolean);
    ui.menu_selection = 1;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.content_blocker_site_allowed
          && intent.setting.id
                 == PSP_UI_SETTING_CONTENT_BLOCKER_SITE_ALLOWED);
    ui.menu_selection = 3;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_TOGGLE_READER_SITE
          && ui.screen == PSP_UI_SCREEN_SITE_CONTROLS);

    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 1;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_TABS
          && ui.tab_selection == 0);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.tab_selection == 1
          && psp_ui_intent_predispatch_is_complete(&intent));
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_SWITCH_TAB
          && intent.tab_index == 1
          && ui.screen == PSP_UI_SCREEN_PAGE);
    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 1;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    (void) psp_ui_update(&ui, &input);
    ui.tab_selection = 2;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_NEW_TAB);
    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 1;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    (void) psp_ui_update(&ui, &input);
    ui.tab_selection = 1;
    input.pressed = PSP_UI_BUTTON_RELOAD;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_CLOSE_TAB
          && intent.tab_index == 1);

    /* Library is one native destination; L/R owns its five sections. */
    input.pressed = PSP_UI_BUTTON_MENU;
    intent = psp_ui_update(&ui, &input);
    ui.menu_selection = 3;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_SHOW_OFFLINE
          && ui.screen == PSP_UI_SCREEN_PAGE);

    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 2;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 4;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_SAVE_FOR_LATER);

    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 2;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 7;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_INSTALL_OFFLINE_APP);

    PspUiOfflineAppPreview app_preview = {
        .estimated_bytes = 180u * 1024u,
        .theme_color = UINT32_C(0x123456),
        .captured_resources = 7,
        .unavailable_resources = 2,
        .theme_alpha = 255,
        .display_mode = 2,
        .operation = 1,
        .theme_color_valid = true
    };
    snprintf(app_preview.name, sizeof(app_preview.name), "Pocket game");
    psp_ui_show_offline_app_preview(&ui, &app_preview);
    CHECK(ui.screen == PSP_UI_SCREEN_OFFLINE_APP_PREVIEW
          && ui.offline_app_preview == &app_preview);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_CONFIRM_OFFLINE_APP
          && ui.screen == PSP_UI_SCREEN_PAGE);
    psp_ui_show_offline_app_preview(&ui, &app_preview);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_CANCEL_OFFLINE_APP
          && ui.screen == PSP_UI_SCREEN_PAGE_TOOLS);

    /* The recompile offer from Library > Saved: X recompiles, Square opens
       anyway, Circle goes back; each answer returns to the Library. */
    PspUiState *saved_ui = malloc(sizeof(*saved_ui));
    CHECK(saved_ui != NULL);
    *saved_ui = ui;
    PspUiOfflineAppPreview recompile_offer = app_preview;
    recompile_offer.operation = PSP_UI_OFFLINE_APP_RECOMPILE;
    recompile_offer.captured_resources = 4;
    static const uint32_t answers[3] = {
        PSP_UI_BUTTON_CONFIRM, PSP_UI_BUTTON_RELOAD, PSP_UI_BUTTON_CANCEL
    };
    static const PspUiAction expected[3] = {
        PSP_UI_ACTION_RECOMPILE_OFFLINE_APP,
        PSP_UI_ACTION_OPEN_OFFLINE_APP_ANYWAY,
        PSP_UI_ACTION_CANCEL_OFFLINE_APP
    };
    for (size_t answer = 0; answer < 3u; answer++) {
        psp_ui_show_collections(&ui, PSP_UI_COLLECTION_SAVED);
        psp_ui_show_offline_app_offer(&ui, &recompile_offer);
        CHECK(ui.screen == PSP_UI_SCREEN_OFFLINE_APP_PREVIEW);
        if (answer == 0u) {
            static uint16_t offer_pixels[480 * 272];
            psp_ui_composite(&ui, offer_pixels, 480, 272, 480);
        }
        input.pressed = PSP_UI_BUTTON_UP;
        intent = psp_ui_update(&ui, &input);
        CHECK(intent.action == PSP_UI_ACTION_NONE
              && ui.screen == PSP_UI_SCREEN_OFFLINE_APP_PREVIEW);
        input.pressed = answers[answer];
        intent = psp_ui_update(&ui, &input);
        CHECK(intent.action == expected[answer]
              && ui.screen == PSP_UI_SCREEN_COLLECTIONS
              && ui.offline_app_preview == NULL);
    }
    ui = *saved_ui;
    free(saved_ui);

    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 2;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 3;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_TOGGLE_BOOKMARK);

    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 2;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 5;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_SCREENSHOT);

    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 2;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 0;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_OPEN_FIND
          && ui.screen == PSP_UI_SCREEN_PAGE);
    PspUiFindView find_view = {
        .query = "portable",
        .match_count = 12,
        .selected = 3,
        .truncated = false
    };
    psp_ui_set_find(&ui, &find_view);
    CHECK(ui.screen == PSP_UI_SCREEN_FIND && ui.find_view == &find_view);
    input.pressed = PSP_UI_BUTTON_DOWN;
    input.held = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_FIND_NEXT
          && !psp_ui_intent_has_predispatch_visual(&intent));
    input.pressed = 0;
    input.elapsed_ms = 64;
    for (size_t repeat_frame = 0; repeat_frame < 5; repeat_frame++) {
        intent = psp_ui_update(&ui, &input);
        CHECK(intent.action == PSP_UI_ACTION_NONE);
    }
    input.elapsed_ms = 40;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_FIND_NEXT);
    input.held = 0;
    input.elapsed_ms = 16;
    input.pressed = PSP_UI_BUTTON_UP;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_FIND_PREVIOUS);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_FIND_EDIT
          && ui.screen == PSP_UI_SCREEN_PAGE && ui.find_view == NULL);
    psp_ui_set_find(&ui, &find_view);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_FIND_CLOSE
          && ui.screen == PSP_UI_SCREEN_PAGE && ui.find_view == NULL
          && !psp_ui_intent_has_predispatch_visual(&intent));

    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    ui.menu_selection = 4;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTIONS);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTION_ITEMS
          && ui.options_selection == 0);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.browser_ui_scale == 2 && intent.visual_changed
          && intent.setting.id == PSP_UI_SETTING_BROWSER_UI_SCALE
          && intent.setting.value.unsigned_value == 2);
    CHECK(!psp_ui_intent_predispatch_is_complete(&intent));
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 1);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.setting.id == PSP_UI_SETTING_PAGE_FONT_PERCENT
          && intent.setting.value.unsigned_value == 125
          && ui.page_font_percent == 125);
    /* Text size steps through the smaller sizes and wraps at both ends. */
    static const unsigned font_left[] = {100, 80, 70, 60, 150, 125};
    for (size_t i = 0; i < sizeof(font_left) / sizeof(font_left[0]); i++) {
        input.pressed = PSP_UI_BUTTON_LEFT;
        intent = psp_ui_update(&ui, &input);
        CHECK(intent.setting.id == PSP_UI_SETTING_PAGE_FONT_PERCENT
              && ui.page_font_percent == font_left[i]);
    }
    /* Page zoom is shown right after the text size, though its index is
       the last one. It cycles through the zoom steps from 100%. */
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 53 && ui.page_zoom_percent == 100);
    static const unsigned zoom_right[] = {110, 125, 150, 50, 67};
    for (size_t i = 0; i < sizeof(zoom_right) / sizeof(zoom_right[0]); i++) {
        input.pressed = PSP_UI_BUTTON_RIGHT;
        intent = psp_ui_update(&ui, &input);
        CHECK(intent.setting.id == PSP_UI_SETTING_PAGE_ZOOM
              && intent.setting.value.unsigned_value == zoom_right[i]
              && ui.page_zoom_percent == zoom_right[i]
              && intent.visual_changed);
    }
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.page_zoom_percent == 50);
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.page_zoom_percent == 150);
    input.pressed = PSP_UI_BUTTON_UP;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 1);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 53);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 2);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.reader_font_serif
          && intent.setting.id == PSP_UI_SETTING_READER_FONT
          && intent.setting.value.reader_font == BROWSER_READER_FONT_SERIF);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 3);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.remember_reader_site_scale
          && intent.setting.id
                 == PSP_UI_SETTING_REMEMBER_READER_SITE_SCALE
          && intent.setting.value.boolean);
    ui.options_selection = 37;
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.reader_auto_mode
          && intent.setting.id == PSP_UI_SETTING_READER_AUTO_MODE
          && intent.setting.value.boolean);
    ui.options_selection = 39;
    CHECK(!ui.save_playback_positions);
    ui.options_selection = 40;
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.save_playback_positions
          && intent.setting.id == PSP_UI_SETTING_SAVE_PLAYBACK_POSITIONS
          && intent.setting.value.boolean);
    ui.options_selection = 41;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.setting.id == PSP_UI_SETTING_CLEAR_PLAYBACK_POSITIONS);
    ui.options_selection = 42;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.save_diagnostic_reports
          && intent.setting.id == PSP_UI_SETTING_SAVE_DIAGNOSTIC_REPORTS
          && intent.setting.value.boolean);
    ui.options_selection = 39;
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.gamepad_circle_primary
          && intent.setting.id == PSP_UI_SETTING_GAMEPAD_FACE_MAPPING
          && intent.setting.value.gamepad_face_mapping
                 == TILEFINCH_GAMEPAD_FACE_O_PRIMARY);
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.gamepad_circle_primary
          && intent.setting.value.gamepad_face_mapping
                 == TILEFINCH_GAMEPAD_FACE_X_PRIMARY);
    /* Basic view fallback (appended row): Automatic -> Ask -> Off ->
       Automatic, and back. */
    CHECK(ui.basic_fallback_mode == BROWSER_BASIC_FALLBACK_AUTOMATIC);
    ui.options_selection = 43;
    static const BrowserBasicFallbackMode fallback_cycle[] = {
        BROWSER_BASIC_FALLBACK_ASK, BROWSER_BASIC_FALLBACK_OFF,
        BROWSER_BASIC_FALLBACK_AUTOMATIC
    };
    for (size_t step = 0; step < 3u; step++) {
        input.pressed = PSP_UI_BUTTON_RIGHT;
        intent = psp_ui_update(&ui, &input);
        CHECK(intent.setting.id == PSP_UI_SETTING_BASIC_FALLBACK
              && intent.setting.value.basic_fallback_mode
                     == fallback_cycle[step]
              && ui.basic_fallback_mode == fallback_cycle[step]);
    }
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.setting.id == PSP_UI_SETTING_BASIC_FALLBACK
          && ui.basic_fallback_mode == BROWSER_BASIC_FALLBACK_OFF);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.basic_fallback_mode == BROWSER_BASIC_FALLBACK_AUTOMATIC);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTIONS
          && ui.options_group_selection == 0);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTION_ITEMS
          && ui.options_selection == 9);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.danzeff_text_input
          && intent.setting.id == PSP_UI_SETTING_TEXT_ENTRY_MODE
          && intent.setting.value.text_entry_mode
                 == BROWSER_TEXT_ENTRY_DANZEFF);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.danzeff_text_input
          && intent.setting.id == PSP_UI_SETTING_TEXT_ENTRY_MODE
          && intent.setting.value.text_entry_mode
                 == BROWSER_TEXT_ENTRY_OSK);
    ui.options_selection = 4;
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.custom_homepage_enabled
          && intent.setting.id == PSP_UI_SETTING_CUSTOM_HOMEPAGE
          && intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 5);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.history_enabled
          && intent.setting.id == PSP_UI_SETTING_HISTORY
          && intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 6);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.restore_last_page
          && intent.setting.id == PSP_UI_SETTING_RESTORE_LAST_PAGE
          && intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 7);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.tab_hibernation_enabled
          && intent.setting.id == PSP_UI_SETTING_TAB_HIBERNATION
          && intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTIONS
          && ui.options_group_selection == 1);
    ui.options_group_selection = 6;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS
          && ui.experimental_options_selection == 0
          && ui.overlay_motion == 1u
          && intent.voice_component_probe_requested);
    CHECK(!ui.youtube_channel_switching);
    input.pressed = PSP_UI_BUTTON_UP;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.youtube_channel_switching
          && intent.setting.id == PSP_UI_SETTING_YOUTUBE_CHANNEL_SWITCHING
          && intent.setting.value.boolean);
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.youtube_channel_switching
          && intent.setting.id == PSP_UI_SETTING_YOUTUBE_CHANNEL_SWITCHING
          && !intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.experimental_options_selection == 0u);
    psp_ui_set_voice_component(
        &ui, PSP_UI_VOICE_COMPONENT_NOT_INSTALLED, -1);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(!intent.voice_component_primary_requested
          && !ui.experimental_voice_input
          && ui.experimental_options_selection == 1);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.voice_component_primary_requested);
    ui.experimental_options_selection = 0;
    psp_ui_set_voice_component(
        &ui, PSP_UI_VOICE_COMPONENT_READY, -1);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.experimental_voice_input
          && intent.setting.id == PSP_UI_SETTING_EXPERIMENTAL_VOICE
          && intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.experimental_options_selection == 1);
    psp_ui_set_voice_component(
        &ui, PSP_UI_VOICE_COMPONENT_DOWNLOADING, 500);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.voice_component_cancel_requested);
    psp_ui_set_voice_component(
        &ui, PSP_UI_VOICE_COMPONENT_READY, -1);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.voice_component_remove_confirmation
          && !intent.voice_component_remove_requested);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.voice_component_remove_confirmation
          && intent.voice_component_remove_requested);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.experimental_options_selection == 2);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.experimental_options_selection == 3);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.adaptive_voice_memory
          && intent.setting.id == PSP_UI_SETTING_ADAPTIVE_VOICE_MEMORY
          && intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.experimental_options_selection == 4);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.update_channel == BROWSER_UPDATE_CHANNEL_BETA
          && intent.setting.id == PSP_UI_SETTING_UPDATE_CHANNEL
          && intent.setting.value.update_channel
                 == BROWSER_UPDATE_CHANNEL_BETA);
    ui.developer_update_available = true;
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.update_channel == BROWSER_UPDATE_CHANNEL_DEVELOPER
          && intent.setting.value.update_channel
                 == BROWSER_UPDATE_CHANNEL_DEVELOPER);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.experimental_options_selection == 5);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_EDIT_DEVELOPER_URL
          && ui.screen == PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTIONS
          && ui.options_group_selection == 6
          && ui.overlay_motion == 2u);
    ui.options_group_selection = 1;
    CHECK(ui.options_group_selection == 1);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    ui.options_selection = 9;
    CHECK(ui.options_selection == 9);
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.danzeff_text_input
          && intent.setting.id == PSP_UI_SETTING_TEXT_ENTRY_MODE
          && intent.setting.value.text_entry_mode
                 == BROWSER_TEXT_ENTRY_DANZEFF);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 10);
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.analog_cursor_enabled
          && intent.setting.id == PSP_UI_SETTING_ANALOG_CURSOR
          && !intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 11);
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.javascript_enabled
          && intent.setting.id == PSP_UI_SETTING_JAVASCRIPT
          && !intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 13);
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.search_engine == BROWSER_SEARCH_DUCKDUCKGO
          && intent.setting.id == PSP_UI_SETTING_SEARCH_ENGINE
          && intent.setting.value.search_engine
                 == BROWSER_SEARCH_DUCKDUCKGO);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(!strcmp(psp_ui_action_name(intent.action), "edit-search-url")
          && ui.screen == PSP_UI_SCREEN_OPTION_ITEMS
          && ui.search_engine == BROWSER_SEARCH_DUCKDUCKGO);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.setting.id == PSP_UI_SETTING_QUICK_LEFT
          && intent.setting.value.unsigned_value == QUICK_SEARCH_WIKIPEDIA
          && ui.quick_left == QUICK_SEARCH_WIKIPEDIA);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.setting.id == PSP_UI_SETTING_QUICK_RIGHT
          && intent.setting.value.unsigned_value == QUICK_SEARCH_PROVIDER
          && ui.quick_right == QUICK_SEARCH_PROVIDER);
    input.pressed = PSP_UI_BUTTON_UP;
    (void) psp_ui_update(&ui, &input);
    (void) psp_ui_update(&ui, &input);
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 13);
    ui.has_search_url = true;
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.search_engine == BROWSER_SEARCH_CUSTOM
          && intent.setting.value.search_engine == BROWSER_SEARCH_CUSTOM);
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.search_engine == BROWSER_SEARCH_GOOGLE);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_UP;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTIONS
          && ui.options_group_selection == 0);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    ui.options_selection = 14;
    CHECK(ui.options_selection == 14);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.color_mode == BROWSER_COLOR_MODE_LIGHT
          && intent.setting.id == PSP_UI_SETTING_COLOR_MODE
          && intent.setting.value.color_mode
                 == BROWSER_COLOR_MODE_LIGHT);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 15);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.chrome_theme == BROWSER_CHROME_THEME_OCEAN
          && intent.setting.id == PSP_UI_SETTING_CHROME_THEME
          && intent.setting.value.chrome_theme
                 == BROWSER_CHROME_THEME_OCEAN);
    /* Left/right remains a fast built-in cycle. Downloaded files are
       deliberately behind X so an absent file cannot be selected by an
       accidental horizontal press. */
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.chrome_theme == BROWSER_CHROME_THEME_PLUM);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.chrome_theme == BROWSER_CHROME_THEME_EMBER);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.chrome_theme == BROWSER_CHROME_THEME_LIGHT);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.chrome_theme == BROWSER_CHROME_THEME_FINCH);
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.chrome_theme == BROWSER_CHROME_THEME_LIGHT);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_THEME_OPTIONS
          && intent.theme_catalog_probe_requested);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTION_ITEMS
          && intent.theme_catalog_closed);
    /* CPU ambient motion is retired and no longer occupies an Options row. */
    CHECK(ui.options_selection == 15);
    ui.options_selection = 16;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_GLYPH_OPTIONS
          && intent.glyph_component_probe_requested);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.glyph_language == BROWSER_GLYPH_LANGUAGE_JAPANESE
          && intent.setting.id == PSP_UI_SETTING_GLYPH_LANGUAGE
          && intent.setting.value.glyph_language
                 == BROWSER_GLYPH_LANGUAGE_JAPANESE);
    static const BrowserGlyphLanguage glyph_cycle[] = {
        BROWSER_GLYPH_LANGUAGE_CHINESE_SIMPLIFIED,
        BROWSER_GLYPH_LANGUAGE_CHINESE_TRADITIONAL,
        BROWSER_GLYPH_LANGUAGE_KOREAN,
        BROWSER_GLYPH_LANGUAGE_CYRILLIC,
        BROWSER_GLYPH_LANGUAGE_LATIN_EXTENDED,
        BROWSER_GLYPH_LANGUAGE_ARABIC,
        BROWSER_GLYPH_LANGUAGE_HEBREW,
        BROWSER_GLYPH_LANGUAGE_DEVANAGARI,
        BROWSER_GLYPH_LANGUAGE_BENGALI_ASSAMESE,
        BROWSER_GLYPH_LANGUAGE_EMBEDDED
    };
    for (size_t glyph = 0;
         glyph < sizeof(glyph_cycle) / sizeof(glyph_cycle[0]); glyph++) {
        input.pressed = PSP_UI_BUTTON_RIGHT;
        intent = psp_ui_update(&ui, &input);
        CHECK(ui.glyph_language == (unsigned) glyph_cycle[glyph]
              && intent.setting.id == PSP_UI_SETTING_GLYPH_LANGUAGE
              && intent.setting.value.glyph_language == glyph_cycle[glyph]);
    }
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.glyph_language == BROWSER_GLYPH_LANGUAGE_BENGALI_ASSAMESE
          && intent.setting.value.glyph_language
                 == BROWSER_GLYPH_LANGUAGE_BENGALI_ASSAMESE);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.glyph_language == BROWSER_GLYPH_LANGUAGE_EMBEDDED);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.color_emoji
          && intent.setting.id == PSP_UI_SETTING_COLOR_EMOJI
          && intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTION_ITEMS
          && ui.options_selection == 16);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTIONS
          && ui.options_group_selection == 1);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    ui.options_selection = 18;
    CHECK(ui.options_selection == 18);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.youtube_240p
          && intent.setting.id == PSP_UI_SETTING_YOUTUBE_QUALITY
          && intent.setting.value.youtube_quality
                 == BROWSER_YOUTUBE_QUALITY_240P);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 19);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.youtube_audio_only
          && intent.setting.id == PSP_UI_SETTING_YOUTUBE_AUDIO_ONLY
          && intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 20);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.youtube_compact_results
          && intent.setting.id
                 == PSP_UI_SETTING_YOUTUBE_COMPACT_RESULTS
          && !intent.setting.value.boolean);
    /* Channel banners is shown right after YouTube results, though its
       index is the last one; Show by default, X hides banners. */
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 52 && ui.youtube_channel_banners);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.youtube_channel_banners
          && intent.setting.id
                 == PSP_UI_SETTING_YOUTUBE_CHANNEL_BANNERS
          && !intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_UP;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 20);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.youtube_system_language);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.youtube_system_language && intent.setting.value.boolean
          && intent.setting.id == PSP_UI_SETTING_YOUTUBE_SYSTEM_LANGUAGE);
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.youtube_system_language && !intent.setting.value.boolean
          && intent.setting.id == PSP_UI_SETTING_YOUTUBE_SYSTEM_LANGUAGE);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 21);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.video_startup_buffering
          && intent.setting.id
                 == PSP_UI_SETTING_VIDEO_STARTUP_BUFFERING
          && intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 22);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.resume_offline_downloads
          && intent.setting.id
                 == PSP_UI_SETTING_RESUME_OFFLINE_DOWNLOADS
          && intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_VIDEO_LANGUAGE_OPTIONS
          && ui.data_options_selection == 0u);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.video_language == BROWSER_VIDEO_LANGUAGE_ORIGINAL
          && intent.setting.id == PSP_UI_SETTING_VIDEO_LANGUAGE
          && intent.setting.value.video_language
                 == BROWSER_VIDEO_LANGUAGE_ORIGINAL);
    for (unsigned expected = BROWSER_VIDEO_LANGUAGE_ENGLISH;
         expected < BROWSER_VIDEO_LANGUAGE_COUNT; expected++) {
        input.pressed = PSP_UI_BUTTON_RIGHT;
        intent = psp_ui_update(&ui, &input);
        CHECK(ui.video_language == expected
              && intent.setting.id == PSP_UI_SETTING_VIDEO_LANGUAGE);
    }
    input.pressed = PSP_UI_BUTTON_RIGHT;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.video_language == BROWSER_VIDEO_LANGUAGE_SYSTEM);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.subtitle_language == BROWSER_SUBTITLE_LANGUAGE_SAME_AS_AUDIO
          && intent.setting.id == PSP_UI_SETTING_SUBTITLE_LANGUAGE
          && intent.setting.value.subtitle_language
                 == BROWSER_SUBTITLE_LANGUAGE_SAME_AS_AUDIO);
    for (unsigned expected = BROWSER_SUBTITLE_LANGUAGE_ENGLISH;
         expected < BROWSER_SUBTITLE_LANGUAGE_COUNT; expected++) {
        input.pressed = PSP_UI_BUTTON_RIGHT;
        intent = psp_ui_update(&ui, &input);
        CHECK(ui.subtitle_language == expected
              && intent.setting.id == PSP_UI_SETTING_SUBTITLE_LANGUAGE);
    }
    input.pressed = PSP_UI_BUTTON_RIGHT;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.subtitle_language == BROWSER_SUBTITLE_LANGUAGE_SYSTEM);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.alternate_language == BROWSER_ALTERNATE_LANGUAGE_ENGLISH
          && intent.setting.id == PSP_UI_SETTING_ALTERNATE_LANGUAGE
          && intent.setting.value.alternate_language
                 == BROWSER_ALTERNATE_LANGUAGE_ENGLISH);
    for (unsigned expected = BROWSER_ALTERNATE_LANGUAGE_SPANISH;
         expected < BROWSER_ALTERNATE_LANGUAGE_COUNT; expected++) {
        input.pressed = PSP_UI_BUTTON_RIGHT;
        intent = psp_ui_update(&ui, &input);
        CHECK(ui.alternate_language == expected
              && intent.setting.id == PSP_UI_SETTING_ALTERNATE_LANGUAGE);
    }
    input.pressed = PSP_UI_BUTTON_RIGHT;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.alternate_language == BROWSER_ALTERNATE_LANGUAGE_NONE);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.subtitle_size == BROWSER_SUBTITLE_SIZE_SMALL
          && intent.setting.id == PSP_UI_SETTING_SUBTITLE_SIZE
          && intent.setting.value.subtitle_size
                 == BROWSER_SUBTITLE_SIZE_SMALL);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.subtitle_background == BROWSER_SUBTITLE_BACKGROUND_SHADOW
          && intent.setting.id == PSP_UI_SETTING_SUBTITLE_BACKGROUND
          && intent.setting.value.subtitle_background
                 == BROWSER_SUBTITLE_BACKGROUND_SHADOW);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTION_ITEMS
          && intent.setting.id == PSP_UI_SETTING_NONE);
    /*
     * Video scaling is the last Appearance row. It defaults to Smooth -- the
     * graphics chip's bilinear -- and a press asks for Sharp, which is the
     * software scaler's nearest neighbour rather than the same filter with a
     * flag flipped.
     */
    ui.options_selection = 17;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.video_scaling_sharp
          && intent.setting.id == PSP_UI_SETTING_VIDEO_SCALING
          && intent.setting.value.video_scaling
                 == BROWSER_VIDEO_SCALING_SHARP);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.video_scaling_sharp
          && intent.setting.id == PSP_UI_SETTING_VIDEO_SCALING
          && intent.setting.value.video_scaling
                 == BROWSER_VIDEO_SCALING_SMOOTH);
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
    ui.options_selection = 50; /* Append-only Rotate hint row. */
#else
    ui.options_selection = 48;
#endif
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.rotate_hint_always && intent.setting.id == PSP_UI_SETTING_ROTATE_HINT_ALWAYS
          && intent.setting.value.boolean);
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.rotate_hint_always && intent.setting.id == PSP_UI_SETTING_ROTATE_HINT_ALWAYS
          && !intent.setting.value.boolean);
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
    ui.options_selection = 52; /* Session-only sign-in diagnostics, appended. */
#else
    ui.options_selection = 50;
#endif
    CHECK(!ui.youtube_signin_diagnostics);
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.youtube_signin_diagnostics
          && intent.setting.id == PSP_UI_SETTING_YOUTUBE_SIGNIN_DIAGNOSTICS
          && intent.setting.value.boolean);
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.youtube_signin_diagnostics
          && intent.setting.id == PSP_UI_SETTING_YOUTUBE_SIGNIN_DIAGNOSTICS
          && !intent.setting.value.boolean);
    ui.screen = PSP_UI_SCREEN_OPTIONS;
    ui.options_group_selection = 3;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTION_ITEMS
          && ui.options_selection == 23);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.content_blocker_mode == CONTENT_BLOCKER_CUSTOM
          && intent.setting.id == PSP_UI_SETTING_CONTENT_BLOCKER_MODE
          && intent.setting.value.content_blocker_mode
                 == CONTENT_BLOCKER_CUSTOM);
    psp_ui_set_page(&ui, "TEST", "https://publisher.example/", true);
    ui.content_blocker_cosmetic_hiding = true;
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 24);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.content_blocker_cosmetic_hiding
          && intent.setting.id
                 == PSP_UI_SETTING_CONTENT_BLOCKER_COSMETIC_HIDING
          && !intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 27);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.load_content_blocker_allowlist_requested);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 28);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.site_data_allowed
          && intent.setting.id == PSP_UI_SETTING_SITE_DATA_ALLOWED
          && !intent.setting.value.boolean);
    ui.tls_session_persistence = true;
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 29);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.tls_session_persistence
          && intent.setting.id
                 == PSP_UI_SETTING_TLS_SESSION_PERSISTENCE
          && !intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 64);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.custom_ca_bundle
          && intent.setting.id == PSP_UI_SETTING_CUSTOM_CA_BUNDLE
          && intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTIONS
          && ui.options_group_selection == 3);
    ui.options_group_selection = 4;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    psp_ui_set_network_profile(&ui, 2u, "Cafe Wi-Fi");
    CHECK(ui.network_profile == 2u
          && ui.network_profile_label_valid
          && strcmp(ui.network_profile_label, "Cafe Wi-Fi (P2)") == 0);
    ui.options_selection = 32;
    CHECK(ui.options_selection == 32);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.setting.id == PSP_UI_SETTING_NETWORK_PROFILE
          && intent.setting.value.unsigned_value == 1u
          && ui.network_profile == 2u);
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.setting.id == PSP_UI_SETTING_NETWORK_PROFILE
          && intent.setting.value.unsigned_value == 0u);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.setting.id == PSP_UI_SETTING_NETWORK_PROFILE
          && intent.setting.value.unsigned_value == 2u);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    (void) psp_ui_update(&ui, &input);
    ui.options_group_selection = 5;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 34);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.update_check_enabled
          && intent.setting.id == PSP_UI_SETTING_UPDATE_CHECK
          && !intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.update_check_enabled
          && intent.setting.id == PSP_UI_SETTING_UPDATE_CHECK
          && intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.options_selection == 35);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_UPDATE);
    psp_ui_set_update(
        &ui, "0.1.0", "UPDATE AVAILABLE", "Safer update.", -1,
        "DOWNLOAD", true, false);
    ui.update_channel = BROWSER_UPDATE_CHANNEL_STABLE;
    CHECK(!ui.network_profile_label_valid
          && strcmp(ui.update_notes, "Safer update.") == 0);
    input.pressed = PSP_UI_BUTTON_RELOAD;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_UPDATE_VERSIONS
          && ui.data_options_selection == 0
          && intent.update_versions_requested);
    TilefinchUpdateHistorySnapshot history = {
        .phase = TILEFINCH_UPDATE_HISTORY_READY,
        .count = 3u,
        .versions = {"0.1.4", "0.1.3", "0.1.2"}
    };
    psp_ui_set_update_history(&ui, &history);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.data_options_selection == 1);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_UPDATE
          && intent.update_version_selected
          && intent.list_index == 1);
    char selected_tag[16];
    CHECK(psp_ui_update_history_tag(
              &ui, intent.list_index, selected_tag, sizeof(selected_tag))
          && strcmp(selected_tag, "v0.1.3") == 0);
    PspUiState history_ui = ui;
    history.count = TILEFINCH_UPDATE_HISTORY_LIMIT;
    for (size_t index = 0; index < history.count; index++)
        snprintf(history.versions[index],
                 sizeof(history.versions[index]), "0.1.%u",
                 (unsigned) index);
    psp_ui_set_update_history(&history_ui, &history);
    history_ui.screen = PSP_UI_SCREEN_UPDATE_VERSIONS;
    history_ui.data_options_selection = 0u;
    for (size_t index = 0; index < 7u; index++) {
        input.pressed = PSP_UI_BUTTON_DOWN;
        intent = psp_ui_update(&history_ui, &input);
    }
    CHECK(history_ui.data_options_selection == 7u);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&history_ui, &input);
    CHECK(intent.update_version_selected && intent.list_index == 7u);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.update_primary_requested);
    /* IS-10: a trial that did not finish starting takes X (TRY AGAIN) and
       Square (DISCARD) in place of the Versions list. */
    psp_ui_set_update(&ui, "0.1.0", "UPDATE DID NOT FINISH STARTING", "",
                      -1, "TRY AGAIN", true, false);
    psp_ui_set_update_discard(&ui, true);
    input.pressed = PSP_UI_BUTTON_RELOAD;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_UPDATE
          && intent.update_discard_requested
          && !intent.update_versions_requested
          && !psp_ui_intent_predispatch_is_complete(&intent));
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.update_primary_requested && !intent.update_discard_requested);
    /* Any other Update display clears it, so Square is Versions again. */
    psp_ui_set_update(&ui, "0.1.0", "UPDATE AVAILABLE", "", -1,
                      "DOWNLOAD", true, false);
    CHECK(!ui.update_discard_enabled);
    input.pressed = PSP_UI_BUTTON_RELOAD;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_UPDATE_VERSIONS
          && intent.update_versions_requested
          && !intent.update_discard_requested);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_UPDATE);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTION_ITEMS);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    (void) psp_ui_update(&ui, &input);
    ui.options_group_selection = 4;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    (void) psp_ui_update(&ui, &input);
    ui.options_selection = 36;
    CHECK(ui.options_selection == 36);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    /* Site data & storage with no site list: the Memory Stick rows, the
       caches, then the clear-all actions, each clear on its second X. */
    CHECK(ui.screen == PSP_UI_SCREEN_DATA_OPTIONS
          && ui.data_options_selection == 0
          && intent.action == PSP_UI_ACTION_SHOW_SITE_STORAGE);
    ui.site_storage_offers = true;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.site_storage_offers
          && intent.setting.id == PSP_UI_SETTING_SITE_STORAGE_OFFERS
          && !intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.persist_local_storage
          && intent.setting.id == PSP_UI_SETTING_PERSIST_LOCAL_STORAGE
          && intent.setting.value.boolean);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.live_cache_kib == 1024
          && intent.setting.id == PSP_UI_SETTING_LIVE_CACHE_KIB
          && intent.setting.value.unsigned_value == 1024);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.persistent_cache_mb == 1
          && intent.setting.id == PSP_UI_SETTING_PERSISTENT_CACHE_MB
          && intent.setting.value.unsigned_value == 1);
    /* Keep compiled scripts: off by default, X turns it on. */
    CHECK(!ui.keep_compiled_scripts);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.keep_compiled_scripts
          && intent.setting.id == PSP_UI_SETTING_KEEP_COMPILED_SCRIPTS
          && intent.setting.value.boolean);
    static const struct { uint8_t confirmation; size_t which; } clears[] = {
        {6, 0}, {7, 1}, {8, 2}, {9, 3}, {10, 4}
    };
    for (size_t at = 0; at < 5; at++) {
        input.pressed = PSP_UI_BUTTON_DOWN;
        (void) psp_ui_update(&ui, &input);
        input.pressed = PSP_UI_BUTTON_CONFIRM;
        intent = psp_ui_update(&ui, &input);
        CHECK(!intent.clear_cache_requested
              && !intent.clear_compiled_scripts_requested
              && !intent.clear_cookies_requested
              && !intent.clear_local_storage_requested
              && !intent.clear_session_storage_requested
              && ui.data_clear_confirmation == clears[at].confirmation);
        intent = psp_ui_update(&ui, &input);
        bool requested[5] = {
            intent.clear_cache_requested,
            intent.clear_compiled_scripts_requested,
            intent.clear_cookies_requested,
            intent.clear_local_storage_requested,
            intent.clear_session_storage_requested
        };
        for (size_t other = 0; other < 5; other++)
            CHECK(requested[other] == (other == clears[at].which));
    }
    /* L/R jumps between sections. */
    input.pressed = PSP_UI_BUTTON_PAGE_UP;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.data_options_selection == 5);
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.data_options_selection == 2);
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.data_options_selection == 0);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTION_ITEMS);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTIONS);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_MENU);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE);

    TilefinchSettingsSuggestion text_suggestion = {
        .url = "https://en.wikipedia.org/",
        .title = "Wikipedia",
        .bookmark = true
    };
    PspUiTextEntryView text_view = {
        .description = "SEARCH OR ADDRESS",
        .text = "wiki",
        .suggestions = &text_suggestion,
        .cursor = 4,
        .suggestion_count = 1,
        .suggestion_selection = 0,
        .cell = 0
    };
    psp_ui_set_text_entry(&ui, &text_view);
    CHECK(ui.screen == PSP_UI_SCREEN_TEXT_ENTRY
          && ui.text_entry == &text_view
          && strcmp(ui.text_entry->text, "wiki") == 0
          && ui.text_entry->cursor == 4
          && ui.text_entry->suggestion_count == 1
          && ui.text_entry->suggestion_selection == 0);
    psp_ui_clear_text_entry(&ui);
    CHECK(ui.text_entry == NULL);
    ui.screen = PSP_UI_SCREEN_PAGE;

    /* START remains the omnibox shortcut ordinarily, but is the missing
       HTML Enter key while a single-line page field owns focus. Opening the
       menu must keep its existing address shortcut rather than inheriting
       that page-only context. */
    ui.focus_editable = true;
    input = (PspUiInput) {.pressed = PSP_UI_BUTTON_ADDRESS};
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_SUBMIT_FOCUSED_TEXT);
    ui.screen = PSP_UI_SCREEN_MENU;
    input.pressed = PSP_UI_BUTTON_ADDRESS;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_OPEN_ADDRESS
          && ui.screen == PSP_UI_SCREEN_PAGE);
    ui.focus_editable = false;

    PspUiState voice_ui;
    psp_ui_init(&voice_ui);
    voice_ui.screen = PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS;
    voice_ui.experimental_voice_input = true;
    voice_ui.voice_component_phase = PSP_UI_VOICE_COMPONENT_READY;
    voice_ui.experimental_options_selection = 2;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&voice_ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_OPEN_VOICE_ADDRESS
          && voice_ui.screen == PSP_UI_SCREEN_PAGE
          && psp_ui_intent_has_predispatch_visual(&intent));

    input.pressed = 0;
    input.analog_y = 255;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.scroll_delta > 0);
    input.analog_y = 0;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.scroll_delta < 0);
    return true;
}

/* The in-page language-pack offer: a timed toast that leaves the page
   readable and scrollable, ignores presses meant for the page until it is
   armed, never installs on one press, and keeps Circle as Back. */
static void glyph_offer_arm(PspUiState *ui, PspUiInput *input)
{
    input->pressed = 0;
    input->elapsed_ms = 100;
    for (int frame = 0; frame < 7; frame++) (void) psp_ui_update(ui, input);
}

static PspUiIntent glyph_offer_press(PspUiState *ui, PspUiInput *input,
                                     uint32_t button)
{
    input->pressed = button;
    PspUiIntent intent = psp_ui_update(ui, input);
    input->pressed = 0;
    return intent;
}

static bool test_glyph_offer_toast_state_machine(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t plain[WIDTH * HEIGHT], offered[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_page(&ui, "News", "https://news.example.ru/", true);
    ui.toast_frames = 0;
    psp_ui_composite(&ui, plain, WIDTH, HEIGHT, WIDTH);
    CHECK(!psp_ui_glyph_offer_visible(&ui));
    psp_ui_show_glyph_offer(&ui, TILEFINCH_GLYPH_PACK_CYRILLIC);
    CHECK(psp_ui_glyph_offer_visible(&ui)
          && ui.toast_kind == PSP_UI_TOAST_GLYPH_OFFER
          && ui.toast_payload == TILEFINCH_GLYPH_PACK_CYRILLIC
          && strcmp(ui.status, "Cyrillic") == 0);
    ui.toast_entry_frames = 0;
    psp_ui_composite(&ui, offered, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(plain, offered, sizeof(plain)) != 0);
    /* Drawn above the bottom bar like a toast: the top of the page, where
       the reader is, is untouched. */
    CHECK(memcmp(plain, offered, (size_t) WIDTH * 120u * sizeof(uint16_t))
          == 0);

    PspUiInput input = {.analog_x = 128, .analog_y = 128, .elapsed_ms = 16};
    /* A press already on its way to the page is the page's. */
    PspUiIntent intent = glyph_offer_press(&ui, &input,
                                           PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.glyph_offer_answer == PSP_UI_GLYPH_OFFER_NONE
          && !intent.glyph_component_primary_requested
          && psp_ui_glyph_offer_visible(&ui));
    /* Paging through the page is never captured. */
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_PAGE_DOWN);
    CHECK(intent.action == PSP_UI_ACTION_PAGE_DOWN
          && psp_ui_glyph_offer_visible(&ui));
    glyph_offer_arm(&ui, &input);
    CHECK(psp_ui_glyph_offer_visible(&ui));

    /* Armed: a single X opens the confirmation and asks for the signed
       size. It never requests the install. */
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
    uint8_t pack = 0xffu;
    CHECK(intent.glyph_offer_answer == PSP_UI_GLYPH_OFFER_CONFIRM
          && !intent.glyph_component_primary_requested
          && intent.glyph_component_pack == TILEFINCH_GLYPH_PACK_CYRILLIC
          && !psp_ui_glyph_offer_visible(&ui)
          && psp_ui_glyph_offer_confirming(&ui, &pack)
          && pack == TILEFINCH_GLYPH_PACK_CYRILLIC
          && ui.glyph_confirm_phase == PSP_UI_GLYPH_CONFIRM_CHECKING);
    /* While the size is checked, more X presses do nothing; a status
       raised meanwhile does not lose the pack. */
    psp_ui_show_status(&ui, "NETWORK BUSY", 60);
    for (int press = 0; press < 3; press++) {
        intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
        CHECK(intent.glyph_offer_answer == PSP_UI_GLYPH_OFFER_NONE
              && !intent.glyph_component_primary_requested
              && psp_ui_glyph_offer_confirming(&ui, NULL));
    }
    /* Another pack's size is not this confirmation's. */
    psp_ui_set_glyph_offer_size(&ui, TILEFINCH_GLYPH_PACK_ARABIC, 4096u);
    CHECK(ui.glyph_confirm_phase == PSP_UI_GLYPH_CONFIRM_CHECKING);
    static uint16_t confirm[WIDTH * HEIGHT];
    ui.overlay_animation_frames = 0;
    psp_ui_composite(&ui, offered, WIDTH, HEIGHT, WIDTH);
    psp_ui_set_glyph_offer_size(&ui, TILEFINCH_GLYPH_PACK_CYRILLIC,
                                1101004u);
    CHECK(ui.glyph_confirm_phase == PSP_UI_GLYPH_CONFIRM_READY
          && ui.glyph_confirm_bytes == 1101004u);
    psp_ui_composite(&ui, confirm, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(offered, confirm, sizeof(confirm)) != 0);
    /* Confirm, then X: the menu's own install request for that pack. */
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.glyph_offer_answer == PSP_UI_GLYPH_OFFER_INSTALL
          && intent.glyph_component_primary_requested
          && intent.glyph_component_pack == TILEFINCH_GLYPH_PACK_CYRILLIC
          && intent.action == PSP_UI_ACTION_NONE
          && ui.screen == PSP_UI_SCREEN_PAGE
          && !psp_ui_glyph_offer_confirming(&ui, NULL));

    /* O on the confirmation cancels; a failed check shows its message and
       X still cannot install; Menu over it cancels too. */
    psp_ui_show_glyph_offer(&ui, TILEFINCH_GLYPH_PACK_CYRILLIC);
    glyph_offer_arm(&ui, &input);
    (void) glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CANCEL);
    CHECK(intent.glyph_offer_answer == PSP_UI_GLYPH_OFFER_CANCEL
          && !intent.glyph_component_primary_requested
          && ui.screen == PSP_UI_SCREEN_PAGE);
    psp_ui_show_glyph_offer(&ui, TILEFINCH_GLYPH_PACK_CYRILLIC);
    glyph_offer_arm(&ui, &input);
    (void) glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
    psp_ui_set_glyph_offer_error(&ui, TILEFINCH_GLYPH_PACK_CYRILLIC,
                                 "NETWORK NOT READY FOR FONT PACK");
    CHECK(ui.glyph_confirm_phase == PSP_UI_GLYPH_CONFIRM_ERROR
          && strcmp(ui.glyph_confirm_message,
                    "Network not ready for font pack") == 0);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.glyph_offer_answer == PSP_UI_GLYPH_OFFER_NONE
          && !intent.glyph_component_primary_requested);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_MENU);
    CHECK(intent.glyph_offer_answer == PSP_UI_GLYPH_OFFER_CANCEL
          && !psp_ui_glyph_offer_confirming(&ui, NULL));
    ui.screen = PSP_UI_SCREEN_PAGE;
    ui.base_screen = PSP_UI_SCREEN_PAGE;

    /* O is never taken: it stays Back, and the offer closes with the page
       it was about. Triangle is "Don't ask again". */
    psp_ui_show_glyph_offer(&ui, TILEFINCH_GLYPH_PACK_ARABIC);
    glyph_offer_arm(&ui, &input);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CANCEL);
    CHECK(intent.action == PSP_UI_ACTION_BACK
          && intent.glyph_offer_answer == PSP_UI_GLYPH_OFFER_NONE
          && !psp_ui_glyph_offer_visible(&ui));
    psp_ui_show_glyph_offer(&ui, TILEFINCH_GLYPH_PACK_ARABIC);
    glyph_offer_arm(&ui, &input);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_TOOLBAR);
    CHECK(intent.glyph_offer_answer == PSP_UI_GLYPH_OFFER_NEVER
          && intent.glyph_component_pack == TILEFINCH_GLYPH_PACK_ARABIC
          && !intent.glyph_component_primary_requested
          && !psp_ui_glyph_offer_visible(&ui));

    /* Unanswered, it times out on its own and leaves no answer behind. */
    psp_ui_show_glyph_offer(&ui, TILEFINCH_GLYPH_PACK_CYRILLIC);
    for (unsigned spent = 0; spent <= PSP_UI_GLYPH_OFFER_MS + 200u;
         spent += 100u) {
        intent = psp_ui_update(&ui, &input);
        CHECK(intent.glyph_offer_answer == PSP_UI_GLYPH_OFFER_NONE);
    }
    CHECK(!psp_ui_glyph_offer_visible(&ui) && ui.toast_kind == PSP_UI_TOAST_PLAIN);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.glyph_offer_answer == PSP_UI_GLYPH_OFFER_NONE);

    /* Any other notice replaces it unanswered. */
    psp_ui_show_glyph_offer(&ui, TILEFINCH_GLYPH_PACK_CYRILLIC);
    psp_ui_show_status(&ui, "PAGE READY", 120);
    CHECK(!psp_ui_glyph_offer_visible(&ui));

    /* Off the page (a menu over it) it neither answers nor draws. */
    psp_ui_show_glyph_offer(&ui, TILEFINCH_GLYPH_PACK_CYRILLIC);
    glyph_offer_arm(&ui, &input);
    ui.screen = PSP_UI_SCREEN_MENU;
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.glyph_offer_answer == PSP_UI_GLYPH_OFFER_NONE);
    return true;
}

/* Settings > Appearance > Language & emoji: Offer language packs (Ask/Off)
   and Reset declined offers sit under the two pack rows. */
static bool test_glyph_offer_settings_rows(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    ui.screen = PSP_UI_SCREEN_GLYPH_OPTIONS;
    ui.glyph_options_selection = 0;
    PspUiInput input = {.analog_x = 128, .analog_y = 128};
    PspUiIntent intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_UP);
    CHECK(ui.glyph_options_selection == 6u && ui.ui_language == 0u);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_LEFT);
    CHECK(ui.ui_language == TILEFINCH_UI_LANGUAGE_COUNT - 1u
        && intent.setting.id == PSP_UI_SETTING_NONE);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.setting.id == PSP_UI_SETTING_UI_LANGUAGE
          && intent.setting.value.unsigned_value == TILEFINCH_UI_LANGUAGE_COUNT - 1u);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_UP);
    CHECK(ui.glyph_options_selection == 5u);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.setting.id == PSP_UI_SETTING_GLYPH_OFFERS_RESET
          && !intent.glyph_component_primary_requested);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_UP);
    CHECK(ui.glyph_options_selection == 4u && !ui.glyph_offers_off);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_RIGHT);
    CHECK(intent.setting.id == PSP_UI_SETTING_GLYPH_OFFERS
          && !intent.setting.value.boolean && ui.glyph_offers_off);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.setting.id == PSP_UI_SETTING_GLYPH_OFFERS
          && intent.setting.value.boolean && !ui.glyph_offers_off);
    /* The failure-recovery flags that share the byte are untouched. */
    psp_ui_show_failure_recovery_actions(
        &ui, "x", PSP_UI_FAILURE_READER | PSP_UI_FAILURE_RELOAD_BASIC);
    ui.glyph_offers_off = true;
    CHECK(ui.failure_actions
          == (PSP_UI_FAILURE_READER | PSP_UI_FAILURE_RELOAD_BASIC));
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_DOWN);
    (void) intent;
    CHECK(psp_ui_state_bytes() <= 1024);
    return true;
}

/* The saved interface language's catalog or pack is missing: a timed
   three-line toast over Home or a settled page, in English, that takes X
   to Settings > Appearance > Language & emoji with Interface language
   focused on that language (one more X is the regular download) and closes
   on O. It never covers a menu, another toast or a loading page. */
static bool test_language_repair_offer(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t plain[WIDTH * HEIGHT], offered[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_page(&ui, "News", "https://news.example.es/", true);
    psp_ui_set_loading(&ui, false, 0);
    ui.toast_frames = 0;
    ui.ui_language = TILEFINCH_UI_LANGUAGE_ENGLISH;
    CHECK(tilefinch_ui_translation_bound_language()
          == TILEFINCH_UI_LANGUAGE_ENGLISH);
    psp_ui_composite(&ui, plain, WIDTH, HEIGHT, WIDTH);
    /* English needs nothing. */
    CHECK(!psp_ui_show_language_repair_offer(
        &ui, TILEFINCH_UI_LANGUAGE_ENGLISH, false) && ui.toast_frames == 0);
    CHECK(!psp_ui_show_language_repair_offer(
        &ui, TILEFINCH_UI_LANGUAGE_COUNT, false) && ui.toast_frames == 0);

    /* Never over a loading page, another toast, a menu or a modal. */
    psp_ui_set_loading(&ui, true, 0);
    CHECK(!psp_ui_language_repair_offer_ready(&ui));
    psp_ui_set_loading(&ui, false, 0);
    psp_ui_show_status(&ui, "PAGE SAVED", 60);
    CHECK(!psp_ui_show_language_repair_offer(
        &ui, TILEFINCH_UI_LANGUAGE_SPANISH, false)
          && strcmp(ui.status, "PAGE SAVED") == 0);
    ui.toast_frames = 0;
    const PspUiScreen modal[] = {
        PSP_UI_SCREEN_MENU, PSP_UI_SCREEN_OPTIONS, PSP_UI_SCREEN_TEXT_ENTRY,
        PSP_UI_SCREEN_STORAGE_OFFER, PSP_UI_SCREEN_HEAVY_OFFER,
        PSP_UI_SCREEN_GLYPH_OFFER, PSP_UI_SCREEN_YOUTUBE_LOGIN,
        PSP_UI_SCREEN_FILE_DOWNLOAD, PSP_UI_SCREEN_UPDATE
    };
    for (size_t at = 0; at < sizeof(modal) / sizeof(modal[0]); at++) {
        ui.screen = modal[at];
        CHECK(!psp_ui_show_language_repair_offer(
            &ui, TILEFINCH_UI_LANGUAGE_SPANISH, false)
              && ui.toast_frames == 0);
    }
    ui.screen = PSP_UI_SCREEN_PAGE;
    ui.page_fullscreen = true;
    CHECK(!psp_ui_language_repair_offer_ready(&ui));
    ui.page_fullscreen = false;
    ui.captive_portal_active = true;
    CHECK(!psp_ui_language_repair_offer_ready(&ui));
    ui.captive_portal_active = false;
    CHECK(psp_ui_language_repair_offer_ready(&ui));

    CHECK(psp_ui_show_language_repair_offer(
        &ui, TILEFINCH_UI_LANGUAGE_SPANISH, false));
    CHECK(ui.toast_kind == PSP_UI_TOAST_LANGUAGE_REPAIR
          && ui.toast_payload == TILEFINCH_UI_LANGUAGE_SPANISH
          && strcmp(ui.status, "Interface text needs a download") == 0);
    /* With the catalog missing nothing is bound, so the painter's lookups
       return the English keys themselves. */
    CHECK(tilefinch_ui_text(ui.status) == ui.status);
    ui.toast_entry_frames = 0;
    psp_ui_composite(&ui, offered, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(plain, offered, sizeof(plain)) != 0);
    CHECK(memcmp(plain, offered, (size_t) WIDTH * 120u * sizeof(uint16_t))
          == 0);

    /* A press already on its way to the page is the page's. */
    PspUiInput input = {.analog_x = 128, .analog_y = 128, .elapsed_ms = 16};
    PspUiIntent intent = glyph_offer_press(&ui, &input,
                                           PSP_UI_BUTTON_CONFIRM);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE
          && ui.toast_kind == PSP_UI_TOAST_LANGUAGE_REPAIR
          && !intent.glyph_component_probe_requested);
    glyph_offer_arm(&ui, &input);
    /* Armed X: the Interface language row, focused on Spanish. */
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
    CHECK(ui.screen == PSP_UI_SCREEN_GLYPH_OPTIONS
          && ui.glyph_options_selection == 6u
          && ui.ui_language == TILEFINCH_UI_LANGUAGE_SPANISH
          && intent.glyph_component_probe_requested
          && intent.setting.id == PSP_UI_SETTING_NONE
          && ui.toast_kind == PSP_UI_TOAST_PLAIN && ui.toast_frames == 0);
    /* One more X is the row's own install request. */
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.setting.id == PSP_UI_SETTING_UI_LANGUAGE
          && intent.setting.value.unsigned_value
              == TILEFINCH_UI_LANGUAGE_SPANISH);
    /* Back retraces the menu path: Language & emoji under Appearance. */
    (void) glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CANCEL);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTION_ITEMS);
    (void) glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
    CHECK(ui.screen == PSP_UI_SCREEN_GLYPH_OPTIONS
          && ui.glyph_options_selection == 0u);
    (void) glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CANCEL);
    (void) glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CANCEL);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTIONS
          && ui.options_group_selection == 0u);

    /* O closes it at once, armed or not, and is not a Back. */
    ui.screen = PSP_UI_SCREEN_PAGE;
    ui.toast_frames = 0;
    CHECK(psp_ui_show_language_repair_offer(
        &ui, TILEFINCH_UI_LANGUAGE_HINDI, true));
    CHECK(strcmp(ui.status, "Needs a font pack update") == 0
          && ui.toast_payload == TILEFINCH_UI_LANGUAGE_HINDI);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CANCEL);
    CHECK(intent.action == PSP_UI_ACTION_NONE
          && ui.screen == PSP_UI_SCREEN_PAGE
          && ui.toast_kind == PSP_UI_TOAST_PLAIN && ui.toast_frames == 0);

    /* Unanswered, it times out like the language-pack offer. */
    CHECK(psp_ui_show_language_repair_offer(
        &ui, TILEFINCH_UI_LANGUAGE_HINDI, true));
    input.pressed = 0;
    input.elapsed_ms = 100;
    for (int frame = 0; frame < 200 && ui.toast_frames != 0; frame++)
        (void) psp_ui_update(&ui, &input);
    CHECK(ui.toast_frames == 0 && ui.toast_kind == PSP_UI_TOAST_PLAIN);

    /* On Home it draws and answers too; O there is not "Already home". */
    psp_ui_show_home(&ui);
    ui.overlay_animation_frames = 0;
    psp_ui_composite(&ui, plain, WIDTH, HEIGHT, WIDTH);
    CHECK(psp_ui_show_language_repair_offer(
        &ui, TILEFINCH_UI_LANGUAGE_BENGALI, false));
    ui.toast_entry_frames = 0;
    psp_ui_composite(&ui, offered, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(plain, offered, sizeof(plain)) != 0);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CANCEL);
    CHECK(ui.screen == PSP_UI_SCREEN_HOME && ui.toast_frames == 0
          && strcmp(ui.status, "ALREADY HOME") != 0);
    CHECK(psp_ui_show_language_repair_offer(
        &ui, TILEFINCH_UI_LANGUAGE_BENGALI, false));
    glyph_offer_arm(&ui, &input);
    intent = glyph_offer_press(&ui, &input, PSP_UI_BUTTON_CONFIRM);
    CHECK(ui.screen == PSP_UI_SCREEN_GLYPH_OPTIONS
          && ui.ui_language == TILEFINCH_UI_LANGUAGE_BENGALI
          && intent.action == PSP_UI_ACTION_NONE);
    CHECK(psp_ui_state_bytes() <= 1024);
    return true;
}

static bool test_wifi_sign_in_suggestion_is_actionable(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_show_wifi_sign_in_status(
        &ui, "THIS WI-FI MAY REQUIRE SIGN-IN", 600);
    CHECK(ui.toast_kind == PSP_UI_TOAST_WIFI_SIGN_IN && ui.toast_frames != 0);
    PspUiInput input = {
        .pressed = PSP_UI_BUTTON_CONFIRM,
        .analog_x = 128,
        .analog_y = 128
    };
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_CHECK_WIFI_SIGN_IN);
    CHECK(ui.toast_kind == PSP_UI_TOAST_PLAIN && ui.toast_frames == 0);

    psp_ui_show_wifi_sign_in_status(
        &ui, "THIS WI-FI MAY REQUIRE SIGN-IN", 600);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_NONE);
    CHECK(ui.toast_kind == PSP_UI_TOAST_PLAIN && ui.toast_frames == 0);
    return true;
}

static bool test_contextual_failure_recovery_actions(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_show_failure_recovery(
        &ui, "Connection timed out",
        PSP_UI_FAILURE_WIFI | PSP_UI_FAILURE_DISABLE_JAVASCRIPT
            | PSP_UI_FAILURE_AUDIO_ONLY | PSP_UI_FAILURE_LOWER_QUALITY);
    CHECK(ui.screen == PSP_UI_SCREEN_FAILURE_RECOVERY
          && ui.menu_selection == 0
          && strstr(ui.status, "timed out") != NULL);
    ui.overlay_animation_frames = 0;
    PspUiInput input = {.pressed = PSP_UI_BUTTON_DOWN,
                        .analog_x = 128, .analog_y = 128};
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_NONE && ui.menu_selection == 1);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_RECOVERY_READER
          && ui.screen == PSP_UI_SCREEN_PAGE);

    /* A fetched-but-empty hydration shell with no semantic Reader tree must
       not lead the user into a recovery action known to be unavailable. */
    psp_ui_show_failure_recovery_actions(&ui, "Page scripts stopped", 0u);
    ui.overlay_animation_frames = 0;
    CHECK((ui.failure_actions & PSP_UI_FAILURE_READER) == 0u);
    input.pressed = PSP_UI_BUTTON_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_NONE && ui.menu_selection == 1u);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_RECOVERY_RETURN
          && ui.screen == PSP_UI_SCREEN_PAGE);

    psp_ui_show_failure_recovery(&ui, "Failed", 0);
    ui.overlay_animation_frames = 0;
    ui.menu_selection = 2;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_RECOVERY_RETURN);

    /* Basic view choices follow Retry: the failed page's own Basic view
       while its DOM exists, or a script-free reload. */
    psp_ui_show_failure_recovery_actions(
        &ui, "Page scripts stopped",
        PSP_UI_FAILURE_BASIC_VIEW | PSP_UI_FAILURE_DISABLE_JAVASCRIPT);
    ui.overlay_animation_frames = 0;
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_RECOVERY_BASIC
          && ui.screen == PSP_UI_SCREEN_PAGE);
    psp_ui_show_failure_recovery(
        &ui, "Out of memory", PSP_UI_FAILURE_RELOAD_BASIC);
    ui.overlay_animation_frames = 0;
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_RECOVERY_RELOAD_BASIC);
    /* Every choice at once still fits the sheet: Retry, Reload in Basic,
       Reader, Wi-Fi, JavaScript, audio-only, quality, Return. */
    psp_ui_show_failure_recovery(
        &ui, "Failed",
        PSP_UI_FAILURE_RELOAD_BASIC | PSP_UI_FAILURE_WIFI
            | PSP_UI_FAILURE_DISABLE_JAVASCRIPT | PSP_UI_FAILURE_AUDIO_ONLY
            | PSP_UI_FAILURE_LOWER_QUALITY);
    ui.overlay_animation_frames = 0;
    input.pressed = PSP_UI_BUTTON_UP;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.menu_selection == 7u);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_RECOVERY_RETURN);
    CHECK(strcmp(psp_ui_action_name(PSP_UI_ACTION_RECOVERY_BASIC),
                 "recovery-basic") == 0
          && strcmp(psp_ui_action_name(PSP_UI_ACTION_RECOVERY_RELOAD_BASIC),
                    "recovery-reload-basic") == 0);
    return true;
}

static bool test_site_information_actions_are_scoped_and_confirmed(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_page(
        &ui, "Publisher", "https://publisher.example/article", true);
    ui.base_screen = PSP_UI_SCREEN_PAGE;
    ui.screen = PSP_UI_SCREEN_PAGE_INFORMATION;
    PspUiInput input = {.analog_x = 128, .analog_y = 128};

    /* The controls row is a child of Site information and Circle returns
       exactly one level rather than closing the whole menu hierarchy. */
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_NONE
          && ui.screen == PSP_UI_SCREEN_SITE_CONTROLS);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_NONE
          && ui.screen == PSP_UI_SCREEN_PAGE_INFORMATION);

    /* Site storage opens the storage list for this site, and Circle comes
       back here rather than to Settings. */
    input.pressed = PSP_UI_BUTTON_DOWN;
    psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_SHOW_SITE_STORAGE
          && ui.screen == PSP_UI_SCREEN_DATA_OPTIONS
          && ui.site_storage_from_site_info);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE_INFORMATION
          && ui.menu_selection == 1u && !ui.site_storage_from_site_info);

    /* Both destructive operations require a second X on the same row. */
    ui.menu_selection = 2u;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(!intent.clear_site_data_requested
          && ui.data_clear_confirmation == 3u);
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.clear_site_data_requested
          && !intent.reset_site_permissions_requested
          && ui.data_clear_confirmation == 0u);

    ui.menu_selection = 3u;
    intent = psp_ui_update(&ui, &input);
    CHECK(!intent.reset_site_permissions_requested
          && ui.data_clear_confirmation == 4u);
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.reset_site_permissions_requested
          && !intent.clear_site_data_requested
          && ui.data_clear_confirmation == 0u);
    return true;
}

static int accumulated_analog_scroll(unsigned step_ms, unsigned total_ms,
                                     uint8_t analog_y)
{
    PspUiState ui;
    psp_ui_init(&ui);
    ui.analog_cursor_enabled = false;
    PspUiInput input = {
        .analog_x = 128,
        .analog_y = analog_y,
        .elapsed_ms = step_ms
    };
    int total = 0;
    for (unsigned elapsed = 0; elapsed < total_ms; elapsed += step_ms) {
        total += psp_ui_update(&ui, &input).scroll_delta;
    }
    return total;
}

static bool test_time_based_analog_scroll(void)
{
    int ten_ms = accumulated_analog_scroll(10, 1000, 255);
    int twenty_ms = accumulated_analog_scroll(20, 1000, 255);
    int gentle = accumulated_analog_scroll(20, 1000, 170);
    int reverse = accumulated_analog_scroll(20, 1000, 0);
    int cadence_difference = ten_ms - twenty_ms;
    if (cadence_difference < 0) cadence_difference = -cadence_difference;
    CHECK(ten_ms > 1000 && twenty_ms > 1000
          && cadence_difference <= 20
          && gentle > 0 && gentle < twenty_ms / 4
          && reverse < 0);

    PspUiState stalled_ui;
    psp_ui_init(&stalled_ui);
    stalled_ui.analog_cursor_enabled = false;
    PspUiInput stalled = {
        .analog_x = 128, .analog_y = 255, .elapsed_ms = 1000
    };
    PspUiIntent stalled_intent = psp_ui_update(&stalled_ui, &stalled);
    CHECK(stalled_intent.scroll_delta > 0
          && stalled_intent.scroll_delta < 150);
    stalled.analog_y = 128;
    stalled_intent = psp_ui_update(&stalled_ui, &stalled);
    CHECK(stalled_ui.analog_hold_ms == 0
          && stalled_ui.analog_scroll_remainder == 0
          && stalled_ui.analog_scroll_direction == 0
          && stalled_intent.scroll_settle);
    psp_ui_set_page_interaction(
        &stalled_ui, PSP_UI_CURSOR_TEXT, 2);
    CHECK(stalled_ui.cursor_shape == PSP_UI_CURSOR_TEXT
          && stalled_ui.page_scrollbar_width == 2);
    return true;
}

static bool test_focus_hold_repeat(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiInput input = {
        .held = PSP_UI_BUTTON_DOWN,
        .pressed = PSP_UI_BUTTON_DOWN,
        .analog_x = 128,
        .analog_y = 128,
        .elapsed_ms = 20
    };
    CHECK(psp_ui_update(&ui, &input).action
          == PSP_UI_ACTION_FOCUS_DOWN);
    input.pressed = 0;
    for (unsigned elapsed = 20; elapsed < 360; elapsed += 20)
        CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_NONE);
    CHECK(psp_ui_update(&ui, &input).action
          == PSP_UI_ACTION_FOCUS_DOWN);
    for (unsigned elapsed = 20; elapsed < 120; elapsed += 20)
        CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_NONE);
    CHECK(psp_ui_update(&ui, &input).action
          == PSP_UI_ACTION_FOCUS_DOWN);

    input.held = PSP_UI_BUTTON_LEFT;
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_NONE);
    input.pressed = PSP_UI_BUTTON_LEFT;
    CHECK(psp_ui_update(&ui, &input).action
          == PSP_UI_ACTION_FOCUS_LEFT);
    psp_ui_suspend_page_input(&ui);
    CHECK(ui.focus_repeat_direction == 0
          && ui.focus_repeat_elapsed_ms == 0);

    ui.screen = PSP_UI_SCREEN_MENU;
    ui.menu_selection = 0;
    input.pressed = 0;
    input.held = PSP_UI_BUTTON_DOWN;
    for (unsigned elapsed = 0; elapsed < 600; elapsed += 20)
        (void) psp_ui_update(&ui, &input);
    CHECK(ui.menu_selection == 0);
    return true;
}

static bool test_page_dark_transform(void)
{
    CHECK(!psp_ui_color_mode_is_dark(BROWSER_COLOR_MODE_AUTO, 12));
    CHECK(psp_ui_color_mode_is_dark(BROWSER_COLOR_MODE_AUTO, 19));
    CHECK(psp_ui_color_mode_is_dark(BROWSER_COLOR_MODE_AUTO, 6));
    CHECK(!psp_ui_color_mode_is_dark(BROWSER_COLOR_MODE_LIGHT, 23));
    CHECK(psp_ui_color_mode_is_dark(BROWSER_COLOR_MODE_DARK, 12));

    uint16_t pixels[] = {
        UINT16_C(0xffff), UINT16_C(0x0000), UINT16_C(0xf800),
        UINT16_C(0x07e0), UINT16_C(0x001f), UINT16_C(0x55aa)
    };
    uint16_t guard = pixels[5];
    psp_ui_apply_page_dark_rgb565(pixels, 5, 1, 6);
    CHECK(pixels[0] != UINT16_C(0xffff)
          && pixels[1] != UINT16_C(0x0000)
          && pixels[2] != pixels[3]
          && pixels[5] == guard);
    unsigned white_luma =
        (((pixels[0] >> 11) & 31u) << 1)
        + 2u * ((pixels[0] >> 5) & 63u)
        + ((pixels[0] & 31u) << 1);
    unsigned black_luma =
        (((pixels[1] >> 11) & 31u) << 1)
        + 2u * ((pixels[1] >> 5) & 63u)
        + ((pixels[1] & 31u) << 1);
    CHECK(white_luma < black_luma);
    return true;
}

typedef struct {
    unsigned calls;
    unsigned cpu_mhz;
    unsigned bus_mhz;
    uint64_t elapsed_us;
    bool fail_next;
} FakePowerClock;

static bool fake_power_set_clock(
    void *context, unsigned cpu_mhz, unsigned bus_mhz,
    uint64_t *transition_us)
{
    FakePowerClock *clock = context;
    clock->calls++;
    if (clock->fail_next) {
        clock->fail_next = false;
        return false;
    }
    clock->cpu_mhz = cpu_mhz;
    clock->bus_mhz = bus_mhz;
    *transition_us = clock->elapsed_us;
    return true;
}

static bool test_battery_clock_policy(void)
{
    FakePowerClock clock = {.elapsed_us = 37};
    PspPowerPolicy policy;
    psp_power_policy_init(
        &policy,
        (PspPowerPolicyBackend) {
            .set_clock = fake_power_set_clock,
            .context = &clock
        });
    CHECK(!psp_power_policy_update(
              &policy, PSP_POWER_POLICY_IDLE_DELAY_MS - 1u,
              false, false)
          && clock.calls == 0 && !policy.idle_clock);
    CHECK(psp_power_policy_update(&policy, 1, false, false)
          && clock.calls == 1 && policy.idle_clock
          && clock.cpu_mhz == PSP_POWER_POLICY_IDLE_CPU_MHZ
          && clock.bus_mhz == PSP_POWER_POLICY_IDLE_BUS_MHZ);
    CHECK(!psp_power_policy_update(&policy, 500, false, false)
          && clock.calls == 1);
    CHECK(psp_power_policy_update(&policy, 16, true, false)
          && !policy.idle_clock
          && clock.cpu_mhz == PSP_POWER_POLICY_HIGH_CPU_MHZ
          && clock.bus_mhz == PSP_POWER_POLICY_HIGH_BUS_MHZ
          && policy.maximum_transition_us == 37);

    clock.fail_next = true;
    CHECK(!psp_power_policy_update(
              &policy, PSP_POWER_POLICY_IDLE_DELAY_MS, false, false)
          && !policy.idle_clock && policy.failures == 1);
    CHECK(psp_power_policy_update(&policy, 1, false, false)
          && policy.idle_clock && clock.calls == 4);
    CHECK(psp_power_policy_update(&policy, 16, false, true)
          && !policy.idle_clock);
    return true;
}

static bool test_page_arrow_keys_setting(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    CHECK(!ui.page_arrow_keys);
    ui.screen = PSP_UI_SCREEN_OPTIONS;
    ui.options_group_selection = 1u;
    PspUiInput input = {.pressed = PSP_UI_BUTTON_CONFIRM};
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTION_ITEMS);
    /* Browsing opens on Keyboard. Back through Hibernate, Restore,
       History and Home to reach Arrow keys at the end of the group. */
    input.pressed = PSP_UI_BUTTON_UP;
    for (unsigned step = 0; step < 5u; step++)
        CHECK(psp_ui_update(&ui, &input).setting.id == PSP_UI_SETTING_NONE);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(ui.page_arrow_keys && intent.setting.id == PSP_UI_SETTING_PAGE_ARROW_KEYS
          && intent.setting.value.boolean);
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.page_arrow_keys && intent.setting.id == PSP_UI_SETTING_PAGE_ARROW_KEYS
          && !intent.setting.value.boolean);
    CHECK(ui.link_hint);
    input.pressed = PSP_UI_BUTTON_UP;
    (void)psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(!ui.link_hint && intent.setting.id == PSP_UI_SETTING_LINK_HINT
          && !intent.setting.value.boolean);
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.link_hint && intent.setting.id == PSP_UI_SETTING_LINK_HINT
          && intent.setting.value.boolean);
    return true;
}

static bool test_screen_timeout_setting(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    CHECK(ui.screen_timeout_mode == BROWSER_SCREEN_TIMEOUT_SMART);
    ui.screen = PSP_UI_SCREEN_OPTIONS;
    ui.options_group_selection = 4u;
    PspUiInput input = {.pressed = PSP_UI_BUTTON_CONFIRM};
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTION_ITEMS);
    /* Device & storage's last row is immediately before the first. */
    input.pressed = PSP_UI_BUTTON_UP;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    for (unsigned step = 1u; step <= BROWSER_SCREEN_TIMEOUT_MODE_COUNT; step++) {
        PspUiIntent intent = psp_ui_update(&ui, &input);
        unsigned mode = step % BROWSER_SCREEN_TIMEOUT_MODE_COUNT;
        CHECK(ui.screen_timeout_mode == mode
              && intent.setting.id == PSP_UI_SETTING_SCREEN_TIMEOUT
              && intent.setting.value.unsigned_value == mode);
    }
    input.pressed = PSP_UI_BUTTON_LEFT;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen_timeout_mode == BROWSER_SCREEN_TIMEOUT_ALWAYS_ON);

    uint64_t next = 0;
    const uint64_t start = 40u;
    const uint64_t interval = PSP_DISPLAY_KEEP_AWAKE_INTERVAL_US;
    const BrowserScreenTimeoutMode smart = BROWSER_SCREEN_TIMEOUT_SMART;
    const BrowserScreenTimeoutMode system = BROWSER_SCREEN_TIMEOUT_SYSTEM;
    const BrowserScreenTimeoutMode always = BROWSER_SCREEN_TIMEOUT_ALWAYS_ON;
    CHECK(!psp_display_keep_awake_due(&next, start, smart, false) && next == 0);
    CHECK(!psp_display_keep_awake_due(&next, start, system, true) && next == 0);
    CHECK(psp_display_keep_awake_due(&next, start, smart, true));
    CHECK(!psp_display_keep_awake_due(&next, start + interval - 1u, smart, true));
    CHECK(psp_display_keep_awake_due(&next, start + interval, smart, true));
    CHECK(!psp_display_keep_awake_due(&next, start + interval + 1u, smart, false)
          && next == 0);
    /* A pause or exit hands control back; resuming starts a fresh interval. */
    CHECK(psp_display_keep_awake_due(&next, start + interval + 2u, smart, true));
    CHECK(!psp_display_keep_awake_due(&next, start + interval + 3u, system, true)
          && next == 0);
    CHECK(psp_display_keep_awake_due(&next, start + interval + 4u, always, false));
    CHECK(!psp_display_keep_awake_due(&next, start + interval + 5u, always, false));
    /* Foreground wait loops share the frame deadline. Exercise a page
       dialog past the shortest system backlight timeout, including ordinary
       waits that must not keep the display awake in the other modes. */
    uint64_t now = start + interval + 4u;
    for (unsigned second = 1u; second <= 125u; second++) {
        now += interval;
        CHECK(!psp_display_keep_awake_due(&next, now - 1u, always, false));
        CHECK(psp_display_keep_awake_due(&next, now, always, false));
    }
    CHECK(!psp_display_keep_awake_due(&next, now + 1u, always, false));
    CHECK(!psp_display_keep_awake_due(&next, now + interval, smart, false));
    CHECK(!psp_display_keep_awake_due(&next, now + interval, system, false));
    return true;
}

/*
 * The status line is static UI-side state, so it is asserted through the
 * pixels it produces: a HOME composite is the only observer there is.
 */
static bool test_device_status_clamp_and_clock_format(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t clamped[WIDTH * HEIGHT];
    static uint16_t full[WIDTH * HEIGHT];
    static uint16_t twelve[WIDTH * HEIGHT];
    static uint16_t blanked[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiHomeView home = {
        .tile_count = 1, .continue_count = 0, .engine_ready = true,
        .tiles = {{"WIKIPEDIA", "Articles and search"}}
    };
    psp_ui_show_home(&ui);
    psp_ui_set_home(&ui, &home);

    /* A pack reporting over 100% is a reading to clamp; blanking the clock
       and the battery with it would be a worse answer than 100%. */
    psp_ui_set_device_status(13, 42, 100, false, false, -1);
    psp_ui_composite(&ui, full, WIDTH, HEIGHT, WIDTH);
    psp_ui_set_device_status(13, 42, 137, false, false, -1);
    psp_ui_composite(&ui, clamped, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(clamped, full, sizeof(full)) == 0);

    /* An hour that cannot exist is still a bad reading, not a clampable
       one, and still invalidates the line. */
    psp_ui_set_device_status(24, 42, 62, false, false, -1);
    psp_ui_composite(&ui, blanked, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(blanked, full, sizeof(full)) != 0);
    psp_ui_set_device_status(13, 42, -1, false, false, -1);
    psp_ui_composite(&ui, clamped, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(clamped, blanked, sizeof(blanked)) == 0);

    /* The 12-hour preference reaches the pixels: "1:42 PM" is not the same
       string, nor the same width, as "13:42". */
    psp_ui_set_device_status(13, 42, 100, false, true, -1);
    psp_ui_composite(&ui, twelve, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(twelve, full, sizeof(full)) != 0);
    CHECK(memcmp(twelve, blanked, sizeof(blanked)) != 0);

    /* Midnight and noon are the two hours the 12-hour mapping gets wrong
       if it forgets that 0 means 12; they must not render alike. */
    psp_ui_set_device_status(0, 42, 100, false, true, -1);
    psp_ui_composite(&ui, clamped, WIDTH, HEIGHT, WIDTH);
    psp_ui_set_device_status(12, 42, 100, false, true, -1);
    psp_ui_composite(&ui, full, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(clamped, full, sizeof(full)) != 0);

    psp_ui_set_device_status(14, 8, 62, false, false, -1);
    return true;
}

/*
 * Wifi bars: a negative count is absent (no cluster drawn), a non-negative
 * count draws the cluster with that many bars filled, and counts above the
 * maximum clamp rather than overflow. Each distinction has to reach the
 * pixels, and "absent" must not render like "zero".
 */
static bool test_wifi_status_bars(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t absent[WIDTH * HEIGHT];
    static uint16_t zero[WIDTH * HEIGHT];
    static uint16_t some[WIDTH * HEIGHT];
    static uint16_t full[WIDTH * HEIGHT];
    static uint16_t over[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiHomeView home = {
        .tile_count = 1, .continue_count = 0, .engine_ready = true,
        .tiles = {{"WIKIPEDIA", "Articles and search"}}
    };
    psp_ui_show_home(&ui);
    psp_ui_set_home(&ui, &home);

    psp_ui_set_device_status(13, 42, 62, false, false, -1);
    psp_ui_composite(&ui, absent, WIDTH, HEIGHT, WIDTH);
    /* Zero bars is still a cluster (empty outlines), so it is not absent. */
    psp_ui_set_device_status(13, 42, 62, false, false, 0);
    psp_ui_composite(&ui, zero, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(zero, absent, sizeof(absent)) != 0);
    /* Filling bars changes the pixels, and a stronger reading differs from
       a weaker one. */
    psp_ui_set_device_status(13, 42, 62, false, false, 2);
    psp_ui_composite(&ui, some, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(some, zero, sizeof(zero)) != 0);
    psp_ui_set_device_status(13, 42, 62, false, false, 4);
    psp_ui_composite(&ui, full, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(full, some, sizeof(some)) != 0);
    /* Above the maximum clamps to the maximum rather than overflowing. */
    psp_ui_set_device_status(13, 42, 62, false, false, 9);
    psp_ui_composite(&ui, over, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(over, full, sizeof(full)) == 0);

    psp_ui_set_device_status(14, 8, 62, false, false, -1);
    return true;
}

/*
 * Only the three exact legacy collection URLs map onto a COLLECTIONS
 * section; a trailing slash is tolerated, but a deeper /offline item route
 * or a look-alike host is not a collection. The dispatch that routes these
 * to the native surface is PSP-only, so the classifier it leans on is
 * exercised here directly.
 */
static bool test_legacy_collection_url_classification(void)
{
    PspUiCollectionSection section = PSP_UI_COLLECTION_OFFLINE;

    section = PSP_UI_COLLECTION_OFFLINE;
    CHECK(psp_ui_legacy_collection_url(
              "https://tilefinch.local/bookmarks", &section));
    CHECK(section == PSP_UI_COLLECTION_BOOKMARKS);
    CHECK(psp_ui_legacy_collection_url(
              "https://tilefinch.local/bookmarks/", &section));
    CHECK(section == PSP_UI_COLLECTION_BOOKMARKS);

    section = PSP_UI_COLLECTION_OFFLINE;
    CHECK(psp_ui_legacy_collection_url(
              "https://tilefinch.local/history", &section));
    CHECK(section == PSP_UI_COLLECTION_HISTORY);

    section = PSP_UI_COLLECTION_BOOKMARKS;
    CHECK(psp_ui_legacy_collection_url(
              "https://tilefinch.local/offline", &section));
    CHECK(section == PSP_UI_COLLECTION_OFFLINE);
    section = PSP_UI_COLLECTION_BOOKMARKS;
    CHECK(psp_ui_legacy_collection_url(
              "https://tilefinch.local/offline/", &section));
    CHECK(section == PSP_UI_COLLECTION_OFFLINE);

    /* Deeper offline routes stay with the ordinary navigation arms. */
    CHECK(!psp_ui_legacy_collection_url(
              "https://tilefinch.local/offline/video?id=3", NULL));
    CHECK(!psp_ui_legacy_collection_url(
              "https://tilefinch.local/offline/youtube?id=abc", NULL));
    /* No boundary, wrong host, and NULL are all non-matches. */
    CHECK(!psp_ui_legacy_collection_url(
              "https://tilefinch.local/bookmarksss", NULL));
    CHECK(!psp_ui_legacy_collection_url(
              "https://example.com/bookmarks", NULL));
    CHECK(!psp_ui_legacy_collection_url(NULL, NULL));

    /* A non-match must not disturb the caller's section. */
    section = PSP_UI_COLLECTION_HISTORY;
    CHECK(!psp_ui_legacy_collection_url(
              "https://tilefinch.local/settings", &section));
    CHECK(section == PSP_UI_COLLECTION_HISTORY);
    return true;
}

/*
 * The built-in start page is native chrome; the engine generator that once
 * served https://tilefinch.local/home is gone and no adapter claims the
 * host. Seven navigation sites can hand that URL to a page load -- a
 * submitted link, history back/forward, reload, a tab destination, a typed
 * address, a bookmark or history row, and the network gate -- and all of
 * them ask this one classifier first, so what it accepts is what decides
 * whether the user reaches HOME or an error page. That makes the accepted
 * set worth pinning here rather than only on the device.
 */
static bool test_native_home_url_classification(void)
{
    CHECK(psp_ui_native_home_url("https://tilefinch.local/home"));
    /* A trailing slash is the same address, and a restored tab or a
       bookmark may well have stored it that way. */
    CHECK(psp_ui_native_home_url("https://tilefinch.local/home/"));

    /* Anything under /home is a different document and must keep going to
       the ordinary navigation arms rather than silently becoming HOME. */
    CHECK(!psp_ui_native_home_url("https://tilefinch.local/home/x"));
    CHECK(!psp_ui_native_home_url("https://tilefinch.local/home?q=1"));
    /* No boundary: a longer path that merely starts with the prefix. */
    CHECK(!psp_ui_native_home_url("https://tilefinch.local/homepage"));
    /* The bare host is not the start page; the five sites that already
       routed never accepted it, so neither does the shared classifier. */
    CHECK(!psp_ui_native_home_url("https://tilefinch.local/"));
    /* Other internal surfaces and other hosts are not HOME. */
    CHECK(!psp_ui_native_home_url("https://tilefinch.local/bookmarks"));
    CHECK(!psp_ui_native_home_url("https://example.com/home"));
    CHECK(!psp_ui_native_home_url("http://tilefinch.local/home"));
    CHECK(!psp_ui_native_home_url(""));
    CHECK(!psp_ui_native_home_url(NULL));

    /* The origin boundary is broader than HOME because it is also the
       network-fallthrough guard for generated pages.  Hostname prefixes and
       insecure lookalikes must not be mistaken for the reserved origin. */
    CHECK(psp_ui_internal_url("https://tilefinch.local"));
    CHECK(psp_ui_internal_url("https://tilefinch.local/"));
    CHECK(psp_ui_internal_url("https://tilefinch.local?view=compact"));
    CHECK(psp_ui_internal_url("https://tilefinch.local:443/screenshots"));
    CHECK(psp_ui_internal_url("https://tilefinch.local/screenshots"));
    CHECK(psp_ui_internal_url("https://tilefinch.local/unknown/path"));
    CHECK(!psp_ui_internal_url("https://tilefinch.local.evil/home"));
    CHECK(!psp_ui_internal_url("https://tilefinch.local:444/home"));
    CHECK(!psp_ui_internal_url("http://tilefinch.local/home"));
    CHECK(!psp_ui_internal_url(""));
    CHECK(!psp_ui_internal_url(NULL));
    return true;
}

/*
 * The tab thumbnail placeholder is one letter. It used to be produced by
 * character-capping the whole title, which tripped the shared text
 * helper's ellipsis path with no right bound to stop it, so three dots
 * marched out of the 60px box and onto the domain line. Rendering the
 * same first letter as a whole title and as a one-character title must
 * therefore produce the same pixels.
 */
static bool test_tab_placeholder_draws_one_letter(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t from_long[WIDTH * HEIGHT];
    static uint16_t from_short[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiTabsView tabs = {.count = 1, .active_index = 0};
    snprintf(tabs.titles[0], sizeof(tabs.titles[0]), "PlayStation Portable");
    snprintf(tabs.domains[0], sizeof(tabs.domains[0]), "en.wikipedia.org");
    psp_ui_set_tabs(&ui, &tabs);
    ui.screen = PSP_UI_SCREEN_TABS;
    ui.tab_selection = 0;
    ui.toast_frames = 0;
    psp_ui_composite(&ui, from_long, WIDTH, HEIGHT, WIDTH);

    snprintf(tabs.titles[0], sizeof(tabs.titles[0]), "P");
    psp_ui_set_tabs(&ui, &tabs);
    psp_ui_composite(&ui, from_short, WIDTH, HEIGHT, WIDTH);

    /*
     * Compare everything left of the title column. draw_tabs puts the
     * panel at x=52, the 60px thumbnail box at +13 (so it ends at 125),
     * and the title at +82 (134) -- where the two fixtures are supposed
     * to differ. The dots used to land in the gap between the two.
     */
    for (int y = 0; y < HEIGHT; y++) {
        for (int x = 0; x < 134; x++) {
            size_t at = (size_t) y * WIDTH + (size_t) x;
            CHECK(from_long[at] == from_short[at]);
        }
    }
    return true;
}

static bool test_analog_cursor_and_drag(void)
{
    PspUiState threshold_ui;
    psp_ui_init(&threshold_ui);
    PspUiInput threshold = {
        .analog_x = 153, .analog_y = 128, .elapsed_ms = 16
    };
    PspUiIntent threshold_intent = psp_ui_update(&threshold_ui, &threshold);
    CHECK(threshold_intent.pointer_phase == PSP_UI_POINTER_MOVE
          && threshold_intent.pointer_x == 241
          && threshold_ui.cursor_fade == PSP_THEME_MOTION_FOCUS_FRAMES);

    PspUiState ui;
    psp_ui_init(&ui);
    CHECK(ui.analog_cursor_enabled && !ui.cursor_visible);
    PspUiInput input = {
        .analog_x = 255, .analog_y = 128, .elapsed_ms = 20
    };
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(ui.cursor_visible && intent.pointer_phase == PSP_UI_POINTER_MOVE
          && intent.pointer_x > 240 && intent.pointer_y == 136
          && intent.scroll_delta == 0);
    int retained_x = intent.pointer_x;

    input.analog_x = 128;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    input.held = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.pointer_phase == PSP_UI_POINTER_DOWN
          && ui.cursor_pointer_down);
    input.pressed = 0;
    input.analog_x = 255;
    input.analog_y = 255;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.pointer_phase == PSP_UI_POINTER_MOVE
          && ui.cursor_pointer_down
          && intent.pointer_x > retained_x && intent.pointer_y > 136);
    input.held = 0;
    input.analog_x = 128;
    input.analog_y = 128;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.pointer_phase == PSP_UI_POINTER_UP
          && !ui.cursor_pointer_down);

    int before_dpad_x = ui.cursor_x_milli;
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    /* The first direction after pointing hands the cursor position to focus
       instead of moving focus from wherever it happened to be. */
    CHECK(!ui.cursor_visible
          && intent.action == PSP_UI_ACTION_FOCUS_AT
          && ui.cursor_x_milli == before_dpad_x);
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_FOCUS_LEFT
          && ui.cursor_x_milli == before_dpad_x);
    input.pressed = 0;
    input.analog_x = 255;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.cursor_visible && ui.cursor_x_milli > before_dpad_x);

    input.analog_x = 128;
    for (unsigned elapsed = 0; elapsed < 2100; elapsed += 20)
        intent = psp_ui_update(&ui, &input);
    CHECK(!ui.cursor_visible);

    ui.cursor_y_milli = 271000;
    input.analog_y = 255;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.cursor_visible && intent.scroll_delta > 0);

    input.pressed = PSP_UI_BUTTON_CONFIRM;
    input.held = PSP_UI_BUTTON_CONFIRM;
    input.analog_y = 128;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.pointer_phase == PSP_UI_POINTER_DOWN);
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.pointer_phase == PSP_UI_POINTER_CANCEL
          && intent.action == PSP_UI_ACTION_FOCUS_AT
          && !ui.cursor_pointer_down && !ui.cursor_visible);
    input.pressed = 0;
    input.held = 0;
    input.analog_x = 255;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.cursor_visible);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    input.held = PSP_UI_BUTTON_CONFIRM;
    input.analog_x = 128;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.pointer_phase == PSP_UI_POINTER_DOWN);
    input.pressed = PSP_UI_BUTTON_MENU;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.pointer_phase == PSP_UI_POINTER_CANCEL
          && !ui.cursor_pointer_down
          && ui.screen == PSP_UI_SCREEN_MENU);

    ui.screen = PSP_UI_SCREEN_PAGE;
    input.pressed = 0;
    input.held = 0;
    input.analog_x = 255;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.cursor_visible);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    input.held = PSP_UI_BUTTON_CONFIRM;
    input.analog_x = 128;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.pointer_phase == PSP_UI_POINTER_DOWN
          && ui.cursor_pointer_down);
    psp_ui_suspend_page_input(&ui);
    CHECK(!ui.cursor_pointer_down);
    input.pressed = 0;
    input.held = 0;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.pointer_phase == PSP_UI_POINTER_NONE);
    return true;
}

static bool test_autohide_and_loading(void)
{
    PspUiToolbarGesture gesture = {0};
    /* A slow layout BEFORE the first held sample is not button-hold time. */
    CHECK(psp_ui_toolbar_gesture_update(&gesture, true, true, 1000u)
          == PSP_UI_TOOLBAR_GESTURE_NONE);
    CHECK(psp_ui_toolbar_gesture_update(&gesture, false, true, 1000u)
          == PSP_UI_TOOLBAR_GESTURE_TAP);
    CHECK(psp_ui_toolbar_gesture_update(&gesture, true, true, 16u)
          == PSP_UI_TOOLBAR_GESTURE_NONE);
    CHECK(psp_ui_toolbar_gesture_update(&gesture, true, true, 699u)
          == PSP_UI_TOOLBAR_GESTURE_NONE);
    CHECK(psp_ui_toolbar_gesture_update(&gesture, true, true, 1u)
          == PSP_UI_TOOLBAR_GESTURE_READER);
    CHECK(psp_ui_toolbar_gesture_update(&gesture, true, true, 1000u)
          == PSP_UI_TOOLBAR_GESTURE_NONE);
    CHECK(psp_ui_toolbar_gesture_update(&gesture, false, true, 16u)
          == PSP_UI_TOOLBAR_GESTURE_NONE);
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiInput idle = { .analog_x = 128, .analog_y = 128 };
    for (unsigned at = 0; at < 241; at++) (void) psp_ui_update(&ui, &idle);
    CHECK(!ui.chrome_visible);
    psp_ui_set_loading(&ui, true, -1);
    CHECK(ui.chrome_visible);
    psp_ui_set_loading(&ui, true, 420);
    psp_ui_set_loading(&ui, true, 310);
    CHECK(ui.progress_per_mille == 420);
    psp_ui_set_loading(&ui, true, 735);
    CHECK(ui.progress_per_mille == 735);
    for (unsigned at = 0; at < 300; at++) (void) psp_ui_update(&ui, &idle);
    CHECK(ui.chrome_visible);
    PspUiInput triangle = idle;
    triangle.pressed = PSP_UI_BUTTON_TOOLBAR;
    CHECK(psp_ui_update(&ui, &triangle).visual_changed);
    CHECK(!ui.chrome_visible);
    psp_ui_set_loading(&ui, true, 800);
    CHECK(!ui.chrome_visible);
    psp_ui_set_loading(&ui, false, 1000);
    CHECK(!ui.chrome_visible);
    psp_ui_set_loading(&ui, true, 0);
    CHECK(ui.chrome_visible);
    return true;
}

static bool test_navigation_target_replaces_incumbent_address(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_page(
        &ui, "YouTube", "https://www.youtube.com/watch?v=old", true);
    psp_ui_set_navigation_target(
        &ui, "https://en.wikipedia.org/wiki/PlayStation_Portable");
    CHECK(strcmp(
              ui.url,
              "https://en.wikipedia.org/wiki/PlayStation_Portable") == 0
          && strcmp(ui.title, "Opening page") == 0
          && ui.secure);
    psp_ui_set_navigation_target(&ui, "http://example.test/plain");
    CHECK(strcmp(ui.url, "http://example.test/plain") == 0
          && !ui.secure);
    return true;
}

static bool test_clamping_and_bounded_state(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    char long_text[1024];
    memset(long_text, 'x', sizeof(long_text));
    long_text[sizeof(long_text) - 1] = '\0';
    psp_ui_set_page(&ui, long_text, long_text, true);
    CHECK(ui.title[sizeof(ui.title) - 1] == '\0');
    CHECK(ui.url[sizeof(ui.url) - 1] == '\0');
    psp_ui_set_scroll(&ui, 900, 100);
    CHECK(ui.scroll_y == 100 && ui.maximum_scroll_y == 100);
    psp_ui_set_focus(&ui, true, 120, 80, 0, 0);
    CHECK(ui.has_focus && ui.focus_width == 0 && ui.focus_height == 0);
    psp_ui_set_focus(&ui, true, 120, 80, -1, 0);
    CHECK(!ui.has_focus);
    CHECK(psp_ui_state_bytes() <= 1024);
    return true;
}

static bool test_custom_theme_file_is_bounded_and_atomic(void)
{
    const char *path = "/tmp/tilefinch-theme-test.tfth";
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL);
    CHECK(fputs(
        "tilefinch-theme\n"
        "format=1\n"
        "name=Harbor Blue\n"
        "ground=#112233\n"
        "panel=#E8EDF5\n"
        "text=#10213A\n"
        "accent=#336699\n"
        "accent_high=#77AADD\n", file) >= 0);
    CHECK(fclose(file) == 0);
    char error[64];
    CHECK(psp_ui_theme_load_custom_file(path, error, sizeof(error)));
    const PspUiThemePalette *custom =
        psp_ui_theme_palette(BROWSER_CHROME_THEME_CUSTOM);
    CHECK(custom->ground == PSP_THEME_RGB(0x11, 0x22, 0x33));
    CHECK(custom->panel == PSP_THEME_RGB(0xE8, 0xED, 0xF5));
    CHECK(custom->accent == PSP_THEME_RGB(0x33, 0x66, 0x99));
    CHECK(strcmp(psp_ui_theme_custom_label(), "Harbor Blue") == 0);
    uint16_t retained = custom->accent;

    file = fopen(path, "wb");
    CHECK(file != NULL);
    CHECK(fputs(
        "tilefinch-theme\nformat=1\naccent=#123456\naccent=broken\n",
        file) >= 0);
    CHECK(fclose(file) == 0);
    CHECK(!psp_ui_theme_load_custom_file(path, error, sizeof(error)));
    CHECK(psp_ui_theme_palette(BROWSER_CHROME_THEME_CUSTOM)->accent
          == retained);

    file = fopen(path, "wb");
    CHECK(file != NULL);
    CHECK(fputs(
        "tilefinch-theme\nformat=3\naccent=#123456\n", file) >= 0);
    CHECK(fclose(file) == 0);
    CHECK(!psp_ui_theme_load_custom_file(path, error, sizeof(error)));
    CHECK(strcmp(error, "UNSUPPORTED THEME FORMAT") == 0);
    CHECK(psp_ui_theme_palette(BROWSER_CHROME_THEME_CUSTOM)->accent
          == retained);

    file = fopen(path, "wb");
    CHECK(file != NULL);
    CHECK(fputs("tilefinch-theme\naccent=#123456\n", file) >= 0);
    CHECK(fclose(file) == 0);
    CHECK(!psp_ui_theme_load_custom_file(path, error, sizeof(error)));
    CHECK(strcmp(error, "THEME FORMAT MISSING") == 0);
    CHECK(psp_ui_theme_palette(BROWSER_CHROME_THEME_CUSTOM)->accent
          == retained);

    file = fopen(path, "wb");
    CHECK(file != NULL);
    CHECK(fputs("tilefinch-theme\nformat=1\n", file) >= 0);
    for (unsigned at = 0; at < PSP_UI_THEME_FIELD_LIMIT; at++)
        CHECK(fputs("# bounded comment\n", file) >= 0);
    CHECK(fputs("accent=#123456\n", file) >= 0);
    CHECK(fclose(file) == 0);
    CHECK(!psp_ui_theme_load_custom_file(path, error, sizeof(error)));
    CHECK(strcmp(error, "TOO MANY THEME LINES") == 0);
    CHECK(psp_ui_theme_palette(BROWSER_CHROME_THEME_CUSTOM)->accent
          == retained);
    CHECK(remove(path) == 0);
    return true;
}

static bool test_theme_catalog_is_bounded_sorted_and_selectable(void)
{
    const char *directory = "/tmp/tilefinch-theme-catalog";
    (void) mkdir(directory, 0700);
    char alpha[128], zulu[128], invalid[128];
    snprintf(alpha, sizeof(alpha), "%s/alpha-night.tfth", directory);
    snprintf(zulu, sizeof(zulu), "%s/zulu.tfth", directory);
    snprintf(invalid, sizeof(invalid), "%s/not-a-theme.tfth", directory);
    FILE *file = fopen(zulu, "wb");
    CHECK(file != NULL
          && fputs("tilefinch-theme\nformat=1\nname=Zulu Blue\naccent=#123456\n",
                   file) >= 0
          && fclose(file) == 0);
    file = fopen(alpha, "wb");
    CHECK(file != NULL
          && fputs("tilefinch-theme\nformat=1\naccent=#ABCDEF\n", file) >= 0
          && fclose(file) == 0);
    file = fopen(invalid, "wb");
    CHECK(file != NULL && fputs("not a theme\n", file) >= 0
          && fclose(file) == 0);

    Budget budget;
    budget_init(&budget, 4096u);
    char error[64];
    PspUiThemeCatalog *catalog = psp_ui_theme_catalog_create(
        &budget, directory, "zulu.tfth", error, sizeof(error));
    CHECK(catalog != NULL && error[0] == '\0'
          && psp_ui_theme_catalog_count(catalog) == 2u
          && strcmp(psp_ui_theme_catalog_label(catalog, 0), "Alpha Night") == 0
          && strcmp(psp_ui_theme_catalog_label(catalog, 1), "Zulu Blue") == 0
          && strcmp(psp_ui_theme_catalog_filename(catalog, 1),
                    "zulu.tfth") == 0
          && psp_ui_theme_catalog_selected(catalog) == 1u
          && psp_ui_theme_catalog_accent(catalog, 0)
                 == PSP_THEME_RGB(0xAB, 0xCD, 0xEF)
          && !psp_ui_theme_catalog_truncated(catalog));
    psp_ui_theme_catalog_bind(catalog);

    PspUiState ui;
    psp_ui_init(&ui);
    ui.screen = PSP_UI_SCREEN_THEME_OPTIONS;
    ui.chrome_theme = BROWSER_CHROME_THEME_CUSTOM;
    ui.data_options_selection = BROWSER_CHROME_THEME_CUSTOM + 1u;
    PspUiInput input = {.pressed = PSP_UI_BUTTON_CONFIRM,
                        .analog_x = 128, .analog_y = 128};
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(intent.theme_selected
          && intent.theme_index == BROWSER_CHROME_THEME_CUSTOM + 1u
          && ui.screen == PSP_UI_SCREEN_OPTION_ITEMS);

    psp_ui_theme_catalog_bind(NULL);
    psp_ui_theme_catalog_destroy(catalog);
    CHECK(budget.current == 0u);

    char extras[13][128];
    for (size_t at = 0; at < 13u; at++) {
        snprintf(extras[at], sizeof(extras[at]), "%s/early-%02u.tfth",
                 directory, (unsigned) at);
        file = fopen(extras[at], "wb");
        CHECK(file != NULL
              && fprintf(file,
                         "tilefinch-theme\nformat=1\nname=Early %02u\n"
                         "accent=#234567\n",
                         (unsigned) at) > 0
              && fclose(file) == 0);
    }
    catalog = psp_ui_theme_catalog_create(
        &budget, directory, "zulu.tfth", error, sizeof(error));
    size_t selected = psp_ui_theme_catalog_selected(catalog);
    CHECK(catalog != NULL && psp_ui_theme_catalog_count(catalog)
                                == PSP_UI_THEME_CATALOG_LIMIT
          && psp_ui_theme_catalog_truncated(catalog)
          && selected != SIZE_MAX
          && strcmp(psp_ui_theme_catalog_filename(catalog, selected),
                    "zulu.tfth") == 0);
    psp_ui_theme_catalog_destroy(catalog);
    CHECK(budget.current == 0u);
    for (size_t at = 0; at < 13u; at++) CHECK(remove(extras[at]) == 0);
    CHECK(remove(alpha) == 0 && remove(zulu) == 0 && remove(invalid) == 0
          && rmdir(directory) == 0);
    return true;
}

/* Every overlay uses the complete selected palette. Dark accents retain a
   common ground, while Daylight and Custom are allowed to replace it. */
static bool test_panels_draw_the_token_ground(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t frame[WIDTH * HEIGHT];
    static const PspUiScreen panels[] = {
        PSP_UI_SCREEN_MENU, PSP_UI_SCREEN_PAGE_TOOLS,
        PSP_UI_SCREEN_SITE_CONTROLS, PSP_UI_SCREEN_PAGE_INFORMATION,
        PSP_UI_SCREEN_FAILURE_RECOVERY,
        PSP_UI_SCREEN_HELP, PSP_UI_SCREEN_HELP_DETAIL,
        PSP_UI_SCREEN_OPTIONS,
        PSP_UI_SCREEN_OPTION_ITEMS, PSP_UI_SCREEN_THEME_OPTIONS,
        PSP_UI_SCREEN_DATA_OPTIONS,
        PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS, PSP_UI_SCREEN_GLYPH_OPTIONS,
        PSP_UI_SCREEN_VIDEO_LANGUAGE_OPTIONS,
        PSP_UI_SCREEN_TABS,
        PSP_UI_SCREEN_UPDATE, PSP_UI_SCREEN_UPDATE_VERSIONS,
        PSP_UI_SCREEN_STORAGE_SITE, PSP_UI_SCREEN_STORAGE_OFFER
    };
    static const unsigned themes[] = {
        BROWSER_CHROME_THEME_FINCH, BROWSER_CHROME_THEME_OCEAN,
        BROWSER_CHROME_THEME_PLUM, BROWSER_CHROME_THEME_EMBER,
        BROWSER_CHROME_THEME_LIGHT, BROWSER_CHROME_THEME_CUSTOM
    };
    for (size_t theme = 0; theme < sizeof(themes) / sizeof(themes[0]);
         theme++) {
        for (size_t at = 0; at < sizeof(panels) / sizeof(panels[0]); at++) {
            PspUiState ui;
            psp_ui_init(&ui);
            psp_ui_set_page(
                &ui, "Wikipedia", "https://en.wikipedia.org/", true);
            ui.chrome_theme = (uint8_t) themes[theme];
            ui.screen = panels[at];
            ui.toast_frames = 0;
            ui.overlay_animation_frames = 0;
            for (size_t pixel = 0; pixel < WIDTH * HEIGHT; pixel++)
                frame[pixel] = 0xffffu;
            psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
            /*
             * Counted, not sampled: the panels do not share a footer y or a
             * clear interior pixel, only the tokens they are made of. A
             * panel that brings back its own ground (the cold navy, or a
             * per-theme tint) collapses these counts.
             */
            size_t ground = 0, hint = 0;
            const PspUiThemePalette *palette = psp_ui_theme_palette(
                (BrowserChromeTheme) themes[theme]);
            for (size_t pixel = 0; pixel < WIDTH * HEIGHT; pixel++) {
                if (frame[pixel] == palette->panel) ground++;
                else if (frame[pixel] == palette->hint_bar) hint++;
            }
            CHECK(ground > 10000u);
            CHECK(hint > 1000u);
        }
    }
    return true;
}

/* Colors the chrome once drew whatever theme was selected: the Ember
   accent pair, the warning orange that titled the failure sheet, the pink
   failed-video headline and the retired navy startup neutrals. None may
   appear on a surface drawn in another theme. */
static size_t retired_chrome_pixels(const uint16_t *frame, size_t count,
                                    BrowserChromeTheme theme)
{
    const uint16_t retired[] = {
        PSP_THEME_ACCENT_EMBER, PSP_THEME_ACCENT_EMBER_HI,
        PSP_THEME_RGB(248, 160, 160), PSP_THEME_RGB(13, 32, 43),
        PSP_THEME_RGB(236, 244, 244), PSP_THEME_RGB(128, 151, 161)
    };
    size_t found = 0;
    for (size_t pixel = 0; pixel < count; pixel++) {
        for (size_t at = 0; at < sizeof(retired) / sizeof(retired[0]); at++) {
            /* Ember's own accent is the one place its pair belongs. */
            if (theme == BROWSER_CHROME_THEME_EMBER && at < 2u) continue;
            if (frame[pixel] == retired[at]) found++;
        }
    }
    return found;
}

static size_t color_pixels(const uint16_t *frame, size_t count,
                           uint16_t color)
{
    size_t found = 0;
    for (size_t pixel = 0; pixel < count; pixel++)
        if (frame[pixel] == color) found++;
    return found;
}

/* Dialogs with a choice mark it with the selected theme's accent, and none
   keeps a color of its own: the "Page did not open" sheet drew its title in
   the fixed warning orange and its choice in a neutral grey, so under every
   theme it looked like the old Ember default. */
static bool test_dialogs_follow_the_selected_accent(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t frame[WIDTH * HEIGHT];
    const char *path = "/tmp/tilefinch-theme-accent-test.tfth";
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL);
    CHECK(fputs("tilefinch-theme\nformat=1\nname=Accent Probe\n"
                "accent=#2BD96E\naccent_high=#9CF0BC\n", file) >= 0);
    CHECK(fclose(file) == 0);
    char error[64];
    CHECK(psp_ui_theme_load_custom_file(path, error, sizeof(error)));
    CHECK(remove(path) == 0);

    static const unsigned themes[] = {
        BROWSER_CHROME_THEME_FINCH, BROWSER_CHROME_THEME_OCEAN,
        BROWSER_CHROME_THEME_PLUM, BROWSER_CHROME_THEME_EMBER,
        BROWSER_CHROME_THEME_LIGHT, BROWSER_CHROME_THEME_CUSTOM
    };
    for (size_t theme = 0; theme < sizeof(themes) / sizeof(themes[0]);
         theme++) {
        const PspUiThemePalette *palette = psp_ui_theme_palette(
            (BrowserChromeTheme) themes[theme]);
        for (unsigned surface = 0; surface < 4u; surface++) {
            PspUiState ui;
            psp_ui_init(&ui);
            psp_ui_set_page(&ui, "github.com",
                            "https://github.com/example/issues/1", true);
            ui.chrome_theme = (uint8_t) themes[theme];
            if (surface == 0u) {
                psp_ui_show_status(
                    &ui, "Could not reach the site\nCheck Wi-Fi, then Retry",
                    300);
                psp_ui_show_failure_recovery(
                    &ui, "Could not reach the site\nCheck Wi-Fi, then Retry",
                    PSP_UI_FAILURE_DISABLE_JAVASCRIPT);
            } else if (surface == 1u) {
                psp_ui_show_failure_recovery_actions(&ui, "Failed", 0u);
                ui.failure_recovery_heavy = true;
            } else if (surface == 2u) {
                psp_ui_show_youtube_login_offer(&ui);
            } else {
                ui.screen = PSP_UI_SCREEN_MENU;
            }
            ui.toast_frames = 0;
            ui.overlay_animation_frames = 0;
            for (size_t pixel = 0; pixel < WIDTH * HEIGHT; pixel++)
                frame[pixel] = 0xffffu;
            psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
            /* The selected row is an accent pill: hundreds of pixels. */
            CHECK(color_pixels(frame, WIDTH * HEIGHT, palette->accent)
                  > 2000u);
            CHECK(retired_chrome_pixels(
                      frame, WIDTH * HEIGHT,
                      (BrowserChromeTheme) themes[theme]) == 0u);
            /* Neither recovery sheet is titled in the warning color. */
            if (surface < 2u)
                CHECK(color_pixels(frame, WIDTH * HEIGHT, palette->warn)
                      == 0u);
        }

        /* The failed-video panel states its failure in the theme's text;
           the accent is its Retry. */
        PspUiMediaState media;
        PspUiMediaPresentation presentation;
        psp_ui_media_init(&media);
        psp_ui_media_bind_presentation(&media, &presentation);
        psp_ui_media_set(&media, true, false, false, UINT64_C(10000000),
                         UINT64_C(18950000), "Fixture video");
        psp_ui_media_set_error_reason(
            &media, "NETWORK PROBLEM", "Check Wi-Fi, then press X to retry");
        psp_ui_theme_select((BrowserChromeTheme) themes[theme]);
        for (size_t pixel = 0; pixel < WIDTH * HEIGHT; pixel++)
            frame[pixel] = 0xffffu;
        psp_ui_media_composite(&media, frame, WIDTH, HEIGHT, WIDTH);
        CHECK(color_pixels(frame, WIDTH * HEIGHT, palette->accent) > 1000u);
        CHECK(retired_chrome_pixels(
                  frame, WIDTH * HEIGHT,
                  (BrowserChromeTheme) themes[theme]) == 0u);
    }

    /* A startup surface drawn after the profile chose a theme (a startup
       failure) leaves that theme selected for the painters that read it
       directly, and draws only the default palette's own neutrals. */
    psp_ui_theme_select(BROWSER_CHROME_THEME_CUSTOM);
    psp_ui_startup_composite(PSP_UI_STARTUP_SPLASH, "STARTUP FAILED", 0,
                             frame, WIDTH, HEIGHT, WIDTH);
    CHECK(psp_ui_theme_active_palette
          == psp_ui_theme_palette(BROWSER_CHROME_THEME_CUSTOM));
    CHECK(retired_chrome_pixels(frame, WIDTH * HEIGHT,
                                BROWSER_CHROME_THEME_FINCH) == 0u);
    psp_ui_theme_select(BROWSER_CHROME_THEME_FINCH);
    return true;
}

/* WCAG contrast of two RGB565 colors, computed independently of the
   theme loader's integer tables. */
static double test_luminance(uint16_t color)
{
    unsigned channels[3] = {
        tilefinch_rgb5_to_u8(tilefinch_rgb565_red_code(color)),
        tilefinch_rgb6_to_u8(tilefinch_rgb565_green_code(color)),
        tilefinch_rgb5_to_u8(tilefinch_rgb565_blue_code(color))
    };
    double linear[3];
    for (size_t at = 0; at < 3u; at++) {
        double value = channels[at] / 255.0;
        linear[at] = value <= 0.04045 ? value / 12.92
            : pow((value + 0.055) / 1.055, 2.4);
    }
    return 0.2126 * linear[0] + 0.7152 * linear[1] + 0.0722 * linear[2];
}

static double test_contrast(uint16_t first, uint16_t second)
{
    double a = test_luminance(first) + 0.05;
    double b = test_luminance(second) + 0.05;
    return a > b ? a / b : b / a;
}

/* Recognisably red: red leads green and blue by a wide margin. */
static bool test_red_family(uint16_t color)
{
    unsigned red = tilefinch_rgb5_to_u8(tilefinch_rgb565_red_code(color));
    unsigned green = tilefinch_rgb6_to_u8(tilefinch_rgb565_green_code(color));
    unsigned blue = tilefinch_rgb5_to_u8(tilefinch_rgb565_blue_code(color));
    return red >= green + 60u && red >= blue + 60u;
}

static bool test_danger_reads_on(const PspUiThemePalette *palette)
{
    /* Danger text sits on the panel (unfocused rows, dialogs) and on the
       focused row (Site information, the Library). */
    return test_contrast(palette->danger, palette->panel) >= 4.5
        && test_contrast(palette->danger, palette->surface_focus) >= 4.5;
}

static bool test_write_text_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool written = fputs(text, file) >= 0;
    return fclose(file) == 0 && written;
}

/* Every built-in theme's danger color is red and reads at 4.5:1 on each
   surface it is drawn on, and on the ground and raised surface too. */
static bool test_builtin_danger_colors_read(void)
{
    static const BrowserChromeTheme themes[] = {
        BROWSER_CHROME_THEME_FINCH, BROWSER_CHROME_THEME_OCEAN,
        BROWSER_CHROME_THEME_PLUM, BROWSER_CHROME_THEME_EMBER,
        BROWSER_CHROME_THEME_LIGHT
    };
    for (size_t at = 0; at < sizeof(themes) / sizeof(themes[0]); at++) {
        const PspUiThemePalette *palette = psp_ui_theme_palette(themes[at]);
        CHECK(test_danger_reads_on(palette));
        CHECK(test_contrast(palette->danger, palette->ground) >= 4.5
              && test_contrast(palette->danger, palette->surface) >= 4.5);
        CHECK(test_red_family(palette->danger));
        /* Danger is not the warning color. */
        CHECK(palette->danger != palette->warn);
    }
    /* The old fixed red was 2.6:1 on Daylight's panel. */
    CHECK(test_contrast(PSP_THEME_RGB(239, 107, 117),
                        psp_ui_theme_palette(
                            BROWSER_CHROME_THEME_LIGHT)->panel) < 3.0);
    return true;
}

/* Every built-in theme's on-accent ink reads at 4.5:1 on the accent fill
   (the highlighted row, buttons, the selected key, the LIVE chip) and on
   accent HI, after RGB565 reduction. */
static bool test_builtin_on_accent_reads(void)
{
    static const BrowserChromeTheme themes[] = {
        BROWSER_CHROME_THEME_FINCH, BROWSER_CHROME_THEME_OCEAN,
        BROWSER_CHROME_THEME_PLUM, BROWSER_CHROME_THEME_EMBER,
        BROWSER_CHROME_THEME_LIGHT
    };
    for (size_t at = 0; at < sizeof(themes) / sizeof(themes[0]); at++) {
        const PspUiThemePalette *palette = psp_ui_theme_palette(themes[at]);
        CHECK(test_contrast(palette->on_accent, palette->accent) >= 4.5);
        CHECK(test_contrast(palette->on_accent, palette->accent_high)
              >= 4.5);
    }
    /* Midnight's earlier accent gave its ink only 4.15:1. */
    CHECK(test_contrast(PSP_THEME_RGB(0x3D, 0x78, 0xB6),
                        psp_ui_theme_palette(
                            BROWSER_CHROME_THEME_FINCH)->on_accent) < 4.5);
    return true;
}

/* A format 1 file predates `danger`; it still loads, with a red derived
   from its own surfaces. A file copying a built-in theme's surfaces gets
   that theme's danger. */
static bool test_theme_file_without_danger_derives_one(void)
{
    const char *path = "/tmp/tilefinch-theme-danger-test.tfth";
    char error[64];
    static const struct {
        const char *text;
        BrowserChromeTheme same_as;
    } files[] = {
        /* Forest, as shipped before format 2. */
        {"tilefinch-theme\nformat=1\nname=Forest\n"
         "ground=#0D1410\nground_reader=#111912\nchrome_bar=#0A100C\n"
         "hint_bar=#080D0A\npanel=#101812\nsurface=#18231C\n"
         "surface_focus=#223128\nline=#29372E\ntext=#F3F8F4\n"
         "text_body=#CBD8CE\ntext_muted=#839087\ntext_faint=#606C64\n"
         "accent=#4F9A72\naccent_high=#83C49D\non_accent=#07150D\n"
         "ok=#7FD6A2\nwarn=#E08A52\n", BROWSER_CHROME_THEME_FINCH},
        /* An accent-only file inherits Midnight's surfaces. */
        {"tilefinch-theme\nformat=1\naccent=#2BD96E\n",
         BROWSER_CHROME_THEME_FINCH},
        /* Daylight's surfaces. */
        {"tilefinch-theme\nformat=1\nname=Day Copy\n"
         "ground=#F2F5FA\npanel=#EDF1F7\nsurface=#FFFFFF\n"
         "surface_focus=#D7E6FA\ntext=#10213A\naccent=#24588F\n"
         "on_accent=#FFFFFF\n", BROWSER_CHROME_THEME_LIGHT},
        /* Format 2 without the field is the same as format 1. */
        {"tilefinch-theme\nformat=2\n"
         "ground=#F2F5FA\npanel=#EDF1F7\nsurface=#FFFFFF\n"
         "surface_focus=#D7E6FA\ntext=#10213A\n",
         BROWSER_CHROME_THEME_LIGHT},
        /* A cream light theme and a deep violet one: neither is a
           built-in, so the red is chosen for them. */
        {"tilefinch-theme\nformat=1\npanel=#F6EBD2\nsurface=#FFF8E8\n"
         "surface_focus=#E2CDA0\ntext=#2A1E0A\n", (BrowserChromeTheme) 0xff},
        {"tilefinch-theme\nformat=1\npanel=#24123A\nsurface=#2E1A48\n"
         "surface_focus=#3E2860\ntext=#F4EEFF\n", (BrowserChromeTheme) 0xff}
    };
    for (size_t at = 0; at < sizeof(files) / sizeof(files[0]); at++) {
        CHECK(test_write_text_file(path, files[at].text));
        CHECK(psp_ui_theme_load_custom_file(path, error, sizeof(error)));
        const PspUiThemePalette *custom =
            psp_ui_theme_palette(BROWSER_CHROME_THEME_CUSTOM);
        CHECK(test_danger_reads_on(custom));
        CHECK(test_red_family(custom->danger));
        if (files[at].same_as != (BrowserChromeTheme) 0xff)
            CHECK(custom->danger
                  == psp_ui_theme_palette(files[at].same_as)->danger);
    }

    /* Surfaces no red can read on keep a legible color: a mid-grey panel
       gets whichever of the reds and its own text contrasts most. */
    CHECK(test_write_text_file(path,
        "tilefinch-theme\nformat=1\npanel=#767676\n"
        "surface_focus=#767676\ntext=#000000\n"));
    CHECK(psp_ui_theme_load_custom_file(path, error, sizeof(error)));
    CHECK(test_contrast(
              psp_ui_theme_palette(BROWSER_CHROME_THEME_CUSTOM)->danger,
              PSP_THEME_RGB(0x76, 0x76, 0x76)) >= 4.5);

    /* Format 1 has no danger field; naming it there is an unknown field,
       as it is to a format 1 reader, wherever the format line sits. */
    uint16_t retained =
        psp_ui_theme_palette(BROWSER_CHROME_THEME_CUSTOM)->danger;
    static const char *const premature[] = {
        "tilefinch-theme\nformat=1\ndanger=#C01020\n",
        "tilefinch-theme\ndanger=#C01020\nformat=1\n"
    };
    for (size_t at = 0; at < 2u; at++) {
        CHECK(test_write_text_file(path, premature[at]));
        CHECK(!psp_ui_theme_load_custom_file(path, error, sizeof(error)));
        CHECK(strcmp(error, "UNKNOWN THEME FIELD") == 0);
        CHECK(psp_ui_theme_palette(BROWSER_CHROME_THEME_CUSTOM)->danger
              == retained);
    }
    CHECK(remove(path) == 0);
    return true;
}

/* A format 2 file naming every field, danger included, loads exactly;
   writing the loaded palette back out the way the theme designer does
   and loading that gives the same palette. */
static bool test_theme_file_round_trip_keeps_danger(void)
{
    static const char *const names[] = {
        "ground", "ground_reader", "chrome_bar", "hint_bar", "panel",
        "surface", "surface_focus", "line", "text", "text_body",
        "text_muted", "text_faint", "accent", "accent_high", "on_accent",
        "ok", "warn", "danger"
    };
    _Static_assert(sizeof(names) / sizeof(names[0])
                       == sizeof(PspUiThemePalette) / sizeof(uint16_t),
                   "every palette field is written");
    const char *path = "/tmp/tilefinch-theme-round-trip.tfth";
    CHECK(test_write_text_file(path,
        "tilefinch-theme\nformat=2\nname=Round Trip\n"
        "ground=#0D1410\nground_reader=#111912\nchrome_bar=#0A100C\n"
        "hint_bar=#080D0A\npanel=#101812\nsurface=#18231C\n"
        "surface_focus=#223128\nline=#29372E\ntext=#F3F8F4\n"
        "text_body=#CBD8CE\ntext_muted=#839087\ntext_faint=#606C64\n"
        "accent=#4F9A72\naccent_high=#83C49D\non_accent=#07150D\n"
        "ok=#7FD6A2\nwarn=#E08A52\ndanger=#FF8090\n"));
    char error[64];
    CHECK(psp_ui_theme_load_custom_file(path, error, sizeof(error)));
    PspUiThemePalette first =
        *psp_ui_theme_palette(BROWSER_CHROME_THEME_CUSTOM);
    CHECK(first.danger == PSP_THEME_RGB(0xFF, 0x80, 0x90));
    CHECK(first.warn == PSP_THEME_RGB(0xE0, 0x8A, 0x52));
    CHECK(strcmp(psp_ui_theme_custom_label(), "Round Trip") == 0);

    char text[PSP_UI_THEME_FILE_LIMIT];
    int length = snprintf(text, sizeof(text),
                          "tilefinch-theme\nformat=%d\nname=Round Trip\n",
                          PSP_UI_THEME_FORMAT_VERSION);
    const uint16_t *fields = (const uint16_t *) &first;
    for (size_t at = 0; at < sizeof(names) / sizeof(names[0]); at++) {
        uint16_t color = fields[at];
        length += snprintf(
            text + length, sizeof(text) - (size_t) length,
            "%s=#%02X%02X%02X\n", names[at],
            tilefinch_rgb5_to_u8(tilefinch_rgb565_red_code(color)),
            tilefinch_rgb6_to_u8(tilefinch_rgb565_green_code(color)),
            tilefinch_rgb5_to_u8(tilefinch_rgb565_blue_code(color)));
        CHECK(length > 0 && (size_t) length < sizeof(text));
    }
    CHECK(test_write_text_file(path, text));
    CHECK(psp_ui_theme_load_custom_file(path, error, sizeof(error)));
    CHECK(memcmp(psp_ui_theme_palette(BROWSER_CHROME_THEME_CUSTOM), &first,
                 sizeof(first)) == 0);
    CHECK(remove(path) == 0);
    return true;
}

/* The destructive rows draw in the selected theme's danger color: the
   Clear rows of Site data & storage, a site's Delete its data, Site
   information's Clear data and Reset permissions (focused and armed), and
   an armed Library delete. They drew a fixed red, which Daylight's panel
   left at 2.6:1, and the armed rows the warning color. */
static bool test_destructive_rows_use_the_danger_color(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t frame[WIDTH * HEIGHT];
    const char *path = "/tmp/tilefinch-theme-danger-rows.tfth";
    CHECK(test_write_text_file(path,
        "tilefinch-theme\nformat=1\npanel=#F6EBD2\nsurface=#FFF8E8\n"
        "surface_focus=#E2CDA0\ntext=#2A1E0A\ntext_body=#3A2E1A\n"
        "accent=#8A4B00\non_accent=#FFFFFF\n"));
    char error[64];
    CHECK(psp_ui_theme_load_custom_file(path, error, sizeof(error)));
    CHECK(remove(path) == 0);

    PspUiSiteStorageView view = {.count = 2};
    snprintf(view.stick_free, sizeof(view.stick_free), "1.2 GB free");
    snprintf(view.rows[0].origin, sizeof(view.rows[0].origin), "game.test");
    snprintf(view.rows[0].detail, sizeof(view.rows[0].detail), "1.4 MB");
    snprintf(view.rows[1].origin, sizeof(view.rows[1].origin), "news.test");
    snprintf(view.rows[1].detail, sizeof(view.rows[1].detail), "32 KB");
    static PspUiCollectionsView collections;
    memset(&collections, 0, sizeof(collections));
    collections.section = PSP_UI_COLLECTION_BOOKMARKS;
    collections.count = 3;
    for (size_t at = 0; at < collections.count; at++) {
        collections.rows[at].title = "Saved item";
        collections.rows[at].detail = "example.org";
        collections.rows[at].deletable = true;
    }

    static const unsigned themes[] = {
        BROWSER_CHROME_THEME_FINCH, BROWSER_CHROME_THEME_OCEAN,
        BROWSER_CHROME_THEME_PLUM, BROWSER_CHROME_THEME_EMBER,
        BROWSER_CHROME_THEME_LIGHT, BROWSER_CHROME_THEME_CUSTOM
    };
    const uint16_t old_red = PSP_THEME_RGB(239, 107, 117);
    for (size_t theme = 0; theme < sizeof(themes) / sizeof(themes[0]);
         theme++) {
        const PspUiThemePalette *palette = psp_ui_theme_palette(
            (BrowserChromeTheme) themes[theme]);
        for (unsigned surface = 0; surface < 4u; surface++) {
            PspUiState ui;
            psp_ui_init(&ui);
            psp_ui_set_page(&ui, "Publisher",
                            "https://publisher.example/article", true);
            ui.chrome_theme = (uint8_t) themes[theme];
            ui.base_screen = PSP_UI_SCREEN_PAGE;
            if (surface == 0u) {
                /* Two sites, then ten fixed rows; the last five are the
                   Clear rows, and the last of them is focused. */
                ui.screen = PSP_UI_SCREEN_DATA_OPTIONS;
                psp_ui_set_site_storage(&ui, &view);
                ui.data_options_selection = 2u + 9u;
            } else if (surface == 1u) {
                ui.screen = PSP_UI_SCREEN_STORAGE_SITE;
                psp_ui_set_site_storage(&ui, &view);
                ui.data_options_selection = 0u;
                ui.data_clear_confirmation = 0u;
            } else if (surface == 2u) {
                ui.screen = PSP_UI_SCREEN_PAGE_INFORMATION;
                ui.menu_selection = 3u;
                ui.data_clear_confirmation = 4u;
            } else {
                psp_ui_show_collections(&ui, PSP_UI_COLLECTION_BOOKMARKS);
                psp_ui_set_collections(&ui, &collections);
                ui.collections_selection = 1u;
                ui.collections_delete_confirmation = 2u;
            }
            ui.toast_frames = 0;
            ui.overlay_animation_frames = 0;
            for (size_t pixel = 0; pixel < WIDTH * HEIGHT; pixel++)
                frame[pixel] = 0xffffu;
            psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
            size_t danger = color_pixels(frame, WIDTH * HEIGHT,
                                         palette->danger);
            if (danger <= 200u)
                fprintf(stderr, "theme %u surface %u danger pixels %zu\n",
                        themes[theme], surface, danger);
            CHECK(danger > 200u);
            if (palette->danger != old_red)
                CHECK(color_pixels(frame, WIDTH * HEIGHT, old_red) == 0u);
            /* An armed delete is not drawn as a warning. */
            if (surface == 3u)
                CHECK(color_pixels(frame, WIDTH * HEIGHT, palette->warn)
                      == 0u);
        }
    }
    psp_ui_theme_select(BROWSER_CHROME_THEME_FINCH);
    return true;
}

static PspUiIntent site_storage_press(PspUiState *ui, uint32_t button)
{
    PspUiInput input = {
        .pressed = button, .analog_x = 128, .analog_y = 128
    };
    return psp_ui_update(ui, &input);
}

/* Exit to XMB takes a second X; nothing else, and no later visit, can
   complete a half-confirmed exit. */
static bool test_exit_needs_a_second_press(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    ui.base_screen = PSP_UI_SCREEN_PAGE;
    PspUiIntent intent = site_storage_press(&ui, PSP_UI_BUTTON_MENU);
    CHECK(ui.screen == PSP_UI_SCREEN_MENU);
    ui.menu_selection = 0u;
    site_storage_press(&ui, PSP_UI_BUTTON_UP);   /* wraps onto Exit */
    CHECK(ui.menu_selection == PSP_UI_MENU_ITEM_COUNT - 1u);
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.action == PSP_UI_ACTION_NONE
          && ui.screen == PSP_UI_SCREEN_MENU);
    /* Moving away and back disarms it. */
    site_storage_press(&ui, PSP_UI_BUTTON_UP);
    site_storage_press(&ui, PSP_UI_BUTTON_DOWN);
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.action == PSP_UI_ACTION_NONE);
    /* Closing the menu disarms it too. */
    site_storage_press(&ui, PSP_UI_BUTTON_CANCEL);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE);
    site_storage_press(&ui, PSP_UI_BUTTON_MENU);
    CHECK(ui.menu_selection == PSP_UI_MENU_ITEM_COUNT - 1u);
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.action == PSP_UI_ACTION_NONE);
    /* Releasing X between the presses keeps it armed. */
    CHECK(site_storage_press(&ui, 0u).action == PSP_UI_ACTION_NONE
          && ui.data_clear_confirmation != 0u);
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.action == PSP_UI_ACTION_EXIT);
    return true;
}

/* A permission row that cannot change says why instead of doing nothing. */
static bool test_unavailable_permission_rows_explain(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_page(&ui, "Page", "https://news.example/", true);
    ui.screen = PSP_UI_SCREEN_SITE_CONTROLS;
    ui.javascript_enabled = false;
    ui.content_blocker_mode = CONTENT_BLOCKER_OFF;
    ui.menu_selection = 0u;
    ui.toast_frames = 0u;
    PspUiIntent intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.setting.id == PSP_UI_SETTING_NONE && ui.toast_frames != 0
          && strstr(ui.status, "JAVASCRIPT IS OFF") != NULL);
    ui.menu_selection = 1u;
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.setting.id == PSP_UI_SETTING_NONE
          && strstr(ui.status, "CONTENT BLOCKER IS OFF") != NULL);
    psp_ui_set_page(&ui, "Blank", "about:blank", false);
    ui.menu_selection = 2u;
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.setting.id == PSP_UI_SETTING_NONE
          && strstr(ui.status, "NOT AVAILABLE") != NULL);
    return true;
}

/* Heavy pages: the offer answers like the storage offer (X this session,
   Triangle always, O or Menu not now) after the same arming window; the
   page-scripts status turns X into Stop page scripts while it shows; the
   recovery sheet takes its heavy title only when asked; the setting row
   cycles Ask, Run, Basic view. */
static bool test_heavy_page_screens(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t frame[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_page(&ui, "VK", "https://m.vk.ru/", true);
    static const struct {
        uint32_t button;
        PspUiAction action;
    } answers[] = {
        {PSP_UI_BUTTON_CONFIRM, PSP_UI_ACTION_HEAVY_RUN_SESSION},
        {PSP_UI_BUTTON_TOOLBAR, PSP_UI_ACTION_HEAVY_RUN_ALWAYS},
        {PSP_UI_BUTTON_CANCEL, PSP_UI_ACTION_HEAVY_CANCEL},
        {PSP_UI_BUTTON_MENU, PSP_UI_ACTION_HEAVY_CANCEL}
    };
    for (size_t at = 0; at < sizeof(answers) / sizeof(answers[0]); at++) {
        psp_ui_show_heavy_offer(&ui, "vk.ru", 5327443u, 41712u);
        CHECK(ui.screen == PSP_UI_SCREEN_HEAVY_OFFER
              && strcmp(ui.heavy_offer_site, "vk.ru") == 0
              && ui.heavy_offer_script_bytes == 5327443u
              && ui.heavy_offer_seconds == 42u);
        psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
        for (unsigned tick = 0; tick < PSP_UI_STORAGE_OFFER_ARMING_FRAMES;
             tick++) {
            CHECK(site_storage_press(&ui, answers[at].button).action
                      == PSP_UI_ACTION_NONE
                  && ui.screen == PSP_UI_SCREEN_HEAVY_OFFER);
        }
        CHECK(site_storage_press(&ui, PSP_UI_BUTTON_DOWN).action
                  == PSP_UI_ACTION_NONE
              && ui.screen == PSP_UI_SCREEN_HEAVY_OFFER);
        PspUiIntent intent = site_storage_press(&ui, answers[at].button);
        CHECK(intent.action == answers[at].action
              && ui.screen != PSP_UI_SCREEN_HEAVY_OFFER);
        ui.screen = PSP_UI_SCREEN_PAGE;
    }

    /* The frame offer: X starts the frame's scripts, O (or Select) does
       not, and Triangle has no Always to answer. */
    static const struct {
        uint32_t button;
        PspUiAction action;
    } frame_answers[] = {
        {PSP_UI_BUTTON_CONFIRM, PSP_UI_ACTION_HEAVY_FRAME_START},
        {PSP_UI_BUTTON_CANCEL, PSP_UI_ACTION_HEAVY_FRAME_NOT_NOW},
        {PSP_UI_BUTTON_MENU, PSP_UI_ACTION_HEAVY_FRAME_NOT_NOW}
    };
    for (size_t at = 0; at < sizeof(frame_answers) / sizeof(frame_answers[0]);
         at++) {
        psp_ui_show_heavy_frame_offer(&ui, "frames.example", 270018u);
        CHECK(ui.screen == PSP_UI_SCREEN_HEAVY_OFFER && ui.heavy_offer_frame
              && ui.heavy_offer_script_bytes == 270018u
              && ui.heavy_offer_seconds == 0u);
        psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
        for (unsigned tick = 0; tick < PSP_UI_STORAGE_OFFER_ARMING_FRAMES;
             tick++)
            (void) site_storage_press(&ui, PSP_UI_BUTTON_DOWN);
        CHECK(site_storage_press(&ui, PSP_UI_BUTTON_TOOLBAR).action
                  == PSP_UI_ACTION_NONE
              && ui.screen == PSP_UI_SCREEN_HEAVY_OFFER);
        PspUiIntent intent = site_storage_press(&ui, frame_answers[at].button);
        CHECK(intent.action == frame_answers[at].action
              && ui.screen != PSP_UI_SCREEN_HEAVY_OFFER);
        CHECK(strcmp(psp_ui_action_name(frame_answers[at].action),
                     at == 0 ? "heavy-frame-start" : "heavy-frame-not-now")
              == 0);
        ui.screen = PSP_UI_SCREEN_PAGE;
    }
    /* The page's offer after it is the page's again. */
    psp_ui_show_heavy_offer(&ui, "vk.ru", 5327443u, 41712u);
    CHECK(!ui.heavy_offer_frame);
    ui.screen = PSP_UI_SCREEN_PAGE;

    /* The status's X stops scripts; O only dismisses; an ordinary status
       that replaces it gives X back to the page. */
    psp_ui_show_heavy_scripts_status(&ui, "PAGE SCRIPTS: ABOUT 3.9 MB", 300u);
    CHECK(ui.toast_kind == PSP_UI_TOAST_HEAVY_SCRIPTS && ui.toast_frames != 0);
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM).action
          == PSP_UI_ACTION_HEAVY_STOP_SCRIPTS);
    CHECK(ui.toast_kind == PSP_UI_TOAST_PLAIN && ui.toast_frames == 0);
    psp_ui_show_heavy_scripts_status(&ui, "PAGE SCRIPTS: ABOUT 3.9 MB", 300u);
    CHECK(site_storage_press(&ui, PSP_UI_BUTTON_CANCEL).action
          == PSP_UI_ACTION_NONE);
    CHECK(ui.toast_kind == PSP_UI_TOAST_PLAIN && ui.toast_frames == 0);
    psp_ui_show_heavy_scripts_status(&ui, "PAGE SCRIPTS: ABOUT 3.9 MB", 300u);
    psp_ui_show_status(&ui, "SAVED", 60u);
    CHECK(ui.toast_kind == PSP_UI_TOAST_PLAIN);

    psp_ui_show_heavy_recovery(&ui, "ITS SCRIPTS NEED ABOUT 9.5 MB MORE",
                               PSP_UI_FAILURE_BASIC_VIEW);
    CHECK(ui.screen == PSP_UI_SCREEN_FAILURE_RECOVERY
          && ui.failure_recovery_heavy);
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    /* No Retry on a page too heavy: the first row is Basic view. */
    CHECK(site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM).action
          == PSP_UI_ACTION_RECOVERY_BASIC);
    psp_ui_show_heavy_recovery(&ui, "ITS SCRIPTS NEED ABOUT 9.5 MB MORE",
                               PSP_UI_FAILURE_BASIC_VIEW);
    psp_ui_show_failure_recovery_actions(&ui, "The page could not be opened",
                                         0u);
    CHECK(!ui.failure_recovery_heavy);
    CHECK(psp_ui_state_bytes() <= 1024u);
    return true;
}

static bool test_site_storage_screens(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t frame[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_page(&ui, "Game", "https://game.test/", true);

    /* The offer: X keeps the site on the stick for this session, Triangle
       always, O declines; each closes the prompt back to the page. */
    static const struct {
        uint32_t button;
        PspUiAction action;
    } answers[] = {
        {PSP_UI_BUTTON_CONFIRM, PSP_UI_ACTION_STORAGE_OFFER_SESSION},
        {PSP_UI_BUTTON_TOOLBAR, PSP_UI_ACTION_STORAGE_OFFER_ALWAYS},
        {PSP_UI_BUTTON_CANCEL, PSP_UI_ACTION_STORAGE_OFFER_DECLINE},
        /* Leaving through the menu is a no, never an unanswered offer. */
        {PSP_UI_BUTTON_MENU, PSP_UI_ACTION_STORAGE_OFFER_DECLINE}
    };
    for (size_t at = 0; at < sizeof(answers) / sizeof(answers[0]); at++) {
        psp_ui_show_storage_offer(&ui, "https://game.test", 33u * 1024u,
                                  75u * 1024u, 4u * 1024u * 1024u, true,
                                  UINT64_C(1288490188));
        CHECK(ui.screen == PSP_UI_SCREEN_STORAGE_OFFER
              && strcmp(ui.storage_offer_origin, "https://game.test") == 0
              && ui.storage_offer_needed == 75u * 1024u);
        psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
        /* It can open mid-game: presses in the arming window, the Menu
           button included, are ignored. */
        for (unsigned tick = 0; tick < PSP_UI_STORAGE_OFFER_ARMING_FRAMES;
             tick++) {
            CHECK(site_storage_press(&ui, answers[at].button).action
                      == PSP_UI_ACTION_NONE
                  && ui.screen == PSP_UI_SCREEN_STORAGE_OFFER);
        }
        /* Directions do not answer. */
        CHECK(site_storage_press(&ui, PSP_UI_BUTTON_DOWN).action
                  == PSP_UI_ACTION_NONE
              && ui.screen == PSP_UI_SCREEN_STORAGE_OFFER);
        PspUiIntent intent = site_storage_press(&ui, answers[at].button);
        CHECK(intent.action == answers[at].action
              && ui.screen != PSP_UI_SCREEN_STORAGE_OFFER);
        ui.screen = PSP_UI_SCREEN_PAGE;
    }

    /* The list: sites first. Left/Right change a site's choice in place;
       X opens its panel, where Delete takes a second X. */
    PspUiSiteStorageView view = {.count = 2};
    snprintf(view.stick_free, sizeof(view.stick_free), "1.2 GB free");
    snprintf(view.rows[0].origin, sizeof(view.rows[0].origin), "game.test");
    snprintf(view.rows[0].detail, sizeof(view.rows[0].detail),
             "1.4 MB  Always");
    view.rows[0].state = BROWSER_SITE_STORAGE_STICK;
    snprintf(view.rows[1].origin, sizeof(view.rows[1].origin), "news.test");
    snprintf(view.rows[1].detail, sizeof(view.rows[1].detail), "32 KB  RAM");
    view.rows[1].state = 3;   /* this session */
    ui.screen = PSP_UI_SCREEN_DATA_OPTIONS;
    ui.site_storage = NULL;
    psp_ui_set_site_storage(&ui, &view);
    ui.data_options_selection = 1;
    ui.data_clear_confirmation = 0;
    ui.site_storage_offers = true;
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    PspUiIntent intent = site_storage_press(&ui, PSP_UI_BUTTON_RIGHT);
    CHECK(intent.setting.id == PSP_UI_SETTING_SITE_STORAGE_LISTED
          && intent.list_index == 1
          && intent.setting.value.unsigned_value
                 == BROWSER_SITE_STORAGE_STICK);
    intent = site_storage_press(&ui, PSP_UI_BUTTON_LEFT);
    CHECK(intent.setting.value.unsigned_value == BROWSER_SITE_STORAGE_ASK);
    /* After the sites comes the offer switch. */
    site_storage_press(&ui, PSP_UI_BUTTON_DOWN);
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.setting.id == PSP_UI_SETTING_SITE_STORAGE_OFFERS
          && !ui.site_storage_offers);
    site_storage_press(&ui, PSP_UI_BUTTON_UP);
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(ui.screen == PSP_UI_SCREEN_STORAGE_SITE
          && intent.action == PSP_UI_ACTION_NONE
          && ui.data_options_selection == 1);
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.setting.id == PSP_UI_SETTING_SITE_STORAGE_LISTED
          && intent.list_index == 1
          && intent.setting.value.unsigned_value
                 == BROWSER_SITE_STORAGE_STICK);
    site_storage_press(&ui, PSP_UI_BUTTON_DOWN);
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.action == PSP_UI_ACTION_NONE
          && ui.data_clear_confirmation == 2);
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    site_storage_press(&ui, PSP_UI_BUTTON_CANCEL);
    CHECK(ui.screen == PSP_UI_SCREEN_STORAGE_SITE
          && ui.data_clear_confirmation == 1);
    site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.action == PSP_UI_ACTION_SITE_STORAGE_DELETE
          && intent.list_index == 1
          && ui.screen == PSP_UI_SCREEN_DATA_OPTIONS);
    /* Wrapping stays inside the rows that exist: 2 sites + 10 fixed. */
    ui.data_options_selection = 11;
    site_storage_press(&ui, PSP_UI_BUTTON_DOWN);
    CHECK(ui.data_options_selection == 0);
    site_storage_press(&ui, PSP_UI_BUTTON_CANCEL);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTION_ITEMS && ui.site_storage == NULL);

    /* The per-site row cycles Ask -> Memory Stick -> RAM only -> Ask, and a
       this-session grant steps to Memory Stick. */
    static const unsigned expected[] = {
        BROWSER_SITE_STORAGE_STICK, BROWSER_SITE_STORAGE_MEMORY_ONLY,
        BROWSER_SITE_STORAGE_ASK
    };
    ui.screen = PSP_UI_SCREEN_SITE_CONTROLS;
    ui.menu_selection = 8;
    ui.site_storage_state = BROWSER_SITE_STORAGE_ASK;
    for (size_t at = 0; at < 3; at++) {
        intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
        CHECK(intent.setting.id == PSP_UI_SETTING_SITE_STORAGE_SITE
              && intent.setting.value.unsigned_value == expected[at]);
    }
    ui.site_storage_state = 3;
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.setting.value.unsigned_value == BROWSER_SITE_STORAGE_STICK);
    return true;
}

/* The microphone: its Permissions & controls row cycles Ask, Allow, Block;
   Page tools offers Stop microphone only while capture is live; the prompt
   and the indicator draw. */
static MediaCaptureVerdict capture_start(void *context,
                                         MediaCaptureFormat *format)
{
    (void) context;
    (void) format;
    return MEDIA_CAPTURE_GRANTED;
}

static bool frame_differs(const uint16_t *a, const uint16_t *b, size_t count)
{
    return memcmp(a, b, count * sizeof(*a)) != 0;
}

static bool test_share_menu(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_page(&ui, "Page", "https://reader.example/", true);
    const PspUiAction actions[] = {
        PSP_UI_ACTION_SHARE_PAGE, PSP_UI_ACTION_SHARE_LINK,
        PSP_UI_ACTION_OPEN_LINK_TAB, PSP_UI_ACTION_BOOKMARK_LINK,
        PSP_UI_ACTION_COPY_LINK, PSP_UI_ACTION_SELECT_TEXT, PSP_UI_ACTION_PASTE_LINK
    };
    for (unsigned row = 0; row < sizeof(actions) / sizeof(actions[0]); row++) {
        ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
        ui.basic_default_page = row % 2u;
        ui.menu_selection = 9u + ui.basic_default_page;
        CHECK(site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM).action == PSP_UI_ACTION_NONE);
        CHECK(ui.screen == PSP_UI_SCREEN_SHARE && ui.menu_selection == 0);
        for (unsigned at = 0; at < row; at++)
            (void) site_storage_press(&ui, PSP_UI_BUTTON_DOWN);
        CHECK(site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM).action == actions[row]);
        CHECK(ui.screen == (row < 2 ? PSP_UI_SCREEN_SHARE : PSP_UI_SCREEN_PAGE));
    }
    ui.screen = PSP_UI_SCREEN_SHARE_QR;
    ui.basic_default_page = true;
    ui.menu_selection = 1;
    CHECK(site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM).action == PSP_UI_ACTION_NONE);
    CHECK(site_storage_press(&ui, PSP_UI_BUTTON_CANCEL).action == PSP_UI_ACTION_CLOSE_SHARE_QR);
    CHECK(ui.screen == PSP_UI_SCREEN_SHARE && ui.menu_selection == 1);
    CHECK(site_storage_press(&ui, PSP_UI_BUTTON_CANCEL).action == PSP_UI_ACTION_NONE);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE_TOOLS && ui.menu_selection == 10);
    PspUiShareQr direct = {.from_page = true};
    ui.screen = PSP_UI_SCREEN_SHARE_QR;
    ui.share_qr = &direct;
    CHECK(site_storage_press(&ui, PSP_UI_BUTTON_CANCEL).action == PSP_UI_ACTION_CLOSE_SHARE_QR);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE && !ui.share_qr);
    ui.screen = PSP_UI_SCREEN_SHARE_QR;
    CHECK(site_storage_press(&ui, PSP_UI_BUTTON_MENU).action == PSP_UI_ACTION_CLOSE_SHARE_QR);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE);
    return true;
}

static bool test_microphone_screens(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t frame[WIDTH * HEIGHT], plain[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_page(&ui, "Tuner", "https://tuner.example/", true);
    ui.screen = PSP_UI_SCREEN_SITE_CONTROLS;
    ui.menu_selection = 7;
    ui.microphone_site_answer = 0;
    static const unsigned expected[] = {1u, 2u, 0u};
    for (size_t at = 0; at < 3; at++) {
        PspUiIntent intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
        CHECK(intent.setting.id == PSP_UI_SETTING_MICROPHONE_SITE
              && intent.setting.value.unsigned_value == expected[at]
              && ui.microphone_site_answer == expected[at]);
    }

    /* Page tools: no stop row while nothing is live. */
    ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
    ui.youtube_signin_continue = false;
    ui.microphone_live = false;
    ui.menu_selection = UI_PAGE_TOOLS_ITEM_COUNT - 1u;
    (void) site_storage_press(&ui, PSP_UI_BUTTON_DOWN);
    CHECK(ui.menu_selection == 0u);
    ui.microphone_live = true;
    ui.menu_selection = UI_PAGE_TOOLS_ITEM_COUNT - 1u;
    (void) site_storage_press(&ui, PSP_UI_BUTTON_DOWN);
    CHECK(ui.menu_selection == UI_PAGE_TOOLS_ITEM_COUNT);
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    PspUiIntent intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.action == PSP_UI_ACTION_STOP_MICROPHONE);
    CHECK(strcmp(psp_ui_action_name(PSP_UI_ACTION_STOP_MICROPHONE),
                 "stop-microphone") == 0);
    /* With Continue to YouTube too, the stop row comes after it. */
    ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
    ui.youtube_signin_continue = true;
    ui.menu_selection = UI_PAGE_TOOLS_ITEM_COUNT;
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.action == PSP_UI_ACTION_YOUTUBE_SIGNIN_CONTINUE);
    ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
    ui.menu_selection = UI_PAGE_TOOLS_ITEM_COUNT + 1u;
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.action == PSP_UI_ACTION_STOP_MICROPHONE);
    /* A page opened in Basic view by default offers Try full page right
       after Basic view; the rows below it move down one. */
    ui.basic_default_page = 1u;
    CHECK(psp_ui_page_tools_count(&ui) == UI_PAGE_TOOLS_ITEM_COUNT + 3u);
    static const PspUiAction full_page_rows[] = {
        PSP_UI_ACTION_TOGGLE_BASIC, PSP_UI_ACTION_TRY_FULL_PAGE,
        PSP_UI_ACTION_TOGGLE_BOOKMARK
    };
    for (size_t at = 0; at < 3u; at++) {
        ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
        ui.menu_selection = (uint8_t) (2u + at);
        intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
        CHECK(intent.action == full_page_rows[at]);
    }
    ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
    ui.menu_selection = UI_PAGE_TOOLS_ITEM_COUNT + 1u;
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.action == PSP_UI_ACTION_YOUTUBE_SIGNIN_CONTINUE);
    ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
    ui.menu_selection = UI_PAGE_TOOLS_ITEM_COUNT + 2u;
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    intent = site_storage_press(&ui, PSP_UI_BUTTON_CONFIRM);
    CHECK(intent.action == PSP_UI_ACTION_STOP_MICROPHONE);
    ui.basic_default_page = 0u;

    /* The prompt draws over the page, and clearing it returns there. */
    psp_ui_init(&ui);
    psp_ui_set_page(&ui, "Tuner", "https://tuner.example/", true);
    ui.toast_frames = 0;
    psp_ui_composite(&ui, plain, WIDTH, HEIGHT, WIDTH);
    PspUiMicrophonePromptView view = {
        .host = "tuner.example", .can_remember = true, .selection = 0
    };
    psp_ui_show_microphone_prompt(&ui, &view);
    CHECK(ui.screen == PSP_UI_SCREEN_MICROPHONE_PROMPT
          && ui.overlay_animation_frames == 0);
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(frame_differs(frame, plain, WIDTH * HEIGHT));
    view.selection = 2;
    view.can_remember = false;
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    psp_ui_clear_microphone_prompt(&ui);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE && ui.microphone_prompt == NULL);

    /* The indicator: drawn whenever capture is live, whatever the page.
       Composite draws over the buffer's page pixels, so both frames start
       from the same blank page. */
    memset(plain, 0, sizeof(plain));
    psp_ui_composite(&ui, plain, WIDTH, HEIGHT, WIDTH);
    TilefinchPlatformServices services = {
        .media_capture_start = capture_start
    };
    tilefinch_platform_set_services(&services);
    uint32_t generation = 0;
    CHECK(media_capture_session_open(&generation, NULL)
          == MEDIA_CAPTURE_GRANTED);
    CHECK(tilefinch_media_capture_indicator());
    memset(frame, 0, sizeof(frame));
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(frame_differs(frame, plain, WIDTH * HEIGHT));
    /* Only the top-right corner changed. */
    for (int y = 0; y < HEIGHT; y++)
        for (int x = 0; x < WIDTH; x++)
            if (frame[y * WIDTH + x] != plain[y * WIDTH + x])
                CHECK(x >= WIDTH - 40 && y < 70);
    tilefinch_media_capture_stop(MEDIA_CAPTURE_END_USER);
    CHECK(!tilefinch_media_capture_indicator());
    memset(frame, 0, sizeof(frame));
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(!frame_differs(frame, plain, WIDTH * HEIGHT));
    tilefinch_platform_set_services(NULL);
    return true;
}

static bool test_youtube_signin_continue_menu(void)
{
    PspUiState ui; psp_ui_init(&ui);
    ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
    ui.youtube_signin_continue = true;
    ui.menu_selection = UI_PAGE_TOOLS_ITEM_COUNT - 1u;
    PspUiInput input = {.pressed = PSP_UI_BUTTON_DOWN, .analog_x = 128, .analog_y = 128};
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.menu_selection == UI_PAGE_TOOLS_ITEM_COUNT);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_YOUTUBE_SIGNIN_CONTINUE);
    ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
    ui.youtube_signin_continue = false;
    ui.menu_selection = UI_PAGE_TOOLS_ITEM_COUNT; /* Availability may change. */
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_OPEN_FIND);
    ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
    ui.menu_selection = 8;
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_DOWNLOAD_LINK);
    PspUiFileDownloadPreview preview = {.name = "homebrew.zip", .origin = "https://downloads.example.test"};
    ui.scroll_y = 43;
    psp_ui_show_file_download(&ui, &preview);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_CANCEL_FILE_DOWNLOAD);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE && ui.scroll_y == 43
        && ui.download_preview == NULL);
    psp_ui_show_file_download(&ui, &preview);
    input.pressed = PSP_UI_BUTTON_MENU;
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_CANCEL_FILE_DOWNLOAD);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE && ui.download_preview == NULL);
    psp_ui_show_file_download(&ui, &preview);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_CONFIRM_FILE_DOWNLOAD);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE && ui.download_preview == NULL);
    ZipInstallPreview zip = {.name = "Homebrew", .destination = "ms0:/PSP/GAME/Homebrew", .files = 3};
    psp_ui_show_zip_install(&ui, &zip);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_CANCEL_ZIP_INSTALL);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE && ui.zip_install_preview == NULL && ui.scroll_y == 43);
    psp_ui_show_zip_install(&ui, &zip);
    input.pressed = PSP_UI_BUTTON_MENU;
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_CANCEL_ZIP_INSTALL);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE && ui.zip_install_preview == NULL);
    psp_ui_show_zip_install(&ui, &zip);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_CONFIRM_ZIP_INSTALL);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE && ui.zip_install_preview == NULL);
    return true;
}

static bool test_page_tools_windows_last_row_above_hint(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t frame[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    ui.chrome_theme = BROWSER_CHROME_THEME_FINCH;
    ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
    ui.menu_selection = 6u;
    ui.overlay_animation_frames = 0u;
    PspUiInput input = {
        .pressed = PSP_UI_BUTTON_DOWN,
        .analog_x = 128,
        .analog_y = 128
    };
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(ui.menu_selection == 7u && intent.visual_changed);
    memset(frame, 0xff, sizeof(frame));
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    const PspUiThemePalette *palette =
        psp_ui_theme_palette(BROWSER_CHROME_THEME_FINCH);
    CHECK(palette != NULL);
    /* The selected last row is windowed into physical row seven, and its
       pill stops short of the scroll-arrow gutter. */
    CHECK(frame[(size_t) 217u * WIDTH + 300u] == palette->accent
          && frame[(size_t) 217u * WIDTH + 427u] != palette->accent);
    /* The fixed hint bar remains unobscured by that selection. */
    CHECK(frame[(size_t) 246u * WIDTH + 400u] == palette->hint_bar);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_INSTALL_OFFLINE_APP
          && ui.screen == PSP_UI_SCREEN_PAGE);
    return true;
}

/*
 * The page-view chrome over a light page. This is the pairing the user
 * actually stares at, and the one the cold-era bar was tuned for, so the
 * grounds and the bar's own edge are pinned here rather than left to a
 * render nobody re-runs.
 */
static bool test_page_chrome_holds_its_edge_over_a_light_page(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t frame[WIDTH * HEIGHT];
    for (size_t pixel = 0; pixel < WIDTH * HEIGHT; pixel++)
        frame[pixel] = 0xffffu;

    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_page(
        &ui, "PlayStation Portable",
        "https://en.wikipedia.org/wiki/PlayStation_Portable", true);
    psp_ui_set_scroll(&ui, 200, 2000);
    ui.toast_frames = 0;
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);

    /* Top bar ground, and the hairline that keeps it off the page. */
    CHECK(frame[(size_t) 2 * WIDTH + 400u] == PSP_THEME_CHROME_BAR);
    CHECK(frame[(size_t) 38 * WIDTH + 400u] == PSP_THEME_LINE);
    CHECK(frame[(size_t) 39 * WIDTH + 400u] == 0xffffu);
    /* The URL pill is a warm raised surface, not the old light field. */
    CHECK(frame[(size_t) 18 * WIDTH + 300u] == PSP_THEME_SURFACE);
    /* Bottom legend bar, and its own content edge. */
    CHECK(frame[(size_t) 255 * WIDTH + 400u] == PSP_THEME_HINT_BAR);
    CHECK(frame[(size_t) 251 * WIDTH + 400u] == PSP_THEME_LINE);
    CHECK(frame[(size_t) 250 * WIDTH + 400u] == 0xffffu);

    /* Loading paints the progress band under the bar's edge; the band is a
       ramp, so it is not one flat colour across its run. */
    psp_ui_set_loading(&ui, true, 900);
    ui.loading_phase = 46u;
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    bool varied = false;
    uint16_t first = frame[(size_t) 41 * WIDTH + 20u];
    for (int x = 20; x < 400; x++) {
        if (frame[(size_t) 41 * WIDTH + (size_t) x] != first) varied = true;
    }
    CHECK(varied);
    return true;
}

/* A timed toast lasts its real time at any UI frame rate: the Page controls
   notice is five seconds whether the page presents at 30 or 60 Hz. */
static unsigned timed_toast_frames(unsigned elapsed_ms)
{
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_show_status_ms(&ui, "PAGE CONTROLS ON\nSTART+SELECT EXITS", 5000u);
    PspUiInput idle = { .analog_x = 128, .analog_y = 128,
                        .elapsed_ms = elapsed_ms };
    unsigned frames = 0;
    while (ui.toast_frames != 0 && frames < 2000u) {
        (void) psp_ui_update(&ui, &idle);
        frames++;
    }
    return frames;
}

static bool test_timed_toast_follows_real_time(void)
{
    unsigned at_30hz = timed_toast_frames(33u);
    unsigned at_60hz = timed_toast_frames(16u);
    CHECK(at_30hz >= 156u && at_30hz <= 158u);
    CHECK(at_60hz >= 312u && at_60hz <= 314u);

    PspUiState ui;
    psp_ui_init(&ui);
    PspUiInput idle = { .analog_x = 128, .analog_y = 128, .elapsed_ms = 33u };
    psp_ui_show_status_ms(&ui, "PAGE CONTROLS ON", 5000u);
    (void) psp_ui_update(&ui, &idle);
    CHECK(ui.toast_frames != 0);
    /* A newer frame-timed status replaces it on its own clock. */
    psp_ui_show_status(&ui, "PAGE CONTROLS OFF", 120u);
    CHECK(ui.toast_frames == 120u);
    (void) psp_ui_update(&ui, &idle);
    CHECK(ui.toast_frames == 119u);
    /* A timed toast dismissed elsewhere stays dismissed. */
    psp_ui_show_status_ms(&ui, "PAGE CONTROLS ON", 5000u);
    ui.toast_frames = 0;
    (void) psp_ui_update(&ui, &idle);
    CHECK(ui.toast_frames == 0);
    return true;
}

/*
 * A page enters fullscreen from its activation handler, after the frame's
 * input sample; the frontend adopts page_fullscreen at the next sample. The
 * frame presented in between used to carry the address and hint bars over
 * the page's first full-screen pixels (Treadline's Deploy).
 */
static bool test_page_fullscreen_first_frame_has_no_chrome(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t frame[WIDTH * HEIGHT];
    const uint16_t page = 0x1234u;
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_page(&ui, "Game", "https://game.test/index.html", true);
    ui.toast_frames = 0;
    CHECK(ui.chrome_visible && !ui.page_fullscreen);
    /* No request: chrome stays as it is. */
    CHECK(!psp_ui_retract_chrome_for_page_fullscreen(&ui, false));
    CHECK(ui.chrome_visible);

    /* The request lands before present: the frame composes without chrome
       and the base copy owns every row. */
    CHECK(psp_ui_retract_chrome_for_page_fullscreen(&ui, true));
    CHECK(!ui.chrome_visible && !ui.page_fullscreen);
    unsigned top_rows = 1u, bottom_rows = 1u;
    psp_ui_opaque_chrome_rows(&ui, &top_rows, &bottom_rows);
    CHECK(top_rows == 0u && bottom_rows == 0u);
    for (size_t pixel = 0; pixel < WIDTH * HEIGHT; pixel++)
        frame[pixel] = page;
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(frame[(size_t) 2 * WIDTH + 400u] == page);
    CHECK(frame[(size_t) 18 * WIDTH + 300u] == page);
    CHECK(frame[(size_t) 255 * WIDTH + 400u] == page);
    CHECK(!psp_ui_retract_chrome_for_page_fullscreen(&ui, true));

    /* After adoption the retraction is inert: chrome the user brings back
       (Start opens the address bar) is not taken away again. */
    ui.page_fullscreen = true;
    PspUiInput start = { .pressed = PSP_UI_BUTTON_ADDRESS,
                         .analog_x = 128, .analog_y = 128 };
    (void) psp_ui_update(&ui, &start);
    CHECK(ui.chrome_visible);
    CHECK(!psp_ui_retract_chrome_for_page_fullscreen(&ui, true));
    CHECK(ui.chrome_visible);

    /* A native overlay keeps its chrome even while a request is pending. */
    PspUiState menu;
    psp_ui_init(&menu);
    PspUiInput open_menu = { .pressed = PSP_UI_BUTTON_MENU,
                             .analog_x = 128, .analog_y = 128 };
    (void) psp_ui_update(&menu, &open_menu);
    CHECK(menu.screen != PSP_UI_SCREEN_PAGE && menu.chrome_visible);
    CHECK(!psp_ui_retract_chrome_for_page_fullscreen(&menu, true));
    CHECK(menu.chrome_visible);

    /* Leaving fullscreen restores chrome through the ordinary path; the
       helper never shows it, and autohide remains in charge afterwards. */
    PspUiState idle_page;
    psp_ui_init(&idle_page);
    PspUiInput idle = { .analog_x = 128, .analog_y = 128 };
    for (unsigned at = 0; at < 241; at++)
        (void) psp_ui_update(&idle_page, &idle);
    CHECK(!idle_page.chrome_visible);
    CHECK(!psp_ui_retract_chrome_for_page_fullscreen(&idle_page, false));
    CHECK(!psp_ui_retract_chrome_for_page_fullscreen(&idle_page, true));
    CHECK(!idle_page.chrome_visible);
    CHECK(!psp_ui_retract_chrome_for_page_fullscreen(NULL, true));
    return true;
}

/*
 * The boot entrance. What matters here is that it is a pure function of the
 * frame index (so the frontend can present whatever it reached), that its
 * last frame IS the settled HOME rather than something that resembles it,
 * and that the slow branch is exactly one held mark and one line.
 */
static bool test_boot_entrance_becomes_home(void)
{
    enum { WIDTH = 480, HEIGHT = 272, GUARD = 32 };
    static uint16_t guarded[GUARD + WIDTH * HEIGHT + GUARD];
    static uint16_t settled[WIDTH * HEIGHT];
    static uint16_t entrance[WIDTH * HEIGHT];
    static uint16_t held[WIDTH * HEIGHT];
    for (size_t at = 0; at < sizeof(guarded) / sizeof(guarded[0]); at++)
        guarded[at] = 0x5aa5u;
    uint16_t *frame = guarded + GUARD;

    PspUiHomeView home_view = {
        .tile_count = 2,
        .continue_count = 1,
        .engine_ready = true,
        .tiles = {
            {"WIKIPEDIA", "Articles and search"},
            {"YOUTUBE", "Browse and play video"}
        },
        .continues = {{"PlayStation Portable", "en.wikipedia.org"}}
    };
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_home(&ui, &home_view);
    psp_ui_show_home(&ui);
    psp_ui_set_device_status(14, 8, 62, false, false, -1);

    /* The last entrance frame and the ordinary HOME composite are the same
       pixels: the entrance hands over rather than dissolving into. */
    psp_ui_composite(&ui, settled, WIDTH, HEIGHT, WIDTH);
    PspUiBootEntranceView view = {
        .frame = PSP_UI_BOOT_ENTRANCE_FRAMES,
        .branch_status = NULL
    };
    psp_ui_boot_entrance_composite(
        &view, &ui, entrance, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(settled, entrance, sizeof(settled)) == 0);

    /* Frame one is the mark and the safe-start line on the ground, and
       nothing else: no tile has arrived and no bar has been drawn. */
    view.frame = 0u;
    psp_ui_boot_entrance_composite(
        &view, &ui, frame, WIDTH, HEIGHT, WIDTH);
    for (size_t at = 0; at < GUARD; at++) {
        CHECK(guarded[at] == 0x5aa5u);
        CHECK(guarded[GUARD + WIDTH * HEIGHT + at] == 0x5aa5u);
    }
    /* The status line's own row is bare ground, not a bar. */
    CHECK(frame[(size_t) 8 * WIDTH + 240u] == PSP_THEME_GROUND);
    CHECK(frame[(size_t) 60 * WIDTH + 240u] == PSP_THEME_GROUND);
    /* The mark is there, in the accent. */
    CHECK(frame[(size_t) 124 * WIDTH + 240u] != PSP_THEME_GROUND);
    memcpy(entrance, frame, sizeof(entrance));

    /* Every frame is a pure function of its index: re-presenting frame one
       reproduces frame one exactly, whatever came in between. */
    view.frame = 14u;
    psp_ui_boot_entrance_composite(
        &view, &ui, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(entrance, frame, sizeof(entrance)) != 0);
    view.frame = 0u;
    psp_ui_boot_entrance_composite(
        &view, &ui, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(entrance, frame, sizeof(entrance)) == 0);

    /* Before the glide the static entrance is still the mark alone. */
    view.frame = 8u;
    psp_ui_boot_entrance_composite(
        &view, &ui, held, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(entrance, held, sizeof(held)) == 0);

    /* The slow branch holds the mark wherever the choreography had got to,
       and adds one line. Nothing else moves. */
    view.frame = 16u;
    view.branch_status = "READING SETTINGS";
    psp_ui_boot_entrance_composite(
        &view, &ui, held, WIDTH, HEIGHT, WIDTH);
    view.frame = 3u;
    psp_ui_boot_entrance_composite(
        &view, &ui, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(frame, held, sizeof(held)) == 0);
    /* Held is frame one plus exactly the status line's rows. */
    size_t differing_rows = 0;
    for (int y = 0; y < HEIGHT; y++) {
        if (memcmp(&entrance[(size_t) y * WIDTH],
                   &held[(size_t) y * WIDTH],
                   WIDTH * sizeof(uint16_t)) != 0) differing_rows++;
    }
    CHECK(differing_rows > 0 && differing_rows <= 10);
    return true;
}

/*
 * Cursor movement must be fully visible in the sampled frame. Only departure
 * uses the focus-settle fade; fading the first movement made device input
 * feel one frame behind even though the event was already acknowledged.
 */
static bool test_cursor_fades_in_and_out(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    ui.analog_cursor_enabled = true;
    CHECK(ui.cursor_fade == 0u && !ui.cursor_visible);

    PspUiInput input = {.analog_x = 255, .analog_y = 128, .elapsed_ms = 16};
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.cursor_visible
          && ui.cursor_fade == PSP_THEME_MOTION_FOCUS_FRAMES);

    /* The d-pad takes the cursor away at once as far as input is concerned;
       only the pixels are allowed to take their time. */
    PspUiInput dpad = {
        .analog_x = 128, .analog_y = 128, .elapsed_ms = 16,
        .pressed = PSP_UI_BUTTON_DOWN
    };
    (void) psp_ui_update(&ui, &dpad);
    CHECK(!ui.cursor_visible);
    CHECK(ui.cursor_fade != 0u);
    PspUiInput idle = {.analog_x = 128, .analog_y = 128, .elapsed_ms = 16};
    for (int at = 0; at < PSP_THEME_MOTION_FOCUS_FRAMES; at++)
        (void) psp_ui_update(&ui, &idle);
    CHECK(ui.cursor_fade == 0u);

    /* And the fade is visible: a half-faded cursor is not the same pixels
       as a settled one. */
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t faint[WIDTH * HEIGHT];
    static uint16_t full[WIDTH * HEIGHT];
    psp_ui_set_page(&ui, "Wikipedia", "https://en.wikipedia.org/", true);
    ui.toast_frames = 0;
    ui.cursor_visible = true;
    ui.cursor_fade = 1u;
    psp_ui_composite(&ui, faint, WIDTH, HEIGHT, WIDTH);
    ui.cursor_fade = PSP_THEME_MOTION_FOCUS_FRAMES;
    psp_ui_composite(&ui, full, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(faint, full, sizeof(full)) != 0);
    /* The default cursor is a true cross: both perpendicular centre arms
       are accent pixels in one freshly composed frame. */
    int cursor_x = ui.cursor_x_milli / 1000;
    int cursor_y = ui.cursor_y_milli / 1000;
    uint16_t vertical_arm = full[
        (size_t) (cursor_y - 5) * WIDTH + (size_t) cursor_x];
    uint16_t horizontal_arm = full[
        (size_t) cursor_y * WIDTH + (size_t) (cursor_x - 5)];
    uint16_t intersection = full[
        (size_t) cursor_y * WIDTH + (size_t) cursor_x];
    CHECK(vertical_arm != 0 && vertical_arm == horizontal_arm
          && intersection == vertical_arm);
    return true;
}

static bool test_composite_keeps_guards(void)
{
    enum { WIDTH = 480, HEIGHT = 272, GUARD = 32 };
    static uint16_t guarded[GUARD + WIDTH * HEIGHT + GUARD];
    for (size_t at = 0; at < sizeof(guarded) / sizeof(guarded[0]); at++) {
        guarded[at] = 0x5aa5u;
    }
    uint16_t *frame = guarded + GUARD;
    for (size_t at = 0; at < WIDTH * HEIGHT; at++) frame[at] = 0xffffu;

    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_page(&ui, "Wikipedia", "https://en.wikipedia.org/", true);
    psp_ui_set_scroll(&ui, 200, 2000);
    psp_ui_set_focus(&ui, true, -10, 265, 90, 24);
    ui.screen = PSP_UI_SCREEN_MENU;
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    ui.screen = PSP_UI_SCREEN_OPTIONS;
    ui.browser_ui_scale = 2;
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    ui.screen = PSP_UI_SCREEN_DATA_OPTIONS;
    ui.live_cache_kib = 4096;
    ui.persistent_cache_mb = 4;
    ui.persist_local_storage = true;
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    PspUiTabsView tabs = {
        .count = 5,
        .active_index = 1
    };
    snprintf(tabs.titles[0], sizeof(tabs.titles[0]), "Wikipedia");
    snprintf(tabs.titles[1], sizeof(tabs.titles[1]), "YouTube");
    snprintf(tabs.titles[2], sizeof(tabs.titles[2]), "Hacker News");
    snprintf(tabs.titles[3], sizeof(tabs.titles[3]), "Reddit");
    snprintf(tabs.titles[4], sizeof(tabs.titles[4]), "NYTimes");
    psp_ui_set_tabs(&ui, &tabs);
    ui.screen = PSP_UI_SCREEN_TABS;
    ui.tab_selection = 4;
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    TilefinchSettingsSuggestion suggestion = {
        .url = "https://en.wikipedia.org/",
        .title = "Wikipedia",
        .bookmark = true
    };
    PspUiTextEntryView text_entry = {
        .description = "SEARCH OR ADDRESS",
        .text = "wiki",
        .suggestions = &suggestion,
        .cursor = 4,
        .suggestion_count = 1,
        .suggestion_selection = 0,
        .cell = 8,
        .shifted = true
    };
    psp_ui_set_text_entry(&ui, &text_entry);
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    psp_ui_clear_text_entry(&ui);
    PspUiFindView find_view = {
        .query = "portable",
        .match_count = 256,
        .selected = 14,
        .truncated = true
    };
    psp_ui_set_find(&ui, &find_view);
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    psp_ui_clear_find(&ui);
    uint8_t qr_modules[(TILEFINCH_DIAGNOSTIC_QR_MODULES
                        * TILEFINCH_DIAGNOSTIC_QR_MODULES + 7u) / 8u] = {0};
    qr_modules[0] = 1u;
    size_t last_qr_bit = TILEFINCH_DIAGNOSTIC_QR_MODULES
        * TILEFINCH_DIAGNOSTIC_QR_MODULES - 1u;
    qr_modules[last_qr_bit >> 3] |= (uint8_t) (1u << (last_qr_bit & 7u));
    TilefinchDiagnosticQrView diagnostic = {
        .modules = qr_modules,
        .module_count = TILEFINCH_DIAGNOSTIC_QR_MODULES,
        .part_index = 1u,
        .part_count = 4u,
        .page_index = 0u,
        .page_count = 3u,
        .app_version = "0.1.4",
        .device = "PSP-3000",
        .firmware = "6.61",
        .error_summary = "navigation / 0x80110601"
    };
    psp_ui_set_diagnostic_qr(&ui, &diagnostic);
    ui.screen = PSP_UI_SCREEN_DIAGNOSTIC_QR;
    PspUiInput qr_part = {
        .pressed = PSP_UI_BUTTON_DOWN, .analog_x = 128, .analog_y = 128
    };
    PspUiIntent qr_intent = psp_ui_update(&ui, &qr_part);
    CHECK(qr_intent.action == PSP_UI_ACTION_DIAGNOSTIC_QR_PART_NEXT);
    qr_part.pressed = PSP_UI_BUTTON_UP;
    qr_intent = psp_ui_update(&ui, &qr_part);
    CHECK(qr_intent.action == PSP_UI_ACTION_DIAGNOSTIC_QR_PART_PREVIOUS);
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);
    /* Four white quiet modules, then exact 2-by-2 black modules. */
    CHECK(frame[(size_t) 3 * WIDTH + 3u] == 0xffffu);
    CHECK(frame[(size_t) 11 * WIDTH + 11u] == 0u);
    CHECK(frame[(size_t) 11 * WIDTH + 12u] == 0u);
    CHECK(frame[(size_t) 12 * WIDTH + 11u] == 0u);
    CHECK(frame[(size_t) 12 * WIDTH + 12u] == 0u);
    CHECK(frame[(size_t) 11 * WIDTH + 13u] == 0xffffu);
    CHECK(frame[(size_t) 260 * WIDTH + 260u] == 0u);
    CHECK(frame[(size_t) 268 * WIDTH + 268u] == 0xffffu);
    psp_ui_set_diagnostic_qr(&ui, NULL);
    ui.screen = PSP_UI_SCREEN_PAGE;
    ui.cursor_visible = true;
    ui.cursor_x_milli = 240000;
    ui.cursor_y_milli = 136000;
    psp_ui_composite(&ui, frame, WIDTH, HEIGHT, WIDTH);

    for (size_t at = 0; at < GUARD; at++) {
        CHECK(guarded[at] == 0x5aa5u);
        CHECK(guarded[GUARD + WIDTH * HEIGHT + at] == 0x5aa5u);
    }
    CHECK(frame[0] != 0xffffu);
    CHECK(frame[(HEIGHT - 1) * WIDTH] != 0xffffu);
    return true;
}

static bool test_large_toast_uses_full_psp_width(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t thirty_four[WIDTH * HEIGHT];
    static uint16_t thirty_five[WIDTH * HEIGHT];
    static uint16_t certificate_hint[WIDTH * HEIGHT];
    static uint16_t certificate_hint_without_tail[WIDTH * HEIGHT];
    static uint16_t redirect_hint[WIDTH * HEIGHT];
    static uint16_t redirect_hint_without_tail[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_clear_chrome_font();
    ui.browser_ui_scale = 2;
    psp_ui_show_status(&ui, "1234567890123456789012345678901234", 60);
    ui.toast_entry_frames = 0;
    psp_ui_composite(&ui, thirty_four, WIDTH, HEIGHT, WIDTH);

    psp_ui_show_status(&ui, "1234567890123456789012345678901234X", 60);
    ui.toast_entry_frames = 0;
    psp_ui_composite(&ui, thirty_five, WIDTH, HEIGHT, WIDTH);

    /* The former fixed 34-character cap made these frames identical and
       clipped the final letter of the network-cancellation hint. */
    CHECK(memcmp(thirty_four, thirty_five, sizeof(thirty_four)) != 0);

    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    FontSet fonts;
    CHECK(font_set_load(
        &fonts, &budget, TILEFINCH_TEST_SANS_FONT, NULL, NULL, NULL, NULL,
        NULL, NULL, 1024u * 1024u));
    psp_ui_set_chrome_fonts(font_set_face(&fonts, FONT_SANS), NULL, 1u);
    psp_ui_show_tls_status(
        &ui, "Certificate not yet valid", TILEFINCH_TLS_GUIDANCE_TIME, 60);
    ui.toast_entry_frames = 0;
    psp_ui_composite(&ui, certificate_hint, WIDTH, HEIGHT, WIDTH);
    psp_ui_show_status(
        &ui, "Certificate not yet valid\n"
             "Make sure date/time in XMB Settings is        ", 60);
    ui.toast_entry_frames = 0;
    psp_ui_composite(
        &ui, certificate_hint_without_tail, WIDTH, HEIGHT, WIDTH);
    /* The second line's final word must reach the compositor at the largest
       UI scale. If either the per-line cap or multiline path regresses, both
       otherwise-identical frames become equal. */
    CHECK(memcmp(certificate_hint, certificate_hint_without_tail,
                 sizeof(certificate_hint)) != 0);
    psp_ui_show_status(
        &ui, "Certificate not yet valid\n"
             "Make sure date/time in XMB Settings is correct", 60);
    ui.toast_entry_frames = 0;
    psp_ui_composite(&ui, redirect_hint, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(certificate_hint, redirect_hint, sizeof(certificate_hint)) == 0);
    psp_ui_show_tls_status(
        &ui, "Secure page fetch failed",
        TILEFINCH_TLS_GUIDANCE_REDIRECTED, 60);
    ui.toast_entry_frames = 0;
    psp_ui_composite(&ui, redirect_hint, WIDTH, HEIGHT, WIDTH);
    psp_ui_show_tls_status(
        &ui, "Secure page fetch failed",
        TILEFINCH_TLS_GUIDANCE_UNTRUSTED, 60);
    ui.toast_entry_frames = 0;
    psp_ui_composite(
        &ui, redirect_hint_without_tail, WIDTH, HEIGHT, WIDTH);
    CHECK(ui.toast_kind == PSP_UI_TOAST_TLS
          && ui.toast_payload == TILEFINCH_TLS_GUIDANCE_UNTRUSTED
          && memcmp(redirect_hint, redirect_hint_without_tail,
                    sizeof(redirect_hint)) != 0);
    /* The recovery sheet covers page toasts. Clock guidance must also live
       in that sheet, even after the temporary toast has expired. */
    psp_ui_show_tls_status(
        &ui, "Certificate not yet valid", TILEFINCH_TLS_GUIDANCE_TIME, 60);
    psp_ui_show_failure_recovery_actions(&ui, "Certificate not yet valid", 0u);
    ui.toast_frames = 0;
    ui.overlay_animation_frames = 0;
    CHECK(ui.toast_kind == PSP_UI_TOAST_TLS
          && ui.toast_payload == TILEFINCH_TLS_GUIDANCE_TIME);
    psp_ui_composite(&ui, certificate_hint, WIDTH, HEIGHT, WIDTH);
    ui.toast_kind = PSP_UI_TOAST_PLAIN;
    psp_ui_composite(&ui, certificate_hint_without_tail, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(certificate_hint, certificate_hint_without_tail,
                 sizeof(certificate_hint)) != 0);
    ui.toast_kind = PSP_UI_TOAST_TLS;
    ui.toast_payload = TILEFINCH_TLS_GUIDANCE_TIME;
    psp_ui_show_failure_recovery_actions(&ui, "Connection timed out", 0u);
    CHECK(ui.toast_kind == PSP_UI_TOAST_PLAIN);
    psp_ui_clear_chrome_font();
    font_set_destroy(&fonts);
    CHECK(budget.current == 0 && budget_categories_reconcile(&budget));
    return true;
}

/* A page toast (the loading hint) waits under a menu opened over it; a
   toast raised in the menu shows there; back on the page the page toast
   returns. */
static bool test_page_toast_waits_under_menu(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t menu_plain[WIDTH * HEIGHT];
    static uint16_t menu_page_toast[WIDTH * HEIGHT];
    static uint16_t menu_own_toast[WIDTH * HEIGHT];
    static uint16_t page_plain[WIDTH * HEIGHT];
    static uint16_t page_toast[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    ui.toast_frames = 0;
    ui.screen = PSP_UI_SCREEN_PAGE;
    psp_ui_composite(&ui, page_plain, WIDTH, HEIGHT, WIDTH);
    ui.screen = PSP_UI_SCREEN_MENU;
    psp_ui_composite(&ui, menu_plain, WIDTH, HEIGHT, WIDTH);
    ui.screen = PSP_UI_SCREEN_PAGE;
    psp_ui_show_status(&ui, "LOADING PAGE  O CANCEL", 120);
    ui.toast_entry_frames = 0;
    psp_ui_composite(&ui, page_toast, WIDTH, HEIGHT, WIDTH);
    ui.screen = PSP_UI_SCREEN_MENU;
    psp_ui_composite(&ui, menu_page_toast, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(page_plain, page_toast, sizeof(page_plain)) != 0);
    CHECK(memcmp(menu_plain, menu_page_toast, sizeof(menu_plain)) == 0);
    psp_ui_show_status(&ui, "BOOKMARK SAVED", 120);
    ui.toast_entry_frames = 0;
    psp_ui_composite(&ui, menu_own_toast, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(menu_plain, menu_own_toast, sizeof(menu_plain)) != 0);
    return true;
}

static bool test_options_hide_page_loading_indicator(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t idle[WIDTH * HEIGHT];
    static uint16_t loading[WIDTH * HEIGHT];
    for (size_t at = 0; at < WIDTH * HEIGHT; at++) {
        idle[at] = 0x7befu;
        loading[at] = 0x7befu;
    }
    PspUiState ui;
    psp_ui_init(&ui);
    ui.screen = PSP_UI_SCREEN_OPTIONS;
    ui.overlay_animation_frames = 0;
    psp_ui_composite(&ui, idle, WIDTH, HEIGHT, WIDTH);
    psp_ui_set_loading(&ui, true, 650);
    ui.screen = PSP_UI_SCREEN_OPTIONS;
    ui.overlay_animation_frames = 0;
    psp_ui_composite(&ui, loading, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(idle + 38u * WIDTH, loading + 38u * WIDTH,
                 (HEIGHT - 38u) * WIDTH * sizeof(*idle)) == 0);
    return true;
}

static bool test_opaque_chrome_rows_match_visible_surface(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    unsigned top = 99u, bottom = 99u;
    psp_ui_opaque_chrome_rows(&ui, &top, &bottom);
    CHECK(top == 39u && bottom == 21u);

    ui.browser_ui_scale = 2u;
    psp_ui_opaque_chrome_rows(&ui, &top, &bottom);
    CHECK(top == 39u && bottom == 29u);

    ui.screen = PSP_UI_SCREEN_MENU;
    psp_ui_opaque_chrome_rows(&ui, &top, &bottom);
    CHECK(top == 39u && bottom == 0u);

    ui.screen = PSP_UI_SCREEN_DIAGNOSTIC_QR;
    psp_ui_opaque_chrome_rows(&ui, &top, &bottom);
    CHECK(top == 0u && bottom == 0u);

    ui.screen = PSP_UI_SCREEN_PAGE;
    ui.chrome_visible = false;
    psp_ui_opaque_chrome_rows(&ui, &top, &bottom);
    CHECK(top == 0u && bottom == 0u);
    return true;
}

static bool test_chrome_normalizes_common_unicode_punctuation(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t unicode_frame[WIDTH * HEIGHT];
    static uint16_t ascii_frame[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_clear_chrome_font();
    /*
     * The address bar shows the path when there is one and the title only
     * when there is not, so a URL carrying "/wiki/Animal" made this compare
     * two frames the title never reached. Keep the URL bare.
     */
    psp_ui_set_page(
        &ui, "Animal \xe2\x80\x93 Wikipedia",
        "https://en.wikipedia.org", true);
    psp_ui_composite(
        &ui, unicode_frame, WIDTH, HEIGHT, WIDTH);
    psp_ui_set_page(
        &ui, "Animal - Wikipedia",
        "https://en.wikipedia.org", true);
    psp_ui_composite(
        &ui, ascii_frame, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(unicode_frame, ascii_frame, sizeof(unicode_frame)) == 0);
    psp_ui_set_page(
        &ui, "Animal * Wikipedia", "https://en.wikipedia.org", true);
    psp_ui_composite(&ui, unicode_frame, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(unicode_frame, ascii_frame, sizeof(unicode_frame)) != 0);
    return true;
}

static bool test_chrome_retains_bounded_unicode_glyphs(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t fallback[WIDTH * HEIGHT];
    static uint16_t proportional[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_clear_chrome_font();
    psp_ui_set_page(
        &ui, "Caf\xc3\xa9 \xea\xb2\x8c\xec\x9e\x84 - Wikipedia",
        "https://en.wikipedia.org/wiki/Cafe", true);
    psp_ui_composite(&ui, fallback, WIDTH, HEIGHT, WIDTH);

    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    FontSet fonts;
    CHECK(font_set_load(
        &fonts, &budget, TILEFINCH_TEST_SANS_FONT, NULL, NULL, NULL, NULL,
        NULL, NULL, 1024u * 1024u));
    psp_ui_set_chrome_fonts(font_set_face(&fonts, FONT_SANS), NULL, 1u);
    psp_ui_composite(&ui, proportional, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(fallback, proportional, sizeof(fallback)) != 0);
    psp_ui_clear_chrome_font();
    font_set_destroy(&fonts);
    CHECK(budget.current == 0 && budget_categories_reconcile(&budget));
    return true;
}

/*
 * The chrome's own glyph vocabulary, checked against the faces the device
 * actually ships.
 *
 * psp_ui_chrome_font_glyph() is reached from exactly three places in src/psp_ui_draw.c:
 * psp_ui_ellipsis_advance() asks for '.', and psp_ui_draw_text_with_font() and
 * psp_ui_chrome_text_width_bytes() ask for every codepoint of whatever string the
 * chrome is drawing. Every string literal in src/psp_ui*.c, the src/psp_app
 * sources, src/psp_script_main.c and src/danzeff_input.c is ASCII, except
 * the Square-button symbol drawn directly as an outline, so the
 * fixed part
 * of that vocabulary is the retained cache range U+0020..U+007E; the variable
 * part is page-derived text, for which psp_ui_draw_text_with_font() names a table of
 * Unicode punctuation it maps to ASCII and falls back to a drawn tile
 * otherwise.
 *
 * This is deliberately loaded from fonts/DejaVuSans-Latin.ttf and its bold
 * sibling -- the subset staged beside the EBOOT -- and not from the full
 * upstream DejaVuSans.ttf that TILEFINCH_TEST_SANS_FONT points at. The
 * previous covering test used the full face and so certified U+25BA, a
 * codepoint no device has ever had.
 */
static bool test_chrome_vocabulary_resolves_in_the_shipped_subset(void)
{
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);
    FontSet fonts;
    CHECK(font_set_load(
        &fonts, &budget, TILEFINCH_TEST_PSP_SANS_FONT, NULL, NULL,
        TILEFINCH_TEST_PSP_SANS_BOLD_FONT, NULL, NULL, NULL,
        2u * 1024u * 1024u));
    const FontFace *faces[2] = {
        font_set_face(&fonts, FONT_SANS),
        font_set_face_variant(&fonts, FONT_SANS, false, true)
    };
    CHECK(faces[0] != NULL && faces[1] != NULL && faces[0] != faces[1]);

    /* Both chrome sizes: 11px at scale 1, 15px at scale 2. */
    static const int heights[2] = {11, 15};
    for (unsigned codepoint = 32u; codepoint <= 126u; codepoint++) {
        for (size_t weight = 0; weight < 2u; weight++) {
            CHECK(font_face_has_codepoint(faces[weight], codepoint));
            for (size_t size = 0; size < 2u; size++) {
                FontGlyph glyph = {0};
                CHECK(font_glyph_load(faces[weight], codepoint,
                                      heights[size], false, &glyph));
                CHECK(glyph.advance > 0);
                CHECK(codepoint == ' ' || glyph.width > 0);
                font_glyph_destroy(faces[weight], &glyph);
            }
        }
    }

    /* The punctuation psp_ui_draw_text_with_font() names, minus U+2212 below. The
       subset carries all of it, so the chrome draws the real character and
       never reaches the ASCII substitute. */
    static const unsigned punctuation[] = {
        0x00a0u, 0x00b7u, 0x2010u, 0x2011u, 0x2012u, 0x2013u, 0x2014u,
        0x2018u, 0x2019u, 0x201cu, 0x201du, 0x2022u, 0x2026u
    };
    for (size_t at = 0;
         at < sizeof(punctuation) / sizeof(punctuation[0]); at++) {
        for (size_t weight = 0; weight < 2u; weight++) {
            CHECK(font_face_has_codepoint(faces[weight], punctuation[at]));
        }
    }

    /* U+2212 MINUS SIGN is the one entry in that table the subset does not
       carry, which is why the table maps it to '-'. U+25BA is the pointer
       the media overlay used to typeset before f8140a5 drew it instead.
       Pinning both as absent keeps this test honest about what the subset
       is, so that widening the subset is a deliberate edit here too. */
    for (size_t weight = 0; weight < 2u; weight++) {
        CHECK(!font_face_has_codepoint(faces[weight], 0x2212u));
        CHECK(!font_face_has_codepoint(faces[weight], 0x25bau));
        CHECK(font_face_has_codepoint(faces[weight], '-'));
    }

    /*
     * And why coverage has to be asked rather than inferred: three unrelated
     * absent codepoints load successfully and produce the identical glyph,
     * because all three are .notdef. In the bold subset that shape is a box,
     * so a missing character reached the panel as tofu; in the regular subset
     * it is empty, so it reached the panel as a blank cell with a real
     * advance. A load result can never tell those from a hit.
     */
    for (size_t weight = 0; weight < 2u; weight++) {
        FontGlyph absent[3] = {{0}, {0}, {0}};
        static const unsigned probes[3] = {0x25bau, 0x25c0u, 0x2212u};
        for (size_t at = 0; at < 3u; at++) {
            CHECK(font_glyph_load(faces[weight], probes[at], 11, false,
                                  &absent[at]));
        }
        for (size_t at = 1; at < 3u; at++) {
            CHECK(absent[at].width == absent[0].width
                  && absent[at].height == absent[0].height
                  && absent[at].advance == absent[0].advance);
            size_t bytes = (size_t) absent[0].width
                           * (size_t) absent[0].height;
            CHECK(bytes == 0
                  || memcmp(absent[at].pixels, absent[0].pixels, bytes) == 0);
        }
        CHECK(absent[0].advance > 0);
        /* Regular's .notdef is empty; bold's is a drawn box. */
        CHECK(weight == 0 ? absent[0].width == 0 : absent[0].width > 0);
        for (size_t at = 0; at < 3u; at++) {
            font_glyph_destroy(faces[weight], &absent[at]);
        }
    }

    /*
     * Which is what the chrome now asks. With the shipped faces installed, a
     * title carrying U+2212 no longer composites the same as one carrying
     * U+25BA: the first takes the '-' substitution, the second the drawn
     * fallback tile. Before coverage was queried, both were .notdef and the
     * two frames were byte-identical.
     */
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t minus_frame[WIDTH * HEIGHT];
    static uint16_t pointer_frame[WIDTH * HEIGHT];
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_clear_chrome_font();
    psp_ui_set_chrome_fonts(faces[0], faces[1], 1u);
    psp_ui_set_page(&ui, "Animal \xe2\x88\x92 Wikipedia",
                    "https://en.wikipedia.org", true);
    psp_ui_composite(&ui, minus_frame, WIDTH, HEIGHT, WIDTH);
    psp_ui_set_page(&ui, "Animal \xe2\x96\xba Wikipedia",
                    "https://en.wikipedia.org", true);
    psp_ui_composite(&ui, pointer_frame, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(minus_frame, pointer_frame, sizeof(minus_frame)) != 0);
    psp_ui_clear_chrome_font();

    font_set_destroy(&fonts);
    CHECK(budget.current == 0 && budget_categories_reconcile(&budget));
    return true;
}

static bool test_media_controls_and_composite(void)
{
    CHECK(psp_ui_ratio_extent_u64(0, 100, 432) == 0);
    CHECK(psp_ui_ratio_extent_u64(50, 100, 432) == 216);
    CHECK(psp_ui_ratio_extent_u64(100, 100, 432) == 432);
    CHECK(psp_ui_ratio_extent_u64(
              UINT64_C(50000000000), UINT64_C(100000000000), 432)
          >= 215
          && psp_ui_ratio_extent_u64(
                 UINT64_C(50000000000), UINT64_C(100000000000), 432)
                 <= 216);
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t frame[WIDTH * HEIGHT];
    memset(frame, 0, sizeof(frame));
    PspUiMediaState media;
    PspUiMediaPresentation presentation;
    psp_ui_media_init(&media);
    psp_ui_media_bind_presentation(&media, &presentation);
    psp_ui_media_set(&media, true, false, false,
                     UINT64_C(5000000), UINT64_C(20000000),
                     "Example video");
    CHECK(psp_ui_media_state_bytes() <= 288);
    psp_ui_media_set_buffering(
        &media, true, UINT64_C(9000000));
    CHECK(media.buffering
          && media.buffered_until_us == UINT64_C(9000000));

    /* Live playback keeps Play/Pause and Close, but exposes no synthetic
       zero-duration scrub target. */
    psp_ui_media_set(&media, true, true, false, 0, 0, "Live example");
    media.live = true;
    media.seek_enabled = false;
    PspUiInput live_input = {
        .pressed = PSP_UI_BUTTON_RIGHT,
        .analog_x = 255,
        .analog_y = 128,
        .elapsed_ms = 16
    };
    PspUiMediaIntent live_intent = psp_ui_media_update(&media, &live_input);
    CHECK(live_intent.action == PSP_UI_MEDIA_ACTION_NONE
          && !media.seek_preview_active);
    memset(frame, 0, sizeof(frame));
    psp_ui_media_composite(&media, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(frame[(HEIGHT - 53) * WIDTH + WIDTH - 28]
          != PSP_THEME_TEXT_FAINT);

    psp_ui_media_set(&media, true, false, false,
                     UINT64_C(5000000), UINT64_C(20000000),
                     "Example video");

    PspUiInput input = {
        .pressed = PSP_UI_BUTTON_RIGHT,
        .analog_x = 128,
        .analog_y = 128
    };
    PspUiMediaIntent intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK);
    CHECK(intent.seek_time_us == UINT64_C(15000000));
    CHECK(media.seek_preview_active
          && media.seek_preview_time_us == UINT64_C(15000000));
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK);
    CHECK(intent.seek_time_us == UINT64_C(20000000));

    /* Seeking is a state-machine service, not a reason to deaden the D-pad.
       The UI moves immediately; the session coalesces physical decode work. */
    PspMediaUiProjection seeking = {
        .mode = PSP_MEDIA_UI_SEEKING,
        .visible = true,
        .controls_enabled = true,
        .play_pause_enabled = true,
        .seek_enabled = true,
        .show_progress = true,
        .preview_active = true
    };
    psp_ui_media_apply_projection(&media, &seeking);
    input.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK);
    CHECK(intent.seek_time_us == UINT64_C(10000000));
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SEEK
          && intent.seek_time_us == UINT64_C(10000000)
          && media.seek_preview_active);

    /* Priming declares Play/Pause available even though it also projects a
       loading surface. The old resolving blanket gate discarded this. */
    PspMediaUiProjection priming = {
        .mode = PSP_MEDIA_UI_PRIMING,
        .visible = true,
        .controls_enabled = true,
        .play_pause_enabled = true,
        .show_progress = true
    };
    psp_ui_media_apply_projection(&media, &priming);
    psp_ui_media_cancel_seek_preview(&media);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_PLAY_PAUSE
          && !psp_ui_media_intent_has_predispatch_visual(&intent));

    PspUiMediaTrack audio_tracks[2] = {{"Original"}, {"Español"}};
    PspUiMediaTrack subtitle_tracks[2] = {{"English"}, {"Español"}};
    psp_ui_media_set_tracks(
        &media, audio_tracks, 2u, 0, subtitle_tracks, 2u, -1);
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    intent = psp_ui_media_update(&media, &input);
    CHECK(presentation.track_menu_open
          && intent.action == PSP_UI_MEDIA_ACTION_NONE);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_media_update(&media, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK
          && intent.track_index == 1u && !presentation.track_menu_open);
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    (void) psp_ui_media_update(&media, &input);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_media_update(&media, &input);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_media_update(&media, &input);
    CHECK(!presentation.track_menu_open
          && presentation.selected_audio_track == 0
          && !media.controls_visible
          && intent.action == PSP_UI_MEDIA_ACTION_NONE);
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    (void) psp_ui_media_update(&media, &input);
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    (void) psp_ui_media_update(&media, &input);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_media_update(&media, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK
          && intent.track_index == 0u);

    /* A video with captions but no alternate audio (most of them): the
       menu opens on Subtitles and the shoulders stay there, so Down then
       Cross always chooses a track instead of stranding the viewer on an
       empty Audio tab that swallows every press. */
    psp_ui_media_set_tracks(
        &media, NULL, 0u, -1, subtitle_tracks, 2u, -1);
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    (void) psp_ui_media_update(&media, &input);
    CHECK(presentation.track_menu_open && presentation.track_menu_tab == 1u);
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    (void) psp_ui_media_update(&media, &input);
    CHECK(presentation.track_menu_tab == 1u);
    input.pressed = PSP_UI_BUTTON_PAGE_UP;
    (void) psp_ui_media_update(&media, &input);
    CHECK(presentation.track_menu_tab == 1u);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_media_update(&media, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK
          && intent.track_index == 0u && !presentation.track_menu_open);
    psp_ui_media_set_tracks(
        &media, audio_tracks, 2u, 0, subtitle_tracks, 2u, -1);
    psp_ui_media_set_subtitle(&media, "A bounded subtitle line");
    memset(frame, 0, sizeof(frame));
    psp_ui_media_composite(&media, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(frame[(HEIGHT - 110) * WIDTH + WIDTH / 2] != 0);

    /* A long caption occupies both stable rows instead of truncating on the
       first. Shadow mode leaves untouched video black in this synthetic
       frame, so pixels in both halves prove both lines were rasterized. */
    PspUiMediaState caption_media;
    PspUiMediaPresentation caption_presentation;
    psp_ui_media_init(&caption_media);
    psp_ui_media_bind_presentation(
        &caption_media, &caption_presentation);
    psp_ui_media_set(&caption_media, true, true, false,
                     UINT64_C(5000000), UINT64_C(20000000), NULL);
    caption_media.controls_visible = false;
    psp_ui_media_set_subtitle_style(
        &caption_media, BROWSER_SUBTITLE_SIZE_STANDARD,
        BROWSER_SUBTITLE_BACKGROUND_SHADOW);
    psp_ui_media_set_subtitle(
        &caption_media,
        "This deliberately long subtitle wraps across two stable lines "
        "without hiding the final words from the viewer");
    memset(frame, 0, sizeof(frame));
    psp_ui_media_composite(&caption_media, frame, WIDTH, HEIGHT, WIDTH);
    bool first_caption_row = false, second_caption_row = false;
    for (int y = 212; y < 228; y++) {
        for (int x = 38; x < 442; x++)
            first_caption_row |= frame[y * WIDTH + x] != 0;
    }
    for (int y = 234; y < 252; y++) {
        for (int x = 38; x < 442; x++)
            second_caption_row |= frame[y * WIDTH + x] != 0;
    }
    CHECK(first_caption_row && second_caption_row);
    /* A right-to-left cue is ordered for display and starts at the right. */
    static Budget caption_budget;
    budget_init(&caption_budget, 256u * 1024u);
    psp_ui_media_set_subtitle_bidi(
        &caption_media, &caption_budget,
        "\xd7\x90\xd7\x91 \xd7\x92\xd7\x93"); /* alef bet, gimel dalet */
    CHECK(caption_media.presentation->subtitle_right_to_left);
    CHECK(strcmp(caption_media.presentation->subtitle_text,
                 "\xd7\x93\xd7\x92 \xd7\x91\xd7\x90") == 0);
    memset(frame, 0, sizeof(frame));
    psp_ui_media_composite(&caption_media, frame, WIDTH, HEIGHT, WIDTH);
    bool ink_right = false, ink_left = false;
    for (int y = 205; y < 252; y++) {
        for (int x = 38; x < 120; x++) ink_left |= frame[y * WIDTH + x] != 0;
        for (int x = 400; x < 432; x++) ink_right |= frame[y * WIDTH + x] != 0;
    }
    CHECK(ink_right && !ink_left);
    /* Arabic reaches the painter joined: beh + fatha + teh. */
    psp_ui_media_set_subtitle_bidi(
        &caption_media, &caption_budget, "\xd8\xa8\xd9\x8e\xd8\xaa");
    CHECK(strcmp(caption_media.presentation->subtitle_text,
                 "\xef\xba\x96\xef\xba\x91\xd9\x8e") == 0);
    /* The first row holds the start of the sentence, kept right-to-left. */
    char long_cue[401];
    memset(long_cue, 0, sizeof(long_cue));
    for (size_t at = 0; at + 5u < sizeof(long_cue); at += 5u)
        memcpy(long_cue + at, "\xd7\x90\xd7\x91 ", 5u);
    memcpy(long_cue, "\xd7\x92\xd7\x93", 4u); /* gimel dalet first */
    psp_ui_media_set_subtitle_bidi(&caption_media, &caption_budget, long_cue);
    const char *row_break = strchr(caption_media.presentation->subtitle_text, '\n');
    CHECK(row_break != NULL
          && row_break > caption_media.presentation->subtitle_text + 4);
    CHECK(memcmp(row_break - 4, "\xd7\x93\xd7\x92", 4u) == 0);
    psp_ui_media_set_subtitle(&caption_media, "Back to Latin");
    CHECK(!caption_media.presentation->subtitle_right_to_left);
    CHECK(caption_budget.current == 0);

    /* The title bar's text arrives in display order. Called every frame, it
       allocates nothing while the title stays the same. */
    static const char hebrew_title[] = "\xd7\x90\xd7\x91 \xd7\x92\xd7\x93";
    const char *shown_title = psp_ui_media_shown_title(
        &caption_media, &caption_budget, hebrew_title);
    CHECK(strcmp(shown_title, "\xd7\x93\xd7\x92 \xd7\x91\xd7\x90") == 0);
    size_t title_allocations = caption_budget.allocation_count;
    CHECK(psp_ui_media_shown_title(&caption_media, &caption_budget, hebrew_title)
          == shown_title);
    CHECK(caption_budget.allocation_count == title_allocations);
    /* Ordinary text passes through and costs no paragraph. */
    CHECK(strcmp(psp_ui_media_shown_title(&caption_media, &caption_budget, "Plain"),
                 "Plain") == 0);
    CHECK(caption_budget.allocation_count == title_allocations);
    /* A title that does not fit keeps its beginning, on the right, and the dots
       go where it ends, on the left. The painter never cuts it again. */
    char long_title[401];
    memset(long_title, 0, sizeof(long_title));
    for (size_t at = 0; at + 5u < sizeof(long_title); at += 5u)
        memcpy(long_title + at, "\xd7\x90\xd7\x91 ", 5u);
    memcpy(long_title, "\xd7\x92\xd7\x93", 4u); /* gimel dalet first */
    shown_title = psp_ui_media_shown_title(
        &caption_media, &caption_budget, long_title);
    CHECK(strncmp(shown_title, "...", 3u) == 0);
    CHECK(strlen(shown_title) >= 4u && memcmp(
              shown_title + strlen(shown_title) - 4u, "\xd7\x93\xd7\x92", 4u) == 0);
    /* Arabic takes more bytes once shaped, so its long title must not lose its
       beginning to the buffer's size: beh, then lam-alef-free letters. */
    char long_arabic[261];
    memset(long_arabic, 0, sizeof(long_arabic));
    for (size_t at = 0; at + 2u < sizeof(long_arabic); at += 2u)
        memcpy(long_arabic + at, "\xd8\xb3", 2u);
    memcpy(long_arabic, "\xd9\x85", 2u); /* meem first */
    shown_title = psp_ui_media_shown_title(
        &caption_media, &caption_budget, long_arabic);
    CHECK(strncmp(shown_title, "...", 3u) == 0
          && strlen(shown_title) < PSP_UI_MEDIA_TITLE_CAPACITY);
    /* The initial meem, FEE3, is the last thing on the row. */
    CHECK(strlen(shown_title) >= 3u && memcmp(
              shown_title + strlen(shown_title) - 3u, "\xef\xbb\xa3", 3u) == 0);
    /* A menu row is prepared once, in place; its ligature's alef draws
       nothing, and the mark says it reads right to left. */
    char row_text[96] = "\xd9\x84\xd8\xa7"; /* lam alef */
    psp_ui_media_prepare_row_text(&caption_media, &caption_budget,
                                  row_text, sizeof(row_text));
    CHECK(strcmp(row_text, "\xe2\x80\x8f\xef\xbb\xbb") == 0);
    /* It is not cut to a width: the painter cuts it with the glyphs
       attached when it is drawn, so a pack attached later refits it. */
    char wide_row[128] = "";
    for (int word = 0; word < 12; word++)
        strcat(wide_row, word ? " \xd7\x90\xd7\x91\xd7\x92" : "\xd7\x90\xd7\x91\xd7\x92");
    psp_ui_media_prepare_row_text(&caption_media, &caption_budget,
                                  wide_row, sizeof(wide_row));
    CHECK(strncmp(wide_row, "\xe2\x80\x8f", 3u) == 0
          && strstr(wide_row, "...") == NULL
          && strlen(wide_row) == 3u + 12u * 7u - 1u);
    char latin_row[96] = "English (auto)";
    psp_ui_media_prepare_row_text(&caption_media, &caption_budget,
                                  latin_row, sizeof(latin_row));
    CHECK(strcmp(latin_row, "English (auto)") == 0);
    CHECK(caption_budget.current == 0);

    /* The title bar fits a title by width, not by counting characters, so a
       title in narrow letters or a proportional language pack is not cut with
       half of the bar empty. */
    PspUiMediaState title_media;
    PspUiMediaPresentation title_presentation;
    psp_ui_media_init(&title_media);
    psp_ui_media_bind_presentation(&title_media, &title_presentation);
    char narrow_title[81];
    memset(narrow_title, 'i', sizeof(narrow_title) - 1u);
    narrow_title[sizeof(narrow_title) - 1u] = '\0';
    psp_ui_media_set(&title_media, true, true, false,
                     UINT64_C(5000000), UINT64_C(20000000), narrow_title);
    memset(frame, 0, sizeof(frame));
    psp_ui_media_composite(&title_media, frame, WIDTH, HEIGHT, WIDTH);
    int title_right = 0;
    for (int y = 12; y < 28; y++) {
        for (int x = 14; x < WIDTH - 46; x++) {
            uint16_t pixel = frame[y * WIDTH + x];
            if (pixel != frame[6 * WIDTH + x] && x > title_right)
                title_right = x;
        }
    }
    CHECK(title_right > WIDTH - 46 - 40);

    /* The same rule applies in the other direction. The UI update only makes
       controls visible; Playing becomes Paused when the session consumes the
       intent, so presenting here would expose the stale pause legend. */
    psp_ui_media_set(&media, true, true, false,
                     UINT64_C(5000000), UINT64_C(20000000),
                     "Example video");
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_PLAY_PAUSE
          && !psp_ui_media_intent_has_predispatch_visual(&intent));

    psp_ui_media_set(&media, true, false, false,
                     UINT64_C(5000000), UINT64_C(20000000),
                     "Example video");
    psp_ui_media_set_seek_preview(&media, UINT64_C(20000000));
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SEEK);
    CHECK(intent.seek_time_us == UINT64_C(20000000)
          && media.seek_preview_active);
    CHECK(media.timeline_visual_pixel == 432u);
    psp_ui_media_commit_seek(&media, intent.seek_time_us);
    CHECK(!media.seek_preview_active
          && media.seek_in_progress && media.resolving
          && media.current_time_us == UINT64_C(20000000)
          && media.timeline_visual_pixel == 432u
          && strcmp(media.status, "Seeking...") == 0);
    psp_ui_media_set(&media, true, false, false,
                     UINT64_C(5000000), UINT64_C(20000000),
                     "Example video");

    intent = psp_ui_media_activate_at(&media, WIDTH / 2, HEIGHT - 53,
                                      WIDTH, HEIGHT);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK);
    CHECK(intent.seek_time_us > UINT64_C(9000000)
          && intent.seek_time_us < UINT64_C(11000000));
    media.duration_us = UINT64_MAX;
    intent = psp_ui_media_activate_at(&media, WIDTH / 2, HEIGHT - 53,
                                      WIDTH, HEIGHT);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK
          && intent.seek_time_us > UINT64_MAX / 2u - UINT64_C(50000000)
          && intent.seek_time_us < UINT64_MAX / 2u + UINT64_C(50000000));
    media.duration_us = UINT64_C(20000000);
    psp_ui_media_set_seek_preview(&media, UINT64_C(10000000));
    static uint16_t preview[128 * 72];
    for (size_t i = 0; i < sizeof(preview) / sizeof(preview[0]); i++)
        preview[i] = 0x07e0u;
    PspUiMediaPreview preview_view = {
        .pixels = preview, .width = 128, .height = 72, .stride = 128
    };
    psp_ui_media_composite_with_preview(
        &media, &preview_view, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(frame[14 * WIDTH + 14] != 0);
    CHECK(frame[(HEIGHT - 53) * WIDTH + WIDTH / 2] != 0);
    CHECK(frame[60 * WIDTH + 30] == 0x07e0u);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_CANCEL_SEEK_PREVIEW
          && !media.seek_preview_active);

    psp_ui_media_set(&media, true, false, false,
                     UINT64_C(60000000), UINT64_C(120000000), NULL);
    input = (PspUiInput) {
        .analog_x = 255, .analog_y = 128, .elapsed_ms = 20
    };
    for (unsigned elapsed = 0; elapsed < 1000; elapsed += 20) {
        intent = psp_ui_media_update(&media, &input);
        CHECK(intent.action == PSP_UI_MEDIA_ACTION_NONE
              && intent.visual_changed
              && !psp_ui_media_intent_has_predispatch_visual(&intent));
    }
    CHECK(media.seek_preview_active
          && media.seek_preview_time_us > UINT64_C(89500000)
          && media.seek_preview_time_us < UINT64_C(90500000));
    /* The nub owns its local preview until it is released. An unrelated
       controller projection (for example a refill edge) must not erase it
       for one frame and make the timeline alternate between two positions. */
    PspMediaUiProjection playing_projection = {
        .mode = PSP_MEDIA_UI_PLAYING,
        .visible = true,
        .controls_enabled = true,
        .play_pause_enabled = true,
        .seek_enabled = true,
        .playing = true
    };
    psp_ui_media_apply_projection(&media, &playing_projection);
    CHECK(media.seek_preview_active
          && media.analog_seek_direction == 1);
    PspUiMediaState faster_cadence;
    psp_ui_media_init(&faster_cadence);
    psp_ui_media_set(
        &faster_cadence, true, false, false,
        UINT64_C(60000000), UINT64_C(120000000), NULL);
    PspUiInput faster_input = {
        .analog_x = 255, .analog_y = 128, .elapsed_ms = 10
    };
    for (unsigned elapsed = 0; elapsed < 1000; elapsed += 10)
        (void) psp_ui_media_update(&faster_cadence, &faster_input);
    CHECK(faster_cadence.seek_preview_time_us
          == media.seek_preview_time_us);
    input.analog_x = 128;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK
          && intent.seek_time_us == media.seek_preview_time_us
          && media.analog_seek_direction == 0);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SEEK
          && media.seek_preview_active);
    uint64_t committed_nub_target_us = intent.seek_time_us;
    uint16_t committed_nub_pixel = media.timeline_visual_pixel;
    psp_ui_media_commit_seek(&media, committed_nub_target_us);
    CHECK(!media.seek_preview_active
          && media.seek_in_progress
          && media.current_time_us == committed_nub_target_us
          && media.timeline_visual_pixel == committed_nub_pixel);

    /* A short refill is reported by the centre pill. It must not replace the
       bottom legend as well: toggling that whole text row after resume made
       an otherwise-stable timeline band appear to flash. */
    enum { CONTROL_HEIGHT = 62 };
    static uint16_t stable_controls[WIDTH * CONTROL_HEIGHT];
    memset(frame, 0, sizeof(frame));
    psp_ui_media_set(&media, true, true, false,
                     UINT64_C(5000000), UINT64_C(20000000), NULL);
    psp_ui_media_set_buffering(&media, false, UINT64_C(9000000));
    psp_ui_media_composite(&media, frame, WIDTH, HEIGHT, WIDTH);
    memcpy(stable_controls, frame + (HEIGHT - CONTROL_HEIGHT) * WIDTH,
           sizeof(stable_controls));
    memset(frame, 0, sizeof(frame));
    psp_ui_media_set_buffering(&media, true, UINT64_C(9000000));
    psp_ui_media_composite(&media, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(stable_controls,
                 frame + (HEIGHT - CONTROL_HEIGHT) * WIDTH,
                 sizeof(stable_controls)) == 0);
    CHECK(frame[(HEIGHT - 10) * WIDTH] == PSP_THEME_HINT_BAR);

    psp_ui_media_set(&media, true, true, false,
                     UINT64_C(5000000), UINT64_C(20000000), NULL);
    psp_ui_media_tick(&media, 3000);
    CHECK(!media.controls_visible);
    psp_ui_media_set_seek_preview(&media, UINT64_C(7000000));
    psp_ui_media_set_buffering(&media, true, UINT64_C(9000000));
    psp_ui_media_set_resolving(&media, "Loading title");
    CHECK(media.visible && media.resolving && !media.failed
          && !media.buffering && !media.seek_preview_active
          && media.analog_seek_direction == 0
          && media.buffered_until_us == 0);
    psp_ui_media_set_resolving_progress(
        &media, "Retrying at 240p", 400u);
    CHECK(media.resolving_progress_per_mille == 400u
          && strcmp(media.status, "Retrying at 240p") == 0);
    intent = psp_ui_media_activate_at(
        &media, WIDTH / 2, HEIGHT / 2, WIDTH, HEIGHT);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_NONE);
    memset(frame, 0, sizeof(frame));
    psp_ui_media_composite(
        &media, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(frame[147 * WIDTH + 120] != frame[147 * WIDTH + 330]);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_NONE);
    media.duration_us = UINT64_C(20000000);
    psp_ui_media_set_seek_preview(&media, UINT64_C(3000000));
    psp_ui_media_set_buffering(&media, true, UINT64_C(9000000));
    media.ended = true;
    psp_ui_media_set_error(&media, "NETWORK ERROR");
    CHECK(media.visible && media.failed && !media.resolving
          && !media.ended && !media.buffering
          && !media.seek_preview_active
          && media.analog_seek_direction == 0
          && media.seek_preview_time_us == 0
          && media.buffered_until_us == 0);
    intent = psp_ui_media_activate_at(
        &media, WIDTH / 2 - 78, HEIGHT / 2 + 27, WIDTH, HEIGHT);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_RETRY);
    intent = psp_ui_media_activate_at(
        &media, WIDTH / 2 + 78, HEIGHT / 2 + 27, WIDTH, HEIGHT);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_CLOSE);
    memset(frame, 0, sizeof(frame));
    psp_ui_media_composite(
        &media, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(frame[150 * WIDTH + 100] != 0
          && frame[150 * WIDTH + 260] != 0);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_RETRY);
    media.audio_only_recovery_available = true;
    media.lower_quality_recovery_available = true;
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    CHECK(psp_ui_media_update(&media, &input).action
          == PSP_UI_MEDIA_ACTION_AUDIO_ONLY);
    input.pressed = PSP_UI_BUTTON_RELOAD;
    CHECK(psp_ui_media_update(&media, &input).action
          == PSP_UI_MEDIA_ACTION_LOWER_QUALITY);
    /*
     * A quarantined firmware decoder cannot be retried at all: the backend
     * refuses every later open for the rest of the process. The panel must
     * stop offering the affordance rather than let CROSS or the pointer
     * start work that can only fail again; Back keeps working, from its own
     * lower row.
     */
    media.retry_unavailable = true;
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    CHECK(psp_ui_media_update(&media, &input).action
          == PSP_UI_MEDIA_ACTION_NONE);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_NONE
          && intent.visual_changed);
    intent = psp_ui_media_activate_at(
        &media, WIDTH / 2 - 78, HEIGHT / 2 + 27, WIDTH, HEIGHT);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_NONE);
    /* Back moved down a row, so the top of the old chip is now inert. */
    intent = psp_ui_media_activate_at(
        &media, WIDTH / 2 + 78, HEIGHT / 2 + 13, WIDTH, HEIGHT);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_NONE);
    intent = psp_ui_media_activate_at(
        &media, WIDTH / 2 + 78, HEIGHT / 2 + 27, WIDTH, HEIGHT);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_CLOSE);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    CHECK(psp_ui_media_update(&media, &input).action
          == PSP_UI_MEDIA_ACTION_CLOSE);
    /* Setting a new error restores the ordinary retry affordance: only a
       caller which knows the decoder is quarantined may withdraw it. */
    psp_ui_media_set_error(&media, "NETWORK ERROR");
    CHECK(!media.retry_unavailable);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    CHECK(psp_ui_media_update(&media, &input).action
          == PSP_UI_MEDIA_ACTION_RETRY);
    return true;
}

/*
 * Back must leave the player from every media state, not only from a
 * playing one. A hardware report had the player stuck on "DECODING FIRST
 * FRAME" with CIRCLE doing nothing, so the mapping from each state to
 * PSP_UI_MEDIA_ACTION_CLOSE is pinned here rather than left to inspection.
 */
/* A rewind that rebuilds the decoder, or a retry, reopens the video while
   the viewer is still looking at the same timeline. The open resets the
   player chrome; the continuation puts back a live timeline so presses made
   during it become intents instead of being dropped. */
static bool test_media_continuation_keeps_the_timeline_live(void)
{
    PspUiInput right = {
        .pressed = PSP_UI_BUTTON_RIGHT, .analog_x = 128, .analog_y = 128
    };
    PspUiInput cross = {
        .pressed = PSP_UI_BUTTON_CONFIRM, .analog_x = 128, .analog_y = 128
    };
    PspUiInput circle = {
        .pressed = PSP_UI_BUTTON_CANCEL, .analog_x = 128, .analog_y = 128
    };
    const uint64_t duration_us = UINT64_C(60000000);
    PspUiMediaState media;

    /* Without the continuation an opening player takes no timeline input. */
    psp_ui_media_init(&media);
    psp_ui_media_set_resolving(&media, "YouTube video");
    CHECK(!media.seek_enabled && media.duration_us == 0);
    CHECK(psp_ui_media_update(&media, &right).action
          == PSP_UI_MEDIA_ACTION_NONE);

    /* Restarting at 0 s, playing: the bar (not just its ground) is drawn
       and the timeline sits at the restart's destination. */
    psp_ui_media_init(&media);
    psp_ui_media_set_resolving(&media, "YouTube video");
    psp_ui_media_set_continuation(&media, 0, duration_us, true);
    CHECK(media.resolving && media.seek_in_progress && media.seek_enabled
          && media.play_pause_enabled && media.playing
          && media.duration_us == duration_us
          && media.current_time_us == 0);
    /* A destination past the end is clamped to it. */
    psp_ui_media_set_continuation(
        &media, duration_us + 1u, duration_us, true);
    CHECK(media.current_time_us == duration_us);
    psp_ui_media_set_continuation(&media, 0, duration_us, true);

    /* Directions coalesce into one highlighted time. */
    PspUiMediaIntent intent = psp_ui_media_update(&media, &right);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK
          && intent.seek_time_us == UINT64_C(10000000));
    intent = psp_ui_media_update(&media, &right);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK
          && intent.seek_time_us == UINT64_C(20000000));
    /* A later re-presentation keeps the highlight on screen. */
    psp_ui_media_set_continuation(&media, 0, duration_us, true);
    CHECK(media.seek_preview_active
          && media.seek_preview_time_us == UINT64_C(20000000));

    /* Circle over a highlight drops it; it does not close the video. */
    intent = psp_ui_media_update(&media, &circle);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_CANCEL_SEEK_PREVIEW
          && !media.seek_preview_active);

    /* Highlight then Cross commits that time. */
    (void) psp_ui_media_update(&media, &right);
    intent = psp_ui_media_update(&media, &cross);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SEEK
          && intent.seek_time_us == UINT64_C(10000000));

    /* Cross with nothing highlighted is play/pause; Circle then closes. */
    psp_ui_media_cancel_seek_preview(&media);
    psp_ui_media_set_continuation(&media, 0, duration_us, true);
    CHECK(psp_ui_media_update(&media, &cross).action
          == PSP_UI_MEDIA_ACTION_PLAY_PAUSE);
    CHECK(psp_ui_media_update(&media, &circle).action
          == PSP_UI_MEDIA_ACTION_CLOSE);

    /* During recovery the previous track indices are invalidated, but
       chapters must remain usable. Shoulder navigation must not offer a
       stale subtitle Off action to a still-running resolver. */
    PspUiMediaPresentation presentation;
    psp_ui_media_bind_presentation(&media, &presentation);
    MediaChapter chapters[] = {{.seconds = 0, .title = "Start"},
                               {.seconds = 30, .title = "Later"}};
    psp_ui_media_set_chapters(&media, chapters, 2);
    psp_ui_media_set_resolving(&media, "Recovering");
    psp_ui_media_set_tracks(&media, NULL, 0, -1, NULL, 0, -1);
    psp_ui_media_set_continuation(&media, 0, duration_us, true);
    PspUiInput menu = {.pressed = PSP_UI_BUTTON_TOOLBAR,
                      .analog_x = 128, .analog_y = 128};
    (void) psp_ui_media_update(&media, &menu);
    CHECK(presentation.track_menu_open
          && presentation.track_menu_tab == PSP_UI_MEDIA_TAB_CHAPTERS);
    menu.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    (void) psp_ui_media_update(&media, &menu);
    CHECK(presentation.track_menu_tab == PSP_UI_MEDIA_TAB_CHAPTERS);
    menu.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_media_update(&media, &menu);
    intent = psp_ui_media_update(&media, &cross);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SEEK
          && intent.seek_time_us == UINT64_C(30000000));

    PspUiMediaTrack tracks[] = {{"Original"}, {"Alternate"}};
    psp_ui_media_set_tracks(&media, tracks, 2, 0, tracks, 2, -1);
    psp_ui_media_cancel_seek_preview(&media);
    menu.pressed = PSP_UI_BUTTON_TOOLBAR;
    (void) psp_ui_media_update(&media, &menu);
    menu.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    (void) psp_ui_media_update(&media, &menu);
    CHECK(presentation.track_menu_tab == PSP_UI_MEDIA_TAB_AUDIO);
    menu.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_media_update(&media, &menu);
    intent = psp_ui_media_update(&media, &cross);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK
          && intent.track_index == 1);
    /* Once the current catalog is published, captions and Off work even
       before the replacement playback owner has finished priming. */
    menu.pressed = PSP_UI_BUTTON_TOOLBAR;
    (void) psp_ui_media_update(&media, &menu);
    menu.pressed = PSP_UI_BUTTON_PAGE_UP;
    (void) psp_ui_media_update(&media, &menu);
    CHECK(presentation.track_menu_tab == PSP_UI_MEDIA_TAB_SUBTITLES);
    intent = psp_ui_media_update(&media, &cross);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK
          && intent.track_index == UINT8_MAX);

    /* No duration, or a hidden player: nothing to restore. */
    psp_ui_media_init(&media);
    psp_ui_media_set_resolving(&media, "YouTube video");
    psp_ui_media_set_continuation(&media, 0, 0, true);
    CHECK(!media.seek_enabled);
    psp_ui_media_init(&media);
    psp_ui_media_set_continuation(&media, 0, duration_us, true);
    CHECK(!media.visible && !media.seek_enabled);
    return true;
}

static bool test_media_cancel_closes_from_every_state(void)
{
    PspUiInput cancel = {
        .pressed = PSP_UI_BUTTON_CANCEL,
        .analog_x = 128,
        .analog_y = 128
    };
    PspUiMediaState media;

    /* Resolving, before any progress text exists. */
    psp_ui_media_init(&media);
    psp_ui_media_set_resolving(&media, "YouTube video");
    CHECK(media.visible && media.resolving
          && strcmp(media.status, "Loading...") == 0);
    CHECK(psp_ui_media_update(&media, &cancel).action
          == PSP_UI_MEDIA_ACTION_CLOSE);

    /* Decoding the first frame: resolving with progress, no frame yet. */
    psp_ui_media_init(&media);
    psp_ui_media_set_resolving(&media, "YouTube video");
    psp_ui_media_set_resolving_progress(
        &media, "Loading...", 920u);
    CHECK(strcmp(media.status, "Loading...") == 0);
    CHECK(psp_ui_media_update(&media, &cancel).action
          == PSP_UI_MEDIA_ACTION_CLOSE);

    /* Buffering mid-startup keeps the controls reachable. */
    psp_ui_media_init(&media);
    psp_ui_media_set_resolving(&media, "YouTube video");
    psp_ui_media_set_buffering(&media, true, 0);
    CHECK(psp_ui_media_update(&media, &cancel).action
          == PSP_UI_MEDIA_ACTION_CLOSE);

    /* Playing. */
    psp_ui_media_init(&media);
    psp_ui_media_set(
        &media, true, true, false, UINT64_C(1000000),
        UINT64_C(20000000), "Video");
    CHECK(psp_ui_media_update(&media, &cancel).action
          == PSP_UI_MEDIA_ACTION_CLOSE);

    /* Paused. */
    psp_ui_media_init(&media);
    psp_ui_media_set(
        &media, true, false, false, UINT64_C(1000000),
        UINT64_C(20000000), "Video");
    CHECK(psp_ui_media_update(&media, &cancel).action
          == PSP_UI_MEDIA_ACTION_CLOSE);

    /* Ended. */
    psp_ui_media_init(&media);
    psp_ui_media_set(
        &media, true, false, true, UINT64_C(20000000),
        UINT64_C(20000000), "Video");
    CHECK(media.ended);
    CHECK(psp_ui_media_update(&media, &cancel).action
          == PSP_UI_MEDIA_ACTION_CLOSE);

    /* Every terminal failure surface, including the quarantine text and
       the first-frame ladder's two exits. */
    static const char *const failures[] = {
        "VIDEO DECODER NEEDS APP RESTART",
        "VIDEO FIRST FRAME TIMED OUT",
        "VIDEO DECODER MADE NO PROGRESS",
        "VIDEO START CANCELLED",
        "VIDEO COULD NOT RESTART"
    };
    for (size_t i = 0; i < sizeof(failures) / sizeof(failures[0]); i++) {
        psp_ui_media_init(&media);
        psp_ui_media_set_resolving(&media, "YouTube video");
        psp_ui_media_set_error(&media, failures[i]);
        CHECK(media.visible && media.failed && !media.resolving);
        CHECK(strcmp(media.status, failures[i]) == 0);
        CHECK(psp_ui_media_update(&media, &cancel).action
              == PSP_UI_MEDIA_ACTION_CLOSE);
        /* The same surface still offers retry on CROSS. */
        psp_ui_media_show_controls(&media);
        PspUiInput confirm = {
            .pressed = PSP_UI_BUTTON_CONFIRM,
            .analog_x = 128,
            .analog_y = 128
        };
        CHECK(psp_ui_media_update(&media, &confirm).action
              == PSP_UI_MEDIA_ACTION_RETRY);
    }

    /*
     * Shipping builds compile their printf telemetry to nothing, so the
     * failed surface is the only place a device user can read why playback
     * stopped. It carries a headline and a muted reason row, both inside the
     * one bounded status field, and it still closes and retries.
     */
    psp_ui_media_init(&media);
    psp_ui_media_set_resolving(&media, "YouTube video");
    psp_ui_media_set_error_reason(
        &media, "VIDEO FIRST FRAME TIMED OUT", "NETWORK STALLED 512KB IN");
    CHECK(media.visible && media.failed && !media.resolving);
    CHECK(strcmp(media.status,
                 "VIDEO FIRST FRAME TIMED OUT\nNETWORK STALLED 512KB IN")
          == 0);
    CHECK(psp_ui_media_update(&media, &cancel).action
          == PSP_UI_MEDIA_ACTION_CLOSE);
    /* A reason that cannot fit the bounded field is dropped, never truncated
       into the headline. */
    psp_ui_media_init(&media);
    psp_ui_media_set_error_reason(
        &media,
        "VIDEO DECODER MADE NO PROGRESS BUT THE PLAYER KEPT WAITING FOR IT"
        " ANYWAY AND THEN SOME",
        "DECODER STALLED 80618005");
    CHECK(strchr(media.status, '\n') == NULL
          || strstr(media.status, "DECODER STALLED") == NULL);
    /* A long single-line backend failure folds at a word boundary so the
       firmware status code -- the part that names the fault -- survives
       instead of being clipped off the end of one row. */
    psp_ui_media_init(&media);
    psp_ui_media_set_error(
        &media, "PSP AVC sceMpegGetAvcNalAu failed: 0x80618005");
    const char *folded = strchr(media.status, '\n');
    CHECK(folded != NULL
          && (size_t) (folded - media.status) <= 34u
          && strcmp(folded + 1, "failed: 0x80618005") == 0);
    CHECK(media.failed
          && psp_ui_media_update(&media, &cancel).action
                 == PSP_UI_MEDIA_ACTION_CLOSE);
    /* Short labels stay on one row exactly as before. */
    psp_ui_media_init(&media);
    psp_ui_media_set_error(&media, "VIDEO FIRST FRAME TIMED OUT");
    CHECK(strcmp(media.status, "VIDEO FIRST FRAME TIMED OUT") == 0);
    CHECK(psp_ui_media_state_bytes() <= 288);

    /* A seek preview is the one state that spends the first CIRCLE on the
       preview itself. The very next CIRCLE must still close. */
    psp_ui_media_init(&media);
    psp_ui_media_set(
        &media, true, true, false, UINT64_C(1000000),
        UINT64_C(20000000), "Video");
    psp_ui_media_set_seek_preview(&media, UINT64_C(5000000));
    CHECK(media.seek_preview_active);
    CHECK(psp_ui_media_update(&media, &cancel).action
          == PSP_UI_MEDIA_ACTION_CANCEL_SEEK_PREVIEW);
    CHECK(!media.seek_preview_active);
    CHECK(psp_ui_media_update(&media, &cancel).action
          == PSP_UI_MEDIA_ACTION_CLOSE);

    /* Hidden controls must not swallow the press either: CIRCLE closes on
       the first press rather than only revealing the controls. */
    psp_ui_media_init(&media);
    psp_ui_media_set(
        &media, true, true, false, UINT64_C(1000000),
        UINT64_C(20000000), "Video");
    psp_ui_media_tick(&media, 60000);
    CHECK(!media.controls_visible);
    CHECK(psp_ui_media_update(&media, &cancel).action
          == PSP_UI_MEDIA_ACTION_CLOSE);

    /* A closed player takes no input at all. */
    psp_ui_media_init(&media);
    CHECK(!media.visible);
    CHECK(psp_ui_media_update(&media, &cancel).action
          == PSP_UI_MEDIA_ACTION_NONE);
    return true;
}

static bool test_media_title_uses_unicode_fallback_font(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t with_font[WIDTH * HEIGHT];
    static uint16_t without_font[WIDTH * HEIGHT];
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    FontSet fonts;
    CHECK(font_set_load(
        &fonts, &budget, TILEFINCH_TEST_SANS_FONT, NULL, NULL, NULL, NULL,
        NULL, NULL, 1024u * 1024u));
    PspUiMediaState media;
    PspUiMediaPresentation presentation;
    psp_ui_media_init(&media);
    psp_ui_media_bind_presentation(&media, &presentation);
    psp_ui_media_set(
        &media, true, false, false, 0, UINT64_C(20000000),
        "Fixture artist (\xed\x85\x8c\xec\x8a\xa4\xed\x8a\xb8)");
    psp_ui_media_set_title_font(
        &media, font_set_face(&fonts, FONT_SANS));
    psp_ui_media_composite(
        &media, with_font, WIDTH, HEIGHT, WIDTH);
    psp_ui_media_set_title_font(&media, NULL);
    psp_ui_media_composite(
        &media, without_font, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(with_font, without_font, sizeof(with_font)) != 0);
    font_set_destroy(&fonts);
    CHECK(budget.current == 0 && budget_categories_reconcile(&budget));
    return true;
}

/*
 * The play control inherits the geometry of the overlay the watch page draws
 * over a thumbnail (src/youtube_lite_document.c: `.play-icon` is a 50x38 box
 * at radius
 * 12 centred on left 50% / top 64px; `.play-glyph` centres a light pointer on
 * the same point from its own 52x40 box). Fullscreen adds a one-pixel light
 * outline so the dark control survives a dark decoded frame. What is pinned
 * here is that geometry and, more importantly, that both rounded silhouettes
 * are sampled rather than decided by a single inside/outside test per pixel.
 *
 * Drawing the pointer instead of typesetting it is the other half. The old
 * control asked the chrome face for U+25BA, and this test proved it got an
 * antialiased glyph -- using TILEFINCH_TEST_SANS_FONT, the full upstream
 * DejaVuSans.ttf. The device ships fonts/DejaVuSans-Latin.ttf, a subset
 * without that codepoint, so on real hardware every frame fell through to a
 * 21-row scanline staircase that the test could never see. Compositing with
 * and without a chrome face must now produce the identical control.
 */
static bool test_media_play_control_matches_the_page_overlay(void)
{
    enum { WIDTH = 480, HEIGHT = 272, CX = WIDTH / 2, CY = HEIGHT / 2 };
    enum { BADGE_LEFT = CX - 25, BADGE_TOP = CY - 19, BADGE_RADIUS = 12 };
    static uint16_t frame[WIDTH * HEIGHT];
    static uint16_t typeset[WIDTH * HEIGHT];
    const size_t pixels = sizeof(frame) / sizeof(frame[0]);
    const uint16_t background = 0xffffu;
    PspUiMediaState media;
    psp_ui_media_init(&media);
    psp_ui_media_set(
        &media, true, false, false, 0, UINT64_C(20000000), NULL);

    psp_ui_clear_chrome_font();
    for (size_t at = 0; at < pixels; at++) frame[at] = background;
    psp_ui_media_composite(&media, frame, WIDTH, HEIGHT, WIDTH);

    uint16_t outline = frame[(size_t) CY * WIDTH + BADGE_LEFT];
    uint16_t badge = frame[(size_t) CY * WIDTH + (BADGE_LEFT + 1)];
    uint16_t pointer = frame[(size_t) CY * WIDTH + (CX - 6)];
    CHECK(outline != background && badge != background
          && outline != badge && pointer == outline);

    /* Exactly the page's 50x38: one row or column past each straight edge is
       still the picture. */
    CHECK(frame[(size_t) CY * WIDTH + (BADGE_LEFT - 1)] == background);
    CHECK(frame[(size_t) CY * WIDTH + BADGE_LEFT] == outline);
    CHECK(frame[(size_t) CY * WIDTH + (BADGE_LEFT + 1)] == badge);
    CHECK(frame[(size_t) CY * WIDTH + (BADGE_LEFT + 48)] == badge);
    CHECK(frame[(size_t) CY * WIDTH + (BADGE_LEFT + 49)] == outline);
    CHECK(frame[(size_t) CY * WIDTH + (BADGE_LEFT + 50)] == background);
    CHECK(frame[(size_t) (BADGE_TOP - 1) * WIDTH + CX] == background);
    CHECK(frame[(size_t) BADGE_TOP * WIDTH + CX] == outline);
    CHECK(frame[(size_t) (BADGE_TOP + 1) * WIDTH + CX] == badge);
    CHECK(frame[(size_t) (BADGE_TOP + 36) * WIDTH + CX] == badge);
    CHECK(frame[(size_t) (BADGE_TOP + 37) * WIDTH + CX] == outline);
    CHECK(frame[(size_t) (BADGE_TOP + 38) * WIDTH + CX] == background);

    /* A binary corner test can only ever paint the two endpoint colours; a
       sampled one fills the blend ladder between them. */
    uint16_t levels[16];
    size_t level_count = 0;
    for (int y = BADGE_TOP; y < BADGE_TOP + BADGE_RADIUS; y++) {
        for (int x = BADGE_LEFT; x < BADGE_LEFT + BADGE_RADIUS; x++) {
            uint16_t pixel = frame[(size_t) y * WIDTH + (size_t) x];
            bool known = false;
            for (size_t at = 0; at < level_count; at++)
                if (levels[at] == pixel) known = true;
            if (!known && level_count < 16) levels[level_count++] = pixel;
        }
    }
    CHECK(level_count >= 6);
    CHECK(frame[(size_t) BADGE_TOP * WIDTH + BADGE_LEFT] == background);
    uint16_t arc = frame[(size_t) (BADGE_TOP + 3) * WIDTH + (BADGE_LEFT + 3)];
    CHECK(arc != background && arc != badge);

    /* The pointer is a 15px square triangle carrying one pixel of rightward
       optical bias, so its flat edge stands at CX - 6, not CX - 7. It spans
       exactly 15 rows: the two extreme ones are its vertices and therefore
       partly covered, and one row further out is untouched picture. */
    CHECK(frame[(size_t) CY * WIDTH + (CX - 7)] == badge);
    uint16_t tip = frame[(size_t) (CY - 7) * WIDTH + (CX - 6)];
    CHECK(tip != badge && tip != pointer);
    CHECK(frame[(size_t) (CY + 7) * WIDTH + (CX - 6)] == tip);
    CHECK(frame[(size_t) (CY - 8) * WIDTH + (CX - 6)] == badge);
    CHECK(frame[(size_t) (CY + 8) * WIDTH + (CX - 6)] == badge);
    /* Apex and slopes land between the two, at more than one level, and the
       two slopes agree about the axis they are mirrored in. */
    uint16_t apex = frame[(size_t) CY * WIDTH + (CX + 8)];
    uint16_t slope_inner = frame[(size_t) (CY - 4) * WIDTH + CX];
    uint16_t slope_outer = frame[(size_t) (CY - 4) * WIDTH + (CX + 1)];
    CHECK(apex != badge && apex != pointer);
    CHECK(slope_inner != badge && slope_inner != pointer);
    CHECK(slope_outer != badge && slope_outer != pointer);
    CHECK(slope_inner != slope_outer);
    CHECK(frame[(size_t) (CY + 4) * WIDTH + CX] == slope_inner);
    CHECK(frame[(size_t) (CY + 4) * WIDTH + (CX + 1)] == slope_outer);

    /* Pause is the same envelope: two bars in the pointer's own 15 rows, the
       badge showing between them, so neither state outweighs the other. */
    psp_ui_media_set(
        &media, true, true, false, 0, UINT64_C(20000000), NULL);
    for (size_t at = 0; at < pixels; at++) frame[at] = background;
    psp_ui_media_composite(&media, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(frame[(size_t) CY * WIDTH + (CX - 8)] == badge);
    CHECK(frame[(size_t) CY * WIDTH + (CX - 7)] == pointer);
    CHECK(frame[(size_t) CY * WIDTH + (CX - 4)] == pointer);
    CHECK(frame[(size_t) CY * WIDTH + (CX - 3)] == badge);
    CHECK(frame[(size_t) CY * WIDTH + CX] == badge);
    CHECK(frame[(size_t) CY * WIDTH + (CX + 4)] == pointer);
    CHECK(frame[(size_t) CY * WIDTH + (CX + 7)] == pointer);
    CHECK(frame[(size_t) CY * WIDTH + (CX + 8)] == badge);
    CHECK(frame[(size_t) (CY - 7) * WIDTH + (CX - 6)] == pointer);
    CHECK(frame[(size_t) (CY + 7) * WIDTH + (CX - 6)] == pointer);
    CHECK(frame[(size_t) (CY - 8) * WIDTH + (CX - 6)] == badge);

    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    FontSet fonts;
    CHECK(font_set_load(
        &fonts, &budget, TILEFINCH_TEST_SANS_FONT, NULL, NULL, NULL, NULL,
        NULL, NULL, 1024u * 1024u));
    psp_ui_set_chrome_fonts(font_set_face(&fonts, FONT_SANS), NULL, 1u);
    for (size_t at = 0; at < pixels; at++) typeset[at] = background;
    psp_ui_media_composite(&media, typeset, WIDTH, HEIGHT, WIDTH);
    for (int y = BADGE_TOP - 1; y < BADGE_TOP + 39; y++) {
        for (int x = BADGE_LEFT - 1; x < BADGE_LEFT + 51; x++) {
            size_t at = (size_t) y * WIDTH + (size_t) x;
            CHECK(frame[at] == typeset[at]);
        }
    }
    psp_ui_clear_chrome_font();
    font_set_destroy(&fonts);
    CHECK(budget.current == 0 && budget_categories_reconcile(&budget));

    /* The silhouette moved; the input did not. Everything off the scrubber
       row still toggles, including the badge's own corner. */
    CHECK(psp_ui_media_activate_at(&media, CX, CY, WIDTH, HEIGHT).action
          == PSP_UI_MEDIA_ACTION_PLAY_PAUSE);
    CHECK(psp_ui_media_activate_at(
              &media, BADGE_LEFT, BADGE_TOP, WIDTH, HEIGHT).action
          == PSP_UI_MEDIA_ACTION_PLAY_PAUSE);
    CHECK(psp_ui_media_activate_at(
              &media, CX, HEIGHT - 53, WIDTH, HEIGHT).action
          == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK);
    return true;
}

static bool test_media_status_uses_antialiased_chrome_font(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t fallback[WIDTH * HEIGHT];
    static uint16_t antialiased[WIDTH * HEIGHT];
    PspUiMediaState media;
    psp_ui_media_init(&media);
    psp_ui_media_set_resolving(&media, "YouTube video");
    psp_ui_media_set_resolving_progress(
        &media, "Retrying at 240p", 400u);

    psp_ui_clear_chrome_font();
    psp_ui_media_composite(
        &media, fallback, WIDTH, HEIGHT, WIDTH);

    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    FontSet fonts;
    CHECK(font_set_load(
        &fonts, &budget, TILEFINCH_TEST_SANS_FONT, NULL, NULL, NULL, NULL,
        NULL, NULL, 1024u * 1024u));
    psp_ui_set_chrome_fonts(font_set_face(&fonts, FONT_SANS), NULL, 1u);
    psp_ui_media_composite(
        &media, antialiased, WIDTH, HEIGHT, WIDTH);

    bool status_changed = false;
    for (int y = HEIGHT / 2 - 26; y < HEIGHT / 2 + 5; y++) {
        for (int x = WIDTH / 2 - 132; x < WIDTH / 2 + 132; x++) {
            size_t at = (size_t) y * WIDTH + (size_t) x;
            if (fallback[at] != antialiased[at]) status_changed = true;
        }
    }
    CHECK(status_changed);
    psp_ui_clear_chrome_font();
    font_set_destroy(&fonts);
    CHECK(budget.current == 0 && budget_categories_reconcile(&budget));
    return true;
}

static unsigned subtitle_test_luma(uint16_t pixel)
{
    unsigned red = (unsigned) (pixel >> 11) & 31u;
    unsigned green = (unsigned) (pixel >> 5) & 63u;
    unsigned blue = (unsigned) pixel & 31u;
    return red * 2u + green + blue * 2u;
}

static bool test_media_subtitle_shadow_tracks_regular_glyphs(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t frame[WIDTH * HEIGHT];
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);
    FontSet fonts;
    CHECK(font_set_load(
        &fonts, &budget, TILEFINCH_TEST_PSP_SANS_FONT, NULL, NULL,
        TILEFINCH_TEST_PSP_SANS_BOLD_FONT, NULL, NULL, NULL,
        2u * 1024u * 1024u));
    const FontFace *regular = font_set_face(&fonts, FONT_SANS);
    const FontFace *bold = font_set_face_variant(
        &fonts, FONT_SANS, false, true);
    CHECK(regular != NULL && bold != NULL && regular != bold);
    psp_ui_set_chrome_fonts(regular, bold, 1u);

    const uint16_t background = 0x8410u;
    for (size_t at = 0; at < WIDTH * HEIGHT; at++) frame[at] = background;
    PspUiMediaState media;
    PspUiMediaPresentation presentation = {0};
    psp_ui_media_init(&media);
    psp_ui_media_set(
        &media, true, true, false, UINT64_C(1000000),
        UINT64_C(20000000), "Subtitle alignment");
    media.controls_visible = false;
    psp_ui_media_bind_presentation(&media, &presentation);
    psp_ui_media_set_subtitle_style(
        &media, BROWSER_SUBTITLE_SIZE_STANDARD,
        BROWSER_SUBTITLE_BACKGROUND_SHADOW);
    /* Repeated wide glyphs amplify any advance mismatch between the visible
       run and its shadow. The shipped bold face used to make the shadow's
       right edge walk several pixels beyond the intended one-pixel offset. */
    psp_ui_media_set_subtitle(&media, "WMWMWMWMWMWMWMWM");
    psp_ui_media_composite(&media, frame, WIDTH, HEIGHT, WIDTH);

    unsigned background_luma = subtitle_test_luma(background);
    int light_left = WIDTH, light_right = -1;
    int shadow_left = WIDTH, shadow_right = -1;
    for (int y = 210; y < HEIGHT; y++) {
        for (int x = 32; x < WIDTH - 32; x++) {
            unsigned luma = subtitle_test_luma(
                frame[(size_t) y * WIDTH + (size_t) x]);
            if (luma > background_luma) {
                if (x < light_left) light_left = x;
                if (x > light_right) light_right = x;
            } else if (luma < background_luma) {
                if (x < shadow_left) shadow_left = x;
                if (x > shadow_right) shadow_right = x;
            }
        }
    }
    CHECK(light_right >= light_left && shadow_right >= shadow_left
          && shadow_left >= light_left
          && shadow_right <= light_right + 1);

    psp_ui_clear_chrome_font();
    font_set_destroy(&fonts);
    CHECK(budget.current == 0 && budget_categories_reconcile(&budget));
    return true;
}

static bool test_startup_views_are_bounded_and_distinct(void)
{
    enum {
        WIDTH = 480, HEIGHT = 272, GUARD = 32,
        MARK_SIZE = 48, ENTRANCE_MARK_TOP = 100
    };
    static uint16_t guarded[GUARD + WIDTH * HEIGHT + GUARD];
    static uint16_t splash[WIDTH * HEIGHT];
    static uint16_t entrance[WIDTH * HEIGHT];
    for (size_t at = 0; at < sizeof(guarded) / sizeof(guarded[0]); at++)
        guarded[at] = 0x5aa5u;
    uint16_t *frame = guarded + GUARD;

    psp_ui_startup_composite(
        PSP_UI_STARTUP_SPLASH, "STARTING BROWSER", 80,
        frame, WIDTH, HEIGHT, WIDTH);
    memcpy(splash, frame, sizeof(splash));

    /* The fallback/diagnostic startup surface and the ordinary slot entrance
       use the exact same 48px mark. The stable launcher consumes the same
       primitive list, so all non-XMB boot surfaces share one logo geometry. */
    PspUiBootEntranceView entrance_view = {
        .frame = 0u,
        .branch_status = NULL
    };
    psp_ui_boot_entrance_composite(
        &entrance_view, NULL, entrance, WIDTH, HEIGHT, WIDTH);
    for (int y = 0; y < MARK_SIZE; y++) {
        CHECK(memcmp(
            &splash[(size_t) (54 + y) * WIDTH
                    + (WIDTH - MARK_SIZE) / 2],
            &entrance[(size_t) (ENTRANCE_MARK_TOP + y) * WIDTH
                      + (WIDTH - MARK_SIZE) / 2],
            MARK_SIZE * sizeof(uint16_t)) == 0);
    }
    psp_ui_startup_composite(
        PSP_UI_STARTUP_HOMEPAGE, "PREPARING HOME", 620,
        frame, WIDTH, HEIGHT, WIDTH);

    for (size_t at = 0; at < GUARD; at++) {
        CHECK(guarded[at] == 0x5aa5u);
        CHECK(guarded[GUARD + WIDTH * HEIGHT + at] == 0x5aa5u);
    }
    CHECK(memcmp(splash, frame, sizeof(splash)) != 0);
    /* Loading progress now sits under the shared URL bar, so both startup
       views intentionally share their top-left shell pixel. */
    CHECK(splash[40u * WIDTH] != frame[40u * WIDTH]);
    CHECK(frame[100u * WIDTH + 20u] != frame[113u * WIDTH + 20u]);
    return true;
}

static bool test_native_surfaces_own_the_panel(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    CHECK(!psp_ui_screen_is_native_surface(PSP_UI_SCREEN_PAGE)
          && !psp_ui_screen_is_native_surface(PSP_UI_SCREEN_MENU)
          && psp_ui_screen_is_native_surface(PSP_UI_SCREEN_HOME)
          && psp_ui_screen_is_native_surface(PSP_UI_SCREEN_COLLECTIONS));

    psp_ui_show_home(&ui);
    CHECK(ui.screen == PSP_UI_SCREEN_HOME
          && ui.base_screen == PSP_UI_SCREEN_HOME);

    PspUiInput input = {.analog_x = 128, .analog_y = 128};
    input.pressed = PSP_UI_BUTTON_PAGE_UP;
    PspUiIntent quick = psp_ui_update(&ui, &input);
    CHECK(quick.action == PSP_UI_ACTION_OPEN_ADDRESS && quick.quick_search == QUICK_SEARCH_PROVIDER);
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    quick = psp_ui_update(&ui, &input);
    CHECK(quick.action == PSP_UI_ACTION_OPEN_ADDRESS && quick.quick_search == QUICK_SEARCH_WIKIPEDIA);
    ui.quick_right = QUICK_SEARCH_OFF;
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_NONE);
    input.pressed = PSP_UI_BUTTON_ADDRESS;
    quick = psp_ui_update(&ui, &input);
    CHECK(quick.action == PSP_UI_ACTION_OPEN_ADDRESS && !quick.quick_search);
    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_PAGE_UP;
    quick = psp_ui_update(&ui, &input);
    CHECK(quick.action == PSP_UI_ACTION_OPEN_ADDRESS && quick.quick_search == QUICK_SEARCH_PROVIDER
          && ui.screen == PSP_UI_SCREEN_HOME);
    /* Triangle retracts page chrome; there is no page chrome to retract on a
       native surface, so the surface must survive it. */
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_HOME);

    /* An overlay opened over a surface returns to the surface, never to a
       page the user was not looking at. */
    input.pressed = PSP_UI_BUTTON_MENU;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_MENU);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_HOME);

    /* Circle on HOME is a floor, not a back step. */
    input.pressed = PSP_UI_BUTTON_CANCEL;
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_HOME
          && intent.action == PSP_UI_ACTION_NONE
          && ui.toast_frames != 0);

    psp_ui_show_collections(&ui, PSP_UI_COLLECTION_BOOKMARKS);
    CHECK(ui.screen == PSP_UI_SCREEN_COLLECTIONS
          && ui.collections_section == PSP_UI_COLLECTION_BOOKMARKS
          && ui.collections_selection == 0);
    /* Changing sections must not overwrite the surface that opened the
       library. */
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_COLLECTIONS
          && ui.collections_section == PSP_UI_COLLECTION_HISTORY);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_HOME
          && ui.base_screen == PSP_UI_SCREEN_HOME);

    psp_ui_leave_native_surface(&ui);
    psp_ui_show_collections(&ui, PSP_UI_COLLECTION_BOOKMARKS);
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE
          && ui.base_screen == PSP_UI_SCREEN_PAGE);

    /* A refresh that shrinks a view can never leave focus past its end. */
    PspUiCollectionsView view = {
        .section = PSP_UI_COLLECTION_HISTORY,
        .count = 2,
        .rows = {{"a", "a.example", "", false},
                 {"b", "b.example", "", false}}
    };
    psp_ui_show_collections(&ui, PSP_UI_COLLECTION_HISTORY);
    psp_ui_set_collections(&ui, &view);
    ui.collections_selection = 1;
    view.count = 1;
    psp_ui_set_collections(&ui, &view);
    CHECK(ui.collections_selection == 0);

    PspUiHomeView home = {.tile_count = 3, .continue_count = 1};
    psp_ui_show_home(&ui);
    psp_ui_set_home(&ui, &home);
    ui.home_selection = 3;
    home.tile_count = 1;
    home.continue_count = 0;
    psp_ui_set_home(&ui, &home);
    CHECK(ui.home_selection == 0);

    psp_ui_leave_native_surface(&ui);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE
          && ui.base_screen == PSP_UI_SCREEN_PAGE);
    return true;
}

static PspUiHomeView home_fixture(uint8_t tiles, uint8_t entries)
{
    PspUiHomeView home = {.tile_count = tiles, .continue_count = entries};
    for (uint8_t at = 0; at < tiles && at < PSP_UI_HOME_TILE_LIMIT; at++)
        snprintf(home.tiles[at].label, sizeof(home.tiles[at].label),
                 "TILE %u", (unsigned) at);
    for (uint8_t at = 0; at < entries && at < PSP_UI_HOME_CONTINUE_LIMIT;
         at++)
        snprintf(home.continues[at].label,
                 sizeof(home.continues[at].label), "ROW %u", (unsigned) at);
    return home;
}

static bool test_home_traversal_and_activation(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiHomeView home = home_fixture(6, 3);
    psp_ui_show_home(&ui);
    psp_ui_set_home(&ui, &home);
    PspUiInput input = {.analog_x = 128, .analog_y = 128};

    /* Rows wrap inside themselves; columns are preserved down the grid. */
    input.pressed = PSP_UI_BUTTON_LEFT;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.home_selection == 2);
    input.pressed = PSP_UI_BUTTON_RIGHT;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.home_selection == 0);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.home_selection == 3);
    /* Below the last tile row is the CONTINUE list, not a wrap. */
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.home_selection == 6);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.home_selection == 8);
    /* Past the last row the surface wraps to its first tile. */
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.home_selection == 0);
    /* Up from the first tile row reaches the end of the list. */
    input.pressed = PSP_UI_BUTTON_UP;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.home_selection == 8);
    input.pressed = PSP_UI_BUTTON_UP;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.home_selection == 7);

    ui.home_selection = 4;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_HOME_ACTIVATE
          && intent.list_index == 4
          && ui.screen == PSP_UI_SCREEN_HOME);

    /* A grid that does not fill its last row still wraps within that row. */
    PspUiHomeView ragged = home_fixture(4, 0);
    psp_ui_set_home(&ui, &ragged);
    ui.home_selection = 3;
    input.pressed = PSP_UI_BUTTON_RIGHT;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.home_selection == 3);
    input.pressed = PSP_UI_BUTTON_UP;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.home_selection == 0);

    /* An empty surface never activates anything. */
    PspUiHomeView empty = home_fixture(0, 0);
    psp_ui_set_home(&ui, &empty);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_NONE);
    return true;
}

static bool test_implicit_cursor_handoff(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiHomeView home = home_fixture(6, 2);
    psp_ui_show_home(&ui);
    psp_ui_set_home(&ui, &home);
    ui.home_selection = 0;

    /* Analog past the dead zone fades the cursor in and moves it. */
    PspUiInput input = {.analog_x = 255, .analog_y = 255, .elapsed_ms = 16};
    for (int at = 0; at < 40; at++) (void) psp_ui_update(&ui, &input);
    CHECK(ui.cursor_visible
          && ui.cursor_x_milli / 1000 > 240
          && ui.cursor_y_milli / 1000 > 136);

    /* The d-pad press is spent handing the cursor's position to focus: the
       selection snaps to the nearest row and does not also step. */
    input.analog_x = 128;
    input.analog_y = 128;
    input.pressed = PSP_UI_BUTTON_UP;
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(!ui.cursor_visible
          && intent.action == PSP_UI_ACTION_NONE
          && ui.home_selection != 0);
    uint8_t snapped = ui.home_selection;
    /* The next press moves normally. */
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.home_selection != snapped);

    /* On a page the same press becomes a focus-at request carrying the
       cursor position, not a directional move. */
    PspUiState page;
    psp_ui_init(&page);
    PspUiInput drift = {.analog_x = 255, .analog_y = 255, .elapsed_ms = 16};
    for (int at = 0; at < 10; at++) (void) psp_ui_update(&page, &drift);
    CHECK(page.cursor_visible);
    int expected_x = page.cursor_x_milli / 1000;
    int expected_y = page.cursor_y_milli / 1000;
    drift.analog_x = 128;
    drift.analog_y = 128;
    drift.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&page, &drift);
    CHECK(intent.action == PSP_UI_ACTION_FOCUS_AT
          && intent.pointer_x == expected_x
          && intent.pointer_y == expected_y
          && !page.cursor_visible
          && !psp_ui_intent_has_predispatch_visual(&intent));
    intent = psp_ui_update(&page, &drift);
    CHECK(intent.action == PSP_UI_ACTION_FOCUS_LEFT);

    /* With the cursor option off there is nothing to hand over. */
    psp_ui_init(&page);
    page.analog_cursor_enabled = false;
    drift.pressed = PSP_UI_BUTTON_LEFT;
    intent = psp_ui_update(&page, &drift);
    CHECK(intent.action == PSP_UI_ACTION_FOCUS_LEFT);
    return true;
}

static bool test_collections_sections_and_deletes(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    static PspUiCollectionsView view;
    memset(&view, 0, sizeof(view));
    view.section = PSP_UI_COLLECTION_OFFLINE;
    view.count = 12;
    view.empty_message = "NOTHING SAVED YET";
    for (size_t at = 0; at < view.count; at++) {
        view.rows[at].title = "Saved item";
        view.rows[at].detail = "example.org";
        view.rows[at].deletable = at != 5;
    }
    psp_ui_show_collections(&ui, PSP_UI_COLLECTION_OFFLINE);
    psp_ui_set_collections(&ui, &view);
    PspUiInput input = {.analog_x = 128, .analog_y = 128};

    /* The window follows the selection and never runs past the list. */
    for (int at = 0; at < 8; at++) {
        input.pressed = PSP_UI_BUTTON_DOWN;
        (void) psp_ui_update(&ui, &input);
    }
    CHECK(ui.collections_selection == 8
          && ui.collections_first_row == 3);
    input.pressed = PSP_UI_BUTTON_UP;
    for (int at = 0; at < 9; at++) (void) psp_ui_update(&ui, &input);
    CHECK(ui.collections_selection == 11
          && ui.collections_first_row == 6);

    /* L and R switch section and say so, because the rows behind a section
       belong to the frontend and have to be refreshed with it. */
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(ui.collections_section == PSP_UI_COLLECTION_BOOKMARKS
          && intent.action == PSP_UI_ACTION_SHOW_BOOKMARKS
          && ui.collections_selection == 0
          && ui.collections_first_row == 0);
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.collections_section == PSP_UI_COLLECTION_HISTORY
          && intent.action == PSP_UI_ACTION_SHOW_HISTORY);
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.collections_section == PSP_UI_COLLECTION_DOWNLOADS
          && intent.action == PSP_UI_ACTION_SHOW_DOWNLOADS);
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.collections_section == PSP_UI_COLLECTION_SCREENSHOTS
          && intent.action == PSP_UI_ACTION_SHOW_SCREENSHOTS);
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.collections_section == PSP_UI_COLLECTION_SAVED
          && intent.action == PSP_UI_ACTION_SHOW_OFFLINE);
    input.pressed = PSP_UI_BUTTON_PAGE_UP;
    intent = psp_ui_update(&ui, &input);
    CHECK(ui.collections_section == PSP_UI_COLLECTION_SCREENSHOTS);

    psp_ui_set_collections(&ui, &view);
    ui.collections_selection = 2;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_COLLECTION_ACTIVATE
          && intent.list_index == 2
          && ui.collections_delete_confirmation == UINT8_C(0x80));

    /* Deleting costs two deliberate presses on the same row. */
    input.pressed = PSP_UI_BUTTON_RELOAD;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_NONE
          && ui.collections_delete_confirmation == 3);
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_COLLECTION_DELETE
          && intent.list_index == 2
          && ui.collections_delete_confirmation == 0);

    /* Moving away, or Circle, abandons a pending confirmation instead of
       carrying it to a row the user did not arm. */
    input.pressed = PSP_UI_BUTTON_RELOAD;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.collections_delete_confirmation == 3);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.collections_delete_confirmation == 0);
    input.pressed = PSP_UI_BUTTON_RELOAD;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.collections_delete_confirmation == 4);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.collections_delete_confirmation == 0
          && ui.screen == PSP_UI_SCREEN_COLLECTIONS);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_PAGE);

    /* The builder replaces the same view in place on each download tick. */
    psp_ui_show_collections(&ui, PSP_UI_COLLECTION_DOWNLOADS);
    view.section = PSP_UI_COLLECTION_DOWNLOADS;
    view.rows[0].offline_id = 10;
    psp_ui_set_collections(&ui, &view);
    input.pressed = PSP_UI_BUTTON_RELOAD;
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_NONE);
    uint32_t armed_id = psp_ui_collections_armed_offline_id(&ui);
    CHECK(armed_id == 10);
    view.rows[0].progress_per_mille = 500;
    view.rows[0].detail = "New download status";
    psp_ui_refresh_collections(&ui, &view, armed_id);
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_COLLECTION_DELETE);
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_NONE);
    armed_id = psp_ui_collections_armed_offline_id(&ui);
    view.rows[0].offline_id = 11;
    psp_ui_refresh_collections(&ui, &view, armed_id);
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_NONE
          && psp_ui_collections_armed_offline_id(&ui) == 11);

    /* History has no stable item ID; rebuilding discards its confirmation
       without reading a row pointer from the previous profile snapshot. */
    psp_ui_show_collections(&ui, PSP_UI_COLLECTION_HISTORY);
    view.section = PSP_UI_COLLECTION_HISTORY;
    psp_ui_set_collections(&ui, &view);
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_NONE);
    armed_id = psp_ui_collections_armed_offline_id(&ui);
    CHECK(armed_id == 0);
    view.rows[0].detail = "https://example.test/replacement";
    psp_ui_refresh_collections(&ui, &view, armed_id);
    CHECK(psp_ui_update(&ui, &input).action == PSP_UI_ACTION_NONE);

    /* A row that cannot be deleted says so rather than arming a confirm. */
    psp_ui_show_collections(&ui, PSP_UI_COLLECTION_OFFLINE);
    view.section = PSP_UI_COLLECTION_OFFLINE;
    psp_ui_set_collections(&ui, &view);
    ui.collections_selection = 5;
    input.pressed = PSP_UI_BUTTON_RELOAD;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_NONE
          && ui.collections_delete_confirmation == 0
          && ui.toast_frames != 0);

    /* An empty section activates and deletes nothing, and still switches. */
    static PspUiCollectionsView empty;
    memset(&empty, 0, sizeof(empty));
    empty.empty_message = "NO BOOKMARKS YET";
    psp_ui_set_collections(&ui, &empty);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_NONE);
    input.pressed = PSP_UI_BUTTON_RELOAD;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_NONE);
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.action == PSP_UI_ACTION_SHOW_BOOKMARKS);

    uint16_t frame[64] = {0};
    psp_ui_composite(&ui, frame, 8, 8, 8);
    return true;
}

static bool test_native_motion_budget(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiHomeView home = home_fixture(3, 1);
    psp_ui_show_home(&ui);
    psp_ui_set_home(&ui, &home);

    /* Opening a surface spends the panel-slide budget and lands exactly on
       the static layout, never past it. */
    CHECK(ui.overlay_animation_frames == PSP_THEME_MOTION_PANEL_FRAMES);
    CHECK(psp_ui_motion_pending(&ui));
    PspUiInput input = {.analog_x = 128, .analog_y = 128, .elapsed_ms = 16};
    for (int at = 0; at < PSP_THEME_MOTION_PANEL_FRAMES; at++)
        (void) psp_ui_update(&ui, &input);
    CHECK(ui.overlay_animation_frames == 0);
    CHECK(!psp_ui_motion_pending(&ui));

    psp_ui_show_status(&ui, "SAVED", 60);
    CHECK(ui.toast_entry_frames == PSP_THEME_MOTION_TOAST_FRAMES);
    CHECK(psp_ui_motion_pending(&ui));
    for (int at = 0; at < PSP_THEME_MOTION_TOAST_FRAMES; at++)
        (void) psp_ui_update(&ui, &input);
    CHECK(ui.toast_entry_frames == 0);
    CHECK(!psp_ui_motion_pending(&ui));

    /*
     * Focus settle is a fixed, bounded budget, and it is spent on pixels:
     * the frame while it runs must differ from the frame after it ends, or
     * the counter would be describing motion that does not happen.
     */
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t settling[WIDTH * HEIGHT];
    static uint16_t settled[WIDTH * HEIGHT];
    input.pressed = PSP_UI_BUTTON_RIGHT;
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.focus_settle_frames == PSP_THEME_MOTION_FOCUS_FRAMES);
    CHECK(psp_ui_motion_pending(&ui));
    psp_ui_composite(&ui, settling, WIDTH, HEIGHT, WIDTH);
    input.pressed = 0;
    for (int at = 0; at < PSP_THEME_MOTION_FOCUS_FRAMES; at++)
        (void) psp_ui_update(&ui, &input);
    CHECK(ui.focus_settle_frames == 0);
    CHECK(!psp_ui_motion_pending(&ui));
    psp_ui_composite(&ui, settled, WIDTH, HEIGHT, WIDTH);
    CHECK(memcmp(settling, settled, sizeof(settling)) != 0);

    /* Idle time alone does not dirty HOME now that ambient CPU animation is
       absent. */
    input.pressed = 0;
    input.elapsed_ms = 60;
    PspUiIntent idle_intent = psp_ui_update(&ui, &input);
    CHECK(!idle_intent.visual_changed);
    return true;
}

/*
 * The overlay's declared regions, and the 32-bit path that trusts them.
 *
 * During fullscreen video the panel scans out 8888 so the decoder's bytes
 * reach it unconverted, and the player's chrome -- which is 16-bit code --
 * reaches that buffer by round-tripping only the regions it touches. If the
 * declaration and the composite ever disagree, the consequence is silent:
 * either unrelated picture pixels are needlessly quantized, or chrome drawn
 * into scratch is never copied to the 32-bit scanout.
 *
 * So the declaration is not trusted, it is measured: composite into a poisoned
 * surface and require that every pixel which moved lies inside a declared
 * region. Every state the overlay has is swept, because the panel and the
 * preview change the regions.
 */
static bool media_overlay_regions_cover_every_written_pixel(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    int width, int height, const char *label)
{
    static uint16_t surface[512 * 272];
    const uint16_t poison = 0x1234u;
    for (int at = 0; at < width * height; at++) surface[at] = poison;
    psp_ui_media_composite_with_preview(
        media, preview, surface, width, height, width);
    PspUiOverlayRegion regions[PSP_UI_MEDIA_OVERLAY_REGION_LIMIT];
    size_t count = psp_ui_media_overlay_regions(
        media, preview, width, height, regions,
        PSP_UI_MEDIA_OVERLAY_REGION_LIMIT);
    for (size_t region = 0; region < count; region++) {
        const PspUiOverlayRegion *bounds = &regions[region];
        CHECK(bounds->left >= 0 && bounds->right <= width);
        CHECK(bounds->top >= 0 && bounds->bottom <= height);
        CHECK(bounds->left < bounds->right && bounds->top < bounds->bottom);
        for (size_t before = 0; before < region; before++) {
            const PspUiOverlayRegion *other = &regions[before];
            bool separate = bounds->right <= other->left
                || other->right <= bounds->left
                || bounds->bottom <= other->top
                || other->bottom <= bounds->top;
            CHECK(separate);
        }
    }
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            bool declared = false;
            for (size_t region = 0; region < count; region++) {
                const PspUiOverlayRegion *bounds = &regions[region];
                if (x >= bounds->left && x < bounds->right
                    && y >= bounds->top && y < bounds->bottom) {
                    declared = true;
                    break;
                }
            }
            if (declared) continue;
            if (surface[(size_t) y * width + x] != poison) {
                fprintf(stderr,
                        "FAIL %s: row %d column %d written outside the "
                        "declared regions\n", label, y, x);
                return false;
            }
        }
    }
    return true;
}

static bool test_media_overlay_regions_and_the_32_bit_wrapper(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    PspUiMediaState media;
    psp_ui_media_init(&media);
    /* An invisible or control-free player draws nothing, so it declares
       nothing and the wrapper must not touch the picture at all. */
    PspUiOverlayRegion initial_regions[PSP_UI_MEDIA_OVERLAY_REGION_LIMIT];
    CHECK(psp_ui_media_overlay_regions(
        &media, NULL, WIDTH, HEIGHT, initial_regions,
        PSP_UI_MEDIA_OVERLAY_REGION_LIMIT) == 0);
    psp_ui_media_set(&media, true, true, false,
                     UINT64_C(5000000), UINT64_C(20000000), "Example video");
    media.controls_visible = false;
    CHECK(!psp_ui_media_overlay_paints(&media));
    CHECK(psp_ui_media_overlay_regions(
        &media, NULL, WIDTH, HEIGHT, initial_regions,
        PSP_UI_MEDIA_OVERLAY_REGION_LIMIT) == 0);
    psp_ui_media_set_buffering(&media, true, UINT64_C(9000000));
    CHECK(!media.controls_visible && psp_ui_media_overlay_paints(&media)
          && media_overlay_regions_cover_every_written_pixel(
                 &media, NULL, WIDTH, HEIGHT, "buffering-pill-only"));
    psp_ui_media_set_buffering(&media, false, UINT64_C(9000000));
    CHECK(!psp_ui_media_overlay_paints(&media));
    CHECK(psp_ui_media_overlay_regions(
        &media, NULL, WIDTH, HEIGHT, initial_regions,
        PSP_UI_MEDIA_OVERLAY_REGION_LIMIT) == 0);

    psp_ui_media_show_controls(&media);
    CHECK(media_overlay_regions_cover_every_written_pixel(
        &media, NULL, WIDTH, HEIGHT, "playing"));
    psp_ui_media_set(&media, true, false, false,
                     UINT64_C(5000000), UINT64_C(20000000), "Example video");
    psp_ui_media_show_controls(&media);
    CHECK(media_overlay_regions_cover_every_written_pixel(
        &media, NULL, WIDTH, HEIGHT, "paused"));
    psp_ui_media_set_buffering(&media, true, UINT64_C(9000000));
    CHECK(media_overlay_regions_cover_every_written_pixel(
        &media, NULL, WIDTH, HEIGHT, "buffering"));
    psp_ui_media_set_buffering(&media, false, UINT64_C(9000000));

    static uint16_t preview[128 * 72];
    for (size_t at = 0; at < sizeof(preview) / sizeof(preview[0]); at++)
        preview[at] = 0x07e0u;
    PspUiMediaPreview preview_view = {
        .pixels = preview, .width = 128, .height = 72, .stride = 128
    };
    psp_ui_media_set_seek_preview(&media, UINT64_C(10000000));
    CHECK(media_overlay_regions_cover_every_written_pixel(
        &media, &preview_view, WIDTH, HEIGHT, "seek-preview"));
    psp_ui_media_cancel_seek_preview(&media);

    psp_ui_media_set_resolving(&media, "Example video");
    psp_ui_media_set_resolving_progress(&media, "Opening video", 400u);
    CHECK(media_overlay_regions_cover_every_written_pixel(
        &media, NULL, WIDTH, HEIGHT, "resolving"));
    psp_ui_media_set_error(&media, "VIDEO OPEN TIMED OUT IN video-demux");
    CHECK(media_overlay_regions_cover_every_written_pixel(
        &media, NULL, WIDTH, HEIGHT, "failed"));
    media.retry_unavailable = true;
    CHECK(media_overlay_regions_cover_every_written_pixel(
        &media, NULL, WIDTH, HEIGHT, "failed-quarantined"));
    media.retry_unavailable = false;

    /*
     * And the wrapper itself: the picture outside the regions keeps the
     * decoder's own bytes, the chrome inside them lands, and a colour that
     * survives the narrowing survives the whole trip. Full-scale channels are
     * chosen deliberately -- they are what the replicate-low-bits widening
     * exists to preserve.
     */
    psp_ui_media_set(&media, true, true, false,
                     UINT64_C(5000000), UINT64_C(20000000), "Example video");
    psp_ui_media_show_controls(&media);
    PspUiMediaPresentation presentation = {0};
    psp_ui_media_bind_presentation(&media, &presentation);
    psp_ui_media_set_subtitle(&media, "A synthetic caption");
    media.controls_visible = false;
    CHECK(psp_ui_media_overlay_paints(&media));
    media.controls_visible = true;
    psp_ui_media_set_subtitle_style(
        &media, BROWSER_SUBTITLE_SIZE_STANDARD,
        BROWSER_SUBTITLE_BACKGROUND_BOX);
    CHECK(media_overlay_regions_cover_every_written_pixel(
        &media, NULL, WIDTH, HEIGHT, "subtitle-box"));
    size_t subtitle_regions = psp_ui_media_overlay_regions(
        &media, NULL, WIDTH, HEIGHT, initial_regions,
        PSP_UI_MEDIA_OVERLAY_REGION_LIMIT);
    bool subtitle_box_found = false;
    for (size_t at = 0; at < subtitle_regions; at++) {
        if (initial_regions[at].left == 38
            && initial_regions[at].top == 152
            && initial_regions[at].right == 442
            && initial_regions[at].bottom == 202) {
            subtitle_box_found = true;
            CHECK(!initial_regions[at].needs_backdrop);
        }
    }
    CHECK(subtitle_box_found);
    psp_ui_media_set_subtitle(
        &media,
        "This deliberately long subtitle wraps across two stable lines "
        "without hiding the final words from the viewer");
    CHECK(media_overlay_regions_cover_every_written_pixel(
        &media, NULL, WIDTH, HEIGHT, "subtitle-box-two-lines"));
    subtitle_regions = psp_ui_media_overlay_regions(
        &media, NULL, WIDTH, HEIGHT, initial_regions,
        PSP_UI_MEDIA_OVERLAY_REGION_LIMIT);
    subtitle_box_found = false;
    for (size_t at = 0; at < subtitle_regions; at++) {
        if (initial_regions[at].left == 38
            && initial_regions[at].top == 152
            && initial_regions[at].right == 442
            && initial_regions[at].bottom == 202) {
            subtitle_box_found = true;
            CHECK(!initial_regions[at].needs_backdrop);
        }
    }
    CHECK(subtitle_box_found);
    psp_ui_media_set_subtitle_style(
        &media, BROWSER_SUBTITLE_SIZE_SMALL,
        BROWSER_SUBTITLE_BACKGROUND_SHADOW);
    CHECK(media_overlay_regions_cover_every_written_pixel(
        &media, NULL, WIDTH, HEIGHT, "subtitle-shadow"));
    psp_ui_media_set_subtitle(&media, NULL);
    presentation.track_menu_open = true;
    presentation.audio_track_count = 2;
    snprintf(presentation.audio_tracks[0].label,
             sizeof(presentation.audio_tracks[0].label), "Original");
    snprintf(presentation.audio_tracks[1].label,
             sizeof(presentation.audio_tracks[1].label), "English");
    CHECK(media_overlay_regions_cover_every_written_pixel(
        &media, NULL, WIDTH, HEIGHT, "track-menu"));
    size_t track_menu_regions = psp_ui_media_overlay_regions(
        &media, NULL, WIDTH, HEIGHT, initial_regions,
        PSP_UI_MEDIA_OVERLAY_REGION_LIMIT);
    bool menu_imported = false;
    size_t menu_imported_pixels = 0u;
    for (size_t at = 0; at < track_menu_regions; at++) {
        if (initial_regions[at].needs_backdrop) {
            menu_imported_pixels += (size_t) (
                initial_regions[at].right - initial_regions[at].left)
                * (size_t) (
                    initial_regions[at].bottom - initial_regions[at].top);
        }
        if (initial_regions[at].left == WIDTH / 2 - 176
            && initial_regions[at].top == 48
            && initial_regions[at].right == WIDTH / 2 + 176
            && initial_regions[at].bottom == 224)
            menu_imported = initial_regions[at].needs_backdrop;
    }
    CHECK(!menu_imported && menu_imported_pixels == 0u);
    CHECK(psp_ui_media_overlay_regions_without_track_menu(
              &media, NULL, WIDTH, HEIGHT, initial_regions,
              PSP_UI_MEDIA_OVERLAY_REGION_LIMIT) == 0u);

    /* The retained compact menu is pixel-identical to the ordinary draw,
       reuses its raster over a changing picture, and invalidates on a visible
       selection change. */
    static uint32_t expected_menu_frame[WIDTH * HEIGHT];
    static uint32_t cached_menu_frame[WIDTH * HEIGHT];
    static uint16_t expected_menu_scratch[WIDTH * HEIGHT];
    static uint16_t cached_menu_scratch[WIDTH * HEIGHT];
    static uint16_t menu_cache_pixels[
        PSP_UI_MEDIA_TRACK_MENU_WIDTH * PSP_UI_MEDIA_TRACK_MENU_HEIGHT];
    PspUiMediaTrackMenuCache menu_cache = {0};
    menu_blit_calls = 0u;
    menu_blit_source_changes = 0u;
    menu_blit_valid = true;
    psp_ui_theme_select(BROWSER_CHROME_THEME_FINCH);
    for (size_t at = 0; at < WIDTH * HEIGHT; at++) {
        expected_menu_frame[at] = UINT32_C(0xff3050d0);
        cached_menu_frame[at] = UINT32_C(0xff3050d0);
    }
    psp_ui_media_composite_8888(
        &media, NULL, expected_menu_frame,
        WIDTH, HEIGHT, WIDTH, expected_menu_scratch);
    psp_ui_media_composite_8888_cached(
        &media, NULL, cached_menu_frame,
        WIDTH, HEIGHT, WIDTH, cached_menu_scratch,
        menu_cache_pixels,
        sizeof(menu_cache_pixels) / sizeof(menu_cache_pixels[0]),
        7u, &menu_cache, test_menu_blit, NULL);
    CHECK(menu_cache.valid
          && menu_blit_valid && menu_blit_calls == 1u
          && menu_blit_source_changes == 1u
          && memcmp(expected_menu_frame, cached_menu_frame,
                    sizeof(expected_menu_frame)) == 0);

    /* A new video picture reuses the already-rasterized source. The device
       callback uses this fact to avoid a 124 KiB cache writeback per frame. */
    for (size_t at = 0; at < WIDTH * HEIGHT; at++) {
        expected_menu_frame[at] = UINT32_C(0xff804020);
        cached_menu_frame[at] = UINT32_C(0xff804020);
    }
    psp_ui_media_composite_8888(
        &media, NULL, expected_menu_frame,
        WIDTH, HEIGHT, WIDTH, expected_menu_scratch);
    psp_ui_media_composite_8888_cached(
        &media, NULL, cached_menu_frame,
        WIDTH, HEIGHT, WIDTH, cached_menu_scratch,
        menu_cache_pixels,
        sizeof(menu_cache_pixels) / sizeof(menu_cache_pixels[0]),
        7u, &menu_cache, test_menu_blit, NULL);
    CHECK(menu_blit_calls == 2u && menu_blit_source_changes == 1u
          && memcmp(expected_menu_frame, cached_menu_frame,
                    sizeof(expected_menu_frame)) == 0);

    presentation.track_menu_selection = 1u;
    for (size_t at = 0; at < WIDTH * HEIGHT; at++) {
        expected_menu_frame[at] = UINT32_C(0xffd06020);
        cached_menu_frame[at] = UINT32_C(0xffd06020);
    }
    psp_ui_media_composite_8888(
        &media, NULL, expected_menu_frame,
        WIDTH, HEIGHT, WIDTH, expected_menu_scratch);
    psp_ui_media_composite_8888_cached(
        &media, NULL, cached_menu_frame,
        WIDTH, HEIGHT, WIDTH, cached_menu_scratch,
        menu_cache_pixels,
        sizeof(menu_cache_pixels) / sizeof(menu_cache_pixels[0]),
        7u, &menu_cache, test_menu_blit, NULL);
    CHECK(memcmp(expected_menu_frame, cached_menu_frame,
                 sizeof(expected_menu_frame)) == 0);

    uint32_t midnight_signature = menu_cache.signature;
    psp_ui_theme_select(BROWSER_CHROME_THEME_LIGHT);
    for (size_t at = 0; at < WIDTH * HEIGHT; at++)
        cached_menu_frame[at] = UINT32_C(0xff3050d0);
    psp_ui_media_composite_8888_cached(
        &media, NULL, cached_menu_frame,
        WIDTH, HEIGHT, WIDTH, cached_menu_scratch,
        menu_cache_pixels,
        sizeof(menu_cache_pixels) / sizeof(menu_cache_pixels[0]),
        7u, &menu_cache, test_menu_blit, NULL);
    CHECK(menu_cache.signature != midnight_signature);
    psp_ui_theme_select(BROWSER_CHROME_THEME_FINCH);

    /* A glyph-pack change replaces the glyphs the menu's labels were drawn
       with, so the retained menu repaints (review 1021b F2). */
    psp_ui_media_composite_8888_cached(
        &media, NULL, cached_menu_frame,
        WIDTH, HEIGHT, WIDTH, cached_menu_scratch,
        menu_cache_pixels,
        sizeof(menu_cache_pixels) / sizeof(menu_cache_pixels[0]),
        7u, &menu_cache, test_menu_blit, NULL);
    uint32_t unpacked_signature = menu_cache.signature;
    unsigned unpacked_changes = menu_blit_source_changes;
    Budget pack_budget;
    budget_init(&pack_budget, 256u * 1024u);
    TilefinchGlyphProvider *provider = tilefinch_glyph_provider_create(&pack_budget);
    CHECK(provider != NULL && font_optional_glyph_provider_install(provider));
    PspUiState pack_ui;
    psp_ui_init(&pack_ui);
    psp_ui_composite(&pack_ui, expected_menu_scratch, WIDTH, HEIGHT, WIDTH);
    psp_ui_media_composite_8888_cached(
        &media, NULL, cached_menu_frame,
        WIDTH, HEIGHT, WIDTH, cached_menu_scratch,
        menu_cache_pixels,
        sizeof(menu_cache_pixels) / sizeof(menu_cache_pixels[0]),
        7u, &menu_cache, test_menu_blit, NULL);
    CHECK(menu_cache.signature != unpacked_signature
          && menu_blit_source_changes == unpacked_changes + 1u);
    CHECK(font_optional_glyph_provider_uninstall(provider));
    tilefinch_glyph_provider_destroy(provider);
    psp_ui_composite(&pack_ui, expected_menu_scratch, WIDTH, HEIGHT, WIDTH);
    CHECK(pack_budget.current == 0);

    presentation.track_menu_open = false;
    static uint32_t video[512 * 272];
    static uint16_t scratch[512 * 272];
    const uint32_t picture = UINT32_C(0xff0000ff);
    for (int at = 0; at < WIDTH * HEIGHT; at++) video[at] = picture;
    memset(scratch, 0, sizeof(scratch));
    psp_ui_media_composite_8888(
        &media, NULL, video, WIDTH, HEIGHT, WIDTH, scratch);
    PspUiOverlayRegion regions[PSP_UI_MEDIA_OVERLAY_REGION_LIMIT];
    size_t count = psp_ui_media_overlay_regions(
        &media, NULL, WIDTH, HEIGHT, regions,
        PSP_UI_MEDIA_OVERLAY_REGION_LIMIT);
    CHECK(count != 0);
    size_t imported_pixels = 0u;
    size_t exported_pixels = 0u;
    for (size_t region = 0; region < count; region++) {
        size_t area = (size_t) (regions[region].right - regions[region].left)
            * (size_t) (regions[region].bottom - regions[region].top);
        exported_pixels += area;
        if (regions[region].needs_backdrop) imported_pixels += area;
    }
    /* At 480x272 the old row-band bridge imported and exported 75,840
       pixels. The exact bridge needs a backdrop only for the 50x38 badge;
       title and footer are opaque and are exported without importing video. */
    CHECK(imported_pixels == 50u * 38u);
    CHECK(exported_pixels
          == 50u * 38u + (size_t) WIDTH * (42u + 62u));
    bool overlay_landed = false;
    for (int y = 0; y < HEIGHT; y++) {
        for (int x = 0; x < WIDTH; x++) {
            bool declared = false;
            for (size_t region = 0; region < count; region++) {
                if (x >= regions[region].left
                    && x < regions[region].right
                    && y >= regions[region].top
                    && y < regions[region].bottom) {
                    declared = true;
                    break;
                }
            }
            uint32_t pixel = video[(size_t) y * WIDTH + x];
            if (!declared) {
                /* Untouched, byte for byte. */
                CHECK(pixel == picture);
            } else if (pixel != picture) {
                overlay_landed = true;
            }
        }
    }
    CHECK(overlay_landed);
    /* A saturated channel round-trips to itself, so the video read through a
       translucent bar is not darkened by the conversion. */
    CHECK((video[(size_t) (HEIGHT / 2 - 1) * WIDTH + 4] & 0x00ffffffu)
          == (picture & 0x00ffffffu));
    /*
     * The transport frame behind the controls changes at video cadence. The
     * bottom chrome itself must not: letting that picture bleed through a
     * quantized 565 overlay made static glyph edges and the scrubber shimmer
     * on the physical panel. Compare the actual 8888 bridge output over two
     * maximally different decoded frames.
     */
    enum {
        CONTROL_HEIGHT = 62,
        TITLE_HEIGHT = 42,
        BADGE_WIDTH = 50,
        BADGE_HEIGHT = 38,
        BADGE_RADIUS = 12
    };
    static uint32_t stable_bottom[WIDTH * CONTROL_HEIGHT];
    static uint32_t stable_title[WIDTH * TITLE_HEIGHT];
    static uint32_t stable_badge[BADGE_WIDTH * BADGE_HEIGHT];
    for (int y = 0; y < TITLE_HEIGHT; y++) {
        memcpy(stable_title + (size_t) y * WIDTH,
               video + (size_t) y * WIDTH,
               WIDTH * sizeof(*video));
    }
    for (int y = 0; y < BADGE_HEIGHT; y++) {
        memcpy(stable_badge + (size_t) y * BADGE_WIDTH,
               video
                   + (size_t) (HEIGHT / 2 - BADGE_HEIGHT / 2 + y) * WIDTH
                   + WIDTH / 2 - BADGE_WIDTH / 2,
               BADGE_WIDTH * sizeof(*video));
    }
    for (int y = HEIGHT - CONTROL_HEIGHT; y < HEIGHT; y++) {
        memcpy(stable_bottom + (size_t) (y - (HEIGHT - CONTROL_HEIGHT)) * WIDTH,
               video + (size_t) y * WIDTH,
               WIDTH * sizeof(*video));
    }
    const uint32_t other_picture = UINT32_C(0xff00ff00);
    for (int at = 0; at < WIDTH * HEIGHT; at++) video[at] = other_picture;
    psp_ui_media_composite_8888(
        &media, NULL, video, WIDTH, HEIGHT, WIDTH, scratch);
    for (int y = 0; y < TITLE_HEIGHT; y++) {
        CHECK(memcmp(stable_title + (size_t) y * WIDTH,
                     video + (size_t) y * WIDTH,
                     WIDTH * sizeof(*video)) == 0);
    }
    /* The rounded badge does not own the pixels outside its silhouette. Its
       authored interior stays byte-identical over radically different
       decoded pictures. Only the partially covered pixels in the four outer
       corner arcs may follow the picture; resolving those samples against a
       fixed dark matte produces the aliased halo visible on hardware. */
    size_t destination_edge_pixels = 0;
    for (int y = 0; y < BADGE_HEIGHT; y++) {
        const uint32_t *saved = stable_badge + (size_t) y * BADGE_WIDTH;
        const uint32_t *current = video
            + (size_t) (HEIGHT / 2 - BADGE_HEIGHT / 2 + y) * WIDTH
            + WIDTH / 2 - BADGE_WIDTH / 2;
        for (int x = 0; x < BADGE_WIDTH; x++) {
            bool first_painted = saved[x] != picture;
            bool second_painted = current[x] != other_picture;
            if (!first_painted && !second_painted) {
                continue;
            } else if (saved[x] != current[x]) {
                bool corner_column =
                    x < BADGE_RADIUS || x >= BADGE_WIDTH - BADGE_RADIUS;
                bool corner_row =
                    y < BADGE_RADIUS || y >= BADGE_HEIGHT - BADGE_RADIUS;
                CHECK(corner_column && corner_row);
                destination_edge_pixels++;
            } else {
                CHECK(saved[x] == current[x]);
            }
        }
    }
    CHECK(destination_edge_pixels != 0u);
    for (int y = HEIGHT - CONTROL_HEIGHT; y < HEIGHT; y++) {
        CHECK(memcmp(
                  stable_bottom
                      + (size_t) (y - (HEIGHT - CONTROL_HEIGHT)) * WIDTH,
                  video + (size_t) y * WIDTH,
                  WIDTH * sizeof(*video)) == 0);
    }
    /* The cooperative seek supervisor freezes the accepted video frame and
       repaints only this opaque band. That acknowledgement must neither
       touch the picture above it nor produce a different control surface. */
    for (int at = 0; at < WIDTH * HEIGHT; at++) video[at] = picture;
    psp_ui_media_composite_controls_8888(
        &media, video, WIDTH, HEIGHT, WIDTH, scratch);
    for (int y = 0; y < HEIGHT - CONTROL_HEIGHT; y++) {
        for (int x = 0; x < WIDTH; x++)
            CHECK(video[(size_t) y * WIDTH + x] == picture);
    }
    for (int y = HEIGHT - CONTROL_HEIGHT; y < HEIGHT; y++) {
        CHECK(memcmp(
                  stable_bottom
                      + (size_t) (y - (HEIGHT - CONTROL_HEIGHT)) * WIDTH,
                  video + (size_t) y * WIDTH,
                  WIDTH * sizeof(*video)) == 0);
    }
    /* Nothing is written without a scratch surface to compose into. */
    for (int at = 0; at < WIDTH * HEIGHT; at++) video[at] = picture;
    psp_ui_media_composite_8888(
        &media, NULL, video, WIDTH, HEIGHT, WIDTH, NULL);
    for (int at = 0; at < WIDTH * HEIGHT; at++) CHECK(video[at] == picture);
    return true;
}

/* Audio-only media: a listening view that keeps its controls, paints the
   whole screen (no blank picture area) as one declared region, and carries
   its station text only while it is audio-only. */
static bool test_media_audio_listening_view(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    PspUiMediaState media;
    static PspUiMediaPresentation presentation;
    psp_ui_media_init(&media);
    psp_ui_media_bind_presentation(&media, &presentation);
    psp_ui_media_set(&media, true, true, false, UINT64_C(95000000), 0,
                     "DEEP FM");
    media.live = true;
    psp_ui_media_set_audio(&media, true, "Dance", "141.94.96.97:8888", true,
                           false);
    CHECK(media.audio_only && !media.reconnecting && media.controls_visible);
    CHECK(strcmp(presentation.audio_detail, "Dance") == 0
          && strcmp(presentation.audio_source, "141.94.96.97:8888") == 0
          && presentation.audio_unencrypted);
    CHECK(psp_ui_media_state_bytes() <= 288);
    /* Nothing to uncover, so the controls never time out. */
    for (unsigned at = 0; at < 100u; at++) psp_ui_media_tick(&media, 1000u);
    CHECK(media.controls_visible && psp_ui_media_overlay_paints(&media));
    PspUiOverlayRegion regions[PSP_UI_MEDIA_OVERLAY_REGION_LIMIT];
    CHECK(psp_ui_media_overlay_regions(&media, NULL, WIDTH, HEIGHT, regions,
              PSP_UI_MEDIA_OVERLAY_REGION_LIMIT) == 1u);
    CHECK(regions[0].left == 0 && regions[0].top == 0
          && regions[0].right == WIDTH && regions[0].bottom == HEIGHT
          && !regions[0].needs_backdrop);
    /* Every pixel is the view's own: the stale picture underneath never
       shows through, whatever the state. */
    static uint16_t frame[WIDTH * HEIGHT];
    const uint16_t poison = 0xf81fu;
    for (unsigned lane = 0; lane < 6u; lane++) {
        psp_ui_media_set(&media, true, lane != 1u, false,
                         UINT64_C(95000000),
                         lane == 3u ? UINT64_C(215000000) : 0, "DEEP FM");
        media.live = lane != 3u;
        psp_ui_media_set_audio(&media, true, "Dance", "141.94.96.97:8888",
                               true, lane == 2u);
        CHECK(media.reconnecting == (lane == 2u));
        if (lane == 4u) {
            psp_ui_media_set_resolving(&media, "DEEP FM");
            psp_ui_media_set_resolving_progress(&media, "Loading...", 300u);
        }
        if (lane == 5u)
            psp_ui_media_set_error_reason(&media, "AUDIO DIDN'T START",
                                          "NO PACKETS");
        for (size_t at = 0; at < WIDTH * HEIGHT; at++) frame[at] = poison;
        psp_ui_media_composite(&media, frame, WIDTH, HEIGHT, WIDTH);
        for (size_t at = 0; at < WIDTH * HEIGHT; at++)
            CHECK(frame[at] != poison);
        CHECK(media_overlay_regions_cover_every_written_pixel(
            &media, NULL, WIDTH, HEIGHT, "audio"));
    }
    /* Video again: the station text and the always-on controls go. */
    psp_ui_media_set(&media, true, true, false, 0, UINT64_C(20000000),
                     "Example video");
    psp_ui_media_set_audio(&media, false, "Dance", "a.example", true, true);
    CHECK(!media.audio_only && !media.reconnecting);
    CHECK(presentation.audio_detail[0] == '\0'
          && presentation.audio_source[0] == '\0'
          && !presentation.audio_unencrypted);
    for (unsigned at = 0; at < 100u; at++) psp_ui_media_tick(&media, 1000u);
    CHECK(!media.controls_visible);
    return true;
}

static bool test_media_buffering_transition_frames_are_stable(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint32_t video[WIDTH * HEIGHT];
    static uint32_t stable_pill[96 * 16];
    static uint16_t scratch[WIDTH * HEIGHT];
    PspUiMediaState media;
    psp_ui_media_init(&media);
    psp_ui_media_set(&media, true, true, false,
                     UINT64_C(5000000), UINT64_C(20000000), "Example video");
    media.controls_visible = false;

    const uint32_t frames[] = {
        UINT32_C(0xff1010f0), UINT32_C(0xff20e020),
        UINT32_C(0xffe03030), UINT32_C(0xffd0d010)
    };
    /* The off frame is a true pass-through: ending a short refill must not
       leave a stale badge or briefly reveal the full control bar. */
    for (size_t at = 0; at < sizeof(video) / sizeof(video[0]); at++)
        video[at] = frames[0];
    psp_ui_media_set_buffering(&media, false, UINT64_C(9000000));
    psp_ui_media_composite_8888(
        &media, NULL, video, WIDTH, HEIGHT, WIDTH, scratch);
    CHECK(!media.controls_visible);
    for (size_t at = 0; at < sizeof(video) / sizeof(video[0]); at++)
        CHECK(video[at] == frames[0]);

    /* Capture two consecutive buffering frames over maximally different
       pictures. The opaque interior is chrome, not translucent video, and
       the bottom player controls remain absent byte-for-byte. */
    for (unsigned frame = 1; frame <= 2; frame++) {
        for (size_t at = 0; at < sizeof(video) / sizeof(video[0]); at++)
            video[at] = frames[frame];
        psp_ui_media_set_buffering(&media, true, UINT64_C(9000000));
        psp_ui_media_composite_8888(
            &media, NULL, video, WIDTH, HEIGHT, WIDTH, scratch);
        CHECK(!media.controls_visible);
        for (int y = HEIGHT - 62; y < HEIGHT; y++) {
            for (int x = 0; x < WIDTH; x++)
                CHECK(video[(size_t) y * WIDTH + x] == frames[frame]);
        }
        for (int y = 0; y < 16; y++) {
            const uint32_t *source = video
                + (size_t) (HEIGHT / 2 - 8 + y) * WIDTH
                + WIDTH / 2 - 48;
            uint32_t *saved = stable_pill + (size_t) y * 96u;
            if (frame == 1)
                memcpy(saved, source, 96u * sizeof(*saved));
            else
                CHECK(memcmp(saved, source, 96u * sizeof(*saved)) == 0);
        }
    }

    /* A second true->false transition catches stale dirty-band state rather
       than validating only the first opening of the badge. */
    for (size_t at = 0; at < sizeof(video) / sizeof(video[0]); at++)
        video[at] = frames[3];
    psp_ui_media_set_buffering(&media, false, UINT64_C(9000000));
    psp_ui_media_composite_8888(
        &media, NULL, video, WIDTH, HEIGHT, WIDTH, scratch);
    CHECK(!media.controls_visible);
    for (size_t at = 0; at < sizeof(video) / sizeof(video[0]); at++)
        CHECK(video[at] == frames[3]);
    return true;
}

/*
 * A generated-caption boundary is a presentation sequence, not only a text
 * lookup.  Exercise it over alternating moving-picture buffers: immediately
 * after a cue ends, the fixed opaque caption ground must not disappear for a
 * single short transition and then return with the next cue. Short gaps are
 * bridged completely; genuinely long pauses are blank from their beginning.
 */
static bool test_media_subtitle_transition_ground_is_stable(void)
{
    enum { WIDTH = 480, HEIGHT = 272, SAMPLE_X = 40, SAMPLE_Y = 210 };
    static const unsigned char vtt[] =
        "WEBVTT\n\n"
        "00:00:02.800 --> 00:00:04.000\n"
        "First cue\n\n"
        "00:00:05.000 --> 00:00:06.000\n"
        "Second cue\n\n";
    Budget budget;
    budget_init(&budget, 64u * 1024u);
    WebVttDocument *document = youtube_subtitles_parse_vtt(
        &budget, vtt, sizeof(vtt) - 1u);
    CHECK(document != NULL);

    PspUiMediaState media;
    PspUiMediaPresentation presentation = {0};
    psp_ui_media_init(&media);
    psp_ui_media_set(&media, true, true, false,
                     UINT64_C(3900000), UINT64_C(20000000), "Captions");
    psp_ui_media_bind_presentation(&media, &presentation);
    psp_ui_media_set_subtitle_style(
        &media, BROWSER_SUBTITLE_SIZE_STANDARD,
        BROWSER_SUBTITLE_BACKGROUND_BOX);
    media.controls_visible = false;

    static uint32_t video[2][WIDTH * HEIGHT];
    static uint16_t scratch[WIDTH * HEIGHT];
    const uint32_t pictures[] = {
        UINT32_C(0xff3050d0), UINT32_C(0xffd06020),
        UINT32_C(0xff20b050), UINT32_C(0xff8040c0)
    };
    const uint64_t times[] = {
        UINT64_C(3900000), UINT64_C(4200000),
        UINT64_C(4700000), UINT64_C(5100000)
    };
    size_t cursor = 0u;
    uint32_t stable_ground = 0u;
    for (size_t frame = 0; frame < 4u; frame++) {
        uint32_t *surface = video[frame & 1u];
        for (size_t at = 0; at < WIDTH * HEIGHT; at++)
            surface[at] = pictures[frame];
        const char *text = webvtt_text_at(
            document, times[frame], &cursor);
        psp_ui_media_set_subtitle(&media, text);
        psp_ui_media_composite_8888(
            &media, NULL, surface, WIDTH, HEIGHT, WIDTH, scratch);
        uint32_t ground = surface[(size_t) SAMPLE_Y * WIDTH + SAMPLE_X];
        if (frame == 0u) {
            stable_ground = ground;
            CHECK(ground != pictures[frame]);
        } else {
            CHECK(ground == stable_ground);
        }
    }
    webvtt_destroy(document);
    CHECK(budget.current == 0u);
    return true;
}

static bool test_media_timeline_churn_is_bounded(void)
{
    PspUiMediaState media;
    psp_ui_media_init(&media);
    psp_ui_media_set(
        &media, true, true, false,
        UINT64_C(100000000), UINT64_C(432000000), "Timeline");
    CHECK(media.timeline_visual_pixel == 100u);

    /* The displayed knob retains a one-pixel dead band while authoritative
       playback time continues to advance normally. */
    psp_ui_media_set(
        &media, true, true, false,
        UINT64_C(101000000), UINT64_C(432000000), "Timeline");
    CHECK(media.current_time_us == UINT64_C(101000000)
          && media.timeline_visual_pixel == 100u);
    psp_ui_media_set(
        &media, true, true, false,
        UINT64_C(102000000), UINT64_C(432000000), "Timeline");
    CHECK(media.timeline_visual_pixel == 102u);

    psp_ui_media_set_seek_preview(&media, UINT64_C(103000000));
    CHECK(media.seek_preview_time_us == UINT64_C(103000000)
          && media.timeline_visual_pixel == 102u);
    psp_ui_media_set_seek_preview(&media, UINT64_C(104000000));
    CHECK(media.timeline_visual_pixel == 104u);
    psp_ui_media_cancel_seek_preview(&media);
    CHECK(media.timeline_visual_pixel == 102u);

    /* Buffered progress publishes at most twice per second. A backwards move
       remains immediate because it represents invalidated transport state. */
    psp_ui_media_set_buffering(&media, false, UINT64_C(100000000));
    CHECK(media.buffered_visual_pixel == 100u);
    psp_ui_media_set_buffering(&media, false, UINT64_C(200000000));
    psp_ui_media_tick(&media, 499u);
    CHECK(media.buffered_visual_pixel == 100u);
    psp_ui_media_tick(&media, 1u);
    CHECK(media.buffered_visual_pixel == 200u);
    psp_ui_media_set_buffering(&media, false, UINT64_C(50000000));
    CHECK(media.buffered_visual_pixel == 50u);
    return true;
}

static bool test_media_subtitle_box_has_hard_opaque_edges(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t frame[WIDTH * HEIGHT];
    const uint16_t moving_picture = UINT16_C(0x2a55);
    for (size_t at = 0; at < WIDTH * HEIGHT; at++)
        frame[at] = moving_picture;

    PspUiMediaState media;
    PspUiMediaPresentation presentation = {0};
    psp_ui_media_init(&media);
    psp_ui_media_set(&media, true, true, false,
                     UINT64_C(5000000), UINT64_C(20000000), "Captions");
    psp_ui_media_bind_presentation(&media, &presentation);
    psp_ui_media_set_subtitle_style(
        &media, BROWSER_SUBTITLE_SIZE_STANDARD,
        BROWSER_SUBTITLE_BACKGROUND_BOX);
    psp_ui_media_set_subtitle(&media, "Hard-edged caption ground");
    media.controls_visible = false;
    psp_ui_media_composite(&media, frame, WIDTH, HEIGHT, WIDTH);

    /* The standard hidden-controls box is exactly [38,442) x [204,254).
       Its corners are fully opaque and the immediately adjacent pixels are
       untouched video; no rounded or antialiased fringe can oscillate. */
    CHECK(frame[204u * WIDTH + 38u] != moving_picture);
    CHECK(frame[253u * WIDTH + 441u] != moving_picture);
    CHECK(frame[204u * WIDTH + 37u] == moving_picture);
    CHECK(frame[204u * WIDTH + 442u] == moving_picture);
    CHECK(frame[203u * WIDTH + 38u] == moving_picture);
    CHECK(frame[254u * WIDTH + 38u] == moving_picture);
    return true;
}

/*
 * A pair of flat colours catches ordinary alpha blending, but decoded video
 * is spatially noisy and changes underneath different glyph pixels every
 * frame.  Sweep a short deterministic motion sequence and require the two
 * opaque control bands to remain byte-identical.  This is the host analogue
 * of watching the player chrome for shimmer on the physical LCD.
 */
static bool test_media_chrome_is_stable_across_motion_sequence(void)
{
    enum {
        WIDTH = 480,
        HEIGHT = 272,
        TITLE_HEIGHT = 42,
        CONTROL_HEIGHT = 62,
        FRAMES = 24
    };
    static uint32_t video[WIDTH * HEIGHT];
    static uint16_t scratch[WIDTH * HEIGHT];
    static uint32_t title[WIDTH * TITLE_HEIGHT];
    static uint32_t controls[WIDTH * CONTROL_HEIGHT];
    PspUiMediaState media;
    psp_ui_media_init(&media);
    psp_ui_media_set(&media, true, true, false,
                     UINT64_C(5000000), UINT64_C(20000000),
                     "Motion stability");
    psp_ui_media_show_controls(&media);

    for (unsigned frame = 0; frame < FRAMES; frame++) {
        for (int y = 0; y < HEIGHT; y++) {
            for (int x = 0; x < WIDTH; x++) {
                unsigned red = (unsigned) (x * 13 + y * 3 + frame * 47);
                unsigned green = (unsigned) (x * 5 + y * 17 + frame * 29);
                unsigned blue = (unsigned) (x * 19 + y * 7 + frame * 61);
                video[(size_t) y * WIDTH + x] = UINT32_C(0xff000000)
                    | (red & 0xffu) << 16
                    | (green & 0xffu) << 8
                    | (blue & 0xffu);
            }
        }
        psp_ui_media_composite_8888(
            &media, NULL, video, WIDTH, HEIGHT, WIDTH, scratch);
        if (frame == 0) {
            memcpy(title, video, sizeof(title));
            memcpy(controls,
                   video + (size_t) (HEIGHT - CONTROL_HEIGHT) * WIDTH,
                   sizeof(controls));
        } else {
            CHECK(memcmp(title, video, sizeof(title)) == 0);
            CHECK(memcmp(
                controls,
                video + (size_t) (HEIGHT - CONTROL_HEIGHT) * WIDTH,
                sizeof(controls)) == 0);
        }
    }
    return true;
}

/*
 * Priming may already own a decoded frame while the first displayed picture
 * is crossing the startup boundary.  The UI is still in its resolving mode
 * for that frame, then becomes Playing on the next one.  If resolving leaves
 * the control rows transparent, motion is visible across the bottom for one
 * frame before the opaque bar replaces it -- the startup-only shimmer seen on
 * the physical panel.  Keep the ground independent of both decoded pictures,
 * and require the quiet margins to survive the transition into Playing.
 */
static bool test_media_first_frame_transition_keeps_bottom_ground_stable(void)
{
    enum {
        WIDTH = 480,
        HEIGHT = 272,
        CONTROL_HEIGHT = 62,
        QUIET_MARGIN = 16
    };
    static uint32_t video[WIDTH * HEIGHT];
    static uint16_t scratch[WIDTH * HEIGHT];
    static uint32_t resolving_bottom[WIDTH * CONTROL_HEIGHT];
    PspUiMediaState media;
    psp_ui_media_init(&media);
    psp_ui_media_set_resolving(&media, "Startup transition");
    psp_ui_media_set_resolving_progress(&media, "Loading...", 920u);
    PspMediaUiProjection priming = {
        .mode = PSP_MEDIA_UI_PRIMING,
        .visible = true,
        .controls_enabled = true,
        .play_pause_enabled = true,
        .show_progress = true,
        .playing = true
    };
    psp_ui_media_apply_projection(&media, &priming);
    psp_ui_media_tick(&media, 10000u);
    CHECK(media.resolving && media.controls_visible);

    const uint32_t pictures[] = {
        UINT32_C(0xff1010f0), UINT32_C(0xff20e020),
        UINT32_C(0xffe03030)
    };
    for (unsigned frame = 0; frame < 2u; frame++) {
        for (size_t at = 0; at < sizeof(video) / sizeof(video[0]); at++)
            video[at] = pictures[frame];
        psp_ui_media_composite_8888(
            &media, NULL, video, WIDTH, HEIGHT, WIDTH, scratch);
        const uint32_t *bottom =
            video + (size_t) (HEIGHT - CONTROL_HEIGHT) * WIDTH;
        if (frame == 0)
            memcpy(resolving_bottom, bottom, sizeof(resolving_bottom));
        else
            CHECK(memcmp(resolving_bottom, bottom,
                         sizeof(resolving_bottom)) == 0);
    }

    /* The cooperative presenter can acknowledge input by repainting only
       the footer rows of the frozen 32-bit front frame.  It must preserve
       the same startup ground rather than narrowing exposed video. */
    for (size_t at = 0; at < sizeof(video) / sizeof(video[0]); at++)
        video[at] = pictures[2];
    psp_ui_media_composite_controls_8888(
        &media, video, WIDTH, HEIGHT, WIDTH, scratch);
    CHECK(memcmp(
              resolving_bottom,
              video + (size_t) (HEIGHT - CONTROL_HEIGHT) * WIDTH,
              sizeof(resolving_bottom)) == 0);

    psp_ui_media_set(&media, true, true, false,
                     UINT64_C(0), UINT64_C(120000000),
                     "Startup transition");
    for (size_t at = 0; at < sizeof(video) / sizeof(video[0]); at++)
        video[at] = pictures[2];
    psp_ui_media_composite_8888(
        &media, NULL, video, WIDTH, HEIGHT, WIDTH, scratch);
    const uint32_t *playing_bottom =
        video + (size_t) (HEIGHT - CONTROL_HEIGHT) * WIDTH;
    for (int y = 0; y < CONTROL_HEIGHT; y++) {
        CHECK(memcmp(resolving_bottom + (size_t) y * WIDTH,
                     playing_bottom + (size_t) y * WIDTH,
                     QUIET_MARGIN * sizeof(*playing_bottom)) == 0);
        CHECK(memcmp(
                  resolving_bottom + (size_t) y * WIDTH
                      + WIDTH - QUIET_MARGIN,
                  playing_bottom + (size_t) y * WIDTH
                      + WIDTH - QUIET_MARGIN,
                  QUIET_MARGIN * sizeof(*playing_bottom)) == 0);
    }
    return true;
}

/*
 * A committed seek is invoked work, but it is not a new media open. The
 * frozen scrubber is useful state and must remain the exact surface Playing
 * will inherit. Treating SEEKING as generic resolving used to erase the
 * footer rows during every cooperative work slice, then restore them at the
 * first post-seek frame; the physical LCD showed that transition as a noisy
 * shimmer across the bottom edge.
 */
static bool test_media_committed_seek_keeps_timeline_stable(void)
{
    enum { WIDTH = 480, HEIGHT = 272, CONTROL_HEIGHT = 62 };
    static uint32_t video[WIDTH * HEIGHT];
    static uint16_t scratch[WIDTH * HEIGHT];
    static uint32_t seeking_bottom[WIDTH * CONTROL_HEIGHT];
    PspUiMediaState media;
    psp_ui_media_init(&media);
    psp_ui_media_set(
        &media, true, true, false,
        UINT64_C(60000000), UINT64_C(120000000), "Seek stability");
    psp_ui_media_show_controls(&media);
    psp_ui_media_set_seek_preview(&media, UINT64_C(90000000));
    PspUiMediaIntent commit_intent = psp_ui_media_update(
        &media, &(PspUiInput) {.pressed = PSP_UI_BUTTON_CONFIRM});
    CHECK(commit_intent.action == PSP_UI_MEDIA_ACTION_SEEK
          && media.seek_preview_active
          && media.timeline_visual_pixel == 324u);
    psp_ui_media_commit_seek(&media, commit_intent.seek_time_us);
    CHECK(!media.seek_preview_active
          && media.current_time_us == UINT64_C(90000000)
          && media.timeline_visual_pixel == 324u);
    PspMediaUiProjection seeking = {
        .mode = PSP_MEDIA_UI_SEEKING,
        .visible = true,
        .controls_enabled = true,
        .play_pause_enabled = true,
        .seek_enabled = true,
        .show_progress = true,
        .playing = true
    };
    psp_ui_media_apply_projection(&media, &seeking);
    CHECK(media.resolving && media.seek_in_progress
          && media.timeline_visual_pixel == 324u
          && strcmp(media.status, "Seeking...") == 0);

    for (size_t at = 0; at < sizeof(video) / sizeof(video[0]); at++)
        video[at] = UINT32_C(0xff2070e0);
    psp_ui_media_composite_8888(
        &media, NULL, video, WIDTH, HEIGHT, WIDTH, scratch);
    memcpy(
        seeking_bottom,
        video + (size_t) (HEIGHT - CONTROL_HEIGHT) * WIDTH,
        sizeof(seeking_bottom));

    /* A second supervisor repaint over a different frozen buffer must be
       byte-identical, including the progress segment at the left. */
    for (size_t at = 0; at < sizeof(video) / sizeof(video[0]); at++)
        video[at] = UINT32_C(0xffe06020);
    psp_ui_media_composite_controls_8888(
        &media, video, WIDTH, HEIGHT, WIDTH, scratch);
    CHECK(memcmp(
              seeking_bottom,
              video + (size_t) (HEIGHT - CONTROL_HEIGHT) * WIDTH,
              sizeof(seeking_bottom)) == 0);

    PspMediaUiProjection priming = {
        .mode = PSP_MEDIA_UI_PRIMING,
        .visible = true,
        .controls_enabled = true,
        .play_pause_enabled = true,
        .show_progress = true,
        .playing = true
    };
    psp_ui_media_apply_projection(&media, &priming);
    CHECK(media.resolving && media.seek_in_progress
          && media.timeline_visual_pixel == 324u
          && strcmp(media.status, "Buffering after seek") == 0);
    for (size_t at = 0; at < sizeof(video) / sizeof(video[0]); at++)
        video[at] = UINT32_C(0xff9020e0);
    psp_ui_media_composite_8888(
        &media, NULL, video, WIDTH, HEIGHT, WIDTH, scratch);
    CHECK(memcmp(
              seeking_bottom,
              video + (size_t) (HEIGHT - CONTROL_HEIGHT) * WIDTH,
              sizeof(seeking_bottom)) == 0);

    PspMediaUiProjection playing = {
        .mode = PSP_MEDIA_UI_PLAYING,
        .visible = true,
        .controls_enabled = true,
        .play_pause_enabled = true,
        .seek_enabled = true,
        .playing = true
    };
    psp_ui_media_apply_projection(&media, &playing);
    CHECK(!media.resolving && !media.seek_in_progress
          && media.timeline_visual_pixel == 324u);
    for (size_t at = 0; at < sizeof(video) / sizeof(video[0]); at++)
        video[at] = UINT32_C(0xff20d060);
    psp_ui_media_composite_8888(
        &media, NULL, video, WIDTH, HEIGHT, WIDTH, scratch);
    CHECK(memcmp(
              seeking_bottom,
              video + (size_t) (HEIGHT - CONTROL_HEIGHT) * WIDTH,
              sizeof(seeking_bottom)) == 0);
    return true;
}

/* Media title glyphs the chrome faces cannot serve come from the title
   face; they are retained, so presenting the same title again allocates
   nothing, and changing the title face drops them. */
static bool test_media_title_glyphs_are_retained(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint32_t video[WIDTH * HEIGHT];
    static uint16_t scratch[WIDTH * HEIGHT];
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);
    FontSet fonts;
    CHECK(font_set_load(
        &fonts, &budget, TILEFINCH_TEST_SANS_FONT, NULL, NULL, NULL, NULL,
        NULL, NULL, 1024u * 1024u));
    /* No chrome faces bound: every title glyph takes the title face. */
    psp_ui_clear_chrome_font();
    PspUiMediaState media;
    PspUiMediaPresentation presentation = {0};
    psp_ui_media_init(&media);
    psp_ui_media_bind_presentation(&media, &presentation);
    psp_ui_media_set_title_font(&media, font_set_face(&fonts, FONT_SANS));
    psp_ui_media_set(&media, true, true, false, UINT64_C(5000000),
                     UINT64_C(20000000), "Retained title glyphs");
    psp_ui_media_show_controls(&media);
    size_t before_glyphs = budget.current;
    psp_ui_media_composite_8888(
        &media, NULL, video, WIDTH, HEIGHT, WIDTH, scratch);
    size_t after_first = budget.allocation_count;
    CHECK(budget.current > before_glyphs);
    psp_ui_media_composite_8888(
        &media, NULL, video, WIDTH, HEIGHT, WIDTH, scratch);
    CHECK(budget.allocation_count == after_first);
    psp_ui_media_set_title_font(&media, NULL);
    CHECK(budget.current == before_glyphs);
    psp_ui_clear_chrome_font();
    font_set_destroy(&fonts);
    return true;
}

static bool test_status_sentence_case_keeps_acronyms(void)
{
    static const struct { const char *in, *out; } cases[] = {
        { "RAM STORAGE SAVED AT EXIT", "RAM storage saved at exit" },
        { "PRESS X TO CHECK FOR UPDATES", "Press X to check for updates" },
        { "GAME BUTTONS - O IS PRIMARY", "Game buttons - O is primary" },
        { "ENTER A PUBLIC HTTPS URL", "Enter a public HTTPS URL" },
        { "WI-FI SIGN-IN  O CANCEL", "Wi-Fi sign-in  O cancel" },
        { "L/R SECTION   O BACK", "L/R section   O back" },
        { "TLS TICKET SAVING ON", "TLS ticket saving on" },
        { "A PAGE IS LOADING", "A page is loading" },
        { "LOGGING ON - TILEFINCH/DATA", "Logging on - tilefinch/data" },
        { "Already Sentence Case", "Already Sentence Case" },
        /* Translated all-caps statuses: an accented capital continues its
           word and is lowercased with it, never splitting the word. */
        { "ÉCHEC DU TÉLÉCHARGEMENT - RÉESSAYEZ",
          "Échec du téléchargement - réessayez" },
        { "TRANSFERÊNCIA DO IDIOMA CANCELADA", "Transferência do idioma cancelada" },
        { "À JOUR ŒUVRE Ÿ ĹÁ", "À jour œuvre ÿ ĺá" },
        { "GRÖSSE ändern", "GRÖSSE ändern" },
        /* Other scripts keep their bytes; Latin acronyms keep their case. */
        { "ОШИБКА QR СТРАНИЦЫ PAGE", "ОШИБКА QR СТРАНИЦЫ page" },
    };
    for (size_t at = 0; at < sizeof(cases) / sizeof(cases[0]); at++) {
        char text[96];
        snprintf(text, sizeof(text), "%s", cases[at].in);
        psp_ui_status_sentence_case(text);
        if (strcmp(text, cases[at].out) != 0) {
            fprintf(stderr, "sentence case: \"%s\" -> \"%s\"\n",
                    cases[at].in, text);
            return false;
        }
    }
    return true;
}

/* A pump that re-asserts its status every frame must let the toast settle:
   the entry motion plays once, and the toast stays up while re-asserted. */
static bool test_kept_status_settles(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_keep_status(&ui, "SAVING VIDEO  O PAUSE", 120);
    CHECK(ui.toast_entry_frames != 0 && ui.toast_frames == 120);
    PspUiInput idle = { .analog_x = 128, .analog_y = 128, .elapsed_ms = 16 };
    for (unsigned frame = 0; frame < 30; frame++) {
        psp_ui_keep_status(&ui, "SAVING VIDEO  O PAUSE", 120);
        (void) psp_ui_update(&ui, &idle);
    }
    CHECK(ui.toast_entry_frames == 0 && ui.toast_frames > 60);
    /* New text still announces itself. */
    psp_ui_keep_status(&ui, "DOWNLOAD PAUSED", 120);
    CHECK(ui.toast_entry_frames != 0
          && strcmp(ui.status, "DOWNLOAD PAUSED") == 0);
    return true;
}

/* The bot-wall notice over a page that paints nothing is renewed only while
   it is still the toast on screen: the AWS WAF silent challenge on imdb.com
   left a white page once the 480-frame notice ran out. Renewal never
   replays the entry motion, never brings back a notice that ran out, and
   never displaces another status. */
static bool test_site_blocked_notice_kept_only_while_shown(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    CHECK(!psp_ui_keep_site_blocked_status(&ui, "imdb.com", 480));
    CHECK(ui.toast_frames == 0);
    CHECK(psp_ui_show_site_blocked_status(&ui, "imdb.com", 480));
    ui.toast_entry_frames = 0;
    ui.toast_frames = 12;
    CHECK(psp_ui_keep_site_blocked_status(&ui, "imdb.com", 480));
    CHECK(ui.toast_frames == 480 && ui.toast_entry_frames == 0
          && strncmp(ui.status, "imdb.com blocked Tilefinch", 26) == 0);
    /* Another site's notice is not this one. */
    ui.toast_frames = 12;
    CHECK(!psp_ui_keep_site_blocked_status(&ui, "etsy.com", 480));
    CHECK(ui.toast_frames == 12);
    psp_ui_show_status(&ui, "PAGE SCRIPTS STOPPED: NOT ENOUGH MEMORY", 360);
    CHECK(!psp_ui_keep_site_blocked_status(&ui, "imdb.com", 480));
    CHECK(strncmp(ui.status, "PAGE SCRIPTS", 12) == 0
          && ui.toast_frames == 360);
    CHECK(psp_ui_show_site_blocked_status(&ui, "imdb.com", 480));
    ui.toast_frames = 0;
    CHECK(!psp_ui_keep_site_blocked_status(&ui, "imdb.com", 480));
    CHECK(ui.toast_frames == 0);
    return true;
}

/* A media open's toast is retired when the open ends. While the player is
   visible psp_ui_update does not run, so its 600 frames never counted down:
   the device logged status="OPENING VIDEO  O CANCEL" at every mark of a
   playback journey and the page showed it again after the player closed.
   Dismissal is exact: a different toast raised since stands. */
static bool test_media_open_status_dismissed_at_scope_end(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiInput idle = { .analog_x = 128, .analog_y = 128, .elapsed_ms = 16 };
    psp_ui_show_status(&ui, "OPENING VIDEO  O CANCEL", 600);
    for (unsigned frame = 0; frame < 4; frame++)
        (void) psp_ui_update(&ui, &idle);
    /* The player now owns input; nothing ticks the page toast. */
    CHECK(ui.toast_frames > 500);
    psp_ui_dismiss_status(&ui, "OPENING VIDEO  O CANCEL");
    CHECK(ui.toast_frames == 0 && ui.status[0] == '\0');
    psp_ui_show_status(&ui, "VIDEO OPEN STOPPED", 180);
    psp_ui_dismiss_status(&ui, "OPENING VIDEO  O CANCEL");
    CHECK(ui.toast_frames == 180
          && strcmp(ui.status, "VIDEO OPEN STOPPED") == 0);
    psp_ui_dismiss_status(&ui, NULL);
    psp_ui_dismiss_status(NULL, "VIDEO OPEN STOPPED");
    CHECK(ui.toast_frames == 180);
    return true;
}

/* The load preview's reading hint: it takes the place of the load's own
   announcement, settles while the browser loop keeps it (each frame), never
   displaces another toast (it waits for it), and is retired exactly when
   the hint ends; a toast raised since stands. */
static bool test_preview_hint_toast(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiInput idle = { .analog_x = 128, .analog_y = 128, .elapsed_ms = 16 };
    psp_ui_set_loading(&ui, true, -1);
    psp_ui_show_loading_status(&ui, 1u, 120);
    psp_ui_set_preview_hint(&ui, true);
    CHECK(strcmp(ui.status, "PREVIEW READY  R TO READ") == 0
          && ui.toast_entry_frames != 0 && ui.toast_frames == 600);
    for (unsigned frame = 0; frame < 30; frame++) {
        psp_ui_set_preview_hint(&ui, true);
        (void) psp_ui_update(&ui, &idle);
    }
    CHECK(ui.toast_entry_frames == 0 && ui.toast_frames > 590
          && strcmp(ui.status, "PREVIEW READY  R TO READ") == 0);
    psp_ui_set_preview_hint(&ui, false);
    CHECK(ui.toast_frames == 0 && ui.status[0] == '\0');
    /* Another toast stands while the hint is wanted, and the hint follows
       once it has gone. */
    psp_ui_show_status(&ui, "PAGE UPDATE - INPUT QUEUED", 2);
    psp_ui_set_preview_hint(&ui, true);
    CHECK(strcmp(ui.status, "PAGE UPDATE - INPUT QUEUED") == 0);
    for (unsigned frame = 0; frame < 3; frame++)
        (void) psp_ui_update(&ui, &idle);
    psp_ui_set_preview_hint(&ui, true);
    CHECK(strcmp(ui.status, "PREVIEW READY  R TO READ") == 0);
    /* Ending the hint leaves a toast raised since it. */
    psp_ui_show_status(&ui, "PAGE LOAD STOPPED", 180);
    psp_ui_set_preview_hint(&ui, false);
    CHECK(ui.toast_frames == 180
          && strcmp(ui.status, "PAGE LOAD STOPPED") == 0);
    psp_ui_set_preview_hint(NULL, true);
    return true;
}

/* A page load's status names its phase in one form, follows it in place
   (no new entry motion), comes back for a new phase while the load has no
   preview on screen, leaves other toasts alone, and ends with the load. */
static bool test_loading_status_follows_phase(void)
{
    enum { W = 480, H = 272 };
    static uint16_t original[W * H], changed[W * H];
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiInput idle = { .analog_x = 128, .analog_y = 128, .elapsed_ms = 16 };
    static const char *const texts[4] = {
        "CONNECTING  O CANCEL", "RECEIVING PAGE  O CANCEL",
        "RUNNING PAGE SCRIPTS  O CANCEL", "LOADING PAGE  O CANCEL"};
    for (unsigned phase = 0; phase < 4u; phase++)
        CHECK(strcmp(psp_ui_loading_status_text(phase), texts[phase]) == 0);
    CHECK(strcmp(psp_ui_loading_status_text(9u), texts[3]) == 0);
    psp_ui_set_page(&ui, "Results", "https://www.youtube.com/results", true);
    psp_ui_set_loading(&ui, true, -1);
    /* Prove each selected label is actually painted, on its own line, at
       the first presentation (before any loading or animation ticks). */
    psp_ui_show_video_details(&ui, "A", "A");
    memset(original, 0, sizeof(original));
    psp_ui_composite(&ui, original, W, H, W);
    unsigned end_of_title = 0;
    for (unsigned label = 0; label < 2u; label++) {
        psp_ui_show_video_details(&ui, label ? "A" : "W", label ? "W" : "A");
        memset(changed, 0, sizeof(changed));
        psp_ui_composite(&ui, changed, W, H, W);
        unsigned first = H, last = 0;
        for (unsigned y = 0; y < H; y++) {
            if (memcmp(original + y * W, changed + y * W, W * sizeof(*changed))) {
                if (first == H) first = y;
                last = y;
            }
        }
        CHECK(first < H && (label == 0u || first > end_of_title));
        end_of_title = last;
    }
    psp_ui_show_video_details(&ui,"O Cancel","Fixture channel");
    psp_ui_follow_loading_phase(&ui,1u,true);
    CHECK(ui.toast_kind == PSP_UI_TOAST_VIDEO_DETAILS && !strcmp(ui.status,"Video")
        && !strcmp(ui.video_details.title,"O Cancel") && !strcmp(ui.video_details.channel,"Fixture channel"));
    psp_ui_set_loading(&ui,false,0);
    CHECK(!ui.toast_frames && !ui.video_details.title[0] && !ui.video_details.channel[0]);
    psp_ui_set_loading(&ui, true, -1);
    psp_ui_show_loading_status(&ui, 0u, 120);
    CHECK(strcmp(ui.status, texts[0]) == 0 && ui.toast_entry_frames != 0);
    for (unsigned frame = 0; frame < 30; frame++)
        (void) psp_ui_update(&ui, &idle);
    CHECK(ui.toast_entry_frames == 0);
    psp_ui_follow_loading_phase(&ui, 0u, true);
    CHECK(strcmp(ui.status, texts[0]) == 0 && ui.toast_frames < 120);
    psp_ui_follow_loading_phase(&ui, 1u, true);
    CHECK(strcmp(ui.status, texts[1]) == 0 && ui.toast_entry_frames == 0
          && ui.toast_frames >= 120);
    /* Once it has timed out, the same phase does not bring it back... */
    for (unsigned frame = 0; frame < 200 && ui.toast_frames != 0; frame++)
        (void) psp_ui_update(&ui, &idle);
    CHECK(ui.toast_frames == 0);
    psp_ui_follow_loading_phase(&ui, 1u, true);
    CHECK(ui.toast_frames == 0);
    /* ...a new one does, unless the load's preview is on screen. */
    psp_ui_follow_loading_phase(&ui, 2u, false);
    CHECK(ui.toast_frames == 0);
    psp_ui_follow_loading_phase(&ui, 2u, true);
    CHECK(ui.toast_frames != 0 && strcmp(ui.status, texts[2]) == 0
          && ui.toast_entry_frames != 0);
    /* Another toast is left alone. */
    psp_ui_show_status(&ui, "BOOKMARK SAVED", 120);
    psp_ui_follow_loading_phase(&ui, 3u, true);
    CHECK(strcmp(ui.status, "BOOKMARK SAVED") == 0);
    /* The end of the load retires its status, and only its status. */
    psp_ui_show_loading_status(&ui, 3u, 600);
    psp_ui_set_loading(&ui, false, -1);
    CHECK(ui.toast_frames == 0 && ui.status[0] == '\0');
    psp_ui_set_loading(&ui, true, -1);
    psp_ui_show_status(&ui, "PAGE LOAD STOPPED", 180);
    psp_ui_set_loading(&ui, false, -1);
    CHECK(ui.toast_frames == 180
          && strcmp(ui.status, "PAGE LOAD STOPPED") == 0);
    psp_ui_follow_loading_phase(NULL, 0u, true);
    psp_ui_show_loading_status(NULL, 0u, 120);
    return true;
}

/* A counting status (the page-script clock) updates in place without
   replaying the toast entry every second, and never displaces an unrelated
   status another pump is showing. */
static bool test_progress_status_updates_in_place(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiInput idle = { .analog_x = 128, .analog_y = 128, .elapsed_ms = 16 };
    psp_ui_keep_progress_status(&ui, "PAGE SCRIPTS 3S OF 20S", 12, 60);
    CHECK(ui.toast_entry_frames != 0
          && strcmp(ui.status, "PAGE SCRIPTS 3S OF 20S") == 0);
    for (unsigned frame = 0; frame < 30; frame++)
        (void) psp_ui_update(&ui, &idle);
    CHECK(ui.toast_entry_frames == 0);
    psp_ui_keep_progress_status(&ui, "PAGE SCRIPTS 4S OF 20S", 12, 60);
    CHECK(ui.toast_entry_frames == 0 && ui.toast_frames >= 60
          && strcmp(ui.status, "PAGE SCRIPTS 4S OF 20S") == 0);
    psp_ui_show_status(&ui, "STOPPING PAGE LOAD...", 120);
    psp_ui_keep_progress_status(&ui, "PAGE SCRIPTS 5S OF 20S", 12, 60);
    CHECK(strcmp(ui.status, "STOPPING PAGE LOAD...") == 0);
    return true;
}

/* The chrome glyph cache is shared with the callback-thread supervisor, so
   it must not be rebuilt for a binding that changes nothing, and a glyph the
   Budget refused under pressure must come back once pressure passes while a
   character the face lacks stays settled. */
static bool test_media_progress_mixed_glyph_baseline(void)
{
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t pixels[WIDTH * HEIGHT];
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);
    FontSet fonts;
    CHECK(font_set_load(&fonts, &budget, TILEFINCH_TEST_SANS_FONT,
        NULL, NULL, NULL, NULL, NULL, NULL, 1024u * 1024u));
    const FontFace *face = font_set_face(&fonts, FONT_SANS);
    psp_ui_set_chrome_fonts(face, NULL, 2u);
    /* Unicode geometry symbols must remain useful without an optional pack.
       The outlined and filled forms share metrics, not their interior ink. */
    FontGlyph outline = {0}, filled = {0};
    CHECK(font_face_has_codepoint(face, 0x25b3u)
          && font_face_has_codepoint(face, 0x25b2u)
          && font_glyph_load(face, 0x25b3u, 16, false, &outline)
          && font_glyph_load(face, 0x25b2u, 16, false, &filled));
    CHECK(outline.width == filled.width && outline.height == filled.height
          && outline.advance_fixed == filled.advance_fixed
          && outline.pixels[8u * outline.width + 8u] == 0
          && filled.pixels[8u * filled.width + 8u] != 0);
    font_glyph_destroy(face, &filled);
    font_glyph_destroy(face, &outline);
    FontGlyph zero = {0}, percent = {0};
    CHECK(font_glyph_load(face, '0', 11, false, &zero));
    CHECK(font_glyph_load(face, '%', 11, false, &percent));
    int suffix_width = zero.advance + percent.advance;
    font_glyph_destroy(face, &zero);
    font_glyph_destroy(face, &percent);

    /* The larger chrome is preloaded. Warm only "0%" at the smaller size,
       then refuse the new "1" bitmap, as a busy supervisor does on a miss. */
    PspUiMediaState media;
    psp_ui_media_init(&media);
    psp_ui_media_set_resolving(&media, "Video");
    psp_ui_media_set_resolving_progress(&media, "Loading...", 0u);
    memset(pixels, 0, sizeof(pixels));
    psp_ui_media_composite(&media, pixels, WIDTH, HEIGHT, WIDTH);
    size_t limit = budget.limit;
    budget.limit = budget.current;
    psp_ui_media_set_resolving_progress(&media, "Loading...", 100u);
    memset(pixels, 0, sizeof(pixels));
    psp_ui_media_composite(&media, pixels, WIDTH, HEIGHT, WIDTH);
    int digit_left = WIDTH / 2 + 152 - 16 - suffix_width - 6;
    int baseline = HEIGHT / 2 - 41 + 44 + 10;
    uint16_t ground = pixels[(baseline - 12) * WIDTH + digit_left];
    bool baseline_ink = false;
    for (int x = digit_left; x < digit_left + 5; x++)
        baseline_ink = baseline_ink || pixels[(baseline - 1) * WIDTH + x] != ground;
    CHECK(baseline_ink);
    budget.limit = limit;
    psp_ui_clear_chrome_font();
    font_set_destroy(&fonts);
    CHECK(budget.current == 0);
    return true;
}

static bool test_chrome_font_cache_binding_and_refusals(void)
{
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);
    FontSet fonts;
    CHECK(font_set_load(
        &fonts, &budget, TILEFINCH_TEST_SANS_FONT, NULL, NULL, NULL, NULL,
        NULL, NULL, 1024u * 1024u));
    const FontFace *regular = font_set_face(&fonts, FONT_SANS);
    psp_ui_clear_chrome_font();
    psp_ui_set_chrome_fonts(regular, NULL, 1u);
    size_t after_first = budget.allocation_count;
    CHECK(psp_ui_chrome_glyph_preload().glyphs > 90u);
    /* NULL bold means "use regular"; binding the same pair again must not
       free and rebuild anything. */
    psp_ui_set_chrome_fonts(regular, NULL, 1u);
    psp_ui_set_chrome_fonts(regular, regular, 1u);
    CHECK(budget.allocation_count == after_first);

    /* Fill the other size while the ledger has no room at all. */
    size_t limit = budget.limit;
    budget.limit = budget.current;
    psp_ui_preload_chrome_scale(2u);
    /* Only the two spaces (no bitmap to allocate) can load. */
    CHECK(psp_ui_chrome_glyph_preload().glyphs <= 2u);
    budget.limit = limit;
    psp_ui_preload_chrome_scale(2u);
    CHECK(psp_ui_chrome_glyph_preload().glyphs > 90u);

    /* Repeated refusals settle, but only after the bounded retry count. */
    psp_ui_clear_chrome_font();
    psp_ui_set_chrome_fonts(regular, NULL, 1u);
    budget.limit = budget.current;
    for (unsigned attempt = 0; attempt < 4u; attempt++)
        psp_ui_preload_chrome_scale(2u);
    CHECK(psp_ui_chrome_glyph_preload().glyphs <= 2u);
    budget.limit = limit;
    psp_ui_preload_chrome_scale(2u);
    CHECK(psp_ui_chrome_glyph_preload().glyphs == 0u);
    psp_ui_clear_chrome_font();
    font_set_destroy(&fonts);
    return true;
}

/* The media raster's ink check rescans the glyph cache only after a glyph
   slot changes, and still sees every refusal and its recovery (review
   2026-10-21 M6). */
static bool test_media_ink_check_follows_glyph_state(void)
{
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);
    FontSet fonts;
    CHECK(font_set_load(
        &fonts, &budget, TILEFINCH_TEST_SANS_FONT, NULL, NULL, NULL, NULL,
        NULL, NULL, 1024u * 1024u));
    const FontFace *face = font_set_face(&fonts, FONT_SANS);
    psp_ui_clear_chrome_font();
    psp_ui_set_chrome_fonts(face, NULL, 1u);
    uint32_t generation = psp_ui_media_raster_generation();
    CHECK(generation != 0u);
    tilefinch_test_faults()->chrome_media_ink_scans = 0u;
    for (unsigned frame = 0; frame < 60u; frame++)
        CHECK(psp_ui_media_raster_generation() == generation);
    CHECK(tilefinch_test_faults()->chrome_media_ink_scans == 0u);
    /* A refused glyph withholds the retained raster at once... */
    size_t limit = budget.limit;
    budget.limit = budget.current;
    psp_ui_preload_chrome_scale(2u);
    CHECK(psp_ui_media_raster_generation() == 0u);
    CHECK(psp_ui_media_raster_generation() == 0u);
    /* ...and its successful retry restores it. */
    budget.limit = limit;
    psp_ui_preload_chrome_scale(2u);
    CHECK(psp_ui_media_raster_generation() == generation);
    /* Rebinding the faces is a new raster generation. */
    psp_ui_clear_chrome_font();
    psp_ui_set_chrome_fonts(face, NULL, 1u);
    CHECK(psp_ui_media_raster_generation() != 0u
          && psp_ui_media_raster_generation() != generation);
    /* A refused Unicode glyph withholds the raster; a glyph-pack change
       drops it with every other Unicode entry, and that drop must reach
       the ink check too (review 1021b F1). */
    enum { WIDTH = 480, HEIGHT = 272 };
    static uint16_t frame[WIDTH * HEIGHT];
    PspUiState unicode_ui, ascii_ui;
    psp_ui_init(&unicode_ui);
    psp_ui_init(&ascii_ui);
    psp_ui_show_status(&unicode_ui, "Caf\xc3\xa9 menu", 240);
    psp_ui_show_status(&ascii_ui, "Cafe menu", 240);
    psp_ui_preload_chrome_scale(1u);
    psp_ui_preload_chrome_scale(2u);
    psp_ui_composite(&ascii_ui, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(psp_ui_media_raster_generation() != 0u);
    budget.limit = budget.current;
    psp_ui_composite(&unicode_ui, frame, WIDTH, HEIGHT, WIDTH);
    budget.limit = limit;
    CHECK(psp_ui_media_raster_generation() == 0u);
    TilefinchGlyphProvider *provider = tilefinch_glyph_provider_create(&budget);
    CHECK(provider != NULL && font_optional_glyph_provider_install(provider));
    psp_ui_composite(&ascii_ui, frame, WIDTH, HEIGHT, WIDTH);
    generation = psp_ui_media_raster_generation();
    CHECK(generation != 0u);
    CHECK(font_optional_glyph_provider_uninstall(provider));
    tilefinch_glyph_provider_destroy(provider);
    psp_ui_composite(&ascii_ui, frame, WIDTH, HEIGHT, WIDTH);
    CHECK(psp_ui_media_raster_generation() != 0u
          && psp_ui_media_raster_generation() != generation);
    psp_ui_clear_chrome_font();
    font_set_destroy(&fonts);
    CHECK(budget.current == 0);
    return true;
}

static bool test_media_chrome_warmup_avoids_unused_weight(void)
{
    enum { W = 480, H = 272 };
    static uint16_t control[5][W * H], candidate[W * H];
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);
    FontSet fonts;
    CHECK(font_set_load(&fonts, &budget, TILEFINCH_TEST_SANS_FONT,
        NULL, NULL, NULL, NULL, NULL, NULL, 1024u * 1024u));
    const FontFace *face = font_set_face(&fonts, FONT_SANS);
    size_t counts[2] = {0};
    PspUiMediaState media;
    psp_ui_media_init(&media);
    psp_ui_media_set(&media, true, true, false, 10000000u, 60000000u,
                     "Video playback fixture");
    for (unsigned lane = 0; lane < 2; lane++) {
        psp_ui_clear_chrome_font();
        psp_ui_set_chrome_fonts(face, NULL, 1u);
        size_t before = budget.allocation_count;
        if (lane == 0) psp_ui_preload_chrome_scale(2u);
        else psp_ui_preload_media_chrome();
        counts[lane] = budget.allocation_count - before;
        size_t warmed = budget.allocation_count;
        for (unsigned scene = 0; scene < 5; scene++) {
            PspUiMediaState shown = media;
            PspUiMediaPresentation presentation;
            if (scene == 1) {
                psp_ui_media_set_resolving(&shown, "Video playback fixture");
                psp_ui_media_set_resolving_progress(&shown, "Loading...", 100u);
            } else if (scene == 2) {
                psp_ui_media_set_error(&shown, "Video unavailable");
            } else if (scene >= 3) {
                psp_ui_media_bind_presentation(&shown, &presentation);
                presentation.track_menu_open = true;
                presentation.track_menu_tab = scene - 3;
                presentation.audio_track_count = presentation.subtitle_track_count = 6;
                for (unsigned at = 0; at < 6; at++) {
                    snprintf(presentation.audio_tracks[at].label,
                        sizeof(presentation.audio_tracks[at].label), "Audio track %u", at);
                    snprintf(presentation.subtitle_tracks[at].label,
                        sizeof(presentation.subtitle_tracks[at].label), "Subtitle track %u", at);
                }
            }
            uint16_t *pixels = lane == 0 ? control[scene] : candidate;
            memset(pixels, 0, sizeof(candidate));
            psp_ui_media_composite(&shown, pixels, W, H, W);
            CHECK(budget.allocation_count == warmed);
            if (lane != 0)
                CHECK(memcmp(control[scene], candidate, sizeof(candidate)) == 0);
        }
        /* Repeated opening must not add work, and retaining the regular
           glyphs must not silently change the title/timeline/hint pixels. */
        if (lane != 0) {
            psp_ui_preload_media_chrome();
            CHECK(budget.allocation_count == warmed);
        }
    }
    CHECK(counts[1] * 3u < counts[0] * 2u);
    /* Refusal is normal and retryable; teardown returns every cached byte. */
    psp_ui_clear_chrome_font();
    psp_ui_set_chrome_fonts(face, NULL, 1u);
    size_t limit = budget.limit;
    budget.limit = budget.current;
    psp_ui_preload_media_chrome();
    budget.limit = limit;
    psp_ui_preload_media_chrome();
    memset(candidate, 0, sizeof(candidate));
    psp_ui_media_composite(&media, candidate, W, H, W);
    CHECK(memcmp(control[0], candidate, sizeof(candidate)) == 0);
    psp_ui_clear_chrome_font();
    font_set_destroy(&fonts);
    CHECK(budget.current == 0);
    return true;
}

static bool test_media_control_ground_exact_colors(void)
{
    enum { W = 480, H = 272, S = 512 };
    static uint16_t pixels[S * H];
    PspUiMediaState media;
    PspUiMediaPresentation p;
    psp_ui_media_init(&media);
    psp_ui_media_bind_presentation(&media, &p);
    psp_ui_media_set_resolving(&media, "Video");
    for (unsigned theme = 0; theme < BROWSER_CHROME_THEME_CUSTOM; theme++) {
        psp_ui_theme_select((BrowserChromeTheme) theme);
        const PspUiThemePalette *palette = psp_ui_theme_active_palette;
        unsigned r = (tilefinch_rgb565_red_code(palette->hint_bar) * 6u
            + tilefinch_rgb565_red_code(palette->chrome_bar) * 2u) / 8u;
        unsigned g = (tilefinch_rgb565_green_code(palette->hint_bar) * 6u
            + tilefinch_rgb565_green_code(palette->chrome_bar) * 2u) / 8u;
        unsigned b = (tilefinch_rgb565_blue_code(palette->hint_bar) * 6u
            + tilefinch_rgb565_blue_code(palette->chrome_bar) * 2u) / 8u;
        uint16_t hint = tilefinch_rgb565_pack_codes(r, g, b);
        for (unsigned rotate = 0; rotate < 2; rotate++) {
            p.rotation_available = p.rotation_suggested = rotate != 0;
            for (unsigned chapters = 0; chapters < 2; chapters++) {
                p.chapter_count = chapters;
                media.duration_us = chapters ? 60000000u : 0;
                for (unsigned i = 0; i < S * H; i++) pixels[i] = 0x1234;
                psp_ui_media_composite_controls(&media, pixels, W, H, S);
                int offset = rotate ? 0 : 16;
                int top = H - (78 + (chapters ? 12 : 0) - offset);
                int hint_top = H - 38 + offset;
                for (int y = 0; y < H; y++) {
                    for (int x = 0; x < S; x++) {
                        uint16_t expected = x >= W || y < top ? 0x1234
                            : y < hint_top ? palette->chrome_bar : hint;
                        CHECK(pixels[y * S + x] == expected);
                    }
                }
            }
        }
    }
    psp_ui_theme_select(BROWSER_CHROME_THEME_FINCH);
    return true;
}

static bool test_media_clockwise_controls_and_pixels(void)
{
    enum { WIDTH = 480, HEIGHT = 272, STRIDE = 512 };
    static uint32_t physical[STRIDE * HEIGHT];
    static uint16_t scratch[STRIDE * HEIGHT];
    static uint16_t logical[WIDTH * HEIGHT];
    PspUiMediaState media;
    PspUiMediaPresentation presentation;
    psp_ui_media_init(&media);
    psp_ui_media_bind_presentation(&media, &presentation);
    psp_ui_media_set(&media, true, true, false, UINT64_C(10000000),
                     UINT64_C(60000000), "Portrait fixture");
    const MediaChapter chapters[] = {{0, "Introduction"}, {30, "Second chapter"}};
    psp_ui_media_set_chapters(&media, chapters, 2u);
    presentation.rotation_available = true;
    PspUiInput input = {.pressed = PSP_UI_BUTTON_MENU,
                         .analog_x = 128, .analog_y = 128};
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_ROTATE);
    presentation.clockwise = true;
    input.pressed = PSP_UI_BUTTON_DOWN;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK);
    CHECK(media.seek_preview_time_us > media.current_time_us);
    uint64_t forward_target = media.seek_preview_time_us;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    PspUiMediaIntent commit = psp_ui_media_update(&media, &input);
    CHECK(commit.action == PSP_UI_MEDIA_ACTION_SEEK
          && commit.seek_time_us == forward_target);
    /* The target remains visible until the seek receiver accepts it. */
    CHECK(media.seek_preview_active
          && media.seek_preview_time_us == forward_target);
    psp_ui_media_commit_seek(&media, commit.seek_time_us);
    CHECK(media.seek_in_progress && media.current_time_us == forward_target
          && !media.seek_preview_active && presentation.clockwise);
    psp_ui_media_set(&media, true, true, false, forward_target,
                     UINT64_C(60000000), "Portrait fixture");
    input.pressed = PSP_UI_BUTTON_UP;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK);
    CHECK(media.seek_preview_time_us < media.current_time_us);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    CHECK(psp_ui_media_update(&media, &input).action
          == PSP_UI_MEDIA_ACTION_CANCEL_SEEK_PREVIEW);
    psp_ui_media_cancel_seek_preview(&media);
    CHECK(media.current_time_us == forward_target && presentation.clockwise);
    input.pressed = 0;
    input.analog_x = 230; /* Perpendicular to the portrait timeline. */
    input.analog_y = 128;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_NONE);
    CHECK(!media.seek_preview_active);
    input.analog_x = 128;
    input.analog_y = 230;
    CHECK(psp_ui_media_update(&media, &input).visual_changed);
    CHECK(media.seek_preview_time_us > media.current_time_us);
    input.analog_y = 128;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK);
    CHECK(media.analog_seek_direction == 0);
    psp_ui_media_cancel_seek_preview(&media);
    /* The portrait scrubber is y=411 in logical coordinates: physically it
       lies in the left strip. Its transformed hit target still previews. */
    CHECK(psp_ui_media_activate_at(&media, WIDTH - 1 - 411, 136,
                                   WIDTH, HEIGHT).action
          == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK);
    psp_ui_media_cancel_seek_preview(&media);
    for (unsigned variant = 0; variant < 4; variant++) {
        for (size_t at = 0; at < STRIDE * HEIGHT; at++)
            physical[at] = UINT32_C(0xff000000);
        /* Nonblack, exactly representable backdrop exercises subtitle-shadow
           blending as well as rotated ink, without quantization ambiguity. */
        for (int y = 0; y < WIDTH; y++) {
            for (int x = 0; x < HEIGHT; x++) {
                uint16_t backdrop = tilefinch_rgb565_pack_codes(
                    (unsigned) x % 32u, (unsigned) y % 64u,
                    (unsigned) (x + y) % 32u);
                logical[y * HEIGHT + x] = backdrop;
                unsigned r = tilefinch_rgb565_red_code(backdrop);
                unsigned g = tilefinch_rgb565_green_code(backdrop);
                unsigned b = tilefinch_rgb565_blue_code(backdrop);
                physical[x * STRIDE + WIDTH - 1 - y] = UINT32_C(0xff000000)
                    | (r << 3 | r >> 2) | ((g << 2 | g >> 4) << 8)
                    | ((b << 3 | b >> 2) << 16);
            }
        }
        memset(scratch, 0xa5, sizeof(scratch));
        presentation.track_menu_open = variant == 2;
        presentation.subtitle_track_count = 1;
        presentation.track_menu_tab = 2;
        strcpy(presentation.subtitle_tracks[0].label, "English");
        strcpy(presentation.subtitle_text,
               variant == 1 || variant == 3 ? "Portrait subtitle" : "");
        presentation.subtitle_background = variant == 3
            ? BROWSER_SUBTITLE_BACKGROUND_SHADOW : BROWSER_SUBTITLE_BACKGROUND_BOX;
        psp_ui_media_composite_with_preview(
            &media, NULL, logical, HEIGHT, WIDTH, HEIGHT);
        psp_ui_media_composite_8888(
            &media, NULL, physical, WIDTH, HEIGHT, STRIDE, scratch);
        for (int y = 0; y < WIDTH; y++) {
            for (int x = 0; x < HEIGHT; x++) {
                uint16_t pixel = logical[y * HEIGHT + x];
                unsigned r = tilefinch_rgb565_red_code(pixel);
                unsigned g = tilefinch_rgb565_green_code(pixel);
                unsigned b = tilefinch_rgb565_blue_code(pixel);
                uint32_t expected = (r << 3 | r >> 2)
                    | ((g << 2 | g >> 4) << 8)
                    | ((b << 3 | b >> 2) << 16);
                CHECK((physical[x * STRIDE + WIDTH - 1 - y]
                       & UINT32_C(0x00ffffff)) == expected);
            }
        }
        for (int y = 0; y < HEIGHT; y++)
            for (int x = WIDTH; x < STRIDE; x++)
                CHECK(physical[y * STRIDE + x] == UINT32_C(0xff000000));
    }
    return true;
}

static bool test_player_chapter_timeline_and_menu(void)
{
    enum {WIDTH = 480, HEIGHT = 272};
    PspUiMediaState media;
    PspUiMediaPresentation presentation;
    psp_ui_media_init(&media);
    psp_ui_media_bind_presentation(&media, &presentation);
    psp_ui_media_set(&media, true, true, false, UINT64_C(65000000),
                     UINT64_C(240000000), "Chapter fixture");
    MediaChapter chapters[MEDIA_CHAPTER_LIMIT];
    for (unsigned i = 0; i < MEDIA_CHAPTER_LIMIT; i++) {
        chapters[i].seconds = i * 10u;
        snprintf(chapters[i].title, sizeof(chapters[i].title), "Chapter %u", i + 1u);
    }
    static uint16_t before[WIDTH * HEIGHT], after[WIDTH * HEIGHT];
    memset(before, 0, sizeof(before));
    psp_ui_media_composite(&media, before, WIDTH, HEIGHT, WIDTH);
    psp_ui_media_set_chapters(&media, chapters, MEDIA_CHAPTER_LIMIT + 1u);
    CHECK(presentation.chapter_count == MEDIA_CHAPTER_LIMIT);
    memset(after, 0, sizeof(after));
    psp_ui_media_composite(&media, after, WIDTH, HEIGHT, WIDTH);
    CHECK(before[(HEIGHT - 55) * WIDTH + 59] != after[(HEIGHT - 55) * WIDTH + 59]);
    CHECK(memcmp(before + (HEIGHT - 69) * WIDTH,
                 after + (HEIGHT - 69) * WIDTH, 10u * WIDTH * sizeof(*after)) != 0);
    CHECK(media_overlay_regions_cover_every_written_pixel(
        &media, NULL, WIDTH, HEIGHT, "chapter-timeline"));
    /* Landscape controls reclaim the unused Rotate row; suggested portrait
       content restores it. Hit targets follow the same compact geometry. */
    presentation.rotation_available = true;
    for (unsigned lane = 0; lane < 3; lane++) {
        presentation.rotation_suggested = lane == 1;
        presentation.rotation_hint_always = lane == 2;
        PspUiOverlayRegion regions[PSP_UI_MEDIA_OVERLAY_REGION_LIMIT];
        size_t count = psp_ui_media_overlay_regions(&media, NULL, WIDTH, HEIGHT,
            regions, PSP_UI_MEDIA_OVERLAY_REGION_LIMIT);
        bool found = false;
        for (size_t at = 0; at < count; at++)
            if (regions[at].bottom == HEIGHT && regions[at].left == 0
                && regions[at].right == WIDTH)
                found = regions[at].top == HEIGHT - (lane == 0 ? 74 : 90);
        CHECK(found);
        CHECK(psp_ui_media_activate_at(&media, WIDTH / 2,
            HEIGHT - (lane == 0 ? 53 : 69), WIDTH, HEIGHT).action
            == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK);
        psp_ui_media_cancel_seek_preview(&media);
    }
    presentation.rotation_suggested = false;
    presentation.rotation_hint_always = false;
    PspUiInput input = {.pressed = PSP_UI_BUTTON_TOOLBAR, .analog_x = 128, .analog_y = 128};
    (void) psp_ui_media_update(&media, &input);
    CHECK(presentation.track_menu_open && presentation.track_menu_tab == 2
          && presentation.track_menu_selection == 6);
    /* Painted order and pointer order are Chapters, Audio, Subtitles. */
    presentation.audio_track_count = 1;
    (void) psp_ui_media_activate_at(&media, WIDTH / 2, 60, WIDTH, HEIGHT);
    CHECK(presentation.track_menu_tab == 0);
    (void) psp_ui_media_activate_at(&media, WIDTH - 90, 60, WIDTH, HEIGHT);
    CHECK(presentation.track_menu_tab == 1);
    (void) psp_ui_media_activate_at(&media, 90, 60, WIDTH, HEIGHT);
    CHECK(presentation.track_menu_tab == 2 && presentation.track_menu_selection == 6);
    presentation.audio_track_count = 0;
    input.pressed = PSP_UI_BUTTON_DOWN;
    for (unsigned i = 0; i < 17; i++) (void) psp_ui_media_update(&media, &input);
    CHECK(presentation.track_menu_selection == 23);
    memset(after, 0, sizeof(after));
    psp_ui_media_composite(&media, after, WIDTH, HEIGHT, WIDTH);
    CHECK(media_overlay_regions_cover_every_written_pixel(
        &media, NULL, WIDTH, HEIGHT, "chapter-menu-scrolled"));
    static uint32_t plain[WIDTH * HEIGHT], cached[WIDTH * HEIGHT];
    static uint16_t scratch[WIDTH * HEIGHT], menu[PSP_UI_MEDIA_TRACK_MENU_WIDTH
        * PSP_UI_MEDIA_TRACK_MENU_HEIGHT];
    PspUiMediaTrackMenuCache cache = {0};
    presentation.track_menu_selection = 7;
    uint32_t previous_signature = 0;
    for (unsigned lane = 0; lane < 4; lane++) {
        media.current_time_us = lane == 0 ? UINT64_C(65000000) : UINT64_C(75000000);
        if (lane == 3) strcpy(presentation.chapters[23].title, "Updated chapter");
        for (size_t at = 0; at < WIDTH * HEIGHT; at++) plain[at] = cached[at] = 0xff123456u;
        psp_ui_media_composite_8888(&media, NULL, plain, WIDTH, HEIGHT, WIDTH, scratch);
        psp_ui_media_composite_8888_cached(&media, NULL, cached, WIDTH, HEIGHT, WIDTH,
            scratch, menu, sizeof(menu) / sizeof(menu[0]), 1u, &cache, NULL, NULL);
        CHECK(cache.valid && !memcmp(plain, cached, sizeof(plain)));
        if (lane != 0)
            CHECK(lane == 2 ? cache.signature == previous_signature
                            : cache.signature != previous_signature);
        previous_signature = cache.signature;
    }
    presentation.track_menu_selection = 23;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    PspUiMediaIntent intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SEEK
          && intent.seek_time_us == UINT64_C(230000000)
          && media.seek_preview_active && !presentation.track_menu_open);
    psp_ui_media_commit_seek(&media, intent.seek_time_us);
    CHECK(media.current_time_us == intent.seek_time_us && media.seek_in_progress);
    psp_ui_media_set(&media, true, true, false, UINT64_C(65000000),
                     UINT64_C(240000000), NULL);
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    (void) psp_ui_media_update(&media, &input);
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    (void) psp_ui_media_update(&media, &input);
    CHECK(presentation.track_menu_tab == 1); /* Skip empty Audio. */
    input.pressed = PSP_UI_BUTTON_PAGE_UP;
    (void) psp_ui_media_update(&media, &input);
    CHECK(presentation.track_menu_tab == 2);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_NONE && !presentation.track_menu_open
          && media.current_time_us == UINT64_C(65000000));
    /* Preview chapter labels follow the tentative time, not the old clock. */
    psp_ui_media_set_seek_preview(&media, UINT64_C(110000000));
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    (void) psp_ui_media_update(&media, &input);
    CHECK(presentation.track_menu_selection == 11);
    /* A pointer selects the scrolled row, not the underlying video's Pause. */
    intent = psp_ui_media_activate_at(&media, 150, 48 + 44 + 16, WIDTH, HEIGHT);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SEEK
          && intent.seek_time_us == UINT64_C(60000000));
    presentation.clockwise = true;
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    (void) psp_ui_media_update(&media, &input);
    input.pressed = PSP_UI_BUTTON_LEFT; /* Logical Down in portrait. */
    (void) psp_ui_media_update(&media, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SEEK
          && intent.seek_time_us == UINT64_C(70000000));
    /* Stale tracks cannot authorize seeking a live/nonseekable stream. */
    media.seek_enabled = false;
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    (void) psp_ui_media_update(&media, &input);
    CHECK(!presentation.track_menu_open);
    MediaChapter invalid[] = {{0, "Intro"}, {0, "Duplicate"}, {20, ""},
                              {10, "Valid"}, {604801, "Too far"}};
    psp_ui_media_set_chapters(&media, invalid, sizeof(invalid) / sizeof(invalid[0]));
    CHECK(presentation.chapter_count == 2 && presentation.chapters[1].seconds == 10);
    /* Overlapping input is intentional when metadata goes straight to its owner. */
    psp_ui_media_set_chapters(&media, presentation.chapters, presentation.chapter_count);
    CHECK(presentation.chapter_count == 2);
    psp_ui_media_set_chapters(&media, NULL, 0);
    CHECK(presentation.chapter_count == 0);
    return true;
}

static bool test_website_font_setting(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    CHECK(ui.web_font_mode == WEB_FONTS_SMART);
    ui.screen = PSP_UI_SCREEN_OPTION_ITEMS;
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
    ui.options_selection = 51;
#else
    ui.options_selection = 49;
#endif
    PspUiInput input = {.pressed = PSP_UI_BUTTON_RIGHT};
    const WebFontMode modes[] = {WEB_FONTS_OFF, WEB_FONTS_ON, WEB_FONTS_SMART};
    for (size_t at = 0; at < 3; at++) {
        PspUiIntent intent = psp_ui_update(&ui, &input);
        CHECK(intent.setting.id == PSP_UI_SETTING_WEB_FONTS
              && intent.setting.value.web_font_mode == modes[at]
              && ui.web_font_mode == modes[at]);
    }
    input.pressed = PSP_UI_BUTTON_LEFT;
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(intent.setting.value.web_font_mode == WEB_FONTS_ON);
    return true;
}

/* Paywall scripts is the last row of Privacy & security, after the
   content blocker's own rows, and toggles the opt-in (Allow by default). */
static bool test_paywall_scripts_setting(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    CHECK(!ui.content_blocker_paywall_scripts);
    ui.screen = PSP_UI_SCREEN_OPTIONS;
    ui.options_group_selection = 3;
    PspUiInput input = {.pressed = PSP_UI_BUTTON_CONFIRM};
    (void) psp_ui_update(&ui, &input);
    CHECK(ui.screen == PSP_UI_SCREEN_OPTION_ITEMS);
    size_t first = ui.options_selection;
    /* Up from the group's first row wraps to its last. */
    input.pressed = PSP_UI_BUTTON_UP;
    (void) psp_ui_update(&ui, &input);
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
    CHECK(ui.options_selection == 53u && first != 53u);
#else
    CHECK(ui.options_selection == 51u && first != 51u);
#endif
    input.pressed = PSP_UI_BUTTON_RIGHT;
    PspUiIntent intent = psp_ui_update(&ui, &input);
    CHECK(intent.setting.id == PSP_UI_SETTING_CONTENT_BLOCKER_PAYWALL_SCRIPTS
          && intent.setting.value.boolean
          && ui.content_blocker_paywall_scripts);
    intent = psp_ui_update(&ui, &input);
    CHECK(intent.setting.id == PSP_UI_SETTING_CONTENT_BLOCKER_PAYWALL_SCRIPTS
          && !intent.setting.value.boolean
          && !ui.content_blocker_paywall_scripts);
    return true;
}

static bool test_playlist_player_controls(void)
{
    PspUiMediaState media; PspUiMediaPresentation presentation = {0};
    psp_ui_media_init(&media); media.presentation = &presentation;
    psp_ui_media_set(&media, true, true, false, 0, 60000000, "Queue fixture");
    presentation.queue_active = presentation.queue_next = true;
    presentation.queue_position = 5; presentation.queue_count = 3;
    for (unsigned i = 0; i < 3; i++) snprintf(presentation.queue_titles[i], 128, "Entry %u", i + 6);
    PspUiInput input = {.pressed = PSP_UI_BUTTON_TOOLBAR};
    PspUiMediaIntent intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_NONE && presentation.track_menu_open
        && presentation.track_menu_tab == 3 && presentation.track_menu_selection == PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 1u);
    input.pressed = PSP_UI_BUTTON_DOWN; (void) psp_ui_media_update(&media, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM; intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_QUEUE_SELECT && intent.track_index == 2);
    input.pressed = PSP_UI_BUTTON_PAGE_UP; intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_PREVIOUS);
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN; intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_NEXT);
    input.pressed = PSP_UI_BUTTON_TOOLBAR; (void) psp_ui_media_update(&media, &input);
    input.pressed = PSP_UI_BUTTON_RELOAD; intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_AUTOMATIC_NEXT && presentation.track_menu_open);
    input.pressed = PSP_UI_BUTTON_CANCEL; (void) psp_ui_media_update(&media, &input);
    psp_ui_media_set_error(&media, "Fixture loading failure");
    const char *reason = "Video unavailable\nTry again or skip this entry";
    psp_ui_media_set_error(&media, reason);
    CHECK(strcmp(media.status, reason) == 0);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_RETRY);
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_NEXT);
    input.pressed = PSP_UI_BUTTON_TOOLBAR; (void) psp_ui_media_update(&media, &input);
    CHECK(presentation.track_menu_open && presentation.track_menu_tab == 3);
    presentation.queue_failed = presentation.queue_retry = true;
    presentation.track_menu_selection = 0;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_QUEUE_RETRY
        && presentation.track_menu_open);
    input.pressed = PSP_UI_BUTTON_CANCEL; (void) psp_ui_media_update(&media, &input);
    input.pressed = PSP_UI_BUTTON_CANCEL;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_CLOSE);
    /* A terminal continuation cannot retry: its only control exits rather
       than replacing the real error with an unscheduled loading screen. */
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    (void) psp_ui_media_update(&media, &input);
    presentation.queue_retry = false;
    presentation.track_menu_selection = 0;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_CLOSE);

    /* Final-video choices use existing translated controls and never select
       an upcoming row which does not exist. X restarts the current entry. */
    psp_ui_media_set(&media, true, false, true, 60000000, 60000000, NULL);
    presentation.queue_failed = presentation.queue_loading = presentation.queue_next = false;
    presentation.queue_count = 1;
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    (void) psp_ui_media_update(&media, &input);
    CHECK(presentation.track_menu_selection == 0);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_QUEUE_SELECT && intent.track_index == 0);
    presentation.track_menu_open = true;
    presentation.track_menu_selection = 1;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_PREVIOUS);
    presentation.track_menu_open = true;
    presentation.track_menu_selection = 2;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_CLOSE);
    presentation.queue_position = 0;
    presentation.track_menu_open = true;
    presentation.track_menu_selection = 1;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_CLOSE);
    presentation.track_menu_open = true;
    input.pressed = PSP_UI_BUTTON_CANCEL;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_CLOSE);
    return true;
}

/* One video's own suggestions add the Queue tab and change no button. */
static bool test_suggestions_keep_player_buttons(void)
{
    PspUiMediaState media; PspUiMediaPresentation p = {0};
    psp_ui_media_init(&media); media.presentation = &p;
    psp_ui_media_set(&media, true, true, false, 90000000, 300000000, "Video");
    media.seek_enabled = true;
    p.queue_active = p.queue_suggested = p.queue_next = true;
    p.queue_position = 1; p.queue_count = 3;
    PspUiInput input = {.pressed = PSP_UI_BUTTON_PAGE_DOWN};
    PspUiMediaIntent intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK
        && intent.seek_time_us > 90000000);
    psp_ui_media_cancel_seek_preview(&media);
    /* With nothing else to show, Triangle opens Queue; otherwise the tab
       an ordinary video opens, with Queue beside it. */
    input.pressed = PSP_UI_BUTTON_TOOLBAR; (void) psp_ui_media_update(&media, &input);
    CHECK(p.track_menu_open && p.track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE);
    p.track_menu_open = false; p.audio_track_count = 1;
    (void) psp_ui_media_update(&media, &input);
    CHECK(p.track_menu_open && p.track_menu_tab == PSP_UI_MEDIA_TAB_AUDIO);
    input.pressed = PSP_UI_BUTTON_PAGE_UP; (void) psp_ui_media_update(&media, &input);
    CHECK(p.track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE
        && p.track_menu_selection == PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 1u);
    /* A failure keeps the single video's own recovery. */
    p.track_menu_open = false;
    psp_ui_media_set_error(&media, "Fixture failure");
    media.audio_only_recovery_available = true;
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_AUDIO_ONLY
        && !p.track_menu_open);
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_NONE);
    return true;
}

/* The Video tab: what is in use is marked, only offered rows can be chosen,
   and L and R step through the tabs in the order they are painted. */
static bool test_video_choices(void)
{
    PspUiMediaState media; PspUiMediaPresentation p = {0};
    psp_ui_media_init(&media); media.presentation = &p;
    psp_ui_media_set(&media, true, true, false, 0, 300000000, "Video");
    PspUiInput input = {.pressed = PSP_UI_BUTTON_TOOLBAR};
    (void) psp_ui_media_update(&media, &input);
    CHECK(!p.track_menu_open);
    p.video_choice_count = 3; p.selected_video = PSP_UI_MEDIA_VIDEO_240P;
    (void) psp_ui_media_update(&media, &input);
    CHECK(p.track_menu_open && p.track_menu_tab == PSP_UI_MEDIA_TAB_VIDEO
        && p.track_menu_selection == 1);
    input.pressed = PSP_UI_BUTTON_UP; (void) psp_ui_media_update(&media, &input);
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    PspUiMediaIntent intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SELECT_VIDEO && !p.track_menu_open
        && intent.track_index == PSP_UI_MEDIA_VIDEO_360P);
    /* Without 360p the rows start at 240p. */
    p.video_choice_count = 2;
    input.pressed = PSP_UI_BUTTON_TOOLBAR; (void) psp_ui_media_update(&media, &input);
    CHECK(p.track_menu_open && p.track_menu_selection == 0);
    input.pressed = PSP_UI_BUTTON_CONFIRM; intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SELECT_VIDEO
        && intent.track_index == PSP_UI_MEDIA_VIDEO_240P);
    p.track_menu_open = true; p.track_menu_selection = 1;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.track_index == PSP_UI_MEDIA_VIDEO_AUDIO_ONLY);
    p.audio_track_count = 1; p.queue_active = p.queue_suggested = p.queue_next = true;
    p.queue_count = 3; p.track_menu_open = true; p.track_menu_tab = PSP_UI_MEDIA_TAB_AUDIO;
    static const uint8_t order[] = {PSP_UI_MEDIA_TAB_SUBTITLES, PSP_UI_MEDIA_TAB_VIDEO,
        PSP_UI_MEDIA_TAB_QUEUE, PSP_UI_MEDIA_TAB_AUDIO};
    input.pressed = PSP_UI_BUTTON_PAGE_DOWN;
    for (unsigned at = 0; at < sizeof(order); at++) {
        (void) psp_ui_media_update(&media, &input);
        CHECK(p.track_menu_tab == order[at]);
    }
    return true;
}

static bool test_queue_square_is_modal(void)
{
    PspUiMediaState media; PspUiMediaPresentation p = {0};
    psp_ui_media_init(&media); media.presentation = &p;
    psp_ui_media_set(&media, true, true, false, 1000000, 60000000, "Queue");
    p.queue_active = p.queue_next = p.track_menu_open = true;
    p.queue_count = 6; p.track_menu_tab = 3; p.track_menu_selection = 2;
    PspUiInput square = {.pressed = PSP_UI_BUTTON_RELOAD};
    for (unsigned state = 0; state < 4; state++) {
        media.resolving = state == 1;
        media.buffering = state == 2;
        media.failed = state == 3;
        media.lower_quality_recovery_available = true;
        PspUiMediaIntent intent = psp_ui_media_update(&media, &square);
        CHECK(intent.action == PSP_UI_MEDIA_ACTION_AUTOMATIC_NEXT);
        CHECK(p.automatic_next == (state % 2u == 0u)
            && intent.track_index == p.automatic_next);
        CHECK(p.track_menu_open && p.track_menu_selection == 2);
        CHECK(media.current_time_us == 1000000 && !media.seek_preview_active);
    }
    p.track_menu_tab = 0;
    CHECK(psp_ui_media_update(&media, &square).action == PSP_UI_MEDIA_ACTION_NONE);
    CHECK(p.track_menu_open);
    p.track_menu_open = false;
    CHECK(psp_ui_media_update(&media, &square).action == PSP_UI_MEDIA_ACTION_LOWER_QUALITY);
    return true;
}

static bool test_menu_cache_only_tracks_visible_catalogs(void)
{
    enum { W = 480, H = 272 };
    static uint16_t scratch[W * H], menu[352 * 208];
    static uint32_t pixels[W * H], expected[W * H];
    PspUiMediaState media; PspUiMediaPresentation p = {0};
    psp_ui_media_init(&media); media.presentation = &p;
    psp_ui_media_set(&media, true, true, false, 0, 60000000, "Current");
    p.queue_active = p.queue_next = p.track_menu_open = true;
    p.queue_count = 6; p.track_menu_tab = 3; p.track_menu_selection = 2;
    p.audio_track_count = p.chapter_count = 1;
    p.chapters[0].seconds = 10;
    for (unsigned at = 0; at < 6; at++) snprintf(p.queue_titles[at], 128, "Video %u", at);
    PspUiMediaTrackMenuCache cache = {0};
    menu_blit_calls = menu_blit_source_changes = 0; menu_blit_valid = true;
    for (unsigned pass = 0; pass < 4; pass++) {
        for (unsigned at = 0; at < W * H; at++) pixels[at] = expected[at] = UINT32_C(0xff24689a);
        /* Poison the source only when it must be freshly rasterized. */
        if (pass == 0 || pass == 3) memset(menu, 0xa5, sizeof(menu));
        psp_ui_media_composite_8888_cached(&media, NULL, pixels, W, H, W,
            scratch, menu, 352 * 208, 1, &cache, test_menu_blit, NULL);
        psp_ui_media_composite_8888(&media, NULL, expected, W, H, W, scratch);
        CHECK(!memcmp(pixels, expected, sizeof(pixels)) && menu_blit_valid);
        CHECK(menu_blit_source_changes == (pass == 3 ? 2u : 1u));
        if (pass == 0) {
            strcpy(p.audio_tracks[0].label, "Changed hidden audio label");
            p.selected_audio_track = -1;
            strcpy(p.chapters[0].title, "Changed hidden chapter title");
            p.chapters[0].seconds = 20;
        } else if (pass == 1) media.current_time_us = 30000000;
        else if (pass == 2) strcpy(p.queue_titles[1], "Changed visible video title");
    }
    return true;
}

typedef struct { unsigned calls, refusal; bool valid; } OpaqueBarProbe;

static bool test_opaque_bar_blit(void *context, const uint16_t *source,
    int source_width, int source_height, int source_stride, bool source_changed,
    uint32_t *destination, int destination_stride, int left, int top)
{
    OpaqueBarProbe *probe = context;
    probe->calls++;
    probe->valid &= source_width == 480 && left == 0 && source_changed
        && source_height > 0 && source_height <= 272 && top >= 0
        && source_height <= 272 - top;
    if (probe->refusal == 1 || (probe->refusal == 2 && probe->calls % 2)) {
        /* A failed device draw may have touched its rows. Scalar fallback
           must replace the entire requested rectangle, not leave a tear. */
        for (int y = 0; y < source_height; y++)
            memset(destination + (size_t) (top + y) * destination_stride + left,
                   0x91, (size_t) source_width * sizeof(*destination));
        return false;
    }
    return test_menu_blit(NULL, source, source_width, source_height,
        source_stride, source_changed, destination, destination_stride, left, top);
}

static bool test_opaque_video_bars_match_scalar(void)
{
    enum { W = 480, H = 272, S = 512, GUARD = 16, N = S * H + 2 * GUARD };
    static uint32_t reference[N], accelerated[N];
    static uint16_t scratch_a[S * H], scratch_b[S * H];
    for (unsigned flags = 0; flags < 64; flags++) {
        PspUiMediaState media; PspUiMediaPresentation p = {0};
        psp_ui_media_init(&media); media.presentation = &p;
        psp_ui_media_set(&media, true, true, false, 12345000, 60000000, "Playback controls");
        media.controls_visible = !(flags & 1);
        p.clockwise = !!(flags & 2); media.buffering = !!(flags & 4);
        media.failed = !!(flags & 8); media.resolving = !!(flags & 16);
        if (flags & 32) psp_ui_media_set_subtitle(&media, "A caption over moving video");
        for (unsigned refusal = 0; refusal < 3; refusal++) {
            OpaqueBarProbe probe = {0, refusal, true};
            uint32_t rng = flags + 7u;
            for (size_t at = 0; at < N; at++) {
                rng = rng * UINT32_C(1664525) + UINT32_C(1013904223);
                reference[at] = accelerated[at] = rng;
            }
            memset(scratch_a, 0x5a, sizeof(scratch_a));
            memset(scratch_b, 0xa5, sizeof(scratch_b));
            psp_ui_media_composite_8888(&media, NULL, reference + GUARD,
                W, H, S, scratch_a);
            psp_ui_media_composite_8888_cached(&media, NULL, accelerated + GUARD,
                W, H, S, scratch_b, NULL, 0, 0, NULL, test_opaque_bar_blit, &probe);
            CHECK(probe.valid && memcmp(reference, accelerated, sizeof(reference)) == 0);
            if (media.controls_visible && !p.clockwise) CHECK(probe.calls > 0);
            else CHECK(probe.calls == 0);
        }
    }
    return true;
}

static bool test_title_reuses_the_opaque_menu_storage(void)
{
    enum { W = 480, H = 272, S = 512, GUARD = 16, N = S * H + 2 * GUARD };
    static uint32_t reference[N], accelerated[N];
    static uint16_t scratch_a[S * H], scratch_b[S * H];
    static uint16_t retained[PSP_UI_MEDIA_TRACK_MENU_WIDTH * PSP_UI_MEDIA_TRACK_MENU_MAX_HEIGHT];
    PspUiMediaState media; PspUiMediaPresentation p = {0};
    psp_ui_media_init(&media); media.presentation = &p;
    psp_ui_media_set(&media, true, true, false, 12345000, 60000000, "Retained playback title");
    PspUiMediaTrackMenuCache cache = {0};
    uint32_t signature = 0;
    for (unsigned pass = 0; pass < 14; pass++) {
        uint32_t epoch = pass >= 3 ? 2 : 1;
        if (pass == 2) strcpy(media.title, "A changed playback title");
        if (pass == 4) { p.track_menu_open = true; p.audio_track_count = 1; }
        if (pass == 5) p.track_menu_open = false;
        if (pass == 6) p.clockwise = true;
        if (pass == 7) p.clockwise = false;
        if (pass == 8) media.controls_visible = false;
        if (pass == 9) media.controls_visible = true;
        if (pass == 10) psp_ui_media_set_seek_preview(&media, 14000000);
        if (pass == 11) psp_ui_media_cancel_seek_preview(&media);
        if (pass == 12) psp_ui_clear_chrome_font();
        for (unsigned refusal = 0; refusal < 3; refusal++) {
            OpaqueBarProbe probe = {0, refusal, true};
            uint32_t rng = pass + refusal + 7;
            for (size_t at = 0; at < N; at++) {
                rng = rng * UINT32_C(1664525) + UINT32_C(1013904223);
                reference[at] = accelerated[at] = rng;
            }
            memset(scratch_a, 0x5a, sizeof(scratch_a));
            memset(scratch_b, 0xa5, sizeof(scratch_b));
            psp_ui_media_composite_8888(&media, NULL, reference + GUARD,
                W, H, S, scratch_a);
            psp_ui_media_composite_8888_cached(&media, NULL, accelerated + GUARD,
                W, H, S, scratch_b, retained, sizeof(retained) / sizeof(*retained),
                epoch, &cache, test_opaque_bar_blit, &probe);
            CHECK(memcmp(reference, accelerated, sizeof(reference)) == 0);
            if (pass < 4 || pass == 5 || pass == 7 || pass == 9 || pass >= 11)
                CHECK(cache.valid && cache.selection == UINT8_MAX);
            if (pass == 1) CHECK(cache.signature == signature);
            if (pass == 12) CHECK(cache.signature != signature);
        }
        signature = cache.signature;
    }
    return true;
}

static bool test_menu_feedback_reuses_only_covered_pixels(void)
{
    PspUiMediaState media; PspUiMediaPresentation p = {0};
    psp_ui_media_init(&media); media.presentation = &p;
    psp_ui_media_set(&media, true, true, false, 0, 60000000, "Feedback");
    uint32_t closed = psp_ui_media_menu_feedback_key(&media);
    CHECK(closed == 1u);
    p.track_menu_open = true; p.track_menu_tab = 0;
    uint32_t audio = psp_ui_media_menu_feedback_key(&media);
    CHECK(psp_ui_media_menu_feedback_reuse(closed, audio));
    CHECK(!psp_ui_media_menu_feedback_reuse(0, audio)
        && !psp_ui_media_menu_feedback_reuse(audio, audio)
        && !psp_ui_media_menu_feedback_reuse(audio, closed));
    p.track_menu_selection = 1;
    CHECK(psp_ui_media_menu_feedback_reuse(audio, psp_ui_media_menu_feedback_key(&media)));
    p.track_menu_tab = 1;
    CHECK(psp_ui_media_menu_feedback_reuse(audio, psp_ui_media_menu_feedback_key(&media)));
    p.queue_active = true; p.queue_count = 6; p.track_menu_tab = 3;
    uint32_t queue = psp_ui_media_menu_feedback_key(&media);
    CHECK(psp_ui_media_menu_feedback_reuse(audio, queue)
        && !psp_ui_media_menu_feedback_reuse(queue, audio));
    p.automatic_next = true;
    CHECK(psp_ui_media_menu_feedback_reuse(queue, psp_ui_media_menu_feedback_key(&media)));
    p.clockwise = true;
    CHECK(psp_ui_media_menu_feedback_key(&media) == 0); p.clockwise = false;
    media.seek_in_progress = true;
    CHECK(psp_ui_media_menu_feedback_key(&media) == 0); media.seek_in_progress = false;
    media.seek_preview_active = true;
    CHECK(psp_ui_media_menu_feedback_key(&media) == 0); media.seek_preview_active = false;
    media.resolving = true;
    CHECK(psp_ui_media_menu_feedback_key(&media) == 0); media.resolving = false;
    media.failed = true;
    CHECK(psp_ui_media_menu_feedback_key(&media) == 0);
    return true;
}

/* A queue menu that opens by itself when a video ends has no row chosen
   yet: the first frame moves to the next video and repaints. */
static bool test_queue_menu_first_row_repaints(void)
{
    PspUiMediaState media; PspUiMediaPresentation p = {0};
    psp_ui_media_init(&media); media.presentation = &p;
    psp_ui_media_set(&media, true, true, false, 0, 60000000, "Queue");
    p.queue_active = true; p.queue_count = 6; p.track_menu_open = true;
    p.track_menu_tab = PSP_UI_MEDIA_TAB_QUEUE;
    PspUiInput input = {.elapsed_ms = 16, .analog_x = 128, .analog_y = 128};
    PspUiMediaIntent intent = psp_ui_media_update(&media, &input);
    CHECK(p.track_menu_selection == PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 1u
          && intent.visual_changed);
    intent = psp_ui_media_update(&media, &input);
    CHECK(!intent.visual_changed);
    return true;
}

static bool test_track_focus_retains_header_ink(void)
{
    enum {W = 480, H = 272, MW = PSP_UI_MEDIA_TRACK_MENU_WIDTH,
          MH = PSP_UI_MEDIA_TRACK_MENU_HEIGHT};
    static uint16_t scratch[W * H], menu[MW * MH];
    static uint32_t pixels[W * H], reference[W * H];
    PspUiMediaState media; PspUiMediaPresentation p = {0};
    psp_ui_media_init(&media); media.presentation = &p;
    psp_ui_media_set(&media, true, true, false, 0, 60000000, "Tracks");
    p.track_menu_open = true;
    p.audio_track_count = p.subtitle_track_count = PSP_UI_MEDIA_TRACK_LIMIT;
    p.selected_audio_track = 2; p.selected_subtitle_track = 1;
    for (unsigned i = 0; i < PSP_UI_MEDIA_TRACK_LIMIT; i++) {
        snprintf(p.audio_tracks[i].label, sizeof(p.audio_tracks[i].label), "Audio %u", i);
        snprintf(p.subtitle_tracks[i].label, sizeof(p.subtitle_tracks[i].label), "Subtitle %u", i);
    }
    for (unsigned tab = 0; tab < 2; tab++) {
        PspUiMediaTrackMenuCache cache = {0}; p.track_menu_tab = tab;
        unsigned count = PSP_UI_MEDIA_TRACK_LIMIT + tab;
        for (unsigned step = 0; step < count * 2 + 2; step++) {
            p.track_menu_selection = step < count ? step
                : count - 1 - (step - count) % count;
            for (unsigned i = 0; i < W * H; i++)
                pixels[i] = reference[i] = UINT32_C(0xff24689a);
            psp_ui_media_composite_8888_cached(&media, NULL, pixels, W, H, W,
                scratch, menu, MW * MH, 1, &cache, NULL, NULL);
            psp_ui_media_composite_8888(&media, NULL, reference, W, H, W, scratch);
            CHECK(!memcmp(pixels, reference, sizeof(pixels)));
        }
        /* A focus-only turn must retain the tab bar, not rerasterize it. */
        p.track_menu_selection = 0;
        psp_ui_media_composite_8888_cached(&media, NULL, pixels, W, H, W,
            scratch, menu, MW * MH, 1, &cache, NULL, NULL);
        uint16_t original = menu[0]; menu[0] ^= UINT16_C(0xffff);
        uint16_t sentinel = menu[0]; p.track_menu_selection = 1;
        psp_ui_media_composite_8888_cached(&media, NULL, pixels, W, H, W,
            scratch, menu, MW * MH, 1, &cache, NULL, NULL);
        CHECK(menu[0] == sentinel); menu[0] = original;
        /* Catalog and selected-track changes still require a complete paint. */
        strcpy(p.audio_tracks[0].label, "Changed");
        p.selected_audio_track = 0; p.selected_subtitle_track = -1;
        for (unsigned i = 0; i < W * H; i++) pixels[i] = reference[i] = UINT32_C(0xff24689a);
        psp_ui_media_composite_8888_cached(&media, NULL, pixels, W, H, W,
            scratch, menu, MW * MH, 2, &cache, NULL, NULL);
        psp_ui_media_composite_8888(&media, NULL, reference, W, H, W, scratch);
        CHECK(!memcmp(pixels, reference, sizeof(pixels)));
    }
    return true;
}

static bool test_queue_taller_cache_and_selection(void)
{
    enum { W = 480, H = 272 };
    static uint16_t scratch[W * H];
    static uint16_t menu[PSP_UI_MEDIA_TRACK_MENU_WIDTH * PSP_UI_MEDIA_TRACK_MENU_MAX_HEIGHT];
    static uint32_t plain[W * H], cached[W * H];
    PspUiMediaState media; PspUiMediaPresentation p = {0};
    psp_ui_media_init(&media); media.presentation = &p;
    psp_ui_media_set(&media, true, true, false, 0, 60000000, "Current");
    p.queue_active = p.queue_next = true; p.queue_count = 6;
    for (unsigned at = 0; at < 6; at++) snprintf(p.queue_titles[at], 128, "Video %u", at + 1);
    PspUiInput input = {.pressed = PSP_UI_BUTTON_TOOLBAR};
    (void) psp_ui_media_update(&media, &input);
    CHECK(psp_ui_media_track_menu_height(&media) == 208);
    CHECK(p.track_menu_selection == 2);
    input.pressed = PSP_UI_BUTTON_UP;
    (void) psp_ui_media_update(&media, &input);
    CHECK(p.track_menu_selection == 6);
    input.pressed = PSP_UI_BUTTON_DOWN;
    (void) psp_ui_media_update(&media, &input);
    CHECK(p.track_menu_selection == 2);
    PspUiMediaTrackMenuCache cache = {0};
    for (unsigned pass = 0; pass < 3; pass++) {
        for (unsigned at = 0; at < W * H; at++) plain[at] = cached[at] = UINT32_C(0xff325476);
        psp_ui_media_composite_8888(&media, NULL, plain, W, H, W, scratch);
        psp_ui_media_composite_8888_cached(&media, NULL, cached, W, H, W,
            scratch, menu, sizeof(menu) / sizeof(menu[0]), 1, &cache, NULL, NULL);
        CHECK(cache.valid && !memcmp(plain, cached, sizeof(plain)));
        CHECK(cached[31 * W + 64] == UINT32_C(0xff325476));
        CHECK(cached[32 * W + 64] != UINT32_C(0xff325476));
        CHECK(cached[239 * W + 64] != UINT32_C(0xff325476));
        CHECK(cached[240 * W + 64] == UINT32_C(0xff325476));
        input.pressed = PSP_UI_BUTTON_RELOAD;
        CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_AUTOMATIC_NEXT);
    }
    /* Pinned title and section caption cannot activate/restart the video. */
    CHECK(psp_ui_media_activate_at(&media, 140, 80, W, H).action == PSP_UI_MEDIA_ACTION_NONE);
    /* Independent expected coordinates: each 18-pixel hit cell starts at
       logical y=119. Verify both edges and the label in both orientations. */
    for (unsigned portrait = 0; portrait < 2; portrait++) {
        p.clockwise = portrait != 0;
        for (unsigned row = 0; row < 5; row++) {
            const int sample_y[] = {119, 130, 136};
            for (unsigned sample = 0; sample < 3; sample++) {
                int logical_y = sample_y[sample] + (int) row * 18;
                int x = portrait ? W - 1 - logical_y : 140;
                int y = portrait ? 140 : logical_y;
                p.track_menu_open = true;
                PspUiMediaIntent intent = psp_ui_media_activate_at(&media, x, y, W, H);
                CHECK(intent.action == PSP_UI_MEDIA_ACTION_QUEUE_SELECT
                    && intent.track_index == row + 1u);
            }
        }
        /* The pinned title and the gap after the last row are inert. */
        const int inert_y[] = {80, 118, 209};
        for (unsigned sample = 0; sample < 3; sample++) {
            p.track_menu_open = true;
            int x = portrait ? W - 1 - inert_y[sample] : 140;
            int y = portrait ? 140 : inert_y[sample];
            CHECK(psp_ui_media_activate_at(&media, x, y, W, H).action == PSP_UI_MEDIA_ACTION_NONE);
        }
        p.track_menu_open = true;
        CHECK(psp_ui_media_activate_at(&media, portrait ? W - 1 - 229 : 140,
            portrait ? 140 : 229, W, H).action == PSP_UI_MEDIA_ACTION_AUTOMATIC_NEXT);
    }
    p.clockwise = false;
    p.track_menu_open = true;
    CHECK(psp_ui_media_activate_at(&media, 140, 229, W, H).action == PSP_UI_MEDIA_ACTION_AUTOMATIC_NEXT);
    /* No upcoming entry: the pinned current title is still not a focus stop,
       but the Queue tab and its shortcut remain available. */
    p.queue_count = 1;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_NONE);
    input.pressed = PSP_UI_BUTTON_RELOAD;
    CHECK(psp_ui_media_update(&media, &input).action == PSP_UI_MEDIA_ACTION_AUTOMATIC_NEXT);
    return true;
}

/* The plain on/off settings' table, and the profile -> chrome mirror that
   boot fills before the first frame (it replaced a hand-written list in PSP
   main). Every mirrored field must follow the profile, both ways. */
static bool test_settings_table_and_profile_sync(void)
{
    size_t count = 0;
    const PspBoolSetting *settings = psp_bool_settings(&count);
    CHECK(settings != NULL && count != 0u);
    for (size_t i = 0; i < count; i++) {
        const PspBoolSetting *setting = &settings[i];
        CHECK(psp_bool_setting_find(setting->id) == setting);
        CHECK(setting->profile_get != NULL && setting->profile_set != NULL
              && setting->on_status != NULL && setting->off_status != NULL
              && strcmp(setting->on_status, setting->off_status) != 0
              && setting->status_frames != 0u);
        /* Boot reads the engine's value back when it refuses. */
        CHECK((setting->engine_set == NULL) == (setting->engine_get == NULL));
        for (size_t j = 0; j < i; j++) CHECK(settings[j].id != setting->id);
    }
    CHECK(psp_bool_setting_find(PSP_UI_SETTING_NONE) == NULL
          && psp_bool_setting_find(PSP_UI_SETTING_NETWORK_PROFILE) == NULL
          && psp_bool_setting_find(PSP_UI_SETTING_JAVASCRIPT) == NULL);

    Budget budget;
    budget_init(&budget, 256u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    CHECK(profile != NULL);
    static PspUiState ui;
    for (unsigned pass = 0; pass < 2u; pass++) {
        for (size_t i = 0; i < count; i++)
            settings[i].profile_set(profile, ((i + pass) & 1u) != 0u);
        /* Poison: a field the sync forgets keeps this pattern. */
        memset(&ui, pass == 0u ? 0xa5 : 0x5a, sizeof(ui));
        psp_app_ui_sync_from_profile(&ui, profile);
        for (size_t i = 0; i < count; i++) {
            if (settings[i].ui_set == NULL) continue;
            static PspUiState expected;
            expected = ui;
            settings[i].ui_set(&expected, settings[i].profile_get(profile));
            CHECK(memcmp(&expected, &ui, sizeof(ui)) == 0);
        }
        CHECK(ui.glyph_offers_off
              == !tilefinch_settings_glyph_offers_enabled(profile));
    }

    tilefinch_settings_set_ui_scale(profile, 125u);
    tilefinch_settings_set_page_font_percent(profile, 130u);
    tilefinch_settings_set_page_zoom_percent(profile, 75u);
    tilefinch_settings_set_reader_font(profile, BROWSER_READER_FONT_SERIF);
    tilefinch_settings_set_remember_reader_site_scale(profile, true);
    CHECK(tilefinch_settings_set_basic_fallback_mode(
        profile, BROWSER_BASIC_FALLBACK_OFF));
    CHECK(tilefinch_settings_set_web_font_mode(profile, WEB_FONTS_OFF));
    tilefinch_settings_set_restore_last_page(profile, true);
    tilefinch_settings_set_tab_hibernation_enabled(profile, true);
    tilefinch_settings_set_adaptive_voice_memory(profile, true);
    tilefinch_settings_set_text_entry_mode(profile, BROWSER_TEXT_ENTRY_DANZEFF);
    tilefinch_settings_set_gamepad_face_mapping(
        profile, TILEFINCH_GAMEPAD_FACE_O_PRIMARY);
    tilefinch_settings_set_persist_local_storage(profile, true);
    tilefinch_settings_set_keep_compiled_scripts(profile, true);
    tilefinch_settings_set_save_diagnostic_reports(profile, true);
    tilefinch_settings_set_wifi_diagnostics(profile, true);
    tilefinch_settings_set_youtube_login_policy(profile, 2u);
    tilefinch_settings_set_color_mode(profile, BROWSER_COLOR_MODE_DARK);
    tilefinch_settings_set_glyph_language(
        profile, BROWSER_GLYPH_LANGUAGE_CYRILLIC);
    tilefinch_settings_set_youtube_quality(profile, BROWSER_YOUTUBE_QUALITY_240P);
    tilefinch_settings_set_video_language(profile, BROWSER_VIDEO_LANGUAGE_KOREAN);
    tilefinch_settings_set_subtitle_size(profile, BROWSER_SUBTITLE_SIZE_SMALL);
    tilefinch_settings_set_subtitle_background(
        profile, BROWSER_SUBTITLE_BACKGROUND_SHADOW);
    tilefinch_settings_set_video_scaling(profile, BROWSER_VIDEO_SCALING_SHARP);
    tilefinch_settings_set_save_playback_positions(profile, true);
    tilefinch_settings_set_content_blocker_cosmetic_hiding(profile, true);
    tilefinch_settings_set_update_check_enabled(profile, true);
    tilefinch_settings_set_update_channel(profile, BROWSER_UPDATE_CHANNEL_BETA);
    tilefinch_settings_set_update_check_available_sequence(
        profile, TILEFINCH_RELEASE_SEQUENCE + 1u);
    memset(&ui, 0, sizeof(ui));
    psp_app_ui_sync_from_profile(&ui, profile);
    CHECK(ui.browser_ui_scale == tilefinch_settings_ui_scale(profile)
          && ui.page_font_percent == tilefinch_settings_page_font_percent(profile)
          && ui.page_zoom_percent == 75u
          && ui.reader_font_serif && ui.remember_reader_site_scale
          && ui.basic_fallback_mode == BROWSER_BASIC_FALLBACK_OFF
          && ui.web_font_mode == WEB_FONTS_OFF
          && ui.restore_last_page && ui.tab_hibernation_enabled
          && ui.adaptive_voice_memory && ui.danzeff_text_input
          && ui.gamepad_circle_primary && ui.persist_local_storage
          && ui.keep_compiled_scripts && ui.save_diagnostic_reports
          && ui.wifi_diagnostics
          && ui.youtube_login_policy
                 == tilefinch_settings_youtube_login_policy(profile)
          && ui.search_engine == tilefinch_settings_search_engine(profile)
          && ui.color_mode == BROWSER_COLOR_MODE_DARK
          && ui.glyph_language == BROWSER_GLYPH_LANGUAGE_CYRILLIC
          && ui.ui_language == tilefinch_settings_ui_language(profile)
          && ui.youtube_240p
          && ui.video_language == BROWSER_VIDEO_LANGUAGE_KOREAN
          && ui.subtitle_language == tilefinch_settings_subtitle_language(profile)
          && ui.alternate_language
                 == tilefinch_settings_alternate_language(profile)
          && ui.subtitle_size == BROWSER_SUBTITLE_SIZE_SMALL
          && ui.subtitle_background == BROWSER_SUBTITLE_BACKGROUND_SHADOW
          && ui.video_scaling_sharp && ui.save_playback_positions
          && ui.content_blocker_cosmetic_hiding && ui.update_check_enabled
          && ui.update_channel == BROWSER_UPDATE_CHANNEL_BETA
          && ui.update_release_available);
    tilefinch_settings_set_update_check_available_sequence(
        profile, TILEFINCH_RELEASE_SEQUENCE);
    psp_app_ui_sync_from_profile(&ui, profile);
    CHECK(!ui.update_release_available);
    browser_profile_destroy(profile);
    CHECK(budget.current == 0u);
    return true;
}

/* The settings failure policy (psp_ui_settings.h): when the profile or the
   engine refuses, profile, engine and chrome all keep the value in effect,
   and the toast names it. The engine half is injected through the row's
   descriptor; a NULL engine is the real setters' own refusal. */
static struct {
    unsigned calls;
    bool last;
    bool refuse;
} settings_engine_stub;

static bool settings_stub_engine_set(TilefinchView *engine, TilefinchPageOption option, bool enabled)
{
    (void)option;
    (void) engine;
    settings_engine_stub.calls++;
    settings_engine_stub.last = enabled;
    return !settings_engine_stub.refuse;
}

/* A profile that will not take the value: it keeps what it had. */
static void settings_refusing_profile_set(TilefinchSettings *profile, bool enabled)
{
    (void) profile;
    (void) enabled;
}

static bool settings_engine_row_mirror(PspUiSettingId id, const PspUiState *ui)
{
    return id == PSP_UI_SETTING_YOUTUBE_TOPICS ? ui->youtube_topics
        : id == PSP_UI_SETTING_YOUTUBE_SYSTEM_LANGUAGE ? ui->youtube_system_language
        : id == PSP_UI_SETTING_YOUTUBE_CHANNEL_BANNERS
        ? ui->youtube_channel_banners : ui->youtube_compact_results;
}

static bool test_bool_setting_failures_keep_one_value(void)
{
    Budget budget;
    budget_init(&budget, 256u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    CHECK(profile != NULL);
    static PspUiState ui;
    static const PspUiSettingId engine_rows[] = {
        PSP_UI_SETTING_YOUTUBE_TOPICS, PSP_UI_SETTING_YOUTUBE_COMPACT_RESULTS,
        PSP_UI_SETTING_YOUTUBE_CHANNEL_BANNERS, PSP_UI_SETTING_YOUTUBE_SYSTEM_LANGUAGE
    };
    for (size_t row = 0; row < sizeof(engine_rows) / sizeof(*engine_rows); row++) {
        PspUiSettingId id = engine_rows[row];
        const PspBoolSetting *real = psp_bool_setting_find(id);
        CHECK(real != NULL && real->engine_set != NULL && real->ui_set != NULL);
        for (unsigned start = 0; start < 2u; start++) {
            bool before = start != 0u, wanted = !before;
            const char *kept = before ? real->on_status : real->off_status;
            const char *changed = wanted ? real->on_status : real->off_status;
            real->profile_set(profile, before);
            memset(&ui, 0, sizeof(ui));
            psp_app_ui_sync_from_profile(&ui, profile);

            /* The real engine half refuses without a live engine. The chrome
               toggles its copy before the intent arrives. */
            real->ui_set(&ui, wanted);
            CHECK(psp_bool_setting_apply(real, profile, NULL, &ui, wanted)
                  == PSP_SETTING_ENGINE_REFUSED);
            CHECK(real->profile_get(profile) == before
                  && settings_engine_row_mirror(id, &ui) == before
                  && strcmp(ui.status, kept) == 0);

            /* An injected engine refusal puts the profile back. */
            PspBoolSetting injected = *real;
            injected.engine_set = settings_stub_engine_set;
            settings_engine_stub.calls = 0;
            settings_engine_stub.refuse = true;
            real->ui_set(&ui, wanted);
            CHECK(psp_bool_setting_apply(&injected, profile, NULL, &ui, wanted)
                  == PSP_SETTING_ENGINE_REFUSED);
            CHECK(settings_engine_stub.calls == 1u
                  && settings_engine_stub.last == wanted
                  && real->profile_get(profile) == before
                  && settings_engine_row_mirror(id, &ui) == before
                  && strcmp(ui.status, kept) == 0);

            /* A profile refusal never reaches the engine. */
            injected.profile_set = settings_refusing_profile_set;
            settings_engine_stub.calls = 0;
            settings_engine_stub.refuse = false;
            real->ui_set(&ui, wanted);
            CHECK(psp_bool_setting_apply(&injected, profile, NULL, &ui, wanted)
                  == PSP_SETTING_PROFILE_REFUSED);
            CHECK(settings_engine_stub.calls == 0u
                  && real->profile_get(profile) == before
                  && settings_engine_row_mirror(id, &ui) == before
                  && strcmp(ui.status, kept) == 0);

            /* Accepted by both: the new value everywhere. */
            injected.profile_set = real->profile_set;
            settings_engine_stub.calls = 0;
            real->ui_set(&ui, wanted);
            CHECK(psp_bool_setting_apply(&injected, profile, NULL, &ui, wanted)
                  == PSP_SETTING_APPLIED);
            CHECK(settings_engine_stub.calls == 1u
                  && settings_engine_stub.last == wanted
                  && real->profile_get(profile) == wanted
                  && settings_engine_row_mirror(id, &ui) == wanted
                  && strcmp(ui.status, changed) == 0
                  && ui.toast_frames == real->status_frames);
        }
    }

    /* Rows with no engine half apply as before, with or without an engine.
       The chrome has toggled its copy; applying leaves it on the value. */
    size_t count = 0;
    const PspBoolSetting *settings = psp_bool_settings(&count);
    for (size_t i = 0; i < count; i++) {
        const PspBoolSetting *setting = &settings[i];
        if (setting->engine_set != NULL) continue;
        for (unsigned value = 0; value < 2u; value++) {
            bool enabled = value != 0u;
            memset(&ui, 0, sizeof(ui));
            if (setting->ui_set != NULL) setting->ui_set(&ui, enabled);
            CHECK(psp_bool_setting_apply(setting, profile, NULL, &ui, enabled)
                  == PSP_SETTING_APPLIED);
            CHECK(setting->profile_get(profile) == enabled
                  && strcmp(ui.status, enabled ? setting->on_status
                                               : setting->off_status) == 0
                  && ui.toast_frames == setting->status_frames);
            if (setting->ui_set != NULL) {
                static PspUiState expected;
                expected = ui;
                setting->ui_set(&expected, enabled);
                CHECK(memcmp(&expected, &ui, sizeof(ui)) == 0);
            }
        }
    }
    browser_profile_destroy(profile);
    CHECK(budget.current == 0u);
    return true;
}

static bool test_web_font_and_night_mode_failures_keep_one_value(void)
{
    Budget budget;
    budget_init(&budget, 256u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    CHECK(profile != NULL);
    static PspUiState ui;
    memset(&ui, 0, sizeof(ui));

    /* Website fonts: the chrome stepped Smart -> Off, and the engine
       refuses. The profile, the menu and the toast keep Smart. */
    CHECK(tilefinch_settings_set_web_font_mode(profile, WEB_FONTS_SMART));
    ui.web_font_mode = WEB_FONTS_OFF;
    CHECK(psp_web_font_setting_apply(profile, NULL, &ui, WEB_FONTS_OFF)
          == PSP_SETTING_ENGINE_REFUSED);
    CHECK(tilefinch_settings_web_font_mode(profile) == WEB_FONTS_SMART
          && ui.web_font_mode == WEB_FONTS_SMART
          && strcmp(ui.status, "WEBSITE FONTS SMART") == 0);
    /* A mode the profile refuses goes no further. */
    ui.web_font_mode = WEB_FONTS_ON;
    CHECK(psp_web_font_setting_apply(profile, NULL, &ui, WEB_FONTS_MODE_COUNT)
          == PSP_SETTING_PROFILE_REFUSED);
    CHECK(tilefinch_settings_web_font_mode(profile) == WEB_FONTS_SMART
          && ui.web_font_mode == WEB_FONTS_SMART
          && strcmp(ui.status, "WEBSITE FONTS SMART") == 0);

    /* Night mode: the chrome stepped Dark -> Light and the caller computed
       the light page; the engine refuses, so both go back. */
    tilefinch_settings_set_color_mode(profile, BROWSER_COLOR_MODE_DARK);
    ui.color_mode = BROWSER_COLOR_MODE_LIGHT;
    ui.page_dark = false;
    CHECK(psp_color_mode_setting_apply(
              profile, NULL, &ui, BROWSER_COLOR_MODE_LIGHT, true)
          == PSP_SETTING_ENGINE_REFUSED);
    CHECK(tilefinch_settings_color_mode(profile) == BROWSER_COLOR_MODE_DARK
          && ui.color_mode == BROWSER_COLOR_MODE_DARK && ui.page_dark
          && strcmp(ui.status, "NIGHT MODE DARK") == 0);
    browser_profile_destroy(profile);
    CHECK(budget.current == 0u);
    return true;
}

/* Boot and Night mode's clock refresh follow the failure policy without a
   toast; a NULL engine is the real setters' refusal, and it reports a new
   engine's values (Night mode light, compact results on, topics on). */
static bool test_boot_and_clock_refresh_keep_engine_value(void)
{
    Budget budget;
    budget_init(&budget, 256u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    CHECK(profile != NULL);
    static PspUiState ui;

    /* Every engine half refuses: the profile and the chrome take the
       engine's values, quietly. Dark contradicts a light engine. */
    size_t count;
    const PspBoolSetting *settings = psp_bool_settings(&count);
    unsigned refusals = 1u; /* Night mode plus the engine-backed rows. */
    for (size_t i = 0; i < count; i++) refusals += settings[i].engine_set != NULL;
    tilefinch_settings_set_youtube_compact_results(profile, false);
    tilefinch_settings_set_youtube_topics(profile, false);
    tilefinch_settings_set_youtube_channel_switching(profile, true);
    tilefinch_settings_set_color_mode(profile, BROWSER_COLOR_MODE_DARK);
    memset(&ui, 0, sizeof(ui));
    psp_app_ui_sync_from_profile(&ui, profile);
    ui.page_dark = true;
    CHECK(psp_engine_settings_boot(profile, NULL, &ui) == refusals);
    CHECK(tilefinch_settings_youtube_compact_results(profile)
          && tilefinch_settings_youtube_topics(profile)
          && ui.youtube_compact_results && ui.youtube_topics
          && tilefinch_settings_youtube_channel_banners(profile)
          && ui.youtube_channel_banners
          && !tilefinch_settings_youtube_channel_switching(profile)
          && !ui.youtube_channel_switching
          && tilefinch_settings_color_mode(profile) == BROWSER_COLOR_MODE_LIGHT
          && ui.color_mode == BROWSER_COLOR_MODE_LIGHT && !ui.page_dark
          && ui.status[0] == '\0' && ui.toast_frames == 0u);

    /* Auto stays Auto; only the page follows the engine. */
    tilefinch_settings_set_color_mode(profile, BROWSER_COLOR_MODE_AUTO);
    memset(&ui, 0, sizeof(ui));
    psp_app_ui_sync_from_profile(&ui, profile);
    ui.page_dark = true;
    CHECK(psp_engine_settings_boot(profile, NULL, &ui) == refusals);
    CHECK(tilefinch_settings_color_mode(profile) == BROWSER_COLOR_MODE_AUTO
          && ui.color_mode == BROWSER_COLOR_MODE_AUTO && !ui.page_dark
          && ui.status[0] == '\0');

    /* Website fonts at boot report the refusal; with no engine there is
       no mode to take, so the profile keeps its own. */
    CHECK(tilefinch_settings_set_web_font_mode(profile, WEB_FONTS_OFF));
    CHECK(psp_web_font_setting_boot(profile, NULL)
          == PSP_SETTING_ENGINE_REFUSED);
    CHECK(tilefinch_settings_web_font_mode(profile) == WEB_FONTS_OFF);

    /* The clock turned Auto dark and the engine refused: the page keeps
       its light appearance, no repaint is asked for, and no toast. */
    memset(&ui, 0, sizeof(ui));
    ui.color_mode = BROWSER_COLOR_MODE_AUTO;
    ui.page_dark = true;
    CHECK(!psp_color_mode_refresh_apply(NULL, &ui, false));
    CHECK(!ui.page_dark && ui.status[0] == '\0');
    /* Nothing changed: nothing to apply. */
    CHECK(!psp_color_mode_refresh_apply(NULL, &ui, false) && !ui.page_dark);
    browser_profile_destroy(profile);
    CHECK(budget.current == 0u);
    return true;
}

/* Site JavaScript names the value in effect when it did not change, and
   reports a refusal otherwise; Basic view fallback names the mode in
   effect even when the profile refuses the one asked for. */
static bool test_site_javascript_and_basic_fallback_name_value_in_effect(void)
{
    Budget budget;
    budget_init(&budget, 256u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    CHECK(profile != NULL);
    static PspUiState ui;
    memset(&ui, 0, sizeof(ui));
    snprintf(ui.url, sizeof(ui.url), "%s", "https://example.com/");
    CHECK(tilefinch_settings_site_javascript_enabled(profile, ui.url));

    /* Already on: no failure toast, nothing written, the engine untouched
       (a NULL engine would refuse). */
    ui.site_javascript_enabled = true;
    CHECK(psp_site_javascript_setting_apply(profile, NULL, &ui, true)
          == PSP_SETTING_UNCHANGED);
    CHECK(tilefinch_settings_site_javascript_enabled(profile, ui.url)
          && ui.site_javascript_enabled
          && strcmp(ui.status, "SITE JAVASCRIPT ON") == 0);
    /* A change the engine refuses puts the profile back. */
    ui.site_javascript_enabled = false;
    CHECK(psp_site_javascript_setting_apply(profile, NULL, &ui, false)
          == PSP_SETTING_ENGINE_REFUSED);
    CHECK(tilefinch_settings_site_javascript_enabled(profile, ui.url)
          && ui.site_javascript_enabled
          && strcmp(ui.status, "SITE JAVASCRIPT SETTING UNAVAILABLE") == 0);
    /* A page the profile keeps no exception for refuses the change. */
    snprintf(ui.url, sizeof(ui.url), "%s", "about:blank");
    bool blank = tilefinch_settings_site_javascript_enabled(profile, ui.url);
    ui.site_javascript_enabled = !blank;
    CHECK(psp_site_javascript_setting_apply(profile, NULL, &ui, !blank)
          == PSP_SETTING_PROFILE_REFUSED);
    CHECK(ui.site_javascript_enabled == blank
          && strcmp(ui.status, "SITE JAVASCRIPT SETTING UNAVAILABLE") == 0);

    CHECK(tilefinch_settings_set_basic_fallback_mode(
        profile, BROWSER_BASIC_FALLBACK_ASK));
    ui.basic_fallback_mode = BROWSER_BASIC_FALLBACK_AUTOMATIC;
    CHECK(psp_basic_fallback_setting_apply(
              profile, &ui, BROWSER_BASIC_FALLBACK_MODE_COUNT)
          == PSP_SETTING_PROFILE_REFUSED);
    CHECK(tilefinch_settings_basic_fallback_mode(profile)
              == BROWSER_BASIC_FALLBACK_ASK
          && ui.basic_fallback_mode == BROWSER_BASIC_FALLBACK_ASK
          && strcmp(ui.status, "BASIC VIEW FALLBACK: ASK") == 0);
    CHECK(psp_basic_fallback_setting_apply(
              profile, &ui, BROWSER_BASIC_FALLBACK_OFF)
          == PSP_SETTING_APPLIED);
    CHECK(ui.basic_fallback_mode == BROWSER_BASIC_FALLBACK_OFF
          && strcmp(ui.status, "BASIC VIEW FALLBACK OFF") == 0
          && ui.toast_frames == 180u);
    browser_profile_destroy(profile);
    CHECK(budget.current == 0u);
    return true;
}

/* Custom root CAs: the trust set is fixed for the process. A change waits
   for a restart instead of switching under pages verified by the old set,
   a bundle that is on but not in use says so (row "Error", one toast), and
   a session that ran under the user's roots keeps its responses out of the
   disk cache. */
static bool test_custom_roots_trust_set(void)
{
    static const char missing[] = "CUSTOM ROOTS MISSING OR INVALID";
    PspUiState ui;
    psp_ui_init(&ui);
    psp_custom_roots_boot(&ui, true, true, true);
    CHECK(ui.custom_ca_bundle && ui.custom_ca_bundle_active
          && !ui.custom_ca_bundle_restart
          && psp_custom_roots_notice(&ui) == NULL
          && !psp_custom_roots_disk_cache_saves(&ui));
    /* Off while the user's roots are in use waits for a restart, and the
       session still ran under them. */
    psp_custom_roots_changed(&ui, false, false);
    CHECK(!ui.custom_ca_bundle && ui.custom_ca_bundle_active
          && ui.custom_ca_bundle_restart
          && strcmp(ui.status, "BUNDLED ROOTS SAVED - RESTART TO APPLY") == 0
          && !psp_custom_roots_disk_cache_saves(&ui));
    /* Back on with the bundle in use: nothing left to apply. */
    psp_custom_roots_changed(&ui, true, true);
    CHECK(ui.custom_ca_bundle && !ui.custom_ca_bundle_restart
          && strcmp(ui.status, "CUSTOM ROOTS ACTIVE") == 0);
    /* On with a different file: it applies at the next start. */
    psp_custom_roots_changed(&ui, true, false);
    CHECK(ui.custom_ca_bundle_restart
          && strcmp(ui.status, "CUSTOM ROOTS SAVED - RESTART TO APPLY") == 0);
    /* The transport dropped the pinned bundle (changed or unreadable since
       boot): bundled roots in use, said once. */
    psp_custom_roots_changed(&ui, true, true);
    psp_custom_roots_refused(&ui);
    CHECK(ui.custom_ca_bundle && !ui.custom_ca_bundle_active
          && !ui.custom_ca_bundle_restart
          && strcmp(ui.status, missing) == 0
          && psp_custom_roots_disk_cache_saves(&ui));
    ui.status[0] = '\0';
    psp_custom_roots_refused(&ui);
    CHECK(ui.status[0] == '\0');

    /* Boot found the bundle missing or invalid: the notice, then Off is
       already in effect and On waits for a restart. */
    psp_ui_init(&ui);
    psp_custom_roots_boot(&ui, true, true, false);
    CHECK(psp_custom_roots_notice(&ui) != NULL
          && strcmp(psp_custom_roots_notice(&ui), missing) == 0
          && !ui.custom_ca_bundle_restart);
    psp_custom_roots_changed(&ui, false, false);
    CHECK(!ui.custom_ca_bundle_restart && psp_custom_roots_notice(&ui) == NULL
          && strcmp(ui.status, "BUNDLED ROOTS RESTORED") == 0);
    psp_custom_roots_changed(&ui, true, false);
    CHECK(ui.custom_ca_bundle_restart && psp_custom_roots_notice(&ui) == NULL
          && strcmp(ui.status, "CUSTOM ROOTS SAVED - RESTART TO APPLY") == 0);

    /* A start that does not check the bundle (a trace run) applies it at
       the next ordinary start and raises no alarm. */
    psp_ui_init(&ui);
    psp_custom_roots_boot(&ui, true, false, false);
    CHECK(ui.custom_ca_bundle_restart && psp_custom_roots_notice(&ui) == NULL);
    psp_ui_init(&ui);
    psp_custom_roots_boot(&ui, false, true, false);
    CHECK(!ui.custom_ca_bundle && !ui.custom_ca_bundle_restart
          && psp_custom_roots_notice(&ui) == NULL
          && psp_custom_roots_disk_cache_saves(&ui));
    return true;
}

/* Square turns captions on and off in one press while a video plays, and
   picks the track last shown; it stays the menu's and the failure panel's
   own button there. */
static bool test_square_toggles_captions(void)
{
    PspUiMediaState media;
    PspUiMediaPresentation presentation;
    psp_ui_media_init(&media);
    psp_ui_media_bind_presentation(&media, &presentation);
    psp_ui_media_set(&media, true, true, false, UINT64_C(5000000),
                     UINT64_C(60000000), "Caption fixture");
    PspUiInput square = {
        .pressed = PSP_UI_BUTTON_RELOAD, .analog_x = 128, .analog_y = 128
    };
    /* No captions: Square only shows the controls, as before. */
    CHECK(psp_ui_media_update(&media, &square).action
          == PSP_UI_MEDIA_ACTION_NONE);
    const PspUiMediaTrack captions[] = {{"English (auto)"}, {"Spanish"}};
    psp_ui_media_set_tracks(&media, NULL, 0u, -1, captions, 2u, -1);
    /* Off with nothing used yet: the first (preferred) track. */
    PspUiMediaIntent intent = psp_ui_media_update(&media, &square);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK
          && intent.track_index == 0 && intent.visual_changed);
    /* Spanish showing: Square turns it off and remembers it. */
    psp_ui_media_set_tracks(&media, NULL, 0u, -1, captions, 2u, 1);
    intent = psp_ui_media_update(&media, &square);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK
          && intent.track_index == UINT8_MAX
          && strcmp(presentation.last_subtitle_label, "Spanish") == 0);
    psp_ui_media_set_tracks(&media, NULL, 0u, -1, captions, 2u, -1);
    intent = psp_ui_media_update(&media, &square);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK
          && intent.track_index == 1);
    /* A track picked in the menu is the one Square brings back. */
    PspUiInput input = {.analog_x = 128, .analog_y = 128};
    input.pressed = PSP_UI_BUTTON_TOOLBAR;
    (void) psp_ui_media_update(&media, &input);
    CHECK(presentation.track_menu_open
          && presentation.track_menu_tab == PSP_UI_MEDIA_TAB_SUBTITLES);
    presentation.track_menu_selection = 1;
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    intent = psp_ui_media_update(&media, &input);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK
          && intent.track_index == 0
          && strcmp(presentation.last_subtitle_label, "English (auto)") == 0);
    presentation.track_menu_open = false;
    /* A different video without that track falls back to the first. */
    const PspUiMediaTrack other[] = {{"French"}, {"German"}};
    psp_ui_media_set_tracks(&media, NULL, 0u, -1, other, 2u, -1);
    CHECK(psp_ui_media_update(&media, &square).track_index == 0);
    /* In a playlist Square is still the caption toggle. */
    presentation.queue_active = presentation.queue_next = true;
    CHECK(psp_ui_media_update(&media, &square).action
          == PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK);
    presentation.queue_active = presentation.queue_next = false;
    /* Opening and seek preview leave Square alone. */
    psp_ui_media_set_resolving(&media, "Caption fixture");
    CHECK(psp_ui_media_update(&media, &square).action
          == PSP_UI_MEDIA_ACTION_NONE);
    psp_ui_media_set(&media, true, true, false, UINT64_C(5000000),
                     UINT64_C(60000000), "Caption fixture");
    psp_ui_media_set_seek_preview(&media, UINT64_C(20000000));
    CHECK(psp_ui_media_update(&media, &square).action
          == PSP_UI_MEDIA_ACTION_NONE);
    /* The failure panel keeps Square for 240p. */
    psp_ui_media_set_error(&media, "Fixture failure");
    media.lower_quality_recovery_available = true;
    CHECK(psp_ui_media_update(&media, &square).action
          == PSP_UI_MEDIA_ACTION_LOWER_QUALITY);
    return true;
}

/* An open past ten seconds says it is still loading, with one repaint;
   a retry at 240p says so for the whole of its open. */
static bool test_slow_open_and_quality_retry_notes(void)
{
    PspUiMediaState media;
    PspUiMediaPresentation presentation;
    psp_ui_media_init(&media);
    psp_ui_media_bind_presentation(&media, &presentation);
    psp_ui_media_set_resolving(&media, "Slow fixture");
    PspUiInput idle = {.analog_x = 128, .analog_y = 128, .elapsed_ms = 500};
    unsigned repaints = 0;
    for (unsigned at = 0; at < 19; at++)
        repaints += psp_ui_media_update(&media, &idle).visual_changed;
    CHECK(repaints == 0 && presentation.resolving_elapsed_ms == 9500u);
    /* Later phases of the same open keep counting. */
    psp_ui_media_set_resolving(&media, "Slow fixture");
    psp_ui_media_set_resolving_progress(&media, "Loading...", 920u);
    for (unsigned at = 0; at < 200; at++)
        repaints += psp_ui_media_update(&media, &idle).visual_changed;
    CHECK(repaints == 1 && presentation.resolving_elapsed_ms == UINT16_MAX);
    /* A fresh open starts again. */
    psp_ui_media_set(&media, true, true, false, 0, UINT64_C(60000000),
                     "Slow fixture");
    psp_ui_media_set_resolving(&media, "Slow fixture");
    CHECK(presentation.resolving_elapsed_ms == 0);

    psp_ui_media_set_error(&media, "Fixture failure");
    media.lower_quality_recovery_available = true;
    PspUiInput square = {
        .pressed = PSP_UI_BUTTON_RELOAD, .analog_x = 128, .analog_y = 128
    };
    CHECK(psp_ui_media_update(&media, &square).action
          == PSP_UI_MEDIA_ACTION_LOWER_QUALITY);
    psp_ui_media_set_resolving(&media, "Slow fixture");
    CHECK(strcmp(media.status, "Retrying at 240p") == 0);
    psp_ui_media_set_resolving_progress(&media, "Loading...", 300u);
    CHECK(strcmp(media.status, "Retrying at 240p") == 0);
    psp_ui_media_set_resolving_progress(&media, "Restarting decoder", 300u);
    CHECK(strcmp(media.status, "Restarting decoder") == 0);
    psp_ui_media_set(&media, true, true, false, 0, UINT64_C(60000000),
                     "Slow fixture");
    psp_ui_media_set_resolving(&media, "Slow fixture");
    CHECK(strcmp(media.status, "Loading...") == 0);
    /* The session's own fallback announces itself the same way. */
    psp_ui_media_note_lower_quality_retry(&media);
    CHECK(strcmp(media.status, "Retrying at 240p") == 0);
    psp_ui_media_set_error(&media, "Fixture failure");
    CHECK(!presentation.lower_quality_retry);
    return true;
}

/* With the bars hidden, D-pad focus reaching another labelled element
   brings back the bottom bar alone, naming it; the bars' idle timer hides
   it again. Nothing else about the bars changes. */
static bool test_focus_change_shows_hint_bar(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    psp_ui_set_page(&ui, "Watch", "https://www.youtube.com/watch?v=x", true);
    unsigned top = 0, bottom = 0;
    /* Labels arriving while the bars show change nothing about them. */
    CHECK(psp_ui_set_focus_label(&ui, "Like"));
    CHECK(!ui.focus_hint_visible);
    ui.chrome_visible = false;
    ui.activity_frames = 0;
    psp_ui_opaque_chrome_rows(&ui, &top, &bottom);
    CHECK(top == 0 && bottom == 0);
    /* The same element again is not a focus change. */
    CHECK(!psp_ui_set_focus_label(&ui, "Like"));
    CHECK(!ui.focus_hint_visible);
    CHECK(psp_ui_set_focus_label(&ui, "Save to Watch later"));
    CHECK(ui.focus_hint_visible && !ui.chrome_visible
          && ui.activity_frames != 0);
    psp_ui_opaque_chrome_rows(&ui, &top, &bottom);
    CHECK(top == 0 && bottom != 0);
    PspUiInput idle = {.analog_x = 128, .analog_y = 128};
    bool hidden = false;
    for (unsigned frame = 0; frame < 400 && !hidden; frame++) {
        PspUiIntent intent = psp_ui_update(&ui, &idle);
        hidden = !ui.focus_hint_visible;
        CHECK(!hidden || intent.visual_changed);
    }
    CHECK(hidden && !ui.chrome_visible);
    /* Same accessible name, different control: show it again. Repeated
       snapshots of that control must not keep resetting the idle hint. */
    CHECK(psp_ui_set_focus_target_label(&ui, "Read more", 7, 1));
    ui.focus_hint_visible = false;
    CHECK(!psp_ui_set_focus_target_label(&ui, "Read more", 7, 1));
    CHECK(!ui.focus_hint_visible);
    CHECK(psp_ui_set_focus_target_label(&ui, "Read more", 7, 2));
    CHECK(ui.focus_hint_visible);
    ui.focus_hint_visible = false;
    CHECK(psp_ui_set_focus_target_label(&ui, "Read more", 8, 2));
    CHECK(ui.focus_hint_visible);
    ui.focus_hint_visible = false;
    psp_ui_opaque_chrome_rows(&ui, &top, &bottom);
    CHECK(bottom == 0);
    /* An element with no label, or Triangle, puts the bar away. */
    CHECK(psp_ui_set_focus_label(&ui, "Share"));
    CHECK(ui.focus_hint_visible);
    CHECK(psp_ui_set_focus_label(&ui, ""));
    CHECK(!ui.focus_hint_visible && !ui.focus_label_valid);
    CHECK(psp_ui_set_focus_label(&ui, "Download"));
    PspUiInput triangle = {
        .pressed = PSP_UI_BUTTON_TOOLBAR, .analog_x = 128, .analog_y = 128
    };
    (void) psp_ui_update(&ui, &triangle);
    CHECK(ui.chrome_visible && !ui.focus_hint_visible);
    CHECK(psp_ui_state_bytes() <= 1024u);
    return true;
}

/* UI-1: the bounded site fields the frontend fills (tab domains, Site data
   rows, the storage and large-app offers) keep a host's end. A host too
   long for the field gives way at its start, by whole labels down to the
   registrable domain, and only then by characters. */
static bool test_host_label_keeps_the_registrable_end(void)
{
    char out[48];
    static const struct {
        const char *text;
        size_t capacity;
        const char *shown;
    } cases[] = {
        {"shop.example.com", 48, "shop.example.com"},
        {"https://shop.example.com", 48, "https://shop.example.com"},
        {"shop.example.com/path?q=1", 48, "shop.example.com"},
        {"accounts.google.com.aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
         ".evil.example", 48, "...evil.example"},
        {"accounts.google.com.aaaaaaaaaa.evil.example", 28,
         "...aaaaaaaaaa.evil.example"},
        {"https://accounts.google.com.aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
         ".evil.example",
         48, "https://...evil.example"},
        {"a.b.c.d.example.co.uk:8443", 24, "...d.example.co.uk:8443"},
        {"www.example.co.uk", 17, "...example.co.uk"},
        /* A registrable domain too long by itself loses characters, still
           from the left. */
        {"www.averyveryverylongregistrablename.example", 20,
         "...ablename.example"},
        /* So does an address, which has no registrable domain. */
        {"203.0.113.250:8443", 12, "...250:8443"},
        /* A label DNS would refuse (over 63 bytes) does not hide the
           registrable domain after it. */
        {"accounts.google.com.aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
         "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.evil.example", 48,
         "...evil.example"},
        /* An earlier shortening is kept and continued. */
        {"...aaaaaaaaaaaaaaaaaaaaaaaaaaaaa.evil.example", 24,
         "...evil.example"}
    };
    for (size_t at = 0; at < sizeof(cases) / sizeof(cases[0]); at++) {
        psp_ui_host_label(cases[at].text, out, cases[at].capacity);
        if (strcmp(out, cases[at].shown) != 0) {
            fprintf(stderr, "host label %s in %zu bytes: '%s', want '%s'\n",
                    cases[at].text, cases[at].capacity, out,
                    cases[at].shown);
            return false;
        }
    }
    PspUiState ui;
    psp_ui_init(&ui);
#define PAD40 "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    psp_ui_show_heavy_offer(
        &ui, "accounts.google.com." PAD40 "." PAD40 ".evil.example",
        4096u, 1000u);
    CHECK(strcmp(ui.heavy_offer_site, "..." PAD40 ".evil.example") == 0);
#undef PAD40
    return true;
}

/* A copy of the player state drawn by the loading supervisor still points
   at the presentation (AU-05): every setter stores what that copy draws
   under the fence, shapes text before taking it, and leaves it alone when
   nothing changed. */
static bool test_presentation_setters_store_under_fence(void)
{
    static Budget budget;
    budget_init(&budget, 256u * 1024u);
    PspUiMediaState media;
    static PspUiMediaPresentation presentation;
    psp_ui_media_init(&media);
    psp_ui_media_bind_presentation(&media, &presentation);
    psp_ui_media_set(&media, true, true, false, 0, UINT64_C(60000000),
                     "Fence fixture");
    media_fence_probe_install(&presentation, &budget);

    PspUiMediaTrack audio[2] = {{"English"}, {"Deutsch"}};
    PspUiMediaTrack captions[1] = {{"English (auto)"}};
    psp_ui_media_set_tracks(&media, audio, 2, 1, captions, 1, 0);
    CHECK(media_fence_probe.acquires == 1u && media_fence_probe_clean());
    CHECK(presentation.audio_track_count == 2u
          && strcmp(presentation.audio_tracks[1].label, "Deutsch") == 0);

    MediaChapter chapters[2] = {{0, "Intro"}, {90, "Middle"}};
    psp_ui_media_set_chapters(&media, chapters, 2);
    CHECK(media_fence_probe.acquires == 2u && media_fence_probe_clean());
    CHECK(presentation.chapter_count == 2u);

    psp_ui_media_set_subtitle(&media, "A plain cue");
    CHECK(media_fence_probe.acquires == 3u && media_fence_probe_clean());

    /* A right-to-left cue is shaped (allocates) before the fence. */
    size_t allocations = budget.allocation_count;
    psp_ui_media_set_subtitle_bidi(&media, &budget,
                                   "\xd7\x90\xd7\x91 \xd7\x92\xd7\x93");
    CHECK(budget.allocation_count > allocations);
    CHECK(media_fence_probe.acquires == 4u && media_fence_probe_clean());
    CHECK(presentation.subtitle_right_to_left
          && strcmp(presentation.subtitle_text,
                    "\xd7\x93\xd7\x92 \xd7\x91\xd7\x90") == 0);
    psp_ui_media_set_subtitle_bidi(&media, &budget, "Latin again");
    CHECK(media_fence_probe.acquires == 5u && media_fence_probe_clean());
    CHECK(!presentation.subtitle_right_to_left
          && strcmp(presentation.subtitle_text, "Latin again") == 0);

    static const char hebrew_title[] = "\xd7\x90\xd7\x91 \xd7\x92\xd7\x93";
    allocations = budget.allocation_count;
    const char *shown = psp_ui_media_shown_title(&media, &budget,
                                                 hebrew_title);
    CHECK(budget.allocation_count > allocations);
    CHECK(media_fence_probe.acquires == 6u && media_fence_probe_clean());
    CHECK(strcmp(shown, "\xd7\x93\xd7\x92 \xd7\x91\xd7\x90") == 0);
    /* Every frame asks again; an unchanged title takes no fence. */
    CHECK(psp_ui_media_shown_title(&media, &budget, hebrew_title) == shown);
    CHECK(media_fence_probe.acquires == 6u);

    psp_ui_media_set_audio(&media, true, "Jazz", "radio.example:8000", true,
                           false);
    CHECK(media_fence_probe.acquires == 7u && media_fence_probe_clean());
    CHECK(strcmp(presentation.audio_source, "radio.example:8000") == 0
          && presentation.audio_unencrypted);
    /* Called every frame: the same details take no fence. */
    psp_ui_media_set_audio(&media, true, "Jazz", "radio.example:8000", true,
                           false);
    CHECK(media_fence_probe.acquires == 7u && media_fence_probe_clean());
    CHECK(budget.current == 0);
    return true;
}

/* The loading supervisor's player copy borrows the owner's presentation
   and never writes it (AU-05): a press that would moves the copy onto its
   own presentation, which shows the press at once, and the owner, applying
   the same presses later, reaches the same menu. */
static bool test_supervisor_copy_never_writes_presentation(void)
{
    PspUiMediaState owner;
    static PspUiMediaPresentation presentation, before, own;
    psp_ui_media_init(&owner);
    psp_ui_media_bind_presentation(&owner, &presentation);
    psp_ui_media_set(&owner, true, true, false, UINT64_C(5000000),
                     UINT64_C(60000000), "Detached fixture");
    const PspUiMediaTrack audio[] = {{"English"}, {"Deutsch"}};
    const PspUiMediaTrack captions[] = {{"English (auto)"}};
    psp_ui_media_set_tracks(&owner, audio, 2u, 0, captions, 1u, 0);
    PspUiMediaState copy = owner;
    memcpy(&before, &presentation, sizeof(before));
    PspUiMediaPressQueue presses = {0};
    PspUiInput input = {.analog_x = 128, .analog_y = 128, .elapsed_ms = 16};
    bool detached = true;

    /* Play/pause leaves the presentation alone: the copy keeps borrowing. */
    input.pressed = input.held = PSP_UI_BUTTON_CONFIRM;
    PspUiMediaIntent intent = psp_ui_media_update_detached(
        &copy, &own, &input, &detached);
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_PLAY_PAUSE && !detached
          && copy.presentation == &presentation);

    /* Triangle opens the menu on the copy's own presentation. */
    static const uint32_t sequence[] = {
        PSP_UI_BUTTON_TOOLBAR, PSP_UI_BUTTON_DOWN, PSP_UI_BUTTON_CONFIRM,
        PSP_UI_BUTTON_RELOAD
    };
    PspUiMediaIntent last = {0};
    for (size_t at = 0; at < sizeof(sequence) / sizeof(sequence[0]); at++) {
        input.pressed = input.held = sequence[at];
        intent = psp_ui_media_update_detached(&copy, &own, &input, &detached);
        CHECK(detached && copy.presentation == &own);
        CHECK(psp_ui_media_press_queue_push(&presses, sequence[at]));
        if (intent.action != PSP_UI_MEDIA_ACTION_NONE) last = intent;
        if (at == 0) CHECK(own.track_menu_open && !presentation.track_menu_open);
        if (at == 1) CHECK(own.track_menu_selection == 1u);
        if (at == 2) CHECK(intent.action
                               == PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK
                           && intent.track_index == 1u
                           && !own.track_menu_open);
    }
    /* Square turned the captions off and remembered the track. */
    CHECK(last.action == PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK
          && last.track_index == UINT8_MAX
          && strcmp(own.last_subtitle_label, "English (auto)") == 0);
    CHECK(memcmp(&presentation, &before, sizeof(before)) == 0);

    /* The owner applies the same presses and agrees with what was shown. */
    PspUiMediaMailbox mailbox = {0};
    psp_ui_media_press_queue_settle(&presses, &owner, &mailbox);
    CHECK(presses.count == 0u);
    CHECK(mailbox.command.action == last.action
          && mailbox.command.track_index == last.track_index);
    CHECK(presentation.track_menu_open == own.track_menu_open
          && presentation.track_menu_tab == own.track_menu_tab
          && presentation.track_menu_selection == own.track_menu_selection
          && presentation.automatic_next == own.automatic_next
          && strcmp(presentation.last_subtitle_label,
                    own.last_subtitle_label) == 0);

    /* A full queue refuses the press, so the copy must not take it. */
    for (unsigned at = 0; at < PSP_UI_MEDIA_PRESS_LIMIT; at++)
        CHECK(psp_ui_media_press_queue_push(&presses, PSP_UI_BUTTON_DOWN));
    CHECK(!psp_ui_media_press_queue_push(&presses, PSP_UI_BUTTON_DOWN));
    return true;
}

/* One press during a supervised media open, as both threads take it: the
   supervisor's tick (route MEDIA) shows it on its copy; the browser loop's
   next frame samples the same pad, where the button is still down and new
   against that loop's previous buttons, and keeps the edge only when
   psp_input_loop_edges gives it the pad (psp_script_main.c); the copy's
   refresh applies the queue to the owner and takes the copy afresh. Every
   action the owner would execute is counted. */
static bool media_open_frame(
    PspUiMediaState *owner, PspUiMediaState *copy,
    PspUiMediaPresentation *own, PspUiMediaPressQueue *queue,
    uint32_t pressed, PspUiMediaState *shown, unsigned *actions,
    PspUiMediaIntent *last)
{
    PspUiMediaIntent intent = {0};
    CHECK(psp_ui_media_supervisor_press(copy, own, queue, pressed, &intent));
    CHECK(intent.visual_changed);
    *shown = *copy;
    PspUiInput loop = {.held = pressed, .pressed = pressed,
                       .analog_x = 128, .analog_y = 128, .elapsed_ms = 16};
    if (psp_input_loop_edges(true, false, true) != PSP_INPUT_EDGES_PAD)
        loop.pressed = 0;
    intent = psp_ui_media_update(owner, &loop);
    if (intent.action != PSP_UI_MEDIA_ACTION_NONE) {
        (*actions)++;
        *last = intent;
    }
    PspUiMediaMailbox mailbox = {0};
    psp_ui_media_press_queue_settle(queue, owner, &mailbox);
    intent = mailbox.command.action != PSP_UI_MEDIA_ACTION_NONE
        ? mailbox.command : mailbox.timeline;
    if (intent.action != PSP_UI_MEDIA_ACTION_NONE) {
        (*actions)++;
        *last = intent;
    }
    CHECK(queue->count == 0u);
    *copy = *owner;
    return true;
}

/* The copy keeps, after its refresh, what it showed for the press. */
static bool media_copy_kept(const PspUiMediaState *shown,
                            const PspUiMediaState *copy)
{
    const PspUiMediaPresentation *a = shown->presentation;
    const PspUiMediaPresentation *b = copy->presentation;
    return shown->controls_visible == copy->controls_visible
        && a->track_menu_open == b->track_menu_open
        && a->track_menu_tab == b->track_menu_tab
        && a->track_menu_selection == b->track_menu_selection;
}

/* During a media open the loading supervisor and the browser loop both
   sample the pad. Each press must reach the owner's player once: one Down
   in the queue menu while the next entry opens, or in the track menu while
   a long rewind reopens the decoder, moves one row, and the Cross after it
   chooses that row once. A press that does not detach the copy (one that
   only shows the controls) still reaches the owner, so the refreshed copy
   keeps showing it. */
static bool test_media_open_press_has_one_owner(void)
{
    static PspUiMediaPresentation p, own;
    PspUiMediaState owner;
    psp_ui_media_init(&owner);
    psp_ui_media_bind_presentation(&owner, &p);
    psp_ui_media_set(&owner, true, false, false, UINT64_C(0),
                     UINT64_C(60000000), "Queue entry");
    psp_ui_media_set_resolving(&owner, "Opening video");
    p.queue_active = p.queue_next = true;
    p.queue_count = 6;
    p.queue_position = 1;
    PspUiMediaState copy = owner, shown;
    PspUiMediaPressQueue queue = {0};
    PspUiMediaIntent last = {0};
    unsigned actions = 0;

    /* Triangle opens the queue menu at the first upcoming entry. */
    CHECK(media_open_frame(&owner, &copy, &own, &queue,
                           PSP_UI_BUTTON_TOOLBAR, &shown, &actions, &last));
    CHECK(p.track_menu_open && p.track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE);
    CHECK(media_copy_kept(&shown, &copy));
    unsigned row = p.track_menu_selection;
    CHECK(row == PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 1u);

    /* One Down: one row, on the owner and on what the copy shows. */
    CHECK(media_open_frame(&owner, &copy, &own, &queue,
                           PSP_UI_BUTTON_DOWN, &shown, &actions, &last));
    CHECK(shown.presentation->track_menu_selection == row + 1u);
    CHECK(p.track_menu_selection == row + 1u);
    CHECK(media_copy_kept(&shown, &copy));

    /* Cross chooses that entry, once. */
    CHECK(actions == 0u);
    CHECK(media_open_frame(&owner, &copy, &own, &queue,
                           PSP_UI_BUTTON_CONFIRM, &shown, &actions, &last));
    CHECK(actions == 1u && last.action == PSP_UI_MEDIA_ACTION_QUEUE_SELECT
          && last.track_index
                 == row + 1u - PSP_UI_MEDIA_QUEUE_CONTROL_ROWS);

    /* A long rewind reopens the decoder: the track menu stays usable. */
    static PspUiMediaPresentation rp, rown;
    PspUiMediaState rewind;
    psp_ui_media_init(&rewind);
    psp_ui_media_bind_presentation(&rewind, &rp);
    psp_ui_media_set(&rewind, true, true, false, UINT64_C(95000000),
                     UINT64_C(600000000), "Rewind");
    const PspUiMediaTrack audio[] = {{"English"}, {"Deutsch"}, {"Español"}};
    psp_ui_media_set_tracks(&rewind, audio, 3u, 0, NULL, 0u, 0);
    psp_ui_media_set_resolving(&rewind, "Seeking video");
    psp_ui_media_commit_seek(&rewind, UINT64_C(20000000));
    CHECK(rewind.resolving && rewind.seek_in_progress);
    PspUiMediaState rcopy = rewind;
    actions = 0;
    CHECK(media_open_frame(&rewind, &rcopy, &rown, &queue,
                           PSP_UI_BUTTON_TOOLBAR, &shown, &actions, &last));
    CHECK(rp.track_menu_open && rp.track_menu_tab == PSP_UI_MEDIA_TAB_AUDIO
          && rp.track_menu_selection == 0u);
    CHECK(media_open_frame(&rewind, &rcopy, &rown, &queue,
                           PSP_UI_BUTTON_DOWN, &shown, &actions, &last));
    CHECK(shown.presentation->track_menu_selection == 1u);
    CHECK(rp.track_menu_selection == 1u);
    CHECK(media_copy_kept(&shown, &rcopy));
    CHECK(media_open_frame(&rewind, &rcopy, &rown, &queue,
                           PSP_UI_BUTTON_CONFIRM, &shown, &actions, &last));
    CHECK(actions == 1u
          && last.action == PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK
          && last.track_index == 1u);

    /* Up with the menu closed only shows the controls: the copy keeps
       borrowing, and the owner still takes the press. */
    rewind.controls_visible = false;
    rewind.controls_enabled = false;
    rcopy = rewind;
    CHECK(!rp.track_menu_open);
    CHECK(media_open_frame(&rewind, &rcopy, &rown, &queue,
                           PSP_UI_BUTTON_UP, &shown, &actions, &last));
    CHECK(shown.presentation == &rp && shown.controls_visible);
    CHECK(rewind.controls_visible && media_copy_kept(&shown, &rcopy));
    CHECK(actions == 1u);

    /* The loop's own pad edges are back once no supervised media scope
       holds them. */
    CHECK(psp_input_loop_edges(false, false, true) == PSP_INPUT_EDGES_PAD);
    CHECK(psp_input_loop_edges(true, false, false) == PSP_INPUT_EDGES_PAD);
    CHECK(psp_input_loop_edges(true, true, true)
          == PSP_INPUT_EDGES_FORWARDED);

    /* A full queue: the copy takes no press, so the two still agree. */
    for (unsigned at = 0; at < PSP_UI_MEDIA_PRESS_LIMIT; at++)
        CHECK(psp_ui_media_press_queue_push(&queue, PSP_UI_BUTTON_DOWN));
    PspUiMediaState before = rcopy;
    PspUiMediaIntent refused = {0};
    CHECK(!psp_ui_media_supervisor_press(&rcopy, &rown, &queue,
                                         PSP_UI_BUTTON_TOOLBAR, &refused));
    CHECK(memcmp(&before, &rcopy, sizeof(before)) == 0
          && !refused.visual_changed);
    return true;
}

/* The same scope over an audio-only open (an MP3 or a station entry of a
   queue, whose listening view keeps its controls up): one Down in the
   queue menu moves one row on the owner and on what the copy shows, and
   the Cross after it chooses that row once. */
static bool test_media_open_press_has_one_owner_audio_only(void)
{
    static PspUiMediaPresentation p, own;
    memset(&own, 0, sizeof(own));
    PspUiMediaState owner;
    psp_ui_media_init(&owner);
    psp_ui_media_bind_presentation(&owner, &p);
    psp_ui_media_set(&owner, true, false, false, 0, 0, "Station entry");
    psp_ui_media_set_audio(&owner, true, "Dance", "radio.example", false,
                           false);
    psp_ui_media_set_resolving(&owner, "Opening audio");
    CHECK(owner.visible && owner.audio_only && owner.resolving);
    p.queue_active = p.queue_next = true;
    p.queue_count = 4;
    p.queue_position = 1;
    PspUiMediaState copy = owner, shown;
    PspUiMediaPressQueue queue = {0};
    PspUiMediaIntent last = {0};
    unsigned actions = 0;

    CHECK(media_open_frame(&owner, &copy, &own, &queue,
                           PSP_UI_BUTTON_TOOLBAR, &shown, &actions, &last));
    CHECK(p.track_menu_open && p.track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE);
    unsigned row = p.track_menu_selection;
    CHECK(row == PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 1u);
    CHECK(media_open_frame(&owner, &copy, &own, &queue,
                           PSP_UI_BUTTON_DOWN, &shown, &actions, &last));
    CHECK(shown.presentation->track_menu_selection == row + 1u);
    CHECK(p.track_menu_selection == row + 1u);
    CHECK(media_copy_kept(&shown, &copy));
    CHECK(actions == 0u);
    CHECK(media_open_frame(&owner, &copy, &own, &queue,
                           PSP_UI_BUTTON_CONFIRM, &shown, &actions, &last));
    CHECK(actions == 1u && last.action == PSP_UI_MEDIA_ACTION_QUEUE_SELECT
          && last.track_index
                 == row + 1u - PSP_UI_MEDIA_QUEUE_CONTROL_ROWS);
    CHECK(!p.track_menu_open && owner.audio_only);
    return true;
}

/* A command chosen during a slow media open waits for the open's end; the
   loading panel says so at once on the supervisor's copy, keeps saying so
   on the owner's player once the press reaches it (and so on every copy
   taken afresh), and drops the note when the command is handed over or a
   new open starts. Timeline presses park nothing. */
static bool test_media_parked_command_note(void)
{
    enum { W = 480, H = 272 };
    static uint16_t plain[W * H], noted[W * H];
    static PspUiMediaPresentation p, own;
    PspUiMediaState owner;
    psp_ui_media_init(&owner);
    psp_ui_media_bind_presentation(&owner, &p);
    psp_ui_media_set(&owner, true, false, false, UINT64_C(0),
                     UINT64_C(60000000), "Queue entry");
    psp_ui_media_set_resolving(&owner, "Opening video");
    p.queue_active = p.queue_next = true;
    p.queue_count = 6;
    p.queue_position = 1;
    CHECK(psp_ui_media_parked_note(PSP_UI_MEDIA_ACTION_NONE) == NULL
          && psp_ui_media_parked_note(PSP_UI_MEDIA_ACTION_PLAY_PAUSE) == NULL
          && psp_ui_media_parked_note(PSP_UI_MEDIA_ACTION_SEEK) == NULL
          && psp_ui_media_parked_note(PSP_UI_MEDIA_ACTION_PREVIEW_SEEK) == NULL);
    CHECK(strcmp(psp_ui_media_parked_note(PSP_UI_MEDIA_ACTION_NEXT),
                 "Next video after this opens") == 0
          && strcmp(psp_ui_media_parked_note(PSP_UI_MEDIA_ACTION_QUEUE_SELECT),
                    "Chosen video plays after this opens") == 0
          && strcmp(psp_ui_media_parked_note(PSP_UI_MEDIA_ACTION_CLOSE),
                    "Closes after this opens") == 0);
    psp_ui_media_composite(&owner, plain, W, H, W);

    PspUiMediaState copy = owner;
    PspUiMediaPressQueue queue = {0};
    PspUiMediaIntent intent = {0};
    CHECK(psp_ui_media_supervisor_press(&copy, &own, &queue,
                                        PSP_UI_BUTTON_TOOLBAR, &intent));
    CHECK(psp_ui_media_supervisor_press(&copy, &own, &queue,
                                        PSP_UI_BUTTON_CONFIRM, &intent));
    /* The menu closed on the chosen entry; the copy says it waits. */
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_QUEUE_SELECT
          && intent.visual_changed);
    CHECK(copy.presentation == &own
          && own.parked_action == PSP_UI_MEDIA_ACTION_QUEUE_SELECT
          && !own.track_menu_open);
    CHECK(p.parked_action == PSP_UI_MEDIA_ACTION_NONE);
    psp_ui_media_composite(&copy, noted, W, H, W);
    CHECK(memcmp(plain, noted, sizeof(plain)) != 0);

    /* The refresh hands the press to the owner: its player has the note,
       and the fresh copy shows it borrowing the owner's presentation. */
    PspUiMediaMailbox mailbox = {0};
    psp_ui_media_press_queue_settle(&queue, &owner, &mailbox);
    CHECK(mailbox.command.action == PSP_UI_MEDIA_ACTION_QUEUE_SELECT);
    CHECK(p.parked_action == PSP_UI_MEDIA_ACTION_QUEUE_SELECT);
    copy = owner;
    static uint16_t refreshed[W * H];
    psp_ui_media_composite(&copy, refreshed, W, H, W);
    CHECK(memcmp(noted, refreshed, sizeof(noted)) == 0);

    /* A 240p retry inside the same open keeps it; the hand-over ends it. */
    psp_ui_media_set_resolving(&owner, "Opening video");
    CHECK(p.parked_action == PSP_UI_MEDIA_ACTION_QUEUE_SELECT);
    psp_ui_media_clear_parked(&owner);
    CHECK(p.parked_action == PSP_UI_MEDIA_ACTION_NONE);
    psp_ui_media_composite(&owner, refreshed, W, H, W);
    CHECK(memcmp(plain, refreshed, sizeof(plain)) == 0);

    /* A fresh open starts without one. */
    p.parked_action = PSP_UI_MEDIA_ACTION_NEXT;
    psp_ui_media_set(&owner, true, true, false, UINT64_C(0),
                     UINT64_C(60000000), "Queue entry");
    owner.resolving = false;
    psp_ui_media_set_resolving(&owner, "Opening video");
    CHECK(p.parked_action == PSP_UI_MEDIA_ACTION_NONE);

    /* During a rewind's reopen, where the panel shows no cancel hint, the
       note still shows. */
    static PspUiMediaPresentation rp, rown;
    PspUiMediaState rewind;
    psp_ui_media_init(&rewind);
    psp_ui_media_bind_presentation(&rewind, &rp);
    psp_ui_media_set(&rewind, true, true, false, UINT64_C(95000000),
                     UINT64_C(600000000), "Rewind");
    const PspUiMediaTrack audio[] = {{"English"}, {"Deutsch"}};
    psp_ui_media_set_tracks(&rewind, audio, 2u, 0, NULL, 0u, 0);
    psp_ui_media_set_resolving(&rewind, "Seeking video");
    psp_ui_media_commit_seek(&rewind, UINT64_C(20000000));
    CHECK(rewind.seek_in_progress);
    psp_ui_media_composite(&rewind, plain, W, H, W);
    PspUiMediaState rcopy = rewind;
    CHECK(psp_ui_media_supervisor_press(&rcopy, &rown, &queue,
                                        PSP_UI_BUTTON_TOOLBAR, &intent));
    CHECK(psp_ui_media_supervisor_press(&rcopy, &rown, &queue,
                                        PSP_UI_BUTTON_DOWN, &intent));
    CHECK(psp_ui_media_supervisor_press(&rcopy, &rown, &queue,
                                        PSP_UI_BUTTON_CONFIRM, &intent));
    CHECK(intent.action == PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK
          && rown.parked_action == PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK);
    rcopy.presentation->track_menu_open = false;
    psp_ui_media_composite(&rcopy, noted, W, H, W);
    rown.parked_action = PSP_UI_MEDIA_ACTION_NONE;
    psp_ui_media_composite(&rcopy, refreshed, W, H, W);
    CHECK(memcmp(noted, refreshed, sizeof(noted)) != 0);
    queue.count = 0;
    psp_ui_media_clear_parked(NULL);
    return true;
}

/* One frame of a media open with the owner's mailbox, as
   psp_work_cooperate_refresh_media keeps it: the supervisor's copy takes
   each press, the refresh settles the queue into the mailbox and hands the
   timeline action to the session, and the copy is taken afresh. `presses`
   all arrive inside one blocking primitive (one refresh). */
static bool media_open_mailbox_frame(
    PspUiMediaState *owner, PspUiMediaState *copy,
    PspUiMediaPresentation *own, PspUiMediaPressQueue *queue,
    PspUiMediaMailbox *mailbox, const uint32_t *presses, unsigned count,
    PspUiMediaIntent *handed)
{
    for (unsigned at = 0; at < count; at++) {
        PspUiMediaIntent shown = {0};
        CHECK(psp_ui_media_supervisor_press(copy, own, queue, presses[at],
                                            &shown));
    }
    psp_ui_media_press_queue_settle(queue, owner, mailbox);
    CHECK(queue->count == 0u);
    if (psp_ui_media_timeline_action(mailbox->timeline.action)) {
        *handed = mailbox->timeline;
        mailbox->timeline = (PspUiMediaIntent) {0};
    }
    *copy = *owner;
    return true;
}

/* Review finding MS-2: during a media open the queue, track and other
   commands wait for the scope's end, while timeline presses are handed to
   the session at each refresh. With one mailbox entry, a timeline press
   after a command (Right after choosing a track during a long rewind's
   reopen) replaced the waiting command, which was then never carried out;
   so did one in the same batch. The command must reach the scope's end,
   and the timeline press must still be handed over. */
static bool test_media_open_command_outlasts_later_presses(void)
{
    const PspUiMediaTrack audio[] = {{"English"}, {"Deutsch"}, {"Español"}};
    for (unsigned batched = 0; batched < 2u; batched++) {
        static PspUiMediaPresentation p, own;
        memset(&own, 0, sizeof(own));
        PspUiMediaState owner;
        psp_ui_media_init(&owner);
        psp_ui_media_bind_presentation(&owner, &p);
        psp_ui_media_set(&owner, true, true, false, UINT64_C(95000000),
                         UINT64_C(600000000), "Rewind");
        psp_ui_media_set_tracks(&owner, audio, 3u, 0, NULL, 0u, 0);
        psp_ui_media_set_resolving(&owner, "Seeking video");
        psp_ui_media_commit_seek(&owner, UINT64_C(20000000));
        psp_ui_media_set_continuation(&owner, UINT64_C(20000000),
                                      UINT64_C(600000000), true);
        CHECK(owner.resolving && owner.seek_in_progress
              && owner.seek_enabled);
        PspUiMediaState copy = owner;
        PspUiMediaPressQueue queue = {0};
        PspUiMediaMailbox mailbox = {0};
        PspUiMediaIntent handed = {0};
        /* Triangle, Down, Cross: the second audio track; then Right. */
        const uint32_t presses[] = {
            PSP_UI_BUTTON_TOOLBAR, PSP_UI_BUTTON_DOWN,
            PSP_UI_BUTTON_CONFIRM, PSP_UI_BUTTON_RIGHT
        };
        if (batched) {
            CHECK(media_open_mailbox_frame(&owner, &copy, &own, &queue,
                                           &mailbox, presses, 4u, &handed));
        } else {
            for (unsigned at = 0; at < 4u; at++)
                CHECK(media_open_mailbox_frame(&owner, &copy, &own, &queue,
                                               &mailbox, &presses[at], 1u,
                                               &handed));
        }
        printf("media open, %s: handed %d at %llu us, waiting %d track %u\n",
               batched ? "one batch" : "one refresh each",
               (int) handed.action, (unsigned long long) handed.seek_time_us,
               (int) mailbox.command.action,
               (unsigned) mailbox.command.track_index);
        /* Right previewed 10 s on, and the session got it at the refresh. */
        CHECK(handed.action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK
              && handed.seek_time_us == UINT64_C(30000000));
        /* The track choice still waits for the end of the open. */
        CHECK(mailbox.command.action
                  == PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK
              && mailbox.command.track_index == 1u);
        CHECK(mailbox.timeline.action == PSP_UI_MEDIA_ACTION_NONE);
    }
    return true;
}

/* What each open-phase event does to the owner on the browser thread
   (psp_media_apply_active_projection) while the next queue entry, a live
   HLS stream, opens: the lifecycle is projected again, the live window
   gets no timeline, and the loading progress moves. The supervisor's copy
   was taken at the refresh before it, so its next press lands on a copy
   that is one projection behind the owner. */
static void media_open_live_reproject(PspUiMediaState *owner,
                                      unsigned progress)
{
    const PspMediaUiProjection opening = {
        .mode = PSP_MEDIA_UI_OPENING, .visible = true, .show_progress = true
    };
    psp_ui_media_apply_projection(owner, &opening);
    owner->live = true;
    owner->seek_enabled = false;
    psp_ui_media_set_resolving_progress(owner, "Loading...", progress);
}

/* Polish T9: the queue menu during a live entry's open, with the owner
   projected again between every two presses (each refresh lands between
   the supervisor's presses). Each press reaches the owner once and
   agrees with what the copy showed; the queue choice waits for the end of
   the open; and the timeline presses that follow it, which a live window
   cannot take, neither reach the session nor replace that choice. */
static bool test_media_open_live_entry_reprojected_between_presses(void)
{
    static PspUiMediaPresentation p, own;
    memset(&own, 0, sizeof(own));
    PspUiMediaState owner;
    psp_ui_media_init(&owner);
    psp_ui_media_bind_presentation(&owner, &p);
    psp_ui_media_set(&owner, true, false, false, 0, 0, "Live entry");
    psp_ui_media_set_resolving(&owner, "Live entry");
    p.queue_active = p.queue_next = true;
    p.queue_count = 6;
    p.queue_position = 1;
    PspUiMediaState copy = owner, shown;
    PspUiMediaPressQueue queue = {0};
    PspUiMediaMailbox mailbox = {0};
    PspUiMediaIntent handed = {0};
    unsigned progress = 100u;

    /* Triangle opens the queue menu at the first upcoming entry. */
    const uint32_t triangle = PSP_UI_BUTTON_TOOLBAR;
    CHECK(media_open_mailbox_frame(&owner, &copy, &own, &queue, &mailbox,
                                   &triangle, 1u, &handed));
    media_open_live_reproject(&owner, progress += 100u);
    CHECK(p.track_menu_open && p.track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE);
    unsigned row = p.track_menu_selection;
    CHECK(row == PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 1u);

    /* Down, then Right (the menu has no use for it): one row on both, as
       the loop's own edges stay off for the supervised scope. */
    const uint32_t moves[] = {PSP_UI_BUTTON_DOWN, PSP_UI_BUTTON_RIGHT};
    for (unsigned at = 0; at < 2u; at++) {
        PspUiMediaIntent seen = {0};
        CHECK(psp_ui_media_supervisor_press(&copy, &own, &queue, moves[at],
                                            &seen));
        shown = copy;
        PspUiInput loop = {.held = moves[at], .pressed = moves[at],
                           .analog_x = 128, .analog_y = 128,
                           .elapsed_ms = 16};
        if (psp_input_loop_edges(true, false, true) != PSP_INPUT_EDGES_PAD)
            loop.pressed = 0;
        CHECK(psp_ui_media_update(&owner, &loop).action
              == PSP_UI_MEDIA_ACTION_NONE);
        CHECK(media_open_mailbox_frame(&owner, &copy, &own, &queue,
                                       &mailbox, NULL, 0u, &handed));
        media_open_live_reproject(&owner, progress += 100u);
        CHECK(media_copy_kept(&shown, &copy));
        CHECK(p.track_menu_selection == row + 1u);
    }

    /* Cross chooses that entry; it waits for the end of the open. */
    const uint32_t cross = PSP_UI_BUTTON_CONFIRM;
    CHECK(media_open_mailbox_frame(&owner, &copy, &own, &queue, &mailbox,
                                   &cross, 1u, &handed));
    media_open_live_reproject(&owner, progress += 100u);
    CHECK(!p.track_menu_open);
    CHECK(mailbox.command.action == PSP_UI_MEDIA_ACTION_QUEUE_SELECT
          && mailbox.command.track_index
                 == row + 1u - PSP_UI_MEDIA_QUEUE_CONTROL_ROWS);

    /* Timeline presses after it (Right, Left, Cross), one refresh each and
       then in one batch: the live window has no timeline and nothing
       plays yet, so none is handed to the session, and the queue choice
       still waits. (R and L here are Next and Previous, commands of
       their own: the newest command wins.) */
    const uint32_t timeline[] = {
        PSP_UI_BUTTON_RIGHT, PSP_UI_BUTTON_LEFT, PSP_UI_BUTTON_CONFIRM
    };
    for (unsigned at = 0; at < 3u; at++) {
        CHECK(media_open_mailbox_frame(&owner, &copy, &own, &queue,
                                       &mailbox, &timeline[at], 1u,
                                       &handed));
        media_open_live_reproject(&owner, progress += 100u);
    }
    CHECK(media_open_mailbox_frame(&owner, &copy, &own, &queue, &mailbox,
                                   timeline, 3u, &handed));
    printf("live entry open: handed %d, waiting %d entry %u, row %u\n",
           (int) handed.action, (int) mailbox.command.action,
           (unsigned) mailbox.command.track_index, row + 1u);
    CHECK(handed.action == PSP_UI_MEDIA_ACTION_NONE);
    CHECK(mailbox.timeline.action == PSP_UI_MEDIA_ACTION_NONE);
    CHECK(mailbox.command.action == PSP_UI_MEDIA_ACTION_QUEUE_SELECT
          && mailbox.command.track_index
                 == row + 1u - PSP_UI_MEDIA_QUEUE_CONTROL_ROWS);
    CHECK(owner.live && !owner.seek_preview_active);
    return true;
}

/* What psp_media_open does to the owner when the playback pipeline is
   created (stage=open-complete): the open's last loading phase, with its
   duration and progress. */
static void media_open_complete(PspUiMediaState *owner, const char *title,
                                uint64_t duration_us)
{
    psp_ui_media_continue_resolving(owner, title);
    owner->duration_us = duration_us;
    psp_ui_media_set_resolving_progress(owner, "Loading...", 920u);
}

/* User decision Q9 (2026-11-11): a track or queue menu open when the media
   open completes stays open, on its tab and highlighted row, so a Cross
   meant for that row picks it. Before, the open-complete phase closed the
   menu like a fresh open, and the Cross that followed reached the
   timeline as play/pause. Two opens: the next queue entry, and a long
   rewind's reopen with the audio-track menu. */
static bool test_media_open_complete_keeps_open_menu(void)
{
    const PspUiMediaTrack audio[] = {{"English"}, {"Deutsch"}, {"Español"}};
    for (unsigned rewind = 0; rewind < 2u; rewind++) {
        static PspUiMediaPresentation p, own;
        memset(&p, 0, sizeof(p));
        memset(&own, 0, sizeof(own));
        PspUiMediaState owner;
        psp_ui_media_init(&owner);
        psp_ui_media_bind_presentation(&owner, &p);
        if (rewind) {
            psp_ui_media_set(&owner, true, true, false, UINT64_C(95000000),
                             UINT64_C(600000000), "Rewind");
            psp_ui_media_set_tracks(&owner, audio, 3u, 0, NULL, 0u, 0);
            psp_ui_media_set_resolving(&owner, "Seeking video");
            psp_ui_media_commit_seek(&owner, UINT64_C(20000000));
        } else {
            psp_ui_media_set(&owner, true, false, false, 0, 0, "Entry");
            psp_ui_media_set_resolving(&owner, "Entry");
            p.queue_active = p.queue_next = true;
            p.queue_count = 6;
            p.queue_position = 1;
        }
        PspUiMediaState copy = owner;
        PspUiMediaPressQueue queue = {0};
        PspUiMediaMailbox mailbox = {0};
        PspUiMediaIntent handed = {0};
        /* Triangle opens the menu; Down highlights the next row. */
        const uint32_t moves[] = {PSP_UI_BUTTON_TOOLBAR, PSP_UI_BUTTON_DOWN};
        CHECK(media_open_mailbox_frame(&owner, &copy, &own, &queue,
                                       &mailbox, moves, 2u, &handed));
        unsigned tab = rewind ? PSP_UI_MEDIA_TAB_AUDIO : PSP_UI_MEDIA_TAB_QUEUE;
        unsigned row = rewind ? 1u : PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 2u;
        CHECK(p.track_menu_open && p.track_menu_tab == tab
              && p.track_menu_selection == row);

        /* The pipeline is created; the next refresh copies the owner. */
        media_open_complete(&owner, rewind ? "Rewind" : "Entry",
                            UINT64_C(600000000));
        if (rewind) psp_ui_media_commit_seek(&owner, UINT64_C(20000000));
        copy = owner;
        printf("media open complete, %s: menu %s tab %u row %u\n",
               rewind ? "rewind" : "queue entry",
               p.track_menu_open ? "open" : "closed",
               (unsigned) p.track_menu_tab,
               (unsigned) p.track_menu_selection);
        CHECK(owner.resolving && p.track_menu_open
              && p.track_menu_tab == tab && p.track_menu_selection == row);

        /* Cross picks the highlighted row; it waits for the end of the
           open, and nothing reaches the timeline. */
        const uint32_t cross = PSP_UI_BUTTON_CONFIRM;
        CHECK(media_open_mailbox_frame(&owner, &copy, &own, &queue,
                                       &mailbox, &cross, 1u, &handed));
        printf("media open complete, %s: Cross gave command %d index %u, "
               "handed %d\n", rewind ? "rewind" : "queue entry",
               (int) mailbox.command.action,
               (unsigned) mailbox.command.track_index, (int) handed.action);
        CHECK(handed.action == PSP_UI_MEDIA_ACTION_NONE
              && mailbox.timeline.action == PSP_UI_MEDIA_ACTION_NONE);
        if (rewind)
            CHECK(mailbox.command.action
                      == PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK
                  && mailbox.command.track_index == 1u);
        else
            CHECK(mailbox.command.action == PSP_UI_MEDIA_ACTION_QUEUE_SELECT
                  && mailbox.command.track_index
                         == row - PSP_UI_MEDIA_QUEUE_CONTROL_ROWS);
        CHECK(!p.track_menu_open);

        /* A fresh open still closes the old pipeline's menu. */
        psp_ui_media_set(&owner, true, true, false, 0, UINT64_C(600000000),
                         "Playing");
        PspUiInput triangle = {.pressed = PSP_UI_BUTTON_TOOLBAR,
                               .held = PSP_UI_BUTTON_TOOLBAR,
                               .analog_x = 128, .analog_y = 128,
                               .elapsed_ms = 16};
        (void) psp_ui_media_update(&owner, &triangle);
        CHECK(p.track_menu_open);
        psp_ui_media_set_resolving(&owner, "Next");
        CHECK(!p.track_menu_open);
    }
    return true;
}

/* An X press offered as the Details strip's Play during a pending load:
   when the preview refuses it, an unsupervised load drops it like every
   other press instead of activating the incumbent page. */
static bool test_details_press_during_pending_load(void)
{
    for (unsigned forwarded = 0; forwarded < 2u; forwarded++) {
        for (unsigned played = 0; played < 2u; played++) {
            PspUiState ui;
            psp_ui_init(&ui);
            psp_ui_set_loading(&ui, true, -1);
            psp_ui_show_video_details(&ui, "Fixture title", "Fixture channel");
            ui.cursor_visible = false;
            ui.focus_repeat_direction = 1;
            PspUiInput input = { .pressed = PSP_UI_BUTTON_CONFIRM,
                                 .held = PSP_UI_BUTTON_CONFIRM, .analog_x = 128,
                                 .analog_y = 128, .elapsed_ms = 16 };
            CHECK(psp_ui_loading_input(&ui, &input, forwarded != 0u, false)
                  == PSP_UI_LOAD_INPUT_DETAILS);
            PspUiIntent intent = psp_ui_update(&ui, &input);
            CHECK(intent.action == PSP_UI_ACTION_ACTIVATE);
            ui.focus_repeat_direction = 1;
            psp_ui_finish_details_press(&ui, &intent, forwarded != 0u, played != 0u);
            if (played || !forwarded) CHECK(intent.action == PSP_UI_ACTION_NONE);
            else CHECK(intent.action == PSP_UI_ACTION_ACTIVATE);
            CHECK((ui.focus_repeat_direction == 0) == (!played && !forwarded));
        }
    }
    /* Not under the strip, or with the player up: the ordinary rule. */
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiInput input = { .pressed = PSP_UI_BUTTON_CONFIRM, .held = PSP_UI_BUTTON_CONFIRM };
    CHECK(psp_ui_loading_input(&ui, &input, false, false) == PSP_UI_LOAD_INPUT_PENDING
          && input.pressed == 0 && input.held == 0);
    psp_ui_set_loading(&ui, true, -1);
    psp_ui_show_video_details(&ui, "Fixture title", "Fixture channel");
    input.pressed = PSP_UI_BUTTON_CONFIRM;
    CHECK(psp_ui_loading_input(&ui, &input, true, true) == PSP_UI_LOAD_INPUT_PENDING
          && input.pressed == PSP_UI_BUTTON_CONFIRM);
    input.pressed = PSP_UI_BUTTON_CANCEL | PSP_UI_BUTTON_CONFIRM;
    CHECK(psp_ui_loading_input(&ui, &input, false, false) == PSP_UI_LOAD_INPUT_CANCEL
          && input.pressed == PSP_UI_BUTTON_CONFIRM);
    return true;
}

static bool test_collection_download_progress(void)
{
    PspUiCollectionsRow row = {0};
    psp_ui_collection_download_progress(&row, 1024, 4096);
    CHECK(row.progress_per_mille == 250 && strcmp(row.trailing, "25%") == 0);
    psp_ui_collection_download_progress(&row, 1024, 0);
    CHECK(row.progress_per_mille == 0 && strcmp(row.trailing, "1 KB") == 0);
    psp_ui_collection_download_progress(&row, 1536 * 1024, 0);
    CHECK(strcmp(row.trailing, "1.5 MB") == 0);
    psp_ui_collection_download_progress(&row, UINT64_MAX, 0);
    CHECK(strcmp(row.trailing, "99999.9 MB") == 0);
    psp_ui_collection_download_progress(&row, 0, 0);
    CHECK(row.trailing[0] == '\0');
    return true;
}

int main(void)
{
    if (!test_portrait_page()) return 1;
    if (!test_collection_download_progress()) return 1;
    if (!test_details_press_during_pending_load()) return 1;
    if (!test_media_open_press_has_one_owner()) return 1;
    if (!test_media_open_press_has_one_owner_audio_only()) return 1;
    if (!test_media_open_command_outlasts_later_presses()) return 1;
    if (!test_media_open_live_entry_reprojected_between_presses()) return 1;
    if (!test_media_open_complete_keeps_open_menu()) return 1;
    if (!test_supervisor_copy_never_writes_presentation()) return 1;
    if (!test_site_blocked_notice_kept_only_while_shown()) return 1;
    if (!test_presentation_setters_store_under_fence()) return 1;
    if (!test_host_label_keeps_the_registrable_end()) return 1;
    if (!test_media_ink_check_follows_glyph_state()) return 1;
    if (!test_media_chrome_warmup_avoids_unused_weight()
        || !test_media_control_ground_exact_colors()) return 1;
    if (!test_queue_square_is_modal()) return 1;
    if (!test_custom_roots_trust_set()) return 1;
    if (!test_square_toggles_captions()
        || !test_slow_open_and_quality_retry_notes()
        || !test_focus_change_shows_hint_bar()) return 1;
    if (!test_opaque_video_bars_match_scalar()
        || !test_title_reuses_the_opaque_menu_storage()
        || !test_menu_feedback_reuses_only_covered_pixels()) return 1;
    if (!test_queue_menu_first_row_repaints()) return 1;
    if (!test_track_focus_retains_header_ink()) return 1;
    if (!test_queue_taller_cache_and_selection()) return 1;
    if (!test_menu_cache_only_tracks_visible_catalogs()) return 1;
    if (!test_playlist_player_controls()) return 1;
    if (!test_suggestions_keep_player_buttons()) return 1;
    if (!test_video_choices()) return 1;
    if (!test_website_font_setting()) return 1;
    if (!test_paywall_scripts_setting()) return 1;
    if (!test_settings_table_and_profile_sync()) return 1;
    if (!test_bool_setting_failures_keep_one_value()
        || !test_web_font_and_night_mode_failures_keep_one_value()
        || !test_boot_and_clock_refresh_keep_engine_value()
        || !test_site_javascript_and_basic_fallback_name_value_in_effect())
        return 1;
    if (!test_player_chapter_timeline_and_menu()
        || !test_media_clockwise_controls_and_pixels()
        || !test_page_activation_activity()
        || !test_focused_action_hint() || !test_signed_out_note()
        || !test_chrome_cache_follows_its_inputs()
        || !test_every_interface_language_fits_the_ui_state()
        || !test_priority_menu_during_page_work()
        || !test_input_mapping_and_menu()
        || !test_wifi_sign_in_suggestion_is_actionable()
        || !test_language_repair_offer()
        || !test_glyph_offer_toast_state_machine()
        || !test_glyph_offer_settings_rows()
        || !test_contextual_failure_recovery_actions()
        || !test_site_information_actions_are_scoped_and_confirmed()
        || !test_time_based_analog_scroll()
        || !test_focus_hold_repeat()
        || !test_page_dark_transform()
        || !test_battery_clock_policy()
        || !test_screen_timeout_setting()
        || !test_page_arrow_keys_setting()
        || !test_device_status_clamp_and_clock_format()
        || !test_wifi_status_bars()
        || !test_legacy_collection_url_classification()
        || !test_native_home_url_classification()
        || !test_status_sentence_case_keeps_acronyms()
        || !test_tab_placeholder_draws_one_letter()
        || !test_analog_cursor_and_drag()
        || !test_autohide_and_loading()
        || !test_navigation_target_replaces_incumbent_address()
        || !test_clamping_and_bounded_state()
        || !test_custom_theme_file_is_bounded_and_atomic()
        || !test_theme_catalog_is_bounded_sorted_and_selectable()
        || !test_panels_draw_the_token_ground()
        || !test_dialogs_follow_the_selected_accent()
        || !test_builtin_danger_colors_read()
        || !test_builtin_on_accent_reads()
        || !test_theme_file_without_danger_derives_one()
        || !test_theme_file_round_trip_keeps_danger()
        || !test_destructive_rows_use_the_danger_color()
        || !test_page_tools_windows_last_row_above_hint()
        || !test_youtube_signin_continue_menu()
        || !test_site_storage_screens()
        || !test_heavy_page_screens()
        || !test_share_menu()
        || !test_microphone_screens()
        || !test_exit_needs_a_second_press()
        || !test_unavailable_permission_rows_explain()
        || !test_page_chrome_holds_its_edge_over_a_light_page()
        || !test_page_fullscreen_first_frame_has_no_chrome()
        || !test_timed_toast_follows_real_time()
        || !test_boot_entrance_becomes_home()
        || !test_cursor_fades_in_and_out()
        || !test_composite_keeps_guards()
        || !test_large_toast_uses_full_psp_width()
        || !test_page_toast_waits_under_menu()
        || !test_options_hide_page_loading_indicator()
        || !test_opaque_chrome_rows_match_visible_surface()
        || !test_startup_views_are_bounded_and_distinct()
        || !test_chrome_normalizes_common_unicode_punctuation()
        || !test_chrome_retains_bounded_unicode_glyphs()
        || !test_chrome_vocabulary_resolves_in_the_shipped_subset()
        || !test_media_controls_and_composite()
        || !test_media_continuation_keeps_the_timeline_live()
        || !test_media_cancel_closes_from_every_state()
        || !test_media_title_uses_unicode_fallback_font()
        || !test_media_play_control_matches_the_page_overlay()
        || !test_media_status_uses_antialiased_chrome_font()
        || !test_media_subtitle_shadow_tracks_regular_glyphs()
        || !test_media_overlay_regions_and_the_32_bit_wrapper()
        || !test_media_audio_listening_view()
        || !test_media_buffering_transition_frames_are_stable()
        || !test_media_subtitle_transition_ground_is_stable()
        || !test_media_timeline_churn_is_bounded()
        || !test_media_subtitle_box_has_hard_opaque_edges()
        || !test_media_chrome_is_stable_across_motion_sequence()
        || !test_media_first_frame_transition_keeps_bottom_ground_stable()
        || !test_media_committed_seek_keeps_timeline_stable()
        || !test_chrome_font_cache_binding_and_refusals()
        || !test_media_progress_mixed_glyph_baseline()
        || !test_kept_status_settles()
        || !test_progress_status_updates_in_place()
        || !test_media_open_status_dismissed_at_scope_end()
        || !test_preview_hint_toast()
        || !test_loading_status_follows_phase()
        || !test_media_parked_command_note()
        || !test_media_title_glyphs_are_retained()
        || !test_loading_progress_ramp_pixels()
        || !test_offline_app_preview_swatch_outline()
        || !test_library_app_strip_outline()
        || !test_native_surfaces_own_the_panel()
        || !test_home_traversal_and_activation()
        || !test_implicit_cursor_handoff()
        || !test_collections_sections_and_deletes()
        || !test_native_motion_budget()) return 1;
    puts("psp-ui-tests: ok");
    return 0;
}

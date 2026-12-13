#include "tilefinch/psp_ui.h"
#include "tilefinch/psp_link_actions.h"
#include "tilefinch/psp_image_decode.h"
#include "tilefinch/psp_image_view.h"
#include "tilefinch/psp_ui_theme.h"
#include "tilefinch/media_failure_message.h"
#include "tilefinch/psp_reader_policy.h"
#include "tilefinch/budget.h"
#include "tilefinch/build_version.h"
#include "tilefinch/glyph_component_store.h"
#include "tilefinch/ui_language.h"
#include "tilefinch/media_capture.h"
#include "tilefinch/platform.h"
#include "tilefinch/diagnostics.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PREVIEW_WIDTH 480
#define PREVIEW_HEIGHT 272

/* The microphone stills: a session the preview opens itself, so the real
   indicator path draws. */
static MediaCaptureVerdict preview_capture_start(void *context,
                                                 MediaCaptureFormat *format)
{
    (void) context;
    (void) format;
    return MEDIA_CAPTURE_GRANTED;
}

static void preview_capture_live(void)
{
    static const TilefinchPlatformServices services = {
        .media_capture_start = preview_capture_start
    };
    tilefinch_platform_set_services(&services);
    uint32_t generation = 0;
    (void) media_capture_session_open(&generation, NULL);
}

static uint16_t preview_rgb565(unsigned red, unsigned green, unsigned blue)
{
    return (uint16_t) (((red * 31u / 255u) << 11)
                       | ((green * 63u / 255u) << 5)
                       | (blue * 31u / 255u));
}

static void preview_rect(uint16_t *frame, int x, int y, int width, int height,
                         uint16_t color)
{
    for (int row = y; row < y + height && row < PREVIEW_HEIGHT; row++) {
        if (row < 0) continue;
        for (int column = x; column < x + width && column < PREVIEW_WIDTH;
             column++) {
            if (column >= 0) {
                frame[(size_t) row * PREVIEW_WIDTH + (size_t) column] = color;
            }
        }
    }
}

/* Every mode that ends by compositing the media overlay over the page. */
static bool preview_media_mode(const char *mode)
{
    return strcmp(mode, "media") == 0
        || strcmp(mode, "media-playing") == 0
        || strcmp(mode, "media-playing-bbb") == 0
        || strcmp(mode, "media-chapters") == 0
        || strcmp(mode, "media-chapter-menu") == 0
        || strcmp(mode, "media-loading") == 0
        || strcmp(mode, "media-loading-slow") == 0
        || strcmp(mode, "media-queue") == 0
        || strcmp(mode, "media-captions") == 0
        || strcmp(mode, "seek") == 0
        || strncmp(mode, "media-error", 11) == 0
        || strncmp(mode, "media-audio-", 12) == 0
        || strcmp(mode, "media-retry") == 0;
}

/* The engine text each failure mode reports, raised the way
   psp_media_raise_error raises it: a recognised failure as its headline and
   details, anything else as the bare text. */
static const char *preview_media_failure(const char *mode)
{
    if (strcmp(mode, "media-error-signin") == 0)
        return "playability: login-required: LOGIN_REQUIRED "
               "(Sign in to confirm you're not a bot)";
    if (strcmp(mode, "media-error-network") == 0)
        return "player: fetch failed: connection timed out";
    if (strcmp(mode, "media-error-memory") == 0)
        return "AV WC 800200D9 (create-module-worker)";
    if (strcmp(mode, "media-error-insecure-audio") == 0)
        return MEDIA_INSECURE_AUDIO_QUESTION;
    if (strcmp(mode, "media-error-insecure-audio-blocked") == 0)
        return MEDIA_INSECURE_AUDIO_BLOCKED;
    return "AV WP 800200D2 (poll-module-worker)";
}

static void preview_media_raise(PspUiMediaState *media, const char *failure)
{
    MediaFailureMessage friendly;
    if (media_failure_message(failure, &friendly))
        psp_ui_media_set_error_reason(
            media, friendly.headline, friendly.details);
    else
        psp_ui_media_set_error(media, failure);
}

/* A mode may end in "@midnight", "@ocean", "@plum", "@ember" or "@light"
   to draw it in that built-in theme instead of the default. */
static bool preview_theme_named(const char *name, BrowserChromeTheme *theme)
{
    static const struct {
        const char *name;
        BrowserChromeTheme theme;
    } themes[] = {
        {"midnight", BROWSER_CHROME_THEME_FINCH},
        {"ocean", BROWSER_CHROME_THEME_OCEAN},
        {"plum", BROWSER_CHROME_THEME_PLUM},
        {"ember", BROWSER_CHROME_THEME_EMBER},
        {"light", BROWSER_CHROME_THEME_LIGHT}
    };
    for (size_t at = 0; at < sizeof(themes) / sizeof(themes[0]); at++) {
        if (strcmp(name, themes[at].name) == 0) {
            *theme = themes[at].theme;
            return true;
        }
    }
    return false;
}

static bool write_ppm(const char *path, const uint16_t *frame)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    fprintf(file, "P6\n%d %d\n255\n", PREVIEW_WIDTH, PREVIEW_HEIGHT);
    for (size_t at = 0; at < PREVIEW_WIDTH * PREVIEW_HEIGHT; at++) {
        uint16_t pixel = frame[at];
        unsigned char rgb[3] = {
            (unsigned char) (((pixel >> 11) & 31u) * 255u / 31u),
            (unsigned char) (((pixel >> 5) & 63u) * 255u / 63u),
            (unsigned char) ((pixel & 31u) * 255u / 31u)
        };
        if (fwrite(rgb, 1, sizeof(rgb), file) != sizeof(rgb)) {
            fclose(file);
            return false;
        }
    }
    return fclose(file) == 0;
}

static bool read_ppm(const char *path, uint16_t *frame)
{
    if (path == NULL || frame == NULL) return false;
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    int width = 0;
    int height = 0;
    int maximum = 0;
    bool valid = fscanf(file, "P6\n%d %d\n%d\n", &width, &height, &maximum)
                     == 3
        && width == PREVIEW_WIDTH && height == PREVIEW_HEIGHT
        && maximum == 255;
    for (size_t at = 0; valid && at < PREVIEW_WIDTH * PREVIEW_HEIGHT; at++) {
        unsigned char rgb[3];
        valid = fread(rgb, 1, sizeof(rgb), file) == sizeof(rgb);
        if (valid) {
            frame[at] = preview_rgb565(rgb[0], rgb[1], rgb[2]);
        }
    }
    if (valid) valid = fgetc(file) == EOF;
    return fclose(file) == 0 && valid;
}

int main(int argc, char **argv)
{
    const char *output = argc > 1 ? argv[1] : "psp-ui-preview.ppm";
    char mode_text[96];
    snprintf(mode_text, sizeof(mode_text), "%s", argc > 2 ? argv[2] : "");
    const char *mode = mode_text;
    bool themed = false;
    BrowserChromeTheme theme = BROWSER_CHROME_THEME_FINCH;
    char *theme_suffix = strrchr(mode_text, '@');
    if (theme_suffix != NULL) {
        *theme_suffix = '\0';
        themed = preview_theme_named(theme_suffix + 1, &theme);
        if (!themed) {
            fprintf(stderr, "unknown preview theme: %s\n", theme_suffix + 1);
            return 1;
        }
    }
    const char *page_frame = argc > 3 ? argv[3] : NULL;
    uint16_t *frame = calloc(PREVIEW_WIDTH * PREVIEW_HEIGHT, sizeof(*frame));
    if (frame == NULL) return 1;

    Budget font_budget;
    FontSet fonts;
    budget_init(&font_budget, 2u * 1024u * 1024u);
    memset(&fonts, 0, sizeof(fonts));
    TilefinchUiTranslation *translation = NULL;
    if (strcmp(mode, "glyph-options-es") == 0 || strcmp(mode, "glyph-options-fr") == 0
        || strcmp(mode, "glyph-options-de") == 0 || strcmp(mode, "glyph-options-pt") == 0) {
        unsigned language = strcmp(mode, "glyph-options-es") == 0 ? 1u
            : strcmp(mode, "glyph-options-fr") == 0 ? 2u
            : strcmp(mode, "glyph-options-de") == 0 ? 3u : TILEFINCH_UI_LANGUAGE_PORTUGUESE;
        char source[1024];
        snprintf(source, sizeof(source), "%s/%s", TILEFINCH_UI_RESOURCE_ROOT,
                 tilefinch_ui_language_spec(language)->resource_key);
        FILE *file = fopen(source, "rb");
        unsigned char bytes[TILEFINCH_UI_TRANSLATION_BYTES + 1];
        size_t length = file ? fread(bytes, 1, sizeof(bytes), file) : 0;
        bool okay = file && !ferror(file);
        if (file && fclose(file) != 0) okay = false;
        if (okay) translation = tilefinch_ui_translation_create(&font_budget, language, bytes, length);
        if (!translation) { free(frame); return 1; }
        tilefinch_ui_translation_bind(translation);
    }
    bool fonts_ready = font_set_load(
        &fonts, &font_budget,
        "fonts/DejaVuSans-Latin.ttf", "fonts/DejaVuSerif-Latin.ttf",
        "fonts/DejaVuSans-Oblique-Latin.ttf",
        "fonts/DejaVuSans-Bold-Latin.ttf",
        "fonts/DejaVuSerif-Bold-Latin.ttf",
        "fonts/TilefinchSans-Regular.ttf",
        "fonts/TilefinchSans-Bold.ttf", 1536u * 1024u);
    psp_ui_set_text_budget(&font_budget);
    /*
     * The boot entrance's keyframes, so the choreography is reviewable as
     * stills: mark-centred (frame one), mid-glide, settled, and the
     * slow-branch state that holds the mark and shows one muted line.
     * Fonts are loaded first because the glide keyframe draws real HOME.
     */
    if (strncmp(mode, "boot-entrance", 13) == 0) {
        if (fonts_ready)
            psp_ui_set_chrome_fonts(
                font_set_face(&fonts, FONT_SANS),
                font_set_face_variant(&fonts, FONT_SANS, false, true), 1u);
        PspUiHomeView entrance_home = {
            .tile_count = 6,
            .continue_count = 3,
            .engine_ready = true,
            .tiles = {
                {"YOUTUBE", "Browse and play video"},
                {"WIKIPEDIA", "Articles and search"},
                {"ARS TECHNICA", "arstechnica.com"},
                {"HACKER NEWS", "news.ycombinator.com"},
                {"LOBSTERS", "lobste.rs"},
                {"MDN", "developer.mozilla.org"}
            },
            .continues = {
                {"PlayStation Portable", "en.wikipedia.org"},
                {"Fixture video", "youtube.com"},
                {"Show HN: a PSP browser", "news.ycombinator.com"}
            }
        };
        PspUiState entrance_ui;
        psp_ui_init(&entrance_ui);
        psp_ui_set_home(&entrance_ui, &entrance_home);
        psp_ui_show_home(&entrance_ui);
        /* At boot the link is not yet READY, so the status line shows no
           wifi bars -- the absent state, captured alongside the rest. */
        psp_ui_set_device_status(14, 8, 62, false, false, -1);
        PspUiBootEntranceView view = {
            .frame = 0, .branch_status = NULL
        };
        if (strncmp(mode, "boot-entrance-", 14) == 0) {
            char *end = NULL;
            unsigned long numbered = strtoul(mode + 14, &end, 10);
            if (end != mode + 14 && *end == '\0'
                && numbered <= PSP_UI_BOOT_ENTRANCE_FRAMES)
                view.frame = (unsigned) numbered;
        }
        if (strcmp(mode, "boot-entrance-glide") == 0) view.frame = 13;
        else if (strcmp(mode, "boot-entrance-settled") == 0)
            view.frame = PSP_UI_BOOT_ENTRANCE_FRAMES;
        else if (strcmp(mode, "boot-entrance-slow") == 0)
            view.branch_status = "READING SETTINGS";
        psp_ui_boot_entrance_composite(
            &view, &entrance_ui, frame, PREVIEW_WIDTH, PREVIEW_HEIGHT,
            PREVIEW_WIDTH);
        bool written = write_ppm(output, frame);
        printf("psp-ui-preview: output=%s state-bytes=%zu\n",
               output, psp_ui_state_bytes());
        psp_ui_clear_chrome_font();
        if (fonts_ready) font_set_destroy(&fonts);
        free(frame);
        return written ? 0 : 1;
    }

    if (strcmp(mode, "startup") == 0 || strcmp(mode, "skeleton") == 0) {
        psp_ui_startup_composite(
            strcmp(mode, "skeleton") == 0
                ? PSP_UI_STARTUP_HOMEPAGE : PSP_UI_STARTUP_SPLASH,
            strcmp(mode, "skeleton") == 0
                ? "PREPARING HOME" : "STARTING BROWSER",
            strcmp(mode, "skeleton") == 0 ? 620 : 80,
            frame, PREVIEW_WIDTH, PREVIEW_HEIGHT, PREVIEW_WIDTH);
        bool written = write_ppm(output, frame);
        printf("psp-ui-preview: output=%s state-bytes=%zu\n",
               output, psp_ui_state_bytes());
        psp_ui_clear_chrome_font();
        if (fonts_ready) font_set_destroy(&fonts);
        free(frame);
        return written ? 0 : 1;
    }

    if (fonts_ready)
        psp_ui_set_chrome_fonts(
            font_set_face(&fonts, FONT_SANS),
            font_set_face_variant(&fonts, FONT_SANS, false, true), 1u);

    for (int y = 0; y < PREVIEW_HEIGHT; y++) {
        uint16_t background = preview_rgb565(
            247u - (unsigned) y / 20u,
            249u - (unsigned) y / 25u,
            250u - (unsigned) y / 30u);
        for (int x = 0; x < PREVIEW_WIDTH; x++) {
            frame[(size_t) y * PREVIEW_WIDTH + (size_t) x] = background;
        }
    }
    preview_rect(frame, 18, 54, 310, 14, preview_rgb565(24, 49, 83));
    preview_rect(frame, 18, 77, 425, 5, preview_rgb565(164, 174, 183));
    preview_rect(frame, 18, 89, 390, 5, preview_rgb565(183, 191, 198));
    preview_rect(frame, 18, 101, 418, 5, preview_rgb565(183, 191, 198));
    preview_rect(frame, 18, 122, 164, 86, preview_rgb565(211, 222, 227));
    preview_rect(frame, 198, 122, 245, 6, preview_rgb565(24, 49, 83));
    for (int y = 139; y < 210; y += 13) {
        preview_rect(frame, 198, y, 230 - (y % 3) * 17, 4,
                     preview_rgb565(176, 185, 192));
    }
    bool viewer = !strcmp(mode, "image-view") || !strcmp(mode, "image-zoom")
        || !strcmp(mode, "image-actions") || !strcmp(mode, "image-options");
    Budget viewer_budget;
    budget_init(&viewer_budget, 8u * 1024u * 1024u);
    ImageResource image = {0};
    PspImagePanel panel = {0};
    if (viewer && (!page_frame || !psp_image_file_decode(&viewer_budget, page_frame,
            512u * 1024u, 3u * 1024u * 1024u, &image))) {
        fprintf(stderr, "viewer preview needs a supported image file\n");
        psp_ui_clear_chrome_font();
        if (fonts_ready) font_set_destroy(&fonts);
        free(frame);
        return 1;
    }
    if (!viewer && page_frame != NULL && !read_ppm(page_frame, frame)) {
        fprintf(stderr, "could not read 480x272 P6 page frame: %s\n",
                page_frame);
        psp_ui_clear_chrome_font();
        if (fonts_ready) font_set_destroy(&fonts);
        free(frame);
        return 1;
    }

    PspUiState ui;
    psp_ui_init(&ui);
    TilefinchDiagnosticQrReport *diagnostic_report = NULL;
    PspUiShareQr *share_qr = NULL;
    Budget theme_budget;
    PspUiThemeCatalog *theme_catalog = NULL;
    psp_ui_set_page(&ui, "PlayStation Portable - Wikipedia",
                    "https://en.wikipedia.org/wiki/PlayStation_Portable",
                    true);
    psp_ui_set_history(&ui, true, false);
    psp_ui_set_scroll(&ui, 684, 4217);
    psp_ui_set_focus(&ui, true, 196, 119, 128, 14);
    psp_ui_show_status(&ui, "PAGE READY - 42 LINKS", 180);
    PspUiTabsView tabs = {
        .count = 5,
        .active_index = 0
    };
    snprintf(tabs.titles[0], sizeof(tabs.titles[0]), "PlayStation Portable");
    snprintf(tabs.titles[1], sizeof(tabs.titles[1]), "YouTube");
    snprintf(tabs.titles[2], sizeof(tabs.titles[2]), "Hacker News");
    snprintf(tabs.titles[3], sizeof(tabs.titles[3]), "Reddit");
    snprintf(tabs.titles[4], sizeof(tabs.titles[4]), "NYTimes");
    snprintf(tabs.domains[0], sizeof(tabs.domains[0]), "en.wikipedia.org");
    snprintf(tabs.domains[1], sizeof(tabs.domains[1]), "youtube.com");
    snprintf(tabs.domains[2], sizeof(tabs.domains[2]), "news.ycombinator.com");
    snprintf(tabs.domains[3], sizeof(tabs.domains[3]), "reddit.com");
    snprintf(tabs.domains[4], sizeof(tabs.domains[4]), "nytimes.com");
    psp_ui_set_tabs(&ui, &tabs);
    TilefinchSettingsSuggestion text_suggestions[3] = {
        {.url = "https://en.wikipedia.org/",
         .title = "Wikipedia, the free encyclopedia", .bookmark = true},
        {.url = "https://en.wikipedia.org/wiki/PSP",
         .title = "PlayStation Portable - Wikipedia", .bookmark = false},
        {.url = "https://www.wikipedia.org/",
         .title = "Wikipedia language portal", .bookmark = false}
    };
    PspUiTextEntryView text_entry = {
        .description = "SEARCH OR ADDRESS",
        .text = "wiki",
        .suggestions = text_suggestions,
        .cursor = 4,
        .suggestion_count = 3,
        .suggestion_selection = 0,
        .cell = 0,
        .allow_submit = true
    };
    PspUiFindView find_view = {
        .query = "portable",
        .match_count = 12,
        .selected = 3
    };
    /*
     * Fixture only. The shipped empty-profile default is the two builtin
     * tiles (see psp_home_sync_ui); the rest exist here to fill the 3x2
     * grid so truncation, gutters and focus can be reviewed. There is no
     * SEARCH tile -- Start opens the omnibox and the hint line says so.
     */
    PspUiHomeView home_view = {
        .tile_count = 6,
        .continue_count = 3,
        .engine_ready = true,
        .tiles = {
            {"YOUTUBE", "Browse and play video"},
            {"WIKIPEDIA", "Articles and search"},
            {"ARS TECHNICA", "arstechnica.com"},
            {"HACKER NEWS", "news.ycombinator.com"},
            {"LOBSTERS", "lobste.rs"},
            {"MDN", "developer.mozilla.org"}
        },
        .continues = {
            {"PlayStation Portable", "en.wikipedia.org"},
            {"Fixture video", "youtube.com"},
            {"Show HN: a PSP browser", "news.ycombinator.com"}
        }
    };
    PspUiCollectionsView collections_view = {
        .section = PSP_UI_COLLECTION_OFFLINE,
        .count = 4,
        .empty_message = "NOTHING SAVED YET",
        .rows = {
            {"PlayStation Portable", "en.wikipedia.org", "184 KB", true},
            {"Fixture video", "youtube.com", "6.2 MB", true},
            {"Ambient computing", "lobste.rs", "QUEUED", true},
            {"The lost art of C", "news.ycombinator.com", "92 KB", true}
        }
    };
    /*
     * The three sections do not share a row shape, so they cannot share a
     * fixture: reusing the offline rows put byte sizes on bookmarks and
     * offered SQUARE DELETE on a section where deletion is not legal.
     * These mirror psp_collections_sync_ui: bookmarks carry no trailing
     * detail and are not deletable (add/remove is a page verb in the
     * menu); history carries a visit count only when there is more than
     * one visit, and is deletable.
     */
    PspUiCollectionsView bookmarks_view = {
        .section = PSP_UI_COLLECTION_BOOKMARKS,
        .count = 4,
        .empty_message = "NO BOOKMARKS YET",
        .rows = {
            {"Wikipedia, the free encyclopedia",
             "https://en.wikipedia.org/", "", false},
            {"Hacker News", "https://news.ycombinator.com/", "", false},
            {"MDN Web Docs", "https://developer.mozilla.org/", "", false},
            {"Lobsters", "https://lobste.rs/", "", false}
        }
    };
    PspUiCollectionsView history_view = {
        .section = PSP_UI_COLLECTION_HISTORY,
        .count = 4,
        .empty_message = "NO HISTORY YET",
        .rows = {
            {"PlayStation Portable - Wikipedia",
             "https://en.wikipedia.org/wiki/PlayStation_Portable",
             "7 VISITS", true},
            {"Fixture video",
             "https://www.youtube.com/watch?v=TFTEST00001", "", true},
            {"Show HN: a PSP browser",
             "https://news.ycombinator.com/item?id=1", "2 VISITS", true},
            {"The lost art of C", "https://lobste.rs/s/c", "", true}
        }
    };
    static PspUiSiteStorageView storage_view = {
        .count = 3,
        .stick_free = "1.2 GB free on Memory Stick",
        .rows = {
            {"game.example", "1.4 MB  Always", 1},
            {"notes.example", "210 KB  Session", 3},
            {"news.example", "32 KB  RAM", 0}
        }
    };
    if (strcmp(mode, "menu") == 0) {
        ui.screen = PSP_UI_SCREEN_MENU;
        ui.menu_selection = 3;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "menu-exit") == 0) {
        ui.screen = PSP_UI_SCREEN_MENU;
        ui.menu_selection = PSP_UI_MENU_ITEM_COUNT - 1;
        ui.data_clear_confirmation = 0xE0u;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "page-tools-last") == 0) {
        ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
        ui.menu_selection = 7;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "site-information") == 0) {
        ui.screen = PSP_UI_SCREEN_PAGE_INFORMATION;
        ui.menu_selection = 1;
        ui.site_cookie_count = 3;
        ui.site_storage_count = 12;
        ui.site_data_bytes = 1400u * 1024u;
        ui.site_storage_state = 1;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "site-information-confirm") == 0) {
        /* Reset permissions armed under the unarmed Clear data row. */
        ui.screen = PSP_UI_SCREEN_PAGE_INFORMATION;
        ui.menu_selection = 3;
        ui.data_clear_confirmation = 4;
        ui.site_cookie_count = 3;
        ui.site_storage_count = 12;
        ui.site_data_bytes = 1400u * 1024u;
        ui.site_storage_state = 1;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "site-storage") == 0
               || strcmp(mode, "site-storage-caches") == 0
               || strcmp(mode, "site-storage-compiled") == 0
               || strcmp(mode, "site-storage-clear") == 0
               || strcmp(mode, "storage-site") == 0) {
        ui.screen = strcmp(mode, "storage-site") == 0
            ? PSP_UI_SCREEN_STORAGE_SITE : PSP_UI_SCREEN_DATA_OPTIONS;
        /* Three listed sites, then the fixed rows: Disk cache is the
           fourth, Keep compiled scripts the fifth, Clear session storage
           the last, which scrolls every Clear row into view. */
        ui.data_options_selection =
            strcmp(mode, "site-storage-caches") == 0 ? 6
            : strcmp(mode, "site-storage-compiled") == 0 ? 7
            : strcmp(mode, "site-storage-clear") == 0 ? 12 : 0;
        ui.keep_compiled_scripts = true;
        ui.compiled_scripts_kib = 3277;
        ui.site_storage_offers = true;
        ui.live_cache_kib = 1024;
        ui.persistent_cache_mb = 4;
        ui.site_storage = &storage_view;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "storage-offer") == 0) {
        psp_ui_show_storage_offer(&ui, "https://game.example", 33u * 1024u,
                                  75u * 1024u, 4u * 1024u * 1024u, true,
                                  UINT64_C(1288490188));
        ui.overlay_animation_frames = 0;
        ui.toast_frames = 0;
    } else if (strncmp(mode, "language-pack-", 14) == 0) {
        /* The in-page language-pack offer and the toasts that follow an
           answer, over a Russian news page; pass a lab frame of a Cyrillic
           page rendered with the PSP faces as the third argument to see the
           blank cells it explains. */
        psp_ui_set_page(&ui, "Новости Тайлфинча",
                        "https://news.example.ru/", true);
        psp_ui_set_history(&ui, true, false);
        psp_ui_set_scroll(&ui, 0, 412);
        psp_ui_set_focus(&ui, false, 0, 0, 0, 0);
        if (strstr(mode, "-large") != NULL) ui.browser_ui_scale = 2;
        if (strncmp(mode, "language-pack-offer", 19) == 0) {
            psp_ui_show_glyph_offer(
                &ui, strstr(mode, "-chinese") != NULL
                         ? TILEFINCH_GLYPH_PACK_CHINESE_TRADITIONAL
                         : TILEFINCH_GLYPH_PACK_CYRILLIC);
        } else if (strncmp(mode, "language-pack-confirm", 21) == 0) {
            /* The second step, reached with X on the offer. The size is
               the one a signed Cyrillic manifest would carry. */
            psp_ui_show_glyph_offer(&ui, TILEFINCH_GLYPH_PACK_CYRILLIC);
            PspUiInput arm = {.analog_x = 128, .analog_y = 128,
                              .elapsed_ms = 100};
            for (int frame = 0; frame < 7; frame++)
                (void) psp_ui_update(&ui, &arm);
            arm.pressed = PSP_UI_BUTTON_CONFIRM;
            (void) psp_ui_update(&ui, &arm);
            if (strstr(mode, "-ready") != NULL)
                psp_ui_set_glyph_offer_size(
                    &ui, TILEFINCH_GLYPH_PACK_CYRILLIC, 1101004u);
            else if (strstr(mode, "-error") != NULL)
                psp_ui_set_glyph_offer_error(
                    &ui, TILEFINCH_GLYPH_PACK_CYRILLIC,
                    "NETWORK NOT READY FOR FONT PACK");
            ui.overlay_animation_frames = 0;
            ui.toast_frames = 0;
        } else if (strncmp(mode, "language-pack-progress", 22) == 0) {
            psp_ui_show_status(&ui, "Cyrillic\nDownloading 45%", 240);
        } else if (strncmp(mode, "language-pack-installed", 23) == 0) {
            psp_ui_show_status(&ui, "Cyrillic\nLanguage pack installed",
                               240);
        } else if (strncmp(mode, "language-pack-declined", 22) == 0) {
            psp_ui_show_status(
                &ui, "Won't ask again. Install later from:\n"
                     "Settings > Appearance > Language & emoji", 300);
        } else if (strncmp(mode, "language-pack-error", 19) == 0) {
            psp_ui_show_status(&ui, "NOT ENOUGH FREE SPACE FOR UPDATE", 240);
        }
        ui.toast_entry_frames = 0;
    } else if (strcmp(mode, "youtube-login") == 0) {
        psp_ui_set_page(&ui, "YouTube", "https://www.youtube.com/", true);
        psp_ui_show_youtube_login_offer(&ui);
        ui.overlay_animation_frames = 0;
    } else if (strcmp(mode, "heavy-offer") == 0) {
        /* m.vk.ru logged out: 5.3 MB of script, about 51 s to start. */
        psp_ui_set_page(&ui, "VK", "https://m.vk.ru/", true);
        psp_ui_show_heavy_offer(&ui, "vk.ru", 5327443u, 50807u);
        ui.overlay_animation_frames = 0;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "heavy-over") == 0) {
        psp_ui_set_page(&ui, "VK", "https://m.vk.ru/", true);
        psp_ui_show_heavy_recovery(
            &ui, "ITS SCRIPTS NEED ABOUT 9.5 MB MORE MEMORY; 8.4 MB IS FREE",
            PSP_UI_FAILURE_BASIC_VIEW | PSP_UI_FAILURE_READER
                | PSP_UI_FAILURE_DISABLE_JAVASCRIPT);
        ui.overlay_animation_frames = 0;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "heavy-status") == 0) {
        psp_ui_set_page(&ui, "Reuters", "https://www.reuters.com/", true);
        psp_ui_show_heavy_scripts_status(
            &ui, "PAGE SCRIPTS: 2.3 MB, ABOUT 23 SECONDS", 300u);
        ui.toast_entry_frames = 0;
    } else if (strcmp(mode, "heavy-setting") == 0) {
        ui.screen = PSP_UI_SCREEN_OPTION_ITEMS;
        ui.options_selection = argc > 4 ? (uint8_t) atoi(argv[4]) : 44;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "basic-default") == 0) {
        /* A page opened in Basic view by default, under its notice. */
        psp_ui_set_page(&ui, "World news", "https://news.example/world", true);
        ui.basic_mode = true;
        ui.basic_default_page = 1u;
        psp_ui_show_basic_default_notice(&ui);
        ui.toast_entry_frames = 0;
    } else if (strcmp(mode, "page-tools-basic-default") == 0) {
        ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
        ui.menu_selection = 3;
        ui.basic_mode = true;
        ui.basic_default_page = 1u;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "page-tools") == 0) {
        ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
        ui.menu_selection = 5;
        ui.reader_mode = true;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "microphone-prompt") == 0
               || strcmp(mode, "microphone-prompt-full") == 0) {
        static PspUiMicrophonePromptView microphone = {
            .host = "tuner.example.com", .can_remember = true
        };
        psp_ui_set_page(&ui, "Guitar tuner", "https://tuner.example.com/",
                        true);
        microphone.can_remember = strcmp(mode, "microphone-prompt") == 0;
        microphone.selection = microphone.can_remember ? 0u : 2u;
        ui.toast_frames = 0;
        psp_ui_show_microphone_prompt(&ui, &microphone);
    } else if (strcmp(mode, "microphone-live") == 0
               || strcmp(mode, "microphone-live-fullscreen") == 0) {
        psp_ui_set_page(&ui, "Guitar tuner", "https://tuner.example.com/",
                        true);
        ui.toast_frames = 0;
        if (strcmp(mode, "microphone-live-fullscreen") == 0) {
            ui.chrome_visible = false;
            ui.page_fullscreen = true;
        }
        preview_capture_live();
    } else if (strcmp(mode, "page-tools-microphone") == 0) {
        ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
        ui.microphone_live = true;
        ui.menu_selection = 10;
        ui.toast_frames = 0;
        preview_capture_live();
    } else if (strcmp(mode, "site-controls-microphone") == 0) {
        ui.screen = PSP_UI_SCREEN_SITE_CONTROLS;
        ui.menu_selection = 7;
        ui.microphone_site_answer = MEDIA_CAPTURE_PERMISSION_GRANTED;
        ui.site_javascript_enabled = true;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "site-controls") == 0) {
        ui.screen = PSP_UI_SCREEN_SITE_CONTROLS;
        ui.menu_selection = 1;
        ui.site_javascript_enabled = true;
        ui.reader_site_always = true;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "help") == 0) {
        ui.screen = PSP_UI_SCREEN_HELP;
        ui.menu_selection = 0;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "options") == 0) {
        ui.screen = PSP_UI_SCREEN_OPTIONS;
        ui.options_group_selection = 0;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "browsing") == 0) {
        ui.screen = PSP_UI_SCREEN_OPTION_ITEMS;
        ui.options_selection = 9;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "appearance") == 0
               || strcmp(mode, "options-midnight") == 0
               || strcmp(mode, "options-ocean") == 0
               || strcmp(mode, "options-plum") == 0
               || strcmp(mode, "options-ember") == 0
               || strcmp(mode, "options-light") == 0) {
        ui.screen = PSP_UI_SCREEN_OPTION_ITEMS;
        ui.options_selection = strcmp(mode, "appearance") == 0 ? 0 : 15;
        if (strcmp(mode, "options-midnight") == 0)
            ui.chrome_theme = BROWSER_CHROME_THEME_FINCH;
        else if (strcmp(mode, "options-ocean") == 0)
            ui.chrome_theme = BROWSER_CHROME_THEME_OCEAN;
        else if (strcmp(mode, "options-plum") == 0)
            ui.chrome_theme = BROWSER_CHROME_THEME_PLUM;
        else if (strcmp(mode, "options-ember") == 0)
            ui.chrome_theme = BROWSER_CHROME_THEME_EMBER;
        else if (strcmp(mode, "options-light") == 0)
            ui.chrome_theme = BROWSER_CHROME_THEME_LIGHT;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "themes") == 0) {
        budget_init(&theme_budget, 4096u);
        theme_catalog = psp_ui_theme_catalog_create(
            &theme_budget, "psp-assets/themes", "forest.tfth", NULL, 0u);
        psp_ui_theme_catalog_bind(theme_catalog);
        ui.screen = PSP_UI_SCREEN_THEME_OPTIONS;
        size_t custom = psp_ui_theme_catalog_selected(theme_catalog);
        ui.chrome_theme = BROWSER_CHROME_THEME_CUSTOM;
        ui.data_options_selection = (uint8_t) (
            BROWSER_CHROME_THEME_CUSTOM
            + (custom == SIZE_MAX ? 0u : custom));
        ui.toast_frames = 0;
    } else if (strcmp(mode, "glyph-options") == 0
               || strcmp(mode, "glyph-options-es") == 0
               || strcmp(mode, "glyph-options-fr") == 0
               || strcmp(mode, "glyph-options-de") == 0
               || strcmp(mode, "glyph-options-pt") == 0
               || strcmp(mode, "glyph-options-offers") == 0
               || strcmp(mode, "glyph-options-reset") == 0) {
        ui.screen = PSP_UI_SCREEN_GLYPH_OPTIONS;
        ui.glyph_language = BROWSER_GLYPH_LANGUAGE_LATIN_EXTENDED;
        if (translation) {
            ui.ui_language = tilefinch_ui_translation_bound_language();
            ui.glyph_options_selection = 6u;
        }
        ui.glyph_options_selection =
            strcmp(mode, "glyph-options-offers") == 0 ? 4u
            : strcmp(mode, "glyph-options-reset") == 0 ? 5u : translation ? 6u : 0u;
        ui.glyph_installed_mask =
            (uint16_t) (1u << TILEFINCH_GLYPH_PACK_LATIN_EXTENDED);
        ui.toast_frames = 0;
    } else if (strcmp(mode, "adblock") == 0) {
        ui.screen = PSP_UI_SCREEN_OPTION_ITEMS;
        ui.options_selection = 22;
        ui.content_blocker_mode = CONTENT_BLOCKER_BASIC;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "data") == 0) {
        ui.screen = PSP_UI_SCREEN_DATA_OPTIONS;
        ui.data_options_selection = 6;
        ui.live_cache_kib = 1024;
        ui.persistent_cache_mb = 4;
        ui.persist_local_storage = true;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "experimental") == 0) {
        ui.screen = PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS;
        ui.experimental_voice_input = false;
        ui.experimental_options_selection = 0;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "tabs") == 0) {
        ui.screen = PSP_UI_SCREEN_TABS;
        ui.tab_selection = 1;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "home") == 0
               || strcmp(mode, "home-12h") == 0) {
        /*
         * A fixed wall clock so the render is deterministic. On device the
         * 12/24-hour choice comes from
         * PSP_SYSTEMPARAM_ID_INT_TIME_FORMAT; "home-12h" pins the 12-hour
         * branch so the wider "2:08 PM" string can be reviewed against the
         * battery block.
         */
        /* A deterministic three-of-four bars so the wifi cluster renders
           the same every capture. */
        psp_ui_set_device_status(14, 8, 62, false,
                                 strcmp(mode, "home-12h") == 0, 3);
        psp_ui_set_home(&ui, &home_view);
        psp_ui_show_home(&ui);
        ui.home_selection = 1;
        ui.overlay_animation_frames = 0;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "collections") == 0
               || strcmp(mode, "collections-delete") == 0
               || strcmp(mode, "collections-bookmarks") == 0
               || strcmp(mode, "collections-history") == 0) {
        psp_ui_set_device_status(14, 8, 62, false, false, 3);
        PspUiCollectionsView *section_view =
            strcmp(mode, "collections-bookmarks") == 0 ? &bookmarks_view
            : (strcmp(mode, "collections-history") == 0 ? &history_view
                                                        : &collections_view);
        psp_ui_show_collections(&ui, section_view->section);
        psp_ui_set_collections(&ui, section_view);
        ui.collections_selection = 1;
        /* The selected row asks for its second delete press. */
        if (strcmp(mode, "collections-delete") == 0)
            ui.collections_delete_confirmation = 2;
        ui.overlay_animation_frames = 0;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "text-entry") == 0) {
        psp_ui_set_text_entry(&ui, &text_entry);
        /* Composite the at-rest layout. The preview draws exactly one
           frame and never calls psp_ui_update, so without this the panel
           is captured at its full slide-in offset and the legend lines
           fall off the bottom of the frame. */
        ui.overlay_animation_frames = 0;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "find") == 0) {
        psp_ui_set_find(&ui, &find_view);
        ui.overlay_animation_frames = 0;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "update") == 0) {
        /* The update panel had no preview mode, so its progress track and
           its primary button had never been looked at. */
        ui.screen = PSP_UI_SCREEN_UPDATE;
        psp_ui_set_update(
            &ui, "1.4.2", "A new version is ready",
            "Faster page loads, fewer stalls", 620, "Install and restart",
            true, true);
        ui.toast_frames = 0;
    } else if (strcmp(mode, "update-versions") == 0) {
        ui.screen = PSP_UI_SCREEN_UPDATE_VERSIONS;
        TilefinchUpdateHistorySnapshot history = {
            .phase = TILEFINCH_UPDATE_HISTORY_READY,
            .count = 8u,
            .versions = {
                "0.1.7", "0.1.6", "0.1.5", "0.1.4",
                "0.1.3", "0.1.2", "0.1.1", "0.1.0"
            }
        };
        psp_ui_set_update_history(&ui, &history);
        ui.data_options_selection = 7u;
        ui.toast_frames = 0;
    } else if (viewer) {
        panel.rgba = image.pixels;
        panel.width = image.width;
        panel.height = image.height;
        panel.actions = TILEFINCH_ACTION_SHARE | TILEFINCH_ACTION_SAVE | TILEFINCH_ACTION_TAB | TILEFINCH_ACTION_COPY;
        panel.count = 6;
        panel.index = 1;
        panel.viewing = strcmp(mode, "image-actions") != 0;
        panel.menu = !panel.viewing || !strcmp(mode, "image-options");
        psp_image_view_init(&panel.view, image.source_width, image.source_height);
        if (!strcmp(mode, "image-zoom"))
            for (unsigned i = 0; i < 3; ++i)
                psp_image_view_input(&panel.view, (PspUiInput){
                    .pressed = PSP_UI_BUTTON_UP, .analog_x = 128, .analog_y = 128});
        ui.screen = PSP_UI_SCREEN_IMAGE;
        ui.image_panel = &panel;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "share") == 0) {
        ui.screen = PSP_UI_SCREEN_SHARE;
        ui.menu_selection = 1;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "share-qr") == 0
               || strcmp(mode, "share-link-qr") == 0) {
        bool link = strcmp(mode, "share-link-qr") == 0;
        share_qr = psp_link_qr_create(&font_budget,
            link ? "https://example.com/news?a=1&b=2#section"
                 : "https://example.com/", link);
        if (share_qr == NULL) {
            fprintf(stderr, "could not create sharing QR preview\n");
            psp_ui_clear_chrome_font();
            if (fonts_ready) font_set_destroy(&fonts);
            free(frame);
            return 1;
        }
        ui.screen = PSP_UI_SCREEN_SHARE_QR;
        ui.share_qr = share_qr;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "diagnostic-qr") == 0) {
        char source_path[1024];
        int path_length = snprintf(
            source_path, sizeof(source_path), "%s.diagnostic-input", output);
        static const char log[] =
            "tilefinch-device-error-v2\n"
            "version=" TILEFINCH_VERSION_STRING "\n"
            "stage=navigation\n"
            "http=0\n"
            "native=0x80110601\n"
            "detail=network-profile\n";
        FILE *source = path_length > 0
                && (size_t) path_length < sizeof(source_path)
            ? fopen(source_path, "wb") : NULL;
        bool source_ready = false;
        if (source != NULL) {
            bool wrote = fwrite(log, 1u, sizeof(log) - 1u, source)
                == sizeof(log) - 1u;
            source_ready = fclose(source) == 0 && wrote;
        }
        if (!source_ready) {
            fprintf(stderr, "could not stage diagnostic preview input\n");
            psp_ui_clear_chrome_font();
            if (fonts_ready) font_set_destroy(&fonts);
            free(frame);
            return 1;
        }
        TilefinchDiagnosticSource diagnostic_source = {
            "tilefinch-last-error.txt", source_path
        };
        TilefinchDiagnosticMetadata diagnostic_metadata = {
            .app_version = TILEFINCH_VERSION_STRING,
            .release_sequence = 1u,
            .created_unix_time = 1787006559u,
            .psp_model = 2u,
            .psp_firmware = UINT32_C(0x06060110)
        };
        char diagnostic_error[96];
        diagnostic_report = tilefinch_diagnostic_qr_build(
            &diagnostic_metadata, &diagnostic_source, 1u,
            diagnostic_error, sizeof(diagnostic_error));
        (void) remove(source_path);
        if (diagnostic_report == NULL) {
            fprintf(stderr, "could not build diagnostic preview: %s\n",
                    diagnostic_error);
            psp_ui_clear_chrome_font();
            if (fonts_ready) font_set_destroy(&fonts);
            free(frame);
            return 1;
        }
        ui.screen = PSP_UI_SCREEN_DIAGNOSTIC_QR;
        psp_ui_set_diagnostic_qr(
            &ui, tilefinch_diagnostic_qr_view(diagnostic_report));
        ui.toast_frames = 0;
    } else if (strcmp(mode, "loading") == 0) {
        /* The chrome bar's edge and its progress band, over the light page
           skeleton -- the case the user actually stares at. */
        psp_ui_set_loading(&ui, true, 380);
        ui.loading_phase = 46u;
        ui.toast_frames = 0;
    } else if (strcmp(mode, "refresh-offer") == 0
               || strcmp(mode, "refresh-offer-large") == 0) {
        /* A same-URL meta refresh came due on a page the reader had used:
           the note that offers the reload (psp_begin_script_navigation). */
        if (strcmp(mode, "refresh-offer-large") == 0)
            ui.browser_ui_scale = 2;
        psp_ui_show_status(&ui, PSP_UI_STATUS_RELOAD_OFFER, 600);
        ui.toast_entry_frames = 0;
    } else if (strcmp(mode, "tls-error") == 0
               || strcmp(mode, "tls-clock-recovery") == 0) {
        ui.browser_ui_scale = 2;
        psp_ui_show_tls_status(
            &ui, "Certificate not yet valid", TILEFINCH_TLS_GUIDANCE_TIME, 300);
        ui.toast_entry_frames = 0;
        if (strcmp(mode, "tls-clock-recovery") == 0) {
            psp_ui_show_failure_recovery_actions(
                &ui, "Certificate not yet valid", 0u);
            ui.toast_frames = 0;
            ui.overlay_animation_frames = 0;
        }
    } else if (strcmp(mode, "page-failure") == 0) {
        /* A load that could not reach its site, shown as the failed
           navigation shows it (psp_script_main): the typed failure's
           headline and next step, then the recovery sheet. */
        psp_ui_set_page(&ui, "github.com",
                        "https://github.com/tilefinch/tilefinch/issues/1",
                        true);
        char detail[PSP_UI_STATUS_CAPACITY];
        snprintf(detail, sizeof(detail), "%s\n%s",
                 psp_ui_failure_headline(TILEFINCH_DIAGNOSTIC_NETWORK_FAILED),
                 psp_ui_failure_next_step(
                     TILEFINCH_DIAGNOSTIC_NETWORK_FAILED));
        psp_ui_show_status(&ui, detail, 300);
        psp_ui_show_failure_recovery(
            &ui, detail, PSP_UI_FAILURE_DISABLE_JAVASCRIPT);
        ui.toast_frames = 0;
        ui.overlay_animation_frames = 0;
    } else if (strcmp(mode, "bot-wall") == 0) {
        /* The notice over a bot-protection wall (navigation_bot_wall);
           the optional fourth argument names the site, the fifth the
           page title and the sixth its URL. */
        psp_ui_set_page(&ui, argc > 5 ? argv[5] : "example.com",
                        argc > 6 ? argv[6] : "https://example.com/", true);
        psp_ui_set_history(&ui, false, false);
        psp_ui_set_scroll(&ui, 0, 0);
        psp_ui_set_focus(&ui, false, 0, 0, 0, 0);
        (void) psp_ui_show_site_blocked_status(
            &ui, argc > 4 ? argv[4] : "example.com", 480);
        ui.toast_entry_frames = 0;
    } else if (strcmp(mode, "page-capture") == 0
               || strcmp(mode, "reader-capture") == 0) {
        /* README/documentation captures feed a real engine frame through
           this harness. Keep the ordinary native chrome, but suppress
           fixture-only focus and toast state that is not part of the page. */
        ui.reader_mode = strcmp(mode, "reader-capture") == 0;
        ui.toast_frames = 0;
        psp_ui_set_focus(&ui, false, 0, 0, 0, 0);
    } else if (strcmp(mode, "reader-auto-note") == 0) {
        /* The note Auto Reader shows over the page it switched to Reader
           (pass the Reader page frame as the third argument). */
        psp_ui_set_focus(&ui, false, 0, 0, 0, 0);
        psp_reader_mark_engaged(&ui, true);
        ui.toast_entry_frames = 0;
    } else if (strcmp(mode, "focus-hint") == 0) {
        /* A watch page after the bar has hidden itself, the moment D-pad
           focus reaches one of the icon-only actions (pass the page frame
           as the third argument). An optional fourth argument is another
           element's label and a fifth its "x,y,width,height". */
        psp_ui_set_page(&ui, "Fixture video - YouTube",
                        "https://www.youtube.com/watch?v=TFTEST00001", true);
        int rect[4] = {188, 248, 40, 24};
        if (argc > 5)
            (void) sscanf(argv[5], "%d,%d,%d,%d",
                          &rect[0], &rect[1], &rect[2], &rect[3]);
        psp_ui_set_focus(&ui, true, rect[0], rect[1], rect[2], rect[3]);
        ui.toast_frames = 0;
        ui.chrome_visible = false;
        (void) psp_ui_set_focus_label(
            &ui, argc > 4 ? argv[4] : "Save to Watch later");
    } else if (strcmp(mode, "page-status") == 0) {
        /* A YouTube page frame (third argument) under the status note a
           fourth argument names; an empty one shows the page with none. */
        psp_ui_set_page(&ui, "YouTube", "https://www.youtube.com/", true);
        psp_ui_set_focus(&ui, false, 0, 0, 0, 0);
        ui.toast_frames = 0;
        if (argc > 4 && argv[4][0] != '\0')
            psp_ui_show_status(&ui, argv[4], 180);
        ui.toast_entry_frames = 0;
    } else if (strcmp(mode, "large") == 0) {
        ui.browser_ui_scale = 2;
    } else if (preview_media_mode(mode)) {
        ui.chrome_visible = false;
        ui.toast_frames = 0;
    }
    if (themed) {
        ui.chrome_theme = (uint8_t) theme;
        psp_ui_theme_select(theme);
    }
    if (strcmp(mode, "night") == 0) {
        ui.color_mode = BROWSER_COLOR_MODE_DARK;
        ui.page_dark = true;
        psp_ui_apply_page_dark_rgb565(
            frame, PREVIEW_WIDTH, PREVIEW_HEIGHT, PREVIEW_WIDTH);
    }
    /* Match psp_present_internal: fullscreen media owns the panel, so none
       of the page compositor's focus, cursor, scrollbar, or chrome may be
       baked underneath the player. */
    if (!preview_media_mode(mode)) {
        psp_ui_composite(&ui, frame, PREVIEW_WIDTH, PREVIEW_HEIGHT,
                         PREVIEW_WIDTH);
    }
    if (preview_media_mode(mode)) {
        PspUiMediaState media;
        PspUiMediaPresentation presentation;
        psp_ui_media_init(&media);
        psp_ui_media_bind_presentation(&media, &presentation);
        bool big_buck_bunny = strcmp(mode, "media-playing-bbb") == 0;
        /* `media` is the paused control (the pointer), `media-playing` the
           running one (the two bars): both halves of the same overlay have
           to be reviewable as stills. */
        psp_ui_media_set(
            &media, true,
            strcmp(mode, "media-playing") == 0 || big_buck_bunny
                || strcmp(mode, "media-queue") == 0
                || strcmp(mode, "media-captions") == 0, false,
            big_buck_bunny ? UINT64_C(120000000) : UINT64_C(10000000),
            big_buck_bunny ? UINT64_C(596000000) : UINT64_C(18950000),
            big_buck_bunny ? "Big Buck Bunny" : "Fixture video");
        if (strcmp(mode, "media-chapters") == 0 || strcmp(mode, "media-chapter-menu") == 0) {
            const MediaChapter chapters[] = {{0, "Introduction"}, {45, "Getting started"},
                {120, "Working with examples"}, {240, "Next steps"}, {360, "Summary"}};
            psp_ui_media_set(&media, true, true, false, UINT64_C(155000000),
                              UINT64_C(420000000), "Video with chapters");
            psp_ui_media_set_chapters(&media, chapters, sizeof(chapters) / sizeof(chapters[0]));
            const PspUiMediaTrack tracks[] = {{"English"}};
            psp_ui_media_set_tracks(&media, tracks, 1u, 0, tracks, 1u, -1);
            if (strcmp(mode, "media-chapter-menu") == 0) {
                PspUiInput input = {.pressed = PSP_UI_BUTTON_TOOLBAR};
                (void) psp_ui_media_update(&media, &input);
            }
        }
        if (strcmp(mode, "media-captions") == 0) {
            /* A video with captions, playing with them off. */
            const PspUiMediaTrack audio[] = {{"English (original)"}};
            const PspUiMediaTrack captions[] = {
                {"English (auto)"}, {"Spanish"}
            };
            psp_ui_media_set_tracks(&media, audio, 1u, 0, captions, 2u, -1);
        }
        if (strcmp(mode, "media-queue") == 0) {
            /* Playing the second of six playlist entries. */
            presentation.queue_active = true;
            presentation.queue_next = true;
            presentation.queue_count = 6;
            presentation.queue_position = 1;
        }
        if (strcmp(mode, "media-loading") == 0
            || strcmp(mode, "media-loading-slow") == 0) {
            psp_ui_media_set_resolving(&media, "Fixture video");
            psp_ui_media_set_resolving_progress(
                &media, "Loading...", 620u);
            /* Twelve seconds of frames with no button pressed. */
            for (unsigned at = 0; strcmp(mode, "media-loading-slow") == 0
                                  && at < 120u; at++) {
                PspUiInput idle = {
                    .analog_x = 128, .analog_y = 128, .elapsed_ms = 100
                };
                (void) psp_ui_media_update(&media, &idle);
            }
        } else if (strcmp(mode, "seek") == 0)
            psp_ui_media_set_seek_preview(&media, UINT64_C(15000000));
        else if (strncmp(mode, "media-error", 11) == 0) {
            preview_media_raise(&media, preview_media_failure(mode));
            bool insecure_audio =
                strncmp(mode, "media-error-insecure-audio", 26) == 0;
            /* A YouTube route offers audio-only and 240p recovery. */
            media.audio_only_recovery_available =
                strcmp(mode, "media-error") != 0 && !insecure_audio;
            media.lower_quality_recovery_available =
                strcmp(mode, "media-error") != 0 && !insecure_audio;
            /* Page audio's unencrypted-audio question and its remembered
               no, as psp_media_present_insecure_audio marks them. */
            media.insecure_audio_offer =
                strcmp(mode, "media-error-insecure-audio") == 0;
            media.insecure_audio_blocked = media.retry_unavailable =
                strcmp(mode, "media-error-insecure-audio-blocked") == 0;
        } else if (strcmp(mode, "media-retry") == 0) {
            psp_ui_media_set_resolving(&media, "Fixture video");
            psp_ui_media_set_resolving_progress(
                &media, "Retrying at 240p", 400u);
        }
        if (strncmp(mode, "media-audio-", 12) == 0) {
            /* An internet radio station over plain HTTP from an HTTPS page:
               the listening view in each of its states. `file` is a
               seekable MP3 instead. */
            char state[24];
            snprintf(state, sizeof(state), "%s", mode + 12);
            /* A `-light` suffix shows the same state in the light theme. */
            size_t length = strlen(state);
            if (length > 6 && strcmp(state + length - 6, "-light") == 0) {
                state[length - 6] = '\0';
                psp_ui_theme_select(BROWSER_CHROME_THEME_LIGHT);
            }
            bool file = strcmp(state, "file") == 0;
            psp_ui_media_set(&media, true, strcmp(state, "paused") != 0,
                             false, UINT64_C(754000000),
                             file ? UINT64_C(3215000000) : 0,
                             file ? "Episode 42: Night Trains"
                                  : "Radio Manele Romania");
            media.live = !file;
            psp_ui_media_set_audio(
                &media, true, file ? "" : "Manele, Romanian pop and dance",
                file ? "podcasts.example.net" : "141.94.96.97:8888", !file,
                strcmp(state, "reconnecting") == 0);
            if (strcmp(state, "buffering") == 0)
                psp_ui_media_set_buffering(&media, true, 0);
            else if (strcmp(state, "loading") == 0) {
                psp_ui_media_set_resolving(&media, "Radio Manele Romania");
                psp_ui_media_set_resolving_progress(
                    &media, "Loading...", 400u);
            } else if (strcmp(state, "error") == 0)
                psp_ui_media_set_error_reason(
                    &media, "AUDIO DIDN'T START",
                    "NO AUDIO PACKETS IN 20 S");
        }
        psp_ui_media_composite(
            &media, frame, PREVIEW_WIDTH, PREVIEW_HEIGHT, PREVIEW_WIDTH);
    }

    bool written = write_ppm(output, frame);
    printf("psp-ui-preview: output=%s state-bytes=%zu\n",
           output, psp_ui_state_bytes());
    psp_ui_theme_catalog_bind(NULL);
    tilefinch_ui_translation_bind(NULL);
    tilefinch_ui_translation_destroy(translation);
    psp_ui_theme_catalog_destroy(theme_catalog);
    psp_ui_clear_chrome_font();
    tilefinch_diagnostic_qr_destroy(diagnostic_report);
    if (share_qr != NULL) budget_free(&font_budget, share_qr);
    if (image.pixels) image_resource_free_decoded(&viewer_budget, image.pixels);
    if (fonts_ready) font_set_destroy(&fonts);
    free(frame);
    return written ? 0 : 1;
}

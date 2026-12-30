/*
 * The native full-screen surfaces (HOME, COLLECTIONS, the text entry
 * keyboard, loading, the QR panels) and the startup splash and boot
 * entrance.
 */
#include "psp_ui_internal.h"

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

static int triangle_edge(
    int ax, int ay, int bx, int by, int px, int py)
{
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

static void fill_triangle(
    uint16_t *pixels, int width, int height, int stride,
    int ax, int ay, int bx, int by, int cx, int cy, uint16_t color)
{
    if (psp_ui_mirror_axis != 0) {
        ax = psp_ui_mirror_axis - 1 - ax;
        bx = psp_ui_mirror_axis - 1 - bx;
        cx = psp_ui_mirror_axis - 1 - cx;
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

/* Draws a saved page's address from x within right. An http(s) address
   whose host and the ellipsis fit is cut at its right, in its path; one
   whose host does not fit is drawn as its host alone (psp_ui_draw_host_text), so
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
        if (psp_ui_chrome_text_width_bytes(url, length, scale, bold) > room
            && psp_ui_chrome_text_width_bytes(url, authority, scale, bold)
                       + 3 * psp_ui_ellipsis_advance(scale, bold, NULL) > room)
            return psp_ui_draw_host_text(pixels, width, height, stride, x, y, url,
                                  right, color, scale, bold);
        characters = length;
    }
    return psp_ui_draw_directional_text(pixels, width, height, stride, x, y, url,
                                 characters, right, right, false, false,
                                 color, scale, NULL, bold);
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
    psp_ui_fill_rect(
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
                psp_ui_fill_rect(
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

TILEFINCH_OUT_OF_LINE void psp_ui_draw_share_qr(
    const PspUiShareQr *share, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, bool image)
{
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {0, 0, width, height}, PSP_THEME_GROUND, 4);
    if (share == NULL || share->modules == NULL || share->module_count < 21u
        || share->module_count > TILEFINCH_DIAGNOSTIC_QR_MODULES) return;
    TilefinchDiagnosticQrView matrix = {
        .modules = share->modules, .module_count = share->module_count
    };
    draw_qr_square(&matrix, pixels, width, height, stride);
    const int left = 284, right = width - 12;
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, 91,
        tilefinch_ui_text(image ? "Image QR" : share->link ? "Focused link QR" : "Page QR"),
        right, PSP_THEME_TEXT, 2, true);
    char shown[UI_HOST_SHOWN_BYTES];
    UiHostFit fit = {right - left, 1, false, sizeof(shown)};
    if (psp_ui_host_fit_text(share->host, &fit, shown) >= 0)
        psp_ui_draw_page_text(pixels, width, height, stride, left, 126,
                       shown, sizeof(shown), right, PSP_THEME_TEXT_BODY, 1, NULL, false);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, 232,
                        tilefinch_ui_text("O Back"), right, accent, 2, false);
}

TILEFINCH_OUT_OF_LINE void psp_ui_draw_diagnostic_qr(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent)
{
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {0, 0, width, height}, PSP_THEME_GROUND, 4);
    const TilefinchDiagnosticQrView *view = ui->diagnostic_qr;
    if (view == NULL || view->modules == NULL
        || view->module_count != TILEFINCH_DIAGNOSTIC_QR_MODULES) {
        UiRect box = {54, 31, width - 108, 210};
        psp_ui_draw_panel_shell(pixels, width, height, stride, box);
        psp_ui_fill_round_edge_bar(pixels, width, height, stride, box,
                            PSP_THEME_RADIUS_PANEL, 4, accent);
        psp_ui_draw_text_bold(pixels, width, height, stride,
                       box.x + 18, box.y + 18,
                       "Diagnostic QR", 24, PSP_THEME_TEXT, 2);
        psp_ui_draw_text(pixels, width, height, stride,
                  box.x + 18, box.y + 54,
                  "Build a QR report from Tilefinch's", 42,
                  PSP_THEME_TEXT_BODY, 2);
        psp_ui_draw_text(pixels, width, height, stride,
                  box.x + 18, box.y + 76,
                  "existing diagnostic logs.", 42,
                  PSP_THEME_TEXT_BODY, 2);
        psp_ui_draw_text_with_font(
            pixels, width, height, stride,
            box.x + 18, box.y + 112,
            ui->status[0] == '\0'
                ? "The log files stay unchanged." : ui->status,
            46, box.x + box.width - 18,
            ui->status[0] == '\0' ? PSP_THEME_TEXT_MUTED : PSP_THEME_WARN,
            2, NULL, false);
        psp_ui_draw_text(pixels, width, height, stride,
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
    psp_ui_draw_text_bold(pixels, width, height, stride, text_x, 10,
                   "Diagnostic", 22, PSP_THEME_TEXT, 2);
    psp_ui_draw_text_bold(pixels, width, height, stride, text_x, 29,
                   "report", 22, PSP_THEME_TEXT, 2);
    psp_ui_draw_text(pixels, width, height, stride, text_x, 58,
              version, 30, PSP_THEME_TEXT_BODY, 1);
    psp_ui_draw_text(pixels, width, height, stride, text_x, 71,
              view->device, 24, PSP_THEME_TEXT_BODY, 1);
    psp_ui_draw_text(pixels, width, height, stride, text_x, 84,
              firmware, 26, PSP_THEME_TEXT_BODY, 1);
    psp_ui_draw_text(pixels, width, height, stride, text_x, 103,
              part, 22, accent, 2);
    psp_ui_draw_text(pixels, width, height, stride, text_x, 120,
              page, 22, accent, 1);
    psp_ui_draw_text(pixels, width, height, stride, text_x, 136,
              tilefinch_ui_text("Error"), 12, PSP_THEME_TEXT_MUTED, 1);
    psp_ui_draw_text_with_font(
        pixels, width, height, stride, text_x, 149,
        view->error_summary, 34, width - 6,
        PSP_THEME_TEXT_BODY, 1, NULL, false);
    psp_ui_draw_text(pixels, width, height, stride, text_x, 174,
              "Take a clear photo", 30, PSP_THEME_TEXT, 1);
    psp_ui_draw_text(pixels, width, height, stride, text_x, 187,
              "of every QR page.", 30, PSP_THEME_TEXT, 1);
    psp_ui_draw_text(pixels, width, height, stride, text_x, 207,
              "Report ID", 20, PSP_THEME_TEXT_MUTED, 1);
    psp_ui_draw_text(pixels, width, height, stride, text_x, 220,
              view->report_id, 12, PSP_THEME_TEXT_BODY, 1);
    psp_ui_draw_text(pixels, width, height, stride, text_x, 243,
              "L/R Page", 20, accent, 1);
    psp_ui_draw_text(pixels, width, height, stride, text_x, 256,
              tilefinch_ui_text("Up/Down Part  O Back"), 28, PSP_THEME_TEXT_BODY, 1);
}

static uint16_t ui_fade_step(uint16_t token, unsigned step);

/* `fade` is the boot entrance's settle step; every ordinary caller passes
   2, the settled value, and pays nothing for it. */
static void draw_surface_status(
    uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, const char *heading, unsigned fade)
{
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {0, 0, width, UI_SURFACE_STATUS_HEIGHT},
              PSP_THEME_CHROME_BAR, 4);
    /*
     * One vertical rule for the whole bar: cap-height text drawn at y=3
     * puts the 11px face's caps on rows 5..12, which shares an optical
     * centre with the battery outline's rows 4..12. Heading, clock and
     * battery then read as a single line.
     */
    psp_ui_draw_text(pixels, width, height, stride, PSP_THEME_SPACE_L, 3,
              heading, 20, ui_fade_step(PSP_THEME_TEXT_BODY, fade), 1);
    if (!psp_ui_device_status.valid) return;
    UiRect battery = {width - 34, 4, 17, 9};
    /* The clock right-aligns against whatever is next to it: the battery
       when there is no signal to show, or the wifi cluster when there is. */
    int clock_anchor = battery.x - PSP_THEME_SPACE_S;
    if (psp_ui_device_status.wifi_valid) {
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
            uint16_t color = i < psp_ui_device_status.wifi_bars
                ? ui_fade_step(accent, fade)
                : ui_fade_step(PSP_THEME_TEXT_FAINT, fade);
            psp_ui_fill_rect(pixels, width, height, stride,
                      (UiRect) {bar_x, base_y - bar_height,
                                bar_width, bar_height},
                      color, 4);
        }
        clock_anchor = cluster_left - PSP_THEME_SPACE_S;
    }
    /* Right-align against the neighbour rather than a fixed column:
       the 12-hour string is wider than the 24-hour one. */
    psp_ui_draw_text_right_aligned(
        pixels, width, height, stride, clock_anchor, 3,
        psp_ui_device_status.clock, sizeof(psp_ui_device_status.clock) - 1u,
        ui_fade_step(PSP_THEME_TEXT_BODY, fade), 1, false);
    psp_ui_draw_battery_status(pixels, width, height, stride, battery,
                        ui_fade_step(PSP_THEME_TEXT_MUTED, fade), accent);
}

static void draw_surface_hint(
    uint16_t *pixels, int width, int height, int stride, const char *hint,
    unsigned fade)
{
    int top = height - UI_SURFACE_HINT_HEIGHT;
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {0, top, width, UI_SURFACE_HINT_HEIGHT},
              PSP_THEME_HINT_BAR, 4);
    /* Caps of the label face occupy y+2..y+9, so +2 centres the 8px caps
       in the 15px bar. */
    psp_ui_draw_text(pixels, width, height, stride, PSP_THEME_SPACE_L, top + 2,
              hint, 60, ui_fade_step(PSP_THEME_TEXT_MUTED, fade), 1);
}

size_t psp_ui_home_tile_count(const PspUiState *ui)
{
    if (ui == NULL || ui->home == NULL) return 0u;
    size_t tiles = ui->home->tile_count;
    return tiles > PSP_UI_HOME_TILE_LIMIT ? PSP_UI_HOME_TILE_LIMIT : tiles;
}

UiRect psp_ui_home_row_rect(const PspUiState *ui, size_t row)
{
    size_t tiles = psp_ui_home_tile_count(ui);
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
    psp_ui_fill_rect(pixels, width, height, stride,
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
                ? psp_ui_search_engine_name(ui->search_engine) : browser_quick_search_name(target);
            int x = 110 + i * 116;
            psp_ui_draw_text(pixels, width, height, stride, x, 3, i ? "R" : "L", 1,
                      ui_fade_step(accent.accent, entrance.furniture), 1);
            psp_ui_draw_text_with_font(pixels, width, height, stride, x + 13, 3,
                name, 16, x + 112, ui_fade_step(PSP_THEME_TEXT_BODY, entrance.furniture),
                1, NULL, false);
        }
    }

    size_t tiles = psp_ui_home_tile_count(ui);
    size_t rows = psp_ui_home_row_count(ui);
    /* The focus-settle budget is spent brightening the ring the move landed
       on, so a move reads as arriving somewhere rather than teleporting. */
    bool settling = ui->focus_settle_frames != 0;
    for (size_t at = 0; at < tiles; at++) {
        UiRect tile = psp_ui_home_row_rect(ui, at);
        /* The entrance's rise is one offset added to the layout, so the
           tiles that climb are the same tiles hit-testing already knows
           about; nothing about the settled geometry moves. */
        tile.y += entrance.tile_rise;
        bool selected = at == ui->home_selection && !entrance.entering;
        /* The ring is the card's silhouette grown by the stroke, painted
           first and then covered by the card itself. A square psp_ui_outline_rect
           around a radius-5 card left its corner pixels poking out. */
        if (selected)
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {tile.x - PSP_THEME_FOCUS_STROKE,
                          tile.y - PSP_THEME_FOCUS_STROKE,
                          tile.width + 2 * PSP_THEME_FOCUS_STROKE,
                          tile.height + 2 * PSP_THEME_FOCUS_STROKE},
                PSP_THEME_RADIUS_CARD + PSP_THEME_FOCUS_STROKE,
                settling ? accent.accent_high : accent.accent, 4);
        psp_ui_fill_round_rect(
            pixels, width, height, stride, tile, PSP_THEME_RADIUS_CARD,
            selected ? PSP_THEME_SURFACE_FOCUS : PSP_THEME_SURFACE, 4);
        /* No per-tile adornment: the title is the tile. */
        psp_ui_draw_page_text(
            pixels, width, height, stride,
            tile.x + PSP_THEME_SPACE_M, tile.y + PSP_THEME_SPACE_M + 2,
            ui->home->tiles[at].label, PSP_UI_HOME_LABEL_CAPACITY,
            tile.x + tile.width - PSP_THEME_SPACE_S,
            PSP_THEME_TEXT, 2, NULL, true);
        if (ui->home->tiles[at].detail_is_host)
            psp_ui_draw_host_text(
                pixels, width, height, stride,
                tile.x + PSP_THEME_SPACE_M, tile.y + 38,
                ui->home->tiles[at].detail,
                tile.x + tile.width - PSP_THEME_SPACE_S,
                PSP_THEME_TEXT_MUTED, 1, false);
        else
            psp_ui_draw_text_with_font(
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
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
                        UI_HOME_MARGIN + PSP_THEME_SPACE_M,
                        UI_HOME_CONTINUE_LABEL_Y, tilefinch_ui_text("CONTINUE"),
                        width - UI_HOME_MARGIN - PSP_THEME_SPACE_M,
                        ui_fade_step(PSP_THEME_TEXT_MUTED, entrance.furniture),
                        1, false);
    if (rows == tiles) {
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride,
            UI_HOME_MARGIN + PSP_THEME_SPACE_M,
            UI_HOME_CONTINUE_TOP + 4, tilefinch_ui_text("NOTHING OPEN YET"),
            width - UI_HOME_MARGIN - PSP_THEME_SPACE_M,
            ui_fade_step(PSP_THEME_TEXT_BODY, entrance.furniture), 1, false);
    }
    for (size_t at = tiles; at < rows; at++) {
        UiRect row = psp_ui_home_row_rect(ui, at);
        bool selected = at == ui->home_selection && !entrance.entering;
        const PspUiHomeEntry *entry = &ui->home->continues[at - tiles];
        if (selected) {
            psp_ui_fill_round_rect(
                pixels, width, height, stride, row, PSP_THEME_RADIUS_ROW,
                PSP_THEME_SURFACE_FOCUS, 4);
            psp_ui_fill_round_edge_bar(
                pixels, width, height, stride, row, PSP_THEME_RADIUS_ROW,
                PSP_THEME_FOCUS_STROKE,
                settling ? accent.accent_high : accent.accent);
        }
        psp_ui_draw_page_text(
            pixels, width, height, stride,
            row.x + PSP_THEME_SPACE_M, row.y + 4, entry->label,
            PSP_UI_HOME_LABEL_CAPACITY, row.x + row.width - 150,
            ui_fade_step(selected ? PSP_THEME_TEXT : PSP_THEME_TEXT_BODY,
                         entrance.furniture), 1, NULL, selected);
        psp_ui_draw_text_right_aligned(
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

TILEFINCH_OUT_OF_LINE void psp_ui_draw_home(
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

TILEFINCH_OUT_OF_LINE void psp_ui_draw_collections(
                             const PspUiState *ui, uint16_t *pixels,
                             int width, int height, int stride,
                             UiSurfaceAccent accent)
{
    psp_ui_fill_rect(pixels, width, height, stride,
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

    size_t rows = psp_ui_collections_row_count(ui);
    char count[16];
    snprintf(count, sizeof(count), "%u", (unsigned) rows);
    /* Same right rail the rows' trailing details use, so the column has
       one edge instead of two 8px apart. */
    int count_right = width - UI_HOME_MARGIN - PSP_THEME_SPACE_M;
    psp_ui_draw_text_right_aligned(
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
        - psp_ui_chrome_text_width_bytes(count, strlen(count), 1, false)
        - PSP_THEME_SPACE_L;
    int space = strip_right - UI_HOME_MARGIN;
    int total = -PSP_THEME_SPACE_XS;
    unsigned active_section = ui->collections_section % SECTIONS;
    for (unsigned at = 0; at < SECTIONS; at++) {
        names[at] = ui_collection_section_name(at);
        chips[at] = psp_ui_chrome_text_width_bytes(names[at], strlen(names[at]), 1,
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
        psp_ui_draw_chevron(pixels, width, height, stride, section_x + 2, arrow_y,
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
            psp_ui_fill_round_rect(
                pixels, width, height, stride, chip,
                PSP_THEME_RADIUS_CHIP, accent.accent, 4);
        psp_ui_draw_text_with_font(
            pixels, width, height, stride,
            chip.x + PSP_THEME_SPACE_M, chip.y + 3, names[at],
            TILEFINCH_UI_TRANSLATION_BYTES,
            /* The chip is sized to its own label, so the ellipsis reserve
               the shared text helper applies would clip a name that fits. */
            chip.x + chip.width + 3 * psp_ui_ellipsis_advance(1, active, NULL),
            active ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_MUTED,
            1, NULL, active);
        section_x += chip.width + PSP_THEME_SPACE_XS;
    }
    if (last_shown + 1u < SECTIONS)
        psp_ui_draw_chevron(pixels, width, height, stride, section_x + 1, arrow_y,
                     1, PSP_THEME_TEXT_FAINT);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {0, UI_COLLECTIONS_ROW_TOP - 6, width, 1},
              PSP_THEME_LINE, 4);

    if (rows == 0) {
        const char *empty = ui->collections == NULL
                || ui->collections->empty_message == NULL
            ? "NOTHING HERE YET" : ui->collections->empty_message;
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, UI_HOME_MARGIN,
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
            psp_ui_fill_round_rect(
                pixels, width, height, stride, box, PSP_THEME_RADIUS_ROW,
                activating
                    ? blend565(accent.accent, PSP_THEME_SURFACE_FOCUS, 2)
                    : PSP_THEME_SURFACE_FOCUS,
                4);
            psp_ui_fill_round_edge_bar(
                pixels, width, height, stride, box, PSP_THEME_RADIUS_ROW,
                PSP_THEME_FOCUS_STROKE,
                confirm ? PSP_THEME_DANGER
                        : (ui->focus_settle_frames != 0
                               ? accent.accent_high : accent.accent));
        }
        int trailing_width = row->trailing[0] == '\0' ? 0
            : psp_ui_chrome_text_width_bytes(
                  row->trailing, strlen(row->trailing), 2, false)
              + PSP_THEME_SPACE_L;
        int content_x = box.x + PSP_THEME_SPACE_M;
        if (row->app_theme_valid) {
            /* The install preview's 1 px muted ring: it clears the focus
               bar on the left and leaves 3 px before the icon. */
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {content_x - 1, box.y + 6, 7, 24}, 3,
                PSP_THEME_TEXT_MUTED, 4);
            psp_ui_fill_round_rect(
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
            psp_ui_draw_file_name_text(
                pixels, width, height, stride, content_x, box.y + 1,
                row->title, row_right,
                selected ? PSP_THEME_TEXT : PSP_THEME_TEXT_BODY, 2,
                selected);
        else
            psp_ui_draw_page_text(
                pixels, width, height, stride,
                content_x, box.y + 1, row->title, 64, row_right,
                selected ? PSP_THEME_TEXT : PSP_THEME_TEXT_BODY, 2, NULL,
                selected);
        if (confirm)
            psp_ui_draw_text_with_font(
                pixels, width, height, stride,
                content_x, box.y + UI_COLLECTIONS_ROW_DETAIL_DY,
                tilefinch_ui_text(row->is_web_app
                                      ? "PRESS SQUARE AGAIN TO UNINSTALL"
                                      : "PRESS SQUARE AGAIN TO DELETE"),
                TILEFINCH_UI_TRANSLATION_BYTES, row_right, PSP_THEME_DANGER, 1,
                NULL, false);
        else if (mode > PSP_BOOKMARK_FILTERED)
            psp_ui_draw_page_text(
                pixels, width, height, stride, content_x, box.y + UI_COLLECTIONS_ROW_DETAIL_DY,
                row->detail, 64, row_right, PSP_THEME_TEXT_MUTED, 1, NULL, false);
        else
            draw_url_text(
                pixels, width, height, stride,
                content_x, box.y + UI_COLLECTIONS_ROW_DETAIL_DY,
                row->detail, 64, row_right, PSP_THEME_TEXT_MUTED, 1, false);
        if (row->trailing[0] != '\0')
            psp_ui_draw_text_right_aligned(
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
        psp_ui_draw_vertical_chevron(
            pixels, width, height, stride, width - 10,
            UI_COLLECTIONS_ROW_TOP + 4, -1, PSP_THEME_TEXT_FAINT, 4);
    if (end < rows)
        psp_ui_draw_vertical_chevron(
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
                             int stride, UiRect rect, bool portrait,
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
                      portrait ? width - 1 - (rect.y + y) : rect.x + x,
                      portrait ? rect.x + x : rect.y + y,
                      tilefinch_rgb565_pack_codes(red, green, blue));
        }
    }
}

void psp_ui_draw_loading(const PspUiState *ui, uint16_t *pixels, int width,
                         int height, int stride, uint16_t accent)
{
    if (!ui->loading && !ui->page_activation_busy) return;
    /* One strip: determinate progress when known, otherwise a moving segment.
       Stacking activity and completion in adjacent rows read as two bars. */
    UiSurfaceAccent ramp = psp_ui_surface_accent(
        (BrowserChromeTheme) ui->chrome_theme);
    (void) accent;
    int y = ui->chrome_visible && !ui->portrait ? UI_TOP_HEIGHT : 0;
    int span = ui->portrait ? height : width;
    if (ui->loading && ui->progress_per_mille >= 0) {
        int filled = span * ui->progress_per_mille / 1000;
        psp_ui_fill_rect(pixels, width, height, stride,
                  ui->portrait ? (UiRect){width - 3, 0, 3, height}
                               : (UiRect){0, y, width, 3}, PSP_THEME_LINE, 4);
        fill_accent_ramp(pixels, width, height, stride,
                         (UiRect) { 0, y, filled, 3 }, ui->portrait,
                         ramp.accent, ramp.accent_high);
    } else {
        int segment = span / 4;
        int range = span + segment;
        int position = (int) (ui->loading_phase * 4u % (unsigned) range);
        fill_accent_ramp(pixels, width, height, stride,
                         (UiRect) { position - segment, y, segment, 3 }, ui->portrait,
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
    psp_ui_draw_text(pixels, width, height, stride, x, y, label, 1, color, scale);
}

TILEFINCH_OUT_OF_LINE void psp_ui_draw_text_entry(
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
    psp_ui_draw_panel_shell(pixels, width, height, stride, box);
    /* Keep the control legends out of the LCD's least reliable bottom
       scanlines. The keyboard is lifted below to leave this full-height
       hint region without overlapping its selected-cell expansion. */
    psp_ui_draw_panel_hint_bar(pixels, width, height, stride, box,
                        box.y + box.height - 40);
    psp_ui_draw_text(
        pixels, width, height, stride, box.x + 14, box.y + 11,
        view->description == NULL ? "Enter text" : view->description,
        30, text, 2);
    psp_ui_draw_text(
        pixels, width, height, stride, box.x + box.width - 114,
        box.y + 14,
        view->numbers
            ? (view->shifted ? "Symbols" : "Numbers")
            : (view->shifted ? "Uppercase" : "Lowercase"),
        12, accent, 1);

    UiRect input = {box.x + 12, box.y + 39, box.width - 24, 30};
    if (view->replace_all) {
        psp_ui_fill_round_rect(pixels, width, height, stride, input,
                        PSP_THEME_RADIUS_ROW + PSP_THEME_FOCUS_STROKE,
                        accent, 4);
        psp_ui_fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {input.x + PSP_THEME_FOCUS_STROKE,
                      input.y + PSP_THEME_FOCUS_STROKE,
                      input.width - 2 * PSP_THEME_FOCUS_STROKE,
                      input.height - 2 * PSP_THEME_FOCUS_STROKE},
            PSP_THEME_RADIUS_ROW, field, 4);
    } else {
        psp_ui_fill_round_rect(pixels, width, height, stride, input,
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
    psp_ui_draw_text(
        pixels, width, height, stride, input.x + 9, input.y + 10,
        view->text + start, visible_characters, text, 1);
    if (!view->replace_all) {
        size_t cursor_offset = cursor >= start ? cursor - start : 0;
        if (cursor_offset > visible_characters)
            cursor_offset = visible_characters;
        int cursor_x = input.x + 9 + psp_ui_chrome_text_width_bytes(
            view->text + start, cursor_offset, 1, false);
        if (cursor_x > input.x + input.width - 4)
            cursor_x = input.x + input.width - 4;
        psp_ui_fill_rect(
            pixels, width, height, stride,
            (UiRect) {cursor_x, input.y + 8, 1, 16}, accent, 4);
    }

    psp_ui_draw_text(
        pixels, width, height, stride, box.x + 15, box.y + 80,
        "BOOKMARKS AND HISTORY", 24, muted, 1);
    if (view->suggestion_count == 0) {
        psp_ui_draw_text(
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
            psp_ui_fill_round_rect(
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
        psp_ui_fill_round_rect(
            pixels, width, height, stride, source_badge,
            PSP_THEME_RADIUS_CHIP,
            selected ? PSP_THEME_ON_ACCENT
                     : (bookmark ? accent : PSP_THEME_SURFACE_FOCUS), 4);
        const char *source_label = bookmark ? "B" : "H";
        int source_label_width = psp_ui_chrome_text_width_bytes(
            source_label, 1u, 1, true);
        psp_ui_draw_text_bold(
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
            psp_ui_draw_page_text(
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
        psp_ui_fill_round_rect(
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
            x + 34, y + (selected ? 16 : 18),
            danzeff_input_character(
                mode, view->shifted, cell,
                DANZEFF_INPUT_CIRCLE), character_color, character_scale);
      }
    }
    psp_ui_draw_text(
        pixels, width, height, stride, box.x + 14,
        box.y + box.height - 35,
        "Stick center + TRI Delete   L Mode   R Shift", 48, muted, 1);
    psp_ui_draw_text(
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

TILEFINCH_OUT_OF_LINE void psp_ui_draw_text_picker(const TilefinchSelection *s,
    uint16_t *pixels, int width, int height, int stride, uint16_t accent)
{
    if (!s) return;
    for (unsigned i = 0; i < s->count; i++) {
        TilefinchRect r = s->rects[i];
        /* Page coordinates are physical even in a mirrored browser UI. */
        UiRect box = ui_mirrored((UiRect){r.x, r.y, r.width, r.height});
        psp_ui_fill_rect(pixels, width, height, stride, box, accent, 1);
        psp_ui_outline_rect(pixels, width, height, stride, box, accent, 1);
    }
    /* Keep the moving endpoint visible even on the last line. */
    UiRect box = {6, s->tip_y >= height / 2 ? 4 : height - 48, width - 12, 44};
    psp_ui_draw_panel_shell(pixels, width, height, stride, box);
    psp_ui_draw_panel_hint_bar(pixels, width, height, stride, box, box.y + 24);
    const char *action = s->limit ? "Selection too long"
        : s->extending ? "X Copy   □ More" : "X Start   □ More";
    const char *label = tilefinch_ui_text(action);
    int left = box.x + box.width - 12 - psp_ui_chrome_text_width_bytes(label, strlen(label), 1, true);
    if (left < box.x + box.width / 2) left = box.x + box.width / 2;
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 12, box.y + 8,
        s->text, left - 8, PSP_THEME_TEXT_BODY, 1, false);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 8, label,
        box.x + box.width - 8, accent, 1, true);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 12, box.y + 26,
        tilefinch_ui_text("Left/right: word   Up/down: line   L/R: letter"),
        box.x + box.width - 8, PSP_THEME_TEXT_BODY, 1, false);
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
    psp_ui_fill_round_rect(                                                \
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
        psp_ui_fill_rect(                                                   \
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
    UiSurfaceAccent accent = psp_ui_surface_accent(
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

    psp_ui_fill_rect(pixels, width, height, stride,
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
        int text_width = psp_ui_chrome_text_width_bytes(
            view->branch_status, strlen(view->branch_status), 1, false);
        psp_ui_draw_text(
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
    psp_ui_fill_rect(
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
    psp_ui_draw_text(
        pixels, width, height, stride, (width - title_width) / 2, 119,
        "TILEFINCH", 9, text, 2);

    /* This view normally lasts only a fraction of boot. Keep one quiet,
       truthful progress cue so a slow Memory Stick never looks like a hang. */
    UiRect track = {width / 2 - 90, 158, 180, 3};
    psp_ui_fill_round_rect(
        pixels, width, height, stride, track, 1, panel, 4);
    int progress = progress_per_mille;
    if (progress < 0) progress = 80;
    if (progress > 1000) progress = 1000;
    int filled = track.width * progress / 1000;
    if (filled < 20) filled = 20;
    psp_ui_fill_round_rect(
        pixels, width, height, stride,
        (UiRect) {track.x, track.y, filled, track.height}, 1, accent, 4);

    /* Translated only once the profile's catalog is bound (a failure after
       startup); before that the catalog answers in English. */
    const char *message = tilefinch_ui_text(
        status == NULL || status[0] == '\0' ? "STARTING BROWSER" : status);
    int message_width = psp_ui_chrome_text_width_bytes(message, strlen(message), 1,
                                                false);
    if (message_width > width - 32) message_width = width - 32;
    psp_ui_draw_fitted_ui_text(
        pixels, width, height, stride, (width - message_width) / 2, 174,
        message, width - 16, text, 1, false);
    const char *hold = tilefinch_ui_text("HOLD L WHILE STARTING");
    int hold_width = psp_ui_chrome_text_width_bytes(hold, strlen(hold), 1, false);
    if (hold_width > width - 32) hold_width = width - 32;
    psp_ui_draw_fitted_ui_text(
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
    psp_ui_draw_text(
        pixels, width, height, stride, 16, 53, "TILEFINCH", 9,
        heading, 2);
    UiRect search = {16, 75, width - 32, 34};
    psp_ui_fill_round_rect(
        pixels, width, height, stride, search, 9, card, 4);
    psp_ui_outline_rect(
        pixels, width, height, stride, search, accent, 2);
    psp_ui_draw_text(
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
        psp_ui_fill_round_rect(
            pixels, width, height, stride, cards[at], 8, card, 4);
        psp_ui_outline_rect(
            pixels, width, height, stride, cards[at], border, 1);
        psp_ui_draw_text(
            pixels, width, height, stride,
            cards[at].x + 14, cards[at].y + 11, names[at],
            strlen(names[at]),
            heading, 2);
        psp_ui_draw_text(
            pixels, width, height, stride,
            cards[at].x + 14, cards[at].y + 39,
            descriptions[at], strlen(descriptions[at]), muted, 1);
    }

    const char *message =
        status == NULL || status[0] == '\0' ? "PREPARING HOME" : status;
    size_t message_length = strlen(message);
    if (message_length > 46u) message_length = 46u;
    psp_ui_draw_text(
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
    psp_ui_outline_rect(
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

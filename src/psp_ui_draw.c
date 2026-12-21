/*
 * The chrome's drawing kit: pixel and shape primitives, the chrome glyph
 * cache, text measuring and painting, and the browser's top and bottom
 * bars. The other src/psp_ui*.c units paint through these.
 */
#include "psp_ui_internal.h"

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

UiDeviceStatus psp_ui_device_status;

static void ui_format_clock(char *out, size_t size);

UiChromePalette psp_ui_chrome_palette(BrowserChromeTheme theme)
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

UiSurfaceAccent psp_ui_surface_accent(BrowserChromeTheme theme)
{
    psp_ui_theme_select(theme);
    return (UiSurfaceAccent) {
        PSP_THEME_ACCENT, PSP_THEME_ACCENT_HI };
}

/*
 * A list panel drawn for a right-to-left interface language is mirrored
 * about a vertical axis: the painter keeps its left-to-right coordinates and
 * these primitives map x to `psp_ui_mirror_axis - x` (a pixel) or the rectangle
 * that mirrors it. Zero, as for everything else, draws as given. Text is
 * placed by the mirrored rule but its glyphs are never flipped
 * (psp_ui_draw_text_with_font). Only the owner of the chrome paints, one surface at
 * a time, so one value serves.
 */
int psp_ui_mirror_axis;

bool psp_ui_chrome_right_to_left(void)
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
    bool leftward = psp_ui_chrome_right_to_left();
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

void psp_ui_fill_rect(uint16_t *pixels, int width, int height, int stride,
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

void psp_ui_outline_rect(uint16_t *pixels, int width, int height, int stride,
                         UiRect rect, uint16_t color, int thickness)
{
    if (rect.width <= 0 || rect.height <= 0 || thickness <= 0) return;
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) { rect.x, rect.y, rect.width, thickness }, color, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) { rect.x, rect.y + rect.height - thickness,
                         rect.width, thickness }, color, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) { rect.x, rect.y, thickness, rect.height }, color, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) { rect.x + rect.width - thickness, rect.y,
                         thickness, rect.height }, color, 4);
}

void psp_ui_fill_round_rect(uint16_t *pixels, int width, int height, int stride,
                            UiRect rect, int radius, uint16_t color,
                            unsigned opacity)
{
    if (radius < 1) {
        psp_ui_fill_rect(pixels, width, height, stride, rect, color, opacity);
        return;
    }
    /* Mirrored once, here: the corners below are written directly. */
    int axis = psp_ui_mirror_axis;
    rect = ui_mirrored(rect);
    psp_ui_mirror_axis = 0;
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) { rect.x + radius, rect.y,
                         rect.width - radius * 2, rect.height },
              color, opacity);
    psp_ui_fill_rect(pixels, width, height, stride,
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
    psp_ui_mirror_axis = axis;
}

/*
 * How far row `y` of a `radius`-rounded `bounds` is inset from its own
 * straight edge. Uses the same corner test psp_ui_fill_round_rect uses, so an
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
void psp_ui_fill_round_edge_bar(
    uint16_t *pixels, int width, int height, int stride,
    UiRect bounds, int radius, int thickness, uint16_t color)
{
    for (int y = bounds.y; y < bounds.y + bounds.height; y++) {
        int inset = round_rect_inset(bounds, radius, y);
        if (inset >= thickness) continue;
        psp_ui_fill_rect(pixels, width, height, stride,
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
void psp_ui_draw_panel_shell(uint16_t *pixels, int width, int height,
                             int stride, UiRect box)
{
    /* The light stays where it is when a panel is mirrored. */
    psp_ui_fill_round_rect(pixels, width, height, stride,
                    (UiRect) {box.x + (psp_ui_mirror_axis != 0 ? -4 : 4),
                              box.y + 5, box.width, box.height},
                    PSP_THEME_RADIUS_PANEL, rgb565(0, 0, 0), 2);
    psp_ui_fill_round_rect(pixels, width, height, stride, box,
                    PSP_THEME_RADIUS_PANEL, PSP_THEME_PANEL, 4);
}

/* The separator under a panel title. */
void psp_ui_draw_panel_rule(uint16_t *pixels, int width, int height,
                            int stride, UiRect box, int y)
{
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {box.x, y, box.width, 1}, PSP_THEME_LINE, 4);
}

/*
 * The hint row a panel's legend sits on: a HINT_BAR band running to the
 * panel's bottom edge, its corners following the panel's own silhouette.
 * `text_top` is the y the legend already draws at, so the band is sized to
 * the text instead of the text being moved to fit a band.
 */
void psp_ui_draw_panel_hint_bar(uint16_t *pixels, int width, int height,
                                int stride, UiRect box, int text_top)
{
    int top = text_top - 3;
    if (top < box.y) top = box.y;
    for (int y = top; y < box.y + box.height; y++) {
        int inset = round_rect_inset(box, PSP_THEME_RADIUS_PANEL, y);
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {box.x + inset, y, box.width - 2 * inset, 1},
                  PSP_THEME_HINT_BAR, 4);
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
            psp_ui_fill_rect(pixels, width, height, stride,
                      (UiRect) { x + column * scale, y + row * scale,
                                 scale, scale }, color, 4);
        }
    }
}

static void draw_unicode_fallback(uint16_t *pixels, int width, int height,
                                  int stride, int x, int y, uint16_t color,
                                  int scale)
{
    psp_ui_outline_rect(pixels, width, height, stride,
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
static bool chrome_glyph_slot_retryable(uint8_t state);

/* Rasterize every printable ASCII glyph at one chrome scale, both weights,
   on the calling thread. Idempotent: cached glyphs are not reloaded. */
void psp_ui_chrome_preload_scale_weights(int scale, size_t weights)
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
            if (psp_ui_chrome_font_glyph(codepoint, scale, weight == 1u, NULL)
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
    if (!psp_ui_chrome_glyph_load_allowed()) return;
    psp_ui_chrome_preload_scale_weights(scale >= 2u ? 2 : 1, 2u);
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
    psp_ui_chrome_preload_scale_weights(scale >= 2u ? 2 : 1, 2u);
}

void psp_ui_set_device_status(
    unsigned hour, unsigned minute, int battery_percent, bool charging,
    bool twelve_hour, int wifi_bars)
{
    if (hour >= 24u || minute >= 60u || battery_percent < 0) {
        memset(&psp_ui_device_status, 0, sizeof(psp_ui_device_status));
        return;
    }
    /*
     * Some packs report over 100% transiently while charging. That is a
     * reading to clamp, not a reason to blank the clock and the battery
     * along with it.
     */
    if (battery_percent > 100) battery_percent = 100;
    psp_ui_device_status.hour = (uint8_t) hour;
    psp_ui_device_status.minute = (uint8_t) minute;
    psp_ui_device_status.battery_percent = (uint8_t) battery_percent;
    psp_ui_device_status.charging = charging;
    psp_ui_device_status.twelve_hour = twelve_hour;
    psp_ui_device_status.valid = true;
    ui_format_clock(psp_ui_device_status.clock, sizeof(psp_ui_device_status.clock));
    /* A negative count means the link is not READY (or this is not a
       live-network build): show no bars at all rather than an empty
       cluster. Otherwise clamp into the drawable 0..MAX range. */
    if (wifi_bars < 0) {
        psp_ui_device_status.wifi_valid = false;
        psp_ui_device_status.wifi_bars = 0;
    } else {
        psp_ui_device_status.wifi_valid = true;
        psp_ui_device_status.wifi_bars =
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

/*
 * Formats the cached wall clock into `out` honouring the PSP's
 * PSP_SYSTEMPARAM_ID_INT_TIME_FORMAT preference: "13:42" in 24-hour mode,
 * "1:42 PM" in 12-hour mode (no leading zero on the hour, as the XMB
 * renders it). Needs 9 bytes.
 */
static void ui_format_clock(char *out, size_t size)
{
    unsigned hour = psp_ui_device_status.hour;
    if (!psp_ui_device_status.twelve_hour) {
        snprintf(out, size, "%u:%02u", hour,
                 (unsigned) psp_ui_device_status.minute);
        return;
    }
    const char *suffix = hour < 12u ? "AM" : "PM";
    unsigned display = hour % 12u;
    if (display == 0u) display = 12u;
    snprintf(out, size, "%u:%02u %s", display,
             (unsigned) psp_ui_device_status.minute, suffix);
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
 * for every caller, and the substitutions below in psp_ui_draw_text_with_font --
 * U+2212 to '-', an unmapped codepoint to the fallback tile -- became
 * unreachable the moment a chrome face was set. Out of line so the
 * composite's instruction-cache ratchet does not pay for it.
 */
/* Whether this thread may rasterize into the cache. Only a cache miss asks. */
bool psp_ui_chrome_glyph_load_allowed(void)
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
bool psp_ui_chrome_unicode_cache_current(void)
{
    uint64_t generation = font_optional_glyph_generation();
    if (chrome_font_cache.unicode_generation == generation) return true;
    if (!psp_ui_chrome_glyph_load_allowed()) return false;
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

const FontGlyph *psp_ui_chrome_font_glyph(
    unsigned codepoint, int scale, bool bold, bool *known_missing)
{
    if (known_missing != NULL) *known_missing = false;
    size_t weight = bold ? 1u : 0u;
    if (chrome_font_cache.faces[weight] == NULL) return NULL;
    size_t size = scale >= 2 ? 1u : 0u;
    if (codepoint < UI_CHROME_GLYPH_FIRST
        || codepoint > UI_CHROME_GLYPH_LAST) {
        if (!psp_ui_chrome_unicode_cache_current()) return NULL;
        UiChromeUnicodeGlyph *victim = NULL;
        UiChromeUnicodeGlyph *entry = chrome_unicode_find(
            NULL, codepoint, weight, size, &victim);
        if (entry != NULL) {
            entry->age = ++chrome_font_cache.unicode_clock;
            if (chrome_glyph_slot_retryable(entry->loaded)
                && psp_ui_chrome_glyph_load_allowed())
                entry->loaded = chrome_glyph_load(
                    weight, codepoint, size == 0u ? 11 : 15,
                    &entry->glyph, entry->loaded);
            if (entry->loaded != 1u) {
                if (known_missing != NULL) *known_missing = true;
                return NULL;
            }
            return &entry->glyph;
        }
        if (victim == NULL || !psp_ui_chrome_glyph_load_allowed()) return NULL;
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
        if (!psp_ui_chrome_glyph_load_allowed()) return NULL;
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
    if (face == NULL || !psp_ui_chrome_unicode_cache_current()) return NULL;
    uint8_t size = (uint8_t) (scale >= 2 ? 2 : 1);
    UiChromeUnicodeGlyph *victim = NULL;
    UiChromeUnicodeGlyph *entry = chrome_unicode_find(
        face, codepoint, 0u, size, &victim);
    if (entry != NULL) {
        entry->age = ++chrome_font_cache.unicode_clock;
        return entry->loaded == 1u ? &entry->glyph : NULL;
    }
    if (victim == NULL || !psp_ui_chrome_glyph_load_allowed()) return NULL;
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
void psp_ui_preferred_face_glyphs_clear(void)
{
    for (size_t at = 0; at < UI_CHROME_UNICODE_GLYPH_LIMIT; at++) {
        UiChromeUnicodeGlyph *entry = &chrome_font_cache.unicode[at];
        if (entry->loaded == 0u || entry->face == NULL) continue;
        if (entry->loaded == 1u) font_glyph_destroy(entry->face, &entry->glyph);
        memset(entry, 0, sizeof(*entry));
        chrome_glyph_state_changed();
    }
}

size_t psp_ui_utf8_character_count(const char *text, size_t bytes)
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
size_t psp_ui_text_next_glyph(const char *text, size_t bytes,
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
            if (characters) *characters = psp_ui_utf8_character_count(text, matched);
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
int psp_ui_ellipsis_advance(int scale, bool bold, const FontGlyph **dot)
{
    bool missing = false;
    const FontGlyph *glyph = psp_ui_chrome_font_glyph('.', scale, bold, &missing);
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
    size_t used = psp_ui_text_next_glyph(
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
    psp_ui_fill_rect(pixels, width, height, stride, (UiRect) {x, y + side - 1, side, 1}, color, 4);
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
        const FontGlyph *glyph = psp_ui_chrome_font_glyph(codepoint, scale, bold, NULL);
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
    int dot_advance = psp_ui_ellipsis_advance(scale, chrome_bold, &dot);
    int ellipsis_reserve = 3 * dot_advance;
    size_t bytes = strlen(text);
    size_t characters = psp_ui_utf8_character_count(text, bytes);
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
            glyph = psp_ui_chrome_font_glyph(codepoint, scale, chrome_bold, NULL);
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
                psp_ui_outline_rect(pixels, width, height, stride,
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
int psp_ui_draw_text_with_font(
    uint16_t *pixels, int width, int height, int stride,
    int x, int y, const char *text, size_t maximum_characters,
    int maximum_x, uint16_t color, int scale, const FontFace *font,
    bool chrome_bold)
{
    int axis = psp_ui_mirror_axis;
    if (axis == 0 || text == NULL)
        return draw_text_physical(pixels, width, height, stride, x, y, text,
                                  maximum_characters, maximum_x, color, scale,
                                  font, chrome_bold);
    if ((text[0] == '>' || text[0] == '<') && text[1] == '\0')
        text = text[0] == '>' ? "<" : ">";
    int drawn = ui_text_drawn_width(text, maximum_characters, x, maximum_x,
                                    scale, font, chrome_bold);
    int left = axis - x - drawn;
    psp_ui_mirror_axis = 0;
    draw_text_physical(pixels, width, height, stride, left, y, text,
                       maximum_characters, left + (maximum_x - x), color,
                       scale, font, chrome_bold);
    psp_ui_mirror_axis = axis;
    return x + drawn;
}

int psp_ui_draw_text(uint16_t *pixels, int width, int height, int stride,
                     int x, int y, const char *text, size_t maximum_characters,
                     uint16_t color, int scale)
{
    return psp_ui_draw_text_with_font(
        pixels, width, height, stride, x, y, text, maximum_characters,
        0x3fffffff, color, scale, NULL, false);
}

int psp_ui_draw_text_bold(
    uint16_t *pixels, int width, int height, int stride,
    int x, int y, const char *text, size_t maximum_characters,
    uint16_t color, int scale)
{
    return psp_ui_draw_text_with_font(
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
int psp_ui_draw_directional_text(
    uint16_t *pixels, int width, int height, int stride,
    int x, int y, const char *text, size_t maximum_characters,
    int maximum_x, int limit, bool right_to_left, bool cut_start,
    uint16_t color, int scale, const FontFace *font, bool bold)
{
    int axis = psp_ui_mirror_axis;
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
            int dots = 3 * psp_ui_ellipsis_advance(scale, bold, NULL);
            size_t bytes = strlen(text), at = 0;
            while (at < bytes && drawn > right - left - dots) {
                unsigned codepoint = 0;
                size_t used = psp_ui_text_next_glyph(text + at, bytes - at,
                                                 &codepoint, NULL);
                if (used == 0) break;
                at += used;
                drawn = ui_text_drawn_width(text + at, maximum_characters, 0,
                                            INT_MAX / 4, scale, font, bold);
            }
            psp_ui_mirror_axis = 0;
            draw_text_physical(pixels, width, height, stride,
                               right - drawn - dots, y, "...", 3u,
                               INT_MAX / 4, color, scale, font, bold);
            psp_ui_mirror_axis = axis;
            text += at;
            left = right - drawn;
            limit = INT_MAX / 4;
        }
    } else if (limit < INT_MAX / 4) {
        limit = left + (limit - x);
    }
    psp_ui_mirror_axis = 0;
    int end = draw_text_physical(pixels, width, height, stride, left, y, text,
                                 maximum_characters, limit, color, scale,
                                 font, bold);
    psp_ui_mirror_axis = axis;
    return axis != 0 ? axis - left : end;
}

/*
 * Page-supplied text in the chrome (the title of a page, tab, bookmark or
 * suggestion) on one row, in display order: right-to-left runs reversed and
 * shaped, cut on the side the text ends, and set against the side it starts
 * (psp_ui_draw_directional_text). Catalog strings are stored already shaped and
 * must not come here, or they would be reversed twice. Left-to-right text
 * in an unmirrored panel draws exactly as psp_ui_draw_text_with_font would.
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

int psp_ui_draw_page_text(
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
    return psp_ui_draw_directional_text(
        pixels, width, height, stride, x, y, shown,
        shown == text ? maximum_characters : UI_PAGE_TEXT_BYTES, maximum_x,
        shown == text ? maximum_x
                      : maximum_x + 3 * psp_ui_ellipsis_advance(scale, bold, NULL),
        right_to_left, false, color, scale, font, bold);
}

/*
 * A file name, or a path to one, is page text too: it starts from its own
 * first strong side whatever the interface language, and one too wide for
 * its space keeps its extension (".mp4"), which says what the file is, and
 * gives up the end of its stem instead.
 */
int psp_ui_draw_file_name_text(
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
    return psp_ui_draw_directional_text(
        pixels, width, height, stride, x, y, shown, UI_PAGE_TEXT_BYTES,
        maximum_x,
        whole ? maximum_x + 3 * psp_ui_ellipsis_advance(scale, bold, NULL)
              : maximum_x,
        right_to_left, false, color, scale, NULL, bold);
}

/* The advance the chrome painter gives one glyph (or opaque cluster key). */
int psp_ui_chrome_glyph_advance(unsigned codepoint, int scale, bool bold)
{
    int symbol_side = ui_button_symbol_side(codepoint, scale);
    if (symbol_side != 0) return symbol_side + 2;
    bool known_missing = false;
    const FontGlyph *glyph = psp_ui_chrome_font_glyph(
        codepoint, scale, bold, &known_missing);
    int advance = glyph != NULL ? glyph->advance : 6 * scale;
    return advance > 0 ? advance : 0;
}

int psp_ui_chrome_text_width_bytes(
    const char *text, size_t maximum_bytes, int scale, bool bold)
{
    if (text == NULL) return 0;
    size_t bytes = strlen(text);
    if (bytes > maximum_bytes) bytes = maximum_bytes;
    int width = 0;
    for (size_t at = 0; at < bytes;) {
        unsigned codepoint = 0;
        size_t used = psp_ui_text_next_glyph(text + at, bytes - at, &codepoint, NULL);
        if (used == 0 || at + used > bytes) break;
        at += used;
        width += psp_ui_chrome_glyph_advance(codepoint, scale, bold);
    }
    return width;
}

/* Native labels are bounded catalog strings, not page titles. Measure in
   pixels, using compact chrome only when necessary; never abbreviate a label
   merely because its translation contains more characters than English. */
int psp_ui_draw_fitted_ui_text(
    uint16_t *pixels, int width, int height, int stride, int x, int y,
    const char *text, int right, uint16_t color, int scale, bool bold)
{
    if (scale > 1 && psp_ui_chrome_text_width_bytes(text, strlen(text), scale, bold) > right - x)
        scale = 1;
    bool fits = psp_ui_chrome_text_width_bytes(text, strlen(text), scale, bold) <= right - x;
    return psp_ui_draw_text_with_font(pixels, width, height, stride, x, y, text,
        TILEFINCH_UI_TRANSLATION_BYTES,
        right + (fits ? 3 * psp_ui_ellipsis_advance(scale, bold, NULL) : 0),
        color, scale, NULL, bold);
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

int psp_ui_draw_text_right_aligned(
    uint16_t *pixels, int width, int height, int stride,
    int right, int y, const char *text, size_t maximum_characters,
    uint16_t color, int scale, bool bold)
{
    size_t bytes = text == NULL ? 0u : strlen(text);
    int text_width = psp_ui_chrome_text_width_bytes(text, bytes, scale, bold);
    int x = right - text_width;
    if (x < 0) x = 0;
    /* The run is already measured to end on `right`, so cancel out the
       helper's ellipsis reserve rather than truncating a string that fits. */
    return psp_ui_draw_text_with_font(
        pixels, width, height, stride, x, y, text, maximum_characters,
        right + 3 * psp_ui_ellipsis_advance(scale, bold, NULL),
        color, scale, NULL, bold);
}

int psp_ui_browser_ui_scale(const PspUiState *ui)
{
    return ui != NULL && ui->browser_ui_scale >= 2u ? 2 : 1;
}

int psp_ui_browser_bottom_height(const PspUiState *ui)
{
    return psp_ui_browser_ui_scale(ui) == 2 ? 29 : UI_BOTTOM_HEIGHT;
}

/* The bottom bar shown alone for a focus change (focus_hint_visible). */
bool psp_ui_focus_hint_shown(const PspUiState *ui)
{
    return ui != NULL && !ui->chrome_visible && ui->focus_hint_visible
        && ui->screen == PSP_UI_SCREEN_PAGE && ui->focus_label_valid
        && !ui->focus_editable && !ui->page_gamepad_capture
        && !ui->page_fullscreen;
}

/* Whether the page's bottom bar covers its last rows this frame. */
bool psp_ui_bottom_bar_shown(const PspUiState *ui)
{
    return (ui->chrome_visible && ui->screen == PSP_UI_SCREEN_PAGE)
        || psp_ui_focus_hint_shown(ui);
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
            bottom = (unsigned) psp_ui_browser_bottom_height(ui);
    } else if (psp_ui_focus_hint_shown(ui)) {
        bottom = (unsigned) psp_ui_browser_bottom_height(ui);
    }
    if (top_rows != NULL) *top_rows = top;
    if (bottom_rows != NULL) *bottom_rows = bottom;
}

void psp_ui_draw_chevron(uint16_t *pixels, int width, int height, int stride,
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

void psp_ui_draw_vertical_chevron(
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

static void draw_lock(uint16_t *pixels, int width, int height, int stride,
                      int x, int y, bool secure, uint16_t color)
{
    if (!secure) {
        psp_ui_outline_rect(pixels, width, height, stride,
                     (UiRect) { x, y + 4, 8, 7 }, color, 1);
        psp_ui_draw_text(pixels, width, height, stride, x + 2, y + 4, "!", 1,
                  color, 1);
        return;
    }
    psp_ui_outline_rect(pixels, width, height, stride,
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

int psp_ui_host_fit_text(const char *text, const UiHostFit *fit, char *out)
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
        ? psp_ui_chrome_text_width_bytes("...", 3u, fit->scale, fit->bold) : 0;
    int host_width = pixels
        ? psp_ui_chrome_text_width_bytes(host + first, authority - first,
                                  fit->scale, fit->bold) : 0;
    int prefix_width = pixels && prefix != 0
        ? psp_ui_chrome_text_width_bytes(text, prefix, fit->scale, fit->bold) : 0;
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
            size_t used = psp_ui_text_next_glyph(host + start, authority - start,
                                             &codepoint, NULL);
            if (used == 0) break;
            if (pixels)
                tail_width -= psp_ui_chrome_glyph_advance(codepoint, fit->scale,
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
    if (psp_ui_host_fit_text(text, &fit, output) < 0) output[0] = '\0';
}

/* Draws a host (see psp_ui_host_fit_text) from x within right. The painter
   never cuts the fitted text again, so its end is always on screen. */
int psp_ui_draw_host_text(
    uint16_t *pixels, int width, int height, int stride, int x, int y,
    const char *host, int right, uint16_t color, int scale, bool bold)
{
    char shown[UI_HOST_SHOWN_BYTES];
    UiHostFit fit = {right - x, scale, bold, sizeof(shown)};
    bool fits = psp_ui_host_fit_text(host, &fit, shown) >= 0;
    if (!fits) copy_string(shown, sizeof(shown), "...");
    /* A host reads left to right, in a mirrored panel too. */
    return psp_ui_draw_directional_text(
        pixels, width, height, stride, x, y, shown, sizeof(shown), right,
        right + (fits ? 3 * psp_ui_ellipsis_advance(scale, bold, NULL) : 0),
        false, false, color, scale, NULL, bold);
}

/* The address field's two lines. Returns whether domain is the page's
   host and port, which is drawn with psp_ui_draw_host_text so it keeps its end;
   otherwise it is the title or Tilefinch's own name. */
bool psp_ui_url_presentation(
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

static int button_legend_width(const char *button, const char *label,
                               int scale)
{
    label = tilefinch_ui_text(label);
    int label_width = psp_ui_chrome_text_width_bytes(label, strlen(label), scale,
                                              false);
    return psp_ui_chrome_text_width_bytes(button, strlen(button), scale, false)
        + (label_width > 0 ? UI_LEGEND_INNER_GAP + label_width : 0);
}

static int draw_button_legend(uint16_t *pixels, int width, int height,
                              int stride, int x, int y, const char *button,
                              const char *label, uint16_t accent, int scale)
{
    int button_end = psp_ui_draw_text(pixels, width, height, stride,
                               x, y, button, 8, accent, scale);
    if (label[0] == '\0') return button_end;
    return psp_ui_draw_text(pixels, width, height, stride,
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

void psp_ui_draw_focus(const PspUiState *ui, uint16_t *pixels, int width,
                       int height, int stride, uint16_t accent)
{
    if (!ui->has_focus) return;
    UiRect focus = {
        ui->focus_x - 4, ui->focus_y - 4,
        ui->focus_width + 8, ui->focus_height + 8
    };
    if (focus.x + focus.width < 0 || focus.y + focus.height < 0
        || focus.x >= width || focus.y >= height) return;
    psp_ui_outline_rect(pixels, width, height, stride, focus,
                 PSP_THEME_GROUND, 4);
    psp_ui_outline_rect(pixels, width, height, stride,
                 (UiRect) {focus.x + 1, focus.y + 1,
                           focus.width - 2, focus.height - 2},
                 accent, 2);
}

void psp_ui_draw_cursor(const PspUiState *ui, uint16_t *pixels, int width,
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
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {x, y, 2, 11}, shadow, ink);
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {x + 2, y + 2, 2, 8}, shadow, ink);
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {x + 4, y + 4, 2, 6}, shadow, ink);
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {x + 1, y + 1, 1, 9}, accent, ink);
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {x + 3, y + 3, 1, 7}, accent, ink);
        return;
    }
    if (ui->cursor_shape == PSP_UI_CURSOR_TEXT) {
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {x - 3, y - 6, 7, 2}, shadow, ink);
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {x - 1, y - 5, 3, 11}, shadow, ink);
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {x - 3, y + 5, 7, 2}, shadow, ink);
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {x, y - 5, 1, 11}, accent, ink);
        return;
    }
    if (ui->cursor_shape == PSP_UI_CURSOR_RESIZE_HORIZONTAL
        || ui->cursor_shape == PSP_UI_CURSOR_RESIZE_VERTICAL) {
        bool horizontal =
            ui->cursor_shape == PSP_UI_CURSOR_RESIZE_HORIZONTAL;
        psp_ui_fill_rect(pixels, width, height, stride,
                  horizontal ? (UiRect) {x - 6, y - 1, 13, 3}
                             : (UiRect) {x - 1, y - 6, 3, 13},
                  shadow, ink);
        psp_ui_fill_rect(pixels, width, height, stride,
                  horizontal ? (UiRect) {x - 5, y, 11, 1}
                             : (UiRect) {x, y - 5, 1, 11},
                  accent, ink);
        /* Arrowheads keep the resize cursor from reading as two parallel
           bars when the dark outline and accent centre line separate on a
           low-response LCD. */
        if (horizontal) {
            psp_ui_fill_rect(pixels, width, height, stride,
                      (UiRect) {x - 5, y - 2, 1, 5}, accent, ink);
            psp_ui_fill_rect(pixels, width, height, stride,
                      (UiRect) {x + 5, y - 2, 1, 5}, accent, ink);
        } else {
            psp_ui_fill_rect(pixels, width, height, stride,
                      (UiRect) {x - 2, y - 5, 5, 1}, accent, ink);
            psp_ui_fill_rect(pixels, width, height, stride,
                      (UiRect) {x - 2, y + 5, 5, 1}, accent, ink);
        }
        return;
    }
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {x - 6, y - 1, 13, 3}, shadow, ink);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {x - 1, y - 6, 3, 13}, shadow, ink);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {x - 5, y, 11, 1}, accent, ink);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {x, y - 5, 1, 11}, accent, ink);
}

void psp_ui_draw_scrollbar(const PspUiState *ui, uint16_t *pixels, int width,
                           int height, int stride, uint16_t accent)
{
    if (ui->maximum_scroll_y <= 0
        || ui->page_scrollbar_width == 2u) return;
    int track_top = ui->chrome_visible ? UI_TOP_HEIGHT + 4 : 4;
    int track_bottom = ui->chrome_visible
        ? height - psp_ui_browser_bottom_height(ui) - 4 : height - 4;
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
    psp_ui_fill_round_rect(pixels, width, height, stride,
                    (UiRect) {
                        width - track_width - 2, track_top,
                        track_width, track_height
                    },
                    1, PSP_THEME_SURFACE, 2);
    psp_ui_fill_round_rect(pixels, width, height, stride,
                    (UiRect) {
                        width - thumb_width - 2, thumb_y,
                        thumb_width, thumb_height
                    },
                    2, accent, 4);
}

void psp_ui_draw_battery_status(uint16_t *pixels, int width, int height, int stride,
                                UiRect body, uint16_t outline, uint16_t accent)
{
    int center_x = body.x + body.width / 2;
    int center_y = body.y + body.height / 2;
    psp_ui_outline_rect(pixels, width, height, stride, body, outline, 1);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {body.x + body.width, center_y - 1, 2, 3}, outline, 4);
    int fill = (body.width - 4) * (int) psp_ui_device_status.battery_percent / 100;
    if (fill > 0)
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {body.x + 2, body.y + 2, fill, body.height - 4},
                  psp_ui_device_status.battery_percent <= 15u ? PSP_THEME_WARN : accent, 4);
    if (psp_ui_device_status.charging) {
        /* Align to the battery body, not to a font's baseline or bearings. */
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {center_x - 2, center_y, 5, 1}, PSP_THEME_TEXT, 4);
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {center_x, center_y - 2, 1, 5}, PSP_THEME_TEXT, 4);
    }
}

static void draw_top_bar(const PspUiState *ui, uint16_t *pixels, int width,
                         int height, int stride, uint16_t panel,
                         uint16_t accent, uint16_t text, uint16_t muted)
{
    int scale = psp_ui_browser_ui_scale(ui);
    (void) panel;
    (void) text;
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) { 0, 0, width, UI_TOP_HEIGHT },
              PSP_THEME_CHROME_BAR, 4);
    /*
     * The common case is this dark bar over a light page, so the bar has to
     * hold its own edge: a LINE hairline at the content edge, not an accent
     * rule that competes with the progress band right below it.
     */
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) { 0, UI_TOP_HEIGHT - 1, width, 1 },
              PSP_THEME_LINE, 4);

    uint16_t back_color =
        ui->can_go_back ? PSP_THEME_TEXT : PSP_THEME_TEXT_FAINT;
    uint16_t forward_color =
        ui->can_go_forward ? PSP_THEME_TEXT : PSP_THEME_TEXT_FAINT;
    psp_ui_fill_round_rect(pixels, width, height, stride,
                    (UiRect) { 7, 7, 25, 25 }, PSP_THEME_RADIUS_CHIP,
                    PSP_THEME_SURFACE, 4);
    psp_ui_fill_round_rect(pixels, width, height, stride,
                    (UiRect) { 37, 7, 25, 25 }, PSP_THEME_RADIUS_CHIP,
                    PSP_THEME_SURFACE, 4);
    psp_ui_draw_chevron(pixels, width, height, stride, 20, 19, -1, back_color);
    psp_ui_draw_chevron(pixels, width, height, stride, 49, 19, 1, forward_color);

    /* Same clock preference as the native surfaces; the address field
       yields whatever the formatted string actually needs. */
    /* Reload is a Square shortcut rather than a pointer target. Keep the
       device status at the trailing edge and spend the reclaimed chip width
       on the address, where it helps on every page. */
    int clock_right = width - 33;
    int clock_left = clock_right;
    if (psp_ui_device_status.valid) {
        clock_left = clock_right
            - psp_ui_chrome_text_width_bytes(
                  psp_ui_device_status.clock, strlen(psp_ui_device_status.clock), 1, false);
    }
    int address_right = psp_ui_device_status.valid
        ? clock_left - PSP_THEME_SPACE_S : width - 8;
    psp_ui_fill_round_rect(pixels, width, height, stride,
                    (UiRect) { 68, 5, address_right - 68, 29 },
                    PSP_THEME_RADIUS_CARD, PSP_THEME_SURFACE, 4);
    /* Semantic, never the accent: secure is OK, a request in flight borrows
       the accent because it is the same "working" signal the progress band
       carries, and anything else is simply muted. */
    draw_lock(pixels, width, height, stride, 77, 12, ui->secure,
              ui->loading ? accent
                          : (ui->secure
                                 ? (ui->custom_ca_bundle_active ? PSP_THEME_WARN
                                                                : PSP_THEME_OK)
                                 : PSP_THEME_TEXT_MUTED));
    char domain[128], detail[256];
    if (psp_ui_url_presentation(
            ui, domain, sizeof(domain), detail, sizeof(detail)))
        psp_ui_draw_host_text(
            pixels, width, height, stride, 91, scale == 2 ? 8 : 7,
            domain, address_right - 5, PSP_THEME_TEXT, scale, true);
    else
        psp_ui_draw_page_text(
            pixels, width, height, stride, 91, scale == 2 ? 8 : 7,
            domain, scale == 2 ? 32 : 64, address_right - 5,
            PSP_THEME_TEXT, scale, NULL, true);
    if (scale == 1 && detail[0] != '\0')
        psp_ui_draw_page_text(
            pixels, width, height, stride, 91, 20, detail, 80,
            address_right - 5, PSP_THEME_TEXT_MUTED, 1, NULL, false);

    if (psp_ui_device_status.valid) {
        const int clock_y = 14;
        psp_ui_draw_text_right_aligned(pixels, width, height, stride,
                                clock_right, clock_y, psp_ui_device_status.clock,
                                sizeof(psp_ui_device_status.clock) - 1u,
                                muted, 1, false);
        /* The chrome face's numerals sit below the text origin. Align the
           battery's center to their visible ink rather than to that origin. */
        psp_ui_draw_battery_status(pixels, width, height, stride,
                            (UiRect) {width - 27, clock_y + 1, 17, 9}, muted, accent);
    }

}

static void draw_bottom_bar(const PspUiState *ui, uint16_t *pixels, int width,
                            int height, int stride, uint16_t panel,
                            uint16_t accent, uint16_t text)
{
    int scale = psp_ui_browser_ui_scale(ui);
    int bottom_height = psp_ui_browser_bottom_height(ui);
    int top = height - bottom_height;
    (void) panel;
    (void) text;
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) { 0, top, width, bottom_height },
              PSP_THEME_HINT_BAR, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) { 0, top, width, 1 }, PSP_THEME_LINE, 4);
    if (ui->page_gamepad_capture) {
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, 7,
            top + (scale == 2 ? 7 : 6),
            scale == 2 ? tilefinch_ui_text("PAGE CONTROLS  START+SELECT EXIT")
                       : tilefinch_ui_text("PAGE CONTROLS  HOLD START+SELECT TO EXIT"),
            width - 7, accent, scale == 2 ? 2 : 1, true);
        return;
    }
    if (ui->captive_portal_active) {
        char domain[128], detail[256];
        bool host = psp_ui_url_presentation(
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
            int label_width = psp_ui_chrome_text_width_bytes(
                label, (size_t) used, label_scale, true);
            UiHostFit fit = {label_right - 7 - label_width, label_scale,
                             true, sizeof(label) - (size_t) used};
            fits = host && psp_ui_host_fit_text(
                domain, &fit, label + used) >= 0;
            if (!host)
                copy_string(label + used, sizeof(label) - (size_t) used,
                            domain);
            /* A right-to-left label reads first, from the right, and the
               host after it, on its left. */
            if (fits && psp_ui_chrome_right_to_left()) {
                copy_string(detail, sizeof(detail), label + used);
                const char *pieces[] = {
                    tilefinch_ui_text("WI-FI SIGN-IN"), ": ", detail};
                psp_ui_join_reading_order(label, sizeof(label), pieces, 3u);
            }
        }
        psp_ui_draw_text_with_font(
            pixels, width, height, stride, 7, top + (scale == 2 ? 7 : 6),
            label, sizeof(label),
            label_right + (fits ? 3 * psp_ui_ellipsis_advance(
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
                - psp_ui_chrome_text_width_bytes(hint, strlen(hint), scale, false);
            if (start - UI_LEGEND_PAIR_GAP >= name_x
                    + psp_ui_chrome_text_width_bytes(name, strlen(name), scale, false))
                psp_ui_draw_fitted_ui_text(pixels, width, height, stride, start,
                    top + (scale == 2 ? 7 : 6), hint, back_x - UI_LEGEND_PAIR_GAP,
                    accent, scale, false);
        }
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, name_x,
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
        psp_ui_draw_text(pixels, width, height, stride, width - 34, top + 7,
                  progress, 5, PSP_THEME_TEXT_MUTED, 1);
        legend_right = width - 34 - UI_LEGEND_PAIR_GAP;
        if (ui->page_requests_blocked != 0) {
            char blocked[12];
            if (ui->page_requests_blocked > 999u)
                snprintf(blocked, sizeof(blocked), "B999+");
            else
                snprintf(blocked, sizeof(blocked), "B%u",
                         (unsigned) ui->page_requests_blocked);
            psp_ui_draw_text_right_aligned(pixels, width, height, stride,
                                    legend_right, top + 7, blocked, 6,
                                    accent, 1, false);
            legend_right -= psp_ui_chrome_text_width_bytes(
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
    uint8_t custom_ca_bundle_active;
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
        && memcmp(&key->device, &psp_ui_device_status, sizeof(key->device)) == 0
        && key->regular_font == chrome_font_cache.faces[0]
        && key->bold_font == chrome_font_cache.faces[1]
        && key->font_epoch == chrome_font_epoch
        && key->scale == (uint8_t) psp_ui_browser_ui_scale(ui)
        && key->can_go_back == (uint8_t) ui->can_go_back
        && key->can_go_forward == (uint8_t) ui->can_go_forward
        && key->secure == (uint8_t) ui->secure
        && key->custom_ca_bundle_active == (uint8_t) ui->custom_ca_bundle_active
        && key->loading == (uint8_t) ui->loading
        && strcmp(key->url, ui->url) == 0
        && strcmp(key->title, ui->title) == 0;
}

void psp_ui_draw_cached_top_bar(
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
        memcpy(&key->device, &psp_ui_device_status, sizeof(key->device));
        key->regular_font = chrome_font_cache.faces[0];
        key->bold_font = chrome_font_cache.faces[1];
        key->font_epoch = chrome_font_epoch;
        key->scale = (uint8_t) psp_ui_browser_ui_scale(ui);
        key->can_go_back = ui->can_go_back;
        key->can_go_forward = ui->can_go_forward;
        key->secure = ui->secure;
        key->custom_ca_bundle_active = ui->custom_ca_bundle_active;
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
        && key->scale == (uint8_t) psp_ui_browser_ui_scale(ui)
        && key->page_gamepad_capture == (uint8_t) ui->page_gamepad_capture
        && key->captive_portal_active == (uint8_t) ui->captive_portal_active
        && key->focus_editable == (uint8_t) ui->focus_editable
        && key->link_hint == (ui->link_hint && ui->focus_link_actions)
        && strcmp(key->focus_label, bottom_bar_focus_label(ui)) == 0
        && strcmp(key->url, ui->url) == 0;
}

void psp_ui_draw_cached_bottom_bar(
    const PspUiState *ui, uint16_t *pixels, int width, int height, int stride,
    uint16_t panel, uint16_t accent, uint16_t text)
{
    int bottom_height = psp_ui_browser_bottom_height(ui);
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
        key->scale = (uint8_t) psp_ui_browser_ui_scale(ui);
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

static int ui_visual_advance(unsigned codepoint, int scale,
                             const FontFace *font, bool bold)
{
    if (font_codepoint_default_ignorable(codepoint)) return 0;
    const FontGlyph *glyph = psp_ui_chrome_font_glyph(codepoint, scale, bold, NULL);
    if (glyph == NULL && font != NULL)
        glyph = preferred_face_glyph(font, codepoint, scale);
    if (glyph == NULL) return psp_ui_chrome_glyph_advance(codepoint, scale, bold);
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
    int dots = 3 * psp_ui_ellipsis_advance(scale, bold, NULL);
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
        size_t used = psp_ui_text_next_glyph(name + at, extension - at,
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
    if (!psp_ui_chrome_glyph_load_allowed() || ui_page_text_budget == NULL)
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
bool psp_ui_media_chrome_ink_complete(void)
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
    return psp_ui_media_chrome_ink_complete() ? chrome_font_epoch : 0;
}

uint32_t psp_ui_chrome_font_epoch(void)
{
    return chrome_font_epoch;
}

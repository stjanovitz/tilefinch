static void glyph_cache_evict(TileCache *cache, size_t index)
{
    GlyphCacheEntry *entry = &cache->glyph_cache[index];
    if (!entry->valid) return;
    font_glyph_destroy(entry->face, &entry->glyph);
    cache->glyph_cache_bytes = cache->glyph_cache_bytes >= entry->bytes
                               ? cache->glyph_cache_bytes - entry->bytes : 0;
    cache->glyph_cache_count--;
    cache->glyph_cache_evictions++;
    memset(entry, 0, sizeof(*entry));
}

void render_glyph_cache_clear(TileCache *cache, bool count_evictions)
{
    size_t evictions = cache->glyph_cache_evictions;
    for (size_t i = 0; i < cache->glyph_cache_capacity; i++) {
        glyph_cache_evict(cache, i);
    }
    if (!count_evictions) cache->glyph_cache_evictions = evictions;
}

static size_t glyph_cache_set(const TileCache *cache,
                              unsigned codepoint, int pixel_height, bool bold)
{
    /*
     * Keep set placement independent of allocator addresses.  The full face
     * pointer remains part of the equality key, while address-independent set
     * selection makes collision behavior and PSP frame cost reproducible.
     */
    uint64_t hash = ((uint64_t) codepoint
                     * UINT64_C(0x9e3779b185ebca87))
                    ^ ((uint64_t) (unsigned) pixel_height
                       * UINT64_C(0xc2b2ae3d27d4eb4f))
                    ^ (bold ? UINT64_C(0x165667b19e3779f9) : 0);
    hash ^= hash >> 33;
    hash *= UINT64_C(0xff51afd7ed558ccd);
    hash ^= hash >> 33;
    size_t set_count = cache->glyph_cache_capacity
                       / TILEFINCH_GLYPH_CACHE_WAYS;
    return set_count == 0 ? 0 : (size_t) hash & (set_count - 1u);
}

static size_t glyph_cache_lru(const TileCache *cache, size_t begin,
                              size_t end)
{
    size_t victim = cache->glyph_cache_capacity;
    for (size_t i = begin; i < end; i++) {
        if (!cache->glyph_cache[i].valid) return i;
        if (victim == cache->glyph_cache_capacity
            || cache->glyph_cache[i].last_used
               < cache->glyph_cache[victim].last_used) victim = i;
    }
    return victim;
}

static size_t glyph_cache_oldest_valid(const TileCache *cache)
{
    size_t victim = cache->glyph_cache_capacity;
    for (size_t i = 0; i < cache->glyph_cache_capacity; i++) {
        if (!cache->glyph_cache[i].valid) continue;
        if (victim == cache->glyph_cache_capacity
            || cache->glyph_cache[i].last_used
               < cache->glyph_cache[victim].last_used) victim = i;
    }
    return victim;
}

static bool glyph_prefilter(TileCache *cache, const FontFace *face,
                            FontGlyph *glyph)
{
    if (glyph->colors != NULL) return true;
    if (glyph->pixels == NULL || glyph->width <= 0 || glyph->height <= 0) {
        return true;
    }
    /*
     * Preserve exact coverage for solid rectangular outline glyphs.  The
     * general-purpose filter below deliberately grows glyph coverage by one
     * pixel, which improves ordinary text but turns a fully covered bitmap
     * (including CSS test fonts and icon-font rectangles) into a translucent
     * skirt.  Returning true tells the rasterizer that this bitmap is already
     * in its final, directly consumable form.
     */
    size_t source_pixels = (size_t) glyph->width * (size_t) glyph->height;
    bool exact_coverage = true;
    for (size_t i = 0; i < source_pixels; i++) {
        if (glyph->pixels[i] != 255u) {
            exact_coverage = false;
            break;
        }
    }
    if (exact_coverage) return true;
    size_t width = (size_t) glyph->width + 2u;
    size_t height = (size_t) glyph->height + 2u;
    if (height > SIZE_MAX / width
        || width * height > TILEFINCH_GLYPH_CACHE_BYTES) return false;
    unsigned char *pixels = budget_alloc_array(cache->budget, width, height);
    if (pixels == NULL) return false;
    for (int row = -1; row <= glyph->height; row++) {
        for (int column = -1; column <= glyph->width; column++) {
            /* Measured against the Chrome oracle: this 8/12 kernel scores
               best on SSIM; raw coverage renders thinner than Chrome and
               a lighter 12/16 kernel was a wash (docs/FIDELITY.md). */
            unsigned center = row >= 0 && row < glyph->height
                              && column >= 0 && column < glyph->width
                ? glyph->pixels[row * glyph->width + column] : 0;
            unsigned north = row > 0 && row <= glyph->height
                             && column >= 0 && column < glyph->width
                ? glyph->pixels[(row - 1) * glyph->width + column] : 0;
            unsigned south = row >= -1 && row + 1 < glyph->height
                             && column >= 0 && column < glyph->width
                ? glyph->pixels[(row + 1) * glyph->width + column] : 0;
            unsigned west = column > 0 && column <= glyph->width
                            && row >= 0 && row < glyph->height
                ? glyph->pixels[row * glyph->width + column - 1] : 0;
            unsigned east = column >= -1 && column + 1 < glyph->width
                            && row >= 0 && row < glyph->height
                ? glyph->pixels[row * glyph->width + column + 1] : 0;
            pixels[(size_t) (row + 1) * width + (size_t) (column + 1)] =
                (unsigned char) ((center * 8u + north + south + west + east)
                                 / 12u);
        }
    }
    int old_width = glyph->width;
    int old_height = glyph->height;
    int old_x_offset = glyph->x_offset;
    int old_y_offset = glyph->y_offset;
    int old_advance = glyph->advance;
    int old_advance_fixed = glyph->advance_fixed;
    bool old_provider_pending = glyph->provider_pending;
    font_glyph_destroy(face, glyph);
    *glyph = (FontGlyph) {
        .pixels = pixels,
        .budget = cache->budget,
        .width = old_width + 2,
        .height = old_height + 2,
        .x_offset = old_x_offset - 1,
        .y_offset = old_y_offset - 1,
        .advance = old_advance,
        .advance_fixed = old_advance_fixed,
        .provider_pending = old_provider_pending
    };
    return true;
}

#include "humanist_ink_membership.inc"

/* Out of line: with the lab-only idle glyph prewarm compiled out,
   rasterize_truetype_text is its sole caller and GCC would otherwise fold
   this cache path into the text rasterizer. */
static __attribute__((noinline)) const FontGlyph *glyph_cache_acquire(
                                            TileCache *cache,
                                            const FontFace *face,
                                            unsigned codepoint,
                                            int pixel_height, bool bold,
                                            unsigned humanist_profile, unsigned x_phase,
                                            FontGlyph *temporary,
                                            bool *smoothed)
{
    *smoothed = false;
    humanist_profile = glyph_cache_ink_profile(humanist_profile, codepoint);
    /* The phase only affects coverage, not identity or advance. Give each
       phase its own hash input without changing existing phase-zero sets. */
    size_t set = glyph_cache_set(cache, codepoint | (x_phase << 21),
                                 pixel_height, bold);
    /* A translated line can collide with a neighboring control's glyphs
       despite an almost-empty cache. Four-way eviction then repeatedly
       reloads optional pack blocks and prevents publication from settling.
       Give non-ASCII glyphs an aligned pair of sets, without extra storage
       or changing the ASCII hot path. Lookup and replacement use the same
       bounded range, including entries belonging to ordinary ASCII sets. */
    size_t ways = TILEFINCH_GLYPH_CACHE_WAYS;
    if (codepoint >= 128u && cache->glyph_cache_capacity >= 2u * ways) {
        set &= ~(size_t) 1u;
        ways *= 2u;
    }
    size_t begin = set * TILEFINCH_GLYPH_CACHE_WAYS;
    size_t end = begin + ways;
    if (end > cache->glyph_cache_capacity) end = cache->glyph_cache_capacity;
    for (size_t i = begin; i < end; i++) {
        GlyphCacheEntry *entry = &cache->glyph_cache[i];
        if (entry->valid && entry->face == face
            && entry->face_serial == (face == NULL ? 0 : face->serial)
            && entry->codepoint == codepoint
            && entry->pixel_height == pixel_height && entry->bold == bold
            && entry->humanist_profile == humanist_profile && entry->x_phase == x_phase) {
            entry->last_used = ++cache->clock;
            cache->glyph_cache_hits++;
            *smoothed = entry->smoothed;
            return &entry->glyph;
        }
    }
    cache->glyph_cache_misses++;
    TILEFINCH_WORK_ADD(glyph_misses, 1);
    if (!font_glyph_load_at_size_phase(
            face, codepoint, pixel_height, bold, humanist_profile, x_phase, temporary)) {
        return NULL;
    }
    /* The expansion filter improves normal-sized text, but steals contrast
       from one-pixel strokes at tiny device sizes (including page zoom).
       Preserve the original antialiased coverage there, just as for a fast
       provisional paint. Neither path needs a second mask allocation. */
    *smoothed = cache->fast_text_raster || pixel_height <= 8 * 64
        || glyph_prefilter(cache, face, temporary);
    size_t bytes = budget_usable_size(temporary->pixels);
    size_t color_bytes = budget_usable_size(temporary->colors);
    if (bytes <= SIZE_MAX - color_bytes) bytes += color_bytes;
    else bytes = SIZE_MAX;
    if (temporary->provider_pending) return temporary;
    if (bytes > TILEFINCH_GLYPH_CACHE_BYTES
        || cache->glyph_cache_capacity < TILEFINCH_GLYPH_CACHE_WAYS) {
        return temporary;
    }
    while ((cache->glyph_cache_bytes > TILEFINCH_GLYPH_CACHE_BYTES
            || bytes > TILEFINCH_GLYPH_CACHE_BYTES
                       - cache->glyph_cache_bytes)
           && cache->glyph_cache_count != 0) {
        size_t victim = glyph_cache_oldest_valid(cache);
        if (victim == cache->glyph_cache_capacity) break;
        glyph_cache_evict(cache, victim);
    }
    if (cache->glyph_cache_bytes > TILEFINCH_GLYPH_CACHE_BYTES
        || bytes > TILEFINCH_GLYPH_CACHE_BYTES - cache->glyph_cache_bytes) {
        return temporary;
    }
    size_t slot = glyph_cache_lru(cache, begin, end);
    if (slot == cache->glyph_cache_capacity) return temporary;
    if (cache->glyph_cache[slot].valid) glyph_cache_evict(cache, slot);
    GlyphCacheEntry *entry = &cache->glyph_cache[slot];
    entry->face = face;
    entry->face_serial = face == NULL ? 0 : face->serial;
    entry->codepoint = codepoint;
    entry->pixel_height = pixel_height;
    entry->bold = bold;
    entry->humanist_profile = (uint8_t) humanist_profile;
    entry->x_phase = (uint8_t) x_phase;
    entry->valid = true;
    entry->smoothed = *smoothed;
    entry->last_used = ++cache->clock;
    entry->bytes = bytes;
    entry->glyph = *temporary;
    memset(temporary, 0, sizeof(*temporary));
    cache->glyph_cache_count++;
    cache->glyph_cache_bytes += bytes;
    return &entry->glyph;
}

static uint32_t authored_glyph_color(const FontGlyph *glyph, size_t at)
{
    uint16_t packed = glyph->colors[at];
    return (tilefinch_rgb5_to_u8(
                tilefinch_rgb565_red_code(packed)) << 16)
        | (tilefinch_rgb6_to_u8(
               tilefinch_rgb565_green_code(packed)) << 8)
        | tilefinch_rgb5_to_u8(tilefinch_rgb565_blue_code(packed));
}

/* Color emoji are image-like authored pixels. CSS filters still apply, but
   forced-dark page remapping must not invert or recolor them. */
static void blend_authored_glyph_at_index(
    RasterTarget *target, size_t index, uint32_t color, unsigned alpha)
{
    bool forced_dark = target->forced_dark;
    bool resolved = target->resolved_color_valid;
    target->forced_dark = false;
    target->resolved_color_valid = false;
    blend_at_index(target, index, color, alpha);
    target->resolved_color_valid = resolved;
    target->forced_dark = forced_dark;
}

static void blend_authored_glyph_pixel(
    RasterTarget *target, int x, int y, uint32_t color, unsigned alpha)
{
    size_t index = 0;
    if (!raster_target_index(target, x, y, &index)) return;
    blend_authored_glyph_at_index(target, index, color, alpha);
}

/* Glyph coverage into a target with plain source-over. One command's ink
   resolves to the same colour at every pixel (raster_target_color and the
   normal blend mode depend only on the command and the target), so it is
   resolved once and its channels extracted once; each pixel then takes
   blend_at_index's arithmetic in the same order. Exact by construction. */
typedef struct {
    uint16_t packed;
    unsigned red;
    unsigned green;
    unsigned blue;
} GlyphInk;

static void glyph_ink_init(GlyphInk *ink, uint32_t color)
{
    ink->red = (color >> 16) & 0xffu;
    ink->green = (color >> 8) & 0xffu;
    ink->blue = color & 0xffu;
    ink->packed = tilefinch_rgb565_round_u8(ink->red, ink->green, ink->blue);
}

/* blend_rgb565 with the source channels already extracted. */
static inline __attribute__((always_inline))
uint16_t glyph_ink_blend(const GlyphInk *ink, uint16_t destination,
                         unsigned alpha)
{
    unsigned inverse = 255u - alpha;
    unsigned red = tilefinch_div255_u16(
        ink->red * alpha + tilefinch_rgb5_to_u8(
            tilefinch_rgb565_red_code(destination)) * inverse + 127u);
    unsigned green = tilefinch_div255_u16(
        ink->green * alpha + tilefinch_rgb6_to_u8(
            tilefinch_rgb565_green_code(destination)) * inverse + 127u);
    unsigned blue = tilefinch_div255_u16(
        ink->blue * alpha + tilefinch_rgb5_to_u8(
            tilefinch_rgb565_blue_code(destination)) * inverse + 127u);
    return tilefinch_rgb565_round_u8(red, green, blue);
}

/* blend_at_index for a normal-mode ink. */
static inline __attribute__((always_inline))
void glyph_ink_at(const GlyphInk *ink, uint16_t *pixels, uint8_t *coverage,
                  size_t index, unsigned alpha)
{
    if (coverage != NULL) {
        unsigned destination_alpha = coverage[index];
        if (alpha == 255u || destination_alpha == 0u) {
            pixels[index] = ink->packed;
            coverage[index] = (uint8_t) alpha;
            return;
        }
        if (destination_alpha == 255u) {
            pixels[index] = glyph_ink_blend(ink, pixels[index], alpha);
            return;
        }
        unsigned output_alpha = alpha + tilefinch_div255_u16(
            destination_alpha * (255u - alpha) + 127u);
        unsigned effective = (unsigned) (((uint64_t) (alpha * 255u)
            * blend_reciprocals[output_alpha]) >> 32);
        pixels[index] = glyph_ink_blend(ink, pixels[index], effective);
        coverage[index] = (uint8_t) output_alpha;
        return;
    }
    pixels[index] = alpha == 255u
        ? ink->packed : glyph_ink_blend(ink, pixels[index], alpha);
}

/* One row of an upright, plain-coverage glyph whose clipped span on this
   row is [span_x0, span_x1) starting at row_index: the per-pixel loop of
   rasterize_truetype_text, including its synthetic-bold second sample. */
__attribute__((noinline))
static void glyph_ink_row(const GlyphInk *ink, RasterTarget *target,
                          size_t row_index, int span_x0, int span_x1,
                          int x0, const unsigned char *row, int width,
                          unsigned opacity_scale, bool bold)
{
    uint16_t *pixels = target->pixels;
    uint8_t *coverage = target->alpha;
    for (int column = 0; column < width; column++) {
        unsigned alpha = row[column] * opacity_scale / 256u;
        if (alpha == 0) continue;
        int x = x0 + column;
        if (x >= span_x0 && x < span_x1)
            glyph_ink_at(ink, pixels, coverage,
                         row_index + (size_t) (x - span_x0), alpha);
        if (bold) {
            unsigned bold_alpha = alpha / 2u;
            int bold_x = x + 1;
            if (bold_alpha != 0 && bold_x >= span_x0 && bold_x < span_x1)
                glyph_ink_at(ink, pixels, coverage,
                             row_index + (size_t) (bold_x - span_x0),
                             bold_alpha);
        }
    }
}

/* Only real regular/bold/italic fallback faces have qualified ink profiles.
   Synthetic styles and authored faces preserve their existing raster path. */
static unsigned glyph_humanist_profile(const FontSet *fonts,
                                       const FontFace *face,
                                       FontFamily metric_family,
                                       bool metric_bold, bool italic,
                                       bool synthetic_bold,
                                       bool synthetic_italic)
{
    if (fonts != NULL && metric_family != FONT_HUMANIST_SANS)
        return font_family_fit(metric_family, metric_bold);
    if (metric_family != FONT_HUMANIST_SANS
        || fonts == NULL || synthetic_bold || synthetic_italic) return 0;
    const FontFace *qualified_face = metric_bold ? &fonts->sans_bold
        : (italic ? &fonts->sans_italic : &fonts->sans);
    if (face != qualified_face) return 0;
    return metric_bold ? 2u : (italic ? 3u : 1u);
}

/* The face state one text command rasterizes with. The rasterizer and the
   idle glyph prewarm both resolve it here, so prewarmed glyphs are the ones
   paint looks up. An italic command whose resolved face is also the upright
   face has no italic face and is slanted synthetically. */
typedef struct {
    DrawTextFace text;
    bool synthetic_italic;
    unsigned humanist_profile;
} GlyphTextFace;

static bool glyph_text_face(const LayoutDocument *layout,
                            const DrawCommand *command, GlyphTextFace *out)
{
    out->text = draw_command_text_face(layout, command);
    if (out->text.face == NULL) return false;
    out->synthetic_italic = draw_command_font_italic(command)
        && out->text.face == font_context_face_at_weight(
            layout->fonts, layout->web_fonts,
            draw_command_font_family(command), false, out->text.bold_face,
            out->text.weight);
    out->humanist_profile = glyph_humanist_profile(
        layout->fonts, out->text.face, out->text.metric_family & ~FONT_METRIC_TABULAR,
        out->text.bold_face, draw_command_font_italic(command),
        out->text.synthetic_bold, out->synthetic_italic);
    return true;
}

/* The display-list index of `command`, or SIZE_MAX for a copy. */
static size_t layout_command_slot(const LayoutDocument *layout,
                                  const DrawCommand *command)
{
    uintptr_t command_address = (uintptr_t) command;
    uintptr_t commands_address = (uintptr_t) layout->commands;
    size_t commands_bytes = layout->count * sizeof(DrawCommand);
    if (commands_address <= UINTPTR_MAX - commands_bytes
        && command_address >= commands_address
        && command_address < commands_address + commands_bytes
        && (command_address - commands_address) % sizeof(DrawCommand) == 0)
        return (command_address - commands_address) / sizeof(DrawCommand);
    return SIZE_MAX;
}

/* A fixed, sticky or shadow pass paints a moved copy of a command, which only
   its text pointer ties back to the layout's visual-order glyphs. Those carry
   layout positions, so the copy also reports how far it moved. */
static __attribute__((noinline)) const LayoutBidiCommand *bidi_command_for_copy(
    TileCache *cache, const DrawCommand *command, int *x_delta_fixed)
{
    const LayoutDocument *layout = cache->layout;
    /* The pass that made the copy names its source: one binary search. */
    if (cache->raster_copy_source != 0
        && cache->raster_copy_source <= layout->count) {
        size_t source_index = cache->raster_copy_source - 1u;
        const DrawCommand *source = &layout->commands[source_index];
        const LayoutBidiCommand *bidi = source->text == command->text
                && source->text_length == command->text_length
            ? layout_bidi_command_for_index(layout, source_index) : NULL;
        if (bidi != NULL) {
            *x_delta_fixed = draw_command_text_x_fixed(command)
                             - draw_command_text_x_fixed(source);
            return bidi;
        }
    }
    for (size_t at = 0; at < layout->bidi_command_count; at++) {
        cache->bidi_copy_scans++;
        const LayoutBidiCommand *bidi = &layout->bidi_commands[at];
        const DrawCommand *source = &layout->commands[bidi->command_index];
        if (source->text != command->text
            || source->text_length != command->text_length) continue;
        *x_delta_fixed = draw_command_text_x_fixed(command)
                         - draw_command_text_x_fixed(source);
        return bidi;
    }
    return NULL;
}

static void rasterize_truetype_text(TileCache *cache, RasterTarget *target,
                                    const DrawCommand *command)
{
    GlyphTextFace state;
    if (!glyph_text_face(cache->layout, command, &state)) return;
    const FontFace *face = state.text.face;
    bool synthetic_italic = state.synthetic_italic;
    bool synthetic_bold = state.text.synthetic_bold;
    bool metric_bold = state.text.bold_face;
    FontFamily metric_family = state.text.metric_family;
    int digit_cell = -1;
    unsigned humanist_profile = state.humanist_profile;
    int pixel_height_fixed = draw_command_text_font_size_fixed(command);
    if (pixel_height_fixed > TILEFINCH_FONT_RASTER_PIXEL_LIMIT * 64) {
        pixel_height_fixed = TILEFINCH_FONT_RASTER_PIXEL_LIMIT * 64;
    }
    if (pixel_height_fixed <= 0) return;
    unsigned rotation = draw_command_rotation_quadrants(command);
    int source_width = (rotation & 1u) != 0
        ? command->height : command->width;
    int source_height = (rotation & 1u) != 0
        ? command->width : command->height;
    int pen_x_fixed = draw_command_text_x_fixed(command);
    int64_t baseline_wide = (int64_t) command->y
        + font_line_baseline_at_size(
            face, pixel_height_fixed, source_height);
    int baseline = baseline_wide > INT_MAX ? INT_MAX
                   : (baseline_wide < INT_MIN ? INT_MIN
                                               : (int) baseline_wide);
    unsigned previous = 0;
    bool word_start = true;
    const LayoutBidiCommand *bidi_command = NULL;
    int bidi_x_delta_fixed = 0;
    size_t command_index = layout_command_slot(cache->layout, command);
    if (command_index != SIZE_MAX) {
        bidi_command = layout_bidi_command_for_index(
            cache->layout, command_index);
    } else if (cache->layout->bidi_command_count != 0) {
        bidi_command = bidi_command_for_copy(
            cache, command, &bidi_x_delta_fixed);
    }
    size_t bidi_at = 0;
    bool rtl = bidi_command == NULL && draw_command_text_rtl(command);
    bool phase_ascii = pixel_height_fixed <= 8 * 64 && rotation == 0
        && face != NULL && face->backend == FONT_FACE_BACKEND_FREETYPE_WEB
        && !synthetic_italic && bidi_command == NULL && !rtl;
    /* Left to right, unrotated, with no negative letter spacing, the pen
       only moves right but for kerning and a mark's offset, each well under
       an em: once it is two ems (plus bold) past the target, nothing later
       in the run reaches it. A long unbroken line then costs the target's
       width, not the run's length. */
    int pixel_height = (pixel_height_fixed + 63) / 64;
    bool cull_right = bidi_command == NULL && !rtl && rotation == 0
        && draw_command_text_letter_spacing_fixed(command) >= 0;
    int64_t cull_right_x = (int64_t) target->right + 2 * pixel_height + 4;
    bool ink_rows = rotation == 0 && !synthetic_italic
        && target->blend_mode == LAYOUT_MIX_BLEND_NORMAL;
#ifdef TILEFINCH_TEST_FAULTS
    ink_rows = ink_rows && !tilefinch_test_faults()->raster_span_reference;
#endif
    GlyphInk ink;
    if (ink_rows) glyph_ink_init(&ink, raster_target_color(target,
                                                           command->color));
    size_t rtl_number_at = 0, rtl_number_end = 0;
    /* A pre-base vowel drawn ahead of its cluster: the bytes to skip when the
       cluster's end reaches it, and where the cluster itself starts. */
    size_t prebase_skip = SIZE_MAX, prebase_return = SIZE_MAX;
    for (size_t at = rtl ? command->text_length : 0;
         bidi_command != NULL ? bidi_at < bidi_command->glyph_count
         : (rtl ? (at > 0 || rtl_number_at < rtl_number_end)
                : at < command->text_length);) {
        size_t character_at = at;
        if (bidi_command != NULL) {
            character_at = 0;
        } else if (rtl && rtl_number_at < rtl_number_end) {
            character_at = rtl_number_at;
        } else if (rtl) {
            character_at--;
            while (character_at > 0
                   && (((unsigned char) command->text[character_at]
                        & 0xc0u) == 0x80u)) {
                character_at--;
            }
            if ((unsigned char) command->text[character_at] >= '0'
                && (unsigned char) command->text[character_at] <= '9') {
                size_t start = character_at;
                while (start > 0
                       && (unsigned char) command->text[start - 1] >= '0'
                       && (unsigned char) command->text[start - 1] <= '9') {
                    start--;
                }
                rtl_number_at = start;
                rtl_number_end = at;
                at = start;
                continue;
            }
        }
        unsigned codepoint = 0;
        size_t used = 0;
        bool provider_sequence = false;
        if (bidi_command != NULL) {
            const LayoutBidiGlyph *glyph = &cache->layout->bidi_glyphs[
                bidi_command->glyph_start + bidi_at];
            codepoint = glyph->codepoint;
            pen_x_fixed = glyph->x_fixed + bidi_x_delta_fixed;
            used = 1;
        } else if (!rtl) {
            if (at == prebase_skip) {
                prebase_skip = SIZE_MAX;
                at += 3u;
                continue;
            }
            if ((unsigned char) command->text[at] == 0xe0u
                && prebase_skip == SIZE_MAX) {
                size_t vowel = font_indic_prebase_vowel(
                    command->text + at, command->text_length - at);
                if (vowel != 0) {
                    prebase_return = at;
                    prebase_skip = at + vowel;
                    character_at = prebase_skip;
                }
            }
            if (character_at == at)
                provider_sequence = font_optional_glyph_match_sequence(
                    command->text + character_at,
                    command->text_length - character_at, &used, &codepoint);
        } else if (!(rtl_number_at < rtl_number_end)) {
            size_t sequence_start = 0;
            provider_sequence = font_optional_glyph_match_sequence_ending_at(
                command->text, at, &sequence_start, &codepoint);
            if (provider_sequence) {
                character_at = sequence_start;
                used = at - sequence_start;
            }
        }
        if (bidi_command == NULL && !provider_sequence)
            used = font_utf8_next(command->text + character_at,
                                  command->text_length - character_at,
                                  &codepoint);
        if (used == 0) break;
        if (bidi_command == NULL && !provider_sequence
            && font_codepoint_default_ignorable(codepoint)) {
            if (rtl_number_at < rtl_number_end) {
                rtl_number_at = character_at + used;
                if (rtl_number_at >= rtl_number_end) {
                    rtl_number_at = rtl_number_end = 0;
                }
            } else {
                at = rtl ? character_at : character_at + used;
            }
            continue;
        }
        if (bidi_command == NULL && !provider_sequence)
            codepoint = draw_command_transform_codepoint(
                command, codepoint, word_start);
        word_start = false;
        if (bidi_command == NULL && previous != 0) {
            pen_x_fixed += draw_command_text_letter_spacing_fixed(command);
        }
        if (bidi_command == NULL && !provider_sequence
            && !draw_command_text_kerning_none(command))
            pen_x_fixed += font_kerning_for_family_at_size_fixed(
                face, metric_family, previous, codepoint, pixel_height_fixed,
                metric_bold);
        if (cull_right && ((int64_t) pen_x_fixed + 32) / 64 > cull_right_x)
            break;
        cache->text_glyph_steps++;
        FontGlyph temporary;
        memset(&temporary, 0, sizeof(temporary));
        bool smoothed = false;
        bool tabular = (metric_family & FONT_METRIC_TABULAR) && codepoint - '0' < 10u;
        if (tabular && digit_cell < 0)
            digit_cell = font_text_width_for_family_at_size_fixed(face,
                metric_family & ~FONT_METRIC_TABULAR, "0", 1, pixel_height_fixed,
                synthetic_bold, metric_bold);
        int pen_x;
        unsigned x_phase = 0;
        /* At very small sizes, rounding each glyph to a whole pixel distorts
           letter spacing by a substantial part of a stem. Use four mask
           origins for these web fonts; keep built-in fonts on their existing
           cache path to avoid increasing cold work on ordinary pages. */
        if (phase_ascii && codepoint > 32u && codepoint <= 126u) {
            unsigned fraction = (unsigned) pen_x_fixed & 63u;
            unsigned quarter = (fraction + 8u) / 16u;
            pen_x = (pen_x_fixed - (int)fraction) / 64 + (int)(quarter >> 2);
            x_phase = quarter & 3u;
        } else pen_x = (int)(((int64_t)pen_x_fixed + 32) / 64);
        const FontGlyph *glyph = glyph_cache_acquire(
            cache, face, codepoint, pixel_height_fixed, synthetic_bold,
            humanist_profile, x_phase,
            &temporary, &smoothed);
        if (glyph == NULL) break;
        int advance = font_glyph_advance_for_family_at_size_fixed(
            metric_family & ~FONT_METRIC_TABULAR, codepoint, pixel_height_fixed,
            synthetic_bold, metric_bold, glyph->advance_fixed);
        if (tabular && digit_cell >= 0) {
            pen_x += (digit_cell - advance) / 128;
            advance = digit_cell;
        }
        int first_row = smoothed ? 0 : -1;
        int last_row = smoothed ? glyph->height - 1 : glyph->height;
        int first_column = smoothed ? 0 : -1;
        int last_column = smoothed ? glyph->width - 1 : glyph->width;
        for (int row = first_row; row <= last_row; row++) {
            int64_t glyph_y = (int64_t) baseline + glyph->y_offset + row;
            if (rotation == 0
                && (glyph_y < target->top || glyph_y >= target->bottom)) {
                continue;
            }
            int y = (int) glyph_y;
            int italic_distance = smoothed
                ? glyph->height - row - 1 : glyph->height - row;
            /* CSS oblique leans the glyph forward: upper rows move toward
               the positive inline direction. */
            int italic_shift = synthetic_italic ? italic_distance / 7 : 0;
            unsigned italic_fraction = synthetic_italic
                ? (unsigned) italic_distance % 7u : 0u;
            int row_base = pen_x + glyph->x_offset + italic_shift;
            int span_x0 = 0, span_x1 = 0;
            size_t row_index = 0;
            bool rounded = false;
            if (rotation == 0
                && !render_raster_target_span(
                    target, y,
                    row_base + first_column,
                    row_base + last_column + (synthetic_bold ? 2 : 1)
                        + (italic_fraction != 0u ? 1 : 0),
                    &span_x0, &span_x1, &row_index, &rounded)) continue;
            if (ink_rows && smoothed && !rounded && glyph->colors == NULL) {
                glyph_ink_row(&ink, target, row_index, span_x0, span_x1,
                              row_base, glyph->pixels
                                  + (size_t) row * (size_t) glyph->width,
                              glyph->width, command->opacity_scale,
                              synthetic_bold);
                continue;
            }
            for (int column = first_column; column <= last_column; column++) {
                unsigned alpha = 0;
                size_t glyph_at = 0;
                bool authored_color = glyph->colors != NULL
                    && row >= 0 && row < glyph->height
                    && column >= 0 && column < glyph->width;
                if (authored_color)
                    glyph_at = (size_t) row * (size_t) glyph->width
                        + (size_t) column;
                if (smoothed) {
                    alpha = glyph->pixels[row * glyph->width + column];
                } else {
                    unsigned center = row >= 0 && row < glyph->height
                                      && column >= 0
                                      && column < glyph->width
                        ? glyph->pixels[row * glyph->width + column] : 0;
                    unsigned north = row > 0 && row <= glyph->height
                                     && column >= 0
                                     && column < glyph->width
                        ? glyph->pixels[(row - 1) * glyph->width + column] : 0;
                    unsigned south = row >= -1 && row + 1 < glyph->height
                                     && column >= 0
                                     && column < glyph->width
                        ? glyph->pixels[(row + 1) * glyph->width + column] : 0;
                    unsigned west = column > 0 && column <= glyph->width
                                    && row >= 0 && row < glyph->height
                        ? glyph->pixels[row * glyph->width + column - 1] : 0;
                    unsigned east = column >= -1
                                    && column + 1 < glyph->width
                                    && row >= 0 && row < glyph->height
                        ? glyph->pixels[row * glyph->width + column + 1] : 0;
                    alpha = (center * 8u + north + south + west + east) / 12u;
                }
                alpha = alpha * command->opacity_scale / 256u;
                if (alpha == 0) continue;
                unsigned secondary_alpha = italic_fraction == 0u ? 0u
                    : (alpha * italic_fraction + 3u) / 7u;
                unsigned primary_alpha = alpha - secondary_alpha;
                for (unsigned sample = 0;
                     sample < (secondary_alpha != 0u ? 2u : 1u); sample++) {
                    unsigned sample_alpha = sample == 0u
                        ? primary_alpha : secondary_alpha;
                    if (sample_alpha == 0u) continue;
                    int x = row_base + column + (sample == 0u ? 0 : 1);
                    if (rotation != 0) {
                        int local_x = x - command->x;
                        int local_y = y - command->y;
                        int draw_x = local_x, draw_y = local_y;
                        if (rotation == 1u) {
                            draw_x = source_height - 1 - local_y;
                            draw_y = local_x;
                        } else if (rotation == 2u) {
                            draw_x = source_width - 1 - local_x;
                            draw_y = source_height - 1 - local_y;
                        } else {
                            draw_x = local_y;
                            draw_y = source_width - 1 - local_x;
                        }
                        uint32_t glyph_color = authored_color
                            ? authored_glyph_color(glyph, glyph_at)
                            : command->color;
                        if (authored_color)
                            blend_authored_glyph_pixel(
                                target, command->x + draw_x,
                                command->y + draw_y,
                                glyph_color, sample_alpha);
                        else
                            blend_pixel(target, command->x + draw_x,
                                        command->y + draw_y,
                                        glyph_color, sample_alpha);
                        if (synthetic_bold && !authored_color
                            && sample_alpha >= 2u) {
                            /* Synthetic bold advances in the source inline
                               direction, then the quarter-turn maps that
                               offset with the glyph. */
                            local_x++;
                            if (rotation == 1u) {
                                draw_x = source_height - 1 - local_y;
                                draw_y = local_x;
                            } else if (rotation == 2u) {
                                draw_x = source_width - 1 - local_x;
                                draw_y = source_height - 1 - local_y;
                            } else {
                                draw_x = local_y;
                                draw_y = source_width - 1 - local_x;
                            }
                            blend_pixel(target, command->x + draw_x,
                                        command->y + draw_y,
                                        glyph_color, sample_alpha / 2u);
                        }
                    } else if (x >= span_x0 && x < span_x1
                        && (!rounded
                            || point_in_rounded_clips(target, x, y))) {
                        uint32_t glyph_color = command->color;
                        if (authored_color) {
                            glyph_color = authored_glyph_color(
                                glyph, glyph_at);
                            blend_authored_glyph_at_index(
                                target, row_index + (size_t) (x - span_x0),
                                glyph_color, sample_alpha);
                        } else {
                            blend_at_index(
                                target, row_index + (size_t) (x - span_x0),
                                glyph_color, sample_alpha);
                        }
                    }
                    if (rotation == 0 && synthetic_bold && !authored_color) {
                        int bold_x = x + 1;
                        unsigned bold_alpha = sample_alpha / 2u;
                        if (bold_alpha != 0 && bold_x >= span_x0
                            && bold_x < span_x1
                            && (!rounded
                                || point_in_rounded_clips(target, bold_x, y))) {
                            blend_at_index(
                                target,
                                row_index + (size_t) (bold_x - span_x0),
                                command->color, bold_alpha);
                        }
                    }
                }
            }
        }
        if (bidi_command == NULL) {
            pen_x_fixed += advance;
        }
        previous = provider_sequence ? 0 : codepoint;
        font_glyph_destroy(face, &temporary);
        if (bidi_command != NULL) {
            bidi_at++;
            previous = 0;
        } else if (rtl_number_at < rtl_number_end) {
            rtl_number_at = character_at + used;
            if (rtl_number_at >= rtl_number_end) {
                rtl_number_at = rtl_number_end = 0;
            }
        } else if (prebase_return != SIZE_MAX) {
            at = prebase_return;
            prebase_return = SIZE_MAX;
        } else {
            at = rtl ? character_at : character_at + used;
        }
    }
}

static void rasterize_text_line(TileCache *cache, RasterTarget *target,
                                const DrawCommand *command, bool struck,
                                const LayoutTextLine *look)
{
    if (command->width <= 0 || command->height <= 0) return;
    const FontFace *face = draw_command_face(cache->layout, command);
    int pixel_height_fixed = draw_command_text_font_size_fixed(command);
    if (pixel_height_fixed > TILEFINCH_FONT_RASTER_PIXEL_LIMIT * 64) {
        pixel_height_fixed = TILEFINCH_FONT_RASTER_PIXEL_LIMIT * 64;
    }
    if (pixel_height_fixed <= 0) return;
    unsigned rotation = draw_command_rotation_quadrants(command);
    int source_width = (rotation & 1u) != 0
        ? command->height : command->width;
    int source_height = (rotation & 1u) != 0
        ? command->width : command->height;
    int baseline = font_line_baseline_at_size(
        face, pixel_height_fixed, source_height);
    int thickness = pixel_height_fixed >= 32 * 64 ? 2 : 1;
    if (look != NULL && look->width != 0) thickness = look->width;
    /* Pixels of ink and of the gap after it, in a broken line. */
    int dash = look == NULL ? 0
        : look->style == STYLE_TEXT_LINE_DOTTED ? thickness
        : look->style == STYLE_TEXT_LINE_DASHED ? thickness * 3 : 0;
    int period = dash == 0 ? 1 : dash + thickness * (dash > thickness ? 2 : 1);
    int explicit_offset = 0;
    bool has_explicit_offset = draw_command_text_underline_offset(
        command, &explicit_offset);
    int64_t offset_wide;
    if (struck) {
        /* Halfway up the lower-case letters. */
        offset_wide = (baseline > 0 ? (int64_t) baseline
                                    : (int64_t) source_height * 4 / 5)
                      - (pixel_height_fixed * 9 / 32 + 32) / 64;
    } else if (has_explicit_offset) {
        /* CSS lengths are measured from the underline zero position (the
           alphabetic baseline for the supported horizontal auto position),
           not from the UA-chosen automatic underline location. */
        offset_wide = (baseline > 0
                       ? (int64_t) baseline
                       : (int64_t) source_height - thickness)
                      + explicit_offset;
    } else {
        offset_wide = baseline > 0
            ? (int64_t) baseline + (pixel_height_fixed >= 24 * 64 ? 2 : 1)
            : (int64_t) source_height - thickness;
    }
    int offset = offset_wide > INT_MAX ? INT_MAX
                 : (offset_wide < INT_MIN ? INT_MIN : (int) offset_wide);
    if (!has_explicit_offset) {
        if ((int64_t) offset + thickness > source_height) {
            offset = source_height - thickness;
        }
        if (offset < 0) offset = 0;
    }
    int64_t y0_wide = (int64_t) command->y + offset;
    int64_t y1_wide = y0_wide + thickness;
    int64_t x0_wide = command->x;
    int64_t command_right = (int64_t) command->x + source_width;
    if (rotation != 0) {
        unsigned alpha = 255u * command->opacity_scale / 256u;
        if (alpha == 0 || thickness <= 0 || source_width <= 0) return;
        /* Clip source_x to the target viewport along the rotated axis so
           wide rotated runs never spin over offscreen pixels. */
        int sx_begin = 0, sx_end = source_width;
        if (rotation == 1u) {
            int64_t lo = (int64_t) target->top - command->y;
            int64_t hi = (int64_t) target->bottom - command->y;
            if (lo > sx_begin) sx_begin = lo > INT_MAX ? INT_MAX : (int) lo;
            if (hi < sx_end) sx_end = hi < INT_MIN ? INT_MIN : (int) hi;
        } else if (rotation == 2u) {
            int64_t lo = (int64_t) command->x + source_width - target->right;
            int64_t hi = (int64_t) command->x + source_width - target->left;
            if (lo > sx_begin) sx_begin = lo > INT_MAX ? INT_MAX : (int) lo;
            if (hi < sx_end) sx_end = hi < INT_MIN ? INT_MIN : (int) hi;
        } else {
            int64_t lo = (int64_t) command->y + source_width - target->bottom;
            int64_t hi = (int64_t) command->y + source_width - target->top;
            if (lo > sx_begin) sx_begin = lo > INT_MAX ? INT_MAX : (int) lo;
            if (hi < sx_end) sx_end = hi < INT_MIN ? INT_MIN : (int) hi;
        }
        if (sx_begin >= sx_end) return;
        for (int step = 0; step < thickness; step++) {
            int64_t sy = (int64_t) offset + step;
            for (int source_x = sx_begin; source_x < sx_end; source_x++) {
                int64_t draw_x = source_x, draw_y = sy;
                if (rotation == 1u) {
                    draw_x = (int64_t) source_height - 1 - sy;
                    draw_y = source_x;
                } else if (rotation == 2u) {
                    draw_x = (int64_t) source_width - 1 - source_x;
                    draw_y = (int64_t) source_height - 1 - sy;
                } else {
                    draw_x = sy;
                    draw_y = (int64_t) source_width - 1 - source_x;
                }
                int64_t wx = (int64_t) command->x + draw_x;
                int64_t wy = (int64_t) command->y + draw_y;
                if (wx >= target->left && wx < target->right
                    && wy >= target->top && wy < target->bottom) {
                    blend_pixel(target, (int) wx, (int) wy,
                                command->color, alpha);
                }
            }
        }
        return;
    }
    if (y1_wide <= target->top || y0_wide >= target->bottom
        || command_right <= target->left || x0_wide >= target->right) {
        return;
    }
    int y0 = y0_wide > target->top ? (int) y0_wide : target->top;
    int y1 = y1_wide < target->bottom ? (int) y1_wide : target->bottom;
    int x0 = x0_wide > target->left ? (int) x0_wide : target->left;
    int x1 = command_right < target->right
             ? (int) command_right : target->right;
    unsigned alpha = 255u * command->opacity_scale / 256u;
    if (alpha == 0) return;
    for (int y = y0; y < y1; y++) {
        int span_x0 = 0, span_x1 = 0;
        size_t index = 0;
        bool rounded = false;
        if (!render_raster_target_span(target, y, x0, x1, &span_x0, &span_x1,
                                &index, &rounded)) continue;
        for (int x = span_x0; x < span_x1; x++, index++) {
            if (rounded
                && !point_in_rounded_clips(target, x, y)) continue;
            if (dash != 0 && ((int64_t) x - command->x) % period >= dash)
                continue;
            blend_at_index(target, index, command->color, alpha);
        }
    }
}

static void rasterize_text_underline(TileCache *cache, RasterTarget *target,
                                     const DrawCommand *command)
{
    if (draw_command_text_has_underline(command))
        rasterize_text_line(cache, target, command, false, NULL);
    if (draw_command_text_is_struck(command))
        rasterize_text_line(cache, target, command, true, NULL);
}

static void rasterize_blurred_text_shadow(
    TileCache *cache, RasterTarget *target, const DrawCommand *command)
{
    int blur = draw_command_text_shadow_blur(command);
    if (blur <= 0) {
        rasterize_truetype_text(cache, target, command);
        rasterize_text_underline(cache, target, command);
        return;
    }
    /* A bounded five-tap approximation avoids a glyph-sized scratch bitmap
       and separable blur allocation on the PSP. The center carries half the
       energy; four cardinal samples retain the soft extent. Glyph cache hits
       make the uncommon shadow path deterministic and allocation-free. */
    int distance = (blur + 1) / 2;
    /* Each sample is a copy; name the display-list command it came from. */
    size_t saved_source = cache->raster_copy_source;
    if (saved_source == 0) {
        size_t slot = layout_command_slot(cache->layout, command);
        if (slot != SIZE_MAX) cache->raster_copy_source = slot + 1u;
    }
    static const int8_t dx[5] = {0, -1, 1, 0, 0};
    static const int8_t dy[5] = {0, 0, 0, -1, 1};
    static const uint8_t weight[5] = {4, 1, 1, 1, 1};
    for (size_t i = 0; i < 5; i++) {
        DrawCommand sample = *command;
        sample.radius &= ~(LAYOUT_TEXT_SHADOW
                           | LAYOUT_TEXT_SHADOW_BLUR_MASK);
        int64_t shifted_x = (int64_t) draw_command_text_x_fixed(command)
                            + (int64_t) dx[i] * distance * 64;
        if (shifted_x > INT_MAX) shifted_x = INT_MAX;
        if (shifted_x < INT_MIN) shifted_x = INT_MIN;
        draw_command_set_text_x_fixed(
            &sample, (int) shifted_x);
        int64_t shifted_y = (int64_t) command->y + dy[i] * distance;
        sample.y = shifted_y > INT_MAX ? INT_MAX
                   : (shifted_y < INT_MIN ? INT_MIN : (int) shifted_y);
        sample.opacity_scale = (uint16_t) (
            (unsigned) command->opacity_scale * weight[i] / 8u);
        if (sample.opacity_scale == 0) continue;
        rasterize_truetype_text(cache, target, &sample);
        rasterize_text_underline(cache, target, &sample);
    }
    cache->raster_copy_source = saved_source;
}

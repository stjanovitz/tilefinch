/* Bounded horizontal kern-feature positioning, not a general OpenType shaper.
   PairPos formats 1/2 and their extension wrappers are read from the immutable
   sfnt stream already owned by FreeType (including reconstructed WOFF/WOFF2).
   No table copy, pair expansion, or page-controlled allocation is necessary.
   A variable font's advances carry deltas in the GDEF variation store, read
   at the coordinates of the weight in use. Placement and contextual
   positioning need a richer shaping API; unsupported plans retain the legacy
   kern-table fallback.
   FreeType's optional basic GPOS mode merges scripts and stops at the first
   matching pair across lookups; keep script selection, additive lookup order
   and first-applicable-subtable semantics here instead. */
#define FONT_GPOS_LOOKUPS 8u
#define FONT_GPOS_SUBTABLES 32u
#define FONT_GPOS_CACHE 32u
#define FONT_GPOS_AXES 4u
#define FONT_GPOS_REGIONS 64u
/* A pair's value: the first glyph's advance, alone or with the offset of its
   variation. */
#define FONT_GPOS_ADVANCE 0x4u
#define FONT_GPOS_VARIED_ADVANCE 0x44u

typedef struct {
    const unsigned char *bytes;
    size_t length;
} FontGposView;

typedef struct {
    uint16_t lookups[FONT_GPOS_LOOKUPS];
    unsigned count;
} FontGposPlan;

typedef struct {
    FontGposView table;
    FontGposView glyph_classes;
    /* The item variation store, and the normalized 2.14 coordinates of the
       instance in use. */
    FontGposView variations;
    int16_t coordinates[FONT_GPOS_AXES];
    uint8_t axes;
    uint16_t weight;
    /* Default, Latin, Greek and Cyrillic default-language plans. */
    FontGposPlan plans[4];
    /* Single-lookup plans cache design units across all pixel sizes; richer
       plans cache scaled sums so rounding stays independent per lookup.
       Entries carry their plan and weight, so prose that alternates script
       plans at punctuation or bold words keeps its pairs; only a scale
       change for scaled sums, or another axis moving, empties the cache. */
    struct { uint32_t pair; int adjustment; uint16_t weight; uint8_t plan; } cache[FONT_GPOS_CACHE];
    FT_Fixed cached_scale;
    uint8_t script_plan[4];
} FontGpos;

static bool gpos_array(FontGposView view, size_t header,
                        unsigned count, unsigned stride)
{
    return header <= view.length && count <= (view.length - header) / stride;
}

static bool gpos_at(FontGposView view, size_t offset, size_t minimum,
                     FontGposView *out)
{
    if (offset == 0 || offset > view.length || minimum > view.length - offset)
        return false;
    *out = (FontGposView) {view.bytes + offset, view.length - offset};
    return true;
}

/* Binary searches have at most 16 iterations (16-bit OpenType counts).
   Every access is checked even when malformed records are not sorted. */
static int gpos_coverage(FontGposView v, unsigned glyph)
{
    if (v.length < 4) return -1;
    unsigned format = read_be16(v.bytes), count = read_be16(v.bytes + 2);
    if ((format != 1 && format != 2)
        || !gpos_array(v, 4, count, format == 1 ? 2 : 6)) return -1;
    unsigned lo = 0, hi = count;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        const unsigned char *p = v.bytes + 4 + mid * (format == 1 ? 2 : 6);
        unsigned first = read_be16(p);
        unsigned last = format == 1 ? first : read_be16(p + 2);
        if (glyph < first) hi = mid;
        else if (glyph > last) lo = mid + 1;
        else return format == 1 ? (int) mid
            : (int) read_be16(p + 4) + (int) (glyph - first);
    }
    return -1;
}

static int gpos_class(FontGposView v, unsigned glyph)
{
    if (v.length < 4) return -1;
    unsigned format = read_be16(v.bytes);
    if (format == 1) {
        if (v.length < 6) return -1;
        unsigned first = read_be16(v.bytes + 2), count = read_be16(v.bytes + 4);
        if (!gpos_array(v, 6, count, 2)) return -1;
        return glyph >= first && glyph - first < count
            ? (int) read_be16(v.bytes + 6 + 2 * (glyph - first)) : 0;
    }
    unsigned count = read_be16(v.bytes + 2), lo = 0, hi = count;
    if (format != 2 || !gpos_array(v, 4, count, 6)) return -1;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        const unsigned char *p = v.bytes + 4 + mid * 6;
        if (glyph < read_be16(p)) hi = mid;
        else if (glyph > read_be16(p + 2)) lo = mid + 1;
        else return (int) read_be16(p + 4);
    }
    return 0;
}

static bool gpos_pair_table(FontGposView table, unsigned type,
                             FontGposView *pair)
{
    if (type == 9) {
        if (table.length < 8 || read_be16(table.bytes) != 1
            || read_be16(table.bytes + 2) != 2
            || !gpos_at(table, read_be32(table.bytes + 4), 8, &table))
            return false;
    } else if (type != 2) return false;
    if (table.length < 8 || read_be16(table.bytes) < 1
        || read_be16(table.bytes) > 2
        || (read_be16(table.bytes + 4) != FONT_GPOS_ADVANCE
            && read_be16(table.bytes + 4) != FONT_GPOS_VARIED_ADVANCE)
        || read_be16(table.bytes + 6) != 0) return false;
    *pair = table;
    return true;
}

/* The change to an advance, in design units, that the variation index at
   `offset` of `parent` names for the coordinates in use. */
static int gpos_variation(const FontGpos *gpos, FontGposView parent,
                          unsigned offset)
{
    FontGposView index, store = gpos->variations, data, regions;
    if (gpos->axes == 0 || store.bytes == NULL
        || !gpos_at(parent, offset, 6, &index)
        || read_be16(index.bytes + 4) != 0x8000u) return 0;
    unsigned outer = read_be16(index.bytes), inner = read_be16(index.bytes + 2);
    unsigned count = read_be16(store.bytes + 6);
    if (outer >= count || !gpos_array(store, 8, count, 4)
        || !gpos_at(store, read_be32(store.bytes + 2), 4, &regions)
        || !gpos_at(store, read_be32(store.bytes + 8 + 4 * outer), 6, &data))
        return 0;
    unsigned axes = read_be16(regions.bytes), all = read_be16(regions.bytes + 2);
    unsigned used = read_be16(data.bytes + 4), words = read_be16(data.bytes + 2);
    unsigned wide = (words & 0x8000u) != 0 ? 2u : 1u;
    words &= 0x7fffu;
    if (axes != gpos->axes || !gpos_array(regions, 4, all, axes * 6)
        || used == 0 || used > FONT_GPOS_REGIONS || words > used
        || inner >= read_be16(data.bytes)
        || !gpos_array(data, 6, used, 2)
        || !gpos_array(data, 6 + 2 * used, inner + 1u, (used + words) * wide))
        return 0;
    const unsigned char *delta = data.bytes + 6 + 2 * used
                               + (size_t) inner * (used + words) * wide;
    int64_t total = 0;
    for (unsigned i = 0; i < used; i++) {
        unsigned size = (i < words ? 2u : 1u) * wide;
        int32_t value = size == 4 ? (int32_t) read_be32(delta)
            : size == 2 ? (int16_t) read_be16(delta) : (int8_t) *delta;
        delta += size;
        unsigned region = read_be16(data.bytes + 6 + 2 * i);
        if (region >= all) return 0;
        const unsigned char *range = regions.bytes + 4 + (size_t) region * axes * 6;
        int scalar = 1 << 14;
        for (unsigned axis = 0; axis < axes && scalar != 0; axis++, range += 6) {
            int start = (int16_t) read_be16(range);
            int peak = (int16_t) read_be16(range + 2);
            int end = (int16_t) read_be16(range + 4);
            int at = gpos->coordinates[axis];
            if (peak == 0 || at == peak || start > peak || peak > end
                || (start < 0 && end > 0)) continue;
            if (at <= start || at >= end) scalar = 0;
            else scalar = at < peak ? scalar * (at - start) / (peak - start)
                                    : scalar * (end - at) / (end - peak);
        }
        total += (int64_t) value * scalar;
    }
    total = (total + (1 << 13)) >> 14;
    return total < -32768 || total > 32767 ? 0 : (int) total;
}

static int gpos_advance(const FontGpos *gpos, FontGposView parent,
                        const unsigned char *value, unsigned size)
{
    int units = (int16_t) read_be16(value);
    return size == 4 && read_be16(value + 2) != 0
        ? units + gpos_variation(gpos, parent, read_be16(value + 2)) : units;
}

static bool gpos_pair(const FontGpos *gpos, FontGposView v, unsigned left,
                      unsigned right, int *units)
{
    unsigned size = read_be16(v.bytes + 4) == FONT_GPOS_ADVANCE ? 2 : 4;
    FontGposView coverage;
    if (!gpos_at(v, read_be16(v.bytes + 2), 4, &coverage)) return false;
    int index = gpos_coverage(coverage, left);
    if (index < 0) return false;
    if (read_be16(v.bytes) == 1) {
        if (v.length < 10) return false;
        unsigned count = read_be16(v.bytes + 8);
        FontGposView set;
        if (!gpos_array(v, 10, count, 2) || (unsigned) index >= count
            || !gpos_at(v, read_be16(v.bytes + 10 + 2 * index), 2, &set))
            return false;
        count = read_be16(set.bytes);
        if (!gpos_array(set, 2, count, 2 + size)) return false;
        unsigned lo = 0, hi = count;
        while (lo < hi) {
            unsigned mid = lo + (hi - lo) / 2;
            const unsigned char *p = set.bytes + 2 + mid * (2 + size);
            unsigned glyph = read_be16(p);
            if (right < glyph) hi = mid;
            else if (right > glyph) lo = mid + 1;
            else { *units = gpos_advance(gpos, set, p + 2, size); return true; }
        }
        return false;
    }
    FontGposView first, second;
    if (v.length < 16
        || !gpos_at(v, read_be16(v.bytes + 8), 4, &first)
        || !gpos_at(v, read_be16(v.bytes + 10), 4, &second)) return false;
    unsigned rows = read_be16(v.bytes + 12), columns = read_be16(v.bytes + 14);
    if (columns == 0 || rows > (v.length - 16) / size / columns) return false;
    int a = gpos_class(first, left), b = gpos_class(second, right);
    if (a < 0 || b < 0 || (unsigned) a >= rows || (unsigned) b >= columns)
        return false;
    *units = gpos_advance(gpos, v,
        v.bytes + 16 + size * ((unsigned) a * columns + (unsigned) b), size);
    return true;
}

static bool gpos_plan(FontGposView table, FontGposView lang,
                       FontGposView features, FontGposView lookups,
                       FontGposPlan *plan)
{
    unsigned count = read_be16(lang.bytes + 4);
    unsigned feature_count = read_be16(features.bytes);
    unsigned lookup_count = read_be16(lookups.bytes);
    if (count > 256 || !gpos_array(lang, 6, count, 2)) return false;
    for (unsigned at = 0; at <= count; at++) {
        unsigned feature = at == count ? read_be16(lang.bytes + 2)
                                      : read_be16(lang.bytes + 6 + 2 * at);
        if (feature == 65535) continue;
        if (feature >= feature_count) return false;
        const unsigned char *record = features.bytes + 2 + feature * 6;
        if (read_be32(record) != UINT32_C(0x6b65726e)) continue; /* kern */
        FontGposView f;
        if (!gpos_at(features, read_be16(record + 4), 4, &f)) return false;
        unsigned n = read_be16(f.bytes + 2);
        if (n > FONT_GPOS_LOOKUPS || !gpos_array(f, 4, n, 2)) return false;
        for (unsigned i = 0; i < n; i++) {
            unsigned index = read_be16(f.bytes + 4 + 2 * i);
            if (index >= lookup_count) return false;
            size_t offset = (size_t) (lookups.bytes - table.bytes)
                          + read_be16(lookups.bytes + 2 + 2 * index);
            FontGposView lookup;
            if (!gpos_at(table, offset, 6, &lookup)
                || (read_be16(lookup.bytes + 2) & ~(8u | 16u)) != 0) return false;
            unsigned sub_count = read_be16(lookup.bytes + 4);
            if (sub_count > FONT_GPOS_SUBTABLES
                || !gpos_array(lookup, 6, sub_count, 2)) return false;
            for (unsigned sub = 0; sub < sub_count; sub++) {
                FontGposView v, pair;
                if (!gpos_at(lookup, read_be16(lookup.bytes + 6 + 2 * sub), 8, &v)
                    || !gpos_pair_table(v, read_be16(lookup.bytes), &pair)) return false;
            }
            unsigned pos = 0;
            while (pos < plan->count && plan->lookups[pos] < index) pos++;
            if (pos < plan->count && plan->lookups[pos] == index) continue;
            if (plan->count == FONT_GPOS_LOOKUPS) return false;
            memmove(plan->lookups + pos + 1, plan->lookups + pos,
                    (plan->count - pos) * sizeof(plan->lookups[0]));
            plan->lookups[pos] = (uint16_t) index;
            plan->count++;
        }
    }
    return true;
}

static void gpos_initialize(FontGpos *gpos, FT_Face face)
{
    FT_Stream stream = face->stream;
    /* Borrow only immutable memory streams or our own packed stream's raw
       metadata prefix. Never borrow an arbitrary callback/collection view. */
    const unsigned char *base = NULL;
    size_t stream_length = 0;
    if (!font_stream_metadata(stream, &base, &stream_length)
        || stream_length < 12 || read_be32(base) != SFNT_TRUETYPE_SIGNATURE)
        return;
    unsigned tables = read_be16(base + 4);
    if (tables > 256 || tables > (stream_length - 12) / 16) return;
    FontGposView table = {0}, gdef = {0};
    for (unsigned i = 0; i < tables; i++) {
        const unsigned char *record = base + 12 + 16 * i;
        uint32_t tag = read_be32(record);
        if (tag != UINT32_C(0x47504f53) /* GPOS */
            && tag != UINT32_C(0x47444546)) continue; /* GDEF */
        size_t offset = read_be32(record + 8), length = read_be32(record + 12);
        if (offset > stream_length || length > stream_length - offset) return;
        if (tag == UINT32_C(0x47504f53))
            table = (FontGposView) {base + offset, length};
        else gdef = (FontGposView) {base + offset, length};
    }
    if (gdef.bytes != NULL) {
        if (gdef.length < 12 || read_be16(gdef.bytes) != 1) return;
        unsigned offset = read_be16(gdef.bytes + 4);
        if (offset != 0
            && !gpos_at(gdef, offset, 4, &gpos->glyph_classes)) return;
        if (read_be16(gdef.bytes + 2) >= 3 && gdef.length >= 18
            && (!gpos_at(gdef, read_be32(gdef.bytes + 14), 8, &gpos->variations)
                || read_be16(gpos->variations.bytes) != 1))
            gpos->variations = (FontGposView) {0};
    }
    FontGposView scripts, features, lookups;
    if (table.length < 10 || read_be16(table.bytes) != 1
        || read_be16(table.bytes + 2) > 1
        || (read_be16(table.bytes + 2) == 1
            && (table.length < 14 || read_be32(table.bytes + 10) != 0))
        || !gpos_at(table, read_be16(table.bytes + 4), 2, &scripts)
        || !gpos_at(table, read_be16(table.bytes + 6), 2, &features)
        || !gpos_at(table, read_be16(table.bytes + 8), 2, &lookups)) return;
    unsigned count = read_be16(scripts.bytes);
    if (count > 256 || read_be16(features.bytes) > 256
        || read_be16(lookups.bytes) > 256
        || !gpos_array(scripts, 2, count, 6)
        || !gpos_array(features, 2, read_be16(features.bytes), 6)
        || !gpos_array(lookups, 2, read_be16(lookups.bytes), 2)) return;
    bool found[4] = {false};
    static const uint32_t tags[4] = {UINT32_C(0x44464c54), UINT32_C(0x6c61746e),
                                    UINT32_C(0x6772656b), UINT32_C(0x6379726c)};
    for (unsigned i = 0; i < count; i++) {
        const unsigned char *record = scripts.bytes + 2 + 6 * i;
        for (unsigned script = 0; script < 4; script++) {
            if (read_be32(record) != tags[script] || found[script]) continue;
            found[script] = true;
            FontGposView s, lang;
            if (!gpos_at(scripts, read_be16(record + 4), 4, &s)
                || !gpos_at(s, read_be16(s.bytes), 6, &lang)
                || !gpos_plan(table, lang, features, lookups, &gpos->plans[script]))
                gpos->plans[script].count = 0;
        }
    }
    for (unsigned script = 1; script < 4; script++)
        if (!found[script]) gpos->plans[script] = gpos->plans[0];
    /* Common punctuation/numbers and adjacent letters often select exactly
       the same lookups. Share their cache identity rather than flushing all
       pairs at every such boundary; distinct script plans stay distinct. */
    for (unsigned script = 0; script < 4; script++) {
        gpos->script_plan[script] = (uint8_t) script;
        for (unsigned previous = 0; previous < script; previous++) {
            if (gpos->plans[script].count == gpos->plans[previous].count
                && memcmp(gpos->plans[script].lookups, gpos->plans[previous].lookups,
                    gpos->plans[script].count * sizeof(gpos->plans[script].lookups[0])) == 0) {
                gpos->script_plan[script] = gpos->script_plan[previous];
                break;
            }
        }
    }
    gpos->table = table;
}

/* Follow `face` to the instance it was just switched to. */
static void gpos_select_instance(FontGpos *gpos, FT_Face face, unsigned axes,
                                 unsigned weight, bool weight_only)
{
    if (gpos->variations.bytes == NULL) return;
    FT_Fixed at[FONT_GPOS_AXES] = {0};
    gpos->axes = 0;
    if (axes <= FONT_GPOS_AXES
        && FT_Get_Var_Blend_Coordinates(face, axes, at) == 0) {
        for (unsigned i = 0; i < axes; i++)
            gpos->coordinates[i] = (int16_t) ((at[i] + 2) >> 2);
        gpos->axes = (uint8_t) axes;
    }
    gpos->weight = (uint16_t) weight;
    if (!weight_only || gpos->axes == 0)
        memset(gpos->cache, 0, sizeof(gpos->cache));
}

static unsigned gpos_script(unsigned c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
        || (c >= 0xc0 && c <= 0x2af) || (c >= 0x1e00 && c <= 0x1eff)) return 1;
    if ((c >= 0x370 && c <= 0x3ff) || (c >= 0x1f00 && c <= 0x1fff)) return 2;
    if ((c >= 0x400 && c <= 0x52f) || (c >= 0x2de0 && c <= 0x2dff)
        || (c >= 0xa640 && c <= 0xa69f)) return 3;
    return 0;
}

static int gpos_scale(int units, FT_Fixed scale)
{
    if (units == 0) return 0;
    int delta = (int) FT_MulFix(units, scale);
    /* Match signed OpenType half-unit rounding, not FT's negative ties
       away from zero. The low product bits avoid another wide division. */
    if (units < 0
        && (((uint32_t) units * (uint32_t) scale) & 65535u) == 32768u)
        delta++;
    return delta;
}

static bool gpos_kerning(FontGpos *gpos, unsigned left, unsigned right,
                          unsigned left_codepoint, unsigned right_codepoint,
                          FT_Fixed scale, int *adjustment)
{
    unsigned a = gpos_script(left_codepoint), b = gpos_script(right_codepoint);
    unsigned script = a == 0 ? b : b == 0 || a == b ? a : 0;
    script = gpos->script_plan[script];
    const FontGposPlan *plan = &gpos->plans[script];
    if (plan->count == 0) return false;
    if (plan->count > 1 && gpos->cached_scale != scale) {
#ifdef TILEFINCH_TEST_FAULTS
        tilefinch_test_faults()->web_font_kerning_cache_resets++;
#endif
        memset(gpos->cache, 0, sizeof(gpos->cache));
        gpos->cached_scale = scale;
    }
    uint32_t key = (uint32_t) left << 16 | right;
    unsigned slot = (key ^ (key >> 11)) & (FONT_GPOS_CACHE - 1);
    if (gpos->cache[slot].pair != key || gpos->cache[slot].plan != script
        || gpos->cache[slot].weight != gpos->weight) {
        int total = 0;
        FontGposView lookups;
        if (!gpos_at(gpos->table, read_be16(gpos->table.bytes + 8), 2, &lookups))
            return false;
        for (unsigned i = 0; i < plan->count; i++) {
            FontGposView lookup;
            if (!gpos_at(lookups,
                    read_be16(lookups.bytes + 2 + 2 * plan->lookups[i]), 6, &lookup))
                continue;
            unsigned count = read_be16(lookup.bytes + 4);
            /* IgnoreMarks does not change an adjacent non-mark pair. Use
               GDEF glyph classes, not Unicode guesses; a filtering set names
               the marks to keep, and none are kerned here. Attachment
               classes and other flags remain unsupported. */
            if ((read_be16(lookup.bytes + 2) & (8u | 16u)) != 0
                && gpos->glyph_classes.bytes != NULL) {
                int a = gpos_class(gpos->glyph_classes, left);
                int b = gpos_class(gpos->glyph_classes, right);
                if (a < 0 || b < 0) return false;
                if (a == 3 || b == 3) continue;
            }
            for (unsigned j = 0; j < count; j++) {
                FontGposView sub, pair;
                int units;
                if (gpos_at(lookup, read_be16(lookup.bytes + 6 + 2 * j), 8, &sub)
                    && gpos_pair_table(sub, read_be16(lookup.bytes), &pair)
                    && gpos_pair(gpos, pair, left, right, &units)) {
                    total += plan->count == 1 ? units : gpos_scale(units, scale);
                    break; /* First applicable subtable, including zero. */
                }
            }
        }
        gpos->cache[slot].pair = key;
        gpos->cache[slot].adjustment = total;
        gpos->cache[slot].plan = (uint8_t) script;
        gpos->cache[slot].weight = gpos->weight;
    }
    *adjustment = plan->count == 1
        ? gpos_scale(gpos->cache[slot].adjustment, scale)
        : gpos->cache[slot].adjustment;
    return true; /* Active GPOS kern replaces, never adds to, legacy kern. */
}

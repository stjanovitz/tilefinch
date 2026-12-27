/* Cache checkers: the switch, the bracket a fresh computation runs in, the
   per-cache counts and report, and the computed-style comparison every
   checker shares. See cache_verify.h. Host only. */
#include "cache_verify.h"

#ifndef TILEFINCH_NO_TRACE
#include "style_cache_internal.h"
#include "style_internal.h"
#include "tilefinch/document.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const cache_verify_names[CACHE_VERIFY_CACHES] = {
    [CACHE_VERIFY_RING] = "ring",
    [CACHE_VERIFY_MEMO] = "memo",
    [CACHE_VERIFY_GEOMETRY] = "geometry",
    [CACHE_VERIFY_ANCESTORS] = "ancestors",
    [CACHE_VERIFY_CONTAINER_SIGNATURE] = "container-signature",
    [CACHE_VERIFY_VARIABLES] = "variables",
    [CACHE_VERIFY_VARIABLE_LEASE] = "variable-lease",
    [CACHE_VERIFY_FONT_CHAIN] = "font-chain"
};

static struct {
    int enabled; /* -1 until the environment is read */
    bool active;
    unsigned long long bound;
    struct {
        unsigned long long checked, skipped, mismatches;
        unsigned printed;
    } caches[CACHE_VERIFY_CACHES];
} cache_verify = { .enabled = -1 };

bool cache_verify_switch(void)
{
    if (cache_verify.enabled < 0) {
        cache_verify.enabled =
            getenv("TILEFINCH_TRACE_INVALIDATION_VERIFY") != NULL;
        if (cache_verify.enabled > 0) atexit(cache_verify_report);
    }
    return cache_verify.enabled > 0;
}

bool cache_verify_idle(void)
{
    return cache_verify_switch() && !cache_verify.active;
}

/* The sheet's work counts, in the order the frame keeps them. */
static void cache_verify_work(Stylesheet *sheet, uint64_t *counts, bool restore)
{
    uint64_t *const fields[] = {
        &sheet->rule_index_queries, &sheet->rule_index_candidates,
        &sheet->rule_compound_filter_rejections,
        &sheet->rule_ancestor_filter_rejections, &sheet->rule_index_fallbacks,
        &sheet->variable_lookup_calls, &sheet->variable_rule_candidates,
        &sheet->variable_cache_hits, &sheet->variable_cache_misses,
        &sheet->variable_cache_negative_hits, &sheet->variable_cache_evictions
    };
    _Static_assert(sizeof(fields) / sizeof(fields[0])
                       == sizeof(((CacheVerifyFrame *) 0)->saved_work)
                              / sizeof(uint64_t),
                   "one saved count per field");
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        if (restore) *fields[i] = counts[i];
        else counts[i] = *fields[i];
    }
}

void cache_verify_hold(const Stylesheet *sheet, CacheVerifyFrame *frame)
{
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    frame->saved_read_names = sheet->variable_read_names;
    frame->saved_bound = cache_verify.bound;
    frame->saved_consults = sheet->container_consults;
    frame->saved_bound_cut = sheet->variable_bound_cut;
    frame->saved_substitutions = sheet->resolve_scratch == NULL
        ? 0 : sheet->resolve_scratch->variable_substitutions;
    cache_verify_work(mutable_sheet, frame->saved_work, false);
    cache_verify.active = true;
}

void cache_verify_release(const Stylesheet *sheet, CacheVerifyFrame *frame)
{
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    frame->consulted = sheet->container_consults != frame->saved_consults;
    frame->read_names = sheet->variable_read_names;
    /* While a one-pass container log runs, an answer that consulted a
       container may move with the live boxes; the log re-checks it. */
    frame->unusable = style_selector_cooperation_cancelled(sheet)
        || cache_verify.bound != frame->saved_bound
        || (frame->consulted && style_container_log_active(sheet));
    mutable_sheet->variable_read_names = frame->saved_read_names;
    mutable_sheet->container_consults = frame->saved_consults;
    mutable_sheet->variable_bound_cut = frame->saved_bound_cut;
    if (sheet->resolve_scratch != NULL)
        sheet->resolve_scratch->variable_substitutions =
            frame->saved_substitutions;
    cache_verify_work(mutable_sheet, frame->saved_work, true);
    cache_verify.active = false;
}

bool cache_verify_enter(const Stylesheet *sheet, CacheVerifyFrame *frame)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL
        || !cache_verify_idle()) return false;
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    *frame = (CacheVerifyFrame) {
        .variable_cache = scratch->variable_cache,
        .variable_cache_lease = scratch->variable_cache_lease,
        .retained_matches = scratch->retained_matches
    };
    cache_verify_hold(sheet, frame);
    scratch->variable_cache = NULL;
    scratch->variable_cache_lease = NULL;
    scratch->retained_matches = NULL;
    mutable_sheet->variable_read_names = 0;
    return true;
}

void cache_verify_leave(const Stylesheet *sheet, CacheVerifyFrame *frame)
{
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    scratch->variable_cache = frame->variable_cache;
    scratch->variable_cache_lease = frame->variable_cache_lease;
    scratch->retained_matches = frame->retained_matches;
    cache_verify_release(sheet, frame);
}

void cache_verify_note_bound(void)
{
    cache_verify.bound++;
}

void cache_verify_checked(CacheVerifyCache cache)
{
    cache_verify.caches[cache].checked++;
}

void cache_verify_skipped(CacheVerifyCache cache)
{
    cache_verify.caches[cache].skipped++;
}

void cache_verify_mismatch(CacheVerifyCache cache, const lxb_dom_node_t *node,
                           const char *kind, const char *format, ...)
{
    cache_verify.caches[cache].mismatches++;
    if (cache_verify.caches[cache].printed++ >= 8) return;
    char path[512] = "";
    if (node != NULL) cache_verify_path(node, path, sizeof(path));
    char detail[512];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(detail, sizeof(detail), format, arguments);
    va_end(arguments);
    fprintf(stderr, "cache-verify-diff cache=%s node=%s kind=%s detail=%s\n",
            cache_verify_names[cache], path, kind, detail);
}

void cache_verify_report(void)
{
    if (cache_verify.enabled <= 0) return;
    for (size_t i = 0; i < CACHE_VERIFY_CACHES; i++) {
        if (cache_verify.caches[i].checked == 0
            && cache_verify.caches[i].skipped == 0
            && cache_verify.caches[i].mismatches == 0) continue;
        fprintf(stderr, "cache-verify cache=%s checked=%llu skipped=%llu "
                "mismatches=%llu\n", cache_verify_names[i],
                cache_verify.caches[i].checked,
                cache_verify.caches[i].skipped,
                cache_verify.caches[i].mismatches);
    }
    memset(cache_verify.caches, 0, sizeof(cache_verify.caches));
}

/* `html>body>div#id.class>span:3`: tag, id, first class, and the element
   index among its siblings when it has no id; the top is cut first. */
void cache_verify_path(const lxb_dom_node_t *node, char *out, size_t size)
{
    enum { DEPTH = 64 };
    const lxb_dom_node_t *chain[DEPTH];
    size_t depth = 0;
    bool cut = false;
    for (const lxb_dom_node_t *at = node; at != NULL
         && at->type == LXB_DOM_NODE_TYPE_ELEMENT; at = at->parent) {
        if (depth == DEPTH) {
            cut = true;
            break;
        }
        chain[depth++] = at;
    }
    size_t used = 0;
    out[0] = '\0';
    if (cut) used += (size_t) snprintf(out, size, "...");
    while (depth != 0 && used + 1 < size) {
        lxb_dom_node_t *at = (lxb_dom_node_t *) chain[--depth];
        size_t name_length = 0, id_length = 0, class_length = 0;
        const char *name = document_element_name(at, &name_length);
        const char *id = document_attribute(at, "id", &id_length);
        const char *klass = document_attribute(at, "class", &class_length);
        size_t first = 0;
        while (klass != NULL && first < class_length
               && klass[first] != ' ') first++;
        if (first > 24) first = 24;
        size_t index = 0;
        for (lxb_dom_node_t *sibling = at->parent == NULL ? NULL
             : at->parent->first_child; sibling != NULL && sibling != at;
             sibling = sibling->next)
            index += sibling->type == LXB_DOM_NODE_TYPE_ELEMENT;
        int wrote = snprintf(
            out + used, size - used, "%s%.*s%s%.*s%s%.*s", used ? ">" : "",
            (int) (name == NULL ? 0 : (name_length > 16 ? 16 : name_length)),
            name == NULL ? "" : name, id != NULL && id_length ? "#" : "",
            (int) (id == NULL ? 0 : (id_length > 32 ? 32 : id_length)),
            id == NULL ? "" : id, first ? "." : "", (int) first,
            klass == NULL ? "" : klass);
        if (wrote < 0) break;
        used += (size_t) wrote < size - used ? (size_t) wrote
                                             : size - used - 1;
        if ((id == NULL || id_length == 0) && at->parent != NULL
            && at->parent->type == LXB_DOM_NODE_TYPE_ELEMENT
            && used + 1 < size) {
            wrote = snprintf(out + used, size - used, ":%zu", index + 1u);
            if (wrote < 0) break;
            used += (size_t) wrote < size - used ? (size_t) wrote
                                                 : size - used - 1;
        }
    }
}

static bool cache_verify_strings_equal(const char *a, const char *b,
                                        size_t length)
{
    if (a == b) return true;
    if (a == NULL || b == NULL) return false;
    return strncmp(a, b, length) == 0;
}

/* The ComputedStyle members, named for the report. Members not listed
   still compare (the whole struct does); their bytes report as `?+N`. */
#define CACHE_VERIFY_FIELDS(F, B) \
    F(display) F(color) F(color_alpha) F(background) F(background_alpha) \
    B(has_background) B(background_current_color) \
    F(text_decoration_state) F(background_image_kind) F(background_fit) \
    F(background_width) F(background_height) F(background_position_x) \
    F(background_position_y) F(background_size_flags) F(object_fit) \
    F(font_scale) F(line_height_factor) F(font_size) F(font_size_fraction) \
    F(font_size_unit) F(root_font_size) F(root_font_size_fraction) \
    F(font_family) F(font_weight) B(font_bold) \
    B(font_size_absolute) B(font_monospace) B(caption_side) B(text_align_last) \
    B(font_italic) B(font_family_inline) \
    F(vertical_align) F(word_spacing) F(vertical_raise) F(line_height) F(text_indent) \
    F(text_align) F(float_mode) F(clear_mode) F(white_space_mode) \
    F(overflow_wrap) F(word_break_mode) F(letter_spacing_fixed) F(margin) \
    B(margin_top_auto) B(margin_left_auto) B(margin_right_auto) \
    B(margin_bottom_auto) B(margin_top_percent) B(margin_left_percent) \
    B(margin_right_percent) B(margin_bottom_percent) F(padding) F(border) \
    F(border_color) F(border_alpha) F(line_clamp) F(outline_state) \
    F(border_radius) F(gap) F(row_gap) F(grid_columns) \
    F(flex_direction) B(flex_wrap) \
    B(flex_wrap_reverse) B(color_scheme_dark) F(grid_template_area) F(overflow_clip_margin) F(clip_path_state) \
    F(grid_placement) F(flex_grow) F(order) F(flex_shrink) \
    F(has_flex_basis) F(flex_basis_percent) F(flex_basis) \
    F(flex_basis_offset) F(has_width) F(width_max_content) \
    F(width_percent) F(min_width_auto) F(min_width_percent) \
    F(max_width_percent) F(min_height_auto) F(width) F(width_offset) \
    F(has_height) F(height_percent) F(min_height_percent) \
    F(max_height_percent) F(height) F(aspect_width) F(aspect_height) \
    F(min_width) F(min_width_offset) F(min_height) F(max_width) \
    F(max_width_offset) F(max_height) F(box_sizing_border_box) \
    F(align_items) F(justify_items) F(align_self) F(align_content) \
    F(justify_content) F(generated_content) \
    F(generated_text_length) F(table_layout_fixed) F(outline_color) \
    F(generated_attr_length) F(outline_alpha) F(border_color_set) \
    F(generated_image) F(has_top) F(has_right) F(has_bottom) F(has_left) \
    F(top) F(right) F(bottom) F(left) F(inset_percent_mask) B(hidden) \
    B(clip_rect_empty) B(out_of_flow) B(relative_position) \
    B(sticky_position) B(fixed_position) B(overflow_x_scroll) \
    B(overflow_y_scroll) B(overflow_x_clip_only) B(overflow_y_clip_only) \
    B(has_z_index) \
    B(visibility_hidden) B(shadow_host) B(overflow_y_hidden) B(tab_stop) \
    B(clip_rect) \
    F(grid_column_template) F(grid_row_template) \
    F(grid_auto_column_template) F(grid_auto_row_template) F(z_index) \
    F(opacity) B(has_transform) B(has_perspective) B(has_filter) \
    B(has_layout_containment) B(contain_size) \
    B(contain_inline_size) B(contain_words) B(will_change_transform) \
    B(pointer_events_none) B(pointer_events_inherit) B(table_border_collapse) B(list_item) \
    B(containing_block_reserved) B(individual_rotate_quadrants) \
    B(transform_mirrored) B(transform_turned_over) B(transform_hides) \
    B(resize_mode) B(touch_action) B(content_visibility) \
    F(transform_scale_q14) F(transform_x_percent) F(transform_y_percent) \
    F(transform_x) F(transform_y) F(appearance) F(text_transform) \
    F(paint_stack_state) F(filter_code) F(list_style_type) F(marks_id) \
    B(list_style_inside) B(generated_expression) B(unicode_bidi) \
    B(scrollbar_gutter_stable) B(field_sizing_content) B(quotes_none) \
    B(box_decoration_clone) \
    F(object_position_x) F(object_position_y)

/* The style with its borrowed strings cleared (they compare by value). */
static ComputedStyle cache_verify_bare(const ComputedStyle *style)
{
    ComputedStyle bare = *style;
    bare.background_image = NULL;
    bare.mask_image = NULL;
    bare.generated_text = NULL;
    if (bare.generated_attr_length != UINT8_MAX /* scalar sentinel */)
        bare.generated_attr = NULL;
    return bare;
}

/* The differing members of `a` and `b`, comma-separated, into `out`. */
void cache_verify_style_fields(const ComputedStyle *a,
                                 const ComputedStyle *b, char *out,
                                 size_t size)
{
    ComputedStyle left = cache_verify_bare(a), right = cache_verify_bare(b);
    const unsigned char *x = (const unsigned char *) &left;
    const unsigned char *y = (const unsigned char *) &right;
    unsigned char named[sizeof(ComputedStyle)];
    memset(named, 0, sizeof(named));
    size_t used = 0;
    out[0] = '\0';
#define CACHE_VERIFY_NOTE(name) do { \
        if (used + 1 < size) { \
            int wrote = snprintf(out + used, size - used, "%s%s", \
                                 used ? "," : "", name); \
            if (wrote > 0) used += (size_t) wrote < size - used \
                ? (size_t) wrote : size - used - 1; \
        } \
    } while (0)
#define CACHE_VERIFY_FIELD(member) { \
        size_t at = offsetof(ComputedStyle, member); \
        size_t span = sizeof(left.member); \
        memset(named + at, 1, span); \
        if (memcmp(x + at, y + at, span) != 0) \
            CACHE_VERIFY_NOTE(#member); \
    }
#define CACHE_VERIFY_BITS(member) { \
        ComputedStyle mask; \
        memset(&mask, 0, sizeof(mask)); \
        mask.member = mask.member - 1; /* every bit of the field */ \
        const unsigned char *m = (const unsigned char *) &mask; \
        bool differs = false; \
        for (size_t i = 0; i < sizeof(mask); i++) { \
            named[i] |= m[i] != 0; \
            differs |= ((x[i] ^ y[i]) & m[i]) != 0; \
        } \
        if (differs) CACHE_VERIFY_NOTE(#member); \
    }
    CACHE_VERIFY_FIELDS(CACHE_VERIFY_FIELD, CACHE_VERIFY_BITS)
    for (size_t i = 0; i < sizeof(ComputedStyle); i++) {
        if (named[i] || x[i] == y[i]) continue;
        char unnamed[16];
        snprintf(unnamed, sizeof(unnamed), "?+%zu", i);
        CACHE_VERIFY_NOTE(unnamed);
    }
    if (!cache_verify_strings_equal(a->background_image,
                                     b->background_image, 4096))
        CACHE_VERIFY_NOTE("background_image");
    if (!cache_verify_strings_equal(a->mask_image, b->mask_image, 4096))
        CACHE_VERIFY_NOTE("mask_image");
    if (!cache_verify_strings_equal(a->generated_text, b->generated_text,
                                     a->generated_text_length))
        CACHE_VERIFY_NOTE("generated_text");
    if (a->generated_attr_length != UINT8_MAX
        && !cache_verify_strings_equal(a->generated_attr, b->generated_attr,
                                        a->generated_attr_length))
        CACHE_VERIFY_NOTE("generated_attr");
#undef CACHE_VERIFY_BITS
#undef CACHE_VERIFY_FIELD
#undef CACHE_VERIFY_NOTE
}

bool cache_verify_styles_equal(const ComputedStyle *a,
                                const ComputedStyle *b)
{
    ComputedStyle left = cache_verify_bare(a), right = cache_verify_bare(b);
    return memcmp(&left, &right, sizeof(left)) == 0
        && cache_verify_strings_equal(a->background_image,
                                       b->background_image, 4096)
        && cache_verify_strings_equal(a->mask_image, b->mask_image, 4096)
        && cache_verify_strings_equal(a->generated_text, b->generated_text,
                                       a->generated_text_length)
        && (a->generated_attr_length == UINT8_MAX
            || cache_verify_strings_equal(a->generated_attr,
                                           b->generated_attr,
                                           a->generated_attr_length));
}

#endif

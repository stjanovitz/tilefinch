/* CSS Anchor Positioning Level 1 layout engine: anchor-name registration,
   anchor-scope resolution, popover implicit anchors, anchor()/anchor-size()
   evaluation, position-area 3x3 IMCB and default alignment, anchor-center,
   position-try-fallbacks / position-try-order / @position-try, and
   position-visibility. Allocated lazily on LayoutContext only when a sheet
   actually declares anchor rules (zero cost on ordinary pages). */

#include "layout_block_internal.h"
#include "style_internal.h"
#include "tilefinch/integer_math.h"
#include "tilefinch_compiler.h"

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define LAYOUT_ANCHOR_ENTRY_LIMIT 4096u
/* Queued boxes grow on demand up to this bound; past it a box is placed at
   once with the anchors laid out so far. */
#define LAYOUT_ANCHOR_JOB_LIMIT 1024u
#define LAYOUT_ANCHOR_TRY_CANDIDATE_LIMIT 8u
#define LAYOUT_ANCHOR_POPOVER_SCAN_LIMIT 2048u
#define LAYOUT_ANCHOR_CHAIN_LIMIT 64u
#define LAYOUT_ANCHOR_FIND_CACHE 4u

typedef struct {
    lxb_dom_node_t *node;
    uint32_t name_hash;
    bool fixed_subtree;
} LayoutAnchorEntry;

typedef struct {
    lxb_dom_node_t *node;
    lxb_dom_node_t *link_container;
    /* The containing block whose layout_block runs this job once its
       padding box is final; NULL for the initial containing block or the
       viewport, run at the end of layout. */
    const lxb_dom_node_t *host;
    PositionedBox positioned_box;
    /* Static position. */
    int x;
    int y;
    size_t paint_anchor;
    uint32_t sequence;
    /* Its anchor is the end of the positioned box it was queued in
       (layout_anchor_hold_paint_anchors), not where it was queued. */
    bool held;
} LayoutAnchorJob;

struct LayoutAnchorTable {
    LayoutAnchorEntry *entries;
    size_t entry_count;
    size_t entry_capacity;
    LayoutAnchorJob *jobs;
    size_t job_count;
    size_t job_capacity;
    /* Whether any rule declares anchor-scope (else scope walks read only
       style attributes). */
    bool scope_rules;
};

typedef struct {
    int x;
    int y;
    int w;
    int h;
    bool fixed_subtree;
    lxb_dom_node_t *node;
} AnchorRect;

typedef struct {
    bool active;
    uint8_t col_min; /* 0..2 */
    uint8_t col_max; /* 0..2 */
    uint8_t row_min; /* 0..2 */
    uint8_t row_max; /* 0..2 */
    uint8_t align_x; /* 1=start, 2=center, 3=end, 4=anchor-center */
    uint8_t align_y;
} PositionAreaSpec;

typedef enum {
    ANCHOR_EDGE_LEFT = 0,
    ANCHOR_EDGE_RIGHT,
    ANCHOR_EDGE_TOP,
    ANCHOR_EDGE_BOTTOM,
    ANCHOR_EDGE_WIDTH,
    ANCHOR_EDGE_HEIGHT
} AnchorEvalEdge;

/* Anchor lookups of one job, by name: every candidate and every anchor()
   of a candidate asks again. */
typedef struct {
    uint32_t hash[LAYOUT_ANCHOR_FIND_CACHE];
    bool found[LAYOUT_ANCHOR_FIND_CACHE];
    AnchorRect rect[LAYOUT_ANCHOR_FIND_CACHE];
    size_t count;
    /* The job is a generated box of the target node: its anchor may be in
       that node, which may also scope it. */
    bool generated;
} AnchorFindCache;

typedef struct {
    LayoutContext *context;
    lxb_dom_node_t *target_node;
    const lxb_dom_node_t *cb_node;
    AnchorFindCache *cache;
    bool target_fixed;
    bool rtl;
    int imcb_x;
    int imcb_y;
    int imcb_w;
    int imcb_h;
    uint32_t default_anchor_hash;
    bool has_default_anchor;
    AnchorRect default_anchor;
    AnchorEvalEdge edge;
    uint8_t flip_tactics; /* bit 0: flip-block, bit 1: flip-inline, bit 2: flip-start */
} AnchorEvalContext;

static void anchor_trim(const char **text, size_t *length)
{
    while (*length != 0 && isspace((unsigned char) **text)) {
        (*text)++;
        (*length)--;
    }
    while (*length != 0 && isspace((unsigned char) (*text)[*length - 1u])) {
        (*length)--;
    }
}

static bool anchor_span_ci(const char *a, size_t n, const char *lit)
{
    size_t m = strlen(lit);
    if (n != m) return false;
    for (size_t i = 0; i < n; i++) {
        if (tolower((unsigned char) a[i]) != (unsigned char) lit[i])
            return false;
    }
    return true;
}

static bool anchor_is_dashed_ident(const char *text, size_t length)
{
    if (length < 3u || text[0] != '-' || text[1] != '-') return false;
    for (size_t i = 2u; i < length; i++) {
        unsigned char c = (unsigned char) text[i];
        if (isspace(c) || c == ',' || c == ';') return false;
    }
    return true;
}

static bool anchor_sheet_has_scope_rules(const Stylesheet *sheet)
{
    for (size_t i = 0; sheet != NULL && i < sheet->custom_rule_count; i++) {
        const StyleCustomRule *rule = &sheet->custom_rules[i];
        if (rule->name_length == 12u && rule->name != NULL
            && strncasecmp(rule->name, "anchor-scope", 12) == 0) return true;
    }
    return false;
}

static LayoutAnchorTable *anchor_table_ensure(LayoutContext *context)
{
    if (context == NULL || context->layout == NULL
        || context->layout->budget == NULL) return NULL;
    if (context->anchors == NULL) {
        context->anchors = budget_calloc(
            context->layout->budget, 1, sizeof(*context->anchors));
        if (context->anchors != NULL) {
            context->anchors->scope_rules =
                anchor_sheet_has_scope_rules(context->sheet);
        }
    }
    return context->anchors;
}

void layout_anchor_destroy(Budget *budget, LayoutAnchorTable *anchors)
{
    if (budget != NULL && anchors != NULL) {
        budget_free(budget, anchors->entries);
        budget_free(budget, anchors->jobs);
        budget_free(budget, anchors);
    }
}

void layout_anchor_shift_paint_anchors(LayoutContext *context,
                                       size_t index, size_t count)
{
    if (context == NULL || context->anchors == NULL) return;
    LayoutAnchorTable *table = context->anchors;
    for (size_t i = 0; i < table->job_count; i++) {
        if (index <= table->jobs[i].paint_anchor) {
            table->jobs[i].paint_anchor += count;
        }
    }
}

void layout_anchor_hold_paint_anchors(LayoutContext *context, size_t first,
                                      size_t end)
{
    if (context == NULL || context->anchors == NULL) return;
    LayoutAnchorTable *table = context->anchors;
    for (size_t i = first; i < table->job_count; i++) {
        if (table->jobs[i].paint_anchor < end)
            table->jobs[i].paint_anchor = end;
        table->jobs[i].held = true;
    }
}

void layout_anchor_register_node(LayoutContext *context, lxb_dom_node_t *node,
                                 bool fixed_subtree)
{
    if (context == NULL || context->sheet == NULL
        || !context->sheet->has_anchor_rules || node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return;
    char buf[256];
    if (!style_retained_property_value(context->sheet, node, "anchor-name",
                                       11, buf, sizeof(buf))) {
        return;
    }
    const char *text = buf;
    size_t len = strlen(buf);
    anchor_trim(&text, &len);
    if (len < 3u || anchor_span_ci(text, len, "none")) return;
    LayoutAnchorTable *table = anchor_table_ensure(context);
    if (table == NULL) return;
    size_t at = 0;
    while (at < len && table->entry_count < LAYOUT_ANCHOR_ENTRY_LIMIT) {
        size_t start = at;
        while (at < len && text[at] != ',') at++;
        const char *item = text + start;
        size_t item_len = at - start;
        anchor_trim(&item, &item_len);
        if (anchor_is_dashed_ident(item, item_len)) {
            uint32_t hash = style_anchor_ident_hash(item, item_len);
            bool duplicate = false;
            for (size_t i = table->entry_count; i != 0; i--) {
                if (table->entries[i - 1u].node != node) break;
                if (table->entries[i - 1u].name_hash == hash) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate) {
                if (!layout_list_reserve(context, &table->entries,
                                         &table->entry_capacity,
                                         table->entry_count,
                                         sizeof(*table->entries))) return;
                table->entries[table->entry_count++] = (LayoutAnchorEntry) {
                    .node = node,
                    .name_hash = hash,
                    .fixed_subtree = fixed_subtree
                };
            }
        }
        if (at < len) at++;
    }
}

static bool style_has_anchor_math(const Stylesheet *sheet,
                                  const ComputedStyle *style)
{
    return (style->has_top && style_length_uses_anchor(sheet, style->top))
        || (style->has_right && style_length_uses_anchor(sheet, style->right))
        || (style->has_bottom && style_length_uses_anchor(sheet, style->bottom))
        || (style->has_left && style_length_uses_anchor(sheet, style->left))
        || (style->has_width && style_length_uses_anchor(sheet, style->width))
        || (style->has_height && style_length_uses_anchor(sheet, style->height))
        || style_length_uses_anchor(sheet, style->min_width)
        || style_length_uses_anchor(sheet, style->max_width)
        || style_length_uses_anchor(sheet, style->min_height)
        || style_length_uses_anchor(sheet, style->max_height);
}

static bool node_retained_anchor_prop(const Stylesheet *sheet,
                                      lxb_dom_node_t *node,
                                      const char *name, size_t name_len,
                                      char *out, size_t out_size)
{
    if (!style_retained_property_value(sheet, node, name, name_len,
                                       out, out_size)) {
        return false;
    }
    const char *t = out;
    size_t n = strlen(out);
    anchor_trim(&t, &n);
    if (n == 0) return false;
    if (t != out) memmove(out, t, n);
    out[n] = '\0';
    return true;
}

bool layout_anchor_should_defer(LayoutContext *context, lxb_dom_node_t *node,
                                const ComputedStyle *style)
{
    if (context == NULL || context->sheet == NULL
        || !context->sheet->has_anchor_rules || node == NULL || style == NULL) {
        return false;
    }
    if (!style->out_of_flow && !style->fixed_position) return false;
    if (style->display == DISPLAY_NONE || style->hidden) return false;
    if (layout_anchor_active_for(context, node) != NULL) return false;
    if (style_has_anchor_math(context->sheet, style)) return true;
    if (style->align_self == ALIGN_SELF_ANCHOR_CENTER
        || computed_style_justify_self(style) == ALIGN_SELF_ANCHOR_CENTER) {
        return true;
    }
    return style->has_anchor_positioned != 0u;
}

static bool anchor_run_job(LayoutContext *context, const LayoutAnchorJob *job,
                           const ComputedStyle *parent_style,
                           const PositionedBox *containing, bool deferred,
                           int *overflow_bottom, int *overflow_right);

static bool anchor_jobs_reserve(Budget *budget, LayoutAnchorTable *table)
{
    if (table->job_count < table->job_capacity) return true;
    if (table->job_capacity >= LAYOUT_ANCHOR_JOB_LIMIT) return false;
    size_t capacity = table->job_capacity == 0 ? 8u : table->job_capacity * 2u;
    if (capacity > LAYOUT_ANCHOR_JOB_LIMIT) capacity = LAYOUT_ANCHOR_JOB_LIMIT;
    LayoutAnchorJob *jobs = budget_realloc(budget, table->jobs,
                                           capacity * sizeof(*jobs));
    if (jobs == NULL) return false;
    table->jobs = jobs;
    table->job_capacity = capacity;
    return true;
}

bool layout_anchor_defer(LayoutContext *context, lxb_dom_node_t *node,
                         const ComputedStyle *style,
                         const ComputedStyle *parent_style,
                         const PositionedBox *positioned_box, int x, int y)
{
    LayoutAnchorJob job = {
        .node = node,
        .link_container = context->link_container,
        .host = style->fixed_position ? positioned_box->fixed_node
                                      : positioned_box->node,
        .positioned_box = *positioned_box,
        .x = x,
        .y = y,
        .paint_anchor = context->layout->count,
        .sequence = layout_deferred_sequence(context)
    };
    /* An absolutely positioned box is its own formatting context: the
       floats of the flow it was found in are not its own, and that flow's
       line state is gone by the time the job runs. */
    job.positioned_box.float_count = 0;
    job.positioned_box.inline_host = NULL;
    LayoutAnchorTable *table = anchor_table_ensure(context);
    if (table != NULL && anchor_jobs_reserve(context->layout->budget, table)) {
        table->jobs[table->job_count++] = job;
        if (job.host != NULL) context->anchor_host_jobs++;
        return true;
    }
    /* No room to wait: place it now, against the anchors laid out so far
       (anchor() falls back for the rest). */
    return anchor_run_job(context, &job, parent_style, &job.positioned_box,
                          false, NULL, NULL);
}

static int anchor_align_in_span(int span_start, int span_size, int box_size,
                                int margin_start, int margin_end,
                                uint8_t align, bool has_anchor,
                                int anchor_start, int anchor_size)
{
    int64_t at;
    /* anchor-center with no default anchor behaves as center. */
    if (align == 4u && !has_anchor) align = 2u;
    if (align == 4u) {
        /* anchor-center: center the margin box on the anchor's center. */
        int64_t anchor_mid = (int64_t) anchor_start + anchor_size / 2;
        int64_t total = (int64_t) box_size + margin_start + margin_end;
        at = anchor_mid - total / 2 + margin_start;
    } else {
        int64_t free_space = (int64_t) span_size - box_size - margin_start
                             - margin_end;
        if (align == 2u) at = (int64_t) span_start + margin_start + free_space / 2;
        else if (align == 3u) at = (int64_t) span_start + span_size - box_size
                                   - margin_end;
        else at = (int64_t) span_start + margin_start;
    }
    return layout_clamp_coordinate(at);
}

/* `left`..`bottom` are the used insets (percentages and calc() resolved
   against the inset-modified containing block). */
void layout_anchor_adjust_positioned_axes(
    const LayoutAnchorActive *t, const ComputedStyle *style,
    int cb_x, int cb_y, int cb_w, int cb_h, int outer_w, int border_h,
    int left, int right, int top, int bottom, int *target_x, int *target_y)
{
    if (t->align_x != 0 && !style->margin_left_auto
        && !style->margin_right_auto) {
        int inset_left = style->has_left ? left : 0;
        int inset_right = style->has_right ? right : 0;
        int span_x = layout_add_coordinate(cb_x, inset_left);
        int span_w = layout_clamp_coordinate(
            (int64_t) cb_w - inset_left - inset_right);
        if (t->area_mode || (!style->has_left && !style->has_right)
            || t->align_x == 4u) {
            *target_x = anchor_align_in_span(
                span_x, span_w, outer_w,
                style->margin.left, style->margin.right, t->align_x,
                t->has_anchor_rect, t->anchor_x, t->anchor_w);
        }
    }
    if (t->align_y != 0 && !style->margin_top_auto
        && !style->margin_bottom_auto) {
        int inset_top = style->has_top ? top : 0;
        int inset_bottom = style->has_bottom ? bottom : 0;
        int span_y = layout_add_coordinate(cb_y, inset_top);
        int span_h = layout_clamp_coordinate(
            (int64_t) cb_h - inset_top - inset_bottom);
        if (t->area_mode || (!style->has_top && !style->has_bottom)
            || t->align_y == 4u) {
            *target_y = anchor_align_in_span(
                span_y, span_h, border_h,
                style->margin.top, style->margin.bottom, t->align_y,
                t->has_anchor_rect, t->anchor_y, t->anchor_h);
        }
    }
}

/* Checks whether `node` declares `anchor-scope` covering `name_hash`.
   Without a rule declaring it (`rules`), only a style attribute that
   names it can, so the others are skipped without a cascade. */
static bool node_scopes_anchor_name(const Stylesheet *sheet,
                                    lxb_dom_node_t *node, uint32_t name_hash,
                                    bool rules)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    if (!rules) {
        size_t length = 0;
        const char *style = document_attribute(node, "style", &length);
        size_t at = 0;
        while (style != NULL && at + 12u <= length
               && strncasecmp(style + at, "anchor-scope", 12u) != 0) at++;
        if (style == NULL || at + 12u > length) return false;
    }
    char buf[192];
    if (!node_retained_anchor_prop(sheet, node, "anchor-scope", 12,
                                   buf, sizeof(buf))) {
        return false;
    }
    const char *text = buf;
    size_t len = strlen(buf);
    if (anchor_span_ci(text, len, "none")) return false;
    if (anchor_span_ci(text, len, "all")) return true;
    size_t at = 0;
    while (at < len) {
        size_t start = at;
        while (at < len && text[at] != ',') at++;
        const char *item = text + start;
        size_t item_len = at - start;
        anchor_trim(&item, &item_len);
        if (anchor_is_dashed_ident(item, item_len)
            && style_anchor_ident_hash(item, item_len) == name_hash) {
            return true;
        }
        if (at < len) at++;
    }
    return false;
}

static lxb_dom_node_t *nearest_anchor_scope(const Stylesheet *sheet,
                                            lxb_dom_node_t *node,
                                            uint32_t name_hash, bool rules)
{
    for (lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
        if (node_scopes_anchor_name(sheet, at, name_hash, rules)) return at;
    }
    return NULL;
}

/* Computes the anchor's border-box rect adjusted for scroll containers that
   lie between the anchor and the target's containing block. */
static bool anchor_rect_from_node(const LayoutContext *context,
                                  lxb_dom_node_t *anchor_node,
                                  const lxb_dom_node_t *cb_node,
                                  bool fixed_subtree,
                                  AnchorRect *out)
{
    if (anchor_node == NULL || out == NULL) return false;
    const LayoutNodeBox *box = layout_box_for_node(context->layout, anchor_node);
    if (box == NULL) return false;
    int x = box->x;
    int y = box->y;
    for (lxb_dom_node_t *anc = document_flat_parent(anchor_node);
         anc != NULL && anc != cb_node; anc = document_flat_parent(anc)) {
        if (anc->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        const LayoutNodeBox *anc_box = layout_box_for_node(context->layout, anc);
        if (anc_box != NULL) {
            x -= anc_box->scroll_x;
            y -= anc_box->scroll_y;
        }
    }
    bool in_fixed = fixed_subtree;
    if (context->layout->fixed_count != 0
        && box->command_start < box->command_end) {
        for (size_t i = 0; i < context->layout->fixed_count; i++) {
            const FixedRange *fr = &context->layout->fixed_ranges[i];
            if (box->command_start >= fr->command_start
                && box->command_start < fr->command_end) {
                in_fixed = true;
                int vp_h = context->layout->viewport.css_height > 0
                    ? context->layout->viewport.css_height : 272;
                int pinned_y = fr->from_bottom
                    ? vp_h - fr->height - fr->inset : fr->inset;
                y += pinned_y - fr->origin_y;
                break;
            }
        }
    }
    *out = (AnchorRect) {
        .x = x,
        .y = y,
        .w = box->width,
        .h = box->height,
        .fixed_subtree = in_fixed,
        .node = anchor_node
    };
    return true;
}

/* HTML popover implicit anchor: finds an element with popovertarget="<id>" or
   commandfor="<id>" matching `target_node`'s id. */
static lxb_dom_node_t *find_popover_invoker(const LayoutContext *context,
                                            lxb_dom_node_t *target_node)
{
    if (context == NULL || context->document == NULL || target_node == NULL
        || target_node->type != LXB_DOM_NODE_TYPE_ELEMENT) return NULL;
    if (document_attribute(target_node, "popover", NULL) == NULL) return NULL;
    size_t id_len = 0;
    const char *id = document_attribute(target_node, "id", &id_len);
    if (id == NULL || id_len == 0) return NULL;
    lxb_dom_node_t *root = lxb_dom_interface_node(context->document->html);
    if (root == NULL) return NULL;
    lxb_dom_node_t *cur = root;
    size_t visited = 0;
    while (cur != NULL && visited++ < LAYOUT_ANCHOR_POPOVER_SCAN_LIMIT) {
        if (cur->type == LXB_DOM_NODE_TYPE_ELEMENT && cur != target_node) {
            size_t attr_len = 0;
            const char *ref = document_attribute(cur, "popovertarget",
                                                 &attr_len);
            if (ref == NULL) {
                ref = document_attribute(cur, "commandfor", &attr_len);
            }
            if (ref != NULL && attr_len == id_len
                && memcmp(ref, id, id_len) == 0) {
                return cur;
            }
        }
        if (cur->first_child != NULL) {
            cur = cur->first_child;
        } else {
            while (cur != NULL && cur != root && cur->next == NULL) {
                cur = cur->parent;
            }
            if (cur == NULL || cur == root) break;
            cur = cur->next;
        }
    }
    return NULL;
}

/* The acceptable anchor named `name_hash` for `target_node` (CSS Anchor
   Positioning 1, "acceptable anchor element"): inside the target's
   containing block unless that is the initial containing block or the
   viewport, not inside the target, in the same anchor-scope, and of those
   the last in tree order. Entries are registered in post-order, so the
   last in tree order is the first found scanning backwards, unless one of
   its descendants (registered before it) also qualifies. */
static bool anchor_lookup(const LayoutContext *context,
                          lxb_dom_node_t *target_node,
                          const lxb_dom_node_t *cb_node,
                          uint32_t name_hash, bool generated, AnchorRect *out)
{
    if (name_hash == 0) {
        if (generated) return false;
        lxb_dom_node_t *invoker = find_popover_invoker(context, target_node);
        if (invoker == NULL) return false;
        return anchor_rect_from_node(context, invoker, cb_node, false, out);
    }
    if (context->anchors == NULL) return false;
    const LayoutAnchorTable *table = context->anchors;
    bool rules = table->scope_rules;
    lxb_dom_node_t *target_scope = nearest_anchor_scope(
        context->sheet, generated ? target_node : target_node->parent,
        name_hash, rules);
    const LayoutAnchorEntry *best = NULL;
    for (size_t i = table->entry_count; i != 0; i--) {
        const LayoutAnchorEntry *entry = &table->entries[i - 1u];
        if (entry->name_hash != name_hash) continue;
        if (best != NULL && !document_node_within(entry->node, best->node))
            continue;
        if (!generated && document_node_within(entry->node, target_node))
            continue;
        if (cb_node != NULL && !document_node_within(entry->node, cb_node))
            continue;
        lxb_dom_node_t *entry_scope = nearest_anchor_scope(
            context->sheet, entry->node, name_hash, rules);
        /* An anchor scoped to an ancestor is visible only inside that
           scope, and not past a nearer re-scope of the target. */
        if (entry_scope != target_scope
            && ((entry_scope != NULL
                 && !document_node_within(target_node, entry_scope))
                || target_scope != NULL)) continue;
        if (layout_box_for_node(context->layout, entry->node) == NULL)
            continue;
        best = entry;
    }
    return best != NULL && anchor_rect_from_node(
        context, best->node, cb_node, best->fixed_subtree, out);
}

static bool layout_anchor_find(const LayoutContext *context,
                               AnchorFindCache *cache,
                               lxb_dom_node_t *target_node,
                               const lxb_dom_node_t *cb_node,
                               uint32_t name_hash, AnchorRect *out)
{
    if (context == NULL || target_node == NULL || out == NULL) return false;
    for (size_t i = 0; cache != NULL && i < cache->count; i++) {
        if (cache->hash[i] != name_hash) continue;
        if (cache->found[i]) *out = cache->rect[i];
        return cache->found[i];
    }
    bool found = anchor_lookup(context, target_node, cb_node, name_hash,
                               cache != NULL && cache->generated, out);
    if (cache != NULL && cache->count < LAYOUT_ANCHOR_FIND_CACHE) {
        cache->hash[cache->count] = name_hash;
        cache->found[cache->count] = found;
        if (found) cache->rect[cache->count] = *out;
        cache->count++;
    }
    return found;
}

/* Parses a single position-area keyword into axis + track range.
   Returns: 1 = X/horizontal, 2 = Y/vertical, 3 = neutral (center/span-all),
   4 = ambiguous logical (start/end/span-start/span-end), 0 = invalid. */
static unsigned parse_area_token(const char *t, size_t n, bool rtl,
                                 uint8_t *tmin, uint8_t *tmax, uint8_t *align)
{
    if (anchor_span_ci(t, n, "center")) {
        *tmin = 1; *tmax = 1; *align = 2;
        return 3u;
    }
    if (anchor_span_ci(t, n, "span-all")) {
        *tmin = 0; *tmax = 2; *align = 4;
        return 3u;
    }
    /* Horizontal physical / x-* / inline-* (horizontal-tb) */
    if (anchor_span_ci(t, n, "left")) {
        *tmin = 0; *tmax = 0; *align = 3; return 1u;
    }
    if (anchor_span_ci(t, n, "right")) {
        *tmin = 2; *tmax = 2; *align = 1; return 1u;
    }
    if (anchor_span_ci(t, n, "span-left")) {
        *tmin = 0; *tmax = 1; *align = 3; return 1u;
    }
    if (anchor_span_ci(t, n, "span-right")) {
        *tmin = 1; *tmax = 2; *align = 1; return 1u;
    }
    if (anchor_span_ci(t, n, "x-start") || anchor_span_ci(t, n, "x-self-start")
        || anchor_span_ci(t, n, "inline-start")
        || anchor_span_ci(t, n, "self-inline-start")) {
        *tmin = rtl ? 2 : 0; *tmax = *tmin; *align = rtl ? 1 : 3; return 1u;
    }
    if (anchor_span_ci(t, n, "x-end") || anchor_span_ci(t, n, "x-self-end")
        || anchor_span_ci(t, n, "inline-end")
        || anchor_span_ci(t, n, "self-inline-end")) {
        *tmin = rtl ? 0 : 2; *tmax = *tmin; *align = rtl ? 3 : 1; return 1u;
    }
    if (anchor_span_ci(t, n, "span-x-start")
        || anchor_span_ci(t, n, "span-x-self-start")
        || anchor_span_ci(t, n, "span-inline-start")
        || anchor_span_ci(t, n, "span-self-inline-start")) {
        *tmin = rtl ? 1 : 0; *tmax = rtl ? 2 : 1; *align = rtl ? 1 : 3;
        return 1u;
    }
    if (anchor_span_ci(t, n, "span-x-end")
        || anchor_span_ci(t, n, "span-x-self-end")
        || anchor_span_ci(t, n, "span-inline-end")
        || anchor_span_ci(t, n, "span-self-inline-end")) {
        *tmin = rtl ? 0 : 1; *tmax = rtl ? 1 : 2; *align = rtl ? 3 : 1;
        return 1u;
    }
    /* Vertical physical / y-* / block-* (horizontal-tb) */
    if (anchor_span_ci(t, n, "top") || anchor_span_ci(t, n, "y-start")
        || anchor_span_ci(t, n, "y-self-start")
        || anchor_span_ci(t, n, "block-start")
        || anchor_span_ci(t, n, "self-block-start")) {
        *tmin = 0; *tmax = 0; *align = 3; return 2u;
    }
    if (anchor_span_ci(t, n, "bottom") || anchor_span_ci(t, n, "y-end")
        || anchor_span_ci(t, n, "y-self-end")
        || anchor_span_ci(t, n, "block-end")
        || anchor_span_ci(t, n, "self-block-end")) {
        *tmin = 2; *tmax = 2; *align = 1; return 2u;
    }
    if (anchor_span_ci(t, n, "span-top") || anchor_span_ci(t, n, "span-y-start")
        || anchor_span_ci(t, n, "span-y-self-start")
        || anchor_span_ci(t, n, "span-block-start")
        || anchor_span_ci(t, n, "span-self-block-start")) {
        *tmin = 0; *tmax = 1; *align = 3; return 2u;
    }
    if (anchor_span_ci(t, n, "span-bottom") || anchor_span_ci(t, n, "span-y-end")
        || anchor_span_ci(t, n, "span-y-self-end")
        || anchor_span_ci(t, n, "span-block-end")
        || anchor_span_ci(t, n, "span-self-block-end")) {
        *tmin = 1; *tmax = 2; *align = 1; return 2u;
    }
    /* Ambiguous logical (1st = block/Y, 2nd = inline/X) */
    if (anchor_span_ci(t, n, "start") || anchor_span_ci(t, n, "self-start")) {
        *tmin = 0; *tmax = 0; *align = 3; return 4u;
    }
    if (anchor_span_ci(t, n, "end") || anchor_span_ci(t, n, "self-end")) {
        *tmin = 2; *tmax = 2; *align = 1; return 4u;
    }
    if (anchor_span_ci(t, n, "span-start")
        || anchor_span_ci(t, n, "span-self-start")) {
        *tmin = 0; *tmax = 1; *align = 3; return 4u;
    }
    if (anchor_span_ci(t, n, "span-end")
        || anchor_span_ci(t, n, "span-self-end")) {
        *tmin = 1; *tmax = 2; *align = 1; return 4u;
    }
    return 0u;
}

static TILEFINCH_OUT_OF_LINE bool parse_position_area(const char *text, size_t len, bool rtl,
                                PositionAreaSpec *out)
{
    *out = (PositionAreaSpec) {0};
    anchor_trim(&text, &len);
    if (len == 0 || anchor_span_ci(text, len, "none")) return false;
    const char *toks[2];
    size_t tlens[2];
    size_t count = 0;
    size_t at = 0;
    while (at < len) {
        while (at < len && isspace((unsigned char) text[at])) at++;
        if (at >= len) break;
        size_t s = at;
        while (at < len && !isspace((unsigned char) text[at])) at++;
        if (count >= 2u) return false;
        toks[count] = text + s;
        tlens[count] = at - s;
        count++;
    }
    if (count == 0) return false;
    uint8_t min0 = 0, max0 = 2, al0 = 4;
    unsigned k0 = parse_area_token(toks[0], tlens[0], rtl, &min0, &max0, &al0);
    if (k0 == 0) return false;
    out->active = true;
    out->col_min = 0; out->col_max = 2; out->align_x = 4;
    out->row_min = 0; out->row_max = 2; out->align_y = 4;
    if (count == 1u) {
        if (k0 == 1u) {
            out->col_min = min0; out->col_max = max0; out->align_x = al0;
        } else if (k0 == 2u) {
            out->row_min = min0; out->row_max = max0; out->align_y = al0;
        } else if (k0 == 3u) {
            out->col_min = min0; out->col_max = max0; out->align_x = al0;
            out->row_min = min0; out->row_max = max0; out->align_y = al0;
        } else {
            /* Single ambiguous logical token applies to both block and inline. */
            out->row_min = min0; out->row_max = max0; out->align_y = al0;
            if (rtl) {
                out->col_min = (uint8_t) (2u - max0);
                out->col_max = (uint8_t) (2u - min0);
                out->align_x = al0 == 3u ? 1u : (al0 == 1u ? 3u : al0);
            } else {
                out->col_min = min0; out->col_max = max0; out->align_x = al0;
            }
        }
        return true;
    }
    uint8_t min1 = 0, max1 = 2, al1 = 4;
    unsigned k1 = parse_area_token(toks[1], tlens[1], rtl, &min1, &max1, &al1);
    if (k1 == 0) return false;
    if ((k0 == 1u && k1 == 1u) || (k0 == 2u && k1 == 2u)) return false;
    if (k0 == 1u || k1 == 2u) {
        out->col_min = min0; out->col_max = max0; out->align_x = al0;
        out->row_min = min1; out->row_max = max1; out->align_y = al1;
    } else if (k0 == 2u || k1 == 1u) {
        out->row_min = min0; out->row_max = max0; out->align_y = al0;
        out->col_min = min1; out->col_max = max1; out->align_x = al1;
    } else {
        /* First is block (Y), second is inline (X). */
        out->row_min = min0; out->row_max = max0; out->align_y = al0;
        if (k1 == 4u && rtl) {
            out->col_min = (uint8_t) (2u - max1);
            out->col_max = (uint8_t) (2u - min1);
            out->align_x = al1 == 3u ? 1u : (al1 == 1u ? 3u : al1);
        } else {
            out->col_min = min1; out->col_max = max1; out->align_x = al1;
        }
    }
    return true;
}

static void position_area_apply_tactics(PositionAreaSpec *area, uint8_t tactics)
{
    if (!area->active || tactics == 0) return;
    if ((tactics & 1u) != 0) { /* flip-block (vertical) */
        uint8_t old_min = area->row_min;
        area->row_min = (uint8_t) (2u - area->row_max);
        area->row_max = (uint8_t) (2u - old_min);
        if (area->align_y == 1u) area->align_y = 3u;
        else if (area->align_y == 3u) area->align_y = 1u;
    }
    if ((tactics & 2u) != 0) { /* flip-inline (horizontal) */
        uint8_t old_min = area->col_min;
        area->col_min = (uint8_t) (2u - area->col_max);
        area->col_max = (uint8_t) (2u - old_min);
        if (area->align_x == 1u) area->align_x = 3u;
        else if (area->align_x == 3u) area->align_x = 1u;
    }
    if ((tactics & 4u) != 0) { /* flip-start (swap axes) */
        uint8_t tmp = area->col_min; area->col_min = area->row_min; area->row_min = tmp;
        tmp = area->col_max; area->col_max = area->row_max; area->row_max = tmp;
        tmp = area->align_x; area->align_x = area->align_y; area->align_y = tmp;
    }
}

static void position_area_imcb(const PositionAreaSpec *area,
                               const AnchorRect *anchor,
                               int cb_x, int cb_y, int cb_w, int cb_h,
                               int *out_x, int *out_y, int *out_w, int *out_h)
{
    int col_lines[4] = {
        cb_x,
        anchor->x,
        anchor->x + anchor->w,
        cb_x + cb_w
    };
    int row_lines[4] = {
        cb_y,
        anchor->y,
        anchor->y + anchor->h,
        cb_y + cb_h
    };
    /* Clamp inner grid lines to CB edges per CSS Anchor Positioning §3.2. */
    if (col_lines[1] < col_lines[0]) col_lines[1] = col_lines[0];
    if (col_lines[1] > col_lines[3]) col_lines[1] = col_lines[3];
    if (col_lines[2] < col_lines[1]) col_lines[2] = col_lines[1];
    if (col_lines[2] > col_lines[3]) col_lines[2] = col_lines[3];
    if (row_lines[1] < row_lines[0]) row_lines[1] = row_lines[0];
    if (row_lines[1] > row_lines[3]) row_lines[1] = row_lines[3];
    if (row_lines[2] < row_lines[1]) row_lines[2] = row_lines[1];
    if (row_lines[2] > row_lines[3]) row_lines[2] = row_lines[3];
    *out_x = col_lines[area->col_min];
    *out_w = col_lines[area->col_max + 1u] - *out_x;
    *out_y = row_lines[area->row_min];
    *out_h = row_lines[area->row_max + 1u] - *out_y;
    if (*out_w < 0) *out_w = 0;
    if (*out_h < 0) *out_h = 0;
}

/* anchor(<percentage>) mirrored by a flip: 100% - p, saturated (a
   hostile percentage near INT32_MIN must not wrap). */
static int32_t anchor_flip_percent(int32_t percent_q16)
{
    int64_t flipped = 100 * STYLE_MATH_Q16 - (int64_t) percent_q16;
    if (flipped > INT32_MAX) return INT32_MAX;
    if (flipped < INT32_MIN) return INT32_MIN;
    return (int32_t) flipped;
}

static bool anchor_eval_callback(void *opaque, bool is_size,
                                 uint8_t anchor_name_id,
                                 uint8_t side_or_size,
                                 int32_t percent_q16,
                                 int64_t *pixels_q8)
{
    AnchorEvalContext *eval = opaque;
    AnchorRect rect = {0};
    if (anchor_name_id == 0) {
        if (!eval->has_default_anchor) return false;
        rect = eval->default_anchor;
    } else {
        uint32_t hash = stylesheet_anchor_name_hash(eval->context->sheet,
                                                    anchor_name_id);
        if (hash == 0
            || !layout_anchor_find(eval->context, eval->cache,
                                   eval->target_node, eval->cb_node, hash,
                                   &rect)) {
            return false;
        }
    }
    if (is_size) {
        int dim = 0;
        switch ((StyleAnchorSizeKind) side_or_size) {
        case STYLE_ANCHOR_SIZE_WIDTH:
        case STYLE_ANCHOR_SIZE_INLINE:
        case STYLE_ANCHOR_SIZE_SELF_INLINE:
            dim = (eval->flip_tactics & 4u) != 0 ? rect.h : rect.w;
            break;
        case STYLE_ANCHOR_SIZE_HEIGHT:
        case STYLE_ANCHOR_SIZE_BLOCK:
        case STYLE_ANCHOR_SIZE_SELF_BLOCK:
            dim = (eval->flip_tactics & 4u) != 0 ? rect.w : rect.h;
            break;
        case STYLE_ANCHOR_SIZE_AUTO:
        default:
            dim = (eval->edge == ANCHOR_EDGE_WIDTH
                   || eval->edge == ANCHOR_EDGE_LEFT
                   || eval->edge == ANCHOR_EDGE_RIGHT) ? rect.w : rect.h;
            break;
        }
        *pixels_q8 = (int64_t) dim * 256;
        return true;
    }
    bool horiz = eval->edge == ANCHOR_EDGE_LEFT
        || eval->edge == ANCHOR_EDGE_RIGHT;
    if (!horiz && eval->edge != ANCHOR_EDGE_TOP
        && eval->edge != ANCHOR_EDGE_BOTTOM) {
        return false;
    }
    StyleAnchorSide side = (StyleAnchorSide) side_or_size;
    /* Map the side through the same tactics as the declaration that
       holds it: the flips first, on the axis the value was written for
       (the other one when flip-start moved it), then flip-start. */
    bool written_horiz = (eval->flip_tactics & 4u) != 0 ? !horiz : horiz;
    if (!written_horiz && (eval->flip_tactics & 1u) != 0) {
        if (side == STYLE_ANCHOR_SIDE_TOP) side = STYLE_ANCHOR_SIDE_BOTTOM;
        else if (side == STYLE_ANCHOR_SIDE_BOTTOM) side = STYLE_ANCHOR_SIDE_TOP;
        else if (side == STYLE_ANCHOR_SIDE_START) side = STYLE_ANCHOR_SIDE_END;
        else if (side == STYLE_ANCHOR_SIDE_END) side = STYLE_ANCHOR_SIDE_START;
        else if (side == STYLE_ANCHOR_SIDE_PERCENT)
            percent_q16 = anchor_flip_percent(percent_q16);
    }
    if (written_horiz && (eval->flip_tactics & 2u) != 0) {
        if (side == STYLE_ANCHOR_SIDE_LEFT) side = STYLE_ANCHOR_SIDE_RIGHT;
        else if (side == STYLE_ANCHOR_SIDE_RIGHT) side = STYLE_ANCHOR_SIDE_LEFT;
        else if (side == STYLE_ANCHOR_SIDE_START) side = STYLE_ANCHOR_SIDE_END;
        else if (side == STYLE_ANCHOR_SIDE_END) side = STYLE_ANCHOR_SIDE_START;
        else if (side == STYLE_ANCHOR_SIDE_PERCENT)
            percent_q16 = anchor_flip_percent(percent_q16);
    }
    if ((eval->flip_tactics & 4u) != 0) {
        if (side == STYLE_ANCHOR_SIDE_TOP) side = STYLE_ANCHOR_SIDE_LEFT;
        else if (side == STYLE_ANCHOR_SIDE_LEFT) side = STYLE_ANCHOR_SIDE_TOP;
        else if (side == STYLE_ANCHOR_SIDE_BOTTOM) side = STYLE_ANCHOR_SIDE_RIGHT;
        else if (side == STYLE_ANCHOR_SIDE_RIGHT) side = STYLE_ANCHOR_SIDE_BOTTOM;
    }
    int64_t anchor_coord_q8 = 0;
    if (horiz) {
        int64_t left_q8 = (int64_t) rect.x * 256;
        int64_t right_q8 = (int64_t) (rect.x + rect.w) * 256;
        switch (side) {
        case STYLE_ANCHOR_SIDE_LEFT:
            anchor_coord_q8 = left_q8; break;
        case STYLE_ANCHOR_SIDE_RIGHT:
            anchor_coord_q8 = right_q8; break;
        case STYLE_ANCHOR_SIDE_INSIDE:
            anchor_coord_q8 = eval->edge == ANCHOR_EDGE_LEFT
                ? left_q8 : right_q8;
            break;
        case STYLE_ANCHOR_SIDE_OUTSIDE:
            anchor_coord_q8 = eval->edge == ANCHOR_EDGE_LEFT
                ? right_q8 : left_q8;
            break;
        case STYLE_ANCHOR_SIDE_START:
        case STYLE_ANCHOR_SIDE_SELF_START:
            anchor_coord_q8 = eval->rtl ? right_q8 : left_q8; break;
        case STYLE_ANCHOR_SIDE_END:
        case STYLE_ANCHOR_SIDE_SELF_END:
            anchor_coord_q8 = eval->rtl ? left_q8 : right_q8; break;
        case STYLE_ANCHOR_SIDE_CENTER:
            anchor_coord_q8 = (left_q8 + right_q8) / 2; break;
        case STYLE_ANCHOR_SIDE_PERCENT: {
            int64_t start = eval->rtl ? right_q8 : left_q8;
            int64_t end = eval->rtl ? left_q8 : right_q8;
            anchor_coord_q8 = start
                + (end - start) * percent_q16 / (100 * STYLE_MATH_Q16);
            break;
        }
        default:
            return false; /* top/bottom invalid on horizontal inset */
        }
        if (eval->edge == ANCHOR_EDGE_LEFT) {
            *pixels_q8 = anchor_coord_q8 - (int64_t) eval->imcb_x * 256;
        } else {
            *pixels_q8 = (int64_t) (eval->imcb_x + eval->imcb_w) * 256
                         - anchor_coord_q8;
        }
        return true;
    }
    int64_t top_q8 = (int64_t) rect.y * 256;
    int64_t bottom_q8 = (int64_t) (rect.y + rect.h) * 256;
    switch (side) {
    case STYLE_ANCHOR_SIDE_TOP:
    case STYLE_ANCHOR_SIDE_START:
    case STYLE_ANCHOR_SIDE_SELF_START:
        anchor_coord_q8 = top_q8; break;
    case STYLE_ANCHOR_SIDE_BOTTOM:
    case STYLE_ANCHOR_SIDE_END:
    case STYLE_ANCHOR_SIDE_SELF_END:
        anchor_coord_q8 = bottom_q8; break;
    case STYLE_ANCHOR_SIDE_INSIDE:
        anchor_coord_q8 = eval->edge == ANCHOR_EDGE_TOP
            ? top_q8 : bottom_q8;
        break;
    case STYLE_ANCHOR_SIDE_OUTSIDE:
        anchor_coord_q8 = eval->edge == ANCHOR_EDGE_TOP
            ? bottom_q8 : top_q8;
        break;
    case STYLE_ANCHOR_SIDE_CENTER:
        anchor_coord_q8 = (top_q8 + bottom_q8) / 2; break;
    case STYLE_ANCHOR_SIDE_PERCENT:
        anchor_coord_q8 = top_q8
            + (bottom_q8 - top_q8) * percent_q16 / (100 * STYLE_MATH_Q16);
        break;
    default:
        return false; /* left/right invalid on vertical inset */
    }
    if (eval->edge == ANCHOR_EDGE_TOP) {
        *pixels_q8 = anchor_coord_q8 - (int64_t) eval->imcb_y * 256;
    } else {
        *pixels_q8 = (int64_t) (eval->imcb_y + eval->imcb_h) * 256
                     - anchor_coord_q8;
    }
    return true;
}

static void style_apply_flip_tactics(ComputedStyle *style, uint8_t tactics)
{
    if (tactics == 0) return;
    if ((tactics & 1u) != 0) { /* flip-block */
        bool ht = style->has_top; style->has_top = style->has_bottom;
        style->has_bottom = ht;
        StyleLength tv = style->top; style->top = style->bottom;
        style->bottom = tv;
        uint8_t m = style->inset_percent_mask;
        uint8_t tp = (m & STYLE_INSET_TOP_PERCENT) != 0 ? STYLE_INSET_BOTTOM_PERCENT : 0;
        uint8_t bp = (m & STYLE_INSET_BOTTOM_PERCENT) != 0 ? STYLE_INSET_TOP_PERCENT : 0;
        style->inset_percent_mask = (uint8_t) (
            (m & ~(STYLE_INSET_TOP_PERCENT | STYLE_INSET_BOTTOM_PERCENT)) | tp | bp);
        StyleLength mt = style->margin.top; style->margin.top = style->margin.bottom;
        style->margin.bottom = mt;
        bool mta = style->margin_top_auto; style->margin_top_auto = style->margin_bottom_auto;
        style->margin_bottom_auto = mta;
        bool mtp = style->margin_top_percent;
        style->margin_top_percent = style->margin_bottom_percent;
        style->margin_bottom_percent = mtp;
        if (style->align_self == ALIGN_SELF_START) style->align_self = ALIGN_SELF_END;
        else if (style->align_self == ALIGN_SELF_END) style->align_self = ALIGN_SELF_START;
    }
    if ((tactics & 2u) != 0) { /* flip-inline */
        bool hl = style->has_left; style->has_left = style->has_right;
        style->has_right = hl;
        StyleLength lv = style->left; style->left = style->right;
        style->right = lv;
        uint8_t m = style->inset_percent_mask;
        uint8_t lp = (m & STYLE_INSET_LEFT_PERCENT) != 0 ? STYLE_INSET_RIGHT_PERCENT : 0;
        uint8_t rp = (m & STYLE_INSET_RIGHT_PERCENT) != 0 ? STYLE_INSET_LEFT_PERCENT : 0;
        style->inset_percent_mask = (uint8_t) (
            (m & ~(STYLE_INSET_LEFT_PERCENT | STYLE_INSET_RIGHT_PERCENT)) | lp | rp);
        StyleLength ml = style->margin.left; style->margin.left = style->margin.right;
        style->margin.right = ml;
        bool mla = style->margin_left_auto; style->margin_left_auto = style->margin_right_auto;
        style->margin_right_auto = mla;
        bool mlp = style->margin_left_percent;
        style->margin_left_percent = style->margin_right_percent;
        style->margin_right_percent = mlp;
        AlignSelf js = computed_style_justify_self(style);
        if (js == ALIGN_SELF_START) computed_style_set_justify_self(style, ALIGN_SELF_END);
        else if (js == ALIGN_SELF_END) computed_style_set_justify_self(style, ALIGN_SELF_START);
    }
    if ((tactics & 4u) != 0) { /* flip-start: transpose about the diagonal */
        bool ht = style->has_top; style->has_top = style->has_left; style->has_left = ht;
        bool hb = style->has_bottom; style->has_bottom = style->has_right; style->has_right = hb;
        StyleLength v = style->top; style->top = style->left; style->left = v;
        v = style->bottom; style->bottom = style->right; style->right = v;
        uint8_t m = style->inset_percent_mask;
        style->inset_percent_mask = (uint8_t) (
            ((m & STYLE_INSET_TOP_PERCENT) != 0 ? STYLE_INSET_LEFT_PERCENT : 0)
            | ((m & STYLE_INSET_LEFT_PERCENT) != 0 ? STYLE_INSET_TOP_PERCENT : 0)
            | ((m & STYLE_INSET_BOTTOM_PERCENT) != 0 ? STYLE_INSET_RIGHT_PERCENT : 0)
            | ((m & STYLE_INSET_RIGHT_PERCENT) != 0 ? STYLE_INSET_BOTTOM_PERCENT : 0));
        v = style->margin.top; style->margin.top = style->margin.left;
        style->margin.left = v;
        v = style->margin.bottom; style->margin.bottom = style->margin.right;
        style->margin.right = v;
        bool flag = style->margin_top_auto;
        style->margin_top_auto = style->margin_left_auto;
        style->margin_left_auto = flag;
        flag = style->margin_bottom_auto;
        style->margin_bottom_auto = style->margin_right_auto;
        style->margin_right_auto = flag;
        flag = style->margin_top_percent;
        style->margin_top_percent = style->margin_left_percent;
        style->margin_left_percent = flag;
        flag = style->margin_bottom_percent;
        style->margin_bottom_percent = style->margin_right_percent;
        style->margin_right_percent = flag;
        bool hw = style->has_width; style->has_width = style->has_height; style->has_height = hw;
        v = style->width; style->width = style->height; style->height = v;
        bool wp = style->width_percent; style->width_percent = style->height_percent; style->height_percent = wp;
        v = style->min_width; style->min_width = style->min_height;
        style->min_height = v;
        flag = style->min_width_percent;
        style->min_width_percent = style->min_height_percent;
        style->min_height_percent = flag;
        flag = style->min_width_auto;
        style->min_width_auto = style->min_height_auto;
        style->min_height_auto = flag;
        v = style->max_width; style->max_width = style->max_height;
        style->max_height = v;
        flag = style->max_width_percent;
        style->max_width_percent = style->max_height_percent;
        style->max_height_percent = flag;
        /* Heights carry no calc() offset: a width's offset has nowhere to
           go, and the new widths have none. */
        style->width_offset = 0;
        style->min_width_offset = 0;
        style->max_width_offset = 0;
        AlignSelf block = style->align_self;
        style->align_self = computed_style_justify_self(style);
        computed_style_set_justify_self(style, block);
    }
}

static TILEFINCH_OUT_OF_LINE void anchor_resolve_one_length(
    const Stylesheet *sheet, AnchorEvalContext *eval, AnchorEvalEdge edge,
    int basis, bool *has_flag, int *field, bool *pct_flag,
    uint8_t *inset_mask, uint8_t inset_bit, bool clamp_nonneg, int fallback)
{
    if ((has_flag != NULL && !*has_flag)
        || !style_length_uses_anchor(sheet, *field)) return;
    eval->edge = edge;
    int px = 0;
    if (style_length_resolve_anchor(sheet, *field, basis,
                                    anchor_eval_callback, eval, &px)) {
        *field = (clamp_nonneg && px < 0) ? 0 : px;
    } else {
        if (has_flag != NULL) *has_flag = false;
        *field = fallback;
    }
    if (pct_flag != NULL) *pct_flag = false;
    if (inset_mask != NULL) *inset_mask &= (uint8_t) ~inset_bit;
}

static TILEFINCH_OUT_OF_LINE void anchor_resolve_style_lengths(
    const Stylesheet *sheet, ComputedStyle *style, AnchorEvalContext *eval)
{
    anchor_resolve_one_length(sheet, eval, ANCHOR_EDGE_LEFT, eval->imcb_w,
        &style->has_left, &style->left, NULL, &style->inset_percent_mask,
        STYLE_INSET_LEFT_PERCENT, false, 0);
    anchor_resolve_one_length(sheet, eval, ANCHOR_EDGE_RIGHT, eval->imcb_w,
        &style->has_right, &style->right, NULL, &style->inset_percent_mask,
        STYLE_INSET_RIGHT_PERCENT, false, 0);
    anchor_resolve_one_length(sheet, eval, ANCHOR_EDGE_TOP, eval->imcb_h,
        &style->has_top, &style->top, NULL, &style->inset_percent_mask,
        STYLE_INSET_TOP_PERCENT, false, 0);
    anchor_resolve_one_length(sheet, eval, ANCHOR_EDGE_BOTTOM, eval->imcb_h,
        &style->has_bottom, &style->bottom, NULL, &style->inset_percent_mask,
        STYLE_INSET_BOTTOM_PERCENT, false, 0);
    anchor_resolve_one_length(sheet, eval, ANCHOR_EDGE_WIDTH, eval->imcb_w,
        &style->has_width, &style->width, &style->width_percent,
        NULL, 0, true, 0);
    anchor_resolve_one_length(sheet, eval, ANCHOR_EDGE_HEIGHT, eval->imcb_h,
        &style->has_height, &style->height, &style->height_percent,
        NULL, 0, true, 0);
    anchor_resolve_one_length(sheet, eval, ANCHOR_EDGE_WIDTH, eval->imcb_w,
        NULL, &style->min_width, &style->min_width_percent,
        NULL, 0, true, 0);
    anchor_resolve_one_length(sheet, eval, ANCHOR_EDGE_WIDTH, eval->imcb_w,
        NULL, &style->max_width, &style->max_width_percent,
        NULL, 0, true, STYLE_LENGTH_NONE);
    anchor_resolve_one_length(sheet, eval, ANCHOR_EDGE_HEIGHT, eval->imcb_h,
        NULL, &style->min_height, &style->min_height_percent,
        NULL, 0, true, 0);
    anchor_resolve_one_length(sheet, eval, ANCHOR_EDGE_HEIGHT, eval->imcb_h,
        NULL, &style->max_height, &style->max_height_percent,
        NULL, 0, true, STYLE_LENGTH_NONE);
}

typedef struct {
    bool is_area;
    PositionAreaSpec area;
    uint32_t rule_hash;
    uint8_t tactics;
} AnchorTryOption;

static size_t parse_try_fallbacks(const char *text, size_t len, bool rtl,
                                  AnchorTryOption out[LAYOUT_ANCHOR_TRY_CANDIDATE_LIMIT])
{
    anchor_trim(&text, &len);
    if (len == 0 || anchor_span_ci(text, len, "none")) return 0;
    size_t count = 0;
    size_t at = 0;
    while (at < len && count < LAYOUT_ANCHOR_TRY_CANDIDATE_LIMIT - 1u) {
        size_t start = at;
        while (at < len && text[at] != ',') at++;
        const char *item = text + start;
        size_t item_len = at - start;
        anchor_trim(&item, &item_len);
        if (item_len != 0) {
            AnchorTryOption opt = {0};
            if (parse_position_area(item, item_len, rtl, &opt.area)) {
                opt.is_area = true;
                out[count++] = opt;
            } else {
                size_t p = 0;
                bool ok = true;
                uint8_t written = 0;
                while (p < item_len) {
                    while (p < item_len && isspace((unsigned char) item[p])) p++;
                    if (p >= item_len) break;
                    size_t ts = p;
                    while (p < item_len && !isspace((unsigned char) item[p])) p++;
                    const char *tok = item + ts;
                    size_t tl = p - ts;
                    /* Tactics compose in the order written. They are
                       applied as flips, then flip-start; a flip written
                       after flip-start is the other axis's flip before
                       it, which cancels that flip if it was written
                       before flip-start. */
                    bool start = (opt.tactics & 4u) != 0;
                    uint8_t keyword =
                        anchor_span_ci(tok, tl, "flip-block") ? 1u
                        : anchor_span_ci(tok, tl, "flip-inline") ? 2u
                        : anchor_span_ci(tok, tl, "flip-start") ? 4u : 0u;
                    if (keyword != 0) {
                        if ((written & keyword) != 0) {
                            ok = false; /* each keyword at most once */
                            break;
                        }
                        written |= keyword;
                        opt.tactics ^= keyword == 4u ? 4u
                            : (uint8_t) (start ? keyword ^ 3u : keyword);
                    }
                    else if (anchor_is_dashed_ident(tok, tl) && opt.rule_hash == 0) {
                        opt.rule_hash = style_anchor_ident_hash(tok, tl);
                    } else {
                        ok = false;
                        break;
                    }
                }
                if (ok && (written != 0 || opt.rule_hash != 0)) {
                    out[count++] = opt;
                }
            }
        }
        if (at < len) at++;
    }
    return count;
}

typedef struct {
    LayoutAttemptSnapshot layout;
    size_t anchor_entries;
    size_t anchor_jobs;
} AnchorAttempt;

static void anchor_attempt_begin(const LayoutContext *context,
                                 AnchorAttempt *attempt)
{
    layout_attempt_snapshot(context, &attempt->layout);
    attempt->anchor_entries = context->anchors == NULL
        ? 0 : context->anchors->entry_count;
    attempt->anchor_jobs = context->anchors == NULL
        ? 0 : context->anchors->job_count;
}

/* Discards an overflowing candidate completely: its boxes, their index
   entries and side tables, the anchors it named and the boxes it queued.
   Queued boxes of containing blocks inside it have already run (and are
   discarded with it); the queue before the attempt is untouched. */
static void anchor_attempt_rollback(LayoutContext *context,
                                    const AnchorAttempt *attempt)
{
    layout_attempt_restore(context, &attempt->layout);
    LayoutAnchorTable *table = context->anchors;
    if (table == NULL) return;
    if (table->entry_count > attempt->anchor_entries)
        table->entry_count = attempt->anchor_entries;
    for (size_t i = attempt->anchor_jobs; i < table->job_count; i++) {
        if (table->jobs[i].host != NULL) context->anchor_host_jobs--;
    }
    if (table->job_count > attempt->anchor_jobs)
        table->job_count = attempt->anchor_jobs;
}

bool layout_measure_block(LayoutContext *context, const FlatItem *item,
                          lxb_dom_node_t *container, int x, int y, int width,
                          int containing_height, bool assigned_width,
                          const PositionedBox *positioned_box, int limit,
                          int *height)
{
    /* One level only: a measurement inside a measurement would double the
       work at every nesting level. */
    if (context->measuring || context->preview_truncated || limit <= 0)
        return false;
    LayoutDocument *layout = context->layout;
    struct LayoutPreviewThrough *through = layout->preview_through;
    bool inexact = layout->preview_inexact, moved = layout->preview_moved;
    int moved_top = layout->preview_moved_top;
    int preview_limit = context->preview_y_limit;
    bool preview_through = context->preview_through;
    AnchorAttempt attempt;
    anchor_attempt_begin(context, &attempt);
    layout->preview_through = NULL;
    context->measuring = true;
    context->preview_through = true;
    context->preview_y_limit = layout_add_coordinate(y, limit);
    int bottom = y;
    bool ok = item->anonymous_text
        ? layout_anonymous_text(context, item, container, x, y, width, &bottom)
        : layout_block(context, item->node, &item->parent_style, x, y, width,
                       containing_height, assigned_width, positioned_box,
                       &bottom);
    bool whole = !context->preview_truncated;
    anchor_attempt_rollback(context, &attempt);
    context->measuring = false;
    context->preview_truncated = false;
    context->preview_through = preview_through;
    context->preview_y_limit = preview_limit;
    layout->preview_through = through;
    layout->preview_inexact = inexact;
    layout->preview_moved = moved;
    layout->preview_moved_top = moved_top;
    if (!ok) return false;
    *height = whole ? bottom - y : limit;
    return true;
}

/* Paints nothing and takes no input from the boxes laid out since
   `attempt` began. */
static void anchor_hide_attempt(LayoutContext *context,
                                const AnchorAttempt *attempt)
{
    LayoutDocument *layout = context->layout;
    for (size_t i = attempt->layout.commands; i < layout->count; i++) {
        layout->commands[i].opacity_scale = 0;
        draw_command_set_backdrop_blur(&layout->commands[i], 0u);
    }
    for (size_t i = attempt->layout.links; i < layout->link_count; i++) {
        layout->links[i].width = 0;
        layout->links[i].height = 0;
    }
    for (size_t i = attempt->layout.controls; i < layout->control_count; i++) {
        layout->controls[i].width = 0;
        layout->controls[i].height = 0;
    }
}

/* The next declaration of a @position-try body named `name` or `alias`
   (NULL for none), from *at on. These are retained properties, which the
   declaration parser does not apply to ComputedStyle. */
static bool anchor_try_rule_next(const char *text, size_t length, size_t *at,
                                 const char *name, const char *alias,
                                 const char **value, size_t *value_length)
{
    while (*at < length) {
        size_t start = *at;
        int depth = 0;
        while (*at < length && (text[*at] != ';' || depth > 0)) {
            if (text[*at] == '(') depth++;
            else if (text[*at] == ')' && depth > 0) depth--;
            (*at)++;
        }
        const char *declaration = text + start;
        size_t declaration_length = *at - start;
        if (*at < length) (*at)++;
        const char *colon = memchr(declaration, ':', declaration_length);
        if (colon == NULL) continue;
        const char *found = declaration;
        size_t found_length = (size_t) (colon - declaration);
        *value = colon + 1;
        *value_length = declaration_length - found_length - 1u;
        anchor_trim(&found, &found_length);
        anchor_trim(value, value_length);
        if (anchor_span_ci(found, found_length, name)
            || (alias != NULL && anchor_span_ci(found, found_length, alias)))
            return true;
    }
    return false;
}

/* A @position-try declaration value with its var() references resolved
   against the box the rule is tried on, as the rule's other declarations
   are (stylesheet_position_try_apply). A value without var() is left as
   it is. False when a reference gives no value: the declaration is then
   invalid at computed-value time and its property takes its initial
   value. *substituted says the value held var(). */
static bool anchor_try_rule_value(const Stylesheet *sheet,
                                  lxb_dom_node_t *node, const char **value,
                                  size_t *value_length, char *buffer,
                                  size_t capacity, bool *substituted)
{
    *substituted = false;
    for (size_t i = 0; i + 4u <= *value_length; i++) {
        if (strncasecmp(*value + i, "var(", 4u) == 0) {
            *substituted = true;
            break;
        }
    }
    if (!*substituted) return true;
    if (!style_resolve_value_on_node(sheet, node, *value, *value_length,
                                     buffer, capacity)) return false;
    *value = buffer;
    *value_length = strlen(buffer);
    anchor_trim(value, value_length);
    return true;
}

/* The `position-area` (or legacy `inset-area`) a @position-try rule sets
   on the box. Returns false when the rule leaves it alone. */
static bool anchor_try_rule_area(const Stylesheet *sheet,
                                 lxb_dom_node_t *node, const char *text,
                                 size_t length, bool rtl,
                                 PositionAreaSpec *area)
{
    bool found = false;
    const char *value = NULL;
    size_t value_length = 0;
    for (size_t at = 0; anchor_try_rule_next(text, length, &at,
             "position-area", "inset-area", &value, &value_length);) {
        char resolved[128];
        bool substituted = false;
        bool valid = anchor_try_rule_value(
            sheet, node, &value, &value_length, resolved, sizeof(resolved),
            &substituted);
        PositionAreaSpec parsed;
        if (valid && parse_position_area(value, value_length, rtl, &parsed)) {
            *area = parsed;
            found = true;
        } else if (substituted
                   || anchor_span_ci(value, value_length, "none")) {
            *area = (PositionAreaSpec) {0};
            found = true;
        }
    }
    return found;
}

/* The default anchor a @position-try rule names for the box with
   `position-anchor`: its name's hash, or 0 for `auto` (the implicit
   anchor). Returns false when the rule leaves it alone. */
static bool anchor_try_rule_anchor(const Stylesheet *sheet,
                                   lxb_dom_node_t *node, const char *text,
                                   size_t length, uint32_t *hash)
{
    bool found = false;
    const char *value = NULL;
    size_t value_length = 0;
    for (size_t at = 0; anchor_try_rule_next(text, length, &at,
             "position-anchor", NULL, &value, &value_length);) {
        char resolved[128];
        bool substituted = false;
        bool valid = anchor_try_rule_value(
            sheet, node, &value, &value_length, resolved, sizeof(resolved),
            &substituted);
        if (valid && anchor_is_dashed_ident(value, value_length)) {
            *hash = style_anchor_ident_hash(value, value_length);
            found = true;
        } else if (substituted
                   || anchor_span_ci(value, value_length, "auto")) {
            *hash = 0;
            found = true;
        }
    }
    return found;
}

static uint8_t align_self_to_anchor_align(AlignSelf a)
{
    switch (a) {
    case ALIGN_SELF_START: return 1u;
    case ALIGN_SELF_CENTER: return 2u;
    case ALIGN_SELF_END: return 3u;
    case ALIGN_SELF_ANCHOR_CENTER: return 4u;
    default: return 0u;
    }
}

static bool anchor_is_visible_in_ancestors(const LayoutContext *context,
                                           const AnchorRect *anchor,
                                           const lxb_dom_node_t *cb_node)
{
    if (anchor->node == NULL) return false;
    const LayoutNodeBox *box = layout_box_for_node(context->layout,
                                                   anchor->node);
    if (box == NULL) return false;
    /* Document coordinates, shifted by each scroller passed on the way
       up; the viewport pinning of a fixed subtree moves the anchor and
       its clipping ancestors alike. */
    int64_t ax0 = box->x, ay0 = box->y;
    for (lxb_dom_node_t *anc = document_flat_parent(anchor->node);
         anc != NULL && anc != cb_node; anc = document_flat_parent(anc)) {
        /* Their overflow is the viewport's, which does not hide. */
        if (anc->type != LXB_DOM_NODE_TYPE_ELEMENT
            || document_node_is_tag(anc, LXB_TAG_BODY)
            || document_node_is_tag(anc, LXB_TAG_HTML)) continue;
        const LayoutNodeBox *b = layout_box_for_node(context->layout, anc);
        if (b == NULL) continue;
        ax0 -= b->scroll_x;
        ay0 -= b->scroll_y;
        int64_t ax1 = ax0 + box->width, ay1 = ay0 + box->height;
        if (b->clips_x && (ax1 <= b->x || ax0 >= (int64_t) b->x + b->width))
            return false;
        if (b->clips_y && (ay1 <= b->y || ay0 >= (int64_t) b->y + b->height))
            return false;
    }
    return true;
}


/* The style of `job`'s parent, resolved down the ancestor chain through the
   style cache, and the opacity of the ancestors whose paint ranges the
   queued box is not laid out inside: those below its containing block, or
   all of them for the initial containing block (the root element's
   opacity is not painted by this engine at all). */
static TILEFINCH_OUT_OF_LINE void anchor_job_parent_style(
    LayoutContext *context, const LayoutAnchorJob *job,
    ComputedStyle *parent, unsigned *opacity)
{
    lxb_dom_node_t *chain[LAYOUT_ANCHOR_CHAIN_LIMIT];
    size_t count = 0;
    bool host_in_chain = false;
    for (lxb_dom_node_t *at = document_flat_parent(job->node);
         at != NULL && count < LAYOUT_ANCHOR_CHAIN_LIMIT;
         at = document_flat_parent(at)) {
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (at == job->host) host_in_chain = true;
        chain[count++] = at;
    }
    *parent = layout_initial_root_style();
    bool below_host = job->host == NULL || !host_in_chain;
    unsigned alpha = 255u;
    while (count != 0) {
        lxb_dom_node_t *at = chain[--count];
        ComputedStyle style;
        layout_style_for_node_into(context, at, parent, &style);
        if (below_host && style.opacity < 255
            && !document_node_is_tag(at, LXB_TAG_HTML)) {
            alpha = alpha * style.opacity / 255u;
        }
        if (at == job->host) below_host = true;
        *parent = style;
    }
    *opacity = alpha;
}

/* The position-area and default anchor a try option gives the box: the
   box's own (which *basis holds on entry) unless the option is an area,
   or names a rule that sets them; then the option's flips. One reading
   for position-try-order, which measures the room each option leaves,
   and for the attempt, which places the box in it. Returns the rule the
   option names when it has declarations to apply. */
/* Whether a positioned generated box takes a length from an anchor. */
bool layout_anchor_pseudo_uses(const LayoutContext *context,
                               const ComputedStyle *style)
{
    return context->sheet != NULL && context->sheet->has_anchor_rules
        && style_has_anchor_math(context->sheet, style);
}

/* Gives it the lengths, against the anchors laid out so far. */
TILEFINCH_OUT_OF_LINE void layout_anchor_resolve_pseudo(
    LayoutContext *context, lxb_dom_node_t *node, PseudoElement pseudo,
    const PositionedBox *containing, ComputedStyle *style)
{
    char name[STYLE_RETAINED_VALUE_CAPACITY];
    AnchorFindCache cache = {.generated = true};
    AnchorEvalContext eval = {
        .context = context, .target_node = node, .cb_node = containing->node,
        .cache = &cache, .rtl = containing->direction_rtl,
        .imcb_x = containing->x, .imcb_y = containing->y,
        .imcb_w = containing->width,
        .imcb_h = positioned_box_height_known(containing)
            ? containing->height : 0
    };
    if (style_retained_pseudo_property_value(
            context->sheet, node, pseudo, "position-anchor", 15, name,
            sizeof(name))
        && anchor_is_dashed_ident(name, strlen(name))) {
        eval.default_anchor_hash = style_anchor_ident_hash(name, strlen(name));
        eval.has_default_anchor = layout_anchor_find(
            context, &cache, node, containing->node, eval.default_anchor_hash,
            &eval.default_anchor);
    }
    anchor_resolve_style_lengths(context->sheet, style, &eval);
}

typedef struct {
    PositionAreaSpec area;
    uint32_t hash;
    AnchorRect anchor;
    bool has_anchor;
} AnchorTryBasis;

static const StylePositionTryRule *anchor_try_option_basis(
    LayoutContext *context, AnchorFindCache *cache,
    const LayoutAnchorJob *job, const lxb_dom_node_t *cb_node, bool rtl,
    const AnchorTryOption *option, AnchorTryBasis *basis)
{
    if (option->is_area) {
        basis->area = option->area;
        return NULL;
    }
    const StylePositionTryRule *rule = option->rule_hash == 0 ? NULL
        : stylesheet_position_try_find(context->sheet, option->rule_hash);
    if (rule != NULL && rule->declarations_length == 0) rule = NULL;
    if (rule != NULL) {
        (void) anchor_try_rule_area(
            context->sheet, job->node, rule->declarations,
            rule->declarations_length, rtl, &basis->area);
        uint32_t hash = basis->hash;
        if (anchor_try_rule_anchor(
                context->sheet, job->node, rule->declarations,
                rule->declarations_length, &hash)
            && hash != basis->hash) {
            basis->hash = hash;
            basis->has_anchor = layout_anchor_find(
                context, cache, job->node, cb_node, hash, &basis->anchor);
        }
    }
    position_area_apply_tactics(&basis->area, option->tactics);
    return rule;
}

static TILEFINCH_OUT_OF_LINE bool anchor_run_job(
    LayoutContext *context, const LayoutAnchorJob *job,
    const ComputedStyle *given_parent, const PositionedBox *containing,
    bool deferred, int *overflow_bottom, int *overflow_right)
{
    ComputedStyle parent_style;
    unsigned effect_opacity = 255u;
    if (given_parent != NULL) parent_style = *given_parent;
    else anchor_job_parent_style(context, job, &parent_style, &effect_opacity);
    if (context->cancelled) return false;
    ComputedStyle base_style = {0};
    layout_style_for_node_into(context, job->node, &parent_style, &base_style);
    if (base_style.display == DISPLAY_NONE || base_style.hidden) return true;
    PositionedBox cb = *containing;
    bool fixed_captured = base_style.fixed_position && cb.fixed_node != NULL;
    bool viewport_fixed = base_style.fixed_position && !fixed_captured;
    int viewport_h = context->layout->viewport.css_height > 0
        ? context->layout->viewport.css_height : 272;
    int cb_x = fixed_captured ? cb.fixed_x : (viewport_fixed ? 0 : cb.x);
    int cb_y = fixed_captured ? cb.fixed_y : (viewport_fixed ? 0 : cb.y);
    int cb_w = fixed_captured ? cb.fixed_width
        : (viewport_fixed ? context->layout->width : cb.width);
    int cb_h = fixed_captured
        ? (cb.fixed_height > 0 ? cb.fixed_height : viewport_h)
        : (viewport_fixed ? viewport_h : (cb.height > 0 ? cb.height : viewport_h));
    bool rtl = fixed_captured ? cb.fixed_direction_rtl : cb.direction_rtl;
    const lxb_dom_node_t *cb_node = fixed_captured ? cb.fixed_node
        : (viewport_fixed ? NULL : cb.node);

    /* Clear synthetic [popover]:popover-open UA top:8/right:8 if anchor-positioned
       and not authored. */
    if (document_attribute(job->node, "popover", NULL) != NULL
        && base_style.has_top && base_style.top == 8
        && base_style.has_right && base_style.right == 8
        && (base_style.inset_percent_mask
            & (STYLE_INSET_TOP_PERCENT | STYLE_INSET_RIGHT_PERCENT)) == 0) {
        base_style.has_top = false;
        base_style.top = 0;
        base_style.has_right = false;
        base_style.right = 0;
    }

    AnchorFindCache find_cache = {0};
    /* Read default anchor name (`position-anchor`). */
    uint32_t base_hash = 0;
    char prop_buf[256];
    if (node_retained_anchor_prop(context->sheet, job->node, "position-anchor",
                                  15, prop_buf, sizeof(prop_buf))
        && anchor_is_dashed_ident(prop_buf, strlen(prop_buf))) {
        base_hash = style_anchor_ident_hash(prop_buf, strlen(prop_buf));
    }
    AnchorRect base_anchor = {0};
    bool has_base = layout_anchor_find(context, &find_cache, job->node,
                                          cb_node, base_hash,
                                          &base_anchor);

    /* Read `position-visibility` (initial value anchors-visible). */
    bool vis_anchors_valid = false, vis_anchors_visible = true,
         vis_no_overflow = false;
    if (node_retained_anchor_prop(context->sheet, job->node,
                                  "position-visibility", 19,
                                  prop_buf, sizeof(prop_buf))) {
        vis_anchors_valid = strstr(prop_buf, "anchors-valid") != NULL;
        vis_anchors_visible = strstr(prop_buf, "anchors-visible") != NULL;
        vis_no_overflow = strstr(prop_buf, "no-overflow") != NULL;
    }
    /* A box position-visibility hides is still laid out (with its base
       style when anchors are missing), but "strongly hidden": it paints
       nothing and takes no input, whatever its descendants' visibility. */
    bool strongly_hidden = (vis_anchors_valid && !has_base)
        || (vis_anchors_visible && has_base
            && !anchor_is_visible_in_ancestors(context, &base_anchor,
                                               cb_node));

    /* Read base `position-area`. */
    PositionAreaSpec base_area = {0};
    if (node_retained_anchor_prop(context->sheet, job->node, "position-area", 13,
                                  prop_buf, sizeof(prop_buf))) {
        (void) parse_position_area(prop_buf, strlen(prop_buf), rtl, &base_area);
    }

    /* Read `position-try-fallbacks` / `position-try-order` (the
       `position-try` shorthand is retained as both). */
    AnchorTryOption fallbacks[LAYOUT_ANCHOR_TRY_CANDIDATE_LIMIT];
    size_t fallback_count = 0;
    uint8_t try_order = 0; /* 0=normal, 1=most-width, 2=most-height */
    if (node_retained_anchor_prop(context->sheet, job->node,
                                  "position-try-fallbacks", 22,
                                  prop_buf, sizeof(prop_buf))) {
        fallback_count = parse_try_fallbacks(prop_buf, strlen(prop_buf),
                                             rtl, fallbacks);
    }
    if (strongly_hidden) {
        fallback_count = 0;
        vis_no_overflow = false;
    }
    if (node_retained_anchor_prop(context->sheet, job->node,
                                  "position-try-order", 18,
                                  prop_buf, sizeof(prop_buf))) {
        if (anchor_span_ci(prop_buf, strlen(prop_buf), "most-width")
            || anchor_span_ci(prop_buf, strlen(prop_buf), "most-inline-size"))
            try_order = 1u;
        else if (anchor_span_ci(prop_buf, strlen(prop_buf), "most-height")
                 || anchor_span_ci(prop_buf, strlen(prop_buf), "most-block-size"))
            try_order = 2u;
        else
            try_order = 0u;
    }

    /* Candidate 0 is base style; candidates 1..fallback_count are fallbacks. */
    size_t total_candidates = 1u + fallback_count;
    size_t order_idx[LAYOUT_ANCHOR_TRY_CANDIDATE_LIMIT];
    int order_score[LAYOUT_ANCHOR_TRY_CANDIDATE_LIMIT];
    const AnchorTryBasis base_basis = {
        .area = base_area, .hash = base_hash, .anchor = base_anchor,
        .has_anchor = has_base
    };
    /* Rank with the very same resolved style used for placement. Ordinary
       fallback order needs no measurement pass or per-option style cache. */
    size_t rank_count = try_order && total_candidates > 1u ? total_candidates : 0;

    lxb_dom_node_t *saved_link = context->link_container;
    const LayoutAnchorActive *saved_active = context->anchor_active;
    context->link_container = job->link_container;
    AnchorAttempt attempt;
    anchor_attempt_begin(context, &attempt);
    bool emitted = false;

    for (size_t step = 0; step <= rank_count + total_candidates; step++) {
        bool ranking = step < rank_count;
        size_t pass = ranking ? step : step - rank_count;
        /* The final pass (`pass == total_candidates`) re-emits the base
           style when every candidate overflowed; position-visibility:
           no-overflow then hides it. */
        if (pass == total_candidates && vis_no_overflow) strongly_hidden = true;
        size_t c = pass == total_candidates ? 0
            : (ranking || !rank_count ? pass : order_idx[pass]);
        ComputedStyle cand = base_style;
        AnchorTryBasis basis = base_basis;
        uint8_t tactics = 0;
        if (c > 0) {
            const AnchorTryOption *opt = &fallbacks[c - 1u];
            const StylePositionTryRule *rule = anchor_try_option_basis(
                context, &find_cache, job, cb_node, rtl, opt, &basis);
            if (rule != NULL)
                stylesheet_position_try_apply(context->sheet, rule,
                                              job->node, &cand);
            if (!opt->is_area) {
                tactics = opt->tactics;
                style_apply_flip_tactics(&cand, tactics);
            }
        }
        PositionAreaSpec area = basis.area;
        uint32_t default_hash = basis.hash;
        AnchorRect default_anchor = basis.anchor;
        bool has_default = basis.has_anchor;
        int imcb_x = cb_x, imcb_y = cb_y, imcb_w = cb_w, imcb_h = cb_h;
        bool area_active = area.active && has_default;
        if (area_active) {
            position_area_imcb(&area, &default_anchor, cb_x, cb_y, cb_w, cb_h,
                               &imcb_x, &imcb_y, &imcb_w, &imcb_h);
        }
        AnchorEvalContext eval = {
            .context = context,
            .target_node = job->node,
            .cb_node = cb_node,
            .cache = &find_cache,
            .target_fixed = cand.fixed_position,
            .rtl = rtl,
            .imcb_x = imcb_x,
            .imcb_y = imcb_y,
            .imcb_w = imcb_w,
            .imcb_h = imcb_h,
            .default_anchor_hash = default_hash,
            .has_default_anchor = has_default,
            .default_anchor = default_anchor,
            .edge = ANCHOR_EDGE_TOP,
            .flip_tactics = tactics
        };
        anchor_resolve_style_lengths(context->sheet, &cand, &eval);
        if (ranking) {
            /* Auto edges do not reduce the available span. Resolve explicit
               insets against the candidate's area, including percentages. */
            bool width = try_order == 1u;
            int span = width ? imcb_w : imcb_h;
            int start = (width ? cand.has_left : cand.has_top)
                ? layout_block_resolve_positioned_inset(context->sheet,
                    width ? cand.left : cand.top, cand.inset_percent_mask,
                    width ? STYLE_INSET_LEFT_PERCENT : STYLE_INSET_TOP_PERCENT, span)
                : 0;
            int end = (width ? cand.has_right : cand.has_bottom)
                ? layout_block_resolve_positioned_inset(context->sheet,
                    width ? cand.right : cand.bottom, cand.inset_percent_mask,
                    width ? STYLE_INSET_RIGHT_PERCENT : STYLE_INSET_BOTTOM_PERCENT, span)
                : 0;
            int score = area.active && !has_default ? 0
                : layout_clamp_coordinate((int64_t) span - start - end);
            /* An area has no negative size: overfull options tie. */
            if (score < 0) score = 0;
            /* Stable descending order, preserving author order on ties. */
            size_t j = c;
            while (j > 0 && order_score[j - 1u] < score) {
                order_idx[j] = order_idx[j - 1u];
                order_score[j] = order_score[j - 1u];
                j--;
            }
            order_idx[j] = c;
            order_score[j] = score;
            continue;
        }

        /* Prepare IMCB PositionedBox for layout_block(). */
        PositionedBox cand_cb = cb;
        bool suppress_fixed = viewport_fixed && has_default
            && !default_anchor.fixed_subtree;
        if (fixed_captured) {
            cand_cb.fixed_x = imcb_x;
            cand_cb.fixed_y = imcb_y;
            cand_cb.fixed_width = imcb_w;
            cand_cb.fixed_height = imcb_h;
        } else {
            cand_cb.x = imcb_x;
            cand_cb.y = imcb_y;
            cand_cb.width = imcb_w;
            cand_cb.height = imcb_h;
            cand_cb.height_provisional = false;
        }
        uint8_t align_x = align_self_to_anchor_align(
            computed_style_justify_self(&cand));
        uint8_t align_y = align_self_to_anchor_align(cand.align_self);
        if (area_active) {
            if (align_x == 0) align_x = area.align_x;
            if (align_y == 0) align_y = area.align_y;
        }

        LayoutAnchorActive active = {
            .node = job->node,
            .style = &cand,
            .suppress_fixed = suppress_fixed,
            .has_anchor_rect = has_default,
            .area_mode = area_active,
            .align_x = align_x,
            .align_y = align_y,
            .anchor_x = default_anchor.x,
            .anchor_y = default_anchor.y,
            .anchor_w = default_anchor.w,
            .anchor_h = default_anchor.h,
            .imcb_x = imcb_x,
            .imcb_y = imcb_y,
            .imcb_w = imcb_w,
            .imcb_h = imcb_h
        };
        context->anchor_active = &active;
        /* An axis with both insets auto and no alignment keeps the box's
           static position, which is where it was found in flow. */
        int ignored_bottom = job->y;
        bool ok = layout_block(context, job->node, &parent_style,
                               job->x, job->y, imcb_w, imcb_h, false,
                               &cand_cb, &ignored_bottom);
        context->anchor_active = saved_active;
        if (!ok || context->cancelled) {
            context->link_container = saved_link;
            return false;
        }
        if (pass == total_candidates
            || (total_candidates == 1u && !vis_no_overflow)) {
            emitted = true;
            break;
        }
        /* Check if resulting margin box overflows the containing block. */
        const LayoutNodeBox *placed = layout_box_for_node(context->layout,
                                                          job->node);
        bool fits = true;
        if (placed != NULL) {
            /* A viewport-fixed box that painted keeps its static position
               in the box and is pinned by its fixed range, the last one
               this attempt added: that is where it is. */
            int64_t y = placed->y;
            const LayoutDocument *layout = context->layout;
            const FixedRange *pinned = layout->fixed_count
                    > attempt.layout.fixed
                ? &layout->fixed_ranges[layout->fixed_count - 1u] : NULL;
            if (viewport_fixed && !suppress_fixed && pinned != NULL
                && pinned->command_start == attempt.layout.commands)
                y += (pinned->from_bottom
                    ? (int64_t) viewport_h - pinned->inset - pinned->height
                    : pinned->inset) - pinned->origin_y;
            int64_t bx0 = (int64_t) placed->x - cand.margin.left;
            int64_t by0 = y - cand.margin.top;
            int64_t bx1 = (int64_t) placed->x + placed->width
                          + cand.margin.right;
            int64_t by1 = y + placed->height + cand.margin.bottom;
            if (bx0 < cb_x || by0 < cb_y
                || bx1 > (int64_t) cb_x + cb_w || by1 > (int64_t) cb_y + cb_h) {
                fits = false;
            }
        }
        if (fits) {
            emitted = true;
            break;
        }
        anchor_attempt_rollback(context, &attempt);
    }

    context->link_container = saved_link;
    if (!emitted) return true;
    size_t start = attempt.layout.commands;
    if (strongly_hidden) anchor_hide_attempt(context, &attempt);
    if (deferred) {
        /* Laid out after the paint ranges of the ancestors below its
           containing block closed: give it their opacity and the
           visibility it inherits. */
        if (effect_opacity < 255u) {
            for (size_t i = start; i < context->layout->count; i++) {
                DrawCommand *command = &context->layout->commands[i];
                command->opacity_scale = (uint16_t) (
                    (unsigned) command->opacity_scale * effect_opacity / 255u);
                if (effect_opacity == 0) draw_command_set_backdrop_blur(command, 0u);
            }
        }
        /* Without room to record them the box keeps its layout and loses
           only the effect: under a hidden parent it is hidden outright
           (visible descendants too), and it paints where it was laid out,
           after its containing block's in-flow content. */
        if (!layout_record_visibility_range(
                context, start, attempt.layout.links, attempt.layout.controls,
                parent_style.visibility_hidden)
            && parent_style.visibility_hidden) {
            anchor_hide_attempt(context, &attempt);
        }
        (void) layout_record_deferred_paint(context, job->paint_anchor, start,
                                            context->layout->count,
                                            job->sequence);
        /* The boxes it queued and did not place were held at its end
           (layout_anchor_hold_paint_anchors). Its commands paint at its
           anchor instead: so do theirs, after it. */
        LayoutAnchorTable *table = context->anchors;
        for (size_t i = attempt.anchor_jobs;
             job->paint_anchor < start && i < table->job_count; i++)
            if (table->jobs[i].paint_anchor == context->layout->count)
                table->jobs[i].paint_anchor = job->paint_anchor;
    }
    if (overflow_bottom != NULL && !viewport_fixed) {
        const LayoutNodeBox *placed = layout_box_for_node(context->layout,
                                                          job->node);
        if (placed != NULL) {
            int bottom = layout_add_coordinate(placed->y, placed->height);
            int right = layout_add_coordinate(placed->x, placed->width);
            if (bottom > *overflow_bottom) *overflow_bottom = bottom;
            if (overflow_right != NULL && right > *overflow_right)
                *overflow_right = right;
        }
    }
    return true;
}

/* The box queued last paints before the command `at`. */
void layout_anchor_place_last_job(LayoutContext *context, size_t at)
{
    context->anchors->jobs[context->anchors->job_count - 1u].paint_anchor = at;
}

size_t layout_anchor_job_count(const LayoutContext *context)
{
    return context->anchors == NULL ? 0 : context->anchors->job_count;
}

/* Runs the queued boxes from `first` on that `host` contains (all of them
   for NULL, the end of layout) in queue order, boxes queued meanwhile
   included, and keeps the others in order. A box runs from a copy while
   its slot and the ones before it wait to be overwritten: what it queues
   goes to the end of the table, a containing block inside it finishes
   only boxes queued after it began, and a discarded attempt drops only
   boxes queued during the attempt. */
static bool anchor_run_jobs(LayoutContext *context, const lxb_dom_node_t *host,
                            size_t first, const PositionedBox *host_box,
                            int *bottom, int *right)
{
    LayoutAnchorTable *table = context->anchors;
    size_t kept = first;
    for (size_t at = first; at < table->job_count; at++) {
        LayoutAnchorJob job = table->jobs[at];
        if (host != NULL && job.host != host) {
            table->jobs[kept++] = job;
            continue;
        }
        if (job.host != NULL) context->anchor_host_jobs--;
        PositionedBox cb = host != NULL ? *host_box : job.positioned_box;
        if (host == NULL && job.host != NULL) {
            /* Its containing block did not finish as a block (an inline
               containing block): take the height it ended with. */
            const LayoutNodeBox *box = layout_box_for_node(context->layout,
                                                           job.host);
            int height = box == NULL ? 0
                : (box->client_height > 0 ? box->client_height : box->height);
            if (cb.node == job.host && (cb.height <= 0 || cb.height_provisional)) {
                cb.height = height;
                cb.height_provisional = false;
            }
            if (cb.fixed_node == job.host && cb.fixed_height <= 0)
                cb.fixed_height = height;
        }
        size_t queued = table->job_count;
        size_t start = context->layout->count;
        if (!anchor_run_job(context, &job, NULL, &cb, true, bottom, right))
            return false;
        /* The boxes of this pass queued after it at the command it began
           at come after it in tree order, and nothing was emitted between
           them: they follow its commands, wherever those paint. */
        size_t end = context->layout->count;
        for (size_t next = at + 1u; end != start && next < queued; next++) {
            LayoutAnchorJob *later = &table->jobs[next];
            if ((host == NULL || later->host == host) && !later->held
                && later->paint_anchor == start
                && later->sequence > job.sequence)
                later->paint_anchor = end;
        }
        for (size_t i = 0; end != start && host != NULL
             && i < context->positioned_height_job_count; i++) {
            if (context->positioned_height_jobs[i].containing_node == host
                && context->positioned_height_jobs[i].paint_anchor == start
                && context->positioned_height_jobs[i].sequence > job.sequence)
                context->positioned_height_jobs[i].paint_anchor = end;
        }
    }
    table->job_count = kept;
    return true;
}

bool layout_anchor_finish_host(LayoutContext *context,
                               const lxb_dom_node_t *host,
                               const PositionedBox *box, int padding_height,
                               size_t first)
{
    LayoutAnchorTable *table = context->anchors;
    if (table == NULL || first >= table->job_count
        || (box->node != host && box->fixed_node != host)) return true;
    PositionedBox cb = *box;
    if (padding_height < 0) padding_height = 0;
    if (cb.node == host) {
        cb.height = padding_height;
        cb.height_provisional = false;
    }
    if (cb.fixed_node == host) cb.fixed_height = padding_height;
    cb.float_count = 0;
    return anchor_run_jobs(context, host, first, &cb, NULL, NULL);
}

bool layout_finish_anchor_jobs(LayoutContext *context, int *bottom,
                               int *right)
{
    return context->anchors == NULL
        || anchor_run_jobs(context, NULL, 0, NULL, bottom, right);
}

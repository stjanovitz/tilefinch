/* getComputedStyle(): the registry of computed properties, the per-read
   memo and the ancestor-style ring with its mutation-scoped invalidation
   (js_rt_bridge_computed_style_note_mutation, called from the mutation
   journal), the transition snapshot, value resolution and serialization,
   and HTML innerText, which reads styles through the same ring. Split from
   js_dom_bindings.c; shares the runtime internals through
   js_runtime_internal.h. */
#include "style_internal.h"
#include "style_mutation.h"
#include "style_cache_internal.h"
#include "cache_verify.h"
#include "js_runtime_internal.h"
#include "layout_internal.h"
#include "style_animations.h"
#include "tilefinch/platform.h"
#include "tilefinch_compiler.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static void computed_style_scroll_start_sides(
    const ComputedStyle *style, unsigned *block, unsigned *in_line)
{
    unsigned mode = computed_style_writing_mode(style);
    bool rtl = computed_style_direction_rtl(style);
    *block = mode == STYLE_WRITING_HORIZONTAL_TB ? 0u
        : mode == STYLE_WRITING_VERTICAL_RL ? 1u : 3u;
    *in_line = mode == STYLE_WRITING_HORIZONTAL_TB ? (rtl ? 1u : 3u)
        : (rtl ? 2u : 0u);
}

static bool retained_scroll_box_value(
    const Stylesheet *stylesheet, lxb_dom_node_t *node,
    const ComputedStyle *style,
    const char *name, size_t name_length, char *output, size_t capacity)
{
    size_t base_length = name_length >= 13
        && strncasecmp(name, "scroll-margin", 13) == 0 ? 13u
        : name_length >= 14
          && strncasecmp(name, "scroll-padding", 14) == 0 ? 14u : 0u;
    if (base_length == 0) return false;
    int side = -1;
    if (name_length != base_length) {
        if (name[base_length] != '-') return false;
        static const char *const sides[] = {"top", "right", "bottom", "left"};
        for (size_t i = 0; i < 4; i++) {
            if (strcmp(name + base_length + 1u, sides[i]) == 0) side = (int) i;
        }
        if (side < 0) return false;
    }
    char shorthand[15];
    memcpy(shorthand, name, base_length);
    shorthand[base_length] = '\0';
    unsigned block, in_line;
    computed_style_scroll_start_sides(style, &block, &in_line);
    const char *suffixes[4];
    suffixes[block] = "block-start";
    suffixes[block ^ 2u] = "block-end";
    suffixes[in_line] = "inline-start";
    suffixes[in_line ^ 2u] = "inline-end";
    char alias_names[4][40];
    const char *aliases[4];
    for (size_t i = 0; i < 4; i++) {
        snprintf(alias_names[i], sizeof(alias_names[i]), "%s-%s",
                 shorthand, suffixes[i]);
        aliases[i] = alias_names[i];
    }
    StyleRetainedBoxValues values;
    if (!style_retained_box_values(
            stylesheet, node, shorthand, aliases, &values)) return false;
    if (side >= 0) {
        if ((values.present_mask & (1u << side)) == 0) return false;
        int written = snprintf(output, capacity, "%s", values.values[side]);
        return written >= 0 && (size_t) written < capacity;
    }
    if (values.present_mask != 0x0fu) return false;
    const char *top = values.values[0], *right = values.values[1];
    const char *bottom = values.values[2], *left = values.values[3];
    int written;
    if (strcmp(top, right) == 0 && strcmp(top, bottom) == 0
        && strcmp(top, left) == 0) {
        written = snprintf(output, capacity, "%s", top);
    } else if (strcmp(top, bottom) == 0 && strcmp(right, left) == 0) {
        written = snprintf(output, capacity, "%s %s", top, right);
    } else if (strcmp(right, left) == 0) {
        written = snprintf(
            output, capacity, "%s %s %s", top, right, bottom);
    } else {
        written = snprintf(
            output, capacity, "%s %s %s %s",
            top, right, bottom, left);
    }
    return written >= 0 && (size_t) written < capacity;
}

/* A resolved transform is a matrix, which is what page scripts parse. The
   transition watcher compares these answers, before and after a change, so it
   also gets a percentage as declared: a box may have no size yet. */
static void computed_transform_matrix(const Stylesheet *sheet,
                                      const ComputedStyle *style,
                                      const LayoutNodeBox *box, bool watching,
                                      char *value, size_t capacity)
{
    int used = style_transform_matrix_text(sheet, style, box->width,
                                           box->height, value, capacity);
    if (watching && used > 0 && (size_t) used < capacity
        && (style->transform_x_percent || style->transform_y_percent))
        snprintf(value + used, capacity - (size_t) used, " %d%% %d%%",
                 style->transform_x, style->transform_y);
}


/* The shortest decimal that reads back as `alpha`: two places, else three. */
static double computed_alpha(unsigned alpha)
{
    double places = round(alpha / 2.55) / 100.0;
    return (unsigned) (places * 255.0 + 0.5) == alpha
        ? places : round(alpha / 0.255) / 1000.0;
}

static int serialize_computed_color(char *output, size_t capacity,
                                    uint32_t color, unsigned alpha)
{
    unsigned red = (unsigned) ((color >> 16) & 255u);
    unsigned green = (unsigned) ((color >> 8) & 255u);
    unsigned blue = (unsigned) (color & 255u);
    return alpha == 255
        ? snprintf(output, capacity, "rgb(%u, %u, %u)",
                   red, green, blue)
        : snprintf(output, capacity, "rgba(%u, %u, %u, %.3g)",
                   red, green, blue, computed_alpha(alpha));
}

/* Layout records the actual positioning ancestor, which can differ from the
   DOM parent. Reuse its padding box without another cascade. */
static int computed_style_positioning_width(
    DomBridge *bridge, const lxb_dom_node_t *node,
    const LayoutNodeBox *box, int flow_width)
{
    if (box == NULL || box->positioned_ancestor_distance == 0)
        return flow_width;
    const LayoutDocument *layout = js_rt_bridge_layout(bridge);
    if (layout == NULL) return flow_width;
    if (box->positioned_ancestor_distance == UINT8_MAX)
        return layout->width;
    const lxb_dom_node_t *ancestor = node;
    for (unsigned step = box->positioned_ancestor_distance;
         step != 0 && ancestor != NULL; step--)
        ancestor = document_flat_parent((lxb_dom_node_t *) ancestor);
    const LayoutNodeBox *parent = ancestor == NULL ? NULL
        : layout_box_for_node(layout, ancestor);
    return parent == NULL ? 0 : parent->client_width;
}

/* A ring of resolved ancestor styles, retained for the page's lifetime:
   128 x 376 bytes = 47 KiB on the PSP (408 bytes, 51 KiB on 64-bit hosts).
   The Internet Archive results scroller's ResizeObserver measures about 61
   cell wrappers twice per check, each read resolving the wrapper and its
   cell: at 64 slots every chain was evicted before its next read. 128
   slots cut those checks from 9.4 to 7.2 s and the edge scroll from 82.6
   to 80.3 s in PPSSPP (peak +24 KB). ChatGPT send (1251 reads) misses 590
   of 5330 lookups at 64, 128 and 256 slots alike; misses there come from
   mutation clears, not capacity. A whole-document sweep (715 elements,
   three passes) gains a little more at 256 (2264 -> 1914 misses), which
   does not pay for 87 KiB on the PSP. A bounded index avoids scanning the
   replacement ring on each lookup. */
#define COMPUTED_STYLE_CACHE_SLOTS 128u
#define COMPUTED_STYLE_CACHE_CHANCES 8u
_Static_assert(COMPUTED_STYLE_CACHE_SLOTS <= UINT8_MAX
    && (COMPUTED_STYLE_CACHE_SLOTS & (COMPUTED_STYLE_CACHE_SLOTS - 1u)) == 0
    && sizeof(((DomBridge *) 0)->computed_style_cache.buckets)
        == COMPUTED_STYLE_CACHE_SLOTS
    && sizeof(((DomBridge *) 0)->computed_style_cache.links)
        == COMPUTED_STYLE_CACHE_SLOTS
    && sizeof(((DomBridge *) 0)->computed_style_cache.filled) * 8u
        == COMPUTED_STYLE_CACHE_SLOTS
    && sizeof(((DomBridge *) 0)->computed_style_cache.referenced) * 8u
        == COMPUTED_STYLE_CACHE_SLOTS,
    "computed-style index must match its bounded replacement ring");
struct ComputedStyleCacheEntry {
    const lxb_dom_node_t *node;
    ComputedStyle style;
    /* computed_style_parent_key() of the parent style it was resolved
       from, of `style` itself (what its children are keyed by), and the
       cache epoch it was last known valid in. */
    uint64_t parent_key;
    uint64_t key;
    uint32_t stamp;
    /* COMPUTED_STYLE_CONSULTED_* bits (js_runtime_internal.h), in the
       tail padding: no growth. */
    uint8_t consulted;
};

/* The geometry table (see the cache's declaration): 512 x 20 bytes =
   10 KiB on the PSP. Internet Archive search reads the used width, height
   and padding of about 70 elements whose ancestors number about 300 (lab
   trace), cyclically, so the 64-entry ring cannot keep the chains; these
   records can. A lookup probes a short window and a stale stamp counts
   as free, so an epoch change empties the table at no cost. */
#define COMPUTED_STYLE_GEOMETRY_SLOTS 512u
#define COMPUTED_STYLE_GEOMETRY_PROBES 8u
_Static_assert((COMPUTED_STYLE_GEOMETRY_SLOTS
                & (COMPUTED_STYLE_GEOMETRY_SLOTS - 1u)) == 0,
               "geometry slots must be a power of two");
struct ComputedStyleGeometryRecord {
    const lxb_dom_node_t *node;
    StyleLength padding_left;
    StyleLength padding_right;
    uint32_t stamp;
    /* Neither inline nor display: contents (a containing block). */
    bool container;
};

/* The identity of a parent style, as the layout reuse cache keys its
   entries (layout_style_parent_hash): two 32-bit FNV lanes over the bytes.
   Unequal padding can only cost a recomputation. */
static uint64_t computed_style_parent_key(const ComputedStyle *style)
{
    if (style == NULL) return UINT64_C(0x9e3779b97f4a7c15);
    const unsigned char *bytes = (const unsigned char *) style;
    uint32_t low = UINT32_C(2166136261);
    uint32_t high = UINT32_C(0x85ebca6b);
    size_t length = sizeof(*style);
    while (length >= sizeof(uint32_t)) {
        uint32_t word = 0;
        memcpy(&word, bytes, sizeof(word));
        low = (low ^ word) * UINT32_C(16777619);
        high = (high ^ (word + UINT32_C(0x9e3779b9)))
               * UINT32_C(2246822519);
        bytes += sizeof(word);
        length -= sizeof(word);
    }
    while (length-- != 0) {
        low = (low ^ *bytes) * UINT32_C(16777619);
        high = (high ^ (uint32_t) (*bytes++ + 0x9eu)) * UINT32_C(2246822519);
    }
    return ((uint64_t) high << 32) | low;
}

static size_t computed_style_geometry_slot(const lxb_dom_node_t *node)
{
    uintptr_t key = (uintptr_t) node >> 3;
    key ^= key >> 9;
    key ^= key >> 17;
    return (size_t) ((uint32_t) key * UINT32_C(2654435761) >> 16)
        & (COMPUTED_STYLE_GEOMETRY_SLOTS - 1u);
}

/* `node`'s record in the current epoch, or NULL. */
static const struct ComputedStyleGeometryRecord *computed_style_geometry_find(
    const DomBridge *bridge, const lxb_dom_node_t *node)
{
    const __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    if (cache->geometry == NULL) return NULL;
    size_t slot = computed_style_geometry_slot(node);
    for (size_t probe = 0; probe < COMPUTED_STYLE_GEOMETRY_PROBES; probe++) {
        const struct ComputedStyleGeometryRecord *record = &cache->geometry[
            (slot + probe) & (COMPUTED_STYLE_GEOMETRY_SLOTS - 1u)];
        if (record->node == node)
            return record->stamp == cache->epoch ? record : NULL;
    }
    return NULL;
}

/* `node`'s slot in its probe window: its own, else the first that is free
   in this epoch, else the window's first. */
static struct ComputedStyleGeometryRecord *computed_style_geometry_slot_for(
    DomBridge *bridge, const lxb_dom_node_t *node)
{
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    if (cache->geometry == NULL) return NULL;
    size_t slot = computed_style_geometry_slot(node);
    struct ComputedStyleGeometryRecord *free_record = NULL;
    for (size_t probe = 0; probe < COMPUTED_STYLE_GEOMETRY_PROBES; probe++) {
        struct ComputedStyleGeometryRecord *record = &cache->geometry[
            (slot + probe) & (COMPUTED_STYLE_GEOMETRY_SLOTS - 1u)];
        if (record->node == node) return record;
        if (free_record == NULL
            && (record->node == NULL || record->stamp != cache->epoch))
            free_record = record;
    }
    return free_record != NULL ? free_record : &cache->geometry[slot];
}

static void computed_style_geometry_store(DomBridge *bridge,
                                          const lxb_dom_node_t *node,
                                          const ComputedStyle *style)
{
    /* Optional: without the table, used-geometry reads walk the ring. The
       first store allocates it, after the walk has settled the layout it
       needs (a build releases it). */
    if (bridge->computed_style_cache.geometry == NULL)
        bridge->computed_style_cache.geometry = budget_calloc(
            bridge->budget, COMPUTED_STYLE_GEOMETRY_SLOTS,
            sizeof(*bridge->computed_style_cache.geometry));
    struct ComputedStyleGeometryRecord *record =
        computed_style_geometry_slot_for(bridge, node);
    if (record == NULL) return;
    record->node = node;
    record->padding_left = style->padding.left;
    record->padding_right = style->padding.right;
#ifdef TILEFINCH_TEST_FAULTS
    if (tilefinch_test_faults()->geometry_record_mirrors_padding)
        record->padding_left = style->padding.right;
#endif
    record->container = style->display != DISPLAY_INLINE
        && style->display != DISPLAY_CONTENTS;
    record->stamp = bridge->computed_style_cache.epoch;
}

static void computed_style_geometry_release(DomBridge *bridge)
{
    budget_free(bridge->budget, bridge->computed_style_cache.geometry);
    bridge->computed_style_cache.geometry = NULL;
}

static void computed_style_geometry_forget(DomBridge *bridge,
                                           const lxb_dom_node_t *node)
{
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    if (cache->geometry == NULL) return;
    size_t slot = computed_style_geometry_slot(node);
    for (size_t probe = 0; probe < COMPUTED_STYLE_GEOMETRY_PROBES; probe++) {
        struct ComputedStyleGeometryRecord *record = &cache->geometry[
            (slot + probe) & (COMPUTED_STYLE_GEOMETRY_SLOTS - 1u)];
        if (record->node == node) {
            record->node = NULL;
            return;
        }
    }
}

static size_t computed_style_cache_bucket(const lxb_dom_node_t *node)
{
    uint64_t key = (uint64_t) (uintptr_t) node;
    key = (key ^ (key >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    key = (key ^ (key >> 27)) * UINT64_C(0x94d049bb133111eb);
    key ^= key >> 31;
    return (size_t) key & (COMPUTED_STYLE_CACHE_SLOTS - 1u);
}

static void computed_style_cache_remove(DomBridge *bridge, size_t slot)
{
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    const lxb_dom_node_t *node = cache->entries[slot].node;
    if (node == NULL) return;
    uint8_t *link = &cache->buckets[computed_style_cache_bucket(node)];
    for (size_t visited = 0; *link != 0 && visited < COMPUTED_STYLE_CACHE_SLOTS;
         visited++) {
        size_t at = *link - 1u;
        if (at == slot) {
            *link = cache->links[at];
            break;
        }
        link = &cache->links[at];
    }
    cache->entries[slot].node = NULL;
    cache->links[slot] = 0;
    cache->filled[slot / 8u] &= (uint8_t) ~(1u << (slot % 8u));
    cache->referenced[slot / 8u] &= (uint8_t) ~(1u << (slot % 8u));
}

/* A read used `entry`: it earns a second chance against replacement. */
static void computed_style_cache_touch(DomBridge *bridge,
                                       const struct ComputedStyleCacheEntry *entry)
{
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    size_t slot = (size_t) (entry - cache->entries);
    cache->referenced[slot / 8u] |= (uint8_t) (1u << (slot % 8u));
}

/* A well-mixed 32-bit permutation (MurmurHash3's finalizer). */
static uint32_t computed_style_cache_mix(uint32_t x)
{
    x ^= x >> 16;
    x *= UINT32_C(0x85ebca6b);
    x ^= x >> 13;
    x *= UINT32_C(0xc2b2ae35);
    x ^= x >> 16;
    return x;
}

/* The slot a new style takes: a vacant one, else a pseudo-random slot
   whose style was not used since it was stored or last passed over (at
   most COMPUTED_STYLE_CACHE_CHANCES candidates; the last is taken
   regardless). Scoped drops and node removals vacate slots anywhere;
   evicting a live style while one is free costs a recomputation the next
   time that style is read. Replacing in order (FIFO, or LRU) loses every
   style of a read cycle longer than the ring: archive.org's scroller
   reads its cells' chains in cycles of 150-500 styles, so each style was
   evicted just before its next read. A random victim keeps a share of
   any cycle, and the second chance keeps styles that reads keep using
   beside one-off reads (a fixed toolbar beside a scrolled list). The
   draw is a fixed sequence, so runs repeat exactly. */
static size_t computed_style_cache_victim(DomBridge *bridge)
{
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    for (size_t byte = 0; byte < sizeof(cache->filled); byte++) {
        unsigned vacant = ~(unsigned) cache->filled[byte] & 0xffu;
        if (vacant == 0) continue;
        size_t bit = 0;
        while ((vacant & 1u) == 0) {
            vacant >>= 1;
            bit++;
        }
        return byte * 8u + bit;
    }
    size_t slot = 0;
    for (unsigned chance = 0; chance < COMPUTED_STYLE_CACHE_CHANCES;
         chance++) {
        slot = computed_style_cache_mix((uint32_t) cache->next++)
               & (COMPUTED_STYLE_CACHE_SLOTS - 1u);
        uint8_t bit = (uint8_t) (1u << (slot % 8u));
        if ((cache->referenced[slot / 8u] & bit) == 0) break;
        cache->referenced[slot / 8u] &= (uint8_t) ~bit;
    }
    return slot;
}

/* The ancestor cache for this read, emptied when any cascade input moved
   (the computed-style memo's key); NULL when styles depend on layout
   (container queries and units) or no Budget room is left. */
/* Which selector features the cache's scoped invalidation must respect,
   as the layout reuse cache reads them (layout_reuse_note_selector_
   dependencies): :has() can restyle ancestors, structural pseudo-classes
   and sibling combinators restyle siblings, focus selectors restyle
   through state the mutation journal does not name. */
/* The key of the element a structural test in `selector` at `at`
   concerns: the compound holding `at` (a positional pseudo-class), or the
   one after it (a sibling combinator). Zero when no key bounds it. */
static void bridge_computed_style_note_key(uint32_t *keys, uint8_t *count,
                                           bool *any, uint32_t key)
{
    if (key == 0) {
        *any = true;
        return;
    }
    for (uint8_t i = 0; i < *count; i++)
        if (keys[i] == key) return;
    if (*count == COMPUTED_STYLE_CUSTOM_KEY_LIMIT) {
        *any = true;
        return;
    }
    keys[(*count)++] = key;
}

/* Every structural test in a custom-property selector, as keys of the
   elements whose custom properties it can switch: `sibling` only for the
   tests an attribute change can move (sibling combinators, `of S`
   counts), otherwise positional pseudo-classes too. */
static void bridge_computed_style_custom_keys(
    const char *selector, bool sibling, uint32_t *keys, uint8_t *count,
    bool *any)
{
    size_t length = strlen(selector);
    for (size_t at = 0; at < length && !*any; at++) {
        char value = selector[at];
        if (value == '+' || value == '~') {
            size_t next = at + 1;
            while (next < length && isspace((unsigned char) selector[next]))
                next++;
            bridge_computed_style_note_key(
                keys, count, any, next < length
                    ? style_selector_compound_key_at(selector, length, next)
                    : 0);
        } else if (value == ':') {
            const char *rest = selector + at;
            bool of = strncmp(rest, ":nth-child(", 11) == 0
                || strncmp(rest, ":nth-last-child(", 16) == 0;
            bool positional = strncmp(rest, ":nth-", 5) == 0
                || strncmp(rest, ":first-", 7) == 0
                || strncmp(rest, ":last-", 6) == 0
                || strncmp(rest, ":only-", 6) == 0
                || strncmp(rest, ":empty", 6) == 0;
            if (positional && (!sibling || of))
                bridge_computed_style_note_key(
                    keys, count, any,
                    style_selector_compound_key_at(selector, length, at));
        }
    }
}

static const char *computed_style_rule_selector(const Stylesheet *sheet,
                                                size_t pass, size_t i)
{
    return pass == 0 ? sheet->rules[i].selector
                     : sheet->custom_rules[i].selector;
}

/* The sheet's selector dependencies that decide whether a change can be
   scoped at all, for its current generation. The keys that bound a scope
   (bridge_computed_style_keys) cost several times more and are built only
   when a change reaches a structural test: most changes stop at these
   flags (no retained style within reach, or a :has() sheet whose escaped
   selectors keep every relational change conservative). */
static void bridge_computed_style_flags(DomBridge *bridge)
{
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    const Stylesheet *sheet = bridge->stylesheet;
    if (cache->flags_sheet == (const void *) sheet
        && cache->flags_generation == sheet->build_generation) return;
    cache->flags_sheet = sheet;
    cache->flags_generation = sheet->build_generation;
    cache->dependencies = layout_style_dependencies(sheet, &cache->flag_scans);
}

/* The keys bounding a structural change's scope, for the generation the
   flags were computed for (call bridge_computed_style_flags first): only
   rules holding a structural test contribute. */
static void bridge_computed_style_keys(DomBridge *bridge)
{
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    const Stylesheet *sheet = bridge->stylesheet;
    if (cache->keys_sheet == (const void *) sheet
        && cache->keys_generation == sheet->build_generation) return;
    cache->keys_sheet = sheet;
    cache->keys_generation = sheet->build_generation;
    cache->key_scans++;
    cache->empty_key_count = 0;
    cache->empty_any = false;
    cache->custom_sibling_key_count = cache->custom_structure_key_count = 0;
    cache->custom_sibling_any = cache->custom_structure_any = false;
    memset(&cache->structure, 0, sizeof(cache->structure));
    memset(&cache->sibling_structure, 0, sizeof(cache->sibling_structure));
    cache->sibling_attributes = (StyleStructureKeys) {.attributes = true};
    if (!(cache->dependencies & STYLE_READ_STRUCTURE)) return;
    for (size_t pass = 0; pass < 2; pass++) {
        size_t count = pass == 0 ? sheet->count : sheet->custom_rule_count;
        for (size_t i = 0; i < count; i++) {
            const char *selector = computed_style_rule_selector(sheet, pass, i);
            unsigned bits = style_selector_dependency_flags(selector);
            if ((bits & STYLE_DEP_STRUCTURE) == 0) continue;
            bool sibling = (bits & STYLE_DEP_SIBLING) != 0;
            size_t length = strlen(selector);
            /* An element's :empty can restyle outside its own subtree only
               through a sibling test (layout_reuse_empty_reaches_siblings):
               keyed by the compound that tests it. */
            if (sibling && (bits & STYLE_DEP_EMPTINESS) != 0) {
                for (const char *at = selector; !cache->empty_any
                     && (at = strpbrk(at, ":")) != NULL; at++) {
                    if (strncmp(at, ":empty", 6) != 0
                        && strncmp(at, ":blank", 6) != 0) continue;
                    bridge_computed_style_note_key(
                        cache->empty_keys, &cache->empty_key_count,
                        &cache->empty_any,
                        style_selector_compound_key_at(
                            selector, length, (size_t) (at - selector)));
                }
            }
            /* As the layout reuse cache notes them
               (layout_reuse_note_selector_dependencies). */
            style_selector_structure_keys(selector, length,
                                          &cache->structure);
            if (sibling) {
                style_selector_structure_keys(selector, length,
                                              &cache->sibling_structure);
                style_selector_structure_keys(selector, length,
                                              &cache->sibling_attributes);
            }
            if (pass == 1) {
                bridge_computed_style_custom_keys(
                    selector, false, cache->custom_structure_keys,
                    &cache->custom_structure_key_count,
                    &cache->custom_structure_any);
                if (sibling)
                    bridge_computed_style_custom_keys(
                        selector, true, cache->custom_sibling_keys,
                        &cache->custom_sibling_key_count,
                        &cache->custom_sibling_any);
            }
        }
    }
}

/* Whether a structural test that reaches descendants (`.a + .b .c`,
   `tr:last-child > *`) can concern one of `parent`'s children, as
   layout_reuse_structure_reach asks: then a change to a child restyles its
   siblings' subtrees, not only the siblings. Past the child bound, assume
   it can. */
static bool bridge_computed_style_structure_deep(
    const StyleStructureKeys *keys, const lxb_dom_node_t *parent)
{
    if (!keys->reaches) return false;
    if (keys->any) return true;
    size_t children = 0;
    for (const lxb_dom_node_t *child = parent->first_child; child != NULL;
         child = child->next) {
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (++children > 512u) return true;
        if (style_element_carries_any_key_unsorted(child, keys->keys, keys->count))
            return true;
    }
    return false;
}

/* Queue `node` for a subtree drop; false when the list is full. */
static bool bridge_computed_style_scope(DomBridge *bridge,
                                        lxb_dom_node_t *node)
{
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    for (size_t i = 0; i < cache->dirty_count; i++)
        if (cache->dirty[i] == node) return true;
    if (cache->dirty_count == sizeof(cache->dirty) / sizeof(cache->dirty[0]))
        return false;
    cache->dirty[cache->dirty_count++] = node;
    return true;
}

/* Queue `node`'s own entry for a drop; false when the list is full. */
static bool bridge_computed_style_shallow(DomBridge *bridge,
                                          lxb_dom_node_t *node)
{
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    for (size_t i = 0; i < cache->shallow_count; i++)
        if (cache->shallow[i] == node) return true;
    if (cache->shallow_count
        == sizeof(cache->shallow) / sizeof(cache->shallow[0]))
        return false;
    cache->shallow[cache->shallow_count++] = node;
    return true;
}

/* An element whose :has()-dependent match may move: its own entry, or its
   subtree where a custom-property rule can be the one that moves. */
static void bridge_computed_style_has_drop(void *opaque, lxb_dom_node_t *node)
{
    DomBridge *bridge = opaque;
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    bool queued = (cache->dependencies & STYLE_READ_CUSTOM_HAS)
        ? bridge_computed_style_scope(bridge, node)
        : bridge_computed_style_shallow(bridge, node);
    if (!queued) cache->dirty_all = true;
}

static struct ComputedStyleCacheEntry *computed_style_cache_find(
    DomBridge *bridge, const lxb_dom_node_t *node);

/* Whether any retained style belongs to `scope` or its subtree. A change
   whose reach lies inside a subtree nothing was read from has nothing to
   drop (entries are only added by reads, which apply the drops first). */
static bool bridge_computed_style_cached_within(const DomBridge *bridge,
                                                const lxb_dom_node_t *scope)
{
    const struct ComputedStyleCacheEntry *entries =
        bridge->computed_style_cache.entries;
    for (size_t i = 0; entries != NULL && i < COMPUTED_STYLE_CACHE_SLOTS; i++)
        if (entries[i].node != NULL
            && document_flat_node_within(entries[i].node, scope)) return true;
    return false;
}

/* A change at `node` (`tree`: inserted or about to be removed; otherwise
   an attribute a sibling test reads) that structural tests let reach its
   siblings. The siblings' own styles go and their subtrees re-key off
   them, as in layout's reuse cache, unless a test reaches their
   descendants or a custom-property rule can switch a sibling's custom
   properties (not in ComputedStyle: that sibling's subtree goes). False
   when only the parent's subtree covers it. */
static bool bridge_computed_style_siblings(DomBridge *bridge,
                                           lxb_dom_node_t *node,
                                           lxb_dom_node_t *parent, bool tree)
{
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    if (parent == NULL || parent->type != LXB_DOM_NODE_TYPE_ELEMENT)
        return false;
    bridge_computed_style_keys(bridge);
    if (bridge_computed_style_structure_deep(
               tree ? &cache->structure : &cache->sibling_structure, parent))
        return false;
    bool custom_any = tree ? cache->custom_structure_any
                           : cache->custom_sibling_any;
    const uint32_t *custom_keys = tree ? cache->custom_structure_keys
                                       : cache->custom_sibling_keys;
    size_t custom_count = tree ? cache->custom_structure_key_count
                               : cache->custom_sibling_key_count;
    if (custom_any || !bridge_computed_style_shallow(bridge, parent)
        || !bridge_computed_style_scope(bridge, node)) return false;
    size_t children = 0;
    for (lxb_dom_node_t *child = parent->first_child; child != NULL;
         child = child->next) {
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT || child == node)
            continue;
        if (++children > 512u) return false;
        if (custom_count != 0
            && style_element_carries_any_key_unsorted(child, custom_keys,
                                             custom_count)) {
            if (!bridge_computed_style_scope(bridge, child)) return false;
        } else if (computed_style_cache_find(bridge, child) != NULL
                   && !bridge_computed_style_shallow(bridge, child)) {
            /* Only a cached sibling has anything to drop. */
            return false;
        }
    }
    return true;
}


/* A connected mutation: remember what cached styles it can change, instead
   of emptying the cache (pages mutate between reads). */
void js_rt_bridge_computed_style_note_mutation(
    DomBridge *bridge, ScriptMutationKind kind, uint16_t effects,
    lxb_dom_node_t *node, const char *attribute, size_t attribute_length, bool relational,
    const uint32_t *changed_tokens, size_t changed_token_count)
{
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    /* The content generation this mutation moved advances the epoch at the
       next read, which empties every geometry record; releasing the table
       now keeps its 10 KiB out of the layout the mutation leads to (that
       build is where a page's memory peaks). The next walk allocates it. */
    computed_style_geometry_release(bridge);
    if (cache->entries == NULL || cache->dirty_all) return;
    bool tree = kind == SCRIPT_MUTATION_TEXT
        || kind == SCRIPT_MUTATION_CHILD_LIST
        || kind == SCRIPT_MUTATION_INNER_HTML;
    /* Text below a dir=auto element decides its direction: the change
       reaches that element's subtree, however far above it sits. */
    lxb_dom_node_t *direction_root =
        tree && node != NULL && node->type != LXB_DOM_NODE_TYPE_COMMENT
        ? style_direction_root(node) : NULL;
    /* A Comment edit, or a non-empty -> non-empty Text replacement outside
       <style>, cannot change :empty, :has(), or any CSS selector match;
       layout geometry was already released above, while cascade styles stay
       valid, except a direction resolved from that text. */
    bool invariant_text = kind == SCRIPT_MUTATION_TEXT
        && (bridge->mutation_hints & BRIDGE_MUTATION_TEXT_STYLE_INVARIANT) != 0;
    if (invariant_text && direction_root == NULL) return;
    if (bridge->stylesheet == NULL || node == NULL) {
        cache->dirty_all = true;
        return;
    }
    /* Retained nodes are followed (below) only while the captured inputs
       name this document and sheet, as in the flush: otherwise the next
       read clears everything without touching them. */
    if (cache->inputs.sheet != (const void *) bridge->stylesheet
        || cache->inputs.dom != (const void *) (bridge->document == NULL
                                                ? NULL
                                                : bridge->document->html))
        return;
    /* A change inside a shadow tree can change which of the host's light
       children render and match ::slotted (shadow composition): those are
       outside the change's own scope but inside the host's subtree, which
       also holds what they pass on by inheritance (a retained style is
       resolved from its DOM parent's). Composition is decided per host:
       style_for_node tests a light child against its own host's carrier
       only, and a slot search does not enter nested carriers, so the
       nearest host bounds it. The scopes below still apply on top, for
       what the change does as an ordinary DOM change. */
    if (js_rt_bridge_shadow_roots_render(bridge)) {
        lxb_dom_node_t *carrier = document_shadow_carrier_containing(node);
        lxb_dom_node_t *host = carrier == NULL ? NULL : carrier->parent;
        if (carrier != NULL
            && (host == NULL || host->type != LXB_DOM_NODE_TYPE_ELEMENT
                || (bridge_computed_style_cached_within(bridge, host)
                    && !bridge_computed_style_scope(bridge, host)))) {
            cache->dirty_all = true;
            return;
        }
    }
    bool known = kind == SCRIPT_MUTATION_ATTRIBUTE
        || kind == SCRIPT_MUTATION_INLINE_STYLE
        || kind == SCRIPT_MUTATION_TEXT
        || kind == SCRIPT_MUTATION_CHILD_LIST
        || kind == SCRIPT_MUTATION_INNER_HTML;
    /* Engine state (focus, hover and similar) travels as data-tilefinch-*
       attributes and can restyle through selectors a subtree scope
       misses. */
    bool engine_state = attribute != NULL && attribute_length >= 15u
        && strncasecmp(attribute, "data-tilefinch-", 15u) == 0;
    if ((effects & SCRIPT_MUTATION_EFFECT_AUTHOR_DATA)
        && style_mutation_reach(bridge->stylesheet, false, false, effects, node,
                                attribute, attribute_length)
               == STYLE_REACH_MEASUREMENTS) return;
    if (!known) {
        cache->dirty_all = true;
        return;
    }
    /* Nothing retained, nothing to drop. Checked before the sheet's
       selector dependencies are consulted: building them scans every rule
       of a new sheet generation, which no decision here then reads. */
    bool retained = false;
    for (size_t i = 0; !retained && i < COMPUTED_STYLE_CACHE_SLOTS; i++)
        retained = cache->entries[i].node != NULL;
    if (!retained) return;
    if (direction_root != NULL
        && bridge_computed_style_cached_within(bridge, direction_root)
        && !bridge_computed_style_scope(bridge, direction_root)) {
        cache->dirty_all = true;
        return;
    }
    if (invariant_text) return;
    lxb_dom_node_t *choice_root = kind == SCRIPT_MUTATION_CHILD_LIST
        ? style_choice_root(node->parent)
        : (kind == SCRIPT_MUTATION_INNER_HTML
           || (kind == SCRIPT_MUTATION_TEXT
               && node->type == LXB_DOM_NODE_TYPE_ELEMENT))
            ? style_choice_root(node)
        : kind == SCRIPT_MUTATION_ATTRIBUTE
            ? style_choice_attribute_root(node, attribute, attribute_length)
            : NULL;
    if (choice_root != NULL
        && bridge_computed_style_cached_within(bridge, choice_root)
        && !bridge_computed_style_scope(bridge, choice_root)) {
        cache->dirty_all = true;
        return;
    }
    bridge_computed_style_flags(bridge);
    if ((engine_state && (cache->dependencies & STYLE_READ_FOCUS))
        || ((cache->dependencies & STYLE_READ_CONTROLS)
            && !(effects & SCRIPT_MUTATION_EFFECT_AUTHOR_DATA)
            && style_mutation_reach(
                   bridge->stylesheet, true,
                   (bridge->mutation_hints
                    & BRIDGE_MUTATION_TOUCHES_CONTROLS) != 0,
                   effects, node, attribute, attribute_length)
                   == STYLE_REACH_CONTROLS)) {
        cache->dirty_all = true;
        return;
    }
    /* A change a :has() rule may observe drops the elements whose answers
       can move, found from the changed position as layout's reuse cache
       finds them (style_has_invalidation.c), rather than every style. */
    if (relational && (cache->dependencies & STYLE_READ_ESCAPED_HAS)) {
        cache->dirty_all = true;
        return;
    }
    if (relational && (cache->dependencies & STYLE_READ_HAS)) {
        char name[64];
        const char *has_attribute = NULL;
        /* An inline-style record names the CSS property; the attribute a
           selector can read is `style`. */
        if (kind == SCRIPT_MUTATION_INLINE_STYLE) {
            has_attribute = "style";
        } else if (!tree && attribute != NULL
                   && attribute_length < sizeof(name)) {
            for (size_t i = 0; i < attribute_length; i++)
                name[i] = (char) tolower((unsigned char) attribute[i]);
            name[attribute_length] = '\0';
            has_attribute = name;
        }
        bool exact_tokens = changed_tokens != NULL
            && changed_token_count <= SCRIPT_MUTATION_TOKEN_LIMIT;
        if (!style_has_note_change(
                bridge->stylesheet, node, tree, has_attribute,
                exact_tokens ? changed_tokens : NULL,
                exact_tokens ? changed_token_count : 0,
                &cache->has_pending, bridge_computed_style_has_drop, bridge,
                NULL)) {
            cache->dirty_all = true;
            return;
        }
        cache->has_active = cache->has_pending.active;
        if (cache->dirty_all) return;
    }
    lxb_dom_node_t *scope = node;
    lxb_dom_node_t *parent = node->parent;
    /* Everything below reaches at most the grandparent's subtree. */
    lxb_dom_node_t *reach = parent == NULL ? node
        : (parent->parent != NULL ? parent->parent : parent);
    if (!bridge_computed_style_cached_within(bridge, reach)) return;
    /* A child list or text change can flip the parent's :empty, which a
       sibling test turns into its siblings' styles: the grandparent's
       subtree. */
    bool empty_reaches = false;
    if (tree && (cache->dependencies & STYLE_READ_EMPTY_SIBLING) && parent != NULL
        && parent->type == LXB_DOM_NODE_TYPE_ELEMENT) {
        bridge_computed_style_keys(bridge);
        empty_reaches = cache->empty_any
            || style_element_carries_any_key_unsorted(
                   parent, cache->empty_keys, cache->empty_key_count);
    }
    if (empty_reaches) {
        scope = parent->parent != NULL ? parent->parent : parent;
    } else if (kind == SCRIPT_MUTATION_CHILD_LIST
               && node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
        /* An element inserted or about to leave: its subtree, the parent
           (:empty) and, when structural tests exist, the siblings whose
           positions move. */
        if (!(cache->dependencies & STYLE_READ_STRUCTURE)
            ? bridge_computed_style_shallow(bridge, parent)
                && bridge_computed_style_scope(bridge, node)
            : bridge_computed_style_siblings(bridge, node, parent, true))
            return;
        scope = parent;
    } else if (tree || engine_state) {
        if (parent != NULL) scope = parent;
    } else if ((cache->dependencies & STYLE_READ_SIBLING) && parent != NULL) {
        /* An attribute can reach other elements' matches only through a
           sibling combinator or an `of S` count (positional
           pseudo-classes read positions, :has() is handled above). */
        if (bridge_computed_style_siblings(bridge, node, parent, false))
            return;
        scope = parent;
    }
    if (scope == NULL || !bridge_computed_style_scope(bridge, scope))
        cache->dirty_all = true;
}

/* The container states' signature for the sheet's current container
   generation. Every layout pass rebuilds the states (bumping the
   generation) although they seldom change; retained styles compare what
   container queries and units can read instead. */
static uint64_t bridge_container_signature(DomBridge *bridge)
{
    const Stylesheet *sheet = bridge->stylesheet;
    if (bridge->computed_style_container_sheet != (const void *) sheet
        || bridge->computed_style_container_generation
               != sheet->container_state_generation) {
        bridge->computed_style_container_sheet = sheet;
        bridge->computed_style_container_generation =
            sheet->container_state_generation;
        bridge->computed_style_container_signature =
            style_container_layout_state_signature(sheet);
    }
#ifndef TILEFINCH_NO_TRACE
    else if (cache_verify_idle()) {
        /* The checker: the signature kept for this generation against the
           states as they are. */
        cache_verify_checked(CACHE_VERIFY_CONTAINER_SIGNATURE);
        uint64_t fresh = style_container_layout_state_signature(sheet);
        if (fresh != bridge->computed_style_container_signature)
            cache_verify_mismatch(
                CACHE_VERIFY_CONTAINER_SIGNATURE, NULL, "value",
                "kept=%016llx fresh=%016llx",
                (unsigned long long)
                    bridge->computed_style_container_signature,
                (unsigned long long) fresh);
    }
#endif
    return bridge->computed_style_container_signature;
}

/* Whether retained styles keyed by `inputs` still hold; a container
   generation whose states did not change is adopted in place. */
static bool computed_style_inputs_hold(DomBridge *bridge,
                                       ComputedStyleInputs *inputs)
{
    const Stylesheet *sheet = bridge->stylesheet;
    if (inputs->sheet != (const void *) sheet
        || inputs->dom != (const void *) (bridge->document == NULL ? NULL
                                          : bridge->document->html)
        || inputs->sheet_generation != sheet->build_generation
        || inputs->fullscreen_node != sheet->fullscreen_node
        || inputs->host_generation != document_style_generation())
        return false;
    if (inputs->container_generation == sheet->container_state_generation)
        return true;
    if (inputs->container_signature != bridge_container_signature(bridge))
        return false;
    inputs->container_generation = sheet->container_state_generation;
    return true;
}

static void computed_style_inputs_capture(DomBridge *bridge,
                                          ComputedStyleInputs *inputs)
{
    const Stylesheet *sheet = bridge->stylesheet;
    *inputs = (ComputedStyleInputs) {
        .sheet = sheet,
        .dom = bridge->document == NULL ? NULL : bridge->document->html,
        .sheet_generation = sheet->build_generation,
        .container_generation = sheet->container_state_generation,
        .container_signature = bridge_container_signature(bridge),
        .host_generation = document_style_generation(),
        .fullscreen_node = sheet->fullscreen_node
    };
}

/* Lexbor is removing `node` from its parent, possibly to destroy it: drop
   its retained style before the address can name another node. Descendants
   stay: they are still allocated, and whatever reconnects them is a
   mutation the cache sees. */
static void bridge_computed_style_node_removed(void *opaque,
                                               const lxb_dom_node_t *node)
{
    DomBridge *bridge = opaque;
    if (bridge->computed_style_memo.node == node)
        bridge->computed_style_memo.node = NULL;
    if (bridge->transition_ancestors_memo.parent == node)
        bridge->transition_ancestors_memo.parent = NULL;
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    if (cache->entries == NULL) return;
    computed_style_geometry_forget(bridge, node);
    /* Queued drops must not name a node whose address can be reused. */
    style_has_pending_retire(&cache->has_pending, node);
    for (size_t i = 0; i < cache->shallow_count; i++) {
        if (cache->shallow[i] != node) continue;
        cache->shallow[i] = cache->shallow[--cache->shallow_count];
        break;
    }
    if (node->type == LXB_DOM_NODE_TYPE_ELEMENT)
        cache->variables_stale = true;
    uint8_t link = cache->buckets[computed_style_cache_bucket(node)];
    for (size_t visited = 0; link != 0 && visited < COMPUTED_STYLE_CACHE_SLOTS;
         visited++) {
        size_t at = link - 1u;
        if (cache->entries[at].node == node) {
            computed_style_cache_remove(bridge, at);
            return;
        }
        link = cache->links[at];
    }
}

/* Whether `node`'s cached var() results outlive a scoped clear: it still
   has a retained style (the ring's drops are exactly where a change can
   reach, custom properties included, and its removal listener evicts a
   node that leaves a tree), it is in the document, and no element queued
   alone sits above it (its own style is re-checked, its custom properties
   are not). Called after the ring's drops, before the queues reset. */
static bool computed_style_variables_keep(void *opaque,
                                          const lxb_dom_node_t *node)
{
    DomBridge *bridge = opaque;
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    if (computed_style_cache_find(bridge, node) == NULL) return false;
    for (const lxb_dom_node_t *at = node; at != NULL;
         at = document_flat_parent((lxb_dom_node_t *) at)) {
        if (at->type == LXB_DOM_NODE_TYPE_DOCUMENT) return true;
        for (size_t i = 0; i < cache->shallow_count; i++)
            if (cache->shallow[i] == at) return false;
    }
    return false;
}

static struct ComputedStyleCacheEntry *bridge_computed_style_cache(
    DomBridge *bridge)
{
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    if (bridge->stylesheet == NULL) return NULL;
    if (cache->entries == NULL) {
        /* Entries outlive script entries, so a node must be evicted when
           Lexbor removes it; without a listener slot there is no ring. */
        if (!cache->removal_listening) {
            cache->removal_listening = document_node_removal_listen(
                bridge_computed_style_node_removed, bridge);
            if (!cache->removal_listening) return NULL;
        }
        cache->entries = budget_calloc(bridge->budget,
                                       COMPUTED_STYLE_CACHE_SLOTS,
                                       sizeof(*cache->entries));
        if (cache->entries == NULL) return NULL;
        cache->inputs.sheet = NULL;
    }
    uint64_t content_generation = bridge->document == NULL
        ? 0 : bridge->document->content_generation;
    bool same_inputs = computed_style_inputs_hold(bridge, &cache->inputs);
    if (cache->has_active && cache->has_pending.styles_all)
        cache->dirty_all = true;
    bool moved = cache->content_generation != content_generation
        || cache->drops_pending;
    if (same_inputs && moved && !cache->dirty_all) {
        /* Only the mutated subtrees' styles can have changed, and the own
           styles of the elements queued alone: their descendants are
           checked against their parents' styles when next read. Keyed
           :has() subjects go alone too, or with their subtrees when a
           custom-property rule can be what moved. */
        const lxb_dom_node_t *subjects[COMPUTED_STYLE_CACHE_SLOTS];
        size_t subject_count = 0;
        for (size_t i = 0; i < COMPUTED_STYLE_CACHE_SLOTS; i++) {
            const lxb_dom_node_t *node = cache->entries[i].node;
            if (node == NULL) continue;
            bool drop = false;
            for (size_t d = 0; !drop && d < cache->dirty_count; d++)
                drop = document_flat_node_within(node, cache->dirty[d]);
            for (size_t d = 0; !drop && d < cache->shallow_count; d++)
                drop = node == cache->shallow[d];
            if (!drop && cache->has_active
                && style_has_pending_selects(bridge->stylesheet,
                                             &cache->has_pending, node)) {
                drop = true;
                if (cache->dependencies & STYLE_READ_CUSTOM_HAS)
                    subjects[subject_count++] = node;
            }
            if (drop) computed_style_cache_remove(bridge, i);
        }
        for (size_t i = 0; subject_count != 0
                           && i < COMPUTED_STYLE_CACHE_SLOTS; i++) {
            const lxb_dom_node_t *node = cache->entries[i].node;
            for (size_t s = 0; node != NULL && s < subject_count; s++) {
                if (!document_flat_node_within(node, subjects[s])) continue;
                computed_style_cache_remove(bridge, i);
                break;
            }
        }
        /* Pending :has() answers are tested on retained styles only; the
           elements whose custom properties they may move need not be. */
        if (cache->has_active) {
            style_variable_cache_lease_clear(&cache->variables);
        } else {
            style_variable_cache_lease_drop(
                &cache->variables, computed_style_variables_keep, bridge);
            cache->variable_drops++;
        }
        cache->variables_stale = false;
        cache->dirty_count = 0;
        cache->shallow_count = 0;
        cache->has_active = false;
        memset(&cache->has_pending, 0, sizeof(cache->has_pending));
        cache->content_generation = content_generation;
        cache->drops_pending = false;
        cache->scoped_clears++;
        cache->epoch++;
    }
    if (!same_inputs || cache->content_generation != content_generation
        || cache->drops_pending) {
        if (cache->inputs.sheet != NULL
            && cache->inputs.host_generation != document_style_generation())
            cache->host_clears++;
        cache->full_clears++;
        cache->dirty_count = 0;
        cache->shallow_count = 0;
        cache->has_active = false;
        memset(&cache->has_pending, 0, sizeof(cache->has_pending));
        cache->epoch++;
        cache->dirty_all = false;
        cache->drops_pending = false;
        style_variable_cache_lease_clear(&cache->variables);
        cache->variables_stale = false;
        for (size_t i = 0; i < COMPUTED_STYLE_CACHE_SLOTS; i++)
            cache->entries[i].node = NULL;
        memset(cache->buckets, 0, sizeof(cache->buckets));
        memset(cache->links, 0, sizeof(cache->links));
        memset(cache->filled, 0, sizeof(cache->filled));
        memset(cache->referenced, 0, sizeof(cache->referenced));
        computed_style_inputs_capture(bridge, &cache->inputs);
        cache->content_generation = content_generation;
        cache->next = 0;
    }
    /* A tree change no mutation note saw (native code) still evicted the
       element's retained style. */
    if (cache->variables_stale) {
        style_variable_cache_lease_drop(
            &cache->variables, computed_style_variables_keep, bridge);
        cache->variables_stale = false;
    }
    return cache->entries;
}

bool js_rt_bridge_computed_style_drop_within(DomBridge *bridge,
                                             lxb_dom_node_t *const *roots,
                                             size_t count)
{
    if (bridge == NULL) return false;
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    if (cache->scope_reports != UINT8_MAX) cache->scope_reports++;
    /* The memo is not keyed by anything a scoped change moves. */
    bridge->computed_style_memo.node = NULL;
    bridge->transition_ancestors_memo.parent = NULL;
    computed_style_geometry_release(bridge);
    bool scoped = roots != NULL;
    for (size_t i = 0; scoped && i < count; i++)
        scoped = roots[i] != NULL
            && (cache->entries == NULL || cache->dirty_all
                || !bridge_computed_style_cached_within(bridge, roots[i])
                || bridge_computed_style_scope(bridge, roots[i]));
    if (!scoped) {
        cache->scope_whole = true;
        cache->dirty_all = true;
    }
    /* Applied at the next read even if the DOM content did not move. */
    cache->drops_pending = true;
    return scoped;
}

void js_rt_bridge_computed_style_host_described(DomBridge *bridge,
                                                uint64_t before)
{
    if (bridge == NULL) return;
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    uint64_t after = document_style_generation();
    /* The queued drops were made against these inputs (as in the
       mutation note); anything else empties the ring at the next read. */
    if (cache->entries == NULL || cache->dirty_all
        || cache->inputs.host_generation != before
        || cache->inputs.sheet != (const void *) bridge->stylesheet
        || cache->inputs.dom != (const void *) (bridge->document == NULL
                                                ? NULL
                                                : bridge->document->html))
        return;
    cache->inputs.host_generation = after;
}

void js_rt_bridge_computed_style_cache_free(DomBridge *bridge)
{
    if (bridge == NULL) return;
    if (bridge->computed_style_cache.removal_listening)
        document_node_removal_unlisten(bridge_computed_style_node_removed,
                                       bridge);
    bridge->computed_style_cache.removal_listening = false;
    style_variable_cache_lease_release(&bridge->computed_style_cache.variables);
    budget_free(bridge->budget, bridge->computed_style_cache.entries);
    bridge->computed_style_cache.entries = NULL;
    computed_style_geometry_release(bridge);
    bridge->computed_style_memo.node = NULL;
    bridge->transition_ancestors_memo.parent = NULL;
}

/* The records serve the reads between one layout and the next within a
   task (a page reads the sizes of many elements in one callback; on the
   pages measured every task that reads also mutates, which empties them).
   A page's memory peaks in a layout build or at its idle end state, which
   a retained table would raise by its 10 KiB. */
void js_rt_bridge_computed_style_release_records(DomBridge *bridge)
{
    if (bridge != NULL) computed_style_geometry_release(bridge);
}

bool js_rt_bridge_computed_style_cache_holds(const DomBridge *bridge,
                                             const lxb_dom_node_t *node)
{
    if (bridge == NULL || node == NULL) return false;
    if (bridge->computed_style_memo.node == node) return true;
    for (size_t i = 0; bridge->computed_style_cache.entries != NULL
         && i < COMPUTED_STYLE_CACHE_SLOTS; i++)
        if (bridge->computed_style_cache.entries[i].node == node) return true;
    return false;
}

#ifndef TILEFINCH_NO_TRACE
int js_rt_bridge_computed_style_consulted(const DomBridge *bridge,
                                          const lxb_dom_node_t *node,
                                          bool memo)
{
    if (bridge == NULL || node == NULL) return -1;
    if (memo)
        return bridge->computed_style_memo.node == node
            ? (bridge->computed_style_memo.consulted ? 1 : 0) : -1;
    for (size_t i = 0; bridge->computed_style_cache.entries != NULL
         && i < COMPUTED_STYLE_CACHE_SLOTS; i++)
        if (bridge->computed_style_cache.entries[i].node == node)
            return bridge->computed_style_cache.entries[i].consulted;
    return -1;
}
#endif

size_t js_rt_bridge_computed_style_cache_bytes(const DomBridge *bridge)
{
    if (bridge == NULL) return 0;
    return (bridge->computed_style_cache.entries == NULL ? 0
            : COMPUTED_STYLE_CACHE_SLOTS
                * sizeof(*bridge->computed_style_cache.entries))
        + (bridge->computed_style_cache.geometry == NULL ? 0
            : COMPUTED_STYLE_GEOMETRY_SLOTS
                * sizeof(*bridge->computed_style_cache.geometry))
        + style_variable_cache_lease_bytes(
            &bridge->computed_style_cache.variables);
}

static struct ComputedStyleCacheEntry *computed_style_cache_find(
    DomBridge *bridge, const lxb_dom_node_t *node)
{
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    uint8_t link = cache->buckets[computed_style_cache_bucket(node)];
    for (size_t visited = 0; link != 0 && visited < COMPUTED_STYLE_CACHE_SLOTS;
         visited++) {
        size_t at = link - 1u;
        cache->lookup_probes++;
        if (cache->entries[at].node == node) return &cache->entries[at];
        link = cache->links[at];
    }
    return NULL;
}

/* The containing-block widths a used-geometry read needs (see the walk in
   bridge_computed_style), from `node`'s style valid in this epoch and its
   ancestors' geometry records, with the same arithmetic as the walk. False
   when an ancestor with a box has no current record. */
static bool bridge_computed_style_record_geometry(
    DomBridge *bridge, lxb_dom_node_t *const *ancestors, size_t count,
    const ComputedStyle *style, int *containing_width, int *content_width)
{
    const LayoutDocument *settled = js_rt_bridge_layout(bridge);
    int flow_width = settled == NULL ? 0 : settled->width;
    /* The walk resolves the top of the chain first: look every record up
       before anything is written back. */
    const struct ComputedStyleGeometryRecord *records[64];
    for (size_t at = count; at-- > 1;) {
        records[at] = NULL;
        if (settled == NULL
            || layout_box_for_node(settled, ancestors[at]) == NULL) continue;
        records[at] = computed_style_geometry_find(bridge, ancestors[at]);
        if (records[at] == NULL) return false;
    }
    while (count != 0) {
        lxb_dom_node_t *at = ancestors[--count];
        /* As the walk's hit does: units resolve against this element's
           containers. */
        style_container_units_for_node((Stylesheet *) bridge->stylesheet, at,
                                       PSEUDO_NONE);
        if (settled == NULL) continue;
        const LayoutNodeBox *box = layout_box_for_node(settled, at);
        bool leaf = count == 0;
        bool container = leaf
            ? style->display != DISPLAY_INLINE
                && style->display != DISPLAY_CONTENTS
            : box != NULL && records[count]->container;
        StyleLength padding_left = leaf ? style->padding.left
            : box != NULL ? records[count]->padding_left : 0;
        StyleLength padding_right = leaf ? style->padding.right
            : box != NULL ? records[count]->padding_right : 0;
        int basis = computed_style_positioning_width(
            bridge, at, box, flow_width);
        *containing_width = basis;
        if (box != NULL && (container || leaf)) {
            int left = 0, right = 0;
            (void) style_length_resolve(bridge->stylesheet,
                padding_left, basis, &left);
            (void) style_length_resolve(bridge->stylesheet,
                padding_right, basis, &right);
            int64_t width = (int64_t) box->client_width
                - (left > 0 ? left : 0) - (right > 0 ? right : 0);
            flow_width = width > 0 ? (int) width : 0;
        }
        *content_width = flow_width;
    }
    return true;
}

#ifndef TILEFINCH_NO_TRACE
/* The checkers of the ring, the memo and the geometry records
   (cache_verify.h). `node`'s style straight from the sheet: the walk of
   bridge_computed_style with no retained style, record or var() lease
   (the caller's cache_verify_enter detached the lease), with the widths a
   used-geometry read takes when `geometry`. False, judging nothing, when
   the chain is longer than a walk takes: the walk then resolves its top
   without a parent style unless the ring holds an ancestor resolved from
   the whole chain, so what it serves need not be what this one finds. */
static bool computed_style_verify_fresh(DomBridge *bridge,
                                        lxb_dom_node_t *node,
                                        ComputedStyle *result, bool geometry,
                                        int *containing_width,
                                        int *content_width)
{
    lxb_dom_node_t *ancestors[64];
    size_t count = 0;
    lxb_dom_node_t *above = node;
    for (; above != NULL && count < 64;
         above = document_flat_parent(above)) {
        if (above->type == LXB_DOM_NODE_TYPE_ELEMENT)
            ancestors[count++] = above;
    }
    while (above != NULL && above->type != LXB_DOM_NODE_TYPE_ELEMENT)
        above = document_flat_parent(above);
    if (above != NULL) return false;
    ComputedStyle computed = {0};
    bool have_parent = false;
    const LayoutDocument *settled = js_rt_bridge_layout(bridge);
    int flow_width = settled == NULL ? 0 : settled->width;
    while (count != 0) {
        lxb_dom_node_t *at = ancestors[--count];
        computed = style_for_node(bridge->stylesheet, at,
                                  have_parent ? &computed : NULL);
        have_parent = true;
        if (!geometry || settled == NULL) continue;
        const LayoutNodeBox *box = layout_box_for_node(settled, at);
        bool container = computed.display != DISPLAY_INLINE
            && computed.display != DISPLAY_CONTENTS;
        int basis = computed_style_positioning_width(bridge, at, box,
                                                     flow_width);
        *containing_width = basis;
        if (box != NULL && (container || at == node)) {
            int left = 0, right = 0;
            (void) style_length_resolve(bridge->stylesheet,
                                        computed.padding.left, basis, &left);
            (void) style_length_resolve(bridge->stylesheet,
                                        computed.padding.right, basis,
                                        &right);
            int64_t width = (int64_t) box->client_width
                - (left > 0 ? left : 0) - (right > 0 ? right : 0);
            flow_width = width > 0 ? (int) width : 0;
        }
        *content_width = flow_width;
    }
    *result = computed;
    return true;
}

/* `served`, a style `cache` answered for `node` (with the widths of a
   used-geometry read when `containing_width` is given), against the fresh
   walk; `consulted` is what the cache says of its dependence on container
   geometry. */
static void computed_style_verify_served(DomBridge *bridge,
                                         CacheVerifyCache cache,
                                         lxb_dom_node_t *node,
                                         const ComputedStyle *served,
                                         bool consulted,
                                         const int *containing_width,
                                         const int *content_width)
{
    CacheVerifyFrame frame;
    if (bridge->stylesheet == NULL
        || !cache_verify_enter(bridge->stylesheet, &frame)) return;
    /* The walk leaves the unit basis as it found it. */
    StyleResolveScratch *scratch = bridge->stylesheet->resolve_scratch;
    int inline_basis = scratch->container_inline_basis;
    int block_basis = scratch->container_block_basis;
    bool basis_active = scratch->container_basis_active;
    ComputedStyle fresh;
    int fresh_containing = 0, fresh_content = 0;
    bool judged = computed_style_verify_fresh(
        bridge, node, &fresh, containing_width != NULL, &fresh_containing,
        &fresh_content);
    scratch->container_inline_basis = inline_basis;
    scratch->container_block_basis = block_basis;
    scratch->container_basis_active = basis_active;
    cache_verify_leave(bridge->stylesheet, &frame);
    if (!judged || frame.unusable) {
        cache_verify_skipped(cache);
        return;
    }
    cache_verify_checked(cache);
    if (!cache_verify_styles_equal(served, &fresh)) {
        char fields[384];
        cache_verify_style_fields(served, &fresh, fields, sizeof(fields));
        cache_verify_mismatch(cache == CACHE_VERIFY_GEOMETRY
                                  ? CACHE_VERIFY_RING : cache,
                              node, "style", "%s", fields);
    }
    if (frame.consulted && !consulted)
        cache_verify_mismatch(cache == CACHE_VERIFY_GEOMETRY
                                  ? CACHE_VERIFY_RING : cache,
                              node, "deps", "container");
    if (containing_width != NULL
        && (*containing_width != fresh_containing
            || *content_width != fresh_content))
        cache_verify_mismatch(cache, node, "widths",
                              "served=%d/%d fresh=%d/%d", *containing_width,
                              *content_width, fresh_containing,
                              fresh_content);
}

/* Whether no element from `parent` up resolves display:none, straight from
   the sheet; false with *judged clear when the chain is longer than a walk
   takes. */
static bool computed_style_verify_rendered(DomBridge *bridge,
                                           lxb_dom_node_t *parent,
                                           bool *judged)
{
    lxb_dom_node_t *ancestors[64];
    size_t count = 0;
    lxb_dom_node_t *above = parent;
    for (; above != NULL && count < 64;
         above = document_flat_parent(above)) {
        if (above->type == LXB_DOM_NODE_TYPE_ELEMENT)
            ancestors[count++] = above;
    }
    *judged = above == NULL;
    if (!*judged) return false;
    ComputedStyle computed = {0};
    bool have_parent = false, rendered = true;
    while (count != 0 && rendered) {
        computed = style_for_node(bridge->stylesheet, ancestors[--count],
                                  have_parent ? &computed : NULL);
        have_parent = true;
        rendered = computed.display != DISPLAY_NONE;
    }
    return rendered;
}
#endif

/* Whether a trial read has seen container geometry consulted. */
static bool computed_style_trial_spent(const DomBridge *bridge)
{
    return bridge->computed_style_trial
        && bridge->stylesheet->container_consults
               != bridge->computed_style_trial_consults;
}

/* `node`'s computed style through the ring. *consulted (when given) says
   whether it depends on container geometry (the CHAIN bit). Taking a
   retained style that does counts as a consultation, as resolving it would
   (so a caller can watch the sheet's container_consults around a read
   whatever the ring held). During a trial read (computed_style_trial) the
   walk stops at the first consultation, writing nothing resolved after
   it: *result is then incomplete and the caller sees the count move. */
static bool bridge_computed_style(DomBridge *bridge,
                                  lxb_dom_node_t *node, ComputedStyle *result,
                                  int *containing_width, int *content_width,
                                  bool *consulted)
{
    struct ComputedStyleCacheEntry *cache =
        bridge_computed_style_cache(bridge);
    const uint32_t epoch = bridge->computed_style_cache.epoch;
    Stylesheet *sheet = (Stylesheet *) bridge->stylesheet;
    if (cache != NULL && containing_width == NULL) {
        const struct ComputedStyleCacheEntry *hit =
            computed_style_cache_find(bridge, node);
        if (hit != NULL && hit->stamp == epoch) {
            computed_style_cache_touch(bridge, hit);
            *result = hit->style;
            if ((hit->consulted & COMPUTED_STYLE_CONSULTED_CHAIN) != 0)
                sheet->container_consults++;
            if (consulted != NULL)
                *consulted = (hit->consulted
                              & COMPUTED_STYLE_CONSULTED_CHAIN) != 0;
            /* A hit skips style_for_node's per-node unit basis setup.
               Inline units may exist without the authored-sheet flag. */
            style_container_units_for_node(
                (Stylesheet *) bridge->stylesheet, node, PSEUDO_NONE);
            bridge->computed_style_cache.hits++;
#ifndef TILEFINCH_NO_TRACE
            computed_style_verify_served(
                bridge, CACHE_VERIFY_RING, node, result,
                (hit->consulted & COMPUTED_STYLE_CONSULTED_CHAIN) != 0,
                NULL, NULL);
#endif
            return true;
        }
    }
    /* Inheritance follows the flat tree: a slotted element takes its
       inherited values from its slot. */
    lxb_dom_node_t *ancestors[64];
    size_t count = 0;
    lxb_dom_node_t *above = node;
    for (; above != NULL && count < 64;
         above = document_flat_parent(above)) {
        if (above->type == LXB_DOM_NODE_TYPE_ELEMENT) ancestors[count++] = above;
    }
    /* A chain the bound cut resolves its top without a parent style. */
    while (above != NULL && above->type != LXB_DOM_NODE_TYPE_ELEMENT)
        above = document_flat_parent(above);
    __typeof__(bridge->computed_style_cache) *state =
        &bridge->computed_style_cache;
    if (above != NULL) state->geometry_off = true;
    bool records = cache != NULL && !state->geometry_off;
    /* A used-geometry read of an element whose style is valid in this
       epoch needs its ancestors only for their padding and whether they
       are containing blocks: the geometry records hold exactly that. With
       container states recorded, the walk's padding units can depend on
       which ancestors it had to resolve (style_for_node restores the unit
       basis it found), so such a page keeps the walk. */
    if (records && containing_width != NULL
        && !style_container_layout_state_present(bridge->stylesheet)) {
        const struct ComputedStyleCacheEntry *hit =
            computed_style_cache_find(bridge, node);
        if (hit != NULL && hit->stamp == epoch
            && bridge_computed_style_record_geometry(
                   bridge, ancestors, count, &hit->style,
                   containing_width, content_width)) {
            computed_style_cache_touch(bridge, hit);
            *result = hit->style;
            if ((hit->consulted & COMPUTED_STYLE_CONSULTED_CHAIN) != 0)
                sheet->container_consults++;
            if (consulted != NULL)
                *consulted = (hit->consulted
                              & COMPUTED_STYLE_CONSULTED_CHAIN) != 0;
            state->hits++;
            state->geometry_hits++;
#ifndef TILEFINCH_NO_TRACE
            computed_style_verify_served(
                bridge, CACHE_VERIFY_GEOMETRY, node, result,
                (hit->consulted & COMPUTED_STYLE_CONSULTED_CHAIN) != 0,
                containing_width, content_width);
#endif
            return true;
        }
    }
#ifndef TILEFINCH_NO_TRACE
    /* A retained style went into this walk's result. */
    bool verify_ring = false;
#endif
    ComputedStyle computed = {0};
    /* computed_style_parent_key(&computed), while have_parent. */
    uint64_t computed_key = 0;
    bool have_parent = false;
    /* `computed` depends on container geometry (the CHAIN bit). */
    bool chain = false;
    const LayoutDocument *settled = js_rt_bridge_layout(bridge);
    int flow_width = settled == NULL ? 0 : settled->width;
    /* var() lookups resolve by matching custom-property rules up the
       ancestor chain. A layout build memoizes them per build; this keeps
       them across reads under the cache's validity (see above). Lending
       allocates nothing: the first var() lookup creates the table. */
    state->variables.budget = bridge->budget;
    bool variable_cache = cache != NULL && style_variable_cache_attach(
        (Stylesheet *) bridge->stylesheet, &state->variables);
    /* Without geometry, start from the nearest ancestor known valid in
       this epoch. */
    if (cache != NULL && containing_width == NULL) {
        for (size_t at = 1; at < count; at++) {
            const struct ComputedStyleCacheEntry *hit =
                computed_style_cache_find(bridge, ancestors[at]);
            if (hit == NULL || hit->stamp != epoch) continue;
            computed_style_cache_touch(bridge, hit);
            computed = hit->style;
            computed_key = hit->key;
            chain = (hit->consulted & COMPUTED_STYLE_CONSULTED_CHAIN) != 0;
            if (chain) sheet->container_consults++;
            have_parent = true;
            bridge->computed_style_cache.hits++;
#ifndef TILEFINCH_NO_TRACE
            verify_ring = true;
#endif
            count = at;
            break;
        }
    }
    if (computed_style_trial_spent(bridge)) count = 0;
    while (count != 0) {
        lxb_dom_node_t *at = ancestors[--count];
        struct ComputedStyleCacheEntry *hit = cache == NULL ? NULL
            : computed_style_cache_find(bridge, at);
        /* An entry from an earlier epoch still holds when the parent
           style it was resolved from is the parent's current style: its
           own inputs are unchanged unless a drop removed it. */
        uint64_t parent_key = cache == NULL ? 0 : have_parent ? computed_key
            : computed_style_parent_key(NULL);
        if (hit != NULL
            && (hit->stamp == epoch || hit->parent_key == parent_key)) {
            /* Valid in this epoch: its CHAIN bit was set against the parent
               it was validated with; or revalidated by its parent's key
               now: recomputed from its own bit and the current parent. */
            bool held = (hit->consulted
                         & (hit->stamp == epoch
                            ? COMPUTED_STYLE_CONSULTED_OWN
                              | COMPUTED_STYLE_CONSULTED_CHAIN
                            : COMPUTED_STYLE_CONSULTED_OWN)) != 0;
            if (held) sheet->container_consults++;
            if (computed_style_trial_spent(bridge)) break;
            computed_style_cache_touch(bridge, hit);
            computed = hit->style;
            computed_key = hit->key;
            chain = chain || held;
            hit->consulted = (uint8_t) ((hit->consulted
                                         & COMPUTED_STYLE_CONSULTED_OWN)
                | (chain ? COMPUTED_STYLE_CONSULTED_CHAIN : 0u));
            hit->stamp = epoch;
            style_container_units_for_node(
                (Stylesheet *) bridge->stylesheet, at, PSEUDO_NONE);
            bridge->computed_style_cache.hits++;
#ifndef TILEFINCH_NO_TRACE
            verify_ring = true;
#endif
        } else {
            /* Each inherited style can run a substantial selector scan.
               Native calls do not hit VM opcode polls, so service the
               existing bounded task watchdog between ancestors rather than
               hiding the whole chain inside one uninterruptible
               getComputedStyle call. */
            if (bridge->host != NULL
                && !js_rt_runtime_native_checkpoint(bridge->host)) {
                if (variable_cache)
                    style_variable_cache_detach(
                        (Stylesheet *) bridge->stylesheet, &state->variables);
                return false;
            }
            const uint32_t consults = sheet->container_consults;
            computed = style_for_node(bridge->stylesheet, at,
                                      have_parent ? &computed : NULL);
            bool own = sheet->container_consults != consults;
            if (computed_style_trial_spent(bridge)) break;
            chain = chain || own;
            uint8_t bits = (uint8_t) ((own ? COMPUTED_STYLE_CONSULTED_OWN : 0u)
                | (chain ? COMPUTED_STYLE_CONSULTED_CHAIN : 0u));
            bridge->computed_style_cache.misses++;
            if (cache != NULL) computed_key = computed_style_parent_key(&computed);
            if (hit != NULL) {
                /* A stale entry is refreshed in place. */
                computed_style_cache_touch(bridge, hit);
                hit->style = computed;
                hit->parent_key = parent_key;
                hit->key = computed_key;
                hit->stamp = epoch;
                hit->consulted = bits;
            } else if (cache != NULL) {
                size_t slot = computed_style_cache_victim(bridge);
                computed_style_cache_remove(bridge, slot);
                cache[slot].node = at;
                cache[slot].style = computed;
                cache[slot].parent_key = parent_key;
                cache[slot].key = computed_key;
                cache[slot].stamp = epoch;
                cache[slot].consulted = bits;
                size_t bucket = computed_style_cache_bucket(at);
                state->links[slot] = state->buckets[bucket];
                state->buckets[bucket] = (uint8_t) (slot + 1u);
                state->filled[slot / 8u] |= (uint8_t) (1u << (slot % 8u));
            }
        }
        if (records) computed_style_geometry_store(bridge, at, &computed);
        have_parent = true;
        /* Only geometry readers need this work. Resolve each ancestor's
           padding while its cascade is already in hand; cancellation stays
           on the single checked walk above. No scratch styles or second
           selector pass are needed for nested percentage padding. */
        if (containing_width != NULL && settled != NULL) {
            const LayoutNodeBox *box = layout_box_for_node(settled, at);
            /* An inline box or a display: contents element is not a
               containing block: percentages inside it refer to the nearest
               block container, so it passes the width through unchanged. */
            bool container = computed.display != DISPLAY_INLINE
                && computed.display != DISPLAY_CONTENTS;
            int basis = computed_style_positioning_width(
                bridge, at, box, flow_width);
            *containing_width = basis;
            if (box != NULL && (container || at == node)) {
                int left = 0, right = 0;
                (void) style_length_resolve(bridge->stylesheet,
                    computed.padding.left, basis, &left);
                (void) style_length_resolve(bridge->stylesheet,
                    computed.padding.right, basis, &right);
                int64_t width = (int64_t) box->client_width
                    - (left > 0 ? left : 0) - (right > 0 ? right : 0);
                flow_width = width > 0 ? (int) width : 0;
            }
            *content_width = flow_width;
        }
    }
    if (variable_cache)
        style_variable_cache_detach((Stylesheet *) bridge->stylesheet,
                                    &state->variables);
    *result = computed;
    if (consulted != NULL) *consulted = chain;
#ifndef TILEFINCH_NO_TRACE
    /* A walk a trial stopped holds no answer. */
    if (verify_ring && !computed_style_trial_spent(bridge))
        computed_style_verify_served(bridge, CACHE_VERIFY_RING, node, result,
                                     chain, containing_width, content_width);
#endif
    return true;
}

static bool svg_presentation_attribute_relevant(
    lxb_dom_node_t *node, const char *property, size_t length)
{
    if (node == NULL || property == NULL || node->ns != LXB_NS_SVG) {
        return false;
    }
    size_t tag_length = 0;
    const char *tag = document_element_name(node, &tag_length);
#define SVG_TAG(wanted) \
    (tag != NULL && tag_length == sizeof(wanted) - 1u \
     && strncasecmp(tag, (wanted), sizeof(wanted) - 1u) == 0)
#define SVG_PROP(wanted) js_rt_property_name_equal( \
    property, length, (wanted), sizeof(wanted) - 1u)
    bool text = SVG_TAG("text") || SVG_TAG("tspan") || SVG_TAG("textPath");
    bool graphics = SVG_TAG("g") || SVG_TAG("path") || SVG_TAG("rect")
        || SVG_TAG("circle") || SVG_TAG("ellipse") || SVG_TAG("line")
        || SVG_TAG("polyline") || SVG_TAG("polygon") || text;
    if (SVG_PROP("display") || SVG_PROP("visibility")) return graphics;
    if (SVG_PROP("clip-path") || SVG_PROP("clip-rule")
        || SVG_PROP("color") || SVG_PROP("cursor")
        || SVG_PROP("fill") || SVG_PROP("fill-opacity")
        || SVG_PROP("fill-rule")
        || SVG_PROP("filter") || SVG_PROP("mask")
        || SVG_PROP("opacity") || SVG_PROP("pointer-events")
        || SVG_PROP("stroke") || SVG_PROP("stroke-dasharray")
        || SVG_PROP("stroke-dashoffset") || SVG_PROP("stroke-linecap")
        || SVG_PROP("stroke-linejoin") || SVG_PROP("stroke-miterlimit")
        || SVG_PROP("stroke-opacity") || SVG_PROP("stroke-width")
        || SVG_PROP("transform") || SVG_PROP("vector-effect")) {
        return graphics;
    }
    if (SVG_PROP("direction") || SVG_PROP("font-family")
        || SVG_PROP("font-size") || SVG_PROP("font-size-adjust")
        || SVG_PROP("font-stretch") || SVG_PROP("font-style")
        || SVG_PROP("font-variant") || SVG_PROP("font-weight")
        || SVG_PROP("letter-spacing") || SVG_PROP("text-anchor")
        || SVG_PROP("text-decoration") || SVG_PROP("text-overflow")
        || SVG_PROP("text-rendering") || SVG_PROP("unicode-bidi")
        || SVG_PROP("white-space") || SVG_PROP("word-spacing")
        || SVG_PROP("writing-mode") || SVG_PROP("alignment-baseline")
        || SVG_PROP("baseline-shift") || SVG_PROP("dominant-baseline")
        || SVG_PROP("glyph-orientation-vertical")) return text;
    if (SVG_PROP("overflow")) return SVG_TAG("svg");
    if (SVG_PROP("cx") || SVG_PROP("cy") || SVG_PROP("r")) {
        return SVG_TAG("circle");
    }
    if (SVG_PROP("rx") || SVG_PROP("ry") || SVG_PROP("x")
        || SVG_PROP("y") || SVG_PROP("width") || SVG_PROP("height")) {
        return SVG_TAG("rect");
    }
    if (SVG_PROP("d")
        || SVG_PROP("marker-start") || SVG_PROP("marker-mid")
        || SVG_PROP("marker-end") || SVG_PROP("paint-order")
        || SVG_PROP("shape-rendering")) return SVG_TAG("path");
    if (SVG_PROP("stop-color") || SVG_PROP("stop-opacity")) {
        return SVG_TAG("stop");
    }
    if (SVG_PROP("flood-color") || SVG_PROP("flood-opacity")) {
        return SVG_TAG("feFlood");
    }
    if (SVG_PROP("lighting-color")) {
        return SVG_TAG("feDiffuseLighting")
            || SVG_TAG("feSpecularLighting");
    }
    if (SVG_PROP("color-interpolation")) {
        return SVG_TAG("linearGradient") || SVG_TAG("radialGradient");
    }
    if (SVG_PROP("color-interpolation-filters")) return SVG_TAG("filter");
    if (SVG_PROP("mask-type")) return SVG_TAG("mask");
    if (SVG_PROP("image-rendering")) return SVG_TAG("image");
    return false;
#undef SVG_PROP
#undef SVG_TAG
}

/* Write a scaled integer as the shortest decimal with at most three
   fractional digits: 2000/1000 -> "2", 1536/512 -> "3", 171/512 -> "0.334". */
static void computed_style_format_scaled(char *output, size_t output_size,
                                         unsigned long value,
                                         unsigned long scale)
{
    unsigned long whole = value / scale;
    unsigned long thousandths =
        ((value % scale) * 1000ul + scale / 2ul) / scale;
    if (thousandths >= 1000ul) {
        whole++;
        thousandths = 0;
    }
    if (thousandths == 0) {
        snprintf(output, output_size, "%lu", whole);
        return;
    }
    char digits[4];
    snprintf(digits, sizeof(digits), "%03lu", thousandths);
    size_t length = 3;
    while (length > 0 && digits[length - 1] == '0') digits[--length] = '\0';
    snprintf(output, output_size, "%lu.%s", whole, digits);
}

/* A length as the cascade kept it: pixels, or a percentage when `percent`
   is set. An integral percentage is its plain number; a fractional one
   (33.333%) stays tagged in 16.16 fixed point (parse_dimension_length),
   and a calc() is a tagged program of `sheet`. */
void computed_style_format_length(char *output, size_t output_size,
                                  const Stylesheet *sheet, int length,
                                  bool percent)
{
    if (length >= STYLE_LENGTH_PROGRAM_TAG
        && length <= STYLE_LENGTH_PROGRAM_END) {
        /* A linear program is A px + B %, read from its values against
           0, 50000 and 100000 px (B to a thousandth of a percent), and
           serializes as Chrome's calc(); any other (min(), clamp())
           gives its value against a zero basis. */
        int zero = 0, half = 0, full = 0;
        if (!style_length_resolve(sheet, length, 0, &zero)) zero = 0;
        if (percent && style_length_resolve(sheet, length, 50000, &half)
            && style_length_resolve(sheet, length, 100000, &full)
            && full != zero && abs(2 * half - zero - full) <= 1) {
            long thousandths = (long) full - zero;
            char digits[24];
            computed_style_format_scaled(
                digits, sizeof(digits),
                (unsigned long) (thousandths < 0 ? -thousandths
                                                 : thousandths), 1000ul);
            if (zero == 0)
                snprintf(output, output_size, "%s%s%%",
                         thousandths < 0 ? "-" : "", digits);
            else
                snprintf(output, output_size, "calc(%s%s%% %c %dpx)",
                         thousandths < 0 ? "-" : "", digits,
                         zero < 0 ? '-' : '+', zero < 0 ? -zero : zero);
            return;
        }
        snprintf(output, output_size, "%dpx", zero);
        return;
    }
    if (percent && length >= STYLE_LENGTH_PERCENT_TAG
        && length <= STYLE_LENGTH_PERCENT_END) {
        long q16 = (long) length - STYLE_LENGTH_PERCENT_TAG
                   - STYLE_LENGTH_PERCENT_BIAS;
        char digits[24];
        computed_style_format_scaled(digits, sizeof(digits),
                                     (unsigned long) (q16 < 0 ? -q16 : q16),
                                     (unsigned long) STYLE_MATH_Q16);
        snprintf(output, output_size, "%s%s%%", q16 < 0 ? "-" : "", digits);
        return;
    }
    snprintf(output, output_size, "%d%s", length, percent ? "%" : "px");
}

/* The properties js_computed_style_get() resolves for an ordinary rendered
   element, in strcmp order. This one table answers every CSSOM question about
   the *set* of supported properties -- `name in style`, `length`, `item()`,
   iteration -- so membership can never drift from a second list kept in
   script. `longhand` is false for shorthands and legacy aliases, which are
   attributes of the declaration but are not enumerated.

   It lives in read-only data rather than the realm heap: script asks for the
   enumeration only when a page actually enumerates a computed style, which is
   rare, and asks membership questions without materializing anything.

   tests/suites/foundation_document.inc requires every entry to resolve to a
   non-empty value; add a name here only together with its serializer. */
enum {
    /* Resolved from retained authored text or a shared initial value rather
       than a ComputedStyle field. */
    CSP_SPARSE_SCROLL = 1u << 0,
    CSP_SPARSE_MODERN = 1u << 1,
    /* A used value: needs a layout even when none has been built yet. */
    CSP_USED_GEOMETRY = 1u << 2,
    /* Resolves from the current DOM and cascade alone, so a pending DOM
       mutation does not have to be laid out first. Never a property whose
       value is a used size or depends on a box. */
    CSP_STYLE_ONLY    = 1u << 3
};

#include "style_sparse_properties.h"

typedef enum {
#define X(id, name, longhand, flags) CSP_##id,
    COMPUTED_STYLE_PROPERTIES(X)
#undef X
    CSP_COUNT,
    /* Not a registered property: a custom property, an SVG presentation
       attribute, or a name nothing supports. */
    CSP_NONE = CSP_COUNT
} ComputedStylePropertyId;

typedef struct {
    const char *name;
    bool longhand;
    uint8_t flags;
} ComputedStyleProperty;

static const ComputedStyleProperty computed_style_properties[] = {
#define X(id, name, longhand, flags) { name, longhand, flags },
    COMPUTED_STYLE_PROPERTIES(X)
#undef X
};

#define COMPUTED_STYLE_PROPERTY_COUNT \
    (sizeof(computed_style_properties) / sizeof(computed_style_properties[0]))

static ComputedStylePropertyId computed_style_property_find(
    const char *name)
{
    size_t low = 0, high = COMPUTED_STYLE_PROPERTY_COUNT;
    while (low < high) {
        size_t middle = low + (high - low) / 2u;
        int order = strcmp(name, computed_style_properties[middle].name);
        if (order == 0) return (ComputedStylePropertyId) middle;
        if (order < 0) high = middle;
        else low = middle + 1u;
    }
    return CSP_NONE;
}

static bool computed_style_transition_id(ComputedStylePropertyId id)
{
    return (id >= CSP_ANIMATION && id <= CSP_ANIMATION_TIMING_FUNCTION)
        || id == CSP_TRANSITION || id == CSP_TRANSITION_DELAY
        || id == CSP_TRANSITION_DURATION || id == CSP_TRANSITION_PROPERTY
        || id == CSP_TRANSITION_TIMING_FUNCTION;
}

/* The animation declarations `id` reads, or a transition kind for none. */
static StyleTransitionKind computed_animation_kind(ComputedStylePropertyId id)
{
    switch (id) {
    case CSP_ANIMATION: return STYLE_ANIMATION_SHORTHAND;
    case CSP_ANIMATION_DELAY: return STYLE_ANIMATION_DELAY;
    case CSP_ANIMATION_DIRECTION: return STYLE_ANIMATION_DIRECTION;
    case CSP_ANIMATION_DURATION: return STYLE_ANIMATION_DURATION;
    case CSP_ANIMATION_FILL_MODE: return STYLE_ANIMATION_FILL;
    case CSP_ANIMATION_ITERATION_COUNT: return STYLE_ANIMATION_ITERATIONS;
    case CSP_ANIMATION_NAME: return STYLE_ANIMATION_NAME;
    case CSP_ANIMATION_PLAY_STATE: return STYLE_ANIMATION_PLAY_STATE;
    case CSP_ANIMATION_TIMELINE: return STYLE_ANIMATION_TIMELINE;
    case CSP_ANIMATION_TIMING_FUNCTION: return STYLE_ANIMATION_TIMING;
    default: return STYLE_TRANSITION_SHORTHAND;
    }
}

/* Computed times serialize in seconds, as browsers do: 300ms is 0.3s. */
static size_t computed_transition_time(double ms, char *output, size_t size)
{
    int written = snprintf(output, size, "%gs", ms / 1000.0);
    return written < 0 ? 0 : (size_t) written;
}

/* Appends `text` to the transition value being built, counting bytes past
   `size` so a first pass can measure the whole value. */
static void computed_transition_append(char *output, size_t size,
                                       size_t *used, const char *text)
{
    size_t length = strlen(text);
    if (*used < size) {
        size_t copied = length < size - *used ? length : size - *used - 1u;
        memcpy(output + *used, text, copied);
        output[*used + copied] = '\0';
    }
    *used += length;
}

/* Serializes transition longhand or shorthand `id` into `output` (which
   may be NULL when `size` is 0) and returns its length, as snprintf does:
   a value with long linear() easings is measured, then built in full. */
static size_t computed_transition_value(ComputedStylePropertyId id,
                                        const StyleTransitionComputed *t,
                                        char *output, size_t size)
{
    size_t used = 0;
    if (size != 0) output[0] = '\0';
    unsigned count = id == CSP_TRANSITION_DELAY ? t->delay_count
        : id == CSP_TRANSITION_DURATION ? t->duration_count
        : id == CSP_TRANSITION_TIMING_FUNCTION ? t->timing_count
        : t->property_count;
    for (unsigned i = 0; i < count; i++) {
        char time[40];
        if (i != 0) computed_transition_append(output, size, &used, ", ");
        if (id == CSP_TRANSITION_DELAY) {
            computed_transition_time(t->delay_ms[i], time, sizeof(time));
            computed_transition_append(output, size, &used, time);
        } else if (id == CSP_TRANSITION_DURATION) {
            computed_transition_time(t->duration_ms[i], time, sizeof(time));
            computed_transition_append(output, size, &used, time);
        } else if (id == CSP_TRANSITION_TIMING_FUNCTION) {
            computed_transition_append(output, size, &used,
                                       style_transition_timing(t, i));
        } else if (id == CSP_TRANSITION_PROPERTY) {
            computed_transition_append(output, size, &used,
                                       t->properties[i]);
        } else {
            /* The shorthand pairs each property with the other lists,
               which repeat to its length. */
            double duration = t->duration_ms[i % t->duration_count];
            double delay = t->delay_ms[i % t->delay_count];
            const char *easing =
                style_transition_timing(t, i % t->timing_count);
            /* Initial values are left out, but for one that says all. */
            bool eased = strcmp(easing, "ease") != 0;
            bool named = strcmp(t->properties[i], "all") != 0
                || (!eased && duration == 0.0 && delay == 0.0);
            size_t from = used;
            if (named)
                computed_transition_append(output, size, &used,
                                           t->properties[i]);
            if (duration != 0.0 || delay != 0.0) {
                computed_transition_time(duration, time, sizeof(time));
                if (used != from)
                    computed_transition_append(output, size, &used, " ");
                computed_transition_append(output, size, &used, time);
            }
            if (eased) {
                if (used != from)
                    computed_transition_append(output, size, &used, " ");
                computed_transition_append(output, size, &used, easing);
            }
            if (delay != 0.0) {
                computed_transition_time(delay, time, sizeof(time));
                computed_transition_append(output, size, &used, " ");
                computed_transition_append(output, size, &used, time);
            }
        }
    }
    return used;
}

enum { TRANSITION_LIVE = 1, TRANSITION_HISTORICAL };

/* Whether nothing has shown or read `node`'s style yet: no box in the
   page's last whole layout and no retained style. Text-level elements have
   no box of their own to miss. */
__attribute__((noinline))
static bool bridge_style_unseen(DomBridge *bridge, lxb_dom_node_t *node)
{
    const LayoutDocument *layout = js_rt_bridge_layout(bridge);
    if (layout == NULL || node->ns != LXB_NS_HTML
        || node->local_name == LXB_TAG_OPTION
        || layout_box_for_node(layout, node) != NULL
        || (bridge->computed_style_cache.entries != NULL
            && computed_style_cache_find(bridge, node) != NULL)) return false;
    ComputedStyle style;
    return bridge_computed_style(bridge, node, &style, NULL, NULL, NULL)
        && style.display != DISPLAY_INLINE;
}

/* __tilefinchTransitionSnapshot(handle, names, probe, historical) ->
   [properties, durations_ms, delays_ms, values, rendered, unseen]:
   transitions whose delay plus duration is positive (empty when there are
   none) and the computed values of names, resolved without a synchronous
   layout. The watcher needs those values while no transition applies too: a
   class can bring the transition and the new value together. */
/* Whether `at` resolves display:none (*hidden). A style the cache already
   validated in this epoch is read in place; a miss resolves and caches the
   chain above it. False when the cascade was interrupted. */
static bool bridge_transition_display_none(DomBridge *bridge, bool style_cache,
                                           lxb_dom_node_t *at, bool *hidden)
{
    const struct ComputedStyleCacheEntry *hit = style_cache
        ? computed_style_cache_find(bridge, at) : NULL;
    if (hit != NULL && hit->stamp == bridge->computed_style_cache.epoch) {
        *hidden = hit->style.display == DISPLAY_NONE;
#ifndef TILEFINCH_NO_TRACE
        computed_style_verify_served(
            bridge, CACHE_VERIFY_RING, at, &hit->style,
            (hit->consulted & COMPUTED_STYLE_CONSULTED_CHAIN) != 0, NULL,
            NULL);
#endif
        return true;
    }
    ComputedStyle style;
    if (!bridge_computed_style(bridge, at, &style, NULL, NULL, NULL))
        return false;
    *hidden = style.display == DISPLAY_NONE;
    return true;
}

/* The walk is bounded like the tree the layout takes. */
bool js_rt_bridge_node_undisplayed(DomBridge *bridge, lxb_dom_node_t *node)
{
    if (bridge == NULL || bridge->stylesheet == NULL) return false;
    const bool style_cache = bridge_computed_style_cache(bridge) != NULL;
    for (unsigned depth = 0; node != NULL && depth < 256;
         depth++, node = document_flat_parent(node)) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT
            || document_node_is_shadow_carrier(node)) continue;
        bool hidden = false;
        if (!bridge_transition_display_none(bridge, style_cache, node,
                                            &hidden)) return false;
        if (hidden) return true;
    }
    return false;
}

bool js_rt_bridge_node_shown(DomBridge *bridge, lxb_dom_node_t *node)
{
    if (bridge->stylesheet == NULL) return true;
    const LayoutDocument *layout = js_rt_bridge_layout(bridge);
    const bool style_cache = bridge_computed_style_cache(bridge) != NULL;
    lxb_dom_node_t *top = NULL;
    lxb_dom_node_t *at = node;
    unsigned depth = 0;
    for (; at != NULL && depth < 256; depth++, at = document_flat_parent(at)) {
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT
            || document_node_is_shadow_carrier(at)) continue;
        if (layout_box_for_node(layout, at) != NULL) break;
        top = at;
    }
    if (top == NULL) return true;
    /* What the layout left out right below a box is most likely the hidden
       one, and needs no style but its own. */
    bool hidden = false;
    const lxb_dom_node_t *above = document_flat_parent(top);
    const struct ComputedStyleCacheEntry *known = !style_cache || above == NULL
        ? NULL : computed_style_cache_find(bridge, above);
    if (known == NULL || known->stamp != bridge->computed_style_cache.epoch) {
        /* Only display: inherit asks the parent, and it cannot say none
           without one: an element whose own rules hide it is answered
           before the styles of all its ancestors are. */
        ComputedStyle own = style_for_node(bridge->stylesheet, top, NULL);
        if (own.display == DISPLAY_NONE && !computed_style_trial_spent(bridge))
            return false;
    }
    if (!bridge_transition_display_none(bridge, style_cache, top, &hidden))
        return true;
    for (; !hidden && node != top; node = document_flat_parent(node))
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && !document_node_is_shadow_carrier(node)
            && !bridge_transition_display_none(bridge, style_cache, node,
                                               &hidden)) return true;
    return !hidden;
}

void js_rt_bridge_keep_shown_generation(DomBridge *bridge)
{
    computed_style_inputs_capture(bridge, &bridge->shown_memo.inputs);
    bridge->shown_memo.content_generation =
        bridge->document->content_generation;
}

uint32_t js_rt_bridge_shown_generation(DomBridge *bridge)
{
    if (bridge->shown_memo.generation == 0
        || bridge->shown_memo.content_generation
            != bridge->document->content_generation
        || !computed_style_inputs_hold(bridge, &bridge->shown_memo.inputs)) {
        /* The layout this waits for is what can show or hide anything. */
        if (bridge->shown_memo.generation != 0
            && bridge->relayout_dirty != NULL && *bridge->relayout_dirty
            && js_rt_bridge_layout(bridge) != NULL)
            return bridge->shown_memo.generation;
        js_rt_bridge_keep_shown_generation(bridge);
        if (++bridge->shown_memo.generation == 0)
            bridge->shown_memo.generation = 1;
    }
    return bridge->shown_memo.generation;
}

/* The cascade's transitions for the element, and whether one can run. */
static bool bridge_transition_applies(DomBridge *bridge, lxb_dom_node_t *node,
                                      StyleTransitionComputed *transition)
{
    (void) style_transition_computed_untimed(bridge->stylesheet, node,
                                             PSEUDO_NONE, transition);
    for (unsigned i = 0; i < transition->property_count; i++) {
        double duration =
            transition->duration_ms[i % transition->duration_count];
        double delay = transition->delay_ms[i % transition->delay_count];
        if ((duration > 0.0 ? duration : 0.0) + delay > 0.0
            && strcmp(transition->properties[i], "none") != 0) return true;
    }
    return false;
}

/* The next element in `node`'s sibling list from `node` itself, past the
   shadow carrier a host holds among its children. */
static lxb_dom_node_t *bridge_light_element(lxb_dom_node_t *node)
{
    while (node != NULL && (node->type != LXB_DOM_NODE_TYPE_ELEMENT
                            || document_node_is_shadow_carrier(node)))
        node = node->next;
    return node;
}

/* __tilefinchTransitionDiscover(handle, limit) -> [visited, ...handles]:
   the descendant elements of the handle's element to which a transition
   applies, walking the light tree in document order and visiting at most
   `limit`. Wrapping each visited node in script cost more than the cascade
   reads, and left a wrapper per descendant of every listener's target. */
JS_RT_GUARDED_NATIVE(, js_transition_discover)(JSContext *context, JSValueConst this_value,
                               int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 2)
        return JS_ThrowTypeError(context, "transition discover requires root and limit");
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *root = bridge != NULL
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    int32_t limit = 0;
    if (JS_ToInt32(context, &limit, argv[1]) < 0)
        return JS_EXCEPTION;
    JSValue found = JS_NewArray(context);
    if (JS_IsException(found)) return found;
    /* Entry 0 (the visit count) first, so the handles append and the
       array stays a fast array; it is overwritten below. */
    if (js_rt_define_index(context, found, 0, JS_NewInt32(context, 0)) < 0) {
        JS_FreeValue(context, found);
        return JS_EXCEPTION;
    }
    int32_t visited = 0;
    uint32_t count = 1;
    if (root != NULL && bridge->stylesheet != NULL) {
        lxb_dom_node_t *node = bridge_light_element(root->first_child);
        while (node != NULL && visited < limit) {
            visited++;
            StyleTransitionComputed transition;
            if (bridge_transition_applies(bridge, node, &transition)) {
                int64_t handle = js_rt_bridge_register_node(bridge, node);
                if (handle <= 0) {
                    JS_FreeValue(context, found);
                    return JS_ThrowRangeError(context, "node handle table full");
                }
                if (js_rt_define_index(context, found, count++,
                                         JS_NewInt64(context, handle)) < 0) {
                    JS_FreeValue(context, found);
                    return JS_EXCEPTION;
                }
            }
            lxb_dom_node_t *next = bridge_light_element(node->first_child);
            /* The depth this climbs was descended within `limit` visits. */
            while (next == NULL && node != root) {
                next = bridge_light_element(node->next);
                if (next == NULL) node = node->parent;
            }
            node = next;
        }
    }
    if (js_rt_define_index(context, found, 0,
                             JS_NewInt32(context, visited)) < 0) {
        JS_FreeValue(context, found);
        return JS_EXCEPTION;
    }
    return found;
}

JS_RT_GUARDED_NATIVE(, js_transition_snapshot)(JSContext *context,
                               JSValueConst this_value,
                               int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0 && bridge != NULL
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (bridge == NULL || bridge->stylesheet == NULL || node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return JS_NULL;
    bool unseen = bridge_style_unseen(bridge, node);
    /* The snapshot reads properties, durations and delays, never the
       easings, so they are not validated again or serialized. */
    StyleTransitionComputed transition;
    bool animated = bridge_transition_applies(bridge, node, &transition);
    /* Descendant discovery needs only the cascade's answer, not four
       temporary arrays or computed paint values for every visited node. */
    if (argc > 2 && JS_ToBool(context, argv[2]))
        return JS_NewBool(context, animated);
    JSValue result = JS_NewArray(context);
    JSValue properties = JS_NewArray(context);
    JSValue durations = JS_NewArray(context);
    JSValue delays = JS_NewArray(context);
    JSValue values = JS_NewArray(context);
    bool ok = !JS_IsException(result) && !JS_IsException(properties)
        && !JS_IsException(durations) && !JS_IsException(delays)
        && !JS_IsException(values);
    for (unsigned i = 0; ok && animated && i < transition.property_count;
         i++) {
        ok = js_rt_define_index(
                 context, properties, i,
                 JS_NewString(context, transition.properties[i])) >= 0
            && js_rt_define_index(
                 context, durations, i,
                 JS_NewFloat64(context, transition.duration_ms[
                     i % transition.duration_count])) >= 0
            && js_rt_define_index(
                 context, delays, i,
                 JS_NewFloat64(context, transition.delay_ms[
                     i % transition.delay_count])) >= 0;
    }
    uint32_t name_count = 0;
    if (ok && argc > 1) {
        ok = js_rt_array_length(context, argv[1], &name_count) >= 0;
    }
    if (name_count > 32) name_count = 32;
    /* Applies pending drops, so a stamp of this epoch is current. */
    const bool style_cache = ok && bridge_computed_style_cache(bridge) != NULL;
    bool hidden = false;
    bool interrupted = ok
        && !bridge_transition_display_none(bridge, style_cache, node, &hidden);
    bool rendered = !hidden;
    __typeof__(bridge->transition_ancestors_memo) *memo =
        &bridge->transition_ancestors_memo;
    uint64_t content_generation = bridge->document == NULL
        ? 0 : bridge->document->content_generation;
    if (ok && !interrupted && rendered && node->parent != NULL) {
        if (memo->parent == node->parent
            && memo->content_generation == content_generation
            && computed_style_inputs_hold(bridge, &memo->inputs)) {
            rendered = memo->rendered;
#ifndef TILEFINCH_NO_TRACE
            CacheVerifyFrame frame;
            if (cache_verify_enter(bridge->stylesheet, &frame)) {
                bool judged = false;
                bool fresh = computed_style_verify_rendered(
                    bridge, node->parent, &judged);
                cache_verify_leave(bridge->stylesheet, &frame);
                if (!judged || frame.unusable) {
                    cache_verify_skipped(CACHE_VERIFY_ANCESTORS);
                } else {
                    cache_verify_checked(CACHE_VERIFY_ANCESTORS);
                    if (fresh != rendered)
                        cache_verify_mismatch(
                            CACHE_VERIFY_ANCESTORS, node->parent, "value",
                            "kept=%d fresh=%d", (int) rendered, (int) fresh);
                }
            }
#endif
        } else {
            unsigned ancestors = 1;
            lxb_dom_node_t *at = node->parent;
            for (; at != NULL && ancestors < DOM_ROOT_NODE_ANCESTOR_LIMIT;
                 at = at->parent, ancestors++) {
                if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
                if (!bridge_transition_display_none(bridge, style_cache, at,
                                                    &hidden)) {
                    interrupted = true;
                    break;
                }
                if (hidden) { rendered = false; break; }
            }
            if (at != NULL && ancestors == DOM_ROOT_NODE_ANCESTOR_LIMIT)
                rendered = false;
            memo->parent = NULL;
            if (!interrupted && style_cache) {
                memo->parent = node->parent;
                computed_style_inputs_capture(bridge, &memo->inputs);
                memo->content_generation = content_generation;
                memo->rendered = rendered;
            }
        }
    }
    if (interrupted) {
        JS_FreeValue(context, result);
        JS_FreeValue(context, properties);
        JS_FreeValue(context, durations);
        JS_FreeValue(context, delays);
        JS_FreeValue(context, values);
        return js_rt_throw_task_interruption(
            context, "transition style interrupted");
    }
    uint8_t saved = bridge->transition_read;
    bridge->transition_read = argc > 3 && JS_ToBool(context, argv[3])
        ? TRANSITION_HISTORICAL : TRANSITION_LIVE;
    /* Styles read as they were start and stop no animation. */
    StyleAnimations *animations = document_animations(node);
    if (animations != NULL)
        animations->frozen =
            bridge->transition_read == TRANSITION_HISTORICAL;
    size_t animated_length = 0;
    bool decided = style_animation_text(bridge->stylesheet, node, PSEUDO_NONE,
                                        &animated_length) != NULL;
    for (uint32_t i = 0; ok && i < name_count; i++) {
        JSValue name = JS_GetPropertyUint32(context, argv[1], i);
        if (JS_IsException(name)) { ok = false; break; }
        JSValueConst arguments[2] = { argv[0], name };
        size_t length = 0;
        const char *text = JS_ToCStringLen(context, &length, name);
        /* An animation's own changes start no transition. */
        JSValue value = text == NULL ? JS_EXCEPTION
            : decided && style_animation_decides(bridge->stylesheet, node,
                                                 text, length)
                ? JS_NULL
                : js_computed_style_get(context, JS_UNDEFINED, 2, arguments);
        JS_FreeCString(context, text);
        JS_FreeValue(context, name);
        if (JS_IsException(value)) { ok = false; break; }
        ok = js_rt_define_index(context, values, i, value) >= 0;
    }
    bridge->transition_read = saved;
    if (animations != NULL)
        animations->frozen = saved == TRANSITION_HISTORICAL;
    /* js_rt_define_index consumes its value whether or not the insertion
       succeeds, so a list is released here only if it was never offered. */
    JSValue *lists[4] = { &properties, &durations, &delays, &values };
    for (uint32_t i = 0; i < 4; i++) {
        JSValue list = *lists[i];
        *lists[i] = JS_UNDEFINED;
        if (ok) ok = js_rt_define_index(context, result, i, list) >= 0;
        else JS_FreeValue(context, list);
    }
    if (ok) ok = js_rt_define_index(
        context, result, 4, JS_NewBool(context, rendered)) >= 0;
    if (ok) ok = js_rt_define_index(
        context, result, 5, JS_NewBool(context, unseen)) >= 0;
    if (!ok) {
        JS_FreeValue(context, result);
        return JS_EXCEPTION;
    }
    return result;
}

/* Whether a sibling test (`+`, `~`, `of S`) concerns a child of the
   element's parent, so that a change to the element can restyle others. */
static TILEFINCH_OUT_OF_LINE bool bridge_computed_style_tests_siblings(
    DomBridge *bridge, const lxb_dom_node_t *node)
{
    if (bridge == NULL || bridge->stylesheet == NULL || node == NULL
        || node->parent == NULL) return true;
    __typeof__(bridge->computed_style_cache) *cache =
        &bridge->computed_style_cache;
    bridge_computed_style_flags(bridge);
    if (!(cache->dependencies & STYLE_READ_SIBLING)) return false;
    bridge_computed_style_keys(bridge);
    StyleStructureKeys *keys = &cache->sibling_attributes;
    if (keys->any) return true;
    size_t children = 0;
    for (const lxb_dom_node_t *child = node->parent->first_child;
         child != NULL; child = child->next) {
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (++children > 512u
            || style_element_carries_any_key_unsorted(child, keys->keys,
                                                      keys->count))
            return true;
    }
    return false;
}

/* __tilefinchAttributeChangeMayAffectHas(name, handle, oldValue, newValue)
   -> whether that change of the element can alter a :has() match anywhere,
   by the classifier the attribute setter uses for style invalidation (null
   value: absent). Without values (a CSSOM style write) any change of the
   attribute is assumed. Null: nor can it restyle a sibling. The
   transition watcher then rescans every element rather than the changed
   element's parent subtree. */
JSValue js_attribute_change_may_affect_has(JSContext *context,
                                           JSValueConst this_value,
                                           int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (argc < 1) return JS_TRUE;
    const char *text[3] = { NULL, NULL, NULL };
    size_t length[3] = { 0, 0, 0 };
    bool ok = true;
    for (int i = 0; i < 3 && i + (i > 0) < argc && ok; i++) {
        JSValueConst value = argv[i + (i > 0)];
        if (i > 0 && (JS_IsNull(value) || JS_IsUndefined(value))) continue;
        text[i] = JS_ToCStringLen(context, &length[i], value);
        ok = text[i] != NULL;
    }
    bool known = argc >= 4, sensitive = true;
    /* Class and id tokens need the values; without them stay conservative. */
    bool tokenized = text[0] != NULL
        && ((length[0] == 5 && strncasecmp(text[0], "class", 5) == 0)
            || (length[0] == 2 && strncasecmp(text[0], "id", 2) == 0));
    lxb_dom_node_t *target = ok && bridge != NULL && argc >= 2
        ? js_rt_bridge_node_arg(context, bridge, argv[1]) : NULL;
    if (ok && JS_HasException(context)) ok = false;
    if (ok && (known || !tokenized)) {
        sensitive = stylesheet_element_attribute_change_may_affect_has(
            bridge == NULL ? NULL : bridge->stylesheet,
            target,
            text[0], length[0],
            known ? text[1] : NULL, known ? length[1] : 0,
            /* Absent to a value no selector names: any change. */
            known ? text[2] : "\x01", known ? length[2] : 1);
    }
    for (int i = 0; i < 3; i++) JS_FreeCString(context, text[i]);
    if (!ok) return JS_EXCEPTION;
    if (!sensitive && argc > 1
        && !bridge_computed_style_tests_siblings(bridge, target))
        return JS_NULL;
    return JS_NewBool(context, sensitive);
}

/* __tilefinchStyleReach(handle, scopes) -> whether the element is one of the
   scope elements (handles, at most 16) or inside one, walking the native
   tree, where a shadow root is a child of its host. An element not under
   the document, or past the depth bound, answers true: the caller treats
   true as "may have changed". */
JS_RT_GUARDED_NATIVE(, js_style_reach)(JSContext *context, JSValueConst this_value,
                       int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0 && bridge != NULL
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL) return JS_TRUE;
    lxb_dom_node_t *scopes[16];
    uint32_t scope_count = 0;
    if (argc > 1) {
        uint32_t length = 0;
        int array_state = js_rt_array_length(context, argv[1], &length);
        if (array_state < 0) return JS_EXCEPTION;
        if (array_state > 0) {
            if (length > 16) return JS_TRUE;
            for (uint32_t i = 0; i < length; i++) {
                JSValue value = JS_GetPropertyUint32(context, argv[1], i);
                if (JS_IsException(value)) return JS_EXCEPTION;
                lxb_dom_node_t *scope = js_rt_bridge_node_arg(context, bridge,
                                                              value);
                JS_FreeValue(context, value);
                if (JS_HasException(context)) return JS_EXCEPTION;
                if (scope == NULL) return JS_TRUE;
                scopes[scope_count++] = scope;
            }
        }
    }
    unsigned depth = 0;
    for (lxb_dom_node_t *at = node; at != NULL && depth < 4096;
         at = at->parent, depth++) {
        for (uint32_t i = 0; i < scope_count; i++)
            if (at == scopes[i]) return JS_TRUE;
        if (at->type == LXB_DOM_NODE_TYPE_DOCUMENT) return JS_FALSE;
    }
    return JS_TRUE;
}

/* __tilefinchTimingFunction(text) -> the <easing-function> serialized as a
   computed value, or null when it is invalid. CSS animations (motion.js)
   and Element.animate() validate through it, so they accept exactly what
   transition-timing-function accepts. */
JSValue js_timing_function(JSContext *context, JSValueConst this_value,
                           int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1) return JS_NULL;
    size_t length = 0;
    const char *text = JS_ToCStringLen(context, &length, argv[0]);
    if (text == NULL) return JS_EXCEPTION;
    char computed[STYLE_TIMING_FUNCTION_CAPACITY];
    bool valid = style_timing_function(text, length, computed,
                                       sizeof(computed));
    JS_FreeCString(context, text);
    return valid ? JS_NewString(context, computed) : JS_NULL;
}

/* __tilefinchComputedStyleSupport(name) -> whether the declaration has that
   property (a dashed, lower-case name; custom properties always qualify).
   __tilefinchComputedStyleSupport()     -> a fresh array of the enumerable
   longhands, in order. */
JSValue js_computed_style_support(JSContext *context,
                                  JSValueConst this_value,
                                  int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc > 0 && !JS_IsUndefined(argv[0])) {
        const char *name = JS_ToCString(context, argv[0]);
        if (name == NULL) return JS_EXCEPTION;
        bool supported = (name[0] == '-' && name[1] == '-')
            || computed_style_property_find(name) != CSP_NONE;
        JS_FreeCString(context, name);
        return JS_NewBool(context, supported);
    }
    JSValue names = JS_NewArray(context);
    if (JS_IsException(names)) return names;
    uint32_t at = 0;
    for (size_t i = 0; i < COMPUTED_STYLE_PROPERTY_COUNT; i++) {
        if (!computed_style_properties[i].longhand) continue;
        if (js_rt_define_index(
                context, names, at++,
                JS_NewString(context, computed_style_properties[i].name))
            < 0) {
            JS_FreeValue(context, names);
            return JS_EXCEPTION;
        }
    }
    return names;
}

/* A padding edge is a packed StyleLength: a plain pixel count, or a tagged
   percentage/math value that means nothing until it is resolved. */
static bool computed_style_edge_is_fixed(StyleLength edge)
{
    return edge >= -STYLE_LENGTH_DIRECT_LIMIT
        && edge <= STYLE_LENGTH_DIRECT_LIMIT;
}

/* Sparse scroll lengths still need computed-value serialization: callers
   commonly parse these values themselves rather than use scrollIntoView.
   Reuse the bounded math parser without interning a program or allocating.
   Percentages (padding only) and keywords retain their authored form. */
static TILEFINCH_OUT_OF_LINE void computed_style_scroll_length(
    const Stylesheet *sheet, const ComputedStyle *style,
    char *value, size_t capacity)
{
    int em_fixed = computed_style_font_size_fixed(style);
    int rem_fixed = computed_style_root_font_size_fixed(style);
    /* This parser takes integral font bases. Keep the prior text rather
       than silently round a fractional relative-unit calculation. */
    if (((em_fixed | rem_fixed) & 63) != 0
        && style_value_relative_units(value, strlen(value)) != 0) return;
    StyleMathBasis basis = style_math_basis(sheet);
    basis.em = em_fixed / 64;
    basis.rem = rem_fixed / 64;
    basis.ch = (basis.em + 1) / 2;
    double pixels = 0.0;
    if (!style_math_length(sheet, value, strlen(value), &basis, &pixels,
                           NULL)) return;
    snprintf(value, capacity, "%.15gpx", round(pixels * 256.0) / 256.0);
}

/* Used pixels of one edge, sharing the width resolved by the cascade walk. */
static bool computed_style_margin_id(ComputedStylePropertyId id)
{
    return id == CSP_MARGIN || id == CSP_MARGIN_TOP || id == CSP_MARGIN_RIGHT
        || id == CSP_MARGIN_BOTTOM || id == CSP_MARGIN_LEFT;
}

static bool computed_style_margin_fixed(const ComputedStyle *style)
{
    return !style->margin_top_percent && !style->margin_right_percent
        && !style->margin_bottom_percent && !style->margin_left_percent;
}

/* A percentage margin is read as its used pixels: of the block that holds
   the element, or, for its generated boxes, of the element's own content.
   Whether it was one. */
static bool computed_style_use_margin(DomBridge *bridge, lxb_dom_node_t *node,
                                      ComputedStyle *style, bool generated)
{
    ComputedStyle again;
    int containing_width = 0, content_width = 0;
    if (computed_style_margin_fixed(style)) return false;
    if (bridge_computed_style(bridge, node, &again, &containing_width,
                              &content_width, NULL))
        resolve_margin(bridge->stylesheet, style,
                       generated ? content_width : containing_width);
    return true;
}

static int computed_style_used_padding(
    DomBridge *bridge, int containing_width,
    StyleLength edge)
{
    if (computed_style_edge_is_fixed(edge)) return edge < 0 ? 0 : edge;
    int used = 0;
    if (!style_length_resolve(
            bridge->stylesheet, edge,
            containing_width, &used)
        || used < 0) used = 0;
    return used;
}

static bool computed_style_replaced_inline(const lxb_dom_node_t *node)
{
    return node->local_name == LXB_TAG_IMG
        || node->local_name == LXB_TAG_CANVAS
        || node->local_name == LXB_TAG_VIDEO
        || node->local_name == LXB_TAG_INPUT
        || node->local_name == LXB_TAG_TEXTAREA
        || node->local_name == LXB_TAG_SVG;
}

/* What a grid item's percentage padding refers to: its area, read from the
   box when that fills the area (CSS Grid 6). Any other element, and an item
   that does not stretch, keeps `width`. */
static TILEFINCH_OUT_OF_LINE int computed_style_padding_basis(
    DomBridge *bridge, lxb_dom_node_t *node, const ComputedStyle *style,
    int width)
{
    const LayoutDocument *layout = js_rt_bridge_layout(bridge);
    lxb_dom_node_t *parent = document_flat_parent(node);
    if (layout == NULL || style->has_width || style->out_of_flow
        || style->fixed_position || style->margin_left_auto
        || style->margin_right_auto
        || (computed_style_edge_is_fixed(style->padding.top)
            && computed_style_edge_is_fixed(style->padding.right)
            && computed_style_edge_is_fixed(style->padding.bottom)
            && computed_style_edge_is_fixed(style->padding.left))
        || layout_grid_columns_for_node(layout, parent, NULL, NULL) == 0)
        return width;
    AlignSelf justify = computed_style_justify_self(style);
    if (justify == ALIGN_SELF_AUTO) {
        ComputedStyle grid;
        if (!bridge_computed_style(bridge, parent, &grid, NULL, NULL, NULL)
            || grid.justify_items != ALIGN_STRETCH) return width;
    } else if (justify != ALIGN_SELF_STRETCH) {
        return width;
    }
    const LayoutNodeBox *box = layout_box_for_node(layout, node);
    if (box == NULL) return width;
    LayoutNodeBox plain;
    layout_box_untransformed(layout, box, &plain);
    return plain.width + style->margin.left + style->margin.right;
}

static bool computed_display_is_item(DomBridge *bridge, lxb_dom_node_t *node,
                                     const ComputedStyle *style,
                                     PseudoElement pseudo);
static bool computed_display_lays_out_items(DisplayMode display);

/* The resolved value of width or height is the used value, in pixels, only
   for an element that generates a box the property applies to. False means
   the caller reports the computed value instead: a pseudo-element (its host's
   box is not its box), `display: none` or `contents`, a non-replaced inline
   (width and height do not apply to it, whatever was authored), or an element
   with no layout box yet. */
static TILEFINCH_OUT_OF_LINE bool computed_style_used_box_size(
    DomBridge *bridge, lxb_dom_node_t *node,
    const ComputedStyle *style, int containing_width,
    PseudoElement pseudo, bool vertical, char *value, size_t value_size)
{
    if (pseudo != PSEUDO_NONE
        || style->display == DISPLAY_NONE
        || style->display == DISPLAY_CONTENTS
        || (style->display == DISPLAY_INLINE
            && style->float_mode == FLOAT_NONE && !style->out_of_flow
            && !style->fixed_position && !computed_style_replaced_inline(node)
            && !computed_display_is_item(bridge, node, style, pseudo)))
        return false;
    const LayoutDocument *layout = js_rt_bridge_layout(bridge);
    const LayoutNodeBox *box = layout_box_for_node(layout, node);
    if (box == NULL) return false;
    LayoutNodeBox plain;
    layout_box_untransformed(layout, box, &plain);
    int used = vertical ? plain.height : plain.width;
    if (!style->box_sizing_border_box) {
        used -= vertical
            ? style->border.top + style->border.bottom
              + computed_style_used_padding(
                    bridge, containing_width, style->padding.top)
              + computed_style_used_padding(
                    bridge, containing_width, style->padding.bottom)
            : style->border.left + style->border.right
              + computed_style_used_padding(
                    bridge, containing_width, style->padding.left)
              + computed_style_used_padding(
                    bridge, containing_width, style->padding.right);
    }
    if (used < 0) used = 0;
    snprintf(value, value_size, "%dpx", used);
    return true;
}

/* The block that positions and margins of `node` are measured in: what an
   out-of-flow box is placed in, or the content of the box that holds it. */
static bool computed_style_containing_box(
    DomBridge *bridge, lxb_dom_node_t *node, const ComputedStyle *style,
    const LayoutDocument *layout, LayoutNodeBox *result)
{
    bool out = style->out_of_flow || style->fixed_position;
    lxb_dom_node_t *at = document_flat_parent(node);
    for (unsigned depth = 0; at != NULL && depth < 4096u;
         depth++, at = document_flat_parent(at)) {
        const LayoutNodeBox *box = layout_box_for_node(layout, at);
        ComputedStyle outer;
        if (box == NULL
            || !bridge_computed_style(bridge, at, &outer, NULL, NULL, NULL)
            || (out ? !layout_style_establishes_fixed_containing_block(&outer)
                      && (style->fixed_position
                          || (!outer.relative_position && !outer.out_of_flow
                              && !outer.fixed_position
                              && !outer.sticky_position))
                    : outer.display == DISPLAY_INLINE)) continue;
        layout_box_untransformed(layout, box, result);
        int width = result->width;
        StyleEdges inner = outer.border;
        if (!out) {
            inner.top += computed_style_used_padding(bridge, width,
                                                     outer.padding.top);
            inner.right += computed_style_used_padding(bridge, width,
                                                       outer.padding.right);
            inner.bottom += computed_style_used_padding(bridge, width,
                                                        outer.padding.bottom);
            inner.left += computed_style_used_padding(bridge, width,
                                                      outer.padding.left);
        }
        result->x += inner.left;
        result->y += inner.top;
        result->width -= inner.left + inner.right;
        result->height -= inner.top + inner.bottom;
        return true;
    }
    if (!out) return false;
    *result = (LayoutNodeBox) { .width = bridge->viewport_width,
                                .height = bridge->viewport_height };
    return true;
}

static bool computed_style_inset_id(ComputedStylePropertyId id)
{
    return id == CSP_TOP || id == CSP_RIGHT || id == CSP_BOTTOM
        || id == CSP_LEFT;
}

/* Whether the used value of an offset or margin of a box comes from where
   the layout put it: the declared one is auto, or a percentage. */
static TILEFINCH_OUT_OF_LINE bool computed_style_edge_from_box(
    const ComputedStyle *style, ComputedStylePropertyId id)
{
    if (style->display == DISPLAY_NONE || style->display == DISPLAY_CONTENTS)
        return false;
    if (computed_style_margin_id(id)) {
        return id == CSP_MARGIN
            ? style->margin_top_auto || style->margin_right_auto
              || style->margin_bottom_auto || style->margin_left_auto
            : id == CSP_MARGIN_TOP ? style->margin_top_auto
            : id == CSP_MARGIN_RIGHT ? style->margin_right_auto
            : id == CSP_MARGIN_BOTTOM ? style->margin_bottom_auto
            : style->margin_left_auto;
    }
    if (!computed_style_inset_id(id)
        || !(style->out_of_flow || style->fixed_position
             || style->relative_position)) return false;
    bool declared = id == CSP_TOP ? style->has_top
        : id == CSP_RIGHT ? style->has_right
        : id == CSP_BOTTOM ? style->has_bottom : style->has_left;
    unsigned percent = id == CSP_TOP ? STYLE_INSET_TOP_PERCENT
        : id == CSP_RIGHT ? STYLE_INSET_RIGHT_PERCENT
        : id == CSP_BOTTOM ? STYLE_INSET_BOTTOM_PERCENT
        : STYLE_INSET_LEFT_PERCENT;
    if (declared)
        return (style->inset_percent_mask & percent) != 0
            || !computed_style_edge_is_fixed(
                   id == CSP_TOP ? style->top : id == CSP_RIGHT ? style->right
                   : id == CSP_BOTTOM ? style->bottom : style->left);
    return true;
}

static int computed_style_used_offset(DomBridge *bridge, StyleLength offset,
                                      bool percent, int basis)
{
    int used = 0;
    if (computed_style_edge_is_fixed(offset))
        return percent ? offset * basis / 100 : offset;
    return style_length_resolve(bridge->stylesheet, offset, basis, &used)
        ? used : 0;
}

/* Writes the used offset or margin of a box as its declared one, so that
   the serializers of both forms agree. */
/* Where the flex item beside `node` ends, its margin and the gap counted, or
   `edge` where there is none. False when the item's own space cannot be told
   from there. */
static bool computed_style_item_beside(
    DomBridge *bridge, const LayoutDocument *layout, lxb_dom_node_t *node,
    bool later, bool column, int gap, int *edge)
{
    unsigned looked = 0;
    for (lxb_dom_node_t *at = later ? node->next : node->prev; at != NULL;
         at = later ? at->next : at->prev) {
        if (at->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = layout_text_data(at, &length);
            for (size_t i = 0; text != NULL && i < length; i++)
                if (!isspace((unsigned char) text[i])) return false;
            continue;
        }
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        ComputedStyle own;
        const LayoutNodeBox *box = layout_box_for_node(layout, at);
        if (++looked > 16u
            || !bridge_computed_style(bridge, at, &own, NULL, NULL, NULL))
            return false;
        if (box == NULL || own.out_of_flow || own.fixed_position) continue;
        if (column ? later ? own.margin_top_auto : own.margin_bottom_auto
                   : later ? own.margin_left_auto : own.margin_right_auto)
            return false;
        *edge = later
            ? (column ? box->y - own.margin.top : box->x - own.margin.left)
                  - gap
            : (column ? box->y + box->height + own.margin.bottom
                      : box->x + box->width + own.margin.right) + gap;
        return true;
    }
    return true;
}

static TILEFINCH_OUT_OF_LINE void computed_style_use_edges(
    DomBridge *bridge, lxb_dom_node_t *node, ComputedStyle *style,
    ComputedStylePropertyId id)
{
    const LayoutDocument *layout = js_rt_bridge_layout(bridge);
    const LayoutNodeBox *own = layout_box_for_node(layout, node);
    LayoutNodeBox box, outer;
    if (own == NULL
        || !computed_style_containing_box(bridge, node, style, layout, &outer))
        return;
    layout_box_untransformed(layout, own, &box);
    int width = outer.width - box.width, height = outer.height - box.height;
    bool out = style->out_of_flow || style->fixed_position;
    if (computed_style_margin_id(id)) {
        if (out) {
            if (!style->has_left || !style->has_right) width = 0;
            else width -= style->left + style->right;
            if (!style->has_top || !style->has_bottom) height = 0;
            else height -= style->top + style->bottom;
        } else {
            ComputedStyle parent;
            lxb_dom_node_t *holder = document_flat_parent(node);
            bool items = holder != NULL
                && bridge_computed_style(bridge, holder, &parent, NULL, NULL,
                                         NULL)
                && computed_display_lays_out_items(parent.display);
            bool grid = items && (parent.display == DISPLAY_GRID
                                  || parent.display == DISPLAY_INLINE_GRID);
            if (!items) height = 0;
            /* A float's and an inline's are zero, and a grid item's are not
               told apart from its place in the area. */
            if (grid || (!items
                         && (style->float_mode != FLOAT_NONE
                             || style->display == DISPLAY_INLINE
                             || style->display == DISPLAY_INLINE_BLOCK)))
                width = height = 0;
            /* Along the line, the space of a flex item ends at the items
               beside it. */
            if (items && !grid) {
                bool column = parent.flex_direction == FLEX_COLUMN;
                int low = column ? outer.y : outer.x;
                int high = low + (column ? outer.height : outer.width);
                int gap = computed_style_resolve_gap(
                    column ? parent.row_gap : parent.gap,
                    column ? outer.height : outer.width);
                if (parent.flex_wrap
                    || parent.flex_direction == FLEX_ROW_REVERSE
                    || parent.flex_direction == FLEX_COLUMN_REVERSE
                    || (!column && computed_style_direction_rtl(&parent))
                    || !computed_style_item_beside(bridge, layout, node, false,
                                                   column, gap, &low)
                    || !computed_style_item_beside(bridge, layout, node, true,
                                                   column, gap, &high)) return;
                if (column) height = high - low - box.height;
                else width = high - low - box.width;
            }
        }
        bool left = style->margin_left_auto, right = style->margin_right_auto;
        bool top = style->margin_top_auto, bottom = style->margin_bottom_auto;
        if (!left) width -= style->margin.left;
        if (!right) width -= style->margin.right;
        if (!top) height -= style->margin.top;
        if (!bottom) height -= style->margin.bottom;
        if (width < 0 && !left) width = 0;
        if (height < 0) height = 0;
        if (width < 0) {
            /* A block wider than its container starts where it starts. */
            style->margin.left = 0;
            left = false;
            if (out) width = 0;
        }
        if (left) style->margin.left = right ? width / 2 : width;
        if (right) style->margin.right = left ? width - width / 2 : width;
        if (top) style->margin.top = bottom ? height / 2 : height;
        if (bottom) style->margin.bottom = top ? height - height / 2 : height;
        style->margin_left_auto = style->margin_right_auto = false;
        style->margin_top_auto = style->margin_bottom_auto = false;
        return;
    }
    bool vertical = id == CSP_TOP || id == CSP_BOTTOM;
    int basis = vertical ? outer.height : outer.width;
    bool has_start = vertical ? style->has_top : style->has_left;
    bool has_end = vertical ? style->has_bottom : style->has_right;
    unsigned percents = style->inset_percent_mask;
    int start = computed_style_used_offset(
        bridge, vertical ? style->top : style->left,
        (percents & (vertical ? STYLE_INSET_TOP_PERCENT
                              : STYLE_INSET_LEFT_PERCENT)) != 0, basis);
    int end = computed_style_used_offset(
        bridge, vertical ? style->bottom : style->right,
        (percents & (vertical ? STYLE_INSET_BOTTOM_PERCENT
                              : STYLE_INSET_RIGHT_PERCENT)) != 0, basis);
    if (out) {
        if (!has_start)
            start = vertical ? box.y - style->margin.top - outer.y
                             : box.x - style->margin.left - outer.x;
        if (!has_end)
            end = vertical
                ? outer.y + outer.height - box.y - box.height
                  - style->margin.bottom
                : outer.x + outer.width - box.x - box.width
                  - style->margin.right;
    } else if (!has_start) {
        start = has_end ? -end : 0;
        if (!has_end) end = 0;
    } else if (!has_end) {
        end = -start;
    }
    if (vertical) {
        style->top = start;
        style->bottom = end;
    } else {
        style->left = start;
        style->right = end;
    }
    style->has_top = style->has_right = true;
    style->has_bottom = style->has_left = true;
    style->inset_percent_mask = 0;
}

/* Writes `url`, kept as its sheet spells it, resolved against that sheet
   or the document. False leaves the value to the text as written: a
   fragment, a data address or one that does not resolve. */
static TILEFINCH_OUT_OF_LINE bool computed_url_text(
    DomBridge *bridge, const char *url, char *value, size_t size,
    size_t *used)
{
    size_t length = strlen(url);
    if (url[0] == '#' || length >= 2048u
        || size - *used < 8u
        || (length > 5u && strncasecmp(url, "data:", 5u) == 0)) return false;
    const char *base = NULL;
    (void) stylesheet_image_url_source(bridge->stylesheet, url, &base, NULL);
    if (base == NULL) base = js_rt_bridge_calculated_base_url(bridge);
    char *resolved = base == NULL ? NULL
        : budget_malloc(bridge->budget, TILEFINCH_URL_SERIALIZED_LIMIT);
    bool written = resolved != NULL
        && tilefinch_url_resolve(base, url, resolved,
                                 TILEFINCH_URL_SERIALIZED_LIMIT)
        && strpbrk(resolved, "\"\\") == NULL
        && strlen(resolved) < size - *used - 7u;
    if (written) *used += (size_t) snprintf(
        value + *used, size - *used, "url(\"%s\")", resolved);
    budget_free(bridge->budget, resolved);
    return written;
}

/* `count` radii of a list as CSS text; returns the end. */
static char *computed_radius_list(const int16_t *radii, unsigned count,
                                  char *value, char *end)
{
    for (unsigned i = 0; i < count; i++) {
        double radius = radii[i] < 0 ? radii[i] / -10.0 : radii[i];
        int length = snprintf(value, (size_t) (end - value), "%s%.5g%s",
                              i == 0 ? "" : " ", radius,
                              radii[i] < 0 ? "%" : "px");
        if (length < 0 || length >= end - value) break;
        value += length;
    }
    return value;
}

/* One corner of a radius code as CSS text, or all of them with `corner` 4. */
static TILEFINCH_OUT_OF_LINE void computed_radius_text(
    int code, unsigned corner, char *value, size_t value_size)
{
    StyleCornerRadii radii;
    style_border_radius_read(code, &radii);
    char *end = value + value_size;
    if (corner < 4u) {
        const int16_t pair[2] = {radii.across[corner], radii.down[corner]};
        computed_radius_list(pair, pair[0] == pair[1] ? 1u : 2u, value, end);
        return;
    }
    bool ellipse = memcmp(radii.across, radii.down, sizeof(radii.down)) != 0;
    for (unsigned axis = 0; axis < (ellipse ? 2u : 1u); axis++) {
        const int16_t *list = axis == 0 ? radii.across : radii.down;
        unsigned count = list[3] != list[1] ? 4u : list[2] != list[0] ? 3u
            : list[1] != list[0] ? 2u : 1u;
        if (axis != 0 && end - value > 3) {
            memcpy(value, " / ", 4);
            value += 3;
        }
        value = computed_radius_list(list, count, value, end);
    }
}

/* The value of a sparse modern property with no authored declaration on the
   element. Inherited typography state is retained in the style; everything
   else reports its initial keyword. */
static TILEFINCH_OUT_OF_LINE const char *computed_style_sparse_modern_initial(
    const ComputedStyle *style, ComputedStylePropertyId id)
{
    static char tab_size[8];
    if (id == CSP_TAB_SIZE) {
        bool length = false;
        unsigned size = computed_style_tab_size(style, &length);
        snprintf(tab_size, sizeof(tab_size), length ? "%upx" : "%u",
                 size & 0x3fffu);
        return tab_size;
    }
    if (id == CSP_HYPHENS)
        return computed_style_hyphens_none(style) ? "none" : "manual";
    if (id == CSP_FONT_VARIANT_NUMERIC)
        return (style->word_break_mode & STYLE_TABULAR_NUMS) ? "tabular-nums"
            : (style->word_break_mode & STYLE_PROPORTIONAL_NUMS) ? "proportional-nums" : "normal";
    if (id == CSP_FONT_KERNING)
        return computed_style_kerning_none(style) ? "none" : "auto";
    if (id == CSP_TEXT_RENDERING)
        return "auto";
    if (id == CSP_MIX_BLEND_MODE
        || id == CSP_COLOR_SCHEME
        || id == CSP_POSITION_TRY_ORDER)
        return "normal";
    if (id == CSP_POSITION_ANCHOR)
        return "auto";
    if (id == CSP_POSITION_VISIBILITY)
        return "always";
    if (id == CSP_BACKFACE_VISIBILITY)
        return "visible";
    if (id == CSP_TRANSFORM_STYLE)
        return "flat";
    if (id == CSP_BORDER_IMAGE_SLICE)
        return "100%";
    if (id == CSP_BORDER_IMAGE_WIDTH)
        return "1";
    if (id == CSP_BORDER_IMAGE_OUTSET)
        return "0";
    if (id == CSP_BORDER_IMAGE_REPEAT)
        return "stretch";
    if (id == CSP_BORDER_IMAGE)
        return "none 100% / 1 / 0 stretch";
    /* translate, rotate, scale, backdrop-filter, border-image-source. */
    return "none";
}

/* One axis of background-size or background-position. */
static void computed_background_component(char *output, size_t capacity,
                                          int value, bool percent)
{
    int offset = 0;
    if (percent) value = style_percent_offset_split(value, &offset);
    if (value == 0 && offset != 0) {
        value = offset;
        offset = 0;
        percent = false;
    }
    if (offset != 0)
        snprintf(output, capacity, "calc(%d%% %c %dpx)", value,
                 offset < 0 ? '-' : '+', abs(offset));
    else
        snprintf(output, capacity, "%d%s", value, percent ? "%" : "px");
}

static void computed_background_position(const StylePaintLayer *layer,
                                         bool vertical, char *output,
                                         size_t capacity)
{
    int value = vertical ? layer->position_y : layer->position_x;
    bool percent = (layer->flags & STYLE_BACKGROUND_POSITION_PIXELS) == 0
        && (layer->position_edges
            & (vertical ? STYLE_PAINT_POSITION_Y_PIXELS
                        : STYLE_PAINT_POSITION_X_PIXELS)) == 0;
    bool from_end = (layer->position_edges
        & (vertical ? STYLE_PAINT_POSITION_FROM_BOTTOM
                    : STYLE_PAINT_POSITION_FROM_RIGHT)) != 0;
    if (from_end && value == 0) percent = true;
    if (from_end && !percent)
        snprintf(output, capacity, "calc(100%% %c %dpx)",
                 value < 0 ? '+' : '-', abs(value));
    else if (from_end) {
        /* The percentage and the length both count from the far edge. */
        int offset = 0;
        value = 100 - style_percent_offset_split(value, &offset);
        if (offset == 0) snprintf(output, capacity, "%d%%", value);
        else snprintf(output, capacity, "calc(%d%% %c %dpx)", value,
                      offset < 0 ? '+' : '-', abs(offset));
    } else computed_background_component(output, capacity, value, percent);
}

/* background-size, -position and -repeat, and those of a mask (named as the
   background's with `mask`), one value for each layer. */
static void computed_background_geometry(const Stylesheet *sheet,
                                         const ComputedStyle *style,
                                         ComputedStylePropertyId id,
                                         bool mask, char *value,
                                         size_t value_size)
{
    const StylePaintLayer scalar = mask ? (StylePaintLayer) {0}
                                        : (StylePaintLayer) {
        .position_x = style->background_position_x,
        .position_y = style->background_position_y,
        .width = (uint16_t) style->background_width,
        .height = (uint16_t) style->background_height,
        .fit = style->background_fit,
        .flags = style->background_size_flags};
    const StylePaintStack *paint = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    const StylePaintLayers *layers = paint == NULL ? NULL
        : mask ? &paint->masks : &paint->backgrounds;
    size_t count = layers != NULL ? layers->count : 0u;
    size_t used = 0;
    for (size_t i = 0; i == 0 || i < count; i++) {
        const StylePaintLayer *layer =
            count != 0 ? style_paint_layer(layers, i) : &scalar;
        char x[32] = "auto", y[32] = "";
        if (id == CSP_BACKGROUND_REPEAT) {
            unsigned words[2];
            for (unsigned axis = 0; axis < 2u; axis++) {
                unsigned tiling = layer->tiling >> 2u * axis & 3u;
                bool none = (layer->flags & (axis == 0
                    ? STYLE_BACKGROUND_NO_REPEAT_X
                    : STYLE_BACKGROUND_NO_REPEAT_Y)) != 0;
                words[axis] = none ? 1u : tiling == 0 ? 0u : tiling + 1u;
            }
            static const char *const names[4] = {
                "repeat", "no-repeat", "space", "round"};
            if (words[0] + words[1] == 1u)
                snprintf(x, sizeof(x), words[0] != 0 ? "repeat-y"
                                                     : "repeat-x");
            else if (words[0] == words[1])
                snprintf(x, sizeof(x), "%s", names[words[0]]);
            else
                snprintf(x, sizeof(x), "%s %s", names[words[0]],
                         names[words[1]]);
        } else if (id == CSP_BACKGROUND_SIZE) {
            if ((layer->flags & STYLE_BACKGROUND_SIZE_EXPLICIT) == 0) {
                if (layer->fit == 1 || layer->fit == 2)
                    snprintf(x, sizeof(x), "%s",
                             layer->fit == 1 ? "cover" : "contain");
            } else {
                if ((layer->flags & STYLE_BACKGROUND_WIDTH_AUTO) == 0)
                    computed_background_component(x, sizeof(x), layer->width,
                        (layer->flags & STYLE_BACKGROUND_WIDTH_PERCENT) != 0);
                if ((layer->flags & STYLE_BACKGROUND_HEIGHT_AUTO) == 0)
                    computed_background_component(y, sizeof(y), layer->height,
                        (layer->flags & STYLE_BACKGROUND_HEIGHT_PERCENT) != 0);
            }
        } else {
            computed_background_position(
                layer, id == CSP_BACKGROUND_POSITION_Y, x, sizeof(x));
            if (id == CSP_BACKGROUND_POSITION)
                computed_background_position(layer, true, y, sizeof(y));
        }
        int written = snprintf(value + used, value_size - used, "%s%s%s%s",
                               i == 0 ? "" : ", ", x, y[0] != '\0' ? " " : "",
                               y);
        if (written < 0 || (size_t) written >= value_size - used) return;
        used += (size_t) written;
    }
}

static void computed_background_boxes(const Stylesheet *sheet,
                                      const ComputedStyle *style, bool origin,
                                      char *value, size_t value_size)
{
    static const char *const names[] = {
        "border-box", "padding-box", "content-box", "text"};
    const StylePaintLayer initial = {.origin = STYLE_PAINT_BOX_PADDING};
    const StylePaintStack *paint = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    size_t count = paint != NULL ? paint->backgrounds.count : 0u, used = 0;
    for (size_t i = 0; i == 0 || i < count; i++) {
        const StylePaintLayer *layer = count != 0
            ? style_paint_layer(&paint->backgrounds, i) : &initial;
        int written = snprintf(value + used, value_size - used, "%s%s",
                               i == 0 ? "" : ", ",
                               names[(origin ? layer->origin : layer->clip)
                                     & 3u]);
        if (written < 0 || (size_t) written >= value_size - used) return;
        used += (size_t) written;
    }
}

/* Fields few pages read. False for any other property. */
static TILEFINCH_OUT_OF_LINE bool computed_style_serialize_rare(
    const Stylesheet *sheet, const ComputedStyle *style,
    ComputedStylePropertyId id, char *value, size_t value_size)
{
    const StylePaintStack *paint = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    size_t used = 0;
    if (id == CSP_WEBKIT_TEXT_STROKE_WIDTH) {
        unsigned width = paint != NULL ? paint->text_stroke_width : 0u;
        snprintf(value, value_size, "%.6gpx",
                 width > 1u ? (width - 1u) / 64.0 : 0.0);
    } else if (id == CSP_WEBKIT_TEXT_STROKE_COLOR
               || id == CSP_WEBKIT_TEXT_FILL_COLOR) {
        uint32_t argb = ((uint32_t) style->color_alpha << 24)
            | (style->color & UINT32_C(0x00ffffff));
        if (paint != NULL && id == CSP_WEBKIT_TEXT_FILL_COLOR
            && paint->text_fill == STYLE_TEXT_FILL_CLEAR) argb = 0;
        if (paint != NULL && id == CSP_WEBKIT_TEXT_STROKE_COLOR
            && paint->text_stroke_color == STYLE_TEXT_STROKE_COLOR_ARGB)
            argb = paint->text_stroke_argb;
        (void) serialize_computed_color(
            value, value_size, argb & UINT32_C(0x00ffffff), argb >> 24);
    } else if (id == CSP_BACKGROUND_ATTACHMENT) {
        size_t count = paint != NULL ? paint->backgrounds.count : 0u;
        for (size_t i = 0; i == 0 || i < count; i++) {
            bool fixed = count != 0
                && (style_paint_layer(&paint->backgrounds, i)->tiling
                    & STYLE_LAYER_FIXED) != 0;
            int written = snprintf(value + used, value_size - used, "%s%s",
                                   i == 0 ? "" : ", ",
                                   fixed ? "fixed" : "scroll");
            if (written < 0 || (size_t) written >= value_size - used) break;
            used += (size_t) written;
        }
    } else if (id == CSP_GRID_AUTO_FLOW) {
        unsigned flow = style->containing_block_reserved;
        bool column = (flow & STYLE_GRID_AUTO_FLOW_COLUMN) != 0;
        bool dense = (flow & STYLE_GRID_AUTO_FLOW_DENSE) != 0;
        snprintf(value, value_size, "%s%s", column ? "column" : dense ? ""
                 : "row", dense ? column ? " dense" : "dense" : "");
    } else if (id >= CSP_COUNTER_INCREMENT && id <= CSP_COUNTER_SET) {
        const char *text = style_mark(
            sheet, style->marks_id,
            id == CSP_COUNTER_RESET ? STYLE_MARK_COUNTER_RESET
                : id == CSP_COUNTER_SET ? STYLE_MARK_COUNTER_SET
                : STYLE_MARK_COUNTER_INCREMENT);
        snprintf(value, value_size, "%s", text == NULL ? "none" : text);
    } else return false;
    return true;
}

/* Four sides, a side that repeats its opposite left out from the end. */
static TILEFINCH_OUT_OF_LINE void computed_sides_text(
    char *value, size_t value_size, const int sides[4],
    const bool automatic[4])
{
    char text[4][16];
    for (unsigned side = 0; side < 4u; side++) {
        if (automatic != NULL && automatic[side])
            snprintf(text[side], sizeof(text[side]), "auto");
        else snprintf(text[side], sizeof(text[side]), "%dpx", sides[side]);
    }
    unsigned count = strcmp(text[1], text[3]) != 0 ? 4u
        : strcmp(text[0], text[2]) != 0 ? 3u
        : strcmp(text[0], text[1]) != 0 ? 2u : 1u;
    size_t used = 0;
    for (unsigned side = 0; side < count && used < value_size; side++)
        used += (size_t) snprintf(value + used, value_size - used, "%s%s",
                                  side == 0 ? "" : " ", text[side]);
}

/* One edge of a grid item's placement. */
static void computed_grid_line(const Stylesheet *sheet,
                               const ComputedStyle *style, bool row, bool end,
                               char *output, size_t capacity)
{
    const uint8_t *fields = style->grid_placement
        + (row ? COMPUTED_GRID_ROW_START_FIELD : 0);
    unsigned at = end ? 1u : 0u, line = fields[at], span = fields[2];
    uint32_t named = row ? COMPUTED_GRID_ROW_START_NAMED
                         : COMPUTED_GRID_COLUMN_START_NAMED;
    const StyleGridAreas *areas = sheet->grid_areas;
    bool area = style->grid_placement[COMPUTED_GRID_ROW_SPAN_FIELD]
        == COMPUTED_GRID_NAMED_AREA_MARKER;
    if (area) line = style->grid_placement[COMPUTED_GRID_COLUMN_START_FIELD];
    bool name = area || (style->grid_columns & (named << at)) != 0;
    if (name && areas != NULL && line != 0
        && line <= (area ? areas->name_count : areas->line_name_count))
        snprintf(output, capacity, "%s",
                 (area ? areas->names : areas->line_names)[line - 1u]);
    else if (!name && line != 0)
        snprintf(output, capacity, "%d", (int8_t) line);
    else if (!area && span > 1u && (fields[0] != 0) == end)
        snprintf(output, capacity, "span %u", span);
    else snprintf(output, capacity, "auto");
}

/* grid-row, grid-column and grid-area leave out a last edge that says what
   leaving it out means: the same name again, or auto. */
static void computed_grid_placement(const Stylesheet *sheet,
                                    const ComputedStyle *style,
                                    ComputedStylePropertyId id, char *value,
                                    size_t value_size)
{
    char edges[4][STYLE_GRID_AREA_NAME_CAPACITY + 8];
    bool area = id == CSP_GRID_AREA;
    bool row = id == CSP_GRID_ROW || id == CSP_GRID_ROW_START
        || id == CSP_GRID_ROW_END;
    if (id == CSP_GRID_ROW_START || id == CSP_GRID_ROW_END
        || id == CSP_GRID_COLUMN_START || id == CSP_GRID_COLUMN_END) {
        computed_grid_line(sheet, style, row,
                           id == CSP_GRID_ROW_END || id == CSP_GRID_COLUMN_END,
                           value, value_size);
        return;
    }
    size_t count = area ? 4u : 2u;
    for (size_t i = 0; i < count; i++)
        computed_grid_line(sheet, style, area ? (i & 1u) == 0 : row,
                           area ? i >= 2u : i == 1u, edges[i],
                           sizeof(edges[i]));
    while (count > 1u) {
        const char *of = edges[count == 4u ? 1u : 0u];
        bool ident = !isdigit((unsigned char) *of) && *of != '-'
            && strcmp(of, "auto") != 0 && strncmp(of, "span ", 5) != 0;
        if (strcmp(edges[count - 1u], ident ? of : "auto") != 0) break;
        count--;
    }
    size_t used = 0;
    for (size_t i = 0; i < count && used < value_size; i++)
        used += (size_t) snprintf(value + used, value_size - used, "%s%s",
                                  i == 0 ? "" : " / ", edges[i]);
}

/* The look of the element's own underline or strike. */
static void computed_text_line_look(const Stylesheet *sheet,
                                    const ComputedStyle *style,
                                    ComputedStylePropertyId id, char *value,
                                    size_t value_size)
{
    static const char *const names[] = {
        "solid", "solid", "double", "dotted", "dashed", "wavy"};
    const StylePaintStack *paint = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    if (paint != NULL && paint->text_decoration_inherited != 0) paint = NULL;
    unsigned look = paint != NULL ? paint->text_decoration_style : 0u;
    if (look >= sizeof(names) / sizeof(names[0])) look = 0;
    unsigned width = paint != NULL ? paint->text_decoration_width : 0u;
    uint32_t argb = ((uint32_t) style->color_alpha << 24)
        | (style->color & UINT32_C(0x00ffffff));
    bool colored = paint != NULL && paint->text_decoration_color
        == STYLE_TEXT_STROKE_COLOR_ARGB;
    if (colored) argb = paint->text_decoration_argb;
    char color[48], thickness[16] = "auto";
    if (width > 1u) snprintf(thickness, sizeof(thickness), "%upx", width - 1u);
    (void) serialize_computed_color(color, sizeof(color),
                                    argb & UINT32_C(0x00ffffff), argb >> 24);
    if (id != CSP_TEXT_DECORATION) {
        snprintf(value, value_size, "%s",
                 id == CSP_TEXT_DECORATION_COLOR ? color
                 : id == CSP_TEXT_DECORATION_STYLE ? names[look] : thickness);
        return;
    }
    bool underline = computed_style_has_text_underline(style);
    bool struck = computed_style_declares_text_struck(style);
    snprintf(value, value_size, "%s%s%s%s%s%s%s%s",
             underline ? "underline" : struck ? "line-through" : "none",
             underline && struck ? " line-through" : "",
             width > 1u ? " " : "", width > 1u ? thickness : "",
             look > 1u ? " " : "", look > 1u ? names[look] : "",
             colored ? " " : "", colored ? color : "");
}

/* Resolved values for fields the cascade already retains but CSSOM never
   serialized. Each case decodes the field's stored representation; none of
   them reads authored text, so `inherit`, `var()`, relative units and
   !important are already settled by the time a value gets here. Returns
   false for a property this function does not own. */
static TILEFINCH_OUT_OF_LINE bool computed_style_serialize_retained(
    DomBridge *bridge, const Stylesheet *sheet, const lxb_dom_node_t *node,
    const ComputedStyle *style, ComputedStylePropertyId id, char *value,
    size_t value_size)
{
    if (computed_style_serialize_rare(sheet, style, id, value, value_size)) {
        return true;
    } else if (id == CSP_LINE_HEIGHT) {
        /* `normal` stays a keyword even though layout later picks a number
           from the face; a length, percentage or multiplier has already been
           resolved against the element's own font size, in device pixels. */
        if (style->line_height == STYLE_LINE_HEIGHT_ZERO) {
            snprintf(value, value_size, "0px");
        } else if (style->line_height <= 0) {
            snprintf(value, value_size, "normal");
        } else {
            snprintf(value, value_size, "%dpx", style->line_height);
        }
    } else if (id == CSP_TEXT_ALIGN || id == CSP_TEXT_ALIGN_LAST) {
        static const char *const names[] = {
            "start", "center", "end", "left", "right", "auto", "justify"
        };
        unsigned at = style->text_align & (unsigned) ~TEXT_ALIGN_BLOCKS;
        if (id == CSP_TEXT_ALIGN_LAST)
            at = style->text_align_last == 0
                ? 5u : style->text_align_last - 1u;
        snprintf(value, value_size, "%s%s",
                 id == CSP_TEXT_ALIGN
                     && style->text_align & TEXT_ALIGN_BLOCKS ? "-webkit-" : "",
                 at < sizeof(names) / sizeof(names[0]) ? names[at] : "start");
    } else if (id == CSP_VERTICAL_ALIGN) {
        static const char *const names[] = {
            "baseline", "super", "sub", "middle", "top", "bottom",
            "text-top", "text-bottom"
        };
        size_t at = style->vertical_align;
        if (at == VERTICAL_LENGTH)
            snprintf(value, value_size, "%.6gpx",
                     style->vertical_raise / 64.0);
        else snprintf(value, value_size, "%s",
                 at < sizeof(names) / sizeof(names[0])
                     ? names[at] : "baseline");
    } else if (id == CSP_DIRECTION) {
        snprintf(value, value_size, "%s",
                 computed_style_direction_rtl(style) ? "rtl" : "ltr");
    } else if (id == CSP_WRITING_MODE) {
        static const char *const names[] = {
            "horizontal-tb", "vertical-rl", "vertical-lr"
        };
        unsigned at = computed_style_writing_mode(style);
        snprintf(value, value_size, "%s",
                 at < sizeof(names) / sizeof(names[0])
                     ? names[at] : "horizontal-tb");
    } else if (id == CSP_UNICODE_BIDI) {
        static const char *const names[] = {
            "normal", "embed", "isolate", "bidi-override",
            "isolate-override", "plaintext"
        };
        size_t at = style->unicode_bidi;
        snprintf(value, value_size, "%s",
                 at < sizeof(names) / sizeof(names[0]) ? names[at] : "normal");
    } else if (id == CSP_LETTER_SPACING) {
        if (style->letter_spacing_fixed == 0) snprintf(value, value_size, "normal");
        else snprintf(value, value_size, "%.6gpx", style->letter_spacing_fixed / 64.0);
    } else if (id == CSP_WORD_SPACING) {
        snprintf(value, value_size, "%.6gpx", style->word_spacing / 64.0);
    } else if (id == CSP_BACKGROUND_SIZE || id == CSP_BACKGROUND_REPEAT
               || id == CSP_BACKGROUND_POSITION
               || id == CSP_BACKGROUND_POSITION_X
               || id == CSP_BACKGROUND_POSITION_Y) {
        computed_background_geometry(sheet, style, id, false, value,
                                     value_size);
    } else if (id == CSP_MASK_SIZE || id == CSP_MASK_REPEAT
               || id == CSP_MASK_POSITION || id == CSP_WEBKIT_MASK_POSITION_X
               || id == CSP_WEBKIT_MASK_POSITION_Y) {
        computed_background_geometry(
            sheet, style,
            id == CSP_MASK_SIZE ? CSP_BACKGROUND_SIZE
                : id == CSP_MASK_REPEAT ? CSP_BACKGROUND_REPEAT
                : id == CSP_MASK_POSITION ? CSP_BACKGROUND_POSITION
                : id == CSP_WEBKIT_MASK_POSITION_X ? CSP_BACKGROUND_POSITION_X
                                                   : CSP_BACKGROUND_POSITION_Y,
            true, value, value_size);
    } else if (id == CSP_GRID_AREA || id == CSP_GRID_ROW
               || id == CSP_GRID_ROW_START || id == CSP_GRID_ROW_END
               || id == CSP_GRID_COLUMN || id == CSP_GRID_COLUMN_START
               || id == CSP_GRID_COLUMN_END) {
        computed_grid_placement(sheet, style, id, value, value_size);
    } else if (id == CSP_TEXT_DECORATION || id == CSP_TEXT_DECORATION_COLOR
               || id == CSP_TEXT_DECORATION_STYLE
               || id == CSP_TEXT_DECORATION_THICKNESS) {
        computed_text_line_look(sheet, style, id, value, value_size);
    } else if (id == CSP_TEXT_UNDERLINE_OFFSET) {
        int offset = 0;
        if (computed_style_text_underline_offset(style, &offset))
            snprintf(value, value_size, "%dpx", offset);
        else snprintf(value, value_size, "auto");
    } else if (id == CSP_WORD_BREAK) {
        static const char *const names[4] = {
            "normal", "break-all", "keep-all", "break-word"};
        snprintf(value, value_size, "%s",
                 names[computed_style_word_break(style) & 3u]);
    } else if (id == CSP_OVERFLOW_WRAP || id == CSP_WORD_WRAP) {
        static const char *const names[4] = {
            "normal", "break-word", "anywhere", "normal"};
        snprintf(value, value_size, "%s",
                 names[computed_style_overflow_wrap(style) & 3u]);
    } else if (id == CSP_CLEAR) {
        static const char *const names[4] = {"none", "left", "right", "both"};
        snprintf(value, value_size, "%s", names[style->clear_mode & 3u]);
    } else if (id == CSP_TEXT_DECORATION_LINE) {
        /* Not inherited: only the lines this element itself declares. */
        bool underline = computed_style_has_text_underline(style);
        bool struck = computed_style_declares_text_struck(style);
        snprintf(value, value_size, "%s",
                 underline && struck ? "underline line-through"
                 : underline ? "underline" : struck ? "line-through" : "none");
    } else if (id == CSP_FLEX_GROW) {
        computed_style_format_scaled(
            value, value_size,
            style->flex_grow > 0 ? (unsigned long) style->flex_grow : 0ul,
            1000ul);
    } else if (id == CSP_FLEX_SHRINK) {
        computed_style_format_scaled(
            value, value_size, (unsigned long) style->flex_shrink, 512ul);
    } else if (id == CSP_FLEX_BASIS) {
        if (!style->has_flex_basis) {
            snprintf(value, value_size, "auto");
        } else if (style->flex_basis == STYLE_LENGTH_MIN_CONTENT) {
            snprintf(value, value_size, "min-content");
        } else if (style->flex_basis == STYLE_LENGTH_MAX_CONTENT) {
            snprintf(value, value_size, "max-content");
        } else if (style->flex_basis == STYLE_LENGTH_FIT_CONTENT) {
            snprintf(value, value_size, "fit-content");
        } else if (style->flex_basis_percent
                   && style->flex_basis_offset != 0) {
            snprintf(value, value_size, "calc(%d%% %c %dpx)",
                     style->flex_basis,
                     style->flex_basis_offset < 0 ? '-' : '+',
                     style->flex_basis_offset < 0
                         ? -style->flex_basis_offset
                         : style->flex_basis_offset);
        } else {
            computed_style_format_length(
                value, value_size, sheet, style->flex_basis,
                style->flex_basis_percent);
        }
    } else if (id == CSP_LIST_STYLE_TYPE) {
        const char *keyword = style->list_style_type == LIST_STYLE_NAMED
            ? style_mark(sheet, style->marks_id, STYLE_MARK_LIST_TYPE)
            : style_list_type_name(style->list_style_type == LIST_STYLE_AUTO
                                       ? style_auto_list_type(node)
                                       : style->list_style_type);
        if (keyword == NULL) keyword = "none";
        /* A marker string is kept without its closing quote. */
        snprintf(value, value_size, "%s%s", keyword,
                 keyword[0] == '"' ? "\"" : "");
    } else if (id == CSP_LIST_STYLE_IMAGE) {
        const char *image = style_mark(sheet, style->marks_id,
                                       STYLE_MARK_LIST_IMAGE);
        size_t used = 0;
        if (image == NULL) snprintf(value, value_size, "none");
        else if (!computed_url_text(bridge, image, value, value_size, &used))
            snprintf(value, value_size, "url(\"%s\")", image);
    } else if (id == CSP_LIST_STYLE_POSITION) {
        snprintf(value, value_size, "%s",
                 style->list_style_inside ? "inside" : "outside");
    } else if (id == CSP_TABLE_LAYOUT) {
        snprintf(value, value_size, "%s",
                 style->table_layout_fixed ? "fixed" : "auto");
    } else if (id == CSP_ASPECT_RATIO) {
        /* The older case owns an authored ratio; this is the initial value. */
        snprintf(value, value_size, "auto");
    } else {
        return false;
    }
    return true;
}

/* A serialized value as a JS string, noting whether it is empty. */
static JSValue computed_style_string(JSContext *context, const char *text,
                                     bool *empty)
{
    *empty = text[0] == '\0';
    return JS_NewString(context, text);
}

/* As computed_style_string, for a value whose long addresses the sheet keeps
   apart (style_shorten_image_urls). */
static JSValue computed_style_url_string(JSContext *context,
                                         const Stylesheet *sheet,
                                         const char *text, bool *empty)
{
    char *whole = style_expand_image_urls(sheet, text);
    if (whole == NULL) return computed_style_string(context, text, empty);
    JSValue value = computed_style_string(context, whole, empty);
    budget_free(sheet->budget, whole);
    return value;
}

static ComputedStylePropertyId computed_style_scroll_physical_id(
    ComputedStylePropertyId id, const ComputedStyle *style)
{
    bool padding = false, block = false, start = false;
    switch (id) {
    case CSP_SCROLL_PADDING_BLOCK_START: padding = true; /* fall through */
    case CSP_SCROLL_MARGIN_BLOCK_START: block = true; start = true; break;
    case CSP_SCROLL_PADDING_BLOCK_END: padding = true; /* fall through */
    case CSP_SCROLL_MARGIN_BLOCK_END: block = true; break;
    case CSP_SCROLL_PADDING_INLINE_START: padding = true; /* fall through */
    case CSP_SCROLL_MARGIN_INLINE_START: start = true; break;
    case CSP_SCROLL_PADDING_INLINE_END: padding = true; /* fall through */
    case CSP_SCROLL_MARGIN_INLINE_END: break;
    default: return id;
    }
    unsigned block_side, inline_side;
    computed_style_scroll_start_sides(style, &block_side, &inline_side);
    unsigned side = (block ? block_side : inline_side) ^ (start ? 0u : 2u);
    static const ComputedStylePropertyId physical[2][4] = {
        {CSP_SCROLL_MARGIN_TOP, CSP_SCROLL_MARGIN_RIGHT,
         CSP_SCROLL_MARGIN_BOTTOM, CSP_SCROLL_MARGIN_LEFT},
        {CSP_SCROLL_PADDING_TOP, CSP_SCROLL_PADDING_RIGHT,
         CSP_SCROLL_PADDING_BOTTOM, CSP_SCROLL_PADDING_LEFT}
    };
    return physical[padding ? 1u : 0u][side];
}

/* What a read resolved: the element (or pseudo-element) style and the
   geometry inputs the serializer needs. `id` and `name` are the physical
   property once a logical scroll-margin/padding name has been mapped. */
typedef struct {
    DomBridge *bridge;
    lxb_dom_node_t *node;
    ComputedStyle style;
    PseudoElement pseudo;
    ComputedStylePropertyId id;
    const char *name;
    size_t name_length;
    unsigned property_flags;
    int containing_width;
    /* Resolved without the layout flush its page would need (a trial):
       the answer holds only while the sheet's container_consults is still
       trial_consults after the value is serialized. */
    bool trial;
    uint32_t trial_consults;
} ComputedStyleRead;

/* Hands `value` back as the read's whole answer and ends resolution. */
static bool computed_style_answer(JSValue *answer, JSValue value)
{
    *answer = value;
    return false;
}

/* Whether `node` sits in a <head> that renders nothing, where the only
   container its container queries and units can find is the root element:
   <head> lays out no box, so it is never a query container. The root's
   contained size follows the viewport and the root's own style, never its
   content, so the container state the last complete layout measured is the
   one a new layout would measure while the journal leaves the root's style
   alone: no record on the root itself, no :has() answer that may move, no
   sheet change. A script probing colours or features with an element in the
   head (Stripe.js on npr.org) then reads a style-only value without the
   whole page's layout, as it does on a page without container queries. */
static bool computed_style_root_container_only(
    const DomBridge *bridge, lxb_dom_node_t *node,
    const ScriptMutationJournal *journal)
{
    const Stylesheet *sheet = bridge->stylesheet;
    if (journal == NULL
        || !script_mutations_exact(journal, SCRIPT_MUTATIONS_OWE_FOR_STYLE)
        || journal->relational_selector_sensitive
        || bridge->mutations_unrecorded
        || js_rt_bridge_shadow_roots_render((DomBridge *) bridge)
        || !style_container_layout_state_present(sheet)
        || !sheet->container_state_complete) return false;
    lxb_dom_node_t *head = NULL, *root = NULL;
    unsigned depth = 0;
    for (lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
        if (at->type == LXB_DOM_NODE_TYPE_DOCUMENT) break;
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT || ++depth > 64u)
            return false;
        if (at->parent != NULL
            && at->parent->type == LXB_DOM_NODE_TYPE_DOCUMENT) root = at;
        else if (at->local_name == LXB_TAG_HEAD && at->ns == LXB_NS_HTML)
            head = at;
    }
    if (root == NULL || root->local_name != LXB_TAG_HTML
        || root->ns != LXB_NS_HTML || head == NULL || head->parent != root)
        return false;
    SCRIPT_MUTATION_FACTS_CHECK(journal, "style-read");
    for (size_t i = 0; i < journal->count; i++) {
        const ScriptMutationRecord *record = &journal->records[i];
        if (record->kind == SCRIPT_MUTATION_UNKNOWN)
            SCRIPT_MUTATION_FACT_ACTED(journal, record,
                                       SCRIPT_MUTATION_EFFECT_UNCLASSIFIED,
                                       "root-container");
        if (record->kind == SCRIPT_MUTATION_UNKNOWN || record->node == root)
            return false;
    }
    ComputedStyle root_style = style_for_node(sheet, root, NULL);
    ComputedStyle head_style = style_for_node(sheet, head, &root_style);
    return head_style.display == DISPLAY_NONE;
}

/* Prove independence from stale container geometry by resolving the actual
   cascade of the element and its ancestors, uncached. A consultation counts
   even on a cached predicate, an inactive query or a unit with no container.
   Never write provisional styles to the CSSOM caches on a refusal. */
static int computed_style_without_container_flush(
    JSContext *context, DomBridge *bridge, lxb_dom_node_t *node,
    ComputedStylePropertyId id, int argc, JSValueConst *argv,
    ComputedStyle *style)
{
    switch (id) {
    case CSP_COLOR: case CSP_BACKGROUND_COLOR: case CSP_VISIBILITY:
    case CSP_POSITION: case CSP_DISPLAY: case CSP_Z_INDEX:
    case CSP_FONT_FAMILY: case CSP_FONT_SIZE:
    case CSP_BORDER_TOP_COLOR: case CSP_BORDER_RIGHT_COLOR:
    case CSP_BORDER_BOTTOM_COLOR: case CSP_BORDER_LEFT_COLOR:
        break;
    default: return 0; /* Only serializers which never read geometry. */
    }
    const Stylesheet *sheet = bridge->stylesheet;
    const ScriptMutationJournal *journal = bridge->mutations;
    if (!bridge->synchronous_layout_geometry_only
        || bridge->mutations_unrecorded || journal == NULL
        /* Moving focus does not reassign slots or alter shadow scopes.
           Prove the light-tree cascade independent of geometry as usual. */
        || (js_rt_bridge_shadow_roots_render(bridge)
            && (journal->count == 0
                || !script_mutations_only(journal, SCRIPT_MUTATION_EFFECT_FOCUS_MARKER)))
        || !script_mutations_exact(journal, SCRIPT_MUTATIONS_OWE_FOR_STYLE)
        || sheet->resolve_scratch == NULL || sheet->resolve_scratch->variable_cache
        || sheet->resolve_scratch->variable_cache_lease || js_rt_bridge_layout(bridge) == NULL
        || bridge->document == NULL || bridge->document->html == NULL)
        return 0;
    /* An already-current snapshot is cheaper than an uncached proof. This
       is only a hint; the normal flush checks all of its generations. */
    if (bridge->host != NULL && bridge->host->geometry_content_generation
            == bridge->document->content_generation) return 0;
    if (argc > 2) {
        if (!JS_IsString(argv[2])) return 0;
        size_t length;
        const char *pseudo = JS_ToCStringLen(context, &length, argv[2]);
        if (pseudo == NULL) return -1;
        JS_FreeCString(context, pseudo);
        if (length != 0) return 0;
    }
    lxb_dom_node_t *ancestors[32];
    size_t count = 0;
    lxb_dom_node_t *at = node;
    for (; at != NULL && at->type == LXB_DOM_NODE_TYPE_ELEMENT; at = at->parent) {
        if (count == sizeof(ancestors) / sizeof(ancestors[0])
            || at->ns != LXB_NS_HTML || document_node_is_shadow_carrier(at)
            || (at != node && document_shadow_carrier_of_host(at) != NULL))
            return 0;
        ancestors[count++] = at;
    }
    if (at != lxb_dom_interface_node(bridge->document->html)) return 0;
    uint32_t consults = style_container_consults(sheet);
    const ComputedStyle *parent = NULL;
    while (count != 0) {
        if (bridge->host != NULL && !js_rt_runtime_native_checkpoint(bridge->host)) {
            (void) js_rt_throw_task_interruption(context, "computed style interrupted");
            return -1;
        }
        *style = style_for_node(sheet, ancestors[--count], parent);
        if (style_container_consults(sheet) != consults) return 0;
        parent = style;
    }
    return 1;
}

/* Why a trial read was refused or accepted (the trace's counts). */
enum {
    COMPUTED_STYLE_TRIAL_ACCEPTED,
    COMPUTED_STYLE_TRIAL_GUARD,
    COMPUTED_STYLE_TRIAL_JOURNAL,
    COMPUTED_STYLE_TRIAL_PSEUDO,
    COMPUTED_STYLE_TRIAL_WATCHER,
    COMPUTED_STYLE_TRIAL_CONSULTED,
    COMPUTED_STYLE_TRIAL_SERIALIZER,
    COMPUTED_STYLE_TRIAL_OUTCOMES
};

#ifndef TILEFINCH_NO_TRACE
/* TILEFINCH_TRACE_CONTAINER_TRIAL (host only): count the reads the
   container-free trial accepted and refused, by reason, and print
   `container-trial accepted= ...` at exit. With the value `verify`, every
   accepted read is followed by the layout flush and a normal read, the two
   strings are compared (`container-trial-verify checked= mismatches=`, and
   up to eight `container-trial-verify-diff` lines), and the flushed value
   is answered: the browser then behaves as without the trial. */
static int computed_style_trial_trace_state = -1;
static unsigned long long
    computed_style_trial_counts[COMPUTED_STYLE_TRIAL_OUTCOMES];
static unsigned long long computed_style_trial_checked;
static unsigned long long computed_style_trial_mismatches;

static void computed_style_trial_report(void)
{
    const unsigned long long *n = computed_style_trial_counts;
    fprintf(stderr, "container-trial accepted=%llu refused-guard=%llu "
            "refused-journal=%llu refused-pseudo=%llu refused-watcher=%llu "
            "refused-consulted=%llu refused-serializer=%llu\n",
            n[COMPUTED_STYLE_TRIAL_ACCEPTED], n[COMPUTED_STYLE_TRIAL_GUARD],
            n[COMPUTED_STYLE_TRIAL_JOURNAL], n[COMPUTED_STYLE_TRIAL_PSEUDO],
            n[COMPUTED_STYLE_TRIAL_WATCHER], n[COMPUTED_STYLE_TRIAL_CONSULTED],
            n[COMPUTED_STYLE_TRIAL_SERIALIZER]);
    if (computed_style_trial_trace_state == 2)
        fprintf(stderr, "container-trial-verify checked=%llu mismatches=%llu\n",
                computed_style_trial_checked,
                computed_style_trial_mismatches);
}

/* 0 off, 1 counting, 2 verifying. */
static int computed_style_trial_trace(void)
{
    if (computed_style_trial_trace_state < 0) {
        const char *value = getenv("TILEFINCH_TRACE_CONTAINER_TRIAL");
        computed_style_trial_trace_state = value == NULL ? 0
            : strcmp(value, "verify") == 0 ? 2 : 1;
        if (computed_style_trial_trace_state != 0)
            atexit(computed_style_trial_report);
    }
    return computed_style_trial_trace_state;
}

static void computed_style_trial_note(unsigned outcome)
{
    static const char *const names[COMPUTED_STYLE_TRIAL_OUTCOMES] = {
        "accepted", "guard", "journal", "pseudo", "watcher", "consulted",
        "serializer"
    };
    if (computed_style_trial_trace() != 0)
        computed_style_trial_counts[outcome]++;
    if (tilefinch_trace_runtime_steps())
        fprintf(stderr, "computed-style-container-trial outcome=%s\n",
                names[outcome]);
}
#else
#define computed_style_trial_note(outcome) ((void) 0)
#endif

/* Whether a style-only read on a page whose styles can depend on container
   geometry may resolve without the layout flush, on trial (see
   computed_style_resolve). The flush also installs pending sheets, applies
   changes the journal does not name and composes shadow trees; the trial is
   tried only where none of that can be pending and a layout exists. The
   transition watcher takes its before-change styles when a read flushes
   (js_rt_notify_style_flushed): while it waits for one, the read flushes
   and notifies it as before. Pseudo-elements keep the flush. A layout
   that is only truncated (`dirty` false) has nothing pending for the
   journal to describe. 1 admits, 0 refuses, -1 on an exception. */
static int computed_style_trial_admits(JSContext *context, DomBridge *bridge,
                                       bool dirty, int argc,
                                       JSValueConst *argv)
{
    const ScriptMutationJournal *journal = bridge->mutations;
    if (bridge->synchronous_layout == NULL
        || bridge->synchronous_layout_images_only
        || bridge->layout == NULL || bridge->mutations_unrecorded
        || js_rt_bridge_shadow_roots_render(bridge)
        || bridge->document == NULL || bridge->document->html == NULL) {
        computed_style_trial_note(COMPUTED_STYLE_TRIAL_GUARD);
        return 0;
    }
    if (dirty
        && (journal == NULL
            || !script_mutations_exact(journal,
                                       SCRIPT_MUTATIONS_OWE_FOR_STYLE))) {
        computed_style_trial_note(COMPUTED_STYLE_TRIAL_JOURNAL);
        return 0;
    }
    if (argc > 2) {
        if (!JS_IsString(argv[2])) {
            computed_style_trial_note(COMPUTED_STYLE_TRIAL_PSEUDO);
            return 0;
        }
        size_t length = 0;
        const char *pseudo = JS_ToCStringLen(context, &length, argv[2]);
        if (pseudo == NULL) return -1;
        JS_FreeCString(context, pseudo);
        if (length != 0) {
            computed_style_trial_note(COMPUTED_STYLE_TRIAL_PSEUDO);
            return 0;
        }
    }
    if (js_rt_style_flushed_pending(context)) {
        computed_style_trial_note(COMPUTED_STYLE_TRIAL_WATCHER);
        return 0;
    }
    return 1;
}

static JSValue computed_style_trial_settle(
    JSContext *context, DomBridge *bridge, lxb_dom_node_t *node,
    const char *name, size_t name_length, int argc, JSValueConst *argv,
    uint32_t consults, JSValue value, bool *empty);

/* Resolves `name` (dashed, lower-case) on `node` for one read: the layout
   flush the property needs, then the cascade (memo, ancestor ring) and the
   pseudo-element argv[2] names. Returns true with `read` filled, or false
   with the read's whole answer in `answer` (custom properties, transition
   longhands, names nothing resolves, and exceptions).

   A style-only or custom-property read on a page with container queries or
   container state may skip the flush on trial (`trial_allowed`): the
   cascade (for a custom property, its lookup) resolves
   through the ordinary caches while the sheet's container_consults is
   watched. If nothing the read resolves consults a container query or unit
   (the caches re-count what they hold), the answer cannot depend on
   container geometry, the one thing the flush would change for it, and
   read->trial is set: the caller serializes and checks the count again
   (computed_style_trial_settle). Otherwise this flushes and resolves again
   without the trial; nothing resolved after the consultation is cached. */
static bool computed_style_resolve(JSContext *context, DomBridge *bridge,
                                   lxb_dom_node_t *node, const char *name,
                                   size_t name_length, int argc,
                                   JSValueConst *argv,
                                   ComputedStyleRead *read,
                                   JSValue *answer, bool *empty,
                                   bool trial_allowed)
{
    /* The single lookup every later decision dispatches on. Names arrive
       dashed and lower-case (__tilefinchCssName). */
    ComputedStylePropertyId id = computed_style_property_find(name);
    const bool custom_property = name_length >= 3 && name[0] == '-'
        && name[1] == '-';
    /* A name nothing resolves (not registered, not a custom property, not
       retained as text, not an SVG presentation attribute this element
       takes) serializes as ""
       whatever the cascade says: answer before any layout or cascade. */
    const bool retained_only = id == CSP_NONE && !custom_property
        && style_sparse_property_index(name, name_length) >= 0;
    if (id == CSP_NONE && !custom_property && !retained_only
        && !svg_presentation_attribute_relevant(node, name, name_length)) {
        return computed_style_answer(answer, computed_style_string(context, "", empty));
    }
    js_rt_bridge_note_parser_writes_for_layout(bridge);
    const unsigned property_flags =
        id == CSP_NONE ? 0u : computed_style_properties[id].flags;
    bool used_geometry_property = (property_flags & CSP_USED_GEOMETRY) != 0;
    /* Hydration often toggles a class and immediately asks whether a node
       is visible. These values resolve from the current DOM/cascade without
       rebuilding geometry. A geometry-only callback does not install
       pending stylesheets (a pending sheet change was installed above, by
       js_rt_bridge_settle_pending_sheets, when it could be), so such reads
       need no scratch flow even during resource changes. Other host
       callbacks can refresh the cascade and retain the conservative path,
       as do container-dependent rules.
       Container-relative units may exist only in style attributes; the
       last layout's collected container state reveals those too. */
    bool independent_style_property =
        custom_property || retained_only
        || (property_flags & CSP_STYLE_ONLY) != 0;
    const ScriptMutationJournal *journal = bridge->mutations;
    bool geometry_independent = !stylesheet_has_container_queries(bridge->stylesheet)
        && !style_container_layout_state_present(bridge->stylesheet);
    bool journal_complete = bridge->synchronous_layout_geometry_only
        || (journal != NULL && journal->count != 0
            && script_mutations_exact(journal,
                                      SCRIPT_MUTATIONS_OWE_FOR_STYLE));
    bool style_only = independent_style_property && journal_complete
        && (geometry_independent
            /* Only a read that would flush pays for the check. */
            || (bridge->relayout_dirty != NULL && *bridge->relayout_dirty
                && computed_style_root_container_only(bridge, node,
                                                      journal)));
    /* Transitions and the watcher's snapshots need the cascade, not
       geometry: only a stylesheet change waiting to be applied forces the
       flush. */
    bool cascade_only = computed_style_transition_id(id)
        || bridge->transition_read;
    bool sheet_stale = bridge->relayout_dirty != NULL
        && *bridge->relayout_dirty
        && !js_rt_bridge_mutations_exact(bridge,
                                         SCRIPT_MUTATIONS_OWE_FOR_STYLE);
    /* Overflow can request a later whole-page resource audit, but a
       geometry-only callback cannot install those sources. Rebuilding the
       same scratch flow for every transition property cannot freshen the
       cascade. Container-dependent rules still need their geometry. */
    /* The watcher temporarily rewinds attributes, not the whole document.
       A geometry callback cannot install a pending sheet or reconstruct
       historical containers. Keep the last container state until the live
       DOM is restored. Real reads and sheet-installing callbacks still flush. */
    bool cascade_refresh = sheet_stale
        && (!bridge->synchronous_layout_geometry_only
            || (!geometry_independent
                && bridge->transition_read != TRANSITION_HISTORICAL));
    /* A value from the cascade alone never consults the layout, so a
       truncated one has nothing to hide from it: the style-only
       properties (but transform, whose percentage translation reads the
       box) and custom properties, without container-dependent rules. */
    bool layout_free = geometry_independent
        && (custom_property || retained_only
            || (independent_style_property && id != CSP_TRANSFORM));
    int containing_width = 0, content_width = 0;
    PseudoElement pseudo = PSEUDO_NONE;
    ComputedStyle *style = &read->style;
    bool flush = cascade_only ? cascade_refresh
        : ((bridge->relayout_dirty != NULL && *bridge->relayout_dirty
            && !style_only)
           || (bridge->layout == NULL && used_geometry_property)
           /* Script never reads a truncated layout: a read that consumes
              layout completes it first (js_rt_bridge_layout). A
              container-free style-only read consumes none. */
           || (js_rt_bridge_layout_truncated(bridge) && !layout_free));
    read->trial = false;
    /* The trial stands in for geometry_independent: in style_only when the
       layout is dirty, in layout_free when it is only truncated. */
    bool dirty = bridge->relayout_dirty != NULL && *bridge->relayout_dirty;
    if (flush && trial_allowed && !geometry_independent && !cascade_only
        && independent_style_property && id != CSP_TRANSFORM
        && (journal_complete || !dirty)) {
        int admits = computed_style_trial_admits(context, bridge, dirty,
                                                 argc, argv);
        if (admits < 0) return computed_style_answer(answer, JS_EXCEPTION);
        read->trial = admits > 0;
        flush = !read->trial;
    }
    if (flush) {
        if (trial_allowed && !geometry_independent && !cascade_only) {
            int proof = computed_style_without_container_flush(
                context, bridge, node, id, argc, argv, &read->style);
            if (proof < 0)
                return computed_style_answer(answer, JS_EXCEPTION);
            if (proof > 0) {
#ifndef TILEFINCH_NO_TRACE
                if (tilefinch_trace_runtime_steps())
                    fprintf(stderr, "computed-style-container-proof property=%s\n", name);
#endif
                goto resolved;
            }
        }
#ifndef TILEFINCH_NO_TRACE
        if (tilefinch_trace_runtime_steps())
            fprintf(stderr, "computed-style-layout property=%s independent=%d queries=%d containers=%d\n",
                    name, (int) independent_style_property,
                    (int) stylesheet_has_container_queries(bridge->stylesheet),
                    (int) style_container_layout_state_present(bridge->stylesheet));
#endif
        if (js_rt_bridge_flush_synchronous_layout(bridge, node)) {
            if (!js_rt_notify_style_flushed(context)) return computed_style_answer(answer, JS_EXCEPTION);
            node = js_rt_bridge_node_arg(context, bridge, argv[0]);
            if (JS_HasException(context))
                return computed_style_answer(answer, JS_EXCEPTION);
            if (node == NULL || bridge->stylesheet == NULL)
                return computed_style_answer(answer, computed_style_string(context, "", empty));
        }
    } else if (!cascade_only && js_rt_style_flushed_pending(context)) {
        /* This read settles style without a layout: it is a style change
           event all the same, so what it sees is the before-change style
           of a write that follows it in this task. */
        if (!js_rt_notify_style_flushed(context)) return computed_style_answer(answer, JS_EXCEPTION);
        node = js_rt_bridge_node_arg(context, bridge, argv[0]);
        if (JS_HasException(context))
            return computed_style_answer(answer, JS_EXCEPTION);
        if (node == NULL || bridge->stylesheet == NULL)
            return computed_style_answer(answer, computed_style_string(context, "", empty));
    }
    if (custom_property || retained_only) {
        /* A custom property's value comes from the custom-property rules
           of the element and its ancestors (style_custom_property_value),
           not from the element's computed style: no cascade. */
        PseudoElement custom_pseudo = PSEUDO_NONE;
        if (argc > 2) {
            size_t pseudo_length = 0;
            const char *pseudo_name =
                JS_ToCStringLen(context, &pseudo_length, argv[2]);
            if (pseudo_name == NULL) {
                return computed_style_answer(answer, JS_EXCEPTION);
            }
            if ((pseudo_length == 8 && memcmp(pseudo_name, "::before", 8) == 0)
                || (pseudo_length == 7
                    && memcmp(pseudo_name, ":before", 7) == 0))
                custom_pseudo = PSEUDO_BEFORE;
            else if ((pseudo_length == 7
                      && memcmp(pseudo_name, "::after", 7) == 0)
                     || (pseudo_length == 6
                         && memcmp(pseudo_name, ":after", 6) == 0))
                custom_pseudo = PSEUDO_AFTER;
            JS_FreeCString(context, pseudo_name);
        }
        /* A trial watches the count over the lookup (the variable cache
           re-counts what it holds): a lookup that consulted a container
           flushes and is made again. */
        const uint32_t consults = bridge->stylesheet->container_consults;
        style_container_units_for_node((Stylesheet *) bridge->stylesheet,
                                       node, custom_pseudo);
        char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
        struct StyleLongValue *mark = bridge->stylesheet->long_values;
        /* A property kept only as its declared text answers with that;
           script spells it (cssom-values.js). */
        const char *custom_value = !retained_only
            ? style_custom_property_text(
                  bridge->stylesheet, node, custom_pseudo, name, name_length,
                  small)
            : custom_pseudo == PSEUDO_NONE && style_retained_property_value(
                  bridge->stylesheet, node, name, name_length, small,
                  sizeof(small)) ? small : NULL;
        JSValue value = computed_style_url_string(
            context, bridge->stylesheet,
            custom_value == NULL ? "" : custom_value, empty);
        if (retained_only) *empty = true;
        style_long_values_end(bridge->stylesheet, mark);
        if (read->trial && !JS_IsException(value)) {
            if (bridge->stylesheet->container_consults != consults) {
                JS_FreeValue(context, value);
                computed_style_trial_note(COMPUTED_STYLE_TRIAL_CONSULTED);
                return computed_style_resolve(context, bridge, node, name,
                                              name_length, argc, argv, read,
                                              answer, empty, false);
            }
            value = computed_style_trial_settle(context, bridge, node, name,
                                                name_length, argc, argv,
                                                consults, value, empty);
        }
        return computed_style_answer(answer, value);
    }
    if (computed_style_transition_id(id)) {
        PseudoElement transition_pseudo = PSEUDO_NONE;
        if (argc > 2) {
            const char *pseudo_name = JS_ToCString(context, argv[2]);
            if (pseudo_name == NULL) {
                return computed_style_answer(answer, JS_EXCEPTION);
            }
            if (strcmp(pseudo_name, "::before") == 0
                || strcmp(pseudo_name, ":before") == 0)
                transition_pseudo = PSEUDO_BEFORE;
            else if (strcmp(pseudo_name, "::after") == 0
                     || strcmp(pseudo_name, ":after") == 0)
                transition_pseudo = PSEUDO_AFTER;
            JS_FreeCString(context, pseudo_name);
        }
        StyleTransitionKind animation = computed_animation_kind(id);
        StyleTransitionComputed transition;
        if (animation == STYLE_TRANSITION_SHORTHAND)
            (void) style_transition_computed(bridge->stylesheet, node,
                                             transition_pseudo, &transition);
        /* Keyword lists fit the stack buffer; long linear() easings are
           measured and built on the JS heap. */
        char transition_value[640];
        size_t length = animation != STYLE_TRANSITION_SHORTHAND
            ? style_animation_value(bridge->stylesheet, node,
                                    transition_pseudo, animation,
                                    transition_value,
                                    sizeof(transition_value))
            : computed_transition_value(id, &transition, transition_value,
                                        sizeof(transition_value));
        if (length < sizeof(transition_value))
            return computed_style_answer(answer, computed_style_string(context, transition_value, empty));
        char *long_value = js_malloc(context, length + 1u);
        if (long_value == NULL) return computed_style_answer(answer, JS_EXCEPTION);
        if (animation != STYLE_TRANSITION_SHORTHAND)
            (void) style_animation_value(bridge->stylesheet, node,
                                         transition_pseudo, animation,
                                         long_value, length + 1u);
        else
            (void) computed_transition_value(id, &transition, long_value,
                                             length + 1u);
        JSValue value = computed_style_string(context, long_value, empty);
        js_free(context, long_value);
        return computed_style_answer(answer, value);
    }
    bool padding_geometry = id == CSP_WIDTH || id == CSP_HEIGHT
        || id == CSP_PADDING || id == CSP_PADDING_TOP
        || id == CSP_PADDING_RIGHT || id == CSP_PADDING_BOTTOM
        || id == CSP_PADDING_LEFT;
    /* Used widths still need their geometry walk. Container-dependent
       cascades are reusable under the container-state generation, after
       the same synchronous layout flush required above. */
    bool memoizable = !padding_geometry;
    __typeof__(bridge->computed_style_memo) *memo =
        &bridge->computed_style_memo;
    uint64_t content_generation = bridge->document == NULL
        ? 0 : bridge->document->content_generation;
    /* The trial's window: from here to the end of the cascade, and the
       caller's serialization after it. */
    if (read->trial) {
        read->trial_consults = bridge->stylesheet->container_consults;
        bridge->computed_style_trial = true;
        bridge->computed_style_trial_consults = read->trial_consults;
    }
    if (memoizable && memo->node == node
        && memo->content_generation == content_generation
        && computed_style_inputs_hold(bridge, &memo->inputs)) {
        *style = memo->style;
        if (memo->consulted)
            ((Stylesheet *) bridge->stylesheet)->container_consults++;
        style_container_units_for_node(
            (Stylesheet *) bridge->stylesheet, node, PSEUDO_NONE);
#ifndef TILEFINCH_NO_TRACE
        computed_style_verify_served(bridge, CACHE_VERIFY_MEMO, node, style,
                                     memo->consulted, NULL, NULL);
#endif
    } else {
        bool consulted = false;
        if (!bridge_computed_style(bridge, node, style,
                                   padding_geometry ? &containing_width
                                                    : NULL,
                                   &content_width, &consulted)) {
            memo->node = NULL;
            bridge->computed_style_trial = false;
            return computed_style_answer(
                answer, js_rt_throw_task_interruption(
                            context, "computed style interrupted"));
        }
        memo->node = memoizable && !computed_style_trial_spent(bridge)
            ? node : NULL;
        if (memo->node != NULL) {
            computed_style_inputs_capture(bridge, &memo->inputs);
            memo->content_generation = content_generation;
            memo->style = *style;
            memo->consulted = consulted;
        }
    }
    /* A light child the flat tree leaves out has no box (style_for_node
       resolves it display:none for layout), but getComputedStyle reports
       its cascaded display, as browsers do for an unslotted element. */
    if (!computed_style_trial_spent(bridge)
        && style->display == DISPLAY_NONE && node->parent != NULL
        && document_shadow_carrier_of_host(node->parent) != NULL
        && !document_shadow_light_child_rendered(
               document_shadow_carrier_of_host(node->parent), node)) {
        ComputedStyle parent_style;
        if (bridge_computed_style(bridge, node->parent, &parent_style,
                                  NULL, NULL, NULL)) {
            parent_style.shadow_host = 0;
            ComputedStyle cascaded = style_for_node(
                bridge->stylesheet, node, &parent_style);
            style->display = cascaded.display;
        }
    }
    bool margin_percent = computed_style_margin_id(id)
        && !computed_style_trial_spent(bridge)
        && computed_style_use_margin(bridge, node, style, false);
    if (read->trial) {
        bridge->computed_style_trial = false;
        if (bridge->stylesheet->container_consults != read->trial_consults) {
            computed_style_trial_note(COMPUTED_STYLE_TRIAL_CONSULTED);
            return computed_style_resolve(context, bridge, node, name,
                                          name_length, argc, argv, read,
                                          answer, empty, false);
        }
    }
    if (argc > 2) {
        size_t pseudo_length = 0;
        const char *pseudo_name =
            JS_ToCStringLen(context, &pseudo_length, argv[2]);
        if (pseudo_name == NULL) {
            return computed_style_answer(answer, JS_EXCEPTION);
        }
        if ((pseudo_length == 8 && memcmp(pseudo_name, "::before", 8) == 0)
            || (pseudo_length == 7
                && memcmp(pseudo_name, ":before", 7) == 0)) {
            pseudo = PSEUDO_BEFORE;
        } else if ((pseudo_length == 7
                    && memcmp(pseudo_name, "::after", 7) == 0)
                   || (pseudo_length == 6
                       && memcmp(pseudo_name, ":after", 6) == 0)) {
            pseudo = PSEUDO_AFTER;
        }
        if (pseudo_length == 13 && memcmp(pseudo_name, "::placeholder", 13) == 0)
            pseudo = PSEUDO_PLACEHOLDER;
        else if (pseudo_length == 10
                 && memcmp(pseudo_name, "::backdrop", 10) == 0)
            pseudo = PSEUDO_BACKDROP;
        if (pseudo != PSEUDO_NONE) {
            /* A pseudo-element's containing block is its originating
               element, whose style this is. */
            ComputedStyle parent_style = *style;
            *style = style_for_pseudo(bridge->stylesheet, node, pseudo,
                                     &parent_style);
        }
        JS_FreeCString(context, pseudo_name);
    }
    if (pseudo != PSEUDO_NONE) {
        containing_width = content_width;
        margin_percent = computed_style_margin_id(id)
            && computed_style_use_margin(bridge, node, style, true);
    } else if (padding_geometry) {
        containing_width = computed_style_padding_basis(
            bridge, node, style, containing_width);
    }
    bool from_box = pseudo == PSEUDO_NONE && bridge->transition_read == 0
        && computed_style_edge_from_box(style, id);
    /* Only a percentage or `auto` makes a transform, an offset or a margin
       depend on a box: lay it out for that one, then answer afresh. */
    if (!flush && bridge->transition_read == 0
        && (id == CSP_TRANSFORM && pseudo == PSEUDO_NONE
            ? style->transform_x_percent || style->transform_y_percent
              || style->transform_x > STYLE_LENGTH_DIRECT_LIMIT
              || style->transform_y > STYLE_LENGTH_DIRECT_LIMIT
            : margin_percent || from_box)
        && (bridge->layout == NULL
            || (bridge->relayout_dirty != NULL && *bridge->relayout_dirty))
        && js_rt_bridge_flush_synchronous_layout(bridge, node)) {
        if (!js_rt_notify_style_flushed(context))
            return computed_style_answer(answer, JS_EXCEPTION);
        node = js_rt_bridge_node_arg(context, bridge, argv[0]);
        if (JS_HasException(context))
            return computed_style_answer(answer, JS_EXCEPTION);
        if (node == NULL || bridge->stylesheet == NULL)
            return computed_style_answer(
                answer, computed_style_string(context, "", empty));
        if (bridge->relayout_dirty == NULL || !*bridge->relayout_dirty)
            return computed_style_resolve(context, bridge, node, name,
                                          name_length, argc, argv, read,
                                          answer, empty, false);
    }
    if (from_box) computed_style_use_edges(bridge, node, style, id);
resolved:;
    ComputedStylePropertyId physical_id =
        computed_style_scroll_physical_id(id, style);
    if (physical_id != id) {
        id = physical_id;
        name = computed_style_properties[id].name;
        name_length = strlen(name);
    }
    read->bridge = bridge;
    read->node = node;
    read->pseudo = pseudo;
    read->id = id;
    read->name = name;
    read->name_length = name_length;
    read->property_flags = property_flags;
    read->containing_width = containing_width;
    return true;
}

static void content_alignment_css(JustifyContent alignment,
    JustifyContent fallback, char *value, size_t value_size)
{
    static const char *const names[JUSTIFY_KEYWORD_COUNT] = {
        "flex-start", "center", "flex-end", "space-between",
        "space-around", "space-evenly", "stretch", "start", "end",
        "flex-start", "left", "right", "unsafe center"
    };
    unsigned keyword = alignment & (unsigned) ~JUSTIFY_SAFE;
    snprintf(value, value_size, "%s%s",
             alignment & JUSTIFY_SAFE ? "safe " : "",
             names[keyword < JUSTIFY_KEYWORD_COUNT ? keyword : fallback]);
}

static bool computed_background_layers(const ComputedStyleRead *read,
                                       char *value, size_t size);

static bool computed_display_lays_out_items(DisplayMode display)
{
    return display == DISPLAY_FLEX || display == DISPLAY_INLINE_FLEX
        || display == DISPLAY_GRID || display == DISPLAY_INLINE_GRID;
}

/* The block-level display an inline-level one computes to on a float, an
   out-of-flow box or an item (CSS Display 2.7). */
static DisplayMode computed_display_blockified(DisplayMode display)
{
    switch (display) {
    case DISPLAY_INLINE:
    case DISPLAY_INLINE_BLOCK: return DISPLAY_BLOCK;
    case DISPLAY_INLINE_FLEX: return DISPLAY_FLEX;
    case DISPLAY_INLINE_GRID: return DISPLAY_GRID;
    default: return display;
    }
}

/* Whether the box is laid out by a flex or grid container, or is the root:
   its display computes to the block-level one. A display: contents parent
   has no box, so its own container counts. */
static bool computed_display_is_item(DomBridge *bridge, lxb_dom_node_t *node,
                                     const ComputedStyle *style,
                                     PseudoElement pseudo)
{
    lxb_dom_node_t *at = node;
    DisplayMode display = style->display;
    if (pseudo != PSEUDO_NONE) {
        ComputedStyle own;
        if (!bridge_computed_style(bridge, node, &own, NULL, NULL, NULL))
            return false;
        display = own.display;
    } else {
        display = DISPLAY_CONTENTS;
    }
    for (unsigned depth = 0; display == DISPLAY_CONTENTS && depth < 64;
         depth++) {
        at = document_flat_parent(at);
        if (at == NULL) return false;
        if (at->type == LXB_DOM_NODE_TYPE_DOCUMENT) return depth == 0;
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT
            || document_node_is_shadow_carrier(at)) continue;
        ComputedStyle container;
        if (!bridge_computed_style(bridge, at, &container, NULL, NULL, NULL))
            return false;
        display = container.display;
    }
    return computed_display_lays_out_items(display);
}

/* A retained keyword that stands for the property's initial value. */
/* The computed overflow-x or overflow-y: clip pairs only with visible. */
static const char *computed_overflow_word(const ComputedStyle *style, bool y)
{
    bool scrolls = y ? style->overflow_y_scroll : style->overflow_x_scroll;
    bool other_scrolls = y
        ? style->overflow_x_scroll && !style->overflow_x_clip_only
        : style->overflow_y_scroll && !style->overflow_y_clip_only;
    if (y ? style->overflow_y_clip_only : style->overflow_x_clip_only)
        return other_scrolls ? "hidden" : "clip";
    if (y ? style->overflow_y_hidden : computed_style_overflow_x_hidden(style))
        return "hidden";
    return scrolls ? "auto" : "visible";
}

static bool computed_style_initial_keyword(const char *value)
{
    return strcasecmp(value, "initial") == 0
        || strncasecmp(value, "revert", 6) == 0;
}

/* The cursor the default style sheet gives an element. */
static const char *computed_style_default_cursor(lxb_dom_node_t *node)
{
    size_t length = 0;
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return NULL;
    switch (node->local_name) {
        case LXB_TAG_A:
        case LXB_TAG_AREA:
            return document_attribute(node, "href", &length) != NULL
                ? "pointer" : NULL;
        case LXB_TAG_TEXTAREA:
            return "text";
        case LXB_TAG_INPUT: {
            static const char *const pressed[] = {
                "button", "submit", "reset", "file", "image", "color",
                "range", "checkbox", "radio"
            };
            const char *type = document_attribute(node, "type", &length);
            for (size_t i = 0; type != NULL
                 && i < sizeof(pressed) / sizeof(pressed[0]); i++)
                if (length == strlen(pressed[i])
                    && strncasecmp(type, pressed[i], length) == 0)
                    return "default";
            return "text";
        }
        case LXB_TAG_LABEL:
        case LXB_TAG_BUTTON:
        case LXB_TAG_SELECT:
        case LXB_TAG_OPTGROUP:
        case LXB_TAG_OPTION:
            return "default";
        default:
            return NULL;
    }
}

/* The nearest ancestor's retained value of an inherited property: a
   pseudo-element's parent is its originating element. */
static bool computed_style_inherited_text(
    DomBridge *bridge, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name, char *value, size_t value_size)
{
    for (lxb_dom_node_t *at = pseudo != PSEUDO_NONE ? node : node->parent;
         at != NULL; at = at->parent)
        if (style_retained_property_value(
                bridge->stylesheet, at, name, strlen(name),
                value, value_size)
            && strcasecmp(value, "inherit") != 0) return true;
    return false;
}

/* Serializes a resolved read into `value`, which holds value_size bytes:
   at least 640, because the bounded grid-template-areas parser accepts up
   to 511 source bytes and canonical row separators can add a few, and a
   truncated prefix would be a misleading value. Retained authored text
   (SVG presentation attributes, sparse scroll and modern properties) takes
   precedence over the computed fields. Needs no JSContext. */
static void computed_style_serialize(const ComputedStyleRead *read,
                                     char *value, size_t value_size)
{
    DomBridge *bridge = read->bridge;
    lxb_dom_node_t *node = read->node;
    const ComputedStyle *style = &read->style;
    PseudoElement pseudo = read->pseudo;
    ComputedStylePropertyId id = read->id;
    const char *name = read->name;
    size_t name_length = read->name_length;
    unsigned property_flags = read->property_flags;
    int containing_width = read->containing_width;
    static const char *display_names[] = {
        "inline", "inline-block", "inline-flex", "inline-grid", "block",
        "flow-root", "flex", "grid", "table", "table-row", "table-cell",
        "table-row-group", "table-header-group", "table-footer-group",
        "table-column", "contents", "none"
    };
    bool svg_presentation = svg_presentation_attribute_relevant(
        node, name, name_length);
    bool retained_presentation = svg_presentation
        && style_retained_presentation_value(
            bridge->stylesheet, node, name, name_length,
            value, value_size);
    size_t presentation_length = 0;
    const char *presentation = !retained_presentation && svg_presentation
        ? document_attribute(node, name, &presentation_length) : NULL;
    /* Retained authored text belongs to the element. A pseudo-element still
       has these properties; it reports their computed or initial value. */
    bool sparse_scroll = (property_flags & CSP_SPARSE_SCROLL) != 0;
    bool sparse_modern = (property_flags & CSP_SPARSE_MODERN) != 0;
    bool retained_scroll = sparse_scroll && pseudo == PSEUDO_NONE
        && (retained_scroll_box_value(
                bridge->stylesheet, node, style, name, name_length,
                value, value_size)
            || style_retained_property_value(
                bridge->stylesheet, node, name, name_length,
                value, value_size));
    if (retained_scroll
        && ((id >= CSP_SCROLL_MARGIN_BOTTOM && id <= CSP_SCROLL_MARGIN_TOP)
            || (id >= CSP_SCROLL_PADDING_BOTTOM
                && id <= CSP_SCROLL_PADDING_TOP))) {
        computed_style_scroll_length(bridge->stylesheet, style,
                                     value, value_size);
    }
    bool passed_on = id == CSP_CURSOR || id == CSP_ACCENT_COLOR;
    if (retained_scroll && passed_on
        && (strcasecmp(value, "inherit") == 0
            || strcasecmp(value, "unset") == 0)) retained_scroll = false;
    for (lxb_dom_node_t *at = node;
         passed_on && !retained_scroll && at != NULL; at = at->parent) {
        const char *own = NULL;
        if ((at != node || pseudo != PSEUDO_NONE)
            && style_retained_property_value(
                   bridge->stylesheet, at, name, name_length, value,
                   value_size)) {
            if (strcasecmp(value, "inherit") == 0
                || strcasecmp(value, "unset") == 0) continue;
            own = value;
        } else if (id == CSP_CURSOR
                   && (own = computed_style_default_cursor(at)) != NULL) {
            snprintf(value, value_size, "%s", own);
        }
        retained_scroll = own != NULL;
    }
    uint32_t accent = style->color;
    if (retained_scroll && id == CSP_ACCENT_COLOR
        && (strcasecmp(value, "currentcolor") == 0
            || style_parse_color(bridge->stylesheet, value, strlen(value),
                                 &accent)))
        (void) serialize_computed_color(value, value_size, accent, 255);
    if (retained_scroll && computed_style_initial_keyword(value))
        retained_scroll = false;
    if (id == CSP_POSITION_TRY) {
        /* A shorthand, serialized from its longhands: the order only when
           it is not normal. */
        char order[24] = "";
        if (pseudo == PSEUDO_NONE
            && style_retained_property_value(bridge->stylesheet, node,
                   "position-try-order", 18, value, value_size)
            && strcasecmp(value, "normal") != 0
            && strlen(value) < sizeof(order))
            snprintf(order, sizeof(order), "%s", value);
        if (pseudo != PSEUDO_NONE
            || !style_retained_property_value(bridge->stylesheet, node,
                   "position-try-fallbacks", 22, value, value_size))
            snprintf(value, value_size, "none");
        size_t length = strlen(value);
        size_t order_length = strlen(order);
        if (order_length != 0 && order_length + 1u + length < value_size) {
            memmove(value + order_length + 1u, value, length + 1u);
            memcpy(value, order, order_length);
            value[order_length] = ' ';
        }
        return;
    }
    /* Vendor aliases are retained under their standard names. */
    const char *retained_modern_name =
        id == CSP_WEBKIT_USER_SELECT ? "user-select"
        : id == CSP_WEBKIT_TEXT_SIZE_ADJUST ? "text-size-adjust"
        : id == CSP_WEBKIT_BACKDROP_FILTER ? "backdrop-filter"
        : id == CSP_INSET_AREA ? "position-area" : name;
    if (id == CSP_COLOR_SCHEME) value[0] = '\0';
    bool retained_modern = sparse_modern && pseudo == PSEUDO_NONE
        && style_retained_property_value(
            bridge->stylesheet, node, retained_modern_name,
            strlen(retained_modern_name), value, value_size)
        && !computed_style_initial_keyword(value);
    if (id == CSP_COLOR_SCHEME
        && (value[0] == '\0' || strcasecmp(value, "inherit") == 0
            || strcasecmp(value, "unset") == 0))
        retained_modern = computed_style_inherited_text(
            bridge, node, pseudo, name, value, value_size)
            && !computed_style_initial_keyword(value);
    bool serialize_computed_modern = sparse_modern
        && (id == CSP_USER_SELECT
            || id == CSP_WEBKIT_USER_SELECT
            || id == CSP_TOUCH_ACTION
            || id == CSP_RESIZE
            || id == CSP_FIELD_SIZING
            || id == CSP_TEXT_WRAP
            || id == CSP_TEXT_WRAP_STYLE
            || id == CSP_ISOLATION
            || id == CSP_TEXT_SIZE_ADJUST
            || id == CSP_WEBKIT_TEXT_SIZE_ADJUST);
    bool authored_text_adjust_none = retained_modern
        && (id == CSP_TEXT_SIZE_ADJUST
            || id == CSP_WEBKIT_TEXT_SIZE_ADJUST)
        && strcasecmp(value, "none") == 0;
    bool authored_touch_manipulation = retained_modern
        && id == CSP_TOUCH_ACTION
        && strcasecmp(value, "manipulation") == 0;
    bool authored_touch_combined = retained_modern
        && id == CSP_TOUCH_ACTION
        && (strcasecmp(value, "pan-x pan-y") == 0
            || strcasecmp(value, "pan-y pan-x") == 0);
    if (retained_presentation || retained_scroll
        || (retained_modern && !serialize_computed_modern)) {
        /* Already serialized into value. */
        return;
    }
    if (presentation != NULL
        && presentation_length < value_size) {
        /* SVG presentation attributes participate at author origin with
           lower specificity than an authored rule.  The retained branches
           above have already given CSS its precedence; serialize the
           attribute before sparse-property initial values so `cursor` on a
           graphics element does not collapse back to `auto`. */
        memcpy(value, presentation, presentation_length);
        value[presentation_length] = '\0';
        return;
    }
    if (sparse_modern) {
        if (id == CSP_USER_SELECT
            || id == CSP_WEBKIT_USER_SELECT) {
            static const char *const values[] = {
                "auto", "text", "none", "all"
            };
            unsigned mode = computed_style_user_select(style);
            snprintf(value, value_size, "%s",
                     mode < 4u ? values[mode] : "auto");
        } else if (id == CSP_TOUCH_ACTION) {
            static const char *const values[] = {
                "auto", "none", "pan-x", "pan-y"
            };
            _Static_assert(sizeof(values) / sizeof(values[0]) == 4u,
                           "touch_action is a 2-bit field");
            snprintf(value, value_size, "%s",
                     authored_touch_manipulation ? "manipulation"
                     : (authored_touch_combined ? "pan-x pan-y"
                     : values[style->touch_action & 3u]));
        } else if (id == CSP_RESIZE) {
            static const char *const values[] = {
                "none", "both", "horizontal", "vertical"
            };
            _Static_assert(sizeof(values) / sizeof(values[0]) == 4u,
                           "resize_mode is a 2-bit field");
            snprintf(value, value_size, "%s",
                     values[style->resize_mode & 3u]);
        } else if (id == CSP_FIELD_SIZING) {
            snprintf(value, value_size, "%s",
                     style->field_sizing_content ? "content" : "fixed");
        } else if (id == CSP_BOX_DECORATION_BREAK) {
            snprintf(value, value_size, "%s",
                     style->box_decoration_clone ? "clone" : "slice");
        } else if (id == CSP_TEXT_WRAP
                   || id == CSP_TEXT_WRAP_STYLE) {
            StyleTextWrap mode = computed_style_text_wrap(style);
            snprintf(value, value_size, "%s",
                     mode == STYLE_TEXT_WRAP_BALANCE ? "balance"
                     : (mode == STYLE_TEXT_WRAP_PRETTY ? "pretty"
                        : (id == CSP_TEXT_WRAP_STYLE
                           ? "auto" : "wrap")));
        } else if (id == CSP_ISOLATION) {
            snprintf(value, value_size, "%s",
                     computed_style_isolation_isolate(style)
                         ? "isolate" : "auto");
        } else if (id == CSP_TEXT_SIZE_ADJUST
                   || id == CSP_WEBKIT_TEXT_SIZE_ADJUST) {
            if (authored_text_adjust_none) {
                snprintf(value, value_size, "100%%");
            } else if (style->font_size_unit != 0u) {
                snprintf(value, value_size, "%u%%",
                         (unsigned) style->font_size_unit - 1u);
            } else {
                snprintf(value, value_size, "auto");
            }
        } else if (id == CSP_BORDER_START_START_RADIUS
                   || id == CSP_BORDER_START_END_RADIUS
                   || id == CSP_BORDER_END_START_RADIUS
                   || id == CSP_BORDER_END_END_RADIUS) {
            /* Not authored as a logical longhand, so the used value is the
               physical corner this one maps to under the element's writing
               mode and direction. The name is border-<block>-<inline>-radius;
               corners run top-left, top-right, bottom-right, bottom-left. */
            bool block_start = id == CSP_BORDER_START_START_RADIUS
                || id == CSP_BORDER_START_END_RADIUS;
            bool inline_start = (id == CSP_BORDER_START_START_RADIUS
                                 || id == CSP_BORDER_END_START_RADIUS)
                != computed_style_direction_rtl(style);
            unsigned writing_mode = computed_style_writing_mode(style);
            bool top = writing_mode == 0u ? block_start : inline_start;
            bool left = writing_mode == 0u ? inline_start
                : (writing_mode == 2u ? block_start : !block_start);
            computed_radius_text(
                stylesheet_border_radius_code(bridge->stylesheet, style),
                top ? (left ? 0u : 1u) : (left ? 3u : 2u), value, value_size);
        } else {
            /* Nothing authored on this element. `none` is the initial value
               of only some of these; the rest have a retained inherited
               state or a different initial keyword. */
            snprintf(value, value_size, "%s",
                     computed_style_sparse_modern_initial(style, id));
        }
        return;
    }
    if (sparse_scroll) {
        const char *initial =
            id == CSP_SCROLL_SNAP_ALIGN
                ? "none"
            : id == CSP_SCROLL_SNAP_STOP
                ? "normal"
            : id == CSP_SCROLL_SNAP_TYPE
                ? "none"
            : id == CSP_SCROLLBAR_COLOR
                ? "auto"
            : id == CSP_SCROLLBAR_WIDTH
                ? "auto"
            : id == CSP_CURSOR || id == CSP_ACCENT_COLOR
                ? "auto"
            : id == CSP_SCROLL_BEHAVIOR
                ? "auto"
            : id == CSP_OVERSCROLL_BEHAVIOR
                ? "auto"
            : id == CSP_OVERSCROLL_BEHAVIOR_X
                ? "auto"
            : id == CSP_OVERSCROLL_BEHAVIOR_Y
                ? "auto"
            : id == CSP_OVERSCROLL_BEHAVIOR_INLINE
                ? "auto"
            : id == CSP_OVERSCROLL_BEHAVIOR_BLOCK
                ? "auto"
                : "0px";
        snprintf(value, value_size, "%s", initial);
        return;
    }
    if (name_length >= 3 && name[0] == '-' && name[1] == '-') {
        (void) style_custom_property_value(
            bridge->stylesheet, node, pseudo, name, name_length,
            value, value_size);
        return;
    }
    switch (id) {
    case CSP_DISPLAY: {
        /* CSS Display 2.7: floats and absolutely positioned boxes compute
           to their blockified display; a list item serializes as such. */
        DisplayMode display = style->display;
        const DisplayMode block = computed_display_blockified(display);
        if (block != display
            && (style->float_mode != FLOAT_NONE || style->out_of_flow
                || style->fixed_position
                || computed_display_is_item(bridge, node, style, pseudo)))
            display = block;
        snprintf(value, value_size, "%s",
                 display == DISPLAY_BLOCK && style->list_item
                     ? "list-item" : display_names[display]);
        break;
    }
    case CSP_VISIBILITY: {
        snprintf(value, value_size, "%s",
                 style->visibility_hidden ? "hidden" : "visible");
        break;
    }
    case CSP_OPACITY: {
        /* Painting keeps opacity in one byte on the PSP. Recover the
           shortest decimal (up to thousandths) which quantizes to that byte
           so common authored values such as .5 and .25 retain their CSS
           computed serialization instead of leaking 8-bit paint rounding. */
        bool formatted = false;
        unsigned scale = 10;
        for (int digits = 1; digits <= 3 && !formatted; digits++, scale *= 10) {
            unsigned candidate =
                ((unsigned) style->opacity * scale + 127u) / 255u;
            if ((candidate * 255u + scale / 2u) / scale != style->opacity) {
                continue;
            }
            snprintf(value, value_size, "%u.%0*u",
                     candidate / scale, digits, candidate % scale);
            size_t used = strlen(value);
            while (used > 1 && value[used - 1] == '0') value[--used] = '\0';
            if (used > 1 && value[used - 1] == '.') value[--used] = '\0';
            formatted = true;
        }
        if (!formatted) snprintf(value, value_size, "%.3g",
                                 (double) style->opacity / 255.0);
        break;
    }
    case CSP_COLOR: {
        (void) serialize_computed_color(
            value, value_size, style->color, style->color_alpha);
        break;
    }
    case CSP_BACKGROUND_COLOR: {
        (void) serialize_computed_color(
            value, value_size,
            style->has_background ? style->background : 0,
            style->has_background ? style->background_alpha : 0);
        break;
    }
    case CSP_BACKGROUND_ORIGIN:
    case CSP_BACKGROUND_CLIP:
        computed_background_boxes(bridge->stylesheet, style,
                                  id == CSP_BACKGROUND_ORIGIN, value,
                                  value_size);
        break;
    case CSP_BORDER_SPACING: {
        int x = 0, y = 0;
        style_table_spacing(bridge->stylesheet,
                            pseudo == PSEUDO_NONE ? node : NULL, style,
                            &x, &y);
        if (x == y) snprintf(value, value_size, "%dpx", x);
        else snprintf(value, value_size, "%dpx %dpx", x, y);
        break;
    }
    case CSP_MASK_IMAGE:
    case CSP_BACKGROUND_IMAGE:
        if (!computed_background_layers(read, value, value_size)) value[0] = '\0';
        break;
    case CSP_CONTENT: {
        if (!style->generated_content) {
            snprintf(value, value_size, "%s",
                     pseudo == PSEUDO_NONE ? "normal" : "none");
        } else if (style->generated_image) {
            size_t used = 0;
            if (!computed_url_text(bridge, style->generated_text, value,
                                   value_size, &used))
                snprintf(value, value_size, "url(\"%s\")",
                         style->generated_text);
        } else if (style->generated_text != NULL) {
            snprintf(value, value_size, "\"%.*s\"",
                     (int) style->generated_text_length,
                     style->generated_text);
        } else {
            snprintf(value, value_size, "\"\"");
        }
        break;
    }
    case CSP_BOX_SHADOW: {
        size_t box_shadow_count = stylesheet_box_shadow_count(
            bridge->stylesheet, style);
        if (box_shadow_count == 0) {
            snprintf(value, value_size, "none");
        } else {
            size_t used = 0;
            for (size_t i = 0; i < box_shadow_count; i++) {
                const StyleBoxShadow *shadow = stylesheet_box_shadow(
                    bridge->stylesheet, style, i);
                if (shadow == NULL) continue;
                uint32_t argb = style_box_shadow_uses_current_color(shadow)
                    ? ((uint32_t) style->color_alpha << 24)
                        | (style->color & UINT32_C(0x00ffffff))
                    : shadow->argb;
                unsigned alpha = (argb >> 24) & 255u;
                uint32_t color = argb & UINT32_C(0x00ffffff);
                char serialized_color[48];
                (void) serialize_computed_color(
                    serialized_color, sizeof(serialized_color), color, alpha);
                int written = snprintf(
                    value + used, value_size - used,
                    "%s%s %dpx %dpx %dpx %dpx%s",
                    i == 0 ? "" : ", ", serialized_color,
                    shadow->offset_x, shadow->offset_y,
                    style_box_shadow_blur(shadow), shadow->spread,
                    style_box_shadow_is_inset(shadow) ? " inset" : "");
                if (written < 0 || (size_t) written >= value_size - used) {
                    value[value_size - 1] = '\0';
                    break;
                }
                used += (size_t) written;
            }
        }
        break;
    }
    case CSP_TEXT_SHADOW: {
        const StylePaintStack *paint = stylesheet_paint_stack(
            bridge->stylesheet, computed_style_paint_stack_id(style));
        size_t count = paint != NULL
            && (paint->components
                & STYLE_PAINT_COMPONENT_TEXT_SHADOW) != 0
            ? paint->text_shadow_count : 0;
        if (count == 0) {
            snprintf(value, value_size, "none");
        } else {
            size_t used = 0;
            for (size_t i = 0; i < count; i++) {
                const StyleBoxShadow *shadow = &paint->text_shadows[i];
                uint32_t argb = style_box_shadow_uses_current_color(shadow)
                    ? ((uint32_t) style->color_alpha << 24)
                      | (style->color & UINT32_C(0x00ffffff))
                    : shadow->argb;
                char serialized_color[48];
                (void) serialize_computed_color(
                    serialized_color, sizeof(serialized_color),
                    argb & UINT32_C(0x00ffffff), (argb >> 24) & 255u);
                int written = snprintf(
                    value + used, value_size - used,
                    "%s%s %dpx %dpx %dpx",
                    i == 0 ? "" : ", ", serialized_color,
                    shadow->offset_x, shadow->offset_y,
                    style_box_shadow_blur(shadow));
                if (written < 0 || (size_t) written >= value_size - used) {
                    value[value_size - 1] = '\0';
                    break;
                }
                used += (size_t) written;
            }
        }
        break;
    }
    case CSP_OBJECT_FIT: {
        const char *fit = "fill";
        if (style->object_fit == STYLE_OBJECT_FIT_COVER) fit = "cover";
        else if (style->object_fit == STYLE_OBJECT_FIT_CONTAIN) fit = "contain";
        else if (style->object_fit == STYLE_OBJECT_FIT_NONE) fit = "none";
        else if (style->object_fit == STYLE_OBJECT_FIT_SCALE_DOWN) {
            fit = "scale-down";
        }
        snprintf(value, value_size, "%s", fit);
        break;
    }
    case CSP_OBJECT_POSITION: {
        int x = style_object_position_percent(style->object_position_x);
        int y = style_object_position_percent(style->object_position_y);
        int offset_x = style_object_position_offset(style->object_position_x);
        int offset_y = style_object_position_offset(style->object_position_y);
        if (offset_x == 0 && offset_y == 0) {
            snprintf(value, value_size, "%d%% %d%%", x, y);
        } else {
            snprintf(value, value_size,
                     "calc(%d%% + %dpx) calc(%d%% + %dpx)",
                     x, offset_x, y, offset_y);
        }
        break;
    }
    case CSP_APPEARANCE:
    case CSP_WEBKIT_APPEARANCE: {
        static const char *const appearance_names[] = {
            "none", "auto", "base", "base-select", "button", "checkbox",
            "listbox", "menulist-button", "meter", "progress-bar", "radio",
            "searchfield", "textarea", "textfield"
        };
        size_t appearance = style->appearance & STYLE_APPEARANCE_MASK;
        if (appearance >= sizeof(appearance_names)
                          / sizeof(appearance_names[0])) {
            appearance = APPEARANCE_NONE;
        }
        snprintf(value, value_size, "%s", appearance_names[appearance]);
        break;
    }
    case CSP_JUSTIFY_SELF: {
        static const char *const justify_self_names[] = {
            "auto", "start", "center", "end", "stretch", "baseline",
            "anchor-center"
        };
        size_t justify_self = computed_style_justify_self(style);
        if (justify_self >= sizeof(justify_self_names)
                            / sizeof(justify_self_names[0])) {
            justify_self = ALIGN_SELF_AUTO;
        }
        snprintf(value, value_size, "%s",
                 justify_self_names[justify_self]);
        break;
    }
    case CSP_JUSTIFY_ITEMS: {
        static const char *const item_names[] = {
            "start", "center", "end", "stretch", "baseline"
        };
        size_t item = style->justify_items;
        if (item >= sizeof(item_names) / sizeof(item_names[0])) {
            item = ALIGN_STRETCH;
        }
        snprintf(value, value_size, "%s", item_names[item]);
        break;
    }
    case CSP_PLACE_SELF: {
        static const char *const self_names[] = {
            "auto", "start", "center", "end", "stretch", "baseline"
        };
        size_t align = style->align_self;
        size_t justify = computed_style_justify_self(style);
        if (align >= sizeof(self_names) / sizeof(self_names[0])) {
            align = ALIGN_SELF_AUTO;
        }
        if (justify >= sizeof(self_names) / sizeof(self_names[0])) {
            justify = ALIGN_SELF_AUTO;
        }
        if (align == justify) {
            snprintf(value, value_size, "%s", self_names[align]);
        } else {
            snprintf(value, value_size, "%s %s",
                     self_names[align], self_names[justify]);
        }
        break;
    }
    case CSP_PLACE_ITEMS: {
        static const char *const item_names[] = {
            "start", "center", "end", "stretch", "baseline"
        };
        size_t align = style->align_items;
        size_t justify = style->justify_items;
        if (align >= sizeof(item_names) / sizeof(item_names[0])) {
            align = ALIGN_STRETCH;
        }
        if (justify >= sizeof(item_names) / sizeof(item_names[0])) {
            justify = ALIGN_STRETCH;
        }
        if (align == justify) {
            snprintf(value, value_size, "%s", item_names[align]);
        } else {
            snprintf(value, value_size, "%s %s",
                     item_names[align], item_names[justify]);
        }
        break;
    }
    case CSP_PLACE_CONTENT: {
        static const char *const content_names[] = {
            "start", "center", "end", "space-between", "space-around",
            "space-evenly", "stretch", "start", "end", "flex-start",
            "left", "right", "unsafe center"
        };
        const char *names[2];
        const JustifyContent used[2] = {
            style->align_content, style->justify_content
        };
        for (unsigned i = 0; i < 2; i++) {
            unsigned keyword = used[i] & (unsigned) ~JUSTIFY_SAFE;
            names[i] = content_names[keyword < JUSTIFY_KEYWORD_COUNT
                ? keyword : i == 0 ? JUSTIFY_STRETCH : JUSTIFY_START];
        }
        const char *safe = used[0] & JUSTIFY_SAFE ? "safe " : "";
        const char *justify_safe = used[1] & JUSTIFY_SAFE ? "safe " : "";
        if (((used[0] ^ used[1]) & JUSTIFY_SAFE) == 0
            && strcmp(names[0], names[1]) == 0)
            snprintf(value, value_size, "%s%s", safe, names[0]);
        else
            snprintf(value, value_size, "%s%s %s%s", safe, names[0],
                     justify_safe, names[1]);
        break;
    }
    case CSP_FONT_SIZE: {
        int fixed = computed_style_font_size_fixed(style);
        if ((fixed & 63) == 0) {
            snprintf(value, value_size, "%dpx", fixed / 64);
        } else {
            snprintf(value, value_size, "%.6fpx", fixed / 64.0);
        }
        break;
    }
    case CSP_FONT_FAMILY: {
        if (style->font_family_inline && pseudo == PSEUDO_NONE
            && style_inline_font_family(bridge->stylesheet, node, value,
                                        value_size)) break;
        FontFamily family = font_family_is_web(style->font_family)
            ? font_family_web_fallback(style->font_family)
            : style->font_family;
        snprintf(value, value_size, "%s",
                 family == FONT_MONOSPACE ? "monospace"
                 : family == FONT_SERIF || family == FONT_METRIC_SERIF
                     ? "serif" : "sans-serif");
        break;
    }
    case CSP_TEXT_INDENT: {
        const LayoutNodeBox *box = layout_box_for_node(js_rt_bridge_layout(bridge), node);
        int used_indent = 0;
        if (!style_length_resolve(
                bridge->stylesheet, style->text_indent,
                box != NULL ? box->content_width : 0, &used_indent)) {
            used_indent = 0;
        }
        snprintf(value, value_size, "%dpx", used_indent);
        break;
    }
    case CSP_TEXT_OVERFLOW: {
        snprintf(value, value_size, "%s",
                 computed_style_text_overflow_ellipsis(style)
                   ? "ellipsis" : "clip");
        break;
    }
    case CSP_FONT_WEIGHT: {
        snprintf(value, value_size, "%u",
                 style->font_weight != 0 ? style->font_weight
                                         : (style->font_bold ? 700u : 400u));
        break;
    }
    case CSP_FONT_STYLE: {
        snprintf(value, value_size, "%s",
                 style->font_italic ? "italic" : "normal");
        break;
    }
    case CSP_POSITION: {
        snprintf(value, value_size, "%s", style->fixed_position ? "fixed"
                 : style->sticky_position ? "sticky"
                 : style->out_of_flow ? "absolute"
                 : style->relative_position ? "relative" : "static");
        break;
    }
    case CSP_TOP: {
        if (!style->has_top) snprintf(value, value_size, "auto");
        else computed_style_format_length(
            value, value_size, bridge->stylesheet, style->top,
            style->inset_percent_mask & STYLE_INSET_TOP_PERCENT);
        break;
    }
    case CSP_RIGHT: {
        if (!style->has_right) snprintf(value, value_size, "auto");
        else computed_style_format_length(
            value, value_size, bridge->stylesheet, style->right,
            style->inset_percent_mask & STYLE_INSET_RIGHT_PERCENT);
        break;
    }
    case CSP_BOTTOM: {
        if (!style->has_bottom) snprintf(value, value_size, "auto");
        else computed_style_format_length(
            value, value_size, bridge->stylesheet, style->bottom,
            style->inset_percent_mask & STYLE_INSET_BOTTOM_PERCENT);
        break;
    }
    case CSP_LEFT: {
        if (!style->has_left) snprintf(value, value_size, "auto");
        else computed_style_format_length(
            value, value_size, bridge->stylesheet, style->left,
            style->inset_percent_mask & STYLE_INSET_LEFT_PERCENT);
        break;
    }
    case CSP_OVERFLOW: {
        const char *x = computed_overflow_word(style, false);
        const char *y = computed_overflow_word(style, true);
        if (strcmp(x, y) == 0) snprintf(value, value_size, "%s", x);
        else snprintf(value, value_size, "%s %s", x, y);
        break;
    }
    case CSP_OVERFLOW_X:
    case CSP_OVERFLOW_Y: {
        snprintf(value, value_size, "%s",
                 computed_overflow_word(style, id == CSP_OVERFLOW_Y));
        break;
    }
    case CSP_SCROLLBAR_GUTTER: {
        snprintf(value, value_size, "%s",
                 style->scrollbar_gutter_stable ? "stable" : "auto");
        break;
    }
    case CSP_BORDER_RADIUS: {
        int code = stylesheet_border_radius_code(
            bridge->stylesheet, style);
        computed_radius_text(code, 4u, value, value_size);
        break;
    }
    case CSP_BORDER_TOP_LEFT_RADIUS:
    case CSP_BORDER_TOP_RIGHT_RADIUS:
    case CSP_BORDER_BOTTOM_RIGHT_RADIUS:
    case CSP_BORDER_BOTTOM_LEFT_RADIUS: {
        int code = stylesheet_border_radius_code(
            bridge->stylesheet, style);
        unsigned corner = name[7] == 't'
            ? (name[11] == 'l' ? 0u : 1u)
            : (name[14] == 'r' ? 2u : 3u);
        computed_radius_text(code, corner, value, value_size);
        break;
    }
    case CSP_BORDER_COLLAPSE: {
        snprintf(value, value_size, "%s",
                 style->table_border_collapse ? "collapse" : "separate");
        break;
    }
    case CSP_CAPTION_SIDE: {
        snprintf(value, value_size, "%s",
                 style->caption_side == 2u ? "bottom" : "top");
        break;
    }
    case CSP_OUTLINE_WIDTH: {
        snprintf(value, value_size, "%upx",
                 computed_style_outline_width(style));
        break;
    }
    case CSP_OUTLINE_STYLE: {
        static const char *const outline_names[] = {
            "none", "solid", "dashed", "dotted"
        };
        unsigned outline = computed_style_outline_style(style);
        if (outline >= sizeof(outline_names) / sizeof(outline_names[0])) {
            outline = STYLE_OUTLINE_NONE;
        }
        snprintf(value, value_size, "%s", outline_names[outline]);
        break;
    }
    case CSP_OUTLINE_OFFSET: {
        snprintf(value, value_size, "%dpx",
                 computed_style_outline_offset(style));
        break;
    }
    case CSP_OUTLINE_COLOR: {
        /* A color nothing set is the text's. */
        bool current = (style->outline_state & STYLE_OUTLINE_CURRENT_COLOR)
                != 0
            || (style->outline_color == 0 && style->outline_alpha == 0
                && computed_style_outline_style(style) == 0);
        uint32_t color = current ? style->color : style->outline_color;
        uint8_t alpha = current ? style->color_alpha : style->outline_alpha;
        (void) serialize_computed_color(value, value_size, color, alpha);
        break;
    }
    case CSP_CLIP_PATH: {
        unsigned clip = computed_style_clip_path_type(style);
        if (clip != STYLE_CLIP_PATH_NONE && pseudo == PSEUDO_NONE
            && style_retained_property_value(bridge->stylesheet, node,
                                              name, name_length, value, value_size))
            break;
        if (clip == STYLE_CLIP_PATH_CIRCLE) {
            snprintf(value, value_size, "circle()");
        } else if (clip == STYLE_CLIP_PATH_INSET) {
            unsigned inset = computed_style_clip_path_inset(style);
            unsigned radius = computed_style_clip_path_radius(style);
            const char *unit =
                (style->clip_path_state & STYLE_CLIP_PATH_INSET_PERCENT)
                ? "%" : "px";
            if (radius != 0) {
                snprintf(value, value_size, "inset(%u%s round %upx)",
                         inset, unit, radius);
            } else {
                snprintf(value, value_size, "inset(%u%s)", inset, unit);
            }
        } else {
            snprintf(value, value_size, "none");
        }
        break;
    }
    case CSP_WHITE_SPACE: {
        static const char *const white_space_names[] = {
            "normal", "nowrap", "pre", "pre-wrap", "pre-line",
            "break-spaces"
        };
        size_t mode = style->white_space_mode;
        if (mode >= sizeof(white_space_names)
                    / sizeof(white_space_names[0])) {
            mode = WHITE_SPACE_NORMAL;
        }
        snprintf(value, value_size, "%s", white_space_names[mode]);
        break;
    }
    case CSP_TEXT_TRANSFORM: {
        static const char *const transform_names[] = {
            "none", "uppercase", "lowercase", "capitalize"
        };
        size_t transform = style->text_transform;
        if (transform >= sizeof(transform_names)
                         / sizeof(transform_names[0])) {
            transform = TEXT_TRANSFORM_NONE;
        }
        snprintf(value, value_size, "%s", transform_names[transform]);
        break;
    }
    case CSP_BOX_SIZING: {
        snprintf(value, value_size, "%s",
                 style->box_sizing_border_box ? "border-box" : "content-box");
        break;
    }
    case CSP_FLEX: {
        char basis[32];
        if (!style->has_flex_basis) {
            snprintf(basis, sizeof(basis), "auto");
        } else if (style->flex_basis == STYLE_LENGTH_MIN_CONTENT) {
            snprintf(basis, sizeof(basis), "min-content");
        } else if (style->flex_basis == STYLE_LENGTH_MAX_CONTENT) {
            snprintf(basis, sizeof(basis), "max-content");
        } else if (style->flex_basis == STYLE_LENGTH_FIT_CONTENT) {
            snprintf(basis, sizeof(basis), "fit-content");
        } else {
            computed_style_format_length(
                basis, sizeof(basis), bridge->stylesheet, style->flex_basis,
                style->flex_basis_percent);
        }
        snprintf(value, value_size, "%.3g %.3g %s",
                 (double) style->flex_grow / 1000.0,
                 (double) style->flex_shrink / 512.0, basis);
        break;
    }
    case CSP_FLEX_DIRECTION: {
        static const char *direction_names[] = {
            "row", "row-reverse", "column", "column-reverse"
        };
        snprintf(value, value_size, "%s",
                 direction_names[style->flex_direction]);
        break;
    }
    case CSP_FLEX_WRAP: {
        snprintf(value, value_size, "%s", style->flex_wrap_reverse
                 ? "wrap-reverse" : (style->flex_wrap ? "wrap" : "nowrap"));
        break;
    }
    case CSP_JUSTIFY_CONTENT:
        content_alignment_css(style->justify_content, JUSTIFY_START,
                              value, value_size);
        break;
    case CSP_ALIGN_ITEMS: {
        static const char *align_names[] = {
            "flex-start", "center", "flex-end", "stretch", "baseline"
        };
        size_t align = style->align_items;
        if (align >= sizeof(align_names) / sizeof(align_names[0])) {
            align = ALIGN_STRETCH;
        }
        snprintf(value, value_size, "%s", align_names[align]);
        break;
    }
    case CSP_ALIGN_SELF: {
        static const char *align_self_names[] = {
            "auto", "flex-start", "center", "flex-end", "stretch",
            "baseline", "anchor-center"
        };
        snprintf(value, value_size, "%s",
                 align_self_names[style->align_self]);
        break;
    }
    case CSP_ALIGN_CONTENT:
        content_alignment_css(style->align_content, JUSTIFY_STRETCH,
                              value, value_size);
        break;
    case CSP_ORDER: {
        snprintf(value, value_size, "%d", style->order);
        break;
    }
    case CSP_Z_INDEX: {
        if (style->has_z_index)
            snprintf(value, value_size, "%d", style->z_index
                + (style->z_index > STYLE_Z_INDEX_LIMIT - STYLE_Z_INDEX_RESERVED
                   && style->z_index <= STYLE_Z_INDEX_LIMIT
                   ? STYLE_Z_INDEX_RESERVED : 0));
        else snprintf(value, value_size, "auto");
        break;
    }
    case CSP_WIDTH: {
        /* The resolved value of width is the used value whenever the element
           generates a box: a percentage or sizing keyword must come back in
           pixels. Only an element without a box, or a non-replaced inline,
           reports its computed value. Transitions compare computed values:
           the boxes are still the ones laid out before the change. */
        if (bridge->transition_read == 0 
            && computed_style_used_box_size(
                bridge, node, style, containing_width, pseudo, false,
                value, value_size)) {
            /* Used pixels. */
        } else if (!style->has_width) {
            snprintf(value, value_size, "auto");
        } else {
            if (computed_style_width_min_content(style)) {
                snprintf(value, value_size, "min-content");
            } else if (computed_style_width_max_content(style)) {
                snprintf(value, value_size, "max-content");
            } else if (computed_style_width_fit_content(style)) {
                snprintf(value, value_size, "fit-content");
            } else {
                computed_style_format_length(
                    value, value_size, bridge->stylesheet, style->width,
                    style->width_percent);
            }
        }
        break;
    }
    case CSP_MIN_WIDTH: {
        if (style->min_width_auto) snprintf(value, value_size, "auto");
        else if (style->min_width == STYLE_LENGTH_MIN_CONTENT)
            snprintf(value, value_size, "min-content");
        else if (style->min_width == STYLE_LENGTH_MAX_CONTENT)
            snprintf(value, value_size, "max-content");
        else if (style->min_width == STYLE_LENGTH_FIT_CONTENT)
            snprintf(value, value_size, "fit-content");
        else computed_style_format_length(
            value, value_size, bridge->stylesheet, style->min_width,
            style->min_width_percent);
        break;
    }
    case CSP_MAX_WIDTH: {
        if (style->max_width == STYLE_LENGTH_NONE) {
            snprintf(value, value_size, "none");
        } else if (style->max_width == STYLE_LENGTH_MIN_CONTENT) {
            snprintf(value, value_size, "min-content");
        } else if (style->max_width == STYLE_LENGTH_MAX_CONTENT) {
            snprintf(value, value_size, "max-content");
        } else if (style->max_width == STYLE_LENGTH_FIT_CONTENT) {
            snprintf(value, value_size, "fit-content");
        } else computed_style_format_length(
            value, value_size, bridge->stylesheet, style->max_width,
            style->max_width_percent);
        break;
    }
    case CSP_HEIGHT: {
        if (bridge->transition_read == 0 
            && computed_style_used_box_size(
                bridge, node, style, containing_width, pseudo, true,
                value, value_size)) {
            /* Used pixels. */
        } else if (!style->has_height) {
            snprintf(value, value_size, "auto");
        } else if (style->height == STYLE_LENGTH_NONE) {
            /* Every content keyword is retained as this one. */
            snprintf(value, value_size, "fit-content");
        } else {
            computed_style_format_length(
                value, value_size, bridge->stylesheet, style->height,
                style->height_percent);
        }
        break;
    }
    case CSP_MIN_HEIGHT: {
        if (style->min_height == STYLE_LENGTH_MIN_CONTENT)
            snprintf(value, value_size, "min-content");
        else computed_style_format_length(
            value, value_size, bridge->stylesheet, style->min_height,
            style->min_height_percent);
        break;
    }
    case CSP_MAX_HEIGHT: {
        if (style->max_height == STYLE_LENGTH_NONE) {
            snprintf(value, value_size, "none");
        } else if (style->max_height == STYLE_LENGTH_MIN_CONTENT) {
            snprintf(value, value_size, "min-content");
        }
        else computed_style_format_length(
            value, value_size, bridge->stylesheet, style->max_height,
            style->max_height_percent);
        break;
    }
    case CSP_MARGIN_TOP: {
        if (style->margin_top_auto) snprintf(value, value_size, "auto");
        else snprintf(value, value_size, "%dpx", style->margin.top);
        break;
    }
    case CSP_MARGIN_RIGHT: {
        if (style->margin_right_auto) snprintf(value, value_size, "auto");
        else snprintf(value, value_size, "%dpx", style->margin.right);
        break;
    }
    case CSP_MARGIN_BOTTOM: {
        if (style->margin_bottom_auto) snprintf(value, value_size, "auto");
        else snprintf(value, value_size, "%dpx", style->margin.bottom);
        break;
    }
    case CSP_MARGIN_LEFT: {
        if (style->margin_left_auto) snprintf(value, value_size, "auto");
        else snprintf(value, value_size, "%dpx", style->margin.left);
        break;
    }
    case CSP_MARGIN: {
        const int sides[4] = { style->margin.top, style->margin.right,
                               style->margin.bottom, style->margin.left };
        const bool automatic[4] = {
            style->margin_top_auto, style->margin_right_auto,
            style->margin_bottom_auto, style->margin_left_auto
        };
        computed_sides_text(value, value_size, sides, automatic);
        break;
    }
    case CSP_PADDING_TOP: {
        snprintf(value, value_size, "%dpx",
                 computed_style_used_padding(
                     bridge, containing_width, style->padding.top));
        break;
    }
    case CSP_PADDING_RIGHT: {
        snprintf(value, value_size, "%dpx",
                 computed_style_used_padding(
                     bridge, containing_width, style->padding.right));
        break;
    }
    case CSP_PADDING_BOTTOM: {
        snprintf(value, value_size, "%dpx",
                 computed_style_used_padding(
                     bridge, containing_width, style->padding.bottom));
        break;
    }
    case CSP_PADDING_LEFT: {
        snprintf(value, value_size, "%dpx",
                 computed_style_used_padding(
                     bridge, containing_width, style->padding.left));
        break;
    }
    case CSP_PADDING: {
        const StyleLength edges[4] = {
            style->padding.top, style->padding.right, style->padding.bottom,
            style->padding.left };
        int sides[4];
        for (unsigned side = 0; side < 4u; side++)
            sides[side] = computed_style_used_padding(
                bridge, containing_width, edges[side]);
        computed_sides_text(value, value_size, sides, NULL);
        break;
    }
    case CSP_BORDER_TOP_WIDTH: {
        snprintf(value, value_size, "%dpx", style->border.top);
        break;
    }
    case CSP_BORDER_RIGHT_WIDTH: {
        snprintf(value, value_size, "%dpx", style->border.right);
        break;
    }
    case CSP_BORDER_BOTTOM_WIDTH: {
        snprintf(value, value_size, "%dpx", style->border.bottom);
        break;
    }
    case CSP_BORDER_LEFT_WIDTH: {
        snprintf(value, value_size, "%dpx", style->border.left);
        break;
    }
    case CSP_BORDER_WIDTH: {
        const int sides[4] = { style->border.top, style->border.right,
                               style->border.bottom, style->border.left };
        computed_sides_text(value, value_size, sides, NULL);
        break;
    }
    case CSP_BORDER_TOP_STYLE:
    case CSP_BORDER_RIGHT_STYLE:
    case CSP_BORDER_BOTTOM_STYLE:
    case CSP_BORDER_LEFT_STYLE: {
        StyleBorderSide side =
            name[7] == 't' ? STYLE_BORDER_TOP
            : (name[7] == 'r' ? STYLE_BORDER_RIGHT
               : (name[7] == 'b' ? STYLE_BORDER_BOTTOM
                                  : STYLE_BORDER_LEFT));
        snprintf(value, value_size, "%s", style_border_line_names[
            stylesheet_border_line(bridge->stylesheet, style, side)]);
        break;
    }
    case CSP_BORDER_TOP_COLOR:
    case CSP_BORDER_RIGHT_COLOR:
    case CSP_BORDER_BOTTOM_COLOR:
    case CSP_BORDER_LEFT_COLOR: {
        StyleBorderSide side =
            name[7] == 't' ? STYLE_BORDER_TOP
            : (name[7] == 'r' ? STYLE_BORDER_RIGHT
               : (name[7] == 'b' ? STYLE_BORDER_BOTTOM
                                  : STYLE_BORDER_LEFT));
        uint8_t alpha = 255;
        uint32_t color = stylesheet_border_color(
            bridge->stylesheet, style, side, &alpha);
        (void) serialize_computed_color(value, value_size, color, alpha);
        break;
    }
    case CSP_TRANSFORM: {
        /* A percentage takes the box as last laid out: this answer needs the
           cascade, not a scratch layout. */
        if (!style->has_transform) {
            snprintf(value, value_size, "none");
        } else {
            const LayoutDocument *layout = js_rt_bridge_layout(bridge);
            const LayoutNodeBox *box = layout_box_for_node(layout, node);
            LayoutNodeBox plain = {0};
            if (box != NULL) layout_box_untransformed(layout, box, &plain);
            computed_transform_matrix(bridge->stylesheet, style, &plain,
                                      bridge->transition_read != 0, value,
                                      value_size);
        }
        break;
    }
    case CSP_TRANSFORM_ORIGIN: {
        uint16_t x = style_object_position_encode(50, 0);
        uint16_t y = style_object_position_encode(50, 0);
        const StylePaintStack *paint = stylesheet_paint_stack(
            bridge->stylesheet, computed_style_paint_stack_id(style));
        if (paint != NULL
            && (paint->components
                & STYLE_PAINT_COMPONENT_TRANSFORM_ORIGIN) != 0) {
            x = paint->transform_origin_x;
            y = paint->transform_origin_y;
        }
        const LayoutDocument *layout = js_rt_bridge_layout(bridge);
        const LayoutNodeBox *box = layout_box_for_node(layout, node);
        if (box != NULL) {
            LayoutNodeBox plain;
            layout_box_untransformed(layout, box, &plain);
            int used_x = plain.width
                * style_object_position_percent(x) / 100
                + style_object_position_offset(x);
            int used_y = plain.height
                * style_object_position_percent(y) / 100
                + style_object_position_offset(y);
            snprintf(value, value_size, "%dpx %dpx", used_x, used_y);
        } else {
            snprintf(value, value_size, "%d%% %d%%",
                     style_object_position_percent(x),
                     style_object_position_percent(y));
        }
        break;
    }
    case CSP_PERSPECTIVE: {
        if (!style->has_perspective || pseudo != PSEUDO_NONE
            || !style_retained_property_value(
                   bridge->stylesheet, node, name, name_length, value,
                   value_size))
            snprintf(value, value_size, "none");
        else computed_style_scroll_length(bridge->stylesheet, style, value,
                                          value_size);
        break;
    }
    case CSP_FILTER: {
        static const char *const names[] = {
            "none", "grayscale", "invert", "sepia", "brightness",
            "contrast", "saturate", "hue-rotate", "opacity"
        };
        const StylePaintStack *paint = stylesheet_paint_stack(
            bridge->stylesheet, computed_style_paint_stack_id(style));
        size_t used = 0;
        for (unsigned i = 0; style->has_filter && paint != NULL
                 && i < STYLE_FILTER_OP_LIMIT; i++) {
            unsigned kind = style_filter_op_kind(paint->filter_ops[i]);
            unsigned amount = style_filter_op_amount(paint->filter_ops[i]);
            if (kind == STYLE_FILTER_NONE
                || kind >= sizeof(names) / sizeof(names[0])) break;
            char number[16];
            if (kind == STYLE_FILTER_HUE_ROTATE) {
                snprintf(number, sizeof(number), "%udeg", amount);
            } else {
                unsigned hundredths = (amount * 100u
                    + STYLE_FILTER_OP_ONE / 2u) / STYLE_FILTER_OP_ONE;
                int written = snprintf(number, sizeof(number), "%u.%02u",
                                       hundredths / 100u, hundredths % 100u);
                while (written > 0 && number[written - 1] == '0')
                    number[--written] = '\0';
                if (written > 0 && number[written - 1] == '.')
                    number[--written] = '\0';
            }
            int written = snprintf(value + used, value_size - used,
                                   "%s%s(%s)", used == 0 ? "" : " ",
                                   names[kind], number);
            if (written < 0 || (size_t) written >= value_size - used) break;
            used += (size_t) written;
        }
        if (used == 0) snprintf(value, value_size, "none");
        break;
    }
    case CSP_CONTAIN: {
        unsigned words = !style->has_layout_containment ? 0
            : style->contain_words == 0 ? 7u : style->contain_words;
        const char *size = style->contain_size ? "size "
            : style->contain_inline_size ? "inline-size " : "";
        if (words == 7u && !style->contain_inline_size)
            snprintf(value, value_size, "%s",
                     style->contain_size ? "strict" : "content");
        else snprintf(value, value_size, "%s%s%s%s", size,
                      (words & 1u) != 0 ? "layout " : "",
                      words == 7u || (words == 0 && style->contain_words != 0)
                          ? "style " : "",
                      (words & 2u) != 0 ? "paint " : "");
        size_t used = strlen(value);
        if (used == 0) snprintf(value, value_size, "none");
        else if (value[used - 1u] == ' ') value[used - 1u] = '\0';
        break;
    }
    case CSP_CONTENT_VISIBILITY: {
        snprintf(value, value_size, "%s",
                 style->content_visibility == STYLE_CONTENT_VISIBILITY_HIDDEN
                    ? "hidden"
                    : (style->content_visibility
                           == STYLE_CONTENT_VISIBILITY_AUTO
                       ? "auto" : "visible"));
        break;
    }
    case CSP_WEBKIT_LINE_CLAMP: {
        unsigned clamp = computed_style_line_clamp(style);
        if (clamp == 0) snprintf(value, value_size, "none");
        else snprintf(value, value_size, "%u",
                      clamp);
        break;
    }
    case CSP_WILL_CHANGE: {
        snprintf(value, value_size, "%s",
                 style->will_change_transform ? "transform" : "auto");
        break;
    }
    case CSP_POINTER_EVENTS: {
        snprintf(value, value_size, "%s",
                 style->pointer_events_none ? "none" : "auto");
        break;
    }
    case CSP_FLOAT: {
        static const char *const float_names[] = {
            "none", "left", "right"
        };
        size_t mode = style->float_mode;
        if (mode >= sizeof(float_names) / sizeof(float_names[0])) mode = 0;
        snprintf(value, value_size, "%s", float_names[mode]);
        break;
    }
    case CSP_ASPECT_RATIO:
        if (style->aspect_width != 0 && style->aspect_height > 0) {
            snprintf(value, value_size, "%s%d / %d",
                     style->aspect_width < 0 ? "auto " : "",
                     abs(style->aspect_width), style->aspect_height);
            break;
        }
        goto serialize_default;
    case CSP_GRID_TEMPLATE_AREAS: {
        (void) stylesheet_serialize_grid_template_areas(
            bridge->stylesheet, style, value, value_size);
        break;
    }
    case CSP_GRID_TEMPLATE_COLUMNS: {
        const int *widths = NULL;
        unsigned origin = 0;
        size_t count = pseudo == PSEUDO_NONE
            && (style->display == DISPLAY_GRID
                || style->display == DISPLAY_INLINE_GRID)
            && layout_box_for_node(js_rt_bridge_layout(bridge), node) != NULL
            ? layout_grid_columns_for_node(js_rt_bridge_layout(bridge), node,
                                           &widths, &origin)
            : 0;
        if (count != 0) {
            (void) stylesheet_serialize_used_grid_columns(bridge->stylesheet,
                style, widths, (unsigned) count, origin, value, value_size);
        } else {
            (void) stylesheet_serialize_grid_template_tracks(
                bridge->stylesheet, style, false, value, value_size);
        }
        break;
    }
    case CSP_GRID_TEMPLATE_ROWS: {
        (void) stylesheet_serialize_grid_template_tracks(
            bridge->stylesheet, style, true, value, value_size);
        break;
    }
    case CSP_GAP:
    case CSP_COLUMN_GAP: {
        if (computed_style_gap_is_percent(style->gap)) {
            snprintf(value, value_size, "%d%%",
                     computed_style_gap_percent(style->gap));
        } else {
            snprintf(value, value_size, "%dpx", style->gap);
        }
        break;
    }
    case CSP_ROW_GAP: {
        snprintf(value, value_size, "%dpx", style->row_gap);
        break;
    }
    default:
    serialize_default:
        /* Reached only after every older case declined, so none of their
           paths grew. */
        (void) computed_style_serialize_retained(
            bridge, bridge->stylesheet, node, style, id, value, value_size);
        break;
    }
}

typedef struct {
    char *text;
    size_t capacity;
    size_t used;
} ComputedImageText;

static bool computed_image_append(ComputedImageText *out, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsnprintf(out->text + out->used, out->capacity - out->used, format, args);
    va_end(args);
    if (n < 0 || (size_t) n >= out->capacity - out->used) return false;
    out->used += (size_t) n;
    return true;
}

/* " 10%", " 4px" or " calc(10% + 4px)" from hundredths of a percent and
   quarter pixels. */
static bool computed_gradient_length(ComputedImageText *out, int percent,
                                     int pixels)
{
    double share = percent / 100.0, length = pixels / 4.0;
    if (pixels == 0)
        return percent % 100 != 0
            ? computed_image_append(out, " %.2f%%", share)
            : computed_image_append(out, " %d%%", percent / 100);
    if (percent == 0) return computed_image_append(out, " %gpx", length);
    return computed_image_append(out, " calc(%g%% %c %gpx)", share,
                                 length < 0.0 ? '-' : '+', fabs(length));
}

static bool computed_gradient_center(ComputedImageText *out,
                                     const StyleGradient *gradient)
{
    const StyleGradientLength *center = gradient->center;
    if (center[0].percent_q6 == 50 * 64 && center[1].percent_q6 == 50 * 64
        && center[0].pixels_q2 == 0 && center[1].pixels_q2 == 0) return true;
    if (!computed_image_append(out, " at")) return false;
    for (unsigned axis = 0; axis < 2u; axis++)
        if (!computed_gradient_length(out, center[axis].percent_q6 * 100 / 64,
                                      center[axis].pixels_q2)) return false;
    return true;
}

static bool computed_gradient_shape(ComputedImageText *out,
                                    const StyleGradient *gradient)
{
    static const char *const extents[] = {
        "", " closest-side", " closest-corner", " farthest-side"
    };
    bool circle = (gradient->angle & STYLE_GRADIENT_RADIAL_CIRCLE) != 0;
    bool radii = (gradient->flags & STYLE_GRADIENT_RADII) != 0;
    if (!computed_image_append(out, "%s%s", circle ? "circle" : "ellipse",
            radii ? "" : extents[gradient->flags & STYLE_GRADIENT_EXTENT_MASK]))
        return false;
    for (unsigned axis = 0; radii && axis < (circle ? 1u : 2u); axis++)
        if (!computed_gradient_length(out,
                gradient->radius[axis].percent_q6 * 100 / 64,
                gradient->radius[axis].pixels_q2)) return false;
    return computed_gradient_center(out, gradient);
}

static bool computed_background_layer(ComputedImageText *out,
    DomBridge *bridge, const StyleGradient *gradient, const char *url,
    uint32_t current)
{
    if (out->used && !computed_image_append(out, ", ")) return false;
    if (gradient == NULL || gradient->stop_count < 2) {
        if (url == NULL || url[0] == '\0') return computed_image_append(out, "none");
        if (computed_url_text(bridge, url, out->text, out->capacity, &out->used)) return true;
        if (!computed_image_append(out, "url(\"")) return false;
        for (const unsigned char *at = (const unsigned char *) url; *at; at++) {
            unsigned c = *at;
            if (c < 32 || c == 127) {
                if (!computed_image_append(out, "\\%x ", c)) return false;
                continue;
            }
            if (out->capacity - out->used <= (c == '"' || c == '\\' ? 2u : 1u))
                return false;
            if (c == '"' || c == '\\') out->text[out->used++] = '\\';
            out->text[out->used++] = (char) c;
        }
        return computed_image_append(out, "\")");
    }
    unsigned angle = gradient->angle;
    const char *repeat = (angle & STYLE_GRADIENT_REPEATING) ? "repeating-" : "";
    if (angle & STYLE_GRADIENT_CONIC) {
        if (!computed_image_append(out, "%sconic-gradient(from %udeg", repeat,
                                   angle & STYLE_GRADIENT_ANGLE_MASK)
            || !computed_gradient_center(out, gradient)) return false;
    } else if (angle & STYLE_GRADIENT_RADIAL) {
        if (!computed_image_append(out, "%sradial-gradient(", repeat)
            || !computed_gradient_shape(out, gradient)) return false;
    } else if (angle & STYLE_GRADIENT_CORNER) {
        unsigned corner = angle & STYLE_GRADIENT_ANGLE_MASK;
        if (!computed_image_append(out, "%slinear-gradient(to %s %s", repeat,
                corner < 180 ? "right" : "left",
                corner < 90 || corner > 270 ? "top" : "bottom")) return false;
    } else if (!computed_image_append(out, "%slinear-gradient(%udeg", repeat,
                                       angle & STYLE_GRADIENT_ANGLE_MASK)) return false;
    for (size_t i = 0; i < gradient->stop_count; i++) {
        char color[40];
        uint32_t argb = style_gradient_stop_color(gradient, (unsigned) i, current);
        int n = serialize_computed_color(color, sizeof(color), argb, argb >> 24);
        if (n < 0 || (size_t) n >= sizeof(color)) return false;
        if (!computed_image_append(out, ", %s", color)) return false;
        if (gradient->stops[i].position == STYLE_GRADIENT_STOP_AUTO) continue;
        /* The retained ramp is quantized to 255ths; two decimal places
           preserve a stop through the parser instead of flooring it. */
        int hundredths = gradient->stops[i].position * 10000;
        hundredths = (hundredths + (hundredths < 0 ? -127 : 127)) / 255;
        if (!computed_gradient_length(out, hundredths,
                                      gradient->stops[i].pixels)) return false;
    }
    return computed_image_append(out, ")");
}

static bool computed_background_layers(const ComputedStyleRead *read,
                                       char *value, size_t size)
{
    const Stylesheet *sheet = read->bridge->stylesheet;
    const ComputedStyle *style = &read->style;
    const StylePaintStack *paint = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    ComputedImageText out = {value, size, 0};
    uint32_t current = (uint32_t) style->color_alpha << 24
        | (style->color & UINT32_C(0x00ffffff));
    bool mask = read->id == CSP_MASK_IMAGE;
    const StylePaintLayers *layers = paint == NULL ? NULL
        : mask ? &paint->masks : &paint->backgrounds;
    if (paint && layers->count
        && (mask || (paint->components
                     & STYLE_PAINT_COMPONENT_BACKGROUND_IMAGE))) {
        /* CSSOM order is topmost first, the reverse of painting. */
        for (size_t i = 0; i < layers->count; i++) {
            const StylePaintLayer *layer = style_paint_layer(layers, i);
            if (!computed_background_layer(&out, read->bridge,
                    layer->kind == STYLE_PAINT_IMAGE_GRADIENT ? &layer->gradient : NULL,
                    layer->kind == STYLE_PAINT_IMAGE_URL ? layer->image : NULL,
                    current))
                return false;
        }
        return true;
    }
    return computed_background_layer(
        &out, read->bridge, NULL, mask ? NULL : style->background_image, 0);
}

/* Whether a value is declared text that serializes in another spelling
   (cssom-values.js): anything but one plain word or measure. */
static bool computed_text_unspelled(const ComputedStyleRead *read,
                                    const char *value)
{
    return read->id == CSP_NONE
        /* A border-image longhand may come from the shorthand. */
        || (read->id >= CSP_BORDER_IMAGE_OUTSET
            && read->id <= CSP_BORDER_IMAGE_WIDTH)
        || ((read->id == CSP_FLEX_BASIS || read->id == CSP_FONT_FAMILY
            || (read->property_flags
                & (CSP_SPARSE_SCROLL | CSP_SPARSE_MODERN)) != 0)
        && strpbrk(value, " (,#%\"'ABCDEFGHIJKLMNOPQRSTUVWXYZ") != NULL);
}

/* `empty` is also set for a text script has to spell: the common read
   declines both. */
static JSValue computed_read_result(JSContext *context, const ComputedStyleRead *read,
                                    bool *empty)
{
    char value[640] = "";
    computed_style_serialize(read, value, sizeof(value));
    if ((read->id == CSP_BACKGROUND_IMAGE || read->id == CSP_MASK_IMAGE)
        && value[0] == '\0') {
        /* Large layered values and long addresses need scratch beyond the
           shared serializer buffer. Never return an invalid prefix. */
        Budget *budget = read->bridge->budget;
        for (size_t capacity = 4096u; capacity <= 256u * 1024u;
             capacity *= 4u) {
            char *scratch = budget_malloc_category(
                budget, BUDGET_CATEGORY_STYLE, capacity);
            if (scratch == NULL) break;
            if (computed_background_layers(read, scratch, capacity)) {
                JSValue result = computed_style_string(context, scratch,
                                                       empty);
                budget_free(budget, scratch);
                return result;
            }
            budget_free(budget, scratch);
        }
        value[0] = '\0';
    }
    bool unspelled = computed_text_unspelled(read, value);
    JSValue result = computed_style_url_string(
        context, read->bridge->stylesheet, value, empty);
    if (unspelled) *empty = true;
    return result;
}

#ifndef TILEFINCH_NO_TRACE
/* The checker (TILEFINCH_TRACE_CONTAINER_TRIAL=verify): `value`, a read the
   trial accepted, against the same read after the flush, which answers. */
static JSValue computed_style_trial_verify(
    JSContext *context, DomBridge *bridge, lxb_dom_node_t *node,
    const char *name, size_t name_length, int argc, JSValueConst *argv,
    JSValue value, bool *empty)
{
    ComputedStyleRead read;
    JSValue flushed;
    bool flushed_empty = false;
    if (computed_style_resolve(context, bridge, node, name, name_length, argc,
                               argv, &read, &flushed, &flushed_empty, false))
        flushed = computed_read_result(context, &read, &flushed_empty);
    if (JS_IsException(flushed)) {
        JS_FreeValue(context, value);
        return flushed;
    }
    const char *trial_text = JS_ToCString(context, value);
    const char *flushed_text = JS_ToCString(context, flushed);
    computed_style_trial_checked++;
    if (trial_text == NULL || flushed_text == NULL
        || strcmp(trial_text, flushed_text) != 0
        || *empty != flushed_empty) {
        if (computed_style_trial_mismatches++ < 8) {
            size_t element_length = 0;
            const char *element = document_element_name(node,
                                                        &element_length);
            fprintf(stderr, "container-trial-verify-diff property=%.*s "
                    "element=%.*s trial=\"%s\" flushed=\"%s\"\n",
                    (int) name_length, name, (int) element_length,
                    element == NULL ? "" : element,
                    trial_text == NULL ? "" : trial_text,
                    flushed_text == NULL ? "" : flushed_text);
        }
    }
    JS_FreeCString(context, trial_text);
    JS_FreeCString(context, flushed_text);
    JS_FreeValue(context, value);
    *empty = flushed_empty;
    return flushed;
}
#endif

/* A trial read's answer once `value` is serialized: it holds when the
   serializer consulted no container either; otherwise the read is made
   again, with the flush. */
static JSValue computed_style_trial_settle(
    JSContext *context, DomBridge *bridge, lxb_dom_node_t *node,
    const char *name, size_t name_length, int argc, JSValueConst *argv,
    uint32_t consults, JSValue value, bool *empty)
{
    if (bridge->stylesheet->container_consults == consults) {
        computed_style_trial_note(COMPUTED_STYLE_TRIAL_ACCEPTED);
#ifndef TILEFINCH_NO_TRACE
        if (computed_style_trial_trace() == 2)
            return computed_style_trial_verify(context, bridge, node, name,
                                               name_length, argc, argv,
                                               value, empty);
#endif
        return value;
    }
    computed_style_trial_note(COMPUTED_STYLE_TRIAL_SERIALIZER);
    JS_FreeValue(context, value);
    *empty = false;
    ComputedStyleRead read;
    JSValue answer;
    if (!computed_style_resolve(context, bridge, node, name, name_length,
                                argc, argv, &read, &answer, empty, false))
        return answer;
    return computed_read_result(context, &read, empty);
}

/* The value of `name` (dashed, lower-case) on the element `node` for
   __tilefinchComputedStyleGet and __tilefinchComputedStyleRead; argv[2],
   when argc > 2, names the pseudo-element. The caller owns `name`. */
static JSValue computed_style_value(JSContext *context, DomBridge *bridge,
                                    lxb_dom_node_t *node, const char *name,
                                    size_t name_length, int argc,
                                    JSValueConst *argv, bool *empty)
{
    *empty = false;
    ComputedStyleRead read;
    JSValue answer;
    if (!computed_style_resolve(context, bridge, node, name, name_length,
                                argc, argv, &read, &answer, empty, true))
        return answer;
    JSValue value = computed_read_result(context, &read, empty);
    if (!read.trial || JS_IsException(value)) return value;
    return computed_style_trial_settle(context, bridge, node, name,
                                       name_length, argc, argv,
                                       read.trial_consults, value, empty);
}

/* HTML innerText for a connected, rendered element: the text as laid
   out, not the raw descendant text. display:none subtrees and elements that
   are never rendered (script, style, noscript while scripting runs,
   template, replaced elements' fallback) contribute nothing; block-level
   boxes separate lines, paragraphs a blank line, table rows a line and
   cells a tab; <br> is a line break; collapsible white space collapses
   across element boundaries and vanishes at line edges; visibility:hidden
   drops text but not visible descendants; text-transform applies (ASCII
   letters). Returns undefined when the receiver is not being rendered, for
   which script answers textContent as specified. Styles come from the
   bridge's computed-style cache (one resolution per element); the walk is
   iterative, bounded in nodes, depth and output bytes.

   For a selection, two boundaries follow, each a node and UTF-16 units into
   its text; -1 stands after the node's contents. */
#define RENDERED_TEXT_NODE_LIMIT 200000u
#define RENDERED_TEXT_BYTE_LIMIT (1024u * 1024u)
#define RENDERED_TEXT_DEPTH_LIMIT 256u

typedef struct {
    Budget *budget;
    char *data;
    size_t length;
    size_t capacity;
    bool failed;
    bool truncated;
    bool at_start;
    bool pending_space;
    uint8_t pending_break;
} RenderedText;

typedef struct {
    lxb_dom_node_t *node;
    uint8_t white_space;
    uint8_t transform;
    bool visible;
    int8_t after;
    bool items; /* a flex or grid container lays the children out */
} RenderedTextFrame;

static bool rendered_text_reserve(RenderedText *text, size_t extra)
{
    if (text->failed || text->truncated) return false;
    if (extra > RENDERED_TEXT_BYTE_LIMIT - text->length) {
        text->truncated = true;
        return false;
    }
    if (text->length + extra <= text->capacity) return true;
    size_t capacity = text->capacity == 0 ? 256u : text->capacity;
    while (capacity < text->length + extra) capacity *= 2u;
    if (capacity > RENDERED_TEXT_BYTE_LIMIT) {
        capacity = RENDERED_TEXT_BYTE_LIMIT;
    }
    char *grown = budget_realloc(text->budget, text->data, capacity);
    if (grown == NULL) {
        text->failed = true;
        return false;
    }
    text->data = grown;
    text->capacity = capacity;
    return true;
}

static void rendered_text_put(RenderedText *text, const char *bytes,
                              size_t length)
{
    if (length == 0 || !rendered_text_reserve(text, length)) return;
    memcpy(text->data + text->length, bytes, length);
    text->length += length;
}

/* Required line breaks collapse to their largest run and vanish at the
   start and end of the result. */
static void rendered_text_flush(RenderedText *text)
{
    if (text->pending_break == 0) return;
    if (text->length != 0) {
        for (uint8_t i = 0; i < text->pending_break; i++) {
            rendered_text_put(text, "\n", 1);
        }
    }
    text->pending_break = 0;
    text->at_start = true;
    text->pending_space = false;
}

static void rendered_text_break(RenderedText *text, uint8_t count)
{
    if (count > text->pending_break) text->pending_break = count;
    text->pending_space = false;
}

/* Forgets what comes before the start of a selection. */
static void rendered_text_restart(RenderedText *text)
{
    text->length = 0;
    text->at_start = true;
    text->pending_space = false;
    text->pending_break = 0;
}

static void rendered_text_literal(RenderedText *text, const char *bytes,
                                  size_t length)
{
    rendered_text_flush(text);
    rendered_text_put(text, bytes, length);
    if (length != 0) text->at_start = bytes[length - 1] == '\n';
    text->pending_space = false;
}

/* Puts the character at data[at] in its transformed case; its length. */
static size_t rendered_text_case(RenderedText *text, const char *data,
                                 size_t at, size_t length, uint8_t transform,
                                 bool word_start)
{
    unsigned codepoint = 0;
    size_t used = transform == TEXT_TRANSFORM_NONE
            || (unsigned char) data[at] < 0x80u ? 1u
        : font_utf8_next(data + at, length - at, &codepoint);
    char out[4];
    if (used == 0 || used > sizeof(out)) used = 1u;
    memcpy(out, data + at, used);
    layout_text_case_in_place(out, used, (TextTransformMode) transform,
                              word_start);
    rendered_text_put(text, out, used);
    return used;
}

static bool rendered_text_space(char byte)
{
    return byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r'
           || byte == '\f';
}

static void rendered_text_append(RenderedText *text,
                                 const RenderedTextFrame *context,
                                 const char *data, size_t length)
{
    if (!context->visible || length == 0) return;
    uint8_t mode = context->white_space;
    bool preserve = mode == WHITE_SPACE_PRE || mode == WHITE_SPACE_PRE_WRAP
                    || mode == WHITE_SPACE_BREAK_SPACES;
    bool keep_lines = mode == WHITE_SPACE_PRE_LINE;
    if (preserve) {
        rendered_text_flush(text);
        if (text->pending_space && !text->at_start) {
            rendered_text_put(text, " ", 1);
        }
        text->pending_space = false;
    }
    bool word_start = text->at_start || text->pending_space;
    for (size_t i = 0; i < length && !text->failed && !text->truncated;
         i++) {
        char byte = data[i];
        if (byte == '\r') {
            if (i + 1 < length && data[i + 1] == '\n') continue;
            byte = '\n';
        }
        if (preserve) {
            if (byte != data[i]) rendered_text_put(text, &byte, 1);
            else i += rendered_text_case(text, data, i, length,
                                         context->transform, word_start) - 1u;
            text->at_start = byte == '\n';
            word_start = rendered_text_space(byte);
            continue;
        }
        if (byte == '\n' && keep_lines) {
            rendered_text_literal(text, "\n", 1);
            word_start = true;
            continue;
        }
        if (rendered_text_space(byte)) {
            if (!text->at_start && text->pending_break == 0) {
                text->pending_space = true;
            }
            word_start = true;
            continue;
        }
        rendered_text_flush(text);
        if (text->pending_space && !text->at_start) {
            rendered_text_put(text, " ", 1);
        }
        i += rendered_text_case(text, data, i, length, context->transform,
                                word_start) - 1u;
        text->at_start = false;
        text->pending_space = false;
        word_start = false;
    }
}

static bool rendered_text_skipped(lxb_dom_node_t *node)
{
    static const char *const skipped[] = {
        "script", "style", "noscript", "template", "head", "title", "meta",
        "link", "base", "canvas", "video", "audio", "iframe", "object",
        "embed", "select", "datalist"
    };
    size_t length = 0;
    const char *name = document_element_name(node, &length);
    if (name == NULL) return false;
    for (size_t i = 0; i < sizeof(skipped) / sizeof(skipped[0]); i++) {
        if (strlen(skipped[i]) == length
            && strncasecmp(name, skipped[i], length) == 0) return true;
    }
    return false;
}

#define rendered_text_name_is document_element_name_is_ignoring_case

/* A host's carrier holds its shadow tree, whose text is not part of innerText:
   the steps walk child nodes, and a shadow root is not one. */
static bool rendered_text_is_carrier(const lxb_dom_node_t *node)
{
    return node->local_name == LXB_TAG_DIV && document_shadow_trees_present()
        && document_node_is_shadow_carrier(node);
}

static lxb_dom_node_t *rendered_text_next_element(lxb_dom_node_t *node)
{
    for (lxb_dom_node_t *at = node->next; at != NULL; at = at->next) {
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT
            && !rendered_text_is_carrier(at)) return at;
    }
    return NULL;
}

static bool rendered_text_style(DomBridge *bridge, lxb_dom_node_t *node,
                                ComputedStyle *style)
{
    return bridge_computed_style(bridge, node, style, NULL, NULL, NULL);
}

JS_RT_GUARDED_NATIVE(, js_dom_rendered_text)(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 1
        || !js_rt_bridge_ensure_stylesheet(bridge)) {
        return JS_UNDEFINED;
    }
    int64_t root_handle = 0;
    if (JS_ToInt64(context, &root_handle, argv[0]) < 0) return JS_EXCEPTION;
    int64_t from_handle = 0, to_handle = 0;
    int32_t from_units = 0, to_units = 0;
    if (argc >= 5) {
        if (JS_ToInt64(context, &from_handle, argv[1]) < 0
            || JS_ToInt32(context, &from_units, argv[2]) < 0
            || JS_ToInt64(context, &to_handle, argv[3]) < 0
            || JS_ToInt32(context, &to_units, argv[4]) < 0) {
            return JS_EXCEPTION;
        }
    }
    size_t root_slot = 0;
    if (!js_rt_bridge_node_slot_for_handle(bridge, root_handle, &root_slot))
        return JS_UNDEFINED;
    lxb_dom_node_t *root = bridge->nodes[root_slot];
    if (root == NULL || root->type != LXB_DOM_NODE_TYPE_ELEMENT
        || !bridge_node_is_connected(root)) return JS_UNDEFINED;
    lxb_dom_node_t *from = NULL, *to = NULL;
    if (argc >= 5) {
        size_t from_slot = 0, to_slot = 0;
        if (!js_rt_bridge_node_slot_for_handle(bridge, from_handle, &from_slot)
            || !js_rt_bridge_node_slot_for_handle(bridge, to_handle, &to_slot))
            return JS_UNDEFINED;
        from = bridge->nodes[from_slot];
        to = bridge->nodes[to_slot];
        if (from == NULL || to == NULL) return JS_UNDEFINED;
    }
    bool begun = from == NULL;
    ComputedStyle style;
    bool items = false, boxless = true;
    /* Not being rendered: the receiver or an ancestor is undisplayed. */
    for (lxb_dom_node_t *at = root; at != NULL; at = at->parent) {
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (!rendered_text_style(bridge, at, &style)) return JS_UNDEFINED;
        if (style.display == DISPLAY_NONE || style.hidden) {
            return JS_UNDEFINED;
        }
        if (boxless) items = computed_display_lays_out_items(style.display);
        boxless = boxless && style.display == DISPLAY_CONTENTS;
    }
    if (!rendered_text_style(bridge, root, &style)) return JS_UNDEFINED;
    RenderedText text = {.budget = bridge->budget, .at_start = true};
    RenderedTextFrame stack[RENDERED_TEXT_DEPTH_LIMIT];
    size_t depth = 0;
    stack[depth++] = (RenderedTextFrame) {
        .node = root, .white_space = style.white_space_mode,
        .transform = (uint8_t) style.text_transform,
        .visible = !style.visibility_hidden, .after = 0, .items = items
    };
    lxb_dom_node_t *at = root->first_child;
    uint32_t visited = 0;
    while (depth != 0 && !text.failed && !text.truncated) {
        if (at == NULL) {
            /* Leave the innermost open element. */
            RenderedTextFrame *closing = &stack[--depth];
            if (closing->node == to && to_units < 0) break;
            if (closing->node == from && from_units < 0) {
                begun = true;
                rendered_text_restart(&text);
            }
            if (closing->after < 0) rendered_text_literal(&text, "\t", 1);
            else if (closing->after > 0) {
                rendered_text_break(&text, (uint8_t) closing->after);
            }
            at = depth == 0 ? NULL : closing->node->next;
            continue;
        }
        if (++visited > RENDERED_TEXT_NODE_LIMIT) break;
        const RenderedTextFrame *parent = &stack[depth - 1];
        if (at == from && from_units >= 0) {
            begun = true;
            rendered_text_restart(&text);
        }
        bool last = at == to && to_units >= 0;
        if (last && at->type != LXB_DOM_NODE_TYPE_TEXT) break;
        if (at->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *data = document_text_in_closed_details(at) ? NULL
                : document_text_data(at, &length);
            if (data != NULL) {
                size_t end = !last ? length
                    : js_rt_text_boundary(data, length, (uint32_t) to_units, true);
                size_t start = at != from || from_units < 0 ? 0
                    : js_rt_text_boundary(data, length, (uint32_t) from_units,
                                          false);
                if (start < end)
                    rendered_text_append(&text, parent, data + start, end - start);
            }
            if (last) break;
            at = at->next;
            continue;
        }
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT
            || rendered_text_skipped(at) || rendered_text_is_carrier(at)) {
            at = at->next;
            continue;
        }
        if (!rendered_text_style(bridge, at, &style)) {
            text.failed = true;
            break;
        }
        if (style.display == DISPLAY_NONE || style.hidden
            || depth == RENDERED_TEXT_DEPTH_LIMIT) {
            at = at->next;
            continue;
        }
        if (rendered_text_name_is(at, "br")) {
            if (!style.visibility_hidden)
                rendered_text_literal(&text, "\n", 1);
            at = at->next;
            continue;
        }
        int8_t after = 0;
        const DisplayMode display = parent->items || style.out_of_flow
                || style.fixed_position || style.float_mode != FLOAT_NONE
            ? computed_display_blockified(style.display) : style.display;
        if (rendered_text_name_is(at, "p")) {
            after = 2;
        } else if (display == DISPLAY_BLOCK || display == DISPLAY_FLOW_ROOT
                   || display == DISPLAY_FLEX || display == DISPLAY_GRID
                   || display == DISPLAY_TABLE) {
            after = 1;
        } else if (style.display == DISPLAY_TABLE_ROW) {
            if (rendered_text_next_element(at) != NULL) after = 1;
        } else if (style.display == DISPLAY_TABLE_CELL) {
            if (rendered_text_next_element(at) != NULL) after = -1;
        }
        if (after > 0 && style.display != DISPLAY_TABLE_ROW) {
            rendered_text_break(&text, (uint8_t) after);
        }
        stack[depth++] = (RenderedTextFrame) {
            .node = at, .white_space = style.white_space_mode,
            .transform = (uint8_t) style.text_transform,
            .visible = !style.visibility_hidden, .after = after,
            .items = display == DISPLAY_CONTENTS ? parent->items
                : computed_display_lays_out_items(display)
        };
        at = at->first_child;
    }
    if (text.failed) {
        budget_free(bridge->budget, text.data);
        return JS_ThrowOutOfMemory(context);
    }
    JSValue value = JS_NewStringLen(
        context, text.data == NULL ? "" : text.data, begun ? text.length : 0);
    budget_free(bridge->budget, text.data);
    return value;
}

JS_RT_GUARDED_NATIVE(, js_computed_style_get)(JSContext *context,
                              JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 2) {
        return JS_NewString(context, "");
    }
    lxb_dom_node_t *node = js_rt_bridge_node_arg(context, bridge, argv[0]);
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || !js_rt_bridge_ensure_stylesheet(bridge)) {
        return JS_NewString(context, "");
    }
    size_t name_length = 0;
    const char *name = JS_ToCStringLen(context, &name_length, argv[1]);
    if (name == NULL) return JS_EXCEPTION;
    bool empty = false;
    JSValue value = computed_style_value(context, bridge, node, name,
                                         name_length, argc, argv, &empty);
    JS_FreeCString(context, name);
    return value;
}

static JSValue computed_style_read_name(JSContext *context, DomBridge *bridge,
                                        lxb_dom_node_t *node, int argc,
                                        JSValueConst *argv);
static int computed_style_canonical_name(JSContext *context, JSValueConst value,
                                         char *canonical, size_t *used_out);

/* __tilefinchComputedStyleRead(handle, name, pseudo) -> the value, or
   undefined for the script's general path. One call for the common read
   (getComputedStyle(el).prop), which otherwise canonicalizes the name,
   asks whether the element is connected and reads the value in three.
   `name` is canonicalized exactly as __tilefinchCssName does (custom
   properties as they are, cssFloat, then each ASCII capital to "-" and its
   lower case). Undefined when the element is not a connected native
   element (script decides with its own tree), the name is not a string,
   the value is declared text for script to spell (computed_text_unspelled)
   or is empty for a non-custom name (script derives it from others). */
JS_RT_GUARDED_NATIVE(, js_computed_style_read)(JSContext *context, JSValueConst this_value,
                               int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 2 || !JS_IsString(argv[1]))
        return JS_UNDEFINED;
    lxb_dom_node_t *node = js_rt_bridge_node_arg(context, bridge, argv[0]);
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || !bridge_node_is_connected(node)
        || !js_rt_bridge_ensure_stylesheet(bridge)) return JS_UNDEFINED;
    return computed_style_read_name(context, bridge, node, argc, argv);
}

/* __tilefinchComputedStyleValues(handle, names) -> an array with, for each
   of up to COMPUTED_STYLE_VALUES_LIMIT names, exactly what
   __tilefinchComputedStyleRead(handle, name) answers (undefined entries
   take script's general path). The whole answer is undefined for a node
   that is not a connected element, or for more names than the limit. One
   call instead of one per property for script that reads a fixed set of an
   element's values (ResizeObserver's box sizes), and one resolution: the
   element's style is resolved once, as a read of `border-left-width`
   resolves it (it flushes a pending layout as a used size does, and needs
   no ancestor geometry walk), and every registered property is serialized
   from that. A used size or padding of an element whose padding has a
   percentage needs the containing width, and a used size read before any
   layout needs one built: those, custom properties, transition longhands,
   SVG presentation attributes and unregistered names take the single
   read's own path, as does every name after a read that changed the
   document. */
#define COMPUTED_STYLE_VALUES_LIMIT 16u

/* The properties whose single read resolves the containing width (the
   used size and padding serializers resolve percentage paddings with it). */
static bool computed_style_padding_geometry_id(ComputedStylePropertyId id)
{
    return id == CSP_WIDTH || id == CSP_HEIGHT || id == CSP_PADDING
        || id == CSP_PADDING_TOP || id == CSP_PADDING_RIGHT
        || id == CSP_PADDING_BOTTOM || id == CSP_PADDING_LEFT;
}

static bool computed_style_padding_fixed(const ComputedStyle *style)
{
    return computed_style_edge_is_fixed(style->padding.top)
        && computed_style_edge_is_fixed(style->padding.right)
        && computed_style_edge_is_fixed(style->padding.bottom)
        && computed_style_edge_is_fixed(style->padding.left);
}
JS_RT_GUARDED_NATIVE(, js_computed_style_values)(JSContext *context,
                                 JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 2)
        return JS_UNDEFINED;
    bool is_array = false;
    if (!js_rt_is_array(context, argv[1], &is_array)) return JS_EXCEPTION;
    if (!is_array) return JS_UNDEFINED;
    lxb_dom_node_t *node = js_rt_bridge_node_arg(context, bridge, argv[0]);
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || !bridge_node_is_connected(node)
        || !js_rt_bridge_ensure_stylesheet(bridge)) return JS_UNDEFINED;
    uint32_t count = 0;
    JSValue length_value = JS_GetPropertyStr(context, argv[1], "length");
    if (JS_IsException(length_value)
        || JS_ToUint32(context, &count, length_value) < 0) {
        JS_FreeValue(context, length_value);
        return JS_EXCEPTION;
    }
    JS_FreeValue(context, length_value);
    if (count > COMPUTED_STYLE_VALUES_LIMIT) return JS_UNDEFINED;
    JSValue values = JS_NewArray(context);
    if (JS_IsException(values)) return values;
    ComputedStyleRead base;
    bool base_tried = false, have_base = false;
    uint64_t base_generation = 0;
    /* A base the trial resolved holds until a flush or a sheet change. */
    size_t base_layouts = 0;
    const Stylesheet *base_sheet = NULL;
    uint64_t base_sheet_generation = 0;
    for (uint32_t i = 0; i < count; i++) {
        JSValue name = JS_GetPropertyUint32(context, argv[1], i);
        if (JS_IsException(name)) {
            JS_FreeValue(context, values);
            return name;
        }
        JSValue value = JS_UNDEFINED;
        /* A null name asks whether the element or an ancestor in the flat
           tree is display:none. */
        if (JS_IsNull(name)) {
            lxb_dom_node_t *asked = js_rt_bridge_node_arg(context, bridge,
                                                          argv[0]);
            if (JS_HasException(context)) {
                JS_FreeValue(context, name);
                JS_FreeValue(context, values);
                return JS_EXCEPTION;
            }
            value = JS_NewBool(context, asked != NULL
                && js_rt_bridge_node_undisplayed(bridge, asked));
        }
        /* A read can lay the page out and run style watchers: the handle
           is resolved afresh for each name, as separate calls would. */
        lxb_dom_node_t *at = JS_IsString(name)
            ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
        if (JS_HasException(context)) {
            JS_FreeValue(context, value);
            JS_FreeValue(context, name);
            JS_FreeValue(context, values);
            return JS_EXCEPTION;
        }
        char canonical[128];
        size_t used = 0;
        int named = at != NULL && at->type == LXB_DOM_NODE_TYPE_ELEMENT
            && bridge_node_is_connected(at)
            ? computed_style_canonical_name(context, name, canonical, &used)
            : 0;
        ComputedStylePropertyId id = named > 0
            ? computed_style_property_find(canonical) : CSP_NONE;
        bool plain = named > 0 && id != CSP_NONE
            && !(used >= 2 && canonical[0] == '-' && canonical[1] == '-')
            && !computed_style_transition_id(id)
            && !svg_presentation_attribute_relevant(at, canonical, used);
        if (plain && !base_tried) {
            base_tried = true;
            JSValue answer = JS_UNDEFINED;
            bool empty = false;
            JSValueConst call[2] = { argv[0], name };
            have_base = computed_style_resolve(context, bridge, at,
                                               "border-left-width", 17, 2,
                                               call, &base, &answer, &empty,
                                               true);
            if (!have_base && JS_IsException(answer)) {
                JS_FreeValue(context, name);
                JS_FreeValue(context, values);
                return JS_EXCEPTION;
            }
            if (!have_base) JS_FreeValue(context, answer);
            base_generation = bridge->document == NULL
                ? 0 : bridge->document->content_generation;
            base_layouts = bridge->synchronous_layout_calls;
            base_sheet = bridge->stylesheet;
            base_sheet_generation = bridge->stylesheet == NULL
                ? 0 : bridge->stylesheet->build_generation;
            /* The flush can move the handle's node. */
            at = js_rt_bridge_node_arg(context, bridge, argv[0]);
            if (JS_HasException(context)) {
                JS_FreeValue(context, value);
                JS_FreeValue(context, name);
                JS_FreeValue(context, values);
                return JS_EXCEPTION;
            }
        }
        uint64_t generation = bridge->document == NULL
            ? 0 : bridge->document->content_generation;
        if (named < 0) {
            value = JS_EXCEPTION;
        } else if (plain && have_base && at == base.node
                   && base_sheet != NULL && bridge->stylesheet != NULL
                   && generation == base_generation
                   && !(bridge->relayout_dirty != NULL
                        && *bridge->relayout_dirty
                        && (computed_style_properties[id].flags
                            & CSP_STYLE_ONLY) == 0)
                   && !(bridge->layout == NULL
                        && (computed_style_properties[id].flags
                            & CSP_USED_GEOMETRY) != 0)
                   && !(computed_style_padding_geometry_id(id)
                        && !computed_style_padding_fixed(&base.style))
                   && !(computed_style_margin_id(id)
                        && !computed_style_margin_fixed(&base.style))
                   && (!base.trial
                       || (bridge->synchronous_layout_calls == base_layouts
                           && bridge->stylesheet == base_sheet
                           && base_sheet->build_generation
                                  == base_sheet_generation
                           && (computed_style_properties[id].flags
                               & CSP_STYLE_ONLY) != 0
                           && id != CSP_TRANSFORM))) {
            ComputedStyleRead read = base;
            ComputedStylePropertyId physical =
                computed_style_scroll_physical_id(id, &read.style);
            read.id = physical;
            read.name = physical != id ? computed_style_properties[physical].name
                                       : canonical;
            read.name_length = strlen(read.name);
            read.property_flags = computed_style_properties[id].flags;
            /* Fixed paddings: the containing width is never consulted. */
            read.containing_width = 0;
            bool empty = false;
            uint32_t consults = bridge->stylesheet->container_consults;
            value = computed_read_result(context, &read, &empty);
            if (base.trial && !JS_IsException(value)) {
                JSValueConst call[2] = { argv[0], name };
                value = computed_style_trial_settle(
                    context, bridge, at, canonical, used, 2, call, consults,
                    value, &empty);
            }
            if (empty && !JS_IsException(value)) {
                JS_FreeValue(context, value);
                value = JS_UNDEFINED;
            }
        } else if (named > 0 && at != NULL
                   && at->type == LXB_DOM_NODE_TYPE_ELEMENT
                   && bridge_node_is_connected(at)
                   && bridge->stylesheet != NULL) {
            JSValueConst call[2] = { argv[0], name };
            value = computed_style_read_name(context, bridge, at, 2, call);
        }
        JS_FreeValue(context, name);
        if (JS_IsException(value)
            || js_rt_define_index(context, values, i, value) < 0) {
            JS_FreeValue(context, values);
            return JS_EXCEPTION;
        }
    }
    return values;
}

/* The dashed lower-case name __tilefinchComputedStyleRead reads for the
   script name `value`, into canonical[128]: 1 when the native answers it,
   0 when script's general path does (an embedded NUL, too long, or a name
   whose value needs script's post-processing), -1 on an exception. */
static int computed_style_canonical_name(JSContext *context, JSValueConst value,
                                         char *canonical, size_t *used_out)
{
    size_t length = 0;
    const char *text = JS_ToCStringLen(context, &length, value);
    if (text == NULL) return -1;
    size_t used = 0;
    bool usable = strlen(text) == length;
    if (!usable) {
        /* An embedded NUL: the general path decides. */
    } else if (length >= 2 && text[0] == '-' && text[1] == '-') {
        usable = length < 128u;
        if (usable) memcpy(canonical, text, used = length);
    } else if (length == 8 && memcmp(text, "cssFloat", 8) == 0) {
        memcpy(canonical, "float", used = 5);
    } else {
        for (size_t i = 0; usable && i < length; i++) {
            unsigned char byte = (unsigned char) text[i];
            bool capital = byte >= 'A' && byte <= 'Z';
            if (used + (capital ? 2u : 1u) >= 128u) {
                usable = false;
                break;
            }
            if (capital) {
                canonical[used++] = '-';
                canonical[used++] = (char) (byte + 32u);
            } else {
                canonical[used++] = (char) byte;
            }
        }
    }
    JS_FreeCString(context, text);
    if (!usable) return 0;
    canonical[used] = '\0';
    *used_out = used;
    return 1;
}

/* js_computed_style_read's answer for a connected element `node`. */
static JSValue computed_style_read_name(JSContext *context, DomBridge *bridge,
                                        lxb_dom_node_t *node, int argc,
                                        JSValueConst *argv)
{
    char canonical[128];
    size_t used = 0;
    int named = computed_style_canonical_name(context, argv[1], canonical,
                                              &used);
    if (named < 0) return JS_EXCEPTION;
    if (named == 0) return JS_UNDEFINED;
    bool custom = used >= 2 && canonical[0] == '-' && canonical[1] == '-';
    bool empty = false;
    JSValue value = computed_style_value(context, bridge, node, canonical,
                                         used, argc, argv, &empty);
    if (empty && !custom && !JS_IsException(value)) {
        JS_FreeValue(context, value);
        return JS_UNDEFINED;
    }
    return value;
}

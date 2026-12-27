/* Stylesheet custom properties and retained values: the variable
   cache, @property and @position-try registration, var()
   resolution, the custom-rule index and winners, and the retained
   property and presentation values. Part of the style_sheet owner
   (src/style_sheet/style_sheet_private.h). */

#include "style_sheet_private.h"
#include "style_animations.h"
#include "cache_verify.h"

#define STYLE_VARIABLE_CACHE_DEFAULT_ENTRIES 512u
/* The getComputedStyle lease is retained for the page's lifetime, unlike
   a layout build's table. ChatGPT send (1251 reads, 25 clears): 64 entries
   hit 801 lookups vs 818 at 256 in the same 17 ms (host), for 10 KiB
   instead of 40 KiB on the PSP (160-byte entries). A whole-document sweep
   (2145 reads, no clears) is the case that wants more: 24.5 vs 21.8 ms. */
#define STYLE_VARIABLE_CACHE_LEASE_ENTRIES 64u
#define STYLE_VARIABLE_CACHE_MIN_ENTRIES 32u
#define STYLE_VARIABLE_CACHE_MAX_ENTRIES 512u
#define STYLE_VARIABLE_CACHE_PROBES 8u

/* StyleVariableCacheEntry.occupied. CONSULTED: resolving the value moved
   the sheet's container_consults (a container query or container unit was
   evaluated, directly or through a cached value that was), so the value
   depends on container geometry. A hit on such an entry moves the counter
   again, as resolving it afresh would: whoever watches the counter around
   a resolution (the layout reuse cache, the computed-style ring) must see
   the dependency whether the value was cached or not. */
enum {
    VARIABLE_CACHE_SLOT_USED = 1u,
    VARIABLE_CACHE_SLOT_CONSULTED = 2u
};

/* StyleVariableCacheEntry.found. */
enum {
    VARIABLE_CACHE_MISS = 0,
    VARIABLE_CACHE_INLINE = 1,
    VARIABLE_CACHE_SPILLED = 2
};

typedef struct {
    lxb_dom_node_t *node;
    uint32_t hash;
    uint32_t stamp;
    uint16_t name_length;
    /* VARIABLE_CACHE_SLOT_* bits; zero is an empty slot. */
    uint8_t occupied;
    uint8_t found;
    /* The custom properties resolving it read (itself, and those its
       declared value referenced): a hit reports them as read too. */
    uint64_t reads;
    /* A name this long or longer is kept in the cache's spill, and its
       offset there (a uint32_t) in these bytes: do not enlarge every hot
       slot for long design-token names (variable_cache_entry_name). */
    char name[48];
    union {
        char text[STYLE_CUSTOM_SHORT_VALUE_CAPACITY];
        /* A longer value's NUL-terminated bytes in the cache's spill. */
        struct {
            uint32_t offset;
            uint32_t length;
        } spill;
    } value;
} StyleVariableCacheEntry;

/* Strict ancestors whose computed style a registered font-relative length
   needed (variable_resolve_at_declaration). The values the cache holds
   embed those styles, so they share its lifetime: emptied with it. */
#define STYLE_FONT_CHAIN_ENTRIES 8u
typedef struct {
    const lxb_dom_node_t *node;
    ComputedStyle style;
    /* Computing `style` (or a held style it built on) moved the sheet's
       container_consults: a use moves it again (see the slot bits). */
    bool consulted;
} StyleFontChainEntry;

#define STYLE_VARIABLE_LAST_NODE_ENTRIES 16u

typedef struct StyleVariableCache {
    Budget *budget;
    StyleVariableCacheEntry *entries;
    size_t capacity;
    /* Spilled long names, shared by the entries that name them. */
    struct {
        uint32_t offset;
        uint16_t length;
    } long_names[16];
    uint8_t long_name_next;
    /* Current-element micro-cache: absorbs repeated var() lookups on leaf
       elements and their pseudo-elements without evicting shared ancestors
       from the main hash table. */
    lxb_dom_node_t *last_node;
    uint8_t last_node_count;
    uint8_t last_node_next;
    StyleVariableCacheEntry last_entries[STYLE_VARIABLE_LAST_NODE_ENTRIES];
    /* STYLE_FONT_CHAIN_ENTRIES, allocated by the first conversion. */
    StyleFontChainEntry *font_chain;
    uint8_t font_chain_next;
    bool font_chain_refused;
    /* STYLE_VARIABLE_CACHE_SPILL_BYTES, allocated by the first long value.
       Append-only until the table is emptied: an evicted entry's bytes are
       only reclaimed then. */
    char *spill;
    uint32_t spill_used;
    uint32_t clock;
    /* An entry was stored since the table was last emptied. */
    bool stored;
    bool spill_refused;
} StyleVariableCache;

static size_t variable_cache_footprint(const StyleVariableCache *cache)
{
    return cache == NULL ? 0
        : sizeof(*cache) + cache->capacity * sizeof(*cache->entries)
          + (cache->spill == NULL ? 0 : STYLE_VARIABLE_CACHE_SPILL_BYTES)
          + (cache->font_chain == NULL ? 0
             : STYLE_FONT_CHAIN_ENTRIES * sizeof(*cache->font_chain));
}

/* Empties the table, its spill included. */
static void variable_cache_empty(StyleVariableCache *cache)
{
    memset(cache->entries, 0, cache->capacity * sizeof(*cache->entries));
    cache->spill_used = 0;
    cache->spill_refused = false;
    memset(cache->long_names, 0, sizeof(cache->long_names));
    cache->long_name_next = 0;
    cache->last_node = NULL;
    cache->last_node_count = 0;
    cache->last_node_next = 0;
    if (cache->font_chain != NULL) {
        for (size_t i = 0; i < STYLE_FONT_CHAIN_ENTRIES; i++)
            cache->font_chain[i].node = NULL;
    }
    cache->font_chain_next = 0;
    cache->font_chain_refused = false;
}

static size_t variable_cache_capacity(size_t capacity)
{
#ifndef TILEFINCH_NO_TRACE
    const char *configured = getenv("TILEFINCH_VARIABLE_CACHE_ENTRIES");
    if (configured != NULL && configured[0] != '\0') {
        char *end = NULL;
        unsigned long parsed = strtoul(configured, &end, 10);
        if (end != configured && *end == '\0'
            && parsed >= STYLE_VARIABLE_CACHE_MIN_ENTRIES
            && parsed <= STYLE_VARIABLE_CACHE_MAX_ENTRIES
            && (parsed & (parsed - 1u)) == 0) {
            capacity = (size_t) parsed;
        }
    }
#endif
    return capacity;
}

/* Whether any rule declares a custom property: without one a var() lookup
   can only find inline values or fall back, and a cache would not pay. */
static bool stylesheet_declares_custom_properties(const Stylesheet *sheet)
{
    bool custom_properties = sheet->variable_count != 0;
    for (size_t i = 0; !custom_properties
                       && i < sheet->custom_rule_count; i++) {
        const char *name = sheet->custom_rules[i].name;
        custom_properties = name[0] == '-' && name[1] == '-';
    }
    return custom_properties;
}

static StyleVariableCache *variable_cache_create(Budget *budget,
                                                 size_t capacity)
{
    capacity = variable_cache_capacity(capacity);
    StyleVariableCache *cache = budget_calloc_category(
        budget, BUDGET_CATEGORY_LAYOUT, 1, sizeof(*cache));
    if (cache == NULL) return NULL;
    cache->entries = budget_calloc_category(
        budget, BUDGET_CATEGORY_LAYOUT, capacity, sizeof(*cache->entries));
    if (cache->entries == NULL) {
        budget_free(budget, cache);
        return NULL;
    }
    cache->budget = budget;
    cache->capacity = capacity;
    return cache;
}

static void variable_cache_destroy(StyleVariableCache *cache)
{
    if (cache == NULL) return;
    Budget *budget = cache->budget;
    budget_free(budget, cache->font_chain);
    budget_free(budget, cache->spill);
    budget_free(budget, cache->entries);
    budget_free(budget, cache);
}

bool style_variable_cache_begin(Stylesheet *sheet, Budget *budget)
{
    if (sheet == NULL || budget == NULL || sheet->resolve_scratch == NULL
        || sheet->resolve_scratch->variable_cache != NULL
        || sheet->resolve_scratch->variable_cache_lease != NULL) {
        return false;
    }
    if (!stylesheet_declares_custom_properties(sheet)) return false;
    StyleVariableCache *cache = variable_cache_create(
        budget, STYLE_VARIABLE_CACHE_DEFAULT_ENTRIES);
    if (cache == NULL) return false;
    sheet->resolve_scratch->variable_cache = cache;
    size_t bytes = variable_cache_footprint(cache);
    if (bytes > sheet->variable_cache_peak_bytes) {
        sheet->variable_cache_peak_bytes = bytes;
    }
    return true;
}

void style_variable_cache_end(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL) return;
    /* A lent cache belongs to its lease owner, which frees it. */
    if (sheet->resolve_scratch->variable_cache_lease != NULL) {
        sheet->resolve_scratch->variable_cache_lease = NULL;
        sheet->resolve_scratch->variable_cache = NULL;
        return;
    }
    StyleVariableCache *cache = sheet->resolve_scratch->variable_cache;
    sheet->resolve_scratch->variable_cache = NULL;
    variable_cache_destroy(cache);
}

void style_variable_cache_lease_release(StyleVariableCacheLease *lease)
{
    if (lease == NULL) return;
    variable_cache_destroy(lease->cache);
    lease->cache = NULL;
    lease->refused = false;
    lease->closed_generation = 0;
}

void style_variable_cache_lease_clear(StyleVariableCacheLease *lease)
{
    StyleVariableCache *cache = lease == NULL ? NULL : lease->cache;
    /* An empty table stays empty: mutations between reads cost nothing. */
    if (cache == NULL || !cache->stored) return;
    variable_cache_empty(cache);
    cache->clock = 0;
    cache->stored = false;
    lease->clears++;
}

void style_variable_cache_lease_drop(
    StyleVariableCacheLease *lease,
    bool (*keep)(void *opaque, const lxb_dom_node_t *node), void *opaque)
{
    StyleVariableCache *cache = lease == NULL ? NULL : lease->cache;
    if (cache == NULL || !cache->stored) return;
    /* A dropped slot stays occupied, since a lookup stops at the first
       empty one, and names no node: the cache itself is never one. Its
       stamp makes it the next store's first victim. */
    const lxb_dom_node_t *gone = (const lxb_dom_node_t *) (const void *) cache;
    bool kept = false;
    for (size_t i = 0; i < cache->capacity; i++) {
        StyleVariableCacheEntry *entry = &cache->entries[i];
        if (!entry->occupied || entry->node == gone) continue;
        if (keep(opaque, entry->node)) {
            kept = true;
            continue;
        }
        entry->node = (lxb_dom_node_t *) (uintptr_t) gone;
        entry->stamp = 0;
    }
    if (!kept) {
        style_variable_cache_lease_clear(lease);
        return;
    }
    /* The micro-cache and the ancestor font styles are small: whole. */
    cache->last_node = NULL;
    cache->last_node_count = 0;
    cache->last_node_next = 0;
    if (cache->font_chain != NULL) {
        for (size_t i = 0; i < STYLE_FONT_CHAIN_ENTRIES; i++)
            cache->font_chain[i].node = NULL;
    }
    cache->font_chain_next = 0;
}

size_t style_variable_cache_lease_bytes(const StyleVariableCacheLease *lease)
{
    return variable_cache_footprint(lease == NULL ? NULL : lease->cache);
}

bool style_variable_cache_attach(Stylesheet *sheet,
                                 StyleVariableCacheLease *lease)
{
    if (sheet == NULL || lease == NULL || lease->budget == NULL
        || sheet->resolve_scratch == NULL
        || sheet->resolve_scratch->variable_cache != NULL
        || sheet->resolve_scratch->variable_cache_lease != NULL) return false;
    sheet->resolve_scratch->variable_cache_lease = lease;
    sheet->resolve_scratch->variable_cache = lease->cache;
    return true;
}

void style_variable_cache_detach(Stylesheet *sheet,
                                 StyleVariableCacheLease *lease)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL
        || sheet->resolve_scratch->variable_cache_lease != lease) return;
    sheet->resolve_scratch->variable_cache_lease = NULL;
    sheet->resolve_scratch->variable_cache = NULL;
}

/* The attached lease's cache, created now: a var() lookup is the first
   point that proves a resolution needs one. Sheets without custom
   properties are remembered per build so their lookups skip the check. */
static StyleVariableCache *variable_cache_from_lease(Stylesheet *sheet)
{
    StyleVariableCacheLease *lease =
        sheet->resolve_scratch->variable_cache_lease;
    if (lease == NULL) return NULL;
    if (lease->cache == NULL) {
        if (lease->refused
            || lease->closed_generation == sheet->build_generation)
            return NULL;
        if (!stylesheet_declares_custom_properties(sheet)) {
            lease->closed_generation = sheet->build_generation;
            return NULL;
        }
        lease->cache = variable_cache_create(
            lease->budget, STYLE_VARIABLE_CACHE_LEASE_ENTRIES);
        lease->refused = lease->cache == NULL;
        if (lease->cache == NULL) return NULL;
        lease->creations++;
    }
    sheet->resolve_scratch->variable_cache = lease->cache;
    return lease->cache;
}

void style_variable_cache_invalidate_node(
    Stylesheet *sheet, const lxb_dom_node_t *node)
{
    /* Focus classification temporarily edits a live attribute even inside a
       layout build. Exact selector answers must not cross either edit. */
    if (sheet != NULL && sheet->relative_selector_cache_depth != 0)
        memset(sheet->relative_selector_cache, 0,
               sizeof(sheet->relative_selector_cache));
    if (sheet != NULL && sheet->resolve_scratch != NULL
        && sheet->resolve_scratch->ancestor_bloom_cache != NULL) {
        StyleAncestorBloomCache *cache = sheet->resolve_scratch->ancestor_bloom_cache;
        memset(cache->entries, 0, sizeof(cache->entries));
        memset(cache->matched_ranges, 0, sizeof(cache->matched_ranges));
        memset(cache->sibling_runs, 0, sizeof(cache->sibling_runs));
        if (cache->results != NULL) memset(cache->results, 0,
            STYLE_SELECTOR_RESULT_CACHE_CAPACITY * sizeof(*cache->results));
    }
    if (sheet == NULL || node == NULL || sheet->resolve_scratch == NULL
        || sheet->resolve_scratch->variable_cache == NULL) return;
    StyleVariableCache *cache = sheet->resolve_scratch->variable_cache;
    /*
     * Open-addressed lookup stops at the first empty entry, so deleting one
     * slot would make later colliding entries unreachable. Clearing the
     * bounded table is both correct and rare: this is used only while
     * comparing the one active focus marker during a layout snapshot.
     */
    variable_cache_empty(cache);
}

size_t style_variable_cache_bytes(const Stylesheet *sheet)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL) return 0;
    return variable_cache_footprint(sheet->resolve_scratch->variable_cache);
}

bool style_selector_cooperation_begin(
    Stylesheet *sheet, StyleSelectorCooperate cooperate, void *opaque,
    StyleAncestorBloomCache *ancestor_cache)
{
    if (sheet == NULL || cooperate == NULL
        || sheet->selector_cooperate != NULL) return false;
    sheet->selector_cooperate = cooperate;
    sheet->selector_cooperate_opaque = opaque;
    sheet->selector_cooperate_visits = 0;
    /* A large rule set can spend >100ms in 8192 ancestor visits on Allegrex.
       Input is serviced by the owner at these allocation-free safe points. */
    sheet->selector_cooperate_quota = 1024u;
#ifndef TILEFINCH_NO_TRACE
    const char *configured = getenv("TILEFINCH_SELECTOR_COOPERATE_VISITS");
    if (configured != NULL && configured[0] != '\0') {
        char *end = NULL;
        unsigned long parsed = strtoul(configured, &end, 10);
        if (end != configured && *end == '\0'
            && parsed >= 64u && parsed <= 65536u) {
            sheet->selector_cooperate_quota = (size_t) parsed;
        }
    }
#endif
    sheet->selector_cooperate_next = sheet->selector_cooperate_quota;
    sheet->selector_cooperate_cancelled = false;
    if (sheet->resolve_scratch != NULL) {
        if (ancestor_cache != NULL) memset(ancestor_cache, 0, sizeof(*ancestor_cache));
        sheet->resolve_scratch->ancestor_bloom_cache = ancestor_cache;
        if (ancestor_cache != NULL && sheet->count >= 64u) {
            ancestor_cache->results = budget_calloc_category(
                sheet->budget, BUDGET_CATEGORY_LAYOUT,
                STYLE_SELECTOR_RESULT_CACHE_CAPACITY,
                sizeof(*ancestor_cache->results));
        }
    }
    return true;
}

void style_selector_cooperation_end(Stylesheet *sheet)
{
    if (sheet == NULL) return;
    if (sheet->resolve_scratch != NULL) {
        StyleAncestorBloomCache *cache = sheet->resolve_scratch->ancestor_bloom_cache;
        if (cache != NULL) {
            budget_free(sheet->budget, cache->results);
            cache->results = NULL;
        }
        sheet->resolve_scratch->ancestor_bloom_cache = NULL;
    }
    sheet->selector_cooperate = NULL;
    sheet->selector_cooperate_opaque = NULL;
    sheet->selector_cooperate_visits = 0;
    sheet->selector_cooperate_next = 0;
    sheet->selector_cooperate_quota = 0;
    sheet->selector_cooperate_cancelled = false;
}

bool style_selector_cooperation_cancelled(const Stylesheet *sheet)
{
    return sheet != NULL && sheet->selector_cooperate_cancelled;
}

/* Reserves length + 1 bytes in the sheet's append-only text arena for the
   caller to fill. Callers bound `length`; stored text never moves before
   destruction. */
char *stylesheet_reserve_text(Stylesheet *sheet, size_t length)
{
    if (sheet == NULL || sheet->budget == NULL
        || length > STYLE_CUSTOM_NAME_CAPACITY + STYLE_CUSTOM_VALUE_CAPACITY)
        return NULL;
    size_t required = length + 1u;
    StyleTextChunk *chunk = sheet->selector_chunks_tail;
    if (chunk == NULL || required > chunk->capacity - chunk->used) {
        size_t capacity = chunk == NULL
                          ? STYLE_SELECTOR_CHUNK_MIN_BYTES
                          : chunk->capacity;
        if (chunk != NULL && capacity < STYLE_SELECTOR_CHUNK_MAX_BYTES) {
            capacity *= 2u;
        }
        if (capacity > STYLE_SELECTOR_CHUNK_MAX_BYTES)
            capacity = STYLE_SELECTOR_CHUNK_MAX_BYTES;
        /* Room behind a long text for the short ones that follow it. */
        if (capacity < required)
            capacity = required + STYLE_SELECTOR_CHUNK_MIN_BYTES;
        size_t allocation = sizeof(*chunk) + capacity;
        chunk = budget_malloc(sheet->budget, allocation);
        if (chunk == NULL) return NULL;
        *chunk = (StyleTextChunk) {.capacity = capacity};
        if (sheet->selector_chunks_tail == NULL) {
            sheet->selector_chunks = chunk;
        } else {
            sheet->selector_chunks_tail->next = chunk;
        }
        sheet->selector_chunks_tail = chunk;
        sheet->selector_storage_bytes += allocation;
    }
    char *stored = chunk->data + chunk->used;
    chunk->used += required;
    sheet->selector_bytes += required;
    return stored;
}

/* Copies text (NUL-terminated) into the sheet's text arena. */
const char *stylesheet_store_text(Stylesheet *sheet,
                                         const char *text, size_t length)
{
    if (text == NULL) return NULL;
    char *stored = stylesheet_reserve_text(sheet, length);
    if (stored == NULL) return NULL;
    memcpy(stored, text, length);
    stored[length] = '\0';
    return stored;
}

/* Whether a custom-property value of `length` bytes may be stored: within
   STYLE_CUSTOM_VALUE_CAPACITY and, when long, within what is left of the
   sheet's STYLE_CUSTOM_LONG_VALUE_BYTES. Charges an admitted long value. */
bool stylesheet_admit_custom_value(Stylesheet *sheet, size_t length)
{
    if (length >= STYLE_CUSTOM_VALUE_CAPACITY) return false;
    if (length < STYLE_CUSTOM_SHORT_VALUE_CAPACITY) return true;
    if (length + 1u > STYLE_CUSTOM_LONG_VALUE_BYTES
                      - sheet->custom_value_long_bytes) return false;
    sheet->custom_value_long_bytes += length + 1u;
    return true;
}

const char *stylesheet_store_selector(Stylesheet *sheet,
                                             const char *text,
                                             size_t length)
{
    return stylesheet_store_text(sheet, text, length);
}

/* 1 for position-try-order, 2 for position-try-fallbacks, else 0. */
int style_position_try_longhand(const char *name, size_t name_length)
{
    return span_case_equal(name, name_length, "position-try-order") ? 1
        : span_case_equal(name, name_length, "position-try-fallbacks") ? 2
        : 0;
}

/* The declarations that belong to the element alone, in cascade order: its
   style attribute, then what its animations add. */
static const char *element_declarations(const Stylesheet *sheet,
                                        lxb_dom_node_t *node, unsigned pass,
                                        size_t *length)
{
    *length = 0;
    if (pass != 0)
        return style_animation_text(sheet, node, PSEUDO_NONE, length);
    return sheet != NULL && sheet->block_inline_style_attributes
            && !document_style_attribute_cssom_authorized(node)
        ? NULL : document_attribute(node, "style", length);
}

/* The winning declaration of `name` in the element's style attribute, as
   a span of the attribute text (stable while the DOM is). A value of
   STYLE_CUSTOM_VALUE_CAPACITY bytes or more is ignored, as an oversized rule value is. A
   non-NULL alias is a vendor spelling of the same property: either
   spelling counts, and the usual order and importance pick the winner;
   a non-NULL alias_output says whether the alias spelling won.
   An invalid anchor-positioning value is dropped, as in a rule. */
static bool inline_variable_value(const Stylesheet *sheet,
                                  lxb_dom_node_t *node, const char *name,
                                  size_t name_length, const char *alias,
                                  const char **value_output,
                                  size_t *length_output,
                                  bool *important_output,
                                  bool *alias_output)
{
    int sparse_row = name_length > 1 && name[1] == '-'
        ? -1 : style_sparse_property_index(name, name_length);
    bool found = false;
    bool found_important = false;
    for (unsigned pass = 0; pass < 2; pass++) {
    size_t length = 0;
    const char *text = element_declarations(sheet, node, pass, &length);
    if (text == NULL) continue;
    if (name_length > 2 && name[0] == '-' && name[1] == '-') {
        bool may_have_custom = false;
        for (size_t i = 0; i < length; i++) {
            if (text[i] == '\\'
                || (text[i] == '-' && i + 1u < length && text[i + 1u] == '-')) {
                may_have_custom = true;
                break;
            }
        }
        if (!may_have_custom) continue;
    }
    for (size_t at = 0; at < length;) {
        at = skip_css_space_and_comments(text, length, at);
        if (at >= length) break;
        size_t end = find_declaration_end(text, length, at);
        size_t colon = at;
        while (colon < end && text[colon] != ':') colon++;
        if (colon < end) {
            const char *candidate = text + at;
            size_t candidate_length = colon - at;
            const char *value = text + colon + 1;
            size_t value_length = end - colon - 1;
            trim(&candidate, &candidate_length);
            trim(&value, &value_length);
            bool important = declaration_is_important(value, value_length);
            if (important) {
                value_length = declaration_value_length(value, value_length);
                trim(&value, &value_length);
            }
            bool custom_property = name_length > 2
                && name[0] == '-' && name[1] == '-';
            bool matches = candidate_length == name_length
                && (custom_property
                    ? memcmp(candidate, name, name_length) == 0
                    : strncasecmp(candidate, name, name_length) == 0);
            if (!matches && custom_property) {
                char decoded[STYLE_CUSTOM_NAME_CAPACITY];
                matches = style_decode_custom_name(
                    candidate, candidate_length, decoded)
                    && strlen(decoded) == name_length
                    && memcmp(decoded, name, name_length) == 0;
            }
            int row = sparse_row;
            bool by_alias = false;
            if (!matches && alias != NULL) {
                matches = span_case_equal(candidate, candidate_length, alias);
                by_alias = matches;
                /* The position-try shorthand is checked as itself. */
                int alias_row = matches
                    ? style_sparse_anchor_row(alias, strlen(alias)) : -1;
                if (alias_row >= 0) row = alias_row;
            }
            if (matches && row >= 0
                && !style_sparse_declaration_valid(sheet, row, value,
                                                   value_length))
                matches = false;
            /* Validate before a malformed !important can lock out a
               later longhand, even if this is the first declaration. */
            if (matches && (found || important) && alias != NULL && strcmp(alias, "font") == 0
                && !stylesheet_supports_declaration((Stylesheet *) sheet,
                       candidate, candidate_length, value, value_length))
                matches = false;
            if (matches && value_length < STYLE_CUSTOM_VALUE_CAPACITY
                && (!found || important || !found_important)) {
                *value_output = value;
                *length_output = value_length;
                /* Leaves the property to the sheets. */
                found = !span_case_equal(value, value_length, "revert-layer");
                found_important = important;
                if (alias_output != NULL) *alias_output = by_alias;
            }
        }
        at = end + (end < length);
    }
    }
    if (found && important_output != NULL) {
        *important_output = found_important;
    }
    return found;
}

static bool custom_rule_later(const Stylesheet *sheet, const lxb_dom_node_t *node,
                              const StyleCustomRule *candidate,
                              const StyleCustomRule *current)
{
    if (current == NULL) return true;
    if (candidate->important != current->important) {
        return candidate->important;
    }
    if (candidate->origin != current->origin) {
        return candidate->origin > current->origin;
    }
    unsigned candidate_context = style_rule_shadow_context(
        sheet, candidate->selector, candidate->selector_length);
    unsigned current_context = style_rule_shadow_context(
        sheet, current->selector, current->selector_length);
    if (candidate_context != current_context) {
        return candidate->important ? candidate_context > current_context
                                    : candidate_context < current_context;
    }
    if (candidate->layer != current->layer) {
        if (!candidate->important) {
            if (candidate->layer == UINT_MAX) return true;
            if (current->layer == UINT_MAX) return false;
            return (candidate->layer >> 8) > (current->layer >> 8);
        }
        if (candidate->layer == UINT_MAX) return false;
        if (current->layer == UINT_MAX) return true;
        return (candidate->layer >> 8) < (current->layer >> 8);
    }
    if (candidate->specificity != current->specificity) {
        return candidate->specificity > current->specificity;
    }
    if (!sheet->scopes.adopted_order_varies)
        return candidate->order >= current->order;
    uint64_t a = style_adopted_cascade_order(sheet, node, candidate->order >> 8);
    uint64_t b = style_adopted_cascade_order(sheet, node, current->order >> 8);
    return a != b ? a > b : candidate->order >= current->order;
}

struct StyleCustomRuleIndexEntry {
    /* The rule's name hash with its low STYLE_CUSTOM_KEY_GROUP_BITS
       replaced by its tree group: 0 for a rule any element may match, or
       one plus the rank of its shadow tree's carrier in
       Stylesheet.shadow_carriers for a rule of a shadow tree's
       <style>. A component that keeps a <style> in each instance's root
       repeats each declaration once per instance, and only the trees an
       element is in, hosts or is slotted into can admit one
       (style_shadow_scope_admits), so a lookup scans those groups
       (custom_rule_spans) instead of every instance's copy. Names whose
       hashes differ only in the group bits share a range; the scans
       compare names anyway. */
    uint32_t key;
    /* The custom rule's index; STYLE_CUSTOM_INDEX_SCOPED marks a rule of a
       sheet only shadow roots adopt. Within one key those sort after the
       others, so a lookup for an element outside every adopting carrier
       stops at the first. STYLE_CUSTOM_INDEX_KEYED marks a rule with a
       retained-gate key (stylesheet_custom_rule_gate_key); it does not
       take part in the order. */
    uint32_t index;
};
#define STYLE_CUSTOM_INDEX_SCOPED UINT32_C(0x80000000)
#define STYLE_CUSTOM_INDEX_KEYED UINT32_C(0x40000000)
#define STYLE_CUSTOM_INDEX_FLAGS \
    (STYLE_CUSTOM_INDEX_SCOPED | STYLE_CUSTOM_INDEX_KEYED)
#define STYLE_CUSTOM_KEY_GROUP_BITS 12u
#define STYLE_CUSTOM_KEY_GROUP_MASK \
    ((UINT32_C(1) << STYLE_CUSTOM_KEY_GROUP_BITS) - 1u)
_Static_assert(STYLE_SHADOW_SCOPE_LIMIT < STYLE_CUSTOM_KEY_GROUP_MASK,
               "every shadow tree's group and the one after it fit the key");

static uint32_t custom_rule_name_hash(const char *text, size_t length)
{
    uint32_t hash = style_fnv1a(STYLE_FNV1A_SEED, text, length, false);
    return hash == 0 ? UINT32_C(1) : hash;
}

/* The @property registration of `name`, or NULL. */
static const StyleRegisteredProperty *stylesheet_registered_property(
    const Stylesheet *sheet, const char *name, size_t name_length,
    uint32_t hash)
{
    size_t begin = 0, end = sheet->registered_property_count;
    while (begin < end) {
        size_t middle = begin + (end - begin) / 2u;
        if (sheet->registered_properties[middle].hash < hash)
            begin = middle + 1u;
        else end = middle;
    }
    for (size_t i = begin; i < sheet->registered_property_count
                           && sheet->registered_properties[i].hash == hash;
         i++) {
        const StyleRegisteredProperty *property =
            &sheet->registered_properties[i];
        if (property->name_length == name_length
            && memcmp(property->name, name, name_length) == 0)
            return property;
    }
    return NULL;
}

/* A registered <length> initial value must be computationally independent:
   no relative unit, even where cancellation would hide the dependency. */
static bool registered_initial_length(const char *text, size_t length)
{
    double pixels = 0.0;
    return style_value_relative_units(text, length) == 0
        && style_math_length(NULL, text, length, NULL, &pixels, NULL);
}

static bool registered_ident_char(unsigned char c, bool first)
{
    return c >= 128 || isalpha(c) || c == '_' || c == '-'
        || (!first && isdigit(c));
}

/* A syntax string other than "*" (css-properties-values-api, "Supported
   syntax strings"): components separated by "|", each a supported data
   type name or an identifier, optionally followed by "+" or "#". */
static bool registered_syntax_parses(const char *text, size_t length)
{
    static const char *const types[] = {
        "angle", "color", "custom-ident", "image", "integer", "length",
        "length-percentage", "number", "percentage", "resolution", "string",
        "time", "transform-function", "transform-list", "url"
    };
    static const char *const reserved[] = {
        "inherit", "initial", "unset", "revert", "revert-layer", "default"
    };
    size_t at = 0;
    for (;;) {
        while (at < length && isspace((unsigned char) text[at])) at++;
        if (at >= length) return false;
        size_t begin = at;
        bool multipliable = true;
        if (text[at] == '<') {
            size_t name = ++at;
            while (at < length && text[at] != '>') at++;
            if (at >= length) return false;
            size_t name_length = at - name;
            bool known = false;
            for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
                if (span_equal(text + name, name_length, types[i]))
                    known = true;
            if (!known) return false;
            multipliable = !span_equal(text + name, name_length,
                                       "transform-list");
            at++;
        } else {
            if (!registered_ident_char((unsigned char) text[at], true))
                return false;
            while (at < length
                   && registered_ident_char((unsigned char) text[at], false))
                at++;
            for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); i++)
                if (span_case_equal(text + begin, at - begin, reserved[i]))
                    return false;
        }
        if (at < length && (text[at] == '+' || text[at] == '#')) {
            if (!multipliable) return false;
            at++;
        }
        while (at < length && isspace((unsigned char) text[at])) at++;
        if (at >= length) return true;
        if (text[at] != '|') return false;
        at++;
    }
}

StyleRegistrationSyntax style_registered_property_check(
    const char *name, size_t name_length,
    const char *syntax, size_t syntax_length,
    const char *initial, size_t initial_length)
{
    if (name == NULL || syntax == NULL || name_length < 3
        || name_length >= STYLE_CUSTOM_NAME_CAPACITY
        || name[0] != '-' || name[1] != '-')
        return STYLE_REGISTRATION_INVALID;
    for (size_t i = 2; i < name_length; i++) {
        unsigned char c = (unsigned char) name[i];
        if (!(c >= 128 || isalnum(c) || c == '-' || c == '_'))
            return STYLE_REGISTRATION_INVALID;
    }
    trim(&syntax, &syntax_length);
    if (syntax_length == 1 && syntax[0] == '*')
        return STYLE_REGISTRATION_UNIVERSAL;
    if (!registered_syntax_parses(syntax, syntax_length) || initial == NULL)
        return STYLE_REGISTRATION_INVALID;
    if (!span_equal(syntax, syntax_length, "<length>"))
        return STYLE_REGISTRATION_UNTYPED;
    return registered_initial_length(initial, initial_length)
        ? STYLE_REGISTRATION_LENGTH : STYLE_REGISTRATION_INVALID;
}

/* Records an @property rule: `name` is its prelude, `block` its
   descriptors. A rule without syntax or inherits, or that
   style_registered_property_check() refuses, is invalid and ignored; a
   later valid rule for the same name replaces an earlier one. False only
   when memory is refused. */
static bool stylesheet_store_registered_property(
    Stylesheet *sheet, const char *name, size_t name_length,
    const char *initial, size_t initial_length, bool inherits,
    bool length_syntax, bool from_api);

bool stylesheet_register_property(Stylesheet *sheet,
                                         const char *name,
                                         size_t name_length,
                                         const char *block,
                                         size_t block_length)
{
    trim(&name, &name_length);
    bool has_inherits = false, inherits = false;
    const char *syntax = NULL, *initial = NULL;
    size_t syntax_length = 0, initial_length = 0;
    for (size_t at = 0; at < block_length;) {
        at = skip_css_space_and_comments(block, block_length, at);
        if (at >= block_length) break;
        size_t end = find_declaration_end(block, block_length, at);
        size_t colon = at;
        while (colon < end && block[colon] != ':') colon++;
        if (colon < end) {
            const char *descriptor = block + at;
            size_t descriptor_length = colon - at;
            const char *value = block + colon + 1;
            size_t value_length = end - colon - 1;
            trim(&descriptor, &descriptor_length);
            trim(&value, &value_length);
            if (span_case_equal(descriptor, descriptor_length, "syntax")
                && value_length >= 2
                && (value[0] == '"' || value[0] == '\'')
                && value[value_length - 1] == value[0]) {
                syntax = value + 1;
                syntax_length = value_length - 2;
            } else if (span_case_equal(descriptor, descriptor_length,
                                       "inherits")) {
                has_inherits = span_case_equal(value, value_length, "true")
                    || span_case_equal(value, value_length, "false");
                inherits = span_case_equal(value, value_length, "true");
            } else if (span_case_equal(descriptor, descriptor_length,
                                       "initial-value")) {
                initial = value;
                initial_length = value_length;
            }
        }
        at = end + (end < block_length);
    }
    if (!has_inherits) return true;
    StyleRegistrationSyntax kind = style_registered_property_check(
        name, name_length, syntax, syntax_length, initial, initial_length);
    if (kind == STYLE_REGISTRATION_INVALID) return true;
    return stylesheet_store_registered_property(sheet, name, name_length,
        initial, initial_length, inherits,
        kind == STYLE_REGISTRATION_LENGTH, false);
}

static bool stylesheet_store_registered_property(
    Stylesheet *sheet, const char *name, size_t name_length,
    const char *initial, size_t initial_length, bool inherits,
    bool length_syntax, bool from_api)
{
    uint32_t hash = custom_rule_name_hash(name, name_length);
    StyleRegisteredProperty *existing = (StyleRegisteredProperty *)
        stylesheet_registered_property(sheet, name, name_length, hash);
    if (existing != NULL && existing->registered_by_api && !from_api) return true;
    if (existing == NULL && sheet->registered_property_count
                            >= STYLE_REGISTERED_PROPERTY_LIMIT) return !from_api;
    size_t previous_long_bytes = sheet->custom_value_long_bytes;
    if (initial != NULL
        && !stylesheet_admit_custom_value(sheet, initial_length)) {
        STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_custom_property_drops);
        return !from_api;
    }
    if (existing == NULL
        && sheet->registered_property_count
           == sheet->registered_property_capacity) {
        size_t capacity = sheet->registered_property_capacity == 0
            ? 16u : sheet->registered_property_capacity * 2u;
        StyleRegisteredProperty *properties = budget_realloc(
            sheet->budget, sheet->registered_properties,
            capacity * sizeof(*properties));
        if (properties == NULL) {
            sheet->custom_value_long_bytes = previous_long_bytes;
            return false;
        }
        sheet->registered_properties = properties;
        sheet->registered_property_capacity = capacity;
    }
    /* One arena string holds "name\0initial\0". */
    size_t text_length = name_length + 1u
        + (initial == NULL ? 0 : initial_length);
    char *text = stylesheet_reserve_text(sheet, text_length);
    if (text == NULL) {
        sheet->custom_value_long_bytes = previous_long_bytes;
        return false;
    }
    memcpy(text, name, name_length);
    text[name_length] = '\0';
    if (initial != NULL) memcpy(text + name_length + 1u, initial,
                                initial_length);
    text[text_length] = '\0';
    StyleRegisteredProperty property = {
        .name = text,
        .initial_value = initial == NULL ? NULL : text + name_length + 1u,
        .hash = hash,
        .initial_length = (uint16_t) initial_length,
        .name_length = (uint8_t) name_length,
        .inherits = inherits,
        .length_syntax = length_syntax,
        .registered_by_api = from_api
    };
    /* Taking a registration back out must leave the tables as they were:
       not after it replaced another's, nor from under a user sheet's. */
    if (sheet->current_origin != 0
        || (existing != NULL && !existing->last_source))
        stylesheet_close_source_tables(sheet);
    else property.last_source = !from_api;
    if (existing != NULL) {
        *existing = property;
        return true;
    }
    size_t at = sheet->registered_property_count;
    while (at != 0 && sheet->registered_properties[at - 1u].hash > hash) at--;
    memmove(&sheet->registered_properties[at + 1u],
            &sheet->registered_properties[at],
            (sheet->registered_property_count - at)
                * sizeof(*sheet->registered_properties));
    sheet->registered_properties[at] = property;
    sheet->registered_property_count++;
    return true;
}

/* Whether a @position-try body may set `name`: the inset, margin, sizing
   and self-alignment properties, position-anchor and position-area (CSS
   Anchor Positioning 1, 5.1). Others are invalid there and dropped. */
static TILEFINCH_OUT_OF_LINE bool position_try_property_allowed(
    const char *name, size_t length)
{
    if (length >= 6u && strncasecmp(name, "margin", 6u) == 0
        && (length == 6u || name[6] == '-')) return true;
    if (length > 6u && strncasecmp(name, "inset-", 6u) == 0) return true;
    static const char allowed[] =
        "top right bottom left inset width height min-width max-width "
        "min-height max-height block-size inline-size min-block-size "
        "max-block-size min-inline-size max-inline-size align-self "
        "justify-self place-self position-anchor position-area inset-area ";
    for (const char *at = allowed; *at != '\0';) {
        const char *end = strchr(at, ' ');
        if ((size_t) (end - at) == length
            && strncasecmp(at, name, length) == 0) return true;
        at = end + 1;
    }
    return false;
}

bool stylesheet_register_position_try(
    Stylesheet *sheet, const char *prelude, size_t prelude_length,
    const char *declarations, size_t declarations_length)
{
    if (sheet == NULL || sheet->budget == NULL) return false;
    trim(&prelude, &prelude_length);
    trim(&declarations, &declarations_length);
    if (prelude_length < 3u || prelude_length > 128u
        || prelude[0] != '-' || prelude[1] != '-'
        || declarations_length > UINT16_MAX) {
        return true;
    }
    for (size_t i = 2u; i < prelude_length; i++) {
        unsigned char c = (unsigned char) prelude[i];
        if (isspace(c) || c == ',' || c == ';' || c == '{' || c == '}'
            || c == '(' || c == ')') {
            return true;
        }
    }
    uint32_t hash = style_anchor_ident_hash(prelude, prelude_length);
    StylePositionTryRule *existing = NULL;
    size_t existing_index = 0;
    for (size_t i = sheet->position_try_count; i != 0; i--) {
        if (sheet->position_try_rules[i - 1u].name_hash == hash
            && sheet->position_try_rules[i - 1u].name_length == prelude_length
            && memcmp(sheet->position_try_rules[i - 1u].name, prelude,
                      prelude_length) == 0) {
            existing = &sheet->position_try_rules[i - 1u];
            existing_index = i - 1u;
            break;
        }
    }
    /* A head entry redefined after the head mark keeps its slot and text,
       which stylesheet_truncate_to_head keeps; the redefinition is appended
       (lookup takes the last), so the cut drops it exactly. Later
       redefinitions replace the appended entry. With no slot left the
       head entry is rewritten in place, which voids the mark. */
    if (existing != NULL
        && sheet->head_mark.state == STYLE_HEAD_MARK_SET
        && existing_index < sheet->head_mark.position_try_count) {
        if (sheet->position_try_count < STYLE_POSITION_TRY_LIMIT)
            existing = NULL;
        else
            sheet->rewrite_epoch++;
    }
    if (existing == NULL && sheet->position_try_count >= STYLE_POSITION_TRY_LIMIT) {
        return true;
    }
    size_t text_len = prelude_length + 1u + declarations_length;
    char *text = stylesheet_reserve_text(sheet, text_len);
    if (text == NULL) return false;
    memcpy(text, prelude, prelude_length);
    text[prelude_length] = '\0';
    /* The body is kept with only the declarations it may hold. */
    size_t kept = 0;
    for (size_t at = 0; at < declarations_length;) {
        at = skip_css_space_and_comments(declarations, declarations_length,
                                         at);
        if (at >= declarations_length) break;
        size_t end = find_declaration_end(declarations, declarations_length,
                                          at);
        size_t colon = at;
        while (colon < end && declarations[colon] != ':') colon++;
        const char *name = declarations + at;
        size_t name_length = colon - at;
        trim(&name, &name_length);
        if (colon < end && position_try_property_allowed(name, name_length)) {
            /* A separator only between kept declarations, each of which
               but the last had its own ';', so the text cannot grow. */
            if (kept != 0) text[prelude_length + 1u + kept++] = ';';
            memcpy(text + prelude_length + 1u + kept, declarations + at,
                   end - at);
            kept += end - at;
        }
        at = end + (end < declarations_length);
    }
    declarations_length = kept;
    text[prelude_length + 1u + kept] = '\0';
    StylePositionTryRule rule = {
        .name = text,
        .declarations = text + prelude_length + 1u,
        .name_hash = hash,
        .declarations_length = (uint16_t) declarations_length,
        .name_length = (uint8_t) prelude_length
    };
    if (existing != NULL) {
        *existing = rule;
        sheet->has_anchor_rules = true;
        return true;
    }
    if (sheet->position_try_count == sheet->position_try_capacity) {
        size_t capacity = sheet->position_try_capacity == 0
            ? 8u : (size_t) sheet->position_try_capacity * 2u;
        if (capacity > STYLE_POSITION_TRY_LIMIT) {
            capacity = STYLE_POSITION_TRY_LIMIT;
        }
        StylePositionTryRule *grown = budget_realloc(
            sheet->budget, sheet->position_try_rules,
            capacity * sizeof(*grown));
        if (grown == NULL) return false;
        sheet->position_try_rules = grown;
        sheet->position_try_capacity = (uint16_t) capacity;
    }
    sheet->position_try_rules[sheet->position_try_count++] = rule;
    sheet->has_anchor_rules = true;
    return true;
}

const StylePositionTryRule *stylesheet_position_try_find(
    const Stylesheet *sheet, uint32_t name_hash)
{
    if (sheet == NULL || sheet->position_try_rules == NULL || name_hash == 0)
        return NULL;
    for (size_t i = sheet->position_try_count; i != 0; i--) {
        if (sheet->position_try_rules[i - 1u].name_hash == name_hash) {
            return &sheet->position_try_rules[i - 1u];
        }
    }
    return NULL;
}

bool stylesheet_register_api_property(Stylesheet *sheet,
                                      const DocumentRegisteredProperty *property)
{
    if (sheet == NULL || sheet->budget == NULL || property == NULL) return false;
    bool ok = stylesheet_store_registered_property(sheet, property->name,
        strlen(property->name), property->initial_value,
        property->initial_value == NULL ? 0 : strlen(property->initial_value),
        property->inherits, property->length_syntax, true);
    if (ok) sheet->build_generation = stylesheet_next_generation();
    return ok;
}

/* A registered property's initial value into `output`: false when it has
   none (the guaranteed-invalid value) or it does not fit. */
static bool registered_initial_value(const StyleRegisteredProperty *property,
                                     char *output, size_t output_size)
{
    if (property == NULL || property->initial_value == NULL
        || property->initial_length >= output_size) return false;
    memcpy(output, property->initial_value, property->initial_length + 1u);
    return true;
}

/* A registered property declared `initial` takes its initial value. */
static void registered_initial_keyword(
    const StyleRegisteredProperty *property, char *output,
    size_t output_size)
{
    if (property == NULL || property->initial_value == NULL) return;
    const char *value = output;
    size_t value_length = strlen(output);
    trim(&value, &value_length);
    if (span_case_equal(value, value_length, "initial"))
        (void) registered_initial_value(property, output, output_size);
}

/* Compare the stored length first. Most declarations are not SVG
   presentation properties and would otherwise call strlen on every row. */
#define PRESENTATION(text) { text, sizeof(text) - 1u }
static const struct {
    const char *name;
    uint8_t length;
} retained_presentation[
    STYLE_RETAINED_PRESENTATION_COUNT] = {
    PRESENTATION("fill"),
    PRESENTATION("fill-opacity"),
    PRESENTATION("fill-rule"),
    PRESENTATION("stroke"),
    PRESENTATION("stroke-opacity"),
    PRESENTATION("stroke-width"),
    PRESENTATION("stroke-linecap"),
    PRESENTATION("stroke-linejoin"),
    PRESENTATION("stroke-miterlimit"),
    PRESENTATION("stroke-dasharray"),
    PRESENTATION("stroke-dashoffset"),
    PRESENTATION("text-anchor"),
    PRESENTATION("dominant-baseline"),
    PRESENTATION("paint-order"),
    PRESENTATION("opacity"),
    PRESENTATION("stop-color"),
    PRESENTATION("stop-opacity"),
    PRESENTATION("vector-effect"),
    PRESENTATION("transform-origin"), PRESENTATION("transform-box"),
    /* Read from the line itself, so not handed down. */
    PRESENTATION("marker-start"),
    PRESENTATION("marker-mid"),
    PRESENTATION("marker-end")
};
#undef PRESENTATION

const char *style_retained_presentation_name(size_t index)
{
    return index < STYLE_RETAINED_PRESENTATION_COUNT
        ? retained_presentation[index].name : NULL;
}

int style_retained_presentation_index(const char *name, size_t name_length)
{
    for (size_t i = 0; i < STYLE_RETAINED_PRESENTATION_COUNT; i++) {
        if (name_length == retained_presentation[i].length
            && strncasecmp(name, retained_presentation[i].name,
                           name_length) == 0) {
            return (int) i;
        }
    }
    return -1;
}

static int compare_custom_rule_index_entries(const void *left,
                                             const void *right)
{
    const StyleCustomRuleIndexEntry *a = left;
    const StyleCustomRuleIndexEntry *b = right;
    if (a->key != b->key) return a->key < b->key ? -1 : 1;
    /* The scoped bit is the top bit: unscoped rules sort first. Rules of
       equal cascade weight resolve by this order (custom_rule_later), so
       the keyed bit is left out of it. */
    uint32_t left_index = a->index & ~STYLE_CUSTOM_INDEX_KEYED;
    uint32_t right_index = b->index & ~STYLE_CUSTOM_INDEX_KEYED;
    if (left_index == right_index) return 0;
    return left_index < right_index ? -1 : 1;
}

/* The first entry at or after `key`. */
static size_t custom_rule_index_lower_bound(
    const StyleCustomRuleIndexEntry *entries, size_t count, uint32_t key)
{
    size_t begin = 0;
    while (begin < count) {
        size_t middle = begin + (count - begin) / 2u;
        if (entries[middle].key < key) begin = middle + 1u;
        else count = middle;
    }
    return begin;
}

/* Where one name's rules able to apply to an element start in the index
   (or, without the index, the custom rule list): the ungrouped rules, and
   the element's tree groups'. Each run of the index ends at the first
   entry of another key (custom_rule_span_ends); the ungrouped run also
   ends at the first STYLE_CUSTOM_INDEX_SCOPED entry for an element
   outside every adopting carrier. */
typedef struct {
    size_t begin[4];
    uint32_t key[4];
    bool stop_scoped;
    unsigned count;
} StyleCustomRuleSpans;

static bool custom_rule_index_has_hash(const Stylesheet *sheet, uint32_t hash)
{
    if (!sheet->custom_rule_index_ready) return sheet->custom_rule_count != 0;
    size_t count = sheet->custom_rule_index_count;
    if (count == 0) return false;
    uint32_t base = hash & ~STYLE_CUSTOM_KEY_GROUP_MASK;
    size_t at = custom_rule_index_lower_bound(
        sheet->custom_rule_index, count, base);
    return at < count
        && (sheet->custom_rule_index[at].key & ~STYLE_CUSTOM_KEY_GROUP_MASK)
               == base;
}

static bool style_node_has_element_child(const lxb_dom_node_t *node)
{
    for (const lxb_dom_node_t *child = node == NULL ? NULL : node->first_child;
         child != NULL; child = child->next) {
        if (child->type == LXB_DOM_NODE_TYPE_ELEMENT) return true;
    }
    return false;
}

static void custom_rule_spans(const Stylesheet *sheet, uint32_t hash,
                              const StyleMatchSubject *subject,
                              StyleShadowGroups *groups,
                              StyleCustomRuleSpans *spans)
{
    spans->begin[0] = 0;
    spans->stop_scoped = false;
    spans->count = 1;
    if (!sheet->custom_rule_index_ready) return;
    const StyleCustomRuleIndexEntry *entries = sheet->custom_rule_index;
    size_t count = sheet->custom_rule_index_count;
    uint32_t base = hash & ~STYLE_CUSTOM_KEY_GROUP_MASK;
    spans->begin[0] = custom_rule_index_lower_bound(entries, count, base);
    spans->key[0] = base;
    spans->stop_scoped = style_subject_outside_custom_scopes(sheet, subject);
    if (sheet->shadow_carrier_count == 0) return;
    /* Tree-group entries of this name's key range, if any, follow the
       ungrouped ones. */
    size_t grouped = custom_rule_index_lower_bound(entries, count, base + 1u);
    if (grouped == count
        || (entries[grouped].key & ~STYLE_CUSTOM_KEY_GROUP_MASK) != base)
        return;
    if (!groups->known) style_shadow_groups_find(sheet, groups);
    for (size_t i = 0; i < 3u; i++) {
        uint32_t group = groups->group[i];
        if (group == 0) continue;
        size_t begin = grouped + custom_rule_index_lower_bound(
            entries + grouped, count - grouped, base | group);
        if (begin == count || entries[begin].key != (base | group)) continue;
        spans->begin[spans->count] = begin;
        spans->key[spans->count] = base | group;
        spans->count++;
    }
}

/* The bound every span's scan stays below (see custom_rule_span_ends). */
static size_t custom_rule_span_limit(const Stylesheet *sheet)
{
    return sheet->custom_rule_index_ready ? sheet->custom_rule_index_count
                                          : sheet->custom_rule_count;
}

static bool custom_rule_span_ends(const Stylesheet *sheet,
                                  const StyleCustomRuleSpans *spans,
                                  unsigned span, size_t position)
{
    if (!sheet->custom_rule_index_ready) return false;
    const StyleCustomRuleIndexEntry *entry =
        &sheet->custom_rule_index[position];
    return entry->key != spans->key[span]
        || (span == 0 && spans->stop_scoped
            && (entry->index & STYLE_CUSTOM_INDEX_SCOPED) != 0);
}

/* The custom rule an index position (or, without the index, a custom
   rule position) names, and whether it carries a retained-gate key. */
static size_t custom_rule_at(const Stylesheet *sheet, size_t position,
                             bool *keyed)
{
    if (!sheet->custom_rule_index_ready) {
        if (keyed != NULL) *keyed = false;
        return position;
    }
    uint32_t entry = sheet->custom_rule_index[position].index;
    if (keyed != NULL) *keyed = (entry & STYLE_CUSTOM_INDEX_KEYED) != 0;
    return entry & ~STYLE_CUSTOM_INDEX_FLAGS;
}

static size_t variable_cache_home(const StyleVariableCache *cache,
                                  lxb_dom_node_t *node, uint32_t hash)
{
    uintptr_t node_bits = (uintptr_t) node;
    uint32_t mixed = hash ^ (uint32_t) node_bits;
#if UINTPTR_MAX > UINT32_MAX
    mixed ^= (uint32_t) (node_bits >> 32u);
#endif
    mixed ^= mixed >> 16u;
    mixed *= UINT32_C(0x7feb352d);
    mixed ^= mixed >> 15u;
    return (size_t) mixed & (cache->capacity - 1u);
}

/* An entry's name: inline, or a long one's spilled copy. */
static const char *variable_cache_entry_name(
    const StyleVariableCache *cache, const StyleVariableCacheEntry *entry)
{
    if (entry->name_length < sizeof(entry->name)) return entry->name;
    uint32_t offset;
    memcpy(&offset, entry->name, sizeof(offset));
    return cache->spill + offset;
}

static uint32_t variable_cache_spill(Stylesheet *sheet,
                                     StyleVariableCache *cache,
                                     const char *value, size_t length);

/* The spill offset of a copy of the long `name`, reusing a recent copy:
   one token is typically stored for many nodes. UINT32_MAX when it cannot
   be spilled. */
static uint32_t variable_cache_spill_name(Stylesheet *sheet,
                                          StyleVariableCache *cache,
                                          const char *name,
                                          size_t name_length)
{
    size_t slots = sizeof(cache->long_names) / sizeof(cache->long_names[0]);
    for (size_t i = 0; cache->spill != NULL && i < slots; i++) {
        if (cache->long_names[i].length == name_length
            && memcmp(cache->spill + cache->long_names[i].offset, name,
                      name_length) == 0)
            return cache->long_names[i].offset;
    }
    uint32_t offset = variable_cache_spill(sheet, cache, name, name_length);
    if (offset == UINT32_MAX) return offset;
    cache->long_names[cache->long_name_next].offset = offset;
    cache->long_names[cache->long_name_next].length = (uint16_t) name_length;
    cache->long_name_next = (uint8_t) ((cache->long_name_next + 1u) % slots);
    return offset;
}

#ifndef TILEFINCH_NO_TRACE
/* What the entry a lookup just returned says it depended on, for the
   checker (variable_cache_verify). */
static struct {
    uint64_t reads;
    bool consulted;
} variable_cache_served;
#endif

/* -1 means uncached, 0 is a cached miss, and 1 is a cached value. */
static int variable_cache_return_entry(Stylesheet *sheet,
                                       const StyleVariableCache *cache,
                                       const StyleVariableCacheEntry *entry,
                                       char *output, size_t output_size)
{
#ifndef TILEFINCH_NO_TRACE
    variable_cache_served.reads = entry->reads;
    variable_cache_served.consulted =
        (entry->occupied & VARIABLE_CACHE_SLOT_CONSULTED) != 0;
#endif
    sheet->variable_read_names |= entry->reads;
    if ((entry->occupied & VARIABLE_CACHE_SLOT_CONSULTED) != 0)
        sheet->container_consults++;
    sheet->variable_cache_hits++;
    TILEFINCH_WORK_ADD(style_variable_cache_hits, 1);
    if (sheet->resolve_scratch->variable_cache_lease != NULL)
        sheet->resolve_scratch->variable_cache_lease->hits++;
    if (entry->found == VARIABLE_CACHE_MISS) {
        sheet->variable_cache_negative_hits++;
        return 0;
    }
    if (entry->found == VARIABLE_CACHE_INLINE) {
        style_copy_text(output, output_size, entry->value.text);
        return 1;
    }
    /* A long value the caller cannot hold is resolved afresh, which
       reports the same overflow; never truncate it. */
    if (entry->value.spill.length >= output_size) return -1;
    memcpy(output, cache->spill + entry->value.spill.offset,
           entry->value.spill.length + 1u);
    return 1;
}

static int variable_cache_last_lookup(Stylesheet *sheet, lxb_dom_node_t *node,
                                      const char *name, size_t name_length,
                                      uint32_t hash, char *output,
                                      size_t output_size)
{
    StyleVariableCache *cache = sheet->resolve_scratch->variable_cache;
    if (cache == NULL) cache = variable_cache_from_lease(sheet);
    if (cache == NULL || node == NULL || cache->last_node != node
        || name_length > UINT16_MAX) return -1;
    for (size_t i = 0; i < cache->last_node_count; i++) {
        const StyleVariableCacheEntry *entry = &cache->last_entries[i];
        if (entry->hash != hash || entry->name_length != name_length
            || memcmp(variable_cache_entry_name(cache, entry), name,
                      name_length) != 0) continue;
        return variable_cache_return_entry(sheet, cache, entry,
                                           output, output_size);
    }
    return -1;
}

static void variable_cache_last_store(Stylesheet *sheet, lxb_dom_node_t *node,
                                      const char *name, size_t name_length,
                                      uint32_t hash, const char *value,
                                      bool consulted)
{
    StyleVariableCache *cache = sheet->resolve_scratch->variable_cache;
    if (cache == NULL || node == NULL || name_length > UINT16_MAX
        || sheet->variable_bound_cut) return;
    if (cache->last_node != node) {
        cache->last_node = node;
        cache->last_node_count = 0;
        cache->last_node_next = 0;
    }
    uint32_t name_spill = UINT32_MAX;
    if (name_length >= sizeof(cache->last_entries[0].name)) {
        name_spill = variable_cache_spill_name(sheet, cache, name,
                                               name_length);
        if (name_spill == UINT32_MAX) return;
    }
    size_t value_length = value == NULL ? 0 : strlen(value);
    uint32_t spill = UINT32_MAX;
    if (value_length >= sizeof(cache->last_entries[0].value.text)) {
        spill = variable_cache_spill(sheet, cache, value, value_length);
        if (spill == UINT32_MAX) return;
    }
    StyleVariableCacheEntry *target = NULL;
    for (size_t i = 0; i < cache->last_node_count; i++) {
        StyleVariableCacheEntry *entry = &cache->last_entries[i];
        if (entry->hash == hash && entry->name_length == name_length
            && memcmp(variable_cache_entry_name(cache, entry), name,
                      name_length) == 0) {
            target = entry;
            break;
        }
    }
    if (target == NULL) {
        if (cache->last_node_count < STYLE_VARIABLE_LAST_NODE_ENTRIES) {
            target = &cache->last_entries[cache->last_node_count++];
        } else {
            target = &cache->last_entries[cache->last_node_next];
            cache->last_node_next = (uint8_t) ((cache->last_node_next + 1u)
                                               % STYLE_VARIABLE_LAST_NODE_ENTRIES);
        }
    }
    cache->stored = true;
    *target = (StyleVariableCacheEntry) {
        .node = node,
        .hash = hash,
        .name_length = (uint16_t) name_length,
        .occupied = (uint8_t) (VARIABLE_CACHE_SLOT_USED
            | (consulted ? VARIABLE_CACHE_SLOT_CONSULTED : 0u)),
        .found = value == NULL ? VARIABLE_CACHE_MISS
            : spill != UINT32_MAX ? VARIABLE_CACHE_SPILLED
            : VARIABLE_CACHE_INLINE,
        .reads = sheet->variable_read_names
    };
    if (name_spill != UINT32_MAX) {
        memcpy(target->name, &name_spill, sizeof(name_spill));
    } else {
        memcpy(target->name, name, name_length);
        target->name[name_length] = '\0';
    }
    if (spill != UINT32_MAX) {
        target->value.spill.offset = spill;
        target->value.spill.length = (uint32_t) value_length;
    } else if (value != NULL) {
        memcpy(target->value.text, value, value_length + 1u);
    }
}

static int variable_cache_lookup(Stylesheet *sheet, lxb_dom_node_t *node,
                                 const char *name, size_t name_length,
                                 uint32_t hash, char *output,
                                 size_t output_size)
{
    StyleVariableCache *cache = sheet->resolve_scratch->variable_cache;
    if (cache == NULL) cache = variable_cache_from_lease(sheet);
    if (cache == NULL || name_length > UINT16_MAX) return -1;
    size_t home = variable_cache_home(cache, node, hash);
    for (size_t probe = 0; probe < STYLE_VARIABLE_CACHE_PROBES; probe++) {
        StyleVariableCacheEntry *entry =
            &cache->entries[(home + probe) & (cache->capacity - 1u)];
        if (!entry->occupied) break;
        if (entry->node != node || entry->hash != hash
            || entry->name_length != name_length
            || memcmp(variable_cache_entry_name(cache, entry), name,
                      name_length) != 0) continue;
        entry->stamp = ++cache->clock;
        return variable_cache_return_entry(sheet, cache, entry,
                                           output, output_size);
    }
    sheet->variable_cache_misses++;
    TILEFINCH_WORK_ADD(style_variable_cache_misses, 1);
    if (sheet->resolve_scratch->variable_cache_lease != NULL)
        sheet->resolve_scratch->variable_cache_lease->misses++;
    return -1;
}

/* False, with the note that the value only lacked room. */
static bool style_value_overflows(const Stylesheet *sheet)
{
    if (sheet != NULL && sheet->resolve_scratch != NULL)
        sheet->resolve_scratch->value_overflow = true;
    return false;
}

struct StyleLongValue {
    struct StyleLongValue *outer;
    char text[];
};

char *style_long_value(const Stylesheet *sheet, size_t size)
{
    struct StyleLongValue *value = sheet == NULL || sheet->budget == NULL
        ? NULL : budget_malloc(sheet->budget, sizeof(*value) + size);
    if (value == NULL) return NULL;
    value->outer = sheet->long_values;
    ((Stylesheet *) sheet)->long_values = value;
    return value->text;
}

void style_long_values_end(const Stylesheet *sheet,
                           struct StyleLongValue *mark)
{
    while (sheet != NULL && sheet->long_values != mark) {
        struct StyleLongValue *value = sheet->long_values;
        ((Stylesheet *) sheet)->long_values = value->outer;
        budget_free(sheet->budget, value);
    }
}

/* The next larger buffer for a value that did not fit *size bytes, or NULL
   when that is not what was wrong with it. */
static char *style_value_buffer_grow(const Stylesheet *sheet, size_t *size)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL
        || !sheet->resolve_scratch->value_overflow
        || *size >= STYLE_CUSTOM_VALUE_CAPACITY) return NULL;
    *size = *size < STYLE_CUSTOM_VALUE_CAPACITY / 8u
        ? *size * 8u : STYLE_CUSTOM_VALUE_CAPACITY;
    return style_long_value(sheet, *size);
}

char *style_resolve_text(const Stylesheet *sheet, const char *text,
                         size_t length, char *small)
{
    size_t size = STYLE_CUSTOM_RESOLVED_CAPACITY;
    while (small != NULL
           && !style_resolve_value(sheet, text, length, small, size, 0))
        small = style_value_buffer_grow(sheet, &size);
    return small;
}

char *style_retained_property_text(const Stylesheet *sheet,
                                   lxb_dom_node_t *node, const char *name,
                                   size_t name_length, char *small)
{
    size_t size = STYLE_CUSTOM_RESOLVED_CAPACITY;
    if (sheet != NULL && sheet->resolve_scratch != NULL)
        sheet->resolve_scratch->value_overflow = false;
    while (small != NULL
           && !style_retained_property_value(sheet, node, name, name_length,
                                             small, size))
        small = style_value_buffer_grow(sheet, &size);
    return small;
}

char *style_custom_property_text(const Stylesheet *sheet,
                                 lxb_dom_node_t *node, PseudoElement pseudo,
                                 const char *name, size_t name_length,
                                 char *small)
{
    size_t size = STYLE_CUSTOM_RESOLVED_CAPACITY;
    if (sheet != NULL && sheet->resolve_scratch != NULL)
        sheet->resolve_scratch->value_overflow = false;
    while (small != NULL
           && !style_custom_property_value(sheet, node, pseudo, name,
                                           name_length, small, size))
        small = style_value_buffer_grow(sheet, &size);
    return small;
}

/* Copies a long value into the cache's spill: its offset there, or
   UINT32_MAX when it is not cached (spill full or refused). */
static uint32_t variable_cache_spill(Stylesheet *sheet,
                                     StyleVariableCache *cache,
                                     const char *value, size_t length)
{
    if (cache->spill == NULL) {
        if (cache->spill_refused) return UINT32_MAX;
        cache->spill = budget_malloc_category(
            cache->budget, BUDGET_CATEGORY_LAYOUT,
            STYLE_VARIABLE_CACHE_SPILL_BYTES);
        if (cache->spill == NULL) {
            cache->spill_refused = true;
            return UINT32_MAX;
        }
        size_t bytes = variable_cache_footprint(cache);
        if (bytes > sheet->variable_cache_peak_bytes)
            sheet->variable_cache_peak_bytes = bytes;
    }
    if (length + 1u > STYLE_VARIABLE_CACHE_SPILL_BYTES - cache->spill_used)
        return UINT32_MAX;
    uint32_t offset = cache->spill_used;
    memcpy(cache->spill + offset, value, length + 1u);
    cache->spill_used += (uint32_t) (length + 1u);
    return offset;
}

/* Stores one lookup result for each of `nodes`. A long value is spilled
   once and shared by every entry: the spill is only ever emptied with the
   whole table. */
static void variable_cache_store_nodes(
    Stylesheet *sheet, lxb_dom_node_t *const *nodes, size_t node_count,
    const char *name, size_t name_length, uint32_t hash, const char *value,
    bool consulted)
{
    StyleVariableCache *cache = sheet->resolve_scratch->variable_cache;
    if (cache == NULL || node_count == 0 || name_length > UINT16_MAX
        || sheet->variable_bound_cut) return;
    uint32_t name_spill = UINT32_MAX;
    if (name_length >= sizeof(cache->entries[0].name)) {
        name_spill = variable_cache_spill_name(sheet, cache, name,
                                               name_length);
        if (name_spill == UINT32_MAX) return;
    }
    size_t value_length = value == NULL ? 0 : strlen(value);
    uint32_t spill = UINT32_MAX;
    if (value_length >= sizeof(cache->entries[0].value.text)) {
        spill = variable_cache_spill(sheet, cache, value, value_length);
        if (spill == UINT32_MAX) return;
    }
    /* Cache the nearest STORE_LIMIT - 1 nodes of the walk and its last one
       (next to the declaring or root node), so deep pass-through chains do
       not evict :root and shared ancestors from the bounded table. On the
       chatgpt.com replay 8 walks about 22% fewer ancestors than 3, and
       fewer than caching every node, whose evictions cost more lookups. */
    enum { STORE_LIMIT = 8 };
    lxb_dom_node_t *selected[STORE_LIMIT];
    size_t selected_count = 0;
    for (size_t i = 0; i < node_count && i < STORE_LIMIT - 1u; i++)
        selected[selected_count++] = nodes[i];
    if (node_count >= STORE_LIMIT)
        selected[selected_count++] = nodes[node_count - 1u];
    for (size_t i = 0; i < selected_count; i++) {
        size_t home = variable_cache_home(cache, selected[i], hash);
        StyleVariableCacheEntry *target = NULL;
        uint32_t oldest_age = 0;
        for (size_t probe = 0; probe < STYLE_VARIABLE_CACHE_PROBES; probe++) {
            StyleVariableCacheEntry *entry =
                &cache->entries[(home + probe) & (cache->capacity - 1u)];
            if (!entry->occupied
                || (entry->node == selected[i] && entry->hash == hash
                    && entry->name_length == name_length)) {
                target = entry;
                break;
            }
            uint32_t age = cache->clock - entry->stamp;
            if (target == NULL || age > oldest_age) {
                target = entry;
                oldest_age = age;
            }
        }
        if (target == NULL) continue;
        if (target->occupied && target->node != selected[i])
            sheet->variable_cache_evictions++;
        cache->stored = true;
        *target = (StyleVariableCacheEntry) {
            .node = selected[i],
            .hash = hash,
            .stamp = ++cache->clock,
            .name_length = (uint16_t) name_length,
            .occupied = (uint8_t) (VARIABLE_CACHE_SLOT_USED
                | (consulted ? VARIABLE_CACHE_SLOT_CONSULTED : 0u)),
            .found = value == NULL ? VARIABLE_CACHE_MISS
                : spill != UINT32_MAX ? VARIABLE_CACHE_SPILLED
                : VARIABLE_CACHE_INLINE,
            .reads = sheet->variable_read_names
        };
        if (name_spill != UINT32_MAX) {
            memcpy(target->name, &name_spill, sizeof(name_spill));
        } else {
            memcpy(target->name, name, name_length);
            target->name[name_length] = '\0';
        }
        if (spill != UINT32_MAX) {
            target->value.spill.offset = spill;
            target->value.spill.length = (uint32_t) value_length;
        } else if (value != NULL) {
            memcpy(target->value.text, value, value_length + 1u);
        }
    }
}

static bool retained_rule_fast_matches_mode(const Stylesheet *sheet,
                                            const StyleCustomRule *rule,
                                            const StyleMatchSubject *subject,
                                            bool probe_only);
static bool retained_rule_fast_matches(const Stylesheet *sheet,
                                       const StyleCustomRule *rule,
                                       const StyleMatchSubject *subject);

/* The custom rule for property `name` that wins on `node`: among rules for
   that name and pseudo-element whose container query and selector match,
   the latest in cascade order. `hash` is the name's custom_rule_name_hash
   and `subject` the node's prepared subject. `candidates`, when given,
   counts rules examined. The single scan behind variable, retained and
   presentation lookups. */
static bool style_var_hash_set_contains(const uint32_t *hashes, uint8_t count,
                                        uint32_t hash)
{
    for (uint8_t i = 0; i < count; i++) {
        if (hashes[i] == hash) return true;
    }
    return false;
}

void style_var_hash_set_add(uint32_t *hashes, uint8_t *count,
                                   uint8_t limit, bool *overflow,
                                   uint32_t hash)
{
    if (*overflow || style_var_hash_set_contains(hashes, *count, hash)) return;
    if (*count >= limit) {
        *overflow = true;
        return;
    }
    hashes[(*count)++] = hash;
}

bool style_value_collect_var_hashes(const char *value, size_t length,
                                           uint32_t *hashes, uint8_t *count,
                                           uint8_t limit, bool *overflow)
{
    bool found = false;
    if (value == NULL || length < 4u) return false;
    for (size_t at = 0; at + 4u <= length; at++) {
        if (((unsigned char) value[at] | 0x20u) != 'v'
            || ((unsigned char) value[at + 1u] | 0x20u) != 'a'
            || ((unsigned char) value[at + 2u] | 0x20u) != 'r'
            || value[at + 3u] != '(') {
            continue;
        }
        found = true;
        if (*overflow) return true;
        size_t start = at + 4u;
        while (start < length && isspace((unsigned char) value[start])) start++;
        if (start + 2u > length || value[start] != '-'
            || value[start + 1u] != '-') {
            *overflow = true;
            return true;
        }
        size_t end = start;
        while (end < length && value[end] != ',' && value[end] != ')'
               && !isspace((unsigned char) value[end])) {
            end++;
        }
        size_t name_len = end - start;
        if (name_len <= 2u || name_len >= STYLE_CUSTOM_NAME_CAPACITY) {
            *overflow = true;
            return true;
        }
        uint32_t hash = 0;
        if (memchr(value + start, '\\', name_len) != NULL) {
            char decoded[STYLE_CUSTOM_NAME_CAPACITY];
            if (!style_decode_custom_name(value + start, name_len, decoded)) {
                *overflow = true;
                return true;
            }
            hash = custom_rule_name_hash(decoded, strlen(decoded));
        } else {
            hash = custom_rule_name_hash(value + start, name_len);
        }
        style_var_hash_set_add(hashes, count, limit, overflow, hash);
        at = end > at ? end - 1u : at;
    }
    return found;
}

/* The sheet's image var() hash sets (see image_variable_hashes), allocated
   on first use; NULL, with image_variable_overflow set so every custom
   property counts, when that fails. */
uint32_t *stylesheet_image_variable_sets(Stylesheet *sheet)
{
    if (sheet->image_variable_hashes == NULL
        && !sheet->image_variable_overflow) {
        sheet->image_variable_hashes = budget_calloc(
            sheet->budget, STYLE_IMAGE_VARIABLE_HASH_LIMIT
                               + STYLE_IMAGE_VARIABLE_CLOSURE_LIMIT,
            sizeof(uint32_t));
        if (sheet->image_variable_hashes == NULL)
            sheet->image_variable_overflow = true;
    }
    return sheet->image_variable_overflow ? NULL
        : sheet->image_variable_hashes;
}

/* Whether a declaration block gives an image-bearing property a value
   containing var(). Property names are matched exactly (background-color
   is not image-bearing); a match errs toward "yes" and records referenced
   custom-property hashes into `sheet`. */
bool style_block_image_uses_variable(Stylesheet *sheet,
                                            const char *text, size_t length)
{
    static const char *const image_properties[] = {
        "background", "background-image", "mask", "mask-image",
        "-webkit-mask", "-webkit-mask-image", "list-style",
        "list-style-image", "border-image", "border-image-source",
        "content", "cursor"
    };
    bool found = false;
    for (size_t at = 0; at < length;) {
        size_t end = at;
        while (end < length && text[end] != ';' && text[end] != '}') end++;
        size_t colon = at;
        while (colon < end && text[colon] != ':') colon++;
        if (colon < end) {
            size_t name_start = at, name_end = colon;
            while (name_start < name_end
                   && (isspace((unsigned char) text[name_start])
                       || text[name_start] == '{'))
                name_start++;
            while (name_end > name_start
                   && isspace((unsigned char) text[name_end - 1u]))
                name_end--;
            bool image = false;
            for (size_t p = 0; !image && p < sizeof(image_properties)
                                               / sizeof(image_properties[0]);
                 p++) {
                size_t wanted = strlen(image_properties[p]);
                image = name_end - name_start == wanted
                    && strncasecmp(text + name_start, image_properties[p],
                                   wanted) == 0;
            }
            /* A scan already overflowed only reports whether var() occurs;
               the sets are allocated once it does. */
            uint32_t none = 0;
            uint8_t none_count = 0;
            bool presence_only = true;
            const char *value = text + colon + 1u;
            size_t value_length = end - (colon + 1u);
            if (image && style_value_collect_var_hashes(
                    value, value_length, &none, &none_count, 1u,
                    &presence_only)) {
                found = true;
                uint32_t *hashes = stylesheet_image_variable_sets(sheet);
                if (hashes != NULL)
                    (void) style_value_collect_var_hashes(
                        value, value_length, hashes,
                        &sheet->image_variable_count,
                        STYLE_IMAGE_VARIABLE_HASH_LIMIT,
                        &sheet->image_variable_overflow);
            }
        }
        at = end + 1u;
    }
    return found;
}

/* keyless_only (an indexed sheet only): the caller has proved that no
   rule with a retained-gate key can select the element, so only the
   others are matched. */
static const StyleCustomRule *custom_rule_winner_filtered_mode(
    const Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name, size_t name_length, uint32_t hash,
    const StyleMatchSubject *subject, size_t *candidates, bool keyless_only,
    bool probe_only)
{
    if (name_length >= STYLE_CUSTOM_NAME_CAPACITY) return NULL;
    /* The winner so far says `revert-layer`: only lower layers count. */
    const StyleCustomRule *below = NULL;
retry:;
    const StyleCustomRule *winner = NULL;
    StyleShadowGroups groups = {.node = node};
    StyleCustomRuleSpans spans;
    custom_rule_spans(sheet, hash, subject, &groups, &spans);
    size_t limit = custom_rule_span_limit(sheet);
    for (unsigned span = 0; span < spans.count; span++)
    for (size_t i = spans.begin[span]; i < limit; i++) {
        if (custom_rule_span_ends(sheet, &spans, span, i)) break;
        bool keyed = false;
        size_t rule_index = custom_rule_at(sheet, i, &keyed);
        if (keyless_only && keyed) continue;
        if (candidates != NULL) (*candidates)++;
        const StyleCustomRule *rule = &sheet->custom_rules[rule_index];
        if (rule->pseudo != (uint8_t) pseudo
            || rule->name_length != name_length
            || memcmp(rule->name, name, name_length) != 0) continue;
        if (winner != NULL && !custom_rule_later(sheet, node, rule, winner))
            continue;
        if (below != NULL
            && ((rule->layer == below->layer
                 && rule->important == below->important
                 && rule->origin == below->origin)
                || custom_rule_later(sheet, node, rule, below))) continue;
        if (rule->selector_length == 5u
            && memcmp(rule->selector, ":root", 5u) == 0
            && (node->parent == NULL
                || node->parent->type != LXB_DOM_NODE_TYPE_DOCUMENT))
            continue;
        if (!retained_rule_fast_matches_mode(sheet, rule, subject, probe_only)
            || !style_adopted_rule_in_scope(
                   sheet, rule->origin, rule->order >> 8, rule->selector,
                   rule->selector_length, node, subject)
            || !style_container_query_matches(
                sheet, rule->container_query, node, rule->pseudo)) continue;
        StyleAncestorBloomCache *bloom_cache =
            sheet->resolve_scratch == NULL
                ? NULL : sheet->resolve_scratch->ancestor_bloom_cache;
        StyleSelectorResultCacheEntry *memo = NULL;
        bool matched = false;
        bool memo_hit = false;
        if (bloom_cache != NULL && bloom_cache->results != NULL
            && rule_index <= UINT32_MAX) {
            uint32_t sel_hash = style_fnv1a(
                STYLE_FNV1A_SEED, rule->selector, rule->selector_length, false);
            size_t slot = (((uintptr_t) node >> 4) ^ (uintptr_t) sel_hash
                           ^ (uintptr_t) 0x5bd1e995u)
                & (STYLE_SELECTOR_RESULT_CACHE_CAPACITY - 1u);
            memo = &bloom_cache->results[slot];
            if (memo->node == node
                && memo->instruction == UINT16_MAX
                && memo->depth == UINT8_MAX
                && memo->rule_index < sheet->custom_rule_count) {
                const StyleCustomRule *cached =
                    &sheet->custom_rules[memo->rule_index];
                if (cached->selector == rule->selector
                    || (cached->selector_length == rule->selector_length
                        && memcmp(cached->selector, rule->selector,
                                  rule->selector_length) == 0)) {
                    matched = memo->matched;
                    memo_hit = true;
                }
            }
        }
        if (!memo_hit) {
            matched = style_selector_matches_profiled(
                sheet, node, rule->selector, rule->selector_length);
            if (memo != NULL && !sheet->selector_cooperate_cancelled) {
                memo->node = node;
                memo->rule_index = (uint32_t) rule_index;
                memo->instruction = UINT16_MAX;
                memo->depth = UINT8_MAX;
                memo->matched = matched;
            }
        }
        if (!matched) continue;
        winner = rule;
    }
    if (winner != NULL && strcasecmp(winner->value, "revert-layer") == 0) {
        below = winner;
        goto retry;
    }
    return winner;
}

static const StyleCustomRule *custom_rule_winner_filtered(
    const Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name, size_t name_length, uint32_t hash,
    const StyleMatchSubject *subject, size_t *candidates, bool keyless_only)
{
    return custom_rule_winner_filtered_mode(sheet, node, pseudo, name,
                                            name_length, hash, subject,
                                            candidates, keyless_only, false);
}

static const StyleCustomRule *custom_rule_winner(
    const Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name, size_t name_length, uint32_t hash,
    const StyleMatchSubject *subject, size_t *candidates)
{
    return custom_rule_winner_filtered_mode(sheet, node, pseudo, name,
                                            name_length, hash, subject,
                                            candidates, false, false);
}

/* The declared value of custom property `name` that wins on the element
   itself, as a span of stylesheet arena or style attribute text. */
static bool local_variable_value(
    Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement wanted_pseudo,
    const char *name, size_t name_length, uint32_t hash,
    bool has_custom_rules, bool probe_only,
    const char **value, size_t *value_length)
{
    const StyleCustomRule *winner = NULL;
    if (has_custom_rules) {
        StyleMatchSubject subject = {0};
        style_match_subject_prepare(node, &subject);
        size_t candidates = 0;
        winner = custom_rule_winner_filtered_mode(
            sheet, node, wanted_pseudo, name, name_length, hash, &subject,
            &candidates, false, probe_only);
        sheet->variable_rule_candidates += candidates;
    }

    bool inline_important = false;
    StyleCustomRule inline_rule = {0};
    bool inline_wins = false;
    bool inline_found = wanted_pseudo == PSEUDO_NONE
        && inline_variable_value(
            sheet, node, name, name_length, NULL,
            value, value_length, &inline_important, NULL);
    if (inline_found) {
        inline_rule.important = inline_important;
        inline_rule.origin = 0;
        inline_rule.layer = UINT_MAX;
        inline_rule.specificity = UINT_MAX;
        inline_rule.order = UINT_MAX;
        inline_wins = custom_rule_later(sheet, node, &inline_rule, winner);
    }
    if (inline_wins) return true;
    if (winner == NULL) return false;
    *value = winner->value;
    *value_length = strlen(winner->value);
    return true;
}

bool style_resolve_value(const Stylesheet *sheet, const char *text,
                         size_t length, char *output, size_t output_size,
                         unsigned depth);

/* A custom property's var() references take their values on the element
   that declares it, and descendants inherit that result (CSS Variables
   3.1); resolving at the use site would let a descendant's override leak
   in. A value that refers to nothing, or past the bounds, is invalid.

   The declarations being resolved are recorded so that a nested lookup of
   one of them is recognised as a reference cycle, which makes it invalid
   (CSS Variables 1, section 2.3). Merely letting the nesting bound stop a
   cycle re-resolved it at every level of both recursions, rescanning the
   inline style each time (a two-property cycle in style="" cost over a
   thousand lookups per use). Every declaration on the cycle is invalid
   even where the reference that closes it has a fallback. The record lives in the sheet's resolve
   scratch, beside resolution_node, so it is scoped exactly like the
   resolution itself (the former nesting counter was process-global). */
static bool variable_closes_cycle(StyleResolveScratch *scratch,
                                  const lxb_dom_node_t *node,
                                  PseudoElement pseudo,
                                  const char *name, size_t name_length)
{
    StyleVariableFrame *frame = scratch->variable_resolving;
    while (frame != NULL
           && (frame->node != node || frame->pseudo != pseudo
               || frame->name_length != name_length
               || memcmp(frame->name, name, name_length) != 0))
        frame = frame->outer;
    if (frame == NULL) return false;
    frame->cyclic = true;
    for (StyleVariableFrame *inner = scratch->variable_resolving;
         inner != frame; inner = inner->outer) inner->cyclic = true;
    return true;
}

/* The held style of `node`, a strict ancestor of a declaring element.
   Using one that consulted container geometry moves the counter. */
static const ComputedStyle *variable_font_chain_find(
    Stylesheet *sheet, const StyleVariableCache *cache,
    const lxb_dom_node_t *node)
{
    if (cache == NULL || cache->font_chain == NULL) return NULL;
    for (size_t i = 0; i < STYLE_FONT_CHAIN_ENTRIES; i++) {
        if (cache->font_chain[i].node != node) continue;
        if (cache->font_chain[i].consulted) sheet->container_consults++;
        return &cache->font_chain[i].style;
    }
    return NULL;
}

static void variable_font_chain_store(Stylesheet *sheet,
                                      StyleVariableCache *cache,
                                      const lxb_dom_node_t *node,
                                      const ComputedStyle *style,
                                      bool consulted)
{
    if (cache->font_chain == NULL) {
        if (cache->font_chain_refused) return;
        cache->font_chain = budget_calloc_category(
            cache->budget, BUDGET_CATEGORY_LAYOUT, STYLE_FONT_CHAIN_ENTRIES,
            sizeof(*cache->font_chain));
        if (cache->font_chain == NULL) {
            cache->font_chain_refused = true;
            return;
        }
        size_t bytes = variable_cache_footprint(cache);
        if (bytes > sheet->variable_cache_peak_bytes)
            sheet->variable_cache_peak_bytes = bytes;
    }
    /* A lease is emptied only when it stored something. */
    cache->stored = true;
    StyleFontChainEntry *entry = &cache->font_chain[cache->font_chain_next];
    cache->font_chain_next = (uint8_t) ((cache->font_chain_next + 1u)
                                        % STYLE_FONT_CHAIN_ENTRIES);
    entry->node = node;
    entry->style = *style;
    entry->consulted = consulted;
}

#ifndef TILEFINCH_NO_TRACE
/* The font chain's checker (cache_verify.h): `held`, the style kept for
   ancestors[at], against the chain resolved from its top. */
static void variable_font_chain_verify(Stylesheet *sheet,
                                       lxb_dom_node_t **ancestors, size_t at,
                                       size_t count,
                                       const ComputedStyle *held)
{
    const StyleFontChainEntry *entry = (const StyleFontChainEntry *)
        (const void *) ((const char *) held
                        - offsetof(StyleFontChainEntry, style));
    bool consulted = entry->consulted;
    ComputedStyle kept = *held;
    CacheVerifyFrame frame;
    if (!cache_verify_enter(sheet, &frame)) return;
    ComputedStyle fresh = {0};
    bool have = false;
    while (count > at) {
        fresh = style_for_node(sheet, ancestors[--count],
                               have ? &fresh : NULL);
        have = true;
    }
    cache_verify_leave(sheet, &frame);
    if (frame.unusable) {
        cache_verify_skipped(CACHE_VERIFY_FONT_CHAIN);
        return;
    }
    cache_verify_checked(CACHE_VERIFY_FONT_CHAIN);
    if (!cache_verify_styles_equal(&kept, &fresh)) {
        char fields[384];
        cache_verify_style_fields(&kept, &fresh, fields, sizeof(fields));
        cache_verify_mismatch(CACHE_VERIFY_FONT_CHAIN, ancestors[at],
                              "style", "%s", fields);
    }
    if (frame.consulted && !consulted)
        cache_verify_mismatch(CACHE_VERIFY_FONT_CHAIN, ancestors[at], "deps",
                              "container");
}
#endif

/* A registered length's font-relative value in pixels, rewritten in place.
   Apart from its caller, which recurses through chains of properties. */
static TILEFINCH_OUT_OF_LINE bool variable_settle_length(
    Stylesheet *sheet, lxb_dom_node_t *node, char *output, size_t output_size)
{
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    /* Registered lengths inherit computed pixels, not tokens that
       re-evaluate against each descendant's font. Keep this lookup
       marked resolving while obtaining the declaration's font, so
       a font/custom-property dependency cycle cannot recurse. */
    lxb_dom_node_t *ancestors[128];
    size_t count = 0;
    lxb_dom_node_t *ancestor = node;
    for (; ancestor != NULL && count < 128; ancestor = ancestor->parent)
        if (ancestor->type == LXB_DOM_NODE_TYPE_ELEMENT)
            ancestors[count++] = ancestor;
    if (ancestor == NULL) {
        ComputedStyle font = {0};
        bool have_font = false;
        /* Sibling components share their ancestors: hold those
           styles (never the declaring element's own, computed with
           this lookup marked resolving) for the cache's lifetime.
           A strict ancestor's cascade cannot reach the declaring
           element, but its var() work is bounded per outermost
           resolution and container state moves during layout, so
           only the outermost resolution of a sheet without
           container queries or units shares them. */
        StyleVariableCache *chain =
            scratch->variable_resolving->outer == NULL
            && !sheet->has_container_relative_units
            && !stylesheet_has_container_queries(sheet)
            ? scratch->variable_cache : NULL;
        const uint32_t consults = sheet->container_consults;
        for (size_t i = 1; chain != NULL && i < count; i++) {
            const ComputedStyle *held =
                variable_font_chain_find(sheet, chain, ancestors[i]);
            if (held == NULL) continue;
#ifndef TILEFINCH_NO_TRACE
            variable_font_chain_verify(sheet, ancestors, i, count,
                                       held);
#endif
            font = *held;
            have_font = true;
            count = i;
            break;
        }
        while (count != 0) {
            font = style_for_node(sheet, ancestors[--count],
                                  have_font ? &font : NULL);
            have_font = true;
            if (count != 0 && chain != NULL
                && !sheet->variable_bound_cut)
                variable_font_chain_store(
                    sheet, chain, ancestors[count], &font,
                    sheet->container_consults != consults);
        }
        scratch->value_overflow = false;
        StyleMathBasis basis = style_math_basis(sheet);
        basis.em = (computed_style_font_size_fixed(&font) + 32) / 64;
        basis.rem = (computed_style_root_font_size_fixed(&font) + 32) / 64;
        basis.ch = (basis.em + 1) / 2;
        double pixels = 0.0;
        if (style_math_length(sheet, output, strlen(output), &basis, &pixels,
                              NULL)) {
            int written = snprintf(output, output_size, "%.8gpx",
                                   round(pixels * 256.0) / 256.0);
            if (written < 0 || (size_t) written >= output_size) return false;
        }
    }
    return true;
}

/* Resolves the declared value (`value`, `value_length`) of `name` on the
   element that declares it into `output`. False only when the result does
   not fit `output_size` (value_overflow): a value is never truncated. */
static bool variable_resolve_at_declaration(
    Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name, size_t name_length, const char *value,
    size_t value_length, char *output, size_t output_size)
{
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    const StyleRegisteredProperty *property = stylesheet_registered_property(
        sheet, name, name_length, custom_rule_name_hash(name, name_length));
    bool typed_length = property != NULL && property->length_syntax;
    bool references = typed_length
        || style_find_var(value, value_length) != value + value_length
        || span_contains_text(value, value_length, "/*");
    if (references
        && scratch->variable_resolving_count
               >= STYLE_VARIABLE_RESOLVING_LIMIT) {
        sheet->variable_bound_cut = true;
#ifndef TILEFINCH_NO_TRACE
        cache_verify_note_bound();
#endif
    }
    if (references
        && scratch->variable_resolving_count
               < STYLE_VARIABLE_RESOLVING_LIMIT) {
        lxb_dom_node_t *saved_node = scratch->resolution_node;
        PseudoElement saved_pseudo = scratch->resolution_pseudo;
        scratch->resolution_node = node;
        scratch->resolution_pseudo = pseudo;
        StyleVariableFrame frame = {
            .outer = scratch->variable_resolving, .node = node, .name = name,
            .name_length = name_length, .pseudo = pseudo
        };
        scratch->variable_resolving = &frame;
        scratch->variable_resolving_count++;
        bool outer_missing = scratch->variable_missing;
        scratch->variable_missing = false;
        bool resolved = style_resolve_value(sheet, value, value_length,
                                            output, output_size, 0);
        if (frame.cyclic) resolved = false;
        scratch->variable_missing = outer_missing;
        if (resolved && typed_length && node != NULL
            && (style_value_relative_units(output, strlen(output))
                & (STYLE_UNITS_FONT | STYLE_UNITS_CH)) != 0)
            resolved = variable_settle_length(sheet, node, output,
                                              output_size);
        scratch->variable_resolving = frame.outer;
        scratch->variable_resolving_count--;
        scratch->resolution_node = saved_node;
        scratch->resolution_pseudo = saved_pseudo;
        if (resolved) return true;
        if (frame.cyclic) scratch->value_overflow = false;
        else if (scratch->value_overflow) return false;
        value = NULL;
    } else if (references) value = NULL;
    if (value == NULL) {
        /* A reference to nothing makes the property itself invalid (CSS
           Variables 1, section 3.1), which `initial` spells: var() then
           takes its own fallback. */
        value = "initial";
        value_length = 7;
    }
    if (value_length >= output_size)
        return style_shorten_image_urls(sheet, &value, &value_length, output,
                                        output_size)
            || style_value_overflows(sheet);
    memcpy(output, value, value_length);
    output[value_length] = '\0';
    return true;
}

uint64_t stylesheet_custom_property_name_bits(const char *name,
                                              size_t length)
{
    uint32_t hash = name == NULL ? STYLE_FNV1A_SEED
        : style_fnv1a(STYLE_FNV1A_SEED, name, length, true);
    return (UINT64_C(1) << (hash & 63u))
        | (UINT64_C(1) << ((hash >> 6) & 63u));
}

bool stylesheet_image_may_use_custom_property(const Stylesheet *sheet,
                                              const char *name,
                                              size_t length)
{
    if (sheet == NULL || !sheet->image_declarations_use_variables) return false;
    if (name == NULL || length <= 2u || sheet->image_variable_overflow)
        return true;
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    if (sheet->image_variable_hashes == NULL) return false;
    uint32_t *closure =
        mutable_sheet->image_variable_hashes + STYLE_IMAGE_VARIABLE_HASH_LIMIT;
    if (sheet->image_variable_closure_rules != sheet->custom_rule_count + 1u
        || sheet->image_variable_closure_seed_count
               != sheet->image_variable_count) {
        uint8_t count = sheet->image_variable_count;
        bool overflow = false;
        memcpy(closure, sheet->image_variable_hashes,
               (size_t) count * sizeof(uint32_t));
        for (unsigned hop = 0; hop < 4u && !overflow; hop++) {
            uint8_t before = count;
            for (size_t i = 0; i < sheet->custom_rule_count && !overflow; i++) {
                const StyleCustomRule *rule = &sheet->custom_rules[i];
                if (rule->name == NULL || rule->name_length <= 2u
                    || rule->name[0] != '-' || rule->name[1] != '-'
                    || rule->value == NULL
                    || strchr(rule->value, '(') == NULL) {
                    continue;
                }
                if (!style_var_hash_set_contains(
                        closure, count,
                        custom_rule_name_hash(rule->name, rule->name_length))) {
                    continue;
                }
                (void) style_value_collect_var_hashes(
                    rule->value, strlen(rule->value),
                    closure, &count,
                    STYLE_IMAGE_VARIABLE_CLOSURE_LIMIT, &overflow);
            }
            if (count == before) break;
            if (hop == 3u) overflow = true;
        }
        mutable_sheet->image_variable_closure_count = count;
        mutable_sheet->image_variable_closure_overflow = overflow;
        mutable_sheet->image_variable_closure_seed_count =
            sheet->image_variable_count;
        mutable_sheet->image_variable_closure_rules =
            sheet->custom_rule_count + 1u;
    }
    if (sheet->image_variable_closure_overflow) return true;
    uint32_t hash = custom_rule_name_hash(name, length);
    return style_var_hash_set_contains(closure,
                                       sheet->image_variable_closure_count,
                                       hash);
}

uint64_t stylesheet_inline_custom_property_bits(const char *text,
                                                size_t length)
{
    uint64_t bits = 0;
    for (size_t at = 0; text != NULL && at < length;) {
        at = skip_css_space_and_comments(text, length, at);
        if (at >= length) break;
        size_t end = find_declaration_end(text, length, at);
        size_t colon = at;
        while (colon < end && text[colon] != ':') colon++;
        if (colon < end) {
            const char *name = text + at;
            size_t name_length = colon - at;
            trim(&name, &name_length);
            char decoded[STYLE_CUSTOM_NAME_CAPACITY];
            if (style_decode_custom_name(name, name_length, decoded))
                bits |= stylesheet_custom_property_name_bits(decoded, strlen(decoded));
            else if (name_length > 2 && name[0] == '-' && name[1] == '-')
                bits |= stylesheet_custom_property_name_bits(name,
                                                             name_length);
        }
        at = end + (end < length);
    }
    return bits;
}

static bool lookup_variable_reading(const Stylesheet *sheet,
                                    const char *name, size_t name_length,
                                    char *output, size_t output_size);

/* Records the names one lookup reads, the transitive ones included, both
   for the caller's resolution and for the variable-cache entries it
   stores (see StyleVariableCacheEntry.reads).

   Each var() is expanded where it is used, so a chain of custom properties
   that each reference the next several times expands exponentially
   (eleven references per level fit in a custom value, so five levels are
   161,051 lookups). Without the layout variable cache, as for properties
   declared only in style="", a few hundred bytes stalled layout.
   One outermost resolution (style_resolve_value or lookup, with all the
   re-resolution nested in it) may therefore expand at most
   STYLE_VARIABLE_SUBSTITUTION_LIMIT references; past that they are
   treated as undefined. Real token chains use a few dozen. */
static bool lookup_variable(const Stylesheet *sheet, const char *name,
                            size_t name_length, char *output,
                            size_t output_size)
{
    if (sheet == NULL || output == NULL || output_size == 0) return false;
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    if (scratch->variable_work_nesting == 0) {
        scratch->variable_substitutions = 0;
        scratch->value_overflow = false;
    }
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    if (scratch->variable_substitutions >= STYLE_VARIABLE_SUBSTITUTION_LIMIT) {
        /* The enclosing lookup takes its fallback for this reference. */
        mutable_sheet->variable_bound_cut = true;
#ifndef TILEFINCH_NO_TRACE
        cache_verify_note_bound();
#endif
        return false;
    }
    scratch->variable_substitutions++;
    uint64_t outer = sheet->variable_read_names;
    /* A cut inside this lookup marks it and every lookup around it; one
       before it marks only those around. */
    bool outer_cut = sheet->variable_bound_cut;
    mutable_sheet->variable_bound_cut = false;
    mutable_sheet->variable_read_names =
        stylesheet_custom_property_name_bits(name, name_length);
    scratch->variable_work_nesting++;
    bool found = lookup_variable_reading(sheet, name, name_length, output,
                                         output_size);
    scratch->variable_work_nesting--;
    mutable_sheet->variable_read_names |= outer;
    if (outer_cut) mutable_sheet->variable_bound_cut = true;
    return found;
}

#ifndef TILEFINCH_NO_TRACE
/* The var() cache's checker (cache_verify.h), for the build table and the
   lease alike: the lookup of `name` as `node` (its `pseudo` box) sees it,
   which a cache entry just answered (`cached`: 0 not found, 1 `output`),
   run again with no cache where this one stands in the resolution. */
static void variable_cache_verify(Stylesheet *sheet, lxb_dom_node_t *node,
                                  PseudoElement pseudo, const char *name,
                                  size_t name_length, int cached,
                                  const char *output, size_t output_size)
{
    if (cached < 0) return;
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    CacheVerifyCache which = scratch->variable_cache_lease != NULL
        ? CACHE_VERIFY_VARIABLE_LEASE : CACHE_VERIFY_VARIABLES;
    uint64_t served_reads = variable_cache_served.reads;
    bool served_consulted = variable_cache_served.consulted;
    char fresh[1024];
    CacheVerifyFrame frame;
    if (!cache_verify_enter(sheet, &frame)) return;
    if (output_size > sizeof(fresh)) {
        cache_verify_leave(sheet, &frame);
        cache_verify_skipped(which);
        return;
    }
    lxb_dom_node_t *saved_node = scratch->resolution_node;
    PseudoElement saved_pseudo = scratch->resolution_pseudo;
    scratch->resolution_node = node;
    scratch->resolution_pseudo = pseudo;
    bool found = lookup_variable_reading(sheet, name, name_length, fresh,
                                         output_size);
    scratch->resolution_node = saved_node;
    scratch->resolution_pseudo = saved_pseudo;
    cache_verify_leave(sheet, &frame);
    if (frame.unusable) {
        cache_verify_skipped(which);
        return;
    }
    cache_verify_checked(which);
    if (found != (cached != 0)
        || (found && strcmp(fresh, output) != 0))
        cache_verify_mismatch(which, node, "value",
                              "%.*s pseudo=%d depth=%u kept=%.120s "
                              "fresh=%.120s",
                              (int) (name_length > 64 ? 64 : name_length),
                              name, (int) pseudo,
                              scratch->variable_resolving_count,
                              cached != 0 ? output : "(none)",
                              found ? fresh : "(none)");
    if (frame.consulted && !served_consulted)
        cache_verify_mismatch(which, node, "deps", "%.*s container",
                              (int) (name_length > 64 ? 64 : name_length),
                              name);
    if ((frame.read_names & ~served_reads) != 0)
        cache_verify_mismatch(which, node, "deps",
                              "%.*s reads kept=%016llx fresh=%016llx",
                              (int) (name_length > 64 ? 64 : name_length),
                              name, (unsigned long long) served_reads,
                              (unsigned long long) frame.read_names);
}
#endif

/* Whether a declared value stands for the parent's; the CSS-wide keywords
   that stand for the initial value become `initial`. */
/* Whether a declared value, resolved into `value`, is no length though the
   property is registered as one: it then counts as `unset`. */
static TILEFINCH_OUT_OF_LINE bool registered_length_refused(
    const Stylesheet *sheet, const StyleRegisteredProperty *property,
    const char *value)
{
    if (property == NULL || !property->length_syntax) return false;
    const char *text = value;
    size_t length = strlen(value);
    trim(&text, &length);
    bool percent;
    return !style_reset_keyword(text, length)
        && !span_case_equal(text, length, "inherit")
        && style_parse_length(sheet, text, length, INT_MIN, &percent)
               == INT_MIN;
}

static bool variable_inherits_keyword(const char **value, size_t *length,
                                      bool inherits)
{
    const char *text = *value;
    size_t span = *length;
    trim(&text, &span);
    if (span < 5 || span > 12) return false;
    if (span_case_equal(text, span, "inherit")) return true;
    if (!span_case_equal(text, span, "unset")
        && !span_case_equal(text, span, "revert")
        && !span_case_equal(text, span, "revert-layer")) return false;
    *value = "initial";
    *length = 7;
    return inherits;
}

static bool lookup_variable_reading(const Stylesheet *sheet,
                                    const char *name, size_t name_length,
                                    char *output, size_t output_size)
{
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    mutable_sheet->variable_lookup_calls++;
    TILEFINCH_WORK_ADD(style_variable_lookups, 1);
    /* Every value this lookup stores depends on what it consulted. */
    const uint32_t consults = sheet->container_consults;
    lxb_dom_node_t *resolution_node = sheet->resolve_scratch->resolution_node;
    uint32_t hash = custom_rule_name_hash(name, name_length);
    PseudoElement resolution_pseudo =
        sheet->resolve_scratch->resolution_pseudo;
    if (variable_closes_cycle(sheet->resolve_scratch, resolution_node,
                              resolution_pseudo, name, name_length))
        return false;
    /* The bounded cache is otherwise keyed by node and property name. Salt
       pseudo lookups so an originating element and its generated boxes
       cannot reuse one another's winning custom property. */
    uint32_t cache_hash = hash
        ^ ((uint32_t) resolution_pseudo * UINT32_C(0x9e3779b9));
    bool leaf_node = resolution_node != NULL
        && !style_node_has_element_child(resolution_node);
    int cached = variable_cache_last_lookup(
        mutable_sheet, resolution_node, name, name_length, cache_hash, output,
        output_size);
#ifndef TILEFINCH_NO_TRACE
    variable_cache_verify(mutable_sheet, resolution_node, resolution_pseudo,
                          name, name_length, cached, output, output_size);
#endif
    if (cached >= 0) return cached != 0;
    if (resolution_pseudo == PSEUDO_NONE && !leaf_node) {
        cached = variable_cache_lookup(
            mutable_sheet, resolution_node, name, name_length, cache_hash,
            output, output_size);
#ifndef TILEFINCH_NO_TRACE
        variable_cache_verify(mutable_sheet, resolution_node,
                              resolution_pseudo, name, name_length, cached,
                              output, output_size);
#endif
        if (cached >= 0) return cached != 0;
    }

    /* Generated boxes cascade their own declarations before inheriting the
       originating element's ordinary environment. Keep that distinct cache
       key, but do not repeat the ancestor walk when the pseudo has no local
       winner. A winner whose value does not fit `output` is not found and
       not cached (another caller's buffer may hold it). */
    const char *declared = NULL;
    size_t declared_length = 0;
    bool has_custom_rules = custom_rule_index_has_hash(sheet, hash);
    /* An @property registration decides inheritance and what an element
       no declaration reaches sees. */
    const StyleRegisteredProperty *registered =
        sheet->registered_property_count == 0 ? NULL
        : stylesheet_registered_property(sheet, name, name_length, hash);
    bool inherits = registered == NULL || registered->inherits;
    if (resolution_pseudo != PSEUDO_NONE
        && local_variable_value(
            mutable_sheet, resolution_node, resolution_pseudo,
            name, name_length, hash, has_custom_rules, false,
            &declared, &declared_length)
        && !variable_inherits_keyword(&declared, &declared_length, true)) {
        if (!variable_resolve_at_declaration(
                mutable_sheet, resolution_node, resolution_pseudo,
                name, name_length, declared, declared_length,
                output, output_size)) return false;
        bool refused = registered_length_refused(sheet, registered, output);
        if (!refused || !inherits) {
            if (refused) snprintf(output, output_size, "initial");
            registered_initial_keyword(registered, output, output_size);
            variable_cache_last_store(
                mutable_sheet, resolution_node, name, name_length,
                cache_hash, output, sheet->container_consults != consults);
            return true;
        }
    }

    enum { CACHED_DESCENDANT_LIMIT = 64 };
    lxb_dom_node_t *uncached_nodes[CACHED_DESCENDANT_LIMIT];
    size_t uncached_count = 0;
    /* A generated box of a non-inheriting property sees only its own
       declarations; an element, only its own. */
    bool ascend = inherits;
    for (lxb_dom_node_t *node = inherits || resolution_pseudo == PSEUDO_NONE
             ? resolution_node : NULL;
         node != NULL; node = ascend ? node->parent : NULL) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        /* The ordinary-element lookup at the function entrance already
           established this first miss. Do not probe and count it twice. */
        int inherited = -1;
        if (node == resolution_node && resolution_pseudo != PSEUDO_NONE) {
            inherited = variable_cache_last_lookup(
                mutable_sheet, node, name, name_length, hash,
                output, output_size);
            if (inherited < 0 && !leaf_node) {
                inherited = variable_cache_lookup(
                    mutable_sheet, node, name, name_length, hash,
                    output, output_size);
            }
        } else if (node != resolution_node) {
            inherited = variable_cache_lookup(
                mutable_sheet, node, name, name_length, hash,
                output, output_size);
        }
        if (inherited >= 0) {
#ifndef TILEFINCH_NO_TRACE
            variable_cache_verify(mutable_sheet, node, PSEUDO_NONE, name,
                                  name_length, inherited, output,
                                  output_size);
#endif
            const char *value = inherited != 0 ? output : NULL;
            bool consulted = sheet->container_consults != consults;
            variable_cache_store_nodes(
                mutable_sheet, uncached_nodes, uncached_count,
                name, name_length, hash, value, consulted);
            if (leaf_node || resolution_pseudo != PSEUDO_NONE) {
                variable_cache_last_store(
                    mutable_sheet, resolution_node, name, name_length,
                    cache_hash, value, consulted);
            }
            return inherited != 0;
        }
        if ((node != resolution_node || !leaf_node)
            && uncached_count < CACHED_DESCENDANT_LIMIT) {
            uncached_nodes[uncached_count++] = node;
        }
        bool local = local_variable_value(
            mutable_sheet, node, PSEUDO_NONE, name, name_length,
            hash, has_custom_rules, false, &declared, &declared_length);
        ascend = inherits;
        if (local && variable_inherits_keyword(&declared, &declared_length,
                                               inherits)) {
            ascend = true;
            local = false;
        }
        if (local) {
            if (!variable_resolve_at_declaration(
                    mutable_sheet, node, PSEUDO_NONE, name, name_length,
                    declared, declared_length, output, output_size))
                return false;
            if (registered_length_refused(sheet, registered, output)) {
                if (inherits) continue;
                snprintf(output, output_size, "initial");
            }
            registered_initial_keyword(registered, output, output_size);
            bool consulted = sheet->container_consults != consults;
            variable_cache_store_nodes(
                mutable_sheet, uncached_nodes, uncached_count,
                name, name_length, hash, output, consulted);
            if (leaf_node || resolution_pseudo != PSEUDO_NONE) {
                variable_cache_last_store(
                    mutable_sheet, resolution_node, name, name_length,
                    cache_hash, output, consulted);
            }
            return true;
        }
    }
    const char *global_value = NULL;
    for (size_t i = inherits || resolution_node == NULL
                        ? sheet->variable_count : 0;
         i != 0; i--) {
        const StyleVariable *variable = &sheet->variables[i - 1];
        if (variable->name_length == name_length
            && memcmp(variable->name, name, name_length) == 0) {
            if (variable->value_length >= output_size)
                return style_value_overflows(sheet);
            memcpy(output, variable->value, variable->value_length + 1u);
            registered_initial_keyword(registered, output, output_size);
            global_value = output;
            break;
        }
    }
    if (global_value == NULL && registered != NULL
        && registered->initial_value != NULL) {
        if (!registered_initial_value(registered, output, output_size))
            return false;
        global_value = output;
    }
    bool consulted = sheet->container_consults != consults;
    variable_cache_store_nodes(
        mutable_sheet, uncached_nodes, uncached_count,
        name, name_length, hash, global_value, consulted);
    if (leaf_node || resolution_pseudo != PSEUDO_NONE) {
        variable_cache_last_store(
            mutable_sheet, resolution_node, name, name_length,
            cache_hash, global_value, consulted);
    }
    return global_value != NULL;
}

static bool style_custom_property_value_scoped(
    const Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name, size_t name_length, char *output, size_t output_size);

bool style_custom_property_value(
    const Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name, size_t name_length, char *output, size_t output_size)
{
    style_class_tokens_scope_begin(sheet);
    bool found = style_custom_property_value_scoped(
        sheet, node, pseudo, name, name_length, output, output_size);
    style_class_tokens_scope_end(sheet);
    return found;
}

static bool style_custom_property_value_scoped(
    const Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name, size_t name_length, char *output, size_t output_size)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL || node == NULL
        || name == NULL || name_length < 3 || name[0] != '-'
        || name[1] != '-' || output == NULL || output_size == 0) {
        return false;
    }
    style_relative_selector_cache_begin((Stylesheet *) sheet);
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    lxb_dom_node_t *saved_node = scratch->resolution_node;
    PseudoElement saved_pseudo = scratch->resolution_pseudo;
    scratch->resolution_node = node;
    scratch->resolution_pseudo = pseudo;
    /* The value its declaration resolves to; `initial` spells the
       guaranteed-invalid value, which reads as nothing. */
    bool found = lookup_variable(sheet, name, name_length, output,
                                 output_size)
        && !span_case_equal(output, strlen(output), "initial");
    if (!found) output[0] = '\0';
    scratch->resolution_node = saved_node;
    scratch->resolution_pseudo = saved_pseudo;
    style_relative_selector_cache_end((Stylesheet *) sheet);
    return found;
}

bool style_resolve_value_on_node(
    const Stylesheet *sheet, lxb_dom_node_t *node, const char *text,
    size_t length, char *output, size_t output_size)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL || node == NULL
        || text == NULL || output == NULL || output_size == 0) {
        return false;
    }
    style_class_tokens_scope_begin(sheet);
    style_relative_selector_cache_begin((Stylesheet *) sheet);
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    lxb_dom_node_t *saved_node = scratch->resolution_node;
    PseudoElement saved_pseudo = scratch->resolution_pseudo;
    scratch->resolution_node = node;
    scratch->resolution_pseudo = PSEUDO_NONE;
    bool found = style_resolve_value(
        sheet, text, length, output, output_size, 0);
    if (!found) output[0] = '\0';
    scratch->resolution_node = saved_node;
    scratch->resolution_pseudo = saved_pseudo;
    style_relative_selector_cache_end((Stylesheet *) sheet);
    style_class_tokens_scope_end(sheet);
    return found;
}

/* Whether two values hold the same text between the white space around. */
static bool custom_values_equal(const char *left, const char *right)
{
    size_t length = strlen(left), other = strlen(right);
    trim(&left, &length);
    trim(&right, &other);
    return length == other && memcmp(left, right, length) == 0;
}

/* Each style() condition may ask for a property that another one's rule
   sets, one element further up. */
#define STYLE_QUERY_NESTING_LIMIT 4u

__attribute__((noinline)) bool style_custom_property_test(
    const Stylesheet *sheet, lxb_dom_node_t *node, const char *name,
    size_t name_length, const char *value, size_t value_length)
{
    char actual[STYLE_CUSTOM_RESOLVED_CAPACITY];
    char wanted[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (sheet == NULL || sheet->resolve_scratch == NULL) return false;
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    if (scratch->style_query_nesting >= STYLE_QUERY_NESTING_LIMIT) {
        ((Stylesheet *) sheet)->variable_bound_cut = true;
#ifndef TILEFINCH_NO_TRACE
        cache_verify_note_bound();
#endif
        return false;
    }
    scratch->style_query_nesting++;
    bool set = style_custom_property_value(sheet, node, PSEUDO_NONE, name,
                                           name_length, actual,
                                           sizeof(actual));
    const StyleRegisteredProperty *registered =
        sheet->registered_property_count == 0 ? NULL
        : stylesheet_registered_property(
              sheet, name, name_length,
              custom_rule_name_hash(name, name_length));
    /* The guaranteed-invalid value is `initial` when unregistered. */
    bool initial = value == NULL
        || span_case_equal(value, value_length, "initial");
    bool equal = false;
    if (initial && (registered == NULL || registered->initial_value == NULL))
        equal = !set;
    else if (set)
        equal = (initial ? registered_initial_value(registered, wanted,
                                                    sizeof(wanted))
                 : style_resolve_value_on_node(sheet, node, value,
                                               value_length, wanted,
                                               sizeof(wanted)))
            && (custom_values_equal(actual, wanted)
                || (registered != NULL
                    && style_normalize_value(wanted, strlen(wanted), false,
                                             actual + strlen(actual) + 1u,
                                             sizeof(actual) - strlen(actual)
                                                 - 1u) != 0
                    && custom_values_equal(actual,
                                           actual + strlen(actual) + 1u)));
    scratch->style_query_nesting--;
    return equal != (value == NULL);
}

static bool style_retained_property_value_scoped(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *name, size_t name_length, char *output, size_t output_size,
    bool *shorthand);

static __attribute__((noinline)) void style_normalize_in_place(
    const Stylesheet *sheet, char *value, bool keep_case, size_t capacity)
{
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    struct StyleLongValue *mark = sheet->long_values;
    char *normal = capacity > sizeof(small)
        ? style_long_value(sheet, capacity) : small;
    size_t length = normal == NULL ? 0 : style_normalize_value(
        value, strlen(value), keep_case, normal, capacity);
    if (length != 0) memcpy(value, normal, length + 1u);
    style_long_values_end(sheet, mark);
}

/* Resolved once per retained property of every element: each candidate
   rule's class key is tested against the element's tokenized class list. */
bool style_retained_property_value(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *name, size_t name_length, char *output, size_t output_size)
{
    style_class_tokens_scope_begin(sheet);
    bool shorthand = false;
    bool found = style_retained_property_value_scoped(
        sheet, node, name, name_length, output, output_size, &shorthand);
    /* The anchor-positioning properties are not inherited. `inherit`
       takes the parent element's value; the other CSS-wide keywords give
       the initial value, which is answered as no declaration (every
       consumer's default). A value that held var() at parse time is
       validated once substituted: invalid at computed-value time, it is
       unset, so also initial. */
    int anchor_row = found ? style_sparse_anchor_row(name, name_length) : -1;
    int try_part = anchor_row >= 0
        ? style_position_try_longhand(name, name_length) : 0;
    while (anchor_row >= 0) {
        const char *value = output;
        size_t value_length = strlen(output);
        trim(&value, &value_length);
        if (!span_case_equal(value, value_length, "inherit")) {
            /* A value declared with the position-try shorthand is checked
               as the shorthand, and the longhand takes its part; one
               declared with the longhand is checked as the longhand. */
            found = !style_sparse_initial_keyword(value, value_length)
                && (shorthand
                    ? style_position_try_part(output, output_size, try_part)
                    : style_supports_retained_layout_value(
                          NULL, (size_t) anchor_row, value, value_length));
            break;
        }
        node = node->parent;
        found = node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && style_retained_property_value_scoped(
                   sheet, node, name, name_length, output, output_size,
                   &shorthand);
        if (!found) break;
    }
    /* `unset`, or a var() that leaves nothing, is as good as no
       declaration for a property that is not custom. */
    if (found && !(name_length > 2 && name[0] == '-' && name[1] == '-')) {
        const char *value = output;
        size_t value_length = strlen(output);
        trim(&value, &value_length);
        found = value_length != 0
            && !span_case_equal(value, value_length, "unset");
    }
    if (!found && anchor_row >= 0) output[0] = '\0';
    style_class_tokens_scope_end(sheet);
    if (found && !(name_length > 2 && name[0] == '-' && name[1] == '-')
        && style_value_is_odd(output, strlen(output), true))
        style_normalize_in_place(sheet, output, true, output_size);
    return found;
}

/* *shorthand: the winning declaration was the position-try shorthand,
   retained or written under this longhand's name. */
static bool style_retained_property_value_scoped(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *name, size_t name_length, char *output, size_t output_size,
    bool *shorthand)
{
    *shorthand = false;
    if (sheet == NULL || sheet->resolve_scratch == NULL || node == NULL
        || name == NULL || name_length == 0
        || name_length >= STYLE_CUSTOM_NAME_CAPACITY
        || output == NULL || output_size == 0) {
        return false;
    }
    stylesheet_prepare_rule_index((Stylesheet *) sheet);
    style_relative_selector_cache_begin((Stylesheet *) sheet);
    uint32_t hash = custom_rule_name_hash(name, name_length);
    bool custom_property = name_length > 2 && name[0] == '-'
        && name[1] == '-';
    /* Inside style_retained_gate_begin/end for this element, its gate mask
       says whether a keyed rule of the property can select it; when none
       can, only the keyless rules are matched, and with no keyless rule
       either only the style attribute is left to read. The index must
       still hold every rule the gate was built from. */
    const StyleRetainedGate *gate = &sheet->resolve_scratch->retained_gate;
    uint64_t gate_bit = UINT64_C(1) << (hash & 63u);
    bool gated = !custom_property && gate->node == node
        && sheet->retained_gate != NULL && sheet->custom_rule_index_ready
        && sheet->custom_rule_index_count == sheet->custom_rule_count
        && gate->generation == sheet->retained_gate_generation;
    bool keyed_possible = !gated || (gate->mask & gate_bit) != 0;
    bool keyless_possible = !gated
        || (sheet->retained_gate_keyless & gate_bit) != 0;
    const StyleCustomRule *winner = NULL;
    if (keyed_possible || keyless_possible) {
        StyleMatchSubject subject = {0};
        style_match_subject_prepare(node, &subject);
        winner = custom_rule_winner_filtered(
            sheet, node, PSEUDO_NONE, name, name_length, hash, &subject,
            NULL, !keyed_possible);
    }
    if (!custom_property)
        STYLE_DIAGNOSTIC_COUNT((Stylesheet *) sheet, retained_lookup_calls);
    if (!keyed_possible)
        STYLE_DIAGNOSTIC_COUNT((Stylesheet *) sheet, retained_gate_skips);
    const char *value = winner == NULL ? NULL : winner->value;
    if (value != NULL && value[0] == STYLE_POSITION_TRY_SHORTHAND_MARK
        && style_position_try_longhand(name, name_length) != 0) {
        *shorthand = true;
        value++;
    }
    size_t value_length = value == NULL ? 0 : strlen(value);
    const char *inline_value = NULL;
    size_t inline_length = 0;
    bool inline_important = false;
    bool inline_alias = false;
    /* Sheet rules retain a vendor alias under the standard name; a style
       attribute keeps the spelling it was written with. */
    if (inline_variable_value(
            sheet, node, name, name_length,
            custom_property ? NULL
                            : style_sparse_property_alias(name, name_length),
            &inline_value, &inline_length, &inline_important,
            &inline_alias)) {
        StyleCustomRule inline_rule = {
            .important = inline_important,
            .origin = 0,
            .layer = UINT_MAX,
            .specificity = UINT_MAX,
            .order = UINT_MAX
        };
        if (custom_rule_later(sheet, node, &inline_rule, winner)) {
            value = inline_value;
            value_length = inline_length;
            *shorthand = inline_alias
                && style_position_try_longhand(name, name_length) != 0;
        }
    }
    if (value == NULL) {
        output[0] = '\0';
        style_relative_selector_cache_end((Stylesheet *) sheet);
        return false;
    }

    StyleResolveScratch *scratch = sheet->resolve_scratch;
    lxb_dom_node_t *saved_node = scratch->resolution_node;
    PseudoElement saved_pseudo = scratch->resolution_pseudo;
    scratch->resolution_node = node;
    scratch->resolution_pseudo = PSEUDO_NONE;
    bool found = style_resolve_value(
        sheet, value, value_length, output, output_size, 0);
    scratch->resolution_node = saved_node;
    scratch->resolution_pseudo = saved_pseudo;
    if (!found) output[0] = '\0';
    style_relative_selector_cache_end((Stylesheet *) sheet);
    return found;
}

/* Only queried when the inline family won the cascade. The longhand and
   shorthand compete in declaration order, including !important. */
bool style_inline_font_family(const Stylesheet *sheet, lxb_dom_node_t *node,
                              char *output, size_t capacity)
{
    const char *value = NULL;
    size_t length = 0;
    bool shorthand = false;
    if (sheet == NULL || sheet->resolve_scratch == NULL
        || !inline_variable_value(sheet, node, "font-family", 11, "font",
                                  &value,
                                  &length, NULL, &shorthand)) return false;
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    lxb_dom_node_t *saved = scratch->resolution_node;
    PseudoElement pseudo = scratch->resolution_pseudo;
    scratch->resolution_node = node;
    scratch->resolution_pseudo = PSEUDO_NONE;
    bool ok = style_resolve_value(sheet, value, length, output, capacity, 0);
    scratch->resolution_node = saved;
    scratch->resolution_pseudo = pseudo;
    if (!ok) return false;
    if (shorthand) {
        ComputedStyle font;
        const char *family;
        if (!style_parse_resolved_font(sheet, output, &font, &family))
            return false;
        size_t size = strlen(family);
        if (size >= capacity) return false;
        memmove(output, family, size + 1);
    }
    return strcasecmp(output, "initial") != 0;
}

/* The same for a generated box, which only sheet rules can style. */
bool style_retained_pseudo_property_value(
    const Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name, size_t name_length, char *output, size_t output_size)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL || node == NULL)
        return false;
    stylesheet_prepare_rule_index((Stylesheet *) sheet);
    style_class_tokens_scope_begin(sheet);
    style_relative_selector_cache_begin((Stylesheet *) sheet);
    StyleMatchSubject subject = {0};
    style_match_subject_prepare(node, &subject);
    const StyleCustomRule *winner = custom_rule_winner_filtered(
        sheet, node, pseudo, name, name_length,
        custom_rule_name_hash(name, name_length), &subject, NULL, false);
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    lxb_dom_node_t *saved_node = scratch->resolution_node;
    PseudoElement saved_pseudo = scratch->resolution_pseudo;
    scratch->resolution_node = node;
    scratch->resolution_pseudo = pseudo;
    bool found = winner != NULL && style_resolve_value(
        sheet, winner->value, strlen(winner->value), output, output_size, 0);
    scratch->resolution_node = saved_node;
    scratch->resolution_pseudo = saved_pseudo;
    style_relative_selector_cache_end((Stylesheet *) sheet);
    style_class_tokens_scope_end(sheet);
    return found;
}

typedef struct {
    const StyleCustomRule *rule;
    StyleCustomRule inline_rule;
    char inline_value[STYLE_RETAINED_VALUE_CAPACITY];
} RetainedRuleWinner;

static bool selector_fast_key_matches_mode(
    const Stylesheet *sheet, const char *selector, size_t selector_length,
    uint8_t suffix_bytes, uint8_t key_length,
    const StyleMatchSubject *subject, bool probe_only)
{
    if (selector == NULL || subject == NULL || suffix_bytes == UINT8_MAX
        || key_length == 0) return true;
    if (suffix_bytes > selector_length
        || key_length > selector_length - suffix_bytes)
        return true;
    size_t offset = selector_length - suffix_bytes - key_length;
    const char *key = selector + offset;
    char marker = offset == 0 ? '\0' : selector[offset - 1u];
    return style_subject_key_matches_mode(sheet, subject,
        marker == '#' ? SELECTOR_ID
            : marker == '.' ? SELECTOR_CLASS : SELECTOR_TAG,
        key, key_length, probe_only);
}

bool style_selector_fast_key_matches(
    const Stylesheet *sheet, const char *selector, size_t selector_length,
    uint8_t suffix_bytes, uint8_t key_length,
    const StyleMatchSubject *subject)
{
    return selector_fast_key_matches_mode(sheet, selector, selector_length,
                                          suffix_bytes, key_length, subject,
                                          false);
}

static bool retained_rule_fast_matches_mode(const Stylesheet *sheet,
                                            const StyleCustomRule *rule,
                                            const StyleMatchSubject *subject,
                                            bool probe_only)
{
    return rule == NULL || selector_fast_key_matches_mode(
        sheet, rule->selector, rule->selector_length,
        rule->fast_key_suffix_bytes, rule->fast_key_length, subject,
        probe_only);
}

static bool retained_rule_fast_matches(const Stylesheet *sheet,
                                       const StyleCustomRule *rule,
                                       const StyleMatchSubject *subject)
{
    return retained_rule_fast_matches_mode(sheet, rule, subject, false);
}

bool style_custom_rules_may_select_node(const Stylesheet *sheet,
    const uint32_t *rules, size_t count, lxb_dom_node_t *node)
{
    StyleMatchSubject subject = {0};
    style_match_subject_prepare(node, &subject);
    for (size_t i = 0; i < count; i++)
        if (rules[i] >= sheet->custom_rule_count
            || retained_rule_fast_matches(sheet, &sheet->custom_rules[rules[i]],
                                           &subject)) return true;
    return false;
}

static void retained_rule_winner(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *name, size_t name_length, RetainedRuleWinner *output)
{
    memset(output, 0, sizeof(*output));
    StyleMatchSubject subject = {0};
    style_match_subject_prepare(node, &subject);
    uint32_t hash = custom_rule_name_hash(name, name_length);
    output->rule = custom_rule_winner(
        sheet, node, PSEUDO_NONE, name, name_length, hash, &subject, NULL);
    unsigned declaration_order = 0;
    for (unsigned pass = 0; pass < 2; pass++) {
    size_t length = 0;
    const char *text = element_declarations(sheet, node, pass, &length);
    for (size_t at = 0; text != NULL && at < length; declaration_order++) {
        at = skip_css_space_and_comments(text, length, at);
        if (at >= length) break;
        size_t end = find_declaration_end(text, length, at);
        size_t colon = at;
        while (colon < end && text[colon] != ':') colon++;
        if (colon < end) {
            const char *candidate_name = text + at;
            size_t candidate_length = colon - at;
            const char *value = text + colon + 1;
            size_t value_length = end - colon - 1;
            trim(&candidate_name, &candidate_length);
            trim(&value, &value_length);
            bool important = declaration_is_important(value, value_length);
            if (important) {
                value_length = declaration_value_length(value, value_length);
                trim(&value, &value_length);
            }
            if (candidate_length == name_length
                && strncasecmp(candidate_name, name, name_length) == 0
                && value_length < sizeof(output->inline_value)) {
                StyleCustomRule candidate = {
                    .important = important,
                    .origin = 0,
                    .layer = UINT_MAX,
                    .specificity = UINT_MAX,
                    .order = declaration_order
                };
                if (custom_rule_later(sheet, node, &candidate, output->rule)) {
                    memcpy(output->inline_value, value, value_length);
                    output->inline_value[value_length] = '\0';
                    candidate.value = output->inline_value;
                    output->inline_rule = candidate;
                    output->rule = &output->inline_rule;
                }
            }
        }
        at = end + (end < length);
    }
    }
}

static unsigned retained_box_tokens(
    const char *value, char output[4][STYLE_RETAINED_BOX_VALUE_CAPACITY])
{
    size_t cursor = 0, start = 0, end = 0;
    unsigned count = 0;
    size_t length = strlen(value);
    while (count < 4
           && style_next_top_level_token(
               value, length, &cursor, &start, &end)) {
        size_t token_length = end - start;
        if (token_length >= STYLE_RETAINED_BOX_VALUE_CAPACITY) return 0;
        memcpy(output[count], value + start, token_length);
        output[count][token_length] = '\0';
        count++;
    }
    if (count == 0
        || style_next_top_level_token(value, length, &cursor, &start, &end))
        return 0;
    if (count == 1) {
        memcpy(output[1], output[0], STYLE_RETAINED_BOX_VALUE_CAPACITY);
        memcpy(output[2], output[0], STYLE_RETAINED_BOX_VALUE_CAPACITY);
        memcpy(output[3], output[0], STYLE_RETAINED_BOX_VALUE_CAPACITY);
    } else if (count == 2) {
        memcpy(output[2], output[0], STYLE_RETAINED_BOX_VALUE_CAPACITY);
        memcpy(output[3], output[1], STYLE_RETAINED_BOX_VALUE_CAPACITY);
    } else if (count == 3) {
        memcpy(output[3], output[1], STYLE_RETAINED_BOX_VALUE_CAPACITY);
    }
    return count;
}

bool style_retained_box_values(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *shorthand, const char *const aliases[4],
    StyleRetainedBoxValues *output)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL || node == NULL
        || shorthand == NULL || output == NULL) return false;
    size_t shorthand_length = strlen(shorthand);
    if (shorthand_length == 0 || shorthand_length > 32) return false;
    memset(output, 0, sizeof(*output));
    stylesheet_prepare_rule_index((Stylesheet *) sheet);
    style_relative_selector_cache_begin((Stylesheet *) sheet);

    RetainedRuleWinner winners[5];
    retained_rule_winner(
        sheet, node, shorthand, shorthand_length, &winners[0]);
    static const char *const suffixes[4] = {
        "-top", "-right", "-bottom", "-left"
    };
    char names[4][48];
    for (size_t side = 0; side < 4; side++) {
        int written = snprintf(
            names[side], sizeof(names[side]), "%s%s",
            shorthand, suffixes[side]);
        if (written <= 0 || (size_t) written >= sizeof(names[side])) {
            style_relative_selector_cache_end((Stylesheet *) sheet);
            return false;
        }
        retained_rule_winner(
            sheet, node, names[side], strlen(names[side]),
            &winners[side + 1]);
        if (aliases != NULL) {
            RetainedRuleWinner alias;
            retained_rule_winner(sheet, node, aliases[side],
                                 strlen(aliases[side]), &alias);
            RetainedRuleWinner *physical = &winners[side + 1];
            if (alias.rule != NULL
                && custom_rule_later(sheet, node, alias.rule, physical->rule)) {
                bool inline_rule = alias.rule == &alias.inline_rule;
                *physical = alias;
                if (inline_rule) {
                    physical->rule = &physical->inline_rule;
                    physical->inline_rule.value = physical->inline_value;
                }
            }
        }
    }

    StyleResolveScratch *scratch = sheet->resolve_scratch;
    lxb_dom_node_t *saved_node = scratch->resolution_node;
    PseudoElement saved_pseudo = scratch->resolution_pseudo;
    scratch->resolution_node = node;
    scratch->resolution_pseudo = PSEUDO_NONE;
    char shorthand_values[4][STYLE_RETAINED_BOX_VALUE_CAPACITY] = {{0}};
    bool shorthand_valid = false;
    if (winners[0].rule != NULL) {
        char resolved[STYLE_RETAINED_BOX_VALUE_CAPACITY];
        shorthand_valid = style_resolve_value(
            sheet, winners[0].rule->value,
            strlen(winners[0].rule->value), resolved, sizeof(resolved), 0)
            && retained_box_tokens(resolved, shorthand_values) != 0;
    }
    for (size_t side = 0; side < 4; side++) {
        const StyleCustomRule *winner = winners[side + 1].rule;
        if (shorthand_valid
            && custom_rule_later(sheet, node, winners[0].rule, winner)) {
            winner = winners[0].rule;
        }
        if (winner == NULL) continue;
        bool found;
        if (winner == winners[0].rule) {
            memcpy(output->values[side], shorthand_values[side],
                   sizeof(output->values[side]));
            found = true;
        } else {
            found = style_resolve_value(
                sheet, winner->value, strlen(winner->value),
                output->values[side], sizeof(output->values[side]), 0);
        }
        if (found) output->present_mask |= (uint8_t) (1u << side);
    }
    scratch->resolution_node = saved_node;
    scratch->resolution_pseudo = saved_pseudo;
    style_relative_selector_cache_end((Stylesheet *) sheet);
    return output->present_mask != 0;
}

bool style_retained_pair_values(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *shorthand, const char *first_longhand,
    const char *second_longhand, StyleRetainedPairValues *output)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL || node == NULL
        || shorthand == NULL || first_longhand == NULL
        || second_longhand == NULL || output == NULL) return false;
    memset(output, 0, sizeof(*output));
    stylesheet_prepare_rule_index((Stylesheet *) sheet);
    style_relative_selector_cache_begin((Stylesheet *) sheet);

    RetainedRuleWinner winners[3];
    retained_rule_winner(
        sheet, node, shorthand, strlen(shorthand), &winners[0]);
    retained_rule_winner(
        sheet, node, first_longhand, strlen(first_longhand), &winners[1]);
    retained_rule_winner(
        sheet, node, second_longhand, strlen(second_longhand), &winners[2]);

    StyleResolveScratch *scratch = sheet->resolve_scratch;
    lxb_dom_node_t *saved_node = scratch->resolution_node;
    PseudoElement saved_pseudo = scratch->resolution_pseudo;
    scratch->resolution_node = node;
    scratch->resolution_pseudo = PSEUDO_NONE;
    char shorthand_values[4][STYLE_RETAINED_BOX_VALUE_CAPACITY] = {{0}};
    bool shorthand_valid = false;
    if (winners[0].rule != NULL) {
        char resolved[STYLE_RETAINED_BOX_VALUE_CAPACITY];
        unsigned token_count = 0;
        if (style_resolve_value(
                sheet, winners[0].rule->value,
                strlen(winners[0].rule->value), resolved,
                sizeof(resolved), 0)) {
            token_count = retained_box_tokens(resolved, shorthand_values);
        }
        shorthand_valid = token_count == 1 || token_count == 2;
    }
    for (size_t component = 0; component < 2; component++) {
        const StyleCustomRule *winner = winners[component + 1].rule;
        if (shorthand_valid
            && custom_rule_later(sheet, node, winners[0].rule, winner)) {
            winner = winners[0].rule;
        }
        if (winner == NULL) continue;
        bool found;
        if (winner == winners[0].rule) {
            memcpy(output->values[component],
                   shorthand_values[component],
                   sizeof(output->values[component]));
            found = true;
        } else {
            found = style_resolve_value(
                sheet, winner->value, strlen(winner->value),
                output->values[component],
                sizeof(output->values[component]), 0);
        }
        if (found) output->present_mask |=
            (uint8_t) (1u << component);
    }
    scratch->resolution_node = saved_node;
    scratch->resolution_pseudo = saved_pseudo;
    style_relative_selector_cache_end((Stylesheet *) sheet);
    return output->present_mask != 0;
}

bool style_retained_presentation_value(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *name, size_t name_length, char *output, size_t output_size)
{
    return style_retained_property_value(
        sheet, node, name, name_length, output, output_size);
}

bool style_retained_presentation_values(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    StyleRetainedPresentationValues *output)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL || node == NULL
        || output == NULL) return false;
    memset(output, 0, sizeof(*output));
    stylesheet_prepare_rule_index((Stylesheet *) sheet);
    style_relative_selector_cache_begin((Stylesheet *) sheet);
    StyleMatchSubject subject = {0};
    style_match_subject_prepare(node, &subject);

    const StyleCustomRule *winners[STYLE_RETAINED_PRESENTATION_COUNT] = {0};
    bool inline_important[STYLE_RETAINED_PRESENTATION_COUNT] = {false};
    for (unsigned pass = 0; pass < 2; pass++) {
    size_t inline_length = 0;
    const char *inline_text = element_declarations(sheet, node, pass,
                                                   &inline_length);
    for (size_t at = 0; inline_text != NULL && at < inline_length;) {
        at = skip_css_space_and_comments(inline_text, inline_length, at);
        if (at >= inline_length) break;
        size_t end = find_declaration_end(
            inline_text, inline_length, at);
        size_t colon = at;
        while (colon < end && inline_text[colon] != ':') colon++;
        if (colon < end) {
            const char *name = inline_text + at;
            size_t name_length = colon - at;
            const char *value = inline_text + colon + 1;
            size_t value_length = end - colon - 1;
            trim(&name, &name_length);
            trim(&value, &value_length);
            bool important = declaration_is_important(value, value_length);
            if (important) {
                value_length = declaration_value_length(value, value_length);
                trim(&value, &value_length);
            }
            int property = style_retained_presentation_index(name, name_length);
            uint32_t bit = property < 0 ? 0
                : UINT32_C(1) << property;
            if (property >= 0
                && value_length
                   < STYLE_RETAINED_PRESENTATION_VALUE_CAPACITY
                && ((output->present_mask & bit) == 0
                    || important || !inline_important[property])) {
                memcpy(output->values[property], value, value_length);
                output->values[property][value_length] = '\0';
                output->present_mask |= bit;
                inline_important[property] = important;
            }
        }
        at = end + (end < inline_length);
    }
    }

    enum { SELECTOR_CACHE_CAPACITY = 16 };
    typedef struct {
        const char *selector;
        uint32_t hash;
        uint16_t length;
        bool occupied;
        bool matched;
    } PresentationSelectorCache;
    PresentationSelectorCache selector_cache[SELECTOR_CACHE_CAPACITY] = {0};
    StyleShadowGroups groups = {.node = node};
    size_t limit = custom_rule_span_limit(sheet);
    for (size_t property = 0;
         property < STYLE_RETAINED_PRESENTATION_COUNT; property++) {
        const char *name = retained_presentation[property].name;
        size_t name_length = strlen(name);
        uint32_t hash = custom_rule_name_hash(name, name_length);
        StyleCustomRuleSpans spans;
        custom_rule_spans(sheet, hash, &subject, &groups, &spans);
        for (unsigned span = 0; span < spans.count; span++)
        for (size_t i = spans.begin[span]; i < limit; i++) {
            if (custom_rule_span_ends(sheet, &spans, span, i)) break;
            size_t rule_index = custom_rule_at(sheet, i, NULL);
            const StyleCustomRule *rule = &sheet->custom_rules[rule_index];
            if (rule->pseudo != PSEUDO_NONE
                || !style_container_query_matches(
                    sheet, rule->container_query, node, rule->pseudo)
                || rule->name_length != name_length
                || memcmp(rule->name, name, name_length) != 0
                || !retained_rule_fast_matches(sheet, rule, &subject)
                /* Outside the selector-text cache: the same text in an
                   unscoped sheet matches regardless. */
                || !style_adopted_rule_in_scope(
                       sheet, rule->origin, rule->order >> 8, rule->selector,
                       rule->selector_length, node, &subject)) continue;
            size_t selector_length = rule->selector_length;
            uint32_t selector_hash = custom_rule_name_hash(
                rule->selector, selector_length);
            PresentationSelectorCache *cached =
                &selector_cache[selector_hash
                                & (SELECTOR_CACHE_CAPACITY - 1u)];
            bool matched;
            if (cached->occupied && cached->hash == selector_hash
                && cached->length == selector_length
                && memcmp(cached->selector, rule->selector,
                          selector_length) == 0) {
                matched = cached->matched;
            } else {
                matched = style_selector_matches_profiled(
                    sheet, node, rule->selector, selector_length);
                *cached = (PresentationSelectorCache) {
                    .selector = rule->selector,
                    .hash = selector_hash,
                    .length = selector_length > UINT16_MAX
                        ? UINT16_MAX : (uint16_t) selector_length,
                    .occupied = true,
                    .matched = matched
                };
            }
            if (matched && custom_rule_later(sheet, node, rule, winners[property])) {
                winners[property] = rule;
            }
        }
    }

    StyleResolveScratch *scratch = sheet->resolve_scratch;
    lxb_dom_node_t *saved_node = scratch->resolution_node;
    PseudoElement saved_pseudo = scratch->resolution_pseudo;
    scratch->resolution_node = node;
    scratch->resolution_pseudo = PSEUDO_NONE;
    for (size_t property = 0;
         property < STYLE_RETAINED_PRESENTATION_COUNT; property++) {
        uint32_t bit = UINT32_C(1) << property;
        const char *value = winners[property] == NULL
            ? NULL : winners[property]->value;
        if ((output->present_mask & bit) != 0) {
            StyleCustomRule inline_rule = {
                .important = inline_important[property],
                .origin = 0,
                .layer = UINT_MAX,
                .specificity = UINT_MAX,
                .order = UINT_MAX
            };
            if (custom_rule_later(sheet, node, &inline_rule, winners[property])) {
                value = output->values[property];
            }
        }
        if (value == NULL) {
            output->present_mask &= ~bit;
            continue;
        }
        char resolved[STYLE_RETAINED_PRESENTATION_VALUE_CAPACITY];
        bool found = style_resolve_value(
            sheet, value, strlen(value), resolved, sizeof(resolved), 0);
        if (!found) {
            output->present_mask &= ~bit;
            output->values[property][0] = '\0';
            continue;
        }
        snprintf(output->values[property],
                 sizeof(output->values[property]), "%s", resolved);
        output->present_mask |= bit;
    }
    scratch->resolution_node = saved_node;
    scratch->resolution_pseudo = saved_pseudo;
    style_relative_selector_cache_end((Stylesheet *) sheet);
    return true;
}

bool style_set_variable(Stylesheet *sheet, const char *name,
                         size_t name_length, const char *value,
                         size_t value_length)
{
    if (value_length >= STYLE_IMAGE_SHORTEN_LENGTH
        && value_length < STYLE_CUSTOM_VALUE_CAPACITY) {
        struct StyleLongValue *mark = sheet->long_values;
        char *shortened = style_long_value(sheet, value_length);
        if (shortened != NULL
            && style_shorten_image_urls(sheet, &value, &value_length,
                                        shortened, value_length)) {
            bool kept = style_set_variable(sheet, name, name_length, value,
                                           value_length);
            style_long_values_end(sheet, mark);
            return kept;
        }
        style_long_values_end(sheet, mark);
    }
    size_t index = sheet->variable_count;
    for (size_t i = 0; name_length < STYLE_CUSTOM_NAME_CAPACITY
                       && i < sheet->variable_count; i++) {
        if (sheet->variables[i].name_length == name_length
            && memcmp(sheet->variables[i].name, name, name_length) == 0) {
            index = i;
            break;
        }
    }
    if (name_length == 0 || name_length >= STYLE_CUSTOM_NAME_CAPACITY
        || !stylesheet_admit_custom_value(sheet, value_length)) {
        STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_custom_property_drops);
        return true;
    }
    if (index == sheet->variable_count
        && sheet->variable_count == sheet->variable_capacity) {
        size_t capacity = sheet->variable_capacity == 0
                          ? 16 : sheet->variable_capacity * 2;
        StyleVariable *variables = budget_realloc(
            sheet->budget, sheet->variables, capacity * sizeof(*variables));
        if (variables == NULL) return false;
        sheet->variables = variables;
        sheet->variable_capacity = capacity;
    }
    /* One arena string holds "name\0value\0"; a redeclaration takes new
       text (the old bytes stay until the sheet is destroyed). */
    char *text = stylesheet_reserve_text(sheet,
                                         name_length + 1u + value_length);
    if (text == NULL) return false;
    memcpy(text, name, name_length);
    text[name_length] = '\0';
    memcpy(text + name_length + 1u, value, value_length);
    text[name_length + 1u + value_length] = '\0';
    if (index == sheet->variable_count) sheet->variable_count++;
    sheet->variables[index] = (StyleVariable) {
        .name = text,
        .value = text + name_length + 1u,
        .value_length = (uint16_t) value_length,
        .name_length = (uint8_t) name_length
    };
    return true;
}

static bool style_resolve_value_nested(const Stylesheet *sheet,
                                       const char *text, size_t length,
                                       char *output, size_t output_size,
                                       unsigned depth, bool *changed);

/* Scopes the var() expansion budget (see lookup_variable) to the
   outermost resolution. */
bool style_resolve_value(const Stylesheet *sheet, const char *text,
                         size_t length, char *output, size_t output_size,
                         unsigned depth)
{
    StyleResolveScratch *scratch =
        sheet == NULL ? NULL : sheet->resolve_scratch;
    if (scratch == NULL) {
        return style_resolve_value_nested(sheet, text, length, output,
                                          output_size, depth, NULL);
    }
    if (scratch->variable_work_nesting++ == 0) {
        scratch->variable_substitutions = 0;
        scratch->value_overflow = false;
    }
    bool changed = false;
    bool resolved = style_resolve_value_nested(sheet, text, length, output,
                                               output_size, depth, &changed);
    if (--scratch->variable_work_nesting == 0 && resolved && changed
        && scratch->resolving_property_value
        && style_value_is_odd(output, strlen(output),
                              scratch->resolving_keeps_case))
        style_normalize_in_place(sheet, output, scratch->resolving_keeps_case,
                                 output_size);
    return resolved;
}

/* 1 or 0 for the answer, -1 when the value holds no address to shorten. */
static __attribute__((noinline)) int style_resolve_value_shortened(
    Stylesheet *sheet, const char *text, size_t length, char *output,
    size_t output_size, unsigned depth, bool *changed)
{
    struct StyleLongValue *mark = sheet->long_values;
    char *shortened = style_long_value(sheet, length);
    int resolved = shortened == NULL
            || !style_shorten_image_urls(sheet, &text, &length, shortened,
                                         length) ? -1
        : style_resolve_value_nested(sheet, text, length, output,
                                     output_size, depth, changed);
    style_long_values_end(sheet, mark);
    return resolved;
}

/* style_resolve_value of a value with comments, which are removed before a
   value is read. */
static TILEFINCH_OUT_OF_LINE bool style_resolve_value_uncommented(
    const Stylesheet *sheet, const char *text, size_t length,
    char *output, size_t output_size, unsigned depth)
{
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    struct StyleLongValue *mark = sheet == NULL ? NULL : sheet->long_values;
    char *uncommented = length < sizeof(small)
        ? small : style_long_value(sheet, length + 1u);
    if (uncommented == NULL) return false;
    size_t written = 0;
    char quote = 0;
    for (size_t at = 0; at < length;) {
        if (quote != 0) {
            uncommented[written++] = text[at];
            if (text[at] == '\\' && at + 1 < length) {
                at++;
                uncommented[written++] = text[at];
            } else if (text[at] == quote) {
                quote = 0;
            }
            at++;
            continue;
        }
        if (text[at] == '\'' || text[at] == '"') {
            quote = text[at];
            uncommented[written++] = text[at++];
            continue;
        }
        if (at + 1 < length && text[at] == '/'
            && text[at + 1] == '*') {
            at += 2;
            while (at + 1 < length
                   && !(text[at] == '*' && text[at + 1] == '/')) at++;
            if (at + 1 >= length) break;
            at += 2;
            if (written != 0 && uncommented[written - 1] != ' ') {
                uncommented[written++] = ' ';
            }
            continue;
        }
        uncommented[written++] = text[at++];
    }
    uncommented[written] = '\0';
    bool resolved = style_resolve_value(sheet, uncommented, written, output,
                                        output_size, depth);
    style_long_values_end(sheet, mark);
    return resolved;
}

static bool style_resolve_value_nested(const Stylesheet *sheet,
                                       const char *text, size_t length,
                                       char *output, size_t output_size,
                                       unsigned depth, bool *changed)
{
    trim(&text, &length);
    bool has_comment = false;
    char quote = 0;
    for (size_t at = 0; at + 1 < length; at++) {
        if (quote != 0) {
            if (text[at] == '\\' && at + 1 < length) at++;
            else if (text[at] == quote) quote = 0;
            continue;
        }
        if (text[at] == '\'' || text[at] == '"') {
            quote = text[at];
        } else if (text[at] == '/' && text[at + 1] == '*') {
            has_comment = true;
            break;
        }
    }
    if (has_comment) {
        if (changed != NULL) *changed = true;
        return style_resolve_value_uncommented(sheet, text, length, output,
                                               output_size, depth);
    }
    size_t declaration_length = declaration_value_length(text, length);
    if (declaration_length != length) {
        length = declaration_length;
        trim(&text, &length);
    }
    /* A long value here is a style attribute's custom property, whose text
       is not kept shortened. */
    if (length >= STYLE_IMAGE_SHORTEN_LENGTH && sheet != NULL) {
        int resolved = style_resolve_value_shortened(
            (Stylesheet *) sheet, text, length, output, output_size, depth,
            changed);
        if (resolved >= 0) return resolved != 0;
    }
    size_t first = (size_t) (style_find_var(text, length) - text);
    if (first == length) {
        if (length >= output_size) return style_value_overflows(sheet);
        memcpy(output, text, length);
        output[length] = '\0';
        return true;
    }
    if (changed != NULL) *changed = true;
    if (depth >= STYLE_VARIABLE_FALLBACK_DEPTH) return false;
    size_t written = 0;
    size_t at = 0;
    size_t next_var = first;
    while (at < length) {
        size_t start = next_var;
        if (start < at) {
            start = (size_t) (style_find_var(text + at, length - at) - text);
        }
        next_var = 0;
        if (start + 4 > length) {
            size_t remainder = length - at;
            if (written + remainder >= output_size)
                return style_value_overflows(sheet);
            memcpy(output + written, text + at, remainder);
            written += remainder;
            break;
        }
        size_t prefix = start - at;
        if (written + prefix >= output_size)
            return style_value_overflows(sheet);
        memcpy(output + written, text + at, prefix);
        written += prefix;
        size_t close = start + 4;
        int nested = 1;
        while (close < length && nested != 0) {
            if (text[close] == '(') nested++;
            else if (text[close] == ')') nested--;
            if (nested != 0) close++;
        }
        if (nested != 0) return false;
        const char *inside = text + start + 4;
        size_t inside_length = close - start - 4;
        size_t comma = 0;
        nested = 0;
        while (comma < inside_length) {
            if (inside[comma] == '(') nested++;
            else if (inside[comma] == ')' && nested > 0) nested--;
            else if (inside[comma] == ',' && nested == 0) break;
            comma++;
        }
        const char *name = inside;
        size_t name_length = comma;
        trim(&name, &name_length);
        char decoded[STYLE_CUSTOM_NAME_CAPACITY];
        if (style_decode_custom_name(name, name_length, decoded)) {
            name = decoded;
            name_length = strlen(decoded);
        }
        /* The looked-up value, already resolved where it was declared. A
           custom property set to "initial" holds the guaranteed-invalid
           value: var() then takes its fallback, exactly as if it were
           undefined. lightningcss's light-dark() lowering depends on it
           ("--lightningcss-light: initial" selects every light fallback). */
        char *slot = output + written;
        size_t room = output_size - written;
        bool defined = lookup_variable(sheet, name, name_length, slot, room);
        const char *kept = slot;
        size_t kept_length = defined ? strlen(slot) : 0;
        trim(&kept, &kept_length);
        if (defined && span_case_equal(kept, kept_length, "initial"))
            defined = false;
        if (!defined && sheet != NULL && sheet->resolve_scratch != NULL
            && sheet->resolve_scratch->value_overflow) return false;
        if (defined) {
            kept_length = declaration_value_length(kept, kept_length);
            trim(&kept, &kept_length);
            if (style_find_var(kept, kept_length) != kept + kept_length) {
                /* A lookup with no element answers the declared text. */
                struct StyleLongValue *mark = sheet->long_values;
                char *copy = style_long_value(sheet, kept_length);
                if (copy != NULL) memcpy(copy, kept, kept_length);
                bool resolved = copy != NULL
                    && style_resolve_value(sheet, copy, kept_length, slot,
                                           room, depth + 1);
                style_long_values_end(sheet, mark);
                if (!resolved) return false;
                kept = slot;
                kept_length = strlen(slot);
            }
            memmove(slot, kept, kept_length);
            written += kept_length;
        } else if (comma < inside_length) {
            if (!style_resolve_value(sheet, inside + comma + 1,
                                     inside_length - comma - 1, slot, room,
                                     depth + 1)) return false;
            written += strlen(slot);
        } else {
            if (sheet != NULL && sheet->resolve_scratch != NULL)
                sheet->resolve_scratch->variable_missing = true;
            return false;
        }
        at = close + 1;
        /* var() substitutes tokens, not characters. Preserve a boundary
           when serializing a replacement beside a name/number: otherwise
           a colour followed by a stop offset becomes one malformed hash,
           or a number followed by "px" incorrectly becomes a dimension. */
        if (written != 0 && at < length
            && !isspace((unsigned char) output[written - 1])
            && (name_character(text[at]) || text[at] == '.'
                || text[at] == '%' || text[at] == '\\')) {
            if (written + 1 >= output_size)
                return style_value_overflows(sheet);
            output[written++] = ' ';
        }
    }
    /* Substitutions that are empty leave their spaces. */
    while (written != 0 && isspace((unsigned char) output[written - 1]))
        written--;
    size_t blank = 0;
    while (blank < written && isspace((unsigned char) output[blank])) blank++;
    written -= blank;
    if (blank != 0) memmove(output, output + blank, written);
    output[written] = '\0';
    return true;
}

const char *style_retained_presentation_property(
    const char *name, size_t name_length)
{
    /* NanoSVG applies the winding rule stored as fill-rule when a path is
       used by a clipping path. Canonicalizing CSS clip-rule here preserves
       the authored clipping result without another retained presentation
       field in every bounded batch. */
    if (span_case_equal(name, name_length, "clip-rule")) {
        return "fill-rule";
    }
    int index = style_retained_presentation_index(name, name_length);
    return index < 0 ? NULL : retained_presentation[index].name;
}

uint64_t style_retained_gate_name_bit(const char *name, size_t length)
{
    return UINT64_C(1) << (custom_rule_name_hash(name, length) & 63u);
}

uint64_t style_retained_gate_absent_bits(const Stylesheet *sheet,
                                         const lxb_dom_node_t *node)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL || node == NULL)
        return 0;
    /* The conditions under which style_retained_property_value trusts the
       gate. */
    const StyleRetainedGate *gate = &sheet->resolve_scratch->retained_gate;
    if (gate->node != node || sheet->retained_gate == NULL
        || !sheet->custom_rule_index_ready
        || sheet->custom_rule_index_count != sheet->custom_rule_count
        || gate->generation != sheet->retained_gate_generation) return 0;
    return ~(gate->mask | sheet->retained_gate_keyless);
}

void stylesheet_prepare_custom_rule_index(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL
        || sheet->custom_rule_index_ready
        || sheet->custom_rule_index_attempted) return;
    sheet->custom_rule_index_attempted = true;
    if (sheet->custom_rule_count == 0
        || sheet->custom_rule_count >= STYLE_CUSTOM_INDEX_KEYED
        || sheet->custom_rule_count
             > SIZE_MAX / sizeof(StyleCustomRuleIndexEntry)) return;
    StyleCustomRuleIndexEntry *entries = budget_malloc(
        sheet->budget, sheet->custom_rule_count * sizeof(*entries));
    if (entries == NULL) return;
    /* See Stylesheet.retained_gate. Without the table (a refused
       allocation) every lookup scans as before. */
    uint64_t *gate = budget_calloc(sheet->budget, STYLE_RETAINED_GATE_SLOTS,
                                   sizeof(*gate));
    uint64_t keyless = 0;
    uint64_t shadow_only = sheet->scopes.adopted_scopes_failed
        ? 0 : sheet->scopes.adopted_shadow_only_mask;
    sheet->custom_rule_index_bytes = 0;
    stylesheet_prepare_shadow_carriers(sheet);
    for (size_t i = 0; i < sheet->custom_rule_count; i++) {
        const StyleCustomRule *rule = &sheet->custom_rules[i];
        /* Retained rules pack declaration order in the low eight bits. */
        bool part = sheet->scopes.part_rules
            && style_selector_is_part(rule->selector, rule->selector_length);
        bool scoped = shadow_only != 0 && !part
            && (style_adopted_source_bit(sheet, rule->order >> 8)
                & shadow_only) != 0;
        uint32_t hash = custom_rule_name_hash(rule->name,
                                              strlen(rule->name));
        uint32_t key_hash = 0;
        bool keyed = gate != NULL
            && stylesheet_custom_rule_gate_key(rule, &key_hash);
        if (gate != NULL
            && !(rule->name[0] == '-' && rule->name[1] == '-')) {
            uint64_t bit = UINT64_C(1) << (hash & 63u);
            if (keyed)
                gate[key_hash & (STYLE_RETAINED_GATE_SLOTS - 1u)] |= bit;
            else
                keyless |= bit;
        }
        /* A rule of a sheet only shadow roots adopt is admitted by its
           adopting roots, not a <style>'s tree; it stays in group 0. */
        uint32_t group = scoped || part ? 0 : style_shadow_carrier_group(
            sheet, style_shadow_scope_carrier(sheet, rule->order >> 8));
        entries[i] = (StyleCustomRuleIndexEntry) {
            .key = (hash & ~STYLE_CUSTOM_KEY_GROUP_MASK) | group,
            .index = (uint32_t) i | (scoped ? STYLE_CUSTOM_INDEX_SCOPED : 0)
                | (keyed ? STYLE_CUSTOM_INDEX_KEYED : 0)
        };
    }
    qsort(entries, sheet->custom_rule_count, sizeof(*entries),
          compare_custom_rule_index_entries);
    sheet->custom_rule_index = entries;
    sheet->custom_rule_index_count = sheet->custom_rule_count;
    sheet->custom_rule_index_bytes +=
        sheet->custom_rule_count * sizeof(*entries);
    if (gate != NULL) {
        sheet->retained_gate = gate;
        sheet->retained_gate_keyless = keyless;
        sheet->retained_gate_generation++;
        sheet->custom_rule_index_bytes +=
            STYLE_RETAINED_GATE_SLOTS * sizeof(*gate);
    }
    sheet->custom_rule_index_ready = true;
}

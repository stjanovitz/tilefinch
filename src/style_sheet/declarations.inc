static uint64_t stylesheet_next_generation(void)
{
    stylesheet_generation_sequence++;
    if (stylesheet_generation_sequence == 0) stylesheet_generation_sequence++;
    return stylesheet_generation_sequence;
}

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

static bool variable_cache_disabled(void)
{
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_DISABLE_VARIABLE_CACHE") != NULL) return true;
#endif
    return false;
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
    if (!stylesheet_declares_custom_properties(sheet)
        || variable_cache_disabled()) return false;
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
        if (!stylesheet_declares_custom_properties(sheet)
            || variable_cache_disabled()) {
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
#ifndef TILEFINCH_NO_TRACE
        if (getenv("TILEFINCH_DISABLE_ANCESTOR_CACHE") != NULL) ancestor_cache = NULL;
#endif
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

static void stylesheet_read_trace_environment(Stylesheet *sheet)
{
#ifndef TILEFINCH_NO_TRACE
    sheet->trace_flags = (uint8_t) (
        (getenv("TILEFINCH_TRACE_PAINT") != NULL ? STYLE_TRACE_PAINT : 0u)
        | (getenv("TILEFINCH_TRACE_LAYOUT") != NULL ? STYLE_TRACE_LAYOUT : 0u));
#else
    (void) sheet;
#endif
}

/* Reserves length + 1 bytes in the sheet's append-only text arena for the
   caller to fill. Callers bound `length`; stored text never moves before
   destruction. */
static char *stylesheet_reserve_text(Stylesheet *sheet, size_t length)
{
    if (sheet == NULL || sheet->budget == NULL
        || length >= STYLE_SELECTOR_CHUNK_MAX_BYTES) return NULL;
    size_t required = length + 1u;
    StyleTextChunk *chunk = sheet->selector_chunks_tail;
    if (chunk == NULL || required > chunk->capacity - chunk->used) {
        size_t capacity = chunk == NULL
                          ? STYLE_SELECTOR_CHUNK_MIN_BYTES
                          : chunk->capacity;
        if (chunk != NULL && capacity < STYLE_SELECTOR_CHUNK_MAX_BYTES) {
            capacity *= 2u;
        }
        while (capacity < required) {
            if (capacity > SIZE_MAX / 2u) return NULL;
            capacity *= 2u;
        }
        if (capacity > SIZE_MAX - sizeof(*chunk)) return NULL;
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
static const char *stylesheet_store_text(Stylesheet *sheet,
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
static bool stylesheet_admit_custom_value(Stylesheet *sheet, size_t length)
{
    if (length >= STYLE_CUSTOM_VALUE_CAPACITY) return false;
    if (length < STYLE_CUSTOM_SHORT_VALUE_CAPACITY) return true;
    if (length + 1u > STYLE_CUSTOM_LONG_VALUE_BYTES
                      - sheet->custom_value_long_bytes) return false;
    sheet->custom_value_long_bytes += length + 1u;
    return true;
}

static const char *stylesheet_store_selector(Stylesheet *sheet,
                                             const char *text,
                                             size_t length)
{
    if (length >= STYLE_SELECTOR_TEXT_CAPACITY) return NULL;
    return stylesheet_store_text(sheet, text, length);
}


/* The winning declaration of `name` in the element's style attribute, as
   a span of the attribute text (stable while the DOM is). A value of
   `limit` bytes or more is ignored, as an oversized rule value is. A
   non-NULL alias is a vendor spelling of the same property: either
   spelling counts, and the usual order and importance pick the winner. */
static bool inline_variable_value(const Stylesheet *sheet,
                                  lxb_dom_node_t *node, const char *name,
                                  size_t name_length, const char *alias,
                                  size_t limit,
                                  const char **value_output,
                                  size_t *length_output,
                                  bool *important_output)
{
    size_t length = 0;
    const char *text = sheet != NULL && sheet->block_inline_style_attributes
            && !document_style_attribute_cssom_authorized(node)
        ? NULL : document_attribute(node, "style", &length);
    if (text == NULL) return false;
    if (name_length > 2 && name[0] == '-' && name[1] == '-') {
        bool may_have_custom = false;
        for (size_t i = 0; i < length; i++) {
            if (text[i] == '\\'
                || (text[i] == '-' && i + 1u < length && text[i + 1u] == '-')) {
                may_have_custom = true;
                break;
            }
        }
        if (!may_have_custom) return false;
    }
    bool found = false;
    bool found_important = false;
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
            if (!matches && alias != NULL)
                matches = span_case_equal(candidate, candidate_length, alias);
            if (matches && value_length < limit
                && (!found || important || !found_important)) {
                *value_output = value;
                *length_output = value_length;
                found = true;
                found_important = important;
            }
        }
        at = end + (end < length);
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

/* A registered <length> initial value must be computationally independent.
   The bounded math parser validates the expression; this token pass
   excludes relative units even when cancellation would hide their
   dependency. */
static bool registered_initial_length(const char *text, size_t length)
{
    for (size_t at = 0; at < length;) {
        unsigned char c = (unsigned char) text[at];
        if (isdigit(c) || c == '.') {
            char *end;
            (void) strtod(text + at, &end);
            if (end == text + at) return false;
            at = (size_t) (end - text);
        } else if (isalpha(c)) {
            size_t begin = at++;
            while (at < length && isalpha((unsigned char) text[at])) at++;
            size_t n = at - begin;
            bool allowed = false;
            static const char *const tokens[] = {
                "px", "cm", "mm", "q", "in", "pt", "pc",
                "calc", "min", "max", "clamp"
            };
            for (size_t i = 0; i < sizeof(tokens) / sizeof(tokens[0]); i++)
                if (strlen(tokens[i]) == n
                    && strncasecmp(text + begin, tokens[i], n) == 0)
                    allowed = true;
            if (!allowed) return false;
        } else at++;
    }
    StyleMathParser parser;
    StyleMathCandidate candidate;
    int root = -1;
    return style_math_candidate(NULL, text, length, &parser, &candidate,
                               &root, 16, 16, 8)
        && !candidate.has_percent && parser.nodes[root].folded
        && parser.nodes[root].type == STYLE_MATH_TYPE_LENGTH;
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

static bool stylesheet_register_property(Stylesheet *sheet,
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

static const char *const retained_presentation_names[
    STYLE_RETAINED_PRESENTATION_COUNT] = {
    "fill", "fill-opacity", "fill-rule", "stroke",
    "stroke-opacity", "stroke-width", "stroke-linecap",
    "stroke-linejoin", "stroke-miterlimit", "stroke-dasharray",
    "stroke-dashoffset", "opacity"
};

const char *style_retained_presentation_name(size_t index)
{
    return index < STYLE_RETAINED_PRESENTATION_COUNT
        ? retained_presentation_names[index] : NULL;
}

static int retained_presentation_index(const char *name, size_t name_length)
{
    for (size_t i = 0; i < STYLE_RETAINED_PRESENTATION_COUNT; i++) {
        const char *wanted = retained_presentation_names[i];
        size_t wanted_length = strlen(wanted);
        if (name_length == wanted_length
            && strncasecmp(name, wanted, wanted_length) == 0) {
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

/* -1 means uncached, 0 is a cached miss, and 1 is a cached value. */
static int variable_cache_return_entry(Stylesheet *sheet,
                                       const StyleVariableCache *cache,
                                       const StyleVariableCacheEntry *entry,
                                       char *output, size_t output_size)
{
    sheet->variable_read_names |= entry->reads;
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
                                      uint32_t hash, const char *value)
{
    StyleVariableCache *cache = sheet->resolve_scratch->variable_cache;
    if (cache == NULL || node == NULL || name_length > UINT16_MAX) return;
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
        .occupied = 1,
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
    const char *name, size_t name_length, uint32_t hash, const char *value)
{
    StyleVariableCache *cache = sheet->resolve_scratch->variable_cache;
    if (cache == NULL || node_count == 0 || name_length > UINT16_MAX) return;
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
    for (size_t i = 0; i < node_count; i++) {
        size_t home = variable_cache_home(cache, nodes[i], hash);
        StyleVariableCacheEntry *target = NULL;
        uint32_t oldest_age = 0;
        for (size_t probe = 0; probe < STYLE_VARIABLE_CACHE_PROBES; probe++) {
            StyleVariableCacheEntry *entry =
                &cache->entries[(home + probe) & (cache->capacity - 1u)];
            if (!entry->occupied) {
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
        if (target->occupied) sheet->variable_cache_evictions++;
        cache->stored = true;
        *target = (StyleVariableCacheEntry) {
            .node = nodes[i],
            .hash = hash,
            .stamp = ++cache->clock,
            .name_length = (uint16_t) name_length,
            .occupied = 1,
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

static bool retained_rule_fast_matches(const Stylesheet *sheet,
                                        const StyleCustomRule *rule,
                                        const StyleMatchSubject *subject);

/* The custom rule for property `name` that wins on `node`: among rules for
   that name and pseudo-element whose container query and selector match,
   the latest in cascade order. `hash` is the name's custom_rule_name_hash
   and `subject` the node's prepared subject. `candidates`, when given,
   counts rules examined. The single scan behind variable, retained and
   presentation lookups. */
/* Whether a declaration block gives an image-bearing property a value
   containing var(). Property names are matched exactly (background-color
   is not image-bearing); a match errs toward "yes". */
static bool style_block_image_uses_variable(const char *text, size_t length)
{
    static const char *const image_properties[] = {
        "background", "background-image", "mask", "mask-image",
        "-webkit-mask", "-webkit-mask-image", "list-style",
        "list-style-image", "border-image", "border-image-source",
        "content", "cursor"
    };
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
            if (image) {
                for (size_t v = colon + 1u; v + 4u <= end; v++)
                    if (strncasecmp(text + v, "var(", 4) == 0) return true;
            }
        }
        at = end + 1u;
    }
    return false;
}

/* keyless_only (an indexed sheet only): the caller has proved that no
   rule with a retained-gate key can select the element, so only the
   others are matched. */
static const StyleCustomRule *custom_rule_winner_filtered(
    const Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name, size_t name_length, uint32_t hash,
    const StyleMatchSubject *subject, size_t *candidates, bool keyless_only)
{
    if (name_length >= STYLE_CUSTOM_NAME_CAPACITY) return NULL;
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
        if (rule->selector_length == 5u
            && memcmp(rule->selector, ":root", 5u) == 0
            && (node->parent == NULL
                || node->parent->type != LXB_DOM_NODE_TYPE_DOCUMENT))
            continue;
        if (!retained_rule_fast_matches(sheet, rule, subject)
            || !style_adopted_rule_in_scope(
                   sheet, rule->order >> 8, rule->selector,
                   rule->selector_length, node, subject)
            || !style_container_query_matches(
                sheet, rule->container_query, node)) continue;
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
    return winner;
}

static const StyleCustomRule *custom_rule_winner(
    const Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name, size_t name_length, uint32_t hash,
    const StyleMatchSubject *subject, size_t *candidates)
{
    return custom_rule_winner_filtered(sheet, node, pseudo, name,
                                       name_length, hash, subject,
                                       candidates, false);
}

/* The declared value of custom property `name` that wins on the element
   itself, as a span of stylesheet arena or style attribute text. */
static bool local_variable_value(
    Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement wanted_pseudo,
    const char *name, size_t name_length, uint32_t hash,
    bool has_custom_rules, const char **value, size_t *value_length)
{
    const StyleCustomRule *winner = NULL;
    if (has_custom_rules) {
        StyleMatchSubject subject = {0};
        style_match_subject_prepare(node, &subject);
        size_t candidates = 0;
        winner = custom_rule_winner(
            sheet, node, wanted_pseudo, name, name_length, hash, &subject,
            &candidates);
        sheet->variable_rule_candidates += candidates;
    }

    bool inline_important = false;
    StyleCustomRule inline_rule = {0};
    bool inline_wins = false;
    bool inline_found = wanted_pseudo == PSEUDO_NONE
        && inline_variable_value(
            sheet, node, name, name_length, NULL, STYLE_CUSTOM_VALUE_CAPACITY,
            value, value_length, &inline_important);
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
   3.1). Resolving at the use site instead let a descendant's override
   leak in: chatgpt.com's :root colours built from lightningcss's
   --lightningcss-light/-dark toggles came out in the wrong scheme under
   any element that re-declared a toggle. Bounded against reference
   cycles; an unresolvable value is kept raw (the former behaviour).

   The declarations being resolved are recorded so that a nested lookup of
   one of them is recognised as a reference cycle, which makes it invalid
   (CSS Variables 1, section 2.3). Merely letting the nesting bound stop a
   cycle re-resolved it at every level of both recursions, rescanning the
   inline style each time (a two-property cycle in style="" cost over a
   thousand lookups per use). The record lives in the sheet's resolve
   scratch, beside resolution_node, so it is scoped exactly like the
   resolution itself (the former nesting counter was process-global). */
static bool variable_resolving_contains(const StyleResolveScratch *scratch,
                                        const lxb_dom_node_t *node,
                                        PseudoElement pseudo,
                                        const char *name, size_t name_length)
{
    for (unsigned i = 0; i < scratch->variable_resolving_count; i++) {
        if (scratch->variable_resolving[i].node == node
            && scratch->variable_resolving[i].pseudo == pseudo
            && scratch->variable_resolving[i].name_length == name_length
            && memcmp(scratch->variable_resolving[i].name, name,
                      name_length) == 0)
            return true;
    }
    return false;
}

/* The held style of `node`, a strict ancestor of a declaring element. */
static const ComputedStyle *variable_font_chain_find(
    const StyleVariableCache *cache, const lxb_dom_node_t *node)
{
    if (cache == NULL || cache->font_chain == NULL) return NULL;
    for (size_t i = 0; i < STYLE_FONT_CHAIN_ENTRIES; i++) {
        if (cache->font_chain[i].node == node)
            return &cache->font_chain[i].style;
    }
    return NULL;
}

static void variable_font_chain_store(Stylesheet *sheet,
                                      StyleVariableCache *cache,
                                      const lxb_dom_node_t *node,
                                      const ComputedStyle *style)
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
}

/* Resolves the declared value (`value`, `value_length`) of `name` on the
   element that declares it into `output`. False only when the result does
   not fit `output_size`: a value is never truncated. */
static bool variable_resolve_at_declaration(
    Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name, size_t name_length, const char *value,
    size_t value_length, char *output, size_t output_size)
{
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    const StyleRegisteredProperty *property = stylesheet_registered_property(
        sheet, name, name_length, custom_rule_name_hash(name, name_length));
    bool typed_length = property != NULL && property->length_syntax;
    if ((typed_length || span_contains_text(value, value_length, "var("))
        && scratch->variable_resolving_count
               < STYLE_VARIABLE_RESOLVING_LIMIT) {
        lxb_dom_node_t *saved_node = scratch->resolution_node;
        PseudoElement saved_pseudo = scratch->resolution_pseudo;
        scratch->resolution_node = node;
        scratch->resolution_pseudo = pseudo;
        unsigned slot = scratch->variable_resolving_count++;
        scratch->variable_resolving[slot].node = node;
        scratch->variable_resolving[slot].pseudo = pseudo;
        scratch->variable_resolving[slot].name = name;
        scratch->variable_resolving[slot].name_length = name_length;
        bool resolved = style_resolve_value(sheet, value, value_length,
                                            output, output_size, 0);
        if (resolved && typed_length && node != NULL
            && (strstr(output, "em") != NULL || strstr(output, "ch") != NULL)) {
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
                StyleVariableCache *chain = slot == 0
                    && !sheet->has_container_relative_units
                    && !stylesheet_has_container_queries(sheet)
                    ? scratch->variable_cache : NULL;
                for (size_t i = 1; chain != NULL && i < count; i++) {
                    const ComputedStyle *held =
                        variable_font_chain_find(chain, ancestors[i]);
                    if (held == NULL) continue;
                    font = *held;
                    have_font = true;
                    count = i;
                    break;
                }
                while (count != 0) {
                    font = style_for_node(sheet, ancestors[--count],
                                          have_font ? &font : NULL);
                    have_font = true;
                    if (count != 0 && chain != NULL)
                        variable_font_chain_store(sheet, chain,
                                                  ancestors[count], &font);
                }
                StyleMathParser parser;
                StyleMathCandidate candidate;
                int root = -1;
                int em = (computed_style_font_size_fixed(&font) + 32) / 64;
                int rem = (computed_style_root_font_size_fixed(&font) + 32) / 64;
                if (style_math_candidate(sheet, output, strlen(output),
                        &parser, &candidate, &root, em, rem, (em + 1) / 2)
                    && !candidate.has_percent && parser.nodes[root].folded
                    && parser.nodes[root].a >= INT32_MIN
                    && parser.nodes[root].a <= INT32_MAX) {
                    int32_t fixed = parser.nodes[root].a;
                    uint32_t magnitude = fixed < 0
                        ? (uint32_t) (-(int64_t) fixed) : (uint32_t) fixed;
                    int written = snprintf(output, output_size, "%s%u.%08upx",
                        fixed < 0 ? "-" : "", magnitude / 256u,
                        (magnitude % 256u) * 390625u);
                    resolved = written >= 0 && (size_t) written < output_size;
                    if (resolved) {
                        size_t end = (size_t) written - 2u;
                        while (end != 0 && output[end - 1u] == '0') end--;
                        if (end != 0 && output[end - 1u] == '.') end--;
                        memcpy(output + end, "px", 3);
                    }
                }
            }
        }
        scratch->variable_resolving_count--;
        scratch->resolution_node = saved_node;
        scratch->resolution_pseudo = saved_pseudo;
        if (resolved) return true;
    }
    /* No reference, or unresolvable here: the raw value. */
    if (value_length >= output_size) return false;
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
    if (scratch->variable_work_nesting == 0)
        scratch->variable_substitutions = 0;
    if (scratch->variable_substitutions >= STYLE_VARIABLE_SUBSTITUTION_LIMIT)
        return false;
    scratch->variable_substitutions++;
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    uint64_t outer = sheet->variable_read_names;
    mutable_sheet->variable_read_names =
        stylesheet_custom_property_name_bits(name, name_length);
    scratch->variable_work_nesting++;
    bool found = lookup_variable_reading(sheet, name, name_length, output,
                                         output_size);
    scratch->variable_work_nesting--;
    mutable_sheet->variable_read_names |= outer;
    return found;
}

static bool lookup_variable_reading(const Stylesheet *sheet,
                                    const char *name, size_t name_length,
                                    char *output, size_t output_size)
{
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    mutable_sheet->variable_lookup_calls++;
    TILEFINCH_WORK_ADD(style_variable_lookups, 1);
    lxb_dom_node_t *resolution_node = sheet->resolve_scratch->resolution_node;
    uint32_t hash = custom_rule_name_hash(name, name_length);
    PseudoElement resolution_pseudo =
        sheet->resolve_scratch->resolution_pseudo;
    if (variable_resolving_contains(sheet->resolve_scratch, resolution_node,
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
    if (cached >= 0) return cached != 0;
    if (resolution_pseudo == PSEUDO_NONE && !leaf_node) {
        cached = variable_cache_lookup(
            mutable_sheet, resolution_node, name, name_length, cache_hash,
            output, output_size);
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
            name, name_length, hash, has_custom_rules,
            &declared, &declared_length)) {
        if (!variable_resolve_at_declaration(
                mutable_sheet, resolution_node, resolution_pseudo,
                name, name_length, declared, declared_length,
                output, output_size)) return false;
        registered_initial_keyword(registered, output, output_size);
        variable_cache_last_store(
            mutable_sheet, resolution_node, name, name_length,
            cache_hash, output);
        return true;
    }

    enum { CACHED_DESCENDANT_LIMIT = 64 };
    lxb_dom_node_t *uncached_nodes[CACHED_DESCENDANT_LIMIT];
    size_t uncached_count = 0;
    /* A generated box of a non-inheriting property sees only its own
       declarations; an element, only its own. */
    for (lxb_dom_node_t *node = inherits || resolution_pseudo == PSEUDO_NONE
             ? resolution_node : NULL;
         node != NULL; node = inherits ? node->parent : NULL) {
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
            const char *value = inherited != 0 ? output : NULL;
            variable_cache_store_nodes(
                mutable_sheet, uncached_nodes, uncached_count,
                name, name_length, hash, value);
            if (leaf_node || resolution_pseudo != PSEUDO_NONE) {
                variable_cache_last_store(
                    mutable_sheet, resolution_node, name, name_length,
                    cache_hash, value);
            }
            return inherited != 0;
        }
        if ((node != resolution_node || !leaf_node)
            && uncached_count < CACHED_DESCENDANT_LIMIT) {
            uncached_nodes[uncached_count++] = node;
        }
        if (local_variable_value(
                mutable_sheet, node, PSEUDO_NONE, name, name_length,
                hash, has_custom_rules, &declared, &declared_length)) {
            if (!variable_resolve_at_declaration(
                    mutable_sheet, node, PSEUDO_NONE, name, name_length,
                    declared, declared_length, output, output_size))
                return false;
            registered_initial_keyword(registered, output, output_size);
            variable_cache_store_nodes(
                mutable_sheet, uncached_nodes, uncached_count,
                name, name_length, hash, output);
            if (leaf_node || resolution_pseudo != PSEUDO_NONE) {
                variable_cache_last_store(
                    mutable_sheet, resolution_node, name, name_length,
                    cache_hash, output);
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
            if (variable->value_length >= output_size) return false;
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
    variable_cache_store_nodes(
        mutable_sheet, uncached_nodes, uncached_count,
        name, name_length, hash, global_value);
    if (leaf_node || resolution_pseudo != PSEUDO_NONE) {
        variable_cache_last_store(
            mutable_sheet, resolution_node, name, name_length,
            cache_hash, global_value);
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
    char raw[STYLE_CUSTOM_RESOLVED_CAPACITY];
    bool found = lookup_variable(
        sheet, name, name_length, raw, sizeof(raw));
    if (found) {
        /* CSSOM exposes a custom property's computed value, not the winning
           token stream.  Resolving here also maps cycles and unresolved
           references to the guaranteed-invalid empty serialization without
           retaining every custom property in ComputedStyle. */
        found = style_resolve_value(
            sheet, raw, strlen(raw), output, output_size, 0);
    }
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

static bool style_retained_property_value_scoped(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *name, size_t name_length, char *output, size_t output_size);
static const char *style_sparse_property_alias(const char *name,
                                               size_t name_length);

/* Resolved once per retained property of every element: each candidate
   rule's class key is tested against the element's tokenized class list. */
bool style_retained_property_value(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *name, size_t name_length, char *output, size_t output_size)
{
    style_class_tokens_scope_begin(sheet);
    bool found = style_retained_property_value_scoped(
        sheet, node, name, name_length, output, output_size);
    style_class_tokens_scope_end(sheet);
    return found;
}

static bool style_retained_property_value_scoped(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *name, size_t name_length, char *output, size_t output_size)
{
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
    size_t value_length = value == NULL ? 0 : strlen(value);
    const char *inline_value = NULL;
    size_t inline_length = 0;
    bool inline_important = false;
    /* Sheet rules retain a vendor alias under the standard name; a style
       attribute keeps the spelling it was written with. */
    if (inline_variable_value(
            sheet, node, name, name_length,
            custom_property ? NULL
                            : style_sparse_property_alias(name, name_length),
            custom_property ? STYLE_CUSTOM_VALUE_CAPACITY
                            : STYLE_RETAINED_VALUE_CAPACITY,
            &inline_value, &inline_length, &inline_important)) {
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

typedef struct {
    const StyleCustomRule *rule;
    StyleCustomRule inline_rule;
    char inline_value[STYLE_RETAINED_VALUE_CAPACITY];
} RetainedRuleWinner;

static bool selector_fast_key_matches(
    const Stylesheet *sheet, const char *selector, size_t selector_length,
    uint8_t suffix_bytes, uint8_t key_length,
    const StyleMatchSubject *subject)
{
    if (selector == NULL || subject == NULL || suffix_bytes == UINT8_MAX
        || key_length == 0) return true;
    if (suffix_bytes > selector_length
        || key_length > selector_length - suffix_bytes)
        return true;
    size_t offset = selector_length - suffix_bytes - key_length;
    const char *key = selector + offset;
    char marker = offset == 0 ? '\0' : selector[offset - 1u];
    return style_subject_key_matches(sheet, subject,
        marker == '#' ? SELECTOR_ID
            : marker == '.' ? SELECTOR_CLASS : SELECTOR_TAG,
        key, key_length);
}

/* Custom and transition rules keep their fast key as the bytes after it
   in the selector (UINT8_MAX: none, or too far from the end) and its
   length, rather than a StyleRule's offset and type. */
static uint8_t selector_fast_key_suffix(const char *selector, size_t length,
                                        uint8_t *key_length)
{
    StyleRule metadata = {
        .selector = selector,
        .selector_length = (uint16_t) length
    };
    selector_assign_fast_key(&metadata, selector, length);
    size_t suffix = length - metadata.fast_key_offset - metadata.fast_key_length;
    *key_length = 0;
    if (!metadata.has_fast_key || suffix >= UINT8_MAX) return UINT8_MAX;
    *key_length = metadata.fast_key_length;
    return (uint8_t) suffix;
}

static bool retained_rule_fast_matches(const Stylesheet *sheet,
                                        const StyleCustomRule *rule,
                                        const StyleMatchSubject *subject)
{
    return rule == NULL || selector_fast_key_matches(
        sheet, rule->selector, rule->selector_length,
        rule->fast_key_suffix_bytes, rule->fast_key_length, subject);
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
    size_t length = 0;
    const char *text = sheet->block_inline_style_attributes
            && !document_style_attribute_cssom_authorized(node)
        ? NULL : document_attribute(node, "style", &length);
    unsigned declaration_order = 0;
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
    size_t inline_length = 0;
    const char *inline_text = sheet->block_inline_style_attributes
            && !document_style_attribute_cssom_authorized(node)
        ? NULL : document_attribute(node, "style", &inline_length);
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
            int property = retained_presentation_index(name, name_length);
            uint16_t bit = property < 0 ? 0
                : (uint16_t) (UINT16_C(1) << property);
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
        const char *name = retained_presentation_names[property];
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
                    sheet, rule->container_query, node)
                || rule->name_length != name_length
                || memcmp(rule->name, name, name_length) != 0
                || !retained_rule_fast_matches(sheet, rule, &subject)
                /* Outside the selector-text cache: the same text in an
                   unscoped sheet matches regardless. */
                || !style_adopted_rule_in_scope(
                       sheet, rule->order >> 8, rule->selector,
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
        uint16_t bit = (uint16_t) (UINT16_C(1) << property);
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
            output->present_mask &= (uint16_t) ~bit;
            continue;
        }
        char resolved[STYLE_RETAINED_PRESENTATION_VALUE_CAPACITY];
        bool found = style_resolve_value(
            sheet, value, strlen(value), resolved, sizeof(resolved), 0);
        if (!found) {
            output->present_mask &= (uint16_t) ~bit;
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
                                       unsigned depth);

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
                                          output_size, depth);
    }
    if (scratch->variable_work_nesting++ == 0)
        scratch->variable_substitutions = 0;
    bool resolved = style_resolve_value_nested(sheet, text, length, output,
                                               output_size, depth);
    scratch->variable_work_nesting--;
    return resolved;
}

static bool style_resolve_value_nested(const Stylesheet *sheet,
                                       const char *text, size_t length,
                                       char *output, size_t output_size,
                                       unsigned depth)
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
        /* CSS comments are removed before property-value tokenization. Keep
           the exceptional normalization path stack-bounded; ordinary values
           remain allocation-free and retain their existing larger caps. */
        char uncommented[STYLE_CUSTOM_RESOLVED_CAPACITY];
        size_t written = 0;
        quote = 0;
        for (size_t at = 0; at < length;) {
            if (quote != 0) {
                if (written + 1 >= sizeof(uncommented)) return false;
                uncommented[written++] = text[at];
                if (text[at] == '\\' && at + 1 < length) {
                    at++;
                    if (written + 1 >= sizeof(uncommented)) return false;
                    uncommented[written++] = text[at];
                } else if (text[at] == quote) {
                    quote = 0;
                }
                at++;
                continue;
            }
            if (text[at] == '\'' || text[at] == '"') {
                if (written + 1 >= sizeof(uncommented)) return false;
                quote = text[at];
                uncommented[written++] = text[at++];
                continue;
            }
            if (at + 1 < length && text[at] == '/'
                && text[at + 1] == '*') {
                at += 2;
                while (at + 1 < length
                       && !(text[at] == '*' && text[at + 1] == '/')) at++;
                if (at + 1 >= length) return false;
                at += 2;
                if (written != 0 && uncommented[written - 1] != ' ') {
                    if (written + 1 >= sizeof(uncommented)) return false;
                    uncommented[written++] = ' ';
                }
                continue;
            }
            if (written + 1 >= sizeof(uncommented)) return false;
            uncommented[written++] = text[at++];
        }
        uncommented[written] = '\0';
        return style_resolve_value(sheet, uncommented, written, output,
                                   output_size, depth);
    }
    size_t declaration_length = declaration_value_length(text, length);
    if (declaration_length != length) {
        length = declaration_length;
        trim(&text, &length);
    }
    size_t first = length;
    for (size_t i = 0; i + 4 <= length; i++) {
        if (memcmp(text + i, "var(", 4) == 0) { first = i; break; }
    }
    if (first == length) {
        if (length >= output_size) return false;
        memcpy(output, text, length);
        output[length] = '\0';
        return true;
    }
    if (depth >= 4) return false;
    size_t written = 0;
    size_t at = 0;
    while (at < length) {
        size_t start = at;
        while (start + 4 <= length
               && memcmp(text + start, "var(", 4) != 0) start++;
        if (start + 4 > length) {
            size_t remainder = length - at;
            if (written + remainder >= output_size) return false;
            memcpy(output + written, text + at, remainder);
            written += remainder;
            break;
        }
        size_t prefix = start - at;
        if (written + prefix >= output_size) return false;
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
        /* The looked-up value, already resolved where it was declared:
           at most STYLE_CUSTOM_RESOLVED_CAPACITY, never truncated (a longer
           one is not found). */
        char raw[STYLE_CUSTOM_RESOLVED_CAPACITY];
        const char *replacement = NULL;
        size_t replacement_length = 0;
        /* A custom property set to "initial" holds the guaranteed-invalid
           value: var() then takes its fallback, exactly as if it were
           undefined. lightningcss's light-dark() lowering depends on it
           ("--lightningcss-light: initial" selects every light fallback). */
        bool defined = lookup_variable(sheet, name, name_length, raw,
                                       sizeof(raw));
        if (defined) {
            const char *raw_value = raw;
            size_t raw_length = strlen(raw);
            trim(&raw_value, &raw_length);
            defined = !span_case_equal(raw_value, raw_length, "initial");
        }
        if (defined) {
            replacement = raw;
            replacement_length = strlen(raw);
        }
        else if (comma < inside_length) {
            replacement = inside + comma + 1;
            replacement_length = inside_length - comma - 1;
        }
        else return false;
        char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
        if (!style_resolve_value(sheet, replacement, replacement_length, resolved,
                           sizeof(resolved), depth + 1)) return false;
        size_t resolved_length = strlen(resolved);
        if (written + resolved_length >= output_size) return false;
        memcpy(output + written, resolved, resolved_length);
        written += resolved_length;
        at = close + 1;
        /* var() substitutes tokens, not characters. Preserve a boundary
           when serializing a replacement beside a name/number: otherwise
           a colour followed by a stop offset becomes one malformed hash,
           or a number followed by "px" incorrectly becomes a dimension. */
        if (written != 0 && at < length
            && !isspace((unsigned char) output[written - 1])
            && (name_character(text[at]) || text[at] == '.'
                || text[at] == '%' || text[at] == '\\')) {
            if (written + 1 >= output_size) return false;
            output[written++] = ' ';
        }
    }
    output[written] = '\0';
    return true;
}

static bool style_declaration_equal(const Stylesheet *sheet,
                                    const StyleDeclaration *stored,
                                    const uint8_t *encoded,
                                    size_t encoded_length,
                                    uint64_t mask, uint64_t mask_high,
                                    uint64_t inherit_mask,
                                    const char *deferred,
                                    size_t deferred_length,
                                    uint16_t all_flag)
{
    /* Arena-backed lazy declarations live in their own interning namespace
       keyed by (raw_text, raw_length, important_slot) so their hash and
       equality stay invariant across in-place materialization and head_mark
       truncation. */
    if (sheet == NULL || stored == NULL
        || (stored->deferred_program_reserved & STYLE_DEFERRED_ARENA_BACKED) != 0
        || stored->mask != mask
        || (stored->deferred_program_reserved & STYLE_DECLARATION_ALL_MASK)
               != all_flag
        || stored->mask_high != mask_high
        || stored->inherit_mask != inherit_mask
        || stored->deferred_length != deferred_length
        || stored->values_length != encoded_length
        || (encoded_length != 0
            && (encoded == NULL || sheet->declaration_values == NULL
                || stored->values_offset > sheet->declaration_value_bytes
                || encoded_length > sheet->declaration_value_bytes
                                    - stored->values_offset
                || memcmp(sheet->declaration_values + stored->values_offset,
                          encoded, encoded_length) != 0))) {
        return false;
    }
    return deferred_length == 0
        || (stored->deferred_declarations != NULL && deferred != NULL
            && memcmp(stored->deferred_declarations, deferred,
                      deferred_length) == 0);
}

static bool style_lazy_declaration_equal(const StyleDeclaration *stored,
                                         const char *raw, size_t raw_length,
                                         bool important)
{
    if (stored == NULL
        || (stored->deferred_program_reserved & STYLE_DEFERRED_ARENA_BACKED) == 0
        || ((stored->deferred_program_reserved & STYLE_DEFERRED_LAZY_IMPORTANT)
                != 0) != important
        || stored->deferred_length != raw_length) {
        return false;
    }
    return raw_length == 0
        || (stored->deferred_declarations != NULL && raw != NULL
            && memcmp(stored->deferred_declarations, raw, raw_length) == 0);
}

static bool style_declarations_equal(const Stylesheet *sheet,
                                     const StyleDeclaration *stored,
                                     const StyleDeclaration *candidate)
{
    if (candidate == NULL || stored == NULL) return false;
    if ((candidate->deferred_program_reserved & STYLE_DEFERRED_ARENA_BACKED) != 0) {
        return style_lazy_declaration_equal(
            stored, candidate->deferred_declarations,
            candidate->deferred_length,
            (candidate->deferred_program_reserved
             & STYLE_DEFERRED_LAZY_IMPORTANT) != 0);
    }
    return candidate->values_offset <= sheet->declaration_value_bytes
        && candidate->values_length
               <= sheet->declaration_value_bytes - candidate->values_offset
        && style_declaration_equal(
               sheet, stored,
               sheet->declaration_values == NULL ? NULL
                   : sheet->declaration_values + candidate->values_offset,
               candidate->values_length, candidate->mask,
               candidate->mask_high, candidate->inherit_mask,
               candidate->deferred_declarations,
               candidate->deferred_length,
               (uint16_t) (candidate->deferred_program_reserved
                           & STYLE_DECLARATION_ALL_MASK));
}

/*
 * This hash only selects an interning-table probe; exact equality is always
 * verified before reuse.  Process native 32-bit words so the PSP does one
 * native multiply per four bytes instead of a synthesized 64-bit multiply
 * for every byte of the compact ComputedStyle.
 */
static uint32_t style_hash_bytes(uint32_t hash, const void *data,
                                 size_t length)
{
    const unsigned char *bytes = data;
    while (length >= sizeof(uint32_t)) {
        uint32_t word = 0;
        memcpy(&word, bytes, sizeof(word));
        hash ^= word;
        hash *= UINT32_C(16777619);
        bytes += sizeof(word);
        length -= sizeof(word);
    }
    while (length-- != 0) {
        hash ^= *bytes++;
        hash *= UINT32_C(16777619);
    }
    return hash;
}

static uint32_t style_declaration_hash(const uint8_t *encoded,
                                       size_t encoded_length,
                                       uint64_t mask, uint64_t mask_high,
                                       uint64_t inherit_mask,
                                       const char *deferred,
                                       size_t deferred_length)
{
    uint32_t hash = UINT32_C(2166136261);
    if (encoded_length != 0) {
        hash = style_hash_bytes(hash, encoded, encoded_length);
    }
    hash = style_hash_bytes(hash, &mask, sizeof(mask));
    hash = style_hash_bytes(hash, &mask_high, sizeof(mask_high));
    hash = style_hash_bytes(hash, &inherit_mask, sizeof(inherit_mask));
    hash = style_hash_bytes(hash, &deferred_length,
                            sizeof(deferred_length));
    if (deferred_length != 0) {
        hash = style_hash_bytes(hash, deferred, deferred_length);
    }
    return hash;
}

static uint32_t style_lazy_declaration_hash(const char *raw, size_t raw_length,
                                            bool important)
{
    uint32_t hash = important ? UINT32_C(0x9e3779b9) : UINT32_C(0x85ebca6b);
    hash = style_hash_bytes(hash, &raw_length, sizeof(raw_length));
    if (raw_length != 0 && raw != NULL) {
        hash = style_hash_bytes(hash, raw, raw_length);
    }
    return hash;
}

static uint32_t style_stored_declaration_hash(
    const Stylesheet *sheet, const StyleDeclaration *declaration)
{
    if ((declaration->deferred_program_reserved & STYLE_DEFERRED_ARENA_BACKED)
        != 0) {
        return style_lazy_declaration_hash(
            declaration->deferred_declarations, declaration->deferred_length,
            (declaration->deferred_program_reserved
             & STYLE_DEFERRED_LAZY_IMPORTANT) != 0);
    }
    const uint8_t *encoded = sheet->declaration_values == NULL
        || declaration->values_offset > sheet->declaration_value_bytes
        ? NULL : sheet->declaration_values + declaration->values_offset;
    return style_declaration_hash(
        encoded, encoded == NULL ? 0 : declaration->values_length,
        declaration->mask, declaration->mask_high,
        declaration->inherit_mask, declaration->deferred_declarations,
        declaration->deferred_length);
}

/* Appends encoded values to the sheet's value pool. Growth is admitted by
   the Budget and rolls back to the unchanged pool on refusal. */
static bool style_declaration_values_append(Stylesheet *sheet,
                                            const uint8_t *encoded,
                                            size_t length,
                                            uint32_t *offset)
{
    if (sheet == NULL || offset == NULL
        || (encoded == NULL && length != 0)) return false;
    if (sheet->declaration_value_bytes > UINT32_MAX
        || length > UINT32_MAX - sheet->declaration_value_bytes) {
        return false;
    }
    if (length > sheet->declaration_value_capacity
                 - sheet->declaration_value_bytes) {
        size_t required = sheet->declaration_value_bytes + length;
        size_t capacity = sheet->declaration_value_capacity == 0
            ? 1024u : sheet->declaration_value_capacity;
        while (capacity < required) {
            if (capacity > SIZE_MAX / 2u) return false;
            capacity *= 2u;
        }
        uint8_t *grown = budget_realloc(
            sheet->budget, sheet->declaration_values, capacity);
        if (grown == NULL) return false;
        sheet->declaration_values = grown;
        sheet->declaration_value_capacity = capacity;
    }
    *offset = (uint32_t) sheet->declaration_value_bytes;
    if (length != 0) {
        memcpy(sheet->declaration_values + sheet->declaration_value_bytes,
               encoded, length);
    }
    sheet->declaration_value_bytes += length;
    return true;
}

/* Rewrites the value pool to hold exactly the encodings of the current
   declarations, dropping ones replaced by font fixups or discarded by
   reinterning. Optional: a refused allocation keeps the valid old pool. */
static void style_declaration_values_compact(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->declaration_values == NULL) return;
    size_t live = 0;
    for (size_t i = 0; i < sheet->declaration_count; i++) {
        live += sheet->declarations[i].values_length;
    }
    if (live >= sheet->declaration_value_bytes) return;
    uint8_t *compact = live == 0 ? NULL
        : budget_malloc(sheet->budget, live);
    if (live != 0 && compact == NULL) return;
    size_t at = 0;
    for (size_t i = 0; i < sheet->declaration_count; i++) {
        StyleDeclaration *declaration = &sheet->declarations[i];
        size_t length = declaration->values_length;
        if (length != 0) {
            memcpy(compact + at,
                   sheet->declaration_values + declaration->values_offset,
                   length);
        }
        declaration->values_offset = (uint32_t) at;
        at += length;
    }
    budget_free(sheet->budget, sheet->declaration_values);
    sheet->declaration_values = compact;
    sheet->declaration_value_bytes = live;
    sheet->declaration_value_capacity = live;
}

static uint16_t style_declaration_values_summary(const ComputedStyle *values)
{
    uint16_t flags = 0;
    if (values->generated_content) {
        flags |= STYLE_DECLARATION_VALUES_GENERATED_CONTENT;
    }
    if (computed_style_paint_stack_id(values) != 0) {
        flags |= STYLE_DECLARATION_VALUES_PAINT_STACK;
    }
    if ((values->generated_attr_length != STYLE_GENERATED_SCALAR_LENGTH
         && values->generated_attr != NULL)
        || (values->generated_expression && values->generated_text != NULL
            && strstr(values->generated_text, "attr(") != NULL)) {
        flags |= STYLE_DECLARATION_VALUES_GENERATED_ATTR;
    }
    if ((values->background_image_kind == STYLE_BACKGROUND_IMAGE_URL
         && values->background_image != NULL
         && values->background_image[0] != '\0')
        || (values->mask_image != NULL && values->mask_image[0] != '\0')) {
        flags |= STYLE_DECLARATION_VALUES_HAS_IMAGE_URL;
    }
    return flags;
}

/* Replaces a stored declaration's values (a post-parse font fixup). The
   previous encoding stays in the pool until the sheet is compacted. */
static bool style_declaration_values_replace(Stylesheet *sheet,
                                             StyleDeclaration *declaration,
                                             const ComputedStyle *values)
{
    uint8_t encoded[STYLE_DECLARATION_VALUES_ENCODED_MAX];
    size_t length = style_declaration_values_encode(
        values, encoded, sizeof(encoded));
    uint32_t offset = 0;
    if (!style_declaration_values_append(sheet, encoded, length, &offset)) {
        return false;
    }
    declaration->values_offset = offset;
    declaration->values_length = (uint16_t) length;
    declaration->values_flags = (uint16_t) (
        style_declaration_values_summary(values)
        | (declaration->values_flags
           & (STYLE_DECLARATION_VALUES_PRESCAN_MASK
              | STYLE_DECLARATION_VALUES_DEFERRED_CONTENT
              | STYLE_DECLARATION_VALUES_DEFERRED_IMAGE)));
    return true;
}

static bool style_declaration_index_insert_hashed(
    Stylesheet *sheet, uint32_t declaration_index, uint32_t hash)
{
    if (sheet == NULL || sheet->declaration_index_slots == NULL
        || sheet->declaration_index_slot_count == 0
        || declaration_index >= sheet->declaration_count) return false;
    size_t mask = sheet->declaration_index_slot_count - 1u;
    size_t slot = (size_t) hash & mask;
    for (size_t probes = 0; probes < sheet->declaration_index_slot_count;
         probes++, slot = (slot + 1u) & mask) {
        if (sheet->declaration_index_slots[slot] == UINT32_MAX) {
            sheet->declaration_index_slots[slot] = declaration_index;
            return true;
        }
    }
    return false;
}

static bool style_declaration_index_insert(Stylesheet *sheet,
                                           uint32_t declaration_index)
{
    if (sheet == NULL || declaration_index >= sheet->declaration_count) {
        return false;
    }
    uint32_t hash = style_stored_declaration_hash(
        sheet, &sheet->declarations[declaration_index]);
    return style_declaration_index_insert_hashed(
        sheet, declaration_index, hash);
}

static bool style_declaration_index_prepare(Stylesheet *sheet,
                                            size_t required_count)
{
    if (sheet == NULL || required_count > UINT32_MAX) return false;
    size_t slots = sheet->declaration_index_slot_count;
    if (slots != 0 && required_count <= slots / 2u) return true;
    size_t capacity = slots == 0 ? 64u : slots;
    while (required_count > capacity / 2u) {
        if (capacity > SIZE_MAX / 2u) return false;
        capacity *= 2u;
    }
    if (capacity > SIZE_MAX / sizeof(*sheet->declaration_index_slots)) {
        return false;
    }
    uint32_t *index = budget_malloc(
        sheet->budget, capacity * sizeof(*index));
    if (index == NULL) return false;
    for (size_t i = 0; i < capacity; i++) index[i] = UINT32_MAX;
    uint32_t *previous = sheet->declaration_index_slots;
    size_t previous_count = sheet->declaration_index_slot_count;
    sheet->declaration_index_slots = index;
    sheet->declaration_index_slot_count = capacity;
    for (size_t i = 0; i < sheet->declaration_count; i++) {
        if (!style_declaration_index_insert(sheet, (uint32_t) i)) {
            sheet->declaration_index_slots = previous;
            sheet->declaration_index_slot_count = previous_count;
            budget_free(sheet->budget, index);
            return false;
        }
    }
    budget_free(sheet->budget, previous);
    return true;
}

static bool add_declaration(Stylesheet *sheet, const ComputedStyle *values,
                            uint64_t mask, uint64_t mask_high,
                            uint64_t inherit_mask,
                            const char *deferred, size_t deferred_length,
                            uint16_t all_flag, bool force_unique,
                            uint32_t *index)
{
    if (sheet == NULL || values == NULL || index == NULL
        || (deferred == NULL && deferred_length != 0)) return false;

    uint8_t encoded[STYLE_DECLARATION_VALUES_ENCODED_MAX];
    size_t encoded_length = style_declaration_values_encode(
        values, encoded, sizeof(encoded));
    bool indexed = !force_unique && sheet->declaration_count != SIZE_MAX
        && style_declaration_index_prepare(
            sheet, sheet->declaration_count + 1u);
    uint32_t declaration_hash = 0;
    if (indexed) {
        declaration_hash = style_declaration_hash(
            encoded, encoded_length, mask, mask_high, inherit_mask,
            deferred, deferred_length);
        size_t table_mask = sheet->declaration_index_slot_count - 1u;
        size_t slot = (size_t) declaration_hash & table_mask;
        for (size_t probes = 0;
             probes < sheet->declaration_index_slot_count;
             probes++, slot = (slot + 1u) & table_mask) {
            uint32_t candidate = sheet->declaration_index_slots[slot];
            if (candidate == UINT32_MAX) break;
            if (candidate < sheet->declaration_count
                && style_declaration_equal(
                    sheet, &sheet->declarations[candidate], encoded,
                    encoded_length, mask, mask_high, inherit_mask,
                    deferred, deferred_length, all_flag)) {
                *index = candidate;
                return true;
            }
        }
    } else {
        /* Allocation pressure may disable the optional interning index. Keep
           the common comma-list case compact with a fixed, bounded scan. */
        size_t first = sheet->declaration_count > 4
                       ? sheet->declaration_count - 4 : 0;
        for (size_t i = sheet->declaration_count; i != first; i--) {
            if (style_declaration_equal(sheet, &sheet->declarations[i - 1],
                                        encoded, encoded_length,
                                        mask, mask_high, inherit_mask,
                                        deferred, deferred_length,
                                        all_flag)) {
                *index = (uint32_t) (i - 1);
                return true;
            }
        }
    }
    if (sheet->declaration_count >= UINT32_MAX) return false;
    if (sheet->declaration_count == sheet->declaration_capacity) {
        size_t capacity = sheet->declaration_capacity == 0
                          ? 32 : sheet->declaration_capacity * 2;
        if (capacity < sheet->declaration_capacity
            || capacity > SIZE_MAX / sizeof(*sheet->declarations)) {
            return false;
        }
        StyleDeclaration *declarations = budget_realloc(
            sheet->budget, sheet->declarations,
            capacity * sizeof(*declarations));
        if (declarations == NULL) return false;
        sheet->declarations = declarations;
        sheet->declaration_capacity = capacity;
    }
    if (deferred_length == SIZE_MAX) return false;
    size_t values_bytes_before = sheet->declaration_value_bytes;
    uint32_t values_offset = 0;
    if (!style_declaration_values_append(
            sheet, encoded, encoded_length, &values_offset)) return false;
    char *deferred_copy = NULL;
    if (deferred_length != 0) {
        deferred_copy = budget_malloc(sheet->budget, deferred_length + 1u);
        if (deferred_copy == NULL) {
            sheet->declaration_value_bytes = values_bytes_before;
            return false;
        }
        memcpy(deferred_copy, deferred, deferred_length);
        deferred_copy[deferred_length] = '\0';
    }
    uint32_t deferred_program_offset = UINT32_MAX;
    uint16_t deferred_program_count = 0;
    if (deferred_copy != NULL && !sheet->image_declarations_use_variables)
        sheet->image_declarations_use_variables =
            style_block_image_uses_variable(deferred_copy, deferred_length);
    if (deferred_copy != NULL) {
        (void) style_compile_deferred_program(
            sheet, deferred_copy, deferred_length,
            &deferred_program_offset, &deferred_program_count);
    }
    size_t declaration_index = sheet->declaration_count++;
    sheet->declarations[declaration_index] = (StyleDeclaration) {
        .values_offset = values_offset,
        .values_length = (uint16_t) encoded_length,
        .values_flags = style_declaration_values_summary(values),
        .mask = mask,
        .mask_high = mask_high,
        .inherit_mask = inherit_mask,
        .deferred_declarations = deferred_copy,
        .deferred_length = deferred_length,
        .deferred_program_offset = deferred_program_offset,
        .deferred_program_count = deferred_program_count,
        .deferred_program_reserved = all_flag
    };
    sheet->deferred_bytes += deferred_length != 0
                             ? deferred_length + 1u : 0;
    *index = (uint32_t) declaration_index;
    if (indexed) {
        (void) style_declaration_index_insert_hashed(
            sheet, (uint32_t) declaration_index, declaration_hash);
    }
    return true;
}

/* Registers a lazily parsed StyleDeclaration backed by the stylesheet's
   append-only text arena. Identical (raw, important) blocks intern to a
   single StyleDeclaration without running style_parse_declarations. */
static bool add_lazy_declaration(Stylesheet *sheet, const char *raw,
                                 size_t raw_length, bool important,
                                 uint16_t prescan_values_flags,
                                 char **shared_arena_text,
                                 uint32_t *index)
{
    if (sheet == NULL || raw == NULL || raw_length == 0 || index == NULL)
        return false;
    bool indexed = sheet->declaration_count != SIZE_MAX
        && style_declaration_index_prepare(
            sheet, sheet->declaration_count + 1u);
    uint32_t declaration_hash = 0;
    if (indexed) {
        declaration_hash = style_lazy_declaration_hash(
            raw, raw_length, important);
        size_t table_mask = sheet->declaration_index_slot_count - 1u;
        size_t slot = (size_t) declaration_hash & table_mask;
        for (size_t probes = 0;
             probes < sheet->declaration_index_slot_count;
             probes++, slot = (slot + 1u) & table_mask) {
            uint32_t candidate = sheet->declaration_index_slots[slot];
            if (candidate == UINT32_MAX) break;
            if (candidate < sheet->declaration_count
                && style_lazy_declaration_equal(
                    &sheet->declarations[candidate], raw, raw_length,
                    important)) {
                *index = candidate;
                return true;
            }
        }
    } else {
        size_t first = sheet->declaration_count > 4
                       ? sheet->declaration_count - 4 : 0;
        for (size_t i = sheet->declaration_count; i != first; i--) {
            if (style_lazy_declaration_equal(
                    &sheet->declarations[i - 1], raw, raw_length, important)) {
                *index = (uint32_t) (i - 1);
                return true;
            }
        }
    }
    if (sheet->declaration_count >= UINT32_MAX) return false;
    if (sheet->declaration_count == sheet->declaration_capacity) {
        size_t capacity = sheet->declaration_capacity == 0
                          ? 32 : sheet->declaration_capacity * 2;
        if (capacity < sheet->declaration_capacity
            || capacity > SIZE_MAX / sizeof(*sheet->declarations)) {
            return false;
        }
        StyleDeclaration *declarations = budget_realloc(
            sheet->budget, sheet->declarations,
            capacity * sizeof(*declarations));
        if (declarations == NULL) return false;
        sheet->declarations = declarations;
        sheet->declaration_capacity = capacity;
    }
    char *stored_raw = shared_arena_text != NULL ? *shared_arena_text : NULL;
    if (stored_raw == NULL) {
        stored_raw = (char *) stylesheet_store_text(sheet, raw, raw_length);
        if (stored_raw == NULL) return false;
        if (shared_arena_text != NULL) *shared_arena_text = stored_raw;
    }
    size_t declaration_index = sheet->declaration_count++;
    uint16_t flags = (uint16_t) (STYLE_DEFERRED_LAZY_UNPARSED
        | STYLE_DEFERRED_ARENA_BACKED
        | (important ? STYLE_DEFERRED_LAZY_IMPORTANT : 0));
    sheet->declarations[declaration_index] = (StyleDeclaration) {
        .values_offset = 0,
        .values_length = 0,
        .values_flags = (uint16_t) (prescan_values_flags
                                    | STYLE_DECLARATION_VALUES_PRESCANNED),
        .mask = 0,
        .mask_high = 0,
        .inherit_mask = 0,
        .deferred_declarations = stored_raw,
        .deferred_length = raw_length,
        .deferred_program_offset = UINT32_MAX,
        .deferred_program_count = 0,
        .deferred_program_reserved = flags
    };
    *index = (uint32_t) declaration_index;
    if (indexed) {
        (void) style_declaration_index_insert_hashed(
            sheet, (uint32_t) declaration_index, declaration_hash);
    }
    return true;
}

static bool add_rule(Stylesheet *sheet, StyleRule rule)
{
    const StyleDeclaration *declaration = stylesheet_rule_declaration(
        sheet, &rule);
    if (declaration == NULL) return false;
    if ((declaration->mask & (S_OPACITY | S_COLOR)) != 0
        && STYLE_TRACE(sheet, PAINT)) {
        ComputedStyle values;
        stylesheet_declaration_values(sheet, declaration, &values);
        if ((declaration->mask & S_OPACITY) != 0) {
            fprintf(stderr, "style-opacity selector=%s value=%u "
                    "important=%d origin=%u\n", rule.selector,
                    values.opacity, rule.important, rule.origin);
        }
        if ((declaration->mask & S_COLOR) != 0 && values.color_alpha == 0) {
            fprintf(stderr, "style-transparent-color selector=%s "
                    "important=%d origin=%u\n", rule.selector,
                    rule.important, rule.origin);
        }
    }
    if (sheet->count == sheet->capacity) {
        size_t capacity = sheet->capacity == 0 ? 32 : sheet->capacity * 2;
        StyleRule *rules = budget_realloc(sheet->budget, sheet->rules,
                                          capacity * sizeof(*rules));
        if (rules == NULL) return false;
        sheet->rules = rules;
        sheet->capacity = capacity;
    }
    sheet->rules[sheet->count++] = rule;
    sheet->focus_rule_index_ready = false;
    return true;
}

#define STYLE_REVERT_RULE_MASK_LIMIT 64u

static bool add_revert_rule_mask(Stylesheet *sheet, unsigned order,
                                 uint64_t mask, uint64_t mask_high)
{
    if (mask == 0 && mask_high == 0) return true;
    if (sheet == NULL || sheet->budget == NULL
        || sheet->revert_rule_mask_count >= STYLE_REVERT_RULE_MASK_LIMIT) {
        return false;
    }
    if (sheet->revert_rule_mask_count == sheet->revert_rule_mask_capacity) {
        size_t capacity = sheet->revert_rule_mask_capacity == 0
            ? 4u : sheet->revert_rule_mask_capacity * 2u;
        if (capacity > STYLE_REVERT_RULE_MASK_LIMIT) {
            capacity = STYLE_REVERT_RULE_MASK_LIMIT;
        }
        StyleRevertRuleMask *masks = budget_realloc(
            sheet->budget, sheet->revert_rule_masks,
            capacity * sizeof(*masks));
        if (masks == NULL) return false;
        sheet->revert_rule_masks = masks;
        sheet->revert_rule_mask_capacity = capacity;
    }
    sheet->revert_rule_masks[sheet->revert_rule_mask_count++] =
        (StyleRevertRuleMask) {
            .mask = mask,
            .mask_high = mask_high,
            .order = order
        };
    return true;
}

void stylesheet_rule_revert_mask(const Stylesheet *sheet,
                                 const StyleRule *rule,
                                 uint64_t *mask, uint64_t *mask_high)
{
    if (mask != NULL) *mask = 0;
    if (mask_high != NULL) *mask_high = 0;
    if (sheet == NULL || rule == NULL || sheet->revert_rule_masks == NULL) {
        return;
    }
    size_t low = 0;
    size_t high = sheet->revert_rule_mask_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2u;
        const StyleRevertRuleMask *candidate =
            &sheet->revert_rule_masks[middle];
        if (candidate->order < rule->order) low = middle + 1u;
        else high = middle;
    }
    if (low >= sheet->revert_rule_mask_count
        || sheet->revert_rule_masks[low].order != rule->order) {
        return;
    }
    if (mask != NULL) *mask = sheet->revert_rule_masks[low].mask;
    if (mask_high != NULL) {
        *mask_high = sheet->revert_rule_masks[low].mask_high;
    }
}

bool style_selector_reads_focus(const char *selector)
{
    return strstr(selector, ":focus") != NULL
        || strstr(selector, STYLE_FOCUS_MARKER) != NULL;
}

bool stylesheet_prepare_focus_rule_index(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL) return false;
    if (sheet->focus_rule_index_ready) return true;
    size_t count = 0;
    for (size_t i = 0; i < sheet->count; i++) {
        if (style_selector_reads_focus(sheet->rules[i].selector)) count++;
    }
    if (count == 0) {
        budget_free(sheet->budget, sheet->focus_rule_indices);
        sheet->focus_rule_indices = NULL;
        sheet->focus_rule_count = 0;
        sheet->focus_rule_index_ready = true;
        return true;
    }
    uint32_t *indices = budget_realloc(
        sheet->budget, sheet->focus_rule_indices, count * sizeof(*indices));
    if (indices == NULL) return false;
    sheet->focus_rule_indices = indices;
    sheet->focus_rule_count = 0;
    for (size_t i = 0; i < sheet->count; i++) {
        if (!style_selector_reads_focus(sheet->rules[i].selector)) continue;
        sheet->focus_rule_indices[sheet->focus_rule_count++] = (uint32_t) i;
    }
    sheet->focus_rule_index_ready = true;
    return true;
}

static bool has_rule_index_fill(Budget *budget, uint32_t **indices,
                                size_t *count, size_t total,
                                bool (*has_at)(Stylesheet *, size_t),
                                Stylesheet *sheet)
{
    size_t found = 0;
    for (size_t i = 0; i < total; i++) {
        if (has_at(sheet, i)) found++;
    }
    if (found == 0) {
        budget_free(budget, *indices);
        *indices = NULL;
        *count = 0;
        return true;
    }
    uint32_t *grown = budget_realloc(budget, *indices,
                                     found * sizeof(*grown));
    if (grown == NULL) return false;
    *indices = grown;
    *count = 0;
    for (size_t i = 0; i < total; i++) {
        if (has_at(sheet, i)) grown[(*count)++] = (uint32_t) i;
    }
    return true;
}

/* A selector holding ":has(" as written (the facts the rule keeps). */
static bool has_rule_selector(Stylesheet *sheet, size_t index)
{
    StyleRule *rule = &sheet->rules[index];
    return rule->selector != NULL
        && (style_rule_selector_facts(rule) & STYLE_SELECTOR_FACTS_HAS) != 0;
}

static bool has_custom_rule_selector(Stylesheet *sheet, size_t index)
{
    StyleCustomRule *rule = &sheet->custom_rules[index];
    return rule->selector != NULL
        && (style_custom_rule_selector_facts(rule)
            & STYLE_SELECTOR_FACTS_HAS) != 0;
}

bool stylesheet_prepare_has_rule_index(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL) return false;
    if (sheet->has_rule_index_ready
        && sheet->has_rule_index_rules == sheet->count
        && sheet->has_rule_index_custom_rules == sheet->custom_rule_count)
        return true;
    if (sheet->count > UINT32_MAX || sheet->custom_rule_count > UINT32_MAX
        || !has_rule_index_fill(sheet->budget, &sheet->has_rule_indices,
                                &sheet->has_rule_count, sheet->count,
                                has_rule_selector, sheet)
        || !has_rule_index_fill(sheet->budget,
                                &sheet->has_custom_rule_indices,
                                &sheet->has_custom_rule_count,
                                sheet->custom_rule_count,
                                has_custom_rule_selector, sheet)) {
        sheet->has_rule_index_ready = false;
        return false;
    }
    sheet->has_rule_index_rules = sheet->count;
    sheet->has_rule_index_custom_rules = sheet->custom_rule_count;
    sheet->has_rule_index_ready = true;
    sheet->has_class_hashes_ready = false;
    sheet->has_attribute_memo_count = 0;
    sheet->has_attribute_memo_next = 0;
    sheet->has_plan_ready = false;
    return true;
}

static bool add_custom_rule(Stylesheet *sheet, const char *selector,
                            size_t selector_length, const char *name,
                            size_t name_length, const char *value,
                            size_t value_length, unsigned specificity,
                            unsigned order, bool important,
                            PseudoElement pseudo)
{
    /* Retained standard properties keep their own short value limit. */
    bool custom_property = name_length > 2 && name[0] == '-'
        && name[1] == '-';
    if (selector_length >= STYLE_CUSTOM_SELECTOR_CAPACITY
        || name_length >= STYLE_CUSTOM_NAME_CAPACITY
        || (custom_property
            ? !stylesheet_admit_custom_value(sheet, value_length)
            : value_length >= STYLE_RETAINED_VALUE_CAPACITY)) {
        STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_custom_property_drops);
        return true;
    }
    if (sheet->custom_rule_count == sheet->custom_rule_capacity) {
        size_t capacity = sheet->custom_rule_capacity == 0
                          ? 16 : sheet->custom_rule_capacity * 2;
        StyleCustomRule *rules = budget_realloc(
            sheet->budget, sheet->custom_rules, capacity * sizeof(*rules));
        if (rules == NULL) return false;
        sheet->custom_rules = rules;
        sheet->custom_rule_capacity = capacity;
    }
    /* Deduplicate identical selector text across consecutive declarations in
       the same rule block so theme blocks share arena storage and pointer
       identity. */
    const char *shared_selector = NULL;
    if (sheet->custom_rule_count != 0) {
        const StyleCustomRule *previous =
            &sheet->custom_rules[sheet->custom_rule_count - 1u];
        if (previous->selector != NULL
            && previous->selector_length == selector_length
            && memcmp(previous->selector, selector, selector_length) == 0) {
            shared_selector = previous->selector;
        }
    }
    char *stored = NULL;
    const char *stored_selector = NULL;
    const char *stored_name = NULL;
    const char *stored_value = NULL;
    if (shared_selector != NULL) {
        stored = stylesheet_reserve_text(
            sheet, name_length + 1u + value_length);
        if (stored == NULL) return false;
        memcpy(stored, name, name_length);
        stored[name_length] = '\0';
        memcpy(stored + name_length + 1u, value, value_length);
        stored[name_length + 1u + value_length] = '\0';
        stored_selector = shared_selector;
        stored_name = stored;
        stored_value = stored + name_length + 1u;
    } else {
        /* One arena string holds "selector\0name\0value\0". */
        stored = stylesheet_reserve_text(
            sheet, selector_length + 1u + name_length + 1u + value_length);
        if (stored == NULL) return false;
        memcpy(stored, selector, selector_length);
        stored[selector_length] = '\0';
        memcpy(stored + selector_length + 1u, name, name_length);
        stored[selector_length + 1u + name_length] = '\0';
        memcpy(stored + selector_length + 1u + name_length + 1u, value,
               value_length);
        stored[selector_length + 1u + name_length + 1u + value_length] = '\0';
        stored_selector = stored;
        stored_name = stored + selector_length + 1u;
        stored_value = stored_name + name_length + 1u;
    }
    StyleCustomRule *rule = &sheet->custom_rules[sheet->custom_rule_count++];
    memset(rule, 0, sizeof(*rule));
    rule->selector = stored_selector;
    rule->name = stored_name;
    rule->value = stored_value;
    rule->name_length = (uint8_t) name_length;
    rule->selector_length = (uint16_t) selector_length;
    rule->important = important;
    rule->pseudo = (uint8_t) pseudo;
    rule->container_query = sheet->current_container_query;
    rule->fast_key_suffix_bytes = selector_fast_key_suffix(
        rule->selector, selector_length, &rule->fast_key_length);
    rule->origin = sheet->current_origin;
    rule->layer = sheet->current_layer;
    rule->specificity = specificity;
    rule->order = order;
    return true;
}

static const char *retained_presentation_property(
    const char *name, size_t name_length)
{
    /* NanoSVG applies the winding rule stored as fill-rule when a path is
       used by a clipping path. Canonicalizing CSS clip-rule here preserves
       the authored clipping result without adding a thirteenth retained
       presentation field to every bounded batch. */
    if (span_case_equal(name, name_length, "clip-rule")) {
        return "fill-rule";
    }
    int index = retained_presentation_index(name, name_length);
    return index < 0 ? NULL : retained_presentation_names[index];
}

static bool retained_presentation_number(const char *value,
                                         size_t value_length,
                                         double minimum, double maximum,
                                         bool allow_percent)
{
    char copy[64];
    if (value_length == 0 || value_length >= sizeof(copy)) return false;
    memcpy(copy, value, value_length);
    copy[value_length] = '\0';
    char *end = NULL;
    double parsed = strtod(copy, &end);
    if (end == copy) return false;
    if (allow_percent && *end == '%' && end[1] == '\0') {
        parsed /= 100.0;
        end++;
    }
    return *end == '\0' && parsed >= minimum && parsed <= maximum;
}

static bool retained_presentation_length(Stylesheet *sheet,
                                         const char *value,
                                         size_t value_length,
                                         bool negative_allowed)
{
    StyleLength parsed = 0;
    bool percent = false;
    size_t programs = sheet->math_program_count;
    size_t instructions = sheet->math_instruction_count;
    bool valid = parse_style_length(
        sheet, value, value_length, &parsed, &percent);
    style_math_restore(sheet, programs, instructions);
    return valid && (negative_allowed || parsed >= 0);
}

static bool retained_presentation_value_supported(
    Stylesheet *sheet, const char *name, size_t name_length,
    const char *value, size_t value_length)
{
    trim(&value, &value_length);
    static const char *const css_wide[] = {
        "inherit", "initial", "unset", "revert", "revert-layer"
    };
    for (size_t i = 0; i < sizeof(css_wide) / sizeof(css_wide[0]); i++) {
        if (span_case_equal(value, value_length, css_wide[i])) return true;
    }
    if (span_equal(name, name_length, "fill")
        || span_equal(name, name_length, "stroke")) {
        if (span_case_equal(value, value_length, "none")
            || span_case_equal(value, value_length, "currentcolor")) {
            return true;
        }
        uint32_t color = 0;
        uint8_t alpha = 0;
        if (style_parse_color_with_alpha(
                sheet, value, value_length, &color, &alpha)) return true;
        /* NanoSVG resolves local paint servers after Tilefinch has applied
           the element cascade.  Keep the accepted grammar deliberately
           local: external paint-server URLs are not implemented. */
        return value_length > 6
            && strncasecmp(value, "url(#", 5) == 0
            && value[value_length - 1] == ')'
            && memchr(value + 5, ')', value_length - 6) == NULL;
    }
    if (span_equal(name, name_length, "fill-opacity")
        || span_equal(name, name_length, "stroke-opacity")
        || span_equal(name, name_length, "opacity")) {
        return retained_presentation_number(
            value, value_length, 0.0, 1.0, true);
    }
    if (span_equal(name, name_length, "fill-rule")
        || span_equal(name, name_length, "clip-rule")) {
        return span_case_equal(value, value_length, "nonzero")
            || span_case_equal(value, value_length, "evenodd");
    }
    if (span_equal(name, name_length, "stroke-linecap")) {
        return span_case_equal(value, value_length, "butt")
            || span_case_equal(value, value_length, "round")
            || span_case_equal(value, value_length, "square");
    }
    if (span_equal(name, name_length, "stroke-linejoin")) {
        return span_case_equal(value, value_length, "miter")
            || span_case_equal(value, value_length, "round")
            || span_case_equal(value, value_length, "bevel");
    }
    if (span_equal(name, name_length, "stroke-miterlimit")) {
        return retained_presentation_number(
            value, value_length, 1.0, 1000000.0, false);
    }
    if (span_equal(name, name_length, "stroke-width")) {
        return retained_presentation_length(
            sheet, value, value_length, false);
    }
    if (span_equal(name, name_length, "stroke-dashoffset")) {
        return retained_presentation_length(
            sheet, value, value_length, true);
    }
    if (span_equal(name, name_length, "stroke-dasharray")) {
        if (span_case_equal(value, value_length, "none")) return true;
        size_t count = 0;
        for (size_t at = 0; at < value_length;) {
            while (at < value_length
                   && (isspace((unsigned char) value[at])
                       || value[at] == ',')) at++;
            size_t start = at;
            while (at < value_length
                   && !isspace((unsigned char) value[at])
                   && value[at] != ',') at++;
            if (start == at
                || ++count > 32
                || !retained_presentation_length(
                    sheet, value + start, at - start, false)) {
                return false;
            }
        }
        return count != 0;
    }
    return false;
}

static bool selector_has_direct_never_match_pseudo(
    const char *selector, size_t length)
{
    unsigned round = 0;
    unsigned square = 0;
    char quote = '\0';
    for (size_t at = 0; at < length; at++) {
        char value = selector[at];
        if (quote != '\0') {
            if (value == '\\' && at + 1u < length) at++;
            else if (value == quote) quote = '\0';
            continue;
        }
        if (square != 0 && (value == '\'' || value == '"')) {
            quote = value;
        } else if (value == '[') {
            square++;
        } else if (value == ']' && square != 0) {
            square--;
        } else if (square == 0 && value == '(') {
            round++;
        } else if (square == 0 && value == ')' && round != 0) {
            round--;
        } else if (square == 0 && round == 0 && value == ':'
                   && at + 1u < length && selector[at + 1u] != ':') {
            size_t name = at + 1u;
            size_t end = skip_selector_identifier(selector, length, name);
            size_t name_length = end - name;
            if (span_case_equal(selector + name, name_length, "hover")
                || span_case_equal(
                    selector + name, name_length, "active")
                || span_case_equal(
                    selector + name, name_length, "visited")
                || span_case_equal(
                    selector + name, name_length, "lang")) {
                return true;
            }
            if (end > at) at = end - 1u;
        }
    }
    return false;
}

/* Retention and deferred analysis share ordinary CSS string/comment bounds. */
static bool declaration_span(const char *text, size_t length,
                             size_t *at, size_t *end)
{
    *at = skip_css_space_and_comments(text, length, *at);
    if (*at >= length) return false;
    *end = find_declaration_end(text, length, *at);
    return true;
}

/* Properties the cascade does not decode into ComputedStyle but retain as
   authored text for a later consumer: the rows of STYLE_SPARSE_PROPERTIES
   (style_sparse_properties.h). That one table decides what is retained and
   what @supports reports as implemented. Vendor aliases are stored under
   their standard name. */
enum {
    STYLE_SPARSE_PRESENCE_NONE = 0,
    STYLE_SPARSE_PRESENCE_MULTICOLUMN,
    STYLE_SPARSE_PRESENCE_CURSOR,
    STYLE_SPARSE_PRESENCE_SCROLL
};

typedef struct {
    const char *name;
    const char *alias;
    uint32_t modern;
    uint8_t name_length;
    uint8_t typography;
    uint8_t presence;
} StyleSparseProperty;

static const StyleSparseProperty style_sparse_properties[] = {
#define STYLE_SPARSE_ROW(name, alias, modern, typography, presence, \
                         validator) \
    { name, alias, modern, sizeof(name) - 1u, typography, \
      STYLE_SPARSE_PRESENCE_##presence },
    STYLE_SPARSE_PROPERTIES(STYLE_SPARSE_ROW)
#undef STYLE_SPARSE_ROW
};

enum {
    STYLE_SPARSE_PROPERTY_COUNT =
        sizeof(style_sparse_properties) / sizeof(style_sparse_properties[0])
};

/* First-letter mask derived directly from STYLE_SPARSE_PROPERTIES so
   common non-sparse properties reject in one branch without scanning 54 rows. */
#define STYLE_SPARSE_FIRST_CHAR_BIT(name, alias, modern, typography, \
                                    presence, validator) \
    | (UINT32_C(1) << (unsigned) (((unsigned char) (name)[0]) - (unsigned char) 'a'))
static const uint32_t style_sparse_first_char_mask =
    0u STYLE_SPARSE_PROPERTIES(STYLE_SPARSE_FIRST_CHAR_BIT);
#undef STYLE_SPARSE_FIRST_CHAR_BIT

/* The STYLE_SPARSE_PROPERTIES row of a standard name or vendor alias, or
   -1. A name that starts with '-' is only ever an alias. */
static int style_sparse_property_index(const char *name, size_t name_length)
{
    if (name_length < 5u || name_length > 26u) return -1;
    if (name[0] == '-') {
        if (name_length <= 8u) return -1;
        for (size_t i = 0; i < STYLE_SPARSE_PROPERTY_COUNT; i++) {
            const char *alias = style_sparse_properties[i].alias;
            if (alias != NULL && span_case_equal(name, name_length, alias))
                return (int) i;
        }
        return -1;
    }
    unsigned first = (unsigned) ((unsigned char) name[0] | 0x20u)
        - (unsigned) 'a';
    if (first >= 26u
        || (style_sparse_first_char_mask & (UINT32_C(1) << first)) == 0) {
        return -1;
    }
    unsigned char first_lower = (unsigned char) (first + (unsigned) 'a');
    for (size_t i = 0; i < STYLE_SPARSE_PROPERTY_COUNT; i++) {
        const StyleSparseProperty *property = &style_sparse_properties[i];
        if (property->name_length == name_length
            && (unsigned char) property->name[0] == first_lower
            && span_case_equal(name, name_length, property->name))
            return (int) i;
    }
    return -1;
}

/* The vendor alias of a standard sparse property name, or NULL. */
static const char *style_sparse_property_alias(const char *name,
                                               size_t name_length)
{
    int index = name_length > 0 && name[0] != '-'
        ? style_sparse_property_index(name, name_length) : -1;
    return index < 0 ? NULL : style_sparse_properties[index].alias;
}

/* The stored (standard) name of a retained layout property, or NULL. */
static const char *retained_layout_property(const char *name,
                                            size_t name_length)
{
    int index = style_sparse_property_index(name, name_length);
    return index < 0 ? NULL : style_sparse_properties[index].name;
}

/* The sheet's monotonic presence summary for one sparse property: the
   modern resolver's bits and the layout gates. Every route that can
   introduce a sparse declaration (sheet rules, style attributes) records
   it here. */
static void style_sparse_property_mark(Stylesheet *sheet, int index)
{
    const StyleSparseProperty *property = &style_sparse_properties[index];
    sheet->modern_property_mask |= property->modern;
    sheet->modern_typography_mask |= property->typography;
    switch (property->presence) {
    case STYLE_SPARSE_PRESENCE_MULTICOLUMN:
        sheet->has_multicolumn_rules = true;
        break;
    case STYLE_SPARSE_PRESENCE_CURSOR:
        sheet->has_cursor_rules = true;
        break;
    case STYLE_SPARSE_PRESENCE_SCROLL:
        sheet->has_scroll_interaction_rules = true;
        break;
    default:
        break;
    }
}

/* Every bit the table can set: once a sheet has them all, a style
   attribute cannot add anything. */
#define STYLE_SPARSE_MODERN_BIT(name, alias, modern, typography, presence, \
                                validator) | (modern)
#define STYLE_SPARSE_TYPOGRAPHY_BIT(name, alias, modern, typography, \
                                    presence, validator) | (typography)
static const uint32_t style_sparse_modern_all =
    0u STYLE_SPARSE_PROPERTIES(STYLE_SPARSE_MODERN_BIT);
static const uint8_t style_sparse_typography_all = (uint8_t) (
    0u STYLE_SPARSE_PROPERTIES(STYLE_SPARSE_TYPOGRAPHY_BIT));
#undef STYLE_SPARSE_TYPOGRAPHY_BIT
#undef STYLE_SPARSE_MODERN_BIT

void style_sparse_note_inline(const Stylesheet *sheet, const char *text,
                              size_t length)
{
    if (sheet == NULL || text == NULL
        || (sheet->has_multicolumn_rules && sheet->has_cursor_rules
            && sheet->has_scroll_interaction_rules
            && sheet->modern_property_mask == style_sparse_modern_all
            && sheet->modern_typography_mask
                   == style_sparse_typography_all)) return;
    for (size_t at = 0; at < length;) {
        size_t end;
        if (!declaration_span(text, length, &at, &end)) break;
        size_t colon = at;
        while (colon < end && text[colon] != ':') colon++;
        if (colon < end) {
            const char *name = text + at;
            size_t name_length = colon - at;
            trim(&name, &name_length);
            int index = style_sparse_property_index(name, name_length);
            if (index >= 0)
                style_sparse_property_mark((Stylesheet *) sheet, index);
        }
        at = end + (end < length);
    }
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

bool style_inline_style_readable(const Stylesheet *sheet,
                                 lxb_dom_node_t *node)
{
    /* As inline_variable_value reads it. */
    size_t length = 0;
    return !(sheet != NULL && sheet->block_inline_style_attributes
             && !document_style_attribute_cssom_authorized(node))
        && document_attribute(node, "style", &length) != NULL;
}

static int transition_declaration_kind(const char *name, size_t length);
static bool add_transition_rule(Stylesheet *sheet, const char *selector,
                                size_t selector_length,
                                StyleTransitionKind kind, const char *value,
                                size_t value_length, unsigned specificity,
                                unsigned order, bool important,
                                PseudoElement pseudo);

static bool collect_custom_rules(Stylesheet *sheet, const char *selector,
                                 size_t selector_length,
                                 const char *declarations, size_t length,
                                 unsigned specificity, unsigned order,
                                 PseudoElement pseudo)
{
    /* These interaction states and :lang() are currently unsatisfied by the
       static matcher. Do not retain a second sparse copy of a rule that can
       never win; functional uses such as :not(:hover) remain eligible. */
    if (selector_has_direct_never_match_pseudo(
            selector, selector_length)) return true;
    unsigned declaration_order = 0;
    for (size_t at = 0; at < length; declaration_order++) {
        size_t end;
        if (!declaration_span(declarations, length, &at, &end)) break;
        size_t colon = at;
        while (colon < end && declarations[colon] != ':') colon++;
        if (colon < end) {
            const char *name = declarations + at;
            size_t name_length = colon - at;
            const char *value = declarations + colon + 1;
            size_t value_length = end - colon - 1;
            trim(&name, &name_length);
            trim(&value, &value_length);
            bool important = declaration_is_important(value, value_length);
            if (important) {
                value_length = declaration_value_length(value, value_length);
                trim(&value, &value_length);
            }
            unsigned packed_order = (order <= (UINT_MAX >> 8)
                                         ? order << 8
                                         : UINT_MAX - UINT8_MAX)
                | (declaration_order > UINT8_MAX
                       ? UINT8_MAX : declaration_order);
            int transition_kind =
                transition_declaration_kind(name, name_length);
            if (transition_kind >= 0
                && !add_transition_rule(
                       sheet, selector, selector_length,
                       (StyleTransitionKind) transition_kind, value,
                       value_length, specificity, packed_order, important,
                       pseudo)) return false;
            bool retained = name_length > 2
                && name[0] == '-' && name[1] == '-';
            const char *stored_name = name;
            size_t stored_name_length = name_length;
            char decoded[STYLE_CUSTOM_NAME_CAPACITY];
            if (style_decode_custom_name(name, name_length, decoded)) {
                retained = true;
                stored_name = decoded;
                stored_name_length = strlen(decoded);
            }
            if (!retained) {
                const char *canonical = retained_presentation_property(
                    name, name_length);
                if (canonical != NULL) {
                    retained = true;
                    stored_name = canonical;
                    stored_name_length = strlen(canonical);
                }
            }
            if (!retained) {
                int sparse = style_sparse_property_index(name, name_length);
                if (sparse >= 0) {
                    retained = true;
                    stored_name = style_sparse_properties[sparse].name;
                    stored_name_length = strlen(stored_name);
                    style_sparse_property_mark(sheet, sparse);
                }
            }
            if (retained
                && !add_custom_rule(sheet, selector, selector_length,
                                    stored_name, stored_name_length,
                                    value, value_length,
                                    specificity, packed_order,
                                    important, pseudo)) {
                return false;
            }
        }
        at = end + (end < length);
    }
    return true;
}

static bool value_has_font_math_function(const char *text, size_t length)
{
    static const char *const names[] = {"calc", "min", "max", "clamp"};
    for (size_t at = 0; at < length; at++) {
        if (at != 0) {
            unsigned char previous = (unsigned char) text[at - 1];
            if (isalnum(previous) || previous == '-' || previous == '_') {
                continue;
            }
        }
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
            size_t name_length = strlen(names[i]);
            if (at + name_length >= length
                || text[at + name_length] != '(') continue;
            bool equal = true;
            for (size_t j = 0; j < name_length; j++) {
                if (tolower((unsigned char) text[at + j])
                    != (unsigned char) names[i][j]) {
                    equal = false;
                    break;
                }
            }
            if (equal) return true;
        }
    }
    return false;
}

typedef struct {
    bool deferred[2];
    bool font_family[2];
    bool font_relative[2];
    bool non_font_relative[2];
    bool logical[2];
    bool dynamic[2];
    bool ch_relative[2];
    bool container_relative[2];
    bool deferred_content[2];
    bool deferred_image[2];
    /* The block's `all` value: 0 for none (or one Tilefinch ignores), else
       its STYLE_DECLARATION_ALL_* flag. */
    uint16_t all_value[2];
} StyleDeferredDeclarationAnalysis;

static bool style_property_may_set_pseudo_image(const char *name,
                                                size_t name_length)
{
    if (name == NULL || name_length == 0) return false;
    unsigned char first = (unsigned char) name[0] | 0x20u;
    if (first == 'b') {
        return span_case_equal(name, name_length, "background")
            || span_case_equal(name, name_length, "background-image");
    }
    if (first == 'm') {
        return span_case_equal(name, name_length, "mask")
            || span_case_equal(name, name_length, "mask-image");
    }
    if (name[0] == '-') {
        return span_case_equal(name, name_length, "-webkit-mask")
            || span_case_equal(name, name_length, "-webkit-mask-image");
    }
    if (first == 'a') {
        return span_case_equal(name, name_length, "all");
    }
    return false;
}

static void declarations_analyze_deferred_resolution(
    const char *text, size_t length,
    StyleDeferredDeclarationAnalysis *analysis)
{
    if (text == NULL || analysis == NULL) return;
    for (size_t at = 0; at < length;) {
        size_t end;
        if (!declaration_span(text, length, &at, &end)) break;
        size_t colon = at;
        while (colon < end && text[colon] != ':') colon++;
        if (colon < end) {
            const char *name = text + at;
            size_t name_length = colon - at;
            const char *value = text + colon + 1;
            size_t value_length = end - colon - 1;
            trim(&name, &name_length);
            trim(&value, &value_length);
            bool important = declaration_is_important(value, value_length);
            size_t slot = important ? 1u : 0u;
            if (important) {
                value_length = declaration_value_length(value, value_length);
                trim(&value, &value_length);
            }
            if (!(name_length > 2 && name[0] == '-' && name[1] == '-')) {
                if (span_case_equal(name, name_length, "all")) {
                    /* Last declaration at this importance wins. Unsupported
                       CSS-wide values remain an ordinary ignored declaration. */
                    analysis->all_value[slot] =
                        span_case_equal(value, value_length, "inherit")
                            ? STYLE_DECLARATION_ALL_INHERIT
                        : span_case_equal(value, value_length, "unset")
                            ? STYLE_DECLARATION_ALL_UNSET
                        : span_case_equal(value, value_length, "initial")
                            ? STYLE_DECLARATION_ALL_INITIAL : 0;
                }
                if (span_case_equal(name, name_length, "font")
                    || span_case_equal(name, name_length, "font-family")) {
                    /* Bare generic families cannot acquire a page font later.
                       Quoted names and named fallback stacks can. */
                    analysis->font_family[slot] =
                        span_case_equal(name, name_length, "font")
                        || !(span_case_equal(value, value_length, "sans-serif")
                             || span_case_equal(value, value_length, "serif")
                             || span_case_equal(value, value_length, "monospace")
                             || span_case_equal(value, value_length, "system-ui"));
                }
                bool prop_deferred = false;
                bool logical_property =
                    style_property_name_is_logical(name, name_length);
                if (logical_property) {
                    prop_deferred = true;
                    analysis->deferred[slot] = true;
                    analysis->logical[slot] = true;
                }
                if ((span_case_equal(name, name_length, "font-size")
                     || span_case_equal(name, name_length, "font"))
                    && value_has_font_math_function(value, value_length)) {
                    prop_deferred = true;
                    analysis->deferred[slot] = true;
                    analysis->font_relative[slot] = true;
                    analysis->dynamic[slot] = true;
                }
                for (size_t i = colon + 1; i + 4 <= end; i++) {
                    if (text[i] == 'v'
                        && memcmp(text + i, "var(", 4) == 0) {
                        prop_deferred = true;
                        analysis->deferred[slot] = true;
                        analysis->dynamic[slot] = true;
                        break;
                    }
                }
                /* Font-relative used lengths cannot be folded while a rule
                   is compiled: the element's inherited/computed font is not
                   known until the rule is applied. Retain only declaration
                   blocks that actually contain an em/rem token; the compact
                   deferred program reparses those properties against the
                   per-node font basis. */
                for (size_t i = colon + 1; i + 2 <= end; i++) {
                    size_t unit_length = 0;
                    /* ASCII case folding: the unit letters have no other
                       spelling, and most bytes are none of r, e, c. */
                    unsigned char first = (unsigned char) text[i] | 0x20u;
                    if (first != 'r' && first != 'e' && first != 'c')
                        continue;
                    unsigned char second =
                        (unsigned char) text[i + 1] | 0x20u;
                    if (first == 'r' && i + 3 <= end && second == 'e'
                        && ((unsigned char) text[i + 2] | 0x20u) == 'm') {
                        unit_length = 3;
                    } else if (first == 'e' && second == 'm') {
                        unit_length = 2;
                    } else if (first == 'c' && second == 'h') {
                        unit_length = 2;
                        analysis->ch_relative[slot] = true;
                    }
                    if (unit_length == 0 || i == colon + 1) continue;
                    unsigned char before = (unsigned char) text[i - 1];
                    unsigned char after = i + unit_length < end
                        ? (unsigned char) text[i + unit_length] : 0;
                    bool value_before = isdigit(before) || before == '.'
                                        || before == ')';
                    bool identifier_after = isalnum(after) || after == '-'
                                            || after == '_'
                                            || after >= 0x80u;
                    if (value_before && !identifier_after) {
                        prop_deferred = true;
                        analysis->deferred[slot] = true;
                        analysis->font_relative[slot] = true;
                        analysis->dynamic[slot] = true;
                        if (!span_case_equal(name, name_length, "font-size")
                            && !span_case_equal(name, name_length, "font")) {
                            analysis->non_font_relative[slot] = true;
                        }
                        break;
                    }
                }
                /* Container-relative units depend on the nearest measured
                   query container, so stylesheet-build-time viewport
                   folding would freeze one value for every matching node.
                   Reuse the compact per-node deferred program. */
                static const char *const container_units[] = {
                    "cqw", "cqh", "cqi", "cqb", "cqmin", "cqmax"
                };
                for (size_t i = colon + 1; i < end; i++) {
                    /* Every container unit starts "cq". */
                    if (((unsigned char) text[i] | 0x20u) != 'c'
                        || i + 1 >= end
                        || ((unsigned char) text[i + 1] | 0x20u) != 'q')
                        continue;
                    for (size_t unit = 0;
                         unit < sizeof(container_units)
                                / sizeof(container_units[0]); unit++) {
                        size_t unit_length = strlen(container_units[unit]);
                        if (i + unit_length > end
                            || strncasecmp(
                                text + i, container_units[unit],
                                unit_length) != 0
                            || i == colon + 1) continue;
                        unsigned char before =
                            (unsigned char) text[i - 1];
                        unsigned char after = i + unit_length < end
                            ? (unsigned char) text[i + unit_length] : 0;
                        if ((isdigit(before) || before == '.'
                             || before == ')')
                            && !(isalnum(after) || after == '-'
                                 || after == '_' || after >= 0x80u)) {
                            prop_deferred = true;
                            analysis->deferred[slot] = true;
                            analysis->non_font_relative[slot] = true;
                            analysis->dynamic[slot] = true;
                            analysis->container_relative[slot] = true;
                            i = end;
                            break;
                        }
                    }
                }
                if (prop_deferred) {
                    if (span_case_equal(name, name_length, "content")
                        || span_case_equal(name, name_length, "all")) {
                        analysis->deferred_content[slot] = true;
                    }
                    if (style_property_may_set_pseudo_image(
                            name, name_length)) {
                        analysis->deferred_image[slot] = true;
                    }
                }
            }
        }
        at = end + (end < length);
    }
    for (size_t s = 0; s < 2u; s++) {
        if (analysis->all_value[s] == STYLE_DECLARATION_ALL_INHERIT) {
            analysis->deferred_content[s] = true;
            analysis->deferred_image[s] = true;
        }
    }
}

/* Extracts only custom properties (`--*`) for `:root` without running the
   full property parser on standard declarations. */
static bool style_collect_root_variables_fast(Stylesheet *sheet,
                                              const char *text, size_t length)
{
    if (sheet == NULL || text == NULL || length == 0) return true;
    for (size_t at = 0; at < length;) {
        size_t end;
        if (!declaration_span(text, length, &at, &end)) break;
        size_t colon = at;
        while (colon < end && text[colon] != ':') colon++;
        if (colon < end) {
            const char *name = text + at;
            size_t name_length = colon - at;
            trim(&name, &name_length);
            if (name_length > 2u && name[0] == '-' && name[1] == '-') {
                const char *value = text + colon + 1;
                size_t value_length = end - colon - 1;
                trim(&value, &value_length);
                if (declaration_is_important(value, value_length)) {
                    value_length = declaration_value_length(value, value_length);
                    trim(&value, &value_length);
                }
                if (!style_set_variable(
                        sheet, name, name_length, value, value_length))
                    return false;
            }
        }
        at = end + (end < length);
    }
    return true;
}

/* Materializes a lazily stored declaration block in-place on its first
   selector match (or focus probe). Keeps the arena-backed raw text intact so
   declaration_index_slots hashing and head_mark rollback remain invariant. */
bool stylesheet_materialize_declaration(Stylesheet *sheet,
                                        uint32_t declaration_index,
                                        uint8_t image_source_slot)
{
    if (sheet == NULL || declaration_index >= sheet->declaration_count)
        return false;
    StyleDeclaration *decl = &sheet->declarations[declaration_index];
    if ((decl->deferred_program_reserved & STYLE_DEFERRED_LAZY_UNPARSED) == 0)
        return true;
    const char *raw = decl->deferred_declarations;
    size_t raw_length = decl->deferred_length;
    if (raw == NULL || raw_length == 0) {
        decl->deferred_program_reserved &=
            (uint16_t) ~STYLE_DEFERRED_LAZY_UNPARSED;
        return true;
    }
    bool important =
        (decl->deferred_program_reserved & STYLE_DEFERRED_LAZY_IMPORTANT) != 0;
    size_t slot = important ? 1u : 0u;
    StyleResolveScratch saved_scratch = {0};
    bool has_scratch = sheet->resolve_scratch != NULL;
    if (has_scratch) {
        saved_scratch = *sheet->resolve_scratch;
        /* Parse-time invariant: clear per-element resolution context (node,
           pseudo, font/container basis) so shared declaration values never
           bake one element's scoped custom properties or font basis. */
        memset(sheet->resolve_scratch, 0, sizeof(*sheet->resolve_scratch));
        sheet->resolve_scratch->adopted_scope_node =
            saved_scratch.adopted_scope_node;
        sheet->resolve_scratch->adopted_scope_tokens_scope =
            saved_scratch.adopted_scope_tokens_scope;
        sheet->resolve_scratch->adopted_scope_mask =
            saved_scratch.adopted_scope_mask;
        sheet->resolve_scratch->shadow_parent_node =
            saved_scratch.shadow_parent_node;
        sheet->resolve_scratch->shadow_parent_tokens_scope =
            saved_scratch.shadow_parent_tokens_scope;
        sheet->resolve_scratch->shadow_parent_is_host =
            saved_scratch.shadow_parent_is_host;
        if (!stylesheet_select_image_source_slot(sheet, image_source_slot)) {
            *sheet->resolve_scratch = saved_scratch;
            return false;
        }
    }
    uint64_t saved_var_lookups = sheet->variable_lookup_calls;
    ComputedStyle values = {0};
    uint64_t mask = 0;
    uint64_t mask_high = 0;
    uint64_t inherit_mask = 0;
    bool parsed = style_parse_declarations(
        sheet, raw, raw_length, &values, &mask, &mask_high, &inherit_mask,
        false, important ? 1 : 0, NULL, NULL);
    sheet->variable_lookup_calls = saved_var_lookups;
    if (has_scratch) *sheet->resolve_scratch = saved_scratch;
    if (!parsed) return false;
    StyleDeferredDeclarationAnalysis deferred = {0};
    declarations_analyze_deferred_resolution(raw, raw_length, &deferred);
    if (deferred.container_relative[slot]) {
        sheet->has_container_relative_units = true;
    }
    if (deferred.font_family[slot]
        && (mask & S_FONT_FAMILY) != 0
        && !font_family_is_web(values.font_family)) {
        deferred.deferred[slot] = true;
        deferred.dynamic[slot] = true;
    }
    uint32_t values_offset = 0;
    uint16_t values_length = 0;
    if (mask != 0 || mask_high != 0 || inherit_mask != 0) {
        uint8_t encoded[STYLE_DECLARATION_VALUES_ENCODED_MAX];
        size_t encoded_length = style_declaration_values_encode(
            &values, encoded, sizeof(encoded));
        if (!style_declaration_values_append(
                sheet, encoded, encoded_length, &values_offset)) {
            return false;
        }
        values_length = (uint16_t) encoded_length;
    }
    uint32_t deferred_program_offset = UINT32_MAX;
    uint16_t deferred_program_count = 0;
    if (deferred.deferred[slot]) {
        if (!sheet->image_declarations_use_variables) {
            sheet->image_declarations_use_variables =
                style_block_image_uses_variable(raw, raw_length);
        }
        (void) style_compile_deferred_program(
            sheet, raw, raw_length,
            &deferred_program_offset, &deferred_program_count);
    }
    /* Reload pointer in case pools grew; sheet->declarations itself never
       reallocates during materialization. */
    decl = &sheet->declarations[declaration_index];
    decl->mask = mask;
    decl->mask_high = mask_high;
    decl->inherit_mask = inherit_mask;
    decl->values_offset = values_offset;
    decl->values_length = values_length;
    decl->values_flags = (uint16_t) (
        style_declaration_values_summary(&values)
        | (decl->values_flags & STYLE_DECLARATION_VALUES_PRESCAN_MASK)
        | (deferred.deferred_content[slot]
               ? STYLE_DECLARATION_VALUES_DEFERRED_CONTENT : 0)
        | (deferred.deferred_image[slot]
               ? STYLE_DECLARATION_VALUES_DEFERRED_IMAGE : 0));
    decl->deferred_program_offset = deferred_program_offset;
    decl->deferred_program_count = deferred_program_count;
    uint16_t reserved = (uint16_t) (
        (decl->deferred_program_reserved
         & (STYLE_DEFERRED_ARENA_BACKED | STYLE_DEFERRED_LAZY_IMPORTANT))
        | deferred.all_value[slot]);
    if (deferred.deferred[slot]) {
        reserved |= STYLE_DEFERRED_HAS_DYNAMIC;
        if (!span_contains_text(raw, raw_length, "font-size")) {
            reserved |= STYLE_DEFERRED_NO_FONT_SIZE;
        }
    }
    if (deferred.font_relative[slot]) reserved |= STYLE_DEFERRED_FONT_RELATIVE;
    if (deferred.non_font_relative[slot])
        reserved |= STYLE_DEFERRED_NON_FONT_RELATIVE;
    if (deferred.logical[slot]) reserved |= STYLE_DEFERRED_LOGICAL;
    if (deferred.dynamic[slot]) reserved |= STYLE_DEFERRED_DYNAMIC;
    if (deferred.ch_relative[slot]) reserved |= STYLE_DEFERRED_CH;
    if (sheet->head_mark.state == STYLE_HEAD_MARK_SET
        && declaration_index < sheet->head_mark.declaration_count) {
        reserved |= STYLE_DEFERRED_AFTER_HEAD_MARK;
    }
    decl->deferred_program_reserved = reserved;
    return true;
}

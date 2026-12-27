/* Bounded CSS size-container queries.
 *
 * Definitions are retained once per stylesheet. Geometry lives only for the
 * duration of a layout build in an open-addressed table, keeping the common
 * per-node ComputedStyle unchanged on the PSP.
 */

#include "style_budget_category.h"
#include "style_cache_internal.h"
#include "style_internal.h"

#include <stdlib.h>

/* Geometry table for a first pass with nothing measured yet (the measured
   collection sizes its own from the boxes). */
#define STYLE_CONTAINER_LOG_STATE_GUESS 512u
/* Evaluations one pass may log before it is declared unverifiable. */
#define STYLE_CONTAINER_LOG_INITIAL 256u
#define STYLE_CONTAINER_LOG_LIMIT 16384u

static bool query_identifier_character(char value)
{
    unsigned char c = (unsigned char) value;
    return isalnum(c) || value == '-' || value == '_';
}

/* The axes a condition's size features need a container to answer on (CSS
   Containment 3 size features): width and inline-size need the inline axis,
   height and block-size the block axis, and aspect-ratio and orientation,
   which relate the two, need both. min-/max- prefixes and range forms query
   the same features. style() needs none. False when the condition holds a
   scroll-state() query, which no container answers. */
static bool container_condition_axes(const char *condition, size_t length,
                                     StyleContainerQuery *query)
{
    for (size_t at = 0; at < length;) {
        if (!query_identifier_character(condition[at])
            || isdigit((unsigned char) condition[at])) {
            at++;
            continue;
        }
        /* A whole word that does not start with a digit: `10px` is one
           dimension, never the identifier `px`. */
        size_t end = at;
        while (end < length && query_identifier_character(condition[end])) {
            end++;
        }
        const char *word = condition + at;
        size_t word_length = end - at;
        at = end;
        if (end < length && condition[end] == '(') {
            if (span_case_equal(word, word_length, "scroll-state"))
                return false;
            if (span_case_equal(word, word_length, "style")) {
                query->reads_style = true;
                for (unsigned nesting = 0; at < length; at++) {
                    if (condition[at] == '(') nesting++;
                    else if (condition[at] == ')' && --nesting == 0) break;
                }
            }
            continue;
        }
        if (span_case_equal(word, word_length, "orientation")) {
            query->needs_inline_size = query->needs_block_size = true;
            continue;
        }
        if (word_length > 4 && (span_case_equal(word, 4, "min-")
                                || span_case_equal(word, 4, "max-"))) {
            word += 4;
            word_length -= 4;
        }
        if (span_case_equal(word, word_length, "width")
            || span_case_equal(word, word_length, "inline-size")) {
            query->needs_inline_size = true;
        } else if (span_case_equal(word, word_length, "height")
                   || span_case_equal(word, word_length, "block-size")) {
            query->needs_block_size = true;
        } else if (span_case_equal(word, word_length, "aspect-ratio")) {
            query->needs_inline_size = query->needs_block_size = true;
        }
    }
    return true;
}

bool style_register_container_query(Stylesheet *sheet,
                                    const char *prelude, size_t length,
                                    uint8_t parent_query,
                                    uint8_t *query_id)
{
    if (query_id == NULL) return false;
    *query_id = 0;
    if (sheet == NULL || sheet->budget == NULL || prelude == NULL) {
        return true;
    }
    trim(&prelude, &length);
    if (length == 0 || length > UINT16_MAX) return true;
    if (sheet->conditional_queries == NULL) {
        sheet->conditional_queries = budget_calloc(
            sheet->budget, 1, sizeof(*sheet->conditional_queries));
        if (sheet->conditional_queries == NULL) return false;
    }
    StyleConditionalQueries *queries = sheet->conditional_queries;

    /* The prelude is [ <container-name> ]? <container-query>. A name is a
       <custom-ident> other than none, and, not and or (CSS Containment 3),
       so a leading `not` opens the condition instead of naming a
       container, as does style(. No container answers another function. */
    const char *name = prelude;
    size_t name_length = 0;
    while (name_length < length
           && query_identifier_character(prelude[name_length])) {
        name_length++;
    }
    if (name_length < length && prelude[name_length] == '(') {
        if (name_length != 0 && !span_case_equal(name, name_length, "style"))
            return true;
        name_length = 0;
    } else if (name_length != 0 && name_length < length
               && !isspace((unsigned char) prelude[name_length])) {
        return true;
    }
    if (span_case_equal(name, name_length, "not")) name_length = 0;
    else if (span_case_equal(name, name_length, "and")
             || span_case_equal(name, name_length, "or")
             || span_case_equal(name, name_length, "none")) return true;
    size_t condition_at = name_length;
    while (condition_at < length
           && isspace((unsigned char) prelude[condition_at])) {
        condition_at++;
    }
    if (condition_at == length) {
        /* A name-only query selects a named ancestor without requiring size
           containment. */
        if (name_length == 0) return true;
    } else if (prelude[condition_at] != '('
               && !(name_length == 0 && condition_at == 0)) {
        /* After a name, the condition starts with '(', style( or `not`. */
        size_t keyword = 0;
        while (condition_at + keyword < length
               && query_identifier_character(prelude[condition_at + keyword])) {
            keyword++;
        }
        if (!span_case_equal(prelude + condition_at, keyword, "not")
            && !(span_case_equal(prelude + condition_at, keyword, "style")
                 && condition_at + keyword < length
                 && prelude[condition_at + keyword] == '(')) {
            return true;
        }
    }

    StyleContainerQuery query = {
        .name = name, .name_length = (uint16_t) name_length,
        .condition = prelude + condition_at,
        .condition_length = (uint16_t) (length - condition_at),
        .parent = parent_query
    };
    /* A condition without any size feature or style() (a media-only
       feature, say) can never match a container, so it is not retained. */
    if (query.condition_length != 0
        && (!container_condition_axes(query.condition, query.condition_length,
                                      &query)
            || (!query.needs_inline_size && !query.needs_block_size
                && !query.reads_style))) return true;
    if (parent_query != 0 && queries->queries[parent_query - 1u].reads_style)
        query.reads_style = true;
    /* Utility CSS repeats one prelude per class: identical queries share an
       id, so the ids are spent on distinct conditions. */
    for (size_t i = 0; i < queries->query_count; i++) {
        const StyleContainerQuery *known = &queries->queries[i];
        if (known->parent == query.parent
            && known->name_length == query.name_length
            && known->condition_length == query.condition_length
            && memcmp(known->name, query.name, query.name_length) == 0
            && memcmp(known->condition, query.condition,
                      query.condition_length) == 0) {
            *query_id = (uint8_t) (i + 1u);
            return true;
        }
    }
    if (queries->query_count >= STYLE_CONTAINER_QUERY_LIMIT) return true;
    query.name = stylesheet_store_text(sheet, query.name, query.name_length);
    query.condition = stylesheet_store_text(sheet, query.condition,
                                            query.condition_length);
    if (query.name == NULL || query.condition == NULL
        || !style_table_reserve(sheet, (void **) &queries->queries,
                                &queries->query_capacity,
                                queries->query_count + 1u,
                                STYLE_CONTAINER_QUERY_LIMIT, sizeof(query)))
        return false;
    queries->queries[queries->query_count++] = query;
    *query_id = queries->query_count;
    return true;
}

static size_t container_pointer_hash(const void *pointer)
{
    uintptr_t value = (uintptr_t) pointer;
    value ^= value >> 16;
    value *= (uintptr_t) UINT32_C(0x7feb352d);
    value ^= value >> 15;
    return (size_t) value;
}

static StyleContainerState *container_state_find(
    const Stylesheet *sheet, lxb_dom_node_t *node)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL || node == NULL) {
        return NULL;
    }
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    if (scratch->container_states == NULL
        || scratch->container_state_capacity == 0) return NULL;
    size_t mask = scratch->container_state_capacity - 1u;
    size_t home = container_pointer_hash(node) & mask;
    for (size_t probe = 0; probe < 8; probe++) {
        StyleContainerState *state =
            &scratch->container_states[(home + probe) & mask];
        if (!state->occupied) return NULL;
        if (state->node == node) return state;
    }
    return NULL;
}

static bool parse_container_type_value(const char *value, size_t length,
                                       uint8_t *type)
{
    trim(&value, &length);
    if (span_case_equal(value, length, "size")) {
        *type = STYLE_CONTAINER_TYPE_SIZE;
        return true;
    }
    if (span_case_equal(value, length, "inline-size")) {
        *type = STYLE_CONTAINER_TYPE_INLINE_SIZE;
        return true;
    }
    if (span_case_equal(value, length, "normal")) {
        *type = STYLE_CONTAINER_TYPE_NONE;
        return true;
    }
    return false;
}

static bool container_list_names(const char *list, const char *name,
                                 size_t length)
{
    while (*list != '\0') {
        while (isspace((unsigned char) *list)) list++;
        size_t word = strcspn(list, " \t\n\r\f");
        if (word == length && memcmp(list, name, length) == 0) return true;
        list += word;
    }
    return false;
}

/* The id of a container's list of names, or 0 when no query uses one. */
static uint32_t container_name_list(Stylesheet *sheet, const char *value,
                                    size_t length)
{
    StyleConditionalQueries *queries = sheet->conditional_queries;
    if (queries == NULL || span_case_equal(value, length, "none")) return 0;
    for (size_t i = 0; i < queries->name_list_count; i++)
        if (strlen(queries->name_lists[i]) == length
            && memcmp(queries->name_lists[i], value, length) == 0)
            return (uint32_t) i + 1u;
    size_t used = 0;
    while (used < queries->query_count
           && (queries->queries[used].name_length == 0
               || !container_list_names(value, queries->queries[used].name,
                                        queries->queries[used].name_length)))
        used++;
    if (used == queries->query_count
        || !style_table_reserve(sheet, (void **) &queries->name_lists,
                                &queries->name_list_capacity,
                                queries->name_list_count + 1u,
                                STYLE_CONTAINER_NAME_LIST_LIMIT,
                                sizeof(*queries->name_lists))) return 0;
    const char *stored = stylesheet_store_text(sheet, value, length);
    if (stored == NULL) return 0;
    queries->name_lists[queries->name_list_count++] = stored;
    return queries->name_list_count;
}

bool stylesheet_has_container_queries(const Stylesheet *sheet)
{
    if (sheet == NULL) return false;
    return sheet->has_container_relative_units
        || (sheet->conditional_queries != NULL
            && sheet->conditional_queries->query_count != 0);
}

bool style_container_layout_state_begin(Stylesheet *sheet, Budget *budget,
                                        size_t expected_containers)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL || budget == NULL) {
        return false;
    }
    style_container_layout_state_clear(sheet);
    size_t capacity = 16;
    size_t wanted = expected_containers > 512 ? 512
        : expected_containers;
    while (capacity < wanted * 2 && capacity < 1024) capacity *= 2;
    StyleContainerState *states = budget_calloc_category(
        budget, BUDGET_CATEGORY_LAYOUT, capacity, sizeof(*states));
    if (states == NULL) return false;
    StyleContainerMatchCacheEntry *matches = budget_calloc_category(
        budget, BUDGET_CATEGORY_LAYOUT, 64, sizeof(*matches));
    if (matches == NULL) {
        budget_free(budget, states);
        return false;
    }
    sheet->resolve_scratch->container_states = states;
    sheet->resolve_scratch->container_state_capacity = capacity;
    sheet->resolve_scratch->container_match_cache = matches;
    sheet->resolve_scratch->container_match_cache_capacity = 64;
    return true;
}

static void container_state_store(Stylesheet *sheet, lxb_dom_node_t *node,
                                  uint32_t names, uint8_t type,
                                  int content_width, int content_height)
{
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    size_t mask = scratch->container_state_capacity - 1u;
    size_t home = container_pointer_hash(node) & mask;
    content_width = content_width < 0 ? 0 : content_width;
    content_height = content_height < 0 ? 0 : content_height;
    for (size_t probe = 0; probe < 8; probe++) {
        StyleContainerState *state =
            &scratch->container_states[(home + probe) & mask];
        if (!state->occupied || state->node == node) {
            if (state->occupied && state->name_list == names
                && state->type == type
                && state->content_width == content_width
                && state->content_height == content_height) return;
            if (!state->occupied) scratch->container_state_count++;
            *state = (StyleContainerState) {
                .node = node,
                .name_list = names,
                .content_width = content_width,
                .content_height = content_height,
                .type = type,
                .occupied = true
            };
            sheet->container_state_generation++;
            /* A cached result may select this container through any of its
               ancestors or nested queries. The small bounded table is cheap
               to clear; keeping a result across this change is not valid. */
            if (scratch->container_match_cache != NULL)
                memset(scratch->container_match_cache, 0,
                    scratch->container_match_cache_capacity
                        * sizeof(*scratch->container_match_cache));
            if (STYLE_TRACE(sheet, LAYOUT)) {
                fprintf(stderr,
                        "style-container-state node=%p type=%u names=%u "
                        "content=%dx%d\n",
                        (void *) node, (unsigned) type, (unsigned) names,
                        state->content_width, state->content_height);
            }
            return;
        }
    }
    /* A pathological collision cluster degrades by omitting this container,
       never by growing an unbounded chain. */
}

/* Whether `node` establishes a container, and its type and names. Resolved
   with the geometry table hidden: size-querying container-type is
   circular by definition. */
static void container_establishment(Stylesheet *sheet, lxb_dom_node_t *node,
                                    uint8_t *type, uint32_t *names)
{
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    *type = STYLE_CONTAINER_TYPE_NONE;
    *names = 0;
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    struct StyleLongValue *mark = sheet->long_values;
    char *text;

    /* Container establishment itself is resolved without the table being
       assembled. This avoids order-dependent partial state while node boxes
       are inserted. Size-querying container-type is circular by definition. */
    StyleContainerState *saved_states = scratch->container_states;
    size_t saved_capacity = scratch->container_state_capacity;
    scratch->container_states = NULL;
    scratch->container_state_capacity = 0;
    if ((text = style_retained_property_text(sheet, node, "container", 9,
                                             small)) != NULL) {
        /* A recognized type may stand alone. Any other token is the
           name-only shorthand and leaves the type at normal. */
        char *slash = strchr(text, '/');
        const char *name = text;
        size_t name_length = slash == NULL ? strlen(text)
                                           : (size_t) (slash - text);
        trim(&name, &name_length);
        if (slash != NULL)
            (void) parse_container_type_value(slash + 1, strlen(slash + 1),
                                              type);
        if (slash != NULL
            || !parse_container_type_value(name, name_length, type)) {
            text[(size_t) (name - text) + name_length] = '\0';
            *names = container_name_list(sheet, name, name_length);
        }
    }
    if ((text = style_retained_property_text(sheet, node, "container-type",
                                             14, small)) != NULL)
        (void) parse_container_type_value(text, strlen(text), type);
    if ((text = style_retained_property_text(sheet, node, "container-name",
                                             14, small)) != NULL)
        *names = container_name_list(sheet, text, strlen(text));
    style_long_values_end(sheet, mark);
    scratch->container_states = saved_states;
    scratch->container_state_capacity = saved_capacity;
}

int style_contain_intrinsic_length(const Stylesheet *sheet,
                                   lxb_dom_node_t *node, bool block_axis)
{
    char value[96];
    const char *longhand = block_axis ? "contain-intrinsic-height"
                                      : "contain-intrinsic-width";
    bool pair = !style_retained_property_value(
        sheet, node, longhand, strlen(longhand), value, sizeof(value));
    if (pair && !style_retained_property_value(
            sheet, node, "contain-intrinsic-size", 22, value, sizeof(value)))
        return 0;
    size_t cursor = 0, start = 0, end = 0, length = strlen(value);
    unsigned count = 0;
    int size = 0;
    while (style_next_top_level_token(value, length, &cursor, &start, &end)) {
        if (end - start == 4
            && strncasecmp(value + start, "auto", 4) == 0) continue;
        bool percent = false;
        size = style_parse_length(sheet, value + start, end - start, 0,
                                  &percent);
        if (percent || size < 0) size = 0;
        if (!pair || !block_axis || count++ != 0) break;
    }
    return size;
}

bool style_container_layout_state_add(Stylesheet *sheet,
                                      lxb_dom_node_t *node,
                                      int content_width,
                                      int content_height,
                                      int padding_horizontal,
                                      int padding_vertical)
{
    return style_container_layout_state_add_contained(
        sheet, node, content_width, content_height, padding_horizontal,
        padding_vertical, -1);
}

bool style_container_layout_state_add_contained(Stylesheet *sheet,
                                                lxb_dom_node_t *node,
                                                int content_width,
                                                int content_height,
                                                int padding_horizontal,
                                                int padding_vertical,
                                                int size_contained_height)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL || node == NULL) {
        return false;
    }
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    if (scratch->container_states == NULL
        || scratch->container_state_capacity == 0) return false;

    uint8_t type = STYLE_CONTAINER_TYPE_NONE;
    uint32_t names = 0;
    container_establishment(sheet, node, &type, &names);
    if (type == STYLE_CONTAINER_TYPE_NONE && names == 0) return true;

    /* LayoutNodeBox client dimensions describe the padding box. Probe layout
       retains the already-resolved padding sums in a compact sidecar, so an
       actual container does not trigger a second ancestor/cascade walk. */
    content_width -= padding_horizontal;
    content_height -= padding_vertical;
    /* Size containment: the layout still sizes the box by its content, but
       its block-axis queries answer as browsers do, and never against
       content their own rules resize. */
    if (type == STYLE_CONTAINER_TYPE_SIZE && size_contained_height >= 0)
        content_height = size_contained_height;

    container_state_store(sheet, node, names, type, content_width,
                          content_height);
    return true;
}

void style_container_live_update(Stylesheet *sheet, lxb_dom_node_t *node,
                                 int content_width, int content_height)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL || node == NULL
        || !style_container_log_active(sheet)
        || sheet->resolve_scratch->container_states == NULL) return;
    uint8_t type = STYLE_CONTAINER_TYPE_NONE;
    uint32_t names = 0;
    container_establishment(sheet, node, &type, &names);
    if (type == STYLE_CONTAINER_TYPE_NONE && names == 0) return;
    /* The height the last measured pass recorded stands (it knows, say,
       a flex item's stretched size, which this box cannot yet). A size
       container's contained height is the first guess without one. */
    const StyleContainerState *known = container_state_find(sheet, node);
    if (known != NULL) content_height = known->content_height;
    else if (content_height < 0 || type != STYLE_CONTAINER_TYPE_SIZE)
        content_height = 0;
    container_state_store(sheet, node, names, type, content_width,
                          content_height);
}

uint32_t style_container_consults(const Stylesheet *sheet)
{
    return sheet == NULL ? 0 : sheet->container_consults;
}

static StyleContainerLog *container_log_of(const Stylesheet *sheet)
{
    return sheet == NULL || sheet->resolve_scratch == NULL
        ? NULL : sheet->resolve_scratch->container_log;
}

bool style_container_log_active(const Stylesheet *sheet)
{
    const StyleContainerLog *log = container_log_of(sheet);
    return log != NULL && log->active;
}

bool style_container_log_begin(Stylesheet *sheet, Budget *budget,
                               const void *owner)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL || budget == NULL
        || sheet->budget == NULL || owner == NULL
        || sheet->has_container_relative_units
        || sheet->conditional_queries == NULL
        || style_container_log_active(sheet)) return false;
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    if (scratch->container_states == NULL) {
        /* No measured geometry yet: start an empty table the pass fills as
           it goes (an absent container answers as it did before). */
        if (!style_container_layout_state_begin(
                sheet, budget, STYLE_CONTAINER_LOG_STATE_GUESS)) return false;
    } else if (scratch->container_match_cache != NULL) {
        /* Results cached by an earlier pass were logged by that pass. */
        memset(scratch->container_match_cache, 0,
               scratch->container_match_cache_capacity
                   * sizeof(*scratch->container_match_cache));
    }
    StyleContainerLog *log = scratch->container_log;
    if (log == NULL) {
        log = budget_calloc_category(sheet->budget, BUDGET_CATEGORY_LAYOUT,
                                     1, sizeof(*log));
        if (log == NULL) return false;
        log->entries = budget_malloc_category(
            sheet->budget, BUDGET_CATEGORY_LAYOUT,
            STYLE_CONTAINER_LOG_INITIAL * sizeof(*log->entries));
        if (log->entries == NULL) {
            budget_free(sheet->budget, log);
            return false;
        }
        log->capacity = STYLE_CONTAINER_LOG_INITIAL;
        scratch->container_log = log;
    }
    log->count = 0;
    log->overflow = false;
    log->owner = owner;
    log->active = true;
    return true;
}

void style_container_log_end(Stylesheet *sheet, const void *owner)
{
    StyleContainerLog *log = container_log_of(sheet);
    if (log == NULL || log->owner != owner) return;
    log->active = false;
    log->owner = NULL;
}

void style_container_log_release(Stylesheet *sheet)
{
    StyleContainerLog *log = container_log_of(sheet);
    if (log == NULL) return;
    if (sheet->budget != NULL) {
        budget_free(sheet->budget, log->entries);
        budget_free(sheet->budget, log);
    }
    sheet->resolve_scratch->container_log = NULL;
}

static void container_log_note(Stylesheet *sheet, StyleContainerLog *log,
                               lxb_dom_node_t *node, uint8_t query_id,
                               bool matched)
{
    if (log->overflow) return;
    if (log->count == log->capacity) {
        size_t capacity = log->capacity * 2u;
        StyleContainerLogEntry *grown =
            capacity > STYLE_CONTAINER_LOG_LIMIT || sheet->budget == NULL
            ? NULL
            : budget_realloc_category(sheet->budget, BUDGET_CATEGORY_LAYOUT,
                                      log->entries,
                                      capacity * sizeof(*grown));
        if (grown == NULL) {
            /* Unverifiable, never wrong: the pass is rebuilt. */
            log->overflow = true;
            return;
        }
        log->entries = grown;
        log->capacity = capacity;
    }
    log->entries[log->count++] = (StyleContainerLogEntry) {
        .node = node, .query = query_id, .matched = matched
    };
}

void style_container_layout_state_clear(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL) return;
    sheet->container_state_generation++;
    sheet->container_state_complete = false;
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    if (scratch->container_states != NULL && sheet->budget != NULL) {
        budget_free(sheet->budget, scratch->container_states);
    }
    if (scratch->container_match_cache != NULL && sheet->budget != NULL) {
        budget_free(sheet->budget, scratch->container_match_cache);
    }
    scratch->container_states = NULL;
    scratch->container_match_cache = NULL;
    scratch->container_state_capacity = 0;
    scratch->container_state_count = 0;
    scratch->container_match_cache_capacity = 0;
    scratch->container_inline_basis = 0;
    scratch->container_block_basis = 0;
    scratch->container_basis_active = false;
}

bool style_container_layout_state_present(const Stylesheet *sheet)
{
    return sheet != NULL && sheet->resolve_scratch != NULL
        && sheet->resolve_scratch->container_states != NULL;
}

uint64_t style_container_layout_state_signature(const Stylesheet *sheet)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL) return 0;
    const StyleResolveScratch *scratch = sheet->resolve_scratch;
    uint64_t hash = UINT64_C(1469598103934665603);
    for (size_t i = 0; i < scratch->container_state_capacity; i++) {
        const StyleContainerState *state = &scratch->container_states[i];
        if (!state->occupied) continue;
        uint64_t values[] = {
            (uint64_t) (uintptr_t) state->node,
            state->name_list,
            (uint32_t) state->content_width,
            (uint32_t) state->content_height,
            state->type
        };
        for (size_t j = 0; j < sizeof(values) / sizeof(values[0]); j++) {
            hash ^= values[j];
            hash *= UINT64_C(1099511628211);
        }
    }
    hash ^= scratch->container_state_count;
    return scratch->container_state_count == 0 ? 0 : hash;
}

static bool query_applies_to_container(const Stylesheet *sheet,
                                       const StyleContainerQuery *query,
                                       const StyleContainerState *state)
{
    return (query->name_length == 0
            || (state->name_list != 0
                && container_list_names(
                       sheet->conditional_queries
                           ->name_lists[state->name_list - 1u],
                       query->name, query->name_length)))
        && (!query->needs_block_size
            || state->type == STYLE_CONTAINER_TYPE_SIZE)
        && (!query->needs_inline_size
            || state->type != STYLE_CONTAINER_TYPE_NONE);
}

static bool container_condition_matches(const Stylesheet *sheet,
    const StyleContainerQuery *query, lxb_dom_node_t *node, int width,
    int height)
{
    return style_container_condition_matches(
        sheet, node, query->condition, query->condition_length, width, height,
        sheet->viewport_width, sheet->viewport_height);
}

size_t style_container_geometry_snapshot(
    const Stylesheet *sheet, StyleContainerGeometry *saved)
{
    const StyleResolveScratch *scratch = sheet->resolve_scratch;
    if (scratch == NULL || scratch->container_states == NULL
        || scratch->container_state_count > STYLE_CONTAINER_GEOMETRY_LIMIT)
        return SIZE_MAX;
    size_t count = 0, expected = scratch->container_state_count;
    for (size_t i = 0; i < scratch->container_state_capacity && count < expected; i++) {
        const StyleContainerState *state = &scratch->container_states[i];
        if (!state->occupied) continue;
        saved[count++] = (StyleContainerGeometry) {
            state->node, state->name_list, state->content_width,
            state->content_height, state->type
        };
    }
    return count == expected ? count : SIZE_MAX;
}

bool style_container_geometry_equivalent(
    const Stylesheet *sheet, const StyleContainerGeometry *saved, size_t count)
{
    const StyleResolveScratch *scratch = sheet->resolve_scratch;
    if (count > STYLE_CONTAINER_GEOMETRY_LIMIT || sheet->container_units_used
        || sheet->conditional_queries == NULL || scratch == NULL
        || scratch->container_state_count != count)
        return false;
    const StyleConditionalQueries *queries = sheet->conditional_queries;
    /* Give up rather than parse a large cross product on the input path. */
    size_t remaining = 128;
    for (size_t i = 0; i < count; i++) {
        const StyleContainerGeometry *old = &saved[i];
        const StyleContainerState *now = container_state_find(sheet, old->node);
        if (now == NULL || now->name_list != old->name_list || now->type != old->type)
            return false;
        if (now->content_width == old->width && now->content_height == old->height)
            continue;
        /* Same members, types and names means every selector still chooses
           the same nearest eligible ancestor in the unchanged DOM. Check
           all its possible conditions, including ones answered by warm
           caches rather than looked up during this pass. */
        for (size_t q = 0; q < queries->query_count; q++) {
            const StyleContainerQuery *query = &queries->queries[q];
            if (query->condition_length == 0
                || !query_applies_to_container(sheet, query, now))
                continue;
            if (remaining-- == 0
                || container_condition_matches(sheet, query, old->node,
                                               old->width, old->height)
                   != container_condition_matches(
                       sheet, query, old->node, now->content_width,
                       now->content_height))
                return false;
        }
    }
    return true;
}

/* `from`: the element the search for a container starts at. */
static bool query_matches_one(const Stylesheet *sheet, uint8_t query_id,
                              const StyleContainerQuery *query,
                              lxb_dom_node_t *from)
{
    unsigned walked = 0;
    /* Every element answers style(). */
    bool any = query->name_length == 0 && !query->needs_inline_size
        && !query->needs_block_size;
    for (lxb_dom_node_t *ancestor = from;
         ancestor != NULL && walked++ < STYLE_CONTAINER_WALK_LIMIT;
         ancestor = ancestor->parent) {
        if (ancestor->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (any)
            return container_condition_matches(sheet, query, ancestor, 0, 0);
        StyleContainerState *state = container_state_find(sheet, ancestor);
        if (state == NULL
            || !query_applies_to_container(sheet, query, state)) continue;
        if (query->condition_length == 0) return true;
        /* Container selection stops at the first eligible ancestor even
           when its query evaluates false. A property's value may change
           without a new state, so a style() answer is not kept. */
        uint64_t bit = query_id > 64u || query->reads_style ? 0
            : UINT64_C(1) << (query_id - 1u);
        if ((state->conditions_evaluated & bit) != 0)
            return (state->conditions_matched & bit) != 0;
        bool matched = container_condition_matches(
            sheet, query, ancestor, state->content_width,
            state->content_height);
        state->conditions_evaluated |= bit;
        if (matched) state->conditions_matched |= bit;
        return matched;
    }
    return false;
}

static bool container_query_evaluate(const Stylesheet *sheet,
                                     uint8_t query_id, lxb_dom_node_t *node)
{
    if (query_id == 0) return true;
    if (query_id > sheet->conditional_queries->query_count) return false;
    const StyleContainerQuery *query =
        &sheet->conditional_queries->queries[query_id - 1u];
    return (query->parent == 0
            || container_query_evaluate(sheet, query->parent, node))
        && query_matches_one(sheet, query_id, query, node);
}

bool style_container_log_verified(const Stylesheet *sheet)
{
    const StyleContainerLog *log = container_log_of(sheet);
    if (log == NULL || log->overflow || sheet->conditional_queries == NULL
        || sheet->resolve_scratch->container_states == NULL) return false;
    for (size_t i = 0; i < log->count; i++) {
        const StyleContainerLogEntry *entry = &log->entries[i];
        if (container_query_evaluate(sheet, entry->query, entry->node)
            != entry->matched) return false;
    }
    return true;
}

static bool container_query_matches(const Stylesheet *sheet,
                                    uint8_t query_id, lxb_dom_node_t *from)
{
    if (query_id > sheet->conditional_queries->query_count) return false;
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    const StyleContainerQuery *query =
        &sheet->conditional_queries->queries[query_id - 1u];
    /* Without measured containers only style() has an answer; one that reads
       a property is asked again, so that its reader records the read. */
    if (scratch->container_states == NULL && !query->reads_style) return false;
    StyleContainerMatchCacheEntry *cached = NULL;
    if (!query->reads_style && scratch->container_match_cache != NULL
        && scratch->container_match_cache_capacity != 0) {
        cached = &scratch->container_match_cache[
            (container_pointer_hash(from) ^ ((size_t) query_id * 33u))
            & (scratch->container_match_cache_capacity - 1u)];
        if (cached->occupied && cached->node == from
            && cached->query == query_id) return cached->matched;
    }
    bool matched = (query->parent == 0
                    || container_query_matches(sheet, query->parent, from))
        && query_matches_one(sheet, query_id, query, from);
    if (scratch->container_log != NULL && scratch->container_log->active)
        container_log_note((Stylesheet *) sheet, scratch->container_log,
                           from, query_id, matched);
    if (cached != NULL)
        *cached = (StyleContainerMatchCacheEntry) {
            .node = from, .query = query_id, .matched = matched,
            .occupied = true
        };
    return matched;
}

bool style_container_query_matches(const Stylesheet *sheet, uint8_t query_id,
                                   lxb_dom_node_t *node, unsigned pseudo)
{
    if (query_id == 0) return true;
    if (sheet != NULL) ((Stylesheet *) sheet)->container_consults++;
    if (sheet == NULL || sheet->conditional_queries == NULL || node == NULL
        || sheet->resolve_scratch == NULL) return false;
    return container_query_matches(
        sheet, query_id, pseudo != PSEUDO_NONE ? node : node->parent);
}

void style_container_units_for_node(Stylesheet *sheet, lxb_dom_node_t *node,
                                    PseudoElement pseudo)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL) return;
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    scratch->container_basis_active = false;
    scratch->container_basis_resolved = true;
    scratch->container_inline_basis = sheet->viewport_width;
    scratch->container_block_basis = sheet->viewport_height;
    /* No container has been recorded: every lookup below would miss. */
    if (scratch->container_states == NULL
        || scratch->container_state_capacity == 0
        || scratch->container_state_count == 0) return;
    unsigned walked = 0;
    for (lxb_dom_node_t *ancestor = node == NULL || pseudo != PSEUDO_NONE
             ? node : node->parent;
         ancestor != NULL && walked++ < STYLE_CONTAINER_WALK_LIMIT;
         ancestor = ancestor->parent) {
        if (ancestor->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        StyleContainerState *state = container_state_find(sheet, ancestor);
        if (state == NULL || state->type == STYLE_CONTAINER_TYPE_NONE) {
            continue;
        }
        scratch->container_inline_basis = state->content_width;
        if (state->type == STYLE_CONTAINER_TYPE_SIZE) {
            scratch->container_block_basis = state->content_height;
        }
        scratch->container_basis_active = true;
        if (STYLE_TRACE(sheet, LAYOUT)) {
            fprintf(stderr,
                    "style-container-units node=%p container=%p "
                    "basis=%dx%d type=%u\n",
                    (void *) node, (void *) ancestor,
                    scratch->container_inline_basis,
                    scratch->container_block_basis,
                    (unsigned) state->type);
        }
        return;
    }
}

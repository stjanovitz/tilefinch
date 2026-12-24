/* Stylesheet rule index: per-rule quick-reject filters (compound
   blooms, ancestor tokens, subject gates), the selector fast keys
   and rule buckets, the retained-gate keys, and
   stylesheet_prepare_rule_index. Part of the style_sheet owner
   (src/style_sheet/style_sheet_private.h). */

#include "style_sheet_private.h"

size_t skip_selector_identifier(const char *text, size_t length,
                                       size_t at)
{
    while (at < length) {
        unsigned char character = (unsigned char) text[at];
        if (isalnum(character) || character == '-' || character == '_'
            || character >= 0x80u) {
            at++;
        } else if (character == '\\' && at + 1 < length) {
            size_t escaped = at + 1;
            if (text[escaped] == '\n' || text[escaped] == '\r'
                || text[escaped] == '\f') break;
            size_t digits = 0;
            while (escaped < length && digits < 6
                   && isxdigit((unsigned char) text[escaped])) {
                escaped++;
                digits++;
            }
            if (digits != 0 && escaped < length
                && isspace((unsigned char) text[escaped])) {
                if (text[escaped] == '\r' && escaped + 1 < length
                    && text[escaped + 1] == '\n') escaped++;
                escaped++;
            } else if (digits == 0) {
                escaped++;
            }
            at = escaped;
        } else {
            break;
        }
    }
    return at;
}

static bool selector_store_fast_key(StyleRule *rule, SelectorType type,
                                    const char *text, size_t length)
{
    if (rule == NULL || rule->selector == NULL || text == NULL || length == 0
        || length >= STYLE_FAST_KEY_CAPACITY || text < rule->selector
        || text > rule->selector + rule->selector_length
        || length > (size_t) (rule->selector + rule->selector_length - text)) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        /* Escaped identifiers need CSS unescaping before direct comparison.
           Keep those rules on the full matcher rather than risk a false
           rejection. */
        if (text[i] == '\\') return false;
    }
    size_t offset = (size_t) (text - rule->selector);
    if (offset > UINT16_MAX || length > UINT8_MAX) return false;
    rule->fast_key_offset = (uint16_t) offset;
    rule->fast_key_length = (uint8_t) length;
    rule->type = (uint8_t) type;
    rule->has_fast_key = true;
    return true;
}

/* Offset of the rightmost compound of a trimmed complex selector, or
   `length` when there is none. Only that compound describes the candidate
   element; prefixes describe ancestors or siblings. */
/* A fast key is stored only when it is escape-free and short enough;
   the choice below skips any candidate the store would refuse, exactly as
   a failed store fell through to the next candidate. */
static bool selector_fast_key_acceptable(const char *key, size_t length)
{
    return key != NULL && length != 0 && length < STYLE_FAST_KEY_CAPACITY
        && memchr(key, '\\', length) == NULL;
}

/* Keys a compound requires of its element: every top-level ID and class,
   its tag, and any key shared by its :is()/:where() options. Bounded; a
   full set simply keeps the first entries, each still required. */
#define SELECTOR_REQUIRED_KEY_LIMIT 8u
typedef struct {
    SelectorType types[SELECTOR_REQUIRED_KEY_LIMIT];
    const char *keys[SELECTOR_REQUIRED_KEY_LIMIT];
    size_t lengths[SELECTOR_REQUIRED_KEY_LIMIT];
    size_t count;
} SelectorRequiredKeys;

static void selector_required_keys_add(SelectorRequiredKeys *set,
                                       SelectorType type, const char *key,
                                       size_t length)
{
    if (!selector_fast_key_acceptable(key, length)
        || set->count == SELECTOR_REQUIRED_KEY_LIMIT) return;
    set->types[set->count] = type;
    set->keys[set->count] = key;
    set->lengths[set->count] = length;
    set->count++;
}

static bool selector_required_keys_contain(const SelectorRequiredKeys *set,
                                           SelectorType type,
                                           const char *key, size_t length)
{
    for (size_t i = 0; i < set->count; i++) {
        if (set->types[i] == type && set->lengths[i] == length
            && memcmp(set->keys[i], key, length) == 0) return true;
    }
    return false;
}

static void selector_compound_functional_keys(const char *compound,
                                              size_t length, unsigned depth,
                                              SelectorRequiredKeys *out);

static void selector_compound_required_keys(const char *compound,
                                            size_t length, unsigned depth,
                                            SelectorRequiredKeys *set)
{
    set->count = 0;
    if (length == 0) return;
    if (isalnum((unsigned char) compound[0]) || compound[0] == '-'
        || compound[0] == '_') {
        selector_required_keys_add(
            set, SELECTOR_TAG, compound,
            skip_selector_identifier(compound, length, 0));
    }
    int square = 0;
    int round = 0;
    char quote = 0;
    for (size_t at = 0; at < length; at++) {
        char value = compound[at];
        if (quote != 0) {
            if (value == '\\' && at + 1 < length) at++;
            else if (value == quote) quote = 0;
            continue;
        }
        if (square > 0 && (value == '\'' || value == '"')) {
            quote = value;
        } else if (value == '[') {
            square++;
        } else if (value == ']' && square > 0) {
            square--;
        } else if (square == 0 && value == '(') {
            round++;
        } else if (square == 0 && value == ')' && round > 0) {
            round--;
        } else if (square == 0 && round == 0
                   && (value == '#' || value == '.')) {
            size_t key_start = at + 1;
            size_t key_end = skip_selector_identifier(compound, length,
                                                       key_start);
            if (key_end == key_start) continue;
            selector_required_keys_add(
                set, value == '#' ? SELECTOR_ID : SELECTOR_CLASS,
                compound + key_start, key_end - key_start);
            at = key_end - 1;
        }
    }
    SelectorRequiredKeys shared = {0};
    selector_compound_functional_keys(compound, length, depth, &shared);
    for (size_t i = 0; i < shared.count; i++)
        selector_required_keys_add(set, shared.types[i], shared.keys[i],
                                   shared.lengths[i]);
}

/* Keys every option of a top-level :is()/:where() in `compound` requires.
   An element matching the compound matches one option of each, whose
   subject is this element, so it carries every key all options share. */
static void selector_compound_functional_keys(const char *compound,
                                              size_t length, unsigned depth,
                                              SelectorRequiredKeys *out)
{
    out->count = 0;
    if (depth >= 4) return;
    int square = 0;
    char quote = 0;
    for (size_t at = 0; at < length; at++) {
        char value = compound[at];
        if (quote != 0) {
            if (value == '\\' && at + 1 < length) at++;
            else if (value == quote) quote = 0;
            continue;
        }
        if (square > 0 && (value == '\'' || value == '"')) {
            quote = value;
            continue;
        }
        if (value == '[') { square++; continue; }
        if (value == ']' && square > 0) { square--; continue; }
        if (square > 0 || value != ':'
            || (at + 1 < length && compound[at + 1] == ':')) continue;
        /* The name and parenthesis scan of the compound matcher. */
        size_t name = at + 1, end = name;
        while (end < length && name_character(compound[end])) end++;
        if (end >= length || compound[end] != '(') {
            at = end == name ? at : end - 1;
            continue;
        }
        int nesting = 1;
        size_t close = end + 1;
        while (close < length && nesting != 0) {
            if (compound[close] == '(') nesting++;
            else if (compound[close] == ')') nesting--;
            if (nesting != 0) close++;
        }
        if (nesting != 0) return;
        if (style_pseudo_kind(compound + name, end - name)
            == STYLE_PSEUDO_IS) {
            const char *argument = compound + end + 1;
            size_t argument_length = close - end - 1;
            trim(&argument, &argument_length);
            SelectorRequiredKeys shared = {0}, option_keys = {0};
            bool first = true;
            for (size_t option_at = 0; argument_length != 0
                 && option_at < argument_length;) {
                size_t option_end = style_selector_list_option_end(
                    argument, argument_length, option_at);
                const char *option = argument + option_at;
                size_t option_length = option_end - option_at;
                trim(&option, &option_length);
                option_at = option_end + (option_end < argument_length);
                option_keys.count = 0;
                if (option_length != 0) {
                    size_t start = style_selector_rightmost_compound_start(
                        option, option_length);
                    if (start < option_length) {
                        selector_compound_required_keys(
                            option + start, option_length - start,
                            depth + 1, &option_keys);
                    }
                }
                if (first) {
                    shared = option_keys;
                    first = false;
                } else {
                    size_t kept = 0;
                    for (size_t i = 0; i < shared.count; i++) {
                        if (!selector_required_keys_contain(
                                &option_keys, shared.types[i],
                                shared.keys[i], shared.lengths[i])) continue;
                        shared.types[kept] = shared.types[i];
                        shared.keys[kept] = shared.keys[i];
                        shared.lengths[kept] = shared.lengths[i];
                        kept++;
                    }
                    shared.count = kept;
                }
                if (shared.count == 0) break;
            }
            for (size_t i = 0; !first && i < shared.count; i++)
                selector_required_keys_add(out, shared.types[i],
                                           shared.keys[i],
                                           shared.lengths[i]);
        }
        at = close;
    }
}

/* One key from the shared set: an ID, else a class, else a tag. */
static bool selector_compound_functional_key(const char *compound,
                                             size_t length, unsigned depth,
                                             SelectorType *type,
                                             const char **key,
                                             size_t *key_length)
{
    SelectorRequiredKeys shared = {0};
    selector_compound_functional_keys(compound, length, depth, &shared);
    static const SelectorType preference[] = {
        SELECTOR_ID, SELECTOR_CLASS, SELECTOR_TAG
    };
    for (size_t p = 0; p < 3; p++) {
        for (size_t i = 0; i < shared.count; i++) {
            if (shared.types[i] != preference[p]) continue;
            *type = shared.types[i];
            *key = shared.keys[i];
            *key_length = shared.lengths[i];
            return true;
        }
    }
    return false;
}

/* The key a compound requires: its ID, else its last class, else its tag,
   else a key shared by its :is()/:where() options. */
static bool selector_compound_key(const char *compound, size_t length,
                                  unsigned depth, SelectorType *type,
                                  const char **key, size_t *key_length)
{
    if (length == 0) return false;
    const char *tag = NULL;
    size_t tag_length = 0;
    if (isalnum((unsigned char) compound[0]) || compound[0] == '-'
        || compound[0] == '_') {
        size_t end = skip_selector_identifier(compound, length, 0);
        tag = compound;
        tag_length = end;
    }
    const char *class_name = NULL;
    size_t class_length = 0;
    int square = 0;
    int round = 0;
    char quote = 0;
    for (size_t at = 0; at < length; at++) {
        char value = compound[at];
        if (quote != 0) {
            if (value == '\\' && at + 1 < length) at++;
            else if (value == quote) quote = 0;
            continue;
        }
        if (square > 0 && (value == '\'' || value == '"')) {
            quote = value;
        } else if (value == '[') {
            square++;
        } else if (value == ']' && square > 0) {
            square--;
        } else if (square == 0 && value == '(') {
            round++;
        } else if (square == 0 && value == ')' && round > 0) {
            round--;
        } else if (square == 0 && round == 0
                   && (value == '#' || value == '.')) {
            size_t key_start = at + 1;
            size_t key_end = skip_selector_identifier(compound, length,
                                                       key_start);
            if (key_end == key_start) continue;
            if (value == '#') {
                if (selector_fast_key_acceptable(
                        compound + key_start, key_end - key_start)) {
                    *type = SELECTOR_ID;
                    *key = compound + key_start;
                    *key_length = key_end - key_start;
                    return true;
                }
            } else if (memchr(compound + key_start, '\\',
                              key_end - key_start) == NULL) {
                class_name = compound + key_start;
                class_length = key_end - key_start;
            }
            at = key_end - 1;
        }
    }
    if (class_name != NULL
        && selector_fast_key_acceptable(class_name, class_length)) {
        *type = SELECTOR_CLASS;
        *key = class_name;
        *key_length = class_length;
        return true;
    }
    if (tag != NULL && selector_fast_key_acceptable(tag, tag_length)) {
        *type = SELECTOR_TAG;
        *key = tag;
        *key_length = tag_length;
        return true;
    }
    return selector_compound_functional_key(compound, length, depth, type,
                                            key, key_length);
}

void style_selector_assign_fast_key(StyleRule *rule, const char *text,
                                     size_t length)
{
    trim(&text, &length);
    if (length == 0) return;
    size_t selector_base = (size_t) (text - rule->selector);
    size_t start = style_selector_rightmost_compound_start(text, length);
    if (start == length) return;
    if (selector_base + start > UINT16_MAX) return;
    rule->rightmost_compound_offset = (uint16_t) (selector_base + start);
    SelectorType type = SELECTOR_TAG;
    const char *key = NULL;
    size_t key_length = 0;
    if (selector_compound_key(text + start, length - start, 0, &type, &key,
                              &key_length)) {
        (void) selector_store_fast_key(rule, type, key, key_length);
    }
}

static void style_query_selector_any_attributes(StyleQuerySelector *item);

/* The first attribute name the rightmost compound tests at its top
   level, exactly as attribute_matches reads and lowercases it; the matcher
   rejects the compound when an element lacks it. Escaped, empty and
   over-long names (which the matcher decodes or refuses) are not kept.
   One pass over the compound: it never looks inside a functional
   pseudo-class, so a nested selector costs no more than its length. */
static void style_query_selector_top_attribute(StyleQuerySelector *item)
{
    if (item->rightmost == SIZE_MAX || item->rightmost >= item->length)
        return;
    const char *text = item->text;
    size_t length = item->length;
    unsigned parentheses = 0;
    char quote = 0;
    for (size_t at = item->rightmost; at < length; at++) {
        char character = text[at];
        if (quote != 0) {
            if (character == '\\' && at + 1 < length) at++;
            else if (character == quote) quote = 0;
            continue;
        }
        if (character == '\'' || character == '"') quote = character;
        else if (character == '(') parentheses++;
        else if (character == ')' && parentheses != 0) parentheses--;
        else if (character == '\\' && at + 1 < length) at++;
        if (character != '[' || parentheses != 0) continue;
        /* The same bracket extent compound_matches_depth passes on. */
        size_t end = at + 1;
        char inner_quote = 0;
        while (end < length) {
            if (inner_quote != 0) {
                if (text[end] == inner_quote) inner_quote = 0;
            } else if (text[end] == '\'' || text[end] == '"') {
                inner_quote = text[end];
            } else if (text[end] == ']') break;
            end++;
        }
        if (end == length) return;
        const char *inner = text + at + 1;
        size_t inner_length = end - at - 1;
        trim(&inner, &inner_length);
        size_t name_end = skip_selector_identifier(inner, inner_length, 0);
        if (name_end == 0 || name_end >= STYLE_QUERY_ATTRIBUTE_CAPACITY - 1u
            || memchr(inner, '\\', name_end) != NULL) return;
        for (size_t i = 0; i < name_end; i++)
            item->attribute[i] = (char) tolower((unsigned char) inner[i]);
        item->attribute[name_end] = '\0';
        item->attribute_length = (uint8_t) name_end;
        item->complete_attribute = item->rightmost == 0 && at == 0
            && end + 1 == length && inner == text + 1
            && inner_length == name_end;
        return;
    }
}

/* The ordinary key plus, without a top-level attribute, the names a
   matches-any pseudo-class requires one of (below). */
static void style_query_selector_attribute_key(StyleQuerySelector *item)
{
    if (item->rightmost == SIZE_MAX || item->rightmost >= item->length)
        return;
    style_query_selector_any_attributes(item);
    style_query_selector_top_attribute(item);
}

/* For a rightmost compound without a top-level attribute test: the first
   top-level `:is(` or `:where(` whose every argument is a selector whose
   own rightmost compound tests an attribute at its top level. The element
   must match one argument, so it must carry one of those attributes.
   Names are kept only when the text spells them as the matcher looks them
   up (lower case, unescaped); anything else keeps no filter. */
static void style_query_selector_any_attributes(StyleQuerySelector *item)
{
    item->any_attribute_count = 0;
    const char *text = item->text;
    size_t length = item->length;
    if (length > UINT16_MAX) return;
    size_t open = SIZE_MAX, prefix = 0;
    unsigned parentheses = 0, brackets = 0;
    char quote = 0;
    for (size_t at = item->rightmost; at < length; at++) {
        char character = text[at];
        if (quote != 0) {
            if (character == '\\' && at + 1 < length) at++;
            else if (character == quote) quote = 0;
            continue;
        }
        if (character == '\\') return;
        if (character == '\'' || character == '"') quote = character;
        else if (character == '[') {
            /* A top-level attribute test: the ordinary key covers it. */
            if (parentheses == 0) return;
            brackets++;
        } else if (character == ']' && brackets != 0) brackets--;
        else if (character == ')' && parentheses != 0) parentheses--;
        else if (character == '(') {
            if (parentheses == 0 && brackets == 0 && open == SIZE_MAX) {
                if (at >= 3 && strncasecmp(text + at - 3, ":is", 3) == 0)
                    prefix = 3;
                else if (at >= 6
                         && strncasecmp(text + at - 6, ":where", 6) == 0)
                    prefix = 6;
                else prefix = 0;
                if (prefix != 0) open = at;
            }
            parentheses++;
        }
    }
    if (open == SIZE_MAX) return;
    /* The argument's extent. */
    size_t close = open + 1;
    unsigned depth = 1;
    quote = 0;
    for (; close < length && depth != 0; close++) {
        char character = text[close];
        if (quote != 0) {
            if (character == quote) quote = 0;
            continue;
        }
        if (character == '\'' || character == '"') quote = character;
        else if (character == '(') depth++;
        else if (character == ')') depth--;
    }
    if (depth != 0) return;
    size_t end = close - 1; /* the matching ')' */
    size_t start = open + 1;
    uint8_t count = 0;
    int square = 0, round = 0;
    quote = 0;
    for (size_t at = start; at <= end; at++) {
        char character = at < end ? text[at] : ',';
        if (quote != 0) {
            if (character == quote) quote = 0;
            continue;
        }
        if (character == '\'' || character == '"') {
            quote = character;
            continue;
        }
        if (character == '[') square++;
        else if (character == ']' && square > 0) square--;
        else if (character == '(') round++;
        else if (character == ')' && round > 0) round--;
        if (character != ',' || square != 0 || round != 0) continue;
        const char *argument = text + start;
        size_t argument_length = at - start;
        start = at + 1;
        trim(&argument, &argument_length);
        if (argument_length == 0
            || count == STYLE_QUERY_ANY_ATTRIBUTE_LIMIT) return;
        StyleQuerySelector alternative;
        memset(&alternative, 0, sizeof(alternative));
        alternative.text = argument;
        alternative.length = argument_length;
        SelectorType key_type;
        size_t key_offset = 0, key_length = 0;
        (void) style_selector_prepare_complex(
            argument, argument_length, &alternative.rightmost, &key_type,
            &key_offset, &key_length);
        /* Only the argument's own top-level attribute counts: an
           argument that is itself :is(...) keeps no filter, and is not
           analysed further (no recursion, whatever the nesting). */
        style_query_selector_top_attribute(&alternative);
        if (alternative.attribute_length == 0) return;
        /* The name as spelled, which must already be the lowercased key. */
        const char *name = NULL;
        for (size_t i = alternative.rightmost == SIZE_MAX
                 ? 0 : alternative.rightmost;
             i + alternative.attribute_length < argument_length; i++) {
            if (argument[i] == '['
                && memcmp(argument + i + 1, alternative.attribute,
                          alternative.attribute_length) == 0) {
                name = argument + i + 1;
                break;
            }
        }
        if (name == NULL) return;
        item->any_attribute_offset[count] = (uint16_t) (name - text);
        item->any_attribute_length[count] = alternative.attribute_length;
        count++;
    }
    item->any_attribute_count = count;
}

bool style_query_selector_list_prepare(StyleQuerySelectorList *list,
                                       const char *text, size_t length)
{
    if (list == NULL) return false;
    list->count = 0;
    if (text == NULL) return true;
    /* The same top-level comma split as the direct list matcher. */
    size_t start = 0;
    int square = 0, round = 0;
    char quote = 0;
    bool escaped = false;
    for (size_t i = 0; i <= length; i++) {
        char value = i < length ? text[i] : ',';
        if (quote != 0) {
            if (escaped) escaped = false;
            else if (value == '\\') escaped = true;
            else if (value == quote) quote = 0;
            continue;
        }
        if (i < length && escaped) {
            escaped = false;
            continue;
        }
        if (i < length && value == '\\') {
            escaped = true;
            continue;
        }
        if (value == '\'' || value == '"') {
            quote = value;
            continue;
        }
        if (value == '[') square++;
        else if (value == ']' && square > 0) square--;
        else if (value == '(') round++;
        else if (value == ')' && round > 0) round--;
        if (value != ',' || square != 0 || round != 0) continue;
        size_t first = start, last = i;
        start = i + 1;
        while (first < last && isspace((unsigned char) text[first])) first++;
        while (last > first && isspace((unsigned char) text[last - 1])) last--;
        if (last == first) continue;
        if (list->count == STYLE_QUERY_SELECTOR_LIMIT) return false;
        StyleQuerySelector *item = &list->items[list->count++];
        memset(item, 0, sizeof(*item));
        item->text = text + first;
        item->length = last - first;
        size_t key_offset = 0;
        style_selector_prepare_complex(
            item->text, item->length, &item->rightmost, &item->key_type,
            &key_offset, &item->key_length);
        if (item->key_length != 0) {
            item->key = item->text + key_offset;
            /* Fast keys are unescaped and byte-exact. Only the entire
               selector, not a key extracted from a compound or ancestor,
               can replace the subsequent full match. */
            size_t prefix = item->key_type == SELECTOR_TAG ? 0u : 1u;
            item->complete_key = key_offset == prefix
                && item->key_length == item->length - prefix;
        }
        style_query_selector_attribute_key(item);
    }
    return true;
}

bool style_selector_prepare_complex(const char *text, size_t length,
                                    size_t *rightmost,
                                    SelectorType *key_type,
                                    size_t *key_offset, size_t *key_length)
{
    *rightmost = SIZE_MAX;
    *key_type = SELECTOR_TAG;
    *key_offset = 0;
    *key_length = 0;
    if (text == NULL || length == 0 || length > UINT16_MAX) return false;
    StyleRule rule = {0};
    rule.selector = text;
    rule.selector_length = length;
    rule.rightmost_compound_offset = UINT16_MAX;
    style_selector_assign_fast_key(&rule, text, length);
    /* The raw field: these selectors may exceed the 191 bytes whose
       offsets fit the masked stylesheet encoding. */
    size_t offset = rule.rightmost_compound_offset;
    if (offset != UINT16_MAX && offset < length) *rightmost = offset;
    const char *key = style_rule_fast_key(&rule);
    if (key != NULL) {
        *key_type = (SelectorType) rule.type;
        *key_offset = (size_t) (key - text);
        *key_length = rule.fast_key_length;
    }
    return true;
}

/* Frees Stylesheet.shadow_carriers once neither index numbers groups by
   it: a rebuilt table could rank the carriers differently. */
static void stylesheet_release_shadow_carriers(Stylesheet *sheet)
{
    if (sheet->rule_index_groups != NULL || sheet->custom_rule_index_ready)
        return;
    budget_free(sheet->budget, (void *) sheet->shadow_carriers);
    sheet->shadow_carriers = NULL;
    sheet->shadow_carrier_count = 0;
    sheet->shadow_carrier_bytes = 0;
}

void stylesheet_drop_rule_index(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL) return;
    budget_free(sheet->budget, sheet->rule_index_groups);
    sheet->rule_index_groups = NULL;
    budget_free(sheet->budget, sheet->rule_index_buckets);
    budget_free(sheet->budget, sheet->rule_index_slots);
    budget_free(sheet->budget, sheet->rule_index_entries);
    budget_free(sheet->budget, sheet->rule_filters);
    budget_free(sheet->budget, sheet->rule_relational_tokens);
    budget_free(sheet->budget, sheet->rule_ancestor_tokens);
    sheet->rule_index_buckets = NULL;
    sheet->rule_index_slots = NULL;
    sheet->direction_rules_state = 0;
    sheet->rule_index_payload_count = 0;
    sheet->rule_index_payload_capacity = 0;
    sheet->rule_index_key_limit = 0;
    sheet->rule_index_entries = NULL;
    sheet->rule_filters = NULL;
    sheet->rule_relational_tokens = NULL;
    sheet->rule_relational_token_count = 0;
    sheet->rule_relational_token_capacity = 0;
    sheet->rule_ancestor_tokens = NULL;
    sheet->rule_index_bucket_count = 0;
    sheet->rule_index_universal_count = 0;
    sheet->rule_index_derived_keys = 0;
    sheet->rule_index_bytes = 0;
    sheet->rule_index_ready = false;
    sheet->rule_index_attempted = false;
    sheet->rule_ancestor_filter_active = false;
    sheet->rule_subject_attribute_filter_active = false;
    sheet->rule_index_scoped_split = false;
    sheet->rule_index_has_attributes = false;
    stylesheet_release_shadow_carriers(sheet);
}

static StyleTokenBloom style_selector_compound_bloom(
    const char *text, size_t length)
{
    if (text == NULL || length == 0) return style_token_bloom_empty();
    size_t at = 0;
    StyleTokenBloom bloom = style_token_bloom_empty();
    while (at < length && isspace((unsigned char) text[at])) at++;
    if (at < length && name_character(text[at])) {
        size_t end = skip_selector_identifier(text, length, at);
        if (end != at && memchr(text + at, '\\', end - at) == NULL) {
            style_token_bloom_merge(
                &bloom, style_compound_token_bloom(
                    STYLE_SELECTOR_TAG, text + at, end - at));
        }
        at = end;
    } else if (at < length && text[at] == '*') {
        at++;
    }
    unsigned square = 0;
    unsigned round = 0;
    char quote = 0;
    for (; at < length; at++) {
        char value = text[at];
        if (quote != 0) {
            if (value == '\\' && at + 1u < length) at++;
            else if (value == quote) quote = 0;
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
        } else if (square == 0 && round == 0
                   && (value == '.' || value == '#')) {
            StyleSelectorOpcode opcode = value == '.'
                ? STYLE_SELECTOR_CLASS : STYLE_SELECTOR_ID;
            size_t begin = at + 1u;
            size_t end = skip_selector_identifier(text, length, begin);
            if (end != begin) {
                if (memchr(text + begin, '\\', end - begin) == NULL) {
                    style_token_bloom_merge(
                        &bloom, style_compound_token_bloom(
                            opcode, text + begin, end - begin));
                } else {
                    char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
                    size_t decoded_length = 0;
                    const char *decoded = style_selector_identifier_span(
                        text + begin, end - begin, scratch, sizeof(scratch),
                        &decoded_length);
                    if (decoded != NULL && decoded_length != 0) {
                        style_token_bloom_merge(
                            &bloom, style_compound_token_bloom(
                                opcode, decoded, decoded_length));
                    }
                }
                at = end - 1u;
            }
        }
    }
    return bloom;
}

static void style_selector_compound_ancestor_tokens(
    const char *text, size_t length,
    StyleAncestorFilter *primary, StyleAncestorFilter *tag_fallback)
{
    if (text == NULL || length == 0) return;
    size_t at = 0;
    if (text[at] != '.' && text[at] != '#' && text[at] != '['
        && text[at] != ':' && text[at] != '*') {
        size_t end = skip_selector_identifier(text, length, at);
        if (end != at && memchr(text + at, '\\', end - at) == NULL) {
            style_ancestor_filter_add_token(
                tag_fallback, STYLE_SELECTOR_TAG, text + at, end - at);
        }
        at = end;
    } else if (at < length && text[at] == '*') {
        at++;
    }
    unsigned square = 0, round = 0;
    char quote = 0;
    for (; at < length; at++) {
        char value = text[at];
        if (quote != 0) {
            if (value == '\\' && at + 1u < length) at++;
            else if (value == quote) quote = 0;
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
        } else if (square == 0 && round == 0
                   && (value == '.' || value == '#')) {
            StyleSelectorOpcode opcode = value == '.'
                ? STYLE_SELECTOR_CLASS : STYLE_SELECTOR_ID;
            size_t begin = at + 1u;
            size_t end = skip_selector_identifier(text, length, begin);
            if (end != begin) {
                if (memchr(text + begin, '\\', end - begin) == NULL) {
                    style_ancestor_filter_add_token(
                        primary, opcode, text + begin, end - begin);
                } else {
                    char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
                    size_t decoded_length = 0;
                    const char *decoded = style_selector_identifier_span(
                        text + begin, end - begin, scratch, sizeof(scratch),
                        &decoded_length);
                    if (decoded != NULL && decoded_length != 0) {
                        style_ancestor_filter_add_token(
                            primary, opcode, decoded, decoded_length);
                    }
                }
                at = end - 1u;
            }
        }
    }
}

static StyleTokenBloom style_rule_compound_bloom(
    const Stylesheet *sheet, size_t rule_index)
{
    if (sheet == NULL || rule_index >= sheet->count) {
        return style_token_bloom_empty();
    }
    const StyleRule *rule = &sheet->rules[rule_index];
    size_t offset = style_rule_rightmost_compound(rule);
    if (rule->selector == NULL
        || offset >= rule->selector_length) {
        return style_token_bloom_empty();
    }
    return style_selector_compound_bloom(
        rule->selector + offset, rule->selector_length - offset);
}

static StyleAncestorFilter style_rule_ancestor_filter(
    const Stylesheet *sheet, size_t rule_index)
{
    if (sheet == NULL || !sheet->selector_program_ready
        || sheet->selector_program_offsets == NULL
        || rule_index >= sheet->count) return style_ancestor_filter_empty();
    uint16_t instruction = sheet->selector_program_offsets[rule_index];
    if (instruction == UINT16_MAX
        || instruction >= sheet->selector_program_instruction_count) {
        return style_ancestor_filter_empty();
    }
    const StyleRule *rule = &sheet->rules[rule_index];
    StyleAncestorFilter primary = style_ancestor_filter_empty();
    StyleAncestorFilter tag_fallback = style_ancestor_filter_empty();
    bool in_ancestor = false;
    while (instruction < sheet->selector_program_instruction_count) {
        const StyleSelectorInstruction *op =
            &sheet->selector_program[instruction++];
        switch (style_instruction_opcode(op)) {
        case STYLE_SELECTOR_PARENT:
        case STYLE_SELECTOR_ANCESTOR:
            in_ancestor = true;
            break;
        case STYLE_SELECTOR_ADJACENT:
        case STYLE_SELECTOR_GENERAL_SIBLING:
            in_ancestor = false;
            break;
        case STYLE_SELECTOR_TAG_ID:
            if (in_ancestor) {
                size_t length = 0;
                const char *name = (const char *) lxb_tag_name_by_id(
                    op->text_offset, &length);
                if (name == NULL) return style_ancestor_filter_empty();
                style_ancestor_filter_add_token(
                    &tag_fallback, STYLE_SELECTOR_TAG, name, length);
            }
            break;
        case STYLE_SELECTOR_TAG:
        case STYLE_SELECTOR_CLASS:
        case STYLE_SELECTOR_ID:
            if (!in_ancestor) break;
            if (op->text_offset > rule->selector_length
                || op->text_length
                    > rule->selector_length - op->text_offset) {
                return style_ancestor_filter_empty();
            }
            style_ancestor_filter_add_token(
                op->opcode == STYLE_SELECTOR_TAG ? &tag_fallback : &primary,
                (StyleSelectorOpcode) op->opcode,
                rule->selector + op->text_offset, op->text_length);
            break;
        case STYLE_SELECTOR_COMPOUND:
            if (!in_ancestor) break;
            if (op->text_offset > rule->selector_length
                || style_instruction_length(op)
                    > (size_t) (rule->selector_length - op->text_offset)) {
                return style_ancestor_filter_empty();
            }
            style_selector_compound_ancestor_tokens(
                rule->selector + op->text_offset, style_instruction_length(op),
                &primary, &tag_fallback);
            break;
        case STYLE_SELECTOR_ATTRIBUTE_PRESENT:
        case STYLE_SELECTOR_ATTRIBUTE_NAME:
        case STYLE_SELECTOR_ATTRIBUTE_EXACT:
        case STYLE_SELECTOR_ATTRIBUTE_WORD:
        case STYLE_SELECTOR_ATTRIBUTE_PREFIX:
        case STYLE_SELECTOR_ATTRIBUTE_SUFFIX:
        case STYLE_SELECTOR_ATTRIBUTE_SUBSTRING:
        case STYLE_SELECTOR_ATTRIBUTE_DASH:
        case STYLE_SELECTOR_PSEUDO:
        case STYLE_SELECTOR_CLASS_TOKEN_PREFIX:
            break;
        case STYLE_SELECTOR_END:
            style_ancestor_filter_merge(&primary, tag_fallback);
            return primary;
        default:
            return style_ancestor_filter_empty();
        }
    }
    return style_ancestor_filter_empty();
}

/* The rule's rightmost compound, trimmed, when its prepared offset is the
   split the compiled program makes of the same text (both use
   style_selector_last_combinator, the string matcher on the trimmed
   selector the offset is relative to); false otherwise. */
static bool style_rule_matcher_compound(const StyleRule *rule,
                                        const char **text, size_t *length)
{
    if (rule == NULL || rule->selector == NULL) return false;
    size_t start = style_rule_rightmost_compound(rule);
    if (start >= rule->selector_length) return false;
    const char *whole = rule->selector;
    size_t whole_length = rule->selector_length;
    trim(&whole, &whole_length);
    if (whole != rule->selector
        || style_selector_rightmost_compound_start(whole, whole_length)
            != start) return false;
    *text = rule->selector + start;
    *length = rule->selector_length - start;
    trim(text, length);
    return *length != 0;
}

/* Required ancestor tokens as they are found: the packed 512-bit Bloom bits
   of all of them, and the first one's exact hash. */
typedef struct {
    StyleAncestorFilter bloom;
    uint32_t first_hash;
    bool found;
} StyleRequiredTokens;

static void style_required_token_add(StyleRequiredTokens *tokens,
                                     StyleSelectorOpcode opcode,
                                     const char *text, size_t length)
{
    uint32_t hash = style_token_hash(opcode, text, length);
    style_ancestor_filter_add_hash(&tokens->bloom, hash);
    if (!tokens->found) {
        tokens->first_hash = hash;
        tokens->found = true;
    }
}

/* Adds the decoded `.class` / `#id` tokens that open `compound` (skipping an
   optional leading tag name or `*`). */
static void style_compound_leading_tokens(const char *compound,
                                          size_t length,
                                          StyleRequiredTokens *tokens)
{
    size_t at = 0;
    if (at < length && compound[at] == '*') {
        at++;
    } else if (at < length && (name_character(compound[at])
                               || compound[at] == '\\')) {
        at = skip_selector_identifier(compound, length, at);
    }
    for (; at < length
         && (compound[at] == '.' || compound[at] == '#');) {
        bool id = compound[at++] == '#';
        size_t end = skip_selector_identifier(compound, length, at);
        if (end == at) return;
        char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
        size_t decoded_length = 0;
        const char *decoded = style_selector_identifier_span(
            compound + at, end - at, scratch, sizeof(scratch),
            &decoded_length);
        if (decoded != NULL && decoded_length != 0) {
            style_required_token_add(
                tokens, id ? STYLE_SELECTOR_ID : STYLE_SELECTOR_CLASS,
                decoded, decoded_length);
        }
        at = end;
    }
}

/* Tokens a rule requires of some ancestor of its subject through a
   top-level :is()/:where() of its rightmost compound: for a one-option
   argument whose last combinator is a descendant or child one, the leading
   tokens of the compound left of that combinator. Tailwind's `**:` and `*:`
   variants compile to `:is(.\*\*\:mb-4 *)` and `:is(.\*\:p-2 > *)`, rules
   with no subject key that walked every element's whole ancestor chain
   (about 30 such rules and 1.4 M ancestor visits on xe.com). These tokens
   join the rule's ancestor Bloom, and for a universal-range rule the first
   becomes its exact ancestor token (StyleRuleFilter.ancestor_token), which
   rejects it for every element no ancestor of which carries the class.
   The compound is tokenized exactly as compound_matches_depth does, options
   are split by style_selector_list_option_end and the combinator by
   style_selector_last_combinator, as the functional matcher does. */
static void style_rule_functional_ancestor_tokens(
    const StyleRule *rule, StyleRequiredTokens *tokens)
{
    const char *text = NULL;
    size_t length = 0;
    if (!style_rule_matcher_compound(rule, &text, &length)) return;
    size_t at = 0;
    if (text[at] == '*') at++;
    else if (name_character(text[at]) || text[at] == '\\')
        at = skip_selector_identifier(text, length, at);
    while (at < length) {
        char value = text[at];
        if (value == '.' || value == '#') {
            size_t end = skip_selector_identifier(text, length, at + 1);
            if (end == at + 1) return;
            at = end;
        } else if (value == '[') {
            size_t end = at + 1;
            char quote = 0;
            while (end < length) {
                if (quote != 0) { if (text[end] == quote) quote = 0; }
                else if (text[end] == '\'' || text[end] == '"')
                    quote = text[end];
                else if (text[end] == ']') break;
                end++;
            }
            if (end == length) return;
            at = end + 1;
        } else if (value == ':') {
            if (at + 1 < length && text[at + 1] == ':') return;
            size_t name = ++at;
            while (at < length && name_character(text[at])) at++;
            StylePseudoKind kind = style_pseudo_kind(text + name, at - name);
            if (at >= length || text[at] != '(') continue;
            int depth = 1;
            size_t close = ++at;
            while (close < length && depth != 0) {
                if (text[close] == '(') depth++;
                else if (text[close] == ')') depth--;
                if (depth != 0) close++;
            }
            if (depth != 0) return;
            const char *option = text + at;
            size_t option_length = close - at;
            trim(&option, &option_length);
            at = close + 1;
            if (kind != STYLE_PSEUDO_IS || option_length == 0
                || style_selector_list_option_end(
                       option, option_length, 0) != option_length) continue;
            size_t split = 0;
            char combinator = 0;
            if (!style_selector_last_combinator(
                    option, option_length, &split, &combinator)
                || (combinator != ' ' && combinator != '>')) continue;
            size_t prefix_length = split;
            while (prefix_length != 0
                   && isspace((unsigned char) option[prefix_length - 1]))
                prefix_length--;
            if (prefix_length == 0) continue;
            size_t ancestor = style_selector_rightmost_compound_start(
                option, prefix_length);
            const char *compound = option + ancestor;
            size_t compound_length = prefix_length - ancestor;
            trim(&compound, &compound_length);
            style_compound_leading_tokens(compound, compound_length, tokens);
        } else if (isspace((unsigned char) value)) {
            at++;
        } else {
            return;
        }
    }
}

/* The same for the compiled program's ancestor compounds: a whole-text
   compound reached through a parent or ancestor step (not past a sibling
   step) is matched by compound_matches_depth against an ancestor of the
   subject, so its leading tokens are required of one. The Bloom above
   skips escaped tokens; these are decoded. */
static void style_rule_program_ancestor_tokens(
    const Stylesheet *sheet, size_t rule_index, StyleRequiredTokens *tokens)
{
    if (sheet == NULL || !sheet->selector_program_ready
        || sheet->selector_program_offsets == NULL
        || rule_index >= sheet->count) return;
    uint16_t instruction = sheet->selector_program_offsets[rule_index];
    if (instruction == UINT16_MAX
        || instruction >= sheet->selector_program_instruction_count) return;
    const StyleRule *rule = &sheet->rules[rule_index];
    bool in_ancestor = false;
    while (instruction < sheet->selector_program_instruction_count) {
        const StyleSelectorInstruction *op =
            &sheet->selector_program[instruction++];
        StyleSelectorOpcode opcode = style_instruction_opcode(op);
        switch (opcode) {
        case STYLE_SELECTOR_PARENT:
        case STYLE_SELECTOR_ANCESTOR:
            in_ancestor = true;
            break;
        case STYLE_SELECTOR_ADJACENT:
        case STYLE_SELECTOR_GENERAL_SIBLING:
            in_ancestor = false;
            break;
        case STYLE_SELECTOR_CLASS:
        case STYLE_SELECTOR_ID:
        case STYLE_SELECTOR_COMPOUND:
            if (!in_ancestor) break;
            if (op->text_offset > rule->selector_length
                || style_instruction_length(op)
                    > (size_t) (rule->selector_length - op->text_offset)) return;
            if (opcode == STYLE_SELECTOR_COMPOUND) {
                const char *compound = rule->selector + op->text_offset;
                size_t compound_length = style_instruction_length(op);
                trim(&compound, &compound_length);
                style_compound_leading_tokens(
                    compound, compound_length, tokens);
            } else {
                style_required_token_add(
                    tokens, (StyleSelectorOpcode) op->opcode,
                    rule->selector + op->text_offset, op->text_length);
            }
            break;
        case STYLE_SELECTOR_END:
            return;
        default:
            break;
        }
    }
}

static const char *style_rule_index_derived_key(
    const StyleRule *rule, char *scratch, size_t capacity,
    SelectorType *type, size_t *key_length);

/* The one-based slot of `hash` in the sheet's exact ancestor-token table,
   added when there is room; 0 when the table is full or cannot be made. */
static uint8_t stylesheet_ancestor_token_slot(Stylesheet *sheet,
                                              uint32_t hash)
{
    static uint32_t next_stamp;
    if (sheet->rule_ancestor_tokens == NULL) {
        sheet->rule_ancestor_tokens = budget_calloc(
            sheet->budget, 1, sizeof(*sheet->rule_ancestor_tokens));
        if (sheet->rule_ancestor_tokens == NULL) return 0;
        if (++next_stamp == 0) next_stamp = 1;
        sheet->rule_ancestor_tokens->stamp = next_stamp;
    }
    struct StyleRuleAncestorTokens *table = sheet->rule_ancestor_tokens;
    unsigned found = style_rule_ancestor_token_find(table, hash);
    if (found != 0) return (uint8_t) found;
    if (table->count >= STYLE_RULE_ANCESTOR_TOKEN_LIMIT) return 0;
    size_t slot = hash & (STYLE_RULE_ANCESTOR_TOKEN_SLOTS - 1u);
    while (table->slots[slot] != 0)
        slot = (slot + 1u) & (STYLE_RULE_ANCESTOR_TOKEN_SLOTS - 1u);
    table->hashes[table->count++] = hash;
    table->slots[slot] = table->count;
    return table->count;
}

/* Whether rule `index` can hide or reveal an element or give it an image:
   what the image pass reads besides image elements themselves. */
static bool stylesheet_rule_affects_discovery(const Stylesheet *sheet,
                                              size_t index)
{
    const StyleDeclaration *declaration = stylesheet_rule_declaration(
        sheet, &sheet->rules[index]);
    if (declaration == NULL) return true;
    if (style_declaration_is_lazy(declaration)) {
        return (declaration->values_flags
                & STYLE_DECLARATION_VALUES_MAY_DISCOVER) != 0;
    }
    const uint64_t discovery_mask = S_DISPLAY | S_VISIBILITY
        | S_BACKGROUND_IMAGE | S_MASK_IMAGE | S_CONTENT;
    uint16_t stack_id = 0;
    if ((declaration->values_flags
            & STYLE_DECLARATION_VALUES_PAINT_STACK) != 0) {
        ComputedStyle values;
        stylesheet_declaration_values(sheet, declaration, &values);
        stack_id = computed_style_paint_stack_id(&values);
    }
    const StylePaintStack *stack = stack_id == 0
        ? NULL : stylesheet_paint_stack(sheet, stack_id);
    bool stack_images = stack_id != 0
        && (stack == NULL
            || (stack->components
                & (STYLE_PAINT_COMPONENT_BACKGROUND_IMAGE
                   | STYLE_PAINT_COMPONENT_MASK_IMAGE)) != 0);
    return (declaration->mask & discovery_mask) != 0
        || (declaration->inherit_mask & discovery_mask) != 0
        || style_declaration_has_deferred(declaration)
        || declaration->deferred_program_count != 0
        || stack_images;
}

bool stylesheet_rules_affect_discovery(const Stylesheet *sheet,
                                       const uint32_t *indices, size_t count)
{
    if (sheet == NULL || (indices == NULL && count != 0)) return true;
    for (size_t i = 0; i < count; i++) {
        if (indices[i] >= sheet->count
            || stylesheet_rule_affects_discovery(sheet, indices[i]))
            return true;
    }
    return false;
}

bool stylesheet_rules_subject_keys(const Stylesheet *sheet,
                                   const uint32_t *indices, size_t count,
                                   uint32_t *keys, size_t capacity,
                                   size_t *key_count)
{
    if (sheet == NULL || key_count == NULL
        || (indices == NULL && count != 0)) return false;
    for (size_t i = 0; i < count; i++) {
        if (indices[i] >= sheet->count) return false;
        const StyleRule *rule = &sheet->rules[indices[i]];
        uint32_t key = style_selector_compound_key_at(
            rule->selector, rule->selector_length,
            style_rule_rightmost_compound(rule));
        if (key == 0) return false;
        bool known = false;
        for (size_t k = 0; !known && k < *key_count; k++)
            known = keys[k] == key;
        if (known) continue;
        if (*key_count == capacity) return false;
        keys[(*key_count)++] = key;
    }
    return true;
}

static size_t style_index_skip_block(const char *, size_t, size_t);

/* Only recognize a whole attribute predicate, or a flat list of such
   alternatives. Never infer subject requirements from a negation, a
   relative selector, or the ancestor of the rightmost compound. */
static uint8_t style_attribute_alternatives(const StyleRule *rule)
{
    const char *s = rule->selector;
    size_t n = rule->selector_length;
    if (rule->has_fast_key || s == NULL || n == 0
        || (s[0] != '[' && s[0] != ':')) return 0;
    size_t p = 0;
    bool list = n > 5 && !memcmp(s, ":is(", 4) && s[n - 1] == ')';
    if (list) { p = 4; n--; }
    uint8_t bits = 0;
    for (unsigned i = 0; i < 16; i++) {
        while (p < n && isspace((unsigned char) s[p])) p++;
        if (n - p < 4 || s[p] != '[') return 0;
        const unsigned char *name = (const unsigned char *) s + p + 1;
        if ((unsigned) ((name[0] | 32) - 'a') >= 26u
            || (unsigned) ((name[1] | 32) - 'a') >= 26u) return 0;
        bits |= style_attribute_bit(name);
        p = style_index_skip_block(s, n, p);
        if (s[p - 1] != ']') return 0;
        while (p < n && isspace((unsigned char) s[p])) p++;
        if (p == n) return bits;
        if (!list || s[p++] != ',') return 0;
    }
    return 0;
}

static const char *style_rule_index_key(
    const StyleRule *rule, char *scratch, SelectorType *type,
    size_t *key_length);

static void stylesheet_prepare_rule_filters(Stylesheet *sheet,
                                            const uint8_t *dead_bits)
{
    if (sheet == NULL || sheet->budget == NULL || sheet->count == 0
        || sheet->count > SIZE_MAX / sizeof(StyleRuleFilter)) return;
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_DISABLE_STYLE_RULE_FILTER") != NULL) return;
#endif
    budget_free(sheet->budget, sheet->rule_ancestor_tokens);
    sheet->rule_ancestor_tokens = NULL;
    StyleRuleFilter *filters = budget_malloc(
        sheet->budget, sheet->count * sizeof(*filters));
    if (filters == NULL) return;
    bool useful = false;
    bool relational_refused = false;
    bool ancestors_useful = false;
    bool attributes_useful = false;
    uint8_t pseudo_bits = 0;
    for (size_t i = 0; i < sheet->count; i++) {
        bool dead = dead_bits != NULL
            ? ((dead_bits[i >> 3] >> (i & 7u)) & 1u) != 0
            : style_rule_is_dead_never_match(sheet, i);
        if (dead) {
            filters[i] = (StyleRuleFilter) {0};
            continue;
        }
        filters[i] = (StyleRuleFilter) {
            .attribute_alternatives = style_attribute_alternatives(&sheet->rules[i]),
            .compound = style_rule_compound_bloom(sheet, i),
            .ancestors = style_rule_ancestor_filter(sheet, i)
        };
        const StyleRule *rule = &sheet->rules[i];
        const char *compound = NULL;
        size_t compound_length = 0;
        if (rule->selector != NULL
            && (memchr(rule->selector, ':', rule->selector_length) != NULL
                || (sheet->count >= 128u
                    && memchr(rule->selector, '[', rule->selector_length) != NULL))
            && style_rule_matcher_compound(rule, &compound, &compound_length)) {
            style_rule_subject_state_gates(compound, compound_length, &filters[i]);
            if (sheet->count >= 128u
                && style_rule_subject_attribute_bloom(
                       compound, compound_length, &filters[i].compound)) {
                filters[i].subject_attributes = true;
                attributes_useful = true;
            }
        }
        StyleRequiredTokens required = {0};
        style_rule_functional_ancestor_tokens(&sheet->rules[i], &required);
        style_ancestor_filter_merge(&filters[i].ancestors, required.bloom);
        char key_scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
        SelectorType key_type = SELECTOR_TAG;
        size_t key_length = 0;
        const char *indexed_key = style_rule_index_key(
            &sheet->rules[i], key_scratch, &key_type, &key_length);
        bool hot_candidate = indexed_key == NULL;
        if (!hot_candidate && key_type == SELECTOR_TAG) {
            const StyleRuleIndexBucket *bucket = style_rule_find_bucket(
                sheet, key_type, indexed_key, key_length, false,
                (PseudoElement) sheet->rules[i].pseudo);
            if (bucket != NULL && bucket->count >= 32u) hot_candidate = true;
        }
        if (hot_candidate) {
            /* A universal-range or hot tag-bucket rule: many elements see it. */
            if (!required.found)
                style_rule_program_ancestor_tokens(sheet, i, &required);
            if (required.found)
                filters[i].ancestor_token = (uint8_t)
                    style_rule_ancestor_token_bit(
                        stylesheet_ancestor_token_slot(
                            sheet, required.first_hash));
        }
        uint32_t tokens[STYLE_RELATIONAL_TOKEN_LIMIT];
        style_rule_relational_filter(&sheet->rules[i], &filters[i], tokens);
        size_t token_count = filters[i].relational_count;
        if (filters[i].relational_opaque) token_count = 0;
        if (token_count != 0 && !relational_refused) {
            size_t used = sheet->rule_relational_token_count;
            if (token_count > STYLE_RELATIONAL_POOL_TOKEN_LIMIT - used) {
                relational_refused = true;
            } else if (token_count
                       > sheet->rule_relational_token_capacity - used) {
                size_t capacity = sheet->rule_relational_token_capacity;
                capacity = capacity == 0 ? 128u : capacity * 2u;
                if (capacity > STYLE_RELATIONAL_POOL_TOKEN_LIMIT)
                    capacity = STYLE_RELATIONAL_POOL_TOKEN_LIMIT;
                uint32_t *grown = budget_realloc(
                    sheet->budget, sheet->rule_relational_tokens,
                    capacity * sizeof(*grown));
                if (grown == NULL) relational_refused = true;
                else {
                    sheet->rule_relational_tokens = grown;
                    sheet->rule_relational_token_capacity = capacity;
                }
            }
            if (!relational_refused) {
                filters[i].relational_offset = (uint32_t) used;
                memcpy(sheet->rule_relational_tokens + used, tokens,
                       token_count * sizeof(*tokens));
                sheet->rule_relational_token_count += token_count;
            }
        }
        if (token_count == 0 || relational_refused) {
            filters[i].relational_count = 0;
            if (token_count != 0) filters[i].relational_opaque = true;
        }
        const StyleDeclaration *declaration = stylesheet_rule_declaration(
            sheet, &sheet->rules[i]);
        filters[i].discovery = stylesheet_rule_affects_discovery(sheet, i);
        if (rule->pseudo == PSEUDO_BEFORE || rule->pseudo == PSEUDO_AFTER) {
            bool may_generate = declaration == NULL
                || style_declaration_may_generate(declaration);
            bool may_image = style_declaration_may_supply_pseudo_image(
                sheet, declaration);
            filters[i].pseudo_generate = may_generate ? 1u : 0u;
            filters[i].pseudo_image = may_image ? 1u : 0u;
            if (may_generate) pseudo_bits |= (uint8_t) (1u << rule->pseudo);
            if (may_image) pseudo_bits |= (uint8_t) (1u << (4u + rule->pseudo));
        } else if (rule->pseudo == PSEUDO_MARKER) {
            pseudo_bits |= STYLE_PSEUDO_MARKER_BIT;
        }
        /* What an inline SVG raster resolves: currentColor and em sizes
           inherit from any matched element, var() may feed either, and the
           default viewport reads only the SVG's own width/height. */
        if (style_declaration_is_lazy(declaration)) {
            filters[i].svg_raster = (uint8_t) (
                ((declaration->values_flags
                  & STYLE_DECLARATION_VALUES_MAY_SVG_INHERIT) != 0
                     ? STYLE_RULE_SVG_RASTER_INHERITED : 0)
                | ((declaration->values_flags
                    & STYLE_DECLARATION_VALUES_MAY_SVG_SIZE) != 0
                     ? STYLE_RULE_SVG_RASTER_SIZE : 0));
        } else {
            uint64_t set = declaration == NULL ? 0
                : declaration->mask | declaration->inherit_mask;
            filters[i].svg_raster = (uint8_t) (
                (declaration == NULL || (set & (S_COLOR | S_FONT_SCALE)) != 0
                 || style_declaration_has_deferred(declaration)
                 || declaration->deferred_program_count != 0
                     ? STYLE_RULE_SVG_RASTER_INHERITED : 0)
                | ((set & (S_WIDTH | S_HEIGHT)) != 0
                     ? STYLE_RULE_SVG_RASTER_SIZE : 0));
        }
        useful = useful || !style_token_bloom_empty_value(filters[i].compound)
            || !style_ancestor_filter_is_empty(filters[i].ancestors)
            || filters[i].ancestor_token != 0
            || filters[i].attribute_alternatives != 0
            || filters[i].requires_focus != 0
            || filters[i].requires_root != 0
            || filters[i].requires_host != 0;
        ancestors_useful = ancestors_useful
            || !style_ancestor_filter_is_empty(filters[i].ancestors);
    }
    sheet->pseudo_content_bits = pseudo_bits;
    sheet->pseudo_content_generation = sheet->build_generation;
    sheet->pseudo_content_rules = sheet->count;
    sheet->pseudo_content_ready = true;
    if (!useful) {
        budget_free(sheet->budget, filters);
        budget_free(sheet->budget, sheet->rule_relational_tokens);
        sheet->rule_relational_tokens = NULL;
        sheet->rule_relational_token_count = 0;
        sheet->rule_relational_token_capacity = 0;
        budget_free(sheet->budget, sheet->rule_ancestor_tokens);
        sheet->rule_ancestor_tokens = NULL;
        return;
    }
    sheet->rule_filters = filters;
    sheet->rule_ancestor_filter_active = ancestors_useful;
    sheet->rule_subject_attribute_filter_active = attributes_useful;
    sheet->rule_index_bytes += sheet->count * sizeof(*filters);
    sheet->rule_index_bytes += sheet->rule_relational_token_capacity
                              * sizeof(*sheet->rule_relational_tokens);
}

void stylesheet_drop_custom_rule_index(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL) return;
    budget_free(sheet->budget, sheet->custom_rule_index);
    sheet->custom_rule_index = NULL;
    sheet->custom_rule_index_count = 0;
    sheet->custom_rule_index_bytes = 0;
    budget_free(sheet->budget, sheet->retained_gate);
    sheet->retained_gate = NULL;
    sheet->retained_gate_keyless = 0;
    sheet->custom_rule_index_ready = false;
    sheet->custom_rule_index_attempted = false;
    stylesheet_release_shadow_carriers(sheet);
}

void stylesheet_suffix_state_begin(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL) return;
    budget_free(sheet->budget, sheet->selector_append_offsets);
    sheet->selector_append_offsets = NULL;
    sheet->selector_append_offset_count = 0;
    sheet->selector_append_active = false;
    sheet->selector_append_restore_rule_index = sheet->rule_index_ready;
    size_t append_offset_count = (size_t) sheet->next_order * 2u;
    bool append_offset_count_valid = sheet->next_order == 0
        || append_offset_count / 2u == (size_t) sheet->next_order;
    if (sheet->selector_program_ready
        && sheet->selector_program != NULL
        && sheet->selector_program_offsets != NULL
        && sheet->next_order != 0
        && append_offset_count_valid
        && append_offset_count <= SIZE_MAX / sizeof(uint16_t)) {
        size_t count = append_offset_count;
        uint16_t *offsets = budget_malloc(
            sheet->budget, count * sizeof(*offsets));
        if (offsets != NULL) {
            for (size_t i = 0; i < count; i++) offsets[i] = UINT16_MAX;
            bool complete = true;
            for (size_t i = 0; i < sheet->count; i++) {
                const StyleRule *rule = &sheet->rules[i];
                size_t key = (size_t) rule->order * 2u
                    + (rule->important ? 1u : 0u);
                if (key >= count) {
                    complete = false;
                    break;
                }
                offsets[key] = sheet->selector_program_offsets[i];
            }
            if (complete) {
                sheet->selector_append_offsets = offsets;
                sheet->selector_append_offset_count = count;
                sheet->selector_append_active = true;
                /* Instructions and their old offset allocation remain owned
                   while parsing. No style resolution occurs until finish. */
                sheet->selector_program_ready = false;
                sheet->selector_program_attempted = false;
            } else {
                budget_free(sheet->budget, offsets);
            }
        }
    }
    if (!sheet->selector_append_active) {
        stylesheet_drop_selector_program(sheet);
    }
    stylesheet_drop_rule_index(sheet);
    stylesheet_drop_custom_rule_index(sheet);
}

void stylesheet_suffix_state_finish(Stylesheet *sheet, bool parsed)
{
    if (sheet == NULL || sheet->budget == NULL) return;
    bool restore_rule_index =
        sheet->selector_append_restore_rule_index;
    bool extended = false;
    size_t reused = 0;
    size_t compiled = 0;
    if (parsed && sheet->selector_append_active) {
        extended = stylesheet_extend_selector_program(
            sheet, sheet->selector_append_offsets,
            sheet->selector_append_offset_count, &reused, &compiled);
    }
    budget_free(sheet->budget, sheet->selector_append_offsets);
    sheet->selector_append_offsets = NULL;
    sheet->selector_append_offset_count = 0;
    sheet->selector_append_active = false;
    sheet->selector_append_restore_rule_index = false;
    if (!extended) stylesheet_drop_selector_program(sheet);
    if (extended) {
        sheet->selector_append_reused_rules += reused;
        sheet->selector_append_compiled_rules += compiled;
    }
    if (parsed && restore_rule_index) stylesheet_prepare_rule_index(sheet);
}

static uint32_t style_rule_key_hash(SelectorType type, const char *text,
                                    size_t length);

/* The gate slot hash of an attribute name, ASCII case folded (the matcher
   lower-cases the selector's name), apart from tag/class/id key hashes. */
static uint32_t style_retained_gate_attribute_hash(const char *name,
                                                   size_t length)
{
    return style_fnv1a(STYLE_FNV1A_SEED ^ UINT32_C(0x41747472), name, length,
                       true);
}

/* The gate slot hash of a key every element the custom rule selects must
   carry, as the matcher compares it (style_subject_key_matches,
   attribute_matches): the stored rightmost tag/class/id key, the key the
   rule index derives for an escaped class or id (utility classes such as
   .rounded-ss-\[6px\]), or the name of the attribute selector that opens
   the rightmost compound ([slot=title]). False when the rule has none of
   these, and for the focus probes' marker attribute, which an element can
   carry without the DOM having it (style_focus_override_swap). */
bool stylesheet_custom_rule_gate_key(const StyleCustomRule *rule,
                                            uint32_t *hash)
{
    if (rule->selector == NULL || rule->selector_length == 0) return false;
    size_t length = rule->selector_length;
    if (rule->fast_key_suffix_bytes != UINT8_MAX && rule->fast_key_length != 0
        && rule->fast_key_suffix_bytes <= length
        && rule->fast_key_length <= length - rule->fast_key_suffix_bytes) {
        /* The key retained_rule_fast_matches already requires. */
        size_t offset = length - rule->fast_key_suffix_bytes
            - rule->fast_key_length;
        char marker = offset == 0 ? '\0' : rule->selector[offset - 1u];
        SelectorType type = marker == '#' ? SELECTOR_ID
            : marker == '.' ? SELECTOR_CLASS : SELECTOR_TAG;
        *hash = style_rule_key_hash(type, rule->selector + offset,
                                    rule->fast_key_length);
        return true;
    }
    StyleRule metadata = {
        .selector = rule->selector,
        .selector_length = rule->selector_length
    };
    style_selector_assign_fast_key(&metadata, rule->selector, length);
    if (metadata.has_fast_key) {
        /* A key too far from the end to store in the custom rule. */
        const char *key = style_rule_fast_key(&metadata);
        if (key == NULL) return false;
        *hash = style_rule_key_hash((SelectorType) metadata.type, key,
                                    metadata.fast_key_length);
        return true;
    }
    char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
    SelectorType type = SELECTOR_TAG;
    size_t key_length = 0;
    const char *key = style_rule_index_derived_key(
        &metadata, scratch, sizeof(scratch), &type, &key_length);
    if (key != NULL && key_length != 0) {
        *hash = type == SELECTOR_ATTRIBUTE
            ? style_retained_gate_attribute_hash(key, key_length)
            : style_rule_key_hash(type, key, key_length);
        return true;
    }
    const char *compound = NULL;
    size_t compound_length = 0;
    if (!style_rule_matcher_compound(&metadata, &compound, &compound_length)
        || compound_length < 3 || compound[0] != '[') return false;
    size_t at = 1;
    while (at < compound_length && isspace((unsigned char) compound[at]))
        at++;
    size_t begin = at;
    /* Plain ASCII names only: an escape, a namespace or any other byte
       leaves the rule keyless. */
    while (at < compound_length
           && (isalnum((unsigned char) compound[at]) || compound[at] == '-'
               || compound[at] == '_')) at++;
    size_t end = at;
    while (at < compound_length && isspace((unsigned char) compound[at]))
        at++;
    if (end == begin || at >= compound_length) return false;
    char next = compound[at];
    bool operator_follows = next == ']' || next == '='
        || ((next == '~' || next == '|' || next == '^' || next == '$'
             || next == '*')
            && at + 1 < compound_length && compound[at + 1] == '=');
    if (!operator_follows
        || span_case_equal(compound + begin, end - begin, STYLE_FOCUS_MARKER))
        return false;
    *hash = style_retained_gate_attribute_hash(compound + begin, end - begin);
    return true;
}

StyleRetainedGate style_retained_gate_begin(const Stylesheet *sheet,
                                            lxb_dom_node_t *node)
{
    StyleRetainedGate previous = {0};
    if (sheet == NULL || sheet->resolve_scratch == NULL) return previous;
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    previous = scratch->retained_gate;
    scratch->retained_gate.node = NULL;
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT)
        return previous;
    stylesheet_prepare_rule_index((Stylesheet *) sheet);
    if (!sheet->custom_rule_index_ready || sheet->retained_gate == NULL)
        return previous;
    const uint64_t *gate = sheet->retained_gate;
    const uint32_t slots = STYLE_RETAINED_GATE_SLOTS - 1u;
    StyleMatchSubject subject = {0};
    style_match_subject_prepare(node, &subject);
    uint64_t mask = 0;
    if (subject.tag != NULL && subject.tag_length != 0)
        mask |= gate[style_rule_key_hash(SELECTOR_TAG, subject.tag,
                                         subject.tag_length) & slots];
    if (subject.id != NULL && subject.id_length != 0)
        mask |= gate[style_rule_key_hash(SELECTOR_ID, subject.id,
                                         subject.id_length) & slots];
    /* Split as class_contains_length splits. */
    size_t at = 0;
    while (subject.classes != NULL && at < subject.classes_length) {
        while (at < subject.classes_length
               && isspace((unsigned char) subject.classes[at])) at++;
        size_t begin = at;
        while (at < subject.classes_length
               && !isspace((unsigned char) subject.classes[at])) at++;
        if (at != begin)
            mask |= gate[style_rule_key_hash(SELECTOR_CLASS,
                                             subject.classes + begin,
                                             at - begin) & slots];
    }
    for (const lxb_dom_attr_t *attr =
             lxb_dom_interface_element(node)->first_attr;
         attr != NULL; attr = attr->next) {
        size_t name_length = 0;
        const char *name = (const char *) lxb_dom_attr_qualified_name(
            (lxb_dom_attr_t *) attr, &name_length);
        if (name == NULL || name_length == 0) continue;
        mask |= gate[style_retained_gate_attribute_hash(name, name_length)
                     & slots];
        /* A prefixed name (xlink:href) also answers for its local part. */
        const char *colon = memchr(name, ':', name_length);
        if (colon != NULL && (size_t) (colon - name) + 1u < name_length)
            mask |= gate[style_retained_gate_attribute_hash(
                             colon + 1,
                             name_length - (size_t) (colon - name) - 1u)
                         & slots];
    }
    scratch->retained_gate = (StyleRetainedGate) {
        .node = node, .mask = mask,
        .generation = sheet->retained_gate_generation
    };
    return previous;
}

void style_retained_gate_end(const Stylesheet *sheet,
                             StyleRetainedGate previous)
{
    if (sheet != NULL && sheet->resolve_scratch != NULL)
        sheet->resolve_scratch->retained_gate = previous;
}

static int compare_shadow_carriers(const void *left, const void *right)
{
    uintptr_t a = (uintptr_t) *(const lxb_dom_node_t *const *) left;
    uintptr_t b = (uintptr_t) *(const lxb_dom_node_t *const *) right;
    return a == b ? 0 : a < b ? -1 : 1;
}

/* Builds Stylesheet.shadow_carriers from the shadow-tree <style> scopes,
   unless an index already did. Without it (no scope, or a refused
   allocation) every rule keeps group 0 and lookups scan them all, as
   before the groups. */
void stylesheet_prepare_shadow_carriers(Stylesheet *sheet)
{
    size_t scopes = sheet->scopes.shadow_scope_count;
    if (scopes == 0 || sheet->shadow_carriers != NULL) return;
    const lxb_dom_node_t **carriers = budget_malloc(
        sheet->budget, scopes * sizeof(*carriers));
    if (carriers == NULL) return;
    for (size_t i = 0; i < scopes; i++)
        carriers[i] = sheet->scopes.shadow_scopes[i].carrier;
    qsort(carriers, scopes, sizeof(*carriers), compare_shadow_carriers);
    size_t distinct = 0;
    for (size_t i = 0; i < scopes; i++) {
        if (distinct == 0 || carriers[distinct - 1u] != carriers[i])
            carriers[distinct++] = carriers[i];
    }
    sheet->shadow_carriers = carriers;
    sheet->shadow_carrier_count = distinct;
    sheet->shadow_carrier_bytes = scopes * sizeof(*carriers);
}

static uint32_t style_rule_key_hash(SelectorType type, const char *text,
                                    size_t length)
{
    /* The open-addressed table consumes only the low log2(capacity) bits
       and confirms collisions with an exact type/length/text comparison.
       A 64-bit FNV multiply therefore bought no correctness while being
       particularly expensive on 32-bit Allegrex. */
    bool fold_case = type == SELECTOR_TAG || type == SELECTOR_ATTRIBUTE;
    uint32_t hash = style_fnv1a(STYLE_FNV1A_SEED ^ (uint32_t) type, text,
                                length, fold_case);
    return hash == 0 ? UINT32_C(1) : hash;
}

/* Tag and attribute-name buckets fold ASCII case (style_rule_key_hash);
   class and id keys are exact. */
static bool style_rule_key_text_equal(SelectorType type, const char *left,
                                      const char *right, size_t length)
{
    if (memcmp(left, right, length) == 0) return true;
    if (type != SELECTOR_TAG && type != SELECTOR_ATTRIBUTE) return false;
    for (size_t i = 0; i < length; i++) {
        if (style_ascii_lower((unsigned char) left[i])
            != style_ascii_lower((unsigned char) right[i])) return false;
    }
    return true;
}

const char *style_rule_fast_key(const StyleRule *rule)
{
    return rule != NULL && rule->has_fast_key && rule->selector != NULL
           && rule->fast_key_offset <= rule->selector_length
           && rule->fast_key_length
                <= rule->selector_length - rule->fast_key_offset
        ? rule->selector + rule->fast_key_offset : NULL;
}

/* The rule-index key of a rule without a stored fast key, derived from the
   matcher's own reading of its rightmost compound; NULL when there is none.
   A stored fast key must be escape-free and short (it is compared in place
   and its length kept in a byte), so Tailwind-style utility classes such as
   `.w-\[20\%\]` or `.md\:flex` used to land in the universal range and be
   matched in full against every element: 95% of the unindexed rules on the
   heavy census pages, about 300 selector tests per element.

   The compound matcher (compound_matches_depth) tests the compound's tokens
   in order and fails at the first one the element lacks, after decoding each
   identifier with style_selector_identifier_span. So the leading run of
   `.class` / `#id` tokens is required of every element the rule matches,
   exactly as decoded there: the rule can only match an element carrying the
   decoded ID (preferred) or the run's last decoded class. The compound starts
   at the rule's prepared rightmost-compound offset, the split both the
   string matcher and the compiled program use. Nothing else reads this key:
   every other fast-key consumer still treats the rule as keyless. */
static size_t style_index_skip_block(const char *text, size_t length,
                                     size_t at);

static const char *style_compound_index_key_ex(
    const char *text, size_t length, char *scratch, size_t capacity,
    SelectorType *type, size_t *key_length, bool allow_tag, bool allow_attr)
{
    size_t at = 0;
    if (length == 0) return NULL;
    const char *id_key = NULL, *class_key = NULL;
    const char *attr_key = NULL, *tag_key = NULL;
    size_t id_begin = 0, id_length = 0;
    size_t class_begin = 0, class_length = 0;
    size_t attr_begin = 0, attr_length = 0;
    size_t tag_begin = 0, tag_length = 0;
    if (text[0] == '*') {
        if (length > 1 && text[1] == '|') return NULL;
        at = 1;
    } else if (text[0] != '.' && text[0] != '#' && text[0] != '['
               && text[0] != ':') {
        size_t end = skip_selector_identifier(text, length, 0);
        if (end == 0 || (end < length && text[end] == '|')) return NULL;
        if (allow_tag) {
            tag_key = text;
            tag_begin = 0;
            tag_length = end;
        }
        at = end;
    }
    while (at < length) {
        char ch = text[at];
        if (ch == '#' || ch == '.') {
            at++;
            size_t end = skip_selector_identifier(text, length, at);
            if (end == at) return NULL;
            if (ch == '#') {
                if (id_key == NULL) {
                    id_key = text;
                    id_begin = at;
                    id_length = end - at;
                }
            } else {
                class_key = text;
                class_begin = at;
                class_length = end - at;
            }
            at = end;
        } else if (ch == '[') {
            size_t close = style_index_skip_block(text, length, at);
            if (close > length || close < at + 3u || text[close - 1] != ']')
                return NULL;
            if (allow_attr && attr_key == NULL) {
                size_t p = at + 1u;
                size_t inner_end = close - 1u;
                while (p < inner_end && isspace((unsigned char) text[p])) p++;
                size_t start = p;
                while (p < inner_end && (unsigned char) text[p] < 0x80u
                       && style_selector_attribute_name_byte(
                              (unsigned char) text[p])) p++;
                size_t name_end = p;
                while (p < inner_end && isspace((unsigned char) text[p])) p++;
                if (name_end > start && name_end - start <= 63u
                    && (p == inner_end || text[p] == '='
                        || (p + 1u < inner_end && text[p + 1u] == '='
                            && strchr("~|^$*", text[p]) != NULL))
                    && !span_case_equal(text + start, name_end - start,
                                        STYLE_FOCUS_MARKER)) {
                    attr_key = text;
                    attr_begin = start;
                    attr_length = name_end - start;
                }
            }
            at = close;
        } else if (ch == ':') {
            at++;
            if (at < length && text[at] == ':') at++;
            size_t end = skip_selector_identifier(text, length, at);
            if (end == at) return NULL;
            at = end;
            if (at < length && text[at] == '(') {
                size_t close = style_index_skip_block(text, length, at);
                if (close > length || text[close - 1] != ')') return NULL;
                at = close;
            }
        } else {
            return NULL;
        }
    }
    if (id_key != NULL) {
        const char *key = style_selector_identifier_span(
            text + id_begin, id_length, scratch, capacity, key_length);
        if (key == NULL || *key_length == 0) return NULL;
        *type = SELECTOR_ID;
        return key;
    }
    if (class_key != NULL) {
        const char *key = style_selector_identifier_span(
            text + class_begin, class_length, scratch, capacity, key_length);
        if (key == NULL || *key_length == 0) return NULL;
        *type = SELECTOR_CLASS;
        return key;
    }
    if (attr_key != NULL) {
        *type = SELECTOR_ATTRIBUTE;
        *key_length = attr_length;
        return text + attr_begin;
    }
    if (tag_key != NULL) {
        const char *key = style_selector_identifier_span(
            text + tag_begin, tag_length, scratch, capacity, key_length);
        if (key == NULL || *key_length == 0) return NULL;
        *type = SELECTOR_TAG;
        return key;
    }
    return NULL;
}

static const char *style_rule_index_derived_key(
    const StyleRule *rule, char *scratch, size_t capacity,
    SelectorType *type, size_t *key_length)
{
    if (rule == NULL || rule->selector == NULL
        || scratch == NULL || type == NULL || key_length == NULL)
        return NULL;
    if (rule->has_fast_key && rule->type != SELECTOR_TAG) return NULL;
    const char *text = NULL;
    size_t length = 0;
    if (!style_rule_matcher_compound(rule, &text, &length)) return NULL;
    return style_compound_index_key_ex(
        text, length, scratch, capacity, type, key_length,
        !rule->has_fast_key, true);
}

/* Past the string, bracket or parenthesis block opening at `at`. */
static size_t style_index_skip_block(const char *text, size_t length,
                                     size_t at)
{
    char open = text[at];
    if (open == '"' || open == '\'') {
        for (at++; at < length; at++) {
            if (text[at] == '\\') at++;
            else if (text[at] == open) return at + 1;
        }
        return length;
    }
    char close = open == '(' ? ')' : ']';
    unsigned depth = 0;
    for (; at < length; at++) {
        char value = text[at];
        if (value == '\\') at++;
        else if (value == '"' || value == '\'')
            at = style_index_skip_block(text, length, at) - 1;
        else if (value == open) depth++;
        else if (value == close && --depth == 0) return at + 1;
    }
    return length;
}

#define STYLE_RULE_INDEX_OPTION_LIMIT 16u
typedef bool (*StyleRuleOptionVisit)(void *context, SelectorType type,
                                     const char *key, size_t length);

/* The options of one :is()/:where() argument [at, end): their number when
   each ends on a compound with a leading class or id (calling `visit`, when
   given, with each key; it stops the walk by returning true), else 0. */
static size_t style_index_list_keys(const char *text, size_t at, size_t end,
                                    StyleRuleOptionVisit visit,
                                    void *context)
{
    size_t options = 0;
    while (at < end) {
        size_t item_end = at;
        while (item_end < end && text[item_end] != ',') {
            char value = text[item_end];
            item_end = value == '\\' ? item_end + 2
                : value == '(' || value == '[' || value == '"'
                  || value == '\'' ? style_index_skip_block(text, end, item_end)
                : item_end + 1;
        }
        if (item_end > end) item_end = end;
        const char *option = text + at;
        size_t length = item_end - at;
        trim(&option, &length);
        size_t start = length == 0 ? 0
            : style_selector_rightmost_compound_start(option, length);
        char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
        SelectorType type = SELECTOR_TAG;
        size_t key_length = 0;
        const char *key = start >= length ? NULL
            : style_compound_index_key_ex(option + start, length - start,
                                          scratch, sizeof(scratch), &type,
                                          &key_length, true, true);
        if (key == NULL || ++options > STYLE_RULE_INDEX_OPTION_LIMIT)
            return 0;
        if (visit != NULL && visit(context, type, key, key_length))
            return options;
        at = item_end + 1;
    }
    return options;
}

/* The options of the first :is()/:where() of the rule's rightmost compound
   whose options all end on a compound with a leading class or id (see
   style_index_list_keys), at most STYLE_RULE_INDEX_OPTION_LIMIT; 0 when it
   has none. An element the rule matches matches one option, so carries its
   key: the rule index files the rule in one bucket per key instead of the
   universal range. Only the index reads these keys, as it reads the
   derived ones. */
static size_t style_rule_index_option_keys(const StyleRule *rule,
                                           StyleRuleOptionVisit visit,
                                           void *context)
{
    const char *text = NULL;
    size_t length = 0;
    if (rule == NULL || rule->has_fast_key || rule->selector == NULL
        || memchr(rule->selector, '(', rule->selector_length) == NULL
        || !style_rule_matcher_compound(rule, &text, &length)) return 0;
    for (size_t at = 0; at < length;) {
        char value = text[at];
        if (value == '\\') {
            at += 2;
            continue;
        }
        if (value == '"' || value == '\'' || value == '[' || value == '(') {
            at = style_index_skip_block(text, length, at);
            continue;
        }
        if (value != ':' || (at + 1 < length && text[at + 1] == ':')) {
            at += value == ':' ? 2 : 1;
            continue;
        }
        size_t name = at + 1;
        size_t open = skip_selector_identifier(text, length, name);
        at = open > name ? open : name;
        if (open >= length || text[open] != '('
            || !((open - name == 2 && strncasecmp(text + name, "is", 2) == 0)
                 || (open - name == 5
                     && strncasecmp(text + name, "where", 5) == 0)))
            continue;
        size_t close = style_index_skip_block(text, length, open);
        if (close > length || text[close - 1] != ')') return 0;
        at = close;
        size_t options = style_index_list_keys(text, open + 1, close - 1,
                                               NULL, NULL);
        if (options == 0) continue;
        if (visit != NULL)
            (void) style_index_list_keys(text, open + 1, close - 1, visit,
                                         context);
        return options;
    }
    return 0;
}

/* The key a rule is indexed under: its stored class/id fast key, else a
   derived id/class/attribute key (also upgrading tag-keyed rules such as
   `div.md\:flex` or `button[data-x]`), else its stored tag key; NULL for a
   rule that stays in the universal range or uses :is()/:where() option keys. */
static const char *style_rule_index_key(
    const StyleRule *rule, char *scratch, SelectorType *type,
    size_t *key_length)
{
    if (rule->has_fast_key && rule->type != SELECTOR_TAG) {
        *type = (SelectorType) rule->type;
        *key_length = rule->fast_key_length;
        return style_rule_fast_key(rule);
    }
    const char *derived = style_rule_index_derived_key(
        rule, scratch, STYLE_SELECTOR_IDENTIFIER_CAPACITY, type, key_length);
    if (derived != NULL) return derived;
    if (rule->has_fast_key) {
        *type = (SelectorType) rule->type;
        *key_length = rule->fast_key_length;
        return style_rule_fast_key(rule);
    }
    return NULL;
}

static bool style_rule_bucket_key_matches(
    const Stylesheet *sheet, const StyleRuleIndexBucket *bucket,
    SelectorType type, const char *text, size_t length, uint32_t hash,
    PseudoElement pseudo)
{
    if (bucket->representative == STYLE_RULE_INDEX_EMPTY
        || bucket->hash != hash) return false;
    uint32_t rep_word = bucket->representative;
    uint32_t rep_index = rep_word & STYLE_BUCKET_REP_INDEX_MASK;
    if (rep_index >= sheet->count) return false;
    const StyleRule *rule = &sheet->rules[rep_index];
    if (rule->pseudo != pseudo) return false;
    if ((rep_word & STYLE_BUCKET_REP_OPTION) != 0) return true;
    SelectorType rep_type = (SelectorType) (
        (rep_word >> STYLE_BUCKET_REP_TYPE_SHIFT) & 3u);
    if (rep_type != type) return false;
    if ((rep_word & STYLE_BUCKET_REP_FAST) != 0) {
        return rule->fast_key_length == length
            && style_rule_key_text_equal(type, style_rule_fast_key(rule),
                                         text, length);
    }
    char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
    size_t rep_length = 0;
    const char *rep_key = style_rule_index_derived_key(
        rule, scratch, sizeof(scratch), &rep_type, &rep_length);
    return rep_key == NULL
        || (rep_type == type && rep_length == length
            && style_rule_key_text_equal(type, rep_key, text, length));
}

StyleRuleIndexBucket *style_rule_find_bucket(
    const Stylesheet *sheet, SelectorType type, const char *text,
    size_t length, bool create, PseudoElement pseudo)
{
    if (sheet == NULL || sheet->rule_index_slots == NULL
        || sheet->rule_index_bucket_count == 0 || text == NULL) return NULL;
    uint32_t hash = style_rule_key_hash(type, text, length)
        ^ ((uint32_t) pseudo * UINT32_C(0x9e3779b9));
    size_t mask = sheet->rule_index_bucket_count - 1;
    size_t slot = (size_t) hash & mask;
    for (size_t probes = 0; probes < sheet->rule_index_bucket_count;
         probes++, slot = (slot + 1) & mask) {
        uint32_t index = sheet->rule_index_slots[slot];
        if (index == 0) {
            if (!create) return NULL;
            Stylesheet *mutable_sheet = (Stylesheet *) sheet;
            if (sheet->rule_index_payload_count
                == sheet->rule_index_payload_capacity) {
                size_t capacity = sheet->rule_index_payload_capacity;
                size_t keys = sheet->rule_index_key_limit;
                capacity = capacity == 0 ? 128u
                    : capacity > keys / 2u ? keys : capacity * 2u;
                if (capacity > keys) capacity = keys;
                if (capacity <= sheet->rule_index_payload_count
                    || capacity > UINT32_MAX
                    || capacity > SIZE_MAX / sizeof(StyleRuleIndexBucket))
                    return NULL;
                StyleRuleIndexBucket *grown = budget_realloc(
                    sheet->budget, sheet->rule_index_buckets,
                    capacity * sizeof(*grown));
                if (grown == NULL) return NULL;
                mutable_sheet->rule_index_buckets = grown;
                mutable_sheet->rule_index_payload_capacity = capacity;
            }
            index = (uint32_t) mutable_sheet->rule_index_payload_count++;
            StyleRuleIndexBucket *bucket = &sheet->rule_index_buckets[index];
            *bucket = (StyleRuleIndexBucket) {
                .hash = hash, .representative = STYLE_RULE_INDEX_EMPTY
            };
            sheet->rule_index_slots[slot] = index + 1u;
            return bucket;
        }
        StyleRuleIndexBucket *bucket = &sheet->rule_index_buckets[index - 1u];
        if (style_rule_bucket_key_matches(sheet, bucket, type, text, length,
                                          hash, pseudo)) return bucket;
    }
    return NULL;
}

static void stylesheet_compact_storage(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL) return;
#define STYLE_SHRINK(field, count_field, capacity_field) do { \
        if (sheet->count_field != 0 \
            && sheet->capacity_field > sheet->count_field) { \
            void *compact = budget_realloc( \
                sheet->budget, sheet->field, \
                sheet->count_field * sizeof(*sheet->field)); \
            if (compact != NULL) { \
                sheet->field = compact; \
                sheet->capacity_field = sheet->count_field; \
            } \
        } \
    } while (0)
    STYLE_SHRINK(rules, count, capacity);
    STYLE_SHRINK(declarations, declaration_count, declaration_capacity);
    STYLE_SHRINK(declaration_values, declaration_value_bytes,
                 declaration_value_capacity);
    STYLE_SHRINK(variables, variable_count, variable_capacity);
    STYLE_SHRINK(custom_rules, custom_rule_count, custom_rule_capacity);
    STYLE_SHRINK(transition_rules, transition_rule_count,
                 transition_rule_capacity);
    STYLE_SHRINK(deferred_instructions, deferred_instruction_count,
                 deferred_instruction_capacity);
    STYLE_SHRINK(generated_texts, generated_text_count,
                 generated_text_capacity);
    STYLE_SHRINK(counter_operation_sets, counter_operation_set_count,
                 counter_operation_set_capacity);
    STYLE_SHRINK(image_urls, image_url_count, image_url_capacity);
#undef STYLE_SHRINK
}

/* Files one rule under each distinct key of its :is() options: counting
   (style_rule_option_count, creating buckets) or filling the entries
   (style_rule_option_fill, each bucket's `first` its cursor). */
typedef struct {
    Stylesheet *sheet;
    uint32_t rule;
    /* Filed in the bucket's tail (StyleRuleIndexBucket.unscoped). */
    bool tail;
    bool failed;
    size_t limit;
    size_t used;
    /* Bucket indices, not pointers: creating a bucket may move them. */
    uint32_t buckets[STYLE_RULE_INDEX_OPTION_LIMIT];
} StyleRuleOptionFile;

static StyleRuleIndexBucket *style_rule_option_bucket(
    StyleRuleOptionFile *file, SelectorType type, const char *key,
    size_t length, bool create)
{
    const StyleRule *rule = &file->sheet->rules[file->rule];
    StyleRuleIndexBucket *bucket = style_rule_find_bucket(
        file->sheet, type, key, length, create, (PseudoElement) rule->pseudo);
    if (bucket == NULL) {
        file->failed = true;
        return NULL;
    }
    uint32_t index = (uint32_t) (bucket - file->sheet->rule_index_buckets);
    for (size_t i = 0; i < file->used; i++)
        if (file->buckets[i] == index) return NULL;
    file->buckets[file->used++] = index;
    return bucket;
}

static bool style_rule_option_count(void *context, SelectorType type,
                                    const char *key, size_t length)
{
    StyleRuleOptionFile *file = context;
    StyleRuleIndexBucket *bucket =
        style_rule_option_bucket(file, type, key, length, true);
    if (bucket != NULL) {
        if (type == SELECTOR_ATTRIBUTE)
            file->sheet->rule_index_has_attributes = true;
        if (bucket->representative == STYLE_RULE_INDEX_EMPTY)
            bucket->representative = file->rule | STYLE_BUCKET_REP_OPTION;
        bucket->count++;
        if (!file->tail) bucket->unscoped++;
    }
    return file->failed;
}

static bool style_rule_option_fill(void *context, SelectorType type,
                                   const char *key, size_t length)
{
    StyleRuleOptionFile *file = context;
    StyleRuleIndexBucket *bucket =
        style_rule_option_bucket(file, type, key, length, false);
    if (bucket != NULL) {
        if (bucket->first >= file->limit) file->failed = true;
        else file->sheet->rule_index_entries[bucket->first++] = file->rule;
    }
    return file->failed;
}

/* Builds Stylesheet.rule_index_groups for a sheet with a shadow tree's
   <style>. Without it (none, too many rules, or a refused allocation)
   every rule keeps group 0, as before the groups. */
static void stylesheet_prepare_rule_groups(Stylesheet *sheet)
{
    _Static_assert(STYLE_SHADOW_SCOPE_LIMIT <= UINT16_MAX
                   && STYLE_SHADOW_SCOPE_LIMIT
                      < (UINT32_C(1) << (32u - STYLE_RULE_TREE_GROUP_INDEX_BITS)),
                   "every tree group fits its uint16_t and the packed sort key");
    if (sheet->scopes.shadow_scope_count == 0
        || sheet->count >= STYLE_RULE_TREE_GROUP_RULE_LIMIT) return;
    stylesheet_prepare_shadow_carriers(sheet);
    if (sheet->shadow_carrier_count == 0) return;
    uint16_t *groups = budget_calloc(sheet->budget, sheet->count,
                                     sizeof(*groups));
    if (groups == NULL) {
        stylesheet_release_shadow_carriers(sheet);
        return;
    }
    uint64_t shadow_only = sheet->scopes.adopted_scopes_failed
        ? 0 : sheet->scopes.adopted_shadow_only_mask;
    bool grouped = false;
    for (size_t i = 0; i < sheet->count; i++) {
        const StyleRule *rule = &sheet->rules[i];
        /* A rule of a sheet only shadow roots adopt is admitted by its
           adopting roots, not a <style>'s tree; it stays in group 0. */
        if (shadow_only != 0
            && (style_adopted_source_bit(sheet, rule->order) & shadow_only)
                != 0) continue;
        groups[i] = (uint16_t) style_shadow_carrier_group(
            sheet, style_shadow_scope_carrier(sheet, rule->order));
        if (groups[i] != 0) grouped = true;
    }
    if (!grouped) {
        budget_free(sheet->budget, groups);
        stylesheet_release_shadow_carriers(sheet);
        return;
    }
    sheet->rule_index_groups = groups;
}

static int compare_rule_tail_keys(const void *left, const void *right)
{
    uint32_t a = *(const uint32_t *) left, b = *(const uint32_t *) right;
    return a == b ? 0 : a < b ? -1 : 1;
}

/* Sorts the entries [begin, end), ascending by rule index, by (tree group,
   rule index): group 0 (adopted-scoped rules) stays first. */
static void stylesheet_sort_rule_tail(Stylesheet *sheet, uint32_t begin,
                                      uint32_t end)
{
    uint32_t *entries = sheet->rule_index_entries;
    const uint16_t *groups = sheet->rule_index_groups;
    bool grouped = false;
    for (uint32_t i = begin; !grouped && i < end; i++)
        grouped = groups[entries[i]] != 0;
    if (!grouped || end - begin < 2u) return;
    for (uint32_t i = begin; i < end; i++)
        entries[i] |= (uint32_t) groups[entries[i]]
            << STYLE_RULE_TREE_GROUP_INDEX_BITS;
    qsort(entries + begin, end - begin, sizeof(*entries),
          compare_rule_tail_keys);
    for (uint32_t i = begin; i < end; i++)
        entries[i] &= STYLE_RULE_TREE_GROUP_RULE_LIMIT - 1u;
}

size_t stylesheet_rules_tested_per_element(Stylesheet *sheet)
{
    if (sheet == NULL) return 0;
    stylesheet_prepare_rule_index(sheet);
    return sheet->rule_index_ready
        ? sheet->rule_index_universal_unscoped_ends[PSEUDO_NONE]
        : sheet->count;
}

bool style_rule_is_dead_never_match(const Stylesheet *sheet,
                                           size_t rule_index)
{
    const StyleRule *rule = &sheet->rules[rule_index];
    if (rule->selector == NULL
        || memchr(rule->selector, ':', rule->selector_length) == NULL) {
        return false;
    }
    /* style_selector_compile() skips any rule with a direct never-match
       pseudo-class, so a compiled offset proves the rule is live in O(1). */
    if (sheet->selector_program_ready
        && sheet->selector_program_offsets != NULL
        && sheet->selector_program_offsets[rule_index] != UINT16_MAX) {
        return false;
    }
    return style_selector_has_direct_never_match_pseudo(
        rule->selector, rule->selector_length);
}

void stylesheet_prepare_rule_index(Stylesheet *sheet)
{
    stylesheet_prepare_custom_rule_index(sheet);
    stylesheet_prepare_selector_program(sheet);
    if (sheet == NULL || sheet->budget == NULL || sheet->rule_index_ready
        || sheet->rule_index_attempted) return;
    sheet->rule_index_attempted = true;
    stylesheet_compact_storage(sheet);
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_DISABLE_STYLE_INDEX") != NULL) return;
#endif
    if (sheet->count == 0 || sheet->count > STYLE_BUCKET_REP_INDEX_MASK
        || sheet->count > SIZE_MAX / 2u
        || sheet->count > SIZE_MAX / sizeof(uint32_t)) return;

    /* Option rules file under up to STYLE_RULE_INDEX_OPTION_LIMIT keys. */
    size_t keys = sheet->count;
    for (size_t i = 0; i < sheet->count; i++) {
        size_t options = style_rule_index_option_keys(
            &sheet->rules[i], NULL, NULL);
        if (options > 1u && keys <= SIZE_MAX / 4u - options)
            keys += options - 1u;
    }
    if (keys > SIZE_MAX / 4u) return;
    size_t bucket_count = 16;
    while (bucket_count < keys * 2u) {
        if (bucket_count > SIZE_MAX / 2u) return;
        bucket_count *= 2u;
    }
    if (bucket_count > SIZE_MAX / sizeof(uint32_t)) return;
    uint32_t *slots = budget_calloc(
        sheet->budget, bucket_count, sizeof(*slots));
    uint32_t *entries = budget_malloc(
        sheet->budget, sheet->count * sizeof(*entries));
    if (slots == NULL || entries == NULL) {
        budget_free(sheet->budget, slots);
        budget_free(sheet->budget, entries);
        return;
    }
    sheet->rule_index_slots = slots;
    sheet->rule_index_entries = entries;
    sheet->rule_index_bucket_count = bucket_count;
    sheet->rule_index_key_limit = keys;

    char key_scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
    sheet->rule_index_derived_keys = 0;
    size_t universal_count = 0, option_entries = 0;
    uint32_t universal_counts[PSEUDO_COUNT] = {0};
    uint32_t universal_scoped[PSEUDO_COUNT] = {0};
    /* Rules of adopted sheets only shadow roots adopt are kept after the
       other rules of each range, so elements outside every adopting
       carrier never see them as candidates. */
    uint64_t shadow_only = sheet->scopes.adopted_scopes_failed
        ? 0 : sheet->scopes.adopted_shadow_only_mask;
    sheet->rule_index_scoped_split = false;
    /* Rules of shadow trees' <style>s go there too, and are then sorted
       by tree (stylesheet_sort_rule_tail). */
    stylesheet_prepare_rule_groups(sheet);
    const uint16_t *groups = sheet->rule_index_groups;
    _Static_assert(PSEUDO_NONE == 0 && PSEUDO_BEFORE == 1 && PSEUDO_AFTER == 2
                   && PSEUDO_PLACEHOLDER == 3 && PSEUDO_BACKDROP == 4
                   && PSEUDO_MARKER == 5 && PSEUDO_COUNT == 6,
                   "rule-index partitions must cover every pseudo element");
    size_t skipped_dead = 0;
    uint8_t *dead_bits = budget_calloc(
        sheet->budget, (sheet->count + 7u) / 8u, 1u);
    for (size_t i = 0; i < sheet->count; i++) {
        const StyleRule *rule = &sheet->rules[i];
        if (style_rule_is_dead_never_match(sheet, i)) {
            if (dead_bits != NULL) dead_bits[i >> 3] |= (uint8_t) (1u << (i & 7u));
            skipped_dead++;
            continue;
        }
        bool scoped = shadow_only != 0
            && (style_adopted_source_bit(sheet, rule->order)
                & shadow_only) != 0;
        if (scoped) sheet->rule_index_scoped_split = true;
        bool tail = scoped || (groups != NULL && groups[i] != 0);
        SelectorType key_type = SELECTOR_TAG;
        size_t length = 0;
        const char *fast_key = style_rule_index_key(
            rule, key_scratch, &key_type, &length);
        if (fast_key == NULL && !rule->has_fast_key) {
            StyleRuleOptionFile file = {
                .sheet = sheet, .rule = (uint32_t) i, .tail = tail
            };
            if (style_rule_index_option_keys(rule, NULL, NULL) != 0) {
                (void) style_rule_index_option_keys(
                    rule, style_rule_option_count, &file);
                if (file.failed) {
                    budget_free(sheet->budget, dead_bits);
                    stylesheet_drop_rule_index(sheet);
                    sheet->rule_index_attempted = true;
                    return;
                }
                option_entries += file.used - 1u;
                continue;
            }
            universal_count++;
            universal_counts[rule->pseudo]++;
            if (tail) universal_scoped[rule->pseudo]++;
            continue;
        }
        if (fast_key == NULL) {
            budget_free(sheet->budget, dead_bits);
            stylesheet_drop_rule_index(sheet);
            sheet->rule_index_attempted = true;
            return;
        }
        if (!rule->has_fast_key || key_type != (SelectorType) rule->type)
            sheet->rule_index_derived_keys++;
        if (key_type == SELECTOR_ATTRIBUTE)
            sheet->rule_index_has_attributes = true;
        StyleRuleIndexBucket *bucket = style_rule_find_bucket(
            sheet, key_type, fast_key, length, true,
            (PseudoElement) rule->pseudo);
        if (bucket == NULL) {
            budget_free(sheet->budget, dead_bits);
            stylesheet_drop_rule_index(sheet);
            sheet->rule_index_attempted = true;
            return;
        }
        if (bucket->representative == STYLE_RULE_INDEX_EMPTY) {
            bool rep_fast = rule->has_fast_key
                && key_type == (SelectorType) rule->type;
            bucket->representative = (uint32_t) i
                | (((uint32_t) key_type & 3u) << STYLE_BUCKET_REP_TYPE_SHIFT)
                | (rep_fast ? STYLE_BUCKET_REP_FAST : 0u);
        }
        bucket->count++;
        if (!tail) bucket->unscoped++;
    }
    size_t entry_count = sheet->count - skipped_dead + option_entries;
    if (option_entries != 0) {
        entries = entry_count > UINT32_MAX
                || entry_count > SIZE_MAX / sizeof(*entries) ? NULL
            : budget_realloc(sheet->budget, sheet->rule_index_entries,
                             entry_count * sizeof(*entries));
        if (entries == NULL) {
            budget_free(sheet->budget, dead_bits);
            stylesheet_drop_rule_index(sheet);
            sheet->rule_index_attempted = true;
            return;
        }
        sheet->rule_index_entries = entries;
    }
    size_t next = universal_count;
    for (size_t i = 0; i < bucket_count; i++) {
        if (slots[i] == 0) continue;
        StyleRuleIndexBucket *bucket =
            &sheet->rule_index_buckets[slots[i] - 1u];
        bucket->first = (uint32_t) next;
        next += bucket->count;
    }
    if (next != entry_count) {
        budget_free(sheet->budget, dead_bits);
        stylesheet_drop_rule_index(sheet);
        sheet->rule_index_attempted = true;
        return;
    }
    uint32_t universal_at[PSEUDO_COUNT] = {0};
    for (size_t i = 1; i < PSEUDO_COUNT; i++)
        universal_at[i] = universal_at[i - 1] + universal_counts[i - 1];
    uint32_t universal_scoped_at[PSEUDO_COUNT];
    for (size_t i = 0; i < PSEUDO_COUNT; i++) {
        sheet->rule_index_universal_ends[i] = universal_at[i] + universal_counts[i];
        sheet->rule_index_universal_unscoped_ends[i] =
            sheet->rule_index_universal_ends[i] - universal_scoped[i];
        universal_scoped_at[i] = sheet->rule_index_universal_unscoped_ends[i];
    }
    /* Unscoped rules first, then the tail (scoped and grouped ones), each
       pass ascending. Skip pass 1 entirely when neither scoped split nor
       grouping can put any rule in the tail. */
    int pass_limit = (sheet->rule_index_scoped_split || groups != NULL) ? 2 : 1;
    for (int pass = 0; pass < pass_limit; pass++) {
        for (size_t i = 0; i < sheet->count; i++) {
            bool dead = dead_bits != NULL
                ? ((dead_bits[i >> 3] >> (i & 7u)) & 1u) != 0
                : style_rule_is_dead_never_match(sheet, i);
            if (dead) continue;
            const StyleRule *rule = &sheet->rules[i];
            bool tail = (sheet->rule_index_scoped_split
                         && (style_adopted_source_bit(sheet, rule->order)
                             & shadow_only) != 0)
                || (groups != NULL && groups[i] != 0);
            if (pass == 1 && !tail) continue;
            SelectorType key_type = SELECTOR_TAG;
            size_t key_length = 0;
            const char *fast_key = style_rule_index_key(
                rule, key_scratch, &key_type, &key_length);
            if (fast_key == NULL && !rule->has_fast_key
                && style_rule_index_option_keys(rule, NULL, NULL) != 0) {
                if (tail != (pass == 1)) continue;
                StyleRuleOptionFile file = {
                    .sheet = sheet, .rule = (uint32_t) i, .tail = tail,
                    .limit = entry_count
                };
                (void) style_rule_index_option_keys(
                    rule, style_rule_option_fill, &file);
                if (file.failed) {
                    budget_free(sheet->budget, dead_bits);
                    stylesheet_drop_rule_index(sheet);
                    sheet->rule_index_attempted = true;
                    return;
                }
                continue;
            }
            if (fast_key == NULL && !rule->has_fast_key) {
                if (pass == 0)
                    entries[tail ? universal_scoped_at[rule->pseudo]++
                                 : universal_at[rule->pseudo]++] =
                        (uint32_t) i;
                continue;
            }
            if (tail != (pass == 1)) continue;
            StyleRuleIndexBucket *bucket = fast_key == NULL ? NULL
                : style_rule_find_bucket(
                      sheet, key_type, fast_key, key_length, false,
                      (PseudoElement) rule->pseudo);
            if (bucket == NULL || bucket->first >= entry_count) {
                budget_free(sheet->budget, dead_bits);
                stylesheet_drop_rule_index(sheet);
                sheet->rule_index_attempted = true;
                return;
            }
            entries[bucket->first++] = (uint32_t) i;
        }
    }
    for (size_t i = 0; i < sheet->rule_index_payload_count; i++) {
        sheet->rule_index_buckets[i].first -= sheet->rule_index_buckets[i].count;
    }
    if (groups != NULL) {
        for (size_t i = 0; i < sheet->rule_index_payload_count; i++) {
            const StyleRuleIndexBucket *bucket = &sheet->rule_index_buckets[i];
            stylesheet_sort_rule_tail(sheet, bucket->first + bucket->unscoped,
                                      bucket->first + bucket->count);
        }
        for (size_t i = 0; i < PSEUDO_COUNT; i++)
            stylesheet_sort_rule_tail(
                sheet, sheet->rule_index_universal_unscoped_ends[i],
                sheet->rule_index_universal_ends[i]);
    }
    sheet->rule_index_universal_count = universal_count;
    sheet->rule_index_bytes = bucket_count * sizeof(*slots)
                              + sheet->rule_index_payload_capacity
                                * sizeof(*sheet->rule_index_buckets)
                              + entry_count * sizeof(*entries)
                              + (groups == NULL ? 0
                                 : sheet->count * sizeof(*groups));
    stylesheet_prepare_rule_filters(sheet, dead_bits);
    budget_free(sheet->budget, dead_bits);
    sheet->rule_index_ready = true;
}

size_t style_selector_rightmost_compound_start(const char *text, size_t length)
{
    size_t split = 0;
    char combinator = 0;
    size_t start = style_selector_last_combinator(
        text, length, &split, &combinator) ? split + 1 : 0;
    while (start < length && isspace((unsigned char) text[start])) start++;
    return start;
}

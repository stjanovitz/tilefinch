static bool stylesheet_prefers_dark;

void stylesheet_set_prefers_dark_color_scheme(bool dark)
{
    /* Media queries are evaluated when a sheet is built, so the page's
       rebuild is what restyles; retained computed styles must not wait for
       it to be noticed. */
    if (stylesheet_prefers_dark != dark) document_style_changed();
    stylesheet_prefers_dark = dark;
}

bool stylesheet_prefers_dark_color_scheme(void)
{
    return stylesheet_prefers_dark;
}

#include "media_queries.inc"

static bool media_matches(const Stylesheet *sheet, const char *text, size_t length)
{
    return media_evaluate(sheet, text, length, 1.0,
                           sheet->viewport_width, sheet->viewport_height,
                           sheet->device_width, sheet->device_height);
}

static bool media_matches_for_parse(Stylesheet *sheet, const char *text,
                                    size_t length)
{
    bool viewport_dependent = false;
    bool matched = media_evaluate_tracked(
        sheet, text, length, 1.0,
        sheet->viewport_width, sheet->viewport_height,
        sheet->device_width, sheet->device_height, &viewport_dependent);
    if (viewport_dependent) sheet->has_viewport_media_query = true;
    return matched;
}

bool stylesheet_media_matches(const Stylesheet *sheet, const char *query,
                              size_t query_length)
{
    return sheet != NULL && query != NULL
           && media_matches(sheet, query, query_length);
}

bool stylesheet_media_matches_for_parse(Stylesheet *sheet, const char *query,
                                        size_t query_length)
{
    return sheet != NULL && query != NULL
           && media_matches_for_parse(sheet, query, query_length);
}

bool stylesheet_media_matches_viewport(int width, int height, double resolution,
                                       int device_width, int device_height,
                                       const char *query, size_t length)
{
    return width > 0 && height > 0 && isfinite(resolution) && resolution > 0
        && media_evaluate(NULL, query, length, resolution, width, height,
                          device_width, device_height);
}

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

static size_t selector_matching_delimiter(const char *text, size_t length,
                                          size_t open, char left, char right)
{
    unsigned depth = 1;
    char quote = 0;
    for (size_t i = open + 1; i < length; i++) {
        if (quote != 0) {
            if (text[i] == '\\' && i + 1 < length) i++;
            else if (text[i] == quote) quote = 0;
            continue;
        }
        if (text[i] == '\'' || text[i] == '"') {
            quote = text[i];
        } else if (text[i] == left) {
            depth++;
        } else if (text[i] == right && --depth == 0) {
            return i;
        }
    }
    return length;
}

static unsigned selector_specificity_depth(const char *text, size_t length,
                                           unsigned depth);

#define SELECTOR_SPECIFICITY_COMPONENT_MASK 1023u
#define SELECTOR_SPECIFICITY_ID_UNIT (1u << 20)
#define SELECTOR_SPECIFICITY_CLASS_UNIT (1u << 10)
#define SELECTOR_SPECIFICITY_TYPE_UNIT 1u

static unsigned selector_specificity_add(unsigned left, unsigned right)
{
    unsigned left_ids = (left >> 20) & SELECTOR_SPECIFICITY_COMPONENT_MASK;
    unsigned right_ids = (right >> 20) & SELECTOR_SPECIFICITY_COMPONENT_MASK;
    unsigned left_classes =
        (left >> 10) & SELECTOR_SPECIFICITY_COMPONENT_MASK;
    unsigned right_classes =
        (right >> 10) & SELECTOR_SPECIFICITY_COMPONENT_MASK;
    unsigned left_types = left & SELECTOR_SPECIFICITY_COMPONENT_MASK;
    unsigned right_types = right & SELECTOR_SPECIFICITY_COMPONENT_MASK;
    unsigned ids = left_ids > SELECTOR_SPECIFICITY_COMPONENT_MASK - right_ids
        ? SELECTOR_SPECIFICITY_COMPONENT_MASK : left_ids + right_ids;
    unsigned classes =
        left_classes > SELECTOR_SPECIFICITY_COMPONENT_MASK - right_classes
        ? SELECTOR_SPECIFICITY_COMPONENT_MASK
        : left_classes + right_classes;
    unsigned types =
        left_types > SELECTOR_SPECIFICITY_COMPONENT_MASK - right_types
        ? SELECTOR_SPECIFICITY_COMPONENT_MASK : left_types + right_types;
    return (ids << 20) | (classes << 10) | types;
}

static unsigned selector_list_max_specificity(const char *text, size_t length,
                                              unsigned depth)
{
    unsigned maximum = 0;
    size_t begin = 0;
    unsigned parentheses = 0, brackets = 0;
    char quote = 0;
    for (size_t i = 0; i <= length; i++) {
        char character = i < length ? text[i] : ',';
        if (quote != 0) {
            if (character == '\\' && i + 1 < length) i++;
            else if (character == quote) quote = 0;
            continue;
        }
        if (character == '\'' || character == '"') quote = character;
        else if (character == '(') parentheses++;
        else if (character == ')' && parentheses != 0) parentheses--;
        else if (character == '[') brackets++;
        else if (character == ']' && brackets != 0) brackets--;
        else if (character == ',' && parentheses == 0 && brackets == 0) {
            unsigned value = selector_specificity_depth(text + begin,
                                                        i - begin,
                                                        depth + 1);
            if (value > maximum) maximum = value;
            begin = i + 1;
        }
    }
    return maximum;
}

static size_t selector_nth_of_list(const char *text, size_t length)
{
    unsigned parentheses = 0, brackets = 0;
    char quote = 0;
    for (size_t at = 0; at + 2 < length; at++) {
        char character = text[at];
        if (quote != 0) {
            if (character == '\\' && at + 1 < length) at++;
            else if (character == quote) quote = 0;
            continue;
        }
        if (character == '\'' || character == '"') quote = character;
        else if (character == '(') parentheses++;
        else if (character == ')' && parentheses != 0) parentheses--;
        else if (character == '[') brackets++;
        else if (character == ']' && brackets != 0) brackets--;
        else if (parentheses == 0 && brackets == 0
                 && isspace((unsigned char) character)) {
            size_t word = at;
            while (word < length
                   && isspace((unsigned char) text[word])) word++;
            if (word + 2 < length
                && (text[word] == 'o' || text[word] == 'O')
                && (text[word + 1] == 'f' || text[word + 1] == 'F')
                && isspace((unsigned char) text[word + 2])) {
                word += 2;
                while (word < length
                       && isspace((unsigned char) text[word])) word++;
                return word;
            }
        }
    }
    return length;
}

static unsigned selector_specificity_depth(const char *text, size_t length,
                                           unsigned depth)
{
    if (depth >= 8) return 0;
    unsigned specificity = 0;
    for (size_t i = 0; i < length;) {
        unsigned char character = (unsigned char) text[i];
        if (character == '#') {
            specificity = selector_specificity_add(
                specificity, SELECTOR_SPECIFICITY_ID_UNIT);
            i = skip_selector_identifier(text, length, i + 1);
        } else if (character == '.') {
            specificity = selector_specificity_add(
                specificity, SELECTOR_SPECIFICITY_CLASS_UNIT);
            i = skip_selector_identifier(text, length, i + 1);
        } else if (character == '[') {
            specificity = selector_specificity_add(
                specificity, SELECTOR_SPECIFICITY_CLASS_UNIT);
            size_t close = selector_matching_delimiter(text, length, i,
                                                       '[', ']');
            i = close < length ? close + 1 : length;
        } else if (character == ':') {
            bool pseudo_element = i + 1 < length && text[i + 1] == ':';
            size_t name = i + (pseudo_element ? 2 : 1);
            size_t name_end = skip_selector_identifier(text, length, name);
            size_t close = length;
            if (name_end < length && text[name_end] == '(') {
                close = selector_matching_delimiter(text, length, name_end,
                                                    '(', ')');
            }
            if (pseudo_element) {
                specificity = selector_specificity_add(
                    specificity, SELECTOR_SPECIFICITY_TYPE_UNIT);
            } else if (name_end < length && text[name_end] == '('
                       && close < length) {
                size_t name_length = name_end - name;
                if (span_equal(text + name, name_length, "where")) {
                    /* :where() and its argument always have zero weight. */
                } else if (span_equal(text + name, name_length, "is")
                           || span_equal(text + name, name_length, "not")
                           || span_equal(text + name, name_length, "has")) {
                    specificity = selector_specificity_add(
                        specificity, selector_list_max_specificity(
                            text + name_end + 1,
                            close - name_end - 1, depth));
                } else {
                    specificity = selector_specificity_add(
                        specificity, SELECTOR_SPECIFICITY_CLASS_UNIT);
                    if (span_equal(text + name, name_length, "nth-child")
                        || span_equal(text + name, name_length,
                                      "nth-last-child")) {
                        const char *argument = text + name_end + 1;
                        size_t argument_length = close - name_end - 1;
                        size_t list = selector_nth_of_list(
                            argument, argument_length);
                        if (list < argument_length) {
                            specificity = selector_specificity_add(
                                specificity,
                                selector_list_max_specificity(
                                    argument + list,
                                    argument_length - list, depth));
                        }
                    }
                }
            } else {
                specificity = selector_specificity_add(
                    specificity, SELECTOR_SPECIFICITY_CLASS_UNIT);
            }
            i = close < length ? close + 1 : name_end;
        } else if ((isalpha(character) || character == '_')
                   && (i == 0 || isspace((unsigned char) text[i - 1])
                       || text[i - 1] == '>' || text[i - 1] == '+'
                       || text[i - 1] == '~')) {
            specificity = selector_specificity_add(
                specificity, SELECTOR_SPECIFICITY_TYPE_UNIT);
            i = skip_selector_identifier(text, length, i + 1);
        } else {
            i++;
        }
    }
    return specificity;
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

static void selector_assign_fast_key(StyleRule *rule, const char *text,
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

#define STYLE_PRESCAN_CUSTOM_CACHE_LIMIT 16u
#define STYLE_LAZY_DECLARATION_MAX_BYTES 4096u

typedef struct {
    const char *name;
    size_t name_length;
    const char *value;
    size_t value_length;
    uint16_t declaration_order;
    int16_t sparse_index;
    int8_t transition_kind;
    bool important;
    bool is_custom;
    bool decoded_custom;
} StylePrescannedRetainedDecl;

typedef struct {
    uint32_t declaration_indices[2];
    uint8_t image_source_slots[2];
    bool has_rules[2];
    bool prepared;
    bool prescanned;
    bool force_eager;
    bool has_known[2];
    bool has_container_units;
    bool has_image_var;
    bool custom_overflow;
    uint16_t prescan_values_flags[2];
    uint8_t cached_custom_count;
    StylePrescannedRetainedDecl cached_customs[STYLE_PRESCAN_CUSTOM_CACHE_LIMIT];
    uint64_t revert_rule_mask;
    uint64_t revert_rule_mask_high;
} StyleParsedRuleDeclarations;

static bool style_css_record_font_fixup(
    StyleCssParseContext *context, const char *declarations,
    size_t declaration_length, size_t slot, uint32_t declaration_index)
{
    if (context == NULL || context->sheet == NULL || declarations == NULL
        || declaration_length > UINT32_MAX || slot > 1) return false;
    StyleFontDeclarationFixup *fixup = NULL;
    if (context->font_fixup_count != 0) {
        StyleFontDeclarationFixup *last =
            &context->font_fixups[context->font_fixup_count - 1u];
        if (last->declarations == declarations
            && last->declaration_length == declaration_length) fixup = last;
    }
    if (fixup == NULL) {
        if (context->font_fixup_count == context->font_fixup_capacity) {
            size_t capacity = context->font_fixup_capacity == 0
                ? 16u : context->font_fixup_capacity * 2u;
            if (capacity < context->font_fixup_capacity
                || capacity > SIZE_MAX / sizeof(*context->font_fixups)) {
                return false;
            }
            StyleFontDeclarationFixup *grown = budget_realloc(
                context->sheet->budget, context->font_fixups,
                capacity * sizeof(*grown));
            if (grown == NULL) return false;
            context->font_fixups = grown;
            context->font_fixup_capacity = capacity;
        }
        fixup = &context->font_fixups[context->font_fixup_count++];
        memset(fixup, 0, sizeof(*fixup));
        fixup->declarations = declarations;
        fixup->declaration_length = declaration_length;
    }
    fixup->declaration_indices[slot] = declaration_index;
    fixup->slots |= (uint8_t) (1u << slot);
    return true;
}

static bool style_prescan_value_has_container_unit(const char *value,
                                                   size_t length)
{
    static const char *const units[] = {
        "cqw", "cqh", "cqi", "cqb", "cqmin", "cqmax"
    };
    for (size_t i = 1; i + 2u < length; i++) {
        if (((unsigned char) value[i] | 0x20u) != 'c'
            || ((unsigned char) value[i + 1] | 0x20u) != 'q') continue;
        unsigned char before = (unsigned char) value[i - 1];
        if (!(isdigit(before) || before == '.' || before == ')')) continue;
        for (size_t u = 0; u < sizeof(units) / sizeof(units[0]); u++) {
            size_t ulen = strlen(units[u]);
            if (i + ulen > length
                || strncasecmp(value + i, units[u], ulen) != 0) continue;
            unsigned char after = i + ulen < length
                ? (unsigned char) value[i + ulen] : 0;
            if (!(isalnum(after) || after == '-'
                  || after == '_' || after >= 0x80u)) {
                return true;
            }
        }
    }
    return false;
}

/* Single linear pass over a `{ ... }` declaration block, shared across every
   selector in a comma-separated list. Extracts retained custom/sparse/SVG/
   transition entries, sheet-level presence flags, and lazy-admission summary
   bits without running the full CSS property value parser. */
static void style_prescan_declaration_block(
    Stylesheet *sheet, const char *declarations, size_t declaration_length,
    StyleParsedRuleDeclarations *parsed)
{
    if (parsed->prescanned) return;
    parsed->prescanned = true;
    if (declarations == NULL || declaration_length == 0) return;
    if (declaration_length > STYLE_LAZY_DECLARATION_MAX_BYTES
        || STYLE_TRACE(sheet, PAINT)) {
        parsed->force_eager = true;
    }
    bool may_have_important =
        memchr(declarations, '!', declaration_length) != NULL;
    unsigned declaration_order = 0;
    for (size_t at = 0; at < declaration_length; declaration_order++) {
        size_t end;
        if (!declaration_span(declarations, declaration_length, &at, &end))
            break;
        size_t colon = at;
        while (colon < end && declarations[colon] != ':') colon++;
        if (colon < end) {
            const char *name = declarations + at;
            size_t name_length = colon - at;
            const char *value = declarations + colon + 1;
            size_t value_length = end - colon - 1;
            trim(&name, &name_length);
            trim(&value, &value_length);
            bool important = may_have_important
                && declaration_is_important(value, value_length);
            if (important) {
                value_length = declaration_value_length(value, value_length);
                trim(&value, &value_length);
            }
            size_t slot = important ? 1u : 0u;
            int transition_kind =
                (name_length >= 10u && ((unsigned char) name[0] | 0x20u) == 't')
                    ? transition_declaration_kind(name, name_length) : -1;
            bool is_custom = false;
            bool decoded_custom = false;
            const char *stored_name = name;
            size_t stored_name_length = name_length;
            int sparse = -1;
            if (name_length > 2u && name[0] == '-' && name[1] == '-') {
                is_custom = true;
                if (memchr(name, '\\', name_length) != NULL) {
                    decoded_custom = true;
                }
            } else {
                if (memchr(name, '\\', name_length) != NULL) {
                    char decoded[STYLE_CUSTOM_NAME_CAPACITY];
                    if (style_decode_custom_name(name, name_length, decoded)) {
                        is_custom = true;
                        decoded_custom = true;
                    }
                }
                if (!is_custom) {
                    const char *canonical = retained_presentation_property(
                        name, name_length);
                    if (canonical != NULL) {
                        is_custom = true;
                        stored_name = canonical;
                        stored_name_length = strlen(canonical);
                    }
                }
                if (!is_custom) {
                    sparse = style_sparse_property_index(name, name_length);
                    if (sparse >= 0) {
                        is_custom = true;
                        stored_name = style_sparse_properties[sparse].name;
                        stored_name_length = strlen(stored_name);
                    }
                }
            }
            if ((transition_kind >= 0 || is_custom) && !parsed->custom_overflow) {
                if (parsed->cached_custom_count
                    < STYLE_PRESCAN_CUSTOM_CACHE_LIMIT) {
                    parsed->cached_customs[parsed->cached_custom_count++] =
                        (StylePrescannedRetainedDecl) {
                            .name = stored_name,
                            .name_length = stored_name_length,
                            .value = value,
                            .value_length = value_length,
                            .declaration_order = (uint16_t) (
                                declaration_order > UINT8_MAX
                                    ? UINT8_MAX : declaration_order),
                            .sparse_index = (int16_t) sparse,
                            .transition_kind = (int8_t) transition_kind,
                            .important = important,
                            .is_custom = is_custom,
                            .decoded_custom = decoded_custom
                        };
                } else {
                    parsed->custom_overflow = true;
                }
            }
            if (!(name_length > 2u && name[0] == '-' && name[1] == '-')) {
                uint16_t pflags = style_property_prescan_flags(name, name_length);
                if (pflags != 0) {
                    if ((pflags & (STYLE_PRESCAN_PROP_ALL
                                   | STYLE_PRESCAN_PROP_BIDI)) != 0) {
                        parsed->force_eager = true;
                    }
                    if (value_length == 11u
                        && ((unsigned char) value[0] | 0x20u) == 'r'
                        && span_case_equal(value, value_length, "revert-rule")) {
                        parsed->force_eager = true;
                    }
                    parsed->has_known[slot] = true;
                    if ((pflags & STYLE_PRESCAN_PROP_DISCOVER) != 0) {
                        parsed->prescan_values_flags[slot] |=
                            STYLE_DECLARATION_VALUES_MAY_DISCOVER;
                    }
                    if ((pflags & STYLE_PRESCAN_PROP_SVG_INHERIT) != 0) {
                        parsed->prescan_values_flags[slot] |=
                            STYLE_DECLARATION_VALUES_MAY_SVG_INHERIT;
                    }
                    if ((pflags & STYLE_PRESCAN_PROP_SVG_SIZE) != 0) {
                        parsed->prescan_values_flags[slot] |=
                            STYLE_DECLARATION_VALUES_MAY_SVG_SIZE;
                    }
                    if ((pflags & STYLE_PRESCAN_PROP_CONTENT) != 0
                        && !span_case_equal(value, value_length, "none")
                        && !span_case_equal(value, value_length, "normal")) {
                        parsed->prescan_values_flags[slot] |=
                            STYLE_DECLARATION_VALUES_MAY_CONTENT;
                    }
                    bool has_pseudo_image_prop =
                        (pflags & (STYLE_PRESCAN_PROP_DISCOVER
                                   | STYLE_PRESCAN_PROP_IMAGE))
                            == (STYLE_PRESCAN_PROP_DISCOVER
                                | STYLE_PRESCAN_PROP_IMAGE)
                        && (pflags & STYLE_PRESCAN_PROP_CONTENT) == 0;
                    if (has_pseudo_image_prop
                        && (span_case_equal(value, value_length, "inherit")
                            || span_case_equal(value, value_length, "unset")
                            || span_case_equal(value, value_length, "revert"))) {
                        parsed->prescan_values_flags[slot] |=
                            STYLE_DECLARATION_VALUES_MAY_PSEUDO_IMAGE;
                    }
                    if (value_length >= 4u
                        && memchr(value, '(', value_length) != NULL) {
                        if (value_length >= 5u
                            && span_contains_text(value, value_length, "attr(")) {
                            parsed->prescan_values_flags[slot] |=
                                STYLE_DECLARATION_VALUES_MAY_ATTR;
                        }
                        if (span_contains_text(value, value_length, "var(")) {
                            parsed->prescan_values_flags[slot] |=
                                STYLE_DECLARATION_VALUES_MAY_SVG_INHERIT;
                            if ((pflags & STYLE_PRESCAN_PROP_IMAGE) != 0) {
                                parsed->has_image_var = true;
                            }
                            if (has_pseudo_image_prop) {
                                parsed->prescan_values_flags[slot] |=
                                    STYLE_DECLARATION_VALUES_MAY_PSEUDO_IMAGE;
                            }
                        }
                        if ((pflags & STYLE_PRESCAN_PROP_IMAGE) != 0
                            && span_contains_text(value, value_length, "url(")) {
                            /* Eagerly resolve external url() against its owning
                               stylesheet base URL to prevent cross-sheet aliasing. */
                            parsed->force_eager = true;
                            if (has_pseudo_image_prop) {
                                parsed->prescan_values_flags[slot] |=
                                    STYLE_DECLARATION_VALUES_MAY_PSEUDO_IMAGE;
                            }
                        }
                        if (has_pseudo_image_prop
                            && span_contains_text(
                                   value, value_length, "image-set(")) {
                            parsed->prescan_values_flags[slot] |=
                                STYLE_DECLARATION_VALUES_MAY_PSEUDO_IMAGE;
                        }
                    }
                    if (!parsed->has_container_units && value_length >= 4u
                        && (memchr(value, 'q', value_length) != NULL
                            || memchr(value, 'Q', value_length) != NULL)
                        && style_prescan_value_has_container_unit(
                               value, value_length)) {
                        parsed->has_container_units = true;
                    }
                }
            }
        }
        at = end + (end < declaration_length);
    }
}

static bool style_emit_prescanned_custom_rules(
    Stylesheet *sheet, const char *selector, size_t selector_length,
    const char *declarations, size_t declaration_length,
    unsigned specificity, unsigned order, PseudoElement pseudo,
    const StyleParsedRuleDeclarations *parsed)
{
    if (selector_has_direct_never_match_pseudo(selector, selector_length))
        return true;
    if (parsed->custom_overflow) {
        return collect_custom_rules(
            sheet, selector, selector_length, declarations, declaration_length,
            specificity, order, pseudo);
    }
    if (parsed->cached_custom_count == 0) return true;
    unsigned order_high = order <= (UINT_MAX >> 8)
        ? order << 8 : UINT_MAX - UINT8_MAX;
    for (uint8_t i = 0; i < parsed->cached_custom_count; i++) {
        const StylePrescannedRetainedDecl *entry = &parsed->cached_customs[i];
        unsigned packed_order = order_high | (unsigned) entry->declaration_order;
        if (entry->transition_kind >= 0
            && !add_transition_rule(
                   sheet, selector, selector_length,
                   (StyleTransitionKind) entry->transition_kind,
                   entry->value, entry->value_length, specificity,
                   packed_order, entry->important, pseudo)) {
            return false;
        }
        if (entry->is_custom) {
            const char *stored_name = entry->name;
            size_t stored_name_length = entry->name_length;
            char decoded[STYLE_CUSTOM_NAME_CAPACITY];
            if (entry->decoded_custom
                && style_decode_custom_name(entry->name, entry->name_length,
                                            decoded)) {
                stored_name = decoded;
                stored_name_length = strlen(decoded);
            }
            if (entry->sparse_index >= 0) {
                style_sparse_property_mark(sheet, entry->sparse_index);
            }
            if (!add_custom_rule(
                    sheet, selector, selector_length,
                    stored_name, stored_name_length,
                    entry->value, entry->value_length,
                    specificity, packed_order, entry->important, pseudo)) {
                return false;
            }
        }
    }
    return true;
}

static bool prepare_rule_declarations(
    StyleCssParseContext *context, const char *declarations,
    size_t declaration_length, StyleParsedRuleDeclarations *parsed)
{
    Stylesheet *sheet = context == NULL ? NULL : context->sheet;
    if (sheet == NULL || declarations == NULL || parsed == NULL) return false;
    if (parsed->prepared) return true;
    style_prescan_declaration_block(
        sheet, declarations, declaration_length, parsed);
    if (!parsed->force_eager) {
        if (parsed->has_container_units) {
            sheet->has_container_relative_units = true;
        }
        if (parsed->has_image_var) {
            sheet->image_declarations_use_variables = true;
        }
        if (!parsed->has_known[0] && !parsed->has_known[1]) {
            parsed->prepared = true;
            return true;
        }
        const char *trimmed = declarations;
        size_t trimmed_length = declaration_length;
        trim(&trimmed, &trimmed_length);
        if (trimmed_length == 0) {
            parsed->prepared = true;
            return true;
        }
        uint8_t image_source_slot =
            sheet->resolve_scratch->current_image_source_slot;
        char *shared_arena_text = NULL;
        for (int important = 0; important <= 1; important++) {
            if (!parsed->has_known[important]) continue;
            uint32_t declaration_index = 0;
            if (!add_lazy_declaration(
                    sheet, trimmed, trimmed_length, important != 0,
                    parsed->prescan_values_flags[important],
                    &shared_arena_text, &declaration_index)) {
                return false;
            }
            parsed->declaration_indices[important] = declaration_index;
            parsed->image_source_slots[important] = image_source_slot;
            parsed->has_rules[important] = true;
        }
        parsed->prepared = true;
        return true;
    }
    ComputedStyle values[2] = {{0}};
    uint64_t masks[2] = {0};
    uint64_t masks_high[2] = {0};
    uint64_t inherit_masks[2] = {0};
    uint64_t revert_rule_masks[2] = {0};
    uint64_t revert_rule_masks_high[2] = {0};
    if (!style_parse_declarations_split(
            sheet, declarations, declaration_length,
            &values[0], &masks[0], &masks_high[0], &inherit_masks[0],
            &values[1], &masks[1], &masks_high[1], &inherit_masks[1],
            &revert_rule_masks[0], &revert_rule_masks_high[0],
            &revert_rule_masks[1], &revert_rule_masks_high[1])) {
        return false;
    }
    StyleDeferredDeclarationAnalysis deferred = {0};
    declarations_analyze_deferred_resolution(
        declarations, declaration_length, &deferred);
    uint64_t important_concrete_mask = masks[1] | inherit_masks[1];
    uint64_t important_concrete_mask_high = masks_high[1];
    for (int important = 0; important <= 1; important++) {
        size_t slot = (size_t) important;
        if (deferred.container_relative[slot]) {
            sheet->has_container_relative_units = true;
        }
        bool font_fixup = context->discover_font_faces
            && deferred.font_family[slot] && !deferred.deferred[slot]
            && (masks[slot] & S_FONT_FAMILY) != 0
            && !font_family_is_web(values[slot].font_family);
        /* A later stylesheet can register this named face. Keep the bounded
           declaration program until that registry exists rather than freezing
           a fallback family at the first external-sheet checkpoint. */
        if (deferred.font_family[slot]
            && (masks[slot] & S_FONT_FAMILY) != 0
            && !font_family_is_web(values[slot].font_family)) {
            deferred.deferred[slot] = true;
            deferred.dynamic[slot] = true;
        }
        if (masks[slot] == 0 && masks_high[slot] == 0
            && !deferred.deferred[slot]
            && deferred.all_value[slot] == 0) continue;
        uint8_t image_source_slot =
            sheet->resolve_scratch->current_image_source_slot;
        if (deferred.deferred[slot]
            && !stylesheet_current_image_source_slot(
                   sheet, &image_source_slot)) return false;
        uint32_t declaration_index = 0;
        if (!add_declaration(
                sheet, &values[slot], masks[slot], masks_high[slot],
                inherit_masks[slot],
                deferred.deferred[slot] ? declarations : NULL,
                deferred.deferred[slot] ? declaration_length : 0,
                deferred.all_value[slot], font_fixup,
                &declaration_index)) return false;
        if (declaration_index >= sheet->declaration_count) return false;
        if (font_fixup
            && !style_css_record_font_fixup(
                   context, declarations, declaration_length, slot,
                   declaration_index)) return false;
        StyleDeclaration *stored = &sheet->declarations[declaration_index];
        if (deferred.font_relative[slot]) {
            stored->deferred_program_reserved |=
                STYLE_DEFERRED_FONT_RELATIVE;
        }
        if (deferred.non_font_relative[slot]) {
            stored->deferred_program_reserved |=
                STYLE_DEFERRED_NON_FONT_RELATIVE;
        }
        if (deferred.logical[slot]) {
            stored->deferred_program_reserved |= STYLE_DEFERRED_LOGICAL;
        }
        if (deferred.dynamic[slot]) {
            stored->deferred_program_reserved |= STYLE_DEFERRED_DYNAMIC;
        }
        if (deferred.deferred[slot]
            && !span_contains_text(declarations, declaration_length,
                                   "font-size")) {
            stored->deferred_program_reserved |= STYLE_DEFERRED_NO_FONT_SIZE;
        }
        if (deferred.ch_relative[slot]) {
            stored->deferred_program_reserved |= STYLE_DEFERRED_CH;
        }
        if (deferred.deferred_content[slot]) {
            stored->values_flags |= STYLE_DECLARATION_VALUES_DEFERRED_CONTENT;
        }
        if (deferred.deferred_image[slot]) {
            stored->values_flags |= STYLE_DECLARATION_VALUES_DEFERRED_IMAGE;
        }
        parsed->declaration_indices[important] = declaration_index;
        parsed->image_source_slots[important] = image_source_slot;
        parsed->has_rules[important] = true;
    }
    parsed->revert_rule_mask = revert_rule_masks[1]
        | (revert_rule_masks[0] & ~important_concrete_mask);
    parsed->revert_rule_mask_high = revert_rule_masks_high[1]
        | (revert_rule_masks_high[0]
           & ~important_concrete_mask_high);
    parsed->prepared = true;
    return true;
}

static bool style_selector_admission_contains(
    const char *selector, size_t length, const char *needle)
{
    size_t needle_length = strlen(needle);
    if (needle_length == 0 || needle_length > length) return false;
    for (size_t at = 0; at <= length - needle_length; at++) {
        /* All callers search for a pseudo-function beginning with ':'.
           Avoid locale case folding at every byte of every absent name. */
        if (selector[at] != ':') continue;
        size_t matched = 0;
        while (matched < needle_length
               && tolower((unsigned char) selector[at + matched])
                   == tolower((unsigned char) needle[matched])) matched++;
        if (matched == needle_length) return true;
    }
    return false;
}

static bool style_selector_admission_has_root_pseudo(
    const char *selector, size_t length)
{
    if (selector == NULL) return false;
    unsigned bracket_depth = 0;
    unsigned char quote = 0;
    bool escaped = false;
    for (size_t at = 0; at < length; at++) {
        unsigned char value = (unsigned char) selector[at];
        if (escaped) {
            escaped = false;
            continue;
        }
        if (value == '\\') {
            escaped = true;
            continue;
        }
        if (quote != 0) {
            if (value == quote) quote = 0;
            continue;
        }
        if (value == '\'' || value == '"') {
            quote = value;
            continue;
        }
        if (value == '[') {
            bracket_depth++;
            continue;
        }
        if (value == ']' && bracket_depth != 0) {
            bracket_depth--;
            continue;
        }
        if (bracket_depth != 0 || value != ':' || length - at < 5u) {
            continue;
        }
        static const char root[] = "root";
        size_t matched = 0;
        while (matched < sizeof(root) - 1u
               && tolower((unsigned char) selector[at + 1u + matched])
                    == root[matched]) matched++;
        if (matched != sizeof(root) - 1u) continue;
        size_t after = at + sizeof(root);
        if (after == length) return true;
        unsigned char next = (unsigned char) selector[after];
        if (!(next >= 0x80u || isalnum(next) || next == '_'
              || next == '-')) return true;
    }
    return false;
}

static size_t style_selector_admission_decode_token(
    const char *selector, size_t length, size_t *at,
    unsigned char *decoded, size_t capacity)
{
    size_t written = 0;
    while (*at < length && written < capacity) {
        unsigned char value = (unsigned char) selector[*at];
        if (value == '\\') {
            (*at)++;
            if (*at == length || selector[*at] == '\n'
                || selector[*at] == '\r') break;
            unsigned codepoint = 0;
            size_t digits = 0;
            while (*at < length && digits < 6
                   && isxdigit((unsigned char) selector[*at])) {
                unsigned char digit = (unsigned char) selector[(*at)++];
                codepoint = codepoint * 16u
                    + (isdigit(digit)
                        ? (unsigned) (digit - '0')
                        : (unsigned) (tolower(digit) - 'a' + 10));
                digits++;
            }
            if (digits == 0) {
                decoded[written++] = (unsigned char) selector[(*at)++];
                continue;
            }
            if (*at < length && isspace((unsigned char) selector[*at])) {
                (*at)++;
            }
            if (codepoint <= 0x7f && written < capacity) {
                decoded[written++] = (unsigned char) codepoint;
            } else if (codepoint <= 0x7ff && capacity - written >= 2u) {
                decoded[written++] = (unsigned char) (0xc0 | (codepoint >> 6));
                decoded[written++] = (unsigned char) (0x80 | (codepoint & 63));
            } else if (codepoint <= 0xffff && capacity - written >= 3u) {
                decoded[written++] = (unsigned char) (0xe0 | (codepoint >> 12));
                decoded[written++] = (unsigned char) (
                    0x80 | ((codepoint >> 6) & 63));
                decoded[written++] = (unsigned char) (0x80 | (codepoint & 63));
            } else if (codepoint <= 0x10ffff
                       && capacity - written >= 4u) {
                decoded[written++] = (unsigned char) (0xf0 | (codepoint >> 18));
                decoded[written++] = (unsigned char) (
                    0x80 | ((codepoint >> 12) & 63));
                decoded[written++] = (unsigned char) (
                    0x80 | ((codepoint >> 6) & 63));
                decoded[written++] = (unsigned char) (0x80 | (codepoint & 63));
            } else {
                return 0;
            }
            continue;
        }
        if (!(value >= 0x80 || isalnum(value)
              || value == '_' || value == '-')) break;
        decoded[written++] = value;
        (*at)++;
    }
    return written;
}

static uint32_t style_selector_admission_token_hash(
    unsigned char kind, const unsigned char *text, size_t length)
{
    return style_fnv1a(STYLE_FNV1A_SEED ^ kind, text, length, kind == 't');
}

static bool style_selector_admission_token_present(
    const uint32_t *bloom, size_t bloom_words, unsigned char kind,
    const unsigned char *text, size_t length)
{
    if (bloom == NULL || bloom_words == 0
        || text == NULL || length == 0) return false;
    size_t bits = bloom_words * 32u;
    uint32_t hash = style_selector_admission_token_hash(kind, text, length);
    uint32_t rotated = (hash << 13) | (hash >> 19);
    size_t first = (size_t) hash & (bits - 1u);
    size_t second = (size_t) (rotated ^ UINT32_C(0x9e3779b9))
        & (bits - 1u);
    return (bloom[first / 32u]
                & (UINT32_C(1) << (first & 31u))) != 0
        && (bloom[second / 32u]
                & (UINT32_C(1) << (second & 31u))) != 0;
}

static void style_selector_admission_bloom_set(
    uint32_t *bloom, size_t bloom_words, unsigned char kind,
    const unsigned char *text, size_t length)
{
    if (bloom == NULL || bloom_words == 0
        || text == NULL || length == 0) return;
    size_t bits = bloom_words * 32u;
    uint32_t hash = style_selector_admission_token_hash(kind, text, length);
    uint32_t rotated = (hash << 13) | (hash >> 19);
    size_t first = (size_t) hash & (bits - 1u);
    size_t second = (size_t) (rotated ^ UINT32_C(0x9e3779b9))
        & (bits - 1u);
    bloom[first / 32u] |= UINT32_C(1) << (first & 31u);
    bloom[second / 32u] |= UINT32_C(1) << (second & 31u);
}

static bool style_selector_admission_matches_document_tokens(
    const uint32_t *bloom, size_t bloom_words,
    uint32_t *dropped_bloom, size_t dropped_bloom_words,
    const char *selector, size_t length)
{
    if (selector == NULL || bloom == NULL || bloom_words == 0) return false;
    /* Root custom properties and document-wide defaults are dependencies of
       later retained rules, even though :root carries no class or ID token.
       Keep that small foundational selector rather than admitting universal
       reset lists wholesale. */
    if (style_selector_admission_has_root_pseudo(selector, length)) {
        return true;
    }
    /* Functional selector lists cannot use the ordinary all-tokens test:
       only one :is() arm need match, and a missing :not() token can still
       make the selector true. They can still be rejected safely when none
       of their class/ID tokens exists in the document. Any actual match of
       such a selector necessarily contributes at least one present token;
       tokenless functional selectors stay conservative below. This avoids
       modern utility bundles spending the entire relevant-rule allowance on
       absent :where() helpers near the start of a large sheet. */
    bool functional =
        style_selector_admission_contains(selector, length, ":not(")
        || style_selector_admission_contains(selector, length, ":is(")
        || style_selector_admission_contains(selector, length, ":where(")
        || style_selector_admission_contains(selector, length, ":has(");
    unsigned char decoded[STYLE_SELECTOR_CAPACITY];
    size_t checked = 0;
    size_t square = 0;
    char quote = 0;
    bool compound_start = true;
    bool has_attribute = false;
    for (size_t at = 0; at < length;) {
        unsigned char value = (unsigned char) selector[at];
        if (quote != 0) {
            if (value == '\\' && at + 1u < length) at += 2u;
            else {
                if (value == (unsigned char) quote) quote = 0;
                at++;
            }
            continue;
        }
        if (value == '\'' || value == '"') {
            quote = (char) value;
            at++;
            continue;
        }
        if (value == '[') {
            square++;
            has_attribute = true;
            compound_start = false;
            at++;
            continue;
        }
        if (value == ']' && square != 0) { square--; at++; continue; }
        if (square != 0) {
            at++;
            continue;
        }
        if (isspace(value) || value == '>' || value == '+' || value == '~') {
            compound_start = true;
            at++;
            continue;
        }
        unsigned char kind = 0;
        if (value == '.' || value == '#') {
            kind = value;
            compound_start = false;
            at++;
        } else if (compound_start
                   && (value == '\\' || value == '_' || value == '-'
                       || value >= 0x80 || isalpha(value))) {
            kind = 't';
            compound_start = false;
        } else {
            /* A pseudo, attribute, or universal selector consumes the type
               position in this compound. Pseudo-function internals remain
               under the conservative functional-selector rule above. */
            if (value == ':' || value == '*') compound_start = false;
            at++;
            continue;
        }
        size_t token_length = style_selector_admission_decode_token(
            selector, length, &at, decoded, sizeof(decoded));
        if (token_length == 0) continue;
        checked++;
        bool present = style_selector_admission_token_present(
            bloom, bloom_words, kind, decoded, token_length);
        if (functional) {
            if (present) return true;
            if (dropped_bloom != NULL && dropped_bloom_words != 0) {
                style_selector_admission_bloom_set(
                    dropped_bloom, dropped_bloom_words, kind,
                    decoded, token_length);
            }
        } else if (!present) {
            if (dropped_bloom != NULL && dropped_bloom_words != 0) {
                style_selector_admission_bloom_set(
                    dropped_bloom, dropped_bloom_words, kind,
                    decoded, token_length);
            }
            return false;
        }
    }
    /* Attribute names are absent from the document token bloom, so
       attribute-only selectors such as [hidden] must be admitted
       conservatively. */
    return functional ? checked == 0 || has_attribute
                      : checked != 0 || has_attribute;
}

static bool selector_to_rule(
    StyleCssParseContext *context, const char *selector, size_t length,
    const char *declarations, size_t declaration_length,
    StyleParsedRuleDeclarations *parsed)
{
    Stylesheet *sheet = context == NULL ? NULL : context->sheet;
    if (parsed == NULL) return false;
    trim(&selector, &length);
    if (length == 0) return true;
    if (sheet->source.rule_limit_end != 0) {
        size_t head_limit = sheet->source.rule_head_limit_end != 0
                            ? sheet->source.rule_head_limit_end
                            : sheet->source.rule_limit_end;
        size_t secondary_limit =
            sheet->source.rule_secondary_limit_end != 0
            ? sheet->source.rule_secondary_limit_end
            : sheet->source.rule_relevant_limit_end;
        bool in_tail = sheet->source.rule_tail_begin != NULL
            && selector >= sheet->source.rule_tail_begin
            && sheet->count < sheet->source.rule_limit_end;
        /* Head/tail rules are admitted regardless of token relevance. For
           the middle, a priority hit also makes the secondary scan redundant.
           Admission order and all three rule ceilings remain unchanged. */
        if (sheet->count >= head_limit && !in_tail) {
            bool priority = sheet->count < sheet->source.rule_relevant_limit_end
                && style_selector_admission_matches_document_tokens(
                    sheet->source.rule_priority_token_bloom,
                    sheet->source.rule_priority_token_bloom_words,
                    NULL, 0, selector, length);
            bool secondary_checked = !priority && sheet->count < secondary_limit;
            bool secondary = secondary_checked
                && style_selector_admission_matches_document_tokens(
                    sheet->source.rule_token_bloom,
                    sheet->source.rule_token_bloom_words,
                    sheet->source.rule_dropped_token_bloom,
                    sheet->source.rule_dropped_token_bloom_words,
                    selector, length);
            if (!priority && !secondary) {
                if (!secondary_checked) {
                    if (sheet->source.rule_dropped_token_bloom != NULL
                        && sheet->source.rule_dropped_token_bloom_words != 0) {
                        (void) style_selector_admission_matches_document_tokens(
                            sheet->source.rule_token_bloom,
                            sheet->source.rule_token_bloom_words,
                            sheet->source.rule_dropped_token_bloom,
                            sheet->source.rule_dropped_token_bloom_words,
                            selector, length);
                    }
                    if (sheet->source.rule_dropped_by_ceiling != NULL) {
                        *sheet->source.rule_dropped_by_ceiling = true;
                    }
                }
                sheet->large_source_rules_dropped = true;
                STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_selector_drops);
                return true;
            }
        }
    }
    PseudoElement pseudo = PSEUDO_NONE;
    if (length >= 13 && memcmp(selector + length - 13, "::placeholder", 13) == 0) {
        pseudo = PSEUDO_PLACEHOLDER;
        length -= 13;
        trim(&selector, &length);
    } else if (length >= 7 && memcmp(selector + length - 7, "::after", 7) == 0) {
        pseudo = PSEUDO_AFTER;
        length -= 7;
        trim(&selector, &length);
    } else if (length >= 8
               && memcmp(selector + length - 8, "::before", 8) == 0) {
        pseudo = PSEUDO_BEFORE;
        length -= 8;
        trim(&selector, &length);
    } else if (length >= 6
               && memcmp(selector + length - 6, ":after", 6) == 0) {
        /* CSS 2 permits the legacy single-colon spelling for these two
           pseudo-elements; current pages and the upstream CSS2 suite still
           rely on it. */
        pseudo = PSEUDO_AFTER;
        length -= 6;
        trim(&selector, &length);
    } else if (length >= 7
               && memcmp(selector + length - 7, ":before", 7) == 0) {
        pseudo = PSEUDO_BEFORE;
        length -= 7;
        trim(&selector, &length);
    }
    /* Only ::before and ::after generate boxes here. A selector that still
       names another pseudo-element (::-moz-focus-inner, ::marker, ...) can
       never match, yet each candidate element would still evaluate its
       attribute and class tests before the matcher reached the "::". */
    char pseudo_quote = 0;
    unsigned pseudo_brackets = 0, pseudo_parentheses = 0;
    for (size_t at = 0; at < length; at++) {
        char value = selector[at];
        if (value == '\\' && at + 1u < length) { at++; continue; }
        if (pseudo_quote != 0) {
            if (value == pseudo_quote) pseudo_quote = 0;
            continue;
        }
        if (value == '\'' || value == '"') { pseudo_quote = value; continue; }
        if (value == '[') { pseudo_brackets++; continue; }
        if (value == ']') {
            if (pseudo_brackets != 0) pseudo_brackets--;
            continue;
        }
        if (pseudo_brackets != 0) continue;
        if (value == '(') { pseudo_parentheses++; continue; }
        if (value == ')') {
            if (pseudo_parentheses != 0) pseudo_parentheses--;
            continue;
        }
        /* Functional selectors retain their own forgiving-list behavior;
           quoted attribute values and escaped colons are not syntax. */
        if (pseudo_parentheses == 0 && value == ':' && at + 1u < length
            && selector[at + 1u] == ':') {
            STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_selector_drops);
            return true;
        }
    }
    unsigned specificity = selector_specificity_depth(selector, length, 0);
    StyleRule base;
    memset(&base, 0, sizeof(base));
    base.pseudo = (uint8_t) pseudo;
    if (length >= STYLE_SELECTOR_TEXT_CAPACITY) {
        STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_selector_drops);
        return true;
    }
    base.selector_length = (uint16_t) length;
    base.origin = sheet->current_origin;
    base.layer = (uint16_t) sheet->current_layer;
    base.specificity = specificity;
    base.order = sheet->next_order++;
    style_prescan_declaration_block(
        sheet, declarations, declaration_length, parsed);
    if (!style_emit_prescanned_custom_rules(
            sheet, selector, length, declarations, declaration_length,
            specificity, base.order, pseudo, parsed)) return false;
    if (span_equal(selector, length, ":root")) {
        if (!style_collect_root_variables_fast(
                sheet, declarations, declaration_length)) return false;
    }
    if (!prepare_rule_declarations(
            context, declarations, declaration_length, parsed)) return false;
    for (int important = 0; important <= 1; important++) {
        if (!parsed->has_rules[important]) continue;
        if (base.selector == NULL) {
            base.selector = stylesheet_store_selector(
                sheet, selector, length);
            if (base.selector == NULL) return false;
            selector_assign_fast_key(&base, base.selector, length);
        }
        StyleRule rule = base;
        style_rule_set_container_query(
            &rule, sheet->current_container_query);
        rule.important = important != 0;
        rule.image_source_slot = parsed->image_source_slots[important];
        rule.declaration_index = parsed->declaration_indices[important];
        if (!add_rule(sheet, rule)) return false;
        if (rule.important) sheet->important_rule_count++;
    }
    if (base.selector != NULL
        && !add_revert_rule_mask(
            sheet, base.order, parsed->revert_rule_mask,
            parsed->revert_rule_mask_high)) {
        return false;
    }
    return true;
}

static size_t find_matching_brace(const char *css, size_t open, size_t length)
{
    int depth = 1;
    char quote = 0;
    for (size_t i = open + 1; i < length; i++) {
        if (quote != 0) {
            if (css[i] == '\\' && i + 1 < length) i++;
            else if (css[i] == quote) quote = 0;
            continue;
        }
        /* Escaped punctuation in generated selectors and declaration values
           is syntax-neutral.  Without this, content:\"\" opens a phantom
           quote and the matching-brace scan consumes the stylesheet suffix. */
        if (css[i] == '\\' && i + 1 < length) { i++; continue; }
        if (css[i] == '\'' || css[i] == '"') { quote = css[i]; continue; }
        if (css[i] == '/' && i + 1 < length && css[i + 1] == '*') {
            i += 2;
            while (i + 1 < length && !(css[i] == '*' && css[i + 1] == '/')) i++;
            i++;
            continue;
        }
        if (css[i] == '{') depth++;
        else if (css[i] == '}' && --depth == 0) return i;
    }
    return length;
}

static bool supports_variable_syntax(const char *text, size_t length)
{
    if (text == NULL || length == 0) return false;
    unsigned parentheses = 0;
    char quote = 0;
    bool found = false;
    for (size_t i = 0; i < length; i++) {
        unsigned char character = (unsigned char) text[i];
        if (quote != 0) {
            if (character == '\\' && i + 1 < length) i++;
            else if (character == (unsigned char) quote) quote = 0;
            continue;
        }
        if (character == '\'' || character == '"') {
            quote = (char) character;
            continue;
        }
        if (character == '/' && i + 1 < length && text[i + 1] == '*') {
            i += 2;
            while (i + 1 < length
                   && !(text[i] == '*' && text[i + 1] == '/')) i++;
            if (i + 1 >= length) return false;
            i++;
            continue;
        }
        if (character == ';' || character == '{' || character == '}') {
            return false;
        }
        bool identifier_before = i != 0
            && (isalnum((unsigned char) text[i - 1])
                || text[i - 1] == '-' || text[i - 1] == '_');
        if (!identifier_before && i + 4 <= length
            && strncasecmp(text + i, "var(", 4) == 0) {
            size_t name = i + 4;
            while (name < length
                   && isspace((unsigned char) text[name])) name++;
            if (name + 2 >= length || text[name] != '-'
                || text[name + 1] != '-') return false;
            size_t end = name + 2;
            while (end < length) {
                unsigned char part = (unsigned char) text[end];
                if (isalnum(part) || part == '-' || part == '_'
                    || part >= 0x80u) {
                    end++;
                } else if (part == '\\' && end + 1 < length) {
                    end += 2;
                } else {
                    break;
                }
            }
            if (end == name + 2) return false;
            while (end < length
                   && isspace((unsigned char) text[end])) end++;
            if (end >= length || (text[end] != ',' && text[end] != ')')) {
                return false;
            }
            found = true;
        }
        if (character == '(') {
            if (++parentheses > 16) return false;
        } else if (character == ')') {
            if (parentheses == 0) return false;
            parentheses--;
        }
    }
    return found && quote == 0 && parentheses == 0;
}

static bool supports_implemented_property(Stylesheet *sheet,
                                          const char *name,
                                          size_t name_length)
{
    if (name_length > 2 && name[0] == '-' && name[1] == '-') return true;
    if (retained_presentation_property(name, name_length) != NULL) {
        return true;
    }
    if (retained_layout_property(name, name_length) != NULL) return true;
    static const char *const probes[] = {
        "0", "1", "0px", "none", "auto", "normal", "block",
        "visible", "static", "row", "nowrap", "start", "stretch",
        "contain", "serif", "solid", "#000"
    };
    for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); i++) {
        char declaration[160];
        int written = snprintf(declaration, sizeof(declaration), "%.*s:%s",
                               (int) name_length, name, probes[i]);
        if (written < 0 || (size_t) written >= sizeof(declaration)) {
            return false;
        }
        size_t program_count = sheet->math_program_count;
        size_t instruction_count = sheet->math_instruction_count;
        ComputedStyle ignored = {0};
        uint64_t mask = 0, mask_high = 0;
        bool parsed = style_parse_declarations(
            sheet, declaration, (size_t) written, &ignored, &mask,
            &mask_high, NULL, false, -1, NULL, NULL);
        style_math_restore(sheet, program_count, instruction_count);
        if (parsed && (mask != 0 || mask_high != 0)) return true;
    }
    return false;
}

static bool supports_ascii_identifier_list(const char *value, size_t length)
{
    bool in_identifier = false;
    bool saw_identifier = false;
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char) value[i];
        if (isspace(c)) {
            in_identifier = false;
            continue;
        }
        if (!(isalnum(c) || c == '-' || c == '_') || (!in_identifier
            && isdigit(c))) return false;
        in_identifier = true;
        saw_identifier = true;
    }
    return saw_identifier;
}

static bool supports_positive_integer(const char *value, size_t length)
{
    if (length == 0 || length > 9) return false;
    unsigned result = 0;
    for (size_t i = 0; i < length; i++) {
        if (!isdigit((unsigned char) value[i])) return false;
        result = result * 10u + (unsigned) (value[i] - '0');
        if (result > 1000000u) return false;
    }
    return result != 0;
}

/* Keyword-only validators share the same bounded, exact match. */
static TILEFINCH_OUT_OF_LINE bool sparse_matches_keywords(
    const char *value, size_t length, const char *const *words, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (span_case_equal(value, length, words[i])) return true;
    }
    return false;
}

#define SPARSE_KEYWORDS(name, ...) \
    static bool sparse_supports_##name( \
        Stylesheet *sheet, const char *value, size_t length) \
    { \
        (void) sheet; \
        static const char *const words[] = { __VA_ARGS__ }; \
        return sparse_matches_keywords(value, length, words, \
                                       sizeof(words) / sizeof(words[0])); \
    }

/* @supports value checks for the sparse properties, one per validator
   named in STYLE_SPARSE_PROPERTIES. Each accepts exactly what the
   retained consumer of that property understands. */
static bool sparse_supports_clip_path(
    Stylesheet *sheet, const char *value, size_t length)
{
    (void) sheet;
    return span_case_equal(value, length, "none")
        || (length > 7 && value[length - 1] == ')'
            && (strncasecmp(value, "inset(", 6) == 0
                || strncasecmp(value, "circle(", 7) == 0));
}

SPARSE_KEYWORDS(user_select, "auto", "text", "none", "all")

SPARSE_KEYWORDS(touch_action, "auto", "none", "manipulation", "pan-x",
                "pan-y", "pan-x pan-y", "pan-y pan-x")

static bool sparse_supports_text_size_adjust(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    if (span_case_equal(value, value_length, "auto")
        || span_case_equal(value, value_length, "none")) return true;
    char text[32];
    if (value_length < 2 || value_length >= sizeof(text)) return false;
    memcpy(text, value, value_length);
    text[value_length] = '\0';
    char *end = NULL;
    double number = strtod(text, &end);
    return end != text && *end == '%' && end[1] == '\0'
        && isfinite(number) && number >= 0.0 && number <= 250.0;
}

SPARSE_KEYWORDS(resize, "none", "both", "horizontal", "vertical", "block",
                "inline")

SPARSE_KEYWORDS(text_wrap, "wrap", "auto", "balance", "pretty")

static bool sparse_supports_contain_intrinsic_size(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    size_t cursor = 0, start = 0, end = 0, lengths = 0;
    while (style_next_top_level_token(
               value, value_length, &cursor, &start, &end)) {
        if (span_case_equal(value + start, end - start, "auto")) {
            continue;
        }
        if (++lengths > 2
            || !retained_presentation_length(
                sheet, value + start, end - start, false)) {
            return false;
        }
    }
    return lengths == 1 || lengths == 2;
}

SPARSE_KEYWORDS(isolation, "auto", "isolate")

static bool sparse_supports_logical_radius(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return retained_presentation_length(sheet, value, value_length, false);
}

static bool sparse_supports_translate(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    if (span_case_equal(value, value_length, "none")) return true;
    size_t cursor = 0, start = 0, end = 0, count = 0;
    while (style_next_top_level_token(
               value, value_length, &cursor, &start, &end)) {
        if (++count > 2
            || !retained_presentation_length(
                   sheet, value + start, end - start, true)) return false;
    }
    return count == 1 || count == 2;
}

/* Exactly what the retained display list applies. */
static bool sparse_supports_scale(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    char text[STYLE_RETAINED_VALUE_CAPACITY];
    if (value_length == 0 || value_length >= sizeof(text)) return false;
    memcpy(text, value, value_length);
    text[value_length] = '\0';
    uint16_t scale = 0;
    return style_scale_value_q14(text, &scale);
}

static bool sparse_supports_rotate(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    char text[STYLE_RETAINED_VALUE_CAPACITY];
    if (value_length == 0 || value_length >= sizeof(text)) return false;
    memcpy(text, value, value_length);
    text[value_length] = '\0';
    uint8_t quadrants = 0;
    return style_rotate_value_quadrants(text, &quadrants);
}

static bool sparse_supports_cursor(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    static const char *const values[] = {
        "auto", "default", "none", "context-menu", "help", "pointer",
        "progress", "wait", "cell", "crosshair", "text",
        "vertical-text", "alias", "copy", "move", "no-drop",
        "not-allowed", "grab", "grabbing", "e-resize", "n-resize",
        "ne-resize", "nw-resize", "s-resize", "se-resize",
        "sw-resize", "w-resize", "ew-resize", "ns-resize",
        "nesw-resize", "nwse-resize", "col-resize", "row-resize",
        "all-scroll", "zoom-in", "zoom-out"
    };
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        if (span_case_equal(value, value_length, values[i])) return true;
    }
    return false;
}

SPARSE_KEYWORDS(scroll_behavior, "auto", "smooth")

SPARSE_KEYWORDS(scrollbar_width, "auto", "thin", "none")

static bool sparse_supports_scrollbar_color(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    if (span_case_equal(value, value_length, "auto")) return true;
    size_t split = 0;
    while (split < value_length
           && !isspace((unsigned char) value[split])) split++;
    while (split < value_length
           && isspace((unsigned char) value[split])) split++;
    if (split == 0 || split >= value_length) return false;
    uint32_t ignored_color = 0;
    uint8_t ignored_alpha = 0;
    return style_parse_color_with_alpha(
               sheet, value, split, &ignored_color, &ignored_alpha)
        && style_parse_color_with_alpha(
               sheet, value + split, value_length - split,
               &ignored_color, &ignored_alpha);
}

static bool sparse_overscroll_keyword(const char *value, size_t length)
{
    return span_case_equal(value, length, "auto")
        || span_case_equal(value, length, "contain")
        || span_case_equal(value, length, "none")
        || span_case_equal(value, length, "chain");
}

static bool sparse_supports_overscroll_behavior_axis(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    return sparse_overscroll_keyword(value, value_length);
}

/* The shorthand takes one or two keywords. */
static bool sparse_supports_overscroll_behavior(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    size_t split = 0;
    while (split < value_length
           && !isspace((unsigned char) value[split])) split++;
    size_t first_length = split;
    while (split < value_length
           && isspace((unsigned char) value[split])) split++;
    return sparse_overscroll_keyword(value, first_length)
        && (split >= value_length
            || sparse_overscroll_keyword(
                   value + split, value_length - split));
}

static bool sparse_supports_scroll_snap_type(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    size_t split = 0;
    while (split < value_length
           && !isspace((unsigned char) value[split])) split++;
    bool axis = span_case_equal(value, split, "none")
        || span_case_equal(value, split, "x")
        || span_case_equal(value, split, "y")
        || span_case_equal(value, split, "block")
        || span_case_equal(value, split, "inline")
        || span_case_equal(value, split, "both");
    while (split < value_length
           && isspace((unsigned char) value[split])) split++;
    return axis && (split == value_length
        || span_case_equal(value + split, value_length - split,
                           "mandatory")
        || span_case_equal(value + split, value_length - split,
                           "proximity"));
}

static bool sparse_snap_alignment(const char *value, size_t length)
{
    return span_case_equal(value, length, "none")
        || span_case_equal(value, length, "start")
        || span_case_equal(value, length, "end")
        || span_case_equal(value, length, "center");
}

static bool sparse_supports_scroll_snap_align(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    size_t split = 0;
    while (split < value_length
           && !isspace((unsigned char) value[split])) split++;
    bool first = sparse_snap_alignment(value, split);
    while (split < value_length
           && isspace((unsigned char) value[split])) split++;
    return first && (split == value_length
        || sparse_snap_alignment(value + split, value_length - split));
}

SPARSE_KEYWORDS(scroll_snap_stop, "normal", "always")

/* One to four lengths; scroll-padding also takes `auto`, scroll-margin
   also takes negative lengths. */
static bool sparse_scroll_box_lengths(
    Stylesheet *sheet, const char *value, size_t value_length,
    bool padding)
{
    size_t cursor = 0, start = 0, end = 0, count = 0;
    while (style_next_top_level_token(
               value, value_length, &cursor, &start, &end)) {
        if (++count > 4
            || (!(padding
                  && span_case_equal(value + start, end - start, "auto"))
                && !retained_presentation_length(
                    sheet, value + start, end - start, !padding))) {
            return false;
        }
    }
    return count != 0;
}

static bool sparse_supports_scroll_padding(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return sparse_scroll_box_lengths(sheet, value, value_length, true);
}

static bool sparse_supports_scroll_margin(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return sparse_scroll_box_lengths(sheet, value, value_length, false);
}

static bool sparse_supports_scroll_padding_side(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return span_case_equal(value, value_length, "auto")
        || retained_presentation_length(
            sheet, value, value_length, false);
}

static bool sparse_supports_scroll_margin_side(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return retained_presentation_length(sheet, value, value_length, true);
}

static bool sparse_container_type_keyword(const char *value, size_t length)
{
    return span_case_equal(value, length, "normal")
        || span_case_equal(value, length, "size")
        || span_case_equal(value, length, "inline-size");
}

static bool sparse_supports_container_type(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    return sparse_container_type_keyword(value, value_length);
}

static bool sparse_supports_container_name(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    return span_case_equal(value, value_length, "none")
        || supports_ascii_identifier_list(value, value_length);
}

static bool sparse_supports_container(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    if (span_case_equal(value, value_length, "none")) return true;
    const char *slash = memchr(value, '/', value_length);
    /* Without a slash the token is a container name, even when it is
       spelled `inline-size`; the type remains its initial `normal`. */
    if (slash == NULL) {
        return supports_ascii_identifier_list(value, value_length);
    }
    const char *container_name = value;
    size_t container_name_length = (size_t) (slash - value);
    const char *container_type = slash + 1;
    size_t container_type_length =
        value_length - container_name_length - 1u;
    trim(&container_name, &container_name_length);
    trim(&container_type, &container_type_length);
    return supports_ascii_identifier_list(
               container_name, container_name_length)
        && sparse_container_type_keyword(
               container_type, container_type_length);
}

static bool sparse_supports_column_count(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    return span_case_equal(value, value_length, "auto")
        || supports_positive_integer(value, value_length);
}

static bool sparse_supports_column_width(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return span_case_equal(value, value_length, "auto")
        || retained_presentation_length(
            sheet, value, value_length, false);
}

static bool sparse_supports_column_gap(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return span_case_equal(value, value_length, "normal")
        || retained_presentation_length(
            sheet, value, value_length, false);
}

/* A count, a width, or one of each in either order. */
static bool sparse_supports_columns(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    size_t separator = 0;
    while (separator < value_length
           && !isspace((unsigned char) value[separator])) separator++;
    const char *first = value;
    size_t first_length = separator;
    while (separator < value_length
           && isspace((unsigned char) value[separator])) separator++;
    if (separator == value_length) {
        return span_case_equal(first, first_length, "auto")
            || supports_positive_integer(first, first_length)
            || retained_presentation_length(
                sheet, first, first_length, false);
    }
    const char *second = value + separator;
    size_t second_length = value_length - separator;
    return (sparse_supports_column_count(sheet, first, first_length)
            && sparse_supports_column_width(sheet, second, second_length))
        || (sparse_supports_column_count(sheet, second, second_length)
            && sparse_supports_column_width(sheet, first, first_length));
}

/* The values below are those the modern resolver
   (style_apply_modern_properties) acts on, or accepts and resolves to a
   stable flat equivalent. */
SPARSE_KEYWORDS(hyphens, "none", "manual", "auto")

SPARSE_KEYWORDS(font_kerning, "auto", "normal", "none")

SPARSE_KEYWORDS(text_rendering, "auto", "optimizeSpeed", "optimizeLegibility",
                "geometricPrecision")

static bool sparse_supports_tab_size(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    if (value_length == 0 || value_length > 6) return false;
    for (size_t i = 0; i < value_length; i++)
        if (!isdigit((unsigned char) value[i])) return false;
    return true;
}

SPARSE_KEYWORDS(mix_blend_mode, "normal", "multiply", "screen", "darken")

static bool sparse_supports_backdrop_filter(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    if (span_case_equal(value, value_length, "none")) return true;
    if (value_length < 7 || strncasecmp(value, "blur(", 5) != 0
        || value[value_length - 1] != ')') return false;
    return retained_presentation_length(
        sheet, value + 5, value_length - 6, false);
}

SPARSE_KEYWORDS(backface_visibility, "visible", "hidden")

SPARSE_KEYWORDS(transform_style, "flat", "preserve-3d")

static bool sparse_supports_color_scheme(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    size_t cursor = 0, start = 0, end = 0, count = 0;
    while (style_next_top_level_token(
               value, value_length, &cursor, &start, &end)) {
        const char *word = value + start;
        size_t word_length = end - start;
        if (!span_case_equal(word, word_length, "normal")
            && !span_case_equal(word, word_length, "light")
            && !span_case_equal(word, word_length, "dark")
            && !span_case_equal(word, word_length, "only")) return false;
        count++;
    }
    return count != 0;
}

static bool sparse_supports_border_image_source(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    if (span_case_equal(value, value_length, "none")) return true;
    StyleGradient gradient = {0};
    size_t gradient_length = value_length;
    unsigned nesting = 0;
    for (size_t at = 0; at < value_length; at++) {
        if (value[at] == '(') nesting++;
        else if (value[at] == ')' && nesting != 0 && --nesting == 0) {
            gradient_length = at + 1u;
            break;
        }
    }
    return style_parse_gradient(sheet, value, gradient_length, &gradient)
        && gradient.stop_count != 0;
}

/* Retained for getComputedStyle; the flat border approximation takes its
   geometry from the ordinary border properties. */
static bool sparse_supports_border_image_geometry(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    (void) value;
    return value_length != 0;
}

SPARSE_KEYWORDS(break_inside, "auto", "avoid", "avoid-page", "avoid-column")

#undef SPARSE_KEYWORDS

typedef bool (*StyleSparseSupports)(
    Stylesheet *sheet, const char *value, size_t value_length);

static const StyleSparseSupports style_sparse_supports[] = {
#define STYLE_SPARSE_SUPPORTS(name, alias, modern, typography, presence, \
                              validator) \
    sparse_supports_##validator,
    STYLE_SPARSE_PROPERTIES(STYLE_SPARSE_SUPPORTS)
#undef STYLE_SPARSE_SUPPORTS
};

/* `property` is a STYLE_SPARSE_PROPERTIES row index. */
static bool supports_retained_layout_value(
    Stylesheet *sheet, size_t property,
    const char *value, size_t value_length)
{
    if (span_case_equal(value, value_length, "inherit")
        || span_case_equal(value, value_length, "initial")
        || span_case_equal(value, value_length, "unset")
        || span_case_equal(value, value_length, "revert")
        || span_case_equal(value, value_length, "revert-layer")) {
        return true;
    }
    return property < sizeof(style_sparse_supports)
                          / sizeof(style_sparse_supports[0])
        && style_sparse_supports[property](sheet, value, value_length);
}

static bool supports_word_at(const char *text, size_t length, size_t at,
                             const char *word)
{
    size_t word_length = strlen(word);
    if (at + word_length > length) return false;
    for (size_t i = 0; i < word_length; i++) {
        if (tolower((unsigned char) text[at + i])
            != tolower((unsigned char) word[i])) return false;
    }
    return true;
}

static bool supports_selector_pseudo(const char *name, size_t length)
{
    static const char *const supported[] = {
        "active", "any-link", "checked", "defined", "disabled", "empty",
        "enabled", "first-child", "first-of-type", "focus",
        "focus-visible", "focus-within", "fullscreen", "has", "hover", "is", "lang",
        "last-child", "last-of-type", "link", "modal", "not", "nth-child",
        "nth-last-child", "nth-last-of-type", "nth-of-type", "only-child",
        "only-of-type", "open", "optional", "popover-open", "required",
        "root", "visited", "where", "-moz-any", "-webkit-any", "host",
        "before", "after", "placeholder", "marker"
    };
    for (size_t i = 0; i < sizeof(supported) / sizeof(supported[0]); i++) {
        if (strlen(supported[i]) == length
            && strncasecmp(name, supported[i], length) == 0) return true;
    }
    return false;
}

static bool supports_selector_syntax(const char *text, size_t length)
{
    trim(&text, &length);
    if (length == 0 || length >= STYLE_SELECTOR_TEXT_CAPACITY) return false;
    unsigned round = 0, square = 0;
    char quote = 0;
    bool token = false;
    for (size_t i = 0; i < length; i++) {
        unsigned char character = (unsigned char) text[i];
        if (quote != 0) {
            if (character == '\\' && i + 1 < length) i++;
            else if (character == (unsigned char) quote) quote = 0;
            continue;
        }
        if (character == '\'' || character == '"') {
            quote = (char) character;
        } else if (character == '[') {
            if (++square > 8) return false;
            token = true;
        } else if (character == ']') {
            if (square == 0) return false;
            square--;
        } else if (character == '(') {
            if (++round > 8) return false;
        } else if (character == ')') {
            if (round == 0) return false;
            round--;
        } else if (character == '{' || character == '}' || character == ';'
                   || character == '@') {
            return false;
        } else if (character == ':') {
            size_t name = i + 1;
            if (name < length && text[name] == ':') name++;
            size_t end = name;
            while (end < length
                   && (isalnum((unsigned char) text[end])
                       || text[end] == '-' || text[end] == '_')) end++;
            if (end == name
                || !supports_selector_pseudo(
                       text + name, end - name)) return false;
            i = end - 1;
            token = true;
        } else if (!isspace(character) && character != ','
                   && character != '>' && character != '+'
                   && character != '~' && character != '&') {
            token = true;
        }
    }
    return token && quote == 0 && round == 0 && square == 0;
}

static bool supports_matches_depth(Stylesheet *sheet, const char *text,
                                   size_t length, unsigned depth)
{
    trim(&text, &length);
    if (depth >= 8 || length == 0) return false;
    if (length > 3 && supports_word_at(text, length, 0, "not")
        && isspace((unsigned char) text[3])) {
        return !supports_matches_depth(sheet, text + 4, length - 4,
                                       depth + 1);
    }
    if (text[0] == '(' && text[length - 1] == ')') {
        int nesting = 0;
        bool encloses_all = true;
        char quote = 0;
        for (size_t i = 0; i < length; i++) {
            if (quote != 0) {
                if (text[i] == '\\' && i + 1 < length) i++;
                else if (text[i] == quote) quote = 0;
                continue;
            }
            if (text[i] == '\'' || text[i] == '"') {
                quote = text[i];
            } else if (text[i] == '(') {
                nesting++;
            } else if (text[i] == ')' && --nesting == 0
                       && i + 1 < length) {
                encloses_all = false;
                break;
            }
        }
        if (encloses_all && quote == 0 && nesting == 0) {
            return supports_matches_depth(sheet, text + 1, length - 2,
                                           depth + 1);
        }
    }
    int nesting = 0, square = 0;
    char quote = 0;
    size_t operator_at = SIZE_MAX;
    size_t operator_length = 0;
    unsigned operator_kind = 0;
    for (size_t i = 0; i < length; i++) {
        if (quote != 0) {
            if (text[i] == '\\' && i + 1 < length) i++;
            else if (text[i] == quote) quote = 0;
            continue;
        }
        if (text[i] == '\'' || text[i] == '"') {
            quote = text[i];
        } else if (text[i] == '(') {
            nesting++;
        } else if (text[i] == ')') {
            if (nesting == 0) return false;
            nesting--;
        } else if (text[i] == '[') {
            square++;
        } else if (text[i] == ']') {
            if (square == 0) return false;
            square--;
        }
        if (nesting != 0 || square != 0 || !isspace((unsigned char) text[i])) {
            continue;
        }
        size_t word = i;
        while (word < length && isspace((unsigned char) text[word])) word++;
        unsigned kind = supports_word_at(text, length, word, "or")
                        && word + 2 < length
                        && isspace((unsigned char) text[word + 2])
            ? 1u
            : (supports_word_at(text, length, word, "and")
               && word + 3 < length
               && isspace((unsigned char) text[word + 3])
                   ? 2u : 0u);
        if (kind == 0) continue;
        if (operator_kind != 0 && operator_kind != kind) return false;
        operator_kind = kind;
        if (operator_at == SIZE_MAX) {
            operator_at = i;
            operator_length = (word - i) + (kind == 1 ? 2u : 3u);
        }
    }
    if (quote != 0 || nesting != 0 || square != 0) return false;
    if (operator_at != SIZE_MAX) {
        size_t right = operator_at + operator_length;
        while (right < length
               && isspace((unsigned char) text[right])) right++;
        bool left_result = supports_matches_depth(
            sheet, text, operator_at, depth + 1);
        bool right_result = supports_matches_depth(
            sheet, text + right, length - right, depth + 1);
        return operator_kind == 1
            ? left_result || right_result
            : left_result && right_result;
    }
    if (length > 10 && supports_word_at(text, length, 0, "selector")
        && text[8] == '(' && text[length - 1] == ')') {
        return supports_selector_syntax(text + 9, length - 10);
    }
    const char *colon = memchr(text, ':', length);
    if (colon == NULL) return false;
    const char *name = text;
    size_t name_length = (size_t) (colon - text);
    const char *value = colon + 1;
    size_t value_length = length - name_length - 1;
    trim(&name, &name_length);
    trim(&value, &value_length);
    char normalized_name[96];
    if (name_length == 0 || name_length >= sizeof(normalized_name)) {
        return false;
    }
    for (size_t i = 0; i < name_length; i++) {
        normalized_name[i] =
            (char) tolower((unsigned char) name[i]);
    }
    normalized_name[name_length] = '\0';
    name = normalized_name;
    if (span_case_equal(name, name_length, "font-variation-settings")) {
        return span_case_equal(value, value_length, "normal");
    }
    if (span_case_equal(value, value_length, "revert-rule")) {
        return supports_implemented_property(sheet, name, name_length);
    }
    if (retained_presentation_property(name, name_length) != NULL) {
        return retained_presentation_value_supported(
            sheet, name, name_length, value, value_length);
    }
    int sparse = style_sparse_property_index(name, name_length);
    if (sparse >= 0) {
        /* A var() value is valid at parse time for any property. */
        return supports_variable_syntax(value, value_length)
            || supports_retained_layout_value(
                sheet, (size_t) sparse, value, value_length);
    }
    if (supports_variable_syntax(value, value_length)) {
        return supports_implemented_property(sheet, name, name_length);
    }
    if (span_equal(name, name_length, "display")) {
        char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
        if (!style_resolve_value(sheet, value, value_length, resolved,
                           sizeof(resolved), 0)) return false;
        static const char *supported[] = {
            "none", "inline", "inline-block", "block", "contents",
            "flow-root", "list-item", "flex", "inline-flex", "grid",
            "inline-grid", "table", "table-row", "table-cell",
            "table-row-group", "table-header-group", "table-footer-group",
            "table-column", "table-column-group", "table-caption"
        };
        for (size_t i = 0; i < sizeof(supported) / sizeof(supported[0]); i++) {
            if (strcmp(resolved, supported[i]) == 0) return true;
        }
        return false;
    }
    char declaration[320];
    int written = snprintf(declaration, sizeof(declaration), "%.*s:%.*s",
                           (int) name_length, name, (int) value_length, value);
    if (written < 0 || (size_t) written >= sizeof(declaration)) return false;
    ComputedStyle ignored = {0};
    uint64_t mask = 0;
    uint64_t mask_high = 0;
    size_t program_count = sheet->math_program_count;
    size_t instruction_count = sheet->math_instruction_count;
    bool parsed = style_parse_declarations(
        sheet, declaration, (size_t) written, &ignored, &mask, &mask_high,
        NULL, false, -1, NULL, NULL);
    /* Capability and diagnostic probes are observational.  Retaining their
       packed programs can starve the fixed pool before a matching rule is
       ever resolved. */
    style_math_restore(sheet, program_count, instruction_count);
    return parsed && (mask != 0 || mask_high != 0);
}

static bool supports_matches(Stylesheet *sheet, const char *text,
                             size_t length)
{
    return supports_matches_depth(sheet, text, length, 0);
}

bool stylesheet_supports_matches(Stylesheet *sheet, const char *query,
                                 size_t query_length)
{
    return sheet != NULL && query != NULL
           && supports_matches(sheet, query, query_length);
}

#ifndef TILEFINCH_NO_TRACE
static void diagnostic_record_rejected_property(Stylesheet *sheet,
                                                 const char *name,
                                                 size_t name_length)
{
    if (sheet == NULL || name == NULL || name_length == 0) return;
    size_t retained = name_length;
    if (retained >= STYLE_DIAGNOSTIC_PROPERTY_NAME_CAPACITY) {
        retained = STYLE_DIAGNOSTIC_PROPERTY_NAME_CAPACITY - 1;
    }
    for (size_t i = 0; i < sheet->diagnostic_rejected_property_count; i++) {
        StyleDiagnosticProperty *entry =
            &sheet->diagnostic_rejected_properties[i];
        if (strlen(entry->name) == retained
            && memcmp(entry->name, name, retained) == 0) {
            if (entry->count != UINT32_MAX) entry->count++;
            return;
        }
    }
    if (sheet->diagnostic_rejected_property_count
        >= STYLE_DIAGNOSTIC_PROPERTY_CAPACITY) return;
    StyleDiagnosticProperty *entry =
        &sheet->diagnostic_rejected_properties[
            sheet->diagnostic_rejected_property_count++];
    memcpy(entry->name, name, retained);
    entry->name[retained] = '\0';
    entry->count = 1;
}

static void diagnose_declarations(Stylesheet *sheet, const char *text,
                                  size_t length)
{
    if (sheet == NULL || text == NULL) return;
    for (size_t at = 0; at < length;) {
        at = skip_css_space_and_comments(text, length, at);
        if (at >= length) break;
        size_t end = find_declaration_end(text, length, at);
        size_t colon = at;
        while (colon < end && text[colon] != ':') colon++;
        if (colon < end) {
            const char *name = text + at;
            size_t name_length = colon - at;
            const char *value = text + colon + 1;
            size_t value_length = end - colon - 1;
            trim(&name, &name_length);
            trim(&value, &value_length);
            if (name_length > 2 && name[0] == '-' && name[1] == '-') {
                at = end + (end < length);
                continue;
            }
            STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_declarations);
            if (declaration_is_important(value, value_length)) {
                value_length = declaration_value_length(value, value_length);
                trim(&value, &value_length);
            }
            if (span_contains_text(value, value_length, "var(")) {
                STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_deferred_declarations);
                at = end + (end < length);
                continue;
            }
            char condition[320];
            int written = snprintf(condition, sizeof(condition), "%.*s:%.*s",
                                   (int) name_length, name,
                                   (int) value_length, value);
            bool supported = written >= 0
                             && (size_t) written < sizeof(condition)
                             && supports_matches_depth(
                                    sheet, condition, (size_t) written, 0);
            if (supported) {
                STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_supported_declarations);
            } else {
                STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_rejected_declarations);
                diagnostic_record_rejected_property(
                    sheet, name, name_length);
            }
        }
        at = end + (end < length);
    }
}
#else
static void diagnose_declarations(Stylesheet *sheet, const char *text,
                                  size_t length)
{
    (void) sheet;
    (void) text;
    (void) length;
}
#endif

static unsigned register_layer(Stylesheet *sheet, const char *name,
                               size_t name_length)
{
    trim(&name, &name_length);
    _Static_assert(STYLE_LAYER_CAPACITY < UINT8_MAX,
                   "layer IDs must fit in the packed cascade key");
    unsigned parent = sheet->current_layer == UINT_MAX
        ? UINT8_MAX : (sheet->current_layer & UINT8_MAX);
    if (name_length == 0) {
        if (sheet->layer_count >= STYLE_LAYER_CAPACITY) {
            return STYLE_LAYER_CAPACITY - 1;
        }
        size_t anonymous = sheet->layer_count++;
        sheet->layer_parents[anonymous] = (uint8_t) parent;
        return (unsigned) anonymous;
    }

    /* A layer's durable identity is its qualified path.  Register every
       path component so nested order can be flattened according to the
       cascade spec without adding a heap-backed layer tree. */
    char qualified[STYLE_LAYER_NAME_CAPACITY];
    size_t qualified_length = 0;
    if (parent != UINT8_MAX && parent < sheet->layer_count) {
        qualified_length = strlen(sheet->layer_names[parent]);
        if (qualified_length != 0
            && qualified_length + 1 < sizeof(qualified)) {
            memcpy(qualified, sheet->layer_names[parent], qualified_length);
            qualified[qualified_length++] = '.';
        }
    }
    unsigned result = parent;
    for (size_t at = 0; at < name_length;) {
        while (at < name_length
               && isspace((unsigned char) name[at])) at++;
        size_t end = at;
        while (end < name_length && name[end] != '.') end++;
        size_t component_end = end;
        while (component_end > at
               && isspace((unsigned char) name[component_end - 1])) {
            component_end--;
        }
        size_t component_length = component_end - at;
        if (component_length == 0
            || qualified_length + component_length
                   >= sizeof(qualified)) {
            return result == UINT8_MAX ? STYLE_LAYER_CAPACITY - 1 : result;
        }
        memcpy(qualified + qualified_length, name + at, component_length);
        qualified_length += component_length;
        qualified[qualified_length] = '\0';

        size_t found = sheet->layer_count;
        for (size_t i = 0; i < sheet->layer_count; i++) {
            if (strlen(sheet->layer_names[i]) == qualified_length
                && memcmp(sheet->layer_names[i], qualified,
                          qualified_length) == 0) {
                found = i;
                break;
            }
        }
        if (found == sheet->layer_count) {
            if (sheet->layer_count >= STYLE_LAYER_CAPACITY) {
                return result == UINT8_MAX
                    ? STYLE_LAYER_CAPACITY - 1 : result;
            }
            found = sheet->layer_count++;
            memcpy(sheet->layer_names[found], qualified,
                   qualified_length + 1u);
            sheet->layer_parents[found] = (uint8_t) result;
        }
        result = (unsigned) found;
        if (end < name_length) {
            if (qualified_length + 1 >= sizeof(qualified)) return result;
            qualified[qualified_length++] = '.';
            at = end + 1;
        } else {
            at = end;
        }
    }
    return result;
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
    selector_assign_fast_key(&rule, text, length);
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

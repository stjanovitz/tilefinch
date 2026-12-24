/* Stylesheet rule construction: selector specificity, declaration
   prescanning and storage, the declaration index, selector
   admission, style_selector_to_rule, custom and transition rules,
   the focus and :has() rule indexes, the sparse property table
   and deferred resolution. Part of the style_sheet owner
   (src/style_sheet/style_sheet_private.h). */

#include "style_sheet_private.h"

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
    style_selector_assign_fast_key(&metadata, selector, length);
    size_t suffix = length - metadata.fast_key_offset - metadata.fast_key_length;
    *key_length = 0;
    if (!metadata.has_fast_key || suffix >= UINT8_MAX) return UINT8_MAX;
    *key_length = metadata.fast_key_length;
    return (uint8_t) suffix;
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

bool style_declarations_equal(const Stylesheet *sheet,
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

uint32_t style_stored_declaration_hash(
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
void style_declaration_values_compact(Stylesheet *sheet)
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
        || (values->mask_image != NULL && values->mask_image[0] != '\0')
        || values->generated_image) {
        flags |= STYLE_DECLARATION_VALUES_HAS_IMAGE_URL;
    }
    return flags;
}

/* Replaces a stored declaration's values (a post-parse font fixup). The
   previous encoding stays in the pool until the sheet is compacted. */
bool style_declaration_values_replace(Stylesheet *sheet,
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

bool style_declaration_index_insert(Stylesheet *sheet,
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

bool style_declaration_index_prepare(Stylesheet *sheet,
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
    if (deferred_copy != NULL
        && (!sheet->image_declarations_use_variables
            || !sheet->image_variable_overflow)) {
        if (style_block_image_uses_variable(
                sheet, deferred_copy, deferred_length)) {
            sheet->image_declarations_use_variables = true;
        }
    }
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

static bool focus_rule_may_box_shadow(const Stylesheet *sheet,
                                      const StyleRule *rule)
{
    if (rule->pseudo != PSEUDO_NONE) return false;
    const StyleDeclaration *declaration = stylesheet_rule_declaration(sheet, rule);
    if (declaration == NULL) return false;
    if (style_declaration_is_lazy(declaration)) {
        return (declaration->values_flags & STYLE_DECLARATION_VALUES_PRESCANNED) == 0
            || (declaration->values_flags & STYLE_DECLARATION_VALUES_MAY_BOX_SHADOW) != 0;
    }
    if (style_deferred_focus_shadow(sheet, declaration, false)) return true;
    if ((declaration->mask_high & S2_BOX_SHADOW) == 0) return false;
    ComputedStyle values;
    stylesheet_declaration_values(sheet, declaration, &values);
    return stylesheet_box_shadow(sheet, &values, 0) != NULL;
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
        sheet->focus_shadow_rule_count = 0;
        sheet->focus_rule_index_ready = true;
        return true;
    }
    uint32_t *indices = budget_realloc(
        sheet->budget, sheet->focus_rule_indices, count * sizeof(*indices));
    if (indices == NULL) return false;
    sheet->focus_rule_indices = indices;
    size_t shadow_at = 0;
    size_t tail_at = count;
    for (size_t i = 0; i < sheet->count; i++) {
        const StyleRule *rule = &sheet->rules[i];
        if (!style_selector_reads_focus(rule->selector)) continue;
        if (focus_rule_may_box_shadow(sheet, rule)) {
            sheet->focus_rule_indices[shadow_at++] = (uint32_t) i;
        } else {
            sheet->focus_rule_indices[--tail_at] = (uint32_t) i;
        }
    }
    sheet->focus_rule_count = count;
    sheet->focus_shadow_rule_count = shadow_at;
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

/* Stores one retained declaration as it is given (add_custom_rule is the
   way in for a declaration as it was written). */
static bool add_retained_rule(Stylesheet *sheet, const char *selector,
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
            : value_length >= style_retained_value_capacity(name, name_length)
              || (value_length >= STYLE_RETAINED_VALUE_CAPACITY
                  && !stylesheet_admit_custom_value(sheet, value_length)))) {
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

static bool add_custom_rule(Stylesheet *sheet, const char *selector,
                            size_t selector_length, const char *name,
                            size_t name_length, const char *value,
                            size_t value_length, unsigned specificity,
                            unsigned order, bool important,
                            PseudoElement pseudo)
{
    /* The position-try shorthand is retained under each of its longhands,
       which takes its own part when read (style_position_try_part). The
       value is marked as the shorthand's: with var() in it, only where it
       was declared says how the substituted text is to be read. */
    if (name_length == 12u && memcmp(name, "position-try", 12u) == 0) {
        char marked[STYLE_RETAINED_VALUE_CAPACITY];
        if (value_length + 1u >= sizeof(marked)) {
            STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_custom_property_drops);
            return true;
        }
        marked[0] = STYLE_POSITION_TRY_SHORTHAND_MARK;
        memcpy(marked + 1, value, value_length);
        return add_retained_rule(sheet, selector, selector_length,
                                 "position-try-order", 18u, marked,
                                 value_length + 1u, specificity, order,
                                 important, pseudo)
            && add_retained_rule(sheet, selector, selector_length,
                                 "position-try-fallbacks", 22u, marked,
                                 value_length + 1u, specificity, order,
                                 important, pseudo);
    }
    /* Only the shorthand's value carries the mark. A longhand written with
       that byte first is no value of the longhand whatever its var()
       gives, so it is dropped here and cannot be read as a shorthand. */
    if (value_length != 0 && value[0] == STYLE_POSITION_TRY_SHORTHAND_MARK
        && style_position_try_longhand(name, name_length) != 0) {
        STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_custom_property_drops);
        return true;
    }
    char shortened[STYLE_CUSTOM_VALUE_CAPACITY];
    if (value_length >= STYLE_IMAGE_SHORTEN_LENGTH && name_length > 2
        && name[0] == '-' && name[1] == '-')
        (void) style_shorten_image_urls(sheet, &value, &value_length,
                                        shortened, sizeof(shortened));
    return add_retained_rule(sheet, selector, selector_length, name,
                             name_length, value, value_length, specificity,
                             order, important, pseudo);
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

const StyleSparseProperty style_sparse_properties[] = {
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
int style_sparse_property_index(const char *name, size_t name_length)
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
        if (property->alias != NULL && property->alias[0] != '-'
            && (unsigned char) property->alias[0] == first_lower
            && span_case_equal(name, name_length, property->alias))
            return (int) i;
    }
    return -1;
}

/* The other name a style attribute may set a standard sparse property
   under: its vendor alias, the position-try shorthand of its longhands,
   or NULL. */
const char *style_sparse_property_alias(const char *name,
                                               size_t name_length)
{
    if (style_position_try_longhand(name, name_length) != 0)
        return "position-try";
    int index = name_length > 0 && name[0] != '-'
        ? style_sparse_property_index(name, name_length) : -1;
    return index < 0 ? NULL : style_sparse_properties[index].alias;
}

/* The STYLE_SPARSE_PROPERTIES row of an anchor-positioning property (an
   anchor-* or position-* name), or -1. */
int style_sparse_anchor_row(const char *name, size_t name_length)
{
    if (name == NULL || name_length < 11u) return -1;
    unsigned char first = (unsigned char) name[0] | 0x20u;
    if (first != 'a' && first != 'p') return -1;
    int index = style_sparse_property_index(name, name_length);
    return index >= 0 && style_sparse_properties[index].presence
                             == STYLE_SPARSE_PRESENCE_ANCHOR
        ? index : -1;
}

/* The CSS-wide keywords that give a non-inherited property its initial
   value (revert and revert-layer: the UA sheet sets none of these). */
bool style_sparse_initial_keyword(const char *value, size_t length)
{
    return span_case_equal(value, length, "initial")
        || span_case_equal(value, length, "unset")
        || span_case_equal(value, length, "revert")
        || span_case_equal(value, length, "revert-layer");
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
    case STYLE_SPARSE_PRESENCE_ANCHOR:
        sheet->has_anchor_rules = true;
        break;
    case STYLE_SPARSE_PRESENCE_INTRINSIC:
        sheet->has_intrinsic_size_rules = true;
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
            && sheet->has_anchor_rules
            && sheet->has_intrinsic_size_rules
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

/* Properties layout itself reads off the sheet, so an equal ComputedStyle
   does not say they are unchanged: the multicolumn properties, the anchor
   positioning ones and contain-intrinsic-size (clip-path moves no box, and
   scrolling reads its own when it scrolls). */
bool style_layout_reads_property(const char *name, size_t length)
{
    int index = style_sparse_property_index(name, length);
    if (index < 0) return false;
    switch (style_sparse_properties[index].presence) {
    case STYLE_SPARSE_PRESENCE_MULTICOLUMN:
    case STYLE_SPARSE_PRESENCE_ANCHOR:
    case STYLE_SPARSE_PRESENCE_INTRINSIC:
        return true;
    default:
        return span_case_equal(name, length, "column-gap");
    }
}

/* Whether any rule, any style attribute resolved so far, or the style
   attribute text `inline_text` (or NULL) sets one of them. A column-gap
   alone changes nothing layout does. */
bool stylesheet_sets_layout_read_property(const Stylesheet *sheet,
                                          const char *inline_text,
                                          size_t length)
{
    style_sparse_note_inline(sheet, inline_text, length);
    return sheet->has_multicolumn_rules || sheet->has_anchor_rules
        || sheet->has_intrinsic_size_rules;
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
                const char *canonical = style_retained_presentation_property(
                    name, name_length);
                if (canonical != NULL) {
                    retained = true;
                    stored_name = canonical;
                    stored_name_length = strlen(canonical);
                }
            }
            if (!retained) {
                int sparse = style_sparse_property_index(name, name_length);
                if (sparse >= 0 && style_sparse_declaration_valid(
                                       sparse, value, value_length)) {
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
                            ? STYLE_DECLARATION_ALL_INITIAL
                        : span_case_equal(value, value_length, "revert")
                            ? STYLE_DECLARATION_ALL_REVERT : 0;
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
                if (style_property_of_line_height(name, name_length, value,
                                                  value_length)) {
                    prop_deferred = true;
                    analysis->deferred[slot] = true;
                    analysis->font_relative[slot] = true;
                    analysis->non_font_relative[slot] = true;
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
                       spelling, and most bytes are none of r, e, c, l. */
                    unsigned char first = (unsigned char) text[i] | 0x20u;
                    if (first != 'r' && first != 'e' && first != 'c'
                        && first != 'l')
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
                    } else if (first == 'l' && second == 'h') {
                        unit_length = 2;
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
        if (!sheet->image_declarations_use_variables
            || !sheet->image_variable_overflow) {
            if (style_block_image_uses_variable(sheet, raw, raw_length)) {
                sheet->image_declarations_use_variables = true;
            }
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

#include "transitions.inc"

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
                    const char *canonical = style_retained_presentation_property(
                        name, name_length);
                    if (canonical != NULL) {
                        is_custom = true;
                        stored_name = canonical;
                        stored_name_length = strlen(canonical);
                    }
                }
                if (!is_custom) {
                    sparse = style_sparse_property_index(name, name_length);
                    if (sparse >= 0 && !style_sparse_declaration_valid(
                                           sparse, value, value_length))
                        sparse = -1;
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
                    if ((pflags & STYLE_PRESCAN_PROP_BOX_SHADOW) != 0
                        && !span_case_equal(value, value_length, "none")) {
                        parsed->prescan_values_flags[slot] |=
                            STYLE_DECLARATION_VALUES_MAY_BOX_SHADOW;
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
                                (void) style_value_collect_var_hashes(
                                    value, value_length,
                                    parsed->image_var_hashes,
                                    &parsed->image_var_count, 8u,
                                    &parsed->image_var_overflow);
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
                            if (has_pseudo_image_prop
                                || (pflags & STYLE_PRESCAN_PROP_CONTENT)
                                    != 0) {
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
            if (parsed->image_var_overflow) {
                sheet->image_variable_overflow = true;
            } else if (parsed->image_var_count != 0
                       && stylesheet_image_variable_sets(sheet) != NULL) {
                for (uint8_t iv = 0; iv < parsed->image_var_count; iv++) {
                    style_var_hash_set_add(
                        sheet->image_variable_hashes,
                        &sheet->image_variable_count,
                        STYLE_IMAGE_VARIABLE_HASH_LIMIT,
                        &sheet->image_variable_overflow,
                        parsed->image_var_hashes[iv]);
                }
            }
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

/* `*`, `::before` and `::after` alone, a reset's own list: without its
   `box-sizing: inherit` every box of the page is the wrong size. Universal
   selectors with states or combinators are not that. */
static bool style_selector_admission_is_reset(const char *selector,
                                              size_t length)
{
    if (length != 0 && selector[0] == '*') { selector++; length--; }
    static const char *const names[] = {
        "", "::before", "::after", ":before", ":after"
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (length == strlen(names[i])
            && memcmp(selector, names[i], length) == 0) return true;
    return false;
}

static bool style_selector_admission_matches_document_tokens(
    const uint32_t *bloom, size_t bloom_words,
    uint32_t *dropped_bloom, size_t dropped_bloom_words,
    const char *selector, size_t length)
{
    if (selector == NULL || bloom == NULL || bloom_words == 0) return false;
    /* Root custom properties and document-wide defaults are dependencies of
       later retained rules, even though :root carries no class or ID token.
       Keep that small foundational selector. */
    if (style_selector_admission_has_root_pseudo(selector, length)
        || style_selector_admission_is_reset(selector, length)) {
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

/* Splits a trailing pseudo-element off `*selector`. What is left names the
   originating element; a selector that names none, whole or after its last
   combinator (`::before`, `nav ::after`, `a > ::before`), means any element
   there, so it is completed with `*` in `subject`. */
__attribute__((noinline))
static PseudoElement style_selector_split_pseudo(
    const char **selector, size_t *length,
    char subject[STYLE_SELECTOR_TEXT_CAPACITY])
{
    /* CSS 2 permits the legacy single-colon spelling for ::before and
       ::after; current pages and the upstream CSS2 suite still rely on it.
       The longer spelling of each comes first. */
    static const struct {
        const char *name;
        uint8_t length;
        uint8_t pseudo;
    } endings[] = {
        {"::placeholder", 13, PSEUDO_PLACEHOLDER},
        {"::backdrop", 10, PSEUDO_BACKDROP}, {"::marker", 8, PSEUDO_MARKER},
        {"::after", 7, PSEUDO_AFTER}, {"::before", 8, PSEUDO_BEFORE},
        {":after", 6, PSEUDO_AFTER}, {":before", 7, PSEUDO_BEFORE}
    };
    const char *text = *selector;
    for (size_t i = 0; i < sizeof(endings) / sizeof(endings[0]); i++) {
        size_t ending = endings[i].length;
        if (*length < ending
            || memcmp(text + *length - ending, endings[i].name, ending) != 0)
            continue;
        size_t kept = *length - ending;
        char last = kept == 0 ? ' ' : text[kept - 1];
        bool escaped = kept > 1 && text[kept - 2] == '\\';
        if (!escaped && (isspace((unsigned char) last) || last == '>'
                         || last == '+' || last == '~')
            && kept + 1 < STYLE_SELECTOR_TEXT_CAPACITY) {
            memcpy(subject, text, kept);
            subject[kept++] = '*';
            *selector = subject;
        }
        *length = kept;
        trim(selector, length);
        return (PseudoElement) endings[i].pseudo;
    }
    return PSEUDO_NONE;
}

bool style_selector_to_rule(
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
    char subject[STYLE_SELECTOR_TEXT_CAPACITY];
    PseudoElement pseudo = style_selector_split_pseudo(
        &selector, &length, subject);
    /* Only ::before and ::after generate boxes here. A selector that still
       names another pseudo-element (::-moz-focus-inner, ::selection, ...) can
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
    /* A scoped rule wins over an unscoped one of the same weight (scoping
       proximity). Scoped rules among themselves go by order alone. */
    unsigned specificity = selector_specificity_depth(selector, length, 0) * 2u
        + (context->scope_start != NULL ? 1u : 0u);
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
    /* Frameworks set their defaults on ::backdrop as well; its background
       reads the dialog's variables. */
    if (pseudo != PSEUDO_BACKDROP && !style_emit_prescanned_custom_rules(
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
            style_selector_assign_fast_key(&base, base.selector, length);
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

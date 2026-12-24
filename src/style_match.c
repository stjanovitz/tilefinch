/* CSS selector matching: tag/class/attribute predicates, compound and
   descendant selector evaluation, and the public selector-match entry
   point.  Split out of style.c. */

#include "style_budget_category.h"
#include "style_internal.h"
#include "style_cache_internal.h"
#include "tilefinch/platform.h"
#include "tilefinch_compiler.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>

#include <lexbor/dom/interfaces/attr.h>
#include <lexbor/dom/interfaces/document.h>
#include <lexbor/dom/interfaces/element.h>
#include <lexbor/tag/const.h>

#ifndef TILEFINCH_NO_TRACE
#define STYLE_SELECTOR_COUNT(sheet, field, amount) do { \
    if ((sheet) != NULL) { \
        ((Stylesheet *) (sheet))->field += (amount); \
    } \
} while (0)
#else
#define STYLE_SELECTOR_COUNT(sheet, field, amount) ((void) 0)
#endif

static bool style_selector_cooperate_visit(
    const Stylesheet *sheet, lxb_dom_node_t *node)
{
    if (sheet == NULL) return true;
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    if (sheet->selector_cooperate_cancelled) return false;
    if (sheet->selector_cooperate == NULL) {
        /* Focus/mutation preparation also walks relational selectors, but
           has no layout context to install the cancellable matcher hook.
           Service native UI without admitting author/DOM reentry or
           publishing an incomplete match as a cached result. */
        if ((++mutable_sheet->selector_cooperate_visits & 127u) == 0)
            (void) tilefinch_platform_cooperate_at("style-prepare",
                sheet->selector_cooperate_visits,
                TILEFINCH_COOPERATE_RENDER_SHELL_BORROWED);
        return true;
    }
    mutable_sheet->selector_cooperate_visits++;
    if (sheet->selector_cooperate_visits
        < sheet->selector_cooperate_next) return true;
    mutable_sheet->selector_cooperate_next += sheet->selector_cooperate_quota;
    if (sheet->selector_cooperate(
            sheet->selector_cooperate_opaque, node,
            sheet->selector_cooperate_visits)) return true;
    mutable_sheet->selector_cooperate_cancelled = true;
    return false;
}

void style_match_subject_prepare(lxb_dom_node_t *node,
                                 StyleMatchSubject *subject)
{
    if (subject == NULL) return;
    memset(subject, 0, sizeof(*subject));
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return;
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    subject->node = node;
    subject->tag_id = lxb_dom_element_tag_id(element);
    subject->tag = (const char *) lxb_dom_element_local_name(
        element, &subject->tag_length);
    lxb_dom_attr_t *id = lxb_dom_element_id_attribute(element);
    if (id != NULL) {
        subject->id = (const char *) lxb_dom_attr_value(
            id, &subject->id_length);
    }
    lxb_dom_attr_t *classes = lxb_dom_element_class_attribute(element);
    if (classes != NULL) {
        subject->classes = (const char *) lxb_dom_attr_value(
            classes, &subject->classes_length);
    }
}

/* A type selector in an HTML document, as Chromium matches it (measured
   2026-11-10, Chrome 156): the selector's name is ASCII-lower-cased and an
   HTML element's local name must equal it, while any other element (SVG's
   linearGradient, a createElementNS(null, "Foo")) matches ASCII
   case-insensitively. subject->tag is the tag id's name: lower case for
   every element but an HTML one createElementNS named with upper case,
   which has its own tag id (js_dom_create) and so never equals a lower-cased
   selector. Outside an HTML document names are exact. The same rule serves
   prepared query keys and the full matcher. */
bool style_subject_tag_matches(const StyleMatchSubject *subject,
                               const char *wanted, size_t length)
{
    if (subject->tag == NULL || subject->tag_length != length) return false;
    const lxb_dom_node_t *node = subject->node;
    bool html_document = node != NULL && node->owner_document != NULL
        && node->owner_document->type == LXB_DOM_DOCUMENT_DTYPE_HTML;
    bool html = html_document && node->ns == LXB_NS_HTML;
    if (memcmp(subject->tag, wanted, length) == 0) {
        if (!html || subject->tag_id < LXB_TAG__LAST_ENTRY) return true;
    } else if (!html_document) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        unsigned char have = (unsigned char) subject->tag[i];
        if ((html ? have : style_ascii_lower(have))
            != style_ascii_lower((unsigned char) wanted[i])) return false;
    }
    return true;
}

bool style_tag_is(lxb_dom_node_t *node, const char *wanted)
{
    size_t length = 0;
    const char *name = document_element_name(node, &length);
    return name != NULL && span_equal(name, length, wanted);
}

/* The focus probes' override (style_focus_override_swap). The browser
   resolves style on one thread. */
static StyleFocusOverride style_focus_override;

uint8_t style_subject_attribute_bits(lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || node->ns != LXB_NS_HTML) return UINT8_MAX;
    uint8_t bits = (node == style_focus_override.node
                    || node == style_focus_override.peer)
        ? style_attribute_bit((const unsigned char *) STYLE_FOCUS_MARKER) : 0;
    unsigned count = 0;
    for (lxb_dom_attr_t *attr = lxb_dom_interface_element(node)->first_attr;
         attr != NULL; attr = attr->next) {
        /* The matcher handles namespaced lookup. Do not guess which spelling
           it would use, or scan an exceptionally wide element to save work. */
        if (++count > 16 || attr->node.prefix != 0) return UINT8_MAX;
        size_t length = 0;
        const lxb_char_t *name = lxb_dom_attr_local_name(attr, &length);
        if (name == NULL) return UINT8_MAX;
        if (length >= 2) bits |= style_attribute_bit(name);
    }
    return bits;
}

StyleFocusOverride style_focus_override_swap(StyleFocusOverride next)
{
    StyleFocusOverride previous = style_focus_override;
    style_focus_override = next;
    return previous;
}

/* For the override's own element: 1 or 0 when the override decides
   attribute `name` (the focus marker), -1 when the DOM does. Out of line:
   the matcher's call sites keep only the element compare. */
static TILEFINCH_OUT_OF_LINE int style_focus_override_attribute(
    const lxb_dom_node_t *node, const char *name, size_t length)
{
    bool primary = node == style_focus_override.node;
    if (!primary && node != style_focus_override.peer) return -1;
    if (length == SIZE_MAX) length = strlen(name);
    if (length != sizeof(STYLE_FOCUS_MARKER) - 1u
        || !span_case_equal(name, length, STYLE_FOCUS_MARKER)) return -1;
    return primary == style_focus_override.focused ? 1 : 0;
}

/* lxb_dom_element_has_attribute on an element, seen through the override.
   Elements are never NULL here, so with no override active the guard is
   one compare against NULL that never matches. */
static inline __attribute__((always_inline)) bool style_element_has_attribute(
    lxb_dom_node_t *node, const lxb_char_t *name, size_t length)
{
    if (__builtin_expect(style_focus_override.node != NULL, 0)) {
        int decided = style_focus_override_attribute(node, (const char *) name,
                                                     length);
        if (decided >= 0) return decided != 0;
    }
    return lxb_dom_element_has_attribute(lxb_dom_interface_element(node),
                                         name, length);
}

/* document_attribute seen through the override: a focused override reads
   as the marker with an empty value, as the probes used to set it. */
static inline __attribute__((always_inline)) const char *
style_element_attribute(lxb_dom_node_t *node, const char *name,
                        size_t *length)
{
    if (__builtin_expect(style_focus_override.node != NULL, 0)) {
        int decided = style_focus_override_attribute(node, name, SIZE_MAX);
        if (decided >= 0) {
            if (length != NULL) *length = 0;
            return decided != 0 ? "" : NULL;
        }
    }
    return document_attribute(node, name, length);
}

static inline bool style_is_ascii_space(unsigned char c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

static inline bool style_tag_is_id(lxb_dom_node_t *node, lxb_tag_id_t tag_id,
                                   const char *name)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    if (node->ns == LXB_NS_HTML) return node->local_name == tag_id;
    return style_tag_is(node, name);
}

static inline bool style_element_has_builtin_attr(lxb_dom_node_t *node,
                                                  lxb_dom_attr_id_t attr_id,
                                                  const char *name,
                                                  size_t length)
{
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    if (element->first_attr == NULL) return false;
    if (node->ns == LXB_NS_HTML && node->owner_document != NULL
        && node->owner_document->type == LXB_DOM_DOCUMENT_DTYPE_HTML) {
        return lxb_dom_element_attr_by_id(element, attr_id) != NULL;
    }
    return lxb_dom_element_has_attribute(element, (const lxb_char_t *) name,
                                         length);
}

static bool style_element_has_custom_attr(lxb_dom_node_t *node,
                                          const char *name, size_t length)
{
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    if (element->first_attr == NULL) return false;
    const lxb_dom_document_t *document = node->owner_document;
    if (node->ns == LXB_NS_HTML && document != NULL
        && document->type == LXB_DOM_DOCUMENT_DTYPE_HTML) {
        for (lxb_dom_attr_t *attr = element->first_attr; attr != NULL;
             attr = attr->next) {
            lxb_dom_attr_id_t id = attr->node.local_name;
            if (id < LXB_DOM_ATTR__LAST_ENTRY) continue;
            const lxb_dom_attr_data_t *data =
                lxb_dom_attr_data_by_id(document->attrs, id);
            if (data != NULL && data->entry.length == length
                && memcmp(lexbor_hash_entry_str(&data->entry), name, length)
                    == 0) {
                return true;
            }
        }
        return false;
    }
    return lxb_dom_element_has_attribute(element, (const lxb_char_t *) name,
                                         length);
}

static lxb_dom_attr_id_t style_focus_marker_id_for_doc(
    const Stylesheet *sheet, lxb_dom_document_t *document)
{
    if (document == NULL || document->type != LXB_DOM_DOCUMENT_DTYPE_HTML
        || document->attrs == NULL || document->attrs->entries == NULL) {
        return 0;
    }
    size_t alloc = lexbor_dobject_allocated(document->attrs->entries);
    if (sheet != NULL && sheet->focus_marker_attrs == document->attrs
        && (sheet->focus_marker_attr_id != 0
            || sheet->focus_marker_attrs_alloc == alloc)) {
        return (lxb_dom_attr_id_t) sheet->focus_marker_attr_id;
    }
    const lxb_dom_attr_data_t *data = lxb_dom_attr_data_by_local_name(
        document->attrs, (const lxb_char_t *) STYLE_FOCUS_MARKER,
        sizeof(STYLE_FOCUS_MARKER) - 1);
    lxb_dom_attr_id_t id = data != NULL ? data->attr_id : 0;
    if (sheet != NULL) {
        Stylesheet *mutable_sheet = (Stylesheet *) sheet;
        mutable_sheet->focus_marker_attrs = document->attrs;
        mutable_sheet->focus_marker_attrs_alloc = alloc;
        mutable_sheet->focus_marker_attr_id = (uintptr_t) id;
    }
    return id;
}

enum {
    STYLE_STATE_ATTR_OPEN,
    STYLE_STATE_ATTR_MODAL,
    STYLE_STATE_ATTR_POPOVER_OPEN
};

/* Whether an element carries one of the :open/:modal/:popover-open state
   attributes. An HTML element compares attribute ids, looked up once per
   document attribute table (an absent name is looked up again only after
   the table grows); anything else compares names. */
static bool style_element_has_state_attr(const Stylesheet *sheet,
                                         lxb_dom_node_t *node, unsigned which)
{
    static const char *const names[] = {
        "open", "data-tilefinch-modal", "data-tilefinch-popover-open"
    };
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    if (element->first_attr == NULL) return false;
    lxb_dom_document_t *document = node->owner_document;
    if (sheet == NULL || node->ns != LXB_NS_HTML || document == NULL
        || document->type != LXB_DOM_DOCUMENT_DTYPE_HTML
        || document->attrs == NULL || document->attrs->entries == NULL)
        return style_element_has_custom_attr(node, names[which],
                                             strlen(names[which]));
    Stylesheet *cache = (Stylesheet *) sheet;
    size_t alloc = lexbor_dobject_allocated(document->attrs->entries);
    if (cache->state_attrs != document->attrs
        || (cache->state_attr_ids[which] == 0
            && cache->state_attrs_alloc != alloc)) {
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
            const lxb_dom_attr_data_t *data = lxb_dom_attr_data_by_local_name(
                document->attrs, (const lxb_char_t *) names[i],
                strlen(names[i]));
            cache->state_attr_ids[i] =
                data != NULL ? (uintptr_t) data->attr_id : 0;
        }
        cache->state_attrs = document->attrs;
        cache->state_attrs_alloc = alloc;
    }
    lxb_dom_attr_id_t id = (lxb_dom_attr_id_t) cache->state_attr_ids[which];
    if (id == 0) return false;
    for (lxb_dom_attr_t *attr = element->first_attr; attr != NULL;
         attr = attr->next) {
        if (attr->node.local_name == id) return true;
    }
    return false;
}

static bool style_node_has_focus_marker_cached(const Stylesheet *sheet,
                                               lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    if (__builtin_expect(style_focus_override.node != NULL, 0)) {
        int decided = style_focus_override_attribute(
            node, STYLE_FOCUS_MARKER, sizeof(STYLE_FOCUS_MARKER) - 1);
        if (decided >= 0) return decided != 0;
    }
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    if (element->first_attr == NULL) return false;
    lxb_dom_document_t *document = node->owner_document;
    if (node->ns == LXB_NS_HTML && document != NULL
        && document->type == LXB_DOM_DOCUMENT_DTYPE_HTML
        && document->attrs != NULL && document->attrs->entries != NULL) {
        lxb_dom_attr_id_t focus_id =
            style_focus_marker_id_for_doc(sheet, document);
        if (focus_id == 0) return false;
        for (lxb_dom_attr_t *attr = element->first_attr; attr != NULL;
             attr = attr->next) {
            if (attr->node.local_name == focus_id) return true;
        }
        return false;
    }
    return style_element_has_custom_attr(
        node, STYLE_FOCUS_MARKER, sizeof(STYLE_FOCUS_MARKER) - 1);
}

bool style_node_has_focus_marker(lxb_dom_node_t *node)
{
    return style_node_has_focus_marker_cached(NULL, node);
}

#define style_node_descends_from document_node_within

static bool style_node_effectively_disabled(lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    if (style_element_has_builtin_attr(node, LXB_DOM_ATTR_DISABLED,
                                       "disabled", 8)) return true;
    if (style_tag_is_id(node, LXB_TAG_OPTION, "option")) {
        for (lxb_dom_node_t *at = node->parent; at != NULL; at = at->parent) {
            if ((style_tag_is_id(at, LXB_TAG_OPTGROUP, "optgroup")
                 || style_tag_is_id(at, LXB_TAG_SELECT, "select"))
                && style_element_has_builtin_attr(at, LXB_DOM_ATTR_DISABLED,
                                                  "disabled", 8)) return true;
            if (style_tag_is_id(at, LXB_TAG_SELECT, "select")) break;
        }
    }
    for (lxb_dom_node_t *at = node->parent; at != NULL; at = at->parent) {
        if (!style_tag_is_id(at, LXB_TAG_FIELDSET, "fieldset")
            || !style_element_has_builtin_attr(at, LXB_DOM_ATTR_DISABLED,
                                               "disabled", 8)) continue;
        lxb_dom_node_t *legend = NULL;
        for (lxb_dom_node_t *child = at->first_child; child != NULL;
             child = child->next) {
            if (style_tag_is_id(child, LXB_TAG_LEGEND, "legend")) {
                legend = child;
                break;
            }
        }
        if (legend != NULL && style_node_descends_from(node, legend)) continue;
        return true;
    }
    return false;
}

/* The node before `at` in the pre-order of `root`'s subtree, or NULL at
   `root` itself. */
static lxb_dom_node_t *select_previous_in_order(lxb_dom_node_t *root,
                                                lxb_dom_node_t *at)
{
    if (at == root) return NULL;
    if (at->prev == NULL) return at->parent == root ? NULL : at->parent;
    at = at->prev;
    while (at->last_child != NULL) at = at->last_child;
    return at;
}

/* Selected options need only look ahead to the next selected one.
   Only the first enabled fallback candidate checks the full selection.
   The disjoint backward and forward walks keep total work linear. */
bool option_is_displayed_by_default(const Stylesheet *sheet,
                                    lxb_dom_node_t *option)
{
    lxb_dom_node_t *select = option == NULL ? NULL : option->parent;
    while (select != NULL && !style_tag_is(select, "select")) {
        select = select->parent;
    }
    if (select == NULL) return true;
    if (lxb_dom_element_has_attribute(
            lxb_dom_interface_element(select),
            (const lxb_char_t *) "multiple", 8)) {
        return true;
    }
    (void) sheet;
    if (!document_option_selected(option)) {
        if (!document_option_enabled(option)) return false;
        for (lxb_dom_node_t *at = select_previous_in_order(select, option);
             at != NULL; at = select_previous_in_order(select, at)) {
            STYLE_SELECTOR_COUNT(sheet, select_option_visits, 1);
            if (style_tag_is(at, "option") && document_option_enabled(at)) return false;
        }
        return document_selected_option(select) == option;
    }
    for (lxb_dom_node_t *at = option;;) {
        if (at->first_child != NULL) at = at->first_child;
        else {
            while (at != select && at->next == NULL) at = at->parent;
            if (at == select) break;
            at = at->next;
        }
        STYLE_SELECTOR_COUNT(sheet, select_option_visits, 1);
        if (style_tag_is(at, "option") && document_option_selected(at)) return false;
    }
    return true;
}

/* Skip four ordinary non-space ASCII bytes at once. memcpy keeps unaligned
   DOM strings valid on Allegrex. The subtraction may conservatively flag an
   extra byte through borrowing, but never skips whitespace or a locale byte. */
static size_t style_class_token_end(const char *classes, size_t length, size_t at)
{
    while (length - at >= sizeof(uint32_t)) {
        uint32_t word;
        memcpy(&word, classes + at, sizeof(word));
        if ((word & 0x80808080u) != 0
            || ((word - 0x21212121u) & ~word & 0x80808080u) != 0) break;
        at += sizeof(word);
    }
    while (at < length && !isspace((unsigned char) classes[at])) at++;
    return at;
}

bool class_contains_length(const char *classes, size_t length,
                           const char *wanted, size_t wanted_length)
{
    if (wanted_length == 0 || length < wanted_length) return false;
    unsigned char first = (unsigned char) wanted[0];
    unsigned char last = (unsigned char) wanted[wanted_length - 1u];
    const char *cursor = classes;
    const char *limit = classes + (length - wanted_length);
    while (cursor <= limit) {
        const char *hit = memchr(cursor, first, (size_t) (limit - cursor) + 1u);
        if (hit == NULL) return false;
        if ((hit == classes
             || style_is_ascii_space((unsigned char) hit[-1]))
            && (hit + wanted_length == classes + length
                || style_is_ascii_space((unsigned char) hit[wanted_length]))
            && (unsigned char) hit[wanted_length - 1u] == last
            && (wanted_length <= 2u
                || memcmp(hit + 1, wanted + 1, wanted_length - 2u) == 0)) {
            bool clean = true;
            for (size_t i = 0; i < wanted_length; i++) {
                if (style_is_ascii_space((unsigned char) wanted[i])) {
                    clean = false;
                    break;
                }
            }
            if (clean) return true;
        }
        cursor = hit + 1;
    }
    return false;
}

static uint32_t style_class_token_hash(const char *text, size_t length)
{
    return style_fnv1a(STYLE_FNV1A_SEED, text, length, false);
}

static inline uint64_t style_class_token_quick(const char *text,
                                               size_t length)
{
    unsigned mix = (unsigned) length * 7u
        + (unsigned char) text[0] * 3u
        + (unsigned char) text[length - 1u];
    return UINT64_C(1) << (mix & 63u);
}

static void style_class_tokens_build(StyleClassTokens *tokens,
                                     const char *classes, size_t length,
                                     uint32_t scope)
{
    tokens->source = classes;
    tokens->length = length;
    tokens->scope = scope;
    /* Only a list whose copy fits can be recognized in a later scope. */
    if (length <= STYLE_CLASS_TOKEN_COPY) memcpy(tokens->copy, classes, length);
    tokens->count = 0;
    tokens->quick = 0;
    tokens->usable = length <= UINT16_MAX;
    memset(tokens->slots, 0, sizeof(tokens->slots));
    for (size_t at = 0; tokens->usable && at < length;) {
        while (at < length && style_is_ascii_space(classes[at])) at++;
        size_t end = style_class_token_end(classes, length, at);
        if (end > at) {
            if (tokens->count == STYLE_CLASS_TOKEN_LIMIT
                || end - at > UINT8_MAX) {
                tokens->usable = false;
                break;
            }
            uint32_t hash = style_class_token_hash(classes + at, end - at);
            tokens->quick |= style_class_token_quick(classes + at, end - at);
            tokens->hashes[tokens->count] = hash;
            tokens->offsets[tokens->count] = (uint16_t) at;
            tokens->lengths[tokens->count] = (uint8_t) (end - at);
            tokens->count++;
            /* At most 96 of 128 slots are ever occupied: probing ends. */
            size_t slot = hash & 127u;
            while (tokens->slots[slot] != 0) slot = (slot + 1u) & 127u;
            tokens->slots[slot] = (uint8_t) tokens->count;
        }
        at = end;
    }
}

void style_class_tokens_scope_begin(const Stylesheet *sheet)
{
    StyleResolveScratch *scratch = sheet == NULL ? NULL
        : sheet->resolve_scratch;
    if (scratch == NULL) return;
    StyleClassTokenCache *cache = sheet->class_tokens;
    if (scratch->class_tokens_depth == 0 && cache != NULL
        && ++cache->scope == 0) {
        for (size_t i = 0; i < STYLE_CLASS_TOKEN_SETS; i++)
            cache->sets[i].source = NULL;
        cache->scope = 1;
    }
    scratch->class_tokens_depth++;
}

void style_class_tokens_scope_end(const Stylesheet *sheet)
{
    StyleResolveScratch *scratch = sheet == NULL ? NULL
        : sheet->resolve_scratch;
    if (scratch != NULL && scratch->class_tokens_depth != 0)
        scratch->class_tokens_depth--;
}

bool style_subject_has_class_mode(const Stylesheet *sheet,
                                  const StyleMatchSubject *subject,
                                  const char *key, size_t key_length,
                                  bool probe_only)
{
    if (subject == NULL || subject->classes == NULL) return false;
    const char *classes = subject->classes;
    size_t length = subject->classes_length;
    StyleResolveScratch *scratch = sheet == NULL ? NULL
        : sheet->resolve_scratch;
    if (scratch == NULL || scratch->class_tokens_depth == 0 || length < 48u) {
        STYLE_SELECTOR_COUNT(sheet, selector_class_linear_scans, 1);
        return class_contains_length(classes, length, key, key_length);
    }
    if (sheet->class_tokens == NULL) {
        if (probe_only) {
            STYLE_SELECTOR_COUNT(sheet, selector_class_linear_scans, 1);
            return class_contains_length(classes, length, key, key_length);
        }
        /* Built lazily like the rule index; the cast covers only that. */
        Stylesheet *mutable_sheet = (Stylesheet *) sheet;
        if (sheet->class_tokens_refused || sheet->budget == NULL)
            return class_contains_length(classes, length, key, key_length);
        mutable_sheet->class_tokens = budget_calloc(
            sheet->budget, 1, sizeof(*sheet->class_tokens));
        if (sheet->class_tokens == NULL) {
            mutable_sheet->class_tokens_refused = true;
            return class_contains_length(classes, length, key, key_length);
        }
    }
    StyleClassTokenCache *cache = sheet->class_tokens;
    if (cache->scope == 0) cache->scope = 1;
    StyleClassTokens *tokens = &cache->sets[cache->last];
    if (tokens->source != classes || tokens->length != length) {
        tokens = NULL;
        for (size_t i = 0; i < STYLE_CLASS_TOKEN_SETS; i++) {
            if (cache->sets[i].source == classes
                && cache->sets[i].length == length) {
                tokens = &cache->sets[i];
                cache->last = (uint8_t) i;
                break;
            }
        }
    }
    /* A set from an earlier scope answers only for identical text: the DOM
       may have changed and reused the storage. */
    if (tokens != NULL && tokens->scope != cache->scope) {
        if (length <= STYLE_CLASS_TOKEN_COPY
            && memcmp(tokens->copy, classes, length) == 0) {
            tokens->scope = cache->scope;
        } else if (probe_only) {
            STYLE_SELECTOR_COUNT(sheet, selector_class_linear_scans, 1);
            return class_contains_length(classes, length, key, key_length);
        } else {
            STYLE_SELECTOR_COUNT(sheet, selector_class_token_builds, 1);
            style_class_tokens_build(tokens, classes, length, cache->scope);
        }
    }
    if (tokens == NULL) {
        if (probe_only) {
            STYLE_SELECTOR_COUNT(sheet, selector_class_linear_scans, 1);
            return class_contains_length(classes, length, key, key_length);
        }
        cache->last = cache->next;
        tokens = &cache->sets[cache->next];
        cache->next = (uint8_t) ((cache->next + 1u) % STYLE_CLASS_TOKEN_SETS);
        STYLE_SELECTOR_COUNT(sheet, selector_class_token_builds, 1);
        style_class_tokens_build(tokens, classes, length, cache->scope);
    }
    if (!tokens->usable)
        return class_contains_length(classes, length, key, key_length);
    if (key_length == 0
        || (tokens->quick & style_class_token_quick(key, key_length)) == 0)
        return false;
    uint32_t hash = style_class_token_hash(key, key_length);
    for (size_t slot = hash & 127u, probes = 0; probes < 128u;
         slot = (slot + 1u) & 127u, probes++) {
        uint8_t entry = tokens->slots[slot];
        if (entry == 0) return false;
        size_t i = entry - 1u;
        if (tokens->hashes[i] == hash && tokens->lengths[i] == key_length
            && memcmp(classes + tokens->offsets[i], key, key_length) == 0)
            return true;
    }
    return false;
}

bool style_subject_has_class(const Stylesheet *sheet,
                             const StyleMatchSubject *subject,
                             const char *key, size_t key_length)
{
    return style_subject_has_class_mode(sheet, subject, key, key_length, false);
}

static bool decode_css_identifier(const char *text, size_t length,
                                  char *output, size_t capacity,
                                  size_t *output_length)
{
    if (text == NULL || output == NULL || capacity == 0
        || output_length == NULL) return false;
    size_t written = 0;
    for (size_t at = 0; at < length;) {
        unsigned char character = (unsigned char) text[at++];
        if (character != '\\') {
            if (written + 1 >= capacity) return false;
            output[written++] = (char) character;
            continue;
        }
        if (at >= length || text[at] == '\n' || text[at] == '\r'
            || text[at] == '\f') return false;
        unsigned codepoint = 0;
        size_t digits = 0;
        while (at < length && digits < 6
               && isxdigit((unsigned char) text[at])) {
            unsigned char digit_character = (unsigned char) text[at++];
            unsigned digit = isdigit(digit_character)
                ? (unsigned) (digit_character - '0')
                : (unsigned) (tolower(digit_character) - 'a' + 10);
            codepoint = (codepoint << 4) | digit;
            digits++;
        }
        if (digits != 0) {
            if (at < length && isspace((unsigned char) text[at])) {
                if (text[at] == '\r' && at + 1 < length
                    && text[at + 1] == '\n') at++;
                at++;
            }
            if (codepoint == 0 || (codepoint >= 0xd800
                                   && codepoint <= 0xdfff)
                || codepoint > 0x10ffff) codepoint = 0xfffd;
            size_t appended = style_append_css_codepoint(
                output, written, capacity, codepoint);
            if (appended == written) return false;
            written = appended;
        } else {
            if (written + 1 >= capacity) return false;
            output[written++] = text[at++];
        }
    }
    output[written] = '\0';
    *output_length = written;
    return true;
}

/* Most selectors contain no escapes. Borrow their bounded span rather than
   copying it into a temporary buffer for every candidate element. Keep the
   exact same decoded-identifier limit and escape semantics. */
static const char *style_identifier_span(const char *text, size_t length,
                                         char *scratch, size_t capacity,
                                         size_t *decoded_length)
{
    if (memchr(text, '\\', length) == NULL) {
        if (length >= capacity) return NULL;
        *decoded_length = length;
        return text;
    }
    return decode_css_identifier(text, length, scratch, capacity, decoded_length)
        ? scratch : NULL;
}

const char *style_selector_identifier_span(const char *text, size_t length,
                                           char *scratch, size_t capacity,
                                           size_t *decoded_length)
{
    return style_identifier_span(text, length, scratch, capacity,
                                 decoded_length);
}

static bool attribute_span_equal_case(const char *actual,
                                      const char *wanted,
                                      size_t length,
                                      bool case_insensitive)
{
    if (actual == NULL || wanted == NULL) return false;
    for (size_t i = 0; i < length; i++) {
        unsigned char left = (unsigned char) actual[i];
        unsigned char right = (unsigned char) wanted[i];
        if (left != right
            && (!case_insensitive
                || tolower(left) != tolower(right))) return false;
    }
    return true;
}

typedef enum {
    ATTRIBUTE_EXACT,
    ATTRIBUTE_WORD,
    ATTRIBUTE_PREFIX,
    ATTRIBUTE_SUFFIX,
    ATTRIBUTE_SUBSTRING,
    ATTRIBUTE_DASH
} AttributeOperator;

_Static_assert(STYLE_ATTRIBUTE_TEST_EXACT == ATTRIBUTE_EXACT + 1u
    && STYLE_ATTRIBUTE_TEST_WORD == ATTRIBUTE_WORD + 1u,
    "attribute-test forms must agree with selector operators");

/* The one attribute-value comparison shared by the string matcher and the
   compiled attribute instructions. `wanted` is the decoded selector value. */
static bool attribute_value_matches(AttributeOperator operator,
                                    const char *actual, size_t value_length,
                                    const char *wanted, size_t wanted_length,
                                    bool case_insensitive)
{
#define ATTRIBUTE_SPAN_EQUAL(actual_at, wanted_at, count) \
    attribute_span_equal_case((actual_at), (wanted_at), (count), \
                              case_insensitive)
    if (operator == ATTRIBUTE_WORD) {
        if (wanted_length == 0) return false;
        for (size_t word = 0; word < value_length;) {
            while (word < value_length
                   && isspace((unsigned char) actual[word])) word++;
            size_t end = word;
            while (end < value_length
                   && !isspace((unsigned char) actual[end])) end++;
            if (end - word == wanted_length
                && ATTRIBUTE_SPAN_EQUAL(
                    actual + word, wanted, wanted_length)) return true;
            word = end;
        }
        return false;
    }
    switch (operator) {
    case ATTRIBUTE_EXACT:
        return value_length == wanted_length
               && ATTRIBUTE_SPAN_EQUAL(actual, wanted, wanted_length);
    case ATTRIBUTE_PREFIX:
        return wanted_length != 0 && value_length >= wanted_length
               && ATTRIBUTE_SPAN_EQUAL(actual, wanted, wanted_length);
    case ATTRIBUTE_SUFFIX:
        return wanted_length != 0 && value_length >= wanted_length
               && ATTRIBUTE_SPAN_EQUAL(
                   actual + value_length - wanted_length,
                   wanted, wanted_length);
    case ATTRIBUTE_SUBSTRING:
        if (wanted_length == 0 || value_length < wanted_length) return false;
        for (size_t i = 0; i <= value_length - wanted_length; i++) {
            if (ATTRIBUTE_SPAN_EQUAL(
                    actual + i, wanted, wanted_length)) return true;
        }
        return false;
    case ATTRIBUTE_DASH:
        return wanted_length != 0 && value_length >= wanted_length
               && ATTRIBUTE_SPAN_EQUAL(actual, wanted, wanted_length)
               && (value_length == wanted_length
                   || actual[wanted_length] == '-');
    case ATTRIBUTE_WORD:
        return false;
    }
    return false;
#undef ATTRIBUTE_SPAN_EQUAL
}

bool style_attribute_identity_test_parse(const char *text, size_t length,
                                         unsigned *form, char *wanted,
                                         size_t *wanted_length)
{
    trim(&text, &length);
    size_t at = skip_selector_identifier(text, length, 0);
    if (at == 0) return false;
    while (at < length && isspace((unsigned char) text[at])) at++;
    *form = STYLE_ATTRIBUTE_TEST_EXISTS;
    *wanted_length = 0;
    if (at == length) return true;
    AttributeOperator operator = ATTRIBUTE_EXACT;
    if (at + 1 < length && text[at + 1] == '=') {
        switch (text[at]) {
        case '~': operator = ATTRIBUTE_WORD; break;
        case '^': operator = ATTRIBUTE_PREFIX; break;
        case '$': operator = ATTRIBUTE_SUFFIX; break;
        case '*': operator = ATTRIBUTE_SUBSTRING; break;
        case '|': operator = ATTRIBUTE_DASH; break;
        default: return false;
        }
        at += 2;
    }
    else if (text[at] == '=') at++;
    else return false;
    while (at < length && isspace((unsigned char) text[at])) at++;
    if (at == length) return false;
    char quote = text[at] == '\'' || text[at] == '"' ? text[at++] : 0;
    size_t wanted_start = at;
    if (quote != 0) {
        while (at < length) {
            if (text[at] == '\\' && at + 1 < length) {
                at += 2;
                continue;
            }
            if (text[at] == quote) break;
            at++;
        }
        if (at == length) return false;
    } else {
        /* `[class*=\ card-]`: an escaped space is part of the value. */
        while (at < length && !isspace((unsigned char) text[at])) {
            size_t end = text[at] == '\\'
                ? skip_selector_identifier(text, length, at) : at + 1;
            at = end > at ? end : at + 1;
        }
    }
    size_t wanted_source_length = at - wanted_start;
    if (quote != 0) at++;
    while (at < length && isspace((unsigned char) text[at])) at++;
    *form = (unsigned) operator + 1u;
    if (at < length
        && (text[at] == 'i' || text[at] == 'I'
            || text[at] == 's' || text[at] == 'S')) {
        if (text[at] == 'i' || text[at] == 'I')
            *form |= STYLE_ATTRIBUTE_TEST_CASELESS;
        at++;
        while (at < length && isspace((unsigned char) text[at])) at++;
    }
    if (at != length) return false;
    return decode_css_identifier(
        text + wanted_start, wanted_source_length,
        wanted, STYLE_SELECTOR_IDENTIFIER_CAPACITY, wanted_length);
}

bool style_attribute_identity_test_matches(unsigned form,
                                           const char *wanted,
                                           size_t wanted_length,
                                           const char *actual,
                                           size_t actual_length)
{
    if (actual == NULL) return false;
    unsigned operator = form & ~STYLE_ATTRIBUTE_TEST_CASELESS;
    if (operator == STYLE_ATTRIBUTE_TEST_EXISTS) return true;
    return attribute_value_matches(
        (AttributeOperator) (operator - 1u), actual, actual_length, wanted,
        wanted_length, (form & STYLE_ATTRIBUTE_TEST_CASELESS) != 0);
}

static bool attribute_matches(lxb_dom_node_t *node, const char *text,
                              size_t length)
{
    trim(&text, &length);
    size_t name_end = skip_selector_identifier(text, length, 0);
    if (name_end == 0) return false;
    size_t name_length = 0, value_length = 0;
    char name[64];
    if (!decode_css_identifier(
            text, name_end, name, sizeof(name), &name_length)
        || name_length == 0) return false;
    for (size_t i = 0; i < name_length; i++) {
        name[i] = (char) tolower((unsigned char) name[i]);
    }
    bool exists = node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && style_element_has_attribute(
               node, (const lxb_char_t *) name, name_length);
    if (!exists) return false;
    unsigned form = 0;
    char wanted[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
    size_t wanted_length = 0;
    if (!style_attribute_identity_test_parse(text, length, &form, wanted,
                                             &wanted_length)) return false;
    if (form == STYLE_ATTRIBUTE_TEST_EXISTS) return true;
    const char *actual = style_element_attribute(node, name, &value_length);
    return style_attribute_identity_test_matches(
        form, wanted, wanted_length, actual == NULL ? "" : actual,
        value_length);
}

static bool style_selector_matches_internal(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *text, size_t length, size_t prepared_offset,
    bool prepared, unsigned functional_depth,
    unsigned relationship_depth,
    const lxb_dom_node_t *scope);

static bool custom_element_navigation_fallback_is_authoritative(
    lxb_dom_node_t *node)
{
    /* Do not expand an unhydrated mega-menu merely to make its light DOM
       visible.  Navigation component fallbacks intentionally reserve a
       compact header while hiding the raw link tree.  Content components,
       on the other hand, usually contain the only readable article/card
       copy and should degrade to that light DOM when author script is
       bounded away. */
    /* A compact header's brand and primary actions are useful fallback
       content, not a mega-menu. Reveal those named custom elements even when
       an unresolved header ancestor contains them; nested contextual-nav,
       menu, and dropdown components remain authoritatively hidden below. */
    if (node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
        size_t current_name_length = 0;
        const char *current_name = document_element_name(
            node, &current_name_length);
        static const char *interactive_terms[] = {
            "menu", "nav", "drawer", "dialog", "popover", "dropdown",
            "flyout"
        };
        static const char *essential_terms[] = {
            "brand", "logo", "search", "account", "cart"
        };
        if (current_name != NULL) {
            bool interactive = false;
            for (size_t i = 0;
                 i < sizeof(interactive_terms) / sizeof(interactive_terms[0]);
                 i++) {
                size_t term_length = strlen(interactive_terms[i]);
                for (size_t at = 0;
                     at + term_length <= current_name_length; at++) {
                    bool left_boundary = at == 0
                        || current_name[at - 1] == '-';
                    bool right_boundary = at + term_length
                                              == current_name_length
                        || current_name[at + term_length] == '-';
                    if (left_boundary && right_boundary
                        && memcmp(current_name + at, interactive_terms[i],
                                  term_length) == 0) {
                        interactive = true;
                        break;
                    }
                }
                if (interactive) break;
            }
            for (size_t i = 0;
                 !interactive
                 && i < sizeof(essential_terms) / sizeof(essential_terms[0]);
                 i++) {
                size_t term_length = strlen(essential_terms[i]);
                for (size_t at = 0;
                     at + term_length <= current_name_length; at++) {
                    bool left_boundary = at == 0
                        || current_name[at - 1] == '-';
                    bool right_boundary = at + term_length
                                              == current_name_length
                        || current_name[at + term_length] == '-';
                    if (left_boundary && right_boundary
                        && memcmp(current_name + at, essential_terms[i],
                                  term_length) == 0) return false;
                }
            }
        }
    }
    for (unsigned depth = 0; node != NULL && depth < 32u;
         depth++, node = node->parent) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        size_t name_length = 0;
        const char *name = document_element_name(node, &name_length);
        static const char *navigation_terms[] = {
            "header", "nav", "menu", "dropdown"
        };
        if (name != NULL) {
            for (size_t i = 0;
                 i < sizeof(navigation_terms) / sizeof(navigation_terms[0]);
                 i++) {
                size_t term_length = strlen(navigation_terms[i]);
                for (size_t at = 0; at + term_length <= name_length; at++) {
                    if (memcmp(name + at, navigation_terms[i], term_length)
                            == 0) return true;
                }
            }
        }
        size_t role_length = 0;
        const char *role = document_attribute(node, "role", &role_length);
        if ((role_length == 10 && memcmp(role, "navigation", 10) == 0)
            || (role_length == 6 && memcmp(role, "banner", 6) == 0)
            || (role_length == 4 && memcmp(role, "menu", 4) == 0)) {
            return true;
        }
    }
    return false;
}



const StylePseudoAttribute style_pseudo_attributes[] = {
    {STYLE_FOCUS_MARKER, ":focus"},
    {"checked", ":checked"}, {"selected", ":checked"},
    {"disabled", ":disabled"}, {"disabled", ":enabled"},
    {"required", ":required"}, {"required", ":optional"},
    {"href", ":link"}, {"href", ":any-link"},
    {"open", ":open"}, {"open", ":modal"},
    {"data-tilefinch-modal", ":modal"},
    {"data-tilefinch-popover-open", ":popover-open"},
    {"data-tilefinch-popover-open", ":open"}
};
const size_t style_pseudo_attribute_count =
    sizeof(style_pseudo_attributes) / sizeof(style_pseudo_attributes[0]);

/* Classify once, testing only names of the same length. Candidate matching
   must not run every pseudo-class's string comparisons and state queries. */
StylePseudoKind style_pseudo_kind(const char *text, size_t length)
{
    switch (length) {
    case 2:
        if (memcmp(text, "is", 2) == 0) return STYLE_PSEUDO_IS;
        break;
    case 3:
        if (memcmp(text, "not", 3) == 0) return STYLE_PSEUDO_NOT;
        if (memcmp(text, "has", 3) == 0) return STYLE_PSEUDO_HAS;
        break;
    case 4:
        if (memcmp(text, "root", 4) == 0) return STYLE_PSEUDO_ROOT;
        if (memcmp(text, "link", 4) == 0) return STYLE_PSEUDO_LINK;
        if (memcmp(text, "host", 4) == 0) return STYLE_PSEUDO_HOST;
        if (memcmp(text, "open", 4) == 0) return STYLE_PSEUDO_OPEN;
        break;
    case 5:
        if (memcmp(text, "hover", 5) == 0) return STYLE_PSEUDO_INTERACTIVE;
        if (memcmp(text, "focus", 5) == 0) return STYLE_PSEUDO_FOCUS;
        if (memcmp(text, "scope", 5) == 0) return STYLE_PSEUDO_SCOPE;
        if (memcmp(text, "empty", 5) == 0) return STYLE_PSEUDO_EMPTY;
        if (memcmp(text, "where", 5) == 0) return STYLE_PSEUDO_IS;
        if (memcmp(text, "modal", 5) == 0) return STYLE_PSEUDO_MODAL;
        break;
    case 6:
        if (memcmp(text, "active", 6) == 0) return STYLE_PSEUDO_INTERACTIVE;
        break;
    case 7:
        if (memcmp(text, "visited", 7) == 0) return STYLE_PSEUDO_INTERACTIVE;
        if (memcmp(text, "defined", 7) == 0) return STYLE_PSEUDO_DEFINED;
        if (memcmp(text, "enabled", 7) == 0) return STYLE_PSEUDO_ENABLED;
        if (memcmp(text, "checked", 7) == 0) return STYLE_PSEUDO_CHECKED;
        break;
    case 8:
        if (memcmp(text, "-moz-any", 8) == 0) return STYLE_PSEUDO_IS;
        if (memcmp(text, "disabled", 8) == 0) return STYLE_PSEUDO_DISABLED;
        if (memcmp(text, "required", 8) == 0) return STYLE_PSEUDO_REQUIRED;
        if (memcmp(text, "optional", 8) == 0) return STYLE_PSEUDO_OPTIONAL;
        if (memcmp(text, "any-link", 8) == 0) return STYLE_PSEUDO_LINK;
        break;
    case 9:
        if (memcmp(text, "nth-child", 9) == 0) return STYLE_PSEUDO_NTH_CHILD;
        break;
    case 10:
        if (memcmp(text, "fullscreen", 10) == 0) return STYLE_PSEUDO_FULLSCREEN;
        if (memcmp(text, "last-child", 10) == 0) return STYLE_PSEUDO_LAST;
        if (memcmp(text, "only-child", 10) == 0) return STYLE_PSEUDO_ONLY_CHILD;
        break;
    case 11:
        if (memcmp(text, "first-child", 11) == 0) return STYLE_PSEUDO_FIRST;
        if (memcmp(text, "-webkit-any", 11) == 0) return STYLE_PSEUDO_IS;
        if (memcmp(text, "nth-of-type", 11) == 0) return STYLE_PSEUDO_NTH_TYPE;
        break;
    case 12:
        if (memcmp(text, "focus-within", 12) == 0) return STYLE_PSEUDO_FOCUS_WITHIN;
        if (memcmp(text, "last-of-type", 12) == 0) return STYLE_PSEUDO_LAST_TYPE;
        if (memcmp(text, "only-of-type", 12) == 0) return STYLE_PSEUDO_ONLY_TYPE;
        if (memcmp(text, "popover-open", 12) == 0) return STYLE_PSEUDO_POPOVER_OPEN;
        break;
    case 13:
        if (memcmp(text, "focus-visible", 13) == 0) return STYLE_PSEUDO_FOCUS;
        if (memcmp(text, "first-of-type", 13) == 0) return STYLE_PSEUDO_FIRST_TYPE;
        break;
    case 14:
        if (memcmp(text, "nth-last-child", 14) == 0) return STYLE_PSEUDO_NTH_LAST_CHILD;
        break;
    case 16:
        if (memcmp(text, "nth-last-of-type", 16) == 0) return STYLE_PSEUDO_NTH_LAST_TYPE;
        break;
    default: break;
    }
    return STYLE_PSEUDO_UNKNOWN;
}

bool style_selector_has_direct_never_match_pseudo(const char *selector,
                                                  size_t length)
{
    if (selector == NULL || length == 0
        || memchr(selector, ':', length) == NULL) {
        return false;
    }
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
        if (value == '\\' && at + 1u < length) {
            at++;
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
            StylePseudoKind kind =
                style_pseudo_kind(selector + name, name_length);
            if (kind == STYLE_PSEUDO_INTERACTIVE
                || kind == STYLE_PSEUDO_UNKNOWN) {
                return true;
            }
            if (end > at) at = end - 1u;
        }
    }
    return false;
}

static bool compound_matches_depth(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *text, size_t length, unsigned functional_depth,
    const lxb_dom_node_t *scope, const StyleMatchSubject *subject,
    bool probe_only);

static bool style_node_carries_focus(const Stylesheet *sheet,
                                     lxb_dom_node_t *node,
                                     lxb_dom_attr_id_t focus_id)
{
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    if (node->ns != LXB_NS_HTML)
        return style_node_has_focus_marker_cached(sheet, node);
    for (lxb_dom_attr_t *attr = lxb_dom_interface_element(node)->first_attr;
         attr != NULL; attr = attr->next) {
        if (attr->node.local_name == focus_id) return true;
    }
    return false;
}

/* The pre-order successor of `at` within `root`'s subtree, or NULL. */
static lxb_dom_node_t *style_focus_walk_next(lxb_dom_node_t *root,
                                             lxb_dom_node_t *at)
{
    if (at->first_child != NULL) return at->first_child;
    while (at != root && at->next == NULL) at = at->parent;
    return at == root ? NULL : at->next;
}

/* :focus-within from the window's memo: 1 or 0, or -1 to walk the subtree
   as before. Inside one relative-selector-cache window (the DOM does not
   change), candidates walk their subtrees until those walks have visited
   about as many nodes as the whole tree held last time; then one scan of
   the tree lists its focus-marked elements and every later candidate is an
   ancestry test. The scan never costs more than the walks already spent,
   and a window that resolves one node never reaches it. */
static int style_focus_within_memo(const Stylesheet *sheet,
                                   lxb_dom_node_t *node,
                                   lxb_dom_attr_id_t focus_id)
{
    if (sheet == NULL || sheet->relative_selector_cache_depth == 0
        || sheet->relative_selector_cache_epoch == 0) return -1;
    Stylesheet *memo = (Stylesheet *) sheet;
    if (memo->focus_within_epoch != sheet->relative_selector_cache_epoch) {
        memo->focus_within_epoch = sheet->relative_selector_cache_epoch;
        memo->focus_within_root = NULL;
        memo->focus_within_visits = 0;
    }
    if (memo->focus_within_root == NULL) {
        uint32_t threshold = memo->focus_within_tree_nodes > 1024u
            ? memo->focus_within_tree_nodes : 1024u;
        if (memo->focus_within_visits < threshold) {
            uint32_t visits = 0;
            int found = 0;
            for (lxb_dom_node_t *at = node; at != NULL;
                 at = style_focus_walk_next(node, at)) {
                visits++;
                if (style_node_carries_focus(sheet, at, focus_id)) {
                    found = 1;
                    break;
                }
            }
            memo->focus_within_visits = visits < UINT32_MAX
                    - memo->focus_within_visits
                ? memo->focus_within_visits + visits : UINT32_MAX;
            return found;
        }
        lxb_dom_node_t *root = node;
        while (root->parent != NULL) root = root->parent;
        uint32_t nodes = 0;
        memo->focus_within_root = root;
        memo->focus_within_count = 0;
        for (lxb_dom_node_t *at = root; at != NULL;
             at = style_focus_walk_next(root, at)) {
            if (nodes < UINT32_MAX) nodes++;
            if (!style_node_carries_focus(sheet, at, focus_id)
                || memo->focus_within_count == UINT8_MAX) continue;
            if (memo->focus_within_count == STYLE_FOCUS_WITHIN_MEMO_LIMIT)
                memo->focus_within_count = UINT8_MAX;
            else
                memo->focus_within_nodes[memo->focus_within_count++] = at;
        }
        memo->focus_within_tree_nodes = nodes;
    }
    if (memo->focus_within_count == UINT8_MAX) return -1;
    /* Template content and detached subtrees have another root. */
    const lxb_dom_node_t *root = node;
    while (root->parent != NULL) root = root->parent;
    if (root != memo->focus_within_root) return -1;
    for (size_t i = 0; i < memo->focus_within_count; i++) {
        for (const lxb_dom_node_t *at = memo->focus_within_nodes[i];
             at != NULL; at = at->parent) {
            if (at == node) return 1;
        }
    }
    return 0;
}

static bool node_or_descendant_has_focus(const Stylesheet *sheet,
                                         lxb_dom_node_t *node)
{
    if (node == NULL) return false;
    lxb_dom_document_t *document = node->owner_document;
    lxb_dom_attr_id_t focus_id = 0;
    bool html_fast = style_focus_override.node == NULL
        && document != NULL
        && document->type == LXB_DOM_DOCUMENT_DTYPE_HTML
        && document->attrs != NULL && document->attrs->entries != NULL;
    if (html_fast) {
        focus_id = style_focus_marker_id_for_doc(sheet, document);
        if (focus_id == 0) return false;
        int memo = style_focus_within_memo(sheet, node, focus_id);
        if (memo >= 0) return memo != 0;
    }
    lxb_dom_node_t *current = node;
    while (current != NULL) {
        if (html_fast) {
            if (current->type == LXB_DOM_NODE_TYPE_ELEMENT
                && current->ns == LXB_NS_HTML) {
                lxb_dom_element_t *el = lxb_dom_interface_element(current);
                for (lxb_dom_attr_t *attr = el->first_attr; attr != NULL;
                     attr = attr->next) {
                    if (attr->node.local_name == focus_id) return true;
                }
            } else if (style_node_has_focus_marker_cached(sheet, current)) {
                return true;
            }
        } else if (style_node_has_focus_marker_cached(sheet, current)) {
            return true;
        }
        if (current->first_child != NULL) {
            current = current->first_child;
            continue;
        }
        while (current != node && current->next == NULL) {
            current = current->parent;
        }
        if (current == node) break;
        current = current->next;
    }
    return false;
}

static bool nth_expression_matches(size_t index, const char *text,
                                   size_t length)
{
    trim(&text, &length);
    if (index == 0 || length == 0 || length >= 32) return false;
    char expression[32];
    size_t used = 0;
    for (size_t i = 0; i < length; i++) {
        if (isspace((unsigned char) text[i])) continue;
        expression[used++] = (char) tolower((unsigned char) text[i]);
    }
    expression[used] = '\0';
    if (strcmp(expression, "odd") == 0) return (index & 1u) != 0;
    if (strcmp(expression, "even") == 0) return (index & 1u) == 0;
    char *n = strchr(expression, 'n');
    if (n == NULL) {
        char *end = NULL;
        long expected = strtol(expression, &end, 10);
        return end != expression && *end == '\0' && expected > 0
               && index == (size_t) expected;
    }
    long coefficient = 1;
    if (n != expression) {
        if (n == expression + 1 && expression[0] == '-') coefficient = -1;
        else if (!(n == expression + 1 && expression[0] == '+')) {
            char saved = *n;
            *n = '\0';
            char *end = NULL;
            coefficient = strtol(expression, &end, 10);
            bool coefficient_valid = end == n;
            *n = saved;
            if (end == expression || !coefficient_valid) return false;
        }
    }
    char *tail = n + 1;
    long offset = 0;
    if (*tail != '\0') {
        char *end = NULL;
        offset = strtol(tail, &end, 10);
        if (end == tail || *end != '\0') return false;
    }
    long difference = (long) index - offset;
    if (coefficient == 0) return difference == 0;
    return difference % coefficient == 0 && difference / coefficient >= 0;
}

static size_t element_sibling_index(lxb_dom_node_t *node, bool same_type,
                                    bool from_end)
{
    size_t index = 1;
    size_t node_name_length = 0;
    const char *node_name = same_type
        ? document_element_name(node, &node_name_length) : NULL;
    for (lxb_dom_node_t *sibling = from_end ? node->next : node->prev;
         sibling != NULL; sibling = from_end ? sibling->next : sibling->prev) {
        if (sibling->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (same_type) {
            size_t sibling_name_length = 0;
            const char *sibling_name = document_element_name(
                sibling, &sibling_name_length);
            if (sibling_name == NULL || node_name == NULL
                || sibling_name_length != node_name_length
                || memcmp(sibling_name, node_name, node_name_length) != 0) {
                continue;
            }
        }
        index++;
    }
    return index;
}

size_t style_selector_list_option_end(const char *text, size_t length,
                                      size_t start)
{
    unsigned parentheses = 0, brackets = 0;
    char quote = 0;
    for (size_t at = start; at < length; at++) {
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
        else if (character == ',' && parentheses == 0 && brackets == 0) {
            return at;
        }
    }
    return length;
}

enum {
    FUNCTIONAL_ARGUMENT_EMPTY = 0,
    FUNCTIONAL_ARGUMENT_PREPARED,
    FUNCTIONAL_ARGUMENT_UNPREPARED
};

/* The prepared form of a selector-list argument stored in `sheet`, or NULL
   when it cannot be held (the caller then matches the text directly). */
static const StyleFunctionalArgument *functional_argument_prepared(
    const Stylesheet *const_sheet, const char *text, size_t length)
{
    if (const_sheet == NULL || length == 0 || length > UINT16_MAX)
        return NULL;
    /* A memo only; see the field comment in Stylesheet. */
    Stylesheet *sheet = (Stylesheet *) const_sheet;
    if (sheet->functional_argument_generation != sheet->build_generation) {
        memset(sheet->functional_arguments, 0,
               sizeof(sheet->functional_arguments));
        sheet->functional_option_count = 0;
        sheet->functional_argument_generation = sheet->build_generation;
    }
    /* Generated rule families repeat the same long argument at different
       addresses. Probe by content; the stored spans are relative to the
       argument, so exact matches can share them across rules. */
    size_t slot = (length * 7u + (unsigned char) text[0]
                   + (unsigned char) text[length / 2] * 3u
                   + (unsigned char) text[length - 1] * 11u)
        % STYLE_FUNCTIONAL_ARGUMENT_CAPACITY;
    StyleFunctionalArgument *entry = NULL;
    for (size_t probe = 0; probe < STYLE_FUNCTIONAL_ARGUMENT_CAPACITY;
         probe++) {
        StyleFunctionalArgument *candidate = &sheet->functional_arguments[
            (slot + probe) % STYLE_FUNCTIONAL_ARGUMENT_CAPACITY];
        if (candidate->state == FUNCTIONAL_ARGUMENT_EMPTY) {
            entry = candidate;
            break;
        }
        if (candidate->length == length
            && (candidate->text == text
                || memcmp(candidate->text, text, length) == 0)) {
            return candidate->state == FUNCTIONAL_ARGUMENT_PREPARED
                ? candidate : NULL;
        }
    }
    if (entry == NULL) return NULL;
    /* Only check ownership on admission. A caller's temporary selector
       may hit a stored key but must never become one. */
    const StyleTextChunk *chunk = sheet->selector_chunks;
    for (; chunk != NULL; chunk = chunk->next) {
        uintptr_t offset = (uintptr_t) text - (uintptr_t) chunk->data;
        if (offset < chunk->used && length <= chunk->used - offset) break;
    }
    if (chunk == NULL) return NULL;
    entry->text = text;
    entry->length = (uint16_t) length;
    entry->first_option = sheet->functional_option_count;
    entry->option_count = 0;
    entry->state = FUNCTIONAL_ARGUMENT_UNPREPARED;
    /* The same option split as the direct text path below. */
    for (size_t at = 0; at < length;) {
        size_t end = style_selector_list_option_end(text, length, at);
        const char *option = text + at;
        size_t option_length = end - at;
        trim(&option, &option_length);
        at = end + (end < length);
        if (option_length == 0) continue;
        if (sheet->functional_option_count
                >= STYLE_FUNCTIONAL_OPTION_CAPACITY
            || entry->option_count == UINT8_MAX) {
            sheet->functional_option_count = entry->first_option;
            return NULL;
        }
        size_t rightmost = SIZE_MAX, key_offset = 0, key_length = 0;
        SelectorType key_type = SELECTOR_TAG;
        style_selector_prepare_complex(option, option_length, &rightmost,
                                       &key_type, &key_offset, &key_length);
        sheet->functional_options[sheet->functional_option_count++] =
            (StyleFunctionalOption) {
                .offset = (uint16_t) (option - text),
                .length = (uint16_t) option_length,
                .rightmost = rightmost == SIZE_MAX
                    ? UINT16_MAX : (uint16_t) rightmost,
                .key_offset = (uint16_t) key_offset,
                .key_length = (uint8_t) key_length,
                .key_type = (uint8_t) key_type
            };
        entry->option_count++;
    }
    entry->state = FUNCTIONAL_ARGUMENT_PREPARED;
    return entry;
}

static bool selector_list_matches_node(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *text, size_t length, unsigned functional_depth,
    const lxb_dom_node_t *scope);

/* Whether `node` is under a scope's start with no limit in between
   (STYLE_SCOPE_LIMIT_MARK). */
__attribute__((noinline))
static bool style_scope_limit_matches(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *text, size_t length, unsigned functional_depth,
    const lxb_dom_node_t *scope)
{
    size_t start = sizeof(STYLE_SCOPE_LIMIT_MARK) - 1u;
    size_t start_end = style_selector_list_option_end(text, length, start);
    size_t limit = start_end + (start_end < length);
    size_t limit_end = style_selector_list_option_end(text, length, limit);
    unsigned depth = 0;
    for (lxb_dom_node_t *at = node;
         at != NULL && at->type == LXB_DOM_NODE_TYPE_ELEMENT
             && depth < STYLE_RELATIVE_SELECTOR_DEPTH_LIMIT;
         at = at->parent, depth++) {
        if (!style_selector_cooperate_visit(sheet, at)) return false;
        if (selector_list_matches_node(sheet, at, text + start,
                start_end - start, functional_depth + 1u, scope)) return true;
        if (selector_list_matches_node(sheet, at, text + limit,
                limit_end - limit, functional_depth + 1u, scope)) return false;
    }
    return false;
}

static bool selector_list_matches_node(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *text, size_t length, unsigned functional_depth,
    const lxb_dom_node_t *scope)
{
    if (functional_depth >= 8) return false;
    if (length > sizeof(STYLE_SCOPE_LIMIT_MARK) - 1u
        && memcmp(text, STYLE_SCOPE_LIMIT_MARK,
                  sizeof(STYLE_SCOPE_LIMIT_MARK) - 1u) == 0)
        return style_scope_limit_matches(sheet, node, text, length,
                                         functional_depth, scope);
    const StyleFunctionalArgument *prepared =
        functional_argument_prepared(sheet, text, length);
    if (prepared != NULL) {
        /* Matching is immutable for the same scope as compiled results.
           UINT16_MAX is not a program address. Use it to share a list's
           raw answer (before :not inversion) across different programs. */
        StyleAncestorBloomCache *cache =
            scope != NULL || sheet->resolve_scratch == NULL ? NULL
                : sheet->resolve_scratch->ancestor_bloom_cache;
        StyleSelectorResultCacheEntry *memo = NULL;
        uint32_t index = (uint32_t) (prepared - sheet->functional_arguments);
        if (cache != NULL && cache->results != NULL) {
            size_t slot = (((uintptr_t) node >> 4) ^ (index * 2654435761u))
                & (STYLE_SELECTOR_RESULT_CACHE_CAPACITY - 1u);
            memo = &cache->results[slot];
            if (memo->node == node && memo->instruction == UINT16_MAX
                && memo->rule_index == index && memo->depth == functional_depth)
                return memo->matched;
        }
        /* Each option's fast key rejects an element the full matcher would
           reject, and matching starts at its located rightmost compound. */
        StyleMatchSubject subject;
        bool subject_ready = false, matched = false;
        for (size_t i = 0; i < prepared->option_count; i++) {
            const StyleFunctionalOption *option =
                &sheet->functional_options[prepared->first_option + i];
            if (option->key_length != 0) {
                if (!subject_ready) {
                    style_match_subject_prepare(node, &subject);
                    subject_ready = true;
                }
                const char *key = text + option->offset + option->key_offset;
                bool keyed;
                if (option->key_type == SELECTOR_ID) {
                    keyed = subject.id != NULL
                        && subject.id_length == option->key_length
                        && memcmp(subject.id, key, option->key_length) == 0;
                } else if (option->key_type == SELECTOR_CLASS) {
                    keyed = style_subject_has_class(
                        sheet, &subject, key, option->key_length);
                } else {
                    keyed = style_subject_tag_matches(
                        &subject, key, option->key_length);
                }
                if (!keyed) continue;
            }
            bool located = option->rightmost != UINT16_MAX;
            if (style_selector_matches_internal(
                    sheet, node, text + option->offset, option->length,
                    located ? option->rightmost : 0, located,
                    functional_depth, 0, scope)) {
                matched = true;
                break;
            }
        }
        if (memo != NULL && !sheet->selector_cooperate_cancelled)
            *memo = (StyleSelectorResultCacheEntry) {
                node, index, UINT16_MAX, (uint8_t) functional_depth, matched
            };
        return matched;
    }
    for (size_t at = 0; at < length;) {
        size_t end = style_selector_list_option_end(text, length, at);
        const char *option = text + at;
        size_t option_length = end - at;
        trim(&option, &option_length);
        if (option_length != 0
            && style_selector_matches_internal(
                sheet, node, option, option_length, 0, false,
                functional_depth, 0, scope)) return true;
        at = end + (end < length);
    }
    return false;
}

typedef struct {
    size_t visits;
    bool exhausted;
} RelativeSelectorWalk;


void style_relative_selector_cache_begin(Stylesheet *sheet)
{
    if (sheet == NULL) return;
    if (sheet->relative_selector_cache_depth != 0) {
        if (sheet->relative_selector_cache_depth != UINT8_MAX) {
            sheet->relative_selector_cache_depth++;
        }
        return;
    }
    sheet->relative_selector_cache_depth = 1;
    sheet->relative_selector_cache_epoch++;
    if (sheet->relative_selector_cache_epoch == 0) {
        memset(sheet->relative_selector_cache, 0,
               sizeof(sheet->relative_selector_cache));
        sheet->focus_within_epoch = 0;
        sheet->relative_selector_cache_epoch = 1;
    }
}

void style_relative_selector_cache_end(Stylesheet *sheet)
{
    if (sheet != NULL && sheet->relative_selector_cache_depth != 0) {
        sheet->relative_selector_cache_depth--;
    }
}

static uint32_t relative_selector_hash(const char *text, size_t length)
{
    return style_fnv1a(STYLE_FNV1A_SEED, text, length, false);
}

static StyleRelativeSelectorCacheEntry *relative_selector_cache_entry(
    const Stylesheet *sheet, lxb_dom_node_t *anchor,
    size_t length, unsigned functional_depth,
    const lxb_dom_node_t *scope, uint32_t hash)
{
    if (sheet == NULL || sheet->relative_selector_cache_depth == 0
        || sheet->relative_selector_cache_epoch == 0
        || length > UINT16_MAX || functional_depth > UINT8_MAX) return NULL;
    uintptr_t identity = (uintptr_t) anchor ^ ((uintptr_t) scope >> 4);
    size_t slot = (hash ^ (uint32_t) identity
                   ^ (uint32_t) (identity >> 16))
                  % STYLE_RELATIVE_SELECTOR_CACHE_CAPACITY;
    return &((Stylesheet *) sheet)->relative_selector_cache[slot];
}

static bool relative_selector_matches_from(
    const Stylesheet *sheet, lxb_dom_node_t *anchor,
    const char *text, size_t length, unsigned functional_depth,
    unsigned tree_depth, RelativeSelectorWalk *walk,
    const lxb_dom_node_t *scope);

static bool relative_candidate_matches(
    const Stylesheet *sheet, lxb_dom_node_t *candidate,
    const char *compound, size_t compound_length,
    const char *remainder, size_t remainder_length,
    unsigned functional_depth, unsigned tree_depth,
    RelativeSelectorWalk *walk, const lxb_dom_node_t *scope)
{
    if (candidate == NULL || walk == NULL || walk->exhausted) return false;
    if (walk->visits >= STYLE_RELATIVE_SELECTOR_VISIT_LIMIT) {
        walk->exhausted = true;
        return false;
    }
    walk->visits++;
    STYLE_SELECTOR_COUNT(sheet, selector_descendant_visits, 1);
    /* The no-layout preparation path has no outer node-yield cadence.
       Keep these extra polls out of a layout context's charged work quota. */
    if (sheet != NULL && sheet->selector_cooperate == NULL)
        (void) style_selector_cooperate_visit(sheet, candidate);
    if (candidate->type != LXB_DOM_NODE_TYPE_ELEMENT
        || !compound_matches_depth(
            sheet, candidate, compound, compound_length,
            functional_depth, scope, NULL, true)) return false;
    if (remainder_length == 0) return true;
    return relative_selector_matches_from(
        sheet, candidate, remainder, remainder_length,
        functional_depth, tree_depth, walk, scope);
}

static bool relative_descendant_matches(
    const Stylesheet *sheet, lxb_dom_node_t *anchor,
    const char *compound, size_t compound_length,
    const char *remainder, size_t remainder_length,
    unsigned functional_depth, unsigned tree_depth,
    RelativeSelectorWalk *walk, const lxb_dom_node_t *scope)
{
    if (anchor == NULL || walk == NULL || walk->exhausted
        || tree_depth >= STYLE_RELATIVE_SELECTOR_DEPTH_LIMIT) return false;
    for (lxb_dom_node_t *child = anchor->first_child;
         child != NULL; child = child->next) {
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (relative_candidate_matches(
                sheet, child, compound, compound_length,
                remainder, remainder_length, functional_depth,
                tree_depth + 1u, walk, scope)) return true;
        if (relative_descendant_matches(
                sheet, child, compound, compound_length,
                remainder, remainder_length, functional_depth,
                tree_depth + 1u, walk, scope)) return true;
        if (walk->exhausted) return false;
    }
    return false;
}

static bool relative_selector_matches_from(
    const Stylesheet *sheet, lxb_dom_node_t *anchor,
    const char *text, size_t length, unsigned functional_depth,
    unsigned tree_depth, RelativeSelectorWalk *walk,
    const lxb_dom_node_t *scope)
{
    trim(&text, &length);
    if (anchor == NULL || length == 0 || functional_depth >= 8
        || tree_depth >= STYLE_RELATIVE_SELECTOR_DEPTH_LIMIT
        || walk == NULL || walk->exhausted) return false;
    char relation = ' ';
    if (text[0] == '>' || text[0] == '+' || text[0] == '~') {
        relation = text[0];
        text++;
        length--;
        trim(&text, &length);
        if (length == 0) return false;
    }
    unsigned parentheses = 0, brackets = 0;
    char quote = 0;
    size_t split = length;
    for (size_t at = 0; at < length; at++) {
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
                 && (character == '>' || character == '+'
                     || character == '~'
                     || isspace((unsigned char) character))) {
            split = at;
            break;
        }
    }
    const char *compound = text;
    size_t compound_length = split;
    trim(&compound, &compound_length);
    if (compound_length == 0) return false;
    const char *remainder = text + split;
    size_t remainder_length = length - split;
    trim(&remainder, &remainder_length);

    if (relation == '>') {
        for (lxb_dom_node_t *child = anchor->first_child;
             child != NULL; child = child->next) {
            if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
            if (relative_candidate_matches(
                    sheet, child, compound, compound_length,
                    remainder, remainder_length, functional_depth,
                    tree_depth + 1u, walk, scope)) return true;
        }
        return false;
    }
    if (relation == '+') {
        lxb_dom_node_t *sibling = anchor->next;
        while (sibling != NULL
               && sibling->type != LXB_DOM_NODE_TYPE_ELEMENT) {
            sibling = sibling->next;
        }
        return relative_candidate_matches(
            sheet, sibling, compound, compound_length,
            remainder, remainder_length, functional_depth,
            tree_depth, walk, scope);
    }
    if (relation == '~') {
        for (lxb_dom_node_t *sibling = anchor->next;
             sibling != NULL; sibling = sibling->next) {
            if (sibling->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
            STYLE_SELECTOR_COUNT(sheet, selector_sibling_visits, 1);
            if (!style_selector_cooperate_visit(sheet, sibling)) return false;
            if (relative_candidate_matches(
                    sheet, sibling, compound, compound_length,
                    remainder, remainder_length, functional_depth,
                    tree_depth, walk, scope)) return true;
            if (walk->exhausted) return false;
        }
        return false;
    }
    return relative_descendant_matches(
        sheet, anchor, compound, compound_length,
        remainder, remainder_length, functional_depth,
        tree_depth, walk, scope);
}

static bool relative_selector_list_matches(
    const Stylesheet *sheet, lxb_dom_node_t *anchor,
    const char *text, size_t length, unsigned functional_depth,
    const lxb_dom_node_t *scope)
{
    if (functional_depth >= 8) return false;
    STYLE_SELECTOR_COUNT(sheet, selector_relative_queries, 1);
    /* A single pseudo that the compound matcher never accepts cannot
       justify walking a subtree. Do not prune alternatives of a list:
       they share the same visit limit. */
    if (length > 1 && text[0] == ':') {
        size_t end = 1;
        while (end < length && name_character(text[end])) end++;
        if (end == length) {
            StylePseudoKind kind = style_pseudo_kind(text + 1, length - 1);
            if (kind == STYLE_PSEUDO_UNKNOWN || kind == STYLE_PSEUDO_INTERACTIVE)
                return false;
        }
    }
    uint32_t hash = relative_selector_hash(text, length);
    StyleRelativeSelectorCacheEntry *cached =
        relative_selector_cache_entry(
            sheet, anchor, length, functional_depth, scope, hash);
    if (cached != NULL
        && cached->epoch == sheet->relative_selector_cache_epoch
        && cached->hash == hash && cached->length == length
        && cached->functional_depth == functional_depth
        && cached->anchor == anchor && cached->scope == scope
        && cached->text != NULL
        && memcmp(cached->text, text, length) == 0) {
        STYLE_SELECTOR_COUNT(sheet, selector_relative_cache_hits, 1);
        return cached->matched;
    }
    STYLE_SELECTOR_COUNT(sheet, selector_relative_walks, 1);
    RelativeSelectorWalk walk = {0};
    bool matched = false;
    for (size_t at = 0; at < length;) {
        size_t end = style_selector_list_option_end(text, length, at);
        const char *option = text + at;
        size_t option_length = end - at;
        trim(&option, &option_length);
        if (option_length != 0
            && relative_selector_matches_from(
                sheet, anchor, option, option_length,
                functional_depth, 0, &walk, scope)) {
            matched = true;
            break;
        }
        if (walk.exhausted) break;
        at = end + (end < length);
    }
    STYLE_SELECTOR_COUNT(sheet, selector_relative_visits, walk.visits);
    if (sheet != NULL
        && walk.visits > sheet->selector_relative_max_visits) {
        ((Stylesheet *) sheet)->selector_relative_max_visits = walk.visits;
    }
    if (walk.exhausted) {
        STYLE_SELECTOR_COUNT(sheet, selector_relative_exhaustions, 1);
    }
    if (cached != NULL) {
        *cached = (StyleRelativeSelectorCacheEntry) {
            .text = text,
            .anchor = anchor,
            .scope = scope,
            .epoch = sheet->relative_selector_cache_epoch,
            .hash = hash,
            .length = (uint16_t) length,
            .functional_depth = (uint8_t) functional_depth,
            .matched = matched
        };
    }
    return matched;
}

static size_t nth_of_separator(const char *text, size_t length)
{
    unsigned parentheses = 0, brackets = 0;
    char quote = 0;
    for (size_t at = 0; at + 1 < length; at++) {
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
            if (word + 2 <= length
                && (text[word] == 'o' || text[word] == 'O')
                && (text[word + 1] == 'f' || text[word + 1] == 'F')
                && word + 2 < length
                && isspace((unsigned char) text[word + 2])) {
                return at;
            }
        }
    }
    return length;
}

static size_t filtered_sibling_index(
    const Stylesheet *sheet, lxb_dom_node_t *node, bool from_end,
    const char *filter, size_t filter_length, unsigned functional_depth,
    const lxb_dom_node_t *scope)
{
    if (!selector_list_matches_node(
            sheet, node, filter, filter_length, functional_depth,
            scope)) return 0;
    size_t index = 1;
    for (lxb_dom_node_t *sibling = from_end ? node->next : node->prev;
         sibling != NULL; sibling = from_end ? sibling->next : sibling->prev) {
        if (sibling->type == LXB_DOM_NODE_TYPE_ELEMENT
            && selector_list_matches_node(
                sheet, sibling, filter, filter_length,
                functional_depth, scope)) index++;
    }
    return index;
}

/* Pseudo-classes that take no argument, evaluated identically by the
   string matcher and the compiled STYLE_SELECTOR_PSEUDO instruction. The
   caller has already rejected unknown and interactive kinds. */
static bool simple_pseudo_matches(const Stylesheet *sheet,
                                  lxb_dom_node_t *node, StylePseudoKind kind,
                                  const lxb_dom_node_t *scope)
{
    switch (kind) {
    case STYLE_PSEUDO_FOCUS:
        return style_node_has_focus_marker_cached(sheet, node);
    case STYLE_PSEUDO_FOCUS_WITHIN:
        return node_or_descendant_has_focus(sheet, node);
    case STYLE_PSEUDO_FULLSCREEN:
        return sheet != NULL && sheet->fullscreen_node == node;
    case STYLE_PSEUDO_ROOT:
        return style_tag_is_id(node, LXB_TAG_HTML, "html");
    case STYLE_PSEUDO_SCOPE:
        if (scope != NULL) return node == scope;
        return style_tag_is_id(node, LXB_TAG_HTML, "html");
    case STYLE_PSEUDO_HOST:
        return document_shadow_carrier_of_host(node) != NULL;
    case STYLE_PSEUDO_DEFINED: {
        lxb_dom_element_t *element = lxb_dom_interface_element(node);
        bool built_in = node->local_name >= LXB_TAG__BEGIN
                        && node->local_name < LXB_TAG__LAST_ENTRY;
        return built_in
            || element->custom_state == LXB_DOM_ELEMENT_CUSTOM_STATE_CUSTOM;
    }
    case STYLE_PSEUDO_FIRST:
        for (lxb_dom_node_t *sibling = node->prev; sibling != NULL;
             sibling = sibling->prev) {
            if (sibling->type == LXB_DOM_NODE_TYPE_ELEMENT) return false;
        }
        return true;
    case STYLE_PSEUDO_LAST:
        for (lxb_dom_node_t *sibling = node->next; sibling != NULL;
             sibling = sibling->next) {
            if (sibling->type == LXB_DOM_NODE_TYPE_ELEMENT) return false;
        }
        return true;
    case STYLE_PSEUDO_FIRST_TYPE:
        return element_sibling_index(node, true, false) == 1;
    case STYLE_PSEUDO_LAST_TYPE:
        return element_sibling_index(node, true, true) == 1;
    case STYLE_PSEUDO_ONLY_TYPE:
        return element_sibling_index(node, true, false) == 1
            && element_sibling_index(node, true, true) == 1;
    case STYLE_PSEUDO_ONLY_CHILD:
        return element_sibling_index(node, false, false) == 1
            && element_sibling_index(node, false, true) == 1;
    case STYLE_PSEUDO_DISABLED:
    case STYLE_PSEUDO_ENABLED: {
        STYLE_SELECTOR_COUNT(sheet, selector_pseudo_state_checks, 1);
        bool form_control;
        if (node->ns == LXB_NS_HTML) {
            switch (node->local_name) {
            case LXB_TAG_BUTTON:
            case LXB_TAG_INPUT:
            case LXB_TAG_SELECT:
            case LXB_TAG_TEXTAREA:
            case LXB_TAG_OPTION:
            case LXB_TAG_OPTGROUP:
            case LXB_TAG_FIELDSET:
                form_control = true;
                break;
            default:
                form_control = false;
                break;
            }
        } else {
            form_control = style_tag_is(node, "button")
                || style_tag_is(node, "input")
                || style_tag_is(node, "select")
                || style_tag_is(node, "textarea")
                || style_tag_is(node, "option")
                || style_tag_is(node, "optgroup")
                || style_tag_is(node, "fieldset");
        }
        if (!form_control) return false;
        bool disabled = style_node_effectively_disabled(node);
        return kind == STYLE_PSEUDO_DISABLED ? disabled : !disabled;
    }
    case STYLE_PSEUDO_REQUIRED:
    case STYLE_PSEUDO_OPTIONAL: {
        STYLE_SELECTOR_COUNT(sheet, selector_pseudo_state_checks, 1);
        bool requireable;
        if (node->ns == LXB_NS_HTML) {
            requireable = node->local_name == LXB_TAG_INPUT
                || node->local_name == LXB_TAG_SELECT
                || node->local_name == LXB_TAG_TEXTAREA;
        } else {
            requireable = style_tag_is(node, "input")
                || style_tag_is(node, "select")
                || style_tag_is(node, "textarea");
        }
        if (!requireable) return false;
        bool required = style_element_has_builtin_attr(
            node, LXB_DOM_ATTR_REQUIRED, "required", 8);
        return kind == STYLE_PSEUDO_REQUIRED ? required : !required;
    }
    case STYLE_PSEUDO_CHECKED:
        if (style_tag_is_id(node, LXB_TAG_INPUT, "input")) {
            return document_control_checked(node);
        }
        if (style_tag_is_id(node, LXB_TAG_OPTION, "option")) {
            return style_element_has_builtin_attr(
                node, LXB_DOM_ATTR_SELECTED, "selected", 8);
        }
        return false;
    case STYLE_PSEUDO_LINK:
        return (style_tag_is_id(node, LXB_TAG_A, "a")
                || style_tag_is_id(node, LXB_TAG_AREA, "area"))
            && style_element_has_builtin_attr(
                   node, LXB_DOM_ATTR_HREF, "href", 4);
    case STYLE_PSEUDO_POPOVER_OPEN:
        STYLE_SELECTOR_COUNT(sheet, selector_pseudo_state_checks, 1);
        return style_element_has_state_attr(
            sheet, node, STYLE_STATE_ATTR_POPOVER_OPEN);
    case STYLE_PSEUDO_MODAL:
        STYLE_SELECTOR_COUNT(sheet, selector_pseudo_state_checks, 1);
        return style_tag_is_id(node, LXB_TAG_DIALOG, "dialog")
            && style_element_has_state_attr(sheet, node,
                                            STYLE_STATE_ATTR_OPEN)
            && style_element_has_state_attr(sheet, node,
                                            STYLE_STATE_ATTR_MODAL);
    case STYLE_PSEUDO_OPEN:
        STYLE_SELECTOR_COUNT(sheet, selector_pseudo_state_checks, 1);
        return style_element_has_state_attr(sheet, node,
                                            STYLE_STATE_ATTR_OPEN)
            || style_element_has_state_attr(
                   sheet, node, STYLE_STATE_ATTR_POPOVER_OPEN);
    case STYLE_PSEUDO_EMPTY:
        for (lxb_dom_node_t *child = node->first_child;
             child != NULL; child = child->next) {
            if (child->type == LXB_DOM_NODE_TYPE_ELEMENT) return false;
            if (child->type == LXB_DOM_NODE_TYPE_TEXT) {
                size_t child_length = 0;
                const char *child_text = document_text_data(
                    child, &child_length);
                if (child_text != NULL && child_length != 0) return false;
            }
        }
        return true;
    default:
        return true;
    }
}

static bool compound_matches_depth(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *text, size_t length, unsigned functional_depth,
    const lxb_dom_node_t *scope, const StyleMatchSubject *subject,
    bool probe_only)
{
    STYLE_SELECTOR_COUNT(sheet, selector_compound_calls, 1);
    trim(&text, &length);
    if (functional_depth >= 8 || length == 0 || node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    /* The compiled caller already prepared this exact element. General
       functional selectors prepare it lazily only for tag/ID/class tests;
       pseudo-only compounds need neither class nor ID attribute reads. */
    StyleMatchSubject local_subject = {0};
    size_t at = 0;
    if (text[at] == '*') at++;
    else if (name_character(text[at]) || text[at] == '\\') {
        if (subject == NULL) {
            style_match_subject_prepare(node, &local_subject);
            subject = &local_subject;
        }
        size_t end = skip_selector_identifier(text, length, at);
        char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
        size_t wanted_length = 0;
        const char *wanted = style_identifier_span(text + at, end - at,
            scratch, sizeof(scratch), &wanted_length);
        if (wanted == NULL
            || !style_subject_tag_matches(subject, wanted, wanted_length)) {
            return false;
        }
        at = end;
    }
    while (at < length) {
        if (subject == NULL && (text[at] == '.' || text[at] == '#')) {
            style_match_subject_prepare(node, &local_subject);
            subject = &local_subject;
        }
        if (text[at] == '.') {
            at++;
            size_t end = skip_selector_identifier(text, length, at);
            if (end == at) return false;
            char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
            size_t wanted_length = 0;
            const char *wanted = style_identifier_span(text + at, end - at,
                scratch, sizeof(scratch), &wanted_length);
            if (wanted == NULL
                || wanted_length == 0
                || !style_subject_has_class_mode(
                    sheet, subject, wanted, wanted_length, probe_only)) {
                return false;
            }
            at = end;
        } else if (text[at] == '#') {
            at++;
            size_t end = skip_selector_identifier(text, length, at);
            if (end == at) return false;
            char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
            size_t wanted_length = 0;
            const char *wanted = style_identifier_span(text + at, end - at,
                scratch, sizeof(scratch), &wanted_length);
            if (wanted == NULL
                || subject->id == NULL
                || subject->id_length != wanted_length
                || memcmp(subject->id, wanted, wanted_length) != 0) {
                return false;
            }
            at = end;
        } else if (text[at] == '[') {
            STYLE_SELECTOR_COUNT(sheet, selector_attribute_checks, 1);
            size_t end = at + 1;
            char quote = 0;
            while (end < length) {
                if (text[end] == '\\' && end + 1 < length) end++;
                else if (quote != 0) { if (text[end] == quote) quote = 0; }
                else if (text[end] == '\'' || text[end] == '"') quote = text[end];
                else if (text[end] == ']') break;
                end++;
            }
            if (end == length || !attribute_matches(node, text + at + 1,
                                                     end - at - 1)) return false;
            at = end + 1;
        } else if (text[at] == ':') {
            STYLE_SELECTOR_COUNT(sheet, selector_pseudo_checks, 1);
            if (at + 1 < length && text[at + 1] == ':') return false;
            size_t end = ++at;
            while (end < length && name_character(text[end])) end++;
            StylePseudoKind kind = style_pseudo_kind(text + at, end - at);
            if (kind == STYLE_PSEUDO_UNKNOWN || kind == STYLE_PSEUDO_INTERACTIVE) {
                return false;
            }
            if (!simple_pseudo_matches(sheet, node, kind, scope)) return false;
            bool not_pseudo = kind == STYLE_PSEUDO_NOT;
            bool is_pseudo = kind == STYLE_PSEUDO_IS;
            bool has_pseudo = kind == STYLE_PSEUDO_HAS;
            bool nth_child_pseudo = kind == STYLE_PSEUDO_NTH_CHILD;
            bool nth_type_pseudo = kind == STYLE_PSEUDO_NTH_TYPE;
            bool nth_last_child_pseudo = kind == STYLE_PSEUDO_NTH_LAST_CHILD;
            bool nth_last_type_pseudo = kind == STYLE_PSEUDO_NTH_LAST_TYPE;
            at = end;
            bool nth_pseudo = nth_child_pseudo || nth_type_pseudo
                              || nth_last_child_pseudo
                              || nth_last_type_pseudo;
            if (nth_pseudo
                && (at >= length || text[at] != '(')) return false;
            if (at < length && text[at] == '(') {
                int depth = 1;
                size_t close = ++at;
                if (length - at >= 32) {
                    const char *end = memchr(text + at, ')', length - at);
                    if (end == NULL) return false;
                    if (!memchr(text + at, '(', (size_t) (end - (text + at))))
                        close = (size_t) (end - text);
                }
                while (close < length && depth != 0) {
                    if (text[close] == '(') depth++;
                    else if (text[close] == ')') depth--;
                    if (depth != 0) close++;
                }
                if (depth != 0) return false;
                if (nth_pseudo) {
                    bool same_type = nth_type_pseudo || nth_last_type_pseudo;
                    bool from_end = nth_last_child_pseudo
                                    || nth_last_type_pseudo;
                    const char *expression = text + at;
                    size_t expression_length = close - at;
                    size_t of = same_type ? expression_length
                        : nth_of_separator(expression, expression_length);
                    size_t index = 0;
                    if (of < expression_length) {
                        const char *filter = expression + of;
                        size_t filter_length = expression_length - of;
                        while (filter_length != 0
                               && isspace((unsigned char) *filter)) {
                            filter++;
                            filter_length--;
                        }
                        if (filter_length < 2
                            || tolower((unsigned char) filter[0]) != 'o'
                            || tolower((unsigned char) filter[1]) != 'f') {
                            return false;
                        }
                        filter += 2;
                        filter_length -= 2;
                        trim(&filter, &filter_length);
                        if (filter_length == 0) return false;
                        index = filtered_sibling_index(
                            sheet, node, from_end, filter, filter_length,
                            functional_depth + 1u, scope);
                        expression_length = of;
                    } else {
                        index = element_sibling_index(
                            node, same_type, from_end);
                    }
                    if (!nth_expression_matches(
                            index, expression, expression_length)) {
                        return false;
                    }
                    at = close + 1;
                    continue;
                }
                const char *functional_text = text + at;
                size_t functional_length = close - at;
                trim(&functional_text, &functional_length);
                bool suppress_unresolved_hiding = false;
                if (not_pseudo && sheet != NULL
                    && sheet->static_custom_element_fallback
                    && span_equal(functional_text, functional_length,
                                  ":defined")) {
                    lxb_dom_element_t *element =
                        lxb_dom_interface_element(node);
                    bool built_in = node->local_name >= LXB_TAG__BEGIN
                        && node->local_name < LXB_TAG__LAST_ENTRY;
                    suppress_unresolved_hiding = !built_in
                        && element->custom_state
                            != LXB_DOM_ELEMENT_CUSTOM_STATE_CUSTOM
                        && !custom_element_navigation_fallback_is_authoritative(
                               node);
                }
                bool any = suppress_unresolved_hiding || (has_pseudo
                    ? relative_selector_list_matches(
                        sheet, node, functional_text, functional_length,
                        functional_depth + 1u, scope)
                    : selector_list_matches_node(
                        sheet, node, functional_text, functional_length,
                        functional_depth + 1u, scope));
                if (not_pseudo && any) return false;
                if ((is_pseudo || has_pseudo) && !any) return false;
                at = close + 1;
            }
        } else if (isspace((unsigned char) text[at])) at++;
        else return false;
    }
    return true;
}

bool style_selector_escaped(const char *text, size_t at)
{
    size_t digits = at;
    if (isspace((unsigned char) text[at]))
        while (digits != 0 && at - digits < 6u
               && isxdigit((unsigned char) text[digits - 1])) digits--;
    for (;;) {
        size_t slash = digits;
        while (slash != 0 && text[slash - 1] == '\\') slash--;
        if (((digits - slash) & 1u) != 0) return true;
        if (digits == at) return false;
        digits = at;
    }
}

/* In a shadow-root-scoped query the carrier stands for the root, a
   fragment: only a bare :scope compound matches it, and it has no
   ancestors or element features to match. */
static bool selector_is_scope(const char *text, size_t length)
{
    trim(&text, &length);
    return length == 6 && strncasecmp(text, ":scope", 6) == 0;
}

static bool style_selector_matches_internal(const Stylesheet *sheet,
                                            lxb_dom_node_t *node,
                                            const char *text, size_t length,
                                            size_t prepared_offset,
                                            bool prepared,
                                            unsigned functional_depth,
                                            unsigned relationship_depth,
                                            const lxb_dom_node_t *scope)
{
    if (functional_depth >= 8 || relationship_depth >= 64) return false;
    trim(&text, &length);
    if (length == 0) return false;
    size_t split = length;
    char combinator = 0;
    if (prepared && prepared_offset != 0 && prepared_offset < length) {
        size_t left = prepared_offset;
        while (left != 0
               && isspace((unsigned char) text[left - 1])) left--;
        if (left != 0 && (text[left - 1] == '>'
                          || text[left - 1] == '+'
                          || text[left - 1] == '~')
            && !style_selector_escaped(text, left - 1)) {
            split = left - 1;
            combinator = text[left - 1];
        } else {
            split = left;
            combinator = ' ';
        }
    } else if (!prepared || prepared_offset >= length) {
        (void) style_selector_last_combinator(
            text, length, &split, &combinator);
    }
    const char *compound = prepared && prepared_offset < length
        ? text + prepared_offset
        : (combinator == 0 ? text : text + split + 1);
    size_t compound_length = prepared && prepared_offset < length
        ? length - prepared_offset
        : (combinator == 0 ? length : length - split - 1);
    trim(&compound, &compound_length);
    if (!compound_matches_depth(
            sheet, node, compound, compound_length,
            functional_depth, scope, NULL, false)) {
        return false;
    }
    if (combinator == 0) return true;
    size_t prefix_length = split;
    while (prefix_length != 0
           && isspace((unsigned char) text[prefix_length - 1])) prefix_length--;
    if (combinator == '>') {
        lxb_dom_node_t *parent = node->parent;
        while (parent != NULL && parent->type != LXB_DOM_NODE_TYPE_ELEMENT) parent = parent->parent;
        if (scope != NULL && document_shadow_trees_present()
            && document_node_is_shadow_carrier(parent))
            return parent == scope && selector_is_scope(text, prefix_length);
        if (parent != NULL) {
            STYLE_SELECTOR_COUNT(sheet, selector_ancestor_visits, 1);
            if (!style_selector_cooperate_visit(sheet, parent)) return false;
        }
        return parent != NULL
               && style_selector_matches_internal(
                   sheet, parent, text, prefix_length, 0, false,
                   functional_depth, relationship_depth + 1u, scope);
    }
    if (combinator == '+') {
        lxb_dom_node_t *sibling = node->prev;
        while (sibling != NULL
               && sibling->type != LXB_DOM_NODE_TYPE_ELEMENT) {
            sibling = sibling->prev;
        }
        if (sibling != NULL) {
            STYLE_SELECTOR_COUNT(sheet, selector_sibling_visits, 1);
            if (!style_selector_cooperate_visit(sheet, sibling)) return false;
        }
        return sibling != NULL
               && style_selector_matches_internal(
                   sheet, sibling, text, prefix_length, 0, false,
                   functional_depth, relationship_depth + 1u, scope);
    }
    /* Every candidate in a sibling/ancestor walk tests the same prefix.
       Locate its rightmost compound once, particularly for long :is()
       lists. As in the prepared rule path, zero means a single compound. */
    size_t rightmost = 0, boundary;
    char relation;
    if (style_selector_last_combinator(text, prefix_length,
                                       &boundary, &relation)) {
        rightmost = boundary + 1;
        while (rightmost < prefix_length
               && isspace((unsigned char) text[rightmost])) rightmost++;
    }
    if (combinator == '~') {
        size_t visits = 0;
        for (lxb_dom_node_t *sibling = node->prev;
             sibling != NULL && visits < STYLE_RELATIVE_SELECTOR_VISIT_LIMIT;
             sibling = sibling->prev, visits++) {
            STYLE_SELECTOR_COUNT(sheet, selector_sibling_visits, 1);
            if (!style_selector_cooperate_visit(sheet, sibling)) return false;
            if (sibling->type == LXB_DOM_NODE_TYPE_ELEMENT
                && style_selector_matches_internal(
                    sheet, sibling, text, prefix_length, rightmost, true,
                    functional_depth, relationship_depth + 1u, scope)) {
                return true;
            }
        }
        return false;
    }
    unsigned ancestor_depth = 0;
    for (lxb_dom_node_t *parent = node->parent;
         parent != NULL
             && ancestor_depth < STYLE_RELATIVE_SELECTOR_DEPTH_LIMIT;
         parent = parent->parent, ancestor_depth++) {
        /* A shadow carrier is a fragment in DOM queries, not an ordinary
           ancestor through which a selector can reach the host. */
        if (scope != NULL && document_shadow_trees_present()
            && document_node_is_shadow_carrier(parent))
            return parent == scope && selector_is_scope(text, prefix_length);
        STYLE_SELECTOR_COUNT(sheet, selector_ancestor_visits, 1);
        if (!style_selector_cooperate_visit(sheet, parent)) return false;
        if (parent->type == LXB_DOM_NODE_TYPE_ELEMENT
            && style_selector_matches_internal(
                sheet, parent, text, prefix_length, rightmost, true,
                functional_depth, relationship_depth + 1u, scope)) return true;
    }
    return false;
}

bool style_selector_matches_profiled(const Stylesheet *sheet,
                                     lxb_dom_node_t *node,
                                     const char *text, size_t length)
{
    STYLE_SELECTOR_COUNT(sheet, selector_match_calls, 1);
    TILEFINCH_WORK_ADD(selector_matches, 1);
    STYLE_SELECTOR_COUNT(sheet, selector_match_characters, length);
    bool matched = style_selector_matches_internal(
        sheet, node, text, length, 0, false, 0, 0, NULL);
    if (matched) {
        STYLE_SELECTOR_COUNT(sheet, selector_match_successes, 1);
        TILEFINCH_WORK_ADD(selector_match_successes, 1);
    }
    return matched;
}

bool style_selector_matches_prepared(const Stylesheet *sheet,
                                     lxb_dom_node_t *node,
                                     const char *text, size_t length,
                                     size_t rightmost_compound_offset)
{
    STYLE_SELECTOR_COUNT(sheet, selector_match_calls, 1);
    TILEFINCH_WORK_ADD(selector_matches, 1);
    STYLE_SELECTOR_COUNT(sheet, selector_match_characters, length);
    bool matched = style_selector_matches_internal(
        sheet, node, text, length, rightmost_compound_offset, true, 0, 0,
        NULL);
    if (matched) {
        STYLE_SELECTOR_COUNT(sheet, selector_match_successes, 1);
        TILEFINCH_WORK_ADD(selector_match_successes, 1);
    }
    return matched;
}

static bool style_selector_program_matches_at(
    const Stylesheet *sheet, const StyleRule *rule, lxb_dom_node_t *node,
    size_t instruction, unsigned depth,
    const StyleMatchSubject *known_subject);

/* The general-sibling memo slot for this program step under `parent`, or
   NULL outside a layout's selector scope. The caller checks the key. */
static StyleSiblingRunCacheEntry *style_sibling_run_slot(
    const Stylesheet *sheet, const StyleRule *rule,
    const lxb_dom_node_t *parent, size_t instruction, unsigned depth)
{
    StyleAncestorBloomCache *cache = sheet->resolve_scratch == NULL
        ? NULL : sheet->resolve_scratch->ancestor_bloom_cache;
    if (cache == NULL || parent == NULL) return NULL;
    uintptr_t key = ((uintptr_t) parent >> 4) ^ ((uintptr_t) rule >> 4)
        ^ (instruction * 2654435761u) ^ (depth * 97u);
    key ^= key >> 7;
    return &cache->sibling_runs[key & (STYLE_SIBLING_RUN_CACHE_CAPACITY - 1u)];
}

/* A prepared subject for `node` from the scope's subject cache, or `local`
   prepared afresh outside such a scope. */
static const StyleMatchSubject *style_subject_for_walk(
    const Stylesheet *sheet, lxb_dom_node_t *node, StyleMatchSubject *local)
{
    const StyleResolveScratch *scratch = sheet->resolve_scratch;
    StyleClassTokenCache *cache = sheet->class_tokens;
    if (scratch == NULL || scratch->class_tokens_depth == 0 || cache == NULL
        || cache->scope == 0) {
        style_match_subject_prepare(node, local);
        return local;
    }
    uintptr_t value = (uintptr_t) node;
    size_t slot = (size_t) ((value >> 4) ^ (value >> 10))
        & (STYLE_SUBJECT_CACHE_SIZE - 1u);
    StyleMatchSubject *entry = &cache->subjects[slot];
    if (cache->subject_scopes[slot] != cache->scope || entry->node != node) {
        style_match_subject_prepare(node, entry);
        cache->subject_scopes[slot] = cache->scope;
    }
    return entry;
}

/* Reject on the first byte before checking HTML whitespace, then on the
   second byte before calling memcmp. Unlike a memchr loop this does not
   repeatedly enter libc for interior occurrences of the first byte (common
   in long class lists). Keep byte loads: class spans can be unaligned on
   Allegrex, and this tiny loop needs no locale table or extra cache. */
static bool style_class_token_has_prefix(
    const char *classes, size_t length, const char *prefix, size_t prefix_length)
{
    if (classes == NULL || prefix_length == 0 || prefix_length > length)
        return false;
    const char first = prefix[0];
    const char *last = classes + (length - prefix_length);
    for (const char *candidate = classes; candidate <= last; candidate++) {
        if (*candidate != first) continue;
        unsigned char preceding = candidate == classes ? ' '
            : (unsigned char) candidate[-1];
        /* HTML whitespace excludes vertical tab, unlike isspace(). */
        if (preceding != ' '
            && !(preceding >= '\t' && preceding <= '\r'
                 && preceding != '\v')) continue;
        if (prefix_length == 1u) return true;
        if (candidate[1] != prefix[1]) continue;
        if (prefix_length == 2u
            || memcmp(candidate + 2u, prefix + 2u,
                      prefix_length - 2u) == 0) return true;
    }
    return false;
}

static bool style_selector_program_matches_uncached(
    const Stylesheet *sheet, const StyleRule *rule, lxb_dom_node_t *node,
    size_t instruction, unsigned depth,
    const StyleMatchSubject *known_subject)
{
    if (sheet == NULL || rule == NULL || node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || depth > STYLE_SELECTOR_PROGRAM_DEPTH_LIMIT) return false;
    if (sheet->selector_cooperate_cancelled) return false;
    STYLE_SELECTOR_COUNT(sheet, selector_compound_calls, 1);
    StyleMatchSubject local_subject = {0};
    const StyleMatchSubject *subject = known_subject;
    if (subject != NULL && subject->node == node) {
        STYLE_SELECTOR_COUNT(sheet, selector_subject_cache_hits, 1);
    } else {
        STYLE_SELECTOR_COUNT(sheet, selector_subject_cache_misses, 1);
        subject = style_subject_for_walk(sheet, node, &local_subject);
    }
    const char *attribute_value = "";
    size_t attribute_value_length = 0;
    bool attribute_loaded = false;
    while (instruction < sheet->selector_program_instruction_count) {
        const StyleSelectorInstruction *op =
            &sheet->selector_program[instruction++];
        if (op->opcode == STYLE_SELECTOR_TAG_ID) {
            STYLE_SELECTOR_COUNT(sheet, selector_tag_id_checks, 1);
            if (subject->tag_id != (uintptr_t) op->text_offset) return false;
            continue;
        }
        /* Pseudo instructions hold an enum, not a selector byte offset.
           Handle it before forming any pointer into the selector string. */
        if (op->opcode == STYLE_SELECTOR_PSEUDO) {
            STYLE_SELECTOR_COUNT(sheet, selector_pseudo_checks, 1);
            StylePseudoKind kind = (StylePseudoKind) op->text_offset;
            if (kind == STYLE_PSEUDO_UNKNOWN
                || kind == STYLE_PSEUDO_INTERACTIVE
                || !simple_pseudo_matches(sheet, node, kind, NULL)) return false;
            continue;
        }
        const char *wanted = rule->selector + op->text_offset;
        size_t wanted_length = op->text_length;
        if (op->opcode == STYLE_SELECTOR_TAG) {
            if (!style_subject_tag_matches(subject, wanted, wanted_length)) {
                return false;
            }
            continue;
        }
        if (op->opcode == STYLE_SELECTOR_CLASS) {
            if (!style_subject_has_class(
                    sheet, subject, wanted, wanted_length)) return false;
            continue;
        }
        if (op->opcode == STYLE_SELECTOR_ID) {
            if (subject->id == NULL
                || subject->id_length != wanted_length
                || memcmp(subject->id, wanted, wanted_length) != 0) {
                return false;
            }
            continue;
        }
        if (op->opcode == STYLE_SELECTOR_ATTRIBUTE_PRESENT) {
            if (!style_element_has_attribute(
                    node, (const lxb_char_t *) wanted, wanted_length))
                return false;
            continue;
        }
        if (op->opcode == STYLE_SELECTOR_ATTRIBUTE_NAME) {
            char name[64];
            if (wanted_length >= sizeof(name)
                || !style_element_has_attribute(
                       node, (const lxb_char_t *) wanted, wanted_length)) {
                return false;
            }
            memcpy(name, wanted, wanted_length);
            name[wanted_length] = '\0';
            attribute_value_length = 0;
            attribute_value = style_element_attribute(
                node, name, &attribute_value_length);
            if (attribute_value == NULL) attribute_value = "";
            attribute_loaded = true;
            continue;
        }
        if (op->opcode >= STYLE_SELECTOR_ATTRIBUTE_EXACT
            && op->opcode <= STYLE_SELECTOR_ATTRIBUTE_DASH) {
            if (!attribute_loaded
                || !attribute_value_matches(
                       (AttributeOperator) (op->opcode
                                            - STYLE_SELECTOR_ATTRIBUTE_EXACT),
                       attribute_value, attribute_value_length,
                       wanted, wanted_length, false)) return false;
            continue;
        }
        if (style_instruction_opcode(op) == STYLE_SELECTOR_COMPOUND) {
            if (!compound_matches_depth(
                    sheet, node, wanted, style_instruction_length(op),
                    0, NULL, subject, false)) {
                return false;
            }
            continue;
        }
        if (op->opcode == STYLE_SELECTOR_END) return true;
        /* Keep this uncommon opcode after the hot tag/class/id/attribute
           and END cases rather than in their predicate chain. */
        if (op->opcode == STYLE_SELECTOR_CLASS_TOKEN_PREFIX) {
            if (!style_class_token_has_prefix(
                    subject->classes, subject->classes_length,
                    wanted, wanted_length)) return false;
            continue;
        }
        if (op->opcode == STYLE_SELECTOR_PARENT) {
            lxb_dom_node_t *parent = node->parent;
            while (parent != NULL
                   && parent->type != LXB_DOM_NODE_TYPE_ELEMENT) {
                parent = parent->parent;
            }
            if (parent != NULL) {
                STYLE_SELECTOR_COUNT(sheet, selector_ancestor_visits, 1);
                if (!style_selector_cooperate_visit(sheet, parent)) {
                    return false;
                }
            }
            return parent != NULL && style_selector_program_matches_at(
                sheet, rule, parent, instruction, depth + 1u, NULL);
        }
        if (op->opcode == STYLE_SELECTOR_ADJACENT) {
            lxb_dom_node_t *sibling = node->prev;
            while (sibling != NULL
                   && sibling->type != LXB_DOM_NODE_TYPE_ELEMENT) {
                sibling = sibling->prev;
            }
            if (sibling != NULL) {
                STYLE_SELECTOR_COUNT(sheet, selector_sibling_visits, 1);
                if (!style_selector_cooperate_visit(sheet, sibling)) {
                    return false;
                }
            }
            return sibling != NULL && style_selector_program_matches_at(
                sheet, rule, sibling, instruction, depth + 1u, NULL);
        }
        if (op->opcode == STYLE_SELECTOR_GENERAL_SIBLING) {
            StyleSiblingRunCacheEntry *run = style_sibling_run_slot(
                sheet, rule, node->parent, instruction, depth);
            uint32_t rule_index = (uint32_t) (rule - sheet->rules);
            /* Read the summary now: matching a sibling below may reuse
               this slot. */
            const lxb_dom_node_t *frontier = NULL;
            bool frontier_matched = false;
            if (run != NULL && node->parent != NULL
                && run->parent == node->parent
                && run->rule_index == rule_index
                && run->instruction == instruction && run->depth == depth) {
                frontier = run->frontier;
                frontier_matched = run->matched;
            }
            bool matched = false;
            for (lxb_dom_node_t *sibling = node->prev; sibling != NULL;
                 sibling = sibling->prev) {
                if (sibling == frontier) {
                    matched = frontier_matched;
                    break;
                }
                STYLE_SELECTOR_COUNT(sheet, selector_sibling_visits, 1);
                if (!style_selector_cooperate_visit(sheet, sibling)) {
                    return false;
                }
                if (sibling->type == LXB_DOM_NODE_TYPE_ELEMENT
                    && style_selector_program_matches_at(
                        sheet, rule, sibling, instruction, depth + 1u,
                        NULL)) {
                    matched = true;
                    break;
                }
            }
            if (run != NULL && node->parent != NULL && node->prev != NULL
                && !sheet->selector_cooperate_cancelled
                && instruction <= UINT16_MAX && depth <= UINT8_MAX) {
                *run = (StyleSiblingRunCacheEntry) {
                    .parent = node->parent, .frontier = node->prev,
                    .rule_index = rule_index,
                    .instruction = (uint16_t) instruction,
                    .depth = (uint8_t) depth, .matched = matched
                };
            }
            return matched;
        }
        if (op->opcode == STYLE_SELECTOR_ANCESTOR) {
            for (lxb_dom_node_t *parent = node->parent; parent != NULL;
                 parent = parent->parent) {
                STYLE_SELECTOR_COUNT(sheet, selector_ancestor_visits, 1);
                if (!style_selector_cooperate_visit(sheet, parent)) {
                    return false;
                }
                if (parent->type == LXB_DOM_NODE_TYPE_ELEMENT
                    && style_selector_program_matches_at(
                        sheet, rule, parent, instruction, depth + 1u,
                        NULL)) {
                    return true;
                }
            }
            return false;
        }
        return false;
    }
    return false;
}

static bool style_selector_program_matches_at(
    const Stylesheet *sheet, const StyleRule *rule, lxb_dom_node_t *node,
    size_t instruction, unsigned depth,
    const StyleMatchSubject *known_subject)
{
    if (sheet == NULL || rule == NULL || node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || depth > STYLE_SELECTOR_PROGRAM_DEPTH_LIMIT
        || sheet->selector_cooperate_cancelled) return false;
    StyleAncestorBloomCache *cache = sheet->resolve_scratch == NULL
        ? NULL : sheet->resolve_scratch->ancestor_bloom_cache;
    /* Compiled instructions are bounded by the uint16 offset format. Keep
       the conservative path if that representation ever grows. */
    if (cache != NULL && (cache->results == NULL || instruction > UINT16_MAX))
        cache = NULL;
    uint32_t rule_index = (uint32_t) (rule - sheet->rules);
    uintptr_t key = ((uintptr_t) node >> 4) ^ ((uintptr_t) rule >> 4)
        ^ (instruction * 2654435761u) ^ (depth * 97u);
    size_t slot = key & (STYLE_SELECTOR_RESULT_CACHE_CAPACITY - 1u);
    if (cache != NULL && cache->results[slot].node == node
        && cache->results[slot].rule_index == rule_index
        && cache->results[slot].instruction == instruction
        && cache->results[slot].depth == depth) {
        return cache->results[slot].matched;
    }
    bool matched = style_selector_program_matches_uncached(
        sheet, rule, node, instruction, depth, known_subject);
    if (cache != NULL && !sheet->selector_cooperate_cancelled) {
        cache->results[slot].node = node;
        cache->results[slot].rule_index = rule_index;
        cache->results[slot].instruction = (uint16_t) instruction;
        cache->results[slot].depth = (uint8_t) depth;
        cache->results[slot].matched = matched;
    }
    return matched;
}

bool style_rule_selector_matches_subject(
    const Stylesheet *sheet, size_t rule_index, lxb_dom_node_t *node,
    const StyleMatchSubject *subject)
{
    if (sheet == NULL || rule_index >= sheet->count) return false;
    const StyleRule *rule = &sheet->rules[rule_index];
    if (!style_adopted_rule_in_scope(sheet, rule->origin, rule->order,
                                     rule->selector, rule->selector_length,
                                     node, subject))
        return false;
    if (sheet->selector_program_ready
        && sheet->selector_program_offsets != NULL
        && rule_index < sheet->count) {
        uint16_t instruction = sheet->selector_program_offsets[rule_index];
        if (instruction != UINT16_MAX
            && instruction < sheet->selector_program_instruction_count) {
            STYLE_SELECTOR_COUNT(sheet, selector_compiled_rule_calls, 1);
            STYLE_SELECTOR_COUNT(sheet, selector_match_calls, 1);
            TILEFINCH_WORK_ADD(selector_matches, 1);
            bool matched = style_selector_program_matches_at(
                sheet, rule, node, instruction, 0, subject);
            if (matched) {
                STYLE_SELECTOR_COUNT(sheet, selector_match_successes, 1);
                TILEFINCH_WORK_ADD(selector_match_successes, 1);
                STYLE_SELECTOR_COUNT(
                    sheet, selector_compiled_rule_matches, 1);
            }
            return matched;
        }
    }
    STYLE_SELECTOR_COUNT(sheet, selector_fallback_rule_calls, 1);
    return style_selector_matches_prepared(
        sheet, node, rule->selector, rule->selector_length,
        style_rule_rightmost_compound(rule));
}

bool style_rule_selector_matches(const Stylesheet *sheet,
                                 size_t rule_index,
                                 lxb_dom_node_t *node)
{
    return style_rule_selector_matches_subject(
        sheet, rule_index, node, NULL);
}

bool style_selector_matches(lxb_dom_node_t *node, const char *text,
                            size_t length)
{
    return style_selector_matches_profiled(NULL, node, text, length);
}

bool style_selector_matches_scoped(lxb_dom_node_t *node, const char *text,
                                   size_t length,
                                   const lxb_dom_node_t *scope)
{
    return style_selector_matches_internal(
        NULL, node, text, length, 0, false, 0, 0, scope);
}

bool style_query_selector_list_matches(const StyleQuerySelectorList *list,
                                       lxb_dom_node_t *node,
                                       const lxb_dom_node_t *scope)
{
    if (list == NULL || node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    /* Fast path single-selector queries without fetching unused id/class
       attributes via style_match_subject_prepare on every visited element. */
    if (list->count == 1u && list->items[0].key != NULL) {
        const StyleQuerySelector *item = &list->items[0];
        lxb_dom_element_t *element = lxb_dom_interface_element(node);
        bool keyed;
        if (item->key_type == SELECTOR_TAG) {
            StyleMatchSubject tag_subject = {
                .node = node,
                .tag_id = lxb_dom_element_tag_id(element),
            };
            tag_subject.tag = (const char *) lxb_dom_element_local_name(
                element, &tag_subject.tag_length);
            keyed = style_subject_tag_matches(
                &tag_subject, item->key, item->key_length);
        } else if (item->key_type == SELECTOR_CLASS) {
            lxb_dom_attr_t *cls_attr = lxb_dom_element_class_attribute(element);
            size_t cls_length = 0;
            const char *cls = cls_attr == NULL ? NULL
                : (const char *) lxb_dom_attr_value(cls_attr, &cls_length);
            keyed = cls != NULL
                && class_contains_length(cls, cls_length,
                                         item->key, item->key_length);
        } else {
            lxb_dom_attr_t *id_attr = lxb_dom_element_id_attribute(element);
            size_t id_length = 0;
            const char *id = id_attr == NULL ? NULL
                : (const char *) lxb_dom_attr_value(id_attr, &id_length);
            keyed = id != NULL && id_length == item->key_length
                && memcmp(id, item->key, item->key_length) == 0;
        }
        if (!keyed) return false;
        if (item->complete_key) return true;
        if (item->attribute_length != 0) {
            if (!style_element_has_attribute(
                    node, (const lxb_char_t *) item->attribute,
                    item->attribute_length)) return false;
            if (item->complete_attribute) return true;
        }
        if (item->any_attribute_count != 0) {
            bool carries = false;
            for (uint8_t a = 0; a < item->any_attribute_count && !carries;
                 a++) {
                carries = style_element_has_attribute(
                    node, (const lxb_char_t *) item->text
                        + item->any_attribute_offset[a],
                    item->any_attribute_length[a]);
            }
            if (!carries) return false;
        }
        return item->rightmost != SIZE_MAX
            ? style_selector_matches_internal(
                  NULL, node, item->text, item->length, item->rightmost,
                  true, 0, 0, scope)
            : style_selector_matches_internal(
                  NULL, node, item->text, item->length, 0, false, 0, 0,
                  scope);
    }
    StyleMatchSubject subject;
    bool subject_ready = false;
    for (size_t i = 0; i < list->count; i++) {
        const StyleQuerySelector *item = &list->items[i];
        if (item->key != NULL) {
            if (!subject_ready) {
                style_match_subject_prepare(node, &subject);
                subject_ready = true;
            }
            bool keyed;
            if (item->key_type == SELECTOR_ID) {
                keyed = subject.id != NULL
                    && subject.id_length == item->key_length
                    && memcmp(subject.id, item->key, item->key_length) == 0;
            } else if (item->key_type == SELECTOR_CLASS) {
                keyed = subject.classes != NULL
                    && class_contains_length(
                        subject.classes, subject.classes_length,
                        item->key, item->key_length);
            } else {
                keyed = style_subject_tag_matches(
                    &subject, item->key, item->key_length);
            }
            if (!keyed) continue;
            if (item->complete_key) return true;
        }
        if (item->attribute_length != 0) {
            if (!style_element_has_attribute(
                    node, (const lxb_char_t *) item->attribute,
                    item->attribute_length)) continue;
            if (item->complete_attribute) return true;
        }
        if (item->any_attribute_count != 0) {
            bool carries = false;
            for (uint8_t a = 0; a < item->any_attribute_count && !carries;
                 a++) {
                carries = style_element_has_attribute(
                    node, (const lxb_char_t *) item->text
                        + item->any_attribute_offset[a],
                    item->any_attribute_length[a]);
            }
            if (!carries) continue;
        }
        bool matched = item->rightmost != SIZE_MAX
            ? style_selector_matches_internal(
                  NULL, node, item->text, item->length, item->rightmost,
                  true, 0, 0, scope)
            : style_selector_matches_internal(
                  NULL, node, item->text, item->length, 0, false, 0, 0,
                  scope);
        if (matched) return true;
    }
    return false;
}

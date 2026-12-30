/* DOM bindings: selector queries, traversal and node reads (tag names,
   identity, fast getters, text and style-attribute reads), the CSSOM
   natives, and the page-level natives (fullscreen, page controls, event
   counters). Split from js_runtime.c; shares the runtime internals
   through js_runtime_internal.h. Exported binding symbols keep their js_*
   names so the orchestrator's install chain preserves the
   script-observable property order.
   Part of the DOM bridge owner (src/js_dom/js_dom_private.h). */

#include "js_dom/js_dom_private.h"

bool js_rt_bridge_node_slot_for_handle(const DomBridge *bridge,
                                 int64_t handle, size_t *slot)
{
    if (bridge == NULL || handle <= 0) return false;
    uint64_t encoded = (uint64_t) handle;
    uint64_t generation = encoded >> DOM_BRIDGE_NODE_INDEX_BITS;
    size_t index = (size_t) (encoded & DOM_BRIDGE_NODE_INDEX_MASK);
    if (index == 0 || index > bridge->node_count
        || generation != bridge->node_generations[index - 1]
        || bridge->nodes[index - 1] == NULL) return false;
    if (slot != NULL) *slot = index - 1;
    return true;
}

/* Every registered root carries the native-only carrier mark (set in
   js_dom_register_shadow_root), so a query walk tests the node itself
   instead of scanning the registry once per visited element. */
static bool bridge_node_is_shadow_root(const DomBridge *bridge,
                                       const lxb_dom_node_t *node)
{
    if (bridge == NULL || node == NULL || bridge->shadow_root_count == 0)
        return false;
    return document_node_is_shadow_carrier(node);
}

/* The carrier itself is not observable as part of the light tree, nor are
   its descendants.  A ShadowRoot-scoped query begins at the carrier's first
   child, so it remains able to inspect its own tree while nested shadow roots
   are still isolated. The walk steps over a carrier's subtree rather than
   through it: a page built of web components keeps most of its nodes in
   them (about 96% of an Internet Archive search's querySelectorAll visits
   were hidden nodes); `shadow_depth` hides whatever of it the walk would
   still reach. */
static bool bridge_query_node_hidden_by_shadow(
    const DomBridge *bridge, const lxb_dom_node_t *node,
    const lxb_dom_node_t *boundary,
    DomDocumentOrderTraversal *traversal, size_t *shadow_depth)
{
    if (shadow_depth == NULL || traversal == NULL) return false;
    if (*shadow_depth != SIZE_MAX) {
        if (traversal->current_depth > *shadow_depth) return true;
        *shadow_depth = SIZE_MAX;
    }
    if (node != boundary && bridge_node_is_shadow_root(bridge, node)) {
        dom_document_order_skip_children(traversal,
                                         (lxb_dom_node_t *) node);
        *shadow_depth = traversal->current_depth;
        return true;
    }
    return false;
}

lxb_dom_node_t *js_rt_bridge_node_arg(JSContext *context,
                                DomBridge *bridge, JSValueConst value)
{
    int64_t handle = 0;
    if (JS_ToInt64(context, &handle, value) < 0 || handle <= 0) return NULL;
    size_t slot = 0;
    return js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)
        ? bridge->nodes[slot] : NULL;
}

/* Records whether the next Page controls claim asked to skip a repeated
   entry notice. Only script_runtime_take_page_controls_notice() reads it,
   and it can only quiet a notice this document has already shown. */
JSValue js_dom_page_controls_notice(JSContext *context,
                                    JSValueConst this_value,
                                    int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge != NULL) {
        bridge->page_controls_notice_once =
            argc > 0 && JS_ToBool(context, argv[0]) > 0;
        bridge->page_controls_requested = true;
    }
    return JS_UNDEFINED;
}

JSValue js_dom_set_fullscreen(JSContext *context,
                              JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int32_t enabled = 0;
    int64_t handle = 0;
    if (bridge == NULL || bridge->host == NULL || argc < 2) return JS_FALSE;
    if (JS_ToInt64(context, &handle, argv[0]) < 0
        || JS_ToInt32(context, &enabled, argv[1]) < 0) return JS_EXCEPTION;
    if (enabled != 0) {
        size_t slot = 0;
        if (!js_rt_bridge_user_activation_is_active(bridge)
            || bridge->host->document_scope
                   != SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL
            || !js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)
            || bridge->nodes[slot]->type != LXB_DOM_NODE_TYPE_ELEMENT
            || !bridge_node_is_connected(bridge->nodes[slot])) {
            return JS_FALSE;
        }
        /* requestFullscreen() is an activation-consuming API. The sticky
           hasBeenActive bit remains set, but this gesture cannot authorize a
           later privileged operation. */
        js_rt_bridge_consume_user_activation(bridge);
        bridge->fullscreen_node_handle = handle;
        if (bridge->stylesheet != NULL) {
            ((Stylesheet *) bridge->stylesheet)->fullscreen_node =
                bridge->nodes[slot];
        }
    } else {
        bridge->fullscreen_node_handle = 0;
        bridge->page_controls_requested = false;
        if (bridge->stylesheet != NULL) {
            ((Stylesheet *) bridge->stylesheet)->fullscreen_node = NULL;
        }
    }
    if (bridge->relayout_dirty != NULL) *bridge->relayout_dirty = true;
    return JS_TRUE;
}

/* What adoption contributes to the cascade changed. Journaled as an
   author data attribute on `scope` (a shadow root's carrier, or the root
   element for the document's list and sheet text), which restyles nothing
   by itself, with the stylesheet flags set: navigation then inserts newly
   adopted sheets after the document's sources, restyles the roots whose
   scope moved, or rebuilds (navigation_try_append_style_sources). */
static void bridge_note_adopted_styles_changed(DomBridge *bridge,
                                               lxb_dom_node_t *scope)
{
    static const char attribute[] = "data-adopted-stylesheets";
    if (bridge == NULL || bridge->document == NULL
        || bridge->document->html == NULL) return;
    lxb_dom_element_t *root_element = lxb_dom_document_element(
        &bridge->document->html->dom_document);
    if (root_element == NULL) return;
    if (scope == NULL || !bridge_node_is_connected(scope))
        scope = lxb_dom_interface_node(root_element);
    /* A shadow root's list reaches only its host's subtree: the shadow
       tree, the host (:host) and its light children (::slotted), and what
       they pass on by inheritance. The cascade itself changes when
       navigation installs the change, which reports its own scope (the
       sheet settle, the relayout's in-place append); a rebuild starts a
       new sheet generation. */
    lxb_dom_node_t *host = document_node_is_shadow_carrier(scope)
        ? scope->parent : NULL;
    if (host != NULL && host->type != LXB_DOM_NODE_TYPE_ELEMENT) host = NULL;
    bridge->dom_version++;
    document_note_connected_mutation(bridge->document);
    uint64_t before = document_style_generation();
    document_style_changed();
    if (host != NULL && js_rt_bridge_computed_style_drop_within(
                            bridge, &host, 1))
        js_rt_bridge_computed_style_host_described(bridge, before);
    else
        bridge->computed_style_cache.dirty_all = true;
    if (bridge->result != NULL) {
        bridge->result->dom_mutations++;
        bridge->result->relayout_required = true;
    }
    if (bridge->relayout_dirty != NULL) *bridge->relayout_dirty = true;
    js_dom_bridge_mutation_journal_append(
        bridge, SCRIPT_MUTATION_ATTRIBUTE, scope, attribute,
        sizeof(attribute) - 1u, SCRIPT_MUTATION_EFFECT_AUTHOR_DATA,
        NULL, 0, false, UINT64_MAX, 0);
    ScriptMutationJournal *journal = js_rt_bridge_journal(bridge);
    if (journal != NULL) {
        journal->resource_rebuild_required = true;
        journal->stylesheet_rebuild_required = true;
    }
}

static JSValue registered_property_result(JSContext *context, int status)
{
    if (status == 0) return JS_UNDEFINED;
    if (status < 0) return JS_ThrowOutOfMemory(context);
    JSValue global = JS_GetGlobalObject(context);
    JSValue constructor = JS_GetPropertyStr(context, global, "DOMException");
    JS_FreeValue(context, global);
    if (JS_IsException(constructor)) return constructor;
    const char *name = status == 1 ? "InvalidModificationError"
        : status == 2 ? "SyntaxError" : "QuotaExceededError";
    JSValue arguments[2] = {
        JS_NewString(context, "Property registration failed"),
        JS_NewString(context, name)
    };
    JSValue error = JS_IsException(arguments[0]) || JS_IsException(arguments[1])
        ? JS_EXCEPTION : JS_CallConstructor(context, constructor, 2, arguments);
    JS_FreeValue(context, arguments[0]);
    JS_FreeValue(context, arguments[1]);
    JS_FreeValue(context, constructor);
    return JS_IsException(error) ? error : JS_Throw(context, error);
}

/* Allocate the document record before changing the live cascade:
   an allocation refusal must not leave a ghost duplicate registration. */
JSValue js_css_register_property(JSContext *context, JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->document == NULL)
        return registered_property_result(context, 3);
    if (argc < 1 || !JS_IsObject(argv[0]))
        return JS_ThrowTypeError(context, "Property definition required");
    /* Read Web IDL dictionary members once in lexicographic order. */
    JSValue member = JS_GetPropertyStr(context, argv[0], "inherits");
    if (JS_IsException(member)) return member;
    if (JS_IsUndefined(member))
        return JS_ThrowTypeError(context, "inherits required");
    bool inherits = JS_ToBool(context, member) != 0;
    JS_FreeValue(context, member);
    size_t name_length = 0, initial_length = 0, syntax_length = 1;
    const char *name = NULL, *initial = NULL, *syntax = NULL;
    member = JS_GetPropertyStr(context, argv[0], "initialValue");
    if (JS_IsException(member)) goto exception;
    if (!JS_IsUndefined(member)) {
        initial = JS_ToCStringLen(context, &initial_length, member);
        JS_FreeValue(context, member);
        if (initial == NULL) goto exception;
    }
    member = JS_GetPropertyStr(context, argv[0], "name");
    if (JS_IsException(member)) goto exception;
    if (JS_IsUndefined(member)) {
        JS_ThrowTypeError(context, "name required");
        goto exception;
    }
    name = JS_ToCStringLen(context, &name_length, member);
    JS_FreeValue(context, member);
    if (name == NULL) goto exception;
    member = JS_GetPropertyStr(context, argv[0], "syntax");
    if (JS_IsException(member)) goto exception;
    if (!JS_IsUndefined(member)) {
        syntax = JS_ToCStringLen(context, &syntax_length, member);
        JS_FreeValue(context, member);
        if (syntax == NULL) goto exception;
    }
    int status = 0;
    PocDocument *document = bridge->document;
    /* The dictionary's syntax defaults to "*". */
    const char *syntax_text = syntax == NULL ? "*" : syntax;
    if (strlen(syntax_text) != syntax_length
        || strlen(name) != name_length
        || (initial != NULL && (initial_length >= STYLE_CUSTOM_VALUE_CAPACITY
                                || strlen(initial) != initial_length)))
        status = 2;
    StyleRegistrationSyntax kind = status != 0 ? STYLE_REGISTRATION_INVALID
        : style_registered_property_check(name, name_length, syntax_text,
                                          syntax_length, initial,
                                          initial_length);
    if (kind == STYLE_REGISTRATION_INVALID) status = 2;
    bool length_syntax = kind == STYLE_REGISTRATION_LENGTH;
    for (DocumentRegisteredProperty *p = document->registered_properties;
         status == 0 && p != NULL; p = p->next)
        if (strcmp(name, p->name) == 0) status = 1;
    if (status == 0 && document->registered_property_count
                       >= STYLE_REGISTERED_PROPERTY_LIMIT) status = 3;
    if (status == 0) {
        BudgetAllocationOwner owner = document_allocation_owner_enter(document);
        DocumentRegisteredProperty *p = budget_malloc(document->budget,
            sizeof(*p) + name_length + 1u
            + (initial == NULL ? 0 : initial_length + 1u));
        document_allocation_owner_leave(document, owner);
        if (p == NULL) status = -1;
        else {
            char *storage = (char *) (p + 1);
            memcpy(storage, name, name_length + 1u);
            *p = (DocumentRegisteredProperty) {
                .name = storage,
                .initial_value = initial == NULL ? NULL : storage + name_length + 1u,
                .inherits = inherits,
                .length_syntax = length_syntax
            };
            if (initial != NULL)
                memcpy(storage + name_length + 1u, initial, initial_length + 1u);
            if (bridge->stylesheet != NULL
                && !stylesheet_register_api_property(
                    (Stylesheet *) bridge->stylesheet, p)) {
                budget_free(document->budget, p);
                status = -1;
            } else {
                p->next = document->registered_properties;
                document->registered_properties = p;
                document->registered_property_count++;
                if (bridge->stylesheet != NULL)
                    ((Stylesheet *) bridge->stylesheet)->api_registrations = p;
                bridge_note_adopted_styles_changed(bridge, NULL);
            }
        }
    }
    JS_FreeCString(context, initial);
    JS_FreeCString(context, name);
    JS_FreeCString(context, syntax);
    return registered_property_result(context, status);
exception:
    JS_FreeCString(context, initial);
    JS_FreeCString(context, name);
    JS_FreeCString(context, syntax);
    return JS_EXCEPTION;
}

/* CSSOM native text is independent of the owner's DOM children.
   (handle) reads it, (handle, text, constructed) sets it, and with the
   sheet's revision and an offset from its end `text` is added there. */
JS_RT_GUARDED_NATIVE(, js_dom_constructed_sheet_text)(JSContext *context,
                                      JSValueConst this_value,
                                      int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || bridge->document == NULL
        || bridge->document->html == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || node->local_name != LXB_TAG_STYLE
        || node->ns != LXB_NS_HTML)
        return JS_FALSE;
    if (argc == 1) {
        size_t length = 0;
        const char *text = document_cssom_sheet_edited_text(node, &length);
        return text == NULL ? JS_NULL : JS_NewStringLen(context, text, length);
    }
    bool constructed = argc < 3 || JS_ToBool(context, argv[2]);
    if (constructed && (node->parent != NULL || node->local_name != LXB_TAG_STYLE))
        return JS_FALSE;
    size_t length = 0;
    const char *text = JS_ToCStringLen(context, &length, argv[1]);
    if (text == NULL) return JS_EXCEPTION;
    bool active = false;
    uint32_t revision = 0, tail = 0;
    bool insert = argc > 4;
    if (insert && (JS_ToUint32(context, &revision, argv[3]) < 0
                   || JS_ToUint32(context, &tail, argv[4]) < 0)) {
        JS_FreeCString(context, text);
        return JS_EXCEPTION;
    }
    bool ok = insert
        ? document_cssom_sheet_insert_text(
              bridge->document, node, revision, tail, text, length,
              constructed, &active)
        : document_cssom_sheet_set_text(
              bridge->document, node, text, length, constructed, &active);
    JS_FreeCString(context, text);
    if (ok && active)
        bridge_note_adopted_styles_changed(bridge, constructed ? NULL : node);
    return JS_NewBool(context, ok);
}

/* __tilefinchSheetDisabled(handle[, value, constructed]): whether the sheet
   of a <style>, <link> or constructed sheet element is disabled, after
   setting it when `value` is given; null when memory refuses that. */
JS_RT_GUARDED_NATIVE(, js_dom_sheet_disabled)(JSContext *context,
                                      JSValueConst this_value,
                                      int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL) return JS_FALSE;
    if (argc > 1) {
        bool constructed = argc > 2 && JS_ToBool(context, argv[2]);
        bool active = false;
        if (!document_cssom_sheet_set_disabled(
                bridge->document, node, JS_ToBool(context, argv[1]),
                constructed, &active)) return JS_NULL;
        if (active)
            bridge_note_adopted_styles_changed(bridge,
                                               constructed ? NULL : node);
    }
    return JS_NewBool(context, document_cssom_sheet_disabled(node));
}

JSValue js_dom_sheet_revision(JSContext *context, JSValueConst this_value,
                               int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    return JS_NewUint32(context, document_cssom_sheet_revision(node));
}

/* __tilefinchCssStatementEnds(text): the UTF-16 end offsets of the complete
   top-level statements of `text`, split by the native stylesheet scanner
   (stylesheet_next_statement), then the number of blocks its unfinished
   tail leaves open. -1 instead of that tail count means a bounded batch of
   complete statements was returned; the caller resumes at its last end. */
JSValue js_css_statement_ends(JSContext *context, JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1)
        return JS_ThrowTypeError(context, "CSS statement scanner requires text");
    size_t length = 0;
    const char *text = JS_ToCStringLen(context, &length, argv[0]);
    if (text == NULL) return JS_EXCEPTION;
#ifdef TILEFINCH_TEST_FAULTS
    if (length > tilefinch_test_faults()->css_statement_max_source_bytes)
        tilefinch_test_faults()->css_statement_max_source_bytes = length;
#endif
    JSValue ends = JS_NewArray(context);
    size_t offset = 0, open_blocks = 0, mapped = 0;
    int64_t units = 0;
    uint32_t count = 0;
    bool more = true;
    /* This is a batch bound, not a stylesheet rule cap. Dense sheets must
       not allocate their whole offset table before the joined-text quota
       can stop them. Every batch is continued at a complete statement. */
    const uint32_t statement_batch = 4096u;
    while (!JS_IsException(ends) && more && count < statement_batch) {
        more = stylesheet_next_statement(text, length, &offset, &open_blocks);
        /* UTF-8 lead bytes start one UTF-16 unit, four-byte ones two. */
        for (; more && mapped < offset; mapped++) {
            unsigned char byte = (unsigned char) text[mapped];
            if ((byte & 0xc0u) != 0x80u) units += byte >= 0xf0u ? 2 : 1;
        }
        if (js_rt_define_index(
                context, ends, count++,
                JS_NewInt64(context,
                            more ? units : (int64_t) open_blocks)) < 0) {
            JS_FreeValue(context, ends);
            ends = JS_EXCEPTION;
        }
    }
    if (!JS_IsException(ends) && more && count == statement_batch
        && js_rt_define_index(context, ends, count, JS_NewInt32(context, -1)) < 0) {
        JS_FreeValue(context, ends);
        ends = JS_EXCEPTION;
    }
    JS_FreeCString(context, text);
    return ends;
}

/* __tilefinchCssRuleOpen(text): UTF-16 offset of the first top-level '{' in
   one CSS rule (skipping quotes, escapes, block comments, [...] and (...)),
   or -1 when the rule has no block. Exact native counterpart of
   cssom-rules.js:findRuleBlockOpen. */
JSValue js_css_rule_open(JSContext *context, JSValueConst this_value,
                         int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1) return JS_NewInt32(context, -1);
    size_t length = 0;
    const char *text = JS_ToCStringLen(context, &length, argv[0]);
    if (text == NULL) return JS_EXCEPTION;
    char quote = 0;
    int bracket = 0, paren = 0;
    bool non_ascii = false;
    int32_t found = -1;
    for (size_t i = 0; i < length; i++) {
        unsigned char byte = (unsigned char) text[i];
        if (byte >= 0x80u) non_ascii = true;
        char ch = (char) byte;
        if (quote != 0) {
            if (ch == '\\' && i + 1u < length) {
                i++;
                if ((unsigned char) text[i] >= 0x80u) non_ascii = true;
                continue;
            }
            if (ch == quote) quote = 0;
            continue;
        }
        if (ch == '/' && i + 1u < length && text[i + 1u] == '*') {
            size_t j = i + 2u;
            bool closed = false;
            for (; j + 1u < length; j++) {
                if ((unsigned char) text[j] >= 0x80u) non_ascii = true;
                if (text[j] == '*' && text[j + 1u] == '/') {
                    i = j + 1u;
                    closed = true;
                    break;
                }
            }
            if (!closed) break;
            continue;
        }
        if (ch == '\\' && i + 1u < length) {
            i++;
            if ((unsigned char) text[i] >= 0x80u) non_ascii = true;
            continue;
        }
        if (ch == '"' || ch == '\'') quote = ch;
        else if (ch == '[') bracket++;
        else if (ch == ']' && bracket > 0) bracket--;
        else if (ch == '(') paren++;
        else if (ch == ')' && paren > 0) paren--;
        else if (ch == '{' && bracket == 0 && paren == 0) {
            if (!non_ascii) {
                found = i <= (size_t) INT32_MAX ? (int32_t) i : -1;
            } else {
                int64_t units = 0;
                for (size_t k = 0; k < i; k++) {
                    unsigned char b = (unsigned char) text[k];
                    if ((b & 0xc0u) != 0x80u) units += b >= 0xf0u ? 2 : 1;
                }
                found = units <= (int64_t) INT32_MAX ? (int32_t) units : -1;
            }
            break;
        }
    }
    JS_FreeCString(context, text);
    return JS_NewInt32(context, found);
}

/* __tilefinchFontShorthandValid(text): whether `text` parses as a CSS font
   shorthand value by the cascade's own parser (document.fonts.check and
   load use it), with the realm's stylesheet for viewport units when there
   is one. __tilefinchCanvasFont(text, true) answers a valid one with
   [italic, weight, size, family], size in pixels, or negative in ems and
   below -4096 in root ems. */
JSValue js_font_shorthand_valid(JSContext *context, JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (argc < 1)
        return JS_ThrowTypeError(context, "CSS statement scanner requires text");
    size_t length = 0;
    const char *text = JS_ToCStringLen(context, &length, argv[0]);
    if (text == NULL) return JS_EXCEPTION;
    ComputedStyle font = {0};
    const Stylesheet *sheet = bridge == NULL ? NULL : bridge->stylesheet;
    struct StyleLongValue *mark = sheet == NULL ? NULL : sheet->long_values;
    bool valid = style_parse_font_shorthand(sheet, text, length, &font);
    style_long_values_end(sheet, mark);
    JS_FreeCString(context, text);
    if (!valid || argc < 2) return JS_NewBool(context, valid);
    double size = computed_style_font_size_fixed(&font) / 64.0;
    if (font.font_size_unit != FONT_SIZE_UNIT_ABSOLUTE)
        size = -font.font_size / 1000.0
            - (font.font_size_unit == FONT_SIZE_UNIT_REM ? 4096.0 : 0.0);
    double values[] = {font.font_italic, font.font_weight, size,
                       font.font_family > FONT_METRIC_SERIF ? FONT_SANS
                                                            : font.font_family};
    JSValue result = JS_NewArray(context);
    for (uint32_t i = 0; i < 4u && !JS_IsException(result); i++) {
        if (js_rt_define_index(context, result, i,
                               JS_NewFloat64(context, values[i])) < 0) {
            JS_FreeValue(context, result);
            return JS_EXCEPTION;
        }
    }
    return result;
}

typedef struct {
    JSContext *context;
    JSValue list;
    ScriptAuthorFonts fonts;
    const WebFontSet *loaded;
    uint32_t count;
} CssFontFaceList;

/* Takes the value. */
static bool js_css_font_face_append(CssFontFaceList *list, JSValue value)
{
    return js_rt_define_index(list->context, list->list, list->count++,
                              value) >= 0;
}

static bool js_css_font_face_rule(void *opaque,
                                  const StylesheetWebFontRule *rule)
{
    CssFontFaceList *list = opaque;
    unsigned state = 2u;
    if (list->fonts.known && rule->family_slot == UINT_MAX) {
        state = 0u;
    } else if (list->fonts.known) {
        const WebFontFamilyFaces *faces =
            &list->loaded->families[rule->family_slot];
        unsigned bit = rule->family_slot * TILEFINCH_WEB_FONT_WEIGHT_LIMIT
            + rule->face_slot;
        if (faces->faces[rule->face_slot].loaded)
            state = list->fonts.pending ? 1u : 2u;
        else if ((list->fonts.used >> bit & 1u) == 0) state = 0u;
        else state = list->fonts.pending ? 1u : 3u;
    }
    char weight[24];
    snprintf(weight, sizeof(weight), rule->weight_max == 0 ? "%u" : "%u %u",
             rule->weight, rule->weight_max);
    JSContext *context = list->context;
    return js_css_font_face_append(list, JS_NewString(context, rule->family))
        && js_css_font_face_append(list, JS_NewString(context, weight))
        && js_css_font_face_append(
               list, JS_NewString(context, rule->italic ? "italic" : "normal"))
        && js_css_font_face_append(list, JS_NewUint32(context, state));
}

/* __tilefinchCssFontFaces([family, weight]) gives the page's @font-face
   rules: whether a layout with other faces may still come, then the family,
   the weight (or two), the style and the state of each face: 0 no text uses
   it, 1 on its way, 2 laid out with, 3 failed. It asks for the face it is
   given. A realm whose fonts the session does not load reports them there. */
JSValue js_css_font_faces(JSContext *context, JSValueConst this_value,
                          int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    Stylesheet *sheet = bridge == NULL ? NULL
        : (Stylesheet *) bridge->stylesheet;
    CssFontFaceList list = {
        .context = context,
        .fonts.main_document = bridge != NULL && bridge->host != NULL
            && bridge->host->document_scope
                != SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME
    };
    bool answered = bridge != NULL && bridge->author_fonts != NULL
        && bridge->author_fonts(bridge->author_fonts_opaque, &list.fonts);
    if (argc > 1 && answered && list.fonts.known) {
        uint32_t weight = 400;
        const char *family = JS_ToCString(context, argv[0]);
        if (family == NULL || JS_ToUint32(context, &weight, argv[1]) < 0) {
            JS_FreeCString(context, family);
            return JS_EXCEPTION;
        }
        /* Re-read sheet after argument coercion in case toString/valueOf
           rebuilt the stylesheet. */
        sheet = (Stylesheet *) bridge->stylesheet;
        unsigned slot = 0;
        if (stylesheet_web_font_family_slot(sheet, family, &slot)) {
            stylesheet_web_font_want_weight(
                sheet, slot, weight,
                (uint8_t) (list.fonts.used
                               >> (slot * TILEFINCH_WEB_FONT_WEIGHT_LIMIT)
                           & ((1u << TILEFINCH_WEB_FONT_WEIGHT_LIMIT) - 1u)));
            stylesheet_use_web_font(sheet, slot, weight);
            list.fonts.asked = true;
            (void) bridge->author_fonts(bridge->author_fonts_opaque,
                                        &list.fonts);
        }
        JS_FreeCString(context, family);
    }
    sheet = bridge == NULL ? NULL : (Stylesheet *) bridge->stylesheet;
    list.loaded = stylesheet_web_font_set(sheet);
    list.list = JS_NewArray(context);
    if (JS_IsException(list.list)) return list.list;
    if (js_css_font_face_append(&list, JS_NewBool(context, list.fonts.pending))
        && stylesheet_visit_web_font_rules(sheet, js_css_font_face_rule,
                                           &list)) return list.list;
    JS_FreeValue(context, list.list);
    return JS_EXCEPTION;
}

/* __tilefinchSetAdoptedSheets(rootHandle, [sheetHandles]): rootHandle 0
   is the document, otherwise a shadow root's carrier. Every sheet must have
   been given text first. False (nothing changes) when a bound refuses. */
JS_RT_GUARDED_NATIVE(, js_dom_set_adopted_sheets)(JSContext *context,
                                  JSValueConst this_value,
                                  int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->document == NULL || argc < 2)
        return JS_FALSE;
    int64_t root_handle = 0;
    if (JS_ToInt64(context, &root_handle, argv[0]) < 0) return JS_EXCEPTION;
    lxb_dom_node_t *root = NULL;
    if (root_handle != 0) {
        root = js_rt_bridge_node_arg(context, bridge, argv[0]);
        if (JS_HasException(context)) return JS_EXCEPTION;
        if (root == NULL) return JS_FALSE;
    }
    int64_t length = 0;
    JSValue length_value = JS_GetPropertyStr(context, argv[1], "length");
    if (JS_IsException(length_value)) return JS_EXCEPTION;
    int status = JS_ToInt64(context, &length, length_value);
    JS_FreeValue(context, length_value);
    if (status < 0) return JS_EXCEPTION;
    if (length < 0 || length > (int64_t) DOCUMENT_ADOPTED_SHEETS_PER_ROOT)
        return JS_FALSE;
    lxb_dom_node_t *sheets[DOCUMENT_ADOPTED_SHEETS_PER_ROOT];
    for (int64_t i = 0; i < length; i++) {
        JSValue item = JS_GetPropertyUint32(context, argv[1], (uint32_t) i);
        if (JS_IsException(item)) return JS_EXCEPTION;
        sheets[i] = js_rt_bridge_node_arg(context, bridge, item);
        JS_FreeValue(context, item);
        if (JS_HasException(context)) return JS_EXCEPTION;
        if (sheets[i] == NULL
            || !document_constructed_sheet_known(bridge->document, sheets[i]))
            return JS_FALSE;
    }
    uint64_t before = document_adopted_sheets_signature(bridge->document);
    lxb_dom_node_t *released[DOCUMENT_ADOPTED_SHEETS_PER_ROOT];
    size_t released_count = 0;
    if (!document_adoption_set(bridge->document, root, sheets,
                               (size_t) length, released, &released_count))
        return JS_FALSE;
    for (int64_t i = 0; i < length; i++) {
        size_t slot = js_dom_bridge_node_index_find(bridge, sheets[i]);
        if (slot != SIZE_MAX) bridge_pin_node_slot(bridge, slot);
    }
    if (document_adopted_sheets_signature(bridge->document) != before)
        bridge_note_adopted_styles_changed(bridge, root);
    for (size_t i = 0; i < released_count; i++)
        js_dom_bridge_adopted_sheet_unpin(bridge, released[i]);
    return JS_TRUE;
}

static bool selector_list_matches(lxb_dom_node_t *node,
                                  const char *selector, size_t length,
                                  const lxb_dom_node_t *scope)
{
    size_t start = 0;
    int square = 0, round = 0;
    char quote = 0;
    bool escaped = false;
    for (size_t i = 0; i <= length; i++) {
        char value = i < length ? selector[i] : ',';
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
        if (value == ',' && square == 0 && round == 0) {
            size_t first = start, last = i;
            while (first < last
                   && isspace((unsigned char) selector[first])) first++;
            while (last > first
                   && isspace((unsigned char) selector[last - 1])) last--;
            if (last > first
                && style_selector_matches_scoped(
                    node, selector + first, last - first, scope)) return true;
            start = i + 1;
        }
    }
    return false;
}

/* The longest selector text a DOM query takes; past it nothing matches.
   Bounds the work each visited element costs. */
#define DOM_QUERY_SELECTOR_TEXT_LIMIT (64u * 1024u)

/* A query's selector list, prepared once for the whole walk: a page's
   long list in further parts, each of which holds as many as one list. */
#define BRIDGE_QUERY_PART_LIMIT 32u
typedef struct BridgeQueryPart BridgeQueryPart;
struct BridgeQueryPart {
    BridgeQueryPart *next;
    StyleQuerySelectorList list;
};
typedef struct {
    BridgeQueryPart first;
    Budget *budget;
    /* What no part holds, matched from its text; NULL for nothing. */
    const char *text;
    size_t length;
} BridgeQuerySelector;

static void bridge_query_selector_prepare(DomBridge *bridge,
                                          BridgeQuerySelector *query,
                                          const char *text, size_t length)
{
    query->budget = bridge->budget;
    query->first.next = NULL;
    query->text = NULL;
    query->length = 0;
    BridgeQueryPart *part = &query->first;
    for (unsigned parts = 1u;
         !style_query_selector_list_prepare(&part->list, text, length);
         parts++) {
        text += part->list.rest;
        length -= part->list.rest;
        BridgeQueryPart *next = parts >= BRIDGE_QUERY_PART_LIMIT ? NULL
            : budget_malloc(query->budget, sizeof(*next));
        if (next == NULL) {
            query->text = text;
            query->length = length;
            return;
        }
        next->next = NULL;
        part->next = next;
        part = next;
    }
}

static void bridge_query_selector_release(BridgeQuerySelector *query)
{
    for (BridgeQueryPart *part = query->first.next; part != NULL;) {
        BridgeQueryPart *next = part->next;
        budget_free(query->budget, part);
        part = next;
    }
}

static bool bridge_query_selector_matches(const BridgeQuerySelector *query,
                                          lxb_dom_node_t *node,
                                          const lxb_dom_node_t *scope)
{
    for (const BridgeQueryPart *part = &query->first; part != NULL;
         part = part->next)
        if (style_query_selector_list_matches(&part->list, node, scope))
            return true;
    return query->text != NULL
        && selector_list_matches(node, query->text, query->length, scope);
}

static void dom_document_order_climb(
    DomDocumentOrderTraversal *traversal, lxb_dom_node_t *node, size_t limit)
{
    lxb_dom_node_t *at = node;
    size_t climbed = 0;
    while (at != NULL && at != traversal->boundary
           && at->next == NULL
           && climbed++ < limit) {
        at = at->parent;
    }
    if (climbed >= limit) traversal->exhausted = true;
    traversal->next = at == NULL || at == traversal->boundary
        || climbed >= limit ? NULL : at->next;
    traversal->next_depth = climbed > traversal->current_depth
        ? 0 : traversal->current_depth - climbed;
}

/* Pre-order traversal using DOM parent/sibling links instead of a PSP stack
   frame per nesting level. `boundary` is included when it is also `next`,
   but traversal never escapes through that node's following sibling. */
lxb_dom_node_t *dom_document_order_next(
    DomDocumentOrderTraversal *traversal)
{
    if (traversal == NULL || traversal->next == NULL) return NULL;
    size_t limit = traversal->visit_limit == 0
        ? DOM_TRAVERSAL_VISIT_LIMIT : traversal->visit_limit;
    if (traversal->visited >= limit) {
        traversal->exhausted = true;
        return NULL;
    }
    lxb_dom_node_t *node = traversal->next;
    traversal->visited++;
    traversal->current_depth = traversal->next_depth;
    if (node->first_child != NULL) {
        traversal->next = node->first_child;
        traversal->next_depth = traversal->current_depth + 1u;
        return node;
    }
    dom_document_order_climb(traversal, node, limit);
    return node;
}

void dom_document_order_skip_children(DomDocumentOrderTraversal *traversal,
                                      lxb_dom_node_t *node)
{
    /* A node without children has already moved past itself. */
    if (traversal == NULL || node == NULL || node->first_child == NULL
        || traversal->next != node->first_child) return;
    dom_document_order_climb(
        traversal, node, traversal->visit_limit == 0
            ? DOM_TRAVERSAL_VISIT_LIMIT : traversal->visit_limit);
}

static lxb_dom_node_t *selector_query(
    DomBridge *bridge, lxb_dom_node_t *node,
    const lxb_dom_node_t *boundary, const char *selector, size_t length)
{
    DomDocumentOrderTraversal traversal = {
        .next = node, .boundary = boundary
    };
    size_t shadow_depth = SIZE_MAX;
    BridgeQuerySelector query;
    bridge_query_selector_prepare(bridge, &query, selector, length);
    lxb_dom_node_t *at;
    while ((at = dom_document_order_next(&traversal)) != NULL) {
        if (bridge_query_node_hidden_by_shadow(
                bridge, at, boundary, &traversal, &shadow_depth)) continue;
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (bridge_query_selector_matches(&query, at, boundary)) break;
    }
    bridge_query_selector_release(&query);
    return at;
}

JSValue js_dom_body(JSContext *context, JSValueConst this_value,
                    int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *body = document_body_node(bridge->document);
    return bridge_node_handle_value(context, bridge, body);
}

static lxb_dom_node_t *bridge_wrapper_node(JSContext *context,
                                           DomBridge *bridge,
                                           JSValueConst value,
                                           JSValueConst handle_value);

/* A write from the script the whole-document loader runs: keep the markup
   for the loader, which inserts it after the script once it returns. */
static JSValue bridge_whole_document_write(JSContext *context,
                                           DomBridge *bridge,
                                           JSValueConst value)
{
    size_t length = 0;
    const char *markup = JS_ToCStringLen(context, &length, value);
    if (markup == NULL) return JS_EXCEPTION;
    size_t used = bridge->whole_document_written_length;
    char *grown = length > DOCUMENT_PARSER_WRITE_PENDING_LIMIT - used ? NULL
        : budget_realloc(bridge->budget, bridge->whole_document_written,
                         used + length + 1u);
    if (grown != NULL) {
        memcpy(grown + used, markup, length);
        grown[used + length] = '\0';
        bridge->whole_document_written = grown;
        bridge->whole_document_written_length = used + length;
    }
    JS_FreeCString(context, markup);
    return grown != NULL ? JS_TRUE : JS_ThrowRangeError(
        context, "document.write input exceeds bounded size");
}

/* __tilefinchParserWrite(markup): document.write() while the document's
   parser runs a script and that script is document.currentScript (a
   microtask after it, or a handler it dispatched, included): the markup is
   inserted at the insertion point (document_parser_write). False when there
   is no such insertion point, so the bootstrap takes its other path; 0
   instead while an external classic or module script runs, whose write the
   bootstrap then ignores (HTML's ignore-destructive-writes counter). */
static JSValue bridge_no_insertion_point(JSContext *context,
                                         const DomBridge *bridge)
{
    return bridge->destructive_writes_ignored != 0
        ? JS_NewInt32(context, 0) : JS_FALSE;
}

JSValue js_dom_parser_write(JSContext *context, JSValueConst this_value,
                            int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 1) return JS_FALSE;
    lxb_dom_node_t *script =
        document_parser_executing_script(bridge->document);
    if (script == NULL && bridge->whole_document_writer != NULL)
        return bridge_whole_document_write(context, bridge, argv[0]);
    int64_t handle = script == NULL ? 0
        : js_rt_bridge_find_node_handle(bridge, script);
    JSValue handle_value = JS_NewInt64(context, handle);
    if (handle == 0
        || bridge_wrapper_node(context, bridge, bridge->current_script,
                               handle_value) != script)
        return bridge_no_insertion_point(context, bridge);
    size_t length = 0;
    const char *markup = JS_ToCStringLen(context, &length, argv[0]);
    if (markup == NULL) return JS_EXCEPTION;
    DocumentWriteOutcome outcome =
        document_parser_write(bridge->document, markup, length);
    JS_FreeCString(context, markup);
    switch (outcome) {
    case DOCUMENT_WRITE_NO_INSERTION_POINT:
        return bridge_no_insertion_point(context, bridge);
    case DOCUMENT_WRITE_REFUSED:
        return JS_ThrowRangeError(
            context, "document.write input exceeds bounded size");
    case DOCUMENT_WRITE_FAILED:
        /* A failed parser abandons the page: stop the script here, as a
           refused allocation does, instead of running on over it. */
        return js_rt_throw_task_interruption(
            context, "document.write: the page's parser failed");
    case DOCUMENT_WRITE_INSERTED:
    case DOCUMENT_WRITE_IGNORED:
    default:
        return JS_TRUE;
    }
}

JSValue js_dom_document_element(JSContext *context,
                                JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *root = lxb_dom_interface_node(bridge->document->html);
    lxb_dom_node_t *html = selector_query(
        bridge, root, root, "html", 4);
    return bridge_node_handle_value(context, bridge, html);
}

JSValue js_dom_query(JSContext *context, JSValueConst this_value,
                     int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (argc < 1) return JS_NewInt64(context, 0);
    size_t length = 0;
    const char *selector = JS_ToCStringLen(context, &length, argv[0]);
    if (selector == NULL) return JS_EXCEPTION;
    lxb_dom_node_t *scope = argc > 1
        ? js_rt_bridge_node_arg(context, bridge, argv[1]) : NULL;
    if (JS_HasException(context)) {
        JS_FreeCString(context, selector);
        return JS_EXCEPTION;
    }
    lxb_dom_node_t *root = scope == NULL
        ? lxb_dom_interface_node(bridge->document->html)
        : scope->first_child;
    const lxb_dom_node_t *boundary = scope == NULL ? root : scope;
    lxb_dom_node_t *found = length <= DOM_QUERY_SELECTOR_TEXT_LIMIT
                            ? selector_query(bridge, root, boundary,
                                             selector, length)
                            : NULL;
    JS_FreeCString(context, selector);
    return bridge_node_handle_value(context, bridge, found);
}

/* Results one querySelectorAll or descendant walk may return. Every result
   holds its own node handle, so the handle table is the real bound: a walk
   needing more handles than the table can give throws the handle-exhausted
   error instead of returning a short list. One past the largest table keeps
   the walk going until that failing registration rather than truncating
   silently (a fixed cap of 128, later 4,096, cut whole-document walks
   short on large pages). */
#define DOM_QUERY_RESULT_LIMIT (SCRIPT_DOM_HANDLE_SLOT_CAPACITY_MAX + 1u)

/* getElementsByTagName's test (DOM standard; Chromium measured 2026-11-10,
   Chrome 156): in an HTML document an HTML element's qualified name must
   equal `name` ASCII-lower-cased, any other element's must equal `name`
   exactly (linearGradient, p:Foo); elsewhere every name is exact. */
static bool bridge_element_has_qualified_name(const lxb_dom_node_t *node,
                                              const char *name,
                                              size_t length)
{
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    size_t have_length = 0;
    const char *have = (const char *) lxb_dom_element_qualified_name(
        lxb_dom_interface_element((lxb_dom_node_t *) node), &have_length);
    if (have == NULL || have_length != length) return false;
    if (node->ns != LXB_NS_HTML || node->owner_document == NULL
        || node->owner_document->type != LXB_DOM_DOCUMENT_DTYPE_HTML)
        return memcmp(have, name, length) == 0;
    for (size_t at = 0; at < length; at++) {
        char wanted = name[at] >= 'A' && name[at] <= 'Z'
            ? (char) (name[at] + ('a' - 'A')) : name[at];
        if (have[at] != wanted) return false;
    }
    return true;
}

/* False when a match could not be given a handle. With `by_name` the text
   is a qualified name matched as getElementsByTagName does, not a
   selector. */
static bool query_all_nodes(DomBridge *bridge, lxb_dom_node_t *node,
                            const lxb_dom_node_t *boundary,
                            const char *selector, size_t length,
                            bool by_name,
                            JSContext *context, JSValue array,
                            uint32_t *count, uint32_t result_limit)
{
    DomDocumentOrderTraversal traversal = {
        .next = node, .boundary = boundary
    };
    size_t shadow_depth = SIZE_MAX;
    BridgeQuerySelector query;
    bool complete = true;
    if (!by_name)
        bridge_query_selector_prepare(bridge, &query, selector, length);
    for (lxb_dom_node_t *at = dom_document_order_next(&traversal);
         at != NULL && *count < result_limit;
         at = dom_document_order_next(&traversal)) {
        if (bridge_query_node_hidden_by_shadow(
                bridge, at, boundary, &traversal, &shadow_depth)) continue;
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (by_name ? bridge_element_has_qualified_name(at, selector, length)
            : bridge_query_selector_matches(&query, at, boundary)) {
            int64_t handle = js_rt_bridge_register_node(bridge, at);
            if (handle == 0) {
                complete = false;
                break;
            }
            if (js_rt_define_index(
                    context, array, (*count)++,
                    JS_NewInt64(context, handle)) < 0) {
                complete = false;
                break;
            }
        }
    }
    if (!by_name) bridge_query_selector_release(&query);
    return complete;
}

static JSValue dom_query_all(JSContext *context, int argc,
                             JSValueConst *argv, bool by_name)
{
    DomBridge *bridge = JS_GetContextOpaque(context);
    JSValue array = JS_NewArray(context);
    if (argc < 1 || JS_IsException(array)) return array;
    size_t length = 0;
    const char *selector = JS_ToCStringLen(context, &length, argv[0]);
    if (selector == NULL) { JS_FreeValue(context, array); return JS_EXCEPTION; }
    lxb_dom_node_t *scope = argc > 1
        ? js_rt_bridge_node_arg(context, bridge, argv[1]) : NULL;
    if (JS_HasException(context)) {
        JS_FreeCString(context, selector);
        JS_FreeValue(context, array);
        return JS_EXCEPTION;
    }
    lxb_dom_node_t *root = scope == NULL
        ? lxb_dom_interface_node(bridge->document->html)
        : scope->first_child;
    const lxb_dom_node_t *boundary = scope == NULL ? root : scope;
    int64_t requested = DOM_QUERY_RESULT_LIMIT;
    if (argc > 2 && JS_ToInt64(context, &requested, argv[2]) < 0) {
        JS_FreeCString(context, selector);
        JS_FreeValue(context, array);
        return JS_EXCEPTION;
    }
    uint32_t result_limit = requested <= 0 ? 0
        : (requested > DOM_QUERY_RESULT_LIMIT
               ? DOM_QUERY_RESULT_LIMIT : (uint32_t) requested);
    uint32_t count = 0;
    bool complete = length > DOM_QUERY_SELECTOR_TEXT_LIMIT || result_limit == 0 || root == NULL
        || query_all_nodes(bridge, root, boundary, selector, length,
                           by_name, context, array, &count, result_limit);
    JS_FreeCString(context, selector);
    if (!complete) {
        JS_FreeValue(context, array);
        return bridge_throw_handles_exhausted(context);
    }
    return array;
}

JS_RT_GUARDED_NATIVE(, js_dom_query_all)(JSContext *context,
                         JSValueConst this_value,
                         int argc, JSValueConst *argv)
{
    (void) this_value;
    return dom_query_all(context, argc, argv, false);
}

JS_RT_GUARDED_NATIVE(static, js_dom_query_all_by_name)(JSContext *context,
                         JSValueConst this_value,
                         int argc, JSValueConst *argv)
{
    (void) this_value;
    return dom_query_all(context, argc, argv, true);
}

JS_RT_GUARDED_NATIVE(, js_dom_matches)(JSContext *context, JSValueConst this_value,
                       int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || argc < 2) return JS_FALSE;
    size_t length = 0;
    const char *selector = JS_ToCStringLen(context, &length, argv[1]);
    if (selector == NULL) return JS_EXCEPTION;
    bool matches = length <= DOM_QUERY_SELECTOR_TEXT_LIMIT
        && selector_list_matches(node, selector, length, node);
    JS_FreeCString(context, selector);
    return JS_NewBool(context, matches);
}

/* Element.closest() without a wrapper per ancestor: the element, then its
   element ancestors as parentElement reaches them (stopping at the document,
   a fragment, a shadow-root carrier, or a hidden parent), with the selector
   prepared once and each candidate as its own :scope, as matches() does.
   Returns the first match's handle; 0 for none; or minus the handle of a
   parentless subtree root, where script continues through a JavaScript-side
   detached parent if that root has one. */
JS_RT_GUARDED_NATIVE(, js_dom_closest)(JSContext *context, JSValueConst this_value,
                       int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || argc < 2 || node->type != LXB_DOM_NODE_TYPE_ELEMENT)
        return JS_NewInt64(context, 0);
    size_t length = 0;
    const char *selector = JS_ToCStringLen(context, &length, argv[1]);
    if (selector == NULL) return JS_EXCEPTION;
    int64_t found = 0;
    bool registered = false;
    if (length <= DOM_QUERY_SELECTOR_TEXT_LIMIT) {
        BridgeQuerySelector query;
        bridge_query_selector_prepare(bridge, &query, selector, length);
        lxb_dom_node_t *at = node;
        for (unsigned steps = 0; steps < DOM_ROOT_NODE_ANCESTOR_LIMIT;
             steps++) {
            if (bridge_query_selector_matches(&query, at, at)) {
                found = js_rt_bridge_register_node(bridge, at);
                registered = true;
                break;
            }
            lxb_dom_node_t *parent = at->parent;
            if (parent == NULL) {
                found = -js_rt_bridge_register_node(bridge, at);
                registered = true;
                break;
            }
            if (parent->type != LXB_DOM_NODE_TYPE_ELEMENT
                || bridge_node_is_shadow_root(bridge, parent)) break;
            at = parent;
        }
        bridge_query_selector_release(&query);
    }
    JS_FreeCString(context, selector);
    if (registered && found == 0)
        return bridge_throw_handles_exhausted(context);
    return JS_NewInt64(context, found);
}

static bool js_values_strict_equal(JSContext *context,
                                   JSValueConst left, JSValueConst right)
{
    return JS_StrictEq(context, left, right);
}

static int64_t dom_method_scope_handle(JSContext *context,
                                       JSValueConst this_value)
{
    if (!JS_IsObject(this_value)) {
        JS_ThrowTypeError(context, "DOM query called on incompatible receiver");
        return -1;
    }
    JSValue handle_value = JS_GetPropertyStr(context, this_value, "__handle");
    if (JS_IsException(handle_value)) return -1;
    if (!JS_IsUndefined(handle_value)) {
        int64_t handle = 0;
        int converted = JS_ToInt64(context, &handle, handle_value);
        JS_FreeValue(context, handle_value);
        if (converted < 0 || handle <= 0) {
            if (converted >= 0)
                JS_ThrowTypeError(context,
                                  "DOM query called on incompatible receiver");
            return -1;
        }
        return handle;
    }
    JS_FreeValue(context, handle_value);

    JSValue global = JS_GetGlobalObject(context);
    JSValue document = JS_IsException(global) ? JS_EXCEPTION :
                       JS_GetPropertyStr(context, global, "document");
    bool is_document = !JS_IsException(global) &&
                       !JS_IsException(document) &&
                       js_values_strict_equal(context, this_value, document);
    JS_FreeValue(context, document);
    JS_FreeValue(context, global);
    if (!is_document) {
        JS_ThrowTypeError(context, "DOM query called on incompatible receiver");
        return -1;
    }
    return 0;
}

JSValue js_rt_wrap_dom_handle(JSContext *context, JSValueConst handle)
{
    DomBridge *bridge = JS_GetContextOpaque(context);
    JSValueConst wrap = bridge == NULL ? JS_UNDEFINED
        : js_rt_bridge_trusted_hook(bridge, SCRIPT_HOST_WRAP_NODE);
    if (!JS_IsFunction(context, wrap)) {
        return JS_ThrowInternalError(
            context, "trusted DOM wrapper is unavailable");
    }
    return JS_Call(context, wrap, JS_UNDEFINED, 1, &handle);
}

JSValue js_rt_bridge_wrap_node(JSContext *context, DomBridge *bridge,
                               lxb_dom_node_t *node)
{
    JSValue handle = bridge_node_handle_value(context, bridge, node);
    if (JS_IsException(handle)) return handle;
    JSValue wrapped = js_rt_wrap_dom_handle(context, handle);
    JS_FreeValue(context, handle);
    return wrapped;
}

int64_t js_rt_document_scope(JSContext *context, JSValueConst value)
{
    JSValue handle_value = JS_GetPropertyStr(context, value, "__handle");
    if (JS_IsException(handle_value)) return -2;
    if (!JS_IsUndefined(handle_value)) {
        int64_t handle = 0;
        int converted = JS_ToInt64(context, &handle, handle_value);
        JS_FreeValue(context, handle_value);
        if (converted < 0) return -2;
        DomBridge *bridge = JS_GetContextOpaque(context);
        size_t slot = 0;
        return handle > 0
            && js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)
            && bridge->nodes[slot]->type == LXB_DOM_NODE_TYPE_DOCUMENT
            ? handle : -1;
    }
    JSValue global = JS_GetGlobalObject(context);
    JSValue document = JS_IsException(global) ? JS_EXCEPTION
        : JS_GetPropertyStr(context, global, "document");
    JS_FreeValue(context, global);
    if (JS_IsException(document)) return -2;
    bool realm_document = js_values_strict_equal(context, value, document);
    JS_FreeValue(context, document);
    return realm_document ? 0 : -1;
}

bool js_rt_element_walk_init(DomElementWalk *walk, DomBridge *bridge,
                             int64_t scope)
{
    *walk = (DomElementWalk) { .bridge = bridge, .shadow_depth = SIZE_MAX };
    if (bridge == NULL || bridge->document == NULL
        || bridge->document->html == NULL) return false;
    lxb_dom_node_t *root = lxb_dom_interface_node(bridge->document->html);
    walk->boundary = root;
    if (scope != 0) {
        size_t slot = 0;
        if (!js_rt_bridge_node_slot_for_handle(bridge, scope, &slot)
            || bridge->nodes[slot]->type != LXB_DOM_NODE_TYPE_DOCUMENT)
            return false;
        walk->boundary = bridge->nodes[slot];
        root = bridge->nodes[slot]->first_child;
    }
    walk->traversal = (DomDocumentOrderTraversal) {
        .next = root, .boundary = walk->boundary
    };
    return true;
}

lxb_dom_node_t *js_rt_element_walk_next(DomElementWalk *walk)
{
    for (lxb_dom_node_t *at = dom_document_order_next(&walk->traversal);
         at != NULL; at = dom_document_order_next(&walk->traversal)) {
        if (bridge_query_node_hidden_by_shadow(
                walk->bridge, at, walk->boundary, &walk->traversal,
                &walk->shadow_depth)) continue;
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT) return at;
    }
    return NULL;
}

static lxb_dom_node_t *find_element_id_exact(DomBridge *bridge,
                                             lxb_dom_node_t *node,
                                             const char *identifier,
                                             size_t length)
{
    DomDocumentOrderTraversal traversal = {
        .next = node, .boundary = node
    };
    size_t shadow_depth = SIZE_MAX;
    for (lxb_dom_node_t *at = dom_document_order_next(&traversal);
         at != NULL; at = dom_document_order_next(&traversal)) {
        if (bridge_query_node_hidden_by_shadow(
                bridge, at, node, &traversal, &shadow_depth)) continue;
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        /* Lexbor keeps each element's id attribute at hand; reading it
           avoids a by-name attribute search per element. */
        lxb_dom_attr_t *id =
            lxb_dom_element_id_attribute(lxb_dom_interface_element(at));
        if (id == NULL) continue;
        size_t value_length = 0;
        const lxb_char_t *value = lxb_dom_attr_value(id, &value_length);
        if (value != NULL && value_length == length
            && memcmp(value, identifier, length) == 0) return at;
    }
    return NULL;
}

/* document.write() inserts nodes without passing through the bridge's
   mutation path: take its writes into the DOM versions the realm's caches
   compare, the document base (a written <base>) and the computed-style
   cache. */
void js_rt_bridge_note_parser_writes(DomBridge *bridge)
{
    if (bridge == NULL || bridge->document == NULL
        || bridge->parser_writes_seen == bridge->document->parser_writes)
        return;
    script_runtime_end_parser_layouts(bridge->host);
    bridge->parser_writes_seen = bridge->document->parser_writes;
    bridge->dom_version++;
    bridge->dom_structure_version++;
    bridge->tree_version++;
    bridge->document_base_dirty = true;
    bridge->computed_style_cache.dirty_all = true;
}

void js_rt_bridge_note_parser_writes_for_layout(DomBridge *bridge)
{
    js_rt_bridge_note_parser_writes(bridge);
    js_rt_bridge_settle_pending_sheets(bridge);
    if (bridge == NULL || bridge->document == NULL
        || bridge->parser_writes_laid_out == bridge->document->parser_writes)
        return;
    bridge->parser_writes_laid_out = bridge->document->parser_writes;
    if (bridge->relayout_dirty != NULL) *bridge->relayout_dirty = true;
}

/* Empties the memo when the DOM may have changed since it was filled. */
static DomIdMemo *dom_id_memo_current(DomBridge *bridge)
{
    DomIdMemo *memo = &bridge->id_memo;
    js_rt_bridge_note_parser_writes(bridge);
    uint64_t host = document_style_generation();
    if (memo->structure_version != bridge->dom_structure_version
        || memo->host_generation != host) {
        memset(memo, 0, sizeof(*memo));
        memo->structure_version = bridge->dom_structure_version;
        memo->host_generation = host;
    }
    return memo;
}

static bool dom_id_memo_find(DomBridge *bridge, const char *identifier,
                             size_t length, lxb_dom_node_t **found)
{
    if (length > DOM_ID_MEMO_KEY_BYTES) return false;
    DomIdMemo *memo = dom_id_memo_current(bridge);
    for (size_t i = 0; i < DOM_ID_MEMO_ENTRIES; i++) {
        const DomIdMemoEntry *entry = &memo->entries[i];
        if (entry->length != length
            || memcmp(entry->key, identifier, length) != 0) continue;
        *found = entry->node;
        return true;
    }
    return false;
}

static void dom_id_memo_store(DomBridge *bridge, const char *identifier,
                              size_t length, lxb_dom_node_t *found)
{
    if (length > DOM_ID_MEMO_KEY_BYTES) return;
    DomIdMemo *memo = dom_id_memo_current(bridge);
    DomIdMemoEntry *entry = &memo->entries[memo->next];
    memo->next = (uint8_t) ((memo->next + 1u) % DOM_ID_MEMO_ENTRIES);
    entry->node = found;
    entry->length = (uint8_t) length;
    memcpy(entry->key, identifier, length);
}

JSValue js_dom_get_element_by_id_method(
JSContext *context, JSValueConst this_value,
int argc, JSValueConst *argv)
{
    int64_t scope = dom_method_scope_handle(context, this_value);
    if (scope != 0) {
        if (tilefinch_trace_script_failures()) {
            fprintf(stderr, "dom-get-element-by-id incompatible scope=%lld\n",
                    (long long) scope);
        }
        return js_rt_throw_type_error_if_clear(
            context, "DOM query called on incompatible receiver");
    }
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 1) return JS_NULL;
    size_t length = 0;
    const char *identifier = JS_ToCStringLen(context, &length, argv[0]);
    if (identifier == NULL) return JS_EXCEPTION;
    lxb_dom_node_t *root = lxb_dom_interface_node(bridge->document->html);
    /* getElementById("") is null even when an element has id="". */
    lxb_dom_node_t *found = NULL;
    if (length != 0
        && !dom_id_memo_find(bridge, identifier, length, &found)) {
        found = find_element_id_exact(bridge, root, identifier, length);
        if (bridge->result != NULL)
            js_rt_saturating_add_size(&bridge->result->element_id_walks, 1);
        dom_id_memo_store(bridge, identifier, length, found);
    }
    JS_FreeCString(context, identifier);
    if (found == NULL) return JS_NULL;
    JSValue handle = bridge_node_handle_value(context, bridge, found);
    if (JS_IsException(handle)) return handle;
    JSValue wrapped = js_rt_wrap_dom_handle(context, handle);
    JS_FreeValue(context, handle);
    return wrapped;
}

static JSValue simple_id_selector_value(JSContext *context,
                                        JSValueConst selector)
{
    size_t length = 0;
    const char *text = JS_ToCStringLen(context, &length, selector);
    if (text == NULL) return JS_EXCEPTION;
    bool simple = length > 1 && length <= 129 && text[0] == '#';
    for (size_t i = 1; simple && i < length; i++) {
        unsigned char byte = (unsigned char) text[i];
        simple = isalnum(byte) || byte == '-' || byte == '_';
    }
    JSValue value = simple
        ? JS_NewStringLen(context, text + 1, length - 1) : JS_UNDEFINED;
    JS_FreeCString(context, text);
    return value;
}

JSValue js_dom_query_selector_method(JSContext *context,
                                     JSValueConst this_value,
                                     int argc, JSValueConst *argv)
{
    int64_t scope = dom_method_scope_handle(context, this_value);
    if (scope < 0) return JS_EXCEPTION;
    JSValue selector = argc > 0 ? argv[0] : JS_UNDEFINED;
    if (scope == 0 && JS_IsString(selector)) {
        size_t len = 0;
        const char *text = JS_ToCStringLen(context, &len, selector);
        if (text == NULL) return JS_EXCEPTION;
        bool valid_ident = len > 1 && len <= 129 && text[0] == '#'
            && (isalpha((unsigned char) text[1]) || text[1] == '_');
        for (size_t i = 2; valid_ident && i < len; i++) {
            unsigned char byte = (unsigned char) text[i];
            valid_ident = isalnum(byte) || byte == '-' || byte == '_';
        }
        if (valid_ident) {
            JSValue identifier = JS_NewStringLen(context, text + 1, len - 1);
            JS_FreeCString(context, text);
            if (JS_IsException(identifier)) return identifier;
            JSValue by_id = js_dom_get_element_by_id_method(
                context, this_value, 1, &identifier);
            JS_FreeValue(context, identifier);
            return by_id;
        }
        JS_FreeCString(context, text);
    }
    JSValue handle = JS_NewInt64(context, scope);
    JSValue arguments[2] = { selector, handle };
    JSValue found = js_dom_query(context, JS_UNDEFINED, 2, arguments);
    JS_FreeValue(context, handle);
    if (JS_IsException(found)) return found;
    int64_t found_handle = 0;
    if (scope == 0 && JS_ToInt64(context, &found_handle, found) == 0
        && found_handle == 0) {
        JSValue identifier = simple_id_selector_value(context, selector);
        if (JS_IsException(identifier)) {
            JS_FreeValue(context, found);
            return identifier;
        }
        if (!JS_IsUndefined(identifier)) {
            JS_FreeValue(context, found);
            JSValue by_id = js_dom_get_element_by_id_method(
                context, this_value, 1, &identifier);
            JS_FreeValue(context, identifier);
            return by_id;
        }
        JS_FreeValue(context, identifier);
    }
    JSValue wrapped = js_rt_wrap_dom_handle(context, found);
    JS_FreeValue(context, found);
    return wrapped;
}

static JSValue js_nodelist_item(JSContext *context,
                                JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    int64_t index = -1;
    if (argc < 1) return JS_NULL;
    if (JS_ToInt64(context, &index, argv[0]) < 0) return JS_EXCEPTION;
    if (index < 0 || index > UINT32_MAX) return JS_NULL;
    JSValue value = JS_GetPropertyUint32(context, this_value,
                                         (uint32_t) index);
    if (JS_IsUndefined(value)) {
        JS_FreeValue(context, value);
        return JS_NULL;
    }
    return value;
}

/* querySelectorAll, or with `by_name` getElementsByTagName's list. With a
   `list_prototype` object, the static NodeList itself: an ordinary object
   of that prototype whose indices (enumerable, configurable, read-only)
   and length (configurable, read-only, not enumerable) are own data
   properties, exactly the object the bootstrap's nodeList() used to copy
   the result array into, built here without the copy. */
#define DOM_NODE_LIST_LIMIT 65536u
static JSValue dom_query_all_method(JSContext *context,
                                    JSValueConst this_value,
                                    int argc, JSValueConst *argv,
                                    bool by_name, JSValueConst list_prototype)
{
    int64_t scope = dom_method_scope_handle(context, this_value);
    if (scope < 0) return JS_EXCEPTION;
    JSValue selector = argc > 0 ? argv[0] : JS_UNDEFINED;
    JSValue handle = JS_NewInt64(context, scope);
    JSValue arguments[2] = { selector, handle };
    JSValue values = (by_name ? js_dom_query_all_by_name : js_dom_query_all)(
        context, JS_UNDEFINED, 2, arguments);
    JS_FreeValue(context, handle);
    if (JS_IsException(values)) return values;

    JSValue length_value = JS_GetPropertyStr(context, values, "length");
    uint32_t length = 0;
    if (JS_IsException(length_value)
        || JS_ToUint32(context, &length, length_value) < 0) {
        JS_FreeValue(context, length_value);
        JS_FreeValue(context, values);
        return JS_EXCEPTION;
    }
    JS_FreeValue(context, length_value);
    /* The list's own entries take the flags nodeList() gave them. */
    bool as_list = !by_name && JS_IsObject(list_prototype);
    const int entry_flags = JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE;
    JSValue list = JS_UNDEFINED;
    if (as_list) {
        list = JS_NewObjectProto(context, list_prototype);
        if (JS_IsException(list)) {
            JS_FreeValue(context, values);
            return list;
        }
    }
    JSValue target = as_list ? list : values;
    uint32_t list_length = length;
    if (scope == 0 && length == 0 && !by_name) {
        JSValue identifier = simple_id_selector_value(context, selector);
        if (JS_IsException(identifier)) {
            JS_FreeValue(context, list);
            JS_FreeValue(context, values);
            return identifier;
        }
        if (!JS_IsUndefined(identifier)) {
            JSValue by_id = js_dom_get_element_by_id_method(
                context, this_value, 1, &identifier);
            if (JS_IsException(by_id)
                || (!JS_IsNull(by_id)
                    && (as_list
                        ? JS_DefinePropertyValueUint32(context, list, 0,
                                                       by_id, entry_flags)
                        : js_rt_define_index(context, values, 0, by_id))
                           < 0)) {
                if (JS_IsNull(by_id)) JS_FreeValue(context, by_id);
                JS_FreeValue(context, identifier);
                JS_FreeValue(context, list);
                JS_FreeValue(context, values);
                return JS_EXCEPTION;
            }
            if (JS_IsNull(by_id)) JS_FreeValue(context, by_id);
            else list_length = 1;
        }
        JS_FreeValue(context, identifier);
    }
    for (uint32_t index = 0; index < length; index++) {
        JSValue found = JS_GetPropertyUint32(context, values, index);
        if (JS_IsException(found)) {
            JS_FreeValue(context, list);
            JS_FreeValue(context, values);
            return found;
        }
        JSValue wrapped = js_rt_wrap_dom_handle(context, found);
        JS_FreeValue(context, found);
        /* Both definitions consume `wrapped`. */
        if (JS_IsException(wrapped)
            || (as_list
                ? JS_DefinePropertyValueUint32(context, target, index,
                                               wrapped, entry_flags)
                : js_rt_define_index(context, target, index, wrapped)) < 0) {
            JS_FreeValue(context, list);
            JS_FreeValue(context, values);
            return JS_EXCEPTION;
        }
    }
    if (as_list) {
        JS_FreeValue(context, values);
        /* The node-handle index space bounds every native result; the
           check stays for parity with nodeList(). */
        if (list_length > DOM_NODE_LIST_LIMIT) {
            JS_FreeValue(context, list);
            return JS_ThrowRangeError(context, "NodeList limit exceeded");
        }
        if (JS_DefinePropertyValueStr(context, list, "length",
                                      JS_NewUint32(context, list_length),
                                      JS_PROP_CONFIGURABLE) < 0) {
            JS_FreeValue(context, list);
            return JS_EXCEPTION;
        }
        return list;
    }
    JSValue item = JS_NewCFunction(context, js_nodelist_item, "item", 1);
    if (JS_IsException(item)
        || js_rt_define_field(context, values, "item", item) < 0) {
        JS_FreeValue(context, values);
        return JS_EXCEPTION;
    }
    return values;
}

/* querySelectorAll; the bootstrap's querySelectorAll.call(root, name, true)
   is getElementsByTagName's list instead: the elements below a native
   root (document, element or fragment) by qualified name, "*" aside. */
JSValue js_dom_query_selector_all_method(JSContext *context,
                                         JSValueConst this_value,
                                         int argc, JSValueConst *argv)
{
    return dom_query_all_method(context, this_value, argc, argv,
                                argc > 1 && JS_IsBool(argv[1])
                                    && JS_VALUE_GET_BOOL(argv[1]),
                                argc > 2 ? argv[2] : JS_UNDEFINED);
}

JS_RT_GUARDED_NATIVE(, js_dom_relation)(JSContext *context,
                        JSValueConst this_value,
                        int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    int32_t relation = 0;
    if (node == NULL || argc < 2) return JS_NewInt64(context, 0);
    if (JS_ToInt32(context, &relation, argv[1]) < 0) return JS_EXCEPTION;
    /* Relation 11: the same flat-tree boundaries as control layout and
       directional input. No wrappers for slots or closed shadow ancestors. */
    if (relation == 11) {
        if (document_node_is_inert(node)) return JS_FALSE;
        if (argc <= 2 || JS_IsUndefined(argv[2])) return JS_TRUE;
        lxb_dom_node_t *modal = js_rt_bridge_node_arg(context, bridge, argv[2]);
        if (JS_HasException(context)) return JS_EXCEPTION;
        return JS_NewBool(context, modal && document_flat_node_within(node, modal));
    }
    /* Relation 10: childElementCount without allocating a child-handle array. */
    if (relation == 10) {
        uint32_t count = 0;
        for (lxb_dom_node_t *child = node->first_child;
             child != NULL && count < DOM_QUERY_RESULT_LIMIT;
             child = child->next) {
            if (child->type == LXB_DOM_NODE_TYPE_ELEMENT) count++;
        }
        return JS_NewUint32(context, count);
    }
    bool elements_only = (relation >= 0 && relation <= 3) || relation == 9;
    /* Relation 8 is the raw parent: unlike relation 0 it may be a
       document fragment or the document itself (parentNode semantics).
       Relation 9 is lastElementChild. */
    lxb_dom_node_t *related = relation == 0 || relation == 8
                              ? node->parent
                              : (relation == 1 || relation == 4
                                 ? node->first_child
                              : (relation == 3 || relation == 6
                                 ? node->prev
                              : (relation == 7 || relation == 9
                                 ? node->last_child
                                 : node->next)));
    while (elements_only && related != NULL
           && related->type != LXB_DOM_NODE_TYPE_ELEMENT) {
        related = relation == 1 || relation == 2 ? related->next
                  : (relation == 3 || relation == 9 ? related->prev
                                                    : related->parent);
    }
    return bridge_node_handle_value(context, bridge, related);
}

/* DOM order needs no wrapper for ancestors or siblings. Keep this constant
   stack and bounded even for detached trees; JS handles virtual/shadow trees. */
JSValue js_dom_compare_position(JSContext *context,
                                JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handles[2];
    size_t slots[2];
    if (argc < 2 || bridge == NULL) return JS_UNDEFINED;
    /* Coercions can run author code: resolve neither pointer until both end. */
    if (JS_ToInt64(context, &handles[0], argv[0]) < 0
        || JS_ToInt64(context, &handles[1], argv[1]) < 0)
        return JS_EXCEPTION;
    if (!js_rt_bridge_node_slot_for_handle(bridge, handles[0], &slots[0])
        || !js_rt_bridge_node_slot_for_handle(bridge, handles[1], &slots[1]))
        return JS_UNDEFINED;
    lxb_dom_node_t *left = bridge->nodes[slots[0]];
    lxb_dom_node_t *right = bridge->nodes[slots[1]];
    if (left == right) return JS_NewInt32(context, 0);
    lxb_dom_node_t *roots[2] = {left, right};
    size_t depths[2] = {0, 0};
    for (unsigned i = 0; i < 2; ++i) {
        while (roots[i]->parent != NULL && depths[i] < 512u) {
            roots[i] = roots[i]->parent;
            depths[i]++;
        }
        if (roots[i]->parent != NULL) return JS_UNDEFINED;
    }
    /* Disconnected ordering stays in the JS WeakMap, never pointer order. */
    if (roots[0] != roots[1]) return JS_UNDEFINED;
    while (depths[0] > depths[1]) { left = left->parent; depths[0]--; }
    if (left == right) return JS_NewInt32(context, 2 | 8);
    while (depths[1] > depths[0]) { right = right->parent; depths[1]--; }
    if (left == right) return JS_NewInt32(context, 4 | 16);
    while (left->parent != right->parent) {
        left = left->parent;
        right = right->parent;
    }
    for (size_t i = 0; right->prev != NULL && i < 16384u; ++i) {
        right = right->prev;
        if (right == left) return JS_NewInt32(context, 4);
    }
    return right->prev == NULL ? JS_NewInt32(context, 2) : JS_UNDEFINED;
}

/* __tilefinchIsAncestor(ancestor, node): whether ancestor lies on node's
   parentNode chain within the script walks' bound, without a
   wrapper per step (mutation observer subtree checks). undefined when a
   handle is stale. */
JSValue js_dom_is_ancestor(JSContext *context, JSValueConst this_value,
                           int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handles[2];
    size_t slots[2];
    if (argc < 2 || bridge == NULL) return JS_UNDEFINED;
    if (JS_ToInt64(context, &handles[0], argv[0]) < 0
        || JS_ToInt64(context, &handles[1], argv[1]) < 0)
        return JS_EXCEPTION;
    if (!js_rt_bridge_node_slot_for_handle(bridge, handles[0], &slots[0])
        || !js_rt_bridge_node_slot_for_handle(bridge, handles[1], &slots[1]))
        return JS_UNDEFINED;
    const lxb_dom_node_t *ancestor = bridge->nodes[slots[0]];
    const lxb_dom_node_t *node = bridge->nodes[slots[1]];
    if (bridge_node_is_shadow_root(bridge, node)) return JS_FALSE;
    const lxb_dom_node_t *at = node->parent;
    for (unsigned steps = 0; at != NULL && steps < DOM_ROOT_NODE_ANCESTOR_LIMIT; steps++) {
        if (at == ancestor) return JS_TRUE;
        /* The internal host link is not a DOM parentNode edge. */
        if (bridge_node_is_shadow_root(bridge, at)) break;
        at = at->parent;
    }
    return JS_FALSE;
}

/* __tilefinchSelectorsTestAttribute(name): whether some selector of the
   attached sheet tests an attribute whose name begins with `name`
   (stylesheet_selectors_reference_attribute_prefix); true without a sheet.
   A data-* attribute no selector tests is author bookkeeping that cannot
   restyle anything. */
JSValue js_dom_selectors_test_attribute(JSContext *context,
                                        JSValueConst this_value,
                                        int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->stylesheet == NULL || argc < 1)
        return JS_TRUE;
    size_t length = 0;
    const char *name = JS_ToCStringLen(context, &length, argv[0]);
    if (name == NULL) return JS_EXCEPTION;
    bool tested = stylesheet_selectors_reference_attribute_prefix(
        bridge->stylesheet, name, length);
    JS_FreeCString(context, name);
    return JS_NewBool(context, tested);
}

/* __tilefinchNextAncestorEntry(node, entries, start): the first index
   i >= start whose entries[i].handle is node itself, lies on node's chain
   as above, or is not a live native handle (script decides those);
   entries.length when none. One call skips an observer's unrelated
   transient registrations. undefined as for __tilefinchIsAncestor. The
   entries are the bootstrap's own plain objects: reading them runs no
   page code, so the resolved nodes stay valid throughout. */
JS_RT_GUARDED_NATIVE(, js_dom_next_ancestor_entry)(JSContext *context,
                                   JSValueConst this_value,
                                   int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handle = 0;
    uint32_t index = 0, length = 0;
    size_t slot = 0;
    if (argc < 3 || bridge == NULL) return JS_UNDEFINED;
    int array_state = js_rt_array_length(context, argv[1], &length);
    if (array_state < 0) return JS_EXCEPTION;
    if (array_state == 0) return JS_UNDEFINED;
    if (JS_ToInt64(context, &handle, argv[0]) < 0
        || JS_ToUint32(context, &index, argv[2]) < 0) return JS_EXCEPTION;
    if (!js_rt_bridge_node_slot_for_handle(bridge, handle, &slot))
        return JS_UNDEFINED;
    const lxb_dom_node_t *node = bridge->nodes[slot];
    JSAtom handle_atom = JS_NewAtom(context, "handle");
    if (handle_atom == JS_ATOM_NULL) return JS_EXCEPTION;
    for (; index < length; index++) {
        JSValue entry = JS_GetPropertyUint32(context, argv[1], index);
        if (JS_IsException(entry)) {
            JS_FreeAtom(context, handle_atom);
            return JS_EXCEPTION;
        }
        JSValue value = JS_IsObject(entry)
            ? JS_GetProperty(context, entry, handle_atom) : JS_UNDEFINED;
        JS_FreeValue(context, entry);
        if (JS_IsException(value)) {
            JS_FreeAtom(context, handle_atom);
            return JS_EXCEPTION;
        }
        int64_t candidate = 0;
        size_t candidate_slot = 0;
        bool native = JS_IsNumber(value)
            && JS_ToInt64(context, &candidate, value) == 0
            && js_rt_bridge_node_slot_for_handle(bridge, candidate,
                                                 &candidate_slot);
        JS_FreeValue(context, value);
        if (!native) break;
        const lxb_dom_node_t *root = bridge->nodes[candidate_slot];
        const lxb_dom_node_t *at = node;
        for (unsigned steps = 0; at != NULL && at != root
                 && steps < DOM_ROOT_NODE_ANCESTOR_LIMIT;
             steps++) {
            if (bridge_node_is_shadow_root(bridge, at)) {
                at = NULL;
                break;
            }
            at = at->parent;
        }
        if (at == root) break;
    }
    JS_FreeAtom(context, handle_atom);
    return JS_NewUint32(context, index);
}

/* __tilefinchAncestorHandles(node, out): writes the handles of node and of
   the nodes on its chain as above that have one to out[0...], and returns
   how many. undefined as for __tilefinchIsAncestor. */
JS_RT_GUARDED_NATIVE(, js_dom_ancestor_handles)(JSContext *context,
                                                JSValueConst this_value,
                                                int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handle = 0;
    size_t slot = 0;
    if (argc < 2 || bridge == NULL) return JS_UNDEFINED;
    bool is_array = false;
    if (!js_rt_is_array(context, argv[1], &is_array)) return JS_EXCEPTION;
    if (!is_array) return JS_UNDEFINED;
    if (JS_ToInt64(context, &handle, argv[0]) < 0) return JS_EXCEPTION;
    if (!js_rt_bridge_node_slot_for_handle(bridge, handle, &slot))
        return JS_UNDEFINED;
    uint32_t count = 0;
    const lxb_dom_node_t *at = bridge->nodes[slot];
    for (unsigned steps = 0;
         at != NULL && steps <= DOM_ROOT_NODE_ANCESTOR_LIMIT; steps++) {
        handle = js_rt_bridge_find_node_handle(bridge, at);
        if (handle > 0
            && js_rt_define_index(context, argv[1], count++,
                                  JS_NewInt64(context, handle)) < 0)
            return JS_EXCEPTION;
        if (bridge_node_is_shadow_root(bridge, at)) {
            at = NULL;
            break;
        }
        at = at->parent;
    }
    if (at != NULL) return JS_UNDEFINED;
    return JS_NewUint32(context, count);
}

JSValue js_dom_is_connected(JSContext *context,
                            JSValueConst this_value,
                            int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    return bridge_node_is_connected(node) ? JS_TRUE : JS_FALSE;
}

/* DOM "host-including inclusive ancestor" takes one step past a parentless
   fragment to its host. A shadow root's host is already its native parent, so
   only a template's content needs this. */
static lxb_dom_node_t *bridge_host_including_parent(const lxb_dom_node_t *node)
{
    if (node->parent != NULL) return node->parent;
    if (node->type != LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT) return NULL;
    lxb_dom_element_t *host = lxb_dom_interface_document_fragment(node)->host;
    return host == NULL ? NULL : lxb_dom_interface_node(host);
}

/* Node.getRootNode() and the pre-insert "inclusive ancestor" check without
   a wrapper per ancestor. Walks native parents from argv[0]: returns
   argv[1]'s handle if the walk meets it, -1 on reaching a document, else
   the handle of the root, parentless or a shadow root (script continues
   through a JavaScript-side detached parent, as closest() does). A true
   argv[2] walks host-including ancestors instead, so shadow roots and template
   contents do not stop it. 0 leaves the walk to script: ancestries past the
   script walks' bound (DOM_ROOT_NODE_ANCESTOR_LIMIT). */
JSValue js_dom_root_node(JSContext *context, JSValueConst this_value,
                         int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handles[2] = {0, 0};
    if (bridge == NULL || argc < 1) return JS_NewInt32(context, 0);
    if (JS_ToInt64(context, &handles[0], argv[0]) < 0
        || (argc > 1 && !JS_IsUndefined(argv[1])
            && JS_ToInt64(context, &handles[1], argv[1]) < 0))
        return JS_EXCEPTION;
    size_t slot = 0;
    if (handles[0] <= 0
        || !js_rt_bridge_node_slot_for_handle(bridge, handles[0], &slot))
        return JS_NewInt32(context, 0);
    lxb_dom_node_t *at = bridge->nodes[slot];
    lxb_dom_node_t *stop = NULL;
    if (handles[1] > 0
        && js_rt_bridge_node_slot_for_handle(bridge, handles[1], &slot))
        stop = bridge->nodes[slot];
    bool host_including = argc > 2 && JS_ToBool(context, argv[2]) > 0;
    for (unsigned steps = 0; at != stop; steps++) {
        lxb_dom_node_t *up = host_including
            ? bridge_host_including_parent(at) : at->parent;
        if (up == NULL) break;
        if (steps >= DOM_ROOT_NODE_ANCESTOR_LIMIT)
            return JS_NewInt32(context, 0);
        /* The internal host link is not a DOM parentNode edge. */
        if (!host_including && at->local_name == LXB_TAG_DIV
            && bridge_node_is_shadow_root(bridge, at)) break;
        at = up;
    }
    if (at == stop) return JS_NewInt64(context, handles[1]);
    if (at->type == LXB_DOM_NODE_TYPE_DOCUMENT)
        return JS_NewInt32(context, -1);
    return bridge_node_handle_value(context, bridge, at);
}

/* __tilefinchShadowRelevant(handle): whether a mutation of this node can
   concern a shadow tree: the node is in one, or it or its parent is a host.
   True past the walk's bound, for script's walk to answer. */
JSValue js_dom_shadow_relevant(JSContext *context, JSValueConst this_value,
                               int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || bridge->shadow_root_count == 0) return JS_FALSE;
    if (document_shadow_carrier_of_host(node) != NULL
        || document_shadow_carrier_of_host(node->parent) != NULL)
        return JS_TRUE;
    unsigned steps = 0;
    for (const lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
        if (steps++ >= DOM_ROOT_NODE_ANCESTOR_LIMIT) return JS_TRUE;
        if (at->local_name == LXB_TAG_DIV
            && bridge_node_is_shadow_root(bridge, at)) return JS_TRUE;
    }
    return JS_FALSE;
}

/* The node behind `value` when it is that handle's live wrapper: a page's own
   object carrying a __handle property never is. */
static lxb_dom_node_t *bridge_wrapper_node(JSContext *context,
                                           DomBridge *bridge,
                                           JSValueConst value,
                                           JSValueConst handle_value)
{
    int64_t handle = 0;
    size_t slot = 0;
    if (!JS_IsObject(value) || !JS_IsNumber(handle_value)
        || bridge->wrapper_refs == NULL
        || JS_ToInt64(context, &handle, handle_value) < 0
        || !js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)
        || bridge->wrapper_refs[slot] == NULL) return NULL;
    JSValue wrapper = JS_WeakTargetDeref(context,
        js_rt_bridge_wrapper_ref(bridge, slot));
    bool same = JS_IsObject(wrapper)
        && JS_VALUE_GET_PTR(wrapper) == JS_VALUE_GET_PTR(value);
    JS_FreeValue(context, wrapper);
    return same ? bridge->nodes[slot] : NULL;
}

/* __tilefinchPreInsertClear(parentHandle, node, nodeHandle, child,
   childHandle): settles the ordinary pre-insert validity check without the
   script's type and ancestry reads. Positive: valid. Negative: valid unless
   the wrapper of that (negated) handle, the root of parent's native tree, has
   a script-side parent. 0: script must decide, and raise what applies. */
JSValue js_dom_pre_insert_clear(JSContext *context, JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 5 || !JS_IsNumber(argv[0]))
        return JS_NewInt32(context, 0);
    lxb_dom_node_t *parent = js_rt_bridge_node_arg(context, bridge, argv[0]);
    lxb_dom_node_t *node = bridge_wrapper_node(context, bridge, argv[1],
                                               argv[2]);
    if (parent == NULL || node == NULL
        || (parent->type != LXB_DOM_NODE_TYPE_ELEMENT
            && parent->type != LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT)
        || (node->type != LXB_DOM_NODE_TYPE_ELEMENT
            && node->type != LXB_DOM_NODE_TYPE_TEXT
            && node->type != LXB_DOM_NODE_TYPE_COMMENT
            && node->type != LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT))
        return JS_NewInt32(context, 0);
    if (!JS_IsNull(argv[3]) && !JS_IsUndefined(argv[3])) {
        lxb_dom_node_t *child = bridge_wrapper_node(context, bridge, argv[3],
                                                    argv[4]);
        if (child == NULL || child->parent != parent)
            return JS_NewInt32(context, 0);
    }
    lxb_dom_node_t *root = parent;
    unsigned steps = 0;
    for (lxb_dom_node_t *at = parent; at != NULL;
         at = bridge_host_including_parent(at)) {
        if (at == node || steps++ >= DOM_ROOT_NODE_ANCESTOR_LIMIT)
            return JS_NewInt32(context, 0);
        root = at;
    }
    /* Only an element with a wrapper can have been given a script parent. */
    int64_t handle = root->type == LXB_DOM_NODE_TYPE_ELEMENT
        ? js_rt_bridge_find_node_handle(bridge, root) : 0;
    return handle > 0 ? JS_NewInt64(context, -handle) : JS_NewInt32(context, 1);
}

/* __tilefinchNodeOwner(handle): the node's adopted owner tag, 0 for an
   unknown handle. (handle, tag) records the tag for that node alone (the
   bootstrap adopts node by node) and answers whether it could; the first
   such call allocates the table and tags every registered node.
   (0) lists the tags 3-255 some node still holds, so the bootstrap can
   reuse the rest. */
JSValue js_dom_node_owner(JSContext *context, JSValueConst this_value,
                          int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handle = 0;
    int32_t tag = 0;
    size_t slot = 0;
    if (bridge == NULL || argc < 1) return JS_NewInt32(context, 0);
    if (JS_ToInt64(context, &handle, argv[0]) < 0) return JS_EXCEPTION;
    /* Coerced before the tag table and slot are read: valueOf can create
       nodes, which grows (reallocates) the table, or retire this handle. */
    bool setting = handle != 0 && argc > 1 && !JS_IsUndefined(argv[1]);
    if (setting && JS_ToInt32(context, &tag, argv[1]) < 0) return JS_EXCEPTION;
    unsigned char *tags = bridge->node_owner_tags;
    if (handle == 0) {
        JSValue list = JS_NewArray(context);
        uint32_t seen[8] = {0}, count = 0;
        for (size_t at = 0; tags != NULL && !JS_IsException(list)
             && at < bridge->node_count; at++) {
            unsigned value = tags[at];
            if (value < 3 || (seen[value / 32u] & (1u << (value % 32u))))
                continue;
            seen[value / 32u] |= 1u << (value % 32u);
            if (js_rt_define_index(context, list, count++,
                                     JS_NewInt32(context, (int32_t) value))
                < 0) {
                JS_FreeValue(context, list);
                return JS_EXCEPTION;
            }
        }
        return list;
    }
    if (!js_rt_bridge_node_slot_for_handle(bridge, handle, &slot))
        return argc > 1 ? JS_FALSE : JS_NewInt32(context, 0);
    if (!setting) {
        unsigned char value = tags != NULL ? tags[slot] : 0;
        if (value == 0) {
            value = js_dom_bridge_node_owner_tag_inherited(
                bridge, bridge->nodes[slot]);
            if (tags != NULL) tags[slot] = value;
        }
        return JS_NewInt32(context, value);
    }
    if (tag < 1 || tag > 255) return JS_FALSE;
    if (tags == NULL) {
        tags = budget_calloc(bridge->budget, bridge->node_capacity, 1);
        if (tags == NULL) return JS_FALSE;
        /* Registered nodes are the document's or template contents'. */
        for (size_t at = 0; at < bridge->node_count; at++)
            if (bridge->nodes[at] != NULL)
                tags[at] = js_dom_bridge_node_owner_tag_inherited(
                    bridge, bridge->nodes[at]);
        bridge->node_owner_tags = tags;
    }
    tags[slot] = (unsigned char) tag;
    return JS_TRUE;
}

JSValue js_dom_children(JSContext *context, JSValueConst this_value,
                        int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    JSValue array = JS_NewArray(context);
    if (node == NULL || JS_IsException(array)) return array;
    uint32_t count = 0;
    for (lxb_dom_node_t *child = node->first_child; child != NULL
         && count < DOM_QUERY_RESULT_LIMIT; child = child->next) {
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        int64_t handle = js_rt_bridge_register_node(bridge, child);
        if (handle == 0) {
            JS_FreeValue(context, array);
            return bridge_throw_handles_exhausted(context);
        }
        if (js_rt_define_index(context, array, count++,
                               JS_NewInt64(context, handle)) < 0) {
            JS_FreeValue(context, array);
            return JS_EXCEPTION;
        }
    }
    return array;
}

JSValue js_dom_child_nodes(JSContext *context,
                           JSValueConst this_value,
                           int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    JSValue array = JS_NewArray(context);
    if (node == NULL || JS_IsException(array)) return array;
    uint32_t count = 0;
    for (lxb_dom_node_t *child = node->first_child; child != NULL
         && count < DOM_QUERY_RESULT_LIMIT; child = child->next) {
        int64_t handle = js_rt_bridge_register_node(bridge, child);
        if (handle == 0) {
            JS_FreeValue(context, array);
            return bridge_throw_handles_exhausted(context);
        }
        if (js_rt_define_index(context, array, count++,
                               JS_NewInt64(context, handle)) < 0) {
            JS_FreeValue(context, array);
            return JS_EXCEPTION;
        }
    }
    return array;
}

JSValue js_dom_document_child_nodes(JSContext *context,
                                    JSValueConst this_value,
                                    int argc, JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    JSValue array = JS_NewArray(context);
    if (bridge == NULL || bridge->document == NULL
        || bridge->document->html == NULL || JS_IsException(array)) {
        return array;
    }
    lxb_dom_node_t *root = lxb_dom_interface_node(bridge->document->html);
    uint32_t count = 0;
    for (lxb_dom_node_t *child = root->first_child; child != NULL
         && count < DOM_QUERY_RESULT_LIMIT; child = child->next) {
        int64_t handle = js_rt_bridge_register_node(bridge, child);
        if (handle == 0) {
            JS_FreeValue(context, array);
            return bridge_throw_handles_exhausted(context);
        }
        if (js_rt_define_index(context, array, count++,
                               JS_NewInt64(context, handle)) < 0) {
            JS_FreeValue(context, array);
            return JS_EXCEPTION;
        }
    }
    return array;
}

static JSValue bridge_tag_name_value(JSContext *context,
                                    lxb_dom_node_t *node);
static JSValue bridge_interned_string(JSContext *context, const char *chars,
                                      size_t length);

JS_RT_GUARDED_NATIVE(, js_dom_tag_name)(JSContext *context,
                                        JSValueConst this_value,
                                        int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int32_t part = 0;
    if (argc > 1 && JS_ToInt32(context, &part, argv[1]) != 0)
        return JS_EXCEPTION;
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (part == 0) return bridge_tag_name_value(context, node);
    if (part == 1 && node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && node->ns == LXB_NS_HTML && node->prefix == LXB_NS__UNDEF
        && node->local_name > 0 && node->local_name < LXB_TAG__LAST_ENTRY
        && bridge != NULL) {
        size_t slot = ((size_t) node->local_name) & (DOM_LOCAL_NAME_CACHE_SLOTS - 1u);
        if (bridge->local_name_cache_tags[slot] == (uint16_t) node->local_name)
            return JS_DupValue(context, bridge->local_name_cache_values[slot]);
        size_t length = 0;
        const char *name = (const char *) lxb_dom_element_qualified_name(
            lxb_dom_interface_element(node), &length);
        if (name == NULL) return JS_UNDEFINED;
        JSValue cached = bridge_interned_string(context, name, length);
        if (JS_IsException(cached)) return cached;
        if (bridge->local_name_cache_tags[slot] != 0)
            JS_FreeValue(context, bridge->local_name_cache_values[slot]);
        bridge->local_name_cache_tags[slot] = (uint16_t) node->local_name;
        bridge->local_name_cache_values[slot] = JS_DupValue(context, cached);
        return cached;
    }
    /* Part 1 is the local name (undefined for a node that is not an
       element, which has no localName member) and part 2 the prefix (or
       null), both as created: the qualified name keeps createElementNS's
       case. */
    size_t length = 0;
    const char *name = node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        ? NULL
        : (const char *) lxb_dom_element_qualified_name(
              lxb_dom_interface_element(node), &length);
    if (name == NULL) return part == 1 ? JS_UNDEFINED : JS_NULL;
    const char *colon = node->prefix == LXB_NS__UNDEF
        ? NULL : memchr(name, ':', length);
    if (part == 2)
        return colon == NULL ? JS_NULL
            : JS_NewStringLen(context, name, (size_t) (colon - name));
    if (colon == NULL) return JS_NewStringLen(context, name, length);
    return JS_NewStringLen(context, colon + 1,
                           length - (size_t) (colon - name) - 1u);
}

static JSValue bridge_tag_name_value(JSContext *context,
                                    lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *name = node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        ? NULL
        : (const char *) lxb_dom_element_qualified_name(
              lxb_dom_interface_element(node), &length);
    if (name == NULL) return JS_NULL;
    if (node->ns != LXB_NS_HTML)
        return JS_NewStringLen(context, name, length);
    char upper[64];
    if (length >= sizeof(upper)) length = sizeof(upper) - 1;
    for (size_t i = 0; i < length; i++)
        upper[i] = (char) toupper((unsigned char) name[i]);
    upper[length] = '\0';
    return JS_NewStringLen(context, upper, length);
}

static int bridge_dom_node_type(const lxb_dom_node_t *node);

/* An interned (atom) string: every wrapper of a tag or namespace then
   holds the same string instead of its own copy. */
static JSValue bridge_interned_string(JSContext *context, const char *chars,
                                      size_t length)
{
    JSAtom atom = JS_NewAtomLen(context, chars, length);
    if (atom == JS_ATOM_NULL) return JS_EXCEPTION;
    JSValue value = JS_AtomToString(context, atom);
    JS_FreeAtom(context, atom);
    return value;
}

/* An element custom or failed (states 3 and 1), or one a definition could
   name: a hyphenated name or an is attribute. */
static bool bridge_element_may_be_custom(lxb_dom_node_t *node)
{
    int state = (int) lxb_dom_interface_element(node)->custom_state;
    if (state == 1 || state == 3) return true;
    size_t length = 0, is_length = 0;
    const char *name = document_element_name(node, &length);
    return (name != NULL && memchr(name, '-', length) != NULL)
        || document_attribute(node, "is", &is_length) != NULL;
}

/* __tilefinchNodeIdentity(handle[, array[, held]]): a new wrapper's
   identity in one call, [tagName, nodeType, namespaceURI]: the first two
   as __tilefinchTagName (|| "") and __tilefinchNodeType report them, the
   third an element's namespace URI, else null. When `held` (the bootstrap
   holds some detached tree's event state), a fourth entry: the handle
   whose holder the wrapper joins, or 0 (js_dom_bridge_wrapper_event_holder), so
   a wrapper needs no second call. Given an array, a fifth: whether it can
   concern a custom element registry. */
JSValue js_dom_node_identity(JSContext *context,
                             JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handle = 0;
    size_t slot = 0;
    lxb_dom_node_t *node = argc > 0 && bridge != NULL
        && JS_ToInt64(context, &handle, argv[0]) >= 0 && handle > 0
        && js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)
        ? bridge->nodes[slot] : NULL;
    bool element = node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT;
    size_t length = 0;
    const char *name = element
        ? (const char *) lxb_dom_element_qualified_name(
              lxb_dom_interface_element(node), &length)
        : NULL;
    char upper[64];
    if (name != NULL && node->ns == LXB_NS_HTML) {
        /* The wrapper's prototype follows this name, so it is the local
           name: h:div is an HTMLDivElement. An HTML element whose local
           name has ASCII upper case (only createElementNS makes one) is an
           HTMLUnknownElement whatever it spells (SCRIPT, DIV), as in
           Chromium. */
        const char *colon = node->prefix == LXB_NS__UNDEF
            ? NULL : memchr(name, ':', length);
        if (colon != NULL) {
            length -= (size_t) (colon + 1 - name);
            name = colon + 1;
        }
        for (size_t at = 0; node->local_name >= LXB_TAG__LAST_ENTRY
             && at < length; at++) {
            if (name[at] >= 'A' && name[at] <= 'Z') {
                name = "UNKNOWN";
                length = 7;
                break;
            }
        }
    }
    if (name != NULL && node->ns == LXB_NS_HTML) {
        /* As bridge_tag_name_value reports it. */
        if (length >= sizeof(upper)) length = sizeof(upper) - 1;
        for (size_t i = 0; i < length; i++)
            upper[i] = (char) toupper((unsigned char) name[i]);
        name = upper;
    }
    JSValue tag = bridge_interned_string(context, name == NULL ? "" : name,
                                         name == NULL ? 0 : length);
    if (JS_IsException(tag)) return tag;
    JSValue namespace_uri = JS_NULL;
    const lxb_char_t *uri = !element || node->owner_document == NULL
        ? NULL : lxb_ns_by_id(node->owner_document->ns, node->ns, &length);
    if (uri != NULL && length > 0)
        namespace_uri = bridge_interned_string(
            context, (const char *) uri, length);
    /* Everything read from the node is read now: defining entries on a
       caller-supplied array (a Proxy passes JS_IsArray) can run script. */
    int32_t node_type = bridge_dom_node_type(node);
    bool held = argc > 2 && JS_ToBool(context, argv[2]) > 0;
    int64_t holder = held && node != NULL
        ? js_dom_bridge_wrapper_event_holder(bridge, slot) : 0;
    bool may_be_custom = element && bridge_element_may_be_custom(node);
    /* The caller may pass its own array to refill, sparing an allocation
       per wrapper. */
    bool refill_array = false;
    bool array_ok = true;
    if (!JS_IsException(namespace_uri) && argc > 1) {
        array_ok = js_rt_is_array(context, argv[1], &refill_array);
    }
    JSValue identity = (JS_IsException(namespace_uri) || !array_ok)
        ? JS_EXCEPTION
        : refill_array ? JS_DupValue(context, argv[1]) : JS_NewArray(context);
    if (JS_IsException(identity)) {
        JS_FreeValue(context, tag);
        JS_FreeValue(context, namespace_uri);
        return JS_EXCEPTION;
    }
    /* Each set consumes its value, even when it fails; in index order, so
       a new array stays a fast array. */
    if (js_rt_define_index(context, identity, 0, tag) < 0
        || js_rt_define_index(
               context, identity, 1, JS_NewInt32(context, node_type)) < 0) {
        JS_FreeValue(context, namespace_uri);
        JS_FreeValue(context, identity);
        return JS_EXCEPTION;
    }
    if (js_rt_define_index(context, identity, 2, namespace_uri) < 0) {
        JS_FreeValue(context, identity);
        return JS_EXCEPTION;
    }
    if (held && js_rt_define_index(
                    context, identity, 3, JS_NewInt64(context, holder)) < 0) {
        JS_FreeValue(context, identity);
        return JS_EXCEPTION;
    }
    /* Whether the new wrapper can concern a custom element registry. */
    if (argc > 1 && js_rt_define_index(
            context, identity, 4, JS_NewBool(context, may_be_custom)) < 0) {
        JS_FreeValue(context, identity);
        return JS_EXCEPTION;
    }
    return identity;
}

JSValue js_dom_parse_color(JSContext *context,
                           JSValueConst this_value,
                           int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1) return JS_NULL;
    size_t length = 0;
    const char *text = JS_ToCStringLen(context, &length, argv[0]);
    if (text == NULL) return JS_EXCEPTION;
    uint32_t color = 0;
    uint8_t alpha = 0;
    bool parsed = length <= 127
        && style_color_parse(text, length, &color, &alpha);
    JS_FreeCString(context, text);
    return parsed
        ? JS_NewUint32(context, ((uint32_t) alpha << 24) | color)
        : JS_NULL;
}

/* The DOM nodeType a native node reports to script. */
static int bridge_dom_node_type(const lxb_dom_node_t *node)
{
    if (node == NULL) return 0;
    switch (node->type) {
    case LXB_DOM_NODE_TYPE_ELEMENT: return 1;
    case LXB_DOM_NODE_TYPE_TEXT: return 3;
    case LXB_DOM_NODE_TYPE_CDATA_SECTION: return 4;
    case LXB_DOM_NODE_TYPE_PROCESSING_INSTRUCTION: return 7;
    case LXB_DOM_NODE_TYPE_COMMENT: return 8;
    case LXB_DOM_NODE_TYPE_DOCUMENT: return 9;
    case LXB_DOM_NODE_TYPE_DOCUMENT_TYPE: return 10;
    default: return 11;
    }
}

/*
 * Native receiver getters for the hottest node properties. Ancestor walks
 * read parentNode once per step, and the script getters paid a global
 * lookup, a virtual-node check and a wrapper-cache lookup in bytecode on
 * every read. These answer the ordinary case -- a native node of this
 * realm with no script-side detached parent -- and
 * call the script getter (data[0]) for everything else, so the two cannot
 * disagree on anything unusual.
 */
enum {
    FAST_GETTER_PARENT_NODE = 0,
    FAST_GETTER_PARENT_ELEMENT = 1,
    FAST_GETTER_TAG_NAME = 2,
    FAST_GETTER_NODE_TYPE = 3,
    FAST_GETTER_FIRST_CHILD = 4,
    FAST_GETTER_LAST_CHILD = 5,
    FAST_GETTER_NEXT_SIBLING = 6,
    FAST_GETTER_PREVIOUS_SIBLING = 7,
    FAST_GETTER_COUNT
};

/* 1: *node is the receiver's native node; 0: use the script getter;
   -1: exception. */
static int fast_getter_receiver(JSContext *context, DomBridge *bridge,
                                JSValueConst receiver, lxb_dom_node_t **node,
                                int64_t *resolved_handle)
{
    if (bridge == NULL || !JS_IsObject(receiver)) return 0;
    if (bridge->atom_handle == JS_ATOM_NULL) {
        bridge->atom_handle = JS_NewAtom(context, "__handle");
        if (bridge->atom_handle == JS_ATOM_NULL) return -1;
    }
    JSValue handle_value = JS_GetProperty(context, receiver,
                                          bridge->atom_handle);
    if (JS_IsException(handle_value)) return -1;
    int64_t handle = 0;
    bool numeric = JS_IsNumber(handle_value)
        && JS_ToInt64(context, &handle, handle_value) == 0;
    JS_FreeValue(context, handle_value);
    size_t slot = 0;
    if (!numeric || handle <= 0
        || !js_rt_bridge_node_slot_for_handle(bridge, handle, &slot))
        return 0;
    *node = bridge->nodes[slot];
    if (resolved_handle != NULL) *resolved_handle = handle;
    return 1;
}

/* A script-side detached parent (JavaScript-only trees) takes the script
   path. 1: none; 0: present; -1: exception. */
static int fast_getter_no_detached_parent(JSContext *context,
                                          DomBridge *bridge,
                                          JSValueConst receiver)
{
    JSValue parent;
    if (bridge != NULL) {
        if (bridge->atom_detached_parent == JS_ATOM_NULL) {
            bridge->atom_detached_parent = JS_NewAtom(
                context, "__tilefinchDetachedParent");
            if (bridge->atom_detached_parent == JS_ATOM_NULL) return -1;
        }
        parent = JS_GetProperty(context, receiver,
                                bridge->atom_detached_parent);
    } else {
        parent = JS_GetPropertyStr(context, receiver,
                                   "__tilefinchDetachedParent");
    }
    if (JS_IsException(parent)) return -1;
    int present = JS_ToBool(context, parent);
    JS_FreeValue(context, parent);
    return present < 0 ? -1 : present ? 0 : 1;
}

/* The live wrapper the script cache holds for `node`, else a new one from
   the trusted wrapper; JS_NULL when script would produce none. */
static JSValue fast_getter_wrapper(JSContext *context, DomBridge *bridge,
                                   lxb_dom_node_t *node)
{
    int64_t handle = js_rt_bridge_register_node(bridge, node);
    if (handle == 0 && node != NULL)
        return bridge_throw_handles_exhausted(context);
    if (handle <= 0) return JS_NULL;
    size_t slot = 0;
    if (bridge->wrapper_refs != NULL
        && js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)
        && bridge->wrapper_refs[slot] != NULL) {
        JSValue cached = JS_WeakTargetDeref(context,
                                         js_rt_bridge_wrapper_ref(
                                             bridge, slot));
        if (JS_IsObject(cached)) return cached;
        JS_FreeValue(context, cached);
    }
    JSValue handle_value = JS_NewInt64(context, handle);
    JSValue wrapped = js_rt_wrap_dom_handle(context, handle_value);
    JS_FreeValue(context, handle_value);
    return wrapped;
}

static bool fast_getter_canonical_name(lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *name = document_element_name(node, &length);
    return name != NULL
        && ((length == 4 && (strncasecmp(name, "html", 4) == 0
                             || strncasecmp(name, "head", 4) == 0
                             || strncasecmp(name, "body", 4) == 0)));
}

static JSValue js_dom_fast_getter(JSContext *context, JSValueConst receiver,
                                  int argc, JSValueConst *argv, int kind,
                                  JSValue *data)
{
    (void) argc;
    (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = NULL;
    int64_t handle = 0;
    int ready = fast_getter_receiver(context, bridge, receiver, &node, &handle);
    if (ready < 0) return JS_EXCEPTION;
    if (ready > 0 && (kind == FAST_GETTER_PARENT_NODE
                      || kind == FAST_GETTER_PARENT_ELEMENT)) {
        ready = fast_getter_no_detached_parent(context, bridge, receiver);
        if (ready < 0) return JS_EXCEPTION;
        /* The property lookup can run author code and retire the node. Use
           the captured generation-bearing handle, never a second observable
           receiver lookup or the raw pointer from before the callback. */
        size_t slot = 0;
        node = NULL;
        if (ready > 0) {
            /* A retired handle has no parent. Falling back would re-enter
               author code and can return undefined for a forged receiver. */
            if (!js_rt_bridge_node_slot_for_handle(bridge, handle, &slot))
                return JS_NULL;
            node = bridge->nodes[slot];
        } else {
            ready = 0;
        }
    }
    if (ready > 0) {
        /* No native parent and no script-side one: the top of a detached
           tree, reached by every ancestor walk. */
        if (kind == FAST_GETTER_PARENT_NODE && node->parent == NULL)
            return JS_NULL;
        if (kind == FAST_GETTER_NODE_TYPE)
            return JS_NewInt32(context, bridge_dom_node_type(node));
        if (kind == FAST_GETTER_TAG_NAME) {
            if (node->type != LXB_DOM_NODE_TYPE_ELEMENT)
                return JS_NewString(context, "");
            return bridge_tag_name_value(context, node);
        }
        if (kind >= FAST_GETTER_FIRST_CHILD) {
            if ((kind == FAST_GETTER_NEXT_SIBLING
                 || kind == FAST_GETTER_PREVIOUS_SIBLING)
                && node->parent == NULL) {
                int no_detached = fast_getter_no_detached_parent(
                    context, bridge, receiver);
                if (no_detached < 0) return JS_EXCEPTION;
                if (no_detached == 0)
                    return JS_Call(context, data[0], receiver, 0, NULL);
                size_t slot = 0;
                if (!js_rt_bridge_node_slot_for_handle(bridge, handle, &slot))
                    return JS_NULL;
                node = bridge->nodes[slot];
            }
            /* Script: wrap(the relation's handle), which the relation
               already nulls when hidden. A shadow-root carrier is skipped
               over by script (shadowAdjustedSibling), so it goes there. */
            lxb_dom_node_t *related =
                kind == FAST_GETTER_FIRST_CHILD ? node->first_child
                : kind == FAST_GETTER_LAST_CHILD ? node->last_child
                : kind == FAST_GETTER_NEXT_SIBLING ? node->next
                : node->prev;
            if (related == NULL) return JS_NULL;
            if (!bridge_node_is_shadow_root(bridge, related)) {
                JSValue wrapper = fast_getter_wrapper(context, bridge,
                                                      related);
                if (!JS_IsNull(wrapper) && !JS_IsUndefined(wrapper))
                    return wrapper;
            }
            return JS_Call(context, data[0], receiver, 0, NULL);
        }
        lxb_dom_node_t *parent = node->parent;
        bool visible = parent != NULL;
        if (kind == FAST_GETTER_PARENT_ELEMENT) {
            /* Script: wrap(raw parent) instanceof Element, canonicalized;
               the shadow-root carrier is a DocumentFragment to script. */
            if (!visible || parent->type != LXB_DOM_NODE_TYPE_ELEMENT
                || bridge_node_is_shadow_root(bridge, parent))
                return JS_NULL;
            if (!fast_getter_canonical_name(parent)) {
                JSValue wrapper = fast_getter_wrapper(context, bridge,
                                                      parent);
                if (!JS_IsNull(wrapper) && !JS_IsUndefined(wrapper))
                    return wrapper;
                if (JS_IsException(wrapper)) return wrapper;
            }
        } else if (visible) {
            if (parent->type == LXB_DOM_NODE_TYPE_DOCUMENT) {
                JSValue global = JS_GetGlobalObject(context);
                JSValue document = JS_GetPropertyStr(context, global,
                                                     "document");
                JS_FreeValue(context, global);
                return document;
            }
            JSValue wrapper = fast_getter_wrapper(context, bridge, parent);
            if (!JS_IsNull(wrapper) && !JS_IsUndefined(wrapper))
                return wrapper;
            if (JS_IsException(wrapper)) return wrapper;
        }
    }
    return JS_Call(context, data[0], receiver, 0, NULL);
}

/* __tilefinchMakeFastGetter(kind, scriptGetter, name): a native getter
   for one of the kinds above that falls back to scriptGetter. */
JSValue js_dom_make_fast_getter(JSContext *context, JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    int32_t kind = -1;
    if (argc < 3) return JS_UNDEFINED;
    if (JS_ToInt32(context, &kind, argv[0]) < 0) return JS_EXCEPTION;
    if (kind < 0 || kind >= FAST_GETTER_COUNT
        || !JS_IsFunction(context, argv[1])) return JS_UNDEFINED;
    JSValue getter = JS_NewCFunctionData(context, js_dom_fast_getter, 0,
                                         kind, 1, &argv[1]);
    if (JS_IsException(getter)) return getter;
    JSValue name = JS_ToString(context, argv[2]);
    if (JS_IsException(name)
        || JS_DefinePropertyValueStr(context, getter, "name", name,
                                     JS_PROP_CONFIGURABLE) < 0) {
        JS_FreeValue(context, getter);
        return JS_EXCEPTION;
    }
    return getter;
}

/* Native receiver methods, same contract as the getters above. */
enum {
    FAST_METHOD_GET_ATTRIBUTE = 0,
    FAST_METHOD_HAS_ATTRIBUTE = 1,
    FAST_METHOD_COUNT
};

static JSValue js_dom_fast_method(JSContext *context, JSValueConst receiver,
                                  int argc, JSValueConst *argv, int kind,
                                  JSValue *data)
{
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = NULL;
    if ((kind == FAST_METHOD_GET_ATTRIBUTE
         || kind == FAST_METHOD_HAS_ATTRIBUTE)
        && argc > 0 && JS_IsString(argv[0])) {
        int ready = fast_getter_receiver(context, bridge, receiver, &node, NULL);
        if (ready < 0) return JS_EXCEPTION;
        if (ready > 0 && node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && node->ns == LXB_NS_HTML) {
            lxb_dom_element_t *element = lxb_dom_interface_element(node);
            if (element->first_attr == NULL)
                return kind == FAST_METHOD_HAS_ATTRIBUTE ? JS_FALSE : JS_NULL;
            size_t length = 0;
            const char *name = JS_ToCStringLen(context, &length, argv[0]);
            if (name == NULL) return JS_EXCEPTION;
            /* HTML names are ASCII-lowercased; anything non-ASCII keeps
               script's Unicode toLowerCase. */
            char lowered[128];
            bool ascii = length < sizeof(lowered);
            for (size_t i = 0; ascii && i < length; i++) {
                unsigned char c = (unsigned char) name[i];
                if (c >= 0x80u) ascii = false;
                else lowered[i] = (char) tolower(c);
            }
            JS_FreeCString(context, name);
            if (ascii) {
                lxb_dom_attr_t *attr = lxb_dom_element_attr_by_name(
                    element, (const lxb_char_t *) lowered, length);
                if (kind == FAST_METHOD_HAS_ATTRIBUTE)
                    return JS_NewBool(context, attr != NULL);
                if (attr == NULL) return JS_NULL;
                size_t value_length = 0;
                const lxb_char_t *value = lxb_dom_attr_value(attr, &value_length);
                return JS_NewStringLen(context,
                                       value == NULL ? "" : (const char *) value,
                                       value == NULL ? 0 : value_length);
            }
        }
    }
    return JS_Call(context, data[0], receiver, argc, argv);
}

/* __tilefinchMakeFastMethod(kind, scriptMethod, name, length). */
JSValue js_dom_make_fast_method(JSContext *context, JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    int32_t kind = -1, arity = 0;
    if (argc < 4) return JS_UNDEFINED;
    if (JS_ToInt32(context, &kind, argv[0]) < 0
        || JS_ToInt32(context, &arity, argv[3]) < 0) return JS_EXCEPTION;
    if (kind < 0 || kind >= FAST_METHOD_COUNT
        || !JS_IsFunction(context, argv[1])) return JS_UNDEFINED;
    JSValue method = JS_NewCFunctionData(context, js_dom_fast_method, arity,
                                         kind, 1, &argv[1]);
    if (JS_IsException(method)) return method;
    JSValue name = JS_ToString(context, argv[2]);
    if (JS_IsException(name)
        || JS_DefinePropertyValueStr(context, method, "name", name,
                                     JS_PROP_CONFIGURABLE) < 0) {
        JS_FreeValue(context, method);
        return JS_EXCEPTION;
    }
    return method;
}

JSValue js_dom_node_type(JSContext *context,
                         JSValueConst this_value,
                         int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    return JS_NewInt32(context, bridge_dom_node_type(node));
}

/* Live TreeWalker/NodeIterator stepping. Each call walks native links from
   one node to the next in tree order whose type whatToShow admits, so nodes
   the walk only passes over never become wrappers and nothing is
   materialized up front. Shadow-root carriers other than the root are
   skipped with their subtrees, as in the light tree script sees. A handle
   is registered only for the node returned; when the realm's handle table
   is full the step throws rather than return a wrong node. */
#define DOM_TRAVERSE_MOVE_LIMIT 16384u
#define DOM_TRAVERSE_LINK_LIMIT DOM_TRAVERSAL_VISIT_LIMIT
enum {
    DOM_TRAVERSE_FOLLOWING = 0,
    DOM_TRAVERSE_FOLLOWING_SKIP_CHILDREN = 1,
    DOM_TRAVERSE_PRECEDING = 2
};
/* Results other than a positive handle. */
#define DOM_TRAVERSE_NONE 0
#define DOM_TRAVERSE_ROOT (-1)
#define DOM_TRAVERSE_UNSUPPORTED (-2)
#define DOM_TRAVERSE_DOCUMENT (-3)
/* -(handle + 4): the move ceiling stopped at this unmatched node. */

static bool bridge_traverse_hidden(DomBridge *bridge,
                                   const lxb_dom_node_t *node,
                                   const lxb_dom_node_t *root)
{
    return node != root && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && bridge->shadow_root_count != 0
        && bridge_node_is_shadow_root(bridge, node);
}

static lxb_dom_node_t *bridge_traverse_visible_sibling(
    DomBridge *bridge, lxb_dom_node_t *node, const lxb_dom_node_t *root,
    bool forward)
{
    for (size_t links = 0; node != NULL && links < DOM_TRAVERSE_LINK_LIMIT;
         links++) {
        if (!bridge_traverse_hidden(bridge, node, root)) return node;
        node = forward ? node->next : node->prev;
    }
    return NULL;
}

/* The node after `at` in tree order, not descending into `at` when asked;
   climbing stops at `root` exactly as TreeWalker's nextNode does. */
static lxb_dom_node_t *bridge_traverse_following(
    DomBridge *bridge, const lxb_dom_node_t *root, lxb_dom_node_t *at,
    bool skip_children)
{
    lxb_dom_node_t *next = skip_children ? NULL
        : bridge_traverse_visible_sibling(bridge, at->first_child, root, true);
    if (next != NULL) return next;
    for (size_t links = 0; at != NULL && links < DOM_TRAVERSE_LINK_LIMIT;
         links++, at = at->parent) {
        if (at == root) return NULL;
        next = bridge_traverse_visible_sibling(bridge, at->next, root, true);
        if (next != NULL) return next;
    }
    return NULL;
}

/* The node before `at` in tree order, never leaving `root`. */
static lxb_dom_node_t *bridge_traverse_preceding(
    DomBridge *bridge, const lxb_dom_node_t *root, lxb_dom_node_t *at)
{
    if (at == root) return NULL;
    lxb_dom_node_t *previous =
        bridge_traverse_visible_sibling(bridge, at->prev, root, false);
    if (previous == NULL) return at->parent;
    for (size_t links = 0; links < DOM_TRAVERSE_LINK_LIMIT; links++) {
        lxb_dom_node_t *last = bridge_traverse_visible_sibling(
            bridge, previous->last_child, root, false);
        if (last == NULL) return previous;
        previous = last;
    }
    return NULL;
}

JSValue js_dom_traverse(JSContext *context, JSValueConst this_value,
                        int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t root_handle = 0, from_handle = 0;
    uint32_t what_to_show = 0;
    int32_t mode = 0;
    if (argc < 4 || JS_ToInt64(context, &root_handle, argv[0]) < 0
        || JS_ToInt64(context, &from_handle, argv[1]) < 0
        || JS_ToUint32(context, &what_to_show, argv[2]) < 0
        || JS_ToInt32(context, &mode, argv[3]) < 0) {
        return js_rt_throw_type_error_if_clear(context, "missing traversal arguments");
    }
    if (bridge == NULL || bridge->document == NULL
        || bridge->document->html == NULL
        || mode < DOM_TRAVERSE_FOLLOWING || mode > DOM_TRAVERSE_PRECEDING)
        return JS_NewInt64(context, DOM_TRAVERSE_UNSUPPORTED);
    lxb_dom_node_t *document_node =
        lxb_dom_interface_node(bridge->document->html);
    size_t slot = 0;
    lxb_dom_node_t *root = root_handle == 0 ? document_node
        : js_rt_bridge_node_slot_for_handle(bridge, root_handle, &slot)
            ? bridge->nodes[slot] : NULL;
    lxb_dom_node_t *at = from_handle == 0 ? root
        : js_rt_bridge_node_slot_for_handle(bridge, from_handle, &slot)
            ? bridge->nodes[slot] : NULL;
    if (root == NULL || at == NULL)
        return JS_NewInt64(context, DOM_TRAVERSE_UNSUPPORTED);
    for (size_t moves = 0; moves < DOM_TRAVERSE_MOVE_LIMIT; moves++) {
        at = mode == DOM_TRAVERSE_PRECEDING
            ? bridge_traverse_preceding(bridge, root, at)
            : bridge_traverse_following(
                  bridge, root, at,
                  moves == 0 && mode == DOM_TRAVERSE_FOLLOWING_SKIP_CHILDREN);
        if (at == NULL) return JS_NewInt64(context, DOM_TRAVERSE_NONE);
        int type = bridge_dom_node_type(at);
        if (((what_to_show >> (type - 1)) & 1u) != 0u) {
            if (at == root) return JS_NewInt64(context, DOM_TRAVERSE_ROOT);
            if (at == document_node)
                return JS_NewInt64(context, DOM_TRAVERSE_DOCUMENT);
            return bridge_node_handle_value(context, bridge, at);
        }
        if (at == root && mode == DOM_TRAVERSE_PRECEDING)
            return JS_NewInt64(context, DOM_TRAVERSE_NONE);
    }
    /* Neither can be a resumption point: every walk ends at the root, and
       the document is only ever reached as its own root. */
    if (at == root || at == document_node)
        return JS_NewInt64(context, DOM_TRAVERSE_NONE);
    int64_t handle = js_rt_bridge_register_node(bridge, at);
    if (handle == 0) return bridge_throw_handles_exhausted(context);
    return JS_NewInt64(context, -(handle + 4));
}

/* False when a descendant could not be given a handle. */
static bool append_descendants(DomBridge *bridge, lxb_dom_node_t *node,
                               int32_t what_to_show, JSContext *context,
                               JSValue array, uint32_t *count)
{
    DomDocumentOrderTraversal traversal = {
        .next = node, .boundary = node
    };
    for (lxb_dom_node_t *at = dom_document_order_next(&traversal);
         at != NULL && *count < DOM_QUERY_RESULT_LIMIT;
         at = dom_document_order_next(&traversal)) {
        bool include = (at->type == LXB_DOM_NODE_TYPE_ELEMENT
                        && (what_to_show & 1) != 0)
                       || (at->type == LXB_DOM_NODE_TYPE_TEXT
                           && (what_to_show & 4) != 0)
                       || (at->type == LXB_DOM_NODE_TYPE_COMMENT
                           && (what_to_show & 128) != 0);
        if (include) {
            int64_t handle = js_rt_bridge_register_node(bridge, at);
            if (handle == 0) return false;
            if (js_rt_define_index(context, array, (*count)++,
                                   JS_NewInt64(context, handle)) < 0)
                return false;
        }
    }
    return true;
}

JS_RT_GUARDED_NATIVE(, js_dom_descendants)(JSContext *context,
                           JSValueConst this_value,
                           int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    JSValue array = JS_NewArray(context);
    if (JS_IsException(array) || argc < 1) return array;
    lxb_dom_node_t *root = js_rt_bridge_node_arg(context, bridge, argv[0]);
    if (JS_HasException(context)) {
        JS_FreeValue(context, array);
        return JS_EXCEPTION;
    }
    int32_t what_to_show = -1;
    if (argc > 1 && JS_ToInt32(context, &what_to_show, argv[1]) < 0) {
        JS_FreeValue(context, array);
        return JS_EXCEPTION;
    }
    uint32_t count = 0;
    if (root != NULL && !append_descendants(bridge, root, what_to_show,
                                            context, array, &count)) {
        JS_FreeValue(context, array);
        return bridge_throw_handles_exhausted(context);
    }
    return array;
}

#define DOM_CUSTOM_CANDIDATE_VISIT_LIMIT 200000u

/* Shadow-including tree order over native nodes: a host's shadow-root
   carrier comes before its light children, as the custom element
   algorithms walk them. */
static lxb_dom_node_t *custom_candidate_light(lxb_dom_node_t *node)
{
    while (node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
           && node->local_name == LXB_TAG_DIV
           && document_node_is_shadow_carrier(node)) node = node->next;
    return node;
}

static lxb_dom_node_t *custom_candidate_next(lxb_dom_node_t *at,
                                             const lxb_dom_node_t *boundary)
{
    lxb_dom_node_t *first = at->type == LXB_DOM_NODE_TYPE_ELEMENT
        ? document_shadow_carrier_of_host(at) : NULL;
    if (first == NULL) first = custom_candidate_light(at->first_child);
    if (first != NULL) return first;
    for (; at != NULL && at != boundary; at = at->parent) {
        lxb_dom_node_t *parent = at->parent;
        lxb_dom_node_t *next = parent != NULL
                && parent->type == LXB_DOM_NODE_TYPE_ELEMENT
                && at->type == LXB_DOM_NODE_TYPE_ELEMENT
                && at->local_name == LXB_TAG_DIV
                && document_node_is_shadow_carrier(at)
            ? custom_candidate_light(parent->first_child)
            : custom_candidate_light(at->next);
        if (next != NULL) return next;
    }
    return NULL;
}

/* The names a list of definitions could match, as a set that can only err
   towards yes. `names` separates them with spaces, which none contains. */
typedef struct {
    uint32_t bits[64];
} CustomCandidateNames;

static uint32_t custom_candidate_hash(const char *name, size_t length)
{
    uint32_t hash = UINT32_C(2166136261);
    for (size_t i = 0; i < length; i++)
        hash = (hash ^ (unsigned char) tolower((unsigned char) name[i]))
               * UINT32_C(16777619);
    return hash;
}

static void custom_candidate_names_read(CustomCandidateNames *set,
                                        const char *names, size_t length)
{
    memset(set, 0, sizeof(*set));
    for (size_t at = 0, end; at < length; at = end + 1u) {
        for (end = at; end < length && names[end] != ' '; end++) {}
        if (end == at) continue;
        uint32_t hash = custom_candidate_hash(names + at, end - at);
        set->bits[(hash >> 5) & 63u] |= UINT32_C(1) << (hash & 31u);
        hash >>= 11;
        set->bits[(hash >> 5) & 63u] |= UINT32_C(1) << (hash & 31u);
    }
}

static bool custom_candidate_names_hold(const CustomCandidateNames *set,
                                        const char *name, size_t length)
{
    if (name == NULL || length == 0) return false;
    uint32_t hash = custom_candidate_hash(name, length);
    uint32_t next = hash >> 11;
    return (set->bits[(hash >> 5) & 63u] >> (hash & 31u) & 1u) != 0
        && (set->bits[(next >> 5) & 63u] >> (next & 31u) & 1u) != 0;
}

/* Whether one of the named definitions could still upgrade the element: it
   was neither upgraded nor failed, and its local name or `is` is listed. */
static bool custom_candidate_awaits(lxb_dom_node_t *node,
                                    const CustomCandidateNames *names)
{
    lxb_dom_element_custom_state_t state =
        lxb_dom_interface_element(node)->custom_state;
    if (state == LXB_DOM_ELEMENT_CUSTOM_STATE_CUSTOM
        || state == LXB_DOM_ELEMENT_CUSTOM_STATE_FAILED) return false;
    size_t length = 0;
    const char *text = document_element_name(node, &length);
    if (custom_candidate_names_hold(names, text, length)) return true;
    text = document_attribute(node, "is", &length);
    return custom_candidate_names_hold(names, text, length);
}

/* __tilefinchCustomElementCandidates(handle, testOnly, names): the handles
   of the elements
   in handle's shadow-including inclusive descendants that a custom element
   reaction could concern, in shadow-including tree order: elements whose
   name is not a built-in tag (every valid custom element name), elements
   with an `is` attribute or a custom element state, and shadow hosts.
   Connecting, defining and upgrading then wrap only those, rather than a
   wrapper and child list for every node in each inserted subtree. With
   `names` (space separated), only the elements a definition of one of them
   could still upgrade: the result limit then counts those alone. A shadow-root carrier or fragment
   root is walked but not listed. */
JSValue js_dom_custom_element_candidates(JSContext *context,
                                         JSValueConst this_value,
                                         int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *root = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    /* A second argument asks only whether the subtree holds a candidate. */
    bool test_only = argc > 1 && JS_ToBool(context, argv[1]) == 1;
    if (root == NULL) return test_only ? JS_FALSE : JS_NewArray(context);
    CustomCandidateNames names;
    bool named = argc > 2 && JS_IsString(argv[2]);
    if (named) {
        size_t length = 0;
        const char *text = JS_ToCStringLen(context, &length, argv[2]);
        if (text == NULL) return JS_EXCEPTION;
        custom_candidate_names_read(&names, text, length);
        JS_FreeCString(context, text);
    }
    JSValue array = test_only ? JS_FALSE : JS_NewArray(context);
    if (JS_IsException(array)) return array;
    uint32_t count = 0;
    size_t visits = 0;
    for (lxb_dom_node_t *at = root; at != NULL
         && count < DOM_QUERY_RESULT_LIMIT
         && visits < DOM_CUSTOM_CANDIDATE_VISIT_LIMIT;
         at = custom_candidate_next(at, root), visits++) {
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        bool carrier = at->local_name == LXB_TAG_DIV
                       && document_node_is_shadow_carrier(at);
        if (carrier) continue;
        bool built_in = at->local_name >= LXB_TAG__BEGIN
                        && at->local_name < LXB_TAG__LAST_ENTRY;
        size_t is_length = 0;
        bool candidate = !built_in
            || lxb_dom_interface_element(at)->custom_state
                   != LXB_DOM_ELEMENT_CUSTOM_STATE_UNDEFINED
            || document_attribute(at, "is", &is_length) != NULL
            || document_shadow_carrier_of_host(at) != NULL;
        if (!candidate
            || (named && !custom_candidate_awaits(at, &names)))
            continue;
        if (test_only) return JS_TRUE;
        int64_t handle = js_rt_bridge_register_node(bridge, at);
        if (handle == 0) {
            JS_FreeValue(context, array);
            return bridge_throw_handles_exhausted(context);
        }
        if (js_rt_define_index(context, array, count++,
                                 JS_NewInt64(context, handle)) < 0) {
            JS_FreeValue(context, array);
            return JS_EXCEPTION;
        }
    }
    return array;
}

/* MutationObserver arms the parser-insertion journal while any observer
   watches childList changes; see DocumentParserInsertionJournal. */
JSValue js_dom_observe_parser_insertions(JSContext *context,
                                         JSValueConst this_value,
                                         int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->document == NULL) return JS_FALSE;
    int armed = argc > 0 ? JS_ToBool(context, argv[0]) : 0;
    if (armed < 0) return JS_EXCEPTION;
    document_parser_insertions_arm(bridge->document, armed != 0);
    return JS_TRUE;
}

/* [host, carrier, flags, ...] for the shadow roots the parser has made since the
   last call; undefined without any. */
JSValue js_dom_declared_shadow_roots(JSContext *context,
                                     JSValueConst this_value,
                                     int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    PocDocument *document = bridge == NULL ? NULL : bridge->document;
    if (document == NULL || document->declared_shadow_root_count == 0)
        return JS_UNDEFINED;
    JSValue list = JS_NewArray(context);
    if (JS_IsException(list)) return list;
    for (size_t i = 0; i < document->declared_shadow_root_count; i++) {
        const DocumentDeclaredShadowRoot *entry =
            &document->declared_shadow_roots[i];
        if (js_rt_define_index(context, list, (uint32_t) i * 3u,
                bridge_node_handle_value(context, bridge,
                                         entry->carrier->parent)) < 0
            || js_rt_define_index(context, list, (uint32_t) i * 3u + 1u,
                   bridge_node_handle_value(context, bridge,
                                            entry->carrier)) < 0
            || js_rt_define_index(context, list, (uint32_t) i * 3u + 2u,
                   JS_NewInt32(context, (int32_t) entry->flags)) < 0) {
            JS_FreeValue(context, list);
            return JS_EXCEPTION;
        }
    }
    document->declared_shadow_root_count = 0;
    return list;
}

/* One of the elements a document knows by their name. */
static bool document_named_element(const lxb_dom_node_t *node)
{
    switch (node->local_name) {
    case LXB_TAG_FORM: case LXB_TAG_IMG: case LXB_TAG_IFRAME:
    case LXB_TAG_EMBED: case LXB_TAG_OBJECT:
        return true;
    default:
        return false;
    }
}

static bool named_element_append(JSContext *context, JSValueConst array,
                                 uint32_t *count, const char *name,
                                 size_t length, char mark)
{
    enum { NAME_LIMIT = 128 };
    if (name == NULL || length == 0 || length > NAME_LIMIT) return true;
    char marked[NAME_LIMIT + 1];
    marked[0] = mark;
    memcpy(marked + 1, name, length);
    JSValue value = JS_NewStringLen(context, mark != 0 ? marked : marked + 1,
                                    length + (mark != 0 ? 1u : 0u));
    return !JS_IsException(value)
        && js_rt_define_index(context, array, (*count)++, value) >= 0;
}

/* The names elements of the document give the window, or of those under the
   node of the handle given; one that is also a name of the document starts
   with U+0001, and an iframe's, which is the document's alone (the window
   knows the frame by the name of its own window), with U+0002. Null when that node is not in the document's own tree. */
JSValue js_dom_named_element_ids(JSContext *context,
                                 JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    enum { NAMED_ELEMENT_LIMIT = 4096 };
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    bool lazy_array = argc > 1;
    bool check_detached = argc > 1 && JS_ToBool(context, argv[1]) > 0;
    if (bridge == NULL || bridge->document == NULL)
        return lazy_array ? JS_UNDEFINED : JS_NewArray(context);

    lxb_dom_node_t *root = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0])
        : lxb_dom_interface_node(bridge->document->html);
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (root == NULL) return lazy_array ? JS_UNDEFINED : JS_NewArray(context);
    if (argc > 0 && (!bridge_node_is_connected(root)
                     || document_shadow_carrier_containing(root) != NULL)) {
        if (!check_detached
            || document_shadow_carrier_containing(root) != NULL)
            return JS_NULL;
        /* Disconnected parsed subtree: only ask the caller to watch future
           insertions if at least one element actually carries an id or name. */
        DomDocumentOrderTraversal check = { .next = root, .boundary = root };
        for (lxb_dom_node_t *at = dom_document_order_next(&check);
             at != NULL; at = dom_document_order_next(&check)) {
            if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
            lxb_dom_element_t *el = lxb_dom_interface_element(at);
            if (el->first_attr == NULL) continue;
            lxb_dom_attr_t *id_attr = lxb_dom_element_id_attribute(el);
            if (id_attr != NULL && id_attr->value != NULL
                && id_attr->value->length != 0)
                return JS_NULL;
            if (document_named_element(at)) {
                size_t name_length = 0;
                const char *name = document_attribute(at, "name", &name_length);
                if (name != NULL && name_length != 0) return JS_NULL;
            }
        }
        return JS_UNDEFINED;
    }
    JSValue array = lazy_array ? JS_UNDEFINED : JS_NewArray(context);
    if (JS_IsException(array)) return array;
    DomDocumentOrderTraversal traversal = {
        .next = root, .boundary = root
    };
    if (argc == 0 && bridge->named_elements_last > 0) {
        size_t slot = 0;
        if (js_rt_bridge_node_slot_for_handle(
                bridge, bridge->named_elements_last, &slot)
            && bridge_node_is_connected(bridge->nodes[slot]))
            traversal.next = bridge->nodes[slot];
    }
    uint32_t count = 0;
    lxb_dom_node_t *last = NULL;
    bool shadow_present = document_shadow_trees_present();
    for (lxb_dom_node_t *at = dom_document_order_next(&traversal);
         at != NULL && count < NAMED_ELEMENT_LIMIT;
         at = dom_document_order_next(&traversal)) {
        /* The bridge does not know the roots the parser declared yet when
           this first runs, so the carrier itself is asked. */
        if (shadow_present && document_node_is_shadow_carrier(at)) {
            dom_document_order_skip_children(&traversal, at);
            continue;
        }
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        last = at;
        lxb_dom_element_t *el = lxb_dom_interface_element(at);
        if (el->first_attr == NULL) continue;
        size_t id_length = 0, name_length = 0;
        const char *id = NULL;
        lxb_dom_attr_t *id_attr = lxb_dom_element_id_attribute(el);
        if (id_attr != NULL) {
            const lxb_char_t *val = lxb_dom_attr_value(id_attr, &id_length);
            id = (const char *) val;
        }
        const char *name = document_named_element(at)
            ? document_attribute(at, "name", &name_length) : NULL;
        if (id_length == 0 && name_length == 0) continue;
        if (JS_IsUndefined(array)) {
            array = JS_NewArray(context);
            if (JS_IsException(array)) return array;
        }
        bool by_id = at->local_name == LXB_TAG_OBJECT
            || (at->local_name == LXB_TAG_IMG && name_length != 0);
        if (!named_element_append(context, array, &count, id, id_length, by_id ? 1 : 0)
            || !named_element_append(context, array, &count, name,
                                     name_length,
                                     at->local_name == LXB_TAG_IFRAME ? 2 : 1)) {
            JS_FreeValue(context, array);
            return JS_EXCEPTION;
        }
    }
    if (argc == 0 && last != NULL)
        bridge->named_elements_last = js_rt_bridge_register_node(bridge, last);
    return array;
}

/* The node after `at` in the subtree of `root`, in tree order. */
static lxb_dom_node_t *bridge_tree_next(lxb_dom_node_t *at,
                                        const lxb_dom_node_t *root)
{
    if (at->first_child != NULL) return at->first_child;
    while (at != root && at->next == NULL) at = at->parent;
    return at == root ? NULL : at->next;
}

static bool bridge_node_in_shadow(const DomBridge *bridge,
                                  const lxb_dom_node_t *node,
                                  const lxb_dom_node_t *root)
{
    for (; node != NULL && node != root; node = node->parent)
        if (bridge_node_is_shadow_root(bridge, node)) return true;
    return false;
}

/* Handles of the <iframe> and <frame> elements in the document's tree (or
   in the subtree at the optional root handle), in tree order: the
   containers of the document-tree child navigables window.length, window[i]
   and window[name] answer for exclude shadow trees. An insertion/removal
   walk, with a root handle, must still initialize/stop frames inside them.
   Inert template contents live in separate fragments. */
JSValue js_dom_frame_handles(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    JSValue array = JS_NewArray(context);
    if (JS_IsException(array) || bridge == NULL
        || bridge->document == NULL || bridge->document->html == NULL)
        return array;
    /* Most pages have no frames at all: skip the walk (this runs before
       every script and on every element insertion or removal). */
    if (document_frames_impossible(bridge->document)) return array;
    bool subtree = argc > 0 && !JS_IsUndefined(argv[0]);
    lxb_dom_node_t *root = subtree
        ? js_rt_bridge_node_arg(context, bridge, argv[0])
        : lxb_dom_interface_node(bridge->document->html);
    if (JS_HasException(context)) {
        JS_FreeValue(context, array);
        return JS_EXCEPTION;
    }
    if (root == NULL) return array;
    /* The whole tree is read for a few elements at most: only one found is
       looked at closely. */
    uint32_t count = 0;
    for (lxb_dom_node_t *at = root; at != NULL && count < DOM_QUERY_RESULT_LIMIT;
         at = bridge_tree_next(at, root)) {
        if ((at->local_name != LXB_TAG_IFRAME
             && at->local_name != LXB_TAG_FRAME)
            || at->type != LXB_DOM_NODE_TYPE_ELEMENT || at->ns != LXB_NS_HTML
            || (!subtree && bridge_node_in_shadow(bridge, at, root)))
            continue;
        int64_t handle = js_rt_bridge_register_node(bridge, at);
        if (handle == 0) {
            JS_FreeValue(context, array);
            return bridge_throw_handles_exhausted(context);
        }
        if (js_rt_define_index(context, array, count++,
                                 JS_NewInt64(context, handle)) < 0) {
            JS_FreeValue(context, array);
            return JS_EXCEPTION;
        }
    }
    return array;
}

JSValue js_dom_content(JSContext *context, JSValueConst this_value,
                       int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    size_t length = 0;
    const char *name = document_element_name(node, &length);
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || node->ns != LXB_NS_HTML || name == NULL || length != 8
        || strncasecmp(name, "template", 8) != 0) {
        return JS_NewInt64(context, 0);
    }
    lxb_html_template_element_t *element = lxb_html_interface_template(node);
    return bridge_node_handle_value(
        context, bridge, lxb_dom_interface_node(element->content));
}

#define DOM_TEXT_CONTENT_NODE_LIMIT 200000u
#define DOM_TEXT_CONTENT_BYTE_LIMIT (8u * 1024u * 1024u)

/* Text reads walk the whole subtree under their own, larger quota and
   throw rather than publish a prefix when they reach it. */
static DomDocumentOrderTraversal bridge_text_content_walk(lxb_dom_node_t *root)
{
    return (DomDocumentOrderTraversal) {
        .next = root, .boundary = root,
        .visit_limit = DOM_TEXT_CONTENT_NODE_LIMIT,
    };
}

/* The next Text descendant of `root`. A shadow root is not a child of its host,
   so a host's descendants stop at its carrier; `root` itself may be one, when
   script reads the shadow root's own text. */
static lxb_dom_node_t *bridge_text_content_next(
    DomDocumentOrderTraversal *walk, const lxb_dom_node_t *root,
    bool shadow_trees)
{
    lxb_dom_node_t *at;
    while ((at = dom_document_order_next(walk)) != NULL
           && at->type != LXB_DOM_NODE_TYPE_TEXT) {
        if (shadow_trees && at != root && bridge_node_is_carrier(at))
            dom_document_order_climb(
                walk, at, DOM_TEXT_CONTENT_NODE_LIMIT);
    }
    return at;
}

static JSValue bridge_text_string(JSContext *context, const char *text, size_t length)
{
    /* A large textContent read (such as a multi-megabyte inline JSON payload)
       allocates rope chunks that do not trigger automatic GC on every chunk.
       Collect due garbage before allocating when the string would otherwise
       push past the heap's remaining headroom. */
    if (length >= 64u * 1024u) {
        DomBridge *bridge = JS_GetContextOpaque(context);
        ScriptRuntime *runtime = bridge == NULL ? NULL : bridge->host;
        if (runtime != NULL
            && length > script_runtime_heap_remaining(runtime)
            && (length > script_runtime_heap_available(runtime)
                || js_rt_gc_due(runtime))) {
            (void) script_runtime_collect_and_trim(runtime);
        }
    }
    return JS_NewStringLenUTF8RopePortable(context, text, length);
}

JSValue js_dom_get_text(JSContext *context, JSValueConst this_value,
                        int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
                           ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL) return JS_NULL;
    /* Do not put read-only scratch in Lexbor's retained text arena. In
       particular, a large style.textContent read used to leave another arena
       chunk resident after its temporary string was freed. No author code is
       invoked while these borrowed bytes are copied into the JS string. */
    lxb_dom_node_t *text_node = node;
    if ((node->type == LXB_DOM_NODE_TYPE_ELEMENT
         || node->type == LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT)
        && node->first_child != NULL && node->first_child == node->last_child
        && node->first_child->type == LXB_DOM_NODE_TYPE_TEXT)
        text_node = node->first_child;
    if (text_node->type == LXB_DOM_NODE_TYPE_TEXT
        || text_node->type == LXB_DOM_NODE_TYPE_COMMENT
        || text_node->type == LXB_DOM_NODE_TYPE_PROCESSING_INSTRUCTION) {
        const lexbor_str_t *data =
            &lxb_dom_interface_character_data(text_node)->data;
        return bridge_text_string(context,
            data->data == NULL ? "" : (const char *) data->data, data->length);
    }
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT
        && node->type != LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT)
    {
        if (node->type == LXB_DOM_NODE_TYPE_ATTRIBUTE) {
            size_t length = 0;
            const lxb_char_t *text = lxb_dom_attr_value(lxb_dom_interface_attr(node), &length);
            return bridge_text_string(context, text == NULL ? "" : (const char *) text, length);
        }
        return JS_NewString(context, "");
    }

    /* Complete results or an explicit quota error, never a silent prefix.
       These bounds cover the admitted document and the existing rendered-text
       traversal ceiling while keeping hostile script-built trees bounded. */
    size_t length = 0;
    bool shadow_trees = document_shadow_trees_present();
    DomDocumentOrderTraversal walk = bridge_text_content_walk(node);
    for (lxb_dom_node_t *at = bridge_text_content_next(&walk, node, shadow_trees);
         at != NULL;
         at = bridge_text_content_next(&walk, node, shadow_trees)) {
        size_t bytes = lxb_dom_interface_text(at)->char_data.data.length;
        if (bytes > DOM_TEXT_CONTENT_BYTE_LIMIT - length)
            return JS_ThrowRangeError(context, "textContent byte quota exceeded");
        length += bytes;
    }
    if (walk.exhausted)
        return JS_ThrowRangeError(context, "textContent node quota exceeded");
    char local[512];
    char *text = length <= sizeof(local) ? local
        : budget_malloc(bridge->budget, length);
    if (text == NULL) return JS_ThrowOutOfMemory(context);
    size_t used = 0;
    walk = bridge_text_content_walk(node);
    for (lxb_dom_node_t *at = bridge_text_content_next(&walk, node, shadow_trees);
         at != NULL;
         at = bridge_text_content_next(&walk, node, shadow_trees)) {
        const lexbor_str_t *data = &lxb_dom_interface_text(at)->char_data.data;
        if (data->length != 0) memcpy(text + used, data->data, data->length);
        used += data->length;
    }
    JSValue value = bridge_text_string(context, text, length);
    if (text != local) budget_free(bridge->budget, text);
    return value;
}

JS_RT_GUARDED_NATIVE(, js_dom_get_attribute)(JSContext *context,
                             JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
                           ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT || argc < 2) {
        return JS_NULL;
    }
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    if (element->first_attr == NULL) return JS_NULL;
    size_t name_length = 0;
    const char *name = JS_ToCStringLen(context, &name_length, argv[1]);
    if (name == NULL) return JS_EXCEPTION;
    size_t value_length = 0;
    const lxb_char_t *value = NULL;
    bool present = false;
    if (node->ns == LXB_NS_HTML) {
        lxb_dom_attr_t *attr = lxb_dom_element_attr_by_name(
            element, (const lxb_char_t *) name, name_length);
        if (attr != NULL) {
            present = true;
            value = lxb_dom_attr_value(attr, &value_length);
        }
    } else {
        /* Lexbor's local-name lookup folds case even for foreign elements.
           Preserve their qualified spelling without allocating Attr wrappers. */
        lxb_dom_attr_t *attr = element->first_attr;
        for (size_t i = 0; attr != NULL && i < 4096u; i++, attr = attr->next) {
            size_t length = 0;
            const lxb_char_t *qualified = lxb_dom_attr_qualified_name(attr, &length);
            if (qualified == NULL || length != name_length ||
                memcmp(qualified, name, length) != 0) continue;
            present = true;
            value = lxb_dom_attr_value(attr, &value_length);
            break;
        }
    }
    JS_FreeCString(context, name);
    return !present ? JS_NULL
                    : JS_NewStringLen(context,
                                      value == NULL ? ""
                                                    : (const char *) value,
                                      value == NULL ? 0 : value_length);
}

JSValue js_dom_record_event(JSContext *context,
                            JSValueConst this_value,
                            int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge != NULL && bridge->result != NULL) {
        bridge->result->events_dispatched++;
    }
    return JS_UNDEFINED;
}

JSValue js_dom_record_event_handler(JSContext *context,
                                    JSValueConst this_value,
                                    int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge != NULL && bridge->result != NULL) {
        bridge->result->event_handlers_invoked++;
    }
    return JS_UNDEFINED;
}

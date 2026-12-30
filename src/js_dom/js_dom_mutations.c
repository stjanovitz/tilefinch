/* The mutation natives and the mutation journal: node creation and
   cloning, text and innerHTML writes, attributes, form controls and
   inline style, tree insertion and removal; and how a script DOM
   mutation is classified (resource and SVG-raster effects, :has() reach,
   form-owner moves), recorded for layout and style invalidation, and
   summarized when the journal overflows. bridge_mutated*() are the entry
   points the natives call.
   Part of the DOM bridge owner (src/js_dom/js_dom_private.h). */

#include "js_dom/js_dom_private.h"
#include "style_animations.h"
#include "style_mutation.h"
#include "form_constraints.h"

/* Exported by Lexbor's dom/interfaces/element.c but not declared in its
   headers: records an element's qualified name with its case. */
LXB_API lxb_status_t
lxb_dom_element_qualified_name_set(lxb_dom_element_t *element,
                                   const lxb_char_t *prefix, size_t prefix_len,
                                   const lxb_char_t *lname, size_t lname_len);
/* Exported by Lexbor's tag/tag.c but not declared in its headers: the tag
   entry for `name` as spelled, made when missing; LXB_TAG__UNDEF gives a
   new entry its own tag id. */
LXB_API const lxb_tag_data_t *
lxb_tag_append(lexbor_hash_t *hash, lxb_tag_id_t tag_id,
               const lxb_char_t *name, size_t length);

ScriptMutationJournal *js_rt_bridge_journal(DomBridge *bridge)
{
    if (bridge == NULL) return NULL;
    if (bridge->mutations != NULL || bridge->mutations_unrecorded)
        return bridge->mutations;
    bridge->mutations = budget_calloc(bridge->budget, 1,
                                      sizeof(*bridge->mutations));
    if (bridge->mutations == NULL) bridge->mutations_unrecorded = true;
#if defined(TILEFINCH_FRAME_LITE)
    else tilefinch_frame_lite_counters.mutation_journals++;
#endif
    return bridge->mutations;
}

/* Before a parent's children are replaced: the caller's note says that
   content changed, not that a stylesheet left with it. (A <style>'s own
   text is the note's to classify.) */
static void bridge_note_children_styles(DomBridge *bridge,
                                        const lxb_dom_node_t *parent)
{
    if (parent->local_name == LXB_TAG_STYLE
        || !bridge_node_is_connected(parent)
        || !stylesheet_style_source_within(bridge->stylesheet, parent)) return;
    ScriptMutationJournal *journal = js_rt_bridge_journal(bridge);
    if (journal == NULL) return;
    journal->resource_rebuild_required = true;
    journal->stylesheet_rebuild_required = true;
}

/* Element.moveBefore is inserting within the page: the removing steps do
   not run (dom.js). Read as an own data property, so that no page getter
   can run in the middle of a move. */
static bool bridge_move_preserved(DomBridge *bridge)
{
    JSContext *context = bridge->host->context;
    JSAtom atom = JS_NewAtom(context, "__tilefinchCustomElementMovePreserved");
    if (atom == JS_ATOM_NULL) return false;
    JSValue global = JS_GetGlobalObject(context);
    JSPropertyDescriptor slot;
    bool preserved = false;
    if (JS_GetOwnProperty(context, &slot, global, atom) > 0) {
        preserved = JS_VALUE_GET_TAG(slot.value) == JS_TAG_INT
            && JS_VALUE_GET_INT(slot.value) > 0;
        JS_FreeValue(context, slot.value);
        JS_FreeValue(context, slot.getter);
        JS_FreeValue(context, slot.setter);
    }
    JS_FreeValue(context, global);
    JS_FreeAtom(context, atom);
    return preserved;
}

/* Leaving the document takes a dialog or popover out of the top layer (the
   HTML removing steps): a dialog stays open, no longer modal, and a popover
   closes. With `children` only what is below root leaves. A document that
   never showed one does not know the name. */
static void bridge_leave_top_layer(DomBridge *bridge, lxb_dom_node_t *root,
                                   bool children, bool moving)
{
    static const char *const markers[] = {
        "data-tilefinch-modal", "data-tilefinch-popover-open"
    };
    if (bridge->document == NULL || bridge->document->html == NULL) return;
    for (size_t i = 0; i < 2u; i++) {
        size_t size = strlen(markers[i]);
        if (lxb_dom_attr_data_by_local_name(
                lxb_dom_interface_document(bridge->document->html)->attrs,
                (const lxb_char_t *) markers[i], size) == NULL) continue;
        if (moving && bridge_move_preserved(bridge)) return;
        DomDocumentOrderTraversal traversal = {
            .next = children ? root->first_child : root, .boundary = root
        };
        for (lxb_dom_node_t *at = dom_document_order_next(&traversal);
             at != NULL; at = dom_document_order_next(&traversal))
            if (at->type == LXB_DOM_NODE_TYPE_ELEMENT)
                (void) lxb_dom_element_remove_attribute(
                    lxb_dom_interface_element(at),
                    (const lxb_char_t *) markers[i], size);
    }
}

static void bridge_detach_and_discard_children(
    DomBridge *bridge, lxb_dom_node_t *parent)
{
    if (bridge == NULL || parent == NULL) return;
    bool trace = tilefinch_trace_script_failures();
    /* A removed subtree a wrapper keeps may hold rooted event state that
       must move to its wrappers, as for bridge_note_removal. */
    if (parent->first_child != NULL) {
        js_dom_bridge_event_state_splitting(bridge, parent);
        bridge_arm_wrapper_sweep(bridge);
    }
    bridge_note_children_styles(bridge, parent);
    bridge_leave_top_layer(bridge, parent, true, false);
    while (parent->first_child != NULL) {
        lxb_dom_node_t *child = parent->first_child;
        unsigned child_type = (unsigned) child->type;
        char child_name[32] = {0};
        if (trace && child->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            size_t name_length = 0;
            const char *name = document_element_name(child, &name_length);
            if (name != NULL) {
                if (name_length >= sizeof(child_name)) {
                    name_length = sizeof(child_name) - 1;
                }
                memcpy(child_name, name, name_length);
            }
        }
        /* Published by the caller's INNER_HTML note. */
        document_style_quiet_begin();
        lxb_dom_node_remove(child);
        document_style_quiet_end();
        /* A JavaScript-held descendant keeps the complete detached subtree
           alive, including otherwise-unwrapped ancestors.  That preserves
           parent/sibling relationships and lets the subtree be reinserted.
           Unobserved trees are reclaimed immediately instead of waiting for
           a later QuickJS collection cycle. */
        size_t released = js_dom_bridge_discard_own_child(bridge, child);
        if (trace) {
            fprintf(stderr,
                    "dom-detach-child type=%u name=\"%s\" retained=%s "
                    "released-handles=%zu\n",
                    child_type, child_name,
                    released == 0 ? "yes" : "no", released);
        }
    }
}

/* innerHTML marks every parsed script "already started", so it never runs.
   Range.createContextualFragment instead clears that flag and the parser
   document: its scripts are script-inserted (programmatic, not force-async)
   and run through the ordinary insertion path, CSP included, when the
   fragment is connected. Those must all get native state, or one would be
   silently inert, so a capacity failure there rolls back and reports. */
static bool script_element_states_register_parsed_subtree(
    DomBridge *bridge, lxb_dom_node_t *container, bool unstarted)
{
    if (bridge == NULL || container == NULL) return false;
    size_t initial_count = bridge->script_element_count;
    DomDocumentOrderTraversal traversal = {
        .next = container->first_child, .boundary = container
    };
    for (lxb_dom_node_t *at = dom_document_order_next(&traversal);
         at != NULL; at = dom_document_order_next(&traversal)) {
        size_t name_length = 0;
        const char *name = document_element_name(at, &name_length);
        if (name == NULL || name_length != 6
            || strncasecmp(name, "script", 6) != 0) continue;
        ScriptElementState *state = js_rt_script_element_state_register(
            bridge, at, !unstarted || at->ns == LXB_NS_HTML);
        if (state != NULL) {
            state->programmatic = unstarted;
            state->force_async = false;
            state->already_started = !unstarted;
            state->fragment_parsed = true;
        } else if (!unstarted) {
            bridge->fragment_script_state_overflow = true;
        } else {
            bridge->script_element_count = initial_count;
            return false;
        }
    }
    return true;
}

/* HTML's script cloning steps copy only "already started": a clone of a
   script that ran (or failed, or was refused) never runs, and a clone of
   one that never started (template contents, a non-script type, no
   source yet) runs once when inserted. Everything else is a new element's:
   no parser document (script-inserted) and force-async set.

   Every cloned script element gets native state, including clones of the
   host parser's scripts, which have none: a script without state is what
   the document pipeline's discovery waves execute as newly inserted, which
   ran parser-script clones a second time. */
static bool script_element_states_clone_pass(
    DomBridge *bridge, lxb_dom_node_t *source, lxb_dom_node_t *clone,
    bool deep, size_t *started, size_t *unstarted)
{
    size_t initial_count = bridge->script_element_count;
    DomDocumentOrderTraversal source_traversal = {
        .next = source, .boundary = source
    };
    DomDocumentOrderTraversal clone_traversal = {
        .next = clone, .boundary = clone
    };
    for (;;) {
        lxb_dom_node_t *source_node = dom_document_order_next(
            &source_traversal);
        lxb_dom_node_t *clone_node = dom_document_order_next(
            &clone_traversal);
        if (source_node == NULL || clone_node == NULL) break;
        size_t name_length = 0;
        const char *name = document_element_name(source_node, &name_length);
        ScriptElementState *source_state = js_rt_script_element_state_find(
            bridge, source_node);
        if (source_state != NULL
            || (name != NULL && name_length == 6
                && strncasecmp(name, "script", 6) == 0)) {
            bool already_started = source_state != NULL
                ? source_state->already_started
                : js_rt_script_element_parser_started(source_node);
            bool html = source_state != NULL ? source_state->html
                                             : source_node->ns == LXB_NS_HTML;
            ScriptElementState *clone_state =
                js_rt_script_element_state_register(bridge, clone_node, html);
            if (clone_state == NULL) {
                bridge->script_element_count = initial_count;
                return false;
            }
            clone_state->programmatic = true;
            clone_state->force_async = html;
            clone_state->already_started = already_started;
#if TILEFINCH_SCRIPT_CLONE_CENSUS
            clone_state->census_started_clone = already_started;
#endif
            if (already_started) (*started)++;
            else (*unstarted)++;
        }
        if (!deep) break;
    }
    return true;
}

/* The table is bounded and its entries are released only when a dropped
   clone's wrapper is reclaimed, which a long synchronous script (a slider
   cloning slides in a loop) never reaches on its own. A full table first
   reclaims dead wrappers, as handle registration does; when the subtree
   still cannot be recorded, the clone is refused and reported rather than
   produced with a script that could run again. */
static bool script_element_states_clone_subtree(
    DomBridge *bridge, lxb_dom_node_t *source, lxb_dom_node_t *clone,
    bool deep)
{
    if (bridge == NULL || source == NULL || clone == NULL) return false;
    size_t started = 0, unstarted = 0;
    bool recorded = script_element_states_clone_pass(
        bridge, source, clone, deep, &started, &unstarted);
    if (!recorded) {
        js_dom_bridge_reclaim_node_slots(bridge, source, false);
        started = unstarted = 0;
        recorded = script_element_states_clone_pass(
            bridge, source, clone, deep, &started, &unstarted);
    }
#if TILEFINCH_SCRIPT_CLONE_CENSUS
    if (bridge->result != NULL) {
        js_rt_saturating_add_size(
            recorded ? &bridge->result->script_clones_started
                     : &bridge->result->script_clones_refused,
            recorded ? started : 1);
        if (recorded) js_rt_saturating_add_size(
            &bridge->result->script_clones_unstarted, unstarted);
    }
#else
    (void) started;
    (void) unstarted;
#endif
    return recorded;
}

static bool bridge_mutation_name_equal(const char *name, size_t length,
                                       const char *wanted)
{
    size_t wanted_length = strlen(wanted);
    if (name == NULL || length != wanted_length) return false;
    for (size_t i = 0; i < length; i++) {
        if (tolower((unsigned char) name[i])
            != tolower((unsigned char) wanted[i])) return false;
    }
    return true;
}

static bool bridge_mutation_node_name_is(lxb_dom_node_t *node,
                                         const char *wanted)
{
    size_t length = 0;
    const char *name = document_element_name(node, &length);
    return bridge_mutation_name_equal(name, length, wanted);
}

static bool bridge_mutation_inside_svg(lxb_dom_node_t *node)
{
    size_t depth = 0;
    for (lxb_dom_node_t *at = node; at != NULL && depth++ < DOCUMENT_ANCESTOR_LIMIT;
         at = at->parent) {
        if (bridge_mutation_node_name_is(at, "svg")) return true;
    }
    return false;
}

static bool bridge_mutation_subtree_contains_image(
    const DomBridge *bridge, lxb_dom_node_t *root)
{
    enum { MAXIMUM_WORK = 256, MAXIMUM_DEPTH = 48 };
    if (root == NULL) return false;
    lxb_dom_node_t *node = root;
    size_t work = 0, depth = 0;
    for (;;) {
        /* Bounded-out is resource-sensitive: a conservative refresh is
           preferable to retaining a stale raster below a large subtree. */
        if (++work > MAXIMUM_WORK) return true;
        if (bridge_mutation_node_name_is(node, "svg")
            || (bridge_mutation_node_name_is(node, "img")
                && bridge->images != NULL
                && images_find_node(bridge->images, node) == NULL
                /* A formerly visible missing image is not a reveal. Its
                   explicit src mutation/retry owns discovery. Internal:
                   script observes none of it, so a truncated (bounded
                   focus) layout's box is evidence too. */
                && layout_box_for_node(bridge->layout, node) == NULL))
            return true;
        if (node->first_child != NULL && depth < MAXIMUM_DEPTH) {
            node = node->first_child;
            depth++;
            continue;
        }
        while (node != root && node->next == NULL) {
            node = node->parent;
            if (depth != 0) depth--;
        }
        if (node == root) break;
        node = node->next;
    }
    return false;
}

/* Only a document holding inline SVG rasters has a presentation-only raster
   to go stale; without one, colour and custom-property churn refreshes
   nothing and must not pay for an image refresh. */
static bool bridge_mutation_has_inline_svg_rasters(const DomBridge *bridge)
{
    return bridge->images != NULL
        && (bridge->images->stats.inline_svg_rasterized != 0
            || bridge->images->stats.inline_svg_refresh_reused != 0
            || bridge->images->stats.inline_svg_preview_reused != 0);
}

/* Inline-style properties that can change what an SVG beneath resolves for
   its raster (currentColor, em sizes, inherited presentation values, a
   custom property one of those reads). */
static bool bridge_mutation_style_property_affects_svg_raster(
    const char *name, size_t length)
{
    if (name == NULL) return false;
    if (length > 2 && name[0] == '-' && name[1] == '-') return true;
    return bridge_mutation_name_equal(name, length, "color")
        || bridge_mutation_name_equal(name, length, "font")
        || bridge_mutation_name_equal(name, length, "font-size")
        || (length >= 4 && strncasecmp(name, "fill", 4) == 0)
        || (length >= 6 && strncasecmp(name, "stroke", 6) == 0);
}

static bool bridge_mutation_style_property_reaches_images(
    const char *name, size_t length)
{
    return bridge_mutation_name_equal(name, length, "display")
        || bridge_mutation_name_equal(name, length, "visibility")
        || bridge_mutation_name_equal(name, length, "opacity")
        || bridge_mutation_style_property_affects_svg_raster(name, length);
}

/* Whether a style attribute's text names only box geometry. Unknown names and
   anything that could indirect (a url() or var()) count against it. */
static bool bridge_style_text_is_geometry(const char *text, size_t length)
{
    static const struct { const char *name; uint8_t length; } geometry[] = {
        {"height", 6}, {"width", 5}, {"min-height", 10}, {"min-width", 9},
        {"max-height", 10}, {"max-width", 9}, {"top", 3}, {"left", 4},
        {"right", 5}, {"bottom", 6}, {"margin", 6}, {"padding", 7},
        {"grid", 4}, {"flex", 4}, {"transform", 9}, {"position", 8},
        {"order", 5}, {"gap", 3}, {"inset", 5}, {"z-index", 7}
    };
    if (length > 512u) return false;
    for (size_t at = 0; at < length;) {
        while (at < length && (text[at] == ';' || text[at] == ' '
                               || text[at] == '\t' || text[at] == '\n')) at++;
        if (at == length) break;
        size_t name = at;
        while (at < length && text[at] != ':' && text[at] != ';') at++;
        if (at == length || text[at] != ':') return false;
        size_t name_length = at - name;
        bool known = false;
        for (size_t i = 0; !known && i < sizeof(geometry) / sizeof(geometry[0]);
             i++) {
            /* Longhands of the same family (margin-top, grid-row). */
            known = name_length >= geometry[i].length
                && strncasecmp(text + name, geometry[i].name,
                               geometry[i].length) == 0
                && (name_length == geometry[i].length
                    || text[name + geometry[i].length] == '-');
        }
        if (!known) return false;
        for (; at < length && text[at] != ';'; at++)
            if (text[at] == '(' && (at < 3
                    || strncasecmp(text + at - 3, "url", 3) == 0
                    || strncasecmp(text + at - 3, "var", 3) == 0))
                return false;
    }
    return true;
}

static bool bridge_mutation_inside_style(lxb_dom_node_t *node)
{
    for (lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
        if (bridge_mutation_node_name_is(at, "style")) return true;
    }
    return false;
}

typedef enum {
    BRIDGE_MUTATION_RESOURCE_NONE = 0,
    BRIDGE_MUTATION_RESOURCE_IMAGE = 1u << 0,
    BRIDGE_MUTATION_RESOURCE_STYLESHEET = 1u << 1,
    BRIDGE_MUTATION_RESOURCE_BOUNDED_OUT = 1u << 2,
    /* Not a fetched resource: a <meta http-equiv=refresh>, which navigation
       must consider for the document's declarative refresh. */
    BRIDGE_MUTATION_RESOURCE_REFRESH_META = 1u << 3,
    /* An inline <svg> below the root. Nothing to retire when it leaves, but
       an inserted one is drawn only once image discovery has seen it, and
       no record names it: it arrived inside the record's root. */
    BRIDGE_MUTATION_RESOURCE_NESTED_SVG = 1u << 4,
    /* A <link> that is neither a stylesheet nor a style preload. */
    BRIDGE_MUTATION_RESOURCE_OTHER_LINK = 1u << 5
} BridgeMutationResourceFlags;

/* An HTML <meta> whose http-equiv is "refresh" (ASCII case-insensitive,
   untrimmed, as the enumerated attribute is matched). */
static bool bridge_mutation_link_is_style_resource(lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *rel = document_attribute(node, "rel", &length);
    if (rel == NULL) return false;
    bool preload = false;
    size_t at = 0;
    while (at < length) {
        while (at < length && isspace((unsigned char) rel[at])) at++;
        size_t start = at;
        while (at < length && !isspace((unsigned char) rel[at])) at++;
        if (at - start == sizeof("stylesheet") - 1
            && strncasecmp(rel + start, "stylesheet",
                           sizeof("stylesheet") - 1) == 0) return true;
        if (at - start == sizeof("preload") - 1
            && strncasecmp(rel + start, "preload",
                           sizeof("preload") - 1) == 0) preload = true;
    }
    const char *as = document_attribute(node, "as", &length);
    return preload && as != NULL && length == 5u
        && strncasecmp(as, "style", 5u) == 0;
}

static BridgeMutationResourceFlags bridge_mutation_resource_attribute(
    lxb_dom_node_t *node, const char *name, size_t length)
{
    if (node == NULL || name == NULL) return BRIDGE_MUTATION_RESOURCE_NONE;
    if (bridge_mutation_node_name_is(node, "img")) {
        return (bridge_mutation_name_equal(name, length, "src")
            || bridge_mutation_name_equal(name, length, "srcset")
            || bridge_mutation_name_equal(name, length, "sizes")
            || bridge_mutation_name_equal(name, length, "data-src")
            || bridge_mutation_name_equal(name, length, "data-srcset"))
            ? BRIDGE_MUTATION_RESOURCE_IMAGE
            : BRIDGE_MUTATION_RESOURCE_NONE;
    }
    if (bridge_mutation_node_name_is(node, "source")) {
        return (bridge_mutation_name_equal(name, length, "srcset")
            || bridge_mutation_name_equal(name, length, "data-srcset")
            || bridge_mutation_name_equal(name, length, "media")
            || bridge_mutation_name_equal(name, length, "type"))
            ? BRIDGE_MUTATION_RESOURCE_IMAGE
            : BRIDGE_MUTATION_RESOURCE_NONE;
    }
    if (bridge_mutation_node_name_is(node, "video")) {
        return bridge_mutation_name_equal(name, length, "poster")
            ? BRIDGE_MUTATION_RESOURCE_IMAGE
            : BRIDGE_MUTATION_RESOURCE_NONE;
    }
    if (bridge_mutation_node_name_is(node, "link")) {
        /* A rel transition may remove the sheet which was active before the
           mutation, so it cannot be classified from the new value alone. */
        if (bridge_mutation_name_equal(name, length, "rel")
            || bridge_mutation_name_equal(name, length, "as")) {
            return BRIDGE_MUTATION_RESOURCE_STYLESHEET;
        }
        return bridge_mutation_link_is_style_resource(node)
               && (bridge_mutation_name_equal(name, length, "href")
                   || bridge_mutation_name_equal(name, length, "media")
                   || bridge_mutation_name_equal(name, length, "crossorigin")
                   || bridge_mutation_name_equal(name, length, "integrity")
                   || bridge_mutation_name_equal(name, length, "disabled"))
            ? BRIDGE_MUTATION_RESOURCE_STYLESHEET
            : BRIDGE_MUTATION_RESOURCE_NONE;
    }
    if (bridge_mutation_node_name_is(node, "style")) {
        return (bridge_mutation_name_equal(name, length, "media")
                || bridge_mutation_name_equal(name, length, "type"))
            ? BRIDGE_MUTATION_RESOURCE_STYLESHEET
            : BRIDGE_MUTATION_RESOURCE_NONE;
    }
    if (bridge_mutation_node_name_is(node, "base")) {
        return bridge_mutation_name_equal(name, length, "href")
            ? BRIDGE_MUTATION_RESOURCE_STYLESHEET
            : BRIDGE_MUTATION_RESOURCE_NONE;
    }
    if (bridge_mutation_node_name_is(node, "use")) {
        return (bridge_mutation_name_equal(name, length, "href")
                || bridge_mutation_name_equal(name, length, "xlink:href"))
            ? BRIDGE_MUTATION_RESOURCE_IMAGE
            : BRIDGE_MUTATION_RESOURCE_NONE;
    }
    return BRIDGE_MUTATION_RESOURCE_NONE;
}

static bool bridge_mutation_inline_style_has_resource(lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *style = document_attribute(node, "style", &length);
    if (style == NULL || length < 4) return false;
    /* The renderer's only externally fetched inline-style value is a CSS
       image URL.  A var() can resolve to one through either the declaration
       itself or a custom property consumed by an image declaration, so it is
       conservatively resource-sensitive too.  Match function names folded
       and tolerate whitespace before the opening parenthesis.  Removing the
       last resource value does not need a rebuild: the next layout reads the
       live declaration and any now-unused resource remains safely owned until
       teardown. */
    for (size_t at = 0; at + 3 < length; at++) {
        bool url = tolower((unsigned char) style[at]) == 'u'
            && tolower((unsigned char) style[at + 1]) == 'r'
            && tolower((unsigned char) style[at + 2]) == 'l';
        bool variable = tolower((unsigned char) style[at]) == 'v'
            && tolower((unsigned char) style[at + 1]) == 'a'
            && tolower((unsigned char) style[at + 2]) == 'r';
        if (!url && !variable) continue;
        size_t after = at + 3;
        while (after < length
               && isspace((unsigned char) style[after])) after++;
        if (after < length && style[after] == '(') return true;
    }
    return false;
}

static bool bridge_mutation_style_property_is_resource(
    const char *name, size_t length)
{
    if (name == NULL) return true;
    return (length >= 2 && name[0] == '-' && name[1] == '-')
        || bridge_mutation_name_equal(name, length, "background")
        || bridge_mutation_name_equal(name, length, "background-image")
        || bridge_mutation_name_equal(name, length, "mask")
        || bridge_mutation_name_equal(name, length, "mask-image");
}

/* Preload and prefetch links that arrive with `root` owe an event. */
static void bridge_queue_link_events(DomBridge *bridge, lxb_dom_node_t *root)
{
    lxb_dom_node_t *node = root;
    for (size_t work = 0; work < 256u; work++) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && node->local_name == LXB_TAG_LINK && node->ns == LXB_NS_HTML)
            js_rt_queue_link_event(bridge, node);
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        if (node == root) return;
        node = node->next;
    }
}

static BridgeMutationResourceFlags bridge_mutation_resource_subtree(
    const PocDocument *document, lxb_dom_node_t *root)
{
    /* DOM parent links let this be a stackless depth-first walk.  The caps
       prevent hostile author trees from turning one bridge call into an
       unbounded PSP stack/work boundary; bounded-out means "unknown", never
       "clean".  The root's siblings are intentionally outside the subtree. */
    enum { MAXIMUM_SUBTREE_WORK = 256, MAXIMUM_SUBTREE_DEPTH = 48 };
    if (root == NULL) return BRIDGE_MUTATION_RESOURCE_NONE;
    bool adopters = document_adoption_shadow_roots_present(document);
    lxb_dom_node_t *node = root;
    size_t work = 0, depth = 0;
    BridgeMutationResourceFlags result = BRIDGE_MUTATION_RESOURCE_NONE;
    for (;;) {
        if (++work > MAXIMUM_SUBTREE_WORK) {
            return result | BRIDGE_MUTATION_RESOURCE_BOUNDED_OUT;
        }
        size_t tag_length = 0;
        const char *tag = document_element_name(node, &tag_length);
        if (bridge_mutation_name_equal(tag, tag_length, "style")) {
            result |= BRIDGE_MUTATION_RESOURCE_STYLESHEET;
        }
        if (document_is_refresh_meta(node)) {
            result |= BRIDGE_MUTATION_RESOURCE_REFRESH_META;
        }
        if (node != root
            && bridge_mutation_name_equal(tag, tag_length, "svg")) {
            result |= BRIDGE_MUTATION_RESOURCE_NESTED_SVG;
        }
        /* A shadow root's adopted sheets enter or leave the cascade with
           its carrier. */
        if (adopters && node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && document_adoption_root_has_sheets(document, node)) {
            result |= BRIDGE_MUTATION_RESOURCE_STYLESHEET;
        }
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            bool link = bridge_mutation_name_equal(tag, tag_length, "link");
            bool stylesheet_link =
                link && bridge_mutation_link_is_style_resource(node);
            if (stylesheet_link) {
                result |= BRIDGE_MUTATION_RESOURCE_STYLESHEET;
            } else if (link) {
                result |= BRIDGE_MUTATION_RESOURCE_OTHER_LINK;
            }
            /* bridge_mutation_resource_attribute() classifies attributes of
               these elements only; on any other element every lookup below
               would be answered "none". */
            bool resource_element = link
                || bridge_mutation_name_equal(tag, tag_length, "img")
                || bridge_mutation_name_equal(tag, tag_length, "source")
                || bridge_mutation_name_equal(tag, tag_length, "video")
                || bridge_mutation_name_equal(tag, tag_length, "base")
                || bridge_mutation_name_equal(tag, tag_length, "use");
            static const char *const attributes[] = {
                "src", "srcset", "data-src", "data-srcset", "href",
                "xlink:href", "rel", "media", "type", "sizes", "poster"
            };
            for (size_t i = 0; resource_element
                 && i < sizeof(attributes) / sizeof(attributes[0]); i++) {
                /* A connected rel mutation is destructive because its old
                   value may have removed a stylesheet. For an inserted
                   subtree the final rel is fully known; only stylesheets
                   and style preloads belong to this resource lane. */
                if (!stylesheet_link && link
                    && bridge_mutation_name_equal(
                        attributes[i], strlen(attributes[i]), "rel")) {
                    continue;
                }
                size_t length = 0;
                (void) document_attribute(node, attributes[i], &length);
                if (length != 0) {
                    result |= bridge_mutation_resource_attribute(
                        node, attributes[i], strlen(attributes[i]));
                }
            }
            if (bridge_mutation_inline_style_has_resource(node)) {
                result |= BRIDGE_MUTATION_RESOURCE_IMAGE;
            }
        }
        if (node->first_child != NULL) {
            if (++depth > MAXIMUM_SUBTREE_DEPTH) {
                return result | BRIDGE_MUTATION_RESOURCE_BOUNDED_OUT;
            }
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) {
            node = node->parent;
            depth--;
        }
        if (node == root) break;
        node = node->next;
    }
    return result;
}

static bool bridge_mutation_record_equal(
    const ScriptMutationRecord *record, ScriptMutationKind kind,
    const lxb_dom_node_t *node, const char *attribute,
    size_t attribute_length)
{
    if (record == NULL || record->kind != kind || record->node != node) {
        return false;
    }
    size_t stored_length = strlen(record->attribute);
    if (attribute == NULL) return stored_length == 0;
    /* Renderer records retain a conservative dependency prefix, not the
       author-visible attribute name. Compare the same bounded prefix we
       store: otherwise every write to a long name occupies another slot.
       Resource flags are still accumulated from every full-name mutation. */
    if (attribute_length >= sizeof(record->attribute))
        attribute_length = sizeof(record->attribute) - 1u;
    if (stored_length != attribute_length) return false;
    for (size_t i = 0; i < attribute_length; i++) {
        if (record->attribute[i]
            != (char) tolower((unsigned char) attribute[i])) return false;
    }
    return true;
}

/* Adds `root` to the overflow roots, merged past the limit into the
   deepest ancestor it shares with one of them. */
static void bridge_mutation_overflow_add(ScriptMutationJournal *journal,
                                         lxb_dom_node_t *root)
{
    for (unsigned merges = 0; merges <= SCRIPT_MUTATION_OVERFLOW_ROOT_LIMIT;
         merges++) {
        for (size_t i = 0; i < journal->overflow_root_count; i++)
            if (js_rt_node_within(root, journal->overflow_roots[i])) return;
        /* Roots the new one contains go. */
        size_t kept = 0;
        for (size_t i = 0; i < journal->overflow_root_count; i++)
            if (!js_rt_node_within(journal->overflow_roots[i], root))
                journal->overflow_roots[kept++] = journal->overflow_roots[i];
        journal->overflow_root_count = (uint8_t) kept;
        if (kept < SCRIPT_MUTATION_OVERFLOW_ROOT_LIMIT) {
            journal->overflow_roots[journal->overflow_root_count++] = root;
            return;
        }
        size_t best = 0, best_depth = 0;
        lxb_dom_node_t *best_ancestor = NULL;
        for (size_t i = 0; i < kept; i++) {
            lxb_dom_node_t *common = journal->overflow_roots[i];
            while (common != NULL && !js_rt_node_within(root, common))
                common = common->parent;
            size_t depth = 0;
            for (lxb_dom_node_t *at = common; at != NULL; at = at->parent)
                depth++;
            if (common != NULL && common->type == LXB_DOM_NODE_TYPE_ELEMENT
                && (best_ancestor == NULL || depth > best_depth)) {
                best = i;
                best_depth = depth;
                best_ancestor = common;
            }
        }
        if (best_ancestor == NULL) break;
        journal->overflow_roots[best] =
            journal->overflow_roots[--journal->overflow_root_count];
        root = best_ancestor;
    }
    journal->overflow_roots_lost = true;
}

/* Where a change the full journal cannot record is contained: the
   subtree of the element's parent (sibling and :has() reach included),
   or for a tree or text change of its parent's parent (the parent's own
   emptiness and position tests too). */
static void bridge_mutation_overflow_root(ScriptMutationJournal *journal,
                                          ScriptMutationKind kind,
                                          lxb_dom_node_t *node)
{
    if (journal->overflow_roots_lost) return;
    lxb_dom_node_t *root = node == NULL ? NULL : node->parent;
    if (root != NULL && (kind == SCRIPT_MUTATION_CHILD_LIST
                         || kind == SCRIPT_MUTATION_HEAD_SCRIPT
                         || kind == SCRIPT_MUTATION_TEXT))
        root = root->parent;
    if (root != NULL && root->type != LXB_DOM_NODE_TYPE_ELEMENT) {
        /* The change is at the top: the document element's subtree. */
        root = NULL;
        for (lxb_dom_node_t *at = node; at != NULL; at = at->parent)
            if (at->type == LXB_DOM_NODE_TYPE_ELEMENT
                && at->parent != NULL
                && at->parent->type == LXB_DOM_NODE_TYPE_DOCUMENT) root = at;
    }
    if (root == NULL || !bridge_node_is_connected(root)) {
        journal->overflow_roots_lost = true;
        return;
    }
    bridge_mutation_overflow_add(journal, root);
}

static size_t mutation_bucket(const lxb_dom_node_t *node)
{
    uintptr_t address = (uintptr_t) node;
    return ((address >> 4) ^ (address >> 12)) % SCRIPT_MUTATION_BUCKETS;
}

/* Retired records lose their node but stay chained. Only a null query
   needs to consider every bucket. Entries are strictly decreasing. */
static size_t mutation_previous(const ScriptMutationJournal *journal,
    const lxb_dom_node_t *node, size_t entry)
{
    if (!node) return entry ? entry - 1u : journal->count;
    return entry ? journal->records[entry - 1u].previous_in_bucket
                 : journal->node_heads[mutation_bucket(node)];
}

/* At write time we want the earliest enclosing insertion. At layout time
   we ask the same question of the final, detached tree, excluding later
   insertions. A move can change the answer, so never cache ancestry. */
uint16_t script_mutation_containing_insert(const ScriptMutationJournal *journal,
    const lxb_dom_node_t *node, size_t end, bool detached_only)
{
    uint16_t first = 0;
    size_t depth = 0;
    for (const lxb_dom_node_t *at = node; at; at = at->parent) {
        if (at->type == LXB_DOM_NODE_TYPE_DOCUMENT)
            return detached_only ? 0 : first;
        if (++depth > 64) return 0;
        if (first == 1) continue;
        uint16_t entry = journal->node_heads[mutation_bucket(at)];
        for (size_t limit = journal->count; entry && entry <= limit; ) {
            limit = entry - 1u;
            const ScriptMutationRecord *insert = &journal->records[entry - 1u];
            /* Retiring a node clears its pointer, not the chain. */
            if (entry <= end && insert->inserted_from_detached
                && insert->node == at && (!first || entry < first))
                first = entry;
            entry = insert->previous_in_bucket;
        }
    }
    return first;
}

static uint16_t bridge_mutation_inside_insert(
    const ScriptMutationJournal *journal, const lxb_dom_node_t *node)
{
    if (!(journal->effects & SCRIPT_MUTATION_EFFECT_INSERTED)) return 0;
    uint16_t first = script_mutation_containing_insert(
        journal, node, journal->count, false);
    if (first)
        SCRIPT_MUTATION_FACT_ACTED(journal, &journal->records[first - 1u],
                                   SCRIPT_MUTATION_EFFECT_INSERTED,
                                   "inside-insert");
    return first;
}

void js_dom_bridge_mutation_journal_append(
    DomBridge *bridge, ScriptMutationKind kind, lxb_dom_node_t *node,
    const char *attribute, size_t attribute_length, uint16_t effects,
    const uint32_t *changed_tokens, size_t changed_token_count,
    bool relational, uint64_t has_entries, uint32_t has_serial)
{
    ScriptMutationJournal *journal = js_rt_bridge_journal(bridge);
    if (journal == NULL) return;
    /* Before the record: a write an overflow leaves without one counts. */
    journal->effects |= effects;
    if (has_serial != 0) {
        if (journal->has_serial == 0) journal->has_serial = has_serial;
        else if (journal->has_serial != has_serial) {
            /* Records already applied used the old build's entries. */
            journal->has_serial_mixed = true;
            journal->reuse_cache = NULL;
        }
    }
    for (size_t reverse = mutation_previous(journal, node, 0); reverse;
         reverse = mutation_previous(journal, node, reverse)) {
        ScriptMutationRecord *record = &journal->records[reverse - 1];
        if (bridge_mutation_record_equal(
                record, kind, node, attribute, attribute_length)) {
            record->keeps_images =
                record->keeps_images
                && (bridge->mutation_hints & BRIDGE_MUTATION_KEEPS_IMAGES);
            record->reuse_applied = false;
            record->focus_edge = false;
            record->touches_controls |=
                (bridge->mutation_hints & BRIDGE_MUTATION_TOUCHES_CONTROLS) != 0;
            record->effects |= effects;
            if (record->inside_insert != 0
                && bridge_mutation_inside_insert(journal, node)
                       != record->inside_insert)
                record->inside_insert = 0;
            record->relational |= relational;
            record->sheet_settled = false;
            record->has_entries |= has_serial == 0 ? UINT64_MAX : has_entries;
            /* Coalescing the node/attribute must retain every dependency
               changed during this turn, not just the first write's tokens. */
            if (changed_tokens == NULL
                || changed_token_count > SCRIPT_MUTATION_TOKEN_LIMIT) {
                record->changed_tokens_exact = false;
            } else if (record->changed_tokens_exact) {
                size_t count = record->changed_token_count;
                const uint32_t *run = journal->tokens
                    + record->changed_token_offset;
                size_t added = 0;
                uint32_t fresh[SCRIPT_MUTATION_TOKEN_LIMIT];
                for (size_t i = 0; i < changed_token_count; i++) {
                    bool present = false;
                    for (size_t at = 0; at < count && !present; at++)
                        present = run[at] == changed_tokens[i];
                    for (size_t at = 0; at < added && !present; at++)
                        present = fresh[at] == changed_tokens[i];
                    if (!present) fresh[added++] = changed_tokens[i];
                }
                if (added != 0) {
                    bool at_end = (size_t) record->changed_token_offset
                        + count == journal->token_count;
                    size_t start = at_end ? record->changed_token_offset
                                          : journal->token_count;
                    if (count + added > SCRIPT_MUTATION_TOKEN_LIMIT
                        || start + count + added
                               > SCRIPT_MUTATION_TOKEN_POOL) {
                        record->changed_tokens_exact = false;
                    } else {
                        /* A run left behind by relocation stays unused
                           until the journal is consumed. */
                        if (!at_end)
                            memmove(journal->tokens + start, run,
                                    count * sizeof(*run));
                        memcpy(journal->tokens + start + count, fresh,
                               added * sizeof(*fresh));
                        record->changed_token_offset = (uint16_t) start;
                        record->changed_token_count =
                            (uint8_t) (count + added);
                        journal->token_count = start + count + added;
                    }
                }
            }
            if (!record->changed_tokens_exact) record->changed_token_count = 0;
            return;
        }
    }
    if (journal->count >= SCRIPT_MUTATION_JOURNAL_LIMIT) {
        journal->overflowed = true;
        bridge_mutation_overflow_root(journal, kind, node);
        /* Records beyond the fixed journal cannot be independently audited,
           so retain the old whole-document fingerprint oracle. */
        journal->conservative_resource_scan = true;
        return;
    }
    uint16_t inside_insert = node == NULL ? 0
        : bridge_mutation_inside_insert(journal, node);
    ScriptMutationRecord *record = &journal->records[journal->count++];
    uint16_t *head = &journal->node_heads[mutation_bucket(node)];
    record->previous_in_bucket = *head;
    *head = (uint16_t) journal->count;
    record->inside_insert = inside_insert;
    record->focus_edge = (bridge->mutation_hints & BRIDGE_MUTATION_FOCUS_EDGE) != 0;
    record->touches_controls =
        (bridge->mutation_hints & BRIDGE_MUTATION_TOUCHES_CONTROLS) != 0;
    record->kind = kind;
    record->node = node;
    record->effects = effects;
    record->relational = relational;
    record->has_entries = has_serial == 0 ? UINT64_MAX : has_entries;
    record->inserted_from_detached = false;
    record->sheet_settled = false;
    record->scope = NULL;
    record->removed_last = false;
    record->reuse_seen = false;
    record->reuse_applied = false;
    record->keeps_images =
        (bridge->mutation_hints & BRIDGE_MUTATION_KEEPS_IMAGES) != 0;
    size_t copy_length = attribute == NULL ? 0 : attribute_length;
    if (copy_length >= sizeof(record->attribute)) {
        copy_length = sizeof(record->attribute) - 1;
    }
    for (size_t i = 0; i < copy_length; i++) {
        record->attribute[i] = (char) tolower(
            (unsigned char) attribute[i]);
    }
    record->attribute[copy_length] = '\0';
    record->changed_tokens_exact = changed_tokens != NULL
        && changed_token_count <= SCRIPT_MUTATION_TOKEN_LIMIT
        && journal->token_count + changed_token_count
               <= SCRIPT_MUTATION_TOKEN_POOL;
    record->changed_token_count = 0;
    record->changed_token_offset = (uint16_t) journal->token_count;
    if (record->changed_tokens_exact) {
        record->changed_token_count = (uint8_t) changed_token_count;
        memcpy(journal->tokens + journal->token_count, changed_tokens,
               changed_token_count * sizeof(*changed_tokens));
        journal->token_count += changed_token_count;
    }
}

/* Whether a mutation can change which form owns a control, or whether an
   element is a listed control at all (form.elements): tree changes, and the
   id, form and type attributes; an unnamed or internal (custom-element
   state) attribute stays conservative. Class, style and the rest cannot. */
static bool bridge_mutation_moves_form_controls(ScriptMutationKind kind,
                                                const char *attribute,
                                                size_t length)
{
    if (kind == SCRIPT_MUTATION_INLINE_STYLE
        || kind == SCRIPT_MUTATION_CANVAS) return false;
    if (kind != SCRIPT_MUTATION_ATTRIBUTE || attribute == NULL) return true;
    /* name: form.elements and the form's named properties are cached
       per structural version. */
    return (length == 2 && strncasecmp(attribute, "id", 2) == 0)
        || (length == 4 && (strncasecmp(attribute, "form", 4) == 0
                            || strncasecmp(attribute, "name", 4) == 0
                            || strncasecmp(attribute, "type", 4) == 0))
        || (length > 14 && strncasecmp(attribute, "data-tilefinch", 14) == 0);
}

/* Whether a tree or text change brings, takes or fills a form control, so
   that a form-state selector can change its answer elsewhere. Asked while a
   removed node is still in the page and once a moved one has arrived; the
   writers that replace an element's children ask about the old ones
   themselves, before those go. */
static bool bridge_mutation_touches_controls(ScriptMutationKind kind,
                                             const lxb_dom_node_t *node)
{
    if (kind == SCRIPT_MUTATION_ATTRIBUTE
        || kind == SCRIPT_MUTATION_INLINE_STYLE
        || kind == SCRIPT_MUTATION_CANVAS) return false;
    if (node == NULL) return true;
    /* Text is the value of a <textarea>, and may be an <option>'s. */
    for (const lxb_dom_node_t *at = node; at != NULL; at = at->parent)
        if (at->local_name == LXB_TAG_TEXTAREA
            || at->local_name == LXB_TAG_OPTION) return true;
    if (kind == SCRIPT_MUTATION_TEXT) return false;
    /* New markup was just parsed node by node; a tree that only moves is
       not worth an unbounded walk. */
    bool markup = kind == SCRIPT_MUTATION_INNER_HTML;
    return style_tree_holds_controls(node, markup, markup ? UINT_MAX : 512u);
}

static void bridge_mutated_summarized(
    DomBridge *bridge, ScriptMutationKind kind, lxb_dom_node_t *node,
    const char *attribute, size_t attribute_length,
    bool relational_selector_sensitive, const uint32_t *changed_tokens,
    size_t changed_token_count, uint64_t has_entries, uint32_t has_serial);

static void bridge_mutated_with_relational(
    DomBridge *bridge, ScriptMutationKind kind, lxb_dom_node_t *node,
    const char *attribute, size_t attribute_length,
    bool relational_selector_sensitive, const uint32_t *changed_tokens,
    size_t changed_token_count)
{
    bridge_mutated_summarized(bridge, kind, node, attribute,
                              attribute_length, relational_selector_sensitive,
                              changed_tokens, changed_token_count,
                              UINT64_MAX, 0);
}

/* has_entries/has_serial: the :has() entries a tree or text change can
   move (stylesheet_tree_change_has_entries), kept on its record. */
static void bridge_mutated_summarized(
    DomBridge *bridge, ScriptMutationKind kind, lxb_dom_node_t *node,
    const char *attribute, size_t attribute_length,
    bool relational_selector_sensitive, const uint32_t *changed_tokens,
    size_t changed_token_count, uint64_t has_entries, uint32_t has_serial)
{
    if (bridge == NULL) return;
    if (kind == SCRIPT_MUTATION_TEXT || kind == SCRIPT_MUTATION_INNER_HTML)
        document_cssom_sheet_reset(node);
    /* A link's new address is a new sheet. */
    if (kind == SCRIPT_MUTATION_ATTRIBUTE && node != NULL
        && node->local_name == LXB_TAG_LINK
        && bridge_mutation_name_equal(attribute, attribute_length, "href"))
        (void) document_cssom_sheet_set_disabled(bridge->document, node,
                                                 false, false, NULL);
    /* Every script mutation, connected or not, invalidates DOM-derived
       caches kept in the realm (attribute lists). */
    bridge->dom_version++;
    if (kind == SCRIPT_MUTATION_ATTRIBUTE && node != NULL
        && node->local_name == LXB_TAG_IFRAME && attribute != NULL
        && bridge->frame_source_changed != NULL
        /* src says nothing while srcdoc is there. */
        && ((attribute_length == 3 && !strncasecmp(attribute, "src", 3)
                && !lxb_dom_element_has_attribute(
                       lxb_dom_interface_element(node),
                       (const lxb_char_t *) "srcdoc", 6))
            || (attribute_length == 6 && !strncasecmp(attribute, "srcdoc", 6)))) {
        long handle = (long) js_rt_bridge_find_node_handle(bridge, node);
        if (handle > 0)
            bridge->frame_source_changed(bridge->post_message_opaque,
                                         bridge->host, handle);
    }
    if (bridge_mutation_moves_form_controls(kind, attribute,
                                            attribute_length))
        bridge->dom_structure_version++;
    if (kind != SCRIPT_MUTATION_ATTRIBUTE
        && kind != SCRIPT_MUTATION_INLINE_STYLE
        && kind != SCRIPT_MUTATION_CANVAS)
        bridge->tree_version++;
    /* Mutating a detached construction tree cannot affect layout or the
       connected resource graph. Its eventual insertion is represented by
       one child-list record over the complete subtree. Besides avoiding
       wasted work, this keeps a framework assembling one card from
       overflowing the PSP's fixed mutation journal before it is appended. */
    if (node != NULL && !bridge_node_is_connected(node)) {
        bridge->mutation_hints = 0;
        return;
    }
    /* A declaration miss is valid only for the DOM generation that was
       scanned. Author mutation may hydrate metadata or a playable element,
       or remove the declarations (the kept one then stays the answer);
       native card insertion does not pass through this bridge and therefore
       keeps its already-bound selection. */
    media_declared_video_cache_invalidate(bridge->document);
    document_note_connected_mutation(bridge->document);
    if (bridge_mutation_touches_controls(kind, node))
        bridge->mutation_hints |= BRIDGE_MUTATION_TOUCHES_CONTROLS;
    /* The publication journal may already be full. Invalidate the parser's
       separate scratch styles at the write, not by replaying that journal.
       Bound the extra work if the script stops reading geometry. */
    if (bridge->parser_styles != NULL) {
        if (++bridge->parser_style_changes > 8
            || js_rt_bridge_shadow_roots_render(bridge)
            || bridge->stylesheet == NULL
            || bridge->host->geometry_sheet_generation
                != bridge->stylesheet->build_generation) {
            script_runtime_end_parser_layouts(bridge->host);
        } else if (kind == SCRIPT_MUTATION_ATTRIBUTE && changed_tokens != NULL
                   && attribute != NULL && attribute_length == 5
                   && !strncasecmp(attribute, "class", 5)) {
            layout_reuse_cache_invalidate_attribute(
                bridge->parser_styles, node, changed_tokens, changed_token_count,
                false, relational_selector_sensitive);
        } else if (kind == SCRIPT_MUTATION_INLINE_STYLE) {
            layout_reuse_cache_invalidate_inline_style(bridge->parser_styles,
                node, NULL, relational_selector_sensitive);
        } else {
            script_runtime_end_parser_layouts(bridge->host);
        }
    }
    const uint16_t effects =
        script_mutation_effects(kind, attribute, attribute_length);
    js_rt_bridge_computed_style_note_mutation(
        bridge, kind, effects, node, attribute, attribute_length,
        relational_selector_sensitive, changed_tokens, changed_token_count);
    /* Attribute and tree mutations can change which connected <base href> is
       first. Invalidating conservatively keeps the mutation fast and avoids a
       second subtree walk on the PSP hot path. */
    bridge->document_base_dirty = true;
    /* A script-inserted <meta http-equiv="Content-Security-Policy"> in the
       head applies from its insertion (a no-op unless a <meta> was
       inserted since the document's last scan). */
    if (kind != SCRIPT_MUTATION_ATTRIBUTE
        && kind != SCRIPT_MUTATION_INLINE_STYLE
        && kind != SCRIPT_MUTATION_CANVAS
        && kind != SCRIPT_MUTATION_TEXT)
        (void) document_apply_meta_csp(bridge->document, false);
    if (bridge->result != NULL) {
        bridge->result->dom_mutations++;
        bridge->result->relayout_required = true;
    }
    /* An attribute, inline-style or canvas change leaves every document
       statistic but the attribute totals intact, so it need not cost a
       whole-document refresh. While the parser is still inserting nodes,
       though, that refresh is also what brings the parser's growth into the
       statistics the streaming checkpoints compare, so keep it until the
       tree is complete. */
    bool attribute_only = kind == SCRIPT_MUTATION_ATTRIBUTE
        || kind == SCRIPT_MUTATION_INLINE_STYLE
        || kind == SCRIPT_MUTATION_CANVAS;
    bool text_stats_handled = kind == SCRIPT_MUTATION_TEXT
        && (bridge->mutation_hints & BRIDGE_MUTATION_TEXT_STATS_HANDLED) != 0;
    if (attribute_only)
        document_note_attribute_mutation(
            bridge->document, attribute, attribute_length);
    if ((!attribute_only && !text_stats_handled) || bridge->document == NULL
        || bridge->document->html == NULL
        || bridge->document->html->ready_state
               != LXB_HTML_DOCUMENT_READY_STATE_COMPLETE)
        bridge->stats_mutations++;
    if (bridge->relayout_dirty != NULL) *bridge->relayout_dirty = true;

    if (kind == SCRIPT_MUTATION_INLINE_STYLE)
        bridge->mutation_hints = !bridge_mutation_style_property_reaches_images(
            attribute, attribute_length) ? BRIDGE_MUTATION_KEEPS_IMAGES : 0;
    bool keeps_images = (bridge->mutation_hints & BRIDGE_MUTATION_KEEPS_IMAGES) != 0;
    js_dom_bridge_mutation_journal_append(
        bridge, kind, node, attribute, attribute_length, effects,
        changed_tokens, changed_token_count, relational_selector_sensitive,
        has_entries, has_serial);
    bridge->mutation_hints = 0;

    bool resource_rebuild = false;
    /* resource_rebuild's causes: a stylesheet source and/or an image. */
    bool stylesheet_cause = false;
    bool image_rebuild = false;
    bool image_resource_scan = false;
    bool image_resource_refresh = false;
    bool conservative_scan = false;
    /* A connected <meta http-equiv=refresh> may have arrived (or a subtree
       too large to inspect did). */
    bool refresh_meta = false;
    switch (kind) {
    case SCRIPT_MUTATION_TEXT:
        if (node == NULL) conservative_scan = true;
        else resource_rebuild = bridge_mutation_inside_style(node);
        stylesheet_cause = resource_rebuild;
        break;
    case SCRIPT_MUTATION_INLINE_STYLE:
        /* The prior declaration may have owned an image even when the new
           one does not. Keep only image-bearing properties destructive;
           ordinary geometry/color declarations are layout-only. */
        resource_rebuild = bridge_mutation_style_property_is_resource(
            attribute, attribute_length);
        image_rebuild = resource_rebuild;
        /* A custom property never changes the stylesheet: at most it lets
           a var() image declaration resolve to a new URL. Discover that
           additively, and only when such a declaration can exist (the
           sheet uses var() in one, or this element's own inline style may);
           a no-longer-used image stays owned until teardown. */
        if (resource_rebuild && attribute != NULL && attribute_length >= 2u
            && attribute[0] == '-' && attribute[1] == '-') {
            resource_rebuild = false;
            image_resource_scan =
                stylesheet_image_may_use_custom_property(
                    bridge->stylesheet, attribute, attribute_length)
                || bridge_mutation_inline_style_has_resource(node);
            break;
        }
        /* Visibility changes can expose a background URL which the initial
           image walk correctly skipped under display:none/hidden.  Re-scan
           only when this element's final inline declaration actually owns a
           resource, keeping ordinary animation/style churn off the resource
           path while ensuring a script-revealed hero is discovered. */
        image_resource_scan = !resource_rebuild
            && bridge_mutation_inline_style_has_resource(node)
            && (bridge_mutation_name_equal(
                    attribute, attribute_length, "display")
                || bridge_mutation_name_equal(
                    attribute, attribute_length, "visibility")
                || bridge_mutation_name_equal(
                    attribute, attribute_length, "opacity"));
        break;
    case SCRIPT_MUTATION_ATTRIBUTE:
    {
        BridgeMutationResourceFlags flags =
            bridge_mutation_resource_attribute(
                node, attribute, attribute_length);
        /* Setting content or http-equiv on a connected meta processes it
           again, as browsers do for an element already in the document. */
        refresh_meta = node != NULL && node->local_name == LXB_TAG_META
            && node->ns == LXB_NS_HTML
            && (bridge_mutation_name_equal(
                    attribute, attribute_length, "content")
                || bridge_mutation_name_equal(
                    attribute, attribute_length, "http-equiv"));
        /* A style attribute is an inline declaration block, not a sheet:
           a URL (or var() that may resolve to one) in the new value needs
           additive image discovery, never a stylesheet rebuild. */
        if (node != NULL && node->local_name == LXB_TAG_LINK
            && node->ns == LXB_NS_HTML
            && (bridge_mutation_name_equal(attribute, attribute_length, "href")
                || bridge_mutation_name_equal(attribute, attribute_length,
                                              "rel")
                || bridge_mutation_name_equal(attribute, attribute_length,
                                              "as")))
            js_rt_queue_link_event(bridge, node);
        bool style_attribute =
            effects == SCRIPT_MUTATION_EFFECT_STYLE_ATTRIBUTE
            && !bridge_mutation_node_name_is(node, "style");
        if (style_attribute)
            image_resource_scan =
                bridge_mutation_inline_style_has_resource(node);
        resource_rebuild = bridge_mutation_node_name_is(node, "style")
            || (flags & BRIDGE_MUTATION_RESOURCE_STYLESHEET) != 0;
        stylesheet_cause = resource_rebuild;
        if ((flags & BRIDGE_MUTATION_RESOURCE_IMAGE) != 0) {
            /* An icon swap (<use href> inside an inline <svg>) changes only
               that SVG's raster, which the refresh lane re-resolves from its
               root, sprite fetch included; outside an <svg> a <use> renders
               nothing. Neither needs the sheet or other images rebuilt. */
            if (bridge_mutation_node_name_is(node, "img")
                || bridge_mutation_node_name_is(node, "use")) {
                image_resource_refresh = true;
            } else {
                resource_rebuild = true;
                image_rebuild = true;
            }
        }
        break;
    }
    case SCRIPT_MUTATION_INNER_HTML:
    {
        BridgeMutationResourceFlags subtree =
            bridge_mutation_resource_subtree(bridge->document, node);
        resource_rebuild = node != NULL
            && (bridge_mutation_inside_style(node)
                || (subtree & (BRIDGE_MUTATION_RESOURCE_IMAGE
                               | BRIDGE_MUTATION_RESOURCE_STYLESHEET)) != 0);
        if ((subtree & BRIDGE_MUTATION_RESOURCE_OTHER_LINK) != 0)
            bridge_queue_link_events(bridge, node);
        image_rebuild = node != NULL
            && (subtree & BRIDGE_MUTATION_RESOURCE_IMAGE) != 0;
        stylesheet_cause = node != NULL
            && (bridge_mutation_inside_style(node)
                || (subtree & BRIDGE_MUTATION_RESOURCE_STYLESHEET) != 0);
        /* innerHTML may have removed the last resource, which cannot be
           inferred by walking only the replacement subtree. */
        conservative_scan = !resource_rebuild
            || (subtree & BRIDGE_MUTATION_RESOURCE_BOUNDED_OUT) != 0;
        refresh_meta = (subtree & (BRIDGE_MUTATION_RESOURCE_REFRESH_META
                                   | BRIDGE_MUTATION_RESOURCE_BOUNDED_OUT))
            != 0;
        break;
    }
    case SCRIPT_MUTATION_CHILD_LIST:
    case SCRIPT_MUTATION_HEAD_SCRIPT:
    {
        BridgeMutationResourceFlags subtree =
            bridge_mutation_resource_subtree(bridge->document, node);
        bool connected = node != NULL && bridge_node_is_connected(node);
        if (!connected) {
            /* A removal can invalidate retained decoded surfaces and source
               order, so it remains destructive when resources are present. */
            resource_rebuild =
                (subtree & (BRIDGE_MUTATION_RESOURCE_IMAGE
                            | BRIDGE_MUTATION_RESOURCE_STYLESHEET)) != 0;
            image_rebuild = (subtree & BRIDGE_MUTATION_RESOURCE_IMAGE) != 0;
            stylesheet_cause =
                (subtree & BRIDGE_MUTATION_RESOURCE_STYLESHEET) != 0;
        } else {
            if ((subtree & BRIDGE_MUTATION_RESOURCE_OTHER_LINK) != 0)
                bridge_queue_link_events(bridge, node);
            /* A child inserted into or removed from a <style> (a removal is
               journaled while still connected) changes that sheet's text,
               whatever the child's own subtree holds. */
            resource_rebuild =
                (subtree & BRIDGE_MUTATION_RESOURCE_STYLESHEET) != 0
                || bridge_mutation_inside_style(node->parent);
            stylesheet_cause = resource_rebuild;
            image_resource_scan =
                (subtree & (BRIDGE_MUTATION_RESOURCE_IMAGE
                            | BRIDGE_MUTATION_RESOURCE_NESTED_SVG)) != 0;
        }
        conservative_scan =
            (subtree & BRIDGE_MUTATION_RESOURCE_BOUNDED_OUT) != 0;
        refresh_meta = connected
            && (subtree & (BRIDGE_MUTATION_RESOURCE_REFRESH_META
                           | BRIDGE_MUTATION_RESOURCE_BOUNDED_OUT)) != 0;
        break;
    }
    case SCRIPT_MUTATION_CANVAS:
        /* The resource already exists by the time this record is emitted.
           Creation/resizing still takes the ordinary fast-layout path;
           same-geometry publication is eligible for paint-only damage. */
        break;
    case SCRIPT_MUTATION_UNKNOWN:
    default:
        conservative_scan = true;
        break;
    }
    /* A class/id change whose tokens no rule able to affect display,
       visibility or an image depends on cannot reveal or hide an image.
       With inline SVG rasters present it must also leave what those SVGs
       resolve alone: a change inside one always refreshes it, one above
       one only when a colour, font-size, size, presentation or
       custom-property rule depends on its tokens (checked last, after the
       bounded subtree walk has found an SVG to refresh). */
    bool svg_rasters = node != NULL
        && bridge_mutation_has_inline_svg_rasters(bridge);
    bool identity_bounded = kind == SCRIPT_MUTATION_ATTRIBUTE
        && changed_tokens != NULL && bridge->stylesheet != NULL
        && (bridge_mutation_name_equal(attribute, attribute_length, "class")
            || bridge_mutation_name_equal(attribute, attribute_length, "id"))
        && !stylesheet_tokens_may_affect_discovery(
               bridge->stylesheet, changed_tokens, changed_token_count)
        && !(svg_rasters
             && (bridge_mutation_inside_svg(node)
                 || (bridge_mutation_subtree_contains_image(bridge, node)
                     && stylesheet_tokens_may_affect_svg_raster(
                            bridge->stylesheet, changed_tokens,
                            changed_token_count))));
    bool descendant_image_sensitive =
        node != NULL && !identity_bounded
        && (bridge_mutation_inside_svg(node)
            || (!keeps_images
                && (kind == SCRIPT_MUTATION_ATTRIBUTE
                    || kind == SCRIPT_MUTATION_INLINE_STYLE)
                && (bridge_mutation_name_equal(
                        attribute, attribute_length, "class")
                    || bridge_mutation_name_equal(
                        attribute, attribute_length, "id")
                    || bridge_mutation_name_equal(
                        attribute, attribute_length, "style")
                    || (kind == SCRIPT_MUTATION_ATTRIBUTE
                        && bridge_mutation_name_equal(
                               attribute, attribute_length, "color"))
                    || bridge_mutation_name_equal(
                        attribute, attribute_length, "hidden")
                    || (kind == SCRIPT_MUTATION_INLINE_STYLE
                        && (bridge_mutation_name_equal(attribute, attribute_length, "display")
                            || bridge_mutation_name_equal(attribute, attribute_length, "visibility")
                            || bridge_mutation_name_equal(attribute, attribute_length, "opacity")
                            || (svg_rasters
                                && bridge_mutation_style_property_affects_svg_raster(
                                       attribute, attribute_length)))))
               && bridge_mutation_subtree_contains_image(bridge, node)));
    if (refresh_meta) bridge->refresh_meta_mutated = true;
    /* identity_bounded and keeps_images rule the change out, and so does an
       attribute no selector tests that has no presentational effect. */
    bool image_reveal_possible = node != NULL && !identity_bounded
        && !keeps_images && kind != SCRIPT_MUTATION_TEXT
        && kind != SCRIPT_MUTATION_CANVAS && kind != SCRIPT_MUTATION_HEAD_SCRIPT
        && (kind != SCRIPT_MUTATION_ATTRIBUTE || attribute == NULL
            || bridge->stylesheet == NULL
            || bridge_mutation_name_equal(attribute, attribute_length, "class")
            || bridge_mutation_name_equal(attribute, attribute_length, "id")
            || bridge_mutation_name_equal(attribute, attribute_length, "style")
            || bridge_mutation_name_equal(attribute, attribute_length, "hidden")
            || bridge_mutation_name_equal(attribute, attribute_length, "width")
            || bridge_mutation_name_equal(attribute, attribute_length, "height")
            || bridge_mutation_name_equal(attribute, attribute_length, "open")
            || stylesheet_selectors_reference_attribute_prefix(
                   bridge->stylesheet, attribute, attribute_length));
    bool focus_marker = effects == SCRIPT_MUTATION_EFFECT_FOCUS_MARKER;
    /* NULL when the journal was refused: the change goes unrecorded
       (mutations_unrecorded), which its consumer reads as everything. */
    ScriptMutationJournal *journal = bridge->mutations;
    if (journal != NULL) {
        journal->image_reveal_possible |= image_reveal_possible;
        journal->resource_rebuild_required |= resource_rebuild;
        journal->image_rebuild_required |= resource_rebuild && image_rebuild;
        journal->stylesheet_rebuild_required |=
            resource_rebuild && stylesheet_cause;
        journal->image_resource_scan_required |= image_resource_scan;
        journal->image_resource_refresh_required |=
            image_resource_refresh || descendant_image_sensitive;
        journal->conservative_resource_scan |= conservative_scan;
        /* Focus has a dedicated ancestor-aware invalidator. Keep this
           aggregate for unrelated records in the same author turn. */
        if (!focus_marker)
            journal->relational_selector_sensitive |=
                relational_selector_sensitive;
    }
    if ((resource_rebuild || image_resource_scan || image_resource_refresh
         || conservative_scan)
        && tilefinch_trace_mutation_policy()) {
        size_t name_length = 0;
        const char *name = document_element_name(node, &name_length);
        fprintf(stderr,
                "tilefinch: mutation-policy resource kind=%d class=%s "
                "node=%.*s "
                "attribute=%.*s rebuild=%d image-scan=%d "
                "image-refresh=%d conservative=%d\n",
                (int) kind,
                resource_rebuild ? "rebuild"
                : (image_resource_scan ? "image-add" : "image-refresh"),
                (int) name_length, name == NULL ? "" : name,
                (int) attribute_length,
                attribute == NULL ? "" : attribute,
                resource_rebuild, image_resource_scan,
                image_resource_refresh, conservative_scan);
    }
}

void js_rt_bridge_note_canvas_mutation(DomBridge *bridge,
                                       lxb_dom_node_t *node,
                                       bool paint_only)
{
    static const char paint[] = "paint";
    static const char structure[] = "surface";
    if (paint_only) {
        /* Replacing pixels in an already-sized canvas changes neither the
           connected DOM nor document-derived title/body/statistics. Publish
           bounded paint damage without making js_rt_runtime_refresh() walk
           and re-summarize the complete document on every animation frame. */
        if (bridge == NULL || node == NULL
            || !bridge_node_is_connected(node)) return;
        if (bridge->result != NULL) bridge->result->relayout_required = true;
        if (bridge->relayout_dirty != NULL) *bridge->relayout_dirty = true;
        js_dom_bridge_mutation_journal_append(
            bridge, SCRIPT_MUTATION_CANVAS, node,
            paint, sizeof(paint) - 1u, SCRIPT_MUTATION_EFFECT_CANVAS,
            NULL, 0, false, UINT64_MAX, 0);
        return;
    }
    bridge_mutated_with_relational(
        bridge, SCRIPT_MUTATION_CANVAS, node,
        structure, sizeof(structure) - 1u,
        false, NULL, 0);
}

static void bridge_mutated(DomBridge *bridge, ScriptMutationKind kind,
                           lxb_dom_node_t *node,
                           const char *attribute,
                           size_t attribute_length)
{
    /* Callers without exact pre-mutation state remain conservative. A child
       inserted (after the fact) or about to be removed, and a text node's
       data, are classified against the sheet's :has() rules instead; a
       text write that replaced an element's children cannot be. */
    bool relational = true;
    uint64_t has_entries = UINT64_MAX;
    uint32_t has_serial = 0;
    if (bridge != NULL && node != NULL && node->parent != NULL
        && (kind == SCRIPT_MUTATION_CHILD_LIST
            || kind == SCRIPT_MUTATION_HEAD_SCRIPT
            || (kind == SCRIPT_MUTATION_TEXT
                && node->type != LXB_DOM_NODE_TYPE_ELEMENT)))
        relational = stylesheet_tree_change_has_entries(
            bridge->stylesheet, node, node->parent, &has_entries,
            &has_serial);
    bridge_mutated_summarized(
        bridge, kind, node, attribute, attribute_length, relational, NULL, 0,
        has_entries, has_serial);
}

void script_runtime_note_pointer_marker(ScriptRuntime *runtime,
                                        lxb_dom_node_t *node,
                                        const char *marker)
{
    DomBridge *bridge = &runtime->bridge;
    size_t length = strlen(marker);
    bridge_mutated_with_relational(
        bridge, SCRIPT_MUTATION_ATTRIBUTE, node, marker, length,
        stylesheet_attribute_change_may_affect_has(
            bridge->stylesheet, marker, length, NULL, 0, "", 0),
        NULL, 0);
    if (bridge->mutations != NULL)
        bridge->mutations->image_reveal_possible = true;
}

JS_RT_GUARDED_NATIVE(, js_dom_assign_slot)(JSContext *context,
                           JSValueConst this_value,
                           int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 1
        || (unsigned) (argc - 1) > DOCUMENT_MANUAL_SLOT_LIST_LIMIT) return JS_FALSE;
    lxb_dom_node_t *slot = js_rt_bridge_node_arg(context, bridge, argv[0]);
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (slot == NULL) return JS_FALSE;
    lxb_dom_node_t **nodes = js_malloc(context,
                                       (size_t) argc * sizeof(*nodes));
    if (nodes == NULL) return JS_EXCEPTION;
    size_t count = 0;
    for (int i = 1; i < argc; i++) {
        lxb_dom_node_t *node = js_rt_bridge_node_arg(context, bridge, argv[i]);
        if (JS_HasException(context)) {
            js_free(context, nodes);
            return JS_EXCEPTION;
        }
        if (node == NULL || (node->type != LXB_DOM_NODE_TYPE_ELEMENT
                             && node->type != LXB_DOM_NODE_TYPE_TEXT)) {
            js_free(context, nodes);
            return JS_FALSE;
        }
        /* Another document's node can never be slotted here; assign()
           ignores it rather than failing. */
        if (node->owner_document == slot->owner_document) nodes[count++] = node;
    }
    bool assigned = document_shadow_assign_manually(
        bridge->document, slot, nodes, count);
    js_free(context, nodes);
    if (!assigned) return JS_FALSE;
    /* Assignment may remove a node from another slot, including one in a
       different shadow tree. No single host bounds the invalidation. The
       host's own record lets a newly slotted light image be discovered. */
    document_style_changed();
    bridge_mutated(bridge, SCRIPT_MUTATION_CHILD_LIST, NULL, NULL, 0);
    lxb_dom_node_t *carrier = document_shadow_carrier_containing(slot);
    if (carrier != NULL && carrier->parent != NULL)
        bridge_mutated(bridge, SCRIPT_MUTATION_CHILD_LIST, carrier->parent, NULL, 0);
    return JS_TRUE;
}

/* The pointer is over the original, not over its copy. What is marked is one
   chain from the root down. */
static void bridge_drop_cloned_pointer_markers(lxb_dom_node_t *clone)
{
    static const char *const markers[] = {
        STYLE_HOVER_MARKER, STYLE_ACTIVE_MARKER
    };
    for (size_t i = 0; i < 2u; i++) {
        const lxb_char_t *name = (const lxb_char_t *) markers[i];
        size_t length = strlen(markers[i]);
        for (lxb_dom_node_t *at = clone; at != NULL;) {
            if (at->type != LXB_DOM_NODE_TYPE_ELEMENT
                || !lxb_dom_element_has_attribute(
                       lxb_dom_interface_element(at), name, length)) {
                at = at == clone ? NULL : at->next;
                continue;
            }
            (void) lxb_dom_element_remove_attribute(
                lxb_dom_interface_element(at), name, length);
            at = at->first_child;
        }
    }
}

static bool bridge_clear_cloned_node_user_walk(
    lxb_dom_node_t *clone, size_t ownership_depth, size_t *visited)
{
    if (clone == NULL || visited == NULL || ownership_depth >= 8) return false;
    DomDocumentOrderTraversal traversal = {
        .next = clone, .boundary = clone
    };
    for (lxb_dom_node_t *at = dom_document_order_next(&traversal);
         at != NULL; at = dom_document_order_next(&traversal)) {
        if ((*visited)++ >= DOM_TRAVERSAL_VISIT_LIMIT) return false;
        at->user = NULL;
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT
            && at->ns == LXB_NS_HTML) {
            size_t name_length = 0;
            const char *name = document_element_name(at, &name_length);
            if (name != NULL && name_length == 8
                && strncasecmp(name, "template", 8) == 0) {
                lxb_html_template_element_t *element =
                    lxb_html_interface_template(at);
                lxb_dom_node_t *content = element->content == NULL ? NULL
                    : lxb_dom_interface_node(element->content);
                if (content != NULL
                    && !bridge_clear_cloned_node_user_walk(
                           content, ownership_depth + 1, visited)) {
                    return false;
                }
            }
        }
    }
    return traversal.next == NULL;
}

static bool bridge_clear_cloned_node_user(lxb_dom_node_t *clone, bool deep)
{
    if (clone == NULL) return false;
    if (!deep) {
        clone->user = NULL;
        return true;
    }
    size_t visited = 0;
    return bridge_clear_cloned_node_user_walk(clone, 0, &visited);
}

/* Lexbor's clone keeps an element's tag id and prefix but not its qualified
   name, so a clone of an element whose name has case or a prefix (SVG's
   linearGradient, createElementNS's Foo or p:Foo) would report the
   lower-cased tag. The clone is in the same document, so the interned name
   carries over as is. The trees match node for node. */
static void bridge_clone_qualified_names(lxb_dom_node_t *source,
                                         lxb_dom_node_t *clone, bool deep)
{
    DomDocumentOrderTraversal from = { .next = source, .boundary = source },
        to = { .next = clone, .boundary = clone };
    size_t visited = 0;
    for (lxb_dom_node_t *at = dom_document_order_next(&from),
             *copy = dom_document_order_next(&to);
         at != NULL && copy != NULL && visited++ < DOM_TRAVERSAL_VISIT_LIMIT;
         at = deep ? dom_document_order_next(&from) : NULL,
             copy = deep ? dom_document_order_next(&to) : NULL) {
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT
            && copy->type == LXB_DOM_NODE_TYPE_ELEMENT
            && at->owner_document == copy->owner_document)
            lxb_dom_interface_element(copy)->qualified_name =
                lxb_dom_interface_element(at)->qualified_name;
    }
}

/* A clone starts with no shadow root, but Lexbor copied each host's carrier as a
   child, marker included. These go last: the passes that pair the clone with its
   source need the two trees to match. */
static void bridge_drop_cloned_carriers(DomBridge *bridge, lxb_dom_node_t *clone)
{
    if (!document_shadow_trees_present()) return;
    lxb_dom_node_t *at = clone->first_child;
    while (at != NULL) {
        bool carrier = bridge_node_is_carrier(at);
        lxb_dom_node_t *next = carrier ? NULL : at->first_child;
        for (lxb_dom_node_t *up = at; next == NULL && up != clone;
             up = up->parent) next = up->next;
        if (carrier) {
            lxb_dom_node_remove(at);
            (void) js_dom_bridge_discard_unretained_detached_subtree(bridge, at);
        }
        at = next;
    }
}

JSValue js_dom_clone(JSContext *context, JSValueConst this_value,
                     int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    bool deep = argc > 1 && JS_ToBool(context, argv[1]) > 0;
    if (node != NULL) js_dom_bridge_reclaim_detached(bridge, node);
    if (deep && node != NULL) {
        lxb_dom_node_t *at = node;
        size_t depth = 0, visited = 0;
        for (;;) {
            if (visited++ >= DOM_TRAVERSAL_VISIT_LIMIT) {
                return JS_ThrowInternalError(
                    context, "DOM clone exceeds the bounded node limit");
            }
            if (at->first_child != NULL) {
                if (depth >= DOM_ROOT_NODE_ANCESTOR_LIMIT) {
                    return JS_ThrowInternalError(
                        context, "DOM clone exceeds the bounded depth limit");
                }
                at = at->first_child;
                depth++;
                continue;
            }
            while (at != node && at->next == NULL) {
                at = at->parent;
                if (depth != 0) depth--;
            }
            if (at == node) break;
            at = at->next;
        }
    }
    document_style_quiet_begin();
    lxb_dom_node_t *clone = node == NULL ? NULL
                                         : lxb_dom_node_clone(node, deep);
    if (clone != NULL
        && (!bridge_clear_cloned_node_user(clone, deep)
            || !document_nonce_clone_subtree(node, clone, deep)
            || !script_element_states_clone_subtree(
                   bridge, node, clone, deep))) {
        lxb_dom_node_destroy_deep(clone);
        clone = NULL;
    }
    if (clone != NULL) bridge_clone_qualified_names(node, clone, deep);
    bridge_drop_cloned_pointer_markers(clone);
    if (clone != NULL && deep) bridge_drop_cloned_carriers(bridge, clone);
    document_style_quiet_end();
    return bridge_node_handle_value(context, bridge, clone);
}

/* Engine markers (data-tilefinch-*) hold browser state that native layout,
   style and the controller read: option selectedness, focus, indeterminate,
   modal, popover and media state. Page script never sees them in the
   attribute list or in serialized markup. The shadow-root name is not one:
   a real carrier is skipped whole and a page's own copy is page markup. */
static bool bridge_attr_is_engine_marker(lxb_dom_attr_t *attr)
{
    static const char prefix[] = "data-tilefinch-",
        carrier[] = "data-tilefinch-shadow-root";
    /* Lexbor's built-in names (class, id, href...) are never markers: only
       names it interned at parse time can be. */
    if (attr->node.local_name < LXB_DOM_ATTR__LAST_ENTRY) return false;
    size_t length = 0;
    const lxb_char_t *name = lxb_dom_attr_qualified_name(attr, &length);
    return name != NULL && length >= sizeof(prefix) - 1u
        && memcmp(name, prefix, sizeof(prefix) - 1u) == 0
        && !(length == sizeof(carrier) - 1u
             && memcmp(name, carrier, length) == 0);
}

/* Only a page's own loop makes more. */
enum { SCRIPT_ATTRIBUTE_LIST_LIMIT = 4096 };

JSValue js_dom_attributes(JSContext *context,
                          JSValueConst this_value,
                          int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    /* The names alone, or {name, value} objects. */
    bool names_only = argc > 1 && JS_ToBool(context, argv[1]) > 0;
    JSValue array = JS_NewArray(context);
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || JS_IsException(array)) return array;
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    uint32_t index = 0;
    for (lxb_dom_attr_t *attr = element->first_attr; attr != NULL
         && index < SCRIPT_ATTRIBUTE_LIST_LIMIT; attr = attr->next) {
        if (bridge_attr_is_engine_marker(attr)) continue;
        size_t name_length = 0, value_length = 0;
        const lxb_char_t *name = lxb_dom_attr_qualified_name(attr,
                                                            &name_length);
        /* An atom's string: every element's "class" is the same one. */
        JSAtom atom = JS_NewAtomLen(context, (const char *) name, name_length);
        JSValue text = atom == JS_ATOM_NULL
            ? JS_EXCEPTION : JS_AtomToString(context, atom);
        JS_FreeAtom(context, atom);
        if (JS_IsException(text)) goto failed;
        if (names_only) {
            if (js_rt_define_index(context, array, index++, text) < 0)
                goto failed;
            continue;
        }
        const lxb_char_t *value = lxb_dom_attr_value(attr, &value_length);
        JSValue item = JS_NewObject(context);
        if (JS_IsException(item)) {
            JS_FreeValue(context, text);
            goto failed;
        }
        if (js_rt_define_field(context, item, "name", text) < 0
            || js_rt_define_field(
                   context, item, "value",
                   JS_NewStringLen(context, (const char *) value, value_length)) < 0) {
            JS_FreeValue(context, item);
            goto failed;
        }
        if (js_rt_define_index(context, array, index++, item) < 0)
            goto failed;
    }
    return array;
failed:
    /* A short list would read as attributes the element does not have. */
    JS_FreeValue(context, array);
    return JS_EXCEPTION;
}

/* The DOM standard's valid element local name, on UTF-8 bytes (every rule
   is about ASCII; a non-ASCII code point's bytes are all >= 0x80): one
   starting with an ASCII letter may hold anything but ASCII whitespace,
   NUL, '/' and '>'; any other starts with ':', '_' or non-ASCII and goes on
   with ASCII alphanumerics, '-', '.', ':', '_' or non-ASCII. dom.js
   checkElementName is the same rule for script-side documents. */
static bool bridge_valid_element_name(const char *name, size_t length)
{
    if (length == 0) return false;
    unsigned char first = (unsigned char) name[0];
    bool letter = ((first | 0x20u) >= 'a' && (first | 0x20u) <= 'z');
    if (!letter && first != ':' && first != '_' && first < 0x80u) return false;
    for (size_t at = 1; at < length; at++) {
        unsigned char c = (unsigned char) name[at];
        if (letter) {
            if (c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' '
                || c == '\0' || c == '/' || c == '>') return false;
        } else if (!(c >= 0x80u || (c >= '0' && c <= '9')
                     || ((c | 0x20u) >= 'a' && (c | 0x20u) <= 'z')
                     || c == '-' || c == '.' || c == ':' || c == '_')) {
            return false;
        }
    }
    return true;
}

/* __tilefinchCreate(name[, namespace[, keepCase]]): createElement, or with
   keepCase createElementNS (which checks the name in script). -1 refuses a
   createElement name that is not a valid element local name. */
JSValue js_dom_create(JSContext *context, JSValueConst this_value,
                      int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (argc < 1) return JS_NewInt64(context, 0);
    size_t length = 0;
    const char *tag = JS_ToCStringLen(context, &length, argv[0]);
    if (tag == NULL) return JS_EXCEPTION;
    bool keep_case = argc > 2 && JS_ToBool(context, argv[2]) > 0;
    if (!keep_case && !bridge_valid_element_name(tag, length)) {
        JS_FreeCString(context, tag);
        return JS_NewInt32(context, -1);
    }
    /* createElementNS("…xhtml", "SCRIPT") is no script (see below). */
    bool script = length == 6 && (keep_case ? memcmp(tag, "script", 6) == 0
                                  : strncasecmp(tag, "script", 6) == 0);
    bool namespace_argument = argc > 1;
    bool has_namespace = namespace_argument
        && !JS_IsNull(argv[1]) && !JS_IsUndefined(argv[1]);
    size_t namespace_length = 0;
    const char *namespace_uri = has_namespace
        ? JS_ToCStringLen(context, &namespace_length, argv[1]) : NULL;
    if (has_namespace && namespace_uri == NULL) {
        JS_FreeCString(context, tag);
        return JS_EXCEPTION;
    }
    if (namespace_length == 0) {
        if (namespace_uri != NULL) JS_FreeCString(context, namespace_uri);
        namespace_uri = NULL;
        has_namespace = false;
    }
    bool html = has_namespace
        && strcmp(namespace_uri, "http://www.w3.org/1999/xhtml") == 0;
    js_dom_bridge_reclaim_detached(bridge, NULL);
    const char *local_name = tag;
    size_t local_length = length;
    const char *prefix = NULL;
    size_t prefix_length = 0;
    /* Only createElementNS splits a prefix off: createElement("a:b") is
       the local name a:b. A fourth, true argument keeps a local name that
       holds a colon whole (an element another document's createElement
       made, brought into this one). */
    const char *colon = keep_case && !(argc > 3 && JS_ToBool(context, argv[3]) > 0)
        ? memchr(tag, ':', length) : NULL;
    if (colon != NULL) {
        prefix = tag;
        prefix_length = (size_t) (colon - tag);
        local_name = colon + 1;
        local_length = length - prefix_length - 1u;
    }
    lxb_dom_document_t *document =
        &bridge->document->html->dom_document;
    lxb_dom_element_t *element = NULL;
    bool upper = false;
    for (size_t at = 0; keep_case && at < local_length && !upper; at++)
        upper = local_name[at] >= 'A' && local_name[at] <= 'Z';
    if (html && upper && length <= 64) {
        /* An HTML element createElementNS names with ASCII upper case
           (SCRIPT, Foo) is no HTML element Lexbor knows: as in Chromium it
           is an HTMLUnknownElement that keeps its name and matches no
           lower-case type selector. A tag entry of its own, as Lexbor makes
           for an unknown name, keeps it apart from the lower-cased one; its
           address is the tag id (lxb_tag_data_by_id). */
        const lxb_tag_data_t *tag_data = lxb_tag_append(
            document->tags, LXB_TAG__UNDEF,
            (const lxb_char_t *) local_name, local_length);
        element = tag_data == NULL ? NULL
            : lxb_dom_document_create_interface(
                  document, (lxb_tag_id_t) (uintptr_t) tag_data, LXB_NS_HTML);
        if (element != NULL) {
            element->custom_state = LXB_DOM_ELEMENT_CUSTOM_STATE_UNCUSTOMIZED;
            const lxb_ns_prefix_data_t *ns_prefix = prefix == NULL ? NULL
                : lxb_ns_prefix_append(document->prefix,
                                       (const lxb_char_t *) prefix,
                                       prefix_length);
            if (ns_prefix != NULL) element->node.prefix = ns_prefix->prefix_id;
            if (prefix != NULL
                && (ns_prefix == NULL
                    || lxb_dom_element_qualified_name_set(
                           element, (const lxb_char_t *) prefix,
                           prefix_length, (const lxb_char_t *) local_name,
                           local_length) != LXB_STATUS_OK)) {
                lxb_dom_document_destroy_interface(element);
                element = NULL;
            }
        }
        upper = false;
    } else if (length != 0 && length <= 64) {
        element = !namespace_argument
            ? lxb_dom_document_create_element(
                  document, (const lxb_char_t *) tag, length, NULL)
            : lxb_dom_element_create(
                  document,
                  (const lxb_char_t *) local_name, local_length,
                  (const lxb_char_t *) namespace_uri, namespace_length,
                  (const lxb_char_t *) prefix, prefix_length,
                  NULL, 0, true);
    }
    /* createElementNS (a third, true argument) keeps the name's case
       outside the HTML namespace too: the qualified name records it, as
       Lexbor already does for a prefixed name, while the tag id stays the
       lower-cased one. */
    if (element != NULL && prefix == NULL && upper) {
        if (lxb_dom_element_qualified_name_set(
                         element, NULL, 0, (const lxb_char_t *) local_name,
                         local_length) != LXB_STATUS_OK) {
            lxb_dom_document_destroy_interface(element);
            element = NULL;
        }
    }
    if (namespace_uri != NULL) JS_FreeCString(context, namespace_uri);
    JS_FreeCString(context, tag);
    lxb_dom_node_t *node = element == NULL
        ? NULL : lxb_dom_interface_node(element);
    if (script && argc > 1 && node != NULL
        && js_rt_script_element_state_register(bridge, node, html) == NULL) {
        /* A script without native state would look usable but remain
           permanently inert.  Make the bounded-capacity failure explicit
           to the DOM shim instead. */
        lxb_dom_node_destroy_deep(node);
        node = NULL;
    }
    return bridge_node_handle_value(context, bridge, node);
}

JSValue js_dom_create_fragment(JSContext *context,
                               JSValueConst this_value,
                               int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    js_dom_bridge_reclaim_detached(bridge, NULL);
    lxb_dom_document_fragment_t *fragment =
        lxb_dom_document_create_document_fragment(
            &bridge->document->html->dom_document);
    return bridge_node_handle_value(
        context, bridge,
        fragment == NULL ? NULL : lxb_dom_interface_node(fragment));
}

JSValue js_dom_create_text(JSContext *context,
                           JSValueConst this_value,
                           int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (argc < 1) return JS_NewInt64(context, 0);
    size_t length = 0;
    const char *data = JS_ToCStringLen(context, &length, argv[0]);
    if (data == NULL) return JS_EXCEPTION;
    js_dom_bridge_reclaim_detached(bridge, NULL);
    /* Any length, as in Chromium: the budget bounds the copy, and a page
       that loads its CSS late appends one Text of several hundred KiB to a
       <style>. A refused allocation throws rather than returning null,
       which the caller's appendChild would reject as "Node required". */
    lxb_dom_text_t *node = lxb_dom_document_create_text_node(
        &bridge->document->html->dom_document,
        (const lxb_char_t *) data, length);
    JS_FreeCString(context, data);
    if (node == NULL) return JS_ThrowOutOfMemory(context);
    return bridge_node_handle_value(
        context, bridge, lxb_dom_interface_node(node));
}

JSValue js_dom_create_comment(JSContext *context,
                              JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (argc < 1) return JS_NewInt64(context, 0);
    size_t length = 0;
    const char *data = JS_ToCStringLen(context, &length, argv[0]);
    if (data == NULL) return JS_EXCEPTION;
    /* Any length, as createTextNode. */
    lxb_dom_comment_t *node = lxb_dom_document_create_comment(
        &bridge->document->html->dom_document,
        (const lxb_char_t *) data, length);
    JS_FreeCString(context, data);
    if (node == NULL) return JS_ThrowOutOfMemory(context);
    return bridge_node_handle_value(
        context, bridge, lxb_dom_interface_node(node));
}

JS_RT_GUARDED_NATIVE(, js_dom_set_custom_state)(JSContext *context,
                                JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 2) return JS_FALSE;
    lxb_dom_node_t *node = js_rt_bridge_node_arg(
        context, bridge, argv[0]);
    if (JS_HasException(context)) return JS_EXCEPTION;
    int32_t state = 0;
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT)
        return JS_FALSE;
    if (JS_ToInt32(context, &state, argv[1]) < 0) return JS_EXCEPTION;
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    element->custom_state = state > 0
        ? LXB_DOM_ELEMENT_CUSTOM_STATE_CUSTOM
        : (state < 0 ? LXB_DOM_ELEMENT_CUSTOM_STATE_FAILED
                     : LXB_DOM_ELEMENT_CUSTOM_STATE_UNDEFINED);
    bridge_mutated(bridge, SCRIPT_MUTATION_ATTRIBUTE, node,
                   "data-tilefinch-custom-state",
                   sizeof("data-tilefinch-custom-state") - 1);
    return JS_TRUE;
}

JSValue js_dom_get_custom_state(JSContext *context,
                                JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 1) return JS_NewInt32(context, 0);
    lxb_dom_node_t *node = js_rt_bridge_node_arg(
        context, bridge, argv[0]);
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) {
        return JS_NewInt32(context, 0);
    }
    return JS_NewInt32(context,
                       (int) lxb_dom_interface_element(node)->custom_state);
}

JS_RT_GUARDED_NATIVE(, js_dom_set_text)(JSContext *context, JSValueConst this_value,
                        int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
                           ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || argc < 2) return JS_FALSE;
    size_t length = 0;
    const char *text = JS_ToCStringLen(context, &length, argv[1]);
    if (text == NULL) return JS_EXCEPTION;
    lxb_status_t status = LXB_STATUS_OK;
    bool style_invariant = false;
    bool text_stats_handled = false;
    bool held_controls = false;
    /* The TEXT note below covers every write here. Brackets stay around
       Lexbor calls only: discarding a subtree can run JavaScript cleanup,
       whose native side effects must still count. */
    if (node->type == LXB_DOM_NODE_TYPE_TEXT
        || node->type == LXB_DOM_NODE_TYPE_COMMENT) {
        size_t old_length = lxb_dom_interface_character_data(node)->data.length;
        bool ascii_change = node->type == LXB_DOM_NODE_TYPE_TEXT
            && document_text_change_is_ascii(node, text, length);
        bool in_style = node->parent != NULL
            && node->parent->type == LXB_DOM_NODE_TYPE_ELEMENT
            && node->parent->local_name == LXB_TAG_STYLE;
        style_invariant = node->type == LXB_DOM_NODE_TYPE_COMMENT
            || (!in_style && old_length > 0 && length > 0);
        document_style_quiet_begin();
        status = lxb_dom_node_text_content_set(
            node, (const lxb_char_t *) text, length);
        document_style_quiet_end();
        if (status == LXB_STATUS_OK && bridge != NULL
            && bridge->document != NULL && bridge->document->html != NULL
            && bridge->document->html->ready_state
                   == LXB_HTML_DOCUMENT_READY_STATE_COMPLETE) {
            if (node->type == LXB_DOM_NODE_TYPE_COMMENT) {
                text_stats_handled = true;
            } else {
                text_stats_handled = document_note_text_mutation(
                    bridge->document, node, old_length, length, ascii_change);
            }
        }
    } else {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && node->local_name != LXB_TAG_STYLE
            && node->first_child != NULL
            && node->first_child == node->last_child
            && node->first_child->type == LXB_DOM_NODE_TYPE_TEXT
            && lxb_dom_interface_character_data(node->first_child)->data.length > 0
            && length > 0) {
            style_invariant = true;
        }
        /* Element.textContent detaches the previous children; it must not
           destroy Node objects still referenced by author JavaScript.
           Allocate the replacement first so an OOM leaves the old tree
           untouched, then reclaim only detached subtrees with no live JS or
           native identity. */
        lxb_dom_text_t *replacement = length == 0 ? NULL
            : lxb_dom_document_create_text_node(
                &bridge->document->html->dom_document,
                (const lxb_char_t *) text, length);
        if (length != 0 && replacement == NULL) {
            status = LXB_STATUS_ERROR_MEMORY_ALLOCATION;
        } else {
            held_controls = style_tree_holds_controls(node, true, UINT_MAX);
            /* As bridge_detach_and_discard_children: the sweep hands the
               event state of a retained removed subtree to its wrappers. */
            if (node->first_child != NULL) {
                js_dom_bridge_event_state_splitting(bridge, node);
                bridge_arm_wrapper_sweep(bridge);
            }
            bridge_note_children_styles(bridge, node);
            bridge_leave_top_layer(bridge, node, true, false);
            while (node->first_child != NULL) {
                lxb_dom_node_t *removed = node->first_child;
                document_style_quiet_begin();
                lxb_dom_node_remove(removed);
                document_style_quiet_end();
                (void) js_dom_bridge_discard_own_child(bridge, removed);
            }
            document_style_quiet_begin();
            if (replacement != NULL
                && lxb_dom_node_append_child(
                       node, lxb_dom_interface_node(replacement))
                       != LXB_DOM_EXCEPTION_OK) {
                lxb_dom_node_destroy_deep(
                    lxb_dom_interface_node(replacement));
                status = LXB_STATUS_ERROR;
            }
            document_style_quiet_end();
        }
    }
    JS_FreeCString(context, text);
    if (status == LXB_STATUS_OK) {
        bridge->mutation_hints =
            (style_invariant ? BRIDGE_MUTATION_TEXT_STYLE_INVARIANT : 0u)
            | (text_stats_handled ? BRIDGE_MUTATION_TEXT_STATS_HANDLED : 0u)
            | (held_controls ? BRIDGE_MUTATION_TOUCHES_CONTROLS : 0u);
        bridge_mutated(bridge, SCRIPT_MUTATION_TEXT, node, NULL, 0);
        lxb_dom_node_t *preparation_root = node;
        for (lxb_dom_node_t *at = node->parent; at != NULL; at = at->parent) {
            if (js_rt_script_element_state_find(bridge, at) != NULL) {
                preparation_root = at;
                break;
            }
        }
        (void) js_rt_dynamic_prepare_subtree(context, preparation_root);
    }
    return JS_NewBool(context, status == LXB_STATUS_OK);
}

typedef struct {
    Budget *budget;
    char *data;
    size_t length, capacity;
    bool failed;
} InnerHTMLBuffer;

static lxb_status_t inner_html_receive(const lxb_char_t *data, size_t length,
                                       void *opaque)
{
    InnerHTMLBuffer *buffer = opaque;
    if (buffer->failed
        || length > DOM_INNER_HTML_READ_LIMIT - buffer->length) {
        buffer->failed = true;
        return LXB_STATUS_ERROR;
    }
    size_t needed = buffer->length + length + 1u;
    if (needed > buffer->capacity) {
        /* Tags arrive a few bytes at a time: grow by half again, or to just
           what is needed when the budget is tight. */
        size_t capacity = needed + needed / 2u;
        char *resized = budget_realloc(buffer->budget, buffer->data, capacity);
        if (resized == NULL) {
            capacity = needed;
            resized = budget_realloc(buffer->budget, buffer->data, capacity);
        }
        if (resized == NULL) {
            buffer->failed = true;
            return LXB_STATUS_ERROR_MEMORY_ALLOCATION;
        }
        buffer->data = resized;
        buffer->capacity = capacity;
    }
    memcpy(buffer->data + buffer->length, data, length);
    buffer->length += length;
    buffer->data[buffer->length] = '\0';
    return LXB_STATUS_OK;
}

static lxb_status_t bridge_serialize_close_tag(
    lxb_dom_node_t *node, lxb_html_serialize_cb_f receive, void *receiver)
{
    size_t length = 0;
    const lxb_char_t *name = lxb_dom_element_qualified_name(
        lxb_dom_interface_element(node), &length);
    if (name == NULL) return LXB_STATUS_ERROR;
    lxb_status_t status = receive((const lxb_char_t *) "</", 2, receiver);
    if (status == LXB_STATUS_OK) status = receive(name, length, receiver);
    if (status == LXB_STATUS_OK)
        status = receive((const lxb_char_t *) ">", 1, receiver);
    return status;
}

/* One node's own markup (an element's start tag) without its engine markers:
   they leave the attribute list for the call and return to their places,
   relinked in reverse order of removal. */
static lxb_status_t bridge_serialize_node_without_markers(
    lxb_dom_node_t *node, lxb_html_serialize_cb_f receive, void *receiver)
{
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT)
        return lxb_html_serialize_cb(node, receive, receiver);
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    lxb_dom_attr_t *hidden[8];
    size_t count = 0;
    for (lxb_dom_attr_t *attr = element->first_attr;
         attr != NULL && count < sizeof(hidden) / sizeof(hidden[0]);
         attr = attr->next) {
        if (!bridge_attr_is_engine_marker(attr)) continue;
        if (attr->prev != NULL) attr->prev->next = attr->next;
        else element->first_attr = attr->next;
        if (attr->next != NULL) attr->next->prev = attr->prev;
        else element->last_attr = attr->prev;
        hidden[count++] = attr;
    }
    lxb_status_t status = lxb_html_serialize_cb(node, receive, receiver);
    while (count != 0) {
        lxb_dom_attr_t *attr = hidden[--count];
        if (attr->prev != NULL) attr->prev->next = attr;
        else element->first_attr = attr;
        if (attr->next != NULL) attr->next->prev = attr;
        else element->last_attr = attr;
    }
    return status;
}

/* HTML fragment serialization walks a node's children, and a shadow root is not
   a child of its host, so this is Lexbor's tree walk without the carriers and
   without engine markers. The page snapshots keep Lexbor's walk, carriers and
   markers: a page restored without its realm has no script to rebuild its
   shadow trees or its control state. */
static lxb_status_t bridge_serialize_page_tree(
    lxb_dom_node_t *root, lxb_html_serialize_cb_f receive, void *receiver)
{
    bool shadow_trees = document_shadow_trees_present();
    lxb_dom_node_t *node = root;
    for (;;) {
        bool carrier = shadow_trees && bridge_node_is_carrier(node);
        if (!carrier) {
            lxb_status_t status = bridge_serialize_node_without_markers(
                node, receive, receiver);
            if (status != LXB_STATUS_OK) return status;
            if (node->local_name == LXB_TAG_TEMPLATE
                && node->ns == LXB_NS_HTML) {
                lxb_dom_document_fragment_t *content =
                    lxb_html_interface_template(node)->content;
                for (lxb_dom_node_t *child = content == NULL
                         ? NULL : content->node.first_child;
                     child != NULL; child = child->next) {
                    status = bridge_serialize_page_tree(
                        child, receive, receiver);
                    if (status != LXB_STATUS_OK) return status;
                }
            }
            if (node->first_child != NULL && !lxb_html_node_is_void(node)) {
                node = node->first_child;
                continue;
            }
        }
        for (;;) {
            if (!carrier && node->type == LXB_DOM_NODE_TYPE_ELEMENT
                && !lxb_html_node_is_void(node)) {
                lxb_status_t status =
                    bridge_serialize_close_tag(node, receive, receiver);
                if (status != LXB_STATUS_OK) return status;
            }
            carrier = false;
            if (node == root) return LXB_STATUS_OK;
            if (node->next != NULL) {
                node = node->next;
                break;
            }
            node = node->parent;
        }
    }
}

/* __tilefinchGetInnerHTML(handle, self): the node's children, or with a true
   `self` (outerHTML) the element itself, without cloning it. */
JSValue js_dom_get_inner_html(JSContext *context,
                              JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
                           ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || (node->type != LXB_DOM_NODE_TYPE_ELEMENT
        && node->type != LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT)) {
        return JS_NULL;
    }
    InnerHTMLBuffer buffer = {.budget = bridge->document->budget};
    bool self = argc > 1 && JS_ToBool(context, argv[1]) > 0;
    for (lxb_dom_node_t *child = self ? node : node->first_child;
         child != NULL; child = self ? NULL : child->next) {
        if (bridge_serialize_page_tree(child, inner_html_receive, &buffer)
            != LXB_STATUS_OK) {
            buffer.failed = true;
            break;
        }
    }
    JSValue value = buffer.failed
                    ? JS_ThrowInternalError(context,
                                            "innerHTML serialization limit")
                    : JS_NewStringLen(context,
                                      buffer.data == NULL ? "" : buffer.data,
                                      buffer.length);
    budget_free(buffer.budget, buffer.data);
    return value;
}

/* Whether a record already in the turn's journal names a node or scope
   in `root`'s subtree (`root` itself only when `inclusive`), or the journal
   could not keep every change. A :has() probe of that subtree sees it as
   it is now, after such a write, and once the subtree leaves the write's
   own record reaches no anchor: the tree change must stay conservative.
   Past a bounded walk the answer is yes. */
static bool bridge_journal_reaches_subtree(const DomBridge *bridge,
                                           const lxb_dom_node_t *root,
                                           bool inclusive)
{
    const ScriptMutationJournal *journal = bridge->mutations;
    if (journal == NULL) return false;
    if (script_mutations_trust(journal) != SCRIPT_MUTATIONS_COMPLETE)
        return true;
    size_t hops = 0;
    for (size_t i = journal->count; i != 0; i--) {
        const ScriptMutationRecord *record = &journal->records[i - 1];
        if (record->kind == SCRIPT_MUTATION_CANVAS) continue;
        const lxb_dom_node_t *named[2] = {record->node, record->scope};
        for (size_t n = 0; n < 2; n++) {
            for (const lxb_dom_node_t *at = named[n]; at != NULL;
                 at = at->parent) {
                if (++hops > 4096u) return true;
                if (at == root && (inclusive || at != named[n]))
                    return true;
            }
        }
    }
    return false;
}

/* Before parsing: a tag starts an element and most often ends a text. */
static bool bridge_large_markup_fits(DomBridge *bridge,
                                     const char *html, size_t length)
{
    size_t nodes = 0;
    for (size_t i = 0; i + 1u < length; i++) {
        if (html[i] == '<') nodes += isalpha((unsigned char) html[i + 1u]) != 0;
        else if (html[i] == '>') nodes += html[i + 1u] != '<';
    }
    return nodes <= DOCUMENT_TRAVERSAL_NODE_LIMIT
        && budget_make_room(bridge->document->budget,
                            length * DOM_INNER_HTML_LARGE_ROOM
                                + nodes * DOM_INNER_HTML_NODE_ROOM);
}

/* `context_name`, when given, replaces the target's own name as the
   fragment parser's context element (Range.createContextualFragment parses
   into a new DocumentFragment, which has none) and leaves parsed scripts
   unstarted instead of inert. `context_element`, when given instead, is the
   context for a parse into an empty fragment (insertAdjacentHTML and the
   outerHTML setter): its name and namespace, with an HTML <html> or a node
   that is no element taken as <body>, as DOM Parsing requires; the scripts
   stay inert. */
static bool bridge_replace_inner_html(
    DomBridge *bridge, lxb_dom_node_t *node,
    const char *html, size_t length, bool prepare_dynamic_scripts,
    const char *context_override, size_t context_override_length,
    lxb_dom_node_t *context_element)
{
    if (bridge == NULL || bridge->document == NULL || node == NULL
        || (node->type != LXB_DOM_NODE_TYPE_ELEMENT
            && node->type != LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT)
        || (html == NULL && length != 0)
        || length > DOM_INNER_HTML_LARGE_LIMIT
        || (length > DOM_INNER_HTML_LIMIT
            && !bridge_large_markup_fits(bridge, html, length)))
        return false;
    static const char div_name[] = "div", body_name[] = "body";
    size_t context_name_length = sizeof(div_name) - 1u;
    const char *context_name = div_name;
    lxb_dom_node_t *named = context_element != NULL ? context_element : node;
    /* A template's markup goes into its content but parses in the template's
       context, where rows and cells need no table around them. */
    if (context_element == NULL && context_override == NULL
        && node->type == LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT
        && lxb_dom_interface_document_fragment(node)->host != NULL)
        named = lxb_dom_interface_node(
            lxb_dom_interface_document_fragment(node)->host);
    if (context_override != NULL) {
        context_name = context_override;
        context_name_length = context_override_length;
    } else if (context_element != NULL
               && (named->type != LXB_DOM_NODE_TYPE_ELEMENT
                   || (named->ns == LXB_NS_HTML
                       && named->local_name == LXB_TAG_HTML))) {
        context_name = body_name;
        context_name_length = sizeof(body_name) - 1u;
    } else if (named->type == LXB_DOM_NODE_TYPE_ELEMENT)
        context_name = document_element_name(named, &context_name_length);
    /* Every connected change below is published as one INNER_HTML note.
       Brackets stay around Lexbor calls only (see js_dom_set_text). */
    document_style_quiet_begin();
    lxb_dom_element_t *container = context_name == NULL ? NULL
        : lxb_dom_document_create_element(
              &bridge->document->html->dom_document,
              (const lxb_char_t *) context_name, context_name_length, NULL);
    lxb_dom_node_t *container_node = container == NULL ? NULL
        : lxb_dom_interface_node(container);
    /* The parser takes the context's namespace too: markup set on an SVG
       or MathML element parses as foreign content, as in Chromium. */
    if (container_node != NULL && context_override == NULL
        && (named->ns == LXB_NS_SVG || named->ns == LXB_NS_MATH))
        container_node->ns = named->ns;
    bool valid = container_node != NULL
        && document_set_element_inner_html(
               bridge->document, container_node,
               html == NULL ? "" : html, length);
    document_style_quiet_end();
    size_t nodes = 0;
    if (valid)
        valid = document_admit_markup(
                    bridge->document, node, bridge_node_is_connected(node),
                    container_node, length, &nodes)
            && (length <= DOM_INNER_HTML_LIMIT
                || budget_make_room(bridge->document->budget,
                                    length * DOM_INNER_HTML_LARGE_ROOM
                                        + nodes * DOM_INNER_HTML_NODE_ROOM));
    bool changed = false;
    bool held_controls = false;
    /* The :has() entries the old children leave (probed before they go)
       and the new ones reach (after they arrive). */
    uint64_t has_entries = UINT64_MAX;
    uint32_t has_serial = 0;
    bool relational = true;
    if (valid && bridge->stylesheet != NULL
        && bridge_node_is_connected(node))
        relational = stylesheet_children_change_has_entries(
            bridge->stylesheet, node, &has_entries, &has_serial);
    if (has_serial != 0 && bridge_journal_reaches_subtree(bridge, node, false))
        has_serial = 0;
    if (valid) {
        held_controls = style_tree_holds_controls(node, true, UINT_MAX);
        bridge_detach_and_discard_children(bridge, node);
        changed = true;
        document_style_quiet_begin();
        while (container_node->first_child != NULL) {
            lxb_dom_node_t *child = container_node->first_child;
            lxb_dom_node_remove(child);
            if (lxb_dom_node_append_child(node, child)
                != LXB_DOM_EXCEPTION_OK) {
                valid = false;
                break;
            }
        }
        document_style_quiet_end();
    }
    document_style_quiet_begin();
    if (container_node != NULL) lxb_dom_node_destroy_deep(container_node);
    document_style_quiet_end();
    if (changed) {
        /* innerHTML's fragment parsing does not execute scripts. Register
           every restored source node before publishing the mutation. */
        if (!script_element_states_register_parsed_subtree(
                bridge, node, context_override != NULL)) valid = false;
        if (has_serial != 0)
            relational = stylesheet_children_change_has_entries(
                bridge->stylesheet, node, &has_entries, &has_serial)
                || relational;
        if (has_serial == 0) {
            relational = true;
            has_entries = UINT64_MAX;
        }
        if (held_controls)
            bridge->mutation_hints |= BRIDGE_MUTATION_TOUCHES_CONTROLS;
        bridge_mutated_summarized(
            bridge, SCRIPT_MUTATION_INNER_HTML, node, NULL, 0, relational,
            NULL, 0, has_entries, has_serial);
        if (prepare_dynamic_scripts)
            (void) js_rt_dynamic_prepare_subtree(
                bridge->host->context, node);
    }
    return valid;
}

bool script_runtime_replace_element_inner_html(
    ScriptRuntime *runtime, PocDocument *document, lxb_dom_node_t *element,
    const char *markup, size_t length)
{
    if (runtime == NULL || document == NULL || element == NULL
        || runtime->document != document
        || runtime->bridge.document != document
        || document->html == NULL
        || element->owner_document != &document->html->dom_document)
        return false;
    return bridge_replace_inner_html(
        &runtime->bridge, element, markup, length, false, NULL, 0, NULL);
}

bool script_runtime_replace_document_body(
    ScriptRuntime *runtime, PocDocument *document,
    const char *markup, size_t length)
{
    return script_runtime_replace_element_inner_html(
        runtime, document, document_body_node(document), markup, length);
}

JS_RT_GUARDED_NATIVE(, js_dom_set_inner_html)(JSContext *context,
                              JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
                           ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || (node->type != LXB_DOM_NODE_TYPE_ELEMENT
        && node->type != LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT) || argc < 2) {
        return JS_FALSE;
    }
    /* (fragment, html, contextName): Range.createContextualFragment's
       parse into an empty DocumentFragment it just created; (fragment,
       html, contextHandle): insertAdjacentHTML's and outerHTML's, where a
       handle naming no element (0 for a fragment or shadow-root parent)
       is a <body> context. */
    const char *context_name = NULL;
    size_t context_length = 0;
    lxb_dom_node_t *context_element = NULL;
    if (argc > 2 && (node->type != LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT
                     || node->first_child != NULL)) return JS_FALSE;
    if (argc > 2 && JS_IsNumber(argv[2])) {
        context_element = js_rt_bridge_node_arg(context, bridge, argv[2]);
        if (context_element == NULL
            || context_element->type != LXB_DOM_NODE_TYPE_ELEMENT)
            context_element = node;
    } else if (argc > 2) {
        context_name = JS_ToCStringLen(context, &context_length, argv[2]);
        if (context_name == NULL) return JS_EXCEPTION;
        if (context_length == 0 || context_length > 64) {
            JS_FreeCString(context, context_name);
            return JS_FALSE;
        }
    }
    size_t length = 0;
    const char *html = JS_ToCStringLen(context, &length, argv[1]);
    size_t scripts = bridge->script_element_count;
    bool valid = html != NULL && bridge_replace_inner_html(
        bridge, node, html, length, context_name == NULL,
        context_name, context_length, context_element);
    if (context_name != NULL) JS_FreeCString(context, context_name);
    if (html == NULL) return JS_EXCEPTION;
    JS_FreeCString(context, html);
    /* document.write()'s markup: its scripts run when they are inserted, but
       stay the parser's to a content security policy. */
    if (valid && argc > 3 && JS_ToBool(context, argv[3]) > 0)
        for (size_t i = scripts; i < bridge->script_element_count; i++)
            bridge->script_elements[i].written = true;
    return JS_NewBool(context, valid);
}

JS_RT_GUARDED_NATIVE(, js_dom_image_property)(JSContext *context,
                              JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = bridge != NULL && argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    int32_t property = -1;
    if (node == NULL || argc < 2) {
        return JS_NewInt32(context, 0);
    }
    if (JS_ToInt32(context, &property, argv[1]) < 0) return JS_EXCEPTION;
    if (!bridge_mutation_node_name_is(node, "img")) {
        return property == 0 ? JS_NewString(context, "")
                             : JS_NewInt32(context, 0);
    }
    if (property >= 4 && property <= 6) {
        long handle = (long) js_rt_bridge_find_node_handle(bridge, node);
        int ticket = argc > 2 && JS_VALUE_GET_TAG(argv[2]) == JS_TAG_INT
            ? JS_VALUE_GET_INT(argv[2]) : 0;
        return JS_NewInt32(context, handle > 0
            ? js_rt_image_decode_ticket(bridge, handle, property, ticket) : 0);
    }
    /* A <noscript> fallback shown in the image's place is the browser's,
       not the page's: script still sees an image with no source. */
    if (property == 0) {
        size_t length = 0;
        const char *source = image_select_author_source(
            bridge->stylesheet, node, &length);
        return source == NULL ? JS_NewString(context, "")
                              : JS_NewStringLen(context, source, length);
    }
    const ImageResource *image =
        image_noscript_fallback_shown(bridge->stylesheet, node)
        ? NULL : images_find_node(bridge->images, node);
    /* The previous picture can remain on screen during replacement, but
       its pixels cannot make the pending request complete. */
    if (property == 3 && image && image->request_replaced) image = NULL;
    if (!image_resource_available(image)) image = js_rt_image_preload_find(bridge, node);
    bool available = image_resource_available(image);
    /* Viewport admission can have taken the pixels back for now. The page
       saw this image load, and it still has. */
    int remembered_width = 0, remembered_height = 0;
    bool remembered = !available && js_rt_image_load_remembered(
        bridge, node, &remembered_width, &remembered_height);
    if (property == 1) {
        return JS_NewInt32(context, available ? image->source_width
                                              : remembered_width);
    }
    if (property == 2) {
        return JS_NewInt32(context, available ? image->source_height
                                              : remembered_height);
    }
    if (property == 3) {
        size_t length = 0;
        const char *source = image_select_author_source(
            bridge->stylesheet, node, &length);
        return JS_NewBool(context,
                          source == NULL || length == 0 || available || remembered
                          || js_rt_image_preload_status(bridge, node) == 2
                          || js_rt_image_preload_broken(bridge, node));
    }
    return JS_NewInt32(context, 0);
}

/* The answer js_rt_script_element_parser_started infers for a host-parser
   script reads its type, which the author can change without starting or
   un-starting the element (consent managers retype text/plain scripts and
   clone them). Record the flag the parser left before the type moves. The
   state stays parser-inserted, as a stateless script is to CSP. */
static void script_element_state_pin_parser_started(
    DomBridge *bridge, lxb_dom_node_t *node,
    const char *name, size_t name_length)
{
    if (bridge == NULL || node == NULL || name_length != 4
        || strncasecmp(name, "type", 4) != 0 || node->ns != LXB_NS_HTML
        || node->local_name != LXB_TAG_SCRIPT
        || js_rt_script_element_state_find(bridge, node) != NULL) return;
    bool started = js_rt_script_element_parser_started(node);
    ScriptElementState *state =
        js_rt_script_element_state_register(bridge, node, true);
    if (state == NULL) return;
    state->programmatic = false;
    state->force_async = false;
    state->already_started = started;
}

JS_RT_GUARDED_NATIVE(, js_dom_set_attribute)(JSContext *context,
                             JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
                           ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT || argc < 3) {
        return JS_FALSE;
    }
    size_t name_length = 0, value_length = 0;
    const char *name = JS_ToCStringLen(context, &name_length, argv[1]);
    if (name == NULL) return JS_EXCEPTION;
    const char *value = JS_ToCStringLen(context, &value_length, argv[2]);
    if (value == NULL) {
        JS_FreeCString(context, name);
        return JS_EXCEPTION;
    }
    /* The focus marker is always empty: "p" only says how focus came. */
    if (name_length == sizeof(STYLE_FOCUS_MARKER) - 1u
        && memcmp(name, STYLE_FOCUS_MARKER, name_length) == 0) {
        style_focus_set_by_press(node, value_length != 0);
        value_length = 0;
    }
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    size_t old_value_length = 0;
    const lxb_char_t *old_value = NULL;
    bool old_present = false;
    if (element->first_attr != NULL) {
        lxb_dom_attr_t *existing = lxb_dom_element_attr_by_name(
            element, (const lxb_char_t *) name, name_length);
        if (existing != NULL) {
            old_present = true;
            old_value = lxb_dom_attr_value(existing, &old_value_length);
        }
    }
    /* Timed only for the profiler; the counts are free. */
    bool timed = bridge != NULL && bridge->host != NULL
        && bridge->host->profile != NULL;
    uint64_t write_started_ns = timed ? js_rt_monotonic_time_ns() : 0;
    if (bridge != NULL) {
        bridge->attribute_writes++;
        if (old_present && old_value_length == value_length
            && (value_length == 0
                || memcmp(old_value, value, value_length) == 0))
            bridge->attribute_writes_unchanged++;
    }
    /* Writing the same id, class, inline style, data-* or aria-* value
       again changes nothing a selector, declaration or layout reads (pages
       re-apply identical root style blocks on every render). Keep the DOM
       setter and JavaScript observer/custom-element delivery, but do not
       invalidate the style/layout tree for that no-op. A style write also
       revokes CSSOM authorization, so it is a no-op only when that was
       already revoked. Resource and form attributes retain their existing
       setter effects. */
    bool unchanged_selector_identity = old_present
        && old_value_length == value_length
        && (value_length == 0
            || memcmp(old_value, value, value_length) == 0)
        && ((name_length == 2 && strncasecmp(name, "id", 2) == 0)
            || (name_length == 5 && strncasecmp(name, "class", 5) == 0)
            || (name_length == 5 && strncasecmp(name, "style", 5) == 0
                && !document_style_attribute_cssom_authorized(node))
            || (name_length > 5 && strncasecmp(name, "data-", 5) == 0)
            || (name_length > 5 && strncasecmp(name, "aria-", 5) == 0));
    bool relational_selector_sensitive =
        !unchanged_selector_identity && stylesheet_element_attribute_change_may_affect_has(
            bridge == NULL ? NULL : bridge->stylesheet, node,
            name, name_length,
            old_present ? (old_value == NULL ? "" : (const char *) old_value)
                        : NULL,
            old_present ? old_value_length : 0,
            value, value_length);
    uint32_t changed_tokens[SCRIPT_MUTATION_TOKEN_LIMIT];
    size_t changed_token_count = 0;
    bool changed_tokens_exact = !unchanged_selector_identity
        && stylesheet_attribute_change_tokens(
            bridge == NULL ? NULL : bridge->stylesheet, name, name_length,
            old_present ? (old_value == NULL ? "" : (const char *) old_value)
                        : NULL,
            old_present ? old_value_length : 0,
            value, value_length, changed_tokens,
            SCRIPT_MUTATION_TOKEN_LIMIT, &changed_token_count);
    script_element_state_pin_parser_started(bridge, node, name, name_length);
    /* The old text is read before the write releases it. */
    bool old_style_is_geometry = name_length == 5
        && strncasecmp(name, "style", 5) == 0
        && (!old_present || old_value == NULL
            || bridge_style_text_is_geometry(
                   (const char *) old_value, old_value_length));
    JsRtGeometryAttributeWrite geometry_write;
    bool preserve_geometry = !unchanged_selector_identity
        && js_rt_geometry_attribute_write_begin(
               bridge, node, name, name_length, &geometry_write);
    bool preserve_hidden_geometry = !unchanged_selector_identity
        && !preserve_geometry
        && ((name_length == 5 && strncasecmp(name, "class", 5) == 0)
            || (name_length == 5 && strncasecmp(name, "style", 5) == 0))
        && js_rt_geometry_hidden_write_begin(
               bridge, node, relational_selector_sensitive);
    document_style_quiet_begin();
    lxb_dom_attr_t *attribute = lxb_dom_element_set_attribute(
        lxb_dom_interface_element(node), (const lxb_char_t *) name,
        name_length, (const lxb_char_t *) value, value_length);
    document_style_quiet_end();
    bool async_attribute = name_length == 5
        && strncasecmp(name, "async", 5) == 0;
    bool source_attribute = name_length == 3
        && strncasecmp(name, "src", 3) == 0;
    bool preload_ok = true;
    if (attribute != NULL) {
        if (name_length == 5 && strncasecmp(name, "style", 5) == 0) {
            document_style_attribute_set_cssom_authorized(node, false);
        }
        if (!unchanged_selector_identity) {
            if (bridge != NULL) {
                bridge->mutation_hints = old_style_is_geometry
                    && bridge_style_text_is_geometry(value, value_length)
                    ? BRIDGE_MUTATION_KEEPS_IMAGES
                    : !old_present && value_length == 0
                        && bridge_mutation_name_equal(
                            name, name_length, "data-tilefinch-focus")
                    ? BRIDGE_MUTATION_FOCUS_EDGE : 0;
            }
            bridge_mutated_with_relational(
                bridge, SCRIPT_MUTATION_ATTRIBUTE, node,
                name, name_length, relational_selector_sensitive,
                changed_tokens_exact ? changed_tokens : NULL,
                changed_token_count);
            if (preserve_geometry)
                js_rt_geometry_attribute_write_end(bridge, &geometry_write);
            else if (preserve_hidden_geometry)
                js_rt_geometry_hidden_write_end(bridge);
        }
        ScriptElementState *state = js_rt_script_element_state_find(bridge, node);
        if (async_attribute && state != NULL && state->programmatic
            && state->html) {
            state->force_async = false;
        }
        if (source_attribute) {
            (void) js_rt_dynamic_prepare_subtree(context, node);
        }
        if (node->local_name == LXB_TAG_IMG && (source_attribute
            || (name_length == 6 && strncasecmp(name, "srcset", 6) == 0)
            || (name_length == 5 && strncasecmp(name, "sizes", 5) == 0)
            || (name_length == 11 && strncasecmp(name, "crossorigin", 11) == 0)))
            preload_ok = js_rt_image_preload_changed(bridge, node);
    }
    JS_FreeCString(context, value);
    JS_FreeCString(context, name);
    if (timed) {
        uint64_t finished_ns = js_rt_monotonic_time_ns();
        if (finished_ns > write_started_ns)
            bridge->attribute_write_ns += finished_ns - write_started_ns;
    }
    return preload_ok ? JS_NewBool(context, attribute != NULL) : JS_EXCEPTION;
}

JSValue js_dom_set_control_value(JSContext *context,
                                 JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->document == NULL || argc < 2) {
        return JS_FALSE;
    }
    size_t length = 0;
    const char *value = JS_ToCStringLen(context, &length, argv[1]);
    if (value == NULL) return JS_EXCEPTION;
    lxb_dom_node_t *node = js_rt_bridge_node_arg(context, bridge, argv[0]);
    if (JS_HasException(context)) {
        JS_FreeCString(context, value);
        return JS_EXCEPTION;
    }
    if (bridge->document == NULL || node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT) {
        JS_FreeCString(context, value);
        return JS_FALSE;
    }
    if (JS_IsNull(argv[1])) {
        /* The control is no longer dirty: the attribute is its value. */
        JS_FreeCString(context, value);
        if (document_control_value_forget(bridge->document, node))
            bridge_mutated(
                bridge, SCRIPT_MUTATION_ATTRIBUTE, node, "value", 5);
        return JS_TRUE;
    }
    if (argc >= 4) {
        /* (handle, "", flag, on): what script knows of its validity. The
           page changes only where a rule asks. */
        JS_FreeCString(context, value);
        bool files = JS_IsNull(argv[2]);
        bool touched = !files && JS_ToBool(context, argv[2]) != 0;
        if (document_control_validity_set(
                bridge->document, node, files ? DOCUMENT_CONTROL_HAS_FILES : touched ? DOCUMENT_CONTROL_TOUCHED
                    : DOCUMENT_CONTROL_INVALID, JS_ToBool(context, argv[3]) != 0)
            && bridge->stylesheet != NULL
            && stylesheet_selectors_contain(bridge->stylesheet,
                                            touched ? ":user-" : "valid"))
            bridge_mutated(
                bridge, SCRIPT_MUTATION_ATTRIBUTE, node, "value", 5);
        return JS_TRUE;
    }
    size_t old_length = 0;
    const char *old = document_control_value(node, &old_length);
    if (old != NULL && old_length == length
        && (length == 0 || memcmp(old, value, length) == 0)
        && !document_control_value_refused(bridge->document, node)) {
        /* Native text entry already published these exact live bytes before
           dispatching input. Synchronizing the JS wrapper must not invalidate
           the entire page again. A first write still establishes dirty/default
           state even when it matches the authored value attribute. */
        JS_FreeCString(context, value);
        return JS_TRUE;
    }
    bool set = document_control_value_set(
        bridge->document, node, value, length);
    if (set) {
        /* A live value can change both intrinsic text width and pixels while
           leaving the authored value attribute untouched. Reuse the normal
           bounded mutation path to invalidate layout and paint. */
        bridge_mutated(
            bridge, SCRIPT_MUTATION_ATTRIBUTE, node, "value", 5);
    } else document_control_value_refuse(bridge->document, node);
    JS_FreeCString(context, value);
    return JS_NewBool(context, set);
}

JS_RT_GUARDED_NATIVE(, js_dom_constraints)(JSContext *context,
    JSValueConst this_value, int argc, JSValueConst *argv)
{
    (void)this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (!argc) return JS_NewBool(context, bridge && bridge->document &&
                                bridge->document->authored_constraints_present);
    lxb_dom_node_t *node = bridge
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (!node) return JS_NULL;
    return JS_NewInt32(context, (int)form_constraints(NULL, node,
        argc > 1 && JS_ToBool(context, argv[1]) > 0));
}

JS_RT_GUARDED_NATIVE(, js_dom_control_checked)(JSContext *context,
                                               JSValueConst this_value,
                                               int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int32_t state = 0;
    if (argc >= 2 && JS_ToInt32(context, &state, argv[1]) < 0)
        return JS_EXCEPTION;
    lxb_dom_node_t *node = argc != 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (argc < 2) return JS_NewInt32(context, document_control_checked_state(node));
    if (node == NULL || node->ns != LXB_NS_HTML
        || node->local_name != LXB_TAG_INPUT || bridge == NULL)
        return JS_FALSE;
    bool before = document_control_checked(node);
    bool set = document_control_checked_set(bridge->document, node, state);
    if (set && before != document_control_checked(node))
        bridge_mutated(bridge, SCRIPT_MUTATION_ATTRIBUTE, node, "checked", 7);
    return JS_NewBool(context, set);
}

/* Form directionality is independent of the CSS direction property.
   A Unicode first-strong scan uses no layout or paragraph allocation. */
static int form_text_direction(const char *text, size_t length, size_t *remaining)
{
    for (size_t at = 0; text != NULL && at < length && *remaining != 0;) {
        unsigned codepoint;
        size_t used = font_utf8_next(text + at, length - at, &codepoint);
        if (used == 0 || used > *remaining) break;
        *remaining -= used;
        at += used;
        SBBidiType type = SBCodepointGetBidiType(codepoint);
        if (type == SBBidiTypeL) return -1;
        if (type == SBBidiTypeR || type == SBBidiTypeAL) return 1;
    }
    return 0;
}

JSValue js_dom_form_direction(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    size_t remaining = 8192u;
    if (argc >= 2) {
        size_t length = 0;
        const char *text = JS_ToCStringLen(context, &length, argv[1]);
        if (text == NULL) return JS_EXCEPTION;
        int direction = form_text_direction(text, length, &remaining);
        JS_FreeCString(context, text);
        return JS_NewBool(context, direction > 0);
    }
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *root = argc != 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    lxb_dom_node_t *node = root == NULL ? NULL : root->first_child;
    for (size_t visited = 0; node != NULL && visited < 512u && remaining; visited++) {
        bool descend = true;
        if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = document_text_data(node, &length);
            int direction = form_text_direction(text, length, &remaining);
            if (direction != 0) return JS_NewBool(context, direction > 0);
        } else if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            if (node->ns == LXB_NS_HTML && (node->local_name == LXB_TAG_BDI
                || node->local_name == LXB_TAG_SCRIPT || node->local_name == LXB_TAG_STYLE
                || node->local_name == LXB_TAG_TEXTAREA))
                descend = false;
            size_t length = 0;
            const char *dir = document_attribute(node, "dir", &length);
            if (dir != NULL && ((length == 3 &&
                    (strncasecmp(dir, "ltr", 3) == 0 || strncasecmp(dir, "rtl", 3) == 0))
                || (length == 4 && strncasecmp(dir, "auto", 4) == 0)))
                descend = false;
        }
        if (descend && node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        for (; node != root && node->next == NULL && visited < 512u; visited++)
            node = node->parent;
        node = node == root || visited >= 512u ? NULL : node->next;
    }
    return JS_FALSE;
}

JSValue js_dom_select_choice(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (!node) return JS_NULL;
    lxb_dom_node_t *option = argc > 1 && JS_ToBool(context, argv[1])
        ? document_default_option(node) : document_selected_option(node);
    return option ? bridge_node_handle_value(context, bridge, option) : JS_NULL;
}

JSValue js_dom_parser_form_owner(JSContext *context,
                                 JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    lxb_dom_node_t *owner =
        document_control_parser_form_owner(node);
    if (bridge == NULL || owner == NULL) return JS_NULL;
    return bridge_node_handle_value(context, bridge, owner);
}

/* A value that changes whenever the DOM may have: every script mutation
   plus the parser's growth (node count). Realm caches compare it. */
JSValue js_dom_version(JSContext *context, JSValueConst this_value,
                       int argc, JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL) return JS_NewFloat64(context, -1.0);
    js_rt_bridge_note_parser_writes(bridge);
    double nodes = bridge->document == NULL
        ? 0.0 : (double) bridge->document->node_count;
    /* A truthy argument asks for the structural version (form.elements). */
    uint64_t version = argc > 0 && JS_ToBool(context, argv[0]) > 0
        ? bridge->dom_structure_version : bridge->dom_version;
    return JS_NewFloat64(context, (double) version * 16777216.0 + nodes);
}

JSValue js_dom_has_parser_form_owners(JSContext *context,
                                      JSValueConst this_value,
                                      int argc, JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    return JS_NewBool(
        context, bridge != NULL
            && document_has_parser_form_owners(bridge->document));
}

JS_RT_GUARDED_NATIVE(, js_dom_remove_attribute)(JSContext *context,
                                JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || argc < 2) return JS_FALSE;
    size_t name_length = 0;
    const char *name = JS_ToCStringLen(context, &name_length, argv[1]);
    if (name == NULL) return JS_EXCEPTION;
    /* All attribute-removal forms meet here, including borrowed native
       methods on the carrier. Its identity is not an author attribute. */
    if (document_shadow_attribute_protected(node, name, name_length)) {
        JS_FreeCString(context, name);
        return JS_FALSE;
    }
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    size_t old_value_length = 0;
    const lxb_char_t *old_value = NULL;
    bool existed = false;
    if (element->first_attr != NULL) {
        lxb_dom_attr_t *existing = lxb_dom_element_attr_by_name(
            element, (const lxb_char_t *) name, name_length);
        if (existing != NULL) {
            existed = true;
            old_value = lxb_dom_attr_value(existing, &old_value_length);
        }
    }
    bool relational_selector_sensitive =
        stylesheet_element_attribute_change_may_affect_has(
            bridge == NULL ? NULL : bridge->stylesheet, node,
            name, name_length,
            existed ? (old_value == NULL ? "" : (const char *) old_value)
                    : NULL,
            existed ? old_value_length : 0, NULL, 0);
    uint32_t changed_tokens[SCRIPT_MUTATION_TOKEN_LIMIT];
    size_t changed_token_count = 0;
    bool changed_tokens_exact = stylesheet_attribute_change_tokens(
        bridge == NULL ? NULL : bridge->stylesheet, name, name_length,
        existed ? (old_value == NULL ? "" : (const char *) old_value) : NULL,
        existed ? old_value_length : 0, NULL, 0, changed_tokens,
        SCRIPT_MUTATION_TOKEN_LIMIT, &changed_token_count);
    if (existed) {
        script_element_state_pin_parser_started(
            bridge, node, name, name_length);
    }
    JsRtGeometryAttributeWrite geometry_write;
    bool preserve_geometry = existed
        && js_rt_geometry_attribute_write_begin(
               bridge, node, name, name_length, &geometry_write);
    document_style_quiet_begin();
    lxb_status_t status = lxb_dom_element_remove_attribute(
        lxb_dom_interface_element(node), (const lxb_char_t *) name,
        name_length);
    document_style_quiet_end();
    bool preload_ok = true;
    if (existed && status == LXB_STATUS_OK) {
        if (bridge != NULL)
            bridge->mutation_hints = old_value_length == 0
                && bridge_mutation_name_equal(name, name_length,
                                              "data-tilefinch-focus")
                ? BRIDGE_MUTATION_FOCUS_EDGE : 0;
        bridge_mutated_with_relational(
            bridge, SCRIPT_MUTATION_ATTRIBUTE, node,
            name, name_length, relational_selector_sensitive,
            changed_tokens_exact ? changed_tokens : NULL,
            changed_token_count);
        if (preserve_geometry)
            js_rt_geometry_attribute_write_end(bridge, &geometry_write);
        if (node->local_name == LXB_TAG_IMG
            && (bridge_mutation_name_equal(name, name_length, "src")
                || bridge_mutation_name_equal(name, name_length, "srcset")
                || bridge_mutation_name_equal(name, name_length, "sizes")
                || bridge_mutation_name_equal(name, name_length, "crossorigin")))
            preload_ok = js_rt_image_preload_changed(bridge, node);
    }
    JS_FreeCString(context, name);
    return preload_ok ? JS_NewBool(context, status == LXB_STATUS_OK) : JS_EXCEPTION;
}

/* The end of the comment that starts at `at`, or `at` where none does. */
static size_t inline_comment_end(const char *style, size_t at, size_t end)
{
    if (end - at < 2u || style[at] != '/' || style[at + 1u] != '*') return at;
    for (size_t i = at + 2u; i + 1u < end; i++)
        if (style[i] == '*' && style[i + 1u] == '/') return i + 2u;
    return end;
}

/* One declaration of an inline style attribute. A `;` inside quotes,
   parentheses (`url(data:image/png;base64,...)`) or a comment does not end
   it, and comments around its name are no part of that. */
typedef struct {
    size_t start, end;             /* the whole declaration, without `;` */
    size_t name_start, name_end;   /* trimmed; name_end == start if none */
    size_t value_start, value_end; /* trimmed */
    bool has_colon;
} InlineDeclaration;

static bool inline_declaration_next(const char *style, size_t length,
                                    size_t *at, InlineDeclaration *out)
{
    if (style == NULL || *at >= length) return false;
    size_t start = *at, end = start;
    int parentheses = 0;
    char quote = '\0';
    while (end < length) {
        char character = style[end];
        if (quote != '\0') {
            if (character == quote && style[end - 1] != '\\') quote = '\0';
        } else if (character == '\'' || character == '"') {
            quote = character;
        } else if (character == '(') {
            parentheses++;
        } else if (character == ')' && parentheses > 0) {
            parentheses--;
        } else if (parentheses == 0) {
            if (character == ';') break;
            size_t past = inline_comment_end(style, end, length);
            if (past != end) {
                end = past;
                continue;
            }
        }
        end++;
    }
    size_t name = start;
    for (size_t past = 0; name < end; name = past) {
        past = isspace((unsigned char) style[name]) ? name + 1u
            : inline_comment_end(style, name, end);
        if (past == name) break;
    }
    size_t colon = name;
    while (colon < end && style[colon] != ':') colon++;
    InlineDeclaration declaration = {
        .start = start, .end = end,
        .name_start = name, .name_end = colon,
        .value_start = colon < end ? colon + 1 : end, .value_end = end,
        .has_colon = colon < end
    };
    for (size_t at_name = name; at_name < declaration.name_end; at_name++)
        if (inline_comment_end(style, at_name, colon) != at_name)
            declaration.name_end = at_name;
    while (declaration.name_end > declaration.name_start
           && isspace((unsigned char) style[declaration.name_end - 1]))
        declaration.name_end--;
    while (declaration.value_start < declaration.value_end
           && isspace((unsigned char) style[declaration.value_start]))
        declaration.value_start++;
    while (declaration.value_end > declaration.value_start
           && isspace((unsigned char) style[declaration.value_end - 1]))
        declaration.value_end--;
    *out = declaration;
    *at = end + (end < length);
    return true;
}

static bool inline_declaration_named(const char *style,
                                     const InlineDeclaration *declaration,
                                     const char *wanted, size_t wanted_length)
{
    if (!declaration->has_colon) return false;
    const char *name = style + declaration->name_start;
    size_t length = declaration->name_end - declaration->name_start;
    if (js_rt_property_name_equal(name, length, wanted, wanted_length))
        return true;
    char decoded[STYLE_CUSTOM_NAME_CAPACITY];
    return wanted_length > 2 && wanted[0] == '-' && wanted[1] == '-'
        && style_decode_custom_name(name, length, decoded)
        && strlen(decoded) == wanted_length
        && memcmp(decoded, wanted, wanted_length) == 0;
}

/* Whether `word` of `length` bytes stands in `list`, whose words are apart
   by single spaces with one at each end. */
static bool inline_word_listed(const char *list, const char *word,
                               size_t length)
{
    while (*list != '\0') {
        const char *end = strchr(++list, ' ');
        if (end == NULL) return false;
        if ((size_t) (end - list) == length
            && strncasecmp(list, word, length) == 0) return true;
        list = end;
    }
    return false;
}

typedef enum {
    INLINE_APART,
    /* Two names of one property. */
    INLINE_SAME,
    /* A shorthand or a flow-relative name beside what it may set. */
    INLINE_SHARED
} InlineRelation;

/* A property name asked for, and what names can share its value: those that
   start with one of `family`'s words, or with its own first word. */
typedef struct {
    const char *name, *family;
    size_t length, word;
    bool custom, shorthand;
} InlineName;

static bool inline_name_is_shorthand(const char *name, size_t length)
{
    for (size_t at = 0; at + 5u <= length; at++)
        if (strncasecmp(name + at, "inline", 6) == 0
            || strncasecmp(name + at, "block", 5) == 0
            || strncasecmp(name + at, "-start-", 7) == 0
            || strncasecmp(name + at, "-end-", 5) == 0) return true;
    return inline_word_listed(
        " border border-width border-style border-color border-top"
        " border-right border-bottom border-left border-image border-radius"
        " margin padding scroll-margin scroll-padding inset background"
        " background-position mask mask-position mask-border transition"
        " animation animation-range font font-variant font-synthesis flex"
        " flex-flow outline list-style columns column-rule text-decoration"
        " text-emphasis text-stroke text-wrap white-space overflow"
        " overscroll-behavior gap grid-gap grid-row-gap grid-column-gap"
        " contain-intrinsic-size place-items place-content place-self"
        " grid-area grid-row grid-column grid grid-template container"
        " position-try scroll-timeline margin-start margin-end margin-before"
        " margin-after padding-start padding-end padding-before padding-after"
        " border-start border-end border-before border-after ", name, length);
}

static size_t inline_name_word(const char *name, size_t length)
{
    const char *dash = memchr(name, '-', length);
    return dash == NULL ? length : (size_t) (dash - name);
}

/* `name` without what the engine reads through: a vendor prefix, or the
   first word of page-break-inside and its like. */
static void inline_name_unprefixed(const char **name, size_t *length)
{
    size_t prefix = *length > 8u && strncasecmp(*name, "-webkit-", 8) == 0 ? 8u
        : *length > 11u && strncasecmp(*name, "page-break-", 11) == 0 ? 5u : 0u;
    *name += prefix;
    *length -= prefix;
}

static InlineName inline_name(const char *name, size_t length)
{
    static const char *const families[] = {
        " top right bottom left inset ", " gap row column columns grid ",
        " width height inline block min max ", " align justify place ",
        " text white ", " font line ",
    };
    InlineName own = {
        .custom = length > 1u && name[0] == '-' && name[1] == '-'
    };
    if (own.custom || length == 0) return own;
    inline_name_unprefixed(&name, &length);
    own.name = name;
    own.length = length;
    own.word = inline_name_word(name, length);
    own.shorthand = inline_name_is_shorthand(name, length);
    for (size_t i = 0; own.family == NULL
         && i < sizeof(families) / sizeof(families[0]); i++)
        if (inline_word_listed(families[i], name, own.word))
            own.family = families[i];
    return own;
}

/* Whether `name` is the property `own` is, under this or another name. */
static bool inline_name_same(const InlineName *own, const char *name,
                             size_t length)
{
    static const char wrap[] = " word-wrap overflow-wrap ";
    if (own->length == 0) return false;
    inline_name_unprefixed(&name, &length);
    if (length == own->length) return strncasecmp(name, own->name, length) == 0;
    return (length == 9u || length == 13u)
        && inline_word_listed(wrap, name, length)
        && inline_word_listed(wrap, own->name, own->length);
}

static InlineRelation inline_name_relation(const InlineName *own,
                                           const char *name, size_t length)
{
    if (own->length == 0) return INLINE_APART;
    if (inline_name_same(own, name, length)) return INLINE_SAME;
    inline_name_unprefixed(&name, &length);
    size_t word = inline_name_word(name, length);
    if (word == 0) return INLINE_APART;
    bool family = own->family != NULL
        ? inline_word_listed(own->family, name, word)
        : word == own->word && strncasecmp(name, own->name, word) == 0;
    return family && (own->shorthand || inline_name_is_shorthand(name, length))
        ? INLINE_SHARED : INLINE_APART;
}

/* __tilefinchStyleGet(handle, name, sole) -> the text declared for a
   property, "" without one. With `sole` the answer is null where other
   declarations take part in it: then only the whole block tells. */
JS_RT_GUARDED_NATIVE(, js_style_get)(JSContext *context, JSValueConst this_value,
                     int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL) return JS_NewString(context, "");
    size_t wanted_length = 0;
    const char *wanted = argc == 1 ? NULL
        : JS_ToCStringLen(context, &wanted_length, argv[1]);
    if (argc != 1 && !wanted) return JS_EXCEPTION;
    size_t style_length = 0;
    const char *style = document_attribute(node, "style", &style_length);
    /* Only InlineStyle.write() omits the property name. The probe must
       not occupy a name observable through getPropertyValue(). */
    if (argc == 1) {
        if (style == NULL || style_length < 10u) return JS_FALSE;
        bool has_word = false;
        for (size_t i = 0; i + 9u <= style_length; i++) {
            if ((style[i] == 'r' || style[i] == 'R')
                && strncasecmp(style + i, "ransition", 9u) == 0) {
                has_word = true;
                break;
            }
        }
        if (!has_word) return JS_FALSE;
        InlineDeclaration declaration;
        bool has_dur = false, has_short = false;
        for (size_t at = 0;
             inline_declaration_next(style, style_length, &at, &declaration);) {
            if (!declaration.has_colon) continue;
            bool non_empty = declaration.value_end > declaration.value_start;
            if (inline_declaration_named(style, &declaration,
                                         "transition-duration", 19u))
                has_dur = non_empty;
            else if (inline_declaration_named(style, &declaration,
                                              "transition", 10u))
                has_short = non_empty;
        }
        return JS_NewBool(context, has_dur || has_short);
    }
    /* The last declaration of a name wins, as in the cascade. The raw
       value keeps any !important; script strips the priority itself. */
    size_t value_start = 0, value_end = 0;
    bool found = false, shared = false;
    bool sole = argc > 2 && JS_ToBool(context, argv[2]) > 0;
    InlineName own = inline_name(wanted, sole ? wanted_length : 0);
    InlineDeclaration declaration;
    for (size_t at = 0; !shared
         && inline_declaration_next(style, style_length, &at, &declaration);) {
        if (!inline_declaration_named(style, &declaration,
                                      wanted, wanted_length)) {
            InlineRelation relation = !declaration.has_colon
                ? INLINE_APART : inline_name_relation(
                    &own, style + declaration.name_start,
                    declaration.name_end - declaration.name_start);
            shared = relation == INLINE_SHARED;
            if (relation != INLINE_SAME) continue;
        }
        /* An earlier important declaration outranks this one. */
        if (sole && found && memchr(style + value_start, '!',
                                    value_end - value_start) != NULL)
            shared = true;
        value_start = declaration.value_start;
        value_end = declaration.value_end;
        found = true;
    }
    JSValue result = shared ? JS_NULL : found
        ? JS_NewStringLen(context, style + value_start,
                          value_end - value_start)
        : JS_NewString(context, "");
    JS_FreeCString(context, wanted);
    return result;
}

typedef struct {
    DomBridge *bridge;
    JSContext *context;
    JSValue list;
    uint32_t count;
    /* A step wrote a property that can show or hide an element. */
    bool display;
} MotionEvents;

/* What animations change is restyled as a write of the element's style
   attribute is: one record a property, or one for all when there are many or
   they fall on a generated box. */
static void motion_changed(void *context, lxb_dom_node_t *node,
                           PseudoElement pseudo, const char *text,
                           size_t length)
{
    enum { NAMED = 4 };
    DomBridge *bridge = ((MotionEvents *) context)->bridge;
    const char *names[NAMED];
    size_t lengths[NAMED];
    unsigned count = 0;
    if (length == 0) return;
    for (size_t at = 0; at < length && count <= NAMED; count++) {
        const char *colon = memchr(text + at, ':', length - at);
        const char *end = memchr(text + at, ';', length - at);
        if (colon == NULL || end == NULL || end < colon) count = NAMED;
        if (count < NAMED) {
            names[count] = text + at;
            lengths[count] = (size_t) (colon - (text + at));
        }
        at = end == NULL ? length : (size_t) (end - text) + 1u;
    }
    bool display = count > NAMED;
    for (unsigned i = 0; !display && i < count; i++)
        display = (lengths[i] == 7u && memcmp(names[i], "display", 7u) == 0)
            || (lengths[i] > 2u && memcmp(names[i], "--", 2u) == 0);
    if (display) ((MotionEvents *) context)->display = true;
    bool whole = count > NAMED || pseudo != PSEUDO_NONE;
    for (unsigned i = 0; i < (whole ? 1u : count); i++)
        bridge_mutated_with_relational(
            bridge, SCRIPT_MUTATION_INLINE_STYLE, node,
            whole ? NULL : names[i], whole ? 0 : lengths[i], false, NULL, 0);
}

static bool motion_rendered(void *context, lxb_dom_node_t *node)
{
    return js_rt_bridge_node_shown(((MotionEvents *) context)->bridge, node);
}

static bool motion_event(void *context, const StyleAnimationEvent *event)
{
    MotionEvents *events = context;
    JSContext *js = events->context;
    int64_t handle = js_rt_bridge_register_node(events->bridge, event->node);
    if (handle <= 0) return false;
    JSValue values[] = {
        JS_NewInt32(js, event->type), JS_NewInt64(js, handle),
        JS_NewInt32(js, event->pseudo), JS_NewString(js, event->name),
        JS_NewFloat64(js, event->elapsed), JS_NewFloat64(js, event->when)
    };
    bool stored = true;
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        if (stored)
            stored = js_rt_define_index(js, events->list, events->count++,
                                        values[i]) >= 0;
        else JS_FreeValue(js, values[i]);
    }
    return stored;
}

/* __tilefinchMotionAdvance(now, deliver, iterations): moves the document's
   CSS animations to `now` -> [wait, then for each event its type, element
   handle, pseudo-element, animation name, elapsed time and due time]. `wait`
   is the milliseconds until the next call is worth it, or negative. */
JSValue js_rt_motion_advance(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    double now = 0.0;
    if (argc < 3)
        return JS_ThrowTypeError(context, "motion advance requires time and flags");
    if (JS_ToFloat64(context, &now, argv[0]) < 0)
        return JS_EXCEPTION;
    MotionEvents events = {
        .bridge = bridge, .context = context,
        .list = JS_NewArray(context), .count = 1u
    };
    if (JS_IsException(events.list)) return events.list;
    if (js_rt_define_index(context, events.list, 0,
                           JS_NewFloat64(context, -1.0)) < 0) {
        JS_FreeValue(context, events.list);
        return JS_EXCEPTION;
    }
    double wait = -1.0;
    if (bridge != NULL && bridge->document != NULL
        && bridge->document->html != NULL && bridge->stylesheet != NULL) {
        StyleAnimationService service = {
            .now = now, .deliver = JS_ToBool(context, argv[1]) > 0,
            .iterations = JS_ToBool(context, argv[2]) > 0,
            .generation = js_rt_bridge_shown_generation(bridge),
            .context = &events, .rendered = motion_rendered,
            .changed = motion_changed, .event = motion_event
        };
        wait = style_animations_service(
            document_animations(lxb_dom_interface_node(bridge->document->html)),
            bridge->stylesheet, &service);
        /* No page code has run since the generation was read. */
        if (!events.display) js_rt_bridge_keep_shown_generation(bridge);
        if (JS_HasException(context)) {
            JS_FreeValue(context, events.list);
            return JS_EXCEPTION;
        }
    }
    if (js_rt_define_index(context, events.list, 0,
                           JS_NewFloat64(context, wait)) < 0) {
        JS_FreeValue(context, events.list);
        return JS_EXCEPTION;
    }
    return events.list;
}

static size_t inline_declaration_write(char *text, size_t used,
                                       const char *name, size_t name_length,
                                       const char *value, size_t value_length)
{
    if (used != 0) text[used++] = ' ';
    memcpy(text + used, name, name_length); used += name_length;
    text[used++] = ':';
    text[used++] = ' ';
    memcpy(text + used, value, value_length); used += value_length;
    text[used++] = ';';
    return used;
}

/* The longest style attribute a script's property writes may build. It
   holds one long picture address (STYLE_IMAGE_LONG_URL_CAPACITY) beside
   other declarations. */
#define INLINE_STYLE_WRITE_LIMIT (64u * 1024u)

/* __tilefinchStyleSet(handle, name, value, inPlace) writes one declaration
   of the style attribute, or the whole of it for an empty name. The
   declaration goes last, where no earlier one outranks it. With `inPlace` it
   goes where the property already stands, unless another declaration shares
   its value; the answer is null, and nothing written, where such a neighbour
   needs the block to be written anew: it is important, or a shorthand still
   gives what the property loses. */
JS_RT_GUARDED_NATIVE(, js_style_set)(JSContext *context, JSValueConst this_value,
                     int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT || argc < 3)
        return JS_FALSE;
    size_t wanted_length = 0, value_length = 0;
    const char *wanted = JS_ToCStringLen(context, &wanted_length, argv[1]);
    if (wanted == NULL) return JS_EXCEPTION;
    const char *value = JS_ToCStringLen(context, &value_length, argv[2]);
    if (value == NULL) {
        JS_FreeCString(context, wanted);
        return JS_EXCEPTION;
    }
    if (wanted_length > 96 || value_length >= INLINE_STYLE_WRITE_LIMIT) {
        JS_FreeCString(context, wanted);
        JS_FreeCString(context, value);
        return JS_FALSE;
    }
    size_t old_length = 0;
    const char *old = document_attribute(node, "style", &old_length);
    char local[1024];
    char *updated = local;
    /* Every kept declaration is written as "name: value;" after a space:
       up to three bytes more than it had. */
    InlineDeclaration declaration;
    bool in_place = argc > 3 && JS_ToBool(context, argv[3]) > 0;
    bool shared = false, related = false;
    InlineName own = inline_name(wanted, in_place ? wanted_length : 0);
    size_t used = 0, needed = value_length + wanted_length + 8u;
    for (size_t at = 0; wanted_length != 0
         && inline_declaration_next(old, old_length, &at, &declaration);) {
        needed += 3u;
        if (!in_place || !declaration.has_colon) continue;
        const char *name = old + declaration.name_start;
        size_t name_length = declaration.name_end - declaration.name_start;
        if (inline_declaration_named(old, &declaration, "all", 3u))
            shared = true;
        else if (inline_name_relation(&own, name, name_length)
                 == INLINE_SHARED)
            shared = related = true;
    }
    if (related && (value_length == 0
                    || memchr(old, '!', old_length) != NULL)) {
        JS_FreeCString(context, value);
        JS_FreeCString(context, wanted);
        return JS_NULL;
    }
    if (shared) in_place = false;
    if (needed > INLINE_STYLE_WRITE_LIMIT
        || old_length > INLINE_STYLE_WRITE_LIMIT - needed)
        goto style_too_large;
    needed += old_length;
    if (needed > sizeof(local)) {
        updated = bridge == NULL ? NULL : budget_malloc_category(
            bridge->budget, BUDGET_CATEGORY_DOM, needed);
        if (updated == NULL) goto style_too_large;
    }
    if (wanted_length == 0) {
        memcpy(updated, value, value_length);
        used = value_length;
    } else {
        bool written = value_length == 0;
        for (size_t at = 0;
             inline_declaration_next(old, old_length, &at, &declaration);) {
            if (declaration.name_end == declaration.name_start) continue;
            /* Text that is no declaration can be a part of a comment. */
            if (!declaration.has_colon) {
                size_t span = declaration.end - declaration.start;
                memcpy(updated + used, old + declaration.start, span);
                used += span;
                updated[used++] = ';';
                continue;
            }
            if (inline_declaration_named(old, &declaration,
                                         wanted, wanted_length)
                || inline_name_same(
                    &own, old + declaration.name_start,
                    declaration.name_end - declaration.name_start)) {
                if (!in_place || written) continue;
                used = inline_declaration_write(
                    updated, used, wanted, wanted_length, value, value_length);
                written = true;
                continue;
            }
            used = inline_declaration_write(
                updated, used, old + declaration.name_start,
                declaration.name_end - declaration.name_start,
                old + declaration.value_start,
                declaration.value_end - declaration.value_start);
        }
        if (!written)
            used = inline_declaration_write(
                updated, used, wanted, wanted_length, value, value_length);
    }
    updated[used] = '\0';
    /* A CSSOM assignment of the existing declaration is not a DOM write.
       Require existing CSSOM provenance too: an equal string can otherwise
       newly authorize an inline style blocked by the document policy. */
    if (old != NULL && old_length == used && memcmp(old, updated, used) == 0
        && document_style_attribute_cssom_authorized(node)) {
        if (updated != local) budget_free(bridge->budget, updated);
        JS_FreeCString(context, value);
        JS_FreeCString(context, wanted);
        return JS_TRUE;
    }
    /* CSSOM changes the style attribute, not a selector-visible attribute
       named after the property. Preserve :has([style]) invalidation while
       allowing unrelated :has() rules to keep ancestor/sibling caches. The
       old attribute storage is valid only before the DOM setter below. */
    bool relational = stylesheet_attribute_change_may_affect_has(
        bridge == NULL ? NULL : bridge->stylesheet, "style", 5,
        old, old_length, updated, used);
    bool preserve_geometry = false;
    if (wanted_length == 7 && strncasecmp(wanted, "opacity", 7) == 0
        && document_style_attribute_cssom_authorized(node)) {
        char *end = NULL;
        float number = value_length == 0 ? 0.0f : strtof(value, &end);
        if (end != NULL && *end == '%') end++;
        while (end != NULL && isspace((unsigned char) *end)) end++;
        /* A numeric value cannot splice another declaration into this
           serializer. Other CSS syntax keeps the conservative path. */
        if (value_length == 0 || (end != value && isfinite(number)
            && end == value + value_length))
            preserve_geometry = js_rt_geometry_opacity_write_begin(bridge, node);
    }
    bool preserve_hidden_geometry = !preserve_geometry
        && js_rt_geometry_hidden_write_begin(bridge, node, relational);
    lxb_status_t status;
    document_style_quiet_begin();
    status = lxb_dom_element_set_attribute(
        lxb_dom_interface_element(node), (const lxb_char_t *) "style", 5,
        (const lxb_char_t *) updated, used) == NULL
        ? LXB_STATUS_ERROR : LXB_STATUS_OK;
    document_style_quiet_end();
    if (status == LXB_STATUS_OK) {
        /* Sparse properties written here reach the sheet's presence
           summary when style resolution reads the attribute
           (style_sparse_note_inline). */
        document_style_attribute_set_cssom_authorized(node, true);
        bridge_mutated_with_relational(
            bridge, SCRIPT_MUTATION_INLINE_STYLE, node, wanted, wanted_length,
            relational, NULL, 0);
        if (preserve_geometry) js_rt_geometry_opacity_write_end(bridge);
        else if (preserve_hidden_geometry)
            js_rt_geometry_hidden_write_end(bridge);
    }
    if (updated != local) budget_free(bridge->budget, updated);
    JS_FreeCString(context, value);
    JS_FreeCString(context, wanted);
    return JS_NewBool(context, status == LXB_STATUS_OK);

style_too_large:
    JS_FreeCString(context, value);
    JS_FreeCString(context, wanted);
    return JS_FALSE;
}

static ScriptMutationKind bridge_child_mutation_kind(
    DomBridge *bridge, lxb_dom_node_t *parent, lxb_dom_node_t *child)
{
    if (bridge != NULL && bridge->document != NULL
        && bridge->document->html != NULL && child != NULL
        && child->ns == LXB_NS_HTML && child->local_name == LXB_TAG_SCRIPT
        && parent != NULL
        /* The live <head>: lexbor's cached pointer can name one script
           has detached (document_head_node). */
        && parent == document_head_node(bridge->document)
        && (child->parent == NULL || child->parent == parent)) {
        /* Keep the head's :empty state invariant as well. A sibling element
           guarantees nonemptiness before and after the move/removal. Bound
           this optional optimization independently of document size. */
        lxb_dom_node_t *sibling = parent->first_child;
        for (unsigned i = 0; sibling != NULL && i < 64;
             i++, sibling = sibling->next) {
            if (sibling != child && sibling->type == LXB_DOM_NODE_TYPE_ELEMENT)
                return SCRIPT_MUTATION_HEAD_SCRIPT;
        }
    }
    return SCRIPT_MUTATION_CHILD_LIST;
}

/* Record the connected parent a removed or moved child left, on the most
   recent record for (kind, node) whether it was new or coalesced. */
static void bridge_mutation_note_scope(
    DomBridge *bridge, ScriptMutationKind kind, const lxb_dom_node_t *node,
    lxb_dom_node_t *scope, bool last)
{
    ScriptMutationJournal *journal = bridge->mutations;
    if (scope == NULL || scope->type == LXB_DOM_NODE_TYPE_DOCUMENT
        || journal == NULL) return;
    for (size_t reverse = mutation_previous(journal, node, 0); reverse;
         reverse = mutation_previous(journal, node, reverse)) {
        ScriptMutationRecord *record = &journal->records[reverse - 1];
        if (record->kind != kind || record->node != node) continue;
        if (record->scope == NULL) {
            record->scope = scope;
            record->removed_last = last;
            record->reuse_applied = false;
        }
        return;
    }
}

/* Whether connected `node` has no later element sibling (bounded). */
static bool bridge_node_is_last_element(const lxb_dom_node_t *node)
{
    unsigned visited = 0;
    for (const lxb_dom_node_t *later = node->next; later != NULL;
         later = later->next) {
        if (later->type == LXB_DOM_NODE_TYPE_ELEMENT || ++visited > 64u)
            return false;
    }
    return true;
}

/* Journals the removal of connected `node` from its parent, classifying
   its subtree while it is still connected (bridge_mutated() ignores
   detached construction trees). */
static void bridge_note_removal(DomBridge *bridge, lxb_dom_node_t *node)
{
    /* The removed tree's rooted event state may move to its wrappers. */
    js_dom_bridge_event_state_splitting(bridge, node->parent);
    bridge_arm_wrapper_sweep(bridge);
    bridge_leave_top_layer(bridge, node, false, false);
    BridgeMutationResourceFlags removed_resources =
        bridge_mutation_resource_subtree(bridge->document, node);
    ScriptMutationKind removal_kind =
        bridge_child_mutation_kind(bridge, node->parent, node);
    /* Classified while attached, as bridge_mutated does, unless an earlier
       write in the turn changed the subtree since. */
    uint64_t has_entries = UINT64_MAX;
    uint32_t has_serial = 0;
    bool relational = stylesheet_tree_change_has_entries(
        bridge->stylesheet, node, node->parent, &has_entries, &has_serial);
    if (has_serial != 0 && bridge_journal_reaches_subtree(bridge, node, true)) {
        relational = true;
        has_entries = UINT64_MAX;
        has_serial = 0;
    }
    bridge_mutated_summarized(bridge, removal_kind, node, NULL, 0, relational,
                              NULL, 0, has_entries, has_serial);
    bridge_mutation_note_scope(bridge, removal_kind, node, node->parent,
                               bridge_node_is_last_element(node));
    ScriptMutationJournal *journal = (removed_resources
            & (BRIDGE_MUTATION_RESOURCE_IMAGE
               | BRIDGE_MUTATION_RESOURCE_STYLESHEET)) != 0
        ? js_rt_bridge_journal(bridge) : NULL;
    if (journal != NULL
        && (removed_resources & (BRIDGE_MUTATION_RESOURCE_IMAGE
                                 | BRIDGE_MUTATION_RESOURCE_STYLESHEET)) != 0) {
        journal->resource_rebuild_required = true;
        if ((removed_resources & BRIDGE_MUTATION_RESOURCE_IMAGE) != 0)
            journal->image_rebuild_required = true;
        if ((removed_resources & BRIDGE_MUTATION_RESOURCE_STYLESHEET) != 0)
            journal->stylesheet_rebuild_required = true;
        journal->image_resource_scan_required = false;
        if (tilefinch_trace_mutation_policy()) {
            size_t name_length = 0;
            const char *name = document_element_name(node, &name_length);
            fprintf(stderr, "tilefinch: mutation-policy removal node=%.*s "
                    "flags=%u connected=%d\n", (int) name_length,
                    name == NULL ? "" : name, (unsigned) removed_resources,
                    (int) bridge_node_is_connected(node));
        }
    }
}

/* What a connected node about to move leaves behind. */
typedef struct {
    /* Journaled as a removal: it moves under a detached parent. */
    bool departed;
    /* It moves within the page: the :has() entries its old position can
       move (stylesheet_tree_change_has_entries), probed before the move. */
    bool probed;
    bool relational;
    uint64_t has_entries;
    uint32_t has_serial;
} BridgeDeparture;

/* A connected node about to move under a detached parent leaves the live
   page: journal it as the removal it is, before the move. One moving
   within the page has its old position probed now, for the record the
   move makes. */
static BridgeDeparture bridge_note_departure(DomBridge *bridge,
                                             lxb_dom_node_t *parent,
                                             lxb_dom_node_t *node)
{
    BridgeDeparture departure = {0};
    if (bridge == NULL || node == NULL || node->parent == NULL) return departure;
    if (!bridge_node_is_connected(node)) {
        if (node->parent != parent)
            js_dom_bridge_event_state_splitting(bridge, node->parent);
        return departure;
    }
    if (!bridge_node_is_connected(parent)) {
        bridge_note_removal(bridge, node);
        departure.departed = true;
        return departure;
    }
    bridge_leave_top_layer(bridge, node, false, true);
    departure.probed = true;
    departure.relational = stylesheet_tree_change_has_entries(
        bridge->stylesheet, node, node->parent, &departure.has_entries,
        &departure.has_serial);
    if (departure.has_serial != 0
        && bridge_journal_reaches_subtree(bridge, node, true)) {
        departure.relational = true;
        departure.has_serial = 0;
    }
    return departure;
}

static void bridge_child_inserted(
    DomBridge *bridge, ScriptMutationKind kind, lxb_dom_node_t *node,
    bool was_detached, lxb_dom_node_t *old_parent,
    BridgeDeparture departure)
{
    /* Lexbor's inserted callback visits every descendant of a moved tree.
       Reset only the actual insertion parent, not a style's unchanged Text
       descendants when its owner disconnects/reconnects. */
    if (node != NULL) document_cssom_sheet_reset(node->parent);
    document_cssom_enable_subtree(bridge->document, node);
    /* A successful move into a detached construction tree still removes
       content from the live page: journaled as a removal before the move
       (bridge_note_departure), or, unclassified, as its old owner's. */
    if (!was_detached && !bridge_node_is_connected(node)) {
        if (!departure.departed)
            bridge_mutated(bridge, SCRIPT_MUTATION_UNKNOWN, old_parent,
                           NULL, 0);
        return;
    }
    size_t before = bridge->mutations == NULL ? 0 : bridge->mutations->count;
    /* A move also changed the parent it left, which the classification
       of the new position does not see: a <textarea>'s text was its value. */
    if (!was_detached && old_parent != NULL
        && old_parent->local_name == LXB_TAG_TEXTAREA)
        bridge->mutation_hints |= BRIDGE_MUTATION_TOUCHES_CONTROLS;
    /* The select it left chooses again. */
    if (!was_detached && style_choice_root(old_parent) != NULL)
        js_rt_bridge_computed_style_note_mutation(
            bridge, SCRIPT_MUTATION_INNER_HTML,
            script_mutation_effects(SCRIPT_MUTATION_INNER_HTML, NULL, 0),
            old_parent, NULL, 0, false, NULL, 0);
    if (was_detached) {
        bridge_mutated(bridge, kind, node, NULL, 0);
    } else if (departure.probed && node->parent != NULL) {
        /* Both positions probed: the old one before the move, the new one
           now. */
        uint64_t entries = UINT64_MAX;
        uint32_t serial = 0;
        bool relational = stylesheet_tree_change_has_entries(
            bridge->stylesheet, node, node->parent, &entries, &serial);
        if (serial == 0 || serial != departure.has_serial) {
            entries = UINT64_MAX;
            serial = 0;
        } else {
            entries |= departure.has_entries;
        }
        bridge_mutated_summarized(bridge, kind, node, NULL, 0,
                                  relational || departure.relational, NULL,
                                  0, entries, serial);
    } else {
        bridge_mutated_with_relational(bridge, kind, node, NULL, 0, true,
                                       NULL, 0);
    }
    /* A prior removal/move of this node must win over a later re-insertion.
       Only a newly recorded child mutation can start a transient probe. */
    if ((kind == SCRIPT_MUTATION_CHILD_LIST || kind == SCRIPT_MUTATION_HEAD_SCRIPT)
        && bridge->mutations != NULL && bridge->mutations->count > before) {
        bridge->mutations->records[before].inserted_from_detached =
            was_detached;
        if (was_detached) {
            bridge->mutations->records[before].effects |=
                SCRIPT_MUTATION_EFFECT_INSERTED;
            bridge->mutations->effects |= SCRIPT_MUTATION_EFFECT_INSERTED;
        }
    }
    if (!was_detached)
        bridge_mutation_note_scope(bridge, kind, node, old_parent, false);
}

JS_RT_GUARDED_NATIVE(, js_dom_append)(JSContext *context, JSValueConst this_value,
                      int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *parent = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    lxb_dom_node_t *child = argc > 1
        ? js_rt_bridge_node_arg(context, bridge, argv[1]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (parent == NULL || child == NULL || parent == child) return JS_FALSE;
    ScriptMutationKind kind = bridge_child_mutation_kind(bridge, parent, child);
    bool was_detached = !bridge_node_is_connected(child);
    lxb_dom_node_t *old_parent = child->parent;
    BridgeDeparture departure = bridge_note_departure(bridge, parent, child);
    js_dom_bridge_event_state_joining(bridge, parent, child);
    document_style_quiet_begin();
    lxb_dom_exception_code_t status = lxb_dom_node_append_child(parent, child);
    document_style_quiet_end();
    if (status == LXB_DOM_EXCEPTION_OK) {
        bridge_child_inserted(bridge, kind, child, was_detached, old_parent,
                              departure);
    }
    return JS_NewBool(context, status == LXB_DOM_EXCEPTION_OK);
}

JS_RT_GUARDED_NATIVE(, js_dom_prepare_dynamic_subtree)(JSContext *context,
                                       JSValueConst this_value,
                                       int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *parent = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (parent == NULL) return JS_FALSE;
    /* (parent, first[, last]): the siblings an insertion just added. */
    lxb_dom_node_t *first = argc > 1
        ? js_rt_bridge_node_arg(context, bridge, argv[1]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    lxb_dom_node_t *last = argc > 2
        ? js_rt_bridge_node_arg(context, bridge, argv[2]) : first;
    if (JS_HasException(context)) return JS_EXCEPTION;
    return JS_NewBool(
        context,
        js_rt_dynamic_prepare_insertion(context, parent, first, last) >= 0);
}

JS_RT_GUARDED_NATIVE(, js_dom_insert_before)(JSContext *context,
                             JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *parent = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    lxb_dom_node_t *node = argc > 1
        ? js_rt_bridge_node_arg(context, bridge, argv[1]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    lxb_dom_node_t *child = argc > 2
        ? js_rt_bridge_node_arg(context, bridge, argv[2]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (parent == NULL || node == NULL || child == NULL
        || node == parent) return JS_FALSE;
    /* The DOM pre-insert algorithm validates ancestry and reference-child
       ownership before detaching an existing node.  Calling Lexbor's raw
       list primitive here used to make insertBefore differ from appendChild:
       it could corrupt a tree for ancestor cycles, and it rejected the
       standards-defined insertBefore(node, node) no-op. */
    ScriptMutationKind kind = bridge_child_mutation_kind(bridge, parent, node);
    bool was_detached = !bridge_node_is_connected(node);
    lxb_dom_node_t *old_parent = node->parent;
    BridgeDeparture departure = bridge_note_departure(bridge, parent, node);
    js_dom_bridge_event_state_joining(bridge, parent, node);
    document_style_quiet_begin();
    lxb_dom_exception_code_t status = lxb_dom_node_insert_before_spec(
        parent, node, child);
    document_style_quiet_end();
    if (status == LXB_DOM_EXCEPTION_OK) {
        bridge_child_inserted(bridge, kind, node, was_detached, old_parent,
                              departure);
    }
    return JS_NewBool(context, status == LXB_DOM_EXCEPTION_OK);
}

JSValue js_dom_remove(JSContext *context, JSValueConst this_value,
                      int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
                           ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (node == NULL || node->parent == NULL) return JS_FALSE;
    bridge_note_removal(bridge, node);
    document_style_quiet_begin();
    lxb_dom_node_remove(node);
    document_style_quiet_end();
    return JS_TRUE;
}

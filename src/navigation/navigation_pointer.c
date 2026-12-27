/* The elements :hover and :active match: the one under the pointer and all
   that hold it, marked by an attribute page script never sees. Part of the
   navigation owner (src/navigation/navigation_internal.h). */

#include "navigation/navigation_internal.h"

#define NAVIGATION_POINTER_CHAIN_LIMIT 512u

static const char *const navigation_pointer_markers[2] = {
    STYLE_HOVER_MARKER, STYLE_ACTIVE_MARKER
};

static bool navigation_pointer_marked(lxb_dom_node_t *node, const char *marker)
{
    return document_attribute(node, marker, NULL) != NULL;
}

static bool navigation_pointer_write(lxb_dom_node_t *node, const char *marker,
                                     bool on)
{
    document_style_quiet_begin();
    bool written = on
        ? lxb_dom_element_set_attribute(
              lxb_dom_interface_element(node), (const lxb_char_t *) marker,
              strlen(marker), (const lxb_char_t *) "", 0) != NULL
        : lxb_dom_element_remove_attribute(
              lxb_dom_interface_element(node), (const lxb_char_t *) marker,
              strlen(marker)) == LXB_STATUS_OK;
    document_style_quiet_end();
    return written;
}

/* The element itself or the nearest one around it. */
static lxb_dom_node_t *navigation_pointer_element(lxb_dom_node_t *node)
{
    while (node != NULL && (node->type != LXB_DOM_NODE_TYPE_ELEMENT
                            || document_node_is_shadow_carrier(node)))
        node = document_flat_parent(node);
    return node;
}

static lxb_dom_node_t *navigation_pointer_parent(lxb_dom_node_t *node)
{
    return navigation_pointer_element(document_flat_parent(node));
}

/* An element whose state a rule reads has changed. */
static void navigation_pointer_note(NavigationSession *session,
                                    lxb_dom_node_t *node, const char *marker)
{
    if (session->page.runtime != NULL) {
        script_runtime_note_pointer_marker(session->page.runtime, node,
                                           marker);
        return;
    }
    document_style_changed();
    layout_reuse_cache_invalidate_node(session->page.layout_reuse, node,
                                       false);
}

/* Takes the markers off everything: script moved or removed part of the
   marked chain, so its elements are no longer found from its innermost one.
   Returns whether a rule may have read any. */
static bool navigation_pointer_sweep(NavigationSession *session,
                                     const char *marker)
{
    bool noted = false;
    lxb_dom_node_t *root = lxb_dom_interface_node(session->page.document.html);
    lxb_dom_node_t *node = root;
    for (size_t visited = 0; node != NULL
         && visited < NAVIGATION_DOM_TRAVERSAL_NODE_LIMIT; visited++) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && navigation_pointer_marked(node, marker)) {
            (void) navigation_pointer_write(node, marker, false);
            navigation_pointer_note(session, node, marker);
            noted = true;
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        node = node == root ? NULL : node->next;
    }
    return noted;
}

bool navigation_pointer_states_used(const NavigationSession *session)
{
    return session != NULL && session->page.loaded
        && (session->page.stylesheet.has_pointer_rules
            || (session->page.pointer_marks[0].count
                | session->page.pointer_marks[1].count) != 0);
}

bool navigation_set_pointer_state(NavigationSession *session,
                                  lxb_dom_node_t *node, bool active)
{
    if (!navigation_pointer_states_used(session)
        || session->page.document.html == NULL) return true;
    ScriptRuntime *runtime = session->page.runtime;
    Stylesheet *sheet = &session->page.stylesheet;
    NavigationPointerMark *mark = &session->page.pointer_marks[active];
    const char *marker = navigation_pointer_markers[active];
    node = sheet->has_pointer_rules ? navigation_pointer_element(node) : NULL;
    lxb_dom_node_t *old = mark->count == 0 ? NULL
        : runtime == NULL ? mark->node
        : mark->handle == 0 ? NULL
        : script_runtime_node_handle_resolve(runtime, mark->handle);
    if (old == node && (node != NULL || mark->count == 0)) return true;

    bool noted = false;
    size_t reached = 0;
    for (lxb_dom_node_t *at = old; at != NULL
         && reached < NAVIGATION_POINTER_CHAIN_LIMIT;
         at = navigation_pointer_parent(at))
        if (navigation_pointer_marked(at, marker)) reached++;
    if (reached != mark->count) {
        /* The rest of the old chain, wherever it is now. */
        for (lxb_dom_node_t *at = old; at != NULL;
             at = navigation_pointer_parent(at))
            if (navigation_pointer_marked(at, marker))
                (void) navigation_pointer_write(at, marker, false);
        if (old != NULL) navigation_pointer_note(session, old, marker);
        noted = navigation_pointer_sweep(session, marker) || old != NULL;
        mark->count = 0;
        old = NULL;
    }

    /* The chains share what holds both ends. */
    lxb_dom_node_t *shared = node;
    while (shared != NULL && !navigation_pointer_marked(shared, marker))
        shared = navigation_pointer_parent(shared);
    /* The topmost element of each part whose state a rule asks: what it
       changes is inside that element or follows it. A rule may ask two
       states of one chain, so each part is asked while all of it is marked. */
    lxb_dom_node_t *left = NULL, *entered = NULL;
    for (lxb_dom_node_t *at = old; at != NULL && at != shared;
         at = navigation_pointer_parent(at))
        if (stylesheet_pointer_state_selects(sheet, at, active)) left = at;
    for (lxb_dom_node_t *at = old; at != NULL && at != shared;
         at = navigation_pointer_parent(at))
        if (navigation_pointer_marked(at, marker)
            && navigation_pointer_write(at, marker, false)) mark->count--;
    for (lxb_dom_node_t *at = node; at != NULL && at != shared
         && mark->count < NAVIGATION_POINTER_CHAIN_LIMIT;
         at = navigation_pointer_parent(at))
        if (navigation_pointer_write(at, marker, true)) mark->count++;
    for (lxb_dom_node_t *at = node; at != NULL && at != shared;
         at = navigation_pointer_parent(at))
        if (stylesheet_pointer_state_selects(sheet, at, active)) entered = at;
    mark->node = runtime == NULL ? node : NULL;
    mark->handle = runtime == NULL || node == NULL ? 0
        : script_runtime_node_weak_handle(runtime, node);

    if (left != NULL) navigation_pointer_note(session, left, marker);
    if (entered != NULL) navigation_pointer_note(session, entered, marker);
    if (!noted && left == NULL && entered == NULL) return true;
    if (runtime != NULL) return navigation_settle_same_document_events(session);
    layout_reuse_cache_flush_invalidations(session->page.layout_reuse);
    session->page.image_reveal_armed = true;
    session->page.image_reveal_look = true;
    return document_refresh(&session->page.document)
        && navigation_relayout(session);
}

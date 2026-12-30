/* Relayout: image refresh, provisional and complete layouts, hidden
   mutations, navigation_relayout and its static fallback, scroll
   anchoring and the user CSS transaction. Part of the navigation
   owner (src/navigation/navigation_internal.h). */

#include "navigation/navigation_internal.h"
#include "navigation/navigation_probes.h"
#include "style_mutation.h"

static NavigationUserCssTransaction *navigation_apply_presentation_css_begin(
    NavigationSession *session, const char *css, size_t length,
    bool allow_author_fallback, const ViewportContext *viewport,
    unsigned zoom_percent, NavigationPresentationMode mode);

/* Re-sample the retained CSS against the current DOM. A refused replacement
   must leave the published layout and its applied sources intact. */
static bool navigation_resample_author_styles(NavigationSession *session)
{
    NavigationUserCssTransaction *transaction =
        navigation_apply_presentation_css_begin(
            session, session->user_css, session->user_css_length,
            false, NULL, session->page_zoom_percent,
            NAVIGATION_PRESENTATION_AUTHOR);
    if (transaction == NULL) return false;
    navigation_apply_user_css_commit(session, transaction);
    return true;
}

/* Relayout: image refresh after mutations, provisional layout and layout
   completion, hidden-content classification, navigation_relayout and its
   static fallback, scroll anchoring, and the user/presentation CSS
   transaction. */

static bool navigation_image_refresh_add(
    lxb_dom_node_t **nodes, size_t *count, size_t capacity,
    lxb_dom_node_t *node)
{
    if (node == NULL) return true;
    for (size_t known = 0; known < *count; known++) {
        if (nodes[known] == node) return true;
    }
    if (*count == capacity) return false;
    nodes[(*count)++] = node;
    return true;
}

static lxb_dom_node_t *navigation_inline_svg_root(lxb_dom_node_t *node)
{
    size_t depth = 0;
    for (lxb_dom_node_t *at = node; at != NULL && depth++ < 64;
         at = at->parent) {
        if (node_name_is(at, "svg")) return at;
    }
    return NULL;
}

static bool navigation_collect_image_descendants(
    lxb_dom_node_t *root, lxb_dom_node_t **nodes,
    size_t *count, size_t capacity, size_t *work, bool *cancelled)
{
    if (root == NULL) return true;
    lxb_dom_node_t *node = root;
    /* The bridge's cheap 256-node test means "unknown", not "rebuild all
       resources". Resolve that uncertainty once here with a shared bounded,
       constant-stack walk. In particular a large text section need not lose
       its stylesheet and decoded images merely because its class changed. */
    for (;;) {
        if (*work == NAVIGATION_DOM_TRAVERSAL_NODE_LIMIT) return false;
        ++*work;
        if ((*work & 31u) == 0
            && !tilefinch_platform_cooperate("resource", *work)) {
            *cancelled = true;
            return false;
        }
        if ((node_name_is(node, "svg") || node_name_is(node, "img"))
            && !navigation_image_refresh_add(
                nodes, count, capacity, node)) return false;
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) {
            node = node->parent;
        }
        if (node == root) break;
        node = node->next;
    }
    return true;
}

/* Added elements looked at for that; past them it is taken for granted. */
#define NAVIGATION_SVG_DEFINITION_WORK 2048u

/* Whether this turn may have brought what an inline SVG drawn without some
   of its content refers to: SVG content with an id. */
static bool navigation_svg_definition_arrived(
    const ImageResources *images, const ScriptMutationJournal *mutations)
{
    size_t lacking = 0;
    while (lacking < images->count && !images->items[lacking].lacks_definition)
        lacking++;
    if (lacking == images->count || mutations == NULL) return false;
    size_t work = 0;
    for (size_t i = 0; i < mutations->count; i++) {
        const ScriptMutationRecord *record = &mutations->records[i];
        lxb_dom_node_t *root = record->node;
        bool named = record->kind == SCRIPT_MUTATION_ATTRIBUTE
            && strcmp(record->attribute, "id") == 0;
        if (root == NULL || (!named
                && record->kind != SCRIPT_MUTATION_CHILD_LIST
                && record->kind != SCRIPT_MUTATION_INNER_HTML)) continue;
        for (lxb_dom_node_t *node = root; node != NULL;) {
            if (++work > NAVIGATION_SVG_DEFINITION_WORK) return true;
            if (node->ns == LXB_NS_SVG && node->type == LXB_DOM_NODE_TYPE_ELEMENT
                && lxb_dom_interface_element(node)->attr_id != NULL)
                return true;
            if (named) break;
            if (node->first_child != NULL) { node = node->first_child; continue; }
            while (node != root && node->next == NULL) node = node->parent;
            node = node == root ? NULL : node->next;
        }
    }
    return false;
}

static size_t navigation_mutation_image_refresh_nodes(
    const ImageResources *images, const ScriptMutationJournal *mutations,
    lxb_dom_node_t **nodes,
    size_t capacity, bool *bounded_out, bool *cancelled)
{
    if (bounded_out != NULL) *bounded_out = false;
    *cancelled = false;
    if (mutations == NULL || nodes == NULL || capacity == 0) return 0;
    size_t count = 0, work = 0;
    bool arrived = navigation_svg_definition_arrived(images, mutations);
    for (size_t i = 0; arrived && i < images->count; i++) {
        if (images->items[i].lacks_definition
            && !navigation_image_refresh_add(
                   nodes, &count, capacity,
                   (lxb_dom_node_t *) images->items[i].node)) {
            if (bounded_out != NULL) *bounded_out = true;
            return count;
        }
    }
    for (size_t i = 0; i < mutations->count; i++) {
        const ScriptMutationRecord *record = &mutations->records[i];
        if (record->node == NULL) continue;
        if (record->kind == SCRIPT_MUTATION_ATTRIBUTE
            && node_name_is(record->node, "img")) {
            if (!navigation_image_refresh_add(
                    nodes, &count, capacity, record->node)) {
                if (bounded_out != NULL) *bounded_out = true;
                return count;
            }
        }
        lxb_dom_node_t *svg = navigation_inline_svg_root(record->node);
        if (svg != NULL) {
            if (!navigation_image_refresh_add(
                    nodes, &count, capacity, svg)) {
                if (bounded_out != NULL) *bounded_out = true;
                return count;
            }
            continue;
        }
        bool ancestor_style_change =
            record->kind == SCRIPT_MUTATION_INLINE_STYLE
            || (record->kind == SCRIPT_MUTATION_ATTRIBUTE
                && (strcmp(record->attribute, "class") == 0
                    || strcmp(record->attribute, "id") == 0
                    || strcmp(record->attribute, "style") == 0
                    || strcmp(record->attribute, "color") == 0
                    || strcmp(record->attribute, "hidden") == 0));
        if (ancestor_style_change && !record->keeps_images
            && !navigation_collect_image_descendants(
                record->node, nodes, &count, capacity, &work, cancelled)) {
            if (bounded_out != NULL) *bounded_out = true;
            return count;
        }
    }
    return count;
}

#define NAVIGATION_IMAGE_DIRECT_REFRESH_LIMIT 16u

/* Whether this turn wrote one of the attributes that choose `node`'s source. */
static bool navigation_mutations_rewrote_source(
    const ScriptMutationJournal *mutations, const lxb_dom_node_t *node)
{
    for (size_t i = 0; i < mutations->count; i++) {
        const ScriptMutationRecord *record = &mutations->records[i];
        if (record->node != node || record->kind != SCRIPT_MUTATION_ATTRIBUTE)
            continue;
        for (size_t a = 0;
             a < sizeof(resource_fingerprint_attributes)
                     / sizeof(resource_fingerprint_attributes[0]); a++) {
            if (strcasecmp(record->attribute,
                           resource_fingerprint_attributes[a]) == 0)
                return true;
        }
    }
    return false;
}

#define NAVIGATION_IMAGE_SCAN_ROOT_LIMIT 64u

/* Adds `node` unless a root already holds it; the ones it holds go. False when
   it cannot be named here. */
static bool navigation_image_scan_root_add(
    lxb_dom_node_t **roots, size_t *count, lxb_dom_node_t *node)
{
    size_t depth = 0;
    bool nested = false, connected = false;
    for (lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
        if (at->type == LXB_DOM_NODE_TYPE_DOCUMENT) connected = true;
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT
            && ++depth > IMAGE_SUBTREE_ANCESTOR_LIMIT) return false;
        for (size_t r = 0; !nested && r < *count; r++)
            nested = roots[r] == at;
    }
    if (nested || !connected) return true;
    size_t kept = 0;
    for (size_t r = 0; r < *count; r++) {
        const lxb_dom_node_t *at = roots[r];
        while (at != NULL && at != node) at = at->parent;
        if (at == NULL) roots[kept++] = roots[r];
    }
    *count = kept;
    if (*count == NAVIGATION_IMAGE_SCAN_ROOT_LIMIT) return false;
    roots[(*count)++] = node;
    return true;
}

/* The subtrees that hold everything that asked for additive image discovery:
   an insertion, or an image-bearing or custom-property declaration on an
   element. An insertion also moves what selectors see around it: the elements
   after it (+, ~, :nth-child), the one before it (:last-child), and anything
   above it through :has(). SIZE_MAX when they cannot be named here; the whole
   document is then walked. Nested roots are dropped. */
static size_t navigation_image_scan_roots(
    const ScriptMutationJournal *mutations, lxb_dom_node_t **roots)
{
    size_t count = 0;
    if (!script_mutations_exact(mutations,
                                SCRIPT_MUTATIONS_OWE_RESOURCE_AUDIT))
        return SIZE_MAX;
    for (size_t i = 0; i < mutations->count; i++) {
        const ScriptMutationRecord *record = &mutations->records[i];
        lxb_dom_node_t *node = record->node;
        if (record->kind == SCRIPT_MUTATION_UNKNOWN) {
            SCRIPT_MUTATION_FACT_ACTED(mutations, record,
                                       SCRIPT_MUTATION_EFFECT_UNCLASSIFIED,
                                       "image-scan-roots");
            return SIZE_MAX;
        }
        /* A removal, and a text or comment child, brings no image. */
        if (node == NULL || (node->type != LXB_DOM_NODE_TYPE_ELEMENT
                             && node->type != LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT))
            continue;
        if (!navigation_image_scan_root_add(roots, &count, node))
            return SIZE_MAX;
        if (record->kind != SCRIPT_MUTATION_CHILD_LIST) continue;
        if (record->relational) return SIZE_MAX;
        lxb_dom_node_t *before = node->prev;
        while (before != NULL && before->type != LXB_DOM_NODE_TYPE_ELEMENT)
            before = before->prev;
        if (before != NULL
            && !navigation_image_scan_root_add(roots, &count, before))
            return SIZE_MAX;
        for (lxb_dom_node_t *after = node->next; after != NULL; after = after->next)
            if (after->type == LXB_DOM_NODE_TYPE_ELEMENT
                && !navigation_image_scan_root_add(roots, &count, after))
                return SIZE_MAX;
    }
    return count;
}

#define NAVIGATION_IMAGE_HOLD_NEAR_MS 250u
#define NAVIGATION_IMAGE_HOLD_FAR_MS 1000u
#define NAVIGATION_IMAGE_HOLD_LONGEST_MS 8000u

/* How long a journal may wait for more of its kind: 0 unless every record is
   an <img> source write on a laid-out element. Any of them could still change
   its box, which is why it is only waited for and never skipped. */
static unsigned navigation_image_hold_bound_ms(
    const NavigationSession *session, const ScriptMutationJournal *mutations)
{
    const LayoutDocument *layout = &session->page.layout;
    const NavigationEntry *entry = navigation_current(session);
    if (entry == NULL || mutations == NULL || mutations->count == 0
        || mutations->count >= NAVIGATION_IMAGE_DIRECT_REFRESH_LIMIT
        || !script_mutations_exact(mutations, SCRIPT_MUTATIONS_OWE_DISCOVERY)
        || mutations->relational_selector_sensitive
        || session->style_rebuild_required
        || session->page.layout_provisional) return 0;
    int viewport = session->viewport.css_height;
    int64_t near_top = (int64_t) entry->scroll_y - viewport;
    int64_t near_bottom = (int64_t) entry->scroll_y + 2 * (int64_t) viewport;
    bool far = true;
    bool has_source_write = false;
    bool has_visual_attr = false;
    for (size_t i = 0; i < mutations->count; i++) {
        const ScriptMutationRecord *record = &mutations->records[i];
        if (!document_node_is_tag(record->node, LXB_TAG_IMG)) return 0;
        if (record->kind == SCRIPT_MUTATION_INLINE_STYLE) {
            has_visual_attr = true;
        } else if (record->kind == SCRIPT_MUTATION_ATTRIBUTE) {
            if (strcasecmp(record->attribute, "src") == 0
                || strcasecmp(record->attribute, "srcset") == 0) {
                has_source_write = true;
            } else if (strcasecmp(record->attribute, "sizes") == 0
                       || strcasecmp(record->attribute, "loading") == 0
                       || strcasecmp(record->attribute, "decoding") == 0
                       || strcasecmp(record->attribute, "alt") == 0
                       || strcasecmp(record->attribute, "crossorigin") == 0
                       || strcasecmp(record->attribute, "referrerpolicy") == 0
                       || strcasecmp(record->attribute, "fetchpriority") == 0
                       || strncasecmp(record->attribute, "data-", 5u) == 0) {
                /* Lazy-image scripts routinely pair metadata/data-* writes
                   with img.src / img.srcset rewrites on the same turn. */
            } else if (strcasecmp(record->attribute, "class") == 0
                       || strcasecmp(record->attribute, "style") == 0) {
                has_visual_attr = true;
            } else {
                return 0;
            }
        } else {
            return 0;
        }
        const LayoutNodeBox *box = layout_box_for_node(layout, record->node);
        if (box == NULL) return 0;
        /* A fixed or sticky box's page position says nothing about where it
           shows; below the viewport it has not reached it either way. */
        if (box->y < near_bottom) {
            if (box->y + box->height > near_top) far = false;
            for (uint32_t c = box->command_start;
                 far && c < box->command_end && c < layout->count; c++)
                if ((layout->command_flags[c] & LAYOUT_COMMAND_UNTILED) != 0)
                    far = false;
            if (box->command_start >= box->command_end
                && (layout->fixed_count != 0 || layout->sticky_count != 0))
                far = false;
        }
    }
    if (!has_source_write) return 0;
    if (!far) return has_visual_attr ? 100u : NAVIGATION_IMAGE_HOLD_NEAR_MS;
    /* Relayouts stay a third of the time at most, on a page where each is
       slower than the wait a fast one would get. */
    uint64_t scaled = session->image_hold_relayout_us / 500u;
    return scaled <= NAVIGATION_IMAGE_HOLD_FAR_MS ? NAVIGATION_IMAGE_HOLD_FAR_MS
        : scaled >= NAVIGATION_IMAGE_HOLD_LONGEST_MS
            ? NAVIGATION_IMAGE_HOLD_LONGEST_MS : (unsigned) scaled;
}

/* A page's failed thumbnails each rewrite one src from their own error event,
   and each laid the whole page out alone (55 relayouts of about 6.7 s on the
   device). While more script or resource work is coming, let those gather:
   briefly near the viewport, longer away from it. Anything else in the journal
   and any other relayout path ends the wait, and scrolling an image near ends
   the longer one at the next turn. */
TILEFINCH_OUT_OF_LINE bool navigation_hold_image_changes(
    NavigationSession *session, unsigned elapsed_ms)
{
    const ScriptResult *result = &session->page.script_result;
    unsigned bound_ms = 0;
    if (script_runtime_has_pending_mutations(session->page.runtime)
        && (result->pending_tasks > result->root_timers
            || result->async_network_pending_logical != 0
            || result->root_pending_network != 0
            || session->page.image_continuation_pending))
        bound_ms = navigation_image_hold_bound_ms(
            session, script_runtime_pending_journal(session->page.runtime));
    if (bound_ms == 0) {
        session->image_hold_active = false;
        return false;
    }
    uint64_t now = navigation_now_us();
    if (!session->image_hold_active) {
        session->image_hold_active = true;
        session->image_hold_started_us = now;
        session->image_hold_clock_ms = 0;
    }
    session->image_hold_clock_ms += elapsed_ms;
    if (session->image_hold_clock_ms >= bound_ms
        || now - session->image_hold_started_us >= bound_ms * UINT64_C(1000)) {
        session->image_hold_active = false;
        return false;
    }
    return true;
}

/* The fingerprint covers resource elements' names and resource attributes
   and <style> text. A journal of only class, id, inline-style and other
   non-resource attribute writes cannot change it, so an image refresh for
   such a turn (an inline SVG recolour) keeps the committed fingerprint
   instead of walking the whole document to re-derive it. */
static bool navigation_mutations_keep_resource_fingerprint(
    const ScriptMutationJournal *mutations)
{
    if (script_mutations_trust(mutations) != SCRIPT_MUTATIONS_COMPLETE)
        return false;
    for (size_t i = 0; i < mutations->count; i++) {
        const ScriptMutationRecord *record = &mutations->records[i];
        if (record->kind == SCRIPT_MUTATION_INLINE_STYLE) continue;
        if (record->kind != SCRIPT_MUTATION_ATTRIBUTE) return false;
        for (size_t a = 0;
             a < sizeof(resource_fingerprint_attributes)
                     / sizeof(resource_fingerprint_attributes[0]); a++) {
            if (strcasecmp(record->attribute,
                           resource_fingerprint_attributes[a]) == 0)
                return false;
        }
    }
    return true;
}

static bool navigation_mutations_are_canvas_paint_only(
    NavigationSession *session, const ScriptMutationJournal *mutations)
{
    int left = 0, top = 0, right = 0, bottom = 0;
    SCRIPT_MUTATION_FACTS_WITHIN(mutations, SCRIPT_MUTATION_EFFECT_CANVAS,
                                 "canvas-paint-only");
    for (size_t i = 0; i < mutations->count; i++) {
        const ScriptMutationRecord *record = &mutations->records[i];
        if (record->kind != SCRIPT_MUTATION_CANVAS
            || strcmp(record->attribute, "paint") != 0
            || record->node == NULL) return false;
        const ImageResource *image = images_find_node(
            &session->page.images, record->node);
        const LayoutNodeBox *box = layout_box_for_node(
            &session->page.layout, record->node);
        if (image == NULL || !image->is_canvas || box == NULL
            || box->width <= 0 || box->height <= 0) return false;
        int box_right = box->x > INT_MAX - box->width
            ? INT_MAX : box->x + box->width;
        int box_bottom = box->y > INT_MAX - box->height
            ? INT_MAX : box->y + box->height;
        if (right <= left || bottom <= top) {
            left = box->x;
            top = box->y;
            right = box_right;
            bottom = box_bottom;
        } else {
            if (box->x < left) left = box->x;
            if (box->y < top) top = box->y;
            if (box_right > right) right = box_right;
            if (box_bottom > bottom) bottom = box_bottom;
        }
    }
    navigation_set_damage(session, left, top, right, bottom);
    session->canvas_paint_damage_pending = true;
    navigation_publish_layout(session);
    return true;
}

/* Style preloads no stylesheet pass has seen (inserted after the page's
   last one) are fetched now, as the rebuild's loader would have. */
static bool navigation_settle_unseen_style_preloads(
    NavigationSession *session)
{
    enum { SETTLE_LIMIT = 8 };
    lxb_dom_node_t *pending[SETTLE_LIMIT];
    size_t count = 0;
    const StylesheetDocumentResources *resources =
        &session->page.stylesheet_resources;
    lxb_dom_node_t *root = lxb_dom_interface_node(session->page.document.html);
    for (lxb_dom_node_t *node = root; node != NULL && count < SETTLE_LIMIT;
         node = navigation_next_document_node(root, node)) {
        if (node->local_name != LXB_TAG_LINK
            || !navigation_is_style_preload(node)
            || navigation_is_stylesheet_link(node)) continue;
        bool seen = false;
        for (size_t i = 0; !seen && i < resources->style_preload_count; i++)
            seen = resources->style_preloads[i].element == node;
        for (size_t i = 0;
             !seen && i < session->page.stylesheet_event_count; i++)
            seen = session->page.stylesheet_events[i].element == node;
        if (!seen) pending[count++] = node;
    }
    return navigation_settle_style_preloads(session, pending, count);
}

bool navigation_sweep_stylesheet_events(NavigationSession *session)
{
    if (session->page.stylesheet_events_swept
        || session->page.runtime == NULL
        /* Completion notifications are tasks, not an extra checkpoint inside
           the input task that happened to publish their layout. Finish the
           already-bounded microtask checkpoint before dispatching them. */
        || !script_runtime_message_dispatch_ready(session->page.runtime)
        || !session->external_resources_enabled
        || session->page.resource_base_url[0] == '\0'
        || session->page.document.html == NULL) return true;
    if (session->page.resource_scheduler != NULL
        && navigation_page_document_url(session) != NULL
        && !navigation_settle_unseen_style_preloads(session)) return false;
    /* A failure in a realm refused memory is its author code's when the
       realm was kept, and over when it was stopped. */
    return navigation_dispatch_stylesheet_events(
               session, session->page.resource_base_url)
        || navigation_assess_script_memory(session, "stylesheet-events")
               != NAVIGATION_SCRIPT_MEMORY_UNREFUSED;
}

static size_t navigation_live_deferred_nodes(
    const NavigationPage *page, lxb_dom_node_t **nodes);

/* Relayout phase lines go to the validation log on the PSP and, on the
   host, to stderr under TILEFINCH_TRACE_MUTATION_JOURNAL. A shipping PSP
   build has neither: it takes no phase stamps and formats nothing. */
#if defined(TILEFINCH_PSP_VALIDATION_LOG) || !defined(TILEFINCH_NO_TRACE)
#define NAVIGATION_RELAYOUT_PHASE_LOG 1
static bool navigation_relayout_phase_log_wanted(void)
{
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    return true;
#else
    return getenv("TILEFINCH_TRACE_MUTATION_JOURNAL") != NULL;
#endif
}

static void navigation_relayout_phase_log_emit(const char *line)
{
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_TRACE_MUTATION_JOURNAL") != NULL)
        fprintf(stderr, "%s\n", line);
#endif
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    tilefinch_platform_log_message(line);
#endif
}
#else
#define NAVIGATION_RELAYOUT_PHASE_LOG 0
#endif

#if NAVIGATION_RELAYOUT_PHASE_LOG
/* The high word identifies the cache allocation; invalidation moves only
   its epoch within that range. Phase counters start at zero on replacement,
   even if the allocator reused the old cache's address. */
static uint64_t navigation_relayout_cache_instance(const NavigationSession *session)
{
    return layout_reuse_cache_epoch(session->page.layout_reuse) >> 32;
}

/* A fast relayout's prepare span: the journal and style append (its walk,
   source loads, order bookkeeping, reuse note, discovery check), the
   resource decision, reuse invalidation and the image pass, with the styles
   that pass resolved (the layout build reuses them). */
static void navigation_log_prepare_phases(
    NavigationSession *session, uint64_t started, uint64_t append_started,
    const uint64_t append_before[5], uint64_t decided,
    uint64_t reuse_prepared, uint64_t images_done,
    const LayoutReuseStats *images_before,
    const LayoutReuseStats *images_after, uint64_t image_instance,
    uint64_t build_instance, uint64_t events_us)
{
    if (!navigation_relayout_phase_log_wanted()) return;
    /* Styles the layout build resolved after the image pass. */
    LayoutReuseStats built = {0};
    layout_reuse_cache_stats(session->page.layout_reuse, &built);
    bool same_image_cache = image_instance == build_instance;
    bool same_build_cache = build_instance == navigation_relayout_cache_instance(session);
    const NavigationPerformance *counters = &session->performance;
    uint64_t append[5] = {
        counters->style_append_walk_us - append_before[0],
        counters->style_append_load_us - append_before[1],
        counters->style_append_track_us - append_before[2],
        counters->style_append_note_us - append_before[3],
        counters->style_append_discovery_us - append_before[4]
    };
    char line[384];
    snprintf(line, sizeof(line),
        "tilefinch-relayout-prepare-phases: journal=%lluus decide=%lluus "
        "append-walk=%lluus append-load=%lluus append-track=%lluus "
        "append-note=%lluus append-discovery=%lluus reuse=%lluus "
        "images=%lluus image-styles=%zu/%zu build-styles=%zu/%zu "
        "evictions=%zu events=%lluus cache-replaced=%d/%d",
        (unsigned long long) (append_started - started),
        (unsigned long long) (decided - append_started),
        (unsigned long long) append[0], (unsigned long long) append[1],
        (unsigned long long) append[2], (unsigned long long) append[3],
        (unsigned long long) append[4],
        (unsigned long long) (reuse_prepared - decided),
        (unsigned long long) (images_done - reuse_prepared),
        images_after->style_hits - (same_image_cache ? images_before->style_hits : 0),
        images_after->style_misses - (same_image_cache ? images_before->style_misses : 0),
        built.style_hits - (same_build_cache ? images_after->style_hits : 0),
        built.style_misses - (same_build_cache ? images_after->style_misses : 0),
        built.style_evictions,
        (unsigned long long) events_us, !same_image_cache, !same_build_cache);
    navigation_relayout_phase_log_emit(line);
}
#endif

/* The reader's band, as a viewport look takes it: a viewport either side. */
static void navigation_reader_band(const NavigationSession *session,
                                   int64_t *top, int64_t *bottom)
{
    const NavigationEntry *entry = navigation_current(session);
    int64_t view_top = entry == NULL ? 0 : entry->scroll_y;
    int64_t height = session->viewport.css_height;
    *top = view_top - height;
    *bottom = view_top + 2 * height;
}

static int navigation_node_pointer_compare(const void *left,
                                           const void *right)
{
    uintptr_t a = (uintptr_t) *(const lxb_dom_node_t *const *) left;
    uintptr_t b = (uintptr_t) *(const lxb_dom_node_t *const *) right;
    return a < b ? -1 : a > b;
}

static bool navigation_node_queued(const NavigationPage *page,
                                   const lxb_dom_node_t *node)
{
    for (size_t i = page->deferred_image_cursor;
         page->deferred_image_targets != NULL && i < page->deferred_image_count;
         i++)
        if (page->deferred_image_targets[i].node == node) return true;
    return false;
}

/* Whether an image element the table lacks may take room from far entries:
   not failed, not waiting in the deferred queue (a scan leaves those to it),
   and not laid out far from the reader either (a look admits those on its
   way). `queued`, when not NULL, is the queue's waiting nodes sorted by
   address (navigation_queued_nodes_sorted); otherwise the queue is read. */
static bool navigation_image_wants_room(const NavigationSession *session,
                                        const lxb_dom_node_t *node,
                                        int64_t band_top, int64_t band_bottom,
                                        const lxb_dom_node_t *const *queued,
                                        size_t queued_count)
{
    const NavigationPage *page = &session->page;
    if (images_find_node(&page->images, node) != NULL
        || images_node_failed(&page->images, node)) return false;
    if (queued == NULL ? navigation_node_queued(page, node)
            : bsearch(&node, queued, queued_count, sizeof(*queued),
                      navigation_node_pointer_compare) != NULL) return false;
    const LayoutNodeBox *box = layout_box_for_node(&page->layout, node);
    return box == NULL || ((int64_t) box->y + box->height > band_top
                           && box->y < band_bottom);
}

/* The deferred queue's waiting nodes, sorted by address, in a Budget block
   the caller frees; NULL (read the queue instead) when it is empty or the
   Budget refuses. */
static const lxb_dom_node_t **navigation_queued_nodes_sorted(
    const NavigationSession *session, size_t *count)
{
    const NavigationPage *page = &session->page;
    *count = 0;
    if (page->deferred_image_targets == NULL
        || page->deferred_image_cursor >= page->deferred_image_count)
        return NULL;
    size_t waiting = page->deferred_image_count - page->deferred_image_cursor;
    const lxb_dom_node_t **nodes =
        budget_malloc(session->budget, waiting * sizeof(*nodes));
    if (nodes == NULL) return NULL;
    for (size_t i = 0; i < waiting; i++)
        nodes[i] = page->deferred_image_targets[
            page->deferred_image_cursor + i].node;
    qsort(nodes, waiting, sizeof(*nodes), navigation_node_pointer_compare);
    *count = waiting;
    return nodes;
}

/* The <img> and inline <svg> elements under `roots` (the whole document when
   `count` is SIZE_MAX) that an additive image scan of them looks for and that
   may take room for it (navigation_image_wants_room). The walk is the
   scan's, so it keeps the DOM traversal ceiling and cooperates; cut short,
   it answers what it found, and the scan admits what room there is. */
static size_t navigation_untracked_image_elements(
    NavigationSession *session, lxb_dom_node_t *const *roots,
    size_t count)
{
    const NavigationPage *page = &session->page;
    lxb_dom_node_t *document_root = page->document.html == NULL ? NULL
        : lxb_dom_interface_node(page->document.html);
    int64_t band_top = 0, band_bottom = 0;
    navigation_reader_band(session, &band_top, &band_bottom);
    size_t queued_count = 0;
    const lxb_dom_node_t **queued =
        navigation_queued_nodes_sorted(session, &queued_count);
    size_t found = 0, visited = 0;
    bool stopped = false;
    for (size_t r = 0; !stopped && r < (count == SIZE_MAX ? 1u : count); r++) {
        lxb_dom_node_t *root = count == SIZE_MAX ? document_root : roots[r];
        lxb_dom_node_t *node = root;
        while (node != NULL) {
            if (visited == NAVIGATION_DOM_TRAVERSAL_NODE_LIMIT
                || ((++visited & 255u) == 0
                    && !tilefinch_platform_cooperate("image-room", visited))) {
                stopped = true;
                break;
            }
            bool image = node->type == LXB_DOM_NODE_TYPE_ELEMENT
                && (document_node_is_tag(node, LXB_TAG_IMG)
                    || document_node_is_tag(node, LXB_TAG_SVG));
            if (image && navigation_image_wants_room(
                    session, node, band_top, band_bottom,
                    queued, queued_count)) found++;
            /* An inline SVG is one image, whatever it draws with. */
            lxb_dom_node_t *next = image ? NULL : node->first_child;
            while (next == NULL && node != root) {
                next = node->next;
                if (next == NULL) node = node->parent;
                if (node == NULL) break;
            }
            node = node == root && next == NULL ? NULL : next;
        }
    }
    budget_free(session->budget, (void *) queued);
    return found;
}

/* A page that repeats inline-SVG icons in every tile of a long list (Internet
   Archive search) fills the table with aliases of icons a long way from the
   reader while it builds the list. A full table then refuses the images the
   page adds next, the thumbnails near the reader among them, and only the
   viewport looks find them again: a flow each as the reader scrolls onto
   them. Make room for `wanted` new entries first: an entry far from the
   reader whose box keeps its size gives way, aliases and the farthest first,
   as for a look. A look admits it again when the reader comes back near it. */
static void navigation_make_image_room(NavigationSession *session,
                                       size_t wanted)
{
    const ImageResources *images = &session->page.images;
    size_t room = images->count < IMAGE_TRACKED_NODE_LIMIT
        ? IMAGE_TRACKED_NODE_LIMIT - images->count : 0;
    if (wanted <= room) return;
    /* Eviction compacts the table the deferred job borrows, and the job's
       rollback point would then name other entries and older counters. A
       viewport look waits for the job; this gives the batch up instead. */
    navigation_release_image_job(&session->page, IMAGE_JOB_REPLAN);
    int64_t band_top = 0, band_bottom = 0;
    navigation_reader_band(session, &band_top, &band_bottom);
    navigation_evict_far_images(session, band_top, band_bottom, wanted - room);
}

/* The image pass of a full rebuild without the stylesheet passes before
   it: the sheet is unchanged, so the table it derives is the rebuild's. */
static bool navigation_rebuild_images(NavigationSession *session)
{
    const char *document_url = navigation_page_document_url(session);
    if (document_url == NULL || session->page.resource_base_url[0] == '\0')
        return false;
#if NAVIGATION_RELAYOUT_PHASE_LOG
    uint64_t started = navigation_now_us();
#endif
    /* The job borrows this image table (see the full rebuild). */
    navigation_release_image_job(&session->page, IMAGE_JOB_REPLAN);
    lxb_dom_node_t *deferred[NAVIGATION_VISIBLE_IMAGE_PRIORITY_LIMIT];
    size_t deferred_count =
        navigation_live_deferred_nodes(&session->page, deferred);
    /* Retained intrinsic sizes measured against the old table. */
    layout_reuse_cache_update_images(session->page.layout_reuse, NULL);
    navigation_ensure_layout_reuse(session);
    bool loaded = images_rebuild_external_reusing_rasters(
        &session->page.document, &session->page.stylesheet,
        &session->page.images, session->budget,
        session->page.resource_base_url, document_url,
        session->page.referrer_policy,
        session->maximum_images, session->maximum_image_bytes,
        session->maximum_image_file_bytes,
        session->maximum_decoded_image_bytes,
        session->resource_timeout_ms,
        session->page.resource_scheduler,
        session->browser_session, session->page.layout_reuse,
        session->fonts, session->viewport.css_width, deferred,
        deferred_count);
    session->images = &session->page.images;
    layout_reuse_cache_update_images(
        session->page.layout_reuse, session->images);
    session->performance.mutation_image_rebuilds++;
#if NAVIGATION_RELAYOUT_PHASE_LOG
    if (navigation_relayout_phase_log_wanted()) {
        const ExternalImageStats *stats = &session->page.images.stats;
        char message[320];
        snprintf(message, sizeof(message),
                 "tilefinch-relayout-image-rebuild: images=%lluus loaded=%d "
                 "count=%zu fetched=%zu decoded-cache=%zu http-cache=%zu "
                 "svg=%zu/%zu svg-us=%llu/%llu traversal=%lluus "
                 "styles=%lluus drain=%lluus",
                 (unsigned long long) (navigation_now_us() - started),
                 (int) loaded, session->page.images.count, stats->loaded,
                 stats->decoded_cache_hits, stats->cache_hits,
                 stats->inline_svg_rasterized,
                 stats->inline_svg_refresh_reused,
                 (unsigned long long) stats->inline_svg_serialize_us,
                 (unsigned long long) stats->inline_svg_rasterize_us,
                 (unsigned long long) stats->traversal_us,
                 (unsigned long long) stats->style_resolve_us,
                 (unsigned long long) stats->drain_us);
        navigation_relayout_phase_log_emit(message);
    }
#endif
    return loaded;
}

static bool navigation_relayout_failed(
    NavigationSession *session, bool must_retire_page)
{
    if (must_retire_page) {
        /* Author mutation has already committed and its journal has been
           consumed. The incumbent layout borrows text and node pointers from
           that pre-mutation DOM, so retaining any part of the page graph on a
           replacement refusal would publish dangling native references.
           Retire the page atomically; BrowserEngine retires its shell before
           returning the failure to the frontend. */
        navigation_page_destroy(session);
    }
    return false;
}

/* Only destructive rebuilds need a checkpoint. Keep it across the retry
   without scripts, but never carry old paint commands or dereference former
   DOM nodes. Missing containers are ignored and new extents clamp offsets. */
typedef struct {
    StyleWebFonts *fonts;
    size_t count;
    struct {
        uintptr_t identity;
        int x, y;
    } scrolls[64];
} NavigationRelayoutRecovery;

static void navigation_capture_scrolls(NavigationRelayoutRecovery *state,
                                       const LayoutDocument *layout)
{
    if (state->count != 0 || layout->scroll_generation == 0) return;
    for (size_t i = 0; i < layout->node_box_count; i++) {
        const LayoutNodeBox *box = &layout->node_boxes[i];
        if (box->node == NULL || (box->scroll_x == 0 && box->scroll_y == 0))
            continue;
        if (state->count == sizeof(state->scrolls) / sizeof(state->scrolls[0]))
            break;
        state->scrolls[state->count].identity = (uintptr_t) box->node;
        state->scrolls[state->count].x = box->scroll_x;
        state->scrolls[state->count++].y = box->scroll_y;
    }
}

static void navigation_restore_scrolls(const NavigationRelayoutRecovery *state,
                                       LayoutDocument *layout)
{
    for (size_t i = 0; i < state->count; i++)
        (void) layout_scroll_node(layout,
            (lxb_dom_node_t *) state->scrolls[i].identity,
            state->scrolls[i].x, state->scrolls[i].y);
}

/* Only a new allocator refusal in this attempt warrants escalation.
   A cancelled or fault-injected retry is not exhaustion, even if the
   first attempt really did run out of room. */
static bool layout_pressure(const NavigationSession *session,
                            size_t failures, size_t injections)
{
    return !session->layout_build_cancelled
        && session->budget->failure_count > failures
        && session->budget->injected_failure_count == injections;
}

/* A consumed author mutation makes the incumbent unsafe to publish. Give
   the replacement one attempt without it on a real Budget refusal. */
static bool navigation_retry_mutation_layout_under_pressure(
    NavigationSession *session, LayoutDocument *next)
{
    layout_destroy(&session->page.layout);
    session->performance.mutation_layout_pressure_retries++;
    if (!navigation_build_layout(session, next, session->fonts,
                                 session->images)) return false;
    session->performance.mutation_layout_pressure_recoveries++;
    return true;
}

/* The replacement still did not fit after the invalid incumbent was
   released. As a full rebuild does on the same refusal, stop the page's
   realms (the existing "JavaScript stopped at its memory limit" state) and
   lay the current DOM out once more as a static page with their memory
   returned. The invalid incumbent is already gone. */
static bool navigation_rebuild_static_after_layout_refusal(
    NavigationSession *session, LayoutDocument *next)
{
    layout_destroy(next);
    memset(next, 0, sizeof(*next));
    /* Cached computed styles borrow the old cascade and may hold detached
       nodes the realm kept alive; rebuild them against the static cascade. */
    layout_reuse_cache_destroy(session->page.layout_reuse);
    session->page.layout_reuse = NULL;
    if (!navigation_stop_script_realms_for_memory(session, true))
        return false;
    if (next != &session->page.layout)
        session->performance.mutation_layout_script_retirements++;
    return navigation_build_layout(session, next, session->fonts,
                                   session->images);
}

/* Pending targets the ordinary image loader must leave alone. A target that
   already holds a committed resource is the batch currently being published:
   a rebuild that drops the image table must reload it like every eager image,
   or the publication relayout would present the page without it and the
   prefix accounting would then skip or refetch the batch. */
static size_t navigation_live_deferred_nodes(
    const NavigationPage *page, lxb_dom_node_t **nodes)
{
    size_t count = 0;
    for (size_t at = page->deferred_image_cursor;
         at < page->deferred_image_count && count < NAVIGATION_VISIBLE_IMAGE_PRIORITY_LIMIT; at++) {
        const ImagePriorityTarget *target = &page->deferred_image_targets[at];
        if (!navigation_deferred_target_live(page, target)) continue;
        if (images_find_node(&page->images, target->node) != NULL) continue;
        nodes[count++] = target->node;
    }
    return count;
}

/* A page without a script realm, whose last complete layout took long
   enough to be felt, can show the screens around the reader first: nothing
   else reads its geometry in between, and idle work completes the rest. */
bool navigation_relayout_preview_eligible(
    const NavigationSession *session)
{
    return session->page.runtime == NULL
        && session->relayout_preview_threshold_us != UINT64_MAX
        && session->page.layout_complete_us
               >= session->relayout_preview_threshold_us
        && session->viewport.css_height > 0;
}

/* The viewport and the two screens below it, so the first page-downs land
   on laid-out content, and at least minimum_limit deep; with `through`,
   instead as far as the first of those nodes' boxes and the three screens
   below it
   (layout_build_context_through). A truncated result keeps keep_height as
   its scroll extent and marks where its content ends. */
static bool navigation_build_provisional_layout_limit(
    NavigationSession *session, LayoutDocument *layout, int keep_height,
    int minimum_limit, int *limit_out, const lxb_dom_node_t *const *through,
    size_t through_count, int *prefetch_start)
{
    const NavigationEntry *entry = navigation_current(session);
    int scroll_y = entry == NULL || entry->scroll_y < 0 ? 0 : entry->scroll_y;
    int limit = scroll_y + 3 * session->viewport.css_height;
    if (limit < minimum_limit) limit = minimum_limit;
    if (limit_out != NULL) *limit_out = limit;
    navigation_ensure_layout_reuse(session);
    bool truncated = false;
    layout->performance.cancelled = false;
    bool built = through_count != 0
        ? layout_build_context_through(
              layout, session->budget, &session->page.document,
              &session->page.stylesheet, session->fonts, session->images,
              &session->viewport, session->page.layout_reuse, through,
              through_count, 3 * session->viewport.css_height, &truncated)
        : navigation_build_reader_band(session, layout, session->fonts,
              session->images, limit, prefetch_start != NULL ? INT_MAX : 0,
              &truncated, prefetch_start);
    session->layout_build_cancelled = !built && layout->performance.cancelled;
    if (!built) return false;
    if (truncated) {
        layout->content_limit_y = layout->height > 0 ? layout->height : 1;
        /* Keep the previous page's extent, and always leave two screens
           of placeholder to scroll into: reaching them extends the layout
           (a page committed provisionally has no earlier extent). */
        if (!session->page.basic_presentation) {
            int ahead = layout->content_limit_y
                + 2 * session->viewport.css_height;
            if (keep_height < ahead) keep_height = ahead;
            if (layout->height < keep_height) layout->height = keep_height;
        }
    }
    return true;
}

static bool navigation_build_provisional_layout(
    NavigationSession *session, LayoutDocument *layout, int keep_height,
    int minimum_limit)
{
    return navigation_build_provisional_layout_limit(
        session, layout, keep_height, minimum_limit, NULL, NULL, 0, NULL);
}

/* Whether `node` comes after `anchor` in document order without lying
   inside it: traversed later than every element completed before a cut
   whose last completed element is `anchor`. Unknown answers (a detached
   node, a tree deeper than the walk) count as later. */
static bool navigation_node_follows(const lxb_dom_node_t *node,
                                    const lxb_dom_node_t *anchor)
{
    enum { DEPTH = 256 };
    const lxb_dom_node_t *chain[DEPTH];
    size_t depth = 0;
    for (const lxb_dom_node_t *at = anchor; at != NULL; at = at->parent) {
        if (depth == DEPTH) return true;
        chain[depth++] = at;
    }
    const lxb_dom_node_t *below = NULL;
    size_t steps = 0;
    for (const lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
        if (++steps > DEPTH) return true;
        for (size_t i = 0; i < depth; i++) {
            if (chain[i] != at) continue;
            if (i == 0) return false; /* inside anchor (or anchor itself) */
            if (below == NULL) return false; /* an ancestor of anchor */
            /* Siblings under the common ancestor: which comes first? */
            const lxb_dom_node_t *mine = chain[i - 1];
            size_t walked = 0;
            for (const lxb_dom_node_t *sibling = mine->next;
                 sibling != NULL; sibling = sibling->next) {
                if (sibling == below) return true;
                if (++walked > NAVIGATION_DOM_TRAVERSAL_NODE_LIMIT) break;
            }
            return walked > NAVIGATION_DOM_TRAVERSAL_NODE_LIMIT;
        }
        below = at;
    }
    return true;
}

/* Whether a bounded build completed `node` with its whole subtree: `node`
   is the cut's last completed element `anchor`, lies inside it, or precedes
   it without being one of the ancestors the cut ran through. Unknown
   answers count as not completed. */
static bool navigation_node_completed(const lxb_dom_node_t *node,
                                      void *anchor)
{
    if (navigation_node_follows(node, anchor)) return false;
    size_t depth = 0;
    for (const lxb_dom_node_t *at = ((const lxb_dom_node_t *) anchor)->parent;
         at != NULL; at = at->parent) {
        if (at == node || ++depth > 256u) return false;
    }
    return true;
}

/* Whether the incumbent's `box` (or its focus entry `link`/`control`)
   paints in a viewport-fixed range: in every viewport, whatever its
   recorded y (the fixed box's static position). */
static bool navigation_incumbent_fixed(const LayoutDocument *incumbent,
                                       const LayoutNodeBox *box,
                                       size_t link, size_t control)
{
    for (size_t i = 0; i < incumbent->fixed_count; i++) {
        const FixedRange *range = &incumbent->fixed_ranges[i];
        if (box != NULL ? box->command_start >= range->command_start
                              && box->command_start < range->command_end
            : link != SIZE_MAX ? link >= range->link_start
                                     && link < range->link_end
            : control >= range->control_start
                  && control < range->control_end) return true;
    }
    return false;
}

/* Whether the journal's focus change can restyle anything in `node`'s
   subtree once style_focus_restyle_confined holds for every moved node:
   only the moved nodes, their subtrees and their later siblings' subtrees
   restyle. */
static bool navigation_journal_reaches(const ScriptMutationJournal *mutations,
                                       const lxb_dom_node_t *node)
{
    for (size_t i = 0; i < mutations->count; i++) {
        const lxb_dom_node_t *moved = mutations->records[i].node;
        if (moved == NULL) return true;
        size_t depth = 0;
        for (const lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
            if (++depth > 256u) return true;
            if (at->parent != moved->parent) continue;
            for (const lxb_dom_node_t *sibling = moved; sibling != NULL;
                 sibling = sibling->next) {
                if (sibling == at) return true;
            }
            break;
        }
        for (const lxb_dom_node_t *at = moved; at != NULL; at = at->parent)
            if (at == node) return true;
    }
    return false;
}

static bool navigation_bounded_focus_late_entry(int y, int height, int limit)
{
    return y < limit && (int64_t) y + height < limit;
}

/* The region of a bounded focus layout: the page above `limit` where it is
   provably the complete layout's own, so frontend reads confined to it
   give the complete layout's answers (script reads none of it). Boxes are
   recorded when their element's layout ends, so those recorded before the
   cut (LayoutDocument preview_cut_*) are complete; the proof, against the
   incumbent complete (or region-proven) layout:

   - the cut was exact: no table measured from its first rows only;
   - everything recorded after the cut either lies at or below `limit`
     (positioned content whose static position or containing block the cut
     shortened lands there) or starts in the region and reaches past
     `limit` (the ancestors the cut ran through: same top, and they cover
     the rest of the region either way);
   - nothing the incumbent drew in the region is missing (content traversed
     after the cut but painted above it, such as a late positioned box; a
     viewport-fixed box paints in every viewport, wherever it is recorded);
   - the region stops short of `limit` by as far as any completed box's
     bottom edge rose: late content moves with the content before it, so
     nothing the incumbent drew below `limit` rises into the region;
   - the ancestors the cut ran through, and every completed box reaching
     past the cut (a float the late lines wrap around), keep their columns,
     so late content keeps its widths and line breaks;
   - every scrolled box is complete, so it keeps its scroll offset;
   - every node the journal names is complete and a screen above the
     region's end, so revealing the focus scrolls within the region;
   - the focus change restyles nothing the cut did not complete. Late
     content the incumbent drew nowhere near the region could otherwise be
     revealed there (a later section shown by the focus, whose fixed,
     positioned or transformed content paints anywhere): the cut never
     traversed it, so nothing of it is recorded after the cut.

   Late content whose own and ancestors' styles are unchanged paints where
   the incumbent painted it, moved only with the completed content before
   it: so it is in the region only if it was there in the incumbent, at
   most the rise below it.

   Returns the region end, or 0 when the proof fails. */
static int navigation_bounded_focus_region(
    const NavigationSession *session, const LayoutDocument *incumbent,
    const LayoutDocument *next, const ScriptMutationJournal *mutations,
    int limit)
{
    if (next->preview_inexact || limit <= 0) return 0;
    int viewport = session->viewport.css_height;
    size_t cut_boxes = next->preview_cut_box_count;
    if (cut_boxes > next->node_box_count) cut_boxes = next->node_box_count;
    const lxb_dom_node_t *anchor = cut_boxes == 0 ? NULL
        : next->node_boxes[cut_boxes - 1].node;
    if (anchor == NULL) return 0;
    /* Late content moves with the completed content before it: as far up
       as any completed box's bottom edge rose. The region stops that much
       short of the incumbent's evidence. */
    size_t incumbent_complete = incumbent->content_limit_y == 0
        ? incumbent->node_box_count
        : incumbent->preview_cut_box_count < incumbent->node_box_count
        ? incumbent->preview_cut_box_count : incumbent->node_box_count;
    int64_t rise = 0;
    /* The flow continues past the cut from the last completed element's
       bottom edge; in the incumbent, from the last one it holds complete
       (in-flow content before either ends above it). */
    const LayoutNodeBox *last = &next->node_boxes[cut_boxes - 1];
    int64_t cut_y = (int64_t) last->y + last->height;
    int64_t incumbent_cut_y = INT64_MIN;
    for (size_t i = 0; i < cut_boxes; i++) {
        const LayoutNodeBox *box = &next->node_boxes[i];
        const LayoutNodeBox *before = layout_box_for_node(incumbent,
                                                          box->node);
        if (before == NULL
            || (size_t) (before - incumbent->node_boxes) >= incumbent_complete)
            continue;
        int64_t up = ((int64_t) before->y + before->height)
            - ((int64_t) box->y + box->height);
        if (up > rise) rise = up;
        incumbent_cut_y = (int64_t) before->y + before->height;
    }
    if (rise >= limit || incumbent_cut_y == INT64_MIN) return 0;
    /* A completed box beside the late content (a float running past the
       cut, in either layout) shapes its lines: it must keep its columns. */
    for (size_t i = 0; i < cut_boxes; i++) {
        const LayoutNodeBox *box = &next->node_boxes[i];
        const LayoutNodeBox *before = layout_box_for_node(incumbent,
                                                          box->node);
        bool compared = before != NULL
            && (size_t) (before - incumbent->node_boxes) < incumbent_complete;
        if (((int64_t) box->y + box->height > cut_y
             || (compared && (int64_t) before->y + before->height
                                 > incumbent_cut_y))
            && (!compared || before->x != box->x
                || before->width != box->width)) return 0;
    }
    /* So must the ancestors the cut ran through, which hold it. One a
       bounded incumbent never reached has no columns to compare: it keeps
       them when the change restyles nothing inside it (it is unsettled, so
       not itself; see the confinement below). */
    size_t depth = 0;
    for (const lxb_dom_node_t *at = anchor->parent; at != NULL;
         at = at->parent) {
        if (++depth > 256u) return 0;
        const LayoutNodeBox *box = layout_box_for_node(next, at);
        const LayoutNodeBox *before = layout_box_for_node(incumbent, at);
        if (box == NULL && before == NULL) continue;
        if (box != NULL && before == NULL && incumbent->content_limit_y != 0
            && !navigation_journal_reaches(mutations, at)) continue;
        if (box == NULL || before == NULL || box->x != before->x
            || box->width != before->width) return 0;
    }
    int window = limit;
    limit -= (int) rise;
    for (size_t i = cut_boxes; i < next->node_box_count; i++) {
        const LayoutNodeBox *box = &next->node_boxes[i];
        if (box->node != NULL && navigation_bounded_focus_late_entry(
                box->y, box->height, limit)) return 0;
    }
    for (size_t i = next->preview_cut_link_count; i < next->link_count; i++)
        if (navigation_bounded_focus_late_entry(
                next->links[i].y, next->links[i].height, limit)) return 0;
    for (size_t i = next->preview_cut_control_count;
         i < next->control_count; i++)
        if (navigation_bounded_focus_late_entry(
                next->controls[i].y, next->controls[i].height, limit)) return 0;
    for (size_t i = 0; i < incumbent->node_box_count; i++) {
        const LayoutNodeBox *box = &incumbent->node_boxes[i];
        if (box->node == NULL) continue;
        bool scrolled = box->scroll_x != 0 || box->scroll_y != 0;
        if (!scrolled && box->y >= window
            && !navigation_incumbent_fixed(incumbent, box, SIZE_MAX,
                                           SIZE_MAX)) continue;
        const LayoutNodeBox *kept = layout_box_for_node(next, box->node);
        /* A box this focus change removed is gone from the complete
           layout too; one the cut skipped comes after its last completed
           element. */
        if ((kept == NULL
             && (cut_boxes == 0 || navigation_node_follows(
                     box->node, next->node_boxes[cut_boxes - 1].node)))
            || (kept != NULL && scrolled
                && (size_t) (kept - next->node_boxes) >= cut_boxes)) return 0;
    }
    /* The same for the focus map, whose links need no node box. */
    for (size_t i = 0; i < incumbent->link_count + incumbent->control_count;
         i++) {
        bool control = i >= incumbent->link_count;
        const LinkRegion *link = control ? NULL : &incumbent->links[i];
        const ControlRegion *field = control
            ? &incumbent->controls[i - incumbent->link_count] : NULL;
        lxb_dom_node_t *node = control ? field->node : link->node;
        int y = control ? field->y : link->y;
        bool kept_control = false;
        size_t kept = 0;
        if (node == NULL
            || (y >= window && !navigation_incumbent_fixed(
                    incumbent, NULL, control ? SIZE_MAX : i,
                    control ? i - incumbent->link_count : SIZE_MAX))
            || layout_focus_for_node(next, node, &kept_control, &kept))
            continue;
        if (cut_boxes == 0 || navigation_node_follows(
                node, next->node_boxes[cut_boxes - 1].node)) return 0;
    }
    for (size_t i = 0; i < mutations->count; i++) {
        const lxb_dom_node_t *node = mutations->records[i].node;
        bool control = false;
        size_t index = 0;
        if (layout_focus_for_node(next, node, &control, &index)) {
            int y = control ? next->controls[index].y : next->links[index].y;
            int height = control ? next->controls[index].height
                                 : next->links[index].height;
            if (index >= (control ? next->preview_cut_control_count
                                  : next->preview_cut_link_count)
                || (int64_t) y + height + viewport > limit) return 0;
        } else if (layout_focus_for_node(incumbent, node, &control, &index)) {
            return 0;
        }
        const LayoutNodeBox *box = layout_box_for_node(next, node);
        if (box == NULL) {
            if (layout_box_for_node(incumbent, node) != NULL
                || !navigation_node_completed(node, (void *) anchor))
                return 0;
            continue;
        }
        if ((size_t) (box - next->node_boxes) >= cut_boxes
            || (int64_t) box->y + box->height + viewport > limit) return 0;
    }
    /* Content the cut never traversed records nothing, and the incumbent
       drew nothing of what this change reveals: a later section shown by
       the focus (its fixed, positioned or transformed content can paint
       anywhere in the region). Each moved node, completed above, must
       restyle nothing the cut did not complete. */
    for (size_t i = 0; i < mutations->count; i++)
        if (!style_focus_restyle_confined(&session->page.stylesheet,
                mutations->records[i].node, navigation_node_completed,
                (void *) anchor)) return 0;
    return limit;
}

/* After a provisional commit skipped the whole-document image walk, the
   first complete layout's unresolved visuals become the deferred image
   queue, loaded nearest the reader first. */
void navigation_queue_discovered_visuals(NavigationSession *session)
{
    NavigationPage *page = &session->page;
    page->visual_discovery_pending = false;
    const LayoutDocument *layout = &page->layout;
    size_t documents = 0, visuals = 0;
    for (size_t i = 0; i < layout->visual_priority_count; i++) {
        if (layout->visual_priority_targets[i].kind
                == IMAGE_PRIORITY_KIND_DOCUMENT) documents++;
        else visuals++;
    }
    /* Images load lazily, nearest the reader first, through the deferred
       queue (which handles only image elements). Masks and backgrounds
       are few distinct icons: one batch in the next idle pass. */
    if (documents != 0 && page->deferred_image_targets == NULL) {
        ImagePriorityTarget *targets = budget_malloc(
            session->budget, documents * sizeof(*targets));
        if (targets != NULL) {
            size_t at = 0;
            for (size_t i = 0; i < layout->visual_priority_count; i++) {
                if (layout->visual_priority_targets[i].kind
                    != IMAGE_PRIORITY_KIND_DOCUMENT) continue;
                ImagePriorityTarget target = layout->visual_priority_targets[i];
                if (page->runtime != NULL) {
                    target.weak_handle = script_runtime_node_weak_handle(
                        page->runtime, target.node);
                    if (target.weak_handle == 0) continue;
                }
                targets[at++] = target;
            }
            if (at == 0) {
                budget_free(session->budget, targets);
            } else {
                page->deferred_image_targets = targets;
                page->deferred_image_count = at;
                page->deferred_image_cursor = 0;
                page->deferred_image_sheet_generation =
                    page->stylesheet.build_generation;
                page->deferred_image_rank_valid = false;
                page->image_continuation_pending = true;
            }
        }
    }
    if (visuals != 0 && page->visual_batch_targets == NULL) {
        ImagePriorityTarget *targets = budget_malloc(
            session->budget, visuals * sizeof(*targets));
        if (targets != NULL) {
            size_t at = 0;
            for (size_t i = 0; i < layout->visual_priority_count; i++) {
                if (layout->visual_priority_targets[i].kind
                    != IMAGE_PRIORITY_KIND_DOCUMENT)
                    targets[at++] = layout->visual_priority_targets[i];
            }
            page->visual_batch_targets = targets;
            page->visual_batch_count = visuals;
            page->visual_batch_sheet_generation =
                page->stylesheet.build_generation;
        }
    }
}

bool navigation_layout_provisional(const NavigationSession *session)
{
    return session != NULL && session->page.loaded
        && session->page.layout_provisional;
}

bool navigation_layout_completion_pending(const NavigationSession *session)
{
    return navigation_layout_provisional(session)
        && (navigation_now_us() >= session->page.layout_completion_retry_us
            || (session->page.layout_completion_failures == 0
                && navigation_layout_completion_awaited(session)));
}

bool navigation_layout_completion_awaited(const NavigationSession *session)
{
    if (!navigation_layout_provisional(session)) return false;
    const NavigationEntry *entry = navigation_current(session);
    int64_t scroll_y = entry == NULL || entry->scroll_y < 0
        ? 0 : entry->scroll_y;
    int64_t viewport = session->viewport.css_height;
    /* The same test navigation_complete_layout_step extends on. */
    return scroll_y + 2 * viewport > session->page.layout.content_limit_y
        && scroll_y + viewport >= session->page.layout.height;
}

static void navigation_settle_layout_jump(NavigationSession *session);

/* The caller has measured damage and released the previous layout.
   Adopt without allocation; scroll anchoring remains specific to the pass. */
static void adopt_fast_layout(NavigationSession *session, LayoutDocument *next,
                              uint64_t started, bool geometry_adopted)
{
    session->page.layout = *next;
    navigation_publish_layout(session);
    session->performance.fast_relayouts++;
    uint64_t elapsed = geometry_adopted ? navigation_now_us() - started
        : navigation_record_layout_slices(session, started, &session->page.layout);
    session->performance.layout_us += elapsed;
    session->performance.relayout_us += elapsed;
    navigation_attach_layout(session);
}

static void publish_full_layout(NavigationSession *session, int old_height)
{
    navigation_set_damage(session, 0, 0, session->viewport.css_width,
        old_height > session->page.layout.height ? old_height : session->page.layout.height);
    navigation_publish_layout(session);
    session->performance.full_relayouts++;
}

static NavigationLayoutCompletion navigation_complete_layout_step(
    NavigationSession *session, bool allow_extend,
    const lxb_dom_node_t *const *through, size_t through_count)
{
    if (!navigation_layout_provisional(session))
        return NAVIGATION_LAYOUT_COMPLETION_NONE;
    ScriptRuntime *runtime = session->page.runtime;
    /* A bounded focus layout completes against the DOM its journal
       described. Author changes since then are the next relayout's to
       publish; building past them here would skip their invalidation. */
    if (runtime != NULL && script_runtime_has_pending_mutations(runtime))
        return NAVIGATION_LAYOUT_COMPLETION_CANCELLED;
    uint64_t started = navigation_now_us();
    const NavigationEntry *entry = navigation_current(session);
    int scroll_y = entry == NULL || entry->scroll_y < 0 ? 0 : entry->scroll_y;
    int limit = session->page.layout.content_limit_y;
    if (session->page.layout_prefetch_start > 0)
        limit = session->page.layout_prefetch_start;
    int old_height = session->page.layout.height;
    /* A reader scrolling toward the placeholder gets the next screens in a
       fraction of the whole build, which input may preempt again. A page
       with a script realm is completed outright: its frontend settles the
       layout before reading past the region, and a larger provisional
       layout would need its region proven again. */
    bool extend = allow_extend && runtime == NULL
        && (int64_t) scroll_y + 2 * (int64_t) session->viewport.css_height > limit;
    navigation_evict_layout_reuse_under_pressure(session);
    LayoutDocument next = {0};
    /* Visuals a provisional commit skipped are queued from the first
       complete layout, whichever step builds it: an extension can reach
       the end of the document too. */
    bool discover = session->page.visual_discovery_pending;
    if (discover) {
        navigation_ensure_layout_reuse(session);
        layout_reuse_cache_record_unresolved_visuals(
            session->page.layout_reuse, true);
    }
    /* Each extension lays out from the top. Double the ordinary depth
       rather than counting last time's optional band twice. */
    int64_t doubled = 2 * (int64_t) limit;
    /* An ordinary cut stops at an actual block/line boundary; the
       prefetch marker is a requested coordinate inside the layout, not
       that rounded boundary. Keep an overlap screen on its next pass so
       the last reader viewport isn't clipped by the new cut. */
    if (session->page.layout_prefetch_start > 0)
        doubled += session->viewport.css_height;
    /* Script that read geometry meanwhile already built the complete
       layout (js_rt_bridge_layout): adopt it rather than build it again. */
    bool adopted = !extend && runtime != NULL && !discover
        && script_runtime_take_geometry_layout(
               runtime, &session->viewport, &next);
    bool built = adopted;
    /* Prepare the band while the reader is still at or before the ordinary
       frontier. Once they are consuming the reserve (or at the clamp),
       don't make them wait for another optional band. */
    bool runway = extend
        && (int64_t) scroll_y + session->viewport.css_height < old_height;
    int prefetch_start = 0;
    layout_reuse_cache_set_extending(session->page.layout_reuse,
        runway);
#ifdef TILEFINCH_TEST_FAULTS
    if (!built && tilefinch_test_faults()->refuse_next_layout_completion) {
        tilefinch_test_faults()->refuse_next_layout_completion = false;
        session->layout_build_cancelled = false;
        built = false;
    } else
#endif
    if (!built)
        built = extend || through_count != 0
        ? navigation_build_provisional_layout_limit(
              session, &next, old_height,
              doubled > INT_MAX ? INT_MAX : (int) doubled, NULL, through,
              through_count, runway && scroll_y <= limit
                  && limit >= 8 * (int64_t) session->viewport.css_height
                  ? &prefetch_start : NULL)
        : navigation_build_layout(
              session, &next, session->fonts, session->images);
    layout_reuse_cache_set_extending(session->page.layout_reuse, false);
    if (discover)
        layout_reuse_cache_record_unresolved_visuals(
            session->page.layout_reuse, false);
    if (!built) {
        if (session->layout_build_cancelled) {
            session->performance.provisional_cancellations++;
            return NAVIGATION_LAYOUT_COMPLETION_CANCELLED;
        }
        /* A refused build keeps the provisional screens; idle work tries
           again after a doubling wait. Giving up would leave the page's
           rest a checkerboard for good. */
        uint8_t failures = session->page.layout_completion_failures;
        if (failures < UINT8_MAX) failures++;
        session->page.layout_completion_failures = failures;
        unsigned shift = failures > 6u ? 5u : failures - 1u;
        session->page.layout_completion_retry_us =
            navigation_now_us() + (UINT64_C(500000) << shift);
        return NAVIGATION_LAYOUT_COMPLETION_FAILED;
    }
    session->page.layout_completion_failures = 0;
    session->page.layout_completion_retry_us = 0;
    layout_transfer_scroll_state(&session->page.layout, &next);
    navigation_measure_damage(session, &session->page.layout, &next, NULL);
    layout_destroy(&session->page.layout);
    adopt_fast_layout(session, &next, started, adopted);
    session->page.layout_prefetch_start = prefetch_start;
    navigation_clamp_scroll_to_layout(session);
    if (discover && !session->page.layout_provisional)
        navigation_queue_discovered_visuals(session);
    if (!session->page.layout_provisional)
        navigation_settle_layout_jump(session);
    if (session->page.layout_provisional) {
        session->performance.provisional_extensions++;
        return NAVIGATION_LAYOUT_COMPLETION_EXTENDED;
    }
    session->performance.provisional_completions++;
    return NAVIGATION_LAYOUT_COMPLETION_ADOPTED;
}

NavigationLayoutCompletion navigation_complete_layout(
    NavigationSession *session)
{
    return navigation_complete_layout_step(session, true, NULL, 0);
}

int navigation_bounded_focus_region_end(const NavigationSession *session)
{
    return navigation_layout_provisional(session)
        ? session->page.bounded_focus_region_end : 0;
}

bool navigation_complete_layout_sync(NavigationSession *session)
{
    NavigationLayoutCompletion result =
        navigation_complete_layout_step(session, false, NULL, 0);
    return result == NAVIGATION_LAYOUT_COMPLETION_NONE
        || result == NAVIGATION_LAYOUT_COMPLETION_ADOPTED;
}

/* `node`'s box in the page's layout, when it is the complete layout's own
   and so is the screen from its top down: any box of a complete layout;
   in a provisional one, a box recorded before the cut whose screen lies
   above both the cut and any container the cut may have moved
   (LayoutDocument preview_moved_top). Content above the box precedes it,
   so it is complete too, and no clamp to the shorter extent applies. */
const LayoutNodeBox *navigation_exact_box(const NavigationSession *session,
                                          const lxb_dom_node_t *node)
{
    const LayoutDocument *layout = &session->page.layout;
    const LayoutNodeBox *box = layout_box_for_node(layout, node);
    if (box == NULL || layout->content_limit_y == 0) return box;
    int64_t screen_end = (int64_t) (box->y > 0 ? box->y : 0)
        + session->viewport.css_height;
    if ((size_t) (box - layout->node_boxes) >= layout->preview_cut_box_count
        || screen_end > layout->content_limit_y
        || (layout->preview_moved && screen_end > layout->preview_moved_top))
        return NULL;
    return box;
}

bool navigation_layout_through(NavigationSession *session,
                               const lxb_dom_node_t *const *nodes,
                               size_t count)
{
    if (!navigation_layout_provisional(session)) return true;
    /* A page with a script realm is completed outright, like any reader
       of the whole page (navigation_complete_layout_step). */
    if (session->page.runtime != NULL || nodes == NULL || count == 0
        || count > LAYOUT_THROUGH_TARGETS)
        return navigation_complete_layout_sync(session);
    session->performance.layout_through_builds++;
    NavigationLayoutCompletion result =
        navigation_complete_layout_step(session, false, nodes, count);
    return result != NAVIGATION_LAYOUT_COMPLETION_CANCELLED
        && result != NAVIGATION_LAYOUT_COMPLETION_FAILED;
}

bool navigation_complete_layout_through(NavigationSession *session,
                                        const lxb_dom_node_t *node)
{
    if (!navigation_layout_provisional(session)
        || navigation_exact_box(session, node) != NULL) return true;
    if (!navigation_layout_through(session, &node, 1u)) return false;
    if (!navigation_layout_provisional(session)
        || navigation_exact_box(session, node) != NULL) return true;
    session->performance.layout_through_fallbacks++;
    return navigation_complete_layout_sync(session);
}

void navigation_note_layout_jump(NavigationSession *session,
                                 lxb_dom_node_t *node)
{
    const NavigationEntry *entry = navigation_current(session);
    const LayoutNodeBox *box = node == NULL ? NULL
        : layout_box_for_node(&session->page.layout, node);
    bool noted = entry != NULL && box != NULL
        && navigation_layout_provisional(session);
    session->page.layout_jump_node = noted ? node : NULL;
    session->page.layout_jump_scroll_y = noted ? entry->scroll_y : 0;
    session->page.layout_jump_box_y = noted ? box->y : 0;
}

/* The complete layout just adopted: a reader still where a jump into the
   provisional one left them follows the target if it moved, so the jump
   ends where the complete layout would have put it. The checks above make
   this a guard, counted when it fires. */
static void navigation_settle_layout_jump(NavigationSession *session)
{
    lxb_dom_node_t *node = session->page.layout_jump_node;
    session->page.layout_jump_node = NULL;
    const NavigationEntry *entry = navigation_current(session);
    if (node == NULL || entry == NULL
        || entry->scroll_y != session->page.layout_jump_scroll_y) return;
    const LayoutNodeBox *box = layout_box_for_node(&session->page.layout,
                                                   node);
    if (box == NULL || box->y == session->page.layout_jump_box_y) return;
    session->performance.layout_jump_corrections++;
    int64_t scroll = (int64_t) entry->scroll_y + box->y
        - session->page.layout_jump_box_y;
    int maximum = navigation_max_scroll(session);
    (void) navigation_set_scroll(session, scroll < 0 ? 0
        : (scroll > maximum ? maximum : (int) scroll));
}

/* ---- Scroll anchoring (css-scroll-anchoring-1) --------------------------

   A change above the screen must not move what the reader is looking at:
   the first box in view that both layouts hold is the anchor, and the
   scroll position follows it. */

/* Whether a box moves with the page, or with the content of `scroller` (a
   pinned one does not). */
static bool navigation_box_scrolls(const LayoutDocument *layout,
                                   const LayoutNodeBox *scroller,
                                   const LayoutNodeBox *box)
{
    size_t at = box->command_start;
    const StickyRange *sticky = layout_sticky_range_at(layout, at);
    if (scroller != NULL)
        return sticky == NULL
            || sticky->command_start < scroller->scroll_command_start
            || sticky->command_end > scroller->scroll_command_end;
    for (size_t i = 0; i < layout->fixed_count; i++)
        if (at >= layout->fixed_ranges[i].command_start
            && at < layout->fixed_ranges[i].command_end) return false;
    return sticky == NULL;
}

/* The outermost box around `box` that is wholly in view, or the scroller
   that holds it: content of an inner scroller moves for its own reasons.
   NULL when the anchor is not really in view. The node is in the new
   layout, so its ancestors are live. */
static const LayoutNodeBox *navigation_scroll_anchor_widen(
    const LayoutDocument *layout, const LayoutNodeBox *scroller,
    const LayoutNodeBox *box, int64_t top, int64_t bottom)
{
    const LayoutNodeBox *anchor = box;
    for (lxb_dom_node_t *node = box->node->parent;
         node != NULL && (scroller == NULL || node != scroller->node);
         node = node->parent) {
        const LayoutNodeBox *outer = layout_box_for_node(layout, node);
        if (outer == NULL) continue;
        int64_t outer_bottom = (int64_t) outer->y + outer->height;
        if (outer->clips_y) {
            if (outer->y >= bottom || outer_bottom <= top) return NULL;
            anchor = outer;
        } else if (outer->y >= top && outer_bottom <= bottom) {
            anchor = outer;
        }
    }
    return anchor;
}

/* Whether the page opted the anchor out, or this change is to the anchor's
   own position or that of a box around it: such a move is meant to be
   seen. An attribute change counts without asking which property it set. */
static bool navigation_scroll_anchor_suppressed(
    const NavigationSession *session, lxb_dom_node_t *anchor,
    const ScriptMutationJournal *journal)
{
    for (lxb_dom_node_t *node = anchor; node != NULL; node = node->parent) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        char value[32];
        if (style_retained_property_value(
                &session->page.stylesheet, node, "overflow-anchor",
                sizeof("overflow-anchor") - 1u, value, sizeof(value))
            && strcasecmp(value, "none") == 0) return true;
        for (size_t i = 0; i < journal->count; i++)
            if (journal->records[i].node == node
                && (journal->records[i].effects
                    & (SCRIPT_MUTATION_EFFECTS_ATTRIBUTES
                       | SCRIPT_MUTATION_EFFECT_INLINE_STYLE)) != 0)
                return true;
    }
    return false;
}

/* Whether the change took the node out, or parsed it anew: a moved node no
   longer marks the reader's place, and a new one may have the address of
   another that was freed. The new layout holds the node, so its parents
   are live. */
static bool navigation_scroll_anchor_replaced(
    const lxb_dom_node_t *node, const ScriptMutationJournal *journal)
{
    uint16_t effects = SCRIPT_MUTATION_EFFECT_CHILD_LIST;
    for (const lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
        for (size_t i = 0; i < journal->count; i++)
            if (journal->records[i].node == at
                && (journal->records[i].effects & effects) != 0) return true;
        effects |= SCRIPT_MUTATION_EFFECT_MARKUP;
    }
    return false;
}

/* Whether a box of `from` that is out of the flow is in the flow of `to`.
   Pages take a header out of the flow by the scroll position: following
   that change would undo its cause, and the two would alternate. */
static bool navigation_flow_changed(const LayoutDocument *from,
                                    const LayoutDocument *to)
{
    for (size_t i = 0; i < from->node_box_count; i++) {
        if (from->node_boxes[i].positioned_ancestor_distance == 0) continue;
        const LayoutNodeBox *other =
            layout_box_for_node(to, from->node_boxes[i].node);
        if (other != NULL && other->positioned_ancestor_distance == 0)
            return true;
    }
    return false;
}

/* The place in view that a relayout must not move: what [top, bottom) shows
   of the page, or of `scroller`. */
typedef struct {
    const LayoutNodeBox *was, *is;
} NavigationScrollAnchor;

/* Only the first few boxes in view are tried: a page that replaced all of
   them has no place to keep. */
#define NAVIGATION_SCROLL_ANCHOR_TRIES 32u
static TILEFINCH_OUT_OF_LINE bool navigation_scroll_anchor_find(
    const NavigationSession *session, const LayoutDocument *next,
    const ScriptMutationJournal *journal, const LayoutNodeBox *scroller,
    int64_t top, int64_t bottom, NavigationScrollAnchor *result)
{
    const LayoutDocument *layout = &session->page.layout;
    unsigned tries = 0;
    size_t end = scroller == NULL ? layout->node_box_count
        : (size_t) (scroller - layout->node_boxes);
    /* Boxes are in DOM post-order: the first in view is the innermost of
       the first content in view. */
    for (size_t i = 0; i < end; i++) {
        const LayoutNodeBox *box = &layout->node_boxes[i];
        if (box->y >= bottom || (int64_t) box->y + box->height <= top
            || box->width <= 0
            || (scroller != NULL
                && (box->command_start < scroller->scroll_command_start
                    || box->command_end > scroller->scroll_command_end
                    || box->positioned_ancestor_distance != 0))
            /* Only what a positioned box draws tells whether it is pinned. */
            || (box->command_end <= box->command_start
                && box->positioned_ancestor_distance != 0)
            || !navigation_box_scrolls(layout, scroller, box)) continue;
        /* The change may have removed the node: only the new layout says
           that the pointer is live. */
        bool live = layout_box_for_node(next, box->node) != NULL
            && !navigation_scroll_anchor_replaced(box->node, journal);
        if (live && scroller != NULL
            && !document_flat_node_within(box->node, scroller->node)) continue;
        const LayoutNodeBox *anchor = !live ? NULL
            : navigation_scroll_anchor_widen(layout, scroller, box, top,
                                             bottom);
        const LayoutNodeBox *moved = anchor == NULL ? NULL
            : layout_box_for_node(next, anchor->node);
        if (moved != NULL) {
            *result = (NavigationScrollAnchor) { anchor, moved };
            return !navigation_scroll_anchor_suppressed(
                session, anchor->node, journal);
        }
        if (++tries == NAVIGATION_SCROLL_ANCHOR_TRIES) return false;
    }
    return false;
}

/* How far the reader's place moved between the published layout and the one
   about to replace it. */
static TILEFINCH_OUT_OF_LINE int navigation_scroll_anchor_shift(
    const NavigationSession *session, const LayoutDocument *next,
    const ScriptMutationJournal *journal)
{
    const LayoutDocument *layout = &session->page.layout;
    const NavigationEntry *entry = navigation_current(session);
    if (entry == NULL || entry->scroll_y <= 0 || layout->content_limit_y != 0
        || next->content_limit_y != 0
        || journal->overflowed
        || script_runtime_scroll_requested(session->page.runtime)) return 0;
    int64_t top = entry->scroll_y;
    int64_t bottom = top + session->viewport.css_height;
    /* Nothing above the end of the screen was drawn anew, so nothing in
       view moved. */
    if (session->relayout_damage_valid
        && session->relayout_damage_top >= bottom) return 0;
    NavigationScrollAnchor anchor;
    if (!navigation_scroll_anchor_find(session, next, journal, NULL, top,
                                       bottom, &anchor)) return 0;
    /* A transform moves what is seen, not the place in the page. */
    LayoutNodeBox was, is;
    layout_box_untransformed(layout, anchor.was, &was);
    layout_box_untransformed(next, anchor.is, &is);
    int64_t shift = (int64_t) is.y - was.y;
    if (shift == 0 || shift < INT_MIN || shift > INT_MAX
        || !navigation_box_scrolls(next, NULL, anchor.is)
        || navigation_flow_changed(layout, next)
        || navigation_flow_changed(next, layout)) return 0;
    return (int) shift;
}

/* The same for the scrolled boxes of the page: one that snaps stays at the
   box it rests at, any other keeps its first content in view in place. */
static TILEFINCH_OUT_OF_LINE void navigation_keep_scrollers(
    const NavigationSession *session, LayoutDocument *next,
    const ScriptMutationJournal *journal)
{
    const LayoutDocument *layout = &session->page.layout;
    if (journal->count == 0 || journal->overflowed
        || layout->content_limit_y != 0 || next->content_limit_y != 0) return;
    for (size_t i = 0; i < layout->scroll_container_count; i++) {
        size_t index = layout->scroll_containers[i].node_box_index;
        if (index >= layout->node_box_count) continue;
        const LayoutNodeBox *box = &layout->node_boxes[index];
        const LayoutNodeBox *own = layout_box_for_node(next, box->node);
        if (own == NULL) continue;
        const LayoutNodeBox *rest = layout_scroll_snapped_box(layout, box);
        if (rest != NULL) {
            if (layout_box_for_node(next, rest->node) != NULL
                && !navigation_scroll_anchor_replaced(rest->node, journal))
                layout_scroll_snap_to(next, box->node, rest->node);
            continue;
        }
        if (box->scroll_y == 0) continue;
        int64_t top = (int64_t) box->y + box->clip_inset_top + box->scroll_y;
        NavigationScrollAnchor anchor;
        if (!navigation_scroll_anchor_find(session, next, journal, box, top,
                                           top + box->client_height, &anchor))
            continue;
        int64_t shift = ((int64_t) anchor.is->y - own->y)
            - ((int64_t) anchor.was->y - box->y);
        if (shift != 0 && shift + box->scroll_y > INT_MIN
            && shift + box->scroll_y < INT_MAX)
            (void) layout_scroll_node(next, box->node, own->scroll_x,
                                      (int) (shift + box->scroll_y));
    }
}

/* ---- Changes inside content that renders nothing -----------------------

   A consent stub inserting a display:none <iframe>, a script appended to
   <body>, an attribute written inside a closed menu: none of these can move
   a pixel, yet each used to cost a full relayout (3.5 s on a front page on
   the PSP). A journal is skipped only when every record is proven inert:

   - its change lies inside an element that computes display:none now (the
     outermost such element on its path: `hidden`, resolved through the
     page's reuse cache exactly as layout resolves it, after the journal's
     invalidations), and that element rendered nothing before either: a
     record whose own element is `hidden` must not be able to have changed
     its display (an insertion, which did not exist before; an allow-listed
     attribute or a non-display inline property that no selector reads);
   - it cannot restyle anything outside `hidden`: no :empty flip of the
     element whose children changed unless `hidden` lies above it, no
     sibling-position answer of an earlier sibling (layout's trailing-key
     facts) or later one (only siblings inserted this turn may follow a
     self-hidden insertion), and no :has() answer (the sheet's :has() plan
     walk finds nothing to drop or mark).

   Every other record keeps the ordinary relayout. Layout numbers list items
   whether or not they render, so a hidden <li> of its own never skips. */
bool navigation_journal_inserted(void *context,
                                        const lxb_dom_node_t *node)
{
    const ScriptMutationJournal *mutations = context;
    for (size_t i = 0; i < mutations->count; i++) {
        const ScriptMutationRecord *record = &mutations->records[i];
        if (record->kind == SCRIPT_MUTATION_CHILD_LIST
            && record->inserted_from_detached && record->node == node)
            return true;
    }
    return false;
}

/* The outermost element on the path from the root to `node` (inclusive)
   that computes display:none, or NULL when the path renders, leaves the
   document, crosses a non-element (a shadow root), or passes through an
   element whose hidden content escapes the box tree. */
static bool navigation_node_is_hidden_input(lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || node->ns != LXB_NS_HTML || node->local_name != LXB_TAG_INPUT) {
        return false;
    }
    size_t length = 0;
    const char *type = document_attribute(node, "type", &length);
    return type != NULL && length == 6u
        && strncasecmp(type, "hidden", 6u) == 0;
}

static lxb_dom_node_t *navigation_display_none_root(
    NavigationSession *session, lxb_dom_node_t *node)
{
    lxb_dom_node_t *path[64];
    size_t count = 0;
    lxb_dom_node_t *at = node;
    if (at != NULL && at->type == LXB_DOM_NODE_TYPE_TEXT) at = at->parent;
    for (; at != NULL && at->type != LXB_DOM_NODE_TYPE_DOCUMENT;
         at = at->parent) {
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT
            || count == sizeof(path) / sizeof(path[0])
            || layout_hidden_content_escapes(at)) return NULL;
        path[count++] = at;
    }
    if (at == NULL) return NULL;
    ComputedStyle style = layout_initial_root_style();
    while (count != 0) {
        lxb_dom_node_t *current = path[--count];
        if (navigation_node_is_hidden_input(current)) return current;
        ComputedStyle next;
        layout_reuse_cache_resolve_style(
            session->page.layout_reuse, &session->page.stylesheet,
            session->fonts, current, &style, &next);
        if (next.display == DISPLAY_NONE) return current;
        style = next;
    }
    return NULL;
}

static bool navigation_strictly_within(const lxb_dom_node_t *node,
                                       const lxb_dom_node_t *ancestor)
{
    if (node == NULL || ancestor == NULL || node == ancestor) return false;
    for (const lxb_dom_node_t *at = node->parent; at != NULL; at = at->parent)
        if (at == ancestor) return true;
    return false;
}

/* Whether `element` keeps a child that defeats :empty (an element, or text
   with data, as style matching counts them) other than `except` and the
   children inserted this turn. */
static bool navigation_keeps_nonempty_child(
    const ScriptMutationJournal *mutations, const lxb_dom_node_t *element,
    const lxb_dom_node_t *except)
{
    size_t visited = 0;
    for (lxb_dom_node_t *child = element->first_child; child != NULL;
         child = child->next) {
        if (++visited > 512u) return false;
        if (child == except
            || navigation_journal_inserted((void *) mutations, child))
            continue;
        if (child->type == LXB_DOM_NODE_TYPE_ELEMENT) return true;
        if (child->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = document_text_data(child, &length);
            if (text != NULL && length != 0) return true;
        }
    }
    return false;
}

/* An attribute whose value no presentational mapping or UA rule reads:
   writing it cannot change the display of the element that carries it,
   provided no author selector names it either. */
static bool navigation_attribute_inert_when_hidden(const Stylesheet *sheet,
                                                   const char *attribute)
{
    static const char *const names[] = {
        "name", "title", "src", "srcdoc", "allow", "allowfullscreen",
        "sandbox", "loading", "referrerpolicy", "role", "tabindex", "alt",
        "async", "defer", "nonce", "crossorigin", "integrity", "charset"
    };
    bool known = (strncmp(attribute, "data-", 5u) == 0
                  && strncmp(attribute, "data-tilefinch", 14u) != 0)
        || strncmp(attribute, "aria-", 5u) == 0;
    for (size_t i = 0; !known && i < sizeof(names) / sizeof(names[0]); i++)
        known = strcmp(attribute, names[i]) == 0;
    return known && !navigation_selector_mentions_attribute(sheet, attribute);
}

NavigationHiddenRefusal navigation_hidden_record_refusal(
    NavigationSession *session, const ScriptMutationJournal *mutations,
    const ScriptMutationRecord *record, bool *head_checked)
{
    const Stylesheet *sheet = &session->page.stylesheet;
    uint32_t serial = mutations->has_serial_mixed ? 0 : mutations->has_serial;
    lxb_dom_node_t *node = record->node;
    /* A hidden control still counts in its form and its radio group. */
    if ((record->kind == SCRIPT_MUTATION_CHILD_LIST
            || record->kind == SCRIPT_MUTATION_TEXT
            || record->kind == SCRIPT_MUTATION_INNER_HTML)
        && record->touches_controls
        && layout_reuse_reads_controls(session->page.layout_reuse))
        return NAVIGATION_HIDDEN_REFUSED("controls");
    switch (record->kind) {
    case SCRIPT_MUTATION_HEAD_SCRIPT:
        /* A relational record is checked for its own node. */
        if ((!*head_checked || record->relational)
            && !navigation_head_scripts_are_nonvisual(
                   &session->page, record->relational, node))
            return NAVIGATION_HIDDEN_REFUSED("head");
        *head_checked = true;
        return 0;
    case SCRIPT_MUTATION_CHILD_LIST:
        if (record->inserted_from_detached) {
            if (node == NULL || !navigation_node_connected(node))
                return NAVIGATION_HIDDEN_REFUSED("insert-gone");
            lxb_dom_node_t *parent = node->parent;
            if (parent == NULL || parent->type != LXB_DOM_NODE_TYPE_ELEMENT)
                return NAVIGATION_HIDDEN_REFUSED("insert-parent");
            lxb_dom_node_t *hidden =
                navigation_display_none_root(session, node);
            if (hidden == NULL) return NAVIGATION_HIDDEN_REFUSED("insert-renders");
            if (hidden == node) {
                if (node->local_name == LXB_TAG_LI) return NAVIGATION_HIDDEN_REFUSED("insert-li");
                if (layout_insertion_reaches_siblings(
                        session->page.layout_reuse, sheet, node,
                        navigation_journal_inserted, (void *) mutations))
                    return NAVIGATION_HIDDEN_REFUSED("insert-siblings");
            }
            if (!navigation_strictly_within(parent, hidden)
                && !navigation_keeps_nonempty_child(mutations, parent, NULL))
                return NAVIGATION_HIDDEN_REFUSED("insert-empty");
            if (record->relational
                && !layout_tree_change_has_inert(
                       session->page.layout_reuse, sheet, node, parent,
                       record->has_entries, serial))
                return NAVIGATION_HIDDEN_REFUSED("insert-has");
            return 0;
        }
        /* A removal; a node still connected was moved. */
        if (node != NULL && navigation_node_connected(node)) return NAVIGATION_HIDDEN_REFUSED("move");
        if (record->scope == NULL
            || !navigation_node_connected(record->scope)
            || record->scope->type != LXB_DOM_NODE_TYPE_ELEMENT)
            return NAVIGATION_HIDDEN_REFUSED("remove-scope");
        {
            lxb_dom_node_t *hidden =
                navigation_display_none_root(session, record->scope);
            if (hidden == NULL) return NAVIGATION_HIDDEN_REFUSED("remove-renders");
            /* Still nonempty now, so nonempty before: no :empty flip. */
            if (hidden == record->scope
                && !navigation_keeps_nonempty_child(
                       mutations, record->scope, NULL))
                return NAVIGATION_HIDDEN_REFUSED("remove-empty");
            /* A freed subtree's keys are gone: only the plan can tell. */
            if (record->relational
                && (node == NULL
                    ? !layout_has_tree_change_inert(
                          sheet, record->scope, record->has_entries, serial)
                    : !layout_tree_change_has_inert(
                          session->page.layout_reuse, sheet, node,
                          record->scope, record->has_entries, serial)))
                return NAVIGATION_HIDDEN_REFUSED("remove-has");
        }
        return 0;
    case SCRIPT_MUTATION_TEXT:
    case SCRIPT_MUTATION_INNER_HTML:
    {
        if (node == NULL || !navigation_node_connected(node)) return NAVIGATION_HIDDEN_REFUSED("text-gone");
        lxb_dom_node_t *element = node->type == LXB_DOM_NODE_TYPE_ELEMENT
            ? node : node->parent;
        if (element == NULL || element->type != LXB_DOM_NODE_TYPE_ELEMENT)
            return NAVIGATION_HIDDEN_REFUSED("text-parent");
        lxb_dom_node_t *hidden = navigation_display_none_root(session, element);
        if (hidden == NULL) return NAVIGATION_HIDDEN_REFUSED("text-renders");
        /* Its old children are unknown: only an element still holding
           another nonempty child cannot have flipped :empty. */
        if (!navigation_strictly_within(element, hidden)
            && (record->kind == SCRIPT_MUTATION_INNER_HTML || element == node
                || !navigation_keeps_nonempty_child(mutations, element,
                                                    node)))
            return NAVIGATION_HIDDEN_REFUSED("text-empty");
        /* innerHTML's old children are gone: only the plan can tell. */
        if (record->relational
            && (record->kind == SCRIPT_MUTATION_INNER_HTML
                ? !layout_has_tree_change_inert(
                      sheet, element, record->has_entries, serial)
                : !layout_tree_change_has_inert(
                      session->page.layout_reuse, sheet, NULL, element,
                      record->has_entries, serial)))
            return NAVIGATION_HIDDEN_REFUSED("text-has");
        return 0;
    }
    case SCRIPT_MUTATION_ATTRIBUTE:
    case SCRIPT_MUTATION_INLINE_STYLE:
    {
        if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
            || !navigation_node_connected(node)) return NAVIGATION_HIDDEN_REFUSED("attribute-gone");
        /* Author data-* bookkeeping attributes that no selector (including
           :has()) and no attr() declaration observes have no visual effect
           even on visible elements. */
        if ((record->effects & SCRIPT_MUTATION_EFFECT_AUTHOR_DATA) != 0
            && strcmp(record->attribute, "data-placeholder") != 0) {
            size_t attr_length = strlen(record->attribute);
            if (attr_length < SCRIPT_MUTATION_ATTRIBUTE_LIMIT - 1u
                && !stylesheet_selectors_reference_attribute_prefix(
                       sheet, record->attribute, attr_length)
                && !stylesheet_declarations_read_attribute(
                       sheet, record->attribute, attr_length)) {
                return 0;
            }
        }
        if (record->relational
            && !(record->kind == SCRIPT_MUTATION_ATTRIBUTE
                 && (navigation_attribute_inert_when_hidden(sheet,
                                                            record->attribute)
                     || (navigation_node_is_hidden_input(node)
                         && strcmp(record->attribute, "value") == 0
                         && !navigation_selector_mentions_attribute(sheet,
                                                                    "value"))))
            && !(record->kind == SCRIPT_MUTATION_INLINE_STYLE
                 && !navigation_selector_mentions_attribute(sheet, "style")))
            return NAVIGATION_HIDDEN_REFUSED("attribute-has");
        lxb_dom_node_t *hidden = navigation_display_none_root(session, node);
        if (hidden == NULL) return NAVIGATION_HIDDEN_REFUSED("attribute-renders");
        if (hidden != node) return 0;
        /* The element that hides its subtree: the write must not have been
           able to change its display, nor reach its siblings. */
        if (record->kind == SCRIPT_MUTATION_ATTRIBUTE) {
            if (navigation_attribute_inert_when_hidden(sheet, record->attribute))
                return 0;
            /* A hidden input never renders regardless of value, and is barred
               from constraint validation and :placeholder-shown; only an
               author [value] selector can observe the write. */
            if (navigation_node_is_hidden_input(node)
                && strcmp(record->attribute, "value") == 0
                && !navigation_selector_mentions_attribute(sheet, "value"))
                return 0;
            return NAVIGATION_HIDDEN_REFUSED("attribute-own");
        }
        if (record->attribute[0] == '\0'
            || strlen(record->attribute) >= SCRIPT_MUTATION_ATTRIBUTE_LIMIT - 1u
            || strcmp(record->attribute, "display") == 0
            || strcmp(record->attribute, "all") == 0
            || strncmp(record->attribute, "--", 2u) == 0
            || navigation_selector_mentions_attribute(sheet, "style"))
            return NAVIGATION_HIDDEN_REFUSED("style-own");
        return 0;
    }
    default:
        return NAVIGATION_HIDDEN_REFUSED("kind");
    }
}

/* Tree, text, attribute and inline style writes: what the hidden-content
   and unchanged-tree proofs can reason about. A canvas publication and a
   change the bridge could not classify are neither. */
#define NAVIGATION_TREE_AND_STYLE_EFFECTS \
    (SCRIPT_MUTATION_EFFECT_HEAD_SCRIPT | SCRIPT_MUTATION_EFFECT_CHILD_LIST \
     | SCRIPT_MUTATION_EFFECT_INSERTED | SCRIPT_MUTATION_EFFECT_TEXT \
     | SCRIPT_MUTATION_EFFECT_MARKUP | SCRIPT_MUTATION_EFFECTS_ATTRIBUTES \
     | SCRIPT_MUTATION_EFFECT_INLINE_STYLE)

/* Whether the journal changed only content that renders nothing (see
   above). `reuse_prepared` reports that the journal's layout reuse
   invalidations were applied; the caller must not apply them again. */
static bool navigation_mutations_are_hidden_only(
    NavigationSession *session, ScriptMutationJournal *mutations,
    bool *reuse_prepared, const bool *local_focus)
{
    if (session->page.layout_reuse == NULL) return false;
    SCRIPT_MUTATION_FACTS_WITHIN(mutations, NAVIGATION_TREE_AND_STYLE_EFFECTS,
                                 "hidden-only");
    /* A canvas publication or an unclassified change is not hidden work.
       The plan vouched for the journal (can_keep_geometry). */
    if (!script_mutations_only(mutations, NAVIGATION_TREE_AND_STYLE_EFFECTS))
        return false;
    /* Resolve against styles the journal's changes already invalidated. */
    navigation_prepare_layout_reuse(session, mutations, false, local_focus);
    *reuse_prepared = true;
    bool head_checked = false;
    for (size_t i = 0; i < mutations->count; i++) {
        /* Inserted from a detached tree and gone again in the same turn
           (a measurement probe): the tree is as it was. */
        if (navigation_mutation_is_transient(mutations, i)) continue;
        NavigationHiddenRefusal refusal = navigation_hidden_record_refusal(
            session, mutations, &mutations->records[i], &head_checked);
        if (!refusal) continue;
#ifndef TILEFINCH_NO_TRACE
        if (getenv("TILEFINCH_TRACE_MUTATION_JOURNAL") != NULL)
            fprintf(stderr, "hidden-relayout refused=%s record=%zu/%zu\n",
                    refusal, i, mutations->count);
#endif
        return false;
    }
    return true;
}

/* Whether the journal left the document's tree exactly as it was: every
   record is transient (navigation_mutation_is_transient) or names a node
   that has left the document since, by way of transient content (a
   removal from a connected parent names that parent as its scope, and a
   write to a connected node names that node). Nothing that renders
   changed, so the published layout stands. A conservative resource scan
   only asks whether the resources moved: the fingerprint says they did
   not. Shadow trees are not reachable through parents, so a page with
   one in the document keeps the ordinary path, as does a turn whose read
   installed a sheet change (ruled out by the plan). */
static bool navigation_mutations_left_tree_unchanged(
    NavigationSession *session, const ScriptMutationJournal *mutations)
{
    if (script_runtime_has_shadow_roots(session->page.runtime)) return false;
    SCRIPT_MUTATION_FACTS_WITHIN(mutations, NAVIGATION_TREE_AND_STYLE_EFFECTS,
                                 "left-tree-unchanged");
    if (!script_mutations_only(mutations, NAVIGATION_TREE_AND_STYLE_EFFECTS))
        return false;
    for (size_t i = 0; i < mutations->count; i++) {
        const ScriptMutationRecord *record = &mutations->records[i];
        /* A retired record no longer says where it was. */
        if (record->node == NULL) return false;
        if (navigation_mutation_is_transient(mutations, i)) continue;
        if (navigation_node_connected(record->node)
            || (record->scope != NULL
                && navigation_node_connected(record->scope))) return false;
    }
    if (mutations->conservative_resource_scan) {
        uint64_t fingerprint = 0;
        if (!navigation_resource_fingerprint(
                session, &session->page.document, &fingerprint)
            || fingerprint != session->resource_fingerprint) return false;
    }
    return true;
}

static bool navigation_relayout_body(NavigationSession *session,
                                     NavigationRelayoutRecovery *recovery,
                                     bool *restart_after_retirement);

/* These writes leave every node and text buffer borrowed by the incumbent
   intact. Structural/text mutations, dropped journal entries and resource
   replacement remain owner-only: the old display list may no longer be safe
   even if a later layout happens to look unchanged. Generated attr() content
   is retained in layout-owned storage, not in the changed attribute buffer. */
static bool navigation_mutations_keep_committed_layout_servable(
    const ScriptMutationJournal *mutations)
{
    if (!script_mutations_exact(mutations, SCRIPT_MUTATIONS_OWE_FOR_LAYOUT))
        return false;
    SCRIPT_MUTATION_FACTS_WITHIN(
        mutations, SCRIPT_MUTATION_EFFECT_INLINE_STYLE
            | SCRIPT_MUTATION_EFFECT_CLASS
            | SCRIPT_MUTATION_EFFECT_STYLE_ATTRIBUTE
            | SCRIPT_MUTATION_EFFECT_FOCUS_MARKER, "keep-servable");
    return script_mutations_only(
        mutations, SCRIPT_MUTATION_EFFECT_INLINE_STYLE
            | SCRIPT_MUTATION_EFFECT_CLASS
            | SCRIPT_MUTATION_EFFECT_STYLE_ATTRIBUTE
            | SCRIPT_MUTATION_EFFECT_FOCUS_MARKER);
}

#if !defined(TILEFINCH_NO_TRACE) && !defined(__PSP__)
#include "navigation/style_append_verify.inc"
#endif

bool navigation_relayout(NavigationSession *session)
{
    unsigned ledger = work_ledger_enter(WORK_LEDGER_LAYOUT);
    /* A jump's target moves with this change as with any other: it is no
       provisional difference for the completion to correct. */
    if (session != NULL) {
        session->page.layout_jump_node = NULL;
        /* Only a build sets this; a relayout that fails before its own
           must not answer for an earlier one. */
        session->layout_build_cancelled = false;
    }
#ifndef TILEFINCH_NO_TRACE
    /* One line per relayout (TILEFINCH_TRACE_RELAYOUT_CENSUS): which path
       it took, how long, and how many element styles its build resolved. */
    bool census = session != NULL
        && getenv("TILEFINCH_TRACE_RELAYOUT_CENSUS") != NULL;
    NavigationPerformance before = {0};
    LayoutReuseStats styles_before = {0};
    uint64_t cache_before = 0;
    uint64_t census_started = 0;
    if (census) {
        before = session->performance;
        layout_reuse_cache_stats(session->page.layout_reuse, &styles_before);
        cache_before = navigation_relayout_cache_instance(session);
        census_started = navigation_now_us();
    }
#endif
    NavigationRelayoutRecovery recovery;
    recovery.fonts = NULL;
    recovery.count = 0;
    bool ok = false;
    bool was_loaded = session != NULL && session->page.loaded;
    size_t failures_before = was_loaded ? session->budget->failure_count : 0;
    size_t injections_before =
        was_loaded ? session->budget->injected_failure_count : 0;
    ImageLayoutBoxes image_boxes;
#if !defined(TILEFINCH_NO_TRACE) && !defined(__PSP__)
    size_t verify_appends =
        session == NULL ? 0 : session->performance.mutation_style_appends;
#endif
    navigation_lend_image_boxes(session, &image_boxes);
    for (unsigned attempt = 0; attempt < 2u; attempt++) {
        bool restart = false;
        ok = navigation_relayout_body(session, &recovery, &restart);
        if (!restart) break;
        /* The restart rebuilt the DOM it describes. */
        navigation_return_image_boxes(session, &image_boxes);
    }
    navigation_return_image_boxes(session, &image_boxes);
    if (recovery.fonts != NULL)
        stylesheet_release_web_fonts(session->budget, recovery.fonts);
#if !defined(TILEFINCH_NO_TRACE) && !defined(__PSP__)
    if (ok && session->performance.mutation_style_appends != verify_appends)
        navigation_verify_style_append(session);
#endif
    /* A refused update that retired the page says why when memory refused
       it: the frontend otherwise has only "page update failed". Synthetic
       faults keep that generic report. */
    if (!ok && was_loaded && !session->page.loaded
        && layout_pressure(session, failures_before, injections_before))
        snprintf(session->last_error, sizeof(session->last_error), "%s",
                 NAVIGATION_PAGE_OUT_OF_MEMORY_ERROR);
#ifndef TILEFINCH_NO_TRACE
    if (census) {
        const NavigationPerformance *after = &session->performance;
        LayoutReuseStats styles_after = {0};
        layout_reuse_cache_stats(session->page.layout_reuse, &styles_after);
        bool same_cache = cache_before == navigation_relayout_cache_instance(session);
        if (!same_cache) styles_before = (LayoutReuseStats) {0};
        const char *kind =
            after->full_relayouts != before.full_relayouts ? "full"
            : after->bounded_focus_relayouts != before.bounded_focus_relayouts
                ? "bounded"
            : after->bounded_focus_fallbacks != before.bounded_focus_fallbacks
                ? "bounded-fallback"
            : after->fast_relayouts != before.fast_relayouts ? "build"
            : after->hidden_relayout_skips != before.hidden_relayout_skips
                ? "skip-hidden"
            : after->transient_relayout_skips != before.transient_relayout_skips
                ? "skip-transient"
            : after->semantic_relayout_skips != before.semantic_relayout_skips
                ? "skip-semantic"
            : after->focus_outline_relayout_skips
                      != before.focus_outline_relayout_skips
                  || after->focus_paint_relayout_skips
                         != before.focus_paint_relayout_skips
                ? "skip-focus" : "other";
        fprintf(stderr,
                "relayout-census kind=%s ok=%d us=%llu styles=%zu/%zu "
                "resets=%zu commands=%zu height=%d cache-replaced=%d\n", kind, (int) ok,
                (unsigned long long) (navigation_now_us() - census_started),
                styles_after.style_hits - styles_before.style_hits,
                styles_after.style_misses - styles_before.style_misses,
                styles_after.full_resets - styles_before.full_resets,
                session->page.layout.count, session->page.layout.height, !same_cache);
    }
#endif
    work_ledger_leave(ledger);
    return ok;
}

/* A journal of nothing but the frontend's focus markers. */
static bool navigation_journal_focus_markers_only(
    const ScriptMutationJournal *mutations)
{
    /* The planner already ruled out incomplete or resource journals. */
    SCRIPT_MUTATION_FACTS_WITHIN(mutations,
                                 SCRIPT_MUTATION_EFFECT_FOCUS_MARKER,
                                 "focus-markers-only");
    return script_mutations_only(mutations,
                                 SCRIPT_MUTATION_EFFECT_FOCUS_MARKER);
}

/* Bounded focus relayout: a focus move on a page with a script realm lays
   out the viewport plus two screens (the scriptless relayout preview's
   shape) and leaves the rest to idle completion, which input preempts.
   A focus move re-flows the whole document today (the SC-1 form: 238 of
   317 ms per move on the PSP), although the reader sees one screen.

   It is offered only where the result can be held to the rule that script
   never observes a truncated layout (js_rt_bridge_layout): a page without
   container queries (their state would be collected from the truncated
   geometry and reach getComputedStyle), with room for the complete build
   that must follow, that has not been refused bounding (see
   NavigationPage bounded_focus_refused). The worker then proves the
   result's region before publishing it (navigation_bounded_focus_region). */
static bool navigation_bounded_focus_eligible(
    const NavigationSession *session, const ScriptMutationJournal *mutations)
{
    const NavigationPage *page = &session->page;
    if (page->runtime == NULL || !page->loaded || page->bounded_focus_refused
        || session->viewport.css_height <= 0
        || !navigation_journal_focus_markers_only(mutations)
        || stylesheet_has_container_queries(&page->stylesheet)
        || style_container_layout_state_present(&page->stylesheet))
        return false;
    /* The complete build that follows (idle, script or input) holds a whole
       layout beside this one: keep twice its size in reserve. A truncated
       incumbent (the previous bounded move's) holds a few screens, so the
       last complete layout's size is the prediction. */
    bool complete = page->layout.content_limit_y == 0;
    size_t commands = complete ? page->layout.count
        : page->layout_complete_commands;
    size_t boxes = complete ? page->layout.node_box_count
        : page->layout_complete_node_boxes;
    if (commands < page->layout.count) commands = page->layout.count;
    if (boxes < page->layout.node_box_count) boxes = page->layout.node_box_count;
    size_t estimate = commands * sizeof(DrawCommand)
        + boxes * sizeof(LayoutNodeBox);
    return !budget_pressure_required(session->budget, estimate, estimate);
}

/* What a relayout must do, classified from the session's rebuild state and
   the consumed mutation journal before any of its work runs. It reads both
   and writes neither. navigation_relayout_body refines the plan as its work
   reports back: a style append can settle the sheet, a changed resource
   fingerprint or a refused image rebuild can force the full rebuild. */
static NavigationRelayoutPlan navigation_relayout_plan(
    const NavigationSession *session, const ScriptMutationJournal *mutations,
    bool mutation_driven)
{
    NavigationRelayoutPlan plan = {.mutation_driven = mutation_driven};
    SCRIPT_MUTATION_FACTS_CHECK(mutations, "relayout-plan");
    /* A sheet whose sources were bounded out by a retirement holds
       shadow-only adopted rules it now refuses everywhere (fail closed).
       Rebuild it rather than lay out its components unstyled. */
    const Stylesheet *page_sheet = &session->page.stylesheet;
    plan.rebuild_bounded_out_sheet = page_sheet->style_sources_bounded_out
        && page_sheet->scopes.adopted_source_count != 0
        && page_sheet->scopes.adopted_shadow_only_mask != 0;
    bool style_rebuild_required = session->style_rebuild_required
        || plan.rebuild_bounded_out_sheet;
    plan.conservative_scan = !mutation_driven
        || mutations->conservative_resource_scan;
    plan.full_rebuild = style_rebuild_required
        || mutations->resource_rebuild_required;
    plan.style_append_tried = mutation_driven
        && !style_rebuild_required
        && mutations->resource_rebuild_required
        && !mutations->retirement_unobserved;
    plan.image_resource_scan = mutation_driven
        && mutations->image_resource_scan_required;
    plan.image_resource_refresh = mutation_driven
        && (mutations->image_resource_refresh_required
            || navigation_svg_definition_arrived(&session->page.images,
                                                 mutations));
    /* Include work inferred from the live image table, not just the
       journal's explicit refresh flags. */
    plan.pause_image_preloads = plan.full_rebuild || plan.conservative_scan
        || plan.image_resource_scan || plan.image_resource_refresh;
    /* A dropped record can hide another SVG root requiring refresh. */
    plan.image_rebuild = plan.image_resource_refresh
        && script_mutations_trust(mutations) != SCRIPT_MUTATIONS_COMPLETE;
    /* Decide before append/settlement can clear the outstanding work.
       No paint, skip or viewport-only proof may waive these obligations. */
    plan.can_keep_geometry = mutation_driven && mutations->count != 0
        && !plan.full_rebuild
        && script_mutations_exact(mutations,
                                  SCRIPT_MUTATIONS_OWE_SHEET
                                      | SCRIPT_MUTATIONS_OWE_IMAGE_TABLE)
        && !plan.image_resource_scan && !plan.image_resource_refresh
        && !session->page.read_sheet_settle.pending;
    plan.bounded_focus = plan.can_keep_geometry && !plan.conservative_scan
        && navigation_bounded_focus_eligible(session, mutations);
    return plan;
}

#if !defined(__PSP__)
NavigationRelayoutPlan navigation_test_relayout_plan(
    const NavigationSession *session, const ScriptMutationJournal *mutations,
    bool mutation_driven)
{
    return navigation_relayout_plan(session, mutations, mutation_driven);
}
#endif

/* What a relayout's worker needs besides its plan: the consumed journal,
   the history entry, the start stamp and the resource fingerprint the plan
   settled on. */
typedef struct {
    ScriptMutationJournal *mutations;
    NavigationRelayoutRecovery *recovery;
    const NavigationEntry *entry;
    uint64_t started;
    uint64_t fingerprint;
    int image_damage[4]; /* left, top, right, bottom of replaced rasters */
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    bool full_style_rebuild;
#endif
#if NAVIGATION_RELAYOUT_PHASE_LOG
    /* The prepare-span stamps navigation_log_prepare_phases reports. */
    uint64_t append_started;
    uint64_t append_before[5];
    uint64_t decided;
    uint64_t reuse_prepared;
    uint64_t images_done;
    LayoutReuseStats images_before;
    LayoutReuseStats images_after;
    uint64_t image_instance, build_instance;
#endif
} NavigationRelayoutPass;

/* The bounded focus build (NavigationRelayoutPlan bounded_focus): the
   viewport plus two screens, extended to keep the journal's nodes (the
   focus that left and the one that arrived) a screen inside the region.
   A result whose region cannot be proven is discarded for the complete
   build, and the page stops bounding: the failing structure (a late
   positioned box, a long table) is still there at the next move. */
static bool navigation_build_bounded_focus_layout(
    NavigationSession *session, LayoutDocument *next,
    const ScriptMutationJournal *mutations, int *region_end)
{
    *region_end = 0;
    const LayoutDocument *incumbent = &session->page.layout;
    int viewport = session->viewport.css_height;
    int64_t minimum = 0;
    for (size_t i = 0; i < mutations->count; i++) {
        const LayoutNodeBox *box =
            layout_box_for_node(incumbent, mutations->records[i].node);
        if (box == NULL) continue;
        int64_t reach = (int64_t) box->y + box->height + 3 * (int64_t) viewport;
        if (reach > minimum) minimum = reach;
    }
    int limit = 0;
    if (!navigation_build_provisional_layout_limit(
            session, next, incumbent->height,
            minimum > INT_MAX ? INT_MAX : (int) minimum, &limit, NULL, 0, NULL))
        return false;
    if (next->content_limit_y == 0) return true;
    /* The page's extent (scroll range, scrollbar): the incumbent's, moved
       by however far this change moved the nearest element completed
       before the cut (and complete in the incumbent too), which everything
       after it follows in ordinary flow. The complete build corrects it if
       the flow was not ordinary. */
    size_t complete_before = incumbent->content_limit_y == 0
        ? incumbent->node_box_count : incumbent->preview_cut_box_count;
    int64_t height = incumbent->height;
    size_t cut_boxes = next->preview_cut_box_count < next->node_box_count
        ? next->preview_cut_box_count : next->node_box_count;
    for (size_t at = cut_boxes, tried = 0; at != 0 && tried < 64u;
         at--, tried++) {
        const LayoutNodeBox *last = &next->node_boxes[at - 1u];
        const LayoutNodeBox *before =
            layout_box_for_node(incumbent, last->node);
        if (before == NULL
            || (size_t) (before - incumbent->node_boxes) >= complete_before)
            continue;
        height += ((int64_t) last->y + last->height)
            - ((int64_t) before->y + before->height);
        break;
    }
    if (height < next->content_limit_y) height = next->content_limit_y;
    next->height = height > INT_MAX ? INT_MAX : (int) height;
    if (next->scroll_width < incumbent->scroll_width)
        next->scroll_width = incumbent->scroll_width;
    /* The region stops a screen short of the build's limit: content that
       moved there with this focus change (a row grown above it) is not
       mistaken for content the cut lost. The proof compares against the
       incumbent, which is evidence only where it is itself the complete
       layout's own: a bounded incumbent's region bounds this one too
       (content its cut lost below that region is missing from both). */
    int proof_limit = limit - viewport;
    if (incumbent->content_limit_y != 0) {
        int proven = navigation_bounded_focus_region_end(session);
        if (proof_limit > proven) proof_limit = proven;
    }
    *region_end = navigation_bounded_focus_region(
        session, incumbent, next, mutations, proof_limit);
    if (*region_end != 0) {
        session->performance.bounded_focus_relayouts++;
        return true;
    }
    session->performance.bounded_focus_fallbacks++;
    session->page.bounded_focus_refused = true;
    layout_destroy(next);
    memset(next, 0, sizeof(*next));
    return navigation_build_layout(session, next, session->fonts,
                                   session->images);
}

/* The incremental relayout: build the next layout against the retained
   sheet (or adopt the forced-geometry layout, or a provisional prefix),
   measure its damage against the incumbent and publish it. */
static TILEFINCH_OUT_OF_LINE bool navigation_relayout_incremental(
    NavigationSession *session, const NavigationRelayoutPlan *plan,
    const NavigationRelayoutPass *pass)
{
    const ScriptMutationJournal *mutations = pass->mutations;
    uint64_t started = pass->started;
    uint64_t fingerprint = pass->fingerprint;
    if (plan->image_resource_scan || plan->image_resource_refresh || plan->image_rebuild) {
        session->resource_fingerprint = fingerprint;
        navigation_note_committed_fingerprint(session);
    }
    navigation_evict_layout_reuse_under_pressure(session);
    LayoutDocument next = {0};
    size_t failures_before = session->budget->failure_count;
    size_t injected_failures_before = session->budget->injected_failure_count;
    int incumbent_height = session->page.layout.height;
    bool incumbent_released = false, realm_retired = false;
#ifdef TILEFINCH_TEST_FAULTS
    bool injected_refusal =
        navigation_test_consume_same_document_relayout_refusal();
    if (injected_refusal)
        budget_inject_failure_after(session->budget, 0u);
#endif
    TF_PROBE_SNAPSHOT(uint64_t, relayout_prepared, navigation_now_us());
    bool provisional = navigation_relayout_preview_eligible(session);
    bool bounded = plan->bounded_focus && !provisional
        && !plan->image_rebuild && !plan->image_resource_scan
        && !plan->image_resource_refresh && !plan->style_append_tried;
    int bounded_region_end = 0;
    bool servable = !plan->image_rebuild && !plan->image_resource_refresh
        && (!plan->mutation_driven
            || navigation_mutations_keep_committed_layout_servable(
                   mutations));
    /* A stable incumbent can serve scroll feedback during either a full
       replacement or a scriptless preview. JS reflection is deferred to
       a later owner turn after adoption, so the checkpoint cannot mutate
       the DOM underneath either layout. Author turns and destructive
       journals stay queued. */
    if (servable) {
        session->committed_layout_servable = true;
        (void) tilefinch_platform_cooperate_at(
            "page-scroll-servable", 1,
            TILEFINCH_COOPERATE_SCROLL_SERVABLE);
    }
    /* Forced geometry already performed the complete flow for this exact
       generation. Resource work must be settled without replacing any
       borrowed image storage before ownership can move to presentation. */
    bool geometry_adopted = plan->mutation_driven && !provisional
        && !session->page.web_font_publication_pending
        && !plan->style_append_tried && !plan->image_rebuild
        && ((!plan->image_resource_scan && !plan->image_resource_refresh)
            || plan->image_table_unchanged)
        && script_mutations_exact(mutations, SCRIPT_MUTATIONS_OWE_SOURCES)
        && script_runtime_take_geometry_layout(session->page.runtime,
            &session->viewport, &next);
    /* Newly discovered image sizes and their containing boxes can change
       the measured container geometry without changing any query result.
       Keep those sizes as probe inputs but require the query log proof,
       rather than automatically rebuilding if the geometry hash changes. */
    if (!geometry_adopted && session->external_resources_enabled
        && (plan->image_rebuild
            || ((plan->image_resource_scan || plan->image_resource_refresh)
                && !plan->image_table_unchanged)))
        session->page.stylesheet.container_state_complete = false;
    /* Forced geometry, when script already built it, is the complete
       layout at no cost: a bounded focus build gives way to it. */
    bool built = geometry_adopted ? true : provisional
        ? navigation_build_provisional_layout(
              session, &next, session->page.layout.height, 0)
        : bounded
        ? navigation_build_bounded_focus_layout(
              session, &next, mutations, &bounded_region_end)
        : navigation_build_layout(
              session, &next, session->fonts, session->images);
    if (servable) {
        session->committed_layout_servable = false;
        (void) tilefinch_platform_cooperate_at(
            "page-scroll-servable", 0,
            TILEFINCH_COOPERATE_SCROLL_SERVABLE);
    }
    if (built && next.content_limit_y != 0)
        session->performance.provisional_relayouts++;
    TF_PROBE(navigation_large_page_relayout(session, built, started, &next));
#ifdef TILEFINCH_TEST_FAULTS
    if (injected_refusal)
        budget_clear_failure_injection(session->budget);
#endif
    if (!built && plan->mutation_driven
        && layout_pressure(session, failures_before, injected_failures_before)) {
        navigation_capture_scrolls(pass->recovery, &session->page.layout);
        incumbent_released = true;
        size_t retry_failures = session->budget->failure_count;
        built = navigation_retry_mutation_layout_under_pressure(session, &next);
        if (!built && session->page.runtime
            && layout_pressure(session, retry_failures, injected_failures_before)) {
            built = navigation_rebuild_static_after_layout_refusal(session, &next);
            realm_retired = session->page.runtime == NULL;
        }
        if (built) navigation_restore_scrolls(pass->recovery, &next);
    }
    TF_PROBE_SNAPSHOT(uint64_t, relayout_built, navigation_now_us());
    if (!built) {
        return navigation_relayout_failed(session, plan->mutation_driven);
    }
    layout_transfer_scroll_state(&session->page.layout, &next);
    if (!incumbent_released)
        navigation_keep_scrollers(session, &next, mutations);
    TF_PROBE_SNAPSHOT(uint64_t, relayout_transferred, navigation_now_us());
    if (incumbent_released) {
        navigation_set_damage(session, 0, 0, session->viewport.css_width,
            incumbent_height > next.height ? incumbent_height : next.height);
    } else {
        navigation_measure_damage(session, &session->page.layout, &next, mutations);
        navigation_include_damage(session, pass->image_damage);
        bool attributes_only = plan->mutation_driven && !plan->full_rebuild
            && !plan->style_append_tried
            && script_mutations_trust(mutations) == SCRIPT_MUTATIONS_COMPLETE
            && mutations->count != 0;
        bool focus_only = attributes_only && !plan->image_rebuild
            && !plan->image_resource_scan && !plan->image_resource_refresh;
        if (attributes_only) {
            SCRIPT_MUTATION_FACTS_WITHIN(
                mutations, SCRIPT_MUTATION_EFFECTS_ATTRIBUTES
                    | SCRIPT_MUTATION_EFFECT_INLINE_STYLE,
                "fixed-attributes-only");
            SCRIPT_MUTATION_FACTS_WITHIN(
                mutations, SCRIPT_MUTATION_EFFECT_FOCUS_MARKER,
                "fixed-focus-only");
        }
        focus_only = focus_only && script_mutations_only(
            mutations, SCRIPT_MUTATION_EFFECT_FOCUS_MARKER);
        attributes_only = attributes_only && script_mutations_only(
            mutations, SCRIPT_MUTATION_EFFECTS_ATTRIBUTES
                | SCRIPT_MUTATION_EFFECT_INLINE_STYLE);
        if ((focus_only || attributes_only)
            && navigation_fixed_focus_context_equal(
                &session->page.layout, &next, focus_only))
            session->fixed_paint_relayout_generation =
                session->incremental_relayouts + 1u;
    }
    int anchor_shift = incumbent_released ? 0
        : navigation_scroll_anchor_shift(session, &next, mutations);
    TF_PROBE_SNAPSHOT(uint64_t, relayout_damaged, navigation_now_us());
    layout_destroy(&session->page.layout);
    TF_PROBE_SNAPSHOT(uint64_t, relayout_destroyed, navigation_now_us());
    if (plan->mutation_driven) session->performance.mutation_fast_relayouts++;
    adopt_fast_layout(session, &next, started, geometry_adopted);
    if (session->page.layout_provisional && bounded_region_end != 0) {
        session->page.bounded_focus_region_end = bounded_region_end;
        script_runtime_set_layout_region(session->page.runtime,
                                         bounded_region_end);
    }
    navigation_shift_scroll_to_layout(session, anchor_shift);
#if NAVIGATION_RELAYOUT_PHASE_LOG
    uint64_t events_started = navigation_now_us();
#endif
    if (plan->mutation_driven
        && !navigation_sweep_stylesheet_events(session)) {
        session->page.loaded = false;
        return navigation_relayout_failed(session, true);
    }
#if NAVIGATION_RELAYOUT_PHASE_LOG
    uint64_t events_done = navigation_now_us();
#endif
    TF_PROBE(navigation_relayout_phases(
        started, relayout_prepared, relayout_built, relayout_transferred,
        relayout_damaged, relayout_destroyed, events_started, events_done));
#if NAVIGATION_RELAYOUT_PHASE_LOG
    navigation_log_prepare_phases(
        session, started, pass->append_started, pass->append_before,
        pass->decided, pass->reuse_prepared, pass->images_done,
        &pass->images_before, &pass->images_after,
        pass->image_instance, pass->build_instance,
        events_done - events_started);
#endif
    /* A retired realm may have owned detached nodes the journal names. */
    if (plan->mutation_driven && session->external_resources_enabled
        && !realm_retired
        && script_mutations_any(mutations, SCRIPT_MUTATION_EFFECT_CHILD_LIST
                                    | SCRIPT_MUTATION_EFFECT_MARKUP
                                    | SCRIPT_MUTATION_EFFECT_CLASS)) {
        bool resample = false;
        for (size_t i = 0; i < mutations->count; i++) {
            const ScriptMutationRecord *record = &mutations->records[i];
            bool subtree = record->kind == SCRIPT_MUTATION_CHILD_LIST
                || record->kind == SCRIPT_MUTATION_INNER_HTML;
            /* Classes other rules of a large sheet were left out for. */
            if ((!subtree && (script_mutation_record_effects(record)
                              & SCRIPT_MUTATION_EFFECT_CLASS) == 0)
                || record->node == NULL
                || !navigation_node_connected(record->node)) continue;
            SCRIPT_MUTATION_FACT_ACTED(
                mutations, record, SCRIPT_MUTATION_EFFECT_CHILD_LIST
                    | SCRIPT_MUTATION_EFFECT_MARKUP
                    | SCRIPT_MUTATION_EFFECT_CLASS, "dynamic-tokens");
            resample |= stylesheet_document_resources_note_dynamic_tokens(
                &session->page.stylesheet_resources, record->node, subtree);
        }
        if (resample) (void) navigation_resample_author_styles(session);
    }
    return true;
}

/* A full rebuild step (stylesheet, external CSS, user CSS, web fonts) that a
   genuine allocator refusal stopped since the pass began: stop the page's
   realms, as a refused image rebuild below does, and restart the rebuild
   once with their memory returned. The old display list is already gone,
   so the alternative is retiring the page. Cancellation, policy errors and
   injected faults keep the ordinary fail-closed path. */
static bool navigation_full_rebuild_restart_without_scripts(
    NavigationSession *session, size_t failures_before,
    size_t injections_before, bool *restart_after_retirement)
{
    if (!session->page.runtime || !layout_pressure(session, failures_before, injections_before)
        || !navigation_stop_script_realms_for_memory(session, false))
        return false;
    session->style_rebuild_required = true;
    *restart_after_retirement = true;
    return true;
}

/* The full rebuild: stylesheet, external CSS and its events, user CSS,
   the image table, web fonts and layout are all rebuilt from the DOM, and
   the old display list is destroyed first. Rare next to the incremental
   path, so it stays out of line. */
static TILEFINCH_OUT_OF_LINE bool navigation_relayout_full(
    NavigationSession *session, const NavigationRelayoutPlan *plan,
    const NavigationRelayoutPass *pass,
    bool *restart_after_retirement)
{
    StyleWebFonts **retained_fonts = &pass->recovery->fonts;
    (void) plan;
    const ScriptMutationJournal *mutations = pass->mutations;
    const NavigationEntry *entry = pass->entry;
    uint64_t started = pass->started;
    uint64_t fingerprint = pass->fingerprint;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    bool full_style_rebuild = pass->full_style_rebuild;
#endif
    /* Rebuildable owner caches must not consume the workspace for required
       style/layout. Do this only on the already-expensive full path, never
       for ordinary focus, scrolling or canvas updates. */
    size_t pass_failures = session->budget->failure_count;
    size_t pass_injections = session->budget->injected_failure_count;
    size_t rebuild_reserve = session->budget->limit / 8u;
    if (rebuild_reserve > 4u*1024u*1024u) rebuild_reserve = 4u*1024u*1024u;
    /* Module records waiting for the persistent tier's writer give way
       alone first: memory held only until idle work writes it must not cost
       the page every other cache a full rebuild would otherwise keep. */
    size_t rebuild_free = budget_remaining(session->budget);
    if (session->reclaim_optional != NULL && rebuild_free < rebuild_reserve
        && session->browser_session != NULL
        && session->browser_session->budget == session->budget) {
        (void) browser_session_script_disk_queue_reclaim(
            session->browser_session, rebuild_reserve - rebuild_free);
        rebuild_free = budget_remaining(session->budget);
    }
    if (session->reclaim_optional != NULL && rebuild_free < rebuild_reserve)
        session->reclaim_optional(session->reclaim_optional_opaque, false);
    int old_height = session->page.layout.height;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    /* Full rebuild steps (fast relayouts print tilefinch-relayout-phases). */
    uint64_t full_steps[7] = {0};
    size_t full_step = 0;
#define FULL_RELAYOUT_STEP() \
    (full_step < 7 ? (void) (full_steps[full_step++] = navigation_now_us()) \
                   : (void) 0)
#else
#define FULL_RELAYOUT_STEP() ((void) 0)
#endif
    navigation_prepare_layout_reuse(session, pass->mutations, true, NULL);
    navigation_evict_layout_reuse_under_pressure(session);
    fonts_external_loader_cancel(
        &session->page.external_font_loader,
        session->page.resource_scheduler, &session->page.external_fonts);
    /* Source the document URL from the committed page, not the history
       entry: a resource-driven rebuild must re-request external CSS even
       when the page was loaded without recording history (or history was
       trimmed).  Without this, the rebuilt stylesheet silently loses every
       external sheet and collapses to the document's inline styles. */
    const char *rebuild_url = session->page.document_url[0] != '\0'
        ? session->page.document_url
        : (entry != NULL ? entry->url : NULL);
    navigation_capture_scrolls(pass->recovery, &session->page.layout);
    /* Only the image rebuild below reads the old boxes; any other rebuild
       frees them with the layout, before the new one is built. */
    if (session->external_resources_enabled && rebuild_url != NULL)
        navigation_keep_image_boxes(session);
    else
        navigation_drop_image_boxes(session);
    layout_destroy(&session->page.layout);
    /* Keep only the independently owned font registry, not the old rules or
       layout. The wrapper releases it on every success/refusal path. */
    if (session->web_fonts_enabled && session->web_font_mode != WEB_FONTS_OFF) {
        if (*retained_fonts == NULL)
            *retained_fonts = session->page.stylesheet.web_fonts;
        else if (session->page.stylesheet.web_fonts != NULL)
            stylesheet_release_web_fonts(session->budget,
                session->page.stylesheet.web_fonts);
        session->page.stylesheet.web_fonts = NULL;
    }
    navigation_clear_visual_batch_targets(session->budget, &session->page);
    stylesheet_destroy(&session->page.stylesheet);
    FULL_RELAYOUT_STEP();
    if (!navigation_build_stylesheet(session)) {
        if (navigation_full_rebuild_restart_without_scripts(
                session, pass_failures, pass_injections,
                restart_after_retirement)) return false;
        session->page.loaded = false;
        return navigation_relayout_failed(session, true);
    }
    bool user_css_added = false;
    if (session->external_resources_enabled && rebuild_url != NULL) {
        if (!navigation_document_resource_base(
                &session->page.document, rebuild_url,
                session->page.resource_base_url)) {
            session->page.loaded = false;
            return navigation_relayout_failed(session, true);
        }
        /* The job borrows this image table. Retire it before a full
           resource rebuild replaces the table; the pending targets remain
           weak and will be re-admitted against the rebuilt stylesheet. */
        navigation_release_image_job(&session->page, IMAGE_JOB_REPLAN);
        lxb_dom_node_t *deferred[NAVIGATION_VISIBLE_IMAGE_PRIORITY_LIMIT];
        size_t deferred_count = navigation_live_deferred_nodes(&session->page, deferred);
        /* Display-retarget counters describe the page, not one table. */
        ImageResources counters = {0};
        counters.retarget = session->page.images.retarget;
        images_prepare_external_rebuild(&session->page.images);
        FULL_RELAYOUT_STEP();
        if (!stylesheets_load_external_tracked_with_context(
                &session->page.document, &session->page.stylesheet,
                session->budget, session->page.resource_base_url, rebuild_url,
                session->page.referrer_policy,
                session->maximum_stylesheets,
                session->maximum_stylesheet_bytes,
                session->maximum_stylesheet_file_bytes,
                session->resource_timeout_ms,
                session->page.resource_scheduler,
                session->browser_session,
                &session->page.stylesheet_resources,
                &session->page.external_stylesheets)) {
            session->page.images.retarget = counters.retarget;
            if (navigation_full_rebuild_restart_without_scripts(
                    session, pass_failures, pass_injections,
                    restart_after_retirement)) return false;
            session->page.loaded = false;
            return navigation_relayout_failed(session, true);
        }
        (void) stylesheet_document_resources_compress_bodies(
            &session->page.stylesheet_resources);
        FULL_RELAYOUT_STEP();
        if (!navigation_dispatch_stylesheet_events(
                session, session->page.resource_base_url)
            && navigation_assess_script_memory(session, "stylesheet-events")
                   == NAVIGATION_SCRIPT_MEMORY_UNREFUSED) {
            session->page.loaded = false;
            return navigation_relayout_failed(session, true);
        }
        FULL_RELAYOUT_STEP();
        /* The user stylesheet completes the sheet before image discovery,
           as at commit. Appended after it, it moved the sheet's generation
           between discovery and the layout below, so layout discarded every
           style discovery had resolved into the shared reuse cache and
           resolved the whole document again (www.reddit.com on PPSSPP:
           about 29 s of a 60 s rebuild), and discovery fetched images under
           elements the user sheet hides. */
        if (session->user_css_length != 0
            && !stylesheet_add_user_css(&session->page.stylesheet,
                                        session->user_css,
                                        session->user_css_length)) {
            session->page.images.retarget = counters.retarget;
            if (navigation_full_rebuild_restart_without_scripts(
                    session, pass_failures, pass_injections,
                    restart_after_retirement)) return false;
            session->page.loaded = false;
            return navigation_relayout_failed(session, true);
        }
        user_css_added = true;
        stylesheet_share_unchanged_web_fonts(&session->page.stylesheet,
            *retained_fonts, session->maximum_font_face_backend_bytes);
        navigation_ensure_layout_reuse(session);
        bool images_loaded = false;
        /* A mutation can consume the shared ceiling while reclaimable VM
           storage still fits its separate heap limit. Retry only a genuine
           allocator refusal: collect once, then stop exhausted page realms
           as the required-layout recovery below does. Cancellation, policy
           errors and injected faults retain the ordinary fail-closed path. */
        for (unsigned attempt = 0; attempt < 3u; attempt++) {
            size_t image_failures = session->budget->failure_count;
            size_t image_injections = session->budget->injected_failure_count;
            images_loaded = images_rebuild_external_reusing_rasters(
                &session->page.document, &session->page.stylesheet,
                &session->page.images, session->budget,
                session->page.resource_base_url,
                rebuild_url, session->page.referrer_policy,
                session->maximum_images, session->maximum_image_bytes,
                session->maximum_image_file_bytes,
                session->maximum_decoded_image_bytes,
                session->resource_timeout_ms,
                session->page.resource_scheduler,
                session->browser_session, session->page.layout_reuse,
                session->fonts, session->viewport.css_width, deferred, deferred_count);
            if (images_loaded || attempt == 2u || session->page.runtime == NULL
                || !layout_pressure(session, image_failures, image_injections))
                break;
            if (!tilefinch_platform_cooperate("image-rebuild-retry", attempt))
                break;
            if (attempt == 0)
                (void) script_runtime_collect_and_trim(session->page.runtime);
            else {
                if (!navigation_stop_script_realms_for_memory(
                        session, false)) break;
                /* CSS admission may already have skipped sources while
                   memory was tight. Rebuild it with the released headroom,
                   not with an unstyled or fallback-expanded component tree.
                   The wrapper retries once; the retired realm cannot
                   request another retry. Keep the original font owner. */
                session->page.images.retarget = counters.retarget;
                session->style_rebuild_required = true;
                *restart_after_retirement = true;
                return false;
            }
        }
        /* The kept boxes are not needed by the layout build. */
        navigation_drop_image_boxes(session);
        if (!images_loaded) {
            snprintf(session->last_error, sizeof(session->last_error),
                     "could not rebuild page image resources");
            session->page.loaded = false;
            return navigation_relayout_failed(session, true);
        }
        session->page.images.retarget = counters.retarget;
        session->images = &session->page.images;
        FULL_RELAYOUT_STEP();
    }
    if (!user_css_added && session->user_css_length != 0
        && !stylesheet_add_user_css(&session->page.stylesheet,
                                    session->user_css,
                                    session->user_css_length)) {
        if (navigation_full_rebuild_restart_without_scripts(
                session, pass_failures, pass_injections,
                restart_after_retirement)) return false;
        session->page.loaded = false;
        return navigation_relayout_failed(session, true);
    }
    if (!user_css_added)
        stylesheet_share_unchanged_web_fonts(&session->page.stylesheet,
            *retained_fonts, session->maximum_font_face_backend_bytes);
    if (session->web_fonts_enabled && rebuild_url != NULL
        && !navigation_load_web_fonts(session, rebuild_url)) {
        if (navigation_full_rebuild_restart_without_scripts(
                session, pass_failures, pass_injections,
                restart_after_retirement)) return false;
        session->page.loaded = false;
        return navigation_relayout_failed(session, true);
    }
    FULL_RELAYOUT_STEP();
#ifdef TILEFINCH_TEST_FAULTS
    bool injected_refusal =
        navigation_test_consume_same_document_relayout_refusal();
    if (injected_refusal)
        budget_inject_failure_after(session->budget, 0u);
#endif
    size_t rebuild_failures = session->budget->failure_count;
    size_t rebuild_injections = session->budget->injected_failure_count;
    size_t layout_free = budget_remaining(session->budget);
    if (layout_free < rebuild_reserve)
        (void) images_reclaim_rebuildable_rasters(&session->page.images,
            session->browser_session, rebuild_reserve - layout_free, SIZE_MAX);
    bool built = navigation_build_layout(
        session, &session->page.layout, session->fonts, session->images);
#ifdef TILEFINCH_TEST_FAULTS
    if (injected_refusal)
        budget_clear_failure_injection(session->budget);
#endif
    if (!built && session->page.runtime
        && layout_pressure(session, rebuild_failures, rebuild_injections)) {
        /* The old display list is already gone on this full-rebuild path.
           Reclaim transient VM storage once before refusing a required flow;
           never resurrect its borrowed pre-mutation pointers. */
        (void) script_runtime_collect_and_trim(session->page.runtime);
        layout_reuse_cache_destroy(session->page.layout_reuse);
        session->page.layout_reuse = NULL;
        size_t retry_failures = session->budget->failure_count;
        built = navigation_build_layout(session, &session->page.layout,
                                        session->fonts, session->images);
        if (!built && layout_pressure(session, retry_failures, rebuild_injections))
            built = navigation_rebuild_static_after_layout_refusal(
                session, &session->page.layout);
    }
    if (!built) {
        session->page.loaded = false;
        return navigation_relayout_failed(session, true);
    }
    navigation_restore_scrolls(pass->recovery, &session->page.layout);
    session->resource_fingerprint = fingerprint;
    navigation_note_committed_fingerprint(session);
    session->style_rebuild_required = false;
    publish_full_layout(session, old_height);
    if (mutations->resource_rebuild_required) {
        session->performance.mutation_resource_rebuilds++;
    }
    FULL_RELAYOUT_STEP();
    session->performance.relayout_us += navigation_record_layout_slices(
        session, started, &session->page.layout);
    navigation_attach_layout(session);
    navigation_clamp_scroll_to_layout(session);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    {
        /* Stamps: prepare end, [stylesheet built, external CSS loaded,
           stylesheet events dispatched, images loaded,] fonts/user CSS,
           layout built. Without external resources the bracketed stamps
           are absent: the stylesheet span then includes fonts. */
        uint64_t end = navigation_now_us();
        bool external = full_step == 7;
        uint64_t span[7] = {0};
        if (external) {
            for (size_t i = 1; i < 7; i++)
                span[i] = full_steps[i] - full_steps[i - 1];
        } else if (full_step == 3) {
            span[1] = full_steps[1] - full_steps[0];
            span[6] = full_steps[2] - full_steps[1];
        }
        char line[320];
        snprintf(line, sizeof(line),
            "tilefinch-relayout-full-phases: prepare=%lluus stylesheet=%lluus "
            "external-css=%lluus css-events=%lluus images=%lluus "
            "fonts=%lluus layout=%lluus attach=%lluus style-rebuild=%d "
            "resource-rebuild=%d overflow=%d conservative=%d "
            "append-tried=%d",
            (unsigned long long) (full_steps[0] - started),
            (unsigned long long) span[1], (unsigned long long) span[2],
            (unsigned long long) span[3], (unsigned long long) span[4],
            (unsigned long long) span[5], (unsigned long long) span[6],
            (unsigned long long) (full_step == 0 ? 0
                : end - full_steps[full_step - 1]),
            full_style_rebuild ? 1 : 0,
            mutations->resource_rebuild_required ? 1 : 0,
            mutations->overflowed ? 1 : 0,
            plan->conservative_scan ? 1 : 0, plan->style_append_tried ? 1 : 0);
        tilefinch_platform_log_message(line);
    }
#endif
#undef FULL_RELAYOUT_STEP
    return true;
}

/* The turn's mutations left the published layout standing (they rendered
   nothing new): what script and the reuse cache took from the tree part
   way through the turn must not outlive it. */
static void navigation_relayout_skipped(NavigationSession *session,
                                        ScriptMutationJournal *mutations,
                                        bool reuse_prepared)
{
    if (!reuse_prepared) navigation_settle_transient_reuse(session, mutations);
    script_runtime_keep_published_layout(session->page.runtime);
}

/* Only the semantic and unchanged-tree proofs can discharge a conservative
   resource scan. A failed proof can still prepare layout invalidations. */
static bool navigation_keep_geometry(
    NavigationSession *session, ScriptMutationJournal *journal,
    bool conservative, bool *reuse_prepared, bool *local_focus)
{
    if (!conservative) {
        if (navigation_mutations_are_canvas_paint_only(session, journal))
            return true;
        bool border = false;
        if (navigation_mutations_are_paint_only_focus(
                session, journal, &border, local_focus)) {
            if (border) session->performance.focus_paint_relayout_skips++;
            else session->performance.focus_outline_relayout_skips++;
            return true;
        }
    }
    if (navigation_mutations_are_semantic_only(session, journal))
        session->performance.semantic_relayout_skips++;
    else if (navigation_mutations_left_tree_unchanged(session, journal))
        session->performance.transient_relayout_skips++;
    else if (!conservative && navigation_mutations_are_hidden_only(
                 session, journal, reuse_prepared, local_focus))
        session->performance.hidden_relayout_skips++;
    else return false;
    return true;
}

/* Finalize resource scope once the style append outcome is known. The
   execution phase may escalate on refusal but cannot waive planned work. */
static bool navigation_resolve_resource_plan(NavigationSession *session,
    NavigationRelayoutPlan *plan, const ScriptMutationJournal *mutations,
    bool style_append_done, uint64_t *fingerprint)
{
    /* A style append committed a fingerprint of this very DOM, and an
       internal image/font relayout with matching document/style generations
       did not touch DOM resource nodes. */
    bool fingerprint_kept = (plan->mutation_driven && !plan->full_rebuild
        && (style_append_done
            || (!plan->conservative_scan
                && navigation_mutations_keep_resource_fingerprint(
                       mutations))))
        || (!plan->mutation_driven && !plan->full_rebuild
            && session->page.relayout_dom_unchanged
            && session->page.layout.count != 0
            && session->page.layout.image_content_generation
                   == session->page.document.content_generation
            && session->page.layout.image_style_generation
                   == document_style_generation()
            && session->page.layout.image_sheet_generation
                   == session->page.stylesheet.build_generation
            && (session->page.runtime == NULL
                || !script_runtime_has_pending_mutations(
                       session->page.runtime)));
    if ((plan->full_rebuild || plan->conservative_scan || plan->image_resource_scan
         || plan->image_resource_refresh || plan->image_rebuild) && !fingerprint_kept) {
        if (!navigation_resource_fingerprint(
                session, &session->page.document, fingerprint)) {
            return false;
        }
        /* The journal could not itemize every change. A moved stylesheet
           source needs the sheet rebuilt; moved image elements need only
           the image table. */
        if (!plan->full_rebuild && plan->conservative_scan
            && *fingerprint != session->resource_fingerprint) {
            if (plan->mutation_driven && !mutations->retirement_unobserved
                && !navigation_fingerprint_part_changed(session, 0)) {
                plan->image_rebuild = true;
            } else {
                plan->full_rebuild = true;
            }
        }
        /* Overflow describes unknown mutations, not necessarily changed
           CSS. A complete source census lets us keep the admitted cascade
           while updating its adoption scopes. Changed source identity,
           content, policy, order or incomplete admission keeps the rebuild. */
        if (plan->full_rebuild && plan->mutation_driven
            && !session->style_rebuild_required
            && !mutations->retirement_unobserved
            && !navigation_fingerprint_part_changed(session, 2)
            && navigation_rescope_unchanged_sources(session)) {
            plan->full_rebuild = false;
            plan->image_rebuild = true;
            session->page.compiled_stylesheet_cacheable = false;
        }
    }
    return true;
}

/* A scan reports what it could publish. Only the planner can escalate
   it to a table rebuild or a complete stylesheet/layout replacement. */
typedef enum {
    IMAGE_PASS_UNCHANGED, IMAGE_PASS_UPDATED, IMAGE_PASS_REBUILD_TABLE,
    IMAGE_PASS_FAILED, IMAGE_PASS_CANCELLED
} NavigationImagePass;

static NavigationImagePass navigation_execute_image_pass(
    NavigationSession *session, const NavigationRelayoutPlan *plan,
    const ScriptMutationJournal *mutations, const NavigationEntry *entry,
    const NavigationStyleImageScope *scope, int image_damage[4])
{
    bool rebuild_table = false;
    /* The loads below refuse while a decode they did not start holds the
       one JPEG decoder, and a refusal here costs a full relayout and an
       image-table rebuild. The deferred job's thumbnail decode is the
       one that can: give that batch up first, as a rebuild does. Its
       decode is abandoned, and the loads wait out its tail. */
    if (images_priority_load_holds_decoder(session->page.deferred_image_job))
        navigation_release_image_job(&session->page, IMAGE_JOB_REPLAN);
    const char *document_url =
        session->page.document_url[0] == '\0'
        ? (entry == NULL ? NULL : entry->url)
        : session->page.document_url;
    bool images_loaded = document_url != NULL;
    bool scan_for_additions = plan->image_resource_scan;
    /* A new sheet's rules can reach any element, unless the sheets
       that changed are adopted by shadow roots alone: their rules
       reach only those hosts' subtrees, scanned with the journal's. */
    bool journal_scan_only = !scope || !scope->whole_document;
    const ImageResource *images_items_before = session->page.images.items;
    size_t images_count_before = session->page.images.count;
    uint64_t images_fp_before =
        images_layout_fingerprint(&session->page.images);
    bool refresh_touched = false;
    if (images_loaded && plan->image_resource_refresh) {
        union {
            lxb_dom_node_t *nodes[SCRIPT_MUTATION_JOURNAL_LIMIT];
            uintptr_t pixels[SCRIPT_MUTATION_JOURNAL_LIMIT];
        } candidates;
        lxb_dom_node_t *refresh[SCRIPT_MUTATION_JOURNAL_LIMIT];
        bool refresh_bounded_out = false, refresh_cancelled = false;
        size_t candidate_count =
            navigation_mutation_image_refresh_nodes(
                &session->page.images, mutations, candidates.nodes,
                SCRIPT_MUTATION_JOURNAL_LIMIT,
                &refresh_bounded_out, &refresh_cancelled);
        if (refresh_cancelled)
            return IMAGE_PASS_CANCELLED;
        if (refresh_bounded_out) {
            rebuild_table = true;
            images_loaded = false;
        }
        size_t refresh_count = 0, missing_count = 0;
        for (size_t i = 0;
             !refresh_bounded_out && i < candidate_count; i++) {
            lxb_dom_node_t *candidate = candidates.nodes[i];
            if (images_find_node(
                    &session->page.images, candidate) == NULL) {
                bool queued = false;
                for (size_t at = session->page.deferred_image_cursor;
                     at < session->page.deferred_image_count; at++) {
                    const ImagePriorityTarget *target =
                        &session->page.deferred_image_targets[at];
                    if (target->node == candidate
                        && navigation_deferred_target_live(&session->page, target)) {
                        queued = true;
                        break;
                    }
                }
                /* Revealing a queued image is not new resource
                   discovery. Let attach_layout re-rank/re-arm it; do
                   not turn a disclosure input into synchronous fetch. */
                if (queued) continue;
                /* An image with no entry has no stale surface to retire:
                   a lazy <img> a framework has just given a src, one an
                   ancestor's change reveals, or one that failed. A few
                   are examined by themselves below (a new subtree's CSS
                   images are image_resource_scan's). One that failed
                   stays failed until its source changes. */
                if (!images_node_failed(
                        &session->page.images, candidate)
                    || navigation_mutations_rewrote_source(
                           mutations, candidate)) {
                    refresh[refresh_count++] = candidate;
                    missing_count++;
                }
            } else {
                /* Ancestor visibility/color changes need not discard a
                   decoded photograph. Only a direct image mutation can
                   change its source; inline SVG still needs repainting. */
                bool direct_image_change = !node_name_is(candidate, "img");
                for (size_t m = 0; !direct_image_change && m < mutations->count; ++m)
                    direct_image_change = mutations->records[m].node == candidate;
                if (direct_image_change) refresh[refresh_count++] = candidate;
            }
        }
        {
            int64_t band_top = 0, band_bottom = 0;
            navigation_reader_band(session, &band_top, &band_bottom);
            size_t wanted = 0;
            for (size_t i = 0; i < refresh_count; i++)
                if (navigation_image_wants_room(
                        session, refresh[i], band_top, band_bottom,
                        NULL, 0))
                    wanted++;
            navigation_make_image_room(session, wanted);
        }
        /* Many of them cost as much as the additive traversal, and only it
           can admit part of what a table near its bound cannot hold. A
           full table can admit nothing, whichever walks to it. */
        size_t room = session->page.images.count < IMAGE_TRACKED_NODE_LIMIT
            ? IMAGE_TRACKED_NODE_LIMIT - session->page.images.count : 0;
        if (missing_count > NAVIGATION_IMAGE_DIRECT_REFRESH_LIMIT
            || missing_count > room) {
            scan_for_additions = scan_for_additions || room != 0;
            journal_scan_only = false;
            size_t kept = 0;
            for (size_t i = 0; i < refresh_count; i++)
                if (images_find_node(&session->page.images, refresh[i]) != NULL)
                    refresh[kept++] = refresh[i];
            refresh_count = kept;
        }
        if (!refresh_bounded_out) {
            /* A replacement can reuse the image-table slot, so comparing
               DrawCommands alone can mistake changed pixels in the same
               rectangle (e.g. an inline path edit) for unchanged paint.
               Do not read the incumbent commands' borrowed image
               pointers after the resource table is replaced. */
            for (size_t i = 0; i < refresh_count; i++)
                candidates.pixels[i] = (uintptr_t)
                    image_resource_backing_identity(images_find_node(
                        &session->page.images, refresh[i]));
            images_loaded =
                refresh_count == 0
                || images_refresh_external_nodes_reusing_layout_styles(
                &session->page.document, &session->page.stylesheet,
                &session->page.images, refresh, refresh_count,
                session->budget,
                session->page.resource_base_url, document_url,
                session->page.referrer_policy,
                session->maximum_images, session->maximum_image_bytes,
                session->maximum_image_file_bytes,
                session->maximum_decoded_image_bytes,
                session->resource_timeout_ms,
                session->page.resource_scheduler,
                session->browser_session, session->page.layout_reuse,
                session->fonts, session->viewport.css_width);
            for (size_t i = 0; images_loaded && i < refresh_count; i++) {
                const ImageResource *next =
                    images_find_node(&session->page.images, refresh[i]);
                if (candidates.pixels[i] ==
                    (uintptr_t) image_resource_backing_identity(next))
                    continue;
                const LayoutNodeBox *box = layout_box_for_node(
                    &session->page.layout, refresh[i]);
                if (box != NULL)
                    navigation_damage_add_rect(&image_damage[0], &image_damage[1],
                        &image_damage[2], &image_damage[3],
                        box->x, box->y, box->width, box->height);
            }
            refresh_touched = refresh_count != 0;
        }
    }
    lxb_dom_node_t *scan_roots[NAVIGATION_IMAGE_SCAN_ROOT_LIMIT];
    size_t scan_root_count = images_loaded && scan_for_additions
        && journal_scan_only
        ? navigation_image_scan_roots(mutations, scan_roots) : SIZE_MAX;
    for (size_t h = 0; scope && scan_root_count != SIZE_MAX
         && h < scope->count; h++) {
        if (!navigation_image_scan_root_add(scan_roots, &scan_root_count,
                                            scope->hosts[h]))
            scan_root_count = SIZE_MAX;
    }
    if (images_loaded && scan_for_additions)
        navigation_make_image_room(session,
            navigation_untracked_image_elements(
                session, scan_roots, scan_root_count));
    /* A full table can admit nothing, whichever walks to it. */
    if (session->page.images.count >= IMAGE_TRACKED_NODE_LIMIT) {
        scan_for_additions = false;
        scan_root_count = SIZE_MAX;
    }
    if (scope && scan_root_count != SIZE_MAX)
        session->performance.style_append_scoped_image_scans++;
    size_t image_scan_start = session->page.images.count;
    if (scan_root_count != SIZE_MAX) {
        navigation_ensure_layout_reuse(session);
        lxb_dom_node_t *deferred[NAVIGATION_VISIBLE_IMAGE_PRIORITY_LIMIT];
        size_t deferred_count = navigation_live_deferred_nodes(&session->page, deferred);
        images_loaded = images_load_external_within_subtrees(
            &session->page.document, &session->page.stylesheet,
            &session->page.images, scan_roots, scan_root_count,
            session->budget,
            session->page.resource_base_url, document_url,
            session->page.referrer_policy,
            session->maximum_images, session->maximum_image_bytes,
            session->maximum_image_file_bytes,
            session->maximum_decoded_image_bytes,
            session->resource_timeout_ms,
            session->page.resource_scheduler,
            session->browser_session, session->page.layout_reuse,
            session->fonts, session->viewport.css_width, deferred, deferred_count);
    } else if (images_loaded && scan_for_additions) {
        navigation_ensure_layout_reuse(session);
        lxb_dom_node_t *deferred[NAVIGATION_VISIBLE_IMAGE_PRIORITY_LIMIT];
        size_t deferred_count = navigation_live_deferred_nodes(&session->page, deferred);
        images_loaded = images_load_external_reusing_layout_styles_excluding(
            &session->page.document, &session->page.stylesheet,
            &session->page.images, session->budget,
            session->page.resource_base_url, document_url,
            session->page.referrer_policy,
            session->maximum_images, session->maximum_image_bytes,
            session->maximum_image_file_bytes,
            session->maximum_decoded_image_bytes,
            session->resource_timeout_ms,
            session->page.resource_scheduler,
            session->browser_session, session->page.layout_reuse,
            session->fonts, session->viewport.css_width, deferred, deferred_count);
    }
    size_t free = budget_remaining(session->budget);
    const size_t reserve = LAYOUT_REUSE_STYLE_WORKING_BYTES
        + LAYOUT_REUSE_STYLE_RESERVE_BYTES;
    if (images_loaded && session->page.layout_reuse != NULL
        && free < reserve)
        (void) images_reclaim_rebuildable_rasters(&session->page.images,
            session->browser_session, reserve - free, image_scan_start);
    bool unchanged = images_loaded && !refresh_touched
        && session->page.images.items == images_items_before
        && session->page.images.count == images_count_before
        && images_layout_fingerprint(&session->page.images)
               == images_fp_before;
    /* What the refresh and the scan put in the table is the page's: a
       deferred job still waiting must not roll it back if it fails or
       is given up later. */
    images_priority_load_commit_progress(session->page.deferred_image_job);
    session->images = &session->page.images;
    layout_reuse_cache_update_images(
        session->page.layout_reuse, session->images);
    session->performance.mutation_image_resource_scans++;
    if (rebuild_table) return IMAGE_PASS_REBUILD_TABLE;
    if (!images_loaded) return IMAGE_PASS_FAILED;
    return unchanged ? IMAGE_PASS_UNCHANGED : IMAGE_PASS_UPDATED;
}

static bool navigation_plan_after_images(NavigationRelayoutPlan *plan,
                                         NavigationImagePass result)
{
    if (result == IMAGE_PASS_CANCELLED) return false;
    plan->image_table_unchanged = result == IMAGE_PASS_UNCHANGED;
    plan->image_rebuild = result == IMAGE_PASS_REBUILD_TABLE;
    plan->full_rebuild = result == IMAGE_PASS_FAILED;
    return true;
}

/* Detached loads borrow the cascade and share the decoder across realms. */
void navigation_pause_image_preloads(NavigationPage *page)
{
    script_runtime_pause_image_preloads(page->runtime);
    for (size_t i = 0; i < page->frame_count; i++)
        script_runtime_pause_image_preloads(page->frames[i]->runtime);
}

static bool navigation_relayout_body(NavigationSession *session,
                                     NavigationRelayoutRecovery *recovery,
                                     bool *restart_after_retirement)
{
    if (session == NULL || !session->page.loaded) return false;
    tilefinch_platform_trace_step("relayout-prepare");
    session->focus_outline_cache_valid = false;
    session->focus_outline_cache_node = NULL;
    uint64_t started = navigation_now_us();
    const NavigationEntry *entry = navigation_current(session);
    layout_reuse_cache_set_focus_scroll(session->page.layout_reuse,
        entry == NULL ? 0 : entry->scroll_y);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    if (session->page.document.node_count > 8192) {
        printf("tilefinch-large-page-relayout: begin nodes=%zu\n",
                       session->page.document.node_count);
    }
#endif
    ScriptMutationJournal mutations = {0};
    bool mutation_driven = session->page.runtime != NULL
        && script_runtime_consume_mutations(session->page.runtime,
                                            &mutations);
    session->image_hold_active = false;
    if (mutation_driven
        && script_mutations_any(&mutations, SCRIPT_MUTATION_EFFECT_CANVAS)) {
        for (size_t i = 0; i < mutations.count; i++) {
            if (mutations.records[i].kind == SCRIPT_MUTATION_CANVAS) {
                SCRIPT_MUTATION_FACT_ACTED(&mutations, &mutations.records[i],
                                           SCRIPT_MUTATION_EFFECT_CANVAS,
                                           "canvas-table");
                /* Canvas snapshots are always page-owned. Ordinary browser
                   loads already use this table; this also makes standalone
                   local fixtures adopt the same path after their first
                   canvas publication. */
                session->images = &session->page.images;
                break;
            }
        }
    }
    session->canvas_paint_damage_pending = false;
    memset(session->painted_canvas_damage, 0,
           sizeof(session->painted_canvas_damage));
    NavigationRelayoutPlan plan =
        navigation_relayout_plan(session, &mutations, mutation_driven);
    if (plan.rebuild_bounded_out_sheet)
        session->style_rebuild_required = true;
    if (plan.pause_image_preloads)
        navigation_pause_image_preloads(&session->page);
    bool appended_images = false, style_append_done = false;
    bool images_unaccounted = false;
    NavigationStyleImageScope appended_scope = {.whole_document = true};
#if NAVIGATION_RELAYOUT_PHASE_LOG
    const NavigationPerformance *counters = &session->performance;
    uint64_t append_before[5] = {
        counters->style_append_walk_us, counters->style_append_load_us,
        counters->style_append_track_us, counters->style_append_note_us,
        counters->style_append_discovery_us
    };
    uint64_t append_started = navigation_now_us();
#endif
    if (plan.style_append_tried) {
        /* Image causes are settled by the image rebuild; stylesheet causes
           need the sheet part inserted in place. Image elements the journal
           cannot account for are the image rebuild's too: the append goes
           on and asks for it rather than refusing (which would rebuild the
           whole sheet). */
        bool sheet_settled = !mutations.stylesheet_rebuild_required;
        /* A read installed the sheet change part way through the turn: the
           append still walks what came after it, and commits the resource
           fingerprint of the DOM as the turn left it. If it refuses
           untouched, the read's installation stands (the fingerprint check
           decides). A partial append invalidates the read's installation
           too: rebuild it rather than attempting to rescope it. */
        bool read_settled = sheet_settled
            && session->page.read_sheet_settle.pending;
        NavigationStyleAppend result = STYLE_APPEND_REFUSED;
        if (!sheet_settled || read_settled)
            result = navigation_try_append_style_sources(
                session, &mutations, mutations.image_rebuild_required,
                &images_unaccounted, &appended_images, &appended_scope, false);
        if (result == STYLE_APPEND_APPLIED) {
            sheet_settled = true;
            style_append_done = true;
        } else if (result == STYLE_APPEND_PARTIAL) {
            sheet_settled = false;
            session->style_rebuild_required = true;
        }
        if (sheet_settled) {
            plan.full_rebuild = false;
            plan.image_rebuild = plan.image_rebuild || mutations.image_rebuild_required
                || images_unaccounted;
        }
    }
    /* A read in the turn already appended part of this journal's sheet
       change (navigation_settle_read_sheets): its image pass is this
       relayout's to run, unless a rebuild re-derives every image. */
    if (session->page.read_sheet_settle.pending) {
        if (plan.style_append_tried && !plan.full_rebuild
            && session->page.read_sheet_settle.images) {
            if (!appended_images) {
                appended_scope.whole_document = false;
                appended_scope.count = 0;
            }
            navigation_style_image_scope_merge(&appended_scope,
                session->page.read_sheet_settle.whole_document,
                session->page.read_sheet_settle.hosts,
                session->page.read_sheet_settle.host_count);
            appended_images = true;
        }
        memset(&session->page.read_sheet_settle, 0,
               sizeof(session->page.read_sheet_settle));
    }
    session->page.read_sheet_settle.reparsed_bytes = 0;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    bool full_style_rebuild = session->style_rebuild_required;
#endif
    plan.image_resource_scan = plan.image_resource_scan
        || (plan.mutation_driven && appended_images);
    bool local_focus[NAVIGATION_FOCUS_PAINT_CANDIDATE_LIMIT] = {0};
    bool journal_reuse_prepared = false;
    if (plan.can_keep_geometry && navigation_keep_geometry(
            session, &mutations, plan.conservative_scan,
            &journal_reuse_prepared, local_focus)) {
        navigation_relayout_skipped(session, &mutations, journal_reuse_prepared);
        return true;
    }
    if (plan.mutation_driven && mutations.image_reveal_possible) {
        session->page.image_reveal_armed = true;
        session->page.image_reveal_look = true;
    }
    uint64_t fingerprint = session->resource_fingerprint;
    if (mutations.overflowed) {
        session->performance.mutation_journal_overflows++;
    }
    if (plan.mutation_driven && plan.conservative_scan) {
        session->performance.mutation_conservative_scans++;
    }
    if (!navigation_resolve_resource_plan(session, &plan, &mutations,
                                          style_append_done, &fingerprint))
        return navigation_relayout_failed(session, plan.mutation_driven);
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_TRACE_MUTATION_JOURNAL") != NULL)
        fprintf(stderr, "relayout-decision full=%d style-required=%d "
                "resource-rebuild=%d conservative=%d fingerprint-changed=%d "
                "image-scan=%d image-refresh=%d overflow=%d records=%zu "
                "image-rebuild=%d causes=%d/%d\n",
                (int) plan.full_rebuild, (int) session->style_rebuild_required,
                (int) mutations.resource_rebuild_required,
                (int) plan.conservative_scan,
                (int) (fingerprint != session->resource_fingerprint),
                (int) plan.image_resource_scan, (int) plan.image_resource_refresh,
                (int) mutations.overflowed, mutations.count,
                (int) plan.image_rebuild,
                (int) mutations.stylesheet_rebuild_required,
                (int) mutations.image_rebuild_required);
#endif
#if NAVIGATION_RELAYOUT_PHASE_LOG
    uint64_t decided = navigation_now_us();
#endif
    /* Image discovery below reuses computed styles too. Invalidate the old
       hidden ancestry before that traversal, not only before final layout. */
    if (!plan.full_rebuild && !journal_reuse_prepared)
        navigation_prepare_layout_reuse(session, &mutations, false, local_focus);
#if NAVIGATION_RELAYOUT_PHASE_LOG
    uint64_t reuse_prepared = navigation_now_us();
    LayoutReuseStats images_before = {0}, images_after = {0};
    layout_reuse_cache_stats(session->page.layout_reuse, &images_before);
    uint64_t image_instance = navigation_relayout_cache_instance(session);
#endif
    int image_damage[4] = {0};
    /* A canvas painted in a turn that also changed the DOM: its pixels
       changed in place, which no comparison of commands can see. */
    int *canvas = session->painted_canvas_damage;
    const bool canvas_painted =
        script_mutations_any(&mutations, SCRIPT_MUTATION_EFFECT_CANVAS);
    for (size_t i = 0; canvas_painted && i < mutations.count; i++) {
        const LayoutNodeBox *box = mutations.records[i].kind
            == SCRIPT_MUTATION_CANVAS ? layout_box_for_node(
                &session->page.layout, mutations.records[i].node) : NULL;
        if (mutations.records[i].kind == SCRIPT_MUTATION_CANVAS)
            SCRIPT_MUTATION_FACT_ACTED(&mutations, &mutations.records[i],
                                       SCRIPT_MUTATION_EFFECT_CANVAS,
                                       "canvas-damage");
        if (box != NULL)
            navigation_damage_add_rect(&canvas[0], &canvas[1], &canvas[2], &canvas[3],
                            box->x, box->y, box->width, box->height);
    }
    if (!plan.full_rebuild && !plan.image_rebuild && session->external_resources_enabled
        && (plan.image_resource_scan || plan.image_resource_refresh)) {
        NavigationImagePass result = navigation_execute_image_pass(
            session, &plan, &mutations, entry,
            appended_images ? &appended_scope : NULL, image_damage);
        if (!navigation_plan_after_images(&plan, result))
            return navigation_relayout_failed(session, true);
    }
    if (!plan.full_rebuild && plan.image_rebuild && session->external_resources_enabled
        && !navigation_rebuild_images(session)) {
        /* The table is gone; the full rebuild reloads it with everything. */
        plan.full_rebuild = true;
    }
#if NAVIGATION_RELAYOUT_PHASE_LOG
    uint64_t images_done = navigation_now_us();
    layout_reuse_cache_stats(session->page.layout_reuse, &images_after);
#endif
    NavigationRelayoutPass pass = {
        .recovery = recovery,
        .mutations = &mutations, .entry = entry, .started = started,
        .fingerprint = fingerprint,
        .image_damage = {image_damage[0], image_damage[1],
                         image_damage[2], image_damage[3]},
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        .full_style_rebuild = full_style_rebuild,
#endif
#if NAVIGATION_RELAYOUT_PHASE_LOG
        .append_started = append_started,
        .append_before = {
            append_before[0], append_before[1], append_before[2],
            append_before[3], append_before[4]
        },
        .decided = decided, .reuse_prepared = reuse_prepared,
        .images_done = images_done, .images_before = images_before,
        .images_after = images_after,
        .image_instance = image_instance,
        .build_instance = navigation_relayout_cache_instance(session),
#endif
    };
    WebFontSet *web_fonts = stylesheet_owned_web_font_set(&session->page.stylesheet);
    if (web_font_set_holds_faces(web_fonts))
        session->page.web_font_publication_pending = true;
    bool font_publication = session->page.web_font_publication_pending;
    uint64_t shown_faces = 0;
    if (font_publication) {
        shown_faces = web_font_set_shown_faces(web_fonts);
        web_font_set_show_faces(web_fonts, UINT64_MAX);
        layout_reuse_cache_begin_font_publication(session->page.layout_reuse);
    }
    bool ok = !plan.full_rebuild
        ? navigation_relayout_incremental(session, &plan, &pass)
        : navigation_relayout_full(session, &plan, &pass,
                                   restart_after_retirement);
    if (font_publication) {
        layout_reuse_cache_end_font_publication(session->page.layout_reuse);
        if (ok) session->performance.background_font_relayouts++;
        /* The incumbent keeps the faces it was measured with. */
        else if (session->page.loaded)
            web_font_set_show_faces(
                stylesheet_owned_web_font_set(&session->page.stylesheet),
                shown_faces);
    }
    return ok;
}

/* Static degradation and reversible native edits can both use the admitted
   stylesheet/images. Neither should destructively replace the old layout
   before its successor (including any dependent render state) is usable. */
static bool navigation_relayout_retaining_incumbent(
    NavigationSession *session,
    bool (*accept)(void *, const LayoutDocument *), void *opaque)
{
    if (session == NULL || !session->page.loaded) return false;
    session->focus_outline_cache_valid = false;
    session->focus_outline_cache_node = NULL;
    uint64_t fingerprint = 0;
    bool fingerprint_valid = accept == NULL && navigation_page_resource_fingerprint(
        &session->page.document, &fingerprint);
    navigation_prepare_layout_reuse(session, NULL, true, NULL);
    navigation_evict_layout_reuse_under_pressure(session);
    LayoutDocument next = {0};
    uint64_t started = navigation_now_us();
#ifdef TILEFINCH_TEST_FAULTS
    bool injected = accept != NULL
        ? navigation_test_consume_same_document_relayout_refusal()
        : navigation_test_consume_static_fallback_layout_refusal();
    if (injected) budget_inject_failure_after(session->budget, 0);
#endif
    bool built = navigation_build_layout(
        session, &next, session->fonts, session->images);
#ifdef TILEFINCH_TEST_FAULTS
    if (injected) budget_clear_failure_injection(session->budget);
#endif
    if (built) layout_transfer_scroll_state(&session->page.layout, &next);
    if (accept != NULL && (!built || !accept(opaque, &next))) {
        /* The edit's nodes can disappear as soon as we return. */
        if (built) layout_destroy(&next);
        layout_reuse_cache_reset(session->page.layout_reuse);
        return false;
    }
    if (!built) {
        /* An author may already have hidden its loading shell. Keeping
           the last layout is safe, but if it was empty no input on that
           page can request another layout. Give idle work one attempt. */
        session->page.static_layout_retry_pending = session->page.runtime == NULL
            && session->page.script_memory_limited && session->page.layout.count == 0;
        if (fingerprint_valid) session->resource_fingerprint = fingerprint;
        return false;
    }
    /* A pending canvas publication belongs to the retained old layout until
       the replacement is ready to adopt. A refused build must leave that
       damage visible to the next frame/retry rather than losing it. */
    session->canvas_paint_damage_pending = false;
    memset(session->painted_canvas_damage, 0,
           sizeof(session->painted_canvas_damage));
    navigation_measure_damage(session, &session->page.layout, &next, NULL);
    layout_destroy(&session->page.layout);
    if (fingerprint_valid) session->resource_fingerprint = fingerprint;
    adopt_fast_layout(session, &next, started, false);
    navigation_clamp_scroll_to_layout(session);
    return true;
}

bool navigation_relayout_static_fallback(NavigationSession *session)
{
    /* The retired realm freed the space that constrained the first pass.
       Retry only when that pass actually omitted rules for lack of room. */
    if (session && session->page.script_memory_limited
        && !session->page.basic_presentation
        && session->page.stylesheet_resources.dropped_large_source_by_ceiling
        && navigation_resample_author_styles(session)) return true;
    return navigation_relayout_retaining_incumbent(session, NULL, NULL);
}

bool navigation_relayout_native_edit(NavigationSession *session,
    bool (*accept)(void *, const LayoutDocument *), void *opaque)
{
    return accept != NULL && navigation_accept_native_resource_fingerprint(session)
        && navigation_relayout_retaining_incumbent(session, accept, opaque);
}

const DrawCommand *navigation_scroll_text_anchor(
    const LayoutDocument *layout, int scroll_y, int *viewport_offset)
{
    if (viewport_offset != NULL) *viewport_offset = 0;
    if (layout == NULL) return NULL;
    const DrawCommand *fallback = NULL;
    for (size_t at = 0; at < layout->count; at++) {
        const DrawCommand *command = &layout->commands[at];
        if (command->type != DRAW_TEXT || command->text == NULL
            || command->text_length == 0
            || draw_command_is_text_shadow(command)) continue;
        if (fallback == NULL) fallback = command;
        int64_t bottom = (int64_t) command->y + command->height;
        if (bottom <= scroll_y) continue;
        if (viewport_offset != NULL)
            *viewport_offset = command->y - scroll_y;
        return command;
    }
    return fallback;
}

int navigation_scroll_for_text_anchor(
    const LayoutDocument *layout, const DrawCommand *anchor,
    int viewport_offset, int fallback)
{
    if (layout == NULL || anchor == NULL || anchor->text == NULL)
        return fallback;
    uintptr_t wanted = (uintptr_t) anchor->text;
    for (size_t at = 0; at < layout->count; at++) {
        const DrawCommand *command = &layout->commands[at];
        if (command->type != DRAW_TEXT || command->text == NULL
            || command->text_length == 0
            || draw_command_is_text_shadow(command)) continue;
        uintptr_t start = (uintptr_t) command->text;
        if (start > UINTPTR_MAX - command->text_length) continue;
        if (wanted >= start && wanted < start + command->text_length) {
            int64_t target = (int64_t) command->y - viewport_offset;
            return target <= 0 ? 0
                : (target > INT_MAX ? INT_MAX : (int) target);
        }
    }
    return fallback;
}

typedef struct {
    char *user_css;
    size_t user_css_length;
    Stylesheet stylesheet;
    StylesheetDocumentResources resources;
    ExternalStylesheetStats external;
    LayoutDocument layout;
    LayoutReuseCache *layout_reuse;
    ViewportContext viewport;
    unsigned page_zoom_percent;
    bool layout_provisional;
    bool style_rebuild_required;
    bool basic_presentation;
} NavigationPresentation;

struct NavigationUserCssTransaction {
    NavigationSession *session;
    NavigationPresentation previous;
    int anchored_scroll;
    bool history_band;
    bool previous_scripted;
    bool retains_author_resources;
};

static void presentation_destroy(Budget *budget, NavigationPresentation *state)
{
    layout_destroy(&state->layout);
    stylesheet_destroy(&state->stylesheet);
    stylesheet_document_resources_destroy(&state->resources);
    layout_reuse_cache_destroy(state->layout_reuse);
    budget_free(budget, state->user_css);
}

/* Move directly into the existing transaction. Basic borrows the author
   resource ledger in place; it never owns a second copy. */
static void presentation_park(NavigationSession *session,
                              NavigationUserCssTransaction *transaction)
{
    NavigationPresentation *old = &transaction->previous;
    NavigationPage *page = &session->page;
    old->user_css = session->user_css;
    old->user_css_length = session->user_css_length;
    old->stylesheet = page->stylesheet;
    if (!transaction->retains_author_resources) {
        old->resources = page->stylesheet_resources;
        old->external = page->external_stylesheets;
    }
    old->layout = page->layout;
    old->layout_reuse = page->layout_reuse;
    old->viewport = session->viewport;
    old->page_zoom_percent = session->page_zoom_percent;
    old->layout_provisional = page->layout_provisional;
    old->basic_presentation = page->basic_presentation;
    old->style_rebuild_required = session->style_rebuild_required;
    /* The parked sheet is unreachable by reclaim. Rebuild its optional
       inline memo on demand if the shell refuses this candidate. */
    (void) stylesheet_drop_inline_scans(&old->stylesheet);
}

/* Consume either a newly built candidate or the parked incumbent.
   The caller discards the moved-from record without running its destructor. */
static void presentation_install(NavigationSession *session,
                                 const NavigationPresentation *state,
                                 bool retain_resources)
{
    NavigationPage *page = &session->page;
    session->user_css = state->user_css;
    session->user_css_length = state->user_css_length;
    page->stylesheet = state->stylesheet;
    if (!retain_resources) {
        page->stylesheet_resources = state->resources;
        page->external_stylesheets = state->external;
    }
    page->layout = state->layout;
    page->layout_reuse = state->layout_reuse;
    session->viewport = state->viewport;
    session->page_zoom_percent = state->page_zoom_percent;
    page->layout_provisional = state->layout_provisional;
    page->basic_presentation = state->basic_presentation;
    session->style_rebuild_required = state->style_rebuild_required;
}

static void presentation_finish(NavigationSession *session,
                                NavigationUserCssTransaction *transaction)
{
    session->presentation_pending = false;
    budget_free(session->budget, transaction);
}

/* `viewport` replaces the page's layout viewport (a page-zoom change) or is
   NULL to keep it. */
static NavigationUserCssTransaction *navigation_apply_presentation_css_begin(
    NavigationSession *session, const char *css, size_t length,
    bool allow_author_fallback, const ViewportContext *viewport,
    unsigned zoom_percent, NavigationPresentationMode mode)
{
    bool basic = mode != NAVIGATION_PRESENTATION_AUTHOR;
    if (session == NULL || session->budget == NULL || session->presentation_pending
        || !session->page.loaded
        || (css == NULL && length != 0) || length > 128u * 1024u)
        return NULL;
    const ViewportContext *next_viewport =
        viewport == NULL ? &session->viewport : viewport;
    /* Scroll anchoring below reads the reader's text anchor out of the
       page's layout: a bounded focus layout is completed first. */
    if (navigation_bounded_focus_region_end(session) != 0
        && !navigation_complete_layout_sync(session)) return NULL;
    NavigationUserCssTransaction *transaction = budget_calloc_category(
        session->budget, BUDGET_CATEGORY_STYLE, 1u, sizeof(*transaction));
    if (transaction == NULL) return NULL;
    session->presentation_pending = true;
    transaction->session = session;
    transaction->retains_author_resources = basic;
    NavigationPresentation next = {
        .user_css_length = length, .viewport = *next_viewport,
        .page_zoom_percent = zoom_percent, .basic_presentation = basic
    };
    if (length != 0) {
        next.user_css = budget_malloc(session->budget, length + 1u);
        if (next.user_css == NULL) {
            presentation_finish(session, transaction);
            return NULL;
        }
        memcpy(next.user_css, css, length);
        next.user_css[length] = '\0';
    }

    /* Changing presentation is not a new navigation. Keep validated response
       bytes and redirect/referrer provenance even after the HTTP cache evicts
       them, without mutating the incumbent ledger needed by rollback. */
    bool okay = basic || !session->external_resources_enabled
        || stylesheet_document_resources_copy_for_rebuild(
               &next.resources, &session->page.stylesheet_resources);
    if (okay) okay = basic || session->external_resources_enabled
        ? stylesheet_build_context_deferred(
              &next.stylesheet, session->budget, &session->page.document,
              next_viewport)
        : stylesheet_build_context(
              &next.stylesheet, session->budget, &session->page.document,
              next_viewport);
    const char *document_url = session->page.document_url[0] == '\0'
        ? NULL : session->page.document_url;
    /* Basic displays a native semantic projection, not the author tree.
       Keep the raw response ledger for leaving Basic, but don't parse any
       of it simply to lay out the projection. */
    if (basic) next.stylesheet.document_rules_deferred = false;
    if (okay && !basic && session->external_resources_enabled) {
        okay = document_url != NULL
            && stylesheets_load_external_tracked_with_context(
                &session->page.document, &next.stylesheet, session->budget,
                session->page.resource_base_url, document_url,
                session->page.referrer_policy, session->maximum_stylesheets,
                session->maximum_stylesheet_bytes,
                session->maximum_stylesheet_file_bytes,
                session->resource_timeout_ms,
                session->page.resource_scheduler,
                session->browser_session, &next.resources, &next.external);
        if (okay && !allow_author_fallback) {
            /* Optional re-sampling must not trade existing author styling
               for a pressure-skipped response in the replacement sheet. */
            bool media_change = viewport != NULL
                && (next.external.skipped_media != 0u
                    || next.external.imports_skipped_conditions != 0u)
                && next.external.skipped_limit == 0u
                && next.external.skipped_pressure == 0u
                && next.external.failed == 0u
                && !next.external.deadline_exceeded;
            for (size_t i = 0; i < session->page.stylesheet_resources.count; i++) {
                if (session->page.stylesheet_resources.items[i].rules_applied
                    && (i >= next.resources.count
                        || !next.resources.items[i].rules_applied)
                    && !media_change) {
                    okay = false;
                    break;
                }
            }
        }
        if (!okay && allow_author_fallback) {
            /* Presentation overrides such as Reader mode must remain
               available when optional author CSS was unavailable during the
               original navigation (or has since fallen out of cache). Match
               commit-time degradation instead of making the toggle depend
               on re-fetching every author sheet. */
            stylesheet_document_resources_destroy(&next.resources);
            memset(&next.resources, 0, sizeof(next.resources));
            memset(&next.external, 0, sizeof(next.external));
            okay = navigation_build_usable_stylesheet_fallback(
                &next.stylesheet, session->budget, &session->page.document,
                next_viewport);
            if (okay) session->performance.stylesheet_pressure_fallbacks++;
        }
    }
    if (okay && !basic && session->page.stylesheet.static_custom_element_fallback)
        stylesheet_enable_static_custom_element_fallback(&next.stylesheet);
    if (okay && length != 0)
        okay = stylesheet_add_user_css(&next.stylesheet, next.user_css, length);
    if (okay && session->web_fonts_enabled
        && session->web_font_mode != WEB_FONTS_OFF)
        stylesheet_share_unchanged_web_fonts(&next.stylesheet,
            session->page.stylesheet.web_fonts, session->maximum_font_face_backend_bytes);
    uint64_t started = navigation_now_us();
    const NavigationEntry *entry = navigation_current(session);
    int old_scroll = entry == NULL ? 0 : entry->scroll_y;
    /* The new presentation owns different geometry. Lay out through the
       furthest plausible nearby text anchor plus two viewports of runway.
       Deep or zoomed positions need the whole layout to preserve context. */
    int screen = next_viewport->css_height;
    bool history_band = mode == NAVIGATION_PRESENTATION_BASIC_HISTORY_BAND;
    bool first_band = (mode == NAVIGATION_PRESENTATION_BASIC_BAND || history_band)
        && viewport == NULL && screen > 0
        && session->relayout_preview_threshold_us != UINT64_MAX
        && old_scroll >= 0 && old_scroll < 4 * (int64_t) screen
        && session->page.reader_analysis.extracted_nodes >= (history_band ? 512u : 1500u);
    bool built = false;
    if (okay && first_band) {
        int64_t reach = old_scroll + (history_band ? 3 : 6) * (int64_t) screen;
        bool truncated = false;
        built = reach < INT_MAX && layout_build_context_preview(
            &next.layout, session->budget, &session->page.document,
            &next.stylesheet, session->fonts, session->images,
            next_viewport, NULL, (int) reach, &truncated);
        int64_t visible_end = old_scroll + (history_band ? 2 : 5) * (int64_t) screen;
        if (built && truncated && next.layout.height >= visible_end
            && (!next.layout.preview_moved
                || next.layout.preview_moved_top >= visible_end)) {
            /* Do not offer a scroll range containing only placeholders. */
            next.layout.content_limit_y = next.layout.height;
        } else if (!built || truncated) {
            /* Never publish a band whose cut could move the reading screen.
               An unavailable band is optional, but cancellation is final. */
            okay = !next.layout.performance.cancelled;
            layout_destroy(&next.layout);
            memset(&next.layout, 0, sizeof(next.layout));
            built = false;
        }
    }
    if (okay && !built) {
        okay = layout_build_context_reuse(
            &next.layout, session->budget, &session->page.document,
            &next.stylesheet, session->fonts, session->images,
            next_viewport, NULL);
    }
    if (!okay) {
        presentation_destroy(session->budget, &next);
        presentation_finish(session, transaction);
        return NULL;
    }

    int viewport_offset = 0;
    /* Plain CSS/zoom relayouts reuse text storage; switching to or from the
       Basic projection does not. The browser matches visible positions
       after commit, not arbitrary equal text addresses in the two trees. */
    const DrawCommand *anchor = basic != session->page.basic_presentation
        ? NULL : navigation_scroll_text_anchor(
            &session->page.layout, old_scroll, &viewport_offset);
    /* A zoom change keeps the anchor at the same place on screen: carry
       its offset and the fallback scroll through device pixels. */
    int fallback_scroll = old_scroll;
    if (viewport != NULL) {
        viewport_offset = viewport_device_to_css(
            viewport, viewport_css_to_device(&session->viewport,
                                             viewport_offset));
        fallback_scroll = viewport_device_to_css(
            viewport, viewport_css_to_device(&session->viewport,
                                             old_scroll));
    }
    if (basic == session->page.basic_presentation
        && session->page.layout.scroll_generation != 0)
        layout_transfer_scroll_state(&session->page.layout, &next.layout);
    int anchored_scroll = navigation_scroll_for_text_anchor(
        &next.layout, anchor, viewport_offset, fallback_scroll);
    transaction->history_band = history_band;
    transaction->previous_scripted = session->page.runtime != NULL;
    transaction->anchored_scroll = anchored_scroll;
    next.layout_provisional = next.layout.content_limit_y != 0;
    /* Keep candidate geometry private to the shell until commit: no script
       attachment, observer notification, publication or scroll change. */
    presentation_park(session, transaction);
    presentation_install(session, &next, transaction->retains_author_resources);
    session->performance.relayout_us += navigation_record_layout_slices(
        session, started, &session->page.layout);
    return transaction;
}

NavigationUserCssTransaction *navigation_apply_user_css_begin(
    NavigationSession *session, const char *css, size_t length)
{
    return session == NULL ? NULL : navigation_apply_presentation_css_begin(
        session, css, length, true, NULL, session->page_zoom_percent,
        NAVIGATION_PRESENTATION_AUTHOR);
}

static bool navigation_viewport_scale_equal(const ViewportContext *a,
                                            const ViewportContext *b)
{
    return a->device_width == b->device_width && a->device_height == b->device_height
        && a->css_width == b->css_width && a->css_height == b->css_height
        && a->scale_numerator == b->scale_numerator
        && a->scale_denominator == b->scale_denominator;
}

static NavigationUserCssTransaction *navigation_apply_zoomed_presentation_begin(
    NavigationSession *session, const char *css, size_t length,
    unsigned zoom_percent, NavigationPresentationMode mode)
{
    if (session == NULL || !viewport_page_zoom_valid(zoom_percent)
        || !session->page.loaded) return NULL;
    /* Resolve again rather than trusting the stored zoom: it also names
       the zoom for the next navigation, which this page may predate. */
    ViewportContext next;
    if (!navigation_resolve_page_viewport(
            session, &session->page.document,
            session->viewport.device_width, session->viewport.device_height,
            zoom_percent, &next)) return NULL;
    bool same = navigation_viewport_scale_equal(&next, &session->viewport);
    /* Only a changed presentation sheet (Reader/Basic) may intentionally
       degrade author styling. Zoom alone must keep every applied source. */
    bool same_css = length == session->user_css_length
        && (length == 0 || (css != NULL
            && !memcmp(css, session->user_css, length)));
    return navigation_apply_presentation_css_begin(
        session, css, length, !same_css, same ? NULL : &next, zoom_percent,
        mode);
}

NavigationUserCssTransaction *navigation_resize_begin(
    NavigationSession *session, int width, int height)
{
    ViewportContext next;
    if (!session->page.loaded ||
        !navigation_resolve_page_viewport(session, &session->page.document,
            width, height, navigation_page_zoom(session), &next)) return NULL;
    return navigation_apply_presentation_css_begin(session, session->user_css,
        session->user_css_length, false, &next, navigation_page_zoom(session),
        session->page.basic_presentation ? NAVIGATION_PRESENTATION_BASIC
                                         : NAVIGATION_PRESENTATION_AUTHOR);
}

NavigationUserCssTransaction *navigation_apply_presentation_begin(
    NavigationSession *session, const char *css, size_t length,
    unsigned zoom_percent)
{
    return navigation_apply_zoomed_presentation_begin(
        session, css, length, zoom_percent, NAVIGATION_PRESENTATION_AUTHOR);
}

NavigationUserCssTransaction *navigation_apply_basic_presentation_begin(
    NavigationSession *session, const char *css, size_t length,
    bool allow_preview, bool history_band)
{
    return navigation_apply_zoomed_presentation_begin(
        session, css, length, VIEWPORT_PAGE_ZOOM_DEFAULT,
        !allow_preview ? NAVIGATION_PRESENTATION_BASIC
            : history_band ? NAVIGATION_PRESENTATION_BASIC_HISTORY_BAND
                           : NAVIGATION_PRESENTATION_BASIC_BAND);
}

bool navigation_presentation_unchanged(const NavigationSession *session,
                                       const char *css, size_t length,
                                       unsigned zoom_percent)
{
    if (session == NULL || !viewport_page_zoom_valid(zoom_percent)
        || !session->page.loaded || (css == NULL && length != 0)
        || length != session->user_css_length
        || (length != 0 && memcmp(css, session->user_css, length) != 0))
        return false;
    ViewportContext next;
    return navigation_resolve_page_viewport(
               session, &session->page.document,
               session->viewport.device_width,
               session->viewport.device_height, zoom_percent, &next)
        && navigation_viewport_scale_equal(&next, &session->viewport);
}

void navigation_apply_user_css_commit(
    NavigationSession *session, NavigationUserCssTransaction *transaction)
{
    navigation_commit_presentation(session, transaction, NULL, NULL);
}

void navigation_commit_presentation(NavigationSession *session,
                                    NavigationUserCssTransaction *transaction,
                                    void (*adopt_shell)(void *), void *opaque)
{
    if (session == NULL || transaction == NULL || !session->presentation_pending
        || transaction->session != session) return;
    publish_full_layout(session, transaction->previous.layout.height);
    if (adopt_shell) adopt_shell(opaque);
    session->page.layout_completion_retry_us = 0;
    session->page.layout_completion_failures = 0;
    if (session->page.runtime != NULL)
        script_runtime_set_stylesheet(
            session->page.runtime, &session->page.stylesheet);
    navigation_attach_layout(session);
    if (session->page.layout_provisional) {
        session->performance.provisional_relayouts++;
        /* Let the restored screen show before optional completion. */
        if (transaction->history_band)
            session->page.layout_completion_retry_us =
                navigation_now_us() + UINT64_C(300000);
    }
    const ViewportContext *viewport = &session->viewport;
    if (!navigation_viewport_scale_equal(viewport, &transaction->previous.viewport)) {
        script_runtime_set_viewport(session->page.runtime, viewport->css_width,
            viewport->css_height, viewport->device_width, viewport->device_height);
        script_runtime_notify_viewport_changed(session->page.runtime);
    }
    int maximum = navigation_max_scroll(session);
    (void) navigation_set_scroll(session, transaction->anchored_scroll > maximum
        ? maximum : transaction->anchored_scroll);
    if (session->page.basic_presentation
        && !transaction->previous.basic_presentation) {
        /* The old author sheet is discarded by a successful Basic switch.
           Lend it to the existing single-entry cache instead, so a later
           Back can reuse it only after checking the fresh source inputs. */
        /* Activation can retire scripts immediately before commit. That
           must not make a formerly scripted sheet eligible for reuse. */
        if (!transaction->previous_scripted && session->page.runtime == NULL)
            navigation_compiled_stylesheet_cache_store_sheet(
                session, &session->page, &transaction->previous.stylesheet);
        session->page.compiled_stylesheet_cacheable = false;
        session->page.compiled_stylesheet_head_valid = false;
    }
    if (session->page.visual_batch_targets != NULL) {
        navigation_clear_visual_batch_targets(session->budget, &session->page);
        navigation_look_again(&session->page);
    }
    presentation_destroy(session->budget, &transaction->previous);
    presentation_finish(session, transaction);
}

bool navigation_apply_user_css_rollback(
    NavigationSession *session, NavigationUserCssTransaction *transaction)
{
    if (session == NULL || transaction == NULL || !session->presentation_pending
        || transaction->session != session) return false;
    layout_destroy(&session->page.layout);
    if (session->page.visual_batch_targets != NULL) {
        navigation_clear_visual_batch_targets(session->budget, &session->page);
        navigation_look_again(&session->page);
    }
    stylesheet_destroy(&session->page.stylesheet);
    if (!transaction->retains_author_resources)
        stylesheet_document_resources_destroy(&session->page.stylesheet_resources);
    layout_reuse_cache_destroy(session->page.layout_reuse);
    budget_free(session->budget, session->user_css);
    presentation_install(session, &transaction->previous, transaction->retains_author_resources);
    presentation_finish(session, transaction);
    return true;
}

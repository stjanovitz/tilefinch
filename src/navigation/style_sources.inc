/* Incremental style sources: collects inserted <style>, stylesheet <link>
   and adopted sheets and appends them to the live stylesheet. */

static lxb_dom_node_t *navigation_style_owner(lxb_dom_node_t *node)
{
    for (lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT && node_name_is(at, "style"))
            return at;
    }
    return NULL;
}

static lxb_dom_node_t *navigation_document_order_next(
    lxb_dom_node_t *node, const lxb_dom_node_t *root)
{
    if (node == NULL) return NULL;
    if (node->first_child != NULL) return node->first_child;
    for (lxb_dom_node_t *at = node; at != NULL && at != root; at = at->parent) {
        if (at->next != NULL) return at->next;
    }
    return NULL;
}

static bool navigation_style_candidate_add(
    lxb_dom_node_t **candidates, size_t *count, size_t capacity,
    lxb_dom_node_t *node)
{
    for (size_t i = 0; i < *count; i++) {
        if (candidates[i] == node) return true;
    }
    if (*count == capacity) return false;
    candidates[(*count)++] = node;
    return true;
}

static bool navigation_is_style_source_candidate(lxb_dom_node_t *node)
{
    return node_name_is(node, "style") || navigation_is_stylesheet_link(node)
        || navigation_is_style_preload(node);
}

/* A connected subtree's <style> elements and stylesheet or style-preload
   <link> elements. Returns false when the journal's subtrees together are
   too large to inspect (`work` counts the nodes visited so far, against
   `work_limit`), or when this one holds a <base> (every URL would resolve
   anew) or a source the sheet already ingested: a subtree the journal
   records only as moved may have been edited while it was detached. The
   bound is the document walk's own: a framework that inserts a whole
   component tree at once (archive.org's search page, thousands of nodes)
   costs a walk of it here, where refusing costs a full rebuild. */
static bool navigation_collect_subtree_sources(
    const Stylesheet *sheet, lxb_dom_node_t *root,
    lxb_dom_node_t **candidates, size_t *count, size_t capacity,
    size_t *work, size_t work_limit)
{
    for (lxb_dom_node_t *at = root; at != NULL;
         at = navigation_document_order_next(at, root)) {
        if (++*work > work_limit) return false;
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (node_name_is(at, "base")) return false;
        if (!navigation_is_style_source_candidate(at)) continue;
        if (stylesheet_style_source_known(sheet, at)
            || !navigation_style_candidate_add(
                   candidates, count, capacity, at)) return false;
    }
    return true;
}

/* Whether the sheet a link names already has its rules applied: the ordered
   loaders apply one URL once, at its first reference, so a new or changed
   reference to it is not a plain insertion. Known sources are live here
   (a freed one leaves the sheet's sources bounded out). */
static bool navigation_link_url_applied(NavigationSession *session,
                                        lxb_dom_node_t *link)
{
    size_t href_length = 0;
    const char *href = document_attribute(link, "href", &href_length);
    if (href == NULL) return false;
    if (stylesheet_document_resources_link_applied(
            &session->page.stylesheet_resources,
            session->page.resource_base_url, href, href_length)) return true;
    const Stylesheet *sheet = &session->page.stylesheet;
    for (size_t i = 0; i < sheet->style_source_count; i++) {
        lxb_dom_node_t *source =
            (lxb_dom_node_t *) sheet->style_source_nodes[i];
        if (source == link || !node_name_is(source, "link")) continue;
        size_t length = 0;
        const char *other = document_attribute(source, "href", &length);
        if (other != NULL && length == href_length
            && memcmp(other, href, length) == 0) return true;
    }
    return false;
}

const char *navigation_page_document_url(NavigationSession *session)
{
    if (session->page.document_url[0] != '\0')
        return session->page.document_url;
    const NavigationEntry *entry = navigation_current(session);
    return entry == NULL ? NULL : entry->url;
}

typedef struct {
    NavigationSession *session;
    lxb_dom_node_t *link;
} NavigationLinkAppend;

static bool navigation_append_link_source(Stylesheet *sheet, void *opaque)
{
    NavigationLinkAppend *input = opaque;
    NavigationSession *session = input->session;
    uint64_t started = navigation_now_us();
    bool loaded = stylesheets_append_ordered_suffix_with_context(
        sheet, session->budget, &input->link, 1,
        session->page.resource_base_url,
        navigation_page_document_url(session),
        session->page.referrer_policy,
        &session->page.document.content_security_policy,
        session->maximum_stylesheets, session->maximum_stylesheet_bytes,
        session->maximum_stylesheet_file_bytes, session->resource_timeout_ms,
        session->page.resource_scheduler, session->browser_session,
        &session->page.stylesheet_resources,
        &session->page.external_stylesheets);
    session->performance.style_append_load_us += navigation_now_us() - started;
    return loaded;
}

typedef struct {
    const PocDocument *document;
    lxb_dom_node_t *sheet;
    uint32_t revision;
} NavigationAdoptedAppend;

static bool navigation_append_adopted_source(Stylesheet *sheet, void *opaque)
{
    const NavigationAdoptedAppend *input = opaque;
    return stylesheet_add_adopted_sheet(sheet, input->document, input->sheet,
                                        input->revision);
}

bool navigation_settle_style_preloads(
    NavigationSession *session, lxb_dom_node_t *const *nodes, size_t count)
{
    return count == 0 || stylesheets_settle_style_preloads_with_context(
        &session->page.stylesheet, session->budget, nodes, count,
        session->page.resource_base_url,
        navigation_page_document_url(session),
        session->page.referrer_policy,
        &session->page.document.content_security_policy,
        session->maximum_stylesheets, session->maximum_stylesheet_bytes,
        session->maximum_stylesheet_file_bytes, session->resource_timeout_ms,
        session->page.resource_scheduler, session->browser_session,
        &session->page.stylesheet_resources,
        &session->page.external_stylesheets);
}

static bool navigation_style_append_refused(const char *reason)
{
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_TRACE_MUTATION_JOURNAL") != NULL) {
        fprintf(stderr, "style-append refused: %s\n", reason);
    }
#endif
    (void) reason;
    return false;
}

/* A refusal after the sheet already lost the adopted sources the change
   dropped: the append failed part way, which only a rebuild repairs. A
   later call would no longer see those sources as removed, nor drop the
   styles their rules gave (navigation_settle_read_sheets). */
static bool navigation_style_append_abandoned(NavigationSession *session,
                                              bool sheet_changed,
                                              const char *reason)
{
    if (sheet_changed)
        session->performance.mutation_style_append_fallbacks++;
    return navigation_style_append_refused(reason);
}

/* A root that began or stopped adopting a held sheet restyles its own subtree.
   :host and ::slotted can reach outside the carrier itself: include its host
   and light children, not just the shadow tree. */
static void navigation_invalidate_rescoped_roots(
    LayoutReuseCache *reuse, const lxb_dom_node_t *const *roots, size_t count)
{
    for (size_t i = 0; i < count; i++)
        layout_reuse_cache_invalidate_tree(
            reuse, (lxb_dom_node_t *) (roots[i]->parent != NULL
                ? roots[i]->parent : roots[i]), false);
}

/* Whether a span of CSS text mentions `word`, ignoring ASCII case. */
static bool navigation_css_mentions(const char *css, size_t length,
                                    const char *word)
{
    size_t word_length = strlen(word);
    for (size_t i = 0; word_length <= length && i <= length - word_length;
         i++) {
        if (strncasecmp(css + i, word, word_length) == 0) return true;
    }
    return false;
}

/* stylesheet_constructed_text_plain, of the sheet's current text. */
static bool navigation_adopted_sheet_plain(lxb_dom_node_t *node)
{
    return stylesheet_constructed_sheet_plain(node);
}

/* Whether a constructed sheet's text mentions `word` (ASCII case
   ignored); true when the text cannot be read. */
static bool navigation_adopted_sheet_mentions(lxb_dom_node_t *node,
                                              const char *word)
{
    size_t length = 0;
    const char *css = document_cssom_sheet_text(node, &length);
    if (css == NULL) {
        lxb_dom_node_t *child = node->first_child;
        if (child != NULL && child->next != NULL) return true;
        css = child == NULL ? NULL : document_text_data(child, &length);
    }
    return css != NULL && navigation_css_mentions(css, length, word);
}

/* Whether a <style> element's text holds no at-rule besides @media and
   @supports, read as one run: its rules then reach only the elements their
   selectors match. Keyframes, @font-face, @import, layers and the rest can
   change what elements no new selector names resolve. */
static bool navigation_style_text_selector_only(lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *css = document_cssom_sheet_text(node, &length);
    if (css == NULL) {
        lxb_dom_node_t *child = node->first_child;
        if (child == NULL) return true;
        if (child->next != NULL) return false;
        css = document_text_data(child, &length);
        if (css == NULL) return false;
    }
    for (size_t at = 0; at < length; at++) {
        if (css[at] != '@') continue;
        size_t rest = length - at - 1u;
        if (!(rest >= 5 && strncasecmp(css + at + 1u, "media", 5) == 0)
            && !(rest >= 8 && strncasecmp(css + at + 1u, "supports", 8) == 0))
            return false;
    }
    return true;
}

/* A <style> step's appended rules restyle only the elements carrying their
   subjects' keys (layout_reuse_cache_drop_styles_carrying) when they leave
   the parse context as it was. A StyleX-sized append keys a few hundred. */
#define NAVIGATION_STYLE_APPEND_KEY_LIMIT 256u

/* Adds the hosts whose roots adopt held adopted source `node`
   (stylesheet_adopted_source_hosts); the whole document when its rules may
   reach the document tree or the hosts do not fit. */
static void navigation_style_image_scope_add_source(
    NavigationStyleImageScope *scope, const Stylesheet *sheet,
    const lxb_dom_node_t *node)
{
    if (scope->whole_document) return;
    /* Sheet-wide state the parse may have changed (see
       navigation_adopted_sheet_plain) reaches every element, and so may a
       keyframes rule an element outside names in its animation. */
    if (!navigation_adopted_sheet_plain((lxb_dom_node_t *) node)
        || navigation_adopted_sheet_mentions((lxb_dom_node_t *) node,
                                             "keyframes")) {
        scope->whole_document = true;
        return;
    }
    lxb_dom_node_t *hosts[NAVIGATION_STYLE_IMAGE_HOST_LIMIT];
    size_t count = stylesheet_adopted_source_hosts(
        sheet, node, hosts, NAVIGATION_STYLE_IMAGE_HOST_LIMIT);
    for (size_t h = 0; count != SIZE_MAX && h < count; h++) {
        bool known = false;
        for (size_t at = 0; !known && at < scope->count; at++)
            known = scope->hosts[at] == hosts[h];
        if (known) continue;
        if (scope->count == NAVIGATION_STYLE_IMAGE_HOST_LIMIT) {
            count = SIZE_MAX;
            break;
        }
        scope->hosts[scope->count++] = hosts[h];
    }
    if (count == SIZE_MAX) scope->whole_document = true;
}

/* getComputedStyle keeps resolved styles across reads (js_computed_style.c):
   an in-place sheet change drops those it can reach, by the scope the
   layout reuse cache's styles follow (the hosts the changed rules reach,
   the hosts of the roots whose adoption moved: navigation_invalidate_
   rescoped_roots); `everything` or too many subtrees, all of them. A new
   sheet generation (rules appended or removed) empties them regardless. */
#define NAVIGATION_COMPUTED_STYLE_SCOPE_LIMIT 16u
static void navigation_drop_computed_styles(
    NavigationSession *session, const NavigationStyleImageScope *scope,
    const lxb_dom_node_t *const *rescoped, size_t rescoped_count,
    bool everything)
{
    if (session->page.runtime == NULL) return;
    lxb_dom_node_t *roots[NAVIGATION_COMPUTED_STYLE_SCOPE_LIMIT];
    size_t count = 0;
    bool whole = everything || (scope != NULL && scope->whole_document);
    for (size_t i = 0; !whole && scope != NULL && i < scope->count; i++) {
        if (count == NAVIGATION_COMPUTED_STYLE_SCOPE_LIMIT) whole = true;
        else roots[count++] = scope->hosts[i];
    }
    for (size_t i = 0; !whole && i < rescoped_count; i++) {
        if (count == NAVIGATION_COMPUTED_STYLE_SCOPE_LIMIT) whole = true;
        else roots[count++] = (lxb_dom_node_t *) (rescoped[i]->parent != NULL
            ? rescoped[i]->parent : rescoped[i]);
    }
    script_runtime_drop_computed_styles_within(
        session->page.runtime, whole ? NULL : roots, whole ? 0 : count);
}

/* The held adopted sources (the sheet's adopted tail) that must leave the
   sheet before the tier can be appended in place: those the tier no longer
   holds, those whose text was replaced since they were parsed
   (replaceSync), and those it reordered, chosen as the fewest whose removal
   leaves the rest in tier order (the complement of a longest increasing
   run of tier positions). The reordered and replaced ones are parsed again
   at their position by the caller, a reordered one from the parsed form
   the document caches. NULL when that is possible (count 0: nothing to
   remove), else the refusal. */
static const char *navigation_plan_adopted_removal(
    NavigationSession *session, lxb_dom_node_t *const *tier,
    const uint32_t *tier_revisions, size_t tier_count,
    const lxb_dom_node_t **removed, size_t *removed_count)
{
    *removed_count = 0;
    Stylesheet *sheet = &session->page.stylesheet;
    size_t held = sheet->scopes.adopted_source_count;
    if (held == 0) return NULL;
    if (held > DOCUMENT_ADOPTED_TIER_LIMIT || held > sheet->style_source_count)
        return "adopted bound";
    size_t base = sheet->style_source_count - held;
    int position[DOCUMENT_ADOPTED_TIER_LIMIT];
    bool replaced[DOCUMENT_ADOPTED_TIER_LIMIT] = {false};
    bool in_order = true, any_replaced = false;
    int last = -1;
    for (size_t k = 0; k < held; k++) {
        position[k] = -1;
        for (size_t i = 0; i < tier_count; i++) {
            if (tier[i] == sheet->style_source_nodes[base + k]) {
                position[k] = (int) i;
                break;
            }
        }
        if (position[k] <= last) in_order = false;
        else last = position[k];
        /* Revision 0 is unknown: the signature below then refuses. */
        uint32_t parsed = sheet->style_source_revisions[base + k];
        replaced[k] = position[k] >= 0 && parsed != 0
            && parsed != tier_revisions[position[k]];
        any_replaced = any_replaced || replaced[k];
    }
    /* In order, all present and unchanged: the ordinary insertion below
       applies. */
    if (in_order && !any_replaced) return NULL;
    /* Every held source's rules must be those of the text revision the
       sheet records for it (the parsed fold proves it): only then can its
       rules be taken out, or one replaced in place be told from the rest. */
    uint64_t signature = 0;
    for (size_t k = 0; k < held; k++) {
        lxb_dom_node_t *node =
            (lxb_dom_node_t *) sheet->style_source_nodes[base + k];
        uint32_t revision = sheet->style_source_revisions[base + k];
        if (revision != 0) {
        } else if (position[k] >= 0) revision = tier_revisions[position[k]];
        else if (!document_constructed_sheet_revision(
                     &session->page.document, node, &revision))
            return "adopted changed";
        signature = document_adopted_tier_hash(signature, node, revision);
    }
    if (signature != sheet->scopes.adopted_sources_signature)
        return "adopted changed";
    /* Longest strictly increasing run of tier positions (held <= 64). */
    int length[DOCUMENT_ADOPTED_TIER_LIMIT], previous[DOCUMENT_ADOPTED_TIER_LIMIT];
    int best = -1;
    for (size_t k = 0; k < held; k++) {
        length[k] = 0;
        previous[k] = -1;
        if (position[k] < 0 || replaced[k]) continue;
        length[k] = 1;
        for (size_t j = 0; j < k; j++) {
            if (position[j] >= 0 && position[j] < position[k]
                && length[j] + 1 > length[k]) {
                length[k] = length[j] + 1;
                previous[k] = (int) j;
            }
        }
        if (best < 0 || length[k] > length[best]) best = (int) k;
    }
    bool keep[DOCUMENT_ADOPTED_TIER_LIMIT] = {false};
    for (int k = best; k >= 0; k = previous[k]) keep[k] = true;
    bool keyframes_removed = false;
    for (size_t k = 0; k < held; k++) {
        if (keep[k]) continue;
        lxb_dom_node_t *node =
            (lxb_dom_node_t *) sheet->style_source_nodes[base + k];
        /* A replaced text's rules came from the text it held then. */
        if (replaced[k] ? !sheet->style_source_plain[base + k]
                        : !navigation_adopted_sheet_plain(node))
            return "adopted order";
        if (replaced[k] || document_constructed_sheet_keyframes(
                &session->page.document, node) != 0)
            keyframes_removed = true;
        removed[(*removed_count)++] = node;
    }
    /* The keyframes summary is recomputed from what stays: every kept
       source's own answer must be known. */
    for (size_t k = 0; keyframes_removed && k < held; k++) {
        if (keep[k] && document_constructed_sheet_keyframes(
                           &session->page.document,
                           sheet->style_source_nodes[base + k]) < 0) {
            *removed_count = 0;
            return "adopted keyframes";
        }
    }
    return NULL;
}

/* Whether held source `node`'s text changed since the sheet parsed it. */
static bool navigation_adopted_text_replaced(NavigationSession *session,
                                             const lxb_dom_node_t *node)
{
    const Stylesheet *sheet = &session->page.stylesheet;
    for (size_t i = 0; i < sheet->style_source_count; i++) {
        if (sheet->style_source_nodes[i] != node) continue;
        uint32_t revision = 0;
        return sheet->style_source_revisions[i] == 0
            || !document_constructed_sheet_revision(
                   &session->page.document, node, &revision)
            || revision != sheet->style_source_revisions[i];
    }
    return false;
}

/* Takes sources and their rules out of the page sheet and tells the
   retained matched-rule lists the new rule numbering (a list holding a
   removed rule is dropped). False with the sheet unchanged. */
static bool navigation_remove_sources(
    NavigationSession *session, const lxb_dom_node_t *const *removed,
    size_t removed_count, bool *affects_discovery)
{
    Stylesheet *sheet = &session->page.stylesheet;
    StylesheetAppendResult step;
    if (!stylesheet_remove_sources_tracked(
            sheet, removed, removed_count, &step, affects_discovery))
        return false;
    if (sheet->has_motion_keyframes && !sheet->motion_keyframes_outside_adopted
        && sheet->scopes.adopted_source_count != 0
        && sheet->scopes.adopted_source_count <= sheet->style_source_count) {
        size_t held = sheet->scopes.adopted_source_count;
        size_t base = sheet->style_source_count - held;
        bool keyframes = false;
        for (size_t k = 0; k < held && !keyframes; k++) {
            keyframes = document_constructed_sheet_keyframes(
                &session->page.document,
                sheet->style_source_nodes[base + k]) != 0;
        }
        sheet->has_motion_keyframes = keyframes;
    }
    layout_reuse_cache_note_stylesheet_appended_keeping_styles(
        session->page.layout_reuse, sheet, step.remap, step.old_count,
        NULL, 0, step.remap != NULL || step.old_count == 0);
    stylesheet_append_result_release(sheet, &step);
    return true;
}

/* Few <style> elements leave or change in one turn; more rebuild. */
#define NAVIGATION_STYLE_DEPARTED_LIMIT 8u

static bool navigation_style_departed(const lxb_dom_node_t *const *departed,
                                      size_t count, const lxb_dom_node_t *node)
{
    for (size_t i = 0; i < count; i++)
        if (departed[i] == node) return true;
    return false;
}

/* Lists a held <style> whose rules must leave the sheet, once. False when
   only a rebuild can take them out: a <link>, a shadow tree's <style>, or
   text that changed more of the sheet than its rules. */
static bool navigation_style_departed_add(
    const Stylesheet *sheet, const lxb_dom_node_t *node,
    const lxb_dom_node_t **departed, size_t *count)
{
    if (navigation_style_departed(departed, *count, node)) return true;
    if (*count == NAVIGATION_STYLE_DEPARTED_LIMIT
        || node->local_name != LXB_TAG_STYLE
        || !stylesheet_style_source_removable(sheet, node)) return false;
    departed[(*count)++] = node;
    return true;
}

/* What script reads may parse again between two relayouts. A page adding
   rules to one large <style> and reading after each would otherwise parse
   the whole text every time; past this, reads answer from the installed
   rules and the relayout applies the change. */
#define NAVIGATION_READ_REPARSE_LIMIT (64u * 1024u)
static bool navigation_style_read_reparse(NavigationSession *session,
                                          const lxb_dom_node_t *node)
{
    size_t length = 0, bytes = 0;
    if (document_cssom_sheet_text(node, &length) != NULL) bytes = length;
    else
        for (lxb_dom_node_t *child = node->first_child; child != NULL;
             child = child->next)
            if (document_text_data(child, &length) != NULL) bytes += length;
    uint32_t *spent = &session->page.read_sheet_settle.reparsed_bytes;
    if (bytes > NAVIGATION_READ_REPARSE_LIMIT - *spent) return false;
    *spent += (uint32_t) bytes;
    return true;
}

/* Takes the planned adopted sources out (navigation_remove_sources) and
   restores the sheet's adopted signature and keyframes summary for what
   stays. */
static bool navigation_remove_adopted_sources(
    NavigationSession *session, const lxb_dom_node_t *const *removed,
    size_t removed_count, bool *affects_discovery)
{
    Stylesheet *sheet = &session->page.stylesheet;
    uint64_t started = navigation_now_us();
    /* A summary no removed sheet helped set stays as it is. */
    bool recompute_keyframes = false;
    for (size_t i = 0; i < removed_count; i++)
        recompute_keyframes = recompute_keyframes
            || document_constructed_sheet_keyframes(
                   &session->page.document, removed[i]) != 0;
    if (!navigation_remove_sources(session, removed, removed_count,
                                   affects_discovery)) return false;
    size_t held = sheet->scopes.adopted_source_count;
    size_t base = sheet->style_source_count - held;
    uint64_t signature = 0;
    bool keyframes = sheet->motion_keyframes_outside_adopted;
    for (size_t k = 0; k < held; k++) {
        const lxb_dom_node_t *node = sheet->style_source_nodes[base + k];
        uint32_t revision = 0;
        if (!document_constructed_sheet_revision(
                &session->page.document, node, &revision)) return false;
        signature = document_adopted_tier_hash(signature, node, revision);
        keyframes = keyframes || document_constructed_sheet_keyframes(
            &session->page.document, node) > 0;
    }
    sheet->scopes.adopted_sources_signature = signature;
    if (recompute_keyframes) sheet->has_motion_keyframes = keyframes;
    session->performance.style_append_track_us +=
        navigation_now_us() - started;
    return true;
}

/* Whether `node` is, or is inside, a subtree the journal inserted from
   outside the document: no part of it was a source the sheet parsed. */
static bool navigation_journal_inserted_within(
    const ScriptMutationJournal *mutations, const lxb_dom_node_t *node)
{
    for (const lxb_dom_node_t *at = node; at != NULL; at = at->parent)
        if (navigation_journal_inserted((void *) mutations, at)) return true;
    return false;
}

bool navigation_style_sources_held(NavigationSession *session)
{
    Stylesheet *sheet = &session->page.stylesheet;
    size_t documents = sheet->style_source_count
        - sheet->scopes.adopted_source_count;
    size_t at = 0;
    while (at < documents
           && navigation_node_connected(sheet->style_source_nodes[at])) at++;
    if (at == documents) return true;
    /* The sources of a document whose list reads the same: those between
       two the sheet holds stand for the ones it lost there, when there are
       as many. */
    const lxb_dom_node_t *nodes[STYLE_SOURCE_NODE_LIMIT];
    size_t next = 0;
    lxb_dom_node_t *root = lxb_dom_interface_node(session->page.document.html);
    for (lxb_dom_node_t *node = root; node != NULL;
         node = navigation_document_order_next(node, root)) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT
            || !navigation_is_style_source_candidate(node)) continue;
        if (next == documents) return false;
        const lxb_dom_node_t *held = sheet->style_source_nodes[next];
        if (held != node
            && (navigation_node_connected(held)
                || !node_name_is(node, "style")
                || stylesheet_style_source_known(sheet, node))) return false;
        nodes[next++] = node;
    }
    if (next != documents) return false;
    memcpy(sheet->style_source_nodes, nodes, documents * sizeof(nodes[0]));
    return true;
}

/* `images_rebuilt`: this relayout re-derives the whole image table anyway,
   so image elements the journal cannot account for are not a reason to
   refuse. `images_unaccounted`, when not NULL: the caller can rebuild the
   image table; instead of refusing over such elements the append goes on
   and sets it, and the caller must then rebuild the table. `for_read`: a
   script read is installing the change ahead of the relayout
   (navigation_settle_read_sheets), which takes only sources that need no
   fetch and dispatch no event: <style> and constructed sheets. A <link>
   sheet still loading is not one a read sees either. */
static bool navigation_append_style_sources_in_place(
    NavigationSession *session, const ScriptMutationJournal *mutations,
    bool images_rebuilt, bool *images_unaccounted, bool *images_affected,
    NavigationStyleImageScope *image_scope, bool for_read)
{
    /* Document candidates (inserted <style>/<link>) stay few; a component
       framework adopts many new constructed sheets at once (archive.org
       search: 11 in one task), up to the whole tier. */
    enum { CANDIDATE_LIMIT = 8,
           ORDERED_LIMIT = CANDIDATE_LIMIT + DOCUMENT_ADOPTED_TIER_LIMIT,
           ORDER_WALK_LIMIT = NAVIGATION_DOM_TRAVERSAL_NODE_LIMIT };
    *images_affected = false;
    if (images_unaccounted != NULL) *images_unaccounted = false;
    image_scope->whole_document = false;
    image_scope->count = 0;
    uint64_t walk_started = navigation_now_us();
    if (session == NULL
        || script_mutations_trust(mutations) != SCRIPT_MUTATIONS_COMPLETE
        || mutations->count == 0
        || (mutations->image_rebuild_required && !images_rebuilt))
        return navigation_style_append_refused("journal");
    Stylesheet *sheet = &session->page.stylesheet;
    /* Past the table's bound the sheet still parsed every document source
       in order, but recorded only the first ones (and none it inserted
       since). A source the journal inserted goes in front of the recorded
       source that next follows it, or at the tail when none does, as a
       fresh build would order it; any other source change rebuilds. */
    bool bounded = sheet->style_sources_bounded_out
        && sheet->style_source_count == STYLE_SOURCE_NODE_LIMIT
        && sheet->scopes.adopted_source_count == 0
        && sheet->scopes.shadow_scope_count == 0;
    if ((sheet->style_sources_bounded_out && !bounded) || sheet->count == 0)
        return navigation_style_append_refused("sources unknown");
    const lxb_dom_node_t *previous_adopted[64];
    size_t previous_count = sheet->scopes.adopted_source_count;
    bool previous_known = previous_count <= 64
        && previous_count <= sheet->style_source_count;
    if (previous_known)
        memcpy(previous_adopted,
            sheet->style_source_nodes + sheet->style_source_count - previous_count,
            previous_count * sizeof(previous_adopted[0]));
    lxb_dom_node_t *candidates[CANDIDATE_LIMIT];
    size_t count = 0, subtree_work = 0;
    /* Held <style> sources whose rules leave the sheet: those no longer in
       the document, and those whose text or attributes changed, which are
       then inserted again at their place like new ones. */
    const lxb_dom_node_t *departed[NAVIGATION_STYLE_DEPARTED_LIMIT];
    size_t departed_count = 0, freed = 0;
    if (!bounded) {
        size_t documents = sheet->style_source_count - previous_count;
        for (size_t s = 0; s < documents; s++) {
            const lxb_dom_node_t *held = sheet->style_source_nodes[s];
            if (navigation_node_connected(held)) continue;
            if (held == NULL) {
                /* Freed, and removable (navigation_retire_style_sources). */
                freed++;
                if (navigation_style_departed(departed, departed_count, NULL))
                    continue;
                if (departed_count == NAVIGATION_STYLE_DEPARTED_LIMIT)
                    return navigation_style_append_refused("source removed");
                departed[departed_count++] = NULL;
                continue;
            }
            if (!navigation_style_departed_add(sheet, held, departed,
                                               &departed_count))
                return navigation_style_append_refused("source removed");
        }
    }
    /* Whether every record describes its change exactly. A removal, a move,
       an innerHTML replacement or an unknown change may also have taken
       image elements away, which only the fingerprint can rule out. */
    bool precise = true;
    for (size_t i = 0; i < mutations->count; i++) {
        const ScriptMutationRecord *record = &mutations->records[i];
        lxb_dom_node_t *node = record->node;
        if (record->kind == SCRIPT_MUTATION_HEAD_SCRIPT
            || record->kind == SCRIPT_MUTATION_CANVAS) continue;
        /* A read already installed this change, and nothing has written
           here since (a freed node is looked at again below). */
        if (record->sheet_settled && node != NULL) continue;
        if (node == NULL) {
            if (bounded) return navigation_style_append_refused("bounded");
            /* Freed since. A freed source is NULL in the sheet's table or
               bounded it out (navigation_retire_subtree); what it left is
               at most a <style> whose text it was. */
            precise = false;
            if (record->scope == NULL || record->sheet_settled) continue;
            if (navigation_style_owner(record->scope) == NULL) {
                if (stylesheet_style_source_known(sheet, record->scope))
                    return navigation_style_append_refused("source changed");
                continue;
            }
            node = record->scope;
        }
        if (node_name_is(node, "base"))
            return navigation_style_append_refused("base");
        lxb_dom_node_t *owner = navigation_style_owner(node);
        /* A child removed from a <style> left it: the scope is the parent
           it left, and that sheet's text changed. */
        if (owner == NULL && record->scope != NULL
            && (record->kind == SCRIPT_MUTATION_CHILD_LIST
                || record->kind == SCRIPT_MUTATION_INNER_HTML)
            && !navigation_node_connected(node))
            owner = navigation_style_owner(record->scope);
        if (owner != NULL) {
            /* Content or attributes of an already ingested <style>. */
            if (bounded
                && (stylesheet_style_source_known(sheet, owner)
                    || !navigation_node_connected(owner)
                    || !navigation_journal_inserted_within(mutations, owner)))
                return navigation_style_append_refused("known style changed");
            if (!navigation_node_connected(owner)) {
                precise = false;
                continue;
            }
            if (stylesheet_style_source_known(sheet, owner)
                && (!navigation_style_departed_add(sheet, owner, departed,
                                                   &departed_count)
                    || (for_read
                        && !navigation_style_read_reparse(session, owner))))
                return navigation_style_append_refused("known style changed");
            if (!navigation_style_candidate_add(
                    candidates, &count, CANDIDATE_LIMIT, owner))
                return navigation_style_append_refused("candidates");
            continue;
        }
        if (node_name_is(node, "link")) {
            if (for_read) return navigation_style_append_refused("read link");
            /* A link whose sheet is applied cannot change or leave without
               taking its rules along. Any other link holds no rule. */
            if (stylesheet_style_source_known(sheet, node)
                || navigation_link_url_applied(session, node)
                || (bounded
                    && (!navigation_node_connected(node)
                        || !navigation_journal_inserted_within(mutations,
                                                               node))))
                return navigation_style_append_refused("applied link changed");
            if (record->kind != SCRIPT_MUTATION_ATTRIBUTE
                && record->kind != SCRIPT_MUTATION_INLINE_STYLE
                && !(record->kind == SCRIPT_MUTATION_CHILD_LIST
                     && record->inserted_from_detached)) precise = false;
            if (navigation_node_connected(node)
                && (navigation_is_stylesheet_link(node)
                    || navigation_is_style_preload(node))
                && !navigation_style_candidate_add(
                       candidates, &count, CANDIDATE_LIMIT, node))
                return navigation_style_append_refused("candidates");
            continue;
        }
        switch (record->kind) {
        case SCRIPT_MUTATION_CHILD_LIST:
        case SCRIPT_MUTATION_INNER_HTML:
            if (record->kind != SCRIPT_MUTATION_CHILD_LIST
                || !record->inserted_from_detached) precise = false;
            /* Past the bound nothing proves a removed or moved subtree
               held no source. */
            if (bounded && (!precise || !navigation_node_connected(node)))
                return navigation_style_append_refused("bounded");
            /* A removal leaves no candidate; the document walk below proves
               no ingested source went with it. */
            if (!navigation_node_connected(node)) continue;
            if (!navigation_collect_subtree_sources(
                    sheet, node, candidates, &count, CANDIDATE_LIMIT,
                    &subtree_work, ORDER_WALK_LIMIT))
                return navigation_style_append_refused("inserted subtree");
            break;
        case SCRIPT_MUTATION_ATTRIBUTE:
        case SCRIPT_MUTATION_INLINE_STYLE:
        case SCRIPT_MUTATION_TEXT:
            break;
        case SCRIPT_MUTATION_UNKNOWN:
            if (bounded) return navigation_style_append_refused("bounded");
            precise = false;
            break;
        default:
            return navigation_style_append_refused("record kind");
        }
    }
    for (size_t k = 0; for_read && k < count; k++) {
        if (!node_name_is(candidates[k], "style"))
            return navigation_style_append_refused("read link");
    }
    const char *document_url = navigation_page_document_url(session);
    bool fetch_links = session->external_resources_enabled
        && document_url != NULL && session->page.resource_scheduler != NULL
        && session->page.resource_base_url[0] != '\0'
        && session->resource_timeout_ms > 0;
    /* Cascade order is document order. One walk proves the ingested sources
       are all still connected and in their recorded order, and positions
       every candidate among them. */
    lxb_dom_node_t *root = lxb_dom_interface_node(session->page.document.html);
    lxb_dom_node_t *ordered[ORDERED_LIMIT];
    size_t after[ORDERED_LIMIT];
    /* `seen` counts the sources that stay, `passed` their places among all
       the sheet holds. */
    size_t found = 0, seen = 0, passed = 0, steps = 0;
    bool pending = false;
    for (lxb_dom_node_t *at = root; at != NULL;
         at = navigation_document_order_next(at, root)) {
        if (++steps > ORDER_WALK_LIMIT)
            return navigation_style_append_refused("document order");
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT
            || (at->local_name != LXB_TAG_STYLE
                && at->local_name != LXB_TAG_LINK)) continue;
        bool gone = navigation_style_departed(departed, departed_count, at);
        while (passed < sheet->style_source_count
               && navigation_style_departed(departed, departed_count,
                                            sheet->style_source_nodes[passed]))
            passed++;
        bool recorded = !gone && passed < sheet->style_source_count
            && sheet->style_source_nodes[passed] == at;
        if (pending && !recorded && navigation_is_style_source_candidate(at)) {
            /* The next source after a candidate must be recorded (where
               the candidate's rules then go) or another candidate. */
            bool candidate = false;
            for (size_t k = 0; k < count && !candidate; k++)
                candidate = candidates[k] == at;
            if (!candidate) return navigation_style_append_refused("bounded");
        }
        if (recorded) {
            seen++;
            passed++;
            pending = false;
            continue;
        }
        if (!gone && stylesheet_style_source_known(sheet, at))
            return navigation_style_append_refused("source order");
        for (size_t k = 0; k < count; k++) {
            if (candidates[k] != at) continue;
            ordered[found] = at;
            after[found] = seen;
            found++;
            pending = bounded;
            break;
        }
    }
    if (found != count)
        return navigation_style_append_refused("candidate order");
    /* A source that stays was out of its recorded place. */
    if (!bounded
        && seen + departed_count + (freed == 0 ? 0 : freed - 1u)
               + previous_count != sheet->style_source_count)
        return navigation_style_append_refused("source removed");
    /* Adopted constructed sheets follow every document source, in the
       registry's order. The ones the sheet holds must be unchanged (same
       sheets, relative order and text revisions). Newly adopted sources may
       be inserted between them, using the same tracked order remap as an
       ordinary style insertion. Adoption by one more root of a sheet already
       held is no change at all. */
    lxb_dom_node_t *tier[DOCUMENT_ADOPTED_TIER_LIMIT];
    uint32_t tier_revisions[DOCUMENT_ADOPTED_TIER_LIMIT];
    uint32_t candidate_revisions[ORDERED_LIMIT];
    size_t tier_count = document_adopted_sheets_active(
        &session->page.document, tier, tier_revisions,
        DOCUMENT_ADOPTED_TIER_LIMIT);
    if (tier_count == SIZE_MAX || (bounded && tier_count != 0))
        return navigation_style_append_refused("adopted bound");
    /* Held sources the tier dropped or reordered leave the sheet first;
       the reordered ones are then inserted again below like new ones. */
    const lxb_dom_node_t *removed[DOCUMENT_ADOPTED_TIER_LIMIT];
    size_t removed_count = 0;
    const char *removal_refused = navigation_plan_adopted_removal(
        session, tier, tier_revisions, tier_count, removed, &removed_count);
    if (removal_refused != NULL)
        return navigation_style_append_refused(removal_refused);
    /* The journal describes image changes exactly, or they are ruled out
       here: otherwise the image table must be re-derived, by the caller or
       by a rebuild. Decided before the sheet changes, so a refusal leaves
       it as it was. */
    uint64_t fingerprint = 0;
    if (!navigation_resource_fingerprint(
            session, &session->page.document, &fingerprint))
        return navigation_style_append_refused("fingerprint");
    /* Written again with the text it had, or taken out and put back where
       it was: the sheet and the images its rules found are right as they
       are. */
    if (departed_count != 0 && !navigation_fingerprint_part_changed(session, 2)
        && navigation_style_sources_held(session))
        return navigation_style_append_refused("sources unchanged");
    if (!precise && !images_rebuilt
        && navigation_fingerprint_part_changed(session, 1)) {
        if (images_unaccounted == NULL)
            return navigation_style_append_refused("images unaccounted");
        *images_unaccounted = true;
    }
    bool removal_discovery = false;
    if (departed_count != 0) {
        image_scope->whole_document = true;
        bool discovery = false;
        if (!navigation_remove_sources(session, departed, departed_count,
                                       &discovery)) {
            /* Nothing changed yet: the sheet refuses before it moves. */
            image_scope->whole_document = false;
            return navigation_style_append_refused("source removal");
        }
        removal_discovery = discovery;
    }
    /* The scope table still numbers the held sources as before removal. A
       replaced text may have held keyframes an element outside names:
       its old rules reach the whole document. */
    for (size_t r = 0; r < removed_count; r++) {
        if (navigation_adopted_text_replaced(session, removed[r]))
            image_scope->whole_document = true;
        else
            navigation_style_image_scope_add_source(image_scope, sheet,
                                                    removed[r]);
    }
    if (removed_count != 0) {
        bool discovery = false;
        if (!navigation_remove_adopted_sources(session, removed,
                                               removed_count, &discovery)) {
            session->performance.mutation_style_append_fallbacks++;
            return false;
        }
        removal_discovery = removal_discovery || discovery;
    }
    bool shrunk = removed_count != 0 || departed_count != 0;
    size_t first_adopted = found, known_adopted = 0;
    uint64_t known_adopted_hash = 0;
    for (size_t i = 0; i < tier_count; i++) {
        if (seen < sheet->style_source_count
            && sheet->style_source_nodes[seen] == tier[i]) {
            known_adopted_hash = document_adopted_tier_hash(
                known_adopted_hash, tier[i], tier_revisions[i]);
            known_adopted++;
            seen++;
            continue;
        }
        if (stylesheet_style_source_known(sheet, tier[i]))
            return navigation_style_append_abandoned(
                session, shrunk, "adopted order");
        if (found == ORDERED_LIMIT)
            return navigation_style_append_abandoned(
                session, shrunk, "candidates");
        ordered[found] = tier[i];
        after[found] = seen;
        candidate_revisions[found] = tier_revisions[i];
        found++;
    }
    if (known_adopted != sheet->scopes.adopted_source_count
        || known_adopted_hash != sheet->scopes.adopted_sources_signature)
        return navigation_style_append_abandoned(
            session, shrunk, "adopted changed");
    if (seen != sheet->style_source_count)
        return navigation_style_append_abandoned(
            session, shrunk, "source removed");
    /* A document source past the table's bound leaves every adopted source
       without a bit, so shadow-only rules would reach the whole document.
       The rebuild orders document sources first and declines the adopted
       sources that no longer fit instead. */
    if (sheet->scopes.adopted_source_count != 0
        && first_adopted > STYLE_SOURCE_NODE_LIMIT - sheet->style_source_count)
        return navigation_style_append_abandoned(
            session, shrunk, "source bound");
    session->performance.style_append_walk_us +=
        navigation_now_us() - walk_started;
    lxb_dom_node_t *preloads[CANDIDATE_LIMIT];
    size_t preload_count = 0;
    bool lists_valid = true, context_changed = false, links = false;
    bool discovery = removal_discovery;
    size_t appended_total = 0, appended_sources = 0;
    lxb_dom_node_t *discovered[ORDERED_LIMIT];
    size_t discovered_count = 0;
    /* The styles the layout reuse cache drops: those within `layout_scope`
       (the removed and appended adopted sources' hosts, or everything) and
       those of the elements carrying `keys`. */
    NavigationStyleImageScope layout_scope = *image_scope;
    uint32_t keys[NAVIGATION_STYLE_APPEND_KEY_LIMIT];
    size_t key_count = 0;
    for (size_t k = 0; k < found; k++) {
        lxb_dom_node_t *node = ordered[k];
        bool style = node_name_is(node, "style");
        if (!style) {
            links = true;
            /* Without external resources a full rebuild ignores links. */
            if (!fetch_links) continue;
            if (!navigation_is_stylesheet_link(node)) {
                preloads[preload_count++] = node;
                continue;
            }
        }
        /* Earlier candidates that became sources precede this one. */
        size_t position = after[k];
        for (size_t j = 0; j < k; j++) {
            if (stylesheet_style_source_known(sheet, ordered[j])) position++;
        }
        bool adopted = k >= first_adopted;
        StylesheetAppendResult step;
        NavigationLinkAppend link = {session, node};
        NavigationAdoptedAppend adoption = {
            &session->page.document, node,
            adopted ? candidate_revisions[k] : 0
        };
        uint64_t load_before = session->performance.style_append_load_us;
        size_t transitions_before = sheet->transition_rule_count;
        uint64_t step_started = navigation_now_us();
        /* A constructed sheet goes through the builders' own path
           (stylesheet_add_adopted_sheet): exempt from style-src, recorded
           as an adopted source, its parsed form cached. */
        bool appended = adopted
            ? stylesheet_append_sources_tracked(
                  sheet, navigation_append_adopted_source, &adoption,
                  position, &step)
            : style
            ? stylesheet_append_style_elements_tracked(
                  sheet, &ordered[k], 1,
                  &session->page.document.content_security_policy,
                  position, &step)
            : stylesheet_append_sources_tracked(
                  sheet, navigation_append_link_source, &link, position,
                  &step);
        if (!appended) {
            session->performance.mutation_style_append_fallbacks++;
            return false;
        }
        /* A parse-context move changes declaration values, which the note
           below already discards; the exact selector answers survive it. */
        bool step_valid = step.remap != NULL && !step.appended_bounded_out;
        uint64_t note_started = navigation_now_us();
        uint64_t loaded = session->performance.style_append_load_us
            - load_before;
        uint64_t tracked = note_started - step_started;
        session->performance.style_append_track_us +=
            tracked > loaded ? tracked - loaded : 0;
        layout_reuse_cache_note_stylesheet_appended_keeping_styles(
            session->page.layout_reuse, sheet, step.remap, step.old_count,
            step.appended, step.appended_count, step_valid);
        uint64_t discovery_started = navigation_now_us();
        session->performance.style_append_note_us +=
            discovery_started - note_started;
        lists_valid = lists_valid && step_valid;
        discovery = discovery || step.appended_bounded_out
            || stylesheet_rules_affect_discovery(
                   sheet, step.appended, step.appended_count);
        /* Where an adopted sheet's rules reach is known once the scope
           table below is rebuilt; anything else may reach any element. A
           plain sheet (checked there) moves the parse context only by the
           sizes of the intern pools, which leaves the styles kept outside
           its hosts as they are. A <style> whose rules leave the parse
           context and the transition rules as they were, and whose
           subjects each carry a key, restyles only the elements carrying
           those keys; images may still appear anywhere. */
        bool keyed = !adopted && style && step_valid && step.local_context
            && !layout_scope.whole_document
            && sheet->transition_rule_count == transitions_before
            && navigation_style_text_selector_only(node)
            && stylesheet_rules_subject_keys(
                   sheet, step.appended, step.appended_count, keys,
                   NAVIGATION_STYLE_APPEND_KEY_LIMIT, &key_count);
        if (step.cascade_unchanged) {
            /* Nothing a style reads changed: no style or image moves. */
        } else if (!adopted || step.appended_bounded_out) {
            image_scope->whole_document = true;
            if (!keyed) layout_scope.whole_document = true;
        } else {
            discovered[discovered_count++] = node;
        }
        session->performance.style_append_discovery_us +=
            navigation_now_us() - discovery_started;
        context_changed = context_changed || step.context_changed;
        appended_total += step.appended_count;
        appended_sources++;
        stylesheet_append_result_release(sheet, &step);
    }
    if (!navigation_settle_style_preloads(session, preloads, preload_count)) {
        session->performance.mutation_style_append_fallbacks++;
        return false;
    }
    TF_PROBE(navigation_style_append(
        appended_sources, preload_count, appended_total, sheet,
        lists_valid, context_changed));
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_TRACE_MUTATION_JOURNAL") != NULL)
        fprintf(stderr, "style-append sources=%zu preloads=%zu rules=%zu/%zu "
                "lists=%d context-changed=%d precise=%d "
                "images-unaccounted=%d\n", appended_sources, preload_count,
                appended_total, sheet->count, (int) lists_valid,
                (int) context_changed, (int) precise,
                (int) (images_unaccounted != NULL && *images_unaccounted));
#endif
    /* Appending parses at the tail before the tracked insertion remaps it.
       Recompute the signature in final source order rather than keeping the
       parser's append-order hash when new adopted sources were interleaved.
       Optional sources refused by the source ceiling contribute no rules. */
    sheet->scopes.adopted_sources_signature = 0;
    for (size_t i = 0; i < tier_count; i++) {
        if (stylesheet_style_source_known(sheet, tier[i]))
            sheet->scopes.adopted_sources_signature = document_adopted_tier_hash(
                sheet->scopes.adopted_sources_signature, tier[i], tier_revisions[i]);
    }
    /* Which elements adopted rules reach follows the adoption lists: a
       root that began or stopped adopting a held sheet restyles its own
       subtree; a sheet gaining or losing document scope, everything. */
    const lxb_dom_node_t *rescoped[DOCUMENT_ADOPTION_ROOT_LIMIT];
    size_t rescoped_count = 0;
    bool rescoped_everything = false;
    if (!stylesheet_set_rescoped_adopted_scopes(
            sheet, &session->page.document,
            previous_known ? previous_adopted : NULL, previous_count,
            removed, removed_count, rescoped,
            DOCUMENT_ADOPTION_ROOT_LIMIT, &rescoped_count,
            &rescoped_everything)) rescoped_everything = true;
    for (size_t k = 0; k < discovered_count; k++) {
        navigation_style_image_scope_add_source(image_scope, sheet,
                                                discovered[k]);
        navigation_style_image_scope_add_source(&layout_scope, sheet,
                                                discovered[k]);
    }
    navigation_drop_computed_styles(session, image_scope, rescoped,
                                    rescoped_count, rescoped_everything);
    if (session->page.layout_reuse != NULL) {
        /* The notes above kept every computed style: drop those the
           changed rules can reach. The image pass still walks the whole
           document after a keyed step, on the styles kept. */
        layout_reuse_cache_drop_styles_within(
            session->page.layout_reuse,
            layout_scope.whole_document ? NULL : layout_scope.hosts,
            layout_scope.count);
        if (!layout_scope.whole_document)
            layout_reuse_cache_drop_styles_carrying(
                session->page.layout_reuse, keys, key_count);
        if (rescoped_everything) {
            layout_reuse_cache_reset(session->page.layout_reuse);
        } else {
            navigation_invalidate_rescoped_roots(session->page.layout_reuse,
                                                 rescoped, rescoped_count);
        }
    }
    session->page.compiled_stylesheet_cacheable = false;
    if (session->page.runtime != NULL) {
        script_runtime_set_stylesheet(session->page.runtime, sheet);
    }
    session->resource_fingerprint = fingerprint;
    navigation_note_committed_fingerprint(session);
    /* A link completes with a load or error event after this relayout. */
    if (links) session->page.stylesheet_events_swept = false;
    /* New rules can give existing elements an image or reveal one, as the
       rebuild's image pass would find; new @font-face rules need loading. */
    *images_affected = discovery;
    if (session->page.loaded && context_changed && session->web_fonts_enabled
        && document_url != NULL
        && !navigation_load_web_fonts(session, document_url))
        session->performance.mutation_style_append_fallbacks++;
    session->performance.mutation_style_appends++;
    (void) stylesheet_document_resources_compress_bodies(
        &session->page.stylesheet_resources);
    return true;
}

/* An append that failed part way (the fallback counter moved) has taken
   sources out of the adopted tier, or put some in, while the scope table
   still numbers the tier as before: each root would be answered with its
   neighbour's rules, and a shadow-only sheet could reach the document. The
   relayout rebuilds the sheet, but a script read in this turn resolves
   against it first. So the table is computed again for the sources the
   sheet holds now, and every style resolved under the old numbering is
   dropped. */
static void navigation_style_append_restore_scopes(NavigationSession *session)
{
    Stylesheet *sheet = &session->page.stylesheet;
    (void) stylesheet_set_adopted_scopes(sheet, &session->page.document,
                                         NULL, 0, NULL, NULL);
    navigation_drop_computed_styles(session, NULL, NULL, 0, true);
    if (session->page.layout_reuse != NULL)
        layout_reuse_cache_reset(session->page.layout_reuse);
    if (session->page.runtime != NULL)
        script_runtime_set_stylesheet(session->page.runtime, sheet);
}

bool navigation_try_append_style_sources(
    NavigationSession *session, const ScriptMutationJournal *mutations,
    bool images_rebuilt, bool *images_unaccounted, bool *images_affected,
    NavigationStyleImageScope *image_scope, bool for_read)
{
    size_t fallbacks = session == NULL ? 0
        : session->performance.mutation_style_append_fallbacks;
    if (navigation_append_style_sources_in_place(
            session, mutations, images_rebuilt, images_unaccounted,
            images_affected, image_scope, for_read)) return true;
    if (session != NULL
        && session->performance.mutation_style_append_fallbacks != fallbacks)
        navigation_style_append_restore_scopes(session);
    return false;
}

bool navigation_commit_try_append_style_sources(
    NavigationSession *session, const ScriptMutationJournal *mutations)
{
    if (session == NULL || mutations == NULL
        || session->page.stylesheet.user_css_changes_context) return false;
    bool images_affected = false;
    NavigationStyleImageScope scope = {.whole_document = true};
    return navigation_try_append_style_sources(
        session, mutations, true, NULL, &images_affected, &scope, false);
}

_Static_assert(NAVIGATION_READ_SHEET_HOST_LIMIT
                   == NAVIGATION_STYLE_IMAGE_HOST_LIMIT,
               "a read-time scope holds what an append's scope holds");

/* Adds `hosts` (or the whole document) to the scope an image pass walks. */
void navigation_style_image_scope_merge(
    NavigationStyleImageScope *scope, bool whole_document,
    lxb_dom_node_t *const *hosts, size_t host_count)
{
    if (scope->whole_document) return;
    if (whole_document) {
        scope->whole_document = true;
        return;
    }
    for (size_t h = 0; h < host_count; h++) {
        bool known = false;
        for (size_t at = 0; !known && at < scope->count; at++)
            known = scope->hosts[at] == hosts[h];
        if (known) continue;
        if (scope->count == NAVIGATION_STYLE_IMAGE_HOST_LIMIT) {
            scope->whole_document = true;
            return;
        }
        scope->hosts[scope->count++] = hosts[h];
    }
}

/* The sheet-settle callback (script_runtime_set_sheet_settle_callback): a
   script read in the turn that changed a sheet installs the change the way
   the relayout would, by the in-place append, so the read resolves against
   it. The relayout then finds the sheet settled (the runtime clears the
   journal's stylesheet cause) and runs the image pass the append asked for
   (read_sheet_settle). Refused (a change only a rebuild can apply, a
   <link>), the read answers from the installed cascade as before and the
   relayout applies the change. An append that failed part way leaves the
   sheet for the relayout's rebuild. */
bool navigation_settle_read_sheets(void *opaque)
{
    NavigationSession *session = opaque;
    if (session == NULL || !session->page.loaded
        || session->page.runtime == NULL || session->style_rebuild_required)
        return false;
    const ScriptMutationJournal *journal =
        script_runtime_pending_journal(session->page.runtime);
    if (script_mutations_trust(journal) != SCRIPT_MUTATIONS_COMPLETE
        || !journal->stylesheet_rebuild_required
        || !journal->resource_rebuild_required) return false;
    size_t fallbacks = session->performance.mutation_style_append_fallbacks;
    bool images = false;
    NavigationStyleImageScope scope = {.whole_document = true};
    /* Detached-image jobs borrow this cascade, as at relayout: requeue them
       before the append changes it. */
    script_runtime_pause_image_preloads(session->page.runtime);
    for (size_t i = 0; i < session->page.frame_count; i++)
        script_runtime_pause_image_preloads(session->page.frames[i].runtime);
    if (!navigation_try_append_style_sources(session, journal,
            journal->image_rebuild_required, NULL, &images, &scope, true)) {
        if (session->performance.mutation_style_append_fallbacks != fallbacks)
            session->style_rebuild_required = true;
        return false;
    }
    NavigationPage *page = &session->page;
    if (images) {
        NavigationStyleImageScope owed = {
            .whole_document = !page->read_sheet_settle.images
                ? false : page->read_sheet_settle.whole_document,
            .count = 0
        };
        if (page->read_sheet_settle.images && !owed.whole_document)
            navigation_style_image_scope_merge(&owed, false,
                page->read_sheet_settle.hosts,
                page->read_sheet_settle.host_count);
        navigation_style_image_scope_merge(&owed, scope.whole_document,
                                           scope.hosts, scope.count);
        page->read_sheet_settle.images = true;
        page->read_sheet_settle.whole_document = owed.whole_document;
        page->read_sheet_settle.host_count =
            owed.whole_document ? 0 : (uint8_t) owed.count;
        if (!owed.whole_document)
            memcpy(page->read_sheet_settle.hosts, owed.hosts,
                   owed.count * sizeof(owed.hosts[0]));
    }
    page->read_sheet_settle.pending = true;
    session->performance.mutation_style_read_appends++;
    return true;
}

bool navigation_rescope_unchanged_sources(NavigationSession *session)
{
    Stylesheet *sheet = &session->page.stylesheet;
    const ExternalStylesheetStats *external = &session->page.external_stylesheets;
    if (sheet->style_sources_bounded_out || sheet->scopes.adopted_scopes_failed
        || external->skipped_pressure != 0 || external->skipped_limit != 0
        || external->failed != 0 || external->truncated != 0
        || external->deadline_cancelled != 0) return false;
    if (!navigation_style_sources_held(session)) return false;
    lxb_dom_node_t *sources[DOCUMENT_ADOPTED_TIER_LIMIT];
    uint32_t revisions[DOCUMENT_ADOPTED_TIER_LIMIT];
    size_t count = document_adopted_sheets_active(&session->page.document,
        sources, revisions, DOCUMENT_ADOPTED_TIER_LIMIT);
    if (count == SIZE_MAX || count != sheet->scopes.adopted_source_count) return false;
    uint64_t signature = 0;
    for (size_t i = 0; i < count; i++)
        signature = document_adopted_tier_hash(signature, sources[i], revisions[i]);
    if (signature != sheet->scopes.adopted_sources_signature) return false;
    bool global = false;
    const lxb_dom_node_t *changed[DOCUMENT_ADOPTION_ROOT_LIMIT];
    size_t changed_count = 0;
    if (!stylesheet_set_adopted_scopes(sheet, &session->page.document,
            changed, DOCUMENT_ADOPTION_ROOT_LIMIT, &changed_count, &global)) {
        navigation_drop_computed_styles(session, NULL, NULL, 0, true);
        return false;
    }
    navigation_drop_computed_styles(session, NULL, changed, changed_count,
                                    global);
    if (global) {
        layout_reuse_cache_reset(session->page.layout_reuse);
    } else {
        navigation_invalidate_rescoped_roots(session->page.layout_reuse,
                                             changed, changed_count);
    }
    return true;
}

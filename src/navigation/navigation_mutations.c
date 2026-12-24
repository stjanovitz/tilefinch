/* The script mutation journal before relayout: classification,
   incremental style sources (style_sources.inc), layout reuse
   (layout_reuse.inc) and geometry read proofs (geometry_proof.inc).
   Part of the navigation owner
   (src/navigation/navigation_internal.h). */

#include "navigation/navigation_internal.h"
#include "navigation/navigation_probes.h"

/* Classifies a script mutation journal before relayout: transient,
   semantic-only and paint-only focus changes, plus node retirement binding. */

bool navigation_selector_mentions_attribute(
    const Stylesheet *sheet, const char *attribute)
{
    if (sheet == NULL || attribute == NULL || attribute[0] == '\0') {
        return true;
    }
    size_t attribute_length = strlen(attribute);
    /* The renderer journal truncates names. An exact-match negative for
       such a prefix cannot justify skipping selector/generated-text work. */
    if (attribute_length >= SCRIPT_MUTATION_ATTRIBUTE_LIMIT - 1u)
        return true;
    size_t selector_count = sheet->count + sheet->custom_rule_count;
    for (size_t i = 0; i < selector_count; i++) {
        const char *selector = i < sheet->count
            ? sheet->rules[i].selector
            : sheet->custom_rules[i - sheet->count].selector;
        size_t length = selector == NULL ? 0 : strlen(selector);
        for (size_t at = 0; selector != NULL && at < length; at++) {
            if (selector[at] != '[') continue;
            size_t name = at + 1u;
            while (name < length
                   && isspace((unsigned char) selector[name])) name++;
            /* Namespace-qualified and escaped attribute names are rare and
               not worth approximating here. They remain conservative while
               ordinary unrelated [data-*] selectors no longer invalidate
               every ARIA-only mutation on a large page. */
            if (name < length && (selector[name] == '\\'
                                  || (selector[name] == '*'
                                      && name + 1u < length
                                      && selector[name + 1u] == '|'))) {
                return true;
            }
            size_t end = name;
            while (end < length) {
                unsigned char value = (unsigned char) selector[end];
                if (!(isalnum(value) || value == '-' || value == '_')) break;
                end++;
            }
            if (end < length && selector[end] == '|'
                && (end + 1u >= length || selector[end + 1u] != '=')) {
                return true;
            }
            if (end - name == attribute_length
                && strncasecmp(selector + name, attribute,
                               attribute_length) == 0) return true;
        }
    }
    /* Includes plain attr(), mixed generated expressions and deferred
       var()-dependent declarations, using the sheet's cached summary. */
    return stylesheet_declarations_read_attribute(
        sheet, attribute, attribute_length);
}

static bool navigation_node_connected(const lxb_dom_node_t *node);

/* `relational`: some head-script write may move a :has() answer; when the
   bridge's probe proved none can, the sheet's :has() anchors need not be
   checked against the head and <html>. `changed`, when connected under the
   head, limits that check to the :has() arguments that can see it. */
bool navigation_head_scripts_are_nonvisual(const NavigationPage *page,
                                                  bool relational,
                                                  lxb_dom_node_t *changed)
{
    if (page == NULL || page->document.html == NULL) return false;
    lxb_dom_node_t *head = document_head_node(&page->document);
    if (head == NULL || head->parent == NULL
        || head->parent->local_name != LXB_TAG_HTML) return false;
    lxb_dom_node_t *previous = head->prev;
    for (unsigned i = 0; previous != NULL && i < 64;
         i++, previous = previous->prev) {
        if (previous->type == LXB_DOM_NODE_TYPE_ELEMENT) return false;
    }
    if (previous != NULL) return false;
    const Stylesheet *sheet = &page->stylesheet;
    /* The sheet caches only lexical dependencies, never live DOM matches.
       Only head/html can observe this hidden subtree from outside it. */
    if (relational && stylesheet_head_scripts_affect_ancestors(
            sheet, head, changed != NULL && changed->parent == head
                         && navigation_node_connected(changed)
                         ? changed : NULL))
        return false;
    ComputedStyle root = style_for_node(sheet, head->parent, NULL);
    ComputedStyle style = style_for_node(sheet, head, &root);
    return style.display == DISPLAY_NONE;
}

/* The stylesheet's recorded sources are compared by address during style
   append; one that is freed could be mistaken for a later element at its
   address. A plain <style> leaves a NULL in its place, by which the next
   append takes its rules out (navigation_append_style_sources_in_place);
   for any other the sheet stops vouching for every source. Until the next
   rebuild its adopted rules apply by document scope alone, and the next
   relayout rebuilds (navigation_relayout_body). */
static void navigation_retire_style_sources(Stylesheet *sheet,
                                            const lxb_dom_node_t *root)
{
    if (sheet->style_sources_bounded_out) return;
    for (size_t i = 0; i < sheet->style_source_count; i++) {
        size_t depth = 0;
        for (const lxb_dom_node_t *at = sheet->style_source_nodes[i];
             at != NULL; at = at->parent) {
            if (at == root || ++depth > 4096) {
                if (at == root && stylesheet_style_source_removable(
                        sheet, sheet->style_source_nodes[i])) {
                    sheet->style_source_nodes[i] = NULL;
                    break;
                }
                sheet->style_sources_bounded_out = true;
                return;
            }
        }
    }
}

static void navigation_retire_subtree(void *opaque,
                                      const lxb_dom_node_t *root)
{
    NavigationSession *session = opaque;
    if (session == NULL) return;
    navigation_retire_style_sources(&session->page.stylesheet, root);
    /* The read-time scope may name a host inside: walk the whole document. */
    if (session->page.read_sheet_settle.host_count != 0) {
        session->page.read_sheet_settle.whole_document = true;
        session->page.read_sheet_settle.host_count = 0;
    }
    if (session->page.layout_reuse == NULL) return;
    layout_reuse_proof_retiring(session->page.layout_reuse, true);
    layout_reuse_cache_retire_subtree(session->page.layout_reuse, root);
    layout_reuse_proof_retiring(session->page.layout_reuse, false);
}

/* A runtime reports every subtree it frees from before its first script can
   run, cache or no cache: whatever is retained later or adopted from the
   preview must not hold a node freed earlier, and a free is seen by nothing
   else unless a journal record happens to name a node inside it. Idempotent;
   also marks a cache created since (navigation_prepare_layout_reuse). */
void navigation_bind_node_retirement(NavigationSession *session)
{
    if (session == NULL || session->page.runtime == NULL) return;
    script_runtime_set_node_retirement_callback(
        session->page.runtime, navigation_retire_subtree, session);
    layout_reuse_cache_enable_node_retirement(session->page.layout_reuse);
}

/* The parser's realm frees nodes the preview's layout cache holds, and that
   cache and sheet become the page's at commit, which rebinds the realm to
   navigation_retire_subtree. */
static void navigation_stream_retire_subtree(void *opaque,
                                             const lxb_dom_node_t *root)
{
    NavigationDocumentStream *stream = opaque;
    navigation_retire_style_sources(&stream->blocking_stylesheet, root);
    layout_reuse_cache_retire_subtree(stream->preview_layout_reuse, root);
}

void navigation_stream_bind_node_retirement(
    NavigationDocumentStream *stream)
{
    script_runtime_set_node_retirement_callback(
        stream->runtime, navigation_stream_retire_subtree, stream);
}

bool navigation_mutation_is_transient(
    const ScriptMutationJournal *mutations, size_t index)
{
    /* Only content the turn inserted can be transient. Asked per record,
       so the plain test. */
    if ((mutations->effects & SCRIPT_MUTATION_EFFECT_INSERTED) == 0)
        return false;
    const ScriptMutationRecord *record = &mutations->records[index];
    if (record->node == NULL) return false; /* retired/unknown, stay conservative */
    if ((record->kind == SCRIPT_MUTATION_CHILD_LIST
         || record->kind == SCRIPT_MUTATION_HEAD_SCRIPT)
        && !record->inserted_from_detached) return false;
    if (record->kind != SCRIPT_MUTATION_CHILD_LIST
        && record->kind != SCRIPT_MUTATION_HEAD_SCRIPT
        && record->kind != SCRIPT_MUTATION_ATTRIBUTE
        && record->kind != SCRIPT_MUTATION_INLINE_STYLE
        && record->kind != SCRIPT_MUTATION_TEXT
        && record->kind != SCRIPT_MUTATION_INNER_HTML) return false;
    const lxb_dom_node_t *ancestors[64];
    size_t depth = 0;
    for (const lxb_dom_node_t *at = record->node; at != NULL; at = at->parent) {
        if (at->type == LXB_DOM_NODE_TYPE_DOCUMENT || depth == 64) return false;
        ancestors[depth++] = at;
    }
    /* Every accepted record is inside a now-detached root whose *earlier*
       first child mutation inserted detached content. Connected-node moves
       and pre-existing removals remain observable changes even if their final
       parent happens to be a transient probe. No allocation or DOM rewrite. */
    for (size_t i = 0; i <= index; i++) {
        const ScriptMutationRecord *first = &mutations->records[i];
        if (!first->inserted_from_detached) continue;
        for (size_t ancestor = 0; ancestor < depth; ancestor++) {
            if (ancestors[ancestor] == first->node) {
                SCRIPT_MUTATION_FACT_ACTED(mutations, first,
                                           SCRIPT_MUTATION_EFFECT_INSERTED,
                                           "transient");
                return true;
            }
        }
    }
    return false;
}

static bool navigation_attribute_is_non_presentational(const char *name)
{
    if (name == NULL || name[0] == '\0') return false;
    if (strncmp(name, "aria-", 5u) == 0) return true;
    return strcmp(name, "nonce") == 0
        || strcmp(name, "loading") == 0
        || strcmp(name, "decoding") == 0
        || strcmp(name, "fetchpriority") == 0
        || strcmp(name, "referrerpolicy") == 0
        || strcmp(name, "crossorigin") == 0
        || strcmp(name, "integrity") == 0;
}

bool navigation_mutations_are_semantic_only(
    const NavigationSession *session, const ScriptMutationJournal *mutations)
{
    /* The relayout plan has excluded pending rebuilds and incomplete journals. */
    bool head_checked = false;
    for (size_t i = 0; i < mutations->count; i++) {
        const ScriptMutationRecord *record = &mutations->records[i];
        if (navigation_mutation_is_transient(mutations, i)) continue;
        if ((record->effects & SCRIPT_MUTATION_EFFECT_CLASS) != 0
            && record->node != NULL && node_name_is(record->node, "img")
            && !record->relational && !record->reuse_seen
            && script_mutations_exact(mutations,
                                      SCRIPT_MUTATIONS_OWE_RESOURCE_AUDIT)
            && !session->page.visual_image_publication_pending
            && !session->page.read_sheet_settle.pending
            && stylesheet_unused_class_marker(&session->page.stylesheet,
                   script_mutation_record_tokens(mutations, record),
                   record->changed_token_count)) continue;
        if (record->kind == SCRIPT_MUTATION_HEAD_SCRIPT) {
            /* A relational record is checked for its own node. */
            if ((!head_checked || record->relational)
                && !navigation_head_scripts_are_nonvisual(
                       &session->page, record->relational, record->node))
                return false;
            head_checked = true;
            continue;
        }
        if (record->kind != SCRIPT_MUTATION_ATTRIBUTE
            || !navigation_attribute_is_non_presentational(record->attribute)
            || navigation_selector_mentions_attribute(
                   &session->page.stylesheet, record->attribute)
            || stylesheet_declarations_read_attribute(
                   &session->page.stylesheet, record->attribute,
                   strlen(record->attribute))) {
            return false;
        }
    }
    return true;
}

/* Only within one move. Both chains see the same DOM and the same actual
   focus state; the two-state probes restore their overrides before return.
   Never share a result from inside such a probe. */
typedef struct {
    lxb_dom_node_t *node;
    ComputedStyle style;
    bool ready;
} NavigationFocusPrefix;

static bool navigation_focus_parent_style(
    const Stylesheet *sheet, lxb_dom_node_t *node, ComputedStyle *parent,
    bool *has_parent, NavigationFocusPrefix *prefix)
{
    if (sheet == NULL || node == NULL || parent == NULL
        || has_parent == NULL) return false;
    lxb_dom_node_t *ancestors[64];
    size_t count = 0;
    for (lxb_dom_node_t *at = node->parent; at != NULL; at = at->parent) {
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (count == sizeof(ancestors) / sizeof(ancestors[0])) return false;
        ancestors[count++] = at;
    }
    *has_parent = false;
    if (prefix != NULL && prefix->ready) {
        /* Still enforce the original depth limit on the full chain. */
        while (count && ancestors[count - 1] != prefix->node) count--;
        if (!count) return false;
        count--;
        *parent = prefix->style;
        *has_parent = true;
    }
    while (count != 0) {
        *parent = style_for_node(
            sheet, ancestors[--count], *has_parent ? parent : NULL);
        /* Retained colour writes must not undo ancestor compositing. A
           pure translation (the translate(-50%, -50%) centring idiom) is
           baked into every descendant command and box by layout, so it
           composites nothing and focus paint stays exact under it. */
        bool translation_only = parent->transform_scale_q14 == 16384
            && parent->individual_rotate_quadrants == 0
            && !parent->transform_mirrored
            && !parent->has_perspective;
        if (parent->opacity != 255
            || (parent->has_transform && !translation_only)
            || parent->has_filter)
            return false;
        if (prefix != NULL && ancestors[count] == prefix->node) {
            prefix->style = *parent;
            prefix->ready = true;
        }
        *has_parent = true;
    }
    return true;
}

typedef struct {
    lxb_dom_node_t *node;
    ComputedStyle normal;
    ComputedStyle focused;
    StyleFocusChange change;
    StyleFocusPseudoTranslation translation;
    StyleFocusColorTexts texts;  /* COLOR_PAINT_ONLY */
    LayoutFocusColorRuns runs;   /* the dry run's owned text commands */
    bool focused_now;
    bool paint;
} NavigationFocusPaintCandidate;

static bool navigation_focus_paint_candidate(
    NavigationSession *session, NavigationFocusPaintCandidate *candidate,
    bool dry_run, int *left, int *top, int *right, int *bottom)
{
    const StyleFocusPseudoTranslation *t = &candidate->translation;
    bool translated = t->dx[0] || t->dx[1] || t->dy[0] || t->dy[1];
    bool valid = false;
    for (unsigned pass = 0; pass < 4; pass++) {
        int l, u, r, b;
        if (pass == 3) {
            if (candidate->change != STYLE_FOCUS_CHANGE_COLOR_PAINT_ONLY) continue;
            if (!layout_apply_focus_color_paint(&session->page.layout,
                    candidate->node,
                    candidate->focused_now ? &candidate->focused : &candidate->normal,
                    candidate->focused_now ? &candidate->normal : &candidate->focused,
                    &candidate->texts, &candidate->runs, dry_run,
                    &l, &u, &r, &b)) return false;
        } else if (pass == 0) {
            if (!translated) continue;
            if (!layout_apply_focus_pseudo_translation(&session->page.layout,
                    candidate->node, t, candidate->focused_now, dry_run,
                    &l, &u, &r, &b)) return false;
        } else if (pass == 1) {
            if (candidate->change != STYLE_FOCUS_CHANGE_BORDER_PAINT_ONLY
                && candidate->change != STYLE_FOCUS_CHANGE_INSET_PAINT_ONLY
                && candidate->change != STYLE_FOCUS_CHANGE_OUTSET_PAINT_ONLY) continue;
            if (!layout_apply_focus_border_paint(&session->page.layout,
                    &session->page.stylesheet, candidate->node,
                    candidate->focused_now ? &candidate->focused : &candidate->normal,
                    candidate->change, dry_run, &l, &u, &r, &b)) return false;
        } else {
            if (!t->visibility_changed) continue;
            if (!layout_apply_focus_pseudo_visibility(&session->page.layout,
                    candidate->node, t, candidate->focused_now, dry_run,
                    &l, &u, &r, &b)) return false;
        }
        if (!valid) { *left=l; *top=u; *right=r; *bottom=b; valid=true; }
        else {
            if (l < *left) *left = l;
            if (u < *top) *top = u;
            if (r > *right) *right = r;
            if (b > *bottom) *bottom = b;
        }
    }
    return valid;
}

/* Geometry reads need not rebuild paint. Even where a retained ring cannot
   be patched safely in z order, a local border/shadow/outline colour change
   leaves boxes and scrollable overflow intact. The publication path still
   sees the entire journal and performs its authoritative paint update. */
bool navigation_focus_geometry_unchanged(
    NavigationSession *session, const ScriptMutationJournal *mutations)
{
    /* Unadmitted optional images have not changed the installed geometry.
       A pending publication or a journaled image change still blocks reuse. */
    if (session == NULL || !session->page.loaded || session->style_rebuild_required
        || session->page.visual_image_publication_pending
        || navigation_layout_provisional(session)
        || mutations == NULL || mutations->count == 0
        || mutations->count > NAVIGATION_FOCUS_PAINT_CANDIDATE_LIMIT
        || !script_mutations_exact(mutations, SCRIPT_MUTATIONS_OWE_FOR_LAYOUT))
        return false;
    if (stylesheet_selectors_reference_attribute_prefix(
            &session->page.stylesheet, "data-tilefinch-focus",
            sizeof("data-tilefinch-focus") - 1u)) return false;
    /* Reject mixed author work before running any two-state style proof. */
    SCRIPT_MUTATION_FACTS_WITHIN(mutations,
                                 SCRIPT_MUTATION_EFFECT_FOCUS_MARKER,
                                 "focus-geometry");
    for (size_t i = 0; i < mutations->count; i++) {
        const ScriptMutationRecord *record = &mutations->records[i];
        if ((record->effects & SCRIPT_MUTATION_EFFECT_FOCUS_MARKER) == 0
            || record->node == NULL) return false;
    }
    ComputedStyle parent = {0};
    lxb_dom_node_t *parent_of = NULL;
    bool has_parent = false;
    for (size_t i = 0; i < mutations->count; i++) {
        const ScriptMutationRecord *record = &mutations->records[i];
        if (parent_of == NULL || parent_of != record->node->parent) {
            parent_of = record->node->parent;
            if (!navigation_focus_parent_style(&session->page.stylesheet,
                    record->node, &parent, &has_parent, NULL)) return false;
        }
        ComputedStyle normal, focused;
        StyleFocusPseudoTranslation translation;
        StyleFocusChange change = style_focus_pseudo_change_classify(
            &session->page.stylesheet, record->node,
            has_parent ? &parent : NULL, &normal, &focused, &translation,
            NULL, NULL);
        if (change == STYLE_FOCUS_CHANGE_UNSAFE
            || change == STYLE_FOCUS_CHANGE_PSEUDO_TRANSLATION_ONLY
            || style_focus_pseudo_changes(&translation)) return false;
    }
    return true;
}

bool navigation_mutations_are_paint_only_focus(
    NavigationSession *session, const ScriptMutationJournal *mutations,
    bool *border_paint, bool *local)
{
    if (border_paint != NULL) *border_paint = false;
    if (mutations->count > NAVIGATION_FOCUS_PAINT_CANDIDATE_LIMIT) return false;
    NavigationFocusPaintCandidate candidates[
        NAVIGATION_FOCUS_PAINT_CANDIDATE_LIMIT] = {0};
    lxb_dom_node_t *focused_node = NULL;
    const ComputedStyle *focused_style = NULL;
    bool has_border_paint = false;
    bool paired = mutations->count == 2 && mutations->records[0].focus_edge
        && mutations->records[1].focus_edge
        && mutations->records[0].node != NULL
        && mutations->records[1].node != NULL
        && (document_attribute(mutations->records[0].node,
                               "data-tilefinch-focus", NULL) != NULL)
            != (document_attribute(mutations->records[1].node,
                                   "data-tilefinch-focus", NULL) != NULL);
    NavigationFocusPrefix prefix;
    prefix.ready = false;
    prefix.node = paired && mutations->records[0].node->parent
                               != mutations->records[1].node->parent
        ? document_common_ancestor(mutations->records[0].node->parent,
                                   mutations->records[1].node->parent)
        : NULL;
    /* The blurred and the focused control are usually siblings in one
       menu: resolve their shared ancestor chain once. */
    const lxb_dom_node_t *parent_of = NULL;
    ComputedStyle parent = {0};
    bool has_parent = false;
    SCRIPT_MUTATION_FACTS_WITHIN(mutations,
                                 SCRIPT_MUTATION_EFFECT_FOCUS_MARKER,
                                 "focus-paint");
    for (size_t i = 0; i < mutations->count; i++) {
        const ScriptMutationRecord *record = &mutations->records[i];
        if ((record->effects & SCRIPT_MUTATION_EFFECT_FOCUS_MARKER) == 0
            || record->node == NULL) return false;
        bool parent_known = parent_of != NULL
            && parent_of == record->node->parent;
        if (!parent_known) parent_of = record->node->parent;
        if (!parent_known
             && !navigation_focus_parent_style(
                    &session->page.stylesheet, record->node,
                    &parent, &has_parent, &prefix)) return false;
        /* The pseudo-aware proof includes the ordinary paint proof. Do not
           repeat its two marker toggles, style queries and dependency scans
           after a non-pseudo refusal (geometry, inherited state, z-order). */
        /* Keep the established single-node lane for independent changes,
           including the path that can also recolour inherited text. Use
           the paired proof only if a single node cannot explain the move. */
        candidates[i].change = style_focus_pseudo_change_classify(
                &session->page.stylesheet, record->node,
                has_parent ? &parent : NULL, &candidates[i].normal,
                &candidates[i].focused, &candidates[i].translation,
                &local[i], NULL);
        if (paired && candidates[i].change == STYLE_FOCUS_CHANGE_UNSAFE
            && !local[i]) {
            candidates[i].change = style_focus_pseudo_change_classify(
                &session->page.stylesheet, record->node,
                has_parent ? &parent : NULL, &candidates[i].normal,
                &candidates[i].focused, &candidates[i].translation,
                NULL, mutations->records[1u - i].node);
            if (candidates[i].change == STYLE_FOCUS_CHANGE_COLOR_PAINT_ONLY)
                return false;
        }
        if (candidates[i].change == STYLE_FOCUS_CHANGE_UNSAFE) return false;
        if (candidates[i].change == STYLE_FOCUS_CHANGE_COLOR_PAINT_ONLY
            && !style_focus_color_texts(&session->page.stylesheet,
                   record->node, &candidates[i].normal,
                   &candidates[i].focused, &candidates[i].texts))
            return false;
        candidates[i].node = record->node;
        size_t focus_length = 0;
        candidates[i].focused_now = document_attribute(
            record->node, "data-tilefinch-focus", &focus_length) != NULL;
        candidates[i].paint = candidates[i].change != STYLE_FOCUS_CHANGE_OUTLINE_ONLY
            || style_focus_pseudo_changes(&candidates[i].translation);
        if (candidates[i].paint) {
            int left, top, right, bottom;
            if (!navigation_focus_paint_candidate(session, &candidates[i], true,
                    &left, &top, &right, &bottom)) return false;
            /* A colour-only image link can have no painted text at all.
               Keep inherited-style invalidation, but don't dirty its tiles. */
            const NavigationFocusPaintCandidate *c = &candidates[i];
            if (c->runs.complete && c->runs.count == 0
                && c->normal.background == c->focused.background
                && c->normal.background_alpha == c->focused.background_alpha
                && !style_focus_pseudo_changes(&c->translation))
                candidates[i].paint = false;
            else
                has_border_paint = true;
        }
        if (candidates[i].focused_now) {
            focused_node = record->node;
            focused_style = &candidates[i].focused;
        }
    }
    if (has_border_paint) {
        /* A pseudo translation moves text, which the colour apply would
           not see if it reused its dry run's runs: rescan then. */
        bool moves_text = false;
        for (size_t i = 0; i < mutations->count; i++) {
            const StyleFocusPseudoTranslation *t = &candidates[i].translation;
            moves_text = moves_text || (candidates[i].paint
                && (t->dx[0] || t->dx[1] || t->dy[0] || t->dy[1]));
        }
        for (size_t i = 0; moves_text && i < mutations->count; i++)
            candidates[i].runs.complete = false;
        bool damage_valid = false;
        int damage_left = 0, damage_top = 0, damage_right = 0, damage_bottom = 0;
        for (size_t i = 0; i < mutations->count; i++) {
            if (!candidates[i].paint) continue;
            int left = 0, top = 0, right = 0, bottom = 0;
            bool applied = navigation_focus_paint_candidate(session, &candidates[i], false,
                &left, &top, &right, &bottom);
            if (!applied) return false;
            if (!damage_valid) {
                damage_left = left;
                damage_top = top;
                damage_right = right;
                damage_bottom = bottom;
                damage_valid = true;
            } else {
                if (left < damage_left) damage_left = left;
                if (top < damage_top) damage_top = top;
                if (right > damage_right) damage_right = right;
                if (bottom > damage_bottom) damage_bottom = bottom;
            }
        }
        if (!damage_valid) return false;
        session->focus_paint_damage_valid = true;
        session->focus_paint_damage_left = damage_left;
        session->focus_paint_damage_top = damage_top;
        session->focus_paint_damage_right = damage_right;
        session->focus_paint_damage_bottom = damage_bottom;
        session->focus_paint_generation++;
        if (border_paint != NULL) *border_paint = true;
    }
    /* The retained styles and match lists of every element on either end
       of the move were resolved in the other state; a later relayout must
       not reuse them. An outline-only element's style is kept focus-neutral
       but its match lists are not. A recoloured element's descendants
       inherit the colour. */
    for (size_t i = 0; i < mutations->count; i++) {
        if (candidates[i].change == STYLE_FOCUS_CHANGE_COLOR_PAINT_ONLY)
            layout_reuse_cache_invalidate_local_focus(
                session->page.layout_reuse, candidates[i].node);
        else
            layout_reuse_cache_forget_focus_state(
                session->page.layout_reuse, candidates[i].node);
    }
    if (focused_style == NULL) return true;
    unsigned width = computed_style_outline_width(focused_style);
    unsigned line_style = computed_style_outline_style(focused_style);
    if (width <= UINT8_MAX && line_style <= UINT8_MAX) {
        bool current_color =
            (focused_style->outline_state & STYLE_OUTLINE_CURRENT_COLOR) != 0;
        session->focus_outline_cache_node = focused_node;
        session->focus_outline_cache_stylesheet_generation =
            session->page.stylesheet.build_generation;
        session->focus_outline_cache_relayout_generation =
            session->incremental_relayouts;
        session->focus_outline_cache_color =
            current_color ? focused_style->color : focused_style->outline_color;
        session->focus_outline_cache_offset =
            computed_style_outline_offset(focused_style);
        session->focus_outline_cache_alpha =
            current_color
              ? focused_style->color_alpha : focused_style->outline_alpha;
        session->focus_outline_cache_width = (uint8_t) width;
        session->focus_outline_cache_style = (uint8_t) line_style;
        /* Absence is a proved result too. Otherwise the controller repeats
           both marker states and their dependency scans merely to learn
           again that this control has no authored outline. */
        session->focus_outline_cache_valid = true;
    }
    return true;
}

#include "navigation/style_sources.inc"

#include "navigation/layout_reuse.inc"

#include "navigation/geometry_proof.inc"

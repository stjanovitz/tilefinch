#include "browser_engine_internal.h"

static void browser_engine_embed_hop_navigation(
    BrowserEngine *engine, const ControllerAction *action);
static void browser_engine_embed_hop_departure(BrowserEngine *engine,
                                               bool leaving);

/* A chain that lands on a site adapter's address is dropped at that
   response's headers so the native page can
   open instead. It did not fail: its counts stand, without the failure the
   transport read into the drop. */
static void browser_engine_handoff_chain(FetchChainFacts *chain)
{
    chain->failure = FETCH_CHAIN_FAILURE_NONE;
    chain->limit = FETCH_CHAIN_LIMIT_NONE;
    chain->failed_hop = 0u;
    chain->failed_host[0] = '\0';
}

/* What a failed load ran into, for the frontend's headline
   (browser_engine_navigation_failure_code) and the diagnostic event, from
   typed facts rather than the engine sentence, which stays in last_error
   for the Diagnostic QR. In order: the transport's timeout, the document
   over its byte limit, an allocation the budget refused during the load,
   no response at all; otherwise `fallback`. A redirect chain a transport
   rule ended (FETCH_CHAIN_FAILURE_RULE) is not a network failure even
   when no response is left to show: Wi-Fi is fine and Retry cannot help. */
static TilefinchDiagnosticCode browser_engine_failure_code(
    const BrowserEngine *engine, size_t load_budget_failures,
    TilefinchDiagnosticCode fallback)
{
    const NavigationSession *navigation = &engine->navigation;
    if (navigation->last_transport_timed_out)
        return TILEFINCH_DIAGNOSTIC_TIMEOUT;
    if (navigation->last_response_limit_exceeded)
        return TILEFINCH_DIAGNOSTIC_LIMIT_REACHED;
    /* Before "no response": a load that could not reserve its transport
       buffers never got one either. */
    if (load_budget_failures != 0)
        return TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED;
    if (navigation->last_http_status == 0 && !navigation->last_response_started
        && navigation->last_chain.failure != FETCH_CHAIN_FAILURE_RULE
        && fallback == TILEFINCH_DIAGNOSTIC_NETWORK_FAILED)
        return TILEFINCH_DIAGNOSTIC_NETWORK_FAILED;
    return fallback == TILEFINCH_DIAGNOSTIC_NETWORK_FAILED
        ? TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED : fallback;
}

/* History and focus restore: per-entry focus identity and form-control
   state, same-document history actions, autofocus, and the initial view of
   a committed navigation. */

static void browser_engine_navigation_restore_history(
    BrowserEngine *engine, BrowserEngineNavigationWork *work)
{
    if (engine && work && work->history_move)
        navigation_restore_history_index(&engine->navigation, work->previous_history_index);
}

lxb_dom_node_t *browser_engine_semantic_focus(
    const BrowserEngine *engine, int kind, size_t ordinal, size_t *raw_index)
{
    if (raw_index != NULL) *raw_index = SIZE_MAX;
    const LayoutDocument *layout = &engine->navigation.page.layout;
    if (kind == CONTROLLER_FOCUS_CONTROL) {
        if (raw_index != NULL) *raw_index = ordinal;
        return ordinal < layout->control_count
            ? layout->controls[ordinal].node : NULL;
    }
    if (kind != CONTROLLER_FOCUS_LINK || layout->link_count == 0) return NULL;
    size_t i = 0;
    while (ordinal != 0 && ++i < layout->link_count) {
        if (layout->links[i].node != layout->links[i - 1u].node) ordinal--;
    }
    if (ordinal != 0) return NULL;
    if (raw_index != NULL) *raw_index = i;
    return layout->links[i].node;
}

static size_t browser_engine_focus_ordinal(const BrowserEngine *engine)
{
    int kind = engine->controller.focus_kind;
    const LayoutDocument *layout = &engine->navigation.page.layout;
    size_t raw = engine->controller.focus_index;
    if (kind != CONTROLLER_FOCUS_LINK || raw >= layout->link_count) return raw;
    size_t ordinal = 0;
    for (size_t i = 1; i <= raw; i++) {
        if (layout->links[i].node != layout->links[i - 1u].node) ordinal++;
    }
    return ordinal;
}

uint64_t browser_engine_focus_identity(
    const NavigationSession *navigation, int kind, size_t raw_index)
{
    const LayoutDocument *layout = &navigation->page.layout;
    lxb_dom_node_t *node = kind == CONTROLLER_FOCUS_LINK && raw_index < layout->link_count
        ? layout->links[raw_index].node
        : kind == CONTROLLER_FOCUS_CONTROL && raw_index < layout->control_count
            ? layout->controls[raw_index].node : NULL;
    if (node == NULL) return 0;
    size_t length = 0;
    const char *value = document_attribute(node, "id", &length);
    char resolved[NAVIGATION_URL_LIMIT];
    unsigned discriminator = 1;
    const char *href = NULL;
    if (kind == CONTROLLER_FOCUS_LINK
        && (length == 0 || value == NULL || navigation->page.basic_presentation)) {
        /* Hydration can change the spelling without changing the link. */
        href = layout->links[raw_index].url;
        const char *base = navigation->page.resource_base_url[0]
            ? navigation->page.resource_base_url : navigation->page.document_url;
        if (href != NULL && fetch_resolve_url(base, href, resolved, sizeof(resolved)))
            href = resolved;
    }
    if (value == NULL || length == 0) {
        discriminator = kind == CONTROLLER_FOCUS_LINK ? 2 : 3;
        if (kind == CONTROLLER_FOCUS_LINK) {
            value = href;
            length = value == NULL ? 0 : strnlen(value, NAVIGATION_URL_LIMIT);
        } else value = document_attribute(node, "name", &length);
    }
    if (value == NULL || length == 0 || length >= NAVIGATION_URL_LIMIT) return 0;
    uint64_t hash = UINT64_C(14695981039346656037) ^ discriminator;
    for (size_t i = 0; i < length; i++)
        hash = (hash ^ (unsigned char) value[i]) * UINT64_C(1099511628211);
    if (discriminator == 1 && href != NULL) {
        /* A list can reuse a card's ID for a different story. It is not
           safe to arm that link just because the slot's ID is unchanged. */
        length = strnlen(href, NAVIGATION_URL_LIMIT);
        if (length == NAVIGATION_URL_LIMIT) return 0;
        hash *= UINT64_C(1099511628211);
        for (size_t i = 0; i < length; i++)
            hash = (hash ^ (unsigned char) href[i]) * UINT64_C(1099511628211);
    }
    return hash ? hash : 1;
}

static lxb_dom_node_t *browser_engine_match_history_focus(
    const BrowserEngine *engine, int kind, size_t ordinal, uint64_t identity)
{
    const LayoutDocument *layout = &engine->navigation.page.layout;
    if (identity != 0) {
        size_t raw_index;
        lxb_dom_node_t *usual = browser_engine_semantic_focus(engine, kind, ordinal, &raw_index);
        if (browser_engine_focus_identity(&engine->navigation, kind, raw_index) == identity) return usual;
        size_t count = kind == CONTROLLER_FOCUS_LINK ? layout->link_count
            : kind == CONTROLLER_FOCUS_CONTROL ? layout->control_count : 0;
        lxb_dom_node_t *found = NULL, *previous = NULL;
        size_t position = 0, best_distance = SIZE_MAX;
        for (size_t i = 0; i < count; i++) {
            lxb_dom_node_t *node = kind == CONTROLLER_FOCUS_LINK
                ? layout->links[i].node : layout->controls[i].node;
            if (node == previous) continue;
            previous = node;
            if (browser_engine_focus_identity(&engine->navigation, kind, i) == identity) {
                size_t distance = position > ordinal ? position - ordinal : ordinal - position;
                if (distance < best_distance) { found = node; best_distance = distance; }
                /* Later ordinals cannot be closer once a matching item at
                   or beyond the saved ordinal has been examined. */
                if (position >= ordinal) break;
            }
            position++;
        }
        if (found != NULL) return found;
    }
    return NULL;
}

static lxb_dom_node_t *browser_engine_history_focus(
    const BrowserEngine *engine, int kind, size_t ordinal, uint64_t identity)
{
    lxb_dom_node_t *matched = browser_engine_match_history_focus(engine, kind, ordinal, identity);
    if (matched != NULL || engine->navigation.page.basic_presentation)
        return matched;
    return browser_engine_semantic_focus(engine, kind, ordinal, NULL);
}

bool browser_engine_history_focus_visible(const BrowserEngine *engine, int top)
{
    int y = 0, height = 0;
    return controller_focused_rect(&engine->controller, NULL, &y, NULL, &height)
        && height > 0 && (int64_t)y + height > top
        && (int64_t)y < (int64_t)top + engine->navigation.viewport.css_height;
}

/* Copies the restorable view of a history entry, the one place its
   control records are clamped. */
static void browser_engine_history_view_from_entry(
    BrowserHistoryView *view, const NavigationEntry *entry)
{
    view->state = navigation_owner_view(entry->view, entry->view_detached,
                                        entry->detached_scroll_y);
    view->control_count = entry->control_count;
    if (view->control_count > NAVIGATION_HISTORY_CONTROL_LIMIT)
        view->control_count = NAVIGATION_HISTORY_CONTROL_LIMIT;
    memcpy(view->controls, entry->controls,
           view->control_count * sizeof(*view->controls));
}

void browser_engine_set_basic_history_style(
    BrowserEngine *engine, BrowserBasicHistoryStyle apply, void *opaque)
{
    if (engine == NULL) return;
    engine->basic_history_style = apply;
    engine->basic_history_style_opaque = apply == NULL ? NULL : opaque;
}

static bool browser_engine_restore_default_basic_style(
    BrowserEngine *engine, const char *url)
{
    const BrowserReadingStyle style = {
        .mode = BROWSER_READING_BASIC, .url = url, .font_percent = 100u
    };
    return browser_engine_set_reading_style(engine, &style, true);
}

/* Focus can reveal a target or run author code. Resolve scroll last.
   A live traversal requires focus delivery; a reload is best effort. */
static bool browser_engine_restore_position(
    BrowserEngine *engine, const PageViewState *view, bool live)
{
    lxb_dom_node_t *focus = browser_engine_history_focus(
        engine, view->focus_kind, view->focus_index, view->focus_identity);
    bool focused = focus && controller_focus_node(&engine->controller, focus);
    if (!browser_engine_input_ready(engine) || (live && focus && !focused)) return false;
    if (focused && view->basic_focus_visible
        && engine->navigation.page.basic_presentation
        && !browser_engine_history_focus_visible(engine, view->scroll_y)) {
        /* The page reordered or reflowed the same target out of the saved
           viewport. Keep its reveal, but never move the reader merely
           because their original focus was already off screen. */
        return true;
    }
    /* A native result can move out of the saved viewport in a fresh search
       response. Keep the controller's reveal in that case; the old scroll
       still wins for unchanged ordering and for ordinarily restored pages. */
    if (focused && view->focus_kind == CONTROLLER_FOCUS_LINK
        && engine->navigation.page.runtime == NULL
        && provider_search(engine->navigation.page.document_url)
        && browser_engine_focus_ordinal(engine) != view->focus_index) {
        size_t length = 0;
        focus = controller_focused_node(&engine->controller);
        const char *id = focus ? document_attribute(focus, "id", &length) : NULL;
        int y = 0, height = 0;
        int scroll = view->scroll_y;
        if (id != NULL && length > sizeof("yt-result-") - 1u
            && !memcmp(id, "yt-result-", sizeof("yt-result-") - 1u)
            && controller_focused_rect(&engine->controller, NULL, &y, NULL, &height)
            && ((int64_t)y + height <= scroll
                || (int64_t)y >= (int64_t)scroll + engine->navigation.viewport.css_height))
            return true;
    }
    /* Focus notifications may relayout or reveal. History owns the exact
       viewport, so apply its saved position after those side effects. */
    int scroll = view->scroll_y;
    /* A provisional raw tree can still grow to cover a saved position. */
    if (view->basic_view || !engine->navigation.page.layout_provisional) {
        int maximum = viewport_max_scroll_css(&engine->navigation.viewport,
            engine->navigation.page.layout.height);
        if (scroll > maximum) scroll = maximum;
    }
    return navigation_set_scroll(&engine->navigation, scroll);
}

/* Raw controls were restored before commit. Basic controls must wait
   for the projection; never replay them onto the underlying page. */
static bool browser_engine_apply_saved_view(
    BrowserEngine *engine, const PageViewState *view,
    const NavigationHistoryControl *controls, size_t count)
{
    if (view->basic_view) {
        /* On refused extraction keep the valid raw page; never apply the
           extracted tree's ordinal or draft to its different controls. */
        if (!browser_engine_prepare_basic_view(engine, NULL)) return true;
        const char *url = engine->navigation.page.document_url;
        if (!(engine->basic_history_style != NULL
              ? engine->basic_history_style(engine, url, engine->basic_history_style_opaque)
              : browser_engine_restore_default_basic_style(engine, url))
            || !browser_engine_activate_basic_view(engine)) return true;
        /* A disclosure or selection restore may rebuild Basic layout. The
           controller and cache must observe that before resolving focus. */
        bool ok = count == 0
            || browser_engine_restore_controls(&engine->navigation,
                controls, count);
        if (!engine->navigation.page.loaded) {
            browser_engine_reset_shell(engine);
            return false;
        }
        (void) controller_rebind_focus(&engine->controller);
        if (!browser_engine_apply_layout_damage(engine) || !ok) return true;
    }
    return browser_engine_restore_position(engine, view, false);
}

static bool browser_engine_navigation_restore_view(
    BrowserEngine *engine, const BrowserEngineNavigationWork *work)
{
    if (engine == NULL || work == NULL || !work->history_move) return false;
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    if (!navigation_urls_share_document(navigation_entry_view_url(entry),
            engine->navigation.page.document_url)) return true;
    const BrowserHistoryView *saved = &work->restore;
    return browser_engine_apply_saved_view(engine, &saved->state,
                                          saved->controls, saved->control_count);
}

static bool browser_engine_live_text_draft(const BrowserEngine *engine);

static NavigationEntry *browser_engine_owned_history_entry(BrowserEngine *engine)
{
    NavigationEntry *entry = engine != NULL
        && engine->navigation.history_count != 0
        && engine->navigation.history_index < engine->navigation.history_count
        ? &engine->navigation.history[engine->navigation.history_index]
        : NULL;
    if (entry == NULL
        || !navigation_entry_is_same_document(&engine->navigation, entry)
        || !navigation_urls_share_document(
               navigation_entry_effective_url(entry), engine->navigation.page.document_url)) {
        /* The same URL is not proof that the live document owns this entry.
           A revalidated redirect can own a draft at its effective URL. */
        return NULL;
    }
    if (entry->view_detached) {
        /* Do not sacrifice an old owner's reading position, Basic view
           or form to an incidental focus move on a landing page. */
        bool saved = entry->basic_view || entry->feed_view || entry->control_count != 0
            || entry->detached_scroll_y != 0 || entry->focus_kind != CONTROLLER_FOCUS_NONE;
        if (saved && !engine->navigation.page.basic_presentation
            && !browser_engine_live_text_draft(engine)) return NULL;
        navigation_claim_detached_view(&engine->navigation, entry);
    }
    return entry;
}

static bool browser_engine_reload_owns_current_entry(BrowserEngine *engine, const char *url)
{
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    /* Reload may use the selected entry's requested address (PSP) or the
       active document address. Only the live owner may replace that entry. */
    return navigation_entry_is_same_document(&engine->navigation, entry)
        && (navigation_urls_share_document(url, entry->url)
            || navigation_urls_share_document(url, engine->navigation.page.document_url));
}

/* What the page is told about how it was reached. A replacement of the same
   address, by script or by a refresh, is an ordinary navigation. */
static ScriptVisitKind browser_engine_visit_kind(
    const BrowserEngine *engine, bool history_move, bool rebind_reload)
{
    return history_move ? SCRIPT_VISIT_TRAVERSE
        : rebind_reload && !engine->navigation.intent.replace_history
            ? SCRIPT_VISIT_RELOAD : SCRIPT_VISIT_NAVIGATE;
}

static void browser_engine_capture_focus(const BrowserEngine *engine, PageViewState *view)
{
    view->focus_kind = (int) engine->controller.focus_kind;
    view->focus_index = browser_engine_focus_ordinal(engine);
    view->focus_identity = browser_engine_focus_identity(
        &engine->navigation, view->focus_kind, engine->controller.focus_index);
    view->basic_focus_visible = engine->navigation.page.basic_presentation
        && browser_engine_history_focus_visible(engine, view->scroll_y);
}

void browser_engine_store_current_focus(BrowserEngine *engine)
{
    NavigationEntry *entry = browser_engine_owned_history_entry(engine);
    if (entry) browser_engine_capture_focus(engine, &entry->view);
}

lxb_dom_node_t *browser_engine_history_walk_next(
    lxb_dom_node_t *root, lxb_dom_node_t *node)
{
    if (node->first_child != NULL) return node->first_child;
    while (node != NULL && node != root) {
        if (node->next != NULL) return node->next;
        node = node->parent;
    }
    return NULL;
}

bool browser_engine_history_sensitive_control(lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *type = node == NULL ? NULL : document_attribute(node, "type", &length);
    return type != NULL
        && ((length == 8u && strncasecmp(type, "password", 8u) == 0)
            || (length == 4u && strncasecmp(type, "file", 4u) == 0));
}

static bool browser_engine_live_text_draft(const BrowserEngine *engine)
{
    const LayoutDocument *layout = &engine->navigation.page.layout;
    for (size_t i = 0; i < layout->control_count; i++)
        if (document_control_user_draft(layout->controls[i].node)) return true;
    return false;
}

uint64_t browser_engine_history_hash_attribute(
    uint64_t identity, lxb_dom_node_t *node, const char *attribute)
{
    size_t length = 0;
    const char *value = document_attribute(node, attribute, &length);
    if (length >= NAVIGATION_URL_LIMIT) return 0;
    for (size_t i = 0; value != NULL && i < length; i++)
        identity = (identity ^ (unsigned char) value[i]) * UINT64_C(1099511628211);
    identity *= UINT64_C(1099511628211);
    return identity ? identity : 1u;
}

static uint64_t browser_engine_history_control_identity(
    const NavigationSession *nav, size_t index)
{
    lxb_dom_node_t *node = nav->page.layout.controls[index].node;
    if (node == NULL || browser_engine_history_sensitive_control(node)) return 0;
    uint64_t identity = browser_engine_focus_identity(nav, CONTROLLER_FOCUS_CONTROL, index);
    if (identity == 0) return 0;
    identity = (identity ^ node->local_name) * UINT64_C(1099511628211);
    if (document_node_is_tag(node, LXB_TAG_SELECT)
        && document_attribute(node, "multiple", NULL)) {
        uint64_t order = controller_select_history_order(node);
        if (!order) return 0;
        identity = (identity ^ order) * UINT64_C(1099511628211);
    }
    static const char *const attributes[] = { "type", "name", "form", "formaction" };
    for (size_t at = 0; identity != 0 && at < sizeof(attributes) / sizeof(*attributes); at++)
        identity = browser_engine_history_hash_attribute(identity, node, attributes[at]);
    if (identity == 0) return 0;
    lxb_dom_node_t *form = controller_control_form_owner(node);
    if (form == NULL) return identity;
    identity ^= UINT64_C(0x731a3d0a4d0e04b1);
    static const char *const form_attributes[] = { "id", "name", "action", "method" };
    for (size_t at = 0; identity != 0 && at < sizeof(form_attributes) / sizeof(*form_attributes); at++)
        identity = browser_engine_history_hash_attribute(identity, form, form_attributes[at]);
    if (identity == 0) return 0;
    /* A relative action is only the same action under the same document base. */
    size_t n = strnlen(nav->page.resource_base_url, sizeof(nav->page.resource_base_url));
    for (size_t i = 0; i < n && nav->page.resource_base_url[i] != '#'; i++)
        identity = (identity ^ (unsigned char) nav->page.resource_base_url[i]) * UINT64_C(1099511628211);
    return identity ? identity : 1u;
}

static size_t browser_engine_history_unique_control(
    const NavigationSession *navigation, uint64_t identity, const uint64_t *keys)
{
    if (identity == 0) return SIZE_MAX;
    size_t matched = SIZE_MAX;
    size_t count = navigation->page.layout.control_count;
    for (size_t i = 0; i < count; i++) {
        if ((keys ? keys[i] : browser_engine_history_control_identity(navigation, i)) != identity)
            continue;
        if (matched != SIZE_MAX) return SIZE_MAX;
        matched = i;
    }
    return matched;
}

/* Departures take one ownership decision for focus and drafts. Ordinary
   focus moves above never need a form walk. */
static bool browser_engine_capture_page_view(BrowserEngine *engine)
{
    NavigationEntry *entry = browser_engine_owned_history_entry(engine);
    if (entry == NULL)
        return engine == NULL || !browser_engine_live_text_draft(engine);
    browser_engine_capture_focus(engine, &entry->view);
    entry->basic_view = engine->navigation.page.basic_presentation;
    entry->feed_view = engine->navigation.page.document.feed_view;
    entry->feed_start = engine->navigation.page.feed_start;
    entry->control_count = 0u;
    /* Disclosure visibility determines all subsequent control ordinals, so
       it is recorded first: one record whose bits are the open states by
       disclosure ordinal, leaving the other slots for values. A document
       with more disclosures than the bits hold saves no values, which
       could otherwise be assigned to the wrong controls. */
    lxb_dom_node_t *root = lxb_dom_interface_node(engine->navigation.page.document.html);
    lxb_dom_node_t *node = root;
    NavigationHistoryControl *disclosures = NULL;
    unsigned ordinal = 0u;
    for (unsigned visited = 0u; node != NULL && visited < BROWSER_ENGINE_DOM_WALK_LIMIT;
         visited++, node = browser_engine_history_walk_next(root, node)) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT || node->local_name != LXB_TAG_DETAILS) continue;
        if (disclosures == NULL) {
            disclosures = &entry->controls[entry->control_count++];
            memset(disclosures, 0, sizeof(*disclosures));
            disclosures->value_length = NAVIGATION_HISTORY_CONTROL_DISCLOSURES;
        }
        if (ordinal >= 8u * sizeof(disclosures->value)) {
            disclosures->control_index = (uint16_t) ordinal;
            break;
        }
        if (lxb_dom_element_has_attribute(lxb_dom_interface_element(node),
                (const lxb_char_t *) "open", 4u))
            disclosures->value[ordinal / 8u] |= (char) (1u << (ordinal % 8u));
        ordinal++;
    }
    if (disclosures != NULL) disclosures->control_index = (uint16_t) ordinal;
    const LayoutDocument *layout = &engine->navigation.page.layout;
    bool complete = true;
    uint64_t *keys = NULL;
    bool prepared = false;
    /* The user's drafts and selections take slots first, values only a page
       script set get what is left. Restore matches by identity, so the
       record order does not matter. */
    for (unsigned pass = 0u; pass < 2u; pass++)
    for (size_t index = 0; index < layout->control_count; index++) {
        lxb_dom_node_t *node = layout->controls[index].node;
        if (node == NULL || browser_engine_history_sensitive_control(node)) continue;
        size_t value_length = 0u;
        char selected[128];
        uint64_t choice = controller_select_history_choice(node);
        size_t option_count = choice || entry->basic_view ? 0u
            : controller_select_history_edited(node, selected, sizeof(selected));
        bool choice_changed = choice != 0 || option_count != 0;
        bool text_changed = document_control_value_changed(node);
        if (!text_changed && !choice_changed) continue;
        bool draft = document_control_user_draft(node);
        if ((draft || choice_changed) == (pass != 0u)) continue;
        const char *value = document_control_value(node, &value_length);
        if (choice != 0) {
            value = (const char *) &choice;
            value_length = sizeof(choice);
        } else if (option_count != 0) {
            value = selected;
            value_length = option_count;
        }
        /* Share expensive DOM/owner hashes across all saved values. No
           scratch for untouched forms; refusal keeps the exact slow path. */
        if (!prepared && layout->control_count > 8 && layout->control_count <= 1024) {
            prepared = true;
            keys = budget_malloc_category(ENGINE_MEMORY(engine), BUDGET_CATEGORY_NAVIGATION,
                                          layout->control_count * sizeof(*keys));
            if (keys) for (size_t i = 0; i < layout->control_count; i++)
                keys[i] = browser_engine_history_control_identity(&engine->navigation, i);
        }
        uint64_t identity = keys ? keys[index]
            : browser_engine_history_control_identity(&engine->navigation, index);
        if (value == NULL || (!option_count && value_length >= 128u)
            || index > UINT16_MAX || entry->control_count == NAVIGATION_HISTORY_CONTROL_LIMIT
            || browser_engine_history_unique_control(&engine->navigation, identity, keys) != index) {
            /* A value only a page script set is not the user's to lose. */
            complete &= !draft;
            continue;
        }
        NavigationHistoryControl *saved =
            &entry->controls[entry->control_count++];
        saved->identity = identity;
        saved->control_index = (uint16_t) index;
        saved->value_length = choice != 0 ? NAVIGATION_HISTORY_CONTROL_CHOICE
            : (uint16_t) value_length | (option_count ? NAVIGATION_HISTORY_CONTROL_OPTIONS
                                      : draft ? NAVIGATION_HISTORY_CONTROL_USER : 0u);
        if (value_length != 0u)
            memcpy(saved->value, value, value_length);
        if (value_length < sizeof(saved->value)) saved->value[value_length] = '\0';
    }
    budget_free(ENGINE_MEMORY(engine), keys);
    return complete;
}

bool browser_engine_restore_controls(
    NavigationSession *navigation,
    const NavigationHistoryControl *controls, size_t count)
{
    if (navigation == NULL || controls == NULL) return false;
    bool selected = false;
    if (count > NAVIGATION_HISTORY_CONTROL_LIMIT)
        count = NAVIGATION_HISTORY_CONTROL_LIMIT;
    bool disclosed = false;
    lxb_dom_node_t *root = lxb_dom_interface_node(navigation->page.document.html);
    lxb_dom_node_t *node = root;
    unsigned ordinal = 0u;
    const NavigationHistoryControl *disclosures = NULL;
    for (size_t at = 0; at < count; at++)
        if (controls[at].value_length == NAVIGATION_HISTORY_CONTROL_DISCLOSURES) disclosures = &controls[at];
    unsigned recorded = disclosures == NULL ? 0u : disclosures->control_index;
    if (recorded > 8u * sizeof(disclosures->value))
        recorded = 8u * sizeof(disclosures->value);
    for (unsigned visited = 0u; ordinal < recorded && node != NULL && visited < BROWSER_ENGINE_DOM_WALK_LIMIT;
         visited++, node = browser_engine_history_walk_next(root, node)) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT || node->local_name != LXB_TAG_DETAILS) continue;
        bool wanted = (((unsigned char) disclosures->value[ordinal / 8u]
                        >> (ordinal % 8u)) & 1u) != 0u;
        ordinal++;
        bool open = lxb_dom_element_has_attribute(lxb_dom_interface_element(node),
            (const lxb_char_t *) "open", 4u);
        if (open == wanted) continue;
        if (wanted) {
            if (lxb_dom_element_set_attribute(lxb_dom_interface_element(node),
                    (const lxb_char_t *) "open", 4u,
                    (const lxb_char_t *) "", 0u) == NULL) return false;
        } else if (lxb_dom_element_remove_attribute(lxb_dom_interface_element(node),
                (const lxb_char_t *) "open", 4u) != LXB_STATUS_OK) return false;
        disclosed = true;
    }
    if (disclosed) {
        layout_reuse_cache_reset(navigation->page.layout_reuse);
        if (!document_refresh(&navigation->page.document)
            || !navigation_relayout(navigation)) return false;
    }
    if (count == (disclosures ? 1u : 0u)) return true;
    size_t matches[NAVIGATION_HISTORY_CONTROL_LIMIT] = {0};
    for (size_t i = 0; i < navigation->page.layout.control_count; i++) {
        uint64_t key = browser_engine_history_control_identity(navigation, i);
        if (!key) continue;
        for (size_t at = 0; at < count; at++)
            if (controls[at].identity == key)
                matches[at] = matches[at] ? SIZE_MAX : i + 1u;
    }
    for (size_t at = 0; at < count; at++) {
        const NavigationHistoryControl *saved = &controls[at];
        if (saved->value_length == NAVIGATION_HISTORY_CONTROL_DISCLOSURES
            || !matches[at] || matches[at] == SIZE_MAX) continue;
        size_t matched = matches[at] - 1u;
        lxb_dom_node_t *node = navigation->page.layout.controls[matched].node;
        if (node != NULL && !browser_engine_history_sensitive_control(node)) {
            if (saved->value_length == NAVIGATION_HISTORY_CONTROL_CHOICE) {
                uint64_t choice;
                memcpy(&choice, saved->value, sizeof(choice));
                size_t restored = controller_select_restore_choice(node, choice);
                if (restored == SIZE_MAX) return false;
                selected |= restored != 0;
            } else if (saved->value_length & NAVIGATION_HISTORY_CONTROL_OPTIONS) {
                char state[128];
                memcpy(state, saved->value, sizeof(state));
                size_t restored = controller_select_history(node, state,
                    saved->value_length & NAVIGATION_HISTORY_CONTROL_LENGTH_MASK, true);
                if (restored == SIZE_MAX) return false;
                selected |= restored != 0;
            } else {
                size_t length = saved->value_length & ~NAVIGATION_HISTORY_CONTROL_USER;
                if ((node->local_name == LXB_TAG_INPUT
                     || node->local_name == LXB_TAG_TEXTAREA)
                    && length < sizeof(saved->value)
                    && !document_control_value_set(&navigation->page.document,
                           node, saved->value, length)) return false;
                /* A restored draft stays the user's, so leaving again records
                   or asks again; a value a page script set stays the page's. */
                if (saved->value_length & NAVIGATION_HISTORY_CONTROL_USER)
                    document_control_mark_user_edit(node);
            }
        }
    }
    /* Select labels are layout commands, unlike live editable text. Rebuild
       before candidate paint, never publish a label from the old selection. */
    if (!selected) return true;
    layout_reuse_cache_reset(navigation->page.layout_reuse);
    return document_refresh(&navigation->page.document)
        && navigation_relayout(navigation);
}

static bool browser_engine_settle_same_document_events(
    BrowserEngine *engine)
{
    if (engine != NULL
        && navigation_settle_same_document_events(&engine->navigation)) {
        return true;
    }
    /* A destructive author mutation whose replacement layout was refused
       retires the page graph. Drop tile/controller state immediately so no
       frontend call can observe its borrowed pointers after this boundary. */
    browser_engine_reset_shell(engine);
    return false;
}

bool browser_engine_commit_same_document_action(
    BrowserEngine *engine, const char *url)
{
    /* Finish earlier input before publishing the native history entry. */
    if (!browser_engine_finish_input(engine, true)) return false;
    if (!navigation_commit_same_document_url(&engine->navigation, url)) {
        return false;
    }
    /* hashchange has now observed the new URL, so native history is
       authoritative even if its bounded transactional relayout is refused.
       Settle successful mutations before resolving the fragment against the
       retained layout and before publishing paint damage. */
    if (!browser_engine_settle_same_document_events(engine)) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_RENDER,
            TILEFINCH_DIAGNOSTIC_RENDER_FAILED,
            "same-document-settle",
            "same-document event layout could not be settled");
    }
    if (!navigation_scroll_to_fragment(&engine->navigation, url)) return false;
    /* This entry is already authoritative. Retain its logical focus even if
       the following render-damage publication is refused. */
    browser_engine_store_current_focus(engine);
    if (!browser_engine_finish_input(engine, true)) return false;
    browser_engine_clear_error(engine);
    return true;
}

static void browser_engine_rollback_same_document_cursor(
    BrowserEngine *engine, int delta)
{
    /* Used only when restore preflight fails before popstate/hashchange is
       dispatched. Once page script observes a history move, issuing inverse
       callbacks cannot reconstruct its state (or pruned forward entries). */
    (void) navigation_move_history(&engine->navigation, -delta);
}

lxb_dom_node_t *browser_engine_attribute_owner(
    lxb_dom_node_t *node, const lxb_char_t *name, size_t name_length)
{
    /* Inline layout can associate a link region with the nested image/span
       that produced its box rather than with the authored anchor. Walk only
       the small inline ancestry needed to recover attributes on that anchor;
       never turn autofocus/provider inspection into a document traversal. */
    for (unsigned depth = 0; node != NULL && depth < 8u;
         depth++, node = node->parent) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && lxb_dom_element_has_attribute(
                lxb_dom_interface_element(node), name, name_length)) {
            return node;
        }
    }
    return NULL;
}

static lxb_dom_node_t *browser_engine_autofocus_target(
    const BrowserEngine *engine)
{
    if (engine == NULL) return NULL;
    const LayoutDocument *layout = &engine->navigation.page.layout;
    for (size_t at = 0; at < layout->link_count; at++) {
        lxb_dom_node_t *node = layout->links[at].node;
        lxb_dom_node_t *owner = browser_engine_attribute_owner(
            node, (const lxb_char_t *) "autofocus", 9u);
        if (owner != NULL) return owner;
    }
    for (size_t at = 0; at < layout->control_count; at++) {
        lxb_dom_node_t *node = layout->controls[at].node;
        lxb_dom_node_t *owner = browser_engine_attribute_owner(
            node, (const lxb_char_t *) "autofocus", 9u);
        if (owner != NULL) return owner;
    }
    return NULL;
}

bool browser_engine_apply_autofocus(BrowserEngine *engine)
{
    lxb_dom_node_t *target = browser_engine_autofocus_target(engine);
    if (target == NULL) return false;
    return controller_focus_node(&engine->controller, target);
}

static void browser_engine_apply_or_defer_autofocus(BrowserEngine *engine)
{
    lxb_dom_node_t *target = browser_engine_autofocus_target(engine);
    bool applied = target != NULL
        && controller_focus_node(&engine->controller, target);
    engine->autofocus_layout_at_commit = applied
        ? engine->navigation.incremental_relayouts : SIZE_MAX;
    /* The commit layout can precede the first bounded font/resource relayout.
       Keep one obligation through idle settling even when the initial target
       is not represented by a focus region yet. This is not standing work:
       the retry clears itself once the first settled layout has been
       inspected. */
    engine->autofocus_pending =
        engine->navigation.page.document.autofocus_attribute_present;
}

static void browser_engine_apply_initial_navigation_view(
    BrowserEngine *engine, bool allow_autofocus, bool reloaded)
{
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    int kept = reloaded && entry != NULL ? entry->scroll_y : 0;
    if (kept != 0) {
        /* A reload keeps the reader's place. The page's first focus may be
           somewhere else; showing it must not move them. Still mark any
           #fragment target so :target styling and <details> state match. */
        if (entry != NULL && strchr(entry->url, '#') != NULL
            && navigation_mark_fragment_target(&engine->navigation,
                                               entry->url)) {
            NavigationPage *page = &engine->navigation.page;
            (void) script_runtime_commit_same_document(
                page->runtime, entry->url, "", &page->script_result);
            if (!browser_engine_settle_same_document_events(engine)) return;
        }
        if (allow_autofocus) (void) browser_engine_apply_autofocus(engine);
        engine->autofocus_pending = false;
        const PageViewState view = {.scroll_y = kept};
        (void) browser_engine_restore_position(engine, &view, false);
        return;
    }
    if (entry != NULL && strchr(entry->url, '#') != NULL) {
        /* A cross-document fragment owns the initial viewport just as a
           same-document fragment does. Do not let deferred autofocus on a
           header control scroll it back to the top after resources settle.
           History restoration and explicit preview scrolling are handled
           by the caller and retain their existing precedence. */
        engine->autofocus_pending = false;
        if (navigation_mark_fragment_target(&engine->navigation, entry->url)) {
            NavigationPage *page = &engine->navigation.page;
            (void) script_runtime_commit_same_document(
                page->runtime, entry->url, "", &page->script_result);
            if (!browser_engine_settle_same_document_events(engine)) return;
            entry = navigation_current(&engine->navigation);
        }
        (void) navigation_scroll_to_fragment(&engine->navigation, entry->url);
    } else if (allow_autofocus) {
        browser_engine_apply_or_defer_autofocus(engine);
    }
}

bool browser_engine_retry_deferred_autofocus(
    BrowserEngine *engine, bool layout_still_settling)
{
    if (engine == NULL || !engine->autofocus_pending
        || browser_engine_navigation_pending(engine)) return false;
    lxb_dom_node_t *target = browser_engine_autofocus_target(engine);
    if (target == NULL) {
        if (!layout_still_settling)
            engine->autofocus_pending = false;
        return false;
    }
    /* A static page's initial focus already revealed this exact node.
       Manual input cancels this obligation; a resource relayout must still
       re-resolve and reveal it, even when its DOM identity did not change. */
    if (engine->navigation.page.runtime == NULL
        && engine->autofocus_layout_at_commit == engine->navigation.incremental_relayouts
        && controller_focused_node(&engine->controller) == target) {
        engine->autofocus_pending = false;
        return false;
    }
    if (!controller_focus_node(&engine->controller, target)) return false;
    engine->autofocus_pending = false;
    return true;
}

static void browser_engine_census_page_fonts(BrowserEngine *engine)
{
    if (engine == NULL || !engine->navigation.page.loaded) return;
    const char *document_url =
        navigation_active_document_url(&engine->navigation);
    if (document_url != NULL
        && site_adapter_handles_navigation("GET", document_url)
        && !site_adapter_navigation_requires_stable_typography(
               "GET", document_url)) {
        /* Provider entry surfaces intentionally stay on the baseline pair:
           the search control becomes usable immediately and no idle-time
           face arrival can visibly move it underneath the user. */
        return;
    }
    const LayoutDocument *layout = &engine->navigation.page.layout;
    FontSetFaceMask requested = 0;
    for (size_t at = 0; at < layout->count; at++) {
        const DrawCommand *command = &layout->commands[at];
        if (command->type != DRAW_TEXT) continue;
        FontFamily family = draw_command_font_family(command);
        /* A web family draws with its built-in fallback until (or unless)
           its own face loads, so census the fallback. */
        if (font_family_is_web(family))
            family = font_family_web_fallback(family);
        bool serif = family == FONT_SERIF
            || family == FONT_METRIC_SERIF;
        if (serif) requested |= FONT_SET_FACE_SERIF;
        if (draw_command_font_italic(command) && !serif)
            requested |= FONT_SET_FACE_SANS_ITALIC;
        /* Request only the bold face font_set_face_variant() selects for
           this family. The two sans bold faces are 77 KB (DejaVu Sans) and
           98 KB (TilefinchSans); a page styled only with Arial, or only
           with sans-serif, never draws the other one. */
        if (draw_uses_bold_face(command)) {
            requested |= serif ? FONT_SET_FACE_SERIF_BOLD
                : (family == FONT_METRIC_SANS || family == FONT_SYSTEM_SANS)
                    ? FONT_SET_FACE_METRIC_SANS_BOLD
                : FONT_SET_FACE_SANS_BOLD;
        }
    }
    engine->font_requested_faces |= requested;
}

static void browser_engine_copy_adapter_metrics(
    BrowserNavigationJobMetrics *metrics, const SiteAdapterLoadMetrics *adapter)
{
    metrics->completion_per_mille =
        adapter->completion_per_mille;
    metrics->load.pump_calls = adapter->network_pumps;
    metrics->load.quota_yields = adapter->quota_yields;
    metrics->load.body_bytes = adapter->body_bytes;
    metrics->load.body_callbacks = adapter->body_callbacks;
    metrics->load.peak_buffered_bytes =
        adapter->peak_buffered_bytes;
    metrics->load.total_pump_us = adapter->network_us;
    metrics->load.maximum_pump_us =
        adapter->maximum_pump_us;
    metrics->load.progress_units = adapter->progress_units;
    metrics->adapter_request_wall_us =
        adapter->request_wall_us;
    metrics->adapter_transport_total_us =
        adapter->transport_total_us;
    metrics->adapter_dns_us = adapter->dns_us;
    metrics->adapter_tcp_us = adapter->tcp_us;
    metrics->adapter_tls_us = adapter->tls_us;
    metrics->adapter_server_us = adapter->server_us;
    metrics->adapter_body_transfer_us =
        adapter->body_transfer_us;
    metrics->adapter_admission_collect_us =
        adapter->admission_collect_us;
    metrics->adapter_transport_samples =
        adapter->transport_samples;
    metrics->adapter_reused_connections =
        adapter->reused_connections;
    metrics->adapter_document_cache_hits =
        adapter->document_cache_hits;
    metrics->adapter_document_cache_stores =
        adapter->document_cache_stores;
    metrics->maximum_transform_slice_us =
        adapter->maximum_transform_slice_us;
    metrics->transform_slices =
        adapter->build_slices;
    metrics->transform_quota_overruns =
        adapter->transform_quota_overruns;
    metrics->maximum_transform_slice_bytes =
        adapter->maximum_transform_slice_bytes;
    if (adapter->maximum_irreducible_unit_us
            > metrics->maximum_irreducible_unit_us) {
        metrics->maximum_irreducible_unit_us =
            adapter->maximum_irreducible_unit_us;
    }
}

/* The load's own refusals so far: those of its finished steps and of the
   one now running. */
static size_t browser_engine_load_budget_failures(const BrowserEngine *engine)
{
    const BrowserEngineNavigationWork *work = &engine->navigation_work;
    return work->load_budget_failures
        + (ENGINE_MEMORY(engine)->failure_count - work->budget_failures_mark);
}

/* A load step ends: what it refused stays counted, and whatever the
   incumbent page refuses before the next step is not. */
static void browser_engine_note_load_step(BrowserEngine *engine)
{
    BrowserEngineNavigationWork *work = &engine->navigation_work;
    work->load_budget_failures = browser_engine_load_budget_failures(engine);
    work->budget_failures_mark = ENGINE_MEMORY(engine)->failure_count;
}

static BrowserNavigationJobStatus browser_engine_finish_navigation_work(
    BrowserEngine *engine, NavigationLoadStatus terminal)
{
    BrowserEngineNavigationWork *work = &engine->navigation_work;
    (void) navigation_load_metrics(work->load, &work->metrics.load);
    SiteAdapterLoadMetrics adapter = {0};
    bool adapter_metrics = false;
    if (work->adapter != NULL) {
        if (site_adapter_load_metrics(work->adapter, &adapter)) {
            browser_engine_copy_adapter_metrics(&work->metrics, &adapter);
            adapter_metrics = true;
        }
    }
    uint64_t finished_us =
        tilefinch_platform_monotonic_time_us();
    work->metrics.elapsed_us =
        finished_us >= work->started_us
            ? finished_us - work->started_us : 0;
    bool succeeded = terminal == NAVIGATION_LOAD_SUCCEEDED
        && engine->navigation.page.loaded;
    const char *download = navigation_load_download_filename(work->load);
    if (download != NULL) {
        snprintf(work->download_filename, sizeof(work->download_filename), "%s", download);
        terminal = NAVIGATION_LOAD_CANCELLED;
        snprintf(engine->navigation.last_error, sizeof(engine->navigation.last_error), "File download awaiting confirmation");
    } else if (navigation_load_no_content(work->load)) {
        terminal = NAVIGATION_LOAD_CANCELLED;
        snprintf(engine->navigation.last_error, sizeof(engine->navigation.last_error), "Response has no content; staying on this page");
    }
    const char *media_audio = navigation_load_media_audio_url(work->load);
    if (media_audio != NULL) {
        snprintf(work->media_audio_url, sizeof(work->media_audio_url),
                 "%s", media_audio);
        terminal = NAVIGATION_LOAD_CANCELLED;
        snprintf(engine->navigation.last_error,
                 sizeof(engine->navigation.last_error),
                 "Audio opened in the player");
    }
    if (work->hooks_installed) {
        (void) navigation_set_candidate_commit_hooks(
            &engine->navigation, NULL, NULL, NULL, NULL);
        work->hooks_installed = false;
    }
    if (engine->candidate_shell_prepared
        || engine->candidate_render.budget != NULL) {
        browser_engine_abort_candidate_shell(engine);
    }
    if (succeeded) {
        succeeded = browser_engine_bind_current_full_document(engine);
    } else if (engine->navigation.page.loaded
               && work->previous_backing_valid) {
        engine->backing = work->previous_backing;
        browser_engine_navigation_restore_history(engine, work);
    } else {
        document_backing_clear(&engine->backing);
    }
    bool had_provisional =
        engine->provisional_view != BROWSER_PREVIEW_VIEW_NONE;
    bool user_scrolled_preview = work->metrics.provisional_scrolls != 0;
    int provisional_scroll_y = had_provisional
        ? engine->provisional_scroll_y : work->metrics.provisional_scroll_y;
    /* The same candidate DOM is promoted. Resolve the preview's identity
       against its final layout: author code may have removed the node. */
    lxb_dom_node_t *provisional_focus =
        had_provisional ? engine->provisional_focus_node : NULL;
    bool provisional_deferred =
        provisional_focus != NULL
        && engine->provisional_activation
               == BROWSER_DEFERRED_ACTIVATION_WAITING;
    navigation_load_destroy(work->load);
    work->load = NULL;
    site_adapter_load_destroy(work->adapter);
    work->adapter = NULL;
    provider_on_finish(engine,
        succeeded ? BROWSER_NAVIGATION_JOB_SUCCEEDED
        : terminal == NAVIGATION_LOAD_CANCELLED
            ? BROWSER_NAVIGATION_JOB_CANCELLED
            : BROWSER_NAVIGATION_JOB_FAILED,
        adapter_metrics ? &adapter : NULL,
        work->handoff_chain_kept ? &work->handoff_chain : NULL, work->handoff_http_status);
    if (succeeded) {
        browser_engine_census_page_fonts(engine);
        (void) browser_engine_navigation_restore_view(engine, work);
        /* A refused control relayout can retire the just-loaded document. */
        succeeded = engine->navigation.page.loaded;
        if (succeeded && (work->history_move
            || (work->rebind_reload
                && work->previous_history_index == engine->navigation.history_index)))
            navigation_bind_history_document(&engine->navigation);
    }
    if (succeeded) {
        if (!work->history_move && !user_scrolled_preview)
            browser_engine_apply_initial_navigation_view(
                engine, provisional_focus == NULL, work->rebind_reload);
        if (user_scrolled_preview) {
            /* Zero is an explicit position too: the reader may have
               scrolled down and returned to the top before commit. */
            engine->autofocus_pending = false;
            (void) navigation_set_scroll(
                &engine->navigation, provisional_scroll_y);
            work->metrics.provisional_scroll_y =
                navigation_current(&engine->navigation) == NULL
                    ? 0
                    : navigation_current(
                          &engine->navigation)->scroll_y;
        }
        /* The committed page is the reader's screen from here on. */
        if (work->metrics.first_text_us == 0) {
            const NavigationEntry *entry =
                navigation_current(&engine->navigation);
            const LayoutDocument *page = &engine->navigation.page.layout;
            int top = entry == NULL ? 0 : entry->scroll_y;
            int screen = engine->navigation.viewport.css_height;
            unsigned shown = screen <= 0 ? 0u
                : browser_engine_band_content(
                      page, top,
                      top <= INT_MAX - screen ? top + screen : INT_MAX);
            uint64_t at_us = work->metrics.elapsed_us != 0
                ? work->metrics.elapsed_us : 1u;
            if (shown != 0 && work->metrics.first_content_us == 0)
                work->metrics.first_content_us = at_us;
            if ((shown & BROWSER_SCREEN_TEXT) != 0)
                work->metrics.first_text_us = at_us;
        }
        /* Focus chosen on the preview stays; an activation that waited
           for the page runs now (the frontend takes it). */
        if (provisional_focus != NULL
            && browser_engine_focus_node(engine, provisional_focus)
            && provisional_deferred
            && controller_focused_node(&engine->controller) == provisional_focus) {
            engine->deferred_activation_target = provisional_focus;
            engine->deferred_activation_page = engine->navigation.page.instance_id;
            engine->deferred_activation_focus_serial =
                engine->controller.focus_serial;
            engine->provisional_activation = BROWSER_DEFERRED_ACTIVATION_READY;
        }
        work->status = BROWSER_NAVIGATION_JOB_SUCCEEDED;
        work->metrics.status = work->status;
        work->metrics.completion_per_mille = 1000;
        browser_engine_clear_error(engine);
        (void) browser_engine_emit_diagnostic(
            engine, TILEFINCH_DIAGNOSTIC_INFO,
            TILEFINCH_SUBSYSTEM_ENGINE, TILEFINCH_DIAGNOSTIC_LIFECYCLE,
            "navigation-committed", "candidate load committed",
            engine->navigation.loads_committed,
            engine->navigation.page.document.node_count);
    } else if (terminal == NAVIGATION_LOAD_CANCELLED) {
        work->status = BROWSER_NAVIGATION_JOB_CANCELLED;
        work->metrics.status = work->status;
        snprintf(engine->last_error, sizeof(engine->last_error), "%.255s",
                 engine->navigation.last_error[0] == '\0'
                   ? "navigation cancelled"
                   : engine->navigation.last_error);
        (void) browser_engine_emit_diagnostic(
            engine, TILEFINCH_DIAGNOSTIC_INFO,
            TILEFINCH_SUBSYSTEM_ENGINE, TILEFINCH_DIAGNOSTIC_CANCELLED,
            "navigation-cancelled", engine->last_error, 0, 0);
    } else {
        const char *message = engine->navigation.last_error[0] != '\0'
            ? engine->navigation.last_error
            : (engine->last_error[0] != '\0'
               ? engine->last_error : "navigation failed");
        work->status = BROWSER_NAVIGATION_JOB_FAILED;
        work->metrics.status = work->status;
        work->failure_code = browser_engine_failure_code(
            engine, browser_engine_load_budget_failures(engine),
            work->failure_code);
        engine->last_navigation_failure_code = work->failure_code;
        (void) browser_engine_set_error_code(
            engine, work->failure_subsystem, work->failure_code,
            "navigation-failed", message);
    }
    if (!succeeded && had_provisional && engine->framebuffer != NULL) {
        (void) tilefinch_platform_present_rgb565(
            engine->framebuffer,
            (size_t) engine->config.device.framebuffer_width,
            (size_t) engine->config.device.framebuffer_height,
            (size_t) engine->config.device.framebuffer_width);
    }
    browser_engine_end_reading_hint(engine, work->metrics.elapsed_us);
    browser_engine_reset_provisional_viewport(engine);
    /* Keep the terminal receipt, not the active restore. The next action
       may be a synchronous local Back, with no new job to reset this slot. */
    work->history_move = false;
    work->restore.control_count = 0u;
    return work->status;
}

typedef enum {
    BROWSER_CAPTURE_VIEW,
    BROWSER_PROTECT_DRAFT,
    BROWSER_VIEW_CAPTURED,
    BROWSER_FEED_MORE
} BrowserDeparture;

static bool navigation_start_ready(BrowserEngine *engine, size_t maximum_bytes, long timeout_ms)
{
    if (browser_engine_navigation_pending(engine)) return false;
    if (engine && engine->state == BROWSER_ENGINE_ACTIVE
        && engine->navigation_ready && maximum_bytes && timeout_ms > 0) {
        engine->last_navigation_failure_code = TILEFINCH_DIAGNOSTIC_OK;
        return true;
    }
    if (engine) engine->last_navigation_failure_code = TILEFINCH_DIAGNOSTIC_INVALID_INPUT;
    return browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_ENGINE,
        TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "navigation-start",
        "browser navigation job cannot be started");
}

void browser_engine_confirmed_departure(BrowserEngine *engine, bool confirmed)
{
    engine->view_controller.confirmed_departure = confirmed;
}

static bool departure_confirmed(BrowserEngine *engine)
{
    return engine->view_controller.confirmed_departure || tilefinch_platform_confirm_draft_loss();
}

static bool navigation_draft_retained(BrowserEngine *engine)
{
    engine->last_navigation_failure_code = TILEFINCH_DIAGNOSTIC_CANCELLED;
    return browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_ENGINE,
        TILEFINCH_DIAGNOSTIC_CANCELLED, "navigation-draft", BROWSER_DRAFT_RETAINED_ERROR);
}

static bool browser_engine_begin_navigation_request(
    BrowserEngine *engine, const char *url, const char *method,
    const char *body, size_t body_length, const char *content_type,
    size_t maximum_bytes, long timeout_ms, bool record_history,
    bool signin_recovery, BrowserDeparture departure)
{
    if (!navigation_start_ready(engine, maximum_bytes, timeout_ms)) return false;
    if (url == NULL || method == NULL || !*url || strlen(url) >= NAVIGATION_URL_LIMIT) {
        engine->last_navigation_failure_code = TILEFINCH_DIAGNOSTIC_INVALID_INPUT;
        return browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "navigation-start",
            "browser navigation job cannot be started");
    }
    /* Reload replaces an incumbent that already owns the selected entry.
       Decide before the load changes document identity, and bind only on
       successful commit. An unrelated unrecorded load never inherits it. */
    bool rebind_reload = !record_history && strcmp(method, "GET") == 0
        && browser_engine_reload_owns_current_entry(engine, url);
    if (rebind_reload) navigation_note_reload(&engine->navigation);
    size_t reload_history_index = engine->navigation.history_index;
    if (departure != BROWSER_VIEW_CAPTURED
        && !browser_engine_capture_page_view(engine) && departure == BROWSER_PROTECT_DRAFT
        && !departure_confirmed(engine)) {
        browser_engine_embed_hop_departure(engine, false);
        return navigation_draft_retained(engine);
    }
    browser_engine_embed_hop_departure(engine, true);
    bool preserve_incumbent = browser_engine_live_text_draft(engine);
    provider_on_navigation_begin(engine, url, signin_recovery);
    provider_note_request(engine, url, method, body, body_length);
    (void) provider_cancel(engine);
    /* Only the navigation that was refused may fall back. */
    site_identity_clear_google_fallback();
    /* A deferred activation belongs to the page that committed it; one the
       frontend never took must not act on the next page. */
    browser_engine_discard_activation(engine);
    /* Native HOME can become interactive before any page font file is read.
       If the user outruns Wi-Fi association, finish the two-face baseline
       here before the candidate is allowed to measure text. */
    if (!browser_engine_ensure_baseline_fonts(engine)) {
        engine->last_navigation_failure_code =
            TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED;
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_RENDER,
            TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED, "font-baseline",
            "bounded baseline font loading failed");
    }
    /* Release incumbent-page transport lanes before the candidate scheduler
       tries to enqueue its authoritative document request. On PSP the six
       shared descriptors can otherwise all belong to thumbnails, fonts or
       script fetches from the page whose link was just activated. */
    (void) navigation_cancel_network_work(
        &engine->navigation, "superseded by a new navigation");
    navigation_retire_large_incumbent_realm(&engine->navigation);
    /* A candidate navigation keeps the incumbent page alive. End any gesture
       against that page before input is suppressed, so a release after a
       cancelled navigation cannot turn into a stale click. */
    if (engine->controller_ready
        && engine->controller.pointer_down_active) {
        size_t relayouts = engine->navigation.incremental_relayouts;
        bool ignored_activation = false;
        (void) controller_pointer_event(
            &engine->controller, CONTROLLER_POINTER_CANCEL, 0, 0,
            &ignored_activation);
        if (engine->render_ready
            && relayouts != engine->navigation.incremental_relayouts) {
            (void) browser_engine_apply_layout_damage(engine);
        }
    }
    controller_pointer_discard_click(&engine->controller);
    BrowserEngineNavigationWork *work = &engine->navigation_work;
    *work = (BrowserEngineNavigationWork) {
        .status = BROWSER_NAVIGATION_JOB_PENDING,
        .failure_subsystem = TILEFINCH_SUBSYSTEM_NETWORK,
        .failure_code = TILEFINCH_DIAGNOSTIC_NETWORK_FAILED,
        .budget_failures_mark = ENGINE_MEMORY(engine)->failure_count,
        .previous_history_index = reload_history_index,
        .previous_backing = engine->backing,
        .previous_backing_valid =
            document_backing_valid(&engine->backing),
        .started_us =
            tilefinch_platform_monotonic_time_us(),
        .requested_limit = maximum_bytes,
        .requested_timeout = timeout_ms,
        .record_history = record_history,
        .rebind_reload = rebind_reload
    };
    engine->last_navigation_failure_code = TILEFINCH_DIAGNOSTIC_OK;
    snprintf(work->url, sizeof(work->url), "%s", url);
    work->metrics.status = BROWSER_NAVIGATION_JOB_PENDING;
    if (engine->navigation.page.loaded)
        work->metrics.incumbent_pages_preserved = 1;
    engine->autofocus_pending = false;
    browser_engine_cancel_idle_work(engine);
    /* Stop speculative tile work but keep the incumbent's outstanding
       paint request in case the replacement is cancelled or fails. */
    if (engine->render_ready) tile_cache_cancel_frame_work(&engine->render);
    browser_engine_reset_provisional_viewport(engine);
    (void) browser_engine_emit_diagnostic(
        engine, TILEFINCH_DIAGNOSTIC_INFO,
        TILEFINCH_SUBSYSTEM_ENGINE, TILEFINCH_DIAGNOSTIC_LIFECYCLE,
        "navigation-start", "candidate load started",
        engine->navigation.loads_started + 1, 0);
    if (!navigation_set_candidate_commit_hooks(
            &engine->navigation, browser_engine_prepare_candidate_shell,
            browser_engine_abort_candidate_shell,
            browser_engine_commit_candidate_shell, engine)) {
        if (work->previous_backing_valid)
            engine->backing = work->previous_backing;
        work->status = BROWSER_NAVIGATION_JOB_FAILED;
        work->metrics.status = work->status;
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED, "candidate-shell-hook",
            "could not install the candidate render-shell transaction");
    }
    engine->navigation.candidate_hooks.restore = browser_engine_restore_candidate_controls;
    work->hooks_installed = true;
    engine->navigation.next_visit = browser_engine_visit_kind(
        engine, departure == BROWSER_VIEW_CAPTURED, rebind_reload);
    uint64_t generation = navigation_begin(&engine->navigation);
    work->generation = generation;
    uint64_t navigation_started_us =
        tilefinch_platform_monotonic_time_us();
    work->metrics.navigation_session_started_us =
        navigation_started_us >= work->started_us
            ? navigation_started_us - work->started_us : 0;
    if (site_adapter_handles_navigation(method, url)) {
        char error[256] = {0};
        SiteAdapterPreferences preferences = {
            .navigation_initiator = engine->navigation.page.loaded
                ? engine->navigation.page.document_url : NULL,
            .navigation_user_activated = engine->navigation.intent.user_activated
        };
        provider_preferences(engine, &preferences);
        work->adapter = site_adapter_load_begin(
            ENGINE_MEMORY(engine), ENGINE_SESSION(engine), method, url, &preferences,
            maximum_bytes, timeout_ms, error, sizeof(error));
        if (work->adapter == NULL) {
            snprintf(engine->navigation.last_error,
                     sizeof(engine->navigation.last_error), "%.255s",
                     error[0] == '\0'
                         ? "site adapter load allocation failed" : error);
            (void) browser_engine_finish_navigation_work(
                engine, NAVIGATION_LOAD_FAILED);
            return false;
        }
        work->provider_faces_pending = engine->config.fonts.enabled
            && site_adapter_navigation_requires_stable_typography(method, url);
        work->budget_failures_mark = ENGINE_MEMORY(engine)->failure_count;
        return true;
    }
    engine->navigation.replacement_preserve_incumbent = preserve_incumbent;
    const NavigationPage *page = &engine->navigation.page;
    const NavigationEntry *target = departure == BROWSER_VIEW_CAPTURED
        ? navigation_current(&engine->navigation) : NULL;
    bool local_history = target && target->feed_view && page->feed_xml
        && !strcmp(url, page->document_url) && target->feed_start != page->feed_start;
    if (departure == BROWSER_FEED_MORE || local_history) {
        work->load = navigation_load_begin_feed_page(&engine->navigation, generation,
            local_history ? target->feed_start : page->feed_next,
            maximum_bytes, timeout_ms, engine->config.device.navigation_viewport_width,
            engine->fonts_ready ? &engine->fonts : NULL, record_history);
    } else {
        work->load = navigation_load_begin_request(
            &engine->navigation, generation, url, method, body, body_length,
            content_type, maximum_bytes, timeout_ms,
            engine->config.device.navigation_viewport_width,
            engine->fonts_ready ? &engine->fonts : NULL, NULL, record_history);
        if (rebind_reload && browser_engine_feed_active(engine))
            navigation_load_expect_feed(work->load, false, page->feed_start);
    }
    engine->navigation.replacement_preserve_incumbent = false;
    if (work->load == NULL) {
        if (engine->navigation.last_error[0] == '\0') {
            snprintf(engine->navigation.last_error,
                     sizeof(engine->navigation.last_error), "%s",
                     "navigation load allocation failed");
        }
        (void) browser_engine_finish_navigation_work(
            engine, NAVIGATION_LOAD_FAILED);
        return false;
    }
    /* Admission succeeded. A recovered reservation failure must not
       turn a later transport error into a memory error. */
    work->budget_failures_mark = ENGINE_MEMORY(engine)->failure_count;
    return true;
}

void browser_engine_set_defer_script_navigation(BrowserEngine *engine,
                                                bool defer)
{
    if (engine != NULL) engine->navigation.defer_script_navigation = defer;
}

bool browser_engine_take_script_navigation(BrowserEngine *engine,
                                           char *url, size_t capacity,
                                           bool *record_history)
{
    if (engine == NULL
        || !navigation_take_script_navigation(
               &engine->navigation, url, capacity, record_history))
        return false;
    engine->navigation.intent.deferred = true;
    return true;
}

NavigationRefreshTake browser_engine_take_refresh_navigation(
    BrowserEngine *engine, char *url, size_t capacity)
{
    if (engine == NULL) return NAVIGATION_REFRESH_TAKE_NONE;
    NavigationRefreshTake taken = navigation_take_refresh_navigation(
        &engine->navigation, url, capacity);
    /* The document is the initiator, as for a script navigation. */
    if (taken == NAVIGATION_REFRESH_TAKE_NAVIGATE)
        engine->navigation.intent.deferred = true;
    return taken;
}

void browser_engine_note_user_input(BrowserEngine *engine)
{
    if (engine != NULL) navigation_note_user_input(&engine->navigation);
}

bool browser_engine_capture_script_navigation_attribution(
    const BrowserEngine *engine, BrowserScriptNavigationAttribution *out)
{
    if (engine == NULL || out == NULL
        || !engine->navigation.intent.deferred
        || engine->navigation.intent.initiator_url[0] == '\0')
        return false;
    *out = engine->navigation.intent;
    return true;
}

void browser_engine_restore_script_navigation_attribution(
    BrowserEngine *engine, const BrowserScriptNavigationAttribution *attribution)
{
    if (engine == NULL || attribution == NULL
        || attribution->initiator_url[0] == '\0') return;
    navigation_clear_intent(&engine->navigation);
    engine->navigation.intent = *attribution;
}

bool browser_engine_collect_script_form_submission(BrowserEngine *engine,
                                                          ControllerAction *action)
{
    if (engine == NULL || action == NULL
        || !engine->navigation.page.loaded
        || engine->navigation.page.runtime == NULL) return false;
    lxb_dom_node_t *form = NULL, *submitter = NULL;
    return script_runtime_take_form_submission(
               engine->navigation.page.runtime, &form, &submitter)
        && controller_build_form_action(
               &engine->controller, form, submitter, false, action)
        && (action->type == CONTROLLER_ACTION_FORM_SUBMIT
            || action->type == CONTROLLER_ACTION_NAVIGATE);
}

bool browser_engine_take_script_form_submission(BrowserEngine *engine,
                                               ControllerAction *action)
{
    return engine != NULL && engine->navigation.defer_script_navigation
        && browser_engine_collect_script_form_submission(engine, action);
}

BrowserDeferredKind browser_engine_take_deferred_navigation(
    BrowserEngine *engine, BrowserDeferredNavigation *out)
{
    if (!engine || !out || browser_engine_navigation_pending(engine))
        return BROWSER_DEFERRED_NONE;
    if (browser_engine_take_script_form_submission(engine, &out->form))
        return BROWSER_DEFERRED_FORM;
    char *url = out->destination.url;
    size_t capacity = sizeof(out->destination.url);
    if (browser_engine_take_script_navigation(engine, url, capacity,
                                              &out->destination.record_history))
        return BROWSER_DEFERRED_URL;
    switch (browser_engine_take_refresh_navigation(engine, url, capacity)) {
    case NAVIGATION_REFRESH_TAKE_NAVIGATE:
        out->destination.record_history = false;
        return BROWSER_DEFERRED_URL;
    case NAVIGATION_REFRESH_TAKE_STOPPED:
        return BROWSER_DEFERRED_REFRESH_STOPPED;
    case NAVIGATION_REFRESH_TAKE_OFFERED:
        return BROWSER_DEFERRED_REFRESH_OFFERED;
    default:
        return BROWSER_DEFERRED_NONE;
    }
}

/* Feed routes are session-only. A failed, stale or cancelled candidate never
   replaces a remembered choice; only an exact listing URL is a shortcut. */
void browser_engine_prefer_feed(BrowserEngine *engine, bool prefer)
{
    if (engine) engine->prefer_feed = prefer;
}

const FeedChoices *browser_engine_feed_choices(BrowserEngine *engine)
{
    if (!engine || !engine->navigation.page.loaded) return NULL;
    uint64_t id = browser_engine_document_id(engine);
    if (engine->feed_document != id || !id) {
        NavigationPage *page = &engine->navigation.page;
        feed_discover(&page->document, page->document_url, &engine->feed_choices, 0, NULL);
        engine->feed_document = id;
    }
    return &engine->feed_choices;
}

bool browser_engine_feed_active(const BrowserEngine *engine)
{
    return engine && engine->navigation.page.loaded && engine->navigation.page.document.feed_view;
}

const char *browser_engine_feed_original(const BrowserEngine *engine)
{
    if (!browser_engine_feed_active(engine)) return NULL;
    for (size_t i = 0; i < 4; i++) {
        FeedRoute *route = engine->feed_routes[i];
        if (route && !strcmp(route->feed, engine->navigation.page.document_url))
            return route->source;
    }
    return NULL;
}

static bool browser_feed_start(BrowserEngine *engine, const char *source,
                               const char *url, bool listing, bool automatic,
                               bool cached, size_t limit, long timeout)
{
    if (browser_engine_navigation_pending(engine)
        || site_adapter_handles_navigation("GET", url)) return false;
    size_t n = strlen(source) + 1;
    size_t m = strlen(url) + 1;
    if (n > NAVIGATION_URL_LIMIT || m > NAVIGATION_URL_LIMIT) return false;
    FeedRoute *route = budget_malloc(ENGINE_MEMORY(engine), sizeof(*route) + n + m);
    if (!route) return false;
    route->feed = route->source + n;
    route->listing = listing;
    memcpy(route->source, source, n);
    memcpy(route->feed, url, m);
    navigation_clear_intent(&engine->navigation);
    if (!browser_engine_begin_navigation_request(engine, route->feed, "GET",
            NULL, 0, NULL, limit < FEED_VIEW_BYTES ? limit : FEED_VIEW_BYTES,
            timeout, true, false, BROWSER_PROTECT_DRAFT)) {
        budget_free(ENGINE_MEMORY(engine), route);
        return false;
    }
    BrowserEngineNavigationWork *work = &engine->navigation_work;
    navigation_load_expect_feed(work->load, automatic, 0);
    work->requested_limit = limit; /* A fallback page retains its original ceiling. */
    work->feed_request = true;
    work->feed_cached = cached;
    work->feed_automatic = automatic;
    budget_free(ENGINE_MEMORY(engine), engine->feed_pending);
    engine->feed_pending = route;
    return true;
}

static bool browser_feed_cached(BrowserEngine *engine, const char *url,
                                size_t limit, long timeout)
{
    for (size_t i = 0; i < 4; i++) {
        const FeedRoute *route = engine->feed_routes[i];
        if (route && route->listing && !strcmp(route->source, url))
            return browser_feed_start(engine, url, route->feed, true, true, true, limit, timeout);
    }
    return false;
}

static bool browser_feed_choose(BrowserEngine *engine, size_t selection,
                                bool automatic, size_t limit, long timeout)
{
    NavigationPage *page = &engine->navigation.page;
    FeedChoices choices;
    char url[NAVIGATION_URL_LIMIT];
    feed_discover(&page->document, page->document_url, &choices, selection, url);
    if (!url[0]) return false;
    if (automatic && (!choices.listing || choices.count != 1
        || !tilefinch_url_same_origin(page->document_url, url))) return false;
    return browser_feed_start(engine, page->document_url, url, choices.listing,
                              automatic, false, limit, timeout);
}

bool browser_engine_open_feed(BrowserEngine *engine, size_t selection,
                              size_t limit, long timeout)
{
    if (!engine || !engine->navigation.page.loaded
        || browser_engine_navigation_pending(engine)) return false;
    const char *original = browser_engine_feed_original(engine);
    if (original)
        return browser_engine_begin_navigation_request(engine, original, "GET",
            NULL, 0, NULL, limit, timeout, true, false, BROWSER_PROTECT_DRAFT);
    return browser_feed_choose(engine, selection, false, limit, timeout);
}

static BrowserNavigationJobStatus browser_feed_finish(
    BrowserEngine *engine, BrowserNavigationJobStatus status)
{
    BrowserEngineNavigationWork *work = &engine->navigation_work;
    const size_t limit = work->requested_limit;
    const long timeout = work->requested_timeout;
    if (!work->feed_request) {
        if (status == BROWSER_NAVIGATION_JOB_SUCCEEDED && work->offer_preferred_feed
            && !work->history_traversal && engine->navigation.last_http_status == 200
            && !strcmp(work->url, engine->navigation.page.document_url)
            && browser_feed_choose(engine, 0, true, limit, timeout))
            return BROWSER_NAVIGATION_JOB_PENDING;
        return status;
    }
    FeedRoute *route = engine->feed_pending;
    engine->feed_pending = NULL;
    if (!route) return status;
    if (status == BROWSER_NAVIGATION_JOB_SUCCEEDED && browser_engine_feed_active(engine)) {
        /* Remember the response address, not a one-time redirect URL. */
        const char *final = engine->navigation.page.document_url;
        if (strcmp(final, route->feed)) {
            size_t n = strlen(route->source) + 1;
            FeedRoute *next = budget_realloc(ENGINE_MEMORY(engine), route,
                sizeof(*route) + n + strlen(final) + 1);
            if (!next) { budget_free(ENGINE_MEMORY(engine), route); return status; }
            route = next;
            route->feed = route->source + n;
            strcpy(route->feed, final);
        }
        route->listing = route->listing && tilefinch_url_same_origin(route->source, final);
        size_t i = 0;
        while (i < 3 && engine->feed_routes[i]
               && strcmp(engine->feed_routes[i]->source, route->source)) i++;
        budget_free(ENGINE_MEMORY(engine), engine->feed_routes[i]);
        memmove(engine->feed_routes + 1, engine->feed_routes,
                i * sizeof(engine->feed_routes[0]));
        engine->feed_routes[0] = route;
        return status;
    }
    if (status == BROWSER_NAVIGATION_JOB_FAILED && work->feed_cached) {
        for (size_t i = 0; i < 4; i++) {
            FeedRoute *prev = engine->feed_routes[i];
            if (prev && !strcmp(prev->source, route->source)) prev->listing = false;
        }
        /* Retry only the original listing. This is not another Prefer job. */
        if (browser_engine_begin_navigation_request(engine, route->source,
                "GET", NULL, 0, NULL, limit, timeout, true, false, BROWSER_CAPTURE_VIEW))
            status = BROWSER_NAVIGATION_JOB_PENDING;
    } else if (status == BROWSER_NAVIGATION_JOB_FAILED && work->feed_automatic
               && engine->navigation.page.loaded
               && !strcmp(route->source, engine->navigation.page.document_url)) {
        /* Discovery already committed a usable listing; keep it. */
        status = work->status = work->metrics.status = BROWSER_NAVIGATION_JOB_SUCCEEDED;
        engine->last_navigation_failure_code = TILEFINCH_DIAGNOSTIC_OK;
        browser_engine_clear_error(engine);
    }
    budget_free(ENGINE_MEMORY(engine), route);
    return status;
}

uint64_t browser_engine_turn_id(const BrowserEngine *engine)
{
    return engine ? engine->view_controller.turn : 0;
}

const char *browser_turn_retry_target(const BrowserEngine *engine)
{
    return engine && engine->view_controller.explicit_address
        ? browser_engine_pending_navigation_url(engine) : NULL;
}

BrowserViewOutcome browser_view_outcome(const BrowserEngine *engine,
                                         BrowserNavigationJobStatus status)
{
    if (!engine) return (BrowserViewOutcome){.code = TILEFINCH_DIAGNOSTIC_INVALID_INPUT};
    bool failed = status == BROWSER_NAVIGATION_JOB_FAILED;
    TilefinchDiagnosticCode code = failed ? browser_engine_navigation_failure_code(engine)
        : status == BROWSER_NAVIGATION_JOB_CANCELLED ? TILEFINCH_DIAGNOSTIC_CANCELLED
        : TILEFINCH_DIAGNOSTIC_OK;
    if (failed && code == TILEFINCH_DIAGNOSTIC_OK) code = TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED;
    uint64_t document = browser_engine_document_id(engine);
    return (BrowserViewOutcome){code, document && document == engine->view_controller.previous_document,
        failed && engine->view_controller.explicit_address && code != TILEFINCH_DIAGNOSTIC_INVALID_INPUT};
}

BrowserNavigationJobStatus browser_turn_begin(BrowserEngine *engine,
                                               BrowserTurnRequest request)
{
    if (!engine || browser_engine_navigation_pending(engine)
        || (!!request.action + !!request.url + !!request.history_delta) != 1)
        return BROWSER_NAVIGATION_JOB_FAILED;
    ++engine->view_controller.turn;
    engine->view_controller.previous_document = browser_engine_document_id(engine);
    engine->view_controller.explicit_address = request.url != NULL ||
        (request.action && request.action->type == CONTROLLER_ACTION_NAVIGATE
         && !request.action->feed_more);
    bool accepted = request.history_delta
        ? browser_engine_begin_history_by(engine, request.history_delta,
              request.maximum_bytes, request.timeout_ms)
        : request.action
        ? browser_engine_begin_navigation_action(engine, request.action,
              request.maximum_bytes, request.timeout_ms)
        : browser_engine_begin_navigation_url(engine, request.url,
              request.maximum_bytes, request.timeout_ms, request.record_history);
    /* Report even a synchronously satisfied request through the normal pump.
       A declined draft prompt is cancellation, not a load failure. */
    if (accepted) return BROWSER_NAVIGATION_JOB_PENDING;
    return browser_engine_navigation_failure_code(engine) == TILEFINCH_DIAGNOSTIC_CANCELLED
        ? BROWSER_NAVIGATION_JOB_CANCELLED : BROWSER_NAVIGATION_JOB_FAILED;
}

bool browser_engine_begin_navigation_url(
    BrowserEngine *engine, const char *url, size_t maximum_bytes,
    long timeout_ms, bool record_history)
{
    if (!navigation_start_ready(engine, maximum_bytes, timeout_ms)) return false;
    NavigationSession *nav = &engine->navigation;
    if (nav->intent.deferred && !navigation_intent_matches(nav, url))
        navigation_clear_intent(nav);
    int delta = nav->intent.history_delta;
    nav->intent.history_delta = 0;
    const char *entry_url = navigation_traversal_url(nav, delta);
    if (engine->navigation.intent.deferred && entry_url != NULL
        && url != NULL && strcmp(entry_url, url) == 0) {
        /* history.go() to another document asks for the page as Back does:
           the document it leaves is not that page's referrer. */
        navigation_clear_intent(nav);
        return browser_engine_begin_history_by(engine, delta, maximum_bytes,
                                               timeout_ms);
    }
    browser_engine_embed_hop_navigation(engine, NULL);
    /* An explicit replacement (Reload) requests fresh provider facts.
       History moves use their own entry point and retain bounded reuse. */
    if (!record_history && engine->navigation.page.loaded)
        browser_session_site_adapter_document_cache_clear(ENGINE_SESSION(engine));
    if (!engine->navigation.intent.deferred) {
        navigation_clear_intent(nav);
        /* A browser-initiated address (typed, bookmarked, restored) is the
           user's: the refresh loop guard starts over. */
        navigation_note_user_input(&engine->navigation);
    } else if (engine->navigation.intent.initiator_url[0] == '\0') {
        /* A script without a document initiator is never a typed address. */
        engine->navigation.intent.user_activated = false;
    }
    bool prefer = engine->prefer_feed && record_history
        && !engine->navigation.intent.deferred && url;
    engine->navigation.intent.deferred = false;
    const char *original = prefer ? browser_engine_feed_original(engine) : NULL;
    if (original && !strcmp(original, url)) prefer = false;
    if (prefer && browser_feed_cached(engine, url, maximum_bytes, timeout_ms))
        return true;
    if (engine->last_navigation_failure_code == TILEFINCH_DIAGNOSTIC_CANCELLED)
        return false;
    bool started = browser_engine_begin_navigation_request(
        engine, url, "GET", NULL, 0, NULL,
        maximum_bytes, timeout_ms, record_history, false, BROWSER_CAPTURE_VIEW);
    if (started) engine->navigation_work.offer_preferred_feed = prefer;
    return started;
}

static void note_action_intent(
    BrowserEngine *engine, const ControllerAction *action)
{
    navigation_note_intent(&engine->navigation, action->url,
        action->type == CONTROLLER_ACTION_FORM_SUBMIT ? NAV_INTENT_FORM : NAV_INTENT_LINK,
        action->navigation_source == CONTROLLER_NAVIGATION_USER, false);
}

bool browser_engine_begin_navigation_action(
    BrowserEngine *engine, const ControllerAction *action,
    size_t maximum_bytes, long timeout_ms)
{
    if (!navigation_start_ready(engine, maximum_bytes, timeout_ms)) return false;
    if (action == NULL || (action->type != CONTROLLER_ACTION_NAVIGATE
            && action->type != CONTROLLER_ACTION_FORM_SUBMIT)) {
        engine->last_navigation_failure_code = TILEFINCH_DIAGNOSTIC_INVALID_INPUT;
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "navigation-action",
            "controller action does not contain a navigation");
    }
    if (action->feed_more) {
        const NavigationPage *page = &engine->navigation.page;
        return action->type == CONTROLLER_ACTION_NAVIGATE && page->document.feed_view
            && page->feed_next == action->feed_more && !strcmp(action->url, page->document_url)
            && browser_engine_begin_navigation_request(engine, action->url, "GET",
                NULL, 0, NULL, maximum_bytes, timeout_ms, true, false, BROWSER_FEED_MORE);
    }
    browser_engine_embed_hop_navigation(engine, action);
    note_action_intent(engine, action);
    if (action->navigation_source == CONTROLLER_NAVIGATION_USER)
        navigation_note_user_input(&engine->navigation);
    const char *method = action->type == CONTROLLER_ACTION_FORM_SUBMIT
        ? action->method : "GET";
    if (action->type == CONTROLLER_ACTION_NAVIGATE
        && strcasecmp(method, "GET") == 0
        && navigation_url_is_same_document(
               &engine->navigation, action->url)) {
        BrowserEngineNavigationWork *work = &engine->navigation_work;
        *work = (BrowserEngineNavigationWork) {
            .status = BROWSER_NAVIGATION_JOB_SUCCEEDED,
            .started_us = tilefinch_platform_monotonic_time_us(),
            .record_history = true
        };
        snprintf(work->url, sizeof(work->url), "%s", action->url);
        browser_engine_embed_hop_departure(engine, true);
        bool committed = browser_engine_commit_same_document_action(
            engine, action->url);
        navigation_clear_intent(&engine->navigation);
        work->status = committed ? BROWSER_NAVIGATION_JOB_SUCCEEDED
                                 : BROWSER_NAVIGATION_JOB_FAILED;
        work->metrics.status = work->status;
        work->metrics.completion_per_mille = committed ? 1000u : 0u;
        if (committed) browser_engine_clear_error(engine);
        return committed;
    }
    bool prefer = engine->prefer_feed && action->type == CONTROLLER_ACTION_NAVIGATE
        && action->navigation_source == CONTROLLER_NAVIGATION_USER;
    if (prefer && browser_feed_cached(engine, action->url, maximum_bytes, timeout_ms))
        return true;
    if (engine->last_navigation_failure_code == TILEFINCH_DIAGNOSTIC_CANCELLED)
        return false;
    bool began = browser_engine_begin_navigation_request(
        engine, action->url, method,
        action->body_length == 0 ? NULL : controller_action_body(action),
        action->body_length,
        action->content_type[0] == '\0' ? NULL : action->content_type,
        maximum_bytes, timeout_ms, true, false,
        action->type == CONTROLLER_ACTION_NAVIGATE
            && action->navigation_source == CONTROLLER_NAVIGATION_USER
                ? BROWSER_PROTECT_DRAFT : BROWSER_CAPTURE_VIEW);
    if (began) engine->navigation_work.offer_preferred_feed = prefer;
    if (!began) navigation_clear_intent(&engine->navigation);
    return began;
}

typedef struct {
    size_t previous_index;
    bool draft_refused, same_document;
    char previous_url[NAVIGATION_URL_LIMIT];
    char url[NAVIGATION_URL_LIMIT];
    BrowserHistoryView view;
} BrowserHistoryRestore;

bool browser_turn_history_local(const BrowserEngine *engine, int delta)
{
    bool local = false;
    return navigation_history_destination(browser_engine_navigation_view(engine),
                                          delta, &local) && local;
}

const char *browser_turn_history_url(const BrowserEngine *engine, int delta)
{
    return navigation_traversal_url(browser_engine_navigation_view(engine), delta);
}

bool browser_engine_draft_at_risk(BrowserEngine *engine,
    const ControllerAction *link, int delta, bool replacing)
{
    if (!browser_engine_page_loaded(engine) || engine->view_controller.confirmed_departure)
        return false;
    if (link && (link->type != CONTROLLER_ACTION_NAVIGATE || link->feed_more
        || link->navigation_source != CONTROLLER_NAVIGATION_USER
        || navigation_url_is_same_document(&engine->navigation, link->url))) return false;
    if (delta && !navigation_traversal_url(&engine->navigation, delta)) return false;
#ifdef TILEFINCH_WINDOW_ACTIONS
    if (script_runtime_confirm_leave(engine->navigation.page.runtime)) return true;
#endif
    return browser_engine_live_text_draft(engine)
        && (replacing || !browser_engine_capture_history_controls(engine));
}

static const NavigationEntry *take_history_target(
    BrowserEngine *engine, int delta, bool *declined)
{
    NavigationSession *nav = &engine->navigation;
    if (declined) *declined = false;
    if (!navigation_history_destination(nav, delta, NULL)) return NULL;
    bool complete = browser_engine_capture_page_view(engine);
    browser_engine_cancel_idle_work(engine);
    /* Move the cursor only: no intermediate loads, events or draft captures. */
    const NavigationEntry *entry = navigation_move_history(nav, delta);
    if (!entry) return NULL;
    if (!complete && !navigation_entry_is_same_document(nav, entry)
        && !departure_confirmed(engine)) {
        if (declined) *declined = true;
        browser_engine_rollback_same_document_cursor(engine, delta);
        return NULL;
    }
    return entry;
}

/* Snapshot the target before any navigation preparation can mutate the
   history vector. No borrowed entry pointer survives this preparation. */
static bool browser_engine_prepare_history(BrowserEngine *engine, int delta,
                                           BrowserHistoryRestore *restore)
{
    restore->previous_index = engine->navigation.history_index;
    const char *active_url = navigation_active_document_url(&engine->navigation);
    snprintf(restore->previous_url, sizeof(restore->previous_url), "%s",
             active_url == NULL ? "" : active_url);
    const NavigationEntry *entry = take_history_target(engine, delta, &restore->draft_refused);
    if (!entry) return false;
    restore->same_document = navigation_entry_is_same_document(&engine->navigation, entry);
    snprintf(restore->url, sizeof(restore->url), "%s", restore->same_document
        ? navigation_document_url_for_entry(&engine->navigation, entry) : entry->url);
    if (restore->same_document) {
        /* The live tree already owns its drafts. Don't take focus
           from a detached redirect owner. */
        restore->view.state = entry->view_detached
            ? (PageViewState){.scroll_y = entry->scroll_y} : entry->view;
        restore->view.control_count = 0;
    } else browser_engine_history_view_from_entry(&restore->view, entry);
    return true;
}

typedef enum {
    HISTORY_RESTORE_OK,
    HISTORY_RESTORE_PREFLIGHT_FAILED,
    HISTORY_RESTORE_SETTLE_FAILED,
    HISTORY_RESTORE_INPUT_FAILED
} BrowserHistoryRestoreStatus;

static BrowserHistoryRestoreStatus browser_engine_restore_history_document(
    BrowserEngine *engine, int delta, const BrowserHistoryRestore *restore)
{
    bool automatic;
    if (!navigation_restore_same_document_url(&engine->navigation,
            restore->url, restore->previous_url, &automatic)) {
        browser_engine_rollback_same_document_cursor(engine, delta);
        return HISTORY_RESTORE_PREFLIGHT_FAILED;
    }
    if (!browser_engine_settle_same_document_events(engine))
        return HISTORY_RESTORE_SETTLE_FAILED;
    if ((automatic && !browser_engine_restore_position(engine, &restore->view.state, true))
        || !browser_engine_finish_input(engine, true))
        return HISTORY_RESTORE_INPUT_FAILED;
    return HISTORY_RESTORE_OK;
}

#ifdef TILEFINCH_PSP_VALIDATION_LOG
static bool browser_validation_basic_history_raw_previews;

void browser_engine_validation_basic_history_raw_previews(bool enabled)
{
    browser_validation_basic_history_raw_previews = enabled;
}

#endif

bool browser_engine_begin_navigation_history(
    BrowserEngine *engine, bool forward, size_t maximum_bytes,
    long timeout_ms)
{
    return browser_engine_begin_history_by(engine, forward ? 1 : -1, maximum_bytes, timeout_ms);
}

bool browser_engine_begin_history_by(
    BrowserEngine *engine, int delta, size_t maximum_bytes, long timeout_ms)
{
    bool forward = delta > 0;
    if (!navigation_start_ready(engine, maximum_bytes, timeout_ms)) return false;
    browser_engine_embed_hop_navigation(engine, NULL);
    BrowserHistoryRestore restore;
    if (!browser_engine_prepare_history(engine, delta, &restore)) {
        if (restore.draft_refused) return navigation_draft_retained(engine);
        engine->last_navigation_failure_code = TILEFINCH_DIAGNOSTIC_INVALID_INPUT;
        return browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT,
            "navigation-history", forward ? "no forward history entry is available" : "no back history entry is available");
    }
    size_t previous_index = restore.previous_index;
    const char *url = restore.url;
    if (restore.same_document) {
        BrowserEngineNavigationWork *work = &engine->navigation_work;
        *work = (BrowserEngineNavigationWork) {
            .status = BROWSER_NAVIGATION_JOB_SUCCEEDED,
            .previous_history_index = previous_index,
            .restore.state = restore.view.state,
            .started_us = tilefinch_platform_monotonic_time_us(),
            .history_move = true,
            .history_traversal = true,
            .history_forward = forward
        };
        snprintf(work->url, sizeof(work->url), "%s", url);
        BrowserHistoryRestoreStatus result =
            browser_engine_restore_history_document(engine, delta, &restore);
        bool restored = result == HISTORY_RESTORE_OK;
        if (result == HISTORY_RESTORE_SETTLE_FAILED) {
            (void) browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_RENDER,
                TILEFINCH_DIAGNOSTIC_RENDER_FAILED, "history-event-settle",
                "same-document history event layout could not be settled");
        }
        work->status = restored ? BROWSER_NAVIGATION_JOB_SUCCEEDED
                                : BROWSER_NAVIGATION_JOB_FAILED;
        work->metrics.status = work->status;
        work->metrics.completion_per_mille = restored ? 1000u : 0u;
        work->history_move = false;
        work->restore.control_count = 0u;
        if (restored) browser_engine_clear_error(engine);
        return restored;
    }
    bool began = browser_engine_begin_navigation_request(
        engine, url, "GET", NULL, 0u, NULL,
        maximum_bytes, timeout_ms, false, false, BROWSER_VIEW_CAPTURED);
    /* The cursor already names the target. Never snapshot the incumbent
       onto that entry, even temporarily or when starting the load fails. */
    const BrowserHistoryView *view = &restore.view;
    if (!began) {
        browser_engine_rollback_same_document_cursor(engine, delta);
        return false;
    }
    BrowserEngineNavigationWork *work = &engine->navigation_work;
    work->history_move = true;
    work->history_traversal = true;
    work->history_forward = forward;
    work->previous_history_index = previous_index;
    work->restore = *view;
    if (view->state.feed_view)
        navigation_load_expect_feed(work->load, false, view->state.feed_start);
    /* The compositor cannot present the unextracted document at the saved
       Basic scroll and focus. Prefer building work that restore can use. */
    if (view->state.basic_view
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        && !browser_validation_basic_history_raw_previews
#endif
    ) navigation_load_prepare_basic_history(work->load);
    return true;
}

/* A refused opted-in Google search (site_identity.h) fails without
   committing and clears the opt-in. Continue the same job on the local
   compatibility page for that query, which now carries its refusal note.
   The fallback replaces or adds a history entry as the refused navigation
   would have; a refused history traversal only restores its entry. */
static BrowserNavigationJobStatus browser_engine_google_fallback(
    BrowserEngine *engine, BrowserNavigationJobStatus finished)
{
    char url[NAVIGATION_URL_LIMIT];
    if (finished != BROWSER_NAVIGATION_JOB_FAILED
        || !site_identity_take_google_fallback(url, sizeof(url))
        || engine->navigation_work.history_traversal
        || !site_adapter_handles_navigation("GET", url)) return finished;
    bool record_history = engine->navigation_work.record_history;
    navigation_clear_intent(&engine->navigation);
    if (!browser_engine_begin_navigation_request(
            engine, url, "GET", NULL, 0, NULL,
            engine->config.maximum_document_bytes,
            engine->config.navigation_timeout_ms, record_history, false, BROWSER_CAPTURE_VIEW))
        return finished;
    return engine->navigation_work.status;
}

static BrowserNavigationJobStatus browser_engine_pump_navigation_step(
    BrowserEngine *engine, const BrowserNavigationJobQuota *quota)
{
    BrowserEngineNavigationWork *work = &engine->navigation_work;
    if (work->adapter != NULL) {
        uint64_t started_us =
            tilefinch_platform_monotonic_time_us();
        work->metrics.pump_calls++;
        const FetchPumpQuota *fetch_quota =
            quota == NULL ? NULL : &quota->load.fetch;
        SiteAdapterLoadStatus adapter_status =
            site_adapter_load_pump(work->adapter, fetch_quota);
        /* Start transport before reading optional bold faces or relaying out
           the incumbent. Cached replies still take this path before commit;
           a cancelled/failed request never needs the destination's fonts. */
        if (work->provider_faces_pending) {
            work->provider_faces_pending = false;
            if (adapter_status == SITE_ADAPTER_LOAD_PENDING
                || adapter_status == SITE_ADAPTER_LOAD_SUCCEEDED)
                browser_engine_prepare_provider_faces(engine);
        }
        if (adapter_status == SITE_ADAPTER_LOAD_PENDING)
            return BROWSER_NAVIGATION_JOB_PENDING;
        SiteAdapterDocument document = {0};
        bool acquired = adapter_status == SITE_ADAPTER_LOAD_SUCCEEDED
            && site_adapter_load_take_document(work->adapter, &document);
        const char *commit_url =
            acquired ? provider_commit_destination(&document, work->url) : work->url;
        if (commit_url != work->url)
            snprintf(work->url, sizeof(work->url), "%s", commit_url);
        uint64_t parse_before = engine->navigation.performance.parse_us;
        uint64_t style_before = engine->navigation.performance.style_us;
        uint64_t resource_before = engine->navigation.performance.resource_us;
        uint64_t layout_before = engine->navigation.performance.layout_us;
        uint64_t runtime_before = engine->navigation.performance.runtime_us;
        uint64_t commit_started_us = acquired
            ? tilefinch_platform_monotonic_time_us() : 0;
        bool committed = acquired && navigation_commit_static_html(
            &engine->navigation, work->generation, work->url,
            document.html, document.html_length,
            engine->config.device.navigation_viewport_width,
            engine->fonts_ready ? &engine->fonts : NULL, NULL,
            work->record_history);
        if (committed) provider_commit_selection(engine, &document);
        provider_on_commit(engine, committed);
        uint64_t commit_finished_us = acquired
            ? tilefinch_platform_monotonic_time_us() : 0;
        if (acquired) {
            NavigationPerformance *performance =
                &engine->navigation.performance;
#define ADAPTER_DELTA(output, input, before) \
            work->metrics.output = performance->input >= (before) \
                ? performance->input - (before) : 0
            ADAPTER_DELTA(adapter_parse_us, parse_us, parse_before);
            ADAPTER_DELTA(adapter_style_us, style_us, style_before);
            ADAPTER_DELTA(
                adapter_resource_us, resource_us, resource_before);
            ADAPTER_DELTA(adapter_layout_us, layout_us, layout_before);
            ADAPTER_DELTA(adapter_runtime_us, runtime_us, runtime_before);
#undef ADAPTER_DELTA
            work->metrics.adapter_commit_us =
                commit_finished_us >= commit_started_us
                    ? commit_finished_us - commit_started_us : 0;
        }
        if (acquired) {
            engine->navigation.last_http_status = document.status_code;
            snprintf(engine->navigation.last_server,
                     sizeof(engine->navigation.last_server), "%s",
                     document.server);
            snprintf(engine->navigation.last_cf_mitigated,
                     sizeof(engine->navigation.last_cf_mitigated), "%s",
                     document.cf_mitigated);
        }
        site_adapter_document_destroy(&document);
        uint64_t finished_us =
            tilefinch_platform_monotonic_time_us();
        uint64_t unit_us = finished_us >= started_us
            ? finished_us - started_us : 0;
        SiteAdapterLoadMetrics adapter_metrics = {0};
        (void) site_adapter_load_metrics(
            work->adapter, &adapter_metrics);
        work->metrics.maximum_irreducible_unit_us =
            unit_us > adapter_metrics.maximum_irreducible_unit_us
                ? unit_us : adapter_metrics.maximum_irreducible_unit_us;
        work->metrics.maximum_transform_slice_us =
            adapter_metrics.maximum_transform_slice_us;
        work->metrics.transform_slices =
            adapter_metrics.build_slices;
        work->metrics.transform_quota_overruns =
            adapter_metrics.transform_quota_overruns;
        work->metrics.maximum_transform_slice_bytes =
            adapter_metrics.maximum_transform_slice_bytes;
        uint64_t advisory_us = quota == NULL
            ? 0 : quota->load.maximum_parser_time_us;
        if (advisory_us != 0
            && work->metrics.maximum_irreducible_unit_us
                   > advisory_us) {
            work->metrics.irreducible_unit_overruns++;
        }
        if (!acquired) {
            const char *adapter_error =
                site_adapter_load_error(work->adapter);
            snprintf(engine->navigation.last_error,
                     sizeof(engine->navigation.last_error), "%.255s",
                     adapter_status == SITE_ADAPTER_LOAD_CANCELLED
                         ? "site adapter navigation cancelled"
                         : (adapter_error[0] == '\0'
                            ? "site adapter produced no document"
                            : adapter_error));
        }
        return browser_engine_finish_navigation_work(
            engine, committed
                ? NAVIGATION_LOAD_SUCCEEDED
                : (adapter_status == SITE_ADAPTER_LOAD_CANCELLED
                    ? NAVIGATION_LOAD_CANCELLED
                    : NAVIGATION_LOAD_FAILED));
    }
    if (work->load == NULL) return BROWSER_NAVIGATION_JOB_FAILED;
    NavigationLoadStatus status = navigation_load_status(work->load);
    const NavigationLoadQuota *load_quota =
        quota == NULL ? NULL : &quota->load;
    if (status == NAVIGATION_LOAD_PENDING) {
        work->metrics.pump_calls++;
        status = navigation_load_pump(work->load, load_quota);
        const char *redirect = navigation_load_adapter_redirect(work->load);
        if (redirect != NULL) {
            snprintf(work->url, sizeof(work->url), "%s", redirect);
            work->handoff_chain_kept = navigation_load_chain_facts(
                work->load, &work->handoff_chain, &work->handoff_http_status);
            if (work->handoff_chain_kept)
                browser_engine_handoff_chain(&work->handoff_chain);
            navigation_load_destroy(work->load);
            work->load = NULL;
            SiteAdapterPreferences preferences = {0};
            provider_preferences(engine, &preferences);
            work->adapter = site_adapter_load_begin(
                ENGINE_MEMORY(engine), ENGINE_SESSION(engine), "GET", work->url,
                &preferences, engine->config.maximum_document_bytes,
                engine->config.navigation_timeout_ms,
                engine->navigation.last_error,
                sizeof(engine->navigation.last_error));
            if (work->adapter != NULL) return BROWSER_NAVIGATION_JOB_PENDING;
            return browser_engine_finish_navigation_work(engine,
                                                         NAVIGATION_LOAD_FAILED);
        }
        if (status == NAVIGATION_LOAD_PENDING
            || status == NAVIGATION_LOAD_READY_TO_FINISH) {
            return BROWSER_NAVIGATION_JOB_PENDING;
        }
    } else if (status == NAVIGATION_LOAD_READY_TO_FINISH
               || status == NAVIGATION_LOAD_FINALIZING) {
        work->metrics.pump_calls++;
        (void) navigation_load_finish(work->load, load_quota);
        status = navigation_load_status(work->load);
        if (status == NAVIGATION_LOAD_READY_TO_FINISH
            || status == NAVIGATION_LOAD_FINALIZING) {
            return BROWSER_NAVIGATION_JOB_PENDING;
        }
    }
    BrowserNavigationJobStatus finished = browser_engine_finish_navigation_work(engine, status);
    if (work->feed_request || (work->offer_preferred_feed && finished == BROWSER_NAVIGATION_JOB_SUCCEEDED))
        return browser_feed_finish(engine, finished);
    return browser_engine_google_fallback(engine, finished);
}

BrowserNavigationJobStatus browser_engine_pump_navigation(
    BrowserEngine *engine, const BrowserNavigationJobQuota *quota)
{
    if (engine == NULL) return BROWSER_NAVIGATION_JOB_FAILED;
    BrowserEngineNavigationWork *work = &engine->navigation_work;
    if (work->status != BROWSER_NAVIGATION_JOB_PENDING)
        return work->status;
    work->budget_failures_mark = ENGINE_MEMORY(engine)->failure_count;
    BrowserNavigationJobStatus status =
        browser_engine_pump_navigation_step(engine, quota);
    if (engine->navigation_work.status == BROWSER_NAVIGATION_JOB_PENDING)
        browser_engine_note_load_step(engine);
    return status;
}

static void stop_navigation(BrowserEngine *engine, const char *reason, bool expired)
{
    if (engine == NULL
        || engine->navigation_work.status
               != BROWSER_NAVIGATION_JOB_PENDING) return;
    const char *message = reason == NULL
        ? "navigation cancelled by browser UI" : reason;
    if (engine->navigation_work.adapter != NULL) {
        site_adapter_load_cancel(
            engine->navigation_work.adapter, message);
        snprintf(engine->navigation.last_error,
                 sizeof(engine->navigation.last_error), "%s", message);
    } else {
        navigation_load_cancel(engine->navigation_work.load, message);
    }
    if (expired) {
        engine->navigation_work.failure_code = TILEFINCH_DIAGNOSTIC_TIMEOUT;
        engine->navigation_work.failure_subsystem = TILEFINCH_SUBSYSTEM_ENGINE;
    }
    (void) browser_engine_finish_navigation_work(
        engine, expired ? NAVIGATION_LOAD_FAILED : NAVIGATION_LOAD_CANCELLED);
    budget_free(ENGINE_MEMORY(engine), engine->feed_pending);
    engine->feed_pending = NULL;
}

void browser_engine_cancel_navigation(BrowserEngine *engine, const char *reason)
{
    stop_navigation(engine, reason, false);
}

BrowserNavigationJobStatus browser_turn_supervise(BrowserEngine *engine,
    BrowserNavigationJobStatus status, BrowserWatchdog *watchdog,
    uint64_t now_us, size_t progress_units)
{
    if (status != BROWSER_NAVIGATION_JOB_PENDING
        || !browser_watchdog_expired(watchdog, now_us, progress_units)) return status;
    /* The load is cancelled mechanically, but only a user cancellation
       should suppress the failure and retry UI. Preserve a late commit. */
    stop_navigation(engine, "navigation watchdog expired", true);
    return engine ? browser_engine_navigation_status(engine) : BROWSER_NAVIGATION_JOB_IDLE;
}

size_t browser_engine_cancel_network_work(
    BrowserEngine *engine, const char *reason)
{
    if (engine == NULL) return 0;
    size_t cancelled = provider_cancel(engine);
    return cancelled + navigation_cancel_network_work(&engine->navigation, reason);
}

size_t browser_engine_hold_page_network(
    BrowserEngine *engine, const char *reason)
{
    if (engine == NULL || !engine->navigation_ready) return 0;
    FetchSchedulerDomain *domain = engine->navigation.page.fetch_domain;
    if (engine->page_network_held && engine->held_page_domain == domain)
        return 0;
    browser_engine_release_page_network(engine);
    size_t stopped = provider_cancel(engine)
        + navigation_hold_network_work(&engine->navigation, reason);
    /* Retained so the release reaches this domain even after the page
       that owned it is gone. */
    engine->held_page_domain = fetch_scheduler_domain_retain(domain);
    if (engine->held_page_domain == NULL)
        fetch_scheduler_domain_set_held(domain, false);
    engine->page_network_held = true;
    return stopped;
}

void browser_engine_release_page_network(BrowserEngine *engine)
{
    if (engine == NULL || !engine->page_network_held) return;
    fetch_scheduler_domain_set_held(engine->held_page_domain, false);
    fetch_scheduler_domain_release(engine->held_page_domain);
    engine->held_page_domain = NULL;
    engine->page_network_held = false;
}

bool browser_engine_page_network_held(const BrowserEngine *engine)
{
    return engine != NULL && engine->page_network_held;
}

BrowserNavigationJobStatus browser_engine_navigation_status(
    const BrowserEngine *engine)
{
    return engine == NULL ? BROWSER_NAVIGATION_JOB_FAILED
                          : engine->navigation_work.status;
}

void browser_engine_set_heavy_page_policy(BrowserEngine *engine,
                                          ScriptHeavyPolicy policy)
{
    if (engine == NULL) return;
    engine->navigation.heavy_script_policy = policy;
    if (engine->navigation.page.runtime != NULL) {
        script_runtime_set_heavy_policy(engine->navigation.page.runtime,
                                        policy);
    }
}

void browser_engine_set_heavy_page_resolver(
    BrowserEngine *engine, ScriptHeavyPolicyResolver resolver, void *opaque)
{
    if (engine == NULL) return;
    engine->navigation.heavy_policy_resolver = resolver;
    engine->navigation.heavy_policy_opaque = resolver != NULL ? opaque : NULL;
}

bool browser_engine_heavy_page(BrowserEngine *engine,
                               ScriptHeavyState *state)
{
    if (state != NULL) memset(state, 0, sizeof(*state));
    return engine != NULL && navigation_heavy_state(&engine->navigation, state);
}

bool browser_engine_answer_heavy_page(BrowserEngine *engine, bool run)
{
    return engine != NULL && navigation_answer_heavy(&engine->navigation, run);
}

bool browser_engine_heavy_frames(BrowserEngine *engine,
                                 NavigationHeavyFrames *frames)
{
    if (frames != NULL) memset(frames, 0, sizeof(*frames));
    return engine != NULL
        && navigation_heavy_frames(&engine->navigation, frames);
}

bool browser_engine_answer_heavy_frames(BrowserEngine *engine, bool run)
{
    return engine != NULL
        && navigation_answer_heavy_frames(&engine->navigation, run);
}

bool browser_engine_stop_page_scripts(BrowserEngine *engine)
{
    if (engine == NULL || !engine->navigation.page.loaded
        || engine->navigation.page.runtime == NULL) return false;
    navigation_record_script_stop(&engine->navigation,
                                  NAVIGATION_SCRIPT_STOP_BROWSER);
    navigation_retire_current_page_scripts(&engine->navigation);
    engine->navigation.page.script_degradation_observed = true;
    snprintf(engine->navigation.page.script_result.summary,
             sizeof(engine->navigation.page.script_result.summary),
             "Page scripts stopped");
    return true;
}

BrowserMediaRoomStep browser_engine_make_media_room(
    BrowserEngine *engine, size_t needed_bytes, unsigned *stage)
{
    if (engine == NULL || stage == NULL
        || engine->state != BROWSER_ENGINE_ACTIVE)
        return BROWSER_MEDIA_ROOM_NONE;
    Budget *budget = ENGINE_MEMORY(engine);
    for (;;) {
        if (needed_bytes != 0 && budget_remaining(budget) >= needed_bytes)
            return BROWSER_MEDIA_ROOM_NONE;
        switch (*stage) {
        case 0: {
            /* Everything that leaves the page as it is: staged fonts, a
               collected and trimmed script heap, session caches, decoded
               images, resident tiles (redrawn on return). */
            (*stage)++;
            BrowserOptionalMemoryReclaim reclaim;
            size_t before = budget_remaining(budget);
            (void) browser_engine_reclaim_optional_memory(engine, &reclaim);
            (void) budget_make_room(
                budget, needed_bytes != 0 ? needed_bytes : SIZE_MAX);
            if (budget_remaining(budget) > before)
                return BROWSER_MEDIA_ROOM_OPTIONAL;
            break;
        }
        case 1:
            /* Then the page's scripts, as a script that ran out of memory
               would lose them: its DOM, layout and position stay for the
               return, and the page says its scripts were stopped. */
            (*stage)++;
            navigation_record_script_stop(&engine->navigation,
                                          NAVIGATION_SCRIPT_STOP_MEDIA_ROOM);
            if (browser_engine_stop_page_scripts(engine)) {
                engine->media_room_scripts_stopped = true;
                engine->media_room_page =
                    engine->navigation.page.instance_id;
                BrowserOptionalMemoryReclaim reclaim;
                (void) browser_engine_reclaim_optional_memory(
                    engine, &reclaim);
                return BROWSER_MEDIA_ROOM_SCRIPTS_STOPPED;
            }
            break;
        default:
            return BROWSER_MEDIA_ROOM_NONE;
        }
    }
}

bool browser_engine_take_media_room_scripts_stopped(BrowserEngine *engine)
{
    if (engine == NULL || !engine->media_room_scripts_stopped) return false;
    engine->media_room_scripts_stopped = false;
    return engine->navigation.page.loaded
        && engine->media_room_page
            == engine->navigation.page.instance_id;
}

bool browser_engine_take_page_memory_retirement(BrowserEngine *engine)
{
    if (engine == NULL || !engine->page_memory_retirement_pending)
        return false;
    engine->page_memory_retirement_pending = false;
    return !engine->navigation.page.loaded;
}

bool browser_engine_page_memory_rescued(const BrowserEngine *engine)
{
    return engine != NULL && engine->navigation.page.loaded
        && navigation_page_memory_rescued(&engine->navigation);
}

bool browser_engine_parser_script_time(const BrowserEngine *engine,
                                      uint64_t *used_us, uint64_t *limit_us)
{
    if (used_us != NULL) *used_us = 0;
    if (limit_us != NULL) *limit_us = 0;
    return engine != NULL
        && engine->navigation_work.status == BROWSER_NAVIGATION_JOB_PENDING
        && navigation_load_parser_script_time(
               engine->navigation_work.load, used_us, limit_us);
}

bool browser_engine_navigation_pending(const BrowserEngine *engine)
{
    return browser_engine_navigation_status(engine)
        == BROWSER_NAVIGATION_JOB_PENDING;
}

BrowserNavigationReturnTarget browser_engine_last_navigation_return_target(
    const BrowserEngine *engine)
{
    if (engine == NULL
        || engine->navigation_work.status
               != BROWSER_NAVIGATION_JOB_SUCCEEDED
        || !engine->navigation.page.loaded
        || engine->navigation.history_count == 0u) {
        return BROWSER_NAVIGATION_RETURN_NONE;
    }
    const BrowserEngineNavigationWork *work = &engine->navigation_work;
    bool forward = work->history_traversal && !work->history_forward;
    if (!navigation_neighbor_url(&engine->navigation, forward))
        return BROWSER_NAVIGATION_RETURN_NONE;
    return forward ? BROWSER_NAVIGATION_RETURN_FORWARD : BROWSER_NAVIGATION_RETURN_BACK;
}

const char *browser_engine_pending_navigation_url(
    const BrowserEngine *engine)
{
    return browser_engine_navigation_pending(engine)
        ? engine->navigation_work.url : NULL;
}

BrowserNavigationPhase browser_navigation_job_phase(
    const BrowserNavigationJobMetrics *metrics)
{
    if (metrics == NULL) return BROWSER_NAVIGATION_PHASE_CONNECTING;
    const NavigationLoadMetrics *load = &metrics->load;
    bool scripts = load->scripts_evaluated != 0;
    /* Past the network share of completion (navigation_load_metrics caps
       it at 700): the document is in and the load builds and commits. */
    if (metrics->completion_per_mille > 700u)
        return scripts ? BROWSER_NAVIGATION_PHASE_RUNNING_SCRIPTS
                       : BROWSER_NAVIGATION_PHASE_FINISHING;
    if (scripts && load->response_received)
        return BROWSER_NAVIGATION_PHASE_RUNNING_SCRIPTS;
    if (load->stream.headers_delivered || load->body_bytes != 0
        || load->stream.downloaded_bytes != 0)
        return BROWSER_NAVIGATION_PHASE_RECEIVING;
    return BROWSER_NAVIGATION_PHASE_CONNECTING;
}

bool browser_engine_navigation_job_metrics(
    const BrowserEngine *engine, BrowserNavigationJobMetrics *metrics)
{
    if (engine == NULL || metrics == NULL) return false;
    *metrics = engine->navigation_work.metrics;
    metrics->status = engine->navigation_work.status;
    if (engine->navigation_work.load != NULL) {
        (void) navigation_load_metrics(
            engine->navigation_work.load, &metrics->load);
        metrics->completion_per_mille =
            metrics->load.completion_per_mille;
    } else if (engine->navigation_work.adapter != NULL) {
        SiteAdapterLoadMetrics adapter = {0};
        if (site_adapter_load_metrics(
                engine->navigation_work.adapter, &adapter)) {
            browser_engine_copy_adapter_metrics(metrics, &adapter);
        }
    }
    if (engine->navigation_work.status
            == BROWSER_NAVIGATION_JOB_SUCCEEDED) {
        metrics->completion_per_mille = 1000;
    } else if (metrics->completion_per_mille > 999u) {
        metrics->completion_per_mille = 999u;
    }
    if (engine->navigation_work.load != NULL
        || engine->navigation_work.adapter != NULL) {
        uint64_t now_us =
            tilefinch_platform_monotonic_time_us();
        metrics->elapsed_us =
            now_us >= engine->navigation_work.started_us
                ? now_us - engine->navigation_work.started_us : 0;
    }
    return true;
}

typedef bool (*BrowserEngineLoadOperation)(BrowserEngine *engine,
                                           uint64_t generation,
                                           void *opaque);

static bool browser_engine_run_load(BrowserEngine *engine,
                                    BrowserEngineLoadOperation operation,
                                    void *opaque,
                                    TilefinchDiagnosticSubsystem subsystem,
                                    TilefinchDiagnosticCode failure_code)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready || operation == NULL) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "navigation-start",
            "browser engine is not active");
    }
    if (browser_engine_navigation_pending(engine)) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "navigation-start",
            "a responsive navigation job is already active");
    }
    /* Native and other synchronous replacements have the same input
       boundary as a responsive URL navigation. */
    browser_engine_discard_activation(engine);
    engine->navigation.replacement_preserve_incumbent = browser_engine_live_text_draft(engine);
    /* The incumbent remains the visual/DOM rollback candidate, but its
       optional resource and script fetches must not occupy every shared PSP
       transport descriptor ahead of the authoritative replacement. A
       failed candidate can still restore the incumbent pixels and document;
       only unfinished network embellishment is superseded. */
    (void) provider_cancel(engine);
    (void) navigation_cancel_network_work(
        &engine->navigation, "superseded by a new navigation");
    navigation_retire_large_incumbent_realm(&engine->navigation);
    engine->autofocus_pending = false;
    browser_engine_cancel_idle_work(engine);
    (void) browser_engine_emit_diagnostic(
        engine, TILEFINCH_DIAGNOSTIC_INFO,
        TILEFINCH_SUBSYSTEM_ENGINE, TILEFINCH_DIAGNOSTIC_LIFECYCLE,
        "navigation-start", "candidate load started",
        engine->navigation.loads_started + 1, 0);
    size_t budget_failures_at_start = ENGINE_MEMORY(engine)->failure_count;
    engine->last_navigation_failure_code = TILEFINCH_DIAGNOSTIC_OK;
    DocumentBacking previous = engine->backing;
    bool previous_valid = document_backing_valid(&previous);
    if (!navigation_set_candidate_commit_hooks(
            &engine->navigation, browser_engine_prepare_candidate_shell,
            browser_engine_abort_candidate_shell,
            browser_engine_commit_candidate_shell, engine)) {
        if (previous_valid) engine->backing = previous;
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED, "candidate-shell-hook",
            "could not install the candidate render-shell transaction");
    }
    engine->navigation.candidate_hooks.restore = browser_engine_restore_candidate_controls;
    uint64_t generation = navigation_begin(&engine->navigation);
    bool loaded = operation(engine, generation, opaque);
    engine->navigation.replacement_preserve_incumbent = false;
    (void) navigation_set_candidate_commit_hooks(
        &engine->navigation, NULL, NULL, NULL, NULL);
    if (engine->candidate_shell_prepared
        || engine->candidate_render.budget != NULL)
        browser_engine_abort_candidate_shell(engine);
    if (loaded && engine->navigation.page.loaded) {
        if (!browser_engine_bind_current_full_document(engine)) loaded = false;
    } else if (engine->navigation.page.loaded && previous_valid) {
        engine->backing = previous;
    } else {
        document_backing_clear(&engine->backing);
    }
    bool shell_ready = loaded && engine->navigation.page.loaded
        && engine->controller_ready
        && (engine->config.tile_capacity == 0 || engine->render_ready);
    if (!loaded) {
        const char *message = engine->navigation.last_error[0] != '\0'
            ? engine->navigation.last_error
            : (engine->last_error[0] != '\0'
               ? engine->last_error : "navigation failed");
        engine->last_navigation_failure_code = browser_engine_failure_code(
            engine, ENGINE_MEMORY(engine)->failure_count - budget_failures_at_start,
            failure_code);
        return browser_engine_set_error_code(engine, subsystem,
                              engine->last_navigation_failure_code,
                              "navigation-failed", message);
    }
    if (!shell_ready) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED, "shell-commit",
            "committed navigation has no promoted render shell");
    }
    /* Synchronous commits (native/generated pages and host loads) use this
       path rather than finish_navigation_work. They need the same font census
       so a late metric face cannot be skipped merely because no responsive
       fetch job owned the commit. */
    browser_engine_census_page_fonts(engine);
    (void) browser_engine_emit_diagnostic(
        engine, TILEFINCH_DIAGNOSTIC_INFO,
        TILEFINCH_SUBSYSTEM_ENGINE, TILEFINCH_DIAGNOSTIC_LIFECYCLE,
        "navigation-committed", "candidate load committed",
        engine->navigation.loads_committed,
        engine->navigation.page.document.node_count);
    return true;
}

typedef struct {
    const char *url;
    const char *html;
    size_t html_length;
    bool record_history;
    bool static_local;
} BrowserEngineHtmlLoad;

static bool browser_engine_do_commit(BrowserEngine *engine,
                                     uint64_t generation, void *opaque)
{
    const BrowserEngineHtmlLoad *load = opaque;
    if (load->static_local)
        return navigation_commit_static_html(
            &engine->navigation, generation, load->url, load->html,
            load->html_length, engine->config.device.navigation_viewport_width,
            engine->fonts_ready ? &engine->fonts : NULL, NULL,
            load->record_history);
    return navigation_commit_html(
        &engine->navigation, generation, load->url, load->html,
        load->html_length, engine->config.device.navigation_viewport_width,
        engine->fonts_ready ? &engine->fonts : NULL, NULL,
        load->record_history);
}

static bool commit_supplied_html(BrowserEngine *engine, const char *url,
                                 const char *html, size_t html_length,
                                 bool record_history, bool static_local)
{
    if (url == NULL || html == NULL) return browser_engine_set_error_code(
        engine, TILEFINCH_SUBSYSTEM_PARSER, TILEFINCH_DIAGNOSTIC_INVALID_INPUT,
        "html-load", "HTML load is invalid");
    BrowserEngineHtmlLoad load = {
        .url = url,
        .html = html,
        .html_length = html_length,
        .record_history = record_history, .static_local = static_local
    };
    if (record_history && engine != NULL && engine->navigation.page.loaded) {
        (void) browser_engine_capture_page_view(engine);
    }
    return browser_engine_run_load(
        engine, browser_engine_do_commit, &load, TILEFINCH_SUBSYSTEM_PARSER,
        TILEFINCH_DIAGNOSTIC_PARSE_FAILED);
}

bool browser_engine_commit_html(BrowserEngine *engine, const char *url,
                                const char *html, size_t html_length,
                                bool record_history)
{
    return commit_supplied_html(engine, url, html, html_length, record_history, false);
}

bool browser_engine_commit_empty_document(BrowserEngine *engine,
                                          const char *url, bool record_history)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready || engine->navigation.page.loaded
        || url == NULL || url[0] == '\0') return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE, TILEFINCH_DIAGNOSTIC_INVALID_INPUT,
            "empty-document", "an empty document requires a fresh engine");
    static const char html[] =
        "<!doctype html><meta name=viewport "
        "content=\"width=device-width,initial-scale=1\">"
        "<title>Tilefinch</title>"
        "<style>html,body{margin:0;background:#100e0d}</style>";
    BrowserEngineHtmlLoad load = {
        .url = url, .html = html, .html_length = sizeof(html) - 1u,
        .record_history = record_history, .static_local = true
    };
    NavigationSession *navigation = &engine->navigation;
    bool scripts = navigation->document_scripts_enabled;
    bool resources = navigation->external_resources_enabled;
    bool fonts = navigation->web_fonts_enabled;
    /* The native surface owns all visible content. Its empty backing graph
       needs no curl pool/worker/CA setup. Restore all three policies even on
       refusal, so this optimization never disables the first real page. */
    navigation->document_scripts_enabled = false;
    navigation->external_resources_enabled = false;
    navigation->web_fonts_enabled = false;
    bool loaded = browser_engine_run_load(
        engine, browser_engine_do_commit, &load, TILEFINCH_SUBSYSTEM_PARSER,
        TILEFINCH_DIAGNOSTIC_PARSE_FAILED);
    navigation->document_scripts_enabled = scripts;
    navigation->external_resources_enabled = resources;
    navigation->web_fonts_enabled = fonts;
    return loaded;
}

static bool commit_history_html(BrowserEngine *engine, const char *url,
                                const char *html, size_t html_length, bool static_local)
{
    if (engine == NULL || browser_engine_navigation_pending(engine)
        || engine->navigation_work.history_move) return false;
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    bool bind_entry = entry != NULL
        && navigation_urls_share_document(entry->url, url);
    bool restore_view = bind_entry
        && !navigation_entry_is_same_document(&engine->navigation, entry);
    BrowserEngineNavigationWork *work = &engine->navigation_work;
    if (restore_view) {
        work->history_move = true;
        browser_engine_history_view_from_entry(&work->restore, entry);
    }
    bool loaded = commit_supplied_html(engine, url, html, html_length, false, static_local);
    if (loaded && restore_view) {
        (void) browser_engine_navigation_restore_view(engine, work);
        loaded = engine->navigation.page.loaded;
    }
    if (loaded && bind_entry)
        navigation_bind_history_document(&engine->navigation);
    work->history_move = false;
    work->restore.control_count = 0;
    return loaded;
}

bool browser_engine_commit_history_html(BrowserEngine *engine, const char *url,
                                        const char *html, size_t html_length)
{
    return commit_history_html(engine, url, html, html_length, false);
}

bool browser_engine_commit_generated_html(BrowserEngine *engine, const char *url,
                                          const char *html, size_t length,
                                          bool record_history)
{
    return record_history
        ? commit_supplied_html(engine, url, html, length, true, true)
        : commit_history_html(engine, url, html, length, true);
}

typedef struct {
    const char *url;
    bool record_history;
    bool adapter_user_activated;
    bool used_site_adapter;
    size_t adapter_source_bytes;
    size_t adapter_result_count;
    char adapter_name[32];
} BrowserEngineUrlLoad;

static bool browser_engine_do_load_url(BrowserEngine *engine,
                                       uint64_t generation, void *opaque)
{
    BrowserEngineUrlLoad *load = opaque;
    provider_on_navigation_begin(engine, load->url, false);
#ifdef TILEFINCH_HOST_VIEWS
    if (site_adapter_handles_navigation("GET", load->url)) {
        SiteAdapterDocument document = {0};
        char error[256] = {0};
        SiteAdapterPreferences preferences = {
            .navigation_initiator = engine->navigation.page.loaded
                ? engine->navigation.page.document_url : NULL,
            .navigation_user_activated = load->adapter_user_activated
        };
        provider_preferences(engine, &preferences);
        uint64_t started_ns = tilefinch_platform_monotonic_time_ns();
        bool acquired = site_adapter_load_sync(
                ENGINE_MEMORY(engine), ENGINE_SESSION(engine), "GET", load->url,
                &preferences,
                engine->config.maximum_document_bytes,
                engine->config.navigation_timeout_ms,
                &document, error, sizeof(error));
        uint64_t finished_ns = tilefinch_platform_monotonic_time_ns();
        if (finished_ns >= started_ns) {
            engine->navigation.performance.network_us +=
                (finished_ns - started_ns) / UINT64_C(1000);
        }
        if (!acquired) {
            snprintf(engine->navigation.last_error,
                     sizeof(engine->navigation.last_error), "%s",
                     error[0] == '\0'
                         ? "site adapter page failed" : error);
            return false;
        }
        engine->navigation.last_http_status = document.status_code;
        snprintf(engine->navigation.last_server,
                 sizeof(engine->navigation.last_server), "%s",
                 document.server);
        snprintf(engine->navigation.last_cf_mitigated,
                 sizeof(engine->navigation.last_cf_mitigated), "%s",
                 document.cf_mitigated);
        load->used_site_adapter = true;
        load->adapter_source_bytes = document.source_bytes;
        load->adapter_result_count = document.result_count;
        snprintf(load->adapter_name, sizeof(load->adapter_name), "%s",
                 document.adapter);
        bool committed = navigation_commit_static_html(
            &engine->navigation, generation,
            provider_commit_destination(&document, load->url),
            document.html, document.html_length,
            engine->config.device.navigation_viewport_width,
            engine->fonts_ready ? &engine->fonts : NULL, NULL,
            load->record_history);
        if (committed) provider_commit_selection(engine, &document);
        provider_on_commit(engine, committed);
        site_adapter_document_destroy(&document);
        return committed;
    }
#endif
    NavigationLoad *navigation = navigation_load_begin_request(
        &engine->navigation, generation, load->url, "GET", NULL, 0, NULL,
        engine->config.maximum_document_bytes,
        engine->config.navigation_timeout_ms,
        engine->config.device.navigation_viewport_width,
        engine->fonts_ready ? &engine->fonts : NULL, NULL, load->record_history);
    if (navigation == NULL) return false;
    while (navigation_load_status(navigation) == NAVIGATION_LOAD_PENDING)
        (void) navigation_load_pump(navigation, NULL);
    const char *download = navigation_load_download_filename(navigation);
    if (download != NULL) {
        snprintf(engine->navigation_work.download_filename, sizeof(engine->navigation_work.download_filename), "%s", download);
        snprintf(engine->navigation_work.url, sizeof(engine->navigation_work.url), "%s", load->url);
    }
    const char *redirect = navigation_load_adapter_redirect(navigation);
    char destination[NAVIGATION_URL_LIMIT] = {0};
    if (redirect != NULL) snprintf(destination, sizeof(destination), "%s", redirect);
    bool okay = redirect == NULL
        && navigation_load_status(navigation) == NAVIGATION_LOAD_READY_TO_FINISH
        && navigation_load_finish(navigation, NULL);
    navigation_load_destroy(navigation);
#ifdef TILEFINCH_HOST_VIEWS
    if (destination[0] != '\0') {
        const char *previous = load->url;
        load->url = destination;
        okay = browser_engine_do_load_url(engine, generation, load);
        load->url = previous;
    }
#endif
    return okay;
}

bool browser_engine_load_url(BrowserEngine *engine, const char *url,
                             bool record_history)
{
    if (engine == NULL) return false;
    return browser_engine_load_url_with_limits(
        engine, url, engine->config.maximum_document_bytes,
        engine->config.navigation_timeout_ms, record_history);
}

static bool browser_engine_load_url_with_options(
    BrowserEngine *engine, const char *url, size_t maximum_bytes,
    long timeout_ms, bool record_history, bool capture_view)
{
    if (url == NULL) return browser_engine_set_error_code(
        engine, TILEFINCH_SUBSYSTEM_NETWORK, TILEFINCH_DIAGNOSTIC_INVALID_INPUT,
        "url-load", "URL load is invalid");
    if (engine != NULL) {
        engine->navigation_work.download_filename[0] = '\0';
        engine->navigation_work.media_audio_url[0] = '\0';
    }
    if (maximum_bytes == 0 || timeout_ms <= 0) return browser_engine_set_error_code(
        engine, TILEFINCH_SUBSYSTEM_NETWORK, TILEFINCH_DIAGNOSTIC_INVALID_INPUT,
        "url-load", "URL load limits are invalid");
    browser_engine_embed_hop_navigation(engine, NULL);
    BrowserEngineUrlLoad load = {
        .url = url,
        .record_history = record_history,
        /* The explicit controller path supplies attribution. A subsequent
           typed/reloaded URL must not inherit that controller gesture. */
        .adapter_user_activated = !capture_view && engine != NULL
            && engine->navigation.intent.user_activated
    };
    /* A synchronous URL load is the embedder's (typed, reloaded, a lab
       command): the refresh loop guard starts over. */
    if (engine != NULL) navigation_note_user_input(&engine->navigation);
    if (engine != NULL && !record_history && engine->navigation.page.loaded
        && !engine->navigation_work.history_move)
        browser_session_site_adapter_document_cache_clear(ENGINE_SESSION(engine));
    if (record_history && capture_view && engine != NULL && engine->navigation.page.loaded) {
        (void) browser_engine_capture_page_view(engine);
    }
    bool rebind_reload = engine != NULL && !record_history
        && !engine->navigation_work.history_move
        && browser_engine_reload_owns_current_entry(engine, url);
    if (rebind_reload) navigation_note_reload(&engine->navigation);
    size_t reload_history_index = engine->navigation.history_index;
    size_t saved_maximum = engine->config.maximum_document_bytes;
    long saved_timeout = engine->config.navigation_timeout_ms;
    engine->config.maximum_document_bytes = maximum_bytes;
    engine->config.navigation_timeout_ms = timeout_ms;
    site_identity_clear_google_fallback();
    engine->navigation.next_visit = browser_engine_visit_kind(
        engine, engine->navigation_work.history_move, rebind_reload);
    bool loaded = browser_engine_run_load(
        engine, browser_engine_do_load_url, &load, TILEFINCH_SUBSYSTEM_NETWORK,
        TILEFINCH_DIAGNOSTIC_NETWORK_FAILED);
    /* The synchronous form of browser_engine_google_fallback(). The opt-in
       is already cleared, so the retry is the bounded local page. */
    char google_fallback[NAVIGATION_URL_LIMIT];
    if (!loaded
        && site_identity_take_google_fallback(
               google_fallback, sizeof(google_fallback))
        && site_adapter_handles_navigation("GET", google_fallback)) {
        engine->config.maximum_document_bytes = saved_maximum;
        engine->config.navigation_timeout_ms = saved_timeout;
        return browser_engine_load_url_with_options(
            engine, google_fallback, maximum_bytes, timeout_ms,
            record_history, false);
    }
    if (loaded && load.used_site_adapter) {
        (void) browser_engine_emit_diagnostic(
            engine, TILEFINCH_DIAGNOSTIC_INFO,
            TILEFINCH_SUBSYSTEM_ENGINE, TILEFINCH_DIAGNOSTIC_LIFECYCLE,
            load.adapter_name, "bounded site-adapter page committed",
            load.adapter_source_bytes, load.adapter_result_count);
    }
    if (loaded && rebind_reload && reload_history_index == engine->navigation.history_index)
        navigation_bind_history_document(&engine->navigation);
    /* Scripted form default actions (including small edge verification
       forms) are navigations, not telemetry. Follow a bounded chain after
       each committed document while the source DOM is still alive. */
    for (size_t hop = 0; loaded && hop < 4; hop++) {
        ControllerAction action;
        if (!browser_engine_collect_script_form_submission(engine, &action)) {
            break;
        }
        if (!browser_engine_execute_action(
                   engine, &action, maximum_bytes, timeout_ms)) {
            loaded = false;
            break;
        }
    }
    /* Match cooperative navigation: an explicit fragment owns the initial
       viewport; otherwise a fresh history entry honors autofocus. History
       traversal uses its separate saved-focus/scroll restoration path. */
    if (loaded)
        browser_engine_apply_initial_navigation_view(
            engine, record_history, rebind_reload);
    engine->config.maximum_document_bytes = saved_maximum;
    engine->config.navigation_timeout_ms = saved_timeout;
    return loaded;
}

bool browser_engine_load_url_with_limits(
    BrowserEngine *engine, const char *url, size_t maximum_bytes,
    long timeout_ms, bool record_history)
{
    return browser_engine_load_url_with_options(
        engine, url, maximum_bytes, timeout_ms, record_history, true);
}

static bool browser_engine_finish_feed_job(BrowserEngine *engine)
{
    /* Synchronous callers still use the same cancellable transaction. */
    for (unsigned i = 0; i < 65536 && browser_engine_navigation_pending(engine); i++)
        browser_engine_pump_navigation(engine, NULL);
    if (browser_engine_navigation_pending(engine))
        browser_engine_cancel_navigation(engine, "feed navigation did not settle");
    return browser_engine_navigation_status(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED;
}

bool browser_engine_history_move(BrowserEngine *engine, bool forward)
{
    if (browser_engine_navigation_pending(engine)) return false;
    browser_engine_embed_hop_navigation(engine, NULL);
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready) return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "history-move",
            "browser engine is not active");
    const NavigationSession *nav = &engine->navigation;
    size_t index = forward ? nav->history_index + 1 : nav->history_index - 1;
    if (index < nav->history_count && nav->history[index].feed_view)
        return browser_engine_begin_navigation_history(engine, forward,
            engine->config.maximum_document_bytes, engine->config.navigation_timeout_ms)
            && browser_engine_finish_feed_job(engine);
    browser_engine_cancel_idle_work(engine);
    BrowserHistoryRestore restore;
    if (!browser_engine_prepare_history(engine, forward ? 1 : -1, &restore)) {
        if (restore.draft_refused) return navigation_draft_retained(engine);
        return browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "history-move", "no history entry is available");
    }
    size_t previous_index = restore.previous_index;
    const char *url = restore.url;
    if (restore.same_document) {
        BrowserHistoryRestoreStatus result =
            browser_engine_restore_history_document(engine, forward ? 1 : -1, &restore);
        if (result == HISTORY_RESTORE_SETTLE_FAILED) {
            return browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_RENDER,
                TILEFINCH_DIAGNOSTIC_RENDER_FAILED, "history-event-settle",
                "same-document history event layout could not be settled");
        }
        if (result != HISTORY_RESTORE_OK) {
            return browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_ENGINE,
                TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED, "history-fragment",
                "same-document history restoration failed");
        }
        browser_engine_clear_error(engine);
        return true;
    }
    BrowserEngineNavigationWork *work = &engine->navigation_work;
    work->history_move = true;
    work->restore = restore.view;
    bool loaded = browser_engine_load_url(engine, url, false);
    /* Like the cooperative path, restore while the move is still marked. */
    bool restored = loaded && browser_engine_navigation_restore_view(engine, work);
    if (restored && engine->navigation.page.loaded)
        navigation_bind_history_document(&engine->navigation);
    work->history_move = false;
    work->restore.control_count = 0u;
    if (!loaded) {
        if (engine->navigation.history_index != previous_index) {
            browser_engine_rollback_same_document_cursor(engine, forward ? 1 : -1);
        }
        return false;
    }
    return restored;
}

static bool history_step(BrowserEngine *engine, int delta,
                         BrowserHistoryEntryText *text, int *scroll_y, bool *declined)
{
    if (!engine || engine->state != BROWSER_ENGINE_ACTIVE || !engine->navigation_ready
        || browser_engine_navigation_pending(engine)) return false;
    const NavigationEntry *moved = take_history_target(engine, delta, declined);
    if (!moved) return false;
    if (text != NULL) {
        const char *title = moved->title ? moved->title : "";
        if (strlen(moved->url) >= sizeof(text->url) || strlen(title) >= sizeof(text->title)) {
            browser_engine_rollback_same_document_cursor(engine, delta);
            return false;
        }
        strcpy(text->url, moved->url);
        strcpy(text->title, title);
    }
    if (scroll_y != NULL) *scroll_y = moved->scroll_y;
    return true;
}

bool browser_engine_history_step(
    BrowserEngine *engine, bool forward, BrowserHistoryEntryText *text, int *scroll_y)
{
    return history_step(engine, forward ? 1 : -1, text, scroll_y, NULL);
}

bool browser_engine_history_step_rollback(BrowserEngine *engine, bool forward)
{
    if (engine == NULL || !engine->navigation_ready
        || browser_engine_navigation_pending(engine)) return false;
    browser_engine_cancel_idle_work(engine);
    return navigation_move_history(&engine->navigation, forward ? -1 : 1) != NULL;
}

BrowserHistoryOutcome browser_engine_open_local_by(
    BrowserEngine *engine, int delta, const char *expected_url,
    bool restore_scroll, BrowserHistoryOpen open, void *context)
{
    const char *target = engine && engine->navigation_ready
        ? navigation_history_destination(&engine->navigation, delta, NULL) : NULL;
    if (!target || !expected_url || !open || strcmp(target, expected_url))
        return BROWSER_HISTORY_UNAVAILABLE;
    int scroll = 0;
    bool declined = false;
    if (!history_step(engine, delta, NULL, &scroll, &declined))
        return declined ? BROWSER_HISTORY_DECLINED : BROWSER_HISTORY_UNAVAILABLE;
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    /* Do not lend the opener a title it could invalidate by publishing. */
    char title[NAVIGATION_TITLE_LIMIT];
    const char *source = entry && entry->title ? entry->title : "";
    if (entry && !strcmp(entry->url, expected_url) && strlen(source) < sizeof(title)) {
        strcpy(title, source);
        if (open(engine, expected_url, title, context)) {
            if (restore_scroll) (void) browser_engine_history_restore_scroll(engine, scroll);
            return BROWSER_HISTORY_OPENED;
        }
    }
    browser_engine_rollback_same_document_cursor(engine, delta);
    return BROWSER_HISTORY_OPEN_FAILED;
}

typedef struct { const char *html; size_t length; } HistoryHtml;

static bool reopen_html(BrowserEngine *engine, const char *url,
                        const char *title, void *context)
{
    (void) title;
    const HistoryHtml *source = context;
    return browser_engine_commit_history_html(engine, url, source->html, source->length);
}

BrowserHistoryOutcome browser_engine_open_history_html(
    BrowserEngine *engine, bool forward, const char *expected_url,
    const char *html, size_t length)
{
    return browser_engine_open_history_html_by(engine, forward ? 1 : -1, expected_url, html, length);
}

BrowserHistoryOutcome browser_engine_open_history_html_by(
    BrowserEngine *engine, int delta, const char *expected_url,
    const char *html, size_t length)
{
    HistoryHtml source = {html, length};
    return browser_engine_open_local_by(engine, delta, expected_url, false, reopen_html, &source);
}

bool browser_engine_history_restore_scroll(
    BrowserEngine *engine, int scroll_y)
{
    if (engine == NULL || !engine->navigation_ready) return false;
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    return navigation_set_scroll(&engine->navigation, scroll_y);
}

bool browser_engine_replace_history(
    BrowserEngine *engine, const NavigationHistoryRecord *records,
    size_t count, size_t current_index)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready
        || browser_engine_navigation_pending(engine)) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "history-replace",
            "history cannot be replaced in the current engine state");
    }
    if (!navigation_replace_history(
            &engine->navigation, records, count, current_index)) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED, "history-replace",
            "bounded tab history could not be installed");
    }
    browser_engine_clear_error(engine);
    return true;
}

static bool browser_engine_capture_controls(BrowserEngine *engine, bool user_departure)
{
    return engine != NULL && engine->navigation_ready
        && !browser_engine_navigation_pending(engine)
        && (!engine->navigation.page.loaded || browser_engine_capture_page_view(engine)
            || (user_departure && departure_confirmed(engine)));
}

bool browser_engine_capture_history_controls(BrowserEngine *engine)
{
    return browser_engine_capture_controls(engine, false);
}

bool browser_engine_prepare_tab_departure(BrowserEngine *engine)
{
    return browser_engine_capture_controls(engine, true);
}

bool browser_engine_set_tab_restore(BrowserEngine *engine,
                                    const NavigationHistoryRecord *record)
{
    if (engine == NULL) return false;
    budget_free(ENGINE_MEMORY(engine), engine->tab_restore);
    engine->tab_restore = NULL;
    /* Basic controls belong to the projected tree, which does not exist in
       the raw replacement candidate. Apply them only after selecting Basic. */
    if (record == NULL || record->basic_view || record->control_count == 0) return true;
    const char *owner = navigation_record_view_url(record);
    if (owner == NULL || record->controls == NULL
        || record->control_count > NAVIGATION_HISTORY_CONTROL_LIMIT) return false;
    size_t length = strnlen(owner, NAVIGATION_URL_LIMIT);
    if (length == NAVIGATION_URL_LIMIT) return false;
    size_t controls = record->control_count * sizeof(*record->controls);
    BrowserTabRestore *tab = budget_malloc_category(ENGINE_MEMORY(engine),
        BUDGET_CATEGORY_SESSION, sizeof(*tab) + controls + length + 1u);
    if (tab == NULL) return false;
    tab->count = record->control_count;
    memcpy(tab->controls, record->controls, controls);
    memcpy((char *) (tab->controls + tab->count), owner, length + 1u);
    engine->tab_restore = tab;
    return true;
}

/* The new tab is already committed; the live history is the other tab's.
   The replacement is staged before anything is freed, so it either
   replaces that history whole or leaves it. Only when it is refused is
   the other tab's history freed to make room for one more try; if that
   is refused too, the history is empty and BrowserTabs captures the
   committed document itself. */
void browser_engine_recover_tab_history(BrowserEngine *engine)
{
    if (engine == NULL || !engine->navigation_ready) return;
    NavigationSession *nav = &engine->navigation;
    NavigationHistoryRecord entry = {
        .url = nav->page.document_url,
        .title = nav->page.document.title == NULL ? "" : nav->page.document.title,
    };
    if (navigation_replace_history(nav, &entry, 1, 0)) return;
    navigation_clear_history(nav);
    (void) navigation_replace_history(nav, &entry, 1, 0);
}

bool browser_engine_restore_view(
    BrowserEngine *engine, int scroll_y, int focus_kind,
    size_t focus_index)
{
    return browser_engine_restore_view_with_identity(
        engine, scroll_y, focus_kind, focus_index, 0);
}

bool browser_engine_restore_tab_view(
    BrowserEngine *engine, const NavigationHistoryRecord *record)
{
    if (record == NULL || !browser_engine_input_ready(engine)) return false;
    NavigationSession *nav = &engine->navigation;
    const char *owner = navigation_record_view_url(record);
    if (!navigation_urls_share_document(owner, nav->page.document_url)) {
        bool same_landing = record->view_detached && navigation_urls_share_document(
            record->effective_url == NULL ? record->url : record->effective_url,
            nav->page.document_url);
        navigation_bind_history_document(nav);
        return !same_landing || browser_engine_restore_view(engine, record->scroll_y, 0, 0);
    }
    PageViewState view = navigation_owner_view(record->view, record->view_detached,
                                                record->detached_scroll_y);
    if (!view.basic_view) navigation_bind_history_document(nav);
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)
        || !browser_engine_apply_saved_view(engine, &view,
                                           record->controls, record->control_count)
        || !browser_engine_apply_focus_paint(engine)) return false;
    if (view.basic_view) {
        navigation_bind_history_document(nav);
        return browser_engine_capture_history_controls(engine);
    }
    browser_engine_store_current_focus(engine);
    return true;
}

bool browser_engine_restore_view_with_identity(
    BrowserEngine *engine, int scroll_y, int focus_kind,
    size_t focus_index, uint64_t focus_identity)
{
    if (!browser_engine_input_ready(engine)) return false;
    browser_engine_cancel_idle_work(engine);
    if (!browser_engine_settle_bounded_layout(engine)) return false;
    PageViewState view = {
        .scroll_y = scroll_y, .focus_kind = focus_kind,
        .focus_index = focus_index, .focus_identity = focus_identity,
        .basic_view = engine->navigation.page.basic_presentation
    };
    if (!browser_engine_restore_position(engine, &view, false)
        || !browser_engine_apply_focus_paint(engine)) return false;
    browser_engine_store_current_focus(engine);
    return true;
}

bool browser_engine_execute_action(BrowserEngine *engine,
                                   const ControllerAction *action,
                                   size_t maximum_bytes,
                                   long timeout_ms)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->controller_ready || action == NULL
        || maximum_bytes == 0 || timeout_ms <= 0) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "controller-action",
            "controller action is invalid");
    }
    browser_engine_cancel_idle_work(engine);
    /* Activation has already dispatched ordinary control behavior. Only
       navigation and form submission require a second execution phase. */
    if (action->type == CONTROLLER_ACTION_NONE
        || action->type == CONTROLLER_ACTION_CONTROL
        || action->type == CONTROLLER_ACTION_MEDIA) {
        browser_engine_clear_error(engine);
        return true;
    }
    if (action->feed_more)
        return browser_engine_begin_navigation_action(engine, action, maximum_bytes, timeout_ms)
            && browser_engine_finish_feed_job(engine);
    browser_engine_embed_hop_navigation(engine, action);
    const char *method = action->type == CONTROLLER_ACTION_FORM_SUBMIT
        ? action->method : "GET";
    if (action->type == CONTROLLER_ACTION_NAVIGATE
        && strcasecmp(method, "GET") == 0
        && navigation_url_is_same_document(
               &engine->navigation, action->url)) {
        (void) browser_engine_capture_page_view(engine);
        browser_engine_embed_hop_departure(engine, true);
        return browser_engine_commit_same_document_action(
            engine, action->url);
    }
    if (!browser_engine_capture_page_view(engine)
        && action->type == CONTROLLER_ACTION_NAVIGATE
        && action->navigation_source == CONTROLLER_NAVIGATION_USER
        && !tilefinch_platform_confirm_draft_loss()) {
        browser_engine_embed_hop_departure(engine, false);
        return navigation_draft_retained(engine);
    }
    browser_engine_embed_hop_departure(engine, true);
    if (strcasecmp(method, "GET") == 0
        && site_adapter_handles_navigation(method, action->url)) {
        note_action_intent(engine, action);
        return browser_engine_load_url_with_options(
            engine, action->url, maximum_bytes, timeout_ms, true, false);
    }
    size_t loads_before = engine->navigation.loads_committed;
    /* The synchronous counterpart of a navigation job's begin and finish:
       the sign-in trail and Google's refusal are noted the same way. */
    provider_note_request(
        engine, action->url, method,
        action->body_length == 0 ? NULL : controller_action_body(action),
        action->body_length);
    /* A chain that lands on a site adapter's address (a sign-in that ends
       on a provider site) is dropped at that response's headers and its native
       page opened instead, as a navigation job does
       (browser_engine_pump_navigation). The dropped load is not a failed
       one: its chain keeps what it counted, without the failure the
       transport read into the drop. */
    char handoff[NAVIGATION_URL_LIMIT];
    engine->navigation.replacement_preserve_incumbent = browser_engine_live_text_draft(engine);
    bool executed = controller_execute_action_handoff(
        &engine->controller, action, maximum_bytes, timeout_ms, handoff,
        sizeof(handoff));
    engine->navigation.replacement_preserve_incumbent = false;
    if (!executed && handoff[0] != '\0') {
        /* The next load starts by clearing the session's last_chain and
           status (navigation_begin), and the incumbent's failure
           classification reads them: the trail takes a copy instead. */
        FetchChainFacts chain = engine->navigation.last_chain;
        long http_status = engine->navigation.last_http_status;
        browser_engine_handoff_chain(&chain);
        note_action_intent(engine, action);
        bool opened = browser_engine_load_url_with_limits(
            engine, handoff, maximum_bytes, timeout_ms, true);
        provider_note_landing(
            engine, opened ? BROWSER_NAVIGATION_JOB_SUCCEEDED
                           : BROWSER_NAVIGATION_JOB_FAILED,
            &chain, http_status);
        return opened;
    }
    provider_note_landing(
        engine, executed ? BROWSER_NAVIGATION_JOB_SUCCEEDED
                         : BROWSER_NAVIGATION_JOB_FAILED, NULL, 0);
    if (!executed) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED, "controller-action",
            engine->navigation.last_error);
    }
    if (engine->navigation.loads_committed != loads_before
        && (!browser_engine_bind_current_full_document(engine)
            || !browser_engine_refresh_shell(engine))) return false;
    browser_engine_clear_error(engine);
    return true;
}

#ifdef TILEFINCH_APP_PROVIDER
/* The contiguous tail uses the same alignment and lifetime as the fixed
   owner. No registry, second allocation or detached state on rollback. */
_Static_assert(_Alignof(BrowserEngine) >= _Alignof(uint64_t), "provider tail alignment");
void *site_host_state(const BrowserEngine *engine)
{
    return engine ? (void *)(engine + 1) : NULL;
}

/* Provider cleanup can also run before first commit or after the shell
   has been dropped. The normal public accessors require a ready view. */
NavigationSession *site_host_page(const BrowserEngine *engine)
{
    return &((BrowserEngine *)engine)->navigation;
}

BrowserController *site_host_controls(const BrowserEngine *engine)
{
    return &((BrowserEngine *)engine)->controller;
}

BrowserSession *site_host_session(const BrowserEngine *engine)
{
    return ENGINE_SESSION((BrowserEngine *)engine);
}

Budget *site_host_budget(const BrowserEngine *engine)
{
    return ENGINE_MEMORY((BrowserEngine *)engine);
}

void site_host_clear_error(BrowserEngine *engine)
{
    browser_engine_clear_error(engine);
}

bool site_host_active(const BrowserEngine *engine)
{
    return engine && engine->state == BROWSER_ENGINE_ACTIVE;
}

bool site_host_navigate(BrowserEngine *engine, const char *url, bool history, bool recovery)
{
    return browser_engine_begin_navigation_request(engine, url,
        "GET", NULL, 0, NULL, engine->config.maximum_document_bytes,
        engine->config.navigation_timeout_ms, history, recovery, BROWSER_CAPTURE_VIEW);
}

bool site_host_replace(BrowserEngine *engine, const char *html, size_t length,
                       bool preserve_focus, void (*bind)(BrowserEngine *))
{
    int focus_kind = CONTROLLER_FOCUS_NONE;
    size_t focus_ordinal = 0;
    uint64_t focus_identity = 0;
    bool focus_has_id = false;
    if (preserve_focus) {
        focus_kind = engine->controller.focus_kind;
        focus_ordinal = browser_engine_focus_ordinal(engine);
        focus_identity = browser_engine_focus_identity(&engine->navigation,
            focus_kind, engine->controller.focus_index);
        size_t id_length = 0;
        focus_has_id = document_attribute(controller_focused_node(&engine->controller),
            "id", &id_length) != NULL && id_length != 0;
    }
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    int scroll = preserve_focus && entry != NULL ? entry->scroll_y : 0;
    DocumentBacking previous = engine->backing;
    char url[NAVIGATION_URL_LIMIT];
    snprintf(url, sizeof(url), "%s", engine->navigation.page.document_url);
    engine->provider_publishing = true;
    bool hooked = navigation_set_candidate_commit_hooks(&engine->navigation,
        browser_engine_prepare_candidate_shell, browser_engine_abort_candidate_shell,
        browser_engine_commit_candidate_shell, engine);
    bool committed = hooked && navigation_commit_static_html(&engine->navigation,
        engine->navigation.generation, url, html, length,
        engine->config.device.navigation_viewport_width, engine->fonts_ready ? &engine->fonts : NULL,
        NULL, false);
    (void) navigation_set_candidate_commit_hooks(&engine->navigation, NULL, NULL, NULL, NULL);
    engine->provider_publishing = false;
    if (engine->candidate_shell_prepared || engine->candidate_render.budget != NULL)
        browser_engine_abort_candidate_shell(engine);
    if (!committed) {
        engine->backing = previous;
        browser_engine_clear_error(engine);
        return false;
    }
    bind(engine);
    (void) browser_engine_bind_current_full_document(engine);
    navigation_set_scroll(&engine->navigation, scroll);
    /* Header controls may disappear; never pick an unrelated link by
       position. Surviving recommendation cards need no DOM id: their exact
       destination and occurrence still identify them in the retained body. */
    lxb_dom_node_t *focus = browser_engine_match_history_focus(engine,
        focus_kind, focus_ordinal, focus_identity);
    /* Account becomes a Sign-in link (or the reverse), with the same id. */
    if (focus == NULL && focus_has_id)
        focus = browser_engine_match_history_focus(engine,
            focus_kind == CONTROLLER_FOCUS_LINK ? CONTROLLER_FOCUS_CONTROL : CONTROLLER_FOCUS_LINK,
            focus_ordinal, focus_identity);
    if (focus != NULL && controller_restore_focus_node(&engine->controller, focus))
        (void) browser_engine_finish_input(engine, true);
    return true;
}

#endif

/* The embed hop: Play on a page that has nothing playable itself but
   declares a player page (MediaDeclaredVideo.embed_url) navigates there
   (ControllerAction.embed_hop). The player page loads as an ordinary,
   fresh top-level page, after the original page is released (its realm at
   once, its document as the new one starts: low-memory replacement), with
   the original page as the referrer; only the content
   blocker's generic player-page list is added for requests that page
   makes. While the page runs, its own JSON/playlist responses are
   remembered as usual (media_json_response_remember, with the player
   page's address words as identity); the first identity-matched stream is
   handed to the frontend at once, since signed stream addresses expire.
   The frontend opens it with the ordinary page-video route (decoder and
   size checks, CSP media-src, content blocker, per-hop redirects) and
   goes Back when the player closes, or when nothing playable appears in
   BROWSER_EMBED_HOP_TIMEOUT_US after the player page commits. Any other
   navigation ends the hop. Polling costs a few loads and compares, and
   only while a hop is in progress. */

static void browser_engine_embed_hop_end(BrowserEngine *engine)
{
    if (engine->embed_hop.phase == BROWSER_EMBED_HOP_PHASE_IDLE) return;
    engine->embed_hop = (BrowserEngineEmbedHop) {0};
    engine->navigation.replacement_low_memory_next = false;
    engine->navigation.parser_script_stage_extended_next = false;
    content_blocker_set_player_page(engine->content_blocker, NULL);
}

/* Every navigation entry point passes through here: the hop's own
   navigation arms it, any other ends it, and each releases a held page
   network. */
static void browser_engine_embed_hop_navigation(
    BrowserEngine *engine, const ControllerAction *action)
{
    if (engine == NULL) return;
    /* A held page network (browser_engine_hold_page_network) belongs to
       the page being left; the next page may share its fetch domain. */
    browser_engine_release_page_network(engine);
    if (action == NULL || !action->embed_hop
        || action->type != CONTROLLER_ACTION_NAVIGATE) {
        browser_engine_embed_hop_end(engine);
        return;
    }
    engine->embed_hop = (BrowserEngineEmbedHop) {
        .phase = BROWSER_EMBED_HOP_PHASE_WAITING,
        .committed_before_us = engine->navigation.page.committed_us,
        .release_pending = true
    };
    content_blocker_set_player_page(engine->content_blocker, action->url);
    engine->navigation.parser_script_stage_extended_next = true;
}

/* The player page needs the room the page being left holds: its script
   realm and the optional caches go once the user has agreed to leave (the
   draft question, browser_engine_embed_hop_departure), and its document
   goes as the player page starts loading (its last frame stays on screen).
   Back reloads the page as any history move does. A page the user stays
   on keeps its scripts, and the hop ends. */
static void browser_engine_embed_hop_departure(BrowserEngine *engine,
                                               bool leaving)
{
    if (engine == NULL || !engine->embed_hop.release_pending) return;
    if (!leaving) {
        browser_engine_embed_hop_end(engine);
        return;
    }
    engine->embed_hop.release_pending = false;
    if (engine->navigation_ready) {
        navigation_retire_current_page_scripts(&engine->navigation);
        engine->navigation.replacement_low_memory_next = true;
    }
    BrowserOptionalMemoryReclaim reclaim;
    (void) browser_engine_reclaim_optional_memory(engine, &reclaim);
}

bool browser_engine_embed_hop_active(const BrowserEngine *engine)
{
    return engine != NULL
        && engine->embed_hop.phase != BROWSER_EMBED_HOP_PHASE_IDLE;
}

BrowserEmbedHopStatus browser_engine_embed_hop_poll(
    BrowserEngine *engine, ControllerAction *action)
{
    if (!browser_engine_embed_hop_active(engine) || action == NULL)
        return BROWSER_EMBED_HOP_NONE;
    BrowserEngineEmbedHop *hop = &engine->embed_hop;
    const NavigationPage *page = &engine->navigation.page;
    if (hop->phase == BROWSER_EMBED_HOP_PHASE_PLAYING)
        return BROWSER_EMBED_HOP_PLAYING;
    if (!hop->committed) {
        if (browser_engine_navigation_pending(engine))
            return BROWSER_EMBED_HOP_WAITING;
        /* Refused, failed or cancelled: the page the user was on stays. */
        if (!page->loaded || page->committed_us == hop->committed_before_us
            || !engine->controller_ready) {
            browser_engine_embed_hop_end(engine);
            return BROWSER_EMBED_HOP_NONE;
        }
        hop->committed = true;
        hop->committed_us = page->committed_us;
        hop->started_us = browser_engine_recovery_now_us();
        hop->seen_generation = media_json_response_generation(
            &page->document) - 1u;
    }
    if (!page->loaded || page->committed_us != hop->committed_us) {
        browser_engine_embed_hop_end(engine);
        return BROWSER_EMBED_HOP_NONE;
    }
    uint32_t generation = media_json_response_generation(&page->document);
    if (generation != hop->seen_generation) {
        hop->seen_generation = generation;
        if (controller_build_embed_media_action(&engine->controller, action)) {
            hop->phase = BROWSER_EMBED_HOP_PHASE_PLAYING;
            return BROWSER_EMBED_HOP_READY;
        }
    }
    uint64_t now_us = browser_engine_recovery_now_us();
    if (now_us >= hop->started_us
        && now_us - hop->started_us >= BROWSER_EMBED_HOP_TIMEOUT_US) {
        browser_engine_embed_hop_end(engine);
        return BROWSER_EMBED_HOP_TIMED_OUT;
    }
    return BROWSER_EMBED_HOP_WAITING;
}

bool browser_engine_embed_hop_take_return(BrowserEngine *engine)
{
    if (!browser_engine_embed_hop_active(engine)
        || engine->embed_hop.phase != BROWSER_EMBED_HOP_PHASE_PLAYING)
        return false;
    bool on_player_page = engine->navigation.page.loaded
        && engine->navigation.page.committed_us
               == engine->embed_hop.committed_us;
    browser_engine_embed_hop_end(engine);
    return on_player_page;
}

bool browser_engine_embed_hop_take_unavailable(BrowserEngine *engine,
                                               const char *failure)
{
    if (failure == NULL || !browser_engine_embed_hop_active(engine)
        || engine->embed_hop.phase != BROWSER_EMBED_HOP_PHASE_PLAYING)
        return false;
    const char *headline =
        media_failure_headline(MEDIA_FAILURE_STREAM_UNAVAILABLE);
    MediaFailureMessage message;
    bool unavailable = strncmp(failure, headline, strlen(headline)) == 0
        || (media_failure_message(failure, &message)
            && message.kind == MEDIA_FAILURE_STREAM_UNAVAILABLE);
    return unavailable && browser_engine_embed_hop_take_return(engine);
}

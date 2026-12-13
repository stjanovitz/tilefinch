/* History and focus restore: per-entry focus identity and form-control
   state, same-document history actions, autofocus, and the initial view of
   a committed navigation. */

static void browser_engine_navigation_restore_history(
    BrowserEngine *engine, BrowserEngineNavigationWork *work)
{
    if (engine == NULL || work == NULL || !work->history_move
        || engine->navigation.history_count == 0
        || engine->navigation.history_index == work->previous_history_index) {
        return;
    }
    if (work->previous_history_index < engine->navigation.history_count)
        engine->navigation.history_index = work->previous_history_index;
}

static lxb_dom_node_t *browser_engine_semantic_focus(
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

static uint64_t browser_engine_focus_identity(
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

static bool browser_engine_history_focus_visible(const BrowserEngine *engine, int top)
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

static void browser_engine_capture_focus(const BrowserEngine *engine, PageViewState *view)
{
    view->focus_kind = (int) engine->controller.focus_kind;
    view->focus_index = browser_engine_focus_ordinal(engine);
    view->focus_identity = browser_engine_focus_identity(
        &engine->navigation, view->focus_kind, engine->controller.focus_index);
    view->basic_focus_visible = engine->navigation.page.basic_presentation
        && browser_engine_history_focus_visible(engine, view->scroll_y);
}

static void browser_engine_store_current_focus(BrowserEngine *engine)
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

static bool browser_engine_history_sensitive_control(lxb_dom_node_t *node)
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

static uint64_t browser_engine_history_hash_attribute(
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

static bool browser_engine_restore_controls(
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

static bool browser_engine_commit_same_document_action(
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
        return set_error_code(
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
    clear_error(engine);
    return true;
}

static void browser_engine_rollback_same_document_cursor(
    BrowserEngine *engine, int delta)
{
    /* Used only when restore preflight fails before popstate/hashchange is
       dispatched. Once page script observes a history move, issuing inverse
       callbacks cannot reconstruct its state (or pruned forward entries). */
    const NavigationEntry *ignored = NULL;
    for (int i = 0; i < (delta > 0 ? delta : -delta); i++)
        if (!(delta > 0 ? navigation_back(&engine->navigation, &ignored)
                         : navigation_forward(&engine->navigation, &ignored))) break;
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

static bool browser_engine_apply_autofocus(BrowserEngine *engine)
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
    BrowserEngine *engine, bool allow_autofocus)
{
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    if (entry != NULL && strchr(entry->url, '#') != NULL) {
        /* A cross-document fragment owns the initial viewport just as a
           same-document fragment does. Do not let deferred autofocus on a
           header control scroll it back to the top after resources settle.
           History restoration and explicit preview scrolling are handled
           by the caller and retain their existing precedence. */
        engine->autofocus_pending = false;
        (void) navigation_scroll_to_fragment(&engine->navigation, entry->url);
    } else if (allow_autofocus) {
        browser_engine_apply_or_defer_autofocus(engine);
    }
}

static bool browser_engine_retry_deferred_autofocus(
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

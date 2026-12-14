_Static_assert(TILEFINCH_TAB_LIMIT == BROWSER_TAB_LIMIT, "public tab count must fit");
/* Public IDs never contain layout addresses. Inspect again after a reflow. */
static bool inspect_target(TilefinchView *v, BrowserPageTarget *out)
{
    if (v->input.hit == TILEFINCH_AT_PAGE)
        return browser_engine_target(v->engine, BROWSER_TARGET_PAGE, false, 0, 0, out);
    bool point = v->input.hit == TILEFINCH_AT_POINT;
    return browser_engine_context_target(v->engine, point, v->input.hit_x, v->input.hit_y, out)
        || browser_engine_target(v->engine, BROWSER_TARGET_IMAGE, point, v->input.hit_x, v->input.hit_y, out);
}

static bool checked_target(TilefinchView *v, uint64_t id)
{
    BrowserPageTarget now;
    const BrowserPageTarget *old = &v->input.inspected;
    return id && id == v->input.inspection.id && browser_native_current(v->engine, &v->input.inspection)
        && inspect_target(v, &now) && now.kind == old->kind && now.index == old->index
        && now.identity == old->identity && now.source == old->source && now.document == old->document;
}

static bool target_copy(TilefinchView *v, TilefinchTarget *out)
{
    const BrowserPageTarget *t = &v->input.inspected;
    out->kind = (TilefinchTargetKind)t->kind;
    if (t->kind == BROWSER_TARGET_TEXT) out->actions = TILEFINCH_ACTION_SELECT;
    else if (t->kind == BROWSER_TARGET_FIELD) out->actions = TILEFINCH_ACTION_EDIT;
    else out->actions = browser_engine_target_url(v->engine, t, out->url, sizeof(out->url));
    if (v->storage.scope || browser_tabs_count(v->tabs.model) >= BROWSER_TAB_LIMIT)
        out->actions &= ~TILEFINCH_ACTION_TAB;
    if (!out->actions) return false;
    out->ticket = v->input.inspection.id;
    return true;
}

bool tilefinch_view_inspect(TilefinchView *v, TilefinchHit hit, int x, int y, TilefinchTarget *out)
{
    if (!active(v) || !out) return false;
    *out = (TilefinchTarget){0};
    v->input.inspection.id = 0;
    if ((unsigned)hit > TILEFINCH_AT_PAGE || next_request == UINT64_MAX ||
        (hit == TILEFINCH_AT_POINT && (x < 0 || x >= v->display.width || y < 0 || y >= v->display.height)))
        return false;
    v->input.hit = hit;
    v->input.hit_x = x;
    v->input.hit_y = y;
    if (!inspect_target(v, &v->input.inspected)) return false;
    v->input.inspection = browser_native_request(v->engine, ++next_request);
    return v->input.inspection.id && target_copy(v, out);
}

bool tilefinch_view_resolve_target(TilefinchView *v, uint64_t id, TilefinchTarget *out)
{
    if (!out) return false;
    *out = (TilefinchTarget){0};
    return active(v) && checked_target(v, id) && target_copy(v, out);
}

bool tilefinch_view_edit_target(TilefinchView *v, uint64_t id)
{
    BrowserPageTarget current;
    if (!active(v) || !checked_target(v, id) || v->input.inspected.kind != BROWSER_TARGET_FIELD)
        return false;
    v->input.inspection.id = 0;
    return (v->input.hit != TILEFINCH_AT_POINT || browser_engine_focus_at(v->engine, v->input.hit_x, v->input.hit_y))
        && browser_engine_context_target(v->engine, false, 0, 0, &current)
        && current.kind == BROWSER_TARGET_FIELD && current.identity == v->input.inspected.identity
        && current.document == v->input.inspected.document;
}

bool tilefinch_view_select_target(TilefinchView *v, uint64_t id)
{
    return active(v) && checked_target(v, id) && v->input.inspected.kind == BROWSER_TARGET_TEXT
        && tilefinch_view_selection_begin(v, v->input.hit_x, v->input.hit_y);
}

static bool ensure_tabs(TilefinchView *v)
{
    /* Cooperative views sharing a profile already have assigned storage
       scopes. Never issue overlapping IDs from two local tab counters. */
    if (v->storage.scope || !browser_engine_page_loaded(v->engine)) return false;
    if (!v->tabs.model) v->tabs.model = browser_engine_create_tabs(v->engine);
    return v->tabs.model || view_failure(v, TILEFINCH_OPERATION_VIEW, TILEFINCH_FAILURE_MEMORY,
                                    "cannot capture active tab");
}

size_t tilefinch_view_tabs(TilefinchView *v, TilefinchTab *rows, size_t capacity)
{
    if (!active(v) || (capacity && !rows) || v->storage.scope) return 0;
    size_t n = v->tabs.model ? browser_tabs_count(v->tabs.model) : browser_engine_page_loaded(v->engine);
    size_t selected = v->tabs.transition.pending ? v->tabs.transition.previous_index : browser_tabs_active_index(v->tabs.model);
    for (size_t i = 0; i < n && i < capacity; i++) {
        rows[i] = (TilefinchTab){.active = i == selected, .queued = browser_tabs_queued(v->tabs.model, i),
                                 .pending = v->tabs.transition.pending && i == v->tabs.transition.target_index};
        if (i == selected && !v->tabs.transition.pending)
            (void)tilefinch_view_title(v, rows[i].title, sizeof(rows[i].title));
        if (!rows[i].title[0] && v->tabs.model)
            snprintf(rows[i].title, sizeof(rows[i].title), "%s", browser_tabs_title(v->tabs.model, i));
    }
    return n;
}

bool tilefinch_view_capture_tab(TilefinchView *v)
{
    if (!active(v) || v->tabs.transition.pending || v->storage.scope) return false;
    if (!v->tabs.model) return ensure_tabs(v);
    if (!browser_engine_capture_tab(v->engine, v->tabs.model)) return false;
    v->tabs.changed = true;
    return true;
}

bool tilefinch_view_queue_url(TilefinchView *v, const char *url, size_t *index)
{
    if (!idle_navigation(v) || v->tabs.temporary || !url || strnlen(url, NAVIGATION_URL_LIMIT) == NAVIGATION_URL_LIMIT ||
        !(tilefinch_address_actions(TILEFINCH_LINK, url) & BROWSER_ACTION_OPEN_TAB)
        || !ensure_tabs(v) || !browser_tabs_add_background(v->tabs.model, url, url, index)) return false;
    v->tabs.changed = true;
    return true;
}

bool tilefinch_view_queue_target(TilefinchView *v, uint64_t id, size_t *index)
{
    if (!idle_navigation(v) || v->tabs.temporary || !checked_target(v, id)) return false;
    if (v->input.inspected.kind == BROWSER_TARGET_IMAGE) {
        char url[TILEFINCH_URL_CAPACITY];
        return (browser_engine_target_url(v->engine, &v->input.inspected, url, sizeof(url))
                & BROWSER_ACTION_OPEN_TAB) && tilefinch_view_queue_url(v, url, index);
    }
    if (v->input.inspected.kind != BROWSER_TARGET_LINK || !ensure_tabs(v) ||
        !browser_tabs_queue_link(v->tabs.model, v->engine, &v->tabs.transition, &v->input.inspected, index)) return false;
    v->tabs.changed = true;
    return true;
}

static bool change_tab(TilefinchView *v, size_t index, BrowserTabAction op, const char *home)
{
    if (!idle_navigation(v) || v->tabs.temporary || !v->tabs.model) return false;
    size_t current = browser_tabs_active_index(v->tabs.model), count = browser_tabs_count(v->tabs.model);
    bool leaves = (op == BROWSER_TAB_SWITCH && index < count && index != current)
        || (op == BROWSER_TAB_NEW && count < BROWSER_TAB_LIMIT)
        || (op == BROWSER_TAB_CLOSE && index == current && count > 1);
    if (leaves && v->defer_draft_loss &&
        browser_engine_draft_at_risk(v->engine, NULL, 0, op == BROWSER_TAB_CLOSE))
        return hold_departure(v, (DraftDeparture){.kind = DRAFT_TAB, .tab = op,
            .index = index, .url = home});
    char url[NAVIGATION_URL_LIMIT];
    BrowserTabRequestResult result = browser_tabs_request(v->tabs.model, v->engine, true, op, index,
                                                          home, NULL, &v->tabs.transition, url);
    if (result != BROWSER_TAB_REQUEST_COMPLETE && result != BROWSER_TAB_REQUEST_LOAD)
        return false;
    v->tabs.changed = true;
    if (result == BROWSER_TAB_REQUEST_COMPLETE) return true;
    PageResult page = resolve_page(v, url, 0, false);
    return page == PAGE_NETWORK ? start_request(v, url, false, NULL) : page == PAGE_OPENED;
}

bool tilefinch_view_new_tab(TilefinchView *v, const char *url)
{
    TilefinchUrl parsed;
    return url && strnlen(url, NAVIGATION_URL_LIMIT) < NAVIGATION_URL_LIMIT
        && tilefinch_url_parse(url, &parsed) && idle_navigation(v) && ensure_tabs(v)
        && change_tab(v, 0, BROWSER_TAB_NEW, url);
}

bool tilefinch_view_switch_tab(TilefinchView *v, size_t index)
{
    return change_tab(v, index, BROWSER_TAB_SWITCH, NULL);
}

bool tilefinch_view_close_tab(TilefinchView *v, size_t index)
{
    return change_tab(v, index, BROWSER_TAB_CLOSE, NULL);
}

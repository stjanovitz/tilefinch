/* No DOM or layout pointers cross the SDK boundary. */
TilefinchPageMode tilefinch_view_mode(const TilefinchView *view)
{
    if (!active(view)) return TILEFINCH_PAGE_NORMAL;
    if (browser_engine_basic_view_active(view->engine)) return TILEFINCH_PAGE_BASIC;
    return browser_engine_reader_view_active(view->engine)
        ? TILEFINCH_PAGE_READER : TILEFINCH_PAGE_NORMAL;
}

bool tilefinch_view_images_deferred(const TilefinchView *view)
{
    return active(view) && browser_engine_images_on_demand(view->engine);
}

unsigned tilefinch_view_zoom_percent(const TilefinchView *view)
{
    return active(view) ? browser_engine_page_zoom(view->engine) : 0;
}

static bool changed_page(TilefinchView *view, bool changed)
{
    if (changed) (void)browser_engine_schedule_page_paint(view->engine, true, true);
    return changed;
}

bool tilefinch_view_set_mode(TilefinchView *view, TilefinchPageMode mode)
{
    if (!idle_navigation(view) || !browser_engine_page_loaded(view->engine)
        || (unsigned)mode > TILEFINCH_PAGE_READER) return false;
    TilefinchPageMode old = tilefinch_view_mode(view);
    if (old == mode) return true;
    char url[TILEFINCH_URL_CAPACITY];
    if (mode != TILEFINCH_PAGE_NORMAL && !tilefinch_view_location(view, url, sizeof(url)))
        return false;
    const BrowserReadingStyle style = {
        .mode = mode == TILEFINCH_PAGE_NORMAL ? BROWSER_READING_NORMAL
            : mode == TILEFINCH_PAGE_BASIC ? BROWSER_READING_BASIC : BROWSER_READING_READER,
        .url = mode == TILEFINCH_PAGE_NORMAL ? NULL : url,
        .normal_zoom = view->load.normal_zoom, .font_percent = 100
    };
    if (!browser_engine_change_reading_mode(view->engine, &style, NULL)) return false;
    tilefinch_view_selection_end(view);
    view->load.history_ticket = 0;
    view->input.inspection.id = 0;
    forget_request(view);
    forget_player(view);
    return changed_page(view, true);
}

bool tilefinch_view_find(TilefinchView *view, const char *query, int direction,
                         TilefinchFindResult *result)
{
    if (!idle_navigation(view) || !result || direction < -1 || direction > 1
        || (query && (direction || strlen(query) > BROWSER_FIND_QUERY_LIMIT))) return false;
    BrowserFindSnapshot s = {0};
    BrowserEngine *engine = view->engine;
    if (query && !*query) browser_engine_find_clear(engine);
    else if (!(query ? browser_engine_find_begin(engine, query, &s)
            : direction ? browser_engine_find_move(engine, direction, &s)
            : browser_engine_find_snapshot(engine, &s))) return false;
    _Static_assert(sizeof(result->query) == sizeof(s.query), "Find query capacity");
    *result = (TilefinchFindResult){s.match_count, s.selected, s.truncated, s.wrapped, {0}};
    memcpy(result->query, s.query, sizeof(s.query));
    if (query && *query && view->tabs.model && !view->tabs.transition.pending)
        (void)browser_tabs_set_active_find_query(view->tabs.model, s.query);
    if (query || direction) (void)changed_page(view, true);
    return true;
}

bool tilefinch_view_outline(TilefinchView *view, TilefinchHeading *rows, size_t capacity,
                            TilefinchOutline *outline)
{
    if (!idle_navigation(view) || !outline || (capacity && !rows)) return false;
    const PageOutline *page = browser_engine_page_outline(view->engine);
    if (!page) return false;
    *outline = (TilefinchOutline){page->count, page->current, page->partial};
    for (unsigned i = 0; i < page->count && i < capacity; i++) {
        rows[i].level = page->rows[i].level;
        snprintf(rows[i].text, sizeof(rows[i].text), "%s", page->rows[i].text);
    }
    return true;
}

bool tilefinch_view_jump(TilefinchView *view, unsigned index)
{
    return idle_navigation(view) && changed_page(view, browser_engine_jump_to_heading(view->engine, index));
}

bool tilefinch_view_jump_back(TilefinchView *view)
{
    return idle_navigation(view) && changed_page(view, browser_engine_outline_back(view->engine));
}

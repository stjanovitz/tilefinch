/* A copied list is useful even after the engine's resident window changes.
   Neither a row from an older list nor a ticket from another view is actionable. */
bool tilefinch_view_history_list(TilefinchView *view, TilefinchHistoryRow *rows,
                                 size_t capacity, TilefinchHistory *list)
{
    if (!list || (capacity && !rows) || !idle_navigation(view) || next_request == UINT64_MAX)
        return false;
    view->load.history_ticket = 0;
    const PageOutline *page = browser_engine_tab_history(view->engine);
    if (!page) return false;
    view->load.history_ticket = ++next_request;
    *list = (TilefinchHistory){view->load.history_ticket, page->count, page->current, page->partial};
    for (unsigned i = 0; i < page->count && i < capacity; i++)
        snprintf(rows[i].title, sizeof(rows[i].title), "%s", page->rows[i].text);
    return true;
}

static int history_pick(TilefinchView *view, uint64_t ticket, unsigned row, char *url, size_t capacity)
{
    if (!active(view) || !ticket || ticket != view->load.history_ticket) return 0;
    return browser_engine_history_pick(view->engine, row, url, capacity, NULL);
}

bool tilefinch_view_history_destination(TilefinchView *view, uint64_t ticket, unsigned row,
                                        char *url, size_t capacity)
{
    return history_pick(view, ticket, row, url, capacity) != 0;
}

bool tilefinch_view_history_go(TilefinchView *view, uint64_t ticket, unsigned row)
{
    char url[TILEFINCH_URL_CAPACITY];
    return history_by(view, history_pick(view, ticket, row, url, sizeof(url)));
}

bool tilefinch_view_history_go_html(TilefinchView *view, uint64_t ticket, unsigned row,
                                    const char *expected_url, const char *html, size_t length)
{
    char url[TILEFINCH_URL_CAPACITY];
    int delta = history_pick(view, ticket, row, url, sizeof(url));
    return delta && expected_url && !strcmp(url, expected_url)
        && history_html_by(view, delta, url, html, length);
}

bool tilefinch_view_reading_position(const TilefinchView *view, TilefinchReadingPosition *position)
{
    if (!active(view) || !position || view->load.status == TILEFINCH_NAV_LOADING) return false;
    ReadingPosition p = browser_engine_reading_position(view->engine);
    *position = (TilefinchReadingPosition){p.key, p.y, p.maximum};
    return p.key != 0;
}

bool tilefinch_view_resume_reading(TilefinchView *view, TilefinchReadingPosition position)
{
    return idle_navigation(view) && changed_page(view, browser_engine_resume_reading(
        view->engine, (ReadingPosition){position.key, position.y, position.maximum}));
}

void tilefinch_view_selection_end(TilefinchView *view)
{
    if (!view || !view->input.selection) return;
    budget_free(browser_engine_budget(view->engine), view->input.selection);
    view->input.selection = NULL;
    (void)changed_page(view, true);
}

bool tilefinch_view_selection_begin(TilefinchView *view, int x, int y)
{
    if (!idle_navigation(view) || x < 0 || x >= view->display.width || y < 0 || y >= view->display.height)
        return false;
    tilefinch_view_selection_end(view);
    view->input.selection = budget_malloc_category(browser_engine_budget(view->engine),
        BUDGET_CATEGORY_NAVIGATION, sizeof(PageSelection));
    if (!view->input.selection) return view_failure(view, TILEFINCH_OPERATION_VIEW,
        TILEFINCH_FAILURE_MEMORY, "not enough memory to select text");
    if (browser_engine_selection_begin(view->engine, view->input.selection, x, y)) return true;
    tilefinch_view_selection_end(view);
    return false;
}

bool tilefinch_view_selection_move(TilefinchView *view, TilefinchSelectionMove move)
{
    static const PageSelectionMove moves[] = { SELECT_PREVIOUS_WORD, SELECT_NEXT_WORD,
        SELECT_LINE_UP, SELECT_LINE_DOWN, SELECT_PREVIOUS_LETTER, SELECT_NEXT_LETTER, SELECT_ANCHOR };
    return active(view) && view->input.selection && (unsigned)move < sizeof(moves)/sizeof(*moves)
        && browser_engine_selection_move(view->engine, view->input.selection, moves[move]);
}

const TilefinchSelection *tilefinch_view_selection(TilefinchView *view, TilefinchFrame *frame)
{
    if (frame) *frame = (TilefinchFrame){0};
    if (!active(view) || !view->input.selection) return NULL;
    const PageSelection *s = view->input.selection;
    if (!browser_engine_selection_current(view->engine, s)) return NULL;
    if (frame) {
        if (browser_engine_render_frame_pending(view->engine)
            || !browser_engine_selection_render(view->engine, s)
            || !browser_engine_selection_current(view->engine, s)) return NULL;
        size_t count = 0;
        const uint16_t *pixels = browser_engine_framebuffer(view->engine, &count);
        if (!pixels || count != (size_t)view->display.width * view->display.height) return NULL;
        *frame = (TilefinchFrame){pixels, view->display.width, view->display.height, (size_t)view->display.width};
    }
    return &s->preview;
}

bool tilefinch_view_selection_preview(TilefinchView *view, TilefinchSelection *copy,
                                      TilefinchFrame *frame)
{
    if (!copy) return false;
    const TilefinchSelection *preview = tilefinch_view_selection(view, frame);
    if (!preview) return false;
    *copy = *preview;
    return true;
}

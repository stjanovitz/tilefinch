/* A leave question is a continuation of a user command, not an invitation
   to dispatch a second click. Keep only the resolved intent, in the same
   budget and single-use request slot as the other native services. */
struct DraftDeparture {
    enum { DRAFT_REQUEST, DRAFT_HTML, DRAFT_HISTORY, DRAFT_TAB } kind;
    int delta;
    bool record;
    BrowserTabAction tab;
    size_t index, length;
    const char *url, *html;
    const ControllerAction *link;
};

static bool hold_request(TilefinchView *, TilefinchEventKind, const ControllerAction *, int64_t);

static bool hold_departure(TilefinchView *v, DraftDeparture d)
{
    /* Only ordinary links, never a borrowed form body, can be held. */
    if (request_blocks_input(v) || (d.link && (d.link->external_body || d.link->body_length))) return false;
    size_t n = d.url ? strnlen(d.url, TILEFINCH_URL_CAPACITY) + 1 : 0;
    if (n > TILEFINCH_URL_CAPACITY || d.length > v->load.document_limit) return false;
    size_t align = _Alignof(ControllerAction);
    size_t link_offset = (sizeof(d) + align - 1u) & ~(align - 1u);
    size_t after_link = d.link ? link_offset + sizeof(*d.link) : sizeof(d);
    size_t bytes = after_link + n;
    if (d.length > SIZE_MAX - bytes) return false;
    Budget *budget = browser_engine_budget(v->engine);
    DraftDeparture *copy = budget_malloc_category(budget, BUDGET_CATEGORY_NAVIGATION,
                                                   bytes + d.length);
    if (!copy) {
        forget_request(v);
        return view_failure(v, TILEFINCH_OPERATION_NATIVE, TILEFINCH_FAILURE_MEMORY,
                            "cannot hold the departure; page kept open");
    }
    char *base = (char *) copy;
    char *next = base + sizeof(d);
    if (d.link) {
        d.link = memcpy(base + link_offset, d.link, sizeof(*d.link));
        next = base + after_link;
    }
    if (n) d.url = memcpy(next, d.url, n);
    if (d.html) d.html = memcpy(next + n, d.html, d.length);
    *copy = d;
    /* An accepted LINK can itself require a new DRAFT_LOSS ticket. */
    forget_request(v);
    if (!hold_request(v, TILEFINCH_EVENT_DRAFT_LOSS, NULL, 0)) {
        budget_free(budget, copy);
        return false;
    }
    v->native.draft = copy;
    return true;
}

static bool decline_departure(TilefinchView *v)
{
    v->failure = (TilefinchFailure){0};
    navigation_status(v, TILEFINCH_NAV_CANCELLED);
    return true;
}

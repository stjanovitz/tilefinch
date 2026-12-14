/* Resolve at dispatch, after any deferred departure approval. Never retain a
   host buffer or a history pointer across a mutation of the document. */
typedef enum { PAGE_NETWORK, PAGE_OPENED, PAGE_REFUSED } PageResult;

static PageResult resolve_page(TilefinchView *v, const char *url, int delta, bool record)
{
    const char *data = NULL;
    size_t bytes = 0;
    TilefinchTabSource source = v->load.tab_source
        ? v->load.tab_source(v->load.tab_user, url, &data, &bytes) : TILEFINCH_TAB_NETWORK;
    bool tab = v->tabs.transition.pending;
    if (source == TILEFINCH_TAB_NETWORK &&
        (!tab || (tilefinch_address_actions(TILEFINCH_LINK, url) & BROWSER_ACTION_OPEN_TAB)))
        return PAGE_NETWORK;

    unsigned char *file = NULL;
    Budget *budget = browser_engine_budget(v->engine);
    bool ready = source == TILEFINCH_TAB_HTML;
    if (source == TILEFINCH_TAB_FILE && data) {
        ready = tilefinch_platform_read_asset(budget, data, v->load.document_limit, &file, &bytes);
        data = (const char *)file;
    }
    bool opened = false;
    if (ready && check_html(v, data, bytes)) {
        if (tab) {
            browser_engine_suspend_style(v->engine, &v->load.suspended, v->load.normal_zoom);
            opened = browser_engine_commit_html(v->engine, url, data, bytes, false);
            if (opened) v->load.local_document = browser_engine_document_id(v->engine);
        } else if (delta) {
            char expected[TILEFINCH_URL_CAPACITY];
            if (strlen(url) < sizeof(expected)) {
                strcpy(expected, url);
                opened = commit_local_history(v, delta, expected, data, bytes);
            }
        } else opened = commit_local(v, url, data, bytes, record);
    } else if (!ready) {
        view_failure(v, TILEFINCH_OPERATION_LOCAL, TILEFINCH_FAILURE_UNAVAILABLE,
                     "local page could not be loaded");
    }
    budget_free(budget, file);
    /* Roll back a provisional tab even on refusal or a failed asset read. */
    if (tab) set_job_status(v, opened ? BROWSER_NAVIGATION_JOB_SUCCEEDED : BROWSER_NAVIGATION_JOB_FAILED);
    return opened ? PAGE_OPENED : PAGE_REFUSED;
}

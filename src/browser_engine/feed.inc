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
    engine->navigation.pending_navigation_referer[0] = 0;
    engine->navigation.pending_navigation_user_activated = false;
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
        clear_error(engine);
    }
    budget_free(ENGINE_MEMORY(engine), route);
    return status;
}

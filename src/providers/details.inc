static bool copy_result_label(lxb_dom_node_t *span, const char *class_name,
                              char *out, size_t capacity)
{
    size_t n = 0;
    const char *css = document_attribute(span, "class", &n);
    if (!css || n != strlen(class_name) || memcmp(css, class_name, n)) return false;
    const char *text = document_text_data(span->first_child, &n);
    if (!text || !n) return false;
    n = tilefinch_utf8_complete_prefix(text, n < capacity ? n : capacity - 1);
    for (size_t i = 0; i < n; i++)
        out[i] = (unsigned char)text[i] < 32u ? ' ' : text[i];
    out[n] = 0;
    return n != 0;
}

static lxb_dom_node_t *youtube_selected_details(BrowserEngine *engine, const char *url)
{
    if (!url || !browser_engine_input_ready(engine)
        || youtube_lite_route(site_host_page(engine)->page.document_url) != YOUTUBE_LITE_ROUTE_SEARCH
        || youtube_lite_route(url) != YOUTUBE_LITE_ROUTE_WATCH) return NULL;
    lxb_dom_node_t *link = controller_focused_node(site_host_controls(engine));
    size_t n = 0;
    const char *role = document_attribute(link, "class", &n);
    if (!role || n != 7u || memcmp(role, "details", 7u)) return NULL;
    const char *href = document_attribute(link, "href", &n);
    return href && n == strlen(url) && !memcmp(href, url, n) ? link : NULL;
}

bool browser_engine_youtube_preview_play(BrowserEngine *engine, ControllerAction *out)
{
    const char *url = browser_engine_pending_navigation_url(engine);
    if (!out || !youtube_selected_details(engine, url) || !youtube_watch_url_supported(url)
        || strlen(url) >= sizeof(out->url)) return false;
    memset(out, 0, sizeof(*out));
    out->type = CONTROLLER_ACTION_NAVIGATE;
    out->navigation_source = CONTROLLER_NAVIGATION_USER;
    out->prefer_native_media = true;
    strcpy(out->method, "GET");
    strcpy(out->url, url);
    return true;
}

bool browser_engine_youtube_details_summary(BrowserEngine *engine,
    const ControllerAction *action, char *title, size_t title_capacity,
    char *channel, size_t channel_capacity)
{
    if (!title || !channel || !title_capacity || !channel_capacity) return false;
    title[0] = channel[0] = 0;
    if (!browser_engine_input_ready(engine) || !action || browser_engine_navigation_pending(engine)
        || action->type != CONTROLLER_ACTION_NAVIGATE || action->prefer_native_media
        || action->navigation_source != CONTROLLER_NAVIGATION_USER) return false;
    lxb_dom_node_t *link = youtube_selected_details(engine, action->url);
    if (!link) return false;
    lxb_dom_node_t *info = link->prev ? link->prev->last_child : NULL;
    lxb_dom_node_t *heading = info ? info->first_child : NULL;
    if (!copy_result_label(heading, "title", title, title_capacity)) return false;
    (void)copy_result_label(heading->next, "meta channel", channel, channel_capacity);
    return true;
}

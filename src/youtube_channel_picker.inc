/* Native account-channel picker. The list is fetched only for this page.
   Neither service endpoints nor channel delegation IDs go into the DOM.
   A selected row is an ephemeral index in a cookie-bound provider cache. */
#define LITE_CHANNEL_CACHE "youtube-channel-picker"
#define LITE_CHANNEL_COUNT 16u
#define LITE_CHANNEL_CACHE_NS (UINT64_C(5) * 60u * UINT64_C(1000000000))

typedef struct {
    uint64_t stamp;
    uint64_t login;
    size_t count;
    struct {
        unsigned auth_user;
        char page_id[32];
        bool current;
        char name[128];
    } row[LITE_CHANNEL_COUNT];
} LiteChannelList;

static bool lite_span_literal(YoutubeLiteSpan value, const char *literal)
{
    size_t length = strlen(literal);
    return (size_t) (value.end - value.start) == length
        && memcmp(value.start, literal, length) == 0;
}

static bool lite_channel_flag(const YoutubeLiteSpan *object, const char *name,
                              const char *literal)
{
    YoutubeLiteSpan value;
    return youtube_lite_json_member(object, name, &value) && lite_span_literal(value, literal);
}

static bool lite_channel_list_receipt(const YoutubeLiteSpan *item, unsigned *auth_user,
                                      char *page_id, size_t page_id_size)
{
    YoutubeLiteSpan service, select, tokens, token, sign_in;
    if (!youtube_lite_json_member(item, "serviceEndpoint", &service)
        || !youtube_lite_json_member(&service, "selectActiveIdentityEndpoint", &select)
        || !youtube_lite_json_member(&select, "supportedTokens", &tokens)) return false;
    const char *cursor = NULL;
    for (unsigned index = 0; index < 8u && youtube_lite_array_next(&tokens, &cursor, &token); index++) {
        if (!youtube_lite_json_member(&token, "accountSigninToken", &sign_in)) continue;
        char link[768], url[800];
        if (!youtube_lite_member_string(&sign_in, "signinUrl", link, sizeof(link), false)) return false;
        int n = snprintf(url, sizeof(url), "%s%s", link[0] == '/' ? "https://www.youtube.com" : "", link);
        TilefinchUrl parsed;
        char account[4];
        if (n <= 0 || (size_t) n >= sizeof(url) || !tilefinch_url_parse(url, &parsed)
            || !(tilefinch_url_same_origin(url, "https://www.youtube.com/")
                 || tilefinch_url_same_origin(url, "https://m.youtube.com/"))
            || !lite_path_is(&parsed, "/signin")
            || !youtube_lite_query_value(url, "authuser", account, sizeof(account))
            || !lite_decimal_id(account)) return false;
        unsigned long value = strtoul(account, NULL, 10);
        if (value > 99u) return false;
        /* An absent pageid selects the Google identity itself. If the
           service did supply one, reject malformed or truncated values. */
        YoutubeQueryField field;
        const char *at = parsed.value + parsed.query_offset;
        const char *end = at + parsed.query_length;
        page_id[0] = '\0';
        while (youtube_query_next(&at, end, &field)) {
            if (!youtube_query_field_is(&field, "pageid")) continue;
            if (!youtube_lite_query_value(url, "pageid", page_id, page_id_size)
                || (page_id[0] && !lite_decimal_id(page_id))) return false;
            break;
        }
        *auth_user = (unsigned) value;
        return true;
    }
    return false;
}

static TilefinchRequestContext lite_channel_cache_context(void)
{
    return youtube_lite_primary_context("https://m.youtube.com/", "https://m.youtube.com/");
}

static bool lite_channel_pick(YoutubeLiteLoadJob *job, const char *initiator, bool user_activated)
{
    char pick[32];
    TilefinchUrl parsed;
    if (!tilefinch_url_parse(job->url, &parsed)) return false;
    YoutubeQueryField field;
    const char *at = parsed.value + parsed.query_offset;
    const char *end = at + parsed.query_length;
    bool picking = false;
    while (youtube_query_next(&at, end, &field))
        if (youtube_query_field_is(&field, "pick")) { picking = true; break; }
    if (!picking) return true;
    if (!user_activated || initiator == NULL || strcmp(initiator, YOUTUBE_LITE_CHANNELS_URL) != 0
        || !youtube_lite_query_value(job->url, "pick", pick, sizeof(pick))) return false;
    char *separator = strchr(pick, '.');
    if (separator == NULL) return false;
    *separator++ = '\0';
    if (!lite_decimal_id(pick) || !lite_decimal_id(separator)) return false;
    unsigned long row = strtoul(separator, NULL, 10);
    TilefinchRequestContext context = lite_channel_cache_context();
    BrowserSiteAdapterDocumentCacheView view;
    LiteChannelList list;
    if (!browser_session_site_adapter_document_cache_get(job->session, LITE_CHANNEL_CACHE,
            YOUTUBE_LITE_CHANNELS_URL, 0, &context, tilefinch_platform_monotonic_time_ns(),
            LITE_CHANNEL_CACHE_NS, &view) || view.length != sizeof(list)) return false;
    memcpy(&list, view.data, sizeof(list));
    if (list.login != job->chooser_login || list.stamp != strtoull(pick, NULL, 10)
        || row >= list.count || row >= LITE_CHANNEL_COUNT) return false;
    job->chooser_target = (BrowserProviderChannel) {
        .login = list.login, .auth_user = list.row[row].auth_user
    };
    memcpy(job->chooser_target.page_id, list.row[row].page_id, sizeof(job->chooser_target.page_id));
    return true;
}

static YoutubeLiteLoadStatus lite_channels_document(YoutubeLiteLoadJob *job,
    const LiteChannelList *list, const char *notice)
{
    YoutubeLiteHtml html = {.budget = job->budget,
        .channel_switching = job->session->provider_channel_switching};
    bool ok = youtube_lite_html_header(&html, "", "YouTube", false, job->compact_results,
        youtube_lite_session_signed_in(job->session), LITE_PAGE_PLAIN, NULL)
        && youtube_lite_html_ui_markup(&html, "<h1>{{Switch account}}</h1>");
    if (notice != NULL) ok = ok && youtube_lite_html_ui_markup(&html, "<p class=empty>")
        && youtube_lite_html_ui_markup(&html, notice) && youtube_lite_html_text(&html, "</p>");
    for (size_t i = 0; ok && list != NULL && i < list->count; i++) {
        if (list->row[i].current)
            ok = youtube_lite_html_ui_markup(&html, "<p><strong>{{Active}}: ")
                && youtube_lite_html_escape(&html, list->row[i].name)
                && youtube_lite_html_text(&html, "</strong></p>");
        else
            ok = youtube_lite_html_format(&html, "<p><a id=yt-channel-%u class=comments-link href=\""
                YOUTUBE_LITE_CHANNELS_URL "&amp;pick=%llu.%u\">", (unsigned) i,
                (unsigned long long) list->stamp, (unsigned) i)
                && youtube_lite_html_escape(&html, list->row[i].name)
                && youtube_lite_html_text(&html, "</a></p>");
    }
    if (list == NULL && notice != NULL && job->chooser_login != 0)
        ok = ok && youtube_lite_html_ui_markup(&html, "<p><a id=yt-channel-retry autofocus class=comments-link href=\""
            YOUTUBE_LITE_CHANNELS_URL "\">{{Try again}}</a></p>");
    ok = ok && youtube_lite_html_ui_markup(&html, job->chooser_login != 0
        ? "<p><a class=comments-link href=\"" YOUTUBE_LITE_ACCOUNT_CHOOSER_URL "\">"
          "{{Switch account}} (Google)</a></p></main></body></html>"
        : "<p><a class=comments-link href=\"" YOUTUBE_LITE_SIGNIN_HTML_URL "\">"
          "{{Sign in}}</a></p></main></body></html>");
    if (!ok || html.failed) {
        budget_free(job->budget, html.data);
        lite_load_job_fail(job, "YouTube channel picker exceeded its memory bound");
        return job->status;
    }
    job->document = (YoutubeLiteDocument) {.budget = job->budget, .html = html.data,
        .html_length = html.length, .route = job->route,
        .result_count = list != NULL ? list->count : 0u};
    return job->status = YOUTUBE_LITE_LOAD_SUCCEEDED;
}

static YoutubeLiteLoadStatus lite_channels_response(YoutubeLiteLoadJob *job,
                                                     const FetchResult *result)
{
    /* Fixed stage codes only: a screenshot can identify a failing step
       without including service responses or channel identifiers. */
    const char *failure = job->chooser_target.login
        ? "{{Not confirmed. Select again to retry.}}" : "{{The page could not be read}} (C3)";
    if (!job->session->provider_channel_switching)
        return lite_channels_document(job, NULL, NULL);
    if (result->data == NULL || result->length > LITE_CHANNEL_RESPONSE_BYTES
        || result->status_code != 200
        || !tilefinch_url_same_origin(result->effective_url, "https://m.youtube.com/")
        || job->chooser_login != youtube_lite_session_login_identity(job->session))
        return lite_channels_document(job, NULL, failure);
    const char *data = result->data, *end = data + result->length;
    if (result->length >= 4u && memcmp(data, ")]}'", 4u) == 0) data += 4u;
    YoutubeLiteSpan root, wrapper, context;
    if (!youtube_lite_json_span(youtube_lite_json_space(data, end), end, &root)
        || youtube_lite_json_space(root.end, end) != end) return lite_channels_document(job, NULL, failure);
    if (youtube_lite_json_member(&root, "data", &wrapper)) root = wrapper;
    if (!youtube_lite_json_member(&root, "responseContext", &context)
        || !youtube_lite_feed_authenticated(&context))
        return lite_channels_document(job, NULL, "{{Not confirmed. Select again to retry.}} (C4)");

    LiteChannelList list = {.stamp = tilefinch_platform_monotonic_time_ns(), .login = job->chooser_login};
    BrowserProviderChannel authority = job->chooser_target.login
        ? job->chooser_target : youtube_lite_request_channel(job->session, &job->identity);
    YoutubeLiteSpan item;
    const char *cursor = NULL;
    size_t selected = 0u;
    bool verified = false;
    for (unsigned visited = 0; visited < 128u
         && youtube_lite_json_key(&root, "accountItem", cursor, &item); visited++) {
        cursor = item.end;
        unsigned account = 0;
        char page_id[32];
        if (lite_channel_flag(&item, "isDisabled", "true")
            || !lite_channel_list_receipt(&item, &account, page_id, sizeof(page_id))
            || account != authority.auth_user) continue;
        bool current = lite_channel_flag(&item, "isSelected", "true");
        if (current) {
            selected++;
            verified = strcmp(page_id, authority.page_id) == 0;
        }
        size_t i = list.count;
        if (i == LITE_CHANNEL_COUNT
            || !youtube_lite_text_runs(&item, "accountName", list.row[i].name, sizeof(list.row[i].name))
            || !list.row[i].name[0]) continue;
        /* Distinguish channels which have the same display name. */
        char handle[64] = {0};
        size_t used = strlen(list.row[i].name);
        if (youtube_lite_text_runs(&item, "channelHandle", handle, sizeof(handle))
            && handle[0] == '@' && strlen(handle) + 3u < sizeof(list.row[i].name) - used)
            (void) snprintf(list.row[i].name + used, sizeof(list.row[i].name) - used,
                            " (%s)", handle);
        list.row[i].auth_user = account;
        strcpy(list.row[i].page_id, page_id);
        list.row[i].current = current;
        list.count++;
    }
    if (job->chooser_target.login) {
        if (selected != 1u || !verified) return lite_channels_document(job, NULL, failure);
        if (!youtube_lite_build_document_with_comments_decoded(job->budget, "https://www.youtube.com/",
                NULL, 0, NULL, 0, &job->document, job->error, sizeof(job->error), NULL, 0,
                true, true)) {
            lite_load_job_fail(job, "Could not load YouTube after verifying the channel");
            return job->status;
        }
        job->document.channel = job->chooser_target;
        return job->status = YOUTUBE_LITE_LOAD_SUCCEEDED;
    }
    TilefinchRequestContext cache_context = lite_channel_cache_context();
    if (list.count == 0u || selected != 1u)
        return lite_channels_document(job, NULL, "{{No entries were returned. Sign in or try again.}} (C5)");
    if (!list.stamp
        || !browser_session_site_adapter_document_cache_put(job->session, LITE_CHANNEL_CACHE,
            YOUTUBE_LITE_CHANNELS_URL, 0, &cache_context, &list, sizeof(list), 0, list.count,
            200, NULL, NULL, list.stamp)) return lite_channels_document(job, NULL, "{{Error}} (C6)");
    return lite_channels_document(job, &list, NULL);
}

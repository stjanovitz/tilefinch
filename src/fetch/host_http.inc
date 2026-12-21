/* Owner-thread HTTP backend for embedded hosts. It supplies a single
   response at a time, never a final URL or a pre-authorized redirect. */
typedef struct {
    void *handle;
    bool headers;
} HostTransfer;

static void host_close(HostTransfer *transfer)
{
    if (transfer->handle)
        tilefinch_host_scope->http.close(tilefinch_host_scope->user, transfer->handle);
    *transfer = (HostTransfer){0};
}

static bool host_open(HostTransfer *transfer, WriteContext *writer, long timeout)
{
    FetchHopState *hop = writer->hop;
    const FetchRequest *r = hop->base;
    struct curl_slist *list = NULL;
    const char *fields[128];
    size_t count = 0;
    bool ok = fetch_hop_configure_cookie(NULL, hop, r, !hop->redirects)
        && append_request_headers(hop->budget, &list, r, hop->url,
            hop->origin, hop->fetch_site, hop->cookie_header, hop->extra_headers,
            hop->body_enabled, hop->client_hints_tainted, writer->diagnostic_mobile_safari)
        && hop_add_named_header(hop->budget, &list, "Referer", hop->referer)
        && hop_add_named_header(hop->budget, &list, "User-Agent",
            fetch_effective_user_agent(&(FetchRequest){.user_agent = hop->user_agent},
                                       writer->diagnostic_mobile_safari));
    for (struct curl_slist *p = list; ok && p; p = p->next) {
        if (count == sizeof(fields)/sizeof(*fields)) ok = false;
        else fields[count++] = p->data;
    }
    if (ok) {
        TilefinchHttpRequest request = {
            .url = hop->url, .method = hop->method, .timeout_ms = timeout,
            .headers = fields, .header_count = count,
            .maximum_bytes = writer->maximum_bytes,
            .body = r && hop->body_enabled ? r->body : NULL,
            .body_length = r && hop->body_enabled ? r->body_length : 0,
            .public_only = hop->private_network.required,
            .raw_gzip = r && r->raw_gzip_encoding
        };
        transfer->handle = tilefinch_host_scope->http.open(
            tilefinch_host_scope->user, &request);
    }
    while (list) {
        struct curl_slist *next = list->next;
        budget_free(hop->budget, list);
        list = next;
    }
    return transfer->handle != NULL;
}

static CURLcode host_headers(WriteContext *w, unsigned status, char *data, size_t length)
{
    if (status < 200 || status > 599 || memchr(data, 0, length)) return CURLE_WEIRD_SERVER_REPLY;
    char line[32];
    int n = snprintf(line, sizeof(line), "HTTP/1.1 %u\r\n", status);
    if (fetch_receive_header(line, 1, n, w) != (size_t)n) return CURLE_WRITE_ERROR;
    fetch_write_context_set_effective_url(w, w->hop->url);
    for (size_t at = 0; at < length;) {
        char *field = data + at;
        char *end = memchr(field, '\n', length - at);
        size_t bytes = end ? (size_t)(end - field) + 1 : length - at;
        size_t len = bytes - (end != NULL);
        if (len && field[len-1] == '\r') --len;
        char *colon = memchr(field, ':', len);
        if (!colon || colon == field || memchr(field, '\r', len)) return CURLE_WEIRD_SERVER_REPLY;
        for (char *p = field; p < colon; ++p)
            if (!fetch_header_name_character((unsigned char)*p)) return CURLE_WEIRD_SERVER_REPLY;
        if (fetch_receive_header(field, 1, bytes, w) != bytes) return CURLE_WRITE_ERROR;
        at += bytes;
    }
    const FetchRequest *request = w->hop->base;
    if (status >= 400 && !(request && request->allow_http_errors))
        return CURLE_HTTP_RETURNED_ERROR;
    return fetch_receive_header("\r\n", 1, 2, w) == 2 ? CURLE_OK : CURLE_WRITE_ERROR;
}

/* One call per scheduler turn. Synchronous callers also have a finite
   poll count, even with a stalled host clock. */
static CURLcode host_poll(HostTransfer *t, WriteContext *w, unsigned wait_ms)
{
    if (w->cancel && w->cancel(w->cancel_opaque)) {
        w->cancelled = true;
        return CURLE_ABORTED_BY_CALLBACK;
    }
    long time = fetch_hop_remaining_ms(w->hop);
    if (time <= 0) return CURLE_OPERATION_TIMEDOUT;
    if (!t->handle && !host_open(t, w, time)) return CURLE_COULDNT_CONNECT;
    size_t capacity = t->headers ? 16384u : 32768u;
    if (t->headers && w->pump_bytes_remaining && capacity > *w->pump_bytes_remaining)
        capacity = *w->pump_bytes_remaining;
    if (!capacity || (t->headers && w->pump_callbacks_remaining && !*w->pump_callbacks_remaining))
        return CURLE_AGAIN;
    Budget *budget = w->hop->budget;
    char *data = budget_malloc_category(budget, BUDGET_CATEGORY_RESOURCE, capacity + 1);
    if (!data) {
        w->allocation_failed = true;
        return CURLE_OUT_OF_MEMORY;
    }
    size_t n = 0;
    unsigned status = 0;
    TilefinchHttpState state = tilefinch_host_scope->http.read(
        tilefinch_host_scope->user, t->handle, data, capacity, &n,
        &status, wait_ms > (unsigned long)time ? (unsigned)time : wait_ms);
    CURLcode code = CURLE_RECV_ERROR;
    if (n <= capacity) {
        data[n] = 0;
        if (state == TILEFINCH_HTTP_WAIT && !n) code = CURLE_AGAIN;
        else if (state == TILEFINCH_HTTP_HEADERS && !t->headers) {
            code = host_headers(w, status, data, n);
            t->headers = true;
            if (code == CURLE_OK && !w->redirect_response) code = CURLE_AGAIN;
        } else if (state == TILEFINCH_HTTP_DATA && t->headers && n) {
            code = fetch_receive_data(data, 1, n, w) == n ? CURLE_AGAIN : CURLE_WRITE_ERROR;
        } else if (state == TILEFINCH_HTTP_DONE && t->headers && !n) code = CURLE_OK;
    }
    budget_free(budget, data);
    return code;
}

static CURLcode host_perform(WriteContext *w)
{
    HostTransfer transfer = {0};
    CURLcode result = CURLE_AGAIN;
    for (unsigned i = 0; i < 65536 && result == CURLE_AGAIN; ++i)
        result = host_poll(&transfer, w, 10);
    host_close(&transfer);
    return result == CURLE_AGAIN ? CURLE_OPERATION_TIMEDOUT : result;
}

/* Transport callbacks run on the owner thread with the requesting context
   selected. Leave scope.user alone: it also belongs to the host filesystem. */
typedef struct {
    Budget *budget;
    const TilefinchAppAsset *asset;
    size_t offset;
    bool headers;
} AppTransfer;

static bool app_path(const char *path)
{
    if (!path || *path != '/' || strnlen(path, 256) >= 256) return false;
    const char *part = path + 1;
    for (const char *p = part; ; ++p) {
        if (*p == '/' || !*p) {
            if (p == part || (p - part == 1 && *part == '.') ||
                (p - part == 2 && !memcmp(part, "..", 2))) return false;
            if (!*p) return true;
            part = p + 1;
        } else if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                     (*p >= '0' && *p <= '9') || strchr("-._~", *p))) return false;
    }
}

static bool app_type(const char *type)
{
    if (!type || strnlen(type, 96) >= 96) return false;
    size_t a = strspn(type, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.+-");
    if (!a || type[a] != '/') return false;
    const char *sub = type + a + 1;
    return *sub && !sub[strspn(sub, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.+-")];
}

static const TilefinchAppAsset *app_find(const TilefinchAppConfig *app, const char *path)
{
    if (!strcmp(path, "/")) path = "/index.html";
    for (size_t i = 0; i < app->count; ++i)
        if (!strcmp(path, app->assets[i].path)) return &app->assets[i];
    return NULL;
}

const TilefinchAppConfig *tf_active_app(void)
{
    return selected && selected->app.count ? &selected->app : NULL;
}

/* Each class starts with a burst and regains one report per refill period
   of stepped time. Errors and failures have their own allowance, so chatty
   logging cannot starve them. Skipped reports are announced, as one report
   of the same class, before the next one that gets through. */
void tf_app_report(TilefinchAppDiagnostic kind, const char *text)
{
    const TilefinchAppConfig *app = tf_active_app();
    if (!app) return;
    if ((unsigned)kind <= TILEFINCH_APP_LIMIT && selected->diagnostics[kind] != UINT64_MAX)
        ++selected->diagnostics[kind];
    if (!app->report) return;
    bool error = kind >= TILEFINCH_APP_ERROR;
    TfAllowance *a = &selected->reports[error];
    unsigned burst = error ? TILEFINCH_APP_ERROR_BURST : TILEFINCH_APP_LOG_BURST;
    unsigned period = error ? TILEFINCH_APP_ERROR_REFILL_MS : TILEFINCH_APP_LOG_REFILL_MS;
    uint64_t now = selected->report_clock, gained = (now - a->stamp) / period;
    if (a->tokens == burst || gained >= burst - a->tokens) {
        a->tokens = burst;
        a->stamp = now;
    } else {
        a->tokens += (unsigned)gained;
        a->stamp += gained * period;
    }
    if (!a->tokens) {
        if (a->skipped < UINT_MAX) ++a->skipped;
        return;
    }
    --a->tokens;
    if (a->skipped) {
        char note[64];
        snprintf(note, sizeof(note), "%u %s reports skipped", a->skipped, error ? "error" : "log");
        a->skipped = 0;
        app->report(app->user, error ? TILEFINCH_APP_ERROR : TILEFINCH_APP_WARNING, note);
    }
    app->report(app->user, kind, text);
}

static void *app_decline(const TilefinchAppConfig *app, TilefinchAppDiagnostic kind,
                         const char *message)
{
    (void)app;
    tf_app_report(kind, message);
    return NULL;
}

static void *app_open(void *user, const TilefinchHttpRequest *r)
{
    (void)user;
    const TilefinchAppConfig *app = tf_active_app();
    if (!app) return NULL;
    if (strncmp(r->url, TILEFINCH_APP_ORIGIN "/", sizeof(TILEFINCH_APP_ORIGIN)) ||
        r->body_length || (strcmp(r->method, "GET") && strcmp(r->method, "HEAD")))
        return app_decline(app, TILEFINCH_APP_BLOCKED, "outside bundle or unsupported method");
    const char *name = r->url + sizeof(TILEFINCH_APP_ORIGIN) - 1;
    char path[256];
    size_t n = strcspn(name, "?#");
    if (n >= sizeof(path)) return app_decline(app, TILEFINCH_APP_LIMIT, "asset path too long");
    memcpy(path, name, n);
    path[n] = 0;
    if (n != 1 && !app_path(path))
        return app_decline(app, TILEFINCH_APP_BLOCKED, "invalid asset path");
    const TilefinchAppAsset *asset = app_find(app, path);
    if (!asset) return app_decline(app, TILEFINCH_APP_MISSING, path);
    bool head = !strcmp(r->method, "HEAD");
    if (!head && asset->size > r->maximum_bytes)
        return app_decline(app, TILEFINCH_APP_LIMIT, path);
    Budget *budget = &selected->budget;
    AppTransfer *t = budget_malloc_category(budget, BUDGET_CATEGORY_RESOURCE, sizeof(*t));
    if (!t) return app_decline(app, TILEFINCH_APP_LIMIT, path);
    *t = (AppTransfer){budget, asset, head ? asset->size : 0, false};
    return t;
}

static TilefinchHttpState app_read(void *user, void *handle, void *data, size_t capacity,
    size_t *written, unsigned *status, unsigned wait)
{
    (void)user; (void)wait;
    AppTransfer *t = handle;
    const TilefinchAppAsset *a = t->asset;
    *written = 0;
    if (!t->headers) {
        int n = snprintf(data, capacity, "Content-Type: %s\r\nContent-Length: %zu\r\n",
                         a->type, a->size);
        if (n < 0 || (size_t)n >= capacity) return TILEFINCH_HTTP_ERROR;
        *written = (size_t)n;
        *status = 200;
        t->headers = true;
        return TILEFINCH_HTTP_HEADERS;
    }
    size_t n = a->size - t->offset;
    if (!n) return TILEFINCH_HTTP_DONE;
    if (!capacity) return TILEFINCH_HTTP_WAIT;
    if (n > capacity) n = capacity;
    memcpy(data, (const unsigned char *)a->data + t->offset, n);
    t->offset += n;
    *written = n;
    return TILEFINCH_HTTP_DATA;
}

static void app_close(void *user, void *handle)
{
    (void)user;
    AppTransfer *t = handle;
    budget_free(t->budget, t);
}

static bool app_valid(const TilefinchAppConfig *app)
{
    if (!app || app->struct_size != sizeof(*app) || !app->assets || !app->count ||
        app->count > TILEFINCH_APP_MAX_ASSETS) return false;
    size_t remaining = TILEFINCH_APP_MAX_BYTES;
    for (size_t i = 0; i < app->count; ++i) {
        const TilefinchAppAsset *a = &app->assets[i];
        if (!app_path(a->path) || !app_type(a->type) || !a->data ||
            a->size > remaining) return false;
        remaining -= a->size;
        for (size_t j = 0; j < i; ++j)
            if (!strcmp(a->path, app->assets[j].path)) return false;
    }
    const TilefinchAppAsset *entry = app_find(app, "/");
    return entry && !strcmp(entry->type, "text/html") && entry->size &&
        !memchr(entry->data, 0, entry->size);
}

TilefinchContext *tilefinch_app_context_create(size_t bytes, const TilefinchHostServices *host,
                                              const TilefinchAppConfig *app)
{
    if (!app_valid(app)) return NULL;
    TilefinchContext *ctx = tilefinch_bridge_context_create(bytes, host);
    if (ctx) {
        ctx->app = *app;
        ctx->reports[0].tokens = TILEFINCH_APP_LOG_BURST;
        ctx->reports[1].tokens = TILEFINCH_APP_ERROR_BURST;
        ctx->scope.http = (TilefinchHttpTransport){app_open, app_read, app_close};
    }
    return ctx;
}

bool tilefinch_view_launch_app(TilefinchView *v, const TilefinchBridgeConfig *bridge)
{
    if (!active(v) || !v->context || !v->context->app.count) return false;
    const TilefinchAppAsset *entry = app_find(&v->context->app, "/");
    return launch_html(v, TILEFINCH_APP_ORIGIN "/", entry->data, entry->size, bridge);
}

bool tf_offline_context(void)
{
    return selected && (selected->scope.http.open == offline_open ||
                        selected->scope.http.open == app_open);
}

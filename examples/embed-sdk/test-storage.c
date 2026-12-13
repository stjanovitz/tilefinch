#include <tilefinch/embed.h>
#include <stdio.h>
#include <string.h>

#define CHECK(e) do { if (!(e)) { fprintf(stderr, "line %d: %s\n", __LINE__, #e); return 1; } } while (0)

/* No backing directory or real transport. The store outlives its contexts. */
enum { SLOTS = 16 };
typedef struct {
    char path[512];
    unsigned char bytes[65536];
    size_t length;
    bool directory;
} File;
typedef struct {
    File files[SLOTS];
    unsigned handles, requests, closed, stage, queries;
    bool resume, refuse_write, low_space;
    const char *refuse_rename;
} Store;

static File *find(Store *s, const char *path)
{
    if (!strcmp(path, "memory:/alias")) path = "memory:/downloads";
    for (unsigned i = 0; i < SLOTS; i++)
        if (!strcmp(s->files[i].path, path)) return &s->files[i];
    return NULL;
}

static TilefinchStoreKind info(void *ctx, const char *path, uint64_t *length, uint64_t *identity)
{
    Store *s = ctx;
    File *f = find(s, path);
    if (!f) return TILEFINCH_STORE_MISSING;
    *identity = (uint64_t)(f - s->files) + 1;
    *length = f->length;
    return f->directory ? TILEFINCH_STORE_DIRECTORY : TILEFINCH_STORE_FILE;
}

static File *create(Store *s, const char *path, bool directory)
{
    File *f = find(s, "");
    if (!f || strlen(path) >= sizeof(f->path) || find(s, path)) return NULL;
    strcpy(f->path, path);
    f->length = 0;
    f->directory = directory;
    return f;
}

static bool make_directory(void *ctx, const char *path)
{
    return create(ctx, path, true) != NULL;
}

static void *open_file(void *ctx, const char *path, const char *mode)
{
    Store *s = ctx;
    File *f = find(s, path);
    if (!f && mode[0] != 'r') f = create(s, path, false);
    if (!f || f->directory) return NULL;
    if (mode[0] == 'w') f->length = 0;
    s->handles++;
    return f;
}

static size_t read_file(void *ctx, void *handle, uint64_t offset, void *dst, size_t cap)
{
    (void)ctx;
    File *f = handle;
    if (offset >= f->length) return 0;
    if (cap > f->length - offset) cap = f->length - offset;
    memcpy(dst, f->bytes + offset, cap);
    return cap;
}

static bool write_file(void *ctx, void *handle, uint64_t offset, const void *src, size_t n)
{
    Store *s = ctx;
    File *f = handle;
    if (s->refuse_write) {
        s->refuse_write = false;
        return false;
    }
    if (offset > f->length || n > sizeof(f->bytes) - offset) return false;
    memcpy(f->bytes + offset, src, n);
    if (n > f->length - offset) f->length = offset + n;
    return true;
}

static bool close_file(void *ctx, void *handle)
{
    (void)handle;
    return ((Store *)ctx)->handles-- != 0;
}

static bool remove_file(void *ctx, const char *path)
{
    File *f = find(ctx, path);
    if (!f) return false;
    f->path[0] = 0;
    return true;
}

static bool rename_file(void *ctx, const char *from, const char *to)
{
    Store *s = ctx;
    File *f = find(s, from);
    if (!f || strlen(to) >= sizeof(f->path)) return false;
    if (s->refuse_rename && !strcmp(to, s->refuse_rename)) {
        s->refuse_rename = NULL;
        return false;
    }
    (void)remove_file(ctx, to);
    strcpy(f->path, to);
    return true;
}

static bool next(void *ctx, const char *dir, uint64_t *cursor, char *name, size_t cap)
{
    Store *s = ctx;
    size_t n = strlen(dir);
    if (!cap) return false;
    *name = 0;
    while (*cursor < SLOTS) {
        const char *p = s->files[(*cursor)++].path;
        if (strncmp(p, dir, n) || p[n] != '/' || strchr(p+n+1, '/')) continue;
        if (strlen(p+n+1) >= cap) return false;
        strcpy(name, p+n+1);
        break;
    }
    return true;
}

static bool free_space(void *ctx, const char *dir, uint64_t *available)
{
    Store *s = ctx;
    File *f = find(s, dir);
    if (!f || !f->directory) return false;
    s->queries++;
    *available = s->low_space ? 0 : 1u << 30;
    return true;
}

static void *start(void *ctx, const TilefinchHttpRequest *r)
{
    Store *s = ctx;
    if (strcmp(r->method, "GET") || strcmp(r->url, "https://local.test/book.zip")
        || s->requests != s->closed) return NULL;
    bool range = false, validator = false;
    for (size_t i = 0; i < r->header_count; i++) {
        if (!strcmp(r->headers[i], "Range: bytes=4-")) range = true;
        if (!strcmp(r->headers[i], "If-Range: \"v1\"")) validator = true;
    }
    s->resume = range && validator;
    s->stage = 0;
    s->requests++;
    return s;
}

static TilefinchHttpState pull(void *ctx, void *handle, void *data, size_t cap,
                               size_t *n, unsigned *status, unsigned wait)
{
    Store *s = ctx;
    (void)wait;
    if (ctx != handle) return TILEFINCH_HTTP_ERROR;
    /* Leave the first response open until the client cancels or pauses it. */
    if (s->stage == 2) return s->resume ? TILEFINCH_HTTP_DONE : TILEFINCH_HTTP_WAIT;
    const char *body = s->resume ? "efgh" : "abcd";
    const char *headers = s->resume
        ? "Content-Length: 4\nContent-Range: bytes 4-7/8\nETag: \"v1\"\n"
        : "Content-Length: 8\nETag: \"v1\"\n";
    const char *chunk = s->stage ? body : headers;
    *status = s->resume ? 206 : 200;
    *n = strlen(chunk);
    if (*n > cap) return TILEFINCH_HTTP_ERROR;
    memcpy(data, chunk, *n);
    return s->stage++ ? TILEFINCH_HTTP_DATA : TILEFINCH_HTTP_HEADERS;
}

static void finish(void *ctx, void *handle)
{
    if (ctx == handle) ((Store *)ctx)->closed++;
}

static int teardown(TilefinchView *v, TilefinchContext *ctx, Store *s)
{
    TilefinchMemory m;
    CHECK(tilefinch_view_destroy(v));
    CHECK(tilefinch_context_memory(ctx, &m) && !m.current_bytes && !m.views);
    CHECK(tilefinch_context_destroy(ctx));
    CHECK(!s->handles && s->requests == s->closed);
    return 0;
}

int main(void)
{
    static Store s;
    const char *records = "memory:/records", *tabs = "memory:/tabs", *dir = "memory:/downloads";
    const char *url = "https://local.test/page";
    const char html[] = "<a href='/book.zip' download>Save</a>";
    TilefinchStorage io = {sizeof(io), info, open_file, read_file, write_file, close_file,
                           make_directory, remove_file, rename_file, NULL, free_space};
    TilefinchHostServices host = {.struct_size = sizeof(host), .context = &s, .storage = &io, .http = {start, pull, finish}};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.handle_downloads = true;
    CHECK(!tilefinch_context_create(16u<<20, &host));
    io.next = next;
    cfg.context = tilefinch_context_create(16u<<20, &host);
    CHECK(cfg.context);
    io.read = NULL; /* The context owns a copy of the callback table. */
    TilefinchView *v = tilefinch_view_create(&cfg, NULL, 0);
    File *asset = create(&s, "memory:/page", false);
    CHECK(asset && write_file(&s, asset, 0, html, sizeof(html)-1));
    CHECK(v && tilefinch_view_load_html_file(v, url, asset->path));
    CHECK(tilefinch_view_open_profile(v, NULL) && tilefinch_view_bookmark(v, url, "Story"));
    CHECK(tilefinch_view_save_profile(v, records) && find(&s, records));
    size_t index;
    CHECK(tilefinch_view_queue_url(v, "https://local.test/later", &index) && index == 1);
    CHECK(tilefinch_view_save_tabs(v, tabs) && find(&s, tabs));
    /* Refuse one publication after staging, then one write during staging.
       Neither failure should strand scratch objects or replace the saved data. */
    CHECK(tilefinch_view_bookmark(v, "https://local.test/new", "Unsaved"));
    s.refuse_rename = records;
    CHECK(!tilefinch_view_save_profile(v, records) && !s.refuse_rename);
    CHECK(find(&s, records) && !find(&s, "memory:/records.tmp"));
    CHECK(tilefinch_view_queue_url(v, "https://local.test/new", &index) && index == 2);
    s.refuse_write = true;
    CHECK(!tilefinch_view_save_tabs(v, tabs) && !s.refuse_write);
    CHECK(find(&s, tabs) && !find(&s, "memory:/tabs.tmp"));
    CHECK(!teardown(v, cfg.context, &s));

    io.read = read_file;
    cfg.context = tilefinch_context_create(16u<<20, &host);
    CHECK(cfg.context);
    v = tilefinch_view_create(&cfg, NULL, 0);
    CHECK(v && tilefinch_view_open_profile(v, records));
    TilefinchPageRecord record;
    CHECK(tilefinch_view_bookmarks(v, &record, 1) == 1 && !strcmp(record.title, "Story"));
    char path[TILEFINCH_URL_CAPACITY];
    CHECK(tilefinch_view_session_target(v, tabs, path, sizeof(path)) && !strcmp(path, url));
    CHECK(tilefinch_view_load_html(v, url, html, sizeof(html)-1));
    CHECK(tilefinch_view_restore_tabs(v, tabs));
    TilefinchTab rows[2];
    CHECK(tilefinch_view_tabs(v, rows, 2) == 2 && rows[0].active && !rows[1].active);
    CHECK(make_directory(&s, dir) && tilefinch_view_open_downloads(v, dir));
    TilefinchView *peer = tilefinch_view_create(&cfg, NULL, 0);
    CHECK(peer && !tilefinch_view_open_downloads(peer, "memory:/alias"));
    CHECK(tilefinch_view_destroy(peer));
    CHECK(tilefinch_view_focus(v, true));
    TilefinchDownload row;
    uint32_t id;
    /* A space refusal, an active cancellation, then a pause across restart. */
    for (unsigned pass = 0; pass < 3; pass++) {
        TilefinchEvent e;
        CHECK(tilefinch_view_activate(v) && tilefinch_view_poll_event(v, &e));
        CHECK(e.kind == TILEFINCH_EVENT_DOWNLOAD && tilefinch_view_queue_download(v, e.request_id, &id));
        s.low_space = pass == 0;
        CHECK(tilefinch_view_start_download(v, id));
        for (unsigned i = 0; i < 128; i++) {
            tilefinch_view_step(v, 16);
            CHECK(tilefinch_view_downloads(v, &row, 1) == 1);
            if (row.state != TILEFINCH_DOWNLOAD_ACTIVE || row.received) break;
        }
        CHECK(!s.resume && s.requests == pass + 1);
        if (s.low_space) {
            CHECK(s.queries && row.state == TILEFINCH_DOWNLOAD_PAUSED && !row.received && row.failure[0]);
        } else CHECK(s.stage == 2 && row.state == TILEFINCH_DOWNLOAD_ACTIVE && row.received == 4);
        if (pass < 2) {
            CHECK(tilefinch_view_cancel_download(v, id) && !tilefinch_view_downloads(v, NULL, 0));
            CHECK(s.closed == pass + 1);
            for (unsigned i = 0; i < SLOTS; i++)
                CHECK(!strstr(s.files[i].path, ".file.part") && !strstr(s.files[i].path, ".file.meta"));
        }
    }
    CHECK(tilefinch_view_pause_download(v, id));
    CHECK(tilefinch_view_downloads(v, &row, 1) == 1 && row.received == 4);
    CHECK(!teardown(v, cfg.context, &s));

    cfg.context = tilefinch_context_create(16u<<20, &host);
    CHECK(cfg.context);
    v = tilefinch_view_create(&cfg, NULL, 0);
    CHECK(v && tilefinch_view_open_downloads(v, dir));
    CHECK(tilefinch_view_downloads(v, &row, 1) == 1 && row.id == id
          && row.state == TILEFINCH_DOWNLOAD_PAUSED && row.received == 4);
    CHECK(tilefinch_view_start_download(v, id));
    for (unsigned i = 0; i < 128; i++) {
        tilefinch_view_step(v, 16);
        CHECK(tilefinch_view_downloads(v, &row, 1) == 1);
        if (row.state != TILEFINCH_DOWNLOAD_ACTIVE) break;
    }
    CHECK(s.requests == 4 && s.resume && row.state == TILEFINCH_DOWNLOAD_READY);
    CHECK(tilefinch_view_download_path(v, id, path, sizeof(path)));
    File *f = find(&s, path);
    CHECK(f && f->length == 8 && !memcmp(f->bytes, "abcdefgh", 8));
    CHECK(!tilefinch_view_cancel_download(v, id));
    CHECK(tilefinch_view_delete_download(v, id) && !find(&s, path));
    CHECK(!tilefinch_view_downloads(v, NULL, 0));
    CHECK(!teardown(v, cfg.context, &s));

    /* Exercise buffered read/write streams across owner destruction. */
    TilefinchProfile profile = {.site_directory = "memory:/site"};
    CHECK(make_directory(&s, profile.site_directory));
    for (int restore = 0; restore <= 1; ++restore) {
        cfg.context = tilefinch_context_create(16u<<20, &host);
        CHECK(cfg.context && tilefinch_context_set_profile(cfg.context, &profile));
        v = tilefinch_view_create(&cfg, NULL, 0);
        CHECK(v && tilefinch_view_persist_site(v, url, true));
        const char *page = restore
            ? "<title>Missing</title><script>document.title=localStorage.getItem('theme')</script>"
            : "<title>First</title><script>localStorage.setItem('theme','Night')</script>";
        CHECK(tilefinch_view_load_html(v, url, page, strlen(page)));
        char title[64];
        CHECK(tilefinch_view_title(v, title, sizeof(title)));
        CHECK(!strcmp(title, restore ? "Night" : "First"));
        CHECK(!teardown(v, cfg.context, &s));
    }
    return 0;
}

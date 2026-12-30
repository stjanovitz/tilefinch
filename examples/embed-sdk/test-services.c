#include <tilefinch/embed.h>
#include <stdio.h>
#include <string.h>

#define CHECK(e) do { if (!(e)) { fprintf(stderr, "line %d: %s\n", __LINE__, #e); return 1; } } while (0)

typedef struct { int opened, closed, stage, wakes; bool redirect, fail, pending; } Driver;

static void wake_driver(void *ctx)
{
    ((Driver *)ctx)->wakes++;
}

static void *start(void *ctx, const TilefinchHttpRequest *r)
{
    Driver *d = ctx;
    if (strcmp(r->method,"GET") || !r->header_count || !r->maximum_bytes || r->timeout_ms <= 0)
        return NULL;
    d->redirect = !strcmp(r->url, "https://local.test/start");
    if (!d->redirect && strcmp(r->url, "https://local.test/end")) return NULL;
    d->opened++;
    d->stage = 0;
    return d;
}

static TilefinchHttpState pull(void *ctx, void *h, void *data, size_t cap, size_t *n,
                               unsigned *status, unsigned wait)
{
    Driver *d = ctx;
    (void)wait;
    if (d != h || d->fail) return TILEFINCH_HTTP_ERROR;
    if (d->pending) return TILEFINCH_HTTP_WAIT;
    if (d->stage == 2) return TILEFINCH_HTTP_DONE;
    const char *s = d->stage ? "<title>Host</title><p>Hello" :
        d->redirect ? "Location: /end\r\n" : "Content-Type: text/html\n";
    *status = d->redirect ? 302 : 200;
    if (strlen(s) > cap) return TILEFINCH_HTTP_ERROR;
    memcpy(data, s, *n = strlen(s));
    return d->stage++ ? TILEFINCH_HTTP_DATA : TILEFINCH_HTTP_HEADERS;
}

static void finish(void *ctx, void *h)
{
    if (ctx == h) ((Driver *)ctx)->closed++;
}

static int transport(TilefinchViewConfig cfg)
{
    Driver d = {0};
    TilefinchHostServices host = {.struct_size = sizeof(host), .context=&d, .http={start, pull, NULL}};
    CHECK(!tilefinch_context_create(16u<<20, &host));
    host.http.close = finish;
    host.wake = wake_driver;
    cfg.context = tilefinch_context_create(16u<<20, &host);
    CHECK(cfg.context);
    TilefinchWaker signal = tilefinch_context_waker(cfg.context);
    TilefinchView *v = tilefinch_view_create(&cfg, NULL, 0);
    CHECK(v && tilefinch_view_navigate(v, "https://local.test/start"));
    for (unsigned i = 0; i < 128 && tilefinch_view_step(v, 16).navigation == TILEFINCH_NAV_LOADING; i++) {}
    char url[128], title[64];
    CHECK(d.opened == 2 && d.closed == 2);
    CHECK(tilefinch_view_location(v, url, sizeof(url)) && !strcmp(url, "https://local.test/end"));
    CHECK(tilefinch_view_title(v, title, sizeof(title)) && !strcmp(title, "Host"));
    d.pending = true;
    CHECK(tilefinch_view_reload(v));
    for (unsigned i = 0; i < 32 && d.opened == 2; i++) (void)tilefinch_view_step(v, 16);
    TilefinchStep pending = tilefinch_view_step(v, 0);
    CHECK(pending.navigation == TILEFINCH_NAV_LOADING && pending.next_wakeup_ms > 0);
    CHECK(d.opened == 3 && tilefinch_view_cancel(v) && d.closed == 3);
    CHECK(tilefinch_view_step(v, 16).navigation == TILEFINCH_NAV_CANCELLED);
    d.pending = false;
    d.fail = true;
    CHECK(tilefinch_view_reload(v));
    for (unsigned i = 0; i < 128 && tilefinch_view_step(v, 16).navigation == TILEFINCH_NAV_LOADING; i++) {}
    CHECK(tilefinch_view_can_retry(v));
    d.fail = false;
    CHECK(tilefinch_view_retry(v));
    for (unsigned i = 0; i < 128 && tilefinch_view_step(v, 16).navigation == TILEFINCH_NAV_LOADING; i++) {}
    CHECK(tilefinch_view_step(v, 16).navigation == TILEFINCH_NAV_SUCCEEDED);
    CHECK(d.opened == 5 && d.closed == 5);
    d.pending = true;
    CHECK(tilefinch_view_reload(v));
    for (unsigned i = 0; i < 32 && d.opened == 5; i++) (void)tilefinch_view_step(v, 16);
    CHECK(d.opened == 6 && d.closed == 5);
    /* A second driver can finish while the first request is pending.
       Destruction must still close the first handle through its owner. */
    Driver peer = {0};
    host.context = &peer;
    TilefinchViewConfig other = cfg;
    other.context = tilefinch_context_create(16u<<20, &host);
    CHECK(other.context);
    TilefinchView *second = tilefinch_view_create(&other, NULL, 0);
    CHECK(second && tilefinch_view_navigate(second, "https://local.test/end"));
    for (unsigned i = 0; i < 128 && tilefinch_view_step(second, 16).navigation == TILEFINCH_NAV_LOADING; i++) {}
    CHECK(peer.opened == 1 && peer.closed == 1 && d.closed == 5);
    CHECK(tilefinch_wake(signal) && d.wakes == 1 && !peer.wakes);
    CHECK(tilefinch_view_destroy(v) && d.closed == 6 && tilefinch_context_destroy(cfg.context));
    CHECK(!tilefinch_wake(signal) && !tilefinch_wake(tilefinch_context_waker(NULL)));
    CHECK(tilefinch_view_destroy(second) && tilefinch_context_destroy(other.context));
    return 0;
}

static TilefinchTabSource local_tab(void *user, const char *url, const char **data, size_t *bytes)
{
    if (strcmp(url, "https://local.test/later") || !*(bool *)user)
        return TILEFINCH_TAB_REFUSE;
    *data = "<title>Local reply</title>";
    *bytes = strlen(*data);
    return TILEFINCH_TAB_HTML;
}

static int local_navigation(TilefinchViewConfig cfg)
{
    Driver d = {0};
    TilefinchHostServices host = {.struct_size=sizeof(host), .context=&d, .http={start,pull,finish}};
    cfg.context = tilefinch_context_create(32u<<20, &host);
    bool allow = true;
    cfg.tab_source = local_tab;
    cfg.tab_user = &allow;
    cfg.resolve_pages = true;
    cfg.defer_draft_loss = true;
    const char *home = "https://local.test/later";
    const char page[] = "<title>Second</title><a href='/later'>Link</a>";
    char title[64];
    TilefinchView *v = tilefinch_view_create(&cfg, NULL, 0);
    CHECK(cfg.context && v && tilefinch_view_navigate(v, home));
    CHECK(tilefinch_view_title(v, title, sizeof(title)) && !strcmp(title, "Local reply"));
    CHECK(tilefinch_view_reload(v) && !tilefinch_view_history_target(v, false, NULL, 0));
    CHECK(tilefinch_view_load_html(v, "https://local.test/second", page, sizeof(page)-1));
    allow = false;
    CHECK(!tilefinch_view_history(v, false));
    CHECK(tilefinch_view_title(v, title, sizeof(title)) && !strcmp(title, "Second"));
    allow = true;
    CHECK(tilefinch_view_history(v, false) && tilefinch_view_reload(v));
    CHECK(tilefinch_view_history_target(v, true, NULL, 0));
    CHECK(tilefinch_view_load_html(v, "https://local.test/second", page, sizeof(page)-1));
    CHECK(tilefinch_view_focus(v, true) && tilefinch_view_activate(v));
    CHECK(tilefinch_view_title(v, title, sizeof(title)) && !strcmp(title, "Local reply"));
    if (tilefinch_features() & TILEFINCH_FEATURE_WINDOW_ACTIONS) {
        const char guard[] = "<button>Activate</button><script>let asks=0;"
            "onbeforeunload=e=>{if(++asks>1)e.returnValue='twice'}</script>";
        CHECK(tilefinch_view_load_html(v, "https://local.test/second", guard, sizeof(guard)-1));
        CHECK(tilefinch_view_focus(v, true) && tilefinch_view_activate(v));
        CHECK(tilefinch_view_history(v, false));
        CHECK(tilefinch_view_title(v, title, sizeof(title)) && !strcmp(title, "Local reply"));
    }
    CHECK(!d.opened && tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

static int draft_prompts(TilefinchViewConfig config)
{
    bool allow = true;
    config.tab_source = local_tab;
    config.tab_user = &allow;
    config.defer_draft_loss = true;
    config.defer_links = true;
    TilefinchView *v = tilefinch_view_create(&config, NULL, 0);
    const char *here = "https://local.test/editor", *back = "https://local.test/start";
    char page[] = "<title>Earlier</title>";
    const char html[] = "<!doctype html><meta name=viewport content='width=device-width'>"
        "<title>Draft</title><input name=edit value=''><br>"
        "<a href='/later' onclick=\"document.title+='!';\">Next</a>";
    CHECK(v && tilefinch_view_load_html(v, back, page, strlen(page)));
    CHECK(tilefinch_view_load_html(v, here, html, strlen(html)));
    char text[180], value[256];
    memset(text, 'x', sizeof(text));
    CHECK(tilefinch_view_focus(v, true));
    if (tilefinch_view_focused_link(v, value, sizeof(value))) CHECK(tilefinch_view_focus(v, true));
    CHECK(tilefinch_view_insert_text(v, text, sizeof(text)));
    CHECK(tilefinch_view_navigate(v, "https://local.test/away"));
    CHECK(!tilefinch_view_insert_text(v, "x", 1) && !tilefinch_view_backspace(v));
    CHECK(!tilefinch_view_navigate(v, back) && tilefinch_view_cancel(v));
    CHECK(tilefinch_view_step(v, 0).navigation == TILEFINCH_NAV_CANCELLED);
    CHECK(tilefinch_view_history_html(v, false, back, page, strlen(page)));
    TilefinchEvent e;
    CHECK(tilefinch_view_poll_event(v, &e) && e.kind == TILEFINCH_EVENT_DRAFT_LOSS);
    CHECK(!*e.url && !*e.filename && !e.message && e.request_id);
    uint64_t old = e.request_id;
    CHECK(tilefinch_view_pending_request(v) == old && !tilefinch_view_poll_event(v, &e));
    CHECK(tilefinch_view_answer_request(v, old, false));
    CHECK(tilefinch_view_step(v, 0).navigation == TILEFINCH_NAV_CANCELLED);
    CHECK(tilefinch_view_select(v, 0, sizeof(text)) && tilefinch_view_copy_selection(v, value, sizeof(value)));
    CHECK(strlen(value) == sizeof(text) && !memcmp(value, text, sizeof(text)));

    CHECK(tilefinch_view_focus(v, true) && tilefinch_view_activate(v));
    CHECK(tilefinch_view_poll_event(v, &e) && e.kind == TILEFINCH_EVENT_LINK);
    uint64_t link = e.request_id;
    CHECK(tilefinch_view_answer_link(v, e.request_id, true));
    CHECK(tilefinch_view_poll_event(v, &e) && e.kind == TILEFINCH_EVENT_DRAFT_LOSS);
    CHECK(link != e.request_id && !tilefinch_view_answer_link(v, link, true));
    CHECK(!tilefinch_view_answer_request(v, link, true));
    CHECK(!tilefinch_view_answer_file(v, e.request_id, "note.txt", "text/plain", NULL, 0));
    CHECK(tilefinch_view_pending_request(v) == e.request_id);
    CHECK(!tilefinch_view_answer_request(v, old, true));
    CHECK(tilefinch_view_step(v, 100).navigation != TILEFINCH_NAV_LOADING);
    CHECK(tilefinch_view_title(v, value, sizeof(value)) && !strcmp(value, "Draft!"));
    CHECK(tilefinch_view_cancel(v) && !tilefinch_view_answer_request(v, e.request_id, true));
    CHECK(tilefinch_view_step(v, 0).navigation == TILEFINCH_NAV_CANCELLED);

    CHECK(tilefinch_view_new_tab(v, "https://local.test/later"));
    CHECK(tilefinch_view_tabs(v, NULL, 0) == 1 && tilefinch_view_poll_event(v, &e));
    CHECK(e.kind == TILEFINCH_EVENT_DRAFT_LOSS && tilefinch_view_answer_request(v, e.request_id, false));
    CHECK(tilefinch_view_step(v, 0).navigation == TILEFINCH_NAV_CANCELLED);
    CHECK(tilefinch_view_tabs(v, NULL, 0) == 1);
    /* A failed resume must not leave the next departure pre-approved. */
    allow = false;
    CHECK(tilefinch_view_new_tab(v, "https://local.test/later"));
    CHECK(tilefinch_view_poll_event(v, &e) && e.kind == TILEFINCH_EVENT_DRAFT_LOSS);
    CHECK(!tilefinch_view_answer_request(v, e.request_id, true));
    CHECK(!tilefinch_view_pending_request(v) && tilefinch_view_tabs(v, NULL, 0) == 1);
    allow = true;
    CHECK(tilefinch_view_history_html(v, false, back, page, strlen(page)));
    memset(page, ' ', strlen(page)); /* caller's buffer is no longer borrowed */
    CHECK(tilefinch_view_poll_event(v, &e) && e.kind == TILEFINCH_EVENT_DRAFT_LOSS);
    CHECK(tilefinch_view_answer_request(v, e.request_id, true));
    CHECK(!tilefinch_view_answer_request(v, e.request_id, true));
    CHECK(tilefinch_view_title(v, value, sizeof(value)) && !strcmp(value, "Earlier"));
    CHECK(tilefinch_view_load_html(v, here, html, strlen(html)));
    CHECK(tilefinch_view_focus(v, true));
    if (tilefinch_view_focused_link(v, value, sizeof(value))) CHECK(tilefinch_view_focus(v, true));
    CHECK(tilefinch_view_insert_text(v, text, sizeof(text)));
    CHECK(tilefinch_view_new_tab(v, "https://local.test/later"));
    CHECK(tilefinch_view_poll_event(v, &e) && e.kind == TILEFINCH_EVENT_DRAFT_LOSS);
    CHECK(tilefinch_view_answer_request(v, e.request_id, true));
    CHECK(tilefinch_view_title(v, value, sizeof(value)) && !strcmp(value, "Local reply"));
    CHECK(tilefinch_view_load_html(v, here, html, strlen(html)));
    CHECK(tilefinch_view_focus(v, true));
    if (tilefinch_view_focused_link(v, value, sizeof(value))) CHECK(tilefinch_view_focus(v, true));
    /* Closing the active tab loses even a short draft. */
    CHECK(tilefinch_view_insert_text(v, "s", 1) && tilefinch_view_close_tab(v, 1));
    CHECK(tilefinch_view_poll_event(v, &e) && e.kind == TILEFINCH_EVENT_DRAFT_LOSS);
    CHECK(tilefinch_view_answer_request(v, e.request_id, false));
    CHECK(tilefinch_view_step(v, 0).navigation == TILEFINCH_NAV_CANCELLED);
    CHECK(tilefinch_view_tabs(v, NULL, 0) == 2 && tilefinch_view_close_tab(v, 0));
    CHECK(tilefinch_view_tabs(v, NULL, 0) == 1 && !tilefinch_view_poll_event(v, &e));
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

static int persistence(TilefinchViewConfig *cfg)
{
    const char *url = "https://local.test/story";
    const char html[] = "<title>Story</title><div style='height:4000px'>Article</div>";
    TilefinchPreferences p;
    TilefinchPageRecord row;
    TilefinchView *v = tilefinch_view_create(cfg, NULL, 0);
    CHECK(v && tilefinch_view_load_html(v, url, html, sizeof(html)-1));
    CHECK(!tilefinch_view_record_visit(v));
    CHECK(tilefinch_view_open_profile(v, NULL));
    CHECK(!TILEFINCH_COMPATIBLE(8u)); /* Retired native provider capability. */
    CHECK(tilefinch_view_preferences(v, &p));
    p.reading = p.history = true;
    p.zoom_percent = 125;
    CHECK(tilefinch_view_set_preferences(v, &p));
    CHECK(tilefinch_view_record_visit(v) && tilefinch_view_scroll(v, 200));
    TilefinchReadingPosition saved;
    CHECK(tilefinch_view_reading_position(v, &saved) && saved.y > 0);
    CHECK(tilefinch_view_mark_reading(v));
    CHECK(tilefinch_view_bookmark(v, url, "Story"));
    CHECK(tilefinch_view_edit_bookmark(v, 0, "Saved", "News"));
    CHECK(!tilefinch_view_save_profile(v, "missing/profile"));
    CHECK(tilefinch_view_save_profile(v, "records"));
    size_t index;
    CHECK(tilefinch_view_queue_url(v, "https://local.test/later", &index) && index == 1);
    CHECK(tilefinch_view_save_tabs(v, "tabs"));
    CHECK(tilefinch_view_destroy(v));

    bool allow = false;
    cfg->tab_source = local_tab;
    cfg->tab_user = &allow;
    v = tilefinch_view_create(cfg, NULL, 0);
    CHECK(v && tilefinch_view_open_profile(v, "records"));
    char target[TILEFINCH_URL_CAPACITY];
    CHECK(tilefinch_view_session_target(v, "missing-tabs", target, sizeof(target)) && !target[0]);
    CHECK(!tilefinch_view_session_target(v, "tabs", target, 4) && !target[0]);
    CHECK(tilefinch_view_session_target(v, "tabs", target, sizeof(target)) && !strcmp(target, url));
    CHECK(!tilefinch_view_tabs(v, NULL, 0));
    CHECK(tilefinch_view_bookmarks(v, &row, 1) == 1);
    CHECK(!strcmp(row.title, "Saved") && !strcmp(row.group, "News"));
    CHECK(tilefinch_view_visits(v, &row, 1) == 1 && !strcmp(row.url, url));
    CHECK(tilefinch_view_preferences(v, &p) && p.zoom_percent == 125 && p.reading);
    CHECK(tilefinch_view_load_html(v, "https://local.test/wrong", html, sizeof(html)-1));
    CHECK(!tilefinch_view_restore_tabs(v, "tabs"));
    CHECK(!tilefinch_view_save_tabs(v, "tabs"));
    /* A transiently missing file must not unlock autosave after preview. */
    CHECK(!rename("tabs", "tabs-away"));
    CHECK(!tilefinch_view_restore_tabs(v, "tabs"));
    CHECK(!rename("tabs-away", "tabs"));
    CHECK(!tilefinch_view_save_tabs(v, "tabs"));
    CHECK(tilefinch_view_load_html(v, target, html, sizeof(html)-1));
    CHECK(tilefinch_view_resume_mark(v));
    TilefinchReadingPosition pos;
    CHECK(tilefinch_view_reading_position(v, &pos) && pos.y == saved.y && pos.maximum == saved.maximum);
    CHECK(tilefinch_view_restore_tabs(v, "tabs"));
    TilefinchTab tabs[2];
    CHECK(tilefinch_view_tabs(v, tabs, 2) == 2 && tabs[0].active && !tabs[1].active);
    CHECK(!strcmp(tabs[1].title, "https://local.test/later") && !tabs[1].pending);
    CHECK(!tilefinch_view_restore_tabs(v, "tabs"));
    CHECK(tilefinch_view_forget_page(v, url, true) && !tilefinch_view_bookmarks(v, NULL, 0));
    CHECK(!tilefinch_view_new_tab(v, "https://tilefinch.local/home"));
    CHECK(tilefinch_view_tabs(v, NULL, 0) == 2);
    CHECK(!tilefinch_view_close_tab(v, 0));
    CHECK(tilefinch_view_tabs(v, tabs, 2) == 2 && tabs[0].active && !tabs[1].pending);
    allow = true;
    CHECK(tilefinch_view_switch_tab(v, 1));
    CHECK(tilefinch_view_tabs(v, tabs, 2) == 2 && tabs[1].active);
    CHECK(!strcmp(tabs[1].title, "Local reply") && !tilefinch_view_can_retry(v));
    CHECK(tilefinch_view_save_tabs(v, "tabs"));
    CHECK(tilefinch_view_destroy(v));
    cfg->tab_source = NULL;
    cfg->tab_user = NULL;
    v = tilefinch_view_create(cfg, NULL, 0);
    CHECK(v && tilefinch_view_session_target(v, "tabs", target, sizeof(target)));
    CHECK(!strcmp(target, "https://local.test/later"));
    FILE *bad = fopen("tabs", "wb");
    CHECK(bad && fputs("incomplete", bad) >= 0 && !fclose(bad));
    CHECK(tilefinch_view_session_target(v, "tabs", target, sizeof(target)) && !strcmp(target, url));
    bad = fopen("tabs", "rb");
    CHECK(bad && fgetc(bad) == 'i' && !fclose(bad)); /* preview never repairs */
    CHECK(tilefinch_view_load_html(v, target, html, sizeof(html)-1));
    CHECK(!tilefinch_view_save_tabs(v, "tabs") && tilefinch_view_restore_tabs(v, "tabs"));
    CHECK(tilefinch_view_reading_position(v, &pos) && pos.y == saved.y);
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

typedef struct {
    TilefinchEvent event;
    uint64_t previous, stopped;
    unsigned calls, stops;
    bool refuse;
} Player;

static bool play(void *user, const TilefinchEvent *event, uint64_t previous)
{
    Player *p = user;
    p->event = *event;
    p->previous = previous;
    p->calls++;
    return !p->refuse;
}

static void stop(void *user, uint64_t player)
{
    Player *p = user;
    p->stopped = player;
    p->stops++;
}

static int request_audio(TilefinchView *v, const char *url, TilefinchEvent *e)
{
    const char audio[] = "<button id=play>Play</button>"
        "<audio src='https://local.test/song.mp3'></audio>"
        "<script>const a=document.querySelector('audio');"
        "a.addEventListener('playing',()=>a.pause());"
        "document.getElementById('play').onclick=()=>a.play();"
        "a.play().catch(()=>{})</script>";
    CHECK(tilefinch_view_load_html(v, url, audio, sizeof(audio)-1));
    CHECK(!tilefinch_view_poll_event(v, e));
    CHECK(tilefinch_view_focus(v, true) && tilefinch_view_activate(v));
    CHECK(tilefinch_view_poll_event(v, e) && e->kind == TILEFINCH_EVENT_AUDIO);
    CHECK(e->command == TILEFINCH_MEDIA_PLAY && !strcmp(e->url, "https://local.test/song.mp3"));
    return 0;
}

int main(void)
{
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.width = 320;
    cfg.height = 180;
    CHECK(!transport(cfg));
    CHECK(!local_navigation(cfg));
    CHECK(!draft_prompts(cfg));
    CHECK(!persistence(&cfg));
    if (!(tilefinch_features() & TILEFINCH_FEATURE_REPLAY)) return 0;
    cfg.handle_media = cfg.handle_downloads = true;
    cfg.replay_directory = "services-trace";
    char buf[512];
    TilefinchView *v = tilefinch_view_create(&cfg, buf, sizeof(buf));
    CHECK(v && tilefinch_view_open_downloads(v, "downloads"));
    const char *url = "https://local.test/page";
    const char link[] = "<a href='/book.zip' download>Save</a>";
    TilefinchEvent e;
    uint32_t id;
    CHECK(tilefinch_view_load_html(v, url, link, sizeof(link)-1));
    CHECK(tilefinch_view_focus(v, true));
    for (int pass = 0; pass < 2; pass++) {
        CHECK(tilefinch_view_activate(v) && tilefinch_view_poll_event(v, &e));
        CHECK(e.kind == TILEFINCH_EVENT_DOWNLOAD);
        CHECK(!tilefinch_view_queue_media_download(v, e.request_id, &id));
        CHECK(!tilefinch_view_queue_download(v, e.request_id+1, &id));
        CHECK(tilefinch_view_queue_download(v, e.request_id, &id));
        CHECK(!tilefinch_view_pending_request(v));
        if (!pass) CHECK(tilefinch_view_cancel_download(v, id));
    }
    TilefinchDownload row;
    CHECK(tilefinch_view_start_download(v, id));
    CHECK(tilefinch_view_pause_download(v, id));
    CHECK(!tilefinch_view_delete_download(v, id));
    CHECK(!tilefinch_view_download_path(v, id, buf, sizeof(buf)));
    CHECK(tilefinch_view_destroy(v));
    v = tilefinch_view_create(&cfg, buf, sizeof(buf));
    CHECK(v && tilefinch_view_open_downloads(v, "downloads"));
    CHECK(tilefinch_view_downloads(v, &row, 1) == 1 && row.id == id && row.state == TILEFINCH_DOWNLOAD_PAUSED);
    CHECK(tilefinch_view_start_download(v, id));
    for (int i = 0; i < 1024; i++) {
        tilefinch_view_step(v, 16);
        CHECK(tilefinch_view_downloads(v, &row, 1) == 1);
        if (row.state != TILEFINCH_DOWNLOAD_ACTIVE) break;
    }
    CHECK(row.state == TILEFINCH_DOWNLOAD_READY && row.received == 4);
    CHECK(!tilefinch_view_pause_download(v, id) && !tilefinch_view_start_download(v, id));
    CHECK(tilefinch_view_download_path(v, id, buf, sizeof(buf)));
    FILE *f = fopen(buf, "rb");
    CHECK(f && fread(buf, 1, sizeof(buf), f) == 4 && !memcmp(buf, "book", 4) && !fclose(f));
    CHECK(!tilefinch_view_cancel_download(v, id));
    CHECK(tilefinch_view_download_path(v, id, buf, sizeof(buf)));
    CHECK(tilefinch_view_delete_download(v, id));
    CHECK(!fopen(buf, "rb") && !tilefinch_view_downloads(v, NULL, 0));
    CHECK(!tilefinch_view_delete_download(v, id));

    const char video[] = "<video controls src='https://local.test/film.mp4'>"
        "<track kind='subtitles' label='English' srclang='en' src='/en.vtt' default></video>";
    CHECK(tilefinch_view_load_html(v, url, video, sizeof(video)-1));
    CHECK(tilefinch_view_focus(v, true) && tilefinch_view_activate(v));
    CHECK(tilefinch_view_poll_event(v, &e) && e.kind == TILEFINCH_EVENT_VIDEO);
    CHECK(!tilefinch_view_queue_download(v, e.request_id, &id));
    CHECK(!tilefinch_view_queue_media_download(v, e.request_id+1, &id));
    CHECK(tilefinch_view_queue_media_download(v, e.request_id, &id));
    CHECK(!tilefinch_view_queue_media_download(v, e.request_id, &id));
    CHECK(!tilefinch_view_pending_request(v) && tilefinch_view_cancel_download(v, id));
    CHECK(tilefinch_view_load_html(v, url, video, sizeof(video)-1));
    CHECK(tilefinch_view_focus(v, true) && tilefinch_view_activate(v));
    CHECK(tilefinch_view_poll_event(v, &e) && e.kind == TILEFINCH_EVENT_VIDEO);
    uint64_t player = e.request_id;
    Player p = {0};
    TilefinchMediaBackend backend = { &p, play, stop };
    CHECK(!tilefinch_view_dispatch_media(v, player + 1, &backend) && !p.calls);
    CHECK(tilefinch_view_dispatch_media(v, player, &backend));
    CHECK(p.calls == 1 && !p.previous && p.event.request_id == player &&
          p.event.command == TILEFINCH_MEDIA_PLAY && !strcmp(p.event.url, e.url));
    CHECK(!tilefinch_view_dispatch_media(v, player, &backend));
    CHECK(tilefinch_view_player_state(v, player, TILEFINCH_PLAYER_PLAYING, 0, 3));
    TilefinchTrack track;
    CHECK(tilefinch_view_tracks(v, player, &track, 1) == 1 && track.preferred);
    CHECK(!strcmp(track.label, "English") && !strcmp(track.language, "en"));
    CHECK(!tilefinch_view_select_track(v, player, 9, 0));
    CHECK(tilefinch_view_select_track(v, player, 0, 0));
    for (int i = 0; i < 1024 && tilefinch_view_caption(v, player, 0, NULL, 0)
            == TILEFINCH_CAPTIONS_LOADING; i++) tilefinch_view_step(v, 16);
    CHECK(tilefinch_view_caption(v, player, 1500000, buf, sizeof(buf)) == TILEFINCH_CAPTIONS_READY);
    CHECK(!strcmp(buf, "Two"));
    CHECK(tilefinch_view_caption(v, player, 500000, buf, sizeof(buf)) == TILEFINCH_CAPTIONS_READY);
    CHECK(!strcmp(buf, "One"));
    CHECK(tilefinch_view_select_track(v, player, -1, 0));
    CHECK(tilefinch_view_caption(v, player, 0, buf, sizeof(buf)) == TILEFINCH_CAPTIONS_OFF && !*buf);
    CHECK(tilefinch_view_load_html(v, url, link, sizeof(link)-1));
    CHECK(!tilefinch_view_select_track(v, player, 0, 0));
    CHECK(p.stops == 1 && p.stopped == player);
    CHECK(!tilefinch_view_player_state(v, player, TILEFINCH_PLAYER_ENDED, 2, 3));

    CHECK(!request_audio(v, url, &e));
    player = e.request_id;
    CHECK(tilefinch_view_dispatch_media(v, player, &backend) && !p.previous);
    CHECK(tilefinch_view_player_state(v, player, TILEFINCH_PLAYER_PLAYING, 0, 3));
    CHECK(tilefinch_view_poll_event(v, &e) && e.command == TILEFINCH_MEDIA_PAUSE);
    CHECK(tilefinch_view_dispatch_media(v, e.request_id, &backend));
    CHECK(p.event.command == TILEFINCH_MEDIA_PAUSE && p.previous == player && p.stops == 1);
    CHECK(!tilefinch_view_player_state(v, player, TILEFINCH_PLAYER_FAILED, 0, 0));
    CHECK(tilefinch_view_player_state(v, e.request_id, TILEFINCH_PLAYER_ENDED, 3, 3));
    CHECK(p.stops == 2 && p.stopped == e.request_id);
    CHECK(!request_audio(v, url, &e));
    p.refuse = true;
    CHECK(!tilefinch_view_dispatch_media(v, e.request_id, &backend));
    CHECK(!tilefinch_view_pending_request(v) && p.calls == 4 && p.stops == 2);
    CHECK(!request_audio(v, url, &e));
    p.refuse = false;
    CHECK(tilefinch_view_dispatch_media(v, e.request_id, &backend));
    CHECK(tilefinch_view_destroy(v));
    CHECK(p.stops == 3 && p.stopped == e.request_id);

    /* Basic keeps the URL but retires the media element and its callbacks. */
    v = tilefinch_view_create(&cfg, NULL, 0);
    const char article[] = "<article><h1>News</h1><p>Read the interview below.</p>"
        "<video controls src='https://local.test/film.mp4'></video></article>";
    CHECK(v && tilefinch_view_load_html(v, url, article, sizeof(article)-1));
    CHECK(tilefinch_view_focus(v, true) && tilefinch_view_activate(v));
    CHECK(tilefinch_view_poll_event(v, &e) && e.kind == TILEFINCH_EVENT_VIDEO);
    CHECK(tilefinch_view_dispatch_media(v, e.request_id, &backend));
    CHECK(tilefinch_view_set_mode(v, TILEFINCH_PAGE_NORMAL) && p.stops == 3);
    CHECK(tilefinch_view_set_mode(v, TILEFINCH_PAGE_BASIC));
    CHECK(p.stops == 4 && p.stopped == e.request_id);
    CHECK(!tilefinch_view_player_state(v, e.request_id, TILEFINCH_PLAYER_PLAYING, 1, 2));
    CHECK(tilefinch_view_destroy(v) && p.stops == 4);
    return 0;
}

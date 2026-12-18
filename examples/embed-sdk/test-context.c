#include <tilefinch/advanced.h>
#include <stdio.h>
#include <string.h>

#define REQUIRE(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); return 1; } } while (0)

static bool dialog(void *opaque, const TilefinchPageDialogRequest *request,
                   TilefinchPageDialogResponse *answer)
{
    if (request->kind != TILEFINCH_PAGE_DIALOG_CONFIRM || strcmp(request->message, "Ready?"))
        return false;
    ++*(unsigned *)opaque;
    answer->outcome = TILEFINCH_PAGE_DIALOG_OUTCOME_ACCEPTED;
    return true;
}

static bool painted(TilefinchView *view, uint16_t color)
{
    for (unsigned i = 0; i < 128; ++i) {
        TilefinchStep step = tilefinch_view_step(view, 16);
        if (step.paint == TILEFINCH_PAINT_FAILED) return false;
        if (step.paint == TILEFINCH_PAINT_READY)
            return step.frame.pixels[80 * step.frame.stride_pixels + 100] == color;
    }
    return false;
}

static bool link(TilefinchView *view, uint64_t *id)
{
    TilefinchEvent event;
    if (!tilefinch_view_activate(view) || !tilefinch_view_poll_event(view, &event)
        || event.kind != TILEFINCH_EVENT_LINK || !event.request_id
        || strcmp(event.url, "https://local.test/next")) return false;
    *id = event.request_id;
    return !tilefinch_view_poll_event(view, &event);
}

static int output(void)
{
    uint16_t source[] = {0xf800,0x001f,0,0x07e0,0xffff,0};
    TilefinchFrame frame = {source, 2, 2, 3};
    unsigned char rgba[20];
    memset(rgba, 42, sizeof(rgba));
    TilefinchRect r;
    REQUIRE(!tilefinch_frame_copy(&frame, TILEFINCH_RGBA8888, rgba, 10, 17, false, &r));
    REQUIRE(rgba[0] == 42 && tilefinch_frame_copy(&frame, TILEFINCH_RGBA8888,
            rgba, 10, 18, false, &r));
    REQUIRE(r.width == 2 && r.height == 2 && rgba[0] == 255 && !rgba[1] &&
        rgba[6] == 255 && rgba[8] == 42 && rgba[11] == 255 && rgba[17] == 255 && rgba[18] == 42);
    REQUIRE(tilefinch_frame_copy(&frame, TILEFINCH_RGBA8888, rgba, 10, 20, true, &r) && !r.width);
    uint16_t dst[6] = {0};
    REQUIRE(tilefinch_frame_copy(&frame, TILEFINCH_RGB565, dst, 6, sizeof(dst), false, &r));
    REQUIRE(!memcmp(dst, source, sizeof(dst)));
    source[4] = 0;
    for (int pass = 0; pass < 2; ++pass) {
        REQUIRE(tilefinch_frame_copy(&frame, pass ? TILEFINCH_RGBA8888 : TILEFINCH_RGB565,
                pass ? (void *)rgba : (void *)dst, pass ? 10 : 6, pass ? 20 : sizeof(dst), true, &r));
        REQUIRE(r.x == 1 && r.y == 1 && r.width == 1 && r.height == 1);
    }
    return 0;
}

static int retained_rows(void)
{
    /* Exercise both sides of a block boundary, odd pitch, unaligned output
       and untouched padding. The reported rectangle must remain exact. */
    uint16_t src[3][196] = {{0}};
    unsigned char dst[1 + 3 * 389] = {0};
    TilefinchFrame frame = {src[0], 193, 3, 196};
    TilefinchRect r;
    for (int x = 0; x < frame.width; ++x) {
        src[1][x] = 0xf800;
        REQUIRE(tilefinch_frame_copy(&frame, TILEFINCH_RGB565, dst+1, 389, sizeof(dst)-1, true, &r));
        REQUIRE(r.x == x && r.y == 1 && r.width == 1 && r.height == 1);
        REQUIRE(!memcmp(dst+390, src[1], 386));
        REQUIRE(tilefinch_frame_copy(&frame, TILEFINCH_RGB565, dst+1, 389, sizeof(dst)-1, true, &r));
        REQUIRE(!r.width && !r.height);
    }
    src[0][64] = src[2][128] = 1;
    REQUIRE(tilefinch_frame_copy(&frame, TILEFINCH_RGB565, dst+1, 389, sizeof(dst)-1, true, &r));
    REQUIRE(r.x == 64 && r.width == 65 && r.y == 0 && r.height == 3);
    REQUIRE(!dst[0] && !dst[387] && !dst[389] && !dst[776] && !dst[778]);
    return 0;
}

static int wide_view(void)
{
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.width = TILEFINCH_MAX_WIDTH;
    cfg.height = TILEFINCH_MAX_HEIGHT;
    cfg.memory_bytes = 64u << 20;
    cfg.desktop = true;
    TilefinchView *v = tilefinch_view_create(&cfg, NULL, 0);
    const char html[] = "<style>body{background:red}@media(min-width:1200px){body{background:blue}}</style>";
    REQUIRE(v && tilefinch_view_load_html(v, "https://local.test/wide", html, sizeof(html)-1));
    REQUIRE(painted(v, 0x001f));
    REQUIRE(tilefinch_view_resize(v, 981, 480) && painted(v, 0xf800));
    REQUIRE(tilefinch_view_resize(v, 1280, 720) && painted(v, 0x001f));
    REQUIRE(!tilefinch_view_resize(v, TILEFINCH_MAX_WIDTH + 1, 720));
    REQUIRE(!tilefinch_view_resize(v, 800, TILEFINCH_MAX_HEIGHT + 1));
    REQUIRE(tilefinch_view_step(v, UINT32_MAX).next_wakeup_ms <= TILEFINCH_MAX_STEP_MS);
    REQUIRE(tilefinch_view_destroy(v));
    return 0;
}

/* The library reports a desktop host identity, never the PSP's, and lifts
   the WebGL drawing limits to the view's canvas limits. */
static int library_identity(void)
{
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.desktop = true;
    cfg.width = 960;
    cfg.height = 540;
    TilefinchView *v = tilefinch_view_create(&cfg, NULL, 0);
    const char page[] =
        "<canvas id=c width=640 height=400></canvas><script>"
        "const ua = navigator.userAgent, uad = navigator.userAgentData, c = navigator.connection;"
        "const okId = !/PlayStation Portable|PSP/.test(ua)"
        " && navigator.platform !== 'PSP'"
        " && uad && !uad.mobile && uad.platform !== 'PlayStation Portable'"
        " && navigator.hardwareConcurrency >= 2 && navigator.deviceMemory >= 1"
        " && c && c.effectiveType === '4g' && c.downlinkMax === Infinity;"
        "const gl = document.getElementById('c').getContext('webgl');"
        "const dims = gl ? gl.getParameter(gl.MAX_VIEWPORT_DIMS) : null;"
        "const renderer = gl ? String(gl.getParameter(gl.RENDERER)) : '';"
        "const okGl = !gl || (dims && dims[0] === 800 && dims[1] === 480"
        " && gl.drawingBufferWidth === 640 && gl.drawingBufferHeight === 400"
        " && renderer === 'Tilefinch software (bounded)');"
        "document.title = (okId ? 'ID_OK:' : 'ID_BAD:') + (okGl ? (gl ? 'GL_OK' : 'GL_OFF') : 'GL_BAD');"
        "</script>";
    char title[64];
    REQUIRE(v && tilefinch_view_load_html(v, "https://local.test/identity", page, sizeof(page)-1)
        && tilefinch_view_title(v, title, sizeof(title)));
    const char *expected = tilefinch_features() & TILEFINCH_FEATURE_WEBGL
        ? "ID_OK:GL_OK" : "ID_OK:GL_OFF";
    if (strcmp(title, expected)) {
        fprintf(stderr, "identity: %s, expected %s\n", title, expected);
        return 1;
    }
    REQUIRE(tilefinch_view_destroy(v));
    return 0;
}

static int profile_test(bool shared)
{
    TilefinchContext *ctx = tilefinch_context_create(16u * 1024u * 1024u, NULL);
    TilefinchProfile profile = {.shared = shared};
    REQUIRE(ctx && !tilefinch_context_set_profile(ctx,
        &(TilefinchProfile){.write_script_cache = true}));
    REQUIRE(tilefinch_context_set_profile(ctx, &profile));
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = ctx;
    cfg.width = 320;
    cfg.height = 180;
    cfg.defer_images = cfg.disable_web_fonts = true;
    cfg.timeout_ms = 120001;
    char err[128];
    REQUIRE(!tilefinch_view_create(&cfg, err, sizeof(err)));
    cfg.timeout_ms = 1000;
    TilefinchView *a = tilefinch_view_create(&cfg, err, sizeof(err));
    TilefinchView *b = tilefinch_view_create(&cfg, err, sizeof(err));
    REQUIRE(a && b && !tilefinch_context_set_profile(ctx, &profile));
    const char set[] = "<body><script>localStorage.setItem('test','one');sessionStorage.setItem('test','one');"
        "document.cookie='color=one; Path=/';document.body.style.backgroundColor='red'</script>";
    const char get[] = "<body><script>if(!sessionStorage.getItem('test')){"
        "let shared=localStorage.getItem('test')==='one',cookie=document.cookie.includes('color=one');"
        "if(shared===cookie)document.body.style.backgroundColor=shared?'blue':'red'}</script>";
    REQUIRE(tilefinch_view_load_html(a, "https://local.test/a", set, sizeof(set)-1));
    REQUIRE(painted(a, 0xf800));
    REQUIRE(tilefinch_view_load_html(b, "https://local.test/b", get, sizeof(get)-1));
    REQUIRE(painted(b, shared ? 0x001f : 0xf800));
    REQUIRE(tilefinch_view_destroy(a));
    a = tilefinch_view_create(&cfg, err, sizeof(err));
    REQUIRE(a && tilefinch_view_load_html(a, "https://local.test/a", get, sizeof(get)-1));
    REQUIRE(painted(a, shared ? 0x001f : 0xf800));
    /* Test what a page sees, not just the feature bitmask. */
    char modules[640];
    unsigned f = tilefinch_features();
    int n = snprintf(modules, sizeof(modules),
        "<body><script>const canvas=document.createElement('canvas');"
        "if((typeof WebAssembly==='object')===%s && "
        "(typeof WebGLRenderingContext==='function')===%s && "
        "(typeof MediaStream==='function')===%s && "
        "(typeof DragEvent==='function' && typeof DataTransfer==='function')===%s && "
        "(%s || canvas.getContext('webgl')===null) && canvas.getContext('2d'))"
        "document.body.style.backgroundColor='blue'</script>",
        f & TILEFINCH_FEATURE_WASM ? "true" : "false",
        f & TILEFINCH_FEATURE_WEBGL ? "true" : "false",
        f & TILEFINCH_FEATURE_MEDIA_CAPTURE ? "true" : "false",
        f & TILEFINCH_FEATURE_DRAG_AND_DROP ? "true" : "false",
        f & TILEFINCH_FEATURE_WEBGL ? "true" : "false");
    REQUIRE(n > 0 && (size_t)n < sizeof(modules));
    REQUIRE(tilefinch_view_load_html(a, "https://local.test/modules", modules, (size_t)n));
    REQUIRE(painted(a, 0x001f));
    REQUIRE(tilefinch_view_destroy(b) && tilefinch_view_destroy(a));
    TilefinchMemory m;
    REQUIRE(tilefinch_context_memory(ctx, &m) && !m.current_bytes && !m.views);
    REQUIRE(tilefinch_context_destroy(ctx));
    return 0;
}

static int persistent_profile(void)
{
    const char *url = "https://storage.test/page";
    const char set[] = "<body><script>localStorage.setItem('theme','night');"
        "sessionStorage.setItem('tab','first');document.body.style.backgroundColor='red'</script>";
    const char get[] = "<body><script>if(localStorage.getItem('theme')==='night' && "
        "!sessionStorage.getItem('tab'))document.body.style.backgroundColor='blue'</script>";
    for (int read = 0; read <= 1; ++read) {
        TilefinchContext *ctx = tilefinch_context_create(16u * 1024u * 1024u, NULL);
        TilefinchProfile profile = {.site_directory = "profile"};
        TilefinchViewConfig cfg;
        tilefinch_view_config_init(&cfg);
        cfg.context = ctx;
        REQUIRE(ctx && tilefinch_context_set_profile(ctx, &profile));
        char error[128];
        TilefinchView *view = tilefinch_view_create(&cfg, error, sizeof(error));
        REQUIRE(view && !tilefinch_view_create(&cfg, error, sizeof(error)));
        TilefinchProfile other = {.site_directory = "./profile/."};
        cfg.profile = &other;
        REQUIRE(!tilefinch_view_create(&cfg, error, sizeof(error)));
        other.site_directory = "profile-b";
        other.script_cache_directory = "profile";
        REQUIRE(!tilefinch_view_create(&cfg, error, sizeof(error)));
        other.script_cache_directory = "cache";
        other.write_script_cache = true;
        cfg.handle_downloads = true;
        TilefinchView *peer = tilefinch_view_create(&cfg, error, sizeof(error));
        REQUIRE(peer && !tilefinch_view_open_downloads(peer, "profile/.")
            && !tilefinch_view_open_downloads(peer, "./cache"));
        REQUIRE(tilefinch_view_persist_site(peer, url, true));
        REQUIRE(tilefinch_view_persist_site(view, url, true));
        REQUIRE(tilefinch_view_load_html(view, url, read ? get : set,
            read ? sizeof(get)-1 : sizeof(set)-1));
        REQUIRE(painted(view, read ? 0x001f : 0xf800));
        const char isolated[] = "<body><script>if(localStorage.getItem('theme')===null)"
            "document.body.style.backgroundColor='red'</script>";
        REQUIRE(tilefinch_view_load_html(peer, url, isolated, sizeof(isolated)-1));
        REQUIRE(painted(peer, 0xf800));
        REQUIRE(tilefinch_view_persist_site(peer, url, false) && tilefinch_view_destroy(peer));
        if (read) REQUIRE(tilefinch_view_persist_site(view, url, false));
        REQUIRE(tilefinch_view_destroy(view) && tilefinch_context_destroy(ctx));
    }
    return 0;
}

static bool assets(void *ctx, const char *name, void *dst, size_t capacity, size_t *length)
{
    const char html[] = "<title>In memory</title><body style='background:red'>";
    ++*(unsigned *)ctx;
    if (!strcmp(name, "too-large")) { *length = SIZE_MAX; return true; }
    if (strcmp(name, "page") && strcmp(name, "short")) return false;
    if (capacity < sizeof(html)-1) return false;
    *length = sizeof(html)-1;
    if (dst) {
        memcpy(dst, html, *length);
        if (!strcmp(name, "short")) --*length;
    }
    return true;
}

static int custom_assets(void)
{
    unsigned calls = 0;
    TilefinchHostServices services = {.struct_size = sizeof(services), .context = &calls, .read_asset = assets};
    TilefinchContext *ctx = tilefinch_context_create(16u * 1024u * 1024u, &services);
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = ctx;
    TilefinchView *v = tilefinch_view_create(&cfg, NULL, 0);
    const char *url = "https://local.test/page";
    REQUIRE(ctx && v);
    calls = 0;
    REQUIRE(!tilefinch_view_load_html_file(v, url, "too-large") && calls == 1);
    /* An asset denied by the host must not fall through to stdio. */
    REQUIRE(!tilefinch_view_load_html_file(v, url, "CMakeCache.txt") && calls == 2);
    REQUIRE(!tilefinch_view_load_html_file(v, url, "short") && calls == 4);
    REQUIRE(tilefinch_view_load_html_file(v, url, "page") && calls >= 6 && painted(v, 0xf800));
    REQUIRE(!tilefinch_view_load_html_file(v, url, "short"));
    char title[64];
    REQUIRE(tilefinch_view_title(v, title, sizeof(title)) && !strcmp(title, "In memory"));
    REQUIRE(tilefinch_view_destroy(v) && tilefinch_context_destroy(ctx));
    return 0;
}

static int separate_downloads(void)
{
    TilefinchContext *ctx = tilefinch_context_create(16u * 1024u * 1024u, NULL);
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = ctx;
    cfg.handle_downloads = true;
    TilefinchView *a = tilefinch_view_create(&cfg, NULL, 0);
    TilefinchView *b = tilefinch_view_create(&cfg, NULL, 0);
    REQUIRE(ctx && a && b && tilefinch_view_open_downloads(a, "queue-a"));
    REQUIRE(!tilefinch_view_open_downloads(a, "queue-b"));
    REQUIRE(!tilefinch_view_open_downloads(b, "./queue-a/."));
    REQUIRE(tilefinch_view_open_downloads(b, "queue-b"));
    const char html[] = "<a href='/document.zip' download>Save</a>";
    REQUIRE(tilefinch_view_load_html(a, "https://local.test/", html, sizeof(html)-1));
    TilefinchEvent e;
    uint32_t id;
    REQUIRE(tilefinch_view_focus(a, true) && tilefinch_view_activate(a));
    REQUIRE(tilefinch_view_poll_event(a, &e) && e.kind == TILEFINCH_EVENT_DOWNLOAD);
    REQUIRE(!tilefinch_view_queue_download(b, e.request_id, &id));
    REQUIRE(tilefinch_view_queue_download(a, e.request_id, &id));
    REQUIRE(!tilefinch_view_downloads(b, NULL, 0) && !tilefinch_view_cancel_download(b, id));
    REQUIRE(tilefinch_view_destroy(a));
    a = tilefinch_view_create(&cfg, NULL, 0);
    REQUIRE(a && !tilefinch_view_open_downloads(a, "queue-b/../queue-b"));
    REQUIRE(tilefinch_view_open_downloads(a, "queue-a"));
    TilefinchDownload item;
    REQUIRE(tilefinch_view_downloads(a, &item, 1) == 1 && item.id == id);
    REQUIRE(tilefinch_view_cancel_download(a, id));
    REQUIRE(tilefinch_view_destroy(b) && tilefinch_view_destroy(a));
    REQUIRE(tilefinch_context_destroy(ctx));
    return 0;
}

static int page_tools(void)
{
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.defer_images = true;
    cfg.width = 320;
    cfg.height = 180;
    char error[128];
    TilefinchView *v = tilefinch_view_create(&cfg, error, sizeof(error));
    const char *url = "https://local.test/article";
    const char *paragraph = "<p>A waterfront walk begins near the station. "
        "Turn west at the first square, and follow the path through the old town. "
        "On the way back the river offers a fine view of the hillside.</p>";
    char article[4096];
    int n = snprintf(article, sizeof(article),
        "<!doctype html><title>Waterfront</title><main><article><h1>First section</h1>"
        "%s%s%s%s<h2>Next section</h2>%s%s%s%s</article></main>",
        paragraph, paragraph, paragraph, paragraph, paragraph, paragraph, paragraph, paragraph);
    REQUIRE(v && n > 0 && (size_t)n < sizeof(article));
    REQUIRE(tilefinch_view_load_html(v, url, article, n));
    TilefinchSelection text;
    REQUIRE(tilefinch_view_selection_begin(v, 10, 16)
        && tilefinch_view_selection_preview(v, &text, NULL)
        && text.count && text.text[0]);
    tilefinch_view_selection_end(v);
    TilefinchReadingPosition top;
    REQUIRE(tilefinch_view_reading_position(v, &top) && top.key && top.y == 0);
    REQUIRE(tilefinch_view_images_deferred(v) && tilefinch_view_load_images(v));
    REQUIRE(!tilefinch_view_images_deferred(v));
    TilefinchOutline outline;
    TilefinchHeading rows[2];
    REQUIRE(tilefinch_view_outline(v, rows, 2, &outline) && outline.count == 2);
    REQUIRE(!strcmp(rows[1].text, "Next section") && rows[1].level == 2);
    REQUIRE(!tilefinch_view_jump(v, 2) && tilefinch_view_jump(v, 1));
    REQUIRE(tilefinch_view_jump_back(v) && !tilefinch_view_jump_back(v));
    TilefinchFindResult result;
    REQUIRE(tilefinch_view_find(v, "section", 0, &result) && result.count == 2);
    size_t original = result.selected;
    REQUIRE(tilefinch_view_find(v, NULL, 1, &result) && result.selected != original);
    REQUIRE(tilefinch_view_find(v, NULL, -1, &result) && result.selected == original);
    REQUIRE(tilefinch_view_find(v, "", 0, &result) && !result.count);
    REQUIRE(tilefinch_view_zoom(v, 125));
    REQUIRE(tilefinch_view_set_mode(v, TILEFINCH_PAGE_BASIC));
    REQUIRE(!tilefinch_view_jump(v, 1) && tilefinch_view_zoom_percent(v) == 100);
    REQUIRE(!tilefinch_view_set_mode(v, TILEFINCH_PAGE_READER));
    REQUIRE(!tilefinch_view_history_html(v, false, url, article, n));
    REQUIRE(tilefinch_view_mode(v) == TILEFINCH_PAGE_BASIC);
    REQUIRE(tilefinch_view_load_html(v, "https://local.test/next", article, n));
    REQUIRE(tilefinch_view_mode(v) == TILEFINCH_PAGE_NORMAL && tilefinch_view_zoom_percent(v) == 125);
    REQUIRE(tilefinch_view_set_mode(v, TILEFINCH_PAGE_READER));
    REQUIRE(tilefinch_view_mode(v) == TILEFINCH_PAGE_READER);
    REQUIRE(tilefinch_view_set_mode(v, TILEFINCH_PAGE_NORMAL));
    REQUIRE(tilefinch_view_zoom_percent(v) == 125);
    TilefinchHistory history;
    REQUIRE(tilefinch_view_history_list(v, NULL, 0, &history) && history.current == 1);
    REQUIRE(tilefinch_view_history_go_html(v, history.ticket, 0, url, article, n));
    REQUIRE(tilefinch_view_mode(v) == TILEFINCH_PAGE_BASIC);
    REQUIRE(tilefinch_view_set_mode(v, TILEFINCH_PAGE_NORMAL));
    REQUIRE(tilefinch_view_zoom_percent(v) == 125 && tilefinch_view_destroy(v));
    return 0;
}

static int native_actions(void)
{
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.handle_media = cfg.handle_downloads = cfg.handle_file_inputs = true;
    cfg.ask_large_scripts = true;
    cfg.width = 320;
    cfg.height = 180;
    char error[128];
    TilefinchView *v = tilefinch_view_create(&cfg, error, sizeof(error));
    const char *url = "https://local.test/actions";
    const char pick[] = "<body style='background:red'><input type=file id=pick>"
        "<script>const pick=document.getElementById('pick');let order='';pick.oninput=()=>order+='i';"
        "pick.onchange=()=>{let f=pick.files[0];"
        "if(order==='i'&&f.name==='photo.bin'&&f.size===3&&f.type==='image/png'&&"
        "typeof __tilefinchSelectedFile==='undefined')document.body.style.background='blue'}</script>";
    const char cancel[] = "<body><input type=file id=pick><script>"
        "document.getElementById('pick').addEventListener('click', e=>e.preventDefault())</script>";
    const char get[] = "<a href='/book.zip' download>Save</a>";
    const char movie[] = "<video controls src='https://local.test/film.mp4'></video>";
    TilefinchEvent event;
    REQUIRE(v && tilefinch_view_load_html(v, url, get, sizeof(get)-1));
    REQUIRE(tilefinch_view_focus(v, true) && tilefinch_view_activate(v));
    REQUIRE(tilefinch_view_poll_event(v, &event) && event.kind == TILEFINCH_EVENT_DOWNLOAD);
    REQUIRE(!strcmp(event.url, "https://local.test/book.zip") && event.request_id);
    uint64_t old = event.request_id;
    REQUIRE(tilefinch_view_pending_request(v) == old);
    TilefinchStep offered = tilefinch_view_step(v, 0);
    REQUIRE((offered.changes & TILEFINCH_CHANGE_REQUEST)
        && (offered.changes & TILEFINCH_CHANGE_DOCUMENT));
    REQUIRE(!tilefinch_view_answer_link(v, old, true));
    REQUIRE(tilefinch_view_cancel(v) && !tilefinch_view_answer_request(v, old, true));
    REQUIRE(!tilefinch_view_pending_request(v)
        && (tilefinch_view_step(v, 0).changes & TILEFINCH_CHANGE_REQUEST));
    REQUIRE(tilefinch_view_activate(v) && tilefinch_view_poll_event(v, &event));
    REQUIRE(event.request_id != old && tilefinch_view_answer_request(v, event.request_id, true));
    REQUIRE(!tilefinch_view_answer_request(v, event.request_id, true));
    REQUIRE(tilefinch_view_load_html(v, url, cancel, sizeof(cancel)-1));
    REQUIRE(tilefinch_view_focus(v, true) && tilefinch_view_activate(v));
    REQUIRE(!tilefinch_view_poll_event(v, &event));
    REQUIRE(tilefinch_view_load_html(v, url, pick, sizeof(pick)-1));
    REQUIRE(tilefinch_view_focus(v, true) && tilefinch_view_activate(v));
    REQUIRE(tilefinch_view_poll_event(v, &event) && event.kind == TILEFINCH_EVENT_FILE_INPUT);
    old = event.request_id;
    REQUIRE(!tilefinch_view_answer_file(v, old, "/tmp/no", "", "abc", 3));
    REQUIRE(!tilefinch_view_answer_file(v, old, "huge", "", "abc", TILEFINCH_FILE_LIMIT+1));
    REQUIRE(!tilefinch_view_answer_request(v, old, true));
    REQUIRE(tilefinch_view_answer_file(v, old, "photo.bin", "image/png", "a\0b", 3));
    REQUIRE(painted(v, 0x001f));
    REQUIRE(tilefinch_view_activate(v) && tilefinch_view_poll_event(v, &event));
    old = event.request_id;
    REQUIRE(tilefinch_view_load_html(v, url, movie, sizeof(movie)-1));
    REQUIRE(!tilefinch_view_answer_file(v, old, "old", "", "abc", 3));
    REQUIRE(tilefinch_view_focus(v, true) && tilefinch_view_activate(v));
    REQUIRE(tilefinch_view_poll_event(v, &event) && event.kind == TILEFINCH_EVENT_VIDEO);
    REQUIRE(!strcmp(event.url, "https://local.test/film.mp4"));
    REQUIRE(tilefinch_view_answer_request(v, event.request_id, true));
    REQUIRE(tilefinch_view_player_state(v, event.request_id, TILEFINCH_PLAYER_PLAYING, 1, 5));
    REQUIRE(tilefinch_view_load_html(v, url, get, sizeof(get)-1));
    REQUIRE(!tilefinch_view_player_state(v, event.request_id, TILEFINCH_PLAYER_ENDED, 5, 5));
    TilefinchFailure failure;
    REQUIRE(!tilefinch_view_navigate(v, "invalid") && tilefinch_view_failure(v, &failure)
        && failure.code == TILEFINCH_FAILURE_INVALID && !failure.can_retry
        && failure.retained_document && failure.page_loaded);
    REQUIRE(tilefinch_view_step(v, 0).changes & TILEFINCH_CHANGE_ERROR);
    REQUIRE(!tilefinch_view_load_html(v, url, get, SIZE_MAX) && tilefinch_view_failure(v, &failure)
        && failure.code == TILEFINCH_FAILURE_LIMIT && failure.operation == TILEFINCH_OPERATION_LOCAL);
    REQUIRE(tilefinch_view_step(v, 0).changes & TILEFINCH_CHANGE_ERROR);
    REQUIRE(tilefinch_view_destroy(v));
    return 0;
}

/* Alternate owners without closing the previous parser, then release each
   possible anchor first. The survivor must still parse and repaint. */
static int independent_contexts(bool reverse)
{
    unsigned count[3] = {0};
    TilefinchContext *ctx[3];
    TilefinchView *v[3];
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.width = 320;
    cfg.height = 180;
    cfg.handle_downloads = true;
    const char html[] = "<body style='background:red'><script>"
        "if(confirm('Ready?'))document.body.style.backgroundColor='blue'</script>";
    for (int i = 0; i < 3; ++i) {
        TilefinchHostServices h = {.struct_size = sizeof(h), .context = count+i, .page_dialog = dialog, .read_asset = assets};
        cfg.context = ctx[i] = tilefinch_context_create((16u + (unsigned)i * 8u) * 1024u * 1024u, &h);
        REQUIRE(ctx[i]);
        v[i] = tilefinch_view_create(&cfg, NULL, 0);
        REQUIRE(v[i] && tilefinch_view_load_html(v[i], "https://local.test/", html, sizeof(html)-1));
        REQUIRE(count[i] == 1 && painted(v[i], 0x001f));
    }
    REQUIRE(tilefinch_view_open_downloads(v[0], "queue-a"));
    REQUIRE(!tilefinch_view_open_downloads(v[1], "./queue-a/."));
    REQUIRE(tilefinch_view_open_downloads(v[1], "queue-b"));
    REQUIRE(tilefinch_view_open_downloads(v[2], "queue-c"));
    cfg.context = ctx[0];
    cfg.replay_directory = "services-trace";
    REQUIRE(!tilefinch_view_create(&cfg, NULL, 0));
    for (int i = 0; i < 3; ++i) {
        TilefinchMemory before, after;
        int peer = (i + 1) % 3;
        REQUIRE(tilefinch_context_memory(ctx[peer], &before));
        REQUIRE(tilefinch_view_load_html_file(v[i], "https://local.test/", "page"));
        REQUIRE(painted(v[i], 0xf800) && count[i] == 3);
        REQUIRE(tilefinch_context_memory(ctx[peer], &after));
        REQUIRE(before.current_bytes == after.current_bytes && before.peak_bytes == after.peak_bytes);
    }
    if (tilefinch_features() & TILEFINCH_FEATURE_WASM) {
        /* Concurrent WebAssembly instances across three independent contexts:
           - distinct JS import bindings per context (env.bump)
           - Memory.prototype.grow() on a module with no memory.grow bytecode
           - per-context TILEFINCH_WASM_RUNTIME_BYTES cap isolation
           - destroying the first context releases its budget to zero while
             surviving contexts keep growing memory and invoking imports. */
        const char wasm_cap_html[] = "<body style='background:red'><script>"
            "const b=new Uint8Array(262169);"
            "b.set([0,97,115,109,1,0,0,0,5,3,1,0,4,11,136,128,16,1,0,65,0,11,128,128,16]);"
            "const m=new WebAssembly.Module(b);"
            "window.__wasmHold=[];let hitCap=false;"
            "for(let k=0;k<32;k++){try{window.__wasmHold.push(new WebAssembly.Instance(m));}"
            "catch(e){hitCap=true;break;}}"
            "if(hitCap&&window.__wasmHold.length>0)"
            "document.body.style.backgroundColor='blue';"
            "</script>";
        const char wasm_tmpl[] = "<body style='background:red'><script>"
            "const b=new Uint8Array(["
            "0,97,115,109,1,0,0,0,"
            "1,6,1,96,1,127,1,127,"
            "2,12,1,3,101,110,118,4,98,117,109,112,0,0,"
            "3,2,1,0,"
            "5,4,1,1,1,4,"
            "7,13,2,3,109,101,109,2,0,3,114,117,110,0,1,"
            "10,11,1,9,0,32,0,40,2,0,16,0,11]);"
            "const delta=%d;"
            "const inst=new WebAssembly.Instance(new WebAssembly.Module(b),"
            "{env:{bump:function(x){return x+delta;}}});"
            "window.__wasmInst=inst;"
            "const mem=inst.exports.mem;"
            "if(mem.grow(1)===1){"
            "new Int32Array(mem.buffer)[16384]=7;"
            "if(inst.exports.run(65536)===7+delta)"
            "document.body.style.backgroundColor='blue';"
            "}"
            "setTimeout(function(){"
            "if(mem.grow(1)===2){"
            "new Int32Array(mem.buffer)[32768]=12;"
            "if(inst.exports.run(131072)===12+delta)"
            "document.body.style.backgroundColor='red';"
            "}"
            "},30);"
            "</script>";
        /* Verify linear memory itself is charged to the owning context budget
           (64 KiB vs 1 MiB must increase reported current_bytes by ~960 KiB). */
        {
            const char wasm_mem_tmpl[] = "<body style='background:red'><script>"
                "const b=new Uint8Array([0,97,115,109,1,0,0,0,5,3,1,0,%u,"
                "7,7,1,3,109,101,109,2,0]);"
                "window.__wasmMem=new WebAssembly.Instance(new WebAssembly.Module(b));"
                "const u=new Uint8Array(window.__wasmMem.exports.mem.buffer);"
                "u[u.length-1]=7;"
                "if(u.length===%u)document.body.style.backgroundColor='blue';"
                "</script>";
            char page[512];
            int len = snprintf(page, sizeof(page), wasm_mem_tmpl, 1u, 65536u);
            REQUIRE(len > 0 && (size_t)len < sizeof(page));
            REQUIRE(tilefinch_view_load_html(v[0], "https://local.test/wasm-64k", page, (size_t)len));
            REQUIRE(painted(v[0], 0x001f));
            TilefinchMemory mem_64k, mem_1m;
            REQUIRE(tilefinch_context_memory(ctx[0], &mem_64k));
            len = snprintf(page, sizeof(page), wasm_mem_tmpl, 16u, 16u * 65536u);
            REQUIRE(len > 0 && (size_t)len < sizeof(page));
            REQUIRE(tilefinch_view_load_html(v[0], "https://local.test/wasm-1m", page, (size_t)len));
            REQUIRE(painted(v[0], 0x001f));
            REQUIRE(tilefinch_context_memory(ctx[0], &mem_1m));
            REQUIRE(mem_1m.current_bytes >= mem_64k.current_bytes + 15u * 65536u - 16384u);
        }
        /* First fill ctx[0]'s per-context Wasm cap, proving ctx[1] and ctx[2]
           are isolated and still instantiate, grow memory, and call imports. */
        REQUIRE(tilefinch_view_load_html(v[0], "https://local.test/wasm-cap",
            wasm_cap_html, sizeof(wasm_cap_html)-1));
        REQUIRE(painted(v[0], 0x001f));
        for (int i = 1; i < 3; ++i) {
            char page[1024];
            int len = snprintf(page, sizeof(page), wasm_tmpl, (i + 1) * 10);
            REQUIRE(len > 0 && (size_t)len < sizeof(page));
            REQUIRE(tilefinch_view_load_html(v[i], "https://local.test/wasm", page, (size_t)len));
            REQUIRE(painted(v[i], 0x001f));
        }
        /* Now replace v[0]'s capped page with its own import+grow instance so
           all three contexts hold live instances with distinct imports. */
        {
            char page[1024];
            int len = snprintf(page, sizeof(page), wasm_tmpl, 10);
            REQUIRE(len > 0 && (size_t)len < sizeof(page));
            REQUIRE(tilefinch_view_load_html(v[0], "https://local.test/wasm", page, (size_t)len));
            REQUIRE(painted(v[0], 0x001f));
        }
        int first = reverse ? 2 : 0;
        REQUIRE(tilefinch_view_destroy(v[first]));
        v[first] = NULL;
        TilefinchMemory mem;
        REQUIRE(tilefinch_context_memory(ctx[first], &mem) && mem.current_bytes == 0);
        REQUIRE(tilefinch_context_destroy(ctx[first]));
        ctx[first] = NULL;
        for (int i = 0; i < 3; ++i) {
            if (!v[i]) continue;
            REQUIRE(painted(v[i], 0xf800));
            REQUIRE(tilefinch_view_destroy(v[i]) && tilefinch_context_destroy(ctx[i]));
        }
        return 0;
    }
    for (int i = 0; i < 3; ++i) {
        int n = reverse ? 2-i : i;
        REQUIRE(tilefinch_view_load_html(v[n], "https://local.test/", html, sizeof(html)-1));
        REQUIRE(count[n] == 4 && painted(v[n], 0x001f));
        REQUIRE(tilefinch_view_destroy(v[n]) && tilefinch_context_destroy(ctx[n]));
    }
    return 0;
}

int main(void)
{
    REQUIRE(tilefinch_api_version() == TILEFINCH_EMBED_API_VERSION);
    REQUIRE(TILEFINCH_COMPATIBLE(tilefinch_features()) && !TILEFINCH_COMPATIBLE(1u << 31));
    REQUIRE(!tilefinch_check_api(TILEFINCH_EMBED_API_VERSION - 1, 0,
        sizeof(TilefinchViewConfig), sizeof(TilefinchHostServices), sizeof(TilefinchStep),
        sizeof(TilefinchEvent)));
    REQUIRE(!tilefinch_check_api(TILEFINCH_EMBED_API_VERSION, 0,
        sizeof(TilefinchViewConfig) - 1, sizeof(TilefinchHostServices), sizeof(TilefinchStep),
        sizeof(TilefinchEvent)));
    REQUIRE(!output() && !retained_rows() && !wide_view() && !library_identity());
    REQUIRE(!profile_test(false) && !profile_test(true));
    REQUIRE(!persistent_profile());
    REQUIRE(!custom_assets());
    REQUIRE(!independent_contexts(false) && !independent_contexts(true));
    REQUIRE(!separate_downloads());
    REQUIRE(!page_tools());
    REQUIRE(!native_actions());
    unsigned calls = 0;
    TilefinchHostServices host = {.struct_size = sizeof(host), .context = &calls, .page_dialog = dialog};
    size_t limit = 16u * 1024u * 1024u;
    TilefinchContext *ctx = tilefinch_context_create(limit, &host);
    REQUIRE(ctx);
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = ctx;
    cfg.defer_links = true;
    cfg.width = 320;
    cfg.height = 180;
    char err[128], url[128];
    TilefinchView *a = tilefinch_view_create(&cfg, err, sizeof(err));
    REQUIRE(a && !tilefinch_context_destroy(ctx));
    const char first[] = "<!doctype html><title>A</title><body style='background:black'>"
        "<a href='/next'>Jump</a><div style='height:640px'></div><div id=end>End</div>"
        "<script>window.mark=1;if(confirm('Ready?'))document.body.style.backgroundColor='red'</script>";
    const char second[] = "<!doctype html><title>B</title><body style='background:black'>"
        "<script>if(!window.mark)document.body.style.backgroundColor='blue'</script>";
    REQUIRE(tilefinch_view_load_html(a, "https://local.test/a", first, sizeof(first)-1));
    TilefinchStep start = tilefinch_view_step(a, 16);
    REQUIRE((start.changes & TILEFINCH_CHANGE_LOCATION) &&
        (start.changes & TILEFINCH_CHANGE_TITLE) && start.progress_per_mille == 1000);
    REQUIRE(calls == 1 && (start.paint == TILEFINCH_PAINT_READY
        ? start.frame.pixels[80 * start.frame.stride_pixels + 100] == 0xf800 : painted(a, 0xf800)));
    TilefinchStep idle;
    for (int i = 0; i < 40; ++i) idle = tilefinch_view_step(a, 16);
    REQUIRE(idle.next_wakeup_ms == 100 && idle.changes == 0);
    TilefinchMemory solo, both, end;
    REQUIRE(tilefinch_context_memory(ctx, &solo) && solo.views == 1 && solo.current_bytes);
    /* A failed admission can't strand the first view's allocation owner. */
    cfg.sans_font_path = "absent-fixture/no-font.ttf";
    REQUIRE(!tilefinch_view_create(&cfg, err, sizeof(err)));
    cfg.sans_font_path = NULL;
    REQUIRE(tilefinch_context_memory(ctx, &end) && end.current_bytes == solo.current_bytes);
    TilefinchView *b = tilefinch_view_create(&cfg, err, sizeof(err));
    REQUIRE(b && !tilefinch_view_create(&cfg, err, sizeof(err)));
    REQUIRE(tilefinch_view_load_html(b, "https://local.test/b", second, sizeof(second)-1));
    REQUIRE(painted(b, 0x001f));
    REQUIRE(tilefinch_context_memory(ctx, &both) && both.views == 2
        && both.limit_bytes == limit && both.current_bytes > solo.current_bytes
        && both.peak_bytes <= limit);
    REQUIRE(tilefinch_view_focus(a, true));
    REQUIRE(!tilefinch_view_resize(a, 0, 200));
    REQUIRE(tilefinch_view_resize(a, 180, 320));
    REQUIRE(tilefinch_view_focused_link(a, url, sizeof(url)) && !strcmp(url, "https://local.test/next"));
    TilefinchStep resized;
    for (int i = 0; i < 100; ++i) {
        resized = tilefinch_view_step(a, 16);
        if (resized.paint == TILEFINCH_PAINT_READY) break;
    }
    REQUIRE(resized.paint == TILEFINCH_PAINT_READY && resized.frame.width == 180 &&
        resized.frame.height == 320 && resized.frame.pixels[180 * 200 + 100] == 0xf800);
    REQUIRE(tilefinch_view_zoom(a, 125) && tilefinch_view_resize(a, 320, 180));
    REQUIRE(calls == 1);
    uint64_t id;
    REQUIRE(link(a, &id) && !tilefinch_view_activate(a));
    REQUIRE(!tilefinch_view_answer_link(b, id, true));
    REQUIRE(tilefinch_view_answer_link(a, id, false) && !tilefinch_view_answer_link(a, id, true));
    REQUIRE(link(a, &id) && tilefinch_view_cancel(a) && !tilefinch_view_answer_link(a, id, true));
    REQUIRE(tilefinch_view_location(a, url, sizeof(url)) && !strcmp(url, "https://local.test/a"));
    REQUIRE(tilefinch_view_location(b, url, sizeof(url)) && !strcmp(url, "https://local.test/b"));
    TilefinchViewState state;
    REQUIRE(tilefinch_view_state(b, &state) && !state.can_back && !state.scroll_y);
    REQUIRE(tilefinch_view_destroy(b));
    REQUIRE(tilefinch_view_load_html(a, "https://local.test/a", first, sizeof(first)-1));
    REQUIRE(tilefinch_view_focus(a, true) && link(a, &id));
    REQUIRE(tilefinch_view_load_html(a, "https://local.test/b", second, sizeof(second)-1));
    REQUIRE(!tilefinch_view_answer_link(a, id, true));
    b = tilefinch_view_create(&cfg, err, sizeof(err));
    REQUIRE(b && tilefinch_view_destroy(a));
    REQUIRE(tilefinch_view_load_html(b, "https://local.test/b", second, sizeof(second)-1));
    REQUIRE(painted(b, 0x001f));
    TilefinchWorkLimits limits;
    tilefinch_work_limits_init(&limits);
    limits.callbacks = 0;
    REQUIRE(!tilefinch_view_set_work_limits(b, &limits));
    limits.callbacks = 2;
    limits.paint_tiles = 1;
    REQUIRE(tilefinch_view_set_work_limits(b, &limits));
    const char reload[] = "<!doctype html><meta http-equiv=refresh content=1><p>One</p>";
    REQUIRE(tilefinch_view_load_html(b, "https://local.test/news", reload, sizeof(reload)-1));
    (void)tilefinch_view_step(b, 0);
    tilefinch_view_note_user_input(b);
    for (unsigned i = 0; i < 40; ++i)
        REQUIRE(tilefinch_view_step(b, 100).navigation == TILEFINCH_NAV_SUCCEEDED);
    TilefinchEvent notice;
    REQUIRE(tilefinch_view_poll_event(b, &notice) && notice.kind == TILEFINCH_EVENT_REFRESH_OFFERED);
    REQUIRE(!tilefinch_view_poll_event(b, &notice));
    const char edit[] = "<meta name=viewport content='width=device-width'><input value='abc'>"
        "<input type=password value='test'><div style='height:2000px'></div>";
    REQUIRE(tilefinch_view_load_html(b, "https://local.test/form", edit, sizeof(edit)-1));
    REQUIRE(!tilefinch_view_input(b, &(TilefinchPageInput){0}));
    REQUIRE(!tilefinch_view_input(b, &(TilefinchPageInput){
        .kind = TILEFINCH_INPUT_SPATIAL, .direction = (TilefinchDirection)99}));
    REQUIRE(!tilefinch_view_input(b, &(TilefinchPageInput){
        .kind = TILEFINCH_INPUT_FOCUS_AT, .x = -1}));
    REQUIRE(tilefinch_view_input(b, &(TilefinchPageInput){.kind = TILEFINCH_INPUT_NEXT}));
    REQUIRE(tilefinch_view_select(b, 1, 2) && tilefinch_view_begin_composition(b));
    REQUIRE(!tilefinch_view_insert_text(b, "no", 2) && !tilefinch_view_backspace(b));
    REQUIRE(tilefinch_view_end_composition(b, "é", 2) && !tilefinch_view_select(b, 2, 3));
    REQUIRE(tilefinch_view_key(b, TILEFINCH_KEY_SELECT_ALL, false));
    REQUIRE(tilefinch_view_copy_selection(b, url, sizeof(url)) && !strcmp(url, "aéc"));
    REQUIRE(tilefinch_view_begin_composition(b) && tilefinch_view_focus(b, true));
    REQUIRE(!tilefinch_view_end_composition(b, "misdirected", 11));
    REQUIRE(tilefinch_view_key(b, TILEFINCH_KEY_SELECT_ALL, false));
    REQUIRE(!tilefinch_view_copy_selection(b, url, sizeof(url)) && !*url);
    REQUIRE(tilefinch_view_touch(b, TILEFINCH_POINTER_DOWN, 120, 130));
    REQUIRE(tilefinch_view_touch(b, TILEFINCH_POINTER_UP, 120, 10));
    REQUIRE(tilefinch_view_state(b, &state) && state.scroll_y > 0);
    REQUIRE(tilefinch_view_destroy(b));
    REQUIRE(tilefinch_context_memory(ctx, &end) && !end.views && !end.current_bytes);
    REQUIRE(tilefinch_context_destroy(ctx));
    printf("Two views: %zu bytes, peak %zu / %zu, retained %zu\n",
           both.current_bytes, end.peak_bytes, limit, end.current_bytes);
    return 0;
}

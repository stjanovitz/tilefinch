#include <tilefinch/application.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "app:%d %s\n",__LINE__,#x); return 1; } } while (0)
#define ASSET(path, mime, data) {path, mime, data, sizeof(data)-1}
typedef struct { unsigned missing, blocked, logs, warnings, errors; } Reports;

static void report(void *user, TilefinchAppDiagnostic kind, const char *text)
{
    Reports *r = user;
    fprintf(stderr,"[%d] %s\n", kind, text);
    if (kind == TILEFINCH_APP_MISSING && !strcmp(text, "/missing.json")) ++r->missing;
    if (kind == TILEFINCH_APP_BLOCKED) ++r->blocked;
    if (kind == TILEFINCH_APP_LOG && !strcmp(text, "Panel 42 [value]")) ++r->logs;
    if (kind == TILEFINCH_APP_WARNING) ++r->warnings;
    if (kind == TILEFINCH_APP_ERROR) ++r->errors;
}

static bool shows(TilefinchView *v, const char *expected)
{
    char title[128] = "";
    for (unsigned i = 0; i < 64; ++i) {
        tilefinch_view_step(v, 10);
        if (tilefinch_view_title(v, title, sizeof(title)) && !strcmp(title, expected)) return true;
    }
    fprintf(stderr, "wanted %s got %s (%s)\n", expected, title, tilefinch_view_error(v));
    return false;
}

typedef struct {
    unsigned ticks, loop, rejected, quiet, skipped_errors, order;
    bool error, crash, logs_skipped, later, after;
} Diagnostics;

static void diagnose(void *user, TilefinchAppDiagnostic kind, const char *text)
{
    Diagnostics *d = user;
    unsigned skipped = 0;
    char what[8] = "";
    if (sscanf(text, "%u %7s reports skipped", &skipped, what) == 2) {
        if (kind == TILEFINCH_APP_WARNING && !strcmp(what, "log") &&
            skipped == 20) d->logs_skipped = true;
        if (kind == TILEFINCH_APP_ERROR && !strcmp(what, "error")) d->skipped_errors += skipped;
        return;
    }
    if (kind == TILEFINCH_APP_LOG && !strcmp(text, "tick")) ++d->ticks;
    if (kind == TILEFINCH_APP_LOG && !strcmp(text, "later")) d->later = d->logs_skipped;
    if (kind != TILEFINCH_APP_ERROR) return;
    if (!strcmp(text, "sensor failed")) d->error = true;
    if (strstr(text, "late crash")) d->crash = true;
    if (!strcmp(text, "Uncaught (in promise) Error: lost reply")) ++d->rejected;
    if (strstr(text, "Error: quiet") || strstr(text, "Error: caught")) ++d->quiet;
    if (strstr(text, "Error: loop")) ++d->loop;
    if (!strcmp(text, "after")) d->after = d->skipped_errors != 0;
}

/* Logs cannot silence errors, errors are never silenced for good and a
   throwing timer cannot flood the host. Times are stepped milliseconds. */
static int diagnostics(void)
{
    static const TilefinchAppAsset page[] = {ASSET("/index.html","text/html",
        "<title>d</title><script>"
        "document.title=navigator.sendBeacon('/beacon','x');"
        "for(let i=0;i<84;i++)console.log('tick');"
        "addEventListener('unhandledrejection',e=>{if(e.reason.message==='quiet')e.preventDefault()});"
        "setTimeout(()=>{console.error('sensor failed');throw Error('late crash')},20);"
        "setTimeout(()=>{Promise.reject(Error('lost reply'));Promise.reject(Error('quiet'));"
        "Promise.reject(Error('caught')).catch(()=>{})},30);"
        "setTimeout(()=>console.log('later'),300);"
        "setTimeout(()=>{const t=setInterval(()=>{throw Error('loop')},1);"
        "setTimeout(()=>clearInterval(t),2000)},400);"
        "setTimeout(()=>console.error('after'),4000)</script>")};
    Diagnostics d = {0};
    TilefinchAppConfig app = {sizeof(app), page, 1, diagnose, &d};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_app_context_create(16u<<20, NULL, &app);
    CHECK(cfg.context);
    TilefinchView *v = tilefinch_view_create(&cfg, NULL, 0);
    CHECK(v && tilefinch_view_launch_app(v, NULL));
    for (unsigned ms = 0; ms < 4200; ms += 10) tilefinch_view_step(v, 10);
    fprintf(stderr, "ticks=%u loop=%u skipped=%u\n", d.ticks, d.loop, d.skipped_errors);
    CHECK(d.ticks == TILEFINCH_APP_LOG_BURST && d.logs_skipped && d.later);
    CHECK(d.error && d.crash && d.rejected == 1 && !d.quiet);
    /* The loop ran for 2000 ms: at most the burst left plus refills. */
    CHECK(d.loop && d.loop <= TILEFINCH_APP_ERROR_BURST + 2000 / TILEFINCH_APP_ERROR_REFILL_MS + 1);
    CHECK(d.skipped_errors > 100 && d.after);
    char title[16] = "";
    CHECK(tilefinch_view_title(v, title, sizeof(title)) && !strcmp(title, "false"));
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

/* Reports of unhandled rejections, in arrival order. */
typedef struct { char text[16][96]; unsigned count; } Rejections;

static void rejected(void *user, TilefinchAppDiagnostic kind, const char *text)
{
    Rejections *r = user;
    if (kind == TILEFINCH_APP_ERROR && r->count < 16)
        snprintf(r->text[r->count++], sizeof r->text[0], "%s", text);
}

/* Runs the page with or without a report callback and returns, in the
   title, one letter per call of the page's own code. */
static int rejection_calls(bool watch, char *title, size_t size, Rejections *r)
{
    static const TilefinchAppAsset page[] = {ASSET("/index.html", "text/html",
        "<title>-</title><script>let seen='';const hit=c=>{seen+=c};"
        /* Every hook a report could run: toString, Symbol.toPrimitive,
           name/message/stack getters, proxy traps, instanceof, the
           event's accessors and the global String. */
        "const traps=(g,p,o,h)=>({get(t,k,r){hit(g);return Reflect.get(t,k,r)},"
        "getPrototypeOf(t){hit(p);return Reflect.getPrototypeOf(t)},"
        "getOwnPropertyDescriptor(t,k){hit(o);return Reflect.getOwnPropertyDescriptor(t,k)},"
        "has(t,k){hit(h);return Reflect.has(t,k)},ownKeys(t){hit(h);return Reflect.ownKeys(t)}});"
        "const hasInstance=Function.prototype[Symbol.hasInstance];"
        "Object.defineProperty(Error,Symbol.hasInstance,{value(v){hit('i');return hasInstance.call(this,v)}});"
        "const S=String;globalThis.String=function(v){hit('s');return S(v)};"
        "const reasonOf=Object.getOwnPropertyDescriptor(PromiseRejectionEvent.prototype,'reason').get;"
        "Object.defineProperty(PromiseRejectionEvent.prototype,'reason',{configurable:true,"
        "get(){hit('e');return reasonOf.call(this)}});"
        "const prevented=Object.getOwnPropertyDescriptor(Event.prototype,'defaultPrevented').get;"
        "Object.defineProperty(Event.prototype,'defaultPrevented',{configurable:true,"
        "get(){if(this instanceof PromiseRejectionEvent)hit('d');return prevented.call(this)}});"
        "const a=Error('a');a.toString=function(){hit('a');return 'custom a'};"
        "Object.defineProperty(a,'message',{get(){hit('A');return 'm'}});"
        "Object.defineProperty(a,'stack',{get(){hit('S');return 'at a'}});"
        "const b=Error('b');Object.defineProperty(b,'name',{get(){hit('b');return 'B'}});"
        "const c=Error('c');c[Symbol.toPrimitive]=h=>{hit('c');return 'C'};"
        "const p=new Proxy(Error('p'),traps('p','P','o','h'));"
        "const q=Error('q');Object.setPrototypeOf(q,new Proxy(Error.prototype,traps('q','Q','r','R')));"
        "const t={get then(){hit('t');return undefined},toString(){hit('T');return 'thenable'}};"
        /* Ordinary errors, reported as String(reason) gives them. */
        "class MyError extends Error{}MyError.prototype.name='MyError';"
        "class NamedError extends Error{constructor(m){super(m);this.name='NamedError'}}"
        "const gone=Error('gone');delete gone.message;"
        "const plain=[new DOMException('gone','AbortError'),new MyError('mine'),new NamedError('named'),"
        "Error(''),gone];"
        "for(const reason of [TypeError('plain'),42,Symbol('s'),a,b,c,p,q,t,...plain])Promise.reject(reason);"
        /* After the calls, the text String gives the ordinary errors. */
        "setTimeout(()=>{document.title='calls:'+seen+'|'+plain.map(S).join('|')},300)</script>")};
    TilefinchAppConfig app = {sizeof(app), page, 1, watch ? rejected : NULL, r};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_app_context_create(16u<<20, NULL, &app);
    CHECK(cfg.context);
    TilefinchView *v = tilefinch_view_create(&cfg, NULL, 0);
    CHECK(v && tilefinch_view_launch_app(v, NULL));
    bool done = false;
    for (unsigned ms = 0; ms < 2000 && !done; ms += 10) {
        tilefinch_view_step(v, 10);
        done = tilefinch_view_title(v, title, size) && !strncmp(title, "calls:", 6);
    }
    CHECK(done);
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

/* The reporter must not allocate a second copy of a large message. */
static int large_rejection(bool watch, size_t *peak)
{
    static const TilefinchAppAsset page[] = {ASSET("/index.html", "text/html",
        "<script>const e=Error('x'.repeat(524288));e.toString=()=>'short';"
        "Promise.reject(e)</script>")};
    Rejections r = {0};
    TilefinchAppConfig app = {sizeof app, page, 1, watch ? rejected : NULL, &r};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_app_context_create(16u<<20, NULL, &app);
    CHECK(cfg.context);
    TilefinchView *v = tilefinch_view_create(&cfg, NULL, 0);
    CHECK(v && tilefinch_view_launch_app(v, NULL));
    for (int i=0;i<60;++i) tilefinch_view_step(v,16);
    CHECK(!watch || (r.count == 1 && strstr(r.text[0], "[long string]")));
    TilefinchMemory m;
    CHECK(tilefinch_context_memory(cfg.context, &m));
    *peak = m.peak_bytes;
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

/* Reporting unhandled rejections runs none of the page's code: the page
   sees the same calls, in the same order, with and without a callback. */
static int rejection_effects(void)
{
    size_t off, on;
    CHECK(!large_rejection(false,&off) && !large_rejection(true,&on));
    CHECK(on <= off || on-off < 65536);
    char quiet[256] = "", watched[256] = "";
    Rejections r = {0};
    CHECK(!rejection_calls(false, quiet, sizeof quiet, &r) && r.count == 0);
    CHECK(!rejection_calls(true, watched, sizeof watched, &r));
    fprintf(stderr, "without report %s\nwith report    %s\n", quiet, watched);
    /* The engine's own reporting reads each reason once: not a vacuous
       comparison. */
    CHECK(strchr(quiet, 'a') && strchr(quiet, 'b') && strchr(quiet, 'c') && strchr(quiet, 'T'));
    CHECK(!strcmp(quiet, watched));
    CHECK(strstr(quiet, "|AbortError: gone|MyError: mine|NamedError: named|Error|Error"));
    static const char *const expected[] = {
        "Uncaught (in promise) TypeError: plain", "Uncaught (in promise) 42",
        "Uncaught (in promise) Symbol(s)", "Uncaught (in promise) [value]",
        "Uncaught (in promise) [value]", "Uncaught (in promise) Error: c",
        "Uncaught (in promise) [value]", "Uncaught (in promise) [value]",
        "Uncaught (in promise) [value]", "Uncaught (in promise) AbortError: gone",
        "Uncaught (in promise) MyError: mine", "Uncaught (in promise) NamedError: named",
        "Uncaught (in promise) Error", "Uncaught (in promise) Error"};
    CHECK(r.count == sizeof expected / sizeof *expected);
    for (unsigned i = 0; i < r.count; ++i) {
        if (strcmp(r.text[i], expected[i])) fprintf(stderr, "report %u: %s\n", i, r.text[i]);
        CHECK(!strcmp(r.text[i], expected[i]));
    }
    return 0;
}

typedef struct { unsigned left, memory; } Departures;

static void departed(void *user, TilefinchAppDiagnostic kind, const char *text)
{
    Departures *d = user;
    if (kind != TILEFINCH_APP_ERROR) return;
    if (!strcmp(text, "app left its launched document; host API ended")) ++d->left;
    if (!strcmp(text, "app script stopped at its memory limit; host API ended")) ++d->memory;
}

/* Steps until the bridge document ends. Returns that step's change flags. */
static unsigned until_departed(TilefinchView *v, unsigned steps)
{
    for (unsigned i = 0; i < steps; ++i) {
        TilefinchStep s = tilefinch_view_step(v, 16);
        TilefinchBridgeRequest r;
        while (tilefinch_bridge_poll(v, &r)) {}
        if (!tilefinch_bridge_document(v)) return s.changes | 0x80000000u;
    }
    return 0;
}

static TilefinchTabSource network(void *user, const char *url, const char **data, size_t *length)
{
    (void)user; (void)url; (void)data; (void)length;
    return TILEFINCH_TAB_NETWORK;
}

/* Launches a one-page app with a bridge in a fresh context. */
static TilefinchView *launch_one(TilefinchViewConfig *cfg, const char *html, Departures *d,
                                 TilefinchBridgeConfig *api)
{
    /* Assets are borrowed until context destruction; one context at a time. */
    static TilefinchAppAsset page;
    page = (TilefinchAppAsset){"/index.html", "text/html", html, strlen(html)};
    TilefinchAppConfig app = {sizeof(app), &page, 1, departed, d};
    tilefinch_view_config_init(cfg);
    /* Lets a host reload of the launched document reach the transport. */
    cfg->resolve_pages = true;
    cfg->tab_source = network;
    cfg->context = tilefinch_app_context_create(16u<<20, NULL, &app);
    TilefinchView *v = cfg->context ? tilefinch_view_create(cfg, NULL, 0) : NULL;
    static const char *const topics[] = {"t"};
    tilefinch_bridge_config_init(api);
    api->events = topics;
    api->event_count = 1;
    return v && tilefinch_view_launch_app(v, api) && tilefinch_bridge_document(v) ? v : NULL;
}

/* The host hears when its bridge document ends, and a host reload never
   swaps in a copy without the grant. */
static int departures(void)
{
    TilefinchViewConfig cfg;
    TilefinchBridgeConfig api;
    Departures d = {0};

    /* The page reloads itself: BRIDGE on the step the document ends. */
    TilefinchView *v = launch_one(&cfg, "<title>r</title><script>"
        "if(window.tilefinch)setTimeout(()=>location.reload(),30)</script>", &d, &api);
    CHECK(v);
    unsigned changes = until_departed(v, 40);
    CHECK(changes & 0x80000000u && changes & TILEFINCH_CHANGE_BRIDGE);
    CHECK(d.left == 1 && !d.memory);
    for (int i = 0; i < 8; ++i)
        CHECK(!(tilefinch_view_step(v, 16).changes & TILEFINCH_CHANGE_BRIDGE));
    /* Control: reloading the bridgeless copy is allowed and reports nothing. */
    CHECK(tilefinch_view_reload(v));
    for (int i = 0; i < 40; ++i) tilefinch_view_step(v, 16);
    CHECK(tilefinch_view_step(v, 16).navigation == TILEFINCH_NAV_SUCCEEDED);
    CHECK(!tilefinch_bridge_document(v) && d.left == 1);
    /* A host relaunch is not a departure. */
    CHECK(tilefinch_view_launch_app(v, &api) && tilefinch_view_launch_app(v, NULL));
    CHECK(!(tilefinch_view_step(v, 16).changes & TILEFINCH_CHANGE_BRIDGE));
    CHECK(!tilefinch_bridge_document(v) && d.left == 1);
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));

    /* A host reload of a bridged document is refused and changes nothing. */
    v = launch_one(&cfg, "<title>q</title><script>tilefinch.watch('t',v=>{})</script>", &d, &api);
    CHECK(v);
    uint64_t doc = tilefinch_bridge_document(v);
    for (int i = 0; i < 8; ++i) tilefinch_view_step(v, 16);
    CHECK(!tilefinch_view_reload(v));
    for (int i = 0; i < 8; ++i) tilefinch_view_step(v, 16);
    CHECK(tilefinch_bridge_document(v) == doc && d.left == 1);
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));

    /* The script realm stops at its memory limit. */
    v = launch_one(&cfg, "<title>m</title><script>let keep=[],n=0;"
        "tilefinch.watch('t',v=>{document.title='t'+v});"
        "setInterval(()=>{for(let i=0;i<40;i++)keep.push(new Array(4096).fill(n++))},5)</script>",
        &d, &api);
    CHECK(v);
    changes = until_departed(v, 4000);
    CHECK(changes & 0x80000000u && changes & TILEFINCH_CHANGE_BRIDGE);
    CHECK(d.memory == 1 && d.left == 1);
    CHECK(!tilefinch_view_reload(v));
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

static void broke(void *user, TilefinchAppDiagnostic kind, const char *text)
{
    if (kind == TILEFINCH_APP_ERROR && strstr(text, "Error: listener broke")) ++*(unsigned *)user;
}

/* A listener that throws is an ordinary uncaught error: window.onerror and
   the host hear of it, its DOM change is painted and later events arrive. */
static int listener_throws(void)
{
    static const char html[] = "<body style='margin:0'><script>let errors=0;"
        "onerror=()=>{errors++};tilefinch.on('a',x=>{if(x===1){document.body.innerHTML="
        "\"<div style='width:100px;height:100px;background:#00f'></div>\";"
        "throw Error('listener broke')}document.title='second:'+errors})</script>";
    static const TilefinchAppAsset page[] = {{"/index.html", "text/html", html, sizeof(html) - 1}};
    static const char *const topics[] = {"a"};
    unsigned reported = 0;
    TilefinchAppConfig app = {sizeof(app), page, 1, broke, &reported};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_app_context_create(16u<<20, NULL, &app);
    CHECK(cfg.context);
    TilefinchView *v = tilefinch_view_create(&cfg, NULL, 0);
    TilefinchBridgeConfig api;
    tilefinch_bridge_config_init(&api);
    api.events = topics;
    api.event_count = 1;
    CHECK(v && tilefinch_view_launch_app(v, &api));
    for (int i = 0; i < 8; ++i) tilefinch_view_step(v, 16);
    uint64_t doc = tilefinch_bridge_document(v);
    CHECK(tilefinch_bridge_emit(v, doc, "a", (TilefinchBridgeValue){TILEFINCH_BRIDGE_JSON, "1", 1}));
    bool blue = false;
    for (int i = 0; i < 16 && !blue; ++i) {
        TilefinchStep s = tilefinch_view_step(v, 16);
        CHECK(s.paint != TILEFINCH_PAINT_FAILED);
        blue = s.paint == TILEFINCH_PAINT_READY &&
               s.frame.pixels[10 * s.frame.stride_pixels + 10] == 0x001f;
    }
    CHECK(blue && reported == 1 && tilefinch_bridge_document(v) == doc);
    CHECK(tilefinch_bridge_emit(v, doc, "a", (TilefinchBridgeValue){TILEFINCH_BRIDGE_JSON, "2", 1}));
    CHECK(shows(v, "second:1"));
    TilefinchFailure failure;
    CHECK(!tilefinch_view_failure(v, &failure) || failure.operation != TILEFINCH_OPERATION_SCRIPT);
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

int main(void)
{
    CHECK(!diagnostics());
    CHECK(!rejection_effects());
    CHECK(!departures());
    CHECK(!listener_throws());
    CHECK(TILEFINCH_COMPATIBLE(TILEFINCH_FEATURE_APPLICATION));
    static const TilefinchAppAsset assets[] = {
        ASSET("/index.html","text/html",
            "<!doctype html><title>Starting</title>"
            "<link rel=stylesheet href='css/base.css?v=1'>"
            "<a href='https://elsewhere.invalid/'>External</a>"
            "<script src='js/start.js'></script>"),
        ASSET("/css/base.css","text/css","a{font-size:23px}"),
        ASSET("/js/start.js","text/javascript",
            "console.log('Panel',42,{toString(){throw Error('coercion')}});"
            "console.warn('Hello');"
            "(async()=>{"
            "const r=await fetch('/state.json?key=123');"
            "const data=await r.json();"
            "for(const url of ['/missing.json?q=private','https://app.invalid.example/a']){"
            "try{await fetch(url);document.title='unexpected response';return}catch(e){}"
            "}"
            "document.title=data.name+':'+getComputedStyle(document.querySelector('a')).fontSize"
            "+':'+typeof window.tilefinch;"
            "if(window.tilefinch)tilefinch.invoke('ready');"
            "})().catch(e=>document.title=String(e))"),
        ASSET("/state.json","application/json","{\"name\":\"Loaded\"}")
    };
    Reports logs = {0};
    TilefinchAppConfig app = {sizeof(app),assets,sizeof(assets)/sizeof(*assets),report,&logs};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_app_context_create(16u<<20, NULL, &app);
    CHECK(cfg.context);
    TilefinchView *v = tilefinch_view_create(&cfg,NULL,0);
    CHECK(v);
    TilefinchBridgeConfig bridge;
    tilefinch_bridge_config_init(&bridge);
    bridge.methods = (const char *[]){"ready"};
    bridge.method_count = 1;
    CHECK(!tilefinch_view_load_app_html(v, TILEFINCH_APP_ORIGIN "/", "X", 1, &bridge));
    CHECK(tilefinch_view_launch_app(v,&bridge));
    CHECK(shows(v,"Loaded:23px:object"));
    CHECK(logs.missing && logs.blocked && logs.logs == 1 && logs.warnings == 1 && !logs.errors);
    TilefinchBridgeRequest call;
    CHECK(tilefinch_bridge_poll(v,&call) && !strcmp(call.name,"ready"));
    uint64_t old = tilefinch_bridge_document(v);
    CHECK(old && tilefinch_view_focus(v,true) && tilefinch_view_activate(v));
    TilefinchEvent event;
    CHECK(tilefinch_view_poll_event(v,&event) && event.kind == TILEFINCH_EVENT_LINK);
    CHECK(tilefinch_view_answer_link(v,event.request_id,false));
    CHECK(old == tilefinch_bridge_document(v));
    CHECK(tilefinch_view_launch_app(v,NULL));
    CHECK(!tilefinch_bridge_document(v));
    CHECK(!tilefinch_bridge_resolve(v,call.id,(TilefinchBridgeValue){TILEFINCH_BRIDGE_JSON,"0",1}));
    CHECK(shows(v,"Loaded:23px:undefined"));
    /* Both contexts use the same origin and names. The second context
       must see only its own files, including on a subsequent relaunch. */
    const TilefinchAppAsset other[] = {
        ASSET("/index.html","text/html","<title>Other</title><script src='/js/start.js'></script>"),
        ASSET("/js/start.js","text/javascript",
            "document.title='Second';setTimeout(()=>{throw Error('bad reading')},0)")
    };
    Reports second = {0};
    TilefinchAppConfig peer = {sizeof(peer),other,2,report,&second};
    TilefinchViewConfig cfg2 = cfg;
    cfg2.context = tilefinch_app_context_create(16u<<20,NULL,&peer);
    CHECK(cfg2.context);
    TilefinchView *v2 = tilefinch_view_create(&cfg2,NULL,0);
    CHECK(v2 && tilefinch_view_launch_app(v2,NULL));
    CHECK(shows(v2,"Second"));
    CHECK(tilefinch_view_launch_app(v,&bridge));
    for (int i=0; i<12; ++i) {
        tilefinch_view_step(v2,10);
        tilefinch_view_step(v,10);
    }
    CHECK(second.errors == 1 && !second.logs && !logs.errors);
    CHECK(shows(v,"Loaded:23px:object") && tilefinch_bridge_document(v) != old);
    CHECK(tilefinch_view_destroy(v2) && tilefinch_context_destroy(cfg2.context));
    CHECK(tilefinch_view_destroy(v));
    TilefinchMemory m;
    CHECK(tilefinch_context_memory(cfg.context,&m) && !m.current_bytes);
    CHECK(tilefinch_context_destroy(cfg.context));

    TilefinchAppAsset bad[] = {assets[0],assets[0]};
    app.assets = bad;
    app.count = 2;
    CHECK(!tilefinch_app_context_create(16u<<20,NULL,&app));
    bad[1].path = "/../index.html";
    CHECK(!tilefinch_app_context_create(16u<<20,NULL,&app));
    bad[1].path = "/file";
    bad[1].type = "text/plain\n";
    CHECK(!tilefinch_app_context_create(16u<<20,NULL,&app));
    bad[1].type = "text/plain";
    bad[1].size = TILEFINCH_APP_MAX_BYTES;
    CHECK(!tilefinch_app_context_create(16u<<20,NULL,&app));
    return 0;
}

/* Black-box fairness and deadlines, against the installed headers only. */
#ifdef TEST_APP_BRIDGE
#include <tilefinch/application.h>
#endif
#include <tilefinch/advanced.h>
#include <tilefinch/page_tools.h>
#include <tilefinch/scheduling.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"turn:%d %s\n",__LINE__,#x); return 1; } } while (0)
typedef struct {
    unsigned seen, timers, yields, frames, errors;
    uint64_t now;
    bool input, backward;
} Probe;

static uint64_t clock_us(void *user) { return ((Probe *)user)->now; }
#ifdef TEST_APP_BRIDGE
static bool input(void *user) { return ((Probe *)user)->input; }

static void report(void *user, TilefinchAppDiagnostic kind, const char *text)
{
    Probe *p = user;
    if (kind != TILEFINCH_APP_LOG) ++p->errors;
    else if (!strcmp(text,"item")) {
        ++p->seen;
        if (p->backward) p->now--;
        else p->now += 25;
    }
    else if (!strcmp(text,"timer")) ++p->timers;
    else if (!strcmp(text,"yield")) ++p->yields;
    else if (!strcmp(text,"frame")) ++p->frames;
}

static int chained_jobs(void)
{
    const char html[]="<script>tilefinch.on('item',()=>{let n=0;"
        "function job(){console.log('item');if(++n<12)Promise.resolve().then(job)}"
        "Promise.resolve().then(job);setTimeout(()=>console.log(n===12?'timer':'early'),0)})</script>";
    Probe p={.now=1000};
    TilefinchHostServices host={.struct_size=sizeof host,.context=&p,.monotonic_time_us=clock_us};
    TilefinchAppAsset asset={"/index.html","text/html",html,sizeof html-1};
    TilefinchAppConfig app={sizeof app,&asset,1,report,&p};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context=tilefinch_app_context_create(16u<<20,&host,&app);
    TilefinchBridgeConfig api;
    CHECK(cfg.context && tilefinch_bridge_config_init(&api));
    api.events=(const char*[]){"item"};
    api.event_count=1;
    TilefinchView *v=tilefinch_view_create(&cfg,NULL,0);
    CHECK(v && tilefinch_view_launch_app(v,&api));
    for (int i=0;i<12;i++) tilefinch_view_step(v,16);
    CHECK(tilefinch_bridge_emit(v,tilefinch_bridge_document(v),"item",
        (TilefinchBridgeValue){TILEFINCH_BRIDGE_JSON,"0",1}));
    TilefinchTurnOptions opt={.struct_size=sizeof opt,.budget_us=50};
    TilefinchTurnReport r={.struct_size=sizeof r};
    for (int i=0;i<30 && !p.timers;i++) {
        unsigned before=p.seen;
        TilefinchStep s=tilefinch_view_step_budgeted(v,16,&opt,&r);
        CHECK(p.seen-before<=2);
        if (p.seen<12 && p.seen!=before)
            CHECK(!p.timers && r.stop==TILEFINCH_TURN_TIME && !s.next_wakeup_ms);
    }
    CHECK(p.timers==1 && p.seen==12 && !p.errors);
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

static int flood(unsigned slots, bool timed, bool page_pressure)
{
    static const char html[] = "<script>"
        "let n=0,checked=0;tilefinch.on('item',async i=>{"
        "if(i!==n || checked!==n)console.error('order');"
        "n++;console.log('item');Promise.resolve().then(()=>checked++);"
        "if(n>1)return;setTimeout(()=>console.log('timer'),1);"
        "requestAnimationFrame(()=>console.log('frame'));"
        "await scheduler.yield();console.log('yield')})</script>";
    /* A long checkpoint must not let the next timer or message slip
       through. After it drains, both sources stay ready. */
    static const char busy[] = "<script>"
        "let n=0,pending=0;function spin(){if(pending)console.error('early timer');"
        "console.log('timer');setTimeout(spin,1)}setTimeout(spin,1);"
        "tilefinch.on('item',i=>{if(i!==n || pending)console.error('order');"
        "console.log('item');if(n++===0){pending=150;"
        "function job(){if(--pending)Promise.resolve().then(job)}job()}})</script>";
    Probe p = {.now=1000};
    TilefinchHostServices host = {.struct_size=sizeof(host), .context=&p, .monotonic_time_us=clock_us};
    const char *page = page_pressure ? busy : html;
    TilefinchAppAsset asset = {"/index.html","text/html",page,strlen(page)};
    TilefinchAppConfig app = {sizeof(app),&asset,1,report,&p};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_app_context_create(16u<<20,&host,&app);
    CHECK(cfg.context);
    TilefinchView *v = tilefinch_view_create(&cfg,NULL,0);
    CHECK(v);
    TilefinchWorkLimits w;
    tilefinch_work_limits_init(&w);
    w.callbacks = slots;
    CHECK(tilefinch_view_set_work_limits(v,&w));
    TilefinchBridgeConfig api;
    tilefinch_bridge_config_init(&api);
    api.events = (const char*[]){"item"};
    api.event_count = 1;
    CHECK(tilefinch_view_launch_app(v,&api));
    uint64_t id = tilefinch_bridge_document(v);
    TilefinchTurnOptions opt = {.struct_size=sizeof(opt), .user=&p, .input_pending=input};
    TilefinchTurnReport r = {.struct_size=sizeof(r)};
    TilefinchStep s = tilefinch_view_step_budgeted(v,16,&opt,&r);
    CHECK(!s.navigation_changed && !r.advanced && r.stop == TILEFINCH_TURN_TIME);
    p.input = true;
    opt.budget_us = timed ? 20 : 50000;
    s = tilefinch_view_step_budgeted(v,16,&opt,&r);
    CHECK(!s.navigation_changed && !r.advanced && r.stop == TILEFINCH_TURN_INPUT);
    p.input = false;
    s = tilefinch_view_step_budgeted(v,16,&opt,&r);
    CHECK(s.navigation_changed && r.advanced);
    for (int i=0;i<12;++i) tilefinch_view_step(v,16);
    p.timers = 0;
    unsigned sent = 0;
    for (unsigned step=0;step<12;++step) {
        for (unsigned j=0;j<slots;++j) {
            char buf[16];
            int n = snprintf(buf,sizeof(buf),"%u",sent);
            if (!tilefinch_bridge_emit(v,id,"item",(TilefinchBridgeValue){TILEFINCH_BRIDGE_JSON,buf,(size_t)n})) break;
            sent++;
        }
        unsigned before = p.seen;
        p.backward = timed && step == 0;
        s = tilefinch_view_step_budgeted(v,16,&opt,&r);
        CHECK(r.advanced && r.bridge_callbacks == p.seen-before && r.callbacks <= slots);
        if (p.backward) CHECK(r.stop == TILEFINCH_TURN_CLOCK_FAULT && p.seen == 1);
        else if (timed && r.bridge_callbacks) {
            CHECK(r.bridge_callbacks == 1 && r.stop == TILEFINCH_TURN_TIME);
            CHECK(r.elapsed_us == 25 && r.overrun_us == 5 && !s.next_wakeup_ms);
            CHECK(r.phase_us[TILEFINCH_PHASE_RUNTIME] == 25);
        }
        CHECK(p.seen-before <= slots);
    }
    CHECK(p.seen >= 4);
    if (page_pressure) CHECK(p.timers >= 4);
    else CHECK(p.yields == 1 && p.frames == 1 && p.timers == 1);
    for (int i=0;i<24;++i) tilefinch_view_step(v,16);
    CHECK(p.seen == sent && !p.errors);
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

/* Admits SETUP, then reports input before the page's runtime phase. */
static bool after_setup(void *user) { return ++*(unsigned *)user > 1; }

/* Bridge timeouts count step time for calls the host has not answered. A
   resolved reply whose delivery a budgeted turn deferred stays a reply. */
static int deferred_reply(void)
{
    static const char html[] = "<title>pending</title><script>"
        "const out=r=>r.then(v=>'reply:'+v,e=>e.name);"
        "Promise.all([out(tilefinch.invoke('m',null,{timeoutMs:40})),"
        "out(tilefinch.invoke('m',null,{timeoutMs:40}))])"
        ".then(r=>document.title=r.join())</script>";
    static const char *const methods[] = {"m"};
    TilefinchAppAsset asset = {"/index.html","text/html",html,sizeof(html)-1};
    TilefinchAppConfig app = {sizeof(app),&asset,1,NULL,NULL};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_app_context_create(16u<<20,NULL,&app);
    CHECK(cfg.context);
    TilefinchView *v = tilefinch_view_create(&cfg,NULL,0);
    TilefinchBridgeConfig api;
    CHECK(v && tilefinch_bridge_config_init(&api));
    api.methods = methods;
    api.method_count = 1;
    CHECK(tilefinch_view_launch_app(v,&api));
    TilefinchBridgeRequest first = {0}, second = {0};
    for (int i=0;i<8 && !second.id;++i) {
        tilefinch_view_step(v,1);
        if (!first.id) (void)tilefinch_bridge_poll(v,&first);
        if (first.id) (void)tilefinch_bridge_poll(v,&second);
    }
    CHECK(first.id && second.id && first.id != second.id);
    CHECK(tilefinch_bridge_resolve(v,first.id,(TilefinchBridgeValue){TILEFINCH_BRIDGE_JSON,"7",1}));
    unsigned probes = 0;
    TilefinchTurnOptions opt = {.struct_size=sizeof(opt), .budget_us=4000000000u,
                                .input_pending=after_setup, .user=&probes};
    TilefinchTurnReport r = {.struct_size=sizeof(r)};
    char title[64] = "";
    for (int i=0;i<6;++i) {
        probes = 0;
        tilefinch_view_step_budgeted(v,16,&opt,&r);
        CHECK(r.advanced && r.stop == TILEFINCH_TURN_INPUT && !r.bridge_callbacks);
    }
    CHECK(tilefinch_view_title(v,title,sizeof(title)) && !strcmp(title,"pending"));
    for (int i=0;i<8;++i) tilefinch_view_step(v,1);
    CHECK(tilefinch_view_title(v,title,sizeof(title)) && !strcmp(title,"reply:7,TimeoutError"));
    TilefinchBridgeStats stats;
    CHECK(tilefinch_bridge_stats(v,&stats) && stats.timed_out == 1);
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

#endif

/* A refused turn answers like an idle step: no spin, truthful navigation. */
static int refused(void)
{
    static const char html[] = "<p>idle</p>";
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_context_create(16u<<20,NULL);
    CHECK(cfg.context);
    TilefinchView *v = tilefinch_view_create(&cfg,NULL,0);
    CHECK(v && tilefinch_view_load_html(v,"https://panel.test/",html,sizeof(html)-1));
    for (int i=0;i<8;++i) tilefinch_view_step(v,16);
    TilefinchStep idle = tilefinch_view_step(v,16);
    CHECK(idle.navigation == TILEFINCH_NAV_SUCCEEDED && idle.next_wakeup_ms == TILEFINCH_MAX_STEP_MS);
    TilefinchTurnOptions opt = {.struct_size=sizeof(opt)-1, .budget_us=1000};
    TilefinchTurnReport r = {.struct_size=sizeof(r)};
    TilefinchStep s = tilefinch_view_step_budgeted(v,16,&opt,&r);
    CHECK(r.stop == TILEFINCH_TURN_INVALID && !r.advanced);
    CHECK(s.next_wakeup_ms == idle.next_wakeup_ms && s.navigation == idle.navigation);
    s = tilefinch_view_step_budgeted(v,16,NULL,&r);
    CHECK(r.stop == TILEFINCH_TURN_INVALID && s.next_wakeup_ms == idle.next_wakeup_ms);
    opt.struct_size = sizeof(opt);
    r.struct_size = sizeof(r)+1;
    s = tilefinch_view_step_budgeted(v,16,&opt,&r);
    CHECK(r.struct_size == sizeof(r)+1 && s.next_wakeup_ms == idle.next_wakeup_ms &&
          s.navigation == idle.navigation);
    s = tilefinch_view_step_budgeted(v,16,&opt,NULL);
    CHECK(s.next_wakeup_ms == idle.next_wakeup_ms && s.navigation == idle.navigation);
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
#ifdef TEST_APP_BRIDGE
    TilefinchAppAsset asset = {"/index.html","text/html",html,sizeof(html)-1};
    TilefinchAppConfig app = {sizeof(app),&asset,1,NULL,NULL};
    cfg.context = tilefinch_app_context_create(16u<<20,NULL,&app);
    CHECK(cfg.context);
    TilefinchApp *a = tilefinch_app_create(&cfg,NULL,5000);
    CHECK(a && tilefinch_app_status(a).phase == TILEFINCH_APP_LOADING);
    r.struct_size = sizeof(r)-1;
    s = tilefinch_app_step(a,16,NULL,&r);
    CHECK(s.next_wakeup_ms == TILEFINCH_MAX_STEP_MS && s.navigation == TILEFINCH_NAV_LOADING);
    CHECK(tilefinch_app_destroy(a) && tilefinch_context_destroy(cfg.context));
#endif
    return 0;
}

static bool tile_done(void *user)
{
    return ((TilefinchTurnReport *)user)->raster_tiles != 0;
}

static int feedback(void)
{
    static const char html[] = "<body style='margin:0'><button style='width:160px;height:100px;"
        "background:#f00' onclick=\"this.style.background='#00f'\">Go</button></body>";
    Probe p = {.now=1000};
    TilefinchHostServices host = {.struct_size=sizeof(host), .context=&p, .monotonic_time_us=clock_us};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_context_create(16u<<20,&host);
    CHECK(cfg.context);
    TilefinchView *v = tilefinch_view_create(&cfg,NULL,0);
    CHECK(v && tilefinch_view_load_html(v,"https://panel.test/",html,sizeof(html)-1));
    TilefinchTurnOptions opt = {.struct_size=sizeof(opt), .budget_us=1000};
    TilefinchTurnReport r = {.struct_size=sizeof(r)};
    uint64_t red = 0;
    bool interrupted = false;
    opt.input_pending = tile_done;
    opt.user = &r;
    for (int i=0;i<48;++i) {
        TilefinchStep s = tilefinch_view_step_budgeted(v,16,&opt,&r);
        if (r.stop == TILEFINCH_TURN_INPUT) {
            CHECK(r.raster_tiles == 1 && s.paint == TILEFINCH_PAINT_PENDING);
            CHECK(!s.frame.pixels && !r.frame_sequence);
            interrupted = true;
            opt.input_pending = NULL;
        }
        if (s.paint == TILEFINCH_PAINT_READY && s.frame.pixels[20*s.frame.stride_pixels+20] == 0xf800)
            red = r.frame_sequence;
    }
    CHECK(interrupted && red && r.document && tilefinch_view_clock_us(v) == 1000);
    TilefinchPresentation press = {.input_id=7, .document=r.document, .arrival_us=997, .dispatch_us=1000};
    opt.input_id = press.input_id;
    tilefinch_view_pointer(v,TILEFINCH_POINTER_DOWN,20,20);
    tilefinch_view_pointer(v,TILEFINCH_POINTER_UP,20,20);
    p.now += 5;
    press.handled_us = tilefinch_view_clock_us(v);
    p.now += 11;
    for (int i=0;i<12;++i) {
        TilefinchStep s = tilefinch_view_step_budgeted(v,16,&opt,&r);
        if (s.paint == TILEFINCH_PAINT_READY && s.frame.pixels[20*s.frame.stride_pixels+20] == 31) {
            press.frame_sequence = r.frame_sequence;
            break;
        }
    }
    CHECK(press.frame_sequence > red);
    press.submitted_us = p.now+4;
    press.presented_us = p.now+11; /* Synthetic display callback. */
    TilefinchLatency latency;
    CHECK(tilefinch_input_latency(&r,&press,&latency));
    CHECK(latency.queued_us==3 && latency.handler_us==5 && latency.to_frame_us==11 &&
          latency.submit_us==4 && latency.display_us==7 && latency.total_us==30);
    press.frame_sequence = red;
    CHECK(!tilefinch_input_latency(&r,&press,&latency));
    press.frame_sequence = r.frame_sequence;
    press.document++;
    CHECK(!tilefinch_input_latency(&r,&press,&latency));
    press.document--;
    press.presented_us = p.now;
    CHECK(!tilefinch_input_latency(&r,&press,&latency));
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

static unsigned long region(const TilefinchFrame *f, int x0, int y0, int x1, int y1)
{
    unsigned long h = 2166136261u;
    for (int y = y0; y < y1 && y < f->height; ++y)
        for (int x = x0; x < x1 && x < f->width; ++x)
            h = (h ^ f->pixels[(size_t)y*f->stride_pixels+x]) * 16777619u;
    return h;
}

/* Text beside an animating canvas reaches every frame. A canvas-only frame
   reuses the last one outside the canvas, so a text tick must not be
   composed that way; a canvas drawn in the same turn as a DOM change must
   still be repainted, also when that change shows nothing (the title).
   Mode 0: separate timers; 1: text and canvas in one turn; 2: title and
   canvas in one turn. */
static int canvas_text(int mode)
{
    char html[1024];
    snprintf(html,sizeof(html),"<meta name=viewport content='width=device-width'>"
        "<body style='margin:0;font:40px sans-serif'>"
        "<div id=b style='position:absolute;left:20px;top:20px;width:200px;height:60px;"
        "background:#f00'>0</div><canvas id=c width=200 height=120 style='position:absolute;"
        "left:260px;top:140px'></canvas><script>let n=0,a=0;const b=document.getElementById('b'),"
        "g=document.getElementById('c').getContext('2d');function draw(){a+=5;g.fillStyle='#080';"
        "g.fillRect(0,0,200,120);g.fillStyle='#000';g.fillRect(a%%180,40,20,20)}"
        "function text(){b.textContent=String(++n);document.title='n'+n}%s</script>",
        mode == 2 ? "setInterval(()=>{document.title='n'+(++n);draw()},100)"
        : mode == 1 ? "setInterval(()=>{text();draw()},100)"
                    : "setInterval(text,100);setInterval(draw,130)");
    Probe p = {.now=1000};
    TilefinchHostServices host = {.struct_size=sizeof(host), .context=&p, .monotonic_time_us=clock_us};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_context_create(16u<<20,&host);
    CHECK(cfg.context);
    TilefinchView *v = tilefinch_view_create(&cfg,NULL,0);
    CHECK(v && tilefinch_view_load_html(v,"https://panel.test/",html,strlen(html)));
    unsigned frames = 0, text = 0, canvas = 0;
    unsigned long last_text = 0, last_canvas = 0;
    for (int i=0;i<400;++i) {
        TilefinchStep s = tilefinch_view_step(v,16);
        if (s.paint != TILEFINCH_PAINT_READY) continue;
        unsigned long t = region(&s.frame,10,10,260,90), c = region(&s.frame,260,140,460,260);
        if (frames++) { text += t != last_text; canvas += c != last_canvas; }
        last_text = t;
        last_canvas = c;
    }
    char title[16] = "";
    CHECK(tilefinch_view_title(v,title,sizeof(title)) && title[0] == 'n');
    unsigned ticks = (unsigned)strtoul(title+1,NULL,10);
    CHECK(ticks >= 20 && (mode == 2 || text+1 >= ticks));
    CHECK(mode == 0 || canvas+1 >= ticks);
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

static unsigned at(const TilefinchFrame *f, int x, int y)
{
    return f->pixels[(size_t)y*f->stride_pixels+x];
}

/* RGB565 */
enum { WHITE = 0xffff, RED = 0xf800, GREEN = 0x07e0, BLUE = 0x001f };

static TilefinchView *open_page(const char *html, TilefinchViewConfig *cfg)
{
    tilefinch_view_config_init(cfg);
    cfg->context = tilefinch_context_create(16u<<20,NULL);
    TilefinchView *v = cfg->context ? tilefinch_view_create(cfg,NULL,0) : NULL;
    return v && tilefinch_view_load_html(v,"https://panel.test/",html,strlen(html)) ? v : NULL;
}

/* The last READY frame after `steps` steps of 16 ms. */
static TilefinchFrame run_steps(TilefinchView *v, int steps)
{
    TilefinchFrame f = {0};
    while (steps-- > 0) {
        TilefinchStep s = tilefinch_view_step(v,16);
        if (s.paint == TILEFINCH_PAINT_READY) f = s.frame;
    }
    return f;
}

/* A still canvas keeps its picture when a neighbour's background changes.
   The background shorthand can name an image, so the change rebuilds the
   image table; the canvas is published only when script draws, so the
   rebuild must carry it. same_turn: the canvas is drawn in that turn. */
static int canvas_style(const char *change, bool same_turn)
{
    char html[1024];
    snprintf(html,sizeof(html),"<meta name=viewport content='width=device-width'>"
        "<style>#b{color:#000}</style><body style='margin:0;background:#fff'><div id=b "
        "style='position:absolute;left:20px;top:20px;width:100px;height:60px;background:#f00'></div><canvas id=c width=200 "
        "height=120 style='position:absolute;left:260px;top:140px'></canvas><script>"
        "const b=document.getElementById('b'),g=document.getElementById('c').getContext('2d');"
        "function draw(){g.fillStyle='#00f';g.fillRect(0,0,200,120)}draw();"
        "setTimeout(()=>{%s;%s},200)</script>",change,same_turn ? "draw()" : "");
    TilefinchViewConfig cfg;
    TilefinchView *v = open_page(html,&cfg);
    CHECK(v);
    TilefinchFrame f = run_steps(v,8);
    CHECK(f.pixels && at(&f,70,50) == RED && at(&f,360,200) == BLUE);
    f = run_steps(v,24);
    CHECK(f.pixels && at(&f,70,50) != RED && at(&f,360,200) == BLUE);
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

/* Tab between links beside an animating canvas: the outline is drawn over
   the composed frame, so the old one must be gone from the next frame. */
static int canvas_focus(bool translucent)
{
    char html[1024];
    snprintf(html, sizeof html, "<meta name=viewport content='width=device-width'>"
        "<style>body{margin:0;background:#fff}a{position:absolute;left:20px;width:100px;"
        "height:24px;background:#ccc;outline:none}a:focus{outline:3px solid %s}</style>"
        "<a href='#0' style='top:20px'></a><a href='#1' style='top:60px'></a>"
        "<a href='#2' style='top:100px'></a><canvas id=c width=200 height=120 "
        "style='position:absolute;left:260px;top:140px'></canvas><script>let k=0;"
        "const g=document.getElementById('c').getContext('2d');setInterval(()=>{"
        "g.fillStyle=++k&1?'#00f':'#008';g.fillRect(0,0,200,120)},50)</script>",
        translucent ? "rgba(0,255,0,0.5)" : "#0f0");
    TilefinchViewConfig cfg;
    TilefinchView *v = open_page(html,&cfg);
    CHECK(v);
    TilefinchFrame f;
    (void)run_steps(v,12);
    for (int link=0;link<3;++link) {
        CHECK(tilefinch_view_key(v,TILEFINCH_KEY_TAB,false));
        f = run_steps(v,12);
        /* Left edge of each outline, beside the link. */
        CHECK(f.pixels && at(&f,18,32+40*link) == (translucent ? 0x7fef : GREEN));
        if (link) CHECK(at(&f,18,32+40*(link-1)) == WHITE);
        CHECK((at(&f,360,200) & BLUE) && !(at(&f,360,200) & ~BLUE));
    }
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

/* Find highlights beside an animating canvas are blended over the composed
   frame: each frame shows them once, where the selection is now, and none
   after find closes. Sampled inside each match box, above the glyphs. */
static int canvas_find(void)
{
    enum { SELECTED = 0xfeb2, OTHER = 0xff97 }; /* the two highlights over white */
    static const char html[] = "<meta name=viewport content='width=device-width'>"
        "<style>body{margin:0;background:#fff}p{position:absolute;left:20px;margin:0;"
        "font:20px/30px sans-serif;height:30px;width:160px}</style>"
        "<p style='top:20px'>zz one</p><p style='top:80px'>zz two</p>"
        "<canvas id=c width=200 height=120 style='position:absolute;left:260px;"
        "top:140px'></canvas><script>let k=0;const g=document.getElementById('c')"
        ".getContext('2d');setInterval(()=>{g.fillStyle=++k&1?'#00f':'#008';"
        "g.fillRect(0,0,200,120)},50)</script>";
    TilefinchViewConfig cfg;
    TilefinchView *v = open_page(html,&cfg);
    CHECK(v);
    TilefinchFindResult r;
    (void)run_steps(v,12);
    CHECK(tilefinch_view_find(v,"zz",0,&r) && r.count == 2 && r.selected == 0);
    TilefinchFrame f = run_steps(v,6);
    CHECK(f.pixels && at(&f,22,22) == SELECTED && at(&f,22,82) == OTHER);
    f = run_steps(v,6);
    CHECK(f.pixels && at(&f,22,22) == SELECTED && at(&f,22,82) == OTHER);
    CHECK(tilefinch_view_find(v,NULL,1,&r) && r.selected == 1);
    f = run_steps(v,12);
    CHECK(f.pixels && at(&f,22,22) == OTHER && at(&f,22,82) == SELECTED);
    CHECK(tilefinch_view_find(v,"",0,&r));
    f = run_steps(v,12);
    CHECK(f.pixels && at(&f,22,22) == WHITE && at(&f,22,82) == WHITE);
    CHECK((at(&f,360,200) & BLUE) && !(at(&f,360,200) & ~BLUE));
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

/* Retain every detached wrapper, so collection cannot rescue a full table.
   Only the visible canvas requires a presentation copy. Reattach the first
   one without drawing anything more to it. */
static int canvas_replace(void)
{
    static const char html[] = "<meta name=viewport content='width=device-width'>"
        "<body style='margin:0'><canvas width=100 height=100></canvas><div></div>"
        "<script>let saved=[],c=document.querySelector('canvas');"
        "function draw(color){const g=c.getContext('2d');g.fillStyle=color;g.fillRect(0,0,100,100)}"
        "draw('red');let timer=setInterval(()=>{let old=c;saved.push(old);"
        "if(saved.length===10){clearInterval(timer);c=saved[0];old.replaceWith(c)}"
        "else{c=document.createElement('canvas');c.width=c.height=100;old.replaceWith(c);draw('blue')}"
        "document.querySelector('div').style.background=saved.length%2?'lime':'olive'"
        "},200)</script>";
    TilefinchViewConfig cfg;
    TilefinchView *v = open_page(html,&cfg);
    CHECK(v);
    unsigned red = 0, blue = 0;
    for (int i=0;i<170;++i) {
        TilefinchStep s = tilefinch_view_step(v,16);
        if (s.paint != TILEFINCH_PAINT_READY) continue;
        unsigned pixel = at(&s.frame,20,20);
        if (pixel == RED) ++red;
        else if (pixel == BLUE) ++blue;
        else CHECK(!red && !blue);
    }
    CHECK(red >= 2 && blue >= 9);
    CHECK(tilefinch_view_destroy(v) && tilefinch_context_destroy(cfg.context));
    return 0;
}

static int bands(TilefinchPixelFormat format)
{
    uint16_t source[3][4] = {{1,2,3},{4,5,6},{7,8,9}};
    TilefinchFrame frame = {source[0],3,3,4};
    unsigned char full[48] = {0}, parts[48] = {0};
    TilefinchRect changed;
    CHECK(tilefinch_frame_copy(&frame,format,full,16,sizeof(full),false,&changed));
    CHECK(!tilefinch_frame_copy_rows(&frame,format,parts,16,32,false,0,1,&changed));
    CHECK(!tilefinch_frame_copy_rows(&frame,format,parts,16,sizeof(parts),false,1,INT32_MAX,&changed));
    CHECK(tilefinch_frame_copy_rows(&frame,format,parts,16,sizeof(parts),false,0,2,&changed));
    CHECK(changed.y==0 && changed.height==2 && !memcmp(parts,full,32) && parts[35]==0);
    CHECK(tilefinch_frame_copy_rows(&frame,format,parts,16,sizeof(parts),false,2,1,&changed));
    CHECK(changed.y==2 && changed.height==1 && !memcmp(parts,full,sizeof(parts)));
    CHECK(tilefinch_frame_copy_rows(&frame,format,parts,16,sizeof(parts),true,1,2,&changed));
    CHECK(!changed.width);
    source[2][1] = UINT16_MAX;
    CHECK(tilefinch_frame_copy_rows(&frame,format,parts,16,sizeof(parts),true,1,2,&changed));
    CHECK(changed.x==1 && changed.width==1 && changed.y==2 && changed.height==1);
    return 0;
}

int main(void)
{
    CHECK(!bands(TILEFINCH_RGB565) && !bands(TILEFINCH_RGBA8888));
    CHECK(tilefinch_features() & TILEFINCH_FEATURE_SCHEDULING);
    CHECK(!feedback());
    CHECK(!refused());
    CHECK(!canvas_text(0) && !canvas_text(1) && !canvas_text(2));
    CHECK(!canvas_style("b.style.background='#0f0'",false));
    CHECK(!canvas_style("b.style.background='#0f0'",true));
    CHECK(!canvas_style("b.style.background='none'",false));
    CHECK(!canvas_style("document.querySelector('style').textContent+="
                        "'#b{background:#0f0!important}'",false));
    int focus = canvas_focus(true), replacement = canvas_replace();
    CHECK(!focus && !replacement && !canvas_focus(false));
    CHECK(!canvas_find());
#ifdef TEST_APP_BRIDGE
    CHECK(!chained_jobs());
    CHECK(!flood(4,false,false));
    CHECK(!flood(1,false,false));
    CHECK(!flood(4,true,false));
    CHECK(!flood(1,false,true));
    CHECK(!deferred_reply());
#endif
    return 0;
}

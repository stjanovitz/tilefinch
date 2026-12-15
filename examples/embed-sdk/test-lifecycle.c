/* Exercised against the relocated, installed SDK. */
#include <tilefinch/application.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "lifecycle:%d %s\n", __LINE__, #x); return 1; } } while (0)
#define ASSET(path, mime, data) {path, mime, data, sizeof(data)-1}
typedef struct { unsigned starts, hidden, shown, ticks; } Log;

static void report(void *user, TilefinchAppDiagnostic kind, const char *text)
{
    Log *log = user;
    if (kind != TILEFINCH_APP_LOG) return;
    if (!strcmp(text,"start")) ++log->starts;
    if (!strcmp(text,"hidden")) ++log->hidden;
    if (!strcmp(text,"visible")) ++log->shown;
    if (!strcmp(text,"tick")) ++log->ticks;
}

static int failure(const char *html, TilefinchAppFault expected)
{
    TilefinchAppAsset entry = {"/index.html","text/html",html,strlen(html)};
    TilefinchAppConfig bundle = {sizeof(bundle),&entry,1,NULL,NULL};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_app_context_create(16u<<20,NULL,&bundle);
    CHECK(cfg.context);
    TilefinchApp *app = tilefinch_app_create(&cfg,NULL,2000);
    CHECK(app && !tilefinch_context_destroy(cfg.context));
    for (int i=0; i<160; ++i) {
        TilefinchStep s = tilefinch_app_step(app,16,NULL,NULL);
        CHECK(!s.frame.pixels && s.paint != TILEFINCH_PAINT_READY);
        if (s.paint == TILEFINCH_PAINT_FAILED) break;
    }
    TilefinchAppStatus st = tilefinch_app_status(app);
    CHECK(st.phase == TILEFINCH_APP_FAILED && st.fault == expected);
    CHECK(!tilefinch_app_view(app) && !tilefinch_context_destroy(cfg.context));
    CHECK(tilefinch_app_step(app,100,NULL,NULL).next_wakeup_ms == UINT_MAX);
    CHECK(tilefinch_app_destroy(app) && tilefinch_context_destroy(cfg.context));
    return 0;
}

static int lifecycle(void)
{
    const TilefinchAppAsset assets[] = {
        ASSET("/index.html","text/html","<title>Boot</title><body style='margin:0'>"
            "<div style='width:180px;height:80px;background:red'>Panel</div>"
            "<script src='/panel.js'></script>"),
        ASSET("/panel.js","text/javascript",
            "console.log('start');"
            "document.addEventListener('visibilitychange',()=>console.log(document.visibilityState));"
            "tilefinch.on('action',x=>{"
            " if(x===1)setTimeout(()=>console.log('tick'),80);"
            " if(x===2)tilefinch.invoke('read');"
            " if(x===3){document.body.textContent='Bad';throw Error('test')}"
            " if(x===4)setTimeout(()=>{document.body.textContent='Incomplete';"
            " globalThis.big=new Uint8Array(64000000)},150);"
            "});"
            "tilefinch.invoke('read').then(()=>{document.title='Online';tilefinch.ready()})")
    };
    Log log = {0};
    TilefinchAppConfig bundle = {sizeof(bundle),assets,2,report,&log};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_app_context_create(16u<<20,NULL,&bundle);
    CHECK(cfg.context);
    TilefinchBridgeConfig bridge;
    tilefinch_bridge_config_init(&bridge);
    bridge.methods = (const char *[]){"read"};
    bridge.events = (const char *[]){"action"};
    bridge.event_count = bridge.method_count = 1;
    TilefinchApp *app = tilefinch_app_create(&cfg,&bridge,4000);
    CHECK(app && !log.starts && !tilefinch_app_view(app));
    CHECK(!tilefinch_app_create(&cfg,&bridge,4000));
    TilefinchTurnOptions opt = {.struct_size=sizeof(opt)};
    TilefinchTurnReport r = {.struct_size=sizeof(r)};
    TilefinchAppDiagnostics diagnostics = {.struct_size=sizeof(diagnostics)};
    tilefinch_app_step(app,5000,&opt,&r);
    CHECK(!r.advanced && tilefinch_app_status(app).phase == TILEFINCH_APP_LOADING);
    CHECK(tilefinch_app_restart(app)); /* Cancel before first pump. */
    uint64_t old = 0;
    TilefinchBridgeValue value = {TILEFINCH_BRIDGE_JSON,"1",1};
    for (unsigned attempt=0; attempt<2; ++attempt) {
        TilefinchBridgeRequest call = {0};
        TilefinchView *v = NULL;
        for (int i=0; i<100; ++i) {
            TilefinchStep s = tilefinch_app_step(app,16,NULL,&r);
            CHECK(!s.frame.pixels && !r.frame_sequence && s.paint == TILEFINCH_PAINT_PENDING);
            v = tilefinch_app_view(app);
            if (v && tilefinch_bridge_poll(v,&call)) break;
        }
        TilefinchAppStatus st = tilefinch_app_status(app);
        CHECK(v && st.phase == TILEFINCH_APP_WAITING && st.generation == attempt+2);
        CHECK(st.document && st.document != old && log.starts == attempt+1);
        CHECK(call.id && call.document == st.document && !strcmp(call.name,"read"));
        CHECK(!tilefinch_bridge_emit(v,old,"action",value));
        old = st.document;
        /* A complete loading frame is not a usable application. */
        for (int i=0; i<16; ++i) {
            TilefinchStep s = tilefinch_app_step(app,16,NULL,&r);
            CHECK(!s.frame.pixels && !r.frame_sequence && s.next_wakeup_ms <= 100);
            CHECK(tilefinch_app_diagnostics(app,&diagnostics));
            CHECK(!diagnostics.last_turn.frame_sequence && !diagnostics.last_turn.ready_us);
        }
        CHECK(tilefinch_bridge_resolve(v,call.id,value));
        bool displayed = false;
        unsigned wake = 0;
        for (int i=0; i<80 && wake != UINT_MAX; ++i) {
            TilefinchStep s = tilefinch_app_step(app,16,NULL,&r);
            wake = s.next_wakeup_ms;
            if (s.paint != TILEFINCH_PAINT_READY) continue;
            CHECK(s.frame.pixels && r.frame_sequence && s.frame.pixels[50*s.frame.stride_pixels+40]==0xf800);
            CHECK(tilefinch_app_diagnostics(app,&diagnostics));
            CHECK(diagnostics.last_turn.frame_sequence == r.frame_sequence &&
                  diagnostics.last_turn.ready_us == r.ready_us);
            CHECK(tilefinch_app_status(app).phase == TILEFINCH_APP_RUNNING);
            displayed = true;
        }
        CHECK(displayed && wake == UINT_MAX);
        if (attempt) {
            /* An update fails after a good frame. The host must never
               receive the intermediate mutation or a replacement frame. */
            value.data = "4";
            CHECK(tilefinch_bridge_emit(v,old,"action",value));
            for (int i=0; i<20; ++i) {
                TilefinchStep s = tilefinch_app_step(app,16,NULL,&r);
                CHECK(!s.frame.pixels && !r.frame_sequence);
                if (s.paint == TILEFINCH_PAINT_FAILED) break;
                CHECK(s.next_wakeup_ms != UINT_MAX);
            }
            CHECK(tilefinch_app_status(app).fault == TILEFINCH_APP_MEMORY);
            break;
        }
        CHECK(tilefinch_app_set_activity(app,TILEFINCH_APP_BACKGROUND));
        TilefinchStep bg = tilefinch_app_step(app,16,NULL,NULL);
        CHECK(bg.next_wakeup_ms >= 100 && log.hidden == 1);
        CHECK(tilefinch_bridge_emit(v,old,"action",value));
        for (int i=0; i<4; ++i) {
            bg = tilefinch_app_step(app,20,NULL,&r);
            CHECK(!r.callbacks && bg.next_wakeup_ms == 100u-20u*(i+1));
        }
        tilefinch_app_step(app,20,NULL,&r);
        CHECK(r.bridge_callbacks == 1);
        CHECK(tilefinch_app_set_activity(app,TILEFINCH_APP_FOREGROUND));
        tilefinch_app_step(app,100,NULL,NULL);
        CHECK(log.shown == 1);
        CHECK(log.ticks == 1);
        log.ticks = 0;
        CHECK(tilefinch_bridge_emit(v,old,"action",value));
        CHECK(tilefinch_app_step(app,1,NULL,NULL).next_wakeup_ms <= 80);
        CHECK(tilefinch_app_set_activity(app,TILEFINCH_APP_SUSPENDED));
        CHECK(!tilefinch_app_view(app));
        CHECK(tilefinch_app_step(app,60000,NULL,&r).next_wakeup_ms == UINT_MAX && !r.advanced);
        CHECK(tilefinch_app_set_activity(app,TILEFINCH_APP_FOREGROUND));
        tilefinch_app_step(app,60000,NULL,&r);
        CHECK(!log.ticks && r.advanced);
        for (int i=0; i<10; ++i) tilefinch_app_step(app,16,NULL,NULL);
        CHECK(log.ticks == 1 && log.shown == 2 && log.hidden == 2);
        value.data = "2";
        CHECK(tilefinch_bridge_emit(v,old,"action",value));
        tilefinch_app_step(app,16,NULL,NULL);
        CHECK(tilefinch_bridge_poll(v,&call) && call.id);
        TilefinchBridgeTicket ticket = tilefinch_bridge_ticket(v,call.id,16);
        CHECK(ticket.id);
        value.data = "3";
        CHECK(tilefinch_bridge_emit(v,old,"action",value));
        TilefinchStep failed = tilefinch_app_step(app,16,NULL,&r);
        CHECK(!failed.frame.pixels && !r.frame_sequence && failed.paint == TILEFINCH_PAINT_FAILED);
        CHECK(tilefinch_app_status(app).fault == TILEFINCH_APP_SCRIPT_FAILED);
        CHECK(!tilefinch_bridge_complete(ticket,value,TILEFINCH_BRIDGE_OK));
        CHECK(tilefinch_app_restart(app));
    }
    CHECK(tilefinch_app_destroy(app) && tilefinch_context_destroy(cfg.context));
    return 0;
}

/* The DOM can reuse a text buffer for equal-length digit changes.
   Checking the DOM value alone misses stale pixels in a retained tile. */
static int digits(void)
{
    const TilefinchAppAsset asset=ASSET("/index.html","text/html",
        "<body style='margin:0;font:24px sans-serif'><output>Power: 0 W</output>"
        "<script>tilefinch.on('sample',v=>document.querySelector('output').firstChild.nodeValue="
        "'Power: '+v+' W');tilefinch.ready()</script>");
    TilefinchAppConfig config={sizeof config,&asset,1,NULL,NULL};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context=tilefinch_app_context_create(16u<<20,NULL,&config);
    TilefinchBridgeConfig api;
    CHECK(cfg.context && tilefinch_bridge_config_init(&api));
    api.events=(const char*[]){"sample"};
    api.event_count=1;
    TilefinchApp *app=tilefinch_app_create(&cfg,&api,2000);
    CHECK(app);
    unsigned hash[3]={0};
    for (int n=0;n<3;n++) {
        if (n) {
            TilefinchView *v=tilefinch_app_view(app);
            CHECK(tilefinch_bridge_emit(v,tilefinch_bridge_document(v),"sample",
                (TilefinchBridgeValue){TILEFINCH_BRIDGE_JSON,n==1?"1":"0",1}));
        }
        for (int i=0;i<80;i++) {
            TilefinchStep s=tilefinch_app_step(app,16,NULL,NULL);
            CHECK(s.paint!=TILEFINCH_PAINT_FAILED);
            if (s.paint!=TILEFINCH_PAINT_READY) continue;
            for (int y=0;y<50;y++)
                for (int x=0;x<220;x++)
                    hash[n]=hash[n]*31+s.frame.pixels[y*s.frame.stride_pixels+x];
            break;
        }
        CHECK(hash[n]);
    }
    CHECK(hash[0]!=hash[1] && hash[0]==hash[2]);
    CHECK(tilefinch_app_destroy(app) && tilefinch_context_destroy(cfg.context));
    return 0;
}

static int runaway(void)
{
    const TilefinchAppAsset asset=ASSET("/index.html","text/html",
        "<p>Ready</p><script>if(!globalThis.tilefinch){let i=0;while(i<300000)i++;document.title='done'}"
        "else{tilefinch.on('run',()=>{for(;;){}});tilefinch.ready()}</script>");
    TilefinchAppConfig config={sizeof config,&asset,1,NULL,NULL};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context=tilefinch_app_context_create(16u<<20,NULL,&config);
    TilefinchBridgeConfig api;
    CHECK(cfg.context && tilefinch_bridge_config_init(&api));
    api.events=(const char*[]){"run"};
    api.event_count=1;
    TilefinchApp *app=tilefinch_app_create(&cfg,&api,2000);
    CHECK(app);
    uint64_t old=0;
    for (unsigned pass=0;pass<2;pass++) {
        for (int i=0;i<100 && tilefinch_app_status(app).phase!=TILEFINCH_APP_RUNNING;i++)
            CHECK(tilefinch_app_step(app,16,NULL,NULL).paint!=TILEFINCH_PAINT_FAILED);
        TilefinchAppStatus st=tilefinch_app_status(app);
        CHECK(st.phase==TILEFINCH_APP_RUNNING && st.document && st.document!=old);
        TilefinchView *v=tilefinch_app_view(app);
        TilefinchBridgeValue go={TILEFINCH_BRIDGE_JSON,"1",1};
        if (pass) { CHECK(!tilefinch_bridge_emit(v,old,"run",go)); break; }
        old=st.document;
        /* An unmanaged sibling in the same context has its own VM. */
        TilefinchView *sibling=tilefinch_view_create(&cfg,NULL,0);
        tilefinch_app_set_watchdog(app,1);
        CHECK(sibling && tilefinch_view_launch_app(sibling,NULL));
        for (int i=0;i<16;i++) tilefinch_view_step(sibling,16);
        char title[32];
        CHECK(tilefinch_view_title(sibling,title,sizeof title) && !strcmp(title,"done"));
        CHECK(tilefinch_view_destroy(sibling));
        tilefinch_app_set_watchdog(app,25);
        CHECK(tilefinch_app_step(app,16,NULL,NULL).paint!=TILEFINCH_PAINT_FAILED);
        CHECK(tilefinch_bridge_emit(v,old,"run",go));
        CHECK(tilefinch_app_step(app,16,NULL,NULL).paint==TILEFINCH_PAINT_FAILED);
        CHECK(tilefinch_app_status(app).fault==TILEFINCH_APP_WATCHDOG);
        tilefinch_app_set_watchdog(app,0);
        CHECK(tilefinch_app_restart(app));
    }
    CHECK(tilefinch_app_destroy(app) && tilefinch_context_destroy(cfg.context));
    return 0;
}

int main(void)
{
    CHECK(TILEFINCH_COMPATIBLE(TILEFINCH_FEATURE_APP_LIFECYCLE));
    CHECK(!failure("<script>tilefinch.ready();globalThis.a=new Uint8Array(64000000)</script>",
                   TILEFINCH_APP_MEMORY));
    CHECK(!failure("<script>tilefinch.ready();throw Error('startup')</script>",TILEFINCH_APP_SCRIPT_FAILED));
    CHECK(!failure("<script>tilefinch.ready();tilefinch.fail()</script>",TILEFINCH_APP_REPORTED_FAILURE));
    CHECK(!failure("<script>document.title='Loading'</script>",TILEFINCH_APP_READY_TIMEOUT));
    CHECK(!lifecycle());
    CHECK(!digits());
    CHECK(!runaway());
    return 0;
}

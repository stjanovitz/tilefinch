/* Exercise the relocated SDK, including teardown with work in flight. */
#include <tilefinch/bridge.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"bridge:%d %s\n",__LINE__,#x); return 1; } } while (0)
#define JSON(s) ((TilefinchBridgeValue){TILEFINCH_BRIDGE_JSON, s, sizeof(s)-1})
#define APP(code) CHECK(load(v, &api, "<title>pending</title><script>" code "</script>"))
static const char url[] = "https://local.invalid/app";
static bool load(TilefinchView *v, TilefinchBridgeConfig *api, const char *html)
{
    return tilefinch_view_load_app_html(v, url, html, strlen(html), api);
}

static bool shows(TilefinchView *v, const char *expected)
{
    char title[128] = "";
    for (unsigned i = 0; i < 24; ++i) {
        tilefinch_view_step(v, 10);
        if (tilefinch_view_title(v, title, sizeof(title)) && !strcmp(title, expected)) return true;
    }
    fprintf(stderr, "wanted %s got %s\n", expected, title);
    return false;
}

static unsigned wakes;
static void wake(void *p) { ++*(unsigned *)p; }
typedef struct { TilefinchBridgeTicket ticket; bool ok; } Work;
static void *finish(void *p)
{
    Work *w = p;
    w->ok = tilefinch_bridge_complete(w->ticket, JSON("42"), 0);
    return NULL;
}

int main(void)
{
    CHECK(TILEFINCH_COMPATIBLE(TILEFINCH_FEATURE_BRIDGE));
    TilefinchViewConfig config;
    tilefinch_view_config_init(&config);
    TilefinchBridgeConfig api;
    /* The size rule: only the current size is known at this revision. */
    struct { TilefinchBridgeConfig config; int sentinel; } larger = {.sentinel = 7};
    CHECK(!tilefinch_bridge_config_init_sized(&larger.config, sizeof(larger)));
    CHECK(!tilefinch_bridge_config_init_sized(&api, sizeof(api) - 1));
    CHECK(larger.sentinel == 7 && tilefinch_bridge_config_init(&api));
    api.methods = (const char *[]){"echo","work"};
    api.events = (const char *[]){"temp","alarm"};
    api.method_count = api.event_count = 2;
    api.max_message_bytes = 64;
    api.max_queue_bytes = 96;
    api.max_deliveries = 2;
    api.max_pending_requests = 2;
    api.max_listeners = 3;
    TilefinchView *v = tilefinch_view_create(&config, NULL, 0);
    CHECK(v && !load(v, &api, "<script></script>"));
    CHECK(tilefinch_view_destroy(v));
    TilefinchHostServices host = {.struct_size=sizeof(host), .context=&wakes, .wake=wake};
    config.context = tilefinch_bridge_context_create(16u << 20, &host);
    CHECK(config.context);
    v = tilefinch_view_create(&config, NULL, 0);
    CHECK(v);
    api.struct_size++;
    CHECK(!load(v, &api, "<script></script>"));
    api.struct_size--;
    /* Nothing leaves an offline context, so no beacon is queued. */
    APP("let t='';try{Navigator.prototype.sendBeacon.call({},'/')}catch(e){t=e.name}"
        "try{navigator.sendBeacon('data:,')}catch(e){t+=':'+e.name}"
        "const d=Object.getOwnPropertyDescriptor(URL.prototype,'protocol');"
        "Object.defineProperty(URL.prototype,'protocol',{configurable:true,get(){return 'https:'}});"
        "try{navigator.sendBeacon('data:,')}catch(e){t+=':'+e.name}"
        "Object.defineProperty(URL.prototype,'protocol',d);"
        "document.title=navigator.sendBeacon('https://x.invalid/','data')+':'+"
        "navigator.sendBeacon('/same')+':'+t");
    CHECK(shows(v, "false:false:TypeError:TypeError:TypeError"));
    TilefinchBridgeRequest r;
    TilefinchBridgeStats stats;
    APP("let a=new Uint8Array([0,7,8,9]);"
        "if(tilefinch.supports('echo')&&!tilefinch.supports('other')&&typeof tilefinch.stream==='undefined')"
        "Promise.all([tilefinch.invoke('echo',{a:[1,true]}),"
        "tilefinch.invoke('echo',a.subarray(1,3)),"
        "tilefinch.invoke('other').catch(e=>e.name),"
        "tilefinch.invoke('echo').catch(e=>e.name)])"
        ".then(([j,b,u,q])=>document.title=[j.a[0],...new Uint8Array(b),u,q].join(':'));a[1]=0;");
    CHECK(tilefinch_view_step(v, 1).changes & TILEFINCH_CHANGE_BRIDGE);
    CHECK(tilefinch_bridge_poll(v, &r) && r.kind == TILEFINCH_BRIDGE_CALL);
    uint64_t first = r.id;
    CHECK(!strcmp(r.name,"echo") && r.argument.format == TILEFINCH_BRIDGE_JSON &&
          !strcmp(r.argument.data,"{\"a\":[1,true]}"));
    CHECK(tilefinch_bridge_poll(v, &r) && r.argument.format == TILEFINCH_BRIDGE_BYTES);
    CHECK(r.argument.size == 2 && !memcmp(r.argument.data,"\7\10",2));
    CHECK(tilefinch_bridge_resolve(v, r.id, r.argument));
    CHECK(!tilefinch_bridge_resolve(v, r.id, JSON("0")));
    CHECK(tilefinch_bridge_resolve(v, first, JSON("{\"a\":[3]}")));
    CHECK(shows(v,"3:7:8:NotSupportedError:QuotaExceededError"));
    CHECK(tilefinch_bridge_stats(v,&stats) && stats.late_replies == 1 && stats.refused == 2 &&
          !stats.pending && !stats.queued_bytes);
    APP("tilefinch.invoke('echo',new ArrayBuffer(0)).then(x=>document.title='size '+x.byteLength)");
    CHECK(tilefinch_bridge_poll(v,&r) && r.argument.format == TILEFINCH_BRIDGE_BYTES && !r.argument.size);
    CHECK(tilefinch_bridge_resolve(v,r.id,r.argument) && shows(v,"size 0"));
    APP("tilefinch.invoke('work',null,{signal:{aborted:false,addEventListener(){}}})"
        ".catch(e=>document.title=e.name)");
    CHECK(!tilefinch_bridge_poll(v,&r) && shows(v,"TypeError"));

    APP("const ac=new AbortController();"
        "tilefinch.invoke('work',null,{signal:ac.signal}).catch(e=>document.title=e.name);"
        "tilefinch.on('alarm',()=>ac.abort());");
    CHECK(tilefinch_bridge_poll(v,&r));
    Work w = {tilefinch_bridge_ticket(v,r.id,32), false};
    CHECK(w.ticket.id && tilefinch_bridge_emit(v,r.document,"alarm",JSON("1")));
    CHECK(shows(v,"AbortError"));
    CHECK(!tilefinch_bridge_complete(w.ticket, JSON("1"), 0));
    CHECK(tilefinch_bridge_poll(v,&r) && r.kind == TILEFINCH_BRIDGE_CANCEL && r.id == w.ticket.id);
    APP("tilefinch.invoke('work',null,{timeoutMs:20}).catch(e=>document.title=e.name)");
    CHECK(tilefinch_bridge_poll(v,&r) && tilefinch_bridge_request_active(v,r.id));
    CHECK(tilefinch_view_step(v,10).next_wakeup_ms <= 10);
    CHECK(shows(v,"TimeoutError"));
    CHECK(!tilefinch_bridge_request_active(v,r.id) && !tilefinch_bridge_resolve(v,r.id,JSON("3")));
    CHECK(tilefinch_bridge_poll(v,&r) && r.kind == TILEFINCH_BRIDGE_CANCEL);
    CHECK(tilefinch_bridge_stats(v,&stats) && stats.timed_out == 1);
    APP("tilefinch.invoke('work').catch(e=>document.title=e.name)");
    CHECK(tilefinch_bridge_poll(v,&r));
    CHECK(!tilefinch_bridge_ticket(v,r.id,65).id);
    CHECK(tilefinch_bridge_reject(v,r.id,TILEFINCH_BRIDGE_DEVICE_ERROR));
    CHECK(shows(v,"DeviceError"));
    APP("tilefinch.on('alarm',()=>{throw new Error('broken widget')});"
        "tilefinch.on('alarm',n=>document.title='other widget '+n);");
    CHECK(tilefinch_bridge_emit(v,tilefinch_bridge_document(v),"alarm",JSON("12")));
    CHECK(shows(v,"other widget 12"));
    CHECK(tilefinch_bridge_stats(v,&stats) && !stats.queued_bytes);

    APP("const ac=new AbortController();"
        "tilefinch.invoke('work',null,{signal:ac.signal}).catch(e=>document.title=e.name);"
        "ac.abort();");
    CHECK(!tilefinch_bridge_poll(v,&r) && shows(v,"AbortError"));
    APP("tilefinch.invoke('echo').catch(e=>document.title=e.name)");
    CHECK(tilefinch_bridge_poll(v,&r) && tilefinch_bridge_resolve(v,r.id,JSON("invalid")));
    CHECK(shows(v,"DataError"));
    APP("tilefinch.invoke('work','x'.repeat(65)).catch(e=>document.title=e.name)");
    CHECK(!tilefinch_bridge_poll(v,&r) && shows(v,"QuotaExceededError"));
    APP("tilefinch.invoke('work').then(x=>document.title=x.byteLength+' bytes')");
    CHECK(tilefinch_bridge_poll(v,&r));
    unsigned char bytes[64] = {0};
    TilefinchBridgeValue full = {TILEFINCH_BRIDGE_BYTES, bytes, sizeof(bytes)};
    CHECK(tilefinch_bridge_publish(v,r.document,"temp",full));
    CHECK(!tilefinch_bridge_resolve(v,r.id,full) && tilefinch_bridge_request_active(v,r.id));
    CHECK(tilefinch_bridge_resolve(v,r.id,(TilefinchBridgeValue){TILEFINCH_BRIDGE_BYTES,NULL,0}));
    CHECK(shows(v,"0 bytes"));
    CHECK(tilefinch_bridge_stats(v,&stats) && stats.queued_bytes == 64 && stats.refused == 1);

    APP("let log='',count=0,temp=0;"
        "const stop=tilefinch.watch('temp',x=>{temp=x;++count});"
        "const off=tilefinch.on('alarm',x=>{log+=x;if(x===2){stop();stop();off();"
        " document.title=[log,temp,count].join('/')}});");
    uint64_t doc = tilefinch_bridge_document(v);
    CHECK(tilefinch_bridge_poll(v,&r) && r.kind == TILEFINCH_BRIDGE_WATCH);
    CHECK(!tilefinch_bridge_poll(v,&r));
    for (unsigned i=0; i<10000; ++i)
        CHECK(tilefinch_bridge_publish(v,doc,"temp", (i&1) ? JSON("8") : JSON("7")));
    CHECK(tilefinch_bridge_stats(v,&stats) && stats.coalesced == 9999 && stats.peak_bytes == 1);
    CHECK(tilefinch_bridge_emit(v,doc,"alarm",JSON("1")));
    CHECK(tilefinch_bridge_emit(v,doc,"alarm",JSON("2")));
    CHECK(!tilefinch_bridge_emit(v,doc,"alarm",JSON("3")));
    CHECK(shows(v,"12/8/1"));
    CHECK(tilefinch_bridge_poll(v,&r) && r.kind == TILEFINCH_BRIDGE_UNWATCH);
    CHECK(tilefinch_bridge_stats(v,&stats) && stats.listeners == 0 && stats.queued_bytes == 1);
    APP("tilefinch.on('alarm',()=>tilefinch.watch('temp',x=>document.title='initial '+x))");
    doc = tilefinch_bridge_document(v);
    CHECK(tilefinch_bridge_publish(v,doc,"temp",JSON("23")));
    CHECK(tilefinch_bridge_emit(v,doc,"alarm",JSON("1")));
    CHECK(shows(v,"initial 23"));

    APP("tilefinch.invoke('work').then(n=>document.title='answer '+n)");
    CHECK(tilefinch_bridge_poll(v,&r));
    w.ticket = tilefinch_bridge_ticket(v,r.id,2);
    CHECK(w.ticket.id && !tilefinch_bridge_complete(w.ticket,JSON("111"),0));
    pthread_t thread;
    unsigned start = wakes;
    CHECK(!pthread_create(&thread,NULL,finish,&w));
    CHECK(!pthread_join(thread,NULL) && w.ok && wakes == start + 1);
    CHECK(!tilefinch_bridge_complete(w.ticket,JSON("0"),0));
    CHECK(shows(v,"answer 42"));
    /* Ensure a reply can synchronously enqueue the next operation at a
       one-slot limit without walking the JS stack or retaining payloads. */
    api.max_pending_requests = 1;
    APP("(async()=>{for(let i=0;i<1024;i++){"
        "const response=await tilefinch.invoke('echo',i);"
        "if(response!==i)throw new Error('mismatch')}"
        "document.title='done'})()");
    for (unsigned i = 0; i < 1024; ++i) {
        bool received = false;
        for (unsigned n = 0; n < 8 && !received; ++n) {
            received = tilefinch_bridge_poll(v,&r);
            if (!received) tilefinch_view_step(v, 1);
        }
        CHECK(received && r.kind == TILEFINCH_BRIDGE_CALL && tilefinch_bridge_resolve(v,r.id,r.argument));
    }
    CHECK(shows(v,"done") && tilefinch_bridge_stats(v,&stats));
    CHECK(!stats.pending && !stats.queued_bytes && stats.peak_bytes == 4 && !stats.refused);
    api.max_pending_requests = 2;
    APP("tilefinch.invoke('work')");
    CHECK(tilefinch_bridge_poll(v,&r));
    w.ticket = tilefinch_bridge_ticket(v,r.id,8);
    CHECK(w.ticket.id);
    api.method_count = 33;
    CHECK(!load(v,&api,"<script></script>") && tilefinch_bridge_document(v) == r.document);
    api.method_count = 2;
    APP("document.title='fresh'");
    CHECK(tilefinch_bridge_document(v) != r.document && !tilefinch_bridge_complete(w.ticket,JSON("0"),0));
    CHECK(!tilefinch_bridge_publish(v,r.document,"temp",JSON("1")));
    CHECK(shows(v,"fresh"));
    static const char regular[] = "<title>normal</title><script>document.title=typeof window.tilefinch</script>";
    CHECK(tilefinch_view_load_html(v,url,regular,sizeof(regular)-1));
    CHECK(!tilefinch_bridge_document(v) && shows(v,"undefined"));
    APP("tilefinch.invoke('work')");
    CHECK(tilefinch_bridge_poll(v,&r));
    w.ticket = tilefinch_bridge_ticket(v,r.id,8);
    CHECK(w.ticket.id && !pthread_create(&thread,NULL,finish,&w));
    CHECK(tilefinch_view_destroy(v) && !pthread_join(thread,NULL));
    TilefinchMemory mem;
    CHECK(tilefinch_context_memory(config.context,&mem) && !mem.current_bytes && !mem.views);
    CHECK(tilefinch_context_destroy(config.context));
    CHECK(!tilefinch_bridge_complete(w.ticket,JSON("0"),0));
    printf("%zu-bit; peak %zu; final %zu\n",sizeof(void*)*8,mem.peak_bytes,mem.current_bytes);
    return 0;
}

/* Relocated SDK tests: use owner step counts, not wall-clock sleeps. */
#include <tilefinch/streams.h>
#include <tilefinch/scheduling.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "streams:%d %s\n", __LINE__, #x); return 1; } } while (0)
#define APP(script) CHECK(load(v, &api, "<title>pending</title><script>" script "</script>"))
#define RELEASE() CHECK(tilefinch_bridge_emit(v, tilefinch_bridge_document(v), "release", \
    (TilefinchBridgeValue){TILEFINCH_BRIDGE_JSON,"1",1}))

typedef struct {
    unsigned opened, closed, reads, end, waits;
    bool fail_open, fail_read, wait, invalid, full;
    TilefinchStreamTicket ticket;
} Source;

static void *open_source(void *p)
{
    Source *s = p;
    ++s->opened;
    return s->fail_open ? NULL : p;
}

static TilefinchStreamResult read_source(void *p, void *data, size_t size)
{
    Source *s = p;
    unsigned i = s->reads++;
    if (s->wait) return tilefinch_stream_wait();
    if (s->invalid) return tilefinch_stream_data(size+1);
    if (i >= s->end) return s->fail_read ? tilefinch_stream_error() : tilefinch_stream_end();
    memset(data, i+1, size);
    return tilefinch_stream_data(s->full ? size : 1 + i % size);
}

static void close_source(void *p) { ++((Source *)p)->closed; }
static void on_wait(void *p, TilefinchStreamTicket ticket)
{
    Source *s = p;
    ++s->waits;
    s->ticket = ticket;
}

static const char url[] = "https://local.invalid/recording";
static bool load(TilefinchView *v, TilefinchBridgeConfig *cfg, const char *html)
{
    return tilefinch_view_load_app_html(v, url, html, strlen(html), cfg);
}

static bool shows(TilefinchView *v, const char *expected)
{
    char title[96] = "";
    for (unsigned i = 0; i < 48; ++i) {
        tilefinch_view_step(v, 1);
        if (tilefinch_view_title(v,title,sizeof(title)) && !strcmp(title,expected)) return true;
    }
    fprintf(stderr, "expected %s, got %s\n", expected, title);
    return false;
}

static void *complete(void *p)
{
    unsigned char bytes[] = {5,6,7};
    bool ok = tilefinch_stream_complete(*(TilefinchStreamTicket *)p,
                                        tilefinch_stream_data(3), bytes);
    return ok ? p : NULL;
}

static void wake(void *p) { ++*(unsigned *)p; }
static bool input_after_read(void *p) { return ((Source *)p)->reads != 0; }

int main(void)
{
    CHECK(TILEFINCH_COMPATIBLE(TILEFINCH_FEATURE_STREAMS | TILEFINCH_FEATURE_BRIDGE));
    unsigned wakes = 0;
    TilefinchHostServices host = {.struct_size=sizeof(host), .context=&wakes, .wake=wake};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_bridge_context_create(16u << 20, &host);
    CHECK(cfg.context);
    TilefinchView *v = tilefinch_view_create(&cfg, NULL, 0);
    CHECK(v);
    TilefinchBridgeConfig api;
    TilefinchBridgeStats stats;
    CHECK(tilefinch_bridge_config_init(&api));
    Source a = {.end=6}, b = {.end=2};
    TilefinchStreamSource recording = {
        .struct_size=sizeof(recording), .name="recording", .user=&a, .open=open_source, .read=read_source,
        .close=close_source, .chunk_bytes=4, .max_chunks=1, .on_wait=on_wait};
    /* The size rule: only the current size is known at this revision. */
    recording.struct_size = sizeof(recording) + 1;
    CHECK(!tilefinch_bridge_register_stream(&api, &recording));
    recording.struct_size = sizeof(recording) - 1;
    CHECK(!tilefinch_bridge_register_stream(&api, &recording));
    recording.struct_size = sizeof(recording);
    api.struct_size++;
    CHECK(!tilefinch_bridge_register_stream(&api, &recording));
    api.struct_size--;
    CHECK(tilefinch_bridge_register_stream(&api, &recording));
    CHECK(!tilefinch_bridge_register_stream(&api, &recording));
    APP("const unused=tilefinch.stream('recording');"
        "tilefinch.stream('unknown').next().catch(e=>document.title=e.name)");
    CHECK(shows(v,"NotSupportedError") && !a.opened);
    /* Transfer twice the view's entire budget. Neither the producer nor
       the JS consumer may need to accumulate the complete recording. */
    recording.chunk_bytes = 16384;
    recording.max_chunks = 4;
    a = (Source){.end=2048, .full=true};
    APP("(async()=>{let n=0; for await(const chunk of tilefinch.stream('recording')){"
        "const bytes=new Uint8Array(chunk); ++n;"
        "if(bytes.length!==16384||bytes[0]!== (n&255)||bytes[16383]!== (n&255))"
        "throw new Error('order');}document.title='read '+n})()");
    for (unsigned i=0; i<2200 && !a.closed; ++i) tilefinch_view_step(v,1);
    CHECK(shows(v,"read 2048") && a.reads == 2049 && a.closed == 1);
    CHECK(tilefinch_bridge_stats(v,&stats) && stats.peak_bytes == 65536 && !stats.queued_bytes);
    recording.chunk_bytes = 4;
    api.events = (const char *[]){"release"};
    api.event_count = 1;
    /* Pause after the first chunk longer than the per-pull timeout. */
    const char paused[] =
        "<title>pending</title><script>const gate=new Promise(r=>tilefinch.on('release',r));"
        "(async()=>{let log='';try {"
        "for await (const chunk of tilefinch.stream('recording',{timeoutMs:20})){"
        "const bytes=new Uint8Array(chunk);"
        "if(!log){document.title='paused';await gate}"
        "log+=bytes[0]+':'+bytes.length+','}"
        "document.title=log}catch(e){document.title=e.name}})()</script>";
    for (unsigned n = 1; n <= 4; n += 3) {
        a = (Source){.end=6};
        recording.max_chunks = n;
        CHECK(load(v,&api,paused) && !a.opened && shows(v,"paused"));
        for (unsigned i=0; i<32; ++i) tilefinch_view_step(v,16);
        CHECK(a.opened == 1 && a.reads == n && !a.closed);
        CHECK(tilefinch_bridge_stats(v,&stats) && stats.queued_bytes == n*4);
        RELEASE();
        CHECK(shows(v,"1:1,2:2,3:3,4:4,5:1,6:2,"));
        CHECK(a.reads == 7 && a.closed == 1);
        CHECK(tilefinch_bridge_stats(v,&stats) && !stats.queued_bytes);
    }
    a = (Source){.end=100};
    APP("(async()=>{for await (const x of tilefinch.stream('recording')) break;"
        "document.title='broke'})()");
    CHECK(shows(v,"broke"));
    tilefinch_view_step(v,1);
    CHECK(a.reads == 1 && a.closed == 1);
    a = (Source){.fail_open=true};
    APP("tilefinch.stream('recording').next().catch(e=>document.title=e.name)");
    CHECK(shows(v,"DeviceError") && a.opened == 1 && !a.closed);
    a = (Source){.end=3,.fail_read=true};
    CHECK(load(v,&api,paused) && shows(v,"paused"));
    for (unsigned i=0;i<10;++i) tilefinch_view_step(v,1);
    CHECK(a.closed == 1 && a.reads == 4);
    RELEASE();
    CHECK(shows(v,"DeviceError") && a.closed == 1);
    a = (Source){.invalid=true};
    APP("tilefinch.stream('recording').next().catch(e=>document.title=e.name)");
    CHECK(shows(v,"DeviceError") && a.closed == 1);

    a = (Source){.wait=true,.end=3};
    recording.max_chunks = 1;
    APP("(async()=>{for await(const x of tilefinch.stream('recording')){"
        "document.title='got '+new Uint8Array(x)[0]; break}})()");
    for (unsigned i=0;i<32;++i) tilefinch_view_step(v,1);
    CHECK(a.waits == 1 && a.reads == 1 && a.ticket.id);
    a.wait = false;
    CHECK(tilefinch_stream_ready(a.ticket) && !tilefinch_stream_ready(a.ticket));
    CHECK(shows(v,"got 2"));
    tilefinch_view_step(v,1);
    CHECK(a.closed == 1 && a.reads == 2);

    a = (Source){.wait=true};
    APP("(async()=>{for await (const x of tilefinch.stream('recording')){"
        "document.title=new Uint8Array(x).join('-');break}})()");
    tilefinch_view_step(v,1);
    CHECK(a.waits == 1 && !tilefinch_stream_complete(a.ticket,tilefinch_stream_data(5),"12345"));
    unsigned start = wakes;
    pthread_t worker;
    void *joined;
    CHECK(!pthread_create(&worker,NULL,complete,&a.ticket) && !pthread_join(worker,&joined));
    CHECK(joined == &a.ticket && wakes == start+1 && !tilefinch_stream_ready(a.ticket));
    CHECK(shows(v,"5-6-7"));
    tilefinch_view_step(v,1);
    CHECK(a.closed == 1 && a.reads == 1);

    a = (Source){.wait=true};
    APP("const ctl=new AbortController();const it=tilefinch.stream('recording',{signal:ctl.signal});"
        "tilefinch.on('release',()=>ctl.abort());"
        "it.next().catch(e=>document.title=e.name);"
        "it.next().catch(e=>document.title='busy:'+e.name)");
    CHECK(shows(v,"busy:InvalidStateError") && a.waits == 1);
    RELEASE();
    CHECK(shows(v,"AbortError") && !tilefinch_stream_ready(a.ticket));
    tilefinch_view_step(v,1);
    CHECK(a.closed == 1 && tilefinch_bridge_stats(v,&stats) && !stats.queued_bytes);
    a = (Source){.wait=true};
    APP("tilefinch.stream('recording',{timeoutMs:5}).next().catch(e=>document.title=e.name)");
    CHECK(shows(v,"TimeoutError") && a.closed == 1 && a.waits == 1);
    CHECK(!tilefinch_stream_ready(a.ticket));
    a = (Source){.wait=true};
    APP("const it=tilefinch.stream('recording');"
        "tilefinch.on('release',()=>it.return());"
        "it.next().then(x=>document.title=x.done?'returned':'bad')");
    tilefinch_view_step(v,1);
    CHECK(a.waits == 1);
    RELEASE();
    CHECK(shows(v,"returned") && !tilefinch_stream_ready(a.ticket));
    tilefinch_view_step(v,1);
    CHECK(a.closed == 1);

    api.max_message_bytes = api.max_queue_bytes = 16;
    recording.max_chunks = 4;
    TilefinchStreamSource other = recording;
    other.user = &b;
    other.name = "other";
    CHECK(tilefinch_bridge_register_stream(&api,&other));
    a = (Source){.wait=true};
    APP("tilefinch.stream('recording').next();"
        "tilefinch.stream('other').next().catch(e=>document.title=e.name)");
    CHECK(shows(v,"QuotaExceededError") && a.waits == 1 && !b.opened);
    TilefinchStreamTicket old = a.ticket;
    recording.max_chunks = 0;
    CHECK(!load(v,&api,paused) && !a.closed);
    recording.max_chunks = 1;
    APP("tilefinch.stream('recording').next()");
    tilefinch_view_step(v,1);
    CHECK(a.closed == 1 && a.waits == 2 && old.id != a.ticket.id);
    CHECK(!tilefinch_stream_complete(old,tilefinch_stream_end(),NULL));
    CHECK(tilefinch_view_load_html(v,url,"<p>normal</p>",13));
    CHECK(a.closed == 2 && !tilefinch_stream_ready(a.ticket));

    /* Input arrives during the first source's read. Finish its WAIT
       handshake but leave the second source unopened until the next turn. */
    a = (Source){.wait=true};
    b = (Source){.wait=true};
    other.max_chunks = 1;
    APP("tilefinch.stream('recording').next();tilefinch.stream('other').next()");
    TilefinchTurnOptions options = {.struct_size=sizeof(options), .budget_us=1000000,
        .input_pending=input_after_read, .user=&a};
    TilefinchTurnReport report = {.struct_size=sizeof(report)};
    TilefinchStep step = tilefinch_view_step_budgeted(v,1,&options,&report);
    CHECK(report.advanced && report.stop==TILEFINCH_TURN_INPUT && !step.next_wakeup_ms);
    CHECK(a.waits==1 && !b.opened);
    tilefinch_view_step(v,1);
    CHECK(a.reads==1 && b.waits==1);
    CHECK(tilefinch_view_load_html(v,url,"<p>normal</p>",13));
    CHECK(a.closed==1 && b.closed==1);

    a = (Source){.wait=true};
    APP("tilefinch.stream('recording').next()");
    tilefinch_view_step(v,1);
    CHECK(a.waits == 1 && !pthread_create(&worker,NULL,complete,&a.ticket));
    CHECK(tilefinch_view_destroy(v) && !pthread_join(worker,NULL));
    CHECK(a.closed == 1 && !tilefinch_stream_ready(a.ticket));
    TilefinchMemory mem;
    CHECK(tilefinch_context_memory(cfg.context,&mem) && !mem.current_bytes);
    CHECK(tilefinch_context_destroy(cfg.context));
    printf("%zu-bit stream test, peak %zu, final %zu\n",sizeof(void*)*8,mem.peak_bytes,mem.current_bytes);
    return 0;
}

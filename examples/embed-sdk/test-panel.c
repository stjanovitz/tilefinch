/* Installed SDK: a short gate, or --soak for an hour of virtual time. */
#include <tilefinch/application.h>
#include <tilefinch/display.h>
#include <tilefinch/streams.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"panel:%d %s\n",__LINE__,#x); return 1; } } while (0)
enum { W = 320, H = 240 };
static uint16_t panel[H][W];
static const char html[] =
    "<meta name=viewport content='width=device-width'><body style='margin:0'>"
    "<canvas width=100 height=100></canvas>"
    "<button style='position:absolute;top:0;left:120px;width:100px;height:80px'>Tap</button>"
    "<script>let taps=0,n=0,pressure=0,c=document.querySelector('canvas');"
    "document.querySelector('button').onclick=()=>++taps;"
    "const stream=tilefinch.stream('sensor');"
    "async function tick(){const r=await stream.next(), b=new Uint8Array(r.value);"
    "if(r.done||b.length!==4096||b[0]!== (n&255)||b[4095]!==b[0])throw Error('order');"
    "if(++n%16===0){const old=c;c=document.createElement('canvas');"
    "c.width=c.height=100;old.replaceWith(c)}"
    "let g=c.getContext('2d');g.fillStyle=n%2?'blue':'red';g.fillRect(0,0,100,100);"
    "if(n%100===0){let buffers=[];try{for(let i=0;i<32;i++)buffers.push(new ArrayBuffer(1<<20))}"
    "catch(e){++pressure}buffers.length=0}"
    "document.title=n+':'+taps+':'+pressure;setTimeout(tick,100)}tick()</script>";

typedef struct { unsigned reads, closes, errors; } Probe;
static void *begin(void *p) { return p; }
static void finish(void *p) { ++((Probe *)p)->closes; }
static TilefinchStreamResult sensor(void *p, void *bytes, size_t size)
{
    memset(bytes, ((Probe *)p)->reads++ & 255, size);
    return tilefinch_stream_data(size);
}
static void report(void *p, TilefinchAppDiagnostic kind, const char *text)
{
    if (kind >= TILEFINCH_APP_ERROR) {
        ++((Probe *)p)->errors;
        fprintf(stderr, "panel diagnostic: %s\n",text);
    }
}

int main(int argc, char **argv)
{
    const unsigned steps = argc == 2 && !strcmp(argv[1],"--soak") ? 36000 : 600;
    Probe p = {0};
    TilefinchAppAsset asset = {"/index.html","text/html",html,sizeof(html)-1};
    TilefinchAppConfig app = {sizeof app,&asset,1,report,&p};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.width=W; cfg.height=H;
    cfg.context = tilefinch_app_context_create(16u<<20,NULL,&app);
    CHECK(cfg.context);
    TilefinchView *v = tilefinch_view_create(&cfg,NULL,0);
    TilefinchStreamSource source = {.struct_size=sizeof source,.name="sensor",.user=&p,
        .open=begin,.close=finish,.read=sensor,.max_chunks=2,.chunk_bytes=4096};
    TilefinchBridgeConfig api;
    CHECK(v && tilefinch_bridge_config_init(&api));
    CHECK(tilefinch_bridge_register_stream(&api,&source) && tilefinch_view_launch_app(v,&api));
    TilefinchDisplayLayout format = {sizeof format,TILEFINCH_DISPLAY_RGB565,TILEFINCH_ROTATE_0};
    unsigned frames=0, taps=0, reconnects=0, last=0, seen=0, pressure=0;
    bool reconnect = false;
    TilefinchMemory m;
    for (unsigned i=0;i<steps;++i) {
        if (i%100==50) {
            CHECK(tilefinch_view_pointer(v,TILEFINCH_POINTER_DOWN,150,40));
            CHECK(tilefinch_view_pointer(v,TILEFINCH_POINTER_UP,150,40));
            ++taps;
        }
        if (i%200==80) {
            memset(panel,0,sizeof panel);
            CHECK(tilefinch_view_damage_all(v));
            reconnect = true;
        }
        TilefinchStep s = tilefinch_view_step(v,100);
        CHECK(!p.errors);
        if (s.paint == TILEFINCH_PAINT_READY && (i%200<75 || i%200>=80)) {
            TilefinchDamage d = {.struct_size=sizeof d};
            TilefinchRect rects[TILEFINCH_DAMAGE_RECT_LIMIT];
            CHECK(tilefinch_view_take_damage(v,&d,rects,TILEFINCH_DAMAGE_RECT_LIMIT));
            if (reconnect) { CHECK(d.full); ++reconnects; reconnect=false; }
            for (unsigned j=0;j<d.count;++j) {
                TilefinchRect r = rects[j];
                size_t offset = ((size_t)r.y*W+r.x)*sizeof(uint16_t);
                CHECK(offset<sizeof panel && tilefinch_display_read(&s.frame,&format,r,
                    (unsigned char *)panel+offset,sizeof panel[0],sizeof panel-offset));
            }
            for (int y=0;y<H;++y)
                CHECK(!memcmp(panel[y],s.frame.pixels+y*s.frame.stride_pixels,sizeof panel[y]));
            if (last) CHECK(panel[20][20]==0xf800 || panel[20][20]==0x001f);
            ++frames;
        }
        if (i%100==99) {
            unsigned n;
            char title[80];
            CHECK(tilefinch_view_title(v,title,sizeof title));
            CHECK(sscanf(title,"%u:%u:%u",&n,&seen,&pressure)==3 && n>last && seen==taps);
            CHECK(pressure==n/100 && p.reads>=n && p.reads-n<=2);
            last=n;
            CHECK(tilefinch_context_memory(cfg.context,&m) && m.peak_bytes<=m.limit_bytes);
        }
    }
    fprintf(stderr,"steps=%u frames=%u samples=%u taps=%u recoveries=%u reconnects=%u peak=%zu\n",
        steps,frames,last,seen,pressure,reconnects,m.peak_bytes);
    CHECK(reconnects==steps/200 && pressure && last>steps/5 && frames>steps/10);
    CHECK(tilefinch_view_destroy(v) && p.closes==1);
    CHECK(tilefinch_context_memory(cfg.context,&m) && !m.current_bytes);
    CHECK(tilefinch_context_destroy(cfg.context));
    return 0;
}

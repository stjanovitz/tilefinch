/* Use only the installed application API. The host holds the two read-only assets. */
#include <tilefinch/application.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr,"panel:%d %s\n",__LINE__,#expr); exit(1); } } while (0)
static unsigned errors;
static void report(void *user, TilefinchAppDiagnostic kind, const char *msg)
{
    (void)user;
    fprintf(stderr,"%d %.500s\n",kind,msg);
    if (kind>=TILEFINCH_APP_ERROR) ++errors;
}
static uint64_t now(void)
{
    struct timespec t;
    CHECK(!clock_gettime(CLOCK_MONOTONIC,&t));
    return (uint64_t)t.tv_sec*1000000+t.tv_nsec/1000;
}
static TilefinchAppAsset asset(const char *name,const char *url,const char *type)
{
    FILE *f=fopen(name,"rb");
    CHECK(f && !fseek(f,0,SEEK_END));
    long n=ftell(f);
    CHECK(n>0 && n<1024*1024);
    rewind(f);
    void *bytes=malloc(n);
    CHECK(bytes && fread(bytes,1,n,f)==(size_t)n && !fclose(f));
    return (TilefinchAppAsset){url,type,bytes,(size_t)n};
}
int main(int argc,char **argv)
{
    CHECK(argc==3 && TILEFINCH_COMPATIBLE(TILEFINCH_FEATURE_APP_LIFECYCLE));
    long count=strtol(argv[2],NULL,10);
    CHECK(count>0 && count<=10000);
    TilefinchAppAsset files[]={asset("index.html","/index.html","text/html"),
                               asset(argv[1],"/app.js","text/javascript")};
    TilefinchAppConfig config={sizeof config,files,2,report,NULL};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.width=800; cfg.height=480;
    TilefinchBridgeConfig api;
    CHECK(tilefinch_bridge_config_init(&api));
    api.events=(const char*[]){"sample"};
    api.event_count=1;
    uint64_t start=now();
    cfg.context=tilefinch_app_context_create(16u<<20,NULL,&config);
    CHECK(cfg.context);
    TilefinchApp *app=tilefinch_app_create(&cfg,&api,4000);
    CHECK(app);
    unsigned sample=0, detail=0;
    for (unsigned i=0;i<=(unsigned)count;i++) {
        const char *action=i==0 ? "start" : i%4==0 ? "tap" : "sample";
        if (i) {
            TilefinchView *v=tilefinch_app_view(app);
            CHECK(v);
            start=now();
            if (i%4==0) {
                CHECK(tilefinch_view_touch(v,TILEFINCH_POINTER_DOWN,150,380));
                CHECK(tilefinch_view_touch(v,TILEFINCH_POINTER_UP,150,380));
                detail^=1;
            } else {
                char s[16];
                int n=snprintf(s,sizeof s,"%u",++sample);
                CHECK(tilefinch_bridge_emit(v,tilefinch_bridge_document(v),"sample",
                    (TilefinchBridgeValue){TILEFINCH_BRIDGE_JSON,s,(size_t)n}));
            }
        }
        unsigned ticks;
        for (ticks=1;ticks<=256;ticks++) {
            TilefinchStep step=tilefinch_app_step(app,16,NULL,NULL);
            if (tilefinch_app_status(app).phase==TILEFINCH_APP_FAILED) {
                fprintf(stderr,"operation %u fault %d\n",i,tilefinch_app_status(app).fault);
                return 1;
            }
            if (step.paint!=TILEFINCH_PAINT_READY) continue;
            const TilefinchFrame f=step.frame;
            CHECK(f.width==800 && f.height==480);
            if (f.pixels[220*f.stride_pixels+100]!=(((sample&1)^detail)?0x07e0:31)) continue;
            uint64_t elapsed=now()-start;
            uint32_t hash=2166136261u;
            for (int y=0;y<480;y++)
                for (int x=0;x<800;x++) hash=(hash^f.pixels[y*f.stride_pixels+x])*16777619u;
            TilefinchMemory m;
            CHECK(tilefinch_context_memory(cfg.context,&m));
            printf("%s %u %08x %" PRIu64 " %u %zu %zu\n",action,i,hash,elapsed,ticks,m.current_bytes,m.peak_bytes);
            break;
        }
        if (ticks>256) { fprintf(stderr,"No feedback for operation %u (%s)\n",i,action); return 1; }
    }
    TilefinchMemory m;
    CHECK(tilefinch_app_destroy(app));
    CHECK(tilefinch_context_memory(cfg.context,&m) && !m.current_bytes && !m.views);
    CHECK(tilefinch_context_destroy(cfg.context));
    for (int i=0;i<2;i++) free((void*)files[i].data);
    CHECK(!errors);
}

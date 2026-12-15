#include "device.h"
#include <tilefinch/testing.h>
#include <stdio.h>
extern const TilefinchAppConfig tilefinch_bundle;
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"device:%d %s\n",__LINE__,#x); return 1; } } while (0)

static bool mock(void *user, TilefinchView *v)
{
    TilefinchBridgeRequest r;
    for (int i=0;i<8 && tilefinch_bridge_poll(v,&r);i++) {
        if (r.kind!=TILEFINCH_BRIDGE_CALL) continue;
        tf_setPoint_request q;
        if (strcmp(r.name,"setPoint") || !tf_setPoint_request_decode(r.argument,&q) ||
            q.f_channel!=3 || q.f_value!=19.5 || !q.f_enabled) return false;
        ++*(int *)user;
        if (!tf_setPoint_respond(v,r.id,(tf_setPoint_reply){true})) return false;
    }
    return true;
}

int main(void)
{
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context=tilefinch_app_context_create(16u<<20,NULL,&tilefinch_bundle);
    TilefinchBridgeConfig api;
    CHECK(cfg.context && tf_device_config(&api));
    const char *events[]={api.events[0],"scope"};
    api.events=events;
    api.event_count=2;
    int calls=0;
    TilefinchTest t={.app=tilefinch_app_create(&cfg,&api,2000),.user=&calls,.service=mock,
                     .tick_ms=16,.max_steps=100,.peak_limit=14u<<20};
    CHECK(tilefinch_test_wait(&t,"Waiting",-1,0,0));
    TilefinchView *v=tilefinch_app_view(t.app);
    uint64_t id=tilefinch_bridge_document(v);
    uint16_t chart[16][17]={{0}};
    CHECK(!tilefinch_bridge_surface(v,id+1,"scope",TILEFINCH_RGB565,16,16,chart,34,sizeof chart));
    CHECK(tilefinch_bridge_surface(v,id,"scope",TILEFINCH_RGB565,16,16,chart,34,sizeof chart));
    for (unsigned y=0;y<16;y++) for (unsigned x=0;x<16;x++) chart[y][x]=0x07ff;
    CHECK(tilefinch_bridge_surface(v,id,"scope",TILEFINCH_RGB565,16,16,chart,34,sizeof chart));
    CHECK(!tilefinch_bridge_surface(v,id,"scope",TILEFINCH_RGB565,16,16,chart,34,sizeof chart-3));
    CHECK(!tilefinch_bridge_surface(v,id,"scope",TILEFINCH_RGB565,16,16,chart,SIZE_MAX,sizeof chart));
    memset(chart,0,sizeof chart);
    CHECK(tilefinch_test_wait(&t,"Waiting",14,130,0x07ff));
    CHECK(t.stats.bridge.coalesced && t.stats.bridge.queued_bytes==4+16*16*4);
    uint8_t rgba[16*16*4];
    memset(rgba,255,sizeof rgba);
    CHECK(tilefinch_bridge_surface(v,id,"scope",TILEFINCH_RGBA8888,16,16,rgba,64,sizeof rgba));
    CHECK(tilefinch_test_wait(&t,"Waiting",14,130,0xffff));
    CHECK(tf_reading_send(v,tilefinch_bridge_document(v),(tf_reading_value){-7}));
    CHECK(tilefinch_test_wait(&t,"Reading",200,100,0x07e0));
    CHECK(tilefinch_test_tap(&t,30,30));
    CHECK(tilefinch_test_wait(&t,"Applied",200,100,0x001f) && calls==1);
    TilefinchAppDiagnostics d=t.stats;
    CHECK(d.turns && d.javascript && d.memory.current_bytes==d.dom+d.javascript+d.layout+
          d.render+d.other+d.resources+d.style && !d.bridge.pending);
    tf_setPoint_request q;
    uint8_t bytes[tf_setPoint_request_size]={0};
    TilefinchBridgeValue bad={TILEFINCH_BRIDGE_BYTES,bytes,sizeof bytes};
    CHECK(!tf_setPoint_request_decode(bad,&q));
    memcpy(bytes,tf_protocol,4);
    bytes[sizeof bytes-1]=2;
    CHECK(!tf_setPoint_request_decode(bad,&q));
    t.peak_limit=1;
    CHECK(!tilefinch_test_wait(&t,NULL,-1,0,0));
    CHECK(tilefinch_app_destroy(t.app) && tilefinch_context_destroy(cfg.context));
    return 0;
}

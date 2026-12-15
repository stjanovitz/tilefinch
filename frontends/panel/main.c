/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#include "panel.h"
#include <tilefinch/application.h>
#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern const TilefinchAppConfig tilefinch_bundle;
static volatile sig_atomic_t stopped;
static void stop(int sig) { (void)sig; stopped=1; }

static uint64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000 + t.tv_nsec/1000000;
}

static bool sample(TilefinchView *v, unsigned n)
{
    /* Integer tenths keep the JSON independent of the system locale. */
    unsigned t=204+(n%64<32 ? n%64 : 63-n%64);
    char number[16];
    int length=snprintf(number,sizeof number,"%u.%u",t/10,t%10);
    TilefinchBridgeValue value={TILEFINCH_BRIDGE_JSON,number,(size_t)length};
    return tilefinch_bridge_emit(v,tilefinch_bridge_document(v),"sample",value);
}

enum { MAX_INPUTS=4 };
typedef struct {
    TilefinchApp *app;
    bool persistent, restored;
    char settings[512];
    size_t size;
    unsigned retries;
    uint64_t since;
} Panel;

/* Service while waiting for ready(), too. A checkpoint is one complete
   JSON value, not an execution snapshot or a set of independently saved keys. */
static TilefinchStep advance(Panel *panel, unsigned ms)
{
    TilefinchApp *app=panel->app;
    TilefinchView *v=tilefinch_app_view(app);
    TilefinchBridgeRequest req;
    for (int i=0;v && i<8 && tilefinch_bridge_poll(v,&req);i++) {
        if (req.kind!=TILEFINCH_BRIDGE_CALL) continue;
        TilefinchBridgeValue answer={TILEFINCH_BRIDGE_JSON,"true",4};
        bool ok=true;
        if (!strcmp(req.name,"restore")) {
            if (panel->persistent) {
                TilefinchStateResult r=tilefinch_app_state_load(app,1,panel->settings,
                    sizeof panel->settings,&panel->size);
                if (r==TILEFINCH_STATE_MISSING) panel->size=0;
                else ok=r==TILEFINCH_STATE_OK;
            }
            answer.data=panel->size ? panel->settings : "null";
            answer.size=panel->size ? panel->size : 4;
            panel->restored=ok;
        } else if (panel->restored && !strcmp(req.name,"save") &&
                   req.argument.format==TILEFINCH_BRIDGE_JSON &&
                   req.argument.size<=sizeof panel->settings &&
                   tilefinch_app_status(app).phase==TILEFINCH_APP_RUNNING) {
            if (panel->persistent)
                ok=tilefinch_app_state_save(app,1,req.argument.data,req.argument.size)==TILEFINCH_STATE_OK;
            else {
                memcpy(panel->settings,req.argument.data,req.argument.size);
                panel->size=req.argument.size;
            }
        } else ok=false;
        if (!ok || !tilefinch_bridge_resolve(v,req.id,answer))
            tilefinch_bridge_reject(v,req.id,TILEFINCH_BRIDGE_DEVICE_ERROR);
    }
    return tilefinch_app_step(app,ms,NULL,NULL);
}

static bool restart(Panel *p, uint64_t now)
{
    if (!p->retries || now-p->since>=60000) {
        p->retries=0;
        p->since=now;
    }
    if (p->retries>=3) return false;
    p->retries++;
    p->restored=false;
    return tilefinch_app_restart(p->app);
}

static void disconnect_input(Input *in, TilefinchView *v)
{
    if (v && (in->sent || in->pressed)) tilefinch_view_cancel_input(v);
    input_close(in);
}

/* Reopen the same dedicated output. Never reuse a mapping or a borrowed
   SDK frame after losing scanout. A mode change needs a fresh host layout. */
static bool reconnect(Screen *s, const char *card, TilefinchApp *app)
{
    int w=s->mode.hdisplay, h=s->mode.vdisplay;
    TilefinchRotation rotation=s->layout.rotation;
    TilefinchView *v=tilefinch_app_view(app);
    if (v) tilefinch_view_cancel_input(v);
    if (!tilefinch_app_set_activity(app,TILEFINCH_APP_SUSPENDED)) return false;
    if (!screen_close(s)) fprintf(stderr,"Previous display unavailable\n");
    for (unsigned i=0;i<30 && !stopped;i++) {
        if (card && poll(NULL,0,1000)<0) return false;
        if (screen_open(s,card,rotation) && s->mode.hdisplay==w && s->mode.vdisplay==h) {
            if (!tilefinch_app_set_activity(app,TILEFINCH_APP_FOREGROUND)) return false;
            return !v || tilefinch_view_damage_all(tilefinch_app_view(app));
        }
        screen_close(s);
    }
    return false;
}

static bool run(Screen *s, Input *in, int count, Panel *panel, const char *card, const char **paths)
{
    TilefinchApp *app=panel->app;
    uint64_t last=now_ms(), next=last;
    uint64_t probe=last+2000, retry[MAX_INPUTS]={0};
    bool touch[MAX_INPUTS];
    for (int i=0;i<count;i++) touch[i]=in[i].x.maximum>in[i].x.minimum;
    unsigned samples=0, failed_outputs=0;
    while (!stopped) {
        uint64_t now=now_ms();
        unsigned elapsed=now-last>TILEFINCH_MAX_STEP_MS ? TILEFINCH_MAX_STEP_MS : (unsigned)(now-last);
        last=now;
        TilefinchStep step=advance(panel,elapsed);
        TilefinchAppStatus status=tilefinch_app_status(app);
        if (status.phase==TILEFINCH_APP_FAILED) {
            fprintf(stderr,"Panel fault %d\n",(int)status.fault);
            if (!restart(panel,now)) return false;
            for (int i=0;i<count;i++) input_close(&in[i]);
            continue;
        }
        bool painted=step.paint==TILEFINCH_PAINT_READY;
        if ((painted && !screen_present(s,&step.frame)) || (now>=probe && !screen_connected(s))) {
            if (++failed_outputs>3) return false;
            for (int i=0;i<count;i++) input_close(&in[i]);
            if (!reconnect(s,card,app)) return stopped!=0;
            last=now_ms();
            probe=last+2000;
            continue;
        }
        if (painted) failed_outputs=0;
        if (now>=probe) probe=now+2000;
        TilefinchView *v=status.phase==TILEFINCH_APP_RUNNING ? tilefinch_app_view(app) : NULL;
        if (v && now>=next) {
            if (!sample(v,samples++)) return false;
            next=now+500;
            continue;
        }
        unsigned delay=step.next_wakeup_ms;
        if (delay>TILEFINCH_MAX_STEP_MS) delay=TILEFINCH_MAX_STEP_MS;
        if (v && next-now<delay) delay=(unsigned)(next-now);
        uint64_t spent=now_ms()-now;
        struct pollfd p[MAX_INPUTS];
        bool pending[MAX_INPUTS];
        for (int i=0;i<count;i++) {
            if (in[i].fd<0 && now>=retry[i]) {
                if (!input_open(&in[i],paths[i]) ||
                    touch[i]!=(in[i].x.maximum>in[i].x.minimum)) input_close(&in[i]);
                retry[i]=now+1000;
            }
            p[i]=(struct pollfd){.fd=in[i].fd,.events=POLLIN};
            pending[i]=in[i].dev && (in[i].syncing || libevdev_has_event_pending(in[i].dev));
            if (pending[i]) delay=0;
        }
        int rc=poll(p,(nfds_t)count,spent>=delay ? 0 : (int)(delay-spent));
        if (rc<0 && errno==EINTR) continue;
        if (rc<0) return false;
        for (int i=0;i<count;i++) {
            if ((p[i].revents & (POLLHUP|POLLERR|POLLNVAL)) ||
                ((pending[i] || (p[i].revents&POLLIN)) && !input_drain(&in[i],s,v))) {
                disconnect_input(&in[i],v);
                retry[i]=now+1000;
            }
        }
    }
    return true;
}

/* Exercise the same bundle, pixel copy, rotations and event translation
   without DRM master access, virtual input injection or a real seat. */
static bool tap(Screen *s, TilefinchView *v, TilefinchFrame frame, int x, int y, bool unplug)
{
    bool mt=s->layout.rotation==TILEFINCH_ROTATE_90 || s->layout.rotation==TILEFINCH_ROTATE_180;
    TilefinchRect tap;
    if (!tilefinch_display_map(&frame,&s->layout,(TilefinchRect){x,y,1,1},&tap))
        return false;
    Input in={.fd=-1,.mt=mt,.x={.maximum=2*s->mode.hdisplay-2},.y={.maximum=2*s->mode.vdisplay-2}};
    struct input_event press[]={
        {.type=mt?EV_ABS:EV_KEY,.code=mt?ABS_MT_TRACKING_ID:BTN_TOUCH,.value=1},
        {.type=EV_ABS,.code=mt?ABS_MT_POSITION_X:ABS_X,.value=tap.x*2},
        {.type=EV_ABS,.code=mt?ABS_MT_POSITION_Y:ABS_Y,.value=tap.y*2},
        {.type=EV_SYN,.code=SYN_REPORT},
        {.type=mt?EV_ABS:EV_KEY,.code=mt?ABS_MT_TRACKING_ID:BTN_TOUCH,.value=mt?-1:0},
        {.type=EV_SYN,.code=SYN_REPORT}};
    for (size_t j=0;j<sizeof press/sizeof *press;++j) {
        input_event_apply(&in,s,v,press[j]);
        if (unplug && j==3) {
            if (!in.sent) return false;
            disconnect_input(&in,v);
            if (tilefinch_view_touch(v,TILEFINCH_POINTER_UP,x,y)) return false;
            break;
        }
    }
    return true;
}

static bool controls_test(Screen *s, Panel *panel)
{
    TilefinchApp *app=panel->app;
    Input in={0};
    /* Starting on Pause: right to Reset, dial wraps to Pause. Change
       group, open the name editor, type and discard, then apply. */
    /* Check a point inside the expected focus rectangle. Ordinary buttons
       without an explicit aria-label need not supply a snapshot label. */
    const struct {int type,code,value,x,y;} actions[]={
        {EV_KEY,KEY_RIGHT,1,600,410}, {EV_REL,REL_DIAL,1,150,410},
        {EV_REL,REL_WHEEL,-1,600,410}, {EV_KEY,KEY_PAGEUP,1,170,48},
        {EV_KEY,BTN_0,2,170,48}, {EV_KEY,BTN_0,1,0,0},
        {0,50,190,50,190}, {EV_KEY,KEY_BACK,1,0,0},
        {0,170,48,0,0}, {0,80,430,80,430}, {0,50,190,50,190}, {0,700,430,0,0}
    };
    for (size_t j=0;j<sizeof actions/sizeof *actions;j++) {
        TilefinchView *v=tilefinch_app_view(app);
        if (actions[j].type) {
            input_event_apply(&in,s,v,(struct input_event){.type=actions[j].type,
                .code=actions[j].code,.value=actions[j].value});
        } else {
            /* Map only the logical extent using the simulated buffer. */
            TilefinchFrame geometry={.width=800,.height=480,.stride_pixels=800,
                                     .pixels=s->buffers[0].map};
            if (!tap(s,v,geometry,actions[j].code,actions[j].value,false)) return false;
        }
        for (unsigned i=0;i<24;i++) {
            TilefinchStep step=advance(panel,16);
            if (tilefinch_app_status(app).phase!=TILEFINCH_APP_RUNNING) return false;
            if (step.paint==TILEFINCH_PAINT_READY && !screen_present(s,&step.frame)) return false;
        }
        TilefinchSnapshot snap;
        if (!tilefinch_view_snapshot(v,&snap)) return false;
        TilefinchRect r=snap.focus;
        int x=actions[j].x, y=actions[j].y;
        if ((x && (x<r.x || y<r.y || x-r.x>=r.width || y-r.y>=r.height ||
                   r.width>=800)) || (j==7 && strcmp(snap.title,"Cabin monitor"))) {
            fprintf(stderr,"Unexpected control after step %zu\n",j);
            return false;
        }
    }
    char title[64];
    if (!tilefinch_view_title(tilefinch_app_view(app),title,sizeof title) ||
        strcmp(title,"Cabin monitorQ")) {
        fprintf(stderr,"Label edit did not commit\n");
        return false;
    }
    /* Restore before first paint, then refuse a restart loop. */
    for (unsigned i=0;i<3;i++) {
        if (!restart(panel,100+i)) return false;
        for (int j=0;j<100 && tilefinch_app_status(app).phase!=TILEFINCH_APP_RUNNING;j++)
            if (advance(panel,16).paint==TILEFINCH_PAINT_FAILED) return false;
        if (!tilefinch_app_view(app) || !tilefinch_view_title(tilefinch_app_view(app),title,sizeof title)
            || strcmp(title,"Cabin monitorQ")) return false;
    }
    return !restart(panel,200);
}

static bool test(Screen *s, Panel *panel)
{
    TilefinchApp *app=panel->app;
    unsigned frames=0;
    int phase=0;
    for (unsigned i=0;i<160;++i) {
        TilefinchStep step=advance(panel,16);
        if (step.paint==TILEFINCH_PAINT_READY) {
            TilefinchRect spot;
            if (!screen_present(s,&step.frame) ||
                !tilefinch_display_map(&step.frame,&s->layout,(TilefinchRect){10,10,1,1},&spot))
                return false;
            Buffer *b=&s->buffers[s->back^1];
            unsigned char *p=(unsigned char *)b->map+(size_t)spot.y*b->pitch+spot.x*4;
            uint16_t expected=step.frame.pixels[10*step.frame.stride_pixels+10];
            if (!expected || (p[2]>>3)!=(expected>>11) || (p[1]>>2)!=((expected>>5)&63)
                || (p[0]>>3)!=(expected&31)) return false;
            ++frames;
        }
        if (tilefinch_app_status(app).phase!=TILEFINCH_APP_RUNNING) continue;
        TilefinchView *v=tilefinch_app_view(app);
        if (!phase) {
            if (!sample(v,0)) return false;
            phase=1;
            continue;
        }
        char title[64];
        if (!tilefinch_view_title(v,title,sizeof title)) continue;
        if (phase==1 && !strcmp(title,"Live 20.4") && step.paint==TILEFINCH_PAINT_READY) {
            if (!tap(s,v,step.frame,150,410,false)) return false;
            phase=2;
        } else if (phase==2 && !strcmp(title,"Paused")) {
            if (!sample(v,1)) return false;
            phase=3;
        } else if (phase==3 && i>80) {
            if (strcmp(title,"Paused")) return false;
            /* A physical key should activate the focused Pause/Resume button. */
            Input in={0};
            input_event_apply(&in,s,v,(struct input_event){.type=EV_KEY,.code=KEY_ENTER,.value=1});
            phase=4;
        } else if (phase==4 && !strcmp(title,"Resuming")) {
            if (!sample(v,2)) return false;
            phase=5;
        } else if (phase==5 && !strcmp(title,"Live 20.6") && step.paint==TILEFINCH_PAINT_READY) {
            /* The latest (rightmost) bar must reach the bottom even on the
               compact canvas profile. */
            uint16_t bar=step.frame.pixels[349*step.frame.stride_pixels+751];
            if (((bar>>5)&63)<=45 || frames<3) return false;
            uint64_t document=tilefinch_bridge_document(v);
            if (!tap(s,v,step.frame,150,410,true) || !reconnect(s,NULL,app)) return false;
            for (int j=0;j<60;j++) {
                TilefinchStep fresh=advance(panel,16);
                if (fresh.paint!=TILEFINCH_PAINT_READY) continue;
                return tilefinch_bridge_document(v)==document &&
                    fresh.frame.pixels[349*fresh.frame.stride_pixels+751]==bar &&
                    screen_present(s,&fresh.frame) &&
                    tilefinch_view_title(v,title,sizeof title) && !strcmp(title,"Live 20.6") &&
                    controls_test(s,panel);
            }
            return false;
        }
    }
    fprintf(stderr,"Simulation stalled: phase=%d frames=%u\n",phase,frames);
    return false;
}

int main(int argc, char **argv)
{
    const char *card=NULL,*inputs[MAX_INPUTS],*font=NULL,*updates=NULL;
    int count=0;
    bool simulate=false;
    long mib=32, angle=0;
    for (int i=1;i<argc;++i) {
        const char *arg=argv[i];
        if (!strcmp(arg,"--test")) { simulate=true; continue; }
        if (++i>=argc) goto usage;
        if (!strcmp(arg,"--card")) card=argv[i];
        else if (!strcmp(arg,"--input") && count<MAX_INPUTS) inputs[count++]=argv[i];
        else if (!strcmp(arg,"--font")) font=argv[i];
        else if (!strcmp(arg,"--updates")) updates=argv[i];
        else {
            char *end;
            long value=strtol(argv[i],&end,10);
            if (end==argv[i] || *end) goto usage;
            if (!strcmp(arg,"--rotate")) angle=value;
            else if (!strcmp(arg,"--memory")) mib=value;
            else goto usage;
        }
    }
    if ((simulate ? (card || count) : (!card || !count)) || angle<0 || angle>270 || angle%90 ||
        mib<TILEFINCH_MIN_MIB || mib>TILEFINCH_MAX_MIB) goto usage;
    /* Simulated edits must never run against an existing installation. */
    if (simulate && updates) {
        DIR *dir=opendir(updates);
        if (!dir) return 1;
        struct dirent *ent;
        errno=0;
        while ((ent=readdir(dir)))
            if (strcmp(ent->d_name,".") && strcmp(ent->d_name,"..")) break;
        bool empty=!ent && !errno;
        closedir(dir);
        if (!empty) return 1;
    }
    if (!TILEFINCH_COMPATIBLE(TILEFINCH_FEATURE_DISPLAY | TILEFINCH_FEATURE_APP_LIFECYCLE |
                              TILEFINCH_FEATURE_APPLICATION | TILEFINCH_FEATURE_BRIDGE)) return 1;
    signal(SIGINT,stop);
    signal(SIGTERM,stop);
    Screen s={.fd=-1};
    Input in[MAX_INPUTS]={0};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    bool ok=screen_open(&s,card,(TilefinchRotation)(angle/90));
    bool touch=false;
    for (int i=0;i<count;i++) {
        in[i].fd=-1;
        if (ok) ok=input_open(&in[i],inputs[i]);
        if (in[i].x.maximum>in[i].x.minimum) {
            if (touch) ok=false;
            touch=true;
        }
    }
    if (ok) {
        cfg.width=(angle%180) ? s.mode.vdisplay : s.mode.hdisplay;
        cfg.height=(angle%180) ? s.mode.hdisplay : s.mode.vdisplay;
        cfg.sans_font_path=font;
        cfg.context=updates ? tilefinch_app_store_create((size_t)mib<<20,NULL,&tilefinch_bundle,updates)
                            : tilefinch_app_context_create((size_t)mib<<20,NULL,&tilefinch_bundle);
        TilefinchBridgeConfig api;
        const char *events[]={"sample","back"};
        const char *methods[]={"save","restore"};
        if (!cfg.context || !tilefinch_bridge_config_init(&api)) ok=false;
        if (ok) {
            api.events=events;
            api.event_count=2;
            api.methods=methods;
            api.method_count=2;
            TilefinchApp *app=tilefinch_app_create(&cfg,&api,5000);
            Panel panel={.app=app,.persistent=updates!=NULL};
            tilefinch_app_set_watchdog(app,500);
            ok=app && (simulate ? test(&s,&panel) : run(&s,in,count,&panel,card,inputs));
            if (app && !tilefinch_app_destroy(app)) ok=false;
        }
        if (cfg.context && !tilefinch_context_destroy(cfg.context)) ok=false;
    }
    for (int i=0;i<count;i++) input_close(&in[i]);
    if (!screen_close(&s)) { fprintf(stderr,"Could not restore output\n"); ok=false; }
    if (!ok) fprintf(stderr,"Panel failed; check the display mode, input and SDK configuration\n");
    return ok ? 0 : 1;
usage:
    fprintf(stderr,"Usage: %s (--test | --card DRM --input EVENT) [--font TTF] "
                   "[--memory MiB] [--rotate 0|90|180|270] [--updates DIR]\n",argv[0]);
    return 2;
}

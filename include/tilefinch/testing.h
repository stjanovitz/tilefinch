/* Header-only helpers for headless tests of managed apps. */
#ifndef TILEFINCH_TESTING_H
#define TILEFINCH_TESTING_H
#include "tilefinch/application.h"
#include <string.h>

typedef struct {
    TilefinchApp *app;
    void *user;
    /* Called before each step, including before readiness. */
    bool (*service)(void *, TilefinchView *);
    unsigned tick_ms, max_steps;
    size_t peak_limit;
    TilefinchAppDiagnostics stats;
} TilefinchTest;

/* Wait for a complete frame. Optional title and pixel must agree on that
   frame. Pass -1 for x to omit the pixel check. No sleeping or wall timers. */
static inline bool tilefinch_test_wait(TilefinchTest *t, const char *title,
                                       int x, int y, uint16_t pixel)
{
    if (!t || !t->app || !t->max_steps || t->max_steps>100000 || !t->tick_ms ||
        t->tick_ms>TILEFINCH_MAX_STEP_MS) return false;
    for (unsigned i=0;i<t->max_steps;i++) {
        TilefinchView *v=tilefinch_app_view(t->app);
        if (v && t->service && !t->service(t->user,v)) return false;
        TilefinchStep s=tilefinch_app_step(t->app,t->tick_ms,NULL,NULL);
        t->stats.struct_size=sizeof t->stats;
        if (!tilefinch_app_diagnostics(t->app,&t->stats) ||
            (t->peak_limit && t->stats.memory.peak_bytes>t->peak_limit) ||
            s.paint==TILEFINCH_PAINT_FAILED) return false;
        if (s.paint!=TILEFINCH_PAINT_READY) continue;
        if (x!=-1 && (x<0 || y<0 || x>=s.frame.width || y>=s.frame.height ||
            s.frame.pixels[(size_t)y*s.frame.stride_pixels+x]!=pixel)) continue;
        char text[512];
        if (!title || (tilefinch_view_title(tilefinch_app_view(t->app),text,sizeof text) &&
                       !strcmp(text,title))) return true;
    }
    return false;
}

static inline bool tilefinch_test_tap(TilefinchTest *t,int x,int y)
{
    TilefinchView *v=t ? tilefinch_app_view(t->app) : NULL;
    return v && tilefinch_view_touch(v,TILEFINCH_POINTER_DOWN,x,y) &&
                tilefinch_view_touch(v,TILEFINCH_POINTER_UP,x,y);
}
#endif

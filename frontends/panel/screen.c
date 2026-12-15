/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#include "panel.h"
#include <drm_fourcc.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>

/* Dedicated panel only: never take a second connected output away from
   another application. Reuse the running CRTC or choose an idle one. */
static bool select_output(Screen *s, drmModeRes *r)
{
    drmModeConnector *panel = NULL;
    for (int i=0; i<r->count_connectors; ++i) {
        drmModeConnector *c = drmModeGetConnector(s->fd,r->connectors[i]);
        if (!c) goto fail;
        if (c->connection != DRM_MODE_CONNECTED) { drmModeFreeConnector(c); continue; }
        if (panel || !c->count_modes) { drmModeFreeConnector(c); goto fail; }
        panel = c;
    }
    if (!panel) return false;
    s->connector = panel->connector_id;
    if (panel->encoder_id) {
        drmModeEncoder *e = drmModeGetEncoder(s->fd,panel->encoder_id);
        if (!e) goto fail;
        if (e->crtc_id) s->saved = drmModeGetCrtc(s->fd,e->crtc_id);
        drmModeFreeEncoder(e);
    }
    for (int i=0; !s->saved && i<panel->count_encoders; ++i) {
        drmModeEncoder *e = drmModeGetEncoder(s->fd,panel->encoders[i]);
        if (!e) continue;
        for (int j=0; j<r->count_crtcs && j<32; ++j) {
            if (!(e->possible_crtcs & (1u<<j))) continue;
            drmModeCrtc *c = drmModeGetCrtc(s->fd,r->crtcs[j]);
            if (c && !c->mode_valid) { s->saved=c; break; }
            if (c) drmModeFreeCrtc(c);
        }
        drmModeFreeEncoder(e);
    }
    if (!s->saved) goto fail;
    for (int i=0; i<panel->count_modes; ++i) {
        drmModeModeInfo m=panel->modes[i];
        bool portrait = s->layout.rotation & 1;
        int w=portrait ? m.vdisplay : m.hdisplay, h=portrait ? m.hdisplay : m.vdisplay;
        if (w<480 || h<272 || w>TILEFINCH_MAX_WIDTH || h>TILEFINCH_MAX_HEIGHT) continue;
        if (!s->mode.hdisplay || (m.type & DRM_MODE_TYPE_PREFERRED)) s->mode=m;
        if (m.type & DRM_MODE_TYPE_PREFERRED) break;
    }
    drmModeFreeConnector(panel);
    return s->mode.hdisplay != 0;
fail:
    if (panel) drmModeFreeConnector(panel);
    return false;
}

static bool allocate(Screen *s, Buffer *b)
{
    unsigned w=s->mode.hdisplay, h=s->mode.vdisplay;
    if (s->fd < 0) {
        /* Exercise a non-tight scanout pitch even without hardware. */
        b->pitch=w*4+64;
        b->size=(size_t)b->pitch*h;
        b->map=calloc(1,b->size);
        return b->map != NULL;
    }
    struct drm_mode_create_dumb req = {.width=w, .height=h, .bpp=32};
    if (drmIoctl(s->fd,DRM_IOCTL_MODE_CREATE_DUMB,&req)) return false;
    b->handle=req.handle;
    if (req.size>SIZE_MAX || req.pitch<w*4 || req.size/req.pitch<h) return false;
    b->size=(size_t)req.size;
    b->pitch=req.pitch;
    uint32_t handles[4]={req.handle}, strides[4]={req.pitch}, offsets[4]={0};
    if (drmModeAddFB2(s->fd,w,h,DRM_FORMAT_XRGB8888,handles,strides,offsets,&b->fb,0))
        return false;
    struct drm_mode_map_dumb map = {.handle=req.handle};
    if (drmIoctl(s->fd,DRM_IOCTL_MODE_MAP_DUMB,&map)) return false;
    b->map=mmap(NULL,b->size,PROT_READ|PROT_WRITE,MAP_SHARED,s->fd,map.offset);
    return b->map!=MAP_FAILED;
}

bool screen_open(Screen *s, const char *path, TilefinchRotation rotation)
{
    s->layout=(TilefinchDisplayLayout){sizeof s->layout,TILEFINCH_DISPLAY_BGRX8888,rotation};
    if (!path) {
        s->mode.hdisplay=(rotation&1)?480:800;
        s->mode.vdisplay=(rotation&1)?800:480;
    } else {
        s->fd=open(path,O_RDWR|O_CLOEXEC);
        if (s->fd<0) { perror(path); return false; }
        drmModeRes *r=drmModeGetResources(s->fd);
        if (!r) return false;
        bool ok=select_output(s,r);
        drmModeFreeResources(r);
        if (!ok) return false;
    }
    return allocate(s,&s->buffers[0]) && allocate(s,&s->buffers[1]);
}

bool screen_connected(Screen *s)
{
    if (s->fd<0) return true;
    drmModeConnector *c=drmModeGetConnector(s->fd,s->connector);
    if (!c) return false;
    bool connected=c->connection==DRM_MODE_CONNECTED;
    drmModeFreeConnector(c);
    return connected;
}

static void flipped(int fd, unsigned seq, unsigned sec, unsigned us, void *data)
{
    (void)fd; (void)seq; (void)sec; (void)us;
    ((Screen *)data)->pending=false;
}

bool screen_present(Screen *s, const TilefinchFrame *frame)
{
    Buffer *b=&s->buffers[s->back];
    TilefinchRect all={0,0,s->mode.hdisplay,s->mode.vdisplay};
    /* The back buffer is two flips old. A single frame's dirty rectangles
       would leave stale pixels. Complete the copy before queuing the flip. */
    if (!tilefinch_display_read(frame,&s->layout,all,b->map,b->pitch,b->size)) return false;
    if (s->fd>=0) {
        if (!s->started) {
            if (drmModeSetCrtc(s->fd,s->saved->crtc_id,b->fb,0,0,&s->connector,1,&s->mode))
                return false;
        } else {
            if (drmModePageFlip(s->fd,s->saved->crtc_id,b->fb,DRM_MODE_PAGE_FLIP_EVENT,s))
                return false;
            s->pending=true;
            struct pollfd p={.fd=s->fd,.events=POLLIN};
            drmEventContext events={.version=2,.page_flip_handler=flipped};
            if (poll(&p,1,1000)<=0 || !(p.revents&POLLIN) || drmHandleEvent(s->fd,&events)
                || s->pending) return false;
        }
    }
    s->started=true;
    s->back^=1;
    return true;
}

bool screen_close(Screen *s)
{
    bool ok=true;
    drmModeCrtc *c=s->saved;
    if (c && s->started) {
        ok=drmModeSetCrtc(s->fd,c->crtc_id,c->buffer_id,c->x,c->y,
            c->mode_valid ? &s->connector : NULL,c->mode_valid ? 1 : 0,
            c->mode_valid ? &c->mode : NULL)==0;
    }
    if (c) drmModeFreeCrtc(c);
    for (unsigned i=0; i<2; ++i) {
        Buffer *b=&s->buffers[i];
        if (s->fd<0) { free(b->map); continue; }
        if (b->map && b->map!=MAP_FAILED) munmap(b->map,b->size);
        if (b->fb) drmModeRmFB(s->fd,b->fb);
        struct drm_mode_destroy_dumb req={.handle=b->handle};
        if (b->handle) drmIoctl(s->fd,DRM_IOCTL_MODE_DESTROY_DUMB,&req);
    }
    if (s->fd>=0) close(s->fd);
    *s=(Screen){.fd=-1};
    return ok;
}

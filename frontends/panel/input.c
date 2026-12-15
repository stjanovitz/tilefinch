/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#include "panel.h"
#include <tilefinch/application.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

bool input_open(Input *in, const char *path)
{
    in->fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC);
    if (in->fd<0) { perror(path); return false; }
    if (libevdev_new_from_fd(in->fd,&in->dev)<0) return false;
    struct libevdev *dev=in->dev;
    in->mt=libevdev_has_event_code(dev,EV_ABS,ABS_MT_SLOT) &&
           libevdev_has_event_code(dev,EV_ABS,ABS_MT_TRACKING_ID);
    const struct input_absinfo *x=libevdev_get_abs_info(dev,in->mt ? ABS_MT_POSITION_X : ABS_X);
    const struct input_absinfo *y=libevdev_get_abs_info(dev,in->mt ? ABS_MT_POSITION_Y : ABS_Y);
    if (x && y && x->maximum>x->minimum && y->maximum>y->minimum &&
        (in->mt || libevdev_has_event_code(dev,EV_KEY,BTN_TOUCH))) {
        in->x=*x;
        in->y=*y;
        if (in->mt) {
            in->slot=libevdev_get_current_slot(dev);
            in->x.value=libevdev_get_slot_value(dev,0,ABS_MT_POSITION_X);
            in->y.value=libevdev_get_slot_value(dev,0,ABS_MT_POSITION_Y);
        }
        return true;
    }
    static const int keys[]={KEY_ENTER,KEY_OK,KEY_SPACE,BTN_0,BTN_SELECT,KEY_TAB,
        KEY_NEXT,KEY_PAGEDOWN,BTN_1,KEY_PREVIOUS,KEY_PAGEUP,KEY_ESC,KEY_BACK,
        KEY_UP,KEY_DOWN,KEY_LEFT,KEY_RIGHT};
    for (size_t i=0;i<sizeof keys/sizeof *keys;i++)
        if (libevdev_has_event_code(dev,EV_KEY,keys[i])) return true;
    return libevdev_has_event_code(dev,EV_REL,REL_DIAL) ||
        libevdev_has_event_code(dev,EV_REL,REL_WHEEL);
}

void input_close(Input *in)
{
    if (in->dev) libevdev_free(in->dev);
    if (in->fd>=0) close(in->fd);
    *in=(Input){.fd=-1};
}

static int scale(struct input_absinfo a, int size)
{
    if (a.value<=a.minimum) return 0;
    if (a.value>=a.maximum) return size-1;
    return (int)(((int64_t)a.value-a.minimum)*(size-1)/((int64_t)a.maximum-a.minimum));
}

/* Map one primary contact on SYN_REPORT, not one move per axis. */
void input_event_apply(Input *in, const Screen *s, TilefinchView *v, struct input_event e)
{
    if (e.type==EV_ABS) {
        if (in->mt && e.code==ABS_MT_SLOT) { in->slot=e.value; return; }
        if (in->mt && in->slot!=0) return;
        if (e.code==(in->mt ? ABS_MT_POSITION_X : ABS_X)) in->x.value=e.value;
        else if (e.code==(in->mt ? ABS_MT_POSITION_Y : ABS_Y)) in->y.value=e.value;
        else if (in->mt && e.code==ABS_MT_TRACKING_ID) in->pressed=e.value>=0;
        else return;
        in->dirty=true;
    } else if (e.type==EV_KEY && e.code==BTN_TOUCH && !in->mt) {
        in->pressed=e.value!=0;
        in->dirty=true;
    } else if (e.type==EV_REL && (e.code==REL_DIAL || e.code==REL_WHEEL)) {
        tilefinch_view_dial(v,e.value,false);
    } else if (e.type==EV_KEY && (e.value==1 || e.value==2)) {
        switch (e.code) {
        case KEY_ENTER: case KEY_OK: case KEY_SPACE: case BTN_0: case BTN_SELECT:
            if (e.value==1) tilefinch_view_activate(v);
            break;
        case KEY_TAB: tilefinch_view_focus(v,true); break;
        case KEY_NEXT: case KEY_PAGEDOWN: case BTN_1: tilefinch_view_dial(v,1,true); break;
        case KEY_PREVIOUS: case KEY_PAGEUP: tilefinch_view_dial(v,-1,true); break;
        case KEY_ESC: case KEY_BACK:
            if (e.value==1 && !tilefinch_bridge_emit(v,tilefinch_bridge_document(v),"back",
                (TilefinchBridgeValue){TILEFINCH_BRIDGE_JSON,"true",4}))
                fprintf(stderr,"Cannot queue back action\n");
            break;
        case KEY_UP: case KEY_DOWN: case KEY_LEFT: case KEY_RIGHT:
            tilefinch_view_input(v,&(TilefinchPageInput){.kind=TILEFINCH_INPUT_ARROW,
                .direction=e.code==KEY_UP ? TILEFINCH_UP : e.code==KEY_DOWN ?
                    TILEFINCH_DOWN : e.code==KEY_LEFT ? TILEFINCH_LEFT : TILEFINCH_RIGHT});
            break;
        default: break;
        }
    } else if (e.type==EV_SYN && e.code==SYN_REPORT && in->dirty) {
        in->dirty=false;
        if (!in->sent && !in->pressed) return;
        int w=s->mode.hdisplay, h=s->mode.vdisplay;
        int px=scale(in->x,w), py=scale(in->y,h), x=px, y=py;
        switch (s->layout.rotation) {
        case TILEFINCH_ROTATE_90: x=py; y=w-1-px; break;
        case TILEFINCH_ROTATE_180: x=w-1-px; y=h-1-py; break;
        case TILEFINCH_ROTATE_270: x=h-1-py; y=px; break;
        default: break;
        }
        TilefinchPointer phase=!in->sent ? TILEFINCH_POINTER_DOWN :
            in->pressed ? TILEFINCH_POINTER_MOVE : TILEFINCH_POINTER_UP;
        tilefinch_view_touch(v,phase,x,y);
        in->sent=in->pressed;
    }
}

bool input_drain(Input *in, const Screen *s, TilefinchView *v)
{
    for (int i=0;i<128;i++) {
        struct input_event e;
        int rc=libevdev_next_event(in->dev,in->syncing ? LIBEVDEV_READ_FLAG_SYNC :
                                     LIBEVDEV_READ_FLAG_NORMAL,&e);
        if (rc==-EAGAIN) {
            if (!in->syncing) return true;
            in->syncing=false;
            /* Recover coordinates even if the next press doesn't change
               both axes. Don't synthesize a press for a held finger. */
            if (in->mt) {
                in->slot=libevdev_get_current_slot(in->dev);
                in->x.value=libevdev_get_slot_value(in->dev,0,ABS_MT_POSITION_X);
                in->y.value=libevdev_get_slot_value(in->dev,0,ABS_MT_POSITION_Y);
            } else {
                in->x.value=libevdev_get_event_value(in->dev,EV_ABS,ABS_X);
                in->y.value=libevdev_get_event_value(in->dev,EV_ABS,ABS_Y);
            }
            continue;
        }
        if (rc<0) return false;
        if (rc==LIBEVDEV_READ_STATUS_SYNC) {
            if (v && !in->syncing) tilefinch_view_cancel_input(v);
            in->syncing=true;
            in->sent=in->pressed=in->dirty=false;
            continue;
        }
        if (v) input_event_apply(in,s,v,e);
    }
    return true;
}

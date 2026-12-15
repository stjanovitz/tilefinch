/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TF_PANEL_H
#define TF_PANEL_H
#include <tilefinch/display.h>
#include <libevdev/libevdev.h>
#include <xf86drmMode.h>

typedef struct {
    uint32_t fb, handle, pitch;
    size_t size;
    void *map;
} Buffer;

typedef struct {
    int fd;
    uint32_t connector;
    drmModeCrtc *saved;
    drmModeModeInfo mode;
    TilefinchDisplayLayout layout;
    Buffer buffers[2];
    unsigned back;
    bool started, pending;
} Screen;

bool screen_open(Screen *s, const char *path, TilefinchRotation rotation);
bool screen_present(Screen *s, const TilefinchFrame *frame);
bool screen_close(Screen *s);
bool screen_connected(Screen *s);

typedef struct {
    int fd;
    struct libevdev *dev;
    struct input_absinfo x, y;
    bool pressed, sent, dirty, mt, syncing;
    int slot;
} Input;

bool input_open(Input *in, const char *path);
void input_close(Input *in);
bool input_drain(Input *in, const Screen *s, TilefinchView *v);
void input_event_apply(Input *in, const Screen *s, TilefinchView *v, struct input_event e);
#endif

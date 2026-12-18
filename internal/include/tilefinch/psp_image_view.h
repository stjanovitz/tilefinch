#ifndef TILEFINCH_PSP_IMAGE_VIEW_H
#define TILEFINCH_PSP_IMAGE_VIEW_H

#include "tilefinch/psp_ui.h"
#include "tilefinch/embed.h"

/* A view has no ownership of the browser's DOM or surfaces. Source sizes
 * are natural pixels; a replacement raster needn't have the same density. */
typedef struct {
    int width, height;
    int scaled_w, scaled_h;
    int x, y; /* First visible pixel of the scaled, rotated image. */
    unsigned rotation; /* Clockwise quarter turns. */
    unsigned hint_ms;
} PspImageView;

typedef enum {
    PSP_IMAGE_IDLE, PSP_IMAGE_REDRAW, PSP_IMAGE_CLOSE,
    PSP_IMAGE_OPTIONS, PSP_IMAGE_PREVIOUS, PSP_IMAGE_NEXT
} PspImageCommand;

bool psp_image_view_init(PspImageView *view, int width, int height);
PspImageCommand psp_image_view_input(PspImageView *view, PspUiInput input);
/* Paint a borrowed, straight-alpha RGBA8 raster into the entire 480x272
 * screen. No allocations or decoding are performed while panning. */
bool psp_image_view_paint(const PspImageView *view, const uint8_t *rgba,
    int width, int height, uint16_t *pixels, int stride);
/* Optional overlay; index is one-based. */
void psp_image_view_overlay(const PspImageView *view, unsigned index,
    unsigned count, uint16_t *pixels, int stride);

typedef enum {
    PSP_IMAGE_MENU_VIEW, PSP_IMAGE_MENU_SAVE, PSP_IMAGE_MENU_TAB,
    PSP_IMAGE_MENU_QR, PSP_IMAGE_MENU_COPY, PSP_IMAGE_MENU_INFO,
    PSP_IMAGE_MENU_NONE, PSP_IMAGE_MENU_CLOSE
} PspImageChoice;

/* Borrowed for one synchronous modal. No pointer to this panel or to the
 * displayed image is published into the live page's UI. */
typedef struct PspImagePanel {
    PspImageView view;
    const uint8_t *rgba;
    int width, height;
    unsigned index, count, selected;
    bool viewing, menu, info;
    uint8_t actions; /* TILEFINCH_ACTION_* mask; zero for local files. */
    const char *message;
    const PspUiShareQr *qr;
} PspImagePanel;

const char *psp_image_menu_label(PspImageChoice choice);
unsigned psp_image_menu_action(PspImageChoice choice);
unsigned psp_image_menu_items(const PspImagePanel *panel,
                              PspImageChoice items[6]);
PspImageChoice psp_image_menu_input(PspImagePanel *panel, unsigned pressed);

#endif

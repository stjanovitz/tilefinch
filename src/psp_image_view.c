#include "tilefinch/psp_image_view.h"
#include "tilefinch/pixel_math.h"

#include <string.h>

enum { SCREEN_W = 480, SCREEN_H = 272, SHOW_MS = 2000 };

static int clamp(int n, int max)
{
    return n <= 0 || max <= 0 ? 0 : n < max ? n : max;
}

static int scaled(int value, int to, int from)
{
    int n = (int) (((int64_t) value * to + from / 2) / from);
    return n > 0 ? n : 1;
}

static int centered(int offset, int screen, int old_size, int new_size)
{
    if (old_size <= screen) return clamp((new_size - screen) / 2, new_size);
    return clamp(scaled(offset + screen / 2, new_size, old_size)
                     - screen / 2, new_size - screen);
}

/* Scale the longer axis first: a panorama with a one-pixel short edge
 * must still zoom smoothly. Anchor zoom steps at the visible centre. */
static void resize(PspImageView *v, unsigned key)
{
    int w = (v->rotation & 1) ? v->height : v->width;
    int h = (v->rotation & 1) ? v->width : v->height;
    bool wide = w * SCREEN_H >= h * SCREEN_W;
    int fw = wide ? SCREEN_W : scaled(w, SCREEN_H, h);
    int fh = wide ? scaled(h, SCREEN_W, w) : SCREEN_H;
    int nw = fw, nh = fh;
    if (key == PSP_UI_BUTTON_RELOAD) {
        nw = SCREEN_W;
        nh = scaled(h, SCREEN_W, w);
    } else if (key == PSP_UI_BUTTON_CONFIRM
               && v->scaled_w == fw && v->scaled_h == fh) {
        nw = w;
        nh = h;
    } else if (key == PSP_UI_BUTTON_UP || key == PSP_UI_BUTTON_DOWN) {
        int size = w >= h ? v->scaled_w : v->scaled_h;
        int minimum = w >= h ? fw : fh;
        int maximum = 8 * (w >= h ? w : h);
        if (maximum < minimum * 4) maximum = minimum * 4;
        /* Width fit on a narrow strip can already exceed normal zoom. */
        if (maximum < size) maximum = size;
        size = key == PSP_UI_BUTTON_UP ? scaled(size, 5, 4) : scaled(size, 4, 5);
        if (size < minimum) size = minimum;
        if (size > maximum) size = maximum;
        nw = w >= h ? size : scaled(w, size, h);
        nh = w >= h ? scaled(h, size, w) : size;
    }
    v->x = centered(v->x, SCREEN_W, v->scaled_w, nw);
    v->y = key == PSP_UI_BUTTON_RELOAD ? 0 :
        centered(v->y, SCREEN_H, v->scaled_h, nh);
    v->scaled_w = nw;
    v->scaled_h = nh;
}

bool psp_image_view_init(PspImageView *v, int w, int h)
{
    if (!v || w <= 0 || h <= 0 || w > 65535 || h > 65535) return false;
    *v = (PspImageView){.width = w, .height = h, .hint_ms = SHOW_MS};
    resize(v, 0);
    return true;
}

static int pan(int axis, unsigned ms)
{
    int delta = axis - 128;
    int strength = (delta < 0 ? -delta : delta) - 32;
    if (strength <= 0) return 0;
    int distance = (strength * (int) ms + 95) / 96;
    return delta < 0 ? -distance : distance;
}

PspImageCommand psp_image_view_input(PspImageView *v, PspUiInput input)
{
    if (!v || !v->width) return PSP_IMAGE_IDLE;
    unsigned p = input.pressed;
    if (p & PSP_UI_BUTTON_CANCEL) return PSP_IMAGE_CLOSE;
    if (p & PSP_UI_BUTTON_TOOLBAR) return PSP_IMAGE_OPTIONS;
    if (p & PSP_UI_BUTTON_PAGE_UP) return PSP_IMAGE_PREVIOUS;
    if (p & PSP_UI_BUTTON_PAGE_DOWN) return PSP_IMAGE_NEXT;

    unsigned elapsed = input.elapsed_ms ? input.elapsed_ms : 16;
    unsigned step = elapsed > 48 ? 48 : elapsed;
    int x = clamp(v->x + pan(input.analog_x, step), v->scaled_w - SCREEN_W);
    int y = clamp(v->y + pan(input.analog_y, step), v->scaled_h - SCREEN_H);
    unsigned key = p & (PSP_UI_BUTTON_MENU | PSP_UI_BUTTON_CONFIRM
                        | PSP_UI_BUTTON_RELOAD | PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN);
    if (key) {
        if (key & PSP_UI_BUTTON_MENU) {
            v->rotation = (v->rotation + 1u) % 4u;
            resize(v, 0);
        } else resize(v, key & (0u - key));
    } else if (x != v->x || y != v->y) {
        v->x = x;
        v->y = y;
    } else if (!p) {
        unsigned previous = v->hint_ms;
        v->hint_ms = elapsed >= previous ? 0 : previous - elapsed;
        return previous && v->hint_ms < 240 ? PSP_IMAGE_REDRAW : PSP_IMAGE_IDLE;
    }
    v->hint_ms = SHOW_MS;
    return PSP_IMAGE_REDRAW;
}

static int sample(int at, int size, int raster)
{
    return (int) (((int64_t) (2 * at + 1) * raster) / (2 * size));
}

static const struct { const char *label; unsigned action; } choices[] = {
    [PSP_IMAGE_MENU_VIEW] = {"View image", 0},
    [PSP_IMAGE_MENU_SAVE] = {"Save image", TILEFINCH_ACTION_SAVE},
    [PSP_IMAGE_MENU_TAB] = {"Open image in new tab", TILEFINCH_ACTION_TAB},
    [PSP_IMAGE_MENU_QR] = {"Image QR", TILEFINCH_ACTION_SHARE},
    [PSP_IMAGE_MENU_COPY] = {"Copy image address", TILEFINCH_ACTION_COPY},
    [PSP_IMAGE_MENU_INFO] = {"Image info", 0}
};

const char *psp_image_menu_label(PspImageChoice choice)
{
    return (unsigned)choice < PSP_IMAGE_MENU_NONE ? choices[choice].label : NULL;
}

unsigned psp_image_menu_action(PspImageChoice choice)
{
    return (unsigned)choice < PSP_IMAGE_MENU_NONE ? choices[choice].action : 0;
}

unsigned psp_image_menu_items(const PspImagePanel *panel, PspImageChoice items[6])
{
    unsigned n = 0;
    for (unsigned i = panel->viewing ? 1 : 0; i < PSP_IMAGE_MENU_NONE; ++i)
        if (!choices[i].action || (panel->actions & choices[i].action))
            items[n++] = (PspImageChoice)i;
    return n;
}

PspImageChoice psp_image_menu_input(PspImagePanel *panel, unsigned pressed)
{
    PspImageChoice items[6];
    unsigned count = psp_image_menu_items(panel, items);
    if (!pressed) return PSP_IMAGE_MENU_NONE;
    panel->message = NULL;
    if (panel->info) {
        if (pressed & (PSP_UI_BUTTON_CONFIRM | PSP_UI_BUTTON_CANCEL))
            panel->info = false;
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        if (!panel->viewing) return PSP_IMAGE_MENU_CLOSE;
        panel->menu = false;
    } else if (pressed & PSP_UI_BUTTON_UP) {
        panel->selected = (panel->selected + count - 1u) % count;
    } else if (pressed & PSP_UI_BUTTON_DOWN) {
        panel->selected = (panel->selected + 1u) % count;
    } else if (pressed & PSP_UI_BUTTON_CONFIRM) {
        PspImageChoice action = items[panel->selected % count];
        if (action == PSP_IMAGE_MENU_VIEW) {
            panel->viewing = true;
            panel->menu = false;
            panel->selected = 0;
        } else if (action == PSP_IMAGE_MENU_INFO) {
            panel->info = true;
        }
        return action;
    }
    return PSP_IMAGE_MENU_NONE;
}

bool psp_image_view_paint(const PspImageView *v, const uint8_t *rgba,
    int width, int height, uint16_t *pixels, int stride)
{
    if (!v || !rgba || !pixels || width < 1 || height < 1
        || width > 65535 || height > 65535 || stride < SCREEN_W
        || stride > 65535 || (unsigned) width > UINT32_MAX / 4u / (unsigned) height
        || v->scaled_w <= 0 || v->scaled_h <= 0) return false;
    int w = v->scaled_w < SCREEN_W ? v->scaled_w : SCREEN_W;
    int h = v->scaled_h < SCREEN_H ? v->scaled_h : SCREEN_H;
    if (v->x < 0 || v->y < 0 || v->x > v->scaled_w - w || v->y > v->scaled_h - h
        || v->scaled_w > INT32_MAX / 2 || v->scaled_h > INT32_MAX / 2) return false;
    int left = (SCREEN_W - w) / 2, top = (SCREEN_H - h) / 2;
    bool transpose = (v->rotation & 1u) != 0;
    int cols = transpose ? height : width;
    int rows = transpose ? width : height;
    uint16_t x_sample[SCREEN_W];
    for (int x = 0; x < w; ++x) {
        int col = sample(v->x + x, v->scaled_w, cols);
        x_sample[x] = (uint16_t) (v->rotation == 1 || v->rotation == 2
                                    ? cols - 1 - col : col);
    }
    for (int y = 0; y < SCREEN_H; ++y) {
        uint16_t *dst = pixels + y * stride;
        if (y < top || y >= top + h || w < SCREEN_W)
            memset(dst, 0, SCREEN_W * sizeof(*dst));
        if (y < top || y >= top + h) continue;
        int row = sample(v->y + y - top, v->scaled_h, rows);
        if (v->rotation >= 2) row = rows - 1 - row;
        const uint8_t *source = rgba + 4u * (size_t) row * (transpose ? 1 : width);
        unsigned delta = transpose ? 4u * (unsigned) width : 4u;
        for (int x = 0; x < w; ++x) {
            const uint8_t *p = source + x_sample[x] * delta;
            unsigned a = p[3];
            dst[left + x] = a == 255 ? tilefinch_rgb565_pack_u8(p[0], p[1], p[2])
                : tilefinch_rgb565_pack_u8((p[0] * a + 127) / 255,
                                            (p[1] * a + 127) / 255,
                                            (p[2] * a + 127) / 255);
        }
    }
    return true;
}

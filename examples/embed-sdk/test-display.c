/* Display transfer, against the installed headers only: partial reads with
   conversion and rotation, and mixing with the complete-frame copy. */
#include <tilefinch/advanced.h>
#include <tilefinch/display.h>
#include <tilefinch/page_tools.h>
#include <tilefinch/scheduling.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "display:%d %s\n", __LINE__, #x); return 1; } } while (0)

enum { WIDTH = 800, HEIGHT = 480, GUARD = 64, PATTERN = 0xa5 };
static const char *font;

/* Solid colours that RGB565 holds exactly. Pages that show a state paint
   it in these colours, and the tests check the exact pixel value. */
#define PALETTE "<style>.p0{background:#f00}.p1{background:#0f0}.p2{background:#00f}" \
    ".p3{background:#ff0}.p4{background:#f0f}.p5{background:#0ff}#b i{display:block;height:100%}</style>"
/* pal: the colours; swatch(i): a block of colour i for #b, a DOM change
   like a text change rather than a style change. */
#define PALETTE_JS "const pal=['#f00','#0f0','#00f','#ff0','#f0f','#0ff'],swatches=pal.map((_,i)=>{" \
    "const e=document.createElement('i');e.className='p'+i;return e}),swatch=i=>{" \
    "const b=document.getElementById('b');b.replaceChild(swatches[i],b.firstChild)};"
static const uint16_t palette[6] = {0xf800, 0x07e0, 0x001f, 0xffe0, 0xf81f, 0x07ff};
enum { RED = 0xf800, GREEN = 0x07e0, BLUE = 0x001f, YELLOW = 0xffe0, BLACK = 0 };

/* The pixel at x, y must be want in the frame and, when given, in a copy
   of it that a host built from partial reads (stride: the frame width). */
static int expect_pixel(const char *what, const TilefinchFrame *f, const uint16_t *copy, int x, int y,
                        uint16_t want)
{
    uint16_t got = f->pixels[(size_t)y * f->stride_pixels + x];
    uint16_t copied = copy ? copy[(size_t)y * f->width + x] : want;
    if (got == want && copied == want) return 0;
    if (copy) fprintf(stderr, "%s: pixel %d,%d is %04x, panel copy %04x, expected %04x\n", what, x, y, got,
                      copied, want);
    else fprintf(stderr, "%s: pixel %d,%d is %04x, expected %04x\n", what, x, y, got, want);
    return 1;
}

static const char corners[] =
    "<!doctype html><style>body{margin:0;background:#fff;font:18px sans-serif}"
    "div{position:absolute;width:150px;height:90px}</style>"
    "<div style='left:0;top:0;background:#f00'>top left</div>"
    "<div style='right:0;top:0;background:#0f0'>top right</div>"
    "<div style='left:0;bottom:0;background:#00f'>bottom left</div>"
    "<div style='right:0;bottom:0;background:#ff0'><i style='position:absolute;left:8px;top:8px;"
    "right:8px;bottom:8px;background:linear-gradient(90deg,#fc0,#0cf)'></i>bottom right</div>"
    "<p style='margin:200px 0 0 260px'>Middle text with <b>bold</b> and <i>italic</i></p>";

static TilefinchView *open_view(const char *html, int width, int height)
{
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.width = width;
    cfg.height = height;
    cfg.sans_font_path = font;
    char error[200] = "";
    TilefinchView *v = tilefinch_view_create(&cfg, error, sizeof(error));
    if (!v) fprintf(stderr, "create: %s\n", error);
    else if (!tilefinch_view_load_html(v, "https://panel.test/", html, strlen(html))) {
        tilefinch_view_destroy(v);
        return NULL;
    }
    return v;
}

/* Step until a READY frame arrives and nothing more is waiting. */
static bool settle(TilefinchView *v, TilefinchFrame *frame, unsigned steps)
{
    bool ready = false;
    for (unsigned i = 0; i < steps; ++i) {
        TilefinchStep s = tilefinch_view_step(v, 16);
        if (s.paint == TILEFINCH_PAINT_READY) { *frame = s.frame; ready = true; }
        else if (ready && s.paint == TILEFINCH_PAINT_IDLE && s.navigation != TILEFINCH_NAV_LOADING)
            return true;
    }
    return ready;
}

/* Step until a READY frame, within a limit: a wait never hangs the test.
   Callers CHECK the result, so a failure names their line. */
enum { READY_STEPS = 400 };
static bool step_ready(TilefinchView *v, TilefinchStep *s)
{
    for (unsigned i = 0; i < READY_STEPS; ++i) {
        *s = tilefinch_view_step(v, 16);
        if (s->paint == TILEFINCH_PAINT_READY) return true;
    }
    return false;
}

static const TilefinchDisplayFormat formats[] = {
    TILEFINCH_DISPLAY_RGB565, TILEFINCH_DISPLAY_RGB565_BE, TILEFINCH_DISPLAY_RGB888,
    TILEFINCH_DISPLAY_BGR888, TILEFINCH_DISPLAY_RGBA8888, TILEFINCH_DISPLAY_BGRX8888};
static const TilefinchRotation rotations[] = {
    TILEFINCH_ROTATE_0, TILEFINCH_ROTATE_90, TILEFINCH_ROTATE_180, TILEFINCH_ROTATE_270};

/* The panel image built pixel by pixel from the frame. Channel widening
   comes from tilefinch_frame_copy's RGBA output. */
static void reference(const TilefinchFrame *f, const unsigned char *rgba, TilefinchDisplayFormat format,
                      TilefinchRotation rotation, unsigned char *out, int *pw, int *ph)
{
    bool turned = rotation == TILEFINCH_ROTATE_90 || rotation == TILEFINCH_ROTATE_270;
    int W = f->width, H = f->height;
    *pw = turned ? H : W;
    *ph = turned ? W : H;
    size_t bpp = tilefinch_display_pixel_bytes(format);
    for (int py = 0; py < *ph; ++py) for (int px = 0; px < *pw; ++px) {
        int fx, fy;
        switch (rotation) {
        case TILEFINCH_ROTATE_0: fx = px; fy = py; break;
        case TILEFINCH_ROTATE_90: fx = py; fy = H - 1 - px; break;
        case TILEFINCH_ROTATE_180: fx = W - 1 - px; fy = H - 1 - py; break;
        default: fx = W - 1 - py; fy = px; break;
        }
        uint16_t v = f->pixels[(size_t)fy * f->stride_pixels + fx];
        const unsigned char *c = rgba + ((size_t)fy * W + fx) * 4;
        unsigned char *o = out + ((size_t)py * *pw + px) * bpp;
        switch (format) {
        case TILEFINCH_DISPLAY_RGB565: memcpy(o, &v, 2); break;
        case TILEFINCH_DISPLAY_RGB565_BE: o[0] = (unsigned char)(v >> 8); o[1] = (unsigned char)v; break;
        case TILEFINCH_DISPLAY_RGB888: o[0] = c[0]; o[1] = c[1]; o[2] = c[2]; break;
        case TILEFINCH_DISPLAY_BGR888: o[0] = c[2]; o[1] = c[1]; o[2] = c[0]; break;
        case TILEFINCH_DISPLAY_RGBA8888: memcpy(o, c, 4); break;
        default: o[0] = c[2]; o[1] = c[1]; o[2] = c[0]; o[3] = 255; break;
        }
    }
}

static unsigned char *scratch;
static size_t scratch_size;

/* Read one panel rectangle through the call and compare it with the
   reference. Guard bytes around the buffer and the pitch padding must
   stay untouched. */
static int piece(const TilefinchFrame *f, const TilefinchDisplayLayout *layout, const unsigned char *ref,
                 int pw, TilefinchRect r, size_t pad)
{
    size_t bpp = tilefinch_display_pixel_bytes(layout->format);
    size_t row = (size_t)r.width * bpp, pitch = row + pad;
    size_t capacity = (size_t)(r.height - 1) * pitch + row;
    CHECK(capacity + 2 * GUARD <= scratch_size);
    memset(scratch, PATTERN, capacity + 2 * GUARD);
    CHECK(tilefinch_display_read(f, layout, r, scratch + GUARD, pitch, capacity));
    for (size_t i = 0; i < GUARD; ++i)
        CHECK(scratch[i] == PATTERN && scratch[GUARD + capacity + i] == PATTERN);
    for (int y = 0; y < r.height; ++y) {
        const unsigned char *got = scratch + GUARD + (size_t)y * pitch;
        const unsigned char *want = ref + (((size_t)(r.y + y) * pw) + r.x) * bpp;
        CHECK(!memcmp(got, want, row));
        if (y + 1 < r.height) for (size_t i = row; i < pitch; ++i) CHECK(got[i] == PATTERN);
    }
    return 0;
}

/* The frame corner (0 top left, 1 top right, 2 bottom right, 3 bottom
   left) that is panel corner k, clockwise from its top left, for each
   rotation; and panel corner k as a 1 by 1 rectangle. */
static const unsigned char panel_corner[4][4] = {{0, 1, 2, 3}, {3, 0, 1, 2}, {2, 3, 0, 1}, {1, 2, 3, 0}};
static TilefinchRect corner_rect(int pw, int ph, int k)
{
    return (TilefinchRect){k == 1 || k == 2 ? pw - 1 : 0, k >= 2 ? ph - 1 : 0, 1, 1};
}

/* A frame whose stride is wider than its width, allocated to end exactly
   at its last pixel so that a read past it is caught. Every pixel has its
   own value; the padding between rows has another. */
enum { EW = 37, EH = 23, ESTRIDE = 45, EPAD = 0xf81f };
static uint16_t edge_value(int x, int y) { return (uint16_t)((x + y * EW) * 5 + 1); }

static int read_edges(void)
{
    size_t count = (size_t)(EH - 1) * ESTRIDE + EW;
    uint16_t *pixels = malloc(count * 2);
    unsigned char *rgba = malloc((size_t)EW * EH * 4), *ref = malloc((size_t)EW * EH * 4);
    scratch_size = (size_t)EW * EH * 4 * 2 + 4 * GUARD;
    scratch = malloc(scratch_size);
    CHECK(pixels && rgba && ref && scratch);
    for (size_t i = 0; i < count; ++i) pixels[i] = EPAD;
    for (int y = 0; y < EH; ++y)
        for (int x = 0; x < EW; ++x) pixels[(size_t)y * ESTRIDE + x] = edge_value(x, y);
    TilefinchFrame f = {pixels, EW, EH, ESTRIDE};
    TilefinchRect changed;
    CHECK(tilefinch_frame_copy(&f, TILEFINCH_RGBA8888, rgba, EW * 4, (size_t)EW * EH * 4, false, &changed));
    static const int corner_x[4] = {0, EW - 1, EW - 1, 0}, corner_y[4] = {0, 0, EH - 1, EH - 1};
    for (size_t ri = 0; ri < 4; ++ri) {
        bool turned = ri == 1 || ri == 3;
        int pw = turned ? EH : EW, ph = turned ? EW : EH;
        TilefinchDisplayLayout flat = {sizeof flat, TILEFINCH_DISPLAY_RGB565, rotations[ri]};
        for (int k = 0; k < 4; ++k) {
            uint16_t got = 0;
            int c = panel_corner[ri][k];
            CHECK(tilefinch_display_read(&f, &flat, corner_rect(pw, ph, k), &got, 2, 2));
            CHECK(got == edge_value(corner_x[c], corner_y[c]));
        }
        for (size_t fi = 0; fi < sizeof formats / sizeof *formats; ++fi) {
            TilefinchDisplayLayout layout = {sizeof layout, formats[fi], rotations[ri]};
            int rw, rh;
            reference(&f, rgba, formats[fi], rotations[ri], ref, &rw, &rh);
            CHECK(rw == pw && rh == ph);
            const TilefinchRect pieces[] = {
                {0, 0, pw, ph}, {0, 0, 1, 1}, {pw - 1, 0, 1, 1}, {0, ph - 1, 1, 1}, {pw - 1, ph - 1, 1, 1},
                {0, 0, pw, 1}, {0, ph - 1, pw, 1}, {0, 0, 1, ph}, {pw - 1, 0, 1, ph},
                {0, 0, 2, 2}, {pw - 2, 0, 2, 2}, {0, ph - 2, 2, 2}, {pw - 2, ph - 2, 2, 2},
            };
            for (size_t p = 0; p < sizeof pieces / sizeof *pieces; ++p)
                for (size_t pad = 0; pad < 8; pad += 7)
                    CHECK(!piece(&f, &layout, ref, pw, pieces[p], pad));
        }
    }
    free(pixels);
    free(rgba);
    free(ref);
    free(scratch);
    return 0;
}

/* T1: every format and rotation, read in pieces, equals the reference. */
static int test_read(void)
{
    CHECK(!read_edges());
    TilefinchView *v = open_view(corners, WIDTH, HEIGHT);
    CHECK(v);
    TilefinchFrame f;
    CHECK(settle(v, &f, 400));
    unsigned char *rgba = malloc((size_t)WIDTH * HEIGHT * 4);
    unsigned char *ref = malloc((size_t)WIDTH * HEIGHT * 4);
    scratch_size = (size_t)WIDTH * HEIGHT * 4 * 2 + 4 * GUARD;
    scratch = malloc(scratch_size);
    CHECK(rgba && ref && scratch);
    TilefinchRect changed;
    CHECK(tilefinch_frame_copy(&f, TILEFINCH_RGBA8888, rgba, (size_t)WIDTH * 4,
                               (size_t)WIDTH * HEIGHT * 4, false, &changed));
    /* The page must give distinct corners, or rotation errors could hide. */
    CHECK(f.pixels[0] != f.pixels[WIDTH - 1] && f.pixels[0] != f.pixels[(HEIGHT - 1) * f.stride_pixels]);
    /* The page's corner colours reach every rotated panel's corners. */
    static const uint16_t corner_colour[4] = {RED, GREEN, YELLOW, BLUE};
    static const unsigned char corner_rgba[4][4] = {
        {255, 0, 0, 255}, {0, 255, 0, 255}, {255, 255, 0, 255}, {0, 0, 255, 255}};
    for (size_t ri = 0; ri < 4; ++ri) {
        bool turned = ri == 1 || ri == 3;
        int pw = turned ? HEIGHT : WIDTH, ph = turned ? WIDTH : HEIGHT;
        TilefinchDisplayLayout flat = {sizeof flat, TILEFINCH_DISPLAY_RGB565, rotations[ri]};
        TilefinchDisplayLayout wide = {sizeof wide, TILEFINCH_DISPLAY_RGBA8888, rotations[ri]};
        for (int k = 0; k < 4; ++k) {
            uint16_t got = 0;
            unsigned char rgba_px[4] = {0};
            int c = panel_corner[ri][k];
            CHECK(tilefinch_display_read(&f, &flat, corner_rect(pw, ph, k), &got, 2, 2));
            CHECK(tilefinch_display_read(&f, &wide, corner_rect(pw, ph, k), rgba_px, 4, 4));
            if (got != corner_colour[c]) fprintf(stderr, "rotation %zu corner %d: %04x\n", ri, k, got);
            CHECK(got == corner_colour[c] && !memcmp(rgba_px, corner_rgba[c], 4));
        }
    }
    for (size_t fi = 0; fi < sizeof formats / sizeof *formats; ++fi)
    for (size_t ri = 0; ri < sizeof rotations / sizeof *rotations; ++ri) {
        TilefinchDisplayLayout layout = {sizeof layout, formats[fi], rotations[ri]};
        int pw, ph;
        reference(&f, rgba, formats[fi], rotations[ri], ref, &pw, &ph);
        TilefinchRect whole;
        CHECK(tilefinch_display_map(&f, &layout, (TilefinchRect){0, 0, WIDTH, HEIGHT}, &whole));
        CHECK(whole.x == 0 && whole.y == 0 && whole.width == pw && whole.height == ph);
        CHECK(!piece(&f, &layout, ref, pw, whole, 0));
        CHECK(!piece(&f, &layout, ref, pw, whole, 7));
        for (int y = 0; y < ph; y += 13) CHECK(!piece(&f, &layout, ref, pw, (TilefinchRect){0, y, pw, 1}, 0));
        for (int x = 0; x < pw; x += 11) CHECK(!piece(&f, &layout, ref, pw, (TilefinchRect){x, 0, 1, ph}, 3));
        CHECK(!piece(&f, &layout, ref, pw, (TilefinchRect){0, 0, 1, 1}, 0));
        CHECK(!piece(&f, &layout, ref, pw, (TilefinchRect){pw - 1, 0, 1, 1}, 0));
        CHECK(!piece(&f, &layout, ref, pw, (TilefinchRect){0, ph - 1, 1, 1}, 0));
        CHECK(!piece(&f, &layout, ref, pw, (TilefinchRect){pw - 1, ph - 1, 1, 1}, 0));
        for (int y = 0; y < ph; y += 3) {
            int h = ph - y < 3 ? ph - y : 3;
            CHECK(!piece(&f, &layout, ref, pw, (TilefinchRect){5, y, pw - 9, h}, 5));
        }
    }
    free(rgba);
    free(ref);
    free(scratch);
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

static bool untouched(const unsigned char *buffer, size_t size)
{
    for (size_t i = 0; i < size; ++i) if (buffer[i] != PATTERN) return false;
    return true;
}

/* T2: bad input is refused and writes nothing; map agrees with read. */
static int test_refuse(void)
{
    TilefinchView *v = open_view(corners, WIDTH, HEIGHT);
    CHECK(v);
    TilefinchFrame f;
    CHECK(settle(v, &f, 400));
    static unsigned char out[4096];
    TilefinchDisplayLayout ok = {sizeof ok, TILEFINCH_DISPLAY_RGB888, TILEFINCH_ROTATE_90};
    TilefinchRect r = {10, 10, 20, 4};
    size_t pitch = 20 * 3, cap = 4 * pitch;
    memset(out, PATTERN, sizeof out);
    CHECK(!tilefinch_display_read(NULL, &ok, r, out, pitch, cap));
    CHECK(!tilefinch_display_read(&f, NULL, r, out, pitch, cap));
    CHECK(!tilefinch_display_read(&f, &ok, r, NULL, pitch, cap));
    CHECK(!tilefinch_display_read(&f, &ok, (TilefinchRect){HEIGHT - 19, 0, 20, 1}, out, pitch, cap));
    CHECK(!tilefinch_display_read(&f, &ok, (TilefinchRect){0, WIDTH, 1, 1}, out, pitch, cap));
    CHECK(!tilefinch_display_read(&f, &ok, (TilefinchRect){-1, 0, 2, 1}, out, pitch, cap));
    CHECK(!tilefinch_display_read(&f, &ok, (TilefinchRect){0, 0, 0, 1}, out, pitch, cap));
    CHECK(!tilefinch_display_read(&f, &ok, (TilefinchRect){0, 0, 1, 0}, out, pitch, cap));
    CHECK(!tilefinch_display_read(&f, &ok, r, out, pitch - 1, cap));
    CHECK(!tilefinch_display_read(&f, &ok, r, out, pitch, cap - 1));
    CHECK(!tilefinch_display_read(&f, &ok, r, out, 0, cap));
    TilefinchDisplayLayout bad = ok;
    bad.format = (TilefinchDisplayFormat)6;
    CHECK(!tilefinch_display_read(&f, &bad, r, out, pitch, cap));
    CHECK(tilefinch_display_pixel_bytes(bad.format) == 0);
    bad = ok;
    bad.rotation = (TilefinchRotation)4;
    CHECK(!tilefinch_display_read(&f, &bad, r, out, pitch, cap));
    bad = ok;
    bad.struct_size = sizeof bad - 1;
    CHECK(!tilefinch_display_read(&f, &bad, r, out, pitch, cap));
    bad.struct_size = 0;
    CHECK(!tilefinch_display_read(&f, &bad, r, out, pitch, cap));
    TilefinchFrame broken = f;
    broken.stride_pixels = (size_t)f.width - 1;
    CHECK(!tilefinch_display_read(&broken, &ok, r, out, pitch, cap));
    /* The buffer must not overlap the frame. */
    CHECK(!tilefinch_display_read(&f, &ok, r, (void *)f.pixels, pitch, cap));
    CHECK(untouched(out, sizeof out));
    /* Exact capacity and the smallest pitch are accepted. */
    CHECK(tilefinch_display_read(&f, &ok, r, out, pitch, cap));
    CHECK(untouched(out + cap, sizeof out - cap));

    TilefinchRect p = {1, 2, 3, 4};
    CHECK(!tilefinch_display_map(NULL, &ok, r, &p) && !p.width && !p.height);
    p.width = 5;
    CHECK(!tilefinch_display_map(&f, &bad, r, &p) && !p.width);
    CHECK(!tilefinch_display_map(&f, &ok, r, NULL));
    CHECK(!tilefinch_display_map(&f, &ok, (TilefinchRect){WIDTH, 0, 5, 5}, &p) && !p.width);
    CHECK(!tilefinch_display_map(&f, &ok, (TilefinchRect){0, 0, 0, 5}, &p) && !p.width);
    /* Clipping: a rectangle reaching past the frame maps its visible part. */
    CHECK(tilefinch_display_map(&f, &(TilefinchDisplayLayout){sizeof ok, TILEFINCH_DISPLAY_RGB565,
        TILEFINCH_ROTATE_0}, (TilefinchRect){-10, -10, 30, 40}, &p));
    CHECK(p.x == 0 && p.y == 0 && p.width == 20 && p.height == 30);

    /* Map then read equals reading the frame rectangle unrotated and
       rotating it here. */
    TilefinchRect fr = {123, 77, 41, 29};
    static uint16_t plain[41 * 29], turned_px[41 * 29];
    TilefinchDisplayLayout flat = {sizeof flat, TILEFINCH_DISPLAY_RGB565, TILEFINCH_ROTATE_0};
    CHECK(tilefinch_display_read(&f, &flat, fr, plain, 41 * 2, sizeof plain));
    for (size_t ri = 0; ri < 4; ++ri) {
        TilefinchDisplayLayout lay = {sizeof lay, TILEFINCH_DISPLAY_RGB565, rotations[ri]};
        CHECK(tilefinch_display_map(&f, &lay, fr, &p));
        bool turned = ri == 1 || ri == 3;
        CHECK(p.width == (turned ? fr.height : fr.width) && p.height == (turned ? fr.width : fr.height));
        CHECK(tilefinch_display_read(&f, &lay, p, turned_px, (size_t)p.width * 2, sizeof turned_px));
        for (int py = 0; py < p.height; ++py) for (int px = 0; px < p.width; ++px) {
            int x, y; /* position inside the frame rectangle */
            switch (ri) {
            case 0: x = px; y = py; break;
            case 1: x = py; y = fr.height - 1 - px; break;
            case 2: x = fr.width - 1 - px; y = fr.height - 1 - py; break;
            default: x = fr.width - 1 - py; y = px; break;
            }
            CHECK(turned_px[py * p.width + px] == plain[y * fr.width + x]);
        }
    }
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

/* A reading that ticks 40 times and stops. Each tick colours the block
   beside it; the title names the last colour once the ticks stop. */
static const char ticking[] =
    "<!doctype html><meta name=viewport content='width=device-width, initial-scale=1'>"
    "<style>body{margin:0;background:#10283c;color:#eaf7ff;font:20px sans-serif}"
    ".card{position:absolute;width:220px;height:120px;background:#17384f;padding:12px}"
    "#t{font-size:56px;color:#56ddc0}</style>" PALETTE
    "<div class=card style='left:20px;top:80px'>Cabin<br><span id=t>20.0</span></div>"
    "<div class=card style='left:280px;top:80px'>Outside<br><span>11.5</span></div>"
    "<b id=b class=p0 style='position:absolute;left:200px;top:180px;width:30px;height:30px'></b>"
    "<script>let n=0;const t=document.getElementById('t'),b=document.getElementById('b');"
    "const tick=setInterval(()=>{n++;t.textContent='2'+(n%10)+'.'+(n%7);b.className='p'+n%6;"
    "if(n==40){clearInterval(tick);document.title='t'+n%6}},50)</script>";
enum { TICK_X = 215, TICK_Y = 195 }; /* inside the block */

/* The colour index a stopped page names in its title as "t<i>", or -1. */
static int stopped_tick(TilefinchView *v)
{
    char title[64] = "";
    unsigned i;
    if (!tilefinch_view_title(v, title, sizeof title) || sscanf(title, "t%u", &i) != 1 || i >= 6)
        return -1;
    return (int)i;
}

/* T10: the feature is present, and the complete-frame copy and the
   partial read agree on every frame of one view. */
static int test_mixed(void)
{
    CHECK(TILEFINCH_COMPATIBLE(TILEFINCH_FEATURE_DISPLAY));
    CHECK(tilefinch_features() & TILEFINCH_FEATURE_DISPLAY);
    TilefinchView *v = open_view(ticking, WIDTH, HEIGHT);
    CHECK(v);
    static uint16_t retained[WIDTH * HEIGHT], panel[WIDTH * HEIGHT], partial[WIDTH * HEIGHT];
    TilefinchDisplayLayout flat = {sizeof flat, TILEFINCH_DISPLAY_RGB565, TILEFINCH_ROTATE_0};
    unsigned frames = 0;
    for (unsigned i = 0; i < 300; ++i) {
        TilefinchStep s = tilefinch_view_step(v, 16);
        if (s.paint != TILEFINCH_PAINT_READY) continue;
        ++frames;
        TilefinchRect changed;
        CHECK(tilefinch_frame_copy(&s.frame, TILEFINCH_RGB565, retained, WIDTH * 2, sizeof retained,
                                   frames > 1, &changed));
        CHECK(tilefinch_display_read(&s.frame, &flat, (TilefinchRect){0, 0, WIDTH, HEIGHT},
                                     panel, WIDTH * 2, sizeof panel));
        CHECK(!memcmp(retained, panel, sizeof panel));
        /* Take and read only the reported rectangles into a second buffer. */
        TilefinchRect rects[TILEFINCH_DAMAGE_RECT_LIMIT];
        TilefinchDamage d = {sizeof d};
        CHECK(tilefinch_view_take_damage(v, &d, rects, TILEFINCH_DAMAGE_RECT_LIMIT));
        for (unsigned r = 0; r < d.count; ++r) {
            uint16_t *at = partial + (size_t)rects[r].y * WIDTH + rects[r].x;
            CHECK(tilefinch_display_read(&s.frame, &flat, rects[r], at, WIDTH * 2,
                                         sizeof partial - (size_t)(at - partial) * 2));
        }
        CHECK(!memcmp(retained, partial, sizeof partial));
    }
    CHECK(frames > 5);
    /* The ticks stopped long ago: the copies of the last frame, whole and
       from partial reads, show the block of the last tick. */
    int tick = stopped_tick(v);
    CHECK(tick >= 0);
    const TilefinchFrame copied = {retained, WIDTH, HEIGHT, WIDTH};
    CHECK(!expect_pixel("mixed", &copied, partial, TICK_X, TICK_Y, palette[tick]));
    CHECK(panel[TICK_Y * WIDTH + TICK_X] == palette[tick]);
    CHECK(tilefinch_view_destroy(v));
    return 0;
}


/* T3: the damage contract. */
static int test_contract(void)
{
    TilefinchView *v = open_view(ticking, WIDTH, HEIGHT);
    CHECK(v);
    TilefinchRect rects[TILEFINCH_DAMAGE_RECT_LIMIT];
    TilefinchDamage d = {sizeof d};
    TilefinchFrame f;
    TilefinchStep s;
    CHECK(step_ready(v, &s));
    f = s.frame;
    /* Refused calls leave the damage pending. */
    CHECK(!tilefinch_view_take_damage(NULL, &d, rects, 1));
    CHECK(!tilefinch_view_take_damage(v, NULL, rects, 1));
    CHECK(!tilefinch_view_take_damage(v, &d, NULL, 1));
    CHECK(!tilefinch_view_take_damage(v, &d, rects, 0));
    d.struct_size = sizeof d - 1;
    CHECK(!tilefinch_view_take_damage(v, &d, rects, 1));
    d.struct_size = 0;
    CHECK(!tilefinch_view_take_damage(v, &d, rects, 1));
    CHECK(!tilefinch_view_damage_all(NULL));
    d = (TilefinchDamage){sizeof d};
    CHECK(tilefinch_view_take_damage(v, &d, rects, TILEFINCH_DAMAGE_RECT_LIMIT));
    CHECK(d.full && d.count == 1 && d.width == f.width && d.height == f.height);
    CHECK(rects[0].x == 0 && rects[0].y == 0 && rects[0].width == WIDTH && rects[0].height == HEIGHT);
    CHECK(d.bounds.width == WIDTH && d.bounds.height == HEIGHT);
    /* No paint since the previous take: nothing. */
    CHECK(tilefinch_view_take_damage(v, &d, rects, TILEFINCH_DAMAGE_RECT_LIMIT));
    CHECK(!d.full && d.count == 0 && d.width == WIDTH && d.bounds.width == 0);
    CHECK(tilefinch_view_damage_all(v));
    CHECK(tilefinch_view_take_damage(v, &d, rects, 1));
    CHECK(d.full && d.count == 1);
    CHECK(tilefinch_view_take_damage(v, &d, rects, 1) && d.count == 0);
    /* A resize reports the whole frame at the new size. */
    CHECK(tilefinch_view_resize(v, 640, 400));
    CHECK(step_ready(v, &s));
    CHECK(s.frame.width == 640 && s.frame.height == 400);
    CHECK(tilefinch_view_take_damage(v, &d, rects, TILEFINCH_DAMAGE_RECT_LIMIT));
    CHECK(d.full && d.count == 1 && d.width == 640 && d.height == 400);
    CHECK(rects[0].width == 640 && rects[0].height == 400);
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

/* T4 and T5: a shadow copy of the frame that receives only the reported
   rectangles must equal the frame after every take. */
typedef struct {
    TilefinchView *v;
    uint16_t *shadow;
    int width, height;
    unsigned capacity, takes, full, frames;
    bool skip_third, last_full, last_merged;
    unsigned long long area;
} Exact;

static int exact_take(Exact *e, const TilefinchFrame *f)
{
    TilefinchRect rects[TILEFINCH_DAMAGE_RECT_LIMIT + 1];
    TilefinchDamage d = {sizeof d};
    memset(rects, 0x5a, sizeof rects);
    CHECK(tilefinch_view_take_damage(e->v, &d, rects, e->capacity));
    ++e->takes;
    CHECK(d.count <= e->capacity && d.count <= TILEFINCH_DAMAGE_RECT_LIMIT);
    CHECK(d.width == f->width && d.height == f->height);
    e->last_full = d.full;
    e->last_merged = d.merged;
    if (e->width != f->width || e->height != f->height) {
        CHECK(d.full);
        free(e->shadow);
        e->width = f->width;
        e->height = f->height;
        e->shadow = calloc((size_t)e->width * e->height, 2);
        CHECK(e->shadow);
    }
    if (d.full) {
        ++e->full;
        CHECK(d.count == 1 && rects[0].x == 0 && rects[0].y == 0 &&
              rects[0].width == f->width && rects[0].height == f->height);
    }
    int left = f->width, top = f->height, right = 0, bottom = 0;
    for (unsigned i = 0; i < d.count; ++i) {
        TilefinchRect r = rects[i];
        CHECK(r.width > 0 && r.height > 0 && r.x >= 0 && r.y >= 0 &&
              r.x + r.width <= f->width && r.y + r.height <= f->height);
        if (i) CHECK(r.y > rects[i - 1].y || (r.y == rects[i - 1].y && r.x > rects[i - 1].x));
        for (unsigned j = 0; j < i; ++j) {
            TilefinchRect o = rects[j];
            CHECK(r.x >= o.x + o.width || o.x >= r.x + r.width ||
                  r.y >= o.y + o.height || o.y >= r.y + r.height);
        }
        if (r.x < left) left = r.x;
        if (r.y < top) top = r.y;
        if (r.x + r.width > right) right = r.x + r.width;
        if (r.y + r.height > bottom) bottom = r.y + r.height;
        e->area += (unsigned long long)r.width * r.height;
        for (int y = r.y; y < r.y + r.height; ++y)
            memcpy(e->shadow + (size_t)y * e->width + r.x,
                   f->pixels + (size_t)y * f->stride_pixels + r.x, (size_t)r.width * 2);
    }
    CHECK(rects[d.count].width == 0x5a5a5a5a);
    if (d.count) CHECK(d.bounds.x == left && d.bounds.y == top &&
                       d.bounds.width == right - left && d.bounds.height == bottom - top);
    else CHECK(!d.bounds.width && !d.bounds.height);
    for (int y = 0; y < f->height; ++y) {
        if (memcmp(e->shadow + (size_t)y * e->width, f->pixels + (size_t)y * f->stride_pixels,
                   (size_t)f->width * 2)) {
            int x = 0;
            while (e->shadow[(size_t)y * e->width + x] == f->pixels[(size_t)y * f->stride_pixels + x]) ++x;
            fprintf(stderr, "missed change at %d,%d after take %u (%u rects)\n", x, y, e->takes, d.count);
            for (unsigned i = 0; i < d.count; ++i)
                fprintf(stderr, "  rect %d,%d %dx%d\n", rects[i].x, rects[i].y, rects[i].width, rects[i].height);
            return 1;
        }
    }
    return 0;
}

/* One READY frame. Every third frame is not taken (accumulation). */
static int exact_frame(Exact *e, const TilefinchFrame *f)
{
    ++e->frames;
    if (e->skip_third && e->frames % 3 == 0) return 0;
    return exact_take(e, f);
}

/* Returns true and fills out when it produced a frame outside a step. */
typedef bool (*Action)(TilefinchView *v, unsigned step, TilefinchFrame *out);
/* Checks known pixels of a frame and, when given, of the copy built from
   its reported rectangles (stride: the frame width). settled: the page has
   stopped changing. */
typedef int (*Expect)(const char *name, TilefinchView *v, const TilefinchFrame *f, const uint16_t *copy,
                      bool settled);
typedef struct {
    const char *name;
    const char *html;
    int width, height;
    unsigned steps;
    Action act;
    size_t memory;
    Expect expect;    /* After the steps, step until the page settles, then check. */
    bool every_frame; /* Check every ready frame too. */
} Scenario;

static int run_exact(const Scenario *sc, unsigned capacity, bool skip_third, Exact *stats)
{
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.width = sc->width;
    cfg.height = sc->height;
    if (sc->memory) cfg.memory_bytes = sc->memory;
    cfg.sans_font_path = font;
    char error[200] = "";
    TilefinchView *v = tilefinch_view_create(&cfg, error, sizeof(error));
    if (!v) { fprintf(stderr, "%s: create: %s\n", sc->name, error); return 1; }
    CHECK(tilefinch_view_load_html(v, "https://panel.test/", sc->html, strlen(sc->html)));
    Exact e = {.v = v, .capacity = capacity, .skip_third = skip_third};
    TilefinchFrame last = {0};
    for (unsigned i = 0; i < sc->steps; ++i) {
        TilefinchFrame outside;
        if (sc->act && sc->act(v, i, &outside)) {
            last = outside;
            if (exact_take(&e, &outside)) {
                fprintf(stderr, "%s: after action at step %u\n", sc->name, i);
                return 1;
            }
        }
        TilefinchStep s = tilefinch_view_step(v, 16);
        if (s.paint != TILEFINCH_PAINT_READY) continue;
        last = s.frame;
        if (sc->every_frame && sc->expect(sc->name, v, &s.frame, NULL, false)) {
            fprintf(stderr, "%s: capacity %u%s, frame at step %u\n", sc->name, capacity,
                    skip_third ? ", skipping" : "", i);
            return 1;
        }
        if (exact_frame(&e, &s.frame)) {
            fprintf(stderr, "%s: capacity %u%s, step %u\n", sc->name, capacity,
                    skip_third ? ", skipping" : "", i);
            return 1;
        }
    }
    /* Settled: eight steps in a row without paint work or loading. */
    for (unsigned quiet = 0, i = 0; sc->expect && quiet < 8; ++i) {
        CHECK(i < 2000);
        TilefinchStep s = tilefinch_view_step(v, 16);
        quiet = s.paint == TILEFINCH_PAINT_IDLE && s.navigation != TILEFINCH_NAV_LOADING ? quiet + 1 : 0;
        if (s.paint != TILEFINCH_PAINT_READY) continue;
        last = s.frame;
        if (exact_frame(&e, &s.frame)) {
            fprintf(stderr, "%s: settling\n", sc->name);
            return 1;
        }
    }
    /* Whatever was not taken is reported by the final take. */
    if (last.pixels && exact_take(&e, &last)) {
        fprintf(stderr, "%s: final take\n", sc->name);
        return 1;
    }
    if (e.frames < 3) {
        fprintf(stderr, "%s: only %u frames\n", sc->name, e.frames);
        return 1;
    }
    if (sc->expect && sc->expect(sc->name, v, &last, e.shadow, true)) {
        fprintf(stderr, "%s: capacity %u%s, settled frame\n", sc->name, capacity,
                skip_third ? ", skipping" : "");
        return 1;
    }
    free(e.shadow);
    CHECK(tilefinch_view_destroy(v));
    if (stats) {
        stats->takes += e.takes;
        stats->full += e.full;
        stats->frames += e.frames;
        stats->area += e.area;
    }
    return 0;
}

#define PAGE_HEAD "<!doctype html><meta name=viewport content='width=device-width, initial-scale=1'>" \
    "<style>body{margin:0;background:#10283c;color:#eaf7ff;font:20px sans-serif}" \
    ".card{position:absolute;width:220px;height:120px;background:#17384f;border-radius:8px;padding:12px}" \
    "#t{font-size:56px;color:#56ddc0}</style>"
#define CARDS "<div class=card style='left:20px;top:80px'>Cabin<br><span id=t>20.0</span> C</div>" \
    "<div class=card style='left:280px;top:80px'>Outside<br><span>11.5</span> C</div>" \
    "<div class=card style='left:540px;top:80px'>Humidity<br><span>40</span> %</div>" \
    "<div class=card style='left:20px;top:260px'>Pressure<br><span>1013</span> hPa</div>"
#define TICK "<script>let n=0;const t=document.getElementById('t');" \
    "setInterval(()=>{n=(n+1)%100;t.textContent='2'+(n%10)+'.'+(n%7)},100)</script>"
#define GAUGE_EVERY(ms) "<canvas id=c width=200 height=120 style='position:absolute;left:540px;top:260px'>" \
    "</canvas><script>const g=document.getElementById('c').getContext('2d');let a=0;" \
    "setInterval(()=>{a+=0.1;g.fillStyle='#17384f';g.fillRect(0,0,200,120);" \
    "g.strokeStyle='#56ddc0';g.lineWidth=4;g.beginPath();g.moveTo(100,110);" \
    "g.lineTo(100+90*Math.cos(a),110-90*Math.abs(Math.sin(a)));g.stroke()}," #ms ")</script>"
#define GAUGE GAUGE_EVERY(130)
#define TALL "<div style='height:2400px;background:linear-gradient(#10283c,#402810)'></div>"

static const char reading_page[] = PAGE_HEAD "<header>PLANT ROOM</header>" CARDS TICK;

static bool act_scroll(TilefinchView *v, unsigned i, TilefinchFrame *out)
{
    (void)out;
    if (i == 60) tilefinch_view_scroll(v, 10);
    if (i == 90) tilefinch_view_scroll(v, 200);
    if (i == 120) tilefinch_view_scroll(v, 100000);
    if (i == 150) tilefinch_view_scroll(v, -100000);
    return false;
}
static bool act_scroll_once(TilefinchView *v, unsigned i, TilefinchFrame *out)
{
    (void)out;
    if (i == 30) tilefinch_view_scroll(v, 300);
    return false;
}
static bool act_inner_header(TilefinchView *v, unsigned i, TilefinchFrame *out)
{
    (void)out;
    if (i >= 20 && i % 12 == 0) {
        tilefinch_view_pointer(v, TILEFINCH_POINTER_MOVE, 350, 80);
        tilefinch_view_scroll(v, (i / 12) % 3 == 2 ? -120 : 60);
    }
    return false;
}
static bool act_inner_input(TilefinchView *v, unsigned i, TilefinchFrame *out)
{
    (void)out;
    if (i == 70) tilefinch_view_pointer(v, TILEFINCH_POINTER_MOVE, 600, 320);
    if (i == 75 || i == 95) tilefinch_view_scroll(v, 40);
    return false;
}
static bool act_focus(TilefinchView *v, unsigned i, TilefinchFrame *out)
{
    (void)out;
    if (i >= 40 && i % 15 == 0 && i < 100) tilefinch_view_focus(v, true);
    if (i >= 100 && i % 15 == 0 && i < 160) tilefinch_view_key(v, TILEFINCH_KEY_TAB, i % 30 == 0);
    if (i == 170) tilefinch_view_focus(v, false);
    if (i == 180) tilefinch_view_insert_text(v, "abc", 3);
    return false;
}
static bool act_find(TilefinchView *v, unsigned i, TilefinchFrame *out)
{
    (void)out;
    TilefinchFindResult r;
    if (i == 50) tilefinch_view_find(v, "Pump", 0, &r);
    if (i == 80 || i == 110) tilefinch_view_find(v, NULL, 1, &r);
    if (i == 140) tilefinch_view_find(v, "", 0, &r);
    return false;
}
static bool act_resize(TilefinchView *v, unsigned i, TilefinchFrame *out)
{
    (void)out;
    if (i == 60) tilefinch_view_resize(v, 640, 400);
    if (i == 110) tilefinch_view_resize(v, 1024, 600);
    return false;
}
static const char second_page[] = PAGE_HEAD "<h1>Second page</h1>" CARDS TICK;
static bool act_navigate(TilefinchView *v, unsigned i, TilefinchFrame *out)
{
    (void)out;
    if (i == 60) tilefinch_view_load_html(v, "https://panel.test/two", second_page, strlen(second_page));
    if (i == 120) tilefinch_view_history(v, false);
    if (i == 170) tilefinch_view_history(v, true);
    return false;
}
static bool act_hover(TilefinchView *v, unsigned i, TilefinchFrame *out)
{
    (void)out;
    if (i == 50) tilefinch_view_pointer(v, TILEFINCH_POINTER_MOVE, 100, 120);
    if (i == 90) tilefinch_view_pointer(v, TILEFINCH_POINTER_MOVE, 700, 450);
    if (i == 120) tilefinch_view_pointer(v, TILEFINCH_POINTER_DOWN, 100, 120);
    if (i == 122) tilefinch_view_pointer(v, TILEFINCH_POINTER_UP, 100, 120);
    return false;
}
static bool act_zoom(TilefinchView *v, unsigned i, TilefinchFrame *out)
{
    (void)out;
    if (i == 60) tilefinch_view_zoom(v, 125);
    if (i == 120) tilefinch_view_zoom(v, 90);
    return false;
}

static bool act_selection(TilefinchView *v, unsigned i, TilefinchFrame *out)
{
    if (i == 60) tilefinch_view_selection_begin(v, 60, 412);
    if (i == 70) tilefinch_view_selection_move(v, TILEFINCH_NEXT_WORD);
    if (i == 80) tilefinch_view_selection_move(v, TILEFINCH_NEXT_LINE);
    if (i == 60 || i == 70 || i == 80)
        return tilefinch_view_selection(v, out) != NULL && out->pixels != NULL;
    if (i == 100) tilefinch_view_selection_end(v);
    return false;
}

/* Canvases drawn every 16 ms beside or under text that changes, in bursts
   of 42 script steps (one at load, one per click), so that a burst ends in
   a settled frame. STEP is the body of one step and START runs when a
   burst starts: k counts steps. A tick, text(v), changes the text t to v
   and the tick number, colours the block b beside it with pal[tick % 6]
   and puts "t<tick>" in the title. draw() fills the canvas with
   pal[(tick + 3) % 6], the colour of the latest tick, and moves a square
   across its middle. ticker() ticks every 96 ms in turns of its own, six
   times, ending before the burst's last draw. */
#define CANVAS_BURST(canvas, step, start) PALETTE canvas "<script>" PALETTE_JS \
    "const c=document.getElementById('c'),g=c.getContext('2d'),t=document.getElementById('t');" \
    "let k=0,left=0,tick=0,ticks=0;" \
    "function draw(){g.fillStyle=pal[(tick+3)%6];g.fillRect(0,0,c.width,c.height);" \
    "g.fillStyle='#17384f';g.fillRect((k*7)%(c.width-20),c.height/2-10,20,20)}" \
    "function text(v){tick++;t.textContent=v+tick;swatch(tick%6);document.title='t'+tick}" \
    "function ticker(){text('');if(--ticks)setTimeout(ticker,96)}" \
    "function step(){k++;" step "if(--left)setTimeout(step,16)}" \
    "function burst(){if(!left){left=42;" start "step()}}addEventListener('click',burst);burst()</script>"
#define BLOCK(x, y) "<b id=b style='position:absolute;left:" #x "px;top:" #y "px;" \
    "width:30px;height:30px'><i class=p0></i></b>"
/* The canvas is the last thing painted, so a frame that changes only the
   canvas can take the engine's canvas fast path. */
#define SMALL_CANVAS BLOCK(200, 180) "<canvas id=c width=200 height=120 " \
    "style='position:absolute;left:540px;top:260px'></canvas>"
/* Text beside the canvas, in turns that do not draw it: often in the same
   step as a draw. */
static const char canvas_beside_page[] = PAGE_HEAD CARDS
    CANVAS_BURST(SMALL_CANVAS, "draw();", "ticks=6;setTimeout(ticker,96);");
/* Text beside the canvas, changed in the same turn as a draw. */
static const char canvas_same_turn_page[] = PAGE_HEAD CARDS
    CANVAS_BURST(SMALL_CANVAS, "if(k%6==0)text('');draw();", "");
/* A game: a whole-view canvas under a HUD and a panel, the HUD changed in the
   same turn as a draw. */
static const char canvas_hud_page[] = PAGE_HEAD
    CANVAS_BURST("<canvas id=c width=800 height=480 style='position:absolute;left:0;top:0'></canvas>"
        "<div id=t style='position:absolute;left:20px;top:20px;font-size:40px'>0</div>" BLOCK(260, 20)
        "<div style='position:absolute;left:200px;top:380px;width:400px;height:60px;"
        "background:rgba(0,0,0,.5)'>Shields 80 | Ammo 120</div>",
        "if(k%6==0)text('Wave ');draw();", "");

/* The latest tick a canvas page put in its title, or -1 before the first. */
static int canvas_tick(TilefinchView *v)
{
    char title[64] = "";
    unsigned tick;
    return tilefinch_view_title(v, title, sizeof title) && sscanf(title, "t%u", &tick) == 1 ? (int)tick : -1;
}

/* A frame of a canvas page shows the block of the latest tick and, away
   from the moving square, the canvas colour of that tick. The title is read
   after the step that made the frame. On the "beside" page a tick and a
   draw are separate turns: until the first draw after a tick (lag), the
   canvas can still show the tick before. */
static int expect_canvas(const char *name, TilefinchView *v, const TilefinchFrame *f, const uint16_t *copy,
                         bool settled, TilefinchRect canvas, int block_x, int block_y, bool lag)
{
    int tick = canvas_tick(v);
    if (tick < 0 && !settled) return 0; /* No tick yet. */
    if (tick < 0) {
        fprintf(stderr, "%s: no tick in the title\n", name);
        return 1;
    }
    char what[128];
    snprintf(what, sizeof what, "%s canvas, tick %d", name, tick);
    const int x[2] = {canvas.x + 2, canvas.x + canvas.width - 3};
    const int y[2] = {canvas.y + 2, canvas.y + canvas.height - 3};
    for (int i = 0; i < 2; ++i) {
        uint16_t want = palette[(tick + 3) % 6], before = palette[(tick + 2) % 6];
        if (lag && !settled && f->pixels[(size_t)y[i] * f->stride_pixels + x[i]] == before) want = before;
        if (expect_pixel(what, f, copy, x[i], y[i], want)) return 1;
    }
    snprintf(what, sizeof what, "%s text block, tick %d", name, tick);
    return expect_pixel(what, f, copy, block_x + 15, block_y + 15, palette[tick % 6]);
}
static int expect_beside(const char *name, TilefinchView *v, const TilefinchFrame *f, const uint16_t *copy,
                         bool settled)
{
    return expect_canvas(name, v, f, copy, settled, (TilefinchRect){540, 260, 200, 120}, 200, 180, true);
}
static int expect_same_turn(const char *name, TilefinchView *v, const TilefinchFrame *f, const uint16_t *copy,
                            bool settled)
{
    return expect_canvas(name, v, f, copy, settled, (TilefinchRect){540, 260, 200, 120}, 200, 180, false);
}
static int expect_hud(const char *name, TilefinchView *v, const TilefinchFrame *f, const uint16_t *copy,
                      bool settled)
{
    return expect_canvas(name, v, f, copy, settled, (TilefinchRect){0, 0, 800, 480}, 260, 20, false);
}
static bool act_burst(TilefinchView *v, unsigned i, TilefinchFrame *out)
{
    (void)out;
    if (i == 60 || i == 120) {
        tilefinch_view_pointer(v, TILEFINCH_POINTER_DOWN, 400, 150);
        tilefinch_view_pointer(v, TILEFINCH_POINTER_UP, 400, 150);
    }
    return false;
}

/* T8: an unchanged fixed header is not reported. The changing reading
   lies below the first row of 128-pixel cells, which the header covers,
   and changes through an inline style: the engine keeps its cached fixed
   layer across style and attribute changes, and rebuilds it after other
   changes (a rebuilt layer is reported again). */
static const char header_page[] = PAGE_HEAD
    "<header style='position:fixed;top:0;left:0;right:0;height:40px;background:#00f'>"
    "PLANT ROOM</header>"
    "<div class=card style='left:20px;top:180px'>Level<div style='position:absolute;left:12px;top:60px;"
    "width:220px;height:20px;background:#000'><div id=g style='height:20px;width:10px;"
    "background:#0f0'></div></div></div>"
    "<div class=card style='left:280px;top:180px'>Outside<br><span>11.5</span> C</div>" TALL
    "<script>let w=0,n=0;const g=document.getElementById('g');"
    "const tick=setInterval(()=>{w=(w+17)%200;g.style.width=(10+w)+'px';"
    "if(++n==12)clearInterval(tick)},100)</script>";
/* The gauge's track is at 32, 240 in the page, 220 by 20, black; after the
   page's 12 ticks the gauge is green from its left edge. */
enum { HEADER_TICKS = 12, GAUGE_X = 32, GAUGE_Y = 250, GAUGE_WIDTH = 10 + (17 * HEADER_TICKS) % 200 };

/* A settled header page at the top: a blue header over the last tick. */
static int expect_header(const char *name, TilefinchView *v, const TilefinchFrame *f, const uint16_t *copy,
                         bool settled)
{
    (void)v;
    (void)settled;
    return expect_pixel(name, f, copy, 790, 20, BLUE) ||
        expect_pixel(name, f, copy, GAUGE_X, GAUGE_Y, GREEN) ||
        expect_pixel(name, f, copy, GAUGE_X + GAUGE_WIDTH - 1, GAUGE_Y, GREEN) ||
        expect_pixel(name, f, copy, GAUGE_X + GAUGE_WIDTH, GAUGE_Y, BLACK) ||
        expect_pixel(name, f, copy, GAUGE_X + 219, GAUGE_Y, BLACK);
}

static const Scenario scenarios[] = {
    {"reading", reading_page, WIDTH, HEIGHT, 160, NULL, 0},
    {"fixed", PAGE_HEAD "<header style='position:fixed;top:0;left:0;right:0;height:40px;background:#23475e'>"
        "PLANT ROOM</header>" CARDS "<footer style='position:fixed;bottom:0;left:0;right:0;"
        "height:30px;background:#23475e'>footer</footer>" TALL TICK, WIDTH, HEIGHT, 180, act_scroll, 0},
    {"sticky", PAGE_HEAD "<header style='position:sticky;top:0;height:40px;background:#23475e'>"
        "PLANT ROOM</header>" CARDS TALL TICK, WIDTH, HEIGHT, 180, act_scroll, 0},
    {"inner", PAGE_HEAD CARDS "<div id=l style='position:absolute;left:540px;top:260px;width:220px;"
        "height:140px;overflow:auto'><p>one<p>two<p>three<p>four<p>five<p>six<p>seven<p>eight<p>nine"
        "<p>ten</div>" TICK "<script>setTimeout(()=>{document.getElementById('l').scrollTop=30},1000);"
        "setTimeout(()=>{document.getElementById('l').scrollTop=90},1600)</script>",
        WIDTH, HEIGHT, 160, act_inner_input, 0},
    {"canvas", PAGE_HEAD CARDS GAUGE, WIDTH, HEIGHT, 160, NULL, 0},
    {"mixed", PAGE_HEAD CARDS GAUGE TICK, WIDTH, HEIGHT, 160, NULL, 0},
    {"focus", PAGE_HEAD CARDS "<a href='#a' style='position:absolute;left:300px;top:420px'>Link</a>"
        "<button style='position:absolute;left:560px;top:300px;font-size:20px'>Reset</button>"
        "<button style='position:absolute;left:660px;top:300px;outline:3px dashed #f80;outline-offset:4px'>"
        "Stop</button><input style='position:absolute;left:300px;top:300px;width:200px'>" TICK,
        WIDTH, HEIGHT, 200, act_focus, 0},
    {"find", PAGE_HEAD CARDS "<div class=card style='left:280px;top:260px'>Pump<br>Pump on</div>"
        "<p style='margin-top:420px'>Pump pump PUMP</p>" TICK, WIDTH, HEIGHT, 160, act_find, 0},
    {"script-scroll", PAGE_HEAD CARDS TALL TICK "<script>let k=0;setInterval(()=>{k++;"
        "window.scrollTo(0,(k%5)*37)},400)</script>", WIDTH, HEIGHT, 200, NULL, 0},
    {"resize", PAGE_HEAD CARDS TICK, WIDTH, HEIGHT, 160, act_resize, 0},
    {"navigate", PAGE_HEAD CARDS TICK, WIDTH, HEIGHT, 220, act_navigate, 0},
    {"image", PAGE_HEAD CARDS "<img id=i width=120 height=90 style='position:absolute;left:300px;top:300px'>"
        "<script>setTimeout(()=>{document.getElementById('i').src=\"data:image/svg+xml,"
        "<svg xmlns='http://www.w3.org/2000/svg' width='120' height='90'><rect width='120' height='90' "
        "fill='%23c33'/><circle cx='60' cy='45' r='30' fill='%23ff0'/></svg>\"},600)</script>" TICK,
        WIDTH, HEIGHT, 160, NULL, 0},
    {"transition", PAGE_HEAD "<style>#b{transition:background-color 300ms linear;background:#234}"
        ".hot{background:#c40 !important}.card:hover{background:#355}</style>" CARDS
        "<div id=b class=card style='left:280px;top:260px'>Alarm</div>"
        "<script>let on=false;setInterval(()=>{on=!on;document.getElementById('b').className="
        "on?'card hot':'card'},700)</script>", WIDTH, HEIGHT, 200, act_hover, 0},
    {"zoom", PAGE_HEAD CARDS TICK, WIDTH, HEIGHT, 160, act_zoom, 0},
    {"fixed-clock", PAGE_HEAD CARDS "<div id=k style='position:fixed;left:300px;top:300px;font-size:40px'>"
        "00:00</div><div style='position:fixed;left:560px;top:20px;width:200px;height:60px;"
        "background:rgba(255,255,255,.3)'>glass</div>" TALL TICK
        "<script>let q=0;setInterval(()=>{q++;document.getElementById('k').textContent="
        "String(q%60).padStart(2,'0')+':'+String((q*7)%60).padStart(2,'0')},150)</script>",
        WIDTH, HEIGHT, 180, act_scroll, 0},
    {"indicator", PAGE_HEAD CARDS "<div id=x style='height:3000px'></div>" TICK
        "<script>let big=true;setInterval(()=>{big=!big;document.getElementById('x').style.height="
        "big?'3000px':'1600px'},300)</script>", WIDTH, HEIGHT, 200, act_scroll_once, 0},
    {"late", PAGE_HEAD CARDS "<div id=l style='position:absolute;left:540px;top:260px;width:220px;"
        "height:140px;overflow:auto;background:#204060'><p>one<p>two<p>three<p>four<p>five<p>six<p>seven"
        "<p>eight</div><div id=b style='position:absolute;left:560px;top:290px;z-index:2;font-size:22px'>"
        "A0</div>" TICK "<script>let z=0;setInterval(()=>{z++;document.getElementById('b').textContent="
        "'Alarm '+(z%13)+(z%2?' high':'')},170)</script>", WIDTH, HEIGHT, 160, act_inner_input, 0},
    {"inner-move", PAGE_HEAD CARDS "<div id=h style='position:absolute;left:100px;top:300px;width:500px;"
        "height:60px;overflow:auto'><div style='width:1500px;font-size:30px'><span style='margin-left:400px'>"
        "Moving</span></div></div>" TICK "<script>let s=0;setInterval(()=>{s=!s;"
        "document.getElementById('h').scrollLeft=s?300:0},230)</script>", WIDTH, HEIGHT, 160, NULL, 0},
    {"inner-sticky", PAGE_HEAD CARDS "<div id=l style='position:absolute;left:300px;top:260px;width:300px;"
        "height:150px;overflow:auto'><div id=k style='position:sticky;top:0;font-size:24px'>0</div>"
        "<p>one<p>two<p>three<p>four<p>five<p>six<p>seven<p>eight</div>" TICK
        "<script>let q=0;setTimeout(()=>{document.getElementById('l').scrollTop=80},300);"
        "setInterval(()=>{q++;document.getElementById('k').textContent=q%2?'Head '+q:'H'},170)</script>",
        WIDTH, HEIGHT, 160, NULL, 0},
    {"fixed-sticky", PAGE_HEAD "<section style='position:sticky;top:0;height:900px'>"
        "<div id=k style='position:fixed;left:300px;top:300px;font-size:40px'>00:00</div></section>"
        CARDS TALL TICK "<script>let q=0;setInterval(()=>{q++;document.getElementById('k').textContent="
        "String(q%60).padStart(2,'0')+':'+String((q*7)%60).padStart(2,'0')},150)</script>",
        WIDTH, HEIGHT, 180, act_scroll, 0},
    {"fixed-header", header_page, WIDTH, HEIGHT, 160, act_scroll, 0, expect_header},
    {"inner-under-header", PAGE_HEAD "<header style='position:fixed;top:0;left:0;right:0;height:40px;"
        "background:#23475e'>PLANT ROOM</header><div id=h style='position:absolute;left:0;top:50px;"
        "width:700px;height:60px;overflow:auto;font-size:30px;line-height:60px'>"
        "<div style='padding-left:40px'>Left</div><div style='padding-left:520px'>Right</div>"
        "<div style='padding-left:300px'>Middle</div></div>" TALL, WIDTH, HEIGHT, 160, act_inner_header, 0},
    {"fixed-glass", PAGE_HEAD "<div style='position:absolute;left:20px;top:10px;font-size:40px' id=t>20.0</div>"
        CARDS "<header style='position:fixed;top:0;left:0;right:0;height:60px;"
        "background:rgba(255,255,255,.35)'>glass</header>" TALL TICK, WIDTH, HEIGHT, 160, NULL, 0},
    {"backdrop", PAGE_HEAD "<div style='position:absolute;left:20px;top:10px;font-size:40px' id=t>20.0</div>"
        CARDS "<header style='position:fixed;top:0;left:0;right:0;height:60px;backdrop-filter:blur(4px);"
        "background:rgba(0,0,0,.2)'>blur</header>" TALL TICK, WIDTH, HEIGHT, 160, NULL, 0},
    {"selection", PAGE_HEAD CARDS "<p style='margin:400px 40px 0'>Supply water temperature holds steady while "
        "the return line cools.<br>Second line of words to extend into.</p>" TALL TICK,
        WIDTH, HEIGHT, 160, act_selection, 0},
    {"large", PAGE_HEAD CARDS TALL TICK "<script>setInterval(()=>{document.body.style.background="
        "'#'+(Math.random()*0xffffff|0).toString(16).padStart(6,'0')},900)</script>",
        1920, 1080, 120, act_scroll, 16u << 20},
    {"canvas-beside", canvas_beside_page, WIDTH, HEIGHT, 180, act_burst, 0, expect_beside, true},
    {"canvas-same-turn", canvas_same_turn_page, WIDTH, HEIGHT, 180, act_burst, 0, expect_same_turn, true},
    {"canvas-hud", canvas_hud_page, WIDTH, HEIGHT, 180, act_burst, 0, expect_hud, true},
};

/* T5: many separate small changes, taken with small capacities. */
static const char grid_page[] = PAGE_HEAD
    "<style>i{position:absolute;width:40px;height:24px;font:16px sans-serif;font-style:normal}</style>"
    "<div id=g></div><script>const g=document.getElementById('g');const cells=[];"
    "for(let r=0;r<4;r++)for(let c=0;c<6;c++){const e=document.createElement('i');"
    "e.style.left=(20+c*130)+'px';e.style.top=(30+r*115)+'px';e.textContent='0';"
    "g.appendChild(e);cells.push(e)}let k=0;"
    "setInterval(()=>{k++;for(const e of cells)e.textContent=String(k%10)},100)</script>";

static int test_grid(void)
{
    static const unsigned capacities[] = {1, 2, 4, 16};
    for (size_t c = 0; c < sizeof capacities / sizeof *capacities; ++c) {
        TilefinchView *v = open_view(grid_page, WIDTH, HEIGHT);
        CHECK(v);
        Exact e = {.v = v, .capacity = capacities[c]};
        unsigned merged = 0, separate = 0;
        for (unsigned i = 0; i < 200; ++i) {
            TilefinchStep s = tilefinch_view_step(v, 16);
            if (s.paint != TILEFINCH_PAINT_READY) continue;
            /* The number of separate changes, from an uncapped view of the
               same frame: count the changed 128-pixel cells. */
            unsigned changed_cells = 0;
            if (e.shadow) {
                for (int cy = 0; cy < HEIGHT; cy += 128)
                    for (int cx = 0; cx < WIDTH; cx += 128) {
                        bool differs = false;
                        for (int y = cy; y < cy + 128 && y < HEIGHT && !differs; ++y)
                            differs = memcmp(e.shadow + (size_t)y * WIDTH + cx,
                                             s.frame.pixels + (size_t)y * s.frame.stride_pixels + cx,
                                             (size_t)(cx + 128 <= WIDTH ? 128 : WIDTH - cx) * 2) != 0;
                        changed_cells += differs;
                    }
            }
            if (exact_take(&e, &s.frame)) return 1;
            if (e.last_full) continue;
            /* No counter touches a cell edge, so each changed cell is one
               rectangle: the list is merged exactly when they outnumber the
               capacity. */
            CHECK(e.last_merged == (changed_cells > capacities[c]));
            if (changed_cells > capacities[c]) ++merged;
            if (changed_cells > 1) ++separate;
        }
        CHECK(separate > 3);
        if (capacities[c] < 16) CHECK(merged > 0);
        free(e.shadow);
        CHECK(tilefinch_view_destroy(v));
    }
    return 0;
}

/* T6: a steady frame of the reading page reports little. */
static int test_useful(void)
{
    TilefinchView *v = open_view(reading_page, WIDTH, HEIGHT);
    CHECK(v);
    Exact e = {.v = v, .capacity = TILEFINCH_DAMAGE_RECT_LIMIT};
    unsigned steady = 0;
    for (unsigned i = 0; i < 200; ++i) {
        TilefinchStep s = tilefinch_view_step(v, 16);
        if (s.paint != TILEFINCH_PAINT_READY) continue;
        /* The cells the change touches, from the frame before the take. */
        unsigned long long cell_area = 0;
        if (e.shadow) {
            for (int cy = 0; cy < HEIGHT; cy += 128)
                for (int cx = 0; cx < WIDTH; cx += 128) {
                    int w = cx + 128 <= WIDTH ? 128 : WIDTH - cx;
                    int h = cy + 128 <= HEIGHT ? 128 : HEIGHT - cy;
                    bool differs = false;
                    for (int y = cy; y < cy + h && !differs; ++y)
                        differs = memcmp(e.shadow + (size_t)y * WIDTH + cx,
                                         s.frame.pixels + (size_t)y * s.frame.stride_pixels + cx,
                                         (size_t)w * 2) != 0;
                    if (differs) cell_area += (unsigned long long)w * h;
                }
        }
        unsigned long long area = e.area;
        if (exact_take(&e, &s.frame)) return 1;
        area = e.area - area;
        if (e.takes == 1) continue;
        CHECK(!e.last_full);
        CHECK(area < (unsigned long long)WIDTH * HEIGHT / 8);
        if (cell_area) CHECK(area < cell_area);
        ++steady;
    }
    CHECK(steady > 5);
    free(e.shadow);
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

/* T7: compare each settled incremental frame to a fresh full compose. */
static const char events_page[] = PAGE_HEAD CARDS
    "<button id=b style='position:absolute;left:300px;top:300px;font-size:20px'>Count 0</button>"
    "<a href='#x' style='position:absolute;left:300px;top:360px'>Link</a>"
    "<button id=s style='position:absolute;left:20px;top:230px;font-size:20px'>Small</button>"
    "<button id=u style='position:absolute;left:150px;top:230px;font-size:20px'>Tint</button>"
    "<input style='position:absolute;left:450px;top:300px;width:150px'>"
    "<div id=l style='position:absolute;left:540px;top:260px;width:220px;height:140px;overflow:auto'>"
    "<p>one<p>two<p>three<p>four<p>five<p>six<p>seven<p>eight</div>"
    "<div id=h style='position:absolute;left:20px;top:420px;width:400px;height:50px;overflow:auto'>"
    "<div style='width:1200px;font-size:24px'><span style='margin-left:300px'>Wide</span></div></div>"
    "<header style='position:fixed;top:0;left:0;right:0;height:36px;background:rgba(20,60,90,.8)'>"
    "<span id=c>0</span></header>" TALL
    "<script>let n=0;document.getElementById('b').onclick=()=>{n++;"
    "document.getElementById('b').textContent='Count '+n;document.getElementById('c').textContent=n;"
    "document.getElementById('h').scrollLeft=(n%3)*150;document.getElementById('t').textContent=n+'.5'};"
    "document.getElementById('s').onclick=()=>{n++;document.getElementById('t').textContent=n+'.1'};"
    "document.getElementById('u').onclick=()=>{n++;document.querySelector('header').style.background="
    "n%2?'rgba(90,20,20,.8)':'rgba(20,60,90,.8)'}"
    "</script>";

static int settle_pair(TilefinchView *v, TilefinchView *ref, const uint16_t **pv,
                       const uint16_t **pr, TilefinchFrame *fv, TilefinchFrame *fr)
{
    /* Settled: both views have a frame and eight steps in a row did no
       paint work and no loading (slow sanitizer builds need the wait). */
    unsigned quiet = 0;
    for (unsigned i = 0; i < 2000; ++i) {
        /* Forcing a full reference paint on every poll prevents idle.
           Advance both clocks equally, even for the final comparison. */
        bool compare = quiet == 8 && *pv && *pr;
        if (compare) CHECK(tilefinch_view_damage_all(ref));
        TilefinchStep a = tilefinch_view_step(v, 16);
        TilefinchStep b = tilefinch_view_step(ref, 16);
        CHECK(a.paint != TILEFINCH_PAINT_FAILED && b.paint != TILEFINCH_PAINT_FAILED);
        CHECK(a.navigation != TILEFINCH_NAV_FAILED && b.navigation != TILEFINCH_NAV_FAILED);
        if (a.paint == TILEFINCH_PAINT_READY) { *fv = a.frame; *pv = a.frame.pixels; }
        if (b.paint == TILEFINCH_PAINT_READY) { *fr = b.frame; *pr = b.frame.pixels; }
        bool idle = a.paint == TILEFINCH_PAINT_IDLE
            && a.navigation != TILEFINCH_NAV_LOADING && b.navigation != TILEFINCH_NAV_LOADING;
        if (compare && idle && b.paint == TILEFINCH_PAINT_READY) return 0;
        quiet = !compare && idle && b.paint == TILEFINCH_PAINT_IDLE && *pv && *pr
            ? quiet + 1 : 0;
    }
    fprintf(stderr, "display: views did not settle for a full reference paint\n");
    return 1;
}

static int same_frames(const TilefinchFrame *a, const TilefinchFrame *b, const char *after)
{
    CHECK(a->pixels && b->pixels && a->width == b->width && a->height == b->height);
    for (int y = 0; y < a->height; ++y)
        if (memcmp(a->pixels + (size_t)y * a->stride_pixels, b->pixels + (size_t)y * b->stride_pixels,
                   (size_t)a->width * 2)) {
            int x = 0;
            while (a->pixels[(size_t)y * a->stride_pixels + x] == b->pixels[(size_t)y * b->stride_pixels + x]) ++x;
            fprintf(stderr, "incremental frame differs at %d,%d after %s\n", x, y, after);
            return 1;
        }
    return 0;
}

static int test_incremental(void)
{
    /* Two views on one thread share a context. */
    TilefinchContext *context = tilefinch_context_create(96u << 20, NULL);
    CHECK(context);
    TilefinchView *both[2];
    for (int k = 0; k < 2; ++k) {
        TilefinchViewConfig cfg;
        tilefinch_view_config_init(&cfg);
        cfg.width = WIDTH;
        cfg.height = HEIGHT;
        cfg.sans_font_path = font;
        cfg.context = context;
        char error[200] = "";
        both[k] = tilefinch_view_create(&cfg, error, sizeof error);
        if (!both[k]) fprintf(stderr, "create: %s\n", error);
        CHECK(both[k]);
        CHECK(tilefinch_view_load_html(both[k], "https://panel.test/", events_page, strlen(events_page)));
    }
    TilefinchView *v = both[0], *ref = both[1];
    TilefinchFrame fv = {0}, fr = {0};
    const uint16_t *pv = NULL, *pr = NULL;
    Exact e = {.v = v, .capacity = TILEFINCH_DAMAGE_RECT_LIMIT};
    static const char *const names[] = {
        "load", "click", "click", "tab", "tab", "shift-tab", "text", "inner scroll", "click",
        "page scroll", "page scroll back", "small", "click", "small", "small", "tint", "small", "tint",
        "navigation", "back", "click", "small", "tint", "forward", "back", "small", "tint",
    };
    static const char second[] = PAGE_HEAD "<h1>Second</h1>" CARDS;
    for (size_t i = 0; i < sizeof names / sizeof *names; ++i) {
        for (int k = 0; k < 2; ++k) {
            TilefinchView *x = both[k];
            const char *n = names[i];
            if (!strcmp(n, "click")) {
                tilefinch_view_pointer(x, TILEFINCH_POINTER_DOWN, 320, 312);
                tilefinch_view_pointer(x, TILEFINCH_POINTER_UP, 320, 312);
            } else if (!strcmp(n, "small")) {
                tilefinch_view_pointer(x, TILEFINCH_POINTER_DOWN, 40, 242);
                tilefinch_view_pointer(x, TILEFINCH_POINTER_UP, 40, 242);
            } else if (!strcmp(n, "tint")) {
                tilefinch_view_pointer(x, TILEFINCH_POINTER_DOWN, 170, 242);
                tilefinch_view_pointer(x, TILEFINCH_POINTER_UP, 170, 242);
            } else if (!strcmp(n, "tab")) {
                tilefinch_view_key(x, TILEFINCH_KEY_TAB, false);
            } else if (!strcmp(n, "shift-tab")) {
                tilefinch_view_key(x, TILEFINCH_KEY_TAB, true);
            } else if (!strcmp(n, "text")) {
                tilefinch_view_pointer(x, TILEFINCH_POINTER_DOWN, 500, 312);
                tilefinch_view_pointer(x, TILEFINCH_POINTER_UP, 500, 312);
                tilefinch_view_insert_text(x, "warm", 4);
            } else if (!strcmp(n, "inner scroll")) {
                tilefinch_view_pointer(x, TILEFINCH_POINTER_MOVE, 600, 320);
                tilefinch_view_scroll(x, 40);
            } else if (!strcmp(n, "page scroll")) {
                tilefinch_view_pointer(x, TILEFINCH_POINTER_MOVE, 200, 200);
                tilefinch_view_scroll(x, 300);
            } else if (!strcmp(n, "page scroll back")) {
                tilefinch_view_scroll(x, -300);
            } else if (!strcmp(n, "navigation")) {
                CHECK(tilefinch_view_load_html(x, "https://panel.test/two", second, strlen(second)));
            } else if (!strcmp(n, "back") || !strcmp(n, "forward")) {
                /* These are local documents, not fetchable history entries. */
                bool forward = !strcmp(n, "forward");
                const char *html = forward ? second : events_page;
                const char *url = forward ? "https://panel.test/two" : "https://panel.test/";
                CHECK(tilefinch_view_history_html(x, forward, url, html, strlen(html)));
            }
        }
        CHECK(!settle_pair(v, ref, &pv, &pr, &fv, &fr));
        if (same_frames(&fv, &fr, names[i])) return 1;
        /* The incremental view's report stays exact as well. */
        if (exact_take(&e, &fv)) return 1;
    }
    CHECK(e.takes > 10);
    free(e.shadow);
    CHECK(tilefinch_view_destroy(v));
    CHECK(tilefinch_view_destroy(ref));
    CHECK(tilefinch_context_destroy(context));
    return 0;
}

/* T7 for canvases: each burst ends in a frame equal to a full compose. */
static int test_canvas_incremental(void)
{
    static const char *const pages[] = {canvas_beside_page, canvas_same_turn_page, canvas_hud_page};
    static const char *const names[] = {"canvas-beside", "canvas-same-turn", "canvas-hud"};
    static const Expect expect[] = {expect_beside, expect_same_turn, expect_hud};
    for (size_t p = 0; p < sizeof pages / sizeof *pages; ++p) {
        TilefinchContext *context = tilefinch_context_create(96u << 20, NULL);
        CHECK(context);
        TilefinchView *both[2];
        for (int k = 0; k < 2; ++k) {
            TilefinchViewConfig cfg;
            tilefinch_view_config_init(&cfg);
            cfg.width = WIDTH;
            cfg.height = HEIGHT;
            cfg.sans_font_path = font;
            cfg.context = context;
            both[k] = tilefinch_view_create(&cfg, NULL, 0);
            CHECK(both[k]);
            CHECK(tilefinch_view_load_html(both[k], "https://panel.test/", pages[p], strlen(pages[p])));
        }
        TilefinchFrame fv = {0}, fr = {0};
        const uint16_t *pv = NULL, *pr = NULL;
        Exact e = {.v = both[0], .capacity = TILEFINCH_DAMAGE_RECT_LIMIT};
        for (unsigned burst = 0; burst < 4; ++burst) {
            for (int k = 0; burst && k < 2; ++k) {
                tilefinch_view_pointer(both[k], TILEFINCH_POINTER_DOWN, 400, 150);
                tilefinch_view_pointer(both[k], TILEFINCH_POINTER_UP, 400, 150);
            }
            CHECK(!settle_pair(both[0], both[1], &pv, &pr, &fv, &fr));
            char after[64];
            snprintf(after, sizeof after, "%s burst %u", names[p], burst);
            if (same_frames(&fv, &fr, after)) return 1;
            if (exact_take(&e, &fv)) return 1;
            /* Equal frames could both be stale: each shows the last colours. */
            if (expect[p](after, both[0], &fv, e.shadow, true) || expect[p](after, both[1], &fr, NULL, true))
                return 1;
        }
        free(e.shadow);
        CHECK(tilefinch_view_destroy(both[0]));
        CHECK(tilefinch_view_destroy(both[1]));
        CHECK(tilefinch_context_destroy(context));
    }
    return 0;
}

/* T8: see header_page. */
static int test_fixed_layer(void)
{
    TilefinchView *v = open_view(header_page, WIDTH, HEIGHT);
    CHECK(v);
    Exact e = {.v = v, .capacity = TILEFINCH_DAMAGE_RECT_LIMIT};
    unsigned steady = 0;
    TilefinchFrame last = {0};
    for (unsigned i = 0; i < 200; ++i) {
        TilefinchStep s = tilefinch_view_step(v, 16);
        if (s.paint != TILEFINCH_PAINT_READY) continue;
        last = s.frame;
        TilefinchRect rects[TILEFINCH_DAMAGE_RECT_LIMIT];
        TilefinchDamage d = {sizeof d};
        CHECK(tilefinch_view_take_damage(v, &d, rects, TILEFINCH_DAMAGE_RECT_LIMIT));
        if (e.shadow == NULL) {
            /* The first frame is whole; keep a shadow from here on. */
            CHECK(d.full);
            e.width = s.frame.width;
            e.height = s.frame.height;
            e.shadow = malloc((size_t)e.width * e.height * 2);
            CHECK(e.shadow);
        } else {
            CHECK(!d.full);
            for (unsigned r = 0; r < d.count; ++r) CHECK(rects[r].y >= 40);
            steady += d.count != 0;
        }
        for (unsigned r = 0; r < d.count; ++r)
            for (int y = rects[r].y; y < rects[r].y + rects[r].height; ++y)
                memcpy(e.shadow + (size_t)y * e.width + rects[r].x,
                       s.frame.pixels + (size_t)y * s.frame.stride_pixels + rects[r].x,
                       (size_t)rects[r].width * 2);
        for (int y = 0; y < e.height; ++y)
            CHECK(!memcmp(e.shadow + (size_t)y * e.width, s.frame.pixels + (size_t)y * s.frame.stride_pixels,
                          (size_t)e.width * 2));
        CHECK(!expect_pixel("fixed-layer header", &s.frame, e.shadow, 790, 20, BLUE));
    }
    CHECK(steady > 5);
    /* The ticks stopped long before the last frame. */
    CHECK(last.pixels && !expect_header("fixed-layer", v, &last, e.shadow, true));
    free(e.shadow);
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

/* T9: a held frame does not change while scripts, input and a navigation
   go on; the paint waits for the release and nothing is lost. */
#define TITLE_TICK "<script>let n=0;const t=document.getElementById('t');setInterval(()=>{n++;" \
    "document.title=document.title.replace(/[0-9]+$/,'')+n;t.textContent=String(n%100)},100)</script>"
static const char hold_page[] = PAGE_HEAD "<title>t0</title>" CARDS
    "<button id=b style='position:absolute;left:300px;top:300px;font-size:20px'>Go</button>" TITLE_TICK;
static const char hold_next[] = PAGE_HEAD "<title>next0</title><h1>Next page</h1>" CARDS TITLE_TICK;

static unsigned long long frame_hash(const TilefinchFrame *f)
{
    unsigned long long h = 1469598103934665603ull;
    for (int y = 0; y < f->height; ++y)
        for (int x = 0; x < f->width; ++x) {
            h ^= f->pixels[(size_t)y * f->stride_pixels + x];
            h *= 1099511628211ull;
        }
    return h;
}

static int held_steps(TilefinchView *v, const TilefinchFrame *held, unsigned long long hash,
                      unsigned count, bool budgeted, unsigned *callbacks)
{
    unsigned pending = 0, early = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (!budgeted && i == 20) CHECK(tilefinch_view_key(v, TILEFINCH_KEY_TAB, false));
        if (!budgeted && i == 40) {
            tilefinch_view_pointer(v, TILEFINCH_POINTER_DOWN, 320, 312);
            tilefinch_view_pointer(v, TILEFINCH_POINTER_UP, 320, 312);
        }
        if (!budgeted && i == 60) CHECK(!tilefinch_view_resize(v, 640, 400));
        if (!budgeted && i == 70) {
            TilefinchFrame out;
            size_t missing = 0;
            CHECK(!tilefinch_view_compose_resident(v, &missing, &out));
            CHECK(tilefinch_view_paint(v, NULL, NULL, &out) != TILEFINCH_PAINT_READY);
        }
        if (!budgeted && i == 80)
            CHECK(tilefinch_view_load_html(v, "https://panel.test/next", hold_next, strlen(hold_next)));
        TilefinchStep s;
        if (budgeted) {
            TilefinchTurnOptions o = {sizeof o, 20000, NULL, NULL, 0};
            TilefinchTurnReport r = {sizeof r};
            s = tilefinch_view_step_budgeted(v, 16, &o, &r);
            *callbacks += r.callbacks;
        } else {
            s = tilefinch_view_step(v, 16);
        }
        CHECK(s.paint != TILEFINCH_PAINT_READY);
        if (s.paint == TILEFINCH_PAINT_PENDING) {
            ++pending;
            if (s.next_wakeup_ms <= 1) ++early;
            TilefinchFrameStatus st = {sizeof st};
            CHECK(tilefinch_view_frame_status(v, &st) && st.held && st.paint_waiting);
        }
        CHECK(held->pixels == s.frame.pixels || s.frame.pixels == NULL);
        CHECK(frame_hash(held) == hash);
    }
    /* A wake-up of 1 ms only when the 100 ms timer is due: one step in
       seven at 16 ms per step. */
    CHECK(pending > count / 2 && early * 5 < pending);
    return 0;
}

static int test_hold(void)
{
    TilefinchView *v = open_view(hold_page, WIDTH, HEIGHT);
    CHECK(v);
    /* No frame yet. */
    CHECK(!tilefinch_view_hold_frame(v));
    CHECK(!tilefinch_view_release_frame(v));
    TilefinchFrameStatus st = {sizeof st - 1};
    CHECK(!tilefinch_view_frame_status(v, &st));
    Exact e = {.v = v, .capacity = TILEFINCH_DAMAGE_RECT_LIMIT};
    TilefinchFrame f = {0};
    for (unsigned i = 0; i < 400 && !f.pixels; ++i) {
        TilefinchStep s = tilefinch_view_step(v, 16);
        if (s.paint == TILEFINCH_PAINT_READY) f = s.frame;
    }
    CHECK(f.pixels && !exact_take(&e, &f));
    for (unsigned round = 0; round < 2; ++round) {
        bool budgeted = round == 1;
        /* Hold right after a ready frame. */
        TilefinchStep s;
        CHECK(step_ready(v, &s));
        f = s.frame;
        CHECK(!exact_take(&e, &f));
        CHECK(tilefinch_view_hold_frame(v));
        CHECK(!tilefinch_view_hold_frame(v));
        st = (TilefinchFrameStatus){sizeof st};
        CHECK(tilefinch_view_frame_status(v, &st) && st.held && !st.damage_pending);
        char before[64] = "", after[64] = "";
        CHECK(tilefinch_view_title(v, before, sizeof before));
        unsigned long long hash = frame_hash(&f);
        unsigned callbacks = 0;
        CHECK(!held_steps(v, &f, hash, 200, budgeted, &callbacks));
        CHECK(tilefinch_view_title(v, after, sizeof after));
        CHECK(strcmp(before, after) != 0);
        if (budgeted) CHECK(callbacks > 10);
        else CHECK(!strncmp(after, "next", 4));
        /* Nothing was written. A committed navigation still reports the
           whole frame at the next take. */
        st = (TilefinchFrameStatus){sizeof st};
        CHECK(tilefinch_view_frame_status(v, &st) && st.held && st.damage_pending == !budgeted);
        CHECK(tilefinch_view_release_frame(v));
        CHECK(!tilefinch_view_release_frame(v));
        st = (TilefinchFrameStatus){sizeof st};
        CHECK(tilefinch_view_frame_status(v, &st) && !st.held && !st.paint_waiting);
        /* The next ready frame shows the newest content. */
        bool ready = false;
        for (unsigned i = 0; i < 60 && !ready; ++i) {
            TilefinchStep s = tilefinch_view_step(v, 16);
            if (s.paint != TILEFINCH_PAINT_READY) continue;
            ready = true;
            CHECK(frame_hash(&s.frame) != hash);
            CHECK(!exact_take(&e, &s.frame));
        }
        CHECK(ready);
    }
    free(e.shadow);
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

/* T9 with a canvas drawn every 16 ms: the held frame stays as it was
   while the title advances, and the next frame after the release is new.
   The canvas takes a palette colour per draw and the block beside the
   ticking text one per tick, as on the canvas burst pages; a click stops
   both after a last draw. */
static const char canvas_hold_page[] = PAGE_HEAD PALETTE "<title>t0</title>" CARDS SMALL_CANVAS
    "<script>" PALETTE_JS "const g=document.getElementById('c').getContext('2d'),"
    "t=document.getElementById('t');let k=0,n=0;"
    "function draw(){k++;g.fillStyle=pal[(n+3)%6];g.fillRect(0,0,200,120);"
    "g.fillStyle='#17384f';g.fillRect((k*7)%180,50,20,20)}"
    "const drawing=setInterval(draw,16),ticking=setInterval(()=>{n++;document.title='t'+n;"
    "t.textContent=String(n%100);swatch(n%6)},100);"
    "addEventListener('click',()=>{clearInterval(drawing);clearInterval(ticking);draw()})</script>";

static int test_canvas_hold(void)
{
    TilefinchView *v = open_view(canvas_hold_page, WIDTH, HEIGHT);
    CHECK(v);
    Exact e = {.v = v, .capacity = TILEFINCH_DAMAGE_RECT_LIMIT};
    TilefinchFrame f = {0};
    for (unsigned ready = 0, i = 0; i < 400 && ready < 10; ++i) {
        TilefinchStep s = tilefinch_view_step(v, 16);
        if (s.paint != TILEFINCH_PAINT_READY) continue;
        ++ready;
        f = s.frame;
        CHECK(!exact_take(&e, &f));
    }
    CHECK(f.pixels);
    CHECK(tilefinch_view_hold_frame(v));
    char before[64] = "", after[64] = "";
    CHECK(tilefinch_view_title(v, before, sizeof before));
    unsigned long long hash = frame_hash(&f);
    unsigned pending = 0;
    for (unsigned i = 0; i < 120; ++i) {
        if (i == 100) { /* Stop the page: the frame after the release is known. */
            CHECK(tilefinch_view_pointer(v, TILEFINCH_POINTER_DOWN, 400, 150));
            CHECK(tilefinch_view_pointer(v, TILEFINCH_POINTER_UP, 400, 150));
        }
        TilefinchStep s = tilefinch_view_step(v, 16);
        CHECK(s.paint != TILEFINCH_PAINT_READY);
        pending += s.paint == TILEFINCH_PAINT_PENDING;
        CHECK(f.pixels == s.frame.pixels || s.frame.pixels == NULL);
        CHECK(frame_hash(&f) == hash);
    }
    CHECK(pending > 60);
    CHECK(tilefinch_view_title(v, after, sizeof after));
    CHECK(strcmp(before, after) != 0);
    TilefinchFrameStatus st = {sizeof st};
    CHECK(tilefinch_view_frame_status(v, &st) && st.held && st.paint_waiting);
    CHECK(tilefinch_view_release_frame(v));
    bool ready = false;
    for (unsigned i = 0; i < 60 && !ready; ++i) {
        TilefinchStep s = tilefinch_view_step(v, 16);
        if (s.paint != TILEFINCH_PAINT_READY) continue;
        ready = true;
        CHECK(frame_hash(&s.frame) != hash);
        CHECK(!exact_take(&e, &s.frame));
        /* The paint that waited shows the page as it stopped. */
        CHECK(!expect_same_turn("canvas-hold", v, &s.frame, e.shadow, true));
    }
    CHECK(ready);
    free(e.shadow);
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

static int test_exact(void)
{
    Exact total = {0};
    for (size_t i = 0; i < sizeof scenarios / sizeof *scenarios; ++i) {
        Exact one = {0};
        CHECK(!run_exact(&scenarios[i], TILEFINCH_DAMAGE_RECT_LIMIT, false, &one));
        printf("exact %s: %u frames, %u takes, %u full, %llu pixels\n", scenarios[i].name,
               one.frames, one.takes, one.full, one.area);
        CHECK(!run_exact(&scenarios[i], TILEFINCH_DAMAGE_RECT_LIMIT, true, &total));
        CHECK(!run_exact(&scenarios[i], 1, i % 2 == 0, &total));
        total.frames += one.frames;
        total.takes += one.takes;
        total.full += one.full;
    }
    printf("exact: %u frames, %u takes, %u full\n", total.frames, total.takes, total.full);
    return 0;
}

/* Steps of a still page: none may return a READY frame. */
static bool quiet_steps(TilefinchView *v, unsigned steps)
{
    for (unsigned i = 0; i < steps; ++i)
        if (tilefinch_view_step(v, 16).paint == TILEFINCH_PAINT_READY) return false;
    return true;
}

/* The take after a frame that tilefinch_view_damage_all asked for: the
   whole frame, showing the corners page. */
static int whole_corners(TilefinchView *v, const TilefinchFrame *f)
{
    TilefinchDamage d = {sizeof d};
    TilefinchRect r;
    CHECK(tilefinch_view_take_damage(v, &d, &r, 1));
    CHECK(d.full && d.count == 1 && r.x == 0 && r.y == 0 && r.width == WIDTH && r.height == HEIGHT);
    CHECK(!expect_pixel("damage-all", f, NULL, 0, 0, RED));
    CHECK(!expect_pixel("damage-all", f, NULL, WIDTH - 1, 0, GREEN));
    CHECK(!expect_pixel("damage-all", f, NULL, WIDTH - 1, HEIGHT - 1, YELLOW));
    CHECK(!expect_pixel("damage-all", f, NULL, 0, HEIGHT - 1, BLUE));
    return 0;
}

/* tilefinch_view_damage_all on a page that does not change: a step paints
   once and the take reports the whole frame; two calls give one frame; a
   held frame paints after the release. */
static int test_damage_all(void)
{
    TilefinchView *v = open_view(corners, WIDTH, HEIGHT);
    CHECK(v);
    /* Before the first frame the call only marks it: the first frame is
       whole anyway, and no second frame follows. */
    CHECK(tilefinch_view_damage_all(v));
    TilefinchFrame f;
    CHECK(settle(v, &f, 400));
    CHECK(!whole_corners(v, &f));
    CHECK(quiet_steps(v, 60));
    for (unsigned calls = 1; calls <= 2; ++calls) {
        for (unsigned i = 0; i < calls; ++i) CHECK(tilefinch_view_damage_all(v));
        TilefinchStep s;
        CHECK(step_ready(v, &s));
        CHECK(!whole_corners(v, &s.frame));
        CHECK(quiet_steps(v, 60));
        TilefinchDamage d = {sizeof d};
        TilefinchRect r;
        CHECK(tilefinch_view_take_damage(v, &d, &r, 1) && d.count == 0);
    }
    /* During a hold nothing paints; the frame follows the release. */
    CHECK(tilefinch_view_hold_frame(v));
    CHECK(tilefinch_view_damage_all(v));
    TilefinchFrameStatus st = {sizeof st};
    CHECK(tilefinch_view_frame_status(v, &st) && st.held && st.paint_waiting && st.damage_pending);
    CHECK(quiet_steps(v, 60));
    CHECK(tilefinch_view_release_frame(v));
    TilefinchStep s;
    CHECK(step_ready(v, &s));
    CHECK(!whole_corners(v, &s.frame));
    CHECK(quiet_steps(v, 60));
    st = (TilefinchFrameStatus){sizeof st};
    CHECK(tilefinch_view_frame_status(v, &st) && !st.held && !st.paint_waiting && !st.damage_pending);
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    font = argv[1];
    const char *name = argv[2];
    if (!strcmp(name, "read")) return test_read();
    if (!strcmp(name, "refuse")) return test_refuse();
    if (!strcmp(name, "mixed")) return test_mixed();
    if (!strcmp(name, "contract")) return test_contract();
    if (!strcmp(name, "exact")) return test_exact();
    if (!strcmp(name, "grid")) return test_grid();
    if (!strcmp(name, "useful")) return test_useful();
    if (!strcmp(name, "incremental")) return test_incremental();
    if (!strcmp(name, "fixed-layer")) return test_fixed_layer();
    if (!strcmp(name, "hold")) return test_hold();
    if (!strcmp(name, "canvas-incremental")) return test_canvas_incremental();
    if (!strcmp(name, "canvas-hold")) return test_canvas_hold();
    if (!strcmp(name, "damage-all")) return test_damage_all();
    fprintf(stderr, "unknown case %s\n", name);
    return 2;
}

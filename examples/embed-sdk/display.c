/* A slow display: a 240 by 320 SPI panel mounted on its side, fed from an
   8-row scratch buffer. The page is 320 by 240; the panel turns it a quarter
   turn and takes big-endian RGB565. Each step sends one band, as a driver
   that reports completion later would. Replace panel_send with the driver.

   A transfer that fails is abandoned: the frame is released and the next
   take reports the whole frame, so the panel cannot keep stale pixels.

   The program checks that the panel equals the frame after every transfer,
   and prints how many bytes it sent. To exercise the recovery the bus is
   down for a while around the page's last change: the page is still after
   that, so only the repaint that tilefinch_view_damage_all asks for brings
   the panel up to date. */
#include <tilefinch/display.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 320, HEIGHT = 240, ROWS = 8, BYTES = 2 };

static const char html[] =
    "<!doctype html><meta name=viewport content='width=device-width, initial-scale=1'>"
    "<style>body{margin:0;background:#10283c;color:#eaf7ff;font:16px sans-serif}"
    "header{padding:8px 12px;color:#a9c9d7;border-bottom:1px solid #365368}"
    "p{margin:12px}#t{font-size:48px;color:#56ddc0}</style>"
    "<header>CABIN</header><p><span id=t>20.0</span> C</p><p>Outside 11.5 C</p>"
    "<script>let n=0;const t=document.getElementById('t'),"
    "tick=setInterval(()=>{n++;t.textContent=(20+n/10).toFixed(1);if(n==50)clearInterval(tick)},100)"
    "</script>";

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "display:%d %s\n", __LINE__, #x); return 1; } } while (0)

/* The simulated panel: its memory, and the bytes sent over the bus. */
static uint8_t panel[HEIGHT * WIDTH * BYTES];
static unsigned long long sent;
static bool bus_down; /* For the self-check: every send fails. */

/* Send one window. False when the bus or the panel reports an error. */
static bool panel_send(TilefinchRect window, const uint8_t *bytes, size_t pitch)
{
    if (bus_down) return false;
    /* Panel width is HEIGHT: a quarter turn. */
    for (int r = 0; r < window.height; ++r)
        memcpy(panel + ((size_t)(window.y + r) * HEIGHT + (size_t)window.x) * BYTES,
               bytes + (size_t)r * pitch, (size_t)window.width * BYTES);
    sent += (unsigned long long)window.width * window.height * BYTES;
    return true;
}

/* One transfer: the panel rectangles of one take, sent a band at a time. */
typedef struct {
    TilefinchFrame frame;
    TilefinchRect rects[TILEFINCH_DAMAGE_RECT_LIMIT];
    unsigned count, next;
    int row;
} Transfer;

static const TilefinchDisplayLayout layout = {
    sizeof(TilefinchDisplayLayout), TILEFINCH_DISPLAY_RGB565_BE, TILEFINCH_ROTATE_90};

typedef enum { BAND_SENT, TRANSFER_DONE, TRANSFER_FAILED } Band;

/* Send the next band of a transfer that has bands left. */
static Band send_band(Transfer *t)
{
    static uint8_t scratch[ROWS * HEIGHT * BYTES];
    TilefinchRect r = t->rects[t->next];
    size_t pitch = (size_t)r.width * BYTES;
    int rows = (int)(sizeof scratch / pitch);
    TilefinchRect band = {r.x, r.y + t->row, r.width,
                          r.height - t->row < rows ? r.height - t->row : rows};
    if (!tilefinch_display_read(&t->frame, &layout, band, scratch, pitch, sizeof scratch) ||
        !panel_send(band, scratch, pitch))
        return TRANSFER_FAILED;
    t->row += band.height;
    if (t->row == r.height) { t->row = 0; ++t->next; }
    return t->next < t->count ? BAND_SENT : TRANSFER_DONE;
}

/* After a failed band the panel is partly stale. End the hold and ask for a
   frame whose take reports the whole frame. A host whose bus stays down
   waits before calling this again; this check retries at once. */
static bool abandon(TilefinchView *view, bool held)
{
    return (!held || tilefinch_view_release_frame(view)) && tilefinch_view_damage_all(view);
}

/* For this check only: a real host never reads the whole panel. */
static bool panel_matches(const TilefinchFrame *frame)
{
    static uint8_t whole[HEIGHT * WIDTH * BYTES];
    TilefinchRect all;
    return tilefinch_display_map(frame, &layout, (TilefinchRect){0, 0, WIDTH, HEIGHT}, &all)
        && tilefinch_display_read(frame, &layout, all, whole, (size_t)all.width * BYTES, sizeof whole)
        && memcmp(whole, panel, sizeof whole) == 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s font.ttf\n", argv[0]); return 2; }
    CHECK(TILEFINCH_COMPATIBLE(TILEFINCH_FEATURE_DISPLAY));
    TilefinchViewConfig config;
    tilefinch_view_config_init(&config);
    config.width = WIDTH;
    config.height = HEIGHT;
    config.sans_font_path = argv[1];
    TilefinchView *view = tilefinch_view_create(&config, NULL, 0);
    CHECK(view);
    CHECK(tilefinch_view_load_html(view, "https://panel.invalid/", html, sizeof html - 1));
    Transfer t = {0};
    bool busy = false, failed = false;
    unsigned whole_frames = 0, steady_frames = 0, failures = 0, recoveries = 0;
    unsigned long long steady_bytes = 0, before = 0;
    bool steady = false;
    for (unsigned i = 0; i < 600; ++i) {
        bus_down = i >= 280 && i < 400; /* The page's last change is at about step 320. */
        TilefinchStep step = tilefinch_view_step(view, 16);
        CHECK(step.paint != TILEFINCH_PAINT_FAILED);
        Band band;
        if (step.paint == TILEFINCH_PAINT_READY && !busy) {
            TilefinchDamage damage = {sizeof damage};
            TilefinchRect changed[TILEFINCH_DAMAGE_RECT_LIMIT];
            CHECK(tilefinch_view_take_damage(view, &damage, changed, TILEFINCH_DAMAGE_RECT_LIMIT));
            t = (Transfer){.frame = step.frame};
            for (unsigned r = 0; r < damage.count; ++r)
                if (tilefinch_display_map(&step.frame, &layout, changed[r], &t.rects[t.count]))
                    ++t.count;
            if (!t.count) continue;
            if (failed) { CHECK(damage.full); ++recoveries; failed = false; }
            if (damage.full) ++whole_frames;
            else ++steady_frames;
            steady = !damage.full;
            before = sent;
            /* Keep the frame still until its last band is out. Without a
               hold, send the whole transfer before the next step. */
            busy = tilefinch_view_hold_frame(view);
            do band = send_band(&t); while (!busy && band == BAND_SENT);
        } else if (busy) {
            band = send_band(&t);
        } else {
            continue;
        }
        if (band == BAND_SENT) continue;
        if (band == TRANSFER_FAILED) {
            CHECK(abandon(view, busy));
            ++failures;
            failed = true;
        } else {
            CHECK(panel_matches(&t.frame));
            if (steady) steady_bytes += sent - before;
            if (busy) CHECK(tilefinch_view_release_frame(view));
        }
        busy = false;
    }
    /* Finish the transfer in flight: the panel ends equal to the frame. */
    if (busy) {
        Band band;
        do band = send_band(&t); while (band == BAND_SENT);
        CHECK(band == TRANSFER_DONE && panel_matches(&t.frame));
        CHECK(tilefinch_view_release_frame(view));
    }
    CHECK(tilefinch_view_destroy(view));
    unsigned long long frame_bytes = (unsigned long long)WIDTH * HEIGHT * BYTES;
    printf("whole frames %u, partial frames %u, bytes sent %llu, "
           "partial frame bytes %llu (whole frame %llu), failed transfers %u\n",
           whole_frames, steady_frames, sent, steady_bytes, frame_bytes, failures);
    CHECK(whole_frames >= 2 && steady_frames >= 10);
    CHECK(failures >= 1 && recoveries == failures && !failed);
    CHECK(steady_bytes < steady_frames * frame_bytes / 8);
    return 0;
}

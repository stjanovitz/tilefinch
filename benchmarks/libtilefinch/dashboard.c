/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#include <tilefinch/view.h>
#include <dlfcn.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif

enum { WIDTH = 800, HEIGHT = 480, LIMIT = 16 << 20, INPUTS = 64 };
static const char dashboard[] =
    "<!doctype html><meta name=viewport content='width=device-width, initial-scale=1'>"
    "<style>body{margin:0;padding:24px;background:#112233;color:white;font:20px sans-serif}"
    "canvas,#status,button{position:absolute;left:32px}"
    "canvas{top:128px}#status{top:300px;width:32px;height:32px}"
    "button{top:368px;width:180px;height:72px}</style>"
    "<h1>Power monitor</h1><canvas width=480 height=128></canvas>"
    "<div id=status></div><button id=mode>Switch circuit</button><script>"
    "const ctx=document.querySelector('canvas').getContext('2d');"
    "let active=false;function draw(){"
    "ctx.fillStyle='#223344';ctx.fillRect(0,0,480,128);"
    "ctx.fillStyle=active?'#00ff00':'#0000ff';"
    "for(let i=0;i<40;i++){let h=16+(i*13+(active?41:0))%110;"
    "ctx.fillRect(i*12,128-h,10,h)}"
    "document.getElementById('status').style.backgroundColor=active?'#00ff00':'#0000ff'}"
    "draw();document.getElementById('mode').addEventListener('click',()=>{"
    "active=!active;draw()});</script>";

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "Failed: %s\n", #expr); exit(1); } } while (0)

static uint64_t now(void)
{
    struct timespec t;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &t) == 0);
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

/* Use the image's own high water mark, not the Python parent's pre-exec RSS. */
static uint64_t peak_rss(void)
{
#ifdef __APPLE__
    mach_task_basic_info_data_t info;
    mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;
    CHECK(task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &n) == KERN_SUCCESS);
    return info.resident_size_max;
#else
    FILE *status = fopen("/proc/self/status", "r");
    CHECK(status);
    char line[256];
    uint64_t kb = 0;
    while (fgets(line, sizeof(line), status))
        if (sscanf(line, "VmHWM: %" SCNu64 " kB", &kb) == 1) break;
    fclose(status);
    CHECK(kb);
    return kb * 1024;
#endif
}

static uint64_t last_ms;
static TilefinchFrame await_frame(TilefinchView *view, uint16_t expected, unsigned *ticks,
                                  uint64_t *slept)
{
    *slept = 0;
    unsigned delay = 0;
    for (*ticks = 1; *ticks <= 128; ++*ticks) {
        uint64_t before = now();
        uint64_t due = (last_ms + delay) * 1000000;
        if (due > before) {
            struct timespec pause = {0, (long)(due - before)};
            CHECK(nanosleep(&pause, NULL) == 0);
            *slept += now() - before;
        }
        uint64_t current = now() / 1000000;
        uint64_t elapsed = current - last_ms;
        last_ms = current;
        TilefinchStep s = tilefinch_view_step(view, elapsed > TILEFINCH_MAX_STEP_MS
                                            ? TILEFINCH_MAX_STEP_MS : (unsigned)elapsed);
        delay = s.next_wakeup_ms;
        CHECK(delay <= TILEFINCH_MAX_STEP_MS);
        CHECK(s.paint != TILEFINCH_PAINT_FAILED);
        if (s.paint != TILEFINCH_PAINT_READY) continue;
        TilefinchFrame f = s.frame;
        CHECK(f.pixels && f.width == WIDTH && f.height == HEIGHT && f.stride_pixels >= WIDTH);
        if (f.pixels[312 * f.stride_pixels + 44] == expected &&
            f.pixels[248 * f.stride_pixels + 36] == expected) return f;
    }
    fprintf(stderr, "Dashboard feedback did not reach both the DOM and the canvas\n");
    exit(1);
}

int main(void)
{
    const uint64_t start = now();
    CHECK(TILEFINCH_COMPATIBLE(0));
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.width = WIDTH;
    cfg.height = HEIGHT;
    cfg.javascript = true;
    cfg.context = tilefinch_context_create(LIMIT, NULL);
    CHECK(cfg.context);
    char error[256] = {0};
    TilefinchView *view = tilefinch_view_create(&cfg, error, sizeof(error));
    if (!view) { fprintf(stderr, "%s\n", error); return 1; }
    CHECK(tilefinch_view_load_html(view, "https://panel.test/", dashboard, sizeof(dashboard)-1));
    unsigned ticks[INPUTS + 1];
    uint64_t slept[INPUTS + 1];
    last_ms = start / 1000000;
    TilefinchFrame f = await_frame(view, 0x001f, ticks, slept);
    const uint64_t ready = now();
    uint64_t latency[INPUTS];
    uint32_t hashes[INPUTS + 1];
    for (int i = 0; i <= INPUTS; ++i) {
        if (i) {
            uint64_t press = now();
            CHECK(tilefinch_view_pointer(view, TILEFINCH_POINTER_DOWN, 112, 400));
            CHECK(tilefinch_view_pointer(view, TILEFINCH_POINTER_UP, 112, 400));
            f = await_frame(view, (i & 1) ? 0x07e0 : 0x001f, &ticks[i], &slept[i]);
            latency[i-1] = now() - press;
        }
        /* Check the whole borrowed frame outside the timed interval. */
        uint32_t hash = 2166136261u;
        for (int y = 0; y < HEIGHT; y++)
            for (int x = 0; x < WIDTH; x++)
                hash = (hash ^ f.pixels[y * f.stride_pixels + x]) * 16777619u;
        hashes[i] = hash;
    }
    TilefinchMemory mem, final;
    CHECK(tilefinch_context_memory(cfg.context, &mem) && mem.limit_bytes == LIMIT);
    uint64_t rss = peak_rss();
    CHECK(tilefinch_view_destroy(view));
    CHECK(tilefinch_context_memory(cfg.context, &final) && !final.views && !final.current_bytes);
    CHECK(tilefinch_context_destroy(cfg.context));
    Dl_info info;
    CHECK(dladdr((void *)tilefinch_api_version, &info) && info.dli_fname);
    puts(info.dli_fname);
    printf("{\"api\":%u,\"features\":%u,\"limit_bytes\":%zu,\"charged_bytes\":%zu,"
           "\"peak_charged_bytes\":%zu,\"peak_rss_bytes\":%" PRIu64 ","
           "\"ready_ns\":%" PRIu64 ",\"startup_ns\":%" PRIu64 ",\"input_ns\":[",
           tilefinch_api_version(), tilefinch_features(), mem.limit_bytes, mem.current_bytes,
           mem.peak_bytes, rss, ready, ready - start);
    for (int i = 0; i < INPUTS; ++i) printf("%s%" PRIu64, i ? "," : "", latency[i]);
    printf("],\"sleep_ns\":[");
    for (int i = 0; i <= INPUTS; ++i) printf("%s%" PRIu64, i ? "," : "", slept[i]);
    printf("],\"steps\":[");
    for (int i = 0; i <= INPUTS; ++i) printf("%s%u", i ? "," : "", ticks[i]);
    printf("],\"frames\":[");
    for (int i = 0; i <= INPUTS; ++i) printf("%s%" PRIu32, i ? "," : "", hashes[i]);
    puts("]}");
    return 0;
}

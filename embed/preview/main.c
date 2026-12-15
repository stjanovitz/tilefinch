/* Headless smoke test: build with the same explicit asset list as the device. */
#include <tilefinch/application.h>
#include <stdio.h>
#include <string.h>

extern const TilefinchAppConfig tilefinch_bundle;

static void report(void *user, TilefinchAppDiagnostic kind, const char *text)
{
    static const char *const names[] = {"log", "warn", "error", "missing", "blocked", "limit"};
    if (kind >= TILEFINCH_APP_ERROR) ++*(unsigned *)user;
    fprintf(stderr, "[%s] ", names[kind]);
    for (const unsigned char *s = (const unsigned char *)text; *s; ++s)
        fputc(*s < 32 || *s == 127 ? ' ' : *s, stderr);
    fputc('\n', stderr);
}

enum { W = 480, H = 272 };
static unsigned char pixels[H][W][4];

static bool snapshot(const char *path)
{
    FILE *out = fopen(path, "wb");
    if (!out) return false;
    fprintf(out, "P6\n%d %d\n255\n", W, H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            fwrite(pixels[y][x], 1, 3, out);
    bool ok = !ferror(out);
    return fclose(out) == 0 && ok;
}

int main(int argc, char **argv)
{
    bool managed = argc > 1 && !strcmp(argv[1], "--managed");
    if (managed) { --argc; ++argv; }
    if (argc < 2 || argc > 3) {
        fprintf(stderr, "Usage: tilefinch-preview [--managed] font.ttf [frame.ppm]\n");
        return 2;
    }
    if (!TILEFINCH_COMPATIBLE(managed ? TILEFINCH_FEATURE_APP_LIFECYCLE :
                                       TILEFINCH_FEATURE_APPLICATION)) return 2;
    unsigned errors = 0, frames = 0;
    TilefinchAppConfig app = tilefinch_bundle;
    app.report = report;
    app.user = &errors;
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_app_context_create(16u << 20, NULL, &app);
    if (!cfg.context) {
        fprintf(stderr, "Cannot create application context\n");
        return 1;
    }
    cfg.width = W;
    cfg.height = H;
    cfg.sans_font_path = argv[1];
    char error[160] = "", title[256] = "";
    TilefinchApp *runner = managed ? tilefinch_app_create(&cfg, NULL, 5000) : NULL;
    TilefinchView *v = managed ? NULL : tilefinch_view_create(&cfg, error, sizeof(error));
    bool ok = managed ? runner != NULL : v && tilefinch_view_launch_app(v, NULL);
    for (int i = 0; ok && i < (managed ? 320 : 120); ++i) {
        TilefinchStep step = managed ? tilefinch_app_step(runner, 16, NULL, NULL)
                                     : tilefinch_view_step(v, 16);
        if (managed) v = tilefinch_app_view(runner);
        ok = step.paint != TILEFINCH_PAINT_FAILED && step.navigation != TILEFINCH_NAV_FAILED;
        if (step.paint == TILEFINCH_PAINT_READY) {
            TilefinchRect dirty;
            ok = ok && tilefinch_frame_copy(&step.frame, TILEFINCH_RGBA8888, pixels,
                sizeof(pixels[0]), sizeof(pixels), false, &dirty);
            ++frames;
        }
        if (managed && step.next_wakeup_ms == UINT_MAX) break;
    }
    if (managed) {
        TilefinchAppStatus status = tilefinch_app_status(runner);
        ok = ok && status.phase == TILEFINCH_APP_RUNNING;
        if (!ok) fprintf(stderr, "Managed preview failed: phase=%d fault=%d\n",
                         (int)status.phase, (int)status.fault);
    } else if (!ok) fprintf(stderr, "Preview failed: %s\n", v ? tilefinch_view_error(v) : error);
    if (v) tilefinch_view_title(v, title, sizeof(title));
    TilefinchMemory use;
    if (tilefinch_context_memory(cfg.context, &use))
        printf("frames=%u errors=%u peak=%zu/%zu bytes title=%s\n",
               frames, errors, use.peak_bytes, use.limit_bytes, title);
    if (ok && frames && argc == 3 && !snapshot(argv[2])) {
        fprintf(stderr, "Cannot write snapshot\n");
        ok = false;
    }
    if (!(managed ? tilefinch_app_destroy(runner) : tilefinch_view_destroy(v))) return 1;
    return tilefinch_context_destroy(cfg.context) && ok && frames && !errors ? 0 : 1;
}

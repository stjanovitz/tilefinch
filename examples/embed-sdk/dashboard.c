/* Offline instruments. Replace the simulated sensor with a device service.
   The host never builds JavaScript from readings or executes page strings. */
#include <tilefinch/bridge.h>
#include <stdio.h>
#include <string.h>

static const char html[] =
    "<!doctype html><meta name=viewport content='width=device-width, initial-scale=1'>"
    "<title>Starting</title><style>"
    "body{background:#10283c;color:#eaf7ff;font:20px sans-serif;margin:28px}"
    "header{color:#a9c9d7;font-size:16px;letter-spacing:2px;border-bottom:1px solid #365368;padding-bottom:14px}"
    "p{margin:16px 0}#t{font-size:68px;color:#56ddc0}"
    "button{background:#23475e;color:white;border:1px solid #58849b;border-radius:5px;"
    "font:16px sans-serif;padding:8px 14px;margin-right:24px}</style>"
    "<header>CABIN TEMPERATURE</header><p><span id=t>--</span> &deg;C</p>"
    "<button id=reset>Reset peak</button> Peak: <span id=p>--</span> &deg;C"
    "<script>"
    "const t=document.querySelector('#t'), p=document.querySelector('#p');"
    "let peak=-Infinity;"
    "tilefinch.watch('cabin.temperature', x=>{"
    " t.textContent=x.toFixed(1); peak=Math.max(x,peak); p.textContent=peak.toFixed(1);"
    " document.title='Cabin '+t.textContent; });"
    "document.querySelector('#reset').onclick=async()=>{"
    " try{peak=await tilefinch.invoke('peak.reset'); p.textContent=peak.toFixed(1)}"
    " catch(e){p.textContent='Retry'}};"
    "</script>";

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"dashboard:%d %s\n",__LINE__,#x); return 1; } } while (0)

int main(int argc, char **argv)
{
    CHECK(TILEFINCH_COMPATIBLE(TILEFINCH_FEATURE_BRIDGE));
    if (argc < 2) { fprintf(stderr, "usage: %s font.ttf [frame.ppm]\n", argv[0]); return 2; }
    TilefinchViewConfig config;
    tilefinch_view_config_init(&config);
    config.width = 480;
    config.height = 272;
    config.sans_font_path = argv[1];
    config.context = tilefinch_bridge_context_create(16u << 20, NULL);
    CHECK(config.context);
    TilefinchView *view = tilefinch_view_create(&config, NULL, 0);
    CHECK(view);
    TilefinchBridgeConfig api;
    tilefinch_bridge_config_init(&api);
    api.methods = (const char *[]){"peak.reset"};
    api.events = (const char *[]){"cabin.temperature"};
    api.method_count = api.event_count = 1;
    CHECK(tilefinch_view_load_app_html(view, "https://dashboard.invalid/", html, sizeof(html)-1, &api));
    uint64_t doc = tilefinch_bridge_document(view);
    bool sampling = false;
    bool reset = false;
    unsigned frames = 0;
    static uint16_t pixels[272][480];
    for (unsigned i = 0; i < 256; ++i) {
        TilefinchStep step = tilefinch_view_step(view, 16);
        CHECK(step.paint != TILEFINCH_PAINT_FAILED);
        if (step.paint == TILEFINCH_PAINT_READY) {
            TilefinchRect dirty;
            CHECK(tilefinch_frame_copy(&step.frame, TILEFINCH_RGB565, pixels,
                sizeof(pixels[0]), sizeof(pixels), false, &dirty));
            ++frames;
        }
        char number[8];
        int n = snprintf(number, sizeof(number), "2%u.%u", i / 100, i / 10 % 10);
        TilefinchBridgeValue value = {TILEFINCH_BRIDGE_JSON, number, (size_t)n};
        TilefinchBridgeRequest r;
        while (tilefinch_bridge_poll(view, &r)) {
            if (r.kind == TILEFINCH_BRIDGE_WATCH) sampling = true;
            if (r.kind == TILEFINCH_BRIDGE_UNWATCH) sampling = false;
            if (r.kind == TILEFINCH_BRIDGE_CALL) {
                CHECK(!strcmp(r.name, "peak.reset"));
                CHECK(tilefinch_bridge_resolve(view, r.id, value));
                reset = true;
            }
        }
        if (sampling) CHECK(tilefinch_bridge_publish(view, doc, "cabin.temperature", value));
        if (i == 100) {
            CHECK(tilefinch_view_pointer(view, TILEFINCH_POINTER_DOWN, 72, 194));
            CHECK(tilefinch_view_pointer(view, TILEFINCH_POINTER_UP, 72, 194));
        }
    }
    char title[40];
    CHECK(tilefinch_view_title(view, title, sizeof(title)));
    printf("%s; %u frames\n", title, frames);
    CHECK(reset && frames > 1 && !strcmp(title, "Cabin 22.5"));
    if (argc == 3) {
        FILE *file = fopen(argv[2], "wb");
        CHECK(file && fprintf(file,"P6\n480 272\n255\n") > 0);
        for (unsigned y = 0; y < 272; ++y) for (unsigned x = 0; x < 480; ++x) {
            unsigned pixel = pixels[y][x];
            fputc((pixel >> 11) * 255 / 31, file);
            fputc((pixel >> 5 & 63) * 255 / 63, file);
            fputc((pixel & 31) * 255 / 31, file);
        }
        CHECK(!ferror(file) && fclose(file) == 0);
    }
    CHECK(tilefinch_view_destroy(view));
    CHECK(tilefinch_context_destroy(config.context));
    return 0;
}

#include <tilefinch/embed.h>
#include <stdio.h>
#include <string.h>

/* A small host with a padded framebuffer. No private headers, fonts, sockets,
   filesystem state or optional SDK modules are required. */
enum { WIDTH = 480, HEIGHT = 272, PITCH = WIDTH + 3 };
static uint16_t pixels[HEIGHT][PITCH];

static bool display(TilefinchView *v, uint16_t expected)
{
    for (unsigned i = 0; i < 128; i++) {
        TilefinchStep step = tilefinch_view_step(v, 16);
        if (step.paint == TILEFINCH_PAINT_FAILED) return false;
        if (step.paint != TILEFINCH_PAINT_READY) continue;
        TilefinchRect changed;
        memset(pixels, 0xa5, sizeof(pixels));
        if (step.frame.width != WIDTH || step.frame.height != HEIGHT ||
            tilefinch_frame_copy(&step.frame, TILEFINCH_RGB565, pixels, SIZE_MAX,
                                  sizeof(pixels), false, &changed) ||
            !tilefinch_frame_copy(&step.frame, TILEFINCH_RGB565, pixels, sizeof(pixels[0]),
                                   sizeof(pixels), false, &changed) ||
            changed.width != WIDTH || changed.height != HEIGHT || pixels[32][32] != expected)
            return false;
        for (unsigned y = 0; y < HEIGHT; y++)
            if (pixels[y][WIDTH] != 0xa5a5) return false;
        return true;
    }
    return false;
}

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "line %d: %s\n", __LINE__, #test); return 1; } } while (0)
int main(int argc, char **argv)
{
    CHECK(TILEFINCH_COMPATIBLE(0));
    CHECK(argc == 2 && (!strcmp(argv[1], "16") || !strcmp(argv[1], "32")));
    size_t limit = (!strcmp(argv[1], "16") ? 16u : 32u) * 1024u * 1024u;
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_context_create(limit, NULL);
    CHECK(cfg.context);
    cfg.width = WIDTH;
    cfg.height = HEIGHT;
    const char html[] = "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0}div{height:320px;background:red}div+div{background:blue}</style>"
        "<div></div><div></div>";
    TilefinchMemory memory;
    for (unsigned pass = 0; pass < 2; pass++) {
        TilefinchView *v = tilefinch_view_create(&cfg, NULL, 0);
        CHECK(v && tilefinch_view_load_html(v, "https://local.test/", html, sizeof(html)-1));
        CHECK(display(v, 0xf800));
        CHECK(!tilefinch_view_resize(v, 0, HEIGHT));
        CHECK(tilefinch_view_scroll(v, 320) && display(v, 0x001f));
        if (tilefinch_features() & TILEFINCH_FEATURE_WASM) {
            /* (export "run") forwards its f32 argument to an imported
               f32 -> f32 function. Exercise the target calling convention. */
            const char module[] = "<title>Pending</title><script>"
                "const bytes=new Uint8Array([0,97,115,109,1,0,0,0,1,6,1,96,1,125,1,125,"
                "2,9,1,1,109,3,105,110,99,0,0,3,2,1,0,7,7,1,3,114,117,110,0,1,"
                "10,8,1,6,0,32,0,16,0,11]);"
                "const m=new WebAssembly.Module(bytes);"
                "const instance=new WebAssembly.Instance(m,{m:{inc:x=>x+1}});"
                "if(instance.exports.run(1.5)===2.5)document.title='Ready'</script>";
            char title[32];
            CHECK(tilefinch_view_load_html(v, "https://local.test/module", module, sizeof(module)-1));
            CHECK(tilefinch_view_title(v, title, sizeof(title)) && !strcmp(title, "Ready"));
        }
        CHECK(tilefinch_context_memory(cfg.context, &memory));
        CHECK(memory.views == 1 && memory.limit_bytes == limit && memory.current_bytes > 0
              && memory.peak_bytes >= memory.current_bytes && memory.peak_bytes <= limit);
        CHECK(tilefinch_view_destroy(v) && tilefinch_context_memory(cfg.context, &memory));
        CHECK(!memory.current_bytes && !memory.views);
    }
    CHECK(tilefinch_context_destroy(cfg.context));
    printf("PASS: %zu-bit consumer, %s MiB content budget\n", sizeof(void *) * 8, argv[1]);
    return 0;
}

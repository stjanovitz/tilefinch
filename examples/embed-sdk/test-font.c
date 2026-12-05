#include <tilefinch/embed.h>

#include <stdio.h>
#include <string.h>

enum { WIDTH = 256, HEIGHT = 96 };
static uint16_t builtin[WIDTH * HEIGHT];
static uint16_t custom[WIDTH * HEIGHT];

static void font_config(TilefinchViewConfig *config, const char *path)
{
    tilefinch_view_config_init(config);
    config->width = WIDTH;
    config->height = HEIGHT;
    config->sans_font_path = path;
}

static bool render_text(const char *font, uint16_t *image)
{
    static const char page[] =
        "<!doctype html><meta name=viewport content='width=device-width, initial-scale=1'>"
        "<style>body{background:#fff;color:#000;font:24px sans-serif}</style>"
        "<p>Tilefinch AV fi 123</p>";
    TilefinchViewConfig config;
    char message[256] = {0};
    font_config(&config, font);
    TilefinchView *view = tilefinch_view_create(&config, message, sizeof(message));
    if (view == NULL) {
        fprintf(stderr, "Could not create view: %s\n", message);
        return false;
    }

    bool ink = false;
    if (tilefinch_view_load_html(view, "https://embedder.test/font", page, sizeof(page) - 1u)) {
        for (unsigned i = 0; i < 128; ++i) {
            TilefinchStep step = tilefinch_view_step(view, 16);
            if (step.paint == TILEFINCH_PAINT_FAILED) break;
            if (step.paint != TILEFINCH_PAINT_READY) continue;
            TilefinchFrame f = step.frame;
            if (f.pixels == NULL || f.width != WIDTH || f.height != HEIGHT
                || f.stride_pixels < WIDTH) break;
            for (size_t y = 0; y < HEIGHT; ++y) {
                uint16_t *row = image + y * WIDTH;
                memcpy(row, f.pixels + y * f.stride_pixels, WIDTH * sizeof(*row));
                for (size_t x = 0; x < WIDTH; ++x) ink |= row[x] != UINT16_MAX;
            }
            break;
        }
    }
    return tilefinch_view_destroy(view) && ink;
}

int main(int argc, char **argv)
{
    if (argc != 3) return 2;
    if (!render_text(NULL, builtin) || !render_text(argv[1], custom)
        || memcmp(builtin, custom, sizeof(custom)) == 0) {
        fputs("The supplied font must change the rendered text\n", stderr);
        return 1;
    }
    TilefinchViewConfig config;
    char message[256] = {0};
    font_config(&config, argv[2]);
    TilefinchView *view = tilefinch_view_create(&config, message, sizeof(message));
    if (view != NULL || message[0] == '\0') {
        (void) tilefinch_view_destroy(view);
        fputs("A missing supplied font must fail creation with a diagnostic\n", stderr);
        return 1;
    }
    return 0;
}

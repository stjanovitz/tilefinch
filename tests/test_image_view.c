#include "tilefinch/psp_image_view.h"
#include "tilefinch/psp_image_decode.h"
#include "tilefinch/screenshot_png.h"
#include "tilefinch/pixel_math.h"

#include "../src/image_decode_internal.h"

#include <limits.h>
#include <stdio.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%d: %s\n", __LINE__, #c); return 1; } } while (0)

typedef struct { unsigned calls, stop; } Poll;

static bool checkpoint(void *context)
{
    Poll *poll = context;
    return ++poll->calls != poll->stop;
}

static PspImageCommand press(PspImageView *v, unsigned button)
{
    return psp_image_view_input(v, (PspUiInput){
        .pressed = button, .analog_x = 128, .analog_y = 128 });
}

int main(void)
{
    /* Two BGR pixels and row padding in an uncompressed 24-bit bitmap. */
    static const unsigned char bmp[62] = {
        'B', 'M', 62, [10]=54, [14]=40, [18]=2, [22]=1, [26]=1, [28]=24,
        [54]=0,0,255, 255,0,0
    };
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    ImageResource image = {0};
    CHECK(psp_image_decode(&budget, bmp, sizeof(bmp), 8, &image));
    CHECK(image.width == 2 && image.height == 1 && image.pixels[0] == 255);
    CHECK(image.pixels[6] == 255 && !image.encoded);
    CHECK(!psp_image_decode(&budget, bmp, sizeof(bmp), 3, &image));
    CHECK(!psp_image_decode(&budget, bmp, 2, 8, &image));
    CHECK(image.width == 2 && image.pixels[6] == 255);
    image_resource_free_decoded(&budget, image.pixels);
    CHECK(psp_image_decode(&budget, bmp, sizeof(bmp), 4, &image));
    CHECK(image.width == 1 && image.source_width == 2);
    ImageResource upgrade = {0};
    CHECK(!psp_image_upgrade(&budget, &image, 8, &upgrade));
    image.encoded = (uint8_t *)bmp;
    image.encoded_length = sizeof(bmp);
    size_t before = budget.current;
    CHECK(!psp_image_upgrade(&budget, &image, 4, &upgrade));
    CHECK(!upgrade.pixels && budget.current == before);
    image.source_width = 3;
    CHECK(!psp_image_upgrade(&budget, &image, 8, &upgrade));
    image.source_width = 2;
    /* Refuse a row and then the final publication; neither takes the preview. */
    Poll progress = {0};
    CHECK(psp_image_refine(&budget, &image, 8, &upgrade, checkpoint, &progress));
    CHECK(progress.calls >= 4);
    image_resource_free_decoded(&budget, upgrade.pixels);
    upgrade = (ImageResource){.width = 91};
    uint8_t *original = image.pixels;
    for (unsigned i = 1; i <= progress.calls; ++i) {
        Poll stop = {.stop=i};
        CHECK(!psp_image_refine(&budget, &image, 8, &upgrade, checkpoint, &stop));
        CHECK(stop.calls == i && image.pixels == original && image.width == 1);
        CHECK(!upgrade.pixels && upgrade.width == 91 && budget.current == before);
    }
    CHECK(psp_image_upgrade(&budget, &image, 8, &upgrade));
    CHECK(upgrade.width == 2 && upgrade.pixels[6] == 255);
    CHECK(image.width == 1 && image.pixels != upgrade.pixels);
    image_resource_free_decoded(&budget, upgrade.pixels);
    CHECK(budget.current == before);
    image_resource_free_decoded(&budget, image.pixels);
    CHECK(budget.current == 0);
    /* A reduced BMP does another pass after stb releases its decoder gate.
       The viewer must still be able to cancel during this final pass. */
    uint8_t strip[54 + 8*128] = {
        'B', 'M', 54, 4, [10]=54, [14]=40, [18]=2, [22]=128, [26]=1, [28]=24
    };
    ImageResource reduced = {.encoded=strip, .encoded_length=sizeof(strip),
        .source_width=2, .source_height=128, .width=2, .height=128};
    Poll full = {0};
    uint8_t *pixels_out = NULL;
    CHECK(image_decode_with_poll(&reduced, &budget, &pixels_out, checkpoint, &full)
          == IMAGE_DECODE_SUCCEEDED);
    image_resource_free_decoded(&budget, pixels_out);
    reduced.width = 1;
    reduced.height = 64;
    Poll during_resize = {.stop = full.calls + 2};
    CHECK(image_decode_with_poll(&reduced, &budget, &pixels_out, checkpoint, &during_resize)
          == IMAGE_DECODE_TRANSIENT_FAILURE);
    CHECK(!pixels_out && !budget.current && during_resize.calls == during_resize.stop);
    budget_init(&budget, 1);
    CHECK(!psp_image_decode(&budget, bmp, sizeof(bmp), 8, &image));
    CHECK(budget.current == 0);
    static uint16_t pixels[272][512];
    const uint8_t preview[] = {255,0,0,255, 0,255,0,255,
                               0,0,255,255, 255,255,255,0};
    uint16_t red = tilefinch_rgb565_pack_u8(255,0,0);
    uint16_t blue = tilefinch_rgb565_pack_u8(0,0,255);
    PspImageView v;
    CHECK(!psp_image_view_init(&v, INT_MAX, 1));
    CHECK(!psp_image_view_init(&v, 8, 0));
    CHECK(psp_image_view_init(&v, 960, 960));
    CHECK(v.scaled_w == 272 && v.scaled_h == 272);
    pixels[0][480] = 90;
    CHECK(psp_image_view_paint(&v, preview, 2, 2, *pixels, 512));
    CHECK(pixels[0][103] == 0 && pixels[0][104] == red);
    /* Round trip through the actual Library screenshot writer with padding. */
    static const char path[] = "tilefinch-viewer-roundtrip.png";
    CHECK(psp_image_download_candidate(path));
    CHECK(psp_image_download_candidate("00000001-photo.JpEg"));
    CHECK(!psp_image_download_candidate("thumbnail.png.zip"));
    CHECK(!psp_image_download_candidate("video.mp4"));
    remove(path);
    ScreenshotPngWriter writer = {0};
    CHECK(screenshot_png_begin(&writer, path, *pixels, 480, 272, 512));
    for (int i = 0; i < 272 && writer.status == SCREENSHOT_PNG_PENDING; ++i)
        screenshot_png_pump(&writer, 8);
    CHECK(writer.status == SCREENSHOT_PNG_COMPLETE);
    budget_init(&budget, 2u * 1024u * 1024u);
    CHECK(!psp_image_file_decode(&budget, path, 512, budget.limit, &image));
    CHECK(!budget.current);
    progress = (Poll){0};
    CHECK(psp_image_read(&budget, path, 512u * 1024u, budget.limit,
                         &image, checkpoint, &progress));
    image_resource_free_decoded(&budget, image.pixels);
    CHECK(progress.calls > 5);
    image = (ImageResource){.width = 123};
    unsigned stops[] = {1, 3, progress.calls - 2, progress.calls};
    for (size_t i = 0; i < sizeof(stops) / sizeof(*stops); ++i) {
        Poll stop = {.stop=stops[i]};
        CHECK(!psp_image_read(&budget, path, 512u * 1024u, budget.limit,
                              &image, checkpoint, &stop));
        CHECK(stop.calls == stop.stop && !budget.current && !image.pixels && image.width == 123);
    }
    CHECK(psp_image_file_decode(&budget, path, 512u * 1024u, budget.limit, &image));
    CHECK(!remove(path));
    CHECK(image.width == 480 && image.height == 272 && image.pixels[104*4] == 255);
    image_resource_free_decoded(&budget, image.pixels);
    CHECK(!budget.current);
    CHECK(pixels[271][104] == blue && pixels[271][375] == 0);
    CHECK(pixels[0][480] == 90);
    PspImageView stale = v;
    stale.x = 1;
    CHECK(!psp_image_view_paint(&stale, preview, 2, 2, *pixels, 512));
    stale = v;
    stale.y = -1;
    CHECK(!psp_image_view_paint(&stale, preview, 2, 2, *pixels, 512));
    CHECK(press(&v, PSP_UI_BUTTON_MENU) == PSP_IMAGE_REDRAW);
    CHECK(psp_image_view_paint(&v, preview, 2, 2, *pixels, 512));
    CHECK(pixels[0][104] == blue && pixels[0][375] == red);
    CHECK(press(&v, PSP_UI_BUTTON_CONFIRM) == PSP_IMAGE_REDRAW);
    CHECK(v.scaled_w == 960 && v.x == 240 && v.y == 344);
    psp_image_view_overlay(&v, 1, 2, *pixels, 512);
    CHECK(pixels[0][480] == 90 && pixels[0][104] != blue);
    CHECK(press(&v, PSP_UI_BUTTON_CONFIRM) == PSP_IMAGE_REDRAW);
    CHECK(v.scaled_w == 272 && !v.x && !v.y);
    CHECK(psp_image_view_init(&v, 640, 2000));
    CHECK(press(&v, PSP_UI_BUTTON_RELOAD) == PSP_IMAGE_REDRAW);
    CHECK(v.scaled_w == 480 && v.scaled_h == 1500 && !v.y);
    for (int i = 0; i < 300; ++i)
        psp_image_view_input(&v, (PspUiInput){.analog_x=0, .analog_y=255});
    CHECK(!v.x && v.y == 1500 - 272);
    press(&v, PSP_UI_BUTTON_UP);
    CHECK(v.scaled_w > 480 && v.y <= v.scaled_h - 272);
    press(&v, PSP_UI_BUTTON_DOWN);
    CHECK(v.scaled_w == 480);
    CHECK(press(&v, PSP_UI_BUTTON_TOOLBAR) == PSP_IMAGE_OPTIONS);
    CHECK(press(&v, PSP_UI_BUTTON_PAGE_UP) == PSP_IMAGE_PREVIOUS);
    CHECK(press(&v, PSP_UI_BUTTON_PAGE_DOWN) == PSP_IMAGE_NEXT);
    CHECK(press(&v, PSP_UI_BUTTON_CANCEL | PSP_UI_BUTTON_MENU) == PSP_IMAGE_CLOSE);
    for (int i = 0; i < 150; ++i) press(&v, 0);
    CHECK(!v.hint_ms && press(&v, 0) == PSP_IMAGE_IDLE);
    pixels[0][0] = 0xffff;
    psp_image_view_overlay(&v, 1, 2, *pixels, 512);
    CHECK(pixels[0][0] == 0xffff);
    CHECK(psp_image_view_init(&v, 1, 65535));
    for (int i = 0; i < 100; ++i) press(&v, PSP_UI_BUTTON_UP);
    CHECK(v.scaled_w >= 1 && v.scaled_h >= 272);
    CHECK(psp_image_view_paint(&v, preview, 2, 2, *pixels, 512));
    PspImagePanel panel = {.actions=0xff, .menu=true, .count=2, .rgba=preview,
        .width=2, .height=2};
    CHECK(psp_image_view_init(&panel.view, 960, 960));
    PspImageChoice choices[6];
    CHECK(psp_image_menu_items(&panel, choices) == 6);
    CHECK(choices[0] == PSP_IMAGE_MENU_VIEW && choices[1] == PSP_IMAGE_MENU_SAVE
        && choices[2] == PSP_IMAGE_MENU_TAB && choices[3] == PSP_IMAGE_MENU_QR
        && choices[4] == PSP_IMAGE_MENU_COPY && choices[5] == PSP_IMAGE_MENU_INFO);
    CHECK(psp_image_menu_input(&panel, PSP_UI_BUTTON_CANCEL) == PSP_IMAGE_MENU_CLOSE);
    CHECK(psp_image_menu_input(&panel, PSP_UI_BUTTON_UP) == PSP_IMAGE_MENU_NONE);
    CHECK(psp_image_menu_input(&panel, PSP_UI_BUTTON_CONFIRM) == PSP_IMAGE_MENU_INFO);
    CHECK(panel.info && panel.menu);
    CHECK(psp_image_menu_input(&panel, PSP_UI_BUTTON_CANCEL) == PSP_IMAGE_MENU_NONE);
    CHECK(!panel.info && panel.menu);
    CHECK(psp_image_menu_input(&panel, PSP_UI_BUTTON_DOWN) == PSP_IMAGE_MENU_NONE);
    CHECK(psp_image_menu_input(&panel, PSP_UI_BUTTON_CONFIRM) == PSP_IMAGE_MENU_VIEW);
    CHECK(!panel.menu && panel.viewing && psp_image_menu_items(&panel, choices) == 5);
    panel.menu = true;
    CHECK(psp_image_menu_input(&panel, PSP_UI_BUTTON_CANCEL) == PSP_IMAGE_MENU_NONE);
    CHECK(!panel.menu && panel.viewing);
    panel.actions = 0;
    CHECK(psp_image_menu_items(&panel, choices) == 1 && choices[0] == PSP_IMAGE_MENU_INFO);
    PspUiState ui;
    psp_ui_init(&ui);
    ui.screen = PSP_UI_SCREEN_IMAGE;
    ui.image_panel = &panel;
    panel.view.hint_ms = 0;
    psp_ui_composite(&ui, *pixels, 480, 272, 512);
    CHECK(pixels[0][103] == 0 && pixels[0][104] == red && pixels[0][480] == 90);
    CHECK(pixels[271][104] == blue && pixels[271][375] == 0);
    /* A gallery position isn't a host: don't truncate at the slash. */
    panel.menu = true;
    panel.actions = 0xff;
    panel.index = 1;
    psp_ui_composite(&ui, *pixels, 480, 272, 512);
    static uint16_t header[44][172];
    for (int row = 0; row < 44; ++row)
        for (int col = 0; col < 172; ++col)
            header[row][col] = pixels[row + 10][col + 240];
    panel.count = 64;
    psp_ui_composite(&ui, *pixels, 480, 272, 512);
    unsigned changed = 0;
    for (int row = 0; row < 44; ++row)
        for (int col = 0; col < 172; ++col)
            changed += header[row][col] != pixels[row + 10][col + 240];
    CHECK(changed > 0);
    /* Extreme SVG text transforms and huge stroke widths must not write
       out of bounds or leak Budget memory during rasterization. */
    {
        static const unsigned char extreme_svg[] =
            "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"64\" height=\"64\">"
            "<text x=\"10\" y=\"30\" font-size=\"16\" fill=\"#112233\" "
            "stroke=\"#ff0000\" stroke-width=\"1e38\" "
            "transform=\"scale(1,-1e12)\">-</text></svg>";
        Budget svg_budget;
        budget_init(&svg_budget, 2u * 1024u * 1024u);
        ImageResource svg_img = {0};
        if (psp_image_decode(&svg_budget, extreme_svg, sizeof(extreme_svg) - 1u,
                             64, &svg_img)) {
            image_resource_free_decoded(&svg_budget, svg_img.pixels);
        }
        CHECK(svg_budget.current == 0);
    }
    return 0;
}

#include "tilefinch_test_common.h"
#include "../src/clip_shape.h"
#include "../src/image_svg_decode_internal.h"

static Budget clip_budget;

static bool clip_parse(const char *text, ClipShape *shape)
{
    return clip_shape_parse(NULL, text, shape);
}

static void clip_resolve(const ClipShape *shape, int width, int height,
                         float font_px, ClipShapeRegion *region)
{
    static const int border_box[4];
    clip_shape_resolve(NULL, shape, width, height, border_box, font_px,
                       &clip_budget, region);
}

/* Rows and pixels agree on every shape and scale, invalid shapes are
   refused, and a scaled shape covers the scaled area. */
static int test_clip_shapes(void)
{
    budget_init(&clip_budget, 1u << 20);
    static const char *const shapes[] = {
        "circle(50%)", "circle(12px at 10px 30px)", "circle(farthest-side)",
        "ellipse(50% 25%)", "ellipse(10px 40%)",
        "inset(4px 0 10px 7px)", "inset(calc(10% + 2px) 3px 0 0)",
        "rect(4px 30px auto 7px)", "xywh(3px 10% 20px 50%)"
    };
    static const char *const invalid[] = {
        "", "circle(", "circle(-4px)", "ellipse(50%)", "polygon(0 0,)",
        "inset()", "inset(1px 2px 3px 4px 5px)", "circle(50%) x", "path(M0 0)",
        "path('L9 9')", "xywh(0 0 -1px 0)", "rect(0 0 0)", "url(a.svg#b)"
    };
    ClipShape shape;
    ClipShapeRegion region;
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
        CHECK(!clip_parse(invalid[i], &shape));
    for (size_t i = 0; i < sizeof(shapes) / sizeof(shapes[0]); i++) {
        CHECK(clip_parse(shapes[i], &shape));
        CHECK(!clip_shape_always_empty(&shape));
        clip_resolve(&shape, 40, 40, 16.0f, &region);
        CHECK(!region.empty && region.clips);
        long area[2] = {0, 0};
        for (int half = 0; half < 2; half++) {
            int code = half ? clip_shape_scale_code(region.code, 1, 2)
                            : region.code;
            int width = (40 - 2 * region.inset_x) >> half;
            int height = (40 - 2 * region.inset_y) >> half;
            for (int y = -1; y <= height; y++) {
                int first = -3, last = width + 3, inside = 0;
                bool any = clip_shape_row_span(
                    code, width, height, y, &first, &last);
                for (int x = -3; x < width + 3; x++) {
                    bool in = clip_shape_contains(code, width, height, x, y);
                    CHECK(in == (any && x >= first && x < last));
                    inside += in;
                }
                area[half] += inside;
            }
        }
        CHECK(area[0] > 0 && area[0] < 1600);
        CHECK(labs(area[1] * 4 - area[0]) < area[0] / 4);
    }
    CHECK(clip_parse("circle(0)", &shape)
          && clip_shape_always_empty(&shape));
    CHECK(clip_parse("polygon(0 0, 0 0, 0 0)", &shape)
          && clip_shape_always_empty(&shape));
    CHECK(clip_parse("inset(100%)", &shape));
    clip_resolve(&shape, 40, 40, 16.0f, &region);
    CHECK(region.empty);
    /* Asymmetric inset whose |left - right| exceeds the packed axis mask
       falls back to an exact 4-vertex polygon instead of clamping. */
    CHECK(clip_parse("inset(0 0 0 9000px)", &shape));
    clip_resolve(&shape, 10000, 40, 16.0f, &region);
    CHECK(!region.empty && region.clips && region.polygon.count == 4u);
    {
        int x0 = 0, x1 = 10000;
        CHECK(clip_shape_polygon_span(&region.polygon,
                                      clip_shape_polygon_code(0),
                                      10000, 40, 20, 0, &x0, &x1));
        CHECK(x0 >= 8995 && x0 <= 9005 && x1 == 10000);
        budget_free(&clip_budget, region.polygon.vertex);
    }
    /* A page may name any size: nothing overflows. */
    CHECK(clip_parse("ellipse(1e30px 1e30px at -1e30px 1e30px)",
                           &shape));
    clip_resolve(&shape, INT_MAX, INT_MAX, 1e30f, &region);
    return 0;
}

/* A table outline's stretches of a row are disjoint, in order and as many as
   it says at most, and four quarter turns bring it back. */
static int test_clip_outlines(void)
{
    static const struct { const char *text; unsigned runs[2]; } shapes[] = {
        {"polygon(50% 0%,61% 35%,98% 35%,68% 57%,79% 91%,50% 70%,21% 91%,"
         "32% 57%,2% 35%,39% 35%)", {2, 3}},
        {"polygon(evenodd,50% 0,79% 91%,2% 35%,98% 35%,21% 91%)", {2, 2}},
        {"polygon(25% 0,75% 0,100% 50%,75% 100%,25% 100%,0 50%)", {1, 1}},
        {"polygon(0 0,75% 0,100% 50%,75% 100%,0 100%,25% 50%)", {1, 2}},
        {"polygon(-9px 0,120% 0,50% 120%)", {1, 1}},
        {"polygon(0 50%, 50% 0, 100% 50%, 50% 100%)", {1, 1}},
        {"inset(5px 10px round 0 12px 50% 1em/4px)", {1, 1}},
        {"ellipse(80% 60% at 50% 0)", {1, 1}}
    };
    for (size_t i = 0; i < sizeof(shapes) / sizeof(shapes[0]); i++) {
        ClipShape shape;
        ClipShapeRegion region;
        CHECK(clip_parse(shapes[i].text, &shape));
        clip_resolve(&shape, 40, 40, 16.0f, &region);
        const ClipShapePolygon *polygon = &region.polygon;
        CHECK(!region.empty && region.clips && polygon->count != 0);
        CHECK(polygon->runs[0] == shapes[i].runs[0]
              && polygon->runs[1] == shapes[i].runs[1]);
        int code = clip_shape_polygon_code(255u);
        CHECK(clip_shape_code_kind(code) == CLIP_SHAPE_CODE_POLYGON
              && style_border_radius_maximum(code) > 0);
        static bool shown[2][40][40];
        memset(shown, 0, sizeof(shown));
        int area[5] = {0};
        for (unsigned turn = 0; turn < 5; turn++) {
            CHECK(clip_shape_polygon_index(code) == 255u);
            unsigned most = clip_shape_polygon_runs(polygon, code);
            for (int y = 0; y < 40; y++) {
                int end = -1, hull = 0, inside = 0;
                for (unsigned run = 1; run <= most + 1u; run++) {
                    int first = -5, last = 99;
                    if (!clip_shape_polygon_span(polygon, code, 40, 40, y,
                                                 run, &first, &last)) break;
                    CHECK(run <= most && first > end && first >= 0
                          && last <= 40);
                    end = last;
                    inside += last - first;
                    if (turn % 4u == 0)
                        for (int x = first; x < last; x++)
                            shown[turn / 4u][y][x] = true;
                }
                int first = -5, last = 99;
                if (clip_shape_polygon_span(polygon, code, 40, 40, y, 0,
                                            &first, &last))
                    hull = last - first;
                CHECK(hull >= inside && (hull == 0) == (inside == 0));
                area[turn] += inside;
            }
            code = clip_shape_rotate_code(code, 1u, 40, 40);
        }
        CHECK(memcmp(shown[0], shown[1], sizeof(shown[0])) == 0);
        for (unsigned turn = 1; turn < 5; turn++)
            CHECK(area[0] > 100 && abs(area[turn] - area[0]) < 60);
        budget_free(&clip_budget, region.polygon.vertex);
    }
    /* Any numbers: nothing overflows. */
    ClipShape shape;
    ClipShapeRegion region;
    CHECK(clip_parse("polygon(-700% -700%,700% -700%,700% 700%,0 0,"
                           "-700% 700%)", &shape));
    clip_resolve(&shape, 1 << 24, 1 << 24, 16.0f, &region);
    CHECK(region.polygon.count == 5);
    int first = 0, last = INT_MAX;
    (void) clip_shape_polygon_span(&region.polygon, clip_shape_polygon_code(0),
                                   1 << 24, 1 << 24, 1 << 23, 0, &first, &last);
    budget_free(&clip_budget, region.polygon.vertex);
    CHECK(clip_parse("polygon(-900% 0,9e9% 0,1e30px 1px,0 0,1px 1px)",
                           &shape));
    clip_resolve(&shape, 40, 40, 16.0f, &region);
    CHECK(region.polygon.count == 5 && region.clips);
    budget_free(&clip_budget, region.polygon.vertex);
    /* A frame: the way in and out of the hole covers nothing. */
    CHECK(clip_parse("polygon(evenodd,0 0,100% 0,100% 100%,0 100%,0 0,"
                     "7px 9px,7px 30px,31px 30px,31px 9px,7px 9px)", &shape));
    clip_resolve(&shape, 40, 40, 16.0f, &region);
    for (int y = 0; y < 40; y++) {
        int shown = 0;
        for (unsigned run = 1; run <= region.polygon.runs[0]; run++) {
            int x0 = 0, x1 = 40;
            if (clip_shape_polygon_span(&region.polygon,
                                        clip_shape_polygon_code(0), 40, 40,
                                        y, run, &x0, &x1)) shown += x1 - x0;
        }
        CHECK(shown == (y >= 9 && y < 30 ? 16 : 40));
    }
    budget_free(&clip_budget, region.polygon.vertex);
    CHECK(clip_budget.current == 0);
    return 0;
}

static int test_overflow_clip_geometry(void)
{
    static const struct {
        StyleOverflowClipBox clip_box;
        int width, height;
        int expected_width, expected_height;
    } cases[] = {
        {STYLE_OVERFLOW_CLIP_PADDING_BOX, 40, 30, 29, 17},
        {STYLE_OVERFLOW_CLIP_BORDER_BOX, 40, 30, 40, 30},
        {STYLE_OVERFLOW_CLIP_CONTENT_BOX, 40, 30, 34, 22},
        {STYLE_OVERFLOW_CLIP_CONTENT_BOX, 5, 7, 0, 0}
    };
    static const unsigned margins[] = {0u, 2u, 63u};
    static const int origins[][2] = {{31, 19}, {-7, 11}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        LayoutNodeBox box = {
            .x = 900, .y = 800,
            .width = cases[i].width, .height = cases[i].height,
            .client_width = 29, .client_height = 17,
            .clip_inset_left = 3, .clip_inset_top = 4
        };
        for (size_t m = 0; m < sizeof(margins) / sizeof(margins[0]); m++) {
            layout_node_box_set_clip_geometry(
                &box, 8u, margins[m], cases[i].clip_box);
            LayoutNodeBox before;
            memcpy(&before, &box, sizeof(box));
            for (size_t o = 0; o < sizeof(origins) / sizeof(origins[0]); o++) {
                int left, top, right, bottom;
                layout_node_box_clip_rect(&box, origins[o][0], origins[o][1],
                                          &left, &top, &right, &bottom);
                CHECK(left == origins[o][0] + 3 - (int) margins[m]
                      && top == origins[o][1] + 4 - (int) margins[m]
                      && right - left
                         == cases[i].expected_width + 2 * (int) margins[m]
                      && bottom - top
                         == cases[i].expected_height + 2 * (int) margins[m]
                      && memcmp(&box, &before, sizeof(box)) == 0);
            }
        }
    }
    return 0;
}

static int test_svg_default_aspect_ratio(Budget *budget)
{
    static const char *const alignment[] = {
        "", "preserveAspectRatio='xMidYMid meet'",
        "preserveAspectRatio='none'", "preserveAspectRatio='xMidYMid slice'",
        "preserveAspectRatio='xMinYMin meet'",
        "preserveAspectRatio='xMaxYMax meet'"
    };
    /* A repository-owned rectangle exposes viewport alignment without
       borrowed logos or page material. The 2:1 viewBox sits in a square. */
    for (size_t mode = 0;
         mode < sizeof(alignment) / sizeof(alignment[0]); mode++) {
        char source[256];
        int length = snprintf(source, sizeof(source),
            "<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16' "
            "viewBox='0 0 8 4' %s><rect width='8' height='4' "
            "fill='#ff0000'/></svg>", alignment[mode]);
        CHECK(length > 0 && (size_t) length < sizeof(source));
        for (int size = 16; size >= 8; size /= 2) {
            int width = size, height = size;
            unsigned char *pixels = image_svg_decode(
                source, (size_t) length, budget, 1024u, &width, &height);
            CHECK(pixels != NULL && width == size && height == size);
            for (int y = 0; y < size; y++) {
                bool painted = mode == 2u || mode == 3u
                    || (mode == 4u ? y < size / 2
                        : mode == 5u ? y >= size / 2
                        : y >= size / 4 && y < 3 * size / 4);
                for (int x = 0; x < size; x++) {
                    const unsigned char *pixel = pixels
                        + 4u * (size_t) (y * size + x);
                    if (pixel[3] != (painted ? 255u : 0u)) {
                        fprintf(stderr, "SVG alignment mode=%zu size=%d "
                                "pixel=%d/%d alpha=%u expected=%u\n",
                                mode, size, x, y, pixel[3],
                                painted ? 255u : 0u);
                    }
                    CHECK(pixel[3] == (painted ? 255u : 0u));
                    if (painted) CHECK(pixel[0] == 255u
                                       && pixel[1] == 0u && pixel[2] == 0u);
                }
            }
            budget_free(budget, pixels);
            CHECK(budget->current == 0u);
        }
        for (size_t refusal = 0; refusal < 24u; refusal++) {
            int width = 16, height = 16;
            budget_inject_failure_after(budget, refusal);
            unsigned char *pixels = image_svg_decode(
                source, (size_t) length, budget, 1024u, &width, &height);
            budget_clear_failure_injection(budget);
            budget_free(budget, pixels);
            CHECK(budget->current == 0u);
        }
    }
    static const char nested[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16' "
        "viewBox='0 0 16 16' preserveAspectRatio='none'>"
        "<svg x='4' y='4' width='8' height='8' viewBox='0 0 8 4'>"
        "<rect width='8' height='4' fill='#ff0000'/></svg></svg>";
    int width = 16, height = 16;
    unsigned char *pixels = image_svg_decode(
        nested, sizeof(nested) - 1u, budget, 1024u, &width, &height);
    CHECK(pixels != NULL && width == 16 && height == 16);
    /* A child's missing alignment takes its initial value, not the root's
       explicitly non-uniform alignment. */
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            CHECK(pixels[4u * (size_t) (y * 16 + x) + 3u]
                  == (x >= 4 && x < 12 && y >= 6 && y < 10 ? 255u : 0u));
        }
    }
    budget_free(budget, pixels);
    static const char named[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='4' height='4'>"
        "<rect width='4' height='4' fill='orange'/></svg>";
    width = height = 4;
    pixels = image_svg_decode(
        named, sizeof(named) - 1u, budget, 1024u, &width, &height);
    CHECK(pixels != NULL && pixels[0] == 255u && pixels[1] == 165u
          && pixels[2] == 0u);
    budget_free(budget, pixels);
    CHECK(budget->current == 0u);
    return 0;
}

static int test_scaled_background_geometry(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;background:#fff}"
        "div{position:absolute;left:8px;width:8px;height:4px;"
        "background-image:url(https://example.test/checker.png);"
        "transform:scale(2);transform-origin:left top}"
        "#single{top:8px;background-size:8px 4px;"
        "background-position:2px 1px;background-repeat:no-repeat}"
        "#repeat{top:24px;background-size:4px 2px}"
        "#natural{top:40px}"
        "#small{top:56px;background-size:8px 4px;"
        "background-position:-2px -2px;transform:scale(.5)}"
        "</style><div id=single></div><div id=repeat></div>"
        "<div id=natural></div><div id=small></div>";
    static unsigned char pixels[] = {
        255,0,0,255, 255,0,0,255, 0,255,0,255, 0,255,0,255,
        0,0,255,255, 0,0,255,255, 0,0,0,255, 0,0,0,255
    };
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, sizeof(page) - 1u, 24)
          && stylesheet_build(&sheet, budget, &document, 64));
    const char *const ids[] = {"single", "repeat", "natural", "small"};
    ImageResource items[4] = {0};
    for (size_t i = 0; i < 4u; i++) {
        items[i] = (ImageResource) {
            .node = find_id(lxb_dom_interface_node(document.html), ids[i]),
            .pixels = pixels, .width = 4, .height = 2,
            .is_background = true
        };
    }
    ImageResources images = {.items = items, .count = 4};
    CHECK(layout_build(&layout, budget, &document, &sheet,
                       NULL, &images, 64));
    const int widths[] = {16, 8, 8, 4};
    const int heights[] = {8, 4, 4, 2};
    const int offsets_x[] = {4, 0, 0, -1};
    const int offsets_y[] = {2, 0, 0, -1};
    for (size_t item = 0; item < 4u; item++) {
        const DrawCommand *image = NULL;
        for (size_t at = 0; at < layout.count; at++) {
            if (layout.commands[at].type == DRAW_IMAGE
                && layout.commands[at].image == &items[item]) {
                CHECK(image == NULL);
                image = &layout.commands[at];
            }
        }
        CHECK(image != NULL
              && draw_command_image_sprite_width(image) == widths[item]
              && draw_command_image_sprite_height(image) == heights[item]
              && draw_command_image_offset_x(image) == offsets_x[item]
              && draw_command_image_offset_y(image) == offsets_y[item]);
    }
    uint16_t frame[64u * 64u];
    TileCache cache = {0};
    CHECK(tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, 64u * 64u)
          && tile_cache_render_frame(&cache, 0, 64, 64, NULL));
    /* The shifted non-repeating image starts four/two scaled pixels into
       the box. Repeating and natural-size tiles both retain an 8x4 cycle. */
    CHECK(frame[8u * 64u + 8u] == UINT16_C(0xffff)
          && frame[10u * 64u + 12u] == UINT16_C(0xf800)
          && frame[10u * 64u + 20u] == UINT16_C(0x07e0)
          && frame[14u * 64u + 12u] == UINT16_C(0x001f));
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 16; x++) {
            static const uint16_t colors[] = {0xf800, 0x07e0, 0x001f, 0};
            uint16_t expected = colors[(y % 4 >= 2 ? 2 : 0)
                                       + (x % 8 >= 4 ? 1 : 0)];
            CHECK(frame[(size_t) (24 + y) * 64u + (size_t) (8 + x)]
                      == expected
                  && frame[(size_t) (40 + y) * 64u + (size_t) (8 + x)]
                      == expected);
        }
    }
    tile_cache_destroy(&cache);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0u);
    return 0;
}

static int test_gradient_mask_paint(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0;background:white}"
        ".paint{position:absolute;width:16px;height:8px;"
        "background:linear-gradient(90deg,red 0%,red 50%,blue 50%,blue 100%)}"
        "#reference{left:0;top:0}#alpha{left:24px;top:0;opacity:.5}"
        "#mask{left:0;top:16px;mask:url(mask.svg)}"
        "#half{left:24px;top:16px;mask:url(mask.svg)}"
        "#pseudo{position:absolute;left:0;top:32px;width:16px;height:8px}"
        "#pseudo::before{content:'';display:block;width:16px;height:8px;"
        "background:linear-gradient(90deg,red 0%,red 50%,blue 50%,blue 100%);"
        "mask:url(mask.svg)}"
        "</style><div id=reference class=paint></div>"
        "<div id=alpha class=paint></div><div id=mask class=paint></div>"
        "<div id=half class=paint></div><div id=pseudo></div>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, sizeof(page) - 1u, 17)
          && stylesheet_build(&sheet, budget, &document, 64));
    unsigned char pixels[16u * 8u * 4u], half[sizeof(pixels)];
    memset(pixels, 255, sizeof(pixels));
    pixels[4u * (16u + 1u) + 3u] = 0;
    memcpy(half, pixels, sizeof(pixels));
    /* Opacity .5 uses 128/256 of opaque alpha, truncated to 127. */
    for (size_t i = 3; i < sizeof(half); i += 4) half[i] = 127;
    half[4u * (16u + 1u) + 3u] = 0;
    ImageResource items[] = {
        {.node=find_id(lxb_dom_interface_node(document.html), "mask"),
         .pixels=pixels,.width=16,.height=8,.is_mask=true},
        {.node=find_id(lxb_dom_interface_node(document.html), "half"),
         .pixels=half,.width=16,.height=8,.is_mask=true},
        {.node=find_id(lxb_dom_interface_node(document.html), "pseudo"),
         .pixels=pixels,.width=16,.height=8,.is_mask=true,.pseudo=PSEUDO_BEFORE}
    };
    ImageResources images = {.items=items,.count=3};
    CHECK(layout_build(&layout, budget, &document, &sheet, NULL, &images, 64));
    size_t masks = 0;
    for (size_t i = 0; i < layout.count; i++) {
        if (layout.commands[i].type == DRAW_IMAGE) {
            CHECK(draw_command_mask_gradient(&layout.commands[i], NULL));
            masks++;
        }
    }
    CHECK(masks == 3);
    TileCache cache = {0};
    CHECK(tile_cache_init(&cache, budget, &layout, 4));
    uint16_t frame[64u * 48u];
    CHECK(tile_cache_set_frame(&cache, frame, 64u * 48u)
          && tile_cache_render_frame(&cache, 0, 64, 48, NULL));
    for (size_t y = 0; y < 8; y++) {
        for (size_t x = 0; x < 16; x++) {
            bool hole = x == 1 && y == 1;
            uint16_t reference = hole ? UINT16_C(0xffff) : frame[y * 64u + x];
            if (frame[(y + 16u) * 64u + x] != reference
                || frame[(y + 32u) * 64u + x] != reference)
                fprintf(stderr, "mask mismatch %zu/%zu %04x/%04x/%04x\n",
                        x, y, reference, frame[(y + 16u) * 64u + x],
                        frame[(y + 32u) * 64u + x]);
            CHECK(frame[(y + 16u) * 64u + x] == reference
                  && frame[(y + 32u) * 64u + x] == reference);
            CHECK(frame[(y + 16u) * 64u + x + 24u]
                  == (hole ? UINT16_C(0xffff) : frame[y * 64u + x + 24u]));
        }
    }
    tile_cache_destroy(&cache);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0u);
    return 0;
}

static int test_enlarged_photo_and_transparent_card(Budget *budget, bool photo_only)
{
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;background:white}"
        "#card{position:absolute;left:8px;top:8px;width:24px;height:24px;"
        "border-radius:4px;box-shadow:1px 2px 4px #0008}"
        "img{display:block;width:8px;height:8px}"
        "</style><div id=card><img id=photo></div>"
        "<img id=alpha style='position:absolute;top:36px;left:0'>";
    PocDocument document = {0}; Stylesheet sheet = {0};
    LayoutDocument layout = {0}; TileCache cache = {0};
    CHECK(document_parse(&document,budget,page,sizeof(page)-1,12)
          && stylesheet_build(&sheet,budget,&document,48));
    unsigned char pixels[] = {0,0,0,255, 255,255,255,255,
                              0,0,0,255, 255,255,255,255};
    unsigned char transparent[] = {255,0,0,255, 0,0,255,0,
                                   255,0,0,255, 0,0,255,0};
    ImageResource items[] = {
        {.node=find_id(lxb_dom_interface_node(document.html),"photo"),
         .pixels=pixels,.width=2,.height=2},
        {.node=find_id(lxb_dom_interface_node(document.html),"alpha"),
         .pixels=transparent,.width=2,.height=2}
    };
    ImageResources images = {.items=items,.count=2};
    CHECK(layout_build(&layout,budget,&document,&sheet,NULL,&images,48));
    uint16_t frame[48u*48u];
    CHECK(tile_cache_init(&cache,budget,&layout,4)
          && tile_cache_set_frame(&cache,frame,48u*48u)
          && tile_cache_render_frame(&cache,0,48,48,NULL));
    /* A transparent card never receives its own outer shadow. */
    if (!photo_only) CHECK(frame[20u*48u+20u]==UINT16_C(0xffff));
    /* Pixel-center interpolation creates intermediate greys, not blocks. */
    unsigned left=(frame[10u*48u+11u]>>11)&31u;
    unsigned right=(frame[10u*48u+12u]>>11)&31u;
    CHECK(left>8u && left<16u && right>16u && right<24u);
    /* Interpolate premultiplied color: invisible blue must not tint red. */
    uint16_t alpha = frame[38u*48u+3u];
    CHECK((alpha>>11)==31u && (alpha&31u)>8u && (alpha&31u)<16u);
    tile_cache_destroy(&cache);layout_destroy(&layout);
    stylesheet_destroy(&sheet);document_destroy(&document);
    CHECK(budget->current==0u);
    return 0;
}

static int paint_page(Budget *budget, const char *page, const char *image_id,
                      ImageResource *image, uint16_t *frame, int width,
                      int height)
{
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 24)
          && stylesheet_build(&sheet, budget, &document, width));
    ImageResources images = {.items = image, .count = image != NULL};
    if (image != NULL)
        image->node = find_id(lxb_dom_interface_node(document.html), image_id);
    CHECK(layout_build(&layout, budget, &document, &sheet, NULL,
                       image != NULL ? &images : NULL, width));
    CHECK(tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, (size_t) (width * height))
          && tile_cache_render_frame(&cache, 0, width, height, NULL));
    tile_cache_destroy(&cache);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0u);
    return 0;
}

/* `background-size: cover` crops around the position given in its own
   property, not always from the left. */
static int test_cover_background_position(Budget *budget)
{
    static unsigned char pixels[] = {
        255,0,0,255, 0,255,0,255, 0,0,255,255
    };
    static const struct { const char *position; uint16_t color; } cases[] = {
        {"0 0", 0xf800}, {"center", 0x07e0}, {"50% 50%", 0x07e0},
        {"right center", 0x001f}, {"center right", 0x001f}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char page[512];
        int length = snprintf(page, sizeof(page),
            "<!doctype html><style>body{margin:0}#box{width:32px;height:32px;"
            "background-image:url(https://example.test/a.png);"
            "background-size:cover;background-position:%s}</style>"
            "<div id=box></div>", cases[i].position);
        CHECK(length > 0 && (size_t) length < sizeof(page));
        ImageResource image = {
            .pixels = pixels, .width = 3, .height = 1, .is_background = true
        };
        uint16_t frame[64u * 64u];
        CHECK(paint_page(budget, page, "box", &image, frame, 64, 64) == 0);
        CHECK(frame[16u * 64u + 16u] == cases[i].color);
    }
    return 0;
}

/* CSS Backgrounds 3, 6.1: a shadow is clipped inside the border box, which
   shows when the box has no background of its own. */
static int test_shadow_outside_transparent_box(Budget *budget)
{
    static const char *const shadows[] = {
        "0 0 0 4px #000", "0 0 4px 2px #000", "3px 3px 0 0 #000",
        "0 0 0 4px #000;border-radius:8px"
    };
    for (size_t i = 0; i < sizeof(shadows) / sizeof(shadows[0]); i++) {
        char page[512];
        int length = snprintf(page, sizeof(page),
            "<!doctype html><style>html,body{margin:0;background:#fff}"
            "#box{position:absolute;left:16px;top:16px;width:32px;"
            "height:32px;box-shadow:%s}</style><div id=box></div>",
            shadows[i]);
        CHECK(length > 0 && (size_t) length < sizeof(page));
        uint16_t frame[64u * 64u];
        CHECK(paint_page(budget, page, NULL, NULL, frame, 64, 64) == 0);
        CHECK(frame[32u * 64u + 32u] == 0xffff
              && frame[18u * 64u + 32u] == 0xffff
              && frame[32u * 64u + 46u] == 0xffff);
        CHECK(frame[32u * 64u + 49u] != 0xffff);
    }
    return 0;
}

/* The nearest screen colour, so that a grey stays grey: cutting the low bits
   leaves green a step above red and blue. */
static int test_solid_color_rounding(Budget *budget)
{
    for (unsigned value = 0; value < 256u; value++) {
        int five = tilefinch_rgb565_round_u8(value, 0, 0) >> 11;
        int six = tilefinch_rgb565_round_u8(0, value, 0) >> 5;
        int five_error = abs((five << 3 | five >> 2) - (int) value);
        int six_error = abs((six << 2 | six >> 4) - (int) value);
        for (int code = 0; code < 64; code++) {
            CHECK(code >= 32 || five_error
                  <= abs((code << 3 | code >> 2) - (int) value));
            CHECK(six_error <= abs((code << 2 | code >> 4) - (int) value));
        }
    }
    uint16_t frame[16u * 16u];
    CHECK(paint_page(budget, "<!doctype html><style>html,body{margin:0;"
                     "background:#eaecf0}i{position:absolute;left:4px;top:4px;"
                     "width:4px;height:4px;border:2px solid #eaecf0;"
                     "background:#000}</style><i></i>", NULL, NULL, frame,
                     16, 16) == 0);
    /* Each part is nearer one step below its top bits. */
    uint16_t expected = tilefinch_rgb565_round_u8(0xea, 0xec, 0xf0);
    CHECK(expected == (28u << 11 | 58u << 5 | 29u));
    /* A background and a border of one colour match. */
    CHECK(frame[0] == expected && frame[5u * 16u + 5u] == expected);
    return 0;
}

/* Inset shadows: an offset paints the sides it uncovers (the underline of a
   selected tab), a blur fades in from every edge, and an inline box draws
   its own. */
static int test_inset_shadows(Budget *budget)
{
    enum { SIZE = 48 };
    uint16_t frame[SIZE * SIZE];
    const uint16_t white = 0xffff;
    const uint16_t red = tilefinch_rgb565_round_u8(255, 0, 0);
    CHECK(paint_page(budget, "<!doctype html><style>html,body{margin:0;"
                     "background:#fff}i{position:absolute;left:8px;top:8px;"
                     "width:32px;height:32px;"
                     "box-shadow:inset 0 -3px red}</style><i></i>",
                     NULL, NULL, frame, SIZE, SIZE) == 0);
    CHECK(frame[39 * SIZE + 20] == red && frame[37 * SIZE + 20] == red);
    CHECK(frame[36 * SIZE + 20] == white && frame[40 * SIZE + 20] == white
          && frame[8 * SIZE + 20] == white && frame[20 * SIZE + 8] == white);
    CHECK(paint_page(budget, "<!doctype html><style>html,body{margin:0;"
                     "background:#fff}i{position:absolute;left:8px;top:8px;"
                     "width:32px;height:32px;"
                     "box-shadow:inset 0 0 8px #000}</style><i></i>",
                     NULL, NULL, frame, SIZE, SIZE) == 0);
    unsigned edge = frame[24 * SIZE + 8] >> 11;
    unsigned nearer = frame[24 * SIZE + 11] >> 11;
    CHECK(edge < 24u && edge < nearer && nearer < 31u);
    CHECK(frame[24 * SIZE + 24] == white && frame[24 * SIZE + 7] == white);
    CHECK(paint_page(budget, "<!doctype html><style>html,body{margin:0;"
                     "background:#fff}span{font-size:16px;padding:0 9px;"
                     "box-shadow:inset 0 -2px red}</style><span>a</span>",
                     NULL, NULL, frame, SIZE, SIZE) == 0);
    unsigned rows = 0;
    for (int y = 0; y < SIZE; y++) rows += frame[y * SIZE + 4] == red;
    CHECK(rows == 2u);
    return 0;
}

static int test_shadow_offset_visual_clone(Budget *budget)
{
    DrawCommand shadow = {.type=DRAW_SHADOW_RECT,
        .image_fit=LAYOUT_SHADOW_OUTSIDE_BOX,.x=8,.y=8,.width=32,.height=32,
        .scale=4,.radius=4,.opacity_scale=256};
    draw_command_set_shadow_offset(&shadow,6,-8);
    LayoutDocument source = {.budget=budget,.commands=&shadow,.count=1,
        .capacity=1,.width=96,.scroll_width=96,.height=96};
    CHECK(viewport_context_init(&source.viewport,96,96,48,48));
    LayoutDocument visual = {0};
    CHECK(layout_clone_visual(&visual,&source));
    CHECK((int16_t)visual.commands[0].text_length==3
          && (int16_t)(visual.commands[0].text_length>>16)==-4);
    layout_destroy(&visual);
    CHECK(budget->current==0u);
    return 0;
}

static int test_scrolled_gradient_uses_current_geometry(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;background:#fff}"
        "#scroll{width:96px;height:54px;overflow:auto}"
        ".strip{width:220px;height:36px;"
        "background-image:linear-gradient(112deg,#222,#f80,#3af)}"
        "</style><div id=scroll><div class=strip></div></div>";
    enum { WIDTH = 120, HEIGHT = 72, PIXELS = WIDTH * HEIGHT };
    uint16_t warm_pixels[PIXELS], cold_pixels[PIXELS];
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache warm = {0}, cold = {0};
    CHECK(document_parse(&document, budget, page, sizeof(page) - 1u, 32u)
          && stylesheet_build(&sheet, budget, &document, WIDTH)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, WIDTH));
    lxb_dom_node_t *scroller =
        find_id(lxb_dom_interface_node(document.html), "scroll");
    CHECK(layout_scroll_node(&layout, scroller, 8, 0)
          && tile_cache_init(&warm, budget, &layout, 4)
          && tile_cache_set_frame(&warm, warm_pixels, PIXELS)
          && tile_cache_render_frame(&warm, 0, WIDTH, HEIGHT, NULL)
          && warm.gradient_lut_builds != 0);
    CHECK(layout_scroll_node(&layout, scroller, 64, 0)
          && layout_box_for_node(&layout, scroller)->scroll_x == 64
          && tile_cache_render_frame(&warm, 0, WIDTH, HEIGHT, NULL)
          && tile_cache_init(&cold, budget, &layout, 4)
          && tile_cache_set_frame(&cold, cold_pixels, PIXELS)
          && tile_cache_render_frame(&cold, 0, WIDTH, HEIGHT, NULL)
          && memcmp(warm_pixels, cold_pixels, sizeof(warm_pixels)) == 0);
    tile_cache_destroy(&cold);
    tile_cache_destroy(&warm);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0u);
    return 0;
}

static int test_backdrop_blur_and_nested_polygon_clips(Budget *budget)
{
    enum { SIZE = 48 };
    uint16_t frame[SIZE * SIZE];
    const uint16_t white = 0xffff;
    const uint16_t red = tilefinch_rgb565_round_u8(255, 0, 0);
    /* Backdrop blur clipped by a polygon reads unclipped backdrop pixels
       and writes only inside the polygon, never darkening to black. */
    CHECK(paint_page(budget,
                     "<!doctype html><style>html,body{margin:0;background:#fff}"
                     "#b{position:absolute;left:8px;top:8px;width:32px;height:32px;"
                     "backdrop-filter:blur(2px);"
                     "clip-path:polygon(50% 0%,100% 50%,50% 100%,0% 50%)}"
                     "</style><div id=b></div>",
                     NULL, NULL, frame, SIZE, SIZE) == 0);
    CHECK(frame[24 * SIZE + 24] == white);
    CHECK(frame[12 * SIZE + 24] == white);
    /* Deeply nested concave polygon clips stay bounded and keep clip_pass_run
       synchronized with render_rasterize_command past the run cap. */
    CHECK(paint_page(budget,
                     "<!doctype html><style>html,body{margin:0;background:#fff}"
                     ".c{position:absolute;left:0;top:0;width:48px;height:48px;"
                     "clip-path:polygon(0 0,100% 0,100% 100%,75% 100%,50% 25%,"
                     "25% 100%,0 100%)}"
                     "#in{width:48px;height:48px;background:#ff0000}</style>"
                     "<div class=c><div class=c><div class=c><div class=c>"
                     "<div class=c><div class=c><div class=c>"
                     "<div id=in></div></div></div></div></div></div></div></div>",
                     NULL, NULL, frame, SIZE, SIZE) == 0);
    /* Top band (y=4, x=24) is inside the concave arch; bottom-middle notch
       (y=40, x=24) is outside it; left leg (y=40, x=4) is inside it. */
    CHECK(frame[4 * SIZE + 24] == red);
    CHECK(frame[40 * SIZE + 4] == red);
    CHECK(frame[40 * SIZE + 24] == white);
    return 0;
}

int main(int argc, char **argv)
{
    CHECK(test_clip_shapes() == 0);
    CHECK(test_clip_outlines() == 0);
    CHECK(test_overflow_clip_geometry() == 0);
    Budget budget;
    budget_init(&budget, 16u * MIB);
    budget_install_lexbor(&budget);
    if (argc == 2 && strcmp(argv[1], "--scroll-gradient-only") == 0)
        return test_scrolled_gradient_uses_current_geometry(&budget);
    CHECK(test_scrolled_gradient_uses_current_geometry(&budget) == 0);
    if(argc==2 && strcmp(argv[1],"--shadow-scale-only")==0)
        return test_shadow_offset_visual_clone(&budget);
    CHECK(test_shadow_offset_visual_clone(&budget)==0);
    CHECK(test_inset_shadows(&budget) == 0);
    CHECK(test_backdrop_blur_and_nested_polygon_clips(&budget) == 0);
    CHECK(test_cover_background_position(&budget) == 0);
    CHECK(test_shadow_outside_transparent_box(&budget) == 0);
    CHECK(test_solid_color_rounding(&budget) == 0);
    CHECK(test_enlarged_photo_and_transparent_card(&budget,
        argc == 2 && strcmp(argv[1], "--photo-only") == 0)==0);
    if (argc == 2) return 0;
    CHECK(test_svg_default_aspect_ratio(&budget) == 0);
    CHECK(test_scaled_background_geometry(&budget) == 0);
    CHECK(test_gradient_mask_paint(&budget) == 0);
    puts("SVG aspect ratio and transformed background geometry passed");
    return 0;
}

/* Reduced from a survey of captured sites compared with Chromium: text
   breaking, borrowed glyphs, small layout rules, per-line inline boxes,
   turned and mirrored pictures and stroked text. */

static size_t survey_fills(const LayoutDocument *layout, uint32_t color,
                           const DrawCommand **found, size_t capacity)
{
    size_t count = 0;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_FILL_RECT || command->color != color
            || command->width <= 0 || command->height <= 0
            || command->opacity_scale == 0) continue;
        if (count < capacity) found[count] = command;
        count++;
    }
    return count;
}

/* The last visible picture command of `image`. */
static const DrawCommand *survey_picture(const LayoutDocument *layout,
                                         const ImageResource *image)
{
    const DrawCommand *found = NULL;
    for (size_t i = 0; i < layout->count; i++)
        if (layout->commands[i].type == DRAW_IMAGE
            && layout->commands[i].image == image)
            found = &layout->commands[i];
    return found;
}

/* Lays the page out again with one 2 by 1 picture (red, then blue) for the
   element `id`. */
static bool survey_layout_picture(ParityPage *page, const char *id,
                                  ImageResource *image)
{
    static unsigned char pixels[] = {255, 0, 0, 255, 0, 0, 255, 255};
    *image = (ImageResource) {
        .node = find_id(lxb_dom_interface_node(page->document.html), id),
        .pixels = pixels, .width = 2, .height = 1
    };
    ImageResources images = {.items = image, .count = 1};
    layout_destroy(&page->layout);
    page->layout_ready = layout_build(&page->layout, &page->budget,
        &page->document, &page->sheet, NULL, &images, 480);
    return page->layout_ready && image->node != NULL;
}

static int test_survey_text_breaks(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font-size:14px}"
        ".narrow{width:60px}.min{width:min-content}"
        ".ruler{display:inline-block}</style>"
        "<div class=narrow>first-second</div>"
        "<div style='width:75px'>third\xe2\x80\x94" "fourth</div>"
        "<div class=narrow>ninth\xe2\x80\x94" "tenth</div>"
        "<div class=narrow><a href=#>fifth-</a><a href=#>sixth</a></div>"
        "<div id=min class=min>seventh-eight</div>"
        "<div><span id=ruler class=ruler>seventh-</span></div>"
        "<div style='font-size:0'>vanished"
        "<b id=kept style='font-size:14px'>kept</b></div>"));
    const DrawCommand *first = text_command(&page.layout, "first-");
    const DrawCommand *second = text_command(&page.layout, "second");
    const DrawCommand *third = text_command(&page.layout, "third");
    const DrawCommand *fourth = text_command(&page.layout, "fourth");
    CHECK(first != NULL && second != NULL && second->x == first->x
          && second->y > first->y);
    CHECK(third != NULL && fourth != NULL && fourth->x == third->x
          && fourth->y > third->y);
    /* A dash that fits ends the line; one that does not starts the next. */
    const DrawCommand *ninth = text_command(&page.layout, "ninth");
    const DrawCommand *dashes[2] = {NULL, NULL};
    size_t dash_count = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type == DRAW_TEXT && command->text_length == 3
            && memcmp(command->text, "\xe2\x80\x94", 3) == 0
            && dash_count < 2) dashes[dash_count++] = command;
    }
    CHECK(ninth != NULL && dash_count == 2
          && dashes[0]->y == third->y
          && dashes[0]->x == third->x + third->width
          && dashes[1]->x == ninth->x && dashes[1]->y > ninth->y);
    const DrawCommand *fifth = text_command(&page.layout, "fifth-");
    const DrawCommand *sixth = text_command(&page.layout, "sixth");
    CHECK(fifth != NULL && sixth != NULL && sixth->x == fifth->x
          && sixth->y > fifth->y);
    const LayoutNodeBox *minimum = parity_box(&page, "min");
    const LayoutNodeBox *ruler = parity_box(&page, "ruler");
    CHECK(minimum != NULL && ruler != NULL && ruler->width > 0
          && minimum->width == ruler->width);
    const DrawCommand *vanished = text_command(&page.layout, "vanished");
    const DrawCommand *kept = text_command(&page.layout, "kept");
    CHECK((vanished == NULL || vanished->width == 0
           || vanished->opacity_scale == 0)
          && kept != NULL && kept->x == 0 && kept->width > 0);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A web font without a character borrows it from a built-in face, for the
   width and for the glyph. */
static int test_survey_web_font_borrows_glyphs(void)
{
    static const unsigned wanted[] = {0x2713, 0x2192, 0x25b6, 0x2605, 0x416};
    Budget budget;
    budget_init(&budget, 16u * MIB);
    FontSet fonts = {0};
    CHECK(font_set_load(&fonts, &budget, TILEFINCH_TEST_SANS_FONT,
        TILEFINCH_TEST_SERIF_FONT, TILEFINCH_TEST_SANS_ITALIC_FONT,
        TILEFINCH_TEST_SANS_BOLD_FONT, TILEFINCH_TEST_SERIF_BOLD_FONT,
        TILEFINCH_TEST_METRIC_SANS_FONT, TILEFINCH_TEST_METRIC_SANS_BOLD_FONT,
        2 * MIB));
    font_set_publish(&fonts);
    const FontFace *sources[] = {
        &fonts.serif, &fonts.metric_sans, &fonts.sans_bold, &fonts.serif_bold
    };
    const FontFace *source = NULL;
    unsigned codepoint = 0;
    for (size_t s = 0; source == NULL && s < 4; s++)
        for (size_t i = 0; source == NULL && i < 5; i++)
            if (!font_face_has_codepoint(sources[s], wanted[i])
                && font_face_has_codepoint(&fonts.sans, wanted[i])) {
                source = sources[s];
                codepoint = wanted[i];
            }
    CHECK(source != NULL);
    FontFace web = {0};
    CHECK(font_face_load_encoded(&web, &budget, source->data,
                                 source->data_length, 2 * MIB));
    char text[4];
    size_t length = 0;
    if (codepoint < 0x800u) {
        text[length++] = (char) (0xc0u | codepoint >> 6);
    } else {
        text[length++] = (char) (0xe0u | codepoint >> 12);
        text[length++] = (char) (0x80u | (codepoint >> 6 & 63u));
    }
    text[length++] = (char) (0x80u | (codepoint & 63u));
    int lent = font_text_width_at_size_fixed(&fonts.metric_sans, text, length,
                                             20 * 64, false);
    if (!font_face_has_codepoint(&fonts.metric_sans, codepoint))
        lent = font_text_width_at_size_fixed(&fonts.sans, text, length,
                                             20 * 64, false);
    CHECK(lent > 0
          && font_text_width_at_size_fixed(&web, text, length, 20 * 64,
                                           false) == lent);
    font_face_destroy(&web);
    font_set_publish(NULL);
    font_set_destroy(&fonts);
    CHECK(budget.current == 0);
    return 0;
}

static int test_survey_box_rules(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font-size:14px}"
        ":root{--edge:currentcolor}"
        "#current{color:#102030;border-left:4px solid var(--edge);"
        "border-top:0;width:40px;height:20px}"
        "#line{width:100px;height:40px;background:"
        "linear-gradient(#405060,#405060) 0 100%/100% 2px no-repeat}"
        "#grid{display:grid;grid-template-columns:min-content min-content;"
        "width:400px}#grid a{padding:0 10px;min-width:28px;"
        "white-space:nowrap}#columns{display:inline-grid;"
        "grid-auto-flow:column}#columns i{display:block;width:20px;"
        "height:10px}#host{position:relative;display:flex;"
        "padding:10px 0 30px}#host b{display:block;height:20px}"
        "#pinned{position:absolute;bottom:0;left:0;width:10px;"
        "height:5px}</style><div id=current></div><div id=line></div>"
        "<div id=grid><a id=cell>Learn more</a><a id=rest>Shop now</a></div>"
        "<span id=ruler style='display:inline-block'>Learn more</span>"
        "<div><div id=columns><i></i><i></i><i></i></div></div>"
        "<div id=host><b></b><div id=pinned></div></div>"
        "<div style='float:left' id=wide><select id=pick><option>A</option>"
        "<option>A much longer option</option></select></div>"
        "<div style='float:left' id=slim><select><option>A</option></select>"
        "</div>"));
    const DrawCommand *edge[2] = {NULL, NULL};
    CHECK(survey_fills(&page.layout, 0x102030, edge, 2) == 1
          && edge[0]->x == 0 && edge[0]->width == 4);
    const DrawCommand *line = NULL;
    const LayoutNodeBox *line_box = parity_box(&page, "line");
    for (size_t i = 0; i < page.layout.count; i++) {
        size_t slot = 0;
        if (draw_command_fill_gradient(&page.layout.commands[i], &slot))
            line = &page.layout.commands[i];
    }
    if (line == NULL)
        (void) survey_fills(&page.layout, 0x405060, &line, 1);
    CHECK(line != NULL && line_box != NULL && line->height == 2
          && line->width == 100 && line->y == line_box->y + 38);
    const LayoutNodeBox *cell = parity_box(&page, "cell");
    const LayoutNodeBox *rest = parity_box(&page, "rest");
    const LayoutNodeBox *ruler = parity_box(&page, "ruler");
    CHECK(cell != NULL && rest != NULL && ruler != NULL
          && cell->width == ruler->width + 20 && rest->x == cell->width);
    const LayoutNodeBox *columns = parity_box(&page, "columns");
    CHECK(columns != NULL && columns->width == 60 && columns->height == 10);
    const LayoutNodeBox *host = parity_box(&page, "host");
    const LayoutNodeBox *pinned = parity_box(&page, "pinned");
    CHECK(host != NULL && pinned != NULL && host->height == 60
          && pinned->y == host->y + 55);
    const LayoutNodeBox *wide = parity_box(&page, "wide");
    const LayoutNodeBox *slim = parity_box(&page, "slim");
    CHECK(wide != NULL && slim != NULL && wide->width > slim->width + 60);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* The alternative text of a missing picture wraps inside its box. */
static int test_survey_alt_text_wraps(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}</style>"
        "<img id=gone src=gone.png width=120 height=90 "
        "alt='several words that need more than one line'>"));
    const LayoutNodeBox *box = parity_box(&page, "gone");
    unsigned lines = 0;
    int previous = -1;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type != DRAW_TEXT || command->text_length == 0) continue;
        CHECK(box != NULL && command->x >= box->x
              && command->x + command->width <= box->x + box->width
              && command->y >= box->y
              && command->y + command->height <= box->y + box->height);
        if (command->y != previous) lines++;
        previous = command->y;
    }
    CHECK(lines >= 2);
    CHECK(parity_page_destroy(&page));
    /* The label over a missing product photo must remain legible. A caption
       below a second photo and a hidden overlay do not displace its alt. */
    CHECK(parity_page_load(&page,
        "<!doctype html><style>div{position:relative}img{display:block}"
        "span{position:absolute;top:2px;left:8px}</style>"
        "<div><img width=144 height=80 src=a alt=product><span>Sale</span></div>"
        "<div><img width=144 height=80 src=b alt=visible>"
        "<span style='visibility:hidden'>Hidden</span>Caption</div>"
        "<div><img width=210 src=c alt='long image description'>"
        "<span>Deal</span></div>"));
    unsigned suppressed = 0, visible = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *c = &page.layout.commands[i];
        if (c->type != DRAW_TEXT || !(c->radius & LAYOUT_TEXT_IMAGE_ALT)) continue;
        if (c->opacity_scale == 0) suppressed++;
        if (c->opacity_scale != 0 && c->text[0] == 'v') visible++;
    }
    CHECK(suppressed == 4 && visible == 1);
    CHECK(parity_page_destroy(&page));
    /* Inherited text-shadow must not leave ghost ink or split wrapped alt
       words so that only one word retires on overlay collision. */
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{text-shadow:1px 1px #000}"
        "div{position:relative}img{display:block}"
        "span{position:absolute;top:2px;left:8px}</style>"
        "<div><img width=210 src=c alt='shadowed wrapped description'>"
        "<span>Deal</span></div>"));
    unsigned shadow_suppressed = 0, shadow_visible = 0, shadow_alt_shadows = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *c = &page.layout.commands[i];
        if (c->type != DRAW_TEXT) continue;
        if (c->radius & LAYOUT_TEXT_IMAGE_ALT) {
            if (c->opacity_scale == 0) shadow_suppressed++;
            else shadow_visible++;
        } else if (draw_command_is_text_shadow(c)
                   && strcmp(c->text, "Deal") != 0) {
            shadow_alt_shadows++;
        }
    }
    CHECK(shadow_suppressed == 3 && shadow_visible == 0
          && shadow_alt_shadows == 0);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* An inline box with no content still paints its border, as tall as its
   font's content area. */
static int test_survey_empty_inline_box(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font-size:14px}"
        ".empty{border-left:1px solid #334455;margin:0 5px}</style>"
        "<div>left<span class=empty></span>right</div>"));
    FontSet fonts = {0};
    CHECK(font_set_load(&fonts, &page.budget, TILEFINCH_TEST_SANS_FONT,
        TILEFINCH_TEST_SERIF_FONT, TILEFINCH_TEST_SANS_ITALIC_FONT,
        TILEFINCH_TEST_SANS_BOLD_FONT, TILEFINCH_TEST_SERIF_BOLD_FONT,
        TILEFINCH_TEST_METRIC_SANS_FONT, TILEFINCH_TEST_METRIC_SANS_BOLD_FONT,
        2 * MIB));
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, &fonts, NULL, 480);
    CHECK(page.layout_ready);
    const DrawCommand *left = text_command(&page.layout, "left");
    const DrawCommand *right = text_command(&page.layout, "right");
    const DrawCommand *rule = NULL;
    CHECK(survey_fills(&page.layout, 0x334455, &rule, 1) == 1
          && left != NULL && right != NULL && rule->width == 1
          && rule->height >= 14 && rule->height <= 20
          && rule->x >= left->x + left->width && rule->x < right->x);
    layout_destroy(&page.layout);
    page.layout_ready = false;
    font_set_destroy(&fonts);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_survey_inline_boxes(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font-size:14px}"
        ".w{width:120px}.u{border-bottom:2px solid #112233}"
        ".g{background:linear-gradient(#223344,#223344) 0 100%/100% 3px "
        "no-repeat}"
        ".label:before{content:'NEW';background:#445566;padding:0 4px;"
        "border-left:3px solid #778899}.zero{display:inline-block;width:0;border-left:4px solid #556677;"
        "height:10px}.edge{padding-left:30px;background:#667788}</style>"
        "<div class=w>aa <a class=u>underlined words over lines</a></div>"
        "<div class=w>aa <a class=g>gradient words over lines</a></div>"
        "<div class=label>text</div>"
        "<div>x<span id=zero class=zero></span><b id=after>y</b></div>"
        "<div class=w>filling words <a class=edge>wrapped</a></div>"));
    const DrawCommand *found[8] = {NULL};
    /* One rule under each line of the link, never one across them all. */
    size_t count = survey_fills(&page.layout, 0x112233, found, 8);
    CHECK(count >= 2 && count <= 8);
    for (size_t i = 0; i < count; i++)
        CHECK(found[i]->height == 2 && found[i]->width <= 120
              && (i == 0 || found[i]->y > found[i - 1]->y));
    unsigned ramps = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        size_t slot = 0;
        if (!draw_command_fill_gradient(command, &slot)
            && !(command->type == DRAW_FILL_RECT
                 && command->color == 0x223344)) continue;
        if (command->width <= 0) continue;
        CHECK(command->height == 3 && command->width <= 120);
        ramps++;
    }
    CHECK(ramps >= 2);
    /* A generated label in a block hugs its own text. */
    const DrawCommand *label = text_command(&page.layout, "NEW");
    CHECK(survey_fills(&page.layout, 0x445566, found, 8) == 1
          && label != NULL && found[0]->x <= label->x - 4
          && found[0]->x + found[0]->width == label->x + label->width + 4);
    CHECK(survey_fills(&page.layout, 0x778899, found, 8) == 1
          && found[0]->x == 0 && found[0]->width == 3 && label->x == 7);
    const LayoutNodeBox *zero = parity_box(&page, "zero");
    CHECK(zero != NULL && zero->width == 4);
    /* The left padding wraps with the first word. */
    const DrawCommand *wrapped = text_command(&page.layout, "wrapped");
    CHECK(wrapped != NULL && wrapped->x == 30
          && survey_fills(&page.layout, 0x667788, found, 8) == 1
          && found[0]->x == 0 && found[0]->y <= wrapped->y
          && found[0]->width == wrapped->width + 30);
    CHECK(parity_page_destroy(&page));

    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font-size:14px}"
        "a{position:relative}a:after{content:'';position:absolute;left:0;"
        "right:0;bottom:-2px;height:2px;background:#101112}"
        "#tall{position:relative;width:50px}#tall p{margin:0;height:80px}"
        "#tall i:before{content:'';position:absolute;left:0;top:50%;"
        "width:9px;height:4px;background:#202122}.o{opacity:.5}.h{opacity:0}</style>"
        "<div>before <a id=link href=#>link</a></div>"
        "<div id=tall><i></i><p></p></div>"
        "<div><span class=o>faded</span> <span class=h>gone</span></div>"));
    const DrawCommand *link = text_command(&page.layout, "link");
    CHECK(survey_fills(&page.layout, 0x101112, found, 8) == 1
          && link != NULL && found[0]->x == link->x
          && found[0]->width == link->width && found[0]->y > link->y);
    const LayoutNodeBox *tall = parity_box(&page, "tall");
    CHECK(survey_fills(&page.layout, 0x202122, found, 8) == 1
          && tall != NULL && tall->height == 80
          && found[0]->y == tall->y + 40);
    const DrawCommand *faded = text_command(&page.layout, "faded");
    const DrawCommand *gone = text_command(&page.layout, "gone");
    CHECK(faded != NULL && faded->opacity_scale >= 126
          && faded->opacity_scale <= 130
          && gone != NULL && gone->opacity_scale == 0);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_survey_turned_pictures(void)
{
    static const struct {
        const char *transform;
        unsigned turn;
        bool mirrored;
        /* Where the red half lies in the 16 by 8 box's painted place. */
        int red_x, red_y, blue_x, blue_y;
    } cases[] = {
        {"transform:none", 0, false, 26, 28, 38, 28},
        {"transform:rotate(90deg)", 1, false, 32, 22, 32, 34},
        {"transform:rotate(180deg)", 2, false, 38, 28, 26, 28},
        {"transform:rotateZ(-90deg)", 3, false, 32, 34, 32, 22},
        {"rotate:90deg", 1, false, 32, 22, 32, 34},
        {"transform:scaleX(-1)", 0, true, 38, 28, 26, 28},
        {"transform:scale(-1,1)", 0, true, 38, 28, 26, 28},
        {"scale:-1 1", 0, true, 38, 28, 26, 28},
        {"transform:rotateY(180deg)", 0, true, 38, 28, 26, 28},
        {"transform:scaleY(-1)", 2, true, 26, 28, 38, 28},
        {"transform:rotateX(180deg)", 2, true, 26, 28, 38, 28},
        {"transform:rotate(90deg) scaleX(-1)", 1, true, 32, 34, 32, 22},
        {"transform:scaleX(-1) rotate(90deg)", 3, true, 32, 22, 32, 34},
        {"transform:translateX(0) rotate(90deg) scaleX(1)",
         1, false, 32, 22, 32, 34},
        {"transform:rotateY(360deg);backface-visibility:hidden",
         0, false, 26, 28, 38, 28},
        {"transform:rotateY(180deg);transform-style:preserve-3d",
         0, true, 38, 28, 26, 28},
    };
    static const char *const fits[] = {
        "object-fit:fill", "object-fit:contain", "object-fit:cover"
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (size_t f = 0; f < sizeof(fits) / sizeof(fits[0]); f++) {
            char html[512];
            snprintf(html, sizeof(html),
                "<!doctype html><style>body{margin:24px;font-size:0}"
                "img{width:16px;height:8px;%s;%s}</style>"
                "<img id=p src=p.png>", fits[f], cases[c].transform);
            ParityPage page;
            ImageResource image;
            CHECK(parity_page_load(&page, html)
                  && survey_layout_picture(&page, "p", &image));
            const DrawCommand *picture = survey_picture(&page.layout, &image);
            CHECK(picture != NULL
                  && draw_command_rotation_quadrants(picture)
                      == cases[c].turn
                  && draw_command_image_mirrored(picture)
                      == cases[c].mirrored);
            enum { WIDTH = 480, HEIGHT = 64 };
            static uint16_t frame[WIDTH * HEIGHT];
            TileCache cache = {0};
            CHECK(tile_cache_init(&cache, &page.budget, &page.layout, 2)
                  && tile_cache_set_frame(&cache, frame, WIDTH * HEIGHT)
                  && tile_cache_render_frame(&cache, 0, WIDTH, HEIGHT, NULL));
            CHECK(frame[cases[c].red_y * WIDTH + cases[c].red_x]
                      == test_image_rgb565(0xff0000)
                  && frame[cases[c].blue_y * WIDTH + cases[c].blue_x]
                      == test_image_rgb565(0x0000ff));
            tile_cache_destroy(&cache);
            CHECK(parity_page_destroy(&page));
        }
    }
    return 0;
}

/* A sheet's cell turns with its box, and a picture on a line fades. */
static int test_survey_turned_sprite_and_faded_picture(void)
{
    static const struct {
        const char *transform;
        uint32_t left, right;
    } cases[] = {
        {"none", 0x0000ff, 0x00ff00}, {"scaleX(-1)", 0x00ff00, 0x0000ff},
        {"rotate(180deg)", 0x00ff00, 0x0000ff},
        {"scaleY(-1)", 0x0000ff, 0x00ff00}
    };
    /* Four columns: red, blue, green, red. The cell shows the middle two. */
    unsigned char sheet[32 * 8 * 4];
    for (size_t i = 0; i < 32u * 8u; i++) {
        size_t column = i % 32u / 8u;
        sheet[i * 4u] = column == 0 || column == 3 ? 255 : 0;
        sheet[i * 4u + 1u] = column == 2 ? 255 : 0;
        sheet[i * 4u + 2u] = column == 1 ? 255 : 0;
        sheet[i * 4u + 3u] = 255;
    }
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        char html[384];
        snprintf(html, sizeof(html),
            "<!doctype html><style>body{margin:8px}#s{width:16px;height:8px;"
            "background:url(sheet.png) -8px 0 no-repeat;transform:%s}"
            "</style><div id=s></div>", cases[c].transform);
        ParityPage page;
        CHECK(parity_page_load(&page, html));
        ImageResource image = {
            .node = find_id(lxb_dom_interface_node(page.document.html), "s"),
            .is_background = true, .pixels = sheet, .width = 32, .height = 8
        };
        ImageResources images = {.items = &image, .count = 1};
        layout_destroy(&page.layout);
        page.layout_ready = layout_build(&page.layout, &page.budget,
            &page.document, &page.sheet, NULL, &images, 480);
        CHECK(page.layout_ready);
        enum { WIDTH = 480, HEIGHT = 24 };
        static uint16_t frame[WIDTH * HEIGHT];
        TileCache cache = {0};
        CHECK(tile_cache_init(&cache, &page.budget, &page.layout, 2)
              && tile_cache_set_frame(&cache, frame, WIDTH * HEIGHT)
              && tile_cache_render_frame(&cache, 0, WIDTH, HEIGHT, NULL));
        CHECK(frame[12 * WIDTH + 12] == test_image_rgb565(cases[c].left)
              && frame[12 * WIDTH + 20] == test_image_rgb565(cases[c].right));
        tile_cache_destroy(&cache);
        CHECK(parity_page_destroy(&page));
    }
    ParityPage page;
    ImageResource image;
    CHECK(parity_page_load(&page,
        "<!doctype html><body>line <img id=p src=p.png width=16 height=8 "
        "style='opacity:.5'>")
        && survey_layout_picture(&page, "p", &image));
    const DrawCommand *picture = survey_picture(&page.layout, &image);
    CHECK(picture != NULL && picture->opacity_scale >= 126
          && picture->opacity_scale <= 130);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A picture turned by any angle; its box reports the turned bounds. */
static int test_survey_rotated_picture(void)
{
    unsigned char pixels[16 * 16 * 4];
    for (size_t i = 0; i < 16u * 16u; i++) {
        pixels[i * 4u] = 0;
        pixels[i * 4u + 1u] = i < 128u ? 0 : 255;
        pixels[i * 4u + 2u] = i < 128u ? 255 : 0;
        pixels[i * 4u + 3u] = 255;
    }
    ParityPage page;
    ImageResource image;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:8px}img{display:block;"
        "transform:rotate(45deg)}</style>"
        "<img id=p src=p.png width=16 height=16>")
        && survey_layout_picture(&page, "p", &image));
    image.pixels = pixels;
    image.width = image.height = 16;
    layout_destroy(&page.layout);
    ImageResources images = {.items = &image, .count = 1};
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, NULL, &images, 480);
    CHECK(page.layout_ready);
    const LayoutNodeBox *box = parity_box(&page, "p");
    CHECK(box != NULL && box->width >= 23 && box->width <= 24
          && box->x <= 5 && box->height == box->width);
    enum { WIDTH = 480, HEIGHT = 40 };
    static uint16_t frame[WIDTH * HEIGHT];
    TileCache cache = {0};
    CHECK(tile_cache_init(&cache, &page.budget, &page.layout, 2)
          && tile_cache_set_frame(&cache, frame, WIDTH * HEIGHT)
          && tile_cache_render_frame(&cache, 0, WIDTH, HEIGHT, NULL));
    /* The upper half now faces the upper right. */
    CHECK(frame[12 * WIDTH + 20] == test_image_rgb565(0x0000ff)
          && frame[16 * WIDTH + 25] == test_image_rgb565(0x0000ff)
          && frame[20 * WIDTH + 12] == test_image_rgb565(0x00ff00)
          && frame[9 * WIDTH + 9] == test_image_rgb565(0xffffff));
    tile_cache_destroy(&cache);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A picture sized to nothing is not drawn, and does not keep a chevron made
   of borders from turning. */
static int test_survey_background_sized_away(void)
{
    ParityPage page;
    ImageResource image;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:8px}#p{width:10px;height:10px;"
        "background:url(sheet.png);background-size:0 0;"
        "border:solid #0d0e0f;border-width:2px 2px 0 0;"
        "transform:rotate(45deg)}</style><div id=p></div>")
        && survey_layout_picture(&page, "p", &image));
    image.is_background = true;
    ImageResources images = {.items = &image, .count = 1};
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, NULL, &images, 480);
    CHECK(page.layout_ready);
    CHECK(survey_picture(&page.layout, &image) == NULL);
    size_t turned = 0;
    for (size_t i = 0; i < page.layout.count; i++)
        turned += page.layout.commands[i].type == DRAW_ROTATED_FILL;
    CHECK(turned == 2);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* An empty icon box stands on its bottom margin edge, whether a color or a
   picture fills it. */
static int test_survey_icon_box_baseline(void)
{
    ParityPage page;
    ImageResource image;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>i{display:inline-block;width:12px;height:12px;"
        "margin:8px}#p{background-image:url(sheet.png)}#c{background:red}"
        "</style><p>ab<i id=p></i><i id=c></i></p>")
        && survey_layout_picture(&page, "p", &image));
    image.is_background = true;
    ImageResources images = {.items = &image, .count = 1};
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, NULL, &images, 480);
    CHECK(page.layout_ready && survey_picture(&page.layout, &image) != NULL);
    const LayoutNodeBox *picture = parity_box(&page, "p");
    const LayoutNodeBox *color = parity_box(&page, "c");
    CHECK(picture != NULL && color != NULL && picture->y == color->y);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Icon styles nudge a box off the baseline by a length or a share of the
   line height. */
static int test_survey_vertical_lengths(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>p{font-size:16px;line-height:20px}"
        "i{display:inline-block;width:8px;height:8px}</style>"
        "<p>ab<i id=flat></i><i id=down style='vertical-align:-3px'></i>"
        "<i id=em style='vertical-align:-.125em'></i>"
        "<i id=part style='vertical-align:25%'></i>"
        "<i id=calc style='vertical-align:calc(.5em - 4px)'></i>"
        "<i id=bad style='vertical-align:7px;vertical-align:baseline'></i>"
        "<span style='vertical-align:6px'>c<i id=held></i></span></p>"));
    const struct { const char *id; int raise; } boxes[] = {
        {"down", -3}, {"em", -2}, {"part", 5}, {"calc", 4}, {"bad", 0},
        {"held", 6}
    };
    const LayoutNodeBox *flat = parity_box(&page, "flat");
    CHECK(flat != NULL);
    for (size_t i = 0; i < sizeof(boxes) / sizeof(boxes[0]); i++) {
        const LayoutNodeBox *box = parity_box(&page, boxes[i].id);
        if (box == NULL || box->y != flat->y - boxes[i].raise)
            fprintf(stderr, "raised box %s\n", boxes[i].id);
        CHECK(box != NULL && box->y == flat->y - boxes[i].raise);
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A shrunk box counts the blanks around an inline element whose own text
   comes after an icon, so its line fits. */
static int test_survey_blanks_beside_icons(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>div{display:inline-block;font-size:16px;"
        "line-height:20px}svg{width:14px;height:14px}</style>"
        "<div id=a><b><svg></svg> <i>Sort</i></b> <i>Popular</i></div><br>"
        "<div id=b><b><i>Sort </i></b><i>Popular</i></div><br>"
        "<div id=c><b>Sort</b><b> <i>Popular</i></b></div><br>"
        "<div id=d>Sort Popular</div>"));
    const LayoutNodeBox *plain = parity_box(&page, "d");
    for (const char *id = "abc"; *id != '\0'; id++) {
        const LayoutNodeBox *box = parity_box(&page, (char[2]) {*id, '\0'});
        CHECK(box != NULL && plain != NULL && box->height < 30
              && box->width >= plain->width);
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Text that goes on after an inline element is measured in its own font,
   not the element's larger one: a shrunk box keeps one line. */
static int test_survey_text_after_larger_word(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>div{display:inline-block;font-size:12px;"
        "line-height:20px}svg{width:14px;height:14px}b{font-size:24px}"
        "</style><div id=a><b><svg></svg><i>So</i></b>Popular</div>"));
    const LayoutNodeBox *box = parity_box(&page, "a");
    CHECK(box != NULL && box->height < 40);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Boxes, links and borders mirror with their element; mirroring twice puts
   everything back. */
static int test_survey_mirrored_boxes(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font-size:14px}"
        ".m{transform:scaleX(-1);width:200px;height:20px;position:relative}"
        "i{position:absolute;display:block;left:10px;top:0;width:30px;"
        "height:10px;background:#0a0b0c;border-left:6px solid #0d0e0f}"
        "</style><div class=m><i id=once></i></div>"
        "<div class=m><div class=m><i id=twice></i></div></div>"));
    const LayoutNodeBox *once = parity_box(&page, "once");
    const LayoutNodeBox *twice = parity_box(&page, "twice");
    CHECK(once != NULL && once->x == 200 - 10 - 36 && once->width == 36);
    CHECK(twice != NULL && twice->x == 10 && twice->width == 36);
    const DrawCommand *edges[2] = {NULL, NULL};
    CHECK(survey_fills(&page.layout, 0x0d0e0f, edges, 2) == 2
          && edges[0]->x == 200 - 10 - 6 && edges[1]->x == 10);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_survey_text_stroke(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font-size:20px;color:#010203}"
        ".s{-webkit-text-stroke:4px #405060}.w{-webkit-text-stroke-width:4px}"
        ".none{-webkit-text-stroke:0}</style>"
        "<div class=s>outline <span>child</span>"
        " <span class=none>plain</span></div><div class=w>current</div>"));
    static const struct {
        const char *text;
        uint32_t color;
        unsigned copies;
    } expected[] = {
        {"outline", 0x405060, 8}, {"child", 0x405060, 8},
        {"plain", 0, 0}, {"current", 0x010203, 8}
    };
    for (size_t e = 0; e < sizeof(expected) / sizeof(expected[0]); e++) {
        size_t length = strlen(expected[e].text);
        const DrawCommand *text = NULL;
        unsigned copies = 0;
        int left = INT_MAX, right = INT_MIN;
        for (size_t i = 0; i < page.layout.count; i++) {
            const DrawCommand *command = &page.layout.commands[i];
            if (command->type != DRAW_TEXT || command->text_length != length
                || memcmp(command->text, expected[e].text, length) != 0)
                continue;
            if (!draw_command_is_text_shadow(command)) {
                text = command;
                continue;
            }
            /* The outline lies under its text. */
            CHECK(text == NULL && command->color == expected[e].color);
            if (command->x < left) left = command->x;
            if (command->x > right) right = command->x;
            copies++;
        }
        CHECK(text != NULL && text->color == 0x010203
              && copies == expected[e].copies);
        if (copies != 0)
            CHECK(left == text->x - 2 && right == text->x + 2);
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* The first text command that is exactly `text`. */
static const DrawCommand *survey_text(const LayoutDocument *layout,
                                      const char *text)
{
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_TEXT
            && command->text_length == strlen(text)
            && memcmp(command->text, text, command->text_length) == 0)
            return command;
    }
    return NULL;
}

/* Markup is no place to break a line: punctuation stays with its word. */
static int test_survey_joined_text(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}div{font:14px Arial;"
        "width:150px}</style>"
        "<div>achieves the totality <a>link</a>, foo</div>"
        "<div>achieves the totality \"<a>quoted</a> foo</div>"
        "<div>achieves the totality <i>em<b>ph</b></i>! foo</div>"));
    static const char *const pairs[][2] = {
        {"link", ","}, {"\"", "quoted"}, {"em", "ph"}, {"ph", "!"}
    };
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        const DrawCommand *left = survey_text(&page.layout, pairs[i][0]);
        const DrawCommand *right = survey_text(&page.layout, pairs[i][1]);
        CHECK(left != NULL && right != NULL && left->y == right->y);
        CHECK(right->x >= left->x + left->width - 1);
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Bullets a rule adds keep their places in a line with Arabic in it, and
   the words around them keep single spaces. */
static int test_survey_generated_bidi(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><meta charset=utf-8><style>body{margin:0}"
        "p{font:14px Arial;width:460px;margin:0}"
        "i{font-style:normal}i::after{content:\" * \"}</style>"
        "<p id=a><i>aaa bbb</i> <i>ccc</i> <i>ddd eee</i></p>"
        "<p id=b><i>aaa bbb</i> <i>\xd8\xa7\xd9\x84\xd8\xb9</i>"
        " <i>ddd eee</i></p>"));
    int gap = -1;
    size_t bullets = 0;
    int bullet_x[6];
    const DrawCommand *left = NULL;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type != DRAW_TEXT) continue;
        if (command->text_length == 1 && command->text[0] == '*') {
            CHECK(bullets < 6);
            bullet_x[bullets++] = command->x;
        }
        if (command->text_length == 3
            && (memcmp(command->text, "aaa", 3) == 0
                || memcmp(command->text, "ddd", 3) == 0)) left = command;
        if (left != NULL && command->text_length == 3
            && (memcmp(command->text, "bbb", 3) == 0
                || memcmp(command->text, "eee", 3) == 0)) {
            int found = command->x - left->x - left->width;
            if (gap < 0) gap = found;
            CHECK(abs(found - gap) <= 1);
            left = NULL;
        }
    }
    CHECK(bullets == 6 && gap >= 2);
    /* The first bullet follows the same words in both paragraphs. */
    CHECK(abs(bullet_x[3] - bullet_x[0]) <= 1);
    CHECK(bullet_x[4] > bullet_x[3] && bullet_x[5] > bullet_x[4]);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A number in a transform may come from calc(). */
static int test_survey_calc_scale(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}#a{--f:.5;width:20px;"
        "height:20px;background:#112233;"
        "transform:scale(calc(1 - var(--f)))}</style><div id=a></div>"));
    const DrawCommand *fill = NULL;
    CHECK(survey_fills(&page.layout, 0x112233, &fill, 1) == 1
          && fill->x == 5 && fill->y == 5 && fill->width == 10
          && fill->height == 10);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Lays the page out again with the application's own faces. */
static bool survey_layout_fonts(ParityPage *page, FontSet *fonts)
{
    if (!font_set_load(fonts, &page->budget,
            TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Latin.ttf",
            TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSerif-Latin.ttf",
            TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Oblique-Latin.ttf",
            TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Bold-Latin.ttf",
            TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSerif-Bold-Latin.ttf",
            TILEFINCH_TEST_SOURCE_DIR "/fonts/TilefinchSans-Regular.ttf",
            TILEFINCH_TEST_SOURCE_DIR "/fonts/TilefinchSans-Bold.ttf",
            2 * MIB)) return false;
    font_set_publish(fonts);
    layout_destroy(&page->layout);
    page->layout_ready = layout_build(&page->layout, &page->budget,
        &page->document, &page->sheet, fonts, NULL, 480);
    return page->layout_ready;
}

/* Built-in families keep the proportions pages are designed against. */
static int test_survey_fallback_families(void)
{
    ParityPage page;
    FontSet fonts;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font-size:16px}"
        "span{display:inline-block}</style>"
        "<span id=arial style='font-family:Arial'>Handgloves mill</span><br>"
        "<span id=sans style='font-family:Nope,sans-serif'>Handgloves mill"
        "</span><br>"
        "<span id=dejavu style='font-family:\"DejaVu Sans\"'>Handgloves mill"
        "</span><br>"
        "<span id=times style='font-family:Times'>Handgloves mill</span><br>"
        "<span id=serif style='font-family:serif'>Handgloves mill</span><br>"
        "<span id=georgia style='font-family:Georgia'>Handgloves mill</span>"
        "<br><span id=thin style='font-family:monospace'>iiii</span><br>"
        "<span id=wide style='font-family:Courier New'>MMMM</span>"));
    CHECK(survey_layout_fonts(&page, &fonts));
    static const char *const ids[] = {"arial", "sans", "dejavu", "times",
        "serif", "georgia", "thin", "wide"};
    int width[8];
    for (size_t i = 0; i < 8; i++) {
        const LayoutNodeBox *box = parity_box(&page, ids[i]);
        CHECK(box != NULL);
        width[i] = box->width;
    }
    CHECK(width[1] == width[0] && width[2] > width[0] + 8);
    CHECK(width[3] == width[4] && width[4] + 4 < width[5]);
    /* Four cells of 0.6em each. */
    CHECK(width[6] == width[7] && abs(width[6] - 38) <= 1);
    layout_destroy(&page.layout);
    page.layout_ready = false;
    font_set_destroy(&fonts);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* `line-height: normal` is the family's own box, rounded part by part. */
static int test_survey_normal_line_height(void)
{
    ParityPage page;
    FontSet fonts;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font-family:Arial}</style>"
        "<div id=a style='font-size:12px'>x</div>"
        "<div id=b style='font-size:14px'>x</div>"
        "<div id=c style='font-size:16px'>x</div>"
        "<div id=d style='font:16px serif'>x</div>"));
    CHECK(survey_layout_fonts(&page, &fonts));
    static const struct { const char *id; int height; } rows[] = {
        {"a", 14}, {"b", 16}, {"c", 18}, {"d", 18}
    };
    for (size_t i = 0; i < 4; i++) {
        const LayoutNodeBox *box = parity_box(&page, rows[i].id);
        CHECK(box != NULL && box->height == rows[i].height);
    }
    layout_destroy(&page.layout);
    page.layout_ready = false;
    font_set_destroy(&fonts);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_survey_struck_text(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>p{margin:0}.old{text-decoration:line-through}"
        ".both{text-decoration:underline line-through}"
        ".off{text-decoration:none}</style>"
        "<p class=old>outer <b>inner</b></p><p><s>gone</s> <del>cut</del> "
        "<ins>added</ins> <s class=off>kept</s> "
        "<span class=both>pair</span></p>"));
    static const struct { const char *text; bool struck, under; } runs[] = {
        {"outer", true, false}, {"inner", true, false}, {"gone", true, false},
        {"cut", true, false}, {"added", false, true}, {"kept", false, false},
        {"pair", true, true}
    };
    for (size_t i = 0; i < sizeof(runs) / sizeof(runs[0]); i++) {
        bool found = false, struck = false, under = false;
        for (size_t c = 0; c < page.layout.count; c++) {
            const DrawCommand *command = &page.layout.commands[c];
            if (command->type != DRAW_TEXT
                || command->text_length < strlen(runs[i].text)
                || memcmp(command->text, runs[i].text,
                          strlen(runs[i].text)) != 0) continue;
            found = true;
            struck |= draw_command_text_is_struck(command);
            under |= draw_command_text_has_underline(command);
        }
        CHECK(found && struck == runs[i].struck && under == runs[i].under);
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_survey_element_defaults(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px Arial}</style>"
        "<h4 id=h4>Heading</h4><h5 id=h5>Heading</h5><kbd id=kbd>k</kbd>"
        "<cite id=cite>c</cite><mark id=mark>m</mark><hr id=hr>"
        "<fieldset id=set><legend>Legend</legend><p id=field>field</p>"
        "</fieldset>"));
    static const struct { const char *id; int size, weight; } heads[] = {
        {"h4", 16, 700}, {"h5", 13, 700}
    };
    lxb_dom_node_t *root = lxb_dom_interface_node(page.document.html);
    lxb_dom_node_t *body = find_id(root, "h4")->parent;
    ComputedStyle parent = style_for_node(&page.sheet, body, NULL);
    for (size_t i = 0; i < 2; i++) {
        ComputedStyle style = style_for_node(
            &page.sheet, find_id(root, heads[i].id), &parent);
        CHECK(style.font_size == heads[i].size
              && style.font_weight == heads[i].weight);
    }
    ComputedStyle style = style_for_node(
        &page.sheet, find_id(root, "kbd"), &parent);
    CHECK(style.font_family == FONT_MONOSPACE);
    style = style_for_node(&page.sheet, find_id(root, "cite"), &parent);
    CHECK(style.font_italic);
    style = style_for_node(&page.sheet, find_id(root, "mark"), &parent);
    CHECK(style.has_background && style.background == 0xffff00);
    const LayoutNodeBox *rule = parity_box(&page, "hr");
    CHECK(rule != NULL && rule->height == 2);
    const LayoutNodeBox *set = parity_box(&page, "set");
    const LayoutNodeBox *field = parity_box(&page, "field");
    CHECK(set != NULL && field != NULL && set->x == 2
          && field->x == set->x + 14);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* An escaped space, quote or digit in an attribute value, and a weight
   from math: the forms design systems emit for their type scale. */
static int test_survey_type_scale_selectors(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>[class*=\\ type-]{color:#010203;"
        "font-weight:clamp(400,var(--weight,400),700)}.type-m{--weight:900}"
        "[data-a=\"x\\\"]y\"]{color:#040506}[data-b=\\31 0]{color:#070809}"
        "#calc{font-weight:calc(300 + 400)}#bad{font-weight:calc(3px + 4px)}"
        "</style><p id=a class='text type-m'>a</p><p id=b data-a='x\"]y'>b</p>"
        "<p id=c data-b=10>c</p><p id=calc>d</p><p id=bad>e</p>"
        "<p id=plain class='type'>f</p>"));
    lxb_dom_node_t *root = lxb_dom_interface_node(page.document.html);
    static const struct { const char *id; uint32_t color; int weight; }
    rows[] = {
        {"a", 0x010203, 700}, {"b", 0x040506, 400}, {"c", 0x070809, 400},
        {"calc", 0, 700}, {"bad", 0, 400}, {"plain", 0, 400}
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        ComputedStyle style = style_for_node(
            &page.sheet, find_id(root, rows[i].id), NULL);
        CHECK(style.color == rows[i].color
              && style.font_weight == rows[i].weight);
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A form control is as wide as its content in any display, and
   `content: unset` takes a pseudo-element away. */
static int test_survey_control_widths(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:14px Arial}"
        "button,input{border:0;padding:0 8px}"
        "div::after{content:'x';display:block;border-bottom:2px solid red}"
        "#gone::after,#none::after{content:unset}#none::after{content:initial}"
        "</style>"
        "<button id=ruler>Label</button>"
        "<button id=block style='display:block'>Label</button>"
        "<button id=flex style='display:flex'>Label</button>"
        "<button id=mid style='display:flex;margin:0 auto'>Label</button>"
        "<button id=full style='display:flex;width:100%'>Label</button>"
        "<input id=input style='display:block'>"
        "<section style='display:grid;width:200px'>"
        "<button id=item style='display:flex'>Label</button></section>"
        "<div id=kept>t</div><div id=gone>t</div><div id=none>t</div>"));
    const LayoutNodeBox *ruler = parity_box(&page, "ruler");
    const LayoutNodeBox *block = parity_box(&page, "block");
    const LayoutNodeBox *flex = parity_box(&page, "flex");
    const LayoutNodeBox *mid = parity_box(&page, "mid");
    const LayoutNodeBox *full = parity_box(&page, "full");
    const LayoutNodeBox *input = parity_box(&page, "input");
    const LayoutNodeBox *item = parity_box(&page, "item");
    CHECK(ruler != NULL && block != NULL && flex != NULL && mid != NULL
          && full != NULL && input != NULL && item != NULL);
    CHECK(abs(block->width - ruler->width) <= 1
          && abs(flex->width - ruler->width) <= 1);
    CHECK(mid->width == flex->width
          && abs(mid->x - (480 - mid->width) / 2) <= 1);
    CHECK(full->width == 480 && input->width < 300 && item->width == 200);
    const LayoutNodeBox *kept = parity_box(&page, "kept");
    const LayoutNodeBox *gone = parity_box(&page, "gone");
    const LayoutNodeBox *none = parity_box(&page, "none");
    CHECK(kept != NULL && gone != NULL && none != NULL
          && gone->height == none->height
          && kept->height >= gone->height + 2);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* The first fill of `color`, {0} without one. */
static DrawCommand survey_fill(const ParityPage *page, uint32_t color)
{
    for (size_t i = 0; i < page->layout.count; i++) {
        const DrawCommand *command = &page->layout.commands[i];
        if (command->type == DRAW_FILL_RECT && command->color == color)
            return *command;
    }
    return (DrawCommand) {0};
}

static bool survey_fill_is(const ParityPage *page, uint32_t color, int x,
                           int y, int width, int height)
{
    DrawCommand fill = survey_fill(page, color);
    bool same = fill.x == x && fill.y == y && fill.width == width
        && fill.height == height;
    if (!same)
        printf("fill %06x: %d,%d %dx%d, want %d,%d %dx%d\n", color, fill.x,
               fill.y, fill.width, fill.height, x, y, width, height);
    return same;
}

/* ::before and ::after are items of columns and grids too, and stay so when
   the container is stretched after it was laid out. */
static int test_survey_generated_items(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}section{width:100px}"
        "section::before,section::after{content:''}b{display:block;height:20px}"
        "#col{display:flex;flex-direction:column;gap:2px}"
        "#col::before{border-top:1px solid #010101;padding-bottom:7px}"
        "#col::after{width:40px;height:3px;background:#020202;"
        "align-self:center}"
        "#sort{display:flex;flex-direction:column}"
        "#sort::before{height:4px;background:#030303;order:1}"
        "#grid{display:grid;grid-template-columns:30px 1fr 10px}"
        "#grid::before{background:#040404}#grid::after{background:#050505}"
        "#row{display:flex}#row::before{border-left:2px solid #060606}"
        "#one{display:grid}#one::after{height:5px;background:#070707}"
        "</style>"
        "<section id=col><b></b></section><section id=sort><b></b></section>"
        "<section id=grid><b></b></section><section id=row><b></b></section>"
        "<section id=one></section>"));
    CHECK(survey_fill_is(&page, 0x010101, 0, 0, 100, 1));
    CHECK(survey_fill_is(&page, 0x020202, 30, 32, 40, 3));
    CHECK(survey_fill_is(&page, 0x030303, 0, 55, 100, 4));
    CHECK(survey_fill_is(&page, 0x040404, 0, 59, 30, 20));
    CHECK(survey_fill_is(&page, 0x050505, 90, 59, 10, 20));
    CHECK(survey_fill_is(&page, 0x060606, 0, 79, 2, 20));
    CHECK(survey_fill_is(&page, 0x070707, 0, 99, 100, 5));
    CHECK(parity_page_destroy(&page));
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}"
        "main{display:flex;width:300px}main>*{flex:0 0 100px}"
        "b{display:block;height:10px}i{display:block;height:90px}"
        ".c{display:flex;flex-direction:column}"
        ".c::after{content:'';height:6px;background:#010101}"
        ".c b{margin-top:auto;background:#020202}"
        ".g{flex-direction:column;display:flex}"
        ".g::after{content:'';height:6px;background:#030303}"
        ".g b{flex:1 0 auto;background:#040404}"
        ".n{display:grid;grid-template-columns:repeat(3,100px)}"
        ".n>div{display:grid}.n>div::before{content:'';background:#050505;"
        "height:4px}.n>p{display:flex;margin:0}.n>p::before{content:'';"
        "width:3px;background:#060606}"
        "</style><main><div class=c><b></b></div><div class=g><b></b></div>"
        "<i></i></main><main class=n><div><b></b><b></b></div><p><b></b></p>"
        "<i></i></main>"));
    CHECK(survey_fill_is(&page, 0x010101, 0, 84, 100, 6));
    CHECK(survey_fill_is(&page, 0x020202, 0, 74, 100, 10));
    CHECK(survey_fill_is(&page, 0x030303, 100, 84, 100, 6));
    CHECK(survey_fill_is(&page, 0x040404, 100, 0, 100, 84));
    CHECK(survey_fill_is(&page, 0x050505, 0, 90, 100, 4));
    CHECK(survey_fill_is(&page, 0x060606, 100, 90, 3, 90));
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* An absolutely positioned pseudo-element without insets starts where its
   text would have: after the content, on its line. */
static int test_survey_static_pseudos(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/20px Arial}"
        "b{vertical-align:top}p{margin:0;position:relative}p::after{content:'';position:absolute;"
        "width:3px;height:8px;margin:2px 0}b{display:inline-block;width:40px;"
        "height:20px}#a{padding:5px}#a::after{background:#010101}"
        "#a::before{content:'';position:absolute;width:2px;height:2px;"
        "background:#020202}#b{text-align:center;width:200px}"
        "#b::after{background:#030303}#c::after{display:block;"
        "background:#040404}#d::after{background:#050505;top:1px;margin:0}"
        "</style><p id=a><b></b></p><p id=b>x<b></b></p><p id=c><b></b></p>"
        "<p id=d><b></b></p>"));
    CHECK(survey_fill_is(&page, 0x010101, 45, 7, 3, 8));
    CHECK(survey_fill_is(&page, 0x020202, 5, 5, 2, 2));
    DrawCommand centered = survey_fill(&page, 0x030303);
    CHECK(centered.y == 32 && centered.x > 120 && centered.x < 130);
    CHECK(survey_fill_is(&page, 0x040404, 0, 72, 3, 8));
    CHECK(survey_fill_is(&page, 0x050505, 40, 71, 3, 8));
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Bare and generated text in a grid is aligned like any other item, also
   within a row that grows to the container's height. */
static int test_survey_grid_text_alignment(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/20px Arial}"
        "div{display:grid;width:200px;height:100px}"
        "#e::before{content:'';width:10px;height:6px;background:#010101}"
        "#f{direction:rtl}</style>"
        "<div id=a style='place-items:center'>aa</div>"
        "<div id=b style='place-items:end'>bb</div>"
        "<div id=c style='align-items:center'>cc</div>"
        "<div id=d>dd</div>"
        "<div id=e style='place-items:center'></div>"
        "<div id=f style='align-items:end'>ff</div>"));
    const DrawCommand *a = survey_text(&page.layout, "aa");
    const DrawCommand *b = survey_text(&page.layout, "bb");
    const DrawCommand *c = survey_text(&page.layout, "cc");
    const DrawCommand *d = survey_text(&page.layout, "dd");
    const DrawCommand *f = survey_text(&page.layout, "ff");
    CHECK(a != NULL && b != NULL && c != NULL && d != NULL && f != NULL);
    int top = d->y - 300;
    CHECK(abs(a->x + a->width / 2 - 100) <= 1 && a->y == 40 + top);
    CHECK(abs(b->x + b->width - 200) <= 1 && b->y == 180 + top);
    CHECK(c->x == 0 && c->y == 240 + top && d->x == 0);
    CHECK(survey_fill_is(&page, 0x010101, 95, 447, 10, 6));
    CHECK(abs(f->x + f->width - 200) <= 1 && f->y == 580 + top);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Text that is a flex or grid item of its own keeps its reading order in a
   right-to-left container. */
static int test_survey_item_text_direction(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/20px Arial}"
        "div{direction:rtl;width:200px}#a,#c{display:flex}#b{display:grid}"
        "#c::before{content:'one two'}</style>"
        "<p style='direction:rtl;width:200px;margin:0'>one two</p>"
        "<div id=a>one two</div><div id=b>one two</div><div id=c></div>"));
    int lines = 0, words = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type != DRAW_TEXT) continue;
        const LayoutBidiCommand *order =
            layout_bidi_command_for_index(&page.layout, i);
        CHECK(order != NULL && order->glyph_count == command->text_length);
        const LayoutBidiGlyph *glyphs =
            &page.layout.bidi_glyphs[order->glyph_start];
        for (size_t at = 1; at < order->glyph_count; at++)
            CHECK(glyphs[at].x_fixed > glyphs[at - 1].x_fixed
                  && glyphs[at].logical_byte_offset
                     > glyphs[at - 1].logical_byte_offset);
        words++;
        if (command->y / 20 >= lines) lines = command->y / 20 + 1;
    }
    CHECK(lines == 4 && words >= 4);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* `inherit` takes lengths and keywords the parent does not pass on by
   itself, until a later declaration replaces it. */
static int test_survey_inherited_sizes(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}section{display:flow-root;"
        "width:200px;height:40px;padding:3px 0 0 7px;margin:0 0 5px 9px}"
        "b{display:block}#a{width:inherit;height:inherit;background:#010101}"
        "#b{height:9px;margin:inherit;background:#020202}"
        "#c{height:inherit;height:6px;width:50px;width:inherit;"
        "background:#030303}#e{padding:inherit;background:#050505}</style>"
        "<section><b id=a></b></section><section><b id=b></b></section>"
        "<section><b id=c></b></section>"
        "<section><b id=e></b></section>"));
    CHECK(survey_fill_is(&page, 0x010101, 16, 3, 200, 40));
    CHECK(survey_fill_is(&page, 0x020202, 25, 51, 191, 9));
    CHECK(survey_fill_is(&page, 0x030303, 16, 99, 200, 6));
    CHECK(survey_fill_is(&page, 0x050505, 16, 147, 200, 3));
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A positioned picture takes its width from its height and may be wider
   than its containing block. */
static int test_survey_positioned_picture(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}"
        "div{position:relative;width:60px;height:80px}"
        "canvas{position:absolute}</style>"
        "<div><canvas id=a style='height:100%;left:0;top:0'></canvas></div>"
        "<div><canvas id=b></canvas></div>"
        "<div><canvas id=c style='height:100%;max-width:100%'></canvas>"
        "</div>"));
    static const int sizes[3][2] = {{160, 80}, {300, 150}, {60, 80}};
    for (int i = 0; i < 3; i++) {
        char id[2] = {(char) ('a' + i), 0};
        const LayoutNodeBox *box = layout_box_for_node(&page.layout,
            find_id(lxb_dom_interface_node(page.document.html), id));
        CHECK(box != NULL && box->width == sizes[i][0]
              && box->height == sizes[i][1]);
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A select shows its option in the select's own color, centered in a taller
   box and cut at its content edge. */
static int test_survey_select_label(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}select{display:block;margin:0;"
        "font:16px/20px Arial;color:#123456;background:none;border:0;"
        "appearance:none;padding:0}option{color:#ff0000;background:#010101;"
        "padding:9px}#a{height:60px;width:200px}</style>"
        "<select id=a><option>English</option></select>"
        "<select id=b><option>French</option></select>"));
    const DrawCommand *tall = survey_text(&page.layout, "English");
    const DrawCommand *plain = survey_text(&page.layout, "French");
    CHECK(tall != NULL && plain != NULL);
    CHECK(tall->color == 0x123456 && plain->color == 0x123456);
    CHECK(survey_fill(&page, 0x010101).width == 0);
    const LayoutNodeBox *box = layout_box_for_node(&page.layout,
        find_id(lxb_dom_interface_node(page.document.html), "b"));
    CHECK(box != NULL
          && abs(tall->y - (60 - box->height) / 2 - (plain->y - box->y)) <= 1);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A box placed from its containing block's edges stays there when the item
   or inline box around it is aligned; one with no edges moves along. */
static int test_survey_anchored_boxes(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:12px Arial}"
        "div{position:relative;width:100px;height:100px}"
        "i{position:absolute;top:10px;left:20px;width:5px;height:5px}"
        "p{margin:0}</style>"
        "<div id=a style='display:flex;flex-direction:column;"
        "justify-content:flex-end'><p>w<i id=a1></i></p></div>"
        "<div id=b style='display:flex;align-items:center;"
        "justify-content:center'><p>w<b><i id=b1></i></b></p></div>"
        "<div id=c style='display:grid;place-items:center'>"
        "<p>w<i id=c1></i></p></div>"
        "<div id=d style='display:grid;place-content:center'>"
        "<p>w<i id=d1></i></p></div>"
        "<div id=e style='display:flex;flex-direction:column;"
        "justify-content:space-between'><p>w</p><p>w<i id=e1></i></p></div>"
        "<div id=f style='text-align:center'><p style='display:inline-block;"
        "height:30px'>w<i id=f1></i></p></div>"
        "<div id=g style='text-align:right'>t <p style='display:inline-block;"
        "vertical-align:bottom'>w<i id=g1></i></p>"
        "<s style='display:inline-block;height:40px'></s></div>"
        "<div id=h style='display:flex;align-items:center'>"
        "<p id=h2>w<i id=h1 style='top:auto;left:auto'></i></p></div>"));
    for (char at = 'a'; at < 'h'; at++) {
        char host[2] = {at, 0}, child[3] = {at, '1', 0};
        const LayoutNodeBox *outer = parity_box(&page, host);
        const LayoutNodeBox *box = parity_box(&page, child);
        CHECK(outer != NULL && box != NULL);
        CHECK(box->x == outer->x + 20 && box->y == outer->y + 10);
    }
    const LayoutNodeBox *item = parity_box(&page, "h2");
    const LayoutNodeBox *box = parity_box(&page, "h1");
    CHECK(item != NULL && box != NULL && box->y >= item->y
          && box->y <= item->y + item->height);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Shrink-to-fit boxes have no least width: an empty one takes no room. */
static int test_survey_narrow_boxes(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}s{display:block;width:3px;"
        "height:3px}i,b{height:5px}b{display:inline-block}</style>"
        "<div style='display:flex'><i id=a></i><i id=b><s></s></i></div>"
        "<div><b id=c></b><b id=d><s></s></b></div>"
        "<div><i id=e style='float:left'><s></s></i></div>"
        "<div><i id=f style='position:absolute'><s></s></i></div>"
        "<div style='display:grid;justify-items:start'><i id=g><s></s></i>"
        "</div><table cellspacing=0 cellpadding=0><td id=h><s></s></table>"));
    static const char ids[] = "abcdefgh";
    for (size_t i = 0; ids[i] != 0; i++) {
        char id[2] = {ids[i], 0};
        const LayoutNodeBox *box = parity_box(&page, id);
        CHECK(box != NULL
              && box->width == (ids[i] == 'a' || ids[i] == 'c' ? 0 : 3));
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* The HTML defaults of a table: 2px between cells, 1px inside them, and the
   cellspacing and border attributes; an author's rule replaces each. */
static int test_survey_table_defaults(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}s{display:block;width:10px;"
        "height:10px}td{vertical-align:top}</style>"
        "<table id=a><tr><td id=a1><s></s><td id=a2><s></s></table>"
        "<table id=b cellspacing=5 border=3><tr><td id=b1><s></s></table>"
        "<table id=c style='border-spacing:0'><tr><td id=c1 "
        "style='padding:4px'><s></s></table>"
        "<table id=d border style='border:0'><tr><td id=d1><s></s></table>"
        "<div id=e style='display:table'><s style='display:table-cell'></s>"
        "</div>"));
    const LayoutNodeBox *a = parity_box(&page, "a");
    const LayoutNodeBox *a1 = parity_box(&page, "a1");
    const LayoutNodeBox *a2 = parity_box(&page, "a2");
    const LayoutNodeBox *b = parity_box(&page, "b");
    const LayoutNodeBox *b1 = parity_box(&page, "b1");
    const LayoutNodeBox *c = parity_box(&page, "c");
    const LayoutNodeBox *c1 = parity_box(&page, "c1");
    const LayoutNodeBox *d = parity_box(&page, "d");
    const LayoutNodeBox *d1 = parity_box(&page, "d1");
    const LayoutNodeBox *e = parity_box(&page, "e");
    CHECK(a != NULL && a1 != NULL && a2 != NULL && b != NULL && b1 != NULL
          && c != NULL && c1 != NULL && d != NULL && d1 != NULL
          && e != NULL);
    CHECK(a->width == 30 && a->height == 16 && a1->x == 2 && a1->width == 12
          && a1->height == 12 && a2->x == 16);
    CHECK(b1->x == 8 && b1->width == 14 && b->width == 30
          && b->height == 30);
    CHECK(c->width == 18 && c1->width == 18 && c->height == 18);
    CHECK(d1->x == 2 && d1->width == 14 && d->width == 18);
    CHECK(e->width == 10);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* An outside bullet starts as far from its text as in browsers, by the
   font's ascent; an inside one keeps an em before the text, also counted in
   a shrink-to-fit list. */
static int test_survey_bullets(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px Arial}ul{margin:0}"
        "</style><ul><li>out</ul>"
        "<ul style='float:left;padding:0;list-style-position:inside'>"
        "<li id=in>inside words</ul>"));
    const DrawCommand *out = survey_text(&page.layout, "out");
    const DrawCommand *in = survey_text(&page.layout, "inside");
    const DrawCommand *words = survey_text(&page.layout, "words");
    CHECK(out != NULL && in != NULL && words != NULL);
    const DrawCommand *bullets[2] = {NULL, NULL};
    size_t count = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type == DRAW_TEXT && command->text_length == 3
            && memcmp(command->text, "\xe2\x80\xa2", 3) == 0 && count < 2)
            bullets[count++] = command;
    }
    CHECK(count == 2);
    int center = bullets[0]->x + bullets[0]->width / 2;
    CHECK(out->x - center >= 13 && out->x - center <= 16);
    CHECK(in->x >= 19 && in->x <= 21 && words->y == in->y);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A block around bare rows holds a table only as wide as its columns, and a
   heading cell centers its text; a table keeps clear of its own margins. */
static int test_survey_block_tables(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}s{display:inline-block;"
        "width:10px;height:10px;vertical-align:top}td,th{padding:0}"
        "table{border-spacing:0}</style>"
        "<table id=a style='display:block'><tr id=a1><td id=a2><s></s>"
        "<td id=a3><s></s></table>"
        "<table id=b style='margin:0 5px'><tr><td><s></s></table>"
        "<table style='width:100px'><tr><th><s id=c></s></table>"
        "<table style='width:100px;text-align:right'><tr><th><s id=d></s>"
        "</table>"));
    const LayoutNodeBox *a = parity_box(&page, "a");
    const LayoutNodeBox *a1 = parity_box(&page, "a1");
    const LayoutNodeBox *a2 = parity_box(&page, "a2");
    const LayoutNodeBox *a3 = parity_box(&page, "a3");
    const LayoutNodeBox *b = parity_box(&page, "b");
    const LayoutNodeBox *c = parity_box(&page, "c");
    const LayoutNodeBox *d = parity_box(&page, "d");
    CHECK(a != NULL && a1 != NULL && a2 != NULL && a3 != NULL && b != NULL
          && c != NULL && d != NULL);
    CHECK(a->width == 480 && a1->width == 20 && a2->width == 10
          && a3->x == 10 && b->x == 5 && b->width == 10);
    CHECK(c->x == 45 && d->x == 90);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A table taller than its rows shares the rest among them, a caption not
   counted; cells keep their vertical alignment in the taller row. */
static int test_survey_table_height(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}s{display:block;width:10px;"
        "height:10px}table{height:100px;border-spacing:0}td{padding:0}"
        "caption{height:10px}</style>"
        "<table id=a><thead><tr id=a1><td><s></s><tbody><tr id=a2><td><s></s>"
        "<tr id=a3><td><s id=a4></s><tfoot><tr id=a5><td><s></s></table>"
        "<table id=b><tr id=b1><td height=20><s></s><tr id=b2><td><s></s>"
        "</table><table id=c><caption></caption><tr id=c1><td><s></s></table>"
        "<div id=d style='display:table;height:50px'><div id=d1 "
        "style='display:table-cell;vertical-align:middle'><s id=d2></s></div>"
        "</div>"));
    const LayoutNodeBox *a = parity_box(&page, "a");
    const LayoutNodeBox *a1 = parity_box(&page, "a1");
    const LayoutNodeBox *a2 = parity_box(&page, "a2");
    const LayoutNodeBox *a3 = parity_box(&page, "a3");
    const LayoutNodeBox *a4 = parity_box(&page, "a4");
    const LayoutNodeBox *a5 = parity_box(&page, "a5");
    CHECK(a != NULL && a1 != NULL && a2 != NULL && a3 != NULL && a4 != NULL
          && a5 != NULL);
    CHECK(a->height == 100 && a1->height == 10 && a2->height == 40
          && a3->y == 50 && a3->height == 40 && a4->y == 65 && a5->y == 90);
    const LayoutNodeBox *b = parity_box(&page, "b");
    const LayoutNodeBox *b1 = parity_box(&page, "b1");
    const LayoutNodeBox *b2 = parity_box(&page, "b2");
    CHECK(b != NULL && b1 != NULL && b2 != NULL && b->height == 100
          && b1->height == 20 && b2->height == 80);
    const LayoutNodeBox *c = parity_box(&page, "c");
    const LayoutNodeBox *c1 = parity_box(&page, "c1");
    CHECK(c != NULL && c1 != NULL && c->height == 110 && c1->height == 100);
    const LayoutNodeBox *d = parity_box(&page, "d");
    const LayoutNodeBox *d1 = parity_box(&page, "d1");
    const LayoutNodeBox *d2 = parity_box(&page, "d2");
    CHECK(d != NULL && d1 != NULL && d2 != NULL && d1->height == 50
          && d2->y == d->y + 20);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Collapsed borders: neighbors share one line, and a table's own border
   shares it with the outer cells instead of adding a second. */
static int test_survey_collapsed_borders(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}s{display:block;width:10px;"
        "height:10px}table{border-collapse:collapse;padding:9px}"
        "td{padding:0;border:1px solid #f00}</style>"
        "<table id=a><tr><td id=a1><s></s><td id=a2><s></s></table>"
        "<table id=b style='border:1px solid #f00'><tr><td><s></s><td><s></s>"
        "</table>"
        "<table id=c style='border:3px solid #00f'><tr><td><s></s></table>"));
    const LayoutNodeBox *a = parity_box(&page, "a");
    const LayoutNodeBox *a1 = parity_box(&page, "a1");
    const LayoutNodeBox *a2 = parity_box(&page, "a2");
    const LayoutNodeBox *b = parity_box(&page, "b");
    const LayoutNodeBox *c = parity_box(&page, "c");
    CHECK(a != NULL && a1 != NULL && a2 != NULL && b != NULL && c != NULL);
    CHECK(a1->width == 11 && a2->x == a1->x + 11 && a->width == 23
          && a->height == 12);
    CHECK(b->width == 23 && b->height == 12);
    CHECK(c->width == 16 && c->height == 16);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* repeat(auto-fill, <length>) makes as many columns of that size as fit; a
   repeated minmax() with a flexible ceiling still shares the row. */
static int test_survey_fixed_repeat(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}div{display:grid;--w:100px;"
        "column-gap:10px;width:350px}p{margin:0;height:10px}</style>"
        "<div style='grid-template-columns:repeat(auto-fill,var(--w));"
        "justify-content:space-between'><p id=a>a</p><p>b</p><p id=c>c</p>"
        "<p id=d>d</p></div>"
        "<div style='grid-template-columns:repeat(auto-fit,100px)'>"
        "<p id=e>e</p><p id=f>f</p></div>"
        "<div style='grid-template-columns:repeat(auto-fill,"
        "minmax(100px,1fr))'><p id=g>g</p></div>"));
    const LayoutNodeBox *a = parity_box(&page, "a");
    const LayoutNodeBox *c = parity_box(&page, "c");
    const LayoutNodeBox *d = parity_box(&page, "d");
    const LayoutNodeBox *e = parity_box(&page, "e");
    const LayoutNodeBox *f = parity_box(&page, "f");
    const LayoutNodeBox *g = parity_box(&page, "g");
    CHECK(a && c && d && e && f && g);
    CHECK(a->x == 0 && a->width == 100 && c->x == 250 && c->width == 100);
    CHECK(d->x == 0 && d->y == a->y + 10);
    CHECK(e->width == 100 && f->x == 110 && f->width == 100);
    CHECK(g->width == 110);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A custom property whose value refers back to itself is invalid even
   where that reference has a fallback; whoever uses it takes its own. */
static int test_survey_variable_cycle(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{color:#000000}"
        ".a{--c:var(--c,#ff0000);color:var(--c)}.f{color:var(--c,#800080)}"
        ".p{--d:#0000ff}.p>*{--d:var(--d,#ff0000);color:var(--d)}"
        ".e{--e:var(--f,#ff0000);--f:var(--e,#008000);"
        "color:var(--e,#0000ff)}"
        ".g{--i:var(--j);--j:var(--k,#008080);color:var(--i)}</style>"
        "<div class=a>self<p class=f>child</p></div>"
        "<div class=p><p>inherited</p></div>"
        "<p class=e>pair</p><p class=g>chain</p>"));
    static const struct { const char *text; uint32_t color; } expected[] = {
        {"self", 0x000000}, {"child", 0x800080}, {"inherited", 0x000000},
        {"pair", 0x0000ff}, {"chain", 0x008080}
    };
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        const DrawCommand *text = survey_text(&page.layout, expected[i].text);
        CHECK(text != NULL && text->color == expected[i].color);
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Floats and generated blocks beside aligned text, and the cells of tables
   restyled for a narrow screen. */
static int test_survey_labeled_cells(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}table{width:200px;"
        "border-spacing:0}td{padding:0}.f:before{content:'Aaa';float:left}"
        ".f{text-align:right}.b td:before{content:'Bbb';display:block;"
        "height:30px}.c td{display:block}.d td{height:100px}</style>"
        "<p id=f class=f style='margin:0;width:200px'>Ccc</p>"
        "<p id=g style='margin:0;width:200px;text-align:center'>"
        "<b id=h style='float:left'>Ddd</b>Eee</p>"
        "<table class=b><tr><td id=b>Fff</td></tr></table>"
        "<table class=c><tr><td id=c>Ggg</td><td id=e>Hhh</td></tr></table>"
        "<table class=d><tr><td id=i>Iii</td>"
        "<td id=j style='vertical-align:bottom'>Jjj</td>"
        "<td id=k style='vertical-align:top'>Kkk</td></tr></table>"));
    const DrawCommand *label = survey_text(&page.layout, "Aaa");
    const DrawCommand *value = survey_text(&page.layout, "Ccc");
    const DrawCommand *left = survey_text(&page.layout, "Ddd");
    const DrawCommand *middle = survey_text(&page.layout, "Eee");
    CHECK(label && value && left && middle);
    CHECK(label->x == 0 && value->x + value->width == 200);
    CHECK(left->x == 0 && middle->x > 80);
    CHECK(parity_box(&page, "h")->x == 0);
    const LayoutNodeBox *cell = parity_box(&page, "b");
    const DrawCommand *text = survey_text(&page.layout, "Fff");
    CHECK(cell != NULL && text != NULL && text->y >= cell->y + 20
          && cell->height >= 30 + text->height);
    const LayoutNodeBox *first = parity_box(&page, "c");
    const LayoutNodeBox *second = parity_box(&page, "e");
    CHECK(first != NULL && second != NULL && first->width == 200
          && second->x == 0 && second->width == 200
          && second->y == first->y + first->height);
    cell = parity_box(&page, "i");
    text = survey_text(&page.layout, "Iii");
    CHECK(cell != NULL && text != NULL && cell->height == 100);
    int above = text->y - cell->y;
    int below = cell->y + 100 - text->y - text->height;
    CHECK(above > 30 && below > 30);
    text = survey_text(&page.layout, "Jjj");
    CHECK(text != NULL && text->y > cell->y + 70);
    text = survey_text(&page.layout, "Kkk");
    CHECK(text != NULL && text->y < cell->y + 15);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* `content` with a picture, and with alternative text that is not drawn. */
static int test_survey_generated_pictures(void)
{
#define PICTURE "url(\"data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/" \
    "2000/svg' width='12' height='20'%3E%3Crect width='12' height='20'/%3E" \
    "%3C/svg%3E\")"
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}span{display:inline-block}"
        "#a:before{content:" PICTURE "}"
        "#b:before{content:" PICTURE " / 'alt'}"
        "#c:before{content:" PICTURE ";padding:0 4px;background:#0f0}"
        "#d:after{content:'x' / ' (external)'}"
        "#e:after{content:'1/2'}</style>"
        "<span id=a></span><br><span id=b></span><br><span id=c></span><br>"
        "<span id=d></span><br><span id=e></span>"));
    ImageResources images = {0};
    CHECK(images_load_external(&page.document, &page.sheet, &images,
        &page.budget, "https://picture.test/", "https://picture.test/",
        NULL, 8, 64 * 1024, 32 * 1024, 64 * 1024, 1000, NULL, NULL));
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, NULL, &images, 480);
    CHECK(page.layout_ready);
    const LayoutNodeBox *a = parity_box(&page, "a");
    const LayoutNodeBox *b = parity_box(&page, "b");
    const LayoutNodeBox *c = parity_box(&page, "c");
    CHECK(a && b && c && a->width == 12 && a->height >= 20);
    CHECK(b->width == 12 && c->width == 20);
    size_t pictures = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type != DRAW_IMAGE) continue;
        /* The padded one is painted within the whole padding box. */
        CHECK(command->x == 0 && command->height == 20
              && command->width == (pictures == 2 ? 20 : 12));
        pictures++;
    }
    CHECK(pictures == 3);
    CHECK(survey_text(&page.layout, "x") != NULL);
    CHECK(survey_text(&page.layout, "(external)") == NULL);
    CHECK(survey_text(&page.layout, "1/2") != NULL);
    layout_destroy(&page.layout);
    page.layout_ready = false;
    images_destroy(&images);
    CHECK(parity_page_destroy(&page));
    return 0;
#undef PICTURE
}

/* 1lh is the element's own line height, wherever in the cascade each is
   declared. */
static int test_survey_line_height_unit(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/24px Arial}"
        "#a{height:2lh}#b{height:1lh}#b{font-size:20px;line-height:2}"
        "#c{height:calc(1lh + 4px)}#d{padding-top:.5lh}"
        "#e{--h:1lh;height:var(--h);line-height:30px}"
        "#g{position:relative;height:10px}"
        "#h{position:absolute;top:1lh;height:1LH}</style>"
        "<div id=a></div><div id=b></div><div id=c></div><div id=d></div>"
        "<div id=e></div><div id=f style='height:1lh;line-height:40px'>"
        "</div><div id=g><p id=h>x</p></div>"));
    CHECK(parity_box(&page, "a")->height == 48);
    CHECK(parity_box(&page, "b")->height == 40);
    CHECK(parity_box(&page, "c")->height == 28);
    CHECK(parity_box(&page, "d")->height == 12);
    CHECK(parity_box(&page, "e")->height == 30);
    CHECK(parity_box(&page, "f")->height == 40);
    CHECK(parity_box(&page, "h")->height == 24);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A balanced heading is as narrow as its line count allows, not merely
   narrower than its box. */
static int test_survey_balanced_heading(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/20px Arial}"
        "p{margin:0;width:300px;text-wrap:balance}</style>"
        "<p>Cloudflare powers 45% of the Fortune 500 today</p>"
        "<p>One line only</p>"));
    int lines = 0, widest = 0, total = 0, last_y = -1;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type != DRAW_TEXT || command->y >= 40) continue;
        if (command->y != last_y) lines++;
        last_y = command->y;
        total += command->width;
        if (command->width > widest) widest = command->width;
    }
    CHECK(lines == 2);
    /* Unbalanced, the first line takes well over half of the text. */
    CHECK(widest * 100 <= total * 58);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A positioned box without insets goes where it would have been, and the text
   around it stays on its line. */
static int test_survey_static_positions(void)
{
    static const char html[] =
        "<style>body{margin:0;font:16px/20px Arial}.a{position:absolute}"
        ".f{position:fixed}</style>"
        "<div id='wrap'>one <div class='a' id='block'>B</div>two "
        "<span class='a' id='inline'>I</span>three</div>"
        "<div style='height:40px'></div><div class='f' id='fixed'>F</div>"
        "<div style='position:relative;height:50px'><div class='a' id='moved' "
        "style='left:50%;width:100px;height:20px;"
        "transform:translateX(-50%)'>M</div></div>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *wrap = parity_box(&page, "wrap");
    const LayoutNodeBox *block = parity_box(&page, "block");
    const LayoutNodeBox *inside = parity_box(&page, "inline");
    const LayoutNodeBox *moved = parity_box(&page, "moved");
    CHECK(wrap != NULL && block != NULL && inside != NULL && moved != NULL);
    CHECK(wrap->height == 20);
    CHECK(block->x == 0 && block->y == 20);
    CHECK(inside->x > 30 && inside->y == 0);
    CHECK(page.layout.fixed_count == 1
          && page.layout.fixed_ranges[0].inset == 60);
    CHECK(moved->x == (page.layout.width - 100) / 2);
    CHECK(moved->cssom_geometry_authoritative
          && block->cssom_geometry_authoritative);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* The text of a missing picture starts at the top of its box, on the side
   its text is aligned to. */
static int test_survey_missing_picture_text(void)
{
    static const char html[] =
        "<style>body{margin:0;font:16px/20px Arial}img{display:block}</style>"
        "<img src='a.png' width='200' height='100' alt='first'>"
        "<img src='b.png' width='200' height='100' alt='second' "
        "style='text-align:center'>"
        "<img src='c.png' width='200' height='100' alt='third' "
        "style='text-align:right'>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const DrawCommand *first = survey_text(&page.layout, "first");
    const DrawCommand *second = survey_text(&page.layout, "second");
    const DrawCommand *third = survey_text(&page.layout, "third");
    CHECK(first != NULL && second != NULL && third != NULL);
    CHECK(first->x < 5 && first->y < 5);
    CHECK(second->x > 50 && second->x < 100 && second->y < 105);
    CHECK(third->x > 120 && third->y < 205);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Columns fill in order, with a line down each gap between used ones. */
static int test_survey_column_rules(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<style>body{margin:0}#c{width:460px;columns:4;column-gap:20px;"
        "column-rule:2px solid #0a0b0c}#c>div{height:20px}</style>"
        "<div id=c><div id=a></div><div></div><div></div><div></div>"
        "<div></div><div id=f></div></div>"));
    const LayoutNodeBox *first = parity_box(&page, "a");
    const LayoutNodeBox *last = parity_box(&page, "f");
    CHECK(first != NULL && last != NULL);
    CHECK(first->x == 0 && last->x == 240 && last->y == 20);
    unsigned lines = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *line = &page.layout.commands[i];
        if (line->type != DRAW_FILL_RECT || line->color != 0x0a0b0c) continue;
        CHECK(line->x == 100 + 9 + (int) lines * 120);
        CHECK(line->y == 0 && line->width == 2 && line->height == 40);
        lines++;
    }
    CHECK(lines == 2);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Percentages in a fixed table give way to fixed widths; what is left over
   goes to the fixed ones when no column is automatic. */
static int test_survey_fixed_table_columns(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<style>body{margin:0}table{table-layout:fixed;width:400px;"
        "border-collapse:collapse}td{padding:0}</style>"
        "<table><tr><td id=a style='width:100%'><td id=b style='width:100px'>"
        "</table><table><tr><td id=c style='width:20%'><td id=d "
        "style='width:100px'></table><table><tr><td id=e style='width:50px'>"
        "<td id=f style='width:150px'></table>"));
    static const struct { const char *id; int x, width; } boxes[] = {
        {"a", 0, 300}, {"b", 300, 100}, {"c", 0, 80}, {"d", 80, 320},
        {"e", 0, 100}, {"f", 100, 300}
    };
    for (size_t i = 0; i < sizeof(boxes) / sizeof(boxes[0]); i++) {
        const LayoutNodeBox *box = parity_box(&page, boxes[i].id);
        CHECK(box != NULL && box->x == boxes[i].x
              && box->width == boxes[i].width);
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Padding, margins and separate borders do nothing on rows and row groups. */
static int test_survey_padded_table_row(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<style>body{margin:0}table{width:300px;border-spacing:0}"
        "td{padding:0;height:20px}thead,tr{padding:16px;margin:9px;"
        "border:4px solid red}</style><table><thead><tr><td id=a><td>"
        "</thead><tbody><tr><td id=b><td></table>"));
    const LayoutNodeBox *first = parity_box(&page, "a");
    const LayoutNodeBox *second = parity_box(&page, "b");
    CHECK(first != NULL && first->x == 0 && first->y == 0);
    CHECK(second != NULL && second->x == 0 && second->y == 20);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Pictures without a width of their own: a ratio alone fills the space there
   is, a height gives a width, and a flex line or grid area sets either. */
static int test_survey_picture_sizes(void)
{
    static const struct { const char *html; int width, height; } cases[] = {
        {"<div class=w><svg id=p style='display:block' viewBox='0 0 2 1'>"
         "</svg></div>", 400, 200},
        /* A percentage height, through a chain of them. */
        {"<div class=w style='height:60px'><div style='height:100%'>"
         "<svg id=p style='display:block;height:50%' viewBox='0 0 2 1'>"
         "</svg></div></div>", 60, 30},
        /* Row, column and grid containers. */
        {"<div class=w style='display:flex'><svg id=p viewBox='0 0 2 1'>"
         "</svg></div>", 400, 200},
        {"<div class=w style='display:flex;height:60px'><svg id=p "
         "viewBox='0 0 2 1'></svg></div>", 120, 60},
        {"<div class=w style='display:flex;flex-direction:column;"
         "align-items:center'><svg id=p viewBox='0 0 2 1'></svg></div>",
         400, 200},
        {"<div class=w style='display:flex;flex-direction:column'>"
         "<svg id=p style='height:20px' viewBox='0 0 2 1'></svg></div>",
         400, 20},
        {"<div class=w style='display:grid'><svg id=p style='height:20px' "
         "viewBox='0 0 2 1'></svg></div>", 40, 20},
        {"<div class=w style='display:grid;justify-items:center'><svg id=p "
         "viewBox='0 0 2 1'></svg></div>", 400, 200},
        {"<div class=w style='position:relative'><svg id=p "
         "style='position:absolute' viewBox='0 0 2 1'></svg></div>",
         400, 200},
        /* A stretched item keeps to its largest height, picture or not. */
        {"<div class=w style='display:flex;height:60px'><svg id=p "
         "style='max-height:20px' viewBox='0 0 2 1'></svg></div>", 40, 20},
        {"<div class=w style='display:flex;height:60px'><div id=p "
         "style='max-height:50%;width:40px'></div></div>", 40, 30},
        {"<div class=w style='display:flex;height:60px'><div id=p "
         "style='max-height:20px;width:40px;padding:5px'></div></div>",
         50, 30},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char html[512];
        snprintf(html, sizeof html, "<!doctype html><style>body{margin:0}"
                 ".w{width:400px}</style>%s", cases[i].html);
        ParityPage page;
        ImageResource image;
        CHECK(parity_page_load(&page, html)
              && survey_layout_picture(&page, "p", &image));
        const LayoutNodeBox *box = parity_box(&page, "p");
        if (box == NULL || box->width != cases[i].width
            || box->height != cases[i].height)
            fprintf(stderr, "picture size %zu: %dx%d\n", i,
                    box == NULL ? -1 : box->width,
                    box == NULL ? -1 : box->height);
        CHECK(box != NULL && box->width == cases[i].width
              && box->height == cases[i].height);
        CHECK(parity_page_destroy(&page));
    }
    /* A picture with a size of its own keeps it in a grid area, takes the
       width of a column, and shrinks no further than its height allows. */
    static const struct { const char *style; int width; } sized[] = {
        {"display:grid", 2},
        {"display:flex;flex-direction:column", 400},
        {"display:flex;height:30px", 60},
    };
    for (size_t i = 0; i < sizeof sized / sizeof sized[0]; i++) {
        char html[512];
        snprintf(html, sizeof html, "<!doctype html><style>body{margin:0}"
                 "</style><div style='width:400px;%s'><img id=p src=p.png>"
                 "</div>", sized[i].style);
        ParityPage page;
        ImageResource image;
        CHECK(parity_page_load(&page, html)
              && survey_layout_picture(&page, "p", &image));
        const LayoutNodeBox *box = parity_box(&page, "p");
        if (box == NULL || box->width != sized[i].width)
            fprintf(stderr, "sized picture %zu: %d\n", i,
                    box == NULL ? -1 : box->width);
        CHECK(box != NULL && box->width == sized[i].width);
        CHECK(parity_page_destroy(&page));
    }
    return 0;
}

/* A percentage height refers to the containing block's final height even
   without a vertical inset: as a block, in a flex item, in a line. */
static int test_survey_positioned_heights(void)
{
    static const char *const bodies[] = {
        "<div class=r><b></b><i id=p></i></div>",
        "<div class=r><b></b><div><i id=p></i></div></div>",
        "<div class='r f'><b></b><div><i id=p></i></div></div>",
        "<div class='r f'><b></b><i id=p></i></div>",
        "<div class=r><b></b><span><i id=p></i></span></div>",
        "<div class=r><i id=p></i><b></b></div>",
    };
    for (size_t i = 0; i < sizeof bodies / sizeof bodies[0]; i++) {
        char html[512];
        snprintf(html, sizeof html, "<!doctype html><style>body{margin:0}"
                 ".r{position:relative;width:200px}.f{display:flex}"
                 "b{display:block;width:50px;height:44px}"
                 "i{position:absolute;right:0;width:20px;height:50%%}"
                 "</style>%s", bodies[i]);
        ParityPage page;
        CHECK(parity_page_load(&page, html));
        const LayoutNodeBox *box = parity_box(&page, "p");
        if (box == NULL || box->height != 22 || box->x != 180)
            fprintf(stderr, "positioned height %zu: %d\n", i,
                    box == NULL ? -1 : box->height);
        CHECK(box != NULL && box->height == 22 && box->x == 180);
        CHECK(parity_page_destroy(&page));
    }
    return 0;
}

/* Translations that mix units, add up, or carry depth nothing shows. */
static int test_survey_translations(void)
{
    static const struct { const char *transform; int x, y; } cases[] = {
        {"translateY(-50%) translateZ(0)", 100, 90},
        {"translateY(-50%) scale(1) translateZ(0)", 100, 90},
        {"translate(-50%,-50%) translate(4px,6px)", 84, 96},
        {"translate(calc(-50% + 4px),-50%)", 84, 90},
        {"translate3d(-50%,0,10px)", 80, 100},
        {"translateX(-12.5%)", 95, 100},
        {"translateX(max(10%,20px))", 120, 100},
        {"perspective(90px) translateZ(0) translateX(5px)", 105, 100},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char html[512];
        snprintf(html, sizeof html, "<!doctype html><style>body{margin:0}"
                 "#p{position:absolute;left:100px;top:100px;width:40px;"
                 "height:20px;background:#0a0b0c;transform:%s}</style>"
                 "<div id=p></div>", cases[i].transform);
        ParityPage page;
        CHECK(parity_page_load(&page, html));
        const DrawCommand *fill = NULL;
        (void) survey_fills(&page.layout, 0x0a0b0c, &fill, 1);
        if (fill == NULL || fill->x != cases[i].x || fill->y != cases[i].y)
            fprintf(stderr, "translation %zu: %d,%d\n", i,
                    fill == NULL ? -1 : fill->x, fill == NULL ? -1 : fill->y);
        CHECK(fill != NULL && fill->x == cases[i].x && fill->y == cases[i].y);
        CHECK(parity_page_destroy(&page));
    }
    /* Flattened to a line, a box shows nothing. */
    static const char *const flat[] = {"scaleX(0)", "scaleY(0)", "scale(0,1)"};
    for (size_t i = 0; i < sizeof flat / sizeof flat[0]; i++) {
        char html[256];
        snprintf(html, sizeof html, "<!doctype html><div style='width:40px;"
                 "height:2px;background:#0a0b0c;transform:%s'></div>",
                 flat[i]);
        ParityPage page;
        CHECK(parity_page_load(&page, html));
        const DrawCommand *fill = NULL;
        (void) survey_fills(&page.layout, 0x0a0b0c, &fill, 1);
        CHECK(fill == NULL);
        CHECK(parity_page_destroy(&page));
    }
    return 0;
}

/* Shrink-to-fit rows: what an item's basis and declared width add, and a
   positioned box wider than the space it is given. */
static int test_survey_row_contributions(void)
{
    static const struct { const char *item; int width; } cases[] = {
        {"flex:0 0 100px", 110}, {"flex:1 0 100px", 110},
        {"flex:0 0 100px;padding:0 5px", 120},
        {"flex:0 0 100px;margin:0 5px", 120},
        {"flex:0 0 100px;max-width:60px", 70},
        {"flex:0 0 5px;min-width:0", 15},
        {"flex:0 1 5px;min-width:0", 15},
        {"width:80px", 90}, {"width:80px;flex-shrink:0", 90},
    };
    for (size_t i = 0; i < 2u * (sizeof cases / sizeof cases[0]); i++) {
        char html[512];
        snprintf(html, sizeof html, "<!doctype html><style>body{margin:0}"
                 "#o{position:relative;width:20px;height:9px;left:200px}"
                 "#p{display:flex;%s}b{width:10px;flex:none}</style>"
                 "<div id=o><div id=p><i style='%s'>aa</i><b></b>"
                 "</div></div>", (i & 1u) == 0
                     ? "position:absolute;right:0" : "width:max-content",
                 cases[i / 2u].item);
        ParityPage page;
        CHECK(parity_page_load(&page, html));
        const LayoutNodeBox *box = parity_box(&page, "p");
        if (box == NULL || box->width != cases[i / 2u].width)
            fprintf(stderr, "row contribution %zu: %d\n", i,
                    box == NULL ? -1 : box->width);
        CHECK(box != NULL && box->width == cases[i / 2u].width);
        CHECK(parity_page_destroy(&page));
    }
    return 0;
}

/* An inline element that floats is a block container: its generated blocks
   take their place and make it taller. */
static int test_survey_floated_inline_blocks(void)
{
    static const char *const bodies[] = {
        "<span id=p style='float:left;width:60px'></span>",
        "<a id=p href=x style='float:right;width:60px'></a>",
        "<span id=p style='position:absolute;width:60px'></span>",
        "<div style='display:flex;align-items:start'><span id=p></span></div>",
    };
    for (size_t i = 0; i < sizeof bodies / sizeof bodies[0]; i++) {
        char html[512];
        snprintf(html, sizeof html, "<!doctype html><style>body{margin:0}"
                 "#p:before{content:'';display:block;height:12px;width:9px}"
                 "#p:after{content:'';display:block;height:7px}</style>%s",
                 bodies[i]);
        ParityPage page;
        CHECK(parity_page_load(&page, html));
        const LayoutNodeBox *box = parity_box(&page, "p");
        CHECK(box != NULL && box->height == 19);
        CHECK(parity_page_destroy(&page));
    }
    return 0;
}

/* A box laid out once its containing block's height is known is still inside
   that block's overflow clip. */
static int test_survey_clipped_late_box(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page, "<!doctype html><style>body{margin:0}"
        "#w{position:relative;width:100px;border-radius:14px;overflow:hidden}"
        "#w:before{content:'';display:block;padding-bottom:66%}"
        "#p{position:absolute;top:0;left:0;width:100%;height:100%;"
        "background:#0a0b0c}</style><div id=w><i id=p></i></div>"));
    const LayoutNodeBox *box = parity_box(&page, "w");
    const LayoutNodeBox *late = parity_box(&page, "p");
    CHECK(box != NULL && late != NULL && late->height == 66);
    CHECK(late->command_start < late->command_end
          && box->scroll_command_start <= late->command_start
          && late->command_end <= box->scroll_command_end);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* The boxes HTML's own style sheet gives a shown dialog and popover, and the
   ::backdrop between them and the page. */
static int test_survey_dialogs(void)
{
    static const struct {
        const char *html;
        int x, y, width, height;
    } cases[] = {
        {"<dialog id=p open data-tilefinch-modal><div class=c></div></dialog>",
         171, 87, 138, 98},
        {"<dialog id=p open><div class=c></div></dialog>", 171, 0, 138, 98},
        {"<div id=p popover data-tilefinch-popover-open><div class=c></div>"
         "</div>", 183, 99, 114, 74},
        /* Author styles win, as in any browser. */
        {"<dialog id=p open data-tilefinch-modal style='margin:0;padding:0;"
         "border:0;left:10px;top:5px'><div class=c></div></dialog>",
         10, 5, 100, 60}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char html[640];
        snprintf(html, sizeof(html), "<!doctype html><style>body{margin:0}"
                 ".c{width:100px;height:60px}</style><body>%s",
                 cases[i].html);
        ParityPage page;
        CHECK(parity_page_load(&page, html));
        const LayoutNodeBox *box = parity_box(&page, "p");
        int y = box == NULL ? -1 : box->y;
        for (size_t r = 0; box != NULL && r < page.layout.fixed_count; r++)
            if (page.layout.fixed_ranges[r].command_start
                == box->command_start)
                y += page.layout.fixed_ranges[r].inset
                    - page.layout.fixed_ranges[r].origin_y;
        if (box == NULL || box->x != cases[i].x || y != cases[i].y
            || box->width != cases[i].width
            || box->height != cases[i].height) {
            fprintf(stderr, "dialog %zu: %d,%d %dx%d\n", i,
                    box == NULL ? -1 : box->x, y,
                    box == NULL ? -1 : box->width,
                    box == NULL ? -1 : box->height);
            CHECK(false);
        }
        CHECK(parity_page_destroy(&page));
    }
    static const char *const backdrops[] = {
        "<dialog id=p open data-tilefinch-modal style='z-index:3'>x</dialog>",
        "<div id=p popover data-tilefinch-popover-open>x</div>"
    };
    for (size_t i = 0; i < 2; i++) {
        char html[640];
        snprintf(html, sizeof(html), "<!doctype html><style>body{margin:0}"
                 "::backdrop{background:#123456}</style><body>"
                 "<p style='height:900px'>page</p>%s", backdrops[i]);
        ParityPage page;
        CHECK(parity_page_load(&page, html));
        CHECK(page.layout.fixed_count == 1);
        const FixedRange *range = &page.layout.fixed_ranges[0];
        const DrawCommand *fill = &page.layout.commands[range->command_start];
        CHECK(fill->type == DRAW_FILL_RECT && fill->color == 0x123456
              && fill->x == 0 && fill->width == 480 && fill->height == 272
              && fill->y + range->inset - range->origin_y == 0
              && fill->z_index >= STYLE_TOP_LAYER_Z_INDEX);
        /* However tall, it is no stack of bars to scroll away. */
        page.layout.fixed_ranges[0].inset = 40;
        page.layout.fixed_ranges[0].height = 170;
        uint8_t state = 0;
        layout_unpin_tall_fixed_stacks(&page.layout, 272, &state);
        CHECK(page.layout.fixed_count == 1 && state == 0);
        CHECK(parity_page_destroy(&page));
    }
    /* A dialog shown in the page has none. */
    ParityPage page;
    CHECK(parity_page_load(&page, "<style>::backdrop{background:#123456}"
                                  "</style><dialog open>x</dialog>"));
    const DrawCommand *found = NULL;
    CHECK(survey_fills(&page.layout, 0x123456, &found, 1) == 0);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Turning, scaling or shifting an item moves nothing else: rows, columns and
   tracks keep the size and place it had. */
static int test_survey_moved_items(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<style>body{margin:0}.t{width:60px;height:20px}"
        ".q{transform:rotate(90deg)}</style>"
        "<div id=a style='display:flex'><div class='t q'></div></div>"
        "<div id=b style='display:flex'><div class=t"
        " style='transform:translateY(30px)'></div></div>"
        "<div id=c style='display:flex'><div class=t"
        " style='position:relative;top:30px'></div></div>"
        "<div id=d style='display:flex'><div class=t"
        " style='transform:scale(3)'></div></div>"
        "<div id=e style='display:grid;align-items:end;grid-auto-rows:40px'>"
        "<div id=e1 class='t q'></div></div>"
        "<div id=f style='display:flex;flex-direction:column;height:80px;"
        "align-items:center;justify-content:space-between'>"
        "<div id=f1 class='t q'></div><div id=f2 class=t></div></div>"
        "<div id=g style='display:flex;align-items:center;height:50px'>"
        "<div id=g1 class='t q'></div></div>"));
    static const struct { const char *id; int x, y, width, height; } boxes[] = {
        {"a", 0, 0, 480, 20}, {"b", 0, 20, 480, 20}, {"c", 0, 40, 480, 20},
        {"d", 0, 60, 480, 20}, {"e", 0, 80, 480, 40}, {"e1", 20, 80, 20, 60},
        {"f", 0, 120, 480, 80}, {"f1", 230, 100, 20, 60},
        {"f2", 210, 180, 60, 20}, {"g", 0, 200, 480, 50},
        {"g1", 20, 195, 20, 60}
    };
    for (size_t i = 0; i < sizeof(boxes) / sizeof(boxes[0]); i++) {
        const LayoutNodeBox *box = parity_box(&page, boxes[i].id);
        if (box == NULL || box->x != boxes[i].x || box->y != boxes[i].y
            || box->width != boxes[i].width
            || box->height != boxes[i].height) {
            fprintf(stderr, "moved item %s: %d,%d %dx%d\n", boxes[i].id,
                    box == NULL ? -1 : box->x, box == NULL ? -1 : box->y,
                    box == NULL ? -1 : box->width,
                    box == NULL ? -1 : box->height);
            CHECK(false);
        }
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A float shares the line it interrupts: a left one moves what the line
   holds, and one from ::after stays beside its label. */
static int test_survey_floats_share_line(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<style>body{margin:0}p{margin:0;clear:both}"
        ".f{float:left;width:20px;height:10px}"
        ".a::after{content:'';float:right;width:12px;height:10px;"
        "background:#123456}</style>"
        "<p id=a>one <span id=s style='display:inline-block;width:30px;"
        "height:10px'></span><i id=f class=f></i> two</p>"
        "<p id=b class=a>three</p>"
        "<p id=c class=a style='width:40px'>fourfour</p>"));
    const LayoutNodeBox *a = parity_box(&page, "a");
    const LayoutNodeBox *b = parity_box(&page, "b");
    const LayoutNodeBox *c = parity_box(&page, "c");
    const LayoutNodeBox *f = parity_box(&page, "f");
    const LayoutNodeBox *s = parity_box(&page, "s");
    const DrawCommand *one = survey_text(&page.layout, "one");
    const DrawCommand *two = survey_text(&page.layout, "two");
    const DrawCommand *fills[2] = {NULL, NULL};
    CHECK(a != NULL && b != NULL && c != NULL && f != NULL && s != NULL
          && one != NULL && two != NULL);
    CHECK(f->x == 0 && f->y == a->y && one->x == 20 && one->y == two->y
          && s->x > one->x + 20 && two->x >= s->x + 30 && a->height < 20);
    CHECK(survey_fills(&page.layout, 0x123456, fills, 2) == 2
          && fills[0]->x == 468 && fills[0]->y == b->y
          && fills[1]->x == 28 && fills[1]->y > c->y);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* ::marker rules color, size, replace or remove a list item's marker, and a
   <summary> has a triangle unless its list style or marker says none. */
static int test_survey_markers(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<style>body{margin:0;font:16px sans-serif}ul{margin:0}"
        "#a::marker{color:#123456}#b::marker{content:''}"
        "#c::marker{content:'zz '}#d{display:list-item;margin-left:40px}"
        "#f::marker{content:none}#g{list-style:none}#h{display:flex}"
        "summary{color:#234567}</style>"
        "<ul><li id=a>one</li><li id=b>two</li><li id=c>three</li></ul>"
        "<div id=d>four</div>"
        "<details id=e><summary>five</summary>six</details>"
        "<details><summary id=f>seven</summary>eight</details>"
        "<details open><summary id=g>nine</summary>ten</details>"
        "<details open><summary id=h>eleven</summary>twelve</details>"
        "<details open><summary id=i>thirteen</summary></details>"));
    const LayoutDocument *layout = &page.layout;
    size_t marks = 0, colored = 0, triangles = 0;
    const DrawCommand *shapes[4] = {NULL};
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_BORDER_TRIANGLE && triangles < 4u)
            shapes[triangles++] = command;
        if (command->type != DRAW_TEXT || command->text_length != 3u
            || memcmp(command->text, "\xe2\x80\xa2", 3) != 0) continue;
        marks++;
        if (command->color == 0x123456) colored++;
    }
    CHECK(marks == 2 && colored == 1);
    const DrawCommand *zz = survey_text(layout, "zz");
    const DrawCommand *three = survey_text(layout, "three");
    CHECK(zz != NULL && three != NULL && three->x == 40
          && zz->x + 12 < three->x);
    CHECK(survey_text(layout, "six") == NULL
          && survey_text(layout, "eight") == NULL
          && survey_text(layout, "ten") != NULL
          && parity_box(&page, "e")->height < 30);
    const DrawCommand *five = survey_text(layout, "five");
    const DrawCommand *seven = survey_text(layout, "seven");
    const DrawCommand *nine = survey_text(layout, "nine");
    const DrawCommand *eleven = survey_text(layout, "eleven");
    const DrawCommand *thirteen = survey_text(layout, "thirteen");
    CHECK(five != NULL && seven != NULL && nine != NULL && eleven != NULL
          && thirteen != NULL && five->x == 17 && seven->x == 0
          && nine->x == 0 && eleven->x == 0 && thirteen->x == 17);
    CHECK(triangles == 2 && shapes[0]->image_fit == STYLE_BORDER_LEFT
          && shapes[0]->color == 0x234567 && shapes[0]->x == 0
          && shapes[1]->image_fit == STYLE_BORDER_TOP);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A marker is on the right of right-to-left text, inside or outside, and an
   outside one stays by the box's edge when the text is centered. */
static int test_survey_marker_sides(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<style>body{margin:0;font:16px sans-serif}ul{margin:0}"
        ".i{list-style-position:inside}</style>"
        "<ul dir=rtl><li>\xd7\x90\xd7\x97\xd7\x93</li><li>two</li></ul>"
        "<ul class=i dir=rtl><li>\xd7\x90\xd7\x97\xd7\x93</li>"
        "<li>two</li></ul>"
        "<ul class=i><li>\xd7\x90\xd7\x97\xd7\x93</li></ul>"
        "<ul style='text-align:center'><li>two</li></ul>"));
    const LayoutDocument *layout = &page.layout;
    const DrawCommand *marks[6] = {NULL}, *texts[6] = {NULL};
    size_t mark = 0, text = 0;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_TEXT) continue;
        bool bullet = command->text_length == 3u
            && memcmp(command->text, "\xe2\x80\xa2", 3) == 0;
        if (bullet && mark < 6u) marks[mark++] = command;
        if (!bullet && text < 6u) texts[text++] = command;
    }
    CHECK(mark == 6 && text == 6);
    for (size_t i = 0; i < 4u; i++)
        CHECK(marks[i]->x >= texts[i]->x + texts[i]->width);
    CHECK(marks[4]->x + marks[4]->width <= texts[4]->x);
    CHECK(marks[5]->x < 40 && texts[5]->x > 100);
    /* Ordered letters, not text drawn backwards. */
    CHECK(layout_bidi_command_for_index(
              layout, (size_t) (texts[2] - layout->commands)) != NULL
          && layout_bidi_command_for_index(
              layout, (size_t) (texts[4] - layout->commands)) != NULL);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Margins keep an expression that mixes a percentage with a length, and any
   depth of nested math; a box sized to its content still gets its room. */
static int test_survey_margin_math(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<style>body{margin:0;font:16px sans-serif}"
        "section{width:400px}div{height:4px}"
        "#a{margin-left:calc(50% - 20px)}#b{margin:0 calc((100% - 300px)/2)}"
        "#c{margin-inline:max(10px,10%) min(10%,20px)}"
        "#d{--t:44px;--s:32px;margin-inline:calc(-1 * max(0px,"
        "calc((max(44px,var(--t)) - var(--s)) / 2)))}"
        "#e{margin-left:calc(100%/3)}"
        "#f{display:flex}#g{margin:0 calc(5% - 4px)}#h{width:30px}"
        "#i{margin-top:calc(5% + 1px)}#j{height:0}"
        "#k{position:absolute;margin-left:calc(5% + 1px)}</style>"
        "<section><div id=a></div><div id=b></div><div id=c></div>"
        "<div id=d></div><div id=e></div>"
        "<div id=f><div id=g>word</div><div id=h></div></div>"
        "<div id=j></div><section><div id=i></div></section>"
        "<div id=k>word</div></section>"));
    CHECK(parity_box(&page, "a")->x == 180
          && parity_box(&page, "a")->width == 220);
    CHECK(parity_box(&page, "b")->x == 50
          && parity_box(&page, "b")->width == 300);
    CHECK(parity_box(&page, "c")->x == 40
          && parity_box(&page, "c")->width == 340);
    CHECK(parity_box(&page, "d")->x == -6
          && parity_box(&page, "d")->width == 412);
    CHECK(parity_box(&page, "e")->x == 133);
    int word = parity_box(&page, "g")->width;
    CHECK(word > 20 && parity_box(&page, "g")->x == 16
          && parity_box(&page, "h")->x == 16 + word + 16);
    CHECK(parity_box(&page, "i")->y == parity_box(&page, "j")->y + 21);
    CHECK(parity_box(&page, "k")->width == word);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Three thirds fill a row of any width: rounding each up to a whole pixel
   sent the last one to the next line. */
static int test_survey_percentage_columns(void)
{
    ParityPage page;
    CHECK(parity_page_load(
        &page,
        "<style>body{margin:0}div{width:464px}i{height:20px;width:33.3333%}"
        ".l{overflow:hidden}.l i{float:left}.n{font-size:0}"
        ".n i{display:inline-block}</style>"
        "<div style='display:flex;flex-wrap:wrap'><i></i><i id=a></i>"
        "<i id=b></i><i id=c></i></div>"
        "<div class=l id=l><i></i><i></i><i id=d></i><i id=e></i></div>"
        "<div class=n id=n><i></i><i></i><i id=f></i><i id=g></i></div>"
        "<div class=l id=m style='width:465px'>"
        "<i style='width:48%;margin:0 1%'></i>"
        "<i style='width:48%;margin:0 1%' id=h></i></div>"));
    CHECK(parity_box(&page, "a")->x == 155 && parity_box(&page, "b")->x == 309
          && parity_box(&page, "b")->y == 0 && parity_box(&page, "c")->y == 20);
    CHECK(parity_box(&page, "d")->x == 309 && parity_box(&page, "e")->x == 0
          && parity_box(&page, "d")->y == parity_box(&page, "l")->y);
    CHECK(parity_box(&page, "f")->x == 309 && parity_box(&page, "g")->x == 0
          && parity_box(&page, "f")->y == parity_box(&page, "n")->y);
    CHECK(parity_box(&page, "h")->y == parity_box(&page, "m")->y);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* `unset`, `initial` and `revert` undo what an earlier rule set. */
static int test_survey_reset_values(void)
{
    ParityPage page;
    CHECK(parity_page_load(
        &page,
        "<style>body{margin:0}.g{display:grid;grid-template-columns:"
        "repeat(4,100px)}i{height:10px}"
        "#a{grid-column:3}#a{grid-column:unset}#b{grid-row:4}#b{grid-row:unset}"
        "#c{grid-area:3/1/5/4;grid-area:initial}"
        "#d{grid-column-start:2;grid-column-start:revert}"
        "#o{grid-auto-flow:column;grid-auto-flow:unset}"
        "#e{width:80px;max-width:30px;max-width:revert;height:10px}"
        "#f{columns:2;columns:unset}p{margin:0;height:10px}</style>"
        "<div class=g><i id=a></i><i id=b></i><i id=c></i><i id=d></i></div>"
        "<div class=g id=o><i></i><i></i><i></i><i></i><i id=h></i></div>"
        "<div id=e></div><div id=f><p id=j></p><p id=k></p></div>"));
    static const char ids[4][2] = {"a", "b", "c", "d"};
    for (int at = 0; at < 4; at++) {
        const LayoutNodeBox *box = parity_box(&page, ids[at]);
        CHECK(box->x == at * 100 && box->y == 0 && box->width == 100);
    }
    CHECK(parity_box(&page, "h")->x == 0
          && parity_box(&page, "e")->width == 80);
    CHECK(parity_box(&page, "j")->x == parity_box(&page, "k")->x);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A side with a style but no width is `medium`; one with a width but no
   style takes no room. */
static int test_survey_border_defaults(void)
{
    ParityPage page;
    CHECK(parity_page_load(
        &page,
        "<style>body{margin:0}div{height:20px}</style>"
        "<div id=a style='border-style:solid'></div>"
        "<div id=b style='border-width:5px'></div>"
        "<div id=c style='border-left-style:dotted'><p id=d></p></div>"
        "<div id=e style='border:2px solid;border-width:unset'></div>"
        "<div id=f style='border:9px solid;border-style:unset'></div>"
        "<div id=g style='border:0 none;border-block-style:none solid;"
        "border-width:4px;border-inline-start-style:solid'><p id=h></p>"
        "</div>"));
    CHECK(parity_box(&page, "a")->height == 26);
    CHECK(parity_box(&page, "b")->height == 20);
    CHECK(parity_box(&page, "c")->height == 20
          && parity_box(&page, "d")->x == 3);
    CHECK(parity_box(&page, "e")->height == 26);
    CHECK(parity_box(&page, "f")->height == 20);
    CHECK(parity_box(&page, "g")->height == 24
          && parity_box(&page, "h")->x == 4);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Generated text takes the element's inherited values and keeps the space
   it ends with; an inline box's negative margins move what follows. */
static int test_survey_generated_text(void)
{
    ParityPage page;
    CHECK(parity_page_load(
        &page,
        "<style>body{margin:0;font:16px/20px sans-serif}"
        "#a{line-height:50px}#a::after{content:'block';display:block}"
        ".t{float:left;clear:left}.p a::before{content:', '}"
        ".q a::before{content:','}.s::after{content:'- ';padding-right:9px}"
        ".u::after{content:'-';padding-right:9px}"
        ".v::before{content:'advert';display:block;"
        "text-transform:uppercase}"
        "</style><div id=a>a</div><div class=v></div>"
        "<div class='t p' id=b><a>x</a></div>"
        "<div class='t q' id=c><a>x</a></div>"
        "<div class=t id=k><i class=s></i>x</div>"
        "<div class=t id=l><i class=u></i>x</div>"
        "<div class=t><i id=d style='margin-left:-7px'>dd</i>"
        "<i id=e style='margin-left:-7px'>ee</i>"
        "<i id=f style='margin-right:-9px'>ff</i><i id=g>gg</i></div>"));
    CHECK(parity_box(&page, "a")->height == 100);
    CHECK(parity_box(&page, "b")->width > parity_box(&page, "c")->width);
    const DrawCommand *label = survey_text(&page.layout, "advert");
    CHECK(label != NULL && draw_command_text_transform(label)
                               == TEXT_TRANSFORM_UPPERCASE);
    CHECK(parity_box(&page, "k")->width > parity_box(&page, "l")->width);
    const LayoutNodeBox *d = parity_box(&page, "d");
    const LayoutNodeBox *e = parity_box(&page, "e");
    const LayoutNodeBox *f = parity_box(&page, "f");
    const LayoutNodeBox *g = parity_box(&page, "g");
    CHECK(d->x == -7 && e->x == d->x + d->width - 7
          && g->x == f->x + f->width - 9);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A later plain value replaces an earlier em or rem value of the same rule,
   including through a shorthand; other properties keep their own values. */
static int test_survey_later_plain_value(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<style>body{margin:0;font-size:14px}div{height:10px}"
        "#a{padding-bottom:1em;padding-bottom:3px}"
        "#b{width:2em;width:30px;font-size:20px}"
        "#c{font-size:2rem;font-size:inherit;width:2em}"
        "#d{padding:1em;padding-bottom:0;max-width:5em;max-height:4px}"
        "#e{margin-left:1em;margin:0 0 0 7px}"
        "#f{width:100px;width:2em}"
        "#g{border-top-left-radius:1em;padding:1px;padding-left:1em}"
        "</style><div id=a></div><div id=b></div><div id=c></div>"
        "<div id=d></div><div id=e></div><div id=f></div>"
        "<div id=g></div>"));
    const LayoutNodeBox *a = parity_box(&page, "a");
    const LayoutNodeBox *b = parity_box(&page, "b");
    const LayoutNodeBox *c = parity_box(&page, "c");
    const LayoutNodeBox *d = parity_box(&page, "d");
    const LayoutNodeBox *e = parity_box(&page, "e");
    const LayoutNodeBox *f = parity_box(&page, "f");
    const LayoutNodeBox *g = parity_box(&page, "g");
    CHECK(a != NULL && b != NULL && c != NULL && d != NULL && e != NULL
          && f != NULL && g != NULL);
    CHECK(a->height == 13);
    CHECK(b->width == 30);
    CHECK(c->width == 28);
    CHECK(d->width == 98 && d->height == 18);
    CHECK(e->x == 7);
    CHECK(f->width == 28);
    CHECK(g->height == 12);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A percentage of an unknown height is automatic, so a ratio still sizes the
   box; a known one is used as before. */
static int test_survey_ratio_with_percentage_height(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.o{width:60px}"
        ".r{aspect-ratio:2/1;height:100%}</style>"
        "<div class=o><div class=r id=a></div></div>"
        "<div class=o><div style='height:100%'><div class=r id=b"
        " style='display:flex;position:relative'>"
        "<i id=fill style='position:absolute;width:100%;height:100%'></i>"
        "</div></div></div>"
        "<div class=o><div class=r id=c"
        " style='box-sizing:border-box;padding:5px'></div></div>"
        "<div class=o style='height:50px'><div class=r id=d"
        " style='width:60px'></div></div>"));
    const LayoutNodeBox *a = parity_box(&page, "a");
    const LayoutNodeBox *b = parity_box(&page, "b");
    const LayoutNodeBox *fill = parity_box(&page, "fill");
    const LayoutNodeBox *c = parity_box(&page, "c");
    const LayoutNodeBox *d = parity_box(&page, "d");
    CHECK(a != NULL && a->width == 60 && a->height == 30);
    CHECK(b != NULL && b->width == 60 && b->height == 30);
    CHECK(fill != NULL && fill->width == 60 && fill->height == 30);
    CHECK(c != NULL && c->width == 60 && c->height == 30);
    CHECK(d != NULL && d->width == 60 && d->height == 50);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A shrink-to-fit box counts the space beside a generated box, and a floated
   one, exactly as it does for the same content written out. */
static int test_survey_generated_box_widths(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.f{float:left;clear:left}"
        "i{display:inline-block;width:14px;height:9px}"
        "b{float:left;width:14px;height:9px}"
        ".p::before,.q::after{content:'';display:inline-block;width:14px;"
        "height:9px}.l::before{content:'';float:left;width:14px;height:9px}"
        ".r::after{content:'';float:right;width:14px;height:9px}</style>"
        "<div class='f p' id=a> one</div><div class=f id=a2><i></i> one</div>"
        "<div class='f p' id=b>one</div><div class=f id=b2><i></i>one</div>"
        "<div class='f q' id=c>one </div><div class=f id=c2>one <i></i></div>"
        "<div class='f p q' id=d> one </div>"
        "<div class=f id=d2><i></i> one <i></i></div>"
        "<div class='f l' id=e> one</div><div class=f id=e2><b></b> one</div>"
        "<div class='f r' id=g>one</div><div class=f id=g2><b></b>one</div>"));
    static const char *const pairs[][2] = {
        {"a", "a2"}, {"b", "b2"}, {"c", "c2"}, {"d", "d2"}, {"e", "e2"},
        {"g", "g2"}};
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        const LayoutNodeBox *box = parity_box(&page, pairs[i][0]);
        const LayoutNodeBox *same = parity_box(&page, pairs[i][1]);
        CHECK(box != NULL && same != NULL && box->width == same->width);
        CHECK(box->height == same->height);
    }
    CHECK(parity_box(&page, "a")->width > parity_box(&page, "b")->width);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A box with its own formatting context sits beside the floats before it,
   its margins overlapping them: the picture-and-text pattern. */
static int test_survey_blocks_beside_floats(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.f{float:left;clear:left}"
        "i{float:left;width:20px;height:20px}u{float:right;width:30px;"
        "height:20px}b{display:block;width:50px;height:12px}"
        ".o{overflow:hidden}.w{width:200px;overflow:hidden}"
        ".w b{width:auto;overflow:hidden}</style>"
        "<div class=f id=plain><i></i><b></b></div>"
        "<div class=f id=beside><i></i><b class=o id=inner></b></div>"
        "<div class=f id=both><i></i><u></u><b class=o"
        " style='margin-left:10px'></b></div>"
        "<div class=f id=wide><i></i><b class=o style='margin-left:26px'></b>"
        "</div><div class=f id=again><i></i><b></b><u></u></div>"
        "<div style='clear:both'></div>"
        "<div class=w><i></i><b id=a style='margin-left:26px'></b></div>"
        "<div class=w><i></i><b id=b style='margin-left:10px'></b></div>"
        "<div class=w><i></i><u></u><b id=c style='margin:0 40px 0 25px'></b>"
        "</div><div class=w><i></i><b id=d style='margin-left:-5px'></b></div>"
        "<div class=w><i></i><b id=e style='margin:0 auto;width:60px'></b>"
        "</div>"));
    static const struct { const char *id; int width; } fits[] = {
        {"plain", 50}, {"beside", 70}, {"both", 100}, {"wide", 76},
        {"again", 50}};
    for (size_t i = 0; i < sizeof(fits) / sizeof(fits[0]); i++) {
        const LayoutNodeBox *box = parity_box(&page, fits[i].id);
        CHECK(box != NULL && box->width == fits[i].width);
    }
    CHECK(parity_box(&page, "inner")->x == 20
          && parity_box(&page, "beside")->height == 20);
    static const struct { const char *id; int x, width; } placed[] = {
        {"a", 26, 174}, {"b", 20, 180}, {"c", 25, 135}, {"d", 20, 180},
        {"e", 80, 60}};
    for (size_t i = 0; i < sizeof(placed) / sizeof(placed[0]); i++) {
        const LayoutNodeBox *box = parity_box(&page, placed[i].id);
        CHECK(box != NULL && box->x == placed[i].x
              && box->width == placed[i].width);
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A text field's own size is measured at its content box (20 average
   characters, or `size`), padding adds to an authored width, and the frame
   the browser gives it is one thin rounded line. A search field, a push
   button and a field with an authored border keep to their border box or
   their own frame. */
static int test_survey_text_fields(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}div{height:60px}"
        ".p{width:100px;padding:8px 10px;border:1px solid red}</style>"
        "<div><input id=plain></div><div><input id=sized size=10></div>"
        "<div><input id=padded class=p></div>"
        "<div><input id=search type=search class=p></div>"
        "<div><textarea id=area class=p></textarea></div>"
        "<div><textarea id=default></textarea></div>"
        "<div><button id=button>Go</button></div>"
        "<div style='width:60px'><input id=narrow></div>"
        "<div><textarea id=text style='height:90px'>word</textarea></div>"));
    const struct { const char *id; int width, height; } sizes[] = {
        {"plain", 153, 21}, {"sized", 83, 21}, {"padded", 122, 33},
        {"search", 100, 33}, {"default", 182, 0}, {"area", 122, 0},
        {"narrow", 153, 21},
    };
    for (size_t at = 0; at < sizeof(sizes) / sizeof(sizes[0]); at++) {
        const LayoutNodeBox *box = parity_box(&page, sizes[at].id);
        CHECK(box != NULL && box->width == sizes[at].width);
        CHECK(sizes[at].height == 0 || box->height == sizes[at].height);
    }
    const LayoutNodeBox *plain = parity_box(&page, "plain");
    const LayoutNodeBox *button = parity_box(&page, "button");
    unsigned frames = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type != DRAW_STROKE_RECT) continue;
        for (unsigned at = 0; at < 2; at++) {
            const LayoutNodeBox *box = at == 0 ? plain : button;
            if (command->x != box->x || command->y != box->y) continue;
            CHECK(command->scale == 1 && command->color == 0x767676
                  && command->radius != 0
                  && command->width == box->width);
            frames++;
        }
    }
    CHECK(frames == 2);
    /* Text starts at the top of a tall area. */
    const LayoutNodeBox *text = parity_box(&page, "text");
    const DrawCommand *word = survey_text(&page.layout, "word");
    CHECK(word != NULL && word->y == text->y + 3);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* <progress> and <meter> draw a track filled up to their value and keep
   their fallback text to themselves. */
static int test_survey_bars(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font-size:16px}div{height:30px}"
        "</style><div><progress id=half max=100 value=50>50%</progress></div>"
        "<div><progress id=over max=2 value=9></progress></div>"
        "<div><progress id=none>wait</progress></div>"
        "<div><meter id=good value=.6></meter></div>"
        "<div><meter id=bad max=10 low=3 high=7 optimum=9 value=2></meter>"
        "</div>"));
    const struct { const char *id; int width, filled; uint32_t color; }
        bars[] = {
        {"half", 160, 80, 0x0075ff}, {"over", 160, 160, 0x0075ff},
        {"none", 160, 0, 0x0075ff}, {"good", 80, 48, 0x107c10},
        {"bad", 80, 16, 0xd83b01},
    };
    for (size_t at = 0; at < sizeof(bars) / sizeof(bars[0]); at++) {
        const LayoutNodeBox *box = parity_box(&page, bars[at].id);
        CHECK(box != NULL && box->width == bars[at].width
              && box->height == 16);
        int filled = 0;
        for (size_t i = 0; i < page.layout.count; i++) {
            const DrawCommand *command = &page.layout.commands[i];
            if (command->type == DRAW_FILL_RECT && command->x == box->x
                && command->y >= box->y && command->y < box->y + box->height
                && command->color == bars[at].color)
                filled = command->width;
        }
        CHECK(filled == bars[at].filled);
    }
    CHECK(survey_text(&page.layout, "50%") == NULL
          && survey_text(&page.layout, "wait") == NULL);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Quirks mode's line height quirk: a <br> gives height only to a line that
   has nothing else on it. */
static int test_survey_quirks_line_breaks(void)
{
    static const char body[] =
        "<style>body{margin:0;font-size:20px;line-height:30px}"
        "span{font-size:10px;line-height:12px}</style>"
        "<div id=text><span>one</span><br>two</div>"
        "<div id=blank><span>one</span><br><br>two</div>"
        "<div id=image><img width=5 height=5><br>two</div>"
        "<div id=own>one<br>two</div>";
    static const struct { const char *id; int quirks, standard; } cases[] = {
        {"text", 42, 60}, {"blank", 72, 90}, {"image", 35, 60}, {"own", 60, 60}
    };
    for (int standard = 0; standard < 2; standard++) {
        char html[640];
        snprintf(html, sizeof(html), "%s%s",
                 standard ? "<!doctype html>" : "<html>", body);
        ParityPage page;
        CHECK(parity_page_load(&page, html));
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            const LayoutNodeBox *box = parity_box(&page, cases[i].id);
            CHECK(box != NULL);
            int want = standard ? cases[i].standard : cases[i].quirks;
            if (box->height != want)
                printf("line break %s standard=%d: %d, not %d\n",
                       cases[i].id, standard, box->height, want);
            CHECK(box->height == want);
        }
        CHECK(parity_page_destroy(&page));
    }
    return 0;
}

static int test_site_survey(void)
{
    puts("test: text breaks after hyphens and around dashes");
    CHECK(test_survey_text_breaks() == 0);
    puts("test: a web font borrows the characters it lacks");
    CHECK(test_survey_web_font_borrows_glyphs() == 0);
    puts("test: borders, gradients, tracks and insets from surveyed sites");
    CHECK(test_survey_box_rules() == 0);
    CHECK(test_survey_alt_text_wraps() == 0);
    puts("test: inline boxes paint on every line they cover");
    CHECK(test_survey_empty_inline_box() == 0);
    CHECK(test_survey_inline_boxes() == 0);
    puts("test: pictures turn and mirror in every fit");
    CHECK(test_survey_turned_pictures() == 0);
    CHECK(test_survey_turned_sprite_and_faded_picture() == 0);
    CHECK(test_survey_mirrored_boxes() == 0);
    puts("test: text strokes outline their text");
    CHECK(test_survey_text_stroke() == 0);
    CHECK(test_survey_calc_scale() == 0);
    puts("test: families, built-in styles and selectors of surveyed sites");
    /* Each reports its own failure. */
    int failures = test_survey_joined_text();
    failures += test_survey_later_plain_value();
    failures += test_survey_ratio_with_percentage_height();
    failures += test_survey_text_fields();
    failures += test_survey_bars();
    failures += test_survey_generated_box_widths();
    failures += test_survey_blocks_beside_floats();
    failures += test_survey_percentage_columns();
    failures += test_survey_reset_values();
    failures += test_survey_generated_text();
    failures += test_survey_border_defaults();
    failures += test_survey_row_contributions();
    failures += test_survey_floated_inline_blocks();
    failures += test_survey_clipped_late_box();
    failures += test_survey_dialogs();
    failures += test_survey_markers();
    failures += test_survey_margin_math();
    failures += test_survey_marker_sides();
    failures += test_survey_moved_items();
    failures += test_survey_floats_share_line();
    failures += test_survey_positioned_heights();
    failures += test_survey_translations();
    failures += test_survey_picture_sizes();
    failures += test_survey_generated_bidi();
    failures += test_survey_fallback_families();
    failures += test_survey_normal_line_height();
    failures += test_survey_struck_text();
    failures += test_survey_element_defaults();
    failures += test_survey_type_scale_selectors();
    failures += test_survey_control_widths();
    failures += test_survey_generated_items();
    failures += test_survey_static_pseudos();
    failures += test_survey_grid_text_alignment();
    failures += test_survey_item_text_direction();
    failures += test_survey_inherited_sizes();
    failures += test_survey_positioned_picture();
    failures += test_survey_select_label();
    failures += test_survey_anchored_boxes();
    failures += test_survey_narrow_boxes();
    failures += test_survey_table_defaults();
    failures += test_survey_block_tables();
    failures += test_survey_bullets();
    failures += test_survey_table_height();
    failures += test_survey_collapsed_borders();
    failures += test_survey_fixed_repeat();
    failures += test_survey_labeled_cells();
    failures += test_survey_line_height_unit();
    failures += test_survey_balanced_heading();
    failures += test_survey_rotated_picture();
    failures += test_survey_background_sized_away();
    failures += test_survey_icon_box_baseline();
    failures += test_survey_vertical_lengths();
    failures += test_survey_blanks_beside_icons();
    failures += test_survey_text_after_larger_word();
    failures += test_survey_static_positions();
    failures += test_survey_column_rules();
    failures += test_survey_fixed_table_columns();
    failures += test_survey_padded_table_row();
    failures += test_survey_missing_picture_text();
    failures += test_survey_generated_pictures();
    puts("test: a custom property that refers to itself is invalid");
    failures += test_survey_variable_cycle();
    puts("test: a <br> after smaller text in quirks mode");
    failures += test_survey_quirks_line_breaks();
    CHECK(failures == 0);
    return 0;
}

typedef struct {
    const char *id;
    int x, y, width, height;
} BoxExpectation;

/* Reports every box that differs and returns how many do. */
static int box_differences(ParityPage *page, const BoxExpectation *expected,
                           size_t count)
{
    int differences = 0;
    for (size_t i = 0; i < count; i++) {
        const BoxExpectation *want = &expected[i];
        const LayoutNodeBox *box = parity_box(page, want->id);
        if (box != NULL && box->x == want->x && box->y == want->y
            && box->width == want->width && box->height == want->height)
            continue;
        fprintf(stderr, "box %s: got %d,%d %dx%d, want %d,%d %dx%d\n",
                want->id, box ? box->x : -1, box ? box->y : -1,
                box ? box->width : -1, box ? box->height : -1, want->x,
                want->y, want->width, want->height);
        differences++;
    }
    return differences;
}

static const DrawCommand *fill_command(const LayoutDocument *layout,
                                       uint32_t color)
{
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if ((command->type == DRAW_FILL_RECT
             || command->type == DRAW_ROTATED_FILL)
            && command->color == color) return command;
        if (draw_command_turned(command)
            && layout_drawn_command(layout, command)->color == color)
            return command;
    }
    return NULL;
}

/* Percentage heights refer to the settled row, a row-locked item adds an
   implicit column, an empty track takes no pixel, and tracks past the limit
   leave the ones before them in place. */
static int test_boxes_grid_tracks(void)
{
    ParityPage page;
    CHECK(parity_page_load(
        &page,
        "<!doctype html><style>body{margin:0;font:10px/10px monospace}"
        ".g{display:grid;width:100px}.two{grid-template-columns:50px 50px}"
        "</style>"
        "<div class='g two' style='min-height:60px'><i id=a></i>"
        "<i id=b style='height:100%'></i></div>"
        "<div class='g two' style='align-items:start'>"
        "<i id=c style='height:50%'></i><i id=d style='height:40px'></i></div>"
        "<div class=g style='grid-template-columns:50px;"
        "grid-auto-columns:30px'><i id=e style='grid-row:1'>a</i>"
        "<i id=f style='grid-row:1'>b</i><i id=h>c</i></div>"
        "<div class=g style='grid-template-columns:auto minmax(0,1fr) auto'>"
        "<i style='width:50px'></i><i id=l></i>"
        "<i id=m style='width:50px;height:10px'></i></div>"
        "<div class=g style='grid-template-columns:repeat(39,3px) 1fr'>"
        "<i id=n style='grid-column:30'>n</i></div>"
        "<div class=g style='grid-template-columns:"
        "repeat(20,3px) [mid] repeat(20,2px) [end]'>"
        "<i id=o style='grid-column:mid'>n</i></div>"));
    static const BoxExpectation expected[] = {
        {"a", 0, 0, 50, 60}, {"b", 50, 0, 50, 60},
        {"c", 0, 60, 50, 20}, {"d", 50, 60, 50, 40},
        {"e", 0, 100, 50, 10}, {"f", 50, 100, 30, 10}, {"h", 0, 110, 50, 10},
        {"l", 50, 120, 0, 10}, {"m", 50, 120, 50, 10},
        {"n", 87, 130, 3, 10}, {"o", 60, 140, 2, 10}
    };
    CHECK(box_differences(&page, expected,
                          sizeof(expected) / sizeof(expected[0])) == 0);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A toggle without its native look shows its own generated box, which
   follows the checked state. */
static int test_boxes_styled_toggle(void)
{
    ParityPage page;
    CHECK(parity_page_load(
        &page,
        "<!doctype html><style>body{margin:0;line-height:0}"
        "input{appearance:none;margin:0;width:40px;height:20px}"
        "input::before{content:'';display:block;width:20px;height:20px;"
        "background:#ff0000}"
        "input:checked::before{margin-left:20px;background:#00ff00}</style>"
        "<input type=checkbox><input type=checkbox checked>"));
    const DrawCommand *off = fill_command(&page.layout, 0xff0000);
    const DrawCommand *on = fill_command(&page.layout, 0x00ff00);
    CHECK(off != NULL && off->x == 0 && off->width == 20);
    CHECK(on != NULL && on->x == 60 && on->width == 20);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A select with `multiple` or a size shows that many rows and marks the
   chosen ones; an image button without its picture is a button that shows
   its alternative text. */
static int test_boxes_list_and_image_controls(void)
{
    ParityPage page;
    CHECK(parity_page_load(
        &page,
        "<!doctype html><style>body{margin:0}select{font:10px/10px monospace;"
        "width:80px;display:block}</style>"
        "<select id=s size=3><option id=s1>One<option id=s2 selected>Two"
        "<option>Three<option>Four</select>"
        "<select id=u multiple><optgroup label=Group><option id=u1>One"
        "</optgroup></select>"
        "<select id=v><option>Menu one<option>Menu two</select>"
        "<input type=image src=missing.png alt='Search now'>"
        "<div style='display:grid;height:70px'><button></button></div>"));
    static const BoxExpectation expected[] = {
        {"s", 0, 0, 80, 41}, {"s1", 1, 1, 78, 13}, {"s2", 1, 14, 78, 13},
        {"u", 0, 41, 80, 54}
    };
    CHECK(box_differences(&page, expected,
                          sizeof(expected) / sizeof(expected[0])) == 0);
    const DrawCommand *chosen = fill_command(&page.layout, 0xcecece);
    CHECK(chosen != NULL && chosen->x == 1 && chosen->y == 14
          && chosen->width == 78);
    CHECK(survey_text(&page.layout, "Three") != NULL
          && survey_text(&page.layout, "Group") != NULL
          && survey_text(&page.layout, "one") != NULL
          && survey_text(&page.layout, "two") == NULL);
    CHECK(survey_text(&page.layout, "Search now") != NULL);
    /* The face of a stretched button fills it. */
    const DrawCommand *face = NULL;
    for (size_t i = 0; i < page.layout.count; i++)
        if (page.layout.commands[i].color == 0xefefef
            && page.layout.commands[i].width > 400)
            face = &page.layout.commands[i];
    CHECK(face != NULL && face->height == 68);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* The picture of an image button is its content and is not drawn a second
   time behind it. */
static int test_boxes_image_button_picture(void)
{
#define BUTTON_PICTURE "src='data:image/svg+xml,<svg width=\"16\" " \
    "height=\"8\"><path d=\"M0 0h16v8H0Z\"/></svg>'"
    ParityPage page;
    CHECK(parity_page_load(
        &page,
        "<!doctype html><style>body{margin:0;line-height:0}</style>"
        "<input id=a type=image " BUTTON_PICTURE ">"
        "<input id=b type=image width=32 " BUTTON_PICTURE ">"
        "<input id=c type=image " BUTTON_PICTURE
        " style='display:block;width:32px'>"));
#undef BUTTON_PICTURE
    ImageResources images = {0};
    CHECK(images_load_external(&page.document, &page.sheet, &images,
        &page.budget, "https://button.test/", "https://button.test/",
        NULL, 8, 64 * 1024, 32 * 1024, 64 * 1024, 1000, NULL, NULL));
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, NULL, &images, 480);
    CHECK(page.layout_ready);
    static const BoxExpectation expected[] = {
        {"a", 0, 8, 16, 8}, {"b", 16, 0, 32, 16}, {"c", 0, 16, 32, 16}
    };
    CHECK(box_differences(&page, expected,
                          sizeof(expected) / sizeof(expected[0])) == 0);
    size_t drawn = 0, text = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        drawn += page.layout.commands[i].type == DRAW_IMAGE;
        text += page.layout.commands[i].type == DRAW_TEXT;
    }
    CHECK(drawn == 3 && text == 0 && page.layout.control_count == 3);
    layout_destroy(&page.layout); page.layout_ready = false;
    images_destroy(&images);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A line that ends at a soft hyphen shows it, <q> brings its own marks
   unless a rule takes them away, and letter-spacing takes percentages of the
   font size. */
static int test_boxes_text_marks(void)
{
    ParityPage page;
    CHECK(parity_page_load(
        &page,
        "<!doctype html><style>body{margin:0;font:20px/20px monospace}"
        ".n q::before,.n q::after{content:none}div{float:left;clear:left}"
        "</style><div id=broken style='width:65px'>abcd&shy;efgh</div>"
        "<div id=whole style='width:300px'>ijkl&shy;mnop</div>"
        "<div>x <q>in <q>deep</q></q></div><div class=n><q>bare</q></div>"
        "<div id=plain>abcd</div>"
        "<div id=spaced style='letter-spacing:50%'>abcd</div>"
        "<div id=ex style='width:4ex'></div>"));
    size_t hyphens = 0, open = 0, inner = 0, close = 0, inner_close = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type != DRAW_TEXT) continue;
        if (command->text_length == 1 && command->text[0] == '-') {
            hyphens++;
            CHECK(command->y == 0);
        }
        if (command->text_length != 3) continue;
        open += memcmp(command->text, "\xe2\x80\x9c", 3) == 0;
        close += memcmp(command->text, "\xe2\x80\x9d", 3) == 0;
        inner += memcmp(command->text, "\xe2\x80\x98", 3) == 0;
        inner_close += memcmp(command->text, "\xe2\x80\x99", 3) == 0;
    }
    CHECK(hyphens == 1 && open == 1 && close == 1 && inner == 1
          && inner_close == 1);
    CHECK(parity_box(&page, "broken")->height == 40
          && parity_box(&page, "whole")->height == 20);
    CHECK(parity_box(&page, "spaced")->width
              == parity_box(&page, "plain")->width + 40);
    CHECK(parity_box(&page, "ex")->width == 40);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Boxes lean, turn and stretch, and their text with them. */
static int test_boxes_leaning(void)
{
    ParityPage page;
    CHECK(parity_page_load(
        &page,
        "<!doctype html><style>body{margin:0;font:10px/20px monospace}"
        "div{width:100px;height:20px;margin-bottom:20px}</style>"
        "<div style='background:#010000;transform:skewX(-20deg)'>lean</div>"
        "<div style='background:#020000;transform:rotate(5deg)'>turn</div>"
        "<div style='background:#030000;transform:rotate(45deg)'>flat</div>"
        "<div style='background:#040000;transform:skewY(-5deg)'>rise</div>"
        "<div style='background:#050000;"
        "transform:translateX(40px) scale(1,.5)'>move</div>"
        "<div style='writing-mode:vertical-rl;transform:rotate(180deg)'>"
        "label</div>"));
    CHECK(fill_command(&page.layout, 0x010000)->type == DRAW_TURNED);
    CHECK(fill_command(&page.layout, 0x020000)->type == DRAW_ROTATED_FILL);
    CHECK(fill_command(&page.layout, 0x030000)->type == DRAW_ROTATED_FILL);
    CHECK(fill_command(&page.layout, 0x040000)->type == DRAW_TURNED);
    const DrawCommand *flat = fill_command(&page.layout, 0x050000);
    CHECK(flat->type == DRAW_FILL_RECT && flat->x == 40 && flat->y == 165
          && flat->width == 100 && flat->height == 10);
    CHECK(survey_text(&page.layout, "turn") == NULL);
    size_t turned = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *drawn = layout_drawn_command(
            &page.layout, &page.layout.commands[i]);
        turned += page.layout.commands[i].type == DRAW_TURNED
            && drawn->type == DRAW_TEXT;
    }
    CHECK(turned == 5);
    const DrawCommand *label = survey_text(&page.layout, "label");
    CHECK(label != NULL && draw_command_rotation_quadrants(label) == 0);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_boxes_and_controls(void)
{
    puts("test: grid tracks, list boxes, image buttons, marks and leaning boxes");
    int failures = test_boxes_grid_tracks();
    failures += test_boxes_styled_toggle();
    failures += test_boxes_list_and_image_controls();
    failures += test_boxes_image_button_picture();
    failures += test_boxes_text_marks();
    failures += test_boxes_leaning();
    CHECK(failures == 0);
    return 0;
}

/* Inline boxes, generated boxes and controls against what a standards
   browser lays out for the same few elements. */

typedef struct {
    ParityPage page;
    FontSet fonts;
} InlinePage;

static bool inline_page_load(InlinePage *inline_page, const char *html)
{
    ParityPage *page = &inline_page->page;
    inline_page->fonts = (FontSet) {0};
    if (!parity_page_load(page, html)
        || !font_set_load_selected(&inline_page->fonts, &page->budget,
               TILEFINCH_TEST_SANS_FONT, NULL, NULL, NULL, NULL, NULL, NULL,
               2 * MIB, FONT_SET_FACE_SANS)) return false;
    layout_destroy(&page->layout);
    /* Inline elements' boxes are kept only where script can ask for them. */
    page->document.script_realm_bound = true;
    page->layout_ready = layout_build(&page->layout, &page->budget,
        &page->document, &page->sheet, &inline_page->fonts, NULL, 480);
    return page->layout_ready;
}

static bool inline_page_destroy(InlinePage *inline_page)
{
    font_set_destroy(&inline_page->fonts);
    return parity_page_destroy(&inline_page->page);
}

/* A price: raised cents beside big digits, in a centered inline block. */
static int test_vertical_align_moves_children_together(void)
{
    InlinePage page;
    CHECK(inline_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/20px sans-serif}"
        "span{vertical-align:middle}sup{position:relative;top:-6px;"
        "vertical-align:baseline;font-size:10px}</style>"
        "<p id=one style='margin:0'><span>10<sup>99</sup></span> per month</p>"
        "<p id=two style='margin:0'>x <span style='vertical-align:text-top;"
        "font-size:10px;line-height:10px'>top</span></p>"));
    const LayoutDocument *layout = &page.page.layout;
    const DrawCommand *digits = text_command(layout, "10");
    const DrawCommand *cents = text_command(layout, "99");
    CHECK(digits && cents);
    int digit_line = digits->y + font_line_baseline_at_size(
        &page.fonts.sans, 16 * 64, digits->height);
    int cent_line = cents->y + font_line_baseline_at_size(
        &page.fonts.sans, 10 * 64, cents->height);
    CHECK(cent_line == digit_line - 6);
    CHECK(parity_box(&page.page, "one")->height <= 24);
    const DrawCommand *plain = text_command(layout, "x");
    const DrawCommand *top = text_command(layout, "top");
    CHECK(plain && top && top->y < plain->y + 8);
    CHECK(inline_page_destroy(&page));
    return 0;
}

static int test_generated_box_text_alignment(void)
{
    InlinePage page;
    CHECK(inline_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/20px sans-serif}"
        "b::before{content:'Q';width:60px;height:60px;background:#f00;"
        "display:flex;align-items:center;justify-content:center}"
        "i{position:relative;display:block;height:40px}"
        "i::after{content:'R';position:absolute;left:0;top:0;min-width:50px;"
        "background:#0f0;text-align:center}</style><b></b><i></i>"));
    const LayoutDocument *layout = &page.page.layout;
    const DrawCommand *first = text_command(layout, "Q");
    const DrawCommand *box = parity_fill(layout, 0xff0000u, 0);
    CHECK(first && box && box->width == 60 && box->height == 60);
    CHECK(abs(2 * first->x + first->width - 2 * box->x - 60) <= 2);
    CHECK(abs(2 * first->y + first->height - 2 * box->y - 60) <= 2);
    const DrawCommand *second = text_command(layout, "R");
    box = parity_fill(layout, 0x00ff00u, 0);
    CHECK(second && box && box->width == 50);
    CHECK(abs(2 * second->x + second->width - 2 * box->x - 50) <= 2);
    CHECK(inline_page_destroy(&page));
    return 0;
}

/* The background of an inline box covers the pictures in it, and is there
   when it holds nothing else. */
static int test_inline_background_spans_pictures(void)
{
    InlinePage page;
    CHECK(inline_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/20px sans-serif}"
        "span{padding:0 5px;background:#f00}span+span{background:#0f0}"
        "i{display:inline-block;width:20px;height:10px}</style>"
        "<p>a <span id=one><i></i>word</span> <span id=two><i></i></span></p>"));
    const LayoutDocument *layout = &page.page.layout;
    const DrawCommand *word = text_command(layout, "word");
    const DrawCommand *fill = parity_fill(layout, 0xff0000u, 0);
    CHECK(word && fill && fill->x == word->x - 25);
    CHECK(fill->x + fill->width == word->x + word->width + 5);
    CHECK(parity_box(&page.page, "one")->x == fill->x);
    fill = parity_fill(layout, 0x00ff00u, 0);
    CHECK(fill && fill->width == 30 && fill->height >= 16);
    CHECK(inline_page_destroy(&page));
    return 0;
}

static int test_preserved_space_breaks_before_nowrap(void)
{
    InlinePage page;
    CHECK(inline_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/20px sans-serif}"
        "div{white-space:pre-wrap;width:120px}span{white-space:nowrap}</style>"
        "<div id=box>install now <span>long-package-name</span></div>"));
    CHECK(parity_box(&page.page, "box")->height == 40);
    CHECK(text_command(&page.page.layout, "long-package-name")->x == 0);
    CHECK(inline_page_destroy(&page));
    return 0;
}

static int test_link_covers_its_spaces(void)
{
    InlinePage page;
    CHECK(inline_page_load(&page,
        "<!doctype html><style>body{margin:0;font:28px sans-serif}"
        "a{text-decoration:none}</style><a href='#a'>Two words</a>"));
    const LayoutDocument *layout = &page.page.layout;
    const DrawCommand *first = text_command(layout, "Two");
    CHECK(first != NULL && layout->link_count != 0);
    int gap = first->x + first->width + 2;
    bool hit = false;
    for (size_t i = 0; i < layout->link_count; i++)
        hit = hit || (layout->links[i].x <= gap
                      && layout->links[i].x + layout->links[i].width > gap);
    CHECK(hit);
    CHECK(inline_page_destroy(&page));
    return 0;
}

static int test_linked_video_is_a_picture(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><a href='#a'><video id=in></video></a>"
        "<a href='#b'><video id=bl style='display:block'></video></a>"
        "<a href='#c'><video id=own controls></video></a>"
        "<video id=alone></video>"));
    const char *const ids[] = {"in", "bl", "own", "alone"};
    for (size_t i = 0; i < 4; i++) {
        const lxb_dom_node_t *node = parity_box(&page, ids[i])->node;
        bool control = false;
        for (size_t c = 0; c < page.layout.control_count; c++)
            control = control || page.layout.controls[c].node == node;
        CHECK(control == (i >= 2));
    }
    CHECK(page.layout.link_count >= 2);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Only a picture wider than its box is fitted; its margins may overflow. */
static int test_picture_margins_do_not_shrink_it(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}div{width:24px}</style>"
        "<div><svg id=small width=18 height=18 style='margin:8px'></svg></div>"));
    CHECK(parity_box(&page, "small")->width == 18);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A generated box takes its place from an anchor inside its element. */
static int test_generated_box_anchor(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}#p{position:relative;height:60px}"
        "#a{anchor-name:--a;position:absolute;left:70px;top:20px;width:30px;"
        "height:10px}#p::before{content:'';position:absolute;"
        "position-anchor:--a;background:#f00;inset:anchor(top) anchor(right) "
        "anchor(bottom) anchor(left)}#p::after{content:'';position:absolute;"
        "background:#0f0;width:5px;height:5px;left:anchor(--a right);"
        "top:anchor(--a bottom)}</style><div id=p><b id=a></b></div>"));
    const DrawCommand *fill = parity_fill(&page.layout, 0xff0000u, 0);
    CHECK(fill && fill->x == 70 && fill->y == 20 && fill->width == 30
          && fill->height == 10);
    fill = parity_fill(&page.layout, 0x00ff00u, 0);
    CHECK(fill && fill->x == 100 && fill->y == 30);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* An absolute flex child whose place waits for a height or an anchor still
   paints below the positioned items after it. */
static int test_waiting_flex_child_paints_in_tree_order(void)
{
    static const char *const pages[] = {
        "<!doctype html><style>body{margin:0}#o{position:relative}"
        "#f{display:flex}i{position:absolute;inset:0;background:#f00}"
        "b{position:relative;width:20px;height:20px;background:#0f0}</style>"
        "<div id=o><div id=f><i></i><b></b></div></div>",
        "<!doctype html><style>body{margin:0}#f{display:flex;"
        "position:relative}i{position:absolute;position-anchor:--a;"
        "inset:anchor(top) anchor(right) anchor(bottom) anchor(left);"
        "background:#f00}b{anchor-name:--a;position:relative;width:20px;"
        "height:20px;background:#0f0}</style>"
        "<div id=f><i></i><b></b></div>"
    };
    for (size_t i = 0; i < 2; i++) {
        ParityPage page;
        CHECK(parity_page_load(&page, pages[i]));
        const DrawCommand *below = parity_fill(&page.layout, 0xff0000u, 0);
        const DrawCommand *above = parity_fill(&page.layout, 0x00ff00u, 0);
        CHECK(below && above && below->width >= 20);
        size_t below_at = 0, above_at = 0;
        for (size_t at = 0; at < page.layout.count; at++) {
            size_t command = page.layout.paint_order == NULL
                ? at : page.layout.paint_order[at];
            if (&page.layout.commands[command] == below) below_at = at;
            if (&page.layout.commands[command] == above) above_at = at;
        }
        CHECK(below_at < above_at);
        CHECK(parity_page_destroy(&page));
    }
    return 0;
}

/* A textarea flows its value like a preformatted block that wraps. */
static int test_textarea_text_flows(void)
{
    InlinePage page;
    CHECK(inline_page_load(&page,
        "<!doctype html><style>body{margin:0}textarea{box-sizing:border-box;"
        "display:block;width:120px;padding:6px;border:0;margin:0;"
        "font:16px/20px sans-serif}</style>"
        "<textarea id=wraps rows=2>alpha beta gamma delta epsilon zeta</textarea>"
        "<textarea id=lines rows=2>one\n\nthree\n</textarea>"
        "<textarea id=off rows=2 wrap=off>north south east west wind</textarea>"
        "<textarea id=hint rows=2 placeholder='ask me anything you like'></textarea>"));
    const LayoutDocument *layout = &page.page.layout;
    const struct { const char *id; int lines; } fields[] = {
        {"wraps", 3}, {"lines", 4}, {"off", 1}, {"hint", 3}
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        const LayoutNodeBox *box = parity_box(&page.page, fields[i].id);
        CHECK(box && box->height == 52);
        int lines = fields[i].lines < 2 ? 2 : fields[i].lines;
        if (i == 0) CHECK(box->content_height >= 12 + 20 * lines);
        else CHECK(box->content_height == 12 + 20 * lines);
    }
    const DrawCommand *first = text_command(layout, "one");
    const DrawCommand *third = text_command(layout, "three");
    CHECK(first && third && first->x == 6 && third->y == first->y + 40);
    const DrawCommand *wide = text_command(layout, "north");
    const DrawCommand *end = text_command(layout, "wind");
    CHECK(wide && end && wide->y == end->y);
    CHECK(inline_page_destroy(&page));
    return 0;
}

/* A box that repeats its edges has them on both sides of each line, and its
   text leaves room for them. */
static int test_cloned_inline_edges(void)
{
    InlinePage page;
    CHECK(inline_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/30px sans-serif}"
        "p{margin:0;width:200px}span{background:#ff0;padding:0 20px}"
        "#cut{background:#0f0}"
        "#all{box-decoration-break:clone}</style>"
        "<p><span id=all>some words that run over several lines</span> end"
        "<p><span id=cut>some words that run over several lines</span>"));
    const LayoutDocument *layout = &page.page.layout;
    unsigned cloned = 0, cut = 0;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *fill = &layout->commands[i];
        if (fill->type != DRAW_FILL_RECT || fill->width <= 0) continue;
        const DrawCommand *text = NULL;
        int right = 0;
        for (size_t at = i + 1u; at < layout->count; at++) {
            const DrawCommand *word = &layout->commands[at];
            if (word->type != DRAW_TEXT
                || word->y >= fill->y + fill->height
                || word->y + word->height <= fill->y
                || word->x >= fill->x + fill->width) continue;
            if (text == NULL) text = word;
            right = word->x + word->width;
        }
        if (text == NULL) continue;
        if (fill->color == 0xffff00) {
            CHECK(fill->x == 0 && text->x == 20 && fill->width <= 200
                  && abs(fill->width - right - 20) <= 1);
            cloned++;
        } else if (fill->color == 0x00ff00) {
            CHECK(text->x == (cut == 0 ? 20 : 0));
            cut++;
        }
    }
    CHECK(cloned >= 2u && cut >= 2u);
    CHECK(inline_page_destroy(&page));
    return 0;
}

/* An annotation stands over the middle of its base, takes no room of its own
   unless it is wider, and hides its parentheses. */
static int test_ruby_annotations(void)
{
    InlinePage page;
    CHECK(inline_page_load(&page,
        "<!doctype html><style>body{margin:0;font:20px sans-serif}"
        "p{margin:0}#fit{display:inline-block}</style>"
        "<p><ruby>base text<rp>(</rp><rt>top</rt><rp>)</rp></ruby>after</p>"
        "<p><ruby>i<rt>muchwider</rt></ruby>tail</p>"
        "<p><span id=fit><ruby>fitting words<rt>x</rt></ruby></span></p>"));
    const LayoutDocument *layout = &page.page.layout;
    const DrawCommand *base = text_command(layout, "base");
    const DrawCommand *top = text_command(layout, "top");
    const DrawCommand *after = text_command(layout, "after");
    CHECK(base && top && after && !text_command(layout, "("));
    CHECK(top->y + top->height <= base->y + 6 && top->height < base->height);
    int width = after->x - base->x;
    CHECK(abs(2 * (top->x - base->x) + top->width - width) <= 3);
    const DrawCommand *narrow = text_command(layout, "i");
    const DrawCommand *wide = text_command(layout, "muchwider");
    const DrawCommand *tail = text_command(layout, "tail");
    CHECK(narrow && wide && tail && narrow->x > 20);
    CHECK(tail->x >= wide->x + wide->width - 1
          && tail->x <= wide->x + wide->width + 1);
    CHECK(parity_box(&page.page, "fit")->height < 45);
    CHECK(inline_page_destroy(&page));
    return 0;
}

static int test_field_sizing_fits_the_value(void)
{
    InlinePage page;
    CHECK(inline_page_load(&page,
        "<!doctype html><style>body{margin:0}input,textarea,select{display:block;"
        "font:16px/20px sans-serif;padding:0;border:0;margin:0;"
        "field-sizing:content}</style>"
        "<input id=short value=ab><input id=long value='a longer value'>"
        "<textarea id=area>one\ntwo\nthree</textarea>"
        "<select id=pick><option selected>A<option>A much longer choice</select>"
        "<select id=fixed style='field-sizing:fixed'><option selected>A"
        "<option>A much longer choice</select>"));
    CHECK(parity_box(&page.page, "short")->width < 40);
    CHECK(parity_box(&page.page, "long")->width
          > parity_box(&page.page, "short")->width + 40);
    CHECK(parity_box(&page.page, "area")->height == 60);
    CHECK(parity_box(&page.page, "area")->width < 60);
    CHECK(parity_box(&page.page, "pick")->width + 60
          < parity_box(&page.page, "fixed")->width);
    CHECK(inline_page_destroy(&page));
    return 0;
}

/* Balancing counts the words in links and other inline boxes too. */
static int test_balanced_lines_cross_inline_boxes(void)
{
    InlinePage page;
    CHECK(inline_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/20px sans-serif}"
        "h1{font:inherit;margin:0;width:300px;text-wrap:balance}</style>"
        "<h1 id=box>Several <a href='#a'>words of a heading that</a> "
        "just fails to fit</h1>"));
    const LayoutDocument *layout = &page.page.layout;
    CHECK(parity_box(&page.page, "box")->height == 40);
    int right[2] = {0};
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_TEXT) continue;
        int *line = &right[command->y >= 20];
        if (*line < command->x + command->width)
            *line = command->x + command->width;
    }
    CHECK(right[0] > 0 && right[1] > 0 && abs(right[0] - right[1]) < 80);
    CHECK(inline_page_destroy(&page));
    return 0;
}

/* An inline box brings its own line height to the line even when all of its
   text belongs to a smaller child. */
static int test_inline_box_strut(void)
{
    InlinePage page;
    CHECK(inline_page_load(&page,
        "<!doctype html><style>body{margin:0;font:10px/12px sans-serif}"
        "p{margin:0}a{font-size:20px;line-height:30px}"
        "a span{font-size:10px;line-height:12px}</style>"
        "<p id=box><a href='#a'><span>small</span></a></p><p id=plain>small</p>"));
    CHECK(parity_box(&page.page, "box")->height >= 30);
    CHECK(parity_box(&page.page, "plain")->height == 12);
    CHECK(inline_page_destroy(&page));
    return 0;
}

/* A message box: a growing text row that gives way at the greatest height,
   above a row of buttons that a layer over the text row places. */
static int test_composer_rows_grow_and_give_way(void)
{
    static const int typed[] = {90, 162};
    for (size_t i = 0; i < 2; i++) {
        char html[1200];
        snprintf(html, sizeof(html),
            "<!doctype html><style>*{box-sizing:border-box;margin:0;padding:0}"
            "#f{display:grid;padding:8px;min-height:48px;max-height:144px;"
            "align-content:center;overflow:clip;"
            "grid-template-areas:'text text' 'left right';"
            "grid-template-columns:auto minmax(0,1fr);"
            "grid-template-rows:minmax(0,1fr) auto}"
            "#p{grid-area:text;height:%dpx;max-height:100%%;overflow-y:auto}"
            "#w{grid-row:text;grid-column:1/-1;position:relative;min-height:0}"
            "#a{position:absolute;inset:0}"
            "#b{position:absolute;top:calc(100%% + 4px);width:20px;height:20px}"
            "#l{grid-area:left;width:32px;height:32px}</style>"
            "<div id=f><div id=p></div><div id=w><div id=a><div id=b></div>"
            "</div></div><div id=l></div></div>", typed[i]);
        ParityPage page;
        CHECK(parity_page_load(&page, html));
        int text = i == 0 ? 90 : 96;
        CHECK(parity_box(&page, "f")->height == text + 48);
        CHECK(parity_box(&page, "p")->y == 8
              && parity_box(&page, "p")->height == text);
        CHECK(parity_box(&page, "w")->y == 8
              && parity_box(&page, "w")->height == text);
        CHECK(parity_box(&page, "b")->y == 8 + text + 4);
        CHECK(parity_box(&page, "l")->y == 8 + text);
        CHECK(parity_page_destroy(&page));
    }
    return 0;
}

/* A fixed box's own insets place it, whatever the line it is written in does
   with its text. */
static int test_fixed_box_ignores_text_alignment(void)
{
    InlinePage page;
    CHECK(inline_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/20px sans-serif}"
        "div{width:300px}i{position:fixed;width:10px;height:10px;"
        "background:red}</style>"
        "<div style='text-align:center'>a <i id=a style='right:0'></i>b</div>"
        "<div style='text-align:right'>a <i id=b style='left:7px'></i>b</div>"
        "<div style='text-align:center'>a <span style='display:inline-block'>"
        "c <i id=c style='right:0'></i></span></div>"));
    CHECK(parity_box(&page.page, "a")->x == 470);
    CHECK(parity_box(&page.page, "b")->x == 7);
    CHECK(parity_box(&page.page, "c")->x == 470);
    CHECK(inline_page_destroy(&page));
    return 0;
}

/* The place script reads for the only box of an inline element. */
static const LayoutInlineFragment *inline_fragment(const InlinePage *page,
                                                   const char *id,
                                                   size_t at)
{
    const LayoutInlineFragments *table = page->page.layout.inline_fragments;
    lxb_dom_node_t *node = find_id(
        lxb_dom_interface_node(page->page.document.html), id);
    for (size_t i = 0; table != NULL && i < table->count; i++)
        if (table->entries[i].node == node && at-- == 0)
            return &table->entries[i];
    return NULL;
}

/* An inline box starts before the edges of the box its text is in, and a
   missing picture has a box on each line its text takes. */
static int test_inline_box_starts_at_its_edge(void)
{
    InlinePage page;
    CHECK(inline_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/20px sans-serif}"
        "p{margin:0}b{font-weight:400;padding-left:9px}"
        ".g{background:#ddd}#c::before,#d::before{content:'n';padding:0 6px}"
        "#c::before{background:#ddd}</style>"
        "<p>x <span id=plain>w</span></p><p>x <span id=a><b>w</b></span></p>"
        "<p>x <span id=b><b class=g>w</b></span></p>"
        "<p>x <span id=c>w</span></p><p>x <span id=d>w</span></p>"
        "<p style='width:90px'><img id=e alt='several words that wrap'></p>"
        "<p style='width:60px'><textarea id=f></textarea></p>"));
    const LayoutInlineFragment *plain = inline_fragment(&page, "plain", 0);
    CHECK(plain != NULL && plain->x > 0);
    static const char *const ids[] = {"a", "b", "c", "d"};
    for (size_t i = 0; i < 4; i++) {
        const LayoutInlineFragment *box = inline_fragment(&page, ids[i], 0);
        CHECK(box != NULL && abs(box->x - plain->x) <= 1);
    }
    const LayoutInlineFragment *first = inline_fragment(&page, "e", 0);
    const LayoutInlineFragment *second = inline_fragment(&page, "e", 1);
    CHECK(first != NULL && second != NULL && first->width > 0
          && second->width > 0 && second->y == first->y + 20);
    CHECK(parity_box(&page.page, "f")->width > 100);
    CHECK(inline_page_destroy(&page));
    return 0;
}

static int test_layout_inline_boxes(void)
{
    /* Every case runs, so one failure does not hide the others. */
    int failures = 0;
    failures += test_vertical_align_moves_children_together() != 0;
    failures += test_generated_box_text_alignment() != 0;
    failures += test_inline_background_spans_pictures() != 0;
    failures += test_preserved_space_breaks_before_nowrap() != 0;
    failures += test_link_covers_its_spaces() != 0;
    failures += test_linked_video_is_a_picture() != 0;
    failures += test_picture_margins_do_not_shrink_it() != 0;
    failures += test_generated_box_anchor() != 0;
    failures += test_waiting_flex_child_paints_in_tree_order() != 0;
    failures += test_textarea_text_flows() != 0;
    failures += test_cloned_inline_edges() != 0;
    failures += test_ruby_annotations() != 0;
    failures += test_field_sizing_fits_the_value() != 0;
    failures += test_balanced_lines_cross_inline_boxes() != 0;
    failures += test_inline_box_strut() != 0;
    failures += test_composer_rows_grow_and_give_way() != 0;
    failures += test_fixed_box_ignores_text_alignment() != 0;
    failures += test_inline_box_starts_at_its_edge() != 0;
    CHECK(failures == 0);
    return 0;
}

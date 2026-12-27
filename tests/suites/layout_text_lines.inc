/* Lines of text and the boxes sized by them. Each page is judged against
   itself: a reference box holds the text the tested one must be as wide as. */
typedef struct {
    PocDocument document;
    Stylesheet sheet;
    LayoutDocument layout;
} TextLinesPage;

static bool text_lines_open(TextLinesPage *page, Budget *budget,
                            const char *html, uint32_t seed)
{
    memset(page, 0, sizeof(*page));
    return document_parse(&page->document, budget, html, strlen(html), seed)
        && stylesheet_build(&page->sheet, budget, &page->document, 480)
        && layout_build(&page->layout, budget, &page->document, &page->sheet,
                        NULL, NULL, 480);
}

static void text_lines_close(TextLinesPage *page)
{
    layout_destroy(&page->layout);
    stylesheet_destroy(&page->sheet);
    document_destroy(&page->document);
}

static const LayoutNodeBox *text_lines_box(const TextLinesPage *page,
                                           const char *id)
{
    return layout_box_for_node(
        &page->layout, find_id(
            lxb_dom_interface_node(page->document.html), id));
}

static int text_lines_width(const TextLinesPage *page, const char *id)
{
    const LayoutNodeBox *box = text_lines_box(page, id);
    return box == NULL ? -1 : box->width;
}

/* The first text command inside a box that starts with `prefix`. */
static const DrawCommand *text_lines_text(const TextLinesPage *page,
                                          const char *id, const char *prefix)
{
    const LayoutNodeBox *box = text_lines_box(page, id);
    size_t length = strlen(prefix);
    for (size_t i = box == NULL ? SIZE_MAX : box->command_start;
         i < page->layout.count && i < box->command_end; i++) {
        const DrawCommand *command = &page->layout.commands[i];
        if (command->type == DRAW_TEXT && command->text_length >= length
            && command->opacity_scale != 0
            && memcmp(command->text, prefix, length) == 0) return command;
    }
    return NULL;
}

static int test_preserved_white_space_widths(Budget *budget)
{
    TextLinesPage page;
    CHECK(text_lines_open(&page, budget,
        "<!doctype html><style>s{display:inline-block;text-decoration:none}"
        "p{margin:0}.p{white-space:pre}.w{white-space:pre-wrap}</style>"
        "<p><s id=four>aaaa</s><p><s id=gap>a&nbsp;&nbsp;b</s>"
        "<p><s id=pair>aa&nbsp;bb</s><p><s id=eight>&nbsp;&nbsp;&nbsp;&nbsp;"
        "&nbsp;&nbsp;&nbsp;&nbsp;b</s>"
        "<p><s id=one>m</s>"
        "<p><s id=lines class=p>aaa\nbb\naaaa\nb</s>"
        "<p><s id=wrapped class=w>aaa\nbb\naaaa\nb</s>"
        "<p><s id=line style=white-space:pre-line>aaa\n  aaaa  \nb</s>"
        "<p><s id=spans class=p><b style=font-weight:400>aaa</b>\n"
        "<i style=font-style:normal>aa</i>aa\nb</s>"
        "<p><s id=spaces class=w>a  b</s>"
        "<p><s id=tab class=p>\tb</s>"
        "<p><s id=stop class=p style=tab-size:70px>a\tb</s>"
        "<p><s id=stop0 class=p>b</s>"
        "<p><s id=minpre class=p style=width:min-content>aa bb\naa</s>"
        "<p><s id=minnowrap style=white-space:nowrap;width:min-content>"
        "<b style=font-weight:400>aa</b> <b style=font-weight:400>bb</b></s>"
        "<p><s id=break style=word-break:break-word;width:min-content>immi</s>"
        "<p><s id=anywhere style=line-break:anywhere;width:min-content>immi"
        "</s>", 31));
    int four = text_lines_width(&page, "four");
    CHECK(four > 0 && text_lines_width(&page, "lines") == four
          && text_lines_width(&page, "wrapped") == four
          && text_lines_width(&page, "line") == four
          && text_lines_width(&page, "spans") == four);
    CHECK(text_lines_width(&page, "spaces") == text_lines_width(&page, "gap"));
    CHECK(text_lines_width(&page, "tab") == text_lines_width(&page, "eight"));
    CHECK(text_lines_width(&page, "stop")
          == 70 + text_lines_width(&page, "stop0"));
    CHECK(text_lines_width(&page, "minpre") == text_lines_width(&page, "pair")
          && text_lines_width(&page, "minnowrap")
                 == text_lines_width(&page, "pair"));
    CHECK(text_lines_width(&page, "break") == text_lines_width(&page, "one")
          && text_lines_width(&page, "anywhere")
                 == text_lines_width(&page, "one"));
    text_lines_close(&page);

    /* A tab goes to the next stop, wherever the text before it ends. */
    CHECK(text_lines_open(&page, budget,
        "<!doctype html><pre id=t>i\tx\nmmm\ty\n\tz</pre>"
        "<pre id=n style=tab-size:0>a\tx</pre>", 32));
    const DrawCommand *x = text_lines_text(&page, "t", "x");
    const DrawCommand *y = text_lines_text(&page, "t", "y");
    const DrawCommand *z = text_lines_text(&page, "t", "z");
    const DrawCommand *a = text_lines_text(&page, "n", "a");
    const DrawCommand *after = text_lines_text(&page, "n", "x");
    CHECK(x != NULL && y != NULL && z != NULL && x->y < y->y
          && x->x == y->x && y->x == z->x);
    CHECK(a != NULL && after != NULL && after->x <= a->x + a->width);
    text_lines_close(&page);
    CHECK(budget->current == 0);
    return 0;
}

static int test_overflowing_lines(Budget *budget)
{
    TextLinesPage page;
    CHECK(text_lines_open(&page, budget,
        "<!doctype html><style>div{width:100px;line-height:20px}"
        ".e{white-space:nowrap;overflow:hidden;text-overflow:ellipsis}"
        "img{width:60px;height:10px}</style>"
        "<div class=e id=two>first line that is too long<br>second</div>"
        "<div class=e id=rtl dir=rtl>\xd7\x90\xd7\x91\xd7\x92 "
        "\xd7\x93\xd7\x94\xd7\x95 \xd7\x96\xd7\x97\xd7\x98 "
        "\xd7\x99\xd7\x9b\xd7\x9c \xd7\x9e\xd7\xa0\xd7\xa1 "
        "\xd7\xa2\xd7\xa4\xd7\xa6 \xd7\xa7\xd7\xa8\xd7\xa9</div>"
        "<div id=images style=white-space:nowrap><img id=i1><img id=i2>"
        "<input id=i3 style=width:60px></div>"
        "<div id=wraps><img id=w1><img id=w2></div>"
        "<input id=field value='a value that is far too long' "
        "style='width:60px;padding:0;border:0'>"
        "<input id=dots value='a value that is far too long' "
        "style='width:60px;padding:0;border:0;text-overflow:ellipsis'>",
        33));
    const LayoutNodeBox *two = text_lines_box(&page, "two");
    const DrawCommand *marker = text_lines_text(&page, "two", "\xe2\x80\xa6");
    const DrawCommand *second = text_lines_text(&page, "two", "second");
    CHECK(two != NULL && two->height == 40 && two->content_width > 100
          && marker != NULL && marker->x + marker->width <= two->x + 100
          && second != NULL && second->y > marker->y);

    const LayoutNodeBox *rtl = text_lines_box(&page, "rtl");
    const DrawCommand *first = text_lines_text(&page, "rtl", "\xd7\x90");
    marker = text_lines_text(&page, "rtl", "\xe2\x80\xa6");
    CHECK(rtl != NULL && first != NULL && marker != NULL
          && first->x + first->width >= rtl->x + 98
          && first->x + first->width <= rtl->x + 101
          && marker->x >= rtl->x && marker->x < first->x);

    const LayoutNodeBox *i1 = text_lines_box(&page, "i1");
    const LayoutNodeBox *i2 = text_lines_box(&page, "i2");
    const LayoutNodeBox *i3 = text_lines_box(&page, "i3");
    const LayoutNodeBox *w1 = text_lines_box(&page, "w1");
    const LayoutNodeBox *w2 = text_lines_box(&page, "w2");
    CHECK(i1 != NULL && i2 != NULL && i3 != NULL && w1 != NULL && w2 != NULL);
    CHECK(i2->y == i1->y && i2->x >= i1->x + 60 && i3->x >= i2->x + 60
          && w2->y > w1->y && w2->x == w1->x);

    const LayoutNodeBox *field = text_lines_box(&page, "field");
    const LayoutNodeBox *dots = text_lines_box(&page, "dots");
    const DrawCommand *value =
        bidi_translate_text_command(&page.layout, "a va");
    CHECK(field != NULL && dots != NULL && value != NULL
          && value->text_length < strlen("a value that is far too long"));
    marker = NULL;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type == DRAW_TEXT && command->text_length == 3
            && memcmp(command->text, "\xe2\x80\xa6", 3) == 0
            && command->y >= dots->y) marker = command;
    }
    CHECK(marker != NULL && marker->x > dots->x
          && marker->x + marker->width <= dots->x + dots->width);
    text_lines_close(&page);
    CHECK(budget->current == 0);
    return 0;
}

/* A percentage or em line height is a length for the descendants, a number
   is a factor. */
static int test_line_height_inheritance(Budget *budget)
{
    TextLinesPage page;
    CHECK(text_lines_open(&page, budget,
        "<!doctype html><style>div{font-size:10px}p{margin:0;font-size:30px}"
        "</style><div style=line-height:150%><p id=percent>a</div>"
        "<div style=line-height:1.5em><p id=em>a</div>"
        "<div style='font:10px/150% serif'><p id=font>a</div>"
        "<div style=line-height:1.5><p id=number>a</div>", 34));
    CHECK(text_lines_box(&page, "percent")->height == 15
          && text_lines_box(&page, "em")->height == 15
          && text_lines_box(&page, "font")->height == 15
          && text_lines_box(&page, "number")->height == 45);
    text_lines_close(&page);
    CHECK(budget->current == 0);
    return 0;
}

/* The lines of the blocks in a clamped box count together, and the box ends
   with the last one allowed. */
static int test_line_clamp_across_blocks(Budget *budget)
{
    TextLinesPage page;
    CHECK(text_lines_open(&page, budget,
        "<!doctype html><style>p{margin:0}div{width:100px;line-height:20px}"
        ".c{display:-webkit-box;-webkit-box-orient:vertical;overflow:hidden;"
        "-webkit-line-clamp:2}</style>"
        "<div class=c id=three><p>one<p>two<p>three</div>"
        "<div class=c id=fits><p>one<p>two</div>"
        "<div class=c id=margins><p style=margin-bottom:7px>one"
        "<p style=margin-bottom:7px>two<p>three</div>"
        "<div class=c id=padded><p style=padding-bottom:7px>one<br>two<br>"
        "three<p>four</div>"
        "<div class=c id=own><section style=overflow:hidden>one<br>two<br>"
        "three</section><p>four<br>five<br>six</div>", 35));
    const LayoutNodeBox *three = text_lines_box(&page, "three");
    const LayoutNodeBox *fits = text_lines_box(&page, "fits");
    const DrawCommand *marker =
        text_lines_text(&page, "three", "\xe2\x80\xa6");
    const DrawCommand *two = text_lines_text(&page, "three", "two");
    CHECK(three->height == 40 && fits->height == 40
          && text_lines_box(&page, "margins")->height == 47
          && text_lines_box(&page, "padded")->height == 47
          && text_lines_box(&page, "own")->height == 100);
    CHECK(marker != NULL && two != NULL && marker->y == two->y
          && text_lines_text(&page, "three", "three") == NULL
          && text_lines_text(&page, "fits", "\xe2\x80\xa6") == NULL);
    /* Scripts tell from the scroll height that something is left out. */
    CHECK(three->content_height > three->client_height
          && fits->content_height == fits->client_height);
    text_lines_close(&page);
    CHECK(budget->current == 0);
    return 0;
}

static const LayoutInlineFragment *text_lines_fragment(
    const TextLinesPage *page, const char *id)
{
    return layout_inline_fragment_first(&page->layout, find_id(
        lxb_dom_interface_node(page->document.html), id));
}

/* The box of an inline element is around the baseline its text got, and in a
   reordered line where its text went. */
static int test_inline_boxes_follow_their_text(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}"
        "p{margin:0;line-height:20px;width:200px}"
        "img{height:60px;width:20px}</style>"
        "<p id=plain><a id=a>x</a>"
        "<p id=tall><a id=b>x</a><img alt=''><b id=named>y</b>"
        "<p id=raised><span style=vertical-align:10px><i id=c>x</i></span>"
        "<p id=line dir=rtl><span id=first>\xd7\x90\xd7\x91</span> "
        "<span id=last>\xd7\x92\xd7\x93</span>";
    TextLinesPage page;
    memset(&page, 0, sizeof(page));
    CHECK(document_parse(&page.document, budget, html, sizeof(html) - 1u, 36));
    page.document.script_realm_bound = true;
    CHECK(stylesheet_build(&page.sheet, budget, &page.document, 480)
          && layout_build(&page.layout, budget, &page.document, &page.sheet,
                          NULL, NULL, 480));
    const LayoutInlineFragment *a = text_lines_fragment(&page, "a");
    const LayoutInlineFragment *b = text_lines_fragment(&page, "b");
    const LayoutInlineFragment *c = text_lines_fragment(&page, "c");
    CHECK(a != NULL && b != NULL && c != NULL);
    int inset = a->y - text_lines_text(&page, "plain", "x")->y;
    CHECK(b->y - text_lines_text(&page, "tall", "x")->y == inset
          && c->y - text_lines_text(&page, "raised", "x")->y == inset
          && b->y - text_lines_box(&page, "tall")->y > 40
          && text_lines_box(&page, "named")->y == b->y);
    const LayoutInlineFragment *first = text_lines_fragment(&page, "first");
    const LayoutInlineFragment *last = text_lines_fragment(&page, "last");
    CHECK(first != NULL && last != NULL && last->x < first->x
          && abs(first->x + first->width - 200) <= 1
          && last->x + last->width < first->x);
    text_lines_close(&page);
    CHECK(budget->current == 0);
    return 0;
}

/* A generated block before a line, and the shadows of its text, are not in
   the line. A generated picture waits for its file even while it has no
   size. */
static int test_lines_beside_generated_and_shadows(Budget *budget)
{
    TextLinesPage page;
    CHECK(text_lines_open(&page, budget,
        "<!doctype html><style>div{line-height:20px}"
        ".g::before{content:'x';display:block}"
        ".s{text-shadow:0 5px red,0 -4px blue;-webkit-text-stroke:3px red}"
        ".u::before{content:url(a.png)}"
        ".v::before{content:url(a.png);padding:5px}</style>"
        "<div id=block class=g>t</div><div id=shadow class=s><b>t</b></div>"
        "<div class=u>t</div><div class=v>t</div>", 38));
    CHECK(text_lines_box(&page, "block")->height == 40
          && text_lines_box(&page, "shadow")->height == 20
          && page.layout.visual_priority_count == 2);
    text_lines_close(&page);
    CHECK(budget->current == 0);
    return 0;
}

/* Margins and floats stay inside a box with layout containment, which
   content-visibility brings too. */
static int test_layout_containment_keeps_margins(Budget *budget)
{
    TextLinesPage page;
    CHECK(text_lines_open(&page, budget,
        "<!doctype html><style>p{margin:20px 0;line-height:20px}"
        "i{float:left;width:9px;height:50px}</style>"
        "<div id=layout style=contain:layout><p>a</p></div>"
        "<div id=auto style=content-visibility:auto><p>a</p></div>"
        "<div id=float style=contain:layout><i></i>a</div>"
        "<div id=style style=contain:style><p>a</p></div>", 39));
    CHECK(text_lines_box(&page, "layout")->height == 60
          && text_lines_box(&page, "auto")->height == 60
          && text_lines_box(&page, "float")->height == 50
          && text_lines_box(&page, "style")->height == 20);
    text_lines_close(&page);
    CHECK(budget->current == 0);
    return 0;
}

/* An element edge inside a word is no place to break; <wbr> is. */
static int test_words_across_elements(Budget *budget)
{
    TextLinesPage page;
    CHECK(text_lines_open(&page, budget,
        "<!doctype html><style>p{margin:0;width:60px;line-height:20px}"
        "</style><p id=word>mmmm<b>mmmm</b>"
        "<p id=unit>mmmm&nbsp;<b>mmmm</b>"
        "<p id=moved>a mmmm<b>mmmm</b>"
        "<p id=wbr>mmmm<wbr>mmmm<p id=anywhere style=overflow-wrap:anywhere>"
        "mmmm<b>mmmm</b>", 37));
    CHECK(text_lines_box(&page, "word")->height == 20
          && text_lines_box(&page, "unit")->height == 20
          && text_lines_box(&page, "moved")->height == 40
          && text_lines_box(&page, "wbr")->height == 40
          && text_lines_box(&page, "anywhere")->height == 40);
    text_lines_close(&page);
    CHECK(budget->current == 0);
    return 0;
}

/* unicode-bidi: plaintext gives each line the side of its own direction. */
static int test_plaintext_line_sides(Budget *budget)
{
    TextLinesPage page;
    CHECK(text_lines_open(&page, budget,
        "<!doctype html><style>body,p{margin:0;width:200px}</style>"
        "<p id=lines style=unicode-bidi:plaintext>abc!<br>"
        "\xd7\x90\xd7\x91!</p>"
        "<p id=latin dir=rtl style=unicode-bidi:plaintext>abc!</p>"
        "<p id=override><bdo dir=rtl>abc</bdo></p>", 38));
    const DrawCommand *latin = text_lines_text(&page, "lines", "abc!");
    const DrawCommand *hebrew = text_lines_text(&page, "lines", "\xd7\x90");
    CHECK(latin != NULL && hebrew != NULL && latin->x == 0
          && abs(hebrew->x + hebrew->width - 200) <= 1);
    CHECK(text_lines_text(&page, "latin", "abc!")->x == 0);
    const DrawCommand *reversed = text_lines_text(&page, "override", "abc");
    const LayoutBidiCommand *order = reversed == NULL ? NULL
        : layout_bidi_command_for_index(
              &page.layout, (size_t) (reversed - page.layout.commands));
    CHECK(order != NULL && order->glyph_count == 3
          && page.layout.bidi_glyphs[order->glyph_start].codepoint == 'c');
    text_lines_close(&page);
    CHECK(budget->current == 0);
    return 0;
}

/* The spacing after the last letter belongs to the text: boxes sized to it,
   words that fit and aligned lines all count it, balanced lines too. */
static int test_trailing_letter_spacing(Budget *budget)
{
    TextLinesPage page;
    CHECK(text_lines_open(&page, budget,
        "<!doctype html><style>body{margin:0;font:16px/20px monospace;"
        "letter-spacing:5px}p{margin:0}s{float:left;clear:left}"
        "</style><s id=max>abcd</s><s id=min style=width:min-content>ab abcd"
        "</s><s id=tight style=letter-spacing:-2px>ab cd</s>"
        "<s id=plain style=letter-spacing:0>ab cd</s><p style=clear:left>"
        "<p id=right style=width:200px;text-align:right>ab"
        "<p id=neg style='width:200px;text-align:right;letter-spacing:-4px'>ab"
        "<p id=lines style=width:200px;text-wrap:balance>aa bbb cc dddd ee"
        " fff gg", 39));
    const LayoutNodeBox *max = text_lines_box(&page, "max");
    const LayoutNodeBox *plain = text_lines_box(&page, "plain");
    CHECK(max->height == 20 && max->width == plain->width / 5 * 4 + 20);
    CHECK(text_lines_box(&page, "min")->width == max->width
          && text_lines_box(&page, "min")->height == 40);
    CHECK(text_lines_box(&page, "tight")->width == plain->width - 10
          && text_lines_box(&page, "tight")->height == 20);
    const DrawCommand *right = text_lines_text(&page, "right", "ab");
    CHECK(right->x + right->width == 195);
    CHECK(text_lines_box(&page, "neg")->content_width == 200);
    CHECK(text_lines_box(&page, "lines")->height == 60);
    text_lines_close(&page);
    CHECK(budget->current == 0);
    return 0;
}

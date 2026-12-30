/* MDN and Guardian parity repros. Each test reduces one engine gap found by
   comparing the fidelity replays of developer.mozilla.org and
   theguardian.com/international against Chrome to a few elements, and
   checks the layout a standards browser produces for it. */

typedef struct {
    Budget budget;
    PocDocument document;
    Stylesheet sheet;
    LayoutDocument layout;
    bool document_ready;
    bool sheet_ready;
    bool layout_ready;
} ParityPage;

static bool parity_page_load(ParityPage *page, const char *html)
{
    *page = (ParityPage) {0};
    budget_init(&page->budget, 8u * MIB);
    budget_install_lexbor(&page->budget);
    page->document_ready = document_parse(&page->document, &page->budget,
                                          html, strlen(html), 51);
    page->sheet_ready = page->document_ready
        && stylesheet_build(&page->sheet, &page->budget, &page->document,
                            480);
    page->layout_ready = page->sheet_ready
        && layout_build(&page->layout, &page->budget, &page->document,
                        &page->sheet, NULL, NULL, 480);
    return page->layout_ready;
}

static bool parity_page_destroy(ParityPage *page)
{
    if (page->layout_ready) layout_destroy(&page->layout);
    if (page->sheet_ready) stylesheet_destroy(&page->sheet);
    if (page->document_ready) document_destroy(&page->document);
    return page->budget.current == 0;
}

static const LayoutNodeBox *parity_box(ParityPage *page, const char *id)
{
    lxb_dom_node_t *node = find_id(
        lxb_dom_interface_node(page->document.html), id);
    return node == NULL ? NULL : layout_box_for_node(&page->layout, node);
}

static int test_grid_intrinsic_height_and_margin_alignment(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}.row{display:flex;justify-content:center}"
        "#logo{display:grid;height:18px}svg{width:auto;height:100%;max-width:248px}"
        "#grid{display:grid;justify-items:center;width:480px}"
        "#item{width:448px;height:20px;margin:0 16px}"
        "#limit{width:448px}#fit{display:grid;width:100%;min-width:fit-content;"
        "max-width:calc(100% - 32px)}#wide{width:480px;height:10px}"
        "</style><div class=row><div id=logo>"
        "<svg id=art width=208 height=54 viewBox='0 0 208 54'>"
        "<rect width=208 height=54 fill=red/></svg></div></div>"
        "<div id=grid><div id=item></div></div>"
        "<div id=limit><div id=fit><div id=wide></div></div></div>";
    ParityPage page;CHECK(parity_page_load(&page,html));
    unsigned char pixels[208u*54u*4u]={0};
    ImageResource image={.node=find_id(lxb_dom_interface_node(page.document.html),"art"),
                         .pixels=pixels,.width=208,.height=54};
    ImageResources images={.items=&image,.count=1};
    layout_destroy(&page.layout);
    CHECK(layout_build(&page.layout,&page.budget,&page.document,&page.sheet,
                       NULL,&images,480));
    const LayoutNodeBox *logo=parity_box(&page,"logo");
    const LayoutNodeBox *item=parity_box(&page,"item");
    CHECK(logo && logo->width>=69 && logo->width<=70 && logo->x>=205 && logo->x<=206);
    CHECK(item && item->x==16 && item->width==448);
    const LayoutNodeBox *fit=parity_box(&page,"fit");
    CHECK(fit && fit->width==448);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_generated_flex_intrinsic_separator(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}.bar{display:flex;width:100px;overflow:hidden}"
        ".crumb{display:flex}a{display:block;width:35px;height:24px;flex-shrink:0}"
        ".crumb::after{content:'';display:block;width:20px;height:20px;"
        "margin:0 4px;background:red}"
        "#button{appearance:none;display:block;padding:11px;border:0;min-width:0}"
        "#button::before{content:'';display:block;width:24px;height:24px;background:blue}"
        "#nav{display:grid;grid-template-columns:1fr 80px min-content;gap:4px;width:480px}"
        "#menu{appearance:none;display:block;padding:11px;border:0}"
        "#menu::before{content:'';display:block;width:24px;height:24px;background:blue}"
        "</style><div class=bar><div id=first class=crumb><a></a></div>"
        "<div id=second class=crumb><a></a></div></div>"
        "<div class=bar><button id=button></button></div>"
        "<nav id=nav><div></div><div></div><button id=menu></button></nav>";
    ParityPage page;CHECK(parity_page_load(&page,html));
    const LayoutNodeBox *first=parity_box(&page,"first");
    const LayoutNodeBox *second=parity_box(&page,"second");
    CHECK(first && second && first->width==63 && second->x==63);
    const LayoutNodeBox *button=parity_box(&page,"button");
    CHECK(button && button->width==46);
    const LayoutNodeBox *menu=parity_box(&page,"menu");
    CHECK(menu && menu->width==46 && menu->x==434);
    const DrawCommand *red=NULL;
    for(size_t i=0;i<page.layout.count;i++)
        if(page.layout.commands[i].type==DRAW_FILL_RECT
            && page.layout.commands[i].color==0xff0000u){red=&page.layout.commands[i];break;}
    CHECK(red && red->width==20);
    CHECK(parity_page_destroy(&page));return 0;
}

/* The first solid fill of `color`, or NULL. */
static const DrawCommand *parity_fill(const LayoutDocument *layout,
                                      uint32_t color, size_t nth)
{
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_FILL_RECT && command->color == color
            && command->width > 0 && command->opacity_scale != 0
            && nth-- == 0) return command;
    }
    return NULL;
}

/* Guardian's pillar navigation: each link's `::after` underline is
   absolutely positioned in the positioned list item (the link itself is
   not positioned), sits below the 28 px item through margin-bottom:-5px
   and a margin-left inset, and is lifted into view only on the current
   pillar by translateY(-5px); the others are clipped by the item's
   overflow:hidden. Each item's separator is a bordered empty ::after. */
static int test_parity_positioned_pseudo_containing_block(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}"
        "ul{display:flex;margin:0;padding:0 10px}"
        "li{display:flex;position:relative;overflow:hidden;height:28px;"
        "list-style:none}"
        "li::after{content:'';border-left:1px solid #00ff00;display:flex;"
        "position:absolute;right:0;top:0;bottom:0;height:calc(100% - 4px);"
        "margin-top:4px}"
        "a{font-size:17px;flex-grow:1;padding-left:6px;padding-right:4px}"
        "a::after{height:5px;background:#ff0000;content:'';display:block;"
        "position:absolute;bottom:0;left:0;right:0;width:calc(100% - 7px);"
        "margin-left:6px;margin-bottom:-5px}"
        "a.current::after{transform:translateY(-5px)}"
        "#inline-cb{position:relative;height:30px}"
        "#inline-cb span::after{content:'';position:absolute;bottom:0;"
        "left:0;width:20px;height:3px;background:#0000ff}"
        "</style><body><ul><li id=first><a class=current>News</a></li>"
        "<li id=second><a>Opinion</a></li></ul>"
        "<div id=inline-cb><span>inline</span></div></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *first = parity_box(&page, "first");
    const LayoutNodeBox *second = parity_box(&page, "second");
    const LayoutNodeBox *inline_cb = parity_box(&page, "inline-cb");
    const DrawCommand *bar = parity_fill(&page.layout, 0xff0000u, 0);
    const DrawCommand *hidden_bar = parity_fill(&page.layout, 0xff0000u, 1);
    const DrawCommand *rule = parity_fill(&page.layout, 0x00ff00u, 0);
    const DrawCommand *inline_bar = parity_fill(&page.layout, 0x0000ffu, 0);
    bool ok = first != NULL && second != NULL && inline_cb != NULL
        && bar != NULL && hidden_bar != NULL && rule != NULL
        && inline_bar != NULL
        /* Bottom edge of the item, inset by the margin. */
        && bar->x == first->x + 6 && bar->y == first->y + 28 - 5
        && bar->height == 5 && bar->width == first->width - 7
        /* The other pillar's bar lies just below its item. */
        && hidden_bar->y == second->y + 28
        /* A 1 px separator at the item's right edge, 4 px from its top. */
        && rule->width == 1 && rule->x == first->x + first->width - 1
        && rule->y == first->y + 4 && rule->height == 24
        /* An inline element's positioned pseudo is painted, anchored to
           the positioned block. */
        && inline_bar->y == inline_cb->y + 30 - 3
        && inline_bar->x == inline_cb->x;
    if (!ok)
        fprintf(stderr,
                "positioned pseudo: item=%d,%d %dx%d bar=%d,%d %dx%d "
                "hidden=%d rule=%d,%d %dx%d inline=%d,%d\n",
                first ? first->x : -1, first ? first->y : -1,
                first ? first->width : -1, first ? first->height : -1,
                bar ? bar->x : -1, bar ? bar->y : -1,
                bar ? bar->width : -1, bar ? bar->height : -1,
                hidden_bar ? hidden_bar->y : -1,
                rule ? rule->x : -1, rule ? rule->y : -1,
                rule ? rule->width : -1, rule ? rule->height : -1,
                inline_bar ? inline_bar->x : -1,
                inline_bar ? inline_bar->y : -1);
    CHECK(ok);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* CSS Text 4 `text-wrap: nowrap` / `text-wrap-mode: nowrap` (MDN's
   breadcrumb bar), `@media not (<condition>)` (MDN's desktop-only heading
   anchors) and a visibility:hidden generated box. */
static int test_parity_text_wrap_media_not(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}"
        "#a,#b{width:100px}#a{text-wrap:nowrap}#b{text-wrap-mode:nowrap}"
        "#c{width:100px;white-space:pre;text-wrap:wrap}"
        "@media not (width <= 769px){#d{color:#ff0000}}"
        "@media not (width >= 769px){#e{color:#00ff00}}"
        "#f::after{content:'';display:block;height:4px;background:#0000ff;"
        "visibility:hidden}"
        "</style><body><div id=a>Standard built-in objects</div>"
        "<div id=b>Standard built-in objects</div>"
        "<div id=c>Standard built-in objects</div>"
        "<p id=d>DESKTOP</p><p id=e>HANDHELD</p><div id=f>F</div></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *a = parity_box(&page, "a");
    const LayoutNodeBox *b = parity_box(&page, "b");
    const LayoutNodeBox *c = parity_box(&page, "c");
    const DrawCommand *desktop = text_command(&page.layout, "DESKTOP");
    const DrawCommand *handheld = text_command(&page.layout, "HANDHELD");
    bool ok = a != NULL && b != NULL && c != NULL && desktop != NULL
        && handheld != NULL
        && a->height < 30 && b->height < 30 && c->height > 30
        && desktop->color == 0x000000u && handheld->color == 0x00ff00u
        && parity_fill(&page.layout, 0x0000ffu, 0) == NULL;
    if (!ok)
        fprintf(stderr,
                "text-wrap/media: heights=%d/%d/%d desktop=%06x "
                "handheld=%06x\n",
                a ? a->height : -1, b ? b->height : -1, c ? c->height : -1,
                desktop ? (unsigned) desktop->color : 0u,
                handheld ? (unsigned) handheld->color : 0u);
    CHECK(ok);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_balanced_text_ignores_collapsible_indentation(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}"
        "a{display:inline-flex;font:700 16px sans-serif;line-height:1;"
        "padding:8px 24px;border:1px solid;text-wrap:balance}"
        ".pretty{text-wrap:pretty}.preserved{white-space:pre}"
        "div{margin-bottom:4px}</style><body>"
        "<div><a id=plain>See more examples</a></div>"
        "<div><a id=indented>\n        See more examples\n      </a></div>"
        "<div><a id=pretty class=pretty>\n     See   more\t examples\n</a></div>"
        "<div><a id=preserved class=preserved>See\nmore examples</a></div>"
        "</body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    FontSet fonts = {0};
    CHECK(font_set_load_selected(&fonts, &page.budget,
          TILEFINCH_TEST_METRIC_SANS_FONT, NULL, NULL,
          TILEFINCH_TEST_METRIC_SANS_BOLD_FONT, NULL, NULL, NULL, 4 * MIB,
          FONT_SET_FACE_SANS | FONT_SET_FACE_SANS_BOLD));
    layout_destroy(&page.layout);
    CHECK(layout_build(&page.layout, &page.budget, &page.document,
          &page.sheet, &fonts, NULL, 480));
    const LayoutNodeBox *plain = parity_box(&page, "plain");
    const LayoutNodeBox *indented = parity_box(&page, "indented");
    const LayoutNodeBox *pretty = parity_box(&page, "pretty");
    const LayoutNodeBox *preserved = parity_box(&page, "preserved");
    if (plain != NULL && indented != NULL
        && (plain->width != indented->width
            || plain->height != indented->height))
        fprintf(stderr, "balanced indentation: plain=%dx%d indented=%dx%d\n",
                plain->width, plain->height, indented->width, indented->height);
    CHECK(plain != NULL && indented != NULL && pretty != NULL
          && preserved != NULL
          && plain->width == indented->width
          && plain->height == indented->height
          && plain->width == pretty->width
          && plain->height == pretty->height
          && preserved->height > plain->height);
    font_set_destroy(&fonts);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Guardian's front sections and masthead are named-line grids: lines carry
   up to four names (`[content-end title-end hide-end]`), templates run past
   190 characters, `grid-column: title` means title-start / title-end, and
   the menu button spans the logo and pillar rows aligned to their end. */
static int test_parity_named_grid_lines(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}"
        "section{display:grid;grid-template-rows:[headline-start "
        "controls-start] 30px [controls-end headline-end "
        "content-toggleable-start content-start] 30px [content-end "
        "content-toggleable-end bottom-content-start] 30px "
        "[bottom-content-end];grid-template-columns:[decoration-start] 0px "
        "[content-start title-start] repeat(3,minmax(0,1fr)) [hide-start] "
        "minmax(0,1fr) [content-end title-end hide-end] 0px "
        "[decoration-end];column-gap:20px;padding:0 20px}"
        "#title{grid-row:headline;grid-column:title}"
        "#hide{grid-row:controls;grid-column:hide}"
        "#content{grid-row:content-toggleable;grid-column:content}"
        "nav{display:grid;grid-template-columns:[content-start] 1fr "
        "[content-end];grid-template-rows:auto auto}"
        "#logo{grid-column:content;grid-row:1;height:60px}"
        "#pillars{grid-column:content;grid-row:2;height:30px}"
        "#menu{grid-column:content;grid-row:1/3;align-self:end;"
        "justify-self:end;width:40px;height:40px}"
        "</style><body><section><div id=title>T</div><div id=hide>H</div>"
        "<div id=content>C</div></section><nav><div id=logo></div>"
        "<div id=pillars></div><div id=menu></div></nav></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *title = parity_box(&page, "title");
    const LayoutNodeBox *hide = parity_box(&page, "hide");
    const LayoutNodeBox *content = parity_box(&page, "content");
    const LayoutNodeBox *pillars = parity_box(&page, "pillars");
    const LayoutNodeBox *menu = parity_box(&page, "menu");
    /* 440 px of tracks: four 85 px columns between 0 px edge tracks. */
    bool ok = title != NULL && hide != NULL && content != NULL
        && pillars != NULL && menu != NULL
        && title->x == 40 && title->width == 400 && title->y == 0
        && hide->x == 355 && hide->width == 85 && hide->y == 0
        && content->x == 40 && content->width == 400 && content->y == 30
        && menu->y == pillars->y + pillars->height - 40;
    if (!ok)
        fprintf(stderr,
                "named grid: title=%d,%d w%d hide=%d,%d w%d content=%d,%d "
                "w%d menu=%d pillars=%d+%d\n",
                title ? title->x : -1, title ? title->y : -1,
                title ? title->width : -1, hide ? hide->x : -1,
                hide ? hide->y : -1, hide ? hide->width : -1,
                content ? content->x : -1, content ? content->y : -1,
                content ? content->width : -1, menu ? menu->y : -1,
                pillars ? pillars->y : -1, pillars ? pillars->height : -1);
    CHECK(ok);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A flex item's percentages resolve against the flex container (Guardian's
   `max-width: 74%` section titles wrapped "Opinion" against their own
   basis); MDN's narrow layout unsets its sidebar's `max-height` cap; a
   grid item's percentage height resolves against its grid area; a hard
   one-axis box-shadow paints only the strip outside the box (MDN's
   table-of-contents rule). */
static int test_parity_percentages_and_strips(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}"
        ".row{display:flex;width:400px}#t{max-width:74%}"
        "h2{margin:0;font-size:24px;overflow-wrap:break-word}"
        "#p{padding-left:10%;background:#ff0000}"
        ".cap{max-height:40px;overflow:hidden}.wide .cap{max-height:unset}"
        ".g{display:grid;height:200px;grid-template-rows:50px 1fr}"
        ".g>div{min-height:0}#inner{height:100%}"
        "#s{display:inline-block;box-shadow:-2px 0 0 #00ff00;"
        "margin-left:10px;padding:4px}"
        "</style><body><div class=row><div id=t><h2>Opinion</h2></div></div>"
        "<div class=row><div id=p>X</div></div>"
        "<div class=wide><div class=cap id=cap>A<br>B<br>C<br>D</div></div>"
        "<div class=g><div></div><div id=area><div id=inner></div></div>"
        "</div><div><span id=s>Try it</span></div></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *title = parity_box(&page, "t");
    const LayoutNodeBox *padded = parity_box(&page, "p");
    const LayoutNodeBox *cap = parity_box(&page, "cap");
    const LayoutNodeBox *area = parity_box(&page, "area");
    const LayoutNodeBox *inner = parity_box(&page, "inner");
    const LayoutNodeBox *strip_box = parity_box(&page, "s");
    const DrawCommand *strip = parity_fill(&page.layout, 0x00ff00u, 0);
    const DrawCommand *x = text_command(&page.layout, "X");
    bool ok = title != NULL && padded != NULL && cap != NULL
        && area != NULL && inner != NULL && strip_box != NULL
        && strip != NULL && x != NULL
        && text_command(&page.layout, "Opinion") != NULL
        && x->x == padded->x + 40 && padded->width >= 40 + x->width
        && cap->height > 40
        && inner->height == area->height && area->height == 150
        && strip->width == 2 && strip->x == strip_box->x - 2
        && strip->y == strip_box->y && strip->height == strip_box->height;
    if (!ok)
        fprintf(stderr,
                "percentages: opinion=%d x=%d padded=%d/%d cap=%d "
                "area=%d inner=%d strip=%d,%d %dx%d box=%d,%d h%d\n",
                text_command(&page.layout, "Opinion") != NULL,
                x ? x->x : -1, padded ? padded->x : -1,
                padded ? padded->width : -1, cap ? cap->height : -1,
                area ? area->height : -1, inner ? inner->height : -1,
                strip ? strip->x : -1, strip ? strip->y : -1,
                strip ? strip->width : -1, strip ? strip->height : -1,
                strip_box ? strip_box->x : -1, strip_box ? strip_box->y : -1,
                strip_box ? strip_box->height : -1);
    CHECK(ok);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A row flex container's sized, empty ::before/::after are flex items:
   MDN's breadcrumb chevrons follow each crumb and widen it, and its search
   button's caret leads the line while space-between pushes the icon to
   the end. */
static int test_inline_replaced_percentage_height(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}"
        ".row{height:24px}img,svg{width:60px;height:100%;vertical-align:top}"
        "#border{box-sizing:border-box;padding:2px;border:1px solid}"
        "#auto{height:auto}#auto img{height:100%;width:60px}"
        "</style><body><div class=row><img id=plain width=60 height=90>"
        "<svg id=vector width=60 height=90></svg>"
        "<img id=border width=60 height=90></div>"
        "<div class=row><div id=auto><img id=indefinite width=60 height=90>"
        "</div></div></body>"));
    const LayoutNodeBox *plain = parity_box(&page, "plain");
    const LayoutNodeBox *vector = parity_box(&page, "vector");
    const LayoutNodeBox *border = parity_box(&page, "border");
    const LayoutNodeBox *indefinite = parity_box(&page, "indefinite");
    CHECK(plain && plain->width == 60 && plain->height == 24);
    CHECK(vector && vector->width == 60 && vector->height == 24);
    CHECK(border && border->width == 60 && border->height == 24);
    /* An auto-height intermediate block does not inherit the outer
       ancestor's definite percentage basis. */
    CHECK(indefinite == NULL || indefinite->height != 24);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_parity_generated_flex_items(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}"
        "ol{display:flex;list-style:none;margin:0;padding:0}"
        "li{display:flex;place-items:center}"
        "li:not(:last-child)::after{content:'';background:#ff0000;"
        "width:20px;height:20px;margin-inline:4px}"
        "button{display:flex;justify-content:space-between;width:80px;"
        "padding:0;border:0;align-items:center}"
        "button::before{content:'';width:15px;height:18px;"
        "border-bottom:2px solid #0000ff}"
        "</style><body><ol><li id=one>Web</li><li id=two>JavaScript</li>"
        "</ol><button id=b><b id=q>Q</b></button></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *one = parity_box(&page, "one");
    const LayoutNodeBox *two = parity_box(&page, "two");
    const LayoutNodeBox *button = parity_box(&page, "b");
    const LayoutNodeBox *q = parity_box(&page, "q");
    const DrawCommand *web = text_command(&page.layout, "Web");
    const DrawCommand *chevron = parity_fill(&page.layout, 0xff0000u, 0);
    const DrawCommand *caret = parity_fill(&page.layout, 0x0000ffu, 0);
    bool ok = one != NULL && two != NULL && button != NULL && q != NULL
        && web != NULL && chevron != NULL && caret != NULL
        && chevron->x == web->x + web->width + 4
        && one->width == web->width + 28
        && two->x == one->x + one->width
        && caret->x == button->x && caret->width == 15
        && q->x + q->width == button->x + 80;
    if (!ok)
        fprintf(stderr,
                "flex pseudo: web=%d+%d chevron=%d one=%d+%d two=%d "
                "caret=%d w%d q=%d+%d button=%d\n",
                web ? web->x : -1, web ? web->width : -1,
                chevron ? chevron->x : -1, one ? one->x : -1,
                one ? one->width : -1, two ? two->x : -1,
                caret ? caret->x : -1, caret ? caret->width : -1,
                q ? q->x : -1, q ? q->width : -1, button ? button->x : -1);
    CHECK(ok);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_generated_text_flex_order(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.row{display:flex;gap:5px;"
        "align-items:center;width:200px;height:30px}.row::before{content:'['}"
        ".row::after{content:']'}.reverse{flex-direction:row-reverse}"
        ".ordered::before{order:2}.ordered::after{order:-1}"
        "</style><body><div class=row><span id=normal>X</span></div>"
        "<div class='row reverse'><span id=reverse>Y</span></div>"
        "<div class='row ordered'><span id=ordered>Z</span></div></body>"));
    const DrawCommand *left = text_command(&page.layout, "[");
    const DrawCommand *right = text_command(&page.layout, "]");
    const DrawCommand *x = text_command(&page.layout, "X");
    CHECK(left && right && x);
    CHECK(left->y == x->y && right->y == x->y);
    CHECK(x->x == left->x + left->width + 5);
    CHECK(right->x == x->x + x->width + 5);
    const LayoutNodeBox *reverse = parity_box(&page, "reverse");
    const LayoutNodeBox *ordered = parity_box(&page, "ordered");
    CHECK(reverse && reverse->x > 100);
    CHECK(ordered && ordered->x > 0 && ordered->x < 100);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_block_text_control_auto_height(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}input{font-size:14px;"
        "padding:7px;border:1px solid;box-sizing:border-box;width:140px}"
        "#block,#plain,#fixed{display:block}#plain{appearance:none}"
        "#fixed{height:20px}.flex{display:flex;align-items:center}"
        "</style><body><input id=inline type=search placeholder=Search>"
        "<input id=block type=search placeholder=Search>"
        "<input id=plain type=text><input id=fixed type=text>"
        "<div class=flex><input id=flex type=search></div></body>"));
    const LayoutNodeBox *inline_box = parity_box(&page, "inline");
    const LayoutNodeBox *block = parity_box(&page, "block");
    const LayoutNodeBox *plain = parity_box(&page, "plain");
    const LayoutNodeBox *fixed = parity_box(&page, "fixed");
    const LayoutNodeBox *flex = parity_box(&page, "flex");
    CHECK(inline_box && block && plain && fixed && flex);
    CHECK(block->height == inline_box->height && block->height >= 30);
    CHECK(plain->height == block->height);
    CHECK(flex->height == block->height);
    CHECK(fixed->height == 20);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_generated_flex_percentage_edges_and_wrap(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.row{display:flex;gap:5px}"
        "#percent{width:200px}#percent::before{content:'P';padding:10%;"
        "background:red}#percent span{width:10px;flex-shrink:0}"
        "#wrap{width:60px;flex-wrap:wrap}#wrap::before{content:'AA BB';"
        "width:40px;flex-shrink:0}#wrap span{width:30px;flex-shrink:0}"
        "</style><body><div class=row id=percent><span id=q>Q</span></div>"
        "<div class=row id=wrap><span id=r>R</span></div></body>"));
    const DrawCommand *p = text_command(&page.layout, "P");
    const DrawCommand *fill = parity_fill(&page.layout, 0xff0000u, 0);
    const DrawCommand *aa = text_command(&page.layout, "AA");
    const LayoutNodeBox *q = parity_box(&page, "q");
    const LayoutNodeBox *r = parity_box(&page, "r");
    CHECK(p && fill && aa && q && r);
    CHECK(p->x == fill->x + 20);
    CHECK(fill->width == p->width + 40);
    CHECK(q->x == fill->x + fill->width + 5);
    CHECK(r->y > aa->y && r->x == 0);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_empty_inline_positioned_border_pseudo(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.icon{position:relative;"
        "float:right;border-radius:100%;background:#fff;height:42px;"
        "min-width:42px}.icon i::before{position:absolute;top:6px;"
        "bottom:0;left:0;right:0;margin:auto;border:2px solid #052962;"
        "border-bottom:0;border-right:0;content:'';height:12px;width:12px;"
        "transform:rotate(45deg)}"
        "</style><body><span class=icon id=icon><i></i></span></body>"));
    const LayoutNodeBox *icon = parity_box(&page, "icon");
    CHECK(icon != NULL && icon->width == 42 && icon->height == 42);
    TileCache cache = {0};
    uint16_t pixels[480u * 48u];
    CHECK(tile_cache_init(&cache, &page.budget, &page.layout, 8));
    CHECK(tile_cache_set_frame(&cache, pixels, 480u * 48u));
    CHECK(tile_cache_render_frame(&cache, 0, 480, 48, NULL));
    /* The rotated top/left border forms a centered upward chevron, not a
       square corner at the containing block's origin. */
    CHECK(pixels[(icon->y + 15) * 480 + icon->x + 20] != test_rgb565(0xffffff));
    CHECK(pixels[(icon->y + 22) * 480 + icon->x + 13] != test_rgb565(0xffffff));
    CHECK(pixels[(icon->y + 22) * 480 + icon->x + 27] != test_rgb565(0xffffff));
    CHECK(pixels[(icon->y + 4) * 480 + icon->x + 1] == test_rgb565(0xffffff));
    tile_cache_destroy(&cache);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* `bottom` on an absolutely positioned box refers to its containing
   block's final padding box, even when that block's height is auto and
   only known after the box is placed: Guardian's footer "Back to top"
   tab hangs 21 px below the footer. */
static int test_parity_bottom_inset_auto_height(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}p{margin:0;height:20px}"
        "footer{position:relative}"
        "#tab{position:absolute;bottom:-21px;right:20px;width:30px;"
        "height:10px}</style><body><footer id=f><p>one</p><p>two</p>"
        "<div id=tab></div></footer><p>after</p></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *footer = parity_box(&page, "f");
    const LayoutNodeBox *tab = parity_box(&page, "tab");
    bool ok = footer != NULL && tab != NULL && footer->height == 40
        && tab->y + tab->height == footer->y + 40 + 21
        && tab->x == 480 - 20 - 30;
    if (!ok)
        fprintf(stderr, "bottom inset: footer=%d+%d tab=%d,%d+%d\n",
                footer ? footer->y : -1, footer ? footer->height : -1,
                tab ? tab->x : -1, tab ? tab->y : -1,
                tab ? tab->height : -1);
    CHECK(ok);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_parity_bottom_inset_min_height(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;position:relative;min-height:272px}"
        "#content{height:600px}#wrap{height:80px}"
        "#badge{position:absolute;bottom:0;width:100%;height:40px;"
        "background:#00ff00}</style><body><div id=content>content</div>"
        "<div id=wrap><div id=badge>bottom</div></div></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *badge = parity_box(&page, "badge");
    const DrawCommand *text = text_command(&page.layout, "bottom");
    const DrawCommand *fill = parity_fill(&page.layout, 0x00ff00u, 0);
    CHECK(badge != NULL && badge->y == 640 && badge->height == 40);
    CHECK(text != NULL && text->y >= 640 && text->y < 680);
    CHECK(fill != NULL && fill->y == 640);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_parity_flexible_grid_minimum(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}.strip{display:grid;width:432px;"
        "grid-template-columns:repeat(4,1fr);gap:24px;overflow-x:auto}"
        ".strip>div{min-width:204px;height:40px}"
        "#shrink{grid-template-columns:repeat(4,minmax(0,1fr))}"
        "#floor{display:grid;grid-template-columns:minmax(10%,1fr) "
        "minmax(12.5%,2fr) minmax(0.25%,1fr)}"
        "</style><body><div class=strip><div id=a>A</div><div id=b>B</div>"
        "<div>C</div><div>D</div></div><div class=strip id=shrink>"
        "<div id=c>E</div><div id=d>F</div><div>G</div><div>H</div></div>"
        "<div id=floor><div>I</div></div></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *a = parity_box(&page, "a");
    const LayoutNodeBox *b = parity_box(&page, "b");
    const LayoutNodeBox *c = parity_box(&page, "c");
    const LayoutNodeBox *d = parity_box(&page, "d");
    CHECK(a != NULL && b != NULL && c != NULL && d != NULL);
    CHECK(a->width == 204 && b->x == a->x + 228);
    /* An explicit zero track minimum still permits the item to overflow
       its 90px track; it must not silently become an automatic minimum. */
    CHECK(c->width == 204 && d->x == c->x + 114);
    lxb_dom_node_t *shrink = find_id(
        lxb_dom_interface_node(page.document.html), "shrink");
    ComputedStyle shrink_style = style_for_node(&page.sheet, shrink, NULL);
    char tracks[128];
    CHECK(stylesheet_serialize_grid_template_tracks(
        &page.sheet, &shrink_style, false, tracks, sizeof(tracks)));
    CHECK(strcmp(tracks,
        "minmax(0px, 1fr) minmax(0px, 1fr) minmax(0px, 1fr) minmax(0px, 1fr)") == 0);
    /* Percentage floors serialize as percentages do: no trailing zeros. */
    ComputedStyle floor_style = style_for_node(
        &page.sheet, find_id(lxb_dom_interface_node(page.document.html),
                             "floor"), NULL);
    CHECK(stylesheet_serialize_grid_template_tracks(
        &page.sheet, &floor_style, false, tracks, sizeof(tracks)));
    if (strcmp(tracks, "minmax(10%, 1fr) minmax(12.5%, 2fr) minmax(0.25%, 1fr)"))
        fprintf(stderr, "percent floors: %s\n", tracks);
    CHECK(strcmp(tracks,
        "minmax(10%, 1fr) minmax(12.5%, 2fr) minmax(0.25%, 1fr)") == 0);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Non-replaced inline boxes paint their background behind each line
   fragment's content area plus padding: MDN's `code` spans and links. */
static int test_parity_inline_backgrounds(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}p{margin:0;width:120px}"
        "code{background:#00ff00;padding:2px 4px}"
        "span{background:#ff0000}</style><body>"
        "<p>Read <a href='#x'><code>map</code></a> now</p>"
        "<p>Go <span>red background that wraps</span></p></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const DrawCommand *map = text_command(&page.layout, "map");
    const DrawCommand *code_bg = parity_fill(&page.layout, 0x00ff00u, 0);
    const DrawCommand *span_first = parity_fill(&page.layout, 0xff0000u, 0);
    const DrawCommand *span_second = parity_fill(&page.layout, 0xff0000u, 1);
    size_t green_index = SIZE_MAX, text_index = SIZE_MAX;
    for (size_t i = 0; i < page.layout.count; i++) {
        if (&page.layout.commands[i] == code_bg) green_index = i;
        if (&page.layout.commands[i] == map) text_index = i;
    }
    bool ok = map != NULL && code_bg != NULL && span_first != NULL
        && span_second != NULL
        && code_bg->x == map->x - 4 && code_bg->width == map->width + 8
        && code_bg->y == map->y - 2 && code_bg->height == map->height + 4
        && green_index < text_index
        && span_second->y > span_first->y && span_second->x == 0;
    if (!ok)
        fprintf(stderr, "inline background: map=%d,%d %dx%d bg=%d,%d %dx%d "
                "span=%d,%d/%d,%d\n",
                map ? map->x : -1, map ? map->y : -1,
                map ? map->width : -1, map ? map->height : -1,
                code_bg ? code_bg->x : -1, code_bg ? code_bg->y : -1,
                code_bg ? code_bg->width : -1,
                code_bg ? code_bg->height : -1,
                span_first ? span_first->x : -1,
                span_first ? span_first->y : -1,
                span_second ? span_second->x : -1,
                span_second ? span_second->y : -1);
    CHECK(ok);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_parity_current_color_background(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;color:#123456}"
        "button{background:none;border:0;padding:4px;color:inherit}"
        "button span{display:block;width:22px;height:2px;margin:4px auto;"
        "background-color:currentColor}"
        "#later{background:currentColor;color:#00ff00;width:20px;height:10px}"
        "#override{background-color:currentColor;background-color:#ff0000;"
        "width:20px;height:10px}"
        "#transparent{background:currentColor;background:transparent;"
        "width:20px;height:10px}"
        "#inherit{background-color:inherit;color:#0000ff;width:20px;height:10px}"
        "#pseudo::after{content:'';display:block;width:20px;height:3px;"
        "background:var(--ink);color:#ffff00}#pseudo{--ink:currentColor}"
        "</style><body><button><span></span><span></span><span></span></button>"
        "<div id=later><div id=inherit></div></div><div id=override></div>"
        "<div id=transparent></div><div id=pseudo></div></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    for (size_t i = 0; i < 3; i++) {
        const DrawCommand *bar = parity_fill(&page.layout, 0x123456u, i);
        CHECK(bar != NULL && bar->width == 22 && bar->height == 2);
    }
    CHECK(parity_fill(&page.layout, 0x00ff00u, 0) != NULL);
    CHECK(parity_fill(&page.layout, 0x0000ffu, 0) != NULL);
    CHECK(parity_fill(&page.layout, 0xff0000u, 0) != NULL);
    CHECK(parity_fill(&page.layout, 0xffff00u, 0) != NULL);
    ComputedStyle body = style_for_node(&page.sheet,
        find_id(lxb_dom_interface_node(page.document.html), "later"), NULL);
    ComputedStyle transparent = style_for_node(&page.sheet,
        find_id(lxb_dom_interface_node(page.document.html), "transparent"), &body);
    CHECK(!transparent.has_background);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_image_alpha_shadow(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page, "<!doctype html><style>"
        "body{margin:0;background:white}img{display:block;width:20px;"
        "height:10px;filter:drop-shadow(0 12px 0 blue)}"
        "#soft,#clip{margin-top:14px;width:128px;filter:drop-shadow(0 16px 2px blue)}"
        "div{position:absolute;left:160px;top:10px;width:128px;height:40px;"
        "overflow:hidden;border-radius:18px}</style>"
        "<img id=art src='art.png'><img id=soft src='soft.png'>"
        "<div><img id=clip src='clip.png'></div>"));
    unsigned char pixels[] = {255,0,0,255, 0,0,0,0};
    lxb_dom_node_t *root = lxb_dom_interface_node(page.document.html);
    ImageResource image[] = {
        {.node = find_id(root, "art"), .pixels = pixels, .width = 2, .height = 1},
        {.node = find_id(root, "soft"), .pixels = pixels, .width = 2, .height = 1},
        {.node = find_id(root, "clip"), .pixels = pixels, .width = 2, .height = 1}
    };
    ImageResources images = {.items = image, .count = 3};
    layout_destroy(&page.layout);
    CHECK(layout_build(&page.layout, &page.budget, &page.document, &page.sheet,
                       NULL, &images, 480));
    TileCache cache;
    uint16_t frame[56][304];
    CHECK(tile_cache_init(&cache, &page.budget, &page.layout, 6)
          && tile_cache_set_frame(&cache, &frame[0][0], 304 * 56)
          && tile_cache_render_frame(&cache, 0, 304, 56, NULL));
    CHECK(frame[4][2] == tilefinch_rgb565_pack_u8(255, 0, 0));
    CHECK(frame[16][2] == tilefinch_rgb565_pack_u8(0, 0, 255));
    CHECK(frame[16][17] == tilefinch_rgb565_pack_u8(255, 255, 255));
    /* Soft alpha must continue across the strip boundary, without a seam
       or a shadow behind the transparent half of the image. */
    CHECK(frame[44][20] == frame[16][2] && frame[44][100] == frame[16][17]);
    CHECK(frame[44][20] < frame[44][63] && frame[44][63] < frame[44][64]
          && frame[44][64] < frame[44][100]);
    /* Compare the direct rectangular run and rounded-clip fallback in
       different tiles. Only the latter must omit the bottom corner. */
    for (int x = 20; x < 100; ++x)
        CHECK(frame[44][160 + x] == frame[44][x]);
    CHECK(frame[47][161] == frame[16][17] && frame[47][1] != frame[16][17]);
    tile_cache_destroy(&cache);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_parity_transformed_intrinsic_widths(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;font:16px Arial}"
        ".row{display:flex;gap:8px}.label{font-size:12px;font-weight:bold;"
        "padding:4px;background:#00ff00;align-self:center}"
        ".upper{text-transform:uppercase}.lower{text-transform:lowercase}"
        ".atomic{display:inline-block;padding:4px;font-kerning:none}"
        ".minimum{display:inline-block;width:min-content;overflow-wrap:anywhere}"
        "#capital{text-transform:capitalize}"
        ".digits{font:24px system-ui;font-variant-numeric:tabular-nums}"
        ".digits div{display:inline-block}#normal{font-variant-numeric:normal}"
        "</style><body><div class=row><div id=upper class='label upper'>"
        "Widely available</div><div id=upper-literal class=label>"
        "WIDELY AVAILABLE</div></div>"
        "<div class=atomic id=lower><span class=lower>WIDE LABEL</span></div>"
        "<div class=atomic id=lower-literal>wide label</div>"
        "<div class=minimum id=capital>immmmm</div>"
        "<div class=minimum id=capital-literal>Immmmm</div>"
        "<div class=digits><div id=ones>1111</div><div id=zeros>0000</div>"
        "<div id=normal>1111</div></div></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    FontSet fonts;
    CHECK(font_set_load(&fonts, &page.budget, TILEFINCH_TEST_SANS_FONT,
        TILEFINCH_TEST_SERIF_FONT, TILEFINCH_TEST_SANS_ITALIC_FONT,
        TILEFINCH_TEST_SANS_BOLD_FONT, TILEFINCH_TEST_SERIF_BOLD_FONT,
        TILEFINCH_TEST_METRIC_SANS_FONT, TILEFINCH_TEST_METRIC_SANS_BOLD_FONT,
        2u * MIB));
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, &fonts, NULL, 480);
    CHECK(page.layout_ready);
    const LayoutNodeBox *upper = parity_box(&page, "upper");
    const LayoutNodeBox *literal = parity_box(&page, "upper-literal");
    const LayoutNodeBox *lower = parity_box(&page, "lower");
    const LayoutNodeBox *lower_literal = parity_box(&page, "lower-literal");
    const LayoutNodeBox *capital = parity_box(&page, "capital");
    const LayoutNodeBox *capital_literal = parity_box(&page, "capital-literal");
    CHECK(upper != NULL && literal != NULL && lower != NULL && lower_literal != NULL);
    CHECK(capital != NULL && capital_literal != NULL);
    if (upper->width != literal->width || upper->height != literal->height
        || lower->width != lower_literal->width)
        fprintf(stderr, "transformed intrinsic: upper=%dx%d literal=%dx%d "
                "lower=%d literal=%d\n", upper->width, upper->height,
                literal->width, literal->height, lower->width, lower_literal->width);
    CHECK(upper->width == literal->width && upper->height == literal->height);
    CHECK(lower->width == lower_literal->width);
    CHECK(capital->width == capital_literal->width);
    const LayoutNodeBox *ones = parity_box(&page, "ones");
    const LayoutNodeBox *zeros = parity_box(&page, "zeros");
    const LayoutNodeBox *normal = parity_box(&page, "normal");
    CHECK(ones && zeros && normal && ones->width == zeros->width
          && normal->width != zeros->width);
    /* Wrapping one word over several lines must not turn immmmm into
       IMMMMM. Measurement and the emitted pieces use the same transform. */
    unsigned continuations = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *cmd = &page.layout.commands[i];
        if (cmd->type != DRAW_TEXT || !cmd->text_length || cmd->text[0] != 'm')
            continue;
        CHECK(draw_command_text_transform(cmd) == TEXT_TRANSFORM_NONE);
        continuations++;
    }
    CHECK(continuations >= 2);
    font_set_destroy(&fonts);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_parity_inline_block_child_margins(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}.group{display:inline-block;"
        "padding:4px;border:0;background:none}.bar{display:block;width:22px;"
        "height:2px;margin:4px auto;background:#123456}</style><body>"
        "<button class=group id=button><span class=bar></span>"
        "<span class=bar></span><span class=bar></span></button>"
        "<div class=group id=box><div class=bar></div>"
        "<div class=bar></div><div class=bar></div></div></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    for (size_t group = 0; group < 2; group++) {
        const DrawCommand *first = parity_fill(&page.layout, 0x123456u, group * 3);
        const DrawCommand *second = parity_fill(&page.layout, 0x123456u, group * 3 + 1);
        const DrawCommand *third = parity_fill(&page.layout, 0x123456u, group * 3 + 2);
        const LayoutNodeBox *box = parity_box(&page, group == 0 ? "button" : "box");
        CHECK(first != NULL && second != NULL && third != NULL && box != NULL);
        CHECK(second->y - first->y == 6 && third->y - second->y == 6);
        CHECK(first->y - box->y == 8 && box->height == 30);
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_parity_positioned_pseudo_static_margins(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}a{float:left;width:54px;"
        "height:44px;position:relative}span{margin:0 auto;position:relative;"
        "top:21px;color:transparent;font:0/0 a}"
        "span::before,span::after{content:'';position:absolute}"
        "span,span::before,span::after{display:block;width:20px;height:3px;"
        "background:#123456}span::before{margin-top:-7px}"
        "span::after{margin-top:7px}</style><body>"
        "<a><span id=bars>Menu</span></a></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const DrawCommand *middle = parity_fill(&page.layout, 0x123456u, 0);
    const DrawCommand *before = parity_fill(&page.layout, 0x123456u, 1);
    const DrawCommand *after = parity_fill(&page.layout, 0x123456u, 2);
    CHECK(middle != NULL && before != NULL && after != NULL);
    if (middle->x != 17 || middle->y != 21 || before->x != 17
        || before->y != 14 || after->x != 17 || after->y != 28)
        fprintf(stderr, "pseudo static margins: %d,%d %d,%d %d,%d\n",
            middle->x, middle->y, before->x, before->y, after->x, after->y);
    CHECK(middle->x == 17 && middle->y == 21);
    CHECK(before->x == 17 && before->y == 14);
    CHECK(after->x == 17 && after->y == 28);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_percentage_image_auto_height(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.card{display:flex;flex-direction:column;width:448px}"
        "figure{margin:0;min-height:137px;position:relative;overflow:hidden}"
        "img{display:block;width:100%;height:100%;object-fit:cover}"
        "</style><div class=card><figure id=figure><picture><img id=photo src=x></picture>"
        "</figure><p>Caption</p></div>"));
    lxb_dom_node_t *node = find_id(lxb_dom_interface_node(page.document.html), "photo");
    static unsigned char pixels[4] = {255,255,255,255};
    ImageResource image = {.node=node,.pixels=pixels,.width=343,.height=137};
    ImageResources images = {.items=&image,.count=1};
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout,&page.budget,&page.document,
        &page.sheet,NULL,&images,480);
    CHECK(page.layout_ready);
    const LayoutNodeBox *photo=parity_box(&page,"photo"),*figure=parity_box(&page,"figure");
    CHECK(photo && figure);
    CHECK(photo->width==448 && photo->height>=178 && photo->height<=179);
    CHECK(figure->height==photo->height);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_floating_generated_list_marker(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}ul{list-style:none;padding:0;margin:0}"
        "li{font:14px/19px sans-serif;overflow:hidden}a{display:block;padding:7px 0}"
        "li::before{content:'*';display:block;float:left;font-size:10px;padding:7px 3px 7px 0}"
        "</style><ul><li id=one><a>First item</a></li><li id=two><a>Second item</a></li></ul>"));
    const LayoutNodeBox *one=parity_box(&page,"one"),*two=parity_box(&page,"two");
    CHECK(one && two);
    CHECK(one->height==33 && two->y-one->y==33);
    const DrawCommand *first = text_command(&page.layout,"First");
    CHECK(first && first->y-one->y<15);
    CHECK(parity_page_destroy(&page));
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}#box{width:200px;overflow:hidden}"
        "#box::after{content:'';float:right;width:25%;height:9px;"
        "padding:2px;border:1px solid red;margin:3px;background:#123456}"
        "</style><div id=box></div>"));
    const DrawCommand *marker = parity_fill(&page.layout, 0x123456u, 0);
    const LayoutNodeBox *box = parity_box(&page, "box");
    CHECK(marker && box && marker->width == 56 && marker->height == 15
        && marker->x == 141 && marker->y == 3 && box->height == 21);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* An outside marker shares the first line of the block its item starts
   with; an item without a line there is still as high as its marker. */
static int test_list_marker_shares_the_first_block_line(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:14px/20px sans-serif}"
        "ul{margin:0}p{margin:10px 0}</style><ul>"
        "<li id=plain>plain</li><li id=block><div>block</div></li>"
        "<li id=prose><p id=p>prose</p></li><li id=empty><div></div></li>"
        "<li id=low><div style='height:5px'></div></li>"
        "<li id=tall><div style='height:50px'></div></li>"
        "<li id=fixed style='height:7px'><div></div></li>"
        "<li id=link><a href=x><div>title</div><div>price</div></a></li>"
        "<li id=text><a href=x>text<div>block</div></a></li></ul>"));
    static const struct { const char *id; int y, height; } items[] = {
        {"plain", 0, 20}, {"block", 20, 20}, {"prose", 50, 20}, {"p", 50, 20},
        {"empty", 80, 20}, {"low", 100, 20}, {"tall", 120, 50},
        {"fixed", 170, 7}, {"link", 177, 40}, {"text", 217, 40}
    };
    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); i++) {
        const LayoutNodeBox *box = parity_box(&page, items[i].id);
        CHECK(box && box->y == items[i].y && box->height == items[i].height);
    }
    const DrawCommand *text = text_command(&page.layout, "prose");
    unsigned beside = 0;
    for (size_t i = 0; text && i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        beside += command->type == DRAW_TEXT && command->y == text->y
            && command->x < text->x;
    }
    CHECK(beside == 1u);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_compact_background_geometry(void)
{
    char html[32768];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}");
    for (unsigned i = 0; i < 280; i++) {
        int n = snprintf(html + used, sizeof(html) - used,
            ".p%u{background-position:%upx %upx}", i, i, i + 1);
        CHECK(n > 0 && (size_t) n < sizeof(html) - used);
        used += (size_t) n;
    }
    CHECK((size_t) snprintf(html + used, sizeof(html) - used,
        "#a{background-position:7px 9px}"
        "#a,#b{background-image:linear-gradient(red,blue)}"
        "#b{background-position:11px 13px}"
        "#c{background-position:right 3px bottom 4px;"
        "background-image:linear-gradient(red,blue)}"
        "#d{background-position:2px 3px,4px 5px;"
        "background-image:linear-gradient(red,blue),linear-gradient(blue,red)}"
        "#e{background-position:5px 8px;background-position-x:20%%;"
        "background-position-y:30%%;background-image:linear-gradient(red,blue)}"
        "#f{background-image:linear-gradient(red,blue);background-position:0%% 0%%}"
        "div{height:20px}</style><div id=a></div><div id=b></div>"
        "<div id=c></div><div id=d></div><div id=e></div><div id=f></div>"
        "<div id=late style='background:linear-gradient(red,blue)'></div>")
        < sizeof(html) - used);
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    CHECK(page.layout.gradient_count > 0);
    const char *ids[] = {"a", "b", "c", "d", "late", "e", "f"};
    for (unsigned i = 0; i < 7; i++) {
        lxb_dom_node_t *node = find_id(
            lxb_dom_interface_node(page.document.html), ids[i]);
        ComputedStyle style = style_for_node(&page.sheet, node, NULL);
        CHECK(style.background_image_kind == STYLE_BACKGROUND_IMAGE_GRADIENT);
        const StylePaintStack *paint = stylesheet_paint_stack(
            &page.sheet, computed_style_paint_stack_id(&style));
        CHECK(paint && paint->backgrounds.count > 0);
        if (i < 2) {
            CHECK(style_paint_layer(&paint->backgrounds, 0)->position_x == (i == 0 ? 7 : 11));
            CHECK(style_paint_layer(&paint->backgrounds, 0)->position_y == (i == 0 ? 9 : 13));
        } else if (i == 2) {
            CHECK(style_paint_layer(&paint->backgrounds, 0)->position_x == 3
                && style_paint_layer(&paint->backgrounds, 0)->position_y == 4
                && (style_paint_layer(&paint->backgrounds, 0)->position_edges & 3u) == 3u);
        } else if (i == 3) {
            CHECK(paint->backgrounds.count == 2
                && style_paint_layer(&paint->backgrounds, 1)->position_x == 4
                && style_paint_layer(&paint->backgrounds, 1)->position_y == 5);
        } else if (i >= 5) {
            CHECK(style_paint_layer(&paint->backgrounds, 0)->position_x == (i == 5 ? 20 : 0)
                && style_paint_layer(&paint->backgrounds, 0)->position_y == (i == 5 ? 30 : 0)
                && style_paint_layer(&paint->backgrounds, 0)->position_edges == 0);
        }
    }
    CHECK(page.sheet.paint_storage->count < 32);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_intrinsic_float_rows(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.group{display:inline-block}"
        ".item{width:10px;height:10px}.top{clear:both;margin:auto}"
        ".left{float:left;margin-right:4px}.right{float:right}"
        "</style><div class=group id=group><div class='item top'></div>"
        "<div class='item left' id=left></div>"
        "<div class='item right' id=right></div></div>"));
    const LayoutNodeBox *group = parity_box(&page, "group");
    const LayoutNodeBox *left = parity_box(&page, "left");
    const LayoutNodeBox *right = parity_box(&page, "right");
    CHECK(group && left && right);
    CHECK(group->width == 24 && group->height == 20);
    CHECK(left->y == right->y && right->x - left->x == 14);
    CHECK(parity_page_destroy(&page));
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.group{display:inline-block;"
        "font-size:0;line-height:0}.item{display:inline-block;width:40px;"
        "height:20px;vertical-align:top}.right{float:right;height:50px}"
        ".taller{height:30px}</style><div class=group id=group>"
        "<i class=item id=before></i><b class='item right' id=float></b>"
        "<i class='item taller' id=after></i></div>"));
    group = parity_box(&page, "group");
    const LayoutNodeBox *before = parity_box(&page, "before");
    const LayoutNodeBox *floating = parity_box(&page, "float");
    const LayoutNodeBox *after = parity_box(&page, "after");
    CHECK(group && before && floating && after);
    CHECK(group->width == 120 && group->height == 50
          && before->y == floating->y && after->y == before->y
          && before->x < after->x && after->x < floating->x);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_border_color_triangles(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;background:white}"
        "#diamond{position:relative;width:0;height:0;border:10px solid;"
        "border-color:transparent transparent rgb(255, 0, 0) transparent}"
        "#diamond::after{content:'';position:absolute;left:-10px;top:10px;"
        "width:0;height:0;border:10px solid transparent;border-top-color:red}"
        "#two{border-color:red blue}#three{border-color:red blue green}"
        "#invalid{border-color:red;border-color:blue green red black white}"
        "</style><div id=diamond></div><div id=two></div>"
        "<div id=three></div><div id=invalid></div>"));
    const char *ids[] = {"diamond", "two", "three", "invalid"};
    for (unsigned i = 0; i < 4; i++) {
        ComputedStyle style = style_for_node(&page.sheet,
            find_id(lxb_dom_interface_node(page.document.html), ids[i]), NULL);
        for (unsigned side = 0; side < 4; side++) {
            uint8_t alpha;
            uint32_t color = stylesheet_border_color(&page.sheet, &style,
                (StyleBorderSide) side, &alpha);
            if (i == 0) CHECK(alpha == (side == 2 ? 255 : 0));
            else if (i == 3) CHECK(color == 0xff0000u && alpha == 255);
            else CHECK(color == ((side & 1u) ? 0x0000ffu
                : (i == 2 && side == 2 ? 0x008000u : 0xff0000u)));
        }
    }
    uint16_t pixels[480 * 40];
    TileCache cache = {0};
    CHECK(tile_cache_init(&cache, &page.budget, &page.layout, 8));
    CHECK(tile_cache_set_frame(&cache, pixels, 480u * 40u));
    CHECK(tile_cache_render_frame(&cache, 0, 480, 40, NULL));
    CHECK(pixels[15 * 480 + 10] != pixels[15 * 480]);
    CHECK(pixels[25 * 480 + 10] != pixels[25 * 480]);
    CHECK(pixels[11 * 480 + 1] == pixels[11 * 480 + 30]);
    CHECK(pixels[28 * 480 + 1] == pixels[28 * 480 + 30]);
    tile_cache_destroy(&cache);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_variable_gradient_token_boundaries(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>:root{--light:initial;--dark: ;"
        "--navigation-controls-gradient-fade-start-color-property:"
        "var(--light,#fff)var(--dark,#111);"
        "--navigation-controls-gradient-fade-middle-color-property:"
        "var(--light,#ffffffb3)var(--dark,#111111b3)}"
        "body{margin:0}#fade{width:56px;height:23px;"
        "background:linear-gradient(270deg,"
        "var(--navigation-controls-gradient-fade-start-color-property)52.47%,"
        "var(--navigation-controls-gradient-fade-middle-color-property)76.79%,"
        "transparent 87.29%)}"
        "</style><div id=fade></div>"));
    CHECK(page.layout.gradient_count == 1);
    const StyleGradient *gradient = &page.layout.gradients[0]->ramp;
    CHECK(gradient->stop_count == 3 && gradient->angle == 270
        && gradient->stops[0].argb == 0xffffffffu
        && gradient->stops[1].argb == 0xb3ffffffu
        && gradient->stops[0].position == 134);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_positioned_percentage_height_after_flow(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}#host{position:absolute;top:55px;"
        "bottom:0;width:100%;display:flex;flex-direction:column}#surface{"
        "position:relative;flex-basis:50%;flex-grow:1}#tools{position:absolute;"
        "top:0;right:0;height:100%;display:flex;flex-direction:column;"
        "flex-wrap:wrap-reverse;column-gap:10px}#tools>div{width:40px;height:80px}"
        "</style><div id=host><div id=surface><div><div id=tools>"
        "<div id=first></div><div></div><div id=third></div>"
        "</div></div></div></div>"));
    const LayoutNodeBox *surface = parity_box(&page, "surface");
    const LayoutNodeBox *tools = parity_box(&page, "tools");
    const LayoutNodeBox *first = parity_box(&page, "first");
    const LayoutNodeBox *third = parity_box(&page, "third");
    CHECK(surface && tools && first && third && surface->height == 217);
    CHECK(tools->height == surface->height && third->y == first->y
          && third->x == first->x - 50);
    CHECK(parity_page_destroy(&page));
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:14px/14px sans-serif}"
        ".outer{position:relative;width:448px}"
        ".line{display:flex;height:23px}.next{display:flex;position:absolute;"
        "top:0;right:0;width:56px;height:100%}"
        "</style><div class=outer><div><div class=line>Row</div>"
        "<div class=next id=next></div></div></div>"));
    const LayoutNodeBox *next = parity_box(&page, "next");
    CHECK(next && next->x == 392 && next->y == 0 && next->height == 23);
    CHECK(parity_page_destroy(&page));
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.host{position:relative;"
        "width:200px;padding:10px 0;border:2px solid;min-height:20px}"
        ".content{height:339px}.arrow{position:absolute;top:50%;right:0;"
        "width:16px;height:20px}.low{top:auto;bottom:25%}"
        "</style><div id=host class=host><div class=content></div>"
        "<div><a href=x id=arrow class=arrow>Go</a>"
        "<a href=y id=low class='arrow low'>Low</a></div></div>"));
    const LayoutNodeBox *host = parity_box(&page, "host");
    const LayoutNodeBox *arrow = parity_box(&page, "arrow");
    const LayoutNodeBox *low = parity_box(&page, "low");
    CHECK(host && arrow && low && host->height == 363);
    CHECK(arrow->y == host->y + 2 + 359 / 2
          && low->y == host->y + 2 + 359 - 359 / 4 - 20);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_page_font_normal_leading(void)
{
    Budget budget;
    budget_init(&budget, 8u * MIB);
    FontSet fonts = {0};
    CHECK(font_set_load_selected(&fonts, &budget, TILEFINCH_TEST_SANS_FONT,
        NULL, NULL, NULL, NULL, NULL, NULL, 2u * MIB, FONT_SET_FACE_SANS));
    FontFace web = {0};
    CHECK(font_face_load_encoded(&web, &budget, fonts.sans.data,
        fonts.sans.data_length, 2u * MIB));
    int metric = font_metric_height_fixed_at_size(&web, 922);
    CHECK(metric > 0 && metric < (922 * 6 + 2) / 5
          && font_line_height_fixed_at_size(&web, 922)
                 == ((metric + 32) / 64) * 64
          && font_line_height_fixed_at_size(&fonts.sans, 922) > metric);
    font_face_destroy(&web);
    font_set_destroy(&fonts);
    CHECK(budget.current == 0);
    return 0;
}

static int test_generated_inline_padding(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/20px monospace}"
        "p{margin:0}.label{padding:0 7px;border-left:1px solid;"
        "margin-left:3px;white-space:nowrap;background:#ddd}"
        "#generated::before{content:'I'}"
        "</style><p><a href=x id=generated class=label> Label</a></p>"
        "<p><a href=y class=label>I Label</a></p>"));
    const DrawCommand *runs[2] = {0};
    size_t count = 0;
    for (size_t i = 0; i < page.layout.count && count < 2; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type == DRAW_TEXT && command->text_length == 1
            && command->text[0] == 'I') runs[count++] = command;
    }
    CHECK(count == 2 && runs[0]->x == 11 && runs[1]->x == 11);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_button_content_centering(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}button{display:block;box-sizing:border-box;"
        "height:30px;width:80px;padding:0;border:1px solid black;font-size:14px;line-height:20px}"
        "#flex{display:flex;align-items:flex-start}#auto{height:auto;min-height:30px}"
        "#fixed{position:absolute;top:2px;height:2px;width:2px}"
        "</style><button id=plain>Plain</button><button id=nested><span>Nested</span></button>"
        "<button id=flex>Start</button><button id=positioned style='position:relative'>"
        "Positioned<i id=fixed></i></button><button id=auto>Auto</button>"));
    const DrawCommand *plain = text_command(&page.layout, "Plain");
    const DrawCommand *nested = text_command(&page.layout, "Nested");
    const DrawCommand *start = text_command(&page.layout, "Start");
    CHECK(plain && nested && start);
    CHECK(plain->y - parity_box(&page, "plain")->y == 5
        && nested->y - parity_box(&page, "nested")->y == 5
        && start->y - parity_box(&page, "flex")->y == 1);
    CHECK(parity_box(&page, "fixed")->y - parity_box(&page, "positioned")->y == 3);
    CHECK(text_command(&page.layout, "Auto")->y - parity_box(&page, "auto")->y == 5);
    CHECK(parity_page_destroy(&page));
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}button{display:block;"
        "height:50px;width:100px;border:0;padding:0}"
        "#inner{display:block;position:relative;height:30px}"
        "#icon{position:absolute;top:5px;width:5px;height:5px}"
        "</style><button><b id=inner>Label<i id=icon></i></b></button>"));
    CHECK(parity_box(&page, "inner")->y == 10
          && parity_box(&page, "icon")->y == 15);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_nested_toolbar_intrinsics(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.row{display:flex}"
        "table{border-spacing:2px}td{padding:0}button{display:flex;"
        "padding:3px;border:1px solid;height:36px;box-sizing:border-box}"
        "button span{display:block;width:60px;height:12px}"
        "</style><div class=row><div id=picker><table><tr><td>"
        "<button><span></span></button></td><td><button><span></span>"
        "</button></td></tr></table></div></div>"));
    CHECK(parity_box(&page, "picker")->width == 142);
    CHECK(parity_page_destroy(&page));
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.row{display:flex;justify-content:end}"
        "</style><div class=row><div id=count><span>1 - 45 </span>"
        "<span> of 45</span></div></div>"));
    const DrawCommand *last = text_command(&page.layout, "45");
    CHECK(last && parity_box(&page, "count")->height < 30);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_legacy_grid_gaps(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}#grid{display:grid;"
        "width:100px;grid-template-columns:20px 20px;"
        "grid-template-rows:10px 10px;grid-column-gap:11px;grid-row-gap:2px}"
        "</style><div id=grid><i></i><i id=second></i><i id=third></i></div>"));
    CHECK(parity_box(&page, "second")->x == 31
          && parity_box(&page, "third")->y == 12);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_nested_button_duration(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}button{height:30px;"
        "padding:0 10px;border:0;font-size:14px}"
        ".inner{display:flex;align-items:center;height:100%}"
        ".icon{display:block;width:10px;height:10px;background:red}"
        ".label{display:inline-block;margin-left:6px;line-height:1}"
        "button{text-indent:-999em}.wrapper{display:block;text-indent:0}"
        ".wrapper button{text-indent:inherit}"
        ".hide{display:none}</style><div class=wrapper><button><b class=inner><b class=icon></b>"
        "<b class=label><b class=hide>Listen</b><b id=duration>"
        "<span class=hide>separator</span> 4:22</b></b></b></button></div>"));
    CHECK(text_command(&page.layout, "4:22") != NULL
          && text_command(&page.layout, "4:22")->x >= 0
          && parity_box(&page, "duration")->width > 0);
    CHECK(parity_page_destroy(&page));
    return 0;
}

typedef struct {
    const char *id;
    int x, y, width, height;
} ParityExpectedBox;

static int parity_expect_boxes(const char *html,
                               const ParityExpectedBox *boxes, size_t count)
{
    ParityPage page;
    int wrong = 0;
    CHECK(parity_page_load(&page, html));
    for (size_t i = 0; i < count; i++) {
        const LayoutNodeBox *box = parity_box(&page, boxes[i].id);
        if (box != NULL && box->x == boxes[i].x && box->y == boxes[i].y
            && box->width == boxes[i].width && box->height == boxes[i].height)
            continue;
        fprintf(stderr, "#%s is %d,%d %dx%d\n", boxes[i].id,
                box == NULL ? -1 : box->x, box == NULL ? -1 : box->y,
                box == NULL ? -1 : box->width, box == NULL ? -1 : box->height);
        wrong++;
    }
    CHECK(parity_page_destroy(&page));
    return wrong;
}

#define PARITY_EXPECT_BOXES(html, boxes) \
    CHECK(parity_expect_boxes(html, boxes, \
                              sizeof(boxes) / sizeof((boxes)[0])) == 0)

static int test_grid_track_lists(void)
{
    /* Automatic repetition beside other tracks and for rows, areas past a
       dozen, and an implicit list used backwards before the first line. */
    static const ParityExpectedBox lists[] = {
        {"a1", 0, 0, 20, 10}, {"a2", 20, 0, 40, 10}, {"a6", 180, 0, 20, 10},
        {"b1", 0, 10, 100, 30}, {"b4", 100, 10, 100, 30},
        {"c14", 60, 120, 60, 10},
        {"d1", 0, 130, 30, 10}, {"d2", 70, 130, 20, 10},
        {"e1", 0, 140, 20, 10}, {"e4", 60, 140, 10, 10}};
    PARITY_EXPECT_BOXES(
        "<!doctype html><style>body{margin:0;width:200px}"
        "div{display:grid}b{height:10px}#b b{height:auto}</style>"
        "<div style='grid-template-columns:20px repeat(auto-fill,40px) 20px'>"
        "<b id=a1></b><b id=a2></b><b></b><b></b><b></b><b id=a6></b></div>"
        "<div id=b style='height:100px;grid-auto-flow:column;"
        "grid-template-rows:repeat(auto-fill,30px)'>"
        "<b id=b1></b><b></b><b></b><b id=b4></b></div>"
        "<div style='grid-template-columns:60px 60px;margin-top:-50px;"
        "grid-template-areas:\"a b\" \"c d\" \"e f\" \"g h\" \"i j\" \"k l\" "
        "\"m n\"'><b style='grid-area:a'></b><b style='grid-area:c'></b>"
        "<b style='grid-area:e'></b><b style='grid-area:g'></b>"
        "<b style='grid-area:i'></b><b style='grid-area:k'></b>"
        "<b id=c14 style='grid-area:n'></b></div>"
        "<div style='grid-template-columns:20px;"
        "grid-auto-columns:30px 40px'><b id=d1 style='grid-column:-4'></b>"
        "<b id=d2 style='grid-column:1'></b></div>"
        "<div style='grid-auto-flow:column;justify-content:start;"
        "grid-auto-columns:20px 15px 25px 10px'>"
        "<b id=e1></b><b></b><b></b><b id=e4></b></div>", lists);
    return 0;
}

static int test_grid_rows_after_content(void)
{
    static const ParityExpectedBox boxes[] = {
        /* fr rows of an automatic height are alike. */
        {"f1", 0, 0, 200, 30}, {"f2", 0, 30, 200, 30},
        /* A spanning item grows the rows it covers, not only its last. */
        {"s1", 50, 60, 150, 30}, {"s2", 50, 90, 150, 30},
        {"s3", 50, 120, 150, 30},
        /* An item is centred in the final row, not in the first guess. */
        {"c1", 100, 175, 100, 10},
        /* Percentages, floors and fr share a definite height. */
        {"p1", 0, 210, 200, 25}, {"p2", 0, 235, 200, 10},
        {"p3", 0, 245, 200, 65},
        /* Two subgrids share the rows of their parent. */
        {"u2", 0, 330, 100, 10}, {"u4", 100, 330, 100, 30},
        /* One fr is as wide as the widest content per fr. */
        {"i0", 0, 360, 60, 10}, {"i2", 30, 360, 30, 10}};
    PARITY_EXPECT_BOXES(
        "<!doctype html><style>body{margin:0;width:200px}"
        "div{display:grid}.two{grid-template-columns:1fr 1fr}</style>"
        "<div style='grid-auto-rows:1fr'><b id=f1></b>"
        "<b id=f2 style='min-height:30px'></b></div>"
        "<div style='grid-template-columns:50px 1fr'>"
        "<b style='grid-row:1/4;height:90px'></b>"
        "<b id=s1></b><b id=s2></b><b id=s3></b></div>"
        "<div class=two><b style='height:60px'></b>"
        "<b id=c1 style='align-self:center;height:10px'></b></div>"
        "<div style='height:100px;grid-template-rows:25% minmax(10%,auto) "
        "1fr'><b id=p1></b><b id=p2></b><b id=p3></b></div>"
        "<div class=two>"
        "<div style='grid-row:span 2;grid-template-rows:subgrid'>"
        "<b style='height:20px'></b><b id=u2 style='height:10px'></b></div>"
        "<div style='grid-row:span 2;grid-template-rows:subgrid'>"
        "<b style='height:10px'></b><b id=u4 style='height:30px'></b></div>"
        "</div>"
        "<div id=i0 class=two style='width:max-content'>"
        "<b style='height:10px'><i style='display:block;width:30px'></i></b>"
        "<b id=i2></b></div>", boxes);
    return 0;
}

static int test_ratio_and_empty_boxes(void)
{
    /* A ratio gives way to content only where it may, video attributes are
       one, and a positioned box without content has no width. */
    static const ParityExpectedBox boxes[] = {
        {"a1", 0, 0, 40, 20}, {"a2", 0, 20, 40, 20}, {"a3", 0, 40, 40, 50},
        {"a4", 0, 90, 40, 30}, {"a5", 0, 120, 44, 24}, {"b1", 0, 145, 120, 60},
        {"b2", 170, 149, 30, 50}, {"b3", 0, 149, 25, 50},
        {"d1", 0, 207, 200, 100}, {"d2", 0, 307, 80, 40},
        {"d3", 0, 347, 50, 50}, {"d4", 0, 397, 100, 150},
        {"d5", 0, 547, 160, 80}, {"d6", 0, 627, 80, 40},
        {"e1", 0, 668, 200, 100}, {"a", 0, 769, 0, 0}, {"b", 0, 769, 0, 0},
        {"c", 0, 769, 0, 0}, {"d", 0, 769, 0, 0}, {"e", 0, 772, 0, 0},
        {"f", 0, 769, 0, 0}, {"h", 0, 769, 40, 0}, {"i", 0, 769, 0, 0},
        {"j", 0, 769, 0, 0}};
    PARITY_EXPECT_BOXES(
        "<!DOCTYPE html><style>body{margin:0;font:10px/10px "
        "monospace}.W{width:200px;border-bottom:1px solid;"
        "overflow:hidden}.b{width:30px;"
        "height:50px}img,video,canvas{display:block}</style><div "
        "class=W><div id=a1 style='aspect-ratio:2/1;width:40px;"
        "min-height:0'><div class=b></div></div><div id=a2 "
        "style='aspect-ratio:2/1;width:40px;overflow:hidden'><div "
        "class=b></div></div><div id=a3 style='aspect-ratio:2/1;"
        "width:40px;overflow:clip'><div class=b></div></div><div id=a4 "
        "style='aspect-ratio:2/1;width:40px;min-height:30px'><div "
        "class=b></div></div><div id=a5 style='aspect-ratio:auto 2/1;"
        "width:40px;padding:2px;overflow:auto'><div class=b></div>"
        "</div></div><div class=W style='position:relative;"
        "height:60px'><div id=b1 style='position:absolute;"
        "aspect-ratio:2/1;top:0;bottom:0'></div><div id=b2 "
        "style='position:absolute;aspect-ratio:1/2;top:4px;bottom:6px;"
        "right:0;padding:5px'></div><div id=b3 "
        "style='position:absolute;aspect-ratio:1/2;top:4px;bottom:6px;"
        "left:0;padding:5px;box-sizing:border-box'></div></div><div "
        "class=W></div><div class=W><video id=d1 width=160 height=80 "
        "style='width:100%;height:auto'></video><video id=d2 width=160 "
        "height=80 style='height:40px;width:auto'></video><video id=d3 "
        "width=160 height=80 style='width:50px;height:auto;"
        "aspect-ratio:1'></video><video id=d4 width=160 "
        "style='width:100px'></video><video id=d5 width=160 height=80>"
        "</video><video id=d6 width=160 height=80 "
        "style='max-width:80px;height:auto'></video></div><div class=W "
        "style='display:flex;align-items:flex-start'><video id=e1 "
        "width=320 height=160 style='max-width:100%;height:auto'>"
        "</video></div><map id=a name=m style='position:absolute'>"
        "</map><div id=b style='position:absolute'></div><span id=c "
        "style='position:absolute'></span><map id=d "
        "style='position:fixed'><area></map><div "
        "style='position:relative;width:300px'><map id=e "
        "style='position:absolute;top:3px'><area shape=rect "
        "coords='0,0,1,1' href=x></map><p id=f "
        "style='position:absolute;margin:0'></p><ul id=h "
        "style='position:absolute;margin:0'></ul><map id=i "
        "style='float:left'></map><map id=j style='display:block;"
        "position:absolute'>  <area> </map><map id=k "
        "style='display:inline-block'></map></div>", boxes);
    return 0;
}

static int test_scrolled_end_margins(void)
{
    /* What a scroll container scrolls to counts the end margins of its
       content and its end padding, not its border, nor boxes placed outside
       it or wholly before its start. */
    static const struct { const char *id; int width, height; } sizes[] = {
        {"a1", 174, 144}, {"a4", 169, 141}, {"a5", 168, 138},
        {"a6", 100, 65}, {"b1", 100, 50}, {"b2", 100, 92},
        {"b3", 159, 129}, {"b5", 100, 50}};
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!DOCTYPE html><style>body{margin:0}.o{overflow:auto;width:100px;"
        "height:50px}.c{width:150px;height:120px}.s{width:40px;height:20px}"
        "</style><div id=a1 class=o style='padding:5px;border:3px solid'>"
        "<div class=c style='margin:7px'></div></div><div id=a4 class=o "
        "style='display:flex;gap:5px;padding:5px'><div class=c "
        "style='flex:none;margin:0 9px 11px 0'></div></div><div id=a5 "
        "class=o style='display:grid;padding:5px'><div class=c "
        "style='margin:4px'></div></div><div id=a6 class=o "
        "style='display:flex;flex-direction:column'><div class=s "
        "style='flex:none;height:60px;margin-bottom:5%'></div></div>"
        "<div id=b1 class=o><div style='position:absolute;left:-300px;"
        "height:90px;width:30px'></div></div><div id=b2 class=o><div "
        "style='height:80px;margin-bottom:12px'></div></div><div id=b3 "
        "style='width:100px;height:50px;border:2px solid;padding:3px'>"
        "<div class=c style='margin:6px'></div></div><div "
        "style='position:relative'><div id=b5 class=o><div "
        "style='position:absolute;width:300px;height:300px'><div class=c>"
        "</div></div></div></div>"));
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        const LayoutNodeBox *box = parity_box(&page, sizes[i].id);
        if (box->content_width != sizes[i].width
            || box->content_height != sizes[i].height)
            fprintf(stderr, "#%s scrolls %dx%d\n", sizes[i].id,
                    box->content_width, box->content_height);
        CHECK(box->content_width == sizes[i].width
              && box->content_height == sizes[i].height);
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_size_containment(void)
{
    /* A box that contains its size is as large as if it were empty. */
    static const ParityExpectedBox boxes[] = {
        {"a1", 0, 0, 200, 8}, {"a2", 0, 8, 200, 12}, {"a3", 0, 20, 200, 40},
        {"a4", 0, 60, 200, 0}, {"b1", 0, 61, 25, 35}, {"b2", 25, 61, 0, 35},
        {"b3", 25, 61, 175, 35}, {"c1", 0, 97, 200, 40},
        {"c2", 0, 137, 200, 0}, {"c3", 0, 137, 200, 20},
        {"d1", 0, 158, 40, 20}, {"d2", 40, 158, 160, 20},
        {"e1", 0, 179, 200, 30}, {"e2", 0, 179, 200, 30},
        {"e3", 0, 209, 200, 0}, {"e4", 0, 209, 200, 0}, {"f1", 0, 210, 10, 8},
        {"f2", 0, 210, 15, 15}, {"g1", 0, 226, 200, 40},
        {"g2", 0, 276, 200, 20}, {"g3", 0, 276, 30, 20},
        {"g4", 0, 306, 200, 20}, {"h1", 0, 337, 0, 0}, {"h2", 0, 337, 40, 20},
        {"i1", 0, 358, 200, 20}};
    PARITY_EXPECT_BOXES(
        "<!DOCTYPE html><style>body{margin:0;font:10px/10px "
        "monospace}.W{width:200px;border-bottom:1px solid;"
        "overflow:hidden}.b{width:30px;height:20px}</style><div "
        "class=W><div id=a1 style='contain:size;padding:3px;border:1px "
        "solid'><div class=b></div></div><div id=a2 "
        "style='contain:strict;min-height:12px'><div class=b></div>"
        "</div><div id=a3 style='contain:size;"
        "contain-intrinsic-size:50px 60px;max-height:40px'><div "
        "class=b></div></div><div id=a4></div></div><div class=W "
        "style='display:flex'><div id=b1 style='contain:size;"
        "contain-intrinsic-size:auto 25px auto 35px'><div class=b>"
        "</div></div><div id=b2 style='contain:inline-size'><div "
        "class=b></div></div><div id=b3 style='flex:1'></div></div>"
        "<div class=W style='display:flex;flex-direction:column;"
        "height:60px'><div id=c1 style='contain:strict;flex:1'><div "
        "class=b></div></div><div id=c2 style='contain:size'><div "
        "class=b></div></div><div id=c3><div class=b></div></div></div>"
        "<div class=W style='display:grid;grid-template-columns:auto "
        "1fr'><div id=d1 style='contain:size;"
        "contain-intrinsic-width:40px'><div class=b></div></div><div "
        "id=d2><div class=b></div></div></div><div class=W><div id=e1 "
        "style='contain:size;contain-intrinsic-block-size:30px;"
        "display:grid'><div id=e2><div class=b></div></div></div><div "
        "id=e3 style='contain:size;display:flex;"
        "contain-intrinsic-height:auto none'><div class=b></div></div>"
        "<div id=e4></div></div><div class=W style='position:relative'>"
        "<div id=f1 style='contain:size;position:absolute;"
        "contain-intrinsic-size:10px 8px'><div class=b></div></div>"
        "<div id=f2 style='contain:size;display:inline-block;"
        "vertical-align:top;contain-intrinsic-size:15px'><div class=b>"
        "</div></div></div><div class=W><div id=g1 "
        "style='contain:layout'><div style='margin:10px 0' class=b>"
        "</div></div><div id=g2 style='contain:style'><div id=g3 "
        "style='margin:10px 0' class=b></div></div><div id=g4 "
        "style='contain:size;height:20px'><div class=b></div></div>"
        "<span id=g5 style='contain:size'>x</span></div><div class=W>"
        "<div id=h1 style='content-visibility:hidden;float:left'><div "
        "class=b></div></div><div id=h2 style='contain:size;"
        "aspect-ratio:2/1;width:40px'><div class=b></div></div></div>"
        "<div class=W><div style='contain:strict;"
        "contain-intrinsic-height:20px'><div style='contain:none' "
        "id=i1><div class=b></div></div></div></div>", boxes);
    return 0;
}

static int test_sizing_words(void)
{
    /* The six sizing properties take one set of words. */
    static const ParityExpectedBox boxes[] = {
        {"a1", 10, 0, 180, 10}, {"a2", 10, 10, 180, 10},
        {"a3", 8, 24, 189, 54}, {"a4", 5, 82, 190, 10},
        {"a7", 5, 109, 190, 70}, {"a8", 5, 190, 70, 40},
        {"a9", 80, 185, 30, 20}, {"b1", 10, 236, 180, 10},
        {"b2", 10, 246, 180, 10}, {"b3", 0, 257, 200, 50},
        {"b4", 0, 308, 200, 50}, {"b5", 0, 359, 200, 28},
        {"c1", 0, 388, 200, 24}, {"c2", 0, 412, 200, 24},
        {"c3", 0, 437, 200, 20}, {"c4", 0, 457, 200, 40},
        {"c5", 0, 498, 30, 20}, {"c6", 30, 498, 30, 20},
        {"c7", 0, 549, 200, 20}, {"c8", 0, 569, 200, 10},
        {"c9", 0, 580, 200, 20}, {"d1", 0, 641, 30, 20},
        {"d2", 0, 702, 30, 20}, {"d3", 0, 723, 50, 10}, {"d4", 0, 733, 30, 10},
        {"d5", 0, 743, 40, 10}, {"d6", 0, 753, 200, 10},
        {"d7", 0, 764, 30, 20}, {"d8", 0, 764, 30, 20}};
    PARITY_EXPECT_BOXES(
        "<!DOCTYPE html><style>body{margin:0;font:10px/10px "
        "monospace}.W{width:200px;border-bottom:1px solid;"
        "overflow:hidden}.b{width:30px;"
        "height:20px}.x{height:10px}</style><div class=W><div id=a1 "
        "style='width:stretch;margin:0 10px;padding:0 5px' class=x>"
        "</div><div id=a2 style='float:left;width:stretch;margin:0 "
        "10px;padding:0 5px' class=x></div></div><div class=W "
        "style='position:relative;height:60px'><div id=a3 "
        "style='position:absolute;left:5px;width:stretch;"
        "height:stretch;margin:3px'></div></div><div class=W "
        "style='display:flex'><div id=a4 "
        "style='width:-webkit-fill-available;margin:0 5px' class=x>"
        "</div></div><div class=W style='display:flex'><div id=a5 "
        "style='width:-webkit-fill-available' class=x></div><div id=a6 "
        "style='width:60px' class=x></div></div><div class=W "
        "style='display:flex;flex-direction:column;height:80px'><div "
        "id=a7 style='height:stretch;margin:5px'></div></div><div "
        "class=W style='display:grid;grid-template-columns:80px 1fr;"
        "grid-template-rows:50px'><div id=a8 style='width:stretch;"
        "height:stretch;margin:5px;padding:2px'></div><div id=a9 "
        "style='width:-webkit-fit-content;height:-webkit-min-content'>"
        "<div class=b></div></div></div><div class=W><div id=b1 "
        "style='width:20px;min-width:stretch;margin:0 10px' class=x>"
        "</div><div id=b2 style='width:500px;max-width:stretch;"
        "margin:0 10px' class=x></div></div><div class=W "
        "style='height:50px'><div id=b3 style='height:90px;"
        "max-height:stretch'></div></div><div class=W "
        "style='height:50px'><div id=b4 style='height:9px;"
        "min-height:stretch;box-sizing:border-box;padding:3px'></div>"
        "</div><div class=W><div id=b5 style='height:stretch;"
        "padding:4px'><div class=b></div></div></div><div class=W><div "
        "id=c1 style='height:5px;min-height:max-content;padding:2px'>"
        "<div class=b></div></div><div id=c2 style='height:55px;"
        "max-height:fit-content;padding:2px'><div class=b></div></div>"
        "</div><div class=W><div id=c3 style='height:5px;"
        "min-height:min-content;max-height:10px'><div class=b></div>"
        "</div><div id=c4 style='height:max-content;min-height:40px'>"
        "<div class=b></div></div></div><div class=W "
        "style='display:flex;height:50px'><div id=c5 "
        "style='max-height:min-content'><div class=b></div></div><div "
        "id=c6 style='height:5px;min-height:fit-content'><div class=b>"
        "</div></div></div><div class=W style='display:flex;"
        "flex-direction:column;height:30px'><div id=c7 style='flex:1 1 "
        "0;min-height:min-content'><div class=b></div></div><div id=c8 "
        "style='flex:1 1 0;min-height:0'><div class=b></div></div>"
        "</div><div class=W style='display:grid;"
        "grid-template-rows:60px'><div id=c9 "
        "style='max-height:max-content'><div class=b></div></div></div>"
        "<div class=W style='position:relative;height:60px'><div id=d1 "
        "style='position:absolute;top:0;bottom:0;"
        "max-height:min-content'><div class=b></div></div></div><div "
        "class=W><div id=d2 style='display:inline-block;height:5px;"
        "min-height:min-content;vertical-align:top'><div class=b></div>"
        "</div></div><div class=W><div id=d3 style='width:50px;"
        "max-width:auto' class=x></div><div id=d4 "
        "style='max-width:30px;max-width:auto' class=x></div><div "
        "id=d5 style='width:40px;width:none' class=x></div><div id=d6 "
        "style='max-width:40px;max-width:unset' class=x></div></div>"
        "<div class=W><div style='float:left' id=d7><div id=d8 "
        "style='width:stretch'><div class=b></div></div></div></div>", boxes);
    return 0;
}

static int test_columns_and_far_places(void)
{
    /* Children across all columns, columns past a dozen or beside a full
       box, percentage gaps, out-of-flow children in a reordered row, and
       grid rows far down. */
    static const ParityExpectedBox boxes[] = {
        {"a2", 110, 0, 90, 10}, {"a3", 0, 10, 200, 10},
        {"a5", 110, 20, 90, 10}, {"b10", 180, 30, 20, 4},
        {"c3", 200, 34, 100, 10}, {"d2", 0, 52, 100, 8}, {"d3", 0, 60, 100, 4},
        {"e0", 0, 64, 20, 4}, {"e1", 20, 64, 20, 4}, {"e2", 0, 64, 20, 4},
        {"g1", 20, 72, 20, 4}, {"g2", 0, 68, 20, 4}};
    PARITY_EXPECT_BOXES(
        "<!doctype html><style>body{margin:0;"
        "width:200px}b,i{display:block;height:4px}.m{column-gap:10%}.m "
        "b{height:10px}.f{display:flex;width:80px;position:relative}.f "
        "*{width:20px}</style><div class=m style='columns:2'><b></b><b "
        "id=a2></b><b id=a3 style='column-span:all'></b><b></b><b "
        "id=a5></b></div><div style='columns:10;column-gap:0'><b></b>"
        "<b></b><b></b><b></b><b></b><b></b><b></b><b></b><b></b><b "
        "id=b10></b></div><div style='columns:2;column-gap:0;"
        "height:10px;overflow:hidden'><b style='height:10px'></b><b "
        "style='height:10px'></b><b id=c3 style='height:10px'></b>"
        "</div><div style='columns:2;column-gap:0;column-fill:auto;"
        "height:20px'><b style='height:8px'></b><b id=d2 "
        "style='height:8px'></b><b id=d3></b></div><div class=f><i "
        "style='position:absolute;order:3' id=e0></i><b "
        "style='order:2' id=e1></b><b id=e2 style='order:1'></b></div>"
        "<div style='display:grid;grid-template-columns:20px 20px'><b "
        "id=g1 style='grid-area:80/2'></b><b id=g2 "
        "style='grid-area:70/1'></b></div>", boxes);
    return 0;
}

static int test_tables_like_chromium(void)
{
    /* Cells over several rows share their height among the rows, a bottom
       caption follows them, an rtl table starts at the right, and a table
       is as wide as its columns however many there are. */
    static const ParityExpectedBox boxes[] = {
        {"g1", 0, 10, 40, 40}, {"r1", 0, 10, 40, 20}, {"s1", 0, 10, 20, 40},
        {"r2", 0, 30, 40, 20}, {"n2", 20, 30, 20, 20}, {"m2", 20, 35, 20, 10},
        {"g3", 0, 50, 40, 10}, {"k1", 0, 60, 40, 10}, {"k2", 0, 70, 40, 40},
        {"l1", 0, 110, 40, 15}, {"l2", 0, 125, 40, 15}, {"l3", 0, 140, 40, 30},
        {"t4", 0, 170, 40, 40}, {"c4", 0, 200, 40, 10}, {"t5", 0, 210, 90, 20},
        {"x1", 30, 210, 60, 10}, {"x2", 0, 210, 30, 10},
        {"x3", 60, 220, 30, 10}, {"x4", 30, 220, 30, 10},
        {"t6", 0, 230, 300, 10}, {"r6", 0, 230, 300, 10},
        {"y2", 150, 230, 150, 10}, {"t7", 0, 240, 130, 10},
        {"t8", 0, 250, 90, 10}, {"z18", 85, 250, 5, 10},
        {"v1", 2, 262, 24, 14}};
    PARITY_EXPECT_BOXES(
        "<!doctype html><style>body{margin:0;"
        "width:200px}table{border-spacing:0}td{padding:0}b{display:bloc"
        "k;width:20px;height:10px}</style><table><thead><tr><td><b></b>"
        "</thead><tbody id=g1><tr id=r1><td id=s1 rowspan=2><b "
        "style='height:40px'></b><td><b></b><tr id=r2><td id=n2><b "
        "id=m2></b></tbody><tfoot id=g3><tr><td><b></b></table><table>"
        "<tr id=k1 style='height:10px'><td rowspan=2><b "
        "style='height:50px'></b><td><tr id=k2><td><b></b></table>"
        "<table><tr id=l1><td rowspan=0><b style='height:60px'></b><td>"
        "<b></b><tr id=l2><td><b></b><tr id=l3><td><b "
        "style='height:20px'></b></table><table id=t4><caption id=c4 "
        "style='caption-side:bottom'><b></b></caption><tr><td "
        "rowspan=2><b style='height:30px'></b><td><b></b><tr><td><b>"
        "</b></table><table id=t5 dir=rtl style='width:90px'><tr><td "
        "id=x1 colspan=2><b></b><td id=x2><b></b><tr><td id=x3><b></b>"
        "<td id=x4><b></b><td><b></b></table><div "
        "style='overflow:auto'><table id=t6><tr id=r6><td nowrap><b "
        "style='width:150px'></b><td id=y2><b style='width:150px'></b>"
        "</table></div><table id=t7 style='width:100px'><tr><td><b "
        "style='width:130px'></b></table><table id=t8><tr><td><b "
        "style='width:5px'></b><td><b style='width:5px'></b><td><b "
        "style='width:5px'></b><td><b style='width:5px'></b><td><b "
        "style='width:5px'></b><td><b style='width:5px'></b><td><b "
        "style='width:5px'></b><td><b style='width:5px'></b><td><b "
        "style='width:5px'></b><td><b style='width:5px'></b><td><b "
        "style='width:5px'></b><td><b style='width:5px'></b><td><b "
        "style='width:5px'></b><td><b style='width:5px'></b><td><b "
        "style='width:5px'></b><td><b style='width:5px'></b><td><b "
        "style='width:5px'></b><td id=z18><b style='width:5px'></b>"
        "</table><table style='border-collapse:collapse'><tr id=v1><td "
        "style='border:4px solid'><b></b></table>", boxes);
    return 0;
}

static int test_long_lists_of_items(void)
{
    /* More distinct `order` values, and more boxes that wait for their
       container's height, than any fixed table: both keep their places. */
    char html[16384];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}b{width:2px;height:5px}"
        "p{position:relative;margin:0;height:auto}"
        "i{position:absolute;width:2px;height:2px}</style>"
        "<div style='display:flex'>");
    for (int i = 0; i < 90; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
            "<b id=o%d style='order:%d'></b>", i, 90 - i);
    used += (size_t) snprintf(html + used, sizeof(html) - used, "</div><p>");
    for (int i = 0; i < 60; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
            "<i id=p%d style='left:%dpx;%s'></i>", i, 2 * i,
            i % 2 == 0 ? "bottom:0" : "top:50%");
    used += (size_t) snprintf(html + used, sizeof(html) - used,
        "<span style='display:block;height:40px'></span></p>");
    CHECK(used < sizeof(html));
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    for (int i = 0; i < 150; i++) {
        char id[8];
        bool ordered = i < 90;
        int at = ordered ? i : i - 90;
        snprintf(id, sizeof(id), "%c%d", ordered ? 'o' : 'p', at);
        const LayoutNodeBox *box = parity_box(&page, id);
        CHECK(box != NULL && box->x == 2 * (ordered ? 89 - at : at)
              && box->y == (ordered ? 0 : at % 2 == 0 ? 43 : 25));
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_auto_fractional_grid_rows(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}#grid{display:grid;width:200px;"
        "grid-template-columns:auto 1fr;grid-template-rows:1fr 1fr;gap:2px 11px}"
        "#icon{grid-column:1/2;grid-row:1/3;width:35px;height:35px}"
        "#label{grid-column:2/2;grid-row:1/2;align-self:end;font-size:12px;line-height:12px}"
        "</style><div id=grid><b id=icon></b><b id=label>Radio</b></div>"));
    CHECK(parity_box(&page, "grid")->height == 35
          && parity_box(&page, "label")->x == 46
          && parity_box(&page, "label")->y >= 4
          && parity_box(&page, "label")->y <= 5);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_css_replacement_image(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}"
        ".icon{content:url('data:image/svg+xml,<svg width=\"16\" height=\"16\"><path d=\"M0 0h16v16H0Z\"/></svg>')}"
        "#block{display:block;background-image:url('data:image/svg+xml,<svg width=\"8\" height=\"8\"><path d=\"M0 0h8v8H0Z\"/></svg>')}"
        "#ordinary{content:none}</style>"
        "<span id=icon class=icon>Hidden</span><span>1:23</span>"
        "<div id=block class=icon>AlsoHidden</div>"
        "<span id=ordinary class=icon>Visible</span>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    lxb_dom_node_t *root = lxb_dom_interface_node(page.document.html);
    lxb_dom_node_t *icon = find_id(root, "icon");
    ComputedStyle style = style_for_node(&page.sheet, icon, NULL);
    CHECK(style.generated_image && style.generated_text != NULL);
    CHECK(!style_for_node(&page.sheet, find_id(root, "ordinary"), NULL).generated_image);
    ImageResources images = {0};
    CHECK(images_load_external(&page.document, &page.sheet, &images,
        &page.budget, "https://replacement.test/", "https://replacement.test/",
        NULL, 8, 64 * 1024, 32 * 1024, 64 * 1024, 1000, NULL, NULL));
    const ImageResource *image = images_find_background_source(
        &images, icon, style.generated_text, PSEUDO_NONE);
    CHECK(image_resource_available(image) && image->width == 16 && image->height == 16);
    lxb_dom_node_t *block = find_id(root, "block");
    ComputedStyle block_style = style_for_node(&page.sheet, block, NULL);
    const ImageResource *background = images_find_background_source(
        &images, block, block_style.background_image, PSEUDO_NONE);
    CHECK(image_resource_available(background)
        && background->width == 8 && background->height == 8);
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, NULL, &images, 480);
    CHECK(page.layout_ready);
    CHECK(parity_box(&page, "icon")->width == 16
        && parity_box(&page, "icon")->height == 16
        && parity_box(&page, "block")->width == 16
        && parity_box(&page, "block")->height == 16);
    CHECK(!text_command(&page.layout, "Hidden")
        && !text_command(&page.layout, "AlsoHidden")
        && text_command(&page.layout, "Visible"));
    bool painted = false;
    for (size_t i = 0; i < page.layout.count; i++)
        if (page.layout.commands[i].type == DRAW_IMAGE
            && page.layout.commands[i].image == image) painted = true;
    CHECK(painted);
    layout_destroy(&page.layout); page.layout_ready = false;
    images_destroy(&images);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_unknown_media_dimensions(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.column{width:448px;display:flex;flex-direction:column}"
        "video,iframe,canvas{display:block;width:100%;height:100%;vertical-align:top}"
        "#ratio{aspect-ratio:16/9}#tall{width:auto;height:200px}</style>"
        "<div class=column><div><video id=video></video></div></div>"
        "<div class=column><div><iframe id=frame></iframe></div></div>"
        "<div class=column><div><canvas id=canvas></canvas></div></div>"
        "<div class=column><div><video id=ratio></video></div></div>"
        "<video id=tall></video>"));
    CHECK(parity_box(&page, "video")->width == 448
        && parity_box(&page, "video")->height == 150);
    /* With its default border of two pixels. */
    CHECK(parity_box(&page, "frame")->width == 452
        && parity_box(&page, "frame")->height == 154);
    CHECK(parity_box(&page, "canvas")->width == 448
        && parity_box(&page, "canvas")->height == 224);
    CHECK(parity_box(&page, "ratio")->height == 252);
    CHECK(parity_box(&page, "tall")->width == 300
        && parity_box(&page, "tall")->height == 200);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_nested_flex_baseline(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;font:16px sans-serif}"
        ".atomic{display:inline-block;width:200px}.flex{display:flex;flex-direction:column}"
        ".label{font-size:12px;line-height:18px}.title{font-size:20px;line-height:26px}"
        ".marker{display:inline-block;width:1px;height:1px}</style>"
        "<div id=outer><span id=atomic class=atomic><span class=flex>"
        "<span class=label>Label</span><span class=title>First line<br>Second line</span>"
        "</span></span><span id=baseline class=marker></span></div>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    FontSet fonts = {0};
    CHECK(font_set_load_selected(&fonts, &page.budget, TILEFINCH_TEST_SANS_FONT,
        NULL, NULL, NULL, NULL, NULL, NULL, 2 * MIB, FONT_SET_FACE_SANS));
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, &fonts, NULL, 480);
    CHECK(page.layout_ready);
    const LayoutNodeBox *atomic = parity_box(&page, "atomic");
    const LayoutNodeBox *baseline = parity_box(&page, "baseline");
    const DrawCommand *label = text_command(&page.layout, "Label");
    CHECK(atomic && baseline && label);
    int label_baseline = label->y + font_line_baseline_at_size(
        &fonts.sans, 12 * 64, label->height);
    if (baseline->y + baseline->height != label_baseline) fprintf(stderr,
        "nested baseline: marker=%d/%d label=%d atomic-y=%d\n",
        baseline->y, baseline->height, label_baseline, atomic->y);
    CHECK(baseline->y + baseline->height == label_baseline && atomic->height == 70);
    font_set_destroy(&fonts);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* align-items:baseline aligns the items' text baselines, which include
   the half-leading of each item's line-height (CSS Flexbox 8.5,
   CSS 2.1 10.8.1): two items whose line-heights differ must still share
   one baseline. */
static int test_flex_row_baseline_line_height(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;font:16px sans-serif}"
        "#row{display:flex;align-items:baseline}"
        "#tight{line-height:16px}#loose{line-height:40px}</style>"
        "<div id=row><span id=tight>Tight</span><span id=loose>Loose</span></div>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    FontSet fonts = {0};
    CHECK(font_set_load_selected(&fonts, &page.budget, TILEFINCH_TEST_SANS_FONT,
        NULL, NULL, NULL, NULL, NULL, NULL, 2 * MIB, FONT_SET_FACE_SANS));
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, &fonts, NULL, 480);
    CHECK(page.layout_ready);
    const DrawCommand *tight = text_command(&page.layout, "Tight");
    const DrawCommand *loose = text_command(&page.layout, "Loose");
    CHECK(tight && loose && tight->height != loose->height);
    int tight_baseline = tight->y + font_line_baseline_at_size(
        &fonts.sans, 16 * 64, tight->height);
    int loose_baseline = loose->y + font_line_baseline_at_size(
        &fonts.sans, 16 * 64, loose->height);
    if (tight_baseline != loose_baseline) fprintf(stderr,
        "flex baseline: tight=%d (y=%d h=%d) loose=%d (y=%d h=%d)\n",
        tight_baseline, tight->y, tight->height,
        loose_baseline, loose->y, loose->height);
    CHECK(tight_baseline == loose_baseline);
    font_set_destroy(&fonts);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A naturally sized column flex container exports its first item's first
   baseline (CSS Flexbox 8.5). Relative positioning and z-index leave a box
   in flow (CSS Position 3, 3.4), so their text sets that baseline just as
   it does in a row; only out-of-flow (absolute) text is skipped. Each first
   item here is a row flex container, which exports no completed line
   baseline, so the column scans the item's text. */
static int test_column_flex_positioned_item_baseline(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;font:16px sans-serif}"
        ".atomic{display:inline-block;width:200px}"
        ".col{display:flex;flex-direction:column}.row{display:flex}"
        ".label{font-size:12px;line-height:18px}"
        ".tail{font-size:20px;line-height:26px}"
        ".badge{position:absolute;top:0;left:300px;font-size:30px;line-height:40px}"
        ".marker{display:inline-block;width:1px;height:1px}</style>"
        "<div><span class=atomic><span class=col><span class=row>"
        "<span class=label style=position:relative>Relative</span></span>"
        "<span class=tail>Tail</span></span></span>"
        "<span id=m1 class=marker></span></div>"
        "<div><span class=atomic><span class=col><span class=row>"
        "<span class=label style=z-index:1>Stacked</span></span>"
        "<span class=tail>Tail</span></span></span>"
        "<span id=m2 class=marker></span></div>"
        "<div><span class=atomic><span class=col>"
        "<span class=row style=position:relative><span class=label>Moved</span></span>"
        "<span class=tail>Tail</span></span></span>"
        "<span id=m3 class=marker></span></div>"
        "<div><span class=atomic><span class=col><span class=row>"
        "<span style=position:relative><span class=badge>Badge</span></span>"
        "<span class=label>Flowing</span></span>"
        "<span class=tail>Tail</span></span></span>"
        "<span id=m4 class=marker></span></div>";
    static const char *const labels[] = {
        "Relative", "Stacked", "Moved", "Flowing"
    };
    static const char *const markers[] = { "m1", "m2", "m3", "m4" };
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    FontSet fonts = {0};
    CHECK(font_set_load_selected(&fonts, &page.budget, TILEFINCH_TEST_SANS_FONT,
        NULL, NULL, NULL, NULL, NULL, NULL, 2 * MIB, FONT_SET_FACE_SANS));
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, &fonts, NULL, 480);
    CHECK(page.layout_ready);
    int failures = 0;
    for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
        const LayoutNodeBox *marker = parity_box(&page, markers[i]);
        const DrawCommand *label = text_command(&page.layout, labels[i]);
        CHECK(marker && label);
        int label_baseline = label->y + font_line_baseline_at_size(
            &fonts.sans, 12 * 64, label->height);
        if (marker->y + marker->height != label_baseline) {
            fprintf(stderr, "column baseline %s: marker=%d label=%d\n",
                    labels[i], marker->y + marker->height, label_baseline);
            failures++;
        }
    }
    CHECK(failures == 0);
    font_set_destroy(&fonts);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Row align-items:baseline uses the same first baseline: text in an
   absolutely positioned descendant is out of flow and must not set it,
   while relatively positioned or z-indexed text does (see above). */
static int test_flex_row_out_of_flow_baseline(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;font:16px sans-serif}"
        "#row{display:flex;align-items:baseline}.inner{display:flex}"
        ".label{font-size:12px;line-height:18px}"
        ".badge{position:absolute;top:0;left:300px;font-size:30px;line-height:40px}"
        "#outer{line-height:16px}</style>"
        "<div id=row><span class=inner>"
        "<span style=position:relative><span class=badge>Badge</span></span>"
        "<span class=label style=z-index:1>Inner</span></span>"
        "<span id=outer>Outer</span></div>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    FontSet fonts = {0};
    CHECK(font_set_load_selected(&fonts, &page.budget, TILEFINCH_TEST_SANS_FONT,
        NULL, NULL, NULL, NULL, NULL, NULL, 2 * MIB, FONT_SET_FACE_SANS));
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, &fonts, NULL, 480);
    CHECK(page.layout_ready);
    const DrawCommand *inner = text_command(&page.layout, "Inner");
    const DrawCommand *outer = text_command(&page.layout, "Outer");
    CHECK(inner && outer);
    int inner_baseline = inner->y + font_line_baseline_at_size(
        &fonts.sans, 12 * 64, inner->height);
    int outer_baseline = outer->y + font_line_baseline_at_size(
        &fonts.sans, 16 * 64, outer->height);
    if (inner_baseline != outer_baseline) fprintf(stderr,
        "row out-of-flow baseline: inner=%d outer=%d\n",
        inner_baseline, outer_baseline);
    CHECK(inner_baseline == outer_baseline);
    font_set_destroy(&fonts);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Out-of-flow text with no out-of-flow node box of its own must not set a
   flex first baseline either: an absolutely positioned ::before/::after
   (painted without a node box) and absolutely positioned form controls.
   Column cases compare a marker after the inline-block column with the
   first item's label; row cases compare the item's label with an outer
   item's text. */
static int test_flex_out_of_flow_generated_baseline(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;font:16px sans-serif}"
        ".atomic{display:inline-block;width:200px}"
        ".col{display:flex;flex-direction:column}.row{display:flex}"
        ".label{font-size:12px;line-height:18px}"
        ".tail{font-size:20px;line-height:26px}"
        ".badged::before{content:'NEW';position:absolute;top:0;left:300px;"
        "font-size:30px;line-height:40px}"
        ".abs{position:absolute;top:0;left:300px;font-size:30px;"
        "line-height:40px;height:40px}"
        ".marker{display:inline-block;width:1px;height:1px}"
        ".base{display:flex;align-items:baseline}.inner{display:flex}"
        ".outer{line-height:16px}</style>"
        "<div><span class=atomic><span class=col><span class=row>"
        "<span class='label badged'>Pseudo</span></span>"
        "<span class=tail>Tail</span></span></span>"
        "<span id=m1 class=marker></span></div>"
        "<div><span class=atomic><span class=col><span class=row>"
        "<input class=abs value=Badge><span class=label>Control</span></span>"
        "<span class=tail>Tail</span></span></span>"
        "<span id=m2 class=marker></span></div>"
        "<div><span class=atomic><span class=col><span class=row>"
        "<button class=abs>Badge</button><span class=label>Button</span></span>"
        "<span class=tail>Tail</span></span></span>"
        "<span id=m3 class=marker></span></div>"
        "<div class=base><span class=inner>"
        "<span class='label badged'>RowPseudo</span></span>"
        "<span class=outer>OuterA</span></div>"
        "<div class=base><span class=inner>"
        "<input class=abs value=Badge><span class=label>RowControl</span>"
        "</span><span class=outer>OuterB</span></div>";
    static const char *const labels[] = { "Pseudo", "Control", "Button" };
    static const char *const markers[] = { "m1", "m2", "m3" };
    static const char *const row_labels[] = { "RowPseudo", "RowControl" };
    static const char *const row_outers[] = { "OuterA", "OuterB" };
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    FontSet fonts = {0};
    CHECK(font_set_load_selected(&fonts, &page.budget, TILEFINCH_TEST_SANS_FONT,
        NULL, NULL, NULL, NULL, NULL, NULL, 2 * MIB, FONT_SET_FACE_SANS));
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, &fonts, NULL, 480);
    CHECK(page.layout_ready);
    int failures = 0;
    for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
        const LayoutNodeBox *marker = parity_box(&page, markers[i]);
        const DrawCommand *label = text_command(&page.layout, labels[i]);
        CHECK(marker && label);
        int label_baseline = label->y + font_line_baseline_at_size(
            &fonts.sans, 12 * 64, label->height);
        if (marker->y + marker->height != label_baseline) {
            fprintf(stderr, "column out-of-flow baseline %s: marker=%d "
                    "label=%d\n", labels[i], marker->y + marker->height,
                    label_baseline);
            failures++;
        }
    }
    for (size_t i = 0; i < sizeof(row_labels) / sizeof(row_labels[0]); i++) {
        const DrawCommand *inner = text_command(&page.layout, row_labels[i]);
        const DrawCommand *outer = text_command(&page.layout, row_outers[i]);
        CHECK(inner && outer);
        int inner_baseline = inner->y + font_line_baseline_at_size(
            &fonts.sans, 12 * 64, inner->height);
        int outer_baseline = outer->y + font_line_baseline_at_size(
            &fonts.sans, 16 * 64, outer->height);
        if (inner_baseline != outer_baseline) {
            fprintf(stderr, "row out-of-flow baseline %s: inner=%d "
                    "outer=%d\n", row_labels[i], inner_baseline,
                    outer_baseline);
            failures++;
        }
    }
    CHECK(failures == 0);
    font_set_destroy(&fonts);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Stacked slides: a baseline-aligned item whose in-flow label follows 100
   absolutely positioned slides, each in a relatively positioned wrapper
   (200 descendant boxes). The out-of-flow walk is one bounded pass (256
   boxes, a 32-entry range list); the run of slides must still skip as one
   range rather than overflow the list. The old walk restarted for every
   skipped slide and visited 20,100 boxes per baseline here. */
static int test_flex_row_many_out_of_flow_baseline(void)
{
    static const char head[] =
        "<!doctype html><style>body{margin:0;font:16px sans-serif}"
        "#row{display:flex;align-items:baseline}.inner{display:flex}"
        ".label{font-size:12px;line-height:18px}"
        ".slide{position:absolute;top:0;left:300px;font-size:30px;"
        "line-height:40px}#outer{line-height:16px}</style>"
        "<div id=row><span class=inner>";
    static const char slide[] =
        "<span style=position:relative><span class=slide>Slide</span></span>";
    static const char tail[] =
        "<span class=label>Inner</span></span>"
        "<span id=outer>Outer</span></div>";
    char html[sizeof(head) + 100 * (sizeof(slide) - 1) + sizeof(tail)];
    size_t length = 0;
    memcpy(html, head, sizeof(head) - 1);
    length += sizeof(head) - 1;
    for (int i = 0; i < 100; i++) {
        memcpy(html + length, slide, sizeof(slide) - 1);
        length += sizeof(slide) - 1;
    }
    memcpy(html + length, tail, sizeof(tail));
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    FontSet fonts = {0};
    CHECK(font_set_load_selected(&fonts, &page.budget, TILEFINCH_TEST_SANS_FONT,
        NULL, NULL, NULL, NULL, NULL, NULL, 2 * MIB, FONT_SET_FACE_SANS));
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, &fonts, NULL, 480);
    CHECK(page.layout_ready);
    const DrawCommand *inner = text_command(&page.layout, "Inner");
    const DrawCommand *outer = text_command(&page.layout, "Outer");
    CHECK(inner && outer);
    int inner_baseline = inner->y + font_line_baseline_at_size(
        &fonts.sans, 12 * 64, inner->height);
    int outer_baseline = outer->y + font_line_baseline_at_size(
        &fonts.sans, 16 * 64, outer->height);
    if (inner_baseline != outer_baseline) fprintf(stderr,
        "row stacked slides baseline: inner=%d outer=%d\n",
        inner_baseline, outer_baseline);
    CHECK(inner_baseline == outer_baseline);
    font_set_destroy(&fonts);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A generated flex item's box lives in the flex order plan, not in
   layout->node_boxes, and has no descendant boxes. Its relatively
   positioned (and z-indexed) text is in the positioned paint phase, still
   in flow, so it sets the item's baseline. The old out-of-flow walk did
   pointer arithmetic between the plan's box and node_boxes and read
   records outside the array (an ASan report in the sanitize preset). */
static int test_flex_generated_positioned_item_baseline(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;font:16px sans-serif}"
        ".row{display:flex;align-items:baseline;line-height:16px}"
        ".rel::before{content:'$';position:relative;font-size:28px;"
        "line-height:34px}"
        ".stack::before{content:'#';position:relative;z-index:2;"
        "font-size:28px;"
        "line-height:34px}</style>"
        "<div class='row rel'><span id=a>Rel</span></div>"
        "<div class='row stack'><span id=b>Stack</span></div>";
    static const char *const labels[] = { "Rel", "Stack" };
    static const char *const marks[] = { "$", "#" };
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    FontSet fonts = {0};
    CHECK(font_set_load_selected(&fonts, &page.budget, TILEFINCH_TEST_SANS_FONT,
        NULL, NULL, NULL, NULL, NULL, NULL, 2 * MIB, FONT_SET_FACE_SANS));
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, &fonts, NULL, 480);
    CHECK(page.layout_ready);
    int failures = 0;
    for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
        const DrawCommand *label = text_command(&page.layout, labels[i]);
        const DrawCommand *mark = text_command(&page.layout, marks[i]);
        CHECK(label && mark);
        if (!draw_command_has_positioned_phase(mark)) {
            fprintf(stderr, "generated item %s: not positioned phase\n",
                    marks[i]);
            failures++;
        }
        int label_baseline = label->y + font_line_baseline_at_size(
            &fonts.sans, 16 * 64, label->height);
        int mark_baseline = mark->y + font_line_baseline_at_size(
            &fonts.sans, 28 * 64, mark->height);
        if (label_baseline != mark_baseline) {
            fprintf(stderr, "generated item baseline %s: label=%d mark=%d\n",
                    labels[i], label_baseline, mark_baseline);
            failures++;
        }
    }
    CHECK(failures == 0);
    font_set_destroy(&fonts);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_fractional_tracking(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;font-size:16px;line-height:20px}"
        ".half{letter-spacing:.5px}.negative{letter-spacing:calc(-.25px - .25px)}"
        "#wrap{width:50px;word-break:break-all}"
        "#split,#negative{white-space:nowrap}</style>"
        "<div id=wrap class=half>ABCD</div>"
        "<div id=split class=half>R<span>S</span>T</div>"
        "<div id=negative class=negative>U<span>V</span>W</div>"
        "<div class=half><span>A</span><span>B</span><span>C</span><span>D</span></div>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *wrap = parity_box(&page, "wrap");
    CHECK(wrap && wrap->height == 20);
    const DrawCommand *r = text_command(&page.layout, "R");
    const DrawCommand *s = text_command(&page.layout, "S");
    const DrawCommand *t = text_command(&page.layout, "T");
    const DrawCommand *u = text_command(&page.layout, "U");
    const DrawCommand *v = text_command(&page.layout, "V");
    const DrawCommand *w = text_command(&page.layout, "W");
    CHECK(r && s && t && u && v && w);
    CHECK(draw_command_text_letter_spacing_fixed(r) == 32
        && draw_command_text_scale(r) == 2
        && draw_command_text_x_fixed(s) - draw_command_text_x_fixed(r) == 12 * 64 + 32
        && draw_command_text_x_fixed(t) - draw_command_text_x_fixed(s) == 12 * 64 + 32);
    CHECK(draw_command_text_letter_spacing_fixed(u) == -32
        && draw_command_text_x_fixed(v) - draw_command_text_x_fixed(u) == 12 * 64 - 32
        && draw_command_text_x_fixed(w) - draw_command_text_x_fixed(v) == 12 * 64 - 32);
    DrawCommand packed = *r;
    for (int fixed = -128 * 64; fixed <= 127 * 64 + 63; fixed += 17) {
        draw_command_set_text_letter_spacing_fixed(&packed, fixed);
        CHECK(draw_command_text_letter_spacing_fixed(&packed) == fixed
            && draw_command_text_scale(&packed) == 2
            && packed.radius == r->radius && packed.image_fit == r->image_fit);
    }
    TileCache cache;
    uint16_t *frame = budget_malloc(&page.budget, 480u * 80u * sizeof(*frame));
    CHECK(frame && tile_cache_init(&cache, &page.budget, &page.layout, 4)
        && tile_cache_set_frame(&cache, frame, 480u * 80u)
        && tile_cache_render_frame(&cache, 0, 480, 80, NULL));
    /* Independent split commands paint the same half-pixel glyph positions. */
    CHECK(memcmp(frame, frame + 480u * 60u, 480u * 20u * sizeof(*frame)) == 0);
    tile_cache_destroy(&cache);
    budget_free(&page.budget, frame);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_flex_thumbnail_text_column(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}.row{display:flex;width:448px}"
        ".row>a{display:flex;width:100%}.row>a:first-child{flex:1}"
        ".media{display:flex;flex-direction:column;min-width:95px;align-self:flex-start}"
        ".picture{width:95px;height:95px}.text{display:inline-block;width:100%;"
        "flex:75%;align-items:flex-start;margin-inline-start:12px}"
        ".title{display:block}</style><div class=row>"
        "<a><div class=media><div class=picture></div></div></a>"
        "<a><div id=text class=text><span id=title class=title>"
        "A long descriptive title for the adjacent story card</span></div></a></div>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *text = parity_box(&page, "text");
    const LayoutNodeBox *title = parity_box(&page, "title");
    CHECK(text && title && text->x == 107 && text->width == 341
        && title->x == 107 && title->width == 341);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_column_generated_ratio_spacer(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.media{display:flex;"
        "flex-direction:column;position:relative;overflow:hidden;width:448px}"
        ".media::after{content:'';display:block;padding-bottom:56.25%}"
        "picture{width:100%}img{position:absolute;inset:0;width:100%;height:100%}"
        "h2{margin:0}</style><div class=media id=media><picture>"
        "<img id=image width=448 height=252></picture></div><h2 id=title>Title</h2>"));
    const LayoutNodeBox *media = parity_box(&page, "media");
    const LayoutNodeBox *image = parity_box(&page, "image");
    const LayoutNodeBox *title = parity_box(&page, "title");
    CHECK(media && image && title && media->height == 252
        && image->height == 252 && title->y >= 252);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_positioned_flex_pseudo_static_alignment(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.row{position:relative;"
        "display:flex;align-items:center;width:56px;height:23px}"
        ".row::before{content:'';position:absolute;right:-12px;"
        "width:32px;height:32px;background:#123456}"
        ".row::after{content:'';display:inline-block;width:12px;height:12px}"
        "</style><div class=row></div>"));
    const DrawCommand *circle = parity_fill(&page.layout, 0x123456u, 0);
    CHECK(circle && circle->x == 36 && circle->y == -4
        && circle->width == 32 && circle->height == 32);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_negative_margin_reaches_enclosing_floats(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;width:480px}"
        "header{height:44px}header i{float:left;width:176px;height:44px}"
        "header b{float:right;width:80px;height:44px}"
        "section{position:relative}section::before{content:'';display:table}"
        "#strip{width:100%;height:64px;overflow:hidden;margin-top:-5px}"
        "</style><header><i></i><b></b></header>"
        "<section id=parent><div id=strip></div></section>"));
    const LayoutNodeBox *parent = parity_box(&page, "parent");
    const LayoutNodeBox *strip = parity_box(&page, "strip");
    CHECK(parent && strip && parent->y == 44
          && strip->y == 44 && strip->width == 480);
    CHECK(parity_page_destroy(&page));
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;width:480px}"
        "header{height:44px}header i{float:left;width:60px;height:44px}"
        "#box::after{content:'';display:table;clear:both}"
        "#box b{float:left;width:200px;height:20px}"
        "</style><header><i></i><i></i><i></i><i></i>"
        "<i></i><i></i><i></i><i></i></header>"
        "<section><div id=box><b></b><b></b><b></b>"
        "<b></b><b></b><b></b></div></section>"));
    const LayoutNodeBox *box = parity_box(&page, "box");
    CHECK(box && box->y == 44 && box->height == 60);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_system_font_family_identity(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>#a{font-family:-apple-system,Arial}"
        "#b{font-family:system-ui}#c{font-family:BlinkMacSystemFont}"
        "#d{font-family:Arial}</style><div id=a>A</div>"
        "<div id=b>B</div><div id=c>C</div><div id=d>D</div>"));
    lxb_dom_node_t *root = lxb_dom_interface_node(page.document.html);
    const char *ids[] = {"a", "b", "c", "d"};
    for (size_t i = 0; i < 4; i++) {
        ComputedStyle style = style_for_node(
            &page.sheet, find_id(root, ids[i]), NULL);
        CHECK(style.font_family == (i == 3
              ? FONT_METRIC_SANS : FONT_SYSTEM_SANS));
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_clamp_requires_vertical_box(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:10px/12px monospace}"
        ".text{width:42px;overflow:hidden;text-overflow:ellipsis;"
        "-webkit-line-clamp:1;-webkit-box-orient:vertical}"
        "#plain{display:block}#clamped{display:-webkit-box}"
        "</style><div id=plain class=text>alpha beta gamma</div>"
        "<div id=clamped class=text>alpha beta gamma</div>"));
    const LayoutNodeBox *plain = parity_box(&page, "plain");
    const LayoutNodeBox *clamped = parity_box(&page, "clamped");
    CHECK(plain && clamped && plain->height == 36
          && clamped->height == 12);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_generated_icon_intrinsic_space(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/20px monospace}"
        ".row{height:40px}.float{float:right}a{display:inline-block;"
        "padding:3px 12px;border:3px solid;margin-left:8px}"
        "i{font-style:normal}i::before{content:'X'}"
        "#own::before{content:'X'}"
        "</style><div class=row><div class=float><a id=icon><i></i> Alpha</a></div></div>"
        "<div class=row><div class=float><a id=literal>X Alpha</a></div></div>"
        "<div class=row><div class=float><a id=own> Alpha</a></div></div>"));
    const LayoutNodeBox *icon = parity_box(&page, "icon");
    const LayoutNodeBox *literal = parity_box(&page, "literal");
    const LayoutNodeBox *own = parity_box(&page, "own");
    CHECK(icon && literal && own);
    if (icon->width != literal->width || icon->height != literal->height
        || own->width != literal->width || own->height != literal->height)
        fprintf(stderr, "generated spacing icon=%dx%d own=%dx%d literal=%dx%d\n",
            icon->width, icon->height, own->width, own->height,
            literal->width, literal->height);
    CHECK(icon->width == literal->width && icon->height == literal->height
          && own->width == literal->width && own->height == literal->height);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_adjacent_nowrap_inline_boundaries(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/20px monospace}"
        ".row{width:130px}.tag{white-space:nowrap;padding:0 7px}"
        "#joined{overflow:hidden;text-overflow:ellipsis}"
        "#multi{overflow:hidden;text-overflow:ellipsis}"
        "#atomic .tag{display:inline-block}"
        "</style><div id=joined class=row><span class=tag>First tag</span>"
        "<span class=tag>Second tag</span><span class=tag>Third tag</span></div>"
        "<div id=visible class=row><span class=tag>First tag</span>"
        "<span class=tag>Second tag</span></div>"
        "<div id=spaced class=row><span class=tag>First tag</span> "
        "<span class=tag>Second tag</span></div>"
        "<div id=atomic class=row><span class=tag>First tag</span>"
        "<span class=tag>Second tag</span></div>"
        "<div id=hyphen class=row>abcdefghij-<span class=tag>Second tag</span></div>"
        "<div id=cjk class=row>日本語日本語<span class=tag>Second tag</span></div>"
        "<div id=multi class=row><span class=tag>Veryverylonglabel</span> "
        "<span class=tag>Tail</span></div>"));
    const LayoutNodeBox *joined = parity_box(&page, "joined");
    const LayoutNodeBox *visible = parity_box(&page, "visible");
    const LayoutNodeBox *spaced = parity_box(&page, "spaced");
    const LayoutNodeBox *atomic = parity_box(&page, "atomic");
    CHECK(joined && visible && spaced && atomic);
    if (joined->height != 20 || visible->height != 20)
        fprintf(stderr, "nowrap boundaries joined=%d visible=%d spaced=%d atomic=%d\n",
            joined->height, visible->height, spaced->height, atomic->height);
    CHECK(joined->height == 20 && visible->height == 20
          && spaced->height > joined->height && atomic->height > joined->height);
    const LayoutNodeBox *hyphen = parity_box(&page, "hyphen");
    const LayoutNodeBox *cjk = parity_box(&page, "cjk");
    const LayoutNodeBox *multi = parity_box(&page, "multi");
    CHECK(hyphen && cjk && multi && hyphen->height == 40
          && cjk->height == 40 && multi->height == 40);
    size_t markers = 0;
    for (size_t i = joined->command_start; i < joined->command_end; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type == DRAW_TEXT && command->text_length == 3
            && memcmp(command->text, "\xe2\x80\xa6", 3) == 0) markers++;
    }
    CHECK(markers == 1 && text_command(&page.layout, "Tail") != NULL);
    CHECK(parity_page_destroy(&page));
    /* Refusing the optional marker must leave the original text and hit
       regions available to ordinary overflow clipping. */
    Budget budget;
    budget_init(&budget, MIB);
    DrawCommand *command = budget_calloc(&budget, 1, sizeof(*command));
    CHECK(command != NULL);
    *command = (DrawCommand) {.type = DRAW_TEXT, .text = "Verylonglabel",
        .text_length = 13, .width = 100, .height = 20,
        .font_size = 16, .scale = 1, .opacity_scale = 255};
    LinkRegion link = {.width = 100, .height = 20};
    LayoutDocument layout = {.budget = &budget, .commands = command,
        .count = 1, .capacity = 1, .links = &link, .link_count = 1};
    LineState line = {.layout = &layout, .x = 100, .right = 30,
        .base_right = 30, .line_height = 20, .has_text_character = true,
        .inline_overflow_ellipsis = true};
    budget.limit = budget.current;
    layout_flush_line(&line);
    CHECK(layout.count == 1 && command->text_length == 13
          && command->width == 100 && link.width == 100);
    budget_free(&budget, command);
    CHECK(budget.current == 0);
    return 0;
}

static int test_generated_atomic_nowrap(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px/22px sans-serif}"
        ".item{width:60px;white-space:nowrap}.pre{white-space:pre}"
        ".item span{display:inline-block;width:60px}"
        ".item::after{content:'|';display:inline-block;padding:0 8px}"
        "</style><div class=item><span>First</span></div>"
        "<div class='item pre'><span>Second</span></div>"));
    const DrawCommand *first = text_command(&page.layout, "First");
    const DrawCommand *second = text_command(&page.layout, "Second");
    const DrawCommand *bars[2] = {0};
    size_t count = 0;
    for (size_t i = 0; i < page.layout.count && count < 2; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type == DRAW_TEXT && command->text_length == 1
            && command->text[0] == '|') bars[count++] = command;
    }
    CHECK(first && second && count == 2);
    /* The font-free fallback places atomic text six pixels below the
       sibling ink, which its own 22-pixel line adds to the row. Both still
       occupy one line, not a second one introduced at the generated item's
       overflow boundary. */
    CHECK(bars[0]->y == first->y + 6 && bars[1]->y == second->y + 6);
    CHECK(second->y == first->y + 24);
    CHECK(bars[0]->x >= 60 && bars[1]->x >= 60);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_parity_generated_inline_spacing(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}"
        "header{display:flex;height:52px;width:240px}"
        "#wrap{display:flex;align-items:center;width:100%}"
        "h2{margin:0;font:14px/18px sans-serif;display:-webkit-box;"
        "-webkit-box-orient:vertical;-webkit-line-clamp:1}"
        "h2::before{content:'M';width:15px;margin-right:2px}"
        "#odds{font:10px/12px sans-serif}"
        "#odds::after{content:'';display:inline-block;width:3px;"
        "height:3px;margin:0 2px;background:#123456;"
        "position:relative;top:-2px}"
        "#bets{display:flex;justify-content:center;align-items:center;"
        "flex-wrap:wrap;gap:4px;width:240px;margin:0;padding:0;"
        "list-style:none;font:11px/13px sans-serif}"
        "#bets li{float:left;position:relative;top:-2px}"
        "#bets li:first-child::after{content:'';display:inline-block;"
        "width:3px;height:3px;margin:0 2px;background:#654321;"
        "position:relative;top:-2px}"
        "#text-atomic{font:10px/12px sans-serif}"
        "#text-atomic::before{content:'Z';display:inline-block;"
        "position:relative;top:-4px}"
        "#percent-atomic{width:100px;font:10px/12px sans-serif}"
        "#percent-atomic::before{content:'';display:inline-block;"
        "width:50%;height:3px;background:#abcdef}"
        "</style><body><header><div id=wrap><div id=heading>"
        "<h2>Headline</h2></div></div></header><div id=odds>Spread</div>"
        "<ul id=bets><li>\n<span>A</span>\n </li>"
        "<li><span>Second wager</span></li></ul>"
        "<div id=text-atomic>Body</div>"
        "<div id=percent-atomic>Tail</div></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *heading = parity_box(&page, "heading");
    const DrawCommand *icon = text_command(&page.layout, "M");
    const DrawCommand *title = text_command(&page.layout, "Headline");
    const DrawCommand *spread = text_command(&page.layout, "Spread");
    const DrawCommand *dot = parity_fill(&page.layout, 0x123456u, 0);
    const DrawCommand *first = text_command(&page.layout, "A");
    const DrawCommand *separator = parity_fill(&page.layout, 0x654321u, 0);
    CHECK(heading && icon && title && spread && dot);
    CHECK(title->x >= icon->x + icon->width + 2);
    CHECK(heading->y == (52 - heading->height) / 2);
    CHECK(dot->x == spread->x + spread->width + 2);
    CHECK(dot->y > spread->y && dot->y < spread->y + spread->height);
    CHECK(first && separator);
    CHECK(separator->y > first->y
          && separator->y < first->y + first->height);
    const DrawCommand *generated = text_command(&page.layout, "Z");
    const DrawCommand *body = text_command(&page.layout, "Body");
    const DrawCommand *percent = parity_fill(&page.layout, 0xabcdefu, 0);
    /* This font-free fixture uses the documented 3/4-height fallback
       baseline. Relative positioning moves ink, not the flow baseline. */
    CHECK(generated && body
          && body->y + body->height * 3 / 4
             == generated->y + generated->height * 3 / 4 + 4);
    CHECK(percent && percent->width == 50);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_parity_inherited_box_sizing(void)
{
    static const char html[] =
        "<!doctype html><style>html{box-sizing:border-box}body{margin:0}"
        "*,::before,::after{box-sizing:inherit}"
        "section{width:200px;padding:16px;border:2px solid}"
        "section div{width:100%;padding:10px;border:1px solid}"
        "#content{box-sizing:content-box}"
        "#initial{box-sizing:initial}#unset{box-sizing:unset}"
        "#last{box-sizing:inherit;box-sizing:content-box}"
        "#invalid{box-sizing:inherit;box-sizing:not-border-box}"
        "#var{--size:inherit;box-sizing:var(--size)}"
        "#pseudo::after{content:'';display:block;width:100%;height:10px;"
        "padding:4px;border:1px solid #123456}"
        "</style><body><section id=border><div id=child></div></section>"
        "<section id=content><div id=content-child></div></section>"
        "<section id=initial></section><section id=unset></section>"
        "<section id=last></section><section id=var></section>"
        "<section id=invalid></section>"
        "<section id=inline style='box-sizing:content-box;box-sizing:inherit'>"
        "</section><section id=pseudo></section></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *border = parity_box(&page, "border");
    const LayoutNodeBox *child = parity_box(&page, "child");
    const LayoutNodeBox *content = parity_box(&page, "content");
    const LayoutNodeBox *content_child = parity_box(&page, "content-child");
    CHECK(border && child && content && content_child);
    CHECK(border->width == 200 && child->width == 164);
    CHECK(content->width == 236 && content_child->width == 222);
    CHECK(parity_box(&page, "initial")->width == 236);
    CHECK(parity_box(&page, "unset")->width == 236);
    CHECK(parity_box(&page, "last")->width == 236);
    /* --size itself inherits, and no ancestor has one: box-sizing is unset. */
    CHECK(parity_box(&page, "var")->width == 236);
    CHECK(parity_box(&page, "invalid")->width == 200);
    CHECK(parity_box(&page, "inline")->width == 200);
    const DrawCommand *edge = parity_fill(&page.layout, 0x123456u, 0);
    CHECK(edge && edge->width == 164);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_appended_generated_layers(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<style>body{margin:0}section{background:#123456;height:250px}"
        "div{position:relative;height:20px}div::after{content:'';"
        "position:absolute;inset:0;background:linear-gradient(red,blue),"
        "linear-gradient(blue,red)}</style><p>Before</p><section><div></div></section>"));
    const DrawCommand *before = text_command(&page.layout, "Before");
    CHECK(before && before->height < 40);
    unsigned layers = 0;
    for (size_t i = 0; i < page.layout.count; ++i) {
        const DrawCommand *cmd = &page.layout.commands[i];
        if (cmd->type == DRAW_FILL_RECT && draw_command_fill_gradient(cmd, NULL)) {
            CHECK(cmd > before && cmd->height == 20);
            ++layers;
        }
    }
    CHECK(layers == 2);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_link_defaults_and_generated_gradient(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;color:#008000}"
        "#inherit{color:inherit}#explicit{color:#112233}"
        "#stripe{position:relative;height:4px;width:300px}"
        "#stripe::after{content:'';position:absolute;left:0;right:0;top:0;"
        "height:4px;background:linear-gradient(to right,#ff0000 0%,"
        "#ff0000 33.33%,#000000 33.33%,#000000 66.66%,#0000ff 66.66%)}"
        "</style><body><div id=stripe></div>"
        "<a href=''>DefaultLink</a><a>NoDestination</a>"
        "<a id=inherit href='#'>InheritedLink</a>"
        "<a id=explicit href='#'>ExplicitLink</a></body>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const DrawCommand *normal = text_command(&page.layout, "DefaultLink");
    const DrawCommand *plain = text_command(&page.layout, "NoDestination");
    const DrawCommand *inherited = text_command(&page.layout, "InheritedLink");
    const DrawCommand *explicit = text_command(&page.layout, "ExplicitLink");
    const DrawCommand *gradient = NULL;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type == DRAW_FILL_RECT
            && draw_command_fill_gradient(command, NULL)) gradient = command;
    }
    bool links_ok = normal && plain && inherited && explicit
        && normal->color == 0x0000ff && plain->color == 0x008000
        && inherited->color == 0x008000 && explicit->color == 0x112233;
    bool gradient_ok = gradient && gradient->x == 0 && gradient->y == 0
        && gradient->width == 300 && gradient->height == 4
        && page.layout.gradient_count == 1;
    TileCache cache = {0};
    uint16_t pixels[480u * 8u];
    CHECK(tile_cache_init(&cache, &page.budget, &page.layout, 8));
    CHECK(tile_cache_set_frame(&cache, pixels, 480u * 8u));
    CHECK(tile_cache_render_frame(&cache, 0, 480, 8, NULL));
    gradient_ok = gradient_ok
        && pixels[480u + 50u] == test_rgb565(0xff0000)
        && pixels[480u + 150u] == test_rgb565(0x000000)
        && pixels[480u + 250u] == test_rgb565(0x0000ff);
    tile_cache_destroy(&cache);
    if (!links_ok || !gradient_ok)
        fprintf(stderr, "link defaults=%d gradient=%d default=%06x gradients=%zu\n",
                links_ok, gradient_ok, normal ? normal->color : 0u,
                page.layout.gradient_count);
    CHECK(parity_page_destroy(&page));
    CHECK(links_ok && gradient_ok);
    return 0;
}

static int test_compact_controls_and_generated_intrinsics(unsigned checks)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0;font:16px Arial}"
        ".row{display:flex;width:480px;gap:12px}"
        "#label{flex:1}#compact{flex:0 0 44px}"
        "input{width:100%;box-sizing:border-box}input::placeholder{opacity:0}"
        "#heading{max-width:fit-content;letter-spacing:2px}"
        "#heading::after{content:'\\00a0|'}"
        "#normal{font-weight:normal}#visible,#entered{color:#102030}"
        "#visible::placeholder{color:#445566;opacity:.5}"
        "#entered::placeholder{color:red;opacity:0}</style><body>"
        "<div class=row><div id=label>Label</div><form id=compact>"
        "<input id=entry placeholder=Search></form></div>"
        "<div id=heading>VIDEOS</div>"
        "<table><tr><th id=header>Header</th><td id=cell>Cell</td>"
        "<th id=normal>Normal</th></tr></table>"
        "<input id=visible placeholder=Hint><input id=entered placeholder=Hint value=Value>"
        "</body>"));
    const LayoutNodeBox *compact = parity_box(&page, "compact");
    const LayoutNodeBox *heading = parity_box(&page, "heading");
    const DrawCommand *word = text_command(&page.layout, "VIDEOS");
    const DrawCommand *suffix = text_command(&page.layout, "\xc2\xa0|");
    if (checks & 1u) CHECK(compact && compact->width == 44);
    if ((checks & 2u) && !(heading && word && suffix && word->y == suffix->y)) {
        fprintf(stderr, "generated intrinsic: heading=%d word=%d,%d suffix=%d,%d\n",
            heading ? heading->width : -1, word ? word->x : -1,
            word ? word->y : -1, suffix ? suffix->x : -1, suffix ? suffix->y : -1);
        for (size_t i = 0; i < page.layout.count; i++) {
            const DrawCommand *c = &page.layout.commands[i];
            if (c->type == DRAW_TEXT) fprintf(stderr, "text %.*s %d,%d %dx%d\n",
                (int) c->text_length, c->text, c->x, c->y, c->width, c->height);
        }
    }
    if (checks & 2u) CHECK(heading && word && suffix && word->y == suffix->y);
    if (checks & 4u) {
        CHECK(text_command(&page.layout, "Search") == NULL);
        const DrawCommand *hint = text_command(&page.layout, "Hint");
        const DrawCommand *entered = text_command(&page.layout, "Value");
        CHECK(hint && hint->color == 0x445566
            && hint->opacity_scale == alpha_opacity_scale(128));
        CHECK(entered && entered->color == 0x102030
            && entered->opacity_scale == alpha_opacity_scale(255));
    }
    lxb_dom_node_t *root = lxb_dom_interface_node(page.document.html);
    if (checks & 8u) CHECK(style_for_node(&page.sheet, find_id(root, "header"), NULL).font_weight == 700);
    CHECK(style_for_node(&page.sheet, find_id(root, "cell"), NULL).font_weight == 400);
    CHECK(style_for_node(&page.sheet, find_id(root, "normal"), NULL).font_weight == 400);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_inline_badge_baseline_and_mask_size(unsigned checks)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}p{margin:0;font-size:20px;line-height:40px}"
        "#badge{font-size:10px;padding:0 4px 1px;border:1px solid #112233;"
        "border-radius:5px;background:#aabbcc}"
        "#icon{position:relative;width:30px;height:40px}"
        "#icon::before{content:'';position:absolute;width:15px;height:100%;"
        "background:#123456;mask:url(icon.svg) center/15px 15px no-repeat}"
        "</style><body><p>Large <span id=badge>TAG</span></p><div id=icon></div></body>"));
    const DrawCommand *text = text_command(&page.layout, "TAG");
    const DrawCommand *fill = parity_fill(&page.layout, 0xaabbcc, 0);
    const DrawCommand *border = NULL;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *c = &page.layout.commands[i];
        if (c->type == DRAW_STROKE_RECT && c->color == 0x112233) border = c;
    }
    CHECK(text && fill && border);
    if (checks & 1u) {
        CHECK(fill->height == text->height + 3 && border->height == fill->height);
        CHECK(fill->y == text->y - 1 && border->y == fill->y);
        CHECK(fill->radius == border->radius);
        CHECK(parity_box(&page, "icon")->y == 40);
    }
    lxb_dom_node_t *icon = find_id(lxb_dom_interface_node(page.document.html), "icon");
    static unsigned char pixels[16] = {255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255};
    ImageResource mask = {.node=icon, .pixels=pixels, .width=2, .height=2,
        .is_mask=true, .pseudo=PSEUDO_BEFORE};
    ImageResources images = {.items=&mask, .count=1};
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget, &page.document,
        &page.sheet, NULL, &images, 480);
    CHECK(page.layout_ready);
    const DrawCommand *paint = NULL;
    for (size_t i = 0; i < page.layout.count; i++)
        if (page.layout.commands[i].type == DRAW_IMAGE
            && page.layout.commands[i].image == &mask) paint = &page.layout.commands[i];
    CHECK(paint && paint->width == 15 && paint->height == 40);
    if (checks & 2u) {
        CHECK(paint->image_fit == LAYOUT_IMAGE_FIT_SPRITE);
        CHECK(draw_command_image_sprite_width(paint) == 15
            && draw_command_image_sprite_height(paint) == 15);
        CHECK(draw_command_image_offset_y(paint) == 12);
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_review_12_23_layout_fixes(void)
{
    /* Subnormal meter/progress ranges clamp safely without NaN UB. */
    {
        ParityPage page;
        CHECK(parity_page_load(&page,
            "<!doctype html><style>body{margin:0}"
            "meter,progress{display:block;width:100px;height:16px}</style>"
            "<meter min='0' max='5e-324' value='0'></meter>"
            "<progress max='5e-324' value='0'></progress>"));
        for (size_t i = 0; i < page.layout.count; i++) {
            const DrawCommand *cmd = &page.layout.commands[i];
            CHECK(cmd->width >= 0 && cmd->width <= 480);
        }
        CHECK(parity_page_destroy(&page));
    }
    /* An ICB-anchored absolute box inside static overflow:hidden is not
       clipped by that static box, so document scroll height includes it. */
    {
        ParityPage page;
        CHECK(parity_page_load(&page,
            "<!doctype html><style>html,body{margin:0}"
            "#clip{overflow:hidden;height:40px;width:100px}"
            "#abs{position:absolute;top:250px;left:0;width:40px;height:60px;"
            "background:red}</style>"
            "<div id=clip><div id=abs></div></div>"));
        CHECK(page.layout.height >= 310);
        CHECK(parity_page_destroy(&page));
    }
    /* A zero-command sibling before overflow:hidden keeps its height in
       document overflow instead of being misclassified as clipped. */
    {
        ParityPage page;
        CHECK(parity_page_load(&page,
            "<!doctype html><style>html,body{margin:0}"
            "#spacer{height:260px}"
            "#clip{overflow:hidden;height:20px}"
            "#tall{height:500px;background:blue}</style>"
            "<div id=spacer></div><div id=clip><div id=tall></div></div>"));
        CHECK(page.layout.height >= 280 && page.layout.height < 500);
        CHECK(parity_page_destroy(&page));
    }
    /* Positioned inline pseudo-element preserves authored z-index after
       line baseline alignment. */
    {
        ParityPage page;
        CHECK(parity_page_load(&page,
            "<!doctype html><style>body{margin:0}"
            "#wrap{line-height:40px;font-size:16px}"
            "#s{position:relative}"
            "#s::after{content:'';position:absolute;left:0;top:0;"
            "width:10px;height:10px;z-index:7;background:#ff0000}</style>"
            "<div id=wrap><span id=s>x</span></div>"));
        bool found_pseudo = false;
        for (size_t i = 0; i < page.layout.count; i++) {
            const DrawCommand *cmd = &page.layout.commands[i];
            if (cmd->type == DRAW_FILL_RECT && cmd->color == 0xff0000u
                && cmd->width == 10 && cmd->height == 10) {
                CHECK(cmd->z_index == 7);
                found_pseudo = true;
            }
        }
        CHECK(found_pseudo);
        CHECK(parity_page_destroy(&page));
    }
    /* Single-line uniform inline paints background/gradient, then border,
       then outline in CSS painting order. */
    {
        ParityPage page;
        CHECK(parity_page_load(&page,
            "<!doctype html><style>body{margin:0}"
            "span{background:linear-gradient(#f00,#00f);"
            "border:2px solid #00ff00;outline:2px solid #ffff00}</style>"
            "<div><span>hello</span></div>"));
        int gradient_at = -1, border_at = -1, outline_at = -1;
        for (size_t i = 0; i < page.layout.count; i++) {
            const DrawCommand *cmd = &page.layout.commands[i];
            if (cmd->type == DRAW_FILL_RECT && draw_command_fill_gradient(cmd, NULL))
                gradient_at = (int) i;
            if (cmd->type == DRAW_STROKE_RECT && cmd->color == 0x00ff00u)
                border_at = (int) i;
            if (cmd->type == DRAW_STROKE_RECT && cmd->color == 0xffff00u)
                outline_at = (int) i;
        }
        CHECK(gradient_at >= 0 && border_at > gradient_at
              && outline_at > border_at);
        CHECK(parity_page_destroy(&page));
    }
    return 0;
}

static int test_generated_rounded_border_sides(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}#host{position:relative;height:60px}"
        "#host::before{content:'';position:absolute;left:8px;top:8px;"
        "width:20px;height:20px;border:solid #112233;"
        "border-width:1px 2px 3px 4px;border-radius:8px}"
        "</style><body><div id=host></div></body>"));
    DrawCommand *border = NULL;
    for (size_t i = 0; i < page.layout.count; i++) {
        DrawCommand *c = &page.layout.commands[i];
        if (c->type == DRAW_STROKE_RECT && c->color == 0x112233) border = c;
    }
    CHECK(border && border->image_fit == LAYOUT_STROKE_SIDES);
    CHECK(border->radius != 0 && border->width > 16 && border->height > 16);
    for (unsigned i = 0; i < 4; i++) CHECK(draw_command_stroke_side(border, i) == i + 1);
    TileCache cache = {0};
    uint16_t pixels[480u * 60u];
    CHECK(tile_cache_init(&cache, &page.budget, &page.layout, 8));
    CHECK(tile_cache_set_frame(&cache, pixels, 480u * 60u));
    CHECK(tile_cache_render_frame(&cache, 0, 480, 60, NULL));
    CHECK(pixels[border->y * 480 + border->x] != test_rgb565(0x112233));
    CHECK(pixels[border->y * 480 + border->x + border->width / 2] == test_rgb565(0x112233));
    CHECK(pixels[(border->y + border->height / 2) * 480 + border->x] == test_rgb565(0x112233));
    CHECK(pixels[(border->y + border->height / 2) * 480 + border->x + border->width / 2] != test_rgb565(0x112233));
    tile_cache_destroy(&cache);
    size_t index = (size_t) (border - page.layout.commands);
    layout_scale_range(&page.layout, index, page.layout.link_count,
        page.layout.control_count, page.layout.node_box_count, 0, 0, 32768, NULL);
    for (unsigned i = 0; i < 4; i++) CHECK(draw_command_stroke_side(border, i) == (i + 1) * 2);
    layout_rotate_range_quadrants(&page.layout, index, page.layout.link_count,
        page.layout.control_count, page.layout.node_box_count, 0, 0, 1, NULL);
    const unsigned rotated[4] = {8, 2, 4, 6};
    for (unsigned i = 0; i < 4; i++) CHECK(draw_command_stroke_side(border, i) == rotated[i]);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static ComputedStyle parity_style(ParityPage *page, const char *id,
                                  const ComputedStyle *parent)
{
    lxb_dom_node_t *node = find_id(
        lxb_dom_interface_node(page->document.html), id);
    return node == NULL ? (ComputedStyle) {0}
        : style_for_node(&page->sheet, node, parent);
}

/* HTML 15.5: a control starts its text over; `inherit` still asks for the
   page's. */
static int test_control_text_defaults(void)
{
    static const char html[] =
        "<!doctype html><style>#page{color:#fff;letter-spacing:5px;"
        "word-spacing:7px;font:italic 700 20px serif;text-align:right;"
        "text-transform:uppercase;text-indent:9px;text-shadow:1px 1px red}"
        "#own{color:inherit;letter-spacing:inherit;font-weight:inherit;"
        "text-align:inherit;word-spacing:unset;font-style:inherit;"
        "text-transform:inherit;text-indent:inherit}"
        "#mixed{font:inherit;font-weight:500;font-size:11px}"
        "#page p{letter-spacing:1px;text-align:left;font-weight:400}"
        "#page p.back{letter-spacing:inherit;text-align:inherit;"
        "font-weight:inherit}</style><div id=page><input id=input>"
        "<select id=select><option>x</select><textarea id=area></textarea>"
        "<button id=button>x</button><input id=own>"
        "<button id=mixed>x</button><p id=para class=back>x</p></div>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const ComputedStyle parent = parity_style(&page, "page", NULL);
    CHECK(parent.color == 0xffffff && parent.font_italic
          && computed_style_paint_stack_id(&parent) != 0);
    static const char *const ids[] = {"input", "select", "area", "button"};
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        const ComputedStyle style = parity_style(&page, ids[i], &parent);
        CHECK(style.color == 0x000000 && style.letter_spacing_fixed == 0
              && style.word_spacing == 0 && !style.font_italic
              && style.font_weight == 400 && !style.font_bold
              && style.text_indent == 0
              && style.text_transform == TEXT_TRANSFORM_NONE
              && computed_style_paint_stack_id(&style) == 0);
        CHECK(style.font_family == (i == 2 ? FONT_MONOSPACE
                                           : FONT_METRIC_SANS));
        CHECK(style.text_align == (i == 3 ? TEXT_ALIGN_CENTER
                                          : TEXT_ALIGN_START));
    }
    const ComputedStyle own = parity_style(&page, "own", &parent);
    CHECK(own.color == 0xffffff && own.font_weight == 700
          && own.letter_spacing_fixed == parent.letter_spacing_fixed
          && own.text_align == parent.text_align
          && own.word_spacing == parent.word_spacing && own.font_italic
          && own.text_transform == TEXT_TRANSFORM_UPPERCASE
          && own.text_indent == parent.text_indent);
    /* What follows `font: inherit` in the same block still counts. */
    const ComputedStyle mixed = parity_style(&page, "mixed", &parent);
    CHECK(mixed.font_family == parent.font_family && mixed.font_italic
          && mixed.font_weight == 500 && mixed.font_size == 11);
    /* `inherit` also takes back what a weaker rule set. */
    const ComputedStyle para = parity_style(&page, "para", &parent);
    CHECK(para.letter_spacing_fixed == parent.letter_spacing_fixed
          && para.text_align == parent.text_align
          && para.font_weight == 700);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_flex_reset_keywords(void)
{
    static const char *const keywords[] = {
        "initial", "unset", "revert", "revert-layer"
    };
    for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); i++) {
        char html[1024];
        const char *k = keywords[i];
        int length = snprintf(html, sizeof(html),
            "<!doctype html><style>#a{order:9;flex-grow:3;flex-shrink:4;"
            "flex-basis:50%%;align-self:center}#b{flex:3 4 50%%}"
            "#c{align-items:center;justify-content:center;flex-wrap:wrap;"
            "align-content:center}#a{order:%s;flex-grow:%s;flex-shrink:%s;"
            "flex-basis:%s;align-self:%s}#b{flex:%s}#c{align-items:%s;"
            "justify-content:%s;flex-wrap:%s;align-content:%s}</style>"
            "<i id=a></i><i id=b></i><i id=c></i>",
            k, k, k, k, k, k, k, k, k, k);
        CHECK(length > 0 && (size_t) length < sizeof(html));
        ParityPage page;
        CHECK(parity_page_load(&page, html));
        const ComputedStyle a = parity_style(&page, "a", NULL);
        const ComputedStyle b = parity_style(&page, "b", NULL);
        const ComputedStyle c = parity_style(&page, "c", NULL);
        CHECK(a.order == 0 && a.flex_grow == 0 && a.flex_shrink == 512
              && !a.has_flex_basis && a.align_self == ALIGN_SELF_AUTO);
        CHECK(b.flex_grow == 0 && b.flex_shrink == 512 && !b.has_flex_basis);
        CHECK(c.align_items == ALIGN_STRETCH
              && c.justify_content == JUSTIFY_START && !c.flex_wrap
              && c.align_content == JUSTIFY_STRETCH);
        CHECK(parity_page_destroy(&page));
    }
    return 0;
}

/* CSS Variables 1, 3.1: a property that refers to nothing is itself
   nothing, on the element and where it is inherited. */
static int test_invalid_variable_chain(void)
{
    static const char html[] =
        "<!doctype html><style>#a{--x:var(--none);--y:var(--x);"
        "--z:var(--none,#00ff00)}#a,#b{color:var(--x,#112233);"
        "background-color:var(--y,#445566);border-top-color:var(--z,#777777);"
        "border-top-style:solid}</style><div id=a><div id=b>x</div></div>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const ComputedStyle a = parity_style(&page, "a", NULL);
    const ComputedStyle b = parity_style(&page, "b", &a);
    CHECK(a.color == 0x112233 && a.background == 0x445566);
    CHECK(b.color == 0x112233 && b.background == 0x445566);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_font_size_rejects_other_values(void)
{
    static const char html[] =
        "<!doctype html><style>#p{font-size:22px;--font:400 1rem/1.4 Arial}"
        "#a{font-size:var(--font)}#b{font-size:30px;font-size:400 1rem}"
        "#c{font-size:30px;font-size:huge}#d{font-size:10vw}"
        "#e{font-size:1.5em}</style><div id=p><i id=a></i><i id=b></i>"
        "<i id=c></i><i id=d></i><i id=e></i></div>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const ComputedStyle parent = parity_style(&page, "p", NULL);
    CHECK(parity_style(&page, "a", &parent).font_size == 22);
    CHECK(parity_style(&page, "b", &parent).font_size == 30);
    CHECK(parity_style(&page, "c", &parent).font_size == 30);
    CHECK(parity_style(&page, "d", &parent).font_size == 48);
    CHECK(parity_style(&page, "e", &parent).font_size == 33);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* The scroll area of a column inside a limited column gives way, so the
   buttons under it stay inside the box. */
static int test_nested_column_scroller_shrinks(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}div{display:flex;"
        "flex-direction:column}#outer{max-height:200px}"
        "#middle{overflow:auto}#scroll{overflow-y:auto}"
        "#long{height:600px;flex-shrink:0}#head,#foot{height:40px;"
        "flex-shrink:0}</style><div id=outer><div id=middle>"
        "<div id=head></div><div id=scroll><div id=long></div></div>"
        "<div id=foot></div></div></div>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *middle = parity_box(&page, "middle");
    const LayoutNodeBox *scroll = parity_box(&page, "scroll");
    const LayoutNodeBox *foot = parity_box(&page, "foot");
    CHECK(middle != NULL && scroll != NULL && foot != NULL);
    CHECK(middle->height == 200 && middle->content_height == 200);
    CHECK(scroll->y == 40 && scroll->height == 120
          && scroll->content_height == 600);
    CHECK(foot->y == 160 && foot->height == 40);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* CSS Sizing 3, 5.2.2: a percentage width lets any replaced element shrink
   with its container; an automatic one does not. */
static int test_percentage_svg_shrinks_in_flex_row(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}div{display:flex;width:50px}"
        "#fluid{width:100%;height:100%}</style>"
        "<div><i id=a><svg id=fluid width=300 height=300></svg></i></div>"
        "<div><i id=b><svg id=fixed width=80 height=80></svg></i></div>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *a = parity_box(&page, "a");
    const LayoutNodeBox *b = parity_box(&page, "b");
    CHECK(a != NULL && a->width == 50);
    CHECK(b != NULL && b->width == 80);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Aligning a line moves its text, not a box that its own left or right put
   in the containing block. */
static int test_line_alignment_keeps_positioned_boxes(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;font:16px/20px sans-serif}"
        "div{position:relative;width:200px;height:20px;text-align:center}"
        "b{position:absolute;top:0;width:10px;height:10px;background:#c00}"
        "#left,#nested{left:12px}#right{right:0}#end{text-align:right}"
        "span{background:#fd8;border:1px solid #333}"
        "#pseudo i::before{content:'';position:absolute;left:4px;top:0;"
        "width:7px;height:7px;background:#0c0}</style>"
        "<div>Text<b id=left></b></div>"
        "<div id=end>Text<b id=right></b></div>"
        "<div><span>Te<b id=nested><a href=/x>x</a></b>xt</span></div>"
        "<div id=pseudo><i>Text</i></div>";
    ParityPage page;
    CHECK(parity_page_load(&page, html));
    const LayoutNodeBox *left = parity_box(&page, "left");
    const LayoutNodeBox *right = parity_box(&page, "right");
    const LayoutNodeBox *nested = parity_box(&page, "nested");
    CHECK(left != NULL && left->x == 12);
    CHECK(right != NULL && right->x == 190);
    CHECK(nested != NULL && nested->x == 12);
    CHECK(page.layout.link_count == 1 && page.layout.links[0].x == 12);
    bool painted_nested = false, painted_pseudo = false;
    int text_x = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->type == DRAW_FILL_RECT && command->color == 0xcc0000
            && command->y == nested->y) painted_nested = command->x == 12;
        if (command->type == DRAW_FILL_RECT && command->color == 0x00cc00)
            painted_pseudo = command->x == 4;
        if (command->type == DRAW_TEXT && command->y < 20)
            text_x = command->x;
    }
    CHECK(painted_nested && painted_pseudo);
    /* The text itself is still centred. */
    CHECK(text_x > 60 && text_x < 100);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_background_position_word_order(void)
{
    static const struct { const char *text; int x, y; } cases[] = {
        {"center right", 100, 50}, {"center left", 0, 50},
        {"right center", 100, 50}, {"center top", 50, 0},
        {"center bottom", 50, 100}, {"top right", 100, 0},
    };
    ParityPage page;
    CHECK(parity_page_load(&page, "<!doctype html><p>x</p>"));
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        ComputedStyle style = {0};
        CHECK(style_parse_layer_list(
                  &page.sheet, cases[i].text, strlen(cases[i].text), &style,
                  true, STYLE_LAYER_POSITION)
              && style.background_position_x == cases[i].x
              && style.background_position_y == cases[i].y);
    }
    CHECK(parity_page_destroy(&page));
    return 0;
}

typedef struct {
    const char *id;
    int x, y, width, height;
} ParityRect;

/* Whether every named box lies where it is expected; reports the others. */
static bool parity_rects_match(ParityPage *page, const ParityRect *expected,
                               size_t count)
{
    bool match = true;
    for (size_t i = 0; i < count; i++) {
        const ParityRect *want = &expected[i];
        const LayoutNodeBox *box = parity_box(page, want->id);
        if (box != NULL && box->x == want->x && box->y == want->y
            && box->width == want->width && box->height == want->height)
            continue;
        match = false;
        fprintf(stderr, "box %s: want %d,%d %dx%d, got %d,%d %dx%d\n",
                want->id, want->x, want->y, want->width, want->height,
                box == NULL ? -1 : box->x, box == NULL ? -1 : box->y,
                box == NULL ? -1 : box->width, box == NULL ? -1 : box->height);
    }
    return match;
}

/* Heights known only after a box is laid out, from its container's stretch,
   its ratio, its shrinking or its content, reach the boxes sized by them. */
static int test_definite_heights_reach_nested_boxes(void)
{
    static const ParityRect expected[] = {
        {"scroller", 0, 0, 300, 20},
        {"arrow", 420, 20, 60, 40},
        {"ratio", 0, 60, 80, 40},
        {"cover", 0, 60, 80, 40},
        {"level1", 40, 100, 20, 40},
        {"level2", 60, 100, 20, 40},
        {"least", 80, 100, 20, 40},
        {"shrunk", 0, 140, 100, 70},
        {"inside", 0, 140, 100, 70}
    };
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html>"
        "<style>*{margin:0;"
        "padding:0}body{font:14px/16px Arial}.r{position:relative}"
        ".f{display:flex}.c{display:flex;flex-direction:column;width:100px;"
        "height:100px}i,b{display:block;height:10px;"
        "width:20px}.t{height:40px;width:40px}</style>"
        "<div id=scroller style='overflow-x:auto;width:300px'><b></b>"
        "<div class=r><b></b><i style='position:absolute;bottom:0'></i>"
        "</div></div><div class='f r'>"
        "<div style='display:flex;height:40px;overflow-x:scroll;"
        "overflow-y:hidden'><nav>"
        "<button id=arrow style='position:absolute;right:0;top:0;bottom:0;"
        "width:60px;border:0'></button><i style='width:900px'></i></nav>"
        "</div></div><div style='width:80px;aspect-ratio:2'>"
        "<div id=ratio style='height:100%;position:relative'>"
        "<i id=cover style='position:absolute;width:100%;height:100%'></i>"
        "</div></div><div class=f><div class=t></div><div>"
        "<div id=level1 style='height:100%'><b></b></div></div>"
        "<div class=f><div><div id=level2 style='height:100%'><b></b></div>"
        "</div></div><div><div id=least style='min-height:100%'><b></b>"
        "</div></div></div><div class=c><div id=shrunk style='height:100%'>"
        "<div id=inside style='height:100%'></div></div>"
        "<div style='height:30px;flex:none'></div></div>"));
    CHECK(parity_rects_match(&page, expected,
                             sizeof(expected) / sizeof(expected[0])));
    /* The provisional place of the bottom inset is not scrolled to. */
    CHECK(parity_box(&page, "scroller")->content_height == 20);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Margins pass through boxes with nothing in them, and stop at a clearfix
   that clears a float and at a box that contains its own. */
static int test_margins_collapse_through_empty_blocks(void)
{
    static const ParityRect expected[] = {
        {"late", 0, 13, 480, 10},
        {"tails", 0, 23, 480, 10},
        {"aftertails", 0, 42, 480, 10},
        {"clearfix", 0, 52, 480, 32},
        {"afterfix", 0, 74, 480, 10},
        {"bfc", 0, 90, 480, 16},
        {"afterbfc", 0, 96, 480, 10},
        {"afterzero", 0, 112, 480, 10}
    };
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html>"
        "<style>*{margin:0;"
        "padding:0}body{font:14px/16px Arial}b{display:block;"
        "height:10px}.cf:after{content:'';display:table;clear:both}</style>"
        "<div id=empty><div><div style='margin-bottom:13px'></div></div>"
        "<div></div><b id=late></b></div><div id=tails><b></b>"
        "<p style='margin:4px 0'></p><p style='margin:9px 0'></p></div>"
        "<b id=aftertails></b><div id=clearfix><div>"
        "<div style='margin-bottom:12px'><div class=cf>"
        "<b style='float:left;width:50px'></b></div></div></div>"
        "<b id=afterfix></b></div><div id=bfc>"
        "<div style='overflow:hidden;margin:6px 0'></div><b id=afterbfc>"
        "</b></div><div id=zero><div style='margin:6px 0;height:0'></div>"
        "<b id=afterzero></b></div>"));
    CHECK(parity_rects_match(&page, expected,
                             sizeof(expected) / sizeof(expected[0])));
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* align-content and buttons place short content, auto margins a column's
   items, the align attribute blocks; a ratio and a height give a width. */
static int test_blocks_align_in_free_space(void)
{
    static const ParityRect expected[] = {
        {"middle", 0, 15, 20, 10},
        {"low", 0, 70, 20, 10},
        {"pressed", 0, 95, 20, 10},
        {"pressed2", 40, 95, 20, 10},
        {"corner", 40, 80, 0, 0},
        {"pinned", 220, 135, 40, 10},
        {"pushed", 180, 160, 20, 10},
        {"kept", 0, 170, 20, 10},
        {"centered", 230, 180, 20, 10},
        {"table", 190, 190, 100, 0},
        {"right", 460, 190, 20, 10},
        {"reset", 0, 200, 20, 10},
        {"own", 0, 210, 100, 0},
        {"floated", 380, 210, 100, 0},
        {"wide", 0, 210, 40, 20},
        {"atomic", 40, 230, 40, 20},
        {"float", 0, 230, 40, 20},
        {"cell", 0, 250, 40, 20}
    };
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html>"
        "<style>*{margin:0;padding:0;"
        "box-sizing:border-box}body{font:14px/16px Arial}b{display:block;"
        "height:10px;width:20px}.f{display:flex;"
        "height:40px}.f>*{width:40px}.a{aspect-ratio:2;height:20px}</style>"
        "<div style='height:40px;align-content:center'><b id=middle></b>"
        "</div><div style='min-height:40px;align-content:end'><b id=low>"
        "</b></div><div class=f><button style='border:0'><b id=pressed></b>"
        "</button><button style='border:0;position:relative'>"
        "<b id=pressed2></b>"
        "<i id=corner style='position:absolute;left:0;top:0'></i></button>"
        "</div>"
        "<div class=f style='justify-content:center;align-items:center'>"
        "<b id=pinned style='position:fixed'></b></div>"
        "<div style='display:flex;flex-direction:column;width:200px'>"
        "<div id=pushed style='margin-left:auto'><b></b></div>"
        "<div id=kept style='margin-right:auto'><b></b></div></div><center>"
        "<b id=centered></b><table id=table cellspacing=0 width=100><tr>"
        "<td></table></center><div align=right><b id=right></b>"
        "<div style='text-align:left'><b id=reset></b></div></div>"
        "<table align=center cellspacing=0 width=100 id=own><tr><td>"
        "</table><table align=right cellspacing=0 width=100 id=floated><tr>"
        "<td></table><div class=a id=wide style='display:flex'></div>"
        "<span class=a id=atomic style='display:inline-block;"
        "vertical-align:top'></span>"
        "<div class=a id=float style='float:left'></div>"
        "<div style='display:grid;grid-template-columns:100px;clear:both'>"
        "<div class=a id=cell></div></div>"));
    CHECK(parity_rects_match(&page, expected,
                             sizeof(expected) / sizeof(expected[0])));
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A stretched item without content keeps the background and border it is
   given only by its container. */
static int test_empty_stretched_item_paints(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}.f{display:flex}"
        "b{height:26px;width:20px}i{flex:1}</style><div class=f><b></b>"
        "<i style='background:#010203'></i>"
        "<i style='border-left:4px solid #040506'></i></div>"));
    int background = 0, border = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        if (command->height != 26 || command->y != 0) continue;
        if (command->color == 0x010203) background = command->width;
        if (command->color == 0x040506) border = command->width;
    }
    CHECK(background == 228 && border == 4);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* A shorthand layer with a calc() position and size, and one clipped to its
   padding box. */
static int test_background_layer_geometry(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}div{width:100px;height:50px}"
        "#a{background:linear-gradient(#f00,#00f) calc(100% - 4px) "
        "calc(50% + 5px)/calc(20% + 10px) 10px no-repeat}"
        "#b{border:10px solid transparent;"
        "background:linear-gradient(#0f0,#0ff) padding-box}</style>"
        "<div id=a></div><div id=b></div>"));
    bool placed = false, clipped = false;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *command = &page.layout.commands[i];
        placed |= command->x == 66 && command->y == 25
            && command->width == 30 && command->height == 10;
        clipped |= command->x == 10 && command->y == 60
            && command->width == 100 && command->height == 50;
    }
    CHECK(placed && clipped);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Views an app hides stay hidden, whether or not they hold the heading. */
static int test_hidden_main_views_stay_hidden(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>.v{display:none}</style><main>"
        "<section>shown</section><section id=view class=v><h1>View</h1>"
        "hidden</section></main>"));
    CHECK(parity_box(&page, "view") == NULL
          && text_command(&page.layout, "View") == NULL);
    stylesheet_enable_static_custom_element_fallback(&page.sheet);
    layout_destroy(&page.layout);
    page.layout_ready = layout_build(&page.layout, &page.budget,
        &page.document, &page.sheet, NULL, NULL, 480);
    CHECK(page.layout_ready && text_command(&page.layout, "View") != NULL);
    CHECK(parity_page_destroy(&page));
    return 0;
}

static int test_review_12_24_standards_layout_fixes(void)
{
    /* table-layout: fixed with an empty first <tr> must keep table tracks. */
    {
        ParityPage page;
        CHECK(parity_page_load(&page,
            "<!doctype html><style>body{margin:0}"
            "table{table-layout:fixed;width:200px;border-collapse:collapse}"
            "</style><table><tr></tr><tr><td id=a>A</td><td id=b>B</td></tr></table>"));
        const LayoutNodeBox *a = parity_box(&page, "a");
        const LayoutNodeBox *b = parity_box(&page, "b");
        CHECK(a && b && a->width >= 95 && b->width >= 95 && b->x >= a->x + a->width);
        CHECK(parity_page_destroy(&page));
    }
    /* Sticky <thead> with percentage top resolves against viewport height,
       not raw hundredths-of-percent (1000). */
    {
        ParityPage page;
        CHECK(parity_page_load(&page,
            "<!doctype html><style>body{margin:0}"
            "thead{position:sticky;top:10%}"
            "</style><table><thead><tr><td>H</td></tr></thead>"
            "<tbody><tr><td style='height:500px'>B</td></tr></tbody></table>"));
        CHECK(page.layout.sticky_count >= 1u);
        CHECK(page.layout.sticky_ranges[0].top >= 20
              && page.layout.sticky_ranges[0].top <= 40);
        CHECK(parity_page_destroy(&page));
    }
    /* Unbound root body { position: sticky } must not leak raw margins as
       sticky travel bounds. */
    {
        ParityPage page;
        CHECK(parity_page_load(&page,
            "<!doctype html><style>body{position:sticky;top:0;margin:12px}</style>"
            "<p>Root</p>"));
        CHECK(page.layout.sticky_count == 0u);
        CHECK(parity_page_destroy(&page));
    }
    /* auto-fit grid with many explicit tracks + negative explicit line must
       not trigger shift >= 32 UB. */
    {
        ParityPage page;
        CHECK(parity_page_load(&page,
            "<!doctype html><style>body{margin:0}"
            "#g{display:grid;width:480px;grid-template-columns:"
            "10px 10px 10px 10px 10px 10px 10px 10px "
            "10px 10px 10px 10px 10px 10px 10px 10px "
            "repeat(auto-fit, 10px)}"
            "#i{grid-column:-35;height:10px}</style>"
            "<div id=g><div id=i></div></div>"));
        CHECK(parity_box(&page, "i") != NULL);
        CHECK(parity_page_destroy(&page));
    }
    return 0;
}

static int test_block_layout_parity(void)
{
    puts("test: definite heights reach nested boxes");
    CHECK(test_definite_heights_reach_nested_boxes() == 0);
    puts("test: margins collapse through empty blocks");
    CHECK(test_margins_collapse_through_empty_blocks() == 0);
    puts("test: blocks align in the space around them");
    CHECK(test_blocks_align_in_free_space() == 0);
    puts("test: an empty stretched item paints");
    CHECK(test_empty_stretched_item_paints() == 0);
    puts("test: hidden views of main stay hidden");
    CHECK(test_hidden_main_views_stay_hidden() == 0);
    return 0;
}

static int test_site_parity(void)
{
    {
        /* Empty flex items have zero automatic main size. They still count
           for gaps; an intrinsic outer row must not give them a synthetic
           text-width floor that shrinks and wraps the neighbouring label. */
        ParityPage page;
        CHECK(parity_page_load(&page,
            "<!doctype html><style>body{margin:0;font:20px serif}"
            ".outer{display:flex}.row{display:flex}.label{margin-right:8px}"
            "#gap{gap:5px}#edges{padding:0 3px;border:1px solid}"
            "#zero{width:0}#hidden{display:none}"
            "</style><body>"
            "<div class=outer><div><div class=row id=plain>"
            "<span id=empty></span><a class=label id=label>"
            "<span>Small label words</span></a></div></div></div>"
            "<div class=outer><div><div class=row id=gap>"
            "<span id=gapempty></span><a class=label id=gaplabel>"
            "Small label words</a><span id=hidden>hidden label</span>"
            "</div></div></div>"
            "<div class=row id=fixed><span id=zero></span>"
            "<span id=edges></span><span id=tail>Tail</span></div></body>"));
        const LayoutNodeBox *empty = parity_box(&page, "empty");
        const LayoutNodeBox *plain = parity_box(&page, "plain");
        const LayoutNodeBox *label = parity_box(&page, "label");
        const LayoutNodeBox *gapempty = parity_box(&page, "gapempty");
        const LayoutNodeBox *gap = parity_box(&page, "gap");
        const LayoutNodeBox *gaplabel = parity_box(&page, "gaplabel");
        const LayoutNodeBox *zero = parity_box(&page, "zero");
        const LayoutNodeBox *edges = parity_box(&page, "edges");
        const LayoutNodeBox *tail = parity_box(&page, "tail");
        bool ok = empty && plain && label && gapempty && gap && gaplabel
            && zero && edges && tail && empty->width == 0
            && label->x == plain->x && gapempty->width == 0
            && gaplabel->x == gap->x + 5 && gap->width == plain->width + 5
            && zero->width == 0 && edges->width == 8
            && tail->x == edges->x + edges->width
            && plain->height == gap->height && plain->height < 30;
        if (!ok) fprintf(stderr,
            "empty flex: empty=%d label-x=%d plain=%d/%d gapempty=%d "
            "gaplabel-x=%d gap=%d/%d zero=%d edges=%d tail-x=%d\n",
            empty ? empty->width : -1, label ? label->x : -1,
            plain ? plain->width : -1, plain ? plain->height : -1,
            gapempty ? gapempty->width : -1, gaplabel ? gaplabel->x : -1,
            gap ? gap->width : -1, gap ? gap->height : -1,
            zero ? zero->width : -1, edges ? edges->width : -1,
            tail ? tail->x : -1);
        CHECK(ok);
        CHECK(parity_page_destroy(&page));
    }
    CHECK(test_parity_inherited_box_sizing() == 0);
    {
        /* Large functional lists retain their actual text, not a fixed-size
           rewrite buffer. Keep both alternatives and ancestor matching. */
        static const char selector[] =
            ".visual-theme .component:is(.feature-lead-package,"
            ".feature-lead-headlines,.feature-lead-images,.feature-vertical-strip,"
            ".feature-grid-two,.feature-grid-three,.feature-grid-four,"
            ".feature-hero-card,.feature-shelf-carousel,.feature-spotlight,"
            ".feature-side-by-side,.feature-streaming-showcase) "
            ".media-wrapper .label:is(.label-subscriber,.label-exclusive,"
            ".label-opinion,.label-analysis,.label-investigates,.label-review,"
            ".label-trending,.label-custom,.label-poll,.label-projection,"
            ".label-streaming,.label-fact-check,.label-quiz)";
        CHECK(sizeof(selector) > 256 && sizeof(selector) < 1024);
        char html[2048];
        int length = snprintf(html, sizeof(html),
            "<!doctype html><style>body{margin:0}.label{width:10px;height:20px}"
            "%s{width:70px;--badge-ink:#ff0000;background:var(--badge-ink)}"
            ".visual-theme .label{width:30px}"
            "</style><body class=visual-theme>"
            "<div class='component feature-spotlight'><div class=media-wrapper>"
            "<div id=matched class='label label-analysis'></div>"
            "<div id=other class='label label-unknown'></div></div></div>"
            "<div class='component feature-unknown'><div class=media-wrapper>"
            "<div id=outside class='label label-analysis'></div></div></div>"
            "</body>", selector);
        CHECK(length > 0 && (size_t) length < sizeof(html));
        ParityPage page;
        CHECK(parity_page_load(&page, html));
        if (parity_box(&page, "matched")->width != 70) {
            lxb_dom_node_t *node = find_id(
                lxb_dom_interface_node(page.document.html), "matched");
            fprintf(stderr, "long selector: length=%zu rules=%zu custom=%zu "
                    "drops=%llu/%llu width=%d matches=%d\n",
                    sizeof(selector) - 1u, page.sheet.count,
                    page.sheet.custom_rule_count,
                    (unsigned long long) page.sheet.diagnostic_selector_drops,
                    (unsigned long long) page.sheet.diagnostic_custom_property_drops,
                    parity_box(&page, "matched")->width,
                    style_selector_matches(node, selector,
                                           sizeof(selector) - 1u));
            for (size_t i = 0; i < page.sheet.count; i++) {
                const StyleRule *r = &page.sheet.rules[i];
                fprintf(stderr, "rule %zu length=%u specificity=%u match=%d key=%u+%u\n",
                        i, r->selector_length, r->specificity,
                        stylesheet_rule_index_matches(&page.sheet, i, node),
                        r->fast_key_offset, r->fast_key_length);
            }
        }
        CHECK(parity_box(&page, "matched")->width == 70);
        CHECK(parity_box(&page, "other")->width == 30);
        CHECK(parity_box(&page, "outside")->width == 30);
        CHECK(parity_fill(&page.layout, 0xff0000u, 0) != NULL);
        CHECK(parity_page_destroy(&page));
    }
    {
        ParityPage page;
        CHECK(parity_page_load(&page,
            "<!doctype html><style>body{margin:0}"
            ".primary-stack-items{padding:0 16px;--gutter:16px}"
            ".content-item{width:100%;height:20px;position:relative}"
            ".reader-layout-with-sidebar :is(.primary-content-zone,.primary-product-zone):first-child "
            ":is(.primary-zone-items,.primary-product-items,.primary-stack-items)"
            ">.content-container:first-child.featured-story .content-item:first-child{"
            "left:calc(-1*var(--gutter));"
            "min-width:calc(100% + (2*var(--gutter)));"
            "max-width:calc(100% + (2*var(--gutter)))}"
            "</style><body class=reader-layout-with-sidebar><div class=primary-product-zone>"
            "<div><div class=primary-stack-items><div class='content-container featured-story'>"
            "<div id=bleed class=content-item></div><div id=ordinary class=content-item></div>"
            "</div></div></div></div></body>"));
        const LayoutNodeBox *bleed = parity_box(&page, "bleed");
        const LayoutNodeBox *ordinary = parity_box(&page, "ordinary");
        CHECK(bleed && ordinary && bleed->x == 0 && bleed->width == 480);
        CHECK(ordinary->x == 16 && ordinary->width == 448);
        CHECK(parity_page_destroy(&page));
    }
    {
        ParityPage page;
        CHECK(parity_page_load(&page,
            "<!doctype html><style>body{margin:0}"
            "#row{display:flex;height:40px}"
            "#inner{display:flex;align-items:center;height:100%}"
            "#icon{display:block;width:46px;height:22px}"
            "</style><body><div id=row><span id=inner><svg id=icon "
            "viewBox='0 0 46 22'></svg></span></div></body>"));
        const LayoutNodeBox *inner = parity_box(&page, "inner");
        const LayoutNodeBox *icon = parity_box(&page, "icon");
        CHECK(inner && icon && inner->height == 40 && icon->y == 9);
        CHECK(parity_page_destroy(&page));
        CHECK(parity_page_load(&page,
            "<!doctype html><style>body{margin:0}"
            "#brand{display:flex;height:40px}"
            "a{padding:4px;border:1px solid;margin:2px 0}"
            "#inner{display:flex;align-items:center;height:100%}"
            "#icon{display:block;width:46px;height:22px}"
            "</style><body><div id=brand><a id=link href='#'>"
            "<span id=inner><svg id=icon viewBox='0 0 46 22'></svg>"
            "</span></a></div></body>"));
        inner = parity_box(&page, "inner");
        icon = parity_box(&page, "icon");
        CHECK(inner && icon && inner->height == 26 && icon->y == 9);
        CHECK(parity_box(&page, "link")->height == 36);
        CHECK(parity_page_destroy(&page));
        CHECK(parity_page_load(&page,
            "<!doctype html><style>body{margin:0}"
            "#brand{display:flex;align-items:center;height:40px}"
            "#inner{display:flex;align-items:center;height:100%}"
            "#icon{display:block;width:46px;height:22px}"
            "</style><body><div id=brand><a id=link href='#'>"
            "<span id=inner><svg id=icon viewBox='0 0 46 22'></svg>"
            "</span></a></div></body>"));
        inner = parity_box(&page, "inner");
        icon = parity_box(&page, "icon");
        CHECK(inner && icon && inner->height == 22 && icon->y == 9);
        CHECK(parity_page_destroy(&page));
        CHECK(parity_page_load(&page,
            "<!doctype html><style>body{margin:0}"
            "#row{display:flex;align-items:center;height:40px}"
            "#brand{display:flex;height:40px}"
            "#inner{display:flex;align-items:center;height:100%}"
            "#icon{display:block;width:46px;height:22px}"
            "</style><body><div id=row><div id=brand><a id=link href='#'>"
            "<span id=inner><svg id=icon viewBox='0 0 46 22'></svg>"
            "</span></a></div></div></body>"));
        inner = parity_box(&page, "inner");
        icon = parity_box(&page, "icon");
        CHECK(inner && icon && inner->height == 40 && icon->y == 9);
        CHECK(parity_page_destroy(&page));
    }
    puts("test: positioned pseudos use their containing block");
    CHECK(test_parity_positioned_pseudo_containing_block() == 0);
    puts("test: text-wrap nowrap, media not, hidden pseudos");
    CHECK(test_parity_text_wrap_media_not() == 0);
    CHECK(test_balanced_text_ignores_collapsible_indentation() == 0);
    puts("test: named grid lines, long templates, spanning alignment");
    CHECK(test_parity_named_grid_lines() == 0);
    puts("test: flex/grid percentage bases, unset caps, shadow strips");
    CHECK(test_parity_percentages_and_strips() == 0);
    puts("test: row flex containers lay out generated items");
    CHECK(test_parity_generated_flex_items() == 0);
    CHECK(test_generated_text_flex_order() == 0);
    CHECK(test_block_text_control_auto_height() == 0);
    CHECK(test_generated_flex_percentage_edges_and_wrap() == 0);
    CHECK(test_empty_inline_positioned_border_pseudo() == 0);
    CHECK(test_inline_replaced_percentage_height() == 0);
    CHECK(test_parity_generated_inline_spacing() == 0);
    CHECK(test_generated_atomic_nowrap() == 0);
    CHECK(test_generated_icon_intrinsic_space() == 0);
    CHECK(test_adjacent_nowrap_inline_boundaries() == 0);
    CHECK(test_clamp_requires_vertical_box() == 0);
    CHECK(test_negative_margin_reaches_enclosing_floats() == 0);
    CHECK(test_system_font_family_identity() == 0);
    CHECK(test_variable_gradient_token_boundaries() == 0);
    CHECK(test_compact_background_geometry() == 0);
    CHECK(test_percentage_image_auto_height() == 0);
    CHECK(test_floating_generated_list_marker() == 0);
    CHECK(test_list_marker_shares_the_first_block_line() == 0);
    CHECK(test_intrinsic_float_rows() == 0);
    CHECK(test_border_color_triangles() == 0);
    CHECK(test_positioned_percentage_height_after_flow() == 0);
    CHECK(test_page_font_normal_leading() == 0);
    CHECK(test_generated_inline_padding() == 0);
    CHECK(test_fractional_tracking() == 0);
    CHECK(test_nested_flex_baseline() == 0);
    CHECK(test_flex_row_baseline_line_height() == 0);
    CHECK(test_column_flex_positioned_item_baseline() == 0);
    CHECK(test_flex_row_out_of_flow_baseline() == 0);
    CHECK(test_flex_generated_positioned_item_baseline() == 0);
    CHECK(test_flex_out_of_flow_generated_baseline() == 0);
    CHECK(test_flex_row_many_out_of_flow_baseline() == 0);
    CHECK(test_css_replacement_image() == 0);
    CHECK(test_button_content_centering() == 0);
    CHECK(test_nested_toolbar_intrinsics() == 0);
    CHECK(test_legacy_grid_gaps() == 0);
    CHECK(test_nested_button_duration() == 0);
    CHECK(test_grid_track_lists() == 0);
    CHECK(test_grid_rows_after_content() == 0);
    CHECK(test_ratio_and_empty_boxes() == 0);
    CHECK(test_scrolled_end_margins() == 0);
    CHECK(test_size_containment() == 0);
    CHECK(test_sizing_words() == 0);
    CHECK(test_columns_and_far_places() == 0);
    CHECK(test_tables_like_chromium() == 0);
    CHECK(test_long_lists_of_items() == 0);
    CHECK(test_auto_fractional_grid_rows() == 0);
    CHECK(test_unknown_media_dimensions() == 0);
    CHECK(test_flex_thumbnail_text_column() == 0);
    CHECK(test_column_generated_ratio_spacer() == 0);
    CHECK(test_positioned_flex_pseudo_static_alignment() == 0);
    puts("test: form controls start their text style over");
    CHECK(test_control_text_defaults() == 0);
    puts("test: reset keywords apply to flex properties");
    CHECK(test_flex_reset_keywords() == 0);
    puts("test: a variable that refers to nothing takes the fallback");
    CHECK(test_invalid_variable_chain() == 0);
    puts("test: font-size rejects values that are not sizes");
    CHECK(test_font_size_rejects_other_values() == 0);
    puts("test: a nested column's scroll area shrinks");
    CHECK(test_nested_column_scroller_shrinks() == 0);
    puts("test: a percentage-sized svg shrinks in a flex row");
    CHECK(test_percentage_svg_shrinks_in_flex_row() == 0);
    puts("test: line alignment keeps positioned boxes in place");
    CHECK(test_line_alignment_keeps_positioned_boxes() == 0);
    puts("test: background positions take their words in either order");
    CHECK(test_background_position_word_order() == 0);
    CHECK(test_background_layer_geometry() == 0);
    puts("test: bottom insets follow an auto-height containing block");
    CHECK(test_parity_bottom_inset_auto_height() == 0);
    puts("test: bottom insets follow growth beyond a minimum height");
    CHECK(test_parity_bottom_inset_min_height() == 0);
    puts("test: flexible grid tracks retain automatic minimums");
    CHECK(test_parity_flexible_grid_minimum() == 0);
    puts("test: inline boxes paint their backgrounds");
    CHECK(test_parity_inline_backgrounds() == 0);
    puts("test: currentColor backgrounds follow the final foreground");
    CHECK(test_parity_current_color_background() == 0);
    puts("test: intrinsic sizing measures transformed text");
    CHECK(test_parity_transformed_intrinsic_widths() == 0);
    CHECK(test_image_alpha_shadow() == 0);
    puts("test: inline-block sibling margins collapse inside the container");
    CHECK(test_parity_inline_block_child_margins() == 0);
    puts("test: positioned empty pseudos retain margins at their static position");
    CHECK(test_parity_positioned_pseudo_static_margins() == 0);
    CHECK(test_appended_generated_layers() == 0);
    CHECK(test_link_defaults_and_generated_gradient() == 0);
    CHECK(test_compact_controls_and_generated_intrinsics(15) == 0);
    CHECK(test_inline_badge_baseline_and_mask_size(3) == 0);
    CHECK(test_generated_rounded_border_sides() == 0);
    CHECK(test_review_12_23_layout_fixes() == 0);
    CHECK(test_block_layout_parity() == 0);
    CHECK(test_review_12_24_standards_layout_fixes() == 0);
    return 0;
}

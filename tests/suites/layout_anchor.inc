/* CSS Anchor Positioning layout and the root-level flow it shares. Each
   case is a reduced reproduction with geometry worked out from CSS Anchor
   Positioning Level 1 and CSS 2.1 (Chrome agrees on every case). */

typedef struct {
    const char *id;
    int x, y, width, height;
} AnchorBoxExpect;

typedef struct {
    Budget budget;
    PocDocument document;
    Stylesheet sheet;
    LayoutDocument layout;
} AnchorPage;

/* Appends <div id=`id` style=`style`> to the root <html> element, beside
   <body>, as script can (document.documentElement.appendChild). */
static bool anchor_page_append_to_root(AnchorPage *page, const char *id,
                                       const char *style)
{
    lxb_dom_element_t *element = lxb_dom_document_create_element(
        &page->document.html->dom_document, (const lxb_char_t *) "div", 3,
        NULL);
    lxb_dom_node_t *body = document_body_node(&page->document);
    if (element == NULL || body == NULL || body->parent == NULL
        || lxb_dom_element_set_attribute(element, (const lxb_char_t *) "id", 2,
               (const lxb_char_t *) id, strlen(id)) == NULL
        || lxb_dom_element_set_attribute(element,
               (const lxb_char_t *) "style", 5,
               (const lxb_char_t *) style, strlen(style)) == NULL) {
        return false;
    }
    lxb_dom_node_insert_child(body->parent, lxb_dom_interface_node(element));
    return true;
}

static bool anchor_page_open(AnchorPage *page, const char *html,
                             const char *root_id, const char *root_style)
{
    memset(page, 0, sizeof(*page));
    budget_init(&page->budget, 16u * MIB);
    if (!budget_install_lexbor(&page->budget)
        || !document_parse(&page->document, &page->budget, html,
                           strlen(html), 17)) return false;
    if (root_id != NULL
        && !anchor_page_append_to_root(page, root_id, root_style)) {
        return false;
    }
    return stylesheet_build(&page->sheet, &page->budget, &page->document, 480)
        && layout_build(&page->layout, &page->budget, &page->document,
                        &page->sheet, NULL, NULL, 480);
}

static int anchor_page_close(AnchorPage *page)
{
    layout_destroy(&page->layout);
    stylesheet_destroy(&page->sheet);
    document_destroy(&page->document);
    CHECK(page->budget.current == 0u && budget_uninstall_lexbor(&page->budget));
    return 0;
}

static const LayoutNodeBox *anchor_page_box(const AnchorPage *page,
                                            const char *id)
{
    return layout_box_for_node(&page->layout, find_id(
        lxb_dom_interface_node(page->document.html), id));
}

static int anchor_page_expect(const AnchorPage *page, const char *label,
                              const AnchorBoxExpect *expected, size_t count)
{
    int failures = 0;
    for (size_t i = 0; i < count; i++) {
        const LayoutNodeBox *box = anchor_page_box(page, expected[i].id);
        if (box == NULL || box->x != expected[i].x || box->y != expected[i].y
            || box->width != expected[i].width
            || box->height != expected[i].height) {
            fprintf(stderr, "%s: #%s got %d,%d %dx%d, want %d,%d %dx%d\n",
                    label, expected[i].id, box ? box->x : -1,
                    box ? box->y : -1, box ? box->width : -1,
                    box ? box->height : -1, expected[i].x, expected[i].y,
                    expected[i].width, expected[i].height);
            failures++;
        }
    }
    return failures;
}

static int test_root_siblings_of_body_flow(void)
{
    puts("test: <html> children beside <body> are root block flow");
    static const char page_html[] =
        "<!doctype html><style>body{margin:0}"
        "p{height:100px;margin:0}</style>"
        "<body><p id=a>first</p><p id=b>second</p><p id=c>third</p></body>";
    AnchorPage page;
    CHECK(anchor_page_open(&page, page_html, "late", "height:40px"));
    static const AnchorBoxExpect after[] = {
        {"a", 0, 0, 480, 100}, {"late", 0, 300, 480, 40}
    };
    int failures = anchor_page_expect(&page, "root sibling", after, 2);
    if (page.layout.height != 340) {
        fprintf(stderr, "root sibling: document height %d, want 340\n",
                page.layout.height);
        failures++;
    }
    CHECK(anchor_page_close(&page) == 0);
    /* An out-of-flow sibling is a positioned child of the initial
       containing block and does not extend the flow. */
    CHECK(anchor_page_open(&page, page_html, "late",
        "position:absolute;top:10px;left:20px;width:30px;height:40px"));
    static const AnchorBoxExpect positioned[] = {
        {"late", 20, 10, 30, 40}, {"c", 0, 200, 480, 100}
    };
    failures += anchor_page_expect(&page, "root positioned", positioned, 2);
    if (page.layout.height != 300) {
        fprintf(stderr, "root positioned: document height %d, want 300\n",
                page.layout.height);
        failures++;
    }
    CHECK(anchor_page_close(&page) == 0);
    CHECK(anchor_page_open(&page, page_html, "late", "display:none"));
    failures += page.layout.height != 300 || anchor_page_box(&page, "late");
    CHECK(anchor_page_close(&page) == 0);
    CHECK(failures == 0);
    return 0;
}

/* The first draw command filled with `color`, or SIZE_MAX. */
static size_t anchor_page_fill(const AnchorPage *page, uint32_t color)
{
    for (size_t i = 0; i < page->layout.count; i++) {
        const DrawCommand *command = &page->layout.commands[i];
        if (command->type == DRAW_FILL_RECT && command->color == color)
            return i;
    }
    return SIZE_MAX;
}

/* Where the first fill of `color` paints, or SIZE_MAX. */
static size_t anchor_page_paint_slot(const AnchorPage *page, uint32_t color)
{
    size_t command = anchor_page_fill(page, color);
    for (size_t order = 0; command != SIZE_MAX
         && order < page->layout.paint_order_count; order++) {
        if (page->layout.paint_order[order] == command) return order;
    }
    return SIZE_MAX;
}

typedef struct {
    const char *label;
    const char *html;
    uint32_t below, above;
} PaintOrderCase;

#define PAINT_ABS(id, color) \
    "#" id "{position:absolute;top:0;left:0;width:100px;height:40px;" \
    "background:" color "}"

static int test_positioned_paint_order(void)
{
    puts("test: positioned boxes paint in tree order after their containing "
         "box's own content (CSS 2.1 E.2 step 8)");
    static const PaintOrderCase cases[] = {
        /* A z-index:auto container's later in-flow content is its own. */
        {"auto container",
         "<style>#w{position:relative}" PAINT_ABS("a", "#00ff00")
         "#p{height:80px;background:#ff0000}</style>"
         "<div id=w><div id=a></div><div id=p></div></div>",
         0xff0000, 0x00ff00},
        {"z-index:0 container",
         "<style>#w{position:relative;z-index:0}" PAINT_ABS("a", "#00ff00")
         "#p{height:80px;background:#ff0000}</style>"
         "<div id=w><div id=a></div><div id=p></div></div>",
         0xff0000, 0x00ff00},
        {"relative body",
         "<style>body{position:relative}" PAINT_ABS("a", "#00ff00")
         "#p{height:80px;background:#ff0000}</style>"
         "<div id=a></div><div id=p></div>",
         0xff0000, 0x00ff00},
        /* #i paints after #o's own in-flow #op, and its child after it. */
        {"nested containers",
         "<style>#o,#i{position:relative}" PAINT_ABS("a", "#00ff00")
         "#ip{height:80px;background:#ff0000}"
         "#op{margin-top:-40px;height:80px;background:#0000ff}</style>"
         "<div id=o><div id=i><div id=a></div><div id=ip></div></div>"
         "<div id=op></div></div>",
         0x0000ff, 0xff0000},
        {"nested containers, inner child",
         "<style>#o,#i{position:relative}" PAINT_ABS("a", "#00ff00")
         "#ip{height:80px;background:#ff0000}"
         "#op{margin-top:-40px;height:80px;background:#0000ff}</style>"
         "<div id=o><div id=i><div id=a></div><div id=ip></div></div>"
         "<div id=op></div></div>",
         0xff0000, 0x00ff00},
        /* A later positioned sibling still paints over an earlier one. */
        {"later relative sibling",
         "<style>#w{position:relative}" PAINT_ABS("a", "#00ff00")
         "#r{position:relative;height:60px;background:#ff0000}</style>"
         "<div id=w><div id=a></div><div id=r></div></div>",
         0x00ff00, 0xff0000},
        {"negative z-index child",
         "<style>#w{position:relative}#n{position:absolute;z-index:-1;"
         "width:100px;height:40px;background:#00ff00}"
         "#p{height:80px;background:#ff0000}</style>"
         "<div id=w><div id=n></div><div id=p></div></div>",
         0x00ff00, 0xff0000},
        /* Boxes placed once an auto-height containing block finished
           keep their order when nothing follows them. */
        {"auto-height containing block",
         "<style>#w{position:relative}#h{height:100px}"
         ".t{position:absolute;top:20px;left:0;bottom:20px;width:100px}"
         "#t1{background:#ff0000}#t2{background:#00ff00}</style>"
         "<div id=w><div id=h></div><div class=t id=t1></div>"
         "<div class=t id=t2></div></div>",
         0xff0000, 0x00ff00},
        /* Anchored siblings queued at the same place keep tree order. */
        {"anchored siblings",
         "<style>#w{position:relative;height:100px}"
         "#k{anchor-name:--k;width:40px;height:20px}"
         ".t{position:absolute;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px}"
         "#t1{background:#ff0000}#t2{background:#00ff00}</style>"
         "<div id=w><div id=k></div><div class=t id=t1></div>"
         "<div class=t id=t2></div></div>",
         0xff0000, 0x00ff00},
        {"anchored siblings, initial containing block",
         "<style>#k{anchor-name:--k;width:40px;height:20px}"
         ".t{position:absolute;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px}"
         "#t1{background:#ff0000}#t2{background:#00ff00}</style>"
         "<div><div id=k></div><div class=t id=t1></div>"
         "<div class=t id=t2></div></div>",
         0xff0000, 0x00ff00},
        {"anchored over later flow",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;"
         "height:20px}#t{position:absolute;position-anchor:--k;"
         "top:anchor(bottom);left:anchor(left);width:100px;height:40px;"
         "background:#00ff00}#p{height:80px;background:#ff0000}</style>"
         "<div id=w><div id=k></div><div id=t></div><div id=p></div></div>",
         0xff0000, 0x00ff00},
        /* Its containing block is not its parent: still over #w's later
           flow, still under #w's later positioned child. */
        {"anchored below a static parent",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;"
         "height:10px}#t{position:absolute;position-anchor:--k;"
         "top:anchor(bottom);left:anchor(left);width:100px;height:40px;"
         "background:#00ff00}#p{height:80px;background:#ff0000}"
         "#q{position:relative;margin-top:-50px;width:60px;height:20px;"
         "background:#ffff00}</style>"
         "<div id=w><div id=k></div><div><div id=t></div></div>"
         "<div id=p></div><div id=q></div></div>",
         0xff0000, 0x00ff00},
        {"anchored below a static parent, later sibling",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;"
         "height:10px}#t{position:absolute;position-anchor:--k;"
         "top:anchor(bottom);left:anchor(left);width:100px;height:40px;"
         "background:#00ff00}#p{height:80px;background:#ff0000}"
         "#q{position:relative;margin-top:-50px;width:60px;height:20px;"
         "background:#ffff00}</style>"
         "<div id=w><div id=k></div><div><div id=t></div></div>"
         "<div id=p></div><div id=q></div></div>",
         0x00ff00, 0xffff00},
        /* A queued box inside a queued box. */
        {"nested anchored",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;"
         "height:20px}#t{position:absolute;position-anchor:--k;"
         "top:anchor(bottom);left:anchor(left);width:200px;height:80px;"
         "background:#0000ff}#k2{anchor-name:--k2;width:20px;height:10px}"
         "#t2{position:absolute;position-anchor:--k2;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px;background:#00ff00}"
         "#tp{height:60px;background:#ff0000}"
         "#p{height:120px;background:#ff00ff}</style>"
         "<div id=w><div id=k></div><div id=t><div id=k2></div>"
         "<div id=t2></div><div id=tp></div></div><div id=p></div></div>",
         0xff0000, 0x00ff00},
        {"nested anchored, outer",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;"
         "height:20px}#t{position:absolute;position-anchor:--k;"
         "top:anchor(bottom);left:anchor(left);width:200px;height:80px;"
         "background:#0000ff}#k2{anchor-name:--k2;width:20px;height:10px}"
         "#t2{position:absolute;position-anchor:--k2;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px;background:#00ff00}"
         "#tp{height:60px;background:#ff0000}"
         "#p{height:120px;background:#ff00ff}</style>"
         "<div id=w><div id=k></div><div id=t><div id=k2></div>"
         "<div id=t2></div><div id=tp></div></div><div id=p></div></div>",
         0xff00ff, 0x0000ff},
        /* An earlier queued sibling stays under a later positioned box
           that paints nothing itself, and under that box's queued child. */
        {"queued sibling before a bare positioned box, its child",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;height:20px}"
         ".t{position:absolute;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px}#x{background:#ff0000}"
         "#b{background:#00ff00}#p{position:relative}"
         "#pc{height:60px;background:#0000ff}</style>"
         "<div id=w><div id=k></div><div class=t id=x></div><div id=p>"
         "<div class=t id=b></div><div id=pc></div></div></div>",
         0xff0000, 0x00ff00},
        {"queued sibling before a bare positioned box, its flow",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;height:20px}"
         ".t{position:absolute;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px}#x{background:#ff0000}"
         "#b{background:#00ff00}#p{position:relative}"
         "#pc{height:60px;background:#0000ff}</style>"
         "<div id=w><div id=k></div><div class=t id=x></div><div id=p>"
         "<div class=t id=b></div><div id=pc></div></div></div>",
         0xff0000, 0x0000ff},
        {"bare positioned box, flow under its queued child",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;height:20px}"
         ".t{position:absolute;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px}#x{background:#ff0000}"
         "#b{background:#00ff00}#p{position:relative}"
         "#pc{height:60px;background:#0000ff}</style>"
         "<div id=w><div id=k></div><div class=t id=x></div><div id=p>"
         "<div class=t id=b></div><div id=pc></div></div></div>",
         0x0000ff, 0x00ff00},
        {"queued sibling before a positioned box holding only a queued "
         "child",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;height:20px}"
         ".t{position:absolute;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px}#x{background:#ff0000}"
         "#b{background:#00ff00}#p{position:relative}</style>"
         "<div id=w><div id=k></div><div class=t id=x></div><div id=p>"
         "<div class=t id=b></div></div></div>",
         0xff0000, 0x00ff00},
        {"queued sibling before a positioned box whose flow follows its "
         "queued child",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;height:20px}"
         ".t{position:absolute;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px}#x{background:#ff0000}"
         "#b{background:#00ff00}#p{position:relative}"
         "#pc{height:60px;background:#0000ff}</style>"
         "<div id=w><div id=k></div><div class=t id=x></div><div id=p>"
         "<div class=t id=b></div><div id=pc></div></div>"
         "<div style='height:5px;background:#ffff00'></div></div>",
         0xff0000, 0x0000ff},
        {"queued sibling after a positioned box, over the earlier one",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;height:20px}"
         ".t{position:absolute;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px}#x{background:#ff0000}"
         "#b{background:#00ff00}#y{background:#0000ff}#p{position:relative}"
         "</style>"
         "<div id=w><div id=k></div><div class=t id=x></div><div id=p>"
         "<div class=t id=b></div></div><div class=t id=y></div></div>",
         0xff0000, 0x0000ff},
        {"queued sibling after a positioned box, over its queued child",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;height:20px}"
         ".t{position:absolute;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px}#x{background:#ff0000}"
         "#b{background:#00ff00}#y{background:#0000ff}#p{position:relative}"
         "</style>"
         "<div id=w><div id=k></div><div class=t id=x></div><div id=p>"
         "<div class=t id=b></div></div><div class=t id=y></div></div>",
         0x00ff00, 0x0000ff},
        {"queued sibling then a positioned box after flow, its child",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;height:20px}"
         ".t{position:absolute;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px}#x{background:#ff0000}"
         "#b{background:#00ff00}#p{position:relative}#fa{height:5px;"
         "background:#ffff00}#pc{height:60px;background:#0000ff}"
         "</style>"
         "<div id=w><div id=k></div><div id=fa></div><div class=t id=x></div>"
         "<div id=p><div class=t id=b></div><div id=pc></div></div></div>",
         0xff0000, 0x00ff00},
        {"queued sibling then a positioned box after flow, its flow",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;height:20px}"
         ".t{position:absolute;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px}#x{background:#ff0000}"
         "#b{background:#00ff00}#p{position:relative}#fa{height:5px;"
         "background:#ffff00}#pc{height:60px;background:#0000ff}"
         "</style>"
         "<div id=w><div id=k></div><div id=fa></div><div class=t id=x></div>"
         "<div id=p><div class=t id=b></div><div id=pc></div></div></div>",
         0xff0000, 0x0000ff},
        {"positioned box after flow, flow under its queued child",
         "<style>#w{position:relative}#k{anchor-name:--k;width:40px;height:20px}"
         ".t{position:absolute;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px}#x{background:#ff0000}"
         "#b{background:#00ff00}#p{position:relative}#fa{height:5px;"
         "background:#ffff00}#pc{height:60px;background:#0000ff}"
         "</style>"
         "<div id=w><div id=k></div><div id=fa></div><div class=t id=x></div>"
         "<div id=p><div class=t id=b></div><div id=pc></div></div></div>",
         0x0000ff, 0x00ff00},
        /* The same with boxes that wait for an auto-height containing
           block instead of an anchor. */
        {"inset sibling before a bare positioned box, its child",
         "<style>#w,#p{position:relative}.s{height:60px}"
         ".t{position:absolute;top:10px;left:0;bottom:10px;width:100px}"
         "#x{background:#ff0000}#b{background:#00ff00}"
         "#y{background:#0000ff}</style>"
         "<div id=w><div class=t id=x></div><div id=p><div class=t id=b></div>"
         "<div class=s></div></div><div class=t id=y></div></div>",
         0xff0000, 0x00ff00},
        {"inset sibling after a bare positioned box, over its child",
         "<style>#w,#p{position:relative}.s{height:60px}"
         ".t{position:absolute;top:10px;left:0;bottom:10px;width:100px}"
         "#x{background:#ff0000}#b{background:#00ff00}"
         "#y{background:#0000ff}</style>"
         "<div id=w><div class=t id=x></div><div id=p><div class=t id=b></div>"
         "<div class=s></div></div><div class=t id=y></div></div>",
         0x00ff00, 0x0000ff},
        {"inset siblings around a bare positioned box",
         "<style>#w,#p{position:relative}.s{height:60px}"
         ".t{position:absolute;top:10px;left:0;bottom:10px;width:100px}"
         "#x{background:#ff0000}#b{background:#00ff00}"
         "#y{background:#0000ff}</style>"
         "<div id=w><div class=t id=x></div><div id=p><div class=t id=b></div>"
         "<div class=s></div></div><div class=t id=y></div></div>",
         0xff0000, 0x0000ff},
        /* A fixed first child paints over its positioned parent's flow. */
        {"fixed child of a bare positioned box",
         "<style>#p{position:relative}#f{position:fixed;top:0;left:0;width:100px;"
         "height:40px;background:#00ff00}#pc{height:60px;background:#ff0000}"
         "</style><div id=p><div id=f></div><div id=pc></div></div>",
         0xff0000, 0x00ff00},
        {"bottom fixed child of a bare positioned box",
         "<style>#p{position:relative}#f{position:fixed;bottom:0;left:0;width:100px;"
         "height:40px;background:#00ff00}#pc{height:60px;background:#ff0000}"
         "</style><div id=p><div id=f></div><div id=pc></div></div>",
         0xff0000, 0x00ff00},
        {"anchored fixed child of a bare positioned box",
         "<style>#k{anchor-name:--k;width:40px;height:20px}#p{position:relative}"
         "#f{position:fixed;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px;background:#00ff00}"
         "#pc{height:60px;background:#ff0000}</style><div id=k></div>"
         "<div id=p><div id=f></div><div id=pc></div></div>",
         0xff0000, 0x00ff00},
        {"anchored fixed child, under a later positioned sibling",
         "<style>#k{anchor-name:--k;width:40px;height:20px}#p,#q{position:relative}"
         "#f{position:fixed;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px;background:#00ff00}"
         "#pc{height:60px;background:#ff0000}#q{height:10px;"
         "background:#0000ff}</style><div id=k></div>"
         "<div id=p><div id=f></div><div id=pc></div></div><div id=q></div>",
         0x00ff00, 0x0000ff},
        {"anchored fixed child, over its parent's flow with a sibling",
         "<style>#k{anchor-name:--k;width:40px;height:20px}#p,#q{position:relative}"
         "#f{position:fixed;position-anchor:--k;top:anchor(bottom);"
         "left:anchor(left);width:100px;height:40px;background:#00ff00}"
         "#pc{height:60px;background:#ff0000}#q{height:10px;"
         "background:#0000ff}</style><div id=k></div>"
         "<div id=p><div id=f></div><div id=pc></div></div><div id=q></div>",
         0xff0000, 0x00ff00},
    };
    int failures = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char html[1024];
        snprintf(html, sizeof(html),
                 "<!doctype html><style>body{margin:0}</style>%s",
                 cases[i].html);
        AnchorPage page;
        CHECK(anchor_page_open(&page, html, NULL, NULL));
        size_t below = anchor_page_paint_slot(&page, cases[i].below);
        size_t above = anchor_page_paint_slot(&page, cases[i].above);
        if (below == SIZE_MAX || above == SIZE_MAX || below >= above) {
            fprintf(stderr, "paint order %s: #%06x at %zu, #%06x at %zu\n",
                    cases[i].label, cases[i].below, below, cases[i].above,
                    above);
            failures++;
        }
        CHECK(anchor_page_close(&page) == 0);
    }
    CHECK(failures == 0);
    return 0;
}

#undef PAINT_ABS

static int test_anchor_refused_records(void)
{
    puts("test: a refused paint record leaves an anchored box laid out");
    /* #t waits for the end of layout, under a hidden parent, with a
       visible child #v. Its visibility record is the ninth (one per .x,
       then #h and #v), so with the right number of .x it needs the table
       to grow; every single refusal is tried. A refused record may not
       fail the layout: the box is then hidden outright, #v included, and
       #t (red) is never painted. */
    int failures = 0;
    bool degraded = false;
    for (int extras = 0; extras <= 8; extras++) {
        char html[1024];
        size_t used = (size_t) snprintf(html, sizeof(html),
            "<!doctype html><style>body{margin:0}#h{visibility:hidden}"
            "#k{anchor-name:--k;width:40px;height:20px}"
            "#t{position:absolute;position-anchor:--k;top:anchor(bottom);"
            "left:anchor(left);width:60px;height:30px;background:#ff0000}"
            "#v{visibility:visible;height:10px;background:#00ff00}"
            ".x{visibility:hidden;height:1px}</style>");
        for (int i = 0; i < extras; i++)
            used += (size_t) snprintf(html + used, sizeof(html) - used,
                                      "<div class=x></div>");
        snprintf(html + used, sizeof(html) - used,
                 "<div id=h><div id=k></div><div id=t><div id=v></div></div>"
                 "</div><p>after</p>");
        AnchorPage page;
        memset(&page, 0, sizeof(page));
        budget_init(&page.budget, 16u * MIB);
        CHECK(budget_install_lexbor(&page.budget)
              && document_parse(&page.document, &page.budget, html,
                                strlen(html), 17)
              && stylesheet_build(&page.sheet, &page.budget, &page.document,
                                  480));
        size_t before = page.budget.allocation_count;
        CHECK(layout_build(&page.layout, &page.budget, &page.document,
                           &page.sheet, NULL, NULL, 480));
        size_t attempts = page.budget.allocation_count - before;
        layout_destroy(&page.layout);
        size_t baseline = page.budget.current; /* with warm caches */
        for (size_t n = 0; n <= attempts; n++) {
            budget_inject_failure_after(&page.budget, n);
            bool built = layout_build(&page.layout, &page.budget,
                                      &page.document, &page.sheet, NULL,
                                      NULL, 480);
            budget_clear_failure_injection(&page.budget);
            if (built) {
                size_t red = anchor_page_fill(&page, 0xff0000);
                size_t green = anchor_page_fill(&page, 0x00ff00);
                if (red != SIZE_MAX
                    && page.layout.commands[red].opacity_scale != 0) {
                    fprintf(stderr, "refused records: #t painted "
                            "(extras %d, refusal %zu)\n", extras, n);
                    failures++;
                }
                if (red != SIZE_MAX && green != SIZE_MAX
                    && page.layout.commands[green].opacity_scale == 0)
                    degraded = true;
            }
            layout_destroy(&page.layout);
            if (page.budget.current != baseline) {
                fprintf(stderr, "refused records: %zu bytes left (extras %d, "
                        "refusal %zu)\n", page.budget.current - baseline,
                        extras, n);
                failures++;
                break;
            }
        }
        CHECK(anchor_page_close(&page) == 0);
    }
    if (!degraded) {
        fputs("refused records: no refusal left #t laid out and hidden\n",
              stderr);
        failures++;
    }
    CHECK(failures == 0);
    return 0;
}

static int test_anchor_many_queued_boxes(void)
{
    puts("test: anchor positioning queues more than 64 boxes");
    /* 70 list items, each with a tooltip anchored to its label. */
    static const char head[] =
        "<!doctype html><style>body{margin:0}ul{margin:0;padding:0}"
        "li{position:relative;height:20px;list-style:none}"
        ".a{display:inline-block;width:30px;height:10px}"
        ".tip{position:absolute;position-area:right;width:8px;height:4px}"
        "</style><ul>";
    char page_html[16384];
    size_t used = (size_t) snprintf(page_html, sizeof(page_html), "%s", head);
    for (int i = 0; i < 70 && used < sizeof(page_html); i++) {
        used += (size_t) snprintf(page_html + used, sizeof(page_html) - used,
            "<li><span class=a id=a%d style='anchor-name:--a%d'></span>"
            "<span class=tip id=t%d style='position-anchor:--a%d'></span>"
            "</li>", i, i, i, i);
    }
    CHECK(used < sizeof(page_html) - 16);
    AnchorPage page;
    CHECK(anchor_page_open(&page, page_html, NULL, NULL));
    int failures = 0;
    for (int i = 0; i < 70; i += 23) {
        char id[8];
        snprintf(id, sizeof(id), "t%d", i);
        /* Right of the label, vertically centred on it (span-all rows
           align anchor-center). */
        AnchorBoxExpect tip = {id, 30, i * 20 + 3, 8, 4};
        failures += anchor_page_expect(&page, "many queued", &tip, 1);
    }
    CHECK(anchor_page_close(&page) == 0);
    CHECK(failures == 0);
    return 0;
}

static int test_anchor_queue_order(void)
{
    puts("test: queued anchor boxes run in order around other hosts' boxes");
    /* #ta and #tb wait for the end of layout, #x for #r between them, and
       #xn, queued while #x runs, for #x. #tb is anchored to #ta, so it
       must run after it. */
    static const char page_html[] =
        "<!doctype html><style>body{margin:0}div{box-sizing:content-box}"
        ".p{position:absolute;top:anchor(bottom);left:anchor(right)}"
        "</style>"
        "<div id=a style='anchor-name:--a;width:40px;height:20px'></div>"
        "<div id=ta class=p style='position-anchor:--a;width:30px;"
        "height:10px;anchor-name:--ta'></div>"
        "<div id=r style='position:relative;height:50px'>"
        "<div id=k style='anchor-name:--k;width:10px;height:10px'></div>"
        "<div id=x class=p style='position-anchor:--k;width:60px;height:30px'>"
        "<div id=xk style='anchor-name:--xk;width:20px;height:5px'></div>"
        "<div id=xn class=p style='position-anchor:--xk;width:5px;"
        "height:5px'></div></div></div>"
        "<div id=tb class=p style='position-anchor:--ta;left:anchor(left);"
        "width:12px;height:6px'></div>";
    AnchorPage page;
    CHECK(anchor_page_open(&page, page_html, NULL, NULL));
    static const AnchorBoxExpect expected[] = {
        {"ta", 40, 20, 30, 10},
        {"x", 10, 30, 60, 30},
        {"xn", 30, 35, 5, 5},
        {"tb", 40, 30, 12, 6},
    };
    int failures = anchor_page_expect(&page, "queue order", expected,
                                      sizeof(expected) / sizeof(expected[0]));
    CHECK(anchor_page_close(&page) == 0);
    CHECK(failures == 0);
    return 0;
}

static int test_anchor_inside_inline(void)
{
    puts("test: anchor-positioned boxes inside an inline element wait for "
         "their anchors");
    static const char page_html[] =
        "<!doctype html><style>body{margin:0}"
        "p{margin:50px 0 0;padding-left:100px}"
        "#a{anchor-name:--a;display:inline-block;width:60px;height:20px}"
        ".tip{position:absolute;position-anchor:--a;position-area:bottom;"
        "width:40px;height:20px}"
        ".tip2{position:absolute;top:anchor(--a bottom);"
        "left:anchor(--a right);width:30px;height:20px}"
        "</style><p><a href=#x><span id=a></span>"
        "<span class=tip id=t1></span><span class=tip2 id=t2></span>"
        "</a> world</p>";
    AnchorPage page;
    CHECK(anchor_page_open(&page, page_html, NULL, NULL));
    const LayoutNodeBox *anchor = anchor_page_box(&page, "a");
    CHECK(anchor != NULL);
    AnchorBoxExpect expected[] = {
        {"t1", anchor->x + 10, anchor->y + 20, 40, 20},
        {"t2", anchor->x + 60, anchor->y + 20, 30, 20}
    };
    int failures = anchor_page_expect(&page, "inline anchored", expected, 2);
    CHECK(anchor_page_close(&page) == 0);
    CHECK(failures == 0);
    return 0;
}

static int test_anchor_alignment_resolved_insets(void)
{
    puts("test: anchor alignment uses resolved percentage and calc() insets");
    /* IMCB of `bottom right`: x 240..480, y 60..272. left:10% is 24px of
       the IMCB width. The centre column is the anchor's 200..240; its
       calc() insets are 4px each, and the 60px box centres on 204..236. */
    static const char page_html[] =
        "<!doctype html><style>body{margin:0}"
        "#a{anchor-name:--a;margin:40px 0 0 200px;width:40px;height:20px}"
        "#t1{position:absolute;position-anchor:--a;"
        "position-area:bottom right;left:10%;width:60px;height:20px}"
        "#t2{position:absolute;position-anchor:--a;position-area:top center;"
        "left:calc(5% + 2px);right:calc(5% + 2px);width:60px;height:20px}"
        "</style><div id=a></div><div id=t1></div><div id=t2></div>";
    AnchorPage page;
    CHECK(anchor_page_open(&page, page_html, NULL, NULL));
    static const AnchorBoxExpect expected[] = {
        {"t1", 264, 60, 60, 20}, {"t2", 190, 20, 60, 20}
    };
    int failures = anchor_page_expect(&page, "resolved insets", expected, 2);
    CHECK(anchor_page_close(&page) == 0);
    CHECK(failures == 0);
    return 0;
}

static int test_anchor_clip_and_opacity(void)
{
    puts("test: anchor-positioned boxes are clipped and faded by their "
         "ancestors");
    static const char page_html[] =
        "<!doctype html><style>body{margin:0}"
        "#clip{position:relative;overflow:hidden;width:200px;height:60px}"
        "#a1{anchor-name:--a1;display:inline-block;width:40px;height:20px}"
        "#t1{position:absolute;position-anchor:--a1;top:anchor(bottom);"
        "left:anchor(left);width:300px;height:100px;background:#ff0000}"
        "#fade{opacity:.2;position:relative;height:60px}"
        "#a2{anchor-name:--a2;display:inline-block;width:40px;height:20px}"
        "#t2{position:absolute;position-anchor:--a2;top:anchor(bottom);"
        "left:anchor(right);width:60px;height:30px;background:#00ff00}"
        "#still{opacity:.2;height:60px}"
        "#a3{anchor-name:--a3;display:inline-block;width:40px;height:20px}"
        "#t3{position:absolute;position-anchor:--a3;top:anchor(bottom);"
        "left:anchor(right);width:60px;height:30px;background:#0000ff}"
        "#plain{position:relative;opacity:.2;height:60px}"
        "#t4{position:absolute;top:20px;left:60px;width:60px;height:30px;"
        "background:#00fe00}"
        "</style>"
        "<div id=clip><span id=a1></span><div id=t1></div></div>"
        "<div id=fade><span id=a2></span><div id=t2></div></div>"
        "<div id=still><span id=a3></span><div id=t3></div></div>"
        "<div id=plain><div id=t4></div></div>";
    AnchorPage page;
    CHECK(anchor_page_open(&page, page_html, NULL, NULL));
    const LayoutNodeBox *clip = anchor_page_box(&page, "clip");
    size_t clipped = anchor_page_fill(&page, 0xff0000);
    size_t faded = anchor_page_fill(&page, 0x00ff00);
    size_t faded_static = anchor_page_fill(&page, 0x0000ff);
    size_t reference = anchor_page_fill(&page, 0x00fe00);
    CHECK(clip != NULL && clipped != SIZE_MAX && faded != SIZE_MAX
          && faded_static != SIZE_MAX && reference != SIZE_MAX);
    int failures = 0;
    /* Inside the clipping container's paint range, so its clip applies. */
    if (clipped < clip->command_start || clipped >= clip->command_end) {
        fprintf(stderr, "anchor clip: command %zu outside #clip %u..%u\n",
                clipped, clip->command_start, clip->command_end);
        failures++;
    }
    uint16_t want = page.layout.commands[reference].opacity_scale;
    for (size_t i = 0; i < 2; i++) {
        size_t at = i == 0 ? faded : faded_static;
        if (page.layout.commands[at].opacity_scale != want) {
            fprintf(stderr, "anchor opacity: %s opacity %u, want %u\n",
                    i == 0 ? "#t2" : "#t3",
                    page.layout.commands[at].opacity_scale, want);
            failures++;
        }
    }
    CHECK(anchor_page_close(&page) == 0);
    CHECK(failures == 0);
    return 0;
}

static int test_anchor_fallback_rollback(void)
{
    puts("test: a discarded position-try attempt leaves no boxes behind");
    /* #t1 overflows below the 272px viewport and has no fitting fallback,
       so position-visibility:no-overflow keeps its base box but strongly
       hides it, visible child included; --above moves #t3 (and its
       transformed child) above the anchor on the second try. */
    static const char page_html[] =
        "<!doctype html><style>body{margin:0}"
        "#a{anchor-name:--a;margin:230px 0 0 200px;width:40px;height:20px}"
        "@position-try --above{top:auto;bottom:anchor(top)}"
        "#t1{position:absolute;position-anchor:--a;position-area:bottom;"
        "position-visibility:no-overflow;width:60px;height:40px;"
        "background:#ff0000}#t1 span{visibility:visible}"
        "#t2{position:absolute;position-anchor:--a;top:anchor(top);"
        "left:anchor(right);width:33px;height:11px}"
        "#t3{position:absolute;position-anchor:--a;top:anchor(bottom);"
        "left:anchor(left);position-try-fallbacks:--above;width:30px}"
        "#t3c{height:40px;transform:translateX(2px)}"
        "</style><div id=a></div><div id=t1><span>x</span></div>"
        "<div id=t2></div><div id=t3><div id=t3c></div></div>";
    AnchorPage page;
    CHECK(anchor_page_open(&page, page_html, NULL, NULL));
    static const AnchorBoxExpect expected[] = {
        {"t1", 190, 250, 60, 40}, {"t2", 240, 230, 33, 11},
        {"t3", 200, 190, 30, 40}, {"t3c", 202, 190, 30, 40}
    };
    int failures = anchor_page_expect(&page, "rollback", expected, 4);
    const LayoutNodeBox *hidden = anchor_page_box(&page, "t1");
    size_t painted = 0;
    for (size_t i = hidden == NULL ? 0 : hidden->command_start;
         hidden != NULL && i < hidden->command_end; i++) {
        if (page.layout.commands[i].opacity_scale != 0) painted++;
    }
    if (hidden == NULL || hidden->command_start == hidden->command_end
        || painted != 0) {
        fprintf(stderr, "rollback: #t1 paints %zu commands\n", painted);
        failures++;
    }
    /* Every rolled-back box left the index too: it still proves absence. */
    if (page.layout.node_index_count != page.layout.node_box_count) {
        fprintf(stderr, "rollback: index %zu entries, %zu boxes\n",
                page.layout.node_index_count, page.layout.node_box_count);
        failures++;
    }
    CHECK(anchor_page_close(&page) == 0);
    CHECK(failures == 0);
    return 0;
}

static int test_anchor_containing_block_geometry(void)
{
    puts("test: anchor positioning containing block, floats, static "
         "position, overflow and lookup");
    int failures = 0;
    AnchorPage page;
    /* Floats: an earlier float outside must not swallow the box's own. */
    CHECK(anchor_page_open(&page,
        "<!doctype html><style>body{margin:0}"
        "#f{float:left;width:50px;height:50px}#p{height:30px}"
        "#a{anchor-name:--a;display:inline-block;width:40px;height:20px}"
        "#t1{position:absolute;position-anchor:--a;top:anchor(bottom);"
        "left:anchor(left);width:100px}"
        ".in{float:left;width:40px;height:40px}</style>"
        "<div id=f></div><div id=p><span id=a></span>"
        "<div id=t1><div class=in></div></div></div>", NULL, NULL));
    static const AnchorBoxExpect floats[] = {{"t1", 50, 20, 100, 40}};
    failures += anchor_page_expect(&page, "floats", floats, 1);
    CHECK(anchor_page_close(&page) == 0);
    /* Containing block: the padding box of a bordered relative block. */
    CHECK(anchor_page_open(&page,
        "<!doctype html><style>body{margin:0}"
        ".cb{position:relative;border:10px solid #888;width:200px;"
        "height:100px}"
        ".a{anchor-name:--a;width:40px;height:20px;margin-left:50px}"
        "#t1{position:absolute;position-anchor:--a;top:anchor(bottom);"
        "left:0;right:0;height:20px}</style>"
        "<div class=cb><div class=a></div><div id=t1></div></div>",
        NULL, NULL));
    static const AnchorBoxExpect padding_box[] = {{"t1", 10, 30, 200, 20}};
    failures += anchor_page_expect(&page, "padding box", padding_box, 1);
    CHECK(anchor_page_close(&page) == 0);
    /* Static position on the axis anchor() leaves auto. */
    CHECK(anchor_page_open(&page,
        "<!doctype html><style>body{margin:0}"
        "#wrap{margin-left:120px;padding-top:10px}"
        "#a{anchor-name:--a;width:40px;height:20px;margin-left:200px}"
        "#t1{position:absolute;top:anchor(--a bottom);width:20px;"
        "height:20px}</style>"
        "<div id=a></div><div id=wrap><div id=t1></div></div>", NULL, NULL));
    static const AnchorBoxExpect static_position[] = {{"t1", 120, 20, 20, 20}};
    failures += anchor_page_expect(&page, "static position",
                                   static_position, 1);
    CHECK(anchor_page_close(&page) == 0);
    /* Scrollable overflow. */
    CHECK(anchor_page_open(&page,
        "<!doctype html><style>body{margin:0}"
        "#a{anchor-name:--a;margin:300px 0 0 200px;width:40px;height:20px}"
        "#t1{position:absolute;position-anchor:--a;top:anchor(bottom);"
        "left:anchor(left);width:60px;height:400px}</style>"
        "<div id=a></div><div id=t1></div>", NULL, NULL));
    if (page.layout.height != 720) {
        fprintf(stderr, "anchor overflow: height %d, want 720\n",
                page.layout.height);
        failures++;
    }
    CHECK(anchor_page_close(&page) == 0);
    /* position-area inside @position-try. */
    CHECK(anchor_page_open(&page,
        "<!doctype html><style>body{margin:0}"
        "#a{anchor-name:--a;margin:230px 0 0 200px;width:40px;height:20px}"
        "@position-try --above{position-area:top}"
        "#t1{position:absolute;position-anchor:--a;position-area:bottom;"
        "position-try-fallbacks:--above;width:60px;height:40px}</style>"
        "<div id=a></div><div id=t1></div>", NULL, NULL));
    static const AnchorBoxExpect try_area[] = {{"t1", 190, 190, 60, 40}};
    failures += anchor_page_expect(&page, "try area", try_area, 1);
    CHECK(anchor_page_close(&page) == 0);
    /* Lookup: the last acceptable anchor in tree order (#inner, a
       descendant of #outer), and none outside the containing block. */
    CHECK(anchor_page_open(&page,
        "<!doctype html><style>body{margin:0}"
        "#outer{anchor-name:--x;margin-left:100px;width:200px;height:60px}"
        "#inner{anchor-name:--x;margin-left:50px;width:40px;height:20px}"
        "#t1{position:absolute;position-anchor:--x;top:anchor(bottom);"
        "left:anchor(left);width:20px;height:20px}"
        "#before{anchor-name:--y;width:10px;height:10px}"
        "#cb{position:relative;margin-top:20px;height:40px}"
        "#t2{position:absolute;position-anchor:--y;"
        "top:anchor(bottom, 5px);left:anchor(left, 7px);width:20px;"
        "height:20px}"
        "#late{anchor-name:--y;margin-left:300px;width:40px;height:20px}"
        "</style><div id=outer><div id=inner></div></div><div id=t1></div>"
        "<div id=before></div><div id=cb><div id=t2></div></div>"
        "<div id=late></div>", NULL, NULL));
    static const AnchorBoxExpect lookup[] = {
        {"t1", 150, 20, 20, 20}, {"t2", 7, 95, 20, 20}
    };
    failures += anchor_page_expect(&page, "lookup", lookup, 2);
    CHECK(anchor_page_close(&page) == 0);
    CHECK(failures == 0);
    return 0;
}

/* One axis of a box placed against its anchor: after the anchor's far
   edge (left: anchor(right) or top: anchor(bottom)) or before its near
   one, with that axis's margin and size. */
typedef struct {
    bool after;
    int margin;
    int size;
} TacticAxis;

/* Every ordering of one, two and three try-tactic keywords, against the
   spec's definition: each keyword is a transformation of the box's
   placement (flip-block reverses the vertical side, flip-inline the
   horizontal one, flip-start swaps the axes), composed in the order
   written. The base box (left: anchor(right); top: anchor(bottom); margin
   3px left, 7px top; 40x20) is moved so that it overflows its 300x300
   containing block and the expected one fits; the eight placements all
   differ, so any other composition lands elsewhere. */
static int test_anchor_try_tactic_orders(void)
{
    puts("test: anchor try tactics compose in every written order");
    static const char *const keywords[3] = {
        "flip-block", "flip-inline", "flip-start"
    };
    static const int orders[][3] = {
        {0, -1, -1}, {1, -1, -1}, {2, -1, -1},
        {0, 1, -1}, {1, 0, -1}, {0, 2, -1}, {2, 0, -1}, {1, 2, -1},
        {2, 1, -1},
        {0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0},
        /* A repeated keyword makes the option invalid: the base box stays. */
        {0, 0, -1}, {2, 2, -1},
    };
    int failures = 0;
    for (size_t c = 0; c < sizeof(orders) / sizeof(orders[0]); c++) {
        TacticAxis h = {true, 3, 40}, v = {true, 7, 20};
        char tactic[64] = "";
        bool repeated = false;
        int seen = 0;
        for (int k = 0; k < 3 && orders[c][k] >= 0; k++) {
            int keyword = orders[c][k];
            snprintf(tactic + strlen(tactic), sizeof(tactic) - strlen(tactic),
                     "%s%s", k == 0 ? "" : " ", keywords[keyword]);
            if ((seen & (1 << keyword)) != 0) repeated = true;
            seen |= 1 << keyword;
            if (keyword == 0) v.after = !v.after;
            else if (keyword == 1) h.after = !h.after;
            else { TacticAxis swap = h; h = v; v = swap; }
        }
        if (repeated) {
            h = (TacticAxis) {true, 3, 40};
            v = (TacticAxis) {true, 7, 20};
        }
        /* The anchor (10x10): 10px of room on a side the expected box
           does not use, so the base box overflows there; when both
           placements use the same sides (flip-start alone), 35px on the
           right, enough for the transposed box only. */
        int anchor_x = !h.after ? 280 : (v.after ? 255 : 100);
        int anchor_y = !v.after ? 280 : 100;
        if (repeated) anchor_x = 255;
        char html[1024];
        snprintf(html, sizeof(html),
            "<!doctype html><style>body{margin:0}"
            "#cb{position:relative;width:300px;height:300px}"
            "#a{position:absolute;anchor-name:--a;left:%dpx;top:%dpx;"
            "width:10px;height:10px}"
            "#t{position:absolute;position-anchor:--a;left:anchor(right);"
            "top:anchor(bottom);margin:7px 0 0 3px;width:40px;height:20px;"
            "position-try-fallbacks:%s}</style>"
            "<div id=cb><div id=a></div><div id=t></div></div>",
            anchor_x, anchor_y, tactic);
        int x = h.after ? anchor_x + 10 + h.margin
                        : anchor_x - h.margin - h.size;
        int y = v.after ? anchor_y + 10 + v.margin
                        : anchor_y - v.margin - v.size;
        AnchorPage page;
        CHECK(anchor_page_open(&page, html, NULL, NULL));
        AnchorBoxExpect expected = {"t", x, y, h.size, v.size};
        failures += anchor_page_expect(&page, tactic, &expected, 1);
        CHECK(anchor_page_close(&page) == 0);
    }
    CHECK(failures == 0);
    return 0;
}

static int test_anchor_try_rule_properties(void)
{
    puts("test: a @position-try rule sets only the properties it may hold");
    /* The base box overflows to the right; --r moves it left of the anchor
       and also names padding, a border and display, which a @position-try
       body may not set, so they are dropped. */
    AnchorPage page;
    CHECK(anchor_page_open(&page,
        "<!doctype html><style>body{margin:0}"
        "#a{anchor-name:--a;margin-left:400px;width:40px;height:20px}"
        "@position-try --r{padding-left:30px;left:auto;"
        "border-left:5px solid red;right:anchor(left);display:none}"
        "#t{position:absolute;position-anchor:--a;top:anchor(bottom);"
        "left:anchor(right);width:60px;height:10px;"
        "position-try-fallbacks:--r}</style>"
        "<div id=a></div><div id=t></div>", NULL, NULL));
    static const AnchorBoxExpect expected[] = {{"t", 340, 20, 60, 10}};
    int failures = anchor_page_expect(&page, "try rule properties",
                                      expected, 1);
    CHECK(anchor_page_close(&page) == 0);
    /* A rule's values resolve against the box they are tried on: its own
       and inherited custom properties, and its font size. A rule may also
       name another default anchor. */
    static const struct {
        const char *label, *rule, *box;
        AnchorBoxExpect expected;
    } cases[] = {
        {"own var()", "left:auto;right:anchor(left);margin-right:var(--gap)",
         "--gap:15px", {"t", 325, 20, 60, 10}},
        {"inherited var()",
         "left:auto;right:anchor(left);margin-right:var(--outer)",
         "", {"t", 315, 20, 60, 10}},
        {"em", "left:auto;right:anchor(left);width:2em",
         "font-size:20px", {"t", 360, 20, 40, 10}},
        {"em sizes and margin",
         "left:auto;right:anchor(left);min-width:4em;height:2em;"
         "margin-right:1em;margin-top:0.5em",
         "font-size:20px", {"t", 300, 30, 80, 40}},
        {"rem", "left:auto;right:anchor(left);width:2rem",
         "font-size:20px", {"t", 368, 20, 32, 10}},
        {"em through var()",
         "left:auto;right:anchor(left);width:var(--wide)",
         "font-size:20px;--wide:2em", {"t", 360, 20, 40, 10}},
        {"position-anchor",
         "position-anchor:--b;left:anchor(left);top:anchor(bottom)",
         "", {"t", 100, 70, 60, 10}},
        /* position-anchor and position-area take var() like the rest; a
           reference that gives no value leaves the property initial (no
           default anchor, so anchor() takes its fallback). */
        {"position-anchor through var()",
         "position-anchor:var(--k);left:anchor(left);top:anchor(bottom)",
         "--k:--b", {"t", 100, 70, 60, 10}},
        {"position-anchor through an invalid var()",
         "position-anchor:var(--nope);left:auto;top:5px;"
         "right:anchor(left, 77px)",
         "", {"t", 343, 5, 60, 10}},
        {"position-area",
         "position-area:left;left:auto;top:auto",
         "", {"t", 340, 5, 60, 10}},
        {"position-area through var()",
         "position-area:var(--side);left:auto;top:auto",
         "--side:left", {"t", 340, 5, 60, 10}},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char html[1024];
        snprintf(html, sizeof(html),
            "<!doctype html><style>body{margin:0;--outer:25px}"
            "#a{anchor-name:--a;margin-left:400px;width:40px;height:20px}"
            "#b{anchor-name:--b;margin-left:100px;width:40px;height:50px}"
            "@position-try --r{%s}"
            "#t{position:absolute;position-anchor:--a;top:anchor(bottom);"
            "left:anchor(right);width:60px;height:10px;"
            "position-try-fallbacks:--r;%s}</style>"
            "<div id=a></div><div id=b></div><div id=t></div>",
            cases[i].rule, cases[i].box);
        CHECK(anchor_page_open(&page, html, NULL, NULL));
        char label[64];
        snprintf(label, sizeof(label), "try rule %s", cases[i].label);
        failures += anchor_page_expect(&page, label, &cases[i].expected, 1);
        CHECK(anchor_page_close(&page) == 0);
    }
    CHECK(failures == 0);
    return 0;
}

/* position-try-order sorts the options by the room each would give the
   box, and a @position-try rule's own position-area and position-anchor
   decide that room as they decide where the option puts the box. */
static int test_anchor_try_order_uses_rule_basis(void)
{
    puts("test: position-try-order measures a rule's own area and anchor");
    static const struct {
        const char *label, *base, *fallbacks;
        AnchorBoxExpect expected;
    } cases[] = {
        /* Room by width: top 480, left 400, the base (right) 40. */
        {"rule areas", "position-anchor:--a;position-area:right",
         "--lf, --up", {"t", 405, 90, 30, 10}},
        /* Right of --b there is 340, right of --a 40. */
        {"rule anchor", "position-anchor:--a;position-area:right",
         "--other", {"t", 140, 165, 30, 10}},
        /* The base names no anchor; the rule's is still measured. */
        {"rule anchor, base without one",
         "position-anchor:--zz;position-area:right",
         "--other", {"t", 140, 165, 30, 10}},
        /* And through var(). */
        {"rule area through var()",
         "position-anchor:--a;position-area:right;--side:top",
         "--lf, --var", {"t", 405, 90, 30, 10}},
    };
    int failures = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        AnchorPage page;
        char html[1024];
        snprintf(html, sizeof(html),
            "<!doctype html><style>body{margin:0}"
            "#a{anchor-name:--a;margin-top:100px;margin-left:400px;"
            "width:40px;height:20px}"
            "#b{anchor-name:--b;margin-top:40px;margin-left:100px;"
            "width:40px;height:20px}"
            "@position-try --up{position-area:top}"
            "@position-try --lf{position-area:left}"
            "@position-try --var{position-area:var(--side)}"
            "@position-try --other{position-anchor:--b}"
            "#t{position:absolute;width:30px;height:10px;%s;"
            "position-try:most-width %s}</style>"
            "<div id=a></div><div id=b></div><div id=t></div>",
            cases[i].base, cases[i].fallbacks);
        CHECK(anchor_page_open(&page, html, NULL, NULL));
        char label[64];
        snprintf(label, sizeof(label), "try order, %s", cases[i].label);
        failures += anchor_page_expect(&page, label, &cases[i].expected, 1);
        CHECK(anchor_page_close(&page) == 0);
    }
    CHECK(failures == 0);
    return 0;
}

static int test_anchor_scope_in_style_attribute(void)
{
    puts("test: anchor-scope set only in a style attribute");
    /* No rule declares anchor-scope; the style attribute of #s scopes
       --x, so #t inside it cannot see #o outside it and takes the
       fallback (7px), while #u outside the scope sees #o. */
    AnchorPage page;
    CHECK(anchor_page_open(&page,
        "<!doctype html><style>body{margin:0}"
        "#o{anchor-name:--x;width:20px;height:20px;margin-left:100px}"
        ".p{position:absolute;left:anchor(--x right, 7px);top:0;"
        "width:10px;height:10px}</style>"
        "<div id=o></div><div id=s style='anchor-scope: --x'>"
        "<div id=t class=p></div></div><div id=u class=p></div>",
        NULL, NULL));
    static const AnchorBoxExpect expected[] = {
        {"t", 7, 0, 10, 10}, {"u", 120, 0, 10, 10}
    };
    int failures = anchor_page_expect(&page, "inline anchor-scope",
                                      expected, 2);
    CHECK(anchor_page_close(&page) == 0);
    CHECK(failures == 0);
    return 0;
}

/* Past the layout depth limit, content is laid out by the text-only
   fallback. A <template> there follows its display like any element: the
   UA's display:none hides it, an author display shows a child that script
   appended to the element itself (the parser puts template children in
   its content fragment). */
static int test_fallback_template_display(void)
{
    puts("test: the depth fallback honours an author display on <template>");
    int failures = 0;
    for (int shown = 0; shown < 2; shown++) {
        char html[2048];
        size_t used = (size_t) snprintf(html, sizeof(html),
            "<!doctype html><style>body{margin:0}%s</style><body>",
            shown ? "template{display:inline}" : "");
        for (int i = 0; i < 60; i++)
            used += (size_t) snprintf(html + used, sizeof(html) - used,
                                      "<span>");
        used += (size_t) snprintf(html + used, sizeof(html) - used,
                                  "x<template id=tp></template>");
        CHECK(used < sizeof(html) - 8);
        AnchorPage page;
        memset(&page, 0, sizeof(page));
        budget_init(&page.budget, 16u * MIB);
        CHECK(budget_install_lexbor(&page.budget)
              && document_parse(&page.document, &page.budget, html,
                                strlen(html), 17));
        lxb_dom_node_t *template_node = find_id(
            lxb_dom_interface_node(page.document.html), "tp");
        lxb_dom_text_t *text = lxb_dom_document_create_text_node(
            &page.document.html->dom_document,
            (const lxb_char_t *) "TPLTEXT", 7);
        CHECK(template_node != NULL && text != NULL);
        lxb_dom_node_insert_child(template_node, lxb_dom_interface_node(text));
        CHECK(stylesheet_build(&page.sheet, &page.budget, &page.document, 480)
              && layout_build(&page.layout, &page.budget, &page.document,
                              &page.sheet, NULL, NULL, 480));
        bool painted = false;
        for (size_t i = 0; i < page.layout.count; i++) {
            const DrawCommand *command = &page.layout.commands[i];
            if (command->text != NULL && command->text_length >= 7
                && memcmp(command->text, "TPLTEXT", 7) == 0)
                painted = true;
        }
        if (painted != (shown != 0)) {
            fprintf(stderr, "fallback template: child %s with%s author "
                    "display\n", painted ? "painted" : "missing",
                    shown ? "" : "out");
            failures++;
        }
        CHECK(anchor_page_close(&page) == 0);
    }
    CHECK(failures == 0);
    return 0;
}

static int test_anchor_try_tactics(void)
{
    puts("test: anchor try tactics: flip-start details, keyword order, "
         "anchor-center and position-visibility default");
    int failures = 0;
    AnchorPage page;
    /* flip-start transposes insets, sizes and margins: the base box
       (y 70..320) overflows; the transposed one sits right of the anchor
       with its margin on the left. */
    CHECK(anchor_page_open(&page,
        "<!doctype html><style>body{margin:0}"
        "#a{anchor-name:--a;margin:40px 0 0 20px;width:40px;height:20px}"
        "#t1{position:absolute;position-anchor:--a;top:anchor(bottom);"
        "left:anchor(left);margin-top:10px;width:60px;height:250px;"
        "position-try-fallbacks:flip-start}</style>"
        "<div id=a></div><div id=t1></div>", NULL, NULL));
    static const AnchorBoxExpect transposed[] = {{"t1", 70, 40, 250, 60}};
    failures += anchor_page_expect(&page, "flip-start", transposed, 1);
    CHECK(anchor_page_close(&page) == 0);
    /* Keyword order: flip-start then flip-inline turns `left:
       anchor(right)` into `top: anchor(bottom)` and `top: anchor(top)`
       into `right: anchor(right)`; flip-inline then flip-start turns them
       into `bottom: anchor(top)` and `left: anchor(left)`. */
    CHECK(anchor_page_open(&page,
        "<!doctype html><style>body{margin:0}"
        "#a{anchor-name:--a;margin-left:250px;width:40px;height:20px}"
        "#t1{position:absolute;left:anchor(--a right);top:anchor(--a top);"
        "width:200px;height:30px;"
        "position-try-fallbacks:flip-start flip-inline}"
        "#a2{anchor-name:--b;margin:225px 0 0 220px;width:40px;height:5px}"
        "#t2{position:absolute;left:anchor(--b right);top:anchor(--b top);"
        "width:230px;height:30px;"
        "position-try-fallbacks:flip-inline flip-start}</style>"
        "<div id=a></div><div id=a2></div><div id=t1></div><div id=t2></div>",
        NULL, NULL));
    static const AnchorBoxExpect ordered[] = {
        {"t1", 260, 20, 30, 200}, {"t2", 220, 15, 30, 230}
    };
    failures += anchor_page_expect(&page, "tactic order", ordered, 2);
    CHECK(anchor_page_close(&page) == 0);
    /* anchor-center with no default anchor is center; the default
       position-visibility (anchors-visible) hides a box whose anchor is
       clipped away, and not one with no anchor at all. */
    CHECK(anchor_page_open(&page,
        "<!doctype html><style>body{margin:0}"
        "#c{position:absolute;left:0;right:0;top:0;width:40px;height:10px;"
        "justify-self:anchor-center}"
        "#clip{overflow:hidden;height:40px}"
        "#a{anchor-name:--a;margin-top:100px;width:40px;height:20px}"
        "#t1{position:absolute;position-anchor:--a;position-area:bottom;"
        "width:20px;height:20px;background:#ff0000}"
        "#t2{position:absolute;position-anchor:--missing;top:50px;"
        "left:anchor(right, 5px);width:20px;height:20px;"
        "background:#00ff00}</style>"
        "<div id=c></div><div id=clip><div id=a></div></div>"
        "<div id=t1></div><div id=t2></div>", NULL, NULL));
    static const AnchorBoxExpect centred[] = {
        {"c", 220, 0, 40, 10}, {"t2", 5, 50, 20, 20}
    };
    failures += anchor_page_expect(&page, "visibility default", centred, 2);
    size_t hidden = anchor_page_fill(&page, 0xff0000);
    size_t shown = anchor_page_fill(&page, 0x00ff00);
    if (hidden == SIZE_MAX || page.layout.commands[hidden].opacity_scale != 0
        || shown == SIZE_MAX || page.layout.commands[shown].opacity_scale == 0) {
        fprintf(stderr, "visibility default: clipped anchor's box %s, "
                "missing anchor's box %s\n",
                hidden != SIZE_MAX
                    && page.layout.commands[hidden].opacity_scale == 0
                    ? "hidden" : "painted",
                shown != SIZE_MAX
                    && page.layout.commands[shown].opacity_scale != 0
                    ? "painted" : "hidden");
        failures++;
    }
    CHECK(anchor_page_close(&page) == 0);
    CHECK(failures == 0);
    return 0;
}

/* The fixed range of the box whose first fill is `color`: where the
   viewport pins it. */
static const FixedRange *anchor_page_fixed(const AnchorPage *page,
                                           uint32_t color)
{
    size_t command = anchor_page_fill(page, color);
    for (size_t i = 0; command != SIZE_MAX && i < page->layout.fixed_count;
         i++) {
        const FixedRange *range = &page->layout.fixed_ranges[i];
        if (command >= range->command_start && command < range->command_end)
            return range;
    }
    return NULL;
}

static int test_fixed_anchor_viewport_placement(void)
{
    puts("test: a fixed box anchored to a fixed anchor overflows and pins "
         "by its viewport position");
    static const struct {
        const char *label, *html;
        bool from_bottom;
        int inset;
    } cases[] = {
        /* Above the anchor it would leave the viewport's top: the
           fallback flips it below. Its static position (the top of the
           page) fits and is not what the check is about. */
        {"flips below a fixed anchor near the top",
         "<style>#k{position:fixed;top:5px;left:10px;width:40px;height:20px;"
         "anchor-name:--k}#t{position:fixed;position-anchor:--k;"
         "bottom:anchor(top);left:anchor(left);width:60px;height:40px;"
         "background:#00ff00;position-try-fallbacks:flip-block}</style>"
         "<div id=k></div><div id=t></div>", false, 25},
        /* Its static position is below the viewport's bottom, where it
           was found in flow; below the anchor it fits. */
        {"fits below a fixed anchor from far down the page",
         "<style>#k{position:fixed;top:5px;left:10px;width:40px;height:20px;"
         "anchor-name:--k}#s{height:2000px}#t{position:fixed;"
         "position-anchor:--k;top:anchor(bottom);left:anchor(left);"
         "width:60px;height:40px;background:#00ff00;"
         "position-try-fallbacks:flip-block}</style>"
         "<div id=k></div><div id=s></div><div id=t></div>", false, 25},
        /* position-area places it in the cell above the anchor: `bottom`
           is an inset from that cell's bottom, not the viewport's. */
        {"bottom inset in a position-area cell",
         "<style>#k{position:fixed;top:100px;left:10px;width:40px;"
         "height:20px;anchor-name:--k}#t{position:fixed;position-anchor:--k;"
         "position-area:top;bottom:6px;width:60px;height:40px;"
         "background:#00ff00}</style><div id=k></div><div id=t></div>",
         false, 54},
    };
    int failures = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char html[1024];
        snprintf(html, sizeof(html),
                 "<!doctype html><style>body{margin:0}</style>%s",
                 cases[i].html);
        AnchorPage page;
        CHECK(anchor_page_open(&page, html, NULL, NULL));
        const FixedRange *range = anchor_page_fixed(&page, 0x00ff00);
        if (range == NULL || range->from_bottom != cases[i].from_bottom
            || range->inset != cases[i].inset) {
            fprintf(stderr, "fixed anchor %s: %s inset %d, want %s %d\n",
                    cases[i].label,
                    range == NULL ? "no range"
                        : range->from_bottom ? "bottom" : "top",
                    range == NULL ? 0 : range->inset,
                    cases[i].from_bottom ? "bottom" : "top", cases[i].inset);
            failures++;
        }
        CHECK(anchor_page_close(&page) == 0);
    }
    /* A fixed box that paints nothing is noted for script geometry when
       it is placed. A placement that is then discarded takes its note with
       it: here the first one leaves the viewport, and the rule that fits
       anchors the box to an in-flow anchor, where it scrolls with the
       page. */
    AnchorPage page;
    CHECK(anchor_page_open(&page,
        "<!doctype html><style>body{margin:0}"
        "#f{position:fixed;top:5px;left:10px;width:40px;height:20px;"
        "background:#00f;anchor-name:--f}"
        "#s{margin-top:100px;width:40px;height:20px;"
        "anchor-name:--s}@position-try --r{position-anchor:--s;bottom:auto;"
        "top:anchor(bottom)}#t{position:fixed;position-anchor:--f;"
        "bottom:anchor(top);left:anchor(left);width:60px;height:40px;"
        "position-try-fallbacks:--r}</style>"
        "<div id=f></div><div id=s></div><div id=t></div>", NULL, NULL));
    static const AnchorBoxExpect scrolled[] = {{"t", 0, 120, 60, 40}};
    failures += anchor_page_expect(&page, "discarded empty fixed", scrolled,
                                   1);
    if (page.layout.empty_fixed_count != 0) {
        fprintf(stderr, "discarded empty fixed: %u noted, want 0\n",
                (unsigned) page.layout.empty_fixed_count);
        failures++;
    }
    CHECK(anchor_page_close(&page) == 0);
    CHECK(failures == 0);
    return 0;
}

static int test_layout_anchor_positioning(void)
{
    /* Every case runs, so one failure does not hide the others. */
    int failures = 0;
    failures += test_root_siblings_of_body_flow() != 0;
    failures += test_positioned_paint_order() != 0;
    failures += test_anchor_refused_records() != 0;
    failures += test_anchor_many_queued_boxes() != 0;
    failures += test_anchor_queue_order() != 0;
    failures += test_anchor_inside_inline() != 0;
    failures += test_anchor_alignment_resolved_insets() != 0;
    failures += test_anchor_clip_and_opacity() != 0;
    failures += test_anchor_fallback_rollback() != 0;
    failures += test_anchor_containing_block_geometry() != 0;
    failures += test_fixed_anchor_viewport_placement() != 0;
    failures += test_anchor_try_tactics() != 0;
    failures += test_anchor_try_tactic_orders() != 0;
    failures += test_anchor_try_rule_properties() != 0;
    failures += test_anchor_try_order_uses_rule_basis() != 0;
    failures += test_fallback_template_display() != 0;
    failures += test_anchor_scope_in_style_attribute() != 0;
    CHECK(failures == 0);
    return 0;
}

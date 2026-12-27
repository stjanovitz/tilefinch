/* Boxes in the places Chromium gives them. Each page numbers the elements it
   checks: `boxes[i]` is x, y, width and height of the element `b<i>`. */
static int check_flow_boxes(Budget *budget, const char *html,
                            const int (*boxes)[4], size_t count)
{
    TextLinesPage page;
    CHECK(text_lines_open(&page, budget, html, 41));
    bool same = true;
    for (size_t i = 0; i < count; i++) {
        char id[8];
        snprintf(id, sizeof(id), "b%zu", i);
        const LayoutNodeBox *box = text_lines_box(&page, id);
        if (box != NULL && box->x == boxes[i][0] && box->y == boxes[i][1]
            && box->width == boxes[i][2] && box->height == boxes[i][3])
            continue;
        same = false;
        fprintf(stderr, "%s: %d,%d %dx%d, want %d,%d %dx%d\n", id,
                box == NULL ? -1 : box->x, box == NULL ? -1 : box->y,
                box == NULL ? -1 : box->width, box == NULL ? -1 : box->height,
                boxes[i][0], boxes[i][1], boxes[i][2], boxes[i][3]);
    }
    text_lines_close(&page);
    CHECK(same);
    CHECK(budget->current == 0);
    return 0;
}

/* A relatively positioned inline box places its absolute descendants: by its
   border and padding, over several lines and through a block inside it. */
static int test_inline_containing_blocks(Budget *budget)
{
    static const int boxes[][4] = {
        {43, 0, 10, 10},
        {23, 0, 15, 10},
        {110, 30, 10, 10},
        {110, 30, 5, 10},
        {10, 80, 10, 10},
        {20, 80, 10, 10},
        {180, 110, 10, 10},
        {35, 140, 10, 10},
        {20, 170, 10, 10},
        {50, 170, 10, 10}
    };
    return check_flow_boxes(budget,
        "<!doctype html>"
        "<style>body{margin:0;font:10px/20px sans-serif}p{margin:0 "
        "0 10px;width:200px;height:20px}i,u{display:inline-block;wi"
        "dth:20px;height:20px;vertical-align:top}b{position:absolut"
        "e;width:10px;height:10px}a,.r{position:relative}</style>"
        "<p><i></i>"
        "<a style=\"padding:0 5px;border:0 solid;border-width:0 3px\""
        "><i></i><b id=b0 style=\"right:0\"></b>"
        "<b id=b1 style=\"left:0;width:50%\"></b></a></p>"
        "<p style=\"text-align:center\"><a><i></i>"
        "<b id=b2 style=\"left:100%\"></b><b id=b3 style=\"width:25%\">"
        "</b></a></p><p style=\"width:50px;height:40px\"><i></i><a>"
        "<i></i><i></i><b id=b4 style=\"right:0\"></b>"
        "<b id=b5 style=\"left:0\"></b></a></p><p dir=rtl><a><i></i>"
        "<b id=b6 style=\"left:0\"></b></a></p><p><i></i><a><u>"
        "<b id=b7 style=\"right:-5px\"></b></u></a></p><p><i></i>"
        "<a class=r><span class=r><i></i><b id=b8 style=\"left:0\">"
        "</b></span><i></i><b id=b9 style=\"right:0\"></b></a></p>",
        boxes, sizeof(boxes) / sizeof(boxes[0]));
}

/* Any number of floats share a row, and the lines beside the first of them
   stay beside it. */
static int test_many_floats(Budget *budget)
{
    static const int boxes[][4] = {
        {0, 0, 200, 20},
        {180, 0, 20, 10},
        {20, 10, 20, 10},
        {0, 30, 200, 20},
        {120, 40, 20, 10},
        {120, 30, 5, 10},
        {0, 60, 200, 22},
        {180, 60, 20, 10},
        {140, 70, 30, 12}
    };
    return check_flow_boxes(budget,
        "<!doctype html>"
        "<style>body{margin:0;font:10px/10px sans-serif;width:480px"
        "}div{display:flow-root;width:200px;margin-bottom:10px}i{fl"
        "oat:left;width:20px;height:10px}u{float:right;width:30px;h"
        "eight:12px}q{display:inline-block;width:5px;height:10px;ve"
        "rtical-align:top}</style><div id=b0><i></i><i></i><i></i>"
        "<i></i><i></i><i></i><i></i><i></i><i></i><i id=b1></i><i>"
        "</i><i id=b2></i></div><div id=b3><i style=\"width:120px\">"
        "</i><i style=\"width:120px\"></i><i id=b4></i><q id=b5></q>"
        "</div><div id=b6><p style=\"margin:0\"><i></i><i></i><i></i>"
        "<i></i><i></i></p><i></i><i></i><i></i><i></i><i id=b7>"
        "</i><p style=\"margin:0\"><u></u><u id=b8></u></p></div>",
        boxes, sizeof(boxes) / sizeof(boxes[0]));
}

/* An absolutely positioned box shrinks to the room its inset or automatic
   position leaves, and self alignment places it between two insets. */
static int test_positioned_room(Budget *budget)
{
    static const int boxes[][4] = {
        {100, 0, 100, 20},
        {0, 70, 80, 20},
        {190, 140, 40, 10},
        {80, 225, 40, 10},
        {170, 210, 20, 5},
        {80, 275, 40, 10},
        {0, 290, 40, 10}
    };
    return check_flow_boxes(budget,
        "<!doctype html>"
        "<style>body{margin:0;font:10px/10px sans-serif}div{positio"
        "n:relative;width:200px;height:60px;margin-bottom:10px}p{po"
        "sition:absolute;margin:0}i{display:inline-block;width:40px"
        ";height:10px;vertical-align:top}</style><div>"
        "<p id=b0 style=\"left:50%\"><i></i><i></i><i></i></p></div>"
        "<div style=\"width:50px\"><p id=b1 style=\"right:-30px\"><i>"
        "</i><i></i><i></i></p></div><div>"
        "<p id=b2 style=\"left:190px\"><i></i></p></div>"
        "<div style=\"height:40px\">"
        "<p id=b3 style=\"inset:0;place-self:center\"><i></i></p>"
        "<p id=b4 style=\"inset:0 10px;justify-self:end;height:5px;w"
        "idth:20px\"></p></div>"
        "<div style=\"height:40px;display:grid;place-items:center\">"
        "<p id=b5><i></i></p><p id=b6 style=\"place-self:end start\">"
        "<i></i></p></div>",
        boxes, sizeof(boxes) / sizeof(boxes[0]));
}

/* A float as wide as its container is not part of its height, and a block after it starts beside it. */
static int test_wide_float_ends(Budget *budget)
{
    static const int boxes[][4] = {
        {0, 0, 200, 0},
        {0, 0, 200, 20},
        {0, 0, 300, 5},
        {0, 55, 200, 7},
        {0, 55, 200, 0},
        {0, 55, 200, 7},
        {0, 75, 200, 20},
        {0, 75, 200, 20},
        {0, 75, 50, 20},
        {150, 75, 50, 20}
    };
    return check_flow_boxes(budget,
        "<!DOCTYPE html>"
        "<style>body{margin:0;width:300px}.o{width:200px}.f{float:l"
        "eft;width:200px;height:20px}</style><div id=b0 class=o>"
        "<div id=b1 class=f></div></div>"
        "<div id=b2 style=\"height:5px\"></div>"
        "<div id=b3 class=o style=\"margin-top:50px\"><div class=f>"
        "</div><div id=b4></div><div id=b5 style=\"height:7px\">"
        "</div></div>"
        "<div id=b6 style=\"overflow:hidden;width:200px\">"
        "<div id=b7 class=f></div>"
        "<div id=b8 class=f style=\"width:50px;margin-left:-100%\">"
        "</div>"
        "<div id=b9 class=f style=\"width:50px;margin-left:-50px\">"
        "</div></div>",
        boxes, sizeof(boxes) / sizeof(boxes[0]));
}

/* Every margin that meets at an edge counts, and a minimum height keeps the last one in. */
static int test_margin_sets(Budget *budget)
{
    static const int boxes[][4] = {
        {0, 20, 300, 10},
        {0, 30, 300, 10},
        {0, 40, 300, 40},
        {0, 100, 300, 10},
        {0, 110, 300, 30},
        {0, 120, 300, 10}
    };
    return check_flow_boxes(budget,
        "<!DOCTYPE html>"
        "<style>body{margin:0;width:300px}.h{height:10px}.o{overflo"
        "w:hidden}</style><div class=o><div class=h></div>"
        "<div style=\"margin:20px 0 -10px\"></div><div id=b0 class=h>"
        "</div></div><div class=o>"
        "<div class=h style=\"margin-bottom:-5px\"></div>"
        "<div style=\"margin:20px 0 -30px\"></div>"
        "<div id=b1 class=h style=\"margin-top:10px\"></div></div>"
        "<div class=o><div id=b2 style=\"min-height:40px\">"
        "<div class=h style=\"margin-bottom:10px\"></div></div>"
        "<div id=b3 class=h style=\"margin-top:20px\"></div></div>"
        "<fieldset id=b4 style=\"margin:0;padding:0;border:0\">"
        "<div id=b5 class=h style=\"margin:10px 0\"></div></fieldset>",
        boxes, sizeof(boxes) / sizeof(boxes[0]));
}

/* A list indents at the start of its own direction, and the start inset of a relative box wins. */
static int test_start_side_defaults(Budget *budget)
{
    static const int boxes[][4] = {
        {0, 0, 260, 10},
        {0, 10, 260, 10},
        {40, 20, 260, 10},
        {-9, 30, 300, 10}
    };
    return check_flow_boxes(budget,
        "<!DOCTYPE html>"
        "<style>body{margin:0;width:300px}ul,li,dl,dd{margin-top:0;"
        "margin-bottom:0}li,dt,dd{height:10px;display:block}"
        "</style><ul dir=rtl><li id=b0></ul>"
        "<ul style=\"direction:rtl\"><li id=b1></ul><div dir=rtl>"
        "<ul dir=ltr><li id=b2></ul>"
        "<p id=b3 style=\"margin:0;position:relative;left:3px;right:"
        "9px;height:10px\"></p></div>",
        boxes, sizeof(boxes) / sizeof(boxes[0]));
}

/* Captions lie outside the border of their table, above or below it, and a legend sits on the top border of its fieldset, never as a flex item. */
static int test_caption_and_legend(Budget *budget)
{
    static const int boxes[][4] = {
        {0, 0, 42, 22},
        {0, 0, 42, 10},
        {1, 11, 40, 10},
        {0, 27, 42, 22},
        {0, 39, 42, 10},
        {1, 28, 40, 10},
        {0, 54, 118, 44},
        {9, 54, 30, 20},
        {9, 79, 10, 10},
        {0, 103, 118, 44},
        {79, 103, 30, 20},
        {9, 128, 10, 10},
        {19, 128, 10, 10},
        {0, 152, 118, 28},
        {9, 153, 30, 2},
        {9, 161, 10, 10}
    };
    return check_flow_boxes(budget,
        "<!DOCTYPE html>"
        "<style>body{margin:0;font:10px/10px Ahem}table{border:1px "
        "solid;border-spacing:0;margin-bottom:5px}td{padding:0;widt"
        "h:40px;height:10px}caption{height:10px}fieldset{margin:0 0"
        " 5px;padding:5px;border:4px solid;width:100px}legend{paddi"
        "ng:0;width:30px;height:20px}p{margin:0;height:10px;width:1"
        "0px}</style><table id=b0><caption id=b1></caption><tr>"
        "<td id=b2></table>"
        "<table id=b3 style=\"caption-side:bottom\"><caption id=b4>"
        "</caption><tr><td id=b5></table><fieldset id=b6>"
        "<legend id=b7></legend><p id=b8></p></fieldset>"
        "<fieldset id=b9 style=\"display:flex\">"
        "<legend id=b10 align=right></legend><p id=b11></p>"
        "<p id=b12></p></fieldset><fieldset id=b13>"
        "<legend id=b14 style=\"height:2px\"></legend><p id=b15></p>"
        "</fieldset>",
        boxes, sizeof(boxes) / sizeof(boxes[0]));
}

/* Shrink-to-fit does not go below what the content needs, except for what a percentage maximum can shrink. */
static int test_shrink_to_fit_floor(Budget *budget)
{
    static const int boxes[][4] = {
        {0, 0, 100, 10},
        {0, 12, 100, 10},
        {0, 24, 60, 10},
        {0, 36, 60, 10},
        {0, 48, 100, 10},
        {0, 60, 100, 10},
        {0, 72, 100, 10}
    };
    return check_flow_boxes(budget,
        "<!DOCTYPE html>"
        "<style>body{margin:0}.w{width:60px;height:12px;overflow:hi"
        "dden;font-size:0;line-height:0}.i{display:inline-block}.f{"
        "float:left}p{margin:0;width:100px;height:10px}canvas{heigh"
        "t:10px}</style><div class=w><div id=b0 class=i><p></p>"
        "</div></div><div class=w><div id=b1 class=f><p></p></div>"
        "</div><div class=w>"
        "<div id=b2 class=i style=\"max-width:100%\"><p></p></div>"
        "</div><div class=w><div id=b3 class=f>"
        "<canvas width=100 height=10 style=\"max-width:100%\">"
        "</canvas></div></div><div class=w><div id=b4 class=f>"
        "<canvas width=100 height=10></canvas></div></div>"
        "<div class=w><div id=b5 style=\"min-width:min-content\"><p>"
        "</p></div></div><div class=w>"
        "<fieldset id=b6 style=\"margin:0;border:0;padding:0\"><p>"
        "</p></fieldset></div>",
        boxes, sizeof(boxes) / sizeof(boxes[0]));
}

/* What the default sheet and the old attributes give, as Chromium computes
   it. */
static int test_default_sheet_values(Budget *budget)
{
    static const struct {
        int size, mode, top, left;
        uint32_t color;
        int opacity;
    } wanted[] = {
        {13, WHITE_SPACE_NORMAL, 0, 0, 0, 255},
        {20, WHITE_SPACE_NORMAL, 0, 0, 0, 255},
        {16, WHITE_SPACE_NORMAL, 0, 0, 0, 255},
        {13, WHITE_SPACE_PRE, 0, 0, 0, 255},
        {24, WHITE_SPACE_NORMAL, 0, 0, 0, 255},
        {13, WHITE_SPACE_NORMAL, 0, 0, 0, 255},
        {16, WHITE_SPACE_NOWRAP, 0, 0, 0, 255},
        {13, WHITE_SPACE_NORMAL, 2, 0, 0x545454, 255},
        {13, WHITE_SPACE_NORMAL, 2, 0, 0x101010, 255},
        {13, WHITE_SPACE_NORMAL, 1, 0, 0x808080, 179},
        {13, WHITE_SPACE_NORMAL, 2, 0, 0, 255},
        {16, WHITE_SPACE_NORMAL, 3, 4, 0, 255},
        {16, WHITE_SPACE_NORMAL, 1, 0, 0, 255},
        {16, WHITE_SPACE_NOWRAP, 1, 0, 0, 255},
        {16, WHITE_SPACE_NORMAL, 2, 0, 0, 255},
    };
    TextLinesPage page;
    CHECK(text_lines_open(&page, budget,
        "<!DOCTYPE html><code id=b0>a</code>"
        "<code id=b1 style='font-size:20px'>a</code>"
        "<code id=b2 style='font-family:serif'>a</code><pre id=b3>a</pre>"
        "<font size=5 id=b4>a</font><font size=-1 id=b5>a</font>"
        "<nobr id=b6>a</nobr><input id=b7 disabled>"
        "<button id=b8 disabled>a</button><fieldset disabled>"
        "<select id=b9><option>a</select></fieldset><fieldset disabled>"
        "<legend><input id=b10></legend></fieldset>"
        "<img id=b11 border=3 hspace=4 vspace=5>"
        "<table rules=rows frame=box id=b12><tr><td id=b13 nowrap>a</table>"
        "<iframe id=b14></iframe><table id=t border=4 bordercolor=red><tr>"
        "<td id=u>a</table><table id=v border=0 bordercolor=red><tr>"
        "<td id=w>a</table><table id=x bordercolor=red frame=hsides><tr>"
        "<td id=y>a</table><table rules=rows id=z bordercolor=red><tr>"
        "<td>a</table>", 42));
    bool same = true;
    for (size_t i = 0; i < sizeof(wanted) / sizeof(wanted[0]); i++) {
        char id[8];
        snprintf(id, sizeof(id), "b%zu", i);
        lxb_dom_node_t *node = find_id(
            lxb_dom_interface_node(page.document.html), id);
        ComputedStyle style = style_for_node(&page.sheet, node, NULL);
        if (node != NULL && style.font_size == wanted[i].size
            && (int) style.white_space_mode == wanted[i].mode
            && style.border.top == wanted[i].top
            && style.margin.left == wanted[i].left
            && style.color == wanted[i].color
            && style.opacity == wanted[i].opacity) continue;
        same = false;
        fprintf(stderr, "%s: %d %d %d %d %06x %d\n", id, style.font_size,
                (int) style.white_space_mode, style.border.top,
                style.margin.left, (unsigned) style.color,
                (int) style.opacity);
    }
    for (unsigned i = 0; i < 2; i++) {
        lxb_dom_node_t *node = find_id(
            lxb_dom_interface_node(page.document.html), i == 0 ? "t" : "u");
        ComputedStyle style = style_for_node(&page.sheet, node, NULL);
        uint8_t alpha = 0;
        same = same && style.border.top == (i == 0 ? 4 : 1)
            && stylesheet_border_color(&page.sheet, &style,
                                       STYLE_BORDER_TOP, &alpha) == 0xff0000;
    }
    /* The colour of a border the table does not have draws nothing. */
    for (const char *id = "vwyz"; *id != 0; id++) {
        const char name[2] = {*id, 0};
        ComputedStyle style = style_for_node(
            &page.sheet, find_id(lxb_dom_interface_node(page.document.html),
                                 name), NULL);
        same = same && computed_style_border_line(&style, STYLE_BORDER_TOP)
            == STYLE_BORDER_NONE;
    }
    text_lines_close(&page);
    CHECK(same);
    CHECK(budget->current == 0);
    return 0;
}

/* A width or height of zero is a size: the picture keeps the rest of its box and paints nothing. */
static int test_zero_sizes(Budget *budget)
{
    static const int boxes[][4] = {
        {0, 0, 0, 0},
        {0, 0, 0, 0},
        {0, 0, 0, 9},
        {0, 0, 9, 0},
        {9, 0, 4, 4},
        {13, 0, 4, 4},
        {17, 0, 5, 5}
    };
    return check_flow_boxes(budget,
        "<!DOCTYPE html>"
        "<style>body{margin:0;width:300px;font-size:0;line-height:0"
        "}canvas{vertical-align:top}</style>"
        "<canvas id=b0 width=10 height=10 style=\"width:0\"></canvas>"
        "<canvas id=b1 width=10 height=10 style=\"height:0\">"
        "</canvas>"
        "<canvas id=b2 width=10 height=10 style=\"width:0;height:9px"
        "\"></canvas>"
        "<canvas id=b3 width=10 height=10 style=\"width:9px;height:0"
        "\"></canvas>"
        "<canvas id=b4 width=10 height=10 style=\"width:0;border:2px"
        " solid\"></canvas><iframe id=b5 width=0 height=0></iframe>"
        "<canvas id=b6 width=5 height=5></canvas>",
        boxes, sizeof(boxes) / sizeof(boxes[0]));
}

/* The width and height of a canvas are those of its bitmap: styles that set one keep its ratio. */
static int test_canvas_ratio(Budget *budget)
{
    static const int boxes[][4] = {
        {0, 0, 200, 100},
        {0, 100, 300, 150},
        {0, 250, 40, 20},
        {0, 270, 300, 25},
        {0, 295, 60, 150}
    };
    return check_flow_boxes(budget,
        "<!DOCTYPE html>"
        "<style>body{margin:0;width:300px;font-size:0;line-height:0"
        "}canvas{vertical-align:top}</style>"
        "<canvas id=b0 width=100 height=50 style=\"width:200px\">"
        "</canvas>"
        "<canvas id=b1 width=100 height=50 style=\"display:block;wid"
        "th:100%\"></canvas>"
        "<canvas id=b2 width=100 height=50 style=\"height:20px\">"
        "</canvas>"
        "<canvas id=b3 width=600 height=50 style=\"max-width:100%\">"
        "</canvas><canvas id=b4 width=60></canvas>",
        boxes, sizeof(boxes) / sizeof(boxes[0]));
}

/* The last margin inside a column item is part of the height the item may shrink to. */
static int test_column_item_margins(Budget *budget)
{
    static const int boxes[][4] = {
        {0, 0, 300, 124},
        {0, 124, 300, 0},
        {0, 100, 300, 72},
        {0, 100, 300, 52},
        {0, 152, 300, 20}
    };
    return check_flow_boxes(budget,
        "<!DOCTYPE html>"
        "<style>body{margin:0;width:300px}.c{display:flex;flex-dire"
        "ction:column}p{margin:16px 0;height:20px}i{display:block;h"
        "eight:20px}</style><div class=c style=\"height:100px\">"
        "<div id=b0 style=\"flex-basis:100%\"><p></p><p></p><p></p>"
        "</div><i id=b1></i></div><div class=c id=b2>"
        "<div id=b3 style=\"flex:1 1 0\"><p></p></div><i id=b4></i>"
        "</div>",
        boxes, sizeof(boxes) / sizeof(boxes[0]));
}

/* Justified text divides the room of a line it wrapped among the spaces; the last line follows text-align-last. */
static int test_justified_lines(Budget *budget)
{
    static const int boxes[][4] = {
        {0, 0, 20, 20},
        {40, 0, 20, 20},
        {80, 0, 20, 20},
        {0, 20, 90, 20},
        {0, 40, 20, 20},
        {5, 60, 90, 20},
        {0, 80, 20, 20},
        {80, 80, 20, 20},
        {0, 120, 20, 20},
        {0, 140, 20, 20},
        {80, 160, 20, 20},
        {0, 160, 20, 20},
        {10, 180, 90, 20},
        {80, 200, 20, 20}
    };
    return check_flow_boxes(budget,
        "<!DOCTYPE html>"
        "<style>body{margin:0;width:300px;font:10px/20px sans-serif"
        "}p{margin:0;width:100px;height:40px;text-align:justify}i{d"
        "isplay:inline-block;vertical-align:top;width:20px;height:2"
        "0px}.w{width:90px}</style><p><i id=b0></i> <i id=b1></i> "
        "<i id=b2></i> <i class=w id=b3></i></p>"
        "<p style=\"text-align-last:center\"><i id=b4></i> "
        "<i id=b5 class=w></i></p>"
        "<p style=\"text-align-last:justify\"><i id=b6></i> <i id=b7>"
        "</i></p><p><i id=b8></i> <br><i id=b9></i></p><p dir=rtl>"
        "<i id=b10></i> <i id=b11></i> <i class=w id=b12></i></p>"
        "<p style=\"text-align:right\"><i id=b13></i></p>",
        boxes, sizeof(boxes) / sizeof(boxes[0]));
}

/* A line that ends inside an inline box, by a preserved line break or a br, parts what stands before the box from what comes after it, in the width as in the flow. */
static int test_lines_in_inline_boxes(Budget *budget)
{
    static const int boxes[][4] = {
        {0, 0, 230, 20},
        {0, 20, 120, 40},
        {0, 60, 85, 40},
        {0, 100, 0, 0},
        {0, 100, 0, 0}
    };
    return check_flow_boxes(budget,
        "<!DOCTYPE html>"
        "<style>body{margin:0;width:300px;font:10px/20px sans-serif"
        "}p{margin:0;float:left;clear:left}i{display:inline-block;v"
        "ertical-align:top;height:20px;width:40px}b{white-space:pre"
        "}u{white-space:nowrap}</style><p id=b0><i></i><b><i></i>"
        "<i style=\"width:70px\"></i><i></i></b><i></i></p><p id=b1>"
        "<i></i><u><i></i><br><i style=\"width:70px\"></i></u>"
        "<i style=\"width:50px\"></i></p><p id=b2 style=\"width:85px\">"
        "<i></i><b><i></i><i style=\"width:80px\"></i></b></p>"
        "<p style=\"clear:left\" id=b3><span id=b4></span></p>",
        boxes, sizeof(boxes) / sizeof(boxes[0]));
}

/* Text of a block that never wraps stays beside a float it does not fit; an inline box that does not wrap goes below it. The margin after the last block counts beside a float too. */
static int test_unwrapped_beside_floats(Budget *budget)
{
    static const int boxes[][4] = {
        {70, 0, 40, 20},
        {110, 0, 40, 20},
        {100, 50, 40, 20},
        {0, 150, 40, 20},
        {40, 150, 40, 20},
        {0, 170, 300, 29}
    };
    return check_flow_boxes(budget,
        "<!DOCTYPE html>"
        "<style>body{margin:0;width:300px;font:10px/20px sans-serif"
        "}p{margin:0;width:100px;clear:both}b{float:left;width:70px"
        ";height:50px}i{display:inline-block;vertical-align:top;hei"
        "ght:20px;width:40px}.n{white-space:nowrap}div{display:flow"
        "-root}</style><p class=n><b></b><i id=b0></i><i id=b1></i>"
        "</p><p class=n><b style=\"width:100px\"></b><i id=b2></i>"
        "</p><p><b></b><span class=n><i id=b3></i><i id=b4></i>"
        "</span></p><div id=b5><b style=\"height:25px\"></b>"
        "<p style=\"clear:none;margin-bottom:9px;height:20px\"></p>"
        "</div>",
        boxes, sizeof(boxes) / sizeof(boxes[0]));
}

/* Color and file fields are drawn as a swatch and as a button with a name;
   accent-color fills what is checked or filled, and a light one turns the
   mark dark. */
static int test_input_parts(Budget *budget)
{
    TextLinesPage page;
    CHECK(text_lines_open(&page, budget,
        "<!DOCTYPE html><style>div{accent-color:#ffa500}#c{accent-color:auto}"
        "</style><input id=a type=color value=#123456>"
        "<input type=file multiple style='width:400px'>"
        "<input style='text-align:right;width:50px' value=7><div><input type=checkbox checked>"
        "<progress value=.5></progress><input id=c type=checkbox checked>"
        "</div>", 43));
    bool swatch = false, button = false, name = false, value = false,
        dark = false, light = false;
    int filled = 0;
    for (size_t i = 0; i < page.layout.count; i++) {
        const DrawCommand *at = &page.layout.commands[i];
        if (at->type == DRAW_FILL_RECT) {
            swatch = swatch || (at->color == 0x123456
                                && at->width == 44 && at->height == 15);
            filled += at->color == 0xffa500;
            dark = dark || (at->color == 0 && at->width <= 2);
            light = light || (at->color == 0xffffff && at->width <= 2);
        } else if (at->type == DRAW_TEXT) {
            button = button || (at->text_length == 12
                && memcmp(at->text, "Choose Files", 12) == 0);
            name = name || (at->text_length == 14
                && memcmp(at->text, "No file chosen", 14) == 0);
            value = value || (at->text_length == 1 && at->text[0] == '7');
        }
    }
    const LayoutNodeBox *box = text_lines_box(&page, "a");
    bool sized = box != NULL && box->width == 50 && box->height == 27;
    text_lines_close(&page);
    CHECK(swatch && sized);
    CHECK(button && name);
    CHECK(value);
    CHECK(filled == 2 && dark && light);
    CHECK(budget->current == 0);
    return 0;
}

static int test_flow_boxes(Budget *budget)
{
    CHECK(test_inline_containing_blocks(budget) == 0);
    CHECK(test_many_floats(budget) == 0);
    CHECK(test_positioned_room(budget) == 0);
    CHECK(test_wide_float_ends(budget) == 0);
    CHECK(test_margin_sets(budget) == 0);
    CHECK(test_start_side_defaults(budget) == 0);
    CHECK(test_caption_and_legend(budget) == 0);
    CHECK(test_shrink_to_fit_floor(budget) == 0);
    CHECK(test_default_sheet_values(budget) == 0);
    CHECK(test_input_parts(budget) == 0);
    CHECK(test_zero_sizes(budget) == 0);
    CHECK(test_canvas_ratio(budget) == 0);
    CHECK(test_column_item_margins(budget) == 0);
    CHECK(test_justified_lines(budget) == 0);
    CHECK(test_lines_in_inline_boxes(budget) == 0);
    CHECK(test_unwrapped_beside_floats(budget) == 0);
    return 0;
}

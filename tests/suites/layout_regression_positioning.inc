    {
        const char page[] = "<!doctype html><style>body{margin:0}</style>"
            "<div id=row style='display:flex'><div>"
            "<div style='height:10px;width:50px'></div>"
            "<div style='float:right;position:relative;top:-10px;"
            "width:1px;height:15px'></div></div></div>";
        PocDocument doc;
        Stylesheet sheet;
        LayoutDocument layout;
        CHECK(document_parse(&doc, &budget, page, sizeof(page)-1, 41)
              && stylesheet_build(&sheet, &budget, &doc, 480)
              && layout_build(&layout, &budget, &doc, &sheet, NULL, NULL, 480));
        const LayoutNodeBox *row = layout_box_for_node(&layout,
            find_id(lxb_dom_interface_node(doc.html), "row"));
        CHECK(row && row->height == 25);
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&doc);
    }
    puts("test: root cascade and definite percentage heights");
    static const char root_height_page[] =
        "<!doctype html><style>"
        "html{height:100%;color:#123456}body{height:100%;margin:0;padding:0}"
        "#shell{height:100%;display:flex;flex-direction:column;justify-content:center}"
        "#half{height:100%;max-height:50%;display:flex;flex-direction:column;justify-content:center}"
        "#quarter{min-height:50%}#bounded-width{width:100%;min-width:25%;max-width:50%}"
        "</style><body><div id=shell><div id=half><div id=quarter>"
        "<div id=bounded-width>ROOT</div></div></div></div></body>";
    PocDocument root_height_document;
    Stylesheet root_height_sheet;
    LayoutDocument root_height_layout;
    CHECK(document_parse(&root_height_document, &budget, root_height_page,
                         strlen(root_height_page), 41)
          && stylesheet_build(&root_height_sheet, &budget,
                              &root_height_document, 480)
          && layout_build(&root_height_layout, &budget,
                          &root_height_document, &root_height_sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root_body = document_body_node(&root_height_document);
    lxb_dom_node_t *root_html = root_body == NULL ? NULL : root_body->parent;
    lxb_dom_node_t *root_shell = find_id(
        lxb_dom_interface_node(root_height_document.html), "shell");
    lxb_dom_node_t *root_half = find_id(
        lxb_dom_interface_node(root_height_document.html), "half");
    lxb_dom_node_t *root_quarter = find_id(
        lxb_dom_interface_node(root_height_document.html), "quarter");
    lxb_dom_node_t *bounded_width = find_id(
        lxb_dom_interface_node(root_height_document.html), "bounded-width");
    CHECK(root_html != NULL && root_body != NULL && root_shell != NULL
          && root_half != NULL && root_quarter != NULL
          && bounded_width != NULL);
    ComputedStyle root_html_style = style_for_node(
        &root_height_sheet, root_html, NULL);
    ComputedStyle root_body_style = style_for_node(
        &root_height_sheet, root_body, &root_html_style);
    ComputedStyle root_shell_style = style_for_node(
        &root_height_sheet, root_shell, &root_body_style);
    ComputedStyle root_half_style = style_for_node(
        &root_height_sheet, root_half, &root_shell_style);
    ComputedStyle root_quarter_style = style_for_node(
        &root_height_sheet, root_quarter, &root_half_style);
    ComputedStyle bounded_width_style = style_for_node(
        &root_height_sheet, bounded_width, &root_quarter_style);
    CHECK(root_html_style.color == 0x123456
          && root_body_style.color == 0x123456
          && root_shell_style.color == 0x123456
          && root_half_style.max_height_percent
          && root_half_style.max_height == 50
          && root_quarter_style.min_height_percent
          && root_quarter_style.min_height == 50
          && bounded_width_style.min_width_percent
          && bounded_width_style.min_width == 25
          && bounded_width_style.max_width_percent
          && bounded_width_style.max_width == 50);
    const LayoutNodeBox *root_shell_box = layout_box_for_node(
        &root_height_layout, root_shell);
    const LayoutNodeBox *root_half_box = layout_box_for_node(
        &root_height_layout, root_half);
    const LayoutNodeBox *root_quarter_box = layout_box_for_node(
        &root_height_layout, root_quarter);
    const LayoutNodeBox *bounded_width_box = layout_box_for_node(
        &root_height_layout, bounded_width);
    CHECK(root_shell_box != NULL && root_half_box != NULL
          && root_quarter_box != NULL && bounded_width_box != NULL
          && root_shell_box->height == 272
          && root_half_box->height == 136
          && root_half_box->y == root_shell_box->y + 68
          && root_quarter_box->height == 68
          && root_quarter_box->y == root_half_box->y + 34
          && bounded_width_box->width == 240
          && root_height_layout.height == 272);
    layout_destroy(&root_height_layout);
    stylesheet_destroy(&root_height_sheet);
    document_destroy(&root_height_document);
    CHECK(budget.current == 0);

    puts("test: auto root height does not make descendant percentages definite");
    {
        static const char page[] =
            "<!doctype html><style>body{margin:0;height:100%}"
            "#shell{height:100%;display:flex;flex-direction:column}"
            "#main{height:100%;margin-top:40px}"
            "#results{height:100%;min-height:30px;display:flex;flex-direction:column}"
            "#clip{overflow:hidden;display:flex;flex-direction:column;flex:1}"
            "#list{height:1200px;flex-shrink:0}</style>"
            "<div id=shell><main id=main><div id=results><div id=clip>"
            "<div id=list>LISTINGS</div></div></div></main></div>";
        PocDocument document = {0}; Stylesheet sheet = {0}; LayoutDocument layout = {0};
        CHECK(document_parse(&document, &budget, page, sizeof(page) - 1u, 41)
            && stylesheet_build(&sheet, &budget, &document, 480)
            && layout_build(&layout, &budget, &document, &sheet, NULL, NULL, 480));
        const LayoutNodeBox *clip = layout_box_for_node(&layout,
            find_id(lxb_dom_interface_node(document.html), "clip"));
        const LayoutNodeBox *list = layout_box_for_node(&layout,
            find_id(lxb_dom_interface_node(document.html), "list"));
        if (!clip || !list || clip->height != 1200 || layout.height < 1240)
            fprintf(stderr, "auto root: clip=%d list=%d document=%d\n",
                clip ? clip->height : -1, list ? list->height : -1, layout.height);
        CHECK(clip && list && clip->height == 1200 && list->height == 1200
            && layout.height >= 1240);
        layout_destroy(&layout); stylesheet_destroy(&sheet); document_destroy(&document);
        CHECK(budget.current == 0);
    }

    puts("test: inline ancestry preserves a definite percentage-height basis");
    {
        static const char page[] =
            "<!doctype html><style>body{margin:0}"
            ".host{height:60px;width:200px}figure{margin:0;height:100%}"
            "#fill{display:block;height:100%}#atomic{display:inline-block;height:50%;width:10px}"
            "#auto{height:auto}#auto figure{height:100%}"
            "</style><body><div class=host><a href=#end><figure id=block>"
            "<span id=fill></span></figure></a></div>"
            "<div class=host><span><i id=atomic></i></span></div>"
            "<div id=auto><a><figure id=indefinite><div style='height:12px'></div>"
            "</figure></a></div><p id=end>End</p></body>";
        PocDocument document = {0};
        Stylesheet sheet = {0};
        LayoutDocument layout = {0};
        CHECK(document_parse(&document, &budget, page, sizeof(page) - 1u, 41)
              && stylesheet_build(&sheet, &budget, &document, 480)
              && layout_build(&layout, &budget, &document, &sheet,
                              NULL, NULL, 480));
        static const char *const ids[] = {"block", "fill", "atomic", "indefinite"};
        static const int heights[] = {60, 60, 30, 12};
        for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
            const LayoutNodeBox *box = layout_box_for_node(&layout,
                find_id(lxb_dom_interface_node(document.html), ids[i]));
            if (box == NULL || box->height != heights[i])
                fprintf(stderr, "inline percentage height %s=%d expected=%d\n",
                        ids[i], box == NULL ? -1 : box->height, heights[i]);
            CHECK(box != NULL && box->height == heights[i]);
        }
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&document);
        CHECK(budget.current == 0);
    }

    puts("test: visible root overflow extends the document scroller");
    static const char root_overflow_page[] =
        "<!doctype html><style>html,body{height:100%;margin:0;padding:0}"
        "#tail{height:640px;background:#123456}</style>"
        "<body><main id=tail>ROOT OVERFLOW</main></body>";
    PocDocument root_overflow_document;
    Stylesheet root_overflow_sheet;
    LayoutDocument root_overflow_layout;
    CHECK(document_parse(&root_overflow_document, &budget,
                         root_overflow_page, strlen(root_overflow_page), 42)
          && stylesheet_build(&root_overflow_sheet, &budget,
                              &root_overflow_document, 480)
          && layout_build(&root_overflow_layout, &budget,
                          &root_overflow_document, &root_overflow_sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root_overflow_body = document_body_node(
        &root_overflow_document);
    const LayoutNodeBox *root_overflow_body_box = layout_box_for_node(
        &root_overflow_layout, root_overflow_body);
    CHECK(root_overflow_body_box != NULL
          && root_overflow_body_box->height == 272
          && root_overflow_body_box->content_height >= 640
          && root_overflow_layout.height >= 640);
    layout_destroy(&root_overflow_layout);
    stylesheet_destroy(&root_overflow_sheet);
    document_destroy(&root_overflow_document);
    CHECK(budget.current == 0);

    puts("test: body overflow propagation follows the root scroller");
    static const char propagated_body_overflow_page[] =
        "<!doctype html><style>html,body{height:100%;margin:0;padding:0}"
        "body{overflow-y:auto}#tail{height:640px;background:#123456}"
        "</style><body><main id=tail>PROPAGATED</main></body>";
    PocDocument propagated_body_overflow_document;
    Stylesheet propagated_body_overflow_sheet;
    LayoutDocument propagated_body_overflow_layout;
    CHECK(document_parse(&propagated_body_overflow_document, &budget,
                         propagated_body_overflow_page,
                         strlen(propagated_body_overflow_page), 43)
          && stylesheet_build(&propagated_body_overflow_sheet, &budget,
                              &propagated_body_overflow_document, 480)
          && layout_build(&propagated_body_overflow_layout, &budget,
                          &propagated_body_overflow_document,
                          &propagated_body_overflow_sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *propagated_body = document_body_node(
        &propagated_body_overflow_document);
    const LayoutNodeBox *propagated_body_box = layout_box_for_node(
        &propagated_body_overflow_layout, propagated_body);
    CHECK(propagated_body_box != NULL
          && propagated_body_box->height == 272
          && propagated_body_box->content_height >= 640
          && !propagated_body_box->clips_y
          && propagated_body_overflow_layout.height >= 640);
    layout_destroy(&propagated_body_overflow_layout);
    stylesheet_destroy(&propagated_body_overflow_sheet);
    document_destroy(&propagated_body_overflow_document);
    CHECK(budget.current == 0);

    puts("test: explicit root overflow preserves a local body scroller");
    static const char local_body_overflow_page[] =
        "<!doctype html><style>html{height:100%;overflow:hidden}"
        "body{height:100%;margin:0;padding:0;overflow:auto}"
        "#tail{height:640px;background:#123456}"
        "</style><body><main id=tail>LOCAL</main></body>";
    PocDocument local_body_overflow_document;
    Stylesheet local_body_overflow_sheet;
    LayoutDocument local_body_overflow_layout;
    CHECK(document_parse(&local_body_overflow_document, &budget,
                         local_body_overflow_page,
                         strlen(local_body_overflow_page), 44)
          && stylesheet_build(&local_body_overflow_sheet, &budget,
                              &local_body_overflow_document, 480)
          && layout_build(&local_body_overflow_layout, &budget,
                          &local_body_overflow_document,
                          &local_body_overflow_sheet, NULL, NULL, 480));
    lxb_dom_node_t *local_body = document_body_node(
        &local_body_overflow_document);
    const LayoutNodeBox *local_body_box = layout_box_for_node(
        &local_body_overflow_layout, local_body);
    CHECK(local_body_box != NULL && local_body_box->height == 272
          && local_body_box->content_height >= 640
          && local_body_box->clips_y
          && local_body_overflow_layout.height == 272);
    layout_destroy(&local_body_overflow_layout);
    stylesheet_destroy(&local_body_overflow_sheet);
    document_destroy(&local_body_overflow_document);
    CHECK(budget.current == 0);

    puts("test: bounded table-wide intrinsic tracks and colspan");
    static const char table_track_page[] =
        "<!doctype html><style>body{margin:0;padding:0}table{width:300px;"
        "border-spacing:0}th,td{padding:2px;border:1px solid #123456}"
        "</style><body><table id=data><tbody id=table-body>"
        "<tr id=row-a><th id=key-a>Key</th><td id=value-a>"
        "A substantially longer value column with useful mobile content"
        "</td></tr><tr id=row-b><th id=key-b>ID</th><td id=value-b>"
        "Another long value that must share the same column boundary"
        "</td></tr><tr id=row-span><td id=span colspan=2>"
        "A full-width table note</td></tr></tbody></table>"
        "<table hidden><tr><td id=bounded-span colspan=1000></td></tr></table></body>";
    PocDocument table_track_document;
    Stylesheet table_track_sheet;
    LayoutDocument table_track_layout;
    CHECK(document_parse(&table_track_document, &budget, table_track_page,
                         strlen(table_track_page), 43)
          && stylesheet_build(&table_track_sheet, &budget,
                              &table_track_document, 480)
          && layout_build(&table_track_layout, &budget,
                          &table_track_document, &table_track_sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *table_body = find_id(
        lxb_dom_interface_node(table_track_document.html), "table-body");
    lxb_dom_node_t *table_data = find_id(
        lxb_dom_interface_node(table_track_document.html), "data");
    lxb_dom_node_t *table_row_a = find_id(
        lxb_dom_interface_node(table_track_document.html), "row-a");
    lxb_dom_node_t *table_row_b = find_id(
        lxb_dom_interface_node(table_track_document.html), "row-b");
    lxb_dom_node_t *table_key_a = find_id(
        lxb_dom_interface_node(table_track_document.html), "key-a");
    lxb_dom_node_t *table_key_b = find_id(
        lxb_dom_interface_node(table_track_document.html), "key-b");
    lxb_dom_node_t *table_value_a = find_id(
        lxb_dom_interface_node(table_track_document.html), "value-a");
    lxb_dom_node_t *table_value_b = find_id(
        lxb_dom_interface_node(table_track_document.html), "value-b");
    lxb_dom_node_t *table_span = find_id(
        lxb_dom_interface_node(table_track_document.html), "span");
    lxb_dom_node_t *bounded_table_span = find_id(
        lxb_dom_interface_node(table_track_document.html), "bounded-span");
    extern size_t table_cell_span(lxb_dom_node_t *cell);
    CHECK(table_body != NULL && table_data != NULL && table_row_a != NULL
          && table_row_b != NULL && table_key_a != NULL
          && table_key_b != NULL && table_value_a != NULL
          && table_value_b != NULL && table_span != NULL
          && bounded_table_span != NULL
          && table_cell_span(bounded_table_span) == 1000);
    ComputedStyle table_body_style = style_for_node(
        &table_track_sheet, table_body, NULL);
    const LayoutNodeBox *table_data_box = layout_box_for_node(
        &table_track_layout, table_data);
    const LayoutNodeBox *table_row_a_box = layout_box_for_node(
        &table_track_layout, table_row_a);
    const LayoutNodeBox *table_row_b_box = layout_box_for_node(
        &table_track_layout, table_row_b);
    const LayoutNodeBox *table_key_a_box = layout_box_for_node(
        &table_track_layout, table_key_a);
    const LayoutNodeBox *table_key_b_box = layout_box_for_node(
        &table_track_layout, table_key_b);
    const LayoutNodeBox *table_value_a_box = layout_box_for_node(
        &table_track_layout, table_value_a);
    const LayoutNodeBox *table_value_b_box = layout_box_for_node(
        &table_track_layout, table_value_b);
    const LayoutNodeBox *table_span_box = layout_box_for_node(
        &table_track_layout, table_span);
    CHECK(table_body_style.display == DISPLAY_TABLE_ROW_GROUP
          && table_data_box != NULL && table_data_box->width == 300
          && table_row_a_box != NULL && table_row_a_box->width == 300
          && table_row_b_box != NULL && table_row_b_box->width == 300
          && table_key_a_box != NULL && table_key_b_box != NULL
          && table_value_a_box != NULL && table_value_b_box != NULL
          && table_span_box != NULL
          && table_key_a_box->width == table_key_b_box->width
          && table_value_a_box->x == table_value_b_box->x
          && table_value_a_box->width == table_value_b_box->width
          && table_key_a_box->width < table_value_a_box->width
          && table_key_a_box->width + table_value_a_box->width == 300
          && table_span_box->width == 300
          && table_row_b_box->y > table_row_a_box->y);
    layout_destroy(&table_track_layout);
    stylesheet_destroy(&table_track_sheet);
    document_destroy(&table_track_document);
    CHECK(budget.current == 0);

    puts("test: bounded mixed grid tracks");
    static const char grid_track_page[] =
        "<!doctype html><style>body{margin:0;padding:0}.grid{display:grid;"
        "width:300px;column-gap:4px}.grid>*{display:block;height:20px}"
        "#weighted{grid-template-columns:40px 1fr 2fr}"
        "#percent{grid-template-columns:25% 1fr 50px}"
        "#minimum{grid-template-columns:minmax(60px,1fr) 2fr}"
        "#intrinsic{grid-template-columns:auto 1fr auto}"
        "#centered{justify-content:center}"
        "#centered-pill{--basis:60px;--pad:16px;"
        "padding:0 calc(var(--pad) - 1px);"
        "min-width:calc(var(--basis) - var(--pad) * 2)}"
        "#spanning{grid-template-columns:repeat(3,1fr);row-gap:5px}"
        "#span-a{grid-column:span 2}#span-full{grid-column:1/-1}"
        "#span-explicit{grid-column:2/4}"
        "</style><body><div id=weighted class=grid><span id=weighted-a>A</span>"
        "<span id=weighted-b>B</span><span id=weighted-c>C</span></div>"
        "<div id=percent class=grid><span id=percent-a>A</span>"
        "<span id=percent-b>B</span><span id=percent-c>C</span></div>"
        "<div id=minimum class=grid><span id=minimum-a>A</span>"
        "<span id=minimum-b>B</span></div>"
        "<div id=intrinsic class=grid><span id=intrinsic-a>Menu</span>"
        "<span id=intrinsic-b>Flexible middle region</span>"
        "<span id=intrinsic-c>Go</span></div>"
        "<div id=centered class=grid><span id=centered-pill>Shop</span></div>"
        "<div id=spanning class=grid><span id=span-a>Two tracks</span>"
        "<span id=span-b>Third</span><span id=span-full>Full row</span>"
        "<span id=span-explicit>Columns two through three</span></div>"
        "</body>";
    PocDocument grid_track_document;
    Stylesheet grid_track_sheet;
    LayoutDocument grid_track_layout;
    CHECK(document_parse(&grid_track_document, &budget, grid_track_page,
                         strlen(grid_track_page), 44)
          && stylesheet_build(&grid_track_sheet, &budget,
                              &grid_track_document, 480)
          && layout_build(&grid_track_layout, &budget,
                          &grid_track_document, &grid_track_sheet,
                          NULL, NULL, 480)
          && grid_track_sheet.grid_tracks != NULL
          && grid_track_sheet.grid_tracks->count != 0
          && grid_track_sheet.grid_tracks->capacity
             < STYLE_GRID_TRACK_BLOCK_COUNT
          && grid_track_sheet.grid_areas == NULL);
    size_t retained_grid_floor = sizeof(*grid_track_sheet.grid_tracks)
        + grid_track_sheet.grid_tracks->capacity
            * sizeof(*grid_track_sheet.grid_tracks->blocks);
    for (size_t block = 0;
         block < grid_track_sheet.grid_tracks->capacity; block++) {
        if (grid_track_sheet.grid_tracks->blocks[block] != NULL) {
            retained_grid_floor += STYLE_GRID_TRACK_BLOCK_SIZE
                * sizeof(*grid_track_sheet.grid_tracks->blocks[block]);
        }
    }
    CHECK(stylesheet_retained_bytes(&grid_track_sheet)
          >= retained_grid_floor);
    lxb_dom_node_t *weighted = find_id(
        lxb_dom_interface_node(grid_track_document.html), "weighted");
    lxb_dom_node_t *weighted_a = find_id(
        lxb_dom_interface_node(grid_track_document.html), "weighted-a");
    lxb_dom_node_t *weighted_b = find_id(
        lxb_dom_interface_node(grid_track_document.html), "weighted-b");
    lxb_dom_node_t *weighted_c = find_id(
        lxb_dom_interface_node(grid_track_document.html), "weighted-c");
    lxb_dom_node_t *percent_a = find_id(
        lxb_dom_interface_node(grid_track_document.html), "percent-a");
    lxb_dom_node_t *percent_b = find_id(
        lxb_dom_interface_node(grid_track_document.html), "percent-b");
    lxb_dom_node_t *percent_c = find_id(
        lxb_dom_interface_node(grid_track_document.html), "percent-c");
    lxb_dom_node_t *minimum_a = find_id(
        lxb_dom_interface_node(grid_track_document.html), "minimum-a");
    lxb_dom_node_t *minimum_b = find_id(
        lxb_dom_interface_node(grid_track_document.html), "minimum-b");
    lxb_dom_node_t *intrinsic_a = find_id(
        lxb_dom_interface_node(grid_track_document.html), "intrinsic-a");
    lxb_dom_node_t *intrinsic_b = find_id(
        lxb_dom_interface_node(grid_track_document.html), "intrinsic-b");
    lxb_dom_node_t *intrinsic_c = find_id(
        lxb_dom_interface_node(grid_track_document.html), "intrinsic-c");
    lxb_dom_node_t *grid_centered = find_id(
        lxb_dom_interface_node(grid_track_document.html), "centered");
    lxb_dom_node_t *centered_pill = find_id(
        lxb_dom_interface_node(grid_track_document.html), "centered-pill");
    lxb_dom_node_t *span_a = find_id(
        lxb_dom_interface_node(grid_track_document.html), "span-a");
    lxb_dom_node_t *span_b = find_id(
        lxb_dom_interface_node(grid_track_document.html), "span-b");
    lxb_dom_node_t *span_full = find_id(
        lxb_dom_interface_node(grid_track_document.html), "span-full");
    lxb_dom_node_t *span_explicit = find_id(
        lxb_dom_interface_node(grid_track_document.html), "span-explicit");
    CHECK(weighted != NULL && weighted_a != NULL && weighted_b != NULL
          && weighted_c != NULL && percent_a != NULL && percent_b != NULL
          && percent_c != NULL && minimum_a != NULL && minimum_b != NULL
          && intrinsic_a != NULL && intrinsic_b != NULL
          && intrinsic_c != NULL && grid_centered != NULL
          && centered_pill != NULL && span_a != NULL && span_b != NULL
          && span_full != NULL && span_explicit != NULL);
    ComputedStyle weighted_style = style_for_node(
        &grid_track_sheet, weighted, NULL);
    ComputedStyle centered_pill_style = style_for_node(
        &grid_track_sheet, centered_pill, NULL);
    CHECK(stylesheet_grid_track_count(
                 &grid_track_sheet, &weighted_style, false) == 3
          && stylesheet_grid_track(
                 &grid_track_sheet, &weighted_style, false, 0).type
             == GRID_TRACK_FIXED
          && stylesheet_grid_track(
                 &grid_track_sheet, &weighted_style, false, 1).type
             == GRID_TRACK_FLEX
          && stylesheet_grid_track(
                 &grid_track_sheet, &weighted_style, false, 2).type
             == GRID_TRACK_FLEX
          && stylesheet_grid_track(
                 &grid_track_sheet, &weighted_style, false, 0).value == 40
          && stylesheet_grid_track(
                 &grid_track_sheet, &weighted_style, false, 1).value == 1000
          && stylesheet_grid_track(
                 &grid_track_sheet, &weighted_style, false, 2).value == 2000);
    CHECK(centered_pill_style.min_width == 28
          && centered_pill_style.padding.left == 15
          && centered_pill_style.padding.right == 15);
    const LayoutNodeBox *weighted_a_box = layout_box_for_node(
        &grid_track_layout, weighted_a);
    const LayoutNodeBox *weighted_b_box = layout_box_for_node(
        &grid_track_layout, weighted_b);
    const LayoutNodeBox *weighted_c_box = layout_box_for_node(
        &grid_track_layout, weighted_c);
    const LayoutNodeBox *percent_a_box = layout_box_for_node(
        &grid_track_layout, percent_a);
    const LayoutNodeBox *percent_b_box = layout_box_for_node(
        &grid_track_layout, percent_b);
    const LayoutNodeBox *percent_c_box = layout_box_for_node(
        &grid_track_layout, percent_c);
    const LayoutNodeBox *minimum_a_box = layout_box_for_node(
        &grid_track_layout, minimum_a);
    const LayoutNodeBox *minimum_b_box = layout_box_for_node(
        &grid_track_layout, minimum_b);
    const LayoutNodeBox *intrinsic_a_box = layout_box_for_node(
        &grid_track_layout, intrinsic_a);
    const LayoutNodeBox *intrinsic_b_box = layout_box_for_node(
        &grid_track_layout, intrinsic_b);
    const LayoutNodeBox *intrinsic_c_box = layout_box_for_node(
        &grid_track_layout, intrinsic_c);
    const LayoutNodeBox *grid_centered_box = layout_box_for_node(
        &grid_track_layout, grid_centered);
    const LayoutNodeBox *centered_pill_box = layout_box_for_node(
        &grid_track_layout, centered_pill);
    const LayoutNodeBox *span_a_box = layout_box_for_node(
        &grid_track_layout, span_a);
    const LayoutNodeBox *span_b_box = layout_box_for_node(
        &grid_track_layout, span_b);
    const LayoutNodeBox *span_full_box = layout_box_for_node(
        &grid_track_layout, span_full);
    const LayoutNodeBox *span_explicit_box = layout_box_for_node(
        &grid_track_layout, span_explicit);
    CHECK(weighted_a_box != NULL && weighted_b_box != NULL
          && weighted_c_box != NULL && weighted_a_box->width == 40
          && weighted_b_box->width == 84 && weighted_c_box->width == 168
          && weighted_b_box->x == weighted_a_box->x + 44
          && weighted_c_box->x == weighted_b_box->x + 88
          && weighted_c_box->x + weighted_c_box->width
             == weighted_a_box->x + 300);
    /* A percentage track resolves against the content box (300px), not the
       space left after gaps: 25% = 75px, and 1fr takes 300 - 8 - 75 - 50. */
    CHECK(percent_a_box != NULL && percent_b_box != NULL
          && percent_c_box != NULL && percent_a_box->width == 75
          && percent_b_box->width == 167 && percent_c_box->width == 50
          && percent_b_box->x == percent_a_box->x + 79
          && percent_c_box->x == percent_b_box->x + 171
          && percent_c_box->x + percent_c_box->width
             == percent_a_box->x + 300);
    CHECK(minimum_a_box != NULL && minimum_b_box != NULL
          && minimum_a_box->width == 99 && minimum_b_box->width == 197
          && minimum_b_box->x == minimum_a_box->x + 103);
    CHECK(intrinsic_a_box != NULL && intrinsic_b_box != NULL
          && intrinsic_c_box != NULL
          && intrinsic_a_box->width > intrinsic_c_box->width
          && intrinsic_b_box->width > intrinsic_a_box->width
          && intrinsic_b_box->x
             == intrinsic_a_box->x + intrinsic_a_box->width + 4
          && intrinsic_c_box->x
             == intrinsic_b_box->x + intrinsic_b_box->width + 4
          && intrinsic_c_box->x + intrinsic_c_box->width
             == intrinsic_a_box->x + 300);
    CHECK(grid_centered_box != NULL && centered_pill_box != NULL
          && grid_centered_box->width == 300
          && centered_pill_box->width >= 58
          && centered_pill_box->width < grid_centered_box->width
          && centered_pill_box->x - grid_centered_box->x
             == (grid_centered_box->width - centered_pill_box->width) / 2);
    ComputedStyle span_a_style = style_for_node(
        &grid_track_sheet, span_a, NULL);
    ComputedStyle span_full_style = style_for_node(
        &grid_track_sheet, span_full, NULL);
    CHECK(computed_style_grid_column_span(&span_a_style) == 2
          && computed_style_grid_column_start(&span_full_style) == 1
          && computed_style_grid_column_end(&span_full_style)
                 == COMPUTED_GRID_LINE_LAST
          && span_a_box != NULL && span_b_box != NULL
          && span_full_box != NULL && span_explicit_box != NULL
          && span_a_box->width == 199 && span_b_box->width == 97
          && span_b_box->x == span_a_box->x + 203
          && span_b_box->y == span_a_box->y
          && span_full_box->width == 300
          && span_full_box->x == span_a_box->x
          && span_full_box->y == span_a_box->y + span_a_box->height + 5
          && span_explicit_box->width == 198
          && span_explicit_box->x == span_a_box->x + 102
          && span_explicit_box->y
             == span_full_box->y + span_full_box->height + 5);
    layout_destroy(&grid_track_layout);
    stylesheet_destroy(&grid_track_sheet);
    document_destroy(&grid_track_document);
    CHECK(budget.current == 0);

    puts("test: intrinsic and implicit grid track sizing");
    static const char intrinsic_grid_page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        ".grid{display:grid;width:240px;justify-content:start}"
        ".grid>*{display:block;height:12px}"
        "#content{grid-template-columns:min-content max-content auto}"
        "#repeat{grid-template-columns:repeat(2,min-content)}"
        "#fit{grid-template-columns:fit-content(40px)}"
        "#implicit{width:120px;grid-template-columns:40px;"
        "grid-auto-columns:minmax(0, 1fr)}"
        "#implicit-item{grid-column:2}"
        "#twelve{width:120px;grid-template-columns:repeat(12,1fr)}"
        "</style><body>"
        "<div id=content class=grid><i id=min-track>A A</i>"
        "<i id=max-track>A A</i><i id=auto-track>A A</i></div>"
        "<div id=repeat class=grid><i id=repeat-a>A A</i>"
        "<i id=repeat-b>B B</i></div>"
        "<div id=fit class=grid><i id=fit-item>A A A A A A</i></div>"
        "<div id=implicit class=grid><i>fixed</i>"
        "<i id=implicit-item>i</i></div>"
        "<div id=twelve class=grid><i id=twelve-first></i><i></i><i></i>"
        "<i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i>"
        "<i id=twelve-last></i></div></body>";
    PocDocument intrinsic_grid_document;
    Stylesheet intrinsic_grid_sheet;
    LayoutDocument intrinsic_grid_layout;
    CHECK(document_parse(
              &intrinsic_grid_document, &budget, intrinsic_grid_page,
              strlen(intrinsic_grid_page), 44)
          && stylesheet_build(
              &intrinsic_grid_sheet, &budget, &intrinsic_grid_document, 480)
          && layout_build(
              &intrinsic_grid_layout, &budget, &intrinsic_grid_document,
              &intrinsic_grid_sheet, NULL, NULL, 480));
    lxb_dom_node_t *intrinsic_grid_root = lxb_dom_interface_node(
        intrinsic_grid_document.html);
    lxb_dom_node_t *min_track = find_id(intrinsic_grid_root, "min-track");
    lxb_dom_node_t *max_track = find_id(intrinsic_grid_root, "max-track");
    lxb_dom_node_t *auto_track = find_id(intrinsic_grid_root, "auto-track");
    lxb_dom_node_t *repeat_a = find_id(intrinsic_grid_root, "repeat-a");
    lxb_dom_node_t *repeat_b = find_id(intrinsic_grid_root, "repeat-b");
    lxb_dom_node_t *fit_item = find_id(intrinsic_grid_root, "fit-item");
    lxb_dom_node_t *implicit_grid = find_id(
        intrinsic_grid_root, "implicit");
    lxb_dom_node_t *implicit_item = find_id(
        intrinsic_grid_root, "implicit-item");
    lxb_dom_node_t *twelve = find_id(intrinsic_grid_root, "twelve");
    lxb_dom_node_t *twelve_first = find_id(
        intrinsic_grid_root, "twelve-first");
    lxb_dom_node_t *twelve_last = find_id(
        intrinsic_grid_root, "twelve-last");
    const LayoutNodeBox *min_track_box = layout_box_for_node(
        &intrinsic_grid_layout, min_track);
    const LayoutNodeBox *max_track_box = layout_box_for_node(
        &intrinsic_grid_layout, max_track);
    const LayoutNodeBox *auto_track_box = layout_box_for_node(
        &intrinsic_grid_layout, auto_track);
    const LayoutNodeBox *repeat_a_box = layout_box_for_node(
        &intrinsic_grid_layout, repeat_a);
    const LayoutNodeBox *repeat_b_box = layout_box_for_node(
        &intrinsic_grid_layout, repeat_b);
    const LayoutNodeBox *fit_item_box = layout_box_for_node(
        &intrinsic_grid_layout, fit_item);
    const LayoutNodeBox *implicit_grid_box = layout_box_for_node(
        &intrinsic_grid_layout, implicit_grid);
    const LayoutNodeBox *implicit_item_box = layout_box_for_node(
        &intrinsic_grid_layout, implicit_item);
    const LayoutNodeBox *twelve_first_box = layout_box_for_node(
        &intrinsic_grid_layout, twelve_first);
    const LayoutNodeBox *twelve_last_box = layout_box_for_node(
        &intrinsic_grid_layout, twelve_last);
    ComputedStyle intrinsic_grid_style = style_for_node(
        &intrinsic_grid_sheet,
        find_id(intrinsic_grid_root, "content"), NULL);
    ComputedStyle implicit_grid_style = style_for_node(
        &intrinsic_grid_sheet, implicit_grid, NULL);
    ComputedStyle twelve_style = style_for_node(
        &intrinsic_grid_sheet, twelve, NULL);
    CHECK(min_track_box != NULL && max_track_box != NULL
          && auto_track_box != NULL && repeat_a_box != NULL
          && repeat_b_box != NULL && fit_item_box != NULL
          && implicit_grid_box != NULL
          && implicit_item_box != NULL
          && min_track_box->width < max_track_box->width
          && auto_track_box->width == max_track_box->width
          && repeat_a_box->width == min_track_box->width
          && repeat_b_box->width == min_track_box->width
          && fit_item_box->width > min_track_box->width
          && fit_item_box->width <= 40
          && stylesheet_grid_track(
                 &intrinsic_grid_sheet, &implicit_grid_style, false, 30).type
             == GRID_TRACK_FLEX
          && stylesheet_grid_track(
                 &intrinsic_grid_sheet, &implicit_grid_style, false, 30).value
             == 1000
          && implicit_item_box->x == implicit_grid_box->x + 40
          && implicit_item_box->width == 80
          && stylesheet_grid_track(
                 &intrinsic_grid_sheet, &intrinsic_grid_style, false, 0).value
             != stylesheet_grid_track(
                    &intrinsic_grid_sheet, &intrinsic_grid_style, false, 1).value
          && stylesheet_grid_track_count(
                 &intrinsic_grid_sheet, &twelve_style, false)
             == 12
          && twelve_first_box != NULL && twelve_last_box != NULL
          && twelve_first_box->width == 10
          && twelve_last_box->width == 10
          && twelve_last_box->x == twelve_first_box->x + 110);
    layout_destroy(&intrinsic_grid_layout);
    stylesheet_destroy(&intrinsic_grid_sheet);
    document_destroy(&intrinsic_grid_document);
    CHECK(budget.current == 0);

    puts("test: standard grid row placement, sizing, order, and empty paint");
    static const char grid_rows_page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        "#rows{display:grid;width:120px;height:100px;"
        "grid-template-columns:60px 60px;"
        "grid-template-rows:30px 1fr;row-gap:4px}"
        "#row-two{grid-row:2;grid-column:1}"
        "#intrinsic-row{height:max-content}"
        "#ordered{display:grid;width:80px;"
        "grid-template-columns:40px 40px;grid-template-rows:20px 20px}"
        "#order-a{order:2}#order-b{order:-1}#order-c{order:1}"
        "#empty{height:0;background:#123456}"
        "</style><body><div id=rows>"
        "<span id=row-two>ROW2</span><span id=intrinsic-row>SHORT</span>"
        "<span id=row-one-stretch>STRETCH</span></div>"
        "<div id=ordered><i id=order-a>A</i><i id=order-b>B</i>"
        "<i id=order-c>C</i></div><div id=empty></div></body>";
    PocDocument grid_rows_document;
    Stylesheet grid_rows_sheet;
    LayoutDocument grid_rows_layout;
    CHECK(document_parse(&grid_rows_document, &budget, grid_rows_page,
                         strlen(grid_rows_page), 41)
          && stylesheet_build(&grid_rows_sheet, &budget,
                              &grid_rows_document, 480)
          && layout_build(&grid_rows_layout, &budget,
                          &grid_rows_document, &grid_rows_sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *grid_rows_root = lxb_dom_interface_node(
        grid_rows_document.html);
    lxb_dom_node_t *grid_rows = find_id(grid_rows_root, "rows");
    lxb_dom_node_t *row_two = find_id(grid_rows_root, "row-two");
    lxb_dom_node_t *intrinsic_row = find_id(
        grid_rows_root, "intrinsic-row");
    lxb_dom_node_t *row_one_stretch = find_id(
        grid_rows_root, "row-one-stretch");
    lxb_dom_node_t *order_a = find_id(grid_rows_root, "order-a");
    lxb_dom_node_t *order_b = find_id(grid_rows_root, "order-b");
    lxb_dom_node_t *order_c = find_id(grid_rows_root, "order-c");
    ComputedStyle grid_rows_style = style_for_node(
        &grid_rows_sheet, grid_rows, NULL);
    ComputedStyle row_two_style = style_for_node(
        &grid_rows_sheet, row_two, NULL);
    ComputedStyle intrinsic_row_style = style_for_node(
        &grid_rows_sheet, intrinsic_row, NULL);
    const LayoutNodeBox *row_two_box = layout_box_for_node(
        &grid_rows_layout, row_two);
    const LayoutNodeBox *intrinsic_row_box = layout_box_for_node(
        &grid_rows_layout, intrinsic_row);
    const LayoutNodeBox *row_one_stretch_box = layout_box_for_node(
        &grid_rows_layout, row_one_stretch);
    const LayoutNodeBox *order_a_box = layout_box_for_node(
        &grid_rows_layout, order_a);
    const LayoutNodeBox *order_b_box = layout_box_for_node(
        &grid_rows_layout, order_b);
    const LayoutNodeBox *order_c_box = layout_box_for_node(
        &grid_rows_layout, order_c);
    bool painted_empty = false;
    for (size_t i = 0; i < grid_rows_layout.count; i++) {
        const DrawCommand *command = &grid_rows_layout.commands[i];
        if (command->type == DRAW_FILL_RECT
            && command->color == 0x123456
            && command->width > 0 && command->height > 0
            && command->opacity_scale != 0) painted_empty = true;
    }
    CHECK(stylesheet_grid_track_count(
              &grid_rows_sheet, &grid_rows_style, true) == 2
          && stylesheet_grid_track(
                 &grid_rows_sheet, &grid_rows_style, true, 0).type
             == GRID_TRACK_FIXED
          && stylesheet_grid_track(
                 &grid_rows_sheet, &grid_rows_style, true, 0).value == 30
          && stylesheet_grid_track(
                 &grid_rows_sheet, &grid_rows_style, true, 1).type
             == GRID_TRACK_FLEX
          && computed_style_grid_row_start(&row_two_style) == 2
          && computed_style_grid_column_start(&row_two_style) == 1
          && intrinsic_row_style.has_height
          && intrinsic_row_style.height == STYLE_LENGTH_NONE
          && row_two_box != NULL && row_two_box->x == 0
          && row_two_box->y == 34 && row_two_box->width == 60
          && row_two_box->height == 66
          && intrinsic_row_box != NULL && intrinsic_row_box->x == 0
          && intrinsic_row_box->y == 0 && intrinsic_row_box->width == 60
          && intrinsic_row_box->height > 0
          && intrinsic_row_box->height < 30
          && row_one_stretch_box != NULL && row_one_stretch_box->x == 60
          && row_one_stretch_box->y == 0
          && row_one_stretch_box->height == 30
          && order_b_box != NULL && order_b_box->x == 0
          && order_b_box->width == 40
          && order_c_box != NULL && order_c_box->x == 40
          && order_a_box != NULL && order_a_box->x == 0
          && order_a_box->y == order_b_box->y + 20
          && !painted_empty);
    layout_destroy(&grid_rows_layout);
    stylesheet_destroy(&grid_rows_sheet);
    document_destroy(&grid_rows_document);
    CHECK(budget.current == 0);

    puts("test: mixed explicit grid rows retain all bounded track heights");
    static const char mixed_grid_rows_page[] =
        "<!doctype html><style>html,body{margin:0;padding:0}"
        "#grid{display:grid;width:40px;"
        "grid-template-rows:10px 11px 12px 13px 14px 15px 16px 17px 18px}"
        "#r1{grid-row:1}#r2{grid-row:2}#r3{grid-row:3}#r4{grid-row:4}"
        "#r5{grid-row:5}#r6{grid-row:6}#r7{grid-row:7}#r8{grid-row:8}"
        "#ninth{grid-row:9}</style><div id=grid>"
        "<i id=r1></i><i id=r2></i><i id=r3></i><i id=r4></i>"
        "<i id=r5></i><i id=r6></i><i id=r7></i><i id=r8></i>"
        "<i id=ninth>N</i></div>";
    PocDocument mixed_grid_rows_document = {0};
    Stylesheet mixed_grid_rows_sheet = {0};
    LayoutDocument mixed_grid_rows_layout = {0};
    CHECK(document_parse(
              &mixed_grid_rows_document, &budget, mixed_grid_rows_page,
              strlen(mixed_grid_rows_page), 16)
          && stylesheet_build(
              &mixed_grid_rows_sheet, &budget,
              &mixed_grid_rows_document, 80)
          && layout_build(
              &mixed_grid_rows_layout, &budget,
              &mixed_grid_rows_document, &mixed_grid_rows_sheet,
              NULL, NULL, 80));
    lxb_dom_node_t *mixed_grid_rows_root = lxb_dom_interface_node(
        mixed_grid_rows_document.html);
    lxb_dom_node_t *mixed_grid_node = find_id(
        mixed_grid_rows_root, "grid");
    ComputedStyle mixed_grid_style = style_for_node(
        &mixed_grid_rows_sheet, mixed_grid_node, NULL);
    const LayoutNodeBox *ninth_row_box = layout_box_for_node(
        &mixed_grid_rows_layout,
        find_id(mixed_grid_rows_root, "ninth"));
    if (ninth_row_box == NULL || ninth_row_box->y != 108
        || ninth_row_box->height != 18) {
        fprintf(stderr, "mixed ninth row y=%d height=%d\n",
                ninth_row_box == NULL ? INT_MIN : ninth_row_box->y,
                ninth_row_box == NULL ? INT_MIN : ninth_row_box->height);
        fprintf(stderr, "mixed rows declared=%u row9=%u\n",
                stylesheet_grid_track_count(
                    &mixed_grid_rows_sheet, &mixed_grid_style, true),
                stylesheet_grid_track(
                    &mixed_grid_rows_sheet, &mixed_grid_style, true, 8).value);
    }
    CHECK(ninth_row_box != NULL && ninth_row_box->y == 108
          && ninth_row_box->height == 18);
    layout_destroy(&mixed_grid_rows_layout);
    stylesheet_destroy(&mixed_grid_rows_sheet);
    document_destroy(&mixed_grid_rows_document);
    CHECK(budget.current == 0);

    puts("test: zero-flex grid rows collapse bounded accordion content");
    static const char collapsed_grid_page[] =
        "<!doctype html><style>html,body{margin:0;padding:0}"
        "#closed{display:grid;grid-template-rows:0fr;width:120px}"
        "#clip{min-height:0;overflow:hidden;background:#123456}"
        "#content{display:block;height:60px;background:#abcdef}"
        "</style><body><div id=closed><div id=clip>"
        "<span id=content>HIDDEN</span></div></div></body>";
    PocDocument collapsed_grid_document;
    Stylesheet collapsed_grid_sheet;
    LayoutDocument collapsed_grid_layout;
    CHECK(document_parse(&collapsed_grid_document, &budget,
                         collapsed_grid_page,
                         strlen(collapsed_grid_page), 41)
          && stylesheet_build(&collapsed_grid_sheet, &budget,
                              &collapsed_grid_document, 480)
          && layout_build(&collapsed_grid_layout, &budget,
                          &collapsed_grid_document,
                          &collapsed_grid_sheet, NULL, NULL, 480));
    lxb_dom_node_t *collapsed_grid_root = lxb_dom_interface_node(
        collapsed_grid_document.html);
    const LayoutNodeBox *closed_box = layout_box_for_node(
        &collapsed_grid_layout, find_id(collapsed_grid_root, "closed"));
    const LayoutNodeBox *clip_box = layout_box_for_node(
        &collapsed_grid_layout, find_id(collapsed_grid_root, "clip"));
    CHECK(closed_box != NULL && closed_box->height == 0
          && clip_box != NULL && clip_box->height == 0);
    layout_destroy(&collapsed_grid_layout);
    stylesheet_destroy(&collapsed_grid_sheet);
    document_destroy(&collapsed_grid_document);
    CHECK(budget.current == 0);

    puts("test: grid flex rows consume a definite minimum block size");
    static const char grid_minimum_page[] =
        "<!doctype html><style>html,body{margin:0;padding:0}"
        "#shell{display:grid;min-height:100dvh;"
        "grid-template-rows:auto 1fr auto}"
        "header{height:20px}footer{height:10px}"
        "</style><body><div id=shell><header id=min-head></header>"
        "<main id=min-main></main><footer id=min-foot></footer>"
        "</div></body>";
    PocDocument grid_minimum_document;
    Stylesheet grid_minimum_sheet;
    LayoutDocument grid_minimum_layout;
    CHECK(document_parse(&grid_minimum_document, &budget,
                         grid_minimum_page, strlen(grid_minimum_page), 41)
          && stylesheet_build(&grid_minimum_sheet, &budget,
                              &grid_minimum_document, 480)
          && layout_build(&grid_minimum_layout, &budget,
                          &grid_minimum_document, &grid_minimum_sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *grid_minimum_root = lxb_dom_interface_node(
        grid_minimum_document.html);
    const LayoutNodeBox *minimum_main_box = layout_box_for_node(
        &grid_minimum_layout, find_id(grid_minimum_root, "min-main"));
    const LayoutNodeBox *minimum_footer_box = layout_box_for_node(
        &grid_minimum_layout, find_id(grid_minimum_root, "min-foot"));
    const LayoutNodeBox *minimum_shell_box = layout_box_for_node(
        &grid_minimum_layout, find_id(grid_minimum_root, "shell"));
    if (minimum_main_box == NULL || minimum_footer_box == NULL
        || minimum_shell_box == NULL
        || minimum_main_box->height < 241
        || minimum_main_box->height > 243
        || minimum_footer_box->y < 261
        || minimum_footer_box->y > 263
        || minimum_shell_box->height != 272) {
        fprintf(stderr,
                "grid minimum rows shell=%d main=%d footer-y=%d\n",
                minimum_shell_box == NULL ? -1 : minimum_shell_box->height,
                minimum_main_box == NULL ? -1 : minimum_main_box->height,
                minimum_footer_box == NULL ? -1 : minimum_footer_box->y);
    }
    CHECK(minimum_main_box != NULL && minimum_footer_box != NULL
          && minimum_shell_box != NULL
          && minimum_main_box->height >= 241
          && minimum_main_box->height <= 243
          && minimum_footer_box->y >= 261
          && minimum_footer_box->y <= 263
          && minimum_shell_box->height == 272);
    layout_destroy(&grid_minimum_layout);
    stylesheet_destroy(&grid_minimum_sheet);
    document_destroy(&grid_minimum_document);
    CHECK(budget.current == 0);

    puts("test: hidden zero-inset image backdrop has a usable fallback");
    static const char staged_backdrop_page[] =
        "<!doctype html><body><div id=staged style=\"position:fixed;"
        "inset:0;display:none;opacity:0;"
        "background-image:url(/hero.webp)\"></div></body>";
    PocDocument staged_backdrop_document;
    Stylesheet staged_backdrop_sheet;
    CHECK(document_parse(&staged_backdrop_document, &budget,
                         staged_backdrop_page,
                         strlen(staged_backdrop_page), 41)
          && stylesheet_build(&staged_backdrop_sheet, &budget,
                              &staged_backdrop_document, 480));
    lxb_dom_node_t *staged_backdrop = find_id(
        lxb_dom_interface_node(staged_backdrop_document.html), "staged");
    ComputedStyle staged_backdrop_style = style_for_node(
        &staged_backdrop_sheet, staged_backdrop, NULL);
    CHECK(staged_backdrop_style.display == DISPLAY_NONE
          && staged_backdrop_style.opacity == 0);
    stylesheet_enable_static_custom_element_fallback(
        &staged_backdrop_sheet);
    staged_backdrop_style = style_for_node(
        &staged_backdrop_sheet, staged_backdrop, NULL);
    CHECK(staged_backdrop_style.display == DISPLAY_BLOCK
          && staged_backdrop_style.opacity == 255
          && staged_backdrop_style.fixed_position
          && staged_backdrop_style.has_z_index
          && staged_backdrop_style.z_index == -1
          && staged_backdrop_style.background_image_kind
                 == STYLE_BACKGROUND_IMAGE_URL);
    stylesheet_destroy(&staged_backdrop_sheet);
    document_destroy(&staged_backdrop_document);
    CHECK(budget.current == 0);

    puts("test: grid dense/column auto-flow and item alignment");
    static const char grid_flow_page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        ".item{display:block;height:10px}"
        "#dense{display:grid;width:60px;grid-template-columns:20px 20px 20px;"
        "grid-template-rows:20px 20px;grid-auto-flow:row dense}"
        "#dense-a,#dense-b{grid-column:span 2}"
        "#column{display:grid;width:60px;grid-template-columns:30px 30px;"
        "grid-template-rows:20px 20px;grid-auto-flow:column}"
        "#aligned{display:grid;width:120px;grid-template-columns:40px 40px 40px;"
        "grid-template-rows:40px;align-items:start}"
        "#align-a{width:10px;align-self:start;justify-self:start}"
        "#align-b{width:10px;align-self:center;justify-self:center}"
        "#align-c{width:10px;align-self:end;justify-self:end}"
        "#implicit{display:grid;width:50px;grid-template-columns:20px;"
        "grid-auto-columns:30px;grid-auto-rows:25px}"
        "#implicit-a{grid-column:1;grid-row:1}"
        "#implicit-b{grid-column:2;grid-row:1}"
        "#implicit-c{grid-column:1;grid-row:2}"
        "#area{display:grid;width:60px;grid-template-columns:20px 20px 20px;"
        "grid-template-rows:25px 25px}"
        "#area-a{grid-area:2 / 2 / 3 / 4}"
        "#placed{display:grid;width:120px;height:50px;"
        "grid-template-columns:40px 40px;grid-template-rows:20px;"
        "place-items:center end;place-content:end center}"
        "#placed .item{width:10px}"
        "#placed-b{place-self:start end}"
        "#named{display:grid;width:90px;grid-template-columns:30px 60px;"
        "grid-template-rows:20px 30px;"
        "grid-template-areas:'lead main' 'foot main';"
        "grid-template-areas:'cross other' 'other cross'}"
        "#named-lead{grid-area:lead}#named-main{grid-area:main}"
        "#named-foot{grid-area:foot;grid-area:1st}"
        "#named-auto{display:grid;width:90px;grid-template-columns:30px;"
        "grid-template-rows:20px;grid-auto-columns:15px;"
        "grid-auto-rows:12px;grid-template-areas:'a b' 'c d'}"
        "#named-auto-a{grid-area:a}#named-auto-b{grid-area:b}"
        "#named-auto-c{grid-area:c}#named-auto-d{grid-area:d}"
        "</style><body>"
        "<div id=dense><i id=dense-a class=item>A</i>"
        "<i id=dense-b class=item>B</i><i id=dense-c class=item>C</i></div>"
        "<div id=column><i id=column-a class=item>A</i>"
        "<i id=column-b class=item>B</i><i id=column-c class=item>C</i>"
        "<i id=column-d class=item>D</i></div>"
        "<div id=aligned><i id=align-a class=item>A</i>"
        "<i id=align-b class=item>B</i><i id=align-c class=item>C</i></div>"
        "<div id=implicit><i id=implicit-a class=item>A</i>"
        "<i id=implicit-b class=item>B</i>"
        "<i id=implicit-c class=item>C</i></div>"
        "<div id=area><i id=area-a class=item>A</i></div>"
        "<div id=placed><i id=placed-a class=item>A</i>"
        "<i id=placed-b class=item>B</i></div>"
        "<div id=named><i id=named-lead class=item>L</i>"
        "<i id=named-main class=item>M</i>"
        "<i id=named-foot class=item>F</i></div>"
        "<div id=named-auto><i id=named-auto-a class=item>A</i>"
        "<i id=named-auto-b class=item>B</i>"
        "<i id=named-auto-c class=item>C</i>"
        "<i id=named-auto-d class=item>D</i></div>"
        "</body>";
    PocDocument grid_flow_document;
    Stylesheet grid_flow_sheet;
    LayoutDocument grid_flow_layout;
    CHECK(document_parse(&grid_flow_document, &budget, grid_flow_page,
                         strlen(grid_flow_page), 47)
          && stylesheet_build(&grid_flow_sheet, &budget,
                              &grid_flow_document, 480)
          && layout_build(&grid_flow_layout, &budget,
                          &grid_flow_document, &grid_flow_sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *grid_flow_root = lxb_dom_interface_node(
        grid_flow_document.html);
    lxb_dom_node_t *dense = find_id(grid_flow_root, "dense");
    lxb_dom_node_t *dense_a = find_id(grid_flow_root, "dense-a");
    lxb_dom_node_t *dense_b = find_id(grid_flow_root, "dense-b");
    lxb_dom_node_t *dense_c = find_id(grid_flow_root, "dense-c");
    lxb_dom_node_t *column = find_id(grid_flow_root, "column");
    lxb_dom_node_t *grid_column_a = find_id(grid_flow_root, "column-a");
    lxb_dom_node_t *grid_column_b = find_id(grid_flow_root, "column-b");
    lxb_dom_node_t *grid_column_c = find_id(grid_flow_root, "column-c");
    lxb_dom_node_t *grid_column_d = find_id(grid_flow_root, "column-d");
    lxb_dom_node_t *align_a = find_id(grid_flow_root, "align-a");
    lxb_dom_node_t *align_b = find_id(grid_flow_root, "align-b");
    lxb_dom_node_t *align_c = find_id(grid_flow_root, "align-c");
    lxb_dom_node_t *implicit = find_id(grid_flow_root, "implicit");
    lxb_dom_node_t *implicit_a = find_id(grid_flow_root, "implicit-a");
    lxb_dom_node_t *implicit_b = find_id(grid_flow_root, "implicit-b");
    lxb_dom_node_t *implicit_c = find_id(grid_flow_root, "implicit-c");
    lxb_dom_node_t *area_a = find_id(grid_flow_root, "area-a");
    lxb_dom_node_t *placed = find_id(grid_flow_root, "placed");
    lxb_dom_node_t *placed_a = find_id(grid_flow_root, "placed-a");
    lxb_dom_node_t *placed_b = find_id(grid_flow_root, "placed-b");
    lxb_dom_node_t *named = find_id(grid_flow_root, "named");
    lxb_dom_node_t *named_lead = find_id(grid_flow_root, "named-lead");
    lxb_dom_node_t *named_main = find_id(grid_flow_root, "named-main");
    lxb_dom_node_t *named_foot = find_id(grid_flow_root, "named-foot");
    lxb_dom_node_t *named_auto = find_id(grid_flow_root, "named-auto");
    lxb_dom_node_t *named_auto_a = find_id(
        grid_flow_root, "named-auto-a");
    lxb_dom_node_t *named_auto_b = find_id(
        grid_flow_root, "named-auto-b");
    lxb_dom_node_t *named_auto_c = find_id(
        grid_flow_root, "named-auto-c");
    lxb_dom_node_t *named_auto_d = find_id(
        grid_flow_root, "named-auto-d");
    CHECK(dense != NULL && dense_a != NULL && dense_b != NULL
          && dense_c != NULL && column != NULL && grid_column_a != NULL
          && grid_column_b != NULL && grid_column_c != NULL
          && grid_column_d != NULL
          && align_a != NULL && align_b != NULL && align_c != NULL
          && implicit != NULL && implicit_a != NULL && implicit_b != NULL
          && implicit_c != NULL && area_a != NULL && placed != NULL
          && placed_a != NULL && placed_b != NULL && named != NULL
          && named_lead != NULL && named_main != NULL
          && named_foot != NULL && named_auto != NULL
          && named_auto_a != NULL && named_auto_b != NULL
          && named_auto_c != NULL && named_auto_d != NULL);
    ComputedStyle dense_style = style_for_node(
        &grid_flow_sheet, dense, NULL);
    ComputedStyle column_style = style_for_node(
        &grid_flow_sheet, column, NULL);
    ComputedStyle align_b_style = style_for_node(
        &grid_flow_sheet, align_b, NULL);
    ComputedStyle implicit_style = style_for_node(
        &grid_flow_sheet, implicit, NULL);
    ComputedStyle area_a_style = style_for_node(
        &grid_flow_sheet, area_a, NULL);
    ComputedStyle placed_style = style_for_node(
        &grid_flow_sheet, placed, NULL);
    ComputedStyle placed_b_style = style_for_node(
        &grid_flow_sheet, placed_b, NULL);
    ComputedStyle named_style = style_for_node(
        &grid_flow_sheet, named, NULL);
    ComputedStyle named_main_style = style_for_node(
        &grid_flow_sheet, named_main, &named_style);
    ComputedStyle resolved_named_main_style = named_main_style;
    char named_serialized[96];
    CHECK(stylesheet_resolve_named_grid_area(
        &grid_flow_sheet, &named_style, &resolved_named_main_style));
    const LayoutNodeBox *dense_a_box = layout_box_for_node(
        &grid_flow_layout, dense_a);
    const LayoutNodeBox *dense_b_box = layout_box_for_node(
        &grid_flow_layout, dense_b);
    const LayoutNodeBox *dense_c_box = layout_box_for_node(
        &grid_flow_layout, dense_c);
    const LayoutNodeBox *grid_column_a_box = layout_box_for_node(
        &grid_flow_layout, grid_column_a);
    const LayoutNodeBox *grid_column_b_box = layout_box_for_node(
        &grid_flow_layout, grid_column_b);
    const LayoutNodeBox *grid_column_c_box = layout_box_for_node(
        &grid_flow_layout, grid_column_c);
    const LayoutNodeBox *grid_column_d_box = layout_box_for_node(
        &grid_flow_layout, grid_column_d);
    const LayoutNodeBox *align_a_box = layout_box_for_node(
        &grid_flow_layout, align_a);
    const LayoutNodeBox *align_b_box = layout_box_for_node(
        &grid_flow_layout, align_b);
    const LayoutNodeBox *align_c_box = layout_box_for_node(
        &grid_flow_layout, align_c);
    const LayoutNodeBox *implicit_a_box = layout_box_for_node(
        &grid_flow_layout, implicit_a);
    const LayoutNodeBox *implicit_b_box = layout_box_for_node(
        &grid_flow_layout, implicit_b);
    const LayoutNodeBox *implicit_c_box = layout_box_for_node(
        &grid_flow_layout, implicit_c);
    const LayoutNodeBox *area_a_box = layout_box_for_node(
        &grid_flow_layout, area_a);
    const LayoutNodeBox *placed_box = layout_box_for_node(
        &grid_flow_layout, placed);
    const LayoutNodeBox *placed_a_box = layout_box_for_node(
        &grid_flow_layout, placed_a);
    const LayoutNodeBox *placed_b_box = layout_box_for_node(
        &grid_flow_layout, placed_b);
    const LayoutNodeBox *named_box = layout_box_for_node(
        &grid_flow_layout, named);
    const LayoutNodeBox *named_lead_box = layout_box_for_node(
        &grid_flow_layout, named_lead);
    const LayoutNodeBox *named_main_box = layout_box_for_node(
        &grid_flow_layout, named_main);
    const LayoutNodeBox *named_foot_box = layout_box_for_node(
        &grid_flow_layout, named_foot);
    const LayoutNodeBox *named_auto_box = layout_box_for_node(
        &grid_flow_layout, named_auto);
    const LayoutNodeBox *named_auto_a_box = layout_box_for_node(
        &grid_flow_layout, named_auto_a);
    const LayoutNodeBox *named_auto_b_box = layout_box_for_node(
        &grid_flow_layout, named_auto_b);
    const LayoutNodeBox *named_auto_c_box = layout_box_for_node(
        &grid_flow_layout, named_auto_c);
    const LayoutNodeBox *named_auto_d_box = layout_box_for_node(
        &grid_flow_layout, named_auto_d);
    StyleGridTrack implicit_column = stylesheet_grid_track(
        &grid_flow_sheet, &implicit_style, false, 30);
    StyleGridTrack implicit_row = stylesheet_grid_track(
        &grid_flow_sheet, &implicit_style, true, 30);
    CHECK(computed_style_grid_auto_flow_dense(&dense_style)
          && !computed_style_grid_auto_flow_column(&dense_style)
          && computed_style_grid_auto_flow_column(&column_style)
          && !computed_style_grid_auto_flow_dense(&column_style)
          && computed_style_justify_self(&align_b_style)
             == ALIGN_SELF_CENTER
          && implicit_column.type == GRID_TRACK_FIXED
          && implicit_column.value == 30
          && implicit_row.type == GRID_TRACK_FIXED
          && implicit_row.value == 25
          && computed_style_grid_row_start(&area_a_style) == 2
          && computed_style_grid_column_start(&area_a_style) == 2
          && computed_style_grid_row_end(&area_a_style) == 3
          && computed_style_grid_column_end(&area_a_style) == 4
          && placed_style.align_items == ALIGN_CENTER
          && placed_style.justify_items == ALIGN_END
          && style_align_content_in_axis(placed_style.align_content, false) == JUSTIFY_END
          && placed_style.justify_content == JUSTIFY_CENTER
          && placed_b_style.align_self == ALIGN_SELF_START
          && computed_style_justify_self(&placed_b_style)
             == ALIGN_SELF_END
          && computed_style_grid_template_area_id(&named_style) != 0
          && computed_style_grid_area_is_named(&named_main_style)
          && computed_style_grid_row_start(&resolved_named_main_style) == 1
          && computed_style_grid_row_end(&resolved_named_main_style) == 3
          && computed_style_grid_column_start(&resolved_named_main_style) == 2
          && computed_style_grid_column_end(&resolved_named_main_style) == 3
          && stylesheet_serialize_grid_template_areas(
                 &grid_flow_sheet, &named_style,
                 named_serialized, sizeof(named_serialized))
          && strcmp(named_serialized,
                    "\"lead main\" \"foot main\"") == 0);
    CHECK(dense_a_box != NULL && dense_b_box != NULL && dense_c_box != NULL
          && dense_a_box->x == 0 && dense_a_box->y == 0
          && dense_b_box->x == 0 && dense_b_box->y == 20
          && dense_c_box->x == 40 && dense_c_box->y == 0);
    CHECK(grid_column_a_box != NULL && grid_column_b_box != NULL
          && grid_column_c_box != NULL && grid_column_d_box != NULL
          && grid_column_a_box->x == 0 && grid_column_a_box->y == 40
          && grid_column_b_box->x == 0 && grid_column_b_box->y == 60
          && grid_column_c_box->x == 30 && grid_column_c_box->y == 40
          && grid_column_d_box->x == 30 && grid_column_d_box->y == 60);
    CHECK(align_a_box != NULL && align_b_box != NULL && align_c_box != NULL
          && align_a_box->x == 0 && align_a_box->y == 80
          && align_b_box->x == 55 && align_b_box->y == 95
          && align_c_box->x == 110 && align_c_box->y == 110);
    CHECK(implicit_a_box != NULL && implicit_b_box != NULL
          && implicit_c_box != NULL
          && implicit_a_box->x == 0 && implicit_a_box->y == 120
          && implicit_a_box->width == 20
          && implicit_b_box->x == 20 && implicit_b_box->y == 120
          && implicit_b_box->width == 30
          && implicit_c_box->x == 0 && implicit_c_box->y == 145
          && implicit_c_box->width == 20);
    CHECK(area_a_box != NULL && area_a_box->x == 20
          && area_a_box->y == 195 && area_a_box->width == 40
          && area_a_box->height == 10);
    CHECK(placed_box != NULL && placed_a_box != NULL && placed_b_box != NULL
          && placed_box->width == 120 && placed_box->height == 50
          && placed_a_box->x == placed_box->x + 50
          && placed_a_box->y == placed_box->y + 35
          && placed_b_box->x == placed_box->x + 90
          && placed_b_box->y == placed_box->y + 30);
    CHECK(named_box != NULL && named_lead_box != NULL
          && named_main_box != NULL && named_foot_box != NULL
          && named_box->width == 90 && named_box->height == 50
          && named_lead_box->x == named_box->x
          && named_lead_box->y == named_box->y
          && named_lead_box->width == 30
          && named_main_box->x == named_box->x + 30
          && named_main_box->y == named_box->y
          && named_main_box->width == 60
          && named_foot_box->x == named_box->x
          && named_foot_box->y == named_box->y + 20
          && named_foot_box->width == 30);
    CHECK(named_auto_box != NULL && named_auto_a_box != NULL
          && named_auto_b_box != NULL && named_auto_c_box != NULL
          && named_auto_d_box != NULL
          && named_auto_box->width == 90
          && named_auto_a_box->x == named_auto_box->x
          && named_auto_a_box->y == named_auto_box->y
          && named_auto_a_box->width == 30
          && named_auto_b_box->x == named_auto_box->x + 30
          && named_auto_b_box->y == named_auto_box->y
          && named_auto_b_box->width == 15
          && named_auto_c_box->x == named_auto_box->x
          && named_auto_c_box->y == named_auto_box->y + 20
          && named_auto_d_box->x == named_auto_box->x + 30
          && named_auto_d_box->y == named_auto_box->y + 20);
    layout_destroy(&grid_flow_layout);
    stylesheet_destroy(&grid_flow_sheet);
    document_destroy(&grid_flow_document);
    CHECK(budget.current == 0);

    puts("test: bounded named grid lines and parent-track subgrid");
    static const char subgrid_page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        "#parent,#override-parent{display:grid;width:132px;height:54px;"
        "grid-template-columns:[left]30px[content]50px[right]40px[end];"
        "grid-template-rows:[top]20px[middle]30px[bottom];"
        "column-gap:6px;row-gap:4px}"
        "#child{display:grid;grid-column:2/4;grid-row:1/3;"
        "grid-template-columns:subgrid [local-start] [local-middle] "
        "[local-end];grid-template-rows:subgrid}"
        "#inherited-column{grid-column:content/right;grid-row:1}"
        "#local-column{grid-column:local-middle/local-end;grid-row:1}"
        "#inherited-row{grid-column:1;grid-row:middle/bottom}"
        "#override-child{display:grid;grid-column:2/4;grid-row:1/3;"
        "grid-template:subgrid/subgrid;column-gap:2px;row-gap:8px}"
        "#override-column{grid-column:2;grid-row:1}"
        "#override-row{grid-column:1;grid-row:2}"
        "#wide{display:grid;width:186px;"
        "grid-template-columns:10px 11px 12px 13px 14px 15px "
        "16px 17px 18px 19px 20px 21px}"
        "#row-min{display:grid;grid-template-rows:minmax(25px,1fr);"
        "grid-template-columns:25% 1.5fr}"
        "#bounded-name{display:grid;"
        "grid-template-columns:repeat(15,1px)[end]}"
        "</style><body><div id=parent><div id=child>"
        "<i id=inherited-column></i><i id=local-column></i>"
        "<i id=inherited-row></i></div></div>"
        "<div id=override-parent><div id=override-child>"
        "<i id=override-column></i><i id=override-row></i></div></div>"
        "<div id=wide><i></i><i></i><i></i><i></i><i></i><i></i>"
        "<i></i><i></i><i></i><i></i><i></i>"
        "<i id=wide-last></i></div><div id=row-min></div>"
        "<div id=bounded-name></div></body>";
    PocDocument subgrid_document;
    Stylesheet subgrid_sheet;
    LayoutDocument subgrid_layout;
    CHECK(document_parse(&subgrid_document, &budget, subgrid_page,
                         strlen(subgrid_page), 48)
          && stylesheet_build(&subgrid_sheet, &budget,
                              &subgrid_document, 480)
          && layout_build(&subgrid_layout, &budget, &subgrid_document,
                          &subgrid_sheet, NULL, NULL, 480));
    lxb_dom_node_t *subgrid_root =
        lxb_dom_interface_node(subgrid_document.html);
    lxb_dom_node_t *subgrid_parent = find_id(subgrid_root, "parent");
    lxb_dom_node_t *subgrid_child = find_id(subgrid_root, "child");
    lxb_dom_node_t *inherited_column =
        find_id(subgrid_root, "inherited-column");
    lxb_dom_node_t *local_column =
        find_id(subgrid_root, "local-column");
    lxb_dom_node_t *inherited_row =
        find_id(subgrid_root, "inherited-row");
    lxb_dom_node_t *wide = find_id(subgrid_root, "wide");
    lxb_dom_node_t *wide_last = find_id(subgrid_root, "wide-last");
    lxb_dom_node_t *row_min = find_id(subgrid_root, "row-min");
    lxb_dom_node_t *bounded_name = find_id(subgrid_root, "bounded-name");
    lxb_dom_node_t *override_parent =
        find_id(subgrid_root, "override-parent");
    lxb_dom_node_t *override_child =
        find_id(subgrid_root, "override-child");
    lxb_dom_node_t *override_column =
        find_id(subgrid_root, "override-column");
    lxb_dom_node_t *override_row =
        find_id(subgrid_root, "override-row");
    CHECK(subgrid_parent != NULL && subgrid_child != NULL
          && inherited_column != NULL && local_column != NULL
          && inherited_row != NULL && wide != NULL && wide_last != NULL
          && row_min != NULL && bounded_name != NULL
          && override_parent != NULL && override_child != NULL
          && override_column != NULL && override_row != NULL);
    ComputedStyle subgrid_child_style = style_for_node(
        &subgrid_sheet, subgrid_child, NULL);
    ComputedStyle wide_style = style_for_node(
        &subgrid_sheet, wide, NULL);
    ComputedStyle row_min_style = style_for_node(
        &subgrid_sheet, row_min, NULL);
    ComputedStyle bounded_name_style = style_for_node(
        &subgrid_sheet, bounded_name, NULL);
    char subgrid_columns[160];
    char wide_columns[256];
    char fractional_columns[64];
    char minimum_rows[64];
    const LayoutNodeBox *subgrid_parent_box = layout_box_for_node(
        &subgrid_layout, subgrid_parent);
    const LayoutNodeBox *subgrid_child_box = layout_box_for_node(
        &subgrid_layout, subgrid_child);
    const LayoutNodeBox *inherited_column_box = layout_box_for_node(
        &subgrid_layout, inherited_column);
    const LayoutNodeBox *local_column_box = layout_box_for_node(
        &subgrid_layout, local_column);
    const LayoutNodeBox *inherited_row_box = layout_box_for_node(
        &subgrid_layout, inherited_row);
    const LayoutNodeBox *wide_box = layout_box_for_node(
        &subgrid_layout, wide);
    const LayoutNodeBox *wide_last_box = layout_box_for_node(
        &subgrid_layout, wide_last);
    const LayoutNodeBox *override_parent_box = layout_box_for_node(
        &subgrid_layout, override_parent);
    const LayoutNodeBox *override_child_box = layout_box_for_node(
        &subgrid_layout, override_child);
    const LayoutNodeBox *override_column_box = layout_box_for_node(
        &subgrid_layout, override_column);
    const LayoutNodeBox *override_row_box = layout_box_for_node(
        &subgrid_layout, override_row);
    CHECK(computed_style_grid_subgrid_columns(&subgrid_child_style)
          && computed_style_grid_subgrid_rows(&subgrid_child_style)
          && stylesheet_grid_track_count(
                 &subgrid_sheet, &wide_style, false) == 12
          && stylesheet_serialize_grid_template_tracks(
                 &subgrid_sheet, &subgrid_child_style, false,
                 subgrid_columns, sizeof(subgrid_columns))
          && strcmp(subgrid_columns,
                    "subgrid [local-start] [local-middle] [local-end]") == 0
          && stylesheet_serialize_grid_template_tracks(
                 &subgrid_sheet, &wide_style, false,
                 wide_columns, sizeof(wide_columns))
          && strstr(wide_columns, "10px 11px 12px") == wide_columns
          && strstr(wide_columns, "20px 21px") != NULL
          && stylesheet_grid_track_count(
                 &subgrid_sheet, &row_min_style, true) == 1
          && stylesheet_grid_track(
                 &subgrid_sheet, &row_min_style, true, 0).minimum == 25
          && stylesheet_serialize_grid_template_tracks(
                 &subgrid_sheet, &row_min_style, false,
                 fractional_columns, sizeof(fractional_columns))
          && strcmp(fractional_columns, "25% 1.5fr") == 0
          && stylesheet_serialize_grid_template_tracks(
                 &subgrid_sheet, &row_min_style, true,
                 minimum_rows, sizeof(minimum_rows))
          && strcmp(minimum_rows, "minmax(25px, 1fr)") == 0);
    /* Fifteen tracks and a trailing name on line 16 now fit the signed-byte
       placement encoding, so the declaration is kept rather than dropped. */
    CHECK(stylesheet_grid_track_count(
              &subgrid_sheet, &bounded_name_style, false) == 15
          && stylesheet_grid_track_line_name(
                 &subgrid_sheet, &bounded_name_style, false, 15, 0) != 0);
    CHECK(subgrid_parent_box != NULL && subgrid_child_box != NULL
          && inherited_column_box != NULL && local_column_box != NULL
          && inherited_row_box != NULL
          && subgrid_child_box->x == subgrid_parent_box->x + 36
          && subgrid_child_box->width == 96
          && inherited_column_box->x == subgrid_child_box->x
          && inherited_column_box->width == 50
          && local_column_box->x == subgrid_child_box->x + 56
          && local_column_box->width == 40
          && inherited_row_box->x == subgrid_child_box->x
          && inherited_row_box->y == subgrid_child_box->y + 24
          && inherited_row_box->width == 50
          && inherited_row_box->height == 30);
    CHECK(override_parent_box != NULL && override_child_box != NULL
          && override_column_box != NULL && override_row_box != NULL
          && override_child_box->x == override_parent_box->x + 36
          && override_child_box->width == 96
          && override_column_box->x == override_child_box->x + 54
          && override_column_box->width == 42
          && override_row_box->x == override_child_box->x
          && override_row_box->width == 52
          && override_row_box->y == override_child_box->y + 26
          && override_row_box->height == 28);
    CHECK(wide_box != NULL && wide_last_box != NULL
          && wide_box->width == 186
          && wide_last_box->x == wide_box->x + 165
          && wide_last_box->width == 21);
    layout_destroy(&subgrid_layout);
    stylesheet_destroy(&subgrid_sheet);
    document_destroy(&subgrid_document);
    CHECK(budget.current == 0);

    puts("test: bounded float exclusions and clearing");
    static const char float_page[] =
        "<!doctype html><style>body{margin:0;padding:0}#flow{width:240px}"
        "#left{float:left;width:60px;height:40px;margin-right:10px}"
        "#right{float:right;width:50px;height:30px;margin-left:10px}"
        "#between{display:block;height:20px}"
        "#clear-right{display:block;clear:right;height:10px}"
        "#clear-both{display:block;clear:both;height:8px}"
        "#drop{width:240px}#wide-a{float:left;width:150px;height:25px}"
        "#wide-b{float:left;width:120px;height:12px}"
        "#drop-clear{clear:both;height:8px}"
        "#zero-wrap{clear:both;width:500px;font-size:12px}"
        "#zero-a{float:left;width:10px;height:30px}"
        "#zero-b{float:left;clear:left;width:100px;height:1px}"
        "#zero-blue,#zero-purple,#zero-fuchsia{display:inline-block;"
        "width:300px;height:20px}"
        "#overflow-x{overflow-x:scroll;scrollbar-gutter:stable}"
        "#overflow-y{overflow-y:hidden}"
        "#overflow-clip{overflow-x:hidden;overflow-y:clip}"
        "</style><body><div id=flow><div id=left></div><div id=right></div>"
        "<div id=between>BETWEEN</div><div id=clear-right>CLEAR-RIGHT</div>"
        "<div id=clear-both>CLEAR-BOTH</div></div><div id=drop>"
        "<div id=wide-a></div><div id=wide-b></div>"
        "<div id=drop-clear></div></div><div id=zero-wrap>"
        "<div id=zero-a></div> <div id=zero-b></div> "
        "<span id=zero-blue></span> <span id=zero-purple></span> "
        "<span id=zero-fuchsia></span></div>"
        "<div id=overflow-x></div><div id=overflow-y></div>"
        "<div id=overflow-clip></div></body>";
    PocDocument float_document;
    Stylesheet float_sheet;
    LayoutDocument float_layout;
    CHECK(document_parse(&float_document, &budget, float_page,
                         strlen(float_page), 45)
          && stylesheet_build(&float_sheet, &budget, &float_document, 480)
          && layout_build(&float_layout, &budget, &float_document,
                          &float_sheet, NULL, NULL, 480));
    lxb_dom_node_t *float_root = lxb_dom_interface_node(float_document.html);
    lxb_dom_node_t *float_left = find_id(float_root, "left");
    lxb_dom_node_t *float_right = find_id(float_root, "right");
    lxb_dom_node_t *float_between = find_id(float_root, "between");
    lxb_dom_node_t *float_clear_right = find_id(float_root, "clear-right");
    lxb_dom_node_t *float_clear_both = find_id(float_root, "clear-both");
    lxb_dom_node_t *float_wide_a = find_id(float_root, "wide-a");
    lxb_dom_node_t *float_wide_b = find_id(float_root, "wide-b");
    lxb_dom_node_t *float_drop_clear = find_id(float_root, "drop-clear");
    lxb_dom_node_t *zero_wrap = find_id(float_root, "zero-wrap");
    lxb_dom_node_t *zero_blue = find_id(float_root, "zero-blue");
    lxb_dom_node_t *zero_purple = find_id(float_root, "zero-purple");
    lxb_dom_node_t *zero_fuchsia = find_id(float_root, "zero-fuchsia");
    lxb_dom_node_t *overflow_x = find_id(float_root, "overflow-x");
    lxb_dom_node_t *overflow_y = find_id(float_root, "overflow-y");
    lxb_dom_node_t *overflow_clip = find_id(float_root, "overflow-clip");
    const LayoutNodeBox *float_left_box = layout_box_for_node(
        &float_layout, float_left);
    const LayoutNodeBox *float_right_box = layout_box_for_node(
        &float_layout, float_right);
    const LayoutNodeBox *float_between_box = layout_box_for_node(
        &float_layout, float_between);
    const LayoutNodeBox *float_clear_right_box = layout_box_for_node(
        &float_layout, float_clear_right);
    const LayoutNodeBox *float_clear_both_box = layout_box_for_node(
        &float_layout, float_clear_both);
    const LayoutNodeBox *float_wide_a_box = layout_box_for_node(
        &float_layout, float_wide_a);
    const LayoutNodeBox *float_wide_b_box = layout_box_for_node(
        &float_layout, float_wide_b);
    const LayoutNodeBox *float_drop_clear_box = layout_box_for_node(
        &float_layout, float_drop_clear);
    const LayoutNodeBox *zero_wrap_box = layout_box_for_node(
        &float_layout, zero_wrap);
    const LayoutNodeBox *zero_blue_box = layout_box_for_node(
        &float_layout, zero_blue);
    const LayoutNodeBox *zero_purple_box = layout_box_for_node(
        &float_layout, zero_purple);
    const LayoutNodeBox *zero_fuchsia_box = layout_box_for_node(
        &float_layout, zero_fuchsia);
    ComputedStyle float_left_style = style_for_node(
        &float_sheet, float_left, NULL);
    ComputedStyle float_clear_both_style = style_for_node(
        &float_sheet, float_clear_both, NULL);
    ComputedStyle overflow_x_style = style_for_node(
        &float_sheet, overflow_x, NULL);
    ComputedStyle overflow_y_style = style_for_node(
        &float_sheet, overflow_y, NULL);
    ComputedStyle overflow_clip_style = style_for_node(
        &float_sheet, overflow_clip, NULL);
    CHECK(float_left_style.float_mode == FLOAT_LEFT
          && float_clear_both_style.clear_mode == CLEAR_BOTH
          && float_left_box != NULL && float_left_box->x == 0
          && float_left_box->y == 0 && float_left_box->width == 60
          && float_right_box != NULL && float_right_box->x == 190
          && float_right_box->y == 0 && float_right_box->width == 50
          && float_between_box != NULL && float_between_box->x == 0
          && float_between_box->y == 0 && float_between_box->width == 240
          && command_x(&float_layout, "BETWEEN") == 70
          && float_clear_right_box != NULL
          && float_clear_right_box->x == 0
          && float_clear_right_box->y == 30
          && float_clear_right_box->width == 240
          && command_x(&float_layout, "CLEAR-RIGHT") == 70
          && float_clear_both_box != NULL
          && float_clear_both_box->x == 0
          && float_clear_both_box->y == 40
          && float_clear_both_box->width == 240
          && command_x(&float_layout, "CLEAR-BOTH") == 0
          && float_wide_a_box != NULL && float_wide_b_box != NULL
          && float_wide_b_box->y
             == float_wide_a_box->y + float_wide_a_box->height
          && float_wide_b_box->x == float_wide_a_box->x
          && float_drop_clear_box != NULL
          && float_drop_clear_box->y
             == float_wide_b_box->y + float_wide_b_box->height
          && zero_wrap_box != NULL && zero_blue_box != NULL
          && zero_purple_box != NULL && zero_fuchsia_box != NULL
          && zero_blue_box->x == zero_wrap_box->x + 10
          && zero_purple_box->x == zero_wrap_box->x + 100
          && zero_fuchsia_box->x == zero_wrap_box->x
          && overflow_x_style.overflow_x_scroll
          && overflow_x_style.overflow_y_scroll
          && overflow_x_style.scrollbar_gutter_stable
          && overflow_y_style.overflow_x_scroll
          && overflow_y_style.overflow_y_scroll
          && overflow_clip_style.overflow_x_scroll
          && overflow_clip_style.overflow_y_scroll
          && overflow_clip_style.overflow_y_clip_only);
    layout_destroy(&float_layout);
    stylesheet_destroy(&float_sheet);
    document_destroy(&float_document);
    CHECK(budget.current == 0);

    /* CSS 2.1 10.6.7: an auto-height formatting context root grows to its
       floats' margin edges. weather.gov's "current conditions" panel is an
       overflow:hidden box holding only floats; it collapsed to its padding
       and clipped the temperature away. */
    puts("test: formatting context roots contain their floats");
    static const char bfc_page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        ".f{float:left;width:50px}"
        "#hidden{overflow:hidden;padding:10px}#hidden .f{height:80px}"
        "#flow-root{display:flow-root}#flow-root .f{height:30px;"
        "margin-bottom:5px}"
        "#float-root{float:left;width:100px}#nested{float:left;width:40px;"
        "height:60px}"
        "#after{clear:both;height:10px}"
        "#text{overflow:hidden}#text .f{height:70px}"
        "#plain{height:auto}#plain .f{height:40px}"
        "</style><body><div id=hidden><div class=f></div></div>"
        "<div id=flow-root><div class=f></div></div>"
        "<div id=float-root><div id=nested></div></div><div id=after></div>"
        "<div id=text><div class=f></div>x</div>"
        "<div id=plain><div class=f></div></div></body>";
    PocDocument bfc_document;
    Stylesheet bfc_sheet;
    LayoutDocument bfc_layout;
    CHECK(document_parse(&bfc_document, &budget, bfc_page,
                         strlen(bfc_page), strlen(bfc_page))
          && stylesheet_build(&bfc_sheet, &budget, &bfc_document, 480)
          && layout_build(&bfc_layout, &budget, &bfc_document,
                          &bfc_sheet, NULL, NULL, 480));
    lxb_dom_node_t *bfc_root = lxb_dom_interface_node(bfc_document.html);
    const LayoutNodeBox *bfc_hidden = layout_box_for_node(
        &bfc_layout, find_id(bfc_root, "hidden"));
    const LayoutNodeBox *bfc_flow_root = layout_box_for_node(
        &bfc_layout, find_id(bfc_root, "flow-root"));
    const LayoutNodeBox *bfc_float_root = layout_box_for_node(
        &bfc_layout, find_id(bfc_root, "float-root"));
    const LayoutNodeBox *bfc_after = layout_box_for_node(
        &bfc_layout, find_id(bfc_root, "after"));
    const LayoutNodeBox *bfc_text = layout_box_for_node(
        &bfc_layout, find_id(bfc_root, "text"));
    const LayoutNodeBox *bfc_plain = layout_box_for_node(
        &bfc_layout, find_id(bfc_root, "plain"));
    CHECK(bfc_hidden != NULL && bfc_flow_root != NULL
          && bfc_float_root != NULL && bfc_after != NULL
          && bfc_text != NULL && bfc_plain != NULL);
    CHECK(bfc_hidden->y == 0 && bfc_hidden->height == 100);
    /* The float's bottom margin is inside the root too. */
    CHECK(bfc_flow_root->y == 100 && bfc_flow_root->height == 35);
    CHECK(bfc_float_root->y == 135 && bfc_float_root->height == 60);
    CHECK(bfc_after->y == 195);
    CHECK(bfc_text->y == 205 && bfc_text->height == 70);
    /* A block that is not a formatting context root still lets its floats
       overflow (CSS 2.1 10.6.3). */
    CHECK(bfc_plain->y == 275 && bfc_plain->height == 0);
    layout_destroy(&bfc_layout);
    stylesheet_destroy(&bfc_sheet);
    document_destroy(&bfc_document);
    CHECK(budget.current == 0);

    puts("test: cleared formatting contexts query floats at their border edge");
    for (int margin = -10; margin <= 10; margin += 10) {
        char clear_margin_page[512];
        int count = snprintf(clear_margin_page, sizeof(clear_margin_page),
            "<!doctype html><style>body{margin:0}"
            "#float{float:left;width:480px;height:40px}"
            "#clear{clear:both;overflow:hidden;margin-top:%dpx;height:20px}"
            "</style><body><div id=float></div><div id=clear>footer</div>",
            margin);
        PocDocument clear_document = {0};
        Stylesheet clear_sheet = {0};
        LayoutDocument clear_layout = {0};
        CHECK(count > 0 && (size_t) count < sizeof(clear_margin_page)
              && document_parse(&clear_document, &budget, clear_margin_page,
                                (size_t) count, 17)
              && stylesheet_build(&clear_sheet, &budget, &clear_document, 480)
              && layout_build(&clear_layout, &budget, &clear_document,
                              &clear_sheet, NULL, NULL, 480));
        const LayoutNodeBox *cleared = layout_box_for_node(&clear_layout,
            find_id(lxb_dom_interface_node(clear_document.html), "clear"));
        CHECK(cleared != NULL && cleared->x == 0 && cleared->y == 40
              && cleared->width == 480 && cleared->height == 20);
        layout_destroy(&clear_layout);
        stylesheet_destroy(&clear_sheet);
        document_destroy(&clear_document);
        CHECK(budget.current == 0);
    }

    puts("test: positioned generated text honors its line box and alignment");
    {
        static const char generated_line_page[] =
            "<!doctype html><style>body{margin:0}"
            "#tool{position:relative;width:32px;height:44px}"
            "#tool::after{content:'M';position:absolute;left:0;right:0;"
            "top:1px;font-size:16px;line-height:44px;text-align:center}"
            "</style><body><div id=tool></div>";
        PocDocument generated_document = {0};
        Stylesheet generated_sheet = {0};
        LayoutDocument generated_layout = {0};
        CHECK(document_parse(&generated_document, &budget, generated_line_page,
                             sizeof(generated_line_page) - 1u, 17)
              && stylesheet_build(&generated_sheet, &budget,
                                  &generated_document, 480)
              && layout_build(&generated_layout, &budget, &generated_document,
                              &generated_sheet, NULL, NULL, 480));
        bool found = false;
        for (size_t i = 0; i < generated_layout.count; i++) {
            const DrawCommand *command = &generated_layout.commands[i];
            if (command->type != DRAW_TEXT || command->text_length != 1
                || command->text[0] != 'M') continue;
            CHECK(command->x == (32 - command->width) / 2
                  && command->y == 1 + (44 - command->height) / 2);
            found = true;
        }
        CHECK(found);
        layout_destroy(&generated_layout);
        stylesheet_destroy(&generated_sheet);
        document_destroy(&generated_document);
        CHECK(budget.current == 0);
    }

    puts("test: solid generated decorations retain bounded horizontal shear");
    for (int angle = -45; angle <= 90; angle += 45) {
        char page[512];
        int length = snprintf(page, sizeof(page),
            "<!doctype html><style>body{margin:0;background:white}"
            "#badge{position:relative;left:20px;top:10px;width:30px;height:20px}"
            "#badge::before{content:'';position:absolute;inset:0;"
            "background:red;transform:skew(%ddeg,0)}%s"
            "</style><body><div id=badge></div>",
            angle == 90 ? 45 : angle,
            angle == 90 ? "#badge::before{transform:none}" : "");
        PocDocument doc = {0};
        Stylesheet sheet = {0};
        LayoutDocument layout = {0};
        CHECK(length > 0 && (size_t) length < sizeof(page)
              && document_parse(&doc, &budget, page, (size_t) length, 17)
              && stylesheet_build(&sheet, &budget, &doc, 80)
              && layout_build(&layout, &budget, &doc, &sheet,
                              NULL, NULL, 80));
        TileCache cache;
        uint16_t pixels[80u * 40u];
        CHECK(tile_cache_init(&cache, &budget, &layout, 2)
              && tile_cache_set_frame(&cache, pixels, 80u * 40u)
              && tile_cache_render_frame(&cache, 0, 80, 40, NULL));
        CHECK(pixels[20u * 80u + 35u] == 0xf800u);
        if (angle != 0 && angle != 90) {
            size_t top_ink = angle < 0 ? 55u : 15u;
            size_t bottom_ink = angle < 0 ? 15u : 55u;
            CHECK(pixels[11u * 80u + top_ink] == 0xf800u
                  && pixels[28u * 80u + bottom_ink] == 0xf800u
                  && pixels[11u * 80u + bottom_ink] == 0xffffu
                  && pixels[28u * 80u + top_ink] == 0xffffu);
        } else {
            CHECK(pixels[11u * 80u + 21u] == 0xf800u
                  && pixels[11u * 80u + 15u] == 0xffffu
                  && pixels[11u * 80u + 55u] == 0xffffu);
        }
        tile_cache_destroy(&cache);
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&doc);
        CHECK(budget.current == 0);
    }

    puts("test: any command turns, and drawn back it is itself again");
    {
        DrawCommand commands[] = {
            {.type = DRAW_FILL_RECT, .x = 2, .y = 3, .width = 10, .height = 8,
             .radius = 5, .color = 0x112233, .opacity_scale = 256},
            {.type = DRAW_SHADOW_RECT, .x = 2, .y = 3, .width = 10,
             .height = 8, .opacity_scale = 128}
        };
        DrawCommand previous[2];
        memcpy(previous, commands, sizeof(commands));
        LayoutDocument span = {.budget = &budget, .commands = commands,
                               .count = 2};
        static const float quarter[4] = {0.0f, 1.0f, -1.0f, 0.0f};
        static const float back[4] = {0.0f, -1.0f, 1.0f, 0.0f};
        static const float lean[4] = {1.0f, 0.0f, 1.0f, 1.0f};
        static const float upright[4] = {1.0f, 0.0f, -1.0f, 1.0f};
        layout_turn_command_span(&span, 0, 2, 14, 14, lean);
        CHECK(commands[0].type == DRAW_TURNED && commands[0].y == 3
              && commands[0].height == 8 && commands[0].width == 18
              && commands[0].x == -2 && commands[1].type == DRAW_TURNED);
        CHECK(layout_drawn_command(&span, &commands[0])->radius == 5);
        layout_turn_command_span(&span, 0, 2, 14, 14, quarter);
        CHECK(commands[0].width == 8 && commands[0].height == 18);
        layout_turn_command_span(&span, 0, 2, 14, 14, back);
        layout_turn_command_span(&span, 0, 2, 14, 14, upright);
        CHECK(memcmp(commands, previous, sizeof(commands)) == 0);
        layout_truncate_turned(&span, 0);
    }

    puts("test: rotated solid payload survives ancestor and viewport transforms");
    for (int angle = -45; angle <= 45; angle += 90) {
        DrawCommand command = {.type = DRAW_FILL_RECT, .x = 12, .y = 12,
            .width = 16, .height = 16, .color = 0xff0000, .opacity_scale = 256};
        uint8_t flags = 0;
        LayoutDocument span = {.budget = &budget, .commands = &command,
            .command_flags = &flags, .count = 1, .capacity = 1,
            .width = 40, .height = 40, .page_background = 0xffffff};
        float side = angle < 0 ? -0.70710678f : 0.70710678f;
        const float turn[4] = {0.70710678f, side, -side, 0.70710678f};
        layout_turn_command_span(&span, 0, 1, 40, 40, turn);
        CHECK(command.type == DRAW_ROTATED_FILL
            && (command.text_length & 65535u) == 16 && command.text_length >> 16 == 16);
        layout_rotate_range_quadrants(&span, 0, 0, 0, 0, 40, 40, 1, NULL);
        layout_scale_range(&span, 0, 0, 0, 0, 40, 40, 32768, NULL);
        CHECK((command.text_length & 65535u) == 32 && command.text_length >> 16 == 32);
        CHECK(viewport_context_init(&span.viewport, 40, 40, 80, 80));
        LayoutDocument visual = {0};
        CHECK(layout_clone_visual(&visual, &span));
        CHECK((visual.commands[0].text_length & 65535u) == 64
            && visual.commands[0].text_length >> 16 == 64
            && visual.commands[0].font_size == command.font_size);
        TileCache cache = {0};
        uint16_t pixels[80u * 80u];
        CHECK(tile_cache_init(&cache, &budget, &visual, 8)
            && tile_cache_set_frame(&cache, pixels, 80u * 80u)
            && tile_cache_render_frame(&cache, 0, 80, 80, NULL));
        CHECK(pixels[40u * 80u + 40u] == 0xf800u
            && pixels[4u * 80u + 4u] != 0xf800u);
        tile_cache_destroy(&cache);
        layout_destroy(&visual);
    }

    {
        const char html[] =
            "<style>body{margin:0}section{display:flex;height:200px}"
            "main{display:flex;flex-direction:column;flex:1}"
            "article{flex:1;min-height:0;display:flex;flex-direction:column;position:relative}"
            "#inner{position:relative;flex-grow:1}aside{position:absolute;bottom:0;height:30px}"
            "footer{display:flex}footer div{height:50px}</style>"
            "<section><main><article id=panel><aside id=bar></aside>"
            "<div id=inner><div style='position:absolute;inset:0'></div></div>"
            "</article><footer id=foot><div>footer</div></footer></main></section>"
            "<section style='align-items:center'><main style='max-height:100%;overflow:auto'>"
            "<article id=list style='overflow-y:auto'><div style='height:240px;flex-shrink:0'></div>"
            "</article><footer id=buttons><div>buttons</div></footer></main></section>"
            "<div id=meter style='width:90px;display:flex;flex-direction:column'>"
            "<div style='text-align:center;min-width:0;max-width:100%'>"
            "0123456789012345678901234567890123456</div></div>";
        PocDocument doc;
        Stylesheet sheet;
        LayoutDocument layout;
        CHECK(document_parse(&doc, &budget, html, strlen(html), strlen(html))
            && stylesheet_build(&sheet, &budget, &doc, 480)
            && layout_build(&layout, &budget, &doc, &sheet, NULL, NULL, 480));
        lxb_dom_node_t *root = lxb_dom_interface_node(doc.html);
        static const struct { const char *id; int y, height; } expected[] = {
            {"panel", 0, 150}, {"inner", 0, 150}, {"bar", 120, 30},
            {"foot", 150, 50}, {"list", 200, 150}, {"buttons", 350, 50}
        };
        for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
            const LayoutNodeBox *box = layout_box_for_node(&layout, find_id(root, expected[i].id));
            CHECK(box && box->y == expected[i].y && box->height == expected[i].height);
        }
        const LayoutNodeBox *meter = layout_box_for_node(&layout, find_id(root, "meter"));
        CHECK(meter && meter->content_width > meter->client_width);
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&doc);
    }
    {
        unsigned char rgba[] = {255,0,0,255, 0,0,255,255};
        ImageResource layer = {.is_canvas = true, .width = 2, .height = 1, .pixels = rgba};
        const char html[] =
            "<style>canvas{position:absolute;top:10px;left:20px;width:20px;height:10px;"
            "transform-origin:left top;transform:rotate(45deg)}</style>"
            "<canvas id=layer width=2 height=1></canvas>";
        PocDocument doc;
        Stylesheet sheet;
        LayoutDocument layout;
        CHECK(document_parse(&doc, &budget, html, strlen(html), strlen(html)));
        layer.node = find_id(lxb_dom_interface_node(doc.html), "layer");
        ImageResources images = {.items = &layer, .count = 1};
        CHECK(stylesheet_build(&sheet, &budget, &doc, 480)
            && layout_build(&layout, &budget, &doc, &sheet, NULL, &images, 480));
        const LayoutNodeBox *box = layout_box_for_node(&layout, layer.node);
        CHECK(box && box->x == 12 && box->y == 10 && box->width == 23 && box->height == 22);
        LayoutNodeBox original;
        layout_box_untransformed(&layout, box, &original);
        CHECK(original.x == 20 && original.y == 10 && original.width == 20 && original.height == 10);
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&doc);
        DrawCommand cmd = {.type = DRAW_IMAGE, .image = &layer,
            .x = 10, .y = 15, .width = 20, .height = 10, .opacity_scale = 256};
        uint8_t flags = 0;
        LayoutDocument span = {.budget = &budget, .commands = &cmd,
            .command_flags = &flags, .count = 1, .capacity = 1,
            .width = 40, .height = 40, .page_background = 0xffffff};
        static const float turn[4] = {0.70710678f, 0.70710678f, -0.70710678f,
                                      0.70710678f};
        layout_turn_command_span(&span, 0, 1, 40, 40, turn);
        TileCache cache = {0};
        uint16_t pixels[40u * 40u];
        CHECK(tile_cache_init(&cache, &budget, &span, 4)
            && tile_cache_set_frame(&cache, pixels, 40u * 40u)
            && tile_cache_render_frame(&cache, 0, 40, 40, NULL));
        CHECK(pixels[14 * 40 + 14] == 0xf800 && pixels[25 * 40 + 25] == 0x001f
            && pixels[24 * 40 + 11] == 0xffff);
        tile_cache_destroy(&cache);
    }
    /* CSS 2.1 10.4: a float's percentage min/max-width refer to its
       containing block, not to the float's own shrink-to-fit width.
       weather.gov's header logos are floats with max-width 7% / 17.7%
       around width:100% images; they shrank to a few pixels. */
    puts("test: float percentage min/max-width use the containing block");
    static const char float_percent_page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        "#max{float:left;max-width:50%}#max div{width:300px;height:10px}"
        "#min{float:left;clear:left;min-width:25%;height:10px}"
        "#fixed{float:right;clear:right;width:300px;max-width:40%;"
        "height:10px}"
        "</style><body><div id=max><div></div></div>"
        "<div id=min>x</div><div id=fixed></div></body>";
    PocDocument fp_document;
    Stylesheet fp_sheet;
    LayoutDocument fp_layout;
    CHECK(document_parse(&fp_document, &budget, float_percent_page,
                         strlen(float_percent_page),
                         strlen(float_percent_page))
          && stylesheet_build(&fp_sheet, &budget, &fp_document, 480)
          && layout_build(&fp_layout, &budget, &fp_document,
                          &fp_sheet, NULL, NULL, 480));
    lxb_dom_node_t *fp_root = lxb_dom_interface_node(fp_document.html);
    const LayoutNodeBox *fp_max = layout_box_for_node(
        &fp_layout, find_id(fp_root, "max"));
    const LayoutNodeBox *fp_min = layout_box_for_node(
        &fp_layout, find_id(fp_root, "min"));
    const LayoutNodeBox *fp_fixed = layout_box_for_node(
        &fp_layout, find_id(fp_root, "fixed"));
    CHECK(fp_max != NULL && fp_min != NULL && fp_fixed != NULL);
    CHECK(fp_max->x == 0 && fp_max->width == 240);
    CHECK(fp_min->x == 0 && fp_min->width == 120);
    /* The exclusion and the box agree: right-aligned at 40% of 480. */
    CHECK(fp_fixed->width == 192 && fp_fixed->x == 480 - 192);
    layout_destroy(&fp_layout);
    stylesheet_destroy(&fp_sheet);
    document_destroy(&fp_document);
    CHECK(budget.current == 0);

    /* The clearfix idiom: a block-level ::after with clear:both sits below
       the floats it clears, so the container grows to contain them; a
       content:" " table holds only collapsible white space and creates no
       line box (CSS 2.1 9.5.2, CSS Text 4.1.1). Bootstrap's navbar header
       and weather.gov's page header depend on both. */
    puts("test: generated clearfix boxes clear floats and collapse spaces");
    static const char clearfix_page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        ".cf:before,.cf:after{content:\" \";display:table}"
        ".cf:after{clear:both}"
        ".f{float:right;width:40px;height:34px;margin:8px}"
        "#block:after{content:\"\";display:block;clear:both}"
        "#left:after{content:\"\";display:block;clear:left}"
        "#pre:before{content:\" \";display:block;white-space:pre}"
        "</style><body><div id=table class=cf><div class=f></div></div>"
        "<div id=block><div class=f></div></div>"
        "<div id=left><div class=f></div></div>"
        "<div id=next style=\"clear:both\"></div>"
        "<div id=pre></div><div id=spaces class=cf></div></body>";
    PocDocument cf_document;
    Stylesheet cf_sheet;
    LayoutDocument cf_layout;
    CHECK(document_parse(&cf_document, &budget, clearfix_page,
                         strlen(clearfix_page), strlen(clearfix_page))
          && stylesheet_build(&cf_sheet, &budget, &cf_document, 480)
          && layout_build(&cf_layout, &budget, &cf_document,
                          &cf_sheet, NULL, NULL, 480));
    lxb_dom_node_t *cf_root = lxb_dom_interface_node(cf_document.html);
    const LayoutNodeBox *cf_table = layout_box_for_node(
        &cf_layout, find_id(cf_root, "table"));
    const LayoutNodeBox *cf_block = layout_box_for_node(
        &cf_layout, find_id(cf_root, "block"));
    const LayoutNodeBox *cf_left = layout_box_for_node(
        &cf_layout, find_id(cf_root, "left"));
    const LayoutNodeBox *cf_next = layout_box_for_node(
        &cf_layout, find_id(cf_root, "next"));
    const LayoutNodeBox *cf_pre = layout_box_for_node(
        &cf_layout, find_id(cf_root, "pre"));
    const LayoutNodeBox *cf_spaces = layout_box_for_node(
        &cf_layout, find_id(cf_root, "spaces"));
    CHECK(cf_table != NULL && cf_block != NULL && cf_left != NULL
          && cf_next != NULL && cf_pre != NULL && cf_spaces != NULL);
    CHECK(cf_table->y == 0 && cf_table->height == 50);
    CHECK(cf_block->y == 50 && cf_block->height == 50);
    /* clear:left does not clear a right float, which still overflows. */
    CHECK(cf_left->y == 100 && cf_left->height == 0);
    CHECK(cf_next->y == 150);
    /* A preserved space does form a line. */
    CHECK(cf_pre->height > 0);
    CHECK(cf_spaces->height == 0);
    layout_destroy(&cf_layout);
    stylesheet_destroy(&cf_sheet);
    document_destroy(&cf_document);
    CHECK(budget.current == 0);

    /* Earlier floats that are already cleared must not take the bounded
       active-float slots of later ones (weather.gov's footer columns and
       link blocks sit below a header of floats): the third full-width
       float overlapped the first once its exclusion was dropped. A
       formatting context root also starts with none of the enclosing
       context's floats (CSS 2.1 9.4.1). */
    puts("test: cleared floats do not evict later float exclusions");
    static const char rows_page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        ".row{float:left;position:relative;width:33%;height:64px;"
        "margin-bottom:16px;box-sizing:border-box;padding:0 16px}"
        "</style><body><div class=row id=r1></div><div class=row id=r2></div>"
        "<div class=row id=r3></div><div class=row id=r4></div><div class=row id=r5></div>"
        "<div class=row id=r6></div><div class=row id=r7></div><div class=row id=r8></div>"
        "<div class=row id=r9></div><div class=row id=r10></div></body>";
    PocDocument rows_document;
    Stylesheet rows_sheet;
    LayoutDocument rows_layout;
    CHECK(document_parse(&rows_document, &budget, rows_page,
                         strlen(rows_page), strlen(rows_page))
          && stylesheet_build(&rows_sheet, &budget, &rows_document, 480)
          && layout_build(&rows_layout, &budget, &rows_document,
                          &rows_sheet, NULL, NULL, 480));
    lxb_dom_node_t *rows_root = lxb_dom_interface_node(rows_document.html);
    for (int i = 0; i < 10; i++) {
        char id[8];
        snprintf(id, sizeof(id), "r%d", i + 1);
        const LayoutNodeBox *box = layout_box_for_node(
            &rows_layout, find_id(rows_root, id));
        CHECK(box != NULL && box->y == (i / 3) * 80);
    }
    layout_destroy(&rows_layout);
    stylesheet_destroy(&rows_sheet);
    document_destroy(&rows_document);
    CHECK(budget.current == 0);
    static const char trailing_float_page[] =
        "<!doctype html><style>body{margin:0;padding:0;width:100px}"
        "#input{display:inline-block;width:100px;height:40px;margin-right:-30px;vertical-align:top}"
        "#submit{float:right;width:30px;height:40px;position:relative;right:-30px}"
        "#after{clear:both;height:10px}</style><body>"
        "<div id=input></div><div id=submit></div><div id=after></div></body>";
    PocDocument trailing_document;
    Stylesheet trailing_sheet;
    LayoutDocument trailing_layout;
    CHECK(document_parse(&trailing_document, &budget, trailing_float_page,
                         strlen(trailing_float_page), strlen(trailing_float_page))
          && stylesheet_build(&trailing_sheet, &budget, &trailing_document, 480)
          && layout_build(&trailing_layout, &budget, &trailing_document,
                          &trailing_sheet, NULL, NULL, 480));
    lxb_dom_node_t *trailing_root = lxb_dom_interface_node(trailing_document.html);
    const LayoutNodeBox *trailing_input = layout_box_for_node(
        &trailing_layout, find_id(trailing_root, "input"));
    const LayoutNodeBox *trailing_submit = layout_box_for_node(
        &trailing_layout, find_id(trailing_root, "submit"));
    const LayoutNodeBox *trailing_after = layout_box_for_node(
        &trailing_layout, find_id(trailing_root, "after"));
    CHECK(trailing_input != NULL && trailing_submit != NULL && trailing_after != NULL);
    CHECK(trailing_submit->y == trailing_input->y && trailing_submit->x == 100
          && trailing_after->y >= 40);
    layout_destroy(&trailing_layout);
    stylesheet_destroy(&trailing_sheet);
    document_destroy(&trailing_document);
    CHECK(budget.current == 0);
    static const char slots_page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        ".s{float:left;width:10px;height:10px}"
        ".w{float:left;width:100%;height:20px}"
        "#bfc{overflow:hidden}#clear{clear:both}"
        "</style><body><div class=s></div><div class=s></div>"
        "<div class=s></div><div class=s></div><div class=s></div>"
        "<div class=s></div><div class=s></div><div id=clear></div>"
        "<div id=bfc><div class=w id=b1></div><div class=w id=b2></div>"
        "<div class=w id=b3></div></div>"
        "<div id=plain><div class=w id=p1></div><div class=w id=p2></div>"
        "<div class=w id=p3></div></div></body>";
    PocDocument sl_document;
    Stylesheet sl_sheet;
    LayoutDocument sl_layout;
    CHECK(document_parse(&sl_document, &budget, slots_page,
                         strlen(slots_page), strlen(slots_page))
          && stylesheet_build(&sl_sheet, &budget, &sl_document, 480)
          && layout_build(&sl_layout, &budget, &sl_document,
                          &sl_sheet, NULL, NULL, 480));
    lxb_dom_node_t *sl_root = lxb_dom_interface_node(sl_document.html);
    const char *const sl_ids[] = {"b1", "b2", "b3", "p1", "p2", "p3"};
    for (size_t i = 0; i < 6; i++) {
        const LayoutNodeBox *box = layout_box_for_node(
            &sl_layout, find_id(sl_root, sl_ids[i]));
        CHECK(box != NULL);
        /* Stacked one below the other from y=10: three in the overflow
           root (which contains them), then three in the plain block. */
        CHECK(box->x == 0 && box->width == 480
              && box->y == 10 + 20 * (int) i);
    }
    layout_destroy(&sl_layout);
    stylesheet_destroy(&sl_sheet);
    document_destroy(&sl_document);
    CHECK(budget.current == 0);

    /* HTML 15.3.7/15.3.8 UA rules: lists have 1em block margins (none when
       nested) and 40px inline-start padding; dd, blockquote and figure
       indent by 40px. An outside marker ends one space (its counter-style
       suffix) before the item's content edge. Tilefinch had none of these,
       so weather.gov's headlines put an inline bullet at the left edge. */
    puts("test: UA list and indentation defaults with hanging markers");
    static const char lists_page[] =
        "<!doctype html><style>body{margin:0;padding:0;"
        "font:10px/10px sans-serif}</style><body>"
        "<ul id=ul><li id=li>A</li><li>B<ol id=ol2><li id=li2>C</li></ol>"
        "</li></ul><dl id=dl><dt id=dt>T</dt><dd id=dd>D</dd></dl>"
        "<blockquote id=bq>Q</blockquote><figure id=fig>G</figure>"
        "</body>";
    PocDocument ls_document;
    Stylesheet ls_sheet;
    LayoutDocument ls_layout;
    CHECK(document_parse(&ls_document, &budget, lists_page,
                         strlen(lists_page), strlen(lists_page))
          && stylesheet_build(&ls_sheet, &budget, &ls_document, 480)
          && layout_build(&ls_layout, &budget, &ls_document,
                          &ls_sheet, NULL, NULL, 480));
    lxb_dom_node_t *ls_root = lxb_dom_interface_node(ls_document.html);
    const LayoutNodeBox *ls_ul = layout_box_for_node(
        &ls_layout, find_id(ls_root, "ul"));
    const LayoutNodeBox *ls_li = layout_box_for_node(
        &ls_layout, find_id(ls_root, "li"));
    const LayoutNodeBox *ls_ol2 = layout_box_for_node(
        &ls_layout, find_id(ls_root, "ol2"));
    const LayoutNodeBox *ls_li2 = layout_box_for_node(
        &ls_layout, find_id(ls_root, "li2"));
    const LayoutNodeBox *ls_dl = layout_box_for_node(
        &ls_layout, find_id(ls_root, "dl"));
    const LayoutNodeBox *ls_dt = layout_box_for_node(
        &ls_layout, find_id(ls_root, "dt"));
    const LayoutNodeBox *ls_dd = layout_box_for_node(
        &ls_layout, find_id(ls_root, "dd"));
    const LayoutNodeBox *ls_bq = layout_box_for_node(
        &ls_layout, find_id(ls_root, "bq"));
    const LayoutNodeBox *ls_fig = layout_box_for_node(
        &ls_layout, find_id(ls_root, "fig"));
    CHECK(ls_ul != NULL && ls_li != NULL && ls_ol2 != NULL
          && ls_li2 != NULL && ls_dl != NULL && ls_dt != NULL
          && ls_dd != NULL && ls_bq != NULL && ls_fig != NULL);
    CHECK(ls_ul->x == 0 && ls_ul->y == 10 && ls_ul->height == 30);
    CHECK(ls_li->x == 40 && ls_li->width == 440);
    /* The nested list has no block margins but is indented again. */
    CHECK(ls_ol2->x == 40 && ls_ol2->y == 30 && ls_li2->x == 80);
    /* ul's bottom and dl's top margins collapse to one em. */
    CHECK(ls_dl->x == 0 && ls_dl->y == 50 && ls_dt->x == 0
          && ls_dd->x == 40 && ls_dd->width == 440);
    CHECK(ls_bq->x == 40 && ls_bq->width == 400 && ls_bq->y == 80);
    CHECK(ls_fig->x == 40 && ls_fig->width == 400 && ls_fig->y == 100);
    const DrawCommand *ls_bullet = text_command(&ls_layout, "\xe2\x80\xa2");
    CHECK(ls_bullet != NULL && ls_bullet->y == 10);
    CHECK(ls_bullet->x > 20 && ls_bullet->x + ls_bullet->width < 40);
    layout_destroy(&ls_layout);
    stylesheet_destroy(&ls_sheet);
    document_destroy(&ls_document);
    CHECK(budget.current == 0);

    /* CSS Fonts 4 2.5: font-size keywords. The longhand fell through to
       an unknown-value 14px, so weather.gov's font-size:smaller zone link
       came out larger than its 12px parent instead of 10px. */
    puts("test: font-size absolute and relative keywords");
    static const char keywords_page[] =
        "<!doctype html><style>#p{font-size:12px}#s{font-size:small}"
        "#xl{font-size:x-large}#sm{font-size:smaller}"
        "#lg{font-size:larger}#xxs{font-size:xx-small}"
        "#short{font:smaller sans-serif}</style><body><div id=p>"
        "<span id=s>a</span><span id=xl>b</span><span id=sm>c</span>"
        "<span id=lg>d</span><span id=xxs>e</span><span id=short>f</span>"
        "</div></body>";
    PocDocument fk_document;
    Stylesheet fk_sheet;
    CHECK(document_parse(&fk_document, &budget, keywords_page,
                         strlen(keywords_page), strlen(keywords_page))
          && stylesheet_build(&fk_sheet, &budget, &fk_document, 480));
    lxb_dom_node_t *fk_root = lxb_dom_interface_node(fk_document.html);
    ComputedStyle fk_parent = style_for_node(
        &fk_sheet, find_id(fk_root, "p"), NULL);
    const char *const fk_ids[] = {"s", "xl", "sm", "lg", "xxs", "short"};
    /* 26.6 fixed point: 13, 24, 12/1.2, 12*1.2, 9, 12/1.2 px. */
    const int fk_expected[] = {13 * 64, 24 * 64, 640, 922, 9 * 64, 640};
    CHECK(computed_style_font_size_fixed(&fk_parent) == 12 * 64);
    for (size_t i = 0; i < 6; i++) {
        ComputedStyle child = style_for_node(
            &fk_sheet, find_id(fk_root, fk_ids[i]), &fk_parent);
        int size = computed_style_font_size_fixed(&child);
        CHECK(size >= fk_expected[i] - 2 && size <= fk_expected[i] + 2);
    }
    stylesheet_destroy(&fk_sheet);
    document_destroy(&fk_document);
    CHECK(budget.current == 0);

    /* CSS 2.1 10.8.1: atomic inline boxes sit on the line baseline (an
       empty inline-block's baseline is its bottom margin edge, an
       inline-block with text uses its last line's), vertical-align:middle
       centres a box on the parent's baseline raised by half an x-height, and
       in standards mode a line holding atomic boxes keeps the strut, so the
       descender space remains below them. Tilefinch top-aligned every
       atomic box: weather.gov's search row and image-only lines differed. */
    puts("test: atomic inline boxes align to the line baseline");
    static const char baseline_page[] =
        "<!doctype html><style>body{margin:0;padding:0;"
        "font:10px/10px sans-serif}"
        ".b{display:inline-block;width:20px;height:40px}"
        "#mid .b{vertical-align:middle}#top .b{vertical-align:top}"
        "#big{display:inline-block;font-size:30px;line-height:30px}"
        "</style><body><div id=alone>x</div>"
        "<div id=base>y<span class=b id=b1></span></div>"
        "<div id=mid>z<span class=b id=b2></span></div>"
        "<div id=top>w<span class=b id=b3></span></div>"
        "<div id=texts><span id=big>B</span>s</div></body>";
    PocDocument bl_document;
    Stylesheet bl_sheet;
    LayoutDocument bl_layout;
    CHECK(document_parse(&bl_document, &budget, baseline_page,
                         strlen(baseline_page), strlen(baseline_page))
          && stylesheet_build(&bl_sheet, &budget, &bl_document, 480)
          && layout_build(&bl_layout, &budget, &bl_document,
                          &bl_sheet, NULL, NULL, 480));
    lxb_dom_node_t *bl_root = lxb_dom_interface_node(bl_document.html);
    const LayoutNodeBox *bl_base = layout_box_for_node(
        &bl_layout, find_id(bl_root, "base"));
    const LayoutNodeBox *bl_mid = layout_box_for_node(
        &bl_layout, find_id(bl_root, "mid"));
    const LayoutNodeBox *bl_top = layout_box_for_node(
        &bl_layout, find_id(bl_root, "top"));
    const LayoutNodeBox *bl_b1 = layout_box_for_node(
        &bl_layout, find_id(bl_root, "b1"));
    const LayoutNodeBox *bl_b2 = layout_box_for_node(
        &bl_layout, find_id(bl_root, "b2"));
    const LayoutNodeBox *bl_b3 = layout_box_for_node(
        &bl_layout, find_id(bl_root, "b3"));
    const DrawCommand *bl_x = text_command(&bl_layout, "x");
    const DrawCommand *bl_y = text_command(&bl_layout, "y");
    const DrawCommand *bl_z = text_command(&bl_layout, "z");
    const DrawCommand *bl_w = text_command(&bl_layout, "w");
    const DrawCommand *bl_big = text_command(&bl_layout, "B");
    const DrawCommand *bl_small = text_command(&bl_layout, "s");
    CHECK(bl_base != NULL && bl_mid != NULL && bl_top != NULL
          && bl_b1 != NULL && bl_b2 != NULL && bl_b3 != NULL
          && bl_x != NULL && bl_y != NULL && bl_z != NULL && bl_w != NULL
          && bl_big != NULL && bl_small != NULL);
    /* The text baseline (x's offset within its own 10px line) is found
       again at the empty inline-block's bottom edge. */
    int bl_text_baseline = 40 - (bl_y->y - bl_base->y);
    CHECK(bl_b1->y == bl_base->y && bl_y->y > bl_base->y);
    CHECK(bl_text_baseline > 0 && bl_text_baseline <= 10);
    /* The strut's descent stays below the box. */
    CHECK(bl_base->height > 40 && bl_base->height < 50);
    /* middle: the box straddles the baseline, so the text sits lower than
       the box top but well above its bottom. */
    CHECK(bl_b2->y == bl_mid->y && bl_z->y > bl_mid->y
          && bl_z->y - bl_mid->y < 40 - bl_text_baseline);
    /* top: the box hangs from the line top; the text keeps its own line. */
    CHECK(bl_b3->y == bl_top->y && bl_w->y == bl_top->y
          && bl_top->height == 40);
    /* An inline-block's baseline is its text's: the small run moves down
       to the big glyphs' baseline. */
    CHECK(bl_small->y > bl_big->y);
    layout_destroy(&bl_layout);
    stylesheet_destroy(&bl_sheet);
    document_destroy(&bl_document);
    CHECK(budget.current == 0);

    puts("test: quirks-mode atomic-only lines have no strut");
    static const char quirks_page[] =
        "<style>body{margin:0;padding:0;font:10px/10px sans-serif}"
        "</style><body><div id=q><span style=\"display:inline-block;"
        "width:20px;height:40px\"></span></div></body>";
    PocDocument qk_document;
    Stylesheet qk_sheet;
    LayoutDocument qk_layout;
    CHECK(document_parse(&qk_document, &budget, quirks_page,
                         strlen(quirks_page), strlen(quirks_page))
          && stylesheet_build(&qk_sheet, &budget, &qk_document, 480)
          && layout_build(&qk_layout, &budget, &qk_document,
                          &qk_sheet, NULL, NULL, 480));
    const LayoutNodeBox *qk_box = layout_box_for_node(
        &qk_layout, find_id(lxb_dom_interface_node(qk_document.html), "q"));
    CHECK(qk_box != NULL && qk_box->height == 40);
    layout_destroy(&qk_layout);
    stylesheet_destroy(&qk_sheet);
    document_destroy(&qk_document);
    CHECK(budget.current == 0);

    /* Form controls: min/max-width apply to text fields (weather.gov's
       search box is 45% capped at 11em); a push button's auto size is its
       label plus its own padding and borders on one line of its
       line-height, exactly like a <button> with the same rules; select is
       an inline-block menulist; an inline-block's percentage max-width
       refers to its containing block. */
    puts("test: form control sizing and inline-block percentage basis");
    static const char controls_page[] =
        "<!doctype html><style>body{margin:0;padding:0;"
        "font:12px/1.5 sans-serif}"
        "#field{width:45%;max-width:132px;box-sizing:border-box}"
        ".btn{padding:6px 12px;font-size:14px;line-height:20px;"
        "border:1px solid #ccc}"
        "#ib{display:inline-block;width:300px;max-width:50%}"
        ".single{font-size:14px;line-height:18px;padding:9px 10px;border:0}"
        "#fixed-field{height:25px;box-sizing:border-box}"
        "#short-field{line-height:7px}"
        "</style><body><div><input id=field type=text></div>"
        "<div><input id=submit class=btn type=submit value=Go></div>"
        "<div><button id=button class=btn>Go</button></div>"
        "<div><span id=ib>i</span></div><select id=menu>"
        "<option>One</option></select><div><input id=tall-field class=single type=email>"
        "<input id=fixed-field class=single><input id=short-field class=single></div></body>";
    PocDocument fc_document;
    Stylesheet fc_sheet;
    LayoutDocument fc_layout;
    CHECK(document_parse(&fc_document, &budget, controls_page,
                         strlen(controls_page), strlen(controls_page))
          && stylesheet_build(&fc_sheet, &budget, &fc_document, 480)
          && layout_build(&fc_layout, &budget, &fc_document,
                          &fc_sheet, NULL, NULL, 480));
    lxb_dom_node_t *fc_root = lxb_dom_interface_node(fc_document.html);
    const LayoutNodeBox *fc_field = layout_box_for_node(
        &fc_layout, find_id(fc_root, "field"));
    const LayoutNodeBox *fc_submit = layout_box_for_node(
        &fc_layout, find_id(fc_root, "submit"));
    const LayoutNodeBox *fc_button = layout_box_for_node(
        &fc_layout, find_id(fc_root, "button"));
    const LayoutNodeBox *fc_ib = layout_box_for_node(
        &fc_layout, find_id(fc_root, "ib"));
    CHECK(fc_field != NULL && fc_submit != NULL && fc_button != NULL
          && fc_ib != NULL);
    CHECK(fc_field->width == 132);
    CHECK(fc_submit->height == 34 && fc_button->height == 34);
    CHECK(fc_submit->width == fc_button->width && fc_submit->width > 26
          && fc_submit->width < 60);
    CHECK(fc_ib->width == 240);
    const LayoutNodeBox *fc_tall = layout_box_for_node(&fc_layout, find_id(fc_root, "tall-field"));
    const LayoutNodeBox *fc_fixed = layout_box_for_node(&fc_layout, find_id(fc_root, "fixed-field"));
    const LayoutNodeBox *fc_short = layout_box_for_node(&fc_layout, find_id(fc_root, "short-field"));
    CHECK(fc_tall && fc_fixed && fc_short
          && fc_tall->height == 36 && fc_fixed->height == 25 && fc_short->height == 34);
    ComputedStyle fc_body = style_for_node(
        &fc_sheet, find_id(fc_root, "field")->parent->parent, NULL);
    ComputedStyle fc_menu = style_for_node(
        &fc_sheet, find_id(fc_root, "menu"), &fc_body);
    ComputedStyle fc_field_style = style_for_node(
        &fc_sheet, find_id(fc_root, "field"), &fc_body);
    CHECK(fc_menu.display == DISPLAY_INLINE_BLOCK);
    /* Controls do not inherit the page's line-height (UA font reset). */
    CHECK(fc_field_style.line_height == 0);
    layout_destroy(&fc_layout);
    stylesheet_destroy(&fc_sheet);
    document_destroy(&fc_document);
    CHECK(budget.current == 0);

    /* CSS 2.1 10.8.1: a unitless line-height inherits as the number, so a
       larger child font gets a proportionally taller line. Tilefinch
       inherited the parent's computed pixels (Bootstrap's 1.42857 body
       gave every heading a 17px line). */
    puts("test: unitless line-height inherits as a factor");
    static const char factor_page[] =
        "<!doctype html><style>#p{font:12px/1.5 sans-serif}"
        "#c{font-size:20px}#px{font:12px/18px sans-serif}"
        "#pxc{font-size:20px}</style><body><div id=p><div id=c>a</div>"
        "</div><div id=px><div id=pxc>b</div></div></body>";
    PocDocument lf_document;
    Stylesheet lf_sheet;
    CHECK(document_parse(&lf_document, &budget, factor_page,
                         strlen(factor_page), strlen(factor_page))
          && stylesheet_build(&lf_sheet, &budget, &lf_document, 480));
    lxb_dom_node_t *lf_root = lxb_dom_interface_node(lf_document.html);
    ComputedStyle lf_p = style_for_node(&lf_sheet, find_id(lf_root, "p"),
                                        NULL);
    ComputedStyle lf_c = style_for_node(&lf_sheet, find_id(lf_root, "c"),
                                        &lf_p);
    ComputedStyle lf_px = style_for_node(&lf_sheet, find_id(lf_root, "px"),
                                         NULL);
    ComputedStyle lf_pxc = style_for_node(
        &lf_sheet, find_id(lf_root, "pxc"), &lf_px);
    CHECK(lf_p.line_height == 18 && lf_c.line_height == 30);
    /* A length inherits as the length. */
    CHECK(lf_px.line_height == 18 && lf_pxc.line_height == 18);
    stylesheet_destroy(&lf_sheet);
    document_destroy(&lf_document);
    CHECK(budget.current == 0);

    /* A content:" " table pseudo (Bootstrap's clearfix ::after) is a
       formatting context root: the last child's bottom margin stays
       inside the container instead of collapsing through it. Floats
       that ended above a block are not inherited into it, so the floats
       it propagates are all still contained by a clearfix around them. */
    puts("test: table clearfix keeps margins and contains every float");
    static const char contain_page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        ".cf:after{content:\" \";display:table;clear:both}"
        "#last{height:10px;margin-bottom:20px}"
        ".s{float:left;width:10px;height:10px}"
        ".f{float:left;width:200px;height:20px}"
        "#clear{clear:both}</style><body>"
        "<div id=keep class=cf><div id=last></div></div><div id=next></div>"
        "<div class=s></div><div class=s></div><div class=s></div>"
        "<div class=s></div><div class=s></div><div class=s></div>"
        "<div class=s></div><div id=clear></div>"
        "<div id=box class=cf><div><div class=f></div><div class=f></div>"
        "<div class=f></div><div class=f></div><div class=f></div>"
        "<div class=f></div></div></div></body>";
    PocDocument ct_document;
    Stylesheet ct_sheet;
    LayoutDocument ct_layout;
    CHECK(document_parse(&ct_document, &budget, contain_page,
                         strlen(contain_page), strlen(contain_page))
          && stylesheet_build(&ct_sheet, &budget, &ct_document, 480)
          && layout_build(&ct_layout, &budget, &ct_document,
                          &ct_sheet, NULL, NULL, 480));
    lxb_dom_node_t *ct_root = lxb_dom_interface_node(ct_document.html);
    const LayoutNodeBox *ct_keep = layout_box_for_node(
        &ct_layout, find_id(ct_root, "keep"));
    const LayoutNodeBox *ct_next = layout_box_for_node(
        &ct_layout, find_id(ct_root, "next"));
    const LayoutNodeBox *ct_box = layout_box_for_node(
        &ct_layout, find_id(ct_root, "box"));
    CHECK(ct_keep != NULL && ct_next != NULL && ct_box != NULL);
    CHECK(ct_keep->y == 0 && ct_keep->height == 30 && ct_next->y == 30);
    /* Six 200px floats, two per 480px row, three rows of 20px. */
    CHECK(ct_box->height == 60);
    layout_destroy(&ct_layout);
    stylesheet_destroy(&ct_sheet);
    document_destroy(&ct_document);
    CHECK(budget.current == 0);

    /* CSS Backgrounds 3 7.1: box-shadow is ink overflow and never extends
       the scrollable area. weather.gov's <main> carries a 6px shadow,
       which made the document scroll past its last box onto the body
       colour. */
    puts("test: box-shadow does not extend scrollable overflow");
    static const char shadow_page[] =
        "<!doctype html><style>html,body{margin:0;padding:0}"
        "#m{height:400px;box-shadow:0 0 5px 1px #333}"
        "#w{width:470px;height:20px;box-shadow:12px 0 0 4px #333}"
        "</style><body><div id=w></div><div id=m></div></body>";
    PocDocument sh_document;
    Stylesheet sh_sheet;
    LayoutDocument sh_layout;
    CHECK(document_parse(&sh_document, &budget, shadow_page,
                         strlen(shadow_page), strlen(shadow_page))
          && stylesheet_build(&sh_sheet, &budget, &sh_document, 480)
          && layout_build(&sh_layout, &budget, &sh_document,
                          &sh_sheet, NULL, NULL, 480));
    bool sh_painted = false;
    for (size_t i = 0; i < sh_layout.count; i++) {
        sh_painted |= sh_layout.commands[i].type == DRAW_SHADOW_RECT;
    }
    CHECK(sh_painted && sh_layout.height == 420
          && sh_layout.scroll_width == 480);
    layout_destroy(&sh_layout);
    stylesheet_destroy(&sh_sheet);
    document_destroy(&sh_document);
    CHECK(budget.current == 0);

    puts("test: text-decoration cascade, propagation, clipping, and transform");
    /* A collapsed absolute menu can retain a tall subtree. Its local
       scroller must not add empty screens after the document footer. */
    static const char clipped_menu_page[] =
        "<!doctype html><style>html,body{margin:0;padding:0}"
        "main{height:400px}footer{height:40px;position:relative}"
        "#menu{position:absolute;top:0;height:1px;overflow:hidden auto}"
        "#menu>div{height:2100px;background:red}"
        "</style><body><main>Article</main><footer>Footer"
        "<div id=menu><div>Menu contents</div></div></footer></body>";
    PocDocument clipped_menu_document;
    Stylesheet clipped_menu_sheet;
    LayoutDocument clipped_menu_layout;
    CHECK(document_parse(&clipped_menu_document, &budget, clipped_menu_page,
            strlen(clipped_menu_page), 113)
        && stylesheet_build(&clipped_menu_sheet, &budget, &clipped_menu_document, 480)
        && layout_build(&clipped_menu_layout, &budget, &clipped_menu_document,
            &clipped_menu_sheet, NULL, NULL, 480));
    CHECK(clipped_menu_layout.height == 440);
    const LayoutNodeBox *clipped_menu_box = layout_box_for_node(
        &clipped_menu_layout, find_id(document_body_node(&clipped_menu_document), "menu"));
    CHECK(clipped_menu_box != NULL && clipped_menu_box->clips_y
        && clipped_menu_box->content_height >= 2100);
    layout_destroy(&clipped_menu_layout);
    stylesheet_destroy(&clipped_menu_sheet);
    document_destroy(&clipped_menu_document);
    CHECK(budget.current == 0);

    /* Absolute content whose containing block lies above a clip can escape
       it. Do not remove genuine document overflow with the hidden menu. */
    static const char escaped_menu_page[] =
        "<!doctype html><style>html,body{margin:0;padding:0}"
        "main{height:400px}footer{height:40px;position:relative}"
        "#clip{height:1px;overflow:hidden}"
        "#escape{position:absolute;top:1000px;height:40px;background:red}"
        "</style><body><main>Article</main><footer>Footer"
        "<div id=clip><div id=escape>Escaped content</div></div></footer></body>";
    CHECK(document_parse(&clipped_menu_document, &budget, escaped_menu_page,
            strlen(escaped_menu_page), 113)
        && stylesheet_build(&clipped_menu_sheet, &budget, &clipped_menu_document, 480)
        && layout_build(&clipped_menu_layout, &budget, &clipped_menu_document,
            &clipped_menu_sheet, NULL, NULL, 480));
    CHECK(clipped_menu_layout.height == 1440);
    layout_destroy(&clipped_menu_layout);
    stylesheet_destroy(&clipped_menu_sheet);
    document_destroy(&clipped_menu_document);
    CHECK(budget.current == 0);

    static const char decoration_page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        "#removed{text-decoration:none}"
        "#inherit-clear,#inherit-line{text-decoration:inherit}"
        "#inherit-reset{text-decoration:inherit;text-decoration:none}"
        "#nowrap-pseudo{white-space:nowrap;width:20px}"
        "#nowrap-pseudo::after{content:' AFTER'}"
        "#plain{text-decoration-line:underline}"
        "#ancestor{text-decoration:underline;text-underline-offset:4px}"
        "#descendant{text-decoration:none;text-underline-offset:-2px}"
        "#own-decoration{text-decoration:underline;"
        "text-underline-offset:-2px}"
        "#cascaded{text-decoration:underline;text-underline-offset:2px}"
        "#cascaded{text-underline-offset:5px}"
        "#invalid-offset{text-decoration:underline;text-underline-offset:3px;"
        "text-underline-offset:2deg;text-underline-offset:5;"
        "text-underline-offset:16px}"
        "#auto-offset{text-decoration:underline;text-underline-offset:5px;"
        "text-underline-offset:auto}"
        "#zero-offset{text-decoration:underline;text-underline-offset:0}"
        "#atomic{display:inline-block}"
        "#clipped{display:block;width:24px;overflow:hidden;white-space:nowrap;"
        "text-decoration:underline}"
        "#scaled-underline{display:block;width:100px;"
        "text-decoration:underline;text-underline-offset:4px;"
        "transform:scale(.5)}"
        "</style><body><a id=removed href=/removed>REMOVED</a>"
        "<a id=inherit-clear href=/clear>CLEAR</a>"
        "<span id=plain>PLAIN</span>"
        "<span id=ancestor><span id=inherited-offset>INHERITED</span>"
        "<span id=descendant>PROPAGATED</span>"
        "<span id=own-decoration>OWNOFFSET</span>"
        "<a id=inherit-line href=/line>LINE</a>"
        "<a id=inherit-reset href=/reset>RESET</a>"
        "<span id=atomic>ATOMIC</span></span>"
        "<span id=cascaded>CASCADED</span>"
        "<span id=invalid-offset>INVALIDOFFSET</span>"
        "<span id=auto-offset>AUTOOFFSET</span>"
        "<span id=zero-offset>ZEROOFFSET</span>"
        "<span id=clipped>CLIPPEDLONG</span>"
        "<span id=scaled-underline>SCALEUNDER</span>"
        "<div id=nowrap-pseudo>BEFORE</div></body>";
    PocDocument decoration_document;
    Stylesheet decoration_sheet;
    LayoutDocument decoration_layout;
    CHECK(document_parse(&decoration_document, &budget, decoration_page,
                         strlen(decoration_page), 17)
          && stylesheet_build(&decoration_sheet, &budget,
                              &decoration_document, 120));
    lxb_dom_node_t *decoration_root = lxb_dom_interface_node(
        decoration_document.html);
    lxb_dom_node_t *removed = find_id(decoration_root, "removed");
    lxb_dom_node_t *plain = find_id(decoration_root, "plain");
    lxb_dom_node_t *ancestor = find_id(decoration_root, "ancestor");
    lxb_dom_node_t *inherited_offset = find_id(
        decoration_root, "inherited-offset");
    lxb_dom_node_t *descendant = find_id(decoration_root, "descendant");
    lxb_dom_node_t *own_decoration = find_id(
        decoration_root, "own-decoration");
    lxb_dom_node_t *atomic = find_id(decoration_root, "atomic");
    lxb_dom_node_t *cascaded = find_id(decoration_root, "cascaded");
    lxb_dom_node_t *invalid_offset = find_id(
        decoration_root, "invalid-offset");
    lxb_dom_node_t *auto_offset = find_id(
        decoration_root, "auto-offset");
    lxb_dom_node_t *zero_offset = find_id(
        decoration_root, "zero-offset");
    lxb_dom_node_t *clipped = find_id(decoration_root, "clipped");
    lxb_dom_node_t *scaled_underline = find_id(
        decoration_root, "scaled-underline");
    CHECK(removed != NULL && plain != NULL && ancestor != NULL
          && inherited_offset != NULL && descendant != NULL
          && own_decoration != NULL && atomic != NULL && cascaded != NULL
          && invalid_offset != NULL && auto_offset != NULL
          && zero_offset != NULL && clipped != NULL
          && scaled_underline != NULL);
    ComputedStyle removed_style = style_for_node(
        &decoration_sheet, removed, NULL);
    ComputedStyle plain_style = style_for_node(
        &decoration_sheet, plain, NULL);
    ComputedStyle ancestor_style = style_for_node(
        &decoration_sheet, ancestor, NULL);
    ComputedStyle inherited_offset_style = style_for_node(
        &decoration_sheet, inherited_offset, &ancestor_style);
    ComputedStyle descendant_style = style_for_node(
        &decoration_sheet, descendant, &ancestor_style);
    ComputedStyle own_decoration_style = style_for_node(
        &decoration_sheet, own_decoration, &ancestor_style);
    ComputedStyle atomic_style = style_for_node(
        &decoration_sheet, atomic, &ancestor_style);
    ComputedStyle cascaded_style = style_for_node(
        &decoration_sheet, cascaded, NULL);
    ComputedStyle invalid_offset_style = style_for_node(
        &decoration_sheet, invalid_offset, NULL);
    ComputedStyle auto_offset_style = style_for_node(
        &decoration_sheet, auto_offset, NULL);
    ComputedStyle zero_offset_style = style_for_node(
        &decoration_sheet, zero_offset, NULL);
    ComputedStyle inherit_clear_style = style_for_node(
        &decoration_sheet, find_id(decoration_root, "inherit-clear"), NULL);
    ComputedStyle inherit_line_style = style_for_node(
        &decoration_sheet, find_id(decoration_root, "inherit-line"),
        &ancestor_style);
    ComputedStyle inherit_reset_style = style_for_node(
        &decoration_sheet, find_id(decoration_root, "inherit-reset"),
        &ancestor_style);
    CHECK(!computed_style_has_text_underline(&inherit_clear_style)
          && computed_style_has_text_underline(&inherit_line_style)
          && !computed_style_has_text_underline(&inherit_reset_style)
          && computed_style_has_ancestor_text_underline(&inherit_reset_style));
    ComputedStyle nowrap_pseudo_parent_style = style_for_node(
        &decoration_sheet, find_id(decoration_root, "nowrap-pseudo"), NULL);
    ComputedStyle nowrap_pseudo_style = style_for_pseudo(
        &decoration_sheet, find_id(decoration_root, "nowrap-pseudo"),
        PSEUDO_AFTER, &nowrap_pseudo_parent_style);
    CHECK(nowrap_pseudo_style.white_space_mode == WHITE_SPACE_NOWRAP);
    int inherited_pixels = 0, descendant_pixels = 0, effective_pixels = 0;
    int own_pixels = 0, cascaded_pixels = 0, invalid_pixels = 0;
    int zero_pixels = 1;
    CHECK(!computed_style_has_text_underline(&removed_style)
          && !computed_style_has_ancestor_text_underline(&removed_style)
          && computed_style_has_text_underline(&plain_style)
          && computed_style_has_text_underline(&ancestor_style)
          && computed_style_text_underline_offset(
                 &inherited_offset_style, &inherited_pixels)
          && inherited_pixels == 4
          && computed_style_effective_text_underline_offset(
                 &inherited_offset_style, &effective_pixels)
          && effective_pixels == 4
          && !computed_style_has_text_underline(&descendant_style)
          && computed_style_has_ancestor_text_underline(&descendant_style)
          && computed_style_text_underline_offset(
                 &descendant_style, &descendant_pixels)
          && descendant_pixels == -2
          && computed_style_effective_text_underline_offset(
                 &descendant_style, &effective_pixels)
          && effective_pixels == 4
          && computed_style_has_text_underline(&own_decoration_style)
          && computed_style_effective_text_underline_offset(
                 &own_decoration_style, &own_pixels)
          && own_pixels == -2
          && !computed_style_has_text_underline(&atomic_style)
          && !computed_style_has_ancestor_text_underline(&atomic_style)
          && computed_style_text_underline_offset(
                 &cascaded_style, &cascaded_pixels)
          && cascaded_pixels == 5
          && computed_style_text_underline_offset(
                 &invalid_offset_style, &invalid_pixels)
          && invalid_pixels == 3
          && !computed_style_text_underline_offset(
                  &auto_offset_style, NULL)
          && computed_style_text_underline_offset(
                 &zero_offset_style, &zero_pixels)
          && zero_pixels == 0
          && layout_build(&decoration_layout, &budget,
                          &decoration_document, &decoration_sheet,
                          NULL, NULL, 120));
    const DrawCommand *removed_command = text_command(
        &decoration_layout, "REMOVED");
    const DrawCommand *plain_command = text_command(
        &decoration_layout, "PLAIN");
    const DrawCommand *propagated_command = text_command(
        &decoration_layout, "PROPAGATED");
    const DrawCommand *own_decoration_command = text_command(
        &decoration_layout, "OWNOFFSET");
    const DrawCommand *atomic_command = text_command(
        &decoration_layout, "ATOMIC");
    const DrawCommand *clipped_command = text_command(
        &decoration_layout, "CLIPPEDLONG");
    const DrawCommand *scaled_underline_command = text_command(
        &decoration_layout, "SCALEUNDER");
    const LayoutNodeBox *clipped_box = layout_box_for_node(
        &decoration_layout, clipped);
    int command_offset = 0;
    CHECK(removed_command != NULL
          && (removed_command->image_fit
              & LAYOUT_TEXT_DECORATION_UNDERLINE) == 0
          && plain_command != NULL
          && (plain_command->image_fit
              & LAYOUT_TEXT_DECORATION_UNDERLINE) != 0
          && propagated_command != NULL
          && (propagated_command->image_fit
              & LAYOUT_TEXT_DECORATION_UNDERLINE) != 0
          && draw_command_text_underline_offset(
                 propagated_command, &command_offset)
          && command_offset == 4
          && own_decoration_command != NULL
          && draw_command_text_underline_offset(
                 own_decoration_command, &command_offset)
          && command_offset == -2
          && atomic_command != NULL
          && (atomic_command->image_fit
              & LAYOUT_TEXT_DECORATION_UNDERLINE) == 0
          && clipped_command != NULL && clipped_box != NULL
          && clipped_box->clips_x
          && clipped_command->width > clipped_box->client_width
          && (clipped_command->image_fit
              & LAYOUT_TEXT_DECORATION_UNDERLINE) != 0
          && scaled_underline_command != NULL
          && scaled_underline_command->font_size == 8
          && (scaled_underline_command->image_fit
              & LAYOUT_TEXT_DECORATION_UNDERLINE) != 0
          && draw_command_text_underline_offset(
                 scaled_underline_command, &command_offset)
          && command_offset == 2);
    layout_destroy(&decoration_layout);
    stylesheet_destroy(&decoration_sheet);
    document_destroy(&decoration_document);
    CHECK(budget.current == 0);

    puts("test: stacking, opacity, and translated geometry");
    static const char compositing_page[] =
        "<!doctype html><style>body{margin:0;padding:0;background:#ffffff}"
        "#behind,#low,#high{position:absolute;left:10px;top:10px;width:40px;"
        "height:40px}#low{background:#0000ff;z-index:1}"
        "#behind{background:#00ff00;z-index:-2}"
        "#high{background:#ff0000;z-index:2;opacity:.5;"
        "transform:translate(5px,6px)}"
        "#scaled{position:absolute;left:60px;top:10px;width:50px;height:50px;"
        "background:#00ff00;transform:scale(.4)}"
        "#origin{position:absolute;left:60px;top:70px;width:20px;height:20px;"
        "background:#0000ff;transform:scale(.5);transform-origin:left top}"
        "body #origin{background-origin:content-box}"
        "#origin-offset{display:none;transform-origin:left 10px}"
        "#phase-positioned{position:absolute;left:0;top:60px;width:10px;"
        "height:10px;background:LiMeGrEeN}"
        "#phase-flow{margin-top:60px;width:10px;height:10px;"
        "background:#0000ff}</style><body>"
        "<div id=behind></div><div id=low></div><div id=high></div>"
        "<div id=scaled></div><div id=origin></div>"
        "<div id=origin-offset></div>"
        "<div id=phase-positioned></div>"
        "<div id=phase-flow></div></body>";
    PocDocument compositing_document;
    Stylesheet compositing_sheet;
    LayoutDocument compositing_layout;
    CHECK(document_parse(&compositing_document, &budget, compositing_page,
                         strlen(compositing_page), 17)
          && stylesheet_build(&compositing_sheet, &budget,
                              &compositing_document, 100));
    lxb_dom_node_t *high = find_id(
        lxb_dom_interface_node(compositing_document.html), "high");
    lxb_dom_node_t *scaled = find_id(
        lxb_dom_interface_node(compositing_document.html), "scaled");
    lxb_dom_node_t *origin = find_id(
        lxb_dom_interface_node(compositing_document.html), "origin");
    lxb_dom_node_t *origin_offset = find_id(
        lxb_dom_interface_node(compositing_document.html), "origin-offset");
    CHECK(high != NULL && scaled != NULL && origin != NULL
          && origin_offset != NULL);
    ComputedStyle high_style = style_for_node(&compositing_sheet, high, NULL);
    ComputedStyle scaled_style = style_for_node(
        &compositing_sheet, scaled, NULL);
    ComputedStyle origin_style = style_for_node(
        &compositing_sheet, origin, NULL);
    ComputedStyle origin_offset_style = style_for_node(
        &compositing_sheet, origin_offset, NULL);
    const StylePaintStack *origin_paint = stylesheet_paint_stack(
        &compositing_sheet,
        computed_style_paint_stack_id(&origin_style));
    const StylePaintStack *origin_offset_paint = stylesheet_paint_stack(
        &compositing_sheet,
        computed_style_paint_stack_id(&origin_offset_style));
    CHECK(high_style.has_z_index && high_style.z_index == 2
          && high_style.opacity >= 127 && high_style.opacity <= 128
          && high_style.has_transform && high_style.transform_x == 5
          && high_style.transform_y == 6
          && scaled_style.has_transform
          && scaled_style.transform_scale_q14 == 6554
          && origin_paint != NULL
          && (origin_paint->components
              & STYLE_PAINT_COMPONENT_TRANSFORM_ORIGIN) != 0
          && (origin_paint->components
              & STYLE_PAINT_COMPONENT_BACKGROUND_BOX) != 0
          && style_object_position_percent(
                 origin_paint->transform_origin_x) == 0
          && style_object_position_percent(
                 origin_paint->transform_origin_y) == 0
          && origin_offset_paint != NULL
          && style_object_position_percent(
                 origin_offset_paint->transform_origin_x) == 0
          && style_object_position_offset(
                 origin_offset_paint->transform_origin_x) == 0
          && style_object_position_percent(
                 origin_offset_paint->transform_origin_y) == 0
          && style_object_position_offset(
                 origin_offset_paint->transform_origin_y) == 10);
    CHECK(layout_build(&compositing_layout, &budget, &compositing_document,
                       &compositing_sheet, NULL, NULL, 100));
    const LayoutNodeBox *high_box = layout_box_for_node(&compositing_layout,
                                                        high);
    const LayoutNodeBox *scaled_box = layout_box_for_node(
        &compositing_layout, scaled);
    const LayoutNodeBox *origin_box = layout_box_for_node(
        &compositing_layout, origin);
    CHECK(high_box != NULL && high_box->x == 15 && high_box->y == 16
          && scaled_box != NULL && scaled_box->x == 75
          && scaled_box->y == 25 && scaled_box->width == 20
          && scaled_box->height == 20
          && origin_box != NULL && origin_box->x == 60
          && origin_box->y == 70 && origin_box->width == 10
          && origin_box->height == 10
          && compositing_layout.paint_order_count
             == compositing_layout.count);
    /* Nested stacking contexts are atomic, so their internal z order is not
       globally monotonic.  The overlap pixels below assert the observable
       ordering rather than the obsolete flattened implementation detail. */
    TileCache compositing_cache;
    uint16_t *compositing_frame = budget_malloc(
        &budget, 100u * 100u * sizeof(*compositing_frame));
    CHECK(compositing_frame != NULL
          && tile_cache_init(&compositing_cache, &budget,
                             &compositing_layout, 2)
          && tile_cache_set_frame(&compositing_cache, compositing_frame,
                                  100u * 100u)
          && tile_cache_render_frame(&compositing_cache, 0, 100, 100, NULL));
    CHECK(compositing_frame[11u * 100u + 11u] == test_rgb565(0x0000ff));
    CHECK(compositing_frame[61u * 100u + 1u]
          == test_rgb565(0x32cd32));
    uint16_t blended = compositing_frame[17u * 100u + 16u];
    unsigned blended_red = (blended >> 11) & 31u;
    unsigned blended_green = (blended >> 5) & 63u;
    unsigned blended_blue = blended & 31u;
    CHECK(blended_red >= 14 && blended_red <= 17
          && blended_green == 0
          && blended_blue >= 14 && blended_blue <= 17);
    tile_cache_destroy(&compositing_cache);
    budget_free(&budget, compositing_frame);

    /* Scrolling an overflow box after the build is picked up by the next
       frame even though the renderer skips its scroll scans while the
       layout's scroll_generation is unchanged. */
    {
        static const char scroll_page[] =
            "<!doctype html><style>body{margin:0}"
            "#box{overflow:auto;width:40px;height:40px}"
            "#a{height:40px;background:#ff0000}"
            "#b{height:40px;background:#0000ff}</style>"
            "<div id=box><div id=a></div><div id=b></div></div>";
        PocDocument scroll_document;
        Stylesheet scroll_sheet;
        LayoutDocument scroll_layout;
        CHECK(document_parse(&scroll_document, &budget, scroll_page,
                             strlen(scroll_page), 17)
              && stylesheet_build(&scroll_sheet, &budget,
                                  &scroll_document, 100)
              && layout_build(&scroll_layout, &budget, &scroll_document,
                              &scroll_sheet, NULL, NULL, 100));
        lxb_dom_node_t *scroll_box = find_id(
            lxb_dom_interface_node(scroll_document.html), "box");
        TileCache scroll_cache;
        uint16_t *scroll_frame = budget_malloc(
            &budget, 100u * 100u * sizeof(*scroll_frame));
        CHECK(scroll_box != NULL && scroll_frame != NULL
              && tile_cache_init(&scroll_cache, &budget, &scroll_layout, 4)
              && tile_cache_set_frame(&scroll_cache, scroll_frame,
                                      100u * 100u)
              && tile_cache_render_frame(&scroll_cache, 0, 100, 100, NULL));
        CHECK(scroll_frame[10u * 100u + 10u] == test_rgb565(0xff0000));
        uint32_t generation = scroll_layout.scroll_generation;
        CHECK(layout_scroll_node(&scroll_layout, scroll_box, 0, 40)
              && scroll_layout.scroll_generation != generation);
        CHECK(tile_cache_render_frame(&scroll_cache, 0, 100, 100, NULL));
        if (scroll_frame[10u * 100u + 10u] != test_rgb565(0x0000ff))
            fprintf(stderr, "scrolled overflow pixel=%04x\n",
                    scroll_frame[10u * 100u + 10u]);
        CHECK(scroll_frame[10u * 100u + 10u] == test_rgb565(0x0000ff));
        /* A repeat frame is answered by the generation alone; scrolling
           back is not. */
        size_t skips = scroll_cache.overflow_prepare_skips;
        CHECK(tile_cache_render_frame(&scroll_cache, 0, 100, 100, NULL)
              && scroll_cache.overflow_prepare_skips > skips
              && layout_scroll_node(&scroll_layout, scroll_box, 0, 0)
              && tile_cache_render_frame(&scroll_cache, 0, 100, 100, NULL)
              && scroll_frame[10u * 100u + 10u] == test_rgb565(0xff0000));
        tile_cache_destroy(&scroll_cache);
        layout_destroy(&scroll_layout);
        /* With a scaled viewport the tile cache paints a device-pixel copy
           of the layout and mirrors scroll offsets into it; the mirror must
           follow a scroll made after the copy was taken. */
        CHECK(layout_build_viewport(&scroll_layout, &budget,
                                    &scroll_document, &scroll_sheet, NULL,
                                    NULL, 200, 200, 100, 100));
        CHECK(tile_cache_init(&scroll_cache, &budget, &scroll_layout, 4)
              && tile_cache_set_frame(&scroll_cache, scroll_frame,
                                      100u * 100u)
              && tile_cache_render_frame(&scroll_cache, 0, 100, 100, NULL));
        CHECK(scroll_frame[5u * 100u + 5u] == test_rgb565(0xff0000));
        CHECK(layout_scroll_node(&scroll_layout, scroll_box, 0, 40));
        CHECK(tile_cache_render_frame(&scroll_cache, 0, 100, 100, NULL));
        if (scroll_frame[5u * 100u + 5u] != test_rgb565(0x0000ff))
            fprintf(stderr, "scaled scrolled overflow pixel=%04x\n",
                    scroll_frame[5u * 100u + 5u]);
        CHECK(scroll_frame[5u * 100u + 5u] == test_rgb565(0x0000ff));
        skips = scroll_cache.overflow_prepare_skips;
        CHECK(tile_cache_render_frame(&scroll_cache, 0, 100, 100, NULL)
              && scroll_cache.overflow_prepare_skips > skips
              && layout_scroll_node(&scroll_layout, scroll_box, 0, 0)
              && tile_cache_render_frame(&scroll_cache, 0, 100, 100, NULL)
              && scroll_frame[5u * 100u + 5u] == test_rgb565(0xff0000));
        tile_cache_destroy(&scroll_cache);
        budget_free(&budget, scroll_frame);
        layout_destroy(&scroll_layout);
        stylesheet_destroy(&scroll_sheet);
        document_destroy(&scroll_document);
    }

    /* The retained fixed layer is rebuilt when its own overflow content
       scrolls or is repainted, and kept when an unrelated scroller moves or
       paint changes elsewhere (a drawer's shadows cost ~0.6 s to redraw). */
    {
        static const char fixed_page[] =
            "<!doctype html><style>body{margin:0}"
            "#box{overflow:auto;width:40px;height:40px}"
            "#bar{position:fixed;left:0;top:60px;width:40px;height:40px;"
            "overflow:auto}"
            ".a{height:40px;background:#ff0000}"
            ".b{height:40px;background:#0000ff}</style>"
            "<div id=box><div class=a></div><div class=b></div></div>"
            "<div id=bar><div class=a></div><div class=b></div></div>";
        PocDocument fixed_document;
        Stylesheet fixed_sheet;
        LayoutDocument fixed_layout;
        CHECK(document_parse(&fixed_document, &budget, fixed_page,
                             strlen(fixed_page), 18)
              && stylesheet_build(&fixed_sheet, &budget,
                                  &fixed_document, 100)
              && layout_build(&fixed_layout, &budget, &fixed_document,
                              &fixed_sheet, NULL, NULL, 100));
        lxb_dom_node_t *root = lxb_dom_interface_node(fixed_document.html);
        lxb_dom_node_t *box = find_id(root, "box");
        lxb_dom_node_t *bar = find_id(root, "bar");
        TileCache fixed_cache;
        uint16_t *fixed_frame = budget_malloc(
            &budget, 100u * 100u * sizeof(*fixed_frame));
        CHECK(box != NULL && bar != NULL && fixed_frame != NULL
              && fixed_layout.fixed_count == 1
              && tile_cache_init(&fixed_cache, &budget, &fixed_layout, 4)
              && tile_cache_set_frame(&fixed_cache, fixed_frame,
                                      100u * 100u)
              && tile_cache_render_frame(&fixed_cache, 0, 100, 100, NULL));
        CHECK(fixed_cache.fixed_cache_builds == 1
              && fixed_frame[70u * 100u + 10u] == test_rgb565(0xff0000));
        CHECK(layout_scroll_node(&fixed_layout, box, 0, 40)
              && tile_cache_render_frame(&fixed_cache, 0, 100, 100, NULL));
        CHECK(fixed_cache.fixed_cache_builds == 1
              && fixed_frame[10u * 100u + 10u] == test_rgb565(0x0000ff)
              && fixed_frame[70u * 100u + 10u] == test_rgb565(0xff0000));
        /* Fixed commands keep their in-flow layout box (y 40..120 here),
           the coordinates focus paint damage is reported in. */
        CHECK(tile_cache_sync_layout_paint(&fixed_cache, 0, 0, 40, 30));
        CHECK(tile_cache_render_frame(&fixed_cache, 0, 100, 100, NULL)
              && fixed_cache.fixed_cache_builds == 1);
        CHECK(layout_scroll_node(&fixed_layout, bar, 0, 40)
              && tile_cache_render_frame(&fixed_cache, 0, 100, 100, NULL));
        if (fixed_frame[70u * 100u + 10u] != test_rgb565(0x0000ff))
            fprintf(stderr, "scrolled fixed overflow pixel=%04x builds=%zu\n",
                    fixed_frame[70u * 100u + 10u],
                    fixed_cache.fixed_cache_builds);
        CHECK(fixed_cache.fixed_cache_builds == 2
              && fixed_frame[70u * 100u + 10u] == test_rgb565(0x0000ff));
        /* Paint damage over the fixed layer repaints that rectangle of
           the retained layer in place instead of rebuilding it; damage
           over content scrolled out of view repaints nothing. */
        CHECK(tile_cache_sync_layout_paint(&fixed_cache, 0, 50, 40, 70)
              && tile_cache_render_frame(&fixed_cache, 0, 100, 100, NULL)
              && fixed_cache.fixed_cache_builds == 2
              && fixed_cache.fixed_cache_patches == 0
              && fixed_frame[70u * 100u + 10u] == test_rgb565(0x0000ff));
        CHECK(tile_cache_sync_layout_paint(&fixed_cache, 0, 80, 40, 120)
              && tile_cache_render_frame(&fixed_cache, 0, 100, 100, NULL)
              && fixed_cache.fixed_cache_builds == 2
              && fixed_cache.fixed_cache_patches == 1
              && fixed_frame[70u * 100u + 10u] == test_rgb565(0x0000ff));
        tile_cache_destroy(&fixed_cache);
        budget_free(&budget, fixed_frame);
        layout_destroy(&fixed_layout);
        stylesheet_destroy(&fixed_sheet);
        document_destroy(&fixed_document);
    }
    layout_destroy(&compositing_layout);
    stylesheet_destroy(&compositing_sheet);
    document_destroy(&compositing_document);
    CHECK(budget.current == 0);

    puts("test: ordered flex siblings retain absolute children");
    static const char ordered_flex_absolute_page[] =
        "<!doctype html><style>body{margin:0}"
        "#flex-host{display:flex;position:relative;width:100px;height:40px}"
        "#flow-order{order:4;width:30px;height:10px}"
        "#absolute-order{position:absolute;order:-3;left:7px;top:5px;"
        "width:20px;height:11px}</style><body><div id=flex-host>"
        "<i id=flow-order>FLOW</i><b id=absolute-order>ABS</b>"
        "</div></body>";
    PocDocument ordered_flex_absolute_document;
    Stylesheet ordered_flex_absolute_sheet;
    LayoutDocument ordered_flex_absolute_layout;
    CHECK(document_parse(
              &ordered_flex_absolute_document, &budget,
              ordered_flex_absolute_page,
              strlen(ordered_flex_absolute_page), 42)
          && stylesheet_build(
              &ordered_flex_absolute_sheet, &budget,
              &ordered_flex_absolute_document, 100)
          && layout_build(
              &ordered_flex_absolute_layout, &budget,
              &ordered_flex_absolute_document,
              &ordered_flex_absolute_sheet, NULL, NULL, 100));
    lxb_dom_node_t *ordered_flex_absolute_root =
        lxb_dom_interface_node(ordered_flex_absolute_document.html);
    const LayoutNodeBox *ordered_flex_absolute_box = layout_box_for_node(
        &ordered_flex_absolute_layout,
        find_id(ordered_flex_absolute_root, "absolute-order"));
    CHECK(ordered_flex_absolute_box != NULL
          && ordered_flex_absolute_box->x == 7
          && ordered_flex_absolute_box->y == 5
          && ordered_flex_absolute_box->width == 20
          && ordered_flex_absolute_box->height == 11);
    layout_destroy(&ordered_flex_absolute_layout);
    stylesheet_destroy(&ordered_flex_absolute_sheet);
    document_destroy(&ordered_flex_absolute_document);
    CHECK(budget.current == 0);

    puts("test: mixed calc insets and relative generated inline flow");
    static const char inset_generated_page[] =
        "<!doctype html><style>body{margin:0}"
        "#host{position:relative;width:480px;height:20px}"
        "#logo{position:absolute;left:calc(50% - 60px);top:0;"
        "width:120px;height:10px}"
        "#label::after{content:'V';position:relative;top:2px;"
        "padding-left:7px}</style><body><div id=host>"
        "<span id=label>Discover</span><i id=logo></i></div></body>";
    PocDocument inset_generated_document;
    Stylesheet inset_generated_sheet;
    LayoutDocument inset_generated_layout;
    CHECK(document_parse(
              &inset_generated_document, &budget, inset_generated_page,
              strlen(inset_generated_page), 44)
          && stylesheet_build(
              &inset_generated_sheet, &budget, &inset_generated_document,
              480)
          && layout_build(
              &inset_generated_layout, &budget, &inset_generated_document,
              &inset_generated_sheet, NULL, NULL, 480));
    lxb_dom_node_t *inset_generated_root =
        lxb_dom_interface_node(inset_generated_document.html);
    const LayoutNodeBox *inset_logo_box = layout_box_for_node(
        &inset_generated_layout, find_id(inset_generated_root, "logo"));
    const DrawCommand *inset_label_command = text_command(
        &inset_generated_layout, "Discover");
    const DrawCommand *inset_chevron_command = text_command(
        &inset_generated_layout, "V");
    CHECK(inset_logo_box != NULL && inset_logo_box->x == 180
          && inset_label_command != NULL && inset_chevron_command != NULL
          && inset_chevron_command->x
             >= inset_label_command->x + inset_label_command->width + 7
          && inset_chevron_command->y == inset_label_command->y + 2);
    layout_destroy(&inset_generated_layout);
    stylesheet_destroy(&inset_generated_sheet);
    document_destroy(&inset_generated_document);
    CHECK(budget.current == 0);

    puts("test: transforms apply to generated pseudo paint spans");
    static const char transformed_pseudo_page[] =
        "<!doctype html><style>body{margin:0}#host{position:relative;"
        "display:block;width:20px;height:60px}#host::after{content:'';"
        "position:absolute;left:0;top:0;width:10px;height:10px;"
        "background:#010203;transform:translateY(40px)}"
        "</style><body><div id=host></div></body>";
    PocDocument transformed_pseudo_document;
    Stylesheet transformed_pseudo_sheet;
    LayoutDocument transformed_pseudo_layout;
    CHECK(document_parse(
              &transformed_pseudo_document, &budget,
              transformed_pseudo_page, strlen(transformed_pseudo_page), 45)
          && stylesheet_build(
              &transformed_pseudo_sheet, &budget,
              &transformed_pseudo_document, 100)
          && layout_build(
              &transformed_pseudo_layout, &budget,
              &transformed_pseudo_document,
              &transformed_pseudo_sheet, NULL, NULL, 100));
    const DrawCommand *transformed_pseudo_fill = NULL;
    for (size_t i = 0; i < transformed_pseudo_layout.count; i++) {
        const DrawCommand *command = &transformed_pseudo_layout.commands[i];
        if (command->type == DRAW_FILL_RECT && command->color == 0x010203
            && command->width == 10 && command->height == 10) {
            transformed_pseudo_fill = command;
            break;
        }
    }
    CHECK(transformed_pseudo_fill != NULL
          && transformed_pseudo_fill->x == 0
          && transformed_pseudo_fill->y == 40);
    layout_destroy(&transformed_pseudo_layout);
    stylesheet_destroy(&transformed_pseudo_sheet);
    document_destroy(&transformed_pseudo_document);
    CHECK(budget.current == 0);

    puts("test: transforms establish absolute and fixed containing blocks");
    {
        const char html[] =
            "<div id=outer style='position:relative;height:40px;overflow:hidden'>"
            "<div style='height:100px'></div>"
            "<div style='position:fixed;top:0;left:0;width:90px;height:80px'>"
            "<div id=frame style='position:relative;overflow:hidden;height:20px'>"
            "<div id=glyph style='position:absolute;inset:0;background:red'></div>"
            "</div></div></div>";
        PocDocument doc;
        Stylesheet sheet;
        LayoutDocument layout;
        CHECK(document_parse(&doc, &budget, html, strlen(html), strlen(html))
            && stylesheet_build(&sheet, &budget, &doc, 480)
            && layout_build(&layout, &budget, &doc, &sheet, NULL, NULL, 480));
        lxb_dom_node_t *root = lxb_dom_interface_node(doc.html);
        const LayoutNodeBox *outer = layout_box_for_node(&layout, find_id(root, "outer"));
        const LayoutNodeBox *frame = layout_box_for_node(&layout, find_id(root, "frame"));
        const LayoutNodeBox *glyph = layout_box_for_node(&layout, find_id(root, "glyph"));
        CHECK(outer && frame && glyph && glyph->command_end > glyph->command_start);
        CHECK(layout_positioned_command_escapes_clip(&layout, glyph->command_start, outer));
        CHECK(!layout_positioned_command_escapes_clip(&layout, glyph->command_start, frame));
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&doc);
    }
    static const char transformed_containing_page[] =
        "<!doctype html><style>body{margin:0}"
        "#host{width:160px;height:100px;margin-left:20px;margin-top:30px;"
        "transform:translate(10px,5px)}"
        "#abs,#fixed{width:20px;height:20px;right:0;bottom:0}"
        "#abs{position:absolute}#rel{position:relative}#fixed{position:fixed}"
        "</style><body><div id=host><div id=abs></div>"
        "<div id=rel><div id=fixed></div></div></div></body>";
    PocDocument transformed_containing_document;
    Stylesheet transformed_containing_sheet;
    LayoutDocument transformed_containing_layout;
    CHECK(document_parse(
              &transformed_containing_document, &budget,
              transformed_containing_page,
              strlen(transformed_containing_page), 44)
          && stylesheet_build(
              &transformed_containing_sheet, &budget,
              &transformed_containing_document, 300)
          && layout_build(
              &transformed_containing_layout, &budget,
              &transformed_containing_document,
              &transformed_containing_sheet, NULL, NULL, 300));
    lxb_dom_node_t *transformed_containing_root =
        lxb_dom_interface_node(transformed_containing_document.html);
    lxb_dom_node_t *transformed_abs = find_id(
        transformed_containing_root, "abs");
    lxb_dom_node_t *transformed_fixed = find_id(
        transformed_containing_root, "fixed");
    const LayoutNodeBox *transformed_abs_box = layout_box_for_node(
        &transformed_containing_layout, transformed_abs);
    const LayoutNodeBox *transformed_fixed_box = layout_box_for_node(
        &transformed_containing_layout, transformed_fixed);
    CHECK(transformed_abs_box != NULL && transformed_fixed_box != NULL
          && transformed_abs_box->x == 170
          && transformed_abs_box->y == 115
          && transformed_fixed_box->x == 170
          && transformed_fixed_box->y == 115
          && transformed_containing_layout.fixed_count == 0);
    layout_destroy(&transformed_containing_layout);
    stylesheet_destroy(&transformed_containing_sheet);
    document_destroy(&transformed_containing_document);
    CHECK(budget.current == 0);

    puts("test: bounded scroll interaction metadata and snap settling");
    static const char scroll_interaction_page[] =
        "<!doctype html><style>body{margin:0;scrollbar-width:none}"
        "#scroller{display:block;width:120px;height:80px;overflow:auto;"
        "scroll-snap-type:y mandatory;scroll-padding-top:1px;"
        "scroll-padding:10px;scroll-padding-right:14px;"
        "scroll-padding-top:25%;scroll-padding-bottom:50%;"
        "overscroll-behavior-y:auto;overscroll-behavior:contain;"
        "overscroll-behavior-x:auto;scrollbar-width:thin}"
        "#scroller>div{display:block;height:60px}"
        "#target{scroll-snap-align:start;scroll-margin-top:1px;"
        "scroll-margin:5px;scroll-margin-right:7px;"
        "scroll-snap-stop:always;cursor:pointer}"
        "</style><body><div id=scroller><div></div>"
        "<div id=target>TARGET</div><div></div></div></body>";
    PocDocument scroll_interaction_document;
    Stylesheet scroll_interaction_sheet;
    LayoutDocument scroll_interaction_layout;
    CHECK(document_parse(
              &scroll_interaction_document, &budget,
              scroll_interaction_page, strlen(scroll_interaction_page), 43)
          && stylesheet_build(
              &scroll_interaction_sheet, &budget,
              &scroll_interaction_document, 160)
          && layout_build(
              &scroll_interaction_layout, &budget,
              &scroll_interaction_document,
              &scroll_interaction_sheet, NULL, NULL, 160));
    lxb_dom_node_t *scroll_interaction_root =
        lxb_dom_interface_node(scroll_interaction_document.html);
    lxb_dom_node_t *scroll_scroller =
        find_id(scroll_interaction_root, "scroller");
    lxb_dom_node_t *scroll_target =
        find_id(scroll_interaction_root, "target");
    const LayoutNodeBox *scroll_scroller_box = layout_box_for_node(
        &scroll_interaction_layout, scroll_scroller);
    int remaining_x = 0, remaining_y = 0;
    CHECK(scroll_scroller_box != NULL
          && scroll_interaction_sheet.has_scroll_interaction_rules
          && scroll_interaction_sheet.has_cursor_rules
          && scroll_interaction_layout.scroll_container_count == 1
          && scroll_interaction_layout.scroll_snap_candidate_count == 1
          && !scroll_interaction_layout.scroll_metadata_truncated);
    /* Descendant boxes precede the body. A per-frame query skips them,
       yet root style resolution still sees the body's declaration. */
    CHECK(scroll_interaction_layout.root_scroll_start > 0
          && scroll_interaction_layout.root_scroll_start
             < scroll_interaction_layout.node_box_count
          && scroll_interaction_layout.node_boxes[
                 scroll_interaction_layout.root_scroll_start].node
             == document_body_node(&scroll_interaction_document));
    CHECK(layout_root_scrollbar_width(&scroll_interaction_layout,
                                      &scroll_interaction_sheet)
          == LAYOUT_SCROLLBAR_NONE);
    CHECK(scroll_interaction_layout.scroll_containers[0].padding_top == 20
          && scroll_interaction_layout.scroll_containers[0].padding_right
             == 14
          && scroll_interaction_layout.scroll_containers[0].padding_bottom
             == 40);
    CHECK(scroll_interaction_layout.scroll_snap_candidates[0].margin_top == 5
          && scroll_interaction_layout.scroll_snap_candidates[0].margin_right
             == 7);
    CHECK(scroll_scroller_box != NULL
          && layout_cursor_for_node(
                 &scroll_interaction_sheet, scroll_target)
                 == LAYOUT_CURSOR_POINTER
          && layout_scroll_node_reveal(
                 &scroll_interaction_layout, scroll_target));
    int reveal_scroll_y = scroll_scroller_box->scroll_y;
    CHECK(layout_scroll_node(
              &scroll_interaction_layout, scroll_scroller, 0, 0)
          && layout_scroll_node_chain(
              &scroll_interaction_layout, scroll_target,
              0, 70, NULL, &remaining_y));
    int chained_scroll_y = scroll_scroller_box->scroll_y;
    CHECK(layout_scroll_node_settle(
        &scroll_interaction_layout, scroll_target));
    int settled_scroll_y = scroll_scroller_box->scroll_y;
    if (reveal_scroll_y != 85 || chained_scroll_y != 70
        || settled_scroll_y != 35) {
        fprintf(stderr, "scroll percentages reveal=%d chain=%d settle=%d\n",
                reveal_scroll_y, chained_scroll_y, settled_scroll_y);
    }
    CHECK(reveal_scroll_y == 85 && remaining_y == 0
          && chained_scroll_y == 70 && settled_scroll_y == 35);
    CHECK(layout_scroll_node_chain(
              &scroll_interaction_layout, scroll_target,
              40, 100, &remaining_x, &remaining_y)
          && remaining_x == 40 && remaining_y == 0);
    layout_destroy(&scroll_interaction_layout);
    stylesheet_destroy(&scroll_interaction_sheet);
    document_destroy(&scroll_interaction_document);
    CHECK(budget.current == 0);

    const char *hidden_scroll_page =
        "<style>"
        "#clipper{display:block;width:120px;height:80px;overflow:hidden;"
        "overscroll-behavior:contain}"
        "#clipper>div{display:block;width:240px;height:200px}"
        "</style><body><div id=clipper><div id=inner>INNER</div></div></body>";
    PocDocument hidden_scroll_document;
    Stylesheet hidden_scroll_sheet;
    LayoutDocument hidden_scroll_layout;
    CHECK(document_parse(
              &hidden_scroll_document, &budget,
              hidden_scroll_page, strlen(hidden_scroll_page), 44)
          && stylesheet_build(
              &hidden_scroll_sheet, &budget,
              &hidden_scroll_document, 160)
          && layout_build(
              &hidden_scroll_layout, &budget,
              &hidden_scroll_document,
              &hidden_scroll_sheet, NULL, NULL, 160));
    lxb_dom_node_t *hidden_root =
        lxb_dom_interface_node(hidden_scroll_document.html);
    lxb_dom_node_t *hidden_clipper = find_id(hidden_root, "clipper");
    lxb_dom_node_t *hidden_inner = find_id(hidden_root, "inner");
    const LayoutNodeBox *hidden_clipper_box = layout_box_for_node(
        &hidden_scroll_layout, hidden_clipper);
    remaining_x = 0;
    remaining_y = 0;
    CHECK(hidden_clipper_box != NULL
          && hidden_clipper_box->scroll_hidden_y
          && !layout_scroll_node_chain(
                 &hidden_scroll_layout, hidden_inner,
                 60, 120, &remaining_x, &remaining_y)
          && remaining_x == 60
          && remaining_y == 120
          && hidden_clipper_box->scroll_x == 0
          && hidden_clipper_box->scroll_y == 0);
    /* Programmatic scrolling of overflow:hidden remains permitted on both axes. */
    CHECK(layout_scroll_node(&hidden_scroll_layout, hidden_clipper, 30, 40)
          && hidden_clipper_box->scroll_x == 30
          && hidden_clipper_box->scroll_y == 40);
    layout_destroy(&hidden_scroll_layout);
    stylesheet_destroy(&hidden_scroll_sheet);
    document_destroy(&hidden_scroll_document);
    CHECK(budget.current == 0);

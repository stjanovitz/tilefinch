static int test_stylesheet_ordered_append(Budget *budget)
{
    static const char prefix_page[] =
        "<!doctype html><style>.x{color:#111111}</style><body></body>";
    static const char suffix_page[] =
        "<!doctype html><style id=suffix>"
        ".x{color:#333333}.x::before{content:'prefix';"
        "background-image:url(icon.png)}.x{--local-tone:#123456}</style>"
        "<body><span id=target class=x>target</span></body>";
    static const char contextual_page[] =
        "<!doctype html><style id=contextual>"
        ":root{--late-tone:#abcdef}</style><body></body>";
    PocDocument prefix = {0}, suffix = {0}, contextual = {0};
    Stylesheet sheet = {0};
    CHECK(document_parse(
              &prefix, budget, prefix_page, strlen(prefix_page), 8)
          && document_parse(
              &suffix, budget, suffix_page, strlen(suffix_page), 8)
          && document_parse(
              &contextual, budget, contextual_page,
              strlen(contextual_page), 8)
          && stylesheet_build(&sheet, budget, &prefix, 480)
          && stylesheet_add_css(
              &sheet, ".x{color:#222222}",
              strlen(".x{color:#222222}")));
    lxb_dom_node_t *suffix_style = find_id(
        lxb_dom_interface_node(suffix.html), "suffix");
    lxb_dom_node_t *suffix_elements[] = {suffix_style};
    lxb_dom_node_t *target_node = find_id(
        lxb_dom_interface_node(suffix.html), "target");
    ComputedStyle prefix_target = style_for_node(
        &sheet, target_node, NULL);
    size_t prefix_rule_count = sheet.count;
    CHECK(prefix_target.color == 0x222222
          && sheet.rule_index_ready
          && sheet.selector_program_ready);
    uint64_t before = stylesheet_parse_context_signature(&sheet);
    CHECK(suffix_style != NULL
          && stylesheet_append_style_elements(
              &sheet, suffix_elements, 1, NULL)
          && stylesheet_parse_context_signature(&sheet) != before
          && sheet.rule_index_ready
          && sheet.selector_program_ready
          && sheet.selector_append_reused_rules >= prefix_rule_count
          && sheet.selector_append_compiled_rules != 0);
    ComputedStyle target = style_for_node(
        &sheet, target_node, NULL);
    CHECK(target.color == 0x333333);

    lxb_dom_node_t *contextual_style = find_id(
        lxb_dom_interface_node(contextual.html), "contextual");
    lxb_dom_node_t *contextual_elements[] = {contextual_style};
    before = stylesheet_parse_context_signature(&sheet);
    CHECK(contextual_style != NULL
          && stylesheet_append_style_elements(
              &sheet, contextual_elements, 1, NULL)
          && stylesheet_parse_context_signature(&sheet) != before);

    stylesheet_destroy(&sheet);
    document_destroy(&contextual);
    document_destroy(&suffix);
    document_destroy(&prefix);
    CHECK(budget->current == 0);
    return 0;
}

static const StyleGradient *resolved_background_gradient(
    const Stylesheet *sheet, ComputedStyle style)
{
    return stylesheet_background_gradient(sheet, &style);
}

static int test_linear_gradient_parse(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0}"
        "#down{background:linear-gradient(#ff9770,#ff7d4d)}"
        "#right{background:linear-gradient(to right,#102030,#405060)}"
        "#corner{background:linear-gradient(to top right,#000,#fff)}"
        "#angled{background:linear-gradient(45deg,#000,#fff)}"
        "#wrapped{background:linear-gradient(430deg,#000,#fff)}"
        "#thirds{background:linear-gradient(#000,#888 25%,#fff)}"
        "#spread{background:linear-gradient(#000,#111,#222,#fff)}"
        "#alpha{background:linear-gradient(rgba(0,0,0,0),#000)}"
        "#alpha-two-position{background:linear-gradient("
        "rgba(1,2,3,.5) 20% 40%,#fff)}"
        "#nine{background:#0a0b0c;background:linear-gradient("
        "#001,#002,#003,#004,#005,#006,#007,#008,#009)}"
        "#repeating{background:#0a0b0c;"
        "background:repeating-linear-gradient(#000,#fff)}"
        "#turned{background:#0a0b0c;"
        "background:linear-gradient(0.25turn,#000,#fff)}"
        "#lonely{background:#0a0b0c;background:linear-gradient(#000)}"
        "#hinted{background:#0a0b0c;"
        "background:linear-gradient(#000,50%,#fff)}"
        "#spaced{background:#0a0b0c;"
        "background:linear-gradient(#000 0 50%,#fff)}"
        "#radial{background:#0a0b0c;"
        "background:radial-gradient(circle,#000,#fff)}"
        "#interpolated{background:linear-gradient(in oklab,"
        "lab(50% 40 30),color-mix(in srgb,#2468ac 75%,transparent))}"
        /* Tailwind v4's `to <side> in oklab` and the method on either side
           of the direction; a dangling method is still rejected. */
        "#interpolated-side{background:linear-gradient(to left in oklab,"
        "#000,#fff)}"
        "#interpolated-hue{background:linear-gradient("
        "in oklch longer hue 0.25turn,#000,#fff)}"
        "#interpolated-radial{background:radial-gradient(circle in oklab,"
        "#000,#fff)}"
        "#dangling{background:#0a0b0c;"
        "background:linear-gradient(to left in,#000,#fff)}"
        "#inherited{background-image:inherit}"
        "</style><body>"
        "<i id=down></i><i id=right></i><i id=corner></i><i id=angled></i>"
        "<i id=wrapped></i><i id=thirds></i><i id=spread></i>"
        "<i id=alpha></i><i id=alpha-two-position></i>"
        "<i id=nine></i><i id=repeating></i>"
        "<i id=turned></i><i id=lonely></i><i id=hinted></i>"
        "<i id=spaced></i><i id=radial></i><i id=interpolated></i>"
        "<i id=interpolated-side></i><i id=interpolated-hue></i>"
        "<i id=interpolated-radial></i><i id=dangling></i>"
        "<i id=inherit-parent style='background-image:linear-gradient("
        "to right,#123456,#abcdef)'><b id=inherited></b></i></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 30)
          && stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    ComputedStyle percent_position = {0};
    CHECK(style_parse_layer_list(
              &sheet, "50% 0%", strlen("50% 0%"), &percent_position, true,
              STYLE_LAYER_POSITION)
          && percent_position.background_position_x == 50
          && percent_position.background_position_y == 0);

#define GRADIENT_OF(id) \
    resolved_background_gradient( \
        &sheet, style_for_node(&sheet, find_id(root, (id)), NULL))

    /* An omitted angle is `to bottom`, i.e. 180deg, and the two ends
       default to 0% and 100%. */
    ComputedStyle down = style_for_node(
        &sheet, find_id(root, "down"), NULL);
    const StyleGradient *down_gradient =
        stylesheet_background_gradient(&sheet, &down);
    CHECK(down.background_image_kind == STYLE_BACKGROUND_IMAGE_GRADIENT
          && down.background_image == NULL
          && down_gradient != NULL
          && down_gradient->angle == 180
          && down_gradient->stop_count == 2
          && down_gradient->stops[0].position == 0
          && down_gradient->stops[1].position == 255
          && down_gradient->stops[0].argb == 0xffff9770u
          && down_gradient->stops[1].argb == 0xffff7d4du);

    CHECK(GRADIENT_OF("right")->angle == 90);
    /* Only a keyword takes its direction from the final tile size. */
    CHECK(GRADIENT_OF("corner")->angle == (45 | STYLE_GRADIENT_CORNER));
    CHECK(GRADIENT_OF("angled")->angle == 45);
    CHECK(GRADIENT_OF("wrapped")->angle == 70);

    const StyleGradient *thirds = GRADIENT_OF("thirds");
    CHECK(thirds != NULL && thirds->stop_count == 3
          && thirds->stops[0].position == 0
          && thirds->stops[1].position == 64
          && thirds->stops[2].position == 255);

    /* Interior stops with no offset spread evenly between their
       bracketing neighbours. */
    const StyleGradient *spread = GRADIENT_OF("spread");
    CHECK(spread != NULL && spread->stop_count == 4
          && spread->stops[0].position == 0
          && spread->stops[1].position == 85
          && spread->stops[2].position == 170
          && spread->stops[3].position == 255);

    CHECK(GRADIENT_OF("alpha")->stops[0].argb == 0x00000000u
          && GRADIENT_OF("alpha")->stops[1].argb
             == 0xff000000u);
    const StyleGradient *alpha_two = GRADIENT_OF("alpha-two-position");
    CHECK(alpha_two != NULL && alpha_two->stop_count == 3
          && alpha_two->stops[0].argb == 0x80010203u
          && alpha_two->stops[1].argb == 0x80010203u);

    ComputedStyle nine_style = style_for_node(
        &sheet, find_id(root, "nine"), NULL);
    const StyleGradient *nine =
        stylesheet_background_gradient(&sheet, &nine_style);
    CHECK(nine_style.background_image_kind == STYLE_BACKGROUND_IMAGE_GRADIENT
          && nine != NULL && nine->stop_count == 9
          && nine->stops[0].argb == 0xff000011u
          && nine->stops[8].argb == 0xff000099u);

    const StyleGradient *repeating = GRADIENT_OF("repeating");
    const StyleGradient *turned = GRADIENT_OF("turned");
    const StyleGradient *spaced = GRADIENT_OF("spaced");
    const StyleGradient *radial = GRADIENT_OF("radial");
    ComputedStyle interpolated_style = style_for_node(
        &sheet, find_id(root, "interpolated"), NULL);
    const StyleGradient *interpolated =
        stylesheet_background_gradient(&sheet, &interpolated_style);
    CHECK(repeating != NULL && turned != NULL && spaced != NULL
          && radial != NULL && interpolated != NULL
          && (repeating->angle & STYLE_GRADIENT_REPEATING) != 0
          && (turned->angle & STYLE_GRADIENT_ANGLE_MASK) == 90
          && spaced->stop_count == 3
          && spaced->stops[0].position == 0
          && spaced->stops[1].position == 128
          && spaced->stops[2].position == 255
          && (radial->angle & STYLE_GRADIENT_RADIAL) != 0
          && (radial->angle
              & STYLE_GRADIENT_RADIAL_CIRCLE) != 0
          && interpolated_style.background_image_kind
             == STYLE_BACKGROUND_IMAGE_GRADIENT
          && interpolated->stop_count == 2
          && (interpolated->stops[1].argb >> 24) == 191);
    const StyleGradient *interpolated_side = GRADIENT_OF("interpolated-side");
    const StyleGradient *interpolated_hue = GRADIENT_OF("interpolated-hue");
    const StyleGradient *interpolated_radial =
        GRADIENT_OF("interpolated-radial");
    CHECK(interpolated_side != NULL && interpolated_hue != NULL
          && interpolated_radial != NULL
          && (interpolated_side->angle & STYLE_GRADIENT_ANGLE_MASK) == 270
          && interpolated_side->stops[0].argb == 0xff000000u
          && (interpolated_hue->angle & STYLE_GRADIENT_ANGLE_MASK) == 90
          && (interpolated_radial->angle
              & STYLE_GRADIENT_RADIAL_CIRCLE) != 0);
    ComputedStyle inherit_parent = style_for_node(
        &sheet, find_id(root, "inherit-parent"), NULL);
    ComputedStyle inherited = style_for_node(
        &sheet, find_id(root, "inherited"), &inherit_parent);
    const StyleGradient *inherited_gradient =
        stylesheet_background_gradient(&sheet, &inherited);
    CHECK(inherited.background_image_kind
              == STYLE_BACKGROUND_IMAGE_GRADIENT
          && inherited_gradient != NULL
          && inherited_gradient->angle == 90
          && inherited_gradient->stops[0].argb == 0xff123456u
          && inherited_gradient->stops[1].argb == 0xffabcdefu);
    uint32_t modern_color = 0;
    uint8_t modern_alpha = 0;
    static const char modern_color_value[] =
        "light-dark(color-mix(in oklab, red 25%, blue), #000)";
    CHECK(style_color_parse(modern_color_value,
                            sizeof(modern_color_value) - 1,
                            &modern_color, &modern_alpha)
          && modern_alpha == 255
          && modern_color != 0xff0000 && modern_color != 0x0000ff);
    /* color-mix() takes the same interpolation methods as a gradient
       header: oklch (Tailwind v4) and a hue method parse, and XYZ mixes
       exactly as linear sRGB; an unknown space is still invalid. */
    static const char *const mixes[] = {
        "color-mix(in oklch, red, blue)",
        "color-mix(in oklch longer hue, red 25%, blue)",
        "color-mix(in xyz, red, blue)",
        "color-mix(in srgb-linear, red, blue)"
    };
    uint32_t mixed[4] = {0};
    for (size_t i = 0; i < sizeof(mixes) / sizeof(mixes[0]); i++) {
        uint8_t mixed_alpha = 0;
        CHECK(style_color_parse(mixes[i], strlen(mixes[i]), &mixed[i],
                                &mixed_alpha)
              && mixed_alpha == 255 && mixed[i] != 0xff0000
              && mixed[i] != 0x0000ff);
    }
    CHECK(mixed[2] == mixed[3]);
    static const char *const bad_mixes[] = {
        "color-mix(in nowhere, red, blue)",
        "color-mix(in oklab longer hue, red, blue)",
        "color-mix(in, red, blue)"
    };
    for (size_t i = 0; i < sizeof(bad_mixes) / sizeof(bad_mixes[0]); i++) {
        CHECK(!style_color_parse(bad_mixes[i], strlen(bad_mixes[i]),
                                 &modern_color, &modern_alpha));
    }

    const StyleGradient *hinted = GRADIENT_OF("hinted");
    CHECK(hinted != NULL && hinted->stop_count == 3
          && hinted->stops[1].argb == 0xff808080u
          && hinted->stops[1].position == 128);

    static const char *const rejected[] = {"lonely", "dangling"};
    for (size_t i = 0; i < sizeof(rejected) / sizeof(rejected[0]); i++) {
        ComputedStyle style = style_for_node(
            &sheet, find_id(root, rejected[i]), NULL);
        if (style.background_image_kind != STYLE_BACKGROUND_IMAGE_NONE
            || !style.has_background || style.background != 0x0a0b0c) {
            fprintf(stderr, "gradient %s not rejected: kind=%u bg=%06x\n",
                    rejected[i], style.background_image_kind,
                    style.background);
        }
        CHECK(style.background_image_kind == STYLE_BACKGROUND_IMAGE_NONE
              && style.has_background && style.background == 0x0a0b0c);
    }
#undef GRADIENT_OF

    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_compact_visual_css_extensions(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0}"
        "#ellipsis{display:block;width:42px;white-space:nowrap;"
        "overflow:hidden;text-overflow:ellipsis}"
        "#outline{display:block;width:20px;height:12px;"
        "outline:2px dashed #123456;outline-offset:3px}"
        "#clip{display:block;width:20px;height:20px;background:#f00;"
        "clip-path:circle()}"
        "#filtered{display:block;width:12px;height:12px;background:#f00;"
        "filter:grayscale(1)}"
        "#layers{display:block;width:20px;height:12px;"
        "background:linear-gradient(rgba(255,0,0,.5),rgba(255,0,0,.5)),"
        "linear-gradient(#0000ff,#0000ff)}"
        "table{border-collapse:collapse}td{border:4px solid #000}"
        "</style><body>"
        "<div id=ellipsis>one very long line</div>"
        "<div id=outline></div><div id=clip></div>"
        "<div id=filtered></div><div id=layers></div>"
        "<table id=table><tr><td>a</td><td>b</td></tr></table>"
        "</body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 24)
          && stylesheet_build(&sheet, budget, &document, 160)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 160));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *ellipsis = find_id(root, "ellipsis");
    lxb_dom_node_t *outline = find_id(root, "outline");
    lxb_dom_node_t *clip = find_id(root, "clip");
    lxb_dom_node_t *filtered = find_id(root, "filtered");
    lxb_dom_node_t *layers = find_id(root, "layers");
    lxb_dom_node_t *table = find_id(root, "table");
    ComputedStyle ellipsis_style =
        style_for_node(&sheet, ellipsis, NULL);
    ComputedStyle outline_style =
        style_for_node(&sheet, outline, NULL);
    ComputedStyle clip_style = style_for_node(&sheet, clip, NULL);
    ComputedStyle filter_style = style_for_node(&sheet, filtered, NULL);
    ComputedStyle layer_style = style_for_node(&sheet, layers, NULL);
    ComputedStyle table_style = style_for_node(&sheet, table, NULL);
    CHECK(computed_style_text_overflow_ellipsis(&ellipsis_style)
          && computed_style_overflow_x_hidden(&ellipsis_style)
          && computed_style_outline_width(&outline_style) == 2
          && computed_style_outline_style(&outline_style)
                 == STYLE_OUTLINE_DASHED
          && computed_style_outline_offset(&outline_style) == 3
          && outline_style.outline_color == 0x123456
          && computed_style_clip_path_type(&clip_style)
                 == STYLE_CLIP_PATH_CIRCLE
          && computed_style_filters_colors(&filter_style)
          && layer_style.background_image_kind
                 == STYLE_BACKGROUND_IMAGE_GRADIENT
          && stylesheet_background_gradient(&sheet, &layer_style) != NULL
          && table_style.table_border_collapse);
    const LayoutNodeBox *ellipsis_box =
        layout_box_for_node(&layout, ellipsis);
    const LayoutNodeBox *outline_box = layout_box_for_node(&layout, outline);
    const LayoutNodeBox *clip_box = layout_box_for_node(&layout, clip);
    const LayoutNodeBox *filter_box =
        layout_box_for_node(&layout, filtered);
    bool marker = false, dashed_outline = false, filtered_fill = false;
    CHECK(ellipsis_box != NULL && outline_box != NULL && clip_box != NULL
          && filter_box != NULL && clip_box->clips_x && clip_box->clips_y
          && layout_node_box_clip_radius(clip_box) == 10);
    for (size_t i = ellipsis_box->command_start;
         i < ellipsis_box->command_end; i++) {
        const DrawCommand *command = &layout.commands[i];
        marker = marker || (command->type == DRAW_TEXT
            && command->text_length == 3
            && memcmp(command->text, "\xe2\x80\xa6", 3) == 0);
    }
    for (size_t i = outline_box->command_start;
         i < outline_box->command_end; i++) {
        const DrawCommand *command = &layout.commands[i];
        dashed_outline = dashed_outline
            || (command->type == DRAW_STROKE_RECT
                && command->image_fit == LAYOUT_STROKE_DASHED
                && command->scale == 2);
    }
    for (size_t i = filter_box->command_start;
         i < filter_box->command_end; i++) {
        const DrawCommand *command = &layout.commands[i];
        filtered_fill = filtered_fill
            || (command->type == DRAW_FILL_RECT
                && draw_command_filter_code(command)
                       == 1u
                && layout.color_filter_count == 1u
                && style_filter_op_kind(layout.color_filters[0][0])
                       == STYLE_FILTER_GRAYSCALE);
    }
    CHECK(marker && dashed_outline && filtered_fill);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_bounded_typography_and_compositing(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0;background:#808080}"
        "#type{display:block;white-space:pre;tab-size:4;hyphens:none;"
        "font-kerning:none}"
        "#contrast{width:12px;height:8px;background:#c06020;filter:contrast(.5)}"
        "#saturate{width:12px;height:8px;background:#5080a0;filter:saturate(2)}"
        "#blend{width:12px;height:8px;background:#ff8040;mix-blend-mode:multiply}"
        "#blur{position:fixed;top:0;left:40px;width:40px;height:16px;"
        "background:rgba(255,255,255,.5);backdrop-filter:blur(2px)}"
        "</style><body><div id=type>A\tV soft&#173;hyphen</div>"
        "<div id=contrast></div><div id=saturate></div>"
        "<div id=blend></div><div id=blur></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 17)
          && stylesheet_build(&sheet, budget, &document, 120)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 120));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *type = find_id(root, "type");
    lxb_dom_node_t *contrast = find_id(root, "contrast");
    lxb_dom_node_t *saturate = find_id(root, "saturate");
    lxb_dom_node_t *blend = find_id(root, "blend");
    lxb_dom_node_t *blur = find_id(root, "blur");
    ComputedStyle type_style = style_for_node(&sheet, type, NULL);
    ComputedStyle contrast_style = style_for_node(&sheet, contrast, NULL);
    ComputedStyle saturate_style = style_for_node(&sheet, saturate, NULL);
    bool tab_length = true;
    CHECK(computed_style_tab_size(&type_style, &tab_length) == 4
          && !tab_length
          && computed_style_hyphens_none(&type_style)
          && computed_style_kerning_none(&type_style)
          && computed_style_filters_colors(&contrast_style)
          && computed_style_filters_colors(&saturate_style));
    bool text_no_kerning = false, contrast_low = false;
    bool saturate_high = false, multiply = false, blur_two = false;
    const LayoutNodeBox *boxes[5] = {
        layout_box_for_node(&layout, type),
        layout_box_for_node(&layout, contrast),
        layout_box_for_node(&layout, saturate),
        layout_box_for_node(&layout, blend),
        layout_box_for_node(&layout, blur)
    };
    for (unsigned box = 0; box < 5; box++) {
        CHECK(boxes[box] != NULL);
        for (size_t i = boxes[box]->command_start;
             i < boxes[box]->command_end; i++) {
            const DrawCommand *command = &layout.commands[i];
            if (box == 0 && command->type == DRAW_TEXT) {
                text_no_kerning |= draw_command_text_kerning_none(command);
            } else if (box == 1 && command->type == DRAW_FILL_RECT) {
                contrast_low |= draw_command_filter_code(command) == 1u
                    && layout.color_filters[0][0]
                           == (STYLE_FILTER_CONTRAST << 12 | 64);
            } else if (box == 2 && command->type == DRAW_FILL_RECT) {
                saturate_high |= draw_command_filter_code(command) == 2u
                    && layout.color_filters[1][0]
                           == (STYLE_FILTER_SATURATE << 12 | 256);
            } else if (box == 3 && command->type == DRAW_FILL_RECT) {
                multiply |= draw_command_blend_code(command) == 1u
                    && layout.mix_blend_modes[0]
                           == LAYOUT_MIX_BLEND_MULTIPLY;
            } else if (box == 4 && command->type == DRAW_FILL_RECT) {
                blur_two |= draw_command_backdrop_blur(command) == 2;
            }
        }
    }
    CHECK(text_no_kerning && contrast_low && saturate_high
          && multiply && blur_two);
    TileCache cache = {0};
    uint16_t *frame = budget_malloc(
        budget, 120u * 80u * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, 120u * 80u)
          && tile_cache_render_frame(&cache, 0, 120, 80, NULL)
          && cache.fixed_cache_builds == 0);
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static size_t backdrop_blur_command_count(const LayoutDocument *layout)
{
    size_t count = 0;
    for (size_t i = 0; layout != NULL && i < layout->count; i++)
        count += draw_command_backdrop_blur(&layout->commands[i]) != 0u;
    return count;
}

static int test_backdrop_filter_aggregate_budget(Budget *budget)
{
    static const char accepted[] =
        "<!doctype html><style>html,body{margin:0}.b{position:fixed;"
        "width:16px;height:16px;background:#ffffff80;"
        "backdrop-filter:blur(2px)}</style><body>"
        "<i class=b></i><i class=b></i><i class=b></i><i class=b></i>";
    static const char rejected[] =
        "<!doctype html><style>html,body{margin:0}.b{position:fixed;"
        "width:16px;height:16px;background:#ffffff80;"
        "backdrop-filter:blur(2px)}</style><body>"
        "<i class=b></i><i class=b></i><i class=b></i><i class=b></i>"
        "<i class=b></i>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(
              &document, budget, accepted, strlen(accepted), 17)
          && stylesheet_build(&sheet, budget, &document, 120)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 120)
          && backdrop_blur_command_count(&layout) == 4u);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);

    CHECK(document_parse(
              &document, budget, rejected, strlen(rejected), 17)
          && stylesheet_build(&sheet, budget, &document, 120)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 120)
          && backdrop_blur_command_count(&layout) == 0u);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_unresolved_mask_keeps_transparent_geometry(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0;background:#fff}"
        "#icon{display:block;width:20px;height:20px;background:#54595d;"
        "mask-image:url(https://example.test/icon.svg)}"
        "</style><body><span id=icon></span></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument unresolved = {0};
    LayoutDocument resolved = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 17)
          && stylesheet_build(&sheet, budget, &document, 64)
          && layout_build(&unresolved, budget, &document, &sheet,
                          NULL, NULL, 64));
    lxb_dom_node_t *icon = find_id(
        lxb_dom_interface_node(document.html), "icon");
    const LayoutNodeBox *unresolved_box =
        layout_box_for_node(&unresolved, icon);
    bool unresolved_fill = false;
    for (size_t i = 0; i < unresolved.count; i++) {
        const DrawCommand *command = &unresolved.commands[i];
        if (command->type == DRAW_FILL_RECT
            && command->color == 0x54595d) {
            unresolved_fill = true;
            break;
        }
    }
    CHECK(icon != NULL && unresolved_box != NULL
          && unresolved_box->width == 20 && unresolved_box->height == 20
          && !unresolved_fill
          && unresolved.unresolved_external_visuals);

    static unsigned char mask_pixels[] = {
        255, 255, 255, 255, 255, 255, 255, 255,
        255, 255, 255, 255, 255, 255, 255, 255
    };
    ImageResource mask = {
        .node = icon, .pixels = mask_pixels, .width = 2, .height = 2,
        .is_mask = true
    };
    ImageResources images = {.items = &mask, .count = 1};
    CHECK(layout_build(&resolved, budget, &document, &sheet,
                       NULL, &images, 64));
    const LayoutNodeBox *resolved_box = layout_box_for_node(&resolved, icon);
    bool resolved_mask = false;
    for (size_t i = 0; i < resolved.count; i++) {
        const DrawCommand *command = &resolved.commands[i];
        if (command->type == DRAW_IMAGE && command->image == &mask
            && command->color == 0x54595d) {
            resolved_mask = true;
            break;
        }
    }
    CHECK(resolved_box != NULL && resolved_mask
          && !resolved.unresolved_external_visuals
          && resolved_box->x == unresolved_box->x
          && resolved_box->y == unresolved_box->y
          && resolved_box->width == unresolved_box->width
          && resolved_box->height == unresolved_box->height);
    layout_destroy(&resolved);
    layout_destroy(&unresolved);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* A gradient mask on a box with no background only fades the box's
   content (CSS Masking 3); the box has nothing of its own to paint. A
   bar chart decorating a hero (an inset:0 z-index:0 cover whose chart
   fades out at the bottom) painted its text color through the mask as a
   dark band under the hero's content. A masked box with a background
   still paints that background through the mask. */
static int test_gradient_mask_without_background_paints_nothing(
    Budget *budget)
{
    enum { WIDTH = 64, HEIGHT = 72 };
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0;"
        "background:#fff;color:#1b1c1e}"
        "#hero{position:relative}"
        "#layer{position:absolute;inset:0;z-index:0;overflow:hidden;"
        "background:#edeff3}"
        "#chart{position:absolute;left:0;right:0;bottom:8px;height:40px;"
        "display:flex;align-items:flex-end;gap:5px;overflow:hidden;"
        "mask-image:linear-gradient(to bottom,#000 80%,transparent)}"
        ".bar{width:2px;flex-shrink:0;height:50%;"
        "background-image:linear-gradient(to bottom,#0533ff,transparent)}"
        "#content{position:relative;z-index:10;height:60px}"
        "#icon{width:8px;height:8px;background:#ff0000;"
        "mask-image:linear-gradient(#000,transparent)}"
        "</style><body><div id=hero><div id=layer><div id=chart>"
        "<span class=bar></span><span class=bar></span>"
        "<span class=bar></span></div></div><div id=content></div></div>"
        "<div id=icon></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    CHECK(document_parse(&document, budget, page, strlen(page), 23)
          && stylesheet_build(&sheet, budget, &document, WIDTH)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, WIDTH));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    const LayoutNodeBox *chart = layout_box_for_node(
        &layout, find_id(root, "chart"));
    CHECK(chart != NULL && chart->x == 0 && chart->y == 12
          && chart->width == WIDTH && chart->height == 40);
    bool text_color_fill = false;
    bool icon_mask_fill = false;
    size_t bar_gradients = 0;
    for (size_t i = 0; i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        if (command->type != DRAW_FILL_RECT) continue;
        if (command->color == 0x1b1c1e) text_color_fill = true;
        if (command->color == 0xff0000) icon_mask_fill = true;
        if ((command->image_fit & LAYOUT_FILL_GRADIENT_AS_MASK) == 0
            && command->width == 2
            && draw_command_fill_gradient(command, NULL))
            bar_gradients++;
    }
    if (text_color_fill || !icon_mask_fill || bar_gradients != 3) {
        fprintf(stderr, "gradient mask: text-color fill %d icon %d "
                "bars %zu\n", text_color_fill, icon_mask_fill,
                bar_gradients);
    }
    CHECK(!text_color_fill && icon_mask_fill && bar_gradients == 3);

    frame = budget_malloc(budget, WIDTH * HEIGHT * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, WIDTH * HEIGHT)
          && tile_cache_render_frame(&cache, 0, WIDTH, HEIGHT, NULL));
    /* Between the bars and above them the hero's light surface shows. */
    uint16_t gap = frame[(size_t) 15 * WIDTH + 4];
    uint16_t above_bars = frame[(size_t) 20 * WIDTH + 30];
    if (((gap >> 11) & 0x1fu) < 24u || ((above_bars >> 11) & 0x1fu) < 24u)
        fprintf(stderr, "gradient mask raster gap %04x above %04x\n",
                gap, above_bars);
    CHECK(((gap >> 11) & 0x1fu) >= 24u
          && ((above_bars >> 11) & 0x1fu) >= 24u);
    /* The box with a background fades from it to the page's color. */
    CHECK((frame[(size_t) 60 * WIDTH + 4] >> 5 & 0x3fu) < 10u
          && (frame[(size_t) 67 * WIDTH + 4] >> 5 & 0x3fu) > 50u);
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_retained_paint_stack_addresses_are_stable(Budget *budget)
{
    size_t baseline = budget->current;
    Stylesheet sheet = {.budget = budget};
    StylePaintStack first = {0};
    first.components = STYLE_PAINT_COMPONENT_TRANSFORM_ORIGIN;
    first.transform_origin_x = 17;
    uint16_t first_id = 0;
    CHECK(style_intern_paint_stack(&sheet, &first, &first_id)
              == STYLE_PAINT_INTERN_RETAINED
          && first_id == 1);
    const StylePaintStack *retained =
        stylesheet_paint_stack(&sheet, first_id);
    CHECK(retained != NULL && retained->transform_origin_x == 17);

    for (uint16_t value = 18; value <= 20; value++) {
        StylePaintStack next = first;
        next.transform_origin_x = value;
        uint16_t id = 0;
        CHECK(style_intern_paint_stack(&sheet, &next, &id)
                  == STYLE_PAINT_INTERN_RETAINED
              && id != 0);
    }
    /* Prevent an old contiguous four-entry allocation from extending in
       place, then cross its growth boundary. Layout may still hold `retained`
       while lazy pseudo-style resolution performs exactly this operation. */
    void *barrier = budget_malloc(budget, 4096);
    CHECK(barrier != NULL);
    StylePaintStack fifth = first;
    fifth.transform_origin_x = 21;
    uint16_t fifth_id = 0;
    CHECK(style_intern_paint_stack(&sheet, &fifth, &fifth_id)
              == STYLE_PAINT_INTERN_RETAINED
          && fifth_id == 5
          && stylesheet_paint_stack(&sheet, first_id) == retained
          && retained->transform_origin_x == 17);

    budget_free(budget, barrier);
    stylesheet_destroy(&sheet);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_bounded_shared_paint_stack(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>"
        "html{font-size:10px}"
        "#probe{background:linear-gradient(#100,#200),"
        "linear-gradient(#300,#400),linear-gradient(#500,#600)}"
        "#probe{background-origin:content-box,padding-box,border-box;"
        "background-clip:padding-box,border-box,content-box;"
        "mask-image:linear-gradient(#000,#fff),url(mask.svg);"
        "mask-size:50% 25%,10px 20px;"
        "mask-position:right 20% bottom 70%,5px 6px;"
        "mask-repeat:no-repeat,repeat-x}"
        "#mask-order{mask-image:url(order.svg);mask-position:7px 9px;"
        "mask-repeat:no-repeat;mask-size:12px 14px}"
        "#box-defaults{background-clip:content-box,padding-box}"
        "#text-clip{color:#17253d;-webkit-text-fill-color:transparent;"
        "background-image:linear-gradient(#000,#fff),"
        "linear-gradient(#123,#456);background-clip:text,text}"
        "#text-clip{background-image:linear-gradient(#000,#000)}"
        "#mask-replacement{mask-image:url(a.svg),url(b.svg);"
        "mask-image:none}"
        "#mask-shorthand{--icon:url(icon.svg);"
        "mask:var(--icon) center/100% 50% no-repeat}"
        "#pseudo-mask::before{content:'';display:block;width:16px;"
        "height:16px;mask:var(--default) center/100% 100% no-repeat}"
        "#webkit-mask{-webkit-mask:url(webkit.svg) 25% 75%/contain "
        "repeat-x}"
        "#background-position{background-image:linear-gradient(#111,#222);"
        "background-size:contain;"
        "background-position:bottom 1px right 2px}"
        "#sprite-position{background-image:linear-gradient(#333,#444);"
        "background-position:-2rem -37.8rem}"
        "#layered-sprite-position{background-image:linear-gradient(#555,#666),"
        "linear-gradient(#777,#888);background-position:-4px -8px,"
        "-12px -16px}"
        "#split-sprite{background-image:linear-gradient(transparent,transparent),"
        "url(sheet.svg)}#split-sprite{background-size:100%;background-position:0 -48px;"
        "background-repeat:no-repeat}"
        "#axis-position{background-image:linear-gradient(#111,#222);"
        "background-position:10% 20%;background-position-x:right 3px;"
        "background-position-y:75%}"
        "table{border-spacing:12px 7px}</style>"
        "<body><div id=probe></div><div id=mask-order></div>"
        "<div id=box-defaults></div>"
        "<div id=text-clip>Readable heading</div>"
        "<div id=mask-replacement></div>"
        "<div id=mask-shorthand></div><div id=pseudo-mask "
        "style='--icon:url(https://cdn.example/"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
        "aaaaaaaaaaaaaaaa.svg);"
        "--default:var(--icon)'></div>"
        "<div id=webkit-mask></div>"
        "<div id=background-position></div>"
        "<div id=sprite-position></div>"
        "<div id=layered-sprite-position></div>"
        "<div id=split-sprite></div>"
        "<div id=axis-position></div><div id=late></div>"
        "<table id=table><tr><td>x</td></tr>"
        "</table></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 24)
          && stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    ComputedStyle probe = style_for_node(
        &sheet, find_id(root, "probe"), NULL);
    const StylePaintStack *paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&probe));
    CHECK(paint != NULL
          && paint->backgrounds.count == 3
          && style_paint_layer(&paint->backgrounds, 0)->kind == STYLE_PAINT_IMAGE_GRADIENT
          && style_paint_layer(&paint->backgrounds, 1)->kind == STYLE_PAINT_IMAGE_GRADIENT
          && style_paint_layer(&paint->backgrounds, 2)->kind == STYLE_PAINT_IMAGE_GRADIENT
          && style_paint_layer(&paint->backgrounds, 0)->origin == STYLE_PAINT_BOX_CONTENT
          && style_paint_layer(&paint->backgrounds, 1)->origin == STYLE_PAINT_BOX_PADDING
          && style_paint_layer(&paint->backgrounds, 2)->origin == STYLE_PAINT_BOX_BORDER
          && style_paint_layer(&paint->backgrounds, 0)->clip == STYLE_PAINT_BOX_PADDING
          && style_paint_layer(&paint->backgrounds, 1)->clip == STYLE_PAINT_BOX_BORDER
          && style_paint_layer(&paint->backgrounds, 2)->clip == STYLE_PAINT_BOX_CONTENT
          && paint->masks.count == 2
          && style_paint_layer(&paint->masks, 0)->kind == STYLE_PAINT_IMAGE_GRADIENT
          && style_paint_layer(&paint->masks, 1)->kind == STYLE_PAINT_IMAGE_URL
          && style_paint_layer(&paint->masks, 0)->width == 50
          && style_paint_layer(&paint->masks, 0)->height == 25
          && (style_paint_layer(&paint->masks, 0)->flags
              & (STYLE_BACKGROUND_SIZE_EXPLICIT
                 | STYLE_BACKGROUND_WIDTH_PERCENT
                 | STYLE_BACKGROUND_HEIGHT_PERCENT))
             == (STYLE_BACKGROUND_SIZE_EXPLICIT
                 | STYLE_BACKGROUND_WIDTH_PERCENT
                 | STYLE_BACKGROUND_HEIGHT_PERCENT)
          && style_paint_layer(&paint->masks, 0)->position_x == 20
          && style_paint_layer(&paint->masks, 0)->position_y == 70
          && style_paint_layer(&paint->masks, 0)->position_edges
             == (STYLE_PAINT_POSITION_FROM_RIGHT
                 | STYLE_PAINT_POSITION_FROM_BOTTOM)
          && (style_paint_layer(&paint->masks, 0)->flags
              & (STYLE_BACKGROUND_NO_REPEAT_X
                 | STYLE_BACKGROUND_NO_REPEAT_Y))
             == (STYLE_BACKGROUND_NO_REPEAT_X
                 | STYLE_BACKGROUND_NO_REPEAT_Y)
          && style_paint_layer(&paint->masks, 1)->width == 10
          && style_paint_layer(&paint->masks, 1)->height == 20
          && style_paint_layer(&paint->masks, 1)->position_edges
             == (STYLE_PAINT_POSITION_X_PIXELS
                 | STYLE_PAINT_POSITION_Y_PIXELS)
          && (style_paint_layer(&paint->masks, 1)->flags
              & STYLE_BACKGROUND_NO_REPEAT_Y) != 0
          && sheet.paint_storage != NULL
          && sheet.paint_storage->count <= STYLE_PAINT_STACK_LIMIT);
    size_t retained_paint_floor = sizeof(*sheet.paint_storage)
        + sheet.paint_storage->capacity
            * sizeof(*sheet.paint_storage->blocks);
    for (size_t block = 0; block < sheet.paint_storage->capacity; block++) {
        if (sheet.paint_storage->blocks[block] != NULL) {
            retained_paint_floor += STYLE_PAINT_STACK_BLOCK_SIZE
                * sizeof(*sheet.paint_storage->blocks[block]);
        }
    }
    CHECK(stylesheet_retained_bytes(&sheet) >= retained_paint_floor);
    ComputedStyle mask_order = style_for_node(
        &sheet, find_id(root, "mask-order"), NULL);
    const StylePaintStack *mask_order_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&mask_order));
    CHECK(mask_order_paint != NULL && mask_order_paint->masks.count == 1
          && style_paint_layer(&mask_order_paint->masks, 0)->width == 12
          && style_paint_layer(&mask_order_paint->masks, 0)->height == 14
          && style_paint_layer(&mask_order_paint->masks, 0)->position_x == 7
          && style_paint_layer(&mask_order_paint->masks, 0)->position_y == 9
          && style_paint_layer(&mask_order_paint->masks, 0)->position_edges
             == (STYLE_PAINT_POSITION_X_PIXELS
                 | STYLE_PAINT_POSITION_Y_PIXELS)
          && (style_paint_layer(&mask_order_paint->masks, 0)->flags
              & (STYLE_BACKGROUND_NO_REPEAT_X
                 | STYLE_BACKGROUND_NO_REPEAT_Y))
             == (STYLE_BACKGROUND_NO_REPEAT_X
                 | STYLE_BACKGROUND_NO_REPEAT_Y));
    ComputedStyle box_defaults = style_for_node(
        &sheet, find_id(root, "box-defaults"), NULL);
    const StylePaintStack *box_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&box_defaults));
    CHECK(box_paint != NULL && box_paint->backgrounds.count == 2
          && style_paint_layer(&box_paint->backgrounds, 0)->origin
             == STYLE_PAINT_BOX_PADDING
          && style_paint_layer(&box_paint->backgrounds, 1)->origin
             == STYLE_PAINT_BOX_PADDING
          && style_paint_layer(&box_paint->backgrounds, 0)->clip
             == STYLE_PAINT_BOX_CONTENT
          && style_paint_layer(&box_paint->backgrounds, 1)->clip
             == STYLE_PAINT_BOX_PADDING);
    ComputedStyle text_clip = style_for_node(
        &sheet, find_id(root, "text-clip"), NULL);
    const StylePaintStack *text_clip_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&text_clip));
    CHECK(text_clip.color == 0x000000 && text_clip.color_alpha == 255
          && text_clip_paint != NULL
          && style_paint_layer(&text_clip_paint->backgrounds, 1)->kind
                 == STYLE_PAINT_IMAGE_NONE
          && style_paint_layer(&text_clip_paint->backgrounds, 0)->clip == STYLE_PAINT_BOX_TEXT
          && style_paint_layer(&text_clip_paint->backgrounds, 0)->origin
             == STYLE_PAINT_BOX_PADDING);
    ComputedStyle mask_replacement = style_for_node(
        &sheet, find_id(root, "mask-replacement"), NULL);
    const StylePaintStack *replacement_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&mask_replacement));
    CHECK(mask_replacement.mask_image == NULL
          && (replacement_paint == NULL
              || replacement_paint->masks.count == 0));
    ComputedStyle shorthand = style_for_node(
        &sheet, find_id(root, "mask-shorthand"), NULL);
    const StylePaintStack *shorthand_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&shorthand));
    CHECK(shorthand_paint != NULL
          && shorthand_paint->masks.count == 1
          && style_paint_layer(&shorthand_paint->masks, 0)->kind == STYLE_PAINT_IMAGE_URL
          && strcmp(style_paint_layer(&shorthand_paint->masks, 0)->image, "icon.svg") == 0
          && style_paint_layer(&shorthand_paint->masks, 0)->position_x == 50
          && style_paint_layer(&shorthand_paint->masks, 0)->position_y == 50
          && style_paint_layer(&shorthand_paint->masks, 0)->width == 100
          && style_paint_layer(&shorthand_paint->masks, 0)->height == 50
          && (style_paint_layer(&shorthand_paint->masks, 0)->flags
              & (STYLE_BACKGROUND_SIZE_EXPLICIT
                 | STYLE_BACKGROUND_WIDTH_PERCENT
                 | STYLE_BACKGROUND_HEIGHT_PERCENT
                 | STYLE_BACKGROUND_NO_REPEAT_X
                 | STYLE_BACKGROUND_NO_REPEAT_Y))
             == (STYLE_BACKGROUND_SIZE_EXPLICIT
                 | STYLE_BACKGROUND_WIDTH_PERCENT
                 | STYLE_BACKGROUND_HEIGHT_PERCENT
                 | STYLE_BACKGROUND_NO_REPEAT_X
                 | STYLE_BACKGROUND_NO_REPEAT_Y));
    lxb_dom_node_t *pseudo_node = find_id(root, "pseudo-mask");
    ComputedStyle pseudo_parent = style_for_node(
        &sheet, pseudo_node, NULL);
    ComputedStyle pseudo = style_for_pseudo(
        &sheet, pseudo_node, PSEUDO_BEFORE, &pseudo_parent);
    const StylePaintStack *pseudo_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&pseudo));
    CHECK(pseudo_paint != NULL && pseudo_paint->masks.count == 1
          && style_paint_layer(&pseudo_paint->masks, 0)->kind == STYLE_PAINT_IMAGE_URL
          && strncmp(style_paint_layer(&pseudo_paint->masks, 0)->image,
                     "https://cdn.example/", 20) == 0
          && strlen(style_paint_layer(&pseudo_paint->masks, 0)->image) > 220
          && strcmp(style_paint_layer(&pseudo_paint->masks, 0)->image
                        + strlen(style_paint_layer(&pseudo_paint->masks, 0)->image) - 4,
                    ".svg") == 0);
    ComputedStyle webkit_mask = style_for_node(
        &sheet, find_id(root, "webkit-mask"), NULL);
    const StylePaintStack *webkit_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&webkit_mask));
    CHECK(webkit_paint != NULL && webkit_paint->masks.count == 1
          && style_paint_layer(&webkit_paint->masks, 0)->kind == STYLE_PAINT_IMAGE_URL
          && style_paint_layer(&webkit_paint->masks, 0)->position_x == 25
          && style_paint_layer(&webkit_paint->masks, 0)->position_y == 75
          && style_paint_layer(&webkit_paint->masks, 0)->fit == LAYOUT_IMAGE_FIT_CONTAIN
          && (style_paint_layer(&webkit_paint->masks, 0)->flags
              & STYLE_BACKGROUND_NO_REPEAT_Y) != 0);
    ComputedStyle positioned = style_for_node(
        &sheet, find_id(root, "background-position"), NULL);
    const StylePaintStack *positioned_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&positioned));
    CHECK(positioned_paint != NULL
          && positioned_paint->backgrounds.count == 1
          && style_paint_layer(&positioned_paint->backgrounds, 0)->fit
             == LAYOUT_IMAGE_FIT_CONTAIN
          && style_paint_layer(&positioned_paint->backgrounds, 0)->position_x == 2
          && style_paint_layer(&positioned_paint->backgrounds, 0)->position_y == 1
          && style_paint_layer(&positioned_paint->backgrounds, 0)->position_edges
             == (STYLE_PAINT_POSITION_FROM_RIGHT
                 | STYLE_PAINT_POSITION_FROM_BOTTOM
                 | STYLE_PAINT_POSITION_X_PIXELS
                 | STYLE_PAINT_POSITION_Y_PIXELS));
    ComputedStyle sprite_positioned = style_for_node(
        &sheet, find_id(root, "sprite-position"), NULL);
    CHECK(sprite_positioned.background_position_x == -32
          && sprite_positioned.background_position_y == -605
          && (sprite_positioned.background_size_flags
              & STYLE_BACKGROUND_POSITION_PIXELS) != 0);
    ComputedStyle layered_sprite = style_for_node(
        &sheet, find_id(root, "layered-sprite-position"), NULL);
    const StylePaintStack *layered_sprite_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&layered_sprite));
    CHECK(layered_sprite_paint != NULL
          && layered_sprite_paint->backgrounds.count == 2
          && style_paint_layer(&layered_sprite_paint->backgrounds, 0)->position_x == -4
          && style_paint_layer(&layered_sprite_paint->backgrounds, 0)->position_y == -8
          && style_paint_layer(&layered_sprite_paint->backgrounds, 1)->position_x == -12
          && style_paint_layer(&layered_sprite_paint->backgrounds, 1)->position_y == -16
          && (style_paint_layer(&layered_sprite_paint->backgrounds, 1)->position_edges
              & (STYLE_PAINT_POSITION_X_PIXELS
                 | STYLE_PAINT_POSITION_Y_PIXELS))
             == (STYLE_PAINT_POSITION_X_PIXELS
                 | STYLE_PAINT_POSITION_Y_PIXELS));
    ComputedStyle split_sprite = style_for_node(
        &sheet, find_id(root, "split-sprite"), NULL);
    const StylePaintStack *split_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&split_sprite));
    CHECK(split_paint != NULL && split_paint->backgrounds.count == 2);
    for (size_t i = 0; i < 2; i++) {
        const StylePaintLayer *layer = style_paint_layer(
            &split_paint->backgrounds, i);
        CHECK(layer->position_y == -48 && layer->width == 100
              && (layer->flags
                  & (STYLE_BACKGROUND_SIZE_EXPLICIT | STYLE_BACKGROUND_WIDTH_PERCENT))
                 == (STYLE_BACKGROUND_SIZE_EXPLICIT | STYLE_BACKGROUND_WIDTH_PERCENT)
              && (layer->flags
                  & (STYLE_BACKGROUND_NO_REPEAT_X | STYLE_BACKGROUND_NO_REPEAT_Y))
                 == (STYLE_BACKGROUND_NO_REPEAT_X | STYLE_BACKGROUND_NO_REPEAT_Y));
    }
    ComputedStyle axis_positioned = style_for_node(
        &sheet, find_id(root, "axis-position"), NULL);
    const StylePaintStack *axis_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&axis_positioned));
    CHECK(axis_paint != NULL && axis_paint->backgrounds.count == 1
          && style_paint_layer(&axis_paint->backgrounds, 0)->position_x == 3
          && style_paint_layer(&axis_paint->backgrounds, 0)->position_y == 75
          && (style_paint_layer(&axis_paint->backgrounds, 0)->position_edges
              & (STYLE_PAINT_POSITION_FROM_RIGHT
                 | STYLE_PAINT_POSITION_X_PIXELS
                 | STYLE_PAINT_POSITION_FROM_BOTTOM
                 | STYLE_PAINT_POSITION_Y_PIXELS))
             == (STYLE_PAINT_POSITION_FROM_RIGHT
                 | STYLE_PAINT_POSITION_X_PIXELS));
    ComputedStyle table = style_for_node(
        &sheet, find_id(root, "table"), NULL);
    const StylePaintStack *table_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&table));
    CHECK(table_paint != NULL
          && (table_paint->components
              & STYLE_PAINT_COMPONENT_TABLE_SPACING) != 0
          && table_paint->table_spacing_x == 12
          && table_paint->table_spacing_y == 7);

    /* Exhausting an optional-quality table must not reject a later
       stylesheet.  Fill every representable ID, verify that the
       outcome is distinguishable from OOM, then parse declarations through
       every retained-paint property family which previously could fail the
       whole page. */
    for (unsigned candidate = 1;
         sheet.paint_storage->count < STYLE_PAINT_STACK_LIMIT
             && candidate < UINT16_MAX;
         candidate++) {
        StylePaintStack unique = {0};
        unique.components = STYLE_PAINT_COMPONENT_TRANSFORM_ORIGIN;
        unique.transform_origin_x = (uint16_t) candidate;
        unique.transform_origin_y = (uint16_t) (candidate ^ 0x5a5au);
        uint16_t id = 0;
        StylePaintInternResult result =
            style_intern_paint_stack(&sheet, &unique, &id);
        CHECK(result == STYLE_PAINT_INTERN_RETAINED
              && id != 0);
    }
    CHECK(sheet.paint_storage->count == STYLE_PAINT_STACK_LIMIT);
    StylePaintStack overflow = {0};
    overflow.components = STYLE_PAINT_COMPONENT_TEXT_SHADOW;
    overflow.text_shadow_count = 1;
    const StyleBoxShadow overflow_shadow = {.argb = UINT32_C(0xff123456)};
    overflow.text_shadows = &overflow_shadow;
    uint16_t overflow_id = 99;
    CHECK(style_intern_paint_stack(&sheet, &overflow, &overflow_id)
              == STYLE_PAINT_INTERN_LIMIT
          && overflow_id == 0
          && stylesheet_add_css(
                 &sheet,
                 "#late{transform-origin:37px 19px;"
                 "text-shadow:1px 2px #123456;"
                 "border-spacing:12px 7px;"
                 "border-radius:1px 2px 3px 4px;"
                 "background:linear-gradient(#000,#fff) right 2px "
                 "bottom 3px/contain no-repeat content-box padding-box;"
                 "mask-image:linear-gradient(#fff,#000);"
                 "mask-position:4px 5px;mask-size:6px 7px}",
                 strlen("#late{transform-origin:37px 19px;"
                        "text-shadow:1px 2px #123456;"
                        "border-spacing:12px 7px;"
                        "border-radius:1px 2px 3px 4px;"
                        "background:linear-gradient(#000,#fff) right 2px "
                        "bottom 3px/contain no-repeat content-box padding-box;"
                        "mask-image:linear-gradient(#fff,#000);"
                        "mask-position:4px 5px;mask-size:6px 7px}")));
    /* A gradient without a place among them leaves its average color. */
    lxb_dom_node_t *late = find_id(
        lxb_dom_interface_node(document.html), "late");
    ComputedStyle late_style = late == NULL
        ? (ComputedStyle) {0} : style_for_node(&sheet, late, NULL);
    CHECK(late != NULL && late_style.has_background
          && late_style.background == 0x7f7f7f);

    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);

    Budget failure_budget;
    budget_init(&failure_budget, 64u * 1024u);
    budget_inject_failure_after(&failure_budget, 0);
    Stylesheet failure_sheet = {.budget = &failure_budget};
    StylePaintStack first = {0};
    first.components = STYLE_PAINT_COMPONENT_TRANSFORM_ORIGIN;
    uint16_t failed_id = 99;
    CHECK(style_intern_paint_stack(&failure_sheet, &first, &failed_id)
              == STYLE_PAINT_INTERN_OOM
          && failed_id == 0);
    stylesheet_destroy(&failure_sheet);
    CHECK(failure_budget.current == 0);
    return 0;
}

static int test_style_value_transactionality(Budget *budget)
{
    size_t baseline = budget->current;
    static const char page[] =
        "<!doctype html><style>"
        "#parent{opacity:.4;visibility:hidden}"
        "#child{opacity:inherit;visibility:inherit}"
        "#box{margin:7px;padding:6px;border:5px solid;gap:4px;"
        "margin:bogus;padding:-2px;border-width:nope;gap:-3px}"
        "#thin{border:thin red}#dash{border:dashed thick red}"
        "#badstyle{border-style:dashed;"
        "border-style:solid dotted double dashed hidden}"
        "#badtop{border-top-style:dashed;"
        "border-top-style:solid dotted}"
        "#logical{writing-mode:vertical-rl;direction:ltr;"
        "border-inline-start-color:#123456;"
        "border-block-end-color:#abcdef}"
        "#percent{gap:10% 50%;border:2px solid;"
        "border-top-width:50%;border-right-width:calc(10% + 1px)}"
        "</style><div id=parent><span id=child></span></div>"
        "<div id=box></div><div id=thin></div><div id=dash></div>"
        "<div id=badstyle></div><div id=badtop></div>"
        "<div id=logical></div><div id=percent></div>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 67)
          && stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    ComputedStyle parent = style_for_node(
        &sheet, find_id(root, "parent"), NULL);
    ComputedStyle child = style_for_node(
        &sheet, find_id(root, "child"), &parent);
    CHECK(parent.opacity == 102 && child.opacity == parent.opacity
          && parent.visibility_hidden && child.visibility_hidden);
    ComputedStyle box = style_for_node(
        &sheet, find_id(root, "box"), NULL);
    CHECK(box.margin.top == 7 && box.margin.right == 7
          && box.margin.bottom == 7 && box.margin.left == 7
          && box.padding.top == 6 && box.padding.right == 6
          && box.padding.bottom == 6 && box.padding.left == 6
          && box.border.top == 5 && box.border.right == 5
          && box.border.bottom == 5 && box.border.left == 5
          && box.gap == 4 && box.row_gap == 4);
    ComputedStyle percent = style_for_node(
        &sheet, find_id(root, "percent"), NULL);
    CHECK(percent.row_gap == -11 && percent.gap == -51
          && percent.border.top == 2 && percent.border.right == 2
          && percent.border.bottom == 2 && percent.border.left == 2);
    ComputedStyle thin = style_for_node(
        &sheet, find_id(root, "thin"), NULL);
    ComputedStyle dash = style_for_node(
        &sheet, find_id(root, "dash"), NULL);
    CHECK(thin.border.top == 0
          && computed_style_border_line(&thin, STYLE_BORDER_TOP)
             == STYLE_BORDER_NONE
          && dash.border.top == 5
          && computed_style_border_line(&dash, STYLE_BORDER_TOP)
             == STYLE_BORDER_DASHED);
    ComputedStyle badstyle = style_for_node(
        &sheet, find_id(root, "badstyle"), NULL);
    ComputedStyle badtop = style_for_node(
        &sheet, find_id(root, "badtop"), NULL);
    CHECK(computed_style_border_line(&badstyle, STYLE_BORDER_TOP)
              == STYLE_BORDER_DASHED
          && computed_style_border_line(&badstyle, STYLE_BORDER_RIGHT)
              == STYLE_BORDER_DASHED
          && computed_style_border_line(&badtop, STYLE_BORDER_TOP)
              == STYLE_BORDER_DASHED);
    ComputedStyle logical = style_for_node(
        &sheet, find_id(root, "logical"), NULL);
    CHECK(stylesheet_border_color(
              &sheet, &logical, STYLE_BORDER_TOP, NULL) == 0x123456
          && stylesheet_border_color(
              &sheet, &logical, STYLE_BORDER_LEFT, NULL) == 0xabcdef);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_nested_selector_bounded_batching(Budget *budget)
{
    static const char p1[] =
        "paaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    static const char p2[] =
        "pbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    static const char p3[] =
        "pcccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc";
    static const char c1[] =
        "caaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    static const char c2[] =
        "cbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    static const char c3[] =
        "ccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc";
    char page[4096];
    int written = snprintf(
        page, sizeof(page),
        "<!doctype html><style>.%s,.%s,.%s{&.%s,&.%s,&.%s{color:#123456}}"
        "</style><div id=probe class='%s %s'></div>",
        p1, p2, p3, c1, c2, c3, p3, c3);
    CHECK(written > 0 && (size_t) written < sizeof(page));
    size_t baseline = budget->current;
    PocDocument document = {0};
    Stylesheet sheet = {0};
    CHECK(document_parse(
              &document, budget, page, (size_t) written, 69)
          && stylesheet_build(&sheet, budget, &document, 480));
    ComputedStyle probe = style_for_node(
        &sheet, find_id(lxb_dom_interface_node(document.html), "probe"),
        NULL);
    CHECK(probe.color == 0x123456
          && sheet.diagnostic_selector_drops == 0);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_corner_gradient_raster(Budget *budget)
{
    enum { WIDTH = 64, HEIGHT = 16 };
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0}"
        "div{width:64px;height:8px}"
        "#keyword{background:linear-gradient(to top right,#000,#fff)}"
        "#angle{background:linear-gradient(45deg,#000,#fff)}"
        "</style><body><div id=keyword></div><div id=angle></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t *frame = budget_malloc(budget, WIDTH * HEIGHT * sizeof(*frame));
    CHECK(frame && document_parse(&document, budget, page, strlen(page), 10)
          && stylesheet_build(&sheet, budget, &document, WIDTH)
          && layout_build(&layout, budget, &document, &sheet, NULL, NULL, WIDTH)
          && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, WIDTH * HEIGHT)
          && tile_cache_render_frame(&cache, 0, WIDTH, HEIGHT, NULL));
    /* Top left and bottom right project near the midpoint for the
       keyword, but are far apart on an explicit diagonal. */
    int top_left = frame[0] & 31;
    int bottom_right = frame[8 * WIDTH - 1] & 31;
    CHECK(top_left >= 12 && top_left <= 18 &&
          bottom_right >= 12 && bottom_right <= 18);
    CHECK((frame[8 * WIDTH] & 31) < 6 &&
          (frame[16 * WIDTH - 1] & 31) > 25);
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_linear_gradient_raster(Budget *budget)
{
    CHECK(test_corner_gradient_raster(budget) == 0);
    enum { FRAME_WIDTH = 64, FRAME_HEIGHT = 32 };
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0;background:#fff}"
        "#ramp{position:absolute;left:0;top:0;width:32px;height:32px;"
        "background:linear-gradient(to right,#ff0000,#0000ff)}"
        "#radial-ramp{position:absolute;left:32px;top:0;width:32px;height:32px;"
        "background:radial-gradient(circle,#000,#fff)}"
        "</style><body><div id=ramp></div><div id=radial-ramp></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    CHECK(document_parse(&document, budget, page, strlen(page), 10)
          && stylesheet_build(&sheet, budget, &document, FRAME_WIDTH)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, FRAME_WIDTH));
    /* The ramp is interned once into the bounded per-document table and the
       fill command carries its slot. */
    size_t slot = SIZE_MAX;
    const DrawCommand *ramp_command = NULL;
    for (size_t i = 0; i < layout.count; i++) {
        size_t candidate = 0;
        if (draw_command_fill_gradient(&layout.commands[i], &candidate)) {
            ramp_command = &layout.commands[i];
            slot = candidate;
            break;
        }
    }
    CHECK(ramp_command != NULL && slot == 0 && layout.gradient_count == 2
          && layout.gradients[0]->ramp.angle == 90
          && layout.gradients[0]->ramp.stop_count == 2);

    frame = budget_malloc(
        budget, FRAME_WIDTH * FRAME_HEIGHT * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, FRAME_WIDTH * FRAME_HEIGHT)
          && tile_cache_render_frame(&cache, 0, FRAME_WIDTH, FRAME_HEIGHT,
                                     NULL));
    /* Axial ramp: red falls and blue rises monotonically left to right. */
    int sample_row = 16;
    int columns[3] = {1, 16, 30};
    unsigned red[3], blue[3];
    for (int i = 0; i < 3; i++) {
        uint16_t pixel = frame[(size_t) sample_row * FRAME_WIDTH
                               + columns[i]];
        red[i] = (pixel >> 11) & 0x1fu;
        blue[i] = pixel & 0x1fu;
    }
    if (!(red[0] > red[1] && red[1] > red[2]
          && blue[0] < blue[1] && blue[1] < blue[2]
          && red[0] > 24 && blue[2] > 24)) {
        fprintf(stderr, "gradient raster r=%u/%u/%u b=%u/%u/%u\n",
                red[0], red[1], red[2], blue[0], blue[1], blue[2]);
    }
    CHECK(red[0] > red[1] && red[1] > red[2]
          && blue[0] < blue[1] && blue[1] < blue[2]
          && red[0] > 24 && blue[2] > 24);
    /* A vertical sample must not vary: the axis is horizontal. */
    CHECK(frame[(size_t) 4 * FRAME_WIDTH + 16]
          == frame[(size_t) 28 * FRAME_WIDTH + 16]);
    uint16_t radial_center = frame[(size_t) 16 * FRAME_WIDTH + 48];
    uint16_t radial_corner = frame[(size_t) 1 * FRAME_WIDTH + 33];
    CHECK(radial_center < radial_corner);
    uint64_t first_gradient_hits = cache.gradient_lut_hits;
    tile_cache_invalidate_rect(&cache, 0, 0, FRAME_WIDTH, FRAME_HEIGHT);
    CHECK(cache.gradient_lut_builds == 2
          && tile_cache_render_frame(
                 &cache, 0, FRAME_WIDTH, FRAME_HEIGHT, NULL)
          && cache.gradient_lut_builds == 2
          && cache.gradient_lut_hits >= first_gradient_hits + 2);
    CHECK(cache.gradient_cache != NULL);
    CHECK(tile_cache_reclaim_optional(&cache) > 0
          && cache.gradient_cache == NULL);
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_background_layers_paint_front_to_back(Budget *budget)
{
    enum { WIDTH = 16, HEIGHT = 16 };
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0}"
        "#layers{width:16px;height:16px;background-image:"
        "linear-gradient(#f00,#f00),linear-gradient(#00f,#00f)}"
        "</style><body><div id=layers></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    CHECK(document_parse(&document, budget, page, strlen(page), 8)
          && stylesheet_build(&sheet, budget, &document, WIDTH)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, WIDTH));
    size_t gradients = 0;
    for (size_t i = 0; i < layout.count; i++) {
        if (draw_command_fill_gradient(&layout.commands[i], NULL)) {
            gradients++;
        }
    }
    frame = budget_malloc(budget, WIDTH * HEIGHT * sizeof(*frame));
    CHECK(gradients == 2 && frame != NULL
          && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, WIDTH * HEIGHT)
          && tile_cache_render_frame(&cache, 0, WIDTH, HEIGHT, NULL));
    uint16_t center = frame[(HEIGHT / 2) * WIDTH + WIDTH / 2];
    CHECK(((center >> 11) & 0x1fu) > 24u && (center & 0x1fu) < 4u);
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);

    /* Layered gradients keep the box's rounded corners. chatgpt.com's dark
       composer is two gradient layers on a border-radius pill; the layer
       radius was stored where only image layers read it, so it painted as a
       square slab. */
    static const char rounded_page[] =
        "<!doctype html><style>html,body{margin:0;padding:0;"
        "background:#fff}"
        "#layers{width:16px;height:16px;border-radius:8px;background-image:"
        "linear-gradient(#f00,#f00),linear-gradient(#00f,#00f)}"
        "</style><body><div id=layers></div></body>";
    PocDocument rounded_document = {0};
    Stylesheet rounded_sheet = {0};
    LayoutDocument rounded_layout = {0};
    TileCache rounded_cache = {0};
    uint16_t *rounded_frame = budget_malloc(
        budget, WIDTH * HEIGHT * sizeof(*rounded_frame));
    CHECK(rounded_frame != NULL
          && document_parse(&rounded_document, budget, rounded_page,
                            strlen(rounded_page), 8)
          && stylesheet_build(&rounded_sheet, budget, &rounded_document, WIDTH)
          && layout_build(&rounded_layout, budget, &rounded_document,
                          &rounded_sheet, NULL, NULL, WIDTH)
          && tile_cache_init(&rounded_cache, budget, &rounded_layout, 4)
          && tile_cache_set_frame(&rounded_cache, rounded_frame,
                                  WIDTH * HEIGHT)
          && tile_cache_render_frame(&rounded_cache, 0, WIDTH, HEIGHT, NULL));
    uint16_t corner = rounded_frame[0];
    uint16_t rounded_center = rounded_frame[(HEIGHT / 2) * WIDTH + WIDTH / 2];
    CHECK(corner == 0xffffu
          && ((rounded_center >> 11) & 0x1fu) > 24u
          && (rounded_center & 0x1fu) < 4u);
    tile_cache_destroy(&rounded_cache);
    budget_free(budget, rounded_frame);
    layout_destroy(&rounded_layout);
    stylesheet_destroy(&rounded_sheet);
    document_destroy(&rounded_document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_box_shadow_parse(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0}"
        "#plain{box-shadow:2px 4px}"
        "#blurred{box-shadow:2px 4px 6px rgba(0,0,0,0.5)}"
        "#full{box-shadow:1px -2px 3px 4px #112233}"
        "#negative{box-shadow:0 0 4px -3px #000}"
        "#leading{box-shadow:#abcdef 5px 6px}"
        "#stacked{box-shadow:1px 1px #000,2px 2px 3px #fff}"
        "#insetting{box-shadow:inset 0 1px 2px #000}"
        "#none{box-shadow:2px 2px #000;box-shadow:none}"
        /* Hostile geometry: parses, but every component is clamped to the
           field sizes so the raster job stays bounded. */
        "#hostile{box-shadow:99999px -99999px 99999px 99999px #f0f}"
        "#listed{box-shadow:1px 1px red,2px 2px red,3px 3px red,4px 4px red,"
        "5px 5px red,0 0 0 100px #0f0}"
        /* Each of these is outside the bounded grammar, so the declaration
           is invalid and the preceding shadow must survive. */
        "#emunit{box-shadow:1px 1px #000;box-shadow:1em 1em #f00}"
        "#percent{box-shadow:1px 1px #000;box-shadow:10% 10% #f00}"
        "#unitless{box-shadow:1px 1px #000;box-shadow:3 4 #f00}"
        "#onelength{box-shadow:1px 1px #000;box-shadow:4px #f00}"
        "#negblur{box-shadow:1px 1px #000;box-shadow:1px 1px -5px #f00}"
        "#twocolors{box-shadow:1px 1px #000;box-shadow:1px 1px #f00 #0f0}"
        /* Tailwind v4's shadow-md: four transparent `0 0 #0000` layers
           take no slot, so the two visible ones fit; an all-transparent
           value is a valid "no shadow" that overrides the earlier one. */
        "#tailwind{box-shadow:0 0 #0000,0 0 #0000,0 0 #0000,0 0 #0000,"
        "0 4px 6px -1px #0000001a,0 2px 4px -2px #0000001a}"
        "#transparent{box-shadow:1px 1px #000;box-shadow:0 0 #0000}"
        "</style><body>"
        "<i id=plain></i><i id=blurred></i><i id=full></i>"
        "<i id=negative></i><i id=leading></i><i id=stacked></i>"
        "<i id=insetting></i><i id=none></i><i id=hostile></i>"
        "<i id=listed></i><i id=emunit></i><i id=percent></i>"
        "<i id=unitless></i><i id=onelength></i><i id=negblur></i>"
        "<i id=twocolors></i><i id=tailwind></i><i id=transparent></i>"
        "</body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 31)
          && stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);

#define SHADOW_OF(id) style_for_node(&sheet, find_id(root, (id)), NULL)
#define SHADOW_COUNT(style) stylesheet_box_shadow_count(&sheet, &(style))
#define SHADOW_AT(style, index) stylesheet_box_shadow(&sheet, &(style), (index))

    /* Two lengths only: no blur, no spread, and the colour defaults to
       currentColor rather than to a literal. */
    ComputedStyle plain = SHADOW_OF("plain");
    const StyleBoxShadow *plain_shadow = SHADOW_AT(plain, 0);
    CHECK(SHADOW_COUNT(plain) == 1 && plain_shadow != NULL
          && plain_shadow->offset_x == 2
          && plain_shadow->offset_y == 4
          && style_box_shadow_blur(plain_shadow) == 0
          && plain_shadow->spread == 0
          && style_box_shadow_uses_current_color(plain_shadow)
          && !style_box_shadow_is_inset(plain_shadow));

    ComputedStyle blurred = SHADOW_OF("blurred");
    const StyleBoxShadow *blurred_shadow = SHADOW_AT(blurred, 0);
    CHECK(SHADOW_COUNT(blurred) == 1 && blurred_shadow != NULL
          && style_box_shadow_blur(blurred_shadow) == 6
          && !style_box_shadow_uses_current_color(blurred_shadow)
          && (blurred_shadow->argb & 0x00ffffffu) == 0u
          && ((blurred_shadow->argb >> 24) & 0xffu) >= 126u
          && ((blurred_shadow->argb >> 24) & 0xffu) <= 129u);

    ComputedStyle full = SHADOW_OF("full");
    const StyleBoxShadow *full_shadow = SHADOW_AT(full, 0);
    CHECK(SHADOW_COUNT(full) == 1 && full_shadow != NULL
          && full_shadow->offset_x == 1
          && full_shadow->offset_y == -2
          && style_box_shadow_blur(full_shadow) == 3
          && full_shadow->spread == 4
          && full_shadow->argb == 0xff112233u);

    /* A negative spread is legal and shrinks the shadow. */
    ComputedStyle negative = SHADOW_OF("negative");
    const StyleBoxShadow *negative_shadow = SHADOW_AT(negative, 0);
    CHECK(negative_shadow != NULL && negative_shadow->spread == -3);
    /* The colour may lead the lengths. */
    ComputedStyle leading = SHADOW_OF("leading");
    const StyleBoxShadow *leading_shadow = SHADOW_AT(leading, 0);
    CHECK(SHADOW_COUNT(leading) == 1 && leading_shadow != NULL
          && leading_shadow->offset_x == 5
          && leading_shadow->argb == 0xffabcdefu);

    ComputedStyle stacked = SHADOW_OF("stacked");
    const StyleBoxShadow *stacked_first = SHADOW_AT(stacked, 0);
    const StyleBoxShadow *stacked_second = SHADOW_AT(stacked, 1);
    CHECK(SHADOW_COUNT(stacked) == 2
          && stacked_first != NULL && stacked_second != NULL
          && stacked_first->argb == 0xff000000u
          && stacked_second->argb == 0xffffffffu
          && style_box_shadow_blur(stacked_second) == 3);

    /* inset parses and is retained (so the declaration stays valid) even
       though this pass does not paint it. */
    ComputedStyle insetting = SHADOW_OF("insetting");
    CHECK(SHADOW_COUNT(insetting) == 1
          && style_box_shadow_is_inset(SHADOW_AT(insetting, 0)));

    ComputedStyle no_shadow = SHADOW_OF("none");
    CHECK(SHADOW_COUNT(no_shadow) == 0);

    ComputedStyle tailwind = SHADOW_OF("tailwind");
    const StyleBoxShadow *tailwind_first = SHADOW_AT(tailwind, 0);
    CHECK(SHADOW_COUNT(tailwind) == 2 && tailwind_first != NULL
          && tailwind_first->offset_y == 4 && tailwind_first->spread == -1
          && tailwind_first->argb == 0x1a000000u);
    ComputedStyle transparent = SHADOW_OF("transparent");
    CHECK(SHADOW_COUNT(transparent) == 0);

    ComputedStyle hostile = SHADOW_OF("hostile");
    const StyleBoxShadow *hostile_shadow = SHADOW_AT(hostile, 0);
    CHECK(SHADOW_COUNT(hostile) == 1 && hostile_shadow != NULL
          && hostile_shadow->offset_x == INT16_MAX
          && hostile_shadow->offset_y <= -INT16_MAX
          && style_box_shadow_blur(hostile_shadow)
             == STYLE_BOX_SHADOW_BLUR_LIMIT
          && hostile_shadow->spread == INT16_MAX);
    /* Every layer of a longer list is kept. */
    ComputedStyle listed = SHADOW_OF("listed");
    CHECK(SHADOW_COUNT(listed) == 6
          && SHADOW_AT(listed, 4)->offset_x == 5
          && SHADOW_AT(listed, 5)->spread == 100);

    ComputedStyle emunit = SHADOW_OF("emunit");
    const StyleBoxShadow *emunit_shadow = SHADOW_AT(emunit, 0);
    CHECK(SHADOW_COUNT(emunit) == 1 && emunit_shadow != NULL
          && emunit_shadow->offset_x == 16
          && emunit_shadow->offset_y == 16
          && emunit_shadow->argb == UINT32_C(0xffff0000));

    static const char *const rejected[] = {
        "percent", "unitless", "onelength", "negblur",
        "twocolors"
    };
    for (size_t i = 0; i < sizeof(rejected) / sizeof(rejected[0]); i++) {
        ComputedStyle style = SHADOW_OF(rejected[i]);
        const StyleBoxShadow *shadow = SHADOW_AT(style, 0);
        size_t count = SHADOW_COUNT(style);
        if (count != 1 || shadow == NULL
            || shadow->offset_x != 1
            || shadow->argb != 0xff000000u) {
            fprintf(stderr, "box-shadow %s not rejected: count=%u argb=%08x\n",
                    rejected[i], (unsigned) count,
                    shadow == NULL ? 0u : shadow->argb);
        }
        CHECK(count == 1 && shadow != NULL
              && shadow->offset_x == 1
              && shadow->argb == 0xff000000u);
    }
#undef SHADOW_AT
#undef SHADOW_COUNT
#undef SHADOW_OF

    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_text_shadow_cascade_and_display_list(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0;color:#123456;"
        "text-shadow:1px 2px 0 currentcolor}"
        "#multi{text-shadow:2px 3px 4px rgba(255,0,0,.5),"
        "-1px 0 0 #00ff00}"
        "#none{text-shadow:none}"
        "#invalid{text-shadow:3px 4px #010203;"
        "text-shadow:1px 2px 3px 4px #ffffff}"
        "#math{font-size:20px;text-shadow:"
        "calc(.5em + 2px) 0 1px #abcdef}"
        "#pseudo::before{content:\"P\";text-shadow:2px 0 #fedcba}"
        "</style><body><span id=child>CHILD</span>"
        "<span id=multi>MULTI</span><span id=none>NONE</span>"
        "<span id=invalid>INVALID</span><span id=math>MATH</span>"
        "<span id=pseudo></span></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 31)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *child = find_id(root, "child");
    lxb_dom_node_t *body = child == NULL ? NULL : child->parent;
    lxb_dom_node_t *multi = find_id(root, "multi");
    lxb_dom_node_t *none = find_id(root, "none");
    lxb_dom_node_t *invalid = find_id(root, "invalid");
    lxb_dom_node_t *math = find_id(root, "math");
    ComputedStyle body_style = style_for_node(&sheet, body, NULL);
    ComputedStyle child_style =
        style_for_node(&sheet, child, &body_style);
    ComputedStyle multi_style =
        style_for_node(&sheet, multi, &body_style);
    ComputedStyle none_style =
        style_for_node(&sheet, none, &body_style);
    ComputedStyle invalid_style =
        style_for_node(&sheet, invalid, &body_style);
    ComputedStyle math_style =
        style_for_node(&sheet, math, &body_style);
    const StylePaintStack *child_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&child_style));
    const StylePaintStack *multi_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&multi_style));
    const StylePaintStack *none_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&none_style));
    const StylePaintStack *invalid_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&invalid_style));
    const StylePaintStack *math_paint = stylesheet_paint_stack(
        &sheet, computed_style_paint_stack_id(&math_style));
    CHECK(child_paint != NULL
          && child_paint->text_shadow_count == 1
          && child_paint->text_shadows[0].offset_x == 1
          && child_paint->text_shadows[0].offset_y == 2
          && style_box_shadow_uses_current_color(
                 &child_paint->text_shadows[0]));
    CHECK(multi_paint != NULL
          && multi_paint->text_shadow_count == 2
          && style_box_shadow_blur(&multi_paint->text_shadows[0]) == 4
          && multi_paint->text_shadows[1].offset_x == -1);
    CHECK(none_paint != NULL
          && none_paint->text_shadow_count == 0);
    CHECK(invalid_paint != NULL
          && invalid_paint->text_shadow_count == 1
          && invalid_paint->text_shadows[0].offset_x == 3
          && invalid_paint->text_shadows[0].argb == UINT32_C(0xff010203));
    CHECK(math_paint != NULL
          && math_paint->text_shadow_count == 1
          && math_paint->text_shadows[0].offset_x == 12
          && style_box_shadow_blur(&math_paint->text_shadows[0]) == 1);

    size_t child_texts = 0, multi_texts = 0, none_texts = 0;
    bool saw_blurred_red = false;
    bool saw_green = false;
    bool saw_pseudo_shadow = false;
    for (size_t i = 0; i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        if (command->type != DRAW_TEXT || command->text == NULL) continue;
        if (command->text_length == 5
            && memcmp(command->text, "CHILD", 5) == 0) {
            child_texts++;
        } else if (command->text_length == 5
                   && memcmp(command->text, "MULTI", 5) == 0) {
            multi_texts++;
            if (draw_command_is_text_shadow(command)
                && command->color == UINT32_C(0xff0000)
                && draw_command_text_shadow_blur(command) == 4) {
                saw_blurred_red = true;
            }
            if (draw_command_is_text_shadow(command)
                && command->color == UINT32_C(0x00ff00)) {
                saw_green = true;
            }
        } else if (command->text_length == 4
                   && memcmp(command->text, "NONE", 4) == 0) {
            none_texts++;
        } else if (command->text_length == 1 && command->text[0] == 'P'
                   && draw_command_is_text_shadow(command)
                   && command->color == UINT32_C(0xfedcba)) {
            saw_pseudo_shadow = true;
        }
    }
    CHECK(child_texts == 2);
    CHECK(multi_texts == 3 && saw_blurred_red && saw_green);
    CHECK(none_texts == 1);
    CHECK(saw_pseudo_shadow);

    enum { FRAME_WIDTH = 480, FRAME_HEIGHT = 64 };
    TileCache cache = {0};
    uint16_t *frame = budget_malloc(
        budget, FRAME_WIDTH * FRAME_HEIGHT * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, FRAME_WIDTH * FRAME_HEIGHT)
          && tile_cache_render_frame(&cache, 0, FRAME_WIDTH, FRAME_HEIGHT,
                                     NULL));
    size_t red_shadow_pixels = 0;
    for (size_t i = 0; i < FRAME_WIDTH * FRAME_HEIGHT; i++) {
        unsigned red = (frame[i] >> 11) & 31u;
        unsigned green = (frame[i] >> 5) & 63u;
        unsigned blue = frame[i] & 31u;
        /* The half-alpha red blur is the only authored surface whose red
           channel can dominate both blue and the doubled green channel. */
        if (red > blue + 6u && red * 2u > green + 8u) {
            red_shadow_pixels++;
        }
    }
    CHECK(red_shadow_pixels != 0);
    tile_cache_destroy(&cache);
    budget_free(budget, frame);

    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* Ordered (Bayer) dithering at the 24-bit -> RGB565 step.  The gradient here
   is deliberately shallow: red runs 0x30..0x34, which is less than one 5-bit
   quantisation step, so truncation collapses the whole ramp to a single code
   and only dithering can produce more than one.  The flat fill beside it
   pins the other half of the contract -- flat surfaces must stay flat, since
   dithering them is pure added noise. */
static int test_rgb565_ordered_dither(Budget *budget)
{
    enum { FRAME_WIDTH = 64, FRAME_HEIGHT = 32 };
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0;background:#fff}"
        "div{display:block;width:64px;height:16px}"
        "#ramp{background:linear-gradient(to right,#303030,#343434)}"
        "#flat{background:#303030}"
        "</style><body><div id=ramp></div><div id=flat></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    uint16_t *again = NULL;
    CHECK(document_parse(&document, budget, page, strlen(page), 14)
          && stylesheet_build(&sheet, budget, &document, FRAME_WIDTH)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, FRAME_WIDTH));
    frame = budget_malloc(
        budget, FRAME_WIDTH * FRAME_HEIGHT * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, FRAME_WIDTH * FRAME_HEIGHT)
          && tile_cache_render_frame(&cache, 0, FRAME_WIDTH, FRAME_HEIGHT,
                                     NULL));

    /* The ramp row must carry more than one code: without dithering the
       whole 0x30..0x34 span truncates to the same 5-bit red. */
    unsigned ramp_low = 32u, ramp_high = 0u;
    for (int x = 0; x < FRAME_WIDTH; x++) {
        unsigned red = (frame[(size_t) 8 * FRAME_WIDTH + x] >> 11) & 0x1fu;
        if (red < ramp_low) ramp_low = red;
        if (red > ramp_high) ramp_high = red;
    }
    if (ramp_high <= ramp_low) {
        fprintf(stderr, "dither ramp not spread: %u..%u\n",
                ramp_low, ramp_high);
    }
    CHECK(ramp_high > ramp_low && ramp_high - ramp_low == 1u);

    /* The flat fill must be exactly uniform -- a flat surface has no band to
       break up, so dithering it would only add stipple. */
    uint16_t flat = frame[(size_t) 24 * FRAME_WIDTH];
    for (int x = 1; x < FRAME_WIDTH; x++) {
        CHECK(frame[(size_t) 24 * FRAME_WIDTH + x] == flat);
    }

    /* A Bayer threshold is a pure function of (x, y, colour), so re-rendering
       the same frame through a fresh cache must be byte-identical.  This is
       the property that error diffusion would not have, and that the M3
       host/device frame-hash discipline depends on. */
    again = budget_malloc(
        budget, FRAME_WIDTH * FRAME_HEIGHT * sizeof(*again));
    TileCache second = {0};
    CHECK(again != NULL && tile_cache_init(&second, budget, &layout, 4)
          && tile_cache_set_frame(&second, again, FRAME_WIDTH * FRAME_HEIGHT)
          && tile_cache_render_frame(&second, 0, FRAME_WIDTH, FRAME_HEIGHT,
                                     NULL)
          && memcmp(frame, again,
                    FRAME_WIDTH * FRAME_HEIGHT * sizeof(*frame)) == 0);
    tile_cache_destroy(&second);
    budget_free(budget, again);

    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_rgb565_neutral_coordination(Budget *budget)
{
    enum { FRAME_WIDTH = 64, FRAME_HEIGHT = 48 };
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0;background:#fff}"
        "div{display:block;width:64px;height:16px}"
        "#neutral{background:#f8f9fa}"
        "#neutral-rounded{background:#f8f9fa;border-radius:5px}"
        "#chromatic{background:#f6f6ef}"
        "</style><body><div id=neutral></div>"
        "<div id=neutral-rounded></div><div id=chromatic></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    CHECK(document_parse(&document, budget, page, strlen(page), 14)
          && stylesheet_build(&sheet, budget, &document, FRAME_WIDTH)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, FRAME_WIDTH));
    frame = budget_malloc(
        budget, FRAME_WIDTH * FRAME_HEIGHT * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, FRAME_WIDTH * FRAME_HEIGHT)
          && tile_cache_render_frame(&cache, 0, FRAME_WIDTH, FRAME_HEIGHT,
                                     NULL));

    uint16_t coordinated = (uint16_t) ((30u << 11) | (61u << 5) | 30u);
    CHECK(frame[8u * FRAME_WIDTH + 8u] == coordinated
          && frame[24u * FRAME_WIDTH + 8u] == coordinated
          && frame[40u * FRAME_WIDTH + 8u] == test_rgb565(0xf6f6ef));

    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* Pale tints keep their hue on the 16-bit display, whether they come from a
   plain background, a one-color gradient or a translucent fill. */
static int test_rgb565_tint_hue(Budget *budget)
{
    enum { SIDE = 8, ROWS = 7 };
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;background:#fff}"
        "div{height:8px}</style>"
        "<div style='background:#f8f9fb'></div>"
        "<div style='background:linear-gradient(#f7f7f7,#f7f7f7)'></div>"
        "<div style='background:#f5f5f7'></div>"
        "<div style='background:rgba(0,0,0,.05)'></div>"
        "<div style='background:linear-gradient(#0000,#0000)'></div>"
        "<div style='background:#e8f0fe'></div>"
        "<div style='background:#ececef'></div>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t frame[SIDE * SIDE * ROWS];
    CHECK(document_parse(&document, budget, page, strlen(page), 14)
          && stylesheet_build(&sheet, budget, &document, SIDE)
          && layout_build(&layout, budget, &document, &sheet, NULL, NULL,
                          SIDE)
          && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, SIDE * SIDE * ROWS)
          && tile_cache_render_frame(&cache, 0, SIDE, SIDE * ROWS, NULL));
    for (unsigned row = 0; row < ROWS; row++) {
        uint16_t pixel = frame[(row * SIDE + 4u) * SIDE + 4u];
        int red = tilefinch_rgb5_to_u8(tilefinch_rgb565_red_code(pixel));
        int green = tilefinch_rgb6_to_u8(tilefinch_rgb565_green_code(pixel));
        int blue = tilefinch_rgb5_to_u8(tilefinch_rgb565_blue_code(pixel));
        if (row == 4) CHECK(pixel == 0xffffu);
        else if (row == 5)
            CHECK(red < green && green < blue && blue == 255);
        else CHECK(abs(red - green) <= 2 && abs(green - blue) <= 2
                   && pixel != 0xffffu);
    }
    tile_cache_destroy(&cache);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* A fixed bar with only a backdrop filter paints no color of its own: the
   translucent bar inside it lies over the page, not over black. */
typedef struct {
    uint8_t x, y;
    uint32_t color;
} FrameColor;

enum { FRAME_COLOR_WIDTH = 80, FRAME_COLOR_HEIGHT = 160 };

/* Draws `page` without pictures or fonts and compares pixels of its first
   frame. */
static int check_frame_colors(Budget *budget, const char *page,
                              const FrameColor *expected, size_t count)
{
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    static uint16_t frame[FRAME_COLOR_WIDTH * FRAME_COLOR_HEIGHT];
    CHECK(document_parse(&document, budget, page, strlen(page), 14)
          && stylesheet_build(&sheet, budget, &document, FRAME_COLOR_WIDTH)
          && layout_build(&layout, budget, &document, &sheet, NULL, NULL,
                          FRAME_COLOR_WIDTH)
          && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, FRAME_COLOR_WIDTH * FRAME_COLOR_HEIGHT)
          && tile_cache_render_frame(&cache, 0, FRAME_COLOR_WIDTH,
                                     FRAME_COLOR_HEIGHT, NULL));
    for (size_t i = 0; i < count; i++) {
        uint32_t color = expected[i].color;
        uint16_t pixel = frame[expected[i].y * FRAME_COLOR_WIDTH + expected[i].x];
        if (pixel != tilefinch_rgb565_pack_u8(color >> 16, color >> 8 & 255u,
                                              color & 255u))
            fprintf(stderr, "frame pixel %u,%u: %04x\n", expected[i].x,
                    expected[i].y, pixel);
        CHECK(pixel == tilefinch_rgb565_pack_u8(
                  color >> 16, color >> 8 & 255u, color & 255u));
    }
    tile_cache_destroy(&cache);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* Turned and mirrored paint, and clips whose rows have several stretches or
   whose insets are wide. */
static int test_turned_and_clipped_paint(Budget *budget)
{
    static const char *const head = "<!doctype html><style>html,body{margin:0;"
        "background:#fff}div{position:absolute;box-sizing:border-box}";
    static const struct {
        const char *name, *page;
        FrameColor points[8];
        unsigned count;
    } cases[] = {
        {"quarter turn and angle",
         "</style><div style='left:10px;top:20px;width:60px;height:10px;"
         "background:red;rotate:90deg;transform:rotate(30deg)'></div>",
         {{30, 42, 0xff0000}, {50, 8, 0xff0000}, {57, 35, 0xffffff}}, 3},
        {"shadow offsets and mirrored angle",
         "div{width:20px;height:10px;background:#0f0;box-shadow:10px 4px red}"
         ".p{box-shadow:none;background:none}</style>"
         "<div style='left:20px;top:60px;transform:scaleX(-1)'></div>"
         "<div style='left:50px;top:90px;transform:rotate(90deg)'></div>"
         "<div class=p style='top:120px;width:80px;height:40px;"
         "transform:scaleX(-1)'><div style='box-shadow:none;left:10px;"
         "top:15px;width:30px;height:6px;transform:rotate(30deg)'></div></div>",
         {{12, 68, 0xff0000}, {48, 68, 0xffffff}, {52, 112, 0xff0000},
          {68, 112, 0xffffff}, {45, 144, 0x00ff00}, {45, 132, 0xffffff}}, 6},
        {"concave clips",
         ".k{width:80px;height:80px;clip-path:polygon(0 0,40% 0,40% 60%,"
         "60% 60%,60% 0,100% 0,100% 100%,0 100%)}</style>"
         "<div class=k><div style='left:10px;top:30px;width:60px;height:20px;"
         "background:#00f;transform:rotate(20deg)'></div></div>"
         "<div class=k style='top:80px'><div style='width:80px;height:80px;"
         "background:#00f;clip-path:polygon(0 0,20% 0,20% 90%,45% 90%,45% 0,"
         "100% 0,100% 100%,0 100%)'></div></div>",
         {{40, 38, 0xffffff}, {21, 33, 0x0000ff}, {59, 47, 0x0000ff},
          {40, 156, 0x0000ff}, {25, 140, 0xffffff}, {55, 140, 0x0000ff},
          {8, 100, 0x0000ff}, {40, 110, 0xffffff}}, 8},
        {"wide uneven inset",
         "</style><div style='left:-300px;width:900px;height:30px;"
         "background:#00f;clip-path:inset(5px 570px 0 310px)'></div>",
         {{5, 15, 0xffffff}, {12, 15, 0x0000ff}, {28, 15, 0x0000ff},
          {33, 15, 0xffffff}, {20, 2, 0xffffff}}, 5},
        {"meter over the whole range of a number",
         "</style><meter min='-1e308' max='1e308' value=0 style='appearance:"
         "none;position:absolute;top:0;left:0;width:40px;height:20px'>"
         "</meter>", {{15, 10, 0x008000}, {25, 10, 0x808080}}, 2},
        {"turned ring side and corner",
         "div{left:20px;width:40px;height:40px}</style>"
         "<div style='top:40px;border:6px solid #0f0;border-top-color:red;"
         "border-radius:50%;transform:rotate(100deg)'></div>"
         "<div style='top:100px;background:red;border-radius:20px 0 0 0;"
         "rotate:90deg'></div>",
         {{57, 60, 0xff0000}, {40, 43, 0x00ff00}, {22, 102, 0xff0000},
          {58, 102, 0xffffff}}, 4},
    };
    size_t failures = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char page[1024];
        int length = snprintf(page, sizeof(page), "%s%s", head,
                              cases[i].page);
        CHECK(length > 0 && (size_t) length < sizeof(page));
        if (check_frame_colors(budget, page, cases[i].points,
                               cases[i].count) == 0) continue;
        fprintf(stderr, "paint: %s\n", cases[i].name);
        failures++;
        break;
    }
    CHECK(failures == 0);
    return 0;
}

/* Sizes, positions and pixel stops of gradients, and the boxes they repeat
   in. Each strip is 20px high and 80px wide. */
static int test_gradient_geometry(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;background:#fff}"
        "div{height:20px}"
        ".a{background:radial-gradient(circle 10px at 20px 50%,#f00 100%,"
        "#00f 0)}"
        ".b{background:radial-gradient(circle,#f00 3px,#0000 3px) 0 0/"
        "20px 20px}"
        ".c{background:linear-gradient(90deg,#f00 10px,#00f 10px "
        "calc(100% - 10px),#0f0 0)}"
        ".d{background:repeating-linear-gradient(90deg,#f00 0 10px,"
        "#00f 10px 20px)}"
        ".e{background:radial-gradient(closest-side at right 10px center,"
        "#f00 90%,#00f 0)}"
        ".f{background:linear-gradient(#f00 4px,#0000 4px) 0 0/100% 10px}"
        ".g{background:radial-gradient(50% 50% at 0 0,#f00 99%,#00f 0) "
        "0 0/200% 100%}"
        ".h{background:#0f0;background:radial-gradient(circle 1px 2px,#f00,"
        "#00f)}"
        "</style><div class=a></div><div class=b></div><div class=c></div>"
        "<div class=d></div><div class=e></div><div class=f></div>"
        "<div class=g></div><div class=h></div>";
    static const FrameColor expected[] = {
        {20, 10, 0xff0000}, {28, 10, 0xff0000}, {32, 10, 0x0000ff},
        {20, 2, 0xff0000}, {28, 1, 0x0000ff},
        {10, 30, 0xff0000}, {30, 30, 0xff0000}, {70, 30, 0xff0000},
        {20, 30, 0xffffff}, {10, 22, 0xffffff},
        {5, 50, 0xff0000}, {15, 50, 0x0000ff}, {65, 50, 0x0000ff},
        {75, 50, 0x00ff00},
        {5, 70, 0xff0000}, {15, 70, 0x0000ff}, {45, 70, 0xff0000},
        {75, 70, 0x0000ff},
        {70, 90, 0xff0000}, {78, 90, 0xff0000}, {55, 90, 0x0000ff},
        {40, 102, 0xff0000}, {40, 107, 0xffffff}, {40, 112, 0xff0000},
        {40, 117, 0xffffff},
        {40, 121, 0xff0000}, {76, 121, 0xff0000}, {5, 132, 0x0000ff},
        {40, 150, 0x00ff00}
    };
    CHECK(check_frame_colors(budget, page, expected,
              sizeof(expected) / sizeof(expected[0])) == 0);
    return 0;
}

/* A one pixel line repeats at every period of a tall box, whole and in its
   own color; a drop-shadow() falls from an opaque box and from no other; and a
   background over a backdrop that is not blurred hides more of it, unless it
   is faint. */
static int test_effect_stand_ins(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;background:#fff}"
        "div{position:absolute;left:30px;width:20px;height:20px}"
        "#lines{left:0;top:0;height:160px;background:"
        "repeating-linear-gradient(0deg,#f00 0 1px,#fff 1px 20px)}"
        "#box{top:10px;background:#0f0;filter:drop-shadow(5px 5px 0 #00f)}"
        "#bare{top:50px;filter:drop-shadow(5px 5px 0 #00f)}"
        "#under{top:90px;height:60px;background:#000}"
        "#most{top:90px;background:rgba(255,255,255,.8);"
        "backdrop-filter:blur(8px)}"
        "#plain{top:110px;background:rgba(255,255,255,.8)}"
        "#faint{top:130px;background:rgba(255,255,255,.2);"
        "backdrop-filter:blur(8px)}"
        "</style><div id=lines></div><div id=box></div><div id=bare></div>"
        "<div id=under></div><div id=most></div><div id=plain></div>"
        "<div id=faint></div>";
    static const FrameColor expected[] = {
        {10, 159, 0xff0000}, {10, 158, 0xffffff}, {10, 139, 0xff0000},
        {10, 138, 0xffffff}, {10, 140, 0xffffff}, {10, 79, 0xff0000},
        {10, 78, 0xffffff}, {10, 80, 0xffffff}, {10, 19, 0xff0000},
        {10, 18, 0xffffff}, {10, 20, 0xffffff},
        {40, 20, 0x00ff00}, {40, 32, 0x0000ff}, {52, 20, 0x0000ff},
        {31, 32, 0xffffff}, {40, 60, 0xffffff}, {40, 72, 0xffffff},
        {40, 100, 0xf0f4f0}, {40, 120, 0xcccccc}, {40, 140, 0x333333}
    };
    CHECK(check_frame_colors(budget, page, expected,
              sizeof(expected) / sizeof(expected[0])) == 0);
    return 0;
}

/* Every separable blend mode mixes a box with what it covers, and the box is
   a stacking context. A page keeps three modes. */
static int test_mix_blend_modes(Budget *budget)
{
    static const struct {
        const char *modes[3];
        uint32_t colors[3];
    } pages[] = {
        {{"difference", "screen", "overlay"}, {0xff00ff, 0xff00ff, 0xff0000}},
        {{"lighten", "darken", "exclusion"}, {0xff00ff, 0x000000, 0xff00ff}},
        {{"color-dodge", "color-burn", "multiply"},
         {0xff0000, 0xff0000, 0x000000}},
        {{"hard-light", "soft-light", "normal"},
         {0x0000ff, 0xff0000, 0x0000ff}},
    };
    for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++) {
        char page[640];
        int length = snprintf(page, sizeof(page),
            "<!doctype html><style>html,body{margin:0;background:#fff}"
            "body{background:#f00}div{height:20px}p{margin:0;height:20px;"
            "background:#00f}</style><p style='mix-blend-mode:%s'></p>"
            "<p style='mix-blend-mode:%s'></p><p style='mix-blend-mode:%s'>"
            "</p>", pages[i].modes[0], pages[i].modes[1], pages[i].modes[2]);
        CHECK(length > 0 && (size_t) length < sizeof(page));
        FrameColor expected[3];
        for (unsigned at = 0; at < 3; at++)
            expected[at] = (FrameColor) {
                40, (uint8_t) (at * 20u + 10u), pages[i].colors[at]};
        CHECK(check_frame_colors(budget, page, expected, 3) == 0);
    }
    static const char nested[] =
        "<!doctype html><style>body{margin:0;background:#fff}"
        "div{height:20px}</style><div style='background:#f00'>"
        "<div style='mix-blend-mode:multiply'><div style='position:relative;"
        "z-index:-1;background:#0f0'></div></div></div>";
    static const FrameColor inside[] = {{40, 10, 0x000000}};
    CHECK(check_frame_colors(budget, nested, inside, 1) == 0);
    /* A fourth mode borrows a kept one of its kind, or paints plainly. */
    static const char many[] =
        "<!doctype html><style>html,body{margin:0;background:#fff}"
        "body{background:#f00}p{margin:0;height:20px;background:#00f}</style>"
        "<p style='mix-blend-mode:multiply'></p>"
        "<p style='mix-blend-mode:screen'></p>"
        "<p style='mix-blend-mode:difference'></p>"
        "<p style='mix-blend-mode:darken'></p>"
        "<p style='mix-blend-mode:lighten'></p>"
        "<p style='mix-blend-mode:overlay'></p>";
    static const FrameColor borrowed[] = {
        {40, 10, 0x000000}, {40, 30, 0xff00ff}, {40, 50, 0xff00ff},
        {40, 70, 0x000000}, {40, 90, 0xff00ff}, {40, 110, 0x0000ff}};
    CHECK(check_frame_colors(budget, many, borrowed, 6) == 0);
    return 0;
}

/* Color functions with their relative and calculated forms, system colors,
   prefixed gradients, and values that are not colors. */
static int test_color_functions(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;background:#fff}"
        "div{height:10px}</style>"
        "<div style='background:rgb(from #f00 b g r)'></div>"
        "<div style='background:hwb(120 0% 0%)'></div>"
        "<div style='background:oklch(from #f00 l c h)'></div>"
        "<div style='background:color(srgb 1 0 1)'></div>"
        "<div style='background:lab(0% 0 0)'></div>"
        "<div style='background:rgb(calc(200 + 55) 0 0)'></div>"
        "<div style='background:hsl(from #f00 calc(h + 240) s l)'></div>"
        "<div style='background:CanvasText'></div>"
        "<div style='background:-webkit-linear-gradient(left,#f00 50%,"
        "#00f 0)'></div>"
        "<div style='background:#0f0;background:-webkit-none(1)'></div>"
        "<div style='background:#0f0;background:rgb(from #f00 q g r)'></div>";
    static const FrameColor expected[] = {
        {40, 5, 0x0000ff}, {40, 15, 0x00ff00}, {40, 25, 0xff0000},
        {40, 35, 0xff00ff}, {40, 45, 0x000000}, {40, 55, 0xff0000},
        {40, 65, 0x0000ff}, {40, 75, 0x000000}, {10, 85, 0xff0000},
        {70, 85, 0x0000ff}, {40, 95, 0x00ff00}, {40, 105, 0x00ff00}
    };
    CHECK(check_frame_colors(budget, page, expected,
              sizeof(expected) / sizeof(expected[0])) == 0);
    return 0;
}

/* Dimmed backdrops, border-image ramps, corners in every form, clip-path
   boxes, calculated positions and the looks of underlines. */
static int test_paint_details(Budget *budget)
{
    static const char *const page =
        "<!doctype html><style>html,body{margin:0;background:#fff}"
        "div{position:absolute;box-sizing:border-box;width:40px;height:20px}"
        "p{margin:0;position:absolute;left:4px;color:#00f;"
        "font:20px/24px sans-serif;text-decoration:underline #f00 4px}"
        "p.b{text-decoration:underline #0000}"
        "p.c{text-decoration:underline;text-decoration-color:#0f0;"
        "text-decoration-thickness:.2em}</style>"
        "<div style='backdrop-filter:brightness(50%)'></div>"
        "<div style='left:40px;border:6px solid #0f0;border-image:"
        "linear-gradient(90deg,#f00 50%,#00f 50%) 1'></div>"
        "<div style='top:20px;height:40px;background:#00f;"
        "border-radius:50% 0 0 0/50% 0 0'></div>"
        "<div style='left:40px;top:20px;height:40px;background:#00f;"
        "border-end-end-radius:50% 20px'></div>"
        "<div style='top:60px;background:#00f;clip-path:inset(50%);"
        "clip-path:border-box'></div>"
        "<div style='left:40px;top:60px;background:linear-gradient(#f00,#f00)"
        " calc(100% - 6px) 0/10px 10px no-repeat #00f'></div>"
        "<p style='top:80px'>MM</p><p class=b style='top:104px'>MM</p>"
        "<p class=c style='top:128px'>MM</p>";
    static const FrameColor expected[] = {
        {20, 10, 0x7f7f7f},
        {50, 2, 0xff0000}, {70, 2, 0x0000ff}, {42, 10, 0xff0000},
        {77, 10, 0x0000ff}, {60, 10, 0xffffff},
        {2, 22, 0xffffff}, {37, 22, 0x0000ff}, {2, 57, 0x0000ff},
        {77, 57, 0xffffff}, {77, 22, 0x0000ff},
        {2, 62, 0x0000ff},
        {60, 65, 0x0000ff}, {68, 65, 0xff0000}, {76, 65, 0x0000ff},
        {10, 102, 0xff0000}, {10, 126, 0xffffff}, {10, 150, 0x00ff00}
    };
    return check_frame_colors(budget, page, expected,
                              sizeof(expected) / sizeof(expected[0]));
}

/* The background of the root, or else of the body, covers the canvas from
   the root's box, and a fixed box beneath the page does not hide it. */
static int test_canvas_background(Budget *budget)
{
    static const FrameColor body[] = {
        {2, 10, 0xff0000}, {40, 60, 0x0000ff}, {78, 100, 0xff0000},
        {2, 150, 0x0000ff}
    };
    CHECK(check_frame_colors(budget,
        "<!doctype html><style>body{margin:20px;height:40px;"
        "background:linear-gradient(#f00 50%,#00f 0)}</style><body>",
        body, 4) == 0);
    static const FrameColor root[] = {
        {2, 2, 0x00ff00}, {40, 30, 0xff0000}, {40, 100, 0x00ff00}
    };
    CHECK(check_frame_colors(budget,
        "<!doctype html><style>html{background:#0f0}"
        "body{margin:20px;height:40px;background:#f00}</style><body>",
        root, 3) == 0);
    static const FrameColor beneath[] = {
        {5, 5, 0x00ff00}, {5, 50, 0x0000ff}, {5, 155, 0x0000ff}
    };
    CHECK(check_frame_colors(budget,
        "<!doctype html><style>body{margin:0;height:900px}"
        "div{position:fixed;inset:0;z-index:-1;background:#00f}"
        "p{margin:0;height:10px;background:#0f0}</style><div></div><p></p>",
        beneath, 3) == 0);
    /* A box over a sticky bar still lies under what paints after it. */
    static const FrameColor stacked[] = {
        {5, 5, 0xcccccc}, {30, 5, 0x0000ff}, {30, 45, 0x0000ff},
        {70, 45, 0xff0000}, {70, 15, 0x00ff00}, {78, 45, 0xff0000}
    };
    CHECK(check_frame_colors(budget,
        "<!doctype html><style>body{margin:0;height:900px}"
        "header{position:sticky;top:0;height:20px;background:#ccc}"
        "div,p,b{position:absolute;margin:0}"
        "div{z-index:1;left:20px;top:0;width:20px;height:60px;background:#00f}"
        "p{z-index:1;left:60px;top:10px;width:30px;height:60px;"
        "background:#0f0}b{z-index:1;left:60px;top:40px;width:20px;"
        "height:30px;background:#f00}</style>"
        "<header></header><div></div><p></p><b></b>", stacked, 6) == 0);
    static const FrameColor covered[] = {
        {5, 5, 0xcccccc}, {35, 25, 0x0000ff}, {35, 45, 0xff0000}
    };
    CHECK(check_frame_colors(budget,
        "<!doctype html><style>body{margin:0;height:900px}"
        "header{position:sticky;top:0;height:20px;background:#ccc}"
        "section{position:relative;z-index:0;height:40px}"
        "div,p{position:absolute;margin:0}"
        "div{z-index:1;left:20px;top:0;width:30px;height:60px;"
        "background:#00f}p{left:30px;top:40px;width:60px;height:60px;"
        "background:#f00}</style>"
        "<header></header><section><div></div></section><p></p>",
        covered, 3) == 0);
    return 0;
}

/* A later block's background and border lie under a float, its text and a
   positioned block's background do not (CSS 2.1 appendix E). */
static int test_float_over_block(Budget *budget)
{
    static const FrameColor under[] = {
        {5, 5, 0xff0000}, {30, 5, 0x0000ff}, {5, 25, 0xff0000},
        {30, 25, 0x00ff00}
    };
    CHECK(check_frame_colors(budget,
        "<!doctype html><style>body{margin:0}"
        "b{float:left;width:20px;height:40px;background:#f00}"
        "div{height:20px;background:#00f}p{margin:0;height:20px;"
        "background:#0f0}</style><b></b><div></div><section><p></p></section>",
        under, 4) == 0);
    static const FrameColor over[] = {
        {5, 5, 0x0000ff}, {5, 25, 0xff0000}
    };
    CHECK(check_frame_colors(budget,
        "<!doctype html><style>body{margin:0}"
        "b{float:left;width:20px;height:40px;background:#f00}"
        "div{position:relative;height:20px;background:#00f}</style>"
        "<b></b><div></div>", over, 2) == 0);
    return 0;
}

/* clip-path takes drawn shapes, the other boxes and one open axis. */
static int test_clip_path_shapes(Budget *budget)
{
    static const FrameColor drawn[] = {
        /* A frame drawn with two subpaths. */
        {2, 2, 0xff0000}, {15, 15, 0xffffff}, {28, 15, 0xff0000},
        /* Two shapes of a clipPath, moved by its transform. */
        {42, 5, 0xffffff}, {52, 5, 0xff0000}, {63, 5, 0xffffff},
        {69, 3, 0xff0000}, {52, 28, 0xffffff},
        /* A unit triangle, and a reference to nothing. */
        {1, 55, 0xff0000}, {28, 45, 0xffffff}, {42, 42, 0xff0000},
        /* The inner boxes. */
        {2, 95, 0xffffff}, {10, 95, 0xff0000},
        {42, 95, 0xffffff}, {48, 95, 0xffffff}, {54, 95, 0xff0000},
        /* Beside the box the shadow shows, above it not. */
        {5, 135, 0x0000ff}, {20, 135, 0xff0000}, {20, 125, 0xffffff},
        /* What the box itself paints, when what it hides does not move. */
        {52, 135, 0xffffff}, {70, 135, 0xff0000},
        /* The older clip, on a positioned box alone. */
        {2, 114, 0xffffff}, {2, 120, 0xffffff}, {6, 118, 0xff0000},
        {25, 120, 0xffffff}, {6, 128, 0xffffff}
    };
    CHECK(check_frame_colors(budget,
        "<!doctype html><style>body{margin:0;background:#fff}div{position:"
        "absolute;box-sizing:border-box;width:30px;height:30px;top:0;"
        "background:#f00}</style><svg width=0 height=0><clipPath id=a "
        "transform=\"translate(10)\"><rect width=8 height=8 /><circle cx=19 "
        "cy=3 r=3 /></clipPath><clipPath id=b clipPathUnits=objectBoundingBox>"
        "<path d=\"M0 0L1 .5L0 1z\"/></clipPath></svg>"
        "<div style=\"clip-path:path(evenodd,'M0 0h30v30h-30zM10 10h10v10h-10"
        "z')\"></div><div style=\"left:40px;clip-path:url(#a)\"></div>"
        "<div style=\"top:40px;clip-path:url(#b)\"></div>"
        "<div style=\"top:40px;left:40px;clip-path:url(#c)\"></div>"
        "<div style=\"top:80px;border:5px solid #00f;clip-path:padding-box\">"
        "</div><div style=\"top:80px;left:40px;border:5px solid #00f;"
        "padding:5px;clip-path:inset(0) content-box\"></div>"
        "<div style=\"top:130px;left:10px;box-shadow:0 0 0 9px #00f;"
        "clip-path:inset(0 -100vmax)\"></div><div style=\"top:130px;"
        "left:50px;overflow:hidden;clip-path:inset(0 0 0 10px)\"></div>"
        "<div style=\"top:112px;clip:rect(5px,20px,15px,5px)\"></div>",
        drawn, sizeof(drawn) / sizeof(drawn[0])) == 0);
    return 0;
}

/* Transforms besides one scale and quarter turns: what a box paints goes with
   it, a hidden back does not show, and no transform takes a box's room. */
static int test_whole_transforms(Budget *budget)
{
    static const FrameColor drawn[] = {
        /* A bar to a quarter of its length, and one twice as high. */
        {4, 5, 0xff0000}, {15, 5, 0xffffff}, {50, 2, 0xff0000},
        {50, 17, 0xff0000}, {50, 23, 0xffffff},
        /* A mirrored and a quarter turned ramp. */
        {3, 35, 0x0000ff}, {17, 35, 0xff0000}, {50, 32, 0xff0000},
        {50, 48, 0x0000ff},
        /* A leaning rounded box: its corner stays round. */
        {15, 62, 0x00ff00}, {5, 62, 0xffffff}, {5, 77, 0x00ff00},
        {15, 77, 0xffffff},
        /* A card shows one face, turned or not. */
        {45, 65, 0xff0000}, {70, 65, 0x0000ff},
        /* Seen from the side, and by the edge. */
        {10, 93, 0xffffff}, {10, 100, 0xff0000}, {10, 107, 0xffffff},
        {50, 100, 0xffffff},
        /* A share of its width moves a turned box down. */
        {20, 125, 0xffffff}, {5, 145, 0xff0000},
        /* What takes no area leaves its room. */
        {50, 125, 0xffffff}, {50, 145, 0x00ff00}
    };
    CHECK(check_frame_colors(budget,
        "<!doctype html><style>body{margin:0;background:#fff}i,u{position:"
        "absolute;display:block;width:20px;height:20px}i{background:#f00}"
        ".g{background:linear-gradient(90deg,#f00 50%,#00f 50%)}"
        ".c{transform-style:preserve-3d}.c i{backface-visibility:hidden}"
        ".b{background:#00f!important}.b,.t{transform:rotateY(180deg)}"
        "p{margin:0;width:20px;height:20px}</style>"
        "<i style='width:40px;height:10px;transform:scaleX(.25);"
        "transform-origin:0 0'></i><i style='left:40px;height:10px;"
        "transform:scale(1,2);transform-origin:0 0'></i>"
        "<i class=g style='top:30px;transform:scaleX(-1)'></i>"
        "<i class=g style='top:30px;left:40px;transform:rotate(90deg)'></i>"
        "<i style='top:60px;background:#0f0;border-radius:10px;"
        "transform:skewX(-14deg) scaleX(.8)'></i>"
        "<u class=c style='top:60px;left:35px'><i></i><i class=b></i></u>"
        "<u class='c t' style='top:60px;left:60px'><i></i><i class=b></i></u>"
        "<i style='top:90px;transform:rotateX(60deg)'></i>"
        "<i style='top:90px;left:40px;transform:rotateY(90deg)'></i>"
        "<i style='top:120px;transform:rotate(90deg) translateX(100%)'></i>"
        "<u style='top:120px;left:40px'>"
        "<p style='background:#f00;transform:scale(0)'></p>"
        "<p style='background:#0f0'></p></u>",
        drawn, sizeof(drawn) / sizeof(drawn[0])) == 0);
    static const FrameColor clipped[] = {
        {30, 30, 0xff0000}, {30, 18, 0xff0000}, {42, 30, 0xff0000},
        {18, 18, 0xffffff}, {42, 42, 0xffffff}, {30, 46, 0xffffff},
        /* Seen from nearby, and a viewer who comes after the move. */
        {12, 90, 0xff0000}, {8, 90, 0xffffff}, {61, 90, 0xff0000},
        {58, 90, 0xffffff}
    };
    CHECK(check_frame_colors(budget,
        "<!doctype html><style>body{margin:0;background:#fff}i,u{position:"
        "absolute;display:block;width:20px;height:20px}i{background:#f00}"
        "</style><u style='left:20px;top:20px;overflow:hidden;"
        "transform:rotate(45deg)'><i style='left:-20px;top:-20px;width:60px;"
        "height:60px'></i></u><i style='left:20px;top:80px;"
        "transform:perspective(200px) translateZ(100px)'></i>"
        "<i style='left:60px;top:80px;"
        "transform:translateZ(100px) perspective(200px)'></i>",
        clipped, sizeof(clipped) / sizeof(clipped[0])) == 0);
    return 0;
}

/* Lines of two parts and two shades, and sides that meet at a slant without
   one covering the other. */
static int test_border_lines(Budget *budget)
{
    static const FrameColor drawn[] = {
        /* A line, a gap and a line. */
        {20, 1, 0xff0000}, {20, 4, 0xffffff}, {20, 7, 0xff0000},
        {20, 10, 0xffffff}, {1, 15, 0xff0000}, {4, 15, 0xffffff},
        /* Sunk outside and raised inside: the shadow of 0xff0000 is
           0xab0000. */
        {60, 1, 0xa80000}, {60, 5, 0xff0000}, {60, 28, 0xff0000},
        {60, 24, 0xa80000},
        /* A side ends at the slant to its neighbor, seen or not. */
        {20, 41, 0xff0000}, {8, 41, 0xff0000}, {1, 47, 0xffffff},
        {60, 41, 0xff0000}, {42, 49, 0x0000ff}, {48, 41, 0xff0000},
        /* Half red all around, the corners included. */
        {4, 84, 0xff7f7f}, {20, 84, 0xff7f7f}, {4, 95, 0xff7f7f},
        /* Round dots, evenly spaced. */
        {45, 85, 0xff0000}, {40, 80, 0xffffff}, {55, 85, 0xffffff},
        {65, 85, 0xff0000}, {75, 95, 0xffffff}, {75, 85, 0xffffff},
        /* A rule of two shades. */
        {20, 120, 0x9b9b9b}, {20, 121, 0xeeeeee}
    };
    CHECK(check_frame_colors(budget,
        "<!doctype html><style>body{margin:0;background:#fff}b,hr{position:"
        "absolute;display:block;box-sizing:border-box;width:30px;height:30px}"
        "hr{margin:0;box-sizing:content-box;height:0}</style>"
        "<b style='border:9px double red'></b>"
        "<b style='left:40px;border:8px groove red'></b>"
        "<b style='top:40px;border:10px solid transparent;border-top-color:"
        "red'></b><b style='top:40px;left:40px;border:solid;border-width:"
        "10px 0 0 10px;border-color:red blue blue'></b>"
        "<b style='top:80px;border:10px solid rgba(255,0,0,.5)'></b>"
        "<b style='top:80px;left:40px;width:50px;border-top:10px dotted red'>"
        "</b><hr style='top:120px'>",
        drawn, sizeof(drawn) / sizeof(drawn[0])) == 0);
    return 0;
}

/* Gradient masks cover the box with everything in it, a scroller's rows,
   and combine as mask-composite says. */
static int test_gradient_masks(Budget *budget)
{
    static const FrameColor drawn[] = {
        /* A ring around the content box, and the words' room free. */
        {2, 10, 0xff0000}, {15, 1, 0xff0000}, {28, 10, 0xff0000},
        {15, 10, 0xffffff}, {15, 28, 0xff0000},
        /* Children and what they hold back to the page's color. */
        {45, 10, 0x0000ff}, {65, 10, 0xffffff}, {45, 25, 0x00ff00},
        {65, 25, 0xffffff},
        /* The content of a scroller, whose frame does not move. */
        {45, 90, 0x0000ff}, {65, 90, 0xffffff},
        /* Both, then the first without the second. */
        {5, 45, 0xff0000}, {20, 45, 0xffffff}, {5, 65, 0xffffff},
        {45, 45, 0xffffff}, {45, 65, 0xff0000}, {65, 65, 0xffffff},
        /* Tiles. */
        {2, 122, 0xff0000}, {7, 122, 0xffffff}, {12, 132, 0xff0000},
        {7, 137, 0xffffff},
        /* Half through. */
        {20, 90, 0xff7f7f}
    };
    CHECK(check_frame_colors(budget,
        "<!doctype html><style>body{margin:0;background:#fff}div{position:"
        "absolute;box-sizing:border-box;width:30px;height:30px}p{margin:0;"
        "height:20px;width:60px;background:#00f}</style>"
        "<div style='padding:4px;background:red;mask:linear-gradient(#000 0 0)"
        " content-box exclude,linear-gradient(#000 0 0)'></div>"
        "<div style='left:40px;background:#0f0;mask-image:linear-gradient("
        "90deg,#000 50%,transparent 0)'><p></p></div>"
        "<div style='top:80px;left:40px;overflow:auto;mask-image:linear-gradient(90deg,"
        "#000 50%,transparent 0)'><p></p></div>"
        "<div style='top:40px;background:red;mask:linear-gradient(90deg,#000 "
        "50%,transparent 0) intersect,linear-gradient(#000 50%,transparent 0)"
        "'></div>"
        "<div style='top:40px;left:40px;background:red;mask:linear-gradient("
        "90deg,#000 50%,transparent 0) subtract,linear-gradient(#000 50%,"
        "transparent 0)'></div>"
        "<div style='top:120px;background:red;mask:linear-gradient("
        "90deg,#000 50%,transparent 0) 0 0/10px 10px'></div>"
        "<div style='top:80px;background:red;mask-image:linear-gradient("
        "rgba(0,0,0,.5),rgba(0,0,0,.5))'></div>",
        drawn, sizeof(drawn) / sizeof(drawn[0])) == 0);
    return 0;
}

/* However many gradients, layers, stops and shadows a page has, all show,
   and a list shorter than the images repeats. */
static int test_paint_lists(Budget *budget)
{
    char page[12288];
    size_t used = (size_t) snprintf(page, sizeof(page),
        "<!doctype html><style>body{margin:0;background:#fff;color:#f00}"
        "i{position:absolute;width:8px;height:8px}"
        "div{position:absolute;top:80px;width:20px;height:20px}"
        "#a{background-image:linear-gradient(#00f,#00f),"
        "linear-gradient(#f00,#f00);background-size:10px 10px;"
        "background-repeat:no-repeat;background-position:0 0,100%% 100%%}"
        "#b{left:20px;background:linear-gradient(#f00,#f00) 0 0/5px 5px,"
        "linear-gradient(#0f0,#0f0) 5px 0/5px 5px,"
        "linear-gradient(#00f,#00f) 10px 0/5px 5px,"
        "linear-gradient(#ff0,#ff0) 15px 0/5px 5px;"
        "background-repeat:no-repeat}"
        "#c{left:40px;background:conic-gradient(currentcolor 25%%,#0f0 0 50%%,"
        "#00f 0 75%%,#ff0 0)}"
        "#d{left:60px;background:linear-gradient(90deg");
    static const char *const stripe[2] = {"#f00", "#00f"};
    for (unsigned at = 0; at < 10u; at++)
        used += (size_t) snprintf(page + used, sizeof(page) - used,
                                  ",%s %u%% %u%%", stripe[at & 1u],
                                  at * 10u, at * 10u + 10u);
    used += (size_t) snprintf(page + used, sizeof(page) - used,
        ")}#e{top:110px;left:20px;width:10px;height:10px;background:#fff;"
        "box-shadow:0 0 0 2px #f00,0 0 0 4px #0f0,0 0 0 6px #00f,"
        "0 0 0 8px #ff0,0 0 0 10px #0ff,60px 0 #f0f}"
        "#f{top:140px;background:linear-gradient(#f00,#f00) space 0 0/8px 8px}"
        "#g{top:140px;left:20px;"
        "background:linear-gradient(#f00 5px,#00f 0) round 0 0/9px 9px}"
        "</style><div id=a></div><div id=b></div><div id=c></div>"
        "<div id=d></div><div id=e></div><div id=f></div><div id=g></div>");
    for (unsigned at = 0; at < 80u; at++)
        used += (size_t) snprintf(page + used, sizeof(page) - used,
            "<i style='left:%upx;top:%upx;"
            "background:linear-gradient(#00f 4px,#f000%02x 0)'></i>",
            at % 10u * 8u, at / 10u * 8u, at * 3u);
    CHECK(used < sizeof(page));
    static const FrameColor expected[] = {
        {2, 2, 0x0000ff}, {74, 57, 0x0000ff}, {2, 42, 0x0000ff},
        {2, 82, 0x0000ff}, {17, 97, 0xff0000}, {17, 82, 0xffffff},
        {22, 82, 0xff0000}, {27, 82, 0x00ff00}, {32, 82, 0x0000ff},
        {37, 82, 0xffff00}, {22, 87, 0xffffff},
        {55, 85, 0xff0000}, {55, 95, 0x00ff00}, {45, 95, 0x0000ff},
        {45, 85, 0xffff00},
        {60, 90, 0xff0000}, {63, 90, 0x0000ff}, {77, 90, 0xff0000},
        {79, 90, 0x0000ff},
        {19, 115, 0xff0000}, {17, 115, 0x00ff00}, {15, 115, 0x0000ff},
        {13, 115, 0xffff00}, {11, 115, 0x00ffff}, {9, 115, 0xffffff},
        {2, 142, 0xff0000}, {9, 142, 0xffffff}, {13, 142, 0xff0000},
        {22, 142, 0xff0000}, {22, 148, 0x0000ff}, {22, 152, 0xff0000},
        {22, 158, 0x0000ff}
    };
    return check_frame_colors(budget, page, expected,
                              sizeof(expected) / sizeof(expected[0]));
}

/* Clear text over a background clipped to it takes the background's colors;
   without one it keeps its own. */
static int test_background_clip_text(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0;background:#fff;color:#0f0}"
        "div,p{margin:0;height:20px;font:16px/20px monospace;"
        "white-space:pre;width:80px}"
        ".g{background:linear-gradient(90deg,#f00 50%,#00f 0);"
        "-webkit-background-clip:text;color:transparent}</style>"
        "<div class=g>mmmmmmmmmmmm</div><div style='background:#00f;"
        "background-clip:text;-webkit-text-fill-color:transparent'>mmm</div>"
        "<div style='-webkit-text-fill-color:transparent'>mmm</div>"
        "<p><span class=g>mmm</span></p>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    static uint16_t frame[80 * 80];
    CHECK(document_parse(&document, budget, page, strlen(page), 14)
          && stylesheet_build(&sheet, budget, &document, 80)
          && layout_build(&layout, budget, &document, &sheet, NULL, NULL, 80)
          && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, 80 * 80)
          && tile_cache_render_frame(&cache, 0, 80, 80, NULL));
    static const uint32_t solid[4] = {0, 0x0000ff, 0x00ff00, 0};
    unsigned rows = 0;
    for (size_t i = 0; i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        CHECK(command->type != DRAW_FILL_RECT || command->width < 80
              || command->height != 20);
        if (command->type != DRAW_TEXT) continue;
        unsigned row = (unsigned) command->y / 20u;
        CHECK(row < 4u);
        rows |= 1u << row;
        CHECK(command->opacity_scale == 256u);
        CHECK(draw_command_color_gradient(command, NULL)
              == (solid[row] == 0));
        if (solid[row] != 0) CHECK(command->color == solid[row]);
    }
    CHECK(rows == 15u);
    bool red = false, blue = false;
    for (size_t i = 0; i < 80u * 20u; i++) {
        unsigned x = (unsigned) (i % 80u), pixel = frame[i];
        CHECK(x >= 37u || pixel >> 11 == 31u);
        CHECK(x <= 43u || (pixel & 31u) == 31u);
        red |= x < 37u && pixel != 0xffffu;
        blue |= x > 43u && pixel != 0xffffu;
    }
    CHECK(red && blue);
    tile_cache_destroy(&cache);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* The gradient behind a text keeps its size, its place and its repeats. */
static int test_tiled_gradient_text(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0;background:#fff}"
        "div{height:20px;font:16px/20px monospace;width:80px;color:transparent;"
        "background:linear-gradient(90deg,#f00 50%,#00f 0) 0 0/40px 100%;"
        "background-clip:text}#b{background-size:160px 100%;"
        "background-position:100% 0}</style><div>mmmmmmmmmmmm</div>"
        "<div id=b>mmmmmmmmmmmm</div>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    static uint16_t frame[80 * 40];
    CHECK(document_parse(&document, budget, page, strlen(page), 14)
          && stylesheet_build(&sheet, budget, &document, 80)
          && layout_build(&layout, budget, &document, &sheet, NULL, NULL, 80)
          && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, 80 * 40)
          && tile_cache_render_frame(&cache, 0, 80, 40, NULL));
    unsigned inked = 0;
    for (size_t i = 0; i < 80u * 40u; i++) {
        unsigned x = (unsigned) (i % 80u), row = (unsigned) (i / 1600u);
        unsigned tile = x % 20u;
        /* A strip of glyph ink may hold the color of its middle. */
        if (row == 0 && (tile < 4u || tile > 15u)) continue;
        bool red = row == 0 && x % 40u < 20u;
        CHECK(red ? frame[i] >> 11 == 31u : (frame[i] & 31u) == 31u);
        if (frame[i] != 0xffffu) inked |= 1u << (row * 4u + x / 20u);
    }
    CHECK(inked == 255u);
    tile_cache_destroy(&cache);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* Boxes turn by any angle, and with their text. */
static int test_rotated_boxes(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;background:#fff}"
        "div{position:absolute;left:20px;width:20px;height:20px}"
        "#a{top:10px;background:#f00;border-radius:2px;"
        "transform:rotate(45deg)}"
        "#b{top:50px;box-sizing:border-box;border:solid #00f;"
        "border-width:0 4px 4px 0;transform:rotate(45deg)}"
        "#c{top:90px;background:#0f0;rotate:45deg}"
        "#d{top:130px;left:40px;width:10px;height:10px;background:#f00;"
        "border-radius:50%;transform:rotate(45deg);transform-origin:0 0}"
        "#e{top:130px;left:0;background:#0f0;transform:rotate(45deg)}"
        "</style><div id=a></div><div id=b></div><div id=c></div>"
        "<div id=d></div><div id=e>x</div>";
    static const FrameColor expected[] = {
        {30, 20, 0xff0000}, {30, 8, 0xff0000}, {22, 12, 0xffffff},
        {30, 72, 0x0000ff}, {19, 60, 0x0000ff}, {40, 60, 0x0000ff},
        {30, 60, 0xffffff}, {30, 50, 0xffffff}, {38, 68, 0xffffff},
        {30, 88, 0x00ff00}, {22, 92, 0xffffff},
        {40, 137, 0xff0000}, {37, 137, 0xff0000}, {47, 133, 0xffffff},
        {1, 131, 0xffffff}, {10, 150, 0x00ff00}
    };
    CHECK(check_frame_colors(budget, page, expected,
              sizeof(expected) / sizeof(expected[0])) == 0);
    return 0;
}

/* Border sides of their own colors or widths follow rounded corners and meet
   there, turned and mirrored with their box. */
static int test_rounded_border_sides(Budget *budget)
{
#define ROUNDED_SIDES_STYLE \
        "<!doctype html><style>html,body{margin:0;background:#fff}" \
        "div{position:absolute;left:20px;width:40px;height:40px;" \
        "box-sizing:border-box}"
    static const char page[] = ROUNDED_SIDES_STYLE
        "#a{top:10px;border:4px solid #f00;border-top-color:#00f;"
        "border-radius:50%}"
        "#b{top:60px;border-left:6px solid #f00;border-radius:12px}"
        "#c{top:110px;border:4px solid #f00;border-right-color:#00f;"
        "border-radius:12px;transform:rotate(90deg)}"
        "</style><div id=a></div><div id=b></div><div id=c></div>";
    static const char more[] = ROUNDED_SIDES_STYLE
        "#d{top:10px;border:4px solid #f00;border-right-color:#00f;"
        "border-radius:12px;transform:scaleX(-1)}"
        "#e{top:60px;border:4px solid #f00;border-bottom:0;"
        "border-radius:12px 12px 0 0}"
        "</style><div id=d></div><div id=e></div>";
    static const FrameColor expected[] = {
        {40, 11, 0x0000ff}, {21, 30, 0xff0000}, {58, 30, 0xff0000},
        {40, 48, 0xff0000}, {22, 12, 0xffffff}, {57, 47, 0xffffff},
        {40, 30, 0xffffff},
        {22, 80, 0xff0000}, {21, 61, 0xffffff}, {21, 98, 0xffffff},
        {30, 80, 0xffffff}, {58, 80, 0xffffff},
        {40, 148, 0x0000ff}, {40, 111, 0xff0000}, {58, 130, 0xff0000},
        {21, 111, 0xffffff}
    };
    static const FrameColor rest[] = {
        {21, 30, 0x0000ff}, {58, 30, 0xff0000}, {40, 11, 0xff0000},
        {21, 61, 0xffffff}, {40, 61, 0xff0000}, {21, 98, 0xff0000},
        {40, 98, 0xffffff}
    };
    CHECK(check_frame_colors(budget, page, expected,
              sizeof(expected) / sizeof(expected[0])) == 0);
    CHECK(check_frame_colors(budget, more, rest,
              sizeof(rest) / sizeof(rest[0])) == 0);
#undef ROUNDED_SIDES_STYLE
    return 0;
}

/* Dashed and dotted sides leave gaps, on blocks and inline boxes. */
static int test_broken_border_sides(Budget *budget)
{
    static const char page[] =
        "<style>body{margin:0;background:#fff}div{height:20px}"
        "#a{border-top:4px dashed #f00}#b{border-left:4px dotted #00f}"
        "#c{border:2px dashed #f00}span{border-top:4px dotted #0f0}"
        "</style><div id=a></div><div id=b></div><div id=c></div>"
        "<span>mmmm</span>";
    static const FrameColor expected[] = {
        {2, 2, 0xff0000}, {7, 2, 0xff0000}, {9, 2, 0xffffff},
        {13, 2, 0xff0000}, {21, 2, 0xffffff},
        {2, 26, 0x0000ff}, {2, 30, 0xffffff}, {2, 34, 0x0000ff},
        {1, 45, 0xff0000}, {7, 45, 0xffffff}, {11, 45, 0xff0000}
    };
    CHECK(check_frame_colors(budget, page, expected,
              sizeof(expected) / sizeof(expected[0])) == 0);
    return 0;
}

/* `border-color: inherit` takes the parent's four colors, until a later
   declaration of the rule replaces it. */
static int test_inherited_border_colors(Budget *budget)
{
    static const char page[] =
        "<style>body{margin:0;background:#fff}"
        "div{border:4px solid;height:20px;width:60px}"
        "#p{border-color:#f00 #0f0 #00f #ff0;height:80px}"
        "#a{border-color:inherit}#b{border-color:inherit;border-color:#f0f}"
        "</style><div id=p><div id=a></div><div id=b></div></div>";
    static const FrameColor expected[] = {
        {20, 6, 0xff0000}, {20, 30, 0x0000ff}, {6, 18, 0xffff00},
        {70, 18, 0x00ff00}, {62, 18, 0xffffff}, {20, 34, 0xff00ff},
        {6, 45, 0xff00ff}
    };
    CHECK(check_frame_colors(budget, page, expected,
              sizeof(expected) / sizeof(expected[0])) == 0);
    return 0;
}

/* A page may need more paint records than one byte counts: the ones past 255
   keep their own shadow and gradient. */
static int test_many_paint_records(Budget *budget)
{
    enum { RULES = 300, SIDE = 80 };
    static char page[RULES * 64 + 512];
    size_t used = (size_t) snprintf(page, sizeof(page), "<!doctype html><style>"
        "html,body{margin:0;background:#fff}div{height:20px}");
    for (unsigned i = 0; i < RULES; i++)
        used += (size_t) snprintf(page + used, sizeof(page) - used,
            ".g%u{background:linear-gradient(#%06x,#fff)}", i,
            0x200000u + i * 4099u);
    used += (size_t) snprintf(page + used, sizeof(page) - used,
        ".s{text-shadow:1px 1px 1px #0008}"
        ".t{background:linear-gradient(#f00,#f00)}"
        ".v{filter:invert(1);background:#ff0}</style>"
        "<div class=s></div><div class=t></div><div class=v></div>");
    CHECK(used < sizeof(page));
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    static uint16_t frame[SIDE * SIDE];
    CHECK(document_parse(&document, budget, page, used, 512)
          && stylesheet_build(&sheet, budget, &document, SIDE)
          && layout_build(&layout, budget, &document, &sheet, NULL, NULL,
                          SIDE)
          && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, SIDE * SIDE)
          && tile_cache_render_frame(&cache, 0, SIDE, SIDE, NULL));
    CHECK(sheet.paint_storage->count > RULES
          && frame[10 * SIDE + 40] == tilefinch_rgb565_pack_u8(255, 255, 255)
          && frame[30 * SIDE + 40] == tilefinch_rgb565_pack_u8(255, 0, 0)
          && frame[50 * SIDE + 40] == tilefinch_rgb565_pack_u8(0, 0, 255));
    tile_cache_destroy(&cache);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* `filter` applies every function of its list, in order and by its amount,
   an inner element's before an outer one's; values that change nothing need
   no entry of the page's table. */
static int test_filter_lists_apply_amounts(Budget *budget)
{
    enum { SIDE = 80 };
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;background:#fff}"
        "p{margin:0;height:8px;background:#0066cc}</style>"
        "<p style='filter:invert(0) brightness(100%)'></p>"
        "<p style='filter:invert(1)'></p>"
        "<p style='filter:brightness(0) invert(100%)'></p>"
        "<p style='filter:brightness(0)'></p>"
        "<div style='filter:invert(1)'><p style='filter:brightness(0)'></p>"
        "</div>"
        "<p style='filter:opacity(50%)'></p>"
        "<p style='filter:hue-rotate(360deg)'></p>"
        "<p style='filter:invert(1);filter:invert(-1)'></p>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    static uint16_t frame[SIDE * SIDE];
    CHECK(document_parse(&document, budget, page, strlen(page), 14)
          && stylesheet_build(&sheet, budget, &document, SIDE)
          && layout_build(&layout, budget, &document, &sheet, NULL, NULL,
                          SIDE)
          && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, SIDE * SIDE)
          && tile_cache_render_frame(&cache, 0, SIDE, SIDE, NULL));
    CHECK(layout.color_filter_count == 3u);
    static const uint32_t expected[] = {
        0x0066cc, 0xff9933, 0xffffff, 0x000000, 0xffffff, 0x80b2e6,
        0x0066cc, 0xff9933
    };
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        uint16_t pixel = frame[(i * 8u + 4u) * SIDE + 8u];
        int red = (int) tilefinch_rgb5_to_u8(tilefinch_rgb565_red_code(pixel));
        int green = (int) tilefinch_rgb6_to_u8(
            tilefinch_rgb565_green_code(pixel));
        int blue = (int) tilefinch_rgb5_to_u8(
            tilefinch_rgb565_blue_code(pixel));
        CHECK(abs(red - (int) (expected[i] >> 16)) <= 9
              && abs(green - (int) (expected[i] >> 8 & 255u)) <= 9
              && abs(blue - (int) (expected[i] & 255u)) <= 9);
    }
    tile_cache_destroy(&cache);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_backdrop_filter_paints_no_color(Budget *budget)
{
    enum { SIDE = 32 };
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;background:#fff}"
        "nav{position:fixed;top:0;left:0;right:0;height:16px;"
        "backdrop-filter:saturate(180%) blur(20px)}"
        "nav div{height:16px;background:rgba(255,255,255,.8)}"
        "main{height:32px}</style><nav><div></div></nav><main></main>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t frame[SIDE * SIDE];
    CHECK(document_parse(&document, budget, page, strlen(page), 14)
          && stylesheet_build(&sheet, budget, &document, SIDE)
          && layout_build(&layout, budget, &document, &sheet, NULL, NULL,
                          SIDE)
          && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, SIDE * SIDE)
          && tile_cache_render_frame(&cache, 0, SIDE, SIDE, NULL));
    CHECK(frame[8 * SIDE + 8] == 0xffffu && frame[24 * SIDE + 8] == 0xffffu);
    tile_cache_destroy(&cache);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* A box keeps both radii of its corners, in pixels or as shares of its
   sides, through turns, insets and scaling. */
static int test_border_radius_words(void)
{
    static const struct { StyleCornerRadii named; int used[8]; } boxes[] = {
        {{{-500, -500, -500, -500}, {-500, -500, -500, -500}},
         {100, 100, 100, 100, 40, 40, 40, 40}},
        {{{50, 50, 50, 50}, {20, 20, 20, 20}},
         {50, 50, 50, 50, 20, 20, 20, 20}},
        {{{0, 60, 0, 0}, {0, 200, 0, 0}}, {0, 24, 0, 0, 0, 80, 0, 0}},
        {{{-300, -700, -700, -300}, {-300, -300, -700, -700}},
         {60, 140, 140, 60, 24, 24, 56, 56}},
        {{{8, 2, 30, 4}, {8, 2, 30, 4}}, {8, 2, 30, 4, 8, 2, 30, 4}},
        {{{9999, 9999, 9999, 9999}, {9999, 9999, 9999, 9999}},
         {40, 40, 40, 40, 40, 40, 40, 40}}
    };
    for (size_t i = 0; i < sizeof(boxes) / sizeof(boxes[0]); i++) {
        int code = style_border_radius_write(&boxes[i].named, 15u), used[8];
        style_border_radius_resolve_corners(code, 200, 80, used);
        CHECK(memcmp(used, boxes[i].used, sizeof(used)) == 0);
        int turned = style_border_radius_turn(code, 1u, false);
        style_border_radius_resolve_corners(turned, 80, 200, used);
        for (unsigned corner = 0; corner < 4u; corner++)
            CHECK(used[(corner + 1u) & 3u] == boxes[i].used[corner + 4u]
                  && used[((corner + 1u) & 3u) + 4u] == boxes[i].used[corner]);
        CHECK(style_border_radius_turn(turned, 3u, false) == code
              && style_border_radius_turn(style_border_radius_turn(
                     code, 0, true), 0, true) == code);
    }
    /* Two corners named on their own keep both radii when they meet. */
    StyleCornerRadii one = {{30, 0, 0, 0}, {10, 0, 0, 0}};
    StyleCornerRadii two = {{0, 0, 0, 30}, {0, 0, 0, 10}}, both;
    style_border_radius_read(
        style_border_radius_merge(style_border_radius_write(&one, 1u),
                                  style_border_radius_write(&two, 8u)), &both);
    CHECK(both.across[0] == 30 && both.down[0] == 10 && both.across[3] == 30
          && both.down[3] == 10 && both.across[1] == 0);
    CHECK(style_border_radius_maximum(style_border_radius_adjust(
              style_border_radius_write(&one, 15u), -10)) == 0);
    return 0;
}

static int test_per_corner_border_radius(Budget *budget)
{
    CHECK(test_border_radius_words() == 0);
    enum { FRAME_WIDTH = 32, FRAME_HEIGHT = 24 };
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0;background:#000}"
        "#paint{display:block;width:20px;height:20px;background:#fff;"
        "border-radius:10px 0 0 0}"
        "#clip{display:block;width:20px;height:20px;overflow:clip;"
        "border:2px solid;padding:2px;border-radius:0 4px 6px 8px}"
        "#merge{border-radius:2px;border-top-left-radius:8px}"
        "#reset{border-top-left-radius:8px;border-radius:3px}"
        ".cross{border-radius:2px}#cross{border-top-left-radius:9px}"
        "#invalid{border-radius:4px;border-radius:1px 2px 3px 4px 5px}"
        "#percent{display:block;width:30px;height:18px;border-radius:50%;"
        "background:#fff}"
        "</style><body><div id=paint></div><div id=clip></div><i id=merge></i>"
        "<i id=reset></i><i id=cross class=cross></i>"
        "<i id=invalid></i><div id=percent></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    CHECK(document_parse(&document, budget, page, strlen(page), 14)
          && stylesheet_build(&sheet, budget, &document, FRAME_WIDTH));
    lxb_dom_node_t *paint_node = find_id(
        lxb_dom_interface_node(document.html), "paint");
    lxb_dom_node_t *merge_node = find_id(
        lxb_dom_interface_node(document.html), "merge");
    lxb_dom_node_t *clip_node = find_id(
        lxb_dom_interface_node(document.html), "clip");
    lxb_dom_node_t *reset_node = find_id(
        lxb_dom_interface_node(document.html), "reset");
    lxb_dom_node_t *cross_node = find_id(
        lxb_dom_interface_node(document.html), "cross");
    lxb_dom_node_t *invalid_node = find_id(
        lxb_dom_interface_node(document.html), "invalid");
    lxb_dom_node_t *percent_node = find_id(
        lxb_dom_interface_node(document.html), "percent");
    ComputedStyle paint_style = style_for_node(&sheet, paint_node, NULL);
    ComputedStyle merge_style = style_for_node(&sheet, merge_node, NULL);
    ComputedStyle reset_style = style_for_node(&sheet, reset_node, NULL);
    ComputedStyle cross_style = style_for_node(&sheet, cross_node, NULL);
    ComputedStyle invalid_style = style_for_node(&sheet, invalid_node, NULL);
    ComputedStyle percent_style = style_for_node(&sheet, percent_node, NULL);
    int paint_radius = stylesheet_border_radius_code(&sheet, &paint_style);
    int merge_radius = stylesheet_border_radius_code(&sheet, &merge_style);
    int reset_radius = stylesheet_border_radius_code(&sheet, &reset_style);
    int cross_radius = stylesheet_border_radius_code(&sheet, &cross_style);
    int percent_radius = stylesheet_border_radius_code(
        &sheet, &percent_style);
    CHECK(style_border_radius_is_packed(paint_radius)
          && style_border_radius_corner(paint_radius, 0) == 10
          && style_border_radius_corner(paint_radius, 1) == 0
          && style_border_radius_corner(paint_radius, 2) == 0
          && style_border_radius_corner(paint_radius, 3) == 0
          && style_border_radius_corner(merge_radius, 0) == 8
          && style_border_radius_corner(merge_radius, 1) == 2
          && style_border_radius_corner(merge_radius, 2) == 2
          && style_border_radius_corner(merge_radius, 3) == 2
          && reset_radius == 3
          && style_border_radius_corner(cross_radius, 0) == 9
          && style_border_radius_corner(cross_radius, 1) == 2
          && style_border_radius_corner(cross_radius, 2) == 2
          && style_border_radius_corner(cross_radius, 3) == 2
          && stylesheet_border_radius_code(&sheet, &invalid_style) == 4
          && style_border_radius_is_ellipse(percent_radius)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, FRAME_WIDTH));
    const LayoutNodeBox *clip_box = layout_box_for_node(&layout, clip_node);
    int clip_radius = layout_node_box_clip_radius_code(&layout, clip_box);
    int effective_clip =
        layout_node_box_effective_clip_radius_code(&layout, clip_box);
    int outset_probe = style_border_radius_outset(
        style_border_radius_adjust(
            style_border_radius_pack(0, 15, 25, 35), -10),
        15, 120, 120);
    CHECK(layout.node_clip_radius_codes != NULL
          && style_border_radius_corner(clip_radius, 0) == 0
          && style_border_radius_corner(clip_radius, 1) == 4
          && style_border_radius_corner(clip_radius, 2) == 6
          && style_border_radius_corner(clip_radius, 3) == 8
          && style_border_radius_corner(effective_clip, 0) == 0
          && style_border_radius_corner(effective_clip, 1) == 2
          && style_border_radius_corner(effective_clip, 2) == 4
          && style_border_radius_corner(effective_clip, 3) == 6
          && style_border_radius_corner(outset_probe, 0) == 0
          && style_border_radius_corner(outset_probe, 1) == 16
          && style_border_radius_corner(outset_probe, 2) == 30
          && style_border_radius_corner(outset_probe, 3) == 40);
    frame = budget_malloc(
        budget, FRAME_WIDTH * FRAME_HEIGHT * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, FRAME_WIDTH * FRAME_HEIGHT)
          && tile_cache_render_frame(&cache, 0, FRAME_WIDTH, FRAME_HEIGHT,
                                     NULL));
    uint16_t page_background = frame[23u * FRAME_WIDTH + 31u];
    /* Only the authored top-left corner is cut away. The other three square
       corners and the box centre remain filled. */
    CHECK(frame[0] == page_background
          && frame[19] != page_background
          && frame[19u * FRAME_WIDTH] != page_background
          && frame[19u * FRAME_WIDTH + 19u] != page_background
          && frame[10u * FRAME_WIDTH + 10u] != page_background);
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* Tailwind v4 composes its gradient stops and shadow stacks in custom
   properties longer than the former 96-byte value cap: xe.com's header
   (`from-blue-850 bg-linear-to-l to-blue-700`) carries a 160-byte
   --tw-gradient-stops, and a dropped declaration left the strip white.
   Both the gradient and a var()-composed shadow stack must paint. */
static int test_long_custom_property_paint(Budget *budget)
{
    enum { FRAME_WIDTH = 64, FRAME_HEIGHT = 64 };
#define TW_STOPS "var(--tw-gradient-via-stops,var(--tw-gradient-position)," \
    "var(--tw-gradient-from) var(--tw-gradient-from-position)," \
    "var(--tw-gradient-to) var(--tw-gradient-to-position))"
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0;background:#fff}"
        "*,:before,:after{--tw-gradient-position:initial;"
        "--tw-gradient-from:#0000;--tw-gradient-via:#0000;"
        "--tw-gradient-to:#0000;--tw-gradient-stops:initial;"
        "--tw-gradient-via-stops:initial;--tw-gradient-from-position:0%;"
        "--tw-gradient-via-position:50%;--tw-gradient-to-position:100%}"
        ":root{--color-red:#ff0000;--color-blue:#0000ff}"
        ".bg-linear-to-r{--tw-gradient-position:to right in oklab;"
        "background-image:linear-gradient(var(--tw-gradient-stops))}"
        ".from-red{--tw-gradient-from:var(--color-red);"
        "--tw-gradient-stops:" TW_STOPS "}"
        ".to-blue{--tw-gradient-to:var(--color-blue);"
        "--tw-gradient-stops:" TW_STOPS "}"
        "#ramp{position:absolute;left:0;top:0;width:32px;height:16px}"
        ".card-shadow{--card-shadow:0 0 8px 0 var(--shadow-color,#000000),"
        "0 0 4px 0 var(--shadow-color,#000000),"
        "0 0 2px 0 var(--shadow-color,#000000);"
        "box-shadow:var(--card-shadow)}"
        "#card{position:absolute;left:16px;top:32px;width:32px;height:16px;"
        "background:#fff}"
        "</style><body>"
        "<div id=ramp class='from-red bg-linear-to-r to-blue'></div>"
        "<div id=card class=card-shadow></div></body>";
#undef TW_STOPS
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    CHECK(document_parse(&document, budget, page, strlen(page), 13)
          && stylesheet_build(&sheet, budget, &document, FRAME_WIDTH)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, FRAME_WIDTH));
    frame = budget_malloc(
        budget, FRAME_WIDTH * FRAME_HEIGHT * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, FRAME_WIDTH * FRAME_HEIGHT)
          && tile_cache_render_frame(&cache, 0, FRAME_WIDTH, FRAME_HEIGHT,
                                     NULL));
    /* The ramp runs red to blue left to right. */
    unsigned red[3], blue[3];
    int columns[3] = {1, 16, 30};
    for (int i = 0; i < 3; i++) {
        uint16_t pixel = frame[(size_t) 8 * FRAME_WIDTH + columns[i]];
        red[i] = (pixel >> 11) & 0x1fu;
        blue[i] = pixel & 0x1fu;
    }
    bool ramp = red[0] > red[1] && red[1] > red[2] && blue[0] < blue[1]
        && blue[1] < blue[2] && red[0] > 24 && blue[2] > 24;
    /* The shadow stack darkens the ground beside the card and fades
       outward; the card itself stays white. */
#define LUMA(x, y) ((unsigned) ((frame[(size_t) (y) * FRAME_WIDTH + (x)] >> 11) \
                                & 0x1fu))
    unsigned edge = LUMA(15, 40), far = LUMA(10, 40), clear = LUMA(2, 40);
    bool shadow = edge < far && far <= clear && clear == 31u && edge < 24u
        && LUMA(32, 40) == 31u;
#undef LUMA
    if (!ramp || !shadow) {
        fprintf(stderr, "long custom gradient r=%u/%u/%u b=%u/%u/%u "
                "shadow=%u/%u/%u\n", red[0], red[1], red[2], blue[0],
                blue[1], blue[2], edge, far, clear);
    }
    CHECK(ramp);
    CHECK(shadow);
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* xe.com's header exactly as Tailwind v4 ships it: the --tw-* defaults
   come only from @property registrations (the universal reset block sits
   behind an @supports query this engine, like Chromium, answers false),
   the position switches to `to left in oklab` behind a gradient-
   interpolation @supports, and the stops are a 160-byte value. */
static int test_registered_property_gradient_paint(Budget *budget)
{
    enum { FRAME_WIDTH = 64, FRAME_HEIGHT = 16 };
#define TW_STOPS "var(--tw-gradient-via-stops,var(--tw-gradient-position)," \
    "var(--tw-gradient-from) var(--tw-gradient-from-position)," \
    "var(--tw-gradient-to) var(--tw-gradient-to-position))"
    static const char page[] =
        "<!doctype html><style>"
        "@layer properties{@supports (((-webkit-hyphens:none)) and "
        "(not (margin-trim:inline))) or ((-moz-orient:inline) and "
        "(not (color:rgb(from red r g b)))){*,::backdrop,:after,:before{"
        "--tw-gradient-position:initial;--tw-gradient-from:#0000;"
        "--tw-gradient-via:#0000;--tw-gradient-to:#0000;"
        "--tw-gradient-stops:initial;--tw-gradient-via-stops:initial;"
        "--tw-gradient-from-position:0%;--tw-gradient-via-position:50%;"
        "--tw-gradient-to-position:100%}}}"
        "html,body{margin:0;padding:0;background:#fff}"
        ":root{--color-red:#ff0000;--color-blue:#0000ff}"
        ".bg-linear-to-l{--tw-gradient-position:to left}"
        "@supports (background-image:linear-gradient(in lab,red,red)){"
        ".bg-linear-to-l{--tw-gradient-position:to left in oklab}}"
        ".bg-linear-to-l{background-image:linear-gradient("
        "var(--tw-gradient-stops))}"
        ".from-red{--tw-gradient-from:var(--color-red);"
        "--tw-gradient-stops:" TW_STOPS "}"
        ".to-blue{--tw-gradient-to:var(--color-blue);"
        "--tw-gradient-stops:" TW_STOPS "}"
        "#ramp{width:64px;height:16px}"
        "@property --tw-gradient-position{syntax:\"*\";inherits:false}"
        "@property --tw-gradient-from{syntax:\"<color>\";inherits:false;"
        "initial-value:#0000}"
        "@property --tw-gradient-via{syntax:\"<color>\";inherits:false;"
        "initial-value:#0000}"
        "@property --tw-gradient-to{syntax:\"<color>\";inherits:false;"
        "initial-value:#0000}"
        "@property --tw-gradient-stops{syntax:\"*\";inherits:false}"
        "@property --tw-gradient-via-stops{syntax:\"*\";inherits:false}"
        "@property --tw-gradient-from-position{"
        "syntax:\"<length-percentage>\";inherits:false;initial-value:0%}"
        "@property --tw-gradient-via-position{"
        "syntax:\"<length-percentage>\";inherits:false;initial-value:50%}"
        "@property --tw-gradient-to-position{"
        "syntax:\"<length-percentage>\";inherits:false;initial-value:100%}"
        "</style><body><div class=from-red>"
        "<div id=ramp class='bg-linear-to-l to-blue'></div></div></body>";
#undef TW_STOPS
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    CHECK(document_parse(&document, budget, page, strlen(page), 13)
          && stylesheet_build(&sheet, budget, &document, FRAME_WIDTH)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, FRAME_WIDTH));
    frame = budget_malloc(
        budget, FRAME_WIDTH * FRAME_HEIGHT * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, FRAME_WIDTH * FRAME_HEIGHT)
          && tile_cache_render_frame(&cache, 0, FRAME_WIDTH, FRAME_HEIGHT,
                                     NULL));
    /* The ramp's own --tw-gradient-from is the registered transparent
       initial value (the parent's red does not inherit), so it runs from
       transparent at the right edge to blue at the left. */
    uint16_t left = frame[(size_t) 8 * FRAME_WIDTH + 1];
    uint16_t right = frame[(size_t) 8 * FRAME_WIDTH + 62];
    unsigned left_blue = left & 0x1fu, left_red = (left >> 11) & 0x1fu;
    unsigned right_blue = right & 0x1fu, right_red = (right >> 11) & 0x1fu;
    bool ramp = left_blue > 24 && left_red < 8
        && right_red >= 28 && right_blue >= 28;
    if (!ramp) {
        fprintf(stderr, "registered gradient left=%04x right=%04x\n",
                left, right);
    }
    CHECK(ramp);
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_box_shadow_raster(Budget *budget)
{
    enum { FRAME_WIDTH = 64, FRAME_HEIGHT = 64 };
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0;background:#fff}"
        "#card{display:block;width:32px;height:24px;margin:16px;"
        "border-radius:6px;background:#fff;"
        "box-shadow:0 0 8px 0 #000000}"
        "#inset{position:absolute;left:1px;top:48px;width:12px;height:12px;"
        "border-radius:4px;background:#fff;"
        "box-shadow:inset 0 0 0 2px #ff0000}"
        "</style><body><div id=card></div><div id=inset></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    CHECK(document_parse(&document, budget, page, strlen(page), 12)
          && stylesheet_build(&sheet, budget, &document, FRAME_WIDTH)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, FRAME_WIDTH));
    const DrawCommand *shadow = NULL;
    const DrawCommand *inset = NULL;
    for (size_t i = 0; i < layout.count; i++) {
        if (layout.commands[i].type == DRAW_SHADOW_RECT) {
            shadow = &layout.commands[i];
        } else if (layout.commands[i].type == DRAW_STROKE_RECT
                   && layout.commands[i].color == UINT32_C(0xff0000)) {
            inset = &layout.commands[i];
        }
    }
    /* The command box is the border box inflated by the blur on every side,
       so the tile cull sees the full painted extent. */
    CHECK(shadow != NULL && shadow->scale == 8
          && shadow->x == 16 - 8 && shadow->y == 16 - 8
          && shadow->width == 32 + 16 && shadow->height == 24 + 16
          && shadow->radius == 6
          && inset != NULL && inset->x == 1 && inset->y == 48
          && inset->width == 12 && inset->height == 12
          && inset->scale == 2 && inset->radius == 4);

    frame = budget_malloc(
        budget, FRAME_WIDTH * FRAME_HEIGHT * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, FRAME_WIDTH * FRAME_HEIGHT)
          && tile_cache_render_frame(&cache, 0, FRAME_WIDTH, FRAME_HEIGHT,
                                     NULL));
#define LUMA(x, y) ((unsigned) ((frame[(size_t) (y) * FRAME_WIDTH + (x)] >> 11) \
                                & 0x1fu))
    /* Along a horizontal cut through the card's middle the shadow must fade
       monotonically outward: dark at the border-box edge, lighter further
       out, and untouched white beyond the blur. */
    unsigned edge = LUMA(15, 28);
    unsigned mid = LUMA(12, 28);
    unsigned far = LUMA(9, 28);
    unsigned clear = LUMA(2, 28);
    if (!(edge < mid && mid < far && far <= clear && clear == 31u
          && edge < 24u)) {
        fprintf(stderr, "shadow ramp %u/%u/%u/%u\n", edge, mid, far, clear);
    }
    /* The retained inset form paints only its inner two-pixel ring. */
    CHECK(frame[54u * FRAME_WIDTH + 1u] != UINT16_C(0xffff)
          && frame[54u * FRAME_WIDTH + 7u] == UINT16_C(0xffff));
    CHECK(edge < mid && mid < far && far <= clear && clear == 31u
          && edge < 24u);
    /* The card itself paints over its own shadow and stays white. */
    CHECK(LUMA(32, 28) == 31u);
    /* The falloff is symmetric about the box: a zero-offset shadow must
       read the same on both sides.  The mirrored columns land in different
       Bayer cells, and the shadow ramp is dithered, so ordered dithering may
       separate them by one quantisation code -- but no more than one. */
    unsigned left_side = LUMA(12, 28);
    unsigned right_side = LUMA(51, 28);
    CHECK(left_side - right_side + 1u <= 2u);
#undef LUMA
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static bool paint_layout_frame(
    Budget *budget, LayoutDocument *layout, uint16_t *frame,
    int width, int height)
{
    TileCache cache = {0};
    size_t pixels = (size_t) width * (size_t) height;
    memset(frame, 0, pixels * sizeof(*frame));
    bool ok = tile_cache_init(&cache, budget, layout, 4)
        && tile_cache_set_frame(&cache, frame, pixels)
        && tile_cache_render_frame(&cache, 0, width, height, NULL);
    tile_cache_destroy(&cache);
    return ok;
}

/* A picture placed past an edge of its box shows nothing there: its edge
   pixels are not drawn on. */
static int test_cover_object_position_leaves_box(Budget *budget)
{
    enum { FRAME_WIDTH = 4, FRAME_HEIGHT = 2 };
    unsigned char horizontal[8u * 2u * 4u];
    unsigned char vertical[2u * 8u * 4u];
    memset(horizontal, 0xff, sizeof(horizontal));
    memset(vertical, 0xff, sizeof(vertical));
    ImageResource images[2] = {
        {.pixels = horizontal, .width = 8, .height = 2},
        {.pixels = vertical, .width = 2, .height = 8}
    };
    DrawCommand commands[2] = {
        {.image = &images[0], .x = 0, .y = 0, .width = 2, .height = 2,
         .opacity_scale = 256, .type = DRAW_IMAGE,
         .image_fit = LAYOUT_IMAGE_FIT_COVER},
        {.image = &images[1], .x = 2, .y = 0, .width = 2, .height = 2,
         .opacity_scale = 256, .type = DRAW_IMAGE,
         .image_fit = LAYOUT_IMAGE_FIT_COVER}
    };
    draw_command_set_object_position(
        &commands[0], style_object_position_encode(0, 1),
        style_object_position_encode(50, 0));
    draw_command_set_object_position(
        &commands[1], style_object_position_encode(50, 0),
        style_object_position_encode(0, 1));
    LayoutDocument layout = {
        .budget = budget,
        .commands = commands,
        .count = 2,
        .capacity = 2,
        .width = FRAME_WIDTH,
        .scroll_width = FRAME_WIDTH,
        .height = FRAME_HEIGHT,
        .page_background = 0
    };
    CHECK(viewport_context_init(
        &layout.viewport, FRAME_WIDTH, FRAME_HEIGHT,
        FRAME_WIDTH, FRAME_HEIGHT));
    uint16_t frame[FRAME_WIDTH * FRAME_HEIGHT];
    CHECK(paint_layout_frame(
        budget, &layout, frame, FRAME_WIDTH, FRAME_HEIGHT));
    for (size_t i = 0; i < sizeof(frame) / sizeof(frame[0]); i++) {
        /* One pixel off the left edge, and one off the top. */
        bool outside = i % 4u == 0 || i == 2u || i == 3u;
        CHECK(frame[i] == (outside ? 0 : UINT16_C(0xffff)));
    }
    CHECK(budget->current == 0);
    return 0;
}

/* object-fit:none is cut at the box, and a picture that keeps its ratio lies
   in the middle of a box of another shape. */
static int test_picture_stays_in_its_box(Budget *budget)
{
    enum { WIDTH = 8, HEIGHT = 4 };
    unsigned char pixels[8u * 2u * 4u];
    memset(pixels, 0xff, sizeof(pixels));
    ImageResource images[2] = {
        {.pixels = pixels, .width = 8, .height = 2},
        {.pixels = pixels, .width = 2, .height = 1, .keeps_ratio = true}
    };
    DrawCommand commands[2] = {
        {.image = &images[0], .x = 1, .width = 2, .height = 4,
         .opacity_scale = 256, .type = DRAW_IMAGE,
         .image_fit = LAYOUT_IMAGE_FIT_NONE},
        {.image = &images[1], .x = 4, .width = 4, .height = 4,
         .opacity_scale = 256, .type = DRAW_IMAGE,
         .image_fit = LAYOUT_IMAGE_FIT_STRETCH}
    };
    draw_command_set_object_position(
        &commands[0], style_object_position_encode(50, 0),
        style_object_position_encode(50, 0));
    LayoutDocument layout = {
        .budget = budget, .commands = commands, .count = 2, .capacity = 2,
        .width = WIDTH, .scroll_width = WIDTH, .height = HEIGHT
    };
    CHECK(viewport_context_init(&layout.viewport, WIDTH, HEIGHT, WIDTH,
                                HEIGHT));
    uint16_t frame[WIDTH * HEIGHT];
    CHECK(paint_layout_frame(budget, &layout, frame, WIDTH, HEIGHT));
    for (int y = 0; y < HEIGHT; y++)
        for (int x = 0; x < WIDTH; x++) {
            bool shown = (y == 1 || y == 2) && (x == 1 || x == 2 || x >= 4);
            CHECK(frame[y * WIDTH + x] == (shown ? UINT16_C(0xffff) : 0));
        }
    CHECK(budget->current == 0);
    return 0;
}

static int test_rounded_image_radius_fits_tiled_spans(Budget *budget)
{
    enum { W = 256, H = 144 };
    unsigned char pixel[] = {255, 255, 255, 255};
    ImageResource image = {.pixels = pixel, .width = 1, .height = 1};
    DrawCommand command = {.type = DRAW_IMAGE, .image = &image,
        .x = 80, .y = 16, .width = 98, .height = 98,
        .opacity_scale = 256, .image_fit = LAYOUT_IMAGE_FIT_COVER};
    LayoutDocument layout = {.budget = budget, .commands = &command,
        .count = 1, .capacity = 1, .width = W, .scroll_width = W,
        .height = H, .page_background = 0};
    CHECK(viewport_context_init(&layout.viewport, W, H, W, H));
    uint16_t *expected = budget_malloc(budget, W * H * sizeof(*expected));
    uint16_t *actual = budget_malloc(budget, W * H * sizeof(*actual));
    CHECK(expected && actual);
    command.scale = 49;
    CHECK(paint_layout_frame(budget, &layout, expected, W, H));
    command.scale = 32767;
    CHECK(paint_layout_frame(budget, &layout, actual, W, H));
    CHECK(memcmp(actual, expected, W * H * sizeof(*actual)) == 0);
    /* Unequal corners must use the radius on that side of the current
       row, not the largest radius from an unrelated corner. */
    command.scale = style_border_radius_pack(80, 10, 80, 10);
    CHECK(paint_layout_frame(budget, &layout, actual, W, H));
    CHECK(actual[(16 + 5) * W + 80 + 85] != 0
          && actual[(16 + 92) * W + 80 + 12] != 0);
    budget_free(budget, actual);
    budget_free(budget, expected);
    CHECK(budget->current == 0);
    return 0;
}

static int test_visual_clone_preserves_object_position(Budget *budget)
{
    DrawCommand commands[2] = {
        {.type = DRAW_IMAGE, .image_fit = LAYOUT_IMAGE_FIT_COVER},
        {.type = DRAW_IMAGE, .image_fit = LAYOUT_IMAGE_FIT_SPRITE}
    };
    draw_command_set_object_position(
        &commands[0], style_object_position_encode(25, 8),
        style_object_position_encode(75, -8));
    draw_command_set_image_offset(&commands[1], -20, 5);
    LayoutDocument source = {
        .budget = budget,
        .commands = commands,
        .count = 2,
        .capacity = 2,
        .width = 960,
        .scroll_width = 960,
        .height = 544
    };
    CHECK(viewport_context_init(&source.viewport, 960, 544, 480, 272));
    LayoutDocument visual = {0};
    CHECK(layout_clone_visual(&visual, &source));
    uint16_t x = (uint16_t) draw_command_image_offset_x(&visual.commands[0]);
    uint16_t y = (uint16_t) draw_command_image_offset_y(&visual.commands[0]);
    CHECK(style_object_position_percent(x) == 25
          && style_object_position_offset(x) == 4
          && style_object_position_percent(y) == 75
          && style_object_position_offset(y) == -4
          && draw_command_image_offset_x(&visual.commands[1]) == -20
          && draw_command_image_offset_y(&visual.commands[1]) == 5);
    layout_destroy(&visual);
    CHECK(budget->current == 0);
    return 0;
}

static int test_render_ppm_rejects_invalid_extent(void)
{
    uint16_t frame[4] = {0};
    char path[96];
    snprintf(path, sizeof(path), "/tmp/tilefinch-ppm-%ld.ppm",
             (long) getpid());
    unlink(path);
    CHECK(!render_write_frame_ppm(path, frame, 3, 2, 2)
          && access(path, F_OK) != 0
          && !render_write_frame_ppm(path, frame, 4, -1, 2)
          && !render_write_frame_ppm(NULL, frame, 4, 2, 2)
          && render_write_frame_ppm(path, frame, 4, 2, 2)
          && unlink(path) == 0);
    return 0;
}

static int test_first_text_data_deep_walk(Budget *budget)
{
    static const char page[] =
        "<!doctype html><title>deep text</title><body></body>";
    static const lxb_char_t div_tag[] = "div";
    static const lxb_char_t sentinel[] = "deep sentinel";
    enum { DEPTH = 2048 };
    PocDocument document = {0};
    CHECK(document_parse(
        &document, budget, page, sizeof(page) - 1u, 16));
    BudgetAllocationOwner previous =
        document_allocation_owner_enter(&document);
    lxb_dom_node_t *body = document_body_node(&document);
    lxb_dom_node_t *cursor = body;
    for (size_t depth = 0; depth < DEPTH; depth++) {
        lxb_dom_element_t *element = lxb_dom_document_create_element(
            &document.html->dom_document, div_tag, sizeof(div_tag) - 1u,
            NULL);
        CHECK(element != NULL
              && lxb_dom_node_append_child(
                     cursor, lxb_dom_interface_node(element))
                     == LXB_DOM_EXCEPTION_OK);
        cursor = lxb_dom_interface_node(element);
    }
    lxb_dom_text_t *text = lxb_dom_document_create_text_node(
        &document.html->dom_document, sentinel, sizeof(sentinel) - 1u);
    CHECK(text != NULL
          && lxb_dom_node_append_child(cursor, lxb_dom_interface_node(text))
             == LXB_DOM_EXCEPTION_OK);
    document_allocation_owner_leave(&document, previous);
    size_t length = 0;
    const char *found = first_text_data(body, &length);
    CHECK(found != NULL && length == sizeof(sentinel) - 1u
          && memcmp(found, sentinel, length) == 0);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* The option a single-choice select shows, the long way: its last
   selected option in tree order, else its first option. */
static lxb_dom_node_t *select_option_oracle(lxb_dom_node_t *select)
{
    lxb_dom_node_t *first = NULL, *at = select->first_child;
    while (at != NULL) {
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT
            && document_node_is_tag(at, LXB_TAG_OPTION)) {
            if (first == NULL) first = at;
            size_t length = 0;
            const char *state = document_attribute(
                at, "data-tilefinch-option-selected", &length);
            bool selected = state != NULL
                ? length == 4 && memcmp(state, "true", 4) == 0
                : lxb_dom_element_has_attribute(lxb_dom_interface_element(at),
                      (const lxb_char_t *) "selected", 8);
            if (selected) first = at;
        }
        if (at->first_child != NULL) { at = at->first_child; continue; }
        while (at != select && at->next == NULL) at = at->parent;
        if (at == select) break;
        at = at->next;
    }
    return first;
}

/* Each option of a single-choice select asked which option the select
   shows by walking the whole select: a 4,000-entry list took 1.3 s on the
   host. Every option still gets the answer the whole walk gives (last
   selected, else first; optgroups, the internal selection attribute and
   several selected options included), and a list costs a few walks of
   itself, not one per option. */
static int test_select_options_shown_in_linear_work(Budget *budget)
{
    enum { OPTIONS = 2000 };
    static const char *const shapes[] = {
        "none", "middle", "last", "many", "groups", "state", "multiple"
    };
    for (size_t shape = 0; shape < sizeof(shapes) / sizeof(shapes[0]);
         shape++) {
        static char html[OPTIONS * 96 + 512];
        size_t used = (size_t) snprintf(html, sizeof(html),
            "<!doctype html><body><select id=s%s>",
            shape == 6 ? " multiple" : "");
        for (size_t i = 0; i < OPTIONS; i++) {
            const char *mark = "";
            if ((shape == 1 && i == OPTIONS / 2) || (shape == 2 && i == OPTIONS - 1)
                || (shape == 3 && i >= OPTIONS / 3 && i % 3 != 0)
                || (shape == 4 && i == OPTIONS / 2 + 7)
                || (shape == 6 && i % 5 == 0))
                mark = " selected";
            if (shape == 5 && i == 10) mark = " selected";
            if (shape == 5 && i == 900) mark = " data-tilefinch-option-selected=true";
            if (shape == 5 && i == 10) mark = " selected data-tilefinch-option-selected=false";
            if (shape == 4 && i % 100 == 0)
                used += (size_t) snprintf(html + used, sizeof(html) - used,
                    "%s<optgroup label=g%zu>", i == 0 ? "" : "</optgroup>", i);
            used += (size_t) snprintf(html + used, sizeof(html) - used,
                "<option id=o%zu%s>Option %zu</option>", i, mark, i);
        }
        used += (size_t) snprintf(html + used, sizeof(html) - used,
            "%s</select></body>", shape == 4 ? "</optgroup>" : "");
        CHECK(used < sizeof(html));
        PocDocument document = {0};
        Stylesheet stylesheet = {0};
        CHECK(document_parse(&document, budget, html, used, 69)
              && stylesheet_build(&stylesheet, budget, &document, 480));
        lxb_dom_node_t *select = find_id(lxb_dom_interface_node(document.html), "s");
        CHECK(select != NULL);
        lxb_dom_node_t *shown = shape == 6 ? NULL : select_option_oracle(select);
        size_t displayed = 0, mismatches = 0;
        uint64_t visits = stylesheet.select_option_visits;
        for (size_t i = 0; i < OPTIONS; i++) {
            char id[16];
            snprintf(id, sizeof(id), "o%zu", i);
            lxb_dom_node_t *option = find_id(select, id);
            CHECK(option != NULL);
            bool expected = shape == 6 || option == shown;
            bool actual = option_is_displayed_by_default(&stylesheet, option);
            if (actual) displayed++;
            if (actual != expected) mismatches++;
        }
        visits = stylesheet.select_option_visits - visits;
        /* A few walks of the select (each option's text, its element
           and the optgroups), not one per option. */
        bool linear = visits <= 8u * OPTIONS;
        if (mismatches != 0 || displayed != (shape == 6 ? OPTIONS : 1u)
            || !linear)
            fprintf(stderr, "select %s: displayed %zu mismatches %zu "
                    "visits %llu\n", shapes[shape], displayed, mismatches,
                    (unsigned long long) visits);
        CHECK(mismatches == 0 && displayed == (shape == 6 ? OPTIONS : 1u));
        CHECK(linear);
        stylesheet_destroy(&stylesheet);
        document_destroy(&document);
    }
    return 0;
}

static int test_select_option_deep_walk(Budget *budget)
{
    static const char page[] =
        "<!doctype html><body><select id=select></select></body>";
    static const lxb_char_t div_tag[] = "div";
    static const lxb_char_t option_tag[] = "option";
    enum { DEPTH = 2048 };
    size_t baseline = budget->current;
    PocDocument document = {0};
    CHECK(document_parse(
        &document, budget, page, sizeof(page) - 1u, 68));
    lxb_dom_node_t *select = find_id(
        lxb_dom_interface_node(document.html), "select");
    CHECK(select != NULL);
    BudgetAllocationOwner previous =
        document_allocation_owner_enter(&document);
    lxb_dom_node_t *cursor = select;
    for (size_t depth = 0; depth < DEPTH; depth++) {
        lxb_dom_element_t *element = lxb_dom_document_create_element(
            &document.html->dom_document, div_tag, sizeof(div_tag) - 1u,
            NULL);
        CHECK(element != NULL
              && lxb_dom_node_append_child(
                     cursor, lxb_dom_interface_node(element))
                 == LXB_DOM_EXCEPTION_OK);
        cursor = lxb_dom_interface_node(element);
    }
    lxb_dom_element_t *option = lxb_dom_document_create_element(
        &document.html->dom_document, option_tag, sizeof(option_tag) - 1u,
        NULL);
    CHECK(option != NULL
          && lxb_dom_node_append_child(
                 cursor, lxb_dom_interface_node(option))
             == LXB_DOM_EXCEPTION_OK);
    document_allocation_owner_leave(&document, previous);
    CHECK(option_is_displayed_by_default(NULL, lxb_dom_interface_node(option)));
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

/*
 * Rounded-fill coverage squares its sample offsets, and the radius it
 * squares comes from a retained draw command rather than from anything the
 * raster layer bounds. A page cannot reach these numbers through the
 * cascade -- the border-radius encoding caps a non-packed code at
 * 0x0fffffff -- but the command array is the boundary that matters, so this
 * writes the largest legal radius onto a near-INT_MAX box directly, which is
 * what a corrupted or hostile retained layout would present.
 *
 * The arc from a radius that large passes nowhere near the frame, so the
 * correct answer is that every pixel is carved away: the result must equal
 * the frame the same command paints when it covers nothing at all. The
 * squared-radius control proves the command really did reach the frame,
 * so an "identical" result cannot come from the fill being culled. Run
 * under the sanitize preset this also pins that the arithmetic stays
 * defined; run anywhere it pins that the guard did not start eroding or
 * inflating the shape.
 */
static int test_rounded_coverage_hostile_radius(Budget *budget)
{
    enum { FRAME_WIDTH = 32, FRAME_HEIGHT = 32,
           FRAME_PIXELS = FRAME_WIDTH * FRAME_HEIGHT };
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0;background:#fff}"
        "#box{display:block;width:16px;height:16px;border-radius:4px;"
        "background:#000}"
        "</style><body><div id=box></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    uint16_t *frame = NULL;
    uint16_t hostile[FRAME_PIXELS];
    uint16_t absent[FRAME_PIXELS];
    CHECK(document_parse(&document, budget, page, strlen(page), 11)
          && stylesheet_build(&sheet, budget, &document, FRAME_WIDTH)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, FRAME_WIDTH));
    DrawCommand *fill = NULL;
    for (size_t i = 0; i < layout.count; i++) {
        if (layout.commands[i].type == DRAW_FILL_RECT
            && layout.commands[i].radius == 4) {
            fill = &layout.commands[i];
            break;
        }
    }
    CHECK(fill != NULL);
    frame = budget_malloc(budget, FRAME_PIXELS * sizeof(*frame));
    CHECK(frame != NULL);

    /* The largest non-packed radius code on a box wide enough to keep it:
       style_border_radius_resolve_corners caps at min(width, height)/2. */
    fill->x = 0;
    fill->y = 0;
    fill->width = 2000000000;
    fill->height = 2000000000;
    fill->radius = 0x0fffffff;
    CHECK(paint_layout_frame(
        budget, &layout, frame, FRAME_WIDTH, FRAME_HEIGHT));
    memcpy(hostile, frame, sizeof(hostile));

    /* Same command, covering nothing: the reference for "carved away". */
    fill->width = 0;
    fill->height = 0;
    CHECK(paint_layout_frame(
        budget, &layout, frame, FRAME_WIDTH, FRAME_HEIGHT));
    memcpy(absent, frame, sizeof(absent));
    CHECK(memcmp(hostile, absent, sizeof(hostile)) == 0);

    /* Square corners on the same hostile box: proof the fill was in range
       and that the previous two results are not just a culled command. */
    fill->width = 2000000000;
    fill->height = 2000000000;
    fill->radius = 0;
    CHECK(paint_layout_frame(
        budget, &layout, frame, FRAME_WIDTH, FRAME_HEIGHT));
    CHECK(memcmp(hostile, frame, sizeof(hostile)) != 0);

    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* The box starts one pixel inside the frame, so whatever it claims for its
   far edge, the row above it and the column left of it stay the page. */
static bool frame_border_is_untouched(const uint16_t *frame,
                                      const uint16_t *reference,
                                      int width, int height)
{
    for (int x = 0; x < width; x++) {
        if (frame[x] != reference[x]) return false;
    }
    for (int y = 0; y < height; y++) {
        size_t index = (size_t) y * (size_t) width;
        if (frame[index] != reference[index]) return false;
    }
    return true;
}

/*
 * Every span clamp in the rasteriser reduces a command to the tile by
 * comparing command->x + command->width against the tile's right edge, and
 * both operands are retained-layout coordinates with no bound of their own.
 * Computed in plain int that sum is signed overflow -- undefined before any
 * clamp can apply -- which is exactly why the hostile box in b552728 had to
 * stop its extent at 2e9 rather than push the far edge past INT_MAX. That
 * constraint is lifted here: the box sits one pixel inside the frame and
 * claims INT_MAX of extent, so x + width and y + height both step past the
 * signed range.
 *
 * The oracle is that a far edge past INT_MAX has to paint exactly what a
 * far edge merely past the frame paints -- both are equally out of range,
 * and nothing between them is visible. That byte comparison runs for every
 * command kind whose appearance is edge-local: fills, shadows and strokes,
 * square-cornered and rounded, each against a covers-nothing control so
 * the equality cannot be two blank frames. The image path
 * resamples the source across its own box, so its pixels legitimately move
 * with the far edge; it gets the pins that still apply, that it paints, and
 * that it paints only inside the box. Guard words past the frame catch any
 * kind that clamps to a wrapped extent and walks off the buffer, and under
 * the sanitize preset the whole test pins that the arithmetic stays defined.
 */
static int test_command_extent_overflow_clamp(Budget *budget)
{
    enum { FRAME_WIDTH = 32, FRAME_HEIGHT = 32,
           FRAME_PIXELS = FRAME_WIDTH * FRAME_HEIGHT,
           GUARD_PIXELS = 16,
           BOX_ORIGIN = 1,
           /* Past the frame on both axes, so this far edge is out of range
              too and only the overflow can tell the two runs apart. Dashes
              of 6 with gaps of 3 and dots of 3 with gaps of 3 both end
              exactly there. */
           SANE_EXTENT = 6 * 18 + 15,
           /* Unique in the command array, so the box is findable. */
           BOX_RADIUS = 7 };
    static const uint16_t GUARD_WORD = 0xa5a5u;
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0;background:#fff}"
        "#box{display:block;width:16px;height:16px;border-radius:7px;"
        "background:#000}"
        "</style><body><div id=box></div></body>";
    static unsigned char icon_pixels[] = {
        255, 0, 0, 255,    0, 255, 0, 255,
        0, 0, 255, 255,    255, 255, 0, 255
    };
    ImageResource icon = {
        .pixels = icon_pixels, .width = 2, .height = 2
    };
    static const struct {
        uint8_t type;
        int radius;
        int scale;
        uint8_t image_fit;
    } kinds[] = {
        {DRAW_FILL_RECT, 0, 1, 0},
        {DRAW_FILL_RECT, BOX_RADIUS, 1, 0},
        /* Blur zero keeps the shadow's falloff edge-local, which is what
           makes the two extents comparable at all. */
        {DRAW_SHADOW_RECT, 0, 0, 0},
        {DRAW_SHADOW_RECT, BOX_RADIUS, 0, 0},
        {DRAW_STROKE_RECT, 0, 3, 0},
        {DRAW_STROKE_RECT, BOX_RADIUS, 3, 0},
        /* The dashed and dotted arms decide which edge a row belongs to
           with command->y + command->height and phase the pattern from the
           command corner, so a hostile far edge reaches sums the solid
           stroke never forms. */
        {DRAW_STROKE_RECT, 0, 3, LAYOUT_STROKE_DASHED},
        {DRAW_STROKE_RECT, BOX_RADIUS, 3, LAYOUT_STROKE_DASHED},
        {DRAW_STROKE_RECT, 0, 3, LAYOUT_STROKE_DOTTED},
        {DRAW_STROKE_RECT, BOX_RADIUS, 3, LAYOUT_STROKE_DOTTED},
        /* A hostile scale overflows on its own -- the inner box and the
           dash period are both built from it -- and the clamped thickness
           swallows the whole box either way: no inner survives and no dash
           gap fits, so both extents paint the same solid edge band. */
        {DRAW_STROKE_RECT, 0, INT_MAX, 0},
        {DRAW_STROKE_RECT, 0, INT_MAX, LAYOUT_STROKE_DASHED},
        {DRAW_STROKE_RECT, BOX_RADIUS, INT_MAX, LAYOUT_STROKE_DOTTED}
    };
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    uint16_t *frame = NULL;
    uint16_t hostile[FRAME_PIXELS];
    uint16_t absent[FRAME_PIXELS];
    CHECK(document_parse(&document, budget, page, strlen(page), 11)
          && stylesheet_build(&sheet, budget, &document, FRAME_WIDTH)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, FRAME_WIDTH));
    DrawCommand *box = NULL;
    for (size_t i = 0; i < layout.count; i++) {
        if (layout.commands[i].type == DRAW_FILL_RECT
            && layout.commands[i].radius == BOX_RADIUS) {
            box = &layout.commands[i];
            break;
        }
    }
    CHECK(box != NULL);
    frame = budget_malloc(
        budget, (FRAME_PIXELS + GUARD_PIXELS) * sizeof(*frame));
    CHECK(frame != NULL);
    for (size_t i = FRAME_PIXELS; i < FRAME_PIXELS + GUARD_PIXELS; i++) {
        frame[i] = GUARD_WORD;
    }
    box->x = BOX_ORIGIN;
    box->y = BOX_ORIGIN;

    /* The page with the box carrying no extent: the "did it paint" control
       and the reference for the untouched first row and column. */
    box->width = 0;
    box->height = 0;
    CHECK(paint_layout_frame(
        budget, &layout, frame, FRAME_WIDTH, FRAME_HEIGHT));
    memcpy(absent, frame, sizeof(absent));

    for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); k++) {
        box->type = kinds[k].type;
        box->radius = kinds[k].radius;
        box->scale = kinds[k].scale;
        box->image_fit = kinds[k].image_fit;
        box->width = INT_MAX;
        box->height = INT_MAX;
        CHECK(paint_layout_frame(
            budget, &layout, frame, FRAME_WIDTH, FRAME_HEIGHT));
        memcpy(hostile, frame, sizeof(hostile));
        CHECK(memcmp(hostile, absent, sizeof(hostile)) != 0);
        CHECK(frame_border_is_untouched(
            hostile, absent, FRAME_WIDTH, FRAME_HEIGHT));
        box->width = SANE_EXTENT;
        box->height = SANE_EXTENT;
        CHECK(paint_layout_frame(
            budget, &layout, frame, FRAME_WIDTH, FRAME_HEIGHT));
        CHECK(memcmp(hostile, frame, sizeof(hostile)) == 0);
    }

    /* The image path clamps its own span, in the rotated stretch branch
       that does not share the sizing the other kinds go through. */
    box->type = DRAW_IMAGE;
    box->image = &icon;
    box->image_fit = LAYOUT_IMAGE_FIT_STRETCH;
    box->radius = 0;
    box->scale = 0;
    draw_command_set_rotation_quadrants(box, 1u);
    box->width = INT_MAX;
    box->height = INT_MAX;
    CHECK(paint_layout_frame(
        budget, &layout, frame, FRAME_WIDTH, FRAME_HEIGHT));
    CHECK(memcmp(frame, absent, sizeof(absent)) != 0);
    CHECK(frame_border_is_untouched(
        frame, absent, FRAME_WIDTH, FRAME_HEIGHT));
    draw_command_set_rotation_quadrants(box, 0u);
    box->image = NULL;

    /* A hostile blur is the shadow arm's own scale overflow: command->x +
       blur and the 2 * blur deflation. Blur cannot join the extent loop
       above because its falloff is not edge-local; the defined outcome
       here is that the clamped blur still deflates the sane box away and
       nothing paints. */
    box->type = DRAW_SHADOW_RECT;
    box->image_fit = 0;
    box->radius = 0;
    box->scale = INT_MAX;
    box->width = SANE_EXTENT;
    box->height = SANE_EXTENT;
    CHECK(paint_layout_frame(
        budget, &layout, frame, FRAME_WIDTH, FRAME_HEIGHT));
    CHECK(memcmp(frame, absent, sizeof(absent)) == 0);

    for (size_t i = FRAME_PIXELS; i < FRAME_PIXELS + GUARD_PIXELS; i++) {
        CHECK(frame[i] == GUARD_WORD);
    }

    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* A page whose every box asks for the maximum shadow the grammar allows
   must still render, and must not emit more than the per-element cap. */
static int test_box_shadow_hostile_clamp(Budget *budget)
{
    enum { FRAME_WIDTH = 64, FRAME_HEIGHT = 64 };
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;padding:0}"
        "div{display:block;width:16px;height:16px;border-radius:32767px;"
        "box-shadow:99999px 99999px 99999px 99999px #f00,"
        "-99999px -99999px 99999px 99999px #0f0,"
        "0 0 99999px 99999px #00f,1px 1px 99999px 99999px #ff0}"
        "</style><body><div></div><div></div><div></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    CHECK(document_parse(&document, budget, page, strlen(page), 13)
          && stylesheet_build(&sheet, budget, &document, FRAME_WIDTH)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, FRAME_WIDTH));
    size_t shadows = 0;
    for (size_t i = 0; i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        if (command->type != DRAW_SHADOW_RECT) continue;
        shadows++;
        CHECK(command->scale >= 0
              && command->scale <= STYLE_BOX_SHADOW_BLUR_LIMIT
              && command->width <= 16 + 2 * (STYLE_BOX_SHADOW_BLUR_LIMIT
                                             + INT16_MAX)
              && command->height <= 16 + 2 * (STYLE_BOX_SHADOW_BLUR_LIMIT
                                              + INT16_MAX));
    }
    CHECK(shadows == 3u * 4u);
    frame = budget_malloc(
        budget, FRAME_WIDTH * FRAME_HEIGHT * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, FRAME_WIDTH * FRAME_HEIGHT)
          && tile_cache_render_frame(&cache, 0, FRAME_WIDTH, FRAME_HEIGHT,
                                     NULL));
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

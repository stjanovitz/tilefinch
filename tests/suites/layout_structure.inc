static void test_flow_profile_nested_return(LayoutContext *context)
{
    LAYOUT_FLOW_SCOPE(context, LAYOUT_FLOW_STYLE);
    return;
}

static void test_flow_profile_outer_return(LayoutContext *context)
{
    LAYOUT_FLOW_SCOPE(context, LAYOUT_FLOW_INTRINSIC);
    LayoutFlowScope same = layout_flow_scope_enter(
        context, LAYOUT_FLOW_INTRINSIC);
    layout_flow_scope_leave(&same);
    test_flow_profile_nested_return(context);
    return;
}

static int test_flow_profile_exclusive_scopes(Budget *budget)
{
    size_t baseline = budget->current;
    LayoutDocument layout = {.trace_flags = LAYOUT_TRACE_LAYOUT_PROFILE};
    LayoutContext *context = budget_calloc(budget, 1, sizeof(*context));
    CHECK(context != NULL);
    context->layout = &layout;
    layout_flow_profile_begin(context);
    CHECK(context->flow_profile_active);
    test_flow_profile_outer_return(context);
    CHECK(context->flow_profile_phase == LAYOUT_FLOW_OTHER
          && layout.performance.flow_phase_transitions == 4);
    layout_flow_profile_end(context);
    CHECK(!context->flow_profile_active
          && layout.performance.flow_phase_transitions == 5);
    test_flow_profile_outer_return(context);
    CHECK(layout.performance.flow_phase_transitions == 5);
    budget_free(budget, context);
    CHECK(budget->current == baseline);
    return 0;
}

typedef struct {
    uint64_t now_ns;
    size_t polls;
    bool cancel;
} LayoutDeadlineProbe;

static uint64_t layout_deadline_clock(void *opaque)
{
    return ((LayoutDeadlineProbe *) opaque)->now_ns;
}

static bool layout_deadline_poll(void *opaque, const char *phase, size_t work)
{
    (void) work;
    LayoutDeadlineProbe *probe = opaque;
    if (strcmp(phase, "layout") != 0) return true;
    probe->polls++;
    return !probe->cancel;
}

static int test_layout_elapsed_input_checkpoint(Budget *budget)
{
    size_t baseline = budget->current;
    LayoutDocument layout = {0};
    LayoutContext *context = budget_calloc(budget, 1, sizeof(*context));
    CHECK(context != NULL);
    context->layout = &layout;
    LayoutDeadlineProbe probe = { .now_ns = UINT64_C(1000000000) };
    context->slice_started_ns = probe.now_ns;
    TilefinchPlatformServices services = { .context = &probe,
        .monotonic_time_ns = layout_deadline_clock,
        .cooperate = layout_deadline_poll };
    tilefinch_platform_set_services(&services);
    CHECK(layout_cooperate(context, NULL) && probe.polls == 0);
    probe.now_ns += UINT64_C(8000000);
    /* Two expensive nodes must service input without waiting for node four. */
    CHECK(layout_cooperate(context, NULL) && probe.polls == 1
          && context->slice_units == 0);
    for (unsigned i = 0; i < LAYOUT_WORK_QUOTA; i++)
        CHECK(layout_cooperate(context, NULL));
    CHECK(probe.polls == 2); /* Cheap nodes keep their existing quota. */
    probe.cancel = true;
    probe.now_ns += UINT64_C(8000000);
    CHECK(!layout_cooperate(context, NULL) && probe.polls == 3
          && context->cancelled && layout.performance.cancelled);
    tilefinch_platform_set_services(NULL);
    budget_free(budget, context);
    CHECK(budget->current == baseline);
    return 0;
}

typedef struct {
    bool cancel;
    size_t polls;
    uint64_t last_us, maximum_gap_us;
} TextInputProbe;

typedef struct {
    LayoutDocument *layout;
    bool early;
    size_t calls;
} RangeCheckpointProbe;

static bool range_checkpoint_poll(void *opaque, const char *phase, size_t work)
{
    (void) work;
    RangeCheckpointProbe *probe = opaque;
    if (strcmp(phase, "layout-index") != 0) return true;
    probe->calls++;
    probe->early = probe->layout->command_flags != NULL
        && probe->layout->command_flags[probe->layout->count - 1u] == 0;
    return false;
}

static int test_spatial_ranges_service_input_before_finishing(Budget *budget)
{
    size_t baseline = budget->current;
    LayoutDocument layout = {.budget = budget, .count = 4096u,
        .paint_order_count = 4096u, .height = 272};
    layout.commands = budget_calloc(budget, layout.count, sizeof(*layout.commands));
    layout.paint_order = budget_calloc(budget, layout.count, sizeof(*layout.paint_order));
    layout.fixed_ranges = budget_calloc(budget, 1u, sizeof(*layout.fixed_ranges));
    LayoutContext *context = budget_calloc(budget, 1u, sizeof(*context));
    CHECK(layout.commands != NULL && layout.paint_order != NULL
        && layout.fixed_ranges != NULL && context != NULL);
    layout.fixed_count = 1u;
    layout.fixed_ranges[0].command_end = layout.count;
    for (size_t i = 0u; i < layout.count; i++) layout.paint_order[i] = (uint32_t) i;
    context->layout = &layout;
    RangeCheckpointProbe probe = {.layout = &layout};
    TilefinchPlatformServices services = {.context = &probe,
        .cooperate = range_checkpoint_poll};
    tilefinch_platform_set_services(&services);
    bool built = build_spatial_index(&layout, context);
    tilefinch_platform_set_services(NULL);
    CHECK(!built && probe.calls == 1u && probe.early && context->cancelled);
    budget_free(budget, context);
    layout_destroy(&layout);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_focus_shadowed_opacity_and_empty_images(Budget *budget)
{
    const char *html = "<!doctype html><style>"
        ".card:focus-within .actions{opacity:1}"
        ".actions{opacity:1}a:focus{outline:2px solid red}"
        ".real .actions{opacity:0}"
        ".blur{backdrop-filter:blur(1px);background-position:center}"
        ".blur:focus{background-position:left top}"
        ".image{background-image:url(/image.png);background-position:center}"
        ".image:focus{background-position:left top}"
        "</style><div class=card><a id=stable href=#>Stable</a>"
        "<div class=actions>Actions</div></div>"
        "<div class='card real'><a id=changing href=#>Changed</a>"
        "<div class=actions>Actions</div></div>"
        "<a id=empty class=blur href=#>Empty</a>"
        "<a id=image class='blur image' href=#>Image</a>";
    PocDocument document = {0}; Stylesheet sheet = {0};
    CHECK(document_parse(&document,budget,html,strlen(html),31)
          && stylesheet_build(&sheet,budget,&document,480));
    lxb_dom_node_t *root=lxb_dom_interface_node(document.html);
    const char *ids[]={"stable","changing","empty","image"};
    for(size_t i=0;i<4;i++) {
        ComputedStyle normal={0},focused={0};
        StyleFocusChange change=style_focus_change_classify(&sheet,
            find_id(root,ids[i]),NULL,&normal,&focused);
        if(change!=((i==0||i==2)?STYLE_FOCUS_CHANGE_OUTLINE_ONLY:STYLE_FOCUS_CHANGE_UNSAFE))
            fprintf(stderr,"focus-regression id=%s change=%d\n",ids[i],change);
        CHECK(change==((i==0||i==2)?STYLE_FOCUS_CHANGE_OUTLINE_ONLY
                                 :STYLE_FOCUS_CHANGE_UNSAFE));
    }
    stylesheet_destroy(&sheet);document_destroy(&document);
    CHECK(budget->current==0);
    return 0;
}

static int test_focus_within_unrelated_branches(Budget *budget)
{
    size_t baseline = budget->current;
    PocDocument document = {0};
    Stylesheet sheet = {0};
    const char *html = "<style>a:focus{outline:2px solid red}"
        ".field:focus-within{padding:4px}"
        ".editor .correction:not(:focus-within) .placeholder{display:none}"
        "</style><a id='outside' href='#'>Outside</a>"
        "<div class='field'><a id='inside' href='#'>Inside</a></div>"
        "<div class='editor'><div class='correction'>"
        "<a id='negated' href='#'>Other</a><span class='placeholder'>Hint</span>"
        "</div></div>";
    CHECK(document_parse(&document, budget, html, strlen(html), 31));
    CHECK(stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    const char *ids[] = {"outside", "inside", "negated"};
    for (size_t i = 0u; i < 3u; i++) {
        lxb_dom_node_t *node = find_id(root, ids[i]);
        ComputedStyle normal = {0}, focused = {0};
        CHECK(node != NULL);
        StyleFocusChange change = style_focus_change_classify(
            &sheet, node, NULL, &normal, &focused);
        CHECK(change == (i == 0u ? STYLE_FOCUS_CHANGE_OUTLINE_ONLY
                               : STYLE_FOCUS_CHANGE_UNSAFE));
    }
    const char *nested = ":where(.field:focus-within *){margin:2px}";
    CHECK(stylesheet_add_css(&sheet, nested, strlen(nested)));
    ComputedStyle normal = {0}, focused = {0};
    CHECK(style_focus_change_classify(&sheet,
        find_id(root, "outside"), NULL, &normal, &focused)
        == STYLE_FOCUS_CHANGE_UNSAFE);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

/* Focus probes answer through the matcher's focus override, which must
   reach every reader of the marker: :focus, :focus-within, and attribute
   selectors that name the marker (a focused override reads as the marker
   with an empty value, as the old DOM toggle wrote it). */
static int test_focus_override_reaches_marker_selectors(Budget *budget)
{
    size_t baseline = budget->current;
    PocDocument document = {0};
    Stylesheet sheet = {0};
    const char *html = "<style>a:focus{outline:2px solid red}"
        "#literal[data-tilefinch-focus]{padding-left:3px}"
        "#valued[data-tilefinch-focus='']{margin-left:2px}"
        "#other[data-tilefinch-focus='x']{margin-left:5px}"
        ".box:focus-within{padding-top:4px}"
        "</style><a id='plain' href='#'>Plain</a>"
        "<a id='literal' href='#'>Literal</a>"
        "<a id='valued' href='#'>Valued</a>"
        "<a id='other' href='#'>Other</a>"
        "<div class='box' id='box'><a id='inner' href='#'>Inner</a></div>";
    CHECK(document_parse(&document, budget, html, strlen(html), 31));
    CHECK(stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    const char *ids[] = {"plain", "literal", "valued", "other", "inner"};
    const StyleFocusChange expected[] = {
        STYLE_FOCUS_CHANGE_OUTLINE_ONLY, STYLE_FOCUS_CHANGE_UNSAFE,
        STYLE_FOCUS_CHANGE_UNSAFE, STYLE_FOCUS_CHANGE_OUTLINE_ONLY,
        STYLE_FOCUS_CHANGE_UNSAFE};
    for (size_t i = 0u; i < 5u; i++) {
        lxb_dom_node_t *node = find_id(root, ids[i]);
        ComputedStyle normal = {0}, focused = {0};
        CHECK(node != NULL);
        StyleFocusChange change = style_focus_change_classify(
            &sheet, node, NULL, &normal, &focused);
        if (change != expected[i])
            fprintf(stderr, "focus-override id=%s change=%d\n", ids[i], change);
        CHECK(change == expected[i]);
        if (i == 1u) CHECK(focused.padding.left == 3 && normal.padding.left == 0);
        if (i == 2u) CHECK(focused.margin.left == 2 && normal.margin.left == 0);
        CHECK(document_attribute(node, "data-tilefinch-focus",
                                 &(size_t){0}) == NULL);
    }
    /* Outside a probe the matcher reads the attribute again. */
    ComputedStyle box = style_for_node(&sheet, find_id(root, "box"), NULL);
    CHECK(box.padding.top == 0);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

typedef struct { size_t calls, cancel_after; } ScrollExtentProbe;

static bool scroll_extent_poll(void *opaque, const char *phase, size_t work)
{
    (void) work;
    ScrollExtentProbe *probe = opaque;
    if (strcmp(phase, "layout-index") != 0) return true;
    probe->calls++;
    return probe->cancel_after == 0u || probe->calls < probe->cancel_after;
}

static int test_scroll_extent_linear_and_interruptible(Budget *budget)
{
    size_t baseline = budget->current;
    LayoutDocument layout = {.budget = budget, .count = 4096u,
        .node_box_count = 4096u, .height = 4096};
    layout.commands = budget_calloc(budget, layout.count, sizeof(*layout.commands));
    layout.command_flags = budget_calloc(budget, layout.count, sizeof(*layout.command_flags));
    layout.node_boxes = budget_calloc(budget, layout.node_box_count, sizeof(*layout.node_boxes));
    LayoutContext *context = budget_calloc(budget, 1u, sizeof(*context));
    CHECK(layout.commands != NULL && layout.command_flags != NULL
        && layout.node_boxes != NULL && context != NULL);
    context->layout = &layout;
    for (size_t i = 0u; i < layout.count; i++) {
        layout.commands[i].type = DRAW_FILL_RECT;
        layout.commands[i].x = layout.node_boxes[i].x = (int) (i * 3u);
        layout.commands[i].width = layout.node_boxes[i].width = 2;
        layout.node_boxes[i].command_start = i;
    }
    ScrollExtentProbe probe = {0};
    TilefinchPlatformServices services = {.context = &probe,
        .cooperate = scroll_extent_poll};
    tilefinch_platform_set_services(&services);
    int width = root_scroll_width_after_clipping(&layout, 480, context);
    CHECK(width == 12287 && probe.calls == 96u
        && layout.layout_work_units == 0u);
    /* Cancellation after the optional table is constructed returns every
       scratch byte; the mandatory extent must not be partly published. */
    size_t loaded = budget->current;
    layout.node_boxes[0].clips_x = true;
    probe.calls = 0u;
    probe.cancel_after = 65u;
    (void) root_scroll_width_after_clipping(&layout, 480, context);
    CHECK(context->cancelled && probe.calls == 65u && budget->current == loaded);
    tilefinch_platform_set_services(NULL);
    budget_free(budget, context);
    layout_destroy(&layout);
    CHECK(budget->current == baseline);
    return 0;
}

static bool text_input_poll(void *opaque, const char *phase, size_t work)
{
    (void) work;
    TextInputProbe *probe = opaque;
    uint64_t now = tilefinch_platform_monotonic_time_us();
    uint64_t gap = now - probe->last_us;
    if (gap > probe->maximum_gap_us) probe->maximum_gap_us = gap;
    probe->last_us = now;
    if (strcmp(phase, "layout-text") != 0) return true;
    probe->polls++;
    return !probe->cancel;
}

static int test_long_text_input_checkpoint(Budget *budget)
{
    size_t baseline = budget->current;
    /* One text node: the ordinary four-node checkpoint cannot help until
       all its words have been measured and emitted. */
    char text[32769];
    for (size_t i = 0; i < sizeof(text) - 1; i++) text[i] = "word "[i % 5];
    text[sizeof(text) - 1] = '\0';
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, text, sizeof(text) - 1, 31)
          && stylesheet_build(&sheet, budget, &document, 480));
    size_t loaded = budget->current;
    TextInputProbe probe = { .last_us = tilefinch_platform_monotonic_time_us() };
    TilefinchPlatformServices services = {
        .context = &probe, .cooperate = text_input_poll
    };
    tilefinch_platform_set_services(&services);
    uint64_t started = probe.last_us;
    CHECK(layout_build(&layout, budget, &document, &sheet, NULL, NULL, 480)
          && layout.count > 100 && !layout.performance.cancelled);
    (void) text_input_poll(&probe, "layout-return", 0);
    printf("text-checkpoint elapsed-us=%llu max-gap-us=%llu text-polls=%zu "
           "fingerprint=%llu height=%d commands=%zu\n",
        (unsigned long long) (probe.last_us - started),
        (unsigned long long) probe.maximum_gap_us, probe.polls,
        (unsigned long long) layout.text_fingerprint, layout.height, layout.count);
    layout_destroy(&layout);
    probe.cancel = true;
    probe.polls = 0;
    bool built = layout_build(&layout, budget, &document, &sheet,
                              NULL, NULL, 480);
    tilefinch_platform_set_services(NULL);
    CHECK(!built && probe.polls == 1 && layout.performance.cancelled
          && layout.commands == NULL && budget->current == loaded);
    layout_destroy(&layout);
    CHECK(layout_build(&layout, budget, &document, &sheet, NULL, NULL, 480)
          && layout.count > 100 && !layout.performance.cancelled);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_node_box_index_absence(Budget *budget)
{
    size_t baseline = budget->current;
    static const char page[] =
        "<!doctype html><style>#hidden{display:none}</style>"
        "<div id=first>First</div><div id=second>Second</div>"
        "<div id=hidden>Hidden</div>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0}, visual = {0};
    CHECK(document_parse(&document, budget, page, sizeof(page) - 1, 31)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *present = find_id(root, "second");
    lxb_dom_node_t *absent = find_id(root, "hidden");
    CHECK(present != NULL && absent != NULL
          && layout.node_index_count == layout.node_box_count
          && layout.node_index_count > 1);
    tilefinch_test_faults()->layout_node_box_scans = 0;
    const LayoutNodeBox *expected = layout_box_for_node(&layout, present);
    for (unsigned i = 0; i < 100; i++) {
        CHECK(layout_box_for_node(&layout, absent) == NULL);
    }
    CHECK(expected != NULL
          && tilefinch_test_faults()->layout_node_box_scans == 0);

    /* Simulate a growth refusal before the last entry was inserted. The
       existing index still answers hits; an unindexed box needs the scan. */
    size_t slot = 0;
    while (slot < layout.node_index_capacity
           && layout.node_index[slot].node != present) slot++;
    CHECK(slot < layout.node_index_capacity);
    LayoutNodeIndexEntry saved = layout.node_index[slot];
    layout.node_index[slot] = (LayoutNodeIndexEntry) {0};
    layout.node_index_count--;
    layout.node_index_growth_disabled = true;
    tilefinch_test_faults()->layout_node_box_scans = 0;
    CHECK(layout_box_for_node(&layout, present) == expected
          && layout_box_for_node(&layout, absent) == NULL
          && tilefinch_test_faults()->layout_node_box_scans == 2);
    layout.node_index[slot] = saved;
    layout.node_index_count++;
    layout.node_index_growth_disabled = false;

    CHECK(layout_clone_visual(&visual, &layout));
    tilefinch_test_faults()->layout_node_box_scans = 0;
    CHECK(layout_box_for_node(&visual, present) != NULL
          && layout_box_for_node(&visual, absent) == NULL
          && tilefinch_test_faults()->layout_node_box_scans == 0);
    /* A wholly unavailable index also retains correct hit/miss behavior. */
    LayoutNodeIndexEntry *saved_index = visual.node_index;
    visual.node_index = NULL;
    CHECK(layout_box_for_node(&visual, present) != NULL
          && layout_box_for_node(&visual, absent) == NULL
          && tilefinch_test_faults()->layout_node_box_scans == 2);
    visual.node_index = saved_index;
    layout_destroy(&visual);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_modern_conditional_cascade(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>"
        "@layer framework,theme;"
        "@layer framework{"
        " #cascade{color:#112233!important;background:#223344}"
        " @layer base{#cascade{color:#334455!important;"
        "background:#445566}}"
        "}"
        "@layer theme{#cascade{color:#556677!important;"
        "background:#667788}}"
        "#cascade{background:#778899}"
        "@supports (DISPLAY:grid) and (not (display:subgrid)){"
        " #supports{width:73px}"
        "}"
        "@supports (display:grid) or (display:subgrid){"
        " #supports{height:29px}"
        "}"
        "@supports selector(.card > .title){#supports{min-width:11px}}"
        "@supports selector(.card:unknownpseudo){#supports{display:none}}"
        "#revert-later{color:revert-rule!important}"
        "#revert-later{color:#008000}"
        "#revert-same,#revert-inline,#revert-normal{color:#112233}"
        "#revert-same{color:#445566;color:revert-rule!important;"
        "background:#778899}"
        "#revert-normal{color:#445566;color:revert-rule;"
        "background:#667788}"
        ".card{color:#010203;"
        " &.active{color:#112233}"
        " > .title{background:#223344}"
        " .desc{border-left:3px solid #334455}"
        " @media (max-width:500px){"
        "  &{padding-left:7px}"
        "  & .inner{margin-left:9px}"
        " }"
        " @supports (display:grid){& .grid{width:61px}}"
        " background:#445566"
        "}"
        "</style><div id=cascade></div><div id=supports></div>"
        "<div id=revert-later></div><div id=revert-same></div>"
        "<div id=revert-normal></div>"
        "<div id=revert-inline style='color:#445566;"
        "color:revert-rule!important;background:#556677'></div>"
        "<section id=card class='card active'><b id=title class=title></b>"
        "<i id=desc class=desc></i><span id=inner class=inner></span>"
        "<em id=grid class=grid></em></section>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 443)
          && stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    ComputedStyle cascade = style_for_node(
        &sheet, find_id(root, "cascade"), NULL);
    ComputedStyle supports = style_for_node(
        &sheet, find_id(root, "supports"), NULL);
    ComputedStyle revert_later = style_for_node(
        &sheet, find_id(root, "revert-later"), NULL);
    ComputedStyle revert_same = style_for_node(
        &sheet, find_id(root, "revert-same"), NULL);
    ComputedStyle revert_normal = style_for_node(
        &sheet, find_id(root, "revert-normal"), NULL);
    ComputedStyle revert_inline = style_for_node(
        &sheet, find_id(root, "revert-inline"), NULL);
    ComputedStyle card = style_for_node(&sheet, find_id(root, "card"), NULL);
    ComputedStyle title = style_for_node(
        &sheet, find_id(root, "title"), &card);
    ComputedStyle desc = style_for_node(
        &sheet, find_id(root, "desc"), &card);
    ComputedStyle inner = style_for_node(
        &sheet, find_id(root, "inner"), &card);
    ComputedStyle grid = style_for_node(
        &sheet, find_id(root, "grid"), &card);
    CHECK(cascade.color == 0x334455
          && cascade.background == 0x778899
          && supports.width == 73 && supports.height == 29
          && supports.min_width == 11
          && revert_later.color == 0x008000
          && revert_same.color == 0x112233
          && revert_same.background == 0x778899
          && revert_normal.color == 0x112233
          && revert_normal.background == 0x667788
          && revert_inline.color == 0x112233
          && revert_inline.background == 0x556677
          && card.color == 0x112233
          && card.background == 0x445566
          && card.padding.left == 7
          && title.background == 0x223344
          && desc.border.left == 3
          && inner.margin.left == 9
          && grid.width == 61
          && stylesheet_supports_matches(
                 &sheet, "(DISPLAY:grid) AND (NOT (display:subgrid))",
                 strlen("(DISPLAY:grid) AND (NOT (display:subgrid))"))
          && stylesheet_supports_matches(
                 &sheet, "(color:revert-rule)",
                 strlen("(color:revert-rule)"))
          && !stylesheet_supports_matches(
                 &sheet, "(display:grid) and (display:flex) or "
                         "(display:block)",
                 strlen("(display:grid) and (display:flex) or "
                        "(display:block)")));
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_bounded_container_queries(Budget *budget)
{
    size_t baseline = budget->current;
    static const char passive_page[] =
        "<!doctype html><style>#passive{container-type:inline-size}"
        "</style><div id=passive></div>";
    PocDocument passive_document = {0};
    Stylesheet passive_sheet = {0};
    CHECK(document_parse(
              &passive_document, budget, passive_page,
              strlen(passive_page), 30)
          && stylesheet_build(
              &passive_sheet, budget, &passive_document, 480)
          && !stylesheet_has_container_queries(&passive_sheet));
    stylesheet_destroy(&passive_sheet);
    document_destroy(&passive_document);
    CHECK(budget->current == baseline);

    static const char page[] =
        "<!doctype html><style>body{margin:0}"
        "#outer{container: shell / size;width:300px;height:100px}"
        "#inner{container-type:inline-size;width:120px;padding:0 10px;"
        "box-sizing:border-box}"
        "@container shell (width >= 300px){"
        " #target{background:#123456;width:10cqw}"
        " @container (width < 150px){#target{height:17px}}"
        "}"
        "@container missing (width > 1px){#target{display:none}}"
        "</style><div id=outer><div id=inner>"
        "<div id=target></div></div></div>";
    size_t stylesheet_injected_failures = 0;
    size_t stylesheet_uninjected_builds = 0;
    for (size_t fail_after = 0; fail_after < 64; fail_after++) {
        PocDocument fault_document = {0};
        Stylesheet fault_sheet = {0};
        CHECK(document_parse(
            &fault_document, budget, page, strlen(page), 31));
        size_t failures_before = budget->injected_failure_count;
        budget_inject_failure_after(budget, fail_after);
        bool built = stylesheet_build(
            &fault_sheet, budget, &fault_document, 480);
        bool injected =
            budget->injected_failure_count != failures_before;
        budget_clear_failure_injection(budget);
        if (built) CHECK(stylesheet_has_container_queries(&fault_sheet));
        if (built || fault_sheet.budget != NULL) {
            stylesheet_destroy(&fault_sheet);
        }
        document_destroy(&fault_document);
        CHECK(budget->current == baseline);
        if (injected) {
            stylesheet_injected_failures++;
            stylesheet_uninjected_builds = 0;
        } else if (++stylesheet_uninjected_builds == 2) {
            break;
        }
    }
    CHECK(stylesheet_injected_failures >= 4
          && stylesheet_uninjected_builds == 2);

    static const char shorthand_page[] =
        "<!doctype html><style>"
        "#inline{container:inline-size}#size{container:size}"
        "#named{container:sidebar}"
        "@container sidebar (width > 1px){#probe{display:block}}"
        "</style><div id=inline></div><div id=size></div>"
        "<div id=named></div><div id=probe></div>";
    PocDocument shorthand_document = {0};
    Stylesheet shorthand_sheet = {0};
    CHECK(document_parse(
              &shorthand_document, budget, shorthand_page,
              strlen(shorthand_page), 32)
          && stylesheet_build(
              &shorthand_sheet, budget, &shorthand_document, 480)
          && style_container_layout_state_begin(
              &shorthand_sheet, budget, 3));
    lxb_dom_node_t *shorthand_root = lxb_dom_interface_node(
        shorthand_document.html);
    lxb_dom_node_t *inline_container = find_id(shorthand_root, "inline");
    lxb_dom_node_t *size_container = find_id(shorthand_root, "size");
    lxb_dom_node_t *named_container = find_id(shorthand_root, "named");
    CHECK(style_container_layout_state_add(
              &shorthand_sheet, inline_container, 100, 50, 0, 0)
          && style_container_layout_state_add(
              &shorthand_sheet, size_container, 100, 50, 0, 0)
          && style_container_layout_state_add(
              &shorthand_sheet, named_container, 100, 50, 0, 0));
    const StyleContainerState *inline_state = NULL;
    const StyleContainerState *size_state = NULL;
    const StyleContainerState *named_state = NULL;
    for (size_t state_index = 0;
         state_index < shorthand_sheet.resolve_scratch->container_state_capacity;
         state_index++) {
        const StyleContainerState *state =
            &shorthand_sheet.resolve_scratch->container_states[state_index];
        if (!state->occupied) continue;
        if (state->node == inline_container) inline_state = state;
        if (state->node == size_container) size_state = state;
        if (state->node == named_container) named_state = state;
    }
    CHECK(inline_state != NULL
          && inline_state->type == STYLE_CONTAINER_TYPE_INLINE_SIZE
          && inline_state->name_list == 0
          && size_state != NULL
          && size_state->type == STYLE_CONTAINER_TYPE_SIZE
          && size_state->name_list == 0
          && named_state != NULL
          && named_state->type == STYLE_CONTAINER_TYPE_NONE
          && named_state->name_list != 0);
    style_container_layout_state_clear(&shorthand_sheet);
    stylesheet_destroy(&shorthand_sheet);
    document_destroy(&shorthand_document);
    CHECK(budget->current == baseline);

    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 31)
          && stylesheet_build(&sheet, budget, &document, 480)
          && stylesheet_has_container_queries(&sheet)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *target = find_id(
        lxb_dom_interface_node(document.html), "target");
    const LayoutNodeBox *box = layout_box_for_node(&layout, target);
    ComputedStyle style = style_for_node(&sheet, target, NULL);
    CHECK(target != NULL && box != NULL
          && style.display != DISPLAY_NONE
          && style.background == 0x123456
          /* cqw resolves against the 100px content box, not the 120px
             padding box retained by LayoutNodeBox. */
          && box->width == 10 && box->height == 17
          && stylesheet_supports_matches(
                 &sheet, "(container-type:inline-size)",
                 strlen("(container-type:inline-size)")));
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);

    size_t injected_failures = 0;
    size_t uninjected_builds = 0;
    for (size_t fail_after = 0; fail_after < 64; fail_after++) {
        PocDocument fault_document = {0};
        Stylesheet fault_sheet = {0};
        LayoutDocument faulted = {0};
        CHECK(document_parse(
                  &fault_document, budget, page, strlen(page), 31)
              && stylesheet_build(
                  &fault_sheet, budget, &fault_document, 480));
        size_t failures_before = budget->injected_failure_count;
        budget_inject_failure_after(budget, fail_after);
        bool built = layout_build(
            &faulted, budget, &fault_document, &fault_sheet,
            NULL, NULL, 480);
        bool injected =
            budget->injected_failure_count != failures_before;
        budget_clear_failure_injection(budget);
        if (built) layout_destroy(&faulted);
        stylesheet_destroy(&fault_sheet);
        document_destroy(&fault_document);
        CHECK(budget->current == baseline);
        if (injected) {
            injected_failures++;
            uninjected_builds = 0;
        } else if (++uninjected_builds == 2) {
            break;
        }
    }
    CHECK(injected_failures >= 8 && uninjected_builds == 2);
    return 0;
}

/* Container queries in one pass: containers record their content box as
   layout reaches them, the pass logs every query it evaluates, and when the
   measured geometry confirms them all the measured rebuild is skipped. The
   result must equal the probe-and-rebuild exactly. Pseudo-elements inside
   @container rules run nested resolutions (which save and restore the
   resolve scratch), and a nested container answers to the inner box. */
static bool container_layouts_equal(const LayoutDocument *a,
                                    const LayoutDocument *b)
{
    if (a->count != b->count || a->height != b->height
        || a->node_box_count != b->node_box_count) return false;
    for (size_t i = 0; i < a->count; i++) {
        const DrawCommand *x = &a->commands[i], *y = &b->commands[i];
        if (x->type != y->type || x->x != y->x || x->y != y->y
            || x->width != y->width || x->height != y->height
            || x->color != y->color || x->text_length != y->text_length
            || (x->text_length != 0
                && memcmp(x->text, y->text, x->text_length) != 0))
            return false;
    }
    for (size_t i = 0; i < a->node_box_count; i++) {
        const LayoutNodeBox *x = &a->node_boxes[i], *y = &b->node_boxes[i];
        if (x->x != y->x || x->y != y->y || x->width != y->width
            || x->height != y->height) return false;
    }
    return true;
}

static int container_one_pass_compare(Budget *budget, const char *page,
                                      size_t expected_passes)
{
    PocDocument documents[2] = {{0}};
    Stylesheet sheets[2] = {{0}};
    LayoutDocument layouts[2] = {{0}};
    int narrow[2] = {0}, wide[2] = {0};
    for (size_t run = 0; run < 2; run++) {
        LayoutReuseCache *reuse = run == 0
            ? layout_reuse_cache_create(budget) : NULL;
        CHECK(run != 0 || reuse != NULL);
        /* Run 0 logs; run 1 is the probe-and-rebuild it replaces. */
        if (run == 0) unsetenv("TILEFINCH_DISABLE_CONTAINER_QUERY_LOG");
        else setenv("TILEFINCH_DISABLE_CONTAINER_QUERY_LOG", "1", 1);
        CHECK(document_parse(&documents[run], budget, page, strlen(page),
                             33 + (unsigned) run)
              && stylesheet_build(&sheets[run], budget, &documents[run], 480)
              && stylesheet_has_container_queries(&sheets[run])
              && layout_build_context_reuse(&layouts[run], budget,
                    &documents[run], &sheets[run], NULL, NULL,
                    &(ViewportContext) { .css_width = 480, .css_height = 272,
                        .device_width = 480, .device_height = 272,
                        .scale_numerator = 1, .scale_denominator = 1 }, reuse));
        LayoutReuseStats reuse_stats = {0};
        layout_reuse_cache_stats(reuse, &reuse_stats);
        CHECK(reuse_stats.full_resets == 0);
        layout_reuse_cache_destroy(reuse);
        unsetenv("TILEFINCH_DISABLE_CONTAINER_QUERY_LOG");
        lxb_dom_node_t *root = lxb_dom_interface_node(documents[run].html);
        const LayoutNodeBox *narrow_box = layout_box_for_node(
            &layouts[run], find_id(root, "narrow-t"));
        const LayoutNodeBox *wide_box = layout_box_for_node(
            &layouts[run], find_id(root, "wide-t"));
        CHECK(narrow_box != NULL && wide_box != NULL);
        narrow[run] = narrow_box->height;
        wide[run] = wide_box->height;
    }
    /* The queries applied: a narrow card's title is 30px tall, a wide
       one's 12px. */
    CHECK(narrow[0] == 30 && wide[0] == 12
          && narrow[1] == 30 && wide[1] == 12);
    CHECK(layouts[0].performance.resumable_passes == expected_passes
          && layouts[1].performance.resumable_passes == 2
          && container_layouts_equal(&layouts[0], &layouts[1]));
    for (size_t run = 0; run < 2; run++) {
        layout_destroy(&layouts[run]);
        stylesheet_destroy(&sheets[run]);
        document_destroy(&documents[run]);
    }
    return 0;
}

static int test_container_signature_ignores_inert_boxes(Budget *budget)
{
    size_t baseline = budget->current;
    PocDocument document = {0};
    Stylesheet sheet = {0};
    static const char page[] =
        "<!doctype html><style>.size{container:card / inline-size}"
        ".named{container-name:card}"
        "@container card (width > 100px){.child{color:blue}}"
        "@container card{.child{height:20px}}</style>"
        "<div id=size class=size><div class=child></div></div>"
        "<div id=named class=named><div class=child></div></div>"
        "<div id=ordinary></div>";
    CHECK(document_parse(&document, budget, page, sizeof(page) - 1u, 35)
          && stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *size = find_id(root, "size");
    lxb_dom_node_t *named = find_id(root, "named");
    lxb_dom_node_t *ordinary = find_id(root, "ordinary");
    CHECK(size != NULL && named != NULL && ordinary != NULL
          && style_container_layout_state_begin(&sheet, budget, 16)
          && style_container_layout_state_add(&sheet, size, 120, 30, 0, 0)
          && style_container_layout_state_add(&sheet, named, 80, 20, 0, 0));
    uint64_t initial = style_container_layout_state_signature(&sheet);
    CHECK(initial != 0 && style_container_log_begin(&sheet, budget, &sheet));
    /* Ordinary boxes are not container-query inputs and must not change
       the geometry signature used to validate a probe. */
    style_container_live_update(&sheet, ordinary, 480, 100);
    CHECK(style_container_layout_state_signature(&sheet) == initial);
    style_container_live_update(&sheet, ordinary, 480, 600);
    CHECK(style_container_layout_state_signature(&sheet) == initial);
    style_container_live_update(&sheet, size, 220, 30);
    CHECK(style_container_layout_state_signature(&sheet) != initial);
    uint64_t resized = style_container_layout_state_signature(&sheet);
    /* A named, non-size container still participates in name-only queries. */
    style_container_live_update(&sheet, named, 90, 20);
    CHECK(style_container_layout_state_signature(&sheet) != resized);
    style_container_log_end(&sheet, &sheet);
    CHECK(style_container_layout_state_begin(&sheet, budget, 16)
          && style_container_log_begin(&sheet, budget, &sheet));
    style_container_live_update(&sheet, ordinary, 480, 600);
    CHECK(style_container_layout_state_signature(&sheet) == 0);
    style_container_log_end(&sheet, &sheet);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

static int container_relayout_rescale(Budget *budget, bool units)
{
    size_t baseline = budget->current;
    PocDocument doc = {0};
    Stylesheet sheet = {0};
    LayoutDocument warm = {0}, control = {0};
    const ViewportContext viewport = { .css_width = 480, .css_height = 272,
        .device_width = 480, .device_height = 272,
        .scale_numerator = 1, .scale_denominator = 1 };
    const char *page = units
        ? "<!doctype html><style>.outer{container:card / inline-size}"
          ":root{--row:10cqw}"
          ".t{height:var(--row)} @container card (width >= 200px){.t{background:red}}"
          "</style><div id=outer class=outer style='width:240px'>"
          "<div class=t id=target></div></div>"
        : "<!doctype html><style>.outer{container:card / inline-size}"
          ".other{container:inner / inline-size;width:140px}"
          ".t{height:10px;background:blue}.t::before{content:'base'}"
          "@container card (width >= 200px){"
          " @container inner (width > 100px){.t{height:28px;background:red}"
          " .t::before{content:'matched'}}}</style>"
          "<div id=outer class=outer style='width:240px'>"
          "<div class=other><div class=t id=target></div></div></div>";
    CHECK(document_parse(&doc, budget, page, strlen(page), 41)
          && stylesheet_build(&sheet, budget, &doc, 480));
    LayoutReuseCache *reuse = layout_reuse_cache_create(budget);
    CHECK(reuse != NULL);
    layout_reuse_cache_enable_retained_matches(reuse);
    lxb_dom_node_t *root = lxb_dom_interface_node(doc.html);
    lxb_dom_node_t *outer = find_id(root, "outer"), *target = find_id(root, "target");
    CHECK(outer != NULL && target != NULL);
    CHECK(layout_build_context_reuse(&warm, budget, &doc, &sheet, NULL, NULL,
                                     &viewport, reuse)
          && sheet.container_state_complete);
    uint64_t signature = style_container_layout_state_signature(&sheet);
    layout_destroy(&warm);
    /* Rebuild twice from the same prior geometry, first with the proof,
       then with the former fallback. The DOM remains identical between
       them, including the nested named query and generated text. */
    CHECK(lxb_dom_element_set_attribute(lxb_dom_interface_element(outer),
              (const lxb_char_t *)"style", 5,
              (const lxb_char_t *)"width:260px", 11) != NULL);
    doc.content_generation++;
    layout_reuse_cache_reset(reuse);
    CHECK(layout_build_context_reuse(&warm, budget, &doc, &sheet, NULL, NULL,
                                     &viewport, reuse));
    CHECK(style_container_layout_state_signature(&sheet) != signature);
    CHECK(warm.performance.resumable_passes == (units ? 2u : 1u));
    CHECK(warm.node_container_padding_sums == NULL
          && warm.node_container_contained_heights == NULL
          && warm.node_container_padding_capacity == 0
          && !warm.retain_container_padding);
    if (units) CHECK(sheet.container_units_used);
    const LayoutNodeBox *box = layout_box_for_node(&warm, target);
    CHECK(box != NULL && box->height == (units ? 26 : 28));

    CHECK(style_container_layout_state_begin(&sheet, budget, 16)
          && style_container_layout_state_add(&sheet, outer, 240, box->height, 0, 0));
    if (!units) {
        CHECK(style_container_layout_state_add(
            &sheet, outer->first_child, 140, box->height, 0, 0));
    }
    sheet.container_state_complete = true;
    setenv("TILEFINCH_DISABLE_CONTAINER_EQUIVALENCE", "1", 1);
    bool built = layout_build_context_reuse(&control, budget, &doc, &sheet,
                                            NULL, NULL, &viewport, NULL);
    unsetenv("TILEFINCH_DISABLE_CONTAINER_EQUIVALENCE");
    CHECK(built && control.performance.resumable_passes == 2
          && container_layouts_equal(&warm, &control));
    layout_destroy(&warm);
    layout_destroy(&control);

    if (!units) {
        CHECK(lxb_dom_element_set_attribute(lxb_dom_interface_element(outer),
                  (const lxb_char_t *)"style", 5,
                  (const lxb_char_t *)"width:150px", 11) != NULL);
        doc.content_generation++;
        layout_reuse_cache_reset(reuse);
        CHECK(layout_build_context_reuse(&warm, budget, &doc, &sheet, NULL, NULL,
                                         &viewport, reuse));
        box = layout_box_for_node(&warm, target);
        CHECK(warm.performance.resumable_passes == 2
              && box != NULL && box->height == 10);
        layout_destroy(&warm);
        const char *renamed = "width:150px;container-name:changed";
        CHECK(lxb_dom_element_set_attribute(lxb_dom_interface_element(outer),
                  (const lxb_char_t *)"style", 5, (const lxb_char_t *)renamed,
                  strlen(renamed)) != NULL);
        doc.content_generation++;
        layout_reuse_cache_reset(reuse);
        CHECK(layout_build_context_reuse(&warm, budget, &doc, &sheet, NULL, NULL,
                                         &viewport, reuse)
              && warm.performance.resumable_passes == 2);
        layout_destroy(&warm);
    }
    layout_reuse_cache_destroy(reuse);
    stylesheet_destroy(&sheet);
    document_destroy(&doc);
    CHECK(budget->current == baseline);
    return 0;
}

/* A custom property set inside @container on a shared ancestor: the first
   sibling's var() lookup evaluates the query and caches the ancestor's
   value; the second sibling reads that cached value. Both styles depend on
   the container, so when the container's measured size changes the answer
   (the probe ran with the earlier, wider geometry) neither may be reused. */
static int container_variable_siblings_rescale(Budget *budget)
{
    size_t baseline = budget->current;
    PocDocument doc = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    const ViewportContext viewport = { .css_width = 480, .css_height = 272,
        .device_width = 480, .device_height = 272,
        .scale_numerator = 1, .scale_denominator = 1 };
    static const char page[] =
        "<!doctype html><style>.outer{container:card / inline-size}"
        ".t{height:var(--h,10px)}"
        "@container card (width >= 200px){.wrap{--h:28px}}</style>"
        "<div id=outer class=outer style='width:240px'><div class=wrap>"
        "<div class=t id=a></div><div class=t id=b></div>"
        "<div class=t id=c></div></div></div>";
    CHECK(document_parse(&doc, budget, page, sizeof(page) - 1u, 43)
          && stylesheet_build(&sheet, budget, &doc, 480));
    LayoutReuseCache *reuse = layout_reuse_cache_create(budget);
    CHECK(reuse != NULL);
    lxb_dom_node_t *root = lxb_dom_interface_node(doc.html);
    lxb_dom_node_t *outer = find_id(root, "outer");
    const char *ids[] = { "a", "b", "c" };
    CHECK(outer != NULL
          && layout_build_context_reuse(&layout, budget, &doc, &sheet, NULL,
                                        NULL, &viewport, reuse));
    for (size_t i = 0; i < 3; i++) {
        const LayoutNodeBox *box =
            layout_box_for_node(&layout, find_id(root, ids[i]));
        if (box == NULL || box->height != 28)
            fprintf(stderr, "container var sibling %s height %d (wide)\n",
                    ids[i], box == NULL ? -1 : box->height);
        CHECK(box != NULL && box->height == 28);
    }
    layout_destroy(&layout);
    CHECK(lxb_dom_element_set_attribute(lxb_dom_interface_element(outer),
              (const lxb_char_t *)"style", 5,
              (const lxb_char_t *)"width:150px", 11) != NULL);
    doc.content_generation++;
    layout_reuse_cache_reset(reuse);
    CHECK(layout_build_context_reuse(&layout, budget, &doc, &sheet, NULL,
                                     NULL, &viewport, reuse));
    for (size_t i = 0; i < 3; i++) {
        const LayoutNodeBox *box =
            layout_box_for_node(&layout, find_id(root, ids[i]));
        if (box == NULL || box->height != 10)
            fprintf(stderr, "container var sibling %s height %d\n", ids[i],
                    box == NULL ? -1 : box->height);
        CHECK(box != NULL && box->height == 10);
    }
    layout_destroy(&layout);
    layout_reuse_cache_destroy(reuse);
    stylesheet_destroy(&sheet);
    document_destroy(&doc);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_container_queries_one_pass(Budget *budget)
{
    size_t baseline = budget->current;
    CHECK(test_container_signature_ignores_inert_boxes(budget) == 0);
    CHECK(container_variable_siblings_rescale(budget) == 0);
    CHECK(container_relayout_rescale(budget, false) == 0);
    CHECK(container_relayout_rescale(budget, true) == 0);
#define CONTAINER_ONE_PASS_STYLE \
        "<!doctype html><style>body{margin:0}" \
        ".card{container:card / inline-size;box-sizing:border-box;" \
        "padding:4px}" \
        ".wide{width:300px}.narrow{width:120px}" \
        ".row{display:flex}.row>.card{flex:1 1 0}" \
        ".t{height:10px;background:#111}" \
        ".t::before{content:'x'}" \
        "@container card (width < 200px){.t{height:30px;background:#222}" \
        " .t::before{content:'narrow'}.p::after{content:'small'}}" \
        "@container card (width >= 200px){.t{height:12px}.x{display:none}}" \
        "</style>"
    /* Block containers, a nested one, and pseudo-elements inside the
       rules: every query is answered after its container's box is known,
       so the pass is verified and the rebuild skipped. */
    static const char blocks[] = CONTAINER_ONE_PASS_STYLE
        "<div class='card wide'><div class=t id=wide-t></div>"
        "<div class=x>wide only</div></div>"
        "<div class='card narrow'><div class=t id=narrow-t></div>"
        "<div class=x>shown</div></div>"
        "<div class='card wide'><div class='card narrow'>"
        "<div class=t></div><div class=x>inner</div></div></div>";
    CHECK(container_one_pass_compare(budget, blocks, 1) == 0);
    /* Flex items are measured (their contents styled) before the item's
       box is final: the pass cannot be verified and is rebuilt, exactly
       as before. */
    static const char flex[] = CONTAINER_ONE_PASS_STYLE
        "<div class='card wide'><div class=t id=wide-t></div></div>"
        "<div class='card narrow'><div class=t id=narrow-t></div></div>"
        "<div class=row><div class=card><div class=t></div><div class=p></div></div>"
        "<div class=card><div class=t></div><div class=p></div></div>"
        "<div class=card><div class=t></div><div class=p></div></div></div>";
    CHECK(container_one_pass_compare(budget, flex, 2) == 0);
#undef CONTAINER_ONE_PASS_STYLE
    CHECK(budget->current == baseline);
    return 0;
}

/* orientation and aspect-ratio read the container's block size, which the
   first pass cannot know while it styles the container's children: the
   measured height must reach the final layout. */
static int test_container_ratio_features_layout(Budget *budget)
{
    size_t baseline = budget->current;
    static const struct { const char *size; int t_height, u_height; } cases[] = {
        {"width:300px;height:200px", 30, 7},
        {"width:200px;height:300px", 12, 0},
        {"width:300px;height:300px", 12, 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char page[512];
        int written = snprintf(page, sizeof(page),
            "<!doctype html><style>body{margin:0}"
            "#box{container-type:size;%s}"
            "#t{height:1px}#u{height:0}"
            "@container (orientation: landscape){#t{height:30px}}"
            "@container (orientation: portrait){#t{height:12px}}"
            "@container (min-aspect-ratio: 3/2){#u{height:7px}}"
            "</style><div id=box><div id=t></div><div id=u></div></div>",
            cases[i].size);
        CHECK(written > 0 && (size_t) written < sizeof(page));
        PocDocument document = {0};
        Stylesheet sheet = {0};
        LayoutDocument layout = {0};
        CHECK(document_parse(&document, budget, page, (size_t) written, 34)
              && stylesheet_build(&sheet, budget, &document, 480)
              && stylesheet_has_container_queries(&sheet)
              && layout_build(&layout, budget, &document, &sheet,
                              NULL, NULL, 480));
        lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
        const LayoutNodeBox *t = layout_box_for_node(
            &layout, find_id(root, "t"));
        const LayoutNodeBox *u = layout_box_for_node(
            &layout, find_id(root, "u"));
        if (t == NULL || u == NULL || t->height != cases[i].t_height
            || u->height != cases[i].u_height)
            fprintf(stderr, "container %s: #t %d #u %d, want %d %d\n",
                    cases[i].size, t == NULL ? -1 : t->height,
                    u == NULL ? -1 : u->height, cases[i].t_height,
                    cases[i].u_height);
        CHECK(t != NULL && u != NULL && t->height == cases[i].t_height
              && u->height == cases[i].u_height);
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&document);
    }
    CHECK(budget->current == baseline);
    return 0;
}

/* container-type: size applies size containment: an auto block size is
   sized as if the container had no content (its min-height, or 0), so its
   block-axis queries never read the content those rules may resize. An
   explicit height, and a flex item's stretched cross size, are definite.
   Answered the same with the one-pass log and the measured rebuild. */
static int test_container_size_containment_layout(Budget *budget)
{
    size_t baseline = budget->current;
    static const struct { const char *box; const char *wrap; int t, u; }
    cases[] = {
        /* Browsers: contained height 0 -> landscape, height < 1px. */
        {"width:200px", "", 30, 7},
        {"width:200px;height:400px", "", 1, 0},
        {"width:200px;min-height:50px", "", 30, 0},
        /* Stretched to the 300px sibling: portrait. */
        {"width:200px", "display:flex", 1, 0},
    };
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) setenv("TILEFINCH_DISABLE_CONTAINER_QUERY_LOG", "1", 1);
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            char page[768];
            int written = snprintf(page, sizeof(page),
                "<!doctype html><style>body{margin:0}"
                "#wrap{%s}#side{width:20px;height:300px}"
                "#box{container-type:size;%s}#tall{height:300px}"
                "#t{height:1px}#u{height:0}"
                "@container (orientation: landscape){#t{height:30px}}"
                "@container (height < 1px){#u{height:7px}}"
                "</style><div id=wrap><div id=side></div><div id=box>"
                "<div id=tall></div><div id=t></div><div id=u></div>"
                "</div></div>", cases[i].wrap, cases[i].box);
            CHECK(written > 0 && (size_t) written < sizeof(page));
            PocDocument document = {0};
            Stylesheet sheet = {0};
            LayoutDocument layout = {0};
            CHECK(document_parse(&document, budget, page, (size_t) written, 34)
                  && stylesheet_build(&sheet, budget, &document, 480)
                  && layout_build(&layout, budget, &document, &sheet,
                                  NULL, NULL, 480));
            lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
            const LayoutNodeBox *t = layout_box_for_node(
                &layout, find_id(root, "t"));
            const LayoutNodeBox *u = layout_box_for_node(
                &layout, find_id(root, "u"));
            if (t == NULL || u == NULL || t->height != cases[i].t
                || u->height != cases[i].u)
                fprintf(stderr, "size container %s / %s pass %d: #t %d #u %d, "
                        "want %d %d\n", cases[i].box, cases[i].wrap, pass,
                        t == NULL ? -1 : t->height,
                        u == NULL ? -1 : u->height, cases[i].t, cases[i].u);
            CHECK(t != NULL && u != NULL && t->height == cases[i].t
                  && u->height == cases[i].u);
            /* A relayout starts from the recorded geometry (a stretched
               item's too) and needs no second pass. */
            LayoutDocument again = {0};
            CHECK(layout_build(&again, budget, &document, &sheet,
                               NULL, NULL, 480));
            t = layout_box_for_node(&again, find_id(root, "t"));
            u = layout_box_for_node(&again, find_id(root, "u"));
            if (again.performance.resumable_passes != 1)
                fprintf(stderr, "size container %s / %s pass %d: relayout "
                        "took %zu passes\n", cases[i].box, cases[i].wrap,
                        pass, (size_t) again.performance.resumable_passes);
            CHECK(t != NULL && u != NULL && t->height == cases[i].t
                  && u->height == cases[i].u
                  && again.performance.resumable_passes == 1);
            layout_destroy(&again);
            layout_destroy(&layout);
            stylesheet_destroy(&sheet);
            document_destroy(&document);
        }
    }
    unsetenv("TILEFINCH_DISABLE_CONTAINER_QUERY_LOG");
    CHECK(budget->current == baseline);
    return 0;
}

static int test_bounded_multicolumn_blocks(Budget *budget)
{
    size_t baseline = budget->current;
    static const char page[] =
        "<!doctype html><style>body{margin:0}"
        "#columns{width:210px;columns:2;column-gap:10px}"
        "#columns>div{height:20px;margin:0;break-inside:avoid}"
        "</style><div id=columns><div id=a></div><div id=b></div>"
        "<div id=c></div><div id=d></div></div>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 32)
          && stylesheet_build(&sheet, budget, &document, 480)
          && sheet.has_multicolumn_rules
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    const LayoutNodeBox *columns = layout_box_for_node(
        &layout, find_id(root, "columns"));
    const LayoutNodeBox *a = layout_box_for_node(&layout, find_id(root, "a"));
    const LayoutNodeBox *b = layout_box_for_node(&layout, find_id(root, "b"));
    const LayoutNodeBox *c = layout_box_for_node(&layout, find_id(root, "c"));
    const LayoutNodeBox *d = layout_box_for_node(&layout, find_id(root, "d"));
    CHECK(columns != NULL && a != NULL && b != NULL && c != NULL && d != NULL
          && a->width == 100 && b->width == 100
          && c->width == 100 && d->width == 100
          && a->x == b->x && c->x == d->x
          && c->x - a->x == 110
          && b->y - a->y == 20 && d->y - c->y == 20
          && c->y == a->y
          && columns->height == 40
          && stylesheet_supports_matches(
                 &sheet, "(column-count:2)",
                 strlen("(column-count:2)"))
          && stylesheet_supports_matches(
                 &sheet, "(break-inside:avoid)",
                 strlen("(break-inside:avoid)")));
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    static const char indivisible[] =
        "<!doctype html><style>body{margin:0}"
        "ul{margin:0;padding:0;list-style:none;width:448px;"
        "columns:90px;column-gap:24px}li{height:40px;break-inside:avoid}"
        "</style><ul id=columns><li id=a>A</li><li id=b>B</li>"
        "<li id=c>C</li><li id=d>D</li><li id=e>E</li><li>F</li>"
        "<li>G</li><li>H</li><li id=i>I</li><li>J</li><li>K</li>"
        "<li>L</li><li id=m>M</li></ul>";
    CHECK(document_parse(&document, budget, indivisible,
                         strlen(indivisible), 33)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    root = lxb_dom_interface_node(document.html);
    columns = layout_box_for_node(&layout, find_id(root, "columns"));
    a = layout_box_for_node(&layout, find_id(root, "a"));
    d = layout_box_for_node(&layout, find_id(root, "d"));
    const LayoutNodeBox *e = layout_box_for_node(
        &layout, find_id(root, "e"));
    const LayoutNodeBox *i = layout_box_for_node(
        &layout, find_id(root, "i"));
    const LayoutNodeBox *m = layout_box_for_node(
        &layout, find_id(root, "m"));
    if (!(columns && a && d && e && i && m && a->x == d->x))
        fprintf(stderr, "balanced indivisible: first=%d fourth=%d height=%d\n",
                a ? a->x : -1, d ? d->x : -1,
                columns ? columns->height : -1);
    CHECK(columns && a && d && e && i && m
          && columns->height == 160 && a->width == 94
          && a->x == d->x && d->y - a->y == 120
          && e->x - a->x == 118 && e->y == a->y
          && i->x - a->x == 236 && i->y == a->y
          && m->x - a->x == 354 && m->y == a->y);
    layout_destroy(&layout);
    size_t warmed = budget->current;
    for (size_t refused_after = 0; refused_after < 48u; refused_after++) {
        budget_inject_failure_after(budget, refused_after);
        (void) layout_build(&layout, budget, &document, &sheet,
                            NULL, NULL, 480);
        budget_clear_failure_injection(budget);
        layout_destroy(&layout);
        CHECK(budget->current == warmed);
    }
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_directional_logical_properties(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>"
        "#vertical{writing-mode:vertical-rl;direction:rtl}"
        "#logical{inline-size:41px;block-size:83px;"
        "min-inline-size:31px;max-inline-size:51px;"
        "min-block-size:73px;max-block-size:93px;"
        "margin-inline:5px 7px;margin-block:11px 13px;"
        "padding-inline:2px 3px;padding-block:4px 6px;"
        "position:absolute;inset-inline:17px 19px;"
        "inset-block:23px 29px}"
        "#late{margin-inline-start:8px;margin-left:37px;"
        "padding-block-end:9px;inset-inline-end:10px;"
        "inline-size:42px;writing-mode:vertical-lr;direction:ltr}"
        "#horizontal{direction:rtl;margin-inline:12px 14px;"
        "padding-inline-start:15px;position:absolute;"
        "inset-inline:16px 18px}"
        "#physical{margin-top:auto;margin-right:13%;margin-bottom:-17px;"
        "margin-left:19px;padding-top:2px;padding-right:3px;"
        "padding-bottom:5px;padding-left:7px}"
        "#logical-single{direction:rtl;"
        "margin-inline-start:auto;margin-inline-end:18%;"
        "margin-block-start:-19px;margin-block-end:23px;"
        "padding-inline-start:7px;padding-inline-start:-5px;"
        "padding-inline-end:var(--pad,11px);"
        "padding-block-start:13px;padding-block-end:17px}"
        "#logical-pair{writing-mode:vertical-lr;"
        "margin-inline:auto;margin-block:3px 8px;"
        "padding-inline:4px;padding-block:6px 7px}"
        "#side-border{writing-mode:vertical-rl;direction:rtl;"
        "border-top:2px solid #123456;border-right:3px dotted #234567;"
        "border-bottom:4px dashed #345678;border-left:5px solid #456789;"
        "border-bottom:bogus}"
        "#border-widths{border:1px solid;"
        "border-inline-width:5px 7px;border-block-width:11px;"
        "border-inline-end-width:var(--missing,9px);"
        "border-block-end-width:bogus;border-left-width:initial;"
        "border-top-width:13px}"
        "#side-inset{position:absolute;writing-mode:vertical-rl;direction:ltr;"
        "top:19%;right:21px;bottom:13%;left:-5px;inset-inline:auto 7%;"
        "inset-block-end:var(--offset,-17px);inset-inline-end:bogus}"
        "#cross-rule{margin-inline-start:21px}"
        "#cross-rule{writing-mode:vertical-rl}"
        "#inherit-logical{direction:unset;writing-mode:unset;"
        "margin-inline-start:24px}"
        "#initial-logical{direction:initial;writing-mode:initial;"
        "margin-inline-start:25px}"
        ":root{--safe-end:env(safe-area-inset-right)}"
        "#safe-env{position:absolute;"
        "inset-inline-end:max(0px,var(--safe-end) - 16px)}"
        "#unknown-env{position:absolute;"
        "inset-inline-start:env(tilefinch-unknown,13px)}"
        "</style><section id=vertical><div id=logical></div></section>"
        "<div id=late></div><div id=horizontal></div>"
        "<div id=physical></div><div id=logical-single></div>"
        "<div id=logical-pair></div>"
        "<div id=side-border></div><div id=border-widths></div>"
        "<div id=side-inset></div>"
        "<div id=cross-rule></div>"
        "<div id=inline style='margin-inline-start:22px;"
        "writing-mode:vertical-lr'></div>"
        "<section id=inherit-parent style='writing-mode:vertical-rl;"
        "direction:rtl'><div id=inherit-logical></div>"
        "<div id=initial-logical></div></section>"
        "<div id=safe-env></div><div id=unknown-env></div>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 443)
          && stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *vertical_node = find_id(root, "vertical");
    lxb_dom_node_t *logical_node = find_id(root, "logical");
    lxb_dom_node_t *late_node = find_id(root, "late");
    lxb_dom_node_t *horizontal_node = find_id(root, "horizontal");
    lxb_dom_node_t *physical_node = find_id(root, "physical");
    lxb_dom_node_t *logical_single_node = find_id(root, "logical-single");
    lxb_dom_node_t *logical_pair_node = find_id(root, "logical-pair");
    lxb_dom_node_t *side_border_node = find_id(root, "side-border");
    lxb_dom_node_t *border_widths_node = find_id(root, "border-widths");
    lxb_dom_node_t *side_inset_node = find_id(root, "side-inset");
    lxb_dom_node_t *cross_rule_node = find_id(root, "cross-rule");
    lxb_dom_node_t *inline_node = find_id(root, "inline");
    lxb_dom_node_t *inherit_parent_node = find_id(root, "inherit-parent");
    lxb_dom_node_t *inherit_logical_node = find_id(root, "inherit-logical");
    lxb_dom_node_t *initial_logical_node = find_id(root, "initial-logical");
    lxb_dom_node_t *safe_env_node = find_id(root, "safe-env");
    lxb_dom_node_t *unknown_env_node = find_id(root, "unknown-env");
    CHECK(vertical_node != NULL && logical_node != NULL
          && late_node != NULL && horizontal_node != NULL
          && physical_node != NULL && logical_single_node != NULL
          && logical_pair_node != NULL && side_border_node != NULL
          && border_widths_node != NULL && side_inset_node != NULL
          && cross_rule_node != NULL && inline_node != NULL
          && inherit_parent_node != NULL && inherit_logical_node != NULL
          && initial_logical_node != NULL && safe_env_node != NULL
          && unknown_env_node != NULL);

    ComputedStyle vertical = style_for_node(&sheet, vertical_node, NULL);
    ComputedStyle logical = style_for_node(
        &sheet, logical_node, &vertical);
    ComputedStyle late = style_for_node(&sheet, late_node, NULL);
    ComputedStyle horizontal = style_for_node(
        &sheet, horizontal_node, NULL);
    ComputedStyle physical = style_for_node(&sheet, physical_node, NULL);
    ComputedStyle logical_single = style_for_node(&sheet, logical_single_node, NULL);
    ComputedStyle logical_pair = style_for_node(&sheet, logical_pair_node, NULL);
    ComputedStyle side_border = style_for_node(&sheet, side_border_node, NULL);
    ComputedStyle border_widths = style_for_node(&sheet, border_widths_node, NULL);
    ComputedStyle side_inset = style_for_node(&sheet, side_inset_node, NULL);
    ComputedStyle cross_rule = style_for_node(
        &sheet, cross_rule_node, NULL);
    ComputedStyle inline_style = style_for_node(
        &sheet, inline_node, NULL);
    ComputedStyle inherit_parent = style_for_node(
        &sheet, inherit_parent_node, NULL);
    ComputedStyle inherit_logical = style_for_node(
        &sheet, inherit_logical_node, &inherit_parent);
    ComputedStyle initial_logical = style_for_node(
        &sheet, initial_logical_node, &inherit_parent);
    ComputedStyle safe_env = style_for_node(&sheet, safe_env_node, NULL);
    ComputedStyle unknown_env = style_for_node(
        &sheet, unknown_env_node, NULL);
    CHECK(computed_style_writing_mode(&logical)
              == STYLE_WRITING_VERTICAL_RL
          && computed_style_direction_rtl(&logical)
          && logical.has_width && logical.width == 83
          && logical.has_height && logical.height == 41
          && logical.min_width == 73 && logical.max_width == 93
          && logical.min_height == 31 && logical.max_height == 51
          && logical.margin.top == 7 && logical.margin.right == 11
          && logical.margin.bottom == 5 && logical.margin.left == 13
          && logical.padding.top == 3 && logical.padding.right == 4
          && logical.padding.bottom == 2 && logical.padding.left == 6
          && logical.has_top && logical.top == 19
          && logical.has_right && logical.right == 23
          && logical.has_bottom && logical.bottom == 17
          && logical.has_left && logical.left == 29);
    /* Axis selection is computed-value based, not declaration-order based.
       The later physical alias still wins its own left edge. */
    CHECK(computed_style_writing_mode(&late) == STYLE_WRITING_VERTICAL_LR
          && !computed_style_direction_rtl(&late)
          && late.has_height && late.height == 42
          && late.margin.top == 8 && late.margin.left == 37
          && late.padding.right == 9
          && late.has_bottom && late.bottom == 10);
    CHECK(computed_style_direction_rtl(&horizontal)
          && horizontal.margin.right == 12
          && horizontal.margin.left == 14
          && horizontal.padding.right == 15
          && horizontal.has_right && horizontal.right == 16
          && horizontal.has_left && horizontal.left == 18);
    CHECK(physical.margin_top_auto && physical.margin.top == 0
          && physical.margin_right_percent && physical.margin.right == 13
          && physical.margin.bottom == -17 && physical.margin.left == 19
          && physical.padding.top == 2 && physical.padding.right == 3
          && physical.padding.bottom == 5 && physical.padding.left == 7);
    CHECK(logical_single.margin_right_auto && logical_single.margin.right == 0
          && logical_single.margin_left_percent && logical_single.margin.left == 18
          && logical_single.margin.top == -19 && logical_single.margin.bottom == 23
          && logical_single.padding.right == 7 && logical_single.padding.left == 11
          && logical_single.padding.top == 13 && logical_single.padding.bottom == 17);
    CHECK(logical_pair.margin_top_auto && logical_pair.margin_bottom_auto
          && logical_pair.margin.left == 3 && logical_pair.margin.right == 8
          && logical_pair.padding.top == 4 && logical_pair.padding.bottom == 4
          && logical_pair.padding.left == 6 && logical_pair.padding.right == 7);
    CHECK(side_border.border.top == 2 && side_border.border.right == 3
          && side_border.border.bottom == 4 && side_border.border.left == 5
          && computed_style_border_line(&side_border, STYLE_BORDER_TOP)
              == STYLE_BORDER_SOLID
          && computed_style_border_line(&side_border, STYLE_BORDER_RIGHT)
              == STYLE_BORDER_DOTTED
          && computed_style_border_line(&side_border, STYLE_BORDER_BOTTOM)
              == STYLE_BORDER_DASHED
          && computed_style_border_line(&side_border, STYLE_BORDER_LEFT)
              == STYLE_BORDER_SOLID
          && stylesheet_border_color(&sheet, &side_border, STYLE_BORDER_TOP,
                                     NULL) == 0x123456
          && stylesheet_border_color(&sheet, &side_border, STYLE_BORDER_RIGHT,
                                     NULL) == 0x234567
          && stylesheet_border_color(&sheet, &side_border, STYLE_BORDER_BOTTOM,
                                     NULL) == 0x345678
          && stylesheet_border_color(&sheet, &side_border, STYLE_BORDER_LEFT,
                                     NULL) == 0x456789);
    CHECK(border_widths.border.top == 13 && border_widths.border.right == 9
          && border_widths.border.bottom == 11 && border_widths.border.left == 3);
    CHECK(!side_inset.has_top && side_inset.top == 0
          && side_inset.has_right && side_inset.right == 21
          && side_inset.has_bottom && side_inset.bottom == 7
          && side_inset.has_left && side_inset.left == -17
          && side_inset.inset_percent_mask == STYLE_INSET_BOTTOM_PERCENT);
    CHECK(computed_style_writing_mode(&cross_rule)
              == STYLE_WRITING_VERTICAL_RL
          && cross_rule.margin.top == 21
          && computed_style_writing_mode(&inline_style)
              == STYLE_WRITING_VERTICAL_LR
          && inline_style.margin.top == 22);
    CHECK(computed_style_writing_mode(&inherit_logical)
              == STYLE_WRITING_VERTICAL_RL
          && computed_style_direction_rtl(&inherit_logical)
          && inherit_logical.margin.bottom == 24
          && computed_style_writing_mode(&initial_logical)
              == STYLE_WRITING_HORIZONTAL_TB
          && !computed_style_direction_rtl(&initial_logical)
          && initial_logical.margin.left == 25);
    CHECK(safe_env.has_right && safe_env.right == 0
          && unknown_env.has_left && unknown_env.left == 13);

    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static bool bidi_cancel_prepare(void *unused, const char *phase, size_t work)
{
    (void) unused;
    (void) work;
    return strcmp(phase, "layout-prepare") != 0;
}

static int test_bidi_provisional_absence(Budget *budget)
{
    size_t baseline = budget->current;
    static const char html[] = "<style>.absent:focus-within span{direction:rtl}"
        "</style><p id=a>abc</p><p id=b>\xd7\x90 world</p>";
    PocDocument doc = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    LayoutReuseCache *reuse = layout_reuse_cache_create(budget);
    LayoutContext *ctx = budget_calloc(budget, 1, sizeof(*ctx));
    CHECK(reuse && ctx && document_parse(&doc, budget, html, sizeof(html)-1, 19)
          && stylesheet_build(&sheet, budget, &doc, 480));
    ctx->document = &doc; ctx->sheet = &sheet; ctx->reuse = reuse;
    ctx->layout = &layout; ctx->preview_y_limit = 800;
    ctx->document_bidi_text_present = true;
    layout_bidi_prepare(ctx, budget);
    CHECK(ctx->bidi_prepared && reuse->bidi_absence == NULL);
    layout_bidi_release(ctx, budget);
    layout_reuse_cache_set_extending(reuse, true);
    lxb_dom_node_t *a = find_id(lxb_dom_interface_node(doc.html), "a");
    CHECK(a != NULL);
    /* Refusing the optional memo must not disable this pass's real summary. */
    budget_inject_failure_after(budget, 1);
    layout_bidi_prepare(ctx, budget);
    budget_clear_failure_injection(budget);
    CHECK(ctx->bidi_prepared && reuse->bidi_absence == NULL);
    layout_bidi_release(ctx, budget);
    layout_bidi_prepare(ctx, budget);
    CHECK(ctx->bidi_prepared && reuse->bidi_absence != NULL);
    size_t count = ctx->bidi_rtl_ancestor_count;
    CHECK(count > 0 && count <= 32);
    lxb_dom_node_t *expected[32];
    memcpy(expected, ctx->bidi_rtl_ancestors, count * sizeof(*expected));
    layout_bidi_release(ctx, budget);
    budget_inject_failure_after(budget, 0);
    layout_bidi_prepare(ctx, budget);
    budget_clear_failure_injection(budget);
    CHECK(!ctx->bidi_prepared && ctx->bidi_rtl_ancestors == NULL);
    uint32_t visits = layout.performance.bidi_prepare_nodes;
    CHECK(visits > 0);
    layout_bidi_prepare(ctx, budget);
    CHECK(ctx->bidi_prepared && ctx->bidi_rtl_ancestor_count == count
          && layout.performance.bidi_prepare_nodes == visits);
    CHECK(layout_bidi_forget_absence(reuse) > 0
          && memcmp(expected, ctx->bidi_rtl_ancestors, count * sizeof(*expected)) == 0);
    layout_bidi_release(ctx, budget);
    layout_bidi_prepare(ctx, budget);
    layout_bidi_release(ctx, budget);
    /* A text mutation increases the RTL ancestor set; a required class
       appearing disallows reuse even when focus currently doesn't match. */
    CHECK(document_set_element_inner_html(&doc, a, "\xd7\x90", 2));
    layout_bidi_prepare(ctx, budget);
    CHECK(ctx->bidi_prepared && ctx->bidi_rtl_ancestor_count > count);
    layout_bidi_release(ctx, budget);
    /* Live script bypasses an existing memo. */
    visits = layout.performance.bidi_prepare_nodes;
    doc.script_realm_bound = true;
    layout_bidi_prepare(ctx, budget);
    CHECK(ctx->bidi_prepared && layout.performance.bidi_prepare_nodes > visits);
    layout_bidi_release(ctx, budget);
    doc.script_realm_bound = false;
    CHECK(lxb_dom_element_set_attribute(lxb_dom_interface_element(a),
        (const lxb_char_t *)"class",5,(const lxb_char_t *)"absent",6) != NULL);
    layout_bidi_prepare(ctx, budget);
    CHECK(ctx->bidi_prepared && !reuse->bidi_absence);
    layout_bidi_release(ctx, budget);
    CHECK(lxb_dom_element_set_attribute(lxb_dom_interface_element(a),
        (const lxb_char_t *)"class",5,(const lxb_char_t *)"plain",5) != NULL);
    layout_bidi_prepare(ctx, budget);
    CHECK(ctx->bidi_prepared && reuse->bidi_absence != NULL);
    layout_bidi_release(ctx, budget);
    static const char direction[] = "#a{direction:rtl}";
    CHECK(stylesheet_add_css(&sheet, direction, sizeof(direction)-1));
    layout_bidi_prepare(ctx, budget);
    CHECK(ctx->bidi_prepared && ctx->bidi_direction_change_possible
          && reuse->bidi_absence == NULL);
    layout_bidi_release(ctx, budget);
    char children[80 * 8];
    for (size_t i = 0; i < 80; i++) memcpy(children + 8*i, "<i>x</i>", 8);
    CHECK(document_set_element_inner_html(&doc, a, children, sizeof(children)));
    TilefinchPlatformServices services = {.cooperate = bidi_cancel_prepare};
    ctx->slice_started_ns = 0;
    tilefinch_platform_set_services(&services);
    layout_bidi_prepare(ctx, budget);
    tilefinch_platform_set_services(NULL);
    CHECK(ctx->cancelled && !ctx->bidi_prepared && !reuse->bidi_absence);
    budget_free(budget, ctx);
    layout_reuse_cache_destroy(reuse);
    stylesheet_destroy(&sheet);
    document_destroy(&doc);
    CHECK(budget->current == baseline);
    return 0;
}

/* Every right-to-left paragraph of a long page is reordered. The
   retained glyph and command caps were 4,096 and 1,024 for the whole
   document, so after a few paragraphs every later line fell back to
   logical order. 64 paragraphs of 40 four-letter Hebrew words need
   10,240 glyphs and at least 2,560 mapped commands. */
static int test_bidi_long_document(Budget *budget)
{
    CHECK(test_bidi_provisional_absence(budget) == 0);
    enum { PARAGRAPHS = 64, WORDS = 40 };
    static char page[PARAGRAPHS * (WORDS * 9 + 32) + 128];
    size_t used = (size_t) snprintf(page, sizeof(page),
        "<!doctype html><style>body{margin:0}</style><body>");
    for (int p = 0; p < PARAGRAPHS; p++) {
        used += (size_t) snprintf(page + used, sizeof(page) - used,
                                  "<p dir=rtl>");
        for (int w = 0; w < WORDS; w++)
            used += (size_t) snprintf(page + used, sizeof(page) - used,
                "\xd7\x90\xd7\x91\xd7\x92\xd7\x93 ");
        used += (size_t) snprintf(page + used, sizeof(page) - used, "</p>");
    }
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, used, 19)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    size_t hebrew = 0, unmapped = 0;
    const DrawCommand *last = NULL;
    for (size_t i = 0; i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        if (command->type != DRAW_TEXT || command->text_length < 2
            || (unsigned char) command->text[0] != 0xd7) continue;
        hebrew++;
        last = command;
        if (layout_bidi_command_for_index(&layout, i) == NULL) unmapped++;
    }
    if (layout.performance.bidi_paragraphs < PARAGRAPHS
        || layout.performance.bidi_limit_degradations != 0
        || hebrew == 0 || unmapped != 0 || last == NULL
        || layout.bidi_glyph_count < (size_t) PARAGRAPHS * WORDS * 4u) {
        fprintf(stderr, "long rtl document: paragraphs %llu degraded %llu "
                "hebrew commands %zu unmapped %zu glyphs %zu\n",
                (unsigned long long) layout.performance.bidi_paragraphs,
                (unsigned long long)
                    layout.performance.bidi_limit_degradations,
                hebrew, unmapped, layout.bidi_glyph_count);
        CHECK(false);
    }
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_international_line_flow(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>"
        "body{margin:0;font-size:16px}"
        "#cjk,#zwsp{display:block;width:18px}"
        "#opening{display:block;width:80px}"
        "#rtl-start,#rtl-end{display:block;width:120px;direction:rtl}"
        "#rtl-start{text-align:start}#rtl-end{text-align:end}"
        "#isolate{unicode-bidi:isolate}#plain{unicode-bidi:plaintext}"
        "#override{direction:rtl;unicode-bidi:bidi-override}"
        "#atomic{direction:rtl;width:240px}#atomic button{display:inline-block;width:48px}"
        "#caps{text-transform:uppercase}"
        "#decorated{direction:rtl}#decorated span{background:#ddd;outline:1px solid}"
        "</style>"
        "<div id=cjk>\xe6\xbc\xa2\xe5\xad\x97</div>"
        "<div id=opening>\xe3\x80\x8c\xe6\xbc\xa2\xe5\xad\x97</div>"
        "<div id=zwsp>AA\xe2\x80\x8b" "BB</div>"
        "<div id=nbsp>AA\xc2\xa0" "BB</div>"
        "<div id=rtl-start>FIRST SECOND</div>"
        "<div id=rtl-end>LEFT EDGE</div>"
        "<div id=hebrew dir=rtl>\xd7\x90\xd7\x91\xd7\x92</div>"
        "<div id=arabic dir=rtl>\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85</div>"
        "<div id=isolate dir=rtl>\xd7\x90\xd7\x91 <a href=/x>ABC 123</a> \xd7\x92</div>"
        "<div id=plain dir=auto>ABC \xd7\x90\xd7\x91</div>"
        "<div id=nested dir=rtl>\xd7\x90 <span dir=ltr>ABC (12)</span> \xd7\x91</div>"
        "<div dir=rtl>\xd7\x90 <span id=caps>abc</span></div>"
        "<div id=atomic>\xd7\x90\xd7\x91 <button id=atomic-button>GO</button> \xd7\x92\xd7\x93</div>"
        "<div id=override>ABC</div>"
        "<div id=decorated>\xd7\x90 <span>JKL</span><span>MNO</span> \xd7\x91</div>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 443)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(
              &layout, budget, &document, &sheet, NULL, NULL, 480));

    const DrawCommand *han = text_command(&layout, "\xe6\xbc\xa2");
    const DrawCommand *zi = text_command(&layout, "\xe5\xad\x97");
    const DrawCommand *opening = text_command(
        &layout, "\xe3\x80\x8c\xe6\xbc\xa2");
    const DrawCommand *aa = text_command(&layout, "AA");
    const DrawCommand *bb = text_command(&layout, "BB");
    const DrawCommand *nbsp = text_command(
        &layout, "AA\xc2\xa0" "BB");
    const DrawCommand *first = text_command(&layout, "FIRST");
    const DrawCommand *second = text_command(&layout, "SECOND");
    const DrawCommand *left = text_command(&layout, "LEFT");
    const DrawCommand *edge = text_command(&layout, "EDGE");
    const DrawCommand *hebrew = text_command(
        &layout, "\xd7\x90\xd7\x91\xd7\x92");
    const DrawCommand *arabic = text_command(
        &layout, "\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85");
    const DrawCommand *mixed_ltr = text_command(&layout, "ABC");
    const DrawCommand *caps = text_command(&layout, "abc");
    const DrawCommand *atomic_first = text_command(
        &layout, "\xd7\x90\xd7\x91");
    const DrawCommand *atomic_last = text_command(
        &layout, "\xd7\x92\xd7\x93");
    const DrawCommand *atomic_label = text_command(&layout, "GO");
    lxb_dom_node_t *hebrew_node = find_id(
        lxb_dom_interface_node(document.html), "hebrew");
    ComputedStyle hebrew_style = style_for_node(
        &sheet, hebrew_node, NULL);
    CHECK(han != NULL && zi != NULL && zi->y > han->y
          && opening != NULL && opening->text_length == 6
          && aa != NULL && bb != NULL && bb->y > aa->y
          && nbsp != NULL && nbsp->text_length == 6
          /* Each wrapped LTR run keeps its internal order while its line is
             aligned against the RTL paragraph's requested start edge. */
          && first != NULL && second != NULL && first->x > second->x
          && left != NULL && edge != NULL && left->x < edge->x
          && first->x + first->width > 100
          && left->x < 20
          && hebrew != NULL && !draw_command_text_rtl(hebrew)
          && layout.bidi_command_count != 0
          && arabic != NULL && mixed_ltr != NULL
          && caps != NULL
          && computed_style_direction_rtl(&hebrew_style));
    size_t arabic_index = (size_t) (arabic - layout.commands);
    const LayoutBidiCommand *arabic_bidi = layout_bidi_command_for_index(
        &layout, arabic_index);
    /* Lam and alef form the required ligature (FEFC, joined to the seen). */
    CHECK(arabic_bidi != NULL && arabic_bidi->glyph_count == 3);
    const LayoutBidiGlyph *arabic_glyphs =
        &layout.bidi_glyphs[arabic_bidi->glyph_start];
    CHECK(arabic_glyphs[0].codepoint == 0xfee1u
          && arabic_glyphs[1].codepoint == 0xfefcu
          && arabic_glyphs[2].codepoint == 0xfeb3u
          && arabic_glyphs[0].x_fixed < arabic_glyphs[2].x_fixed);
    size_t visual_logical = SIZE_MAX;
    int visual_caret = -1;
    CHECK(layout_bidi_visual_hit_test(
              &layout, arabic_index, arabic_glyphs[0].x_fixed,
              &visual_logical, &visual_caret)
          && visual_logical == arabic->text_length
          && visual_caret == arabic_glyphs[0].x_fixed);
    int next_visual_caret = -1;
    CHECK(layout_bidi_visual_step(
              &layout, arabic_index, visual_caret, 1,
              &visual_logical, &next_visual_caret)
          && next_visual_caret > visual_caret
          && visual_logical < arabic->text_length);
    size_t mixed_index = (size_t) (mixed_ltr - layout.commands);
    const LayoutBidiCommand *mixed_bidi = layout_bidi_command_for_index(
        &layout, mixed_index);
    CHECK(mixed_bidi != NULL && mixed_bidi->glyph_count == 3
          && layout.links != NULL);
    const LayoutBidiCommand *caps_bidi = layout_bidi_command_for_index(
        &layout, (size_t) (caps - layout.commands));
    CHECK(caps_bidi != NULL && caps_bidi->glyph_count == 3);
    const LayoutBidiGlyph *caps_glyphs =
        &layout.bidi_glyphs[caps_bidi->glyph_start];
    CHECK(caps_glyphs[0].codepoint == 'A'
          && caps_glyphs[1].codepoint == 'B'
          && caps_glyphs[2].codepoint == 'C');
    /* Inline decoration insertion happens before the containing paragraph
       is resolved. Its pending command references must move with the text. */
    static const char *const decorated_labels[] = { "JKL", "MNO" };
    for (size_t label = 0; label < 2; label++) {
        const DrawCommand *command = text_command(&layout, decorated_labels[label]);
        CHECK(command != NULL);
        const LayoutBidiCommand *mapped = layout_bidi_command_for_index(
            &layout, (size_t) (command - layout.commands));
        CHECK(mapped != NULL && mapped->glyph_count == 3);
        for (size_t glyph = 0; glyph < 3; glyph++) {
            CHECK(layout.bidi_glyphs[mapped->glyph_start + glyph].codepoint
                  == (unsigned char) decorated_labels[label][glyph]);
        }
    }
    lxb_dom_node_t *atomic_node = find_id(
        lxb_dom_interface_node(document.html), "atomic-button");
    const ControlRegion *atomic_control = NULL;
    for (size_t i = 0; i < layout.control_count; i++) {
        if (layout.controls[i].node == atomic_node) {
            atomic_control = &layout.controls[i];
            break;
        }
    }
    CHECK(atomic_first != NULL && atomic_last != NULL
          && atomic_label != NULL && atomic_control != NULL
          && atomic_last->x < atomic_control->x
          && atomic_control->x < atomic_first->x
          && atomic_label->x >= atomic_control->x
          && atomic_label->x + atomic_label->width
                 <= atomic_control->x + atomic_control->width
          && layout_control_at(
                 &layout,
                 atomic_control->x + atomic_control->width / 2,
                 atomic_control->y + atomic_control->height / 2)
                 == atomic_control);
    bool mixed_link_hit = false;
    for (size_t i = 0; i < layout.link_count; i++) {
        const LinkRegion *link = &layout.links[i];
        if (link->url_length == 2 && memcmp(link->url, "/x", 2) == 0) {
            const LinkRegion *hit = layout_link_at(
                &layout, link->x + link->width / 2,
                link->y + link->height / 2);
            mixed_link_hit = hit == link;
            break;
        }
    }
    CHECK(mixed_link_hit);
    CHECK(layout.performance.bidi_paragraphs >= 8
          && layout.performance.bidi_line_fallbacks == 0
          && layout.performance.bidi_limit_degradations == 0
          && layout.performance.bidi_peak_transient_bytes
                 <= 160u * 1024u);
    for (size_t i = 0; i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        CHECK(command->type != DRAW_TEXT
              || command->text_length != 3
              || memcmp(command->text, "\xe2\x80\x8b", 3) != 0);
    }

    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);

    /* English pages are rejected by the parser census before a block-level
       subtree scan or any paragraph scratch allocation. */
    static const char ltr_page[] =
        "<!doctype html><p>Wikipedia (2026) — ordinary Latin text.</p>";
    CHECK(document_parse(
              &document, budget, ltr_page, sizeof(ltr_page) - 1u, 444)
          && !document.bidi_text_present
          && !document.bidi_markup_present
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(
              &layout, budget, &document, &sheet, NULL, NULL, 480)
          && layout.performance.bidi_paragraphs == 0
          && layout.performance.bidi_us == 0
          && layout.performance.bidi_peak_transient_bytes == 0
          && layout.bidi_command_count == 0
          && layout.bidi_glyph_count == 0);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);

    /* ASCII still enters the paragraph pipeline when an authored HTML or
       CSS direction boundary requires it. The ordinary English gate above
       proves this uncommon scan is not paid by pages without such markup. */
    static const char markup_page[] =
        "<!doctype html><p>left <span dir=rtl>ABC 12</span> right</p>";
    CHECK(document_parse(
              &document, budget, markup_page, sizeof(markup_page) - 1u, 445)
          && !document.bidi_text_present
          && document.bidi_markup_present
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(
              &layout, budget, &document, &sheet, NULL, NULL, 480)
          && layout.performance.bidi_paragraphs != 0
          && layout.bidi_command_count != 0);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);

    static const char css_direction_page[] =
        "<!doctype html><style>span{direction:rtl;unicode-bidi:isolate}"
        "</style><p>left <span>ABC 12</span> right</p>";
    CHECK(document_parse(
              &document, budget, css_direction_page,
              sizeof(css_direction_page) - 1u, 446)
          && !document.bidi_text_present
          && !document.bidi_markup_present
          && stylesheet_build(&sheet, budget, &document, 480)
          && sheet.has_bidi_declarations
          && layout_build(
              &layout, budget, &document, &sheet, NULL, NULL, 480)
          && layout.performance.bidi_paragraphs != 0
          && layout.bidi_command_count != 0);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);

    /* dir=ltr (common on every content block of some LTR sites) cannot
       reorder text without RTL codepoints, so it is not bidi markup. */
    static const char ltr_markup_page[] =
        "<!doctype html><div dir=ltr><p dir=auto>left text</p></div>";
    CHECK(document_parse(
              &document, budget, ltr_markup_page,
              sizeof(ltr_markup_page) - 1u, 447)
          && !document.bidi_text_present
          && !document.bidi_markup_present
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(
              &layout, budget, &document, &sheet, NULL, NULL, 480)
          && layout.performance.bidi_paragraphs == 0);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);

    /* Front pages ship RTL variants of their components ([dir=rtl] .x
       {direction:rtl}) and var()-deferred flex-direction declarations.
       Neither can change direction in a document without dir="rtl", so
       the sheet still prepares bidi once and no paragraph is scanned; a
       substring test took flex-direction for direction, and more than
       eight such rules had disabled the preparation for every flow. */
    static const char variants_page[] =
        "<!doctype html><style>"
        "[dir=rtl] .a1{direction:rtl}[dir=rtl] .a2{direction:rtl}"
        "[dir=rtl] .a3{direction:rtl}[dir='rtl'] .a4{direction:rtl}"
        "[dir=\"rtl\"] .a5{direction:rtl}[dir=rtl i] .a6{direction:rtl}"
        "[ dir = rtl ] .a7{direction:rtl}body[dir=rtl] .a8{direction:rtl}"
        "[dir=rtl].a9{direction:rtl}"
        ".f1{flex-direction:var(--d1,row)}.f2{flex-direction:var(--d2,row)}"
        ".f3{color:var(--c);flex-direction:column}"
        ":not([dir=rtl]) .never{direction:rtl}"
        "</style><div class='a1 f1 f3'><p>left text</p></div>"
        "<div class=f2><p>more text</p></div>";
    CHECK(document_parse(
              &document, budget, variants_page,
              sizeof(variants_page) - 1u, 448)
          && !document.bidi_text_present
          && !document.bidi_markup_present
          && stylesheet_build(&sheet, budget, &document, 480)
          && sheet.has_bidi_declarations);
    size_t direction_rules[16];
    size_t direction_count = 0;
    /* Only the :not() rule remains a candidate without dir markup; all
       ten [dir=rtl] rules count when markup could be present. */
    CHECK(stylesheet_direction_change_rules(
              &sheet, true, direction_rules, 16, &direction_count)
          && direction_count == 1
          && stylesheet_direction_change_rules(
              &sheet, false, direction_rules, 16, &direction_count)
          && direction_count == 10
          && layout_build(
              &layout, budget, &document, &sheet, NULL, NULL, 480)
          && layout.performance.bidi_subtree_scans == 0
          && layout.performance.bidi_paragraphs == 0);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);

    /* RTL text in one paragraph must not send every other paragraph through
       the scan, yet an RTL rule that matches an element anywhere keeps the
       conservative per-paragraph scan (the second page's ASCII paragraph
       has a direction boundary), and one that matches nothing does not. */
    static const char mixed_pages[][160] = {
        "<!doctype html><p>\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d world</p>"
        "<p>left <span>ABC 12</span> right</p>",
        "<!doctype html><style>.r{direction:rtl;unicode-bidi:isolate}</style>"
        "<p>\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d world</p>"
        "<p>left <span class=r>ABC 12</span> right</p>",
        "<!doctype html><style>.missing{direction:rtl;unicode-bidi:isolate}</style>"
        "<p>\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d world</p>"
        "<p>left <span class=r>ABC 12</span> right</p>"
    };
    static const size_t mixed_paragraphs[] = { 1u, 2u, 1u };
    for (size_t at = 0; at < sizeof(mixed_pages) / sizeof(mixed_pages[0]);
         at++) {
        CHECK(document_parse(
                  &document, budget, mixed_pages[at],
                  strlen(mixed_pages[at]), 448u + (unsigned) at)
              && document.bidi_text_present
              && !document.bidi_markup_present
              && stylesheet_build(&sheet, budget, &document, 480)
              && layout_build(
                  &layout, budget, &document, &sheet, NULL, NULL, 480)
              && layout.performance.bidi_paragraphs == mixed_paragraphs[at]
              && layout.bidi_command_count != 0);
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&document);
    }

    /* Text past the analysis bound still reads from right to left where
       every strong character does. */
    char oversized_page[TEXT_BIDI_PARAGRAPH_BYTE_LIMIT + 512u];
    static const char oversized_prefix[] =
        "<!doctype html><style>p{direction:rtl}</style><p>";
    static const char oversized_suffix[] = "</p>";
    size_t oversized_used = sizeof(oversized_prefix) - 1u;
    memcpy(oversized_page, oversized_prefix, oversized_used);
    while (oversized_used + 2u + sizeof(oversized_suffix)
           < sizeof(oversized_page)) {
        oversized_page[oversized_used++] = (char) 0xd7;
        oversized_page[oversized_used++] = (char) 0x90;
    }
    memcpy(oversized_page + oversized_used, oversized_suffix,
           sizeof(oversized_suffix));
    oversized_used += sizeof(oversized_suffix) - 1u;
    CHECK(document_parse(
              &document, budget, oversized_page, oversized_used, 447)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(
              &layout, budget, &document, &sheet, NULL, NULL, 480)
          && layout.performance.bidi_limit_degradations != 0
          && layout.bidi_command_count == 0);
    for (size_t i = 0; i < layout.count; i++) {
        CHECK(layout.commands[i].type != DRAW_TEXT
              || draw_command_text_rtl(&layout.commands[i]));
    }
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* Source line breaks and tabs that collapse to a space do not end a bidi
   paragraph, kept ones do, and a long paragraph is analysed whole. */
static int test_bidi_source_white_space(Budget *budget)
{
    static const char *const pages[] = {
        "<!doctype html><p dir=rtl>\xd7\x90\xd7\x91\n\xd7\x92\xd7\x93</p>",
        "<!doctype html><p dir=rtl>\xd7\x90\xd7\x91\t\xd7\x92\xd7\x93</p>",
        "<!doctype html><p dir=rtl>\n  <b>\xd7\x90\xd7\x91</b>\r\n"
        " \xd7\x92\xd7\x93\n</p>",
        "<!doctype html><pre dir=rtl>\xd7\x90\xd7\x91\n\xd7\x92\xd7\x93"
        "</pre>",
        "<!doctype html><p dir=rtl>\xd7\x90\xd7\x91<br>\n\xd7\x92\xd7\x93",
    };
    for (size_t at = 0; at < sizeof(pages) / sizeof(pages[0]); at++) {
        PocDocument document = {0};
        Stylesheet sheet = {0};
        LayoutDocument layout = {0};
        CHECK(document_parse(&document, budget, pages[at], strlen(pages[at]),
                             21u + (unsigned) at)
              && stylesheet_build(&sheet, budget, &document, 480)
              && layout_build(&layout, budget, &document, &sheet, NULL, NULL,
                              480)
              && layout.performance.bidi_limit_degradations == 0);
        int first = 0, second = 0, first_y = 0, second_y = 0, found = 0;
        for (size_t i = 0; i < layout.bidi_glyph_count; i++) {
            const LayoutBidiGlyph *glyph = &layout.bidi_glyphs[i];
            if (glyph->codepoint == 0x5d0u) first = glyph->x_fixed, found++;
            if (glyph->codepoint == 0x5d3u) second = glyph->x_fixed, found++;
            CHECK(glyph->codepoint != '\n' && glyph->codepoint != '\t');
        }
        for (size_t i = 0; i < layout.count; i++) {
            const DrawCommand *command = &layout.commands[i];
            if (command->type != DRAW_TEXT || command->text_length < 2)
                continue;
            if (!memcmp(command->text, "\xd7\x90", 2)) first_y = command->y;
            if (!memcmp(command->text, "\xd7\x92", 2)
                || !memcmp(command->text, "\xd7\x90\xd7\x91 ", 5))
                second_y = command->y;
        }
        CHECK(found == 2);
        if (at < 3) CHECK(first > second && first_y == second_y);
        else CHECK(second_y > first_y);
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&document);
    }
    enum { WORDS = 2000 };
    static char page[WORDS * 9 + 64];
    size_t used = (size_t) snprintf(page, sizeof(page),
                                    "<!doctype html><p dir=rtl>");
    for (int w = 0; w < WORDS; w++)
        used += (size_t) snprintf(page + used, sizeof(page) - used,
                                  "\xd7\x90\xd7\x91\xd7\x92\xd7\x93\n");
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, used, 29)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet, NULL, NULL, 480)
          && layout.performance.bidi_limit_degradations == 0
          && layout.bidi_glyph_count >= (size_t) WORDS * 4u);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* Only a direction or bidi override that can reorder LTR text sends a
   page's paragraphs through the bidi scan. A var()-deferred declaration
   block that declares `direction:ltr`, or a style attribute naming
   `flex-direction`, had marked every paragraph of a page with one RTL word
   for the scan, which resolved the style of each inline descendant. */
static size_t bidi_page_scans(Budget *budget, const char *page,
                              unsigned seed, size_t *paragraphs)
{
    PocDocument document;
    Stylesheet sheet;
    LayoutDocument layout;
    size_t scans = SIZE_MAX;
    if (document_parse(&document, budget, page, strlen(page), seed)) {
        if (stylesheet_build(&sheet, budget, &document, 480)) {
            if (layout_build(&layout, budget, &document, &sheet, NULL, NULL,
                             480)) {
                scans = layout.performance.bidi_subtree_scans;
                if (paragraphs != NULL)
                    *paragraphs = layout.performance.bidi_paragraphs;
                layout_destroy(&layout);
            }
            stylesheet_destroy(&sheet);
        }
        document_destroy(&document);
    }
    return scans;
}

static int test_bidi_direction_change_values(Budget *budget)
{
    static const struct {
        const char *text;
        bool changes;
    } declarations[] = {
        { "direction:ltr", false },
        { "color:var(--c); direction : LTR !important", false },
        { "direction:inherit;unicode-bidi:isolate", false },
        { "{unicode-bidi:plaintext}", false },
        { "display:flex;flex-direction:row-reverse", false },
        { "--direction:rtl", false },
        { "direction:rtl", true },
        { "direction:ltr;direction:rtl", true },
        { "direction:var(--dir)", true },
        { "direction:/**/ltr", true },
        { "unicode-bidi:bidi-override", true },
        { "unicode-bidi: isolate-override !important", true },
        { "unicode-bidi:var(--u, normal)", true },
        { "& .x{direction:rtl}", true },
    };
    for (size_t i = 0; i < sizeof(declarations) / sizeof(declarations[0]);
         i++) {
        const char *text = declarations[i].text;
        if (style_declarations_may_change_direction(text, strlen(text))
            != declarations[i].changes) {
            fprintf(stderr, "direction change misread: %s\n", text);
            return 1;
        }
    }


    /* One RTL word puts its own formatting contexts through the scan. The
       LTR-only pages below must not add any. */
#define BIDI_RTL_PARAGRAPH "<p>\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d world</p>"
#define BIDI_LTR_BLOCKS "<p>left one</p><p>left <b>two</b></p>" \
    "<p>left three</p></div>"
    static const char control[] =
        "<!doctype html><body>" BIDI_RTL_PARAGRAPH
        "<div class=d>" BIDI_LTR_BLOCKS;
    size_t control_scans = bidi_page_scans(budget, control, 460, NULL);
    CHECK(control_scans != SIZE_MAX && control_scans != 0);
    static const char *const inert_pages[] = {
        "<!doctype html><style>.d{color:var(--c,#111);direction:ltr}"
        "</style><body>" BIDI_RTL_PARAGRAPH "<div class=d>" BIDI_LTR_BLOCKS,
        "<!doctype html><style>.d{margin:var(--m,0);unicode-bidi:isolate}"
        "</style><body>" BIDI_RTL_PARAGRAPH "<div class=d>" BIDI_LTR_BLOCKS,
        "<!doctype html><body>" BIDI_RTL_PARAGRAPH
        "<div class=d style='display:flex;flex-direction:column'>"
        BIDI_LTR_BLOCKS,
        "<!doctype html><body>" BIDI_RTL_PARAGRAPH
        "<div class=d style='direction:ltr'>" BIDI_LTR_BLOCKS,
    };
    int failures = 0;
    for (size_t i = 0; i < sizeof(inert_pages) / sizeof(inert_pages[0]);
         i++) {
        size_t scans = bidi_page_scans(budget, inert_pages[i],
                                       461u + (unsigned) i, NULL);
        if (scans != control_scans) {
            fprintf(stderr, "inert direction page %zu: %zu scans, %zu "
                    "expected\n", i, scans, control_scans);
            failures++;
        }
    }
    CHECK(failures == 0);

    /* A deferred or inline RTL direction still reaches the paragraph it
       reorders, as does a var() whose value is unknown until resolution. */
    static const char *const rtl_pages[] = {
        "<!doctype html><style>.r{color:var(--c,#111);direction:rtl;"
        "unicode-bidi:isolate}</style><body>" BIDI_RTL_PARAGRAPH
        "<p>left <span class=r>ABC 12</span> right</p>",
        "<!doctype html><style>.r{--d:rtl;direction:var(--d);"
        "unicode-bidi:isolate}</style><body>" BIDI_RTL_PARAGRAPH
        "<p>left <span class=r>ABC 12</span> right</p>",
        "<!doctype html><body>" BIDI_RTL_PARAGRAPH
        "<p>left <span style='direction:rtl;unicode-bidi:isolate'>ABC 12"
        "</span> right</p>",
    };
    for (size_t i = 0; i < sizeof(rtl_pages) / sizeof(rtl_pages[0]); i++) {
        size_t paragraphs = 0;
        size_t scans = bidi_page_scans(budget, rtl_pages[i],
                                       470u + (unsigned) i, &paragraphs);
        if (scans == SIZE_MAX || paragraphs != 2) {
            fprintf(stderr, "rtl direction page %zu: %zu paragraphs\n", i,
                    paragraphs);
            return 1;
        }
    }
#undef BIDI_LTR_BLOCKS
#undef BIDI_RTL_PARAGRAPH
    CHECK(budget->current == 0);
    return 0;
}

/* Every painted copy of an Arabic word in a form control: meem, then the
   lam-alef ligature, then the first letter's initial form, left to right. */
#define CONTROL_WORD_TAIL "\xd9\x84\xd8\xa7\xd9\x85"
static int check_control_word(const LayoutDocument *layout, const char *word,
                              uint32_t initial_form, size_t wanted_copies)
{
    size_t length = strlen(word), copies = 0;
    for (size_t at = 0; at < layout->count; at++) {
        const DrawCommand *command = &layout->commands[at];
        if (command->type != DRAW_TEXT || command->text_length != length
            || memcmp(command->text, word, length) != 0) continue;
        copies++;
        const LayoutBidiCommand *bidi = layout_bidi_command_for_index(layout, at);
        CHECK(bidi != NULL && bidi->glyph_count == 3);
        const LayoutBidiGlyph *glyphs = &layout->bidi_glyphs[bidi->glyph_start];
        CHECK(glyphs[0].codepoint == 0xfee1u && glyphs[1].codepoint == 0xfefcu
              && glyphs[2].codepoint == initial_form
              && glyphs[0].x_fixed == draw_command_text_x_fixed(command)
              && glyphs[0].x_fixed < glyphs[1].x_fixed
              && glyphs[1].x_fixed < glyphs[2].x_fixed);
    }
    CHECK(copies == wanted_copies);
    return 0;
}

static int test_control_text_visual_order(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>"
        "input,textarea{width:200px;border:0;padding:0;margin:0}"
        "#block{display:block;text-shadow:1px 1px #000}"
        "</style>"
        "<div><input id=placeholder placeholder=\"\xd8\xb3" CONTROL_WORD_TAIL "\"></div>"
        "<div><input id=value value=\"\xd8\xa8" CONTROL_WORD_TAIL "\"></div>"
        "<div><textarea id=area>\xd8\xaa" CONTROL_WORD_TAIL "</textarea></div>"
        "<div><input id=submit type=submit value=\"\xd9\x86" CONTROL_WORD_TAIL "\"></div>"
        "<div><input id=block placeholder=\"\xd9\x8a" CONTROL_WORD_TAIL "\"></div>"
        "<div style=text-align:right><input placeholder=\"\xd9\x81" CONTROL_WORD_TAIL "\"></div>"
        /* The control's entry lands before the line's lower commands. */
        "<p>\xd8\xac" CONTROL_WORD_TAIL " <input placeholder=\"\xd9\x83" CONTROL_WORD_TAIL "\"> "
        "\xd8\xad" CONTROL_WORD_TAIL "</p>"
        "<div dir=rtl style=width:300px>\xd9\x82" CONTROL_WORD_TAIL " "
        "<input placeholder=\"\xd9\x87" CONTROL_WORD_TAIL "\"></div>"
        /* A right-to-left inline fragment mirrors what it holds. */
        "<p>abc <span dir=rtl><input placeholder=\"\xd8\xb5" CONTROL_WORD_TAIL "\"></span> def</p>"
        /* These paint their text as ordinary child content. */
        "<div><select><option>\xd8\xb8" CONTROL_WORD_TAIL "</option></select></div>"
        "<div><button>\xd8\xae" CONTROL_WORD_TAIL "</button></div>"
        "<div contenteditable>\xd8\xb4" CONTROL_WORD_TAIL "</div>"
        "<div><input id=hebrew placeholder=\"\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d\"></div>"
        "<div><input id=mixed placeholder=\"\xd8\xb9" CONTROL_WORD_TAIL " YouTube\"></div>"
        "<div dir=rtl><input id=rtl placeholder=\"\xd8\xba" CONTROL_WORD_TAIL " YouTube\"></div>"
        "<div><input id=latin placeholder=\"Search\"></div>"
        "<div><input type=password value=\"\xd8\xb6" CONTROL_WORD_TAIL "\"></div>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 443)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet, NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);

    CHECK(check_control_word(&layout, "\xd8\xb3" CONTROL_WORD_TAIL, 0xfeb3u, 1) == 0);
    CHECK(check_control_word(&layout, "\xd8\xa8" CONTROL_WORD_TAIL, 0xfe91u, 1) == 0);
    CHECK(check_control_word(&layout, "\xd8\xaa" CONTROL_WORD_TAIL, 0xfe97u, 1) == 0);
    CHECK(check_control_word(&layout, "\xd9\x86" CONTROL_WORD_TAIL, 0xfee7u, 1) == 0);
    /* The block arm paints a shadow copy first, as its own command. */
    CHECK(check_control_word(&layout, "\xd9\x8a" CONTROL_WORD_TAIL, 0xfef3u, 2) == 0);
    /* A line aligned after the pass moves the glyphs with the command. */
    CHECK(check_control_word(&layout, "\xd9\x81" CONTROL_WORD_TAIL, 0xfed3u, 1) == 0);
    CHECK(check_control_word(&layout, "\xd8\xac" CONTROL_WORD_TAIL, 0xfe9fu, 1) == 0);
    CHECK(check_control_word(&layout, "\xd9\x83" CONTROL_WORD_TAIL, 0xfedbu, 1) == 0);
    CHECK(check_control_word(&layout, "\xd8\xad" CONTROL_WORD_TAIL, 0xfea3u, 1) == 0);
    CHECK(check_control_word(&layout, "\xd9\x82" CONTROL_WORD_TAIL, 0xfed7u, 1) == 0);
    CHECK(check_control_word(&layout, "\xd9\x87" CONTROL_WORD_TAIL, 0xfeebu, 1) == 0);
    CHECK(check_control_word(&layout, "\xd8\xb5" CONTROL_WORD_TAIL, 0xfebbu, 1) == 0);
    CHECK(check_control_word(&layout, "\xd8\xb8" CONTROL_WORD_TAIL, 0xfec7u, 1) == 0);
    CHECK(check_control_word(&layout, "\xd8\xae" CONTROL_WORD_TAIL, 0xfea7u, 1) == 0);
    CHECK(check_control_word(&layout, "\xd8\xb4" CONTROL_WORD_TAIL, 0xfeb7u, 1) == 0);
    for (size_t at = 1; at < layout.bidi_command_count; at++)
        CHECK(layout.bidi_commands[at - 1].command_index
              < layout.bidi_commands[at].command_index);

    /* Hebrew has no joining, so only the order shows. */
    const DrawCommand *hebrew = text_command(
        &layout, "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d");
    CHECK(hebrew != NULL);
    const LayoutBidiCommand *hebrew_bidi = layout_bidi_command_for_index(
        &layout, (size_t) (hebrew - layout.commands));
    CHECK(hebrew_bidi != NULL && hebrew_bidi->glyph_count == 4);
    const LayoutBidiGlyph *hebrew_glyphs =
        &layout.bidi_glyphs[hebrew_bidi->glyph_start];
    CHECK(hebrew_glyphs[0].codepoint == 0x05ddu
          && hebrew_glyphs[3].codepoint == 0x05e9u
          && hebrew_glyphs[0].x_fixed < hebrew_glyphs[3].x_fixed);

    /* Its own direction decides the order of mixed text and the edge it sits
       against: Arabic first from the left in a left-to-right control, and in
       a right-to-left one the Latin word on the left, ending at the box. */
    const DrawCommand *mixed = text_command(
        &layout, "\xd8\xb9" CONTROL_WORD_TAIL " YouTube");
    const LayoutNodeBox *mixed_box = layout_box_for_node(&layout, find_id(root, "mixed"));
    CHECK(mixed != NULL && mixed_box != NULL && mixed->x == mixed_box->x);
    const LayoutBidiCommand *mixed_bidi = layout_bidi_command_for_index(
        &layout, (size_t) (mixed - layout.commands));
    CHECK(mixed_bidi != NULL && mixed_bidi->glyph_count == 11);
    const LayoutBidiGlyph *mixed_glyphs = &layout.bidi_glyphs[mixed_bidi->glyph_start];
    CHECK(mixed_glyphs[0].codepoint == 0xfee1u && mixed_glyphs[10].codepoint == 'e');
    const DrawCommand *rtl = text_command(
        &layout, "\xd8\xba" CONTROL_WORD_TAIL " YouTube");
    const LayoutNodeBox *rtl_box = layout_box_for_node(&layout, find_id(root, "rtl"));
    CHECK(rtl != NULL && rtl_box != NULL && rtl->width < rtl_box->width
          && rtl->x + rtl->width == rtl_box->x + rtl_box->width);
    const LayoutBidiCommand *rtl_bidi = layout_bidi_command_for_index(
        &layout, (size_t) (rtl - layout.commands));
    CHECK(rtl_bidi != NULL && rtl_bidi->glyph_count == 11);
    const LayoutBidiGlyph *rtl_glyphs = &layout.bidi_glyphs[rtl_bidi->glyph_start];
    CHECK(rtl_glyphs[0].codepoint == 'Y' && rtl_glyphs[10].codepoint == 0xfecfu
          && rtl_glyphs[0].x_fixed == draw_command_text_x_fixed(rtl));

    /* Latin keeps the plain path and its whole box; a password stays masked. */
    const DrawCommand *latin = text_command(&layout, "Search");
    CHECK(latin != NULL && latin->width == 200
          && layout_bidi_command_for_index(
                 &layout, (size_t) (latin - layout.commands)) == NULL);
    const DrawCommand *mask = text_command(
        &layout, "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2");
    CHECK(mask != NULL
          && layout_bidi_command_for_index(
                 &layout, (size_t) (mask - layout.commands)) == NULL);

    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);

    /* A paragraph over the analysis bound gets no flow, so its right-to-left lines
       mirror instead of resolving, and the control's glyphs must follow. */
    static char degraded[65536];
    size_t used = (size_t) snprintf(degraded, sizeof(degraded),
        "<!doctype html><div dir=rtl>");
    for (size_t span = 0; span < 600; span++)
        used += (size_t) snprintf(degraded + used, sizeof(degraded) - used,
            "<span>aaaaaaaaaaaaaaa aaaaaaaaaaaaaaa aaaaaaaaaaaaaaa "
            "aaaaaaaaaaaa </span>");
    snprintf(degraded + used, sizeof(degraded) - used,
             "<input placeholder=\"\xd8\xb7" CONTROL_WORD_TAIL "\"></div>");
    CHECK(document_parse(&document, budget, degraded, strlen(degraded), 443)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet, NULL, NULL, 480)
          && layout.performance.bidi_limit_degradations != 0);
    CHECK(check_control_word(&layout, "\xd8\xb7" CONTROL_WORD_TAIL, 0xfec3u, 1) == 0);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* The first text command whose text starts with `prefix`. */
static const DrawCommand *bidi_translate_text_command(
    const LayoutDocument *layout, const char *prefix)
{
    size_t length = strlen(prefix);
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_TEXT && command->text_length >= length
            && memcmp(command->text, prefix, length) == 0) return command;
    }
    return NULL;
}

/* Visual-order glyphs carry absolute x. A caller that moves a laid-out
   subtree sideways (flex cross alignment, row-reverse, column wrapping,
   multicolumn placement, a positioned item's static position) must move
   them with the command, or the text paints where the subtree was. */
static int test_bidi_glyphs_follow_subtree_translation(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0}"
        ".box{width:400px}.item{width:120px}"
        "</style>"
        /* Moved after layout by translate_node_subtree. */
        "<div class=box style=display:flex;flex-direction:column;align-items:center>"
        "<div id=cross-center class=item>\xd8\xa8" CONTROL_WORD_TAIL "</div></div>"
        "<div class=box style=display:flex;flex-direction:column;align-items:flex-end>"
        "<div id=cross-end class=item>\xd8\xaa" CONTROL_WORD_TAIL "</div></div>"
        "<div class=box style=display:flex;flex-direction:column;align-items:center>"
        "<div id=cross-mixed class=item>abc \xd8\xab" CONTROL_WORD_TAIL " def</div></div>"
        "<div class=box style=display:flex;flex-direction:row-reverse>"
        "<div id=row-reverse class=item>\xd8\xac" CONTROL_WORD_TAIL "</div></div>"
        "<div class=box style=display:flex;flex-direction:column;flex-wrap:wrap;height:24px>"
        "<div class=item>x</div>"
        "<div id=column-wrap class=item>\xd8\xad" CONTROL_WORD_TAIL "</div></div>"
        "<div class=box style=columns:2;column-gap:0>"
        "<div>x</div><div id=multicolumn>\xd8\xae" CONTROL_WORD_TAIL "</div></div>"
        "<div class=box style=display:flex;justify-content:center;position:relative;height:30px>"
        "<div id=positioned style=position:absolute>\xd8\xb3" CONTROL_WORD_TAIL "</div></div>"
        "<div class=box style=display:flex;flex-direction:column;align-items:center>"
        "<div id=cross-hebrew class=item>\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d</div></div>"
        "<div class=box style=display:flex;flex-direction:column;align-items:center>"
        "<div id=cross-rtl class=item dir=rtl>\xd8\xb4" CONTROL_WORD_TAIL " abc</div></div>"
        /* Latin text in a right-to-left element is visually ordered too. */
        "<div class=box style=display:flex;flex-direction:column;align-items:center>"
        "<div id=cross-rtl-latin class=item dir=rtl>Plain words</div></div>"
        /* A fixed descendant keeps its viewport place, glyphs included. */
        "<div class=box style=display:flex;flex-direction:column;align-items:center>"
        "<div class=item>x<div id=fixed style=position:fixed;top:200px;left:0>"
        "\xd8\xb9" CONTROL_WORD_TAIL "</div></div></div>"
        /* Placed at their final x while laid out. */
        "<div class=box style=display:flex;justify-content:center>"
        "<div id=main-center class=item>\xd8\xb5" CONTROL_WORD_TAIL "</div></div>"
        "<div class=box style=display:grid;grid-template-columns:400px>"
        "<div id=grid-center class=item style=justify-self:center>\xd8\xb6" CONTROL_WORD_TAIL "</div></div>"
        "<div class=box><div id=auto-margin class=item style='margin:0 auto'>"
        "\xd8\xb7" CONTROL_WORD_TAIL "</div></div>"
        "<div class=box style=text-align:center>"
        "<div id=text-center>\xd8\xb8" CONTROL_WORD_TAIL "</div></div>";
    static const struct {
        const char *id;
        const char *word;
    } cases[] = {
        {"cross-center", "\xd8\xa8" CONTROL_WORD_TAIL},
        {"cross-end", "\xd8\xaa" CONTROL_WORD_TAIL},
        {"cross-mixed", "\xd8\xab" CONTROL_WORD_TAIL},
        {"row-reverse", "\xd8\xac" CONTROL_WORD_TAIL},
        {"column-wrap", "\xd8\xad" CONTROL_WORD_TAIL},
        {"multicolumn", "\xd8\xae" CONTROL_WORD_TAIL},
        {"positioned", "\xd8\xb3" CONTROL_WORD_TAIL},
        {"cross-hebrew", "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d"},
        {"cross-rtl", "\xd8\xb4" CONTROL_WORD_TAIL},
        {"cross-rtl-latin", "Plain"},
        {"fixed", "\xd8\xb9" CONTROL_WORD_TAIL},
        {"main-center", "\xd8\xb5" CONTROL_WORD_TAIL},
        {"grid-center", "\xd8\xb6" CONTROL_WORD_TAIL},
        {"auto-margin", "\xd8\xb7" CONTROL_WORD_TAIL},
        {"text-center", "\xd8\xb8" CONTROL_WORD_TAIL},
    };
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 443)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet, NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    int failures = 0;
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        const LayoutNodeBox *box = layout_box_for_node(
            &layout, find_id(root, cases[c].id));
        const DrawCommand *command = bidi_translate_text_command(
            &layout, cases[c].word);
        const LayoutBidiCommand *bidi = command == NULL ? NULL
            : layout_bidi_command_for_index(
                  &layout, (size_t) (command - layout.commands));
        if (box == NULL || command == NULL || bidi == NULL
            || bidi->glyph_count == 0) {
            fprintf(stderr, "bidi translate %s: box=%d command=%d bidi=%d\n",
                    cases[c].id, box != NULL, command != NULL, bidi != NULL);
            failures++;
            continue;
        }
        const LayoutBidiGlyph *glyphs = &layout.bidi_glyphs[bidi->glyph_start];
        int left = INT_MAX, right = INT_MIN;
        for (size_t g = 0; g < bidi->glyph_count; g++) {
            if (glyphs[g].x_fixed < left) left = glyphs[g].x_fixed;
            int end = glyphs[g].x_fixed + glyphs[g].advance_fixed;
            if (end > right) right = end;
        }
        int text_x = draw_command_text_x_fixed(command);
        bool inside = left >= box->x * 64
                      && right <= (box->x + box->width) * 64;
        if (left != text_x || !inside) {
            fprintf(stderr,
                    "bidi translate %s: box x=%d w=%d command x=%d "
                    "glyphs %d..%d (px %d..%d)\n",
                    cases[c].id, box->x, box->width, command->x,
                    left, right, left / 64, right / 64);
            failures++;
        }
    }
    CHECK(failures == 0);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_text_run_scan_reuse(Budget *budget)
{
    static const struct {
        const char *text;
        bool keep, hyphens_none;
        size_t expected;
        bool discard;
    } cases[] = {
        {"ASCII words", false, false, 5, false},
        {"abc\xe4\xb8\xad", false, false, 3, false},
        {"abc\xe4\xb8\xad", true, false, 6, false},
        {"\xe4\xb8\xad" "abc", false, false, 3, false},
        {"\xe4\xb8\xad" "abc", true, false, 6, false},
        {"\xe3\x80\x88" "AB", false, false, 4, false},
        {"\xe4\xb8\xad\xef\xbc\x89" "A", false, false, 6, false},
        {"a\xcc\x81" "b", false, false, 4, false},
        {"\xe2\x80\x8b" "abc", false, false, 3, true},
        {"\xc2\xad" "abc", false, false, 2, true},
        {"\xc2\xad" "abc", false, true, 5, false},
        {"abc\xe2", false, false, 4, false},
        {"\xe2" "abc", false, false, 4, false},
        {"abc\xd7\x90", false, false, 5, false}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        bool discard = false;
        size_t got = utf8_line_segment_length(cases[i].text, strlen(cases[i].text),
            cases[i].keep, cases[i].hyphens_none, &discard);
        if (got != cases[i].expected || discard != cases[i].discard)
            fprintf(stderr, "segment case %zu: length=%zu discard=%d\n", i, got, discard);
        CHECK(got == cases[i].expected && discard == cases[i].discard);
    }
    FontSet fonts = {0};
    CHECK(font_set_load_selected(&fonts, budget, TILEFINCH_TEST_SANS_FONT,
        NULL, NULL, NULL, NULL, NULL, NULL, 4 * MIB, FONT_SET_FACE_SANS));
    static const char *runs[] = {"AVATAR", "a\xcc\x81", "\xe2\x80\x8b",
        "\xd7\x90\xd7\x91", "bad\xff", ""};
    for (size_t i = 0; i < sizeof(runs) / sizeof(runs[0]); i++) {
        size_t length = strlen(runs[i]);
        for (int kerning = 0; kerning < 2; kerning++) {
            int raw = font_text_width_for_family_at_size_fixed_mode(
                &fonts.sans, FONT_SANS, runs[i], length, 16 * 64 + 32,
                false, false, kerning);
            CHECK(raw >= 0 && measured_text_width_fixed_mode(&fonts.sans,
                FONT_SANS, runs[i], length, 16 * 64 + 32, false, false,
                2, 0, kerning) == raw);
        }
    }
    int raw = font_text_width_for_family_at_size_fixed_mode(&fonts.sans,
        FONT_SANS, "AAAA", 4, 16 * 64, false, false, true);
    CHECK(raw > 0 && measured_text_width_fixed_mode(&fonts.sans, FONT_SANS,
        "AAAA", 4, 16 * 64, false, false, 2, -100 * 64, true) == raw / 4);
    CHECK(measured_text_width_fixed_mode(&fonts.sans, FONT_SANS,
        "AAAA", 4, 16 * 64, false, false, 2, 2 * 64, true) == raw + 3 * 2 * 64);
    CHECK(measured_text_width_fixed_mode(NULL, FONT_SANS, "AAAA", 4,
        16 * 64, false, false, 2, 0, true) == 4 * 6 * 2 * 64);
    static const char html[] = "<!doctype html><body><p>ASCII words wrap safely</p>"
        "<p dir=rtl>ASCII words still honor authored direction</p></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, html, sizeof(html) - 1, 31)
        && stylesheet_build(&sheet, budget, &document, 480)
        && layout_build(&layout, budget, &document, &sheet, &fonts, NULL, 480)
        && layout.performance.ascii_text_segments >= 4);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    font_set_destroy(&fonts);
    CHECK(budget->current == 0);
    return 0;
}

static int test_font_publication_style_reuse(Budget *budget)
{
    static const char page[] = "<!doctype html><style>"
        "#plain{color:#123456;width:50px}"
        "#metric{font:20px Georgia;width:20ch}"
        "#child{width:inherit}</style><body><div id=plain>Plain</div>"
        "<div id=metric><span id=child>Metric</span></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    FontSet fonts = {0};
    CHECK(document_parse(&document, budget, page, sizeof(page) - 1, 17)
          && stylesheet_build(&sheet, budget, &document, 480));
    LayoutReuseCache *cache = layout_reuse_cache_create(budget);
    CHECK(cache != NULL);
    layout_reuse_cache_prepare(cache, &sheet, &fonts, NULL, 480);
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *plain = find_id(root, "plain");
    lxb_dom_node_t *metric = find_id(root, "metric");
    lxb_dom_node_t *child = find_id(root, "child");
    ComputedStyle parent = layout_initial_root_style(), a, b, c, fresh;
    CHECK(plain != NULL && metric != NULL && child != NULL);
    CHECK(!layout_reuse_cache_resolve_style(cache, &sheet, &fonts, plain, &parent, &a));
    CHECK(!layout_reuse_cache_resolve_style(cache, &sheet, &fonts, metric, &parent, &b));
    CHECK(!layout_reuse_cache_resolve_style(cache, &sheet, &fonts, child, &b, &c));
    int old_width = b.width;
    CHECK(font_set_load_selected(&fonts, budget,
        TILEFINCH_TEST_SANS_FONT, TILEFINCH_TEST_SERIF_FONT,
        NULL, NULL, NULL, NULL, NULL, 4 * MIB, FONT_SET_FACE_SERIF));
    layout_reuse_cache_begin_font_publication(cache);
    CHECK(layout_reuse_cache_resolve_style(cache, &sheet, &fonts, plain, &parent, &fresh)
          && memcmp(&a, &fresh, sizeof(a)) == 0);
    CHECK(!layout_reuse_cache_resolve_style(cache, &sheet, &fonts, metric, &parent, &b)
          && b.width != old_width);
    CHECK(!layout_reuse_cache_resolve_style(cache, &sheet, &fonts, child, &b, &c));
    (void) layout_reuse_cache_resolve_style(NULL, &sheet, &fonts, child, &b, &fresh);
    CHECK(memcmp(&c, &fresh, sizeof(c)) == 0);
    (void) layout_reuse_cache_resolve_style(NULL, &sheet, &fonts, metric, &parent, &fresh);
    CHECK(memcmp(&b, &fresh, sizeof(b)) == 0);
    layout_reuse_cache_end_font_publication(cache);
    layout_reuse_cache_destroy(cache);
    font_set_destroy(&fonts);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_font_publication_preserves_retained_tail(Budget *budget)
{
    char html[20000];
    size_t used = (size_t) snprintf(html, sizeof(html), "<!doctype html><body>");
    for (size_t i = 0; i < LAYOUT_REUSE_STYLE_CAPACITY + 256u; i++) {
        CHECK(used + 8u < sizeof(html));
        memcpy(html + used, "<p>x</p>", 8u);
        used += 8u;
    }
    PocDocument document = {0};
    Stylesheet sheet = {0};
    CHECK(document_parse(&document, budget, html, used, 31)
          && stylesheet_build(&sheet, budget, &document, 480));
    LayoutReuseCache *cache = layout_reuse_cache_create(budget);
    CHECK(cache != NULL);
    layout_reuse_cache_prepare(cache, &sheet, NULL, NULL, 480);
    lxb_dom_node_t *body = lxb_dom_interface_node(document.html->body);
    ComputedStyle parent = layout_initial_root_style(), result;
    for (lxb_dom_node_t *node = body->first_child; node != NULL; node = node->next)
        (void) layout_reuse_cache_resolve_style(cache, &sheet, NULL, node, &parent, &result);
    CHECK(body->last_child != NULL && layout_reuse_cache_resolve_style(
        cache, &sheet, NULL, body->last_child, &parent, &result));
    layout_reuse_cache_begin_font_publication(cache);
    bool tail_hit = false;
    for (lxb_dom_node_t *node = body->first_child; node != NULL; node = node->next)
        tail_hit = layout_reuse_cache_resolve_style(cache, &sheet, NULL, node, &parent, &result);
    CHECK(tail_hit);
    layout_reuse_cache_end_font_publication(cache);
    CHECK(!cache->font_publication_active);
    layout_reuse_cache_destroy(cache);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* A reuse cache bound to a sheet derives selector facts from every
   selector (an 11,700-rule front page: 7 ms host, 0.8 s PSP). A second
   cache bound to the same sheet generation restores them instead, with
   identical facts; a rebuilt sheet (new generation) scans again. */
static int test_reuse_selector_facts_memo(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>"
        ".a:has(.b){color:red}.c:empty+.d{color:red}"
        "input:checked~label{color:red}.e:focus+.f{color:red}"
        "li:nth-child(2n){color:red}.g ~ .h{color:red}"
        ".plain{color:blue}"
        "</style><div class=a><span class=b></span></div>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    CHECK(document_parse(&document, budget, page, sizeof(page) - 1u, 49)
          && stylesheet_build(&sheet, budget, &document, 480));
    LayoutReuseCache *first = layout_reuse_cache_create(budget);
    LayoutReuseCache *second = layout_reuse_cache_create(budget);
    CHECK(first != NULL && second != NULL);
    layout_reuse_cache_prepare(first, &sheet, NULL, NULL, 480);
    layout_reuse_cache_prepare(second, &sheet, NULL, NULL, 480);
    CHECK(second->stats.selector_fact_reuses == 1
          && first->selector_has_has && second->selector_has_has
          && first->selector_has_empty == second->selector_has_empty
          && first->selector_has_empty
          && first->empty_key_count == second->empty_key_count
          && memcmp(first->empty_keys, second->empty_keys,
                    sizeof(first->empty_keys)) == 0
          && first->empty_any == second->empty_any
          && first->state_rule_count == second->state_rule_count
          && first->state_rule_count != 0
          && memcmp(first->state_rules, second->state_rules,
                    first->state_rule_count
                        * sizeof(first->state_rules[0])) == 0
          && first->state_rules_bounded == second->state_rules_bounded
          && first->selector_focus_has_sibling
          && second->selector_focus_has_sibling
          && first->selector_has_structure
          && second->selector_has_structure
          && memcmp(&first->structure, &second->structure,
                    sizeof(first->structure)) == 0);
    /* A reset rebinds through the memo too. */
    layout_reuse_cache_reset(second);
    layout_reuse_cache_prepare(second, &sheet, NULL, NULL, 480);
    CHECK(second->stats.selector_fact_reuses == 2
          && second->selector_has_has);
    /* A rebuilt sheet is a new generation: scanned afresh. */
    stylesheet_destroy(&sheet);
    memset(&sheet, 0, sizeof(sheet));
    CHECK(stylesheet_build(&sheet, budget, &document, 480));
    layout_reuse_cache_prepare(first, &sheet, NULL, NULL, 480);
    CHECK(first->stats.selector_fact_reuses == 0 && first->selector_has_has);
    layout_reuse_cache_destroy(first);
    layout_reuse_cache_destroy(second);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    return 0;
}

static int test_reuse_rejects_same_address_stylesheet_rebuild(Budget *budget)
{
    char page[16384];
    size_t used = (size_t) snprintf(
        page, sizeof(page),
        "<!doctype html><body><div class=probe>CACHE-TARGET</div>");
    for (unsigned i = 0; i < 300u && used < sizeof(page); i++) {
        int added = snprintf(
            page + used, sizeof(page) - used,
            "<div class=probe>filler-%u</div>", i);
        CHECK(added > 0 && (size_t) added < sizeof(page) - used);
        used += (size_t) added;
    }
    CHECK(used + strlen("</body>") < sizeof(page));
    memcpy(page + used, "</body>", strlen("</body>") + 1u);
    used += strlen("</body>");

    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument before = {0}, after = {0};
    LayoutReuseCache *reuse = NULL;
    ViewportContext viewport;
    static const char first_css[] =
        "body{margin:0}.probe{display:block;color:#112233}";
    static const char second_css[] =
        "body{margin:0}.probe{display:block;color:#a1b2c3}";
    CHECK(document_parse(&document, budget, page, used, 19)
          && viewport_context_init(&viewport, 480, 272, 480, 272)
          && stylesheet_build_context_deferred(
              &sheet, budget, &document, &viewport)
          && stylesheet_add_css(
              &sheet, first_css, strlen(first_css)));
    reuse = layout_reuse_cache_create(budget);
    CHECK(reuse != NULL
          && layout_build_context_reuse(
              &before, budget, &document, &sheet, NULL, NULL,
              &viewport, reuse));
    const DrawCommand *old_text = text_command(&before, "CACHE-TARGET");
    CHECK(old_text != NULL);
    uint32_t old_color = old_text->color;
    uint64_t old_generation = sheet.build_generation;
    layout_destroy(&before);

    stylesheet_destroy(&sheet);
    CHECK(stylesheet_build_context_deferred(
              &sheet, budget, &document, &viewport)
          && stylesheet_add_css(
              &sheet, second_css, strlen(second_css))
          && sheet.build_generation != old_generation
          && layout_build_context_reuse(
              &after, budget, &document, &sheet, NULL, NULL,
              &viewport, reuse));
    const DrawCommand *new_text = text_command(&after, "CACHE-TARGET");
    CHECK(new_text != NULL && new_text->color != old_color);

    layout_destroy(&after);
    layout_reuse_cache_destroy(reuse);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_reuse_preserves_generation_across_stylesheet_move(
    Budget *budget)
{
    static const char page[] =
        "<!doctype html><body><div class=probe>MOVE-TARGET</div></body>";
    PocDocument document = {0};
    Stylesheet source = {0}, adopted = {0};
    LayoutDocument before = {0}, after = {0};
    LayoutReuseCache *reuse = NULL;
    ViewportContext viewport;
    CHECK(document_parse(
              &document, budget, page, strlen(page), 13)
          && viewport_context_init(&viewport, 480, 272, 480, 272)
          && stylesheet_build_context_deferred(
              &source, budget, &document, &viewport)
          && stylesheet_add_css(
              &source, ".probe{color:#112233}", 22));
    reuse = layout_reuse_cache_create(budget);
    CHECK(reuse != NULL
          && layout_build_context_reuse(
              &before, budget, &document, &source, NULL, NULL,
              &viewport, reuse));
    const DrawCommand *old_text = text_command(&before, "MOVE-TARGET");
    CHECK(old_text != NULL);
    uint32_t old_color = old_text->color;
    uint64_t cached_generation = source.build_generation;
    layout_destroy(&before);

    CHECK(stylesheet_add_css(
              &source, ".probe{color:#a1b2c3}", 22)
          && source.build_generation != cached_generation);
    adopted = source;
    memset(&source, 0, sizeof(source));
    layout_reuse_cache_rebind_stylesheet(reuse, &source, &adopted);
    CHECK(layout_build_context_reuse(
              &after, budget, &document, &adopted, NULL, NULL,
              &viewport, reuse));
    const DrawCommand *new_text = text_command(&after, "MOVE-TARGET");
    CHECK(new_text != NULL && new_text->color != old_color);

    layout_destroy(&after);
    layout_reuse_cache_destroy(reuse);
    stylesheet_destroy(&adopted);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_has_attribute_dependency_classification(Budget *budget)
{
    static const char page[] = "<!doctype html><body><div></div></body>";
    static const char css[] =
        "div.mf-collapsible-content:has(:target){display:block}"
        ".host:has(.needle) .result{color:red}"
        ".host:has([aria-expanded]){outline:1px solid}"
        ".host:has(#chosen){padding:1px}"
        ".repeat:has(.repeat){padding:2px}";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    ViewportContext viewport;
    CHECK(document_parse(
              &document, budget, page, strlen(page), 23)
          && viewport_context_init(&viewport, 480, 272, 480, 272)
          && stylesheet_build_context_deferred(
              &sheet, budget, &document, &viewport)
          && stylesheet_add_css(&sheet, css, strlen(css)));

    CHECK(!stylesheet_attribute_change_may_affect_has(
              &sheet, "class", 5,
              "mf-collapsible-content", 22,
              "mf-collapsible-content open-block", 33)
          && stylesheet_attribute_change_may_affect_has(
              &sheet, "class", 5, "needle", 6, "", 0)
          && stylesheet_attribute_change_may_affect_has(
              &sheet, "aria-expanded", 13, NULL, 0, "true", 4)
          && stylesheet_attribute_change_may_affect_has(
              &sheet, "id", 2, "other", 5, "chosen", 6)
          && stylesheet_attribute_change_may_affect_has(
              &sheet, "class", 5, "plain", 5, "repeat", 6)
          && !stylesheet_attribute_change_may_affect_has(
              &sheet, "title", 5, "before", 6, "after", 5)
          && !stylesheet_attribute_change_may_affect_has(
              &sheet, "class", 5, "same tokens", 11,
              "same   tokens", 13)
          /* The subject compound is not relational. */
          && !stylesheet_attribute_change_may_affect_has(
              &sheet, "class", 5, "host", 4, "", 0)
          /* Atomic-class lists (chatgpt.com writes ~30 tokens a time). */
          && !stylesheet_attribute_change_may_affect_has(
              &sheet, "class", 5, "x1a x2b x3c x4d x5e x6f", 23,
              "x1a x2b x3c x4d x5e x7g", 23)
          && stylesheet_attribute_change_may_affect_has(
              &sheet, "class", 5, "x1a x2b x3c x4d x5e x6f", 23,
              "x1a x2b x3c needle x5e x6f", 26));
    static const char escaped_css[] =
        ".host:has(.escaped\\:token){margin:1px}";
    CHECK(stylesheet_add_css(
              &sheet, escaped_css, sizeof(escaped_css) - 1)
          && stylesheet_attribute_change_may_affect_has(
              &sheet, "class", 5, "plain", 5, "escaped:token", 13)
          && !stylesheet_attribute_change_may_affect_has(
              &sheet, "class", 5, "plain", 5, "different", 9));
    /* Answers for other names are remembered per name (in any case) and
       forgotten when the :has() rules change. More names than the memo
       holds keep answering the same. */
    for (int round = 0; round < 3; round++) {
        CHECK(stylesheet_attribute_change_may_affect_has(
                  &sheet, "aria-expanded", 13, NULL, 0, "true", 4)
              && stylesheet_attribute_change_may_affect_has(
                  &sheet, "ARIA-Expanded", 13, "false", 5, "true", 4)
              && !stylesheet_attribute_change_may_affect_has(
                  &sheet, "title", 5, "before", 6, "after", 5)
              && !stylesheet_attribute_change_may_affect_has(
                  &sheet, "TITLE", 5, NULL, 0, "x", 1)
              && !stylesheet_attribute_change_may_affect_has(
                  &sheet, "data-state", 10, "a", 1, "b", 1)
              /* Equal values stay no change at all. */
              && !stylesheet_attribute_change_may_affect_has(
                  &sheet, "aria-expanded", 13, "true", 4, "true", 4));
        for (int filler = 0; filler < 20; filler++) {
            char name[16];
            int length = snprintf(name, sizeof(name), "data-f%d", filler);
            CHECK(!stylesheet_attribute_change_may_affect_has(
                &sheet, name, (size_t) length, NULL, 0, "1", 1));
        }
    }
    static const char state_css[] = ".host:has([data-state=open]){margin:2px}";
    CHECK(stylesheet_add_css(&sheet, state_css, sizeof(state_css) - 1)
          && stylesheet_attribute_change_may_affect_has(
              &sheet, "data-state", 10, "a", 1, "b", 1)
          && stylesheet_attribute_change_may_affect_has(
              &sheet, "aria-expanded", 13, NULL, 0, "true", 4)
          && !stylesheet_attribute_change_may_affect_has(
              &sheet, "title", 5, "before", 6, "after", 5));
    /* Every attribute a supported pseudo-class reads: :any-link reads
       href exactly as :link does. */
    static const char link_css[] = "div:has(a:any-link){margin:3px}";
    CHECK(!stylesheet_attribute_change_may_affect_has(
              &sheet, "href", 4, NULL, 0, "#next", 5)
          && stylesheet_add_css(&sheet, link_css, sizeof(link_css) - 1)
          && stylesheet_attribute_change_may_affect_has(
              &sheet, "href", 4, NULL, 0, "#next", 5));

    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* A prepared query list (one split, rightmost compounds located, fast keys
   pre-rejecting) must agree with matching each selector's text directly,
   for every element. */
static int test_prepared_query_selectors_match_direct(Budget *budget)
{
    static const char page[] =
        "<!doctype html><body>"
        "<section id=subject class=subject data-mode=LOUD>"
        "<div class=a></div><div class='b eligible'></div>"
        "<div class=eligible title='x, y'></div><div class=nest>"
        "<b id=deep-selector class=deepchild></b>"
        "</div></section>"
        "<section id=adjacent class=next><i class=child></i></section>"
        "<section id=later><div><b class=deep></b></div></section>"
        "<div id=pair-a class=pair></div>"
        "<div id=pair-b class='pair chosen'></div>"
        "</body>";
    PocDocument document = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 37));
    char long_selector[400];
    size_t used = (size_t) snprintf(long_selector, sizeof(long_selector),
                                    "section");
    for (int i = 0; i < 30; i++)
        used += (size_t) snprintf(long_selector + used,
                                  sizeof(long_selector) - used, ":not(.zz)");
    snprintf(long_selector + used, sizeof(long_selector) - used, " b");
    CHECK(strlen(long_selector) > 256);
    const char *parts[] = {
        "section#subject > div.eligible", "div.b", ".pair.chosen",
        "#pair-b", ".pair", ".PAIR", "div", " b ", "b", "B",
        "section .deep", "section > i.child",
        "#adjacent + section b", "div:not(.pair)",
        ".subject:has(> .a + .b)", "[data-mode=LOUD] .eligible",
        "div.a ~ .eligible", "*", ".nest   >   #deep-selector",
        "[title='x, y']", "#pair\\-b", ".missing", long_selector,
        "section > div, .nest b"
    };
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    size_t compared = 0;
    for (size_t p = 0; p < sizeof(parts) / sizeof(parts[0]); p++) {
        StyleQuerySelectorList list;
        CHECK(style_query_selector_list_prepare(
            &list, parts[p], strlen(parts[p])));
        bool comma_list = strcmp(parts[p], "section > div, .nest b") == 0;
        CHECK(list.count == (comma_list ? 2u : 1u));
        if (strcmp(parts[p], "#pair-b") == 0
            || strcmp(parts[p], ".pair") == 0
            || strcmp(parts[p], "div") == 0
            || strcmp(parts[p], " b ") == 0)
            CHECK(list.items[0].complete_key);
        if (strcmp(parts[p], ".pair.chosen") == 0
            || strcmp(parts[p], "div.b") == 0
            || strcmp(parts[p], "#pair\\-b") == 0
            || strcmp(parts[p], ".subject:has(> .a + .b)") == 0)
            CHECK(!list.items[0].complete_key);
        for (lxb_dom_node_t *node = root; node != NULL;) {
            bool direct = false;
            if (comma_list) {
                direct = style_selector_matches_scoped(
                             node, "section > div", 13, NULL)
                    || style_selector_matches_scoped(
                             node, ".nest b", 7, NULL);
            } else {
                direct = style_selector_matches_scoped(
                    node, parts[p], strlen(parts[p]), NULL);
            }
            bool prepared =
                style_query_selector_list_matches(&list, node, NULL);
            if (direct != prepared)
                fprintf(stderr, "prepared selector mismatch: %s\n",
                        parts[p]);
            CHECK(direct == prepared);
            compared += direct ? 1u : 0u;
            if (node->first_child != NULL) { node = node->first_child; continue; }
            while (node != NULL && node->next == NULL) node = node->parent;
            if (node != NULL) node = node->next;
        }
    }
    CHECK(compared > 20u);
    /* A list longer than the prepared capacity falls back to direct text. */
    char many[256] = {0};
    for (int i = 0; i < 17; i++) strcat(many, i == 0 ? "a" : ",a");
    StyleQuerySelectorList list;
    CHECK(!style_query_selector_list_prepare(&list, many, strlen(many)));
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_level_four_selector_matching(Budget *budget)
{
    static const char page[] =
        "<!doctype html><body>"
        "<section id=subject class=subject data-mode=LOUD>"
        "<div class=a></div><div class='b eligible'></div>"
        "<div class=eligible></div><div class=nest>"
        "<b id=deep-selector class=deepchild></b>"
        "</div></section>"
        "<section id=adjacent class=next><i class=child></i></section>"
        "<section id=later><div><b class=deep></b></div></section>"
        "<div id=pair-a class=pair></div>"
        "<div id=pair-b class='pair chosen'></div>"
        "</body>";
    PocDocument document = {0};
    CHECK(document_parse(
              &document, budget, page, strlen(page), 37));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *subject = find_id(root, "subject");
    lxb_dom_node_t *pair_b = find_id(root, "pair-b");
    lxb_dom_node_t *deep_selector = find_id(root, "deep-selector");
    lxb_dom_node_t *eligible = subject == NULL ? NULL
        : subject->first_child == NULL ? NULL
        : subject->first_child->next;
    CHECK(subject != NULL && pair_b != NULL && deep_selector != NULL
          && eligible != NULL);
    CHECK(style_selector_matches(
        subject, ".subject:has(> .a + .b)",
        strlen(".subject:has(> .a + .b)")));
    CHECK(style_selector_matches(
        subject, ".subject:has(> .nest > .deepchild)",
        strlen(".subject:has(> .nest > .deepchild)")));
    CHECK(style_selector_matches(
        subject, ".subject:has(+ .next > .child)",
        strlen(".subject:has(+ .next > .child)")));
    CHECK(style_selector_matches(
        subject, ".subject:has(~ #later .deep)",
        strlen(".subject:has(~ #later .deep)")));
    CHECK(style_selector_matches(
        pair_b, ":is(.pair + .chosen, .missing)",
        strlen(":is(.pair + .chosen, .missing)")));
    CHECK(!style_selector_matches(
        pair_b, ":not(.pair + .chosen)",
        strlen(":not(.pair + .chosen)")));
    CHECK(style_selector_matches(
        subject, "[data-mode='loud' i]",
        strlen("[data-mode='loud' i]")));
    CHECK(!style_selector_matches(
        subject, "[data-mode='loud' s]",
        strlen("[data-mode='loud' s]")));
    CHECK(style_selector_matches(
        subject, "[data\\-mode='LO\\55 D' s]",
        strlen("[data\\-mode='LO\\55 D' s]")));
    CHECK(style_selector_matches(
        pair_b, ".cho\\sen",
        strlen(".cho\\sen")));
    CHECK(style_selector_matches(
        eligible, ".eligible:nth-child(odd of .eligible)",
        strlen(".eligible:nth-child(odd of .eligible)")));
    size_t selector_memory = budget->current;
    for (size_t iteration = 0; iteration < 1000; iteration++) {
        CHECK(style_selector_matches(
            subject, ".subject:has(> .a + .b)",
            strlen(".subject:has(> .a + .b)")));
    }
    CHECK(budget->current == selector_memory);

    Stylesheet sheet = {0};
    static const char cached_css[] =
        ".subject:has(.deepchild){color:#123456}"
        ".subject:has(.deepchild){padding-left:7px}";
    CHECK(stylesheet_build(&sheet, budget, &document, 480)
          && stylesheet_add_css(
              &sheet, cached_css, sizeof(cached_css) - 1));
    uint64_t queries_before = sheet.selector_relative_queries;
    uint64_t hits_before = sheet.selector_relative_cache_hits;
    ComputedStyle cached_style = style_for_node(&sheet, subject, NULL);
    CHECK(cached_style.color == 0x123456
          && cached_style.padding.left == 7
          && sheet.selector_relative_queries >= queries_before + 2
          && sheet.selector_relative_cache_hits >= hits_before + 1
          && sheet.relative_selector_cache_depth == 0);
    CHECK(lxb_dom_element_set_attribute(
              lxb_dom_interface_element(deep_selector),
              (const lxb_char_t *) "class", 5,
              (const lxb_char_t *) "gone", 4) != NULL);
    ComputedStyle changed_style = style_for_node(&sheet, subject, NULL);
    CHECK(changed_style.color != 0x123456
          && changed_style.padding.left != 7
          && sheet.relative_selector_cache_depth == 0);
    stylesheet_destroy(&sheet);

    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_relative_walk_scope(Budget *budget)
{
    static const char page[] =
        "<!doctype html><body><main><p id=first>A</p><p>B</p><p>C</p>"
        "<p>D</p><p>E</p><p>F</p><p>G</p><p>H</p><i id=last></i></main>";
    static const char css[] = "main:has(.flag) p{display:none}";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, sizeof(page) - 1, 39)
          && stylesheet_build(&sheet, budget, &document, 480)
          && stylesheet_add_css(&sheet, css, sizeof(css) - 1));
    lxb_dom_node_t *tree = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *first = find_id(tree, "first");
    lxb_dom_node_t *last = find_id(tree, "last");
    CHECK(first && last);
    for (unsigned pass = 0; pass < 3; pass++) {
        const char *value = pass == 1 ? "flag" : "gone";
        CHECK(lxb_dom_element_set_attribute(lxb_dom_interface_element(last),
                  (const lxb_char_t *) "class", 5,
                  (const lxb_char_t *) value, 4) != NULL);
        uint64_t before = sheet.selector_relative_walks;
        CHECK(layout_build(&layout, budget, &document, &sheet, NULL, NULL, 480));
        CHECK((layout_box_for_node(&layout, first) != NULL)
              == (pass != 1));
        CHECK(sheet.relative_selector_cache_depth == 0
              && sheet.selector_relative_walks - before <= 2);
        layout_destroy(&layout);
    }
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_deep_selectors_match(Budget *budget)
{
    char page[4096];
    size_t page_used = (size_t) snprintf(
        page, sizeof(page), "<!doctype html><body><div id=root>");
    for (size_t depth = 0; depth < 70 && page_used < sizeof(page); depth++) {
        page_used += (size_t) snprintf(
            page + page_used, sizeof(page) - page_used, "<div>");
    }
    page_used += (size_t) snprintf(
        page + page_used, sizeof(page) - page_used, "<b id=deep></b>");
    for (size_t depth = 0; depth < 70 && page_used < sizeof(page); depth++) {
        page_used += (size_t) snprintf(
            page + page_used, sizeof(page) - page_used, "</div>");
    }
    page_used += (size_t) snprintf(
        page + page_used, sizeof(page) - page_used, "</div></body>");
    CHECK(page_used < sizeof(page));

    PocDocument document = {0};
    CHECK(document_parse(&document, budget, page, page_used, 38));
    lxb_dom_node_t *tree = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *root = find_id(tree, "root");
    lxb_dom_node_t *deep = find_id(tree, "deep");
    CHECK(root != NULL && deep != NULL);

    char relative[512] = "#root:has(";
    size_t relative_used = strlen(relative);
    char ancestry[512] = "#root";
    size_t ancestry_used = strlen(ancestry);
    for (size_t depth = 0; depth < 70; depth++) {
        relative_used += (size_t) snprintf(
            relative + relative_used, sizeof(relative) - relative_used,
            ">div");
        ancestry_used += (size_t) snprintf(
            ancestry + ancestry_used, sizeof(ancestry) - ancestry_used,
            " > div");
    }
    relative_used += (size_t) snprintf(
        relative + relative_used, sizeof(relative) - relative_used,
        ">#deep)");
    ancestry_used += (size_t) snprintf(
        ancestry + ancestry_used, sizeof(ancestry) - ancestry_used,
        " > #deep");
    CHECK(relative_used < sizeof(relative)
          && ancestry_used < sizeof(ancestry)
          && style_selector_matches(root, relative, relative_used)
          && style_selector_matches(deep, ancestry, ancestry_used));

    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_has_unrelated_scoped_reuse_converges(Budget *budget)
{
    static const char page[] =
        "<!doctype html><body><div class=heading></div>"
        "<div id=content><span id=target>TARGET</span></div>"
        "<p>UNCHANGED</p></body>";
    static const char css[] =
        ".heading:has([aria-expanded=true]) + "
        ".mf-collapsible-content #target{color:#aabbcc}"
        ".mf-collapsible-content #target{margin-left:17px}";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument initial = {0}, reused = {0}, clean = {0};
    LayoutReuseCache *reuse = NULL;
    ViewportContext viewport;
    CHECK(document_parse(
              &document, budget, page, strlen(page), 29)
          && viewport_context_init(&viewport, 480, 272, 480, 272)
          && stylesheet_build_context_deferred(
              &sheet, budget, &document, &viewport)
          && stylesheet_add_css(&sheet, css, strlen(css)));
    lxb_dom_node_t *content = find_id(
        lxb_dom_interface_node(document.html), "content");
    CHECK(content != NULL);
    reuse = layout_reuse_cache_create(budget);
    CHECK(reuse != NULL
          && layout_build_context_reuse(
              &initial, budget, &document, &sheet, NULL, NULL,
              &viewport, reuse));
    layout_destroy(&initial);

    static const char class_name[] = "mf-collapsible-content";
    CHECK(lxb_dom_element_set_attribute(
              lxb_dom_interface_element(content),
              (const lxb_char_t *) "class", 5,
              (const lxb_char_t *) class_name,
              sizeof(class_name) - 1) != NULL
          && !stylesheet_attribute_change_may_affect_has(
              &sheet, "class", 5, NULL, 0,
              class_name, sizeof(class_name) - 1));
    layout_reuse_cache_invalidate_node_scoped(reuse, content, false);
    CHECK(layout_build_context_reuse(
              &reused, budget, &document, &sheet, NULL, NULL,
              &viewport, reuse)
          && layout_build_context(
              &clean, budget, &document, &sheet, NULL, NULL, &viewport));
    const DrawCommand *reused_target = text_command(&reused, "TARGET");
    const DrawCommand *clean_target = text_command(&clean, "TARGET");
    const DrawCommand *reused_unchanged =
        text_command(&reused, "UNCHANGED");
    const DrawCommand *clean_unchanged = text_command(&clean, "UNCHANGED");
    CHECK(reused_target != NULL && clean_target != NULL
          && reused_unchanged != NULL && clean_unchanged != NULL
          && reused_target->x == clean_target->x
          && reused_target->y == clean_target->y
          && reused_target->color == clean_target->color
          && reused_unchanged->x == clean_unchanged->x
          && reused_unchanged->y == clean_unchanged->y
          && reused_unchanged->color == clean_unchanged->color);

    layout_destroy(&clean);
    layout_destroy(&reused);
    layout_reuse_cache_destroy(reuse);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_bounded_transformed_text_and_radius(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        ".scaled{display:block;width:64px;height:48px;"
        "transform:scale(3.98)}"
        "#hostile{overflow:hidden;border-radius:32767px;"
        "background:#123456;font-size:64px;text-decoration:underline}"
        "</style><body><div class=scaled><div class=scaled>"
        "<div class=scaled><div class=scaled><div class=scaled>"
        "<div class=scaled><div class=scaled><div id=hostile class=scaled>"
        "BOUNDED</div></div></div></div></div></div></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    CHECK(document_parse(&document, budget, page, strlen(page), 23)
          && stylesheet_build(&sheet, budget, &document, 64)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 64));
    const DrawCommand *text = text_command(&layout, "BOUNDED");
    const LayoutNodeBox *hostile = layout_box_for_node(
        &layout, find_id(lxb_dom_interface_node(document.html), "hostile"));
    CHECK(text != NULL && hostile != NULL
          && text->font_size > 0
          && text->font_size <= TILEFINCH_FONT_RASTER_PIXEL_LIMIT
          && text->scale > 0
          && text->scale <= TILEFINCH_BITMAP_FONT_SCALE_LIMIT
          && layout_node_box_clip_radius(hostile)
             == LAYOUT_CLIP_RADIUS_MASK);
    frame = budget_malloc(budget, 64u * 64u * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 4)
          && tile_cache_set_frame(&cache, frame, 64u * 64u)
          && tile_cache_render_frame(&cache, 0, 64, 64, NULL));
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}
static int test_css_table_implicit_row(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0;padding:0}.action{display:table;"
        "max-width:410px}.icon,.copy{display:table-cell}.icon{width:56px;"
        "height:40px}.copy{font-size:19px;line-height:25px}"
        ".search{display:table;width:432px}.entry{display:block}"
        ".entry input{display:block;width:100%;height:50px;box-sizing:border-box}"
        ".submit{display:table-cell;width:1%}.submit button{display:block;"
        "width:50px;height:50px}"
        ".plain-search{width:432px}.plain-entry,.plain-submit{display:table-cell}"
        ".plain-submit{width:1%;white-space:nowrap}"
        ".plain-entry input{appearance:none;display:block;width:100%;box-sizing:border-box}"
        "</style>"
        "<body><div id=action class=action><span id=icon class=icon></span>"
        "<span id=copy class=copy>ACTION LINK</span></div>"
        "<div id=search class=search><div id=entry class=entry>"
        "<input></div><span id=submit class=submit><button></button>"
        "</span></div><div class=plain-search><div class=plain-entry id=plain-entry>"
        "<input type=search id=plain-input></div><span class=plain-submit id=plain-submit>"
        "<button>Search</button></span></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 19)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    const LayoutNodeBox *action = layout_box_for_node(
        &layout, find_id(root, "action"));
    const LayoutNodeBox *icon = layout_box_for_node(
        &layout, find_id(root, "icon"));
    const LayoutNodeBox *copy = layout_box_for_node(
        &layout, find_id(root, "copy"));
    const LayoutNodeBox *search = layout_box_for_node(
        &layout, find_id(root, "search"));
    const LayoutNodeBox *entry = layout_box_for_node(
        &layout, find_id(root, "entry"));
    const LayoutNodeBox *submit = layout_box_for_node(
        &layout, find_id(root, "submit"));
    CHECK(action != NULL && icon != NULL && copy != NULL
          && icon->x == action->x && icon->width == 56
          && copy->x == icon->x + icon->width
          && copy->y == icon->y
          && action->height == 40
          && search != NULL && entry != NULL && submit != NULL
          && entry->x == search->x && entry->width == 382
          && submit->x == entry->x + entry->width
          && submit->width == 50 && submit->y == entry->y
          && search->height == 50);
    const LayoutNodeBox *plain_entry = layout_box_for_node(
        &layout, find_id(root, "plain-entry"));
    const LayoutNodeBox *plain_submit = layout_box_for_node(
        &layout, find_id(root, "plain-submit"));
    CHECK(plain_entry != NULL && plain_submit != NULL
          && plain_entry->width >= 300
          && plain_submit->x == plain_entry->x + plain_entry->width
          && plain_entry->width + plain_submit->width == 432);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}
/* A display:table element whose cells are its own children (an implicit
   anonymous row) is shrink-to-fit: its used width comes from the cells'
   max-content widths, capped at the available width, plus its padding.
   Padding used to become the whole width when no explicit row existed,
   wrapping a long cell one word per line. */
static int test_css_table_anonymous_row_width(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0;padding:0;font-size:16px}"
        ".box{display:table;margin:0 auto;max-width:620px;padding:24px 12px}"
        ".cell{display:table-cell;vertical-align:middle}"
        ".short{display:table}</style>"
        "<body><div id=box class=box><div id=cell class=cell>"
        "<p>A sentence long enough that its max-content width is much wider "
        "than the four hundred and eighty pixel screen it is laid out on.</p>"
        "</div></div><div id=short class=short><span id=word class=cell>"
        "Word</span></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 19)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    const LayoutNodeBox *box = layout_box_for_node(
        &layout, find_id(root, "box"));
    const LayoutNodeBox *cell = layout_box_for_node(
        &layout, find_id(root, "cell"));
    const LayoutNodeBox *shrink = layout_box_for_node(
        &layout, find_id(root, "short"));
    const LayoutNodeBox *word = layout_box_for_node(
        &layout, find_id(root, "word"));
    if (box != NULL && cell != NULL && shrink != NULL && word != NULL) {
        fprintf(stderr, "css-table widths: box=%d@%d cell=%d short=%d "
                "word=%d\n", box->width, box->x, cell->width,
                shrink->width, word->width);
    }
    CHECK(box != NULL && cell != NULL && box->x == 0 && box->width == 480
          && cell->x == 12 && cell->width == 456
          && shrink != NULL && word != NULL
          && word->width > 8 && word->width < 120
          && shrink->width == word->width);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}
/* HTML hides <noscript> only when scripting is enabled. A document parsed
   with scripting disabled (JavaScript turned off for the page) renders its
   noscript fallback like any other inline content. */
static int test_noscript_renders_without_scripting(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0}</style><body><p>before</p>"
        "<noscript><p id=fallback>Continue without JavaScript</p>"
        "</noscript><p id=after>after</p></body>";
    for (int scripting = 0; scripting < 2; scripting++) {
        DocumentParser parser = {0};
        PocDocument document = {0};
        Stylesheet sheet = {0};
        LayoutDocument layout = {0};
        CHECK(document_parser_begin(&parser, budget)
              && document_parser_set_scripting(&parser, scripting != 0)
              && document_parser_feed(&parser, page, sizeof(page) - 1u)
              && document_parser_finish(&parser, &document));
        CHECK(stylesheet_build(&sheet, budget, &document, 480)
              && layout_build(&layout, budget, &document, &sheet,
                              NULL, NULL, 480));
        lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
        lxb_dom_node_t *fallback = find_id(root, "fallback");
        const LayoutNodeBox *fallback_box = fallback == NULL ? NULL
            : layout_box_for_node(&layout, fallback);
        const LayoutNodeBox *after = layout_box_for_node(
            &layout, find_id(root, "after"));
        if (scripting == 0) {
            CHECK(fallback_box != NULL && fallback_box->height > 0
                  && after != NULL && after->y > fallback_box->y);
        } else {
            /* Scripting parses noscript as raw text; nothing renders. */
            CHECK(fallback == NULL && after != NULL);
        }
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_parser_abort(&parser);
        document_destroy(&document);
    }
    /* A document built without the streaming parser keeps the old
       scripting-aware default: noscript stays hidden. */
    PocDocument plain = {0};
    Stylesheet plain_sheet = {0};
    LayoutDocument plain_layout = {0};
    CHECK(document_parse(&plain, budget, page, sizeof(page) - 1u, 19)
          && stylesheet_build(&plain_sheet, budget, &plain, 480)
          && layout_build(&plain_layout, budget, &plain, &plain_sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *hidden = find_id(
        lxb_dom_interface_node(plain.html), "fallback");
    const LayoutNodeBox *hidden_box = hidden == NULL ? NULL
        : layout_box_for_node(&plain_layout, hidden);
    CHECK(hidden_box == NULL || hidden_box->height == 0);
    layout_destroy(&plain_layout);
    stylesheet_destroy(&plain_sheet);
    document_destroy(&plain);
    CHECK(budget->current == 0);
    return 0;
}
static int test_padding_scroll_extent(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        "#padded{padding-bottom:15px}</style>"
        "<body><div id=padded></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 19)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    const LayoutNodeBox *padded = layout_box_for_node(
        &layout, find_id(lxb_dom_interface_node(document.html), "padded"));
    CHECK(padded != NULL && padded->height == 15
          && padded->content_height == 15 && layout.height == 272);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}
static int test_vertical_margin_collapse(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        ".boundary{padding-top:1px;padding-bottom:1px}"
        ".ten{height:10px}.twenty{height:20px}"
        "#positive-a{margin-bottom:30px}"
        "#positive-b{margin-top:50px}"
        "#mixed-a{margin-bottom:20px}"
        "#mixed-empty{height:0;margin-top:-8px;margin-bottom:35px}"
        "#mixed-b{margin-top:-12px}"
        "#parent{margin-top:20px;margin-bottom:25px}"
        "#parent-first{margin-top:30px}"
        "#parent-last{margin-bottom:40px}"
        "#flex-host{display:flex;flex-direction:column}"
        "#flex-a{margin-bottom:30px}"
        "#flex-b{margin-top:50px}"
        "#max-height-parent{max-height:50px}"
        "#max-height-child{height:51px;margin-bottom:10px}"
        "</style><body>"
        "<div id=positive-host class=boundary>"
        "<div id=positive-a class=ten></div>"
        "<div id=positive-b class=twenty></div></div>"
        "<div id=mixed-host class=boundary>"
        "<div id=mixed-a class=ten></div>"
        "<div id=mixed-empty></div>"
        "<div id=mixed-b class=ten></div></div>"
        "<div id=parent-host class=boundary>"
        "<div id=parent-before class=ten></div>"
        "<div id=parent><div id=parent-first class=ten></div>"
        "<div id=parent-last class=ten></div></div>"
        "<div id=parent-after class=ten></div></div>"
        "<div id=flex-host class=boundary>"
        "<div id=flex-a class=ten></div>"
        "<div id=flex-b class=twenty></div></div>"
        "<div id=empty-parent-host class=boundary>"
        "<figure id=empty-parent style=\"margin:0\">"
        "<div id=empty-child style=\"height:0;margin:10px 0\"></div>"
        "</figure></div>"
        "<div id=max-height-host class=boundary>"
        "<div id=max-height-parent><div id=max-height-child></div></div>"
        "<div id=max-height-after class=twenty></div></div>"
        "</body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 19)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    const LayoutNodeBox *positive_host = layout_box_for_node(
        &layout, find_id(root, "positive-host"));
    const LayoutNodeBox *positive_a = layout_box_for_node(
        &layout, find_id(root, "positive-a"));
    const LayoutNodeBox *positive_b = layout_box_for_node(
        &layout, find_id(root, "positive-b"));
    const LayoutNodeBox *mixed_host = layout_box_for_node(
        &layout, find_id(root, "mixed-host"));
    const LayoutNodeBox *mixed_a = layout_box_for_node(
        &layout, find_id(root, "mixed-a"));
    const LayoutNodeBox *mixed_empty = layout_box_for_node(
        &layout, find_id(root, "mixed-empty"));
    const LayoutNodeBox *mixed_b = layout_box_for_node(
        &layout, find_id(root, "mixed-b"));
    const LayoutNodeBox *parent_host = layout_box_for_node(
        &layout, find_id(root, "parent-host"));
    const LayoutNodeBox *parent_before = layout_box_for_node(
        &layout, find_id(root, "parent-before"));
    const LayoutNodeBox *parent = layout_box_for_node(
        &layout, find_id(root, "parent"));
    const LayoutNodeBox *parent_first = layout_box_for_node(
        &layout, find_id(root, "parent-first"));
    const LayoutNodeBox *parent_last = layout_box_for_node(
        &layout, find_id(root, "parent-last"));
    const LayoutNodeBox *parent_after = layout_box_for_node(
        &layout, find_id(root, "parent-after"));
    const LayoutNodeBox *flex_host = layout_box_for_node(
        &layout, find_id(root, "flex-host"));
    const LayoutNodeBox *flex_a = layout_box_for_node(
        &layout, find_id(root, "flex-a"));
    const LayoutNodeBox *flex_b = layout_box_for_node(
        &layout, find_id(root, "flex-b"));
    const LayoutNodeBox *empty_parent = layout_box_for_node(
        &layout, find_id(root, "empty-parent"));
    const LayoutNodeBox *empty_child = layout_box_for_node(
        &layout, find_id(root, "empty-child"));
    const LayoutNodeBox *max_height_parent = layout_box_for_node(
        &layout, find_id(root, "max-height-parent"));
    const LayoutNodeBox *max_height_child = layout_box_for_node(
        &layout, find_id(root, "max-height-child"));
    const LayoutNodeBox *max_height_after = layout_box_for_node(
        &layout, find_id(root, "max-height-after"));

    /* Adjacent positive margins collapse to the larger margin, not their
       sum. The boundary padding prevents either margin escaping the host. */
    CHECK(positive_host != NULL && positive_a != NULL && positive_b != NULL
          && positive_a->y == positive_host->y + 1
          && positive_b->y == positive_a->y + positive_a->height + 50
          && positive_host->height == 82);

    /* An empty block joins both of its margins to the adjoining set. One
       collapsed set uses the greatest positive and most-negative extrema:
       max(20, 35) + min(-8, -12) == 23. */
    CHECK(mixed_host != NULL && mixed_a != NULL && mixed_empty != NULL
          && mixed_b != NULL && mixed_empty->height == 0
          && mixed_a->y == mixed_host->y + 1
          && mixed_b->y == mixed_a->y + mixed_a->height + 23
          && mixed_host->height == 45);

    /* Flex items never collapse margins, including in a column container. */
    CHECK(flex_host != NULL && flex_a != NULL && flex_b != NULL
          && flex_a->y == flex_host->y + 1
          && flex_b->y == flex_a->y + flex_a->height + 80
          && flex_host->height == 112);

    /* A single empty descendant exposes one collapsed margin set through an
       empty parent; neither border box may acquire a negative height. */
    CHECK(empty_parent != NULL && empty_child != NULL
          && empty_parent->height == 0 && empty_child->height == 0
          && empty_parent->y == empty_child->y);

    /* A max-height that actually clamps auto content establishes the
       parent's flow bottom. The overflowing child still paints at 51px, but
       its 10px end margin cannot push the following sibling past 50px. */
    CHECK(max_height_parent != NULL && max_height_child != NULL
          && max_height_after != NULL
          && max_height_parent->height == 50
          && max_height_child->height == 51
          && max_height_after->y
                 == max_height_parent->y + max_height_parent->height);

    /* A borderless, padding-free parent collapses with its first and last
       in-flow children. The child extrema therefore establish the 30px and
       40px gaps outside the parent's 20px content box. */
    CHECK(parent_host != NULL && parent_before != NULL && parent != NULL
          && parent_first != NULL && parent_last != NULL
          && parent_after != NULL
          && parent->y == parent_before->y + parent_before->height + 30
          && parent_first->y == parent->y
          && parent_last->y == parent_first->y + parent_first->height
          && parent->height == 20
          && parent_after->y == parent->y + parent->height + 40
          && parent_host->height == 112);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}
static int test_reference_resolved_css_math(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        ".clamp-host{height:1px}.clamp-child{height:1px;"
        "width:clamp(130px,39.4%,159px)}"
        "#clamp-300{width:300px}#clamp-400{width:400px}"
        "#clamp-500{width:500px}"
        "#clamp-inverted-host{width:300px;height:1px}"
        "#clamp-inverted{width:clamp(80%,50%,20%);height:1px}"
        "#basis-host{display:flex;width:398px;height:1px}"
        ".basis-child{height:1px;min-width:0;"
        "flex:0 0 calc((100% - (3 * 16px)) / 3.5)}"
        "#aspect-host{width:320px}#aspect{--source-width:16;"
        "--source-height:9;width:320px;height:0;"
        "padding-bottom:calc(100% * (var(--source-height) / "
        "var(--source-width)))}"
        "#supports-host{width:480px}"
        "@supports (height:var(--source-height)){#supports-ratio{height:0;"
        "position:relative;"
        "padding-bottom:calc(100%*(var(--source-height)/"
        "var(--source-width)))}}"
        "#nested-positioned-fill{display:block;position:absolute;left:0;top:0;"
        "width:100%;height:100%;background:#123456}"
        "#height-definite-host{height:400px}"
        ".mixed-height{height:calc(100% - 155px)}"
        "#height-indefinite-content{height:23px}"
        "#zero-host{width:240px}#width-zero{width:0;height:1px}"
        "#width-auto{width:auto;height:1px}"
        "#max-zero{width:200px;max-width:0;height:1px}"
        "#max-none{width:200px;max-width:none;height:1px}"
        "#negative-width{width:calc(10% - 100px);height:1px}"
        "#negative-min{width:20px;min-width:calc(10% - 100px);height:1px}"
        "#negative-max{width:20px;max-width:calc(10% - 100px);height:1px}"
        "#negative-flex-host{display:flex;width:100px;height:1px}"
        "#negative-flex{min-width:0;flex:0 0 calc(10% - 100px);height:1px}"
        "#invalid-typed{width:73px;width:calc(2px * 3px);height:1px}"
        "#invalid-unit{width:74px;width:12qu;height:1px}"
        "#invalid-divide{width:75px;width:calc(20px / 0);height:1px}"
        "#bounded-depth{width:61px;width:calc(calc(calc(calc(calc(calc("
        "calc(calc(calc(calc(calc(calc(1px))))))))))));height:1px}"
        "#bounded-arguments{width:62px;width:min(1px,2px,3px,4px,5px,"
        "6px,7px,8px,9px,10px,11px,12px);height:1px}"
        "</style><body>"
        "<div id=clamp-300 class=clamp-host><div id=clamp-300-child "
        "class=clamp-child></div></div>"
        "<div id=clamp-400 class=clamp-host><div id=clamp-400-child "
        "class=clamp-child></div></div>"
        "<div id=clamp-500 class=clamp-host><div id=clamp-500-child "
        "class=clamp-child></div></div>"
        "<div id=clamp-inverted-host><div id=clamp-inverted></div></div>"
        "<div id=basis-host><div id=basis-a class=basis-child></div>"
        "<div id=basis-b class=basis-child></div></div>"
        "<div id=aspect-host><div id=aspect></div></div>"
        "<div id=supports-host><div id=supports-ratio "
        "style='--source-width:8197;--source-height:4611'>"
        "<a><picture><span id=nested-positioned-fill></span></picture></a>"
        "</div></div>"
        "<div id=height-definite-host><div id=height-definite "
        "class=mixed-height></div></div>"
        "<div id=height-indefinite-host><div id=height-indefinite "
        "class=mixed-height><div id=height-indefinite-content></div>"
        "</div></div>"
        "<div id=zero-host><div id=width-zero></div>"
        "<div id=width-auto></div><div id=max-zero></div>"
        "<div id=max-none></div></div>"
        "<div id=negative-width></div><div id=negative-min></div>"
        "<div id=negative-max></div><div id=negative-flex-host>"
        "<div id=negative-flex></div></div>"
        "<div id=invalid-typed></div><div id=invalid-unit></div>"
        "<div id=invalid-divide></div><div id=bounded-depth></div>"
        "<div id=bounded-arguments></div>"
        "</body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 23)
          && stylesheet_build(&sheet, budget, &document, 520)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 520));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    const LayoutNodeBox *clamp_300 = layout_box_for_node(
        &layout, find_id(root, "clamp-300-child"));
    const LayoutNodeBox *clamp_400 = layout_box_for_node(
        &layout, find_id(root, "clamp-400-child"));
    const LayoutNodeBox *clamp_500 = layout_box_for_node(
        &layout, find_id(root, "clamp-500-child"));
    const LayoutNodeBox *clamp_inverted = layout_box_for_node(
        &layout, find_id(root, "clamp-inverted"));
    const LayoutNodeBox *basis_a = layout_box_for_node(
        &layout, find_id(root, "basis-a"));
    const LayoutNodeBox *basis_b = layout_box_for_node(
        &layout, find_id(root, "basis-b"));
    const LayoutNodeBox *aspect = layout_box_for_node(
        &layout, find_id(root, "aspect"));
    const LayoutNodeBox *supports_ratio = layout_box_for_node(
        &layout, find_id(root, "supports-ratio"));
    const LayoutNodeBox *nested_positioned_fill = layout_box_for_node(
        &layout, find_id(root, "nested-positioned-fill"));
    const LayoutNodeBox *height_definite = layout_box_for_node(
        &layout, find_id(root, "height-definite"));
    const LayoutNodeBox *height_indefinite = layout_box_for_node(
        &layout, find_id(root, "height-indefinite"));
    const LayoutNodeBox *width_zero = layout_box_for_node(
        &layout, find_id(root, "width-zero"));
    const LayoutNodeBox *width_auto = layout_box_for_node(
        &layout, find_id(root, "width-auto"));
    const LayoutNodeBox *max_zero = layout_box_for_node(
        &layout, find_id(root, "max-zero"));
    const LayoutNodeBox *max_none = layout_box_for_node(
        &layout, find_id(root, "max-none"));
    const LayoutNodeBox *negative_width = layout_box_for_node(
        &layout, find_id(root, "negative-width"));
    const LayoutNodeBox *negative_min = layout_box_for_node(
        &layout, find_id(root, "negative-min"));
    const LayoutNodeBox *negative_max = layout_box_for_node(
        &layout, find_id(root, "negative-max"));
    const LayoutNodeBox *negative_flex = layout_box_for_node(
        &layout, find_id(root, "negative-flex"));
    const LayoutNodeBox *invalid_typed = layout_box_for_node(
        &layout, find_id(root, "invalid-typed"));
    const LayoutNodeBox *invalid_unit = layout_box_for_node(
        &layout, find_id(root, "invalid-unit"));
    const LayoutNodeBox *invalid_divide = layout_box_for_node(
        &layout, find_id(root, "invalid-divide"));
    const LayoutNodeBox *bounded_depth = layout_box_for_node(
        &layout, find_id(root, "bounded-depth"));
    const LayoutNodeBox *bounded_arguments = layout_box_for_node(
        &layout, find_id(root, "bounded-arguments"));

    /* The percentage arm remains reference-dependent until used-value time. */
    CHECK(clamp_300 != NULL && clamp_300->width == 130
          && clamp_400 != NULL && clamp_400->width == 158
          && clamp_500 != NULL && clamp_500->width == 159
          /* CSS clamp is max(MIN, min(VAL, MAX)); MIN wins when its
             bound is greater than MAX. */
          && clamp_inverted != NULL && clamp_inverted->width == 240);

    /* (398 - 3 * 16) / 3.5 is exactly 100 CSS pixels. */
    CHECK(basis_a != NULL && basis_b != NULL
          && basis_a->width == 100 && basis_b->width == 100
          && basis_b->x == basis_a->x + 100);

    /* Block-axis percentage padding uses the containing inline width. */
    CHECK(aspect != NULL && aspect->width == 320 && aspect->height == 180);

    /* Supports validates a pending var() declaration syntactically; the
       guarded math resolves later from the matched element's inline custom
       properties. */
    CHECK(stylesheet_supports_matches(
              &sheet, "(height:var(--unresolved))",
              strlen("(height:var(--unresolved))"))
          && !stylesheet_supports_matches(
              &sheet, "(tilefinch-unknown:var(--unresolved))",
              strlen("(tilefinch-unknown:var(--unresolved))"))
          && supports_ratio != NULL && supports_ratio->width == 480
          && supports_ratio->height == 270
          && nested_positioned_fill != NULL
          && nested_positioned_fill->x == supports_ratio->x
          && nested_positioned_fill->y == supports_ratio->y
          && nested_positioned_fill->width == 480
          && nested_positioned_fill->height == 270);
    bool painted_positioned_fill = false;
    if (nested_positioned_fill != NULL) {
        for (size_t i = nested_positioned_fill->command_start;
             i < nested_positioned_fill->command_end && i < layout.count;
             i++) {
            const DrawCommand *command = &layout.commands[i];
            if (command->type == DRAW_FILL_RECT
                && command->color == 0x123456
                && command->width == 480 && command->height == 270) {
                painted_positioned_fill = true;
            }
        }
    }
    CHECK(painted_positioned_fill);
    CHECK(sheet.math_program_count > 0 && sheet.math_program_count <= 256
          && sheet.math_instruction_count > 0
          && sheet.math_instruction_count <= 2048);
    size_t interned_programs = sheet.math_program_count;
    size_t interned_instructions = sheet.math_instruction_count;
    for (unsigned probe = 0; probe < 300; probe++) {
        char condition[96];
        int written = snprintf(condition, sizeof(condition),
                               "(width:calc(100%% - %upx))", probe + 1);
        CHECK(written > 0 && (size_t) written < sizeof(condition)
              && stylesheet_supports_matches(
                  &sheet, condition, (size_t) written));
    }
    CHECK(sheet.math_program_count == interned_programs
          && sheet.math_instruction_count == interned_instructions);
    lxb_dom_node_t *supports_ratio_node = find_id(root, "supports-ratio");
    CHECK(supports_ratio_node != NULL);
    (void) style_for_node(&sheet, supports_ratio_node, NULL);
    (void) style_for_node(&sheet, supports_ratio_node, NULL);
    CHECK(sheet.math_program_count == interned_programs
          && sheet.math_instruction_count == interned_instructions);

    /* A percentage height resolves only from a definite block-size. */
    CHECK(height_definite != NULL && height_definite->height == 245
          && height_indefinite != NULL && height_indefinite->height == 23);

    /* Zero is a valid used value, distinct from auto and from max:none. */
    CHECK(width_zero != NULL && width_zero->width == 0
          && width_auto != NULL && width_auto->width == 240
          && max_zero != NULL && max_zero->width == 0
          && max_none != NULL && max_none->width == 200);
    CHECK(negative_width != NULL && negative_width->width == 0
          && negative_min != NULL && negative_min->width == 20
          && negative_max != NULL && negative_max->width == 0
          /* A negative calc() flex basis clamps to zero too; flex sizing
             must not add a synthetic minimum absent from the author rule. */
          && negative_flex != NULL && negative_flex->width == 0);

    /* Invalid later declarations do not partially commit over valid ones. */
    CHECK(invalid_typed != NULL && invalid_typed->width == 73
          && invalid_unit != NULL && invalid_unit->width == 74
          /* A quotient by zero is as wide as a box gets. */
          && invalid_divide != NULL && invalid_divide->width > 100000);

    /* Neither nesting nor the number of arguments is short. */
    CHECK(bounded_depth != NULL && bounded_depth->width == 1
          && bounded_arguments != NULL && bounded_arguments->width == 1);

    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}
static int test_bounded_large_layout_values(Budget *budget)
{
    enum { TALL_BLOCK_COUNT = 2100, EXTENT_LIMIT = 1048575 };
    static const char prefix[] =
        "<!doctype html><style>body{margin:0}.tall{height:1048575px}"
        "#large-ratio{display:block;width:1048575px}</style><body>";
    static const char block[] = "<div class=tall></div>";
    static const char tail[] =
        "<div id=last-tall class=tall></div><img id=large-ratio></body>";
    size_t page_length = sizeof(prefix) - 1
        + (TALL_BLOCK_COUNT - 1) * (sizeof(block) - 1)
        + sizeof(tail) - 1;
    char *page = malloc(page_length + 1);
    CHECK(page != NULL);
    size_t at = 0;
    memcpy(page + at, prefix, sizeof(prefix) - 1);
    at += sizeof(prefix) - 1;
    for (size_t i = 1; i < TALL_BLOCK_COUNT; i++) {
        memcpy(page + at, block, sizeof(block) - 1);
        at += sizeof(block) - 1;
    }
    memcpy(page + at, tail, sizeof(tail) - 1);
    at += sizeof(tail) - 1;
    page[at] = '\0';
    CHECK(at == page_length);

    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, page_length, 257)
          && stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *last_tall = find_id(root, "last-tall");
    lxb_dom_node_t *large_ratio = find_id(root, "large-ratio");
    static unsigned char rgba[] = {0x12, 0x34, 0x56, 0xff};
    ImageResource item = {
        .node = large_ratio, .pixels = rgba,
        .width = 1, .height = EXTENT_LIMIT
    };
    ImageResources images = {.items = &item, .count = 1};
    CHECK(last_tall != NULL && large_ratio != NULL
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, &images, 480));
    const LayoutNodeBox *last_tall_box = layout_box_for_node(
        &layout, last_tall);
    const DrawCommand *large_ratio_command = NULL;
    for (size_t i = 0; i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        CHECK(command->x >= -EXTENT_LIMIT && command->x <= EXTENT_LIMIT
              && command->y >= -EXTENT_LIMIT && command->y <= EXTENT_LIMIT
              && command->width >= 0 && command->width <= EXTENT_LIMIT
              && command->height >= 0 && command->height <= EXTENT_LIMIT);
        if (command->type == DRAW_IMAGE && command->image == &item) {
            large_ratio_command = command;
        }
    }
    for (size_t i = 0; i < layout.node_box_count; i++) {
        const LayoutNodeBox *box = &layout.node_boxes[i];
        CHECK(box->x >= -EXTENT_LIMIT && box->x <= EXTENT_LIMIT
              && box->y >= -EXTENT_LIMIT && box->y <= EXTENT_LIMIT
              && box->width >= 0 && box->width <= EXTENT_LIMIT
              && box->height >= 0 && box->height <= EXTENT_LIMIT
              && box->content_height >= 0
              && box->content_height <= EXTENT_LIMIT);
    }
    CHECK(layout.height < 272 * 65
          && layout.performance.coordinate_clamps != 0u
          && layout.performance.coordinate_containments != 0u
          && layout.scroll_width == EXTENT_LIMIT
          && last_tall_box != NULL && last_tall_box->y == EXTENT_LIMIT
          && last_tall_box->height == 0
          && large_ratio_command != NULL
          && large_ratio_command->width == EXTENT_LIMIT
          && large_ratio_command->height == EXTENT_LIMIT);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    free(page);
    CHECK(budget->current == 0);
    return 0;
}

static int test_flex_basis_accumulation_saturates(Budget *budget)
{
    enum { CHILD_COUNT = 2060, EXTENT_LIMIT = 1048575 };
    static const char prefix[] =
        "<!doctype html><style>body{margin:0}#wide{display:flex;width:480px}"
        "#wide i{display:block;flex:0 0 1048575px;height:1px}"
        "</style><body><div id=wide>";
    static const char child[] = "<i></i>";
    static const char suffix[] = "</div></body>";
    size_t length = sizeof(prefix) - 1u
        + CHILD_COUNT * (sizeof(child) - 1u) + sizeof(suffix) - 1u;
    char *page = malloc(length + 1u);
    CHECK(page != NULL);
    size_t at = 0;
    memcpy(page + at, prefix, sizeof(prefix) - 1u);
    at += sizeof(prefix) - 1u;
    for (size_t i = 0; i < CHILD_COUNT; i++) {
        memcpy(page + at, child, sizeof(child) - 1u);
        at += sizeof(child) - 1u;
    }
    memcpy(page + at, suffix, sizeof(suffix));
    at += sizeof(suffix) - 1u;
    CHECK(at == length);

    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, length, 263)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    for (size_t i = 0; i < layout.node_box_count; i++) {
        const LayoutNodeBox *box = &layout.node_boxes[i];
        CHECK(box->x >= -EXTENT_LIMIT && box->x <= EXTENT_LIMIT
              && box->width >= 0 && box->width <= EXTENT_LIMIT);
    }
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    free(page);
    CHECK(budget->current == 0);
    return 0;
}
static int test_table_and_control_ua_box_models(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        "#full-table{width:100%;padding:2px}"
        "#control-line{width:480px;text-align:center}"
        "#wide-input{width:90%}</style><body>"
        "<table id=full-table><tr><td>TABLE</td></tr></table>"
        "<div id=control-line>Long label: <input id=wide-input></div>"
        "<div><input id=size-input size=35>"
        "<input id=search-submit type=submit value=Search></div>"
        "<div><button id=search-button>Search</button></div>"
        "</body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 19)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *table = find_id(root, "full-table");
    lxb_dom_node_t *input = find_id(root, "wide-input");
    lxb_dom_node_t *size_input = find_id(root, "size-input");
    lxb_dom_node_t *search_submit = find_id(root, "search-submit");
    const LayoutNodeBox *table_box = layout_box_for_node(&layout, table);
    const DrawCommand *label = text_command(&layout, "label:");
    const ControlRegion *input_control = NULL;
    const ControlRegion *size_control = NULL;
    const ControlRegion *submit_control = NULL;
    for (size_t i = 0; i < layout.control_count; i++) {
        if (layout.controls[i].node == input) {
            input_control = &layout.controls[i];
        } else if (layout.controls[i].node == size_input) {
            size_control = &layout.controls[i];
        } else if (layout.controls[i].node == search_submit) {
            submit_control = &layout.controls[i];
        }
    }
    ComputedStyle table_style = style_for_node(&sheet, table, NULL);
    ComputedStyle input_style = style_for_node(&sheet, input, NULL);
    CHECK(table != NULL && input != NULL && table_box != NULL
          && table_style.box_sizing_border_box
          && table_box->width == 480 && layout.scroll_width == 480
          && input_style.has_width && input_style.width_percent
          && !input_style.box_sizing_border_box
          && input_style.border.left == 2 && input_style.padding.left == 2
          && label != NULL && input_control != NULL
          && input_control->y > label->y
          && input_control->x == 20 && input_control->width == 440
          && size_control != NULL && size_control->width == 258
          && submit_control != NULL);
    /* A push button is as wide as a <button> with the same label: its
       measured text at the 13.33px control font plus 1px 6px padding and
       2px borders (Chromium: 58.25px). Its content box is one 1.15em line
       of the control font (21px tall, as in Chromium); so is the text
       field's (15 + 2px padding + 4px borders). */
    const LayoutNodeBox *button_box = layout_box_for_node(
        &layout, find_id(root, "search-button"));
    CHECK(button_box != NULL
          && submit_control->width == button_box->width
          && submit_control->height == 21
          && input_control->height == 21);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_all_inherit_and_static_action_shell(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>"
        ".parent{display:flex;flex-direction:column;align-items:center;"
        "color:#123456}.child{all:inherit;color:#654321}"
        ".module-loading{display:none;position:fixed;top:0}"
        ".column{display:flex;flex-direction:column;align-items:center;"
        "position:relative;width:200px;height:100px}"
        ".absolute{position:absolute;bottom:0;width:40px;height:10px}"
        ".fixed-outer{position:fixed;top:20px;width:80px;height:20px}"
        ".fixed-inner{position:fixed;top:20px;width:30px;height:10px}"
        "</style><body><div id=parent class=parent>"
        "<div id=child class=child>child</div></div>"
        "<div id=action class=module-loading><button>Menu</button></div>"
        "<div id=spinner class=module-loading>Loading</div>"
        "<div id=column class=column><div id=absolute class=absolute>A</div>"
        "</div><div class=fixed-outer>outer"
        "<span class=fixed-inner>inner</span></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, sizeof(page) - 1u, 19)
          && stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *parent = find_id(root, "parent");
    lxb_dom_node_t *child = find_id(root, "child");
    lxb_dom_node_t *action = find_id(root, "action");
    lxb_dom_node_t *spinner = find_id(root, "spinner");
    ComputedStyle parent_style = style_for_node(&sheet, parent, NULL);
    ComputedStyle child_style = style_for_node(
        &sheet, child, &parent_style);
    ComputedStyle action_before = style_for_node(&sheet, action, NULL);
    CHECK(parent != NULL && child != NULL && action != NULL && spinner != NULL
          && child_style.display == DISPLAY_FLEX
          && child_style.flex_direction == FLEX_COLUMN
          && child_style.align_items == ALIGN_CENTER
          && child_style.color == 0x654321
          && action_before.display == DISPLAY_NONE);
    stylesheet_enable_static_custom_element_fallback(&sheet);
    ComputedStyle action_after = style_for_node(&sheet, action, NULL);
    ComputedStyle spinner_after = style_for_node(&sheet, spinner, NULL);
    CHECK(action_after.display == DISPLAY_BLOCK
          && spinner_after.display == DISPLAY_NONE
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    const LayoutNodeBox *column_box = layout_box_for_node(
        &layout, find_id(root, "column"));
    const LayoutNodeBox *absolute_box = layout_box_for_node(
        &layout, find_id(root, "absolute"));
    CHECK(column_box != NULL && absolute_box != NULL);
    CHECK(absolute_box->x
          == column_box->x + (column_box->width - absolute_box->width) / 2);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* `all: unset` and `all: initial` reset every property but direction to
   its inherited or initial value (the Internet Archive's tile statistics
   reset their <ul> this way). The flag is part of a declaration's
   identity: an `li` rule with the same remaining declarations must not
   share the reset. */
static int test_all_unset_and_initial(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>"
        "ul.u{all:unset;list-style-type:none}li{list-style-type:none}"
        "#row{display:flex}p.i{all:initial}"
        "div.inh{color:#008000}</style><body><div class=inh id=inh>"
        "<ul class=u id=row><li id=a>a</li></ul>"
        "<ul class=u id=plain><li>c</li></ul><p class=i id=p>x</p></div>"
        "</body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    CHECK(document_parse(&document, budget, page, sizeof(page) - 1u, 19)
          && stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    ComputedStyle inh = style_for_node(&sheet, find_id(root, "inh"), NULL);
    ComputedStyle row = style_for_node(&sheet, find_id(root, "row"), &inh);
    ComputedStyle plain = style_for_node(
        &sheet, find_id(root, "plain"), &inh);
    ComputedStyle item = style_for_node(&sheet, find_id(root, "a"), &row);
    ComputedStyle reset = style_for_node(&sheet, find_id(root, "p"), &inh);
    CHECK(row.display == DISPLAY_FLEX && row.padding.left == 0
          && row.margin.top == 0);
    CHECK(plain.display == DISPLAY_INLINE && plain.padding.left == 0
          && plain.color == 0x008000u);
    CHECK(item.display == DISPLAY_BLOCK && item.list_item);
    CHECK(reset.display == DISPLAY_INLINE && reset.color == 0x000000u
          && reset.margin.top == 0);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* Flex, generated-box and intrinsic-width cases from the Internet
   Archive's search header: an inflexible zero-basis item keeps its content
   minimum out of its siblings' growth; a height:0 bold-width reservation
   ::before takes no room; a comment before a wrapped icon does not drop
   the space before it from a shrink-to-fit button. */
static int test_search_header_layout(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0;font-size:14px}"
        ".bar{display:flex;width:453px}.grow{flex:1 1 auto}"
        ".zero{flex:0 1 0%}.zero div{width:108px;height:10px}"
        ".tab{display:block;padding:6px 5px 2px}"
        ".tab::before{content:attr(data-sizing);display:block;"
        "font-weight:bold;height:0;overflow:hidden;visibility:hidden}"
        ".btn{display:inline-block}svg{width:10px;height:10px}"
        "</style><body>"
        "<div class=bar><div class=grow id=grow>Sort by</div>"
        "<div class=zero id=zero><div></div></div></div>"
        "<div class=tab id=sized data-sizing=All>All</div>"
        "<div class=tab id=plain>All</div>"
        "<div><span class=btn id=marked>Feedback "
        "<span><!--part--><svg></svg></span> <span><svg></svg></span>"
        "</span></div>"
        "<div><span class=btn id=unmarked>Feedback "
        "<span><svg></svg></span> <span><svg></svg></span></span></div>"
        "</body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, sizeof(page) - 1u, 19)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    const LayoutNodeBox *grow = layout_box_for_node(
        &layout, find_id(root, "grow"));
    const LayoutNodeBox *zero = layout_box_for_node(
        &layout, find_id(root, "zero"));
    const LayoutNodeBox *sized = layout_box_for_node(
        &layout, find_id(root, "sized"));
    const LayoutNodeBox *plain = layout_box_for_node(
        &layout, find_id(root, "plain"));
    const LayoutNodeBox *marked = layout_box_for_node(
        &layout, find_id(root, "marked"));
    const LayoutNodeBox *unmarked = layout_box_for_node(
        &layout, find_id(root, "unmarked"));
    CHECK(grow != NULL && zero != NULL && sized != NULL && plain != NULL
          && marked != NULL && unmarked != NULL);
    if (grow->width != 345 || zero->width != 108 || zero->x != 345
        || sized->height != plain->height
        || marked->width != unmarked->width
        || marked->height != unmarked->height)
        fprintf(stderr, "search header: grow=%d zero=%d@%d tab=%d/%d "
                "button=%dx%d/%dx%d\n", grow->width, zero->width, zero->x,
                sized->height, plain->height, marked->width,
                marked->height, unmarked->width, unmarked->height);
    CHECK(grow->width == 345 && zero->width == 108 && zero->x == 345);
    CHECK(sized->height == plain->height);
    CHECK(marked->width == unmarked->width
          && marked->height == unmarked->height);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_native_form_control_fidelity(Budget *budget)
{
    size_t baseline = budget->current;
    static const char page[] =
        "<!doctype html><html class=scheme><style>.scheme{color-scheme:dark}"
        "html,body{margin:0;padding:0}"
        ".row{display:flex;align-items:center;gap:6px}"
        "#slider{display:block;width:160px}"
        "#choice{display:block;width:140px;height:30px;padding:6px}"
        "#area{display:block;width:140px;height:50px;padding:6px}"
        "#transparent-parent{display:inline-block;position:relative;"
        "width:50px;height:44px;background:#febd69}"
        "#transparent-submit{position:absolute;inset:0;width:50px;height:44px;border:0;"
        "background-color:transparent;text-indent:-1000px}"
        "</style><div class=row><input id=check type=checkbox checked>"
        "<span>LABEL</span></div><input id=slider type=range value=40>"
        "<select id=choice><option>CHOICE</option></select>"
        "<textarea id=area>AREA-TEXT</textarea>"
        "<span><input id=disabled disabled value=NO></span>"
        "<span id=transparent-parent><input id=transparent-submit "
        "type=submit value=Go></span>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 117)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *check = find_id(root, "check");
    lxb_dom_node_t *slider = find_id(root, "slider");
    lxb_dom_node_t *choice = find_id(root, "choice");
    lxb_dom_node_t *area = find_id(root, "area");
    lxb_dom_node_t *disabled = find_id(root, "disabled");
    lxb_dom_node_t *transparent_submit = find_id(
        root, "transparent-submit");
    const LayoutNodeBox *check_box = layout_box_for_node(&layout, check);
    const LayoutNodeBox *slider_box = layout_box_for_node(&layout, slider);
    const LayoutNodeBox *choice_box = layout_box_for_node(&layout, choice);
    const LayoutNodeBox *area_box = layout_box_for_node(&layout, area);
    CHECK(check_box != NULL && check_box->width >= 18
          && check_box->height >= 18
          && slider_box != NULL && choice_box != NULL && area_box != NULL);
    CHECK(transparent_submit != NULL);

    ComputedStyle check_style = style_for_node(&sheet, check, NULL);
    CHECK(check_style.padding.left == 0 && check_style.padding.right == 0
          && check_style.border.left == 0 && check_style.border.right == 0
          && !check_style.has_background);

    size_t range_strokes = 0;
    for (size_t i = slider_box->command_start;
         i < slider_box->command_end && i < layout.count; i++) {
        if (layout.commands[i].type == DRAW_STROKE_RECT) range_strokes++;
    }
    CHECK(range_strokes == 0);

    size_t indicator_rows = 0;
    for (size_t i = choice_box->command_start;
         i < choice_box->command_end && i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        if (command->type == DRAW_FILL_RECT && command->height == 1
            && command->x >= choice_box->x + choice_box->width - 14) {
            indicator_rows++;
        }
    }
    CHECK(indicator_rows >= 4);

    const DrawCommand *area_text = NULL;
    size_t area_text_count = 0;
    for (size_t i = 0; i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        if (command->type == DRAW_TEXT && command->text != NULL
            && command->text_length == 9
            && memcmp(command->text, "AREA-TEXT", 9) == 0) {
            area_text = command;
            area_text_count++;
        }
    }
    ComputedStyle area_style = style_for_node(&sheet, area, NULL);
    CHECK(area_text_count == 1 && area_text != NULL
          && area_text->x == area_box->x + area_style.border.left
                             + area_style.padding.left
          && area_text->y == area_box->y + area_style.border.top
                             + area_style.padding.top);
    const DrawCommand *disabled_text = text_command(&layout, "NO");
    ComputedStyle disabled_style = style_for_node(
        &sheet, disabled, NULL);
    /* A disabled field is paler through its colors, not as a whole. */
    CHECK(disabled_style.opacity == 255 && disabled_text != NULL
          && disabled_style.color == 0x545454
          && disabled_text->color == 0x545454);
    ComputedStyle transparent_style = style_for_node(
        &sheet, transparent_submit, NULL);
    bool transparent_shell = false;
    bool indented_submit_text = false;
    for (size_t i = 0; i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        if (command->type == DRAW_FILL_RECT
            && command->width == 50 && command->height == 44) {
            transparent_shell = command->color == 0xfebd69;
        }
        if (command->type == DRAW_TEXT && command->text_length == 2
            && memcmp(command->text, "Go", 2) == 0) {
            indented_submit_text = command->x < -500;
        }
    }
    CHECK(!transparent_style.has_background && transparent_shell
          && indented_submit_text);

    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_positioned_range_caps(Budget *budget)
{
    enum { EXTRA = 4, COUNT = LAYOUT_FIXED_RANGE_LIMIT + EXTRA };
    char page[24576];
    size_t used = (size_t) snprintf(
        page, sizeof(page),
        "<!doctype html><style>html,body{margin:0}.f,.s{display:block;"
        "background:#000}"
        ".f{position:fixed;"
        "top:0;width:1px;height:1px}.s{position:sticky;top:0;"
        "width:1px;height:1px}</style><body>");
    for (size_t i = 0; i < COUNT && used < sizeof(page); i++) {
        int wrote = snprintf(page + used, sizeof(page) - used,
                             "<i class=f id=f%zu></i><b class=s></b>", i);
        CHECK(wrote > 0 && (size_t) wrote < sizeof(page) - used);
        used += (size_t) wrote;
    }
    CHECK(used + sizeof("</body>") <= sizeof(page));
    memcpy(page + used, "</body>", sizeof("</body>"));
    used += sizeof("</body>") - 1u;
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, used, 32)
          && stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *range_root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *first_fixed = find_id(range_root, "f0");
    ComputedStyle first_fixed_style = style_for_node(
        &sheet, first_fixed, NULL);
    if (first_fixed == NULL || !first_fixed_style.fixed_position) {
        fprintf(stderr, "positioned range fixture missing=%d fixed=%d\n",
                first_fixed == NULL, first_fixed_style.fixed_position);
    }
    CHECK(first_fixed != NULL && first_fixed_style.fixed_position
          && layout_build(
              &layout, budget, &document, &sheet, NULL, NULL, 480));
    /* A page keeps every sticky box. */
    if (layout.fixed_count != LAYOUT_FIXED_RANGE_LIMIT
        || layout.sticky_count != COUNT) {
        fprintf(stderr, "positioned range caps fixed=%zu sticky=%zu\n",
                layout.fixed_count, layout.sticky_count);
    }
    CHECK(layout.fixed_count == LAYOUT_FIXED_RANGE_LIMIT
          && layout.sticky_count == COUNT);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

/* Generated items are found by a walk per `order` value: past the cap the
   items keep their document order. */
static int test_flex_order_group_cap(Budget *budget)
{
    enum { COUNT = FLEX_ORDER_VALUE_LIMIT + 1u };
    char page[12288];
    size_t used = (size_t) snprintf(
        page, sizeof(page),
        "<!doctype html><style>html,body{margin:0}#host{display:flex;"
        "width:80px}#host>i{display:block;flex:0 0 1px;height:1px}"
        "#host::before{content:''}</style><div id=host>");
    for (size_t i = 0; i < COUNT && used < sizeof(page); i++) {
        int wrote = snprintf(
            page + used, sizeof(page) - used,
            "<i id=o%zu style=order:%zu></i>", i, COUNT - i);
        CHECK(wrote > 0 && (size_t) wrote < sizeof(page) - used);
        used += (size_t) wrote;
    }
    CHECK(used + sizeof("</div>") <= sizeof(page));
    memcpy(page + used, "</div>", sizeof("</div>"));
    used += sizeof("</div>") - 1u;
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, used, 24)
          && stylesheet_build(&sheet, budget, &document, 80)
          && layout_build(
              &layout, budget, &document, &sheet, NULL, NULL, 80));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    const LayoutNodeBox *first = layout_box_for_node(
        &layout, find_id(root, "o0"));
    const LayoutNodeBox *last = layout_box_for_node(
        &layout, find_id(root, "o32"));
    if (first == NULL || last == NULL || first->x != 0
        || last->x <= first->x) {
        fprintf(stderr, "flex order cap first=%d last=%d\n",
                first == NULL ? INT_MIN : first->x,
                last == NULL ? INT_MIN : last->x);
    }
    CHECK(first != NULL && last != NULL
          && first->x == 0 && last->x > first->x);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}

static int test_table_cell_vertical_alignment(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        "table{width:320px}tr{height:60px}td{padding:0}"
        ".marker{display:block;width:8px;height:20px}"
        "#top-cell{vertical-align:top}"
        "#bottom-cell{vertical-align:bottom}"
        "#author-section{vertical-align:bottom}"
        "#author-top{vertical-align:top}"
        "#legacy-override{vertical-align:bottom}"
        "#position-cell{vertical-align:bottom;position:relative}"
        "#positioned-marker{position:absolute;left:0;top:0}"
        "</style><body><table>"
        "<tbody id=default-section><tr id=default-row>"
        "<td id=middle-cell><span class=marker id=middle-marker></span></td>"
        "<td id=top-cell><span class=marker id=top-marker></span></td>"
        "<td id=bottom-cell><span class=marker id=bottom-marker></span></td>"
        "</tr></tbody>"
        "<tbody id=author-section><tr id=author-row>"
        "<td id=author-bottom><span class=marker id=author-bottom-marker></span></td>"
        "<td id=author-top><span class=marker id=author-top-marker></span></td>"
        "<td id=legacy-top valign=top><span class=marker id=legacy-top-marker></span></td>"
        "<td id=legacy-override valign=top><span class=marker id=legacy-override-marker></span></td>"
        "</tr></tbody>"
        "<tbody><tr id=position-row><td id=position-cell>"
        "<a class=marker id=positioned-marker href=/positioned></a>"
        "<span class=marker id=position-flow-marker></span>"
        "</td></tr></tbody></table></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 19)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *default_section = find_id(root, "default-section");
    lxb_dom_node_t *table = default_section == NULL
                            ? NULL : default_section->parent;
    lxb_dom_node_t *default_row = find_id(root, "default-row");
    lxb_dom_node_t *middle_cell = find_id(root, "middle-cell");
    lxb_dom_node_t *top_cell = find_id(root, "top-cell");
    lxb_dom_node_t *bottom_cell = find_id(root, "bottom-cell");
    lxb_dom_node_t *author_section = find_id(root, "author-section");
    lxb_dom_node_t *author_row = find_id(root, "author-row");
    lxb_dom_node_t *author_bottom = find_id(root, "author-bottom");
    lxb_dom_node_t *author_top = find_id(root, "author-top");
    lxb_dom_node_t *legacy_top = find_id(root, "legacy-top");
    lxb_dom_node_t *legacy_override = find_id(root, "legacy-override");
    lxb_dom_node_t *position_row = find_id(root, "position-row");
    lxb_dom_node_t *position_cell = find_id(root, "position-cell");
    lxb_dom_node_t *positioned_marker = find_id(root, "positioned-marker");
    CHECK(table != NULL && default_section != NULL && default_row != NULL
          && middle_cell != NULL && top_cell != NULL && bottom_cell != NULL
          && author_section != NULL && author_row != NULL
          && author_bottom != NULL && author_top != NULL
          && legacy_top != NULL && legacy_override != NULL
          && position_row != NULL && position_cell != NULL
          && positioned_marker != NULL);

    ComputedStyle table_style = style_for_node(&sheet, table, NULL);
    ComputedStyle default_section_style = style_for_node(
        &sheet, default_section, &table_style);
    ComputedStyle default_row_style = style_for_node(
        &sheet, default_row, &default_section_style);
    ComputedStyle middle_style = style_for_node(
        &sheet, middle_cell, &default_row_style);
    ComputedStyle top_style = style_for_node(
        &sheet, top_cell, &default_row_style);
    ComputedStyle bottom_style = style_for_node(
        &sheet, bottom_cell, &default_row_style);
    ComputedStyle author_section_style = style_for_node(
        &sheet, author_section, &table_style);
    ComputedStyle author_row_style = style_for_node(
        &sheet, author_row, &author_section_style);
    ComputedStyle author_bottom_style = style_for_node(
        &sheet, author_bottom, &author_row_style);
    ComputedStyle author_top_style = style_for_node(
        &sheet, author_top, &author_row_style);
    ComputedStyle legacy_top_style = style_for_node(
        &sheet, legacy_top, &author_row_style);
    ComputedStyle legacy_override_style = style_for_node(
        &sheet, legacy_override, &author_row_style);
    CHECK(default_section_style.display == DISPLAY_TABLE_ROW_GROUP
          && default_section_style.vertical_align == VERTICAL_MIDDLE
          && default_row_style.vertical_align == VERTICAL_MIDDLE
          && middle_style.vertical_align == VERTICAL_MIDDLE
          && top_style.vertical_align == VERTICAL_TOP
          && bottom_style.vertical_align == VERTICAL_BOTTOM
          && author_section_style.vertical_align == VERTICAL_BOTTOM
          && author_row_style.vertical_align == VERTICAL_BOTTOM
          && author_bottom_style.vertical_align == VERTICAL_BOTTOM
          && author_top_style.vertical_align == VERTICAL_TOP
          && legacy_top_style.vertical_align == VERTICAL_TOP
          && legacy_override_style.vertical_align == VERTICAL_BOTTOM);

    const LayoutNodeBox *default_row_box = layout_box_for_node(
        &layout, default_row);
    const LayoutNodeBox *author_row_box = layout_box_for_node(
        &layout, author_row);
    const LayoutNodeBox *middle_box = layout_box_for_node(
        &layout, middle_cell);
    const LayoutNodeBox *top_box = layout_box_for_node(&layout, top_cell);
    const LayoutNodeBox *bottom_box = layout_box_for_node(
        &layout, bottom_cell);
    const LayoutNodeBox *author_bottom_box = layout_box_for_node(
        &layout, author_bottom);
    const LayoutNodeBox *author_top_box = layout_box_for_node(
        &layout, author_top);
    const LayoutNodeBox *legacy_top_box = layout_box_for_node(
        &layout, legacy_top);
    const LayoutNodeBox *legacy_override_box = layout_box_for_node(
        &layout, legacy_override);
    const LayoutNodeBox *middle_marker = layout_box_for_node(
        &layout, find_id(root, "middle-marker"));
    const LayoutNodeBox *top_marker = layout_box_for_node(
        &layout, find_id(root, "top-marker"));
    const LayoutNodeBox *bottom_marker = layout_box_for_node(
        &layout, find_id(root, "bottom-marker"));
    const LayoutNodeBox *author_bottom_marker = layout_box_for_node(
        &layout, find_id(root, "author-bottom-marker"));
    const LayoutNodeBox *author_top_marker = layout_box_for_node(
        &layout, find_id(root, "author-top-marker"));
    const LayoutNodeBox *legacy_top_marker = layout_box_for_node(
        &layout, find_id(root, "legacy-top-marker"));
    const LayoutNodeBox *legacy_override_marker = layout_box_for_node(
        &layout, find_id(root, "legacy-override-marker"));
    const LayoutNodeBox *position_row_box = layout_box_for_node(
        &layout, position_row);
    const LayoutNodeBox *position_cell_box = layout_box_for_node(
        &layout, position_cell);
    const LayoutNodeBox *positioned_marker_box = layout_box_for_node(
        &layout, positioned_marker);
    const LayoutNodeBox *position_flow_marker = layout_box_for_node(
        &layout, find_id(root, "position-flow-marker"));
    const LinkRegion *positioned_link = NULL;
    for (size_t i = 0; i < layout.link_count; i++) {
        if (layout.links[i].node == positioned_marker) {
            positioned_link = &layout.links[i];
            break;
        }
    }
    CHECK(default_row_box != NULL && author_row_box != NULL
          && middle_box != NULL && top_box != NULL && bottom_box != NULL
          && author_bottom_box != NULL && author_top_box != NULL
          && legacy_top_box != NULL && legacy_override_box != NULL
          && middle_marker != NULL && top_marker != NULL
          && bottom_marker != NULL && author_bottom_marker != NULL
          && author_top_marker != NULL && legacy_top_marker != NULL
          && legacy_override_marker != NULL && position_row_box != NULL
          && position_cell_box != NULL && positioned_marker_box != NULL
          && position_flow_marker != NULL && positioned_link != NULL);
    CHECK(default_row_box->height == 60 && author_row_box->height == 60
          && middle_box->height == 60 && top_box->height == 60
          && bottom_box->height == 60 && author_bottom_box->height == 60
          && author_top_box->height == 60 && legacy_top_box->height == 60
          && legacy_override_box->height == 60
          && position_row_box->height == 60
          && position_cell_box->height == 60);
    CHECK(middle_marker->y == default_row_box->y + 20
          && top_marker->y == default_row_box->y
          && bottom_marker->y == default_row_box->y + 40
          && author_bottom_marker->y == author_row_box->y + 40
          && author_top_marker->y == author_row_box->y
          && legacy_top_marker->y == author_row_box->y
          && legacy_override_marker->y == author_row_box->y + 40
          && position_flow_marker->y == position_row_box->y + 40
          && positioned_marker_box->positioned_ancestor_distance != 0
          && positioned_marker_box->y == position_row_box->y
          && positioned_link->y == positioned_marker_box->y);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}
/* Shifting a vertically aligned cell's contents is scoped to that cell.
   Every middle-aligned (the tbody default) or bottom-aligned cell used to
   scan every box, link and control in the document, so a long table below
   a long article cost cells x document. Placement of the cell's boxes,
   links, controls, nested table and positioned children is unchanged. */
static const LinkRegion *shift_scope_link(const LayoutDocument *layout,
                                          const lxb_dom_node_t *node)
{
    for (size_t i = 0; i < layout->link_count; i++)
        if (layout->links[i].node == node) return &layout->links[i];
    return NULL;
}

static int test_table_cell_shift_scope(Budget *budget)
{
    enum { PREAMBLE = 300, ROWS = 20 };
    static char page[PREAMBLE * 48 + ROWS * 640 + 1024];
    size_t used = (size_t) snprintf(page, sizeof(page),
        "<!doctype html><style>body{margin:0;padding:0}"
        "table{width:400px;border-spacing:0}td{padding:0}"
        "tr.r{height:40px}.m{display:block;width:8px;height:10px}"
        ".b{vertical-align:bottom}.t{vertical-align:top}"
        ".rel{position:relative}.abs{position:absolute;left:0;top:0}"
        "input{display:block;width:30px;height:12px;padding:0;border:0}"
        "</style><body>");
    for (int i = 0; i < PREAMBLE; i++)
        used += (size_t) snprintf(page + used, sizeof(page) - used,
                                  "<p><a href=/p%d>p</a></p>", i);
    used += (size_t) snprintf(page + used, sizeof(page) - used, "<table>");
    for (int r = 0; r < ROWS; r++) {
        used += (size_t) snprintf(page + used, sizeof(page) - used,
            "<tr class=r id=row%d>"
            "<td><a class=m id=mid%d href=/m%d></a></td>"
            "<td class=b><a class=m id=bot%d href=/b%d></a></td>"
            "<td class=t><span class=m id=top%d></span></td>"
            "<td><input id=in%d></td>"
            "<td class=rel><a class='m abs' id=abs%d href=/a%d></a>"
            "<span class=m id=flow%d></span></td>"
            "<td><table id=inner%d><tr id=irow%d><td>"
            "<a class=m id=imid%d href=/i%d></a></td></tr></table></td>"
            "</tr>", r, r, r, r, r, r, r, r, r, r, r, r, r, r);
    }
    snprintf(page + used, sizeof(page) - used, "</table></body>");
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 19)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    for (int r = 0; r < ROWS; r++) {
        char id[16];
#define SHIFT_SCOPE_BOX(name, prefix) \
        snprintf(id, sizeof(id), prefix "%d", r); \
        lxb_dom_node_t *name##_node = find_id(root, id); \
        const LayoutNodeBox *name = layout_box_for_node(&layout, name##_node); \
        CHECK(name != NULL)
        SHIFT_SCOPE_BOX(row, "row");
        SHIFT_SCOPE_BOX(mid, "mid");
        SHIFT_SCOPE_BOX(bot, "bot");
        SHIFT_SCOPE_BOX(top, "top");
        SHIFT_SCOPE_BOX(input, "in");
        SHIFT_SCOPE_BOX(abs, "abs");
        SHIFT_SCOPE_BOX(flow, "flow");
        SHIFT_SCOPE_BOX(inner, "inner");
        SHIFT_SCOPE_BOX(irow, "irow");
        SHIFT_SCOPE_BOX(imid, "imid");
#undef SHIFT_SCOPE_BOX
        const LinkRegion *mid_link = shift_scope_link(&layout, mid_node);
        const LinkRegion *bot_link = shift_scope_link(&layout, bot_node);
        const LinkRegion *abs_link = shift_scope_link(&layout, abs_node);
        const LinkRegion *imid_link = shift_scope_link(&layout, imid_node);
        const ControlRegion *control = NULL;
        for (size_t i = 0; i < layout.control_count; i++)
            if (layout.controls[i].node == input_node)
                control = &layout.controls[i];
        CHECK(mid_link != NULL && bot_link != NULL && abs_link != NULL
              && imid_link != NULL && control != NULL);
        int inner_offset = (row->height - inner->height + 1) / 2;
        int inner_marker = (irow->height - imid->height + 1) / 2;
        if (row->height != 40 || mid->y != row->y + 15
            || mid_link->y != mid->y || bot->y != row->y + 30
            || bot_link->y != bot->y || top->y != row->y
            || input->y != row->y + 14 || control->y != input->y
            || flow->y != row->y + 15 || abs->y != row->y
            || abs_link->y != abs->y || inner->height != 10
            || inner->y != row->y + inner_offset
            || irow->y != inner->y
            || imid->y != irow->y + inner_marker
            || imid_link->y != imid->y) {
            fprintf(stderr,
                    "cell shift row %d: row %d+%d mid %d/%d bot %d/%d "
                    "top %d input %d/%d flow %d abs %d/%d inner %d+%d "
                    "irow %d imid %d/%d\n", r, row->y, row->height,
                    mid->y, mid_link->y, bot->y, bot_link->y, top->y,
                    input->y, control->y, flow->y, abs->y, abs_link->y,
                    inner->y, inner->height, irow->y, imid->y,
                    imid_link->y);
            CHECK(false);
        }
    }
    /* Work is per cell, not per document: the preamble's 300 boxes and
       links are never examined. */
    if (layout.performance.table_cell_shift_visits > (uint64_t) ROWS * 64u) {
        fprintf(stderr, "cell shift visits %llu for %d rows\n",
                (unsigned long long) layout.performance.table_cell_shift_visits,
                ROWS);
        CHECK(false);
    }
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}
/* Square border strokes are inserted ahead of their box's content once
   the box's height is known. The index fix-up after each insertion used to
   examine every node box and link in the document, so first layout was
   quadratic in bordered boxes. The strokes, the box ranges and the links
   inside the bordered boxes are unchanged. */
static int count_border_strokes(const LayoutDocument *layout,
                                const LayoutNodeBox *box, uint32_t color)
{
    int strokes = 0;
    for (size_t i = box->command_start; i < box->command_end; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_FILL_RECT && command->color == color)
            strokes++;
    }
    return strokes;
}

static bool link_inside_box(const LinkRegion *link, const LayoutNodeBox *box)
{
    return link != NULL && link->x >= box->x && link->y >= box->y
        && link->x + link->width <= box->x + box->width
        && link->y + link->height <= box->y + box->height;
}

/* Marker ordinals in paint order: every DRAW_TEXT that is a decimal
   number followed by a period. */
static size_t collect_decimal_markers(const LayoutDocument *layout,
                                      long *out, size_t capacity)
{
    size_t count = 0;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_TEXT || command->text == NULL
            || command->text_length < 2 || command->text_length > 15
            || command->text[command->text_length - 1u] != '.') continue;
        char text[16];
        memcpy(text, command->text, command->text_length - 1u);
        text[command->text_length - 1u] = '\0';
        char *end = NULL;
        long value = strtol(text, &end, 10);
        if (end == text || *end != '\0') continue;
        if (count < capacity) out[count] = value;
        count++;
    }
    return count;
}

/* Each <li> of an <ol> counted its ordinal from the list's first child (and
   a reversed list counted all its items first): a 4,000-item list took
   108 ms of host layout against 25 ms as a <ul>, and Wikipedia reference
   lists run to hundreds of items. Items now count on from the item before
   them, lists nested in items included, with the same ordinals; a count
   past INT_MAX stays there instead of overflowing. */
static int test_ordered_list_numbering_is_linear(Budget *budget)
{
    enum { ITEMS = 600 };
    static char page[ITEMS * 64 + 1024];
    static long markers[ITEMS * 4 + 16], expected[ITEMS * 4 + 16];
    for (int shape = 0; shape < 5; shape++) {
        size_t used = (size_t) snprintf(page, sizeof(page),
            "<!doctype html><style>body{margin:0}li{margin:0}</style><body>");
        size_t wanted = 0;
        if (shape == 0 || shape == 1 || shape == 2) {
            used += (size_t) snprintf(page + used, sizeof(page) - used,
                "<ol%s>", shape == 1 ? " reversed"
                : shape == 2 ? " reversed=reversed start=-3" : "");
            long next = shape == 0 ? 1 : shape == 1 ? ITEMS : -3;
            for (int i = 0; i < ITEMS; i++) {
                bool valued = shape == 2 && i == ITEMS / 2;
                used += (size_t) snprintf(page + used, sizeof(page) - used,
                    valued ? "<li value=40>i</li>" : "<li>i</li>");
                if (valued) next = 40;
                expected[wanted++] = next;
                next += shape == 0 ? 1 : -1;
            }
            used += (size_t) snprintf(page + used, sizeof(page) - used, "</ol>");
        } else if (shape == 3) {
            used += (size_t) snprintf(page + used, sizeof(page) - used, "<ol>");
            for (int i = 0; i < ITEMS / 4; i++) {
                used += (size_t) snprintf(page + used, sizeof(page) - used,
                    "<li>o<ol start=7><li>a</li><li>b</li><li>c</li></ol></li>");
                expected[wanted++] = i + 1;
                expected[wanted++] = 7;
                expected[wanted++] = 8;
                expected[wanted++] = 9;
            }
            used += (size_t) snprintf(page + used, sizeof(page) - used, "</ol>");
        } else {
            used += (size_t) snprintf(page + used, sizeof(page) - used,
                "<ol><li value=2147483646>a</li><li>b</li><li>c</li>"
                "</ol><ol reversed><li value=-2147483647>d</li><li>e</li>"
                "<li>f</li></ol>");
            static const long saturated[] = {
                2147483646L, 2147483647L, 2147483647L,
                -2147483647L, -2147483647L - 1L, -2147483647L - 1L
            };
            for (size_t k = 0; k < 6; k++) expected[wanted++] = saturated[k];
        }
        CHECK(used < sizeof(page));
        PocDocument document = {0};
        Stylesheet sheet = {0};
        LayoutDocument layout = {0};
        CHECK(document_parse(&document, budget, page, used, 20)
              && stylesheet_build(&sheet, budget, &document, 480)
              && layout_build(&layout, budget, &document, &sheet,
                              NULL, NULL, 480));
        size_t found = collect_decimal_markers(
            &layout, markers, sizeof(markers) / sizeof(markers[0]));
        size_t mismatch = found == wanted ? wanted : 0;
        for (size_t k = 0; found == wanted && k < wanted; k++)
            if (markers[k] != expected[k]) { mismatch = k; break; }
        uint64_t steps = layout.performance.list_marker_steps;
        bool linear = steps <= 4u * ITEMS + 64u;
        if (found != wanted || mismatch != wanted || !linear)
            fprintf(stderr, "ol shape %d: markers %zu of %zu, first "
                    "mismatch %zu (%ld, wanted %ld), steps %llu\n", shape,
                    found, wanted, mismatch,
                    mismatch < found ? markers[mismatch] : 0L,
                    mismatch < wanted ? expected[mismatch] : 0L,
                    (unsigned long long) steps);
        CHECK(found == wanted && mismatch == wanted);
        CHECK(linear);
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&document);
    }
    return 0;
}

/* RS-12: a general-sibling selector answers each sibling from the one
   before it, in linear work, and still matches exactly the paragraphs the
   rule selects. Text runs sit between the elements. */
static int test_general_sibling_selector_is_linear(Budget *budget)
{
    enum { ITEMS = 1200, GROUPS = 24 };
    static char page[ITEMS * 48 + 1024];
    static bool wanted[ITEMS];
    static bool painted[ITEMS];
    static const char *const shapes[] = {
        "no-anchor", "anchor-in-middle", "many-parents", "two-steps"
    };
    for (size_t shape = 0; shape < 4; shape++) {
        size_t used = (size_t) snprintf(page, sizeof(page),
            "<!doctype html><style>body{margin:0}p{margin:0}%s"
            "{color:#ff0000}</style><body>",
            shape == 3 ? ".a ~ .b ~ p" : "h3 ~ p");
        bool open = false, seen_a = false, seen_b = false, seen_h3 = false;
        for (size_t i = 0; i < ITEMS; i++) {
            if (shape == 2 && i % (ITEMS / GROUPS) == 0) {
                used += (size_t) snprintf(page + used, sizeof(page) - used,
                    "%s<div>\n", open ? "</div>" : "");
                open = true;
                seen_h3 = false;
                /* Group g's anchor comes after its g-th paragraph. */
            }
            size_t in_group = i % (ITEMS / GROUPS);
            size_t group = i / (ITEMS / GROUPS);
            if ((shape == 1 && i == ITEMS / 2)
                || (shape == 2 && in_group == group)) {
                used += (size_t) snprintf(page + used, sizeof(page) - used,
                    "<h3>h</h3>\n");
                seen_h3 = true;
            }
            if (shape == 3 && i == ITEMS / 5) {
                used += (size_t) snprintf(page + used, sizeof(page) - used,
                    "<i class=b>b</i>\n<i class=a>a</i>\n");
            }
            if (shape == 3 && i == ITEMS / 3) {
                used += (size_t) snprintf(page + used, sizeof(page) - used,
                    "<i class=b>b</i>\n");
                seen_a = seen_b = true;
            }
            used += (size_t) snprintf(page + used, sizeof(page) - used,
                "<p>p%zu</p>\n", i);
            wanted[i] = shape == 3 ? seen_a && seen_b : seen_h3;
        }
        if (open)
            used += (size_t) snprintf(page + used, sizeof(page) - used,
                "</div>");
        CHECK(used < sizeof(page));
        PocDocument document = {0};
        Stylesheet sheet = {0};
        LayoutDocument layout = {0};
        CHECK(document_parse(&document, budget, page, used, 20)
              && stylesheet_build(&sheet, budget, &document, 480));
        uint64_t visits = sheet.selector_sibling_visits;
        CHECK(layout_build(&layout, budget, &document, &sheet, NULL, NULL,
                           480));
        visits = sheet.selector_sibling_visits - visits;
        memset(painted, 0, sizeof(painted));
        size_t texts = 0, mismatches = 0, first = ITEMS;
        for (size_t at = 0; at < layout.count; at++) {
            const DrawCommand *command = &layout.commands[at];
            if (command->type != DRAW_TEXT || command->text_length < 2
                || command->text[0] != 'p') continue;
            size_t index = 0;
            for (uint32_t k = 1; k < command->text_length; k++)
                index = index * 10u + (size_t) (command->text[k] - '0');
            if (index >= ITEMS) continue;
            texts++;
            painted[index] = (command->color & 0xffffffu) == 0xff0000u;
        }
        for (size_t i = 0; i < ITEMS; i++) {
            if (painted[i] == wanted[i]) continue;
            if (first == ITEMS) first = i;
            mismatches++;
        }
        /* Each paragraph's question is a step or two, plus the
           elements and text runs before an anchor. */
        bool linear = visits <= 8u * ITEMS;
        if (texts != ITEMS || mismatches != 0 || !linear)
            fprintf(stderr, "general sibling %s: %zu texts, %zu "
                    "mismatches (first p%zu), sibling visits %llu\n",
                    shapes[shape], texts, mismatches, first,
                    (unsigned long long) visits);
        CHECK(texts == ITEMS && mismatches == 0);
        CHECK(linear);
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&document);
    }
    return 0;
}

static int test_border_insert_fixup_scope(Budget *budget)
{
    enum { PREAMBLE = 1000, BOXES = 1000 };
    static char page[PREAMBLE * 48 + BOXES * 160 + 512];
    size_t used = (size_t) snprintf(page, sizeof(page),
        "<!doctype html><style>body{margin:0;padding:0}"
        ".b{border:1px solid #888888}"
        ".i{display:inline-block;border:2px solid #ff0000}</style><body>");
    for (int i = 0; i < PREAMBLE; i++)
        used += (size_t) snprintf(page + used, sizeof(page) - used,
                                  "<p><a href=/p%d>p</a></p>", i);
    for (int i = 0; i < BOXES; i++)
        used += (size_t) snprintf(page + used, sizeof(page) - used,
            "<div class=b id=d%d><a id=a%d href=/a%d>outer</a> "
            "<span class=i><a id=c%d href=/c%d>inner</a></span></div>",
            i, i, i, i, i);
    snprintf(page + used, sizeof(page) - used, "</body>");
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 19)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *div = find_id(root, "d0");
    CHECK(div != NULL);
    for (int i = 0; i < BOXES; i++) {
        CHECK(div != NULL && div->type == LXB_DOM_NODE_TYPE_ELEMENT);
        lxb_dom_node_t *outer = div->first_child;
        lxb_dom_node_t *span = outer == NULL || outer->next == NULL
            ? NULL : outer->next->next;
        lxb_dom_node_t *inner = span == NULL ? NULL : span->first_child;
        const LayoutNodeBox *div_box = layout_box_for_node(&layout, div);
        const LayoutNodeBox *span_box = span == NULL
            ? NULL : layout_box_for_node(&layout, span);
        CHECK(div_box != NULL && span_box != NULL && inner != NULL);
        const LinkRegion *outer_link = shift_scope_link(&layout, outer);
        const LinkRegion *inner_link = shift_scope_link(&layout, inner);
        int div_strokes = count_border_strokes(&layout, div_box, 0x888888u);
        int span_strokes = count_border_strokes(&layout, span_box, 0xff0000u);
        if (span_box->command_start < div_box->command_start
            || span_box->command_end > div_box->command_end
            || div_strokes != 4 || span_strokes != 4
            || !link_inside_box(outer_link, div_box)
            || !link_inside_box(inner_link, span_box)) {
            fprintf(stderr, "border insert box %d: div %u..%u strokes %d "
                    "span %u..%u strokes %d links %d/%d\n", i,
                    div_box->command_start, div_box->command_end,
                    div_strokes, span_box->command_start,
                    span_box->command_end, span_strokes,
                    link_inside_box(outer_link, div_box),
                    link_inside_box(inner_link, span_box));
            CHECK(false);
        }
        div = div->next;
    }
    /* Two insertions per bordered div; each examines the most recent run of
       boxes, never the 1,000 preamble paragraphs and links. */
    if (layout.performance.command_insert_visits > (uint64_t) BOXES * 160u) {
        fprintf(stderr, "border insert visits %llu for %d boxes\n",
                (unsigned long long) layout.performance.command_insert_visits,
                BOXES);
        CHECK(false);
    }
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}
/* Every table in a layout gets column tracks, not only the first 32: the
   later ones fell back to equal shares of the row, ignoring content. */
static int test_table_tracks_past_slot_limit(Budget *budget)
{
    enum { TABLES = 48 };
    static char page[TABLES * 160 + 256];
    size_t used = (size_t) snprintf(page, sizeof(page),
        "<!doctype html><style>body{margin:0;padding:0}"
        "table{width:300px;border-spacing:0}td{padding:0}</style><body>");
    for (int t = 0; t < TABLES; t++)
        used += (size_t) snprintf(page + used, sizeof(page) - used,
            "<table><tr><td id=a%d>x</td>"
            "<td id=b%d>wide wide wide wide text</td></tr></table>", t, t);
    snprintf(page + used, sizeof(page) - used, "</body>");
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 19)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    const LayoutNodeBox *first_a = layout_box_for_node(
        &layout, find_id(root, "a0"));
    const LayoutNodeBox *first_b = layout_box_for_node(
        &layout, find_id(root, "b0"));
    CHECK(first_a != NULL && first_b != NULL
          && first_b->width > first_a->width);
    for (int t = 1; t < TABLES; t++) {
        char id[8];
        snprintf(id, sizeof(id), "a%d", t);
        const LayoutNodeBox *a = layout_box_for_node(&layout,
                                                     find_id(root, id));
        snprintf(id, sizeof(id), "b%d", t);
        const LayoutNodeBox *b = layout_box_for_node(&layout,
                                                     find_id(root, id));
        if (a == NULL || b == NULL || a->x != first_a->x
            || a->width != first_a->width || b->x != first_b->x
            || b->width != first_b->width) {
            fprintf(stderr, "table %d: a %d+%d b %d+%d, want a %d+%d "
                    "b %d+%d\n", t, a ? a->x : -1, a ? a->width : -1,
                    b ? b->x : -1, b ? b->width : -1, first_a->x,
                    first_a->width, first_b->x, first_b->width);
            CHECK(false);
        }
    }
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == 0);
    return 0;
}
static int fallback_command_baseline(const LayoutDocument *layout,
                                     const char *wanted)
{
    size_t wanted_length = strlen(wanted);
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_TEXT
            && command->text_length == wanted_length
            && memcmp(command->text, wanted, wanted_length) == 0) {
            /* Without fonts, inline layout puts the baseline three
               quarters down the line box (line_text_baseline). */
            return command->y + command->height * 3 / 4;
        }
    }
    return -1;
}
static uint32_t command_color(const LayoutDocument *layout,
                              const char *wanted)
{
    size_t wanted_length = strlen(wanted);
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_TEXT
            && command->text_length == wanted_length
            && memcmp(command->text, wanted, wanted_length) == 0) {
            return command->color;
        }
    }
    return UINT32_MAX;
}
static uint16_t command_opacity(const LayoutDocument *layout,
                                const char *wanted)
{
    size_t wanted_length = strlen(wanted);
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_TEXT
            && command->text_length == wanted_length
            && memcmp(command->text, wanted, wanted_length) == 0) {
            return command->opacity_scale;
        }
    }
    return UINT16_MAX;
}
static uint16_t fill_opacity(const LayoutDocument *layout, uint32_t color)
{
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_FILL_RECT && command->color == color) {
            return command->opacity_scale;
        }
    }
    return UINT16_MAX;
}
static bool deep_layout_append(char *html, size_t capacity, size_t *length,
                               const char *text)
{
    size_t text_length = strlen(text);
    if (*length > capacity || text_length > capacity - *length) return false;
    memcpy(html + *length, text, text_length);
    *length += text_length;
    html[*length] = '\0';
    return true;
}
static uint64_t deep_layout_signature(const LayoutDocument *layout,
                                      size_t *text_bytes)
{
    uint64_t hash = UINT64_C(1469598103934665603);
    *text_bytes = 0;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        const uint32_t values[] = {
            (uint32_t) command->type, (uint32_t) command->x,
            (uint32_t) command->y, (uint32_t) command->width,
            (uint32_t) command->height, command->color,
            command->text_length
        };
        for (size_t value = 0;
             value < sizeof(values) / sizeof(values[0]); value++) {
            hash ^= values[value];
            hash *= UINT64_C(1099511628211);
        }
        if (command->type != DRAW_TEXT || command->text == NULL) continue;
        *text_bytes += command->text_length;
        for (size_t at = 0; at < command->text_length; at++) {
            hash ^= (unsigned char) command->text[at];
            hash *= UINT64_C(1099511628211);
        }
    }
    hash ^= layout->node_box_count;
    hash *= UINT64_C(1099511628211);
    hash ^= layout->link_count;
    return hash;
}
static bool test_deep_layout_case(Budget *budget, DeepLayoutMode mode,
                                  size_t depth, bool require_target_box)
{
    size_t capacity = depth * 64u + 512u;
    char *html = malloc(capacity + 1u);
    if (html == NULL) return false;
    size_t length = 0;
    bool ok = deep_layout_append(
        html, capacity, &length, "<!doctype html><html><body>");
    if (ok && mode == DEEP_LAYOUT_FLEX_INTRINSIC) {
        ok = deep_layout_append(
            html, capacity, &length,
            "<div style='display:flex'><div style='width:max-content'>");
    }
    const char *open = mode == DEEP_LAYOUT_BLOCK ? "<div>x" : "<span>x";
    const char *target_open = mode == DEEP_LAYOUT_BLOCK
        ? "<div id='deep-target'>x" : "<span id='deep-target'>x";
    const char *close = mode == DEEP_LAYOUT_BLOCK ? "</div>" : "</span>";
    for (size_t i = 0; ok && i < depth; i++) {
        ok = deep_layout_append(
            html, capacity, &length, i + 1u == depth ? target_open : open);
    }
    if (ok) {
        ok = deep_layout_append(
            html, capacity, &length,
            "<script>not-visible</script>"
            "<span style='display:none'>not-visible</span>"
            "<a href='/deep'>tail</a>");
    }
    for (size_t i = 0; ok && i < depth; i++) {
        ok = deep_layout_append(html, capacity, &length, close);
    }
    if (ok && mode == DEEP_LAYOUT_FLEX_INTRINSIC) {
        ok = deep_layout_append(html, capacity, &length, "</div></div>");
    }
    if (ok) {
        ok = deep_layout_append(html, capacity, &length, "</body></html>");
    }
    uint64_t signatures[2] = {0};
    size_t command_counts[2] = {0}, node_box_counts[2] = {0};
    for (size_t run = 0; ok && run < 2; run++) {
        size_t baseline = budget->current;
        PocDocument document = {0};
        Stylesheet stylesheet = {0};
        LayoutDocument layout = {0};
        ok = document_parse(&document, budget, html, length, 17)
            && stylesheet_build(&stylesheet, budget, &document, 480)
            && layout_build(&layout, budget, &document, &stylesheet,
                            NULL, NULL, 480);
        size_t text_bytes = 0;
        if (ok) {
            signatures[run] = deep_layout_signature(&layout, &text_bytes);
            command_counts[run] = layout.count;
            node_box_counts[run] = layout.node_box_count;
            bool retained_deep_link = false;
            for (size_t i = 0; i < layout.link_count; i++) {
                if (layout.links[i].url_length == 5
                    && memcmp(layout.links[i].url, "/deep", 5) == 0) {
                    retained_deep_link = true;
                    break;
                }
            }
            lxb_dom_node_t *target = find_id(
                lxb_dom_interface_node(document.html), "deep-target");
            ok = text_bytes == depth + 4u && retained_deep_link
                && (!require_target_box
                    || layout_box_for_node(&layout, target) != NULL);
        }
        for (size_t i = 0; ok && i < layout.node_box_count; i++) {
            for (size_t j = i + 1; j < layout.node_box_count; j++) {
                if (layout.node_boxes[i].node == layout.node_boxes[j].node) {
                    ok = false;
                    break;
                }
            }
        }
        layout_destroy(&layout);
        stylesheet_destroy(&stylesheet);
        document_destroy(&document);
        if (budget->current != baseline) ok = false;
    }
    free(html);
    return ok && signatures[0] == signatures[1]
        && command_counts[0] == command_counts[1]
        && node_box_counts[0] == node_box_counts[1];
}
static int test_overflow_wrap_correctness(Budget *budget)
{
    size_t baseline = budget->current;
    static const char page[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        ".wrap{display:block;font-family:monospace}"
        "#break-line{width:140px;word-wrap:BrEaK-WoRd}"
        "#overlong,#nowrap{width:40px;word-wrap:break-word}"
        "#nowrap{white-space:nowrap}"
        "#nowrap-group-line{width:80px}#nowrap-group{white-space:nowrap}"
        ".inline-word{width:96px;font-size:16px}"
        ".minimum{display:flex;width:80px}"
        ".minimum>.target{display:block;flex:1 1 0}"
        ".minimum>.fixed{display:block;flex:0 0 40px;width:40px;min-width:0}"
        "#any-item{overflow-wrap:anywhere}"
        "#break-item{overflow-wrap:break-word}"
        "#invalid{overflow-wrap:anywhere;word-wrap:not-anywhere}"
        "#invalid-only{overflow-wrap:not-anywhere}"
        "#normal{word-wrap:normal}"
        "</style><body>"
        "<div id=break-line class=wrap>AAAA <span id=inherited>"
        "BBBBBBBBBB</span></div>"
        "<div id=overlong class=wrap>CCCCCCCCCCCC</div>"
        "<div id=nowrap class=wrap>DDDDDDDDDDDD</div>"
        "<div id=nowrap-group-line class=wrap>AAAA "
        "<span id=nowrap-group>BBBB GGGG</span></div>"
        "<div id=split-punctuation class='wrap inline-word'>JJJJ "
        "<span>(<a href='/word'><b>KKKK</b></a>)</span></div>"
        "<div id=split-word class='wrap inline-word'>LLLL "
        "<span>MM<em>NN</em>OO</span></div>"
        "<div id=spaced-word class='wrap inline-word'>PPPP "
        "<span>QQ <em>RR</em></span></div>"
        "<div class=minimum><span id=any-item class=target>EEEEE</span>"
        "<span class=fixed></span></div>"
        "<div class=minimum><span id=break-item class=target>FFFFF</span>"
        "<span class=fixed></span></div>"
        "<div id=invalid></div><div id=invalid-only></div>"
        "<div id=normal></div></body>";
    PocDocument document;
    Stylesheet sheet;
    LayoutDocument layout;
    CHECK(sizeof(OverflowWrap) == 1
          && document_parse(&document, budget, page, strlen(page), 19)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));

    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *break_line = find_id(root, "break-line");
    lxb_dom_node_t *inherited = find_id(root, "inherited");
    lxb_dom_node_t *overlong = find_id(root, "overlong");
    lxb_dom_node_t *nowrap = find_id(root, "nowrap");
    lxb_dom_node_t *nowrap_group_line = find_id(
        root, "nowrap-group-line");
    lxb_dom_node_t *any_item = find_id(root, "any-item");
    lxb_dom_node_t *break_item = find_id(root, "break-item");
    lxb_dom_node_t *invalid = find_id(root, "invalid");
    lxb_dom_node_t *invalid_only = find_id(root, "invalid-only");
    lxb_dom_node_t *normal = find_id(root, "normal");
    CHECK(break_line != NULL && inherited != NULL && overlong != NULL
          && nowrap != NULL && nowrap_group_line != NULL
          && any_item != NULL && break_item != NULL
          && invalid != NULL && invalid_only != NULL && normal != NULL);

    ComputedStyle break_line_style = style_for_node(
        &sheet, break_line, NULL);
    ComputedStyle inherited_style = style_for_node(
        &sheet, inherited, &break_line_style);
    ComputedStyle invalid_style = style_for_node(&sheet, invalid, NULL);
    ComputedStyle invalid_only_style = style_for_node(
        &sheet, invalid_only, NULL);
    ComputedStyle normal_style = style_for_node(&sheet, normal, NULL);
    CHECK(computed_style_overflow_wrap(&break_line_style)
              == OVERFLOW_WRAP_BREAK_WORD
          && computed_style_overflow_wrap(&inherited_style)
              == OVERFLOW_WRAP_BREAK_WORD
          && computed_style_overflow_wrap(&invalid_style)
              == OVERFLOW_WRAP_ANYWHERE
          && computed_style_overflow_wrap(&invalid_only_style)
              == OVERFLOW_WRAP_NORMAL
          && computed_style_overflow_wrap(&normal_style)
              == OVERFLOW_WRAP_NORMAL);

    const LayoutNodeBox *break_line_box = layout_box_for_node(
        &layout, break_line);
    const LayoutNodeBox *overlong_box = layout_box_for_node(
        &layout, overlong);
    const LayoutNodeBox *nowrap_box = layout_box_for_node(&layout, nowrap);
    const LayoutNodeBox *nowrap_group_line_box = layout_box_for_node(
        &layout, nowrap_group_line);
    const LayoutNodeBox *any_item_box = layout_box_for_node(
        &layout, any_item);
    const LayoutNodeBox *break_item_box = layout_box_for_node(
        &layout, break_item);
    const DrawCommand *prefix = text_command(&layout, "AAAA");
    const DrawCommand *next_word = text_command(&layout, "BBBBBBBBBB");
    const DrawCommand *nowrap_word = text_command(
        &layout, "DDDDDDDDDDDD");
    const DrawCommand *group_prefix = text_command(&layout, "AAAA");
    const DrawCommand *group_first = text_command(&layout, "BBBB");
    CHECK(break_line_box != NULL && overlong_box != NULL
          && nowrap_box != NULL && nowrap_group_line_box != NULL
          && any_item_box != NULL
          && break_item_box != NULL && prefix != NULL && next_word != NULL
          && next_word->x == break_line_box->x
          && next_word->y > prefix->y
          && next_word->x + next_word->width
             <= break_line_box->x + break_line_box->width
          && nowrap_word != NULL
          && nowrap_word->x + nowrap_word->width
             > nowrap_box->x + nowrap_box->width
          && group_prefix != NULL && group_first != NULL
          && group_first->x == nowrap_group_line_box->x
          && group_first->y > group_prefix->y);
    const DrawCommand *word_prefix = text_command(&layout, "LLLL");
    const DrawCommand *word_first = text_command(&layout, "MM");
    const DrawCommand *word_middle = text_command(&layout, "NN");
    const DrawCommand *word_last = text_command(&layout, "OO");
    const DrawCommand *punctuation_prefix = text_command(&layout, "JJJJ");
    const DrawCommand *punctuation_word = text_command(&layout, "KKKK");
    const DrawCommand *punctuation_open = text_command(&layout, "(");
    const DrawCommand *punctuation_close = text_command(&layout, ")");
    const DrawCommand *spaced_prefix = text_command(&layout, "PPPP");
    const DrawCommand *spaced_first = text_command(&layout, "QQ");
    const DrawCommand *spaced_last = text_command(&layout, "RR");
    CHECK(word_prefix != NULL && word_first != NULL && word_middle != NULL
          && word_last != NULL && word_first->y > word_prefix->y
          && word_first->y == word_middle->y && word_middle->y == word_last->y
          && punctuation_prefix != NULL && punctuation_open != NULL
          && punctuation_word != NULL && punctuation_close != NULL
          && punctuation_open->y > punctuation_prefix->y
          && punctuation_open->y == punctuation_word->y
          && punctuation_word->y == punctuation_close->y
          && spaced_prefix != NULL && spaced_first != NULL && spaced_last != NULL
          && spaced_prefix->y == spaced_first->y
          && spaced_first->y < spaced_last->y);

    size_t overlong_pieces = 0;
    bool overlong_contained = true;
    for (size_t i = 0; i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        if (command->type != DRAW_TEXT || command->text_length == 0) continue;
        bool all_c = true;
        for (size_t j = 0; j < command->text_length; j++) {
            if (command->text[j] != 'C') {
                all_c = false;
                break;
            }
        }
        if (!all_c) continue;
        overlong_pieces++;
        overlong_contained = overlong_contained
            && command->x >= overlong_box->x
            && command->x + command->width
               <= overlong_box->x + overlong_box->width;
    }
    CHECK(overlong_pieces > 1 && overlong_contained
          && any_item_box->width == 40
          && break_item_box->width > any_item_box->width);

    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_calculated_unitless_line_height(Budget *budget)
{
    size_t baseline = budget->current;
    static const char page[] =
        "<!doctype html><style>"
        "#large{font-size:36px;--lh-a:2.5;--lh-b:2.25;"
        "line-height:calc(var(--lh-a)/var(--lh-b))}"
        "#small{font-size:12px;--lh:calc(1/.75);line-height:var(--lh)}"
        "</style><div id=large>LARGE</div><div id=small>SMALL</div>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    CHECK(document_parse(&document, budget, page, sizeof(page) - 1, 17)
          && stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *large_node = find_id(root, "large");
    lxb_dom_node_t *small_node = find_id(root, "small");
    ComputedStyle large = style_for_node(&sheet, large_node, NULL);
    ComputedStyle small = style_for_node(&sheet, small_node, NULL);
    CHECK(large_node != NULL && small_node != NULL
          && large.font_size == 36 && large.line_height == 40
          && small.font_size == 12 && small.line_height == 16);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

typedef struct {
    size_t boxes;
    size_t commands;
    size_t text_commands;
    uint64_t style_resolutions;
    uint64_t text_segments;
    uint64_t intrinsic_visits;
    bool found_text;
} HiddenMarkupCost;

static bool hidden_markup_layout_cost(Budget *budget, const char *body,
                                      HiddenMarkupCost *cost,
                                      const char *probe_text)
{
    char page[24576];
    int written = snprintf(page, sizeof(page),
        "<!doctype html><style>.row{padding:2px;border:1px solid #ccc}"
        ".row b{font-weight:bold}.closed-by-class{display:none}</style>"
        "<body><p>VISIBLE paragraph</p>%s</body>", body);
    if (written < 0 || (size_t) written >= sizeof(page)) return false;
    size_t baseline = budget->current;
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout;
    if (!document_parse(&document, budget, page, (size_t) written, 17)
        || !stylesheet_build(&sheet, budget, &document, 480)
        || !layout_build(&layout, budget, &document, &sheet, NULL, NULL,
                         480)) return false;
    *cost = (HiddenMarkupCost) {
        .boxes = layout.node_box_count,
        .commands = layout.count,
        .style_resolutions = layout.performance.style_resolutions,
        .text_segments = layout.performance.ascii_text_segments,
        .intrinsic_visits = layout.performance.intrinsic_width_visits
                            + layout.performance.intrinsic_min_visits
    };
    for (size_t i = 0; i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        if (command->type != DRAW_TEXT) continue;
        cost->text_commands++;
        if (probe_text != NULL && command->text != NULL
            && strstr(command->text, probe_text) != NULL) {
            cost->found_text = true;
        }
    }
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    return budget->current == baseline;
}

/* chatgpt.com ships ~340 hidden non-SVG nodes (closed dialogs, a hidden
   sidebar) and a 335-node SVG sprite. Hidden markup must cost one style
   resolution for its root and nothing else: no boxes, no draw commands,
   no text segments or glyph work, no intrinsic measurement. SVG <symbol>
   and <defs> content renders only through <use>. An open dialog, however,
   is ordinary content, including the common valueless `<dialog open>`. */
static int test_hidden_markup_costs_nothing(Budget *budget)
{
    char rows[12288];
    size_t used = 0;
    for (unsigned i = 0; i < 120; i++) {
        int written = snprintf(rows + used, sizeof(rows) - used,
            "<div class=row><b>HIDDENTEXT %u</b><a href=#r%u>go</a></div>",
            i, i);
        CHECK(written > 0 && (size_t) written < sizeof(rows) - used);
        used += (size_t) written;
    }
    char body[16384];
    HiddenMarkupCost base = {0};
    CHECK(hidden_markup_layout_cost(budget, "", &base, NULL));
    CHECK(base.boxes != 0 && base.text_commands != 0);
    static const char *const wrappers[][2] = {
        {"<div style='display:none'>", "</div>"},
        {"<div class=closed-by-class>", "</div>"},
        {"<div hidden>", "</div>"},
        {"<dialog>", "</dialog>"},
        {"<dialog hidden open>", "</dialog>"},
        {"<template>", "</template>"},
    };
    for (size_t w = 0; w < sizeof(wrappers) / sizeof(wrappers[0]); w++) {
        int written = snprintf(body, sizeof(body), "%s%s%s",
                               wrappers[w][0], rows, wrappers[w][1]);
        CHECK(written > 0 && (size_t) written < sizeof(body));
        HiddenMarkupCost hidden = {0};
        CHECK(hidden_markup_layout_cost(budget, body, &hidden,
                                        "HIDDENTEXT"));
        if (hidden.found_text || hidden.boxes != base.boxes || hidden.commands != base.commands
            || hidden.text_commands != base.text_commands
            || hidden.text_segments != base.text_segments
            || hidden.intrinsic_visits != base.intrinsic_visits
            || hidden.style_resolutions > base.style_resolutions + 1u) {
            fprintf(stderr, "hidden markup %s: boxes %zu/%zu commands "
                    "%zu/%zu segments %llu/%llu styles %llu/%llu\n",
                    wrappers[w][0], hidden.boxes, base.boxes,
                    hidden.commands, base.commands,
                    (unsigned long long) hidden.text_segments,
                    (unsigned long long) base.text_segments,
                    (unsigned long long) hidden.style_resolutions,
                    (unsigned long long) base.style_resolutions);
            CHECK(false);
        }
    }
    /* A zero-size sprite sheet whose symbols (with text) are only defined.
       Its <svg> is one replaced box; nothing inside is laid out. */
    char sprite[8192];
    used = 0;
    for (unsigned i = 0; i < 40; i++) {
        int written = snprintf(sprite + used, sizeof(sprite) - used,
            "<symbol id=s%u viewBox='0 0 20 20'><path d='M0 0L%u 10Z'/>"
            "<text x=1 y=9>HIDDENTEXT %u</text></symbol>", i, i + 1u, i);
        CHECK(written > 0 && (size_t) written < sizeof(sprite) - used);
        used += (size_t) written;
    }
    HiddenMarkupCost empty_svg = {0};
    CHECK(hidden_markup_layout_cost(
        budget, "<svg width=0 height=0 aria-hidden=true><defs></defs></svg>",
        &empty_svg, NULL));
    static const char *const sprite_forms[][2] = {
        {"<svg width=0 height=0 aria-hidden=true><defs>", "</defs></svg>"},
        {"<svg width=0 height=0 aria-hidden=true>", "</svg>"},
    };
    for (size_t f = 0; f < 2; f++) {
        int written = snprintf(body, sizeof(body), "%s%s%s",
                               sprite_forms[f][0], sprite,
                               sprite_forms[f][1]);
        CHECK(written > 0 && (size_t) written < sizeof(body));
        HiddenMarkupCost cost = {0};
        CHECK(hidden_markup_layout_cost(budget, body, &cost, "HIDDENTEXT"));
        CHECK(!cost.found_text && cost.boxes == empty_svg.boxes
              && cost.commands == empty_svg.commands
              && cost.text_commands == base.text_commands
              && cost.text_segments == base.text_segments
              && cost.style_resolutions <= empty_svg.style_resolutions);
    }
    /* An open dialog is rendered, whether `open` carries a value or not. */
    static const char *const open_forms[] = {
        "<dialog open><b>OPENDIALOG</b></dialog>",
        "<dialog open=''><b>OPENDIALOG</b></dialog>",
    };
    for (size_t f = 0; f < 2; f++) {
        HiddenMarkupCost cost = {0};
        CHECK(hidden_markup_layout_cost(budget, open_forms[f], &cost,
                                        "OPENDIALOG"));
        CHECK(cost.found_text && cost.boxes > base.boxes
              && cost.text_commands > base.text_commands);
    }
    return 0;
}

/* Sparse properties set only by style attributes: no stylesheet rule
   mentions scroll snapping or the cursor, so only the inline declarations
   can open the sheet's layout presence gates for them. */
static int test_sparse_properties_from_inline_style(Budget *budget)
{
    size_t baseline = budget->current;
    static const char page[] =
        "<!doctype html><style>body{margin:0}</style><body>"
        "<div id=scroller style=\"display:block;width:120px;height:80px;"
        "overflow:auto;scroll-snap-type:y mandatory\">"
        "<div style=\"display:block;height:60px\"></div>"
        "<div id=target style=\"display:block;height:60px;"
        "scroll-snap-align:start;cursor:pointer\">T</div>"
        "<div style=\"display:block;height:60px\"></div></div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 94)
          && stylesheet_build(&sheet, budget, &document, 160)
          && layout_build(&layout, budget, &document, &sheet, NULL, NULL,
                          160));
    lxb_dom_node_t *target = find_id(
        lxb_dom_interface_node(document.html), "target");
    CHECK(target != NULL && layout.scroll_container_count == 1);
    CHECK(layout_cursor_for_node(&sheet, target) == LAYOUT_CURSOR_POINTER);
    CHECK(layout.scroll_snap_candidate_count == 1
          && sheet.has_scroll_interaction_rules && sheet.has_cursor_rules);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

static const DrawCommand *inline_modern_command(
    const LayoutDocument *layout, uint8_t type, uint32_t color,
    const char *text)
{
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type != type) continue;
        if (text != NULL
            ? command->text != NULL
              && command->text_length == strlen(text)
              && memcmp(command->text, text, strlen(text)) == 0
            : command->color == color) return command;
    }
    return NULL;
}

/* Width of the last text line inside one box. */
static int inline_modern_last_line_width(const LayoutDocument *layout,
                                         const LayoutNodeBox *box)
{
    int last_y = INT_MIN, width = 0;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_TEXT || command->y < box->y
            || command->y >= box->y + box->height) continue;
        if (command->y > last_y) {
            last_y = command->y;
            width = 0;
        }
        if (command->y == last_y && command->x + command->width - box->x
                                        > width)
            width = command->x + command->width - box->x;
    }
    return last_y == INT_MIN ? -1 : width;
}

static bool inline_modern_layouts_equal(const LayoutDocument *first,
                                        const LayoutDocument *second)
{
    if (first->count != second->count) return false;
    for (size_t i = 0; i < first->count; i++) {
        const DrawCommand *a = &first->commands[i];
        const DrawCommand *b = &second->commands[i];
        if (a->type != b->type || a->x != b->x || a->y != b->y
            || a->width != b->width || a->height != b->height
            || a->color != b->color || a->radius != b->radius
            || a->scale != b->scale || a->font_size != b->font_size
            || a->z_index != b->z_index
            || a->opacity_scale != b->opacity_scale
            || a->font_family != b->font_family
            || a->font_weight != b->font_weight
            || a->font_italic != b->font_italic
            || a->letter_spacing != b->letter_spacing
            || a->image_fit != b->image_fit
            || a->text_length != b->text_length) {
            fprintf(stderr, "inline modern: command %zu differs\n", i);
            return false;
        }
    }
    return true;
}

/* Properties the modern resolver handles, set only by style attributes:
   no stylesheet rule names any of them, so only the inline declarations
   can turn on the sheet's modern summary bits. The bits turn on during the
   first style pass, at the first element that declares one; that pass must
   lay out exactly like one whose sheet had every bit on from the start
   (text-size-adjust is the inherited case: #adjusted resolves against the
   percentage its parent declares, #before and #after are unaffected). */
static int test_modern_properties_from_inline_style(Budget *budget)
{
    size_t baseline = budget->current;
    static const char page[] =
        "<!doctype html><style>body{margin:0}"
        ".copy{display:block;width:120px;font-size:12px;line-height:14px}"
        ".sized{font-size:16px}</style><body>"
        "<div id=before class=sized>BEFORE</div>"
        "<div id=select style=\"user-select:none\">SELECT</div>"
        "<div id=move style=\"display:block;width:40px;height:20px;"
        "background:#123456;translate:10px 5px\"></div>"
        "<div id=turn style=\"display:block;width:40px;height:20px;"
        "rotate:90deg\">TURN</div>"
        "<div id=frost style=\"display:block;width:40px;height:20px;"
        "position:sticky;top:0;background:#abcdef;"
        "backdrop-filter:blur(4px)\"></div>"
        "<div id=corner style=\"display:block;width:40px;height:20px;"
        "background:#654321;border-start-start-radius:7px\"></div>"
        "<p id=normal class=copy>one two three four five six seven eight"
        " nine ten</p>"
        "<p id=balanced class=copy style=\"text-wrap:balance\">one two"
        " three four five six seven eight nine ten</p>"
        "<div id=adjust style=\"text-size-adjust:50%;font-size:20px\">"
        "ADJUST<span id=adjusted class=sized>CHILD</span></div>"
        "<div id=after class=sized>AFTER</div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    Stylesheet preset = {0};
    LayoutDocument layout = {0};
    LayoutDocument preset_layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 95)
          && stylesheet_build(&sheet, budget, &document, 480)
          && stylesheet_build(&preset, budget, &document, 480));
    CHECK(sheet.modern_property_mask == 0
          && sheet.modern_typography_mask == 0);
    preset.modern_property_mask = UINT32_MAX;
    preset.modern_typography_mask = UINT8_MAX;
    CHECK(layout_build(&layout, budget, &document, &sheet, NULL, NULL, 480)
          && layout_build(&preset_layout, budget, &document, &preset,
                          NULL, NULL, 480));
    CHECK(inline_modern_layouts_equal(&layout, &preset_layout));

    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *body_node = document_body_node(&document);
    ComputedStyle html_style = style_for_node(&sheet, body_node->parent,
                                              NULL);
    ComputedStyle body = style_for_node(&sheet, body_node, &html_style);
    ComputedStyle select = style_for_node(
        &sheet, find_id(root, "select"), &body);
    CHECK(computed_style_user_select(&select) == STYLE_USER_SELECT_NONE);

    const DrawCommand *move = inline_modern_command(
        &layout, DRAW_FILL_RECT, 0x123456, NULL);
    const LayoutNodeBox *move_box = layout_box_for_node(
        &layout, find_id(root, "move"));
    const DrawCommand *turn = inline_modern_command(
        &layout, DRAW_TEXT, 0, "TURN");
    const DrawCommand *frost = inline_modern_command(
        &layout, DRAW_FILL_RECT, 0xabcdef, NULL);
    const DrawCommand *corner = inline_modern_command(
        &layout, DRAW_FILL_RECT, 0x654321, NULL);
    const LayoutNodeBox *normal_box = layout_box_for_node(
        &layout, find_id(root, "normal"));
    const LayoutNodeBox *balanced_box = layout_box_for_node(
        &layout, find_id(root, "balanced"));
    const DrawCommand *before = inline_modern_command(
        &layout, DRAW_TEXT, 0, "BEFORE");
    const DrawCommand *adjust = inline_modern_command(
        &layout, DRAW_TEXT, 0, "ADJUST");
    const DrawCommand *adjusted = inline_modern_command(
        &layout, DRAW_TEXT, 0, "CHILD");
    const DrawCommand *after = inline_modern_command(
        &layout, DRAW_TEXT, 0, "AFTER");
    CHECK(move != NULL && move_box != NULL && turn != NULL
          && frost != NULL && corner != NULL && normal_box != NULL
          && balanced_box != NULL && before != NULL && adjust != NULL
          && adjusted != NULL && after != NULL);
    /* #move sits 40px (#turn, #frost) above #frost when untranslated. */
    CHECK(move->x == 10 && move->y == frost->y - 40 + 5
          && move_box->x == 10);
    CHECK(draw_command_rotation_quadrants(turn) == 1u);
    CHECK(draw_command_backdrop_blur(frost) == 3u);
    CHECK(style_border_radius_corner(corner->radius, 0) == 7
          && style_border_radius_corner(corner->radius, 1) == 0);
    CHECK(inline_modern_last_line_width(&layout, balanced_box)
          > inline_modern_last_line_width(&layout, normal_box));
    CHECK(before->font_size == 16 && adjust->font_size == 10
          && adjusted->font_size == 8 && after->font_size == 16);

    layout_destroy(&preset_layout);
    layout_destroy(&layout);
    stylesheet_destroy(&preset);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

/* Sheet rules retain a vendor alias under the standard name, but a style
   attribute keeps its spelling: the inline lookup must accept either, the
   later declaration winning as usual. */
static int test_vendor_aliases_in_style_attribute(Budget *budget)
{
    size_t baseline = budget->current;
    static const char page[] =
        "<!doctype html><style>body{margin:0}</style><body>"
        "<div id=alias style=\"-webkit-user-select:none\">A</div>"
        "<div id=later style=\"user-select:none;-webkit-user-select:text\">"
        "B</div>"
        "<div id=earlier style=\"-webkit-user-select:all;user-select:none\">"
        "C</div>"
        "<div id=frost style=\"display:block;width:40px;height:20px;"
        "position:sticky;top:0;background:#abcdef;"
        "-webkit-backdrop-filter:blur(2px)\"></div>"
        "<div style=\"-webkit-text-size-adjust:50%;font-size:20px\">"
        "ADJUST</div></body>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 96)
          && stylesheet_build(&sheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &sheet, NULL, NULL,
                          480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *body_node = document_body_node(&document);
    ComputedStyle html_style = style_for_node(&sheet, body_node->parent,
                                              NULL);
    ComputedStyle body = style_for_node(&sheet, body_node, &html_style);
    ComputedStyle alias = style_for_node(
        &sheet, find_id(root, "alias"), &body);
    ComputedStyle later = style_for_node(
        &sheet, find_id(root, "later"), &body);
    ComputedStyle earlier = style_for_node(
        &sheet, find_id(root, "earlier"), &body);
    CHECK(computed_style_user_select(&alias) == STYLE_USER_SELECT_NONE
          && computed_style_user_select(&later) == STYLE_USER_SELECT_TEXT
          && computed_style_user_select(&earlier)
             == STYLE_USER_SELECT_NONE);
    const DrawCommand *frost = inline_modern_command(
        &layout, DRAW_FILL_RECT, 0xabcdef, NULL);
    const DrawCommand *adjust = inline_modern_command(
        &layout, DRAW_TEXT, 0, "ADJUST");
    CHECK(frost != NULL && draw_command_backdrop_blur(frost) == 2u
          && adjust != NULL && adjust->font_size == 10);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_modern_mobile_css_interaction_and_presentation(Budget *budget)
{
    size_t baseline = budget->current;
    static const char page[] =
        "<!doctype html><style>:root{color-scheme:dark}"
        "html,body{margin:0;padding:0}"
        "#policy{user-select:none;touch-action:pan-x;text-wrap:balance;"
        "text-size-adjust:120%}"
        "#child{font-size:20px}"
        "#transform{display:block;width:40px;height:20px;"
        "background:#123456;translate:10px 5px;rotate:90deg;scale:2;"
        "box-sizing:border-box;"
        "isolation:isolate;border-start-start-radius:7px;"
        "border-start-end-radius:9px;border-end-start-radius:11px;"
        "border-end-end-radius:13px;backface-visibility:hidden;"
        "transform-style:preserve-3d;color-scheme:dark;"
        "border:2px solid transparent;"
        "border-image:linear-gradient(red,blue) 1}"
        "#transform-list{transform:translate(10px,5px) scale(2) "
        "rotate(.25turn)}"
        "#transform-matrix{transform:matrix(0,2,-2,0,7,9)}"
        "#transform-rejected{transform:translate(1px) rotate(45deg)}"
        "#rtl{direction:rtl;border-start-start-radius:17px}"
        ".copy{display:block;width:120px;font-size:12px;line-height:14px}"
        "#balanced{text-wrap:balance}#pretty{text-wrap:pretty}"
        "textarea{display:block;width:100px;height:40px;resize:both}"
        "@supports (translate:10px 20px) and (rotate:90deg) and "
        "(scale:2){#support{width:37px}}"
        "@supports (rotate:45px){#unsupported{display:none}}"
        "</style><div id=policy><span id=child>CHILD</span></div>"
        "<div id=transform>TURN</div><div id=transform-list></div>"
        "<div id=transform-matrix></div><div id=transform-rejected></div>"
        "<div id=rtl></div>"
        "<p id=normal class=copy>one two three four five six seven eight"
        " nine ten</p>"
        "<p id=balanced class=copy>one two three four five six seven eight"
        " nine ten</p>"
        "<p id=pretty class=copy>one two three four five six seven eight"
        " nine ten</p>"
        "<textarea id=editor>EDIT</textarea><i id=support></i>"
        "<i id=unsupported></i>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, page, strlen(page), 93)
          && stylesheet_build(&sheet, budget, &document, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *body_node = document_body_node(&document);
    lxb_dom_node_t *html_node = body_node == NULL ? NULL : body_node->parent;
    lxb_dom_node_t *policy_node = find_id(root, "policy");
    lxb_dom_node_t *child_node = find_id(root, "child");
    lxb_dom_node_t *transform_node = find_id(root, "transform");
    lxb_dom_node_t *transform_list_node = find_id(root, "transform-list");
    lxb_dom_node_t *transform_matrix_node = find_id(root, "transform-matrix");
    lxb_dom_node_t *transform_rejected_node = find_id(root, "transform-rejected");
    lxb_dom_node_t *rtl_node = find_id(root, "rtl");
    lxb_dom_node_t *editor_node = find_id(root, "editor");
    lxb_dom_node_t *support_node = find_id(root, "support");
    lxb_dom_node_t *unsupported_node = find_id(root, "unsupported");
    ComputedStyle policy = style_for_node(&sheet, policy_node, NULL);
    ComputedStyle html_style = style_for_node(&sheet, html_node, NULL);
    ComputedStyle child = style_for_node(&sheet, child_node, &policy);
    ComputedStyle transform = style_for_node(
        &sheet, transform_node, NULL);
    ComputedStyle transform_list = style_for_node(
        &sheet, transform_list_node, NULL);
    ComputedStyle transform_matrix = style_for_node(
        &sheet, transform_matrix_node, NULL);
    ComputedStyle transform_rejected = style_for_node(
        &sheet, transform_rejected_node, NULL);
    ComputedStyle rtl = style_for_node(&sheet, rtl_node, NULL);
    ComputedStyle support = style_for_node(&sheet, support_node, NULL);
    ComputedStyle unsupported = style_for_node(
        &sheet, unsupported_node, NULL);
    if ((sheet.modern_property_mask & UINT16_C(0xe000)) != UINT16_C(0xe000)
        || !html_style.has_background || html_style.background != 0x121212
        || html_style.color != 0xe8e8e8) {
        fprintf(stderr, "modern-static mask=%04x html-bg=%d/%06x color=%06x node=%p\n",
                sheet.modern_property_mask, html_style.has_background,
                html_style.background, html_style.color, (void *) html_node);
    }
    CHECK((sheet.modern_property_mask & STYLE_MODERN_USER_SELECT) != 0
          && (sheet.modern_property_mask & STYLE_MODERN_TOUCH_ACTION) != 0
          && (sheet.modern_property_mask & STYLE_MODERN_TEXT_SIZE_ADJUST) != 0
          && (sheet.modern_property_mask & STYLE_MODERN_RESIZE) != 0
          && (sheet.modern_property_mask & STYLE_MODERN_TEXT_WRAP) != 0
          && (sheet.modern_property_mask & STYLE_MODERN_TRANSLATE) != 0
          && (sheet.modern_property_mask & STYLE_MODERN_ROTATE) != 0
          && (sheet.modern_property_mask & STYLE_MODERN_SCALE) != 0
          && (sheet.modern_property_mask & STYLE_MODERN_ISOLATION) != 0
          && (sheet.modern_property_mask & STYLE_MODERN_LOGICAL_RADIUS) != 0
          && (sheet.modern_property_mask
              & STYLE_MODERN_BACKFACE_VISIBILITY) != 0
          && (sheet.modern_property_mask & STYLE_MODERN_TRANSFORM_STYLE) != 0
          && (sheet.modern_property_mask & STYLE_MODERN_COLOR_SCHEME) != 0
          && (sheet.modern_property_mask & STYLE_MODERN_BORDER_IMAGE) != 0
          && html_style.has_background
          && html_style.background == 0x121212
          && html_style.color == 0xe8e8e8);
    CHECK(computed_style_user_select(&policy) == STYLE_USER_SELECT_NONE
          && computed_style_user_select(&child) == STYLE_USER_SELECT_AUTO
          && policy.touch_action == STYLE_TOUCH_ACTION_PAN_X
          && computed_style_text_wrap(&policy) == STYLE_TEXT_WRAP_BALANCE
          && computed_style_font_size_fixed(&child) == 24 * 64);
    uint8_t border_alpha = 0;
    CHECK(stylesheet_border_color(
              &sheet, &transform, STYLE_BORDER_TOP, &border_alpha) == 0xff0000
          && border_alpha == 255
          && transform.has_transform && transform.transform_x == 10
          && transform.transform_y == 5
          && !transform.transform_x_percent
          && !transform.transform_y_percent
          && transform.transform_scale_q14 == 32768
          && transform.individual_rotate_quadrants == 1
          && computed_style_isolation_isolate(&transform));
    CHECK(transform_list.has_transform
          && transform_list.transform_x == 10
          && transform_list.transform_y == 5
          && transform_list.transform_scale_q14 == 32768
          && transform_list.individual_rotate_quadrants == 1
          && transform_matrix.has_transform
          && transform_matrix.transform_x == 7
          && transform_matrix.transform_y == 9
          && transform_matrix.transform_scale_q14 == 32768
          && transform_matrix.individual_rotate_quadrants == 1
          && transform_rejected.has_transform
          && transform_rejected.individual_rotate_quadrants == 0);
    const float *turn = style_transform_turn(&sheet, &transform_rejected);
    CHECK(turn != NULL && turn[0] > 0.707f && turn[0] < 0.7072f
          && turn[1] == turn[0] && turn[2] == -turn[1] && turn[3] == turn[0]);
    CHECK(style_border_radius_corner(transform.border_radius, 0) == 7
          && style_border_radius_corner(transform.border_radius, 1) == 9
          && style_border_radius_corner(transform.border_radius, 2) == 13
          && style_border_radius_corner(transform.border_radius, 3) == 11
          && style_border_radius_corner(rtl.border_radius, 1) == 17);
    CHECK(support.width == 37 && unsupported.display != DISPLAY_NONE
          && stylesheet_supports_matches(
                 &sheet, "(text-wrap:balance) and (isolation:isolate)",
                 strlen("(text-wrap:balance) and (isolation:isolate)"))
          && stylesheet_supports_matches(
                 &sheet, "(rotate:45deg)", strlen("(rotate:45deg)")));
    CHECK(layout_build(&layout, budget, &document, &sheet,
                       NULL, NULL, 480));
    const LayoutNodeBox *transform_box = layout_box_for_node(
        &layout, transform_node);
    const LayoutNodeBox *normal_box = layout_box_for_node(
        &layout, find_id(root, "normal"));
    const LayoutNodeBox *balanced_box = layout_box_for_node(
        &layout, find_id(root, "balanced"));
    const LayoutNodeBox *pretty_box = layout_box_for_node(
        &layout, find_id(root, "pretty"));
    const LayoutNodeBox *editor_box = layout_box_for_node(
        &layout, editor_node);
    CHECK(transform_box != NULL && transform_box->width == 40
          && transform_box->height == 80
          && transform_box->cssom_geometry_authoritative
          && normal_box != NULL && balanced_box != NULL
          && pretty_box != NULL && editor_box != NULL);
    bool rotated_text = false;
    for (size_t i = transform_box->command_start;
         i < transform_box->command_end && i < layout.count; i++) {
        if (layout.commands[i].type == DRAW_TEXT
            && draw_command_rotation_quadrants(&layout.commands[i]) == 1u) {
            rotated_text = true;
        }
    }
    bool resize_handle = false;
    for (size_t i = 0; i < layout.control_count; i++) {
        if (layout.controls[i].node == editor_node
            && layout.controls[i].type == CONTROL_RESIZE) {
            resize_handle = layout.controls[i].width > 0
                && layout.controls[i].height > 0;
        }
    }
    CHECK(rotated_text && resize_handle);

    int normal_last_width = 0, balanced_last_width = 0;
    int normal_last_y = INT_MIN, balanced_last_y = INT_MIN;
    for (size_t i = 0; i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        if (command->type != DRAW_TEXT
            || command->y < normal_box->y
            || command->y >= normal_box->y + normal_box->height) continue;
        if (command->y > normal_last_y) {
            normal_last_y = command->y;
            normal_last_width = 0;
        }
        if (command->y == normal_last_y) {
            int right = command->x + command->width - normal_box->x;
            if (right > normal_last_width) normal_last_width = right;
        }
    }
    for (size_t i = 0; i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        if (command->type != DRAW_TEXT
            || command->y < balanced_box->y
            || command->y >= balanced_box->y + balanced_box->height) {
            continue;
        }
        if (command->y > balanced_last_y) {
            balanced_last_y = command->y;
            balanced_last_width = 0;
        }
        if (command->y == balanced_last_y) {
            int right = command->x + command->width - balanced_box->x;
            if (right > balanced_last_width) balanced_last_width = right;
        }
    }
    CHECK(normal_last_y != INT_MIN && balanced_last_y != INT_MIN
          && balanced_last_width >= normal_last_width);

    layout_destroy(&layout);
    CHECK(document_control_resize_set(
              &document, editor_node, 180, 70)
          && layout_build(&layout, budget, &document, &sheet,
                          NULL, NULL, 480));
    editor_box = layout_box_for_node(&layout, editor_node);
    CHECK(editor_box != NULL && editor_box->width == 180
          && editor_box->height >= 70);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    /* Mathematical width division is not a word-break solution. A balanced
       heading must not acquire extra lines when a long word crosses the
       ideal partition. Sweep widths rather than depending on one font's
       exact glyph advances. */
    for (int width = 160; width <= 440; width += 8) {
        char headings[768];
        int written = snprintf(headings, sizeof(headings),
            "<style>p{width:%dpx;font-size:24px;line-height:28px}"
            "#balance{text-wrap:balance}</style>"
            "<p id=greedy>The Largest Reports From Our Local Town</p>"
            "<p id=balance>The Largest Reports From Our Local Town</p>",
            width);
        CHECK(written > 0 && (size_t) written < sizeof(headings));
        CHECK(document_parse(&document, budget, headings, (size_t) written, 93)
              && stylesheet_build(&sheet, budget, &document, 480)
              && layout_build(&layout, budget, &document, &sheet,
                              NULL, NULL, 480));
        root = lxb_dom_interface_node(document.html);
        const LayoutNodeBox *greedy = layout_box_for_node(
            &layout, find_id(root, "greedy"));
        const LayoutNodeBox *balanced = layout_box_for_node(
            &layout, find_id(root, "balance"));
        CHECK(greedy != NULL && balanced != NULL
              && balanced->height <= greedy->height);
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&document);
        CHECK(budget->current == baseline);
    }
    return 0;
}

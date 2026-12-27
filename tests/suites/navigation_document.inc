static bool test_inline_script_configured_source_allowance(void)
{
    const size_t padding = 600u * 1024u;
    static const char prefix[] = "<!doctype html><body><script>/*";
    static const char suffix[] =
        "*/document.body.setAttribute('data-large','yes')</script>"
        "<script>document.body.setAttribute('data-tail','yes')</script>";
    size_t length = sizeof(prefix) - 1 + padding + sizeof(suffix) - 1;
    char *html = malloc(length + 1);
    if (html == NULL) return false;
    memcpy(html, prefix, sizeof(prefix) - 1);
    memset(html + sizeof(prefix) - 1, ' ', padding);
    memcpy(html + sizeof(prefix) - 1 + padding, suffix, sizeof(suffix));
    ReferrerNavigationReplay fixture = {
        .document_url = "https://inline-allowance.test/",
        .stylesheet_url = "https://inline-allowance.test/unused.css",
        .html = html, .css = "", .response_referrer_policy = "",
        .stylesheet_request_policy = ""
    };
    char directory[128] = {0};
    bool written = write_referrer_navigation_replay(directory, &fixture);
    bool all_ok = written;
    /* Raised file allowance, file refusal, total refusal, disabled scripts. */
    for (unsigned lane = 0; written && lane < 4; lane++) {
        Budget budget;
        budget_init(&budget, 24u * MIB);
        NavigationSession navigation = {0};
        bool installed = budget_install_lexbor(&budget);
        char error[256] = {0};
        bool ready = installed && navigation_init(&navigation, &budget, 2)
            && fetch_trace_replay_begin(directory, error, sizeof(error));
        if (ready) {
            navigation_enable_scripts(&navigation, 6u * MIB, 1000);
            navigation_enable_document_scripts(
                &navigation, lane == 3 ? 0 : 4,
                lane == 2 ? 512u * 1024u : 2u * MIB,
                lane == 1 ? 512u * 1024u : MIB, 1000);
            navigation_set_stream_delivery(&navigation, 8192, 0, 0, 0, 0, 0);
        }
        uint64_t generation = ready ? navigation_begin(&navigation) : 0;
        bool loaded = ready && navigation_load_url(
            &navigation, generation, fixture.document_url, 2u * MIB,
            1000, 480, NULL, NULL, true);
        lxb_dom_node_t *body = loaded
            ? document_body_node(&navigation.page.document) : NULL;
        size_t large_length = 0, tail_length = 0;
        const char *large = body == NULL ? NULL
            : document_attribute(body, "data-large", &large_length);
        const char *tail = body == NULL ? NULL
            : document_attribute(body, "data-tail", &tail_length);
        bool ok = loaded && navigation.page.loaded
            && (lane == 0 ? large != NULL && large_length == 3
                          : large == NULL)
            && (lane == 3 ? tail == NULL : tail != NULL && tail_length == 3);
        if (!ok) fprintf(stderr,
            "inline allowance lane=%u loaded=%d large=%zu tail=%zu error=%s\n",
            lane, loaded, large_length, tail_length, navigation.last_error);
        if (ready) fetch_trace_end();
        if (installed) navigation_destroy(&navigation);
        ok = ok && budget.current == 0
            && budget_active_allocations(&budget, NULL) == 0;
        if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
        all_ok = all_ok && ok;
    }
    if (directory[0] != '\0') remove_referrer_navigation_replay(directory);
    free(html);
    return all_ok;
}

static bool test_parser_refusal_stops_speculative_preview_retries(void)
{
    static const char prefix[] =
        "<!doctype html><html><head><style>body{margin:0}p{height:30px}"
        "</style></head><body><script>globalThis.first=1</script>"
        "<p id=content>Visible content</p>";
    static const char suffix[] = "<p id=tail>Tail content</p>";
    static const char row[] = "<p>Visible content</p>";
    const size_t padding = 512u * (sizeof(row) - 1);
    size_t length = sizeof(prefix) - 1 + padding + sizeof(suffix) - 1;
    char *html = malloc(length + 1);
    if (html == NULL) return false;
    memcpy(html, prefix, sizeof(prefix) - 1);
    for (size_t i = 0; i < 512u; i++)
        memcpy(html + sizeof(prefix) - 1 + i * (sizeof(row) - 1),
               row, sizeof(row) - 1);
    memcpy(html + sizeof(prefix) - 1 + padding, suffix, sizeof(suffix));
    ReferrerNavigationReplay fixture = {
        .document_url = "https://preview-refusal.test/",
        .stylesheet_url = "https://preview-refusal.test/unused.css",
        .html = html, .css = "", .response_referrer_policy = "",
        .stylesheet_request_policy = ""
    };
    char directory[128] = {0}, error[256] = {0};
    bool written = write_referrer_navigation_replay(directory, &fixture);
    Budget budget;
    budget_init(&budget, 24u * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {0};
    bool ready = written && installed
        && navigation_init(&navigation, &budget, 2)
        && navigation_set_progressive_paint_hook(
            &navigation, capture_progressive_preview, &probe)
        && fetch_trace_replay_begin(directory, error, sizeof(error));
    if (ready) {
        navigation_enable_scripts(&navigation, 4u * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, MIB, MIB, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 64u * 1024u, 32u * 1024u,
            2, 64u * 1024u, 32u * 1024u, 128u * 1024u, 1000);
        navigation_set_stream_delivery(&navigation, 1024, 0, 0, 0, 0, 0);
        navigation_test_refuse_next_parser_checkpoint(
            NAVIGATION_TEST_PARSER_CHECKPOINT_METADATA);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(
        &navigation, generation, fixture.document_url, MIB, 1000,
        480, NULL, NULL, true);
    bool ok = loaded && navigation.page.loaded
        && navigation.performance.optional_work_sheds == 1
        && navigation.performance.streaming_preview_style_refresh_attempts == 0
        && test_find_id(lxb_dom_interface_node(navigation.page.document.html),
                        "tail") != NULL;
    if (!ok) fprintf(stderr,
        "preview refusal loaded=%d sheds=%zu speculative-style-retries=%zu\n",
        loaded, navigation.performance.optional_work_sheds,
        navigation.performance.streaming_preview_style_refresh_attempts);
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    ok = ok && budget.current == 0;
    if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
    if (directory[0] != '\0') remove_referrer_navigation_replay(directory);
    free(html);
    return ok;
}

static bool test_parser_blocking_script_classification(void)
{
    static const char html[] =
        "<!doctype html><body>"
        "<script id='inline'></script>"
        "<script id='classic' src='/a.js'></script>"
        "<script id='defer' src='/b.js' defer></script>"
        "<script id='async' src='/c.js' async></script>"
        "<script id='module' type='module'></script>"
        "<script id='inert' type='application/json'></script>"
        "</body></html>";
    Budget budget;
    budget_init(&budget, 16u * MIB);
    PocDocument document = {0};
    bool installed = budget_install_lexbor(&budget);
    bool parsed = installed && document_parse(
        &document, &budget, html, sizeof(html) - 1, 31);
    lxb_dom_node_t *root = parsed
        ? lxb_dom_interface_node(document.html) : NULL;
    bool inline_blocking = document_script_is_parser_blocking(
        test_find_id(root, "inline"));
    bool classic_blocking = document_script_is_parser_blocking(
        test_find_id(root, "classic"));
    bool defer_blocking = document_script_is_parser_blocking(
        test_find_id(root, "defer"));
    bool async_blocking = document_script_is_parser_blocking(
        test_find_id(root, "async"));
    bool module_blocking = document_script_is_parser_blocking(
        test_find_id(root, "module"));
    bool inert_blocking = document_script_is_parser_blocking(
        test_find_id(root, "inert"));
    bool ok = parsed && inline_blocking && classic_blocking
        && !defer_blocking && !async_blocking
        && !module_blocking && !inert_blocking;
    if (!ok) {
        fprintf(stderr,
                "script classification parsed=%d inline=%d classic=%d "
                "defer=%d async=%d module=%d inert=%d\n",
                parsed, inline_blocking, classic_blocking, defer_blocking,
                async_blocking, module_blocking, inert_blocking);
    }
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static lxb_dom_node_t *test_find_id(lxb_dom_node_t *node, const char *id)
{
    for (; node != NULL; node = node->next) {
        size_t length = 0;
        const char *value = document_attribute(node, "id", &length);
        if (value != NULL && strlen(id) == length
            && memcmp(value, id, length) == 0) return node;
        lxb_dom_node_t *found = test_find_id(node->first_child, id);
        if (found != NULL) return found;
    }
    return NULL;
}

static bool run_document_referrer_policy_case(
    const ReferrerNavigationReplay *fixture, const char *expected_policy)
{
    char replay_directory[128] = {0};
    bool replay_written = write_referrer_navigation_replay(
        replay_directory, fixture);
    Budget budget;
    budget_init(&budget, 20u * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = replay_written && lexbor_installed
        && browser_session_init(&browser, &budget, 256u * 1024u);
    bool navigation_ready = browser_ready
        && navigation_init(&navigation, &budget, 4);
    if (navigation_ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_external_resources(
            &navigation, 4, 64u * 1024u, 32u * 1024u,
            1, 16u * 1024u, 16u * 1024u, 64u * 1024u, 1000);
    }
    char replay_error[256] = {0};
    bool replaying = navigation_ready && fetch_trace_replay_begin(
        replay_directory, replay_error, sizeof(replay_error));
    uint64_t generation = replaying ? navigation_begin(&navigation) : 0;
    bool loaded = replaying && navigation_load_url(
        &navigation, generation, fixture->document_url, 16u * 1024u,
        1000, 480, NULL, NULL, true);
    lxb_dom_node_t *probe = loaded ? test_find_id(
        lxb_dom_interface_node(navigation.page.document.html), "probe")
        : NULL;
    ComputedStyle style = probe == NULL ? (ComputedStyle) {0}
        : style_for_node(&navigation.page.stylesheet, probe, NULL);
    bool ok = loaded && probe != NULL
        && strcmp(navigation.page.referrer_policy, expected_policy) == 0
        && navigation.page.external_stylesheets.attempted == 1
        && navigation.page.external_stylesheets.loaded == 1
        && navigation.page.external_stylesheets.failed == 0
        && style.color == 0x123456;
    if (!ok) {
        fprintf(stderr,
                "document referrer case replay=%d loaded=%d policy=\"%s\" "
                "expected=\"%s\" css=%zu/%zu/%zu probe=%p color=%06x "
                "replay-error=\"%s\" navigation-error=\"%s\"\n",
                replaying ? 1 : 0, loaded ? 1 : 0,
                navigation.page.referrer_policy, expected_policy,
                navigation.page.external_stylesheets.attempted,
                navigation.page.external_stylesheets.loaded,
                navigation.page.external_stylesheets.failed,
                (void *) probe, style.color, replay_error,
                navigation.last_error);
    }
    if (replaying) fetch_trace_end();
    if (navigation_ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) {
        clean = budget_uninstall_lexbor(&budget) && clean;
    }
    if (replay_written) {
        remove_referrer_navigation_replay(replay_directory);
    }
    return ok && clean;
}

static bool test_valid_meta_referrer_overrides_response_policy(void)
{
    static const ReferrerNavigationReplay fixture = {
        .document_url = "https://document.example/page",
        .stylesheet_url = "https://assets.example/site.css",
        .html =
            "<!doctype html><head>"
            "<meta name='ReFeRrEr' content=' \tNo-ReFeRrEr \n'>"
            "<link rel=stylesheet href='https://assets.example/site.css'>"
            "</head><body><p id=probe>valid policy</p></body>",
        .css = "#probe{color:#123456}",
        .response_referrer_policy = "unsafe-url",
        .stylesheet_request_referrer = NULL,
        .stylesheet_request_policy = "no-referrer"
    };
    return run_document_referrer_policy_case(&fixture, "no-referrer");
}

static bool test_invalid_meta_referrer_preserves_response_policy(void)
{
    static const ReferrerNavigationReplay fixture = {
        .document_url = "https://document.example/page",
        .stylesheet_url = "https://assets.example/site.css",
        .html =
            "<!doctype html><head>"
            "<meta name='REFERRER' content=' Not-A-Referrer-Policy '>"
            "<link rel=stylesheet href='https://assets.example/site.css'>"
            "</head><body><p id=probe>invalid policy</p></body>",
        .css = "#probe{color:#123456}",
        .response_referrer_policy = "origin",
        .stylesheet_request_referrer = "https://document.example/",
        .stylesheet_request_policy = "origin"
    };
    return run_document_referrer_policy_case(&fixture, "origin");
}

/* Regression: a resource-driven full stylesheet rebuild must re-apply
   external CSS even when the page was loaded without recording history.
   The rebuild used to source the document URL from the current history
   entry, so a historyless load (or a trimmed history) collapsed the
   rebuilt stylesheet to the document's inline styles, losing every
   external sheet.  Observed on the PSP script EBOOT, which loads with
   record_history=false, as a wikipedia page ballooning to 12x its
   height once late script-driven rebuilds fired. */
static bool test_rebuild_without_history_keeps_external_css(void)
{
    static const ReferrerNavigationReplay fixture = {
        .document_url = "https://document.example/page",
        .stylesheet_url = "https://assets.example/site.css",
        .html =
            "<!doctype html><head>"
            "<link rel=stylesheet href='https://assets.example/site.css'>"
            "</head><body><p id=probe>historyless rebuild</p></body>",
        .css = "#probe{color:#123456}",
        .response_referrer_policy = "origin",
        .stylesheet_request_referrer = "https://document.example/",
        .stylesheet_request_policy = "origin"
    };
    char replay_directory[128] = {0};
    bool replay_written = write_referrer_navigation_replay(
        replay_directory, &fixture);
    Budget budget;
    budget_init(&budget, 20u * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = replay_written && lexbor_installed
        && browser_session_init(&browser, &budget, 256u * 1024u);
    bool navigation_ready = browser_ready
        && navigation_init(&navigation, &budget, 4);
    if (navigation_ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_external_resources(
            &navigation, 4, 64u * 1024u, 32u * 1024u,
            1, 16u * 1024u, 16u * 1024u, 64u * 1024u, 1000);
    }
    char replay_error[256] = {0};
    bool replaying = navigation_ready && fetch_trace_replay_begin(
        replay_directory, replay_error, sizeof(replay_error));
    uint64_t generation = replaying ? navigation_begin(&navigation) : 0;
    /* record_history = false: the historyless load that triggers the bug. */
    bool loaded = replaying && navigation_load_url(
        &navigation, generation, fixture.document_url, 16u * 1024u,
        1000, 480, NULL, NULL, false);
    lxb_dom_node_t *probe = loaded ? test_find_id(
        lxb_dom_interface_node(navigation.page.document.html), "probe")
        : NULL;
    ComputedStyle before = probe == NULL ? (ComputedStyle) {0}
        : style_for_node(&navigation.page.stylesheet, probe, NULL);
    size_t rules_before = navigation.page.stylesheet.count;
    /* Force the resource-driven full rebuild.  The external record has
       already been consumed by the initial load, so a correct rebuild
       must serve the retained body rather than losing the sheet. */
    static const char user_css[] =
        "html{font-size:125%!important}";
    bool user_css_set = loaded && navigation_set_user_css(
        &navigation, user_css, sizeof(user_css) - 1);
    bool rebuilt = user_css_set && navigation_relayout(&navigation);
    probe = rebuilt ? test_find_id(
        lxb_dom_interface_node(navigation.page.document.html), "probe")
        : probe;
    ComputedStyle after = probe == NULL ? (ComputedStyle) {0}
        : style_for_node(&navigation.page.stylesheet, probe, NULL);
    lxb_dom_node_t *document_element = rebuilt
        ? lxb_dom_interface_node(navigation.page.document.html)
              ->first_child
        : NULL;
    while (document_element != NULL
           && document_element->type != LXB_DOM_NODE_TYPE_ELEMENT) {
        document_element = document_element->next;
    }
    ComputedStyle root_after = document_element == NULL
        ? (ComputedStyle) {0}
        : style_for_node(
              &navigation.page.stylesheet, document_element, NULL);
    size_t rules_after = navigation.page.stylesheet.count;
    /* The fixture has no inline document styles, so the external rule is
       the sole source of the probe colour: if the rebuild collapsed to a
       document-only sheet, the probe would fall back to the default.  A
       preserved colour proves the external sheet was re-applied.  The raw
       rule count can legitimately differ (external application dedups),
       so it is not asserted beyond staying non-empty. */
    bool ok = loaded && user_css_set && rebuilt && probe != NULL
        && before.color == 0x123456
        && after.color == 0x123456
        && computed_style_font_size_fixed(&root_after) == 20 * 64
        && rules_after >= 1u
        && navigation.page.external_stylesheets.loaded == 1;
    if (!ok) {
        fprintf(stderr,
                "historyless rebuild loaded=%d rebuilt=%d probe=%p "
                "before-color=%06x after-color=%06x rules=%zu->%zu "
                "css-loaded=%zu replay-error=\"%s\" nav-error=\"%s\"\n",
                loaded, rebuilt, (void *) probe, before.color, after.color,
                rules_before, rules_after,
                navigation.page.external_stylesheets.loaded, replay_error,
                navigation.last_error);
    }
    if (replaying) fetch_trace_end();
    if (navigation_ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) {
        clean = budget_uninstall_lexbor(&budget) && clean;
    }
    if (replay_written) {
        remove_referrer_navigation_replay(replay_directory);
    }
    return ok && clean;
}

static const DrawCommand *test_image_command(
    const LayoutDocument *layout, const ImageResource *image)
{
    for (size_t i = 0; layout != NULL && i < layout->count; i++) {
        if (layout->commands[i].type == DRAW_IMAGE
            && layout->commands[i].image == image) return &layout->commands[i];
    }
    return NULL;
}

static const DrawCommand *test_text_command(
    const LayoutDocument *layout, const char *text)
{
    size_t length = strlen(text);
    for (size_t i = 0; layout != NULL && i < layout->count; i++) {
        if (layout->commands[i].type == DRAW_TEXT
            && layout->commands[i].text_length == length
            && memcmp(layout->commands[i].text, text, length) == 0) {
            return &layout->commands[i];
        }
    }
    return NULL;
}

static bool mutate_incumbent_dom(NavigationSession *navigation)
{
    static const lxb_char_t tag[] = "aside";
    static const lxb_char_t text[] = "incumbent mutation survives";
    PocDocument *document = &navigation->page.document;
    lxb_dom_node_t *body = document_body_node(document);
    lxb_dom_element_t *element = lxb_dom_document_create_element(
        &document->html->dom_document, tag, sizeof(tag) - 1, NULL);
    lxb_dom_text_t *text_node = lxb_dom_document_create_text_node(
        &document->html->dom_document, text, sizeof(text) - 1);
    if (body == NULL || element == NULL || text_node == NULL
        || lxb_dom_node_append_child(
               lxb_dom_interface_node(element),
               lxb_dom_interface_node(text_node)) != LXB_DOM_EXCEPTION_OK
        || lxb_dom_node_append_child(
               body, lxb_dom_interface_node(element))
               != LXB_DOM_EXCEPTION_OK
        || !document_refresh(document)) return false;
    const char *body_text = document_body_text(document);
    return body_text != NULL
        && strstr(body_text, "incumbent mutation survives") != NULL;
}

static bool incumbent_is_renderable(NavigationSession *navigation)
{
    Stylesheet stylesheet = {0};
    LayoutDocument layout = {0};
    bool ok = stylesheet_build(
            &stylesheet, navigation->budget, &navigation->page.document, 480)
        && layout_build(&layout, navigation->budget,
                        &navigation->page.document, &stylesheet,
                        NULL, NULL, 480)
        && layout.count != 0;
    layout_destroy(&layout);
    stylesheet_destroy(&stylesheet);
    return ok;
}

static bool test_bounded_finalize_preserves_history_pruning(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    const NavigationEntry *history_entry = NULL;
    bool navigation_ready = lexbor_installed
        && navigation_init(&navigation, &budget, 2);
    bool ok = navigation_ready
        && prior_page_at(&navigation, "https://history.test/a")
        && prior_page_at(&navigation, "https://history.test/b")
        && navigation.history_count == 2
        && navigation.history_index == 1
        && navigation.history_pruned == 0;
    bool replay_active = ok && replay_begin();
    ok = ok && replay_active;
    uint64_t generation = ok ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ok ? navigation_load_begin_url(
        &navigation, generation, "https://stream.test/document", 4096,
        1000, 480, NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {1, 17, 100000},
        .maximum_parser_body_bytes = 11,
        .maximum_parser_time_us = 100000,
        .maximum_finalize_work_units = 100000,
        .maximum_finalize_time_us = 1000000
    };
    for (size_t i = 0; load != NULL && i < 128
         && navigation_load_status(load) == NAVIGATION_LOAD_PENDING; i++) {
        (void) navigation_load_pump(load, &quota);
    }
    ok = ok && load != NULL
        && navigation_load_status(load) == NAVIGATION_LOAD_READY_TO_FINISH
        && finish_bounded(load, &quota)
        && navigation_load_status(load) == NAVIGATION_LOAD_SUCCEEDED
        && navigation.history_capacity == 2
        && navigation.history_count == 2
        && navigation.history_index == 1
        /* The bounded candidate was copied before navigation_history_push evicted A.
           Promotion must preserve the incumbent-side pruning telemetry along
           with the already-preserved history pointer/count/index. */
        && navigation.history_pruned == 1
        && strcmp(navigation.history[0].url,
                  "https://history.test/b") == 0
        && strcmp(navigation.history[1].url,
                  "https://stream.test/document") == 0
        && strcmp(navigation.page.document.title, "Stream & split") == 0
        && navigation_back(&navigation, &history_entry)
        && history_entry != NULL
        && strcmp(history_entry->url,
                  "https://history.test/b") == 0
        && navigation_forward(&navigation, &history_entry)
        && history_entry != NULL
        && strcmp(history_entry->url,
                  "https://stream.test/document") == 0;
    navigation_load_destroy(load);
    if (replay_active) fetch_trace_end();
    if (navigation_ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) {
        clean = budget_uninstall_lexbor(&budget) && clean;
    }
    return ok && clean;
}

/* An in-place relayout of a slow page (a CSS checkbox drawer on a long
   article) adopts only the screens around the reader, keeps the page's
   scroll extent, and marks where its content ends; idle completion extends
   it when the reader nears that edge and finally adopts the full layout,
   repainting everything below the old edge. */
static bool test_provisional_relayout_completes_in_idle_work(void)
{
    static char html[16384];
    int used = snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}.drawer{display:none}"
        "#toggle:checked ~ .drawer{display:block}p{margin:0;height:40px}"
        "</style><body><input type=checkbox id=toggle>"
        "<label for=toggle>menu</label><p class=drawer>drawer</p>");
    for (int i = 0; used > 0 && i < 200; i++) {
        used += snprintf(html + used, sizeof(html) - (size_t) used,
                         "<p>para-%d</p>", i);
    }
    if (used <= 0 || (size_t) used >= sizeof(html)) return false;
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ok = lexbor_installed && navigation_init(&navigation, &budget, 2);
    uint64_t generation = ok ? navigation_begin(&navigation) : 0;
    ok = ok && navigation_commit_html(
        &navigation, generation, "https://provisional.test/", html,
        (size_t) used, 480, NULL, NULL, true);
    ok = ok && navigation.page.runtime == NULL
        && !navigation.page.layout_provisional
        && navigation.page.layout_complete_us != 0
        && navigation.page.layout_complete_us
               == navigation.page.layout.performance.total_us
        && test_text_command(&navigation.page.layout, "para-199") != NULL;
    int full_height = ok ? navigation.page.layout.height : 0;
    lxb_dom_node_t *toggle = ok ? test_find_id(
        lxb_dom_interface_node(navigation.page.document.html), "toggle")
        : NULL;
    /* Every relayout of this page counts as slow. */
    navigation.relayout_preview_threshold_us = 0;
    ok = ok && toggle != NULL
        && lxb_dom_element_set_attribute(
               lxb_dom_interface_element(toggle),
               (const lxb_char_t *) "checked", 7,
               (const lxb_char_t *) "", 0) != NULL;
    if (ok) layout_reuse_cache_reset(navigation.page.layout_reuse);
    ok = ok && navigation_relayout(&navigation);
    int limit = ok ? navigation.page.layout.content_limit_y : 0;
    ok = ok && navigation.page.layout_provisional
        && navigation_layout_completion_pending(&navigation)
        && limit >= 3 * 272 && limit < full_height
        && navigation.page.layout.height >= full_height
        && test_text_command(&navigation.page.layout, "drawer") != NULL
        && test_text_command(&navigation.page.layout, "para-199") == NULL
        && navigation.performance.provisional_relayouts == 1;
    /* A reader scrolled toward the edge first gets the next screens, at
       least twice as deep as the last layout: each extension lays out from
       the top, so doubling bounds the total to about twice the depth. */
    ok = ok && navigation_set_scroll(&navigation, limit - 272)
        && navigation_complete_layout(&navigation)
               == NAVIGATION_LAYOUT_COMPLETION_EXTENDED
        && navigation.page.layout.content_limit_y >= 2 * limit - 40
        && navigation.page.layout_provisional;
    int extended = ok ? navigation.page.layout.content_limit_y : 0;
    ok = ok && navigation_set_scroll(&navigation, 0)
        && navigation_complete_layout(&navigation)
               == NAVIGATION_LAYOUT_COMPLETION_ADOPTED
        && !navigation.page.layout_provisional
        && navigation.page.layout.content_limit_y == 0
        && navigation.relayout_damage_valid
        && navigation.relayout_damage_top <= extended
        && navigation.relayout_damage_bottom
               >= navigation.page.layout.height
        && navigation_complete_layout(&navigation)
               == NAVIGATION_LAYOUT_COMPLETION_NONE
        && navigation.performance.provisional_completions == 1
        && navigation.performance.provisional_extensions == 1;
    const DrawCommand *last = ok
        ? test_text_command(&navigation.page.layout, "para-199") : NULL;
    DrawCommand completed_last = last == NULL ? (DrawCommand) {0} : *last;
    size_t completed_count = ok ? navigation.page.layout.count : 0;
    int completed_height = ok ? navigation.page.layout.height : 0;
    /* The completed layout is the one a synchronous relayout produces. */
    navigation.relayout_preview_threshold_us = UINT64_MAX;
    ok = ok && last != NULL && navigation_relayout(&navigation);
    last = ok ? test_text_command(&navigation.page.layout, "para-199")
              : NULL;
    ok = ok && last != NULL && !navigation.page.layout_provisional
        && navigation.page.layout.count == completed_count
        && navigation.page.layout.height == completed_height
        && last->x == completed_last.x && last->y == completed_last.y
        && completed_height == full_height + 40;
    navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* Visuals a provisional commit left undiscovered are queued from the first
   complete layout, even when an extension (a reader paging on) is what
   reaches the end of the document rather than the idle completion. */
static bool test_extension_reaching_the_end_queues_discovered_visuals(void)
{
    static char html[16384];
    int used = snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}.drawer{display:none}"
        "#toggle:checked ~ .drawer{display:block}p{margin:0;height:40px}"
        "</style><body><input type=checkbox id=toggle>"
        "<label for=toggle>menu</label><p class=drawer>drawer</p>");
    for (int i = 0; used > 0 && i < 200; i++) {
        used += snprintf(html + used, sizeof(html) - (size_t) used,
                         "<p>para-%d</p>", i);
    }
    used += snprintf(html + used, sizeof(html) - (size_t) used,
                     "<img src=\"https://provisional.test/last.png\" "
                     "width=40 height=40>");
    if (used <= 0 || (size_t) used >= sizeof(html)) return false;
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ok = lexbor_installed && navigation_init(&navigation, &budget, 2);
    uint64_t generation = ok ? navigation_begin(&navigation) : 0;
    ok = ok && navigation_commit_html(
        &navigation, generation, "https://provisional.test/", html,
        (size_t) used, 480, NULL, NULL, true);
    lxb_dom_node_t *toggle = ok ? test_find_id(
        lxb_dom_interface_node(navigation.page.document.html), "toggle")
        : NULL;
    navigation.relayout_preview_threshold_us = 0;
    ok = ok && toggle != NULL
        && lxb_dom_element_set_attribute(
               lxb_dom_interface_element(toggle),
               (const lxb_char_t *) "checked", 7,
               (const lxb_char_t *) "", 0) != NULL;
    if (ok) layout_reuse_cache_reset(navigation.page.layout_reuse);
    ok = ok && navigation_relayout(&navigation)
        && navigation.page.layout_provisional;
    /* As a provisional commit leaves it: the document's images were not
       walked, and wait for the first complete layout. */
    navigation.page.visual_discovery_pending = true;
    NavigationLayoutCompletion result = NAVIGATION_LAYOUT_COMPLETION_NONE;
    for (int step = 0; ok && step < 16 && navigation.page.layout_provisional;
         step++) {
        ok = navigation_set_scroll(
            &navigation, navigation.page.layout.content_limit_y - 272);
        result = navigation_complete_layout(&navigation);
        ok = ok && (result == NAVIGATION_LAYOUT_COMPLETION_EXTENDED
                    || result == NAVIGATION_LAYOUT_COMPLETION_ADOPTED);
    }
    ok = ok && result == NAVIGATION_LAYOUT_COMPLETION_ADOPTED
        && !navigation.page.layout_provisional
        && navigation.performance.provisional_extensions >= 1
        && !navigation.page.visual_discovery_pending
        && navigation.page.deferred_image_count == 1;
    navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_relayout_damage_skips_unchanged_middle(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}"
        ".edge{position:absolute;left:420px;width:40px;height:30px;"
        "background:red}.changed .edge{background:blue;outline:2px solid blue}"
        "#last{top:180px}#middle{position:absolute;top:80px;left:0;"
        "width:300px;height:60px;background:green}"
        "</style><body><div class=edge></div><div id=middle></div>"
        "<div id=last class=edge></div></body>";
    Budget budget;
    budget_init(&budget, 12 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 2);
    if (ready) navigation_enable_scripts(&navigation, 3 * MIB, 1000);
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(&navigation, generation,
        "https://damage.test/", html, sizeof(html) - 1,
        480, NULL, NULL, true);
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "document.body.className='changed'", "<separated-paint-damage>",
        &navigation.page.script_result)
        && script_runtime_consume_relayout(navigation.page.runtime)
        && navigation_relayout(&navigation);
    ok = ok && navigation.relayout_damage_valid
        && navigation.relayout_damage_left >= 418
        && navigation.relayout_damage_right <= 462
        && navigation.relayout_damage_top <= 0
        && navigation.relayout_damage_bottom >= 210;
    /* Removing the inserted outlines must retain the same narrow damage,
       not repaint the unchanged middle commands when their indices shift. */
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "document.body.className=''", "<removed-paint-damage>",
        &navigation.page.script_result)
        && script_runtime_consume_relayout(navigation.page.runtime)
        && navigation_relayout(&navigation)
        && navigation.relayout_damage_valid
        && navigation.relayout_damage_left >= 418
        && navigation.relayout_damage_right <= 462;
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* navigation_relayout_plan classifies a relayout from the session's rebuild
   state and the consumed journal alone; each case is one row of that
   classification. */
static bool relayout_plan_is(const NavigationRelayoutPlan *plan,
                             const NavigationRelayoutPlan *expected,
                             const char *label)
{
    bool same = plan->mutation_driven == expected->mutation_driven
        && plan->rebuild_bounded_out_sheet == expected->rebuild_bounded_out_sheet
        && plan->conservative_scan == expected->conservative_scan
        && plan->full_rebuild == expected->full_rebuild
        && plan->image_rebuild == expected->image_rebuild
        && plan->style_append_tried == expected->style_append_tried
        && plan->pause_image_preloads == expected->pause_image_preloads
        && plan->image_resource_scan == expected->image_resource_scan
        && plan->image_resource_refresh == expected->image_resource_refresh;
    if (!same) fprintf(stderr, "relayout plan %s: md=%d sheet=%d cons=%d "
        "full=%d img=%d append=%d pause=%d scan=%d refresh=%d\n", label,
        plan->mutation_driven, plan->rebuild_bounded_out_sheet,
        plan->conservative_scan, plan->full_rebuild, plan->image_rebuild,
        plan->style_append_tried, plan->pause_image_preloads,
        plan->image_resource_scan, plan->image_resource_refresh);
    return same;
}

static bool test_relayout_plan_classifies_journal(void)
{
    static NavigationSession session;
    static ScriptMutationJournal journal;
    memset(&session, 0, sizeof(session));
    memset(&journal, 0, sizeof(journal));
    bool ok = true;
    NavigationRelayoutPlan plan;

    /* No journal (a native relayout): scan conservatively, keep the sheet. */
    plan = navigation_test_relayout_plan(&session, &journal, false);
    ok = relayout_plan_is(&plan, &(NavigationRelayoutPlan) {
        .conservative_scan = true, .pause_image_preloads = true
    }, "native") && ok;
    /* An itemized journal with nothing resource-related: the cheapest plan. */
    plan = navigation_test_relayout_plan(&session, &journal, true);
    ok = relayout_plan_is(&plan, &(NavigationRelayoutPlan) {
        .mutation_driven = true
    }, "empty journal") && ok;
    /* Changed style sources: rebuild, but try the in-place append first. */
    journal.resource_rebuild_required = true;
    plan = navigation_test_relayout_plan(&session, &journal, true);
    ok = relayout_plan_is(&plan, &(NavigationRelayoutPlan) {
        .mutation_driven = true, .full_rebuild = true,
        .style_append_tried = true, .pause_image_preloads = true
    }, "resource rebuild") && ok;
    /* A retirement the journal did not observe rules the append out. */
    journal.retirement_unobserved = true;
    plan = navigation_test_relayout_plan(&session, &journal, true);
    ok = relayout_plan_is(&plan, &(NavigationRelayoutPlan) {
        .mutation_driven = true, .full_rebuild = true,
        .pause_image_preloads = true
    }, "unobserved retirement") && ok;
    journal.retirement_unobserved = false;
    /* So does a style rebuild the session already owes. */
    session.style_rebuild_required = true;
    plan = navigation_test_relayout_plan(&session, &journal, true);
    ok = relayout_plan_is(&plan, &(NavigationRelayoutPlan) {
        .mutation_driven = true, .full_rebuild = true,
        .pause_image_preloads = true
    }, "required style rebuild") && ok;
    session.style_rebuild_required = false;
    journal.resource_rebuild_required = false;
    /* A bounded-out sheet holding shadow-only adopted rules is rebuilt. */
    session.page.stylesheet.style_sources_bounded_out = true;
    session.page.stylesheet.scopes.adopted_source_count = 1;
    session.page.stylesheet.scopes.adopted_shadow_only_mask = 1;
    plan = navigation_test_relayout_plan(&session, &journal, true);
    ok = relayout_plan_is(&plan, &(NavigationRelayoutPlan) {
        .mutation_driven = true, .rebuild_bounded_out_sheet = true,
        .full_rebuild = true, .pause_image_preloads = true
    }, "bounded-out sheet") && ok;
    session.page.stylesheet.scopes.adopted_shadow_only_mask = 0;
    plan = navigation_test_relayout_plan(&session, &journal, true);
    ok = relayout_plan_is(&plan, &(NavigationRelayoutPlan) {
        .mutation_driven = true
    }, "bounded-out sheet without shadow-only rules") && ok;
    memset(&session.page.stylesheet, 0, sizeof(session.page.stylesheet));
    /* A late SVG definition can refresh an image without the writer
       explicitly requesting a refresh. It needs the same decoder handoff. */
    ImageResource waiting = {.lacks_definition = true};
    lxb_dom_element_t definition = {0};
    lxb_dom_attr_t id = {0};
    definition.attr_id = &id;
    lxb_dom_node_t *node = lxb_dom_interface_node(&definition);
    node->ns = LXB_NS_SVG;
    node->type = LXB_DOM_NODE_TYPE_ELEMENT;
    session.page.images.items = &waiting;
    session.page.images.count = 1;
    journal.count = 1;
    journal.records[0] = (ScriptMutationRecord) {
        .node = node, .kind = SCRIPT_MUTATION_ATTRIBUTE, .attribute = "id"
    };
    plan = navigation_test_relayout_plan(&session, &journal, true);
    ok = relayout_plan_is(&plan, &(NavigationRelayoutPlan) {
        .mutation_driven = true, .pause_image_preloads = true,
        .image_resource_refresh = true
    }, "late SVG definition") && !plan.can_keep_geometry && ok;
    session.page.images = (ImageResources) {0};
    memset(&journal, 0, sizeof(journal));
    /* Image additions and image-node changes, only from a journal. */
    journal.image_resource_scan_required = true;
    plan = navigation_test_relayout_plan(&session, &journal, true);
    ok = relayout_plan_is(&plan, &(NavigationRelayoutPlan) {
        .mutation_driven = true, .pause_image_preloads = true,
        .image_resource_scan = true
    }, "image scan") && ok;
    journal.image_resource_scan_required = false;
    journal.image_resource_refresh_required = true;
    plan = navigation_test_relayout_plan(&session, &journal, true);
    ok = relayout_plan_is(&plan, &(NavigationRelayoutPlan) {
        .mutation_driven = true, .pause_image_preloads = true,
        .image_resource_refresh = true
    }, "image refresh") && ok;
    /* An incomplete list cannot identify all the SVG roots to repaint.
       The plan must say so even before an append is attempted. */
    journal.overflowed = true;
    plan = navigation_test_relayout_plan(&session, &journal, true);
    ok = relayout_plan_is(&plan, &(NavigationRelayoutPlan) {
        .mutation_driven = true, .pause_image_preloads = true,
        .image_resource_refresh = true, .image_rebuild = true
    }, "incomplete image refresh") && ok;
    journal.overflowed = false;
    plan = navigation_test_relayout_plan(&session, &journal, false);
    ok = relayout_plan_is(&plan, &(NavigationRelayoutPlan) {
        .conservative_scan = true, .pause_image_preloads = true
    }, "image refresh without a journal") && ok;
    journal.image_resource_refresh_required = false;
    /* A journal that could not itemize its resources scans conservatively. */
    journal.conservative_resource_scan = true;
    plan = navigation_test_relayout_plan(&session, &journal, true);
    ok = relayout_plan_is(&plan, &(NavigationRelayoutPlan) {
        .mutation_driven = true, .conservative_scan = true,
        .pause_image_preloads = true
    }, "conservative journal") && ok;
    /* An itemized paint can keep geometry only with a complete journal
       and no other work owed, independent of its record kinds. */
    journal = (ScriptMutationJournal) {.count = 1};
    journal.records[0].kind = SCRIPT_MUTATION_CANVAS;
    journal.effects = journal.records[0].effects =
        script_mutation_record_effects(&journal.records[0]);
    plan = navigation_test_relayout_plan(&session, &journal, true);
    if (!plan.can_keep_geometry) return false;
    bool *veto[] = {
        &session.style_rebuild_required, &session.page.read_sheet_settle.pending,
        &journal.overflowed, &journal.retirement_unobserved,
        &journal.resource_rebuild_required, &journal.stylesheet_rebuild_required,
        &journal.image_rebuild_required, &journal.image_resource_scan_required,
        &journal.image_resource_refresh_required
    };
    for (size_t i = 0; i < sizeof(veto) / sizeof(veto[0]); i++) {
        *veto[i] = true;
        plan = navigation_test_relayout_plan(&session, &journal, true);
        *veto[i] = false;
        if (plan.can_keep_geometry || plan.bounded_focus) {
            fprintf(stderr, "relayout missed mandatory work %zu\n", i);
            return false;
        }
    }
    return ok;
}

/* Exercise the navigation owner's publication boundary without a renderer. */
void navigation_publish_layout(NavigationSession *session);

static bool test_damage_pending_across_publications(void)
{
    static NavigationSession session;
    memset(&session, 0, sizeof(session));
    session.canvas_paint_damage_pending = true;
    session.relayout_damage_valid = true;
    session.relayout_damage_left = INT_MIN;
    session.relayout_damage_top = 30;
    session.relayout_damage_right = INT_MAX;
    session.relayout_damage_bottom = 50;
    navigation_publish_layout(&session);
    if (session.owed_layout_damage) return false;
    session.canvas_paint_damage_pending = false;
    session.relayout_damage_left = 20;
    session.relayout_damage_top = 10;
    session.relayout_damage_right = 40;
    navigation_publish_layout(&session);
    session.relayout_damage_valid = false;
    navigation_publish_layout(&session);
    return session.incremental_relayouts == 3 && session.owed_layout_damage
        && session.owed_damage[0] == INT_MIN && session.owed_damage[1] == 10
        && session.owed_damage[2] == INT_MAX && session.owed_damage[3] == 50;
}

static bool test_relayout_damage_tracks_paint_only_fields(void)
{
    static const char html[] =
        "<!doctype html><style>"
        "#picture{display:block;width:80px;height:40px;object-fit:contain}"
        "#fit-host.cover #picture{object-fit:cover}"
        "#tracking{display:block;width:120px;height:30px;letter-spacing:0}"
        "#tracking.tracked{letter-spacing:3px}"
        "</style><body><div id=fit-host>"
        "<img id=picture width=80 height=40></div>"
        "<input id=tracking value=ABCDE></body>";
    Budget budget;
    budget_init(&budget, 12 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool navigation_ready = lexbor_installed
        && navigation_init(&navigation, &budget, 2);
    if (navigation_ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
    }
    uint64_t generation = navigation_ready
        ? navigation_begin(&navigation) : 0;
    bool ok = navigation_ready && navigation_commit_html(
        &navigation, generation, "https://damage.test/", html,
        sizeof(html) - 1, 480, NULL, NULL, true);
    lxb_dom_node_t *root = ok
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    lxb_dom_node_t *picture = test_find_id(root, "picture");
    static unsigned char pixels[] = {
        255, 0, 0, 255, 0, 255, 0, 255,
        0, 0, 255, 255, 255, 255, 255, 255
    };
    ImageResource image = {
        .node = picture, .pixels = pixels, .width = 2, .height = 2
    };
    ImageResources images = {.items = &image, .count = 1};
    if (ok) {
        navigation.images = &images;
        ok = picture != NULL && navigation_relayout(&navigation);
    }
    const DrawCommand *initial_text = ok
        ? test_text_command(&navigation.page.layout, "ABCDE") : NULL;
    const DrawCommand *initial_image = ok
        ? test_image_command(&navigation.page.layout, &image) : NULL;
    DrawCommand old_text = initial_text == NULL
        ? (DrawCommand) {0} : *initial_text;
    DrawCommand old_image = initial_image == NULL
        ? (DrawCommand) {0} : *initial_image;
    ok = ok && initial_text != NULL && initial_image != NULL
        && old_text.letter_spacing == 0
        && old_image.image_fit == LAYOUT_IMAGE_FIT_CONTAIN
        && script_runtime_evaluate_diagnostic(
               navigation.page.runtime,
               "document.getElementById('tracking').setAttribute("
               "'class','tracked')", "<letter-spacing-damage>",
               &navigation.page.script_result)
        && script_runtime_consume_relayout(navigation.page.runtime)
        && navigation_relayout(&navigation);
    const DrawCommand *tracked_text = ok
        ? test_text_command(&navigation.page.layout, "ABCDE") : NULL;
    ok = ok && tracked_text != NULL
        /* Button text uses its assigned content width, so paint tracking is
           the only DrawCommand field changed by this relayout. */
        && tracked_text->x == old_text.x && tracked_text->y == old_text.y
        && tracked_text->width == old_text.width
        && tracked_text->height == old_text.height
        && tracked_text->letter_spacing == 3
        && navigation.relayout_damage_valid
        && navigation.relayout_damage_left <= tracked_text->x
        && navigation.relayout_damage_top <= tracked_text->y
        && navigation.relayout_damage_right
              >= tracked_text->x + tracked_text->width
        && navigation.relayout_damage_bottom
              >= tracked_text->y + tracked_text->height;
    ok = ok && script_runtime_evaluate_diagnostic(
               navigation.page.runtime,
               "document.getElementById('fit-host').setAttribute("
               "'class','cover')", "<image-fit-damage>",
               &navigation.page.script_result)
        && script_runtime_consume_relayout(navigation.page.runtime)
        && navigation_relayout(&navigation);
    const DrawCommand *covered_image = ok
        ? test_image_command(&navigation.page.layout, &image) : NULL;
    ok = ok && covered_image != NULL
        && covered_image->x == old_image.x && covered_image->y == old_image.y
        && covered_image->width == old_image.width
        && covered_image->height == old_image.height
        && covered_image->image == old_image.image
        && covered_image->image_fit == LAYOUT_IMAGE_FIT_COVER
        && navigation.relayout_damage_valid
        && navigation.relayout_damage_left <= covered_image->x
        && navigation.relayout_damage_top <= covered_image->y
        && navigation.relayout_damage_right
              >= covered_image->x + covered_image->width
        && navigation.relayout_damage_bottom
              >= covered_image->y + covered_image->height
        && navigation.performance.full_relayouts == 0;
    if (navigation_ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) {
        clean = budget_uninstall_lexbor(&budget) && clean;
    }
    return ok && clean;
}

typedef struct {
    NavigationSession *navigation;
    size_t original_abort_calls;
    size_t replacement_abort_calls;
    size_t original_commit_calls;
    size_t replacement_commit_calls;
} CandidateHookProbe;
